#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Zero-SWIG placement-alternative scorer via actual routing and KiCad DRC (Plan item 61).

Evaluates PCB placement alternatives by actually routing them with `hyperroute` and verifying
every candidate with `kicad-cli pcb drc --format json` — using pure Python stdlib only
(zero `import pcbnew`, zero third-party packages).

Capabilities:
  1. Lossless span-based `.kicad_pcb` (KiCad 6-10) parser and footprint pose transformer
     refusing any move/rotation of locked footprints (`"footprint_locked"`).
  2. Reference-free input staging (`build_reference_free_board`): keeps fixed/locked parts
     in place, strips designer copper tracks/vias, discards original movable coordinates,
     and stages movable parts deterministically off-board by natural refdes order.
  3. Pure-Python `.kicad_pcb -> .dsn` exporter, `.ses -> .kicad_pcb` importer, and geometric
     pad-group connectivity evaluator (no SWIG `pcbnew`).
  4. Placement candidate scorer (`score_placement_candidate` & `compare_placement_alternatives`)
     reporting proxy HPWL, coarse grid congestion, domain separation, moved parts, clean net
     and pad-group scores, vias, wirelength, deterministic routing work (`expansions`), and
     new KiCad DRC violations (`0` required to accept), strictly distinguishing placement gains
     from fixed-placement controls.
  5. Proxy-vs-actual rank inversion detector (`detect_proxy_rank_inversions`) flagging every
     candidate pair where proxy HPWL or congestion disagrees with achieved routing quality.
  6. Built-in deterministic evaluation protocols:
     - HeyPCB LED-matrix single-part orientation recovery (unlocked & locked verification),
     - Reference-free functional-block-guided vs flat mixed-signal placement A/B,
     - Synthetic proxy-vs-actual rank-inversion demonstration.
"""
import argparse
from collections import Counter, defaultdict
from concurrent.futures import ThreadPoolExecutor
from dataclasses import dataclass, field
import hashlib
import json
import math
import os
import re
import shutil
import sys
import tempfile
import uuid

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)

import kicad_roundtrip as rt  # noqa: E402
import kicad_noswig as ns  # noqa: E402
import session_copper as sc  # noqa: E402

SCHEMA_VERSION = 1
OUTLINE_ERR_MM = 0.005

_SEXPR_TOKEN_RE = re.compile(r'"(?:[^"\\]|\\.)*"|[()]|#[^\n]*|[^\s()"]+')
_UNESCAPE_MAP = {"n": "\n", "r": "\r", "t": "\t", '"': '"', "\\": "\\"}
_NATURAL_REF_RE = re.compile(r"([A-Za-z]+|\d+)")
_DSN_BARE_RE = re.compile(r"^[A-Za-z0-9_./:+*-]+$")

DEFAULT_RULES = {
    "clearance_mm": 0.2,
    "track_width_mm": 0.2,
    "min_track_width_mm": 0.15,
    "via_diameter_mm": 0.6,
    "via_drill_mm": 0.3,
    "min_copper_edge_mm": 0.5,
    "min_hole_to_hole_mm": 0.25,
}


class PlacementEvalError(Exception):
    """Error raised on malformed inputs or failed external tool invocation."""


# ---------------------------------------------------------------------------
# Basic formatting, sanitization, and geometry helpers
# ---------------------------------------------------------------------------

def _fmt_mm(val, places=4):
    v = round(float(val), places)
    if abs(v) < 10 ** (-places):
        v = 0.0
    s = f"{v:.{places}f}"
    if "." in s:
        s = s.rstrip("0").rstrip(".")
    return "0" if s in ("", "-0") else s


def _norm_angle(deg):
    a = float(deg) % 360.0
    if abs(a) < 1e-9 or abs(a - 360.0) < 1e-9:
        return 0.0
    return round(a, 6)


def _natural_ref_key(ref):
    parts = _NATURAL_REF_RE.findall(str(ref or ""))
    return tuple((0, int(p)) if p.isdigit() else (1, p.lower()) for p in parts)


def _det_uuid(namespace, key):
    digest = bytearray(hashlib.sha256(f"{namespace}:{key}".encode("utf-8")).digest()[:16])
    digest[6] = (digest[6] & 0x0F) | 0x40
    digest[8] = (digest[8] & 0x3F) | 0x80
    return str(uuid.UUID(bytes=bytes(digest)))


def kicad_rotate_point(px, py, deg):
    """Rotate local point `(px, py)` in KiCad board coordinates (+X right, +Y down, +deg CCW)."""
    rem = _norm_angle(deg)
    if abs(rem) < 1e-9:
        return float(px), float(py)
    if abs(rem - 90.0) < 1e-9:
        return float(py), -float(px)
    if abs(rem - 180.0) < 1e-9:
        return -float(px), -float(py)
    if abs(rem - 270.0) < 1e-9:
        return -float(py), float(px)
    rad = math.radians(rem)
    c = math.cos(rad)
    s = math.sin(rad)
    return float(px) * c + float(py) * s, -float(px) * s + float(py) * c


def _safe_basename(path, fallback="board"):
    if not path:
        return fallback
    norm = str(path).replace("\\", "/")
    base = norm.rstrip("/").rsplit("/", 1)[-1]
    return base or fallback


def _sanitize_text(text):
    """Strip any accidental local filesystem absolute paths from text."""
    s = str(text or "")
    s = re.sub(
        r"(?<![A-Za-z0-9_])[A-Za-z]:[\\/][^\s\"'<>|;,)]+",
        lambda m: _safe_basename(m.group(0)),
        s,
    )
    s = re.sub(
        r"(?<![A-Za-z0-9_])/(?:tmp|var|home|Users|private|opt|usr|etc|mnt|root)/[^\s\"'<>|;,)]+",
        lambda m: _safe_basename(m.group(0)),
        s,
    )
    return s


def sanitize_path_free(obj):
    """Recursively scrub local filesystem absolute paths from JSON-serializable payloads."""
    if isinstance(obj, str):
        return _sanitize_text(obj)
    if isinstance(obj, list):
        return [sanitize_path_free(x) for x in obj]
    if isinstance(obj, tuple):
        return [sanitize_path_free(x) for x in obj]
    if isinstance(obj, dict):
        return {str(k): sanitize_path_free(v) for k, v in obj.items()}
    return obj


def serialize_report_json(report, *, indent=2):
    """Serialize a deterministic, path-free schema_version=1 JSON report string."""
    payload = sanitize_path_free(report)
    if isinstance(payload, dict) and "schema_version" not in payload:
        payload = {"schema_version": SCHEMA_VERSION, **payload}
    return json.dumps(payload, indent=indent, sort_keys=True) + "\n"


# ---------------------------------------------------------------------------
# Lossless S-expression span parser and editor
# ---------------------------------------------------------------------------

@dataclass
class SAtom:
    value: str
    quoted: bool
    start: int
    end: int


@dataclass
class SList:
    items: list
    start: int
    end: int

    @property
    def head(self):
        if self.items and isinstance(self.items[0], SAtom):
            return self.items[0].value
        return ""

    def find(self, tag):
        for it in self.items[1:]:
            if isinstance(it, SList) and it.head == tag:
                return it
        return None

    def find_all(self, tag):
        return [it for it in self.items[1:] if isinstance(it, SList) and it.head == tag]

    def atom_at(self, idx, default=""):
        if 0 <= idx < len(self.items) and isinstance(self.items[idx], SAtom):
            return self.items[idx].value
        return default

    def float_at(self, idx, default=0.0):
        raw = self.atom_at(idx, "")
        try:
            return float(raw)
        except ValueError:
            return default


def parse_sexpr_spans(text):
    """Parse KiCad S-expression text into `SList`/`SAtom` trees preserving exact character spans."""
    roots = []
    stack = []
    for m in _SEXPR_TOKEN_RE.finditer(text):
        tok = m.group(0)
        start, end = m.start(), m.end()
        if tok[0] == "#":
            continue
        if tok == "(":
            node = SList(items=[], start=start, end=-1)
            if stack:
                stack[-1].items.append(node)
            else:
                roots.append(node)
            stack.append(node)
        elif tok == ")":
            if not stack:
                raise PlacementEvalError(f"malformed S-expression: unexpected ')' at offset {start}")
            node = stack.pop()
            node.end = end
        elif tok[0] == '"':
            inner = tok[1:-1]
            if "\\" in inner:
                inner = re.sub(r"\\(.)", lambda em: _UNESCAPE_MAP.get(em.group(1), em.group(1)), inner)
            atom = SAtom(value=inner, quoted=True, start=start, end=end)
            if stack:
                stack[-1].items.append(atom)
            else:
                roots.append(atom)
        else:
            atom = SAtom(value=tok, quoted=False, start=start, end=end)
            if stack:
                stack[-1].items.append(atom)
            else:
                roots.append(atom)
    if stack:
        raise PlacementEvalError(f"malformed S-expression: unclosed '(' at offset {stack[-1].start}")
    return roots


def _apply_span_edits(text, edits):
    """Apply non-overlapping `(start, end, replacement)` edits losslessly."""
    if not edits:
        return text
    ordered = sorted(edits, key=lambda e: (e[0], e[1]))
    for i in range(1, len(ordered)):
        if ordered[i][0] < ordered[i - 1][1]:
            raise PlacementEvalError(f"overlapping span edits: {ordered[i - 1][:2]} vs {ordered[i][:2]}")
    out = text
    for start, end, repl in reversed(ordered):
        out = out[:start] + repl + out[end:]
    return out


# ---------------------------------------------------------------------------
# Pure-Python KiCad 6-10 .kicad_pcb model
# ---------------------------------------------------------------------------

@dataclass
class PadInfo:
    ref: str
    pad_number: str
    pad_type: str
    pad_shape: str
    local_x_mm: float
    local_y_mm: float
    pad_angle_deg: float
    board_x_mm: float
    board_y_mm: float
    size_x_mm: float
    size_y_mm: float
    drill_mm: float
    layers: list
    net: str
    uuid: str
    at_span: tuple
    has_at_angle: bool


@dataclass
class FootprintInfo:
    ref: str
    footprint_name: str
    x_mm: float
    y_mm: float
    angle_deg: float
    layer: str
    locked: bool
    at_span: tuple
    node_span: tuple
    pads: list = field(default_factory=list)
    courtyards: dict = field(default_factory=dict)


@dataclass
class SegmentInfo:
    net: str
    layer: str
    width_mm: float
    x0_mm: float
    y0_mm: float
    x1_mm: float
    y1_mm: float
    span: tuple

    @property
    def length_mm(self):
        return math.hypot(self.x1_mm - self.x0_mm, self.y1_mm - self.y0_mm)


@dataclass
class ViaInfo:
    net: str
    layers: list
    size_mm: float
    drill_mm: float
    x_mm: float
    y_mm: float
    span: tuple


@dataclass
class ParsedBoard:
    root_span: tuple
    copper_layers: list
    net_id_to_name: dict
    net_name_to_id: dict
    uses_kicad10_named_nets: bool
    outline_pts: list
    outline_bbox: tuple
    footprints: list
    footprints_by_ref: dict
    segments: list
    vias: list
    zones: list = field(default_factory=list)
    outline_edges: list = field(default_factory=list)


def _expand_copper_layers(layer_tokens, copper_layers):
    out = []
    cu_set = set(copper_layers)
    for tok in layer_tokens:
        s = str(tok)
        if s == "*.Cu":
            for c in copper_layers:
                if c not in out:
                    out.append(c)
        elif s == "F&B.Cu":
            for c in ("F.Cu", "B.Cu"):
                if c in cu_set and c not in out:
                    out.append(c)
        elif s in cu_set and s not in out:
            out.append(s)
    return out


def _resolve_net_from_node(net_node, id_to_name):
    if net_node is None or len(net_node.items) < 2:
        return "", False
    if len(net_node.items) >= 3:
        raw_name = net_node.atom_at(2)
        if raw_name:
            return rt.plain_net_name(raw_name), False
        idx_str = net_node.atom_at(1)
        if idx_str in ("", "0"):
            return "", False
        try:
            idx = int(idx_str)
            return id_to_name.get(idx, ""), False
        except ValueError:
            return "", False
    tok = net_node.items[1]
    if isinstance(tok, SAtom) and not tok.quoted:
        try:
            idx = int(tok.value)
            if idx == 0:
                return "", False
            return id_to_name.get(idx, ""), False
        except ValueError:
            pass
    raw = net_node.atom_at(1)  # a quoted "0" is a name
    if not raw:
        return "", True
    return rt.plain_net_name(raw), True


def _tessellate_arc_3pt(p0, pm, p1, steps=8):
    """Tessellate a 3-point KiCad `(gr_arc (start ...) (mid ...) (end ...))` into segments."""
    x0, y0 = p0
    xm, ym = pm
    x1, y1 = p1
    d = 2.0 * (x0 * (ym - y1) + xm * (y1 - y0) + x1 * (y0 - ym))
    if abs(d) < 1e-9:
        return [(p0, pm), (pm, p1)]
    ux = ((x0 * x0 + y0 * y0) * (ym - y1) + (xm * xm + ym * ym) * (y1 - y0) + (x1 * x1 + y1 * y1) * (y0 - ym)) / d
    uy = ((x0 * x0 + y0 * y0) * (x1 - xm) + (xm * xm + ym * ym) * (x0 - x1) + (x1 * x1 + y1 * y1) * (xm - x0)) / d
    r = math.hypot(x0 - ux, y0 - uy)
    if r <= 1e-9:
        return [(p0, pm), (pm, p1)]
    a0 = math.atan2(y0 - uy, x0 - ux)
    am = math.atan2(ym - uy, xm - ux)
    a1 = math.atan2(y1 - uy, x1 - ux)

    def _ccw_delta(a, b):
        return (b - a) % (2.0 * math.pi)

    ccw_01 = _ccw_delta(a0, a1)
    ccw_0m = _ccw_delta(a0, am)
    sweep = ccw_01 if ccw_0m <= ccw_01 + 1e-9 else -(2.0 * math.pi - ccw_01)
    pts = [p0]
    for k in range(1, steps):
        ang = a0 + sweep * (k / float(steps))
        pts.append((ux + r * math.cos(ang), uy + r * math.sin(ang)))
    pts.append(p1)
    return [(pts[i], pts[i + 1]) for i in range(len(pts) - 1)]


def _ring_abs_area(ring):
    if len(ring) < 3:
        return 0.0
    area2 = 0.0
    n = len(ring)
    for i in range(n):
        x0, y0 = ring[i]
        x1, y1 = ring[(i + 1) % n]
        area2 += x0 * y1 - x1 * y0
    return abs(0.5 * area2)


def _outline_arc(start, mid, end):
    """Points on an arc of a rectangle or a polygon of the outline. The error is at most OUTLINE_ERR_MM."""
    points = ns._arc_points_nm(*((x * 1e6, y * 1e6) for x, y in (start, mid, end)), OUTLINE_ERR_MM * 1e6)
    return [start, *((x / 1e6, y / 1e6) for x, y in points[1:-1]), end]


def _chain_edge_segments(edge_segments, tol=0.05):
    """Order Edge.Cuts segments into closed rings and return the largest outer ring."""
    if not edge_segments:
        return []
    unused = list(edge_segments)
    rings = []
    while unused:
        a, b = unused.pop(0)
        ring = [a, b]
        while unused:
            cur = ring[-1]
            best_idx = None
            best_dist = float("inf")
            best_pt = None
            for i, (p0, p1) in enumerate(unused):
                d0 = math.hypot(cur[0] - p0[0], cur[1] - p0[1])
                if d0 < best_dist:
                    best_dist, best_idx, best_pt = d0, i, p1
                d1 = math.hypot(cur[0] - p1[0], cur[1] - p1[1])
                if d1 < best_dist:
                    best_dist, best_idx, best_pt = d1, i, p0
            if best_idx is None or best_dist > tol:
                break
            unused.pop(best_idx)
            if math.hypot(best_pt[0] - ring[0][0], best_pt[1] - ring[0][1]) <= tol:
                break
            ring.append(best_pt)
        rings.append(ring)
    return max(rings, key=lambda r: (_ring_abs_area(r), len(r)))


def _footprint_reference(fp_node):
    for prop in fp_node.find_all("property"):
        if prop.atom_at(1) == "Reference":
            return prop.atom_at(2)
    for txt in fp_node.find_all("fp_text"):
        if txt.atom_at(1) == "reference":
            return txt.atom_at(2)
    return ""


def _local_courtyards(node):
    points = {}
    for item in node.items[1:]:
        if not isinstance(item, SList) or not item.head.startswith("fp_"):
            continue
        layer = item.find("layer")
        if not layer or layer.atom_at(1) not in ("F.CrtYd", "B.CrtYd"):
            continue
        pts = points.setdefault(layer.atom_at(1)[0] + ".Cu", [])
        if item.head == "fp_poly":
            vertices = item.find("pts")
            if vertices:
                pts.extend((v.float_at(1), v.float_at(2)) for v in vertices.find_all("xy"))
            continue
        start = item.find("start") or item.find("center")
        end = item.find("end")
        if not start or not end:
            continue
        a, b = (start.float_at(1), start.float_at(2)), (end.float_at(1), end.float_at(2))
        if item.head == "fp_circle":
            r = math.dist(a, b)
            a, b = (a[0] - r, a[1] - r), (a[0] + r, a[1] + r)
        if item.head in ("fp_rect", "fp_circle"):
            pts.extend([(a[0], b[1]), (b[0], a[1])])
        mid = item.find("mid")
        if mid:
            pts.extend(pt for pt, _ in _tessellate_arc_3pt(a, (mid.float_at(1), mid.float_at(2)), b))
        pts.extend((a, b))
    return points


def _footprint_is_locked(fp_node):
    """Detect locked footprints across KiCad 6-10 (`(locked yes)`, `(locked)`, or bare `locked`)."""
    for item in fp_node.items[1:]:
        if isinstance(item, SAtom) and not item.quoted and item.value == "locked":
            return True
        if isinstance(item, SList) and item.head == "locked":
            if len(item.items) == 1:
                return True
            val = item.atom_at(1).lower()
            return val in ("yes", "true", "1")
    return False


def parse_kicad_pcb(pcb_text):
    """Parse a KiCad 6-10 `.kicad_pcb` document into a `ParsedBoard` with exact edit spans."""
    roots = parse_sexpr_spans(pcb_text)
    root = None
    for r in roots:
        if isinstance(r, SList) and r.head == "kicad_pcb":
            root = r
            break
    if root is None:
        raise PlacementEvalError("missing top-level (kicad_pcb ...) S-expression")

    # Copper layers
    copper_layers = []
    layers_node = root.find("layers")
    if layers_node is not None:
        for entry in layers_node.items[1:]:
            if isinstance(entry, SList) and len(entry.items) >= 3:
                name = entry.atom_at(1)
                ltype = entry.atom_at(2)
                if name.endswith(".Cu") or ltype in ("signal", "power", "mixed", "jumper"):
                    if name.endswith(".Cu") and name not in copper_layers:
                        copper_layers.append(name)
    if not copper_layers:
        copper_layers = ["F.Cu", "B.Cu"]

    # Top-level (net N "NAME") declarations (KiCad 6-9)
    net_id_to_name = {}
    net_name_to_id = {}
    for net_node in root.find_all("net"):
        if len(net_node.items) >= 3:
            try:
                nid = int(net_node.atom_at(1))
            except ValueError:
                continue
            nname = rt.plain_net_name(net_node.atom_at(2))
            net_id_to_name[nid] = nname
            if nname:
                net_name_to_id[nname] = nid

    uses_kicad10_named = not bool(net_id_to_name)

    # Edge.Cuts outline extraction
    edge_segments = []
    outline_pts = []
    rings = []
    skipped = []
    drawings = [(gr, None) for gr in root.items[1:]]
    for fp_node in root.find_all("footprint"):
        drawings += [(item, fp_node.find("at")) for item in fp_node.items[1:]]
    for gr, at in drawings:
        if not isinstance(gr, SList):
            continue
        lay = gr.find("layer")
        if lay is None or lay.atom_at(1) != "Edge.Cuts":
            continue
        shape = ns.outline_shape(ns.plain_node(gr))
        if shape is None:
            continue
        kind, parts = shape
        lines = []
        for part, *p in parts:
            if at:
                turned = [ns.kicad_rotate(x, y, at.float_at(3)) for x, y in p]
                p = [(at.float_at(1) + x, at.float_at(2) + y) for x, y in turned]
            if part == "circle":
                (cx, cy), end = p
                r = math.hypot(end[0] - cx, end[1] - cy)
                outline_pts = [(cx + r * math.cos(2 * math.pi * k / 16), cy + r * math.sin(2 * math.pi * k / 16))
                               for k in range(16)]
            elif part == "arc" and kind == "open":
                lines.extend(_tessellate_arc_3pt(*p))
            else:
                if part != "line":
                    p = ns.curve_points(*p, OUTLINE_ERR_MM) if part == "curve" else _outline_arc(*p)
                lines.extend(zip(p, p[1:]))
        if kind == "open":
            edge_segments.extend(lines)
        elif lines:
            outline_pts = [a for a, _ in lines]
        elif not outline_pts:
            st, en = gr.find("start"), gr.find("end")
            if gr.head == "gr_arc" and st and en:  # an arc of an old file: only its chord is known here
                edge_segments.append(((st.float_at(1), st.float_at(2)), (en.float_at(1), en.float_at(2))))
            skipped.append(gr.head)
        if outline_pts:
            rings.append(outline_pts)
            outline_pts = []
    if skipped:
        print(f"warning: outline_shape_skipped: {ns.outline_warning(skipped)}", file=sys.stderr)
    outline_edges = list(edge_segments)
    for ring in rings:
        outline_edges.extend(zip(ring, ring[1:] + ring[:1]))
    if edge_segments:
        rings.append(_chain_edge_segments(edge_segments))
    if rings:
        outline_pts = max(rings, key=_ring_abs_area)

    # Footprints
    zones = [(z, 0, 0, 0) for z in root.find_all("zone")]
    footprints = []
    footprints_by_ref = {}
    for fp_node in root.find_all("footprint"):
        ref = _footprint_reference(fp_node)
        fp_name = fp_node.atom_at(1)
        layer_node = fp_node.find("layer")
        fp_layer = layer_node.atom_at(1) if layer_node else "F.Cu"
        locked = _footprint_is_locked(fp_node)
        at_node = fp_node.find("at")
        if at_node is None:
            continue
        fx = at_node.float_at(1)
        fy = at_node.float_at(2)
        frot = _norm_angle(at_node.float_at(3, 0.0)) if len(at_node.items) >= 4 else 0.0
        at_span = (at_node.start, at_node.end)
        zones.extend((z, fx, fy, frot) for z in fp_node.find_all("zone"))

        pads = []
        for pad_node in fp_node.find_all("pad"):
            if len(pad_node.items) < 4:
                continue
            pnum = pad_node.atom_at(1)
            ptype = pad_node.atom_at(2)
            pshape = pad_node.atom_at(3)
            pat = pad_node.find("at")
            if pat is None:
                continue
            lx = pat.float_at(1)
            ly = pat.float_at(2)
            has_ang = len(pat.items) >= 4
            prot = _norm_angle(pat.float_at(3, 0.0)) if has_ang else 0.0
            rx, ry = kicad_rotate_point(lx, ly, frot)
            bx, by = fx + rx, fy + ry

            sz = pad_node.find("size")
            sx = sz.float_at(1, 0.8) if sz else 0.8
            sy = sz.float_at(2, sx) if sz else sx

            drill_mm = 0.0
            dr = pad_node.find("drill")
            if dr is not None:
                for it in dr.items[1:]:
                    if isinstance(it, SAtom):
                        try:
                            drill_mm = float(it.value)
                            break
                        except ValueError:
                            continue

            lay_node = pad_node.find("layers")
            lay_toks = [it.value for it in lay_node.items[1:] if isinstance(it, SAtom)] if lay_node else []
            pad_cu = _expand_copper_layers(lay_toks, copper_layers)
            if not pad_cu and ptype in ("thru_hole", "smd", "connect"):
                pad_cu = list(copper_layers) if ptype == "thru_hole" else [fp_layer]

            pnet, saw_k10 = _resolve_net_from_node(pad_node.find("net"), net_id_to_name)
            if saw_k10:
                uses_kicad10_named = True
            uid_node = pad_node.find("uuid") or pad_node.find("tstamp")
            puid = uid_node.atom_at(1) if uid_node else ""

            pads.append(PadInfo(
                ref=ref,
                pad_number=pnum,
                pad_type=ptype,
                pad_shape=pshape,
                local_x_mm=lx,
                local_y_mm=ly,
                pad_angle_deg=prot,
                board_x_mm=bx,
                board_y_mm=by,
                size_x_mm=sx,
                size_y_mm=sy,
                drill_mm=drill_mm,
                layers=pad_cu,
                net=pnet,
                uuid=puid,
                at_span=(pat.start, pat.end),
                has_at_angle=has_ang,
            ))

        fp_info = FootprintInfo(
            ref=ref,
            footprint_name=fp_name,
            x_mm=fx,
            y_mm=fy,
            angle_deg=frot,
            layer=fp_layer,
            locked=locked,
            at_span=at_span,
            node_span=(fp_node.start, fp_node.end),
            pads=pads,
            courtyards=_local_courtyards(fp_node),
        )
        footprints.append(fp_info)
        if ref:
            footprints_by_ref[ref] = fp_info

    # Segments and vias
    segments = []
    for seg_node in root.find_all("segment"):
        st = seg_node.find("start")
        en = seg_node.find("end")
        wd = seg_node.find("width")
        ly = seg_node.find("layer")
        if not (st and en and wd and ly):
            continue
        snet, saw_k10 = _resolve_net_from_node(seg_node.find("net"), net_id_to_name)
        if saw_k10:
            uses_kicad10_named = True
        segments.append(SegmentInfo(
            net=snet,
            layer=ly.atom_at(1),
            width_mm=wd.float_at(1, 0.2),
            x0_mm=st.float_at(1),
            y0_mm=st.float_at(2),
            x1_mm=en.float_at(1),
            y1_mm=en.float_at(2),
            span=(seg_node.start, seg_node.end),
        ))

    vias = []
    for via_node in root.find_all("via"):
        at = via_node.find("at")
        sz = via_node.find("size")
        dr = via_node.find("drill")
        ly = via_node.find("layers")
        if not (at and sz):
            continue
        vnet, saw_k10 = _resolve_net_from_node(via_node.find("net"), net_id_to_name)
        if saw_k10:
            uses_kicad10_named = True
        vlayers = [it.value for it in ly.items[1:] if isinstance(it, SAtom)] if ly else list(copper_layers)
        vias.append(ViaInfo(
            net=vnet,
            layers=_expand_copper_layers(vlayers, copper_layers) or [copper_layers[0], copper_layers[-1]],
            size_mm=sz.float_at(1, 0.6),
            drill_mm=dr.float_at(1, 0.3) if dr else 0.3,
            x_mm=at.float_at(1),
            y_mm=at.float_at(2),
            span=(via_node.start, via_node.end),
        ))

    # Outline bbox fallback from pads if Edge.Cuts absent
    if outline_pts:
        xs = [p[0] for p in outline_pts]
        ys = [p[1] for p in outline_pts]
        bbox = (min(xs), min(ys), max(xs), max(ys))
    else:
        all_pts = [(p.board_x_mm, p.board_y_mm) for fp in footprints for p in fp.pads]
        if all_pts:
            xs = [p[0] for p in all_pts]
            ys = [p[1] for p in all_pts]
            bbox = (min(xs) - 5.0, min(ys) - 5.0, max(xs) + 5.0, max(ys) + 5.0)
            outline_pts = [(bbox[0], bbox[1]), (bbox[2], bbox[1]), (bbox[2], bbox[3]), (bbox[0], bbox[3])]
        else:
            bbox = (0.0, 0.0, 50.0, 50.0)

    return ParsedBoard(
        root_span=(root.start, root.end),
        copper_layers=copper_layers,
        net_id_to_name=net_id_to_name,
        net_name_to_id=net_name_to_id,
        uses_kicad10_named_nets=uses_kicad10_named,
        outline_pts=outline_pts,
        outline_edges=outline_edges,
        outline_bbox=bbox,
        footprints=footprints,
        footprints_by_ref=footprints_by_ref,
        segments=segments,
        vias=vias,
        zones=zones,
    )


# ---------------------------------------------------------------------------
# Lossless footprint pose transformer & reference-free staging
# ---------------------------------------------------------------------------

def _format_at(x_mm, y_mm, angle_deg):
    a = _norm_angle(angle_deg)
    if abs(a) < 1e-9:
        return f"(at {_fmt_mm(x_mm)} {_fmt_mm(y_mm)})"
    return f"(at {_fmt_mm(x_mm)} {_fmt_mm(y_mm)} {_fmt_mm(a)})"


def transform_footprint_pose(
    pcb_text,
    ref,
    *,
    x_mm=None,
    y_mm=None,
    angle_deg=None,
    delta_angle_deg=None,
    allow_locked=False,
    canonicalize_pads=False,
):
    """Losslessly move and/or rotate one footprint in `.kicad_pcb`.

    Refuses moving or rotating any locked footprint (`locked == True`) with structured
    `reason == "footprint_locked"` unless `allow_locked=True`.
    """
    board = parse_kicad_pcb(pcb_text)
    fp = board.footprints_by_ref.get(ref)
    if fp is None:
        return {
            "ok": False,
            "refused": True,
            "reason": "footprint_not_found",
            "ref": ref,
            "old_pose": None,
            "new_pose": None,
            "affected_pads": [],
            "affected_nets": [],
            "pcb_text": pcb_text,
        }

    old_pose = {"x_mm": round(fp.x_mm, 4), "y_mm": round(fp.y_mm, 4), "angle_deg": round(fp.angle_deg, 4)}
    if fp.locked and not allow_locked:
        return {
            "ok": False,
            "refused": True,
            "reason": "footprint_locked",
            "ref": ref,
            "old_pose": old_pose,
            "new_pose": dict(old_pose),
            "affected_pads": [],
            "affected_nets": [],
            "pcb_text": pcb_text,
        }

    target_x = fp.x_mm if x_mm is None else float(x_mm)
    target_y = fp.y_mm if y_mm is None else float(y_mm)
    if angle_deg is not None and delta_angle_deg is not None:
        raise PlacementEvalError("specify either angle_deg or delta_angle_deg, not both")
    if angle_deg is not None:
        target_angle = _norm_angle(angle_deg)
    elif delta_angle_deg is not None:
        target_angle = _norm_angle(fp.angle_deg + float(delta_angle_deg))
    else:
        target_angle = fp.angle_deg

    delta_angle = _norm_angle(target_angle - fp.angle_deg)
    edits = [(fp.at_span[0], fp.at_span[1], _format_at(target_x, target_y, target_angle))]

    affected_pads = []
    affected_nets = set()
    for pad in fp.pads:
        if canonicalize_pads or abs(delta_angle) > 1e-9:
            new_pad_angle = _norm_angle(pad.pad_angle_deg + delta_angle)
            edits.append((pad.at_span[0], pad.at_span[1], _format_at(pad.local_x_mm, pad.local_y_mm, new_pad_angle)))
        rx, ry = kicad_rotate_point(pad.local_x_mm, pad.local_y_mm, target_angle)
        nx, ny = target_x + rx, target_y + ry
        if pad.pad_type != "np_thru_hole":
            affected_pads.append({
                "pad": f"{ref}-{pad.pad_number}",
                "pad_number": pad.pad_number,
                "net": pad.net,
                "old_pos_mm": [round(pad.board_x_mm, 4), round(pad.board_y_mm, 4)],
                "new_pos_mm": [round(nx, 4), round(ny, 4)],
            })
            if pad.net:
                affected_nets.add(pad.net)

    new_text = _apply_span_edits(pcb_text, edits)
    new_pose = {"x_mm": round(target_x, 4), "y_mm": round(target_y, 4), "angle_deg": round(target_angle, 4)}
    return {
        "ok": True,
        "refused": False,
        "reason": "",
        "ref": ref,
        "old_pose": old_pose,
        "new_pose": new_pose,
        "affected_pads": affected_pads,
        "affected_nets": sorted(affected_nets),
        "pcb_text": new_text,
    }


def apply_placement_moves(pcb_text, moves, *, allow_locked=False, canonicalize_pads=False):
    """Apply a list of footprint pose moves atomically; refuses the entire batch if any target is locked."""
    board = parse_kicad_pcb(pcb_text)
    locked_refs = []
    missing_refs = []
    for mv in moves:
        ref = mv["ref"]
        fp = board.footprints_by_ref.get(ref)
        if fp is None:
            missing_refs.append(ref)
        elif fp.locked and not allow_locked:
            locked_refs.append(ref)
    if missing_refs:
        return {
            "ok": False,
            "refused": True,
            "reason": "footprint_not_found",
            "missing_refs": sorted(set(missing_refs)),
            "locked_refs": sorted(set(locked_refs)),
            "moved_parts": [],
            "pcb_text": pcb_text,
        }
    if locked_refs:
        return {
            "ok": False,
            "refused": True,
            "reason": "footprint_locked",
            "missing_refs": [],
            "locked_refs": sorted(set(locked_refs)),
            "moved_parts": [],
            "pcb_text": pcb_text,
        }

    # If every ref appears at most once, collect all span edits in one pass (fast on large boards).
    ref_list = [mv["ref"] for mv in moves]
    if len(ref_list) == len(set(ref_list)):
        edits = []
        moved_parts = []
        for mv in moves:
            fp = board.footprints_by_ref[mv["ref"]]
            old_pose = {"x_mm": round(fp.x_mm, 4), "y_mm": round(fp.y_mm, 4), "angle_deg": round(fp.angle_deg, 4)}
            target_x = fp.x_mm if mv.get("x_mm") is None else float(mv["x_mm"])
            target_y = fp.y_mm if mv.get("y_mm") is None else float(mv["y_mm"])
            ang = mv.get("angle_deg")
            dang = mv.get("delta_angle_deg")
            if ang is not None and dang is not None:
                raise PlacementEvalError("specify either angle_deg or delta_angle_deg, not both")
            if ang is not None:
                target_angle = _norm_angle(ang)
            elif dang is not None:
                target_angle = _norm_angle(fp.angle_deg + float(dang))
            else:
                target_angle = fp.angle_deg
            delta_angle = _norm_angle(target_angle - fp.angle_deg)
            edits.append((fp.at_span[0], fp.at_span[1], _format_at(target_x, target_y, target_angle)))
            affected_pads = []
            for pad in fp.pads:
                if canonicalize_pads or abs(delta_angle) > 1e-9:
                    new_pad_angle = _norm_angle(pad.pad_angle_deg + delta_angle)
                    edits.append((pad.at_span[0], pad.at_span[1], _format_at(pad.local_x_mm, pad.local_y_mm, new_pad_angle)))
                rx, ry = kicad_rotate_point(pad.local_x_mm, pad.local_y_mm, target_angle)
                nx, ny = target_x + rx, target_y + ry
                if pad.pad_type != "np_thru_hole":
                    affected_pads.append({
                        "pad": f"{fp.ref}-{pad.pad_number}",
                        "pad_number": pad.pad_number,
                        "net": pad.net,
                        "old_pos_mm": [round(pad.board_x_mm, 4), round(pad.board_y_mm, 4)],
                        "new_pos_mm": [round(nx, 4), round(ny, 4)],
                    })
            moved_parts.append({
                "ref": fp.ref,
                "old_pose": old_pose,
                "new_pose": {"x_mm": round(target_x, 4), "y_mm": round(target_y, 4), "angle_deg": round(target_angle, 4)},
                "affected_pads": affected_pads,
            })
        return {
            "ok": True,
            "refused": False,
            "reason": "",
            "missing_refs": [],
            "locked_refs": [],
            "moved_parts": moved_parts,
            "pcb_text": _apply_span_edits(pcb_text, edits),
        }

    cur_text = pcb_text
    moved_parts = []
    for mv in moves:
        res = transform_footprint_pose(
            cur_text,
            mv["ref"],
            x_mm=mv.get("x_mm"),
            y_mm=mv.get("y_mm"),
            angle_deg=mv.get("angle_deg"),
            delta_angle_deg=mv.get("delta_angle_deg"),
            allow_locked=allow_locked,
            canonicalize_pads=canonicalize_pads,
        )
        cur_text = res["pcb_text"]
        moved_parts.append({
            "ref": res["ref"],
            "old_pose": res["old_pose"],
            "new_pose": res["new_pose"],
            "affected_pads": res["affected_pads"],
        })
    return {
        "ok": True,
        "refused": False,
        "reason": "",
        "missing_refs": [],
        "locked_refs": [],
        "moved_parts": moved_parts,
        "pcb_text": cur_text,
    }


def strip_copper_from_pcb(pcb_text, *, only_nets=None, strip_filled_polygons=False):
    """Remove `(segment ...)` and `(via ...)` nodes (all, or restricted to `only_nets`),
    and optionally remove cached `(filled_polygon ...)` nodes inside `(zone ...)` blocks."""
    board = parse_kicad_pcb(pcb_text)
    net_filter = None if only_nets is None else {rt.plain_net_name(n) for n in only_nets}
    edits = []
    stripped_segments = 0
    stripped_vias = 0
    for seg in board.segments:
        if net_filter is None or seg.net in net_filter:
            start, end = seg.span
            while start > 0 and pcb_text[start - 1] in " \t":
                start -= 1
            if end < len(pcb_text) and pcb_text[end] == "\n":
                end += 1
            edits.append((start, end, ""))
            stripped_segments += 1
    for via in board.vias:
        if net_filter is None or via.net in net_filter:
            start, end = via.span
            while start > 0 and pcb_text[start - 1] in " \t":
                start -= 1
            if end < len(pcb_text) and pcb_text[end] == "\n":
                end += 1
            edits.append((start, end, ""))
            stripped_vias += 1
    if strip_filled_polygons:
        for z_node, _fx, _fy, _frot in board.zones:
            for fp_poly in z_node.find_all("filled_polygon"):
                start, end = fp_poly.start, fp_poly.end
                while start > 0 and pcb_text[start - 1] in " \t":
                    start -= 1
                if end < len(pcb_text) and pcb_text[end] == "\n":
                    end += 1
                edits.append((start, end, ""))
    return _apply_span_edits(pcb_text, edits), stripped_segments, stripped_vias


def build_reference_free_board(
    pcb_text,
    *,
    fixed_refs=None,
    staging_pitch_mm=10.0,
    staging_margin_mm=15.0,
    strip_filled_polygons=False,
):
    """Prepare a reference-free board with zero leakage of movable designer coordinates.

    - Keeps locked footprints and any explicitly named `fixed_refs` at exact coordinates.
    - Strips ALL designer copper tracks and vias (and cached zone fills when requested).
    - Discards movable footprints' original coordinates & angles completely, staging them
      deterministically by natural refdes order on an off-board grid to the right of Edge.Cuts.
    """
    stripped_text, stripped_segs, stripped_vias = strip_copper_from_pcb(
        pcb_text, strip_filled_polygons=strip_filled_polygons
    )
    board = parse_kicad_pcb(stripped_text)
    explicit_fixed = set(fixed_refs or ())

    fixed = []
    movable = []
    for fp in board.footprints:
        if fp.locked or fp.ref in explicit_fixed:
            fixed.append(fp.ref)
        else:
            movable.append(fp)

    movable.sort(key=lambda fp: (_natural_ref_key(fp.ref), fp.ref))
    min_x, min_y, max_x, _max_y = board.outline_bbox
    origin_x = round(max_x + float(staging_margin_mm), 4)
    origin_y = round(min_y, 4)
    cols = max(1, int(math.ceil(math.sqrt(max(1, len(movable))))))

    moves = []
    for idx, fp in enumerate(movable):
        col = idx % cols
        row = idx // cols
        sx = round(origin_x + col * float(staging_pitch_mm), 4)
        sy = round(origin_y + row * float(staging_pitch_mm), 4)
        moves.append({"ref": fp.ref, "x_mm": sx, "y_mm": sy, "angle_deg": 0.0})

    res = apply_placement_moves(stripped_text, moves, allow_locked=False, canonicalize_pads=True)
    if not res["ok"]:
        raise PlacementEvalError(f"reference-free staging failed: {res['reason']}")

    meta = {
        "reference_free": True,
        "fixed_refs": sorted(fixed, key=_natural_ref_key),
        "movable_refs": [fp.ref for fp in movable],
        "stripped_segments": stripped_segs,
        "stripped_vias": stripped_vias,
        "staging_origin_mm": [origin_x, origin_y],
        "staging_pitch_mm": float(staging_pitch_mm),
        "original_movable_coordinates_discarded": True,
    }
    return res["pcb_text"], meta


# ---------------------------------------------------------------------------
# Proxy metrics, moved-part diff, and domain separation
# ---------------------------------------------------------------------------

def diff_moved_parts(baseline_pcb_text, candidate_pcb_text, *, tol_mm=1e-3, tol_deg=1e-3):
    """Compare footprint poses between two `.kicad_pcb` texts and list moved/rotated parts."""
    base = parse_kicad_pcb(baseline_pcb_text)
    cand = parse_kicad_pcb(candidate_pcb_text)
    moved = []
    for ref in sorted(set(base.footprints_by_ref) & set(cand.footprints_by_ref), key=_natural_ref_key):
        bf = base.footprints_by_ref[ref]
        cf = cand.footprints_by_ref[ref]
        dx = cf.x_mm - bf.x_mm
        dy = cf.y_mm - bf.y_mm
        dist = math.hypot(dx, dy)
        da = _norm_angle(cf.angle_deg - bf.angle_deg)
        if da > 180.0:
            da -= 360.0
        if dist <= tol_mm and abs(da) <= tol_deg:
            continue
        affected_pads = []
        base_pads = {(p.pad_number, i): p for i, p in enumerate(bf.pads)}
        for i, cp in enumerate(cf.pads):
            if cp.pad_type == "np_thru_hole":
                continue
            bp = base_pads.get((cp.pad_number, i))
            affected_pads.append({
                "pad": f"{ref}-{cp.pad_number}",
                "pad_number": cp.pad_number,
                "net": cp.net,
                "old_pos_mm": [round(bp.board_x_mm, 4), round(bp.board_y_mm, 4)] if bp else None,
                "new_pos_mm": [round(cp.board_x_mm, 4), round(cp.board_y_mm, 4)],
            })
        moved.append({
            "ref": ref,
            "old_pose": {"x_mm": round(bf.x_mm, 4), "y_mm": round(bf.y_mm, 4), "angle_deg": round(bf.angle_deg, 4)},
            "new_pose": {"x_mm": round(cf.x_mm, 4), "y_mm": round(cf.y_mm, 4), "angle_deg": round(cf.angle_deg, 4)},
            "delta_mm": round(dist, 4),
            "delta_angle_deg": round(da, 4),
            "affected_pads": affected_pads,
        })
    return moved


def critical_pin_distances_mm(board, rules):
    """Measure the same pad pairs on each placement, also when the rules are off."""
    pads = defaultdict(list)
    for fp in board.footprints:
        for pad in fp.pads:
            if pad.layers and pad.pad_type != "np_thru_hole":
                pads[fp.ref, pad.pad_number, pad.net].append((pad.board_x_mm, pad.board_y_mm))
    distances = []
    for row in rules:
        net = rt.plain_net_name(row["net"])
        source = pads[row["ref"], row["part_pin"], net]
        target = pads[row["target"], row["pin"], net]
        if not source or not target:
            raise PlacementEvalError(f"Missing pad for the pin rule of {row['ref']} on {row['net']}")
        distances.append(min(math.dist(a, b) for a in source for b in target))
    return distances


def compute_domain_separation(board, block_membership):
    """Measure spatial separation of functional blocks (`{ref: block_name}`)."""
    if not block_membership:
        return None
    blocks = defaultdict(list)
    for ref, block in sorted(block_membership.items()):
        fp = board.footprints_by_ref.get(ref)
        if fp is not None:
            blocks[str(block)].append((ref, fp.x_mm, fp.y_mm))
    if len(blocks) < 2:
        return {
            "blocks": sorted(blocks.keys()),
            "bbox_overlap_area_mm2": 0.0,
            "bbox_overlap_ratio": 0.0,
            "mean_inter_block_distance_mm": 0.0,
            "mean_intra_block_radius_mm": 0.0,
            "crossing_footprint_count": 0,
            "separation_score": 1.0 if blocks else 0.0,
        }

    bboxes = {}
    centroids = {}
    intra_radii = []
    total_bbox_area = 0.0
    pad_margin = 1.0
    for bname, pts in sorted(blocks.items()):
        xs = [p[1] for p in pts]
        ys = [p[2] for p in pts]
        cx = sum(xs) / len(xs)
        cy = sum(ys) / len(ys)
        centroids[bname] = (cx, cy)
        for _, px, py in pts:
            intra_radii.append(math.hypot(px - cx, py - cy))
        box = (min(xs) - pad_margin, min(ys) - pad_margin, max(xs) + pad_margin, max(ys) + pad_margin)
        bboxes[bname] = box
        total_bbox_area += max(0.0, box[2] - box[0]) * max(0.0, box[3] - box[1])

    names = sorted(blocks.keys())
    overlap_area = 0.0
    inter_dists = []
    for i in range(len(names)):
        for j in range(i + 1, len(names)):
            a = bboxes[names[i]]
            b = bboxes[names[j]]
            ow = max(0.0, min(a[2], b[2]) - max(a[0], b[0]))
            oh = max(0.0, min(a[3], b[3]) - max(a[1], b[1]))
            overlap_area += ow * oh
            ca, cb = centroids[names[i]], centroids[names[j]]
            inter_dists.append(math.hypot(ca[0] - cb[0], ca[1] - cb[1]))

    crossing = 0
    for bname, pts in sorted(blocks.items()):
        for _, px, py in pts:
            for other, box in bboxes.items():
                if other == bname:
                    continue
                if box[0] <= px <= box[2] and box[1] <= py <= box[3]:
                    crossing += 1
                    break

    overlap_ratio = min(1.0, overlap_area / max(1e-6, total_bbox_area))
    mean_inter = sum(inter_dists) / max(1, len(inter_dists))
    mean_intra = sum(intra_radii) / max(1, len(intra_radii))
    dist_term = mean_inter / max(1e-6, mean_inter + mean_intra)
    score = max(0.0, min(1.0, (1.0 - overlap_ratio) * dist_term))

    return {
        "blocks": names,
        "bbox_overlap_area_mm2": round(overlap_area, 4),
        "bbox_overlap_ratio": round(overlap_ratio, 4),
        "mean_inter_block_distance_mm": round(mean_inter, 4),
        "mean_intra_block_radius_mm": round(mean_intra, 4),
        "crossing_footprint_count": crossing,
        "separation_score": round(score, 4),
    }


def compute_placement_proxies(pcb_text, *, net_weights=None, grid_bins=8, block_membership=None):
    """Compute weighted HPWL, RUDY coarse-grid congestion proxy, and optional domain separation."""
    board = parse_kicad_pcb(pcb_text)
    weights = {rt.plain_net_name(k): float(v) for k, v in (net_weights or {}).items()}
    pads_by_net = defaultdict(list)
    for fp in board.footprints:
        for pad in fp.pads:
            if pad.pad_type != "np_thru_hole" and pad.net:
                pads_by_net[pad.net].append((pad.board_x_mm, pad.board_y_mm))

    min_x, min_y, max_x, max_y = board.outline_bbox
    bw = max(1.0, max_x - min_x)
    bh = max(1.0, max_y - min_y)
    bins = max(2, int(grid_bins))
    cw = bw / bins
    ch = bh / bins
    grid = [[0.0 for _ in range(bins)] for _ in range(bins)]

    total_hpwl = 0.0
    per_net_hpwl = {}
    for net in sorted(pads_by_net):
        pts = pads_by_net[net]
        if len(pts) < 2:
            continue
        xs = [p[0] for p in pts]
        ys = [p[1] for p in pts]
        nx0, nx1 = min(xs), max(xs)
        ny0, ny1 = min(ys), max(ys)
        w = weights.get(net, 1.0)
        hpwl = w * ((nx1 - nx0) + (ny1 - ny0))
        per_net_hpwl[net] = round(hpwl, 4)
        total_hpwl += hpwl

        ix0 = max(0, min(bins - 1, int((nx0 - min_x) / cw)))
        ix1 = max(0, min(bins - 1, int((nx1 - min_x) / cw)))
        iy0 = max(0, min(bins - 1, int((ny0 - min_y) / ch)))
        iy1 = max(0, min(bins - 1, int((ny1 - min_y) / ch)))
        area_mm2 = max(cw * ch, (nx1 - nx0 + cw) * (ny1 - ny0 + ch))
        demand = (hpwl + 0.5 * w) / area_mm2
        for gy in range(iy0, iy1 + 1):
            for gx in range(ix0, ix1 + 1):
                grid[gy][gx] += demand

    flat_cells = [v for row in grid for v in row]
    peak_cong = max(flat_cells) if flat_cells else 0.0
    mean_cong = sum(flat_cells) / max(1, len(flat_cells))
    p90_sorted = sorted(flat_cells)
    p90_cong = p90_sorted[int(0.9 * (len(p90_sorted) - 1))] if p90_sorted else 0.0
    # Composite scalar proxy_congestion: peak + mean (deterministic, lower is less congested)
    proxy_congestion = round(peak_cong + 0.5 * mean_cong, 4)

    return {
        "proxy_hpwl_mm": round(total_hpwl, 4),
        "proxy_congestion": proxy_congestion,
        "proxy_congestion_detail": {
            "grid_bins": bins,
            "peak": round(peak_cong, 4),
            "p90": round(p90_cong, 4),
            "mean": round(mean_cong, 4),
        },
        "per_net_hpwl_mm": per_net_hpwl,
        "domain_separation": compute_domain_separation(board, block_membership),
    }


# ---------------------------------------------------------------------------
# Pure-Python .kicad_pcb <-> Specctra DSN/SES bridge (zero SWIG pcbnew)
# ---------------------------------------------------------------------------

def _dsn_quote(tok):
    s = str(tok)
    if s and _DSN_BARE_RE.match(s) and '"' not in s:
        return s
    return '"' + s.replace('"', "'") + '"'


def _dsn_pin_token(ref, pin):
    return f"{_dsn_quote(ref)}-{_dsn_quote(pin)}"


def read_project_rules(pcb_path=None, overrides=None):
    """Load design rules from sibling `.kicad_pro` (if present), merged with defaults and overrides."""
    rules = dict(DEFAULT_RULES)
    if pcb_path:
        pro_path = os.path.splitext(pcb_path)[0] + ".kicad_pro"
        try:
            with open(pro_path, encoding="utf-8") as f:
                data = json.load(f)
            r = data.get("board", {}).get("design_settings", {}).get("rules", {})
            if "min_clearance" in r:
                rules["clearance_mm"] = float(r["min_clearance"])
            if "min_track_width" in r:
                rules["min_track_width_mm"] = float(r["min_track_width"])
            if "min_copper_edge_clearance" in r:
                rules["min_copper_edge_mm"] = float(r["min_copper_edge_clearance"])
            if "min_hole_to_hole" in r:
                rules["min_hole_to_hole_mm"] = float(r["min_hole_to_hole"])
            classes = data.get("net_settings", {}).get("classes") or []
            for c in classes:
                if c.get("name") == "Default":
                    if "clearance" in c:
                        rules["clearance_mm"] = max(rules["clearance_mm"], float(c["clearance"]))
                    if "track_width" in c:
                        rules["track_width_mm"] = float(c["track_width"])
                    if "via_diameter" in c:
                        rules["via_diameter_mm"] = float(c["via_diameter"])
                    if "via_drill" in c:
                        rules["via_drill_mm"] = float(c["via_drill"])
                    break
        except (OSError, ValueError, KeyError, TypeError):
            pass
    if overrides:
        rules.update(overrides)
    return rules


def _pad_shape_dsn(pad, layer):
    """Emit a Specctra shape S-expression for `pad` on `layer` in board-oriented um."""
    sx_um = pad.size_x_mm * 1000.0
    sy_um = pad.size_y_mm * 1000.0
    if pad.pad_shape == "circle":
        return f"(shape (circle {_dsn_quote(layer)} {_fmt_mm(sx_um, 2)}))"
    ang = _norm_angle(pad.pad_angle_deg)
    hx = sx_um * 0.5
    hy = sy_um * 0.5
    if abs(ang % 180.0) < 1e-6:
        return f"(shape (rect {_dsn_quote(layer)} {_fmt_mm(-hx, 2)} {_fmt_mm(-hy, 2)} {_fmt_mm(hx, 2)} {_fmt_mm(hy, 2)}))"
    if abs((ang % 180.0) - 90.0) < 1e-6:
        return f"(shape (rect {_dsn_quote(layer)} {_fmt_mm(-hy, 2)} {_fmt_mm(-hx, 2)} {_fmt_mm(hy, 2)} {_fmt_mm(hx, 2)}))"
    corners = [(-hx, -hy), (hx, -hy), (hx, hy), (-hx, hy)]
    pts = []
    for cx, cy in corners:
        rx, ry = kicad_rotate_point(cx, cy, ang)
        pts.append(f"{_fmt_mm(rx, 2)} {_fmt_mm(-ry, 2)}")
    return f"(shape (polygon {_dsn_quote(layer)} 0 {' '.join(pts)}))"


def _dsn_zones(pcb_text, board):
    """Convert board and footprint zones to DSN polygons in board coordinates."""
    for node, x, y, angle in board.zones:
        zone = ns.parse_sexpr(pcb_text[node.start:node.end])[0]
        rule, tracks, vias = ns._zone_keepout_flags(zone)
        if rule and not (tracks or vias):
            continue
        net, _ = _resolve_net_from_node(node.find("net"), board.net_id_to_name)
        if not net and node.find("net_name"):
            net = rt.plain_net_name(node.find("net_name").atom_at(1))
        if rule:
            net = ""
        kind = "plane" if net else "keepout"
        if tracks != vias:
            kind = "wire_keepout" if tracks else "via_keepout"
        rings = []
        for polygon in zone.find_all("polygon"):
            pts = ns._parse_pts_nm(polygon.find("pts"))
            if len(set(pts)) < 3:
                raise PlacementEvalError("A zone polygon needs at least three different points.")
            pts = ns._transform_local_pts_nm(pts, round(x * 1e6), round(y * 1e6), angle)
            rings.append(ns._dsn_poly_coords(pts, precise=True))
        for layer in ns._zone_layers(zone, board.copper_layers):
            if not rings:
                raise PlacementEvalError("The copper zone has no polygon.")
            shapes = [f"(polygon {_dsn_quote(layer)} 0  {ring})" for ring in rings]
            windows = "".join(f" (window {shape})" for shape in shapes[1:])
            yield net, f"    ({kind} {_dsn_quote(net)} {shapes[0]}{windows})"


def export_kicad_pcb_to_dsn(pcb_text, *, board_name="board", rules=None):
    """Export a KiCad 6-10 `.kicad_pcb` to a Specctra `.dsn` string in pure Python (zero pcbnew)."""
    board = parse_kicad_pcb(pcb_text)
    r = dict(DEFAULT_RULES)
    if rules:
        r.update(rules)

    width_um = r["track_width_mm"] * 1000.0
    clear_um = r["clearance_mm"] * 1000.0
    via_dia_um = r["via_diameter_mm"] * 1000.0
    via_drill_um = r["via_drill_mm"] * 1000.0
    last_idx = max(0, len(board.copper_layers) - 1)
    via_name = f"Via[0-{last_idx}]_{_fmt_mm(via_dia_um, 1)}:{_fmt_mm(via_drill_um, 1)}_um"

    lines = [
        f'(pcb {_dsn_quote(board_name + ".dsn")}',
        '  (parser (string_quote ") (space_in_quoted_tokens on) (host_cad "KiCad") (host_version "10.0.8"))',
        "  (resolution um 10)",
        "  (unit um)",
        "  (structure",
    ]
    for idx, lname in enumerate(board.copper_layers):
        lines.append(f"    (layer {_dsn_quote(lname)} (type signal) (property (index {idx})))")

    bpts = list(board.outline_pts)
    if bpts and (abs(bpts[0][0] - bpts[-1][0]) > 1e-6 or abs(bpts[0][1] - bpts[-1][1]) > 1e-6):
        bpts.append(bpts[0])
    bcoords = "  ".join(f"{_fmt_mm(x * 1000.0, 2)} {_fmt_mm(-y * 1000.0, 2)}" for x, y in bpts)
    lines.append(f"    (boundary (path pcb 0  {bcoords}))")
    plane_nets = set()
    for net, line in _dsn_zones(pcb_text, board):
        lines.append(line)
        if net:
            plane_nets.add(net)
    lines.append(f"    (via {_dsn_quote(via_name)})")
    lines.append(f"    (rule (width {_fmt_mm(width_um, 2)}) (clearance {_fmt_mm(clear_um, 2)})"
                 f" (clearance {_fmt_mm(clear_um, 2)} (type default_smd))"
                 f" (clearance 50 (type smd_smd)))")
    lines.append("  )")

    # Placement & library
    place_lines = ["  (placement"]
    lib_lines = ["  (library"]
    padstacks = {}
    net_pins = defaultdict(list)

    for fp in sorted(board.footprints, key=lambda f: (_natural_ref_key(f.ref), f.ref)):
        if not fp.ref:
            continue
        img_name = f"IMG_{fp.ref}"
        fx_um = fp.x_mm * 1000.0
        fy_um = -fp.y_mm * 1000.0
        place_lines.append(
            f"    (component {_dsn_quote(img_name)} (place {_dsn_quote(fp.ref)} "
            f"{_fmt_mm(fx_um, 2)} {_fmt_mm(fy_um, 2)} front 0))"
        )
        pin_seen = Counter()
        img_pins = []
        for pad in fp.pads:
            if pad.pad_type == "np_thru_hole" or not pad.layers:
                continue
            occ = pin_seen[pad.pad_number]
            pin_seen[pad.pad_number] += 1
            pin_id = pad.pad_number if occ == 0 else f"{pad.pad_number}@{occ}"

            ps_key = (
                pad.pad_shape,
                round(pad.size_x_mm, 4),
                round(pad.size_y_mm, 4),
                round(_norm_angle(pad.pad_angle_deg), 4),
                tuple(pad.layers),
            )
            if ps_key not in padstacks:
                ps_name = f"PS_{len(padstacks)}"
                shapes = " ".join(_pad_shape_dsn(pad, lay) for lay in pad.layers)
                padstacks[ps_key] = (ps_name, f"    (padstack {_dsn_quote(ps_name)} {shapes} (attach off))")
            ps_name = padstacks[ps_key][0]

            dx_um = (pad.board_x_mm - fp.x_mm) * 1000.0
            dy_um = -(pad.board_y_mm - fp.y_mm) * 1000.0
            img_pins.append(
                f"(pin {_dsn_quote(ps_name)} {_dsn_quote(pin_id)} {_fmt_mm(dx_um, 2)} {_fmt_mm(dy_um, 2)})"
            )
            if pad.net:
                net_pins[pad.net].append(_dsn_pin_token(fp.ref, pin_id))
        lib_lines.append(f"    (image {_dsn_quote(img_name)} {' '.join(img_pins)})")

    place_lines.append("  )")
    for _, ps_line in padstacks.values():
        lib_lines.append(ps_line)
    via_shapes = " ".join(
        f"(shape (circle {_dsn_quote(lay)} {_fmt_mm(via_dia_um, 2)}))" for lay in board.copper_layers
    )
    lib_lines.append(f"    (padstack {_dsn_quote(via_name)} {via_shapes} (attach off))")
    lib_lines.append("  )")

    # Network
    net_lines = ["  (network"]
    all_nets = sorted(plane_nets | set(net_pins) | {s.net for s in board.segments if s.net}
                      | {v.net for v in board.vias if v.net})
    for net in all_nets:
        pins = net_pins.get(net, [])
        if pins:
            net_lines.append(f"    (net {_dsn_quote(net)} (pins {' '.join(pins)}))")
        else:
            net_lines.append(f"    (net {_dsn_quote(net)})")
    quoted_nets = " ".join(_dsn_quote(n) for n in all_nets)
    net_lines.append(
        f"    (class kicad_default {quoted_nets}"
        f" (circuit (use_via {_dsn_quote(via_name)}))"
        f" (rule (width {_fmt_mm(width_um, 2)}) (clearance {_fmt_mm(clear_um, 2)})))"
    )
    net_lines.append("  )")

    # Existing wiring (for --incremental and --reroute-nets)
    wire_lines = ["  (wiring"]
    for seg in board.segments:
        net_clause = f" (net {_dsn_quote(seg.net)})" if seg.net else ""
        wire_lines.append(
            f"    (wire (path {_dsn_quote(seg.layer)} {_fmt_mm(seg.width_mm * 1000.0, 2)} "
            f"{_fmt_mm(seg.x0_mm * 1000.0, 2)} {_fmt_mm(-seg.y0_mm * 1000.0, 2)} "
            f"{_fmt_mm(seg.x1_mm * 1000.0, 2)} {_fmt_mm(-seg.y1_mm * 1000.0, 2)}){net_clause})"
        )
    for via in board.vias:
        net_clause = f" (net {_dsn_quote(via.net)})" if via.net else ""
        wire_lines.append(
            f"    (via {_dsn_quote(via_name)} {_fmt_mm(via.x_mm * 1000.0, 2)} "
            f"{_fmt_mm(-via.y_mm * 1000.0, 2)}{net_clause})"
        )
    wire_lines.append("  )")

    return "\n".join(lines + place_lines + lib_lines + net_lines + wire_lines + [")"]) + "\n"


def _net_clause_for_pcb(board, net_name):
    if board.uses_kicad10_named_nets or net_name not in board.net_name_to_id:
        return f'(net "{net_name}")'
    return f"(net {board.net_name_to_id[net_name]})"


def apply_ses_to_kicad_pcb(pcb_text, dsn_text, ses_text, *, board_name="board", reroute_nets=None):
    """Apply Specctra session changes to `.kicad_pcb` in pure Python without `pcbnew`."""
    diff = sc.changes(dsn_text, ses_text)
    base_text = pcb_text
    if reroute_nets is not None:
        base_text, _, _ = strip_copper_from_pcb(base_text, only_nets=reroute_nets)
    elif diff["remove"]:
        # Remove specific segments/vias listed in diff["remove"]
        board0 = parse_kicad_pcb(base_text)
        rem_tracks = Counter()
        rem_vias = Counter()
        for it in diff["remove"]:
            if it["kind"] == "track":
                a = (round(it["start"][0] / 1000.0), round(it["start"][1] / 1000.0))
                b = (round(it["end"][0] / 1000.0), round(it["end"][1] / 1000.0))
                rem_tracks[(rt.plain_net_name(it["net"]), it["layer"], min(a, b), max(a, b))] += 1
            elif it["kind"] == "via":
                p = (round(it["pos"][0] / 1000.0), round(it["pos"][1] / 1000.0))
                rem_vias[(rt.plain_net_name(it["net"]), p)] += 1
        edits = []
        for seg in board0.segments:
            a = (round(seg.x0_mm * 1000.0), round(seg.y0_mm * 1000.0))
            b = (round(seg.x1_mm * 1000.0), round(seg.y1_mm * 1000.0))
            key = (seg.net, seg.layer, min(a, b), max(a, b))
            if rem_tracks.get(key, 0) > 0:
                rem_tracks[key] -= 1
                edits.append((seg.span[0], seg.span[1], ""))
        for via in board0.vias:
            p = (round(via.x_mm * 1000.0), round(via.y_mm * 1000.0))
            key = (via.net, p)
            if rem_vias.get(key, 0) > 0:
                rem_vias[key] -= 1
                edits.append((via.span[0], via.span[1], ""))
        base_text = _apply_span_edits(base_text, edits)

    board = parse_kicad_pcb(base_text)
    added_blocks = []
    reroute_set = None if reroute_nets is None else {rt.plain_net_name(n) for n in reroute_nets}

    # If reroute_nets is given, take ALL session wires/vias for those nets (plus any newly added items on other nets)
    items_to_add = list(diff["add"])
    if reroute_set is not None:
        unit, value = sc.resolution(ses_text)
        nm_per_unit = sc.UNIT_NM[unit] / value
        after_map, padstacks = sc.session_items(ses_text)
        items_to_add = [it for it in items_to_add if rt.plain_net_name(it["net"]) not in reroute_set]
        for net, net_items in sorted(after_map.items()):
            if rt.plain_net_name(net) not in reroute_set:
                continue
            for raw in net_items:
                if raw[0] == "shape":
                    continue
                items_to_add.extend(sc._board_items(net, raw, lambda v: round(v * nm_per_unit), padstacks))

    for idx, it in enumerate(items_to_add):
        net = rt.plain_net_name(it["net"])
        net_clause = _net_clause_for_pcb(board, net)
        uid = _det_uuid(f"placement_eval:{board_name}", f"{it['kind']}:{idx}:{net}")
        if it["kind"] == "track":
            x0, y0 = it["start"][0] / 1e6, it["start"][1] / 1e6
            x1, y1 = it["end"][0] / 1e6, it["end"][1] / 1e6
            w = it["width"] / 1e6
            added_blocks.append(
                f'\t(segment (start {_fmt_mm(x0)} {_fmt_mm(y0)}) (end {_fmt_mm(x1)} {_fmt_mm(y1)}) '
                f'(width {_fmt_mm(w)}) (layer "{it["layer"]}") {net_clause} (uuid "{uid}"))'
            )
        elif it["kind"] == "via":
            vx, vy = it["pos"][0] / 1e6, it["pos"][1] / 1e6
            dia = (it["diameter"] / 1e6) if it["diameter"] else 0.6
            dr = (it["drill"] / 1e6) if it["drill"] else 0.3
            top_l = board.copper_layers[0]
            bot_l = board.copper_layers[-1]
            added_blocks.append(
                f'\t(via (at {_fmt_mm(vx)} {_fmt_mm(vy)}) (size {_fmt_mm(dia)}) (drill {_fmt_mm(dr)}) '
                f'(layers "{top_l}" "{bot_l}") {net_clause} (uuid "{uid}"))'
            )

    if not added_blocks:
        return base_text

    close_idx = board.root_span[1] - 1
    insertion = "\n" + "\n".join(added_blocks) + "\n"
    return base_text[:close_idx] + insertion + base_text[close_idx:]


# ---------------------------------------------------------------------------
# Pure-Python geometric copper connectivity (pad groups per net)
# ---------------------------------------------------------------------------

def _pt_seg_dist(px, py, x0, y0, x1, y1):
    dx, dy = x1 - x0, y1 - y0
    l2 = dx * dx + dy * dy
    if l2 <= 1e-12:
        return math.hypot(px - x0, py - y0)
    t = max(0.0, min(1.0, ((px - x0) * dx + (py - y0) * dy) / l2))
    return math.hypot(px - (x0 + t * dx), py - (y0 + t * dy))


def _seg_seg_dist(a0, a1, b0, b1):
    def orient(p, q, r):
        v = (q[0] - p[0]) * (r[1] - p[1]) - (q[1] - p[1]) * (r[0] - p[0])
        return (v > 1e-12) - (v < -1e-12)

    o1, o2 = orient(a0, a1, b0), orient(a0, a1, b1)
    o3, o4 = orient(b0, b1, a0), orient(b0, b1, a1)
    if o1 != o2 and o3 != o4:
        return 0.0
    return min(
        _pt_seg_dist(a0[0], a0[1], b0[0], b0[1], b1[0], b1[1]),
        _pt_seg_dist(a1[0], a1[1], b0[0], b0[1], b1[0], b1[1]),
        _pt_seg_dist(b0[0], b0[1], a0[0], a0[1], a1[0], a1[1]),
        _pt_seg_dist(b1[0], b1[1], a0[0], a0[1], a1[0], a1[1]),
    )


def _seg_aabb_dist(x0, y0, x1, y1, hx, hy):
    """Exact Euclidean distance between segment `(x0,y0)-(x1,y1)` and axis-aligned box `[-hx,hx]x[-hy,hy]`."""
    def pt_box(px, py):
        dx = max(0.0, abs(px) - hx)
        dy = max(0.0, abs(py) - hy)
        return math.hypot(dx, dy)

    # Quick endpoint inside check
    if abs(x0) <= hx and abs(y0) <= hy:
        return 0.0
    if abs(x1) <= hx and abs(y1) <= hy:
        return 0.0
    # Check intersection against the 4 box edges
    corners = [(-hx, -hy), (hx, -hy), (hx, hy), (-hx, hy)]
    best = min(pt_box(x0, y0), pt_box(x1, y1))
    for i in range(4):
        c0 = corners[i]
        c1 = corners[(i + 1) % 4]
        d = _seg_seg_dist((x0, y0), (x1, y1), c0, c1)
        if d < best:
            best = d
            if best <= 1e-12:
                return 0.0
    return best


def _pad_touches_segment(pad, seg, tol=0.02):
    if seg.layer not in pad.layers:
        return False
    if pad.pad_shape == "circle":
        d = _pt_seg_dist(pad.board_x_mm, pad.board_y_mm, seg.x0_mm, seg.y0_mm, seg.x1_mm, seg.y1_mm)
        return d <= 0.5 * pad.size_x_mm + 0.5 * seg.width_mm + tol
    lx0, ly0 = kicad_rotate_point(seg.x0_mm - pad.board_x_mm, seg.y0_mm - pad.board_y_mm, -pad.pad_angle_deg)
    lx1, ly1 = kicad_rotate_point(seg.x1_mm - pad.board_x_mm, seg.y1_mm - pad.board_y_mm, -pad.pad_angle_deg)
    d = _seg_aabb_dist(lx0, ly0, lx1, ly1, 0.5 * pad.size_x_mm, 0.5 * pad.size_y_mm)
    return d <= 0.5 * seg.width_mm + tol


def compute_copper_pad_groups(pcb_text):
    """Compute exact per-net connected pad groups directly from copper in `.kicad_pcb` (no pcbnew).

    Returns `{net: [[pad_label, ...], ...]}` sorted canonically.
    """
    board = parse_kicad_pcb(pcb_text)
    pads_by_net = defaultdict(list)
    for fp in sorted(board.footprints, key=lambda f: (_natural_ref_key(f.ref), f.ref)):
        for idx, pad in enumerate(fp.pads):
            if pad.pad_type == "np_thru_hole" or not pad.net:
                continue
            label = f"{fp.ref}-{pad.pad_number}"
            pads_by_net[pad.net].append((label, pad))

    segs_by_net = defaultdict(list)
    for seg in board.segments:
        if seg.net:
            segs_by_net[seg.net].append(seg)

    vias_by_net = defaultdict(list)
    for via in board.vias:
        if via.net:
            vias_by_net[via.net].append(via)

    groups_by_net = {}
    for net in sorted(pads_by_net):
        pads = pads_by_net[net]
        segs = segs_by_net.get(net, [])
        vias = vias_by_net.get(net, [])
        n_pads = len(pads)
        n_segs = len(segs)
        n_vias = len(vias)
        total = n_pads + n_segs + n_vias
        parent = list(range(total))

        def find(x):
            while parent[x] != x:
                parent[x] = parent[parent[x]]
                x = parent[x]
            return x

        def union(a, b):
            ra, rb = find(a), find(b)
            if ra != rb:
                parent[ra] = rb

        # Pad-Pad overlap on shared layer
        for i in range(n_pads):
            _, pi = pads[i]
            for j in range(i + 1, n_pads):
                _, pj = pads[j]
                if set(pi.layers) & set(pj.layers):
                    d = math.hypot(pi.board_x_mm - pj.board_x_mm, pi.board_y_mm - pj.board_y_mm)
                    if d <= 0.5 * (max(pi.size_x_mm, pi.size_y_mm) + max(pj.size_x_mm, pj.size_y_mm)) + 0.01:
                        union(i, j)

        # Pad-Segment touch
        for i in range(n_pads):
            _, pi = pads[i]
            for s in range(n_segs):
                if _pad_touches_segment(pi, segs[s]):
                    union(i, n_pads + s)

        # Pad-Via touch
        for i in range(n_pads):
            _, pi = pads[i]
            for v in range(n_vias):
                vv = vias[v]
                if set(pi.layers) & set(vv.layers):
                    d = math.hypot(pi.board_x_mm - vv.x_mm, pi.board_y_mm - vv.y_mm)
                    if d <= 0.5 * (max(pi.size_x_mm, pi.size_y_mm) + vv.size_mm) + 0.02:
                        union(i, n_pads + n_segs + v)

        # Segment-Segment touch on same layer
        for a in range(n_segs):
            sa = segs[a]
            for b in range(a + 1, n_segs):
                sb = segs[b]
                if sa.layer != sb.layer:
                    continue
                d = _seg_seg_dist((sa.x0_mm, sa.y0_mm), (sa.x1_mm, sa.y1_mm),
                                  (sb.x0_mm, sb.y0_mm), (sb.x1_mm, sb.y1_mm))
                if d <= 0.5 * (sa.width_mm + sb.width_mm) + 0.02:
                    union(n_pads + a, n_pads + b)

        # Segment-Via touch
        for s in range(n_segs):
            ss = segs[s]
            for v in range(n_vias):
                vv = vias[v]
                if ss.layer in vv.layers:
                    d = _pt_seg_dist(vv.x_mm, vv.y_mm, ss.x0_mm, ss.y0_mm, ss.x1_mm, ss.y1_mm)
                    if d <= 0.5 * (ss.width_mm + vv.size_mm) + 0.02:
                        union(n_pads + s, n_pads + n_segs + v)

        # Via-Via touch
        for a in range(n_vias):
            va = vias[a]
            for b in range(a + 1, n_vias):
                vb = vias[b]
                if set(va.layers) & set(vb.layers):
                    if math.hypot(va.x_mm - vb.x_mm, va.y_mm - vb.y_mm) <= 0.5 * (va.size_mm + vb.size_mm) + 0.02:
                        union(n_pads + n_segs + a, n_pads + n_segs + b)

        comps = defaultdict(list)
        for i, (label, _) in enumerate(pads):
            comps[find(i)].append(label)
        groups = sorted((sorted(g, key=_natural_ref_key) for g in comps.values()), key=lambda g: _natural_ref_key(g[0]))
        groups_by_net[net] = groups
    return groups_by_net


def check_preserved_pad_groups(baseline_groups, routed_groups, *, ignore_pads=()):
    """Verify every previously connected pad pair on unaffected pads remains connected."""
    ignored = set(ignore_pads or ())
    broken = []
    for net, bgroups in sorted(baseline_groups.items()):
        rgroups = routed_groups.get(net, [])
        pad_to_rgroup = {}
        for idx, g in enumerate(rgroups):
            for p in g:
                pad_to_rgroup[p] = idx
        for g in bgroups:
            kept = [p for p in g if p not in ignored]
            if len(kept) < 2:
                continue
            rset = {pad_to_rgroup.get(p, -1 - k) for k, p in enumerate(kept)}
            if len(rset) > 1:
                broken.append({"net": net, "baseline_group": kept})
    return len(broken) == 0, broken


# ---------------------------------------------------------------------------
# External runner wrappers (hyperroute + kicad-cli, always hidden & shell=False)
# ---------------------------------------------------------------------------

def run_kicad_drc(pcb_path, *, drc_json_path=None, kicad_cli="kicad-cli", timeout=120, refill=False):
    """Run `kicad-cli pcb drc --format json --severity-error` with hidden window and `shell=False`."""
    exe = shutil.which(kicad_cli) if not os.path.isabs(kicad_cli) else kicad_cli
    if not exe or not os.path.isfile(exe):
        raise PlacementEvalError(f"kicad-cli not found: {kicad_cli}")
    own_tmp = drc_json_path is None
    if own_tmp:
        tmp_dir = tempfile.mkdtemp(prefix="hr_pl_drc_")
        out_path = os.path.join(tmp_dir, "drc.json")
    else:
        tmp_dir = None
        out_path = drc_json_path
    try:
        cmd = [exe, "pcb", "drc", "--format", "json", "--severity-error", "--output", out_path, pcb_path]
        if refill:
            cmd.insert(-1, "--refill-zones")
        proc = rt.run_hidden(cmd, capture_output=True, text=True, timeout=timeout, check=False)
        if proc.returncode != 0 or not os.path.isfile(out_path):
            raise PlacementEvalError(
                f"kicad-cli drc failed (rc={proc.returncode}): {_sanitize_text(proc.stderr.strip()[-400:])}"
            )
        with open(out_path, encoding="utf-8") as f:
            data = json.load(f)
        violations = list(data.get("violations") or [])
        unconnected = list(data.get("unconnected_items") or [])
        return {
            "violations": violations,
            "violation_count": len(violations),
            "signatures": [rt.violation_signature(v) for v in violations],
            "unconnected_items": unconnected,
            "unconnected_count": ns.open_count(unconnected),
            "unconnected_nets": rt.open_nets(unconnected),
        }
    finally:
        if tmp_dir:
            shutil.rmtree(tmp_dir, ignore_errors=True)


def count_new_drc_violations(routed_drc, baseline_drc=None):
    """Return `(new_count, new_violations)` via multiset signature difference."""
    routed_list = list((routed_drc or {}).get("violations") or [])
    base_list = list((baseline_drc or {}).get("violations") or [])
    remaining = Counter(rt.violation_signature(v) for v in base_list)
    new_list = []
    for v in routed_list:
        sig = rt.violation_signature(v)
        if remaining.get(sig, 0) > 0:
            remaining[sig] -= 1
        else:
            new_list.append(v)
    return len(new_list), new_list


def _extract_expansions(route_report):
    if not isinstance(route_report, dict):
        return 0
    work = route_report.get("work")
    if isinstance(work, dict) and "expansions" in work:
        return int(work["expansions"])
    for key in ("expansions", "total_expansions", "astar_expansions"):
        if key in route_report:
            return int(route_report[key])
    return 0


def _placement_clearances(rules):
    return [
        "--edge-clearance-um", _fmt_mm(rules["min_copper_edge_mm"] * 1000.0, 1),
        "--min-clearance-um", _fmt_mm(rules["clearance_mm"] * 1000.0, 1),
        "--hole-clearance-um", _fmt_mm(rules["clearance_mm"] * 1000.0, 1),
        "--hole-to-hole-um", _fmt_mm(rules["min_hole_to_hole_mm"] * 1000.0, 1),
    ]


def route_and_verify_pcb(
    pcb_text,
    *,
    router,
    board_name="board",
    pro_dict=None,
    rules=None,
    router_args=(),
    reroute_nets=None,
    only_nets=None,
    kicad_cli="kicad-cli",
    timeout=180,
):
    """Route a `.kicad_pcb` text with `hyperroute` and verify with `kicad-cli` (zero pcbnew)."""
    if not router or not os.path.isfile(router):
        raise PlacementEvalError(f"hyperroute binary not found: {_safe_basename(router or 'unset')}")

    eff_rules = dict(DEFAULT_RULES)
    if rules:
        eff_rules.update(rules)

    with tempfile.TemporaryDirectory(prefix="hr_pl_eval_") as tmp:
        pcb_in = os.path.join(tmp, f"{board_name}.kicad_pcb")
        pro_in = os.path.join(tmp, f"{board_name}.kicad_pro")
        dsn_path = os.path.join(tmp, f"{board_name}.dsn")
        ses_path = os.path.join(tmp, f"{board_name}.ses")
        rep_path = os.path.join(tmp, f"{board_name}.route.json")
        pcb_out = os.path.join(tmp, f"{board_name}.routed.kicad_pcb")
        pro_out = os.path.join(tmp, f"{board_name}.routed.kicad_pro")

        with open(pcb_in, "w", encoding="utf-8") as f:
            f.write(pcb_text)
        if pro_dict is not None:
            pro_json = json.dumps(pro_dict, indent=2)
            with open(pro_in, "w", encoding="utf-8") as f:
                f.write(pro_json)
            with open(pro_out, "w", encoding="utf-8") as f:
                f.write(pro_json)

        refill = bool(re.search(r"\(zone\s", pcb_text))
        baseline_drc = run_kicad_drc(pcb_in, kicad_cli=kicad_cli, timeout=timeout, refill=refill)
        dsn_text = export_kicad_pcb_to_dsn(pcb_text, board_name=board_name, rules=eff_rules)
        with open(dsn_path, "w", encoding="utf-8") as f:
            f.write(dsn_text)

        cmd = [
            router,
            "--input", dsn_path,
            "--output", ses_path,
            "--report", rep_path,
            *_placement_clearances(eff_rules),
        ]
        if reroute_nets:
            cmd += ["--reroute-nets", ",".join(sorted(set(reroute_nets)))]
        if only_nets:
            cmd += ["--only-nets", ",".join(sorted(set(only_nets)))]
        cmd += list(router_args)

        proc = rt.run_hidden(cmd, capture_output=True, text=True, timeout=timeout, check=False)
        if proc.returncode not in (0, 2) or not os.path.isfile(ses_path) or not os.path.isfile(rep_path):
            raise PlacementEvalError(
                f"hyperroute failed (rc={proc.returncode}): {_sanitize_text(proc.stderr.strip()[-400:])}"
            )

        with open(ses_path, encoding="utf-8") as f:
            ses_text = f.read()
        with open(rep_path, encoding="utf-8") as f:
            route_report = json.load(f)

        routed_pcb_text = apply_ses_to_kicad_pcb(
            pcb_text,
            dsn_text,
            ses_text,
            board_name=board_name,
            reroute_nets=reroute_nets,
        )
        with open(pcb_out, "w", encoding="utf-8") as f:
            f.write(routed_pcb_text)

        routed_drc = run_kicad_drc(pcb_out, kicad_cli=kicad_cli, timeout=timeout, refill=refill)
        if routed_drc["unconnected_count"] is None:
            raise PlacementEvalError(f"KiCad cut its list of open connections at {ns.DRC_UNCONNECTED_CAP}")
        new_drc_count, new_drc_list = count_new_drc_violations(routed_drc, baseline_drc)

        routed_board = parse_kicad_pcb(routed_pcb_text)
        total_wl_mm = round(sum(s.length_mm for s in routed_board.segments), 4)
        total_vias = len(routed_board.vias)

        return {
            "execution_status": "ok",
            "router_exit_code": proc.returncode,
            "route_report": route_report,
            "routed_pcb_text": routed_pcb_text,
            "baseline_drc": baseline_drc,
            "routed_drc": routed_drc,
            "kicad_drc_baseline": baseline_drc["violation_count"],
            "kicad_drc_total": routed_drc["violation_count"],
            "kicad_drc_new": new_drc_count,
            "kicad_drc_new_types": dict(sorted(Counter(v.get("type", "unknown") for v in new_drc_list).items())),
            "kicad_unconnected": routed_drc["unconnected_count"],
            "kicad_unconnected_nets": routed_drc["unconnected_nets"],
            "connections_routed": int(route_report.get("connections_routed", 0)),
            "connections_total": int(route_report.get("connections", 0)),
            "unrouted": max(
                int(route_report.get("connections", 0)) - int(route_report.get("connections_routed", 0)),
                routed_drc["unconnected_count"],
            ),
            "vias": total_vias,
            "total_wirelength_mm": total_wl_mm,
            "expansions": _extract_expansions(route_report),
        }


# ---------------------------------------------------------------------------
# Placement alternative scorer & proxy-vs-actual rank inversion detector
# ---------------------------------------------------------------------------

def _compute_clean_scores(pcb_text, routed_pcb_text, routed_drc, baseline_drc):
    """Compute clean whole-net and clean pad-group counts without `pcbnew`."""
    base_groups = compute_copper_pad_groups(pcb_text)
    routed_groups = compute_copper_pad_groups(routed_pcb_text) if routed_pcb_text is not None else base_groups
    new_count, new_viols = count_new_drc_violations(routed_drc, baseline_drc)

    # Identify dirty nets from new DRC violations
    dirty_nets = set()
    unattributed_new = False
    for v in new_viols:
        found_net = False
        for item in (v.get("items") or ()):
            desc = item.get("description") or ""
            m = re.search(r"\[([^\[\]]+)\]", desc)
            if m and m.group(1) not in ("", "<no net>", "no net"):
                dirty_nets.add(rt.plain_net_name(m.group(1)))
                found_net = True
        if not found_net:
            unattributed_new = True

    routable_nets = 0
    clean_nets = 0
    total_pad_groups = 0
    clean_pad_groups = 0
    unconn_nets = set((routed_drc or {}).get("unconnected_nets", {}).keys())

    for net, rgs in sorted(routed_groups.items()):
        n_pads = sum(len(g) for g in rgs)
        if n_pads < 2:
            continue
        routable_nets += 1
        total_pad_groups += n_pads - 1
        net_dirty = unattributed_new or (net in dirty_nets)
        merged = max(0, n_pads - len(rgs))
        if not net_dirty:
            clean_pad_groups += merged
            if len(rgs) == 1 and net not in unconn_nets:
                clean_nets += 1

    return {
        "routable_nets": routable_nets,
        "clean_nets": clean_nets,
        "total_pad_groups": total_pad_groups,
        "clean_pad_groups": clean_pad_groups,
        "baseline_pad_groups": base_groups,
        "routed_pad_groups": routed_groups,
        "new_drc_count": new_count,
    }


def score_placement_candidate(
    candidate_id,
    pcb_text,
    *,
    label=None,
    is_control=False,
    reference_pcb_text=None,
    net_weights=None,
    block_membership=None,
    router=None,
    pro_dict=None,
    rules=None,
    router_args=(),
    reroute_nets=None,
    only_nets=None,
    kicad_cli="kicad-cli",
    route_runner=None,
    routing_result=None,
    ignore_preserved_pads=(),
):
    """Score one placement candidate using proxy metrics + actual routing & KiCad DRC."""
    proxies = compute_placement_proxies(
        pcb_text,
        net_weights=net_weights,
        block_membership=block_membership,
    )
    moved_parts = diff_moved_parts(reference_pcb_text, pcb_text) if reference_pcb_text is not None else []

    if routing_result is not None:
        rr = dict(routing_result)
    elif route_runner is not None:
        rr = dict(route_runner(candidate_id, pcb_text))
    else:
        rr = route_and_verify_pcb(
            pcb_text,
            router=router,
            board_name=candidate_id,
            pro_dict=pro_dict,
            rules=rules,
            router_args=router_args,
            reroute_nets=reroute_nets,
            only_nets=only_nets,
            kicad_cli=kicad_cli,
        )

    routed_pcb = rr.get("routed_pcb_text")
    if routed_pcb is not None:
        clean = _compute_clean_scores(pcb_text, routed_pcb, rr.get("routed_drc"), rr.get("baseline_drc"))
        preserved_ok, broken_groups = check_preserved_pad_groups(
            clean["baseline_pad_groups"],
            clean["routed_pad_groups"],
            ignore_pads=ignore_preserved_pads,
        )
        clean_nets = clean["clean_nets"]
        routable_nets = clean["routable_nets"]
        clean_pad_groups = clean["clean_pad_groups"]
        total_pad_groups = clean["total_pad_groups"]
    else:
        preserved_ok = bool(rr.get("previously_connected_preserved", True))
        broken_groups = list(rr.get("broken_pad_groups") or [])
        routable_nets = int(rr.get("routable_nets", 0))
        clean_nets = int(rr.get("clean_nets", 0))
        total_pad_groups = int(rr.get("total_pad_groups", rr.get("connections_total", 0)))
        clean_pad_groups = int(rr.get("clean_pad_groups", rr.get("connections_routed", 0)))

    kicad_drc_new = int(rr.get("kicad_drc_new", 0))
    conns_total = int(rr.get("connections_total", total_pad_groups))
    conns_routed = int(rr.get("connections_routed", 0))
    unrouted = int(rr.get("unrouted", max(0, conns_total - conns_routed)))
    vias = int(rr.get("vias", 0))
    wl_mm = round(float(rr.get("total_wirelength_mm", 0.0)), 4)
    expansions = int(rr.get("expansions", 0))
    status = str(rr.get("execution_status", "ok"))
    accepted = (status == "ok") and (kicad_drc_new == 0)

    return {
        "candidate_id": str(candidate_id),
        "label": str(label or candidate_id),
        "is_control": bool(is_control),
        "execution_status": status,
        "accepted": accepted,
        "proxy_hpwl_mm": proxies["proxy_hpwl_mm"],
        "proxy_congestion": proxies["proxy_congestion"],
        "proxy_congestion_detail": proxies["proxy_congestion_detail"],
        "domain_separation": proxies["domain_separation"],
        "moved_part_count": len(moved_parts),
        "moved_parts": moved_parts,
        "connections_routed": conns_routed,
        "connections_total": conns_total,
        "unrouted": unrouted,
        "clean_nets": clean_nets,
        "routable_nets": routable_nets,
        "clean_pad_groups": clean_pad_groups,
        "total_pad_groups": total_pad_groups,
        "vias": vias,
        "total_wirelength_mm": wl_mm,
        "expansions": expansions,
        "kicad_drc_baseline": int(rr.get("kicad_drc_baseline", 0)),
        "kicad_drc_total": int(rr.get("kicad_drc_total", kicad_drc_new)),
        "kicad_drc_new": kicad_drc_new,
        "kicad_unconnected": int(rr.get("kicad_unconnected", unrouted)),
        "previously_connected_preserved": preserved_ok,
        "broken_pad_groups": broken_groups,
        "pcbworld_routability": compute_pcbworld_routability(
            conns_routed,
            conns_total,
            kicad_drc_new,
            via_count=vias,
            wirelength_mm=wl_mm,
            baseline_hpwl_mm=proxies["proxy_hpwl_mm"],
        ),
        "drc_counts": {
            "raw_violations": kicad_drc_new,
            "unique_affected_objects": kicad_drc_new,
        },
        "provenance": build_report_provenance(
            budget=f"expansions={expansions}",
        ),
    }


def compute_pcbworld_routability(
    routed_connections,
    total_connections,
    drc_violations,
    *,
    via_count=0,
    wirelength_mm=0.0,
    baseline_hpwl_mm=0.0,
):
    """Compute deterministic PCBWorld routability score in [0.0, 100.0] with explicit sub-terms."""
    comp = (
        max(0.0, min(1.0, float(routed_connections) / float(total_connections)))
        if total_connections > 0
        else 1.0
    )
    drc = max(0, int(drc_violations))
    drc_clean = 1.0 / (1.0 + float(drc))
    if baseline_hpwl_mm > 0.0 and wirelength_mm > 0.0:
        len_eff = max(0.0, min(1.0, float(baseline_hpwl_mm) / float(wirelength_mm)))
    else:
        len_eff = 1.0
    excess_vias = max(0, int(via_count) - max(0, int(routed_connections)))
    via_eff = 1.0 / (1.0 + 0.01 * float(excess_vias))
    score = max(0.0, min(100.0, 100.0 * comp * drc_clean * (0.85 + 0.10 * len_eff + 0.05 * via_eff)))
    return {
        "formula_id": "pcbworld_v1",
        "completion_ratio": round(comp, 6),
        "drc_cleanliness": round(drc_clean, 6),
        "length_efficiency": round(len_eff, 6),
        "via_efficiency": round(via_eff, 6),
        "routability_score": round(score, 4),
    }


def compute_compactness_score(board_width_mm, board_height_mm, *, board_thickness_mm=1.6, via_count=0, copper_layers=2):
    """Compute PCBGolf compactness score: bounding_volume + 50 * vias + 5000 * copper_layers."""
    vol = max(0.0, float(board_width_mm)) * max(0.0, float(board_height_mm)) * max(0.0, float(board_thickness_mm))
    via_term = 50.0 * float(max(0, int(via_count)))
    layer_term = 5000.0 * float(max(0, int(copper_layers)))
    return {
        "bounding_volume_mm3": round(vol, 4),
        "via_term": round(via_term, 4),
        "layer_term": round(layer_term, 4),
        "total_score": round(vol + via_term + layer_term, 4),
    }


def count_drc_modes(violations, *, advisory_types=None):
    """Return both raw_violations and unique_affected_objects DRC counts plus critical/advisory split."""
    adv_set = {str(t).lower() for t in (advisory_types or (
        "courtyards_overlap", "duplicate_footprints", "extra_footprint",
        "lib_footprint_issues", "lib_footprint_mismatch", "missing_courtyard",
        "missing_footprint", "silk_edge_clearance", "silk_over_copper",
        "silk_overlap", "text_height", "text_thickness",
    ))}
    raw_total = 0
    crit_raw = 0
    adv_raw = 0
    uniq_all = set()
    uniq_crit = set()
    uniq_adv = set()
    for v in violations or ():
        raw_total += 1
        rtype = str(v.get("type") or v.get("rule_type") or "unknown").lower()
        items = v.get("items") or ()
        objs = sorted(str(it.get("uuid") or it.get("description") or it) for it in items[:2])
        while len(objs) < 2:
            objs.append("")
        key = (rtype, objs[0], objs[1])
        uniq_all.add(key)
        if rtype in adv_set:
            adv_raw += 1
            uniq_adv.add(key)
        else:
            crit_raw += 1
            uniq_crit.add(key)
    return {
        "raw_violations": raw_total,
        "unique_affected_objects": len(uniq_all),
        "critical_raw": crit_raw,
        "critical_unique": len(uniq_crit),
        "advisory_raw": adv_raw,
        "advisory_unique": len(uniq_adv),
    }


def build_report_provenance(
    *,
    benchmark_version="hyperroute-bench-v1",
    fab_profile="jlcpcb_2l_standard",
    checker_versions=None,
    budget="expansions=150000;max_iterations=8;threads=1",
):
    """Build the four required report provenance labels."""
    cv = dict(checker_versions or {"hyperroute": "0.1", "kicad_cli": "10.0.9"})
    return {
        "benchmark_version": str(benchmark_version),
        "fab_profile": str(fab_profile),
        "checker_versions": cv,
        "budget": str(budget),
    }


def run_critical_net_probe(
    candidate_id,
    pcb_text,
    critical_nets,
    *,
    router=None,
    kicad_cli="kicad-cli",
    max_iterations=8,
    max_expansions=150000,
    board_thickness_mm=1.6,
    fab_profile="jlcpcb_2l_standard",
    benchmark_version="hyperroute-bench-v1",
):
    """Fast bounded critical-nets-only routing probe for screening placement candidates."""
    probed_nets = sorted(set(str(n) for n in critical_nets if str(n).strip()))
    extra = ["--max-iterations", str(int(max_iterations)), "--threads", "1"]
    scored = score_placement_candidate(
        candidate_id,
        pcb_text,
        router=router,
        kicad_cli=kicad_cli,
        router_args=extra,
        only_nets=probed_nets,
    )
    parsed = parse_kicad_pcb(pcb_text)
    x0, y0, x1, y1 = parsed.outline_bbox
    board_w_mm = max(0.0, float(x1) - float(x0))
    board_h_mm = max(0.0, float(y1) - float(y0))
    copper_layers = len(parsed.copper_layers) if parsed.copper_layers else 2
    scored["probed_nets"] = probed_nets
    scored["pcbworld_routability"] = compute_pcbworld_routability(
        scored["connections_routed"],
        scored["connections_total"],
        scored["kicad_drc_new"],
        via_count=scored["vias"],
        wirelength_mm=scored["total_wirelength_mm"],
        baseline_hpwl_mm=scored["proxy_hpwl_mm"],
    )
    scored["compactness_score"] = compute_compactness_score(
        board_w_mm,
        board_h_mm,
        board_thickness_mm=board_thickness_mm,
        via_count=scored["vias"],
        copper_layers=copper_layers,
    )
    scored["provenance"] = build_report_provenance(
        benchmark_version=benchmark_version,
        fab_profile=fab_profile,
        budget=f"expansions={int(max_expansions)};max_iterations={int(max_iterations)};threads=1",
    )
    return scored


def actual_routing_rank_key(candidate):
    """Higher tuple is strictly better: `(drc_clean, -drc_new, -unrouted, -vias, -wirelength_mm)`."""
    drc_new = int(candidate.get("kicad_drc_new", 0))
    return (
        1 if (candidate.get("execution_status", "ok") == "ok" and drc_new == 0) else 0,
        -drc_new,
        -int(candidate.get("unrouted", 0)),
        -int(candidate.get("vias", 0)),
        -round(float(candidate.get("total_wirelength_mm", 0.0)), 4),
    )


def detect_proxy_rank_inversions(candidates, *, metrics=("proxy_hpwl_mm", "proxy_congestion"), eps=1e-9):
    """Detect every pair `(A, B)` where a proxy ranks `A` better than `B` while actual routing proves `B` strictly better."""
    ordered = sorted(candidates, key=lambda c: str(c["candidate_id"]))
    inversions = []
    by_metric = {}
    for metric in metrics:
        m_invs = []
        pairs_checked = 0
        for i in range(len(ordered)):
            for j in range(i + 1, len(ordered)):
                a = ordered[i]
                b = ordered[j]
                if metric not in a or metric not in b:
                    continue
                pairs_checked += 1
                pa = float(a[metric])
                pb = float(b[metric])
                ra = actual_routing_rank_key(a)
                rb = actual_routing_rank_key(b)
                if pa < pb - eps and rb > ra:
                    proxy_pref, actual_win = a, b
                elif pb < pa - eps and ra > rb:
                    proxy_pref, actual_win = b, a
                else:
                    continue
                inv = {
                    "proxy_metric": metric,
                    "proxy_preferred": proxy_pref["candidate_id"],
                    "actual_better": actual_win["candidate_id"],
                    "proxy_preferred_value": round(float(proxy_pref[metric]), 4),
                    "actual_better_value": round(float(actual_win[metric]), 4),
                    "proxy_delta": round(float(actual_win[metric]) - float(proxy_pref[metric]), 4),
                    "actual_diff": {
                        "drc_new": [proxy_pref["kicad_drc_new"], actual_win["kicad_drc_new"]],
                        "unrouted": [proxy_pref["unrouted"], actual_win["unrouted"]],
                        "vias": [proxy_pref["vias"], actual_win["vias"]],
                        "total_wirelength_mm": [proxy_pref["total_wirelength_mm"], actual_win["total_wirelength_mm"]],
                    },
                }
                m_invs.append(inv)
                inversions.append(inv)
        by_metric[metric] = {
            "pairs_checked": pairs_checked,
            "inversion_count": len(m_invs),
            "inversions": m_invs,
        }

    return {
        "total_inversions": len(inversions),
        "has_inversion": len(inversions) > 0,
        "by_metric": by_metric,
        "inversions": inversions,
    }


def compare_placement_alternatives(candidates, *, control_id=None, title="Placement Alternatives Comparison"):
    """Rank candidates by actual routing, diff against fixed-placement control, and audit proxy inversions."""
    if not candidates:
        raise PlacementEvalError("compare_placement_alternatives requires at least one candidate")

    control = None
    if control_id is not None:
        for c in candidates:
            if c["candidate_id"] == control_id:
                control = c
                break
    if control is None:
        for c in candidates:
            if c.get("is_control"):
                control = c
                break

    ranked = sorted(
        candidates,
        key=lambda c: (
            tuple(-x for x in actual_routing_rank_key(c)),
            int(c.get("expansions", 0)),
            str(c["candidate_id"]),
        ),
    )

    enriched = []
    for rank_idx, cand in enumerate(ranked, start=1):
        entry = dict(cand)
        entry["actual_rank"] = rank_idx
        if control is not None:
            entry["delta_vs_control"] = {
                "control_id": control["candidate_id"],
                "connections_routed": cand["connections_routed"] - control["connections_routed"],
                "unrouted": cand["unrouted"] - control["unrouted"],
                "clean_nets": cand["clean_nets"] - control["clean_nets"],
                "clean_pad_groups": cand["clean_pad_groups"] - control["clean_pad_groups"],
                "vias": cand["vias"] - control["vias"],
                "total_wirelength_mm": round(cand["total_wirelength_mm"] - control["total_wirelength_mm"], 4),
                "expansions": cand["expansions"] - control["expansions"],
                "kicad_drc_new": cand["kicad_drc_new"] - control["kicad_drc_new"],
                "proxy_hpwl_mm": round(cand["proxy_hpwl_mm"] - control["proxy_hpwl_mm"], 4),
                "strictly_better_than_control": actual_routing_rank_key(cand) > actual_routing_rank_key(control),
                "gain_source": (
                    "fixed_placement_control"
                    if cand.get("is_control") or cand["moved_part_count"] == 0
                    else "placement_change"
                ),
            }
        enriched.append(entry)

    inversions = detect_proxy_rank_inversions(enriched)
    accepted_best = next((c for c in enriched if c["accepted"]), None)

    return {
        "schema_version": SCHEMA_VERSION,
        "title": title,
        "control_id": control["candidate_id"] if control is not None else None,
        "best_accepted_id": accepted_best["candidate_id"] if accepted_best is not None else None,
        "candidates": enriched,
        "proxy_rank_inversions": inversions,
    }


def format_comparison_markdown(comparison):
    """Render a concise, path-free Markdown summary table for a placement comparison."""
    lines = [
        f"### {comparison.get('title', 'Placement Alternatives Comparison')}",
        "",
        "| Rank | Candidate | Role | Moved | HPWL (mm) | Cong | Clean Nets | Clean Pads | Unrouted | Vias | Length (mm) | Expansions | New DRC | Status |",
        "|---:|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---|",
    ]
    for c in comparison.get("candidates", []):
        role = "control (fixed)" if c.get("is_control") else "placement"
        status = "ACCEPT" if c.get("accepted") else "REJECT"
        lines.append(
            f"| {c['actual_rank']} | `{c['candidate_id']}` | {role} | {c['moved_part_count']} | "
            f"{c['proxy_hpwl_mm']:.2f} | {c['proxy_congestion']:.3f} | "
            f"{c['clean_nets']}/{c['routable_nets']} | {c['clean_pad_groups']}/{c['total_pad_groups']} | "
            f"{c['unrouted']} | {c['vias']} | {c['total_wirelength_mm']:.2f} | "
            f"{c['expansions']} | {c['kicad_drc_new']} | {status} |"
        )

    inv = comparison.get("proxy_rank_inversions") or {}
    lines.append("")
    if inv.get("has_inversion"):
        lines.append(f"**Proxy-vs-Actual Rank Inversions Detected:** {inv['total_inversions']}")
        for item in inv.get("inversions", []):
            lines.append(
                f"- `{item['proxy_metric']}` preferred `{item['proxy_preferred']}` "
                f"({item['proxy_preferred_value']}) over `{item['actual_better']}` "
                f"({item['actual_better_value']}), but actual routing proved `{item['actual_better']}` "
                f"strictly better (unrouted {item['actual_diff']['unrouted'][0]}->{item['actual_diff']['unrouted'][1]}, "
                f"vias {item['actual_diff']['vias'][0]}->{item['actual_diff']['vias'][1]}, "
                f"DRC {item['actual_diff']['drc_new'][0]}->{item['actual_diff']['drc_new'][1]})."
            )
    else:
        lines.append("**Proxy-vs-Actual Rank Inversions Detected:** 0")
    return _sanitize_text("\n".join(lines) + "\n")


# ---------------------------------------------------------------------------
# Synthetic KiCad 10 board builder helpers (pure Python, zero pcbnew)
# ---------------------------------------------------------------------------

def _make_kicad_pro(board_name, rules):
    return {
        "board": {
            "design_settings": {
                "drc_exclusions": [],
                "meta": {"version": 2},
                "rule_severities": {
                    "annular_width": "error",
                    "clearance": "error",
                    "copper_edge_clearance": "error",
                    "drill_out_of_range": "error",
                    "hole_clearance": "error",
                    "hole_to_hole": "error",
                    "invalid_outline": "error",
                    "shorting_items": "error",
                    "solder_mask_bridge": "ignore",
                    "track_width": "error",
                    "tracks_crossing": "error",
                    "unconnected_items": "error",
                },
                "rules": {
                    "max_error": 0.005,
                    "min_clearance": rules["clearance_mm"],
                    "min_connection": 0.0,
                    "min_copper_edge_clearance": rules["min_copper_edge_mm"],
                    "min_hole_clearance": rules["clearance_mm"],
                    "min_hole_to_hole": rules["min_hole_to_hole_mm"],
                    "min_through_hole_diameter": 0.2,
                    "min_track_width": rules["min_track_width_mm"],
                    "min_via_annular_width": 0.1,
                    "min_via_diameter": rules["via_diameter_mm"],
                    "solder_mask_to_copper_clearance": 0.0,
                },
            },
        },
        "meta": {"filename": f"{board_name}.kicad_pro", "version": 3},
        "net_settings": {
            "classes": [
                {
                    "clearance": rules["clearance_mm"],
                    "diff_pair_gap": rules["clearance_mm"],
                    "diff_pair_via_gap": rules["clearance_mm"],
                    "diff_pair_width": rules["track_width_mm"],
                    "name": "Default",
                    "priority": 2147483647,
                    "track_width": rules["track_width_mm"],
                    "via_diameter": rules["via_diameter_mm"],
                    "via_drill": rules["via_drill_mm"],
                }
            ],
            "meta": {"version": 5},
            "netclass_patterns": [],
        },
    }


def _make_kicad10_pcb(board_name, width_mm, height_mm, footprints, *, segments=(), vias=(),
                      layers=2, origin=(10.0, 10.0), seed=61001):
    """Build a valid KiCad 10 `.kicad_pcb` string deterministically."""
    ox, oy = origin
    x0, y0, x1, y1 = ox, oy, ox + width_mm, oy + height_mm

    if layers == 2:
        cu_lines = ['\t\t(0 "F.Cu" signal)', '\t\t(2 "B.Cu" signal)']
    else:
        cu_lines = [
            '\t\t(0 "F.Cu" signal)',
            '\t\t(4 "In1.Cu" signal)',
            '\t\t(6 "In2.Cu" signal)',
            '\t\t(2 "B.Cu" signal)',
        ]

    header = [
        "(kicad_pcb",
        "\t(version 20260206)",
        '\t(generator "hyperroute_placement_eval")',
        '\t(generator_version "1.0")',
        "\t(general",
        "\t\t(thickness 1.6)",
        "\t\t(legacy_teardrops no)",
        "\t)",
        '\t(paper "A4")',
        "\t(layers",
        *cu_lines,
        '\t\t(1 "F.Mask" user)',
        '\t\t(3 "B.Mask" user)',
        '\t\t(5 "F.SilkS" user "F.Silkscreen")',
        '\t\t(7 "B.SilkS" user "B.Silkscreen")',
        '\t\t(13 "F.Paste" user)',
        '\t\t(15 "B.Paste" user)',
        '\t\t(25 "Edge.Cuts" user)',
        '\t\t(29 "B.CrtYd" user "B.Courtyard")',
        '\t\t(31 "F.CrtYd" user "F.Courtyard")',
        '\t\t(33 "B.Fab" user)',
        '\t\t(35 "F.Fab" user)',
        "\t)",
        "\t(setup",
        "\t\t(pad_to_mask_clearance 0)",
        "\t\t(allow_soldermask_bridges_in_footprints no)",
        "\t)",
    ]

    fp_blocks = []
    for fp in footprints:
        ref = fp["ref"]
        fp_name = fp.get("fp_name", "Custom:FP")
        fx = ox + fp["x_mm"]
        fy = oy + fp["y_mm"]
        frot = _norm_angle(fp.get("angle_deg", 0.0))
        locked = bool(fp.get("locked", False))
        fp_layer = fp.get("layer", "F.Cu")
        attr = fp.get("attr", "smd")
        fp_uid = _det_uuid(f"{board_name}:{seed}", f"fp:{ref}")
        ref_uid = _det_uuid(f"{board_name}:{seed}", f"ref:{ref}")
        val_uid = _det_uuid(f"{board_name}:{seed}", f"val:{ref}")
        flines = [
            f'\t(footprint "{fp_name}"',
            f'\t\t(layer "{fp_layer}")',
            f'\t\t(uuid "{fp_uid}")',
            f'\t\t{_format_at(fx, fy, frot)}',
        ]
        if locked:
            flines.append("\t\t(locked yes)")
        flines.extend([
            f'\t\t(property "Reference" "{ref}"',
            "\t\t\t(at 0 -1.5 0)",
            '\t\t\t(layer "F.SilkS")',
            "\t\t\t(hide yes)",
            f'\t\t\t(uuid "{ref_uid}")',
            "\t\t\t(effects (font (size 0.8 0.8) (thickness 0.12)))",
            "\t\t)",
            f'\t\t(property "Value" "{fp_name}"',
            "\t\t\t(at 0 1.5 0)",
            '\t\t\t(layer "F.Fab")',
            "\t\t\t(hide yes)",
            f'\t\t\t(uuid "{val_uid}")',
            "\t\t\t(effects (font (size 0.8 0.8) (thickness 0.12)))",
            "\t\t)",
            f"\t\t(attr {attr})",
            "\t\t(duplicate_pad_numbers_are_jumpers no)",
        ])
        for pidx, pad in enumerate(fp["pads"]):
            pnum, kind, shape, lx, ly, sx, sy, drill, net = pad
            puid = _det_uuid(f"{board_name}:{seed}", f"pad:{ref}:{pnum}:{pidx}")
            flines.append(f'\t\t(pad "{pnum}" {kind} {shape}')
            flines.append(f'\t\t\t{_format_at(lx, ly, frot)}')
            flines.append(f"\t\t\t(size {_fmt_mm(sx)} {_fmt_mm(sy)})")
            if drill is not None:
                flines.append(f"\t\t\t(drill {_fmt_mm(drill)})")
                flines.append('\t\t\t(layers "*.Cu" "*.Mask")')
                flines.append("\t\t\t(remove_unused_layers no)")
            else:
                if fp_layer == "B.Cu":
                    flines.append('\t\t\t(layers "B.Cu" "B.Mask" "B.Paste")')
                else:
                    flines.append('\t\t\t(layers "F.Cu" "F.Mask" "F.Paste")')
            if net:
                flines.append(f'\t\t\t(net "{net}")')
            flines.append(f'\t\t\t(uuid "{puid}")')
            flines.append("\t\t)")
        flines.append("\t\t(embedded_fonts no)")
        flines.append("\t)")
        fp_blocks.append("\n".join(flines))

    edges = [((x0, y0), (x1, y0)), ((x1, y0), (x1, y1)), ((x1, y1), (x0, y1)), ((x0, y1), (x0, y0))]
    edge_blocks = []
    for idx, ((ax, ay), (bx, by)) in enumerate(edges):
        euid = _det_uuid(f"{board_name}:{seed}", f"edge:{idx}")
        edge_blocks.append(
            "\t(gr_line\n"
            f"\t\t(start {_fmt_mm(ax)} {_fmt_mm(ay)})\n"
            f"\t\t(end {_fmt_mm(bx)} {_fmt_mm(by)})\n"
            "\t\t(stroke (width 0.1) (type solid))\n"
            '\t\t(layer "Edge.Cuts")\n'
            f'\t\t(uuid "{euid}")\n'
            "\t)"
        )

    seg_blocks = []
    for idx, (ax, ay, bx, by, w, layer, net) in enumerate(segments):
        suid = _det_uuid(f"{board_name}:{seed}", f"seg:{idx}")
        net_clause = f'(net "{net}") ' if net else ""
        seg_blocks.append(
            f'\t(segment (start {_fmt_mm(ox + ax)} {_fmt_mm(oy + ay)}) '
            f'(end {_fmt_mm(ox + bx)} {_fmt_mm(oy + by)}) '
            f'(width {_fmt_mm(w)}) (layer "{layer}") {net_clause}(uuid "{suid}"))'
        )

    via_blocks = []
    for idx, (vx, vy, size, drill, net) in enumerate(vias):
        vuid = _det_uuid(f"{board_name}:{seed}", f"via:{idx}")
        net_clause = f'(net "{net}") ' if net else ""
        via_blocks.append(
            f'\t(via (at {_fmt_mm(ox + vx)} {_fmt_mm(oy + vy)}) (size {_fmt_mm(size)}) '
            f'(drill {_fmt_mm(drill)}) (layers "F.Cu" "B.Cu") {net_clause}(uuid "{vuid}"))'
        )

    return "\n".join(header + fp_blocks + edge_blocks + seg_blocks + via_blocks + ["\t(embedded_fonts no)", ")"]) + "\n"


# ---------------------------------------------------------------------------
# 1. HeyPCB LED-Matrix Single-Part Orientation Recovery Experiment
# ---------------------------------------------------------------------------

def build_led_matrix_fixture(*, target_locked=False):
    """Build a deterministic 2-row single-layer SMD LED-matrix `.kicad_pcb` fixture.

    Row 1 has three 4-pin SMD LEDs (`D1`, `D2`, `D3`) seated in a sealed planar `F.Cu` corridor
    bounded by fixed `+5V` (top) and `GND` (bottom) power rails, with Row 2 (`D4`, `D5`, `D6`)
    and `U1`/`J1` already routed cleanly.

    At `D2`'s initial `0°` orientation, `D2`'s 4 pins are rotated 180° out of alignment with its
    neighbors (`DATA_12` right, `+5V` bottom, `DATA_23` left, `GND` top), creating a planar
    crossing inside the sealed corridor (`unrouted >= 1`). Rotating `D2` to `180°` aligns
    `DATA_12 -> left (D1-DOUT)`, `+5V -> top`, `DATA_23 -> right (D3-DIN)`, and `GND -> bottom`,
    closing all connections with 0 vias, 0 new DRC violations, and every previously connected
    pad group preserved.
    """
    rules = {
        "clearance_mm": 0.25,
        "track_width_mm": 0.25,
        "min_track_width_mm": 0.2,
        "via_diameter_mm": 0.8,
        "via_drill_mm": 0.4,
        "min_copper_edge_mm": 0.5,
        "min_hole_to_hole_mm": 0.3,
    }

    def led_pads_normal(din, vdd, dout, gnd):
        # Standard orientation: DIN left, VDD top, DOUT right, GND bottom
        return [
            ("1", "smd", "rect", -1.6, 0.0, 0.9, 0.9, None, din),
            ("2", "smd", "rect", 0.0, -1.6, 0.9, 0.9, None, vdd),
            ("3", "smd", "rect", 1.6, 0.0, 0.9, 0.9, None, dout),
            ("4", "smd", "rect", 0.0, 1.6, 0.9, 0.9, None, gnd),
        ]

    # Single-layer LED matrix corridor (1L F.Cu, matching dense single-sided LED matrices)
    # where planar pin-crossing around D2 cannot be bridged by vias, AND fixed rails + Row 2
    # LEDs already carry routed copper whose pad groups must remain 100% intact.
    footprints = [
        {
            "ref": "U1", "fp_name": "Matrix:Driver", "x_mm": 6.0, "y_mm": 12.0, "locked": True,
            "pads": [
                ("1", "smd", "rect", 0.0, -4.0, 1.0, 1.0, None, "+5V"),
                ("2", "smd", "rect", 0.0, 0.0, 1.0, 1.0, None, "DATA_IN"),
                ("3", "smd", "rect", 0.0, 4.0, 1.0, 1.0, None, "GND"),
                ("4", "smd", "rect", 0.0, 8.0, 1.0, 1.0, None, "ROW2_IN"),
            ],
        },
        # Row 1: D1 (fixed), D2 (target LED under test, 180° misoriented at 0°), D3 (fixed)
        {
            "ref": "D1", "fp_name": "LED:SMD_4P", "x_mm": 13.0, "y_mm": 12.0, "locked": True,
            "pads": led_pads_normal("DATA_IN", "+5V", "DATA_12", "GND"),
        },
        {
            "ref": "D2", "fp_name": "LED:SMD_4P", "x_mm": 21.0, "y_mm": 12.0, "locked": target_locked,
            "pads": [
                ("1", "smd", "rect", 1.1, 0.0, 0.9, 0.9, None, "DATA_12"),
                ("2", "smd", "rect", 0.0, 1.1, 0.9, 0.9, None, "+5V"),
                ("3", "smd", "rect", -1.1, 0.0, 0.9, 0.9, None, "DATA_23"),
                ("4", "smd", "rect", 0.0, -1.1, 0.9, 0.9, None, "GND"),
            ],
        },
        {
            "ref": "D3", "fp_name": "LED:SMD_4P", "x_mm": 29.0, "y_mm": 12.0, "locked": True,
            "pads": led_pads_normal("DATA_23", "+5V", "DATA_OUT", "GND"),
        },
        # Row 2: D4, D5, D6 (all fixed and already completely routed!)
        {
            "ref": "D4", "fp_name": "LED:SMD_4P", "x_mm": 13.0, "y_mm": 22.0, "locked": True,
            "pads": led_pads_normal("ROW2_IN", "+5V", "ROW2_45", "GND"),
        },
        {
            "ref": "D5", "fp_name": "LED:SMD_4P", "x_mm": 21.0, "y_mm": 22.0, "locked": True,
            "pads": led_pads_normal("ROW2_45", "+5V", "ROW2_56", "GND"),
        },
        {
            "ref": "D6", "fp_name": "LED:SMD_4P", "x_mm": 29.0, "y_mm": 22.0, "locked": True,
            "pads": led_pads_normal("ROW2_56", "+5V", "ROW2_OUT", "GND"),
        },
        # Right-side output terminator (fixed)
        {
            "ref": "J1", "fp_name": "Matrix:Out", "x_mm": 36.0, "y_mm": 12.0, "locked": True,
            "pads": [
                ("1", "smd", "rect", 0.0, 0.0, 1.0, 1.0, None, "DATA_OUT"),
                ("2", "smd", "rect", 0.0, 10.0, 1.0, 1.0, None, "ROW2_OUT"),
            ],
        },
        # Fixed B.Cu matrix column bus anchors (locked): dense existing B.Cu copper under Row 1
        # prevents vias in D2's corridor while keeping 0 baseline DRC violations.
        {
            "ref": "B1", "fp_name": "Bus:BackAnchor", "x_mm": 12.0, "y_mm": 12.0, "locked": True,
            "layer": "B.Cu",
            "pads": [
                ("1", "smd", "rect", 0.0, -3.0, 0.8, 0.8, None, "B_BUS"),
                ("2", "smd", "rect", 0.0, 3.0, 0.8, 0.8, None, "B_BUS"),
            ],
        },
        {
            "ref": "B2", "fp_name": "Bus:BackAnchor", "x_mm": 30.0, "y_mm": 12.0, "locked": True,
            "layer": "B.Cu",
            "pads": [
                ("1", "smd", "rect", 0.0, -3.0, 0.8, 0.8, None, "B_BUS"),
                ("2", "smd", "rect", 0.0, 3.0, 0.8, 0.8, None, "B_BUS"),
            ],
        },
    ]

    # Sealed planar corridor rails (y=9.9 top +5V, y=14.1 bottom GND -> 0.40 mm gap to D2's
    # top/bottom pads, and 0.28 mm diagonal gap between D2's own pads: >= 0.25 mm DRC clearance,
    # < 0.75 mm needed to spiral another net past or through D2!)
    segments = [
        # +5V rail (top at y=9.9, sealing top of Row 1, and feeding Row 2 via left trunk at x=3.0)
        (6.0, 8.0, 6.0, 9.9, 0.3, "F.Cu", "+5V"),
        (6.0, 9.9, 13.0, 9.9, 0.3, "F.Cu", "+5V"),
        (13.0, 9.9, 13.0, 10.4, 0.3, "F.Cu", "+5V"),    # D1-2 (+5V)
        (13.0, 9.9, 29.0, 9.9, 0.3, "F.Cu", "+5V"),    # spans tightly above D2!
        (29.0, 9.9, 29.0, 10.4, 0.3, "F.Cu", "+5V"),   # D3-2 (+5V)
        (6.0, 9.9, 3.0, 9.9, 0.3, "F.Cu", "+5V"),
        (3.0, 9.9, 3.0, 18.5, 0.3, "F.Cu", "+5V"),
        (3.0, 18.5, 29.0, 18.5, 0.3, "F.Cu", "+5V"),
        (13.0, 18.5, 13.0, 20.4, 0.3, "F.Cu", "+5V"),  # D4-2
        (21.0, 18.5, 21.0, 20.4, 0.3, "F.Cu", "+5V"),  # D5-2
        (29.0, 18.5, 29.0, 20.4, 0.3, "F.Cu", "+5V"),  # D6-2
        # GND rail (bottom of Row 1 at y=14.1, sealing bottom of Row 1, and Row 2 at y=25.5 via right trunk)
        (6.0, 16.0, 6.0, 14.1, 0.3, "F.Cu", "GND"),
        (6.0, 14.1, 13.0, 14.1, 0.3, "F.Cu", "GND"),
        (13.0, 14.1, 13.0, 13.6, 0.3, "F.Cu", "GND"),  # D1-4 (GND)
        (13.0, 14.1, 29.0, 14.1, 0.3, "F.Cu", "GND"),  # spans tightly below D2!
        (29.0, 14.1, 29.0, 13.6, 0.3, "F.Cu", "GND"),  # D3-4 (GND)
        (29.0, 14.1, 38.5, 14.1, 0.3, "F.Cu", "GND"),
        (38.5, 14.1, 38.5, 25.5, 0.3, "F.Cu", "GND"),
        (38.5, 25.5, 13.0, 25.5, 0.3, "F.Cu", "GND"),
        (13.0, 25.5, 13.0, 23.6, 0.3, "F.Cu", "GND"),  # D4-4
        (21.0, 25.5, 21.0, 23.6, 0.3, "F.Cu", "GND"),  # D5-4
        (29.0, 25.5, 29.0, 23.6, 0.3, "F.Cu", "GND"),  # D6-4
        # Row 1 fixed data segments (unaffected nets)
        (6.0, 12.0, 11.4, 12.0, 0.25, "F.Cu", "DATA_IN"),    # U1-2 -> D1-1
        (30.6, 12.0, 36.0, 12.0, 0.25, "F.Cu", "DATA_OUT"),  # D3-3 -> J1-1
        # Row 2 fixed data segments (unaffected nets)
        (6.0, 20.0, 6.0, 22.0, 0.25, "F.Cu", "ROW2_IN"),
        (6.0, 22.0, 11.4, 22.0, 0.25, "F.Cu", "ROW2_IN"),    # U1-4 -> D4-1
        (14.6, 22.0, 19.4, 22.0, 0.25, "F.Cu", "ROW2_45"),   # D4-3 -> D5-1
        (22.6, 22.0, 27.4, 22.0, 0.25, "F.Cu", "ROW2_56"),   # D5-3 -> D6-1
        (30.6, 22.0, 36.0, 22.0, 0.25, "F.Cu", "ROW2_OUT"),  # D6-3 -> J1-2
        # Dense existing B.Cu bus bars under Row 1 (0.45 mm traces at 0.90 mm pitch -> 0.45 mm gap:
        # >= 0.25 mm DRC clearance, < 1.3 mm via clearance envelope so D2 cannot escape to B.Cu)
        (12.0, 9.0, 12.0, 15.0, 0.45, "B.Cu", "B_BUS"),
        (30.0, 9.0, 30.0, 15.0, 0.45, "B.Cu", "B_BUS"),
        *[(12.0, round(9.0 + k * 0.85, 3), 30.0, round(9.0 + k * 0.85, 3), 0.45, "B.Cu", "B_BUS") for k in range(8)],
    ]

    pcb_text = _make_kicad10_pcb(
        "led_matrix_eval",
        42.0,
        29.0,
        footprints,
        segments=segments,
        layers=2,
        seed=61101,
    )
    pro_dict = _make_kicad_pro("led_matrix_eval", rules)
    return {
        "board_name": "led_matrix_eval",
        "target_ref": "D2",
        "target_locked": bool(target_locked),
        "permitted_angles_deg": [0, 90, 180, 270],
        "affected_nets": ["+5V", "DATA_12", "DATA_23", "GND"],
        "reroute_nets": ["DATA_12", "DATA_23"],
        "pcb_text": pcb_text,
        "pro_dict": pro_dict,
        "rules": rules,
    }


def run_led_matrix_rotation_eval(
    *,
    router=None,
    kicad_cli="kicad-cli",
    target_locked=False,
    route_runner=None,
    permitted_angles=(0, 90, 180, 270),
):
    """Run the HeyPCB LED-matrix single-part orientation recovery protocol.

    Tries each permitted orientation of `D2` (keeping all other footprints fixed), reroutes
    only `D2`'s affected nets beside the `0°` fixed-placement control, checks that:
      - the missing connection closes (`unrouted == 0`),
      - every previously connected pad group stays connected,
      - `0` new KiCad DRC violations appear.
    Offers the best qualifying rotation when unlocked; refuses and keeps `D2` put when locked.
    """
    fixture = build_led_matrix_fixture(target_locked=target_locked)
    base_pcb = fixture["pcb_text"]
    target_ref = fixture["target_ref"]
    affected_nets = fixture["affected_nets"]
    reroute_nets = fixture["reroute_nets"]
    base_board = parse_kicad_pcb(base_pcb)
    target_fp = base_board.footprints_by_ref[target_ref]
    target_pad_labels = [f"{target_ref}-{p.pad_number}" for p in target_fp.pads if p.pad_type != "np_thru_hole"]

    # Always score the 0° fixed-placement control first
    control_score = score_placement_candidate(
        f"{target_ref}_rot_0",
        base_pcb,
        label=f"{target_ref} @ 0° (fixed-placement control)",
        is_control=True,
        reference_pcb_text=base_pcb,
        router=router,
        pro_dict=fixture["pro_dict"],
        rules=fixture["rules"],
        only_nets=affected_nets,
        reroute_nets=reroute_nets,
        kicad_cli=kicad_cli,
        route_runner=route_runner,
        ignore_preserved_pads=target_pad_labels,
    )
    control_score["angle_deg"] = 0
    control_score["ref"] = target_ref

    candidates = [control_score]
    refusals = []
    locked_refused = False

    for angle in permitted_angles:
        norm_a = int(round(_norm_angle(angle)))
        if norm_a == 0:
            continue
        xform = transform_footprint_pose(base_pcb, target_ref, angle_deg=float(norm_a))
        if xform["refused"]:
            if xform["reason"] == "footprint_locked":
                locked_refused = True
            refusals.append({
                "ref": target_ref,
                "requested_angle_deg": norm_a,
                "reason": xform["reason"],
            })
            continue
        sc_res = score_placement_candidate(
            f"{target_ref}_rot_{norm_a}",
            xform["pcb_text"],
            label=f"{target_ref} @ {norm_a}°",
            is_control=False,
            reference_pcb_text=base_pcb,
            router=router,
            pro_dict=fixture["pro_dict"],
            rules=fixture["rules"],
            only_nets=affected_nets,
            reroute_nets=reroute_nets,
            kicad_cli=kicad_cli,
            route_runner=route_runner,
            ignore_preserved_pads=target_pad_labels,
        )
        sc_res["angle_deg"] = norm_a
        sc_res["ref"] = target_ref
        sc_res["affected_pads"] = xform["affected_pads"]
        candidates.append(sc_res)

    comparison = compare_placement_alternatives(
        candidates,
        control_id=control_score["candidate_id"],
        title=f"LED-Matrix Single-Part Orientation Recovery ({target_ref}, locked={target_locked})",
    )

    # Offer a non-control rotation iff it closes the open connection, preserves all previously
    # connected pad groups, introduces 0 new KiCad DRC violations, and beats the control!
    offer = None
    for cand in comparison["candidates"]:
        if cand["is_control"]:
            continue
        if (
            cand["accepted"]
            and cand["kicad_drc_new"] == 0
            and cand["unrouted"] == 0
            and cand["previously_connected_preserved"]
            and cand["unrouted"] < control_score["unrouted"]
        ):
            offer = {
                "ref": target_ref,
                "angle_deg": cand["angle_deg"],
                "candidate_id": cand["candidate_id"],
                "affected_pads": cand.get("affected_pads", []),
                "control_unrouted": control_score["unrouted"],
                "offered_unrouted": cand["unrouted"],
                "kicad_drc_new": cand["kicad_drc_new"],
                "previously_connected_preserved": cand["previously_connected_preserved"],
                "delta_vs_control": cand.get("delta_vs_control"),
            }
            break

    return {
        "schema_version": SCHEMA_VERSION,
        "experiment": "led_matrix_orientation_recovery",
        "target_ref": target_ref,
        "target_locked": bool(target_locked),
        "offered": offer is not None,
        "offer": offer,
        "locked_refused": locked_refused,
        "refusals": refusals,
        "footprint_stayed_put": (offer is None) if target_locked else False,
        "control": control_score,
        "comparison": comparison,
        "markdown": format_comparison_markdown(comparison),
    }


# ---------------------------------------------------------------------------
# 2. Reference-Free Functional-Block-Guided vs Flat Placement A/B Protocol
# ---------------------------------------------------------------------------

def build_mixed_signal_brief():
    """Return a deterministic mixed-signal schematic brief (netlist + functional blocks + fixed I/O).

    Block membership is derived strictly from the schematic/netlist specification — never from
    any movable component's original coordinates.
    """
    rules = {
        "clearance_mm": 0.2,
        "track_width_mm": 0.2,
        "min_track_width_mm": 0.15,
        "via_diameter_mm": 0.6,
        "via_drill_mm": 0.3,
        "min_copper_edge_mm": 0.5,
        "min_hole_to_hole_mm": 0.25,
    }

    def two_pin(n1, n2):
        return [
            ("1", "smd", "rect", -1.0, 0.0, 0.8, 0.8, None, n1),
            ("2", "smd", "rect", 1.0, 0.0, 0.8, 0.8, None, n2),
        ]

    def quad_ic(p1, p2, p3, p4):
        return [
            ("1", "smd", "rect", -1.5, -1.0, 0.8, 0.7, None, p1),
            ("2", "smd", "rect", -1.5, 1.0, 0.8, 0.7, None, p2),
            ("3", "smd", "rect", 1.5, 1.0, 0.8, 0.7, None, p3),
            ("4", "smd", "rect", 1.5, -1.0, 0.8, 0.7, None, p4),
        ]

    # Fixed I/O headers anchored on the board edges (locked=True)
    fixed_connectors = [
        {
            "ref": "J_PWR", "fp_name": "Conn:Hdr3", "x_mm": 5.0, "y_mm": 18.0, "locked": True,
            "pads": [
                ("1", "thru_hole", "circle", 0.0, -2.54, 1.5, 1.5, 0.8, "VIN"),
                ("2", "thru_hole", "circle", 0.0, 0.0, 1.5, 1.5, 0.8, "+3V3"),
                ("3", "thru_hole", "circle", 0.0, 2.54, 1.5, 1.5, 0.8, "GND"),
            ],
        },
        {
            "ref": "J_DIG", "fp_name": "Conn:Hdr4", "x_mm": 51.0, "y_mm": 9.0, "locked": True,
            "pads": [
                ("1", "thru_hole", "circle", 0.0, -3.81, 1.5, 1.5, 0.8, "CLK"),
                ("2", "thru_hole", "circle", 0.0, -1.27, 1.5, 1.5, 0.8, "MOSI"),
                ("3", "thru_hole", "circle", 0.0, 1.27, 1.5, 1.5, 0.8, "MISO"),
                ("4", "thru_hole", "circle", 0.0, 3.81, 1.5, 1.5, 0.8, "CS"),
            ],
        },
        {
            "ref": "J_ANA", "fp_name": "Conn:Hdr3", "x_mm": 51.0, "y_mm": 27.0, "locked": True,
            "pads": [
                ("1", "thru_hole", "circle", 0.0, -2.54, 1.5, 1.5, 0.8, "AIN0"),
                ("2", "thru_hole", "circle", 0.0, 0.0, 1.5, 1.5, 0.8, "AIN1"),
                ("3", "thru_hole", "circle", 0.0, 2.54, 1.5, 1.5, 0.8, "AGND"),
            ],
        },
    ]

    # Movable components (their initial seed coordinates will be discarded by build_reference_free_board!)
    movable_specs = [
        # Power block
        {"ref": "U_REG", "block": "power", "fp_name": "IC:SOIC4", "pads": quad_ic("VIN", "GND", "+3V3", "SW_NODE")},
        {"ref": "C_IN", "block": "power", "fp_name": "R_0805", "pads": two_pin("VIN", "GND")},
        {"ref": "L_PWR", "block": "power", "fp_name": "L_0805", "pads": two_pin("SW_NODE", "+3V3")},
        {"ref": "C_OUT", "block": "power", "fp_name": "C_0805", "pads": two_pin("+3V3", "GND")},
        # Digital block
        {"ref": "U_MCU", "block": "digital", "fp_name": "IC:SOIC4", "pads": quad_ic("D_CLK", "D_MOSI", "MISO", "CS")},
        {"ref": "R_CLK", "block": "digital", "fp_name": "R_0805", "pads": two_pin("D_CLK", "CLK")},
        {"ref": "R_MOSI", "block": "digital", "fp_name": "R_0805", "pads": two_pin("D_MOSI", "MOSI")},
        {"ref": "C_DIG", "block": "digital", "fp_name": "C_0805", "pads": two_pin("+3V3", "GND")},
        # Analog block
        {"ref": "U_ADC", "block": "analog", "fp_name": "IC:SOIC4", "pads": quad_ic("A_F0", "A_F1", "VREF", "AGND")},
        {"ref": "R_AIN0", "block": "analog", "fp_name": "R_0805", "pads": two_pin("A_F0", "AIN0")},
        {"ref": "R_AIN1", "block": "analog", "fp_name": "R_0805", "pads": two_pin("A_F1", "AIN1")},
        {"ref": "C_REF", "block": "analog", "fp_name": "C_0805", "pads": two_pin("VREF", "AGND")},
    ]

    # Deliberately arbitrary initial positions before reference-free stripping (must never be read by placers!)
    footprints = list(fixed_connectors)
    for idx, spec in enumerate(movable_specs):
        footprints.append({
            "ref": spec["ref"],
            "fp_name": spec["fp_name"],
            "x_mm": 12.0 + (idx % 4) * 9.0,
            "y_mm": 8.0 + (idx // 4) * 9.0,
            "locked": False,
            "pads": spec["pads"],
        })

    # Include a dummy designer track to verify build_reference_free_board strips designer copper!
    seed_segments = [(5.0, 18.0, 12.0, 18.0, 0.25, "F.Cu", "+3V3")]
    pcb_text = _make_kicad10_pcb(
        "mixed_signal_ab",
        56.0,
        36.0,
        footprints,
        segments=seed_segments,
        layers=2,
        seed=61201,
    )
    pro_dict = _make_kicad_pro("mixed_signal_ab", rules)
    block_membership = {s["ref"]: s["block"] for s in movable_specs}
    block_regions = {
        "power": {"x_range_mm": [22.0, 32.0], "y_range_mm": [23.0, 33.0]},
        "digital": {"x_range_mm": [42.0, 52.0], "y_range_mm": [15.0, 23.0]},
        "analog": {"x_range_mm": [42.0, 52.0], "y_range_mm": [33.0, 41.0]},
    }
    return {
        "board_name": "mixed_signal_ab",
        "pcb_text": pcb_text,
        "pro_dict": pro_dict,
        "rules": rules,
        "block_membership": block_membership,
        "block_regions": block_regions,
    }


def _place_flat_from_staged(staged_pcb_text, movable_refs):
    """Deterministic flat placer operating ONLY on the reference-free staged board (alphabetical grid)."""
    board = parse_kicad_pcb(staged_pcb_text)
    min_x, min_y, max_x, max_y = board.outline_bbox
    ordered = sorted(movable_refs)  # alphabetical refdes -> mixes C_*, L_*, R_*, U_* across blocks!
    cols = 4
    rows = max(1, int(math.ceil(len(ordered) / cols)))
    x_margin = 10.0
    y_margin = 6.0
    span_x = max(1.0, (max_x - min_x) - 2.0 * x_margin)
    span_y = max(1.0, (max_y - min_y) - 2.0 * y_margin)
    moves = []
    for idx, ref in enumerate(ordered):
        c = idx % cols
        r = idx // cols
        px = min_x + x_margin + (c / max(1, cols - 1)) * span_x
        py = min_y + y_margin + (r / max(1, rows - 1)) * span_y
        moves.append({"ref": ref, "x_mm": round(px, 4), "y_mm": round(py, 4), "angle_deg": 0.0})
    res = apply_placement_moves(staged_pcb_text, moves)
    if not res["ok"]:
        raise PlacementEvalError(f"flat placement failed: {res['reason']}")
    return res["pcb_text"]


def _place_block_guided_from_staged(staged_pcb_text, block_membership, block_regions):
    """Deterministic block-guided placer operating ONLY on staged board + schematic block regions."""
    by_block = defaultdict(list)
    for ref, bname in sorted(block_membership.items()):
        by_block[bname].append(ref)

    moves = []
    for bname, refs in sorted(by_block.items()):
        region = block_regions[bname]
        x0, x1 = float(region["x_range_mm"][0]), float(region["x_range_mm"][1])
        y0, y1 = float(region["y_range_mm"][0]), float(region["y_range_mm"][1])
        ordered = sorted(refs, key=_natural_ref_key)
        cols = 2
        rows = max(1, int(math.ceil(len(ordered) / cols)))
        for idx, ref in enumerate(ordered):
            c = idx % cols
            r = idx // cols
            px = x0 + (c / max(1, cols - 1)) * (x1 - x0) if cols > 1 else 0.5 * (x0 + x1)
            py = y0 + (r / max(1, rows - 1)) * (y1 - y0) if rows > 1 else 0.5 * (y0 + y1)
            moves.append({"ref": ref, "x_mm": round(px, 4), "y_mm": round(py, 4), "angle_deg": 0.0})
    res = apply_placement_moves(staged_pcb_text, moves)
    if not res["ok"]:
        raise PlacementEvalError(f"block-guided placement failed: {res['reason']}")
    return res["pcb_text"]


def run_block_vs_flat_eval(*, router=None, kicad_cli="kicad-cli", route_runner=None):
    """Run reference-free block-guided vs flat placement A/B under full routing and KiCad DRC."""
    brief = build_mixed_signal_brief()
    staged_pcb, stage_meta = build_reference_free_board(brief["pcb_text"])

    flat_pcb = _place_flat_from_staged(staged_pcb, stage_meta["movable_refs"])
    block_pcb = _place_block_guided_from_staged(staged_pcb, brief["block_membership"], brief["block_regions"])

    # Flat placement serves as the fixed-placement baseline control; block-guided is the placement alternative.
    flat_score = score_placement_candidate(
        "flat_placement",
        flat_pcb,
        label="Flat placement (reference-free control)",
        is_control=True,
        reference_pcb_text=flat_pcb,
        block_membership=brief["block_membership"],
        router=router,
        pro_dict=brief["pro_dict"],
        rules=brief["rules"],
        kicad_cli=kicad_cli,
        route_runner=route_runner,
    )
    block_score = score_placement_candidate(
        "block_guided_placement",
        block_pcb,
        label="Block-guided placement (reference-free)",
        is_control=False,
        reference_pcb_text=flat_pcb,
        block_membership=brief["block_membership"],
        router=router,
        pro_dict=brief["pro_dict"],
        rules=brief["rules"],
        kicad_cli=kicad_cli,
        route_runner=route_runner,
    )

    comparison = compare_placement_alternatives(
        [flat_score, block_score],
        control_id="flat_placement",
        title="Reference-Free Block-Guided vs Flat Mixed-Signal Placement A/B",
    )

    flat_sep = (flat_score.get("domain_separation") or {}).get("separation_score", 0.0)
    block_sep = (block_score.get("domain_separation") or {}).get("separation_score", 0.0)

    return {
        "schema_version": SCHEMA_VERSION,
        "experiment": "reference_free_block_vs_flat",
        "reference_free_staging": stage_meta,
        "flat": flat_score,
        "block_guided": block_score,
        "domain_separation_delta": round(block_sep - flat_sep, 4),
        "comparison": comparison,
        "markdown": format_comparison_markdown(comparison),
    }


# ---------------------------------------------------------------------------
# 3. Synthetic Proxy-vs-Actual Rank Inversion Fixture & Eval
# ---------------------------------------------------------------------------

def build_proxy_inversion_fixture():
    """Build two placements where `compact_crossed` has SHORTER HPWL than `spaced_uncrossed`,
    yet `spaced_uncrossed` achieves strictly better actual routing (fewer vias / 0 unrouted).

    Two 4-pin connectors (`J1` fixed on left, `J2` movable on right) connect 4 parallel bus nets
    `BUS0..BUS3` on a 1-layer board (`F.Cu` only):
      - `compact_crossed`: `J2` is closer (`x=18 mm`, shorter HPWL!), BUT rotated `180°` so pins
        are inverted (`BUS3..BUS0`), causing planar bus crossings -> `unrouted > 0` on 1-layer!
      - `spaced_uncrossed`: `J2` is farther (`x=28 mm`, STRICTLY LONGER HPWL!), at `0°` so pins
        align (`BUS0..BUS3`), routing 4/4 connections cleanly with 0 unrouted and 0 new DRC!
    """
    rules = {
        "clearance_mm": 0.25,
        "track_width_mm": 0.25,
        "min_track_width_mm": 0.2,
        "via_diameter_mm": 0.6,
        "via_drill_mm": 0.3,
        "min_copper_edge_mm": 0.5,
        "min_hole_to_hole_mm": 0.25,
    }

    j1 = {
        "ref": "J1", "fp_name": "Conn:Bus4", "x_mm": 6.0, "y_mm": 10.0, "locked": True,
        "pads": [
            ("1", "smd", "rect", 0.0, -2.4, 1.0, 1.0, None, "BUS0"),
            ("2", "smd", "rect", 0.0, -0.8, 1.0, 1.0, None, "BUS1"),
            ("3", "smd", "rect", 0.0, 0.8, 1.0, 1.0, None, "BUS2"),
            ("4", "smd", "rect", 0.0, 2.4, 1.0, 1.0, None, "BUS3"),
        ],
    }
    # Guard rails seal top/bottom on F.Cu closely above/below BUS0 and BUS3 so flipped pins
    # in compact_crossed MUST cross using vias to B.Cu instead of wrapping around on F.Cu.
    guard = {
        "ref": "G1", "fp_name": "Guard:Rails", "x_mm": 20.0, "y_mm": 10.0, "locked": True,
        "pads": [
            ("1", "smd", "rect", -16.0, -3.5, 0.8, 0.8, None, "GUARD_T"),
            ("2", "smd", "rect", 16.0, -3.5, 0.8, 0.8, None, "GUARD_T"),
            ("3", "smd", "rect", -16.0, 3.5, 0.8, 0.8, None, "GUARD_B"),
            ("4", "smd", "rect", 16.0, 3.5, 0.8, 0.8, None, "GUARD_B"),
        ],
    }
    guard_segs = [
        (4.0, 6.5, 36.0, 6.5, 0.4, "F.Cu", "GUARD_T"),
        (4.0, 13.5, 36.0, 13.5, 0.4, "F.Cu", "GUARD_B"),
        (4.0, 6.5, 4.0, 10.0, 0.4, "F.Cu", "GUARD_T"),   # blocks wrap around left of J1
        (36.0, 6.5, 36.0, 10.0, 0.4, "F.Cu", "GUARD_T"), # blocks wrap around right of J2
    ]

    j2_compact = {
        "ref": "J2", "fp_name": "Conn:Bus4", "x_mm": 16.0, "y_mm": 10.0, "angle_deg": 180.0, "locked": False,
        "pads": [
            ("1", "smd", "rect", 0.0, -2.4, 1.0, 1.0, None, "BUS0"),
            ("2", "smd", "rect", 0.0, -0.8, 1.0, 1.0, None, "BUS1"),
            ("3", "smd", "rect", 0.0, 0.8, 1.0, 1.0, None, "BUS2"),
            ("4", "smd", "rect", 0.0, 2.4, 1.0, 1.0, None, "BUS3"),
        ],
    }
    j2_spaced = {
        "ref": "J2", "fp_name": "Conn:Bus4", "x_mm": 28.0, "y_mm": 10.0, "angle_deg": 0.0, "locked": False,
        "pads": j2_compact["pads"],
    }

    compact_pcb = _make_kicad10_pcb(
        "proxy_inv_compact", 40.0, 20.0, [j1, guard, j2_compact], segments=guard_segs, layers=2, seed=61301
    )
    spaced_pcb = _make_kicad10_pcb(
        "proxy_inv_spaced", 40.0, 20.0, [j1, guard, j2_spaced], segments=guard_segs, layers=2, seed=61301
    )
    pro_dict = _make_kicad_pro("proxy_inversion", rules)
    return {
        "compact_crossed_pcb": compact_pcb,
        "spaced_uncrossed_pcb": spaced_pcb,
        "pro_dict": pro_dict,
        "rules": rules,
        "only_nets": ["BUS0", "BUS1", "BUS2", "BUS3"],
    }


def run_proxy_inversion_eval(*, router=None, kicad_cli="kicad-cli", route_runner=None):
    """Run the synthetic proxy-vs-actual rank-inversion experiment."""
    fix = build_proxy_inversion_fixture()
    compact = score_placement_candidate(
        "compact_crossed",
        fix["compact_crossed_pcb"],
        label="Compact crossed (shorter HPWL, control)",
        is_control=True,
        reference_pcb_text=fix["compact_crossed_pcb"],
        router=router,
        pro_dict=fix["pro_dict"],
        rules=fix["rules"],
        only_nets=fix["only_nets"],
        kicad_cli=kicad_cli,
        route_runner=route_runner,
    )
    spaced = score_placement_candidate(
        "spaced_uncrossed",
        fix["spaced_uncrossed_pcb"],
        label="Spaced uncrossed (longer HPWL, clean routing)",
        is_control=False,
        reference_pcb_text=fix["compact_crossed_pcb"],
        router=router,
        pro_dict=fix["pro_dict"],
        rules=fix["rules"],
        only_nets=fix["only_nets"],
        kicad_cli=kicad_cli,
        route_runner=route_runner,
    )
    comparison = compare_placement_alternatives(
        [compact, spaced],
        control_id="compact_crossed",
        title="Proxy-vs-Actual Rank Inversion Audit",
    )
    return {
        "schema_version": SCHEMA_VERSION,
        "experiment": "proxy_vs_actual_rank_inversion",
        "comparison": comparison,
        "markdown": format_comparison_markdown(comparison),
    }


# ---------------------------------------------------------------------------
# 4. Ordered Repeated-Channel Placement Macros & Wirelength Comparison (Item 195)
# ---------------------------------------------------------------------------

_RAIL_NET_TOKENS = frozenset({
    "GND", "AGND", "DGND", "PGND", "SGND", "VSS", "VCC", "VDD", "VLED",
    "VBUS", "VIN", "VOUT", "+3V3", "+5V", "+12V", "3V3", "5V", "12V",
    "SCL", "SDA", "RESET", "NRST", "RST", "CLK",
})


def _is_channel_rail_net(net_name):
    leaf = str(net_name or "").rsplit("/", 1)[-1].strip().upper()
    if not leaf:
        return True
    if leaf in _RAIL_NET_TOKENS or "GND" in leaf or "VSS" in leaf:
        return True
    return len(leaf) >= 2 and leaf[0] in ("+", "-") and leaf[1].isdigit()


def _ref_alpha_prefix(ref):
    m = re.match(r"([A-Za-z]+)", str(ref or ""))
    return m.group(1).upper() if m else ""


def _channel_box(fp, x, y, angle):
    """Return occupied sides and the bounds of the courtyard and copper at this pose."""
    layers = {fp.layer}
    xs, ys = [], []
    for layer, points in fp.courtyards.items():
        layers.add(layer)
        for point in points:
            dx, dy = kicad_rotate_point(*point, angle)
            xs.append(dx)
            ys.append(dy)
    for pad in fp.pads:
        layers.update(pad.layers)
        if pad.pad_type in ("thru_hole", "np_thru_hole"):
            layers.update(("F.Cu", "B.Cu"))
        dx, dy = kicad_rotate_point(pad.local_x_mm, pad.local_y_mm, angle)
        theta = math.radians(pad.pad_angle_deg + angle - fp.angle_deg)
        c, s = abs(math.cos(theta)), abs(math.sin(theta))
        margin = 0 if fp.courtyards else 0.2
        hx = (c * pad.size_x_mm + s * pad.size_y_mm) / 2 + margin
        hy = (s * pad.size_x_mm + c * pad.size_y_mm) / 2 + margin
        xs.extend((dx - hx, dx + hx))
        ys.extend((dy - hy, dy + hy))
    if not xs:
        xs = ys = [-0.5, 0.5]
    else:
        xs.append(0.0)
        ys.append(0.0)
    return layers, (x + min(xs), y + min(ys), x + max(xs), y + max(ys))


def _channel_overlap(a, b):
    sa, (ax, ay, bx, by) = a
    sb, (cx, cy, dx, dy) = b
    return (not sa.isdisjoint(sb) and min(bx, dx) - max(ax, cx) > 1e-4
            and min(by, dy) - max(ay, cy) > 1e-4)


def _channel_inside(box, edges):
    """Check the center by parity. Reject edges that enter the box, including cutouts."""
    x0, y0, x1, y1 = box
    x, y = (x0 + x1) / 2, (y0 + y1) / 2
    inside = False
    for (ax, ay), (bx, by) in edges:
        dx, dy = bx - ax, by - ay
        if (ay > y) != (by > y) and x < ax + dx * (y - ay) / dy:
            inside = not inside
        if (max(ax, bx) <= x0 or min(ax, bx) >= x1 or
                max(ay, by) <= y0 or min(ay, by) >= y1):
            continue
        # The only remaining separating axis is normal to the edge.
        if abs(dx * (y - ay) - dy * (x - ax)) < abs(dx) * (y1 - y) + abs(dy) * (x1 - x):
            return False
    return inside


def _legal_channel_moves(board, moves, mode, members, movable_refs):
    """Try the target first, then scan for space. Move hard slots as one rigid group."""
    fixed = [_channel_box(fp, fp.x_mm, fp.y_mm, fp.angle_deg)
             for fp in board.footprints if fp.locked]
    x0, y0, x1, y1 = board.outline_bbox
    targets = {mv["ref"]: mv for mv in moves}
    if len(targets) != len(moves) or not targets.keys() <= set(movable_refs):
        raise PlacementEvalError("channel array has a locked, unknown or duplicate member")
    for ref in movable_refs:
        targets.setdefault(ref, {"ref": ref, "x_mm": (x0 + x1) / 2, "y_mm": (y0 + y1) / 2,
                                 "angle_deg": 0.0})
    rigid = [mv for ref, mv in targets.items() if mode == "hard" and ref in members]
    groups = [rigid] if rigid else []
    groups.extend([mv] for ref, mv in targets.items() if not rigid or ref not in members)
    for group in groups:
        boxes = [_channel_box(board.footprints_by_ref[mv["ref"]], mv["x_mm"], mv["y_mm"],
                              mv["angle_deg"]) for mv in group]
        if any(_channel_overlap(a, b) for i, a in enumerate(boxes) for b in boxes[:i]):
            raise PlacementEvalError("hard channel slots overlap. Increase the pitch or role offset.")

        def offsets():
            yield 0.0, 0.0
            left = math.ceil(2 * (x0 - min(b[0] for _, b in boxes)))
            right = math.floor(2 * (x1 - max(b[2] for _, b in boxes)))
            top = math.ceil(2 * (y0 - min(b[1] for _, b in boxes)))
            bottom = math.floor(2 * (y1 - max(b[3] for _, b in boxes)))
            columns = sorted(range(left, right + 1), key=abs)
            for row in sorted(range(top, bottom + 1), key=abs):
                for col in columns:
                    if row or col:
                        yield col / 2, row / 2

        for dx, dy in offsets():
            shifted = [(layers, (a + dx, b + dy, c + dx, d + dy))
                       for layers, (a, b, c, d) in boxes]
            if all(_channel_inside(box, board.outline_edges)
                   and not any(_channel_overlap((layers, box), other) for other in fixed)
                   for layers, box in shifted):
                fixed.extend(shifted)
                for mv in group:
                    mv["x_mm"] += dx
                    mv["y_mm"] += dy
                break
        else:
            raise PlacementEvalError(f"No legal {mode} position for {group[0]['ref']}")
    return list(targets.values())


def build_channel_array_fixture(
    *,
    num_channels=16,
    layout="row",
    columns=4,
    pitch_x_mm=3.2,
    pitch_y_mm=6.0,
    rotation_deg=90.0,
    resistor_offset_y_mm=-4.5,
):
    """Build a clean-room N-channel expander + series resistor + LED fixture (Plan item 195)."""
    n_ch = max(2, int(num_channels))
    rules = dict(DEFAULT_RULES)

    # Locked control/power header on left board edge.
    j1 = {
        "ref": "J1", "fp_name": "Conn:Hdr4", "x_mm": 5.0, "y_mm": 18.0, "locked": True,
        "pads": [
            ("1", "thru_hole", "circle", 0.0, -3.81, 1.5, 1.5, 0.8, "VCC"),
            ("2", "thru_hole", "circle", 0.0, -1.27, 1.5, 1.5, 0.8, "GND"),
            ("3", "thru_hole", "circle", 0.0, 1.27, 1.5, 1.5, 0.8, "SCL"),
            ("4", "thru_hole", "circle", 0.0, 3.81, 1.5, 1.5, 0.8, "SDA"),
        ],
    }

    # 16-channel I/O expander with dual-row pins (channels 0..half-1 on top, half..N-1 on bottom).
    half = (n_ch + 1) // 2
    u1_pads = []
    for k in range(n_ch):
        if k < half:
            px = (k - 0.5 * (half - 1)) * 1.27
            py = -3.0
        else:
            px = ((k - half) - 0.5 * (n_ch - half - 1)) * 1.27
            py = 3.0
        u1_pads.append((str(k + 1), "smd", "rect", round(px, 4), round(py, 4), 0.7, 1.0, None, f"CH{k}"))
    u1_pads.extend([
        (str(n_ch + 1), "smd", "rect", -6.5, -1.5, 0.8, 0.8, None, "VCC"),
        (str(n_ch + 2), "smd", "rect", -6.5, -0.5, 0.8, 0.8, None, "GND"),
        (str(n_ch + 3), "smd", "rect", -6.5, 0.5, 0.8, 0.8, None, "SCL"),
        (str(n_ch + 4), "smd", "rect", -6.5, 1.5, 0.8, 0.8, None, "SDA"),
    ])
    u1 = {
        "ref": "U1", "fp_name": "IC:Expander20", "x_mm": 34.0, "y_mm": 12.0, "locked": False,
        "pads": u1_pads,
    }

    footprints = [j1, u1]
    for k in range(n_ch):
        # Deliberately unsorted initial positions (stripped by reference-free staging).
        footprints.append({
            "ref": f"R{k + 1}",
            "fp_name": "Resistor_SMD:R_0603_1608Metric",
            "x_mm": 12.0 + (k % 8) * 4.0,
            "y_mm": 20.0 + (k // 8) * 3.0,
            "angle_deg": 0.0,
            "locked": False,
            "pads": [
                ("1", "smd", "rect", -0.75, 0.0, 0.7, 0.7, None, f"CH{k}"),
                ("2", "smd", "rect", 0.75, 0.0, 0.7, 0.7, None, f"LED_A{k}"),
            ],
        })
        footprints.append({
            "ref": f"D{k + 1}",
            "fp_name": "LED_SMD:LED_0603_1608Metric",
            "x_mm": 12.0 + (k % 8) * 4.0,
            "y_mm": 28.0 + (k // 8) * 3.0,
            "angle_deg": 0.0,
            "locked": False,
            "pads": [
                ("1", "smd", "rect", -0.75, 0.0, 0.7, 0.7, None, f"LED_A{k}"),
                ("2", "smd", "rect", 0.75, 0.0, 0.7, 0.7, None, "GND"),
            ],
        })

    board_w = max(68.0, 18.0 + n_ch * float(pitch_x_mm))
    board_h = 38.0 if layout == "row" else max(46.0, 20.0 + ((n_ch + max(1, columns) - 1) // max(1, columns)) * float(pitch_y_mm))
    pcb_text = _make_kicad10_pcb(
        f"channel_array_{n_ch}ch",
        board_w,
        board_h,
        footprints,
        layers=2,
        seed=19501 + n_ch,
    )
    pro_dict = _make_kicad_pro(f"channel_array_{n_ch}ch", rules)
    return {
        "board_name": f"channel_array_{n_ch}ch",
        "num_channels": n_ch,
        "layout": layout,
        "columns": n_ch if layout == "row" else int(columns),
        "pitch_x_mm": float(pitch_x_mm),
        "pitch_y_mm": 0.0 if layout == "row" else float(pitch_y_mm),
        "rotation_deg": float(rotation_deg),
        "resistor_offset_y_mm": float(resistor_offset_y_mm),
        "pcb_text": pcb_text,
        "pro_dict": pro_dict,
        "rules": rules,
    }


def discover_channel_arrays_from_pcb(
    pcb_text,
    *,
    min_channels=2,
    anchor_ref=None,
    layout="row",
    columns=0,
    rotation_deg=90.0,
    pitch_x_mm=3.2,
    pitch_y_mm=6.0,
    resistor_offset_y_mm=-4.5,
):
    """Deterministically discover isomorphic repeated-channel slices from a `.kicad_pcb`."""
    board = parse_kicad_pcb(pcb_text)
    fps = sorted(board.footprints, key=lambda fp: _natural_ref_key(fp.ref))
    min_ch = max(2, int(min_channels))
    if len(fps) < min_ch:
        return []

    net_parts = defaultdict(set)
    net_endpoints = defaultdict(list)
    for fp in fps:
        for pad in sorted(fp.pads, key=lambda p: (_natural_ref_key(p.pad_number), p.net)):
            if not pad.net:
                continue
            net_parts[pad.net].add(fp.ref)
            net_endpoints[pad.net].append((fp.ref, pad.pad_number))

    high_fanout = max(4, min_ch)
    rails = {
        net for net, refs in net_parts.items()
        if _is_channel_rail_net(net) or len(refs) >= high_fanout
    }

    part_sig_nets = {}
    for fp in fps:
        seen = set()
        edges = []
        for pad in sorted(fp.pads, key=lambda p: (_natural_ref_key(p.pad_number), p.net)):
            if not pad.net or pad.net in rails or pad.net in seen:
                continue
            seen.add(pad.net)
            edges.append((pad.pad_number, pad.net))
        part_sig_nets[fp.ref] = edges

    fp_by_ref = {fp.ref: fp for fp in fps}
    anchors = set()
    for fp in fps:
        if anchor_ref:
            if fp.ref == anchor_ref:
                anchors.add(fp.ref)
            continue
        if len(part_sig_nets[fp.ref]) >= max(3, min_ch) or (fp.locked and len(part_sig_nets[fp.ref]) >= min_ch):
            anchors.add(fp.ref)

    def _type_desc(ref):
        fp = fp_by_ref[ref]
        r_nets = sorted(p.net for p in fp.pads if p.net and p.net in rails)
        return f"{_ref_alpha_prefix(ref)}|{fp.footprint_name}|{len(fp.pads)}|{','.join(r_nets)}"

    candidates = []
    seen_sets = set()
    for a_ref in sorted(anchors, key=_natural_ref_key):
        for a_pin, net in part_sig_nets[a_ref]:
            pts = net_parts[net]
            if len(pts) < 2 or len(pts) > 3:
                continue
            seeds = [r for r in sorted(pts, key=_natural_ref_key) if r != a_ref and r not in anchors and not fp_by_ref[r].locked]
            if len(seeds) != 1:
                continue
            depth = {seeds[0]: 0}
            queue = [seeds[0]]
            aborted = False
            while queue:
                u = queue.pop(0)
                for _, unet in part_sig_nets[u]:
                    upts = net_parts[unet]
                    if len(upts) > 3:
                        continue
                    for v in sorted(upts, key=_natural_ref_key):
                        if v == u or v in anchors or fp_by_ref[v].locked:
                            continue
                        if v not in depth:
                            if len(depth) >= 6:
                                aborted = True
                                break
                            depth[v] = depth[u] + 1
                            queue.append(v)
                    if aborted:
                        break
                if aborted:
                    break
            if aborted or not depth:
                continue
            key_set = tuple(sorted(depth.keys(), key=_natural_ref_key))
            if key_set in seen_sets:
                continue
            seen_sets.add(key_set)
            ordered = sorted(
                depth.keys(),
                key=lambda r: (-depth[r], _type_desc(r), _natural_ref_key(r)),
            )
            role_of = {r: idx for idx, r in enumerate(ordered)}
            edges = []
            for r_idx, u in enumerate(ordered):
                for upin, unet in part_sig_nets[u]:
                    for ep_ref, ep_pin in net_endpoints[unet]:
                        if ep_ref in role_of and role_of[ep_ref] > r_idx:
                            edges.append((r_idx, upin, role_of[ep_ref], ep_pin))
            edges.sort()
            sig_parts = [f"N={len(ordered)}"]
            for idx, r in enumerate(ordered):
                sig_parts.append(f"V{idx}={_type_desc(r)}@d{depth[r]}")
            for e in edges:
                sig_parts.append(f"E:{e[0]}.{e[1]}-{e[2]}.{e[3]}")
            candidates.append({
                "signature": ";".join(sig_parts),
                "anchor_ref": a_ref,
                "anchor_pin": a_pin,
                "refs": ordered,
            })

    by_sig = defaultdict(list)
    for c in candidates:
        by_sig[c["signature"]].append(c)

    arrays = []
    used = set()
    sig_order = sorted(
        by_sig.keys(),
        key=lambda s: (-len(by_sig[s]), -len(by_sig[s][0]["refs"]), s),
    )
    for idx, sig in enumerate(sig_order):
        grp = sorted(
            by_sig[sig],
            key=lambda c: (_natural_ref_key(c["anchor_ref"]), _natural_ref_key(c["anchor_pin"]), _natural_ref_key(c["refs"][0])),
        )
        disjoint = []
        for c in grp:
            if any(r in used for r in c["refs"]):
                continue
            disjoint.append(c)
            used.update(c["refs"])
        if len(disjoint) < min_ch:
            for c in disjoint:
                used.difference_update(c["refs"])
            continue
        n_roles = len(disjoint[0]["refs"])
        roles = []
        for r_idx in range(n_roles):
            pre = _ref_alpha_prefix(disjoint[0]["refs"][r_idx]).lower() or f"member_{r_idx}"
            roles.append({
                "role": pre,
                "offset_mm": [0.0, round(r_idx * float(resistor_offset_y_mm), 4)],
                "rotation_deg": _norm_angle(rotation_deg),
            })
        n_ch = len(disjoint)
        eff_cols = n_ch if layout == "row" else (int(columns) if int(columns) > 0 else max(1, int(math.ceil(math.sqrt(n_ch)))))
        arrays.append({
            "name": f"channel_array_{idx}",
            "layout": layout,
            "columns": eff_cols,
            "pitch_x_mm": float(pitch_x_mm),
            "pitch_y_mm": 0.0 if layout == "row" else float(pitch_y_mm),
            "roles": roles,
            "slices": [
                {
                    "channel": k,
                    "refs": list(c["refs"]),
                    "anchor_ref": c["anchor_ref"],
                    "anchor_pin": c["anchor_pin"],
                }
                for k, c in enumerate(disjoint)
            ],
        })
    return arrays


def measure_channel_array_alignment(pcb_text, array_spec):
    """Measure collinearity, uniform rotation, fixed intra-channel offset, and courtyard overlaps."""
    board = parse_kicad_pcb(pcb_text)
    roles = array_spec["roles"]
    slices = array_spec["slices"]
    layout = array_spec.get("layout", "row")
    cols = int(array_spec.get("columns") or len(slices))
    pitch_x = float(array_spec["pitch_x_mm"])
    pitch_y = 0.0 if layout == "row" else float(array_spec.get("pitch_y_mm", 0.0))

    collinear_ok = (layout == "row")
    uniform_rot_ok = True
    fixed_offset_ok = True
    pitch_exact_ok = True
    max_slot_err = 0.0

    origin_x = None
    origin_y = None
    if slices and roles:
        fp0 = board.footprints_by_ref.get(slices[0]["refs"][0])
        if fp0 is not None:
            origin_x = fp0.x_mm - float(roles[0]["offset_mm"][0])
            origin_y = fp0.y_mm - float(roles[0]["offset_mm"][1])

    for r_idx, role in enumerate(roles):
        y_ref = None
        target_rot = _norm_angle(role["rotation_deg"])
        for k, sl in enumerate(slices):
            fp = board.footprints_by_ref.get(sl["refs"][r_idx])
            if fp is None:
                continue
            if abs((fp.angle_deg - target_rot + 180.0) % 360.0 - 180.0) > 1e-4:
                uniform_rot_ok = False
            if layout == "row":
                if y_ref is None:
                    y_ref = fp.y_mm
                elif abs(fp.y_mm - y_ref) > 1e-3:
                    collinear_ok = False
            if origin_x is not None and origin_y is not None:
                col = k % cols
                row = k // cols
                ex = origin_x + col * pitch_x + float(role["offset_mm"][0])
                ey = origin_y + row * pitch_y + float(role["offset_mm"][1])
                err = math.hypot(fp.x_mm - ex, fp.y_mm - ey)
                max_slot_err = max(max_slot_err, err)
                if err > 1e-3:
                    pitch_exact_ok = False

    for sl in slices:
        fp0 = board.footprints_by_ref.get(sl["refs"][0])
        if fp0 is None:
            continue
        off0 = roles[0]["offset_mm"]
        for r_idx in range(1, len(roles)):
            fpr = board.footprints_by_ref.get(sl["refs"][r_idx])
            if fpr is None:
                continue
            actual = (fpr.x_mm - fp0.x_mm, fpr.y_mm - fp0.y_mm)
            expected = (float(roles[r_idx]["offset_mm"][0]) - float(off0[0]),
                        float(roles[r_idx]["offset_mm"][1]) - float(off0[1]))
            if math.hypot(actual[0] - expected[0], actual[1] - expected[1]) > 1e-3:
                fixed_offset_ok = False

    boxes = [_channel_box(fp, fp.x_mm, fp.y_mm, fp.angle_deg) for fp in board.footprints]
    overlaps = sum(_channel_overlap(a, b) for i, a in enumerate(boxes) for b in boxes[:i])

    return {
        "layout": layout,
        "channel_count": len(slices),
        "collinear_y_ok": bool(collinear_ok),
        "uniform_rotation_ok": bool(uniform_rot_ok),
        "fixed_offset_ok": bool(fixed_offset_ok),
        "pitch_exact_ok": bool(pitch_exact_ok),
        "max_slot_error_mm": round(max_slot_err, 4),
        "courtyard_overlaps": overlaps,
    }


def place_channel_array_modes(
    pcb_text,
    *,
    array_spec=None,
    modes=("free", "soft", "hard"),
    origin_mm=None,
):
    """Generate reference-free legal placements for `free`, `soft`, and `hard` channel-array modes."""
    staged_pcb, stage_meta = build_reference_free_board(pcb_text)
    if array_spec is None:
        discovered = discover_channel_arrays_from_pcb(staged_pcb)
        if not discovered:
            raise PlacementEvalError("no repeated channel array discovered on board")
        array_spec = discovered[0]

    board = parse_kicad_pcb(staged_pcb)
    min_x, min_y, max_x, max_y = board.outline_bbox
    slices = array_spec["slices"]
    roles = array_spec["roles"]
    n_ch = len(slices)
    layout = array_spec.get("layout", "row")
    cols = int(array_spec.get("columns") or n_ch)
    pitch_x = float(array_spec["pitch_x_mm"])
    pitch_y = 0.0 if layout == "row" else float(array_spec.get("pitch_y_mm", 6.0))

    anchor_ref = slices[0].get("anchor_ref") or ""
    span_x = (cols - 1) * pitch_x
    min_role_y = min(float(r["offset_mm"][1]) for r in roles) if roles else 0.0
    if origin_mm is not None:
        ox, oy = float(origin_mm[0]), float(origin_mm[1])
    else:
        ox = round(max(min_x + 11.0, 0.5 * (min_x + max_x) - 0.5 * span_x), 4)
        oy = round(max_y - 6.0, 4) if layout == "row" else round(min_y + 20.0, 4)

    u_x = round(ox + 0.5 * span_x, 4)
    u_y = round(min(oy + min_role_y - 6.5, min_y + 11.0), 4)
    if u_y < min_y + 5.5:
        u_y = round(min_y + 5.5, 4)

    members = {ref for sl in slices for ref in sl["refs"]}
    mode_pcbs = {}
    alignment = {}

    for mode in modes:
        moves = []
        if anchor_ref and anchor_ref in board.footprints_by_ref and not board.footprints_by_ref[anchor_ref].locked:
            moves.append({"ref": anchor_ref, "x_mm": u_x, "y_mm": u_y, "angle_deg": 0.0})

        if mode == "hard":
            for k, sl in enumerate(slices):
                col = k % cols
                row = k // cols
                for r_idx, role in enumerate(roles):
                    px = round(ox + col * pitch_x + float(role["offset_mm"][0]), 4)
                    py = round(oy + row * pitch_y + float(role["offset_mm"][1]), 4)
                    moves.append({
                        "ref": sl["refs"][r_idx],
                        "x_mm": px,
                        "y_mm": py,
                        "angle_deg": float(role["rotation_deg"]),
                    })
        elif mode == "soft":
            # Soft ordering pulls outer channels moderately inward toward U1 while preserving order.
            for k, sl in enumerate(slices):
                col = k % cols
                row = k // cols
                t = (col - 0.5 * (cols - 1)) / max(1.0, 0.5 * (cols - 1))
                pull_y = -0.5 * abs(t) * 2.0
                for r_idx, role in enumerate(roles):
                    px = round(ox + col * pitch_x + float(role["offset_mm"][0]), 4)
                    py = round(oy + row * pitch_y + float(role["offset_mm"][1]) + pull_y, 4)
                    moves.append({
                        "ref": sl["refs"][r_idx],
                        "x_mm": px,
                        "y_mm": py,
                        "angle_deg": float(role["rotation_deg"]),
                    })
        elif mode == "free":
            # Unconstrained wirelength placement places halves directly above and below U1.
            half = (n_ch + 1) // 2
            compact_pitch = max(2.6, min(pitch_x, 2.8))
            for k, sl in enumerate(slices):
                is_top = k < half
                idx_in_half = k if is_top else (k - half)
                half_len = half if is_top else (n_ch - half)
                px = round(u_x + (idx_in_half - 0.5 * (half_len - 1)) * compact_pitch, 4)
                # Keep the resistor nearest the anchor. Give each extra role its own row.
                for r_idx, ref in enumerate(sl["refs"]):
                    rank = 1 - r_idx if r_idx < 2 else r_idx
                    py = round(u_y + (-1 if is_top else 1) * (5.5 + 3.5 * rank), 4)
                    moves.append({
                        "ref": ref,
                        "x_mm": px,
                        "y_mm": py,
                        "angle_deg": 90.0 if is_top else 270.0,
                    })
        else:
            raise PlacementEvalError(f"unsupported channel-array mode: {mode}")

        moves = _legal_channel_moves(board, moves, mode, members, stage_meta["movable_refs"])
        applied = apply_placement_moves(staged_pcb, moves)
        if not applied["ok"]:
            raise PlacementEvalError(f"channel-array '{mode}' placement failed: {applied['reason']}")
        mode_pcbs[mode] = applied["pcb_text"]
        alignment[mode] = measure_channel_array_alignment(applied["pcb_text"], array_spec)

    return {
        "array_spec": array_spec,
        "staged_meta": stage_meta,
        "mode_pcbs": mode_pcbs,
        "alignment": alignment,
    }


def compare_channel_array_modes(
    candidates_by_mode,
    *,
    alignment_by_mode=None,
    title="Ordered Repeated-Channel Placement Comparison (free vs soft vs hard)",
):
    """Compare `free`, `soft`, and `hard` mode scores with explicit wirelength and via deltas."""
    for req in ("free", "soft", "hard"):
        if req not in candidates_by_mode:
            raise PlacementEvalError(f"missing required channel-array mode '{req}'")

    ordered = [candidates_by_mode["free"], candidates_by_mode["soft"], candidates_by_mode["hard"]]
    comparison = compare_placement_alternatives(
        ordered,
        control_id=candidates_by_mode["free"]["candidate_id"],
        title=title,
    )

    free_c = candidates_by_mode["free"]
    base_hpwl = float(free_c["proxy_hpwl_mm"])
    base_wl = float(free_c["total_wirelength_mm"])
    base_vias = int(free_c["vias"])

    mode_deltas = {}
    for mode in ("free", "soft", "hard"):
        c = candidates_by_mode[mode]
        d_hpwl = round(float(c["proxy_hpwl_mm"]) - base_hpwl, 4)
        d_hpwl_pct = round(100.0 * d_hpwl / base_hpwl, 2) if base_hpwl > 1e-9 else 0.0
        d_wl = round(float(c["total_wirelength_mm"]) - base_wl, 4)
        d_wl_pct = round(100.0 * d_wl / base_wl, 2) if base_wl > 1e-9 else 0.0
        d_vias = int(c["vias"]) - base_vias
        mode_deltas[mode] = {
            "mode": mode,
            "accepted": bool(c["accepted"]),
            "proxy_hpwl_mm": round(float(c["proxy_hpwl_mm"]), 4),
            "hpwl_delta_vs_free_mm": d_hpwl,
            "hpwl_delta_vs_free_pct": d_hpwl_pct,
            "total_wirelength_mm": round(float(c["total_wirelength_mm"]), 4),
            "routed_wirelength_delta_vs_free_mm": d_wl,
            "routed_wirelength_delta_vs_free_pct": d_wl_pct,
            "vias": int(c["vias"]),
            "routed_vias_delta_vs_free": d_vias,
            "unrouted": int(c["unrouted"]),
            "kicad_drc_new": int(c["kicad_drc_new"]),
            "alignment": (alignment_by_mode or {}).get(mode),
        }

    return {
        "schema_version": SCHEMA_VERSION,
        "title": title,
        "mode_deltas_vs_free": mode_deltas,
        "comparison": comparison,
    }


def run_channel_array_eval(
    *,
    pcb_text=None,
    array_spec=None,
    router=None,
    kicad_cli="kicad-cli",
    route_runner=None,
    num_channels=16,
    layout="row",
    columns=4,
):
    """Run end-to-end `free`, `soft`, and `hard` repeated-channel placement comparison."""
    if pcb_text is None:
        fix = build_channel_array_fixture(
            num_channels=num_channels,
            layout=layout,
            columns=columns,
        )
        pcb_text = fix["pcb_text"]
        pro_dict = fix["pro_dict"]
        rules = fix["rules"]
    else:
        pro_dict = None
        rules = dict(DEFAULT_RULES)

    placed = place_channel_array_modes(pcb_text, array_spec=array_spec)
    free_pcb = placed["mode_pcbs"]["free"]

    candidates_by_mode = {}
    for mode in ("free", "soft", "hard"):
        candidates_by_mode[mode] = score_placement_candidate(
            f"channel_array_{mode}",
            placed["mode_pcbs"][mode],
            label=f"Channel array ({mode})",
            is_control=(mode == "free"),
            reference_pcb_text=free_pcb,
            router=router,
            pro_dict=pro_dict,
            rules=rules,
            kicad_cli=kicad_cli,
            route_runner=route_runner,
        )

    summary = compare_channel_array_modes(
        candidates_by_mode,
        alignment_by_mode=placed["alignment"],
    )
    return {
        "schema_version": SCHEMA_VERSION,
        "experiment": "channel_array_modes",
        "array_spec": placed["array_spec"],
        "mode_deltas_vs_free": summary["mode_deltas_vs_free"],
        "comparison": summary["comparison"],
        "markdown": format_comparison_markdown(summary["comparison"]),
    }


# ---------------------------------------------------------------------------
# Command-line interface
# ---------------------------------------------------------------------------

def _trial_counts(dsn_path, router, rules, pitch, passes, budget):
    cmd = [router, "--input", dsn_path, "--placement-trial", str(budget),
           "--grid-um", str(pitch), "--max-iterations", str(passes), *_placement_clearances(rules)]
    proc = rt.run_hidden(cmd, capture_output=True, text=True, timeout=180, check=False)
    if proc.returncode:
        raise PlacementEvalError(f"Routing trial failed. {_sanitize_text(proc.stderr[-400:])}")
    counts = json.loads(proc.stdout)
    for key in ("passes", "failed_connections", "contested_cells", "expansions"):
        if type(counts.get(key)) is not int or counts[key] < 0:
            raise PlacementEvalError(f"Invalid trial count for {key}.")
    if counts["passes"] > passes or counts.get("budget_reached") is not (counts["expansions"] >= budget):
        raise PlacementEvalError("The trial result does not agree with the limits.")
    return counts


def _trial_placements(pcb_text, alternatives):
    """Apply each set of moves to the same board. Reject ambiguous part identities."""
    source = parse_kicad_pcb(pcb_text)
    if len(source.footprints) != len(source.footprints_by_ref):
        raise PlacementEvalError("Use a different reference for each part.")
    if "input" in alternatives or any(not isinstance(k, str) or not k for k in alternatives):
        raise PlacementEvalError("Use a nonempty candidate ID. The ID input is reserved.")
    frozen, rejected = {"input": pcb_text}, {}
    for cid, moves in sorted(alternatives.items()):
        refs = {m["ref"] for m in moves}
        if len(refs) != len(moves) or not refs <= source.footprints_by_ref.keys():
            raise PlacementEvalError(f"Unknown or repeated reference in {cid}.")
        for ref in refs:
            fp = source.footprints_by_ref[ref]
            if fp.locked or len(fp.pads) != 2 or any(p.pad_type == "np_thru_hole" for p in fp.pads):
                raise PlacementEvalError(f"Only unlocked parts with two pads can move. Check {ref}.")
        for move in moves:
            if not move.keys() <= {"ref", "x_mm", "y_mm", "angle_deg", "delta_angle_deg"} or any(
                    not math.isfinite(float(value)) for key, value in move.items() if key != "ref"):
                raise PlacementEvalError(f"Invalid move in {cid}.")
        text = apply_placement_moves(pcb_text, moves)["pcb_text"]
        board = parse_kicad_pcb(text)
        boxes = {fp.ref: _channel_box(fp, fp.x_mm, fp.y_mm, fp.angle_deg) for fp in board.footprints}
        if any(not _channel_inside(boxes[r][1], board.outline_edges)
               or any(_channel_overlap(boxes[r], box) for part, box in boxes.items() if part != r)
               for r in sorted(refs)):
            rejected[cid] = "The part is outside the outline or overlaps another part."
        else:
            frozen[cid] = text
    return frozen, rejected


def _trial_distances(text, pin_rules):
    distances = critical_pin_distances_mm(parse_kicad_pcb(text), pin_rules)
    excess = sum(max(0.0, d - rule["soft_mm"]) for d, rule in zip(distances, pin_rules))
    legal = all(d <= rule.get("hard_mm", math.inf) for d, rule in zip(distances, pin_rules))
    return distances, round(excess, 6), legal


def _trial_ranks(rows, pitch):
    """Charge the input route once, even when it is outside the first two."""
    def prediction(cid):
        row = rows[cid]
        if pitch == "placement":
            return row["proxy_hpwl_mm"], row["proxy_congestion"], cid
        trial = row[pitch]
        return (trial["failed_connections"], trial["contested_cells"], row["excess_soft_mm"], cid)

    def quality(cid):
        return actual_routing_rank_key(rows[cid])

    def best(ids):
        valid = sorted(cid for cid in ids if rows[cid]["verified"])
        winner = max(valid, key=quality, default=None)
        if winner is not None and rows["input"]["verified"] and quality(winner) == quality("input"):
            return "input"
        return winner

    ranking = sorted(rows, key=prediction)
    predictions = ranking[:2]
    shortlist = sorted(set(predictions + ["input"]))
    reference = best(rows)
    winner = best(shortlist)
    trial_work = 0 if pitch == "placement" else sum(r[pitch]["expansions"] for r in rows.values())
    total = trial_work + sum(rows[c]["expansions"] for c in shortlist)
    exhaustive = sum(r["expansions"] for r in rows.values())
    within_budget = pitch == "placement" or all(not r[pitch]["budget_reached"] for r in rows.values())
    accept = (within_budget and winner is not None and quality(winner) == quality(reference)
              and total < exhaustive)
    return {"rank": ranking, "top_two": predictions, "reference": reference,
            "missed_winner": reference is not None and reference not in predictions,
            "shortlist_winner": winner,
            "trial_expansions": trial_work, "total_expansions": total,
            "saved_expansions": exhaustive - total, "within_budget": within_budget,
            "accepted": accept, "selected": winner if accept and quality(winner) > quality("input") else "input"}


def evaluate_placement_trials(pcb_text, alternatives, *, router, pin_rules=(), rules=None, pro_dict=None,
                              kicad_cli="kicad-cli", workers=1, normal_um=100, coarse_um=250,
                              passes=2, budget=250000):
    """Compare two trial pitches with independent full routes. Return a report only."""
    limits = (workers, normal_um, coarse_um, passes, budget)
    if any(type(n) is not int or n <= 0 for n in limits) or coarse_um <= normal_um:
        raise PlacementEvalError("Use positive integer limits and a larger pitch for the coarse grid.")
    for rule in pin_rules:
        soft = rule["soft_mm"]
        hard = rule.get("hard_mm", soft)
        if not (math.isfinite(soft) and math.isfinite(hard) and 0 <= soft <= hard):
            raise PlacementEvalError("Check the soft and hard pin distances.")
    rules = {**DEFAULT_RULES, **(rules or {})}
    bare, _, _ = strip_copper_from_pcb(pcb_text, strip_filled_polygons=True)
    frozen, rejected = _trial_placements(bare, alternatives)
    pitches = {"coarse": coarse_um, "normal": normal_um}

    def evaluate(cid):
        text = frozen[cid]
        distances, excess, legal = _trial_distances(text, pin_rules)
        if not legal and cid != "input":
            return "A pin distance exceeds its hard limit."
        has_zones = bool(parse_kicad_pcb(text).zones)
        proxy = compute_placement_proxies(text)
        row = {"proxy_hpwl_mm": proxy["proxy_hpwl_mm"], "proxy_congestion": proxy["proxy_congestion"],
               "excess_soft_mm": excess, "placement_sha256": hashlib.sha256(text.encode()).hexdigest()}
        with tempfile.TemporaryDirectory(prefix="hr_trial_") as tmp:
            if cid != "input":
                pcb_path = os.path.join(tmp, "board.kicad_pcb")
                with open(pcb_path, "w", encoding="utf-8") as f:
                    f.write(text)
                if pro_dict is not None:
                    with open(os.path.join(tmp, "board.kicad_pro"), "w", encoding="utf-8") as f:
                        json.dump(pro_dict, f)
                if run_kicad_drc(pcb_path, kicad_cli=kicad_cli, refill=has_zones)["violation_count"]:
                    return "KiCad found a rule violation before routing."
            path = os.path.join(tmp, "board.dsn")
            with open(path, "w", encoding="utf-8") as f:
                f.write(export_kicad_pcb_to_dsn(text, rules=rules))
            for name, pitch in pitches.items():
                row[name] = _trial_counts(path, router, rules, pitch, passes, budget)

        # Start again from the frozen placement. KiCad fills the zones for the final DRC.
        full = route_and_verify_pcb(text, router=router, rules=rules, pro_dict=pro_dict, kicad_cli=kicad_cli,
                                    router_args=("--grid-um", str(normal_um), "--threads", "1"))
        routed = full["routed_pcb_text"]
        actual, _, pins_ok = _trial_distances(routed, pin_rules)
        report = full["route_report"]
        row.update({key: full[key] for key in ("unrouted", "vias", "total_wirelength_mm", "expansions",
                                              "kicad_drc_total", "kicad_drc_new", "kicad_unconnected")})
        row["pin_distances_mm"] = actual
        row["pins_ok"] = legal and pins_ok and actual == distances
        row["copper_ok"] = (report["grid_um"] == normal_um and not report["verifier_violations"]
                            and not report["existing_violations"]
                            and not report["stopped_early"] and not report["connections_off_board"]
                            and not full["kicad_drc_total"] and not full["kicad_drc_baseline"])
        # Track groups do not include fills. Require complete KiCad connectivity
        # on boards with zones so that a different open group cannot replace one.
        row["pours_ok"] = not has_zones or full["kicad_unconnected"] == 0
        row["groups"] = compute_copper_pad_groups(routed)
        return row

    rows = {}
    with ThreadPoolExecutor(max_workers=workers) as pool:
        for cid, row in zip(frozen, pool.map(evaluate, frozen)):
            if isinstance(row, str):
                rejected[cid] = row
            else:
                rows[cid] = row

    required = [compute_copper_pad_groups(pcb_text), rows["input"]["groups"]]
    for row in rows.values():
        groups = row.pop("groups")
        lost = [g for base in required for g in check_preserved_pad_groups(base, groups)[1]]
        row["lost_groups"] = lost
        row["verified"] = row["pins_ok"] and row["copper_ok"] and row["pours_ok"] and not lost
        row["copper_score"] = list(actual_routing_rank_key(row))
    reference_work = sum(r["expansions"] for r in rows.values())
    comparisons = {name: _trial_ranks(rows, name) for name in ("placement", *pitches)}
    order = sorted(cid for cid in rows if rows[cid]["verified"])
    order.sort(key=lambda cid: rows[cid]["copper_score"], reverse=True)
    return {"candidates": rows, "rejected": rejected, "comparisons": comparisons, "verified_rank": order,
            "pitch_um": pitches, "passes": passes, "budget": budget,
            "reference_expansions": reference_work,
            "evaluation_expansions": reference_work + sum(c["trial_expansions"] for c in comparisons.values())}


def _write_output(path, text):
    if path:
        parent = os.path.dirname(os.path.abspath(path))
        if parent:
            os.makedirs(parent, exist_ok=True)
        with open(path, "w", encoding="utf-8") as f:
            f.write(text)
    else:
        sys.stdout.write(text)


def main(argv=None):
    parser = argparse.ArgumentParser(
        description="Zero-SWIG placement-alternative scorer via actual routing and KiCad DRC (Plan item 61)."
    )
    sub = parser.add_subparsers(dest="cmd", required=True)

    p_trial = sub.add_parser("trials", help="Compare placement ranks with full routes.")
    p_trial.add_argument("--pcb", required=True)
    p_trial.add_argument("--candidates", required=True)
    p_trial.add_argument("--router", required=True)
    p_trial.add_argument("--kicad-cli", default="kicad-cli")
    p_trial.add_argument("--workers", type=int, default=1)

    p_xf = sub.add_parser("transform", help="Move/rotate a footprint in .kicad_pcb (refuses locked)")
    p_xf.add_argument("--pcb", required=True)
    p_xf.add_argument("--ref", required=True)
    p_xf.add_argument("--x-mm", type=float, default=None)
    p_xf.add_argument("--y-mm", type=float, default=None)
    p_xf.add_argument("--angle-deg", type=float, default=None)
    p_xf.add_argument("--out-pcb", default=None)
    p_xf.add_argument("--json-out", default=None)

    p_rf = sub.add_parser("prepare-reference-free", help="Strip copper and stage movable parts off-board")
    p_rf.add_argument("--pcb", required=True)
    p_rf.add_argument("--out-pcb", required=True)
    p_rf.add_argument("--fixed-refs", default="")
    p_rf.add_argument("--json-out", default=None)

    p_led = sub.add_parser("led-matrix", help="Run HeyPCB LED-matrix single-part orientation recovery")
    p_led.add_argument("--router", default=os.environ.get("KR_ROUTER", ""))
    p_led.add_argument("--kicad-cli", default="kicad-cli")
    p_led.add_argument("--locked", action="store_true")
    p_led.add_argument("--json-out", default=None)
    p_led.add_argument("--md-out", default=None)

    p_bf = sub.add_parser("block-vs-flat", help="Run reference-free block-guided vs flat placement A/B")
    p_bf.add_argument("--router", default=os.environ.get("KR_ROUTER", ""))
    p_bf.add_argument("--kicad-cli", default="kicad-cli")
    p_bf.add_argument("--json-out", default=None)
    p_bf.add_argument("--md-out", default=None)

    p_pi = sub.add_parser("proxy-inversion", help="Run proxy-vs-actual rank inversion demonstration")
    p_pi.add_argument("--router", default=os.environ.get("KR_ROUTER", ""))
    p_pi.add_argument("--kicad-cli", default="kicad-cli")
    p_pi.add_argument("--json-out", default=None)
    p_pi.add_argument("--md-out", default=None)

    p_ca = sub.add_parser("channel-array", help="Compare free, soft, and hard channel-array placement modes")
    p_ca.add_argument("--pcb", default=None)
    p_ca.add_argument("--channels", type=int, default=16)
    p_ca.add_argument("--layout", choices=("row", "grid"), default="row")
    p_ca.add_argument("--columns", type=int, default=4)
    p_ca.add_argument("--router", default=os.environ.get("KR_ROUTER", ""))
    p_ca.add_argument("--kicad-cli", default="kicad-cli")
    p_ca.add_argument("--json-out", default=None)
    p_ca.add_argument("--md-out", default=None)

    args = parser.parse_args(argv)
    try:
        if args.cmd == "transform":
            with open(args.pcb, encoding="utf-8") as f:
                text = f.read()
            res = transform_footprint_pose(
                text, args.ref, x_mm=args.x_mm, y_mm=args.y_mm, angle_deg=args.angle_deg
            )
            if res["ok"] and args.out_pcb:
                _write_output(args.out_pcb, res["pcb_text"])
            out_obj = {k: v for k, v in res.items() if k != "pcb_text"}
            _write_output(args.json_out, serialize_report_json(out_obj))
            return 0 if res["ok"] else 2

        if args.cmd == "prepare-reference-free":
            with open(args.pcb, encoding="utf-8") as f:
                text = f.read()
            fixed = [r.strip() for r in args.fixed_refs.split(",") if r.strip()]
            staged, meta = build_reference_free_board(text, fixed_refs=fixed)
            _write_output(args.out_pcb, staged)
            _write_output(args.json_out, serialize_report_json(meta))
            return 0

        if args.cmd == "led-matrix":
            res = run_led_matrix_rotation_eval(
                router=args.router, kicad_cli=args.kicad_cli, target_locked=args.locked
            )
            if args.md_out:
                _write_output(args.md_out, res["markdown"])
            _write_output(args.json_out, serialize_report_json(res))
            return 0

        if args.cmd == "block-vs-flat":
            res = run_block_vs_flat_eval(router=args.router, kicad_cli=args.kicad_cli)
            if args.md_out:
                _write_output(args.md_out, res["markdown"])
            _write_output(args.json_out, serialize_report_json(res))
            return 0

        if args.cmd == "proxy-inversion":
            res = run_proxy_inversion_eval(router=args.router, kicad_cli=args.kicad_cli)
            if args.md_out:
                _write_output(args.md_out, res["markdown"])
            _write_output(args.json_out, serialize_report_json(res))
            return 0

        if args.cmd == "trials":
            stem = os.path.splitext(args.pcb)[0]
            if os.path.exists(stem + ".kicad_dru"):
                raise PlacementEvalError("This trial cannot apply custom project rules.")
            with open(args.pcb, encoding="utf-8") as f:
                text = f.read()
            with open(args.candidates, encoding="utf-8") as f:
                spec = json.load(f)
            project = None
            if os.path.exists(stem + ".kicad_pro"):
                with open(stem + ".kicad_pro", encoding="utf-8") as f:
                    project = json.load(f)
            try:
                result = evaluate_placement_trials(text, router=args.router, kicad_cli=args.kicad_cli,
                                                   rules=read_project_rules(args.pcb), pro_dict=project,
                                                   workers=args.workers, **spec)
            except (TypeError, KeyError, ValueError) as exc:
                raise PlacementEvalError(f"Invalid trial data. {exc}") from exc
            _write_output(None, serialize_report_json(result))
            return 0

        if args.cmd == "channel-array":
            pcb_text = None
            if args.pcb:
                with open(args.pcb, encoding="utf-8") as f:
                    pcb_text = f.read()
            res = run_channel_array_eval(
                pcb_text=pcb_text,
                router=args.router,
                kicad_cli=args.kicad_cli,
                num_channels=args.channels,
                layout=args.layout,
                columns=args.columns,
            )
            if args.md_out:
                _write_output(args.md_out, res["markdown"])
            _write_output(args.json_out, serialize_report_json(res))
            return 0
    except PlacementEvalError as exc:
        sys.stderr.write(f"error: {_sanitize_text(str(exc))}\n")
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
