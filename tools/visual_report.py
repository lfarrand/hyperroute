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
      [--title "Title"] [--json-summary SUMMARY.json]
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
            pat_n = _child(pad_n, "at")
            px_rel = _float(pat_n[1], 0.0) if (pat_n and len(pat_n) > 2) else 0.0
            py_rel = _float(pat_n[2], 0.0) if (pat_n and len(pat_n) > 2) else 0.0
            prot = _float(pat_n[3], frot) if (pat_n and len(pat_n) > 3) else frot
            wx, wy = _transform_pt(px_rel, py_rel, fx, fy, frot)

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

        poly_n = _child(z_n, "polygon")
        outline = _extract_pts(_child(poly_n, "pts")) if poly_n else []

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
                zones.append(ZoneFill(net=znet, layer=flayer, polygons=polys, outline=outline, uuid=zuid))
                if zuid and zuid not in uuid_index:
                    cx = sum(p[0] for p in polys[0]) / len(polys[0])
                    cy = sum(p[1] for p in polys[0]) / len(polys[0])
                    uuid_index[zuid] = {"kind": "zone", "net": znet, "layer": flayer, "layers": [flayer], "x": cx, "y": cy}
        elif len(outline) >= 3:
            zl_n = _child(z_n, "layer")
            zls_n = _child(z_n, "layers")
            zlayers = [str(zl_n[1])] if (zl_n and len(zl_n) > 1) else _expand_layers(zls_n[1:] if zls_n else (), copper_layers)
            for flayer in zlayers:
                zones.append(ZoneFill(net=znet, layer=flayer, polygons=[], outline=outline, uuid=zuid))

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
  --border: #dbe2ea;
  --text: #0f172a;
  --muted: #475569;
  --subtle: #64748b;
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
  background: #f1f5f9;
  border: 1px solid #e2e8f0;
  border-radius: 999px;
  padding: 2px 10px;
  font-size: 12px;
  color: #334155;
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
  background: #ffffff;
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
  background: #f8fafc;
  border-bottom: 1px solid var(--border);
  font-size: 12.5px;
  font-weight: 600;
}
.card-body { padding: 8px 10px 6px; }
.card-caption {
  padding: 8px 12px 10px;
  border-top: 1px solid #eef2f6;
  font-size: 12px;
  color: #334155;
  background: #fcfdff;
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
  color: #334155;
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
  font-size: 11px;
  font-weight: 700;
  text-transform: uppercase;
  letter-spacing: 0.03em;
}
.sev-blocking, .sev-error { background: #fee2e2; color: #991b1b; border: 1px solid #fecaca; }
.sev-warning, .sev-major { background: #fef3c7; color: #92400e; border: 1px solid #fde68a; }
.sev-info, .sev-minor { background: #e0f2fe; color: #075985; border: 1px solid #bae6fd; }
.layer-tag {
  font-family: ui-monospace, SFMono-Regular, Consolas, monospace;
  font-size: 11px;
  padding: 1px 6px;
  border-radius: 4px;
  background: #e2e8f0;
  color: #1e293b;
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
  background: #ffffff;
}
.diff-half-label {
  font-size: 12px;
  font-weight: 700;
  color: #334155;
  margin-bottom: 4px;
}
.diff-summary-bar {
  display: flex;
  flex-wrap: wrap;
  gap: 10px 18px;
  margin-bottom: 14px;
  padding: 8px 12px;
  background: #f8fafc;
  border: 1px solid var(--border);
  border-radius: 6px;
  font-size: 12.5px;
  color: #334155;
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
            f'<span class="mono" style="font-weight:400;color:#64748b;">{l_zones} zones &middot; {l_segs} tracks &middot; {l_pads} pads</span>'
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
            f'<strong class="mono">{_esc(net)}</strong> <span style="color:#64748b;">({detail})</span>'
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
                f'<span class="mono" style="font-weight:400;color:#64748b;">({_fmt(f.x, 2)}, {_fmt(f.y, 2)}) mm</span></span>'
                f'</div>'
                f'<div class="card-body">{svg}</div>'
                f'<div class="card-caption">'
                f'<strong>{_esc(f.rule_label)}:</strong> {_esc(f.description)}<br/>'
                f'<span style="color:#64748b;">Nets: <span class="mono">{_esc(nets_str)}</span> &middot; '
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

    outline_html = f'<p class="outline-warning">{_esc(board.outline_warning)}</p>\n' if board.outline_warning else ""
    return (
        '<!DOCTYPE html>\n'
        '<html lang="en">\n'
        '<head>\n'
        '<meta charset="utf-8"/>\n'
        '<meta name="viewport" content="width=device-width, initial-scale=1"/>\n'
        f'<title>{_esc(report_title)}</title>\n'
        f'<style>\n{_REPORT_CSS}</style>\n'
        '</head>\n'
        '<body>\n'
        '<div class="container">\n'
        '<header class="report-header">\n'
        f'<h1>{_esc(report_title)}</h1>\n'
        f'<div class="meta-row">{"".join(pills)}</div>\n'
        '</header>\n'
        f'{outline_html}'
        f'{panel1_html}\n'
        f'{panel2_html}\n'
        f'{panel3_html}\n'
        '</div>\n'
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
    title=None,
    json_summary_path=None,
):
    """End-to-end report generation returning the deterministic summary dict."""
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
    if before_board is not None:
        diff_items, diff_totals = compute_board_diff(
            before_board, board,
            diff_nets=diff_nets,
            max_diffs=max_diffs,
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
