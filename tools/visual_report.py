#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Zero-SWIG, self-contained selective-color SVG/HTML visual PCB audit and diff report tool.

Parses KiCad 6-10 `.kicad_pcb` files and `kicad-cli pcb drc --format json` reports directly
in pure Python (standard library only, no `pcbnew`, no third-party packages) and produces a
deterministic, self-contained HTML report with three publication-grade inline-SVG panels:

  1. Per-Layer Power-Rail Copper Overview: every copper layer top-to-bottom with selective
     highlighting of GND and top supply rails (or `--highlight-nets`), unrelated nets in
     muted light grey (`#c8ccd0`), crisp filled-zone boundaries, and mm coordinate axes.
  2. Worst-First Cropped Visual Finding Cards: one worst finding per rule class from KiCad
     DRC JSON, optional `--max-drill-mm` fab checks, and optional HyperRoute JSON reports,
     sorted by severity with zoomed mm-framed crops, faint cross-layer context, footprint
     refdes/pad labels, and a red highlight ring at the exact finding locus.
  3. Side-by-Side Before / After Zoomed Copper Diff Crops: when `--before` is given, paired
     `(a) Before` and `(b) After` crops at identical mm viewBoxes highlighting changed nets
     with a list of changed nets and other board records.

Usage:
  python3 tools/visual_report.py --pcb BOARD.kicad_pcb --out REPORT.html
      [--before BEFORE.kicad_pcb] [--drc-json DRC.json | --run-drc]
      [--before-drc-json BEFORE_DRC.json] [--route-json ROUTE.json]
      [--max-drill-mm 6.3] [--max-cards 6] [--max-diffs 4]
      [--highlight-nets GND,+3V3,...] [--diff-nets NET1,NET2,...]
      [--interactive-diff] [--title "Title"] [--json-summary SUMMARY.json]
"""
import argparse
from collections import Counter, defaultdict
from dataclasses import dataclass, field
import hashlib
import html
import json
import math
import os
import re
import shutil
import subprocess
import sys
import tempfile
from typing import Optional

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)

import kicad_noswig as ns  # noqa: E402

MUTED_COPPER = "#c8ccd0"
MUTED_ZONE = "#d7dbe0"
MUTED_PAD = "#b8bec6"
OUTLINE_STROKE = "#334155"
OUTLINE_CURVE_ERR_MM = 0.005
OUTLINE_HEADS = ("line", "arc", "rect", "poly", "circle", "curve")
SUBSTRATE_FILL = "#f4f6f8"
RING_RED = "#dc2626"

# High-contrast, colorblind-friendly non-red palette so red highlight rings stay unmistakable.
GND_COLOR = "#2563eb"
RAIL_PALETTE = (
    "#0d9488",  # teal (+3V3)
    "#d97706",  # amber (+5V)
    "#7c3aed",  # violet (+1V8 / +1V2)
    "#c026d3",  # magenta (+12V / VIN)
    "#0284c7",  # sky
    "#16a34a",  # green
    "#ca8a04",  # ochre
    "#0891b2",  # cyan
)
FINDING_NET_PALETTE = (
    "#0284c7",  # primary implicated net (vivid blue)
    "#d97706",  # secondary implicated net (amber)
    "#7c3aed",  # tertiary implicated net (violet)
    "#0d9488",  # quaternary implicated net (teal)
)

_GND_RE = re.compile(
    r"^(?:[adp]?gnd|vss|0v|com|gnd[_-].*|.*[_-]gnd)$",
    re.IGNORECASE,
)
_POWER_RE = re.compile(
    r"^(?:[+-]?\d+(?:[._v]\d+)?v\d*|[+-]?\d+v\d*|vcc.*|vdd.*|vin.*|vbus.*|"
    r"vbat.*|vsys.*|vcore.*|vref.*|avdd.*|dvdd.*|pvdd.*|pwr.*|power.*|"
    r".*[_-][+-]?\d+(?:[._v]\d+)?v\d*|.*[_-](?:vcc|vdd|vbus|vin|vbat))$",
    re.IGNORECASE,
)
_BRACKET_NET_RE = re.compile(r"\[([^\[\]]+)\]")
_PAD_OF_REF_RE = re.compile(r"\bPad\s+([^\s\[]+)(?:\s+\[[^\]]*\])?\s+of\s+([A-Za-z0-9_?.-]+)")
_ON_LAYER_RE = re.compile(r"\bon\s+([A-Za-z0-9_.*&-]+(?:\.Cu))")
_MEASURED_MM_RE = re.compile(r"actual\s+([0-9.]+)\s*mm", re.IGNORECASE)
_INNER_LAYER_RE = re.compile(r"^In(\d+)\.Cu$")
_SEXPR_TOKEN_RE = re.compile(r'"(?:[^"\\]|\\.)*"|[()]|[^\s()"]+')
_UNESCAPE_MAP = {"n": "\n", "r": "\r", "t": "\t", '"': '"', "\\": "\\"}

_SEVERITY_RANK = {
    "blocking": 0,
    "error": 0,
    "major": 1,
    "warning": 1,
    "minor": 2,
    "info": 2,
}
_CLASS_PRIORITY = {
    "shorting-items": 0,
    "max-drill": 1,
    "starved-thermal": 2,
    "clearance": 3,
    "copper-edge-clearance": 4,
    "hole-clearance": 5,
    "unconnected": 6,
    "unrouted-router": 7,
    "off-board-pad": 8,
    "annular-width": 9,
    "dangling-copper": 10,
}
_CLASS_LABELS = {
    "shorting-items": "Copper Short",
    "max-drill": "Max Drill Limit",
    "starved-thermal": "Starved Thermal",
    "clearance": "Clearance",
    "copper-edge-clearance": "Copper Edge Clearance",
    "hole-clearance": "Hole Clearance",
    "unconnected": "Unconnected Item",
    "unrouted-router": "Unrouted Net",
    "off-board-pad": "Off-Board Pad",
    "annular-width": "Annular Width",
    "dangling-copper": "Dangling Copper",
}
_COORD_UNIT_TO_MM = {
    "mm": 1.0,
    "mil": 0.0254,
    "mils": 0.0254,
    "in": 25.4,
    "inch": 25.4,
    "um": 0.001,
}


class VisualReportError(Exception):
    """User-facing error raised for invalid inputs or missing dependencies."""


class _Quoted(str):
    """String subclass marking a quoted S-expression token vs an unquoted atom."""


def _fmt(val, places=3):
    v = round(float(val), places)
    if v == 0.0:
        v = 0.0
    s = f"{v:.{places}f}"
    if "." in s:
        s = s.rstrip("0").rstrip(".")
    return s


def _esc(text):
    return html.escape(str(text), quote=True)


def _safe_basename(path, fallback="board"):
    if not path:
        return fallback
    norm = str(path).replace("\\", "/")
    base = norm.rstrip("/").rsplit("/", 1)[-1]
    return base or fallback


def _board_stem(path, fallback="board"):
    base = _safe_basename(path, fallback=fallback)
    if base.lower().endswith(".kicad_pcb"):
        return base[:-len(".kicad_pcb")] or fallback
    return os.path.splitext(base)[0] or fallback


def _sanitize_text(text):
    """Strip any accidental local filesystem absolute paths from text."""
    s = str(text or "")
    # Replace Windows drive paths (C:\...\file.ext or C:/.../file.ext) with basename,
    # without matching URL schemes like http:// or https://.
    s = re.sub(
        r"(?<![A-Za-z0-9_])[A-Za-z]:[\\/][^\s\"'<>|;,)]+",
        lambda m: _safe_basename(m.group(0)),
        s,
    )
    # Replace POSIX absolute paths (/tmp/..., /home/..., /Users/..., /var/...) with basename.
    s = re.sub(
        r"(?<![A-Za-z0-9_])/(?:tmp|var|home|Users|private|opt|usr|etc|mnt|root)/[^\s\"'<>|;,)]+",
        lambda m: _safe_basename(m.group(0)),
        s,
    )
    return s


def _parse_net_list_arg(values):
    out = []
    seen = set()
    for raw in values or ():
        for part in str(raw).split(","):
            name = part.strip()
            if name and name not in seen:
                seen.add(name)
                out.append(name)
    return out


# ---------------------------------------------------------------------------
# Pure-Python KiCad S-expression parser & geometry helpers
# ---------------------------------------------------------------------------

def parse_sexpr(text):
    """Parse KiCad S-expression text into nested lists; quoted tokens are `_Quoted`."""
    stack = [[]]
    for m in _SEXPR_TOKEN_RE.finditer(text):
        tok = m.group(0)
        if tok == "(":
            node = []
            stack[-1].append(node)
            stack.append(node)
        elif tok == ")":
            if len(stack) == 1:
                raise VisualReportError("malformed KiCad S-expression: unexpected ')'")
            stack.pop()
        elif tok[0] == '"':
            inner = tok[1:-1]
            if "\\" in inner:
                inner = re.sub(r"\\(.)", lambda em: _UNESCAPE_MAP.get(em.group(1), em.group(1)), inner)
            stack[-1].append(_Quoted(inner))
        else:
            stack[-1].append(tok)
    if len(stack) != 1:
        raise VisualReportError("malformed KiCad S-expression: unclosed '('")
    return stack[0]


def _child(node, head):
    for item in node[1:]:
        if isinstance(item, list) and item and item[0] == head:
            return item
    return None


def _children(node, head):
    return [item for item in node[1:] if isinstance(item, list) and item and item[0] == head]


def _float(val, default=0.0):
    try:
        return float(val)
    except (TypeError, ValueError):
        return default


def _transform_pt(x, y, fx, fy, frot_deg):
    """Transform footprint-local (x, y) to board coordinates (KiCad Y-down, CCW rotation)."""
    if frot_deg == 0.0:
        return (fx + x, fy + y)
    rad = math.radians(frot_deg)
    c, s = math.cos(rad), math.sin(rad)
    return (fx + x * c + y * s, fy - x * s + y * c)


def _pad_pose(pad, fx, fy, frot):
    """KiCad stores a footprint-local centre but an absolute pad angle (zero if absent)."""
    at = _child(pad, "at") or []
    x, y = (_float(at[1]), _float(at[2])) if len(at) > 2 else (0.0, 0.0)
    wx, wy = _transform_pt(x, y, fx, fy, frot)
    return wx, wy, _float(at[3]) if len(at) > 3 else 0.0


def _tessellate_arc_3pt(p0, pm, p1, max_step_deg=10.0):
    """Tessellate a 3-point KiCad arc (start, mid, end) into polyline points."""
    x1, y1 = p0
    x2, y2 = pm
    x3, y3 = p1
    d = 2.0 * (x1 * (y2 - y3) + x2 * (y3 - y1) + x3 * (y1 - y2))
    if abs(d) < 1e-9:
        return [p0, pm, p1]
    ux = ((x1 * x1 + y1 * y1) * (y2 - y3)
          + (x2 * x2 + y2 * y2) * (y3 - y1)
          + (x3 * x3 + y3 * y3) * (y1 - y2)) / d
    uy = ((x1 * x1 + y1 * y1) * (x3 - x2)
          + (x2 * x2 + y2 * y2) * (x1 - x3)
          + (x3 * x3 + y3 * y3) * (x2 - x1)) / d
    r = math.hypot(x1 - ux, y1 - uy)
    if r <= 1e-9:
        return [p0, p1]
    a0 = math.atan2(y1 - uy, x1 - ux)
    am = math.atan2(y2 - uy, x2 - ux)
    a1 = math.atan2(y3 - uy, x3 - ux)
    # Determine directed sweep from a0 through am to a1.
    two_pi = 2.0 * math.pi
    d_m_ccw = (am - a0) % two_pi
    d_1_ccw = (a1 - a0) % two_pi
    if d_m_ccw <= d_1_ccw:
        sweep = d_1_ccw
    else:
        sweep = d_1_ccw - two_pi
    steps = max(4, min(64, int(math.ceil(abs(math.degrees(sweep)) / max_step_deg))))
    pts = [p0]
    for i in range(1, steps):
        ang = a0 + sweep * (i / steps)
        pts.append((ux + r * math.cos(ang), uy + r * math.sin(ang)))
    pts.append(p1)
    return pts


def _tessellate_arc_legacy(center, end_pt, angle_deg, max_step_deg=10.0):
    """Tessellate a legacy KiCad arc defined by center, start/end point, and sweep angle."""
    cx, cy = center
    ex, ey = end_pt
    r = math.hypot(ex - cx, ey - cy)
    if r <= 1e-9 or abs(angle_deg) < 1e-6:
        return [end_pt]
    a0 = math.atan2(ey - cy, ex - cx)
    sweep = math.radians(angle_deg)
    steps = max(4, min(64, int(math.ceil(abs(angle_deg) / max_step_deg))))
    return [
        (cx + r * math.cos(a0 + sweep * (i / steps)), cy + r * math.sin(a0 + sweep * (i / steps)))
        for i in range(steps + 1)
    ]


def _extract_pts(pts_node):
    """Extract (x, y) polyline points from a KiCad `(pts ...)` node, including inline `(arc ...)`."""
    if not pts_node:
        return []
    pts = []
    for item in pts_node[1:]:
        if not isinstance(item, list) or not item:
            continue
        if item[0] == "xy" and len(item) >= 3:
            pts.append((_float(item[1]), _float(item[2])))
        elif item[0] == "arc":
            s_n, m_n, e_n = _child(item, "start"), _child(item, "mid"), _child(item, "end")
            if s_n and m_n and e_n and len(s_n) >= 3 and len(m_n) >= 3 and len(e_n) >= 3:
                arc_pts = _tessellate_arc_3pt(
                    (_float(s_n[1]), _float(s_n[2])),
                    (_float(m_n[1]), _float(m_n[2])),
                    (_float(e_n[1]), _float(e_n[2])),
                )
                if pts and math.hypot(pts[-1][0] - arc_pts[0][0], pts[-1][1] - arc_pts[0][1]) < 1e-5:
                    pts.extend(arc_pts[1:])
                else:
                    pts.extend(arc_pts)
    return pts


def _zone_rings(polygons):
    """Use the native reader's ring order and bounded arc chords for zone geometry."""
    def node(value):
        if isinstance(value, list):
            return ns.SExpr(True, "", [node(v) for v in value], 0, 0)
        return ns.SExpr(False, value, [], 0, 0)

    outer, holes = ns._zone_rings(node(["zone", *polygons]))
    return [[(x / 1e6, y / 1e6) for x, y in ring] for ring in (outer, *holes)]


def _resolve_net(net_node, nets_by_id):
    """Resolve KiCad 6-10 `(net N "name")`, `(net N)`, or KiCad 10 inline `(net "name")`."""
    if not net_node or len(net_node) < 2:
        return ""
    if len(net_node) >= 3:
        return str(net_node[2]).strip()
    tok = net_node[1]
    if isinstance(tok, _Quoted):
        return str(tok).strip()
    try:
        nid = int(tok)
    except ValueError:
        return str(tok).strip()
    if nid == 0:
        return ""
    return nets_by_id.get(nid, "")


def _expand_layers(raw_tokens, copper_stack):
    """Expand KiCad layer wildcards (`*.Cu`, `F&B.Cu`) against the board's copper stack."""
    cu_set = set(copper_stack)
    found = set()
    for tok in raw_tokens or ():
        s = str(tok)
        if s == "*.Cu":
            found.update(copper_stack)
        elif s == "F&B.Cu":
            for end in ("F.Cu", "B.Cu"):
                if end in cu_set:
                    found.add(end)
        elif s in cu_set:
            found.add(s)
    return [l for l in copper_stack if l in found]


def _expand_via_layers(raw_tokens, copper_stack):
    """Expand a via's `(layers L1 L2)` span to every copper layer it crosses."""
    ends = _expand_layers(raw_tokens, copper_stack)
    if len(ends) == 2:
        i0, i1 = copper_stack.index(ends[0]), copper_stack.index(ends[1])
        lo, hi = (i0, i1) if i0 <= i1 else (i1, i0)
        return list(copper_stack[lo:hi + 1])
    return ends or list(copper_stack)


def _sort_copper_layers(cu_entries, stackup_order):
    """Order copper layers physically top-to-bottom (`F.Cu`, `In1.Cu`..`InN.Cu`, `B.Cu`)."""
    if stackup_order:
        known = {name: (ord_i, ltype) for ord_i, name, ltype in cu_entries}
        ordered = []
        for lname in stackup_order:
            if lname in known and lname not in ordered:
                ordered.append(lname)
        for _, lname, _ in cu_entries:
            if lname not in ordered:
                ordered.append(lname)
        return ordered

    def _phys_key(entry):
        ordinal, lname, _ = entry
        if lname == "F.Cu":
            return (0, 0, lname)
        if lname == "B.Cu":
            return (3, 0, lname)
        m = _INNER_LAYER_RE.match(lname)
        if m:
            return (1, int(m.group(1)), lname)
        return (2, ordinal, lname)

    return [lname for _, lname, _ in sorted(cu_entries, key=_phys_key)]


# ---------------------------------------------------------------------------
# Board geometry data structures & `.kicad_pcb` reader
# ---------------------------------------------------------------------------

@dataclass
class Footprint:
    ref: str
    value: str
    layer: str
    x: float
    y: float
    rot: float
    uuid: str = ""


@dataclass
class Pad:
    ref: str
    number: str
    pad_type: str
    shape: str
    x: float
    y: float
    rot: float
    sx: float
    sy: float
    rratio: float
    drill_x: float
    drill_y: float
    layers: list
    net: str
    uuid: str = ""
    footprint_index: int = -1  # References can repeat. Keep the owner in board order.

    @property
    def drill_max(self):
        return max(self.drill_x, self.drill_y)

    @property
    def label(self):
        return f"{self.ref}-{self.number}" if self.ref else self.number


@dataclass
class Segment:
    x1: float
    y1: float
    x2: float
    y2: float
    width: float
    layer: str
    net: str
    uuid: str = ""


@dataclass
class CopperArc:
    pts: list
    width: float
    layer: str
    net: str
    uuid: str = ""


@dataclass
class Via:
    x: float
    y: float
    size: float
    drill: float
    layers: list
    net: str
    uuid: str = ""


@dataclass
class ZoneFill:
    net: str
    layer: str
    polygons: list
    outline: list
    uuid: str = ""
    cutouts: list = field(default_factory=list)


@dataclass
class BoardData:
    board_name: str
    version: str
    copper_layers: list
    layer_types: dict
    nets: dict
    outline_paths: list
    outline_circles: list
    bbox: tuple
    footprints: list = field(default_factory=list)
    pads: list = field(default_factory=list)
    segments: list = field(default_factory=list)
    arcs: list = field(default_factory=list)
    vias: list = field(default_factory=list)
    zones: list = field(default_factory=list)
    uuid_index: dict = field(default_factory=dict)
    is_empty: bool = False
    outline_warning: str = ""
    # The renderer discards saved fields and tessellates arcs. Compare the original forms.
    _root: list = field(default_factory=list, repr=False, compare=False)


def _parse_edge_item(item, fx=0.0, fy=0.0, frot=0.0, skipped=None):
    """Parse a single `gr_*` or `fp_*` graphic item on `Edge.Cuts`.

    Returns `(paths, circles)` where `paths` is a list of polyline point lists and
    `circles` is a list of `(cx, cy, r)` tuples. `skipped` gets the name of a shape that has no result.
    """
    shape = ns.outline_shape(item)
    if shape is None:
        return [], []
    xf = lambda p: _transform_pt(p[0], p[1], fx, fy, frot)
    kind, parts = shape
    points = []
    for part, *p in parts:
        p = [xf(v) for v in p]
        if part == "circle":
            r = math.hypot(p[1][0] - p[0][0], p[1][1] - p[0][1])
            if r > 0.0:
                return [], [(*p[0], r)]
            continue
        if part == "arc":
            p = _tessellate_arc_3pt(*p)
        elif part == "curve":
            p = ns.curve_points(*p, OUTLINE_CURVE_ERR_MM)
        points += p[1:] if points and points[-1] == p[0] else p
    s_n, e_n, a_n = _child(item, "start"), _child(item, "end"), _child(item, "angle")
    if kind == "unsupported" and item[0] in ("gr_arc", "fp_arc") and s_n and e_n and a_n:
        if len(s_n) >= 3 and len(e_n) >= 3 and len(a_n) >= 2:
            points = _tessellate_arc_legacy(
                xf((_float(s_n[1]), _float(s_n[2]))),
                xf((_float(e_n[1]), _float(e_n[2]))),
                _float(a_n[1]),
            )
    if points:
        return [points], []
    if skipped is not None:
        skipped.append(str(item[0]))
    return [], []


def _parse_pad_drill(drill_node):
    """Parse KiCad `(drill ...)` -> `(drill_x_mm, drill_y_mm)`."""
    if not drill_node or len(drill_node) < 2:
        return (0.0, 0.0)
    vals = [tok for tok in drill_node[1:] if not isinstance(tok, list)]
    if not vals:
        return (0.0, 0.0)
    if str(vals[0]) == "oval":
        dx = _float(vals[1], 0.0) if len(vals) > 1 else 0.0
        dy = _float(vals[2], dx) if len(vals) > 2 else dx
        return (dx, dy)
    dx = _float(vals[0], 0.0)
    dy = _float(vals[1], dx) if len(vals) > 1 else dx
    return (dx, dy)


def _compute_board_bbox(outline_paths, outline_circles, pads, segments, arcs, vias, zones):
    xs, ys = [], []
    for path in outline_paths:
        for x, y in path:
            xs.append(x)
            ys.append(y)
    for cx, cy, r in outline_circles:
        xs.extend((cx - r, cx + r))
        ys.extend((cy - r, cy + r))

    if not xs:
        for p in pads:
            hw, hh = 0.5 * max(p.sx, p.drill_x, 0.2), 0.5 * max(p.sy, p.drill_y, 0.2)
            xs.extend((p.x - hw, p.x + hw))
            ys.extend((p.y - hh, p.y + hh))
        for s in segments:
            xs.extend((s.x1, s.x2))
            ys.extend((s.y1, s.y2))
        for a in arcs:
            for x, y in a.pts:
                xs.append(x)
                ys.append(y)
        for v in vias:
            r = 0.5 * max(v.size, 0.2)
            xs.extend((v.x - r, v.x + r))
            ys.extend((v.y - r, v.y + r))
        for z in zones:
            for poly in z.polygons or ([z.outline] if z.outline else []):
                for x, y in poly:
                    xs.append(x)
                    ys.append(y)

    if not xs:
        return (0.0, 0.0, 50.0, 30.0), True
    min_x, max_x = min(xs), max(xs)
    min_y, max_y = min(ys), max(ys)
    if max_x - min_x < 1.0:
        min_x -= 1.0
        max_x += 1.0
    if max_y - min_y < 1.0:
        min_y -= 1.0
        max_y += 1.0
    return (min_x, min_y, max_x, max_y), False


def parse_kicad_pcb(pcb_text, board_name="board"):
    """Parse KiCad 6-10 `.kicad_pcb` text into a `BoardData` object (pure Python, zero SWIG)."""
    tree = parse_sexpr(pcb_text)
    root = next((n for n in tree if isinstance(n, list) and n and n[0] == "kicad_pcb"), None)
    if root is None:
        raise VisualReportError("input file does not contain a top-level (kicad_pcb ...) form")

    ver_n = _child(root, "version")
    version = str(ver_n[1]) if (ver_n and len(ver_n) > 1) else ""

    # Copper stackup order from (setup (stackup ...)) when present.
    stackup_order = []
    setup_n = _child(root, "setup")
    stackup_n = _child(setup_n, "stackup") if setup_n else None
    if stackup_n:
        for lay in _children(stackup_n, "layer"):
            if len(lay) >= 2:
                lname = str(lay[1])
                if lname.endswith(".Cu"):
                    stackup_order.append(lname)

    cu_entries = []
    layers_node = _child(root, "layers")
    if layers_node:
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
    copper_layers = _sort_copper_layers(cu_entries, stackup_order) if cu_entries else ["F.Cu", "B.Cu"]
    layer_types = {lname: ltype for _, lname, ltype in cu_entries}
    for lname in copper_layers:
        layer_types.setdefault(lname, "signal")

    # Top-level net table: legacy `(net N "name")`.
    nets = {}
    for net_n in _children(root, "net"):
        if len(net_n) >= 3:
            try:
                nid = int(net_n[1])
            except ValueError:
                continue
            nets[nid] = str(net_n[2]).strip()

    outline_paths = []
    outline_circles = []
    outline_skipped = []
    for head in OUTLINE_HEADS:
        for item in _children(root, "gr_" + head):
            ps, cs = _parse_edge_item(item, skipped=outline_skipped)
            outline_paths.extend(ps)
            outline_circles.extend(cs)

    footprints = []
    pads = []
    uuid_index = {}

    for fp in _children(root, "footprint") + _children(root, "module"):
        fp_layer_n = _child(fp, "layer")
        fp_layer = str(fp_layer_n[1]) if (fp_layer_n and len(fp_layer_n) > 1) else "F.Cu"
        at_n = _child(fp, "at")
        fx = _float(at_n[1], 0.0) if (at_n and len(at_n) > 2) else 0.0
        fy = _float(at_n[2], 0.0) if (at_n and len(at_n) > 2) else 0.0
        frot = _float(at_n[3], 0.0) if (at_n and len(at_n) > 3) else 0.0
        uid_n = _child(fp, "uuid") or _child(fp, "tstamp")
        fp_uid = str(uid_n[1]) if (uid_n and len(uid_n) > 1) else ""

        ref, value = "", ""
        for prop in _children(fp, "property"):
            if len(prop) >= 3:
                if prop[1] == "Reference" and not ref:
                    ref = str(prop[2])
                elif prop[1] == "Value" and not value:
                    value = str(prop[2])
        for fpt in _children(fp, "fp_text"):
            if len(fpt) >= 3:
                if fpt[1] == "reference" and not ref:
                    ref = str(fpt[2])
                elif fpt[1] == "value" and not value:
                    value = str(fpt[2])

        footprints.append(Footprint(ref=ref, value=value, layer=fp_layer, x=fx, y=fy, rot=frot, uuid=fp_uid))
        if fp_uid:
            uuid_index[fp_uid] = {"kind": "footprint", "ref": ref, "layer": fp_layer, "layers": [fp_layer], "x": fx, "y": fy, "net": ""}

        for head in OUTLINE_HEADS:
            for item in _children(fp, "fp_" + head):
                ps, cs = _parse_edge_item(item, fx, fy, frot, outline_skipped)
                outline_paths.extend(ps)
                outline_circles.extend(cs)

        for pad_n in _children(fp, "pad"):
            if len(pad_n) < 4:
                continue
            pnum = str(pad_n[1])
            ptype = str(pad_n[2])
            pshape = str(pad_n[3])
            wx, wy, prot = _pad_pose(pad_n, fx, fy, frot)

            sz_n = _child(pad_n, "size")
            sx = _float(sz_n[1], 0.8) if (sz_n and len(sz_n) > 2) else 0.8
            sy = _float(sz_n[2], sx) if (sz_n and len(sz_n) > 2) else sx

            rr_n = _child(pad_n, "roundrect_rratio")
            rratio = _float(rr_n[1], 0.25) if (rr_n and len(rr_n) > 1) else 0.25

            dx, dy = _parse_pad_drill(_child(pad_n, "drill"))

            pl_n = _child(pad_n, "layers")
            cu_layers = _expand_layers(pl_n[1:] if pl_n else (), copper_layers)
            if not cu_layers and ptype in ("thru_hole", "np_thru_hole"):
                cu_layers = list(copper_layers)
            if not cu_layers and max(dx, dy) <= 0.0:
                continue

            pnet = _resolve_net(_child(pad_n, "net"), nets)
            puid_n = _child(pad_n, "uuid") or _child(pad_n, "tstamp")
            puid = str(puid_n[1]) if (puid_n and len(puid_n) > 1) else ""

            pad_obj = Pad(
                ref=ref, number=pnum, pad_type=ptype, shape=pshape,
                x=wx, y=wy, rot=prot, sx=sx, sy=sy, rratio=rratio,
                drill_x=dx, drill_y=dy, layers=cu_layers, net=pnet, uuid=puid,
                footprint_index=len(footprints) - 1,
            )
            pads.append(pad_obj)
            if puid:
                uuid_index[puid] = {
                    "kind": "pad", "ref": ref, "pad": pnum, "label": pad_obj.label,
                    "net": pnet, "layer": cu_layers[0] if cu_layers else fp_layer,
                    "layers": list(cu_layers), "x": wx, "y": wy,
                }

    segments = []
    for seg_n in _children(root, "segment"):
        s_n, e_n = _child(seg_n, "start"), _child(seg_n, "end")
        w_n, l_n = _child(seg_n, "width"), _child(seg_n, "layer")
        if not (s_n and e_n and l_n and len(s_n) >= 3 and len(e_n) >= 3 and len(l_n) >= 2):
            continue
        x1, y1 = _float(s_n[1]), _float(s_n[2])
        x2, y2 = _float(e_n[1]), _float(e_n[2])
        width = _float(w_n[1], 0.2) if (w_n and len(w_n) > 1) else 0.2
        layer = str(l_n[1])
        snet = _resolve_net(_child(seg_n, "net"), nets)
        suid_n = _child(seg_n, "uuid") or _child(seg_n, "tstamp")
        suid = str(suid_n[1]) if (suid_n and len(suid_n) > 1) else ""
        segments.append(Segment(x1=x1, y1=y1, x2=x2, y2=y2, width=width, layer=layer, net=snet, uuid=suid))
        if suid:
            uuid_index[suid] = {
                "kind": "segment", "net": snet, "layer": layer, "layers": [layer],
                "x": 0.5 * (x1 + x2), "y": 0.5 * (y1 + y2),
            }

    arcs = []
    for arc_n in _children(root, "arc"):
        s_n, m_n, e_n = _child(arc_n, "start"), _child(arc_n, "mid"), _child(arc_n, "end")
        w_n, l_n = _child(arc_n, "width"), _child(arc_n, "layer")
        if not (s_n and m_n and e_n and l_n and len(s_n) >= 3 and len(m_n) >= 3 and len(e_n) >= 3 and len(l_n) >= 2):
            continue
        pts = _tessellate_arc_3pt(
            (_float(s_n[1]), _float(s_n[2])),
            (_float(m_n[1]), _float(m_n[2])),
            (_float(e_n[1]), _float(e_n[2])),
        )
        width = _float(w_n[1], 0.2) if (w_n and len(w_n) > 1) else 0.2
        layer = str(l_n[1])
        anet = _resolve_net(_child(arc_n, "net"), nets)
        auid_n = _child(arc_n, "uuid") or _child(arc_n, "tstamp")
        auid = str(auid_n[1]) if (auid_n and len(auid_n) > 1) else ""
        arcs.append(CopperArc(pts=pts, width=width, layer=layer, net=anet, uuid=auid))
        if auid:
            uuid_index[auid] = {
                "kind": "arc", "net": anet, "layer": layer, "layers": [layer],
                "x": _float(m_n[1]), "y": _float(m_n[2]),
            }

    vias = []
    for via_n in _children(root, "via"):
        at_n = _child(via_n, "at")
        if not at_n or len(at_n) < 3:
            continue
        vx, vy = _float(at_n[1]), _float(at_n[2])
        sz_n, dr_n, l_n = _child(via_n, "size"), _child(via_n, "drill"), _child(via_n, "layers")
        size = _float(sz_n[1], 0.6) if (sz_n and len(sz_n) > 1) else 0.6
        drill = _float(dr_n[1], 0.3) if (dr_n and len(dr_n) > 1) else 0.3
        vlayers = _expand_via_layers(l_n[1:] if l_n else (), copper_layers)
        vnet = _resolve_net(_child(via_n, "net"), nets)
        vuid_n = _child(via_n, "uuid") or _child(via_n, "tstamp")
        vuid = str(vuid_n[1]) if (vuid_n and len(vuid_n) > 1) else ""
        vias.append(Via(x=vx, y=vy, size=size, drill=drill, layers=vlayers, net=vnet, uuid=vuid))
        if vuid:
            uuid_index[vuid] = {
                "kind": "via", "net": vnet, "layer": vlayers[0] if vlayers else copper_layers[0],
                "layers": list(vlayers), "x": vx, "y": vy,
            }

    zones = []
    for z_n in _children(root, "zone"):
        if _child(z_n, "keepout") is not None:
            continue
        znet_name_n = _child(z_n, "net_name")
        if znet_name_n and len(znet_name_n) >= 2:
            znet = str(znet_name_n[1]).strip()
        else:
            znet = _resolve_net(_child(z_n, "net"), nets)
        zuid_n = _child(z_n, "uuid") or _child(z_n, "tstamp")
        zuid = str(zuid_n[1]) if (zuid_n and len(zuid_n) > 1) else ""

        outline, *cutouts = _zone_rings(_children(z_n, "polygon"))

        # Collect filled polygons grouped by layer (a zone may span multiple layers).
        filled_by_layer = defaultdict(list)
        for fp_n in _children(z_n, "filled_polygon"):
            fl_n = _child(fp_n, "layer")
            flayer = str(fl_n[1]) if (fl_n and len(fl_n) > 1) else ""
            pts = _extract_pts(_child(fp_n, "pts"))
            if flayer and len(pts) >= 3:
                filled_by_layer[flayer].append(pts)

        if filled_by_layer:
            for flayer in sorted(filled_by_layer.keys()):
                polys = filled_by_layer[flayer]
                zones.append(ZoneFill(net=znet, layer=flayer, polygons=polys, outline=outline, uuid=zuid,
                                      cutouts=cutouts))
                if zuid and zuid not in uuid_index:
                    cx = sum(p[0] for p in polys[0]) / len(polys[0])
                    cy = sum(p[1] for p in polys[0]) / len(polys[0])
                    uuid_index[zuid] = {"kind": "zone", "net": znet, "layer": flayer, "layers": [flayer], "x": cx, "y": cy}
        elif len(outline) >= 3:
            zl_n = _child(z_n, "layer")
            zls_n = _child(z_n, "layers")
            zlayers = [str(zl_n[1])] if (zl_n and len(zl_n) > 1) else _expand_layers(zls_n[1:] if zls_n else (), copper_layers)
            for flayer in zlayers:
                zones.append(ZoneFill(net=znet, layer=flayer, polygons=[], outline=outline, uuid=zuid,
                                      cutouts=cutouts))

    bbox, is_empty = _compute_board_bbox(outline_paths, outline_circles, pads, segments, arcs, vias, zones)
    return BoardData(
        _root=root,
        board_name=board_name,
        version=version,
        copper_layers=copper_layers,
        layer_types=layer_types,
        nets=nets,
        outline_paths=outline_paths,
        outline_circles=outline_circles,
        bbox=bbox,
        footprints=footprints,
        pads=pads,
        segments=segments,
        arcs=arcs,
        vias=vias,
        zones=zones,
        uuid_index=uuid_index,
        is_empty=is_empty,
        outline_warning=ns.outline_warning(outline_skipped),
    )


def parse_kicad_pcb_file(path):
    """Read and parse a `.kicad_pcb` file from disk."""
    if not os.path.isfile(path):
        raise VisualReportError(f"PCB file not found: {_safe_basename(path)}")
    try:
        with open(path, encoding="utf-8", errors="replace") as f:
            text = f.read()
    except OSError as exc:
        raise VisualReportError(f"failed to read PCB file {_safe_basename(path)}: {exc}") from exc
    return parse_kicad_pcb(text, board_name=_board_stem(path))


# ---------------------------------------------------------------------------
# Power-rail auto-detection & selective color assignment
# ---------------------------------------------------------------------------

def _net_leaf(net_name):
    return net_name.rsplit("/", 1)[-1].strip()


def is_gnd_net(net_name):
    return bool(net_name) and bool(_GND_RE.match(_net_leaf(net_name)))


def is_power_rail_net(net_name):
    if not net_name:
        return False
    leaf = _net_leaf(net_name)
    return bool(_GND_RE.match(leaf) or _POWER_RE.match(leaf))


def detect_power_rails(board, explicit_nets=None, max_rails=6):
    """Return ordered list of highlighted power rails (explicit override or auto-detected)."""
    if explicit_nets:
        return list(explicit_nets)

    pad_counts = defaultdict(int)
    zone_layers = defaultdict(set)
    for p in board.pads:
        if p.net:
            pad_counts[p.net] += 1
    for z in board.zones:
        if z.net and z.polygons:
            zone_layers[z.net].add(z.layer)
    for s in board.segments:
        if s.net:
            pad_counts.setdefault(s.net, 0)

    candidates = set(pad_counts.keys()) | set(zone_layers.keys())
    scored = []
    inner_layers = set(board.copper_layers[1:-1]) if len(board.copper_layers) > 2 else set()
    for net in sorted(candidates):
        gnd = is_gnd_net(net)
        pwr = is_power_rail_net(net)
        has_inner_zone = bool(zone_layers.get(net, set()) & inner_layers)
        has_zone = bool(zone_layers.get(net))
        pcount = pad_counts.get(net, 0)
        if not (gnd or pwr or has_inner_zone):
            continue
        # Rank: GND first, then canonical power rails & inner plane nets by pad count.
        tier = 0 if gnd else (1 if (pwr and has_zone) else (2 if pwr else 3))
        scored.append((tier, -pcount, -len(zone_layers.get(net, set())), net))

    scored.sort()
    chosen = [net for _, _, _, net in scored[:max_rails]]

    # Fallback if a purely synthetic signal-only board has no canonical rails: pick top zone/high-fanout nets.
    if not chosen and candidates:
        by_fanout = sorted(candidates, key=lambda n: (-len(zone_layers.get(n, set())), -pad_counts.get(n, 0), n))
        chosen = by_fanout[:min(3, len(by_fanout))]
    return chosen


def assign_rail_colors(rails):
    """Deterministically map each highlighted rail to a distinct non-red publication color."""
    colors = {}
    pal_idx = 0
    for net in rails:
        if is_gnd_net(net) and GND_COLOR not in colors.values():
            colors[net] = GND_COLOR
        else:
            colors[net] = RAIL_PALETTE[pal_idx % len(RAIL_PALETTE)]
            pal_idx += 1
    return colors


# ---------------------------------------------------------------------------
# KiCad DRC runner, DRC JSON parser, max-drill fab check, & router JSON findings
# ---------------------------------------------------------------------------

def _find_kicad_cli():
    exe = shutil.which("kicad-cli")
    if exe:
        return exe
    for cand in (
        r"C:\Program Files\KiCad\10.0\bin\kicad-cli.exe",
        r"C:\Program Files\KiCad\9.0\bin\kicad-cli.exe",
        r"C:\Program Files\KiCad\8.0\bin\kicad-cli.exe",
        r"C:\Program Files\KiCad\bin\kicad-cli.exe",
    ):
        if os.path.isfile(cand):
            return cand
    return None


def _run_subprocess_hidden(cmd, timeout=120):
    """Run a subprocess without opening a console window on Windows."""
    if os.name == "nt":
        hidden_py = os.path.join(HERE, "hidden.py")
        if os.path.isfile(hidden_py):
            full_cmd = [sys.executable, hidden_py] + list(cmd)
        else:
            full_cmd = list(cmd)
        return subprocess.run(
            full_cmd,
            capture_output=True,
            text=True,
            timeout=timeout,
            check=False,
            creationflags=0x08000000,
        )
    return subprocess.run(cmd, capture_output=True, text=True, timeout=timeout, check=False)


def run_kicad_drc(pcb_path):
    """Run `kicad-cli pcb drc --severity-all --format json` on `pcb_path` and return parsed dict."""
    cli = _find_kicad_cli()
    if not cli:
        raise VisualReportError("kicad-cli not found on PATH or standard KiCad install paths")
    with tempfile.TemporaryDirectory(prefix="hr_vis_drc_") as tmpdir:
        out_json = os.path.join(tmpdir, "drc.json")
        cmd = [
            cli, "pcb", "drc",
            "--severity-all",
            "--format", "json",
            "--output", out_json,
            pcb_path,
        ]
        try:
            proc = _run_subprocess_hidden(cmd, timeout=180)
        except OSError as exc:
            raise VisualReportError(f"failed to execute kicad-cli: {exc}") from exc
        except subprocess.TimeoutExpired as exc:
            raise VisualReportError("kicad-cli pcb drc timed out") from exc
        if not os.path.isfile(out_json):
            err = _sanitize_text((proc.stderr or proc.stdout or "").strip())
            raise VisualReportError(f"kicad-cli pcb drc produced no JSON report (exit {proc.returncode}): {err}")
        return load_drc_json_file(out_json)


def load_drc_json_file(path):
    """Load and validate a KiCad DRC JSON file."""
    if not os.path.isfile(path):
        raise VisualReportError(f"DRC JSON file not found: {_safe_basename(path)}")
    try:
        with open(path, encoding="utf-8") as f:
            data = json.load(f)
    except (OSError, ValueError) as exc:
        raise VisualReportError(f"malformed DRC JSON ({_safe_basename(path)}): {exc}") from exc
    if not isinstance(data, dict):
        raise VisualReportError(f"malformed DRC JSON ({_safe_basename(path)}): root must be an object")
    if "violations" not in data and "unconnected_items" not in data:
        raise VisualReportError(
            f"malformed DRC JSON ({_safe_basename(path)}): expected 'violations' or 'unconnected_items'"
        )
    return data


def _classify_drc_type(raw_type, description=""):
    t = str(raw_type or "").strip().lower().replace("-", "_")
    desc_l = str(description or "").lower()
    if t in ("thermal_relief_connection", "starved_thermal", "zone_connection") or "starved" in desc_l or "thermal relief" in desc_l:
        return "starved-thermal"
    if t in ("shorting_items", "copper_short", "short"):
        return "shorting-items"
    if t in ("clearance", "copper_clearance", "pad_clearance", "track_clearance"):
        return "clearance"
    if t in ("copper_edge_clearance", "edge_clearance"):
        return "copper-edge-clearance"
    if t in ("hole_clearance", "hole_to_hole", "hole_near_hole"):
        return "hole-clearance"
    if t in ("drill_out_of_range", "max_drill", "min_drill"):
        return "max-drill"
    if t in ("unconnected_items", "unconnected"):
        return "unconnected"
    if t in ("track_dangling", "via_dangling"):
        return "dangling-copper"
    if "annular" in t:
        return "annular-width"
    return t.replace("_", "-") or "drc-finding"


def _class_label(cls):
    return _CLASS_LABELS.get(cls, cls.replace("-", " ").title())


@dataclass
class Finding:
    finding_class: str
    rule_label: str
    severity: str
    description: str
    x: float
    y: float
    layer: str
    nets: list
    pads: list
    points: list
    source: str = "drc"
    metric_score: float = 0.0  # higher = worse within same class/severity
    drill_mm: float = 0.0
    class_count: int = 1


def _extract_finding_items(entry, board, unit_scale):
    nets = []
    pads = []
    points = []
    layers = []
    for item in entry.get("items") or ():
        if not isinstance(item, dict):
            continue
        desc = str(item.get("description") or "")
        uid = str(item.get("uuid") or "")
        pos = item.get("pos") or {}
        info = board.uuid_index.get(uid) if uid else None

        if "x" in pos and "y" in pos:
            points.append((_float(pos["x"]) * unit_scale, _float(pos["y"]) * unit_scale))
        elif info:
            points.append((info["x"], info["y"]))

        if info:
            if info.get("net") and info["net"] not in nets:
                nets.append(info["net"])
            if info.get("label") and info["label"] not in pads:
                pads.append(info["label"])
            if info.get("layer") and info["layer"] in board.copper_layers and info["layer"] not in layers:
                layers.append(info["layer"])

        for m in _BRACKET_NET_RE.finditer(desc):
            cand = m.group(1).strip()
            if cand and cand.lower() not in ("no net", "unconnected") and cand not in nets:
                nets.append(cand)
        pm = _PAD_OF_REF_RE.search(desc)
        if pm:
            plabel = f"{pm.group(2)}-{pm.group(1)}"
            if plabel not in pads:
                pads.append(plabel)
        lm = _ON_LAYER_RE.search(desc)
        if lm:
            lname = lm.group(1)
            if lname in board.copper_layers and lname not in layers:
                layers.append(lname)

    return nets, pads, points, layers


def parse_drc_findings(drc_data, board):
    """Convert KiCad DRC JSON (`violations` + `unconnected_items`) into normalized `Finding`s."""
    if not drc_data:
        return []
    unit_key = str(drc_data.get("coordinate_units") or "mm").lower()
    unit_scale = _COORD_UNIT_TO_MM.get(unit_key, 1.0)
    findings = []

    def _ingest(entries, default_type, default_sev):
        for entry in entries or ():
            if not isinstance(entry, dict):
                continue
            raw_sev = str(entry.get("severity") or default_sev).lower()
            if raw_sev in ("exclusion", "ignore", "excluded"):
                continue
            sev = "error" if raw_sev == "error" else ("warning" if raw_sev == "warning" else "info")
            raw_type = str(entry.get("type") or default_type)
            desc = _sanitize_text(entry.get("description") or raw_type)
            fclass = _classify_drc_type(raw_type, desc)
            nets, pads, points, layers = _extract_finding_items(entry, board, unit_scale)

            if not points:
                bx0, by0, bx1, by1 = board.bbox
                fx, fy = 0.5 * (bx0 + bx1), 0.5 * (by0 + by1)
            elif len(points) >= 2 and fclass != "unconnected":
                fx = 0.5 * (points[0][0] + points[1][0])
                fy = 0.5 * (points[0][1] + points[1][1])
            elif len(points) >= 2 and fclass == "unconnected":
                dist = math.hypot(points[1][0] - points[0][0], points[1][1] - points[0][1])
                if dist <= 12.0:
                    fx, fy = 0.5 * (points[0][0] + points[1][0]), 0.5 * (points[0][1] + points[1][1])
                else:
                    fx, fy = points[0]
            else:
                fx, fy = points[0]

            layer = layers[0] if layers else (board.copper_layers[0] if board.copper_layers else "F.Cu")
            metric = 0.0
            mm_m = _MEASURED_MM_RE.search(desc)
            if mm_m:
                # Smaller actual clearance is worse.
                metric = max(0.0, 10.0 - _float(mm_m.group(1), 0.0))

            findings.append(Finding(
                finding_class=fclass,
                rule_label=_class_label(fclass),
                severity="blocking" if (sev == "error" and fclass in ("shorting-items", "max-drill")) else sev,
                description=desc,
                x=fx,
                y=fy,
                layer=layer,
                nets=nets,
                pads=pads,
                points=points or [(fx, fy)],
                source="drc",
                metric_score=metric,
            ))

    _ingest(drc_data.get("violations"), "drc_violation", "error")
    _ingest(drc_data.get("unconnected_items"), "unconnected_items", "error")
    return findings


def check_max_drill(board, max_drill_mm):
    """Emit blocking `max-drill` findings for pads or vias exceeding `max_drill_mm`."""
    if max_drill_mm is None or max_drill_mm <= 0.0:
        return []
    out = []
    for p in board.pads:
        d = p.drill_max
        if d > max_drill_mm + 1e-6:
            excess = d - max_drill_mm
            layer = p.layers[0] if p.layers else board.copper_layers[0]
            out.append(Finding(
                finding_class="max-drill",
                rule_label=_class_label("max-drill"),
                severity="blocking",
                description=(
                    f"Drill {_fmt(d, 2)} mm on {p.label} exceeds fab max-drill limit "
                    f"{_fmt(max_drill_mm, 2)} mm (+{_fmt(excess, 2)} mm)"
                ),
                x=p.x,
                y=p.y,
                layer=layer,
                nets=[p.net] if p.net else [],
                pads=[p.label],
                points=[(p.x, p.y)],
                source="fab-check",
                metric_score=d,
                drill_mm=d,
            ))
    for v in board.vias:
        if v.drill > max_drill_mm + 1e-6:
            excess = v.drill - max_drill_mm
            layer = v.layers[0] if v.layers else board.copper_layers[0]
            out.append(Finding(
                finding_class="max-drill",
                rule_label=_class_label("max-drill"),
                severity="blocking",
                description=(
                    f"Via drill {_fmt(v.drill, 2)} mm exceeds fab max-drill limit "
                    f"{_fmt(max_drill_mm, 2)} mm (+{_fmt(excess, 2)} mm)"
                ),
                x=v.x,
                y=v.y,
                layer=layer,
                nets=[v.net] if v.net else [],
                pads=[],
                points=[(v.x, v.y)],
                source="fab-check",
                metric_score=v.drill,
                drill_mm=v.drill,
            ))
    return out


def load_route_json_findings(path, board):
    """Load optional HyperRoute JSON report and extract unrouted / off-board findings + stats."""
    if not os.path.isfile(path):
        raise VisualReportError(f"HyperRoute report JSON not found: {_safe_basename(path)}")
    try:
        with open(path, encoding="utf-8") as f:
            rep = json.load(f)
    except (OSError, ValueError) as exc:
        raise VisualReportError(f"malformed HyperRoute report JSON ({_safe_basename(path)}): {exc}") from exc
    if not isinstance(rep, dict):
        raise VisualReportError(f"malformed HyperRoute report JSON ({_safe_basename(path)}): root must be an object")

    findings = []
    pad_by_label = {p.label: p for p in board.pads}
    default_layer = board.copper_layers[0] if board.copper_layers else "F.Cu"
    bx0, by0, bx1, by1 = board.bbox

    for item in rep.get("off_board_pads") or ():
        if not isinstance(item, dict):
            continue
        plabel = str(item.get("pad") or "")
        net = str(item.get("net") or "")
        x = _float(item.get("x_mm"), 0.5 * (bx0 + bx1))
        y = _float(item.get("y_mm"), 0.5 * (by0 + by1))
        why = _sanitize_text(item.get("why") or "pad outside board outline")
        pad_obj = pad_by_label.get(plabel)
        layer = pad_obj.layers[0] if (pad_obj and pad_obj.layers) else default_layer
        findings.append(Finding(
            finding_class="off-board-pad",
            rule_label=_class_label("off-board-pad"),
            severity="warning",
            description=f"Off-board pad {plabel} [{net}]: {why}",
            x=x,
            y=y,
            layer=layer,
            nets=[net] if net else [],
            pads=[plabel] if plabel else [],
            points=[(x, y)],
            source="hyperroute",
            metric_score=1.0,
        ))

    for detail in rep.get("unrouted_details") or ():
        if not isinstance(detail, dict):
            continue
        net = str(detail.get("net") or "")
        missing = int(detail.get("missing") or 1)
        reasons = "; ".join(str(r) for r in (detail.get("reasons") or ())) or "unrouted"
        explain = detail.get("explain") or []
        if explain and isinstance(explain[0], dict):
            e0 = explain[0]
            plabel = str(e0.get("pad") or "")
            pad_obj = pad_by_label.get(plabel)
            if "x_mm" in e0 and "y_mm" in e0:
                # HyperRoute explain uses DSN y-up; negate y to KiCad y-down.
                x, y = _float(e0["x_mm"]), -_float(e0["y_mm"])
            elif pad_obj:
                x, y = pad_obj.x, pad_obj.y
            else:
                x, y = 0.5 * (bx0 + bx1), 0.5 * (by0 + by1)
            layer = pad_obj.layers[0] if (pad_obj and pad_obj.layers) else default_layer
            pads_hit = [plabel] if plabel else []
        else:
            net_pads = [p for p in board.pads if p.net == net]
            if net_pads:
                x, y = net_pads[0].x, net_pads[0].y
                layer = net_pads[0].layers[0] if net_pads[0].layers else default_layer
                pads_hit = [net_pads[0].label]
            else:
                x, y = 0.5 * (bx0 + bx1), 0.5 * (by0 + by1)
                layer = default_layer
                pads_hit = []
        findings.append(Finding(
            finding_class="unrouted-router",
            rule_label=_class_label("unrouted-router"),
            severity="error",
            description=_sanitize_text(f"Router left {missing} connection(s) open on {net}: {reasons}"),
            x=x,
            y=y,
            layer=layer,
            nets=[net] if net else [],
            pads=pads_hit,
            points=[(x, y)],
            source="hyperroute",
            metric_score=float(missing),
        ))

    stats = {}
    for key in ("connections", "connections_routed", "nets_to_route", "nets_complete", "vias"):
        if key in rep:
            stats[key] = rep[key]
    return findings, stats


def select_worst_findings(findings, max_cards=6):
    """Group findings by rule class, pick the worst per class, and sort worst-first."""
    by_class = defaultdict(list)
    for f in findings:
        by_class[f.finding_class].append(f)

    def _rank_key(f):
        return (
            _SEVERITY_RANK.get(f.severity, 3),
            _CLASS_PRIORITY.get(f.finding_class, 50),
            -round(f.metric_score, 4),
            f.layer,
            round(f.x, 3),
            round(f.y, 3),
            f.description,
        )

    picked = []
    for fclass, group in by_class.items():
        group_sorted = sorted(group, key=_rank_key)
        worst = group_sorted[0]
        worst.class_count = len(group_sorted)
        picked.append(worst)

    picked.sort(key=_rank_key)
    return picked[:max(0, int(max_cards))]


# ---------------------------------------------------------------------------
# Before / After Copper Diff Analysis
# ---------------------------------------------------------------------------

def _seg_length(s):
    return math.hypot(s.x2 - s.x1, s.y2 - s.y1)


def _net_copper_stats(board):
    stats = defaultdict(lambda: {
        "segments": 0, "length_mm": 0.0, "vias": 0, "zones": 0,
        "layers": defaultdict(int), "pts": [],
    })
    for s in board.segments:
        if not s.net:
            continue
        st = stats[s.net]
        st["segments"] += 1
        st["length_mm"] += _seg_length(s)
        st["layers"][s.layer] += 1
        st["pts"].extend([(s.x1, s.y1), (s.x2, s.y2)])
    for a in board.arcs:
        if not a.net:
            continue
        st = stats[a.net]
        st["segments"] += 1
        st["length_mm"] += sum(
            math.hypot(p1[0] - p0[0], p1[1] - p0[1])
            for p0, p1 in zip(a.pts, a.pts[1:])
        )
        st["layers"][a.layer] += 1
        st["pts"].extend(a.pts)
    for v in board.vias:
        if not v.net:
            continue
        st = stats[v.net]
        st["vias"] += 1
        for l in v.layers:
            st["layers"][l] += 1
        st["pts"].append((v.x, v.y))
    for z in board.zones:
        if not z.net or not z.polygons:
            continue
        st = stats[z.net]
        st["zones"] += len(z.polygons)
        st["layers"][z.layer] += 2 * len(z.polygons)
        for poly in z.polygons:
            if poly:
                st["pts"].extend(poly[::max(1, len(poly) // 16)])
    return stats


def _drc_counts_by_net(drc_data, board):
    if not drc_data:
        return {}, {}
    viol_by_net = defaultdict(int)
    unconn_by_net = defaultdict(int)
    for f in parse_drc_findings(drc_data, board):
        target = unconn_by_net if f.finding_class == "unconnected" else viol_by_net
        for net in f.nets:
            target[net] += 1
    return dict(viol_by_net), dict(unconn_by_net)


def _pad_pts_for_net(board, net):
    return [(p.x, p.y) for p in board.pads if p.net == net]


_DIFF_SCOPE = (
    "Compare segments, arcs, vias, zone outlines, saved zone fills and pad nets by net. "
    "Use integer nanometres for track, via and zone geometry. "
    "Before comparison, join touching or overlapping collinear straight tracks with equal net, "
    "layer, width and saved flags with zero tolerance, and report track count changes separately. "
    "Compare other board records by kind, including pads, footprints, setup, graphics and items without a net. "
    "Ignore UUIDs. Compare DRC counts only with two DRC files. Exclude external project files. "
    "The pictures show selected layers and can omit small changes. "
    "A different vertex order can give a difference."
)


_UUID = re.compile(r"(?i)\b[0-9a-f]{8}(?:-[0-9a-f]{4}){3}-[0-9a-f]{12}\b")
_DISTANCE = re.compile(r"[+-]?(?:\d+\.?\d*|\.\d+)(?:[eE][+-]?\d+)?")


def _record(node, omit=(), *, geometry=False):
    """Keep child order and multiplicity. Omit direct fields by name and UUIDs at all depths."""
    head = node[0] if node else None
    measure = geometry and head in ("xy", "start", "mid", "end", "at", "width", "size", "drill")
    fields = []
    for v in node:
        if isinstance(v, list):
            if v and (v[0] in ("uuid", "tstamp", "tstamps") or v[0] in omit):
                continue
            fields.append(_record(v, geometry=geometry))
        elif measure and _DISTANCE.fullmatch(v):
            fields.append(ns._mm_to_nm(v))
        elif head in ("members", "id", "path"):
            # Some groups and schematic paths contain UUID references.
            fields.append(_UUID.sub("<uuid>", v))
        else:
            fields.append(v)
    return tuple(fields)


def _track_key(node):
    # A reversed segment or arc has the same end points and the same arc middle point.
    ends = []
    fields = []
    for v in node[1:]:
        if not isinstance(v, list) or not v:
            fields.append(v)
        elif v[0] in ("start", "end"):
            ends.append(("xy", *_record(v, geometry=True)[1:]))
        elif v[0] not in ("net", "uuid", "tstamp", "tstamps"):
            fields.append(_record(v, geometry=True))
    return tuple(sorted(ends, key=repr)) + tuple(fields)


def _changed_points(key):
    for field in key:
        if isinstance(field, tuple):
            if (len(field) >= 3 and field[0] in ("xy", "start", "mid", "end", "at")
                    and isinstance(field[1], int) and isinstance(field[2], int)):
                yield field[1] / 1_000_000, field[2] / 1_000_000
            else:
                yield from _changed_points(field)


def _segment_geometry(layers, key):
    """Return `(layer, width_nm, extra, p1, p2)` in integer nanometres, or `None`."""
    if len(layers) != 1 or len(key) < 4:
        return None
    p1, p2 = key[0], key[1]
    if not (isinstance(p1, tuple) and len(p1) == 3 and p1[0] == "xy"
            and isinstance(p1[1], int) and isinstance(p1[2], int)
            and isinstance(p2, tuple) and len(p2) == 3 and p2[0] == "xy"
            and isinstance(p2[1], int) and isinstance(p2[2], int)):
        return None
    width_nm = None
    layer_name = None
    extra = []
    for field in key[2:]:
        if isinstance(field, tuple) and field and field[0] == "xy":
            return None
        if isinstance(field, tuple) and len(field) == 2 and field[0] == "width" and isinstance(field[1], int):
            if width_nm is not None:
                return None
            width_nm = field[1]
        elif isinstance(field, tuple) and len(field) == 2 and field[0] == "layer" and isinstance(field[1], str):
            if layer_name is not None:
                return None
            layer_name = field[1]
        else:
            extra.append(field)
    if width_nm is None or layer_name != layers[0]:
        return None
    a = (p1[1], p1[2])
    b = (p2[1], p2[2])
    if b < a:
        a, b = b, a
    return layer_name, width_nm, tuple(extra), a, b


def _join_segments(counter):
    """Join touching or overlapping collinear straight tracks with zero tolerance in integer nm."""
    groups = defaultdict(list)
    zeros = defaultdict(set)
    out = Counter()
    for (layers, key), count in counter.items():
        geom = _segment_geometry(layers, key)
        if geom is None:
            out[(layers, key)] += count
            continue
        layer_name, width_nm, extra, a, b = geom
        group_key = (layer_name, width_nm, extra)
        if a == b:
            zeros[group_key].add(a)
        else:
            groups[group_key].append((a, b))

    for group_key in set(groups) | set(zeros):
        layer_name, width_nm, extra = group_key
        by_line = defaultdict(list)
        for a, b in groups.get(group_key, ()):
            dx = b[0] - a[0]
            dy = b[1] - a[1]
            g = math.gcd(abs(dx), abs(dy))
            ux, uy = dx // g, dy // g
            by_line[(ux, uy, ux * a[1] - uy * a[0])].append((a, b))
        merged_lines = {}
        for line_key, intervals in by_line.items():
            intervals.sort()
            merged = []
            for a, b in intervals:
                if merged and a <= merged[-1][1]:
                    if b > merged[-1][1]:
                        merged[-1] = (merged[-1][0], b)
                else:
                    merged.append((a, b))
            merged_lines[line_key] = merged
            for a, b in merged:
                seg_key = (("xy", a[0], a[1]), ("xy", b[0], b[1]),
                           ("width", width_nm), ("layer", layer_name)) + extra
                out[((layer_name,), seg_key)] += 1
        for q in sorted(zeros.get(group_key, ())):
            covered = any(
                ux * q[1] - uy * q[0] == c and any(a <= q <= b for a, b in segs)
                for (ux, uy, c), segs in merged_lines.items()
            )
            if not covered:
                seg_key = (("xy", q[0], q[1]), ("xy", q[0], q[1]),
                           ("width", width_nm), ("layer", layer_name)) + extra
                out[((layer_name,), seg_key)] += 1
    return out


def _comparison_records(board):
    """Group the saved records by net or, for other board data, by record kind."""
    root, nets = board._root, board.nets
    records = defaultdict(lambda: defaultdict(Counter))
    other = defaultdict(Counter)
    netless_segments = defaultdict(Counter)
    raw_tracks_by_net = Counter()
    raw_tracks_total = 0
    for node in root[1:]:
        if not isinstance(node, list) or not node or node[0] in ("uuid", "tstamp", "tstamps", "footprint", "module"):
            continue
        kind = node[0]
        if kind in ("segment", "arc", "via", "zone"):
            name = _child(node, "net_name")
            net = (str(name[1]).strip() if name and len(name) > 1 else "") or _resolve_net(_child(node, "net"), nets)
            if net and kind == "zone":
                layers = _child(node, "layers") or _child(node, "layer") or ["layer"]
                outline = (tuple(layers[1:]), tuple(_record(p, geometry=True) for p in _children(node, "polygon")))
                records[net]["zone outlines"][outline] += 1
                for fill in _children(node, "filled_polygon") + _children(node, "fill_segments"):
                    layer = _child(fill, "layer") or layers
                    records[net]["zone fills"][(tuple(layer[1:]), _record(fill, geometry=True))] += 1
                settings = _record(node, ("net", "net_name", "layer", "layers", "polygon",
                                          "filled_polygon", "fill_segments"))
                if len(settings) > 1:
                    other[kind][(net, settings)] += 1
                continue
            if kind in ("segment", "arc", "via"):
                layer = _child(node, "layer") or _child(node, "layers") or ["layer"]
                # Rendering uses defaults and skips incomplete records. Keep all saved fields.
                if kind == "segment":
                    raw_tracks_total += 1
                    if net:
                        raw_tracks_by_net[net] += 1
                if not net:
                    if kind == "segment":
                        net_rec = _record(_child(node, "net") or [])
                        netless_segments[net_rec][(tuple(layer[1:]), _track_key(node))] += 1
                    else:
                        other[kind][(_record(_child(node, "net") or []), _track_key(node))] += 1
                    continue
                records[net][kind + "s"][(tuple(layer[1:]), _track_key(node))] += 1
                continue
        other[kind][_record(node)] += 1

    for by_kind in records.values():
        if "segments" in by_kind:
            by_kind["segments"] = _join_segments(by_kind["segments"])
    for net_rec, segs in netless_segments.items():
        for (_layers, seg_key), count in _join_segments(segs).items():
            other["segment"][(net_rec, seg_key)] += count

    for fp, model in zip(_children(root, "footprint") + _children(root, "module"), board.footprints):
        other["footprint"][_record(fp, ("pad",))] += 1
        pads = _children(fp, "pad")
        numbers = Counter(pad[1] for pad in pads if len(pad) > 1)
        for pad in pads:
            net = _resolve_net(_child(pad, "net"), nets)
            other["pad"][(model.ref, _record(pad, ("net",)))] += 1
            if net and len(pad) > 1:
                # Duplicate pad numbers need a location to distinguish net exchanges.
                position = _record(_child(pad, "at") or [], geometry=True) if numbers[pad[1]] > 1 else ()
                records[net]["pad nets"][((model.layer,), (model.ref, pad[1], position))] += 1
    return dict(records), dict(other), (raw_tracks_total, dict(raw_tracks_by_net))


@dataclass
class DiffItem:
    net: str
    layer: str
    crop_bbox: tuple
    segs_before: int
    segs_after: int
    vias_before: int
    vias_after: int
    zones_before: int
    zones_after: int
    len_before_mm: float
    len_after_mm: float
    drc_before: Optional[int] = None
    drc_after: Optional[int] = None
    unconn_before: Optional[int] = None
    unconn_after: Optional[int] = None


def compute_board_diff(before_board, after_board, diff_nets=None, max_diffs=4,
                       before_drc=None, after_drc=None):
    """Detect changed nets and build paired identical-bounds zoom crops for Panel 3."""
    b_stats = _net_copper_stats(before_board)
    a_stats = _net_copper_stats(after_board)
    b_viol, b_unconn = _drc_counts_by_net(before_drc, before_board)
    a_viol, a_unconn = _drc_counts_by_net(after_drc, after_board)

    b_records, b_other, (b_tracks_total, b_tracks_by_net) = _comparison_records(before_board)
    a_records, a_other, (a_tracks_total, a_tracks_by_net) = _comparison_records(after_board)
    track_count_changes = {}
    for net in sorted(set(b_tracks_by_net) | set(a_tracks_by_net)):
        nb = b_tracks_by_net.get(net, 0)
        na = a_tracks_by_net.get(net, 0)
        if nb != na:
            track_count_changes[net] = {"before": nb, "after": na, "delta": na - nb}
    all_nets = sorted(
        set(b_records) | set(a_records)
        | set(b_viol.keys()) | set(a_viol.keys())
        | set(b_unconn.keys()) | set(a_unconn.keys())
        | set(diff_nets or ())
    )

    other = sorted(kind for kind in b_other.keys() | a_other.keys() if b_other.get(kind) != a_other.get(kind))
    net_changes = {}
    candidates = []
    explicit_set = set(diff_nets or ())
    for net in all_nets:
        bs = b_stats.get(net)
        as_ = a_stats.get(net)
        sb = bs["segments"] if bs else 0
        sa = as_["segments"] if as_ else 0
        vb = bs["vias"] if bs else 0
        va = as_["vias"] if as_ else 0
        zb = bs["zones"] if bs else 0
        za = as_["zones"] if as_ else 0
        lb = bs["length_mm"] if bs else 0.0
        la = as_["length_mm"] if as_ else 0.0

        before = b_records.get(net, {})
        after = a_records.get(net, {})
        changes = []
        change_mag = 0
        delta_pts = []
        layer_votes = defaultdict(int)
        for kind in sorted(before.keys() | after.keys()):
            old, new = before.get(kind, Counter()), after.get(kind, Counter())
            if old == new:
                continue
            changes.append(kind)
            for (layers, key), count in ((old - new) + (new - old)).items():
                change_mag += count
                for layer in layers:
                    layer_votes[layer] += count
                if kind != "pad nets":
                    delta_pts.extend(_changed_points(key))
        db = b_viol.get(net, 0) if before_drc else None
        da = a_viol.get(net, 0) if after_drc else None
        ub = b_unconn.get(net, 0) if before_drc else None
        ua = a_unconn.get(net, 0) if after_drc else None
        if before_drc is not None and after_drc is not None:
            drc_delta = abs((da or 0) - (db or 0)) + abs((ua or 0) - (ub or 0))
            if drc_delta:
                changes.append("DRC counts")
                change_mag += 4 * drc_delta
        if changes:
            net_changes[net] = changes
        # The crop controls do not restrict the board comparison.
        show_crop = net in explicit_set if explicit_set else bool(changes)
        if not show_crop:
            continue

        if not delta_pts:
            delta_pts.extend(_pad_pts_for_net(after_board, net) or _pad_pts_for_net(before_board, net))
            if as_:
                delta_pts.extend(as_["pts"])
            elif bs:
                delta_pts.extend(bs["pts"])
        if not delta_pts:
            bx0, by0, bx1, by1 = after_board.bbox
            delta_pts = [(bx0, by0), (bx1, by1)]

        xs = [p[0] for p in delta_pts]
        ys = [p[1] for p in delta_pts]
        min_x, max_x = min(xs), max(xs)
        min_y, max_y = min(ys), max(ys)
        cx, cy = 0.5 * (min_x + max_x), 0.5 * (min_y + max_y)
        span = max(max_x - min_x, max_y - min_y, 6.0)
        pad = max(1.8, 0.18 * span)
        # Keep a clean balanced aspect ratio around the changed region.
        half_w = max(0.5 * (max_x - min_x) + pad, 4.0)
        half_h = max(0.5 * (max_y - min_y) + pad, 3.0)
        # Clamp moderately to board bbox + 2mm margin so crops stay grounded.
        bx0, by0, bx1, by1 = after_board.bbox
        crop_bbox = (
            max(bx0 - 2.0, cx - half_w),
            max(by0 - 2.0, cy - half_h),
            min(bx1 + 2.0, cx + half_w),
            min(by1 + 2.0, cy + half_h),
        )
        if crop_bbox[2] - crop_bbox[0] < 2.0 or crop_bbox[3] - crop_bbox[1] < 2.0:
            crop_bbox = (cx - 4.0, cy - 3.0, cx + 4.0, cy + 3.0)

        if layer_votes:
            active_layer = sorted(
                layer_votes.items(),
                key=lambda kv: (-kv[1], after_board.copper_layers.index(kv[0]) if kv[0] in after_board.copper_layers else 99, kv[0]),
            )[0][0]
        else:
            active_layer = after_board.copper_layers[0] if after_board.copper_layers else "F.Cu"

        candidates.append((
            -change_mag,
            net,
            DiffItem(
                net=net,
                layer=active_layer,
                crop_bbox=crop_bbox,
                segs_before=sb,
                segs_after=sa,
                vias_before=vb,
                vias_after=va,
                zones_before=zb,
                zones_after=za,
                len_before_mm=round(lb, 2),
                len_after_mm=round(la, 2),
                drc_before=db,
                drc_after=da,
                unconn_before=ub,
                unconn_after=ua,
            ),
        ))

    if diff_nets:
        order_map = {n: i for i, n in enumerate(diff_nets)}
        candidates.sort(key=lambda item: order_map.get(item[1], 999))
    else:
        candidates.sort(key=lambda item: (item[0], item[1]))

    chosen = [item[2] for item in candidates[:max(0, int(max_diffs))]]
    totals = {
        "changed_nets": len(net_changes),
        "net_changes": net_changes,
        "other_board_data": other,
        "scope": _DIFF_SCOPE,
        "segments_before": len(before_board.segments) + len(before_board.arcs),
        "segments_after": len(after_board.segments) + len(after_board.arcs),
        "track_count_before": b_tracks_total,
        "track_count_after": a_tracks_total,
        "track_count_delta": a_tracks_total - b_tracks_total,
        "track_count_changes": track_count_changes,
        "vias_before": len(before_board.vias),
        "vias_after": len(after_board.vias),
        "zones_before": sum(len(z.polygons) for z in before_board.zones),
        "zones_after": sum(len(z.polygons) for z in after_board.zones),
    }
    return chosen, totals


# ---------------------------------------------------------------------------
# Interactive full-board dimmed-overlay diff (Item 413, Part A)
# ---------------------------------------------------------------------------

_DIFF_CATEGORIES = ("Parts", "Routing", "Board", "Other")
_PAD_SHAPE_CODE = {"rect": 0, "circle": 1, "oval": 2, "roundrect": 3}


def _r3(val):
    v = round(float(val), 3)
    return 0.0 if v == 0.0 else v


def _merge_bboxes(boxes, fallback):
    valid = [b for b in boxes if b is not None]
    if not valid:
        return [round(float(v), 3) for v in fallback]
    return [
        _r3(min(b[0] for b in valid)),
        _r3(min(b[1] for b in valid)),
        _r3(max(b[2] for b in valid)),
        _r3(max(b[3] for b in valid)),
    ]


def _pts_bbox(pts, pad=0.0):
    if not pts:
        return None
    xs = [p[0] for p in pts]
    ys = [p[1] for p in pts]
    return (min(xs) - pad, min(ys) - pad, max(xs) + pad, max(ys) + pad)


def _flat_pts(pts):
    out = []
    for x, y in pts:
        out.append(_r3(x))
        out.append(_r3(y))
    return out


def _layer_mask(layers, layer_index):
    mask = 0
    for lname in layers:
        idx = layer_index.get(lname)
        if idx is not None and idx < 30:
            mask |= (1 << idx)
    return mask


def _extract_fp_details(board):
    """Extract footprint metadata, pad records, and bounding boxes from `board._root`."""
    root, nets = board._root, board.nets
    fps = []
    nodes = _children(root, "footprint") + _children(root, "module")
    for idx, fp in enumerate(nodes):
        lib = str(fp[1]) if len(fp) >= 2 and not isinstance(fp[1], list) else ""
        layer_n = _child(fp, "layer")
        layer = str(layer_n[1]) if (layer_n and len(layer_n) > 1) else "F.Cu"
        at_n = _child(fp, "at")
        fx = _float(at_n[1], 0.0) if (at_n and len(at_n) > 2) else 0.0
        fy = _float(at_n[2], 0.0) if (at_n and len(at_n) > 2) else 0.0
        frot = _float(at_n[3], 0.0) if (at_n and len(at_n) > 3) else 0.0
        fx_nm = ns._mm_to_nm(at_n[1]) if (at_n and len(at_n) > 2) else 0
        fy_nm = ns._mm_to_nm(at_n[2]) if (at_n and len(at_n) > 2) else 0

        ref, value = "", ""
        for prop in _children(fp, "property"):
            if len(prop) >= 3:
                if prop[1] == "Reference" and not ref:
                    ref = str(prop[2])
                elif prop[1] == "Value" and not value:
                    value = str(prop[2])
        for fpt in _children(fp, "fp_text"):
            if len(fpt) >= 3:
                if fpt[1] == "reference" and not ref:
                    ref = str(fpt[2])
                elif fpt[1] == "value" and not value:
                    value = str(fpt[2])

        pad_nodes = _children(fp, "pad")
        pad_recs = Counter()
        pad_items = []
        pts = [(fx, fy)]
        for pad_n in pad_nodes:
            if len(pad_n) < 4:
                continue
            pnum = str(pad_n[1])
            ptype = str(pad_n[2])
            pshape = str(pad_n[3])
            wx, wy, prot = _pad_pose(pad_n, fx, fy, frot)
            sz_n = _child(pad_n, "size")
            sx = _float(sz_n[1], 0.8) if (sz_n and len(sz_n) > 2) else 0.8
            sy = _float(sz_n[2], sx) if (sz_n and len(sz_n) > 2) else sx
            pl_n = _child(pad_n, "layers")
            cu_layers = _expand_layers(pl_n[1:] if pl_n else (), board.copper_layers)
            if not cu_layers and ptype in ("thru_hole", "np_thru_hole"):
                cu_layers = list(board.copper_layers)
            pnet = _resolve_net(_child(pad_n, "net"), nets)
            pad_key = _record(pad_n, ("net",), geometry=True)
            pad_recs[pad_key] += 1
            pad_items.append({
                "num": pnum,
                "shape": pshape,
                "x": wx,
                "y": wy,
                "sx": sx,
                "sy": sy,
                "rot": prot,
                "layers": cu_layers or [layer],
                "net": pnet,
                "key": pad_key,
            })
            hw, hh = 0.5 * max(sx, 0.4), 0.5 * max(sy, 0.4)
            pts.extend([(wx - hw, wy - hh), (wx + hw, wy + hh)])

        extra_sig = _record(fp, ("pad", "at", "layer", "property", "fp_text"), geometry=True)
        bbox = _pts_bbox(pts, pad=0.4) or (fx - 0.8, fy - 0.8, fx + 0.8, fy + 0.8)
        fps.append({
            "idx": idx,
            "ref": ref,
            "value": value,
            "lib": lib,
            "layer": layer,
            "x": fx,
            "y": fy,
            "x_nm": fx_nm,
            "y_nm": fy_nm,
            "rot": frot,
            "rot_norm": round(frot % 360.0, 4) % 360.0,
            "bbox": bbox,
            "pad_recs": pad_recs,
            "pads": pad_items,
            "extra_sig": extra_sig,
        })
    return fps


def _extract_edge_records(board):
    """Extract top-level Edge.Cuts graphic items as `(key, paths, circles, bbox)` tuples."""
    root = board._root
    out = []
    for head in OUTLINE_HEADS:
        for item in _children(root, "gr_" + head):
            paths, circles = _parse_edge_item(item)
            if not paths and not circles:
                continue
            pts = [p for path in paths for p in path]
            for cx, cy, r in circles:
                pts.extend([(cx - r, cy - r), (cx + r, cy + r)])
            out.append((
                _record(item, geometry=True),
                paths,
                circles,
                _pts_bbox(pts, pad=0.2) or board.bbox,
            ))
    return out


def _extract_other_graphics(board):
    """Extract non-Edge.Cuts top-level graphic items (`gr_*`) with simple polyline geometry."""
    root = board._root
    out = []
    for node in root[1:]:
        if not isinstance(node, list) or not node:
            continue
        kind = str(node[0])
        if not kind.startswith("gr_"):
            continue
        lay_n = _child(node, "layer")
        layer = str(lay_n[1]) if (lay_n and len(lay_n) > 1) else ""
        if layer == "Edge.Cuts":
            continue
        pts = []
        s_n, e_n = _child(node, "start"), _child(node, "end")
        if s_n and e_n and len(s_n) >= 3 and len(e_n) >= 3:
            pts = [(_float(s_n[1]), _float(s_n[2])), (_float(e_n[1]), _float(e_n[2]))]
        elif _child(node, "pts"):
            pts = _extract_pts(_child(node, "pts"))
        else:
            at_n = _child(node, "at")
            if at_n and len(at_n) >= 3:
                pts = [(_float(at_n[1]), _float(at_n[2]))]
        bbox = _pts_bbox(pts, pad=0.4) or board.bbox
        out.append((kind, layer, _record(node, geometry=True), pts, bbox))
    return out


def _extract_stackup_and_setup(board):
    """Split `(setup ...)` into stackup/layers records (`Board`) and non-stackup setup (`Other`)."""
    root = board._root
    setup_n = _child(root, "setup")
    stackup_n = _child(setup_n, "stackup") if setup_n else None
    general_n = _child(root, "general")
    layers_n = _child(root, "layers")
    stackup_key = (
        _record(stackup_n, geometry=True) if stackup_n else (),
        _record(general_n, geometry=True) if general_n else (),
        _record(layers_n, geometry=True) if layers_n else (),
    )
    setup_other_key = _record(setup_n, ("stackup",), geometry=True) if setup_n else ()
    return stackup_key, setup_other_key


def _extract_raw_segments(board):
    root, nets = board._root, board.nets
    out = []
    for node in _children(root, "segment"):
        s_n, e_n = _child(node, "start"), _child(node, "end")
        w_n, l_n = _child(node, "width"), _child(node, "layer")
        if not (s_n and e_n and l_n and len(s_n) >= 3 and len(e_n) >= 3 and len(l_n) >= 2):
            continue
        x1, y1 = _float(s_n[1]), _float(s_n[2])
        x2, y2 = _float(e_n[1]), _float(e_n[2])
        w = _float(w_n[1], 0.2) if (w_n and len(w_n) > 1) else 0.2
        layer = str(l_n[1])
        net = _resolve_net(_child(node, "net"), nets)
        key = (net, layer, _track_key(node))
        out.append((key, (net, layer, x1, y1, x2, y2, w)))
    return out


def _extract_raw_arcs(board):
    root, nets = board._root, board.nets
    out = []
    for node in _children(root, "arc"):
        s_n, m_n, e_n = _child(node, "start"), _child(node, "mid"), _child(node, "end")
        w_n, l_n = _child(node, "width"), _child(node, "layer")
        if not (s_n and m_n and e_n and l_n and len(s_n) >= 3 and len(m_n) >= 3 and len(e_n) >= 3 and len(l_n) >= 2):
            continue
        pts = _tessellate_arc_3pt(
            (_float(s_n[1]), _float(s_n[2])),
            (_float(m_n[1]), _float(m_n[2])),
            (_float(e_n[1]), _float(e_n[2])),
        )
        w = _float(w_n[1], 0.2) if (w_n and len(w_n) > 1) else 0.2
        layer = str(l_n[1])
        net = _resolve_net(_child(node, "net"), nets)
        key = (net, layer, _track_key(node))
        out.append((key, (net, layer, w, pts)))
    return out


def _extract_raw_vias(board):
    root, nets = board._root, board.nets
    out = []
    for node in _children(root, "via"):
        at_n = _child(node, "at")
        if not at_n or len(at_n) < 3:
            continue
        vx, vy = _float(at_n[1]), _float(at_n[2])
        sz_n, dr_n, l_n = _child(node, "size"), _child(node, "drill"), _child(node, "layers")
        size = _float(sz_n[1], 0.6) if (sz_n and len(sz_n) > 1) else 0.6
        drill = _float(dr_n[1], 0.3) if (dr_n and len(dr_n) > 1) else 0.3
        vlayers = _expand_via_layers(l_n[1:] if l_n else (), board.copper_layers)
        net = _resolve_net(_child(node, "net"), nets)
        key = (net, tuple(vlayers), _track_key(node))
        out.append((key, (net, vlayers, vx, vy, size, drill)))
    return out


def _extract_raw_zones(board):
    """Extract zone outlines, zone fills, and zone settings separately for exact diffing."""
    root, nets = board._root, board.nets
    outlines, fills, settings = [], [], []
    for z_n in _children(root, "zone"):
        if _child(z_n, "keepout") is not None:
            continue
        zn_n = _child(z_n, "net_name")
        net = (str(zn_n[1]).strip() if (zn_n and len(zn_n) > 1) else "") or _resolve_net(_child(z_n, "net"), nets)
        l_n = _child(z_n, "layers") or _child(z_n, "layer") or ["layer"]
        zlayers = _expand_layers(l_n[1:], board.copper_layers) or [board.copper_layers[0]]
        poly_nodes = _children(z_n, "polygon")
        rings = _zone_rings(poly_nodes)
        outline_key = (net, tuple(l_n[1:]), tuple(_record(p, geometry=True) for p in poly_nodes))
        outlines.append((outline_key, (net, zlayers, rings)))

        for fp_n in _children(z_n, "filled_polygon") + _children(z_n, "fill_segments"):
            fl_n = _child(fp_n, "layer") or l_n
            flayer = str(fl_n[1]) if len(fl_n) > 1 else zlayers[0]
            fpts = _extract_pts(_child(fp_n, "pts"))
            fill_key = (net, flayer, _record(fp_n, geometry=True))
            fills.append((fill_key, (net, flayer, fpts)))

        set_rec = _record(z_n, ("net", "net_name", "layer", "layers", "polygon",
                                "filled_polygon", "fill_segments"), geometry=True)
        if len(set_rec) > 1:
            settings.append(((net, set_rec), (net, zlayers[0], rings)))
    return outlines, fills, settings


def _multiset_partition(before_items, after_items):
    """Partition `(key, payload)` lists into `(unchanged, removed, added)` preserving multiplicity."""
    b_map = defaultdict(list)
    a_map = defaultdict(list)
    for k, payload in before_items:
        b_map[k].append(payload)
    for k, payload in after_items:
        a_map[k].append(payload)
    unchanged, removed, added = [], [], []
    for k in sorted(b_map.keys() | a_map.keys(), key=repr):
        bl = b_map.get(k, [])
        al = a_map.get(k, [])
        common = min(len(bl), len(al))
        unchanged.extend(al[:common])
        removed.extend(bl[common:])
        added.extend(al[common:])
    return unchanged, removed, added


def compute_interactive_diff(before_board, after_board, *, before_drc=None, after_drc=None):
    """Build deterministic full-board Canvas geometry and categorized change rows for Item 413."""
    layers = list(after_board.copper_layers)
    for lay in before_board.copper_layers:
        if lay not in layers:
            layers.append(lay)
    layer_index = {name: i for i, name in enumerate(layers)}
    edge_layer_idx = len(layers)
    bbox = _merge_bboxes([before_board.bbox, after_board.bbox], after_board.bbox)

    changes = []
    segs_out = []
    arcs_out = []
    vias_out = []
    pads_out = []
    zones_out = []
    parts_out = []
    graphics_out = []
    outline_paths_out = []
    outline_circles_out = []

    def add_change(cat, ctype, status, title, detail, layer, box):
        cid = len(changes)
        changes.append({
            "id": cid,
            "cat": cat,
            "type": ctype,
            "status": status,
            "title": _sanitize_text(title),
            "detail": _sanitize_text(detail),
            "layer": layer or (layers[0] if layers else "F.Cu"),
            "bbox": [round(float(v), 3) for v in (box or bbox)],
        })
        return cid

    # --- 1. Parts (Footprints + Pads) ---
    b_fps = _extract_fp_details(before_board)
    a_fps = _extract_fp_details(after_board)

    b_by_ref = defaultdict(list)
    a_by_ref = defaultdict(list)
    for fp in b_fps:
        b_by_ref[fp["ref"]].append(fp)
    for fp in a_fps:
        a_by_ref[fp["ref"]].append(fp)

    matched_pairs = []
    unmatched_b = []
    unmatched_a = []
    for ref in sorted(b_by_ref.keys() | a_by_ref.keys()):
        bl = b_by_ref.get(ref, [])
        al = a_by_ref.get(ref, [])
        if ref and len(bl) == 1 and len(al) == 1:
            matched_pairs.append((bl[0], al[0]))
        else:
            # Pair duplicates by exact position when possible.
            used_a = set()
            for bf in bl:
                hit = next(
                    (j for j, af in enumerate(al) if j not in used_a and bf["x_nm"] == af["x_nm"] and bf["y_nm"] == af["y_nm"]),
                    None,
                )
                if hit is not None:
                    used_a.add(hit)
                    matched_pairs.append((bf, al[hit]))
                else:
                    unmatched_b.append(bf)
            for j, af in enumerate(al):
                if j not in used_a:
                    unmatched_a.append(af)

    # Detect renamed footprints by exact (x_nm, y_nm, layer, lib) then (x_nm, y_nm, layer).
    still_b = []
    used_ua = set()
    for bf in unmatched_b:
        cands = [
            j for j, af in enumerate(unmatched_a)
            if j not in used_ua and bf["x_nm"] == af["x_nm"] and bf["y_nm"] == af["y_nm"]
            and bf["layer"] == af["layer"] and bf["lib"] == af["lib"]
        ]
        if len(cands) != 1:
            cands = [
                j for j, af in enumerate(unmatched_a)
                if j not in used_ua and bf["x_nm"] == af["x_nm"] and bf["y_nm"] == af["y_nm"]
                and bf["layer"] == af["layer"]
            ]
        if len(cands) == 1:
            used_ua.add(cands[0])
            matched_pairs.append((bf, unmatched_a[cands[0]]))
        else:
            still_b.append(bf)
    still_a = [af for j, af in enumerate(unmatched_a) if j not in used_ua]

    def emit_pad(p, status, cid):
        lmask = _layer_mask(p["layers"], layer_index)
        if lmask == 0:
            lmask = 1
        pads_out.append([
            _r3(p["x"]), _r3(p["y"]), _r3(p["sx"]), _r3(p["sy"]),
            _r3(p["rot"]), _PAD_SHAPE_CODE.get(p["shape"], 0), lmask, status, cid,
        ])

    for bf in sorted(still_b, key=lambda x: (x["ref"], x["x_nm"], x["y_nm"])):
        cid = add_change(
            "Parts", "removed", "removed",
            f"Removed {bf['ref'] or 'footprint'}",
            f"{bf['value'] or '-'} ({bf['lib'] or 'footprint'}) on {bf['layer']} at ({_fmt(bf['x'], 2)}, {_fmt(bf['y'], 2)}) mm",
            bf["layer"], bf["bbox"],
        )
        parts_out.append([_r3(bf["bbox"][0]), _r3(bf["bbox"][1]), _r3(bf["bbox"][2]), _r3(bf["bbox"][3]),
                          layer_index.get(bf["layer"], 0), 1, cid, bf["ref"]])
        for p in bf["pads"]:
            emit_pad(p, 1, cid)

    for af in sorted(still_a, key=lambda x: (x["ref"], x["x_nm"], x["y_nm"])):
        cid = add_change(
            "Parts", "added", "added",
            f"Added {af['ref'] or 'footprint'}",
            f"{af['value'] or '-'} ({af['lib'] or 'footprint'}) on {af['layer']} at ({_fmt(af['x'], 2)}, {_fmt(af['y'], 2)}) mm",
            af["layer"], af["bbox"],
        )
        parts_out.append([_r3(af["bbox"][0]), _r3(af["bbox"][1]), _r3(af["bbox"][2]), _r3(af["bbox"][3]),
                          layer_index.get(af["layer"], 0), 2, cid, af["ref"]])
        for p in af["pads"]:
            emit_pad(p, 2, cid)

    for bf, af in sorted(matched_pairs, key=lambda pair: (pair[1]["ref"] or pair[0]["ref"], pair[1]["x_nm"], pair[1]["y_nm"])):
        ref_lbl = af["ref"] or bf["ref"] or "footprint"
        pair_box = _merge_bboxes([bf["bbox"], af["bbox"]], af["bbox"])
        part_cids = []
        if bf["ref"] != af["ref"]:
            part_cids.append(add_change(
                "Parts", "renamed", "modified",
                f"Renamed {bf['ref']} -> {af['ref']}",
                f"Reference changed on {af['layer']} at ({_fmt(af['x'], 2)}, {_fmt(af['y'], 2)}) mm",
                af["layer"], pair_box,
            ))
        if (bf["x_nm"], bf["y_nm"]) != (af["x_nm"], af["y_nm"]):
            part_cids.append(add_change(
                "Parts", "moved", "modified",
                f"Moved {ref_lbl}",
                f"({_fmt(bf['x'], 2)}, {_fmt(bf['y'], 2)}) -> ({_fmt(af['x'], 2)}, {_fmt(af['y'], 2)}) mm on {af['layer']}",
                af["layer"], pair_box,
            ))
        if bf["rot_norm"] != af["rot_norm"]:
            part_cids.append(add_change(
                "Parts", "rotated", "modified",
                f"Rotated {ref_lbl}",
                f"{_fmt(bf['rot'], 1)} deg -> {_fmt(af['rot'], 1)} deg on {af['layer']}",
                af["layer"], pair_box,
            ))
        if bf["layer"] != af["layer"]:
            part_cids.append(add_change(
                "Parts", "flipped", "modified",
                f"Flipped {ref_lbl}",
                f"{bf['layer']} -> {af['layer']} at ({_fmt(af['x'], 2)}, {_fmt(af['y'], 2)}) mm",
                af["layer"], pair_box,
            ))
        if bf["value"] != af["value"]:
            part_cids.append(add_change(
                "Parts", "value", "modified",
                f"Value changed on {ref_lbl}",
                f"{bf['value'] or '-'} -> {af['value'] or '-'}",
                af["layer"], pair_box,
            ))
        if bf["lib"] != af["lib"]:
            part_cids.append(add_change(
                "Parts", "footprint", "modified",
                f"Footprint changed on {ref_lbl}",
                f"{bf['lib'] or '-'} -> {af['lib'] or '-'}",
                af["layer"], pair_box,
            ))
        if bf["extra_sig"] != af["extra_sig"]:
            part_cids.append(add_change(
                "Parts", "footprint", "modified",
                f"Footprint details changed on {ref_lbl}",
                f"Footprint graphics or attributes differ on {af['layer']}",
                af["layer"], pair_box,
            ))
        if bf["pad_recs"] != af["pad_recs"]:
            part_cids.append(add_change(
                "Parts", "pad", "modified",
                f"Pad geometry changed on {ref_lbl}",
                f"Pad size, position, or attributes differ on {af['layer']}",
                af["layer"], pair_box,
            ))

        # Check pad net reassignments separately (reported under Routing -> pad_nets).
        b_pad_nets = Counter((p["num"], round(p["x"], 4), round(p["y"], 4), p["net"]) for p in bf["pads"])
        a_pad_nets = Counter((p["num"], round(p["x"], 4), round(p["y"], 4), p["net"]) for p in af["pads"])
        net_changed_pads = set()
        if b_pad_nets != a_pad_nets and bf["pad_recs"] == af["pad_recs"] and (bf["x_nm"], bf["y_nm"]) == (af["x_nm"], af["y_nm"]) and bf["rot_norm"] == af["rot_norm"] and bf["layer"] == af["layer"]:
            b_by_num = {(p["num"], round(p["x"], 4), round(p["y"], 4)): p for p in bf["pads"]}
            a_by_num = {(p["num"], round(p["x"], 4), round(p["y"], 4)): p for p in af["pads"]}
            for pk in sorted(b_by_num.keys() & a_by_num.keys()):
                bp, ap = b_by_num[pk], a_by_num[pk]
                if bp["net"] != ap["net"]:
                    pbox = (ap["x"] - max(ap["sx"], 1.0), ap["y"] - max(ap["sy"], 1.0),
                            ap["x"] + max(ap["sx"], 1.0), ap["y"] + max(ap["sy"], 1.0))
                    pcid = add_change(
                        "Routing", "pad_nets", "modified",
                        f"Pad net changed on {ref_lbl}-{ap['num']}",
                        f"{bp['net'] or 'unconnected'} -> {ap['net'] or 'unconnected'}",
                        ap["layers"][0] if ap["layers"] else af["layer"],
                        pbox,
                    )
                    net_changed_pads.add(pk)
                    emit_pad(bp, 1, pcid)
                    emit_pad(ap, 2, pcid)

        if part_cids:
            primary_cid = part_cids[0]
            parts_out.append([_r3(bf["bbox"][0]), _r3(bf["bbox"][1]), _r3(bf["bbox"][2]), _r3(bf["bbox"][3]),
                              layer_index.get(bf["layer"], 0), 1, primary_cid, bf["ref"]])
            parts_out.append([_r3(af["bbox"][0]), _r3(af["bbox"][1]), _r3(af["bbox"][2]), _r3(af["bbox"][3]),
                              layer_index.get(af["layer"], 0), 2, primary_cid, af["ref"]])
            if (bf["x_nm"], bf["y_nm"]) != (af["x_nm"], af["y_nm"]) or bf["rot_norm"] != af["rot_norm"] or bf["layer"] != af["layer"] or bf["pad_recs"] != af["pad_recs"]:
                for p in bf["pads"]:
                    emit_pad(p, 1, primary_cid)
                for p in af["pads"]:
                    emit_pad(p, 2, primary_cid)
            else:
                for p in af["pads"]:
                    pk = (p["num"], round(p["x"], 4), round(p["y"], 4))
                    if pk not in net_changed_pads:
                        emit_pad(p, 0, -1)
        else:
            for p in af["pads"]:
                pk = (p["num"], round(p["x"], 4), round(p["y"], 4))
                if pk not in net_changed_pads:
                    emit_pad(p, 0, -1)

    # --- 2. Routing (Tracks, Arcs, Vias, Zones, Fills, Zone Settings) ---
    seg_u, seg_r, seg_a = _multiset_partition(_extract_raw_segments(before_board), _extract_raw_segments(after_board))
    arc_u, arc_r, arc_a = _multiset_partition(_extract_raw_arcs(before_board), _extract_raw_arcs(after_board))
    via_u, via_r, via_a = _multiset_partition(_extract_raw_vias(before_board), _extract_raw_vias(after_board))
    b_zo, b_zf, b_zs = _extract_raw_zones(before_board)
    a_zo, a_zf, a_zs = _extract_raw_zones(after_board)
    zo_u, zo_r, zo_a = _multiset_partition(b_zo, a_zo)
    zf_u, zf_r, zf_a = _multiset_partition(b_zf, a_zf)
    _, zs_r, zs_a = _multiset_partition(b_zs, a_zs)

    # Compact grouping when total routing deltas are very large (keeps DOM snappy on video/coldfire).
    total_routing_deltas = len(seg_r) + len(seg_a) + len(arc_r) + len(arc_a) + len(via_r) + len(via_a)
    group_routing = total_routing_deltas > 250

    for net, layer, x1, y1, x2, y2, w in seg_u:
        segs_out.append([layer_index.get(layer, 0), _r3(x1), _r3(y1), _r3(x2), _r3(y2), _r3(w), 0, -1])

    if group_routing:
        for status_code, status_lbl, items in ((1, "removed", seg_r), (2, "added", seg_a)):
            by_nl = defaultdict(list)
            for item in items:
                by_nl[(item[0], item[1])].append(item)
            for (net, layer), grp in sorted(by_nl.items()):
                pts = []
                for _, _, x1, y1, x2, y2, _ in grp:
                    pts.extend([(x1, y1), (x2, y2)])
                cid = add_change(
                    "Routing", "tracks", status_lbl,
                    f"{status_lbl.title()} {len(grp)} track(s) on {net or 'no-net'}",
                    f"{len(grp)} track segments {status_lbl} on {layer}",
                    layer, _pts_bbox(pts, pad=0.5),
                )
                li = layer_index.get(layer, 0)
                for _, _, x1, y1, x2, y2, w in grp:
                    segs_out.append([li, _r3(x1), _r3(y1), _r3(x2), _r3(y2), _r3(w), status_code, cid])
    else:
        for status_code, status_lbl, items in ((1, "removed", seg_r), (2, "added", seg_a)):
            for net, layer, x1, y1, x2, y2, w in sorted(items):
                cid = add_change(
                    "Routing", "tracks", status_lbl,
                    f"{status_lbl.title()} track on {net or 'no-net'}",
                    f"{layer}, width {_fmt(w, 3)} mm, ({_fmt(x1, 2)}, {_fmt(y1, 2)}) to ({_fmt(x2, 2)}, {_fmt(y2, 2)}) mm",
                    layer, (min(x1, x2) - 0.5, min(y1, y2) - 0.5, max(x1, x2) + 0.5, max(y1, y2) + 0.5),
                )
                segs_out.append([layer_index.get(layer, 0), _r3(x1), _r3(y1), _r3(x2), _r3(y2), _r3(w), status_code, cid])

    for net, layer, w, pts in arc_u:
        arcs_out.append([layer_index.get(layer, 0), _r3(w), 0, -1, _flat_pts(pts)])
    if group_routing:
        for status_code, status_lbl, items in ((1, "removed", arc_r), (2, "added", arc_a)):
            by_nl = defaultdict(list)
            for item in items:
                by_nl[(item[0], item[1])].append(item)
            for (net, layer), grp in sorted(by_nl.items()):
                pts = [p for _, _, _, apts in grp for p in apts]
                cid = add_change(
                    "Routing", "arcs", status_lbl,
                    f"{status_lbl.title()} {len(grp)} arc(s) on {net or 'no-net'}",
                    f"{len(grp)} copper arcs {status_lbl} on {layer}",
                    layer, _pts_bbox(pts, pad=0.5),
                )
                li = layer_index.get(layer, 0)
                for _, _, w, apts in grp:
                    arcs_out.append([li, _r3(w), status_code, cid, _flat_pts(apts)])
    else:
        for status_code, status_lbl, items in ((1, "removed", arc_r), (2, "added", arc_a)):
            for net, layer, w, pts in sorted(items, key=lambda it: (it[0], it[1], it[2], it[3][0] if it[3] else (0, 0))):
                cid = add_change(
                    "Routing", "arcs", status_lbl,
                    f"{status_lbl.title()} arc on {net or 'no-net'}",
                    f"{layer}, width {_fmt(w, 3)} mm",
                    layer, _pts_bbox(pts, pad=0.5),
                )
                arcs_out.append([layer_index.get(layer, 0), _r3(w), status_code, cid, _flat_pts(pts)])

    for net, vlayers, vx, vy, size, drill in via_u:
        vias_out.append([_r3(vx), _r3(vy), _r3(size), _r3(drill), _layer_mask(vlayers, layer_index) or 1, 0, -1])
    if group_routing:
        for status_code, status_lbl, items in ((1, "removed", via_r), (2, "added", via_a)):
            by_net = defaultdict(list)
            for item in items:
                by_net[(item[0], tuple(item[1]))].append(item)
            for (net, vlayers), grp in sorted(by_net.items()):
                pts = [(v[2], v[3]) for v in grp]
                lspan = "-".join(vlayers) if vlayers else (layers[0] if layers else "F.Cu")
                cid = add_change(
                    "Routing", "vias", status_lbl,
                    f"{status_lbl.title()} {len(grp)} via(s) on {net or 'no-net'}",
                    f"{len(grp)} vias {status_lbl} ({lspan})",
                    vlayers[0] if vlayers else (layers[0] if layers else "F.Cu"),
                    _pts_bbox(pts, pad=0.8),
                )
                lmask = _layer_mask(vlayers, layer_index) or 1
                for _, _, vx, vy, size, drill in grp:
                    vias_out.append([_r3(vx), _r3(vy), _r3(size), _r3(drill), lmask, status_code, cid])
    else:
        for status_code, status_lbl, items in ((1, "removed", via_r), (2, "added", via_a)):
            for net, vlayers, vx, vy, size, drill in sorted(items, key=lambda it: (it[0], it[2], it[3], it[4])):
                lspan = "-".join(vlayers) if vlayers else (layers[0] if layers else "F.Cu")
                cid = add_change(
                    "Routing", "vias", status_lbl,
                    f"{status_lbl.title()} via on {net or 'no-net'}",
                    f"({lspan}) at ({_fmt(vx, 2)}, {_fmt(vy, 2)}) mm, size {_fmt(size, 2)} mm",
                    vlayers[0] if vlayers else (layers[0] if layers else "F.Cu"),
                    (vx - max(size, 0.8), vy - max(size, 0.8), vx + max(size, 0.8), vy + max(size, 0.8)),
                )
                vias_out.append([_r3(vx), _r3(vy), _r3(size), _r3(drill), _layer_mask(vlayers, layer_index) or 1, status_code, cid])

    # Zone fills & outlines
    for net, flayer, fpts in zf_u:
        if len(fpts) >= 3:
            zones_out.append([layer_index.get(flayer, 0), 0, -1, 1, _flat_pts(fpts)])
    for status_code, status_lbl, items in ((1, "removed", zf_r), (2, "added", zf_a)):
        for net, flayer, fpts in sorted(items, key=lambda it: (it[0], it[1], len(it[2]))):
            cid = add_change(
                "Routing", "fills", status_lbl,
                f"{status_lbl.title()} zone fill on {net or 'no-net'}",
                f"Saved copper fill {status_lbl} on {flayer}",
                flayer, _pts_bbox(fpts, pad=0.5),
            )
            if len(fpts) >= 3:
                zones_out.append([layer_index.get(flayer, 0), status_code, cid, 1, _flat_pts(fpts)])

    for status_code, status_lbl, items in ((1, "removed", zo_r), (2, "added", zo_a)):
        for net, zlayers, rings in sorted(items, key=lambda it: (it[0], tuple(it[1]), len(it[2]))):
            flayer = zlayers[0] if zlayers else (layers[0] if layers else "F.Cu")
            cid = add_change(
                "Routing", "zones", status_lbl,
                f"{status_lbl.title()} zone outline on {net or 'no-net'}",
                f"Zone boundary {status_lbl} on {', '.join(zlayers)}",
                flayer, _pts_bbox([pt for ring in rings for pt in ring], pad=0.5),
            )
            for ring in rings:
                if len(ring) >= 3:
                    zones_out.append([layer_index.get(flayer, 0), status_code, cid, 0, _flat_pts(ring)])

    if zs_r or zs_a:
        by_net_zs = defaultdict(list)
        for net, flayer, rings in zs_r + zs_a:
            by_net_zs[(net, flayer)].extend(rings)
        for (net, flayer), opt_list in sorted(by_net_zs.items()):
            pts = [p for opts in opt_list for p in opts]
            cid = add_change(
                "Routing", "zone_settings", "modified",
                f"Zone settings changed on {net or 'no-net'}",
                f"Zone clearance or fill rules differ on {flayer}",
                flayer, _pts_bbox(pts, pad=0.5),
            )
            for opts in opt_list:
                if len(opts) >= 3:
                    zones_out.append([layer_index.get(flayer, 0), 2, cid, 0, _flat_pts(opts)])

    # --- 3. Board (Outline + Stackup) ---
    b_edges = [(k, (ps, cs, bx)) for k, ps, cs, bx in _extract_edge_records(before_board)]
    a_edges = [(k, (ps, cs, bx)) for k, ps, cs, bx in _extract_edge_records(after_board)]
    edge_u, edge_r, edge_a = _multiset_partition(b_edges, a_edges)
    for ps, cs, _ in edge_u:
        for path in ps:
            if len(path) >= 2:
                outline_paths_out.append([0, -1, _flat_pts(path)])
        for cx, cy, r in cs:
            outline_circles_out.append([_r3(cx), _r3(cy), _r3(r), 0, -1])
    for status_code, status_lbl, items in ((1, "removed", edge_r), (2, "added", edge_a)):
        for ps, cs, bx in items:
            cid = add_change(
                "Board", "outline", status_lbl,
                f"{status_lbl.title()} board outline edge",
                "Edge.Cuts outline geometry differs",
                "Edge.Cuts", bx,
            )
            for path in ps:
                if len(path) >= 2:
                    outline_paths_out.append([status_code, cid, _flat_pts(path)])
            for cx, cy, r in cs:
                outline_circles_out.append([_r3(cx), _r3(cy), _r3(r), status_code, cid])

    b_stack, b_setup_other = _extract_stackup_and_setup(before_board)
    a_stack, a_setup_other = _extract_stackup_and_setup(after_board)
    if b_stack != a_stack:
        add_change(
            "Board", "stackup", "modified",
            "Board stackup or layer table changed",
            "Stackup thickness, layers, or dielectric properties differ",
            layers[0] if layers else "F.Cu", bbox,
        )

    # --- 4. Other (Non-Edge graphics, non-stackup setup, other top-level records, DRC counts) ---
    if b_setup_other != a_setup_other:
        add_change(
            "Other", "setup", "modified",
            "Board setup rules changed",
            "Non-stackup setup fields differ (such as mask or paste clearance)",
            layers[0] if layers else "F.Cu", bbox,
        )

    b_gr = [((kind, lay, rec), (kind, lay, pts, bx)) for kind, lay, rec, pts, bx in _extract_other_graphics(before_board)]
    a_gr = [((kind, lay, rec), (kind, lay, pts, bx)) for kind, lay, rec, pts, bx in _extract_other_graphics(after_board)]
    _, gr_r, gr_a = _multiset_partition(b_gr, a_gr)
    for status_code, status_lbl, items in ((1, "removed", gr_r), (2, "added", gr_a)):
        for kind, lay, pts, bx in sorted(items, key=lambda it: (it[0], it[1], it[3])):
            cid = add_change(
                "Other", "graphics", status_lbl,
                f"{status_lbl.title()} {kind} on {lay or 'board'}",
                f"Top-level graphic item {status_lbl}",
                lay or (layers[0] if layers else "F.Cu"), bx,
            )
            if len(pts) >= 2:
                li = layer_index.get(lay, edge_layer_idx)
                graphics_out.append([li, status_code, cid, _flat_pts(pts)])

    # Catch any remaining top-level non-handled records (such as title_block, property, group).
    handled_heads = {
        "uuid", "tstamp", "tstamps", "footprint", "module", "segment", "arc", "via", "zone",
        "setup", "general", "layers", "net", "gr_line", "gr_arc", "gr_rect", "gr_poly",
        "gr_circle", "gr_curve", "gr_text", "gr_text_box", "gr_bbox", "dimension", "target",
    }
    b_misc = defaultdict(Counter)
    a_misc = defaultdict(Counter)
    for node in before_board._root[1:]:
        if isinstance(node, list) and node and str(node[0]) not in handled_heads:
            b_misc[str(node[0])][_record(node)] += 1
    for node in after_board._root[1:]:
        if isinstance(node, list) and node and str(node[0]) not in handled_heads:
            a_misc[str(node[0])][_record(node)] += 1
    for kind in sorted(b_misc.keys() | a_misc.keys()):
        if b_misc.get(kind) != a_misc.get(kind):
            add_change(
                "Other", kind, "modified",
                f"Board {kind} record changed",
                f"Top-level {kind} record differs between revisions",
                layers[0] if layers else "F.Cu", bbox,
            )

    if before_drc is not None and after_drc is not None:
        b_v, b_u = _drc_counts_by_net(before_drc, before_board)
        a_v, a_u = _drc_counts_by_net(after_drc, after_board)
        for net in sorted(set(b_v) | set(a_v) | set(b_u) | set(a_u)):
            dv = a_v.get(net, 0) - b_v.get(net, 0)
            du = a_u.get(net, 0) - b_u.get(net, 0)
            if dv or du:
                ppts = _pad_pts_for_net(after_board, net) or _pad_pts_for_net(before_board, net)
                add_change(
                    "Other", "drc", "modified",
                    f"DRC count changed on {net}",
                    f"Violations {b_v.get(net, 0)} -> {a_v.get(net, 0)}, Unconnected {b_u.get(net, 0)} -> {a_u.get(net, 0)}",
                    layers[0] if layers else "F.Cu",
                    _pts_bbox(ppts, pad=2.0) or bbox,
                )

    cat_counts = {cat: 0 for cat in _DIFF_CATEGORIES}
    for ch in changes:
        cat_counts[ch["cat"]] = cat_counts.get(ch["cat"], 0) + 1

    return {
        "before_board": before_board.board_name,
        "after_board": after_board.board_name,
        "bbox": bbox,
        "layers": layers,
        "edge_layer_idx": edge_layer_idx,
        "category_counts": cat_counts,
        "changes": changes,
        "outline_paths": outline_paths_out,
        "outline_circles": outline_circles_out,
        "segs": segs_out,
        "arcs": arcs_out,
        "vias": vias_out,
        "pads": pads_out,
        "zones": zones_out,
        "parts": parts_out,
        "graphics": graphics_out,
    }


_INTERACTIVE_DIFF_CSS = """\
.idiff-wrap {
  display: grid;
  grid-template-columns: minmax(0, 1fr) 340px;
  gap: 14px;
  align-items: stretch;
}
.idiff-stage {
  display: flex;
  flex-direction: column;
  gap: 8px;
  min-width: 0;
}
.idiff-toolbar {
  display: flex;
  flex-wrap: wrap;
  align-items: center;
  gap: 8px 10px;
  padding: 8px 10px;
  background: var(--bg);
  border: 1px solid var(--border);
  border-radius: 8px;
  font-size: 12px;
}
.idiff-seg {
  display: inline-flex;
  border: 1px solid var(--border);
  border-radius: 6px;
  overflow: hidden;
  background: var(--card);
}
.idiff-seg button {
  border: none;
  background: transparent;
  padding: 4px 10px;
  font: inherit;
  font-weight: 600;
  color: var(--muted);
  cursor: pointer;
}
.idiff-seg button[aria-pressed="true"] {
  background: var(--text);
  color: var(--card);
}
.idiff-btn {
  border: 1px solid var(--border);
  background: var(--card);
  color: var(--text);
  border-radius: 5px;
  padding: 4px 9px;
  font: inherit;
  font-weight: 600;
  cursor: pointer;
}
.idiff-btn:hover { background: var(--surface); }
.idiff-layers {
  display: flex;
  flex-wrap: wrap;
  gap: 6px 10px;
  align-items: center;
  font-size: 12px;
  color: var(--muted);
}
.idiff-layers label {
  display: inline-flex;
  align-items: center;
  gap: 4px;
  cursor: pointer;
  user-select: none;
}
.idiff-canvas-box {
  position: relative;
  border: 1px solid var(--border);
  border-radius: 8px;
  background: #0f172a;
  height: 540px;
  overflow: hidden;
}
#diff-canvas {
  display: block;
  width: 100%;
  height: 100%;
  cursor: grab;
}
#diff-canvas.dragging { cursor: grabbing; }
.idiff-hud {
  position: absolute;
  left: 10px;
  bottom: 8px;
  background: rgba(15, 23, 42, 0.86);
  color: #cbd5e1;
  border: 1px solid rgba(148, 163, 184, 0.35);
  border-radius: 5px;
  padding: 3px 8px;
  font-size: 12px;
  pointer-events: none;
}
.idiff-side {
  display: flex;
  flex-direction: column;
  border: 1px solid var(--border);
  border-radius: 8px;
  background: var(--card);
  height: 602px;
  overflow: hidden;
}
#diff-filter-status { font: 12px system-ui; padding: 4px 10px; }
.idiff-cats {
  display: flex;
  flex-wrap: wrap;
  gap: 4px;
  padding: 8px 10px;
  border-bottom: 1px solid var(--border);
  background: var(--bg);
}
.idiff-cat-btn {
  border: 1px solid var(--border);
  background: var(--card);
  color: var(--muted);
  border-radius: 999px;
  padding: 2px 8px;
  font-size: 12px;
  font-weight: 600;
  cursor: pointer;
}
.idiff-cat-btn[aria-pressed="true"] {
  background: var(--text);
  color: var(--card);
  border-color: var(--text);
}
#diff-change-list {
  flex: 1;
  overflow: auto;
  padding: 8px;
}
.idiff-group-head {
  font-size: 12px;
  font-weight: 700;
  text-transform: uppercase;
  letter-spacing: 0.04em;
  color: var(--muted);
  margin: 8px 2px 4px;
}
.idiff-group-head:first-child { margin-top: 0; }
.diff-row {
  display: block;
  width: 100%;
  text-align: left;
  border: 1px solid var(--border);
  background: var(--card);
  border-radius: 6px;
  padding: 6px 8px;
  margin-bottom: 5px;
  cursor: pointer;
  font: inherit;
  color: var(--text);
}
.diff-row:hover { background: var(--bg); border-color: #cbd5e1; }
.diff-row.selected {
  background: var(--selection);
  border-left: 5px solid;
  border-color: var(--focus);
  box-shadow: 0 0 0 1px #d97706;
}
.diff-row-top {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 6px;
  font-size: 12px;
  font-weight: 600;
}
.diff-row-sub {
  font-size: 12px;
  color: var(--muted);
  margin-top: 2px;
}
.diff-badge {
  display: inline-block;
  padding: 0 5px;
  border-radius: 4px;
  font-size: 12px;
  font-weight: 700;
  text-transform: uppercase;
}
.diff-badge.added { background: #dcfce7; color: #166534; }
.diff-badge.removed { background: #fee2e2; color: #991b1b; }
.diff-badge.modified { background: #fef3c7; color: #92400e; }
#diff-selection-info {
  padding: 8px 10px;
  border-top: 1px solid var(--border);
  background: var(--bg);
  font-size: 12px;
  color: var(--muted);
  min-height: 36px;
}
@media (max-width: 960px) {
  .idiff-wrap { grid-template-columns: 1fr; }
  .idiff-side { height: 340px; }
}
"""


_INTERACTIVE_DIFF_JS = """\
(() => {
  const dataEl = document.getElementById('interactive-diff-data');
  const canvas = document.getElementById('diff-canvas');
  if (!dataEl || !canvas) return;
  const D = JSON.parse(dataEl.textContent);
  const ctx = canvas.getContext('2d');
  const listEl = document.getElementById('diff-change-list');
  const infoEl = document.getElementById('diff-selection-info');
  const hudEl = document.getElementById('diff-hud');
  const viewBtns = Array.from(document.querySelectorAll('[data-diff-view]'));
  const catBtns = Array.from(document.querySelectorAll('[data-diff-cat]'));
  const layerCbs = Array.from(document.querySelectorAll('[data-diff-layer]'));

  let viewMode = 'overlay';
  let activeCat = 'All';
  let selectedId = -1;
  const layerVis = {};
  for (let i = 0; i < D.layers.length; i++) layerVis[i] = true;
  layerVis[D.edge_layer_idx] = true;
  let showParts = true;

  const cam = { cx: 0, cy: 0, scale: 1 };
  let dragging = false, moved = false, dx0 = 0, dy0 = 0;

  function boardWidth() { return Math.max(1, D.bbox[2] - D.bbox[0]); }
  function boardHeight() { return Math.max(1, D.bbox[3] - D.bbox[1]); }

  function fitBox(box) {
    const w = canvas.clientWidth || 720;
    const h = canvas.clientHeight || 540;
    const bw = Math.max(2, box[2] - box[0]);
    const bh = Math.max(2, box[3] - box[1]);
    cam.cx = 0.5 * (box[0] + box[2]);
    cam.cy = 0.5 * (box[1] + box[3]);
    cam.scale = 0.84 * Math.min(w / bw, h / bh);
    render();
  }

  function fitAll() { fitBox(D.bbox); }

  function toScreen(x, y) {
    const w = canvas.clientWidth || 720;
    const h = canvas.clientHeight || 540;
    return [w * 0.5 + (x - cam.cx) * cam.scale, h * 0.5 + (y - cam.cy) * cam.scale];
  }

  function toWorld(sx, sy) {
    const w = canvas.clientWidth || 720;
    const h = canvas.clientHeight || 540;
    return [cam.cx + (sx - w * 0.5) / cam.scale, cam.cy + (sy - h * 0.5) / cam.scale];
  }

  function maskVisible(mask) {
    for (let i = 0; i < D.layers.length; i++) {
      if ((mask & (1 << i)) && layerVis[i] !== false) return true;
    }
    return false;
  }

  function statusVisible(st) {
    if (viewMode === 'before') return st === 0 || st === 1;
    if (viewMode === 'after') return st === 0 || st === 2;
    return true;
  }

  function statusColor(st, isSelected, isZone) {
    if (isSelected) return isZone ? 'rgba(245,158,11,0.45)' : '#f59e0b';
    if (st === 1) return isZone ? 'rgba(239,68,68,0.34)' : '#ef4444';
    if (st === 2) return isZone ? 'rgba(34,197,94,0.34)' : '#22c55e';
    if (viewMode === 'overlay') return isZone ? 'rgba(148,163,184,0.14)' : 'rgba(148,163,184,0.28)';
    return isZone ? 'rgba(148,163,184,0.30)' : '#94a3b8';
  }

  function drawPoly(pts, fill, stroke, lw) {
    if (pts.length < 4) return;
    ctx.beginPath();
    for (let i = 0; i < pts.length; i += 2) {
      const [sx, sy] = toScreen(pts[i], pts[i + 1]);
      if (i === 0) ctx.moveTo(sx, sy); else ctx.lineTo(sx, sy);
    }
    if (fill) {
      ctx.closePath();
      ctx.fillStyle = fill;
      ctx.fill();
    }
    if (stroke) {
      ctx.strokeStyle = stroke;
      ctx.lineWidth = lw;
      ctx.stroke();
    }
  }

  // Pre-render unchanged dimmed geometry per layer to offscreen bitmaps for 60 fps pan/zoom on large boards.
  const baseCache = new Map();
  function getUnchangedBitmap(layerIdx, dimmed) {
    const key = layerIdx + '|' + (dimmed ? 'd' : 'n');
    const hit = baseCache.get(key);
    if (hit) return hit;
    const bw = boardWidth(), bh = boardHeight();
    const maxDim = 2048;
    const sc = Math.min(maxDim / Math.max(bw, 1), maxDim / Math.max(bh, 1));
    const cw = Math.max(16, Math.ceil(bw * sc) + 4);
    const ch = Math.max(16, Math.ceil(bh * sc) + 4);
    const off = document.createElement('canvas');
    off.width = cw;
    off.height = ch;
    const octx = off.getContext('2d');
    const ox = 2 - D.bbox[0] * sc;
    const oy = 2 - D.bbox[1] * sc;
    const zFill = dimmed ? 'rgba(148,163,184,0.14)' : 'rgba(148,163,184,0.30)';
    const cStroke = dimmed ? 'rgba(148,163,184,0.30)' : '#94a3b8';

    // Unchanged zones
    octx.fillStyle = zFill;
    for (const z of D.zones) {
      const [li, st, , isFill, pts] = z;
      if (st !== 0 || li !== layerIdx || pts.length < 4) continue;
      octx.beginPath();
      octx.moveTo(ox + pts[0] * sc, oy + pts[1] * sc);
      for (let i = 2; i < pts.length; i += 2) octx.lineTo(ox + pts[i] * sc, oy + pts[i + 1] * sc);
      if (isFill) {
        octx.closePath();
        octx.fill();
      } else {
        octx.strokeStyle = cStroke;
        octx.lineWidth = 0.8;
        octx.stroke();
      }
    }

    // Unchanged tracks batched by width
    const buckets = new Map();
    for (const s of D.segs) {
      const [li, x1, y1, x2, y2, sw, st] = s;
      if (st !== 0 || li !== layerIdx) continue;
      const lw = Math.max(1.0, Math.round(sw * sc * 2) * 0.5);
      let arr = buckets.get(lw);
      if (!arr) { arr = []; buckets.set(lw, arr); }
      arr.push(x1, y1, x2, y2);
    }
    octx.lineCap = 'round';
    octx.strokeStyle = cStroke;
    for (const [lw, arr] of buckets.entries()) {
      octx.lineWidth = lw;
      octx.beginPath();
      for (let i = 0; i < arr.length; i += 4) {
        octx.moveTo(ox + arr[i] * sc, oy + arr[i + 1] * sc);
        octx.lineTo(ox + arr[i + 2] * sc, oy + arr[i + 3] * sc);
      }
      octx.stroke();
    }

    // Unchanged arcs
    octx.lineJoin = 'round';
    for (const a of D.arcs) {
      const [li, sw, st, , pts] = a;
      if (st !== 0 || li !== layerIdx || pts.length < 4) continue;
      octx.lineWidth = Math.max(1.0, sw * sc);
      octx.beginPath();
      octx.moveTo(ox + pts[0] * sc, oy + pts[1] * sc);
      for (let i = 2; i < pts.length; i += 2) octx.lineTo(ox + pts[i] * sc, oy + pts[i + 1] * sc);
      octx.stroke();
    }

    // Unchanged pads on this layer
    const bit = 1 << layerIdx;
    octx.fillStyle = cStroke;
    for (const p of D.pads) {
      const [px, py, sx, sy, rot, shape, lmask, st] = p;
      if (st !== 0 || !(lmask & bit)) continue;
      const cx = ox + px * sc, cy = oy + py * sc;
      const pw = Math.max(1.6, sx * sc), ph = Math.max(1.6, sy * sc);
      if (shape === 1) {
        octx.beginPath();
        octx.arc(cx, cy, 0.5 * Math.max(pw, ph), 0, Math.PI * 2);
        octx.fill();
      } else if (!rot) {
        octx.fillRect(cx - 0.5 * pw, cy - 0.5 * ph, pw, ph);
      } else {
        octx.save();
        octx.translate(cx, cy);
        octx.rotate(-rot * Math.PI / 180);
        octx.fillRect(-0.5 * pw, -0.5 * ph, pw, ph);
        octx.restore();
      }
    }

    // Unchanged vias on this layer
    octx.beginPath();
    for (const v of D.vias) {
      const [vx, vy, sz, , lmask, st] = v;
      if (st !== 0 || !(lmask & bit)) continue;
      const cx = ox + vx * sc, cy = oy + vy * sc;
      const ro = Math.max(1.8, 0.5 * sz * sc);
      octx.moveTo(cx + ro, cy);
      octx.arc(cx, cy, ro, 0, Math.PI * 2);
    }
    octx.fill();
    octx.fillStyle = '#0f172a';
    octx.beginPath();
    for (const v of D.vias) {
      const [vx, vy, , dr, lmask, st] = v;
      if (st !== 0 || !(lmask & bit)) continue;
      const cx = ox + vx * sc, cy = oy + vy * sc;
      const ri = Math.max(0.8, 0.5 * dr * sc);
      octx.moveTo(cx + ri, cy);
      octx.arc(cx, cy, ri, 0, Math.PI * 2);
    }
    octx.fill();

    const entry = { canvas: off, x0: D.bbox[0] - 2 / sc, y0: D.bbox[1] - 2 / sc, wMm: cw / sc, hMm: ch / sc };
    baseCache.set(key, entry);
    return entry;
  }

  function render() {
    const r = canvas.parentElement.getBoundingClientRect();
    const dpr = window.devicePixelRatio || 1;
    const cw = Math.max(1, Math.floor(r.width * dpr));
    const ch = Math.max(1, Math.floor(r.height * dpr));
    if (canvas.width !== cw || canvas.height !== ch) {
      canvas.width = cw;
      canvas.height = ch;
    }
    ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
    const w = canvas.clientWidth || 720;
    const h = canvas.clientHeight || 540;
    ctx.fillStyle = '#0f172a';
    ctx.fillRect(0, 0, w, h);

    // Pass 0: Blit cached unchanged copper layers (fast O(layers) drawImage for 60 fps on large boards).
    const dimmed = (viewMode === 'overlay');
    for (let li = 0; li < D.layers.length; li++) {
      if (layerVis[li] === false) continue;
      const bmp = getUnchangedBitmap(li, dimmed);
      const [sx0, sy0] = toScreen(bmp.x0, bmp.y0);
      ctx.drawImage(bmp.canvas, sx0, sy0, bmp.wMm * cam.scale, bmp.hMm * cam.scale);
    }
    if (layerVis[D.edge_layer_idx] !== false) {
      for (const op of D.outline_paths) {
        const [st, , pts] = op;
        if (st !== 0) continue;
        drawPoly(pts, '', '#64748b', 1.3);
      }
      for (const oc of D.outline_circles) {
        const [cx, cy, rad, st] = oc;
        if (st !== 0) continue;
        const [sx, sy] = toScreen(cx, cy);
        ctx.beginPath();
        ctx.arc(sx, sy, Math.max(1.5, rad * cam.scale), 0, Math.PI * 2);
        ctx.strokeStyle = '#64748b';
        ctx.lineWidth = 1.3;
        ctx.stroke();
      }
    }

    // Passes 1 (removed, red) and 2 (added, green): full crisp vector rendering on top.
    const passes = [1, 2];
    for (const pass of passes) {
      if (!statusVisible(pass)) continue;

      // 1. Zones
      for (const z of D.zones) {
        const [li, st, cid, isFill, pts] = z;
        if (st !== pass || layerVis[li] === false) continue;
        const sel = cid >= 0 && cid === selectedId;
        const fill = isFill ? statusColor(st, sel, true) : '';
        const stroke = statusColor(st, sel, false);
        drawPoly(pts, fill, stroke, sel ? 2.4 : 1.4);
      }

      // 2. Tracks
      ctx.lineCap = 'round';
      for (const s of D.segs) {
        const [li, x1, y1, x2, y2, sw, st, cid] = s;
        if (st !== pass || layerVis[li] === false) continue;
        const sel = cid >= 0 && cid === selectedId;
        const [sx1, sy1] = toScreen(x1, y1);
        const [sx2, sy2] = toScreen(x2, y2);
        ctx.beginPath();
        ctx.moveTo(sx1, sy1);
        ctx.lineTo(sx2, sy2);
        ctx.strokeStyle = statusColor(st, sel, false);
        ctx.lineWidth = Math.max(sel ? 3.2 : 2.0, sw * cam.scale);
        ctx.stroke();
      }

      // 3. Arcs
      ctx.lineJoin = 'round';
      for (const a of D.arcs) {
        const [li, sw, st, cid, pts] = a;
        if (st !== pass || layerVis[li] === false) continue;
        const sel = cid >= 0 && cid === selectedId;
        drawPoly(pts, '', statusColor(st, sel, false), Math.max(sel ? 3.2 : 2.0, sw * cam.scale));
      }

      // 4. Pads
      for (const p of D.pads) {
        const [px, py, sx, sy, rot, shape, lmask, st, cid] = p;
        if (st !== pass || !maskVisible(lmask)) continue;
        const sel = cid >= 0 && cid === selectedId;
        const [cx, cy] = toScreen(px, py);
        const pw = Math.max(2.0, sx * cam.scale);
        const ph = Math.max(2.0, sy * cam.scale);
        ctx.fillStyle = statusColor(st, sel, false);
        if (shape === 1) {
          ctx.beginPath();
          ctx.arc(cx, cy, 0.5 * Math.max(pw, ph), 0, Math.PI * 2);
          ctx.fill();
        } else if (!rot) {
          ctx.fillRect(cx - 0.5 * pw, cy - 0.5 * ph, pw, ph);
        } else {
          ctx.save();
          ctx.translate(cx, cy);
          ctx.rotate(-rot * Math.PI / 180);
          ctx.fillRect(-0.5 * pw, -0.5 * ph, pw, ph);
          ctx.restore();
        }
      }

      // 5. Vias
      for (const v of D.vias) {
        const [vx, vy, sz, dr, lmask, st, cid] = v;
        if (st !== pass || !maskVisible(lmask)) continue;
        const sel = cid >= 0 && cid === selectedId;
        const [cx, cy] = toScreen(vx, vy);
        const ro = Math.max(2.2, 0.5 * sz * cam.scale);
        const ri = Math.max(0.9, 0.5 * dr * cam.scale);
        ctx.beginPath();
        ctx.arc(cx, cy, ro, 0, Math.PI * 2);
        ctx.fillStyle = statusColor(st, sel, false);
        ctx.fill();
        ctx.beginPath();
        ctx.arc(cx, cy, ri, 0, Math.PI * 2);
        ctx.fillStyle = '#0f172a';
        ctx.fill();
      }

      // 6. Other graphics
      for (const g of D.graphics) {
        const [li, st, cid, pts] = g;
        if (st !== pass) continue;
        if (li < D.layers.length && layerVis[li] === false) continue;
        const sel = cid >= 0 && cid === selectedId;
        drawPoly(pts, '', statusColor(st, sel, false), sel ? 3.0 : 2.0);
      }

      // 7. Parts bounding boxes (changed parts)
      if (showParts) {
        for (const pt of D.parts) {
          const [x0, y0, x1, y1, li, st, cid, ref] = pt;
          if (st !== pass || layerVis[li] === false) continue;
          const sel = cid >= 0 && cid === selectedId;
          const [sx0, sy0] = toScreen(x0, y0);
          const [sx1, sy1] = toScreen(x1, y1);
          ctx.strokeStyle = statusColor(st, sel, false);
          ctx.lineWidth = sel ? 2.6 : 1.5;
          ctx.setLineDash(st === 1 ? [4, 3] : []);
          ctx.strokeRect(sx0, sy0, sx1 - sx0, sy1 - sy0);
          ctx.setLineDash([]);
          if (ref) {
            ctx.fillStyle = statusColor(st, sel, false);
            ctx.font = '600 12px ui-monospace,Consolas,monospace';
            ctx.fillText(ref, sx0 + 2, sy0 - 3);
          }
        }
      }

      // 8. Changed Board outline (Edge.Cuts)
      if (layerVis[D.edge_layer_idx] !== false) {
        for (const op of D.outline_paths) {
          const [st, cid, pts] = op;
          if (st !== pass) continue;
          const sel = cid >= 0 && cid === selectedId;
          drawPoly(pts, '', statusColor(st, sel, false), sel ? 3.2 : 2.2);
        }
        for (const oc of D.outline_circles) {
          const [cx, cy, rad, st, cid] = oc;
          if (st !== pass) continue;
          const sel = cid >= 0 && cid === selectedId;
          const [sx, sy] = toScreen(cx, cy);
          ctx.beginPath();
          ctx.arc(sx, sy, Math.max(1.5, rad * cam.scale), 0, Math.PI * 2);
          ctx.strokeStyle = statusColor(st, sel, false);
          ctx.lineWidth = sel ? 3.2 : 2.2;
          ctx.stroke();
        }
      }
    }

    // Focus ring on currently selected change item
    if (selectedId >= 0 && selectedId < D.changes.length) {
      const ch = D.changes[selectedId];
      const [bx0, by0, bx1, by1] = ch.bbox;
      const [sx0, sy0] = toScreen(bx0, by0);
      const [sx1, sy1] = toScreen(bx1, by1);
      const pad = 6;
      ctx.strokeStyle = '#f59e0b';
      ctx.lineWidth = 2.2;
      ctx.setLineDash([6, 4]);
      ctx.strokeRect(sx0 - pad, sy0 - pad, (sx1 - sx0) + 2 * pad, (sy1 - sy0) + 2 * pad);
      ctx.setLineDash([]);
    }
  }

  function distSegSq(px, py, x1, y1, x2, y2) {
    const dx = x2 - x1, dy = y2 - y1;
    const len2 = dx * dx + dy * dy;
    let t = len2 > 1e-12 ? ((px - x1) * dx + (py - y1) * dy) / len2 : 0;
    t = Math.max(0, Math.min(1, t));
    const qx = x1 + t * dx, qy = y1 + t * dy;
    return (px - qx) * (px - qx) + (py - qy) * (py - qy);
  }

  function hitTestWorld(wx, wy) {
    const tol = Math.max(10 / Math.max(cam.scale, 1e-3), 0.35);
    const tol2 = tol * tol;
    let bestId = -1, bestD2 = tol2;

    for (const s of D.segs) {
      const [li, x1, y1, x2, y2, sw, st, cid] = s;
      if (cid < 0 || !statusVisible(st) || layerVis[li] === false) continue;
      const d2 = distSegSq(wx, wy, x1, y1, x2, y2);
      const eff = Math.max(0, Math.sqrt(d2) - 0.5 * sw);
      if (eff * eff < bestD2) { bestD2 = eff * eff; bestId = cid; }
    }
    for (const a of D.arcs) {
      const [li, sw, st, cid, pts] = a;
      if (cid < 0 || !statusVisible(st) || layerVis[li] === false) continue;
      for (let i = 0; i + 3 < pts.length; i += 2) {
        const d2 = distSegSq(wx, wy, pts[i], pts[i + 1], pts[i + 2], pts[i + 3]);
        const eff = Math.max(0, Math.sqrt(d2) - 0.5 * sw);
        if (eff * eff < bestD2) { bestD2 = eff * eff; bestId = cid; }
      }
    }
    for (const v of D.vias) {
      const [vx, vy, sz, , lmask, st, cid] = v;
      if (cid < 0 || !statusVisible(st) || !maskVisible(lmask)) continue;
      const d = Math.max(0, Math.hypot(wx - vx, wy - vy) - 0.5 * sz);
      if (d * d < bestD2) { bestD2 = d * d; bestId = cid; }
    }
    for (const p of D.pads) {
      const [px, py, sx, sy, , , lmask, st, cid] = p;
      if (cid < 0 || !statusVisible(st) || !maskVisible(lmask)) continue;
      const dx = Math.max(0, Math.abs(wx - px) - 0.5 * sx);
      const dy = Math.max(0, Math.abs(wy - py) - 0.5 * sy);
      const d2 = dx * dx + dy * dy;
      if (d2 < bestD2) { bestD2 = d2; bestId = cid; }
    }
    if (showParts) {
      for (const pt of D.parts) {
        const [x0, y0, x1, y1, li, st, cid] = pt;
        if (cid < 0 || !statusVisible(st) || layerVis[li] === false) continue;
        const dx = wx < x0 ? (x0 - wx) : (wx > x1 ? (wx - x1) : 0);
        const dy = wy < y0 ? (y0 - wy) : (wy > y1 ? (wy - y1) : 0);
        const d2 = dx * dx + dy * dy;
        if (d2 < bestD2) { bestD2 = d2; bestId = cid; }
      }
    }
    for (const g of D.graphics) {
      const [li, st, cid, pts] = g;
      if (cid < 0 || !statusVisible(st)) continue;
      if (li < D.layers.length && layerVis[li] === false) continue;
      for (let i = 0; i + 3 < pts.length; i += 2) {
        const d2 = distSegSq(wx, wy, pts[i], pts[i + 1], pts[i + 2], pts[i + 3]);
        if (d2 < bestD2) { bestD2 = d2; bestId = cid; }
      }
    }
    if (layerVis[D.edge_layer_idx] !== false) {
      for (const op of D.outline_paths) {
        const [st, cid, pts] = op;
        if (cid < 0 || !statusVisible(st)) continue;
        for (let i = 0; i + 3 < pts.length; i += 2) {
          const d2 = distSegSq(wx, wy, pts[i], pts[i + 1], pts[i + 2], pts[i + 3]);
          if (d2 < bestD2) { bestD2 = d2; bestId = cid; }
        }
      }
      for (const oc of D.outline_circles) {
        const [cx, cy, rad, st, cid] = oc;
        if (cid < 0 || !statusVisible(st)) continue;
        const d = Math.abs(Math.hypot(wx - cx, wy - cy) - rad);
        if (d * d < bestD2) { bestD2 = d * d; bestId = cid; }
      }
    }
    for (const z of D.zones) {
      const [li, st, cid, , pts] = z;
      if (cid < 0 || !statusVisible(st) || layerVis[li] === false) continue;
      for (let i = 0; i + 3 < pts.length; i += 2) {
        const d2 = distSegSq(wx, wy, pts[i], pts[i + 1], pts[i + 2], pts[i + 3]);
        if (d2 < bestD2) { bestD2 = d2; bestId = cid; }
      }
    }
    // Fallback: hit-test bounding boxes of Board/Other changes when clicking inside them.
    if (bestId < 0) {
      for (const ch of D.changes) {
        const [x0, y0, x1, y1] = ch.bbox;
        if (wx >= x0 && wx <= x1 && wy >= y0 && wy <= y1) {
          bestId = ch.id;
          break;
        }
      }
    }
    return bestId;
  }

  function setTabStop(rows) {
    const current = Array.from(rows).find(row => Number(row.dataset.changeId) === selectedId)
      || (listEl.contains(document.activeElement) ? document.activeElement : rows[0]);
    for (const row of rows) row.tabIndex = row === current ? 0 : -1;
  }

  function updateRowSelection(scrollIntoView) {
    const rows = listEl.querySelectorAll('.diff-row');
    setTabStop(rows);
    for (const row of rows) {
      const isSel = Number(row.dataset.changeId) === selectedId;
      row.classList.toggle('selected', isSel);
      row.setAttribute('aria-selected', String(isSel));
      if (isSel && scrollIntoView) {
        row.scrollIntoView({ block: 'nearest', behavior: 'auto' });
      }
    }
    if (selectedId >= 0 && selectedId < D.changes.length) {
      const ch = D.changes[selectedId];
      infoEl.textContent = '[' + ch.cat + ' / ' + ch.type + '] ' + ch.title + ' — ' + ch.detail;
    } else {
      infoEl.textContent = 'Select a change row or click a highlighted object on the board.';
    }
  }

  function selectChange(id, opts) {
    const o = opts || {};
    if (id < 0 || id >= D.changes.length) {
      selectedId = -1;
      updateRowSelection(false);
      render();
      return;
    }
    const ch = D.changes[id];
    selectedId = id;
    if (activeCat !== 'All' && activeCat !== ch.cat) {
      setCategory('All');
    }
    const li = D.layers.indexOf(ch.layer);
    if (li >= 0 && layerVis[li] === false) {
      layerVis[li] = true;
      const cb = document.querySelector('[data-diff-layer="' + ch.layer + '"]');
      if (cb) cb.checked = true;
    }
    if (o.zoom !== false) {
      const [x0, y0, x1, y1] = ch.bbox;
      const pad = Math.max(2.0, 0.25 * Math.max(x1 - x0, y1 - y0));
      fitBox([x0 - pad, y0 - pad, x1 + pad, y1 + pad]);
    } else {
      render();
    }
    updateRowSelection(!!o.scroll);
  }

  function renderList() {
    listEl.innerHTML = '';
    const cats = activeCat === 'All' ? ['Parts', 'Routing', 'Board', 'Other'] : [activeCat];
    let any = false;
    for (const cat of cats) {
      const items = D.changes.filter(c => c.cat === cat);
      if (!items.length) continue;
      any = true;
      const h = document.createElement('div');
      h.className = 'idiff-group-head';
      h.setAttribute('role', 'presentation');
      h.textContent = cat + ' (' + items.length + ')';
      listEl.appendChild(h);
      for (const ch of items) {
        const btn = document.createElement('button');
        btn.type = 'button';
        btn.className = 'diff-row';
        btn.setAttribute('role', 'option');
        btn.dataset.changeId = String(ch.id);
        btn.dataset.category = ch.cat;
        btn.dataset.changeType = ch.type;
        btn.setAttribute('aria-selected', String(ch.id === selectedId));
        if (ch.id === selectedId) btn.classList.add('selected');
        const top = document.createElement('div');
        top.className = 'diff-row-top';
        const left = document.createElement('span');
        const badge = document.createElement('span');
        badge.className = 'diff-badge ' + ch.status;
        badge.textContent = ch.status === 'added' ? '+' : (ch.status === 'removed' ? '-' : '~');
        left.append(badge, document.createTextNode(' ' + ch.title));
        const tag = document.createElement('span');
        tag.className = 'layer-tag';
        tag.textContent = ch.layer;
        top.append(left, tag);
        const sub = document.createElement('div');
        sub.className = 'diff-row-sub';
        sub.textContent = ch.detail;
        btn.append(top, sub);
        btn.onclick = () => selectChange(ch.id, { zoom: true, scroll: false });
        listEl.appendChild(btn);
      }
    }
    if (!any) {
      const empty = document.createElement('div');
      empty.className = 'diff-row-sub';
      empty.style.padding = '12px 4px';
      empty.textContent = 'No changes in this category.';
      listEl.appendChild(empty);
    }
    const rows = listEl.querySelectorAll('.diff-row');
    setTabStop(rows);
    document.getElementById('diff-filter-status').textContent = activeCat + ': ' + rows.length + ' changes';
  }

  function setView(mode) {
    if (mode !== 'before' && mode !== 'overlay' && mode !== 'after') return;
    viewMode = mode;
    for (const b of viewBtns) b.setAttribute('aria-pressed', String(b.dataset.diffView === mode));
    render();
  }

  function setCategory(cat) {
    activeCat = cat;
    if (selectedId >= 0 && cat !== 'All' && D.changes[selectedId].cat !== cat) selectChange(-1);
    for (const b of catBtns) b.setAttribute('aria-pressed', String(b.dataset.diffCat === cat));
    renderList();
  }

  for (const b of viewBtns) b.onclick = () => setView(b.dataset.diffView);
  for (const b of catBtns) b.onclick = () => setCategory(b.dataset.diffCat);
  for (const cb of layerCbs) {
    cb.onchange = () => {
      const name = cb.dataset.diffLayer;
      if (name === '__parts__') showParts = cb.checked;
      else if (name === 'Edge.Cuts') layerVis[D.edge_layer_idx] = cb.checked;
      else {
        const li = D.layers.indexOf(name);
        if (li >= 0) layerVis[li] = cb.checked;
      }
      render();
    };
  }
  document.getElementById('diff-fit').onclick = fitAll;
  document.getElementById('diff-zoom-in').onclick = () => { cam.scale = Math.min(400, cam.scale * 1.3); render(); };
  document.getElementById('diff-zoom-out').onclick = () => { cam.scale = Math.max(0.2, cam.scale / 1.3); render(); };

  canvas.addEventListener('wheel', e => {
    e.preventDefault();
    const r = canvas.getBoundingClientRect();
    const sx = e.clientX - r.left, sy = e.clientY - r.top;
    const [wx, wy] = toWorld(sx, sy);
    const f = e.deltaY < 0 ? 1.18 : 1 / 1.18;
    cam.scale = Math.max(0.2, Math.min(400, cam.scale * f));
    const [nx, ny] = toWorld(sx, sy);
    cam.cx += wx - nx;
    cam.cy += wy - ny;
    render();
  }, { passive: false });

  canvas.addEventListener('mousedown', e => {
    dragging = true; moved = false; dx0 = e.clientX; dy0 = e.clientY;
    canvas.classList.add('dragging');
  });
  window.addEventListener('mousemove', e => {
    const r = canvas.getBoundingClientRect();
    const sx = e.clientX - r.left, sy = e.clientY - r.top;
    if (dragging) {
      if (Math.hypot(e.clientX - dx0, e.clientY - dy0) > 3) moved = true;
      cam.cx -= (e.clientX - dx0) / cam.scale;
      cam.cy -= (e.clientY - dy0) / cam.scale;
      dx0 = e.clientX; dy0 = e.clientY;
      render();
    }
    if (sx >= 0 && sy >= 0 && sx <= r.width && sy <= r.height) {
      const [wx, wy] = toWorld(sx, sy);
      hudEl.textContent = 'x: ' + wx.toFixed(2) + ' mm, y: ' + wy.toFixed(2) + ' mm';
    }
  });
  window.addEventListener('mouseup', e => {
    if (!dragging) return;
    dragging = false;
    canvas.classList.remove('dragging');
    if (!moved) {
      const r = canvas.getBoundingClientRect();
      const [wx, wy] = toWorld(e.clientX - r.left, e.clientY - r.top);
      const hit = hitTestWorld(wx, wy);
      if (hit >= 0) selectChange(hit, { zoom: false, scroll: true });
      else selectChange(-1);
    }
  });
  canvas.addEventListener('dblclick', fitAll);
  function pan(key) {
    cam.cx -= 30 * (Number(key === 'ArrowRight') - Number(key === 'ArrowLeft')) / cam.scale;
    cam.cy -= 30 * (Number(key === 'ArrowDown') - Number(key === 'ArrowUp')) / cam.scale;
    render();
  }
  for (const b of document.querySelectorAll('[data-diff-pan]')) b.onclick = () => pan(b.dataset.diffPan);
  document.getElementById('diff-clear').onclick = () => selectChange(-1);
  window.addEventListener('keydown', e => {
    if (e.ctrlKey || e.metaKey || e.altKey || e.isComposing || e.target.isContentEditable ||
        e.target.matches?.('input,select,textarea')) return;
    const key = e.key;
    if (key === 'Escape') selectChange(-1);
    else if (e.target === canvas) {
      if (key === '0' || key.toLowerCase() === 'f') fitAll();
      else if (key === '+' || key === '=') document.getElementById('diff-zoom-in').click();
      else if (key === '-') document.getElementById('diff-zoom-out').click();
      else if (['ArrowLeft', 'ArrowRight', 'ArrowUp', 'ArrowDown'].includes(key)) pan(key);
      else return;
    } else if (listEl.contains(e.target)) {
      const rows = Array.from(listEl.querySelectorAll('.diff-row'));
      const index = rows.indexOf(e.target);
      if (index < 0) return;
      let next;
      if (key === 'Home') next = 0;
      else if (key === 'End') next = rows.length - 1;
      else if (key === 'ArrowUp' || key === 'ArrowLeft') next = Math.max(0, index - 1);
      else if (key === 'ArrowDown' || key === 'ArrowRight') next = Math.min(rows.length - 1, index + 1);
      else return;
      rows[next].click();
      rows[next].focus();
    } else return;
    e.preventDefault();
  });
  window.addEventListener('resize', render);

  window.__hrInteractiveDiff = {
    selectChange: id => selectChange(id, { zoom: true, scroll: true }),
    clickWorld: (wx, wy) => {
      const hit = hitTestWorld(wx, wy);
      selectChange(hit, { zoom: false, scroll: true });
      return hit;
    },
    hitTestWorld,
    setView,
    setCategory,
    toggleLayer: (name, on) => {
      const cb = document.querySelector('[data-diff-layer="' + name + '"]');
      if (cb) { cb.checked = !!on; cb.onchange(); }
    },
    getState: () => ({
      viewMode, activeCat, selectedId,
      cam: { cx: cam.cx, cy: cam.cy, scale: cam.scale },
      changesCount: D.changes.length,
      categoryCounts: D.category_counts,
    }),
  };

  renderList();
  updateRowSelection(false);
  fitAll();
})();
"""


def _render_interactive_diff_panel(idiff):
    """Render the self-contained Canvas dimmed-overlay diff panel and inline JS."""
    counts = idiff["category_counts"]
    total = len(idiff["changes"])
    layer_inputs = []
    for lname in idiff["layers"]:
        layer_inputs.append(
            f'<label><input type="checkbox" checked data-diff-layer="{_esc(lname)}"/> '
            f'<span class="mono">{_esc(lname)}</span></label>'
        )
    layer_inputs.append(
        '<label><input type="checkbox" checked data-diff-layer="Edge.Cuts"/> <span class="mono">Edge.Cuts</span></label>'
    )
    layer_inputs.append(
        '<label><input type="checkbox" checked data-diff-layer="__parts__"/> <span>Parts</span></label>'
    )

    cat_buttons = [
        f'<button type="button" class="idiff-cat-btn" data-diff-cat="All" aria-pressed="true">All ({total})</button>'
    ]
    for cat in _DIFF_CATEGORIES:
        cat_buttons.append(
            f'<button type="button" class="idiff-cat-btn" data-diff-cat="{cat}" aria-pressed="false">'
            f'{cat} ({counts.get(cat, 0)})</button>'
        )

    payload = json.dumps(idiff, sort_keys=True, separators=(",", ":"))
    payload = payload.replace("</", "<\\/").replace("<!--", "<\\!--")

    return (
        '<section class="panel" id="panel-interactive-diff" data-interactive-diff="true">\n'
        '<h2>4. Interactive Dimmed-Overlay Revision Diff</h2>\n'
        '<p class="panel-sub">Unchanged copper is dimmed. Removed objects are red. Added objects are green. '
        'Select a change row to zoom to that object, or click a highlighted object to select its row.</p>\n'
        '<div class="idiff-wrap">\n'
        '<div class="idiff-stage">\n'
        '<div class="idiff-toolbar">\n'
        '<div class="idiff-seg" role="group" aria-label="Diff view mode">'
        '<button type="button" data-diff-view="before" aria-pressed="false">Before</button>'
        '<button type="button" data-diff-view="overlay" aria-pressed="true">Overlay</button>'
        '<button type="button" data-diff-view="after" aria-pressed="false">After</button>'
        '</div>\n'
        '<button type="button" class="idiff-btn" id="diff-fit">Fit</button>\n'
        '<button type="button" class="idiff-btn" id="diff-zoom-in" aria-label="Zoom in">+</button>\n'
        '<button type="button" class="idiff-btn" id="diff-zoom-out" aria-label="Zoom out">&minus;</button>\n'
        '<button type="button" class="idiff-btn" id="diff-clear">Clear selection</button>\n'
        '<button class="idiff-btn" data-diff-pan="ArrowLeft" aria-label="Pan left">←</button>\n'
        '<button class="idiff-btn" data-diff-pan="ArrowUp" aria-label="Pan up">↑</button>\n'
        '<button class="idiff-btn" data-diff-pan="ArrowDown" aria-label="Pan down">↓</button>\n'
        '<button class="idiff-btn" data-diff-pan="ArrowRight" aria-label="Pan right">→</button>\n'
        f'<div class="idiff-layers">{"".join(layer_inputs)}</div>\n'
        '</div>\n'
        '<div class="idiff-canvas-box">\n'
        '<canvas id="diff-canvas" tabindex="0" aria-label="Interactive revision diff canvas. Arrows pan, plus and minus zoom, F or 0 fits, Escape clears selection."></canvas>\n'
        '<div id="diff-hud" class="idiff-hud">x: 0.00 mm, y: 0.00 mm</div>\n'
        '</div>\n'
        '<div class="legend" style="margin-top:0;padding-top:6px;border-top:none;">'
        '<span class="swatch-item"><span class="swatch" style="background:#64748b;opacity:0.45;"></span> Unchanged (dimmed)</span>'
        '<span class="swatch-item"><span class="swatch" style="background:#ef4444;"></span> Removed</span>'
        '<span class="swatch-item"><span class="swatch" style="background:#22c55e;"></span> Added</span>'
        '<span class="swatch-item"><span class="swatch" style="background:#f59e0b;"></span> Selected</span>'
        '</div>\n'
        '</div>\n'
        '<div class="idiff-side">\n'
        f'<div class="idiff-cats">{"".join(cat_buttons)}</div>\n'
        '<output id="diff-filter-status" aria-live="polite"></output>\n'
        '<div id="diff-change-list" role="listbox" aria-label="Revision changes"></div>\n'
        '<div id="diff-selection-info" aria-live="polite">Select a change row or click a highlighted object on the board.</div>\n'
        '</div>\n'
        '</div>\n'
        f'<script type="application/json" id="interactive-diff-data">{payload}</script>\n'
        f'<script>\n{_INTERACTIVE_DIFF_JS}</script>\n'
        '</section>'
    )


# ---------------------------------------------------------------------------
# Crisp pure-SVG rendering primitives
# ---------------------------------------------------------------------------

def _nice_ticks(lo, hi, target_count=5):
    span = max(hi - lo, 1e-6)
    raw_step = span / max(target_count, 2)
    exp = math.floor(math.log10(raw_step))
    mag = 10.0 ** exp
    frac = raw_step / mag
    if frac <= 1.0:
        step = 1.0 * mag
    elif frac <= 2.0:
        step = 2.0 * mag
    elif frac <= 2.5:
        step = 2.5 * mag
    elif frac <= 5.0:
        step = 5.0 * mag
    else:
        step = 10.0 * mag
    first = math.ceil((lo - 1e-9) / step) * step
    ticks = []
    val = first
    while val <= hi + 1e-9 and len(ticks) < 40:
        ticks.append(round(val, 4))
        val += step
    return ticks


class _Viewport:
    """Linear isotropic transform from board mm (Y-down) into SVG pixel plot box."""

    def __init__(self, bbox, svg_w, svg_h, margin_l=44.0, margin_r=14.0, margin_t=14.0, margin_b=32.0):
        self.x0, self.y0, self.x1, self.y1 = bbox
        self.svg_w = float(svg_w)
        self.svg_h = float(svg_h)
        self.plot_x = margin_l
        self.plot_y = margin_t
        self.plot_w = max(20.0, svg_w - margin_l - margin_r)
        self.plot_h = max(20.0, svg_h - margin_t - margin_b)
        bw = max(self.x1 - self.x0, 0.1)
        bh = max(self.y1 - self.y0, 0.1)
        self.scale = min(self.plot_w / bw, self.plot_h / bh)
        # Center the board cleanly inside the plot frame.
        used_w = bw * self.scale
        used_h = bh * self.scale
        self.off_x = self.plot_x + 0.5 * (self.plot_w - used_w)
        self.off_y = self.plot_y + 0.5 * (self.plot_h - used_h)
        # Visible mm bounds corresponding to the full plot frame.
        self.vis_x0 = self.x0 - (self.off_x - self.plot_x) / self.scale
        self.vis_x1 = self.vis_x0 + self.plot_w / self.scale
        self.vis_y0 = self.y0 - (self.off_y - self.plot_y) / self.scale
        self.vis_y1 = self.vis_y0 + self.plot_h / self.scale

    def pt(self, x_mm, y_mm):
        return (
            self.off_x + (x_mm - self.x0) * self.scale,
            self.off_y + (y_mm - self.y0) * self.scale,
        )

    def sz(self, d_mm):
        return d_mm * self.scale


def _intersects_box(x0, y0, x1, y1, bx0, by0, bx1, by1):
    return not (x1 < bx0 or x0 > bx1 or y1 < by0 or y0 > by1)


def _render_pad_svg(pad, vp, fill_color, opacity=1.0, show_drill=True):
    cx, cy = vp.pt(pad.x, pad.y)
    w = max(vp.sz(pad.sx), 1.0)
    h = max(vp.sz(pad.sy), 1.0)
    op_attr = f' opacity="{_fmt(opacity, 2)}"' if opacity < 0.999 else ""
    rot_svg = -pad.rot
    tf = f' transform="rotate({_fmt(rot_svg, 2)} {_fmt(cx, 2)} {_fmt(cy, 2)})"' if abs(rot_svg % 360.0) > 1e-3 else ""
    parts = []
    if pad.pad_type != "np_thru_hole":
        if pad.shape == "circle":
            r = 0.5 * max(w, h)
            parts.append(f'<circle cx="{_fmt(cx, 2)}" cy="{_fmt(cy, 2)}" r="{_fmt(r, 2)}" fill="{fill_color}"{op_attr}/>')
        elif pad.shape == "oval":
            rx = 0.5 * min(w, h)
            parts.append(
                f'<rect x="{_fmt(cx - 0.5 * w, 2)}" y="{_fmt(cy - 0.5 * h, 2)}" '
                f'width="{_fmt(w, 2)}" height="{_fmt(h, 2)}" rx="{_fmt(rx, 2)}" ry="{_fmt(rx, 2)}" '
                f'fill="{fill_color}"{op_attr}{tf}/>'
            )
        elif pad.shape == "roundrect":
            rx = min(0.5 * min(w, h), pad.rratio * min(w, h))
            parts.append(
                f'<rect x="{_fmt(cx - 0.5 * w, 2)}" y="{_fmt(cy - 0.5 * h, 2)}" '
                f'width="{_fmt(w, 2)}" height="{_fmt(h, 2)}" rx="{_fmt(rx, 2)}" ry="{_fmt(rx, 2)}" '
                f'fill="{fill_color}"{op_attr}{tf}/>'
            )
        else:
            parts.append(
                f'<rect x="{_fmt(cx - 0.5 * w, 2)}" y="{_fmt(cy - 0.5 * h, 2)}" '
                f'width="{_fmt(w, 2)}" height="{_fmt(h, 2)}" fill="{fill_color}"{op_attr}{tf}/>'
            )
    if show_drill and pad.drill_max > 0.0:
        dw = max(vp.sz(pad.drill_x), 0.7)
        dh = max(vp.sz(pad.drill_y), 0.7)
        if abs(dw - dh) < 0.25:
            parts.append(
                f'<circle cx="{_fmt(cx, 2)}" cy="{_fmt(cy, 2)}" r="{_fmt(0.5 * dw, 2)}" '
                f'fill="#ffffff" stroke="#64748b" stroke-width="0.6"{op_attr}/>'
            )
        else:
            rx = 0.5 * min(dw, dh)
            parts.append(
                f'<rect x="{_fmt(cx - 0.5 * dw, 2)}" y="{_fmt(cy - 0.5 * dh, 2)}" '
                f'width="{_fmt(dw, 2)}" height="{_fmt(dh, 2)}" rx="{_fmt(rx, 2)}" ry="{_fmt(rx, 2)}" '
                f'fill="#ffffff" stroke="#64748b" stroke-width="0.6"{op_attr}{tf}/>'
            )
    return "".join(parts)


def _render_outline_svg(board, vp, stroke_w=1.2):
    elems = []
    for path in board.outline_paths:
        if len(path) < 2:
            continue
        pts_str = " ".join(f"{_fmt(px, 2)},{_fmt(py, 2)}" for px, py in (vp.pt(x, y) for x, y in path))
        elems.append(
            f'<polyline points="{pts_str}" fill="none" stroke="{OUTLINE_STROKE}" '
            f'stroke-width="{_fmt(stroke_w, 2)}" stroke-linecap="round" stroke-linejoin="round"/>'
        )
    for cx, cy, r in board.outline_circles:
        px, py = vp.pt(cx, cy)
        elems.append(
            f'<circle cx="{_fmt(px, 2)}" cy="{_fmt(py, 2)}" r="{_fmt(vp.sz(r), 2)}" '
            f'fill="none" stroke="{OUTLINE_STROKE}" stroke-width="{_fmt(stroke_w, 2)}"/>'
        )
    return elems


def _render_copper_for_layer(board, layer, vp, color_map, *, faint_only=False, clip_mm=None):
    """Render zones, tracks, arcs, pads, and vias on `layer` with selective coloring."""
    vx0, vy0, vx1, vy1 = clip_mm if clip_mm else (vp.vis_x0, vp.vis_y0, vp.vis_x1, vp.vis_y1)
    pad_margin = 1.0
    z_muted, z_hi = [], []
    t_muted, t_hi = [], []
    p_muted, p_hi = [], []

    if faint_only:
        base_op = 0.16
    else:
        base_op = 1.0

    # 1. Filled zones
    for z in board.zones:
        if z.layer != layer:
            continue
        hi_color = None if faint_only else color_map.get(z.net)
        fill = "#94a3b8" if faint_only else (hi_color or MUTED_ZONE)
        f_op = 0.08 if faint_only else (0.38 if hi_color else 0.42)
        s_op = 0.14 if faint_only else (0.88 if hi_color else 0.55)
        s_w = 0.85 if hi_color else 0.45
        target = z_hi if hi_color else z_muted
        for poly in z.polygons:
            xs = [p[0] for p in poly]
            ys = [p[1] for p in poly]
            if not _intersects_box(min(xs), min(ys), max(xs), max(ys), vx0, vy0, vx1, vy1):
                continue
            pts_str = " ".join(f"{_fmt(px, 2)},{_fmt(py, 2)}" for px, py in (vp.pt(x, y) for x, y in poly))
            target.append(
                f'<polygon points="{pts_str}" fill="{fill}" fill-opacity="{_fmt(f_op, 2)}" '
                f'stroke="{fill}" stroke-opacity="{_fmt(s_op, 2)}" stroke-width="{_fmt(s_w, 2)}" '
                f'fill-rule="evenodd"/>'
            )

    # 2. Tracks (segments & arcs)
    for s in board.segments:
        if s.layer != layer:
            continue
        if not _intersects_box(min(s.x1, s.x2) - s.width, min(s.y1, s.y2) - s.width,
                               max(s.x1, s.x2) + s.width, max(s.y1, s.y2) + s.width,
                               vx0, vy0, vx1, vy1):
            continue
        hi_color = None if faint_only else color_map.get(s.net)
        col = "#94a3b8" if faint_only else (hi_color or MUTED_COPPER)
        sw = max(vp.sz(s.width), 0.75)
        x1, y1 = vp.pt(s.x1, s.y1)
        x2, y2 = vp.pt(s.x2, s.y2)
        op_attr = f' stroke-opacity="{_fmt(base_op, 2)}"' if faint_only else ""
        line = (
            f'<line x1="{_fmt(x1, 2)}" y1="{_fmt(y1, 2)}" x2="{_fmt(x2, 2)}" y2="{_fmt(y2, 2)}" '
            f'stroke="{col}" stroke-width="{_fmt(sw, 2)}" stroke-linecap="round"{op_attr}/>'
        )
        (t_hi if hi_color else t_muted).append(line)

    for a in board.arcs:
        if a.layer != layer or len(a.pts) < 2:
            continue
        xs = [p[0] for p in a.pts]
        ys = [p[1] for p in a.pts]
        if not _intersects_box(min(xs) - a.width, min(ys) - a.width, max(xs) + a.width, max(ys) + a.width,
                               vx0, vy0, vx1, vy1):
            continue
        hi_color = None if faint_only else color_map.get(a.net)
        col = "#94a3b8" if faint_only else (hi_color or MUTED_COPPER)
        sw = max(vp.sz(a.width), 0.75)
        pts_str = " ".join(f"{_fmt(px, 2)},{_fmt(py, 2)}" for px, py in (vp.pt(x, y) for x, y in a.pts))
        op_attr = f' stroke-opacity="{_fmt(base_op, 2)}"' if faint_only else ""
        pl = (
            f'<polyline points="{pts_str}" fill="none" stroke="{col}" '
            f'stroke-width="{_fmt(sw, 2)}" stroke-linecap="round" stroke-linejoin="round"{op_attr}/>'
        )
        (t_hi if hi_color else t_muted).append(pl)

    # 3. Pads
    for p in board.pads:
        if layer not in p.layers and not (p.pad_type == "np_thru_hole" and not faint_only):
            continue
        r_m = 0.5 * max(p.sx, p.sy, p.drill_max) + pad_margin
        if not _intersects_box(p.x - r_m, p.y - r_m, p.x + r_m, p.y + r_m, vx0, vy0, vx1, vy1):
            continue
        hi_color = None if faint_only else color_map.get(p.net)
        col = "#94a3b8" if faint_only else (hi_color or MUTED_PAD)
        elem = _render_pad_svg(p, vp, col, opacity=base_op, show_drill=not faint_only)
        (p_hi if hi_color else p_muted).append(elem)

    # 4. Vias
    for v in board.vias:
        if layer not in v.layers:
            continue
        r_m = 0.5 * max(v.size, v.drill) + 0.5
        if not _intersects_box(v.x - r_m, v.y - r_m, v.x + r_m, v.y + r_m, vx0, vy0, vx1, vy1):
            continue
        hi_color = None if faint_only else color_map.get(v.net)
        col = "#94a3b8" if faint_only else (hi_color or MUTED_PAD)
        cx, cy = vp.pt(v.x, v.y)
        r_out = max(vp.sz(0.5 * v.size), 1.1)
        r_in = max(vp.sz(0.5 * v.drill), 0.5)
        op_attr = f' opacity="{_fmt(base_op, 2)}"' if faint_only else ""
        via_svg = (
            f'<circle cx="{_fmt(cx, 2)}" cy="{_fmt(cy, 2)}" r="{_fmt(r_out, 2)}" fill="{col}"{op_attr}/>'
            + (
                f'<circle cx="{_fmt(cx, 2)}" cy="{_fmt(cy, 2)}" r="{_fmt(r_in, 2)}" fill="#ffffff"{op_attr}/>'
                if not faint_only else ""
            )
        )
        (p_hi if hi_color else p_muted).append(via_svg)

    return z_muted + z_hi + t_muted + t_hi + p_muted + p_hi


def _render_axes_svg(vp, clip_id, body_elements, *, target_ticks=5, extra_overlay=()):
    """Wrap rendered copper elements inside a crisp mm-framed SVG with axes and ticks."""
    px, py, pw, ph = vp.plot_x, vp.plot_y, vp.plot_w, vp.plot_h
    x_ticks = _nice_ticks(vp.vis_x0, vp.vis_x1, target_count=target_ticks)
    y_ticks = _nice_ticks(vp.vis_y0, vp.vis_y1, target_count=max(3, target_ticks - 1))

    grid_lines = []
    tick_elems = []
    for xv in x_ticks:
        tx, _ = vp.pt(xv, vp.vis_y0)
        if px - 0.5 <= tx <= px + pw + 0.5:
            grid_lines.append(
                f'<line x1="{_fmt(tx, 2)}" y1="{_fmt(py, 2)}" x2="{_fmt(tx, 2)}" y2="{_fmt(py + ph, 2)}" '
                f'stroke="#e2e8f0" stroke-width="0.6"/>'
            )
            tick_elems.append(
                f'<line x1="{_fmt(tx, 2)}" y1="{_fmt(py + ph, 2)}" x2="{_fmt(tx, 2)}" y2="{_fmt(py + ph + 4, 2)}" '
                f'stroke="#64748b" stroke-width="0.8"/>'
                f'<text x="{_fmt(tx, 2)}" y="{_fmt(py + ph + 14, 2)}" text-anchor="middle" '
                f'font-size="9" fill="#475569" font-family="ui-monospace,SFMono-Regular,Consolas,monospace">{_fmt(xv, 1)}</text>'
            )
    for yv in y_ticks:
        _, ty = vp.pt(vp.vis_x0, yv)
        if py - 0.5 <= ty <= py + ph + 0.5:
            grid_lines.append(
                f'<line x1="{_fmt(px, 2)}" y1="{_fmt(ty, 2)}" x2="{_fmt(px + pw, 2)}" y2="{_fmt(ty, 2)}" '
                f'stroke="#e2e8f0" stroke-width="0.6"/>'
            )
            tick_elems.append(
                f'<line x1="{_fmt(px - 4, 2)}" y1="{_fmt(ty, 2)}" x2="{_fmt(px, 2)}" y2="{_fmt(ty, 2)}" '
                f'stroke="#64748b" stroke-width="0.8"/>'
                f'<text x="{_fmt(px - 6, 2)}" y="{_fmt(ty + 3, 2)}" text-anchor="end" '
                f'font-size="9" fill="#475569" font-family="ui-monospace,SFMono-Regular,Consolas,monospace">{_fmt(yv, 1)}</text>'
            )

    axis_labels = (
        f'<text x="{_fmt(px + 0.5 * pw, 2)}" y="{_fmt(vp.svg_h - 4, 2)}" text-anchor="middle" '
        f'font-size="9" fill="#64748b" font-family="system-ui,sans-serif">X (mm)</text>'
        f'<text x="11" y="{_fmt(py + 0.5 * ph, 2)}" text-anchor="middle" '
        f'transform="rotate(-90 11 {_fmt(py + 0.5 * ph, 2)})" '
        f'font-size="9" fill="#64748b" font-family="system-ui,sans-serif">Y (mm)</text>'
    )

    return (
        f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {_fmt(vp.svg_w, 1)} {_fmt(vp.svg_h, 1)}" '
        f'width="100%" class="pcb-svg" data-mm-bounds="{_fmt(vp.x0, 3)},{_fmt(vp.y0, 3)},{_fmt(vp.x1, 3)},{_fmt(vp.y1, 3)}">'
        f'<defs><clipPath id="{_esc(clip_id)}">'
        f'<rect x="{_fmt(px, 2)}" y="{_fmt(py, 2)}" width="{_fmt(pw, 2)}" height="{_fmt(ph, 2)}"/>'
        f'</clipPath></defs>'
        f'<rect x="{_fmt(px, 2)}" y="{_fmt(py, 2)}" width="{_fmt(pw, 2)}" height="{_fmt(ph, 2)}" fill="{SUBSTRATE_FILL}"/>'
        + "".join(grid_lines)
        + f'<g clip-path="url(#{_esc(clip_id)})">'
        + "".join(body_elements)
        + "".join(extra_overlay)
        + "</g>"
        + f'<rect x="{_fmt(px, 2)}" y="{_fmt(py, 2)}" width="{_fmt(pw, 2)}" height="{_fmt(ph, 2)}" '
          f'fill="none" stroke="#94a3b8" stroke-width="0.9"/>'
        + "".join(tick_elems)
        + axis_labels
        + "</svg>"
    )


def render_layer_overview_svg(board, layer, rail_colors, clip_id, svg_w=460, svg_h=300):
    """Panel 1 SVG for one copper layer with selective power-rail coloring."""
    bx0, by0, bx1, by1 = board.bbox
    pad = max(1.5, 0.04 * max(bx1 - bx0, by1 - by0))
    vp = _Viewport((bx0 - pad, by0 - pad, bx1 + pad, by1 + pad), svg_w, svg_h)
    body = _render_copper_for_layer(board, layer, vp, rail_colors, faint_only=False)
    body.extend(_render_outline_svg(board, vp, stroke_w=1.1))
    if board.is_empty:
        cx, cy = vp.pt(0.5 * (bx0 + bx1), 0.5 * (by0 + by1))
        body.append(
            f'<text x="{_fmt(cx, 2)}" y="{_fmt(cy, 2)}" text-anchor="middle" font-size="11" '
            f'fill="#64748b" font-family="system-ui,sans-serif">Empty board (no copper items)</text>'
        )
    return _render_axes_svg(vp, clip_id, body, target_ticks=5)


def _render_pad_labels(board, vp, active_layer, implicated_nets, implicated_pads, max_labels=10):
    """Render concise, non-overlapping footprint refdes/pad labels inside a zoomed crop."""
    vx0, vy0, vx1, vy1 = vp.vis_x0, vp.vis_y0, vp.vis_x1, vp.vis_y1
    imp_net_set = set(implicated_nets)
    imp_pad_set = set(implicated_pads)
    cands = []
    for p in board.pads:
        if not p.ref or not (vx0 <= p.x <= vx1 and vy0 <= p.y <= vy1):
            continue
        is_imp_pad = p.label in imp_pad_set
        is_imp_net = bool(p.net and p.net in imp_net_set)
        on_active = active_layer in p.layers
        prio = (0 if is_imp_pad else (1 if is_imp_net else (2 if on_active else 3)), p.label)
        cands.append((prio, p))
    cands.sort(key=lambda item: item[0])

    placed = []
    elems = []
    for _, p in cands:
        if len(placed) >= max_labels:
            break
        px, py = vp.pt(p.x, p.y)
        if any(abs(px - ox) < 34.0 and abs(py - oy) < 12.0 for ox, oy in placed):
            continue
        placed.append((px, py))
        ly = py - max(vp.sz(0.5 * p.sy), 4.0) - 3.5
        if ly < vp.plot_y + 10.0:
            ly = py + max(vp.sz(0.5 * p.sy), 4.0) + 10.0
        lbl = _esc(p.label)
        elems.append(
            f'<text x="{_fmt(px, 2)}" y="{_fmt(ly, 2)}" text-anchor="middle" font-size="8.5" '
            f'font-weight="600" fill="#0f172a" stroke="#ffffff" stroke-width="2.4" '
            f'paint-order="stroke" font-family="ui-monospace,SFMono-Regular,Consolas,monospace">{lbl}</text>'
        )
    return elems


def render_finding_card_svg(board, finding, clip_id, svg_w=380, svg_h=270):
    """Panel 2 zoomed mm-framed SVG crop centered on a finding with red highlight ring."""
    half_span = 4.5
    if finding.drill_mm > 0.0:
        half_span = max(half_span, finding.drill_mm * 0.95)
    if len(finding.points) >= 2:
        d = math.hypot(finding.points[1][0] - finding.points[0][0], finding.points[1][1] - finding.points[0][1])
        if d <= 16.0:
            half_span = max(half_span, 0.75 * d + 2.5)
    half_span = min(half_span, 20.0)
    crop = (finding.x - half_span, finding.y - half_span * 0.75,
            finding.x + half_span, finding.y + half_span * 0.75)
    vp = _Viewport(crop, svg_w, svg_h)

    # Color ONLY the implicated nets brightly on the active layer.
    imp_colors = {
        net: FINDING_NET_PALETTE[idx % len(FINDING_NET_PALETTE)]
        for idx, net in enumerate(finding.nets)
    }

    body = []
    # Faint cross-layer context first.
    for other_layer in board.copper_layers:
        if other_layer != finding.layer:
            body.extend(_render_copper_for_layer(board, other_layer, vp, {}, faint_only=True))
    # Active layer copper with selective implicated-net coloring.
    body.extend(_render_copper_for_layer(board, finding.layer, vp, imp_colors, faint_only=False))
    body.extend(_render_outline_svg(board, vp, stroke_w=1.2))

    overlay = []
    # Dashed ratsnest vector for unconnected items with two endpoints.
    if finding.finding_class == "unconnected" and len(finding.points) >= 2:
        x1, y1 = vp.pt(*finding.points[0])
        x2, y2 = vp.pt(*finding.points[1])
        overlay.append(
            f'<line x1="{_fmt(x1, 2)}" y1="{_fmt(y1, 2)}" x2="{_fmt(x2, 2)}" y2="{_fmt(y2, 2)}" '
            f'stroke="{RING_RED}" stroke-width="1.3" stroke-dasharray="4 3" stroke-opacity="0.85"/>'
        )

    overlay.extend(_render_pad_labels(board, vp, finding.layer, finding.nets, finding.pads))

    # Crisp red highlight ring around the exact finding locus.
    rx, ry = vp.pt(finding.x, finding.y)
    ring_r = max(11.0, vp.sz(0.58 * finding.drill_mm) + 4.0) if finding.drill_mm > 0.0 else 13.0
    ring_r = min(ring_r, 0.38 * min(vp.plot_w, vp.plot_h))
    overlay.append(
        f'<g class="finding-ring" data-highlight-ring="true" data-cx="{_fmt(finding.x, 3)}" data-cy="{_fmt(finding.y, 3)}">'
        f'<circle cx="{_fmt(rx, 2)}" cy="{_fmt(ry, 2)}" r="{_fmt(ring_r + 2.0, 2)}" '
        f'fill="none" stroke="#ffffff" stroke-width="3.6" stroke-opacity="0.85"/>'
        f'<circle cx="{_fmt(rx, 2)}" cy="{_fmt(ry, 2)}" r="{_fmt(ring_r, 2)}" '
        f'fill="none" stroke="{RING_RED}" stroke-width="2.2"/>'
        f'<circle cx="{_fmt(rx, 2)}" cy="{_fmt(ry, 2)}" r="2.2" fill="{RING_RED}"/>'
        f'</g>'
    )
    return _render_axes_svg(vp, clip_id, body, target_ticks=4, extra_overlay=overlay)


def render_diff_crop_svg(board, diff_item, net_color, clip_id, svg_w=400, svg_h=270):
    """Panel 3 zoomed mm-framed SVG crop for either `(a) Before` or `(b) After`."""
    vp = _Viewport(diff_item.crop_bbox, svg_w, svg_h)
    color_map = {diff_item.net: net_color}
    body = []
    for other_layer in board.copper_layers:
        if other_layer != diff_item.layer:
            body.extend(_render_copper_for_layer(board, other_layer, vp, {}, faint_only=True))
    body.extend(_render_copper_for_layer(board, diff_item.layer, vp, color_map, faint_only=False))
    body.extend(_render_outline_svg(board, vp, stroke_w=1.2))
    overlay = _render_pad_labels(board, vp, diff_item.layer, [diff_item.net], [], max_labels=8)
    return _render_axes_svg(vp, clip_id, body, target_ticks=4, extra_overlay=overlay)


# ---------------------------------------------------------------------------
# Self-contained HTML report builder
# ---------------------------------------------------------------------------

_REPORT_CSS = """\
:root {
  --bg: #f8fafc;
  --card: #ffffff;
  --border: #94a3b8;
  --text: #0f172a;
  --muted: #475569;
  --subtle: #475569;
  --surface: #eef2f7;
  --selection: #fff4cd;
  --focus: #004599;
}
@media (prefers-color-scheme: light) { :root { color-scheme: light; } }
@media (prefers-color-scheme: dark) {
  :root {
    color-scheme: dark;
    --bg: #111827;
    --card: #192436;
    --border: #77879d;
    --text: #f1f5f9;
    --muted: #cbd5e1;
    --subtle: #bccade;
    --surface: #27374a;
    --selection: #453508;
    --focus: #ffdc70;
  }
}
body { font-variant-numeric: tabular-nums; }
:focus-visible { outline: 3px solid var(--focus); outline-offset: -3px; }
canvas:focus-visible { outline-color: #ffdc70; }
button[aria-pressed="true"] { text-decoration: underline; }
button[aria-pressed="true"]:focus-visible { outline-color: var(--card); }
.idiff-toolbar button, .idiff-cats button, #diff-change-list button { border-color: var(--muted); }
@media (prefers-contrast: more) {
  :root { --muted: var(--text); --subtle: var(--text); --border: var(--text); }
}
@media (forced-colors: active) {
  :root { --focus: Highlight; --border: CanvasText; }
  button[aria-selected="true"] { border-left: 5px solid Highlight; }
}
@media (prefers-reduced-motion: reduce) {
  * { animation: none; transition: none; scroll-behavior: auto; }
}
* { box-sizing: border-box; }
body {
  margin: 0;
  padding: 24px 28px 48px;
  background: var(--bg);
  color: var(--text);
  font-family: -apple-system, BlinkMacSystemFont, "Segoe UI", Roboto, Helvetica, Arial, sans-serif;
  line-height: 1.45;
}
.container { max-width: 1280px; margin: 0 auto; }
header.report-header {
  background: var(--card);
  border: 1px solid var(--border);
  border-radius: 10px;
  padding: 18px 22px;
  margin-bottom: 22px;
}
header.report-header h1 {
  margin: 0 0 6px;
  font-size: 22px;
  font-weight: 700;
  letter-spacing: -0.01em;
}
.meta-row {
  display: flex;
  flex-wrap: wrap;
  gap: 8px 18px;
  font-size: 13px;
  color: var(--muted);
}
.meta-pill {
  background: var(--surface);
  border: 1px solid var(--border);
  border-radius: 999px;
  padding: 2px 10px;
  font-size: 12px;
  color: var(--muted);
}
section.panel {
  background: var(--card);
  border: 1px solid var(--border);
  border-radius: 10px;
  padding: 18px 20px 20px;
  margin-bottom: 22px;
}
section.panel h2 {
  margin: 0 0 4px;
  font-size: 17px;
  font-weight: 700;
}
.panel-sub {
  margin: 0 0 14px;
  font-size: 13px;
  color: var(--subtle);
}
.layer-grid {
  display: grid;
  grid-template-columns: repeat(auto-fit, minmax(380px, 1fr));
  gap: 14px;
}
.finding-grid {
  display: grid;
  grid-template-columns: repeat(auto-fit, minmax(340px, 1fr));
  gap: 14px;
}
.card {
  border: 1px solid var(--border);
  border-radius: 8px;
  background: var(--card);
  overflow: hidden;
  display: flex;
  flex-direction: column;
}
.card-head {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 8px;
  padding: 8px 12px;
  background: var(--bg);
  border-bottom: 1px solid var(--border);
  font-size: 12.5px;
  font-weight: 600;
}
.card-body { padding: 8px 10px 6px; }
.card-caption {
  padding: 8px 12px 10px;
  border-top: 1px solid #eef2f6;
  font-size: 12px;
  color: var(--muted);
  background: var(--surface);
}
.pcb-svg { display: block; height: auto; }
.legend {
  display: flex;
  flex-wrap: wrap;
  gap: 10px 16px;
  margin-top: 14px;
  padding-top: 12px;
  border-top: 1px solid #eef2f6;
  font-size: 12.5px;
  color: var(--muted);
}
.swatch-item { display: inline-flex; align-items: center; gap: 6px; }
.swatch {
  display: inline-block;
  width: 13px;
  height: 13px;
  border-radius: 3px;
  border: 1px solid rgba(15, 23, 42, 0.22);
}
.badge {
  display: inline-block;
  padding: 1px 7px;
  border-radius: 999px;
  font-size: 12px;
  font-weight: 700;
  text-transform: uppercase;
  letter-spacing: 0.03em;
}
.sev-blocking, .sev-error { background: #fee2e2; color: #991b1b; border: 1px solid #fecaca; }
.sev-warning, .sev-major { background: #fef3c7; color: #92400e; border: 1px solid #fde68a; }
.sev-info, .sev-minor { background: #e0f2fe; color: #075985; border: 1px solid #bae6fd; }
.layer-tag {
  font-family: ui-monospace, SFMono-Regular, Consolas, monospace;
  font-size: 12px;
  padding: 1px 6px;
  border-radius: 4px;
  background: var(--surface);
  color: var(--text);
}
.pass-banner {
  border: 1px solid #bbf7d0;
  background: #f0fdf4;
  color: #166534;
  border-radius: 8px;
  padding: 12px 16px;
  font-size: 13.5px;
  font-weight: 600;
}
.diff-pair {
  border: 1px solid var(--border);
  border-radius: 8px;
  margin-bottom: 14px;
  overflow: hidden;
}
.diff-pair-grid {
  display: grid;
  grid-template-columns: repeat(2, minmax(0, 1fr));
  gap: 10px;
  padding: 10px;
  background: var(--card);
}
.diff-half-label {
  font-size: 12px;
  font-weight: 700;
  color: var(--muted);
  margin-bottom: 4px;
}
.diff-summary-bar {
  display: flex;
  flex-wrap: wrap;
  gap: 10px 18px;
  margin-bottom: 14px;
  padding: 8px 12px;
  background: var(--bg);
  border: 1px solid var(--border);
  border-radius: 6px;
  font-size: 12.5px;
  color: var(--muted);
}
.mono { font-family: ui-monospace, SFMono-Regular, Consolas, monospace; }
@media (max-width: 780px) {
  .diff-pair-grid { grid-template-columns: 1fr; }
}
"""


def _delta_str(before_val, after_val):
    diff = after_val - before_val
    sign = "+" if diff > 0 else ""
    return f"{before_val} &rarr; {after_val} ({sign}{diff})"


def build_report_html(
    board,
    *,
    title=None,
    highlight_nets=None,
    findings=None,
    all_findings_count=0,
    before_board=None,
    diff_items=None,
    diff_totals=None,
    interactive_diff=None,
    route_stats=None,
    drc_source_label="none",
):
    """Build the complete, deterministic, self-contained HTML report string."""
    rails = detect_power_rails(board, explicit_nets=highlight_nets)
    rail_colors = assign_rail_colors(rails)
    report_title = title or f"{board.board_name} — Visual PCB Audit Report"
    bx0, by0, bx1, by1 = board.bbox
    bw_mm, bh_mm = bx1 - bx0, by1 - by0
    total_zones = sum(len(z.polygons) for z in board.zones)
    all_net_names = sorted({p.net for p in board.pads if p.net} | {s.net for s in board.segments if s.net} | {z.net for z in board.zones if z.net})
    other_net_count = sum(1 for n in all_net_names if n not in rail_colors)

    # --- Header pills ---
    pills = [
        f'<span class="meta-pill">Board: <strong class="mono">{_esc(board.board_name)}</strong></span>',
        f'<span class="meta-pill">Size: <strong>{_fmt(bw_mm, 1)} &times; {_fmt(bh_mm, 1)} mm</strong></span>',
        f'<span class="meta-pill">Copper Layers: <strong>{len(board.copper_layers)}</strong> ({_esc(", ".join(board.copper_layers))})</span>',
        f'<span class="meta-pill">Pads: <strong>{len(board.pads)}</strong> &middot; Tracks: <strong>{len(board.segments) + len(board.arcs)}</strong> &middot; Vias: <strong>{len(board.vias)}</strong> &middot; Filled Zones: <strong>{total_zones}</strong></span>',
        f'<span class="meta-pill">Findings: <strong>{all_findings_count}</strong> ({_esc(drc_source_label)})</span>',
    ]
    if route_stats and "connections_routed" in route_stats and "connections" in route_stats:
        pills.append(
            f'<span class="meta-pill">HyperRoute: <strong>{route_stats["connections_routed"]}/{route_stats["connections"]}</strong> routed</span>'
        )

    # --- Panel 1: Per-Layer Power-Rail Copper Overview ---
    layer_cards = []
    for idx, layer in enumerate(board.copper_layers):
        ltype = board.layer_types.get(layer, "signal").title()
        l_segs = sum(1 for s in board.segments if s.layer == layer) + sum(1 for a in board.arcs if a.layer == layer)
        l_zones = sum(len(z.polygons) for z in board.zones if z.layer == layer)
        l_pads = sum(1 for p in board.pads if layer in p.layers)
        svg = render_layer_overview_svg(board, layer, rail_colors, clip_id=f"clip-p1-{idx}")
        layer_cards.append(
            f'<div class="card" data-panel="overview" data-layer="{_esc(layer)}">'
            f'<div class="card-head">'
            f'<span><span class="layer-tag">{_esc(layer)}</span> &middot; {_esc(ltype)}</span>'
            f'<span class="mono" style="font-weight:400;color:var(--muted);">{l_zones} zones &middot; {l_segs} tracks &middot; {l_pads} pads</span>'
            f'</div>'
            f'<div class="card-body">{svg}</div>'
            f'</div>'
        )

    legend_items = []
    for net in rails:
        col = rail_colors[net]
        p_cnt = sum(1 for p in board.pads if p.net == net)
        z_cnt = sum(len(z.polygons) for z in board.zones if z.net == net)
        detail = f"{p_cnt} pads" + (f", {z_cnt} pours" if z_cnt else "")
        legend_items.append(
            f'<span class="swatch-item" data-rail="{_esc(net)}" data-color="{col}">'
            f'<span class="swatch" style="background:{col};"></span>'
            f'<strong class="mono">{_esc(net)}</strong> <span style="color:var(--muted);">({detail})</span>'
            f'</span>'
        )
    legend_items.append(
        f'<span class="swatch-item" data-rail="__other__" data-color="{MUTED_COPPER}">'
        f'<span class="swatch" style="background:{MUTED_COPPER};"></span>'
        f'<span>Other nets ({other_net_count})</span>'
        f'</span>'
    )

    panel1_html = (
        '<section class="panel" id="panel-power-rails">'
        '<h2>1. Per-Layer Power-Rail Copper Overview</h2>'
        '<p class="panel-sub">Top-to-bottom copper stack as seen from top. Selective color highlights GND and supply rails; all other copper is rendered in muted grey (<span class="mono">#c8ccd0</span>).</p>'
        f'<div class="layer-grid">{"".join(layer_cards)}</div>'
        f'<div class="legend">{"".join(legend_items)}</div>'
        '</section>'
    )

    # --- Panel 2: Worst-First Cropped Visual Finding Cards ---
    findings_list = list(findings or ())
    if findings_list:
        finding_cards = []
        for idx, f in enumerate(findings_list):
            svg = render_finding_card_svg(board, f, clip_id=f"clip-p2-{idx}")
            count_note = f" &middot; {f.class_count} total" if f.class_count > 1 else ""
            nets_str = ", ".join(f.nets) if f.nets else "—"
            pads_str = ", ".join(f.pads) if f.pads else "—"
            finding_cards.append(
                f'<div class="card" data-panel="finding" data-finding-class="{_esc(f.finding_class)}" data-severity="{_esc(f.severity)}">'
                f'<div class="card-head">'
                f'<span><span class="badge sev-{_esc(f.severity)}">{_esc(f.severity)}</span> '
                f'<span class="mono">{_esc(f.finding_class)}</span>{count_note}</span>'
                f'<span><span class="layer-tag">{_esc(f.layer)}</span> '
                f'<span class="mono" style="font-weight:400;color:var(--muted);">({_fmt(f.x, 2)}, {_fmt(f.y, 2)}) mm</span></span>'
                f'</div>'
                f'<div class="card-body">{svg}</div>'
                f'<div class="card-caption">'
                f'<strong>{_esc(f.rule_label)}:</strong> {_esc(f.description)}<br/>'
                f'<span style="color:var(--muted);">Nets: <span class="mono">{_esc(nets_str)}</span> &middot; '
                f'Pads: <span class="mono">{_esc(pads_str)}</span> &middot; Source: {_esc(f.source)}</span>'
                f'</div>'
                f'</div>'
            )
        panel2_body = f'<div class="finding-grid">{"".join(finding_cards)}</div>'
    else:
        panel2_body = (
            '<div class="pass-banner" data-zero-findings="true">'
            'Zero active findings — no DRC violations, unconnected items, or fab-limit failures reported.'
            '</div>'
        )

    panel2_html = (
        '<section class="panel" id="panel-findings">'
        '<h2>2. Worst-First Visual Finding Cards</h2>'
        '<p class="panel-sub">One worst instance per rule class, sorted by severity. Active-layer implicated nets are highlighted; unrelated copper is muted grey, non-active layers are faint context, and a red ring marks the exact finding coordinate.</p>'
        f'{panel2_body}'
        '</section>'
    )

    # --- Panel 3: Side-by-Side Before / After Zoomed Copper Diff Crops ---
    panel3_html = ""
    if before_board is not None:
        diffs = list(diff_items or ())
        totals = diff_totals or {}
        summary_bar = (
            '<div class="diff-summary-bar">'
            f'<span><strong>Before:</strong> <span class="mono">{_esc(before_board.board_name)}</span> &rarr; '
            f'<strong>After:</strong> <span class="mono">{_esc(board.board_name)}</span></span>'
            f'<span>Changed nets: <strong>{totals.get("changed_nets", len(diffs))}</strong></span>'
            f'<span>Tracks: <strong>{_delta_str(totals.get("segments_before", 0), totals.get("segments_after", 0))}</strong></span>'
            f'<span>Vias: <strong>{_delta_str(totals.get("vias_before", 0), totals.get("vias_after", 0))}</strong></span>'
            f'<span>Filled Zones: <strong>{_delta_str(totals.get("zones_before", 0), totals.get("zones_after", 0))}</strong></span>'
            '</div>'
        )
        changes = totals.get("net_changes", {})
        other = totals.get("other_board_data", [])
        track_delta = totals.get("track_count_delta", 0)
        track_changes = totals.get("track_count_changes", {})
        summary_bar += f'<p class="panel-sub">{_esc(_DIFF_SCOPE)}</p>'
        if track_delta or track_changes:
            net_parts = [
                f"{_esc(net)} ({info['before']} &rarr; {info['after']})"
                for net, info in list(track_changes.items())[:8]
            ]
            if len(track_changes) > 8:
                net_parts.append(f"and {len(track_changes) - 8} more nets")
            detail = f" ({', '.join(net_parts)})" if net_parts else ""
            summary_bar += (
                f'<p class="panel-sub" data-track-count-change="true">'
                f'<strong>Track count changed:</strong> '
                f'{_delta_str(totals.get("track_count_before", 0), totals.get("track_count_after", 0))}'
                f'{detail}.</p>'
            )
        if other:
            summary_bar += f'<p class="outline-warning"><strong>other board data differs</strong> ({_esc(", ".join(other))})</p>'
        if changes:
            summary_bar += "<ul>" + "".join(
                f'<li><strong>{_esc(net)}</strong> ({_esc(", ".join(kinds))})</li>'
                for net, kinds in changes.items()) + "</ul>"
        if diffs:
            diff_blocks = []
            for idx, d in enumerate(diffs):
                net_col = rail_colors.get(d.net, FINDING_NET_PALETTE[idx % len(FINDING_NET_PALETTE)])
                svg_a = render_diff_crop_svg(before_board, d, net_col, clip_id=f"clip-p3-{idx}a")
                svg_b = render_diff_crop_svg(board, d, net_col, clip_id=f"clip-p3-{idx}b")
                drc_part = ""
                if d.drc_before is not None and d.drc_after is not None:
                    drc_part += f" &middot; DRC: {_delta_str(d.drc_before, d.drc_after)}"
                if d.unconn_before is not None and d.unconn_after is not None:
                    drc_part += f" &middot; Unconnected: {_delta_str(d.unconn_before, d.unconn_after)}"
                diff_blocks.append(
                    f'<div class="diff-pair" data-panel="diff" data-diff-net="{_esc(d.net)}" data-layer="{_esc(d.layer)}">'
                    f'<div class="card-head">'
                    f'<span><span class="swatch" style="background:{net_col};vertical-align:middle;margin-right:6px;"></span>'
                    f'Net <span class="mono">{_esc(d.net)}</span></span>'
                    f'<span class="layer-tag">{_esc(d.layer)}</span>'
                    f'</div>'
                    f'<div class="diff-pair-grid">'
                    f'<div><div class="diff-half-label">(a) Before</div>{svg_a}</div>'
                    f'<div><div class="diff-half-label">(b) After</div>{svg_b}</div>'
                    f'</div>'
                    f'<div class="card-caption">'
                    f'<strong>Delta on <span class="mono">{_esc(d.net)}</span>:</strong> '
                    f'Tracks {_delta_str(d.segs_before, d.segs_after)} '
                    f'({_fmt(d.len_before_mm, 1)} &rarr; {_fmt(d.len_after_mm, 1)} mm) &middot; '
                    f'Vias {_delta_str(d.vias_before, d.vias_after)} &middot; '
                    f'Zones {_delta_str(d.zones_before, d.zones_after)}{drc_part}'
                    f'</div>'
                    f'</div>'
                )
            p3_body = "".join(diff_blocks)
        elif other or changes:
            p3_body = ""
        else:
            p3_body = (
                '<div class="pass-banner" data-no-copper-diff="true">'
                'The compared board records agree.'
                '</div>'
            )
        panel3_html = (
            '<section class="panel" id="panel-diff">'
            '<h2>3. Before / After Zoomed Copper Diff Crops</h2>'
            '<p class="panel-sub">Each pair shows the same area. Colour identifies the selected net.</p>'
            f'{summary_bar}{p3_body}'
            '</section>'
        )

    panel4_html = _render_interactive_diff_panel(interactive_diff) + "\n" if interactive_diff is not None else ""
    extra_css = _INTERACTIVE_DIFF_CSS if interactive_diff is not None else ""
    outline_html = f'<p class="outline-warning">{_esc(board.outline_warning)}</p>\n' if board.outline_warning else ""
    return (
        '<!DOCTYPE html>\n'
        '<html lang="en">\n'
        '<head>\n'
        '<meta charset="utf-8"/>\n'
        '<meta name="viewport" content="width=device-width, initial-scale=1"/>\n'
        f'<title>{_esc(report_title)}</title>\n'
        f'<style>\n{_REPORT_CSS}{extra_css}</style>\n'
        '</head>\n'
        '<body>\n'
        '<main class="container">\n'
        '<header class="report-header">\n'
        f'<h1>{_esc(report_title)}</h1>\n'
        f'<div class="meta-row">{"".join(pills)}</div>\n'
        '</header>\n'
        f'{outline_html}'
        f'{panel1_html}\n'
        f'{panel2_html}\n'
        f'{panel3_html}\n'
        f'{panel4_html}'
        '</main>\n'
        '</body>\n'
        '</html>\n'
    )


def generate_visual_report(
    pcb_path,
    out_html_path,
    *,
    before_path=None,
    drc_json_path=None,
    run_drc=False,
    before_drc_json_path=None,
    route_json_path=None,
    max_drill_mm=None,
    max_cards=6,
    max_diffs=4,
    highlight_nets=None,
    diff_nets=None,
    interactive_diff=False,
    title=None,
    json_summary_path=None,
):
    """End-to-end report generation returning the deterministic summary dict."""
    if interactive_diff and not before_path:
        raise VisualReportError("--interactive-diff requires --before")
    board = parse_kicad_pcb_file(pcb_path)
    before_board = parse_kicad_pcb_file(before_path) if before_path else None

    drc_data = None
    drc_source_label = "no DRC"
    if run_drc:
        drc_data = run_kicad_drc(pcb_path)
        drc_source_label = "kicad-cli DRC"
    elif drc_json_path:
        drc_data = load_drc_json_file(drc_json_path)
        drc_source_label = "DRC JSON"

    before_drc_data = load_drc_json_file(before_drc_json_path) if before_drc_json_path else None

    all_findings = []
    if drc_data is not None:
        all_findings.extend(parse_drc_findings(drc_data, board))
    if max_drill_mm is not None:
        all_findings.extend(check_max_drill(board, max_drill_mm))
        if drc_source_label == "no DRC":
            drc_source_label = f"fab max-drill <= {_fmt(max_drill_mm, 2)} mm"
        else:
            drc_source_label += f" + max-drill <= {_fmt(max_drill_mm, 2)} mm"

    route_stats = None
    if route_json_path:
        r_findings, route_stats = load_route_json_findings(route_json_path, board)
        all_findings.extend(r_findings)

    worst_findings = select_worst_findings(all_findings, max_cards=max_cards)

    diff_items = []
    diff_totals = None
    idiff_data = None
    if before_board is not None:
        diff_items, diff_totals = compute_board_diff(
            before_board, board,
            diff_nets=diff_nets,
            max_diffs=max_diffs,
            before_drc=before_drc_data,
            after_drc=drc_data,
        )
        if interactive_diff:
            idiff_data = compute_interactive_diff(
                before_board, board,
                before_drc=before_drc_data,
                after_drc=drc_data,
            )

    rails = detect_power_rails(board, explicit_nets=highlight_nets)
    rail_colors = assign_rail_colors(rails)

    html_doc = build_report_html(
        board,
        title=title,
        highlight_nets=rails,
        findings=worst_findings,
        all_findings_count=len(all_findings),
        before_board=before_board,
        diff_items=diff_items,
        diff_totals=diff_totals,
        interactive_diff=idiff_data,
        route_stats=route_stats,
        drc_source_label=drc_source_label,
    )

    out_dir = os.path.dirname(os.path.abspath(out_html_path))
    if out_dir:
        os.makedirs(out_dir, exist_ok=True)
    with open(out_html_path, "w", encoding="utf-8", newline="\n") as f:
        f.write(html_doc)

    html_sha256 = hashlib.sha256(html_doc.encode("utf-8")).hexdigest()
    summary = {
        "schema_version": 1,
        "board": board.board_name,
        "copper_layers": list(board.copper_layers),
        "bbox_mm": [round(v, 3) for v in board.bbox],
        "counts": {
            "footprints": len(board.footprints),
            "pads": len(board.pads),
            "segments": len(board.segments),
            "arcs": len(board.arcs),
            "vias": len(board.vias),
            "filled_zone_polygons": sum(len(z.polygons) for z in board.zones),
        },
        "highlighted_rails": [{"net": n, "color": rail_colors[n]} for n in rails],
        "findings_total": len(all_findings),
        "finding_cards": [
            {
                "class": f.finding_class,
                "label": f.rule_label,
                "severity": f.severity,
                "layer": f.layer,
                "x_mm": round(f.x, 3),
                "y_mm": round(f.y, 3),
                "nets": list(f.nets),
                "pads": list(f.pads),
                "class_count": f.class_count,
                "source": f.source,
                "description": f.description,
            }
            for f in worst_findings
        ],
        "html_sha256": html_sha256,
    }
    if board.outline_warning:
        summary["outline_warning"] = board.outline_warning
    if before_board is not None:
        summary["diff"] = {
            "before_board": before_board.board_name,
            "after_board": board.board_name,
            "totals": diff_totals,
            "items": [
                {
                    "net": d.net,
                    "layer": d.layer,
                    "crop_bbox_mm": [round(v, 3) for v in d.crop_bbox],
                    "segments_before": d.segs_before,
                    "segments_after": d.segs_after,
                    "vias_before": d.vias_before,
                    "vias_after": d.vias_after,
                    "zones_before": d.zones_before,
                    "zones_after": d.zones_after,
                }
                for d in diff_items
            ],
        }
        if idiff_data is not None:
            summary["diff"]["interactive"] = {
                "total_changes": len(idiff_data["changes"]),
                "category_counts": dict(idiff_data["category_counts"]),
                "change_types": sorted({c["type"] for c in idiff_data["changes"]}),
                "changes": list(idiff_data["changes"]),
            }
    if route_stats:
        summary["route_stats"] = route_stats

    if json_summary_path:
        s_dir = os.path.dirname(os.path.abspath(json_summary_path))
        if s_dir:
            os.makedirs(s_dir, exist_ok=True)
        with open(json_summary_path, "w", encoding="utf-8", newline="\n") as f:
            json.dump(summary, f, indent=2, sort_keys=True)
            f.write("\n")

    return summary


# ---------------------------------------------------------------------------
# CLI
# ---------------------------------------------------------------------------

def build_parser():
    p = argparse.ArgumentParser(
        description="Generate a zero-SWIG, selective-color SVG/HTML visual PCB audit & diff report.",
    )
    p.add_argument("--pcb", required=True, help="Input KiCad `.kicad_pcb` file (or After board when --before is set).")
    p.add_argument("--out", required=True, help="Output self-contained HTML report path.")
    p.add_argument("--before", default=None, help="Optional Before `.kicad_pcb` file for Panel 3 side-by-side copper diff.")
    drc_group = p.add_mutually_exclusive_group()
    drc_group.add_argument("--drc-json", default=None, help="Pre-generated `kicad-cli pcb drc --format json` file.")
    drc_group.add_argument("--run-drc", action="store_true", help="Invoke `kicad-cli pcb drc --format json` automatically.")
    p.add_argument("--before-drc-json", default=None, help="Optional DRC JSON for the --before board.")
    p.add_argument("--route-json", default=None, help="Optional HyperRoute JSON report for unrouted/off-board findings.")
    p.add_argument("--max-drill-mm", type=float, default=None, help="Optional fab max-drill threshold in mm (emits blocking max-drill findings).")
    p.add_argument("--max-cards", type=int, default=6, help="Maximum worst-first finding cards in Panel 2 (default: 6).")
    p.add_argument("--max-diffs", type=int, default=4, help="Maximum paired before/after diff crops in Panel 3 (default: 4).")
    p.add_argument("--highlight-nets", action="append", default=[], help="Comma-separated or repeated rail net names to color in Panel 1.")
    p.add_argument("--diff-nets", action="append", default=[], help="Select crops by net name. Use commas or repeat the option.")
    p.add_argument("--interactive-diff", action="store_true", help="Include the interactive full-board dimmed-overlay Canvas diff panel (requires --before).")
    p.add_argument("--title", default=None, help="Optional custom HTML report title.")
    p.add_argument("--json-summary", default=None, help="Optional output path for deterministic JSON summary.")
    return p


def main(argv=None):
    parser = build_parser()
    args = parser.parse_args(argv)
    try:
        summary = generate_visual_report(
            args.pcb,
            args.out,
            before_path=args.before,
            drc_json_path=args.drc_json,
            run_drc=args.run_drc,
            before_drc_json_path=args.before_drc_json,
            route_json_path=args.route_json,
            max_drill_mm=args.max_drill_mm,
            max_cards=args.max_cards,
            max_diffs=args.max_diffs,
            highlight_nets=_parse_net_list_arg(args.highlight_nets) or None,
            diff_nets=_parse_net_list_arg(args.diff_nets) or None,
            interactive_diff=args.interactive_diff,
            title=args.title,
            json_summary_path=args.json_summary,
        )
    except VisualReportError as exc:
        print(f"visual_report.py: error: {exc}", file=sys.stderr)
        return 2
    print(json.dumps({
        "board": summary["board"],
        "layers": len(summary["copper_layers"]),
        "findings_total": summary["findings_total"],
        "finding_cards": len(summary["finding_cards"]),
        "html_sha256": summary["html_sha256"],
    }, sort_keys=True))
    return 0


if __name__ == "__main__":
    sys.exit(main())
