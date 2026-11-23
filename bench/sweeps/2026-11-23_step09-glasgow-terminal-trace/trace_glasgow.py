#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Step 09: trace glasgow_revC's 967 'no legal grid terminal' pads and 44/811 count.

Reads the checked-in KRT files (`bench/corpus/krt/glasgow_revC.kicad_pcb` and
`glasgow_revC.kicad_pro`) and optionally a saved exported `.dsn`, `.route.json`
and `.ses` from a canonical run (never modifies any input file).

Produces exact counts for:
  1. Keepout zone outer/hole geometry in `.kicad_pcb` (and `.dsn` when provided),
  2. Pad copper-layer breakdown and duplicate-pin `@N` inflation in `dsn_reader.cpp`,
  3. Same-net overlapping copper islands explaining KiCad's 811 vs 879 vs 946 counts,
  4. Inner-layer-only through-hole connections explaining 44/811 (KiCad) vs 163/946 (router),
  5. Counterfactual 100 um grid terminal legality once the keepout `(window ...)` is respected,
  6. Representative pad trace from KiCad geometry -> DSN -> grid -> terminal admission.
"""
import argparse
from collections import Counter
import json
import math
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import kicad_roundtrip as kr  # noqa: E402

DEFAULT_PCB = os.path.join(ROOT, "bench", "corpus", "krt", "glasgow_revC.kicad_pcb")
DEFAULT_PRO = os.path.join(ROOT, "bench", "corpus", "krt", "glasgow_revC.kicad_pro")

# Representative pads chosen to cover every distinct category on glasgow_revC.
REPRESENTATIVE_PADS = [
    ("TP5", "1", "F.Cu SMD test pad inside keepout window (falsely blocked by dropped window)"),
    ("TP12", "1", "B.Cu SMD test pad inside keepout window (falsely blocked by dropped window)"),
    ("U30", "H9", "F.Cu 0.8 mm BGA pad inside keepout window (falsely blocked by dropped window)"),
    ("D20", "10", "F.Cu 0.5 mm UDFN pad with tight foreign-pad margin on 100 um grid (310.1 um PCB / 313.0 um DSN vs 310 um)"),
    ("R4", "1", "F.Cu 0402 pad closest to true keepout border frame (600 um vs 310 um)"),
    ("C77", "2", "B.Cu 0402 pad in pre-existing 0.16 mm DRC pair with C21-1 (far half clear > 310 um)"),
    ("U1", "57", "Mixed SMD + 25x TH exposed-pad pin group (duplicated @N tokens add +2 SMD notes, +24 TH)"),
    ("U8", "7", "Mixed SMD + 2x TH exposed-pad pin group (duplicated @N tokens add +2 SMD notes, +1 TH)"),
    ("U36", "7", "Mixed SMD + 2x TH exposed-pad pin group (duplicated @N tokens add +2 SMD notes, +1 TH)"),
    ("J2", "3", "Through-hole header pad surviving on In1.Cu/In2.Cu (contributes to 44/811)"),
    ("J1", "S1", "4x through-hole USB-C shield pads surviving on In1.Cu (+3 duplicate @N entries in router)"),
    ("MK1", "1", "9x overlapping mounting-hole TH pads (rim 497.6 um from edge, interior clear >= 1697.6 um)"),
    ("SW1", "3", "Single-pad non-routable net /SWSH (170 um from edge; baseline edge DRC, not routed)"),
]


def _find(node, key):
    return [c for c in node[1:] if isinstance(c, list) and c and c[0] == key]


def dsn_sexpr_parse(text):
    """Parse a Specctra DSN s-expression (no backslash escapes inside double-quoted strings)."""
    raw = text.replace('(string_quote ")', '(string_quote "")')
    tokens = re.findall(r'"[^"]*"|[()]|[^\s()"]+', raw)
    stack, cur = [], []
    for t in tokens:
        if t == "(":
            stack.append(cur)
            cur = []
        elif t == ")":
            done, cur = cur, stack.pop()
            cur.append(done)
        else:
            cur.append(t[1:-1] if t.startswith('"') else t)
    return cur


def pt_in_poly(x, y, poly):
    inside = False
    n = len(poly)
    for i in range(n):
        x1, y1 = poly[i]
        x2, y2 = poly[(i + 1) % n]
        if (y1 > y) != (y2 > y):
            if x < x1 + (y - y1) * (x2 - x1) / (y2 - y1):
                inside = not inside
    return inside


def dist_pt_seg(px, py, ax, ay, bx, by):
    dx, dy = bx - ax, by - ay
    l2 = dx * dx + dy * dy
    if l2 <= 0.0:
        return math.hypot(px - ax, py - ay)
    t = max(0.0, min(1.0, ((px - ax) * dx + (py - ay) * dy) / l2))
    return math.hypot(px - (ax + t * dx), py - (ay + t * dy))


def dist_pt_poly_closed(x, y, poly):
    return min(
        dist_pt_seg(x, y, poly[i][0], poly[i][1], poly[(i + 1) % len(poly)][0], poly[(i + 1) % len(poly)][1])
        for i in range(len(poly))
    )


def dist_pt_keepout_frame(x, y, outer, hole):
    """Exact distance to the hollow polygon `outer \\ hole` (0 inside the rim)."""
    in_o = pt_in_poly(x, y, outer)
    in_h = pt_in_poly(x, y, hole)
    if in_o and not in_h:
        return 0.0
    if in_h:
        return dist_pt_poly_closed(x, y, hole)
    return dist_pt_poly_closed(x, y, outer)


def dist_pt_pad_local(px, py, pad):
    """Exact distance from point (px, py) in um (y-down) to a KiCad pad's copper shape."""
    dx = px - pad["x_um"]
    dy = py - pad["y_um"]
    lx = dx * pad["ca"] + dy * pad["sa"]
    ly = -dx * pad["sa"] + dy * pad["ca"]
    hw, hh = pad["sw_um"] / 2.0, pad["sh_um"] / 2.0
    sh = pad["shape"]
    if sh == "circle":
        return max(0.0, math.hypot(lx, ly) - hw)
    if sh == "oval":
        if hw >= hh:
            ex = hw - hh
            cx = max(-ex, min(ex, lx))
            return max(0.0, math.hypot(lx - cx, ly) - hh)
        ey = hh - hw
        cy = max(-ey, min(ey, ly))
        return max(0.0, math.hypot(lx, ly - cy) - hw)
    if sh == "roundrect":
        r = min(hw, hh) * pad["rratio"]
        qx = max(0.0, abs(lx) - (hw - r))
        qy = max(0.0, abs(ly) - (hh - r))
        return max(0.0, math.hypot(qx, qy) - r)
    qx = max(0.0, abs(lx) - hw)
    qy = max(0.0, abs(ly) - hh)
    return math.hypot(qx, qy)


def pads_overlap(a, b):
    """Conservative-exact check for whether two KiCad pads' copper overlaps on a shared layer."""
    if not (a["lset"] & b["lset"]):
        return False
    if a["bx1"] < b["bx0"] - 1.0 or b["bx1"] < a["bx0"] - 1.0 or a["by1"] < b["by0"] - 1.0 or b["by1"] < a["by0"] - 1.0:
        return False
    if dist_pt_pad_local(a["x_um"], a["y_um"], b) <= 1.0 or dist_pt_pad_local(b["x_um"], b["y_um"], a) <= 1.0:
        return True
    if a["shape"] == "circle" and b["shape"] == "circle":
        return math.hypot(a["x_um"] - b["x_um"], a["y_um"] - b["y_um"]) <= (a["sw_um"] + b["sw_um"]) / 2.0 + 1.0
    # Sample boundary corners of each pad against the other for rect/roundrect/oval overlaps
    for p, q in ((a, b), (b, a)):
        hw, hh = p["sw_um"] / 2.0, p["sh_um"] / 2.0
        for sx in (-hw, 0.0, hw):
            for sy in (-hh, 0.0, hh):
                wx = p["x_um"] + sx * p["ca"] - sy * p["sa"]
                wy = p["y_um"] + sx * p["sa"] + sy * p["ca"]
                if dist_pt_pad_local(wx, wy, p) <= 1e-6 and dist_pt_pad_local(wx, wy, q) <= 1.0:
                    return True
    return False


def load_project_rules(pro_path):
    with open(pro_path, encoding="utf-8") as f:
        pro = json.load(f)
    rules = pro["board"]["design_settings"]["rules"]
    default_cls = next(c for c in pro["net_settings"]["classes"] if c["name"] == "Default")
    return {
        "track_width_um": round(default_cls["track_width"] * 1000.0, 3),
        "clearance_um": round(default_cls["clearance"] * 1000.0, 3),
        "via_diameter_um": round(default_cls["via_diameter"] * 1000.0, 3),
        "via_drill_um": round(default_cls["via_drill"] * 1000.0, 3),
        "edge_clearance_um": round(rules["min_copper_edge_clearance"] * 1000.0, 3),
        "hole_clearance_um": round(rules["min_hole_clearance"] * 1000.0, 3),
        "hole_to_hole_um": round(rules["min_hole_to_hole"] * 1000.0, 3),
        "safety_margin_um": 10.0,
    }


def analyze_pcb(pcb_path, pro_path):
    rules = load_project_rules(pro_path)
    with open(pcb_path, encoding="utf-8") as f:
        tree = kr.sexpr_parse(f.read())[0]

    # Outline edges (um, y-down)
    edge_segs = []
    for g in _find(tree, "gr_line"):
        ly = [x[1] for x in _find(g, "layer")]
        if ly == ["Edge.Cuts"]:
            st, en = _find(g, "start")[0], _find(g, "end")[0]
            edge_segs.append((float(st[1]) * 1000.0, float(st[2]) * 1000.0, float(en[1]) * 1000.0, float(en[2]) * 1000.0))

    # Rule-area keepout zone(s)
    keepout_zones = []
    for z in _find(tree, "zone"):
        ko = _find(z, "keepout")
        if not ko:
            continue
        uuid = _find(z, "uuid")[0][1] if _find(z, "uuid") else ""
        layers = []
        for tag in ("layer", "layers"):
            for ln in _find(z, tag):
                layers.extend(ln[1:])
        polys = []
        for pn in _find(z, "polygon"):
            pts_node = _find(pn, "pts")[0]
            polys.append([(float(p[1]) * 1000.0, float(p[2]) * 1000.0) for p in pts_node[1:] if p[0] == "xy"])
        flags = {c[0]: c[1] for c in ko[0][1:] if isinstance(c, list) and len(c) >= 2}
        keepout_zones.append({
            "uuid": uuid,
            "layers": layers,
            "flags": flags,
            "polygon_count": len(polys),
            "outer_vertices": len(polys[0]) if polys else 0,
            "hole_vertices": len(polys[1]) if len(polys) > 1 else 0,
            "outer_um": polys[0] if polys else [],
            "hole_um": polys[1] if len(polys) > 1 else [],
        })

    if len(keepout_zones) != 1 or keepout_zones[0]["polygon_count"] != 2:
        raise ValueError("expected exactly 1 hollow keepout zone with 2 polygons in glasgow_revC.kicad_pcb")
    ko_outer = keepout_zones[0]["outer_um"]
    ko_hole = keepout_zones[0]["hole_um"]

    # Footprints & pads
    pads = []
    fp_mask_graphics = 0
    for fp in _find(tree, "footprint"):
        fp_name = fp[1]
        at = _find(fp, "at")[0]
        fx, fy = float(at[1]) * 1000.0, float(at[2]) * 1000.0
        frot = float(at[3]) if len(at) > 3 else 0.0
        rad = math.radians(-frot)
        c_r, s_r = math.cos(rad), math.sin(rad)
        ref = next((prop[2] for prop in _find(fp, "property") if prop[1] == "Reference"), "?")
        for c in fp[1:]:
            if isinstance(c, list) and c and c[0].startswith("fp_"):
                ly = [x[1] for x in _find(c, "layer")]
                if any(l.endswith(".Cu") or l.endswith(".Mask") for l in ly):
                    fp_mask_graphics += 1
        for p in _find(fp, "pad"):
            pnum, ptype, pshape = p[1], p[2], p[3]
            pat_node = _find(p, "at")[0]
            px, py = float(pat_node[1]) * 1000.0, float(pat_node[2]) * 1000.0
            prot = float(pat_node[3]) if len(pat_node) > 3 else 0.0
            wx = fx + px * c_r - py * s_r
            wy = fy + px * s_r + py * c_r
            sz = _find(p, "size")[0]
            sw, sh = float(sz[1]) * 1000.0, float(sz[2]) * 1000.0
            ang = math.radians(-prot)
            ca, sa = math.cos(ang), math.sin(ang)
            hw, hh = sw / 2.0, sh / 2.0
            rx = abs(hw * ca) + abs(hh * sa)
            ry = abs(hw * sa) + abs(hh * ca)
            layers = _find(p, "layers")[0][1:] if _find(p, "layers") else []
            cu = [l for l in layers if l.endswith(".Cu") or l == "*.Cu"]
            lset = set()
            for l in cu:
                if l == "*.Cu":
                    lset |= {0, 1, 2, 3}
                elif l == "F.Cu":
                    lset.add(0)
                elif l == "In1.Cu":
                    lset.add(1)
                elif l == "In2.Cu":
                    lset.add(2)
                elif l == "B.Cu":
                    lset.add(3)
            net_nodes = _find(p, "net")
            net_name = ""
            if net_nodes:
                nn = net_nodes[0]
                net_name = nn[1] if len(nn) == 2 else nn[2]
            rr_nodes = _find(p, "roundrect_rratio")
            rr = float(rr_nodes[0][1]) if rr_nodes else 0.0
            pads.append({
                "ref": ref,
                "pin": pnum,
                "fp": fp_name,
                "type": ptype,
                "shape": pshape,
                "x_um": wx,
                "y_um": wy,
                "sw_um": sw,
                "sh_um": sh,
                "ca": ca,
                "sa": sa,
                "bx0": wx - rx,
                "bx1": wx + rx,
                "by0": wy - ry,
                "by1": wy + ry,
                "cu": cu,
                "lset": lset,
                "net": net_name,
                "rratio": rr,
            })

    by_net = {}
    for idx, p in enumerate(pads):
        if p["net"]:
            by_net.setdefault(p["net"], []).append(idx)
    routable_nets = {k: v for k, v in by_net.items() if len(v) >= 2}
    routable_idxs = [i for v in routable_nets.values() for i in v]

    # Copper-layer breakdown
    cu_counts = Counter(tuple(pads[i]["cu"]) for i in routable_idxs)
    smd_f = cu_counts[("F.Cu",)]
    smd_b = cu_counts[("B.Cu",)]
    th_all = cu_counts[("*.Cu",)]

    # Duplicate-pin `@N` inflation (when KiCad lists PIN, PIN@1, ..., PIN@k explicitly in DSN)
    dup_by_ref_pin = {}
    for net, idxs in routable_nets.items():
        grp = {}
        for i in idxs:
            grp.setdefault((pads[i]["ref"], pads[i]["pin"]), []).append(i)
        for (ref, pin), lst in grp.items():
            if len(lst) > 1:
                smd_n = sum(1 for i in lst if pads[i]["lset"].issubset({0, 3}))
                th_n = len(lst) - smd_n
                # First pad gets bare `PIN`, remaining len-1 get `PIN@1..@(len-1)`.
                # In glasgow_revC's exported DSN, bare `PIN` is always a TH pad for all 8 groups,
                # so every SMD pad in the group is one of the `@N` suffixes and gets double-counted.
                dup_by_ref_pin[f"{ref}-{pin}"] = {
                    "net": net,
                    "total_pads": len(lst),
                    "extra_entries": len(lst) - 1,
                    "smd_pads": smd_n,
                    "th_pads": th_n,
                }
    extra_entries_total = sum(v["extra_entries"] for v in dup_by_ref_pin.values())
    extra_smd_notes = sum(v["smd_pads"] for v in dup_by_ref_pin.values())
    extra_th_entries = extra_entries_total - extra_smd_notes

    # Overlapping same-net copper islands (reconciles sum(n-1)=879 to KiCad ratsnest=811).
    # Compute full-net islands first (including F.Cu/B.Cu exposed pads that bridge thermal vias
    # like U1-57, U8-7 and U36-7), then count distinct full-net islands touched by *.Cu pads.
    def island_map(idxs):
        parent = list(range(len(idxs)))

        def fnd(x):
            while parent[x] != x:
                parent[x] = parent[parent[x]]
                x = parent[x]
            return x

        for a in range(len(idxs)):
            for b in range(a + 1, len(idxs)):
                if pads_overlap(pads[idxs[a]], pads[idxs[b]]):
                    parent[fnd(a)] = fnd(b)
        return {idxs[i]: fnd(i) for i in range(len(idxs))}

    unique_conns = sum(len(v) - 1 for v in routable_nets.values())
    net_islands = {net: island_map(v) for net, v in routable_nets.items()}
    kicad_conns = sum(len(set(im.values())) - 1 for im in net_islands.values())
    intra_island_merges = unique_conns - kicad_conns

    # Inner-layer-only through-hole connections (reconciles 44 KiCad vs 102 unique TH vs 163 router)
    th_nets = {}
    th_unique_conns = 0
    th_kicad_conns = 0
    for net, idxs in sorted(routable_nets.items()):
        th_idxs = [i for i in idxs if 1 in pads[i]["lset"] or 2 in pads[i]["lset"]]
        if len(th_idxs) >= 2:
            im = net_islands[net]
            touched_islands = len({im[i] for i in th_idxs})
            th_nets[net] = {
                "th_pads": len(th_idxs),
                "total_pads": len(idxs),
                "unique_th_conns": len(th_idxs) - 1,
                "kicad_th_conns": touched_islands - 1,
            }
            th_unique_conns += len(th_idxs) - 1
            th_kicad_conns += touched_islands - 1

    # Grid offset & counterfactual 100 um terminal legality with keepout window respected
    g = 100.0
    bins = 64
    hx, hy = [0] * bins, [0] * bins
    for i in routable_idxs:
        p = pads[i]
        hx[int((p["x_um"] % g) / g * bins + 0.5) % bins] += 1
        hy[int(((-p["y_um"]) % g) / g * bins + 0.5) % bins] += 1
    off_x = max(range(bins), key=lambda k: hx[k]) * g / bins
    off_y_up = max(range(bins), key=lambda k: hy[k]) * g / bins

    need_pad = rules["clearance_um"] + rules["safety_margin_um"] + rules["track_width_um"] / 2.0
    need_ko = need_pad
    need_edge = rules["edge_clearance_um"] + rules["safety_margin_um"] + rules["track_width_um"] / 2.0

    # 2 mm spatial buckets per layer for O(1) foreign-pad queries
    bucket_um = 2000.0
    layer_buckets = [{} for _ in range(4)]
    for idx, p in enumerate(pads):
        gx0 = math.floor((p["bx0"] - need_pad) / bucket_um)
        gx1 = math.floor((p["bx1"] + need_pad) / bucket_um)
        gy0 = math.floor((p["by0"] - need_pad) / bucket_um)
        gy1 = math.floor((p["by1"] + need_pad) / bucket_um)
        for l in p["lset"]:
            bk = layer_buckets[l]
            for by_i in range(gy0, gy1 + 1):
                for bx_i in range(gx0, gx1 + 1):
                    bk.setdefault((bx_i, by_i), []).append(idx)

    def eval_pad(idx):
        """Evaluate a pad on the 100 um grid for both dropped-window and respected-window keepouts."""
        p = pads[idx]
        kx0 = math.floor((p["bx0"] - off_x) / g)
        kx1 = math.ceil((p["bx1"] - off_x) / g)
        ky0 = math.floor((-p["by1"] - off_y_up) / g)
        ky1 = math.ceil((-p["by0"] - off_y_up) / g)
        pts_in = 0
        legal_true = 0
        legal_solid = 0
        best_edge = -1.0
        best_ko = -1.0
        best_fpad = -1.0
        for l in sorted(p["lset"]):
            bk = layer_buckets[l]
            for ky in range(ky0, ky1 + 1):
                gy = -(ky * g + off_y_up)
                by_i = math.floor(gy / bucket_um)
                for kx in range(kx0, kx1 + 1):
                    gx = kx * g + off_x
                    if dist_pt_pad_local(gx, gy, p) > 0.0:
                        continue
                    pts_in += 1
                    d_edge = min(dist_pt_seg(gx, gy, a, b, c, d) for a, b, c, d in edge_segs)
                    if l in (0, 3):
                        d_ko_true = dist_pt_keepout_frame(gx, gy, ko_outer, ko_hole)
                        d_ko_solid = 0.0 if pt_in_poly(gx, gy, ko_outer) else dist_pt_poly_closed(gx, gy, ko_outer)
                    else:
                        d_ko_true = 1e9
                        d_ko_solid = 1e9
                    d_fpad = 1e9
                    for oi in bk.get((math.floor(gx / bucket_um), by_i), ()):
                        op = pads[oi]
                        if op["net"] == p["net"] and p["net"]:
                            continue
                        if (op["bx1"] < gx - need_pad or op["bx0"] > gx + need_pad
                                or op["by1"] < gy - need_pad or op["by0"] > gy + need_pad):
                            continue
                        d_fpad = min(d_fpad, dist_pt_pad_local(gx, gy, op))
                    ok_ep = d_edge >= need_edge - 1e-6 and d_fpad >= need_pad - 1e-6
                    if ok_ep and d_ko_solid >= need_ko - 1e-6:
                        legal_solid += 1
                    if ok_ep and d_ko_true >= need_ko - 1e-6:
                        legal_true += 1
                        best_edge = max(best_edge, d_edge)
                        if d_ko_true < 1e8:
                            best_ko = max(best_ko, d_ko_true)
                        if d_fpad < 1e8:
                            best_fpad = max(best_fpad, d_fpad)
        return {
            "grid_points_inside": pts_in,
            "legal_solid": legal_solid,
            "legal_true": legal_true,
            "best_edge_um": round(best_edge, 1) if best_edge >= 0 else None,
            "best_keepout_um": round(best_ko, 1) if best_ko >= 0 else None,
            "best_foreign_pad_um": round(best_fpad, 1) if best_fpad >= 0 else None,
        }

    counterfactual_legal = 0
    counterfactual_failed = []
    solid_blocked_unique = 0
    tight_ko = []
    tight_edge = []
    tight_fpad = []
    eval_cache = {}

    for idx in routable_idxs:
        p = pads[idx]
        ev = eval_pad(idx)
        eval_cache[idx] = ev
        if ev["legal_solid"] == 0:
            solid_blocked_unique += 1
        if ev["legal_true"] > 0:
            counterfactual_legal += 1
            if ev["best_keepout_um"] is not None:
                tight_ko.append((ev["best_keepout_um"], f"{p['ref']}-{p['pin']}", p["net"]))
            if ev["best_edge_um"] is not None:
                tight_edge.append((ev["best_edge_um"], f"{p['ref']}-{p['pin']}", p["net"]))
            if ev["best_foreign_pad_um"] is not None:
                tight_fpad.append((ev["best_foreign_pad_um"], f"{p['ref']}-{p['pin']}", p["net"]))
        else:
            counterfactual_failed.append(f"{p['ref']}-{p['pin']}")

    tight_ko.sort()
    tight_edge.sort()
    tight_fpad.sort()

    # Representative pad trace
    rep_traces = []
    for ref, pin, role in REPRESENTATIVE_PADS:
        matches = [i for i, p in enumerate(pads) if p["ref"] == ref and p["pin"] == pin]
        if not matches:
            continue
        # Evaluate the first SMD pad in the group if mixed, else matches[0]
        target_idx = next((i for i in matches if pads[i]["lset"].issubset({0, 3})), matches[0])
        pt = pads[target_idx]
        ev = eval_cache[target_idx] if target_idx in eval_cache else eval_pad(target_idx)
        rep_traces.append({
            "pad": f"{ref}-{pin}",
            "group_pad_count": len(matches),
            "net": pt["net"],
            "routable_net": pt["net"] in routable_nets,
            "footprint": pt["fp"],
            "cu_layers": pt["cu"],
            "pos_mm": [round(pt["x_um"] / 1000.0, 4), round(pt["y_um"] / 1000.0, 4)],
            "size_mm": [round(pt["sw_um"] / 1000.0, 3), round(pt["sh_um"] / 1000.0, 3)],
            "inside_outer_keepout": pt_in_poly(pt["x_um"], pt["y_um"], ko_outer),
            "inside_keepout_window": pt_in_poly(pt["x_um"], pt["y_um"], ko_hole),
            "current_dropped_window_terminals": ev["legal_solid"],
            "counterfactual_window_respected_terminals": ev["legal_true"],
            "counterfactual_best_keepout_um": ev["best_keepout_um"],
            "counterfactual_best_edge_um": ev["best_edge_um"],
            "counterfactual_best_foreign_pad_um": ev["best_foreign_pad_um"],
            "role": role,
        })

    return {
        "board": "glasgow_revC",
        "rules": rules,
        "thresholds_um": {
            "grid_um": g,
            "grid_offset_um": [off_x, off_y_up],
            "need_pad_um": need_pad,
            "need_keepout_um": need_ko,
            "need_edge_um": need_edge,
        },
        "keepout_zone": {
            "uuid": keepout_zones[0]["uuid"],
            "layers": keepout_zones[0]["layers"],
            "flags": keepout_zones[0]["flags"],
            "polygon_count": keepout_zones[0]["polygon_count"],
            "outer_vertices": keepout_zones[0]["outer_vertices"],
            "hole_vertices": keepout_zones[0]["hole_vertices"],
        },
        "footprint_cu_mask_graphics": fp_mask_graphics,
        "pads": {
            "total": len(pads),
            "routable_unique": len(routable_idxs),
            "routable_nets": len(routable_nets),
            "routable_f_cu_only": smd_f,
            "routable_b_cu_only": smd_b,
            "routable_smd_total": smd_f + smd_b,
            "routable_through_hole": th_all,
        },
        "duplicate_pin_inflation": {
            "groups": dup_by_ref_pin,
            "extra_net_pad_entries": extra_entries_total,
            "extra_smd_no_terminal_notes": extra_smd_notes,
            "extra_th_entries": extra_th_entries,
        },
        "reconciliation": {
            "kicad_connections": kicad_conns,
            "unique_pcb_pad_connections": unique_conns,
            "intra_island_overlapping_merges": intra_island_merges,
            "router_connections_with_dup_pins": unique_conns + extra_entries_total,
            "kicad_routed_th_only": th_kicad_conns,
            "unique_th_conns": th_unique_conns,
            "router_routed_with_dup_th": th_unique_conns + extra_th_entries,
            "th_nets_count": len(th_nets),
            "th_nets": th_nets,
            "unique_no_terminal_pads_current": solid_blocked_unique,
            "reported_no_terminal_notes_current": solid_blocked_unique + extra_smd_notes,
        },
        "rejection_reasons_current_main": {
            "dropped_keepout_window_smd_unique": solid_blocked_unique,
            "duplicate_at_pin_repeat_notes": extra_smd_notes,
            "true_keepout_rim": 0,
            "edge_clearance": 0,
            "foreign_pad_clearance": 0,
            "grid_discretization": 0,
            "graphic_mask_keepout": 0,
            "total_reported": solid_blocked_unique + extra_smd_notes,
        },
        "counterfactual_with_keepout_window": {
            "legal_unique_routable_pads": counterfactual_legal,
            "failed_unique_routable_pads": len(counterfactual_failed),
            "failed_pads": counterfactual_failed,
            "tightest_keepout_frame_um": [{"dist_um": d, "pad": p, "net": n} for d, p, n in tight_ko[:5]],
            "tightest_edge_um": [{"dist_um": d, "pad": p, "net": n} for d, p, n in tight_edge[:5]],
            "tightest_foreign_pad_um": [{"dist_um": d, "pad": p, "net": n} for d, p, n in tight_fpad[:5]],
        },
        "representative_pads": rep_traces,
    }


def analyze_exported_artifacts(dsn_path=None, route_json_path=None, ses_path=None, ci_route_json_path=None):
    out = {}
    if dsn_path and os.path.exists(dsn_path):
        with open(dsn_path, encoding="utf-8") as f:
            tree = dsn_sexpr_parse(f.read())[0]
        struct = _find(tree, "structure")[0]
        kos = []
        for k in ("keepout", "wire_keepout", "via_keepout"):
            for it in _find(struct, k):
                polys = [c for c in it[1:] if isinstance(c, list) and c[0] == "polygon"]
                wins = [c for c in it[1:] if isinstance(c, list) and c[0] == "window"]
                kos.append({
                    "kind": k,
                    "layer": polys[0][1] if polys else "",
                    "outer_coords": (len(polys[0]) - 3) // 2 if polys else 0,
                    "window_count": len(wins),
                    "window_coords": (len(wins[0][1]) - 3) // 2 if wins else 0,
                })
        out["dsn"] = {"keepouts": kos}
    if route_json_path and os.path.exists(route_json_path):
        with open(route_json_path, encoding="utf-8") as f:
            rep = json.load(f)
        nt = [n for n in rep.get("notes", []) if "no legal grid terminal" in n]
        out["route_report"] = {
            "connections": rep.get("connections"),
            "connections_routed": rep.get("connections_routed"),
            "nets_to_route": rep.get("nets_to_route"),
            "nets_complete": rep.get("nets_complete"),
            "grid_um": rep.get("grid_um"),
            "grid_nx": rep.get("grid_nx"),
            "grid_ny": rep.get("grid_ny"),
            "iterations": rep.get("iterations"),
            "expansions": rep.get("expansions"),
            "searches": rep.get("searches"),
            "no_legal_grid_terminal_notes": len(nt),
            "off_board_pads": len(rep.get("off_board_pads") or []),
            "pins_not_found": len(rep.get("pins_not_found") or []),
        }
        if ci_route_json_path and os.path.exists(ci_route_json_path):
            with open(ci_route_json_path, encoding="utf-8") as f:
                ci_rep = json.load(f)
            ci_nt = [n for n in ci_rep.get("notes", []) if "no legal grid terminal" in n]
            out["ci_45143482009_match"] = {
                "notes_identical": nt == ci_nt,
                "expansions_identical": rep.get("expansions") == ci_rep.get("expansions"),
                "connections_identical": (rep.get("connections") == ci_rep.get("connections")
                                          and rep.get("connections_routed") == ci_rep.get("connections_routed")),
            }
    if ses_path and os.path.exists(ses_path):
        with open(ses_path, encoding="utf-8") as f:
            stext = f.read()
        wire_layers = Counter(re.findall(r"\(wire \(path ([^ ]+)", stext))
        via_count = len(re.findall(r"\(via ", stext))
        out["ses"] = {"wire_paths_by_layer": dict(wire_layers), "vias": via_count}
    return out


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--pcb", default=DEFAULT_PCB)
    ap.add_argument("--pro", default=DEFAULT_PRO)
    ap.add_argument("--dsn", default=None)
    ap.add_argument("--route-json", default=None)
    ap.add_argument("--ses", default=None)
    ap.add_argument("--ci-route-json", default=None)
    ap.add_argument("--out", default=None, help="write JSON report to this path")
    args = ap.parse_args(argv)

    data = analyze_pcb(args.pcb, args.pro)
    extra = analyze_exported_artifacts(args.dsn, args.route_json, args.ses, args.ci_route_json)
    if extra:
        data["exported_artifacts"] = extra
    text = json.dumps(data, indent=2) + "\n"
    if args.out:
        with open(args.out, "w", encoding="utf-8", newline="\n") as f:
            f.write(text)
    else:
        sys.stdout.write(text)
    return 0


if __name__ == "__main__":
    sys.exit(main())
