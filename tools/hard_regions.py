#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Deterministic hard-region cutter, verifier, and reporter (plan item 282).

Cuts a fixed bounding-box region from a public KiCad board:
  1. Keeps every pad whose centre lies inside the cut box [x0, x1] x [y0, y1] (in integer nm).
  2. Finds every named net that has at least one pad inside the box and at least one pad
     outside the box (a crossing net), and places one deterministic through-hole anchor pad
     outside the box edge along the crossing side so the net stays routable and testable.
  3. Clips and keeps the designer's copper (segments, arcs, vias) inside the box for the
     kept nets as the reference copper.
  4. Writes canonical KiCad S-expression output with integer-nm formatting, sorted entities,
     deterministic UUIDs, and LF line endings so every platform gets identical bytes.

Usage:
  python3 tools/hard_regions.py cut BOARD --box X0 Y0 X1 Y1 --out DIR --id NAME [options]
  python3 tools/hard_regions.py check DIR
  python3 tools/hard_regions.py report DIR [--results RESULTS.json]
"""
import argparse
from decimal import Decimal, ROUND_HALF_UP
import fnmatch
import hashlib
import json
import math
import os
from pathlib import Path
import re
import sys
import uuid

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)
import drc_physical_compare as dpc  # noqa: E402
import kicad_noswig as ns  # noqa: E402

SCHEMA = 1
CATALOG_FILE = "regions.json"
RESULTS_FILE = "results.json"
REGION_TYPES = ("two_layer_bus", "fine_pitch", "array_escape")
DEFAULT_ANCHOR_OFFSET_MM = 1.5
DEFAULT_BORDER_MARGIN_MM = 2.0
CUTTER_RULE_VERSION = "hard-region-v1"
KICAD_PCB_VERSION = "20241229"

# Pad sub-elements dropped during canonical normalization (replaced or unused in cut regions).
_DROP_PAD_KEYS = frozenset({"uuid", "tstamp", "net", "teardrops", "zone_connect", "thermal_bridge_angle"})
# Footprint attributes copied verbatim when present.
_KEEP_FP_KEYS = frozenset({"attr", "solder_mask_margin", "solder_paste_margin", "solder_paste_margin_ratio", "clearance"})

_TOKEN_ZONE_SCAN = re.compile(r'"(?:\\.|[^"\\])*"|[()]')
_STANDARD_NON_CU_LAYERS = (
    (1, "F.Mask", "user"),
    (3, "B.Mask", "user"),
    (5, "F.SilkS", "user"),
    (7, "B.SilkS", "user"),
    (13, "F.Paste", "user"),
    (15, "B.Paste", "user"),
    (25, "Edge.Cuts", "user"),
    (29, "B.CrtYd", "user"),
    (31, "F.CrtYd", "user"),
    (33, "B.Fab", "user"),
    (35, "F.Fab", "user"),
)


def _canonical_cu_layer_id(name):
    """Map a copper layer name to its canonical KiCad 9/10 (version 20241229) layer ID."""
    if name == "F.Cu":
        return 0, 0
    if name == "B.Cu":
        return 2, 1000
    m = re.fullmatch(r"In(\d+)\.Cu", name)
    if m:
        idx = int(m.group(1))
        return 2 + 2 * idx, idx
    raise ValueError(f"unsupported copper layer name: {name}")


def mm_to_nm(value):
    """Convert millimetres (str, int, float, or Decimal) to exact integer nanometres."""
    dec = Decimal(str(value).strip()) * Decimal(1_000_000)
    return int(dec.quantize(Decimal("1"), rounding=ROUND_HALF_UP))


def nm_to_mm(nm):
    """Format integer nanometres as canonical millimetres without float formatting drift."""
    nm = int(nm)
    if nm == 0:
        return "0"
    sign = "-" if nm < 0 else ""
    whole, frac = divmod(abs(nm), 1_000_000)
    if frac == 0:
        return f"{sign}{whole}"
    return f"{sign}{whole}.{frac:06d}".rstrip("0")


def deterministic_uuid(region_id, kind, key):
    """Cross-platform deterministic UUIDv5 for every emitted KiCad entity."""
    payload = f"hyperroute/{CUTTER_RULE_VERSION}/{region_id}/{kind}/{key}"
    return str(uuid.uuid5(uuid.NAMESPACE_URL, payload))


def sha256_bytes(data):
    return hashlib.sha256(data).hexdigest()


def sha256_file(path):
    digest = hashlib.sha256()
    with open(path, "rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()


def quote_str(text):
    escaped = (
        text.replace("\\", "\\\\")
        .replace('"', '\\"')
        .replace("\n", "\\n")
        .replace("\r", "\\r")
        .replace("\t", "\\t")
    )
    return f'"{escaped}"'


def _strip_top_level_zones(text):
    """Remove top-level (zone ...) lists from a .kicad_pcb before S-expression parsing.

    Large boards can hold tens of megabytes of filled zone polygons; removing them with a
    C-backed regex token scan keeps parsing exact and fast regardless of formatting.
    """
    out = []
    pos = 0
    depth = 0
    skip_depth = None
    for m in _TOKEN_ZONE_SCAN.finditer(text):
        tok = m.group(0)
        if tok == "(":
            if skip_depth is None and depth == 1:
                after = m.end()
                if text.startswith("zone", after) and (
                    after + 4 >= len(text) or text[after + 4] in " \t\r\n()"
                ):
                    out.append(text[pos:m.start()])
                    skip_depth = depth
            depth += 1
        elif tok == ")":
            depth -= 1
            if skip_depth is not None and depth == skip_depth:
                pos = m.end()
                skip_depth = None
    if skip_depth is None:
        out.append(text[pos:])
    return "".join(out)


def _resolve_net_name(node, id_to_net):
    """Resolve a KiCad 6-9 (net ID "NAME") / (net ID) or KiCad 10 (net "NAME") node."""
    if node is None or len(node.items) < 2:
        return ""
    if len(node.items) >= 3:
        return node.atom(2)
    item = node.items[1]
    if item.is_list:
        return ""
    if item.quoted:
        return item.value
    val = item.value
    if val.isdigit() and int(val) in id_to_net:
        return id_to_net[int(val)]
    return val


def _rotate_nm(x_nm, y_nm, deg):
    """Rotate (x_nm, y_nm) in KiCad's Y-down frame (+deg CCW) to integer nanometres."""
    rem = float(deg) % 360.0
    if rem < 0.0:
        rem += 360.0
    if abs(rem) < 1e-9 or abs(rem - 360.0) < 1e-9:
        return int(x_nm), int(y_nm)
    if abs(rem - 90.0) < 1e-9:
        return int(y_nm), int(-x_nm)
    if abs(rem - 180.0) < 1e-9:
        return int(-x_nm), int(-y_nm)
    if abs(rem - 270.0) < 1e-9:
        return int(-y_nm), int(x_nm)
    rad = math.radians(rem)
    c, s = math.cos(rad), math.sin(rad)
    return int(round(x_nm * c + y_nm * s)), int(round(-x_nm * s + y_nm * c))


def _canonical_atom(node):
    if node.quoted:
        return quote_str(node.value)
    val = node.value
    if val == "" or any(ch in val for ch in ' \t\r\n()"'):
        return quote_str(val)
    return val


def _format_sexpr(node):
    """Render an SExpr node canonically onto one line with deterministic quoting."""
    if not node.is_list:
        return _canonical_atom(node)
    return "(" + " ".join(_format_sexpr(child) for child in node.items) + ")"


def _norm_num_token(text):
    try:
        return nm_to_mm(mm_to_nm(text))
    except Exception:
        return text


def _normalize_pad_subnode(node):
    """Normalize a pad child S-expression for cross-platform byte determinism."""
    head = node.head
    if head in ("at", "size", "rect_delta", "offset"):
        parts = [head]
        for child in node.items[1:]:
            if child.is_list:
                parts.append(_normalize_pad_subnode(child))
            else:
                parts.append(_norm_num_token(child.value))
        return "(" + " ".join(parts) + ")"
    if head == "drill":
        parts = [head]
        for child in node.items[1:]:
            if child.is_list:
                parts.append(_normalize_pad_subnode(child))
            elif child.value == "oval":
                parts.append("oval")
            else:
                parts.append(_norm_num_token(child.value))
        return "(" + " ".join(parts) + ")"
    if head in ("solder_mask_margin", "solder_paste_margin", "clearance", "die_length"):
        if len(node.items) >= 2 and not node.items[1].is_list:
            return f"({head} {_norm_num_token(node.items[1].value)})"
    if head == "layers":
        parts = [head] + [quote_str(child.value) for child in node.items[1:] if not child.is_list]
        return "(" + " ".join(parts) + ")"
    return _format_sexpr(node)


def _clip_segment_box(x0, y0, x1, y1, box_nm):
    """Clip a segment to an axis-aligned box in integer nm (Liang-Barsky).

    Returns ((ax, ay, bx, by), [(side, coord_nm), ...]) or (None, []) when outside.
    Sides: 0=top (y=by0), 1=right (x=bx1), 2=bottom (y=by1), 3=left (x=bx0).
    """
    bx0, by0, bx1, by1 = box_nm
    dx = x1 - x0
    dy = y1 - y0
    t0, t1 = 0.0, 1.0
    enter_side = None
    exit_side = None
    checks = (
        (-dx, x0 - bx0, 3),  # left
        (dx, bx1 - x0, 1),   # right
        (-dy, y0 - by0, 0),  # top
        (dy, by1 - y0, 2),   # bottom
    )
    for p, q, side in checks:
        if p == 0:
            if q < 0:
                return None, []
        else:
            r = q / p
            if p < 0:
                if r > t1:
                    return None, []
                if r > t0:
                    t0 = r
                    enter_side = side
            else:
                if r < t0:
                    return None, []
                if r < t1:
                    t1 = r
                    exit_side = side
    if t0 > t1:
        return None, []
    ax = int(round(x0 + t0 * dx))
    ay = int(round(y0 + t0 * dy))
    bx = int(round(x0 + t1 * dx))
    by = int(round(y0 + t1 * dy))
    hits = []
    if enter_side is not None and t0 > 0.0:
        hits.append((enter_side, ax if enter_side in (0, 2) else ay))
    if exit_side is not None and t1 < 1.0:
        hits.append((exit_side, bx if exit_side in (0, 2) else by))
    if ax == bx and ay == by:
        return None, hits
    return (ax, ay, bx, by), hits


def _ray_box_intersection(ix, iy, ox, oy, box_nm):
    """Intersect ray from interior point (ix, iy) toward exterior point (ox, oy) with box_nm."""
    bx0, by0, bx1, by1 = box_nm
    dx = ox - ix
    dy = oy - iy
    best = None
    if dx < 0:
        t = (bx0 - ix) / dx
        if t >= 0:
            y = max(by0, min(by1, int(round(iy + t * dy))))
            best = (t, 3, y)
    elif dx > 0:
        t = (bx1 - ix) / dx
        if t >= 0:
            y = max(by0, min(by1, int(round(iy + t * dy))))
            if best is None or t < best[0]:
                best = (t, 1, y)
    if dy < 0:
        t = (by0 - iy) / dy
        if t >= 0:
            x = max(bx0, min(bx1, int(round(ix + t * dx))))
            if best is None or t < best[0]:
                best = (t, 0, x)
    elif dy > 0:
        t = (by1 - iy) / dy
        if t >= 0:
            x = max(bx0, min(bx1, int(round(ix + t * dx))))
            if best is None or t < best[0]:
                best = (t, 2, x)
    if best is None:
        return 1, (by0 + by1) // 2
    return best[1], best[2]


def _extract_rule_dims_nm(project_data):
    """Derive safe DRC-compliant anchor pad dimensions from an optional .kicad_pro dict."""
    min_clearance = 200_000
    min_hole_clearance = 250_000
    min_edge_clearance = 300_000
    min_drill = 300_000
    min_ring = 150_000
    default_via_dia = 600_000
    default_via_drill = 300_000
    if isinstance(project_data, dict):
        rules = ((project_data.get("board") or {}).get("design_settings") or {}).get("rules") or {}
        if isinstance(rules.get("min_clearance"), (int, float)):
            min_clearance = max(min_clearance, mm_to_nm(rules["min_clearance"]))
        if isinstance(rules.get("min_hole_clearance"), (int, float)):
            min_hole_clearance = max(min_hole_clearance, mm_to_nm(rules["min_hole_clearance"]))
        if isinstance(rules.get("min_copper_edge_clearance"), (int, float)):
            min_edge_clearance = max(min_edge_clearance, mm_to_nm(rules["min_copper_edge_clearance"]))
        if isinstance(rules.get("min_through_hole_diameter"), (int, float)):
            min_drill = max(min_drill, mm_to_nm(rules["min_through_hole_diameter"]))
        if isinstance(rules.get("min_via_annular_width"), (int, float)):
            min_ring = max(min_ring, mm_to_nm(rules["min_via_annular_width"]))
        if isinstance(rules.get("min_via_diameter"), (int, float)):
            default_via_dia = max(default_via_dia, mm_to_nm(rules["min_via_diameter"]))
        for cls in (project_data.get("net_settings") or {}).get("classes") or []:
            if cls.get("name") == "Default":
                if isinstance(cls.get("clearance"), (int, float)):
                    min_clearance = max(min_clearance, mm_to_nm(cls["clearance"]))
                if isinstance(cls.get("via_diameter"), (int, float)):
                    default_via_dia = max(default_via_dia, mm_to_nm(cls["via_diameter"]))
                if isinstance(cls.get("via_drill"), (int, float)):
                    default_via_drill = max(default_via_drill, mm_to_nm(cls["via_drill"]))
    drill = max(min_drill, default_via_drill)
    size = max(600_000, default_via_dia, drill + 2 * min_ring)
    pitch = max(1_270_000, size + max(min_clearance, min_hole_clearance) + 350_000)
    return {
        "anchor_drill_nm": drill,
        "anchor_size_nm": size,
        "anchor_pitch_nm": pitch,
        "min_edge_clearance_nm": min_edge_clearance,
    }


def _place_side_anchors(side, items, envelope_nm, offset_nm, pitch_nm):
    """Place anchors for one side (0=top, 1=right, 2=bottom, 3=left) without overlap.

    `items` is a list of `(target_coord_nm, net_name)` sorted canonically.
    Returns a list of `(net_name, x_nm, y_nm, side, row, slot)` tuples.
    """
    if not items:
        return []
    px0, py0, px1, py1 = envelope_nm
    if side in (0, 2):
        span_lo, span_hi = px0, px1
    else:
        span_lo, span_hi = py0, py1
    span = max(0, span_hi - span_lo)
    cap = max(1, span // pitch_nm + 1)
    num_rows = (len(items) + cap - 1) // cap
    per_row = (len(items) + num_rows - 1) // num_rows
    placed = []
    center = (span_lo + span_hi) // 2
    for row in range(num_rows):
        chunk = items[row * per_row : (row + 1) * per_row]
        if not chunk:
            continue
        k = len(chunk)
        total_len = (k - 1) * pitch_nm
        if total_len <= span and k > 1:
            # Spread across the span while keeping pitch >= pitch_nm and preserving order.
            step = max(pitch_nm, span // (k - 1)) if (k - 1) * pitch_nm <= span else pitch_nm
            start = center - ((k - 1) * step) // 2
        else:
            step = pitch_nm
            start = center - total_len // 2
        perp_off = offset_nm + row * pitch_nm
        for slot, (_, net_name) in enumerate(chunk):
            along = start + slot * step
            if side == 0:
                ax, ay = along, py0 - perp_off
            elif side == 1:
                ax, ay = px1 + perp_off, along
            elif side == 2:
                ax, ay = along, py1 + perp_off
            else:
                ax, ay = px0 - perp_off, along
            placed.append((net_name, ax, ay, side, row, slot))
    return placed


def _filter_project(project_data, kept_nets, region_id):
    """Filter a source .kicad_pro dict canonically for the cut region's kept nets."""
    if not isinstance(project_data, dict):
        return None
    kept_set = set(kept_nets)
    board_src = project_data.get("board") or {}
    ds_src = board_src.get("design_settings") or {}
    rules = dict(ds_src.get("rules") or {})
    ds_out = {}
    if rules:
        ds_out["rules"] = rules
    if "rule_severities" in ds_src:
        ds_out["rule_severities"] = ds_src["rule_severities"]
    ns_src = project_data.get("net_settings") or {}
    patterns = [
        dict(p)
        for p in (ns_src.get("netclass_patterns") or [])
        if isinstance(p, dict)
        and isinstance(p.get("pattern"), str)
        and any(fnmatch.fnmatchcase(net, p["pattern"]) for net in kept_set)
    ]
    patterns.sort(key=lambda p: (str(p.get("pattern", "")), str(p.get("netclass", ""))))
    assigned_raw = ns_src.get("netclass_assignments") or {}
    assigned = {net: assigned_raw[net] for net in sorted(assigned_raw) if net in kept_set}
    used_classes = {"Default"} | {p["netclass"] for p in patterns if "netclass" in p}
    for value in assigned.values():
        if isinstance(value, list):
            used_classes.update(value)
        elif isinstance(value, str):
            used_classes.add(value)
    min_th = rules.get("min_through_hole_diameter")
    classes = []
    for cls in ns_src.get("classes") or []:
        if not isinstance(cls, dict) or cls.get("name") not in used_classes:
            continue
        copy = dict(cls)
        if isinstance(min_th, (int, float)) and isinstance(copy.get("via_drill"), (int, float)):
            if copy["via_drill"] < min_th:
                copy["via_drill"] = min_th
        classes.append(copy)
    classes.sort(key=lambda c: (0 if c.get("name") == "Default" else 1, str(c.get("name", ""))))
    meta_src = project_data.get("meta") or {"version": 1}
    meta_out = dict(meta_src)
    meta_out["filename"] = f"{region_id}.kicad_pro"
    ns_out = {
        "classes": classes,
        "meta": dict(ns_src.get("meta") or {"version": 3}),
        "netclass_assignments": assigned or None,
        "netclass_patterns": patterns,
    }
    return {
        "board": {"design_settings": ds_out},
        "meta": meta_out,
        "net_settings": ns_out,
    }


def _arc_length_mm(sx, sy, mx, my, ex, ey):
    """Exact arc length in mm from 3 points in nm (falls back to chord when collinear)."""
    x1, y1 = float(sx), float(sy)
    x2, y2 = float(mx), float(my)
    x3, y3 = float(ex), float(ey)
    d = 2.0 * (x1 * (y2 - y3) + x2 * (y3 - y1) + x3 * (y1 - y2))
    if abs(d) < 1e-3:
        return math.hypot(x3 - x1, y3 - y1) / 1_000_000.0
    ux = ((x1 * x1 + y1 * y1) * (y2 - y3) + (x2 * x2 + y2 * y2) * (y3 - y1) + (x3 * x3 + y3 * y3) * (y1 - y2)) / d
    uy = ((x1 * x1 + y1 * y1) * (x3 - x2) + (x2 * x2 + y2 * y2) * (x1 - x3) + (x3 * x3 + y3 * y3) * (x2 - x1)) / d
    r = math.hypot(x1 - ux, y1 - uy)
    if r <= 0.0:
        return math.hypot(x3 - x1, y3 - y1) / 1_000_000.0
    a1 = math.atan2(y1 - uy, x1 - ux)
    a2 = math.atan2(y2 - uy, x2 - ux)
    a3 = math.atan2(y3 - uy, x3 - ux)
    ccw2 = (a2 - a1) % (2.0 * math.pi)
    ccw3 = (a3 - a1) % (2.0 * math.pi)
    sweep = ccw3 if ccw2 < ccw3 else (2.0 * math.pi - ccw3)
    return (r * sweep) / 1_000_000.0


def cut_region_text(
    source_text,
    box_mm,
    region_id,
    *,
    project_data=None,
    anchor_offset_mm=DEFAULT_ANCHOR_OFFSET_MM,
    border_margin_mm=DEFAULT_BORDER_MARGIN_MM,
):
    """Cut a deterministic region from a KiCad board text.

    Returns a dict with:
      - `pcb_text`: canonical LF-terminated .kicad_pcb text (UTF-8)
      - `project_text`: canonical LF-terminated .kicad_pro text or None
      - `metadata`: region geometry, net counts, anchor count, and reference copper summary
    """
    if len(box_mm) != 4:
        raise ValueError("box_mm must have four coordinates: x0, y0, x1, y1")
    box_nm = tuple(mm_to_nm(v) for v in box_mm)
    bx0, by0, bx1, by1 = box_nm
    if bx0 >= bx1 or by0 >= by1:
        raise ValueError(f"invalid cut box {box_mm}: require x0 < x1 and y0 < y1")

    stripped_text = _strip_top_level_zones(source_text)
    roots = ns.parse_sexpr(stripped_text)
    if not roots or roots[0].head != "kicad_pcb":
        raise ValueError("source is not a KiCad .kicad_pcb file")
    root = roots[0]

    # 1. Layers (canonical KiCad 9/10 version 20241229 copper stack: F.Cu, In1..InN, B.Cu).
    layers_node = root.find("layers")
    if layers_node is None:
        raise ValueError("source board has no (layers ...) block")
    cu_layers = []
    for item in layers_node.items[1:]:
        if item.is_list and len(item.items) >= 3 and item.atom(1).endswith(".Cu"):
            lname = item.atom(1)
            lid, sort_ord = _canonical_cu_layer_id(lname)
            cu_layers.append((sort_ord, lid, lname, item.atom(2)))
    cu_layers.sort(key=lambda row: row[0])
    cu_layers = [(lid, lname, lkind) for _, lid, lname, lkind in cu_layers]
    if not cu_layers:
        raise ValueError("source board has no copper layers")
    cu_layer_names = {name for _, name, _ in cu_layers}

    # 2. General thickness and setup mask parameters.
    thickness_str = "1.6"
    general_node = root.find("general")
    if general_node is not None and general_node.find("thickness") is not None:
        thickness_str = _norm_num_token(general_node.find("thickness").atom(1, "1.6"))
    setup_items = []
    setup_node = root.find("setup")
    if setup_node is not None:
        for key in ("pad_to_mask_clearance", "solder_mask_min_width", "allow_soldermask_bridges_in_footprints"):
            child = setup_node.find(key)
            if child is not None:
                if key == "allow_soldermask_bridges_in_footprints":
                    setup_items.append(f"({key} {child.atom(1, 'no')})")
                else:
                    setup_items.append(f"({key} {_norm_num_token(child.atom(1, '0'))})")
    if not setup_items:
        setup_items.append("(pad_to_mask_clearance 0)")

    # 3. Top-level nets map (KiCad 6-9).
    id_to_net = {}
    for net_node in root.find_all("net"):
        if len(net_node.items) >= 3 and net_node.atom(1).isdigit():
            id_to_net[int(net_node.atom(1))] = net_node.atom(2)

    # 4. Inspect all footprints and partition pads into inside vs outside box_nm.
    fps = root.find_all("footprint") or root.find_all("module")
    inside_pads_by_net = {}
    outside_pads_by_net = {}
    kept_footprints = []
    pad_env_x0, pad_env_y0, pad_env_x1, pad_env_y1 = bx0, by0, bx1, by1

    for fp_idx, fp in enumerate(fps):
        fp_name = fp.atom(1, "footprint")
        fp_layer = fp.find("layer").atom(1, "F.Cu") if fp.find("layer") is not None else "F.Cu"
        at_node = fp.find("at")
        fx_nm = mm_to_nm(at_node.atom(1, "0")) if at_node is not None else 0
        fy_nm = mm_to_nm(at_node.atom(2, "0")) if at_node is not None else 0
        fa_str = _norm_num_token(at_node.atom(3, "0")) if (at_node is not None and len(at_node.items) >= 4) else "0"
        fa_deg = float(fa_str)
        ref = ""
        for prop in fp.find_all("property"):
            if prop.atom(1) == "Reference":
                ref = prop.atom(2)
                break
        if not ref:
            for ft in fp.find_all("fp_text"):
                if ft.atom(1) == "reference":
                    ref = ft.atom(2)
                    break
        if not ref:
            ref = f"FP_{fp_idx + 1}"

        fp_extra = []
        for child in fp.items[1:]:
            if child.is_list and child.head in _KEEP_FP_KEYS:
                if child.head in ("solder_mask_margin", "solder_paste_margin", "clearance"):
                    fp_extra.append(f"({child.head} {_norm_num_token(child.atom(1, '0'))})")
                else:
                    fp_extra.append(_format_sexpr(child))
        fp_extra.sort()

        kept_fp_pads = []
        for pad in fp.find_all("pad"):
            pad_num = pad.atom(1, "")
            pad_type = pad.atom(2, "smd")
            pad_shape = pad.atom(3, "rect")
            pat = pad.find("at")
            lx_nm = mm_to_nm(pat.atom(1, "0")) if pat is not None else 0
            ly_nm = mm_to_nm(pat.atom(2, "0")) if pat is not None else 0
            rx_nm, ry_nm = _rotate_nm(lx_nm, ly_nm, fa_deg)
            px_nm, py_nm = fx_nm + rx_nm, fy_nm + ry_nm
            psize = pad.find("size")
            sx_nm = mm_to_nm(psize.atom(1, "0.5")) if psize is not None else 500_000
            sy_nm = mm_to_nm(psize.atom(2, "0.5")) if psize is not None else 500_000
            half_ext = max(sx_nm, sy_nm) // 2
            net_name = _resolve_net_name(pad.find("net"), id_to_net)
            inside = bx0 <= px_nm <= bx1 and by0 <= py_nm <= by1
            if inside:
                if net_name:
                    inside_pads_by_net.setdefault(net_name, []).append((px_nm, py_nm))
                pad_env_x0 = min(pad_env_x0, px_nm - half_ext)
                pad_env_y0 = min(pad_env_y0, py_nm - half_ext)
                pad_env_x1 = max(pad_env_x1, px_nm + half_ext)
                pad_env_y1 = max(pad_env_y1, py_nm + half_ext)
                subnodes = sorted(
                    _normalize_pad_subnode(ch)
                    for ch in pad.items[4:]
                    if ch.is_list and ch.head not in _DROP_PAD_KEYS
                )
                kept_fp_pads.append({
                    "num": pad_num,
                    "type": pad_type,
                    "shape": pad_shape,
                    "px_nm": px_nm,
                    "py_nm": py_nm,
                    "lx_nm": lx_nm,
                    "ly_nm": ly_nm,
                    "net": net_name,
                    "subnodes": subnodes,
                })
            else:
                if net_name:
                    outside_pads_by_net.setdefault(net_name, []).append((px_nm, py_nm))

        if kept_fp_pads:
            kept_fp_pads.sort(
                key=lambda p: (p["num"], p["lx_nm"], p["ly_nm"], p["type"], p["shape"], p["net"], tuple(p["subnodes"]))
            )
            kept_footprints.append({
                "name": fp_name,
                "ref": ref,
                "layer": fp_layer,
                "fx_nm": fx_nm,
                "fy_nm": fy_nm,
                "fa_str": fa_str,
                "extra": fp_extra,
                "pads": kept_fp_pads,
            })

    if not kept_footprints:
        raise ValueError(f"no pads lie inside cut box {box_mm}")

    kept_footprints.sort(key=lambda f: (f["ref"], f["layer"], f["fx_nm"], f["fy_nm"], f["name"]))
    kept_nets = sorted(inside_pads_by_net.keys(), key=lambda s: s.encode("utf-8"))
    kept_net_set = set(kept_nets)
    net_to_id = {name: idx for idx, name in enumerate(kept_nets, start=1)}
    crossing_nets = sorted(
        (n for n in kept_nets if n in outside_pads_by_net),
        key=lambda s: s.encode("utf-8"),
    )

    # 5. Extract designer reference copper inside box_nm and crossing hits on box_nm edges.
    ref_segments = []
    ref_arcs = []
    ref_vias = []
    crossing_hits = {}
    ref_layers = set()
    ref_nets = set()
    ref_track_mm = 0.0

    for seg in root.find_all("segment"):
        net_name = _resolve_net_name(seg.find("net"), id_to_net)
        if net_name not in kept_net_set:
            continue
        st = seg.find("start")
        en = seg.find("end")
        wd = seg.find("width")
        ly = seg.find("layer")
        if st is None or en is None or wd is None or ly is None:
            continue
        layer_name = ly.atom(1)
        if layer_name not in cu_layer_names:
            continue
        x0, y0 = mm_to_nm(st.atom(1, "0")), mm_to_nm(st.atom(2, "0"))
        x1, y1 = mm_to_nm(en.atom(1, "0")), mm_to_nm(en.atom(2, "0"))
        w_nm = mm_to_nm(wd.atom(1, "0.2"))
        clipped, hits = _clip_segment_box(x0, y0, x1, y1, box_nm)
        if hits:
            crossing_hits.setdefault(net_name, []).extend(hits)
        if clipped is not None:
            ax, ay, bx, by = clipped
            if (ax, ay) > (bx, by):
                ax, ay, bx, by = bx, by, ax, ay
            ref_segments.append((layer_name, net_to_id[net_name], ax, ay, bx, by, w_nm))
            ref_layers.add(layer_name)
            ref_nets.add(net_name)
            ref_track_mm += math.hypot(bx - ax, by - ay) / 1_000_000.0

    for arc in root.find_all("arc"):
        net_name = _resolve_net_name(arc.find("net"), id_to_net)
        if net_name not in kept_net_set:
            continue
        st, md, en = arc.find("start"), arc.find("mid"), arc.find("end")
        wd, ly = arc.find("width"), arc.find("layer")
        if None in (st, md, en, wd, ly):
            continue
        layer_name = ly.atom(1)
        if layer_name not in cu_layer_names:
            continue
        sx, sy = mm_to_nm(st.atom(1, "0")), mm_to_nm(st.atom(2, "0"))
        mx, my = mm_to_nm(md.atom(1, "0")), mm_to_nm(md.atom(2, "0"))
        ex, ey = mm_to_nm(en.atom(1, "0")), mm_to_nm(en.atom(2, "0"))
        if all(bx0 <= px <= bx1 and by0 <= py <= by1 for px, py in ((sx, sy), (mx, my), (ex, ey))):
            w_nm = mm_to_nm(wd.atom(1, "0.2"))
            ref_arcs.append((layer_name, net_to_id[net_name], sx, sy, mx, my, ex, ey, w_nm))
            ref_layers.add(layer_name)
            ref_nets.add(net_name)
            ref_track_mm += _arc_length_mm(sx, sy, mx, my, ex, ey)

    for via in root.find_all("via"):
        net_name = _resolve_net_name(via.find("net"), id_to_net)
        if net_name not in kept_net_set:
            continue
        at = via.find("at")
        sz = via.find("size")
        dr = via.find("drill")
        ly = via.find("layers")
        if None in (at, sz, dr, ly):
            continue
        vx, vy = mm_to_nm(at.atom(1, "0")), mm_to_nm(at.atom(2, "0"))
        if not (bx0 <= vx <= bx1 and by0 <= vy <= by1):
            continue
        l0, l1 = ly.atom(1, "F.Cu"), ly.atom(2, "B.Cu")
        if l0 not in cu_layer_names or l1 not in cu_layer_names:
            continue
        ref_vias.append((net_to_id[net_name], vx, vy, mm_to_nm(sz.atom(1, "0.6")), mm_to_nm(dr.atom(1, "0.3")), l0, l1))
        ref_nets.add(net_name)

    ref_segments = sorted(set(ref_segments))
    ref_arcs = sorted(set(ref_arcs))
    ref_vias = sorted(set(ref_vias))

    # 6. Place deterministic edge-boundary anchor pads for crossing nets.
    dims = _extract_rule_dims_nm(project_data)
    anchor_offset_nm = max(mm_to_nm(anchor_offset_mm), dims["anchor_pitch_nm"])
    envelope_nm = (pad_env_x0, pad_env_y0, pad_env_x1, pad_env_y1)
    by_side = {0: [], 1: [], 2: [], 3: []}
    for net_name in crossing_nets:
        in_pts = sorted(inside_pads_by_net[net_name])
        ix = sum(p[0] for p in in_pts) // len(in_pts)
        iy = sum(p[1] for p in in_pts) // len(in_pts)
        hits = crossing_hits.get(net_name)
        if hits:
            def _hit_key(item):
                s, c = item
                hx = c if s in (0, 2) else (bx0 if s == 3 else bx1)
                hy = c if s in (1, 3) else (by0 if s == 0 else by1)
                return ((hx - ix) ** 2 + (hy - iy) ** 2, s, c)
            side, coord = min(hits, key=_hit_key)
        else:
            out_pts = sorted(outside_pads_by_net[net_name])
            ox, oy = min(out_pts, key=lambda p: ((p[0] - ix) ** 2 + (p[1] - iy) ** 2, p[0], p[1]))
            side, coord = _ray_box_intersection(ix, iy, ox, oy, box_nm)
        by_side[side].append((coord, net_name))

    anchors = []
    for side in (0, 1, 2, 3):
        by_side[side].sort(key=lambda item: (item[0], item[1].encode("utf-8")))
        anchors.extend(_place_side_anchors(side, by_side[side], envelope_nm, anchor_offset_nm, dims["anchor_pitch_nm"]))
    anchors.sort(key=lambda a: (a[3], a[4], a[5], a[0].encode("utf-8")))

    # 7. Compute outer Edge.Cuts bounding rectangle enclosing all kept pads and anchors.
    all_x0, all_y0, all_x1, all_y1 = pad_env_x0, pad_env_y0, pad_env_x1, pad_env_y1
    anchor_half = dims["anchor_size_nm"] // 2
    for _, ax, ay, _, _, _ in anchors:
        all_x0 = min(all_x0, ax - anchor_half)
        all_y0 = min(all_y0, ay - anchor_half)
        all_x1 = max(all_x1, ax + anchor_half)
        all_y1 = max(all_y1, ay + anchor_half)
    edge_margin_nm = max(mm_to_nm(border_margin_mm), dims["min_edge_clearance_nm"] + 500_000)
    outline_nm = (
        all_x0 - edge_margin_nm,
        all_y0 - edge_margin_nm,
        all_x1 + edge_margin_nm,
        all_y1 + edge_margin_nm,
    )

    # 8. Emit canonical KiCad .kicad_pcb text (LF line endings, deterministic UUIDs).
    lines = [
        "(kicad_pcb",
        f"\t(version {KICAD_PCB_VERSION})",
        '\t(generator "hyperroute-hard-regions")',
        '\t(generator_version "1.0")',
        "\t(general",
        f"\t\t(thickness {thickness_str})",
        "\t)",
        '\t(paper "A4")',
        "\t(layers",
    ]
    used_ids = set()
    for lid, lname, lkind in cu_layers:
        lines.append(f"\t\t({lid} {quote_str(lname)} {lkind})")
        used_ids.add(lid)
    for lid, lname, lkind in _STANDARD_NON_CU_LAYERS:
        if lid not in used_ids:
            lines.append(f"\t\t({lid} {quote_str(lname)} {lkind})")
    lines.append("\t)")
    lines.append("\t(setup")
    for item in setup_items:
        lines.append(f"\t\t{item}")
    lines.append("\t)")
    lines.append('\t(net 0 "")')
    for net_name in kept_nets:
        lines.append(f"\t(net {net_to_id[net_name]} {quote_str(net_name)})")

    # Board outline as four closed Edge.Cuts segments.
    ox0, oy0, ox1, oy1 = outline_nm
    outline_edges = (
        ("top", ox0, oy0, ox1, oy0),
        ("right", ox1, oy0, ox1, oy1),
        ("bottom", ox1, oy1, ox0, oy1),
        ("left", ox0, oy1, ox0, oy0),
    )
    for ename, x0, y0, x1, y1 in outline_edges:
        uid = deterministic_uuid(region_id, "edge", ename)
        lines.append(
            f"\t(gr_line (start {nm_to_mm(x0)} {nm_to_mm(y0)}) (end {nm_to_mm(x1)} {nm_to_mm(y1)}) "
            f'(stroke (width 0.1) (type solid)) (layer "Edge.Cuts") (uuid "{uid}"))'
        )

    # Kept footprints.
    for fp_i, fp in enumerate(kept_footprints):
        fp_key = f"{fp['ref']}:{fp['fx_nm']}:{fp['fy_nm']}:{fp_i}"
        fp_uid = deterministic_uuid(region_id, "fp", fp_key)
        at_str = (
            f"(at {nm_to_mm(fp['fx_nm'])} {nm_to_mm(fp['fy_nm'])})"
            if fp["fa_str"] == "0"
            else f"(at {nm_to_mm(fp['fx_nm'])} {nm_to_mm(fp['fy_nm'])} {fp['fa_str']})"
        )
        lines.append(f"\t(footprint {quote_str(fp['name'])}")
        lines.append(f"\t\t(layer {quote_str(fp['layer'])})")
        lines.append(f'\t\t(uuid "{fp_uid}")')
        lines.append(f"\t\t{at_str}")
        ref_uid = deterministic_uuid(region_id, "fp-ref", fp_key)
        val_uid = deterministic_uuid(region_id, "fp-val", fp_key)
        lines.append(
            f'\t\t(property "Reference" {quote_str(fp["ref"])} (at 0 0 0) (layer "F.Fab") '
            f'(hide yes) (uuid "{ref_uid}") (effects (font (size 0.5 0.5) (thickness 0.1))))'
        )
        lines.append(
            f'\t\t(property "Value" {quote_str(fp["name"])} (at 0 0 0) (layer "F.Fab") '
            f'(hide yes) (uuid "{val_uid}") (effects (font (size 0.5 0.5) (thickness 0.1))))'
        )
        for extra in fp["extra"]:
            lines.append(f"\t\t{extra}")
        for pad_i, pad in enumerate(fp["pads"]):
            pad_key = f"{fp_key}:{pad['num']}:{pad['lx_nm']}:{pad['ly_nm']}:{pad_i}"
            pad_uid = deterministic_uuid(region_id, "pad", pad_key)
            parts = [f"pad {quote_str(pad['num'])} {pad['type']} {pad['shape']}"]
            parts.extend(pad["subnodes"])
            if pad["net"]:
                parts.append(f"(net {net_to_id[pad['net']]} {quote_str(pad['net'])})")
            parts.append(f'(uuid "{pad_uid}")')
            lines.append("\t\t(" + " ".join(parts) + ")")
        lines.append("\t)")

    # Edge-boundary anchor footprints.
    anchor_size_s = nm_to_mm(dims["anchor_size_nm"])
    anchor_drill_s = nm_to_mm(dims["anchor_drill_nm"])
    for idx, (net_name, ax, ay, side, row, slot) in enumerate(anchors, start=1):
        ref = f"HR_EDGE_{idx:03d}"
        akey = f"{ref}:{side}:{row}:{slot}:{ax}:{ay}:{net_name}"
        fp_uid = deterministic_uuid(region_id, "anchor-fp", akey)
        ref_uid = deterministic_uuid(region_id, "anchor-ref", akey)
        val_uid = deterministic_uuid(region_id, "anchor-val", akey)
        pad_uid = deterministic_uuid(region_id, "anchor-pad", akey)
        lines.append('\t(footprint "HyperRoute:EdgeAnchor"')
        lines.append('\t\t(layer "F.Cu")')
        lines.append(f'\t\t(uuid "{fp_uid}")')
        lines.append(f"\t\t(at {nm_to_mm(ax)} {nm_to_mm(ay)})")
        lines.append(
            f'\t\t(property "Reference" "{ref}" (at 0 0 0) (layer "F.Fab") '
            f'(hide yes) (uuid "{ref_uid}") (effects (font (size 0.5 0.5) (thickness 0.1))))'
        )
        lines.append(
            f'\t\t(property "Value" "ANCHOR" (at 0 0 0) (layer "F.Fab") '
            f'(hide yes) (uuid "{val_uid}") (effects (font (size 0.5 0.5) (thickness 0.1))))'
        )
        lines.append("\t\t(attr through_hole)")
        lines.append(
            f'\t\t(pad "1" thru_hole circle (at 0 0) (size {anchor_size_s} {anchor_size_s}) '
            f'(drill {anchor_drill_s}) (layers "*.Cu" "*.Mask") '
            f'(net {net_to_id[net_name]} {quote_str(net_name)}) (uuid "{pad_uid}"))'
        )
        lines.append("\t)")

    # Designer reference copper inside the cut box.
    for seg_i, (layer_name, nid, ax, ay, bx, by, w_nm) in enumerate(ref_segments):
        uid = deterministic_uuid(region_id, "seg", f"{layer_name}:{nid}:{ax}:{ay}:{bx}:{by}:{w_nm}:{seg_i}")
        lines.append(
            f"\t(segment (start {nm_to_mm(ax)} {nm_to_mm(ay)}) (end {nm_to_mm(bx)} {nm_to_mm(by)}) "
            f'(width {nm_to_mm(w_nm)}) (layer {quote_str(layer_name)}) (net {nid}) (uuid "{uid}"))'
        )
    for arc_i, (layer_name, nid, sx, sy, mx, my, ex, ey, w_nm) in enumerate(ref_arcs):
        uid = deterministic_uuid(region_id, "arc", f"{layer_name}:{nid}:{sx}:{sy}:{mx}:{my}:{ex}:{ey}:{w_nm}:{arc_i}")
        lines.append(
            f"\t(arc (start {nm_to_mm(sx)} {nm_to_mm(sy)}) (mid {nm_to_mm(mx)} {nm_to_mm(my)}) "
            f"(end {nm_to_mm(ex)} {nm_to_mm(ey)}) (width {nm_to_mm(w_nm)}) "
            f'(layer {quote_str(layer_name)}) (net {nid}) (uuid "{uid}"))'
        )
    for via_i, (nid, vx, vy, sz_nm, dr_nm, l0, l1) in enumerate(ref_vias):
        uid = deterministic_uuid(region_id, "via", f"{nid}:{vx}:{vy}:{sz_nm}:{dr_nm}:{l0}:{l1}:{via_i}")
        lines.append(
            f"\t(via (at {nm_to_mm(vx)} {nm_to_mm(vy)}) (size {nm_to_mm(sz_nm)}) (drill {nm_to_mm(dr_nm)}) "
            f'(layers {quote_str(l0)} {quote_str(l1)}) (net {nid}) (uuid "{uid}"))'
        )

    lines.append(")")
    pcb_text = "\n".join(lines) + "\n"

    filtered_pro = _filter_project(project_data, kept_nets, region_id)
    pro_text = (json.dumps(filtered_pro, indent=2, sort_keys=True) + "\n") if filtered_pro is not None else None

    kept_pad_count = sum(len(fp["pads"]) for fp in kept_footprints)
    # Spanning-tree estimate of pad-to-pad connections (each net with k pads needs k-1 edges).
    crossing_set = set(crossing_nets)
    est_connections = 0
    for net_name in kept_nets:
        k = len(inside_pads_by_net[net_name]) + (1 if net_name in crossing_set else 0)
        if k >= 2:
            est_connections += k - 1

    metadata = {
        "region_id": region_id,
        "cutter_rule": CUTTER_RULE_VERSION,
        "layers": len(cu_layers),
        "box_mm": [float(nm_to_mm(v)) for v in box_nm],
        "box_nm": list(box_nm),
        "outline_mm": [float(nm_to_mm(v)) for v in outline_nm],
        "anchor_offset_mm": float(nm_to_mm(anchor_offset_nm)),
        "border_margin_mm": float(nm_to_mm(edge_margin_nm)),
        "kept_footprints": len(kept_footprints),
        "kept_pads": kept_pad_count,
        "crossing_nets": len(crossing_nets),
        "anchor_pads": len(anchors),
        "internal_only_nets": len(kept_nets) - len(crossing_nets),
        "total_nets": len(kept_nets),
        "estimated_connections": est_connections,
        "reference_copper": {
            "has_designer_copper": bool(ref_segments or ref_arcs or ref_vias),
            "segments": len(ref_segments),
            "arcs": len(ref_arcs),
            "vias": len(ref_vias),
            "track_mm": round(ref_track_mm, 3),
            "layers_used": sorted(ref_layers),
            "nets_with_copper": len(ref_nets),
        },
    }
    return {"pcb_text": pcb_text, "project_text": pro_text, "metadata": metadata}


def cut_region_file(
    source_pcb,
    box_mm,
    out_dir,
    region_id,
    *,
    anchor_offset_mm=DEFAULT_ANCHOR_OFFSET_MM,
    border_margin_mm=DEFAULT_BORDER_MARGIN_MM,
):
    """Cut a region from `source_pcb` on disk into `out_dir/<region_id>/` and return metadata + hashes."""
    src_path = Path(source_pcb)
    source_text = src_path.read_text(encoding="utf-8")
    pro_path = src_path.with_suffix(".kicad_pro")
    project_data = None
    if pro_path.is_file():
        project_data = json.loads(pro_path.read_text(encoding="utf-8"))
    cut = cut_region_text(
        source_text,
        box_mm,
        region_id,
        project_data=project_data,
        anchor_offset_mm=anchor_offset_mm,
        border_margin_mm=border_margin_mm,
    )
    target_dir = Path(out_dir) / region_id
    target_dir.mkdir(parents=True, exist_ok=True)
    pcb_out = target_dir / f"{region_id}.kicad_pcb"
    pcb_bytes = cut["pcb_text"].encode("utf-8")
    pcb_out.write_bytes(pcb_bytes)
    files = {pcb_out.name: sha256_bytes(pcb_bytes)}
    if cut["project_text"] is not None:
        pro_out = target_dir / f"{region_id}.kicad_pro"
        pro_bytes = cut["project_text"].encode("utf-8")
        pro_out.write_bytes(pro_bytes)
        files[pro_out.name] = sha256_bytes(pro_bytes)
    dru_path = src_path.with_suffix(".kicad_dru")
    if dru_path.is_file():
        dru_out = target_dir / f"{region_id}.kicad_dru"
        raw_dru = dru_path.read_text(encoding="utf-8")
        dru_lines = [line.rstrip() for line in raw_dru.splitlines()]
        while dru_lines and dru_lines[-1] == "":
            dru_lines.pop()
        dru_text = "\n".join(dru_lines) + "\n"
        dru_bytes = dru_text.encode("utf-8")
        dru_out.write_bytes(dru_bytes)
        files[dru_out.name] = sha256_bytes(dru_bytes)
    meta = dict(cut["metadata"])
    meta["file"] = f"{region_id}/{region_id}.kicad_pcb"
    meta["sha256"] = files[pcb_out.name]
    meta["files"] = files
    return meta


def classify_region_result(row):
    """Classify one region routing result as 'complete', 'partial', or 'failed'.

    A region with a router error, a missing score, any new KiCad DRC violation, or zero
    routed connections when connections exist is 'failed'. A clean result with all
    connections routed is 'complete'; otherwise it is 'partial'.
    """
    if not isinstance(row, dict) or row.get("error"):
        return "failed"
    new_drc = row.get("new_drc_violations")
    if new_drc is None:
        if any(k in row for k in ("new_violations", "drc_comparison", "drc", "unrouted_baseline")):
            ev = dpc.evaluate_saved_drc(row, allow_legacy=True)
            if ev.unknown:
                return "failed"
            new_drc = ev.count
        elif "new_drc_violations" in row:
            return "failed"
        else:
            new_drc = 0
    if int(new_drc) > 0:
        return "failed"
    routed = row.get("routed")
    connections = row.get("connections")
    if routed is None or connections is None:
        score = row.get("score") or {}
        routed = score.get("routed")
        connections = score.get("connections")
    if routed is None or connections is None:
        return "failed"
    routed = int(routed)
    connections = int(connections)
    if connections <= 0:
        return "complete" if routed == 0 else "failed"
    if routed >= connections:
        return "complete"
    if routed > 0:
        return "partial"
    return "failed"


def summarize_results(catalog, results):
    """Aggregate region counts and connection totals by region type and overall."""
    by_type = {}
    for rtype in REGION_TYPES:
        by_type[rtype] = {
            "regions": 0,
            "complete": 0,
            "partial": 0,
            "failed": 0,
            "routed": 0,
            "connections": 0,
            "new_drc_violations": 0,
            "max_route_seconds": 0.0,
        }
    region_types = {r["region_id"]: r["region_type"] for r in catalog.get("regions", [])}
    for row in results.get("regions", []):
        rtype = row.get("region_type") or region_types.get(row.get("region_id"))
        if rtype not in by_type:
            continue
        bucket = by_type[rtype]
        status = classify_region_result(row)
        bucket["regions"] += 1
        bucket[status] += 1
        bucket["routed"] += int(row.get("routed") or 0)
        bucket["connections"] += int(row.get("connections") or 0)
        bucket["new_drc_violations"] += int(row.get("new_drc_violations") or 0)
        bucket["max_route_seconds"] = max(bucket["max_route_seconds"], float(row.get("route_seconds") or 0.0))
    total = {
        "regions": sum(b["regions"] for b in by_type.values()),
        "complete": sum(b["complete"] for b in by_type.values()),
        "partial": sum(b["partial"] for b in by_type.values()),
        "failed": sum(b["failed"] for b in by_type.values()),
        "routed": sum(b["routed"] for b in by_type.values()),
        "connections": sum(b["connections"] for b in by_type.values()),
        "new_drc_violations": sum(b["new_drc_violations"] for b in by_type.values()),
        "max_route_seconds": max((b["max_route_seconds"] for b in by_type.values()), default=0.0),
    }
    return {"by_type": by_type, "total": total}


def check_corpus(corpus_dir, *, min_regions=30, max_route_seconds=60.0):
    """Validate regions.json, cut file SHA-256 hashes, LF line endings, and optional results.json."""
    root = Path(corpus_dir)
    catalog_path = root / CATALOG_FILE
    if not catalog_path.is_file():
        return [f"missing {CATALOG_FILE} in {corpus_dir}"]
    try:
        catalog = json.loads(catalog_path.read_text(encoding="utf-8"))
    except (OSError, ValueError) as exc:
        return [f"{CATALOG_FILE}: invalid JSON ({exc})"]

    errors = []
    if catalog.get("schema") != SCHEMA:
        errors.append(f"{CATALOG_FILE}: schema {catalog.get('schema')!r} is not {SCHEMA}")
    regions = catalog.get("regions")
    if not isinstance(regions, list):
        return errors + [f"{CATALOG_FILE}: 'regions' must be a list"]
    if len(regions) < min_regions:
        errors.append(f"{CATALOG_FILE}: {len(regions)} regions is below the minimum {min_regions}")

    seen_ids = set()
    seen_types = set()
    expected_pcbs = []
    required_keys = (
        "region_id",
        "region_type",
        "source_board",
        "licence",
        "revision",
        "box_mm",
        "file",
        "sha256",
        "reference_copper",
        "connections",
    )
    for entry in regions:
        if not isinstance(entry, dict):
            errors.append(f"{CATALOG_FILE}: non-object region entry")
            continue
        rid = str(entry.get("region_id", ""))
        if not rid:
            errors.append(f"{CATALOG_FILE}: region entry without region_id")
            continue
        if rid in seen_ids:
            errors.append(f"{rid}: duplicate region_id")
            continue
        seen_ids.add(rid)
        for key in required_keys:
            if key not in entry or entry[key] in (None, ""):
                errors.append(f"{rid}: missing {key}")
        rtype = entry.get("region_type")
        if rtype not in REGION_TYPES:
            errors.append(f"{rid}: invalid region_type {rtype!r}")
        else:
            seen_types.add(rtype)
        box = entry.get("box_mm")
        if not isinstance(box, list) or len(box) != 4 or box[0] >= box[2] or box[1] >= box[3]:
            errors.append(f"{rid}: invalid box_mm {box!r}")
        rel = str(entry.get("file", ""))
        expected_pcbs.append(rel)
        pcb_path = root / rel
        if not pcb_path.is_file():
            errors.append(f"{rid}: missing board file {rel}")
        else:
            raw = pcb_path.read_bytes()
            if b"\r" in raw:
                errors.append(f"{rid}: {rel} contains CR bytes (must use LF endings)")
            if sha256_bytes(raw) != entry.get("sha256"):
                errors.append(f"{rid}: {rel} SHA-256 mismatch")
        files_map = entry.get("files") or {}
        for fname, digest in sorted(files_map.items()):
            fpath = root / rid / fname
            if not fpath.is_file():
                errors.append(f"{rid}: missing file {rid}/{fname}")
            else:
                raw = fpath.read_bytes()
                if b"\r" in raw:
                    errors.append(f"{rid}: {rid}/{fname} contains CR bytes (must use LF endings)")
                if sha256_bytes(raw) != digest:
                    errors.append(f"{rid}: {rid}/{fname} SHA-256 mismatch")

    missing_types = sorted(set(REGION_TYPES) - seen_types)
    if missing_types:
        errors.append(f"{CATALOG_FILE}: missing region types {missing_types}")

    on_disk = sorted(
        p.relative_to(root).as_posix()
        for p in root.rglob("*.kicad_pcb")
        if not p.name.startswith("_autosave-")
    )
    if sorted(expected_pcbs) != on_disk:
        extra = sorted(set(on_disk) - set(expected_pcbs))
        missing = sorted(set(expected_pcbs) - set(on_disk))
        if extra:
            errors.append(f"unlisted .kicad_pcb files on disk: {extra}")
        if missing:
            errors.append(f"listed .kicad_pcb files missing on disk: {missing}")

    results_path = root / RESULTS_FILE
    if results_path.is_file():
        try:
            results = json.loads(results_path.read_text(encoding="utf-8"))
        except (OSError, ValueError) as exc:
            errors.append(f"{RESULTS_FILE}: invalid JSON ({exc})")
            return errors
        rows = results.get("regions") or []
        result_ids = [r.get("region_id") for r in rows]
        if sorted(result_ids) != sorted(seen_ids):
            errors.append(f"{RESULTS_FILE}: region set does not match {CATALOG_FILE}")
        for row in rows:
            rid = row.get("region_id", "?")
            expected_status = classify_region_result(row)
            if row.get("status") != expected_status:
                errors.append(f"{rid}: recorded status {row.get('status')!r} != {expected_status!r}")
            if int(row.get("new_drc_violations") or 0) != 0:
                errors.append(f"{rid}: {row.get('new_drc_violations')} new KiCad DRC violations")
            secs = float(row.get("route_seconds") or 0.0)
            if secs >= max_route_seconds:
                errors.append(f"{rid}: route_seconds {secs:.2f}s >= {max_route_seconds:.1f}s limit")
    return errors


def format_report(catalog, results):
    """Render ASD-STE100 Markdown summary and per-region tables for the hard-region record."""
    summary = summarize_results(catalog, results)
    lines = [
        "| Region type | Regions | Complete | Partial | Failed | Routed (KiCad) | New DRC | Max time (s) |",
        "|---|---:|---:|---:|---:|---:|---:|---:|",
    ]
    for rtype in REGION_TYPES:
        b = summary["by_type"][rtype]
        lines.append(
            f"| `{rtype}` | {b['regions']} | {b['complete']} | {b['partial']} | {b['failed']} | "
            f"{b['routed']}/{b['connections']} | {b['new_drc_violations']} | {b['max_route_seconds']:.2f} |"
        )
    t = summary["total"]
    lines.append(
        f"| **Total** | **{t['regions']}** | **{t['complete']}** | **{t['partial']}** | **{t['failed']}** | "
        f"**{t['routed']}/{t['connections']}** | **{t['new_drc_violations']}** | **{t['max_route_seconds']:.2f}** |"
    )
    lines.extend([
        "",
        "| Region | Type | Source board | Status | Routed | Expansions | Vias | Track (mm) | Ref track (mm) | New DRC | Time (s) |",
        "|---|---|---|---|---:|---:|---:|---:|---:|---:|---:|",
    ])
    cat_map = {r["region_id"]: r for r in catalog.get("regions", [])}
    for row in results.get("regions", []):
        rid = row["region_id"]
        meta = cat_map.get(rid, {})
        ref = meta.get("reference_copper") or {}
        ref_mm = f"{ref.get('track_mm', 0.0):.1f}" if ref.get("has_designer_copper") else "none"
        lines.append(
            f"| `{rid}` | `{row['region_type']}` | `{meta.get('source_board', '')}` | "
            f"`{row['status']}` | {row['routed']}/{row['connections']} | {int(row.get('expansions') or 0):,} | "
            f"{row.get('vias', 0)} | {float(row.get('track_mm') or 0.0):.1f} | {ref_mm} | "
            f"{int(row.get('new_drc_violations') or 0)} | {float(row.get('route_seconds') or 0.0):.2f} |"
        )
    return "\n".join(lines)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)

    p_cut = sub.add_parser("cut", help="Cut one deterministic region from a KiCad board")
    p_cut.add_argument("board", help="Source .kicad_pcb file")
    p_cut.add_argument("--box", nargs=4, type=float, required=True, metavar=("X0", "Y0", "X1", "Y1"))
    p_cut.add_argument("--out", required=True, help="Output corpus root folder")
    p_cut.add_argument("--id", required=True, dest="region_id", help="Region identifier")
    p_cut.add_argument("--anchor-offset-mm", type=float, default=DEFAULT_ANCHOR_OFFSET_MM)
    p_cut.add_argument("--border-margin-mm", type=float, default=DEFAULT_BORDER_MARGIN_MM)

    p_check = sub.add_parser("check", help="Check hard-region manifest, SHA-256 hashes, and record")
    p_check.add_argument("dir", help="Hard-region corpus folder")
    p_check.add_argument("--min-regions", type=int, default=30)
    p_check.add_argument("--max-seconds", type=float, default=60.0)

    p_rep = sub.add_parser("report", help="Print Markdown summary tables for a hard-region record")
    p_rep.add_argument("dir", help="Hard-region corpus folder")
    p_rep.add_argument("--results", help="Path to results JSON (default: DIR/results.json)")

    args = ap.parse_args(argv)
    try:
        if args.cmd == "cut":
            meta = cut_region_file(
                args.board,
                args.box,
                args.out,
                args.region_id,
                anchor_offset_mm=args.anchor_offset_mm,
                border_margin_mm=args.border_margin_mm,
            )
            print(json.dumps(meta, indent=2, sort_keys=True))
            return 0
        if args.cmd == "check":
            errors = check_corpus(args.dir, min_regions=args.min_regions, max_route_seconds=args.max_seconds)
            if errors:
                for err in errors:
                    print(f"hard_regions: {err}", file=sys.stderr)
                return 1
            catalog = json.loads((Path(args.dir) / CATALOG_FILE).read_text(encoding="utf-8"))
            print(f"OK: {len(catalog['regions'])} hard regions verified in {args.dir}")
            return 0
        if args.cmd == "report":
            root = Path(args.dir)
            catalog = json.loads((root / CATALOG_FILE).read_text(encoding="utf-8"))
            res_path = Path(args.results) if args.results else (root / RESULTS_FILE)
            results = json.loads(res_path.read_text(encoding="utf-8"))
            print(format_report(catalog, results))
            return 0
    except (OSError, ValueError) as exc:
        print(f"hard_regions: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
