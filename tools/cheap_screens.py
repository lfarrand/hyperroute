#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Step R3: four offline cheap screens on saved HyperRoute runs (pure Python, no KiCad required).

Reads saved board triples (`BOARD.dsn`, `BOARD.ses`, `BOARD.route.json`) produced with
`--profile-nets --profile-budget --profile-endgame --profile-residual --explain-unrouted`
and measures the expansion-reduction potential and verdict of four research screens from
`docs/PCB_ROUTING_SPEED_RESEARCH.md` and `docs/NEXT_STEPS.md`:

  1. Repeated-channel route copy
     Detect structurally isomorphic component/net channels (and standalone geometric net clones)
     under rigid 90-degree-step transforms, copy verified template routes to destination
     channels, verify destination clearances against foreign pads, keepouts, outline, and
     foreign copper, and sum the exact expansions spent re-routing verified copies.

  2. Pin-bank flow cut
     Build an optimistic layered max-flow / min-cut escape network (Dinic's algorithm) around
     every dense pin bank (>= 16 pads, including concentric interior rings on BGAs/PGAs and
     perimeter/pad-exit cuts on QFPs/connectors). Prove when `required_independent_nets >
     optimistic_boundary_capacity`, verify zero false positives on routed banks, and measure
     the share of expansions spent on provably exit-starved nets.

  3. Contested-exit trunk check
     Decompose routed multi-pin nets into trunks, identify repeatedly contested pin exits
     from negotiation conflict traces and `--explain-unrouted`, measure how often early trunks
     intrude into foreign contested pad exits, and compute the removable expansion share of
     CRoute-style clean-trunk retention guarded by a contested-exit release check.

  4. Conflict-linked repair vs fixed rectangle at equal budget
     Build the observed conflict graph from `--explain-unrouted` blockers and negotiation
     co-conflict overlaps, and compare MAPF-LNS2-style conflict-linked net selection against
     a fixed bounding-box repair rectangle around each open pad at equal net count and equal
     expansion budget: blocker recall, unrelated bystander waste, non-local blockers captured,
     and share of repair / total expansions saved.

Usage:
  python3 tools/cheap_screens.py --dir demos=OUT_DEMOS --dir krt=OUT_KRT \\
      --json summary.json --md README.md
  python3 tools/cheap_screens.py --board BOARD.dsn BOARD.ses BOARD.route.json
"""
import argparse
import collections
import dataclasses
import json
import math
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)

import session_copper as sc  # noqa: E402

UNIT_TO_UM = {"um": 1.0, "mm": 1000.0, "mil": 25.4, "inch": 25400.0}
STATIC_MARGIN_UM = 10.0
ROUTED_MARGIN_UM = 1.0
DEFAULT_EDGE_CLEARANCE_UM = 500.0
DEFAULT_HOLE_CLEARANCE_UM = 250.0
DEFAULT_HOLE_TO_HOLE_UM = 250.0
DEFAULT_VIA_DIA_UM = 600.0
DEFAULT_VIA_DRILL_UM = 300.0
CHANNEL_POS_TOL_UM = 55.0
CHANNEL_ROT_TOL_DEG = 0.5
_VIA_RE = re.compile(r"_([0-9]+(?:\.[0-9]+)?):([0-9]+(?:\.[0-9]+)?)_um$")


# ---------------------------------------------------------------------------
# Data structures
# ---------------------------------------------------------------------------


@dataclasses.dataclass
class Pad:
    idx: int
    ref: str
    pin: str
    image: str
    padstack: str
    x: float
    y: float
    rot: float
    side: str
    layers: frozenset
    net: int
    half_x: float
    half_y: float
    radius: float
    is_pth: bool


@dataclasses.dataclass
class Component:
    ref: str
    image: str
    x: float
    y: float
    side: str
    rot: float
    pad_indices: list


@dataclasses.dataclass
class Net:
    idx: int
    name: str
    pads: list
    width: float
    clearance: float
    via_dia: float
    via_drill: float
    class_name: str


@dataclasses.dataclass
class Keepout:
    kind: str  # "all", "wire", "via", "mask"
    layers: frozenset
    bbox: tuple  # (x0, y0, x1, y1)
    clearance: float
    allowed_net: str = ""


@dataclasses.dataclass
class BoardData:
    name: str
    layers: list
    layer_index: dict
    outline: list
    outline_bbox: tuple
    default_width: float
    default_clearance: float
    default_via_dia: float
    default_via_drill: float
    components: dict
    pads: list
    nets: list
    net_by_name: dict
    keepouts: list


@dataclasses.dataclass
class SessionData:
    # net_name -> list of (layer_idx, width_um, [(x0, y0), (x1, y1), ...])
    net_wires: dict
    # net_name -> list of (x_um, y_um, dia_um, drill_um, padstack)
    net_vias: dict


@dataclasses.dataclass
class ReportData:
    board: str
    grid_um: float
    grid_nx: int
    grid_ny: int
    connections: int
    connections_routed: int
    connections_off_board: int
    routing_expansions: int
    export_expansions: int
    negotiation_expansions: int
    negotiate_pass1_expansions: int
    negotiate_later_expansions: int
    endgame_expansions: int
    second_chance_expansions: int
    repair_expansions: int
    cleanup_expansions: int
    other_post_expansions: int
    negotiation_passes: int
    pass_nets: dict  # pass_num -> list of net dicts
    pass_conflicts: dict  # pass_num -> list of conflict dicts
    net_neg_exp: dict  # net_idx -> total negotiation exp
    net_neg_pass1_exp: dict  # net_idx -> pass 1 exp
    net_neg_later_exp: dict  # net_idx -> passes >= 2 exp
    net_endgame_exp: dict  # net_idx -> endgame exp
    net_second_chance_exp: dict  # net_idx -> second chance exp
    net_repair_exp: dict  # net_idx -> repair exp
    net_cleanup_exp: dict  # net_idx -> cleanup exp
    net_total_exp: dict  # net_idx -> sum of attributed phase exp
    unrouted_details: list  # raw unrouted_details list
    notes: list


# ---------------------------------------------------------------------------
# Fast 2D geometry & spatial hash (all lengths in um, DSN y-up coordinates)
# ---------------------------------------------------------------------------


def _rotate_xy(x, y, deg):
    r = deg % 360.0
    if abs(r) < 1e-6:
        return x, y
    if abs(r - 90.0) < 1e-6:
        return -y, x
    if abs(r - 180.0) < 1e-6:
        return -x, -y
    if abs(r - 270.0) < 1e-6:
        return y, -x
    rad = math.radians(r)
    c, s = math.cos(rad), math.sin(rad)
    return x * c - y * s, x * s + y * c


def place_point(px, py, comp_x, comp_y, comp_rot, back):
    """Exact HyperRoute DSN placement transform: R(rot) * (mirror_x if back) * pin + (x, y)."""
    lx = -px if back else px
    rx, ry = _rotate_xy(lx, py, comp_rot)
    return rx + comp_x, ry + comp_y


def point_to_seg_dist_sq(px, py, ax, ay, bx, by):
    vx, vy = bx - ax, by - ay
    l2 = vx * vx + vy * vy
    if l2 <= 1e-12:
        dx, dy = px - ax, py - ay
        return dx * dx + dy * dy
    t = ((px - ax) * vx + (py - ay) * vy) / l2
    if t < 0.0:
        t = 0.0
    elif t > 1.0:
        t = 1.0
    qx, qy = ax + t * vx, ay + t * vy
    dx, dy = px - qx, py - qy
    return dx * dx + dy * dy


def point_to_seg_dist(px, py, ax, ay, bx, by):
    return math.sqrt(point_to_seg_dist_sq(px, py, ax, ay, bx, by))


def _orient(ax, ay, bx, by, cx, cy):
    return (bx - ax) * (cy - ay) - (by - ay) * (cx - ax)


def _segs_intersect(ax, ay, bx, by, cx, cy, dx, dy):
    if max(ax, bx) < min(cx, dx) or max(cx, dx) < min(ax, bx):
        return False
    if max(ay, by) < min(cy, dy) or max(cy, dy) < min(ay, by):
        return False
    o1 = _orient(ax, ay, bx, by, cx, cy)
    o2 = _orient(ax, ay, bx, by, dx, dy)
    o3 = _orient(cx, cy, dx, dy, ax, ay)
    o4 = _orient(cx, cy, dx, dy, bx, by)
    if ((o1 > 0 and o2 < 0) or (o1 < 0 and o2 > 0)) and ((o3 > 0 and o4 < 0) or (o3 < 0 and o4 > 0)):
        return True
    eps = 1e-9
    if abs(o1) <= eps and min(ax, bx) - eps <= cx <= max(ax, bx) + eps and min(ay, by) - eps <= cy <= max(ay, by) + eps:
        return True
    if abs(o2) <= eps and min(ax, bx) - eps <= dx <= max(ax, bx) + eps and min(ay, by) - eps <= dy <= max(ay, by) + eps:
        return True
    if abs(o3) <= eps and min(cx, dx) - eps <= ax <= max(cx, dx) + eps and min(cy, dy) - eps <= ay <= max(cy, dy) + eps:
        return True
    if abs(o4) <= eps and min(cx, dx) - eps <= bx <= max(cx, dx) + eps and min(cy, dy) - eps <= by <= max(cy, dy) + eps:
        return True
    return False


def seg_to_seg_dist(ax, ay, bx, by, cx, cy, dx, dy):
    if _segs_intersect(ax, ay, bx, by, cx, cy, dx, dy):
        return 0.0
    return math.sqrt(min(
        point_to_seg_dist_sq(ax, ay, cx, cy, dx, dy),
        point_to_seg_dist_sq(bx, by, cx, cy, dx, dy),
        point_to_seg_dist_sq(cx, cy, ax, ay, bx, by),
        point_to_seg_dist_sq(dx, dy, ax, ay, bx, by),
    ))


def point_to_box_dist(px, py, x0, y0, x1, y1):
    dx = x0 - px if px < x0 else (px - x1 if px > x1 else 0.0)
    dy = y0 - py if py < y0 else (py - y1 if py > y1 else 0.0)
    return math.hypot(dx, dy)


def seg_to_box_dist(ax, ay, bx, by, x0, y0, x1, y1):
    if (x0 <= ax <= x1 and y0 <= ay <= y1) or (x0 <= bx <= x1 and y0 <= by <= y1):
        return 0.0
    if max(ax, bx) >= x0 and min(ax, bx) <= x1 and max(ay, by) >= y0 and min(ay, by) <= y1:
        # Check intersection with the 4 rectangle edges
        edges = ((x0, y0, x1, y0), (x1, y0, x1, y1), (x1, y1, x0, y1), (x0, y1, x0, y0))
        for ex0, ey0, ex1, ey1 in edges:
            if _segs_intersect(ax, ay, bx, by, ex0, ey0, ex1, ey1):
                return 0.0
    edges = ((x0, y0, x1, y0), (x1, y0, x1, y1), (x1, y1, x0, y1), (x0, y1, x0, y0))
    return min(seg_to_seg_dist(ax, ay, bx, by, ex0, ey0, ex1, ey1) for ex0, ey0, ex1, ey1 in edges)


def point_in_polygon(px, py, poly):
    if not poly or len(poly) < 3:
        return True
    inside = False
    n = len(poly)
    j = n - 1
    for i in range(n):
        xi, yi = poly[i]
        xj, yj = poly[j]
        if ((yi > py) != (yj > py)) and (px < (xj - xi) * (py - yi) / ((yj - yi) or 1e-18) + xi):
            inside = not inside
        j = i
    return inside


def point_to_polygon_edge_dist(px, py, poly):
    if not poly or len(poly) < 2:
        return 1e9
    best = 1e18
    n = len(poly)
    for i in range(n):
        ax, ay = poly[i]
        bx, by = poly[(i + 1) % n]
        d2 = point_to_seg_dist_sq(px, py, ax, ay, bx, by)
        if d2 < best:
            best = d2
    return math.sqrt(best)


class SpatialHash2D:
    """Deterministic 2D spatial hash for fast O(1) amortized geometric queries."""

    def __init__(self, cell_size=2000.0):
        self.cell = float(cell_size)
        self.buckets = collections.defaultdict(list)

    def _cells(self, x0, y0, x1, y1):
        c = self.cell
        ix0 = int(math.floor(x0 / c))
        iy0 = int(math.floor(y0 / c))
        ix1 = int(math.floor(x1 / c))
        iy1 = int(math.floor(y1 / c))
        for ix in range(ix0, ix1 + 1):
            for iy in range(iy0, iy1 + 1):
                yield (ix, iy)

    def insert(self, x0, y0, x1, y1, item_id):
        for key in self._cells(x0, y0, x1, y1):
            self.buckets[key].append(item_id)

    def query(self, x0, y0, x1, y1):
        seen = set()
        out = []
        for key in self._cells(x0, y0, x1, y1):
            bucket = self.buckets.get(key)
            if not bucket:
                continue
            for item_id in bucket:
                if item_id not in seen:
                    seen.add(item_id)
                    out.append(item_id)
        return out


# ---------------------------------------------------------------------------
# Specctra DSN / SES / Report parsers
# ---------------------------------------------------------------------------


def _find_child(node, head):
    for item in node[1:]:
        if isinstance(item, list) and item and item[0] == head:
            return item
    return None


def _find_all(node, head):
    return [item for item in node[1:] if isinstance(item, list) and item and item[0] == head]


def _parse_rule_width_clearance(rule_node, scale, default_w, default_c):
    w, c = default_w, default_c
    if not rule_node:
        return w, c
    for item in rule_node[1:]:
        if not isinstance(item, list) or len(item) < 2:
            continue
        if item[0] == "width":
            try:
                w = float(item[1]) * scale
            except ValueError:
                pass
        elif item[0] == "clearance":
            # Ignore typed clearances like (clearance 50 (type smd_smd))
            if any(isinstance(sub, list) and sub and sub[0] == "type" for sub in item[2:]):
                continue
            try:
                c = max(c, float(item[1]) * scale) if default_c == 0.0 else float(item[1]) * scale
            except ValueError:
                pass
    return w, c


def _parse_shape_bbox(shape_node, scale):
    """Return (layer_name, (x0, y0, x1, y1), radius) for a DSN shape list, or None."""
    if not isinstance(shape_node, list) or len(shape_node) < 3:
        return None
    kind = shape_node[0]
    layer = str(shape_node[1])
    nums = []
    for tok in shape_node[2:]:
        if isinstance(tok, list):
            break
        try:
            nums.append(float(tok) * scale)
        except ValueError:
            break
    if kind == "circle" and len(nums) >= 1:
        r = nums[0] * 0.5
        cx = nums[1] if len(nums) >= 3 else 0.0
        cy = nums[2] if len(nums) >= 3 else 0.0
        return layer, (cx - r, cy - r, cx + r, cy + r), r
    if kind == "rect" and len(nums) >= 4:
        x0, x1 = min(nums[0], nums[2]), max(nums[0], nums[2])
        y0, y1 = min(nums[1], nums[3]), max(nums[1], nums[3])
        return layer, (x0, y0, x1, y1), 0.5 * math.hypot(x1 - x0, y1 - y0)
    if kind == "polygon" and len(nums) >= 7:
        # (polygon layer aperture x0 y0 x1 y1 ...)
        coords = nums[1:]
        xs = coords[0::2]
        ys = coords[1::2]
        if xs and ys:
            x0, x1, y0, y1 = min(xs), max(xs), min(ys), max(ys)
            return layer, (x0, y0, x1, y1), 0.5 * math.hypot(x1 - x0, y1 - y0)
    if kind in ("path", "polyline_path") and len(nums) >= 5:
        w = nums[0] * 0.5
        coords = nums[1:]
        xs = coords[0::2]
        ys = coords[1::2]
        if xs and ys:
            x0, x1 = min(xs) - w, max(xs) + w
            y0, y1 = min(ys) - w, max(ys) + w
            return layer, (x0, y0, x1, y1), 0.5 * math.hypot(x1 - x0, y1 - y0)
    return None


def _parse_via_dims(name, padstacks):
    dia, drill = DEFAULT_VIA_DIA_UM, DEFAULT_VIA_DRILL_UM
    if name in padstacks:
        ps = padstacks[name]
        if ps["radius"] > 0:
            dia = ps["radius"] * 2.0
    m = _VIA_RE.search(name)
    if m:
        dia = float(m.group(1))
        drill = float(m.group(2))
    return dia, drill


def _resolve_layers(layer_name, layers, layer_index, back=False):
    nl = len(layers)
    if layer_name in ("signal", "power", "pcb"):
        return frozenset(range(nl))
    idx = layer_index.get(layer_name)
    if idx is None:
        return frozenset()
    if back:
        idx = nl - 1 - idx
    return frozenset((idx,))


def parse_dsn(dsn_text):
    """Parse a Specctra DSN into BoardData (micrometres, DSN y-up)."""
    parsed = sc.tree(dsn_text)
    if not parsed or not isinstance(parsed[0], list) or parsed[0][0].lower() != "pcb":
        raise ValueError("not a Specctra DSN: missing (pcb ...)")
    root = parsed[0]
    name = str(root[1]) if len(root) > 1 and not isinstance(root[1], list) else ""

    res_unit = "um"
    rnode = _find_child(root, "resolution")
    if rnode and len(rnode) >= 3:
        res_unit = str(rnode[1])
    unode = _find_child(root, "unit")
    unit = str(unode[1]) if unode and len(unode) >= 2 else res_unit
    if unit not in UNIT_TO_UM:
        raise ValueError(f"unknown DSN unit: {unit}")
    scale = UNIT_TO_UM[unit]

    structure = _find_child(root, "structure")
    if not structure:
        raise ValueError("missing (structure ...) in DSN")

    layers = [str(ln[1]) for ln in _find_all(structure, "layer") if len(ln) >= 2]
    layer_index = {ln: i for i, ln in enumerate(layers)}

    # Board outline
    outline = []
    for bnd in _find_all(structure, "boundary"):
        for item in bnd[1:]:
            if not isinstance(item, list) or len(item) < 4:
                continue
            if item[0] == "rect":
                try:
                    x0, y0, x1, y1 = [float(v) * scale for v in item[2:6]]
                    outline = [(x0, y0), (x1, y0), (x1, y1), (x0, y1)]
                except (ValueError, IndexError):
                    pass
            elif item[0] in ("path", "polygon") and len(item) >= 7:
                coords = []
                for tok in item[3:]:
                    if isinstance(tok, list):
                        break
                    try:
                        coords.append(float(tok) * scale)
                    except ValueError:
                        break
                pts = list(zip(coords[0::2], coords[1::2]))
                if len(pts) >= 3:
                    outline = pts
                    break
    if outline:
        xs = [p[0] for p in outline]
        ys = [p[1] for p in outline]
        outline_bbox = (min(xs), min(ys), max(xs), max(ys))
    else:
        outline_bbox = (-1e9, -1e9, 1e9, 1e9)

    default_w, default_c = _parse_rule_width_clearance(
        _find_child(structure, "rule"), scale, 200.0, 200.0
    )

    # Library: padstacks and images
    padstacks = {}
    images = {}
    lib = _find_child(root, "library")
    if lib:
        for ps in _find_all(lib, "padstack"):
            if len(ps) < 2:
                continue
            ps_name = str(ps[1])
            shapes = []
            max_r = 0.0
            bx0, by0, bx1, by1 = 1e18, 1e18, -1e18, -1e18
            layer_names = set()
            for sh in _find_all(ps, "shape"):
                for sub in sh[1:]:
                    res = _parse_shape_bbox(sub, scale)
                    if res is None:
                        continue
                    lname, (sx0, sy0, sx1, sy1), r = res
                    if lname == "hole":
                        continue
                    shapes.append((lname, (sx0, sy0, sx1, sy1), r))
                    layer_names.add(lname)
                    max_r = max(max_r, r)
                    bx0, by0 = min(bx0, sx0), min(by0, sy0)
                    bx1, by1 = max(bx1, sx1), max(by1, sy1)
            if bx0 > bx1:
                bx0 = by0 = bx1 = by1 = 0.0
            is_pth = ("signal" in layer_names or "power" in layer_names or "pcb" in layer_names
                      or len(layer_names) >= max(2, len(layers)))
            padstacks[ps_name] = {
                "shapes": shapes,
                "bbox": (bx0, by0, bx1, by1),
                "radius": max_r,
                "is_pth": is_pth,
            }

        for im in _find_all(lib, "image"):
            if len(im) < 2:
                continue
            im_name = str(im[1])
            pins = []
            for pn in _find_all(im, "pin"):
                rot = 0.0
                atoms = []
                for it in pn[1:]:
                    if isinstance(it, list):
                        if it and it[0] == "rotate" and len(it) >= 2:
                            try:
                                rot = float(it[1])
                            except ValueError:
                                pass
                    else:
                        atoms.append(str(it))
                if len(atoms) >= 4:
                    try:
                        pins.append((atoms[0], atoms[1], float(atoms[2]) * scale, float(atoms[3]) * scale, rot))
                    except ValueError:
                        pass
            im_keepouts = []
            for ktag, kkind in (("keepout", "all"), ("wire_keepout", "wire"), ("via_keepout", "via")):
                for ko in _find_all(im, ktag):
                    _collect_keepout(ko, kkind, scale, layers, layer_index, im_keepouts)
            images[im_name] = {"pins": pins, "keepouts": im_keepouts}

    # Structure vias
    default_via_dia, default_via_drill = DEFAULT_VIA_DIA_UM, DEFAULT_VIA_DRILL_UM
    for vn in _find_all(structure, "via"):
        for atom in vn[1:]:
            if not isinstance(atom, list):
                default_via_dia, default_via_drill = _parse_via_dims(str(atom), padstacks)
                break

    # Structure keepouts
    keepouts = []
    for ktag, kkind in (("keepout", "all"), ("wire_keepout", "wire"), ("via_keepout", "via")):
        for ko in _find_all(structure, ktag):
            _collect_keepout(ko, kkind, scale, layers, layer_index, keepouts)

    # Placement
    components = {}
    pads = []
    ref_pads = collections.defaultdict(list)
    pl = _find_child(root, "placement")
    if pl:
        for comp in _find_all(pl, "component"):
            if len(comp) < 2:
                continue
            im_name = str(comp[1])
            img = images.get(im_name, {"pins": [], "keepouts": []})
            for place in _find_all(comp, "place"):
                if len(place) < 6:
                    continue
                ref = str(place[1])
                try:
                    cx = float(place[2]) * scale
                    cy = float(place[3]) * scale
                    side = str(place[4]).lower()
                    rot = float(place[5])
                except ValueError:
                    continue
                back = side == "back"
                c_pad_indices = []
                for ps_name, pin_id, lx, ly, pin_rot in img["pins"]:
                    wx, wy = place_point(lx, ly, cx, cy, rot, back)
                    ps = padstacks.get(ps_name)
                    lset = set()
                    hx = hy = rad = 0.0
                    is_pth = False
                    if ps:
                        is_pth = ps["is_pth"]
                        rad = ps["radius"]
                        x0, y0, x1, y1 = ps["bbox"]
                        eff_rot = (rot + (-pin_rot if back else pin_rot)) % 360.0
                        corners = [
                            _rotate_xy(-x if back else x, y, eff_rot)
                            for x in (x0, x1)
                            for y in (y0, y1)
                        ]
                        hx = 0.5 * (max(p[0] for p in corners) - min(p[0] for p in corners))
                        hy = 0.5 * (max(p[1] for p in corners) - min(p[1] for p in corners))
                        for lname, _, _ in ps["shapes"]:
                            lset.update(_resolve_layers(lname, layers, layer_index, back))
                    if not lset and layers:
                        lset = {len(layers) - 1 if back else 0}
                    pidx = len(pads)
                    pad = Pad(
                        idx=pidx,
                        ref=ref,
                        pin=pin_id,
                        image=im_name,
                        padstack=ps_name,
                        x=wx,
                        y=wy,
                        rot=(rot + pin_rot) % 360.0,
                        side=side,
                        layers=frozenset(lset),
                        net=-1,
                        half_x=hx,
                        half_y=hy,
                        radius=rad,
                        is_pth=is_pth,
                    )
                    pads.append(pad)
                    c_pad_indices.append(pidx)
                    ref_pads[ref].append(pidx)
                for ko in img["keepouts"]:
                    kx0, ky0, kx1, ky1 = ko.bbox
                    corners = [
                        place_point(x, y, cx, cy, rot, back)
                        for x in (kx0, kx1)
                        for y in (ky0, ky1)
                    ]
                    klayers = frozenset((len(layers) - 1 - l if back else l) for l in ko.layers)
                    keepouts.append(Keepout(
                        kind=ko.kind,
                        layers=klayers,
                        bbox=(min(p[0] for p in corners), min(p[1] for p in corners),
                              max(p[0] for p in corners), max(p[1] for p in corners)),
                        clearance=ko.clearance,
                        allowed_net=ko.allowed_net,
                    ))
                components[ref] = Component(
                    ref=ref,
                    image=im_name,
                    x=cx,
                    y=cy,
                    side=side,
                    rot=rot,
                    pad_indices=c_pad_indices,
                )

    # Network: resolve REF-PIN matching src/dsn_reader.cpp
    def _match_refpin(refpin):
        out = []
        pos = refpin.find("-")
        while pos > 0:
            r = refpin[:pos]
            p = refpin[pos + 1:]
            if r in ref_pads:
                for pidx in ref_pads[r]:
                    pid = pads[pidx].pin
                    if pid == p or (pid.startswith(p + "@")):
                        out.append((pidx, pid == p))
                if out:
                    return out
            pos = refpin.find("-", pos + 1)
        return out

    nets = []
    net_by_name = {}
    nw = _find_child(root, "network")
    if nw:
        net_nodes = _find_all(nw, "net")
        explicit_at = set()
        for nn in net_nodes:
            pins_node = _find_child(nn, "pins")
            if not pins_node:
                continue
            for tok in pins_node[1:]:
                if isinstance(tok, list) or "@" not in str(tok):
                    continue
                for pidx, exact in _match_refpin(str(tok)):
                    if exact:
                        explicit_at.add(pidx)

        for nn in net_nodes:
            if len(nn) < 2:
                continue
            nname = str(nn[1])
            nidx = len(nets)
            npads = []
            pins_node = _find_child(nn, "pins")
            if pins_node:
                for tok in pins_node[1:]:
                    if isinstance(tok, list):
                        continue
                    for pidx, exact in _match_refpin(str(tok)):
                        if not exact and pidx in explicit_at:
                            continue
                        pads[pidx].net = nidx
                        npads.append(pidx)
            net_obj = Net(
                idx=nidx,
                name=nname,
                pads=npads,
                width=default_w,
                clearance=default_c,
                via_dia=default_via_dia,
                via_drill=default_via_drill,
                class_name="",
            )
            nets.append(net_obj)
            net_by_name[nname] = nidx

        # Net classes
        for cl in _find_all(nw, "class"):
            if len(cl) < 2:
                continue
            cname = str(cl[1])
            cw, cc = _parse_rule_width_clearance(_find_child(cl, "rule"), scale, default_w, default_c)
            cv_dia, cv_drill = default_via_dia, default_via_drill
            circuit = _find_child(cl, "circuit")
            if circuit:
                uv = _find_child(circuit, "use_via")
                if uv and len(uv) >= 2:
                    cv_dia, cv_drill = _parse_via_dims(str(uv[1]), padstacks)
            for item in cl[2:]:
                if isinstance(item, list):
                    continue
                nidx = net_by_name.get(str(item))
                if nidx is not None:
                    nets[nidx].width = max(nets[nidx].width, cw)
                    nets[nidx].clearance = max(nets[nidx].clearance, cc)
                    nets[nidx].via_dia = cv_dia
                    nets[nidx].via_drill = cv_drill
                    nets[nidx].class_name = cname

    return BoardData(
        name=name,
        layers=layers,
        layer_index=layer_index,
        outline=outline,
        outline_bbox=outline_bbox,
        default_width=default_w,
        default_clearance=default_c,
        default_via_dia=default_via_dia,
        default_via_drill=default_via_drill,
        components=components,
        pads=pads,
        nets=nets,
        net_by_name=net_by_name,
        keepouts=keepouts,
    )


def _collect_keepout(ko_node, kind, scale, layers, layer_index, out):
    allowed_net = ""
    if len(ko_node) > 1 and not isinstance(ko_node[1], list):
        kid = str(ko_node[1])
        if kid.startswith("kr_graphic|mask|"):
            kind = "mask"
            for part in kid.split("|")[3:]:
                if part.startswith("net="):
                    try:
                        allowed_net = bytes.fromhex(part[4:]).decode("utf-8")
                    except ValueError:
                        pass
    _, kc = _parse_rule_width_clearance(_find_child(ko_node, "rule"), scale, 0.0, 0.0)
    for item in ko_node[1:]:
        if not isinstance(item, list) or not item:
            continue
        if item[0] in ("rule", "window"):
            continue
        res = _parse_shape_bbox(item, scale)
        if res is None:
            continue
        lname, bbox, _ = res
        lset = _resolve_layers(lname, layers, layer_index, back=False)
        if lset:
            out.append(Keepout(kind=kind, layers=lset, bbox=bbox, clearance=kc, allowed_net=allowed_net))


def parse_ses(ses_text, board):
    """Parse a Specctra SES into SessionData (micrometres, DSN y-up)."""
    unit, value = sc.resolution(ses_text)
    if unit not in UNIT_TO_UM or value <= 0:
        raise ValueError(f"unsupported session resolution: {unit} {value}")
    scale = UNIT_TO_UM[unit] / value
    items_by_net, padstacks = sc.session_items(ses_text)

    net_wires = collections.defaultdict(list)
    net_vias = collections.defaultdict(list)
    for net_name, items in items_by_net.items():
        for item in items:
            if item[0] == "wire":
                lidx = board.layer_index.get(item[1])
                if lidx is None:
                    continue
                w_um = item[2] * scale
                pts = [(x * scale, y * scale) for x, y in item[3]]
                if len(pts) >= 2:
                    net_wires[net_name].append((lidx, w_um, pts))
            elif item[0] == "via":
                ps_name = item[1]
                vx, vy = item[2] * scale, item[3] * scale
                ps_info = padstacks.get(ps_name)
                dia = ps_info[0] * scale if ps_info else board.default_via_dia
                drill_nm = sc.drill_nm(ps_name)
                drill = drill_nm / 1000.0 if drill_nm is not None else board.default_via_drill
                net_vias[net_name].append((vx, vy, dia, drill, ps_name))
    return SessionData(net_wires=dict(net_wires), net_vias=dict(net_vias))


def parse_report(report_dict, board, board_name=""):
    """Extract phase, per-net, conflict, and unrouted telemetry from a hyperroute --report JSON."""
    phases = report_dict.get("phases") or []
    routing_exp = 0
    export_exp = 0
    neg_exp = 0
    neg_p1_exp = 0
    neg_later_exp = 0
    endgame_exp = 0
    sc_exp = 0
    repair_exp = 0
    cleanup_exp = 0
    other_post_exp = 0
    neg_passes = 0

    pass_nets = {}
    pass_conflicts = {}
    net_neg = collections.defaultdict(int)
    net_neg_p1 = collections.defaultdict(int)
    net_neg_later = collections.defaultdict(int)
    net_endgame = collections.defaultdict(int)
    net_sc = collections.defaultdict(int)
    net_repair = collections.defaultdict(int)
    net_cleanup = collections.defaultdict(int)

    for ph in phases:
        pname = str(ph.get("phase") or "")
        exp = int(ph.get("expansions") or 0)
        if pname in ("export", "explain"):
            export_exp += exp
            continue
        routing_exp += exp
        m = re.match(r"^negotiate\s+(\d+)$", pname)
        if m:
            pnum = int(m.group(1))
            neg_passes = max(neg_passes, pnum)
            neg_exp += exp
            if pnum == 1:
                neg_p1_exp += exp
            else:
                neg_later_exp += exp
            cols = ph.get("net_columns") or []
            rows = ph.get("nets") or []
            if cols and rows:
                parsed_rows = []
                for row in rows:
                    d = dict(zip(cols, row))
                    nidx = int(d["net"])
                    nexp = int(d.get("expansions") or 0) + int(d.get("solo_expansions") or 0)
                    net_neg[nidx] += nexp
                    if pnum == 1:
                        net_neg_p1[nidx] += nexp
                    else:
                        net_neg_later[nidx] += nexp
                    parsed_rows.append(d)
                pass_nets[pnum] = parsed_rows
            ccols = ph.get("conflict_columns") or []
            crows = ph.get("conflicts") or []
            if ccols and crows:
                pass_conflicts[pnum] = [dict(zip(ccols, row)) for row in crows]
        elif pname == "endgame":
            endgame_exp += exp
            for att in ph.get("endgame_attempts") or []:
                nidx = int(att["net"])
                e = 0
                if isinstance(att.get("seeded"), dict):
                    e += int(att["seeded"].get("expansions") or 0)
                if isinstance(att.get("whole"), dict):
                    e += int(att["whole"].get("expansions") or 0)
                net_endgame[nidx] += e
        elif pname == "second chance":
            sc_exp += exp
            for u in (ph.get("budget") or {}).get("units") or []:
                nidx = board.net_by_name.get(u.get("net", ""))
                if nidx is not None:
                    net_sc[nidx] += int(u.get("spent") or 0)
        elif pname == "repair":
            repair_exp += exp
            for u in (ph.get("budget") or {}).get("units") or []:
                nidx = board.net_by_name.get(u.get("net", ""))
                if nidx is not None:
                    net_repair[nidx] += int(u.get("spent") or 0)
        elif pname == "cleanup":
            cleanup_exp += exp
            for ch in ph.get("cleanup_choices") or []:
                nidx = int(ch["net"])
                net_cleanup[nidx] += int(ch.get("expansions") or 0)
        elif pname == "cleanup second chance":
            other_post_exp += exp
            for u in (ph.get("budget") or {}).get("units") or []:
                nidx = board.net_by_name.get(u.get("net", ""))
                if nidx is not None:
                    net_sc[nidx] += int(u.get("spent") or 0)
        else:
            other_post_exp += exp

    if not phases:
        routing_exp = int(report_dict.get("expansions") or 0)

    net_total = {}
    all_nidx = (set(net_neg) | set(net_endgame) | set(net_sc) | set(net_repair) | set(net_cleanup))
    for nidx in all_nidx:
        net_total[nidx] = (
            net_neg.get(nidx, 0)
            + net_endgame.get(nidx, 0)
            + net_sc.get(nidx, 0)
            + net_repair.get(nidx, 0)
            + net_cleanup.get(nidx, 0)
        )

    return ReportData(
        board=board_name or board.name,
        grid_um=float(report_dict.get("grid_um") or 100.0),
        grid_nx=int(report_dict.get("grid_nx") or 0),
        grid_ny=int(report_dict.get("grid_ny") or 0),
        connections=int(report_dict.get("connections") or 0),
        connections_routed=int(report_dict.get("connections_routed") or 0),
        connections_off_board=int(report_dict.get("connections_off_board") or 0),
        routing_expansions=routing_exp,
        export_expansions=export_exp,
        negotiation_expansions=neg_exp,
        negotiate_pass1_expansions=neg_p1_exp,
        negotiate_later_expansions=neg_later_exp,
        endgame_expansions=endgame_exp,
        second_chance_expansions=sc_exp,
        repair_expansions=repair_exp,
        cleanup_expansions=cleanup_exp,
        other_post_expansions=other_post_exp,
        negotiation_passes=neg_passes,
        pass_nets=pass_nets,
        pass_conflicts=pass_conflicts,
        net_neg_exp=dict(net_neg),
        net_neg_pass1_exp=dict(net_neg_p1),
        net_neg_later_exp=dict(net_neg_later),
        net_endgame_exp=dict(net_endgame),
        net_second_chance_exp=dict(net_sc),
        net_repair_exp=dict(net_repair),
        net_cleanup_exp=dict(net_cleanup),
        net_total_exp=net_total,
        unrouted_details=list(report_dict.get("unrouted_details") or []),
        notes=list(report_dict.get("notes") or []),
    )


# ---------------------------------------------------------------------------
# Screen 1: Repeated-channel route copy
# ---------------------------------------------------------------------------


def _apply_rigid(x, y, src_ox, src_oy, dst_ox, dst_oy, rot_deg):
    rx, ry = _rotate_xy(x - src_ox, y - src_oy, rot_deg)
    return rx + dst_ox, ry + dst_oy


def _quantize_rot90(delta_deg):
    d = delta_deg % 360.0
    for target in (0.0, 90.0, 180.0, 270.0):
        diff = abs(((d - target + 180.0) % 360.0) - 180.0)
        if diff <= CHANNEL_ROT_TOL_DEG:
            return target
    return None


def _pad_geom_matches(pa, pb, rot_deg, tol=25.0):
    if pa.layers != pb.layers or pa.is_pth != pb.is_pth:
        return False
    if abs(pa.radius - pb.radius) > tol:
        return False
    if int(round(rot_deg)) % 180 == 90:
        return abs(pa.half_x - pb.half_y) <= tol and abs(pa.half_y - pb.half_x) <= tol
    return abs(pa.half_x - pb.half_x) <= tol and abs(pa.half_y - pb.half_y) <= tol


def _base_image(image_name):
    return image_name.split("::", 1)[0]


def _net_isomorphic_under(board, net_a_idx, net_b_idx, src_ox, src_oy, dst_ox, dst_oy, rot_deg):
    """True iff net_a and net_b have identical rules and 1-to-1 geometrically matching pads under T."""
    if net_a_idx == net_b_idx or net_a_idx < 0 or net_b_idx < 0:
        return False
    na = board.nets[net_a_idx]
    nb = board.nets[net_b_idx]
    if len(na.pads) < 2 or len(na.pads) != len(nb.pads):
        return False
    if abs(na.width - nb.width) > 1.0 or abs(na.clearance - nb.clearance) > 1.0:
        return False
    used = set()
    for pidx_a in na.pads:
        pa = board.pads[pidx_a]
        tx, ty = _apply_rigid(pa.x, pa.y, src_ox, src_oy, dst_ox, dst_oy, rot_deg)
        matched = None
        best_d = CHANNEL_POS_TOL_UM
        for pidx_b in nb.pads:
            if pidx_b in used:
                continue
            pb = board.pads[pidx_b]
            if not _pad_geom_matches(pa, pb, rot_deg):
                continue
            d = math.hypot(tx - pb.x, ty - pb.y)
            if d <= best_d:
                best_d = d
                matched = pidx_b
        if matched is None:
            return False
        used.add(matched)
    return True


def _detect_channels(board):
    """Find multi-component/multi-net repeated channels and standalone isomorphic net clones."""
    # Group components by (base_image, side) so KiCad ::N image suffixes do not break matching
    by_im_side = collections.defaultdict(list)
    for ref in sorted(board.components):
        comp = board.components[ref]
        if comp.pad_indices:
            by_im_side[(_base_image(comp.image), comp.side)].append(comp)

    comp_by_pos = dict(by_im_side)

    def _find_comp_at(base_img, side, tx, ty, expected_rot, exclude_ref):
        best = None
        best_d = CHANNEL_POS_TOL_UM
        for c in comp_by_pos.get((base_img, side), ()):
            if c.ref == exclude_ref:
                continue
            if _quantize_rot90(c.rot - expected_rot) != 0.0:
                continue
            d = math.hypot(c.x - tx, c.y - ty)
            if d <= best_d:
                best_d = d
                best = c
        return best

    # Map (ref, pin) -> pad
    pad_by_refpin = {(p.ref, p.pin): p for p in board.pads}

    # Discover maximal rigid-transform channel pairs between seed components
    # Sort component groups by pin count desc so big channel anchors seed first
    seed_groups = sorted(
        [(k, v) for k, v in by_im_side.items() if len(v) >= 2],
        key=lambda kv: (-len(kv[1][0].pad_indices), kv[0]),
    )

    # Disjoint-set / equivalence classes of channel net sets
    channel_groups = []  # list of dicts: {template_nets, copies: [(dst_nets, transform)]}
    claimed_channel_nets = set()

    for (_, _), comps in seed_groups:
        # Try grouping all components in this seed group into equivalence classes
        visited_seeds = set()
        for i, ca in enumerate(comps):
            if ca.ref in visited_seeds:
                continue
            # Build candidate transforms from ca to every later cb in comps
            members = []  # [(cb, rot_deg, net_map_a_to_b, comp_pairs)]
            for cb in comps[i + 1:]:
                if cb.ref in visited_seeds:
                    continue
                rot_deg = _quantize_rot90(cb.rot - ca.rot)
                if rot_deg is None:
                    continue
                # BFS from (ca, cb) over isomorphic internal nets
                comp_map = {ca.ref: cb.ref}
                rev_comp = {cb.ref: ca.ref}
                net_map = {}
                queue = collections.deque([(ca, cb)])
                while queue:
                    ua, ub = queue.popleft()
                    for pidx_a in ua.pad_indices:
                        pa = board.pads[pidx_a]
                        if pa.net < 0 or pa.net in net_map:
                            continue
                        pb = pad_by_refpin.get((ub.ref, pa.pin))
                        if pb is None or pb.net < 0 or pb.net == pa.net:
                            continue
                        if not _net_isomorphic_under(board, pa.net, pb.net, ca.x, ca.y, cb.x, cb.y, rot_deg):
                            continue
                        # Verify all components touched by pa.net map cleanly to pb.net's components
                        new_pairs = []
                        ok = True
                        for q_idx in board.nets[pa.net].pads:
                            qa = board.pads[q_idx]
                            q_comp = board.components.get(qa.ref)
                            if q_comp is None:
                                ok = False
                                break
                            if qa.ref in comp_map:
                                continue
                            tx, ty = _apply_rigid(q_comp.x, q_comp.y, ca.x, ca.y, cb.x, cb.y, rot_deg)
                            expected_rot = (q_comp.rot + rot_deg) % 360.0
                            qb_comp = _find_comp_at(_base_image(q_comp.image), q_comp.side, tx, ty, expected_rot, qa.ref)
                            if qb_comp is None or qb_comp.ref in rev_comp:
                                ok = False
                                break
                            # Must touch pb.net at the same pin
                            qb_pad = pad_by_refpin.get((qb_comp.ref, qa.pin))
                            if qb_pad is None or qb_pad.net != pb.net:
                                ok = False
                                break
                            new_pairs.append((q_comp, qb_comp))
                        if not ok:
                            continue
                        net_map[pa.net] = pb.net
                        for q_comp, qb_comp in new_pairs:
                            comp_map[q_comp.ref] = qb_comp.ref
                            rev_comp[qb_comp.ref] = q_comp.ref
                            queue.append((q_comp, qb_comp))
                # Require a true multi-net channel (>= 2 distinct isomorphic internal nets)
                # that doesn't overlap template and copy nets
                if len(net_map) >= 2 and not (set(net_map.keys()) & set(net_map.values())):
                    members.append((cb, rot_deg, net_map, comp_map))

            if not members:
                continue
            # Intersect template net keys present across at least 1 copy; keep unclaimed nets
            # Pick the common template nets (or union where each copy maps its matched subset)
            all_tmpl = set()
            for _, _, nm, _ in members:
                all_tmpl.update(nm.keys())
            usable_tmpl = sorted(n for n in all_tmpl if n not in claimed_channel_nets)
            if len(usable_tmpl) < 2:
                continue
            copies = []
            used_copy_nets = set(usable_tmpl)
            for cb, rot_deg, nm, cmap in members:
                filtered = {
                    na: nb for na, nb in sorted(nm.items())
                    if na in usable_tmpl and nb not in claimed_channel_nets and nb not in used_copy_nets
                }
                if len(filtered) >= 2:
                    copies.append({
                        "anchor_src": ca.ref,
                        "anchor_dst": cb.ref,
                        "transform": (ca.x, ca.y, cb.x, cb.y, rot_deg),
                        "net_map": filtered,
                        "comp_count": len(cmap),
                    })
                    used_copy_nets.update(filtered.values())
                    visited_seeds.add(cb.ref)
            if copies:
                visited_seeds.add(ca.ref)
                claimed_channel_nets.update(used_copy_nets)
                channel_groups.append({
                    "seed_image": _base_image(ca.image),
                    "template_anchor": ca.ref,
                    "template_nets": sorted(usable_tmpl),
                    "channel_count": 1 + len(copies),
                    "copies": copies,
                })

    # Level B: standalone geometrically isomorphic nets (not in a multi-net channel)
    # Canonical signature invariant under translation + 90-deg rotation
    def _net_rigid_signature(net):
        if len(net.pads) < 2 or len(net.pads) > 12:
            return None
        pts = [board.pads[i] for i in net.pads]
        best_sig = None
        best_origin = None
        best_rot = 0.0
        for rot in (0.0, 90.0, 180.0, 270.0):
            rpts = []
            for p in pts:
                rx, ry = _rotate_xy(p.x, p.y, rot)
                hx, hy = (p.half_y, p.half_x) if int(round(rot)) % 180 == 90 else (p.half_x, p.half_y)
                rpts.append((rx, ry, p.layers, p.is_pth, round(hx / 25.0), round(hy / 25.0), round(p.radius / 25.0)))
            min_x = min(t[0] for t in rpts)
            min_y = min(t[1] for t in rpts)
            norm = tuple(sorted(
                (round((t[0] - min_x) / 50.0), round((t[1] - min_y) / 50.0), tuple(sorted(t[2])), t[3], t[4], t[5], t[6])
                for t in rpts
            ))
            sig = (round(net.width), round(net.clearance), norm)
            if best_sig is None or sig < best_sig:
                best_sig = sig
                best_origin = (min_x, min_y)
                best_rot = rot
        return best_sig, best_origin, best_rot

    sig_buckets = collections.defaultdict(list)
    for net in board.nets:
        if net.idx in claimed_channel_nets:
            continue
        res = _net_rigid_signature(net)
        if res is None:
            continue
        sig, origin, rot = res
        sig_buckets[sig].append((net.idx, origin, rot))

    standalone_groups = []
    for sig in sorted(sig_buckets):
        bucket = sig_buckets[sig]
        if len(bucket) < 2:
            continue
        tmpl_idx, _, trot = bucket[0]
        pa0 = board.pads[board.nets[tmpl_idx].pads[0]]
        copies = []
        for dst_idx, _, drot in bucket[1:]:
            rot_deg = (trot - drot) % 360.0
            anchor_found = None
            for pidx_b in board.nets[dst_idx].pads:
                pb = board.pads[pidx_b]
                if _pad_geom_matches(pa0, pb, rot_deg):
                    if _net_isomorphic_under(board, tmpl_idx, dst_idx, pa0.x, pa0.y, pb.x, pb.y, rot_deg):
                        anchor_found = (pa0.x, pa0.y, pb.x, pb.y, rot_deg)
                        break
            if anchor_found is not None:
                copies.append({"dst_net": dst_idx, "transform": anchor_found})
        if copies:
            standalone_groups.append({"template_net": tmpl_idx, "copies": copies})

    return channel_groups, standalone_groups


def _build_clearance_index(board, session):
    """Build spatial hashes of all static pads, keepouts, routed wires, and routed vias."""
    pad_hash = SpatialHash2D(2000.0)
    for p in board.pads:
        pad_hash.insert(p.x - p.half_x, p.y - p.half_y, p.x + p.half_x, p.y + p.half_y, p.idx)

    ko_hash = SpatialHash2D(4000.0)
    for kidx, ko in enumerate(board.keepouts):
        x0, y0, x1, y1 = ko.bbox
        ko_hash.insert(x0, y0, x1, y1, kidx)

    wire_segs = []  # (net_idx, layer_idx, width_um, clearance_um, ax, ay, bx, by)
    wire_hash = SpatialHash2D(2000.0)
    for net_name, wires in session.net_wires.items():
        nidx = board.net_by_name.get(net_name, -1)
        clr = board.nets[nidx].clearance if nidx >= 0 else board.default_clearance
        for lidx, w_um, pts in wires:
            for (ax, ay), (bx, by) in zip(pts, pts[1:]):
                if abs(ax - bx) < 1e-6 and abs(ay - by) < 1e-6:
                    continue
                sidx = len(wire_segs)
                wire_segs.append((nidx, lidx, w_um, clr, ax, ay, bx, by))
                hw = w_um * 0.5
                wire_hash.insert(min(ax, bx) - hw, min(ay, by) - hw, max(ax, bx) + hw, max(ay, by) + hw, sidx)

    vias = []  # (net_idx, x, y, dia, drill, clearance)
    via_hash = SpatialHash2D(2000.0)
    for net_name, vlist in session.net_vias.items():
        nidx = board.net_by_name.get(net_name, -1)
        clr = board.nets[nidx].clearance if nidx >= 0 else board.default_clearance
        for vx, vy, dia, drill, _ in vlist:
            vidx = len(vias)
            vias.append((nidx, vx, vy, dia, drill, clr))
            r = dia * 0.5
            via_hash.insert(vx - r, vy - r, vx + r, vy + r, vidx)

    return {
        "pad_hash": pad_hash,
        "ko_hash": ko_hash,
        "wire_segs": wire_segs,
        "wire_hash": wire_hash,
        "vias": vias,
        "via_hash": via_hash,
    }


def _verify_copied_net(board, session, cindex, src_net_idx, dst_net_idx, transform,
                       ignore_nets=(), check_foreign_copper=True):
    """Transform template net copper by T and verify against destination pads, keepouts, outline, and copper.

    When `check_foreign_copper=False`, verifies static destination legality only (outline, foreign
    pads, keepouts) — matching a workflow that copies internal channel routes before routing
    boundary/global nets. When `check_foreign_copper=True`, also checks against already-routed
    baseline copper of non-ignored nets (strict drop-in check).
    """
    src_net = board.nets[src_net_idx]
    dst_net = board.nets[dst_net_idx]
    src_wires = session.net_wires.get(src_net.name, [])
    src_vias = session.net_vias.get(src_net.name, [])
    if not src_wires and not src_vias:
        return False, "template_unrouted"

    sox, soy, dox, doy, rot_deg = transform
    ignore = set(ignore_nets)
    ignore.add(dst_net_idx)

    pad_hash = cindex["pad_hash"]
    ko_hash = cindex["ko_hash"]
    wire_segs = cindex["wire_segs"]
    wire_hash = cindex["wire_hash"]
    vias = cindex["vias"]
    via_hash = cindex["via_hash"]
    ox0, oy0, ox1, oy1 = board.outline_bbox
    has_outline = bool(board.outline)

    # Compute template's minimum edge clearance so valid tight-edge boards aren't over-penalized
    edge_req = DEFAULT_EDGE_CLEARANCE_UM
    if has_outline:
        tmpl_min_edge = DEFAULT_EDGE_CLEARANCE_UM
        for _, w_um, pts in src_wires:
            for px, py in pts:
                d = point_to_polygon_edge_dist(px, py, board.outline) - w_um * 0.5
                if d < tmpl_min_edge:
                    tmpl_min_edge = d
        edge_req = max(0.0, min(DEFAULT_EDGE_CLEARANCE_UM, tmpl_min_edge - 5.0))

    # Check every transformed wire segment
    for lidx, w_um, pts in src_wires:
        w = max(w_um, dst_net.width)
        hw = w * 0.5
        tpts = [_apply_rigid(px, py, sox, soy, dox, doy, rot_deg) for px, py in pts]
        for (ax, ay), (bx, by) in zip(tpts, tpts[1:]):
            if abs(ax - bx) < 1e-6 and abs(ay - by) < 1e-6:
                continue
            if has_outline:
                if (min(ax, bx) < ox0 or max(ax, bx) > ox1 or min(ay, by) < oy0 or max(ay, by) > oy1):
                    return False, "outline"
                if not point_in_polygon(ax, ay, board.outline) or not point_in_polygon(bx, by, board.outline):
                    return False, "outline"
                if (point_to_polygon_edge_dist(ax, ay, board.outline) < hw + edge_req
                        or point_to_polygon_edge_dist(bx, by, board.outline) < hw + edge_req):
                    return False, "outline"

            pad_reach = hw + dst_net.clearance + STATIC_MARGIN_UM
            q0x, q0y = min(ax, bx) - pad_reach, min(ay, by) - pad_reach
            q1x, q1y = max(ax, bx) + pad_reach, max(ay, by) + pad_reach
            for pidx in pad_hash.query(q0x, q0y, q1x, q1y):
                p = board.pads[pidx]
                if p.net == dst_net_idx or lidx not in p.layers:
                    continue
                d = seg_to_box_dist(ax, ay, bx, by, p.x - p.half_x, p.y - p.half_y, p.x + p.half_x, p.y + p.half_y)
                if d < pad_reach - 1e-3:
                    return False, "foreign_pad"

            for kidx in ko_hash.query(q0x, q0y, q1x, q1y):
                ko = board.keepouts[kidx]
                if ko.kind == "via" or lidx not in ko.layers:
                    continue
                if ko.allowed_net and ko.allowed_net == dst_net.name:
                    continue
                req = hw + max(dst_net.clearance, ko.clearance) + STATIC_MARGIN_UM
                if seg_to_box_dist(ax, ay, bx, by, *ko.bbox) < req - 1e-3:
                    return False, "keepout"

            if check_foreign_copper:
                routed_reach = hw + dst_net.clearance + ROUTED_MARGIN_UM + 500.0
                for sidx in wire_hash.query(min(ax, bx) - routed_reach, min(ay, by) - routed_reach,
                                            max(ax, bx) + routed_reach, max(ay, by) + routed_reach):
                    onidx, olidx, ow, oclr, cx, cy, dx, dy = wire_segs[sidx]
                    if olidx != lidx or onidx in ignore:
                        continue
                    req = hw + ow * 0.5 + max(dst_net.clearance, oclr) + ROUTED_MARGIN_UM
                    if seg_to_seg_dist(ax, ay, bx, by, cx, cy, dx, dy) < req - 1e-3:
                        return False, "foreign_copper"

                for vidx in via_hash.query(min(ax, bx) - routed_reach, min(ay, by) - routed_reach,
                                           max(ax, bx) + routed_reach, max(ay, by) + routed_reach):
                    onidx, vx, vy, vdia, _, oclr = vias[vidx]
                    if onidx in ignore:
                        continue
                    req = hw + vdia * 0.5 + max(dst_net.clearance, oclr) + ROUTED_MARGIN_UM
                    if point_to_seg_dist(vx, vy, ax, ay, bx, by) < req - 1e-3:
                        return False, "foreign_copper"

    # Check every transformed via
    for vx, vy, dia, drill, _ in src_vias:
        tx, ty = _apply_rigid(vx, vy, sox, soy, dox, doy, rot_deg)
        vr = max(dia, dst_net.via_dia) * 0.5
        if has_outline:
            if not point_in_polygon(tx, ty, board.outline):
                return False, "outline"
            if point_to_polygon_edge_dist(tx, ty, board.outline) < vr + edge_req:
                return False, "outline"
        pad_reach = vr + dst_net.clearance + STATIC_MARGIN_UM
        for pidx in pad_hash.query(tx - pad_reach, ty - pad_reach, tx + pad_reach, ty + pad_reach):
            p = board.pads[pidx]
            if p.net == dst_net_idx:
                continue
            d = point_to_box_dist(tx, ty, p.x - p.half_x, p.y - p.half_y, p.x + p.half_x, p.y + p.half_y)
            if d < pad_reach - 1e-3:
                return False, "foreign_pad"
        for kidx in ko_hash.query(tx - pad_reach, ty - pad_reach, tx + pad_reach, ty + pad_reach):
            ko = board.keepouts[kidx]
            if ko.kind == "wire":
                continue
            if ko.allowed_net and ko.allowed_net == dst_net.name:
                continue
            req = vr + max(dst_net.clearance, ko.clearance) + STATIC_MARGIN_UM
            if point_to_box_dist(tx, ty, *ko.bbox) < req - 1e-3:
                return False, "keepout"
        if check_foreign_copper:
            routed_reach = vr + dst_net.clearance + ROUTED_MARGIN_UM + 500.0
            for sidx in wire_hash.query(tx - routed_reach, ty - routed_reach, tx + routed_reach, ty + routed_reach):
                onidx, _, ow, oclr, cx, cy, dx, dy = wire_segs[sidx]
                if onidx in ignore:
                    continue
                req = vr + ow * 0.5 + max(dst_net.clearance, oclr) + ROUTED_MARGIN_UM
                if point_to_seg_dist(tx, ty, cx, cy, dx, dy) < req - 1e-3:
                    return False, "foreign_copper"
            for vidx in via_hash.query(tx - routed_reach, ty - routed_reach, tx + routed_reach, ty + routed_reach):
                onidx, ovx, ovy, ovdia, ovdrill, oclr = vias[vidx]
                if onidx in ignore:
                    continue
                req = max(
                    vr + ovdia * 0.5 + max(dst_net.clearance, oclr) + ROUTED_MARGIN_UM,
                    drill * 0.5 + ovdrill * 0.5 + DEFAULT_HOLE_TO_HOLE_UM,
                )
                if math.hypot(tx - ovx, ty - ovy) < req - 1e-3:
                    return False, "foreign_copper"

    return True, "ok"


def screen_repeated_channel_copy(board, session, report, cindex=None):
    """Screen 1: repeated-channel route copy and standalone geometric net clones."""
    if cindex is None:
        cindex = _build_clearance_index(board, session)
    channel_groups, standalone_groups = _detect_channels(board)

    chan_candidate_nets = 0
    chan_verified_nets = 0
    chan_static_verified_nets = 0
    chan_fail_reasons = collections.Counter()
    chan_verified_exp = 0
    chan_verified_neg_exp = 0
    chan_static_exp = 0
    chan_static_neg_exp = 0
    chan_group_summaries = []

    for grp in channel_groups:
        grp_cand = 0
        grp_ver = 0
        grp_stat = 0
        grp_exp = 0
        grp_stat_exp = 0
        for cp in grp["copies"]:
            copy_net_set = set(cp["net_map"].values())
            for src_n, dst_n in sorted(cp["net_map"].items()):
                grp_cand += 1
                chan_candidate_nets += 1
                ok_stat, stat_why = _verify_copied_net(
                    board, session, cindex, src_n, dst_n, cp["transform"],
                    ignore_nets=copy_net_set, check_foreign_copper=False,
                )
                e = report.net_total_exp.get(dst_n, 0)
                ne = report.net_neg_exp.get(dst_n, 0)
                if ok_stat:
                    grp_stat += 1
                    chan_static_verified_nets += 1
                    grp_stat_exp += e
                    chan_static_exp += e
                    chan_static_neg_exp += ne
                    ok_drop, drop_why = _verify_copied_net(
                        board, session, cindex, src_n, dst_n, cp["transform"],
                        ignore_nets=copy_net_set, check_foreign_copper=True,
                    )
                    if ok_drop:
                        grp_ver += 1
                        chan_verified_nets += 1
                        grp_exp += e
                        chan_verified_exp += e
                        chan_verified_neg_exp += ne
                    else:
                        chan_fail_reasons[drop_why] += 1
                else:
                    chan_fail_reasons[stat_why] += 1
        chan_group_summaries.append({
            "seed_image": grp["seed_image"],
            "template_anchor": grp["template_anchor"],
            "channels": grp["channel_count"],
            "template_nets": len(grp["template_nets"]),
            "candidate_copy_nets": grp_cand,
            "static_verified_copy_nets": grp_stat,
            "verified_copy_nets": grp_ver,
            "static_verified_expansions": grp_stat_exp,
            "verified_expansions": grp_exp,
        })

    solo_candidate_nets = 0
    solo_verified_nets = 0
    solo_static_verified_nets = 0
    solo_fail_reasons = collections.Counter()
    solo_verified_exp = 0
    solo_verified_neg_exp = 0
    solo_static_exp = 0

    for grp in standalone_groups:
        src_n = grp["template_net"]
        for cp in grp["copies"]:
            dst_n = cp["dst_net"]
            solo_candidate_nets += 1
            ok_stat, stat_why = _verify_copied_net(
                board, session, cindex, src_n, dst_n, cp["transform"], check_foreign_copper=False
            )
            e = report.net_total_exp.get(dst_n, 0)
            ne = report.net_neg_exp.get(dst_n, 0)
            if ok_stat:
                solo_static_verified_nets += 1
                solo_static_exp += e
                ok_drop, drop_why = _verify_copied_net(
                    board, session, cindex, src_n, dst_n, cp["transform"], check_foreign_copper=True
                )
                if ok_drop:
                    solo_verified_nets += 1
                    solo_verified_exp += e
                    solo_verified_neg_exp += ne
                else:
                    solo_fail_reasons[drop_why] += 1
            else:
                solo_fail_reasons[stat_why] += 1

    tot = max(1, report.routing_expansions)
    neg = max(1, report.negotiation_expansions)
    combined_exp = chan_verified_exp + solo_verified_exp
    combined_neg = chan_verified_neg_exp + solo_verified_neg_exp
    combined_static_exp = chan_static_exp + solo_static_exp

    return {
        "channel_groups": len(channel_groups),
        "channel_details": chan_group_summaries,
        "channel_candidate_copy_nets": chan_candidate_nets,
        "channel_static_verified_copy_nets": chan_static_verified_nets,
        "channel_verified_copy_nets": chan_verified_nets,
        "channel_fail_reasons": dict(sorted(chan_fail_reasons.items())),
        "channel_static_removable_expansions": chan_static_exp,
        "channel_static_share_of_routing_exp": chan_static_exp / tot if report.routing_expansions else 0.0,
        "channel_removable_expansions": chan_verified_exp,
        "channel_share_of_routing_exp": chan_verified_exp / tot if report.routing_expansions else 0.0,
        "channel_share_of_neg_exp": chan_verified_neg_exp / neg if report.negotiation_expansions else 0.0,
        "standalone_clone_groups": len(standalone_groups),
        "standalone_candidate_nets": solo_candidate_nets,
        "standalone_static_verified_nets": solo_static_verified_nets,
        "standalone_verified_nets": solo_verified_nets,
        "standalone_fail_reasons": dict(sorted(solo_fail_reasons.items())),
        "standalone_static_removable_expansions": solo_static_exp,
        "standalone_removable_expansions": solo_verified_exp,
        "combined_static_verified_nets": chan_static_verified_nets + solo_static_verified_nets,
        "combined_static_removable_expansions": combined_static_exp,
        "combined_static_share_of_routing_exp": combined_static_exp / tot if report.routing_expansions else 0.0,
        "combined_verified_nets": chan_verified_nets + solo_verified_nets,
        "combined_removable_expansions": combined_exp,
        "combined_share_of_routing_exp": combined_exp / tot if report.routing_expansions else 0.0,
        "combined_share_of_neg_exp": combined_neg / neg if report.negotiation_expansions else 0.0,
    }


# ---------------------------------------------------------------------------
# Screen 2: Pin-bank flow cut (Dinic's max-flow / min-cut)
# ---------------------------------------------------------------------------


class Dinic:
    """Exact deterministic Dinic max-flow solver."""

    def __init__(self, n):
        self.n = n
        self.adj = [[] for _ in range(n)]

    def add_edge(self, u, v, cap):
        if cap <= 0:
            return
        self.adj[u].append([v, cap, len(self.adj[v])])
        self.adj[v].append([u, 0, len(self.adj[u]) - 1])

    def max_flow(self, s, t):
        flow = 0
        n = self.n
        adj = self.adj
        while True:
            level = [-1] * n
            level[s] = 0
            q = collections.deque([s])
            while q:
                u = q.popleft()
                for v, cap, _ in adj[u]:
                    if cap > 0 and level[v] < 0:
                        level[v] = level[u] + 1
                        q.append(v)
            if level[t] < 0:
                break
            it = [0] * n

            def _dfs(u, pushed):
                if u == t or pushed == 0:
                    return pushed
                edges = adj[u]
                while it[u] < len(edges):
                    e = edges[it[u]]
                    v, cap, rev = e
                    if cap > 0 and level[v] == level[u] + 1:
                        tr = _dfs(v, pushed if pushed < cap else cap)
                        if tr > 0:
                            e[1] -= tr
                            adj[v][rev][1] += tr
                            return tr
                    it[u] += 1
                return 0

            while True:
                pushed = _dfs(s, 10**9)
                if pushed == 0:
                    break
                flow += pushed
        return flow


def _cluster_1d(vals, tol=120.0):
    """Cluster sorted 1D coordinates into row/col centers."""
    if not vals:
        return []
    sv = sorted(vals)
    groups = [[sv[0]]]
    for v in sv[1:]:
        if v - groups[-1][-1] <= tol:
            groups[-1].append(v)
        else:
            groups.append([v])
    return [sum(g) / len(g) for g in groups]


def _peel_area_array_rings(pads):
    """Detect if component pads form an area array (BGA/PGA) and peel concentric shells."""
    if len(pads) < 16:
        return None
    xs = _cluster_1d([p.x for p in pads], tol=150.0)
    ys = _cluster_1d([p.y for p in pads], tol=150.0)
    if len(xs) < 4 or len(ys) < 4:
        return None

    def _nearest_idx(val, centers):
        return min(range(len(centers)), key=lambda i: abs(centers[i] - val))

    grid = {}
    for p in pads:
        c = _nearest_idx(p.x, xs)
        r = _nearest_idx(p.y, ys)
        grid[(r, c)] = p

    # Count pads strictly inside the bounding grid (not on row 0/last or col 0/last)
    nr, nc = len(ys), len(xs)
    interior = [p for (r, c), p in grid.items() if 0 < r < nr - 1 and 0 < c < nc - 1]
    if len(interior) < 4:
        return None

    # Peel shells by Chebyshev distance to nearest missing/boundary cell in the occupied grid
    rings = collections.defaultdict(list)
    for (r, c), p in grid.items():
        d = min(r, nr - 1 - r, c, nc - 1 - c)
        rings[d].append((r, c, p))
    return {"xs": xs, "ys": ys, "nr": nr, "nc": nc, "grid": grid, "rings": dict(rings)}


def _area_array_cut_analysis(board, comp, array_info, unrouted_pads_by_net):
    """Build optimistic layered Dinic max-flow cut for concentric interior cores of an area array."""
    xs = array_info["xs"]
    ys = array_info["ys"]
    grid = array_info["grid"]
    comp_pad_set = set(comp.pad_indices)

    # All pads of comp on pad layer(s)
    comp_pads = [board.pads[i] for i in comp.pad_indices]
    is_pth = all(p.is_pth for p in comp_pads)
    pad_layers = set()
    for p in comp_pads:
        pad_layers.update(p.layers)
    num_layers = len(board.layers)

    # Find typical pitch and pad radius
    dx_list = [xs[i + 1] - xs[i] for i in range(len(xs) - 1) if xs[i + 1] - xs[i] > 100.0]
    dy_list = [ys[i + 1] - ys[i] for i in range(len(ys) - 1) if ys[i + 1] - ys[i] > 100.0]
    pitch_x = sorted(dx_list)[len(dx_list) // 2] if dx_list else 800.0
    pitch_y = sorted(dy_list)[len(dy_list) // 2] if dy_list else 800.0
    pitch = min(pitch_x, pitch_y)
    pad_dia = 2.0 * (sorted(p.radius for p in comp_pads)[len(comp_pads) // 2])

    # Evaluate every interior core depth d >= 1 and pick the tightest provable cut
    best_cut = None
    max_depth = max(array_info["rings"])
    for d in range(1, max_depth + 1):
        core_cells = [
            (r, c, p)
            for depth, items in array_info["rings"].items()
            if depth >= d
            for (r, c, p) in items
        ]
        if not core_cells:
            continue
        core_pad_set = {p.idx for _, _, p in core_cells}
        # Independent nets that have a pad in the core AND a pad outside the core,
        # EXCLUDING nets that already own a pad in an outer ring R_0..R_{d-1} of this
        # component (those nets can connect directly through their own outer-ring pad
        # without squeezing through foreign inter-pad gaps).
        outer_ring_nets = {
            p.net
            for depth, items in array_info["rings"].items()
            if depth < d
            for _, _, p in items
            if p.net >= 0
        }
        core_crossing_nets = sorted({
            p.net for _, _, p in core_cells
            if p.net >= 0
            and p.net not in outer_ring_nets
            and any(q not in core_pad_set for q in board.nets[p.net].pads)
        })
        if not core_crossing_nets:
            continue

        w_min = min(board.nets[n].width for n in core_crossing_nets)
        c_min = min(board.nets[n].clearance for n in core_crossing_nets)
        via_dia = min(board.nets[n].via_dia for n in core_crossing_nets)
        via_drill = min(board.nets[n].via_drill for n in core_crossing_nets)
        track_pitch = w_min + c_min

        # Surrounding ring R_{d-1} pads forming the boundary cut
        ring_pads = [p for _, _, p in array_info["rings"].get(d - 1, [])]
        if len(ring_pads) < 4:
            continue
        ring_layers = set()
        for p in ring_pads:
            ring_layers.update(p.layers)
        # Order ring pads around centroid to sum exact adjacent boundary gaps
        cx = sum(p.x for p in ring_pads) / len(ring_pads)
        cy = sum(p.y for p in ring_pads) / len(ring_pads)
        ring_ordered = sorted(ring_pads, key=lambda p: math.atan2(p.y - cy, p.x - cx))

        planar_gap_cap_per_pad_layer = 0
        perimeter_um = 0.0
        for i in range(len(ring_ordered)):
            pa = ring_ordered[i]
            pb = ring_ordered[(i + 1) % len(ring_ordered)]
            center_dist = math.hypot(pa.x - pb.x, pa.y - pb.y)
            perimeter_um += center_dist
            gap = max(0.0, center_dist - pa.radius - pb.radius)
            if gap >= w_min + 2.0 * c_min:
                planar_gap_cap_per_pad_layer += int(math.floor((gap - c_min) / track_pitch))

        # Core nets whose own pads already reach a copper layer NOT blocked by ring_pads
        # (e.g., PTH thermal vias inside an SMD QFN exposed pad) escape directly with 0 extra vias.
        direct_nonring_nets = {
            p.net for _, _, p in core_cells
            if p.net >= 0 and (p.layers - ring_layers)
        }

        # Optimistic count of legal interior via sites inside the core (and immediate gap)
        # For PTH (PGA), pins already span all layers; for SMD BGA, a via must clear ALL
        # foreign pads on ring_layers by (via_dia/2 + c_min).
        if is_pth:
            # Through-hole PGA: every layer has the ring pads blocking planar escape equally
            total_planar_cap = planar_gap_cap_per_pad_layer * num_layers
            legal_via_sites = 0
            inner_layer_perim_cap = 0
            inter_sites = []
            pad_via_nets = set()
        else:
            total_planar_cap = planar_gap_cap_per_pad_layer * max(1, len(ring_layers))
            # Test candidate via sites:
            # 1) Inter-ball diagonal centers inside the core bounding box
            # 2) Optimistic on-pad / near-pad via sites for each core ball: can a via centered
            #    at (or offset from) ball p clear every OTHER ball q != p by via_dia/2 + c_min?
            core_xs = [p.x for _, _, p in core_cells]
            core_ys = [p.y for _, _, p in core_cells]
            bx0, bx1 = min(core_xs), max(core_xs)
            by0, by1 = min(core_ys), max(core_ys)

            via_req = via_dia * 0.5 + c_min
            # Check inter-ball 2x2 centers (must clear ALL surrounding balls on ring_layers)
            inter_sites = []
            for r in range(len(ys) - 1):
                for c in range(len(xs) - 1):
                    mx = 0.5 * (xs[c] + xs[c + 1])
                    my = 0.5 * (ys[r] + ys[r + 1])
                    if not (bx0 - pitch <= mx <= bx1 + pitch and by0 - pitch <= my <= by1 + pitch):
                        continue
                    clear = True
                    for p in comp_pads:
                        if math.hypot(mx - p.x, my - p.y) < p.radius + via_req - 1e-3:
                            clear = False
                            break
                    if clear:
                        inter_sites.append((mx, my))

            # Check via-in-pad (a via centered on core ball p clearing every OTHER-NET ball q)
            # This is strictly optimistic: if even via-in-pad fails foreign-ball clearance,
            # no via anywhere on/near that ball can legally fit!
            pad_via_nets = set()
            for _, _, p in core_cells:
                if p.net < 0:
                    continue
                clear = True
                for q in comp_pads:
                    if q.net == p.net:
                        continue
                    if math.hypot(p.x - q.x, p.y - q.y) < q.radius + via_req - 1e-3:
                        clear = False
                        break
                if clear:
                    pad_via_nets.add(p.net)

            # Packing upper bound on how many independent vias fit inside the core area
            via_spacing = max(via_dia + c_min, via_drill + DEFAULT_HOLE_TO_HOLE_UM)
            core_area = max(pitch * pitch, (bx1 - bx0 + 2.0 * via_spacing) * (by1 - by0 + 2.0 * via_spacing))
            hex_packing_cap = max(1, int(math.ceil(core_area / (0.8660254 * via_spacing * via_spacing))))
            legal_via_sites = min(hex_packing_cap, len(inter_sites) + len(pad_via_nets) + len(direct_nonring_nets))

            # Non-ring layers perimeter escape capacity around the core
            non_ring_layers = max(0, num_layers - len(ring_layers))
            inner_layer_perim_cap = int(math.floor(perimeter_um / track_pitch)) * non_ring_layers

        # Build Dinic flow graph:
        # S=0, T=1, net nodes 2..2+M-1, planar_node = 2+M, via_hub = 3+M
        m = len(core_crossing_nets)
        s_node = 0
        t_node = 1
        planar_node = 2 + m
        via_hub = 3 + m
        g = Dinic(4 + m)
        for i, nidx in enumerate(core_crossing_nets):
            u = 2 + i
            g.add_edge(s_node, u, 1)
            if total_planar_cap > 0:
                g.add_edge(u, planar_node, 1)
            if not is_pth and (legal_via_sites > 0 or nidx in direct_nonring_nets):
                if inter_sites or nidx in pad_via_nets or nidx in direct_nonring_nets:
                    g.add_edge(u, via_hub, 1)
        g.add_edge(planar_node, t_node, total_planar_cap)
        if not is_pth and legal_via_sites > 0 and inner_layer_perim_cap > 0:
            g.add_edge(via_hub, t_node, min(legal_via_sites, inner_layer_perim_cap))

        max_exits = g.max_flow(s_node, t_node)
        shortage = max(0, m - max_exits)

        actual_unrouted = [
            n for n in core_crossing_nets
            if n in unrouted_pads_by_net
        ]

        cand = {
            "ref": comp.ref,
            "image": comp.image,
            "bank_type": "area_array",
            "total_pads": len(comp_pads),
            "pitch_um": round(pitch, 1),
            "pad_dia_um": round(pad_dia, 1),
            "cut_depth": d,
            "core_pads": len(core_cells),
            "required_exits": m,
            "optimistic_capacity": max_exits,
            "planar_capacity": total_planar_cap,
            "via_capacity": 0 if is_pth else min(legal_via_sites, inner_layer_perim_cap),
            "shortage": shortage,
            "core_crossing_nets": core_crossing_nets,
            "actual_unrouted_nets_in_cut": len(actual_unrouted),
            "unrouted_net_indices": actual_unrouted,
        }
        if best_cut is None or (cand["shortage"], cand["required_exits"]) > (best_cut["shortage"], best_cut["required_exits"]):
            best_cut = cand

    return best_cut


def _perimeter_bank_cut_analysis(board, comp, unrouted_pads_by_net):
    """Optimistic perimeter / pad-exit flow cut for QFPs, QFNs, connectors (>= 16 pads)."""
    comp_pads = [board.pads[i] for i in comp.pad_indices]
    comp_pad_set = set(comp.pad_indices)
    crossing_nets = sorted({
        p.net for p in comp_pads
        if p.net >= 0 and any(q not in comp_pad_set for q in board.nets[p.net].pads)
    })
    if not crossing_nets:
        return None

    w_min = min(board.nets[n].width for n in crossing_nets)
    c_min = min(board.nets[n].clearance for n in crossing_nets)
    track_pitch = w_min + c_min

    # Compute exact outward bounding perimeter around the component pad field
    xs = [p.x for p in comp_pads]
    ys = [p.y for p in comp_pads]
    perim = 2.0 * ((max(xs) - min(xs)) + (max(ys) - min(ys)))
    # Generous optimistic perimeter capacity across all copper layers (a 2 mm escape apron)
    apron_perim = perim + 8.0 * 2000.0
    perim_cap = int(math.floor(apron_perim / track_pitch)) * len(board.layers)

    # Strictly optimistic per-pad static escape legality: check whether ANY point on pad p
    # (center, 4 edge midpoints, 4 corners) can start a track of width w_min outward in any
    # of 8 directions while clearing every foreign pad on p's layers by c_min.
    escaped_nets = 0
    for nidx in crossing_nets:
        net_pads_here = [p for p in comp_pads if p.net == nidx]
        can_escape = False
        for p in net_pads_here:
            req = w_min * 0.5 + c_min
            anchors = [
                (p.x, p.y),
                (p.x - p.half_x, p.y), (p.x + p.half_x, p.y),
                (p.x, p.y - p.half_y), (p.x, p.y + p.half_y),
                (p.x - p.half_x, p.y - p.half_y), (p.x + p.half_x, p.y - p.half_y),
                (p.x - p.half_x, p.y + p.half_y), (p.x + p.half_x, p.y + p.half_y),
            ]
            step = max(p.half_x, p.half_y, p.radius, 50.0) + w_min * 0.5
            found_dir = False
            for ax, ay in anchors:
                for ang_deg in range(0, 360, 45):
                    rad = math.radians(ang_deg)
                    tx, ty = ax + math.cos(rad) * step, ay + math.sin(rad) * step
                    dir_ok = True
                    for q in comp_pads:
                        if q.net == nidx or not (p.layers & q.layers):
                            continue
                        d = seg_to_box_dist(ax, ay, tx, ty, q.x - q.half_x, q.y - q.half_y, q.x + q.half_x, q.y + q.half_y)
                        if d < req - 1e-3:
                            dir_ok = False
                            break
                    if dir_ok:
                        found_dir = True
                        break
                if found_dir:
                    break
            if found_dir:
                can_escape = True
                break
        if can_escape:
            escaped_nets += 1

    # Flow cut capacity is min(perim_cap, escaped_nets)
    m = len(crossing_nets)
    g = Dinic(3 + m)
    s_node, t_node, hub = 0, 1, 2
    for i in range(escaped_nets):
        g.add_edge(s_node, 3 + i, 1)
        g.add_edge(3 + i, hub, 1)
    g.add_edge(hub, t_node, perim_cap)
    max_exits = g.max_flow(s_node, t_node)
    shortage = max(0, m - max_exits)

    actual_unrouted = [
        n for n in crossing_nets
        if n in unrouted_pads_by_net
    ]

    # Estimate typical pad pitch
    min_dists = []
    for p in comp_pads:
        md = min((math.hypot(p.x - q.x, p.y - q.y) for q in comp_pads if q.idx != p.idx), default=1000.0)
        min_dists.append(md)
    pitch = sorted(min_dists)[len(min_dists) // 2] if min_dists else 1000.0

    return {
        "ref": comp.ref,
        "image": comp.image,
        "bank_type": "perimeter",
        "total_pads": len(comp_pads),
        "pitch_um": round(pitch, 1),
        "pad_dia_um": round(2.0 * (sorted(p.radius for p in comp_pads)[len(comp_pads) // 2]), 1),
        "cut_depth": 0,
        "core_pads": len(comp_pads),
        "required_exits": m,
        "optimistic_capacity": max_exits,
        "planar_capacity": perim_cap,
        "via_capacity": 0,
        "shortage": shortage,
        "core_crossing_nets": crossing_nets,
        "actual_unrouted_nets_in_cut": len(actual_unrouted),
        "unrouted_net_indices": actual_unrouted,
    }


def _unrouted_pads_by_net(board, report):
    """Map net_idx -> set of pad indices reported open in unrouted_details.

    Every net present in `unrouted_details` is included as a key (even if `--explain-unrouted`
    reported a pad on another component or no pad list).
    """
    pad_by_refpin = {(p.ref, p.pin): p.idx for p in board.pads}
    out = {}
    for det in report.unrouted_details:
        nidx = board.net_by_name.get(det.get("net", ""))
        if nidx is None:
            continue
        pset = out.setdefault(nidx, set())
        for ex in det.get("explain") or []:
            pname = str(ex.get("pad") or "")
            pos = pname.find("-")
            while pos > 0:
                r, p = pname[:pos], pname[pos + 1:]
                if (r, p) in pad_by_refpin:
                    pset.add(pad_by_refpin[(r, p)])
                    break
                pos = pname.find("-", pos + 1)
    return out


def screen_pin_bank_flow_cut(board, session, report):
    """Screen 2: optimistic layered max-flow / min-cut capacity proof on dense pin banks."""
    unrouted_by_net = _unrouted_pads_by_net(board, report)
    banks = []
    starved_banks = []
    false_positives = 0

    for ref in sorted(board.components):
        comp = board.components[ref]
        if len(comp.pad_indices) < 16:
            continue
        arr = _peel_area_array_rings(
            [board.pads[i] for i in comp.pad_indices]
        )
        if arr is not None:
            res = _area_array_cut_analysis(board, comp, arr, unrouted_by_net)
        else:
            res = _perimeter_bank_cut_analysis(board, comp, unrouted_by_net)
        if res is None:
            continue
        # Validate zero false positives: shortage must never exceed actual unrouted nets
        # (unless explain_unrouted wasn't run and board has unrouted connections elsewhere).
        if res["shortage"] > 0 and report.unrouted_details:
            if res["shortage"] > res["actual_unrouted_nets_in_cut"]:
                false_positives += 1
        banks.append(res)
        if res["shortage"] > 0:
            starved_banks.append(res)

    # Compute expansions on provably exit-starved nets (deduplicated across banks),
    # weighted by the fraction of each net's connections that are actually open inside a
    # starved cut (so a 50-pad power rail with 1 starved pad does not credit all 49 other
    # connections to the flow cut).
    doomed_net_open_pads = collections.defaultdict(set)
    total_shortage = 0
    for b in starved_banks:
        total_shortage += b["shortage"]
        comp_pads = set(board.components[b["ref"]].pad_indices)
        for nidx in b["unrouted_net_indices"]:
            in_bank = unrouted_by_net.get(nidx, set()) & comp_pads
            if in_bank:
                doomed_net_open_pads[nidx].update(in_bank)
            else:
                # Explain named the other endpoint of a 2-pin/multi-pin open connection touching this bank
                bank_pads_of_net = [p for p in board.nets[nidx].pads if p in comp_pads]
                if bank_pads_of_net:
                    doomed_net_open_pads[nidx].add(bank_pads_of_net[0])
    doomed_net_set = set(doomed_net_open_pads.keys())

    # Also check how many of those unrouted pads were ALREADY caught as static/no-terminal on pass 1
    already_static_nets = set()
    dynamic_starved_nets = set()
    for det in report.unrouted_details:
        nidx = board.net_by_name.get(det.get("net", ""))
        if nidx not in doomed_net_set:
            continue
        kinds = {ex.get("kind") for ex in (det.get("explain") or [])}
        if kinds <= {"static", "no terminal"}:
            already_static_nets.add(nidx)
        else:
            dynamic_starved_nets.add(nidx)

    # Expansions spent on doomed connections:
    # - doomed_retry_exp: passes >= 2 + endgame + second_chance + repair (retries)
    # - doomed_total_exp: including pass 1 flooding on all unrouted nets in starved cuts
    # - provable_total_exp: scaled by shortage / actual_unrouted_nets_in_cut per bank so only
    #   the exact count proved impossible by the min-cut is credited
    net_provable_scale = collections.defaultdict(float)
    for b in starved_banks:
        actual = max(1, b["actual_unrouted_nets_in_cut"])
        scale = min(1.0, b["shortage"] / actual)
        for nidx in b["unrouted_net_indices"]:
            if scale > net_provable_scale[nidx]:
                net_provable_scale[nidx] = scale

    doomed_retry_exp = 0
    doomed_total_exp = 0
    provable_total_exp = 0
    for n in doomed_net_set:
        conns = max(1, len(board.nets[n].pads) - 1)
        frac = min(1.0, len(doomed_net_open_pads[n]) / conns)
        retry_e = (
            report.net_neg_later_exp.get(n, 0)
            + report.net_endgame_exp.get(n, 0)
            + report.net_second_chance_exp.get(n, 0)
            + report.net_repair_exp.get(n, 0)
        )
        tot_e = report.net_total_exp.get(n, 0)
        doomed_retry_exp += int(round(retry_e * frac))
        doomed_total_exp += int(round(tot_e * frac))
        provable_total_exp += int(round(tot_e * frac * net_provable_scale[n]))

    # Upper bound if flow-cut also prunes ALL crossing nets inside the starved core's retries
    starved_core_all_nets = set()
    for b in starved_banks:
        starved_core_all_nets.update(b["core_crossing_nets"])
    # Weight each starved bank's core retry expansions by shortage / required_exits
    core_proportional_retry_exp = 0
    for b in starved_banks:
        frac = min(1.0, b["shortage"] / max(1, b["required_exits"]))
        core_retry = sum(
            report.net_neg_later_exp.get(n, 0)
            + report.net_endgame_exp.get(n, 0)
            + report.net_second_chance_exp.get(n, 0)
            + report.net_repair_exp.get(n, 0)
            for n in b["core_crossing_nets"]
        )
        core_proportional_retry_exp += int(round(core_retry * frac))

    tot = max(1, report.routing_expansions)
    compact_banks = [
        {k: v for k, v in b.items() if k not in ("core_crossing_nets", "unrouted_net_indices")}
        for b in starved_banks
    ]
    return {
        "banks_inspected": len(banks),
        "area_arrays_inspected": sum(1 for b in banks if b["bank_type"] == "area_array"),
        "starved_banks": len(starved_banks),
        "total_exit_shortage": total_shortage,
        "false_positives": false_positives,
        "doomed_unrouted_nets": len(doomed_net_set),
        "already_static_or_no_terminal_nets": len(already_static_nets),
        "dynamic_blocked_starved_nets": len(dynamic_starved_nets),
        "doomed_retry_expansions": doomed_retry_exp,
        "provable_total_expansions": provable_total_exp,
        "doomed_total_expansions": doomed_total_exp,
        "core_proportional_retry_expansions": core_proportional_retry_exp,
        "removable_share_retry": doomed_retry_exp / tot if report.routing_expansions else 0.0,
        "removable_share_provable_total": provable_total_exp / tot if report.routing_expansions else 0.0,
        "removable_share_total": doomed_total_exp / tot if report.routing_expansions else 0.0,
        "starved_bank_details": compact_banks,
    }


# ---------------------------------------------------------------------------
# Screen 3: Contested-exit trunk check (CRoute-style guarded trunk retention)
# ---------------------------------------------------------------------------


def _grid_box_to_um(box, grid_um, origin_x=0.0, origin_y=0.0):
    """Convert a router cell box [x0, y0, x1, y1] to approximate board um coordinates."""
    return (
        origin_x + box[0] * grid_um,
        origin_y + box[1] * grid_um,
        origin_x + (box[2] + 1) * grid_um,
        origin_y + (box[3] + 1) * grid_um,
    )


def _estimate_grid_origin(board, session, report):
    """Calibrate (ox, oy) of the router's cell grid from --profile-nets route_new boxes vs copper."""
    grid_um = report.grid_um if report.grid_um > 0 else 100.0
    ox_samples = []
    oy_samples = []
    for pnum in sorted(report.pass_nets):
        for row in report.pass_nets[pnum]:
            rn = row.get("route_new")
            if not isinstance(rn, list) or len(rn) != 4 or rn[2] < rn[0]:
                continue
            nidx = int(row["net"])
            if nidx >= len(board.nets):
                continue
            bb = _net_copper_bbox(board, session, nidx)
            if bb is None:
                continue
            ox_samples.append(bb[0] - rn[0] * grid_um)
            oy_samples.append(bb[1] - rn[1] * grid_um)
        if len(ox_samples) >= 20:
            break
    if ox_samples:
        ox_samples.sort()
        oy_samples.sort()
        return ox_samples[len(ox_samples) // 2], oy_samples[len(oy_samples) // 2]
    if board.outline:
        ox0, oy0, _, _ = board.outline_bbox
        return ox0, oy0
    if board.pads:
        return min(p.x for p in board.pads), min(p.y for p in board.pads)
    return 0.0, 0.0


def _decompose_net_trunks(board, session, net_idx):
    """Decompose a net's routed copper into maximal non-branching trunks (chains between pads/junctions).

    Returns a list of dicts: {segments: [(lidx, ax, ay, bx, by)], length_um, bbox, layers}.
    """
    net = board.nets[net_idx]
    wires = session.net_wires.get(net.name, [])
    if not wires:
        return []

    def _qpt(x, y):
        return (int(round(x / 10.0)), int(round(y / 10.0)))

    # Build vertex adjacency on (layer, qx, qy) + via links
    edges = []  # (u, v, lidx, ax, ay, bx, by, length)
    adj = collections.defaultdict(list)
    for lidx, _, pts in wires:
        for (ax, ay), (bx, by) in zip(pts, pts[1:]):
            length = math.hypot(bx - ax, by - ay)
            if length < 1e-3:
                continue
            u = (lidx, *_qpt(ax, ay))
            v = (lidx, *_qpt(bx, by))
            if u == v:
                continue
            eidx = len(edges)
            edges.append((u, v, lidx, ax, ay, bx, by, length))
            adj[u].append((v, eidx))
            adj[v].append((u, eidx))

    if not edges:
        return []

    # Mark vertices that sit on a pad of this net (within pad radius + 50 um) as terminal nodes
    pad_nodes = set()
    net_pads = [board.pads[i] for i in net.pads]
    for node in adj:
        nl, qx, qy = node
        nx, ny = qx * 10.0, qy * 10.0
        for p in net_pads:
            if nl in p.layers and math.hypot(nx - p.x, ny - p.y) <= max(p.radius, p.half_x, p.half_y) + 60.0:
                pad_nodes.add(node)
                break

    # Mark via locations as junction nodes if a via connects multiple layers
    via_pts = {_qpt(vx, vy) for vx, vy, _, _, _ in session.net_vias.get(net.name, [])}
    special = {u for u, nbrs in adj.items() if len(nbrs) != 2 or u in pad_nodes or (u[1], u[2]) in via_pts}

    visited_edges = set()
    trunks = []

    def _trace_chain(start_u, first_eidx):
        segs = []
        cur_u = start_u
        eidx = first_eidx
        while eidx is not None and eidx not in visited_edges:
            visited_edges.add(eidx)
            u, v, lidx, ax, ay, bx, by, length = edges[eidx]
            nxt = v if cur_u == u else u
            segs.append((lidx, ax, ay, bx, by, length))
            cur_u = nxt
            if cur_u in special:
                break
            next_e = None
            for _, cand_e in adj[cur_u]:
                if cand_e not in visited_edges:
                    next_e = cand_e
                    break
            eidx = next_e
        return segs

    for u in sorted(special):
        for _, eidx in adj[u]:
            if eidx not in visited_edges:
                segs = _trace_chain(u, eidx)
                if segs:
                    trunks.append(segs)
    # Any remaining pure cycles
    for eidx in range(len(edges)):
        if eidx not in visited_edges:
            segs = _trace_chain(edges[eidx][0], eidx)
            if segs:
                trunks.append(segs)

    out = []
    for segs in trunks:
        xs = [s[1] for s in segs] + [s[3] for s in segs]
        ys = [s[2] for s in segs] + [s[4] for s in segs]
        out.append({
            "segments": [(s[0], s[1], s[2], s[3], s[4]) for s in segs],
            "length_um": sum(s[5] for s in segs),
            "bbox": (min(xs), min(ys), max(xs), max(ys)),
            "layers": frozenset(s[0] for s in segs),
        })
    return out


def screen_contested_exit_trunk_check(board, session, report):
    """Screen 3: contested-exit trunk collisions and CRoute-style guarded trunk retention."""
    grid_um = report.grid_um if report.grid_um > 0 else 100.0
    ox, oy = _estimate_grid_origin(board, session, report)

    # 1. Identify repeatedly contested nets (>= 2 negotiation passes in conflict) and open pads
    net_conflict_passes = collections.Counter()
    net_conflict_boxes = collections.defaultdict(list)
    for pnum, crows in report.pass_conflicts.items():
        for cr in crows:
            nidx = int(cr["net"])
            net_conflict_passes[nidx] += 1
            box = (int(cr["x0"]), int(cr["y0"]), int(cr["x1"]), int(cr["y1"]))
            net_conflict_boxes[nidx].append((pnum, box))

    unrouted_by_net = _unrouted_pads_by_net(board, report)
    contested_pad_indices = set()
    for pidxs in unrouted_by_net.values():
        contested_pad_indices.update(pidxs)

    for nidx, pcount in net_conflict_passes.items():
        if pcount < 2 or nidx >= len(board.nets):
            continue
        cboxes_um = [_grid_box_to_um(b, grid_um, ox, oy) for _, b in net_conflict_boxes[nidx]]
        for pidx in board.nets[nidx].pads:
            p = board.pads[pidx]
            # Pad is contested if it lies within 2 mm of any conflict box of its net
            for bx0, by0, bx1, by1 in cboxes_um:
                if point_to_box_dist(p.x, p.y, bx0, by0, bx1, by1) <= 2000.0:
                    contested_pad_indices.add(pidx)
                    break

    # Spatial hash of contested pads with exit radius R_exit
    cpad_hash = SpatialHash2D(2000.0)
    cpad_exit_r = {}
    for pidx in sorted(contested_pad_indices):
        p = board.pads[pidx]
        net = board.nets[p.net] if p.net >= 0 else None
        w = net.width if net else board.default_width
        c = net.clearance if net else board.default_clearance
        r_exit = max(p.radius, p.half_x, p.half_y) + max(1.5 * (w + c), w + 2.0 * c)
        cpad_exit_r[pidx] = r_exit
        cpad_hash.insert(p.x - r_exit, p.y - r_exit, p.x + r_exit, p.y + r_exit, pidx)

    # 2. Decompose every routed net into trunks and check contested-exit intrusion
    total_trunks = 0
    trunks_touching_contested_exit = 0
    net_trunks = {}
    net_trunk_touches_exit = {}

    for net in board.nets:
        if net.name not in session.net_wires:
            continue
        trunks = _decompose_net_trunks(board, session, net.idx)
        if not trunks:
            continue
        net_trunks[net.idx] = trunks
        touches = []
        for tr in trunks:
            total_trunks += 1
            x0, y0, x1, y1 = tr["bbox"]
            hit = False
            for pidx in cpad_hash.query(x0 - 1500.0, y0 - 1500.0, x1 + 1500.0, y1 + 1500.0):
                cp = board.pads[pidx]
                if cp.net == net.idx or not (tr["layers"] & cp.layers):
                    continue
                r_exit = cpad_exit_r[pidx]
                for lidx, ax, ay, bx, by in tr["segments"]:
                    if lidx in cp.layers and point_to_seg_dist(cp.x, cp.y, ax, ay, bx, by) <= r_exit:
                        hit = True
                        break
                if hit:
                    break
            touches.append(hit)
            if hit:
                trunks_touching_contested_exit += 1
        net_trunk_touches_exit[net.idx] = touches

    # 3. Cross-check against --explain-unrouted blockers: how many observed open-pad blockers
    #    have a routed trunk directly inside the open pad's exit zone?
    explain_blocker_pairs = 0
    explain_blockers_at_exit = 0
    for det in report.unrouted_details:
        tidx = board.net_by_name.get(det.get("net", ""))
        if tidx is None:
            continue
        for ex in det.get("explain") or []:
            # Report explain coordinates (x_mm, y_mm) are already in DSN y-up coordinates
            ex_x = float(ex.get("x_mm") or 0.0) * 1000.0
            ex_y = float(ex.get("y_mm") or 0.0) * 1000.0
            for blk in ex.get("blockers") or []:
                bidx = board.net_by_name.get(blk.get("net", ""))
                if bidx is None:
                    continue
                explain_blocker_pairs += 1
                trunks = net_trunks.get(bidx, [])
                r_check = max(board.nets[tidx].width + 2.0 * board.nets[tidx].clearance, 1000.0)
                near = False
                for tr in trunks:
                    if point_to_box_dist(ex_x, ex_y, *tr["bbox"]) <= r_check + 500.0:
                        for _, ax, ay, bx, by in tr["segments"]:
                            if point_to_seg_dist(ex_x, ex_y, ax, ay, bx, by) <= r_check:
                                near = True
                                break
                    if near:
                        break
                if near:
                    explain_blockers_at_exit += 1

    # 4. Replay negotiation passes p >= 2 for CRoute-style guarded trunk retention
    #    For every multi-pin net (len(pads) >= 3) rerouted in pass p >= 2:
    #    partition its trunks into conflicting (overlaps pass p-1 conflict box),
    #    guard_released (clean, but touches a foreign contested exit), and
    #    safe_retainable (clean AND touches no foreign contested exit).
    naive_removable_exp = 0.0
    guarded_removable_exp = 0.0
    guard_protected_exp = 0.0
    multipin_later_exp = 0
    singlepin_later_exp = 0
    total_rerouted_instances = 0
    guard_triggered_instances = 0

    for pnum, nrows in sorted(report.pass_nets.items()):
        if pnum < 2:
            continue
        prev_conf_by_net = {}
        for cr in report.pass_conflicts.get(pnum - 1, []):
            prev_conf_by_net[int(cr["net"])] = _grid_box_to_um(
                (int(cr["x0"]), int(cr["y0"]), int(cr["x1"]), int(cr["y1"])), grid_um, ox, oy
            )
        for row in nrows:
            nidx = int(row["net"])
            exp = int(row.get("expansions") or 0) + int(row.get("solo_expansions") or 0)
            if exp <= 0 or nidx >= len(board.nets):
                continue
            net = board.nets[nidx]
            if len(net.pads) <= 2:
                singlepin_later_exp += exp
                continue
            multipin_later_exp += exp
            total_rerouted_instances += 1
            trunks = net_trunks.get(nidx, [])
            touches = net_trunk_touches_exit.get(nidx, [])
            if len(trunks) < 2:
                continue
            total_len = sum(tr["length_um"] for tr in trunks)
            if total_len <= 1e-6:
                continue
            cbox = prev_conf_by_net.get(nidx)
            pad_margin = max(2.0 * grid_um, net.width + net.clearance)
            conf_len = 0.0
            guard_len = 0.0
            safe_len = 0.0
            any_guard = False
            for tr, hits_exit in zip(trunks, touches):
                bx0, by0, bx1, by1 = tr["bbox"]
                if cbox is not None:
                    overlaps_conf = not (
                        bx1 + pad_margin < cbox[0] or bx0 - pad_margin > cbox[2]
                        or by1 + pad_margin < cbox[1] or by0 - pad_margin > cbox[3]
                    )
                else:
                    overlaps_conf = False
                if overlaps_conf:
                    conf_len += tr["length_um"]
                elif hits_exit:
                    guard_len += tr["length_um"]
                    any_guard = True
                else:
                    safe_len += tr["length_um"]
            # If the conflict box matched zero trunks (e.g. grid-origin shift), conservatively
            # treat the longest trunk (at least 1/len(trunks)) as conflicting so we never overstate savings.
            if cbox is not None and conf_len == 0.0:
                longest = max(tr["length_um"] for tr in trunks)
                if safe_len >= longest:
                    safe_len -= longest
                    conf_len += longest
                else:
                    rem = longest - safe_len
                    safe_len = 0.0
                    guard_len = max(0.0, guard_len - rem)
                    conf_len += longest
            if any_guard:
                guard_triggered_instances += 1
            naive_removable_exp += exp * ((safe_len + guard_len) / total_len)
            guarded_removable_exp += exp * (safe_len / total_len)
            guard_protected_exp += exp * (guard_len / total_len)

    tot = max(1, report.routing_expansions)
    neg = max(1, report.negotiation_expansions)
    return {
        "contested_pads": len(contested_pad_indices),
        "total_trunks": total_trunks,
        "trunks_touching_contested_exit": trunks_touching_contested_exit,
        "trunk_exit_intrusion_rate": (trunks_touching_contested_exit / total_trunks) if total_trunks else 0.0,
        "explain_blocker_pairs": explain_blocker_pairs,
        "explain_blockers_at_exit": explain_blockers_at_exit,
        "multipin_later_neg_expansions": multipin_later_exp,
        "singlepin_later_neg_expansions": singlepin_later_exp,
        "multipin_reroute_instances": total_rerouted_instances,
        "guard_triggered_instances": guard_triggered_instances,
        "naive_removable_expansions": int(round(naive_removable_exp)),
        "guarded_removable_expansions": int(round(guarded_removable_exp)),
        "guard_protected_expansions": int(round(guard_protected_exp)),
        "naive_share_of_routing_exp": naive_removable_exp / tot if report.routing_expansions else 0.0,
        "guarded_share_of_routing_exp": guarded_removable_exp / tot if report.routing_expansions else 0.0,
        "guarded_share_of_neg_exp": guarded_removable_exp / neg if report.negotiation_expansions else 0.0,
    }


# ---------------------------------------------------------------------------
# Screen 4: Conflict-linked repair vs fixed rectangle at equal budget
# ---------------------------------------------------------------------------


def _net_copper_bbox(board, session, net_idx):
    net = board.nets[net_idx]
    xs, ys = [], []
    for pidx in net.pads:
        p = board.pads[pidx]
        xs.append(p.x)
        ys.append(p.y)
    for _, _, pts in session.net_wires.get(net.name, []):
        for x, y in pts:
            xs.append(x)
            ys.append(y)
    for vx, vy, _, _, _ in session.net_vias.get(net.name, []):
        xs.append(vx)
        ys.append(vy)
    if not xs:
        return None
    return (min(xs), min(ys), max(xs), max(ys))


def _net_min_dist_to_point(board, session, net_idx, px, py):
    net = board.nets[net_idx]
    best = 1e18
    for pidx in net.pads:
        p = board.pads[pidx]
        d = math.hypot(p.x - px, p.y - py)
        if d < best:
            best = d
    for _, _, pts in session.net_wires.get(net.name, []):
        for (ax, ay), (bx, by) in zip(pts, pts[1:]):
            d = point_to_seg_dist(px, py, ax, ay, bx, by)
            if d < best:
                best = d
    for vx, vy, _, _, _ in session.net_vias.get(net.name, []):
        d = math.hypot(vx - px, vy - py)
        if d < best:
            best = d
    return best


def _net_intersects_box(board, session, net_idx, box):
    x0, y0, x1, y1 = box
    net = board.nets[net_idx]
    for pidx in net.pads:
        p = board.pads[pidx]
        if x0 <= p.x <= x1 and y0 <= p.y <= y1:
            return True
    for _, _, pts in session.net_wires.get(net.name, []):
        for (ax, ay), (bx, by) in zip(pts, pts[1:]):
            if seg_to_box_dist(ax, ay, bx, by, x0, y0, x1, y1) <= 1e-3:
                return True
    for vx, vy, _, _, _ in session.net_vias.get(net.name, []):
        if x0 <= vx <= x1 and y0 <= vy <= y1:
            return True
    return False


def screen_conflict_linked_repair(board, session, report, rect_margin_cells=32):
    """Screen 4: conflict-linked repair group vs fixed bounding rectangle at equal budget."""
    grid_um = report.grid_um if report.grid_um > 0 else 100.0
    margin_um = rect_margin_cells * grid_um

    # 1. Build exact observed conflict graph G_conflict
    #    edge_weight[(u, v)] = [explain_cells, neg_co_conflict_passes]
    explain_adj = collections.defaultdict(lambda: collections.Counter())
    co_conf_adj = collections.defaultdict(lambda: collections.Counter())

    for det in report.unrouted_details:
        tidx = board.net_by_name.get(det.get("net", ""))
        if tidx is None:
            continue
        for ex in det.get("explain") or []:
            for blk in ex.get("blockers") or []:
                bidx = board.net_by_name.get(blk.get("net", ""))
                if bidx is None or bidx == tidx:
                    continue
                w = int(blk.get("cells") or 0) + int(blk.get("reverse_cells") or 0)
                if w <= 0:
                    w = 1
                explain_adj[tidx][bidx] += w
                explain_adj[bidx][tidx] += w

    # Negotiation co-conflict overlaps from --profile-nets per-pass conflicts
    # Restrict to late passes (second half / last 5 passes) and localized conflict boxes
    # (<=15% of grid area) so initial pass-1 chaos and whole-board power rails do not link
    # unrelated bystander nets across the board.
    pad_cells = 4
    grid_area = max(1, report.grid_nx * report.grid_ny)
    all_cpasses = sorted(report.pass_conflicts.keys())
    late_cpasses = all_cpasses[-5:] if len(all_cpasses) > 5 else all_cpasses
    for pnum in late_cpasses:
        crows = report.pass_conflicts[pnum]
        if len(crows) < 2:
            continue
        items = []
        for c in crows:
            x0, y0, x1, y1 = int(c["x0"]), int(c["y0"]), int(c["x1"]), int(c["y1"])
            area = max(1, (x1 - x0 + 1) * (y1 - y0 + 1))
            if report.grid_nx > 0 and area > 0.15 * grid_area:
                continue
            items.append((int(c["net"]), x0 - pad_cells, y0 - pad_cells, x1 + pad_cells, y1 + pad_cells))
        for i in range(len(items)):
            ni, ax0, ay0, ax1, ay1 = items[i]
            for j in range(i + 1, len(items)):
                nj, bx0, by0, bx1, by1 = items[j]
                if ni == nj:
                    continue
                if ax0 <= bx1 and bx0 <= ax1 and ay0 <= by1 and by0 <= ay1:
                    co_conf_adj[ni][nj] += 1
                    co_conf_adj[nj][ni] += 1

    # Estimate per-net single-attempt re-search expansion cost from saved trace
    net_attempt_cost = {}
    late_passes = sorted(report.pass_nets.keys())[-5:] if report.pass_nets else []
    late_costs = collections.defaultdict(list)
    for pnum in late_passes:
        for row in report.pass_nets[pnum]:
            e = int(row.get("expansions") or 0) + int(row.get("solo_expansions") or 0)
            if e > 0:
                late_costs[int(row["net"])].append(e)
    all_late = [v for vals in late_costs.values() for v in vals]
    median_cost = sorted(all_late)[len(all_late) // 2] if all_late else 10000

    for net in board.nets:
        nidx = net.idx
        if report.net_repair_exp.get(nidx, 0) > 0:
            net_attempt_cost[nidx] = report.net_repair_exp[nidx]
        elif late_costs.get(nidx):
            net_attempt_cost[nidx] = int(round(sum(late_costs[nidx]) / len(late_costs[nidx])))
        elif report.net_neg_exp.get(nidx, 0) > 0:
            net_attempt_cost[nidx] = report.net_neg_exp[nidx]
        else:
            net_attempt_cost[nidx] = median_cost

    # Precompute net copper bboxes for fast rectangle rejection
    net_bboxes = {}
    for net in board.nets:
        bb = _net_copper_bbox(board, session, net.idx)
        if bb is not None:
            net_bboxes[net.idx] = bb

    # 2. Evaluate every unrouted target net that has observed blockers
    target_results = []
    tot_b1 = 0
    tot_b1_rect = 0
    tot_b1_linked = 0
    tot_ball = 0
    tot_ball_rect = 0
    tot_ball_linked = 0
    tot_rect_nets = 0
    tot_rect_unrelated_nets = 0
    tot_linked_nets = 0
    tot_linked_unrelated_nets = 0
    tot_rect_budget_exp = 0
    tot_rect_unrelated_exp = 0
    tot_linked_unrelated_exp = 0
    tot_nonlocal_blockers = 0

    for det in report.unrouted_details:
        tidx = board.net_by_name.get(det.get("net", ""))
        if tidx is None:
            continue
        b1 = set(explain_adj[tidx].keys())
        if not b1:
            continue
        # 2-hop conflict-linked nets (cascade nets that conflicted with B1 in negotiation)
        b2 = set()
        for b in b1:
            for nb, cnt in co_conf_adj[b].items():
                if nb != tidx and nb not in b1 and cnt >= 2:
                    b2.add(nb)
            for nb in explain_adj[b]:
                if nb != tidx and nb not in b1:
                    b2.add(nb)
        b_all = b1 | b2

        # Open pad locus (report explain x_mm, y_mm are already in DSN y-up coordinates)
        open_pts = []
        for ex in det.get("explain") or []:
            if ex.get("blockers"):
                open_pts.append((float(ex.get("x_mm") or 0.0) * 1000.0, float(ex.get("y_mm") or 0.0) * 1000.0))
        if not open_pts:
            continue
        cx = sum(p[0] for p in open_pts) / len(open_pts)
        cy = sum(p[1] for p in open_pts) / len(open_pts)
        rbox = (
            min(p[0] for p in open_pts) - margin_um,
            min(p[1] for p in open_pts) - margin_um,
            max(p[0] for p in open_pts) + margin_um,
            max(p[1] for p in open_pts) + margin_um,
        )

        # Policy A: Fixed rectangle R_box(t, margin_cells)
        rect_candidates = []
        for nidx, bb in net_bboxes.items():
            if nidx == tidx:
                continue
            if bb[2] < rbox[0] or bb[0] > rbox[2] or bb[3] < rbox[1] or bb[1] > rbox[3]:
                continue
            if _net_intersects_box(board, session, nidx, rbox):
                dist = min(_net_min_dist_to_point(board, session, nidx, px, py) for px, py in open_pts)
                rect_candidates.append((dist, nidx))
        rect_candidates.sort(key=lambda t: (round(t[0], 1), t[1]))
        rect_full = [nidx for _, nidx in rect_candidates]

        # Policy B: Conflict-linked group C_linked(t) ordered deterministically
        linked_ranked = []
        seen_linked = {tidx}
        # Hop 1: direct observed blockers by explain_cells desc, net idx asc
        for b in sorted(b1, key=lambda n: (-explain_adj[tidx][n], -co_conf_adj[tidx].get(n, 0), n)):
            linked_ranked.append((1, b))
            seen_linked.add(b)
        # Hop 2: 2-hop conflict-linked neighbors by co-conflict passes desc, net idx asc
        hop2_scores = collections.Counter()
        for b in b1:
            for nb, cnt in co_conf_adj[b].items():
                if nb not in seen_linked:
                    hop2_scores[nb] += cnt
            for nb, w in explain_adj[b].items():
                if nb not in seen_linked:
                    hop2_scores[nb] += w
        for nb in sorted(hop2_scores, key=lambda n: (-hop2_scores[n], n)):
            linked_ranked.append((2, nb))
            seen_linked.add(nb)
        # Direct negotiation co-conflict neighbors of target (not yet included)
        for nb in sorted(co_conf_adj[tidx], key=lambda n: (-co_conf_adj[tidx][n], n)):
            if nb not in seen_linked:
                linked_ranked.append((2, nb))
                seen_linked.add(nb)

        # Equal-budget comparison:
        # 1) Equal net-count budget K = len(rect_full) (capped at 12 like regional repair's small group,
        #    or full rectangle if <= 12, and at least len(b1) if rect_full is tiny)
        rect_exp_budget = sum(net_attempt_cost[n] for n in rect_full)
        k_budget = len(rect_full)

        # Truncate linked to equal expansion budget (allowing at least 1 net if budget > 0)
        linked_eq_exp = []
        spent_linked = 0
        for _, nidx in linked_ranked:
            c = net_attempt_cost[nidx]
            if spent_linked + c <= rect_exp_budget or (not linked_eq_exp and rect_exp_budget > 0):
                linked_eq_exp.append(nidx)
                spent_linked += c
        # Equal net-count slice
        linked_eq_k = [nidx for _, nidx in linked_ranked[:k_budget]]

        rect_set = set(rect_full)
        linked_set = set(linked_eq_exp)
        linked_k_set = set(linked_eq_k)

        # Unrelated nets: nets with zero conflict link (neither B1 nor B2 nor direct co-conflict with target)
        related_universe = b_all | set(co_conf_adj[tidx].keys())
        rect_unrelated = [n for n in rect_full if n not in related_universe]
        linked_unrelated = [n for n in linked_eq_exp if n not in related_universe]
        nonlocal_blk = [n for n in linked_set if n in b_all and n not in rect_set]

        rect_unrel_exp = sum(net_attempt_cost[n] for n in rect_unrelated)
        linked_unrel_exp = sum(net_attempt_cost[n] for n in linked_unrelated)

        tot_b1 += len(b1)
        tot_b1_rect += len(b1 & rect_set)
        tot_b1_linked += len(b1 & linked_set)
        tot_ball += len(b_all)
        tot_ball_rect += len(b_all & rect_set)
        tot_ball_linked += len(b_all & linked_set)
        tot_rect_nets += len(rect_full)
        tot_rect_unrelated_nets += len(rect_unrelated)
        tot_linked_nets += len(linked_eq_exp)
        tot_linked_unrelated_nets += len(linked_unrelated)
        tot_rect_budget_exp += rect_exp_budget
        tot_rect_unrelated_exp += rect_unrel_exp
        tot_linked_unrelated_exp += linked_unrel_exp
        tot_nonlocal_blockers += len(nonlocal_blk)

        target_results.append({
            "net": det.get("net"),
            "b1_count": len(b1),
            "b_all_count": len(b_all),
            "rect_nets": len(rect_full),
            "rect_unrelated_nets": len(rect_unrelated),
            "rect_b1_covered": len(b1 & rect_set),
            "rect_ball_covered": len(b_all & rect_set),
            "linked_eq_exp_nets": len(linked_eq_exp),
            "linked_eq_k_nets": len(linked_k_set),
            "linked_b1_covered": len(b1 & linked_set),
            "linked_ball_covered": len(b_all & linked_set),
            "nonlocal_blockers_captured": len(nonlocal_blk),
            "rect_budget_exp": rect_exp_budget,
            "rect_unrelated_exp": rect_unrel_exp,
        })

    # Share of repair-phase and whole-board expansions saved by avoiding unrelated bystander nets
    unrelated_exp_frac = (tot_rect_unrelated_exp / tot_rect_budget_exp) if tot_rect_budget_exp > 0 else 0.0
    repair_exp_saved = int(round(report.repair_expansions * unrelated_exp_frac))
    repair_plus_sc_saved = int(round((report.repair_expansions + report.second_chance_expansions) * unrelated_exp_frac))
    tot = max(1, report.routing_expansions)

    return {
        "rect_margin_cells": rect_margin_cells,
        "targets_evaluated": len(target_results),
        "b1_total": tot_b1,
        "b1_recall_rect": (tot_b1_rect / tot_b1) if tot_b1 else 0.0,
        "b1_recall_linked": (tot_b1_linked / tot_b1) if tot_b1 else 0.0,
        "b_all_total": tot_ball,
        "b_all_recall_rect": (tot_ball_rect / tot_ball) if tot_ball else 0.0,
        "b_all_recall_linked": (tot_ball_linked / tot_ball) if tot_ball else 0.0,
        "rect_total_nets": tot_rect_nets,
        "rect_unrelated_nets": tot_rect_unrelated_nets,
        "rect_unrelated_net_rate": (tot_rect_unrelated_nets / tot_rect_nets) if tot_rect_nets else 0.0,
        "rect_unrelated_exp_share": unrelated_exp_frac,
        "linked_total_nets": tot_linked_nets,
        "linked_unrelated_nets": tot_linked_unrelated_nets,
        "nonlocal_blockers_captured": tot_nonlocal_blockers,
        "repair_phase_expansions": report.repair_expansions,
        "second_chance_expansions": report.second_chance_expansions,
        "repair_share_of_routing_exp": report.repair_expansions / tot if report.routing_expansions else 0.0,
        "repair_expansions_saved": repair_exp_saved,
        "repair_saved_share_of_routing_exp": repair_exp_saved / tot if report.routing_expansions else 0.0,
        "repair_plus_sc_saved_upper_bound": repair_plus_sc_saved,
        "repair_plus_sc_share_of_routing_exp": repair_plus_sc_saved / tot if report.routing_expansions else 0.0,
        "repair_starved_zero_exp": (report.repair_expansions == 0 and len(target_results) > 0),
        "targets": target_results,
    }


# ---------------------------------------------------------------------------
# Board orchestration, aggregation, and verdicts
# ---------------------------------------------------------------------------


def analyze_board(dsn_path, ses_path, report_path, suite="unknown", board_name=None, rect_margin_cells=32):
    """Run all 4 offline cheap screens on one saved board triple."""
    with open(dsn_path, encoding="utf-8") as f:
        dsn_text = f.read()
    with open(ses_path, encoding="utf-8") as f:
        ses_text = f.read()
    with open(report_path, encoding="utf-8") as f:
        rep_json = json.load(f)

    stem = board_name or os.path.splitext(os.path.basename(dsn_path))[0]
    board = parse_dsn(dsn_text)
    session = parse_ses(ses_text, board)
    report = parse_report(rep_json, board, board_name=stem)
    cindex = _build_clearance_index(board, session)

    s1 = screen_repeated_channel_copy(board, session, report, cindex=cindex)
    s2 = screen_pin_bank_flow_cut(board, session, report)
    s3 = screen_contested_exit_trunk_check(board, session, report)
    s4 = screen_conflict_linked_repair(board, session, report, rect_margin_cells=rect_margin_cells)

    return {
        "board": stem,
        "suite": suite,
        "layers": len(board.layers),
        "nets": len(board.nets),
        "pads": len(board.pads),
        "connections": report.connections,
        "connections_routed": report.connections_routed,
        "connections_off_board": report.connections_off_board,
        "grid_um": report.grid_um,
        "routing_expansions": report.routing_expansions,
        "export_expansions": report.export_expansions,
        "negotiation_expansions": report.negotiation_expansions,
        "negotiate_pass1_expansions": report.negotiate_pass1_expansions,
        "negotiate_later_expansions": report.negotiate_later_expansions,
        "endgame_expansions": report.endgame_expansions,
        "second_chance_expansions": report.second_chance_expansions,
        "repair_expansions": report.repair_expansions,
        "cleanup_expansions": report.cleanup_expansions,
        "negotiation_passes": report.negotiation_passes,
        "screen1_channel_copy": s1,
        "screen2_flow_cut": s2,
        "screen3_trunk_check": s3,
        "screen4_conflict_repair": s4,
    }


def _aggregate_suite(rows):
    """Aggregate all 4 screens over a list of board result dicts."""
    tot_exp = sum(r["routing_expansions"] for r in rows)
    tot_neg = sum(r["negotiation_expansions"] for r in rows)
    tot_rep = sum(r["repair_expansions"] for r in rows)
    denom = max(1, tot_exp)
    neg_denom = max(1, tot_neg)

    s1_chan = sum(r["screen1_channel_copy"]["channel_removable_expansions"] for r in rows)
    s1_chan_stat = sum(r["screen1_channel_copy"]["channel_static_removable_expansions"] for r in rows)
    s1_comb = sum(r["screen1_channel_copy"]["combined_removable_expansions"] for r in rows)
    s1_comb_stat = sum(r["screen1_channel_copy"]["combined_static_removable_expansions"] for r in rows)
    s2_retry = sum(r["screen2_flow_cut"]["doomed_retry_expansions"] for r in rows)
    s2_prov = sum(r["screen2_flow_cut"]["provable_total_expansions"] for r in rows)
    s2_total = sum(r["screen2_flow_cut"]["doomed_total_expansions"] for r in rows)
    s3_guard = sum(r["screen3_trunk_check"]["guarded_removable_expansions"] for r in rows)
    s3_naive = sum(r["screen3_trunk_check"]["naive_removable_expansions"] for r in rows)
    s3_prot = sum(r["screen3_trunk_check"]["guard_protected_expansions"] for r in rows)
    s4_rep = sum(r["screen4_conflict_repair"]["repair_expansions_saved"] for r in rows)
    s4_rep_sc = sum(r["screen4_conflict_repair"]["repair_plus_sc_saved_upper_bound"] for r in rows)

    b1_tot = sum(r["screen4_conflict_repair"]["b1_total"] for r in rows)
    b1_rect = sum(round(r["screen4_conflict_repair"]["b1_recall_rect"] * r["screen4_conflict_repair"]["b1_total"]) for r in rows)
    b1_link = sum(round(r["screen4_conflict_repair"]["b1_recall_linked"] * r["screen4_conflict_repair"]["b1_total"]) for r in rows)
    ball_tot = sum(r["screen4_conflict_repair"]["b_all_total"] for r in rows)
    ball_rect = sum(round(r["screen4_conflict_repair"]["b_all_recall_rect"] * r["screen4_conflict_repair"]["b_all_total"]) for r in rows)
    ball_link = sum(round(r["screen4_conflict_repair"]["b_all_recall_linked"] * r["screen4_conflict_repair"]["b_all_total"]) for r in rows)

    return {
        "boards": len(rows),
        "routing_expansions": tot_exp,
        "negotiation_expansions": tot_neg,
        "repair_expansions": tot_rep,
        "screen1_channel_copy": {
            "channel_groups": sum(r["screen1_channel_copy"]["channel_groups"] for r in rows),
            "channel_static_verified_nets": sum(r["screen1_channel_copy"]["channel_static_verified_copy_nets"] for r in rows),
            "channel_verified_nets": sum(r["screen1_channel_copy"]["channel_verified_copy_nets"] for r in rows),
            "combined_static_verified_nets": sum(r["screen1_channel_copy"]["combined_static_verified_nets"] for r in rows),
            "combined_verified_nets": sum(r["screen1_channel_copy"]["combined_verified_nets"] for r in rows),
            "channel_static_removable_expansions": s1_chan_stat,
            "channel_removable_expansions": s1_chan,
            "combined_static_removable_expansions": s1_comb_stat,
            "combined_removable_expansions": s1_comb,
            "channel_static_share": s1_chan_stat / denom if tot_exp else 0.0,
            "channel_share": s1_chan / denom if tot_exp else 0.0,
            "combined_static_share": s1_comb_stat / denom if tot_exp else 0.0,
            "combined_share": s1_comb / denom if tot_exp else 0.0,
            "max_board_channel_share": max((r["screen1_channel_copy"]["channel_static_share_of_routing_exp"] for r in rows), default=0.0),
        },
        "screen2_flow_cut": {
            "banks_inspected": sum(r["screen2_flow_cut"]["banks_inspected"] for r in rows),
            "starved_banks": sum(r["screen2_flow_cut"]["starved_banks"] for r in rows),
            "total_exit_shortage": sum(r["screen2_flow_cut"]["total_exit_shortage"] for r in rows),
            "false_positives": sum(r["screen2_flow_cut"]["false_positives"] for r in rows),
            "doomed_retry_expansions": s2_retry,
            "provable_total_expansions": s2_prov,
            "doomed_total_expansions": s2_total,
            "retry_share": s2_retry / denom if tot_exp else 0.0,
            "provable_total_share": s2_prov / denom if tot_exp else 0.0,
            "total_share": s2_total / denom if tot_exp else 0.0,
            "max_board_retry_share": max((r["screen2_flow_cut"]["removable_share_retry"] for r in rows), default=0.0),
        },
        "screen3_trunk_check": {
            "contested_pads": sum(r["screen3_trunk_check"]["contested_pads"] for r in rows),
            "total_trunks": sum(r["screen3_trunk_check"]["total_trunks"] for r in rows),
            "trunks_touching_contested_exit": sum(r["screen3_trunk_check"]["trunks_touching_contested_exit"] for r in rows),
            "naive_removable_expansions": s3_naive,
            "guarded_removable_expansions": s3_guard,
            "guard_protected_expansions": s3_prot,
            "naive_share": s3_naive / denom if tot_exp else 0.0,
            "guarded_share": s3_guard / denom if tot_exp else 0.0,
            "guarded_neg_share": s3_guard / neg_denom if tot_neg else 0.0,
            "max_board_guarded_share": max((r["screen3_trunk_check"]["guarded_share_of_routing_exp"] for r in rows), default=0.0),
        },
        "screen4_conflict_repair": {
            "targets_evaluated": sum(r["screen4_conflict_repair"]["targets_evaluated"] for r in rows),
            "b1_recall_rect": b1_rect / b1_tot if b1_tot else 0.0,
            "b1_recall_linked": b1_link / b1_tot if b1_tot else 0.0,
            "b_all_recall_rect": ball_rect / ball_tot if ball_tot else 0.0,
            "b_all_recall_linked": ball_link / ball_tot if ball_tot else 0.0,
            "nonlocal_blockers_captured": sum(r["screen4_conflict_repair"]["nonlocal_blockers_captured"] for r in rows),
            "repair_expansions_saved": s4_rep,
            "repair_saved_share": s4_rep / denom if tot_exp else 0.0,
            "repair_plus_sc_saved_upper_bound": s4_rep_sc,
            "repair_plus_sc_share": s4_rep_sc / denom if tot_exp else 0.0,
        },
    }


def compute_verdicts(overall, by_suite):
    """Derive prototype / hold / no-go verdicts with explicit future-board-scale notes."""
    verdicts = {}

    s1_comb = overall["screen1_channel_copy"]["combined_share"]
    s1_max = overall["screen1_channel_copy"]["max_board_channel_share"]
    if s1_comb >= 0.05:
        v1 = "prototype"
    elif s1_max >= 0.15:
        v1 = "hold"
    else:
        v1 = "no-go"
    verdicts["screen1_channel_copy"] = {
        "verdict": v1,
        "combined_share": s1_comb,
        "max_board_channel_share": s1_max,
        "scale_note": (
            "Targets large repeated-channel designs (16-64 channel audio mixers, LED matrices, "
            "multi-phase power/DAQ backplanes) where >50% of nets belong to rigid-transform clones; "
            "judge on a 16-channel+ repeated board with >=100M expansions."
        ),
    }

    s2_retry = overall["screen2_flow_cut"]["retry_share"]
    s2_prov = overall["screen2_flow_cut"].get("provable_total_share", s2_retry)
    s2_fp = overall["screen2_flow_cut"]["false_positives"]
    s2_starved = overall["screen2_flow_cut"]["starved_banks"]
    if s2_fp == 0 and s2_retry >= 0.05:
        v2 = "prototype"
    elif s2_fp == 0 and (s2_prov >= 0.05 or s2_starved > 0):
        v2 = "hold"
    else:
        v2 = "no-go"
    verdicts["screen2_flow_cut"] = {
        "verdict": v2,
        "retry_share": s2_retry,
        "provable_total_share": s2_prov,
        "starved_banks": s2_starved,
        "false_positives": s2_fp,
        "scale_note": (
            "Targets high-pin-count fine-pitch BGAs (>=256-1024 balls) where interior balls have "
            "legal terminals (unlike KRT's static boxed-in balls) yet exceed boundary escape capacity "
            "across multiple negotiation passes; judge on multi-layer 400+ ball BGA boards with "
            "realistic HDI rules."
        ),
    }

    s3_guard = overall["screen3_trunk_check"]["guarded_share"]
    if s3_guard >= 0.05:
        v3 = "prototype"
    elif s3_guard >= 0.02:
        v3 = "hold"
    else:
        v3 = "no-go"
    verdicts["screen3_trunk_check"] = {
        "verdict": v3,
        "guarded_share": s3_guard,
        "guarded_neg_share": overall["screen3_trunk_check"]["guarded_neg_share"],
        "scale_note": (
            "Scales with net fan-out (multi-pin power/clock/bus nets on large boards where one "
            "branch conflicts while distant trunks remain clean); requires live completion check "
            "on StickHub and video before adoption because naive partial negotiation lost StickHub."
        ),
    }

    s4_rep = overall["screen4_conflict_repair"]["repair_saved_share"]
    s4_ball_gain = (
        overall["screen4_conflict_repair"]["b_all_recall_linked"]
        - overall["screen4_conflict_repair"]["b_all_recall_rect"]
    )
    if s4_rep >= 0.05:
        v4 = "prototype"
    elif s4_ball_gain >= 0.15 or overall["screen4_conflict_repair"]["nonlocal_blockers_captured"] > 0:
        v4 = "hold"
    else:
        v4 = "no-go"
    verdicts["screen4_conflict_repair"] = {
        "verdict": v4,
        "repair_saved_share": s4_rep,
        "b_all_recall_gain": s4_ball_gain,
        "nonlocal_blockers_captured": overall["screen4_conflict_repair"]["nonlocal_blockers_captured"],
        "scale_note": (
            "Whole-board expansion saving is bounded by repair's small share of total expansions "
            "(0% on video today due to budget starvation; <4% on coldfire), so it is NOT a whole-board "
            "speed win; however, its higher 2-hop blocker recall and non-local cascade capture make it "
            "a candidate selection policy if Lee funds Step C4 regional repair."
        ),
    }
    return verdicts


def discover_dir_triples(directory):
    """Find sorted (board_stem, dsn, ses, report) tuples inside a saved bench output directory."""
    triples = []
    if not os.path.isdir(directory):
        return triples
    for fn in sorted(os.listdir(directory)):
        if not fn.endswith(".route.json"):
            continue
        stem = fn[:-len(".route.json")]
        dsn = os.path.join(directory, stem + ".dsn")
        ses = os.path.join(directory, stem + ".ses")
        rep = os.path.join(directory, fn)
        if os.path.isfile(dsn) and os.path.isfile(ses):
            triples.append((stem, dsn, ses, rep))
    return triples


def summarize_results(board_rows):
    """Build the full JSON summary across suites and combined."""
    by_suite_rows = collections.defaultdict(list)
    for r in board_rows:
        by_suite_rows[r["suite"]].append(r)
    by_suite = {s: _aggregate_suite(rs) for s, rs in sorted(by_suite_rows.items())}
    overall = _aggregate_suite(board_rows)
    verdicts = compute_verdicts(overall, by_suite)
    return {
        "schema": 1,
        "overall": overall,
        "by_suite": by_suite,
        "verdicts": verdicts,
        "boards": board_rows,
    }


def _pct(v):
    return f"{100.0 * v:.2f}%"


def format_markdown(summary):
    """Render a concise Markdown summary table of all four screens."""
    ov = summary["overall"]
    vd = summary["verdicts"]
    lines = [
        "## Headline expansion shares and verdicts",
        "",
        "| Screen | Combined removable share | Demos share | KRT share | Verdict |",
        "|---|---:|---:|---:|---|",
    ]
    demos = summary["by_suite"].get("demos")
    krt = summary["by_suite"].get("krt")
    rows = [
        (
            "1. Repeated-channel route copy (channels / +clones)",
            f"{_pct(ov['screen1_channel_copy']['channel_share'])} / {_pct(ov['screen1_channel_copy']['combined_share'])}",
            f"{_pct(demos['screen1_channel_copy']['channel_share'])} / {_pct(demos['screen1_channel_copy']['combined_share'])}" if demos else "—",
            f"{_pct(krt['screen1_channel_copy']['channel_share'])} / {_pct(krt['screen1_channel_copy']['combined_share'])}" if krt else "—",
            vd["screen1_channel_copy"]["verdict"],
        ),
        (
            "2. Pin-bank flow cut (retry / total doomed)",
            f"{_pct(ov['screen2_flow_cut']['retry_share'])} / {_pct(ov['screen2_flow_cut']['total_share'])}",
            f"{_pct(demos['screen2_flow_cut']['retry_share'])} / {_pct(demos['screen2_flow_cut']['total_share'])}" if demos else "—",
            f"{_pct(krt['screen2_flow_cut']['retry_share'])} / {_pct(krt['screen2_flow_cut']['total_share'])}" if krt else "—",
            vd["screen2_flow_cut"]["verdict"],
        ),
        (
            "3. Contested-exit trunk check (guarded / naive)",
            f"{_pct(ov['screen3_trunk_check']['guarded_share'])} / {_pct(ov['screen3_trunk_check']['naive_share'])}",
            f"{_pct(demos['screen3_trunk_check']['guarded_share'])} / {_pct(demos['screen3_trunk_check']['naive_share'])}" if demos else "—",
            f"{_pct(krt['screen3_trunk_check']['guarded_share'])} / {_pct(krt['screen3_trunk_check']['naive_share'])}" if krt else "—",
            vd["screen3_trunk_check"]["verdict"],
        ),
        (
            "4. Conflict-linked repair vs fixed rect (repair / +2nd chance)",
            f"{_pct(ov['screen4_conflict_repair']['repair_saved_share'])} / {_pct(ov['screen4_conflict_repair']['repair_plus_sc_share'])}",
            f"{_pct(demos['screen4_conflict_repair']['repair_saved_share'])} / {_pct(demos['screen4_conflict_repair']['repair_plus_sc_share'])}" if demos else "—",
            f"{_pct(krt['screen4_conflict_repair']['repair_saved_share'])} / {_pct(krt['screen4_conflict_repair']['repair_plus_sc_share'])}" if krt else "—",
            vd["screen4_conflict_repair"]["verdict"],
        ),
    ]
    for name, comb, ds, ks, v in rows:
        lines.append(f"| {name} | {comb} | {ds} | {ks} | **{v}** |")

    lines += [
        "",
        "## Per-board removable share of routing expansions",
        "",
        "| Suite | Board | Routing exp | S1 chan / +clones | S2 flow-cut retry | S3 guarded trunk | S4 conflict repair |",
        "|---|---|---:|---:|---:|---:|---:|",
    ]
    for r in summary["boards"]:
        s1 = r["screen1_channel_copy"]
        s2 = r["screen2_flow_cut"]
        s3 = r["screen3_trunk_check"]
        s4 = r["screen4_conflict_repair"]
        lines.append(
            f"| {r['suite']} | `{r['board']}` | {r['routing_expansions']:,} | "
            f"{_pct(s1['channel_share_of_routing_exp'])} / {_pct(s1['combined_share_of_routing_exp'])} | "
            f"{_pct(s2['removable_share_retry'])} | "
            f"{_pct(s3['guarded_share_of_routing_exp'])} | "
            f"{_pct(s4['repair_saved_share_of_routing_exp'])} |"
        )
    return "\n".join(lines) + "\n"


def main(argv=None):
    ap = argparse.ArgumentParser(description="Run Step R3 four cheap screens on saved HyperRoute runs.")
    ap.add_argument("--dir", action="append", default=[], metavar="SUITE=DIR",
                    help="Directory of saved BOARD.{dsn,ses,route.json} triples (repeatable).")
    ap.add_argument("--board", nargs=3, action="append", default=[], metavar=("DSN", "SES", "REPORT"),
                    help="Explicit saved board triple (repeatable).")
    ap.add_argument("--rect-margin-cells", type=int, default=32,
                    help="Fixed rectangle half-margin in grid cells for Screen 4 (default: 32).")
    ap.add_argument("--json", dest="json_out", default="", help="Write full JSON summary to FILE.")
    ap.add_argument("--md", dest="md_out", default="", help="Write Markdown table to FILE.")
    args = ap.parse_args(argv)

    triples = []
    for spec in args.dir:
        if "=" in spec:
            suite, path = spec.split("=", 1)
        else:
            suite, path = "default", spec
        for stem, dsn, ses, rep in discover_dir_triples(path):
            triples.append((suite, stem, dsn, ses, rep))
    for dsn, ses, rep in args.board:
        stem = os.path.splitext(os.path.basename(dsn))[0]
        triples.append(("single", stem, dsn, ses, rep))

    if not triples:
        ap.error("no saved board triples found (pass --dir SUITE=DIR or --board DSN SES REPORT)")

    rows = []
    for suite, stem, dsn, ses, rep in triples:
        row = analyze_board(dsn, ses, rep, suite=suite, board_name=stem, rect_margin_cells=args.rect_margin_cells)
        rows.append(row)

    summary = summarize_results(rows)
    md = format_markdown(summary)
    if args.json_out:
        os.makedirs(os.path.dirname(os.path.abspath(args.json_out)), exist_ok=True)
        with open(args.json_out, "w", encoding="utf-8") as f:
            json.dump(summary, f, indent=2)
    if args.md_out:
        os.makedirs(os.path.dirname(os.path.abspath(args.md_out)), exist_ok=True)
        with open(args.md_out, "w", encoding="utf-8") as f:
            f.write(md)
    print(md, end="")
    return 0


if __name__ == "__main__":
    sys.exit(main())
