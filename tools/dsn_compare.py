#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Compare two Specctra DSN files by their board-space geometry.

The comparator applies component placements, back-side reflection and pin rotations so that two
exporters with different padstack names or image sharing can be checked directly for pads,
clearances, keepouts, outlines and pad-clearance constants.
"""
import argparse
import json
import math
import sys

import session_copper as sc


def _children(node, name):
    return [c for c in node if isinstance(c, list) and c and c[0] == name]


def _turn(pts, deg):
    if abs(deg) < 1e-9:
        return list(pts)
    rad = math.radians(deg)
    c, s = math.cos(rad), math.sin(rad)
    return [(x * c - y * s, x * s + y * c) for x, y in pts]


def _shape_to_board(shape, layers, move, back):
    """Transform one Specctra shape into board coordinates: (layer_idx, kind, data)."""
    kind = shape[0]
    layer_name = shape[1]
    if layer_name in layers:
        layer_idx = layers.index(layer_name)
        layer_idx = len(layers) - 1 - layer_idx if back else layer_idx
    else:
        layer_idx = layer_name
    vals = [float(v) for v in shape[2:] if not isinstance(v, list)]
    if kind == "circle":
        center = (vals[1], vals[2]) if len(vals) > 2 else (0.0, 0.0)
        return (layer_idx, "circle", (vals[0], move([center])[0]))
    if kind == "rect":
        pts = move([(vals[0], vals[1]), (vals[2], vals[1]), (vals[2], vals[3]), (vals[0], vals[3])])
        return (layer_idx, "polygon", pts)
    if kind == "path":
        pts = move(list(zip(vals[1::2], vals[2::2])))
        return (layer_idx, "path", (vals[0], pts))
    pts = move(list(zip(vals[1::2], vals[2::2])))
    if len(pts) > 1 and math.dist(pts[0], pts[-1]) < 1e-6:
        pts = pts[:-1]
    return (layer_idx, "polygon", pts)


def _shape_bbox(shape):
    _, kind, data = shape
    if kind == "circle":
        dia, (cx, cy) = data
        r = dia / 2.0
        return (cx - r, cy - r, cx + r, cy + r)
    if kind == "path":
        width, pts = data
        r = width / 2.0
        xs = [p[0] for p in pts]
        ys = [p[1] for p in pts]
        return (min(xs) - r, min(ys) - r, max(xs) + r, max(ys) + r)
    xs = [p[0] for p in data]
    ys = [p[1] for p in data]
    return (min(xs), min(ys), max(xs), max(ys))


def _union_bbox(shapes):
    boxes = [_shape_bbox(s) for s in shapes]
    return (min(b[0] for b in boxes), min(b[1] for b in boxes),
            max(b[2] for b in boxes), max(b[3] for b in boxes))


def _bbox_diff(a, b):
    return max(abs(x - y) for x, y in zip(a, b))


def _point_seg_dist(p, a, b):
    dx, dy = b[0] - a[0], b[1] - a[1]
    d2 = dx * dx + dy * dy
    if d2 <= 0.0:
        return math.hypot(p[0] - a[0], p[1] - a[1])
    t = max(0.0, min(1.0, ((p[0] - a[0]) * dx + (p[1] - a[1]) * dy) / d2))
    return math.hypot(p[0] - (a[0] + t * dx), p[1] - (a[1] + t * dy))


def _point_ring_dist(p, ring):
    n = len(ring)
    return min(_point_seg_dist(p, ring[i], ring[(i + 1) % n]) for i in range(n))


def _poly_boundary_dist(a, b):
    """Symmetric vertex-to-edge distance (um) between two polygon outlines."""
    if not a or not b:
        return float("inf")
    return max(max(_point_ring_dist(p, b) for p in a), max(_point_ring_dist(p, a) for p in b))


def _parse_rule(rule_node):
    width = None
    clearance = None
    typed = {}
    for item in rule_node[1:]:
        if not isinstance(item, list) or len(item) < 2:
            continue
        if item[0] == "width":
            width = float(item[1])
        elif item[0] == "clearance":
            val = float(item[1])
            tnode = _children(item, "type")
            if tnode and len(tnode[0]) >= 2:
                typed[tnode[0][1]] = val
            else:
                clearance = val
    return {"width": width, "clearance": clearance, "typed": typed}


def _parse_keepout_node(node, layers, move, back):
    kind = node[0]
    name = node[1] if len(node) > 1 and isinstance(node[1], str) else ""
    shape_node = None
    windows = []
    rule = {"clearance": None, "via_clearance": None}
    for item in node[2:]:
        if not isinstance(item, list) or not item:
            continue
        if item[0] in ("polygon", "circle", "rect", "path") and shape_node is None:
            shape_node = item
        elif item[0] == "window" and len(item) >= 2 and isinstance(item[1], list):
            windows.append(_shape_to_board(item[1], layers, move, back))
        elif item[0] == "rule":
            parsed = _parse_rule(item)
            rule["clearance"] = parsed["clearance"]
            rule["via_clearance"] = parsed["typed"].get("via_via")
    if shape_node is None:
        return None
    return {
        "kind": kind,
        "name": name,
        "shape": _shape_to_board(shape_node, layers, move, back),
        "windows": windows,
        "clearance": rule["clearance"],
        "via_clearance": rule["via_clearance"],
    }


def extract_dsn_geometry(text):
    """Extract normalized board-space geometry and rules from Specctra DSN text."""
    pcb = sc.tree(text)[0]
    parser = _children(pcb, "parser")[0]
    structure = _children(pcb, "structure")[0]
    library = _children(pcb, "library")[0]
    placement = _children(pcb, "placement")[0]
    network = _children(pcb, "network")[0]

    layers = [c[1] for c in _children(structure, "layer")]
    rule_nodes = _children(structure, "rule")
    structure_rule = _parse_rule(rule_nodes[0]) if rule_nodes else {"width": None, "clearance": None, "typed": {}}

    boundaries = []
    for bnode in _children(structure, "boundary"):
        for item in bnode[1:]:
            if isinstance(item, list) and item and item[0] in ("path", "polygon", "rect"):
                boundaries.append(_shape_to_board(item, layers, lambda pts: pts, False))

    padstacks = {p[1]: [s[1] for s in _children(p, "shape")] for p in _children(library, "padstack")}
    images = {img[1]: img for img in _children(library, "image")}
    ko_kinds = ("keepout", "wire_keepout", "via_keepout")

    keepouts = []
    for kind in ko_kinds:
        for knode in _children(structure, kind):
            rec = _parse_keepout_node(knode, layers, lambda pts: pts, False)
            if rec is not None:
                keepouts.append(rec)

    pins = {}
    for comp in _children(placement, "component"):
        img = images[comp[1]]
        for pl in _children(comp, "place"):
            ref, px, py, side, ang = pl[1], float(pl[2]), float(pl[3]), pl[4], float(pl[5])
            back = side == "back"

            def to_board(pts, _px=px, _py=py, _back=back, _ang=ang):
                mirrored = [(-x if _back else x, y) for x, y in pts]
                return [(_px + x, _py + y) for x, y in _turn(mirrored, _ang)]

            for pin in _children(img, "pin"):
                own = sum(float(r[1]) for r in _children(pin, "rotate"))
                pname, x_str, y_str = [t for t in pin[2:] if not isinstance(t, list)]
                at = (float(x_str), float(y_str))

                def pin_to_board(pts, _at=at, _own=own, _to_board=to_board):
                    return _to_board([(_at[0] + a, _at[1] + b) for a, b in _turn(pts, _own)])

                shapes = [_shape_to_board(sh, layers, pin_to_board, back) for sh in padstacks[pin[1]]]
                pins[f"{ref}-{pname}"] = {"pos": to_board([at])[0], "shapes": shapes}

            for kind in ko_kinds:
                for knode in _children(img, kind):
                    rec = _parse_keepout_node(knode, layers, to_board, back)
                    if rec is not None:
                        keepouts.append(rec)

    net_pins = {}
    for net in _children(network, "net"):
        net_pins[net[1]] = [p for grp in _children(net, "pins") for p in grp[1:]]

    net_rules = {}
    for cls in _children(network, "class"):
        rnode = _children(cls, "rule")[0]
        cnode = _children(cls, "circuit")[0]
        parsed_r = _parse_rule(rnode)
        via_name = _children(cnode, "use_via")[0][1]
        via_shapes = padstacks.get(via_name, [])
        via_dia = float(via_shapes[0][2]) if via_shapes and len(via_shapes[0]) >= 3 else None
        for net_name in cls[2:]:
            if isinstance(net_name, str) and net_pins.get(net_name):
                net_rules[net_name] = {
                    "width": parsed_r["width"],
                    "clearance": parsed_r["clearance"],
                    "via_diameter": via_dia,
                    "via_layers": len(via_shapes),
                }

    constants = []
    for cnode in _children(parser, "constant"):
        if len(cnode) >= 3 and isinstance(cnode[1], str) and cnode[1].startswith("HR_PAD_V1_"):
            payload = sc.tree(cnode[2])[0]
            constants.append({"floor": float(payload[0]), "net": payload[1], "shapes": len(payload[2:])})

    return {
        "layers": layers,
        "structure_rule": structure_rule,
        "boundaries": boundaries,
        "pins": pins,
        "keepouts": keepouts,
        "net_pins": net_pins,
        "net_rules": net_rules,
        "constants": sorted(constants, key=lambda c: (c["floor"], c["net"], c["shapes"])),
    }


def _single_shape_diff(a, b):
    """Geometric boundary distance (um) between two single shapes of the same kind."""
    _, ka, da = a
    _, kb, db = b
    if ka != kb:
        return None
    if ka == "circle":
        return max(abs(da[0] - db[0]) / 2.0, math.dist(da[1], db[1]))
    if ka == "path":
        w_diff = abs(da[0] - db[0]) / 2.0
        pa, pb = da[1], db[1]
        if len(pa) != len(pb):
            return _bbox_diff(_shape_bbox(a), _shape_bbox(b))
        d_fwd = max(math.dist(u, v) for u, v in zip(pa, pb))
        d_rev = max(math.dist(u, v) for u, v in zip(pa, reversed(pb)))
        return max(w_diff, min(d_fwd, d_rev))
    return _poly_boundary_dist(da, db)


def _match_keepout_list(list_a, list_b):
    """Greedily match keepout shapes by bounding box and return max boundary distance (um)."""
    remaining = list(list_b)
    max_diff = 0.0
    for item_a in list_a:
        ba = _shape_bbox(item_a["shape"])
        best_i = min(range(len(remaining)), key=lambda i: _bbox_diff(ba, _shape_bbox(remaining[i]["shape"])))
        item_b = remaining.pop(best_i)
        d = _single_shape_diff(item_a["shape"], item_b["shape"])
        if d is None:
            d = _bbox_diff(ba, _shape_bbox(item_b["shape"]))
        max_diff = max(max_diff, d)
        if len(item_a["windows"]) != len(item_b["windows"]):
            max_diff = max(max_diff, float("inf"))
        elif item_a["windows"]:
            rem_w = list(item_b["windows"])
            for wa in item_a["windows"]:
                bwa = _shape_bbox(wa)
                wi = min(range(len(rem_w)), key=lambda i: _bbox_diff(bwa, _shape_bbox(rem_w[i])))
                wb = rem_w.pop(wi)
                wd = _single_shape_diff(wa, wb)
                max_diff = max(max_diff, wd if wd is not None else _bbox_diff(bwa, _shape_bbox(wb)))
    return max_diff


def compare_dsn_texts(text_a, text_b, *, pad_tol_um=0.05, custom_pad_tol_um=6.0, keepout_tol_um=6.0):
    """Compare two DSN texts geometrically and return a structured report dict."""
    ga = extract_dsn_geometry(text_a)
    gb = extract_dsn_geometry(text_b)

    diffs = []
    if ga["layers"] != gb["layers"]:
        diffs.append({"section": "layers", "a": ga["layers"], "b": gb["layers"]})
    if ga["structure_rule"] != gb["structure_rule"]:
        diffs.append({"section": "structure_rule", "a": ga["structure_rule"], "b": gb["structure_rule"]})
    if ga["net_rules"] != gb["net_rules"]:
        only_a = sorted(set(ga["net_rules"]) - set(gb["net_rules"]))
        only_b = sorted(set(gb["net_rules"]) - set(ga["net_rules"]))
        changed = sorted(k for k in set(ga["net_rules"]) & set(gb["net_rules"]) if ga["net_rules"][k] != gb["net_rules"][k])
        diffs.append({"section": "net_rules", "only_a": only_a[:10], "only_b": only_b[:10], "changed": changed[:10]})
    if len(ga["constants"]) != len(gb["constants"]):
        diffs.append({"section": "constants", "count_a": len(ga["constants"]), "count_b": len(gb["constants"])})

    # Match pins by name first, then by position and layer set (for unnumbered pins).
    rest_b = dict(gb["pins"])
    pin_map = {}
    unmatched_a = []
    max_pin_pos_um = 0.0
    max_pad_edge_um = 0.0
    max_custom_bbox_um = 0.0
    pad_diffs = []
    custom_pads = 0

    for name, pa in ga["pins"].items():
        layers_a = sorted({s[0] for s in pa["shapes"]})
        if name in rest_b and sorted({s[0] for s in rest_b[name]["shapes"]}) == layers_a:
            match_name = name
        else:
            match_name = next(
                (k for k, pb in rest_b.items()
                 if math.dist(pa["pos"], pb["pos"]) < 1.0 and sorted({s[0] for s in pb["shapes"]}) == layers_a),
                None,
            )
        if match_name is None:
            unmatched_a.append(name)
            continue
        pb = rest_b.pop(match_name)
        pin_map[match_name] = name
        pos_d = math.dist(pa["pos"], pb["pos"])
        max_pin_pos_um = max(max_pin_pos_um, pos_d)
        by_la, by_lb = {}, {}
        for s in pa["shapes"]:
            by_la.setdefault(s[0], []).append(s)
        for s in pb["shapes"]:
            by_lb.setdefault(s[0], []).append(s)
        for layer in layers_a:
            sa, sb = by_la[layer], by_lb[layer]
            if len(sa) == 1 and len(sb) == 1 and sa[0][1] == sb[0][1]:
                d = _single_shape_diff(sa[0], sb[0])
                max_pad_edge_um = max(max_pad_edge_um, d)
                if d > pad_tol_um:
                    pad_diffs.append({"pin": name, "layer": layer, "kind": sa[0][1], "diff_um": round(d, 4)})
            else:
                custom_pads += 1
                d = _bbox_diff(_union_bbox(sa), _union_bbox(sb))
                max_custom_bbox_um = max(max_custom_bbox_um, d)
                if d > custom_pad_tol_um:
                    pad_diffs.append({"pin": name, "layer": layer, "kind": "custom_union", "bbox_diff_um": round(d, 4)})

    if unmatched_a or rest_b:
        diffs.append({"section": "pins", "unmatched_a": sorted(unmatched_a)[:10], "unmatched_b": sorted(rest_b)[:10]})
    if pad_diffs:
        diffs.append({"section": "pad_shapes", "count": len(pad_diffs), "samples": pad_diffs[:10]})

    nets_a = {n: sorted(p) for n, p in ga["net_pins"].items() if p}
    nets_b = {n: sorted(pin_map.get(x, x) for x in p) for n, p in gb["net_pins"].items() if p}
    if nets_a != nets_b:
        diffs.append({"section": "net_pins", "nets_a": len(nets_a), "nets_b": len(nets_b)})

    # Compare keepouts grouped by (kind, layer, name, clearance, via_clearance).
    def ko_key(rec):
        return (rec["kind"], rec["shape"][0], rec["name"], rec["clearance"], rec["via_clearance"])

    grp_a, grp_b = {}, {}
    for rec in ga["keepouts"]:
        grp_a.setdefault(ko_key(rec), []).append(rec)
    for rec in gb["keepouts"]:
        grp_b.setdefault(ko_key(rec), []).append(rec)

    ko_diffs = []
    max_ko_diff_um = 0.0
    for key in sorted(set(grp_a) | set(grp_b), key=str):
        la, lb = grp_a.get(key, []), grp_b.get(key, [])
        if not la or not lb:
            ko_diffs.append({"key": list(key), "count_a": len(la), "count_b": len(lb), "reason": "missing_group"})
            continue
        if len(la) != len(lb):
            box_d = _bbox_diff(_union_bbox([r["shape"] for r in la]), _union_bbox([r["shape"] for r in lb]))
            ko_diffs.append({
                "key": list(key),
                "count_a": len(la),
                "count_b": len(lb),
                "union_bbox_diff_um": round(box_d, 3),
                "reason": "polygon_count_diff",
            })
            continue
        d = _match_keepout_list(la, lb)
        max_ko_diff_um = max(max_ko_diff_um, d)
        if d > keepout_tol_um:
            ko_diffs.append({"key": list(key), "count": len(la), "diff_um": round(d, 3), "reason": "geometry_diff"})

    if ko_diffs:
        diffs.append({"section": "keepouts", "count": len(ko_diffs), "items": ko_diffs})

    return {
        "equal": not diffs,
        "pins_a": len(ga["pins"]),
        "pins_b": len(gb["pins"]),
        "custom_union_pads": custom_pads,
        "max_pin_pos_um": round(max_pin_pos_um, 4),
        "max_pad_edge_um": round(max_pad_edge_um, 4),
        "max_custom_bbox_um": round(max_custom_bbox_um, 4),
        "keepouts_a": len(ga["keepouts"]),
        "keepouts_b": len(gb["keepouts"]),
        "max_keepout_diff_um": round(max_ko_diff_um, 4) if math.isfinite(max_ko_diff_um) else None,
        "diffs": diffs,
    }


def main(argv=None):
    ap = argparse.ArgumentParser(description="Compare two Specctra DSN files by geometry.")
    ap.add_argument("dsn_a", help="Reference DSN file")
    ap.add_argument("dsn_b", help="Candidate DSN file")
    ap.add_argument("--json", action="store_true", help="Print full JSON report")
    ap.add_argument("--pad-tol-um", type=float, default=0.05, help="Pad edge tolerance in um")
    ap.add_argument("--keepout-tol-um", type=float, default=6.0, help="Keepout boundary tolerance in um")
    args = ap.parse_args(argv)
    with open(args.dsn_a, encoding="utf-8") as fa, open(args.dsn_b, encoding="utf-8") as fb:
        rep = compare_dsn_texts(fa.read(), fb.read(), pad_tol_um=args.pad_tol_um, keepout_tol_um=args.keepout_tol_um)
    if args.json:
        print(json.dumps(rep, indent=2))
    else:
        status = "EQUAL" if rep["equal"] else f"DIFF ({len(rep['diffs'])} sections)"
        print(
            f"{status}: pins={rep['pins_a']}/{rep['pins_b']} max_pad_edge={rep['max_pad_edge_um']} um "
            f"keepouts={rep['keepouts_a']}/{rep['keepouts_b']} max_ko_diff={rep['max_keepout_diff_um']} um"
        )
    return 0 if rep["equal"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
