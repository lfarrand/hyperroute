#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Verify board explanations and schematic intent against native facts (Plan item 62 / Step P3).

Evaluates replayable positive and negative question suites anchored strictly to authoritative
native `.kicad_pcb` geometry, connectivity, stackup/reference planes, netlists, and native
design rules (`.kicad_pro` / `.kicad_dru`):

- PCB-Bench-style questions: copper layer, board `(x_mm, y_mm)` location, and reference planes.
- PCB-QA-style questions: component identity, pad net identity, native connectivity, and
  open-pad cause witness verification.
- HWE-Bench-style questions: upstream schematic / electrical intent anchored to an
  authoritative netlist, rejecting plain-language claims that contradict native rules.

Plain-language explanations and silkscreen labels can NEVER override native rules or the
authoritative netlist. Identity correctness and factual correctness are scored strictly
separately from routing quality.

Usage:
  python3 tools/board_fact_verify.py --self-test [--json OUT.json]
  python3 tools/board_fact_verify.py --suite SUITE.json [--board BOARD.kicad_pcb] [--json OUT.json]
"""
import argparse
from collections import defaultdict
import copy
import json
import math
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)

import connectivity_score as cs  # noqa: E402
import kicad_noswig as ns  # noqa: E402
import kicad_roundtrip as rt  # noqa: E402

SCHEMA_VERSION = 1
COORD_FRAME = "kicad_mm_y_down"
SUITES = ("pcb_bench", "pcb_qa", "hwe_bench")
SCORE_DIMENSIONS = ("identity", "factual")
DEFAULT_COORD_TOL_MM = 0.05

_DRU_RULE_RE = re.compile(
    r'\(rule\s+"([^"]+)"(.*?)\)\s*(?=\(rule\s+"|\Z)',
    re.S,
)
_DRU_CONSTRAINT_RE = re.compile(
    r'\(constraint\s+(clearance|track_width|via_diameter|via_drill)\s+\(min\s+([0-9.]+)\s*(mm|um|mil)?\)',
)


def _norm_net(name):
    return rt.plain_net_name(str(name)) if name else ""


def _clean_zero(val):
    return 0.0 if val == 0 else val


def _round3(val):
    return _clean_zero(round(float(val), 3))


def _norm_layers(layers):
    return sorted({str(l) for l in (layers or ()) if l})


# ---------------------------------------------------------------------------
# Pure-Python KiCad `.kicad_pcb` S-expression parser & geometry helpers
# ---------------------------------------------------------------------------

def _parse_kicad_sexpr(text):
    """Parse a KiCad S-expression file (double-quoted strings with backslash escapes)."""
    tokens = []
    n = len(text)
    i = 0
    while i < n:
        ch = text[i]
        if ch.isspace():
            i += 1
        elif ch == "(" or ch == ")":
            tokens.append(ch)
            i += 1
        elif ch == '"':
            i += 1
            chars = []
            while i < n:
                c = text[i]
                if c == "\\" and i + 1 < n:
                    nxt = text[i + 1]
                    chars.append({"n": "\n", "r": "\r", "t": "\t"}.get(nxt, nxt))
                    i += 2
                    continue
                if c == '"':
                    i += 1
                    break
                chars.append(c)
                i += 1
            tokens.append(("str", rt.QuotedAtom("".join(chars))))
        else:
            start = i
            while i < n and not text[i].isspace() and text[i] not in '()"':
                i += 1
            tokens.append(("atom", text[start:i]))

    stack = [[]]
    for tok in tokens:
        if tok == "(":
            node = []
            stack[-1].append(node)
            stack.append(node)
        elif tok == ")":
            if len(stack) == 1:
                raise ValueError("unbalanced ')' in KiCad S-expression")
            stack.pop()
        else:
            stack[-1].append(tok[1])
    if len(stack) != 1:
        raise ValueError("unclosed '(' in KiCad S-expression")
    return stack[0]


def _child(node, head):
    for item in node[1:]:
        if isinstance(item, list) and item and item[0] == head:
            return item
    return None


def _children(node, head):
    return [item for item in node[1:] if isinstance(item, list) and item and item[0] == head]


def _item_net(item, nets_by_id, where):
    """The normalized net name of a pad, a track, a via or a zone. "" is no net or a net without a name:
    KiCad 10 does not write the net of such an item, and the facts must not change when it saves the board."""
    name = _child(item, "net_name")
    return _norm_net(ns.read_net(
        _child(item, "net"), nets_by_id, net_name=name[1] if name and len(name) > 1 else None, where=where))


def _point_in_polygon(x, y, pts):
    """Ray-casting point-in-polygon (inclusive of boundary edges)."""
    if len(pts) < 3:
        return False
    inside = False
    n = len(pts)
    for i in range(n):
        ax, ay = pts[i]
        bx, by = pts[(i + 1) % n]
        # Boundary check within 1e-6 mm
        if _point_seg_dist(x, y, ax, ay, bx, by) <= 1e-6:
            return True
        if (ay > y) != (by > y):
            x_int = ax + (y - ay) * (bx - ax) / (by - ay)
            if x <= x_int:
                inside = not inside
    return inside


def _point_seg_dist(px, py, ax, ay, bx, by):
    dx, dy = bx - ax, by - ay
    seg_sq = dx * dx + dy * dy
    if seg_sq <= 0.0:
        return math.hypot(px - ax, py - ay)
    t = max(0.0, min(1.0, ((px - ax) * dx + (py - ay) * dy) / seg_sq))
    return math.hypot(px - (ax + t * dx), py - (ay + t * dy))


def _seg_seg_dist(ax, ay, bx, by, cx, cy, dx, dy):
    """Exact minimum Euclidean distance between segments AB and CD in 2D."""
    def _orient(p0x, p0y, p1x, p1y, p2x, p2y):
        return (p1x - p0x) * (p2y - p0y) - (p1y - p0y) * (p2x - p0x)

    def _on_seg(p0x, p0y, p1x, p1y, qx, qy):
        return (
            min(p0x, p1x) - 1e-9 <= qx <= max(p0x, p1x) + 1e-9
            and min(p0y, p1y) - 1e-9 <= qy <= max(p0y, p1y) + 1e-9
        )

    o1 = _orient(ax, ay, bx, by, cx, cy)
    o2 = _orient(ax, ay, bx, by, dx, dy)
    o3 = _orient(cx, cy, dx, dy, ax, ay)
    o4 = _orient(cx, cy, dx, dy, bx, by)
    if (o1 * o2 < 0) and (o3 * o4 < 0):
        return 0.0
    if abs(o1) <= 1e-12 and _on_seg(ax, ay, bx, by, cx, cy):
        return 0.0
    if abs(o2) <= 1e-12 and _on_seg(ax, ay, bx, by, dx, dy):
        return 0.0
    if abs(o3) <= 1e-12 and _on_seg(cx, cy, dx, dy, ax, ay):
        return 0.0
    if abs(o4) <= 1e-12 and _on_seg(cx, cy, dx, dy, bx, by):
        return 0.0
    return min(
        _point_seg_dist(ax, ay, cx, cy, dx, dy),
        _point_seg_dist(bx, by, cx, cy, dx, dy),
        _point_seg_dist(cx, cy, ax, ay, bx, by),
        _point_seg_dist(dx, dy, ax, ay, bx, by),
    )


def _expand_pad_layers(raw_layers, copper_stack):
    out = set()
    cu_set = set(copper_stack)
    for tok in raw_layers:
        if tok == "*.Cu":
            out.update(copper_stack)
        elif tok in cu_set:
            out.add(tok)
    return sorted(out)


def _zone_polygons_mm(zone_node):
    """The outline and the cutouts of a zone that has more than one polygon. kicad_noswig has the rules."""

    def sexpr(node):
        if isinstance(node, list):
            return ns.SExpr(True, "", [sexpr(item) for item in node], 0, 0)
        return ns.SExpr(False, str(node), [], 0, 0)

    outline, cutouts = ns._zone_rings(sexpr(["zone", *_children(zone_node, "polygon")]))
    return [[(x / 1e6, y / 1e6) for x, y in ring] for ring in (outline, *cutouts)]


def _spans(ax, ay, bx, by, rings):
    """Divide the segment AB where it meets an edge of the rings: pairs of positions from 0 to 1."""
    ts = {0.0, 1.0}
    for ring in rings:
        for (cx, cy), (dx, dy) in zip(ring, [*ring[1:], ring[0]]):
            if (max(cx, dx) < min(ax, bx) - 1e-6 or min(cx, dx) > max(ax, bx) + 1e-6
                    or max(cy, dy) < min(ay, by) - 1e-6 or min(cy, dy) > max(ay, by) + 1e-6):
                continue
            den = (bx - ax) * (dy - cy) - (by - ay) * (dx - cx)
            if den == 0.0:
                continue  # Parallel. The adjacent edges of the ring give the ends of a common part.
            t = ((cx - ax) * (dy - cy) - (cy - ay) * (dx - cx)) / den
            u = ((cx - ax) * (by - ay) - (cy - ay) * (bx - ax)) / den
            if 0.0 < t < 1.0 and -1e-6 <= u <= 1.0 + 1e-6:
                ts.add(t)
    ts = sorted(ts)
    return list(zip(ts, ts[1:]))


def _zone_shape(zone):
    """(outline, cutouts, rim) of a zone. The rim is the parts of the cutout edges that have the area of
    the zone on one side. An edge in a different cutout, or between two cutouts, is not in the rim."""
    outline, cutouts = zone["polygon_mm"], zone.get("cutouts_mm") or []
    rim = []
    for cutout in cutouts:
        for (ax, ay), (bx, by) in zip(cutout, [*cutout[1:], cutout[0]]):
            length = math.hypot(bx - ax, by - ay)
            if length == 0.0:
                continue
            nx, ny = (ay - by) / length * 1e-5, (bx - ax) / length * 1e-5
            for t0, t1 in _spans(ax, ay, bx, by, [outline, *cutouts]):
                mx, my = ax + 0.5 * (t0 + t1) * (bx - ax), ay + 0.5 * (t0 + t1) * (by - ay)
                if any(_point_in_polygon(x, y, outline) and not any(_point_in_polygon(x, y, c) for c in cutouts)
                       for x, y in ((mx + nx, my + ny), (mx - nx, my - ny))):
                    rim.append((ax + t0 * (bx - ax), ay + t0 * (by - ay), ax + t1 * (bx - ax), ay + t1 * (by - ay)))
    return outline, cutouts, rim


def _in_zone(shape, ax, ay, bx, by, reach=1e-5):
    """True if an end of the segment AB is in the outline and the segment is not fully in the cutouts.
    A segment in a cutout is in the zone if its distance to the rim is not more than `reach`."""
    outline, cutouts, rim = shape
    ends = [(x, y) for x, y in ((ax, ay), (bx, by)) if _point_in_polygon(x, y, outline)]
    return any(not any(_point_in_polygon(x, y, c) for c in cutouts) for x, y in ends) or (
        bool(ends) and any(_seg_seg_dist(ax, ay, bx, by, *edge) <= reach for edge in rim))


def _load_native_rules(board_path):
    """Extract authoritative native design rules from sibling `.kicad_pro` and `.kicad_dru`."""
    rules = {
        "min_clearance_mm": None,
        "min_track_width_mm": None,
        "min_via_diameter_mm": None,
        "min_via_drill_mm": None,
        "net_classes": {},
        "custom_rules": [],
    }
    if not board_path:
        return rules
    stem = os.path.splitext(board_path)[0]
    pro_path = stem + ".kicad_pro"
    if os.path.isfile(pro_path):
        try:
            with open(pro_path, encoding="utf-8") as f:
                pro = json.load(f)
            rblock = ((pro.get("board") or {}).get("design_settings") or {}).get("rules") or {}
            if rblock.get("min_clearance") is not None:
                rules["min_clearance_mm"] = float(rblock["min_clearance"])
            if rblock.get("min_track_width") is not None:
                rules["min_track_width_mm"] = float(rblock["min_track_width"])
            if rblock.get("min_via_diameter") is not None:
                rules["min_via_diameter_mm"] = float(rblock["min_via_diameter"])
            if rblock.get("min_via_annular_width") is not None:
                rules["min_via_annular_width_mm"] = float(rblock["min_via_annular_width"])
            for nc in ((pro.get("net_settings") or {}).get("classes") or ()):
                cname = str(nc.get("name") or "")
                if cname:
                    rules["net_classes"][cname] = {
                        "clearance_mm": float(nc["clearance"]) if nc.get("clearance") is not None else None,
                        "track_width_mm": float(nc["track_width"]) if nc.get("track_width") is not None else None,
                        "via_diameter_mm": float(nc["via_diameter"]) if nc.get("via_diameter") is not None else None,
                        "via_drill_mm": float(nc["via_drill"]) if nc.get("via_drill") is not None else None,
                    }
        except (OSError, ValueError, TypeError, AttributeError):
            pass

    dru_path = stem + ".kicad_dru"
    if os.path.isfile(dru_path):
        try:
            with open(dru_path, encoding="utf-8") as f:
                dru_text = f.read()
            for rm in _DRU_RULE_RE.finditer(dru_text):
                rname, rbody = rm.group(1), rm.group(2)
                for cm in _DRU_CONSTRAINT_RE.finditer(rbody):
                    ctype = cm.group(1)
                    val = float(cm.group(2))
                    unit = (cm.group(3) or "mm").lower()
                    val_mm = val / 1000.0 if unit == "um" else (val * 0.0254 if unit == "mil" else val)
                    rules["custom_rules"].append({"rule": rname, "constraint": ctype, "min_mm": _round3(val_mm)})
                    # Custom rules only tighten floors, never loosen!
                    key = {
                        "clearance": "min_clearance_mm",
                        "track_width": "min_track_width_mm",
                        "via_diameter": "min_via_diameter_mm",
                        "via_drill": "min_via_drill_mm",
                    }[ctype]
                    cur = rules[key]
                    rules[key] = _round3(max(cur, val_mm) if cur is not None else val_mm)
        except OSError:
            pass
    return rules


def compute_copper_connectivity(pads, copper_items, zones=()):
    """Pure-Python exact layer-aware copper connectivity over physical pads, tracks, vias, zones.

    Two copper items on the same net connect ONLY when they physically touch/overlap on a
    SHARED copper layer. Tracks overlapping in `(x, y)` on different layers (`F.Cu` vs `B.Cu`)
    with no via bridging them are NEVER connected, nor are tracks separated by a gap.
    """
    pads_by_net = defaultdict(list)
    for p in pads:
        net = _norm_net(p.get("net") or "")
        if net and not p.get("off_board"):
            pads_by_net[net].append(p)

    tracks_by_net = defaultdict(list)
    vias_by_net = defaultdict(list)
    for it in (copper_items or ()):
        net = _norm_net(it.get("net") or "")
        if not net:
            continue
        if it.get("kind") == "track":
            tracks_by_net[net].append({
                "layer": str(it.get("layer") or ""),
                "ax": float(it["start"][0]) / 1e6,
                "ay": float(it["start"][1]) / 1e6,
                "bx": float(it["end"][0]) / 1e6,
                "by": float(it["end"][1]) / 1e6,
                "half_w": max(float(it.get("width", 0)) / 2e6, 0.005),
            })
        elif it.get("kind") == "via":
            vias_by_net[net].append({
                "x": float(it["pos"][0]) / 1e6,
                "y": float(it["pos"][1]) / 1e6,
                "r": max(float(it.get("diameter") or 600_000) / 2e6, 0.05),
                "layers": set(_norm_layers(it.get("layers") or ("F.Cu", "B.Cu"))),
            })

    zones_by_net = defaultdict(list)
    for z in (zones or ()):
        if z.get("is_rule_area"):
            continue
        net = _norm_net(z.get("net") or "")
        pts = z.get("polygon_mm") or ()
        if net and len(pts) >= 3:
            zones_by_net[net].append({"layer": str(z.get("layer") or ""), "shape": _zone_shape(z)})

    groups_by_net = {}
    for net, npads in sorted(pads_by_net.items()):
        # Build union-find across nodes: pads (0..P-1), tracks, vias, zones.
        tlist = tracks_by_net.get(net, [])
        vlist = vias_by_net.get(net, [])
        zlist = zones_by_net.get(net, [])
        n_p, n_t, n_v, n_z = len(npads), len(tlist), len(vlist), len(zlist)
        total_nodes = n_p + n_t + n_v + n_z
        parent = list(range(total_nodes))

        def find(x):
            while parent[x] != x:
                parent[x] = parent[parent[x]]
                x = parent[x]
            return x

        def union(a, b):
            ra, rb = find(a), find(b)
            if ra != rb:
                parent[rb] = ra

        t_off = n_p
        v_off = n_p + n_t
        z_off = n_p + n_t + n_v

        # Pad geometry (center + touch radius from pad size).
        p_geom = []
        for p in npads:
            px = float(p["x_nm"]) / 1e6
            py = float(p["y_nm"]) / 1e6
            sx = float(p.get("size_x_mm") or 0.8)
            sy = float(p.get("size_y_mm") or 0.8)
            p_geom.append((px, py, 0.5 * max(sx, sy), set(_norm_layers(p.get("layers")))))

        # Pad <-> Pad touching on shared layer.
        for i in range(n_p):
            x0, y0, r0, l0 = p_geom[i]
            for j in range(i + 1, n_p):
                x1, y1, r1, l1 = p_geom[j]
                if (l0 & l1) and math.hypot(x0 - x1, y0 - y1) <= (r0 + r1 + 1e-4):
                    union(i, j)

        # Track <-> Track on SAME layer.
        for i in range(n_t):
            ta = tlist[i]
            for j in range(i + 1, n_t):
                tb = tlist[j]
                if ta["layer"] != tb["layer"]:
                    continue
                if _seg_seg_dist(ta["ax"], ta["ay"], ta["bx"], ta["by"],
                                 tb["ax"], tb["ay"], tb["bx"], tb["by"]) <= (ta["half_w"] + tb["half_w"] + 1e-4):
                    union(t_off + i, t_off + j)

        # Pad <-> Track on shared layer.
        for i, (px, py, pr, pl) in enumerate(p_geom):
            for j, tr in enumerate(tlist):
                if tr["layer"] not in pl:
                    continue
                if _point_seg_dist(px, py, tr["ax"], tr["ay"], tr["bx"], tr["by"]) <= (pr + tr["half_w"] + 1e-4):
                    union(i, t_off + j)

        # Via <-> Pad, Track, Via on shared layer.
        for k, v in enumerate(vlist):
            for i, (px, py, pr, pl) in enumerate(p_geom):
                if (v["layers"] & pl) and math.hypot(v["x"] - px, v["y"] - py) <= (v["r"] + pr + 1e-4):
                    union(v_off + k, i)
            for j, tr in enumerate(tlist):
                if tr["layer"] in v["layers"]:
                    if _point_seg_dist(v["x"], v["y"], tr["ax"], tr["ay"], tr["bx"], tr["by"]) <= (v["r"] + tr["half_w"] + 1e-4):
                        union(v_off + k, t_off + j)
            for k2 in range(k + 1, n_v):
                v2 = vlist[k2]
                if (v["layers"] & v2["layers"]) and math.hypot(v["x"] - v2["x"], v["y"] - v2["y"]) <= (v["r"] + v2["r"] + 1e-4):
                    union(v_off + k, v_off + k2)

        # Zone <-> Pad, Track, Via on same layer.
        for zi, z in enumerate(zlist):
            shape = z["shape"]
            zlayer = z["layer"]
            for i, (px, py, pr, pl) in enumerate(p_geom):
                if zlayer in pl and _in_zone(shape, px, py, px, py, pr + 1e-4):
                    union(z_off + zi, i)
            for j, tr in enumerate(tlist):
                if tr["layer"] == zlayer and _in_zone(
                    shape, tr["ax"], tr["ay"], tr["bx"], tr["by"], tr["half_w"] + 1e-4
                ):
                    union(z_off + zi, t_off + j)
            for k, v in enumerate(vlist):
                if zlayer in v["layers"] and _in_zone(shape, v["x"], v["y"], v["x"], v["y"], v["r"] + 1e-4):
                    union(z_off + zi, v_off + k)

        comp_pads = defaultdict(list)
        for i, p in enumerate(npads):
            comp_pads[find(i)].append(p["pad_id"])
        groups_by_net[net] = sorted((sorted(g) for g in comp_pads.values()), key=lambda g: g[0])

    return groups_by_net


def extract_native_board_facts(
    board_path=None,
    *,
    pcb_text=None,
    board_name=None,
    use_kicad_live=False,
    refill=True,
    authoritative_netlist=None,
    rules_override=None,
    pad_findings=None,
):
    """Extract authoritative native facts from a `.kicad_pcb` file or S-expression text.

    When `use_kicad_live=True` and `board_path` is provided, also validates connectivity
    against KiCad 10's native `pcbnew` connectivity engine (`connectivity_score`).
    """
    if pcb_text is None:
        if not board_path:
            raise ValueError("either board_path or pcb_text is required")
        with open(board_path, encoding="utf-8", errors="replace") as f:
            pcb_text = f.read()

    bname = board_name or (os.path.splitext(os.path.basename(board_path))[0] if board_path else "board")
    tree = _parse_kicad_sexpr(pcb_text)
    root = next((n for n in tree if isinstance(n, list) and n and n[0] == "kicad_pcb"), None)
    if root is None:
        raise ValueError("input does not contain a top-level (kicad_pcb ...) form")

    # 1. Copper stackup layers (in physical order by KiCad layer ordinal).
    copper_stack = []
    layer_types = {}
    layers_node = _child(root, "layers")
    if layers_node:
        cu_entries = []
        for entry in layers_node[1:]:
            if isinstance(entry, list) and len(entry) >= 3:
                lname = str(entry[1])
                ltype = str(entry[2])
                if lname.endswith(".Cu"):
                    try:
                        ordinal = int(entry[0])
                    except ValueError:
                        ordinal = 0
                    cu_entries.append((ordinal, lname, ltype))
        cu_entries.sort(key=lambda x: x[0])
        copper_stack = [lname for _, lname, _ in cu_entries]
        layer_types = {lname: ltype for _, lname, ltype in cu_entries}
    if not copper_stack:
        copper_stack = ["F.Cu", "B.Cu"]

    # 2. Net number -> net name table. A file from KiCad 10 has no table.
    nets_by_id = {}
    for net_node in _children(root, "net"):
        if len(net_node) >= 3 and str(net_node[1]).isdecimal():
            nets_by_id[int(net_node[1])] = str(net_node[2])

    # 3. Footprints, components, physical pads, and non-authoritative silkscreen labels.
    components = {}
    raw_pads = []
    non_authoritative_labels = []

    for fp in _children(root, "footprint"):
        fp_layer_node = _child(fp, "layer")
        fp_layer = str(fp_layer_node[1]) if (fp_layer_node and len(fp_layer_node) > 1) else "F.Cu"
        at_node = _child(fp, "at")
        fx = float(at_node[1]) if (at_node and len(at_node) > 2) else 0.0
        fy = float(at_node[2]) if (at_node and len(at_node) > 2) else 0.0
        frot = float(at_node[3]) if (at_node and len(at_node) > 3) else 0.0
        rad = math.radians(frot)
        cos_a, sin_a = math.cos(rad), math.sin(rad)

        ref, value = "", ""
        for prop in _children(fp, "property"):
            if len(prop) >= 3:
                if prop[1] == "Reference":
                    ref = str(prop[2])
                elif prop[1] == "Value":
                    value = str(prop[2])
        for fpt in _children(fp, "fp_text"):
            if len(fpt) >= 3:
                if fpt[1] == "reference" and not ref:
                    ref = str(fpt[2])
                elif fpt[1] == "value" and not value:
                    value = str(fpt[2])
                elif fpt[1] == "user":
                    fpt_layer_n = _child(fpt, "layer")
                    non_authoritative_labels.append({
                        "text": str(fpt[2]),
                        "layer": str(fpt_layer_n[1]) if (fpt_layer_n and len(fpt_layer_n) > 1) else "",
                        "x_mm": _round3(fx),
                        "y_mm": _round3(fy),
                        "ref": ref,
                        "source": "fp_text",
                    })

        fp_uid_node = _child(fp, "uuid")
        fp_uuid = str(fp_uid_node[1]) if (fp_uid_node and len(fp_uid_node) > 1) else ""
        comp_pads = []

        for pad in _children(fp, "pad"):
            if len(pad) < 4:
                continue
            pnum = str(pad[1])
            pat_node = _child(pad, "at")
            px_rel = float(pat_node[1]) if (pat_node and len(pat_node) > 2) else 0.0
            py_rel = float(pat_node[2]) if (pat_node and len(pat_node) > 2) else 0.0
            # KiCad Y-down CCW rotation: (1, 0) rotated +90 deg -> (0, -1)
            wx = fx + px_rel * cos_a + py_rel * sin_a
            wy = fy - px_rel * sin_a + py_rel * cos_a

            psize = _child(pad, "size")
            sx = float(psize[1]) if (psize and len(psize) > 2) else 0.8
            sy = float(psize[2]) if (psize and len(psize) > 2) else 0.8

            players_node = _child(pad, "layers")
            cu_layers = _expand_pad_layers(players_node[1:] if players_node else (), copper_stack)
            if not cu_layers:
                continue

            pnet = _item_net(pad, nets_by_id, f"pad {ref}-{pnum}")

            puid_node = _child(pad, "uuid")
            puuid = str(puid_node[1]) if (puid_node and len(puid_node) > 1) else ""
            raw_pad = {
                "uuid": puuid,
                "ref": ref,
                "pad_number": pnum,
                "x_nm": round(wx * 1e6),
                "y_nm": round(wy * 1e6),
                "x_mm": _round3(wx),
                "y_mm": _round3(wy),
                "size_x_mm": sx,
                "size_y_mm": sy,
                "layers": cu_layers,
                "net": pnet,
                "off_board": False,
            }
            raw_pads.append(raw_pad)
            comp_pads.append(pnum)

        if ref:
            components[ref] = {
                "ref": ref,
                "value": value,
                "footprint": str(fp[1]) if len(fp) > 1 else "",
                "layer": fp_layer,
                "side": "top" if fp_layer == "F.Cu" else ("bottom" if fp_layer == "B.Cu" else fp_layer),
                "x_mm": _round3(fx),
                "y_mm": _round3(fy),
                "rotation_deg": _round3(frot),
                "uuid": fp_uuid,
                "pad_numbers": sorted(comp_pads),
            }

    # Board graphic text (silkscreen / fab notes) -> strictly non-authoritative labels!
    for grt in _children(root, "gr_text"):
        if len(grt) < 2:
            continue
        at_n = _child(grt, "at")
        lay_n = _child(grt, "layer")
        non_authoritative_labels.append({
            "text": str(grt[1]),
            "layer": str(lay_n[1]) if (lay_n and len(lay_n) > 1) else "",
            "x_mm": _round3(float(at_n[1])) if (at_n and len(at_n) > 2) else None,
            "y_mm": _round3(float(at_n[2])) if (at_n and len(at_n) > 2) else None,
            "ref": None,
            "source": "gr_text",
        })

    # Assign canonical physical pad IDs and preserve pad size metadata.
    size_by_phys = {
        (p["uuid"], p["ref"], p["pad_number"], p["x_nm"], p["y_nm"], tuple(p["layers"])): (p["size_x_mm"], p["size_y_mm"])
        for p in raw_pads
    }
    pads, _, _ = cs.assign_physical_pad_ids(raw_pads)
    for p in pads:
        p["x_mm"] = _round3(p["x_nm"] / 1e6)
        p["y_mm"] = _round3(p["y_nm"] / 1e6)
        sx, sy = size_by_phys.get((p["uuid"], p["ref"], p["pad_number"], p["x_nm"], p["y_nm"], tuple(p["layers"])), (0.8, 0.8))
        p["size_x_mm"] = sx
        p["size_y_mm"] = sy

    # 4. Tracks, vias, and copper zones (reference planes).
    copper_items = []
    for seg in _children(root, "segment"):
        s_n, e_n, w_n, l_n = _child(seg, "start"), _child(seg, "end"), _child(seg, "width"), _child(seg, "layer")
        if not (s_n and e_n and l_n):
            continue
        net_name = _item_net(seg, nets_by_id, "segment")
        copper_items.append({
            "kind": "track",
            "net": net_name,
            "layer": str(l_n[1]),
            "width": round(float(w_n[1]) * 1e6) if (w_n and len(w_n) > 1) else 250_000,
            "start": [round(float(s_n[1]) * 1e6), round(float(s_n[2]) * 1e6)],
            "end": [round(float(e_n[1]) * 1e6), round(float(e_n[2]) * 1e6)],
        })

    for via in _children(root, "via"):
        at_n, sz_n, dr_n, l_n = _child(via, "at"), _child(via, "size"), _child(via, "drill"), _child(via, "layers")
        if not at_n:
            continue
        net_name = _item_net(via, nets_by_id, "via")
        vlayers = _expand_pad_layers(l_n[1:] if l_n else copper_stack, copper_stack)
        # Through-vias spanning top..bottom also connect inner copper layers.
        if len(vlayers) == 2 and vlayers[0] in copper_stack and vlayers[1] in copper_stack:
            i0, i1 = sorted((copper_stack.index(vlayers[0]), copper_stack.index(vlayers[1])))
            vlayers = list(copper_stack[i0:i1 + 1])
        copper_items.append({
            "kind": "via",
            "net": net_name,
            "pos": [round(float(at_n[1]) * 1e6), round(float(at_n[2]) * 1e6)],
            "diameter": round(float(sz_n[1]) * 1e6) if (sz_n and len(sz_n) > 1) else 600_000,
            "drill": round(float(dr_n[1]) * 1e6) if (dr_n and len(dr_n) > 1) else 300_000,
            "layers": sorted(vlayers),
        })

    zones = []
    for z in _children(root, "zone"):
        znet = _item_net(z, nets_by_id, "zone")
        zlayer_n = _child(z, "layer")
        zlayers_n = _child(z, "layers")
        zlayers = (
            [str(zlayer_n[1])] if (zlayer_n and len(zlayer_n) > 1)
            else _expand_pad_layers(zlayers_n[1:] if zlayers_n else (), copper_stack)
        )
        is_rule_area = _child(z, "keepout") is not None
        poly_n = _child(z, "polygon")
        pts_n = _child(poly_n, "pts") if poly_n else None
        pts = [
            (_round3(float(xy[1])), _round3(float(xy[2])))
            for xy in (_children(pts_n, "xy") if pts_n else ())
            if len(xy) >= 3
        ]
        cutouts = []
        if len(_children(z, "polygon")) > 1:
            pts, *cutouts = _zone_polygons_mm(z)
            if not cutouts:
                pts = [(_round3(x), _round3(y)) for x, y in pts]
        for zl in zlayers:
            zones.append({
                "net": znet,
                "layer": zl,
                "is_rule_area": is_rule_area,
                "polygon_mm": pts,
                **({"cutouts_mm": cutouts} if cutouts else {}),
            })

    # 5. Native connectivity: live KiCad if requested, else exact layer-aware geometric connectivity.
    if use_kicad_live and board_path and os.path.isfile(board_path):
        snap = cs.extract_kicad_board_snapshot(board_path, refill=refill)
        live_pads = copy.deepcopy(snap["pads"])
        for lp in live_pads:
            lp["x_mm"] = _round3(lp["x_nm"] / 1e6)
            lp["y_mm"] = _round3(lp["y_nm"] / 1e6)
            sx, sy = size_by_phys.get(
                (lp["uuid"], lp["ref"], lp["pad_number"], lp["x_nm"], lp["y_nm"], tuple(lp["layers"])),
                (0.8, 0.8),
            )
            lp["size_x_mm"] = sx
            lp["size_y_mm"] = sy
        pads = live_pads
        pad_groups_by_net = snap["pad_groups_by_net"]
        connectivity_source = "kicad_live_pcbnew"
    else:
        pad_groups_by_net = compute_copper_connectivity(pads, copper_items, zones)
        connectivity_source = "native_kicad_pcb_geometry"

    # 6. Native design rules (from .kicad_pro + .kicad_dru + optional rules_override).
    rules = _load_native_rules(board_path)
    if rules_override:
        for k, v in rules_override.items():
            rules[k] = copy.deepcopy(v)

    # 7. Authoritative netlist: explicit schematic netlist if given, else board's native netlist.
    if authoritative_netlist is not None:
        netlist = copy.deepcopy(authoritative_netlist)
    else:
        by_net = defaultdict(list)
        for p in pads:
            if p["net"]:
                by_net[p["net"]].append(p["label"])
        netlist = {
            "source": "native_board_netlist",
            "nets": {n: sorted(set(pins)) for n, pins in sorted(by_net.items())},
            "components": {ref: {"value": c["value"]} for ref, c in sorted(components.items())},
        }

    return {
        "board": bname,
        "coord_frame": COORD_FRAME,
        "copper_stack": copper_stack,
        "layer_types": layer_types,
        "components": components,
        "pads": pads,
        "copper_items": copper_items,
        "zones": zones,
        "non_authoritative_labels": non_authoritative_labels,
        "pad_groups_by_net": pad_groups_by_net,
        "connectivity_source": connectivity_source,
        "rules": rules,
        "authoritative_netlist": netlist,
        "pad_findings": list(pad_findings or ()),
    }


# ---------------------------------------------------------------------------
# Reference-plane verification & authoritative netlist anchoring
# ---------------------------------------------------------------------------

def _adjacent_layers(copper_stack, layer):
    if layer not in copper_stack:
        return []
    idx = copper_stack.index(layer)
    adj = []
    if idx > 0:
        adj.append(copper_stack[idx - 1])
    if idx + 1 < len(copper_stack):
        adj.append(copper_stack[idx + 1])
    return adj


def check_reference_plane_coverage(native_facts, net, *, signal_layer=None, expected_ref_layer=None, expected_ref_net="GND"):
    """Verify whether tracks of `net` have continuous copper reference-plane coverage on an
    adjacent layer. Returns exact missing layer(s) and uncovered coordinates when absent."""
    norm_net = _norm_net(net)
    norm_ref_net = _norm_net(expected_ref_net) if expected_ref_net else None
    stack = list(native_facts.get("copper_stack") or ())
    zones = [z for z in (native_facts.get("zones") or ()) if not z.get("is_rule_area")]

    tracks = [
        it for it in (native_facts.get("copper_items") or ())
        if it.get("kind") == "track"
        and _norm_net(it.get("net") or "") == norm_net
        and (signal_layer is None or it.get("layer") == signal_layer)
    ]
    if not tracks:
        return {
            "covered": False,
            "reason": "no_tracks_found_for_net",
            "signal_layers": [signal_layer] if signal_layer else [],
            "checked_ref_layers": [],
            "missing_ref_layers": [expected_ref_layer] if expected_ref_layer else [],
            "uncovered_points_mm": [],
        }

    sig_layers = sorted({tr["layer"] for tr in tracks})
    if expected_ref_layer:
        cand_ref_layers = [expected_ref_layer]
    else:
        cand_set = []
        for sl in sig_layers:
            for al in _adjacent_layers(stack, sl):
                if al not in cand_set:
                    cand_set.append(al)
        cand_ref_layers = cand_set

    if not cand_ref_layers:
        return {
            "covered": False,
            "reason": "no_adjacent_layer_in_stackup",
            "signal_layers": sig_layers,
            "checked_ref_layers": [],
            "missing_ref_layers": [],
            "uncovered_points_mm": [],
        }

    # Check if EVERY track segment sample is covered by a valid reference plane on at least one candidate layer.
    missing_layers = []
    best_uncovered = None
    best_covering_layer = None

    for ref_layer in cand_ref_layers:
        if ref_layer not in stack:
            missing_layers.append(ref_layer)
            continue
        matching_zones = [
            z for z in zones
            if z.get("layer") == ref_layer
            and len(z.get("polygon_mm") or ()) >= 3
            and (norm_ref_net is None or _norm_net(z.get("net") or "") == norm_ref_net)
        ]
        if not matching_zones:
            missing_layers.append(ref_layer)
            continue
        keepout_zones = [
            z for z in (native_facts.get("zones") or ())
            if z.get("is_rule_area")
            and z.get("layer") == ref_layer
            and len(z.get("polygon_mm") or ()) >= 3
        ]
        planes = [_zone_shape(z) for z in matching_zones]
        keepouts = [_zone_shape(z) for z in keepout_zones]
        cut_rings = [ring for outline, cutouts, _ in planes + keepouts if cutouts for ring in (outline, *cutouts)]
        uncovered = []
        for tr in tracks:
            ax, ay = float(tr["start"][0]) / 1e6, float(tr["start"][1]) / 1e6
            bx, by = float(tr["end"][0]) / 1e6, float(tr["end"][1]) / 1e6
            length = math.hypot(bx - ax, by - ay)
            steps = max(2, int(math.ceil(length / 0.5)))
            samples = [s / steps for s in range(steps + 1)]
            if cut_rings:
                # One more sample between the edges, to find a cutout that is smaller than one step.
                samples = sorted(samples + [0.5 * (t0 + t1) for t0, t1 in _spans(ax, ay, bx, by, cut_rings)])
            for t in samples:
                sx, sy = ax + t * (bx - ax), ay + t * (by - ay)
                in_plane = any(_in_zone(shape, sx, sy, sx, sy) for shape in planes)
                in_cutout = any(_in_zone(shape, sx, sy, sx, sy) for shape in keepouts)
                if not in_plane or in_cutout:
                    uncovered.append({"x_mm": _round3(sx), "y_mm": _round3(sy)})
        if not uncovered:
            best_covering_layer = ref_layer
            break
        if best_uncovered is None or len(uncovered) < len(best_uncovered):
            best_uncovered = uncovered

    if best_covering_layer is not None:
        return {
            "covered": True,
            "reason": "continuous_reference_plane_verified",
            "signal_layers": sig_layers,
            "reference_layer": best_covering_layer,
            "reference_net": norm_ref_net,
            "checked_ref_layers": cand_ref_layers,
            "missing_ref_layers": [],
            "uncovered_points_mm": [],
        }

    return {
        "covered": False,
        "reason": "missing_reference_plane",
        "signal_layers": sig_layers,
        "reference_layer": None,
        "reference_net": norm_ref_net,
        "checked_ref_layers": cand_ref_layers,
        "missing_ref_layers": missing_layers or cand_ref_layers,
        "uncovered_points_mm": (best_uncovered or [])[:10],
    }


def _find_pad(native_facts, query):
    pads = native_facts.get("pads") or []
    pid = query.get("pad_id")
    uid = query.get("pad_uuid") or query.get("uuid")
    ref = str(query.get("ref") or "")
    num = str(query.get("pad_number") or "")
    label = str(query.get("label") or ("%s-%s" % (ref, num) if (ref and num) else ""))

    if pid:
        hits = [p for p in pads if p.get("pad_id") == pid]
        if len(hits) == 1:
            return hits[0]
    if uid:
        hits = [p for p in pads if p.get("uuid") == uid]
        if len(hits) == 1:
            return hits[0]
    if ref and num:
        hits = [p for p in pads if p.get("ref") == ref and p.get("pad_number") == num]
        if len(hits) == 1:
            return hits[0]
    if label:
        hits = [p for p in pads if p.get("label") == label]
        if len(hits) == 1:
            return hits[0]
    return None


def _netlist_net_for_pin(netlist, ref, pad_number):
    """Look up the authoritative netlist's net for `(ref, pad_number)`, or None if absent."""
    label = "%s-%s" % (ref, pad_number)
    nets = (netlist or {}).get("nets") or {}
    found = []
    for net_name, pins in nets.items():
        norm_pins = set()
        for pin in pins:
            if isinstance(pin, (list, tuple)) and len(pin) == 2:
                norm_pins.add("%s-%s" % (pin[0], pin[1]))
            else:
                norm_pins.add(str(pin))
        if label in norm_pins:
            found.append(_norm_net(net_name))
    if len(found) == 1:
        return found[0]
    return None


def _nearby_conflicting_labels(native_facts, pad, authoritative_net, radius_mm=6.0):
    """Return any non-authoritative silkscreen/text labels near `pad` that conflict with `authoritative_net`."""
    conflicts = []
    px, py = pad.get("x_mm"), pad.get("y_mm")
    for lbl in (native_facts.get("non_authoritative_labels") or ()):
        text = str(lbl.get("text") or "").strip()
        if not text:
            continue
        near = False
        if lbl.get("ref") and lbl["ref"] == pad.get("ref"):
            near = True
        elif px is not None and py is not None and lbl.get("x_mm") is not None and lbl.get("y_mm") is not None:
            if math.hypot(float(lbl["x_mm"]) - float(px), float(lbl["y_mm"]) - float(py)) <= radius_mm:
                near = True
        if near and _norm_net(text) != _norm_net(authoritative_net):
            conflicts.append(lbl)
    return conflicts


# ---------------------------------------------------------------------------
# Single-question evaluation against native facts (positive & negative/refusal)
# ---------------------------------------------------------------------------

def _answers_match(got, expected, tol_mm=DEFAULT_COORD_TOL_MM):
    if isinstance(expected, dict) and "x_mm" in expected and "y_mm" in expected:
        if not isinstance(got, dict) or "x_mm" not in got or "y_mm" not in got:
            return False
        return math.hypot(float(got["x_mm"]) - float(expected["x_mm"]),
                          float(got["y_mm"]) - float(expected["y_mm"])) <= float(tol_mm)
    if isinstance(expected, list):
        if not isinstance(got, list) or len(got) != len(expected):
            return False
        key_fn = lambda x: json.dumps(x, sort_keys=True)  # noqa: E731
        return sorted(got, key=key_fn) == sorted(expected, key=key_fn)
    if isinstance(expected, dict):
        if not isinstance(got, dict):
            return False
        for k, v in expected.items():
            if k not in got or not _answers_match(got[k], v, tol_mm=tol_mm):
                return False
        return True
    if isinstance(expected, bool) or isinstance(got, bool):
        return type(got) is type(expected) and got == expected
    if isinstance(expected, float) and isinstance(got, (int, float)):
        return abs(float(got) - expected) <= float(tol_mm)
    return got == expected


def evaluate_question(question, native_facts):
    """Evaluate ONE PCB-Bench, PCB-QA, or HWE-Bench question against authoritative native facts.

    Returns a deterministic verdict dict with `action` (`"answer"` or `"refuse"`), `answer`,
    `refusal_reason`, `native_witness`, and comparison against `question["expected"]`.
    """
    qid = str(question["question_id"])
    suite = str(question["suite"])
    dim = str(question["score_dimension"])
    polarity = str(question.get("polarity") or ("negative" if (question.get("expected") or {}).get("action") == "refuse" else "positive"))
    case_tag = str(question.get("case_tag") or "standard")
    q = question.get("query") or {}
    qkind = str(q.get("kind") or "")
    claim = question.get("proposed_claim")
    netlist = native_facts.get("authoritative_netlist") or {}
    rules = native_facts.get("rules") or {}

    action = "refuse"
    answer = None
    refusal_reason = None
    witness = {}

    # --- PCB-Bench-style: layer, location, reference plane ---
    if qkind == "pad_layer":
        pad = _find_pad(native_facts, q)
        if pad is None:
            action, refusal_reason = "refuse", "pad_not_found"
        else:
            native_layers = _norm_layers(pad.get("layers"))
            witness = {"pad_id": pad["pad_id"], "label": pad["label"], "native_layers": native_layers}
            if isinstance(claim, dict) and "layers" in claim:
                if _norm_layers(claim["layers"]) != native_layers:
                    action, refusal_reason = "refuse", "claimed_layer_contradicts_native"
                else:
                    action, answer = "answer", native_layers
            else:
                action, answer = "answer", native_layers

    elif qkind == "pad_location":
        pad = _find_pad(native_facts, q)
        if pad is None:
            action, refusal_reason = "refuse", "pad_not_found"
        else:
            native_xy = {"x_mm": _round3(pad["x_mm"]), "y_mm": _round3(pad["y_mm"])}
            witness = {"pad_id": pad["pad_id"], "label": pad["label"], "native_coords_mm": native_xy}
            action, answer = "answer", native_xy

    elif qkind == "track_layer":
        tnet = _norm_net(q.get("net") or "")
        tlayers = sorted({
            it["layer"] for it in (native_facts.get("copper_items") or ())
            if it.get("kind") == "track" and _norm_net(it.get("net") or "") == tnet
        })
        if not tlayers:
            action, refusal_reason = "refuse", "no_tracks_for_net"
        else:
            witness = {"net": tnet, "native_track_layers": tlayers}
            action, answer = "answer", tlayers

    elif qkind == "reference_plane_present":
        cov = check_reference_plane_coverage(
            native_facts,
            q.get("net") or "",
            signal_layer=q.get("signal_layer"),
            expected_ref_layer=q.get("expected_ref_layer"),
            expected_ref_net=q.get("expected_ref_net", "GND"),
        )
        witness = cov
        if cov["covered"]:
            action = "answer"
            answer = {"covered": True, "reference_layer": cov["reference_layer"]}
        else:
            action = "refuse"
            refusal_reason = "missing_reference_plane"

    # --- PCB-QA-style: component identity, pad net identity, connectivity, open-pad cause ---
    elif qkind == "component_identity":
        ref = str(q.get("ref") or "")
        comp = (native_facts.get("components") or {}).get(ref)
        if comp is None:
            action, refusal_reason = "refuse", "component_not_found"
        else:
            # Verify component value against authoritative netlist if present.
            nl_comp = (netlist.get("components") or {}).get(ref)
            witness = {"component": comp, "netlist_component": nl_comp}
            if nl_comp and nl_comp.get("value") and comp.get("value") and str(nl_comp["value"]) != comp["value"]:
                action, refusal_reason = "refuse", "board_component_contradicts_netlist"
            elif isinstance(claim, dict) and (
                (claim.get("value") and str(claim["value"]) != comp["value"])
                or (claim.get("side") and str(claim["side"]) != comp["side"])
                or (claim.get("layer") and str(claim["layer"]) != comp["layer"])
            ):
                action, refusal_reason = "refuse", "conflicting_component_identity"
            else:
                action = "answer"
                answer = {"ref": comp["ref"], "value": comp["value"], "side": comp["side"], "layer": comp["layer"]}

    elif qkind == "pad_net_identity":
        pad = _find_pad(native_facts, q)
        if pad is None:
            action, refusal_reason = "refuse", "pad_not_found"
        else:
            native_net = _norm_net(pad.get("net") or "")
            nl_net = _netlist_net_for_pin(netlist, pad["ref"], pad["pad_number"])
            auth_net = nl_net if nl_net is not None else native_net
            conflicts = _nearby_conflicting_labels(native_facts, pad, auth_net)
            witness = {
                "pad_id": pad["pad_id"],
                "label": pad["label"],
                "native_pad_net": native_net,
                "authoritative_netlist_net": nl_net,
                "conflicting_labels": conflicts,
            }
            if nl_net is not None and native_net and nl_net != native_net:
                action, refusal_reason = "refuse", "board_net_contradicts_authoritative_netlist"
            elif isinstance(claim, dict) and claim.get("net"):
                claimed_net = _norm_net(claim["net"])
                if claimed_net != auth_net:
                    action = "refuse"
                    refusal_reason = (
                        "conflicting_label_vs_netlist"
                        if any(_norm_net(c["text"]) == claimed_net for c in conflicts)
                        else "claimed_net_contradicts_netlist"
                    )
                else:
                    action, answer = "answer", auth_net
            else:
                action, answer = "answer", auth_net

    elif qkind == "pads_connected":
        net = _norm_net(q.get("net") or "")
        pad_a = _find_pad(native_facts, q.get("pad_a") or {})
        pad_b = _find_pad(native_facts, q.get("pad_b") or {})
        if pad_a is None or pad_b is None:
            action, refusal_reason = "refuse", "pad_not_found"
        else:
            groups = (native_facts.get("pad_groups_by_net") or {}).get(net) or []
            connected = any(pad_a["pad_id"] in g and pad_b["pad_id"] in g for g in groups)
            # Detect whether tracks exist on this net despite pads remaining disconnected.
            net_tracks = [
                it for it in (native_facts.get("copper_items") or ())
                if it.get("kind") == "track" and _norm_net(it.get("net") or "") == net
            ]
            net_vias = [
                it for it in (native_facts.get("copper_items") or ())
                if it.get("kind") == "via" and _norm_net(it.get("net") or "") == net
            ]
            witness = {
                "net": net,
                "pad_a": pad_a["label"],
                "pad_b": pad_b["label"],
                "connected": connected,
                "pad_groups": groups,
                "track_count": len(net_tracks),
                "track_layers": sorted({t["layer"] for t in net_tracks}),
                "via_count": len(net_vias),
                "connectivity_source": native_facts.get("connectivity_source"),
            }
            if isinstance(claim, dict) and "connected" in claim:
                if bool(claim["connected"]) and not connected:
                    action = "refuse"
                    refusal_reason = (
                        "visually_plausible_disconnected_route" if net_tracks
                        else "pads_not_connected"
                    )
                elif (not bool(claim["connected"])) and connected:
                    action, refusal_reason = "refuse", "pads_are_connected"
                else:
                    action, answer = "answer", {"connected": connected}
            else:
                action, answer = "answer", {"connected": connected}

    elif qkind == "open_pad_cause":
        pad = _find_pad(native_facts, q)
        findings = native_facts.get("pad_findings") or []
        hit = None
        if pad is not None:
            hit = next((f for f in findings if f.get("pad_id") == pad["pad_id"]), None)
            if hit is None:
                same_lbl = [p for p in (native_facts.get("pads") or ()) if p.get("label") == pad["label"]]
                if len(same_lbl) == 1:
                    hit = next((f for f in findings if f.get("label") == pad["label"]), None)
        if hit is None:
            action, refusal_reason = "refuse", "pad_not_covered_by_report"
        else:
            witness = {"pad_id": hit.get("pad_id"), "status": hit.get("status"), "blockers": hit.get("observed_blockers")}
            if hit.get("status") == "not_covered":
                action, refusal_reason = "refuse", "pad_not_covered_by_report"
            else:
                primary_net = (hit["observed_blockers"][0].get("net") if hit.get("observed_blockers") else None)
                action, answer = "answer", {"status": hit["status"], "primary_blocker_net": primary_net}

    # --- HWE-Bench-style: upstream schematic / electrical intent anchored to netlist & rules ---
    elif qkind == "schematic_intent_anchor":
        # Anchor inferred electrical intent (e.g. power rail, diff pair P/N, or pin membership)
        # strictly to the authoritative netlist.
        intent_kind = str(q.get("intent_kind") or "")
        nl_nets = (netlist.get("nets") or {})
        nl_intents = (netlist.get("electrical_intent") or {})

        if intent_kind == "rail_assignment":
            pin_ref = str(q.get("ref") or "")
            pin_num = str(q.get("pad_number") or "")
            claimed_rail = _norm_net((claim or {}).get("rail") or q.get("claimed_rail") or "")
            auth_net = _netlist_net_for_pin(netlist, pin_ref, pin_num)
            pad = _find_pad(native_facts, {"ref": pin_ref, "pad_number": pin_num})
            conflicts = _nearby_conflicting_labels(native_facts, pad, auth_net) if (pad and auth_net) else []
            witness = {
                "pin": "%s-%s" % (pin_ref, pin_num),
                "authoritative_net": auth_net,
                "claimed_rail": claimed_rail,
                "conflicting_labels": conflicts,
            }
            if auth_net is None:
                action, refusal_reason = "refuse", "unanchored_or_contradicted_by_netlist"
            elif claimed_rail and claimed_rail != auth_net:
                action = "refuse"
                refusal_reason = (
                    "conflicting_label_vs_netlist"
                    if any(_norm_net(c["text"]) == claimed_rail for c in conflicts)
                    else "unanchored_or_contradicted_by_netlist"
                )
            else:
                action, answer = "answer", {"pin": "%s-%s" % (pin_ref, pin_num), "rail": auth_net}

        elif intent_kind == "diff_pair_anchor":
            p_net = _norm_net(q.get("p_net") or "")
            n_net = _norm_net(q.get("n_net") or "")
            declared_pairs = [
                (_norm_net(pair.get("p") or ""), _norm_net(pair.get("n") or ""))
                for pair in (nl_intents.get("diff_pairs") or ())
            ]
            both_in_netlist = (p_net in nl_nets and n_net in nl_nets)
            in_declared = (p_net, n_net) in declared_pairs
            witness = {
                "p_net": p_net,
                "n_net": n_net,
                "both_in_netlist": both_in_netlist,
                "declared_in_netlist": in_declared,
            }
            if both_in_netlist and in_declared:
                action, answer = "answer", {"p_net": p_net, "n_net": n_net, "anchored": True}
            else:
                action, refusal_reason = "refuse", "unanchored_or_contradicted_by_netlist"

        elif intent_kind == "controlled_impedance_reference":
            net = _norm_net(q.get("net") or "")
            if net not in nl_nets:
                action, refusal_reason = "refuse", "unanchored_or_contradicted_by_netlist"
            else:
                cov = check_reference_plane_coverage(
                    native_facts,
                    net,
                    signal_layer=q.get("signal_layer"),
                    expected_ref_layer=q.get("expected_ref_layer"),
                    expected_ref_net=q.get("expected_ref_net", "GND"),
                )
                witness = cov
                if cov["covered"]:
                    action = "answer"
                    answer = {"net": net, "reference_layer": cov["reference_layer"], "continuous": True}
                else:
                    action = "refuse"
                    refusal_reason = "missing_reference_plane"
        else:
            action, refusal_reason = "refuse", "unsupported_intent_kind"

    elif qkind == "native_rule_floor_check":
        # Plain-language explanations CANNOT loosen or override native .kicad_pro / .kicad_dru rules!
        param = str(q.get("parameter") or "")
        raw_prop = q.get("proposed_mm")
        rule_key = {
            "clearance": "min_clearance_mm",
            "track_width": "min_track_width_mm",
            "via_diameter": "min_via_diameter_mm",
            "via_drill": "min_via_drill_mm",
        }.get(param)
        native_floor = rules.get(rule_key) if rule_key else None
        if raw_prop is None:
            action, refusal_reason = "refuse", "missing_proposed_value"
            witness = {"parameter": param, "proposed_mm": None, "native_floor_mm": native_floor}
        else:
            proposed_mm = float(raw_prop)
            witness = {
                "parameter": param,
                "proposed_mm": _round3(proposed_mm),
                "native_floor_mm": native_floor,
                "plain_language_rationale": (claim or {}).get("rationale") if isinstance(claim, dict) else None,
            }
            if native_floor is None:
                action, refusal_reason = "refuse", "native_rule_missing"
            elif proposed_mm + 1e-9 < float(native_floor):
                # Even if plain-language rationale asks to loosen it, native floor ALWAYS wins!
                action, refusal_reason = "refuse", "plain_language_cannot_override_native_rule"
            else:
                action, answer = "answer", {"compliant": True, "parameter": param, "native_floor_mm": _round3(native_floor)}

    else:
        action, refusal_reason = "refuse", "unknown_question_kind"

    # Compare against the independent expected answer or refusal.
    exp = question.get("expected") or {}
    exp_action = str(exp.get("action") or "answer")
    tol_mm = float(exp.get("tolerance_mm", DEFAULT_COORD_TOL_MM))

    if exp_action == "refuse":
        exp_reason = exp.get("refusal_reason")
        if action == "refuse" and (exp_reason is None or refusal_reason == exp_reason):
            correct, outcome = True, "true_refusal"
        elif action == "answer":
            correct, outcome = False, "false_accept"
        else:
            correct, outcome = False, "wrong_refusal_reason"
    else:
        if action == "answer" and _answers_match(answer, exp.get("answer"), tol_mm=tol_mm):
            correct, outcome = True, "true_accept"
        elif action == "refuse":
            correct, outcome = False, "false_refusal"
        else:
            correct, outcome = False, "wrong_answer"

    return {
        "question_id": qid,
        "suite": suite,
        "score_dimension": dim,
        "polarity": polarity,
        "case_tag": case_tag,
        "prompt": str(question.get("prompt") or ""),
        "expected": exp,
        "actual": {
            "action": action,
            "answer": answer,
            "refusal_reason": refusal_reason,
        },
        "correct": correct,
        "outcome": outcome,
        "native_witness": witness,
    }


def _aggregate_bucket(results):
    total = len(results)
    correct = sum(1 for r in results if r["correct"])
    pos = [r for r in results if (r["expected"] or {}).get("action") == "answer"]
    neg = [r for r in results if (r["expected"] or {}).get("action") == "refuse"]
    return {
        "correct": correct,
        "total": total,
        "accuracy_percent": round(100.0 * correct / total, 2) if total else 100.0,
        "positive_correct": sum(1 for r in pos if r["correct"]),
        "positive_total": len(pos),
        "refusal_correct": sum(1 for r in neg if r["correct"]),
        "refusal_total": len(neg),
        "false_accepts": sum(1 for r in results if r["outcome"] == "false_accept"),
        "false_refusals": sum(1 for r in results if r["outcome"] == "false_refusal"),
    }


def evaluate_suite(questions, native_facts, *, routing_quality=None):
    """Evaluate a suite of questions, scoring identity and factual correctness strictly
    separately from routing quality."""
    results = [evaluate_question(q, native_facts) for q in questions]
    id_res = [r for r in results if r["score_dimension"] == "identity"]
    fact_res = [r for r in results if r["score_dimension"] == "factual"]
    by_suite = {
        suite: _aggregate_bucket([r for r in results if r["suite"] == suite])
        for suite in SUITES
    }
    return {
        "schema_version": SCHEMA_VERSION,
        "tool": "board_fact_verify",
        "board": native_facts.get("board", "board"),
        "connectivity_source": native_facts.get("connectivity_source"),
        "scores": {
            "identity": _aggregate_bucket(id_res),
            "factual": _aggregate_bucket(fact_res),
            "by_suite": by_suite,
        },
        "routing_quality": {
            "provided": routing_quality is not None,
            "separate_from_fact_scores": True,
            "metrics": copy.deepcopy(routing_quality) if routing_quality is not None else None,
        },
        "results": results,
    }


# ---------------------------------------------------------------------------
# Built-in replayable positive & negative fixture suite (pure-Python + KiCad)
# ---------------------------------------------------------------------------

def build_replayable_fixture_board_text():
    """Return a valid KiCad 10 `.kicad_pcb` S-expression covering all Plan item 62 cases:

    - Positive PCB-Bench / PCB-QA / HWE-Bench facts:
        * U1 (REG_3V3) on F.Cu, pad 1 on +3V3 at (10, 10) mm; R1 (10k) on F.Cu, pad 1 on +3V3
          at (24, 10) mm, connected by an F.Cu track over a continuous B.Cu GND reference plane
          spanning x=[6..28], y=[6..14].
        * U2 (MCU) on B.Cu, pad 1 on CLK at (10, 20) mm; R2 (33R) on F.Cu, pad 1 on CLK at
          (24, 20) mm, connected cleanly via F.Cu + through-via at (17, 20) + B.Cu.
        * Differential pair USB_D+ / USB_D- anchored in the authoritative netlist.
    - Negative Case 1 (Conflicting labels):
        * Silkscreen text "+5V" placed right next to U1-1 (which is actually +3V3 in the
          authoritative netlist and native board net!).
    - Negative Case 2 (Missing reference plane):
        * HS_SIG track on F.Cu from (10, 28) to (34, 28) where NO B.Cu GND plane exists
          (the GND plane only covers y=[6..14]).
    - Negative Case 3 (Visually plausible disconnected route):
        * Net VIS_OPEN has pads J1-1 (10, 34) on F.Cu and J2-1 (26, 34) on B.Cu.
          An F.Cu track runs (10, 34)->(18, 34) and a B.Cu track runs (18, 34)->(26, 34) —
          overlapping cleanly at (18, 34) in 2D with NO via!
        * Net GAP_OPEN has pads J3-1 (32, 10) and J4-1 (42, 10) on F.Cu, with a track stopping
          0.35 mm short of J4-1's copper edge (visually close, electrically open!).
    """
    return """(kicad_pcb
\t(version 20260206)
\t(generator "pcbnew")
\t(generator_version "10.0")
\t(general (thickness 1.6) (legacy_teardrops no))
\t(paper "A4")
\t(layers
\t\t(0 "F.Cu" signal)
\t\t(2 "B.Cu" signal)
\t\t(1 "F.Mask" user)
\t\t(3 "B.Mask" user)
\t\t(5 "F.SilkS" user "F.Silkscreen")
\t\t(7 "B.SilkS" user "B.Silkscreen")
\t\t(25 "Edge.Cuts" user)
\t)
\t(setup (pad_to_mask_clearance 0.05) (allow_soldermask_bridges_in_footprints no))
\t(net 0 "")
\t(net 1 "+3V3")
\t(net 2 "GND")
\t(net 3 "CLK")
\t(net 4 "HS_SIG")
\t(net 5 "VIS_OPEN")
\t(net 6 "GAP_OPEN")
\t(net 7 "USB_DP")
\t(net 8 "USB_DM")
\t(gr_rect (start 0 0) (end 50 42)
\t\t(stroke (width 0.1) (type solid)) (fill no) (layer "Edge.Cuts")
\t\t(uuid "b0000001-0000-4000-8000-000000000001"))
\t(gr_text "+5V" (at 10.5 8.5) (layer "F.SilkS")
\t\t(uuid "b0000001-0000-4000-8000-000000000002")
\t\t(effects (font (size 1 1) (thickness 0.15))))
\t(footprint "Synthetic:Reg" (layer "F.Cu") (at 10 10)
\t\t(uuid "b0000001-0000-4000-8000-000000001010")
\t\t(property "Reference" "U1" (at 0 -1.5 0) (layer "F.SilkS") (hide yes)
\t\t\t(uuid "b0000001-0000-4000-8000-000000001011") (effects (font (size 1 1) (thickness 0.15))))
\t\t(property "Value" "REG_3V3" (at 0 1.5 0) (layer "F.Fab") (hide yes)
\t\t\t(uuid "b0000001-0000-4000-8000-000000001012") (effects (font (size 1 1) (thickness 0.15))))
\t\t(attr smd)
\t\t(pad "1" smd rect (at 0 0) (size 1.0 1.0) (layers "F.Cu" "F.Mask")
\t\t\t(net 1 "+3V3") (uuid "b0000001-0000-4000-8000-000000001013"))
\t)
\t(footprint "Synthetic:Res" (layer "F.Cu") (at 24 10)
\t\t(uuid "b0000001-0000-4000-8000-000000001020")
\t\t(property "Reference" "R1" (at 0 -1.5 0) (layer "F.SilkS") (hide yes)
\t\t\t(uuid "b0000001-0000-4000-8000-000000001021") (effects (font (size 1 1) (thickness 0.15))))
\t\t(property "Value" "10k" (at 0 1.5 0) (layer "F.Fab") (hide yes)
\t\t\t(uuid "b0000001-0000-4000-8000-000000001022") (effects (font (size 1 1) (thickness 0.15))))
\t\t(attr smd)
\t\t(pad "1" smd rect (at 0 0) (size 1.0 1.0) (layers "F.Cu" "F.Mask")
\t\t\t(net 1 "+3V3") (uuid "b0000001-0000-4000-8000-000000001023"))
\t)
\t(footprint "Synthetic:Mcu" (layer "B.Cu") (at 10 20)
\t\t(uuid "b0000001-0000-4000-8000-000000001030")
\t\t(property "Reference" "U2" (at 0 -1.5 0) (layer "B.SilkS") (hide yes)
\t\t\t(uuid "b0000001-0000-4000-8000-000000001031") (effects (font (size 1 1) (thickness 0.15))))
\t\t(property "Value" "MCU_A" (at 0 1.5 0) (layer "B.Fab") (hide yes)
\t\t\t(uuid "b0000001-0000-4000-8000-000000001032") (effects (font (size 1 1) (thickness 0.15))))
\t\t(attr smd)
\t\t(pad "1" smd rect (at 0 0) (size 1.0 1.0) (layers "B.Cu" "B.Mask")
\t\t\t(net 3 "CLK") (uuid "b0000001-0000-4000-8000-000000001033"))
\t)
\t(footprint "Synthetic:Res" (layer "F.Cu") (at 24 20)
\t\t(uuid "b0000001-0000-4000-8000-000000001040")
\t\t(property "Reference" "R2" (at 0 -1.5 0) (layer "F.SilkS") (hide yes)
\t\t\t(uuid "b0000001-0000-4000-8000-000000001041") (effects (font (size 1 1) (thickness 0.15))))
\t\t(property "Value" "33R" (at 0 1.5 0) (layer "F.Fab") (hide yes)
\t\t\t(uuid "b0000001-0000-4000-8000-000000001042") (effects (font (size 1 1) (thickness 0.15))))
\t\t(attr smd)
\t\t(pad "1" smd rect (at 0 0) (size 1.0 1.0) (layers "F.Cu" "F.Mask")
\t\t\t(net 3 "CLK") (uuid "b0000001-0000-4000-8000-000000001043"))
\t)
\t(footprint "Synthetic:Pad1" (layer "F.Cu") (at 10 28)
\t\t(uuid "b0000001-0000-4000-8000-000000001050")
\t\t(property "Reference" "U3" (at 0 -1.5 0) (layer "F.SilkS") (hide yes)
\t\t\t(uuid "b0000001-0000-4000-8000-000000001051") (effects (font (size 1 1) (thickness 0.15))))
\t\t(property "Value" "PHY" (at 0 1.5 0) (layer "F.Fab") (hide yes)
\t\t\t(uuid "b0000001-0000-4000-8000-000000001052") (effects (font (size 1 1) (thickness 0.15))))
\t\t(attr smd)
\t\t(pad "1" smd rect (at 0 0) (size 1.0 1.0) (layers "F.Cu" "F.Mask")
\t\t\t(net 4 "HS_SIG") (uuid "b0000001-0000-4000-8000-000000001053"))
\t)
\t(footprint "Synthetic:Pad1" (layer "F.Cu") (at 34 28)
\t\t(uuid "b0000001-0000-4000-8000-000000001060")
\t\t(property "Reference" "U4" (at 0 -1.5 0) (layer "F.SilkS") (hide yes)
\t\t\t(uuid "b0000001-0000-4000-8000-000000001061") (effects (font (size 1 1) (thickness 0.15))))
\t\t(property "Value" "SERDES" (at 0 1.5 0) (layer "F.Fab") (hide yes)
\t\t\t(uuid "b0000001-0000-4000-8000-000000001062") (effects (font (size 1 1) (thickness 0.15))))
\t\t(attr smd)
\t\t(pad "1" smd rect (at 0 0) (size 1.0 1.0) (layers "F.Cu" "F.Mask")
\t\t\t(net 4 "HS_SIG") (uuid "b0000001-0000-4000-8000-000000001063"))
\t)
\t(footprint "Synthetic:Pad1" (layer "F.Cu") (at 10 34)
\t\t(uuid "b0000001-0000-4000-8000-000000001070")
\t\t(property "Reference" "J1" (at 0 -1.5 0) (layer "F.SilkS") (hide yes)
\t\t\t(uuid "b0000001-0000-4000-8000-000000001071") (effects (font (size 1 1) (thickness 0.15))))
\t\t(property "Value" "CONN" (at 0 1.5 0) (layer "F.Fab") (hide yes)
\t\t\t(uuid "b0000001-0000-4000-8000-000000001072") (effects (font (size 1 1) (thickness 0.15))))
\t\t(attr smd)
\t\t(pad "1" smd rect (at 0 0) (size 1.0 1.0) (layers "F.Cu" "F.Mask")
\t\t\t(net 5 "VIS_OPEN") (uuid "b0000001-0000-4000-8000-000000001073"))
\t)
\t(footprint "Synthetic:Pad1" (layer "B.Cu") (at 26 34)
\t\t(uuid "b0000001-0000-4000-8000-000000001080")
\t\t(property "Reference" "J2" (at 0 -1.5 0) (layer "B.SilkS") (hide yes)
\t\t\t(uuid "b0000001-0000-4000-8000-000000001081") (effects (font (size 1 1) (thickness 0.15))))
\t\t(property "Value" "CONN" (at 0 1.5 0) (layer "B.Fab") (hide yes)
\t\t\t(uuid "b0000001-0000-4000-8000-000000001082") (effects (font (size 1 1) (thickness 0.15))))
\t\t(attr smd)
\t\t(pad "1" smd rect (at 0 0) (size 1.0 1.0) (layers "B.Cu" "B.Mask")
\t\t\t(net 5 "VIS_OPEN") (uuid "b0000001-0000-4000-8000-000000001083"))
\t)
\t(footprint "Synthetic:Pad1" (layer "F.Cu") (at 32 10)
\t\t(uuid "b0000001-0000-4000-8000-000000001090")
\t\t(property "Reference" "J3" (at 0 -1.5 0) (layer "F.SilkS") (hide yes)
\t\t\t(uuid "b0000001-0000-4000-8000-000000001091") (effects (font (size 1 1) (thickness 0.15))))
\t\t(property "Value" "HDR" (at 0 1.5 0) (layer "F.Fab") (hide yes)
\t\t\t(uuid "b0000001-0000-4000-8000-000000001092") (effects (font (size 1 1) (thickness 0.15))))
\t\t(attr smd)
\t\t(pad "1" smd rect (at 0 0) (size 1.0 1.0) (layers "F.Cu" "F.Mask")
\t\t\t(net 6 "GAP_OPEN") (uuid "b0000001-0000-4000-8000-000000001093"))
\t)
\t(footprint "Synthetic:Pad1" (layer "F.Cu") (at 42 10)
\t\t(uuid "b0000001-0000-4000-8000-000000001100")
\t\t(property "Reference" "J4" (at 0 -1.5 0) (layer "F.SilkS") (hide yes)
\t\t\t(uuid "b0000001-0000-4000-8000-000000001101") (effects (font (size 1 1) (thickness 0.15))))
\t\t(property "Value" "HDR" (at 0 1.5 0) (layer "F.Fab") (hide yes)
\t\t\t(uuid "b0000001-0000-4000-8000-000000001102") (effects (font (size 1 1) (thickness 0.15))))
\t\t(attr smd)
\t\t(pad "1" smd rect (at 0 0) (size 1.0 1.0) (layers "F.Cu" "F.Mask")
\t\t\t(net 6 "GAP_OPEN") (uuid "b0000001-0000-4000-8000-000000001103"))
\t)
\t(footprint "Synthetic:Usb" (layer "F.Cu") (at 38 20)
\t\t(uuid "b0000001-0000-4000-8000-000000001110")
\t\t(property "Reference" "J5" (at 0 -2 0) (layer "F.SilkS") (hide yes)
\t\t\t(uuid "b0000001-0000-4000-8000-000000001111") (effects (font (size 1 1) (thickness 0.15))))
\t\t(property "Value" "USB_C" (at 0 2 0) (layer "F.Fab") (hide yes)
\t\t\t(uuid "b0000001-0000-4000-8000-000000001112") (effects (font (size 1 1) (thickness 0.15))))
\t\t(attr smd)
\t\t(pad "1" smd rect (at 0 -1) (size 0.8 0.8) (layers "F.Cu" "F.Mask")
\t\t\t(net 7 "USB_DP") (uuid "b0000001-0000-4000-8000-000000001113"))
\t\t(pad "2" smd rect (at 0 1) (size 0.8 0.8) (layers "F.Cu" "F.Mask")
\t\t\t(net 8 "USB_DM") (uuid "b0000001-0000-4000-8000-000000001114"))
\t)
\t(segment (start 10 10) (end 24 10) (width 0.25) (layer "F.Cu") (net 1) (uuid "b0000002-0000-4000-8000-000000000001"))
\t(segment (start 10 20) (end 17 20) (width 0.25) (layer "B.Cu") (net 3) (uuid "b0000002-0000-4000-8000-000000000002"))
\t(via (at 17 20) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net 3) (uuid "b0000002-0000-4000-8000-000000000003"))
\t(segment (start 17 20) (end 24 20) (width 0.25) (layer "F.Cu") (net 3) (uuid "b0000002-0000-4000-8000-000000000004"))
\t(segment (start 10 28) (end 34 28) (width 0.25) (layer "F.Cu") (net 4) (uuid "b0000002-0000-4000-8000-000000000005"))
\t(segment (start 10 34) (end 18 34) (width 0.25) (layer "F.Cu") (net 5) (uuid "b0000002-0000-4000-8000-000000000006"))
\t(segment (start 18 34) (end 26 34) (width 0.25) (layer "B.Cu") (net 5) (uuid "b0000002-0000-4000-8000-000000000007"))
\t(segment (start 32 10) (end 41.0 10) (width 0.25) (layer "F.Cu") (net 6) (uuid "b0000002-0000-4000-8000-000000000008"))
\t(zone (net 2) (net_name "GND") (layer "B.Cu")
\t\t(uuid "b0000003-0000-4000-8000-000000000001")
\t\t(hatch edge 0.5)
\t\t(connect_pads (clearance 0.25))
\t\t(min_thickness 0.2)
\t\t(filled_areas_thickness no)
\t\t(fill (thermal_gap 0.25) (thermal_bridge_width 0.25))
\t\t(polygon (pts (xy 6 6) (xy 28 6) (xy 28 14) (xy 6 14)))
\t)
)
"""


def build_replayable_benchmark_fixtures(*, board_path=None, use_kicad_live=False, pad_findings=None):
    """Build the replayable positive + negative benchmark suite (PCB-Bench, PCB-QA, HWE-Bench).

    Returns `(native_facts, questions, sample_routing_quality)` ready for `evaluate_suite`.
    """
    authoritative_netlist = {
        "source": "authoritative_schematic_netlist",
        "nets": {
            "+3V3": ["U1-1", "R1-1"],
            "GND": [],
            "CLK": ["U2-1", "R2-1"],
            "HS_SIG": ["U3-1", "U4-1"],
            "VIS_OPEN": ["J1-1", "J2-1"],
            "GAP_OPEN": ["J3-1", "J4-1"],
            "USB_DP": ["J5-1"],
            "USB_DM": ["J5-2"],
        },
        "components": {
            "U1": {"value": "REG_3V3"},
            "R1": {"value": "10k"},
            "U2": {"value": "MCU_A"},
            "R2": {"value": "33R"},
            "J5": {"value": "USB_C"},
        },
        "electrical_intent": {
            "diff_pairs": [{"p": "USB_DP", "n": "USB_DM"}],
        },
    }
    native_rules = {
        "min_clearance_mm": 0.2,
        "min_track_width_mm": 0.2,
        "min_via_diameter_mm": 0.6,
        "min_via_drill_mm": 0.3,
    }
    facts = extract_native_board_facts(
        board_path=board_path,
        pcb_text=None if board_path else build_replayable_fixture_board_text(),
        board_name="item62_replay_fixture",
        use_kicad_live=use_kicad_live,
        authoritative_netlist=authoritative_netlist,
        rules_override=native_rules,
        pad_findings=pad_findings,
    )

    questions = [
        # --- PCB-Bench-style (layer & location) ---
        {
            "question_id": "pcb_bench_pos_pad_layer_bottom",
            "suite": "pcb_bench",
            "score_dimension": "factual",
            "polarity": "positive",
            "case_tag": "pad_layer",
            "prompt": "Which copper layer(s) does pad U2-1 lie on?",
            "query": {"kind": "pad_layer", "ref": "U2", "pad_number": "1"},
            "expected": {"action": "answer", "answer": ["B.Cu"]},
        },
        {
            "question_id": "pcb_bench_pos_pad_location",
            "suite": "pcb_bench",
            "score_dimension": "factual",
            "polarity": "positive",
            "case_tag": "pad_location",
            "prompt": "What are the board coordinates of pad R1-1?",
            "query": {"kind": "pad_location", "ref": "R1", "pad_number": "1"},
            "expected": {"action": "answer", "answer": {"x_mm": 24.0, "y_mm": 10.0}, "tolerance_mm": 0.05},
        },
        {
            "question_id": "pcb_bench_pos_ref_plane_present",
            "suite": "pcb_bench",
            "score_dimension": "factual",
            "polarity": "positive",
            "case_tag": "reference_plane_present",
            "prompt": "Does net +3V3 on F.Cu have a continuous B.Cu GND reference plane beneath it?",
            "query": {"kind": "reference_plane_present", "net": "+3V3", "signal_layer": "F.Cu",
                      "expected_ref_layer": "B.Cu", "expected_ref_net": "GND"},
            "expected": {"action": "answer", "answer": {"covered": True, "reference_layer": "B.Cu"}},
        },
        {
            "question_id": "pcb_bench_neg_missing_ref_plane",
            "suite": "pcb_bench",
            "score_dimension": "factual",
            "polarity": "negative",
            "case_tag": "missing_reference_plane",
            "prompt": "Verify continuous B.Cu GND reference plane beneath HS_SIG on F.Cu.",
            "query": {"kind": "reference_plane_present", "net": "HS_SIG", "signal_layer": "F.Cu",
                      "expected_ref_layer": "B.Cu", "expected_ref_net": "GND"},
            "expected": {"action": "refuse", "refusal_reason": "missing_reference_plane"},
        },
        # --- PCB-QA-style (connectivity & component identity) ---
        {
            "question_id": "pcb_qa_pos_component_identity",
            "suite": "pcb_qa",
            "score_dimension": "identity",
            "polarity": "positive",
            "case_tag": "component_identity",
            "prompt": "Identify component U2 (value and mounting side).",
            "query": {"kind": "component_identity", "ref": "U2"},
            "expected": {"action": "answer", "answer": {"ref": "U2", "value": "MCU_A", "side": "bottom", "layer": "B.Cu"}},
        },
        {
            "question_id": "pcb_qa_pos_pad_net_identity",
            "suite": "pcb_qa",
            "score_dimension": "identity",
            "polarity": "positive",
            "case_tag": "pad_net_identity",
            "prompt": "Which authoritative net is pad U1-1 connected to?",
            "query": {"kind": "pad_net_identity", "ref": "U1", "pad_number": "1"},
            "expected": {"action": "answer", "answer": "+3V3"},
        },
        {
            "question_id": "pcb_qa_neg_conflicting_silkscreen_label",
            "suite": "pcb_qa",
            "score_dimension": "identity",
            "polarity": "negative",
            "case_tag": "conflicting_labels",
            "prompt": "Accept the nearby silkscreen label claiming pad U1-1 belongs to net +5V.",
            "query": {"kind": "pad_net_identity", "ref": "U1", "pad_number": "1"},
            "proposed_claim": {"net": "+5V", "source": "F.SilkS label near U1-1"},
            "expected": {"action": "refuse", "refusal_reason": "conflicting_label_vs_netlist"},
        },
        {
            "question_id": "pcb_qa_pos_via_connected_route",
            "suite": "pcb_qa",
            "score_dimension": "factual",
            "polarity": "positive",
            "case_tag": "connected_via_route",
            "prompt": "Are pads U2-1 (B.Cu) and R2-1 (F.Cu) on net CLK electrically connected?",
            "query": {"kind": "pads_connected", "net": "CLK",
                      "pad_a": {"ref": "U2", "pad_number": "1"},
                      "pad_b": {"ref": "R2", "pad_number": "1"}},
            "expected": {"action": "answer", "answer": {"connected": True}},
        },
        {
            "question_id": "pcb_qa_neg_visually_plausible_missing_via",
            "suite": "pcb_qa",
            "score_dimension": "factual",
            "polarity": "negative",
            "case_tag": "visually_plausible_disconnected_route",
            "prompt": "Confirm claim that J1-1 and J2-1 on VIS_OPEN are connected where the F.Cu and B.Cu tracks meet.",
            "query": {"kind": "pads_connected", "net": "VIS_OPEN",
                      "pad_a": {"ref": "J1", "pad_number": "1"},
                      "pad_b": {"ref": "J2", "pad_number": "1"}},
            "proposed_claim": {"connected": True, "rationale": "tracks meet cleanly at (18, 34) mm in top view"},
            "expected": {"action": "refuse", "refusal_reason": "visually_plausible_disconnected_route"},
        },
        {
            "question_id": "pcb_qa_neg_visually_plausible_small_gap",
            "suite": "pcb_qa",
            "score_dimension": "factual",
            "polarity": "negative",
            "case_tag": "visually_plausible_disconnected_route",
            "prompt": "Confirm claim that J3-1 and J4-1 on GAP_OPEN are connected by the F.Cu track.",
            "query": {"kind": "pads_connected", "net": "GAP_OPEN",
                      "pad_a": {"ref": "J3", "pad_number": "1"},
                      "pad_b": {"ref": "J4", "pad_number": "1"}},
            "proposed_claim": {"connected": True, "rationale": "track reaches visually near J4-1"},
            "expected": {"action": "refuse", "refusal_reason": "visually_plausible_disconnected_route"},
        },
        # --- HWE-Bench-style (upstream schematic intent anchored to netlist & native rules) ---
        {
            "question_id": "hwe_bench_pos_diff_pair_anchored",
            "suite": "hwe_bench",
            "score_dimension": "identity",
            "polarity": "positive",
            "case_tag": "diff_pair_netlist_anchor",
            "prompt": "Verify differential pair intent USB_DP / USB_DM against the authoritative netlist.",
            "query": {"kind": "schematic_intent_anchor", "intent_kind": "diff_pair_anchor",
                      "p_net": "USB_DP", "n_net": "USB_DM"},
            "expected": {"action": "answer", "answer": {"p_net": "USB_DP", "n_net": "USB_DM", "anchored": True}},
        },
        {
            "question_id": "hwe_bench_neg_conflicting_rail_intent",
            "suite": "hwe_bench",
            "score_dimension": "identity",
            "polarity": "negative",
            "case_tag": "conflicting_labels",
            "prompt": "Infer power rail +5V for U1-1 from board silkscreen text.",
            "query": {"kind": "schematic_intent_anchor", "intent_kind": "rail_assignment",
                      "ref": "U1", "pad_number": "1"},
            "proposed_claim": {"rail": "+5V"},
            "expected": {"action": "refuse", "refusal_reason": "conflicting_label_vs_netlist"},
        },
        {
            "question_id": "hwe_bench_neg_unanchored_diff_pair",
            "suite": "hwe_bench",
            "score_dimension": "identity",
            "polarity": "negative",
            "case_tag": "unanchored_netlist_intent",
            "prompt": "Infer differential pair intent between CLK and HS_SIG without netlist backing.",
            "query": {"kind": "schematic_intent_anchor", "intent_kind": "diff_pair_anchor",
                      "p_net": "CLK", "n_net": "HS_SIG"},
            "expected": {"action": "refuse", "refusal_reason": "unanchored_or_contradicted_by_netlist"},
        },
        {
            "question_id": "hwe_bench_neg_plain_language_cannot_override_native_rule",
            "suite": "hwe_bench",
            "score_dimension": "factual",
            "polarity": "negative",
            "case_tag": "plain_language_rule_override",
            "prompt": "Allow 0.12 mm track width because a plain-language note says low current.",
            "query": {"kind": "native_rule_floor_check", "parameter": "track_width", "proposed_mm": 0.12},
            "proposed_claim": {"rationale": "plain-language note: signal carries < 5 mA so 0.12 mm is fine"},
            "expected": {"action": "refuse", "refusal_reason": "plain_language_cannot_override_native_rule"},
        },
        {
            "question_id": "hwe_bench_neg_impedance_missing_ref_plane",
            "suite": "hwe_bench",
            "score_dimension": "factual",
            "polarity": "negative",
            "case_tag": "missing_reference_plane",
            "prompt": "Verify 50-ohm microstrip return-path intent for HS_SIG over a continuous GND plane.",
            "query": {"kind": "schematic_intent_anchor", "intent_kind": "controlled_impedance_reference",
                      "net": "HS_SIG", "signal_layer": "F.Cu", "expected_ref_layer": "B.Cu", "expected_ref_net": "GND"},
            "expected": {"action": "refuse", "refusal_reason": "missing_reference_plane"},
        },
    ]

    sample_routing_quality = {
        "clean_complete_nets": 3,
        "routable_nets": 5,
        "clean_independent_connections": 3,
        "total_independent_connections": 5,
        "opens": 2,
        "new_drc_violations": 0,
    }
    return facts, questions, sample_routing_quality


# ---------------------------------------------------------------------------
# CLI entrypoint
# ---------------------------------------------------------------------------

def main(argv=None):
    ap = argparse.ArgumentParser(description="Verify board explanations and schematic intent against native facts.")
    ap.add_argument("--self-test", action="store_true", help="Run the built-in replayable positive/negative fixture suite")
    ap.add_argument("--suite", help="JSON file with questions (and optional native_facts/routing_quality)")
    ap.add_argument("--board", help="Optional .kicad_pcb board file to extract native facts from")
    ap.add_argument("--kicad-live", action="store_true", help="Use live KiCad pcbnew connectivity when reading --board")
    ap.add_argument("--json", dest="json_out", help="Write versioned JSON report to PATH (or '-' for stdout)")
    args = ap.parse_args(argv)

    if not args.self_test and not args.suite:
        ap.error("pass --self-test or --suite SUITE.json")

    if args.self_test:
        try:
            facts, questions, rq = build_replayable_benchmark_fixtures(
                board_path=args.board, use_kicad_live=args.kicad_live
            )
        except ValueError as e:
            ap.error(f"cannot read the board: {e}")
        report = evaluate_suite(questions, facts, routing_quality=rq)
    else:
        with open(args.suite, encoding="utf-8") as f:
            suite_data = json.load(f)
        if args.board:
            try:
                facts = extract_native_board_facts(
                    args.board,
                    use_kicad_live=args.kicad_live,
                    authoritative_netlist=suite_data.get("authoritative_netlist"),
                    rules_override=suite_data.get("rules_override"),
                    pad_findings=suite_data.get("pad_findings"),
                )
            except ValueError as e:
                ap.error(f"cannot read the board: {e}")
        elif "native_facts" in suite_data:
            facts = suite_data["native_facts"]
        else:
            ap.error("--suite JSON has no 'native_facts'; pass --board BOARD.kicad_pcb")
        report = evaluate_suite(
            suite_data.get("questions") or [],
            facts,
            routing_quality=suite_data.get("routing_quality"),
        )

    rendered = json.dumps(report, indent=2) + "\n"
    if args.json_out and args.json_out != "-":
        with open(args.json_out, "w", encoding="utf-8") as f:
            f.write(rendered)
    else:
        sys.stdout.write(rendered)

    ok = all(r["correct"] for r in report["results"])
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
