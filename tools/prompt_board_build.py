#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Place a kr_board_spec_v1 netlist and write an unrouted KiCad 10 project."""
import argparse
from dataclasses import dataclass, field, replace
from html import escape
import json
import math
from pathlib import Path
import re
import uuid


@dataclass(frozen=True)
class Pad:
    number: str
    x: float
    y: float
    w: float
    h: float
    drill: tuple = ()
    shape: str = "roundrect"
    paste: bool = True
    # The usual IPC roundrect corner is capped at 0.25 mm. Some larger
    # lands specify 25% of the short side without that cap.
    full_radius: bool = False

    @property
    def radius(self):
        quarter = min(self.w, self.h)/4
        return quarter if self.full_radius else min(.25, quarter)


@dataclass(frozen=True)
class Package:
    w: float
    h: float
    pads: tuple
    connector: bool = False
    # Body offset from land pattern centre. Connector mouths point down (+Y).
    dx: float = 0
    dy: float = 0


def _pair(w, h, offset, pw, ph, shape="roundrect"):
    return Package(w, h, tuple(Pad(n, x, 0, pw, ph, shape=shape)
                              for n, x in (("1", -offset), ("2", offset))))


def _perimeter(w, h, sides, count, pitch, offset, length, width):
    """KiCad pin order, starting at top left and walking down the left side."""
    pads = []
    for side in range(0, 4, 4 // sides):
        for i in range(count):
            t = (i - (count - 1) / 2) * pitch
            x, y = ((-offset, t), (t, offset), (offset, -t), (-t, -offset))[side]
            pw, ph = (width, length) if side % 2 else (length, width)
            pads.append(Pad(str(len(pads) + 1), x, y, pw, ph))
    return Package(w, h, tuple(pads))


def _row(n, terminal):
    pitch, diameter, drill = (5.08, 2.6, 1.3) if terminal else (2.54, 1.7, 1)
    pads = tuple(Pad(str(i+1), (i-(n-1)/2)*pitch, .3 if terminal else 0,
                     diameter, diameter, (drill,),
                     "circle" if i else ("roundrect" if terminal else "rect"))
                 for i in range(n))
    return Package(n*pitch, 9.8 if terminal else pitch, pads, True)


# Land dimensions in mm, checked against KiCad 10.0.9. Origins are local to
# the placement envelope. Preserve repeated pad numbers (tabs, switches, shells).
_qfn = _perimeter(4, 4, 4, 6, .5, 1.9375, .825, .25)
PACKAGES = {
    "C_1210_3225Metric": _pair(3.2, 2.5, 1.475, 1.15, 2.7),
    "BarrelJack_CUI_PJ-102AH_Horizontal": Package(9, 14.4, (
        Pad("1", 0, -6.2, 2.6, 2.6, (1.6,), "rect"),
        Pad("2", 0, -.2, 2.6, 2.6, (1.6,), "circle"),
        Pad("3", 4.7, -3.2, 2.6, 2.6, (1.6,), "circle")), True, dy=.3),
    "SW_SPST_PTS810": Package(4.2, 3.2, tuple(
        Pad(pin, x, y, 1.05, .65, shape="rect")
        for pin, y in (("1", -1.075), ("2", 1.075)) for x in (-2.075, 2.075))),
    "Relay_SPDT_Omron-G5LE-1": Package(16.5, 22.5, tuple(
        Pad(str(i+1), x, y-8.7, 2.5, 2.5, (1.3,), "oval" if i else "rect")
        for i, (x, y) in enumerate([(0, 0), (-6, 2), (-6, 14.2), (6, 14.2), (6, 2)]))),
    "Texas_DSG0008A_WSON-8-1EP_2x2mm_P0.5mm_EP0.9x1.6mm": Package(2, 2,
        _perimeter(2, 2, 2, 4, .5, .95, .6, .25).pads
        + (Pad("9", 0, 0, .9, 1.6, shape="rect", paste=False),
           Pad("", 0, -.4, .73, .64), Pad("", 0, .4, .73, .64))),
    "R_0805": _pair(2, 1.25, .9125, 1.025, 1.4),
    "C_0805": _pair(2, 1.25, .95, 1, 1.45),
    "C_1206": _pair(3.2, 1.6, 1.475, 1.15, 1.8),
    "LED_0805": _pair(2, 1.25, .9375, .975, 1.4),
    "D_SMA": _pair(4.6, 3, 2, 2.5, 1.8),
    "D_SOD123": _pair(2.8, 1.8, 1.65, .9, 1.2),
    "L_SMD_5x5": _pair(5, 5, 1.8, 1.5, 4.2, "rect"),
    "L_Bourns-SRN6028": _pair(6.6, 6.2, 2.35, 1.6, 5.7, "rect"),
    "SOIC-8": _perimeter(3.9, 4.9, 2, 4, 1.27, 2.475, 1.95, .6),
    "SOIC-16": _perimeter(3.9, 9.9, 2, 8, 1.27, 2.475, 1.95, .6),
    "LQFP-32": _perimeter(7, 7, 4, 8, .8, 4.175, 1.5, .5),
    "QFN-24": Package(4, 4, _qfn.pads + (Pad("25", 0, 0, 2.6, 2.6, shape="rect", paste=False),)
                      + tuple(Pad("", x, y, 1.05, 1.05)
                              for x in (-.65, .65) for y in (-.65, .65))),
    "SOT-23-6": _perimeter(1.6, 2.9, 2, 3, .95, 1.1375, 1.325, .6),
    "SOT-23": Package(1.3, 2.9, (Pad("1", -.9375, -.95, 1.475, .6),
                               Pad("2", -.9375, .95, 1.475, .6),
                               Pad("3", .9375, 0, 1.475, .6))),
    "SOT-223-3": Package(3.7, 6.7, (Pad("1", -3.15, -2.3, 2, 1.5, full_radius=True),
                                   Pad("2", -3.15, 0, 2, 1.5, full_radius=True),
                                   Pad("3", -3.15, 2.3, 2, 1.5, full_radius=True),
                                   Pad("2", 3.15, 0, 2, 3.8, full_radius=True))),
    # USB4125, SM04B-SRSS-TB, horizontal slotted barrel jack and MKDS 1,5.
    "USB_C_Receptacle_Power6": Package(8.94, 6.8, (
        Pad("B12", -2.75, -3.08, .8, 1.2), Pad("B9", -1.52, -3.08, .76, 1.2),
        Pad("A5", -.5, -3.08, .7, 1.2), Pad("B5", .5, -3.08, .7, 1.2),
        Pad("A9", 1.52, -3.08, .76, 1.2), Pad("A12", 2.75, -3.08, .8, 1.2))
        + tuple(Pad("SH", x, y, 1.1, 1.7, (.6, 1.2), "oval")
                for x in (-4.32, 4.32) for y in (-3, .8)), True),
    "JST_SH_4P_1mm": Package(6, 4.25,
        tuple(Pad(str(i+1), i-1.5, -2, .6, 1.55) for i in range(4))
        + tuple(Pad("MP", x, 1.875, 1.2, 1.8) for x in (-2.8, 2.8)), True, dy=.45),
    "BarrelJack_THT": Package(9, 14.5, (
        Pad("1", 0, -6, 3.5, 3.5, (3, 1), "rect"),
        Pad("2", 0, 0, 3.5, 3, (3, 1), full_radius=True),
        Pad("3", 4.7, -3, 3.5, 3.5, (1, 3), full_radius=True)), True, dy=.45),
    "TerminalBlock_2P_5.08mm": _row(2, True),
    **{f"PinHeader_1x{n:02}_2.54mm": _row(n, False) for n in (4, 6, 8)},
    "SW_Tactile_6x6": Package(6, 6, tuple(
        Pad(pin, x, y, 2, 2, (1.1,), "circle")
        for pin, y in (("1", -2.25), ("2", 2.25)) for x in (-3.25, 3.25))),
    # SRD series, Form C.
    "Relay_SPDT_5V": Package(19.6, 15.4, (
        Pad("1", -8.5, 0, 3, 3, (1.3,), "circle"),
        Pad("2", -6.55, 6.05, 2.5, 2.5, (1,), "circle"),
        Pad("3", 5.65, 6.05, 3, 3, (1.3,), "circle"),
        Pad("4", 5.7, -6, 3, 3, (1.3,), "circle"),
        Pad("5", -6.55, -5.95, 2.5, 2.5, (1,), "circle"))),
}


def _hole(drill):
    return Package(drill, drill, (Pad("", 0, 0, drill, drill, (drill,), "circle"),))


PACKAGES.update({"MountingHole_M3": _hole(3.2), "MountingHole_M2.5": _hole(2.7)})
EDGES = {"bottom": 0, "right": 90, "top": 180, "left": 270}
GAP = .25
MARGIN = .3


@dataclass
class Part:
    ref: str
    value: str
    name: str
    package: Package
    block: str = ""
    edge: str = "interior"
    nets: dict = field(default_factory=dict)
    keepout: float = 0

    def __post_init__(self):
        p = self.package
        self.sx = max(p.w/2 + abs(p.dx), *(abs(a.x) + a.w/2 for a in p.pads)) + .25
        self.sy = max(p.h/2 + abs(p.dy), *(abs(a.y) + a.h/2 for a in p.pads)) + .25
        self.hole = self.name.split(":")[-1].startswith("MountingHole")
        # Both legends go behind the mating face. Move the pattern and its
        # origin together so the outer silk is only 0.5 mm from Edge.Cuts.
        self.shift = 0
        if p.connector:
            self.shift = 1.1
            self.package = replace(p, dy=p.dy+self.shift,
                                   pads=tuple(replace(a, y=a.y+self.shift) for a in p.pads))
        if self.hole:
            self.rx = self.ry = max(self.keepout, self.sx + .15)
        else:
            # Reserve the silk legend inside the courtyard, even after rotation.
            self.rx = max(self.sx + .2, .36*len(self.ref) + .65)
            # Lowercase descenders can reach the reference on the next line.
            self.legend_gap = 1.4 if re.search("[gjpqy]", self.value) else 1.1
            self.ry = self.sy + (self.legend_gap + .2 if p.connector else 1.45)


class PlacementError(ValueError):
    """Machine-readable failure, with a tested board size when packing failed."""

    def __init__(self, code, message, **details):
        super().__init__(message)
        self.details = dict(status="error", code=code, message=message, **details)


_ALIASES = {
    "R_0805_2012Metric": "R_0805", "C_0805_2012Metric": "C_0805",
    "C_1206_3216Metric": "C_1206", "LED_0805_2012Metric": "LED_0805",
    "D_SOD-123": "D_SOD123", "SOT-223-3_TabPin2": "SOT-223-3",
    "SOIC-8_3.9x4.9mm_P1.27mm": "SOIC-8", "SOIC-16_3.9x9.9mm_P1.27mm": "SOIC-16",
    "LQFP-32_7x7mm_P0.8mm": "LQFP-32",
    "QFN-24-1EP_4x4mm_P0.5mm_EP2.6x2.6mm": "QFN-24",
    "USB_C_Receptacle_GCT_USB4125-xx-x_6P_TopMnt_Horizontal": "USB_C_Receptacle_Power6",
    "JST_SH_SM04B-SRSS-TB_1x04-1MP_P1.00mm_Horizontal": "JST_SH_4P_1mm",
}


def _package(name):
    key = name.split(":")[-1]
    key = _ALIASES.get(key, key)
    if key in PACKAGES:
        return PACKAGES[key]
    header = re.fullmatch(r"PinHeader_1x(\d{1,2})_P?2\.54mm(?:_Vertical)?", key)
    terminal = re.fullmatch(r"TerminalBlock_(\d{1,2})P_5\.08mm", key)
    terminal = terminal or re.fullmatch(
        r"TerminalBlock_Phoenix_MKDS-1,5-(\d{1,2})-5\.08_1x\d{2}_P5\.08mm_Horizontal", key)
    if header and 2 <= int(header[1]) <= 40:
        return _row(int(header[1]), False)
    if terminal and 2 <= int(terminal[1]) <= 16:
        return _row(int(terminal[1]), True)
    raise ValueError(f"Unsupported footprint: {name}")


def _pattern(pads):
    ox = min((x for _, _, x, _ in pads), default=0)
    oy = min((y for _, _, _, y in pads), default=0)
    return sorted((n, round(x-ox, 6), round(y-oy, 6), net) for n, net, x, y in pads)


def _parts(spec, netlist):
    edges = {b["id"]: b.get("edge", "interior") for b in spec.get("blocks", [])}
    parts = {}
    for c in netlist["components"]:
        ref, name = c["ref"], c["footprint"]
        if not re.fullmatch(r"[A-Za-z][A-Za-z0-9_]*", ref) or ref in parts:
            raise ValueError(f"Invalid or repeated reference: {ref}")
        package = _package(name)
        block = c.get("block_id", "")
        edge = "interior"
        if package.connector or ref.startswith("SW"):
            edge = c.get("edge") or c.get("edge_preference")
            if not edge or edge == "any":
                edge = edges.get(block, "interior")
        if edge != "interior" and edge not in EDGES:
            raise ValueError(f"Unknown edge: {edge}")
        parts[ref] = Part(ref, str(c.get("value", "")), name, package, block, edge)
    nets = set()
    for net in netlist["nets"]:
        name = net["name"]
        if not name or name in nets or not name.isprintable():
            raise ValueError(f"Invalid or repeated net: {name}")
        nets.add(name)
        for node in net["endpoints"]:
            ref, pin = (node["ref"], node["pin"]) if isinstance(node, dict) else node
            pin = str(pin)
            if ref not in parts or not pin or pin not in {p.number for p in parts[ref].package.pads}:
                raise ValueError(f"Unknown endpoint: {ref}.{pin}")
            if parts[ref].nets.setdefault(pin, name) != name:
                raise ValueError(f"Conflicting nets on {ref}.{pin}")
    for c in netlist["components"]:
        part = parts[c["ref"]]
        for pin, net in c.get("connections", {}).items():
            if part.nets.get(pin) != net:
                raise ValueError(f"Endpoint mismatch on {part.ref}.{pin}")
        if "pads" in c:
            # The catalog may use a corner pin as origin and headers run
            # vertically. Compare the entire pattern after rigid alignment.
            vertical = part.name.endswith("_Vertical")
            actual = [(a["number"], a.get("net"), a["x_mm"], a["y_mm"]) for a in c["pads"]]
            if vertical:
                actual = [(n, net, y, -x) for n, net, x, y in actual]
            expected = [(a.number, part.nets.get(a.number), a.x, a.y)
                        for a in part.package.pads if a.number]
            if _pattern(actual) != _pattern(expected):
                raise ValueError(f"Catalog pad mismatch on {part.ref}")
    return parts, sorted(nets)


@dataclass(frozen=True)
class Position:
    part: Part
    x: float
    y: float
    rot: int

    @property
    def bounds(self):
        a, b = self.part.rx, self.part.ry
        if self.rot % 180:
            a, b = b, a
        return tuple(round(v, 6) for v in (self.x-a, self.y-b, self.x+a, self.y+b))


def _inside(rect, w, h, radius):
    left, top, right, bottom = rect
    if min(left, top, w-right, h-bottom) < MARGIN - 1e-6:
        return False
    # Farthest corner of the box from the rounded rectangle's inner core.
    dx = max(0, radius - min(left, w-right))
    dy = max(0, radius - min(top, h-bottom))
    return math.hypot(dx, dy) <= max(0, radius-MARGIN) + 1e-6


def _overlap(a, b):
    return max(a[0]-b[2], b[0]-a[2], a[1]-b[3], b[1]-a[3]) < GAP - 1e-6


def _fixed(board, parts):
    fixed = []
    for i, hole in enumerate(board.get("mounting_holes", []), 1):
        x, y, d = (hole[k] for k in ("x_mm", "y_mm", "drill_mm"))
        pad = hole.get("pad_mm", 2*d)
        radius = max(pad/2, hole.get("keepout_radius_mm", 0))
        ref = hole.get("ref", f"H{i}")
        if (not all(map(math.isfinite, (x, y, d, pad, radius))) or d <= 0 or pad < d
                or not re.fullmatch(r"[A-Za-z][A-Za-z0-9_]*", ref)
                or ref in parts or any(p.part.ref == ref for p in fixed)):
            raise ValueError(f"Invalid mounting hole: {ref}")
        name = "MountingHole_" + {3.2: "M3", 2.7: "M2.5"}.get(d, f"{d:g}mm")
        p = Position(Part(ref, name, name, _hole(d), keepout=radius), x, y, 0)
        if any(_overlap(p.bounds, other.bounds) for other in fixed):
            raise PlacementError("hole_conflict", f"Overlapping mounting hole: {ref}")
        fixed.append(p)
    return fixed


def _order(parts, rails):
    """Schedule edge anchors first, then each block's large parts and dependants."""
    def priority(p):
        return (p.edge == "interior", -p.rx*p.ry, p.block, p.ref)

    anchors = sorted((p for p in parts if p.package.connector or not p.ref.startswith(("C", "R"))),
                     key=priority)
    children = {p.ref: [] for p in anchors}
    rest = []
    for part in sorted(parts, key=priority):
        if part.ref in children:
            continue
        candidates = []
        cap = part.ref.startswith("C")
        for p in anchors:
            shared = set(p.nets.values()).intersection(part.nets.values()) - {"GND"}
            same = bool(p.block) and p.block == part.block
            preferred = p.ref.startswith("U" if cap else ("D", "J", "SW"))
            if shared or same:
                linked = preferred and bool(shared) if cap else bool(shared - rails)
                candidates.append(((linked, same, preferred, len(shared)), p.ref))
        if candidates:
            children[max(candidates)[1]].append(part)
        else:
            rest.append(part)
    order = [(p, None) for p in anchors if p.edge in EDGES]
    for p in anchors:
        if p.edge not in EDGES:
            order.append((p, None))
        order.extend((child, p.ref) for child in children[p.ref])
    return order + [(p, None) for p in rest]


def _find(part, target, placed, w, h, radius):
    """Search a grid induced by obstacle sides and the desired centre.

    For a fixed x, only the nearest free y to the target can win. Jump to
    obstacle boundaries instead of sampling the entire board at fixed pitch.
    """
    tx, ty = target
    edge = part.edge
    boxes = [p.bounds for p in placed]
    best = None
    for rot in ([EDGES[edge]] if edge in EDGES else [0, 90]):
        a, b = (part.ry, part.rx) if rot % 180 else (part.rx, part.ry)
        left, right = a+MARGIN, w-a-MARGIN
        top, bottom = b+MARGIN, h-b-MARGIN
        xs = {left, right, tx, a+radius, w-a-radius}
        for l, _, r, _ in boxes:
            xs.update((l-a-GAP, r+a+GAP))
        if edge in ("left", "right"):
            xs = {left if edge == "left" else right}
        for x in sorted(xs, key=lambda x: (abs(x-tx), x)):
            if best and (x-tx)**2 > best[0][0]+1e-6:
                break
            ys = {top, bottom, ty, b+radius, h-b-radius}
            blockers = []
            for l, t, r, u in boxes:
                if l-a-GAP+1e-6 < x < r+a+GAP-1e-6:
                    blockers.append((t-b-GAP, u+b+GAP))
                    ys.update(blockers[-1])
            if edge in ("top", "bottom"):
                ys = {top if edge == "top" else bottom}
            for y in sorted(ys, key=lambda y: (abs(y-ty), y)):
                score = (round((x-tx)**2 + (y-ty)**2, 6), rot, x, y)
                if best and score >= best[0]:
                    break
                if any(lo+1e-6 < y < hi-1e-6 for lo, hi in blockers):
                    continue
                pos = Position(part, round(x, 6), round(y, 6), rot)
                if _inside(pos.bounds, w, h, radius):
                    best = score, pos
                    break
    return best and best[1]


def _pack(order, fixed, w, h, radius, compact=False):
    placed = {p.part.ref: p for p in fixed}
    blocks = {}
    for p in fixed:
        if not _inside(p.bounds, w, h, radius):
            return None
    # Share each side among its connectors before snapping around fixed holes.
    targets = {}
    for edge in EDGES:
        group = [p for p, _ in order if p.edge == edge]
        length = h if edge in ("left", "right") else w
        slack = (length - 2*MARGIN - sum(2*p.rx for p in group))/max(1, len(group))
        cursor = MARGIN
        for p in group:
            cursor += p.rx + slack/2
            targets[p.ref] = {"left": (0, cursor), "right": (w, cursor),
                              "top": (cursor, 0), "bottom": (cursor, h)}[edge]
            cursor += p.rx + slack/2
    for part, parent in order:
        anchor = placed.get(parent) or blocks.get(part.block)
        if part.edge in EDGES:
            target = targets[part.ref]
        elif compact:
            target = (0, 0)
        else:
            target = (anchor.x, anchor.y) if anchor else (w/2, h/2)
        pos = _find(part, target, placed.values(), w, h, radius)
        if not pos:
            return None
        placed[part.ref] = pos
        if part.block:
            blocks.setdefault(part.block, pos)
    return list(placed.values())


def _layout(spec, netlist):
    if (spec["schema_version"] != "kr_board_spec_v1"
            or spec.get("safety", {}).get("status") == "refused"
            or netlist.get("schema", "kr_netlist_v1") != "kr_netlist_v1"):
        raise ValueError("Unsupported or refused board specification")
    board = spec["board"]
    w, h, r = board["width_mm"], board["height_mm"], board.get("corner_radius_mm", 0)
    thick = board.get("thickness_mm", 1.6)
    if (board["layers"] not in (2, 4) or not all(map(math.isfinite, (w, h, r, thick)))
            or min(w, h) <= 0 or not 0 <= 2*r <= min(w, h) or thick <= .16):
        raise ValueError("Invalid board dimensions or layer count")
    parts, nets = _parts(spec, netlist)
    fixed = _fixed(board, parts)
    rails = {rail["name"] for rail in spec.get("rails", [])}
    rails.update(n["name"] for n in netlist["nets"] if n.get("class") == "Power")
    order = _order(list(parts.values()), rails)
    for p in fixed:
        if not _inside(p.bounds, max(w, 2*p.x), max(h, 2*p.y), r):
            raise PlacementError("hole_conflict", f"Move {p.part.ref} away from the board origin")

    def attempt(width, height):
        for compact in (False, True):
            result = _pack(order, fixed, width, height, r, compact)
            if result is not None:
                return result

    positions = attempt(w, h)
    if positions is None:
        # Test the recommendation with the same legalizer. A lower bound
        # based on area alone misses long headers and congested edges.
        dw, dh = math.ceil(w), math.ceil(h)
        while attempt(dw, dh) is None:
            dw, dh = math.ceil(dw*1.25), math.ceil(dh*1.25)
        # Trim excess on each axis to a reproducible whole-millimetre fit.
        for horizontal in (True, False):
            lo, hi = (math.ceil(w), dw) if horizontal else (math.ceil(h), dh)
            while lo < hi:
                mid = (lo+hi)//2
                candidate = (mid, dh) if horizontal else (dw, mid)
                if attempt(*candidate) is None:
                    lo = mid+1
                else:
                    dw, dh = candidate
                    hi = mid
        raise PlacementError("board_too_small", f"Try at least {dw} x {dh} mm",
                             recommended_width_mm=dw, recommended_height_mm=dh)
    overlaps = sum(_overlap(p.bounds, q.bounds)
                   for i, p in enumerate(positions) for q in positions[:i])
    if overlaps or any(not _inside(p.bounds, w, h, r) for p in positions):
        raise RuntimeError("Illegal placement")
    area = sum(4*p.part.rx*p.part.ry for p in positions)
    rows = [dict(ref=p.part.ref, footprint=p.part.name, block_id=p.part.block, edge=p.part.edge,
                 x=p.x, y=p.y, rot=p.rot, courtyard_mm=list(p.bounds)) for p in positions]
    report = dict(status="ok", bounds_mm=[0, 0, w, h], layers=board["layers"],
                  utilization_pct=round(100*area/(w*h-(4-math.pi)*r*r), 3),
                  placements=rows, edge_placements=[row for row in rows if row["edge"] in EDGES],
                  courtyard_overlaps=overlaps, clearance_mm=GAP)
    return positions, nets, report


def place_components(spec, netlist):
    """Return JSON-ready placements or raise PlacementError with .details."""
    return _layout(spec, netlist)[2]


def _num(value):
    return f"{value:.6f}".rstrip("0").rstrip(".") or "0"


def _xy(x, y):
    return f"{_num(x)} {_num(y)}"


def _quote(s):
    return json.dumps(s, ensure_ascii=False)


def _pad(pad, part, rot, nets, uid):
    kind = "smd"
    layers = '"F.Cu" "F.Mask"' + (' "F.Paste"' if pad.paste else '')
    extra = ""
    if pad.drill:
        kind = "np_thru_hole" if part.hole else "thru_hole"
        layers = '"*.Cu" "*.Mask"'
        drill = "oval " + _xy(*pad.drill) if len(pad.drill) == 2 else _num(pad.drill[0])
        extra = f" (drill {drill})"
    elif not pad.number:
        layers = '"F.Paste"'
    if pad.shape == "roundrect":
        ratio = pad.radius/min(pad.w, pad.h)
        extra += f" (roundrect_rratio {_num(ratio)})"
    net = part.nets.get(pad.number)
    if net:
        extra += f" (net {nets[net]} {_quote(net)})"
    return (f'(pad "{pad.number}" {kind} {pad.shape} (at {_xy(pad.x, pad.y)} {rot}) '
            f'(size {_xy(pad.w, pad.h)}) (layers {layers}){extra} {uid})')


def _footprint(pos, nets, uid):
    p, rot = pos.part, pos.rot
    pkg = p.package

    def ident(key):
        return uid(f"footprint/{p.ref}/{key}")

    def rect(layer, a, b, x=0, y=0):
        width = .05 if layer == "F.CrtYd" else .1
        return (f'(fp_rect (start {_xy(x-a, y-b)}) (end {_xy(x+a, y+b)}) '
                f'(stroke (width {width}) (type solid)) (fill no) (layer "{layer}") {ident(layer)})')

    def label(key, value, y, silk):
        layer = "F.SilkS" if silk else "F.Fab"
        hide = " (hide yes)" if p.hole else ""
        return (f'(property "{key}" {_quote(value)} (at 0 {_num(y)} {rot}) (layer "{layer}")'
                f'{hide} {ident(key)} (effects (font (size 0.8 0.6) (thickness 0.1))))')

    # Embedded, board-local patterns have their own legend and centred origin.
    # Retain the original catalog identifier in the placement manifest.
    name = p.name.split(":")[-1]
    attr = "through_hole" if any(a.drill for a in pkg.pads) else "smd"
    ref_y = -p.sy-.75+p.shift
    value_y = ref_y-p.legend_gap if pkg.connector else p.sy+.75
    lines = [f'(footprint {_quote(name)} (layer "F.Cu") {ident("root")} '
             f'(at {_xy(pos.x, pos.y)} {rot})',
             label("Reference", p.ref, ref_y, not p.hole),
             label("Value", p.value, value_y, not p.hole and .38*len(p.value) < p.rx-.15),
             f'(attr {attr})', rect("F.CrtYd", p.rx, p.ry),
             rect("F.Fab", pkg.w/2, pkg.h/2, pkg.dx, pkg.dy)]
    if not p.hole:
        dot = -p.rx+.28
        lines += [rect("F.SilkS", p.sx, p.sy, y=p.shift),
                  f'(fp_circle (center {_xy(dot, ref_y)}) (end {_xy(dot+.12, ref_y)}) '
                  f'(stroke (width 0.1) (type solid)) (fill yes) (layer "F.SilkS") {ident("dot")})']
    lines.extend(_pad(a, p, rot, nets, ident(i)) for i, a in enumerate(pkg.pads))
    return "\n    ".join(lines) + ")"


def _outline(w, h, r, uid):
    stroke = '(stroke (width 0.05) (type solid))'
    if not r:
        return [f'(gr_rect (start 0 0) (end {_xy(w, h)}) {stroke} (fill no) '
                f'(layer "Edge.Cuts") {uid("outline")})']
    d = r*(1-math.sqrt(.5))
    corners = [((w-r, 0), (w-d, d), (w, r)), ((w, h-r), (w-d, h-d), (w-r, h)),
               ((r, h), (d, h-d), (0, h-r)), ((0, r), (d, d), (r, 0))]
    result = []
    for i, (start, mid, end) in enumerate(corners):
        prev = corners[i-1][2]
        if prev != start:
            result.append(f'(gr_line (start {_xy(*prev)}) (end {_xy(*start)}) '
                          f'{stroke} (layer "Edge.Cuts") {uid(f"line{i}")})')
        result.append(f'(gr_arc (start {_xy(*start)}) (mid {_xy(*mid)}) (end {_xy(*end)}) '
                      f'{stroke} (layer "Edge.Cuts") {uid(f"arc{i}")})')
    return result


def _stack(layers, thickness):
    copper = [(0, "F.Cu"), (2, "B.Cu")]
    if layers == 4:
        copper[1:1] = [(4, "In1.Cu"), (6, "In2.Cu")]
    other = [(1, "F.Mask"), (3, "B.Mask"), (5, "F.SilkS"), (7, "B.SilkS"),
             (13, "F.Paste"), (15, "B.Paste"), (25, "Edge.Cuts"),
             (29, "B.CrtYd"), (31, "F.CrtYd"), (33, "B.Fab"), (35, "F.Fab")]
    table = [f'({i} "{name}" signal)' for i, name in copper]
    table.extend(f'({i} "{name}" user)' for i, name in other)
    stack = ['(layer "F.Mask" (type "Top Solder Mask") (thickness 0.01))']
    dielectric = thickness - .02 - .035*layers
    for i, (_, name) in enumerate(copper):
        if i:
            prepreg = layers == 4 and i != 2
            kind = "prepreg" if prepreg else "core"
            t = dielectric*(.125 if prepreg else .75) if layers == 4 else dielectric
            stack.append(f'(layer "dielectric {i}" (type "{kind}") (thickness {_num(t)}) '
                         '(material "FR4") (epsilon_r 4.5) (loss_tangent 0.02))')
        stack.append(f'(layer "{name}" (type "copper") (thickness 0.035))')
    stack.append('(layer "B.Mask" (type "Bottom Solder Mask") (thickness 0.01))')
    return ["(layers " + " ".join(table) + ")",
            "(setup (stackup\n    " + "\n    ".join(stack) + ") (pad_to_mask_clearance 0))"]


def _pcb(spec, positions, names):
    board = spec["board"]
    w, h = board["width_mm"], board["height_mm"]
    thickness = board.get("thickness_mm", 1.6)
    namespace = uuid.uuid5(uuid.NAMESPACE_URL, "hyperroute/" + spec["project_name"])

    def uid(key):
        return f'(uuid "{uuid.uuid5(namespace, key)}")'

    nets = {name: i for i, name in enumerate(names, 1)}
    lines = ['(kicad_pcb (version 20260206) (generator "HyperRoute")',
             f'(general (thickness {_num(thickness)}))', *_stack(board["layers"], thickness),
             '(net 0 "")']
    lines.extend(f'(net {number} {_quote(name)})' for name, number in nets.items())
    lines.extend(_outline(w, h, board.get("corner_radius_mm", 0), uid))
    lines.extend(_footprint(p, nets, uid) for p in positions)
    if "GND" in nets and board.get("gnd_pour", True):
        layer = "B.Cu" if board["layers"] == 2 else "In1.Cu"
        # A lone through pad has no other contact on the plane. KiCad
        # treats its thermal spokes as terminating on an isolated island
        # once the front trace closes the net. Give that pad a solid join.
        contacts = sum(bool(a.drill) and p.part.nets.get(a.number) == "GND"
                       for p in positions for a in p.part.package.pads)
        mode = "yes " if contacts == 1 else ""
        lines.append(f'(zone (net {nets["GND"]}) (net_name "GND") (layer "{layer}") {uid("GND")} '
                     f'(hatch edge 0.5) (connect_pads {mode}(clearance 0.25)) (min_thickness 0.2) '
                     '(fill yes (thermal_gap 0.3) (thermal_bridge_width 0.35)) '
                     f'(polygon (pts (xy 0 0) (xy {_xy(w, 0)}) (xy {_xy(w, h)}) (xy {_xy(0, h)}))))')
    return "\n  ".join(lines) + "\n)\n"


def _preview(board, positions):
    """Project the same local pad shapes and rotations onto both board faces."""
    w, h = board["width_mm"], board["height_mm"]
    radius = board.get("corner_radius_mm", 0)
    lines = [f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="-2 -6 {2*w+9} {h+8}" '
             'font-family="monospace" text-anchor="middle" fill="#eaf7ed">',
             '<rect x="-2" y="-6" width="100%" height="100%" fill="#101c25"/>']

    def rect(x, y, width, height, color, r=0):
        lines.append(f'<rect x="{_num(x-width/2)}" y="{_num(y-height/2)}" '
                     f'width="{_num(width)}" height="{_num(height)}" rx="{_num(r)}" fill="{color}"/>')

    for back in (False, True):
        title = "Bottom" if back else "Top"
        centre = 1.5*w+5 if back else w/2
        lines.append(f'<text x="{centre}" y="-1.7" font-size="2.5">{title}</text>')
        transform = f"translate({2*w+5} 0) scale(-1 1)" if back else "translate(0 0)"
        lines.append(f'<g id="{title.lower()}" transform="{transform}">')
        rect(w/2, h/2, w, h, "#14544c" if back else "#146450", radius)
        for pos in positions:
            p = pos.part
            pkg = p.package
            lines.append(f'<g transform="translate({_xy(pos.x, pos.y)}) rotate({-pos.rot})">'
                         f'<title>{escape(p.ref)} {escape(p.value)}</title>')
            if not back and not p.hole:
                rect(pkg.dx, pkg.dy, pkg.w, pkg.h, "#1a2731", .15)
                lines.append(f'<text y="{_num(-p.sy-.35+p.shift)}" font-size="1">{p.ref}</text>')
            for pad in pkg.pads:
                if pad.drill or (pad.number and not back):
                    r = min(pad.w, pad.h)/2 if pad.shape in ("circle", "oval") else 0
                    if pad.shape == "roundrect":
                        r = pad.radius
                    rect(pad.x, pad.y, pad.w, pad.h, "#f5c169", r)
                    if pad.drill:
                        rect(pad.x, pad.y, pad.drill[0], pad.drill[-1], "#101c25", min(pad.drill)/2)
            lines.append("</g>")
        lines.append("</g>")
    return "\n".join(lines) + "\n</svg>\n"


def _json(data):
    return json.dumps(data, sort_keys=True, indent=2, allow_nan=False) + "\n"


def build_kicad_pcb(spec, netlist, out_dir):
    """Write the placed project. Keep schematic settings when sharing a project."""
    name = spec["project_name"]
    if not re.fullmatch(r"[a-zA-Z0-9_][a-zA-Z0-9_.-]{0,63}", name) or netlist.get("project_name", name) != name:
        raise ValueError("Invalid or mismatched project name")
    positions, nets, report = _layout(spec, netlist)
    out = Path(out_dir)
    project = out / (name + ".kicad_pro")
    settings = json.loads(project.read_text(encoding="utf-8")) if project.exists() else {}
    settings.setdefault("meta", {"filename": project.name, "version": 1})
    rules = settings.setdefault("board", {}).setdefault("design_settings", {}).setdefault("rules", {})
    rules.setdefault("min_clearance", .2)
    rules.setdefault("min_copper_edge_clearance", .5)
    files = {project.name: _json(settings), name + ".kicad_pcb": _pcb(spec, positions, nets),
             "placement_report.json": _json(report), "preview.svg": _preview(spec["board"], positions)}
    out.mkdir(parents=True, exist_ok=True)
    for filename, content in files.items():
        (out / filename).write_bytes(content.encode("utf-8"))
    return report


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--spec", type=Path, required=True)
    parser.add_argument("--netlist", type=Path, required=True)
    parser.add_argument("--out-dir", type=Path, required=True)
    args = parser.parse_args(argv)
    try:
        report = build_kicad_pcb(json.loads(args.spec.read_text(encoding="utf-8")),
                                 json.loads(args.netlist.read_text(encoding="utf-8")), args.out_dir)
    except PlacementError as exc:
        print(_json(exc.details))
        return 2
    except (ValueError, KeyError, TypeError, OSError) as exc:
        print(_json(dict(status="error", message=str(exc))))
        return 2
    print(_json(report))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
