#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Native KiCad + exact-geometry oracle for plan item 16 / roadmap step 26.

Distinguishes a genuine post-route via reduction (preserved copper connectivity across
every pad of every net, zero new DRC/clearance violations, strict via or length win) from
a mere lower via count that silently disconnects a net (deleted via leaving an open layer
bridge, single-layer SMD pad treated as a through-hole layer switch, endpoint gap, or
dropped branch) or violates copper/keepout/edge/hole clearances.

Two independent verification paths:
  1. Pure-Python exact 2D/layer geometry oracle (`evaluate_dsn_ses_pair`):
     Reads Specctra `.dsn` + `.ses` directly (no KiCad needed). Mirrors `copper_connected()`
     from `tests/route_checks.hpp` (plated TH pads unite their layers; single-layer SMD pads
     do NOT bridge layers; vias bridge only their spanned layers) and `verify_routes()` from
     `src/verify.cpp` (`+10 um` margin to pads/keepouts/edge/holes, `+1 um` routed-to-routed).
  2. Native KiCad 10 oracle (`evaluate_kicad_native`):
     Imports `before.ses` and `after.ses` into temporary copies of the fixture `.kicad_pcb`
     (with `.kicad_pro`), checks native `pcbnew` connectivity (`BuildConnectivity()`) and
     `kicad-cli pcb drc --format json --severity-all`, and verifies agreement with the
     geometry oracle.

Sub-commands:
  check-pair --dsn BOARD.dsn --before BEFORE.ses --after AFTER.ses [--pcb BOARD.kicad_pcb]
  verify-fixtures [--fixtures-dir DIR] [--native]
"""
import argparse
import json
import math
import os
import shutil
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", "..", ".."))
TOOLS = os.path.join(ROOT, "tools")
if TOOLS not in sys.path:
    sys.path.insert(0, TOOLS)

from make_fixtures import MIN_ANNULUS_MM, MIN_DRILL_MM, MIN_VIA_DIAMETER_MM

import compare_routes as cr  # noqa: E402
import kicad_roundtrip as kr  # noqa: E402
import session_copper as sc  # noqa: E402

UNIT_UM = {"um": 1.0, "mm": 1000.0, "cm": 10000.0, "mil": 25.4, "inch": 25400.0}
TOUCH_TOL_UM = 1e-3  # 1 nm touch tolerance for connectivity
CLEARANCE_TOL_UM = 1e-3  # 1 nm numerical tolerance, matching src/verify.cpp
ZERO_GAP_UM = 1e-6  # matching kr::kZeroGap


# ---------------------------------------------------------------------------------------------
# Exact 2D shape primitives (micrometres, DSN y-up coordinates)
# ---------------------------------------------------------------------------------------------

def _seg_point_dist(px, py, ax, ay, bx, by):
    dx, dy = bx - ax, by - ay
    n2 = dx * dx + dy * dy
    t = 0.0 if n2 == 0.0 else max(0.0, min(1.0, ((px - ax) * dx + (py - ay) * dy) / n2))
    return math.hypot(px - (ax + t * dx), py - (ay + t * dy))


def _orient(ax, ay, bx, by, cx, cy):
    v = (bx - ax) * (cy - ay) - (by - ay) * (cx - ax)
    if abs(v) <= 1e-12:
        return 0
    return 1 if v > 0.0 else -1


def _on_segment(px, py, ax, ay, bx, by):
    return (
        min(ax, bx) - 1e-9 <= px <= max(ax, bx) + 1e-9
        and min(ay, by) - 1e-9 <= py <= max(ay, by) + 1e-9
    )


def _seg_seg_dist(ax, ay, bx, by, cx, cy, dx, dy):
    o1 = _orient(ax, ay, bx, by, cx, cy)
    o2 = _orient(ax, ay, bx, by, dx, dy)
    o3 = _orient(cx, cy, dx, dy, ax, ay)
    o4 = _orient(cx, cy, dx, dy, bx, by)
    if o1 != o2 and o3 != o4:
        return 0.0
    if o1 == 0 and _on_segment(cx, cy, ax, ay, bx, by):
        return 0.0
    if o2 == 0 and _on_segment(dx, dy, ax, ay, bx, by):
        return 0.0
    if o3 == 0 and _on_segment(ax, ay, cx, cy, dx, dy):
        return 0.0
    if o4 == 0 and _on_segment(bx, by, cx, cy, dx, dy):
        return 0.0
    return min(
        _seg_point_dist(ax, ay, cx, cy, dx, dy),
        _seg_point_dist(bx, by, cx, cy, dx, dy),
        _seg_point_dist(cx, cy, ax, ay, bx, by),
        _seg_point_dist(dx, dy, ax, ay, bx, by),
    )


def point_in_polygon(px, py, pts):
    """Even-odd point-in-polygon test; boundary counts as inside."""
    if len(pts) < 3:
        return False
    for i in range(len(pts)):
        ax, ay = pts[i]
        bx, by = pts[(i + 1) % len(pts)]
        if _seg_point_dist(px, py, ax, ay, bx, by) <= 1e-9:
            return True
    inside = False
    j = len(pts) - 1
    for i in range(len(pts)):
        xi, yi = pts[i]
        xj, yj = pts[j]
        if (yi > py) != (yj > py) and px < (xj - xi) * (py - yi) / (yj - yi) + xi:
            inside = not inside
        j = i
    return inside


def _point_poly_dist(px, py, pts):
    if point_in_polygon(px, py, pts):
        return 0.0
    return min(
        _seg_point_dist(px, py, pts[i][0], pts[i][1], pts[(i + 1) % len(pts)][0], pts[(i + 1) % len(pts)][1])
        for i in range(len(pts))
    )


def _seg_poly_dist(ax, ay, bx, by, pts):
    if point_in_polygon(ax, ay, pts) or point_in_polygon(bx, by, pts):
        return 0.0
    return min(
        _seg_seg_dist(ax, ay, bx, by, pts[i][0], pts[i][1], pts[(i + 1) % len(pts)][0], pts[(i + 1) % len(pts)][1])
        for i in range(len(pts))
    )


def _poly_poly_dist(pa, pb):
    if any(point_in_polygon(x, y, pb) for x, y in pa) or any(point_in_polygon(x, y, pa) for x, y in pb):
        return 0.0
    best = math.inf
    for i in range(len(pa)):
        ax, ay = pa[i]
        bx, by = pa[(i + 1) % len(pa)]
        for j in range(len(pb)):
            cx, cy = pb[j]
            dx, dy = pb[(j + 1) % len(pb)]
            d = _seg_seg_dist(ax, ay, bx, by, cx, cy, dx, dy)
            if d < best:
                best = d
    return best


def shape_circle(cx, cy, r):
    return {"kind": "circle", "a": (float(cx), float(cy)), "r": float(r)}


def shape_capsule(ax, ay, bx, by, r):
    return {"kind": "capsule", "a": (float(ax), float(ay)), "b": (float(bx), float(by)), "r": float(r)}


def shape_polygon(pts, r=0.0):
    return {"kind": "polygon", "pts": [(float(x), float(y)) for x, y in pts], "r": float(r)}


def shape_rect(x0, y0, x1, y1):
    lo_x, hi_x = min(x0, x1), max(x0, x1)
    lo_y, hi_y = min(y0, y1), max(y0, y1)
    return shape_polygon([(lo_x, lo_y), (hi_x, lo_y), (hi_x, hi_y), (lo_x, hi_y)], 0.0)


def dist_point_shape(px, py, s):
    k = s["kind"]
    if k == "circle":
        return max(0.0, math.hypot(px - s["a"][0], py - s["a"][1]) - s["r"])
    if k == "capsule":
        return max(0.0, _seg_point_dist(px, py, s["a"][0], s["a"][1], s["b"][0], s["b"][1]) - s["r"])
    if k == "polygon":
        return max(0.0, _point_poly_dist(px, py, s["pts"]) - s["r"])
    raise ValueError(f"unknown shape kind: {k}")


def dist_shape_shape(a, b):
    ka, kb = a["kind"], b["kind"]
    if ka == "circle" and kb == "circle":
        return max(0.0, math.hypot(a["a"][0] - b["a"][0], a["a"][1] - b["a"][1]) - a["r"] - b["r"])
    if ka == "circle" and kb == "capsule":
        return max(0.0, _seg_point_dist(a["a"][0], a["a"][1], b["a"][0], b["a"][1], b["b"][0], b["b"][1]) - a["r"] - b["r"])
    if ka == "capsule" and kb == "circle":
        return dist_shape_shape(b, a)
    if ka == "capsule" and kb == "capsule":
        d = _seg_seg_dist(a["a"][0], a["a"][1], a["b"][0], a["b"][1], b["a"][0], b["a"][1], b["b"][0], b["b"][1])
        return max(0.0, d - a["r"] - b["r"])
    if ka == "circle" and kb == "polygon":
        return max(0.0, _point_poly_dist(a["a"][0], a["a"][1], b["pts"]) - a["r"] - b["r"])
    if ka == "polygon" and kb == "circle":
        return dist_shape_shape(b, a)
    if ka == "capsule" and kb == "polygon":
        return max(0.0, _seg_poly_dist(a["a"][0], a["a"][1], a["b"][0], a["b"][1], b["pts"]) - a["r"] - b["r"])
    if ka == "polygon" and kb == "capsule":
        return dist_shape_shape(b, a)
    if ka == "polygon" and kb == "polygon":
        return max(0.0, _poly_poly_dist(a["pts"], b["pts"]) - a["r"] - b["r"])
    raise ValueError(f"unsupported shape pair: {ka}, {kb}")


def _xform_point(px, py, ox, oy, rot_deg=0.0, mirror_x=False):
    if mirror_x:
        px = -px
    if rot_deg:
        rad = math.radians(rot_deg)
        c, s = math.cos(rad), math.sin(rad)
        px, py = px * c - py * s, px * s + py * c
    return px + ox, py + oy


def _xform_shape(sh, ox, oy, rot_deg=0.0, mirror_x=False):
    k = sh["kind"]
    if k == "circle":
        nx, ny = _xform_point(sh["a"][0], sh["a"][1], ox, oy, rot_deg, mirror_x)
        return shape_circle(nx, ny, sh["r"])
    if k == "capsule":
        ax, ay = _xform_point(sh["a"][0], sh["a"][1], ox, oy, rot_deg, mirror_x)
        bx, by = _xform_point(sh["b"][0], sh["b"][1], ox, oy, rot_deg, mirror_x)
        return shape_capsule(ax, ay, bx, by, sh["r"])
    if k == "polygon":
        return shape_polygon(
            [_xform_point(x, y, ox, oy, rot_deg, mirror_x) for x, y in sh["pts"]],
            sh["r"],
        )
    raise ValueError(f"unknown shape kind: {k}")


# ---------------------------------------------------------------------------------------------
# Specctra DSN & SES readers (in um, DSN y-up coordinates)
# ---------------------------------------------------------------------------------------------

def _find_child(node, head):
    for item in node[1:]:
        if isinstance(item, list) and item and item[0] == head:
            return item
    return None


def _find_all(node, head):
    return [item for item in node[1:] if isinstance(item, list) and item and item[0] == head]


def _parse_coords(node, first, scale):
    pts = []
    i = first
    while i + 1 < len(node) and isinstance(node[i], str) and isinstance(node[i + 1], str):
        try:
            x, y = float(node[i]) * scale, float(node[i + 1]) * scale
        except ValueError:
            break
        pts.append((x, y))
        i += 2
    return pts


def _parse_shape_node(sn, scale):
    head = sn[0]
    layer = sn[1]
    if head == "circle":
        diam = float(sn[2]) * scale
        cx = float(sn[3]) * scale if len(sn) >= 5 else 0.0
        cy = float(sn[4]) * scale if len(sn) >= 5 else 0.0
        return layer, [shape_circle(cx, cy, diam / 2.0)]
    if head == "rect":
        x0, y0, x1, y1 = [float(sn[k]) * scale for k in (2, 3, 4, 5)]
        return layer, [shape_rect(x0, y0, x1, y1)]
    if head == "polygon":
        w = float(sn[2]) * scale
        pts = _parse_coords(sn, 3, scale)
        if len(pts) >= 2 and pts[0] == pts[-1]:
            pts = pts[:-1]
        return layer, [shape_polygon(pts, w / 2.0)] if len(pts) >= 3 else []
    if head in ("path", "polyline_path"):
        w = float(sn[2]) * scale
        pts = _parse_coords(sn, 3, scale)
        if len(pts) == 1:
            return layer, [shape_circle(pts[0][0], pts[0][1], w / 2.0)]
        return layer, [shape_capsule(a[0], a[1], b[0], b[1], w / 2.0) for a, b in zip(pts, pts[1:])]
    return layer, []


def _parse_rule(rule_node, scale, default_w, default_c):
    w, c = default_w, default_c
    if rule_node is None:
        return w, c
    for item in rule_node[1:]:
        if not isinstance(item, list) or len(item) < 2:
            continue
        if item[0] == "width":
            w = float(item[1]) * scale
        elif item[0] == "clearance" and len(item) == 2:
            c = float(item[1]) * scale
    return w, c


def parse_dsn(dsn_text):
    """Parse a Specctra DSN into a self-contained geometric board dict (units: um, y-up)."""
    roots = sc.tree(dsn_text)
    if not roots or not isinstance(roots[0], list) or roots[0][0].lower() != "pcb":
        raise ValueError("not a Specctra DSN: expected (pcb ...)")
    root = roots[0]

    res_unit, res_val = sc.resolution(dsn_text)
    unit_node = _find_child(root, "unit")
    coord_unit = unit_node[1] if unit_node and len(unit_node) > 1 else res_unit
    if coord_unit not in UNIT_UM:
        raise ValueError(f"unsupported DSN unit: {coord_unit}")
    scale = UNIT_UM[coord_unit]

    structure = _find_child(root, "structure")
    if structure is None:
        raise ValueError("missing (structure ...)")
    layers = [l[1] for l in _find_all(structure, "layer") if len(l) > 1]
    if not layers:
        raise ValueError("no copper layers in DSN")
    layer_idx = {name: i for i, name in enumerate(layers)}

    def resolve_layers(name):
        if name in ("signal", "power"):
            return [-1]
        return [layer_idx[name]] if name in layer_idx else []

    boundaries = []
    for bnode in _find_all(structure, "boundary"):
        for item in bnode[1:]:
            if isinstance(item, list) and item and item[0] in ("path", "polygon"):
                pts = _parse_coords(item, 3, scale)
                if len(pts) >= 2 and pts[0] == pts[-1]:
                    pts = pts[:-1]
                if len(pts) >= 3:
                    boundaries.append(pts)

    default_w, default_c = _parse_rule(_find_child(structure, "rule"), scale, 250.0, 200.0)

    keepouts = []
    for kname, kind in (("keepout", "all"), ("via_keepout", "via"), ("wire_keepout", "wire")):
        for ko in _find_all(structure, kname):
            for sub in ko[1:]:
                if isinstance(sub, list) and sub and sub[0] in ("circle", "rect", "polygon", "path", "polyline_path"):
                    lname, shs = _parse_shape_node(sub, scale)
                    for l in resolve_layers(lname):
                        for sh in shs:
                            keepouts.append({"kind": kind, "layer": l, "shape": sh})

    padstacks = {}
    images = {}
    lib = _find_child(root, "library")
    if lib is not None:
        for ps in _find_all(lib, "padstack"):
            if len(ps) < 2:
                continue
            shapes = []
            for sh_node in _find_all(ps, "shape"):
                if len(sh_node) >= 2 and isinstance(sh_node[1], list):
                    lname, shs = _parse_shape_node(sh_node[1], scale)
                    for sh in shs:
                        shapes.append((lname, sh))
            padstacks[ps[1]] = shapes
        for img in _find_all(lib, "image"):
            if len(img) < 2:
                continue
            pins = []
            for pin in _find_all(img, "pin"):
                if len(pin) < 5:
                    continue
                ps_name = pin[1]
                idx = 2
                pin_rot = 0.0
                if isinstance(pin[idx], list) and pin[idx] and pin[idx][0] == "rotate":
                    pin_rot = float(pin[idx][1])
                    idx += 1
                pin_id = pin[idx]
                px, py = float(pin[idx + 1]) * scale, float(pin[idx + 2]) * scale
                pins.append({"padstack": ps_name, "id": pin_id, "rot": pin_rot, "pos": (px, py)})
            images[img[1]] = pins

    vias_lib = {}
    for ps_name, shapes in padstacks.items():
        circs = [(ln, sh) for ln, sh in shapes if sh["kind"] == "circle"]
        if not circs:
            continue
        spanned = set()
        diameters = {sh["r"] * 2.0 for ln, sh in circs}
        for ln, sh in circs:
            for l in resolve_layers(ln):
                if l == -1:
                    spanned.update(range(len(layers)))
                else:
                    spanned.add(l)
        if spanned:
            dr_nm = sc.drill_nm(ps_name)
            vias_lib[ps_name] = {
                "name": ps_name,
                "diameter": max(diameters),
                "uniform": len(diameters) == 1,
                "drill": (dr_nm / 1000.0) if dr_nm is not None else 0.0,
                "layers": sorted(spanned),
            }

    pads = []
    pad_lookup = {}
    placement = _find_child(root, "placement")
    if placement is not None:
        nl = len(layers)
        for comp in _find_all(placement, "component"):
            if len(comp) < 2 or comp[1] not in images:
                continue
            pins = images[comp[1]]
            for pl in _find_all(comp, "place"):
                atoms = [a for a in pl[1:] if isinstance(a, str)]
                if len(atoms) < 3:
                    continue
                ref = atoms[0]
                cx, cy = float(atoms[1]) * scale, float(atoms[2]) * scale
                back = len(atoms) > 3 and atoms[3] == "back"
                rot = float(atoms[4]) if len(atoms) > 4 else 0.0
                for pin in pins:
                    ppos = _xform_point(pin["pos"][0], pin["pos"][1], cx, cy, rot, back)
                    copper = []
                    for lname, sh in padstacks.get(pin["padstack"], ()):
                        local = _xform_shape(sh, pin["pos"][0], pin["pos"][1], pin["rot"], False)
                        world = _xform_shape(local, cx, cy, rot, back)
                        for l in resolve_layers(lname):
                            if l == -1:
                                for li in range(nl):
                                    copper.append({"layer": li, "shape": world})
                            else:
                                ll = (nl - 1 - l) if back else l
                                copper.append({"layer": ll, "shape": world})
                    pad_idx = len(pads)
                    pad_layers = sorted({c["layer"] for c in copper})
                    pads.append({
                        "ref": ref,
                        "pin": pin["id"],
                        "key": f"{ref}-{pin['id']}",
                        "pos": ppos,
                        "copper": copper,
                        "layers": pad_layers,
                        "net": None,
                    })
                    pad_lookup.setdefault((ref, pin["id"]), []).append(pad_idx)

    nets = {}
    network = _find_child(root, "network")
    if network is not None:
        for nnode in _find_all(network, "net"):
            if len(nnode) < 2:
                continue
            nname = nnode[1]
            pnode = _find_child(nnode, "pins")
            npads = []
            if pnode is not None:
                for tok in pnode[1:]:
                    if not isinstance(tok, str):
                        continue
                    found = []
                    for pos in [i for i, ch in enumerate(tok) if ch == "-"]:
                        ref, pin = tok[:pos], tok[pos + 1:]
                        if (ref, pin) in pad_lookup:
                            found = pad_lookup[(ref, pin)]
                            break
                    for pi in found:
                        pads[pi]["net"] = nname
                        npads.append(pi)
            nets[nname] = {
                "name": nname,
                "pads": npads,
                "width": default_w,
                "clearance": default_c,
            }
        for cnode in _find_all(network, "class"):
            if len(cnode) < 2:
                continue
            cw, cc = _parse_rule(_find_child(cnode, "rule"), scale, default_w, default_c)
            for tok in cnode[2:]:
                if isinstance(tok, str) and tok in nets:
                    nets[tok]["width"] = cw
                    nets[tok]["clearance"] = cc

    return {
        "layers": layers,
        "layer_idx": layer_idx,
        "boundaries": boundaries,
        "keepouts": keepouts,
        "vias_lib": vias_lib,
        "pads": pads,
        "nets": nets,
        "default_width": default_w,
        "default_clearance": default_c,
    }


def parse_ses(ses_text, board):
    """Parse a Specctra SES into per-net routed wires and vias (units: um, y-up)."""
    unit, val = sc.resolution(ses_text)
    if unit not in UNIT_UM:
        raise ValueError(f"unsupported SES unit: {unit}")
    to_um = UNIT_UM[unit] / val
    layer_idx = board["layer_idx"]

    ses_vias = dict(board["vias_lib"])
    lib = sc.section(ses_text, "library_out")
    if lib:
        for node in sc.tree(lib)[0][1:]:
            if not isinstance(node, list) or not node or node[0] != "padstack" or len(node) < 2:
                continue
            ps_name = node[1]
            spanned = set()
            diameters = set()
            for sh_node in _find_all(node, "shape"):
                if len(sh_node) >= 2 and isinstance(sh_node[1], list) and sh_node[1][0] == "circle":
                    circ = sh_node[1]
                    lname = circ[1]
                    diameters.add(float(circ[2]) * to_um)
                    if lname in layer_idx:
                        spanned.add(layer_idx[lname])
                    elif lname in ("signal", "power"):
                        spanned.update(range(len(board["layers"])))
            if spanned:
                dr_nm = sc.drill_nm(ps_name)
                ses_vias[ps_name] = {
                    "name": ps_name,
                    "diameter": max(diameters),
                    "uniform": len(diameters) == 1,
                    "drill": (dr_nm / 1000.0) if dr_nm is not None else 0.0,
                    "layers": sorted(spanned),
                }

    routed = {name: {"wires": [], "vias": []} for name in board["nets"]}
    net_out = sc.section(ses_text, "network_out")
    if net_out:
        for node in sc.tree(net_out)[0][1:]:
            if not isinstance(node, list) or not node or node[0] != "net" or len(node) < 2:
                continue
            nname = node[1]
            entry = routed.setdefault(nname, {"wires": [], "vias": []})
            for sub in node[2:]:
                if not isinstance(sub, list) or not sub:
                    continue
                if sub[0] == "wire" and len(sub) >= 2 and isinstance(sub[1], list):
                    p = sub[1]
                    if p[0] in ("path", "polyline_path") and len(p) >= 7:
                        lname = p[1]
                        if lname not in layer_idx:
                            raise ValueError(f"wire on unknown layer {lname!r} in net {nname!r}")
                        w = float(p[2]) * to_um
                        pts = _parse_coords(p, 3, to_um)
                        if len(pts) >= 2:
                            entry["wires"].append({"layer": layer_idx[lname], "width": w, "pts": pts})
                elif sub[0] == "via" and len(sub) >= 4:
                    ps_name = sub[1]
                    if ps_name not in ses_vias:
                        raise ValueError(f"unknown via padstack {ps_name!r} in net {nname!r}")
                    vx, vy = float(sub[2]) * to_um, float(sub[3]) * to_um
                    spec = ses_vias[ps_name]
                    if not spec["uniform"]:
                        raise ValueError(f"fixture oracle requires uniform circular via copper: {ps_name!r}")
                    entry["vias"].append({
                        "padstack": ps_name,
                        "pos": (vx, vy),
                        "diameter": spec["diameter"],
                        "drill": spec["drill"],
                        "layers": list(spec["layers"]),
                    })
    return routed


# ---------------------------------------------------------------------------------------------
# Geometry Oracle: connectivity (copper_connected), DRC clearance, via causes, quality metrics
# ---------------------------------------------------------------------------------------------

def _via_dimension_errors(via):
    diameter, drill = via["diameter"], via["drill"]
    for kind, dimension, minimum_mm in (
        ("via_diameter", diameter, MIN_VIA_DIAMETER_MM),
        ("drill_diameter", drill, MIN_DRILL_MM),
        ("annular_width", (diameter - drill) / 2, MIN_ANNULUS_MM),
    ):
        if not math.isfinite(dimension) or dimension < minimum_mm * 1000:
            yield kind


def analyze_net_connectivity(board, net_name, net_route):
    """Exact copper connectivity for one net (mirrors tests/route_checks.hpp copper_connected()).

    A pad's shapes across layers are plated as one conductor (so a through-hole pad bridges
    layers, whereas a single-layer SMD pad ONLY touches copper on its single layer).
    A via bridges ONLY the layers in its padstack span.
    """
    net = board["nets"][net_name]
    pad_indices = net["pads"]
    items = []  # {"layers": frozenset, "shape": shape, "pad_slot": int (-1 if not pad), "kind": str, "smd_pad": bool}
    for slot, pi in enumerate(pad_indices):
        pad = board["pads"][pi]
        is_smd = len(pad["layers"]) == 1
        for cs in pad["copper"]:
            items.append({
                "layers": frozenset([cs["layer"]]),
                "shape": cs["shape"],
                "pad_slot": slot,
                "kind": "pad",
                "smd_pad": is_smd,
            })
    for w in net_route["wires"]:
        for a, b in zip(w["pts"], w["pts"][1:]):
            items.append({
                "layers": frozenset([w["layer"]]),
                "shape": shape_capsule(a[0], a[1], b[0], b[1], w["width"] / 2.0),
                "pad_slot": -1,
                "kind": "wire",
                "smd_pad": False,
            })
    for v in net_route["vias"]:
        if any(_via_dimension_errors(v)):
            continue
        items.append({
            "layers": frozenset(v["layers"]),
            "shape": shape_circle(v["pos"][0], v["pos"][1], v["diameter"] / 2.0),
            "pad_slot": -1,
            "kind": "via",
            "smd_pad": False,
        })

    uf = cr.UnionFind()
    for i in range(len(items)):
        uf.find(i)

    # One pad's copper shapes (plated through-hole) form one conductor.
    first_for_pad = {}
    for i, it in enumerate(items):
        slot = it["pad_slot"]
        if slot >= 0:
            if slot not in first_for_pad:
                first_for_pad[slot] = i
            else:
                uf.union(i, first_for_pad[slot])

    # Touching copper on any shared layer unites conductors.
    for i in range(len(items)):
        a = items[i]
        for j in range(i + 1, len(items)):
            b = items[j]
            if not (a["layers"] & b["layers"]):
                continue
            if dist_shape_shape(a["shape"], b["shape"]) <= TOUCH_TOL_UM:
                uf.union(i, j)

    island_map = {}
    for slot, pi in enumerate(pad_indices):
        root = uf.find(first_for_pad[slot]) if slot in first_for_pad else f"empty_{slot}"
        island_map.setdefault(root, []).append(board["pads"][pi]["key"])
    islands_list = sorted(sorted(g) for g in island_map.values())

    conns_req = max(0, len(pad_indices) - 1)
    conns_routed = len(pad_indices) - len(islands_list) if pad_indices else 0
    connected = len(islands_list) <= 1

    # Diagnose WHY a net is disconnected when connected == False.
    failure_causes = []
    if not connected:
        # 1. Check for XY-overlapping items in DIFFERENT connected components on DIFFERENT layers.
        has_smd_switch = False
        has_layer_bridge = False
        for i in range(len(items)):
            a = items[i]
            for j in range(i + 1, len(items)):
                b = items[j]
                if uf.find(i) == uf.find(j):
                    continue
                if a["layers"] & b["layers"]:
                    continue
                if dist_shape_shape(a["shape"], b["shape"]) <= TOUCH_TOL_UM:
                    if a["smd_pad"] or b["smd_pad"]:
                        has_smd_switch = True
                    else:
                        has_layer_bridge = True
        if has_smd_switch:
            failure_causes.append("disconnected_smd_layer_switch")
        if has_layer_bridge:
            failure_causes.append("disconnected_layer_bridge")
        # 2. Check for near-miss same-layer gap (within 1000 um) between different components.
        if not failure_causes:
            min_same_layer_gap = math.inf
            for i in range(len(items)):
                a = items[i]
                for j in range(i + 1, len(items)):
                    b = items[j]
                    if uf.find(i) == uf.find(j):
                        continue
                    if not (a["layers"] & b["layers"]):
                        continue
                    if a["kind"] == "pad" and b["kind"] == "pad":
                        continue
                    d = dist_shape_shape(a["shape"], b["shape"])
                    if TOUCH_TOL_UM < d < min_same_layer_gap:
                        min_same_layer_gap = d
            if min_same_layer_gap <= 1000.0:
                failure_causes.append("disconnected_gap")
            else:
                failure_causes.append("dropped_branch")

    # Floating copper (wires/vias in components containing no pad).
    pad_roots = {uf.find(i) for i in first_for_pad.values()}
    floating_copper = sum(1 for i, it in enumerate(items) if it["pad_slot"] < 0 and uf.find(i) not in pad_roots)

    return {
        "net": net_name,
        "pads": len(pad_indices),
        "connections_required": conns_req,
        "connections_routed": conns_routed,
        "copper_connected": connected,
        "islands": islands_list,
        "floating_copper_items": floating_copper,
        "failure_causes": failure_causes,
    }


def _inside_board(px, py, boundaries):
    if not boundaries:
        return True
    return sum(1 for poly in boundaries if point_in_polygon(px, py, poly)) % 2 == 1


def _dist_to_boundaries(shape, boundaries):
    best = math.inf
    for poly in boundaries:
        for i in range(len(poly)):
            ax, ay = poly[i]
            bx, by = poly[(i + 1) % len(poly)]
            edge = shape_capsule(ax, ay, bx, by, 0.0)
            d = dist_shape_shape(shape, edge)
            if d < best:
                best = d
    return best


def verify_geometry_drc(
    board,
    routed,
    clearance_margin_um=10.0,
    routed_margin_um=1.0,
    edge_clearance_um=500.0,
    hole_clearance_um=250.0,
    hole_to_hole_um=250.0,
):
    """Exact clearance & DRC check mirroring src/verify.cpp and AGENTS.md margins."""
    violations = []
    ritems = []  # routed copper items

    for nname, nr in sorted(routed.items()):
        net = board["nets"].get(nname)
        base_c = net["clearance"] if net else board["default_clearance"]
        base_w = net["width"] if net else board["default_width"]
        for w in nr["wires"]:
            if w["width"] < base_w - CLEARANCE_TOL_UM:
                violations.append({
                    "kind": "track_width",
                    "net_a": nname,
                    "net_b": "",
                    "detail": f"width {w['width']:.2f} um < {base_w:.2f} um",
                })
            for a, b in zip(w["pts"], w["pts"][1:]):
                ritems.append({
                    "net": nname,
                    "layers": frozenset([w["layer"]]),
                    "via": False,
                    "shape": shape_capsule(a[0], a[1], b[0], b[1], w["width"] / 2.0),
                    "drill": 0.0,
                    "clearance": base_c,
                })
        for v in nr["vias"]:
            for kind in _via_dimension_errors(v):
                violations.append({"kind": kind, "net_a": nname, "net_b": "",
                                   "detail": f"diameter {v['diameter']} um, drill {v['drill']} um"})
            ritems.append({
                "net": nname,
                "layers": frozenset(v["layers"]),
                "via": True,
                "shape": shape_circle(v["pos"][0], v["pos"][1], v["diameter"] / 2.0),
                "drill": v["drill"],
                "clearance": base_c,
            })

    def too_close(d, need):
        return d < need - CLEARANCE_TOL_UM or d <= ZERO_GAP_UM

    # 1. Routed vs board outline, keepouts, pads
    for it in ritems:
        sh = it["shape"]
        if board["boundaries"]:
            probes = [sh["a"], sh["b"]] if sh["kind"] == "capsule" else [sh["a"]]
            if any(not _inside_board(px, py, board["boundaries"]) for px, py in probes):
                violations.append({
                    "kind": "outside_outline",
                    "net_a": it["net"],
                    "net_b": "<edge>",
                    "detail": "copper outside board outline",
                })
            else:
                ed = _dist_to_boundaries(sh, board["boundaries"])
                need_e = edge_clearance_um + clearance_margin_um
                if too_close(ed, need_e):
                    violations.append({
                        "kind": "edge_clearance",
                        "net_a": it["net"],
                        "net_b": "<edge>",
                        "detail": f"edge clearance {ed:.2f} um < {need_e:.2f} um",
                    })
        for ko in board["keepouts"]:
            if ko["kind"] == "wire" and it["via"]:
                continue
            if ko["kind"] == "via" and not it["via"]:
                continue
            if ko["layer"] >= 0 and ko["layer"] not in it["layers"]:
                continue
            d = dist_shape_shape(sh, ko["shape"])
            need = it["clearance"] + clearance_margin_um
            if too_close(d, need):
                violations.append({
                    "kind": "keepout",
                    "net_a": it["net"],
                    "net_b": "<keepout>",
                    "detail": f"keepout clearance {d:.2f} um < {need:.2f} um",
                })
        for pad in board["pads"]:
            pad_net = pad["net"] or ""
            pad_c = board["nets"][pad_net]["clearance"] if pad_net in board["nets"] else board["default_clearance"]
            multilayer_pad = len(pad["layers"]) > 1
            for cs in pad["copper"]:
                if cs["layer"] not in it["layers"]:
                    continue
                if pad_net == it["net"] and pad_net != "":
                    if it["via"] and multilayer_pad and dist_shape_shape(sh, cs["shape"]) < CLEARANCE_TOL_UM:
                        violations.append({
                            "kind": "via_in_th_pad",
                            "net_a": it["net"],
                            "net_b": pad["key"],
                            "detail": "via drilled into same-net through-hole pad",
                        })
                    continue
                d = dist_shape_shape(sh, cs["shape"])
                need = max(it["clearance"], pad_c) + clearance_margin_um
                if too_close(d, need):
                    violations.append({
                        "kind": "pad_clearance",
                        "net_a": it["net"],
                        "net_b": pad_net or pad["key"],
                        "detail": f"pad clearance {d:.2f} um < {need:.2f} um ({pad['key']})",
                    })
                elif it["via"] and it["drill"] > 0.0:
                    hd = dist_point_shape(sh["a"][0], sh["a"][1], cs["shape"])
                    hneed = it["drill"] / 2.0 + hole_clearance_um + clearance_margin_um
                    if hd < hneed - CLEARANCE_TOL_UM:
                        violations.append({
                            "kind": "hole_clearance",
                            "net_a": it["net"],
                            "net_b": pad_net or pad["key"],
                            "detail": f"via hole clearance {hd:.2f} um < {hneed:.2f} um",
                        })

    # 2. Routed vs routed
    for i in range(len(ritems)):
        a = ritems[i]
        for j in range(i + 1, len(ritems)):
            b = ritems[j]
            if not (a["layers"] & b["layers"]):
                continue
            if a["via"] and b["via"] and a["drill"] > 0.0 and b["drill"] > 0.0:
                cd = math.hypot(a["shape"]["a"][0] - b["shape"]["a"][0], a["shape"]["a"][1] - b["shape"]["a"][1])
                h2h = (a["drill"] + b["drill"]) / 2.0 + hole_to_hole_um + routed_margin_um
                if cd < h2h - CLEARANCE_TOL_UM:
                    violations.append({
                        "kind": "hole_to_hole",
                        "net_a": a["net"],
                        "net_b": b["net"],
                        "detail": f"via hole-to-hole {cd:.2f} um < {h2h:.2f} um",
                    })
                    continue
            if a["net"] == b["net"]:
                if a["via"] and b["via"]:
                    cd = math.hypot(a["shape"]["a"][0] - b["shape"]["a"][0], a["shape"]["a"][1] - b["shape"]["a"][1])
                    if cd < a["shape"]["r"] + b["shape"]["r"] - CLEARANCE_TOL_UM:
                        violations.append({
                            "kind": "overlapping_vias",
                            "net_a": a["net"],
                            "net_b": b["net"],
                            "detail": "overlapping same-net vias",
                        })
                continue
            d = dist_shape_shape(a["shape"], b["shape"])
            need = max(a["clearance"], b["clearance"]) + routed_margin_um
            if too_close(d, need):
                violations.append({
                    "kind": "copper_clearance",
                    "net_a": a["net"],
                    "net_b": b["net"],
                    "detail": f"routed clearance {d:.2f} um < {need:.2f} um",
                })
                continue
            for v, other in ((a, b), (b, a)):
                if v["via"] and v["drill"] > 0.0:
                    hd = dist_point_shape(v["shape"]["a"][0], v["shape"]["a"][1], other["shape"])
                    hneed = v["drill"] / 2.0 + hole_clearance_um + routed_margin_um
                    if hd < hneed - CLEARANCE_TOL_UM:
                        violations.append({
                            "kind": "hole_clearance",
                            "net_a": v["net"],
                            "net_b": other["net"],
                            "detail": f"via hole clearance {hd:.2f} um < {hneed:.2f} um",
                        })
                        break

    return violations


def _count_acute_angles(wires):
    """Count consecutive collinear/acute bends (< 89.5 deg) along routed polylines."""
    acute = 0
    for w in wires:
        pts = w["pts"]
        for k in range(1, len(pts) - 1):
            vx1, vy1 = pts[k - 1][0] - pts[k][0], pts[k - 1][1] - pts[k][1]
            vx2, vy2 = pts[k + 1][0] - pts[k][0], pts[k + 1][1] - pts[k][1]
            l1, l2 = math.hypot(vx1, vy1), math.hypot(vx2, vy2)
            if l1 <= 1e-6 or l2 <= 1e-6:
                continue
            cos_a = max(-1.0, min(1.0, (vx1 * vx2 + vy1 * vy2) / (l1 * l2)))
            deg = math.degrees(math.acos(cos_a))
            if deg < 89.5:
                acute += 1
    return acute


def analyze_route(board, routed, escape_mm=2.0, plane_nets=(), **drc_kwargs):
    """Full geometry report for one routed session on `board`."""
    per_net = {}
    total_req = total_routed = total_vias = total_segs = total_acute = 0
    total_um = 0.0
    layers_mm = {}
    via_cause_counts = {"th_only": 0, "escape": 0, "mid_route": 0}
    plane_set = set(plane_nets)

    for nname in sorted(board["nets"]):
        nr = routed.get(nname, {"wires": [], "vias": []})
        conn = analyze_net_connectivity(board, nname, nr)
        smd_pads = [board["pads"][pi] for pi in board["nets"][nname]["pads"] if len(board["pads"][pi]["layers"]) == 1]
        net_vias = len(nr["vias"])
        net_um = 0.0
        net_segs = 0
        for w in nr["wires"]:
            lname = board["layers"][w["layer"]]
            for a, b in zip(w["pts"], w["pts"][1:]):
                seg_um = math.hypot(b[0] - a[0], b[1] - a[1])
                net_um += seg_um
                layers_mm[lname] = layers_mm.get(lname, 0.0) + seg_um / 1000.0
                net_segs += 1
        net_acute = _count_acute_angles(nr["wires"])
        net_causes = {"th_only": 0, "escape": 0, "mid_route": 0}
        for v in nr["vias"]:
            if not smd_pads:
                cause = "th_only"
            elif min(math.hypot(v["pos"][0] - p["pos"][0], v["pos"][1] - p["pos"][1]) for p in smd_pads) <= escape_mm * 1000.0:
                cause = "escape"
            else:
                cause = "mid_route"
            net_causes[cause] += 1
            via_cause_counts[cause] += 1

        conn.update({
            "kind": "plane" if nname in plane_set else "signal",
            "vias": net_vias,
            "via_causes": net_causes,
            "segments": net_segs,
            "track_mm": round(net_um / 1000.0, 4),
            "acute_angles": net_acute,
        })
        per_net[nname] = conn
        total_req += conn["connections_required"]
        total_routed += conn["connections_routed"]
        total_vias += net_vias
        total_segs += net_segs
        total_acute += net_acute
        total_um += net_um

    violations = verify_geometry_drc(board, routed, **drc_kwargs)
    return {
        "connections_required": total_req,
        "connections_routed": total_routed,
        "unconnected": total_req - total_routed,
        "all_copper_connected": all(n["copper_connected"] for n in per_net.values()),
        "vias": total_vias,
        "via_causes": via_cause_counts,
        "segments": total_segs,
        "track_mm": round(total_um / 1000.0, 4),
        "layers_mm": {k: round(v, 4) for k, v in sorted(layers_mm.items())},
        "acute_angles": total_acute,
        "violations": violations,
        "drc_clean": len(violations) == 0,
        "nets": per_net,
    }


def evaluate_optimization(before, after):
    """Compare before/after route reports and distinguish genuine improvement from mere lower via count."""
    via_delta = after["vias"] - before["vias"]
    track_mm_delta = round(after["track_mm"] - before["track_mm"], 4)
    lower_via_count = via_delta < 0

    lost_nets = []
    failure_causes = []
    for nname, bn in sorted(before["nets"].items()):
        an = after["nets"][nname]
        if an["connections_routed"] < bn["connections_routed"] or (bn["copper_connected"] and not an["copper_connected"]):
            lost_nets.append(nname)
            failure_causes.extend(an["failure_causes"])

    before_valid = before["drc_clean"] and before["all_copper_connected"]
    connectivity_preserved = (
        before["all_copper_connected"] and after["all_copper_connected"]
        and len(lost_nets) == 0
        and after["connections_routed"] >= before["connections_routed"]
        and after["unconnected"] <= before["unconnected"]
    )
    drc_clean = after["drc_clean"]
    strictly_better_metric = (via_delta < 0) or (via_delta == 0 and track_mm_delta < -1e-4)
    genuine_improvement = before_valid and connectivity_preserved and drc_clean and strictly_better_metric

    if not before_valid:
        verdict = "reject_invalid_baseline"
    elif not connectivity_preserved:
        # Priority order for primary rejection label.
        for label in (
            "disconnected_smd_layer_switch",
            "disconnected_layer_bridge",
            "disconnected_gap",
            "dropped_branch",
        ):
            if label in failure_causes:
                verdict = f"reject_{label}"
                break
        else:
            verdict = "reject_disconnected"
    elif not drc_clean:
        verdict = "reject_drc_violation"
    elif via_delta < 0:
        verdict = "accept_via_reduction"
    elif via_delta == 0 and track_mm_delta < -1e-4:
        verdict = "accept_length_reduction"
    else:
        verdict = "reject_no_improvement"

    return {
        "before_valid": before_valid,
        "via_before": before["vias"],
        "via_after": after["vias"],
        "via_delta": via_delta,
        "lower_via_count": lower_via_count,
        "track_mm_before": before["track_mm"],
        "track_mm_after": after["track_mm"],
        "track_mm_delta": track_mm_delta,
        "connections_before": f"{before['connections_routed']}/{before['connections_required']}",
        "connections_after": f"{after['connections_routed']}/{after['connections_required']}",
        "connectivity_preserved": connectivity_preserved,
        "lost_nets": lost_nets,
        "failure_causes": sorted(set(failure_causes)),
        "drc_clean": drc_clean,
        "violation_count_after": len(after["violations"]),
        "genuine_improvement": genuine_improvement,
        "verdict": verdict,
    }


def evaluate_dsn_ses_pair(dsn_path, before_ses_path, after_ses_path, **drc_kwargs):
    """Run the offline geometry oracle on a (DSN, before.ses, after.ses) triple."""
    with open(dsn_path, encoding="utf-8") as f:
        board = parse_dsn(f.read())
    with open(before_ses_path, encoding="utf-8") as f:
        before_r = parse_ses(f.read(), board)
    with open(after_ses_path, encoding="utf-8") as f:
        after_r = parse_ses(f.read(), board)
    before = analyze_route(board, before_r, **drc_kwargs)
    after = analyze_route(board, after_r, **drc_kwargs)
    return {
        "before": before,
        "after": after,
        "comparison": evaluate_optimization(before, after),
    }


# ---------------------------------------------------------------------------------------------
# Native KiCad 10 oracle (requires pcbnew + kicad-cli)
# ---------------------------------------------------------------------------------------------

def kicad_available():
    try:
        import pcbnew  # noqa: F401
        return shutil.which("kicad-cli") is not None
    except Exception:  # noqa: BLE001
        return False


def _native_import_and_score(base_pcb, ses_path, out_pcb, workdir, tag):
    pcbnew = kr._pcbnew()
    shutil.copyfile(base_pcb, out_pcb)
    kr.copy_project_rules(base_pcb, out_pcb)
    board = pcbnew.LoadBoard(out_pcb)
    kr.apply_session(pcbnew, board, ses_path, refill=False)
    pcbnew.SaveBoard(out_pcb, board)

    drc_json = os.path.join(workdir, f"{tag}.drc.json")
    drc_res = kr.drc(out_pcb, drc_json)
    counts = kr.connection_counts(out_pcb, refill=False)
    dump = cr.load_board(out_pcb)
    stats = cr.board_stats(dump)
    per_net_islands = {
        name: len(cr.islands(net)) for name, net in dump["nets"].items() if len(net["pads"]) >= 2
    }
    return {
        "drc": drc_res,
        "unconnected": counts["unconnected"],
        "vias": stats["vias"],
        "track_mm": round(stats["track_mm"], 4),
        "segments": stats["segments"],
        "connections": stats["connections"],
        "routed": stats["routed"],
        "per_net_islands": per_net_islands,
    }


def _native_compare_scored(base_drc, before, after):
    new_before = kr.new_violations(before["drc"], base_drc)
    new_after = kr.new_violations(after["drc"], base_drc)
    via_delta = after["vias"] - before["vias"]
    track_delta = round(after["track_mm"] - before["track_mm"], 4)
    lost_nets = sorted(
        n for n, cnt in before["per_net_islands"].items()
        if after["per_net_islands"].get(n, cnt + 1) > cnt
    )
    def complete(score):
        return score["unconnected"] == 0 and all(n == 1 for n in score["per_net_islands"].values())

    before_valid = base_drc["violations"] == 0 and before["drc"]["violations"] == 0 and complete(before)
    connectivity_preserved = (complete(before) and complete(after)
                              and before["per_net_islands"].keys() == after["per_net_islands"].keys())
    drc_clean = after["drc"]["violations"] == 0
    strictly_better = (via_delta < 0) or (via_delta == 0 and track_delta < -1e-4)
    genuine_improvement = before_valid and connectivity_preserved and drc_clean and strictly_better

    if not before_valid:
        verdict = "reject_invalid_baseline"
    elif not connectivity_preserved:
        verdict = "reject_disconnected"
    elif not drc_clean:
        verdict = "reject_drc_violation"
    elif via_delta < 0:
        verdict = "accept_via_reduction"
    elif via_delta == 0 and track_delta < -1e-4:
        verdict = "accept_length_reduction"
    else:
        verdict = "reject_no_improvement"

    return {
        "before_valid": before_valid,
        "base_drc_violations": base_drc["violations"],
        "before_new_drc": len(new_before),
        "after_new_drc": len(new_after),
        "after_new_drc_types": sorted({s.split("|", 1)[0] for s in new_after}),
        "via_before": before["vias"],
        "via_after": after["vias"],
        "via_delta": via_delta,
        "unconnected_before": before["unconnected"],
        "unconnected_after": after["unconnected"],
        "lost_nets": lost_nets,
        "connectivity_preserved": connectivity_preserved,
        "drc_clean": drc_clean,
        "genuine_improvement": genuine_improvement,
        "verdict": verdict,
    }


def evaluate_kicad_native(base_pcb, before_ses_path, after_ses_path):
    """Run native KiCad 10 import + BuildConnectivity + DRC on before/after sessions."""
    with tempfile.TemporaryDirectory() as tmp:
        base_copy = os.path.join(tmp, "base.kicad_pcb")
        shutil.copyfile(base_pcb, base_copy)
        kr.copy_project_rules(base_pcb, base_copy)
        base_drc = kr.drc(base_copy, os.path.join(tmp, "base.drc.json"))

        before = _native_import_and_score(base_pcb, before_ses_path, os.path.join(tmp, "before.kicad_pcb"), tmp, "before")
        after = _native_import_and_score(base_pcb, after_ses_path, os.path.join(tmp, "after.kicad_pcb"), tmp, "after")
        return _native_compare_scored(base_drc, before, after)


def verify_fixtures(fixtures_dir=None, run_native=False):
    """Evaluate every scenario in fixtures/manifest.json with the geometry (and optional native) oracle."""
    fdir = fixtures_dir or os.path.join(HERE, "fixtures")
    with open(os.path.join(fdir, "manifest.json"), encoding="utf-8") as f:
        manifest = json.load(f)

    results = {}
    for fix in manifest["fixtures"]:
        fid = fix["id"]
        d = os.path.join(fdir, fid)
        dsn = os.path.join(d, fix["dsn"])
        pcb = os.path.join(d, fix["kicad_pcb"])
        before_ses = os.path.join(d, fix["before_ses"])
        scen_results = {}
        with tempfile.TemporaryDirectory() as tmp:
            base_drc = before_native = None
            if run_native:
                base_copy = os.path.join(tmp, "base.kicad_pcb")
                shutil.copyfile(pcb, base_copy)
                kr.copy_project_rules(pcb, base_copy)
                base_drc = kr.drc(base_copy, os.path.join(tmp, "base.drc.json"))
                before_native = _native_import_and_score(
                    pcb, before_ses, os.path.join(tmp, "before.kicad_pcb"), tmp, "before"
                )
            for scen in fix["scenarios"]:
                sid = scen["id"]
                after_ses = os.path.join(d, scen["after_ses"])
                geom = evaluate_dsn_ses_pair(dsn, before_ses, after_ses)
                entry = {
                    "expected": scen["expected"],
                    "geometry": geom["comparison"],
                    "before_valid": geom["comparison"]["before_valid"],
                }
                if run_native:
                    after_native = _native_import_and_score(
                        pcb, after_ses, os.path.join(tmp, f"{sid}.kicad_pcb"), tmp, sid
                    )
                    native = _native_compare_scored(base_drc, before_native, after_native)
                    entry["native"] = native
                    entry["before_valid"] &= native["before_valid"]
                    entry["oracle_agreement"] = (
                        native["via_before"] == geom["comparison"]["via_before"]
                        and native["via_after"] == geom["comparison"]["via_after"]
                        and native["connectivity_preserved"] == geom["comparison"]["connectivity_preserved"]
                        and native["drc_clean"] == geom["comparison"]["drc_clean"]
                        and native["genuine_improvement"] == geom["comparison"]["genuine_improvement"]
                    )
                scen_results[sid] = entry
        results[fid] = scen_results
    return results


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)

    cp = sub.add_parser("check-pair", help="Evaluate one before/after session pair.")
    cp.add_argument("--dsn", required=True)
    cp.add_argument("--before", required=True)
    cp.add_argument("--after", required=True)
    cp.add_argument("--pcb", help="Optional native .kicad_pcb to cross-check with KiCad 10.")

    vf = sub.add_parser("verify-fixtures", help="Verify all synthetic fixtures in fixtures/manifest.json.")
    vf.add_argument("--fixtures-dir", default=os.path.join(HERE, "fixtures"))
    vf.add_argument("--native", action="store_true", help="Also run native KiCad 10 pcbnew + kicad-cli DRC.")

    args = ap.parse_args(argv)
    if args.cmd == "check-pair":
        out = {"geometry": evaluate_dsn_ses_pair(args.dsn, args.before, args.after)["comparison"]}
        if args.pcb:
            out["native"] = evaluate_kicad_native(args.pcb, args.before, args.after)
        print(json.dumps(out, indent=2, sort_keys=True))
        return 0

    res = verify_fixtures(args.fixtures_dir, run_native=args.native)
    ok = True
    for fid, scens in res.items():
        for sid, entry in scens.items():
            exp = entry["expected"]
            got = entry["geometry"]
            if not entry["before_valid"]:
                ok = False
            for k in exp:
                if got[k] != exp[k]:
                    ok = False
            if args.native and not entry.get("oracle_agreement"):
                ok = False
    print(json.dumps(res, indent=2, sort_keys=True))
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
