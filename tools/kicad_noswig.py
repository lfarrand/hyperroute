#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""SWIG-free (no-pcbnew) KiCad board I/O, DSN export, SES import, and connectivity scoring.

Implements the benchmark, regression gate, and incremental-routing harness operations using
pure Python S-expression processing and `kicad-cli`, without the editor API
(Plan item 18 / KiCad 11 readiness).

Conventions:
  * Internal board geometry uses KiCad nanometres (nm), +X right, +Y down.
  * Specctra DSN coordinates use micrometres (um), +X right, +Y up (y negated).
  * Lossless edits operate on exact character spans in the original `.kicad_pcb` text so
    unrelated footprints, graphics, rules, and formatting stay verbatim.
"""
from collections import defaultdict
from pathlib import Path
import fnmatch
import json
import math
import os
import re
import shutil
import subprocess
import sys
import tempfile
import uuid
from typing import NamedTuple

import session_copper as sc

# KiCad 10's `kicad-cli pcb drc --format json` lists at most 499 `unconnected_items`.
# A shorter list is complete. A list of 499 can be cut short, so it gives no total:
# open_connections() then counts the copper of the board itself.
DRC_UNCONNECTED_CAP = 499

TMP_KEEPOUT = "kr_tmp_keepout"
OFF_BOARD_ARC_NM = 100
GRAPHIC_ARC_NM = 5000
DEFAULT_LINE_NM = 100_000  # KiCad draws an unfilled shape of width 0 with a 0.1 mm line
_CHAIN_TOL_NM = 10000   # 10 um endpoint tolerance when chaining Edge.Cuts segments
# KiCad 10's values for a board whose project does not give them (measured with 10.0.9).
DEFAULT_HOLE_CLEARANCE_MM = 0.25
DEFAULT_CLASS_MM = {"track_width": 0.2, "clearance": 0.2, "via_diameter": 0.6, "via_drill": 0.3}


# ---------------------------------------------------------------------------
# Lossless KiCad S-expression parser with exact character spans
# ---------------------------------------------------------------------------

class SExpr:
    """One KiCad S-expression node with exact character offsets in the source text."""

    __slots__ = ("is_list", "value", "items", "start", "end", "quoted")

    def __init__(self, is_list, value, items, start, end, quoted=False):
        self.is_list = is_list
        self.value = value
        self.items = items
        self.start = start
        self.end = end
        self.quoted = quoted

    @property
    def head(self):
        if self.is_list and self.items and not self.items[0].is_list:
            return self.items[0].value
        return ""

    def find(self, key):
        for item in self.items[1:]:
            if item.is_list and item.head == key:
                return item
        return None

    def find_all(self, key):
        return [item for item in self.items[1:] if item.is_list and item.head == key]

    def atom(self, index, default=""):
        if index < len(self.items) and not self.items[index].is_list:
            return self.items[index].value
        return default

    def num(self, index, default=0.0):
        val = self.atom(index, "")
        if not val:
            return default
        try:
            return float(val)
        except ValueError:
            return default


_WS = " \t\r\n\f\v"
_BARE_STOP = re.compile(r'[\s()"#]')
_NUMBER = re.compile(r"[+-]?([0-9]+\.?[0-9]*|\.[0-9]+)([eE][+-]?[0-9]+)?")


def parse_sexpr(text):
    """Parse KiCad S-expression `text` into a list of top-level `SExpr` nodes with spans."""
    n = len(text)
    i = 0
    stack = []
    roots = []

    while i < n:
        c = text[i]
        if c in _WS:
            i += 1
            continue
        if c == "#":
            nl = text.find("\n", i)
            i = n if nl < 0 else nl + 1
            continue
        if c == "(":
            node = SExpr(True, "", [], i, i)
            stack.append(node)
            i += 1
            continue
        if c == ")":
            if not stack:
                raise ValueError(f"unbalanced ')' at offset {i}")
            node = stack.pop()
            node.end = i + 1
            if stack:
                stack[-1].items.append(node)
            else:
                roots.append(node)
            i += 1
            continue
        start = i
        if c == '"':
            i += 1
            buf = []
            while i < n and text[i] != '"':
                ch = text[i]
                if ch == "\\":
                    i += 1
                    if i >= n:
                        raise ValueError("unterminated escape in quoted string")
                    esc = text[i]
                    if esc == "n":
                        buf.append("\n")
                    elif esc == "r":
                        buf.append("\r")
                    elif esc == "t":
                        buf.append("\t")
                    else:
                        buf.append(esc)
                else:
                    buf.append(ch)
                i += 1
            if i >= n:
                raise ValueError(f"unterminated string at offset {start}")
            i += 1
            atom = SExpr(False, "".join(buf), (), start, i, quoted=True)
        else:
            m = _BARE_STOP.search(text, i)
            end = n if m is None else m.start()
            atom = SExpr(False, text[start:end], (), start, end, quoted=False)
            i = end
        if stack:
            stack[-1].items.append(atom)
        else:
            roots.append(atom)

    if stack:
        raise ValueError(f"unbalanced '(' opened at offset {stack[-1].start}")
    return roots


def _quote_kicad_str(s):
    escaped = s.replace("\\", "\\\\").replace('"', '\\"').replace("\n", "\\n").replace("\r", "\\r").replace("\t", "\\t")
    return f'"{escaped}"'


def _fmt_num(val, decimals=6):
    if abs(val) < 0.5e-9:
        val = 0.0
    s = f"{val:.{decimals}f}"
    if "." in s:
        s = s.rstrip("0").rstrip(".")
    return "0" if s == "-0" else s


def _mm_to_nm(val):
    return int(round(float(val) * 1_000_000.0))


def _nm_to_mm(val):
    return _fmt_num(val / 1_000_000.0, 6)


def _nm_to_um_str(val):
    return _fmt_num(val / 1000.0, 3)


def _deterministic_uuid(seed):
    return str(uuid.uuid5(uuid.NAMESPACE_URL, "hyperroute/noswig/" + seed))


def dsn_references(references):
    """Reserve real names first, including names with a suffix. Keep the board unchanged."""
    reserved = set(references)
    occurrences = defaultdict(int)
    for index, ref in enumerate(references, 1):
        if ref is None:  # A graphic alone needs no DSN name.
            yield None
            continue
        suffix = occurrences[ref] if ref else max(1, occurrences[ref])
        base = ref or "REF"
        name = ref
        if suffix:
            while f"{base}@{suffix}" in reserved:
                suffix += 1
            name = f"{base}@{suffix}"
            reserved.add(name)
        occurrences[ref] = suffix + 1
        if not ref:
            print(f"warning: footprint {index} has no reference. Its DSN name is {name}.", file=sys.stderr)
        yield name


def _dsn_token(name):
    """Specctra token matching KiCad's quoting rules (safe for dsn_reader.cpp & session_copper.py)."""
    if not name:
        return '""'
    # Keep quote-free Specctra token (KiCad replaces '"' inside names with "''")
    clean = name.replace('"', "''")
    if all(c.isalnum() or c in "._+[]/:@" for c in clean) and "-" not in clean:
        return clean
    if all(c.isalnum() or c in "._-+[]:" for c in clean):
        return clean
    return '"' + clean + '"'


def _dsn_pin_ref(ref, pin):
    """Format a Specctra REF-PIN token matching KiCad's quoting for refs/pins with '-' or spaces."""
    def part(s):
        clean = s.replace('"', "''")
        if clean and all(c.isalnum() or c in "._+@[]/:" for c in clean):
            return clean
        return '"' + clean + '"'
    return f"{part(ref)}-{part(pin)}"


def _dsn_net_name(name):
    """KiCad ExportSpecctraDSN writes double quotes inside net names as two apostrophes."""
    return name.replace('"', "''")


# ---------------------------------------------------------------------------
# Geometry helpers (KiCad board frame: +X right, +Y down, +angle CCW)
# ---------------------------------------------------------------------------

def kicad_rotate(x, y, deg):
    """Rotate (x, y) by `deg` degrees in KiCad's Y-down frame (+deg is CCW on screen)."""
    rem = deg % 360.0
    if rem < 0.0:
        rem += 360.0
    if abs(rem) < 1e-9 or abs(rem - 360.0) < 1e-9:
        return x, y
    if abs(rem - 90.0) < 1e-9:
        return y, -x
    if abs(rem - 180.0) < 1e-9:
        return -x, -y
    if abs(rem - 270.0) < 1e-9:
        return -y, x
    rad = math.radians(deg)
    c, s = math.cos(rad), math.sin(rad)
    return x * c + y * s, -x * s + y * c


def _kicad_arc_segments(radius_nm, max_err_nm=GRAPHIC_ARC_NM):
    """Full-circle segment count for a round corner in KiCad 10.0.9."""
    if radius_nm <= max_err_nm or radius_nm <= 0 or max_err_nm <= 0:
        return 16
    return max(16, int(round(math.pi / math.acos(1.0 - max_err_nm / radius_nm))))


def _kicad_circle_segments(radius_nm, max_err_nm=GRAPHIC_ARC_NM, max_segs=4096):
    """Full-circle segment count for circles and ovals in KiCad 10.0.9 (multiple of 8)."""
    n = _kicad_arc_segments(radius_nm, max_err_nm)
    return min(max_segs, ((n + 7) // 8) * 8)


def _circle_segments(radius_nm, max_err_nm=OFF_BOARD_ARC_NM, min_segs=16, max_segs=128):
    if radius_nm <= max_err_nm or radius_nm <= 0:
        return min_segs
    cos_half = max(-1.0, min(1.0, 1.0 - max_err_nm / radius_nm))
    half = math.acos(cos_half)
    if half <= 1e-6:
        return max_segs
    n = int(math.ceil(math.pi / half))
    return max(min_segs, min(max_segs, n))


def _circle_polygon_nm(cx, cy, radius_nm, max_err_nm=OFF_BOARD_ARC_NM, outside=True):
    """Regular polygon for a circle using KiCad 10.0.9's multiple-of-8 and half-step rule."""
    if radius_nm <= 0:
        return []
    n = _kicad_circle_segments(radius_nm, max_err_nm)
    r = radius_nm / math.cos(math.pi / n) if outside else radius_nm
    pts = []
    for k in range(n):
        a = (2 * k + 1) * math.pi / n
        pts.append((int(round(cx + r * math.cos(a))), int(round(cy + r * math.sin(a)))))
    return pts


def _arc_points_nm(start, mid, end, max_err_nm=GRAPHIC_ARC_NM):
    """Sample a KiCad 3-point circular arc (start, mid, end) into nm polyline points."""
    x1, y1 = float(start[0]), float(start[1])
    x2, y2 = float(mid[0]), float(mid[1])
    x3, y3 = float(end[0]), float(end[1])
    d = 2.0 * (x1 * (y2 - y3) + x2 * (y3 - y1) + x3 * (y1 - y2))
    if abs(d) < 1e-3:
        return [start, end]
    ux = ((x1 * x1 + y1 * y1) * (y2 - y3) + (x2 * x2 + y2 * y2) * (y3 - y1) + (x3 * x3 + y3 * y3) * (y1 - y2)) / d
    uy = ((x1 * x1 + y1 * y1) * (x3 - x2) + (x2 * x2 + y2 * y2) * (x1 - x3) + (x3 * x3 + y3 * y3) * (x2 - x1)) / d
    r = math.hypot(x1 - ux, y1 - uy)
    if r <= 0 or not math.isfinite(r):
        return [start, end]
    a1 = math.atan2(y1 - uy, x1 - ux)
    a2 = math.atan2(y2 - uy, x2 - ux)
    a3 = math.atan2(y3 - uy, x3 - ux)

    def norm_pos(a):
        a %= 2.0 * math.pi
        return a + 2.0 * math.pi if a < 0 else a

    ccw_2 = norm_pos(a2 - a1)
    ccw_3 = norm_pos(a3 - a1)
    if ccw_2 < ccw_3:
        sweep = ccw_3
    else:
        sweep = -(2.0 * math.pi - ccw_3)
    # A lower limit makes the error of a large board edge exceed the 10 um margin of the router.
    full_n = _circle_segments(r, max_err_nm, min_segs=16, max_segs=4096)
    steps = max(2, int(math.ceil(abs(sweep) / (2.0 * math.pi) * full_n)))
    pts = [start]
    for k in range(1, steps):
        ang = a1 + sweep * (k / steps)
        pts.append((int(round(ux + r * math.cos(ang))), int(round(uy + r * math.sin(ang)))))
    pts.append(end)
    return pts


def _capsule_polygon_nm(a, b, radius_nm, max_err_nm=GRAPHIC_ARC_NM):
    """Polygon approximation of a line segment thickened by `radius_nm`."""
    if radius_nm <= 0:
        return []
    dx, dy = float(b[0] - a[0]), float(b[1] - a[1])
    length = math.hypot(dx, dy)
    if length < 1.0:
        return _circle_polygon_nm(a[0], a[1], radius_nm, max_err_nm, outside=True)
    ang = math.atan2(dy, dx)
    n_half = max(6, _circle_segments(radius_nm, max_err_nm, min_segs=12, max_segs=64) // 2)
    r = radius_nm / math.cos(math.pi / (2 * n_half))
    pts = []
    # Semicircle around b
    for k in range(n_half + 1):
        theta = ang - math.pi / 2.0 + math.pi * (k / n_half)
        pts.append((int(round(b[0] + r * math.cos(theta))), int(round(b[1] + r * math.sin(theta)))))
    # Semicircle around a
    for k in range(n_half + 1):
        theta = ang + math.pi / 2.0 + math.pi * (k / n_half)
        pts.append((int(round(a[0] + r * math.cos(theta))), int(round(a[1] + r * math.sin(theta)))))
    return pts


def _roundrect_local_nm(w_nm, h_nm, rratio, chamfer_ratio=0.0, chamfers=(), max_err_nm=OFF_BOARD_ARC_NM):
    """Local-frame polygon of a KiCad 10.0.9 roundrect pad centred at (0, 0) in nm."""
    hw, hh = w_nm / 2.0, h_nm / 2.0
    r = min(w_nm, h_nm) * max(0.0, min(0.5, rratio))
    c = min(w_nm, h_nm) * max(0.0, min(0.5, chamfer_ratio))
    chamf_set = set(chamfers)
    if r < 1.0 and not chamf_set:
        return [(-hw, -hh), (hw, -hh), (hw, hh), (-hw, hh)]
    n = _kicad_arc_segments(r, max_err_nm) if r >= 1.0 else 16
    rad_out = r / math.cos(math.pi / n) if r >= 1.0 else 0.0
    step = 2.0 * math.pi / n
    interior_count = (n - 1) // 4
    # Corners in CW order in the Y-down frame: top-left, top-right, bottom-right, bottom-left.
    # Each rounded corner places `interior_count` circumscribed vertices symmetrically around its
    # diagonal bisector and clips the first and last chords against the pad edges.
    corners = [
        ("top_left",     -hw, -hh,  1,  1, math.pi,       1.5 * math.pi, "x", -hw, "y", -hh),
        ("top_right",     hw, -hh, -1,  1, 1.5 * math.pi, 2.0 * math.pi, "y", -hh, "x",  hw),
        ("bottom_right",  hw,  hh, -1, -1, 0.0,           0.5 * math.pi, "x",  hw, "y",  hh),
        ("bottom_left",  -hw,  hh,  1, -1, 0.5 * math.pi, math.pi,       "y",  hh, "x", -hw),
    ]
    pts = []
    for name, vx, vy, sx, sy, a0, a1, axis0, edge0, axis1, edge1 in corners:
        if name in chamf_set and c > 0:
            if name == "top_left":
                pts.extend([(vx, vy + c), (vx + c, vy)])
            elif name == "top_right":
                pts.extend([(vx - c, vy), (vx, vy + c)])
            elif name == "bottom_right":
                pts.extend([(vx, vy - c), (vx - c, vy)])
            else:
                pts.extend([(vx + c, vy), (vx, vy - c)])
        elif r >= 1.0:
            cx, cy = vx + sx * r, vy + sy * r
            mid = 0.5 * (a0 + a1)
            angs = [mid + (k - (interior_count - 1) / 2.0) * step for k in range(interior_count)]
            int_pts = [(cx + rad_out * math.cos(a), cy + rad_out * math.sin(a)) for a in angs]
            p_a0 = (cx + rad_out * math.cos(a0), cy + rad_out * math.sin(a0))
            p_a1 = (cx + rad_out * math.cos(a1), cy + rad_out * math.sin(a1))
            q0 = int_pts[0]
            if axis0 == "x":
                t0 = (edge0 - p_a0[0]) / (q0[0] - p_a0[0])
                p_start = (edge0, p_a0[1] + t0 * (q0[1] - p_a0[1]))
            else:
                t0 = (edge0 - p_a0[1]) / (q0[1] - p_a0[1])
                p_start = (p_a0[0] + t0 * (q0[0] - p_a0[0]), edge0)
            q1 = int_pts[-1]
            if axis1 == "x":
                t1 = (edge1 - q1[0]) / (p_a1[0] - q1[0])
                p_end = (edge1, q1[1] + t1 * (p_a1[1] - q1[1]))
            else:
                t1 = (edge1 - q1[1]) / (p_a1[1] - q1[1])
                p_end = (q1[0] + t1 * (p_a1[0] - q1[0]), edge1)
            pts.append(p_start)
            pts.extend(int_pts)
            pts.append(p_end)
        else:
            pts.append((vx, vy))
    dedup = []
    for pt in pts:
        if not dedup or math.hypot(pt[0] - dedup[-1][0], pt[1] - dedup[-1][1]) > 0.5:
            dedup.append(pt)
    if len(dedup) > 1 and math.hypot(dedup[0][0] - dedup[-1][0], dedup[0][1] - dedup[-1][1]) <= 0.5:
        dedup.pop()
    return dedup


def _oval_local_nm(w_nm, h_nm, max_err_nm=OFF_BOARD_ARC_NM):
    """Local-frame polygon of a KiCad 10.0.9 oval pad centred at (0, 0) in nm."""
    if abs(w_nm - h_nm) < 1.0:
        return _circle_polygon_nm(0, 0, w_nm / 2.0, max_err_nm, outside=True)
    r = min(w_nm, h_nm) / 2.0
    if r <= 0:
        return []
    n = _kicad_circle_segments(r, max_err_nm)
    rad_out = r / math.cos(math.pi / n)
    half_n = n // 2
    half_span = abs(w_nm - h_nm) / 2.0
    pts = []
    if w_nm > h_nm:
        for k in range(half_n):
            a = -math.pi / 2.0 + (2 * k + 1) * math.pi / n
            pts.append((half_span + rad_out * math.cos(a), rad_out * math.sin(a)))
        for k in range(half_n):
            a = math.pi / 2.0 + (2 * k + 1) * math.pi / n
            pts.append((-half_span + rad_out * math.cos(a), rad_out * math.sin(a)))
    else:
        for k in range(half_n):
            a = (2 * k + 1) * math.pi / n
            pts.append((rad_out * math.cos(a), half_span + rad_out * math.sin(a)))
        for k in range(half_n):
            a = math.pi + (2 * k + 1) * math.pi / n
            pts.append((rad_out * math.cos(a), -half_span + rad_out * math.sin(a)))
    return pts


def _inflate_convex_polygon_nm(corners, radius_nm, error_nm=GRAPHIC_ARC_NM):
    """Return one circumscribed offset polygon for a filled convex polygon, or None if non-convex."""
    pts = []
    for p in corners:
        if not pts or p != pts[-1]:
            pts.append(p)
    if len(pts) > 1 and pts[0] == pts[-1]:
        pts.pop()
    if len(pts) < 3 or radius_nm <= 0:
        return None
    area2 = sum(pts[i][0] * pts[(i + 1) % len(pts)][1] - pts[(i + 1) % len(pts)][0] * pts[i][1]
                for i in range(len(pts)))
    if abs(area2) < 1:
        return None
    if area2 < 0:
        pts.reverse()
    clean = []
    n = len(pts)
    for i in range(n):
        a, b, c = pts[i - 1], pts[i], pts[(i + 1) % n]
        cross = (b[0] - a[0]) * (c[1] - b[1]) - (b[1] - a[1]) * (c[0] - b[0])
        if cross < 0:
            return None
        if cross > 0:
            clean.append(b)
    if len(clean) < 3:
        return None
    full_n = _kicad_circle_segments(radius_nm, error_nm)
    out = []
    m = len(clean)
    for i in range(m):
        a, b, c = clean[i - 1], clean[i], clean[(i + 1) % m]
        dx1, dy1 = float(b[0] - a[0]), float(b[1] - a[1])
        dx2, dy2 = float(c[0] - b[0]), float(c[1] - b[1])
        a0 = math.atan2(-dx1, dy1)
        a1 = math.atan2(-dx2, dy2)
        sweep = (a1 - a0) % (2.0 * math.pi)
        steps = max(2, int(math.ceil(sweep / (2.0 * math.pi) * full_n)))
        step = sweep / steps
        rad_out = radius_nm / math.cos(step / 2.0)
        p_first = (int(round(b[0] + radius_nm * math.cos(a0))), int(round(b[1] + radius_nm * math.sin(a0))))
        if not out or out[-1] != p_first:
            out.append(p_first)
        for k in range(steps):
            ang = a0 + (k + 0.5) * step
            pt = (int(round(b[0] + rad_out * math.cos(ang))), int(round(b[1] + rad_out * math.sin(ang))))
            if out[-1] != pt:
                out.append(pt)
        p_last = (int(round(b[0] + radius_nm * math.cos(a1))), int(round(b[1] + radius_nm * math.sin(a1))))
        if out[-1] != p_last:
            out.append(p_last)
    if len(out) > 1 and out[0] == out[-1]:
        out.pop()
    return out


def _annulus_polygon_nm(cx, cy, r_outer_nm, r_inner_nm, error_nm=GRAPHIC_ARC_NM):
    """Single fractured polygon for a hollow circular ring (outer circumscribed, inner inscribed)."""
    outer = _circle_polygon_nm(cx, cy, r_outer_nm, error_nm, outside=True)
    if r_inner_nm <= 1.0:
        return outer
    inner = list(reversed(_circle_polygon_nm(cx, cy, r_inner_nm, error_nm, outside=False)))
    if len(outer) < 3 or len(inner) < 3:
        return outer
    bridged = _join_cutouts(outer, [inner])
    return [(int(round(x)), int(round(y))) for x, y in bridged]


def _transform_local_pts_nm(pts, cx, cy, rot_deg):
    out = []
    for x, y in pts:
        rx, ry = kicad_rotate(x, y, rot_deg)
        out.append((int(round(cx + rx)), int(round(cy + ry))))
    return out


def _bbox_of_polys(polys):
    xs = [p[0] for poly in polys for p in poly]
    ys = [p[1] for poly in polys for p in poly]
    if not xs:
        return None
    return (min(xs), min(ys), max(xs), max(ys))


def _boxes_overlap_nm(a, b, inflate=0):
    return not (a[2] + inflate < b[0] or b[2] + inflate < a[0] or a[3] + inflate < b[1] or b[3] + inflate < a[1])


def _point_in_ring(p, ring):
    inside = False
    n = len(ring)
    j = n - 1
    px, py = p[0], p[1]
    for i in range(n):
        xi, yi = ring[i]
        xj, yj = ring[j]
        if (yi > py) != (yj > py) and px < (xj - xi) * (py - yi) / (yj - yi) + xi:
            inside = not inside
        j = i
    return inside


def _point_seg_dist_sq(px, py, ax, ay, bx, by):
    dx, dy = bx - ax, by - ay
    denom = dx * dx + dy * dy
    if denom <= 0.0:
        return (px - ax) ** 2 + (py - ay) ** 2
    t = max(0.0, min(1.0, ((px - ax) * dx + (py - ay) * dy) / denom))
    rx, ry = px - (ax + t * dx), py - (ay + t * dy)
    return rx * rx + ry * ry


def _seg_seg_dist(a, b, c, d):
    def orient(p, q, r):
        v = (q[0] - p[0]) * (r[1] - p[1]) - (q[1] - p[1]) * (r[0] - p[0])
        return (v > 0) - (v < 0)

    if orient(a, b, c) != orient(a, b, d) and orient(c, d, a) != orient(c, d, b):
        return 0.0
    d2 = min(
        _point_seg_dist_sq(a[0], a[1], c[0], c[1], d[0], d[1]),
        _point_seg_dist_sq(b[0], b[1], c[0], c[1], d[0], d[1]),
        _point_seg_dist_sq(c[0], c[1], a[0], a[1], b[0], b[1]),
        _point_seg_dist_sq(d[0], d[1], a[0], a[1], b[0], b[1]),
    )
    return math.sqrt(d2)


def _poly_poly_dist_nm(poly_a, poly_b):
    """Exact Euclidean distance (nm) between two filled polygons (0.0 if overlapping/touching)."""
    if not poly_a or not poly_b:
        return float("inf")
    if len(poly_a) >= 3 and _point_in_ring(poly_b[0], poly_a):
        return 0.0
    if len(poly_b) >= 3 and _point_in_ring(poly_a[0], poly_b):
        return 0.0
    ea = [(poly_a[i], poly_a[(i + 1) % len(poly_a)]) for i in range(len(poly_a))] if len(poly_a) > 1 else [(poly_a[0], poly_a[0])]
    eb = [(poly_b[i], poly_b[(i + 1) % len(poly_b)]) for i in range(len(poly_b))] if len(poly_b) > 1 else [(poly_b[0], poly_b[0])]
    best = float("inf")
    for a0, a1 in ea:
        for b0, b1 in eb:
            d = _seg_seg_dist(a0, a1, b0, b1)
            if d == 0.0:
                return 0.0
            if d < best:
                best = d
    return best


def _poly_distance_within(polys_a, polys_b, reach_nm):
    for pa in polys_a:
        ba = _bbox_of_polys([pa])
        if ba is None:
            continue
        for pb in polys_b:
            bb = _bbox_of_polys([pb])
            if bb is None or not _boxes_overlap_nm(ba, bb, reach_nm):
                continue
            if _poly_poly_dist_nm(pa, pb) <= reach_nm:
                return True
    return False


def _meets(distance, reach):
    """KiCad's contact rule: two round shapes that only touch at one point do not connect."""
    return distance < reach or distance == 0


class _Fill:
    """One filled polygon of a zone. Bands of Y keep each test to the edges near the item."""

    __slots__ = ("ring", "y0", "step", "bands")

    def __init__(self, ring):
        ys = [y for _, y in ring]
        self.ring = ring
        self.y0 = min(ys)
        height = max(ys) - self.y0
        self.step = height // min(4096, max(1, len(ring) // 8)) + 1
        self.bands = [[] for _ in range(height // self.step + 1)]
        for a, b in zip(ring, ring[1:] + ring[:1]):
            low, high = sorted((a[1], b[1]))
            for k in range((low - self.y0) // self.step, (high - self.y0) // self.step + 1):
                self.bands[k].append((a, b))

    def contains(self, p):
        x, y = p
        band = int((y - self.y0) // self.step)
        inside = False
        if 0 <= band < len(self.bands):
            for (xa, ya), (xb, yb) in self.bands[band]:
                if (ya > y) != (yb > y) and x < (xb - xa) * (y - ya) / (yb - ya) + xa:
                    inside = not inside
        return inside

    def meets_segment(self, a, b, r):
        """Does the outline come within `r` of the segment?"""
        x0, x1 = min(a[0], b[0]) - r, max(a[0], b[0]) + r
        y0, y1 = min(a[1], b[1]) - r, max(a[1], b[1]) + r
        first = max(0, int((y0 - self.y0) // self.step))
        last = min(len(self.bands) - 1, int((y1 - self.y0) // self.step))
        for k in range(first, last + 1):
            for c, d in self.bands[k]:
                if ((c[0] < x0 and d[0] < x0) or (c[0] > x1 and d[0] > x1)
                        or (c[1] < y0 and d[1] < y0) or (c[1] > y1 and d[1] > y1)):
                    continue
                if _meets(_seg_seg_dist(a, b, c, d), r):
                    return True
        return False

    def meets_ring(self, ring):
        return (self.contains(ring[0]) or _point_in_ring(self.ring[0], ring)
                or any(self.meets_segment(a, b, 0) for a, b in zip(ring, ring[1:] + ring[:1])))


def _arc_center(start, mid, end):
    """The centre of an arc, as KiCad finds it (CalcArcCenter). The three points are rounded to 1 nm, so the
    centre has an error. If a multiple of 100 nm or 10 nm is in the range of that error, KiCad uses it."""
    (x1, y1), (x2, y2), (x3, y3) = start, mid, end
    d = 2 * (x1 * (y2 - y3) + x2 * (y3 - y1) + x3 * (y1 - y2))
    if d == 0:  # a full circle: the ends are the same point, and the middle is opposite to them
        return round((x1 + x2) / 2), round((y1 + y2) / 2)
    s1, s2, s3 = x1 * x1 + y1 * y1, x2 * x2 + y2 * y2, x3 * x3 + y3 * y3
    cx = (s1 * (y2 - y3) + s2 * (y3 - y1) + s3 * (y1 - y2)) / d
    cy = (s1 * (x3 - x2) + s2 * (x1 - x3) + s3 * (x2 - x1)) / d
    try:
        a, b, unit = (y2 - y1) / (x2 - x1), (y3 - y2) / (x3 - x2), math.sqrt(0.5)
        err_a = math.hypot(0.5 / (y2 - y1), 0.5 / (x2 - x1))
        err_b = math.hypot(0.5 / (y3 - y2), 0.5 / (x3 - x2))
        terms = ((a * b * (y1 - y3), math.hypot(err_a, err_b, unit / (y1 - y3))),
                 (b * (x1 + x2), math.hypot(err_b, unit / (x1 + x2))),
                 (-a * (x2 + x3), math.hypot(err_a, unit / (x2 + x3))))
        err_x = cx * math.hypot(math.hypot(*(value * err for value, err in terms)) / sum(value for value, _ in terms),
                                math.hypot(b * err_b, a * err_a) / (b - a))
        run = (x1 + x2) / 2 - cx
        err_y = math.hypot(run / a * math.hypot(math.sqrt(0.125 + err_x ** 2) / run, err_a), math.sqrt(0.125))
    except ZeroDivisionError:  # a horizontal or vertical side: KiCad does not look for a round value
        return round(cx), round(cy)
    for step in (100, 10):
        x, y = (math.floor((v + step / 2) / step) * step for v in (cx, cy))
        if abs(x - cx) < err_x and abs(y - cy) < err_y:
            return x, y
    return round(cx), round(cy)


class _Arc:
    """A curved track. The contact rules are those of KiCad 10 (SHAPE_ARC). They are not the same as
    for a straight track: KiCad rounds each distance to 1 nm, and a segment at exactly the reach connects."""

    def __init__(self, start, mid, end, r):
        self.start, self.end, self.r = start, end, r
        self.center = _arc_center(start, mid, end)
        self.radius = math.dist(start, self.center)
        sweep = self._angle(end) - self._angle(start)
        turn = (end[0] - mid[0]) * (start[1] - mid[1]) - (end[1] - mid[1]) * (start[0] - mid[0])
        if turn > 0 > sweep or start == end:
            sweep += 360
        elif turn <= 0 < sweep:
            sweep -= 360
        self.first = self._angle(start) % 360
        self.last = self.first + sweep
        self.chords = _arc_points_nm(start, mid, end, OFF_BOARD_ARC_NM)
        if start == end:
            ring = _circle_polygon_nm(*self.center, self.radius)
            self.chords = ring + ring[:1]

    def _angle(self, p):
        return math.atan2(p[1] - self.center[1], p[0] - self.center[0]) / (math.pi / 180)

    def spans(self, p):
        """Is the direction from the centre to `p` in the arc? The steps are those of KiCad, so that a point
        at the end of the arc gets the same answer."""
        angle = self._angle(p) % 360
        if self.last >= self.first:
            return (angle if angle >= self.first else angle + 360) <= self.last
        return (angle if angle <= self.first else angle - 360) >= self.last

    def from_circle(self, p):
        return abs(self.radius - math.dist(p, self.center))

    def on_circle(self, p):
        """The point of the full circle in the direction of `p`."""
        angle = math.radians(self._angle(p))
        return (self.center[0] + self.radius * math.cos(angle), self.center[1] + self.radius * math.sin(angle))

    def _segment_distance(self, a, b):
        dx, dy = b[0] - a[0], b[1] - a[1]
        length = math.hypot(dx, dy)

        def along(p):
            return ((p[0] - a[0]) * dx + (p[1] - a[1]) * dy) / length ** 2 if length else 0.0

        middle = along(self.center)
        height = math.dist(self.center, (a[0] + middle * dx, a[1] + middle * dy))
        places = [0.0, 1.0, *(max(0.0, min(1.0, t)) for t in (middle, along(self.start), along(self.end)))]
        if length and height < self.radius:
            half = math.sqrt(self.radius ** 2 - height ** 2) / length
            places += [t for t in (middle - half, middle + half) if 0 <= t <= 1]
        points = [(a[0] + t * dx, a[1] + t * dy) for t in places]
        return min(round(self.from_circle(p) if self.spans(p) else min(math.dist(p, self.start),
                                                                       math.dist(p, self.end)))
                   for p in points)

    def meets_segment(self, a, b, r):
        return self._segment_distance(a, b) <= self.r + r

    def meets_ring(self, ring):
        sides = list(zip(ring, ring[1:] + ring[:1]))
        if len(ring) == 4 and all(c[0] == d[0] or c[1] == d[1] for c, d in sides):
            # KiCad 10.0.9 keeps the first side with zero clearance, starting at the top.
            # It then compares the two nearest points. They coincide at a centreline
            # crossing or exact tangency, but not for a partial overlap of the stroke.
            x0, y0, x1, y1 = _bbox_of_polys([ring])
            corners = [(x0, y0), (x1, y0), (x1, y1), (x0, y1)]
            for a, b in zip(corners, corners[1:] + corners[:1]):
                distance = self._segment_distance(a, b)
                if distance <= self.r:
                    return distance == 0 or distance == self.r
            return False
        return _point_in_ring(self.start, ring) or any(self.meets_segment(c, d, 0) for c, d in sides)

    def meets_circle(self, center, r):
        if any(self.spans(p) for p in _circle_crossings(self.center, self.radius, center, r)):
            return True
        return any(abs(math.dist(p, center) - r) < self.r
                   for p in (self.start, self.end, self.on_circle(center)) if self.spans(p))

    def meets_arc(self, other):
        ends, other_ends = (self.start, self.end), (other.start, other.end)
        reach = self.r + other.r
        best = min(math.dist(p, q) for p in ends for q in other_ends)
        if best == 0:
            return True
        one_center = math.dist(self.center, other.center) < round(min(self.radius, other.radius) / 1000)
        for points, arc in ((ends, other), (other_ends, self)):
            for p in points:
                if arc.spans(p):
                    best = arc.from_circle(p)
                    if one_center or round(best) == 0:
                        return round(best) <= reach
        # Arcs with one centre that do not overlap: KiCad does not add the widths. A small gap is open.
        if one_center:
            return False
        if any(self.spans(p) and other.spans(p)
               for p in _circle_crossings(self.center, self.radius, other.center, other.radius)):
            return True
        near, other_near = self.on_circle(other.center), other.on_circle(self.center)
        if self.spans(near) and other.spans(other_near):
            best = min(best, math.dist(near, other_near))
        elif other.spans(other_near):
            best = min(best, *(math.dist(p, other_near) for p in ends))
        elif self.spans(near):
            best = min(best, *(math.dist(p, near) for p in other_ends))
        return round(best) <= reach


def _circle_crossings(a, ra, b, rb):
    """The points where two circles cross."""
    d = math.dist(a, b)
    if d == 0 or d > ra + rb or d < abs(ra - rb):
        return []
    along = (d * d + ra * ra - rb * rb) / (2 * d)
    side = math.sqrt(max(0.0, ra * ra - along * along))
    ux, uy = (b[0] - a[0]) / d, (b[1] - a[1]) / d
    return [(a[0] + along * ux - s * uy, a[1] + along * uy + s * ux) for s in (side, -side)]


def _track_copper(track):
    """The (kind, shape) of a track. KiCad treats an arc with almost no curve as a straight track."""
    start, end, r = track["start_nm"], track["end_nm"], track["width_nm"] / 2.0
    if track["kind"] == "arc":
        mid = track["mid_nm"]
        (ax, ay), (bx, by) = ((q[0] - p[0], q[1] - p[1]) for p, q in ((start, mid), (mid, end)))
        if abs(ax * by - ay * bx) > math.hypot(ax, ay) or ax * bx + ay * by <= 0 and start != mid != end:
            return "arc", _Arc(start, mid, end, r)
    return "round", (start, end, r)


def _copper_meets(kind_a, a, kind_b, b):
    """Do two copper shapes on one layer connect? The kinds are "round" (start, end, radius),
    "arc" (an _Arc), "polys" (rings), "parts" (a list of kinds and shapes) and "fill" (a _Fill).
    A via is a "round" of no length."""
    order = ("parts", "fill", "arc", "round", "polys")
    if order.index(kind_a) > order.index(kind_b):
        kind_a, a, kind_b, b = kind_b, b, kind_a, a
    if kind_a == "parts":
        return any(_copper_meets(kind, shape, kind_b, b) for kind, shape in a)
    if kind_a == "fill":
        if kind_b == "fill":
            return a.meets_ring(b.ring) if len(a.ring) > len(b.ring) else b.meets_ring(a.ring)
        if kind_b == "arc":
            return a.contains(b.start) or any(a.meets_segment(p, q, b.r) for p, q in zip(b.chords, b.chords[1:]))
        if kind_b == "round":
            return a.contains(b[0]) or a.meets_segment(*b)
        return any(a.meets_ring(ring) for ring in b)
    if kind_a == "arc":
        if kind_b == "arc":
            return a.meets_arc(b)
        if kind_b == "round":
            return a.meets_circle(b[0], b[2]) if b[0] == b[1] else a.meets_segment(*b)
        return any(a.meets_ring(ring) for ring in b)
    if kind_a == "polys":
        return _poly_distance_within(a, b, 0)
    start, end, r = a
    if kind_b == "round":
        return _meets(_seg_seg_dist(start, end, b[0], b[1]), r + b[2])
    return any(_point_in_ring(start, ring)
               or any(_meets(_seg_seg_dist(start, end, c, d), r) for c, d in zip(ring, ring[1:] + ring[:1]))
               for ring in b)


def _pad_parts(kind, w_nm, h_nm, rratio, center, rot_deg):
    """The pad outline in the parts that KiCad uses for contact: a straight-sided core and round segments.

    The polygons of _parse_pad_shapes go around the true outline. They are up to OFF_BOARD_ARC_NM
    too large, so that copper which only touches the pad would connect."""
    hw, hh = int(w_nm) // 2, int(h_nm) // 2

    def at(x, y):
        rx, ry = kicad_rotate(x, y, rot_deg)
        return int(round(center[0] + rx)), int(round(center[1] + ry))

    if kind == "circle" or (kind == "oval" and hw == hh):
        return [("round", (center, center, hw))]
    if kind == "oval":
        r = min(hw, hh)
        return [("round", (at(r - hw, r - hh), at(hw - r, hh - r), r))]
    r = int(round(min(w_nm, h_nm) * max(0.0, min(0.5, rratio)))) if kind == "roundrect" else 0
    hw, hh = hw - r, hh - r
    if r and hw < 100 and hh < 100:
        return [("round", (center, center, r))]
    ring = [at(-hw, -hh), at(hw, -hh), at(hw, hh), at(-hw, hh)]
    sides = zip(ring, ring[1:] + ring[:1]) if r else ()
    return [("polys", [ring]), *(("round", (a, b, r)) for a, b in sides)]


# ---------------------------------------------------------------------------
# Board model extraction from `.kicad_pcb` + `.kicad_pro`
# ---------------------------------------------------------------------------

def _copper_sort_key(layer):
    # Match the native reader. Inner IDs define the stack even if names disagree.
    canonical_name = layer["canonical"]
    if canonical_name == "F.Cu":
        return (0, 0, 0)
    if canonical_name == "B.Cu":
        return (2, 0, 0)
    m = re.fullmatch(r"In(\d+)\.Cu", canonical_name)
    return (1, layer["id"] if layer["id"] >= 0 else math.inf, int(m.group(1)) if m else math.inf)


def _expand_layers(patterns, copper_canonical):
    """Expand KiCad layer specs (`*.Cu`, `F&B.Cu`, `*.Mask`, `F.Cu`, ...) to canonical layer names."""
    out = []
    seen = set()
    all_masks = ("F.Mask", "B.Mask")

    def add(name):
        if name not in seen:
            seen.add(name)
            out.append(name)

    for pat in patterns:
        if pat == "*.Cu":
            for l in copper_canonical:
                add(l)
        elif pat == "F&B.Cu":
            for l in ("F.Cu", "B.Cu"):
                if l in copper_canonical:
                    add(l)
        elif pat == "*.Mask":
            for l in all_masks:
                add(l)
        elif "*" in pat or "?" in pat:
            for l in list(copper_canonical) + list(all_masks):
                if fnmatch.fnmatchcase(l, pat):
                    add(l)
        else:
            add(pat)
    return out


def _read_project_json(board_path):
    if not board_path:
        return {}
    pro = os.path.splitext(board_path)[0] + ".kicad_pro"
    if not os.path.exists(pro):
        return {}
    try:
        with open(pro, encoding="utf-8") as f:
            return json.load(f)
    except (OSError, ValueError):
        return {}


def _parse_at(node):
    at = node.find("at")
    if at is None:
        return 0, 0, 0.0
    return _mm_to_nm(at.num(1)), _mm_to_nm(at.num(2)), at.num(3, 0.0)


# ---------------------------------------------------------------------------
# Shapes of the board outline (Edge.Cuts)
# ---------------------------------------------------------------------------

def plain_node(node):
    """A nested list of strings for one S-expression node: the input of `outline_shape`."""
    is_list = getattr(node, "is_list", hasattr(node, "items"))
    return [plain_node(item) for item in node.items] if is_list else node.value


def outline_shape(node):
    """Read one Edge.Cuts drawing of a board or a footprint, as KiCad 10 does.

    `node` is a nested list of strings. The result is None if the item is not a board edge: another
    layer, or text, a dimension, a table, a barcode or an image. Else it is `(kind, parts)`, in the mm
    frame of the drawing. The kind is "open", "closed" or "unsupported". The parts are
    ("line", a, b), ("arc", start, mid, end), ("circle", center, end) and ("curve", p0, p1, p2, p3).
    A caller must report an unsupported shape.
    """
    head = str(node[0])
    if head[:3] not in ("gr_", "fp_") or head[3:7] == "text":
        return None
    subs = {}
    for item in node[1:]:
        if isinstance(item, list) and item:
            subs.setdefault(str(item[0]), item)
    if str((subs.get("layer") or ["", ""])[1]) != "Edge.Cuts":
        return None

    def point(item):
        return float(item[1]), float(item[2])

    kind = head[3:]
    try:
        if kind == "line":
            return "open", [("line", point(subs["start"]), point(subs["end"]))]
        if kind == "arc":
            a, mid, b = point(subs["start"]), point(subs["mid"]), point(subs["end"])
            if _nm(a) == _nm(b) != _nm(mid):  # a full circle: `mid` is opposite to `start`
                return "closed", [("circle", ((a[0] + mid[0]) / 2, (a[1] + mid[1]) / 2), a)]
            if _nm(a) != _nm(b) and _arc_is_clear(a, mid, b):
                return "open", [("arc", a, mid, b)]
        if kind == "circle":
            return "closed", [("circle", point(subs["center"]), point(subs["end"]))]
        if kind == "curve":
            points = [point(item) for item in subs["pts"][1:] if item[0] == "xy"]
            if len(points) == 4 and len(subs["pts"]) == 5:
                return "open", [("curve", *points)]
        elif kind == "rect":
            radius = float(subs["radius"][1]) if "radius" in subs else 0.0
            return "closed", _joined(_rectangle_path(point(subs["start"]), point(subs["end"]), radius))
        elif kind == "poly":
            path = []
            for item in subs["pts"][1:]:
                if item[0] == "xy":
                    path.append((point(item),))
                else:
                    arc = {str(sub[0]): sub for sub in item[1:]}
                    path.append((point(arc["start"]), point(arc["mid"]), point(arc["end"])))
                    if not _arc_is_clear(*path[-1]):
                        return "unsupported", []
            if len(path) >= 3 or any(len(step) == 3 for step in path):
                return "closed", _joined(path)
    except (KeyError, IndexError, TypeError, ValueError):
        pass
    return "unsupported", []


def _arc_is_clear(a, mid, b):
    """False if the three points do not give a center.

    KiCad cannot use such an arc, or, for a full circle, does not store the direction. The limit of
    10 nm permits the very small arcs that rounding makes.
    """
    (ax, ay), (mx, my), (bx, by) = _nm(a), _nm(mid), _nm(b)
    ux, uy, vx, vy = mx - ax, my - ay, bx - mx, by - my
    one_line = abs(ux * vy - uy * vx) <= 0.5 * math.hypot(bx - ax, by - ay)
    return not one_line or ux * vx + uy * vy > 0 or max(math.hypot(ux, uy), math.hypot(vx, vy)) <= 10


def _rectangle_path(a, b, radius):
    """The four corners of a rectangle, or its four corner arcs."""
    corners = [a, (b[0], a[1]), b, (a[0], b[1])]
    # KiCad limits the radius to half of the short side, in whole nanometers.
    side = min(abs(_mm_to_nm(b[0]) - _mm_to_nm(a[0])), abs(_mm_to_nm(b[1]) - _mm_to_nm(a[1])))
    radius = min(max(radius, 0.0), side // 2 / 1e6)
    if not radius > 0:
        return [(c,) for c in corners]

    def toward(p, q):
        length = math.hypot(q[0] - p[0], q[1] - p[1])
        return p[0] + (q[0] - p[0]) * radius / length, p[1] + (q[1] - p[1]) * radius / length

    path = []
    for i, c in enumerate(corners):
        p, q = toward(c, corners[i - 1]), toward(c, corners[(i + 1) % 4])
        k = 1 - math.sqrt(0.5)
        path.append((p, (c[0] + (p[0] + q[0] - 2 * c[0]) * k, c[1] + (p[1] + q[1] - 2 * c[1]) * k), q))
    return path


def _joined(path):
    """The lines and arcs of a closed path of points and arcs."""
    parts = []
    for i, step in enumerate(path):
        if len(step) == 3:
            parts.append(("arc", *step))
        a, b = step[-1], path[(i + 1) % len(path)][0]
        if _nm(a) != _nm(b):
            parts.append(("line", a, b))
    return parts


def _nm(p):
    return _mm_to_nm(p[0]), _mm_to_nm(p[1])


def curve_points(p0, p1, p2, p3, max_err):
    """Points on a cubic Bezier curve. No chord is more than `max_err` from the curve, unless the curve
    needs more than 4096 chords."""
    # The second derivative is at most 6 * bend, so equal steps give an error of 6 * bend / (8 * n**2).
    bend = max(math.hypot(a[0] - 2 * b[0] + c[0], a[1] - 2 * b[1] + c[1]) for a, b, c in ((p0, p1, p2), (p1, p2, p3)))
    n = min(max(1, math.ceil(math.sqrt(0.75 * bend / max_err))), 4096)
    points = [p0]
    for k in range(1, n):
        t = k / n
        s = 1 - t
        w = (s * s * s, 3 * s * s * t, 3 * s * t * t, t * t * t)
        points.append(tuple(sum(f * p[i] for f, p in zip(w, (p0, p1, p2, p3))) for i in (0, 1)))
    points.append(p3)
    return points


def outline_warning(skipped):
    """The message for the Edge.Cuts shapes that `outline_shape` cannot read, or an empty string."""
    if not skipped:
        return ""
    heads = ", ".join(sorted(set(skipped)))
    return f"{len(skipped)} shape(s) on Edge.Cuts cannot be read ({heads}). The board edge is not complete."


def _parse_pts_nm(pts_node):
    out = []
    if pts_node is None:
        return out
    for c in pts_node.items[1:]:
        if not c.is_list:
            continue
        if c.head == "xy":
            out.append((_mm_to_nm(c.num(1)), _mm_to_nm(c.num(2))))
        elif c.head == "arc":
            s = c.find("start")
            m = c.find("mid")
            e = c.find("end")
            if s and m and e:
                arc_pts = _arc_points_nm(
                    (_mm_to_nm(s.num(1)), _mm_to_nm(s.num(2))),
                    (_mm_to_nm(m.num(1)), _mm_to_nm(m.num(2))),
                    (_mm_to_nm(e.num(1)), _mm_to_nm(e.num(2))),
                )
                if out and arc_pts and out[-1] == arc_pts[0]:
                    out.extend(arc_pts[1:])
                else:
                    out.extend(arc_pts)
    return out


def _stroke_width_nm(node):
    st = node.find("stroke")
    if st is not None:
        w = st.find("width")
        if w is not None:
            return _mm_to_nm(w.num(1))
    w = node.find("width")
    if w is not None:
        return _mm_to_nm(w.num(1))
    return 0


def _is_filled(node):
    """True if KiCad fills this shape. Without a `fill` value KiCad fills a polygon, and a rectangle or a circle
    that has no outline width. The outline of a hatched shape is filled for the copper area."""
    fill = node.find("fill")
    if fill is None:
        return node.head.endswith("_poly") or node.head.endswith(("_rect", "_circle")) and _stroke_width_nm(node) <= 0
    val = fill.atom(1, "")
    if val in ("solid", "yes", "hatch", "reverse_hatch", "cross_hatch"):
        return True
    t = fill.find("type")
    if t is not None and t.atom(1, "") in ("solid", "yes"):
        return True
    return False


def _is_hidden(node):
    for item in node.items[1:]:
        if not item.is_list and item.value == "hide":
            return True
        if item.is_list and item.head == "hide":
            return item.atom(1, "yes") != "no"
    eff = node.find("effects")
    if eff is not None:
        for item in eff.items[1:]:
            if not item.is_list and item.value == "hide":
                return True
            if item.is_list and item.head == "hide":
                return item.atom(1, "yes") != "no"
    return False


def read_net(net_node, nets_by_id, *, net_name=None, where="item"):
    """The net name of one item of a board file: "" is a net without a name, None is no net.

    `net_node` is the `(net ...)` of the item in the tree of any parser of these tools, or None. The
    forms are `(net 1 "GND")`, `(net 1)` with `nets_by_id`, and `(net "GND")` of KiCad 10. A quoted
    name can contain only digits. `net_name` is the value of the `(net_name ...)` of a zone, or None.
    It has priority over the number, as in KiCad 10. A number that `nets_by_id` does not have gives
    "". Each other form raises ValueError with `where` in the message."""
    if net_node is None:
        return net_name
    atoms = []  # (text, is quoted) after "net". A list has the text None.
    for item in (net_node if isinstance(net_node, list) else net_node.items)[1:]:
        if isinstance(item, list) or getattr(item, "is_list", hasattr(item, "items")):
            atoms.append((None, False))
        elif isinstance(item, str):
            atoms.append((str(item), getattr(item, "quoted", False)))
        else:
            atoms.append((item.value if hasattr(item, "value") else item.atom, item.quoted))
    texts = [text for text, _ in atoms]
    first, quoted = atoms[0] if atoms else (None, False)
    numeric = first is not None and not quoted and _NUMBER.fullmatch(first)
    integer = numeric and first.isdigit()
    if None in texts or len(atoms) not in (1, 2) or (numeric or len(atoms) == 2) and not integer:
        form = " ".join(["net"] + ["(...)" if text is None else _quote_kicad_str(text) if is_quoted else text
                                   for text, is_quoted in atoms])
        raise ValueError(f'{where}: unknown form ({form}). The known forms are (net 1 "GND"), (net 1) and (net "GND")')
    if net_name is not None:
        return net_name
    if len(atoms) == 2:
        return texts[1]
    return nets_by_id.get(int(first), "") if integer else first


def _extract_net_from_node(node, nets_by_id, inline_nets):
    """Return net name from a pad/segment/via/zone node across KiCad 6..10."""
    net = node.find("net")
    if net is None:
        nn = node.find("net_name")
        return nn.atom(1, "") if nn is not None else ""
    if len(net.items) >= 3 and not net.items[2].is_list:
        return net.items[2].value
    if len(net.items) >= 2 and not net.items[1].is_list:
        tok = net.items[1]
        if tok.quoted or inline_nets:
            # KiCad 10 stores `(net "GND")`; check numeric fallback if unquoted and in nets_by_id
            if not tok.quoted and tok.value.isdigit() and int(tok.value) in nets_by_id:
                return nets_by_id[int(tok.value)]
            return tok.value
        if tok.value.isdigit():
            return nets_by_id.get(int(tok.value), "")
        return tok.value
    return ""


def _parse_pad_shapes(pad_node, pad_x, pad_y, pad_rot, max_err_nm=OFF_BOARD_ARC_NM, dsn_err_nm=GRAPHIC_ARC_NM):
    """Compute pad shape metadata: world polygons (nm), offset (nm), drill info, and DSN descriptors."""
    shape_kind = pad_node.atom(3, "circle")
    sz = pad_node.find("size")
    w_nm = _mm_to_nm(sz.num(1)) if sz is not None else 0
    h_nm = _mm_to_nm(sz.num(2)) if sz is not None else 0

    drill_node = pad_node.find("drill")
    drill_w = drill_h = 0
    off_x = off_y = 0
    is_oval_drill = False
    if drill_node is not None:
        idx = 1
        if drill_node.atom(1) == "oval":
            is_oval_drill = True
            idx = 2
        if idx < len(drill_node.items) and not drill_node.items[idx].is_list:
            drill_w = _mm_to_nm(drill_node.num(idx))
            if idx + 1 < len(drill_node.items) and not drill_node.items[idx + 1].is_list:
                drill_h = _mm_to_nm(drill_node.num(idx + 1))
            else:
                drill_h = drill_w
        off = drill_node.find("offset")
        if off is not None:
            off_x = _mm_to_nm(off.num(1))
            off_y = _mm_to_nm(off.num(2))

    ox_w, oy_w = kicad_rotate(off_x, off_y, pad_rot)
    scx = int(round(pad_x + ox_w))
    scy = int(round(pad_y + oy_w))

    rratio_node = pad_node.find("roundrect_rratio")
    rratio = rratio_node.num(1, 0.25) if rratio_node is not None else 0.25
    chamf_ratio_node = pad_node.find("chamfer_ratio")
    chamf_ratio = chamf_ratio_node.num(1, 0.0) if chamf_ratio_node is not None else 0.0
    chamf_node = pad_node.find("chamfer")
    chamfers = tuple(c.value for c in chamf_node.items[1:] if not c.is_list) if chamf_node is not None else ()

    polys = []
    parts = []  # see _pad_parts()
    circle_strokes = []
    dsn_shapes = []  # list of ("circle", d_um, dx_um, dy_um) | ("rect", x0, y0, x1, y1) | ("path", w, x0, y0, x1, y1) | ("polygon", [(x, y)...])

    def add_primitive_shape(kind, local_w, local_h, local_cx=0, local_cy=0, stroke=0):
        # All local coords are in pad-local frame (Y-down), shifted by (off_x, off_y)
        cx_l = off_x + local_cx
        cy_l = off_y + local_cy
        rx_c, ry_c = kicad_rotate(cx_l, cy_l, pad_rot)
        wcx, wcy = int(round(pad_x + rx_c)), int(round(pad_y + ry_c))
        if kind != "trapezoid" and not (kind == "roundrect" and chamfers):
            parts.extend(_pad_parts(kind, local_w, local_h, rratio, (wcx, wcy), pad_rot))
        if kind == "circle":
            # KiCad 10.0.9 checks contact at the circle radius. Its export includes
            # half the stroke beyond it. Keep other nets clear of that extra copper.
            if stroke > 0:
                circle_strokes.append((wcx, wcy, local_w + stroke))
            poly = _circle_polygon_nm(wcx, wcy, (local_w + stroke) / 2.0, max_err_nm, outside=True)
            if poly:
                polys.append(poly)
            dsn_shapes.append(("circle", local_w / 1000.0, rx_c / 1000.0, -ry_c / 1000.0))
        elif kind == "rect":
            hw, hh = local_w / 2.0, local_h / 2.0
            local = [(-hw, -hh), (hw, -hh), (hw, hh), (-hw, hh)]
            wpts = _transform_local_pts_nm([(x + cx_l, y + cy_l) for x, y in local], pad_x, pad_y, pad_rot)
            polys.append(wpts)
            rel_um = [((px - pad_x) / 1000.0, -(py - pad_y) / 1000.0) for px, py in wpts]
            # Axis-aligned rect can use concise DSN rect, otherwise polygon
            if abs(pad_rot % 90.0) < 1e-6:
                xs = [p[0] for p in rel_um]
                ys = [p[1] for p in rel_um]
                dsn_shapes.append(("rect", min(xs), min(ys), max(xs), max(ys)))
            else:
                dsn_shapes.append(("polygon", rel_um))
        elif kind == "oval":
            local = _oval_local_nm(local_w, local_h, max_err_nm)
            wpts = _transform_local_pts_nm([(x + cx_l, y + cy_l) for x, y in local], pad_x, pad_y, pad_rot)
            if wpts:
                polys.append(wpts)
            minor = min(local_w, local_h)
            if local_w >= local_h:
                half = (local_w - local_h) / 2.0
                a_l, b_l = (-half + cx_l, cy_l), (half + cx_l, cy_l)
            else:
                half = (local_h - local_w) / 2.0
                a_l, b_l = (cx_l, -half + cy_l), (cx_l, half + cy_l)
            ax, ay = kicad_rotate(a_l[0], a_l[1], pad_rot)
            bx, by = kicad_rotate(b_l[0], b_l[1], pad_rot)
            dsn_shapes.append(("path", minor / 1000.0, ax / 1000.0, -ay / 1000.0, bx / 1000.0, -by / 1000.0))
        elif kind == "roundrect":
            local = _roundrect_local_nm(local_w, local_h, rratio, chamf_ratio, chamfers, max_err_nm)
            wpts = _transform_local_pts_nm([(x + cx_l, y + cy_l) for x, y in local], pad_x, pad_y, pad_rot)
            if wpts:
                polys.append(wpts)
                if chamfers:
                    parts.append(("polys", [wpts]))
                dsn_local = _roundrect_local_nm(local_w, local_h, rratio, chamf_ratio, chamfers, dsn_err_nm)
                dsn_wpts = _transform_local_pts_nm([(x + cx_l, y + cy_l) for x, y in dsn_local], pad_x, pad_y, pad_rot)
                rel_um = [((px - pad_x) / 1000.0, -(py - pad_y) / 1000.0) for px, py in dsn_wpts]
                dsn_shapes.append(("polygon", rel_um))
        elif kind == "trapezoid":
            delta = pad_node.find("rect_delta")
            dx = _mm_to_nm(delta.num(1)) / 2.0 if delta is not None else 0.0
            dy = _mm_to_nm(delta.num(2)) / 2.0 if delta is not None else 0.0
            hw, hh = local_w / 2.0, local_h / 2.0
            local = [(-hw + dy, -hh - dx), (hw - dy, -hh + dx), (hw + dy, hh - dx), (-hw - dy, hh + dx)]
            wpts = _transform_local_pts_nm([(x + cx_l, y + cy_l) for x, y in local], pad_x, pad_y, pad_rot)
            polys.append(wpts)
            parts.append(("polys", [wpts]))
            rel_um = [((px - pad_x) / 1000.0, -(py - pad_y) / 1000.0) for px, py in wpts]
            dsn_shapes.append(("polygon", rel_um))

    def add_custom_polygon(pr, points):
        polys.append(points)
        parts.append(("polys", [points]))
        rel_um = [((x - pad_x) / 1000.0, -(y - pad_y) / 1000.0) for x, y in points]
        dsn_shapes.append(("polygon", rel_um))
        # The stroke straddles the boundary. Keep the rounded corners, including on concave pads.
        width = _stroke_width_nm(pr)
        if width > 0 and _is_filled(pr):
            for i, a in enumerate(points):
                j = (i + 1) % len(points)
                b = points[j]
                parts.append(("round", (a, b, width / 2.0)))
                polys.append(_capsule_polygon_nm(a, b, width / 2.0, max_err_nm))
                dsn_shapes.append(("path", width / 1000.0, *rel_um[i], *rel_um[j]))

    if shape_kind == "custom":
        opts = pad_node.find("options")
        anchor = "rect"
        if opts is not None:
            anc = opts.find("anchor")
            if anc is not None:
                anchor = anc.atom(1, "rect")
        if w_nm > 0 and h_nm > 0:
            add_primitive_shape("circle" if anchor == "circle" else "rect", w_nm, h_nm)
        prims = pad_node.find("primitives")
        if prims is not None:
            for pr in prims.items[1:]:
                if not pr.is_list:
                    continue
                if pr.head == "gr_poly":
                    lpts = _parse_pts_nm(pr.find("pts"))
                    if len(lpts) >= 3:
                        wpts = _transform_local_pts_nm([(x + off_x, y + off_y) for x, y in lpts], pad_x, pad_y, pad_rot)
                        add_custom_polygon(pr, wpts)
                elif pr.head == "gr_line":
                    s, e = pr.find("start"), pr.find("end")
                    w = _stroke_width_nm(pr)
                    if s and e:
                        a = (_mm_to_nm(s.num(1)) + off_x, _mm_to_nm(s.num(2)) + off_y)
                        b = (_mm_to_nm(e.num(1)) + off_x, _mm_to_nm(e.num(2)) + off_y)
                        ax, ay = kicad_rotate(a[0], a[1], pad_rot)
                        bx, by = kicad_rotate(b[0], b[1], pad_rot)
                        pa = (int(round(pad_x + ax)), int(round(pad_y + ay)))
                        pb = (int(round(pad_x + bx)), int(round(pad_y + by)))
                        parts.append(("round", (pa, pb, w / 2.0)))
                        cpoly = _capsule_polygon_nm(pa, pb, max(w, 1000) / 2.0, max_err_nm)
                        if cpoly:
                            polys.append(cpoly)
                        dsn_shapes.append(("path", max(w, 1000) / 1000.0, ax / 1000.0, -ay / 1000.0, bx / 1000.0, -by / 1000.0))
                elif pr.head == "gr_arc":
                    points = [pr.find(k) for k in ("start", "mid", "end")]
                    if not all(points):
                        raise ValueError("custom pad arc needs start, mid and end")
                    local = [(_mm_to_nm(p.num(1)) + off_x, _mm_to_nm(p.num(2)) + off_y) for p in points]
                    a, mid, b = _transform_local_pts_nm(local, pad_x, pad_y, pad_rot)
                    width = _stroke_width_nm(pr) or DEFAULT_LINE_NM
                    arc = _Arc(a, mid, b, width / 2.0)
                    parts.append(("arc", arc))
                    for p, q in zip(arc.chords, arc.chords[1:]):
                        polys.append(_capsule_polygon_nm(p, q, arc.r, max_err_nm))
                        dsn_shapes.append(("path", width / 1000.0, (p[0] - pad_x) / 1000.0, (pad_y - p[1]) / 1000.0,
                                           (q[0] - pad_x) / 1000.0, (pad_y - q[1]) / 1000.0))
                elif pr.head == "gr_circle":
                    c, e = pr.find("center"), pr.find("end")
                    if c and e:
                        cx, cy = _mm_to_nm(c.num(1)), _mm_to_nm(c.num(2))
                        ex, ey = _mm_to_nm(e.num(1)), _mm_to_nm(e.num(2))
                        rad = math.hypot(ex - cx, ey - cy)
                        stroke = _stroke_width_nm(pr) if _is_filled(pr) else 0
                        add_primitive_shape("circle", 2.0 * rad, 2.0 * rad, cx, cy, stroke)
                elif pr.head == "gr_rect":
                    s, e = pr.find("start"), pr.find("end")
                    if s and e:
                        x0, y0 = _mm_to_nm(s.num(1)), _mm_to_nm(s.num(2))
                        x1, y1 = _mm_to_nm(e.num(1)), _mm_to_nm(e.num(2))
                        local = [(x0 + off_x, y0 + off_y), (x1 + off_x, y0 + off_y),
                                 (x1 + off_x, y1 + off_y), (x0 + off_x, y1 + off_y)]
                        wpts = _transform_local_pts_nm(local, pad_x, pad_y, pad_rot)
                        add_custom_polygon(pr, wpts)
    else:
        if w_nm > 0 and h_nm > 0:
            add_primitive_shape(shape_kind if shape_kind in ("circle", "rect", "oval", "roundrect", "trapezoid") else "rect",
                                w_nm, h_nm)

    # Hole endpoints for HR_PAD_V1 local pad clearances
    hole_seg = None
    if drill_w > 0:
        minor = min(drill_w, drill_h) if drill_h > 0 else drill_w
        if is_oval_drill and drill_h > 0 and abs(drill_w - drill_h) > 1:
            if drill_w > drill_h:
                half = (drill_w - drill_h) / 2.0
                a_l, b_l = (-half, 0.0), (half, 0.0)
            else:
                half = (drill_h - drill_w) / 2.0
                a_l, b_l = (0.0, -half), (0.0, half)
            ax, ay = kicad_rotate(a_l[0], a_l[1], pad_rot)
            bx, by = kicad_rotate(b_l[0], b_l[1], pad_rot)
            hole_seg = (minor, (int(round(pad_x + ax)), int(round(pad_y + ay))),
                        (int(round(pad_x + bx)), int(round(pad_y + by))))
        else:
            hole_seg = (minor, (pad_x, pad_y), (pad_x, pad_y))

    return {
        "shape_kind": shape_kind,
        "size_nm": (w_nm, h_nm),
        "shape_center_nm": (scx, scy),
        "offset_nm": (off_x, off_y),
        "drill_nm": (drill_w, drill_h),
        "hole_seg": hole_seg,
        "polys": polys,
        "parts": parts,
        "bbox": _bbox_of_polys(polys),
        "dsn_shapes": dsn_shapes,
        "circle_strokes": circle_strokes,
    }


def _graphic_to_polygons_nm(node, fx=0, fy=0, frot=0.0, error_nm=GRAPHIC_ARC_NM):
    """Convert a board (`gr_*`) or footprint (`fp_*` / `property`) graphic into world nm polygons."""
    tag = node.head
    is_fp = tag.startswith("fp_") or tag == "property"

    def to_world(x_nm, y_nm):
        if not is_fp:
            return (int(round(x_nm)), int(round(y_nm)))
        rx, ry = kicad_rotate(x_nm, y_nm, frot)
        return (int(round(fx + rx)), int(round(fy + ry)))

    filled = _is_filled(node)
    sw = _stroke_width_nm(node)
    if sw <= 0:
        sw = 0 if filled else DEFAULT_LINE_NM
    half_sw = sw / 2.0

    def with_outline(corners):
        """The filled area, if any, and its stroke. Inflate a filled convex polygon into one ring."""
        if filled and sw > 0:
            inflated = _inflate_convex_polygon_nm(corners, half_sw, error_nm)
            if inflated is not None:
                return [inflated]
        polys = [corners] if filled else []
        if sw:
            polys += [_capsule_polygon_nm(a, b, half_sw, error_nm) for a, b in zip(corners, corners[1:] + corners[:1])
                      if a != b]
        return polys

    if tag in ("gr_poly", "fp_poly"):
        pts = [to_world(x, y) for x, y in _parse_pts_nm(node.find("pts"))]
        return with_outline(pts) if len(pts) >= 3 else []

    if tag in ("gr_rect", "fp_rect"):
        s, e = node.find("start"), node.find("end")
        if not (s and e):
            return []
        x0, y0 = _mm_to_nm(s.num(1)), _mm_to_nm(s.num(2))
        x1, y1 = _mm_to_nm(e.num(1)), _mm_to_nm(e.num(2))
        return with_outline([to_world(x, y) for x, y in ((x0, y0), (x1, y0), (x1, y1), (x0, y1))])

    if tag in ("gr_line", "fp_line"):
        s, e = node.find("start"), node.find("end")
        if not (s and e):
            return []
        a = to_world(_mm_to_nm(s.num(1)), _mm_to_nm(s.num(2)))
        b = to_world(_mm_to_nm(e.num(1)), _mm_to_nm(e.num(2)))
        c = _capsule_polygon_nm(a, b, half_sw, error_nm)
        return [c] if c else []

    if tag in ("gr_curve", "fp_curve"):
        pts = node.find("pts")
        if not pts or len(pts.items) != 5 or len(pts.find_all("xy")) != 4:
            return []
        controls = [to_world(x, y) for x, y in _parse_pts_nm(pts)]
        path = curve_points(*controls, error_nm)
        return [_capsule_polygon_nm(a, b, half_sw, error_nm) for a, b in zip(path, path[1:])]

    if tag in ("gr_arc", "fp_arc"):
        s, m, e = node.find("start"), node.find("mid"), node.find("end")
        if not (s and m and e):
            return []
        a = to_world(_mm_to_nm(s.num(1)), _mm_to_nm(s.num(2)))
        mid = to_world(_mm_to_nm(m.num(1)), _mm_to_nm(m.num(2)))
        b = to_world(_mm_to_nm(e.num(1)), _mm_to_nm(e.num(2)))
        pts = _arc_points_nm(a, mid, b, error_nm)
        polys = []
        for p0, p1 in zip(pts, pts[1:]):
            c = _capsule_polygon_nm(p0, p1, half_sw, error_nm)
            if c:
                polys.append(c)
        return polys

    if tag in ("gr_circle", "fp_circle"):
        c, e = node.find("center"), node.find("end")
        if not (c and e):
            return []
        cw = to_world(_mm_to_nm(c.num(1)), _mm_to_nm(c.num(2)))
        ew = to_world(_mm_to_nm(e.num(1)), _mm_to_nm(e.num(2)))
        rad = math.hypot(ew[0] - cw[0], ew[1] - cw[1])
        if filled or rad <= half_sw:
            poly = _circle_polygon_nm(cw[0], cw[1], rad + half_sw, error_nm, outside=True)
            return [poly] if poly else []
        # Stroked hollow circle: emit one fractured annulus polygon as KiCad 10.0.9 does.
        poly = _annulus_polygon_nm(cw[0], cw[1], rad + half_sw, rad - half_sw, error_nm)
        return [poly] if poly else []

    if tag in ("gr_text", "gr_text_box", "fp_text", "property"):
        if tag == "gr_text_box":
            s, e = node.find("start"), node.find("end")
            if s and e:
                x0, y0 = _mm_to_nm(s.num(1)), _mm_to_nm(s.num(2))
                x1, y1 = _mm_to_nm(e.num(1)), _mm_to_nm(e.num(2))
                return [[to_world(x, y) for x, y in ((x0, y0), (x1, y0), (x1, y1), (x0, y1))]]
        if tag == "gr_text":
            text = node.atom(1, "")
        else:
            text = node.atom(2, "")
        if not text.strip():
            return []
        tx, ty, trot = _parse_at(node)
        eff = node.find("effects")
        sx = sy = 1_000_000  # 1 mm default
        thick = 150_000
        justify = set()
        if eff is not None:
            font = eff.find("font")
            if font is not None:
                sz = font.find("size")
                if sz is not None:
                    sx = _mm_to_nm(sz.num(1, 1.0))
                    sy = _mm_to_nm(sz.num(2, 1.0))
                th = font.find("thickness")
                if th is not None:
                    thick = _mm_to_nm(th.num(1, 0.15))
            jst = eff.find("justify")
            if jst is not None:
                justify = {c.value for c in jst.items[1:] if not c.is_list}
        lines = text.splitlines() or [text]
        max_chars = max((len(l) for l in lines), default=1)
        # Conservative bounding box around KiCad's stroke font (glyph advance ~0.85 * sx,
        # descender/ascender + stroke padding so tracks never violate copper text clearance).
        pad_nm = thick + int(0.15 * max(sx, sy))
        width_nm = int(max_chars * sx * 0.92) + 2 * pad_nm
        line_pitch = int(sy * 1.55)
        height_nm = int(sy + (len(lines) - 1) * line_pitch) + 2 * pad_nm
        if "left" in justify:
            x0, x1 = -pad_nm, width_nm - pad_nm
        elif "right" in justify:
            x0, x1 = -width_nm + pad_nm, pad_nm
        else:
            x0, x1 = -width_nm / 2.0, width_nm / 2.0
        if "top" in justify:
            y0, y1 = -pad_nm, height_nm - pad_nm
        elif "bottom" in justify:
            y0, y1 = -height_nm + pad_nm, pad_nm
        else:
            y0, y1 = -height_nm / 2.0, height_nm / 2.0
        # For mirror text (e.g. B.Cu), horizontal justification flips.
        if "mirror" in justify and ("left" in justify or "right" in justify):
            x0, x1 = -x1, -x0
        world_origin = to_world(tx, ty)
        # Footprint text rotation is stored in board frame in KiCad; board text is in board frame.
        corners = [(x0, y0), (x1, y0), (x1, y1), (x0, y1)]
        return [_transform_local_pts_nm(corners, world_origin[0], world_origin[1], trot)]

    return []


def _netted_shape_polys(node):
    """The copper of a board graphic, with the outline stroke that _graphic_to_polygons_nm leaves out."""
    polys = _graphic_to_polygons_nm(node)
    if node.head not in ("gr_poly", "gr_rect") or len(polys) != 1:
        return polys
    r = _stroke_width_nm(node) / 2.0
    ring = polys[0]
    stroke = [_capsule_polygon_nm(a, b, r) for a, b in zip(ring, ring[1:] + ring[:1])] if r > 0 else []
    return (polys if _is_filled(node) else []) + stroke


def _chain_edge_cuts(closed_rings, open_polylines, tol_nm=_CHAIN_TOL_NM, *, gaps=None, bounds=None):
    """Chain open Edge.Cuts segments/arcs into closed rings and classify (outers, holes)."""
    rings = [list(r) for r in closed_rings if len(r) >= 3]
    remaining = [list(p) for p in open_polylines if len(p) >= 2]

    def dist(a, b):
        return math.hypot(a[0] - b[0], a[1] - b[1])

    while remaining:
        chain = remaining.pop(0)
        progressed = True
        while progressed:
            progressed = False
            if len(chain) >= 3 and dist(chain[0], chain[-1]) <= tol_nm:
                break
            best_idx = -1
            best_d = tol_nm + 1.0
            best_mode = None  # ("end_start", "end_end", "start_end", "start_start")
            for idx, seg in enumerate(remaining):
                for mode, p_a, p_b in (
                    ("end_start", chain[-1], seg[0]),
                    ("end_end", chain[-1], seg[-1]),
                    ("start_end", chain[0], seg[-1]),
                    ("start_start", chain[0], seg[0]),
                ):
                    d = dist(p_a, p_b)
                    if d < best_d:
                        best_d = d
                        best_idx = idx
                        best_mode = mode
                        if d == 0.0:
                            break
                if best_d == 0.0:
                    break
            if best_idx >= 0 and best_d <= tol_nm:
                seg = remaining.pop(best_idx)
                if best_mode == "end_start":
                    chain.extend(seg[1:])
                elif best_mode == "end_end":
                    chain.extend(reversed(seg[:-1]))
                elif best_mode == "start_end":
                    chain = seg[:-1] + chain
                else:
                    chain = list(reversed(seg[1:])) + chain
                progressed = True
        if len(chain) >= 3 and dist(chain[0], chain[-1]) <= tol_nm:
            if chain[0] == chain[-1]:
                chain = chain[:-1]
            if len(chain) >= 3:
                rings.append(chain)
        elif gaps is not None:
            gaps.append((chain[0], chain[-1]))

    # KiCad exports the bounding rectangle for a malformed outline. Do not turn
    # an interior cutout into the board when the open chain is the outer edge.
    if gaps and bounds:
        box = _bbox_of_polys(rings)
        if not box or any(not (box[0] <= x <= box[2] and box[1] <= y <= box[3])
                          for chain in open_polylines for x, y in chain):
            x0, y0, x1, y1 = bounds
            rings.append([(x0, y0), (x1, y0), (x1, y1), (x0, y1)])

    # Deduplicate closing vertex if present
    clean = []
    for r in rings:
        pts = list(r)
        if len(pts) >= 2 and pts[0] == pts[-1]:
            pts.pop()
        if len(pts) >= 3:
            clean.append(pts)

    # Classify outers vs holes by nesting depth
    outers, holes = [], []
    for i, r in enumerate(clean):
        depth = 0
        probe = r[0]
        for j, other in enumerate(clean):
            if i == j:
                continue
            if _point_in_ring(probe, other):
                depth += 1
        if depth % 2 == 0:
            outers.append(r)
        else:
            holes.append(r)
    return outers, holes


def _collect_edge_cuts(root):
    """Extract (outers, holes, heads of unreadable shapes) from board and footprint Edge.Cuts drawings.

    The rings are in nm. A chord is at most GRAPHIC_ARC_NM from its arc or curve. This is less than
    the 10 um that the router adds to the edge clearance, so copper cannot use the difference.
    """
    closed = []
    opens = []
    bounds = []
    skipped = []

    def take_node(node, fx=0, fy=0, frot=0.0, is_fp=False):
        layer = node.find("layer")
        shape = outline_shape(plain_node(node)) if layer is not None and layer.atom(1) == "Edge.Cuts" else None
        if shape is None:
            return

        def tw(p):
            x, y = _nm(p)
            if not is_fp:
                return x, y
            rx, ry = kicad_rotate(x, y, frot)
            return (int(round(fx + rx)), int(round(fy + ry)))

        kind, parts = shape
        points = []
        for part, *p in parts:
            p = [tw(v) for v in p]
            if part == "circle":
                (cx, cy), (ex, ey) = p
                dx, dy = ex - cx, ey - cy
                rad = math.hypot(dx, dy)
                points = _circle_polygon_nm(cx, cy, rad, OFF_BOARD_ARC_NM, outside=False)
                if rad * (1 - math.cos(math.pi / max(len(points), 1))) > GRAPHIC_ARC_NM:
                    # The limit of 128 chords is too low for this circle, so use two half circles.
                    left, right = (cx - dx, cy - dy), (ex, ey)
                    points = (_arc_points_nm(right, (cx - dy, cy + dx), left, GRAPHIC_ARC_NM)
                              + _arc_points_nm(left, (cx + dy, cy - dx), right, GRAPHIC_ARC_NM)[1:-1])
                continue
            step = p
            if part == "arc":
                step = _arc_points_nm(*p, GRAPHIC_ARC_NM)
            elif part == "curve":
                step = [(int(round(x)), int(round(y))) for x, y in curve_points(*p, GRAPHIC_ARC_NM)]
            points += step[1:] if points and points[-1] == step[0] else step
        if kind == "open":
            if len(points) > 2 or points[0] != points[-1]:  # a line without length has no effect
                opens.append(points)
                half = _stroke_width_nm(node) // 2
                x0, y0, x1, y1 = _bbox_of_polys([points])
                bounds.append([(x0 - half, y0 - half), (x1 + half, y1 + half)])
        elif len(points) >= 3:
            closed.append(points)
        else:
            skipped.append(node.head)

    for child in root.items[1:]:
        if not child.is_list:
            continue
        if child.head in ("footprint", "module"):
            fx, fy, frot = _parse_at(child)
            for fc in child.items[1:]:
                if fc.is_list:
                    take_node(fc, fx, fy, frot, is_fp=True)
        else:
            take_node(child)

    gaps = []
    outer, holes = _chain_edge_cuts(closed, opens, gaps=gaps, bounds=_bbox_of_polys(bounds + closed))
    return outer, holes, skipped, gaps


def _footprint_reference(fp_node):
    for c in fp_node.items[1:]:
        if not c.is_list:
            continue
        if c.head == "property" and c.atom(1) == "Reference":
            return c.atom(2, "")
        if c.head == "fp_text" and c.atom(1) == "reference":
            return c.atom(2, "")
    return ""


def _footprint_value(fp_node):
    for c in fp_node.items[1:]:
        if not c.is_list:
            continue
        if c.head == "property" and c.atom(1) == "Value":
            return c.atom(2, "")
        if c.head == "fp_text" and c.atom(1) == "value":
            return c.atom(2, "")
    return ""


def _footprint_allows_mask_bridges(fp_node):
    attr = fp_node.find("attr")
    if attr is not None:
        if any(not c.is_list and c.value == "allow_soldermask_bridges" for c in attr.items[1:]):
            return True
    for c in fp_node.items[1:]:
        if c.is_list and c.head == "allow_soldermask_bridges":
            return c.atom(1, "yes") != "no"
    return False


def _zone_is_temporary_keepout(zone_node):
    name_n = zone_node.find("name")
    if name_n is None:
        return False
    name = name_n.atom(1, "")
    if not name.startswith(TMP_KEEPOUT + ":"):
        return False
    uid_n = zone_node.find("uuid") or zone_node.find("tstamp")
    if uid_n is None:
        return True
    return name == TMP_KEEPOUT + ":" + uid_n.atom(1, "")


def _zone_keepout_flags(zone_node):
    """Return (is_rule_area, disallow_tracks, disallow_vias)."""
    ko = zone_node.find("keepout")
    if ko is None:
        return False, False, False
    tracks = ko.find("tracks")
    vias = ko.find("vias")
    no_tracks = tracks is not None and tracks.atom(1) == "not_allowed"
    no_vias = vias is not None and vias.atom(1) == "not_allowed"
    return True, no_tracks, no_vias


def _zone_forbids_copperpour(zone_node):
    """True when a KiCad rule area forbids copper pours (`copperpour not_allowed`)."""
    ko = zone_node.find("keepout")
    if ko is None:
        return False
    cp = ko.find("copperpour")
    return cp is not None and cp.atom(1) == "not_allowed"


def _is_round_keepout(shape_kind, size_nm, drill_nm, cu_layers):
    """True for a round pad that KiCad's DSN export writes as a keepout around its hole.

    Such a pad has no copper ring, or is on no copper layer. The rule is of the shape and not of
    the pad type, so a plated pad with no ring is a keepout too (measured with KiCad 10.0.9)."""
    return shape_kind == "circle" and (drill_nm[0] >= size_nm[0] or not cu_layers)


def hole_keepout_nm(drill_nm, hole_clearance_nm, class_clearance_nm):
    """Diameter of the DSN keepout around a hole that has no copper ring, or 0 for no keepout.

    KiCad's own circle contains the full hole clearance, but a router adds the clearance of its net
    class to a keepout. The sum closes paths that KiCad permits (plan item 384). So the circle has
    only the part of the hole clearance that the smallest net class does not give. The HR_PAD_V1
    record of the hole gives HyperRoute the exact rule. A pad without a drill has no hole."""
    return drill_nm + 2 * max(0, hole_clearance_nm - class_clearance_nm) if drill_nm > 0 else 0


def mask_bridges_ignored(pro):
    """True if the project tells KiCad to ignore solder mask bridges. Then no copper at a mask
    opening is an error, and a mask keepout only closes paths (plan item 384)."""
    node = pro
    for key in ("board", "design_settings", "rule_severities"):
        node = node.get(key) if isinstance(node, dict) else None
    return isinstance(node, dict) and node.get("solder_mask_bridge") == "ignore"


def _zone_layers(zone_node, copper_canonical):
    ln = zone_node.find("layers")
    if ln is not None:
        pats = [c.value for c in ln.items[1:] if not c.is_list]
        return [l for l in _expand_layers(pats, copper_canonical) if l in copper_canonical]
    l1 = zone_node.find("layer")
    if l1 is not None:
        return [l for l in _expand_layers([l1.atom(1)], copper_canonical) if l in copper_canonical]
    return []


def _zone_rings(zone_node):
    """The outline and the cutouts of a zone, with the rules of KiCad 10.0.9: the first polygon that has
    points is the outline, and each later polygon is a cutout. A cutout without an area has no effect.
    The points in the file select the outline, and not the ring that this function makes from them."""
    rings = []
    for polygon in zone_node.find_all("polygon"):
        pts = polygon.find("pts")
        points = [c for c in pts.items[1:] if c.is_list and c.head in ("xy", "arc")] if pts is not None else []
        if not points:
            continue
        if rings:
            for c in points:
                for p in [c] if c.head == "xy" else [c.find(k) for k in ("start", "mid", "end")]:
                    _check_cutout_point(p)
        rings.append(_parse_pts_nm(pts))
    return (rings[0] if rings else []), [r for r in rings[1:] if len(r) >= 3]


def _check_cutout_point(node):
    """num() gives 0.0 for a value that is missing or is not a number. That moves the edge of a cutout."""
    try:
        float(node.atom(1)), float(node.atom(2))
    except (AttributeError, ValueError):
        raise ValueError("incomplete point in a KiCad zone cutout") from None


def _join_cutouts(outline, cutouts):
    """One ring for an outline with cutouts. A horizontal bridge in the copper joins each cutout."""
    ring = list(outline)
    for cut in sorted(cutouts, key=max, reverse=True):
        k = cut.index(max(cut))
        x, y = cut[k]
        hits = [(a[0] + (y - a[1]) * (b[0] - a[0]) / (b[1] - a[1]), i)
                for i, (a, b) in enumerate(zip(ring, ring[1:] + ring[:1])) if (a[1] > y) != (b[1] > y)]
        hits = [h for h in hits if h[0] >= x]
        if hits:
            bridge_x, i = min(hits)
            ring[i + 1:i + 1] = [(bridge_x, y), *cut[k:], *cut[:k + 1], (bridge_x, y)]
    return ring


def _footprint_rule_areas(fp_node, copper_canonical):
    """The rule areas inside a footprint that restrict tracks or vias. The file gives their
    outlines in board coordinates, unlike the footprint's pads."""
    areas = []
    for zone in fp_node.find_all("zone"):
        is_rule, no_tracks, no_vias = _zone_keepout_flags(zone)
        outline, cutouts = _zone_rings(zone)
        if is_rule and (no_tracks or no_vias) and len(outline) >= 3:
            areas.append({"kind": _keepout_kind(no_tracks, no_vias), "outline": outline,
                          "cutouts": cutouts,
                          "layers": _zone_layers(zone, copper_canonical)})
    return areas


def _keepout_kind(no_tracks, no_vias):
    """The Specctra keepout of a rule area that restricts tracks, vias or both."""
    return "keepout" if no_tracks and no_vias else "wire_keepout" if no_tracks else "via_keepout"


def _parse_net_classes(pro, board_nets):
    """Resolve KiCad `.kicad_pro` net classes -> (default_class, {net_name: class_dict}, all_classes)."""
    ns = pro.get("net_settings", {}) if isinstance(pro, dict) else {}
    raw_classes = ns.get("classes") or []
    classes_by_name = {}

    # A class takes the values that it does not give from the Default class, as in KiCad.
    default_mm = dict(DEFAULT_CLASS_MM)
    for c in raw_classes:
        if c.get("name") == "Default":
            default_mm.update((key, c[key]) for key in DEFAULT_CLASS_MM if key in c)

    def class_rules(name, c):
        rules = {key + "_um": float(c.get(key, mm)) * 1000.0 for key, mm in default_mm.items()}
        return dict(rules, name=name, priority=c.get("priority", 2147483647))

    # KiCad migrates net settings through version 2 by replacing the pattern list
    # with the classes' member lists. Direct assignments still apply.
    legacy = (ns.get("meta") or {}).get("version") in (0, 1, 2)
    patterns = [] if legacy else ns.get("netclass_patterns") or []
    for index, c in enumerate(raw_classes):
        name = c.get("name")
        if not name:
            continue
        classes_by_name[name] = class_rules(name, c)
        if legacy and name != "Default":
            classes_by_name[name]["priority"] = index
            classes_by_name[name]["legacy"] = True
            patterns.extend({"netclass": name, "pattern": net} for net in c.get("nets") or []
                            if isinstance(net, str))
    default_cls = classes_by_name.setdefault("Default", class_rules("Default", {}))

    assignments = ns.get("netclass_assignments") or {}

    def match_pattern(net_name, pat):
        if not pat:
            return False
        if pat == net_name or fnmatch.fnmatchcase(net_name, pat):
            return True
        # KiCad also allows regular expressions in netclass_patterns when enclosed or using regex syntax
        try:
            if re.fullmatch(pat, net_name):
                return True
        except re.error:
            pass
        return False

    net_to_classes = {}
    for net_name in board_nets:
        matched = []
        direct = assignments.get(net_name)
        if isinstance(direct, str) and direct in classes_by_name:
            matched.append(direct)
        elif isinstance(direct, list):
            for cname in direct:
                if cname in classes_by_name and cname not in matched:
                    matched.append(cname)
        for entry in patterns:
            cname = entry.get("netclass")
            pat = entry.get("pattern", "")
            if cname in classes_by_name and match_pattern(net_name, pat) and cname not in matched:
                matched.append(cname)
        non_default = [c for c in matched if c != "Default"]
        if legacy:
            non_default.sort(key=lambda name: classes_by_name[name]["priority"])
        net_to_classes[net_name] = non_default if non_default else ["Default"]

    return default_cls, net_to_classes, classes_by_name


def parse_board(text, board_path=None):
    """Parse a `.kicad_pcb` text (and optional sibling `.kicad_pro`) into a structured dict."""
    roots = parse_sexpr(text)
    if not roots or roots[0].head != "kicad_pcb":
        raise ValueError("not a KiCad .kicad_pcb file")
    root = roots[0]

    versions = root.find_all("version")
    if len(versions) > 1:
        raise ValueError("duplicate board version")
    if versions:
        ver_n = versions[0]
        raw_ver = ver_n.atom(1, "")
        if len(ver_n.items) != 2 or ver_n.items[1].is_list or ver_n.items[1].quoted or not (raw_ver.isascii() and raw_ver.isdigit()):
            raise ValueError(f"invalid board version '{raw_ver}'")
        version = int(raw_ver)
        if version == KICAD1099_NIGHTLY_BOARD_VERSION:
            raise ValueError(
                f"unsupported board version {version} (KiCad 10.99 nightly or 11.0.0-rc1; maximum "
                f"{KICAD10_MAX_BOARD_VERSION}); convert the file with kicad-cli pcb downgrade"
            )
        if version > KICAD10_MAX_BOARD_VERSION:
            raise ValueError(
                f"unsupported board version {version} (maximum {KICAD10_MAX_BOARD_VERSION}); "
                "convert the file with kicad-cli pcb downgrade"
            )
    else:
        version = 20240101

    # Layers
    layers_node = root.find("layers")
    copper_layers = []  # [{"id", "canonical", "type", "dsn_name", "is_power"}]
    all_layer_aliases = {}
    if layers_node is not None:
        for entry in layers_node.items[1:]:
            if not entry.is_list or len(entry.items) < 3:
                continue
            lid = int(entry.num(0, -1))
            canon = entry.atom(1)
            ltype = entry.atom(2)
            alias = entry.atom(3, "")
            dsn_name = alias if alias else canon
            all_layer_aliases[canon] = dsn_name
            # Match the native reader. A User.* drawing layer can have type signal.
            if canon.endswith(".Cu"):
                copper_layers.append({
                    "id": lid,
                    "canonical": canon,
                    "type": ltype,
                    "dsn_name": dsn_name,
                    "is_power": ltype == "power",
                })
    copper_layers.sort(key=_copper_sort_key)
    copper_canonical = [l["canonical"] for l in copper_layers]
    canonical_to_dsn = {l["canonical"]: l["dsn_name"] for l in copper_layers}
    # An exported display name can match another layer's canonical name.
    # Use canonical names only as a fallback for names absent from the DSN.
    dsn_to_canonical = {name: name for name in copper_canonical}
    for l in copper_layers:
        dsn_to_canonical[l["dsn_name"]] = l["canonical"]

    # Nets
    nets_by_id = {}
    nets_by_name = {}
    top_net_nodes = root.find_all("net")
    for nn in top_net_nodes:
        if len(nn.items) >= 3 and nn.atom(1).isdigit():
            nid = int(nn.atom(1))
            nname = nn.atom(2)
            nets_by_id[nid] = nname
            nets_by_name[nname] = nid
    inline_nets = version >= 20260000 or not top_net_nodes

    # Design settings from (setup ...) and .kicad_pro
    pro = _read_project_json(board_path)
    setup_n = root.find("setup")
    board_rules = pro.get("board", {}).get("design_settings", {}).get("rules", {}) if isinstance(pro, dict) else {}

    def _rule_nm(pro_key, setup_key=None, default_mm=0.0):
        if pro_key in board_rules and board_rules[pro_key] is not None:
            return _mm_to_nm(board_rules[pro_key])
        if setup_key and setup_n is not None:
            sn = setup_n.find(setup_key)
            if sn is not None:
                return _mm_to_nm(sn.num(1, default_mm))
        return _mm_to_nm(default_mm)

    def _setup_nm(setup_key, default_mm=0.0):
        if setup_n is not None:
            sn = setup_n.find(setup_key)
            if sn is not None:
                return _mm_to_nm(sn.num(1, default_mm))
        return _mm_to_nm(default_mm)

    sm_to_cu_nm = _rule_nm("solder_mask_to_copper_clearance", "solder_mask_to_copper_clearance", 0.0)
    # KiCad 10.0.9 reads board solder-mask minimum width and expansion from (setup ...), not .kicad_pro.
    sm_min_web_nm = _setup_nm("solder_mask_min_width", 0.0)
    sm_expansion_nm = _setup_nm("pad_to_mask_clearance", 0.0)
    min_clearance_nm = _rule_nm("min_clearance", None, 0.0)
    hole_clearance_nm = _rule_nm("min_hole_clearance", None, DEFAULT_HOLE_CLEARANCE_MM)
    max_error_nm = _rule_nm("max_error", "max_error", 0.005)
    if max_error_nm <= 0:
        max_error_nm = GRAPHIC_ARC_NM
    via_defaults = _board_via_defaults(setup_n, version)
    tent_front = via_defaults["tenting", "front"]
    tent_back = via_defaults["tenting", "back"]

    # Footprints and pads
    footprints = []
    all_pads = []
    net_order = [n for _, n in sorted(nets_by_id.items()) if n]
    seen_nets = set(net_order)
    for child in root.items[1:]:
        if not child.is_list or child.head not in ("footprint", "module"):
            continue
        fx, fy, frot = _parse_at(child)
        layer_n = child.find("layer")
        fp_layer = layer_n.atom(1, "F.Cu") if layer_n is not None else "F.Cu"
        ref = _footprint_reference(child)
        val = _footprint_value(child)
        lib_id = child.atom(1, "")
        allow_sm_bridges = _footprint_allows_mask_bridges(child)
        fp_clr_n = child.find("clearance")
        fp_clr_nm = _mm_to_nm(fp_clr_n.num(1, 0.0)) if fp_clr_n is not None else 0
        fp_sm_n = child.find("solder_mask_margin")
        fp_sm_exp_nm = _mm_to_nm(fp_sm_n.num(1, 0.0)) if fp_sm_n is not None else sm_expansion_nm
        fp_pads = []
        pin_seen = defaultdict(int)
        for pnode in child.find_all("pad"):
            pnum = pnode.atom(1, "")
            ptype = pnode.atom(2, "thru_hole")
            px_l, py_l, prot = _parse_at(pnode)
            rx, ry = kicad_rotate(px_l, py_l, frot)
            wx, wy = int(round(fx + rx)), int(round(fy + ry))
            ln = pnode.find("layers")
            raw_layers = [c.value for c in ln.items[1:] if not c.is_list] if ln is not None else []
            exp_layers = _expand_layers(raw_layers, copper_canonical)
            # A plated barrel spans the stack even if the file only names the outer layers.
            # Other pads retain all their physical copper, in stack order.
            cu_layers = [l for l in copper_canonical if ptype == "thru_hole" or l in exp_layers]
            mask_layers = [l for l in exp_layers if l in ("F.Mask", "B.Mask")]
            net_name = _extract_net_from_node(pnode, nets_by_id, inline_nets)
            if net_name and net_name not in seen_nets:
                seen_nets.add(net_name)
                net_order.append(net_name)
            uid_n = pnode.find("uuid") or pnode.find("tstamp")
            uid = uid_n.atom(1, "") if uid_n is not None else ""
            lclr_n = pnode.find("clearance")
            pad_clr_nm = _mm_to_nm(lclr_n.num(1, 0.0)) if lclr_n is not None else 0
            local_clr_nm = pad_clr_nm if pad_clr_nm > 0 else fp_clr_nm
            sm_exp_n = pnode.find("solder_mask_margin")
            pad_sm_exp_nm = _mm_to_nm(sm_exp_n.num(1, 0.0)) if sm_exp_n is not None else fp_sm_exp_nm
            prop_n = pnode.find("property")
            pad_prop = prop_n.atom(1, "") if prop_n is not None else ""
            shape_info = _parse_pad_shapes(pnode, wx, wy, prot, dsn_err_nm=max_error_nm)

            round_keepout = _is_round_keepout(shape_info["shape_kind"], shape_info["size_nm"],
                                              shape_info["drill_nm"], cu_layers)

            # Unique pin id inside image (KiCad appends @1, @2 for duplicate pin numbers, and
            # counts only the pads that it writes as pins)
            if pnum and cu_layers and not round_keepout:
                occ = pin_seen[pnum]
                pin_seen[pnum] += 1
                dsn_pin = pnum if occ == 0 else f"{pnum}@{occ}"
            else:
                dsn_pin = ""

            pad_rec = {
                "node": pnode,
                "ref": ref,
                "number": pnum,
                "dsn_pin": dsn_pin,
                "type": ptype,
                "pos_nm": (wx, wy),
                "rot_deg": prot,
                "cu_layers": cu_layers,
                "round_keepout": round_keepout,
                "mask_layers": mask_layers,
                "net": net_name,
                "uuid": uid,
                "local_clearance_nm": local_clr_nm,
                "solder_mask_expansion_nm": pad_sm_exp_nm,
                "has_custom_sm_margin": (sm_exp_n is not None or fp_sm_n is not None),
                "property": pad_prop,
                "shape": shape_info,
            }
            fp_pads.append(pad_rec)
            all_pads.append(pad_rec)

        footprints.append({
            "node": child,
            "lib_id": lib_id,
            "ref": ref,
            "value": val,
            "layer": fp_layer,
            "pos_nm": (fx, fy),
            "rot_deg": frot,
            "allow_sm_bridges": allow_sm_bridges,
            "pads": fp_pads,
            "rule_areas": _footprint_rule_areas(child, copper_canonical),
        })

    # Tracks and vias
    tracks = []
    vias = []
    for child in root.items[1:]:
        if not child.is_list:
            continue
        if child.head == "segment":
            s, e = child.find("start"), child.find("end")
            w, l = child.find("width"), child.find("layer")
            if not (s and e and w and l):
                continue
            net_name = _extract_net_from_node(child, nets_by_id, inline_nets)
            if net_name:
                seen_nets.add(net_name)
            tracks.append({
                "kind": "segment",
                "node": child,
                "start_nm": (_mm_to_nm(s.num(1)), _mm_to_nm(s.num(2))),
                "end_nm": (_mm_to_nm(e.num(1)), _mm_to_nm(e.num(2))),
                "width_nm": _mm_to_nm(w.num(1)),
                "layer": l.atom(1),
                "net": net_name,
                "locked": _is_locked(child),
            })
        elif child.head == "arc":
            s, m, e = child.find("start"), child.find("mid"), child.find("end")
            w, l = child.find("width"), child.find("layer")
            if not (s and m and e and w and l):
                continue
            net_name = _extract_net_from_node(child, nets_by_id, inline_nets)
            if net_name:
                seen_nets.add(net_name)
            tracks.append({
                "kind": "arc",
                "node": child,
                "start_nm": (_mm_to_nm(s.num(1)), _mm_to_nm(s.num(2))),
                "mid_nm": (_mm_to_nm(m.num(1)), _mm_to_nm(m.num(2))),
                "end_nm": (_mm_to_nm(e.num(1)), _mm_to_nm(e.num(2))),
                "width_nm": _mm_to_nm(w.num(1)),
                "layer": l.atom(1),
                "net": net_name,
                "locked": _is_locked(child),
            })
        elif child.head == "via":
            at = child.find("at")
            sz = child.find("size")
            dr = child.find("drill")
            ln = child.find("layers")
            if not (at and sz):
                continue
            net_name = _extract_net_from_node(child, nets_by_id, inline_nets)
            if net_name:
                seen_nets.add(net_name)
            v_layers = [c.value for c in ln.items[1:] if not c.is_list] if ln is not None else [copper_canonical[0], copper_canonical[-1]]
            via_prot = _read_via_protection(child, dict(via_defaults))
            vias.append({
                "node": child,
                "pos_nm": (_mm_to_nm(at.num(1)), _mm_to_nm(at.num(2))),
                "size_nm": _mm_to_nm(sz.num(1)),
                "drill_nm": _mm_to_nm(dr.num(1)) if dr is not None else 0,
                "layers": v_layers,
                "net": net_name,
                "locked": _is_locked(child),
                "tent_front": via_prot["tenting", "front"],
                "tent_back": via_prot["tenting", "back"],
            })

    # Graphics on copper that have a net: KiCad connects through them.
    shapes = []
    for child in root.items[1:]:
        if not child.is_list or not (child.head or "").startswith("gr_"):
            continue
        net_name = _extract_net_from_node(child, nets_by_id, inline_nets)
        ln = child.find("layers") or child.find("layer")
        layers = [c.value for c in ln.items[1:] if not c.is_list] if ln is not None else []
        layers = [l for l in _expand_layers(layers, copper_canonical) if l in copper_canonical]
        if net_name and layers:
            seen_nets.add(net_name)
            shapes.append({"node": child, "net": net_name, "layers": layers, "polys": _netted_shape_polys(child)})

    # Zones
    zones = []
    for child in root.find_all("zone"):
        is_rule, no_tracks, no_vias = _zone_keepout_flags(child)
        z_layers = _zone_layers(child, copper_canonical)
        net_name = _extract_net_from_node(child, nets_by_id, inline_nets)
        if net_name:
            seen_nets.add(net_name)
        outline, cutouts = _zone_rings(child)
        filled = []
        for fp in child.find_all("filled_polygon"):
            fl = fp.find("layer")
            flayer = fl.atom(1) if fl is not None else (z_layers[0] if z_layers else "")
            fpts = _parse_pts_nm(fp.find("pts"))
            if len(fpts) >= 3:
                filled.append((flayer, fpts))
        zones.append({
            "node": child,
            "is_rule_area": is_rule,
            "is_temp_keepout": _zone_is_temporary_keepout(child),
            "no_tracks": no_tracks,
            "no_vias": no_vias,
            "no_copperpour": is_rule and _zone_forbids_copperpour(child),
            "layers": z_layers,
            "net": net_name,
            "outline": outline,
            "cutouts": cutouts,
            "filled_polygons": filled,
        })

    outers, holes, outline_skipped, outline_gaps = _collect_edge_cuts(root)
    default_cls, net_to_classes, classes_by_name = _parse_net_classes(pro, sorted(n for n in seen_nets if n))
    min_class_clr_nm = min((int(round(c["clearance_um"] * 1000.0)) for c in classes_by_name.values()), default=0)
    copper_floor_nm = max(min_clearance_nm, min_class_clr_nm)

    return {
        "text": text,
        "root": root,
        "version": version,
        "inline_nets": inline_nets,
        "copper_layers": copper_layers,
        "copper_canonical": copper_canonical,
        "canonical_to_dsn": canonical_to_dsn,
        "dsn_to_canonical": dsn_to_canonical,
        "all_layer_aliases": all_layer_aliases,
        "nets_by_id": nets_by_id,
        "nets_by_name": nets_by_name,
        "net_order": net_order,
        "footprints": footprints,
        "pads": all_pads,
        "tracks": tracks,
        "vias": vias,
        "shapes": shapes,
        "zones": zones,
        "outers": outers,
        "holes": holes,
        "outline_skipped": outline_skipped,
        "outline_gaps": outline_gaps,
        "pro": pro,
        "default_class": default_cls,
        "net_to_classes": net_to_classes,
        "classes_by_name": classes_by_name,
        "design_settings": {
            "solder_mask_to_copper_clearance_nm": sm_to_cu_nm,
            "solder_mask_min_width_nm": sm_min_web_nm,
            "solder_mask_expansion_nm": sm_expansion_nm,
            "copper_floor_nm": copper_floor_nm,
            "class_clearance_nm": min_class_clr_nm,
            "mask_bridges_ignored": mask_bridges_ignored(pro),
            "hole_clearance_nm": hole_clearance_nm,
            "edge_clearance_nm": _rule_nm("min_copper_edge_clearance", None, 0.5),
            "tent_vias_front": tent_front,
            "tent_vias_back": tent_back,
        },
    }


def _is_locked(node):
    for item in node.items[1:]:
        if not item.is_list and item.value == "locked":
            return True
        if item.is_list and item.head == "locked":
            return item.atom(1, "yes") != "no"
    return False


# ---------------------------------------------------------------------------
# Lossless `.kicad_pcb` span editing
# ---------------------------------------------------------------------------

def _apply_span_edits(text, edits):
    """Apply non-overlapping `(start, end, replacement)` edits to `text`."""
    if not edits:
        return text
    ordered = sorted(edits, key=lambda e: (e[0], e[1]))
    parts = []
    pos = 0
    for start, end, repl in ordered:
        if start < pos:
            raise ValueError("overlapping span edits")
        parts.append(text[pos:start])
        parts.append(repl)
        pos = end
    parts.append(text[pos:])
    return "".join(parts)


def _node_removal_span(text, node):
    """Return `(start, end)` removing `node` plus its leading line indent and trailing newline."""
    start = node.start
    end = node.end
    line_start = text.rfind("\n", 0, start)
    prefix_start = 0 if line_start < 0 else line_start + 1
    if text[prefix_start:start].strip() == "":
        start = prefix_start
    if end < len(text) and text[end] == "\r":
        end += 1
    if end < len(text) and text[end] == "\n":
        end += 1
    return start, end


# ---------------------------------------------------------------------------
# Graphic keepouts (copper graphics and solder-mask openings, no pcbnew)
# ---------------------------------------------------------------------------

def _via_mask_reach_nm(ds, cu_layer, expansion, reach):
    """Pure-Python equivalent of `kicad_roundtrip._via_mask_reach`."""
    if ds["tent_vias_front"] if cu_layer == "F.Cu" else ds["tent_vias_back"]:
        return reach
    return max(reach, max(ds["solder_mask_min_width_nm"], ds["solder_mask_to_copper_clearance_nm"])
               + expansion + ds["solder_mask_expansion_nm"])


def _is_fiducial_pad_rec(fp, pad):
    """True for board-level or local fiducial pads (plan item 1107)."""
    prop = pad.get("property", "")
    if prop in ("pad_prop_fiducial_glob", "pad_prop_fiducial_loc"):
        return True
    if pad.get("net"):
        return False
    lib_low = (fp.get("lib_id") or "").lower()
    ref_low = (fp.get("ref") or "").lower()
    if "fiducial" in lib_low:
        return True
    return ref_low.startswith("fid") and (
        len(ref_low) == 3 or ref_low[3].isdigit() or ref_low[3] in ("_", "-")
    )


def _pad_mask_keepouts(board):
    """Pure-Python equivalent of `kicad_roundtrip._pad_mask_keepouts`."""
    ds = board["design_settings"]
    entries = []
    for fp in board["footprints"]:
        if fp["allow_sm_bridges"]:
            continue
        for pad in fp["pads"]:
            is_fid_custom_sm = (
                not pad["net"]
                and _is_fiducial_pad_rec(fp, pad)
                and pad.get("has_custom_sm_margin", False)
                and pad["solder_mask_expansion_nm"] > 0
            )
            if ds["mask_bridges_ignored"] and not is_fid_custom_sm:
                continue
            size, drill = pad["shape"]["size_nm"], pad["shape"]["drill_nm"]
            if pad["type"] == "np_thru_hole" and size[0] <= drill[0] and size[1] <= drill[1]:
                # A bare hole shows no copper, so a track can be in its opening. But KiCad reports a bridge
                # when the opening of a via that is not tented touches it, also if the pad has no mask layer.
                for cu_layer, tented in (("F.Cu", ds["tent_vias_front"]), ("B.Cu", ds["tent_vias_back"])):
                    via_reach = pad["solder_mask_expansion_nm"] + ds["solder_mask_expansion_nm"]
                    if pad["round_keepout"] and not tented and via_reach > ds["hole_clearance_nm"]:
                        mask_layer = cu_layer[0] + ".Mask"
                        entries.append({
                            "layer": cu_layer,
                            "layer_name": board["canonical_to_dsn"].get(cu_layer, cu_layer),
                            "source_layer_name": board["all_layer_aliases"].get(mask_layer, mask_layer),
                            "ref": fp["ref"],
                            "kind": "mask",
                            "polygons": pad["shape"]["polys"],
                            "clearance_um": 0.0,
                            "via_clearance_um": via_reach / 1000.0,
                            "allowed_net": None,
                            "claimable": False,
                        })
                continue
            floor = max(ds["copper_floor_nm"], pad["local_clearance_nm"])
            expansion = pad["solder_mask_expansion_nm"]
            reach = max(0, ds["solder_mask_to_copper_clearance_nm"] + expansion)
            for mask_layer, cu_layer in (("F.Mask", "F.Cu"), ("B.Mask", "B.Cu")):
                if mask_layer not in pad["mask_layers"] or cu_layer not in pad["cu_layers"]:
                    continue
                via_reach = _via_mask_reach_nm(ds, cu_layer, expansion, reach)
                if via_reach <= floor and reach <= floor:
                    continue
                entries.append({
                    "layer": cu_layer,
                    "layer_name": board["canonical_to_dsn"].get(cu_layer, cu_layer),
                    "source_layer_name": board["all_layer_aliases"].get(mask_layer, mask_layer),
                    "ref": fp["ref"],
                    "kind": "mask",
                    "polygons": pad["shape"]["polys"],
                    "clearance_um": reach / 1000.0,
                    "via_clearance_um": via_reach / 1000.0,
                    "allowed_net": pad["net"] or None,
                    "claimable": False,
                })
    return entries


def _extract_graphic_keepouts(board, keep_pours=False, keep_tracks=False):
    """Pure-Python equivalent of `kicad_roundtrip.graphic_keepouts`."""
    cu_set = set(board["copper_canonical"])
    ds = board["design_settings"]
    mask_to_cu = {} if ds["mask_bridges_ignored"] else {"F.Mask": "F.Cu", "B.Mask": "B.Cu"}
    sm_to_cu = ds["solder_mask_to_copper_clearance_nm"]
    sm_web = ds["solder_mask_min_width_nm"]
    copper_floor = ds["copper_floor_nm"]

    # Collect all candidate graphic nodes: (node, fp_or_None, layers)
    graphics = []
    root = board["root"]
    for child in root.items[1:]:
        if child.is_list and child.head in ("gr_line", "gr_rect", "gr_arc", "gr_curve", "gr_circle", "gr_poly", "gr_text", "gr_text_box"):
            if _is_hidden(child):
                continue
            ln = child.find("layer")
            if ln is not None:
                graphics.append((child, None, [ln.atom(1)]))
    for fp in board["footprints"]:
        for fc in fp["node"].items[1:]:
            if not fc.is_list:
                continue
            if fc.head in ("fp_line", "fp_rect", "fp_arc", "fp_curve", "fp_circle", "fp_poly", "fp_text", "property"):
                if _is_hidden(fc):
                    continue
                ln = fc.find("layer")
                if ln is not None:
                    graphics.append((fc, fp, [ln.atom(1)]))

    # Pre-index fixed copper on F.Cu / B.Cu lazily when a mask opening exists
    fixed_copper_cache = {}

    def fixed_copper_on(cu_layer):
        if cu_layer in fixed_copper_cache:
            return fixed_copper_cache[cu_layer]
        items = []  # (polys, bbox, net_or_None, has_mask, sm_margin_nm, local_clr_nm)
        mask_layer = "F.Mask" if cu_layer == "F.Cu" else "B.Mask"
        for pad in board["pads"]:
            if cu_layer not in pad["cu_layers"]:
                continue
            polys = pad["shape"]["polys"]
            bbox = pad["shape"]["bbox"]
            if polys and bbox:
                items.append((polys, bbox, pad["net"] or None, mask_layer in pad["mask_layers"],
                              pad["solder_mask_expansion_nm"], pad["local_clearance_nm"]))
        for gnode, gfp, glayers in graphics:
            if cu_layer not in glayers:
                continue
            fx, fy, frot = (gfp["pos_nm"][0], gfp["pos_nm"][1], gfp["rot_deg"]) if gfp else (0, 0, 0.0)
            gpolys = _graphic_to_polygons_nm(gnode, fx, fy, frot)
            gbbox = _bbox_of_polys(gpolys)
            if gpolys and gbbox:
                items.append((gpolys, gbbox, None, False, 0, 0))
        if keep_tracks:
            for tr in board["tracks"]:
                if tr["layer"] != cu_layer:
                    continue
                if tr["kind"] == "segment":
                    tpolys = [_capsule_polygon_nm(tr["start_nm"], tr["end_nm"], tr["width_nm"] / 2.0)]
                else:
                    pts = _arc_points_nm(tr["start_nm"], tr["mid_nm"], tr["end_nm"])
                    tpolys = [_capsule_polygon_nm(a, b, tr["width_nm"] / 2.0) for a, b in zip(pts, pts[1:])]
                tpolys = [p for p in tpolys if p]
                tbbox = _bbox_of_polys(tpolys)
                if tpolys and tbbox:
                    items.append((tpolys, tbbox, tr["net"] or None, False, 0, 0))
            for v in board["vias"]:
                if cu_layer not in via_layers(board, v):
                    continue
                vpoly = _circle_polygon_nm(v["pos_nm"][0], v["pos_nm"][1], v["size_nm"] / 2.0, GRAPHIC_ARC_NM)
                vbbox = _bbox_of_polys([vpoly]) if vpoly else None
                if vpoly and vbbox:
                    has_mask = not (v["tent_front"] if cu_layer == "F.Cu" else v["tent_back"])
                    sm_margin = ds["solder_mask_expansion_nm"] if has_mask else 0
                    items.append(([vpoly], vbbox, v["net"] or None, has_mask, sm_margin, 0))
        if keep_pours:
            for z in board["zones"]:
                if z["is_rule_area"] or not z["net"]:
                    continue
                zpolys = [p for l, p in z["filled_polygons"] if l == cu_layer]
                if not zpolys and cu_layer in z["layers"] and len(z["outline"]) >= 3:
                    zpolys = [_join_cutouts(z["outline"], z["cutouts"])]
                zbbox = _bbox_of_polys(zpolys)
                if zpolys and zbbox:
                    items.append((zpolys, zbbox, z["net"], False, 0, 0))
        fixed_copper_cache[cu_layer] = items
        return items

    entries = []
    for node, fp, layers in graphics:
        ref = fp["ref"] if fp is not None else ""
        fx, fy, frot = (fp["pos_nm"][0], fp["pos_nm"][1], fp["rot_deg"]) if fp else (0, 0, 0.0)
        for src_layer in layers:
            if src_layer in cu_set:
                kind, cu_layer = "copper", src_layer
            elif src_layer in mask_to_cu:
                if fp is not None and fp["allow_sm_bridges"]:
                    continue
                kind, cu_layer = "mask", mask_to_cu[src_layer]
            else:
                continue
            polys = _graphic_to_polygons_nm(node, fx, fy, frot)
            if not polys:
                continue
            bbox = _bbox_of_polys(polys)
            cu_dsn = board["canonical_to_dsn"].get(cu_layer, cu_layer)
            src_dsn = board["all_layer_aliases"].get(src_layer, src_layer)
            location = {
                "layer": cu_layer,
                "layer_name": cu_dsn,
                "source_layer_name": src_dsn,
                "ref": ref,
            }
            if kind == "mask":
                is_text = node.head in ("gr_text", "gr_text_box", "fp_text", "property")
                if is_text:
                    item_exp = 0
                else:
                    sm_n = node.find("solder_mask_margin")
                    item_exp = _mm_to_nm(sm_n.num(1, 0.0)) if sm_n is not None else ds["solder_mask_expansion_nm"]
                reach = max(0, sm_to_cu + item_exp)
                copper = fixed_copper_on(cu_layer)
                exposed = set()
                has_nearby_fixed = False
                for cpolys, cbbox, cnet, c_has_mask, c_sm_margin, c_lclr in copper:
                    if cnet is not None:
                        c_reach = max(0, sm_to_cu + item_exp)
                        if c_has_mask:
                            c_reach = max(c_reach, max(sm_to_cu, sm_web) + item_exp + c_sm_margin)
                        if _boxes_overlap_nm(cbbox, bbox, c_reach) and _poly_distance_within(polys, cpolys, c_reach):
                            exposed.add(cnet)
                    if not has_nearby_fixed:
                        f_reach = max(copper_floor, c_lclr)
                        if _boxes_overlap_nm(cbbox, bbox, f_reach) and _poly_distance_within(polys, cpolys, f_reach):
                            has_nearby_fixed = True
                allowed_net = next(iter(exposed)) if len(exposed) == 1 else None
                claimable = not exposed
                clearance_um = reach / 1000.0
                via_clearance_um = _via_mask_reach_nm(ds, cu_layer, item_exp, reach) / 1000.0
                if claimable and not has_nearby_fixed and bbox is not None:
                    box_poly = [(bbox[0], bbox[1]), (bbox[2], bbox[1]), (bbox[2], bbox[3]), (bbox[0], bbox[3])]
                    entries.append(dict(location, kind="copper", polygons=[box_poly], clearance_um=None,
                                        via_clearance_um=None, allowed_net=None, claimable=False))
                    if clearance_um == 0 and via_clearance_um == 0:
                        continue
                    claimable = False
            else:
                clearance_um = via_clearance_um = None
                allowed_net = None
                claimable = False
            entries.append(dict(location, kind=kind, polygons=polys, clearance_um=clearance_um,
                                via_clearance_um=via_clearance_um, allowed_net=allowed_net, claimable=claimable))
    return entries + _pad_mask_keepouts(board)


# ---------------------------------------------------------------------------
# Stripping and clean-room DSN export
# ---------------------------------------------------------------------------

def strip_pcb_text(text, keep_pours=False, keep_tracks=False, board_path=None):
    """Strip tracks/vias/zones from `.kicad_pcb` text losslessly.

    Returns `(stripped_text, pour_nets)` where `pour_nets` lists the unique net names of
    kept copper pours in board order.
    """
    board = parse_board(text, board_path=board_path)
    edits = []
    pour_nets = []
    seen_pours = set()

    if not keep_tracks:
        # A drawing on a named net can carry current after we remove the tracks.
        # Keep footprint graphics, netless obstacles and drawings on other layers.
        for node in board["root"].items[1:]:
            if node.head not in ("gr_line", "gr_rect", "gr_arc", "gr_circle", "gr_poly", "gr_curve"):
                continue
            layer = node.find("layer")
            if (layer and layer.atom(1) in board["copper_canonical"]
                    and _extract_net_from_node(node, board["nets_by_id"], board["inline_nets"])):
                edits.append((*_node_removal_span(text, node), ""))
        for tr in board["tracks"]:
            s, e = _node_removal_span(text, tr["node"])
            edits.append((s, e, ""))
        for v in board["vias"]:
            s, e = _node_removal_span(text, v["node"])
            edits.append((s, e, ""))

    for z in board["zones"]:
        node = z["node"]
        attr = node.find("attr")
        teardrop = node.find("teardrop") or (attr and attr.find("teardrop"))
        if z["is_temp_keepout"]:
            s, e = _node_removal_span(text, node)
            edits.append((s, e, ""))
        elif z["is_rule_area"]:
            if not (z["no_tracks"] or z["no_vias"] or (keep_pours and z.get("no_copperpour"))):
                s, e = _node_removal_span(text, z["node"])
                edits.append((s, e, ""))
        elif teardrop:
            if not keep_tracks:
                s, e = _node_removal_span(text, node)
                edits.append((s, e, ""))
        elif keep_pours and z["net"]:
            if not keep_tracks:
                for fill in node.find_all("filled_polygon") + node.find_all("fill_segments"):
                    edits.append((*_node_removal_span(text, fill), ""))
            if z["net"] not in seen_pours:
                seen_pours.add(z["net"])
                pour_nets.append(z["net"])
        else:
            s, e = _node_removal_span(text, z["node"])
            edits.append((s, e, ""))

    return _apply_span_edits(text, edits), pour_nets


def _dsn_poly_coords(pts_nm, precise=False):
    pts = list(pts_nm)
    if pts and pts[0] != pts[-1]:
        pts.append(pts[0])
    fmt = "%.12g %.12g" if precise else "%g %g"
    return "  ".join(fmt % (x / 1000.0, -y / 1000.0) for x, y in pts)


def _dsn_windows(layer_name, cutouts_nm):
    """The cutouts of a keepout or a plane, as pcbnew writes them."""
    return "".join(" (window (polygon %s 0  %s))" % (_dsn_token(layer_name), _dsn_poly_coords(ring))
                   for ring in cutouts_nm)


def _dsn_keepout_line(kind, layer_name, pts_nm, *, cutouts=(), name="", clearance_um=None, via_clearance_um=None):
    layer = _dsn_token(layer_name)
    poly = "(polygon %s 0  %s)" % (layer, _dsn_poly_coords(pts_nm, precise=bool(name)))
    name_tok = _dsn_token(name) if name else '""'
    rule = ""
    if clearance_um is not None:
        via = ""
        if via_clearance_um is not None and via_clearance_um > clearance_um:
            via = " (clearance %.12g (type via_via))" % via_clearance_um
        rule = " (rule (clearance %.12g)%s)" % (clearance_um, via)
    return "    (%s %s %s%s%s)" % (kind, name_tok, poly, _dsn_windows(layer_name, cutouts), rule)


def _graphic_keepout_id(entry):
    def clean(t):
        return re.sub(r'[|\r\n"]+', "_", str(t or "")).strip()

    scope = clean(entry["ref"]) if entry["ref"] else "board"
    src_layer = clean(entry["source_layer_name"])
    label = "kr_graphic|%s|%s|%s" % (entry["kind"], scope, src_layer)
    if entry.get("allowed_net"):
        net_hex = _dsn_net_name(entry["allowed_net"]).encode("utf-8").hex()
        label += "|net=" + net_hex
    elif entry.get("claimable"):
        label += "|claim"
    return label


def _contact_layers(pad):
    """Without a plated barrel KiCad connects only the first copper layer of the pad."""
    layers = pad["cu_layers"]
    # Board facts without a pad node already specify their contact layers.
    return layers[:1] if pad["type"] in ("smd", "connect", "np_thru_hole") else layers


def _land_covers_hole(pad, copper_layers, margin_nm):
    """Pure-Python equivalent of `kicad_roundtrip._land_covers_hole`."""
    sinfo = pad["shape"]
    if (pad["round_keepout"] or not set(copper_layers) <= set(pad["cu_layers"])
            or pad["node"].find("chamfer") is not None
            or sinfo["shape_kind"] not in ("circle", "rect", "oval", "roundrect")):
        return False
    (sx, sy), (dx, dy), offset = sinfo["size_nm"], sinfo["drill_nm"], sinfo["offset_nm"]
    return min(sx - dx, sy - dy) / 2 - math.hypot(*offset) >= margin_nm


def _pad_clearance_constants(board, hole_clearance_um=0.0):
    """Pure-Python equivalent of `kicad_roundtrip.pad_clearance_constants`."""
    cu_index = {name: idx for idx, name in enumerate(board["copper_canonical"])}
    ds = board["design_settings"]
    hole_floor = max(ds["hole_clearance_nm"], int(round(hole_clearance_um * 1000)))
    hole_margin = hole_floor - ds["copper_floor_nm"]
    records = []
    for pad in board["pads"]:
        local = pad["local_clearance_nm"]
        floor = local
        sinfo = pad["shape"]
        hole_only = floor <= 0
        hole = sinfo["hole_seg"]
        if pad["type"] == "np_thru_hole" and hole is not None and hole[1] != hole[2]:
            floor = max(floor, hole_floor, ds["edge_clearance_nm"])
            if floor <= 0:
                continue
        elif hole_only:
            if (hole_floor <= 0 or sinfo["hole_seg"] is None
                    or _land_covers_hole(pad, board["copper_canonical"], hole_margin)):
                continue
            floor = hole_floor
        shapes = []
        for clayer in [] if hole_only else pad["cu_layers"]:
            idx = cu_index.get(clayer)
            if idx is None:
                continue
            if sinfo["shape_kind"] == "circle" and sinfo["size_nm"][0] > 0:
                scx, scy = sinfo["shape_center_nm"]
                shapes.append("(circle %d %s %s %s)" % (
                    idx, _nm_to_um_str(sinfo["size_nm"][0]), _nm_to_um_str(scx), _nm_to_um_str(-scy)))
            else:
                for poly in sinfo["polys"]:
                    if len(poly) >= 3:
                        coords = " ".join("%s %s" % (_nm_to_um_str(x), _nm_to_um_str(-y)) for x, y in poly)
                        shapes.append("(polygon %d 0 %s)" % (idx, coords))
        if sinfo["hole_seg"] is not None:
            w, a, b = sinfo["hole_seg"]
            shapes.append("(path hole %s %s %s %s %s)" % (
                _nm_to_um_str(w), _nm_to_um_str(a[0]), _nm_to_um_str(-a[1]),
                _nm_to_um_str(b[0]), _nm_to_um_str(-b[1])))
        if shapes:
            uid = pad["uuid"] or _deterministic_uuid(f"pad-{pad['ref']}-{pad['number']}-{pad['pos_nm']}")
            net = _dsn_net_name(pad["net"]).encode("utf-8").hex() if pad["net"] else "-"
            if not hole_only and floor > local and len(shapes) > 1:
                records.append('    (constant HR_PAD_V1_%s:land "(%s %s %s)")' % (
                    uid, _nm_to_um_str(local), net, " ".join(shapes[:-1])))
                shapes = shapes[-1:]
            records.append('    (constant HR_PAD_V1_%s "(%s %s %s)")' % (
                uid, _nm_to_um_str(floor), net, " ".join(shapes)))
    return sorted(records)


def _via_padstack_name(top_idx, bot_idx, dia_um, drill_um):
    return "Via[%d-%d]_%s:%s_um" % (top_idx, bot_idx, _fmt_num(dia_um, 3), _fmt_num(drill_um, 3))


def export_dsn_text(board_text, dsn_name, board_path=None, keep_pours=False, keep_tracks=False,
                    hole_clearance_um=0.0):
    """Export a clean-room Specctra `.dsn` string directly from `.kicad_pcb` text."""
    board = parse_board(board_text, board_path=board_path)
    for a, b in board["outline_gaps"]:
        print(f"warning: open Edge.Cuts at ({a[0]/1e6:g}, {a[1]/1e6:g}) mm "
              f"and ({b[0]/1e6:g}, {b[1]/1e6:g}) mm. Check the board outline.", file=sys.stderr)
    if board["outline_skipped"]:
        print(f"warning: outline_shape_skipped: {outline_warning(board['outline_skipped'])}", file=sys.stderr)
    cu_layers = board["copper_layers"]
    if not cu_layers:
        raise ValueError("board has no copper layers")
    top_idx, bot_idx = 0, len(cu_layers) - 1
    canon_to_dsn = board["canonical_to_dsn"]
    default_cls = board["default_class"]

    # Collect via padstacks needed: default class + every other class + any kept existing vias
    via_specs = {}  # name -> (dia_um, drill_um, [dsn_layer_names])
    all_dsn_layers = [l["dsn_name"] for l in cu_layers]

    def register_via(dia_um, drill_um, layers_dsn=None):
        lset = layers_dsn or all_dsn_layers
        t_i = all_dsn_layers.index(lset[0]) if lset[0] in all_dsn_layers else top_idx
        b_i = all_dsn_layers.index(lset[-1]) if lset[-1] in all_dsn_layers else bot_idx
        if t_i > b_i:
            t_i, b_i = b_i, t_i
        name = _via_padstack_name(t_i, b_i, dia_um, drill_um)
        if name not in via_specs:
            via_specs[name] = (dia_um, drill_um, all_dsn_layers[t_i:b_i + 1])
        return name

    default_via = register_via(default_cls["via_diameter_um"], default_cls["via_drill_um"])
    class_vias = {}
    for cname, cdict in board["classes_by_name"].items():
        class_vias[cname] = register_via(cdict["via_diameter_um"], cdict["via_drill_um"])

    # Parser section
    lines = [
        f'(pcb {_dsn_token(dsn_name)}',
        '  (parser',
        '    (string_quote ")',
        '    (space_in_quoted_tokens on)',
        '    (host_cad "HyperRoute")',
        '    (host_version "noswig")',
    ]
    lines.extend(_pad_clearance_constants(board, hole_clearance_um))
    lines.append('  )')
    lines.append('  (resolution um 10)')
    lines.append('  (unit um)')

    # Structure section
    lines.append('  (structure')

    # The pin stops at the contact radius. The full disk blocks only other nets.
    for pad in board["pads"]:
        for x, y, diameter in pad["shape"]["circle_strokes"]:
            for clayer in pad["cu_layers"]:
                layer = canon_to_dsn[clayer]
                name = _graphic_keepout_id(dict(kind="copper", ref=pad["ref"], source_layer_name=layer,
                                               allowed_net=pad["net"]))
                lines.append(f"    (keepout {_dsn_token(name)} (circle {_dsn_token(layer)} "
                             f"{_nm_to_um_str(diameter)} {_nm_to_um_str(x)} {_nm_to_um_str(-y)}))")

    # Graphic keepouts (copper & mask)
    for entry in _extract_graphic_keepouts(board, keep_pours=keep_pours, keep_tracks=keep_tracks):
        gname = _graphic_keepout_id(entry)
        for pts in entry["polygons"]:
            if len(pts) >= 3:
                lines.append(_dsn_keepout_line(
                    "keepout", entry["layer_name"], pts, name=gname,
                    clearance_um=entry["clearance_um"], via_clearance_um=entry["via_clearance_um"]))

    # Rule-area keepouts (full, wire_keepout, via_keepout)
    for z in board["zones"]:
        if z["is_temp_keepout"] or not z["is_rule_area"] or len(z["outline"]) < 3:
            continue
        if not (z["no_tracks"] or z["no_vias"]):
            continue
        kind = _keepout_kind(z["no_tracks"], z["no_vias"])
        for clayer in z["layers"]:
            lines.append(_dsn_keepout_line(kind, canon_to_dsn[clayer], z["outline"], cutouts=z["cutouts"]))

    # Copper layers
    for idx, layer in enumerate(cu_layers):
        ltype = "power" if layer["is_power"] else "signal"
        lines.append(f'    (layer {_dsn_token(layer["dsn_name"])}')
        lines.append(f'      (type {ltype})')
        lines.append('      (property')
        lines.append(f'        (index {idx})')
        lines.append('      )')
        lines.append('    )')

    # Board boundary (outer rings) and cut-outs (holes on layer "signal")
    for outer in board["outers"]:
        lines.append('    (boundary')
        lines.append('      (path pcb 0  %s)' % _dsn_poly_coords(outer))
        lines.append('    )')
    for hole in board["holes"]:
        lines.append('    (keepout "" (polygon signal 0  %s))' % _dsn_poly_coords(hole))

    # Kept copper pours as Specctra planes
    if keep_pours:
        for z in board["zones"]:
            if z["is_rule_area"] or not z["net"] or len(z["outline"]) < 3:
                continue
            net_tok = _dsn_token(_dsn_net_name(z["net"]))
            for clayer in z["layers"]:
                lines.append('    (plane %s (polygon %s 0  %s)%s)' % (
                    net_tok, _dsn_token(canon_to_dsn[clayer]), _dsn_poly_coords(z["outline"]),
                    _dsn_windows(canon_to_dsn[clayer], z["cutouts"])))

    # Existing vias must be registered before (via ...) line
    existing_vias = []
    if keep_tracks:
        for v in board["vias"]:
            v_layers_dsn = [canon_to_dsn[l] for l in v["layers"] if l in canon_to_dsn] or all_dsn_layers
            vname = register_via(v["size_nm"] / 1000.0, v["drill_nm"] / 1000.0, v_layers_dsn)
            existing_vias.append((vname, v))

    via_list = " ".join(_dsn_token(vn) for vn in via_specs)
    lines.append(f'    (via {via_list})')
    lines.append('    (rule')
    lines.append(f'      (width {_fmt_num(default_cls["track_width_um"], 3)})')
    lines.append(f'      (clearance {_fmt_num(default_cls["clearance_um"], 3)})')
    lines.append(f'      (clearance {_fmt_num(default_cls["clearance_um"] / 4.0, 3)} (type smd_smd))')
    lines.append('    )')
    lines.append('  )')

    # Build library padstacks and per-footprint images (world-oriented in front frame so
    # pads sit at exact board coordinates without back-side mirroring drift)
    padstacks = {}       # key -> (name, [shape_lines])
    padstack_list = []   # [(name, [shape_lines])]
    images = []          # [(img_name, fp, [(ps_name, dsn_pin, dx_um, dy_um)], [keepout lines])]
    net_pins = defaultdict(list)

    def get_padstack(cu_layers_canon, dsn_shapes):
        layer_names = tuple(canon_to_dsn[l] for l in cu_layers_canon if l in canon_to_dsn)
        if not layer_names or not dsn_shapes:
            return None
        key_shapes = []
        for sh in dsn_shapes:
            if sh[0] == "circle":
                key_shapes.append(("circle", round(sh[1], 3), round(sh[2], 3), round(sh[3], 3)))
            elif sh[0] == "rect":
                key_shapes.append(("rect", round(sh[1], 3), round(sh[2], 3), round(sh[3], 3), round(sh[4], 3)))
            elif sh[0] == "path":
                key_shapes.append(("path", round(sh[1], 3), round(sh[2], 3), round(sh[3], 3), round(sh[4], 3), round(sh[5], 3)))
            elif sh[0] == "polygon":
                key_shapes.append(("polygon", tuple((round(x, 3), round(y, 3)) for x, y in sh[1])))
        key = (layer_names, tuple(key_shapes))
        if key in padstacks:
            return padstacks[key][0]
        ps_name = f"Pad_{len(padstack_list) + 1}"
        sh_lines = []
        for lname in layer_names:
            ltok = _dsn_token(lname)
            for sh in dsn_shapes:
                if sh[0] == "circle":
                    if abs(sh[2]) < 1e-4 and abs(sh[3]) < 1e-4:
                        sh_lines.append(f'      (shape (circle {ltok} {_fmt_num(sh[1], 3)}))')
                    else:
                        sh_lines.append(f'      (shape (circle {ltok} {_fmt_num(sh[1], 3)} {_fmt_num(sh[2], 3)} {_fmt_num(sh[3], 3)}))')
                elif sh[0] == "rect":
                    sh_lines.append('      (shape (rect %s %s %s %s %s))' % (
                        ltok, _fmt_num(sh[1], 3), _fmt_num(sh[2], 3), _fmt_num(sh[3], 3), _fmt_num(sh[4], 3)))
                elif sh[0] == "path":
                    sh_lines.append('      (shape (path %s %s  %s %s  %s %s))' % (
                        ltok, _fmt_num(sh[1], 3), _fmt_num(sh[2], 3), _fmt_num(sh[3], 3),
                        _fmt_num(sh[4], 3), _fmt_num(sh[5], 3)))
                elif sh[0] == "polygon":
                    pts_list = list(sh[1])
                    if pts_list and pts_list[0] != pts_list[-1]:
                        pts_list.append(pts_list[0])
                    coords = "  ".join(f"{_fmt_num(x, 3)} {_fmt_num(y, 3)}" for x, y in pts_list)
                    sh_lines.append(f'      (shape (polygon {ltok} 0  {coords}))')
        padstacks[key] = (ps_name, sh_lines)
        padstack_list.append((ps_name, sh_lines))
        return ps_name

    # DSN placement and network records must use the same unique reference.
    names = dsn_references([fp["ref"] if fp["ref"] or fp["pads"] or fp["rule_areas"] else None
                            for fp in board["footprints"]])
    for idx, (fp, ref) in enumerate(zip(board["footprints"], names)):
        if ref is None:
            continue
        fp = dict(fp, ref=ref)
        fx, fy = fp["pos_nm"]
        img_name = f"Img_{idx}_{ref}"
        pins = []
        keepouts = []
        for pad in fp["pads"]:
            if pad["round_keepout"]:
                # Keep all copper layers clear of the bare hole, at the pad position: the
                # shape offset does not move the drill.
                ds = board["design_settings"]
                dia_nm = hole_keepout_nm(pad["shape"]["drill_nm"][0], ds["hole_clearance_nm"], ds["class_clearance_nm"])
                px, py = pad["pos_nm"]
                if dia_nm > 0:
                    keepouts.extend('      (keepout "" (circle %s %s %s %s))' % (
                        _dsn_token(lname), _nm_to_um_str(dia_nm), _nm_to_um_str(px - fx), _nm_to_um_str(fy - py))
                        for lname in all_dsn_layers)
                continue
            layers = _contact_layers(pad) if pad["net"] else pad["cu_layers"]
            # A multilayer DSN pin would join the faces. Keep the other copper as obstacles.
            for layer in pad["cu_layers"][len(layers):]:
                for poly in pad["shape"]["polys"]:
                    local = [(x - fx, y - fy) for x, y in poly]
                    keepouts.append("  " + _dsn_keepout_line("keepout", canon_to_dsn[layer], local))
            ps_name = get_padstack(layers, pad["shape"]["dsn_shapes"])
            if ps_name is None:
                continue
            pin_id = pad["dsn_pin"] or f"__nonum_{len(pins)}"
            px, py = pad["pos_nm"]
            dx_um = (px - fx) / 1000.0
            dy_um = -(py - fy) / 1000.0
            pins.append((ps_name, pin_id, dx_um, dy_um))
            if pad["net"]:
                net_pins[pad["net"]].append(_dsn_pin_ref(ref, pin_id))
        for area in fp["rule_areas"]:
            pts, *cutouts = ([(x - fx, y - fy) for x, y in ring] for ring in (area["outline"], *area["cutouts"]))
            keepouts.extend("  " + _dsn_keepout_line(area["kind"], canon_to_dsn[clayer], pts, cutouts=cutouts)
                            for clayer in area["layers"])
        images.append((img_name, fp, pins, keepouts))

    # Placement section
    lines.append('  (placement')
    for img_name, fp, _, _ in images:
        fx, fy = fp["pos_nm"]
        lines.append(f'    (component {_dsn_token(img_name)}')
        pn = f' (PN {_dsn_token(fp["value"])})' if fp["value"] else ""
        lines.append(f'      (place {_dsn_token(fp["ref"])} {_fmt_num(fx / 1000.0, 3)} {_fmt_num(-fy / 1000.0, 3)} front 0{pn})')
        lines.append('    )')
    lines.append('  )')

    # Library section
    lines.append('  (library')
    for img_name, _, pins, keepouts in images:
        lines.append(f'    (image {_dsn_token(img_name)}')
        for ps_name, pin_id, dx_um, dy_um in pins:
            lines.append(f'      (pin {_dsn_token(ps_name)} {_dsn_token(pin_id)} {_fmt_num(dx_um, 3)} {_fmt_num(dy_um, 3)})')
        lines.extend(keepouts)
        lines.append('    )')
    for ps_name, sh_lines in padstack_list:
        lines.append(f'    (padstack {_dsn_token(ps_name)}')
        lines.extend(sh_lines)
        lines.append('      (attach off)')
        lines.append('    )')
    for vname, (dia_um, _, vlayers) in via_specs.items():
        lines.append(f'    (padstack {_dsn_token(vname)}')
        for lname in vlayers:
            lines.append(f'      (shape (circle {_dsn_token(lname)} {_fmt_num(dia_um, 3)}))')
        lines.append('      (attach off)')
        lines.append('    )')
    lines.append('  )')

    # Network section (preserve board net order to match KiCad's DSN export)
    lines.append('  (network')
    order_idx = {n: i for i, n in enumerate(board["net_order"])}
    ordered_nets = sorted(net_pins.keys(), key=lambda n: (order_idx.get(n, 10**9), n))
    for net_name in ordered_nets:
        pins_str = " ".join(net_pins[net_name])
        lines.append(f'    (net {_dsn_token(_dsn_net_name(net_name))}')
        lines.append(f'      (pins {pins_str})')
        lines.append('    )')

    # Net classes: preserve KiCad 8+ composite netclass names ("HV,power") so custom rules
    # targeting any constituent class apply cleanly.
    class_groups = defaultdict(list)
    for net_name in ordered_nets:
        cnames = board["net_to_classes"].get(net_name, ["Default"])
        key = tuple(sorted(cnames, key=lambda c: (board["classes_by_name"][c]["priority"], c)))
        class_groups[key].append(net_name)

    for key in sorted(class_groups.keys(), key=lambda k: (0 if k == ("Default",) else 1, k)):
        cdicts = [board["classes_by_name"].get(c, default_cls) for c in key]
        dsn_cname = "kicad_default" if key == ("Default",) else ",".join(key)
        if cdicts[0].get("legacy"):
            cdicts = cdicts[:1]  # The first member class supplies the sizes in KiCad 6 projects.
        width_um = max(c["track_width_um"] for c in cdicts)
        clr_um = max(c["clearance_um"] for c in cdicts)
        via_name = class_vias.get(key[0], default_via)
        net_toks = " ".join(_dsn_token(_dsn_net_name(n)) for n in class_groups[key])
        lines.append(f'    (class {_dsn_token(dsn_cname)} {net_toks}')
        lines.append('      (circuit')
        lines.append(f'        (use_via {_dsn_token(via_name)})')
        lines.append('      )')
        lines.append('      (rule')
        lines.append(f'        (width {_fmt_num(width_um, 3)})')
        lines.append(f'        (clearance {_fmt_num(clr_um, 3)})')
        lines.append('      )')
        lines.append('    )')
    lines.append('  )')

    # Wiring section (for keep_tracks / incremental routing)
    lines.append('  (wiring')
    if keep_tracks:
        for tr in board["tracks"]:
            if tr["layer"] not in canon_to_dsn:
                continue
            ltok = _dsn_token(canon_to_dsn[tr["layer"]])
            w_str = _fmt_num(tr["width_nm"] / 1000.0, 3)
            if tr["kind"] == "segment":
                pts = [tr["start_nm"], tr["end_nm"]]
            else:
                pts = _arc_points_nm(tr["start_nm"], tr["mid_nm"], tr["end_nm"], GRAPHIC_ARC_NM)
            coords = "  ".join(f"{_fmt_num(x / 1000.0, 3)} {_fmt_num(-y / 1000.0, 3)}" for x, y in pts)
            net_part = f"(net {_dsn_token(_dsn_net_name(tr['net']))})" if tr["net"] else ""
            lines.append(f'    (wire (path {ltok} {w_str}  {coords}){net_part}(type route))')
        for vname, v in existing_vias:
            vx, vy = v["pos_nm"]
            net_part = f" (net {_dsn_token(_dsn_net_name(v['net']))})" if v["net"] else ""
            lines.append(f'    (via {_dsn_token(vname)}  {_fmt_num(vx / 1000.0, 3)} {_fmt_num(-vy / 1000.0, 3)}{net_part}(type route))')
    lines.append('  )')
    lines.append(')')
    return "\n".join(lines) + "\n"


def prepare(board_path, outdir, keep_pours=False, *, same_file_fn, copy_rules_fn, hole_clearance_um=0.0):
    """SWIG-free `kicad_roundtrip.prepare`: strip board + export DSN + copy project rules."""
    os.makedirs(outdir, exist_ok=True)
    name = os.path.splitext(os.path.basename(board_path))[0]
    stripped = os.path.join(outdir, name + ".kicad_pcb")
    dsn = os.path.join(outdir, name + ".dsn")
    for out in (stripped, dsn):
        if same_file_fn(out, board_path):
            raise SystemExit("refusing to overwrite the input board")
    with open(board_path, encoding="utf-8") as f:
        raw = f.read()
    stripped_text, pour_nets = strip_pcb_text(raw, keep_pours=keep_pours, keep_tracks=False, board_path=board_path)
    with open(stripped, "w", encoding="utf-8", newline="\n") as f:
        f.write(stripped_text)
    dsn_text = export_dsn_text(stripped_text, dsn, board_path=board_path, keep_pours=keep_pours, keep_tracks=False,
                               hole_clearance_um=hole_clearance_um)
    with open(dsn, "w", encoding="utf-8", newline="\n") as f:
        f.write(dsn_text)
    copy_rules_fn(board_path, stripped)
    if keep_pours:
        return stripped, dsn, pour_nets
    return stripped, dsn


def export_for_routing(board_path, dsn, keep_pours=True, *, same_file_fn, hole_clearance_um=0.0):
    """SWIG-free `kicad_roundtrip.export_for_routing`: keep tracks, optionally keep pours, write DSN."""
    if same_file_fn(dsn, board_path):
        raise SystemExit("refusing to overwrite the input board")
    with open(board_path, encoding="utf-8") as f:
        raw = f.read()
    stripped_text, pour_nets = strip_pcb_text(raw, keep_pours=keep_pours, keep_tracks=True, board_path=board_path)
    dsn_text = export_dsn_text(stripped_text, dsn, board_path=board_path, keep_pours=keep_pours, keep_tracks=True,
                               hole_clearance_um=hole_clearance_um)
    os.makedirs(os.path.dirname(os.path.abspath(dsn)), exist_ok=True)
    with open(dsn, "w", encoding="utf-8", newline="\n") as f:
        f.write(dsn_text)
    return pour_nets


# ---------------------------------------------------------------------------
# Clean-room Specctra `.ses` -> `.kicad_pcb` importer
# ---------------------------------------------------------------------------

def _net_expr_for_board(board, net_name):
    """Format `(net ...)` matching the target `.kicad_pcb` version."""
    if board["inline_nets"]:
        return f"(net {_quote_kicad_str(net_name)})"
    nid = board["nets_by_name"].get(net_name)
    if nid is None:
        # Handle KiCad's "''" quote escaping from DSN -> SES
        for k, v in board["nets_by_name"].items():
            if _dsn_net_name(k) == net_name:
                nid = v
                break
    if nid is None:
        nid = 0
    return f"(net {nid})"


def _resolve_board_net_name(board, ses_net):
    """Map a session net name back to the board's exact net name."""
    if ses_net in board["nets_by_name"]:
        return ses_net
    for k in board["nets_by_name"]:
        if _dsn_net_name(k) == ses_net:
            return k
    # For KiCad 10 inline nets, check pad nets
    for pad in board["pads"]:
        if pad["net"] == ses_net or _dsn_net_name(pad["net"]) == ses_net:
            return pad["net"]
    return ses_net


def _apply_via_protection_node(node, state, unstated_face=None):
    """Apply one IPC-4761 via-protection S-expression node to `state`."""
    key = node.head
    if key in ("tenting", "covering", "plugging"):
        if unstated_face is not None:
            state[key, "front"] = state[key, "back"] = unstated_face
        for item in node.items[1:]:
            face, value = (item.head, item.atom(1)) if item.is_list else (item.value, "yes")
            if face in ("front", "back") and value in ("yes", "no", "true", "false"):
                state[key, face] = value in ("yes", "true")
    elif key in ("capping", "filling"):
        value = "yes" if len(node.items) == 1 else node.atom(1)
        if value in ("yes", "no", "true", "false"):
            state[key] = value in ("yes", "true")


def _read_via_protection(node, state, unstated_face=None):
    """Update `state` with the IPC-4761 protection fields of a via or of the board setup.

    KiCad writes `(tenting front back)` or `(tenting (front yes) (back none))`. A board list
    clears the face that it does not name, so the caller passes `unstated_face=False` for it."""
    for child in node.items[1:]:
        if child.is_list and child.head in ("tenting", "covering", "plugging", "capping", "filling"):
            _apply_via_protection_node(child, state, unstated_face=unstated_face)
    return state


def _board_via_defaults(setup, version):
    """Board-level via protection defaults matching KiCad 10.0.9 across all file versions.

    Across all `.kicad_pcb` versions (4 through 20260206), KiCad 10.0.9 tents both faces by
    default when `(setup ...)` omits `(tenting ...)` and `(pcbplotparams (viasonmask ...))`.
    Inside `(setup ...)`, `(tenting ...)` and `(pcbplotparams (viasonmask ...))` apply in
    document order so the later entry wins. For files older than version 20250228, unstated vias
    resolve covering, plugging, capping, and filling to False."""
    state = {(key, face): key == "tenting" for key in ("tenting", "covering", "plugging")
             for face in ("front", "back")}
    state.update(capping=False, filling=False)
    if setup is None:
        return state
    for child in setup.items[1:]:
        if not child.is_list:
            continue
        if child.head == "tenting":
            _apply_via_protection_node(child, state, unstated_face=False)
        elif child.head == "pcbplotparams":
            mask = child.find("viasonmask")
            if mask is not None:
                value = mask.atom(1)
                if value in ("yes", "true", "no", "false"):
                    tented = value in ("no", "false")
                    state["tenting", "front"] = state["tenting", "back"] = tented
        elif version >= 20250228 and child.head in ("covering", "plugging", "capping", "filling"):
            _apply_via_protection_node(child, state, unstated_face=False)
    return state


def _default_via_protection(board):
    """The protection of a via that states nothing (`KiCadPcb::via_defaults` in the router)."""
    return _board_via_defaults(board["root"].find("setup"), board["version"])


def warn_lost_vias(lost):
    """Report vias `(net, x_nm, y_nm)` whose protection type the routed board does not carry."""
    if lost:
        places = ", ".join(f"{net} at ({_nm_to_mm(x)}, {_nm_to_mm(y)}) mm" for net, x, y in sorted(lost))
        print(f"warning: via_protection_dropped: {len(lost)} via(s) lost the protection type: {places}",
              file=sys.stderr)


class _ViaProtectionCarrier:
    """Give a new via the protection fields of the removed via at the same net, place and layers."""

    def __init__(self, board, text):
        defaults = _default_via_protection(board)
        self.old = defaultdict(list)
        for via in board["vias"]:
            if not via["net"] or via["locked"]:
                continue
            fields = [item for item in via["node"].items[1:] if item.is_list and
                      item.head in ("tenting", "covering", "plugging", "capping", "filling")]
            if fields:
                own = _read_via_protection(via["node"], dict(defaults)) != defaults
                self.old[via["net"], frozenset(via["layers"])].append(
                    {"pos": via["pos_nm"], "own": own, "used": False,
                     "text": "".join(text[item.start:item.end] + " " for item in fields)})

    def take(self, net, x, y, layers):
        for old in self.old.get((net, frozenset(layers)), ()):
            if abs(old["pos"][0] - x) <= 1000 and abs(old["pos"][1] - y) <= 1000:
                old["used"] = True
                return old["text"]
        return ""

    def lost(self):
        return [(net, *old["pos"]) for (net, _), vias in self.old.items() for old in vias
                if old["own"] and not old["used"]]


def import_ses_text(board_text, ses_text, board_path=None):
    """Inject a Specctra `.ses` session into `.kicad_pcb` text without `pcbnew`."""
    board = parse_board(board_text, board_path=board_path)
    unit, value = sc.resolution(ses_text)
    nm_per_unit = sc.UNIT_NM[unit] / value
    # Preserve .ses wire endpoint order so re-imported existing segments keep their original
    # (start)/(end) orientation (matching KiCad ImportSpecctraSES and DRC item positions).
    net_items, padstacks = sc.session_items(ses_text, canonicalize=False)
    dsn_to_canon = board["dsn_to_canonical"]
    cu_canonical = board["copper_canonical"]
    default_via_layers = [cu_canonical[0], cu_canonical[-1]] if cu_canonical else ["F.Cu", "B.Cu"]

    # Remove existing unlocked routed tracks/vias (matching KiCad ImportSpecctraSES) and any
    # temporary `kr_tmp_keepout:` zones.
    edits = []
    for tr in board["tracks"]:
        if tr["net"] and not tr["locked"]:
            s, e = _node_removal_span(board_text, tr["node"])
            edits.append((s, e, ""))
    for v in board["vias"]:
        if v["net"] and not v["locked"]:
            s, e = _node_removal_span(board_text, v["node"])
            edits.append((s, e, ""))
    for z in board["zones"]:
        if z["is_temp_keepout"]:
            s, e = _node_removal_span(board_text, z["node"])
            edits.append((s, e, ""))

    protection = _ViaProtectionCarrier(board, board_text)
    new_lines = []
    seg_idx = 0
    via_idx = 0
    for ses_net in sorted(net_items.keys()):
        bnet = _resolve_board_net_name(board, ses_net)
        net_clause = _net_expr_for_board(board, bnet)
        for item in net_items[ses_net]:
            if item[0] == "wire":
                layer = dsn_to_canon.get(item[1], item[1])
                width_nm = int(round(item[2] * nm_per_unit))
                pts = [(int(round(x * nm_per_unit)), -int(round(y * nm_per_unit))) for x, y in item[3]]
                for a, b in zip(pts, pts[1:]):
                    if a == b:
                        continue
                    uid = _deterministic_uuid(f"seg/{seg_idx}/{bnet}/{layer}/{width_nm}/{a}/{b}")
                    seg_idx += 1
                    new_lines.append(
                        f'\t(segment (start {_nm_to_mm(a[0])} {_nm_to_mm(a[1])}) '
                        f'(end {_nm_to_mm(b[0])} {_nm_to_mm(b[1])}) '
                        f'(width {_nm_to_mm(width_nm)}) (layer {_quote_kicad_str(layer)}) '
                        f'{net_clause} (uuid "{uid}"))'
                    )
            elif item[0] == "via":
                ps_name = item[1]
                vx = int(round(item[2] * nm_per_unit))
                vy = -int(round(item[3] * nm_per_unit))
                dia_units, ps_layers = padstacks.get(ps_name, (None, []))
                dia_nm = int(round(dia_units * nm_per_unit)) if dia_units is not None else int(
                    round(board["default_class"]["via_diameter_um"] * 1000.0))
                drill_nm = sc.drill_nm(ps_name)
                if drill_nm is None:
                    drill_nm = int(round(board["default_class"]["via_drill_um"] * 1000.0))
                canon_layers = [dsn_to_canon.get(l, l) for l in ps_layers]
                canon_layers = [l for l in canon_layers if l in cu_canonical]
                if len(canon_layers) >= 2:
                    canon_layers.sort(key=cu_canonical.index)
                    v_span = [canon_layers[0], canon_layers[-1]]
                else:
                    v_span = default_via_layers
                uid = _deterministic_uuid(f"via/{via_idx}/{bnet}/{vx}/{vy}/{dia_nm}/{drill_nm}/{v_span}")
                via_idx += 1
                is_partial = len(cu_canonical) >= 2 and v_span != [cu_canonical[0], cu_canonical[-1]]
                via_head = "via blind" if is_partial else "via"
                new_lines.append(
                    f'\t({via_head} (at {_nm_to_mm(vx)} {_nm_to_mm(vy)}) '
                    f'(size {_nm_to_mm(dia_nm)}) (drill {_nm_to_mm(drill_nm)}) '
                    f'(layers {_quote_kicad_str(v_span[0])} {_quote_kicad_str(v_span[1])}) '
                    f'{protection.take(bnet, vx, vy, v_span)}{net_clause} (uuid "{uid}"))'
                )

    warn_lost_vias(protection.lost())
    cleaned = _apply_span_edits(board_text, edits)
    if not new_lines:
        return cleaned
    close_idx = cleaned.rfind(")")
    if close_idx < 0:
        raise ValueError("board text missing closing ')'")
    prefix = cleaned[:close_idx]
    if prefix and not prefix.endswith("\n"):
        prefix += "\n"
    return prefix + "\n".join(new_lines) + "\n" + cleaned[close_idx:]


def import_ses(board_path, ses_path, out_path, *, same_file_fn, copy_rules_fn):
    """SWIG-free `kicad_roundtrip.import_ses`."""
    if same_file_fn(out_path, board_path) or same_file_fn(out_path, ses_path):
        raise SystemExit("refusing to overwrite an input file")
    with open(board_path, encoding="utf-8") as f:
        board_text = f.read()
    with open(ses_path, encoding="utf-8") as f:
        ses_text = f.read()
    out_text = import_ses_text(board_text, ses_text, board_path=board_path)
    os.makedirs(os.path.dirname(os.path.abspath(out_path)), exist_ok=True)
    with open(out_path, "w", encoding="utf-8", newline="\n") as f:
        f.write(out_text)
    copy_rules_fn(board_path, out_path)
    return out_path


def finish_routed_board(stripped, routed, *, copy_rules_fn):
    """SWIG-free `kicad_roundtrip.finish_routed_board`: drop temporary keepouts and copy rules."""
    with open(routed, encoding="utf-8") as f:
        text = f.read()
    board = parse_board(text, board_path=routed)
    edits = [_node_removal_span(text, z["node"]) + ("",) for z in board["zones"] if z["is_temp_keepout"]]
    if edits:
        with open(routed, "w", encoding="utf-8", newline="\n") as f:
            f.write(_apply_span_edits(text, edits))
    copy_rules_fn(stripped, routed)


# ---------------------------------------------------------------------------
# Off-board pads, connectivity scoring, copper stats, class widths, pads
# ---------------------------------------------------------------------------

def off_board_pads_from_board(board, pad_place_fn):
    """Pure-Python equivalent of `kicad_roundtrip.off_board_pads` -> list of `(pad_rec, entry)`."""
    outers, holes = board["outers"], board["holes"]
    if not outers:
        return []
    out = []
    slack = OFF_BOARD_ARC_NM + 1
    for pad in board["pads"]:
        if not pad["net"] or not pad["cu_layers"]:
            continue
        bbox = pad["shape"]["bbox"]
        polys = pad["shape"]["polys"]
        if bbox is None or not polys:
            continue
        rect = [
            (bbox[0] - slack, bbox[1] - slack),
            (bbox[2] + slack, bbox[1] - slack),
            (bbox[2] + slack, bbox[3] + slack),
            (bbox[0] - slack, bbox[3] + slack),
        ]
        why = pad_place_fn(outers, holes, [rect])
        if why and why != "outside the board outline":
            why = pad_place_fn(outers, holes, polys)
        if why:
            px, py = pad["pos_nm"]
            out.append((pad, {
                "pad": f"{pad['ref']}-{pad['number']}",
                "net": pad["net"],
                "why": why,
                "x_mm": round(px / 1e6, 4),
                "y_mm": round(py / 1e6, 4),
            }))
    return out


def _disconnect_pads_text(text, pads_to_clear, inline_nets):
    """Return `.kicad_pcb` text with the specified pads' `(net ...)` disconnected."""
    edits = []
    for pad in pads_to_clear:
        nn = pad["node"].find("net")
        if nn is None:
            continue
        repl = '(net "")' if inline_nets else '(net 0 "")'
        edits.append((nn.start, nn.end, repl))
    return _apply_span_edits(text, edits)


def via_layers(board, via):
    """Return all copper layers in the drill span, in stack order."""
    copper = board["copper_canonical"]
    ends = [copper.index(layer) for layer in via["layers"] if layer in copper]
    return copper[min(ends):max(ends) + 1] if ends else copper


def _bare_layers(node, layers):
    """(layers where KiCad can remove the ring, layers of these that no zone connects to) of a via or pad."""
    def on(name):
        option = node.find(name)
        return option is not None and option.atom(1, "yes") != "no"

    if not on("remove_unused_layers") and not on("start_end_only"):
        return frozenset(), frozenset()
    bare = frozenset(layers[1:-1] if on("keep_end_layers") or on("start_end_only") else layers)
    zones = node.find("zone_layer_connections")
    if zones is None:
        return bare, frozenset()
    return bare, bare - {layer.value for layer in zones.items[1:] if not layer.is_list}


class _Copper(NamedTuple):
    """One item of _copper_clusters(). On its `bare` layers KiCad can remove the ring: tracks, vias and
    pads connect only to the `hole` there, and a zone connects to the full ring except on `no_zone` layers."""
    layers: frozenset
    kind: str
    shape: object
    box: tuple
    owner: dict
    hole: tuple = None
    bare: frozenset = frozenset()
    no_zone: frozenset = frozenset()

    def meets(self, other, layers):
        if "fill" in (self.kind, other.kind):
            return (not layers <= self.no_zone | other.no_zone
                    and _copper_meets(self.kind, self.shape, other.kind, other.shape))
        return any(_copper_meets(*(("round", self.hole) if a else (self.kind, self.shape)),
                                 *(("round", other.hole) if b else (other.kind, other.shape)))
                   for a, b in {(layer in self.bare, layer in other.bare) for layer in layers})


def _copper_clusters(board, excluded_pad_indices=frozenset(), links=None):
    """Group the copper of each net by contact: {net: (pad indices, items, clusters)}.

    An item is a _Copper. The pads are the first items of a net, in the order of the pad indices.
    A cluster is a list of item indices, in order. With a `links` list, leave out zones and graphics,
    and add each pair of owners in direct contact.
    """
    nets = defaultdict(lambda: ([], []))

    def add(net, layers, *copper):
        nets[net][1].append(_Copper(frozenset(layers), *copper))

    def round_box(a, b, r):
        return min(a[0], b[0]) - r, min(a[1], b[1]) - r, max(a[0], b[0]) + r, max(a[1], b[1]) + r

    for idx, pad in enumerate(board["pads"]):
        if idx not in excluded_pad_indices and pad["net"] and pad["cu_layers"] and pad["shape"]["polys"]:
            nets[pad["net"]][0].append(idx)
            hole, bare = pad["shape"]["hole_seg"], ()
            if hole and pad["type"] == "thru_hole":
                hole, bare = (*hole[1:], hole[0] / 2.0), _bare_layers(pad["node"], pad["cu_layers"])
            add(pad["net"], _contact_layers(pad), "parts", pad["shape"]["parts"], pad["shape"]["bbox"], pad, hole, *bare)
    for tr in board["tracks"]:
        if tr["net"]:
            kind, shape = _track_copper(tr)
            box = round_box(*shape) if kind == "round" else _bbox_of_polys([shape.chords])
            if kind == "arc":
                margin = shape.r + OFF_BOARD_ARC_NM
                box = round_box(box[:2], box[2:], margin)
            add(tr["net"], [tr["layer"]], kind, shape, box, tr)
    for via in board["vias"]:
        if via["net"]:
            at, layers = via["pos_nm"], via_layers(board, via)
            shape = (at, at, via["size_nm"] / 2.0)
            add(via["net"], layers, "round", shape, round_box(*shape), via, (at, at, via["drill_nm"] / 2.0),
                *_bare_layers(via["node"], layers))
    if links is None:
        for shape in board["shapes"]:
            if shape["polys"]:
                add(shape["net"], shape["layers"], "polys", shape["polys"], _bbox_of_polys(shape["polys"]), shape)
        for zone in board["zones"]:
            if not zone["is_rule_area"] and zone["net"]:
                for layer, ring in zone["filled_polygons"]:
                    add(zone["net"], [layer], "fill", _Fill(ring), _bbox_of_polys([ring]), zone)

    result = {}
    for net in sorted(nets):
        pads, items = nets[net]
        parent = list(range(len(items)))

        def find(x):
            while parent[x] != x:
                parent[x] = parent[parent[x]]
                x = parent[x]
            return x

        active = []
        for i in sorted(range(len(items)), key=lambda k: items[k].box[0]):
            item = items[i]
            active = [j for j in active if items[j].box[2] >= item.box[0]]
            for j in active:
                other = items[j]
                layers = item.layers & other.layers
                if not layers or not _boxes_overlap_nm(item.box, other.box):
                    continue
                if links is None and find(i) == find(j):
                    continue
                # KiCad does not connect the islands of one zone to each other.
                if item.owner is other.owner and item.kind == "fill":
                    continue
                if item.meets(other, layers):
                    parent[find(j)] = find(i)
                    if links is not None:
                        links.append((item.owner, other.owner))
            active.append(i)

        clusters = defaultdict(list)
        for i in range(len(items)):
            clusters[find(i)].append(i)
        result[net] = pads, items, list(clusters.values())
    return result


def pad_components(board, excluded_pad_indices=frozenset(), *, links=None):
    """Group pad indices by copper contact on each net.

    For route comparisons, supply a list for direct contacts. These exclude zones.
    Use board indices for pads because two pads can have the same UUID.
    """
    result = {}
    for net, (pads, _, clusters) in _copper_clusters(board, excluded_pad_indices, links).items():
        if pads or links is not None:
            groups = ([pads[i] for i in cluster if i < len(pads)] for cluster in clusters)
            result[net] = [group for group in groups if group]
    return result


def open_connections(board, excluded_pad_indices=frozenset()):
    """Count the open connections of a parsed board as KiCad's connectivity does.

    A net with N separate pieces of copper has N - 1 open connections. A track, a via or a graphic
    that touches no pad is a piece. A zone island that touches nothing is not: KiCad leaves
    it out of the ratsnest.

    One KiCad 10 detail is not repeated here. If a via or track touches copper of a second net and
    no pad of its own net, KiCad counts it on the second net. Such a board has a short circuit.
    """
    for shape in board["shapes"]:
        if not shape["polys"]:
            raise ValueError(f"cannot count connections: no outline for a {shape['node'].head} on net {shape['net']}")
    total = 0
    for _, items, clusters in _copper_clusters(board, excluded_pad_indices).values():
        pieces = sum(len(cluster) > 1 or items[cluster[0]].kind != "fill" for cluster in clusters)
        total += max(0, pieces - 1)
    return total


def open_count(listed):
    """The length of KiCad's `unconnected_items` list, or None if KiCad can have cut the list short."""
    return len(listed) if len(listed) < DRC_UNCONNECTED_CAP else None


def _listed_opens(report_path):
    """open_count() of the list in a DRC report."""
    with open(report_path, encoding="utf-8") as f:
        return open_count(json.load(f).get("unconnected_items", []))


def opens_past_cap(board, excluded_pad_indices=frozenset()):
    """Count the open connections of a board whose list KiCad cut short. The list is a lower bound."""
    count = open_connections(board, excluded_pad_indices)
    if count < DRC_UNCONNECTED_CAP:
        raise SystemExit(f"the board's copper gives {count} open connections, but KiCad lists {DRC_UNCONNECTED_CAP}")
    return count


def connection_counts(board_path, refill=False, *, run_hidden_fn, copy_rules_fn, pad_place_fn,
                      include_board=False, kicad_cli=None):
    """SWIG-free `kicad_roundtrip.connection_counts`. The count is the length of the list in
    KiCad's DRC report. If KiCad can have cut that list short, the count is open_connections()
    of the same board. "unconnected_source" names the method: "kicad-cli" or "geometry"."""
    with open(board_path, encoding="utf-8") as f:
        raw_text = f.read()
    board = parse_board(raw_text, board_path=board_path)
    has_pours = any(not z["is_rule_area"] and z["net"] for z in board["zones"])

    with tempfile.TemporaryDirectory(prefix="hr-noswig-conn-") as tmp:
        def listed_opens(board_file, report_name, *options):
            report = os.path.join(tmp, report_name)
            cmd = [kicad_cli or "kicad-cli", "pcb", "drc", "--format", "json", "--severity-error", *options]
            proc = run_hidden_fn(cmd + ["--output", report, board_file],
                                 check=False, capture_output=True, text=True)
            if proc.returncode != 0 or not os.path.exists(report):
                raise SystemExit(f"kicad-cli drc failed ({proc.returncode}): {proc.stderr.strip()[-500:]}")
            return _listed_opens(report)

        # KiCad can write a .kicad_prl file even for a read-only DRC.
        working_board = os.path.join(tmp, os.path.basename(board_path))
        shutil.copyfile(board_path, working_board)
        copy_rules_fn(board_path, working_board)
        working_text = raw_text
        refilled = refill and has_pours
        unconn_all = listed_opens(working_board, "all.drc.json",
                                  *(["--refill-zones", "--save-board"] if refilled else []))
        if refilled:
            with open(working_board, encoding="utf-8") as f:
                working_text = f.read()
            board = parse_board(working_text, board_path=working_board)
        off = off_board_pads_from_board(board, pad_place_fn)
        off_ids = {id(p) for p, _ in off}
        excluded = frozenset(i for i, p in enumerate(board["pads"]) if id(p) in off_ids)

        source = "kicad-cli"
        if unconn_all is None:
            source = "geometry"
            unconn_all = opens_past_cap(board)
            unconn_onboard = open_connections(board, excluded) if off else unconn_all
        elif not off:
            unconn_onboard = unconn_all
        else:
            disc_board = os.path.join(tmp, "onboard_" + os.path.basename(board_path))
            disc_text = _disconnect_pads_text(working_text, [p for p, _ in off], board["inline_nets"])
            with open(disc_board, "w", encoding="utf-8", newline="\n") as f:
                f.write(disc_text)
            copy_rules_fn(working_board, disc_board)
            unconn_onboard = listed_opens(disc_board, "onboard.drc.json")
            if unconn_onboard is None:
                source = "geometry"
                unconn_onboard = opens_past_cap(board, excluded)

    result = {
        "unconnected": unconn_onboard,
        "unconnected_all": unconn_all,
        "off_board_pads": [entry for _, entry in off],
        "unconnected_source": source,
    }
    if include_board:
        result.update(board=board, off=off)
    return result


def read_for_scoring(board_path, refill=False, *, kicad_cli=None, checked_drc=None):
    """Read the same board copy that KiCad checks, with any new zone fills."""
    import kicad_roundtrip as rt
    # A preview already ran DRC and saved the fills on this exact copy. Only off-board
    # pads or a truncated report require the full recount.
    if checked_drc is not None and not refill:
        count = open_count(checked_drc["unconnected_items"])
        with open(board_path, encoding="utf-8") as f:
            board = parse_board(f.read(), board_path=board_path)
        if count is not None and not off_board_pads_from_board(board, rt.pad_place):
            return dict(board=board, off=[], unconnected=count, unconnected_all=count,
                        off_board_pads=[], unconnected_source="kicad-cli")
    return connection_counts(board_path, refill, run_hidden_fn=rt.run_hidden,
                             copy_rules_fn=rt.copy_project_rules, pad_place_fn=rt.pad_place,
                             include_board=True, kicad_cli=kicad_cli)


def pads(board_path):
    """SWIG-free `kicad_roundtrip.pads`: {REF-PIN: [[x_um, -y_um], ...]}."""
    with open(board_path, encoding="utf-8") as f:
        board = parse_board(f.read(), board_path=board_path)
    out = {}
    for fp in board["footprints"]:
        ref = fp["ref"]
        for pad in fp["pads"]:
            num = pad["number"]
            if not num:
                continue
            px, py = pad["pos_nm"]
            out.setdefault(f"{ref}-{num}", []).append([px / 1000.0, -py / 1000.0])
    return out


def _arc_length_nm(start, mid, end):
    pts = _arc_points_nm(start, mid, end, OFF_BOARD_ARC_NM)
    return sum(math.hypot(b[0] - a[0], b[1] - a[1]) for a, b in zip(pts, pts[1:]))


def copper_stats(board_path):
    """SWIG-free `kicad_roundtrip.copper_stats`: tracks, track_mm, vias."""
    with open(board_path, encoding="utf-8") as f:
        board = parse_board(f.read(), board_path=board_path)
    return board_copper_stats(board)


def board_copper_stats(board):
    tracks = len(board["tracks"])
    vias = len(board["vias"])
    length_nm = 0.0
    for tr in board["tracks"]:
        if tr["kind"] == "segment":
            a, b = tr["start_nm"], tr["end_nm"]
            length_nm += math.hypot(b[0] - a[0], b[1] - a[1])
        else:
            length_nm += _arc_length_nm(tr["start_nm"], tr["mid_nm"], tr["end_nm"])
    return {"tracks": tracks, "track_mm": round(length_nm / 1e6, 1), "vias": vias}


def class_width_tracks(board_path):
    """SWIG-free track tuples `(net, class_name, width_nm, length_mm)` for `class_width_issues`."""
    with open(board_path, encoding="utf-8") as f:
        board = parse_board(f.read(), board_path=board_path)
    out = []
    for tr in board["tracks"]:
        if tr["kind"] != "segment" or not tr["net"]:
            continue
        cnames = board["net_to_classes"].get(tr["net"], ["Default"])
        cls = ",".join(cnames)
        a, b = tr["start_nm"], tr["end_nm"]
        length_mm = math.hypot(b[0] - a[0], b[1] - a[1]) / 1e6
        out.append((tr["net"], cls, tr["width_nm"], length_mm))
    return out


# ---------------------------------------------------------------------------
# Incremental routing helpers (`tools/incremental_check.py`)
# ---------------------------------------------------------------------------

def move_part(src, dst, ref, dx_mm, dy_mm, *, copy_rules_fn):
    """SWIG-free `incremental_check.move_part`: translate footprint `ref` by `(dx_mm, dy_mm)`."""
    with open(src, encoding="utf-8") as f:
        text = f.read()
    board = parse_board(text, board_path=src)
    target = None
    for fp in board["footprints"]:
        if fp["ref"] == ref:
            target = fp
            break
    if target is None:
        raise SystemExit(f"no part {ref} on {src}")
    at_node = target["node"].find("at")
    if at_node is None:
        raise SystemExit(f"part {ref} on {src} has no (at ...)")
    new_x_nm = target["pos_nm"][0] + _mm_to_nm(dx_mm)
    new_y_nm = target["pos_nm"][1] + _mm_to_nm(dy_mm)
    if len(at_node.items) >= 4 and not at_node.items[3].is_list:
        repl = f"(at {_nm_to_mm(new_x_nm)} {_nm_to_mm(new_y_nm)} {at_node.atom(3)})"
    else:
        repl = f"(at {_nm_to_mm(new_x_nm)} {_nm_to_mm(new_y_nm)})"
    moved_text = _apply_span_edits(text, [(at_node.start, at_node.end, repl)])
    os.makedirs(os.path.dirname(os.path.abspath(dst)), exist_ok=True)
    with open(dst, "w", encoding="utf-8", newline="\n") as f:
        f.write(moved_text)
    copy_rules_fn(src, dst)
    return sorted({pad["net"] for pad in target["pads"] if pad["net"]})


def board_copper(path):
    """SWIG-free `incremental_check.board_copper`: tracks & vias by net in nm."""
    with open(path, encoding="utf-8") as f:
        board = parse_board(f.read(), board_path=path)
    out = {}
    for tr in board["tracks"]:
        a, b = tr["start_nm"], tr["end_nm"]
        ends = sorted([a, b])
        # KiCad GetLayerName returns user alias if defined, matching pcbnew
        layer_name = board["canonical_to_dsn"].get(tr["layer"], tr["layer"])
        item = ("track", layer_name, ends[0][0], ends[0][1], ends[1][0], ends[1][1], tr["width_nm"])
        out.setdefault(tr["net"], []).append(item)
    for v in board["vias"]:
        px, py = v["pos_nm"]
        item = ("via", "", px, py, px, py, v["size_nm"])
        out.setdefault(v["net"], []).append(item)
    return {net: sorted(items) for net, items in out.items()}


# ---------------------------------------------------------------------------
# Rule-corpus helpers (`tools/rule_corpus.py`)
# ---------------------------------------------------------------------------

def rule_corpus_info(board_path):
    """Extract pads `[(net, x_mm, y_mm)]`, pour nets, and pad copper geometry without `pcbnew`."""
    with open(board_path, encoding="utf-8") as f:
        board = parse_board(f.read(), board_path=board_path)
    cu_index = {name: idx for idx, name in enumerate(board["copper_canonical"])}
    pad_list = []
    copper = []
    for pad in board["pads"]:
        px, py = pad["pos_nm"]
        pad_list.append((pad["net"], px / 1e6, py / 1e6))
        layers = frozenset(cu_index[l] for l in pad["cu_layers"] if l in cu_index)
        bbox = pad["shape"]["bbox"]
        if layers and bbox is not None:
            copper.append({
                "net": pad["net"],
                "layers": layers,
                "box": (bbox[0] / 1e6, bbox[1] / 1e6, bbox[2] / 1e6, bbox[3] / 1e6),
                "polys": pad["shape"]["polys"],
            })
    pours = sorted({z["net"] for z in board["zones"] if not z["is_rule_area"] and z["net"]})
    return pad_list, pours, copper


def pad_copper_gap_mm(a, b, limit_mm=10.0):
    """Exact polygon-to-polygon gap (mm) between two SWIG-free pad copper dicts."""
    if not (a["layers"] & b["layers"]):
        return float("inf")
    dx = max(a["box"][0] - b["box"][2], b["box"][0] - a["box"][2], 0.0)
    dy = max(a["box"][1] - b["box"][3], b["box"][1] - a["box"][3], 0.0)
    low = math.hypot(dx, dy)
    if low >= limit_mm:
        return low
    best_nm = limit_mm * 1e6
    for pa in a["polys"]:
        for pb in b["polys"]:
            d = _poly_poly_dist_nm(pa, pb)
            if d == 0.0:
                return 0.0
            if d < best_nm:
                best_nm = d
    return best_nm / 1e6


# ---------------------------------------------------------------------------
# Schematic-to-board parity and schema pre-flight (plan item 198)
# ---------------------------------------------------------------------------

# Highest .kicad_pcb (version YYYYMMDD) supported by KiCad 10.0.9.
KICAD10_MAX_BOARD_VERSION = 20260206
# KiCad 10.99 nightly board version written by Sprocket, Backplane, and Cathode.
KICAD1099_NIGHTLY_BOARD_VERSION = 20261031

# Highest .kicad_sch (version YYYYMMDD) supported by stock KiCad 10.0.9.
# KiCad 10.99 emits newer headers (such as 20261031) that kicad-cli 10.0.9
# cannot load for --schematic-parity while still exiting with status 0.
KICAD10_MAX_SCHEMATIC_VERSION = 20260306
SCHEMATIC_SCHEMA_MISMATCH_CODE = "schematic_schema_mismatch"


def _sheet_files(root):
    for sheet in root.find_all("sheet"):
        for prop in sheet.find_all("property"):
            if prop.atom(1).strip().lower() in ("sheetfile", "sheet file"):
                yield prop


def stage_erc_sheets(src_pcb, dst_pcb, sheet_root):
    """Copy the sheets to one folder. Change only the file names in the copies."""
    source = Path(src_pcb).with_suffix(".kicad_sch")
    if not source.is_file():
        return False
    project = source.parent.resolve()
    allowed = Path(sheet_root).resolve()
    if not allowed.is_dir():
        raise ValueError("The permitted sheet folder does not exist.")
    target = Path(dst_pcb).with_suffix(".kicad_sch")
    names = {source.resolve(): target.name}
    queue = list(names)
    copies = {}
    for path in queue:
        if not path.is_relative_to(project) and not path.is_relative_to(allowed):
            raise ValueError("A sheet is outside the permitted folders.")
        if path.suffix.lower() != ".kicad_sch" or not path.is_file():
            raise ValueError("A sheet is absent or has an incorrect file type.")
        text = path.read_bytes().decode("utf-8")
        roots = parse_sexpr(text)
        if len(roots) != 1 or roots[0].head != "kicad_sch":
            raise ValueError("The file is not a KiCad schematic.")
        # Start at the end to keep the character positions of the other file names.
        for prop in reversed(list(_sheet_files(roots[0]))):
            name = prop.atom(2).replace("\\", "/")
            if not name or "$" in name:
                raise ValueError("A sheet file name is empty or contains a variable.")
            child = (path.parent / name).resolve()
            if child not in names:
                names[child] = f"{target.stem}.sheet-{len(names)}.kicad_sch"
                queue.append(child)
            token = prop.items[2]
            text = text[:token.start] + _quote_kicad_str(names[child]) + text[token.end:]
        copies[names[path]] = text

    target.parent.mkdir(parents=True, exist_ok=True)
    # Write the first sheet last. A partial copy cannot start an ERC.
    for name in reversed(copies):
        with (target.parent / name).open("xb") as out:
            out.write(copies[name].encode("utf-8"))
    return True


def parse_schematic_header_and_sheets(text):
    """Extract (version YYYYMMDD), (generator_version ...), and hierarchical sub-sheet paths."""
    roots = parse_sexpr(text)
    if not roots or roots[0].head != "kicad_sch":
        raise ValueError("not a KiCad .kicad_sch S-expression")
    root = roots[0]
    ver_node = root.find("version")
    version = None
    if ver_node is not None and len(ver_node.items) >= 2 and not ver_node.items[1].is_list:
        raw_ver = ver_node.atom(1)
        if raw_ver.isdigit():
            version = int(raw_ver)
    gen_node = root.find("generator_version")
    gen_ver = gen_node.atom(1) if (gen_node is not None and len(gen_node.items) >= 2) else ""

    names = (prop.atom(2).strip() for prop in _sheet_files(root))
    subsheets = list(dict.fromkeys(name for name in names if name))
    return {
        "version": version,
        "generator_version": gen_ver,
        "subsheets": subsheets,
    }


def inspect_schematic_schema(board_path, max_schema_version=KICAD10_MAX_SCHEMATIC_VERSION):
    """Inspect a companion root .kicad_sch and all referenced hierarchical sub-sheets.

    Returns a deterministic, path-free summary. Any sheet with a missing version or a
    version newer than `max_schema_version` triggers `schematic_schema_mismatch` before
    `kicad-cli` is invoked.
    """
    root_sch = os.path.splitext(board_path)[0] + ".kicad_sch"
    if not os.path.isfile(root_sch):
        return {
            "present": False,
            "status": "no_schematic",
            "refusal_code": None,
            "root_schematic": None,
            "max_supported_version": max_schema_version,
            "observed_max_version": None,
            "sheets": [],
            "mismatched_sheets": [],
            "missing_sheets": [],
            "outside_sheets": [],
            "detail": "",
        }

    root_dir = os.path.realpath(os.path.dirname(os.path.abspath(root_sch)))
    queue = [os.path.realpath(root_sch)]
    visited = set()
    sheets = []
    mismatched = []
    missing = []
    outside = []
    observed_max = None

    while queue:
        cur = queue.pop(0)
        if cur in visited:
            continue
        visited.add(cur)
        rel = os.path.relpath(cur, root_dir).replace("\\", "/")
        try:
            with open(cur, encoding="utf-8") as f:
                parsed = parse_schematic_header_and_sheets(f.read())
        except (OSError, ValueError) as exc:
            entry = {
                "file": rel,
                "version": None,
                "generator_version": "",
                "supported": False,
                "error": str(exc),
            }
            sheets.append(entry)
            mismatched.append(entry)
            continue

        ver = parsed["version"]
        if ver is not None and (observed_max is None or ver > observed_max):
            observed_max = ver
        supported = ver is not None and ver <= max_schema_version
        entry = {
            "file": rel,
            "version": ver,
            "generator_version": parsed["generator_version"],
            "supported": supported,
        }
        sheets.append(entry)
        if not supported:
            mismatched.append(entry)

        cur_dir = os.path.dirname(cur)
        for sub in parsed["subsheets"]:
            # KiCad can expand a variable or use an absolute path outside the copy.
            if sub.startswith(("/", "\\")) or ":" in sub or "$" in sub:
                outside.append("absolute path or variable in a sheet file name")
                continue
            sub_parts = [p for p in sub.replace("\\", "/").split("/") if p]
            cand = os.path.realpath(os.path.join(cur_dir, *sub_parts)) if sub_parts else ""
            try:
                common = os.path.commonpath([root_dir, cand])
            except ValueError:
                common = ""
            if common != root_dir:
                outside.append(sub)
                continue
            if os.path.isfile(cand):
                if cand not in visited:
                    queue.append(cand)
            else:
                sub_rel = os.path.relpath(cand, root_dir).replace("\\", "/")
                if sub_rel not in missing:
                    missing.append(sub_rel)

    if mismatched:
        first = mismatched[0]
        detail = (
            f"schematic '{first['file']}' has version {first['version']} "
            f"(max supported {max_schema_version}; {SCHEMATIC_SCHEMA_MISMATCH_CODE})"
        )
        return {
            "present": True,
            "status": "refused",
            "refusal_code": SCHEMATIC_SCHEMA_MISMATCH_CODE,
            "root_schematic": os.path.basename(root_sch),
            "max_supported_version": max_schema_version,
            "observed_max_version": observed_max,
            "sheets": sheets,
            "mismatched_sheets": mismatched,
            "missing_sheets": sorted(missing),
            "outside_sheets": sorted(set(outside)),
            "detail": detail,
        }

    return {
        "present": True,
        "status": "supported",
        "refusal_code": None,
        "root_schematic": os.path.basename(root_sch),
        "max_supported_version": max_schema_version,
        "observed_max_version": observed_max,
        "sheets": sheets,
        "mismatched_sheets": [],
        "missing_sheets": sorted(missing),
        "outside_sheets": sorted(set(outside)),
        "detail": "",
    }


def copy_companion_schematics(src_pcb, dst_pcb):
    """Copy companion root .kicad_sch and all referenced hierarchical sub-sheets beside `dst_pcb`."""
    src_sch = os.path.splitext(src_pcb)[0] + ".kicad_sch"
    if not os.path.isfile(src_sch):
        return False
    src_dir = os.path.realpath(os.path.dirname(os.path.abspath(src_sch)))
    dst_dir = os.path.dirname(os.path.abspath(dst_pcb))
    os.makedirs(dst_dir, exist_ok=True)
    dst_root_sch = os.path.splitext(dst_pcb)[0] + ".kicad_sch"
    if os.path.realpath(src_sch) != os.path.realpath(dst_root_sch):
        shutil.copyfile(src_sch, dst_root_sch)

    info = inspect_schematic_schema(src_pcb, max_schema_version=99999999)
    root_rel = os.path.basename(src_sch)
    for sh in info.get("sheets", []):
        rel = sh["file"]
        if rel == root_rel:
            continue
        src_sub = os.path.join(src_dir, *rel.split("/"))
        dst_sub = os.path.join(dst_dir, *rel.split("/"))
        if os.path.isfile(src_sub) and os.path.realpath(src_sub) != os.path.realpath(dst_sub):
            os.makedirs(os.path.dirname(dst_sub), exist_ok=True)
            shutil.copyfile(src_sub, dst_sub)
    return True


def summarize_schematic_parity(drc_data):
    """Extract schematic-vs-PCB parity findings from a KiCad DRC JSON report."""
    raw = drc_data.get("schematic_parity") or []
    by_type = {}
    violations = []
    net_conflicts = 0
    for entry in raw:
        vtype = str(entry.get("type", ""))
        by_type[vtype] = by_type.get(vtype, 0) + 1
        if vtype == "net_conflict":
            net_conflicts += 1
        items = [
            {
                "description": str(it.get("description", "")),
                "uuid": str(it.get("uuid", "")),
            }
            for it in (entry.get("items") or [])
        ]
        violations.append({
            "type": vtype,
            "severity": str(entry.get("severity", "")),
            "description": str(entry.get("description", "")),
            "items": items,
        })
    return {
        "parity_violations": len(violations),
        "net_conflict_count": net_conflicts,
        "parity_types": dict(sorted(by_type.items())),
        "violations": violations,
    }


def run_schematic_parity(
    board_path,
    report_path=None,
    *,
    run_hidden_fn=None,
    kicad_cli="kicad-cli",
    max_schema_version=KICAD10_MAX_SCHEMATIC_VERSION,
    require_schematic=False,
):
    """Run schema pre-flight and `kicad-cli pcb drc --schematic-parity --format json --severity-all`."""
    schema = inspect_schematic_schema(board_path, max_schema_version=max_schema_version)
    if not schema["present"]:
        return {
            "checked": False,
            "status": "missing_schematic" if require_schematic else "no_schematic",
            "refusal_code": None,
            "passed": not require_schematic,
            "parity_violations": 0,
            "net_conflict_count": 0,
            "parity_types": {},
            "violations": [],
            "detail": "companion .kicad_sch not found" if require_schematic else "",
            "schema": schema,
        }
    if schema["refusal_code"] == SCHEMATIC_SCHEMA_MISMATCH_CODE:
        return {
            "checked": False,
            "status": "refused",
            "refusal_code": SCHEMATIC_SCHEMA_MISMATCH_CODE,
            "passed": False,
            "parity_violations": 0,
            "net_conflict_count": 0,
            "parity_types": {},
            "violations": [],
            "detail": schema["detail"],
            "schema": schema,
        }

    def _exec(cmd):
        if run_hidden_fn is not None:
            return run_hidden_fn(cmd, check=False, capture_output=True, text=True)
        kwargs = {"check": False, "capture_output": True, "text": True}
        if os.name == "nt":
            kwargs["creationflags"] = 0x08000000
        return subprocess.run(cmd, **kwargs)

    tmp_ctx = None
    out_report = report_path
    if out_report is None:
        tmp_ctx = tempfile.TemporaryDirectory(prefix="hr-sch-parity-")
        out_report = os.path.join(tmp_ctx.name, "schematic_parity.drc.json")
    try:
        if os.path.exists(out_report):
            os.remove(out_report)
        cmd = [
            kicad_cli,
            "pcb",
            "drc",
            "--schematic-parity",
            "--format",
            "json",
            "--severity-all",
            "--output",
            out_report,
            board_path,
        ]
        proc = _exec(cmd)
        if proc.returncode != 0 or not os.path.isfile(out_report):
            raise RuntimeError(
                f"kicad-cli schematic-parity drc failed ({proc.returncode}): "
                f"{(proc.stderr or '').strip()[-400:]}"
            )
        if "Failed to fetch schematic netlist" in (proc.stderr or ""):
            return {
                "checked": False,
                "status": "refused",
                "refusal_code": SCHEMATIC_SCHEMA_MISMATCH_CODE,
                "passed": False,
                "parity_violations": 0,
                "net_conflict_count": 0,
                "parity_types": {},
                "violations": [],
                "detail": "kicad-cli failed to fetch schematic netlist for parity tests",
                "schema": schema,
            }
        with open(out_report, encoding="utf-8") as f:
            data = json.load(f)
    finally:
        if tmp_ctx is not None:
            tmp_ctx.cleanup()

    summary = summarize_schematic_parity(data)
    passed = summary["parity_violations"] == 0
    return {
        "checked": True,
        "status": "passed" if passed else "failed",
        "refusal_code": None,
        "passed": passed,
        "parity_violations": summary["parity_violations"],
        "net_conflict_count": summary["net_conflict_count"],
        "parity_types": summary["parity_types"],
        "violations": summary["violations"],
        "detail": "",
        "schema": schema,
    }
