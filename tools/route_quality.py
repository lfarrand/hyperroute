# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Saved-board equivalent of src/route_quality.cpp. Lengths here are in mm."""

from collections import Counter, defaultdict, namedtuple
import math
import re


# A straight span has no separate reverse tangent or arc integral.
_Span = namedtuple("_Span", "layer a b unit length width reverse vertical")


def _dot(a, b):
    return a[0] * b[0] + a[1] * b[1]


def _cross(a, b):
    return a[0] * b[1] - a[1] * b[0]


def _diff(a, b):
    return a[0] - b[0], a[1] - b[1]


def _segments(net, arc_geom):
    for t in net["tracks"]:
        # Use the same positive Y axis as DSN. A reflection changes the side of a bus.
        a, b = (t["x1"], -t["y1"]), (t["x2"], -t["y2"])
        mid = t.get("mid")
        arc = arc_geom(*a, mid[0], -mid[1], *b) if mid is not None else None
        if arc:
            _, _, radius, start, sweep = arc
            end = start + sweep
            sign = 1 if sweep > 0 else -1
            u = -sign * math.sin(start), sign * math.cos(start)
            v = sign * math.sin(end), -sign * math.cos(end)
            # Mean squared vertical component of the tangent along the circle.
            vertical = .5 + (math.sin(2 * end) - math.sin(2 * start)) / (4 * sweep)
            yield _Span(t["layer"], a, b, u, radius * abs(sweep), t["width"], v, vertical)
        else:
            x, y = _diff(b, a)
            length = math.hypot(x, y)
            if length:
                yield _Span(t["layer"], a, b, (x / length, y / length), length, t["width"], None, None)


def _coverage(segment, other, side):
    layer, a, _, unit, length, width, _, _ = segment
    spans = []
    for layer2, c, d, direction, _, width2, _, _ in other:
        if layer != layer2 or abs(_cross(unit, direction)) > 1e-6:
            continue
        gap = _cross(unit, _diff(c, a))
        if abs(gap) > 2 * (width + width2) + 1e-9 or (side and gap * side <= 0):
            continue
        x, y = _dot(unit, _diff(c, a)), _dot(unit, _diff(d, a))
        lo, hi = max(0, min(x, y)), min(length, max(x, y))
        if lo < hi:
            spans.append((lo, hi))
    total = end = 0
    for lo, hi in sorted(spans):
        total += max(0, hi - max(lo, end))
        end = max(end, hi)
    return min(total, length)


def _mates(name):
    if name.endswith("_P"):
        yield name[:-1] + "N", False
    if name.endswith("+"):
        yield name[:-1] + "-", False
    match = re.search(r"(?<![0-9])([0-9]{1,9})(\]?)\Z", name)
    if match and match.start():
        prefix = name[:match.start()]
        digits, bracket = match.groups()
        if not bracket or prefix.endswith("["):
            yield prefix + str(int(digits) + 1).zfill(len(digits)) + bracket, True


class _Counts:
    def __init__(self):
        self.connections = self.segments = self.bends = self.right = self.acute = self.jogs = 0
        self.length = self.wrong = self.bus_length = self.ordered = self.pair_length = self.uncoupled = 0
        self.bins = [0] * 4
        self.two_pad = Counter()

    def measure(self, lines, connections, vias, two_pad, layers):
        self.connections += connections
        if connections:
            self.bins[0 if not vias else 1 if vias <= connections else 2 if vias <= 2 * connections else 3] += connections
            if two_pad and connections == 1:
                self.two_pad[str(vias)] += 1
        joints = defaultdict(list)
        for layer, a, b, unit, length, _, reverse, vertical in lines:
            self.segments += 1
            self.length += length
            if layer in layers:
                if vertical is None:
                    self.wrong += length * unit[1 - layers[layer] % 2] ** 2
                else:
                    self.wrong += length * (1 - vertical if layers[layer] % 2 else vertical)
            else:
                self.wrong = math.nan
            joints[layer, a].append(unit)
            joints[layer, b].append(reverse or (-unit[0], -unit[1]))
        sin5, cos5 = math.sin(math.radians(5)), math.cos(math.radians(5))
        for arms in joints.values():
            if len(arms) == 2:
                d = _dot(*arms)
                self.bends += d > -cos5
                self.right += abs(d) <= sin5
                self.acute += d > sin5
        for layer, a, b, unit, length, width, reverse, _ in lines:
            p, q = joints[layer, a], joints[layer, b]
            if reverse or length > 2 * width + 1e-9 or len(p) != 2 or len(q) != 2:
                continue
            u = p[1] if p[0] == unit else p[0]
            v = q[1] if q[0] == (-unit[0], -unit[1]) else q[0]
            if _dot(u, v) <= -cos5 and abs(_dot(u, unit)) < cos5 and abs(_dot(v, unit)) < cos5:
                self.jogs += 1

    def neighbors(self, leg, other, bus):
        # A chord can hide a large arc detour. Do not infer parallel coverage on curves.
        if any(s.reverse for spans in (leg, other) for s in spans):
            if bus:
                self.ordered = math.nan
            else:
                self.uncoupled = math.nan
            return
        left = right = 0
        for s in leg:
            if bus:
                x, y = s.unit
                axis = x if abs(x) >= abs(y) else y
                sign = -1 if axis < 0 else 1
                self.bus_length += s.length
                left += _coverage(s, other, sign)
                right += _coverage(s, other, -sign)
            else:
                self.pair_length += s.length
                self.uncoupled += s.length - _coverage(s, other, 0)
        self.ordered += max(left, right)

    def report(self):
        return {"connections": self.connections, "segments": self.segments, "bends": self.bends,
                "right_angle_corners": self.right, "acute_corners": self.acute, "jogs": self.jogs,
                "bends_per_connection": self.bends / self.connections if self.connections else None,
                "segments_per_connection": self.segments / self.connections if self.connections else None,
                "wrong_way_share": self.wrong / self.length if self.length and math.isfinite(self.wrong) else None,
                "vias_per_connection": self.bins, "two_pad_vias": dict(self.two_pad),
                "bus_coherence": self.ordered / self.bus_length if self.bus_length and math.isfinite(self.ordered) else None,
                "pair_uncoupled_mm": self.uncoupled if self.pair_length and math.isfinite(self.uncoupled) else None}


def measure(board, islands, arc_geom):
    layers = {name: i for i, name in enumerate(board.get("layers", []))}
    total, classes = _Counts(), defaultdict(_Counts)
    lines, scopes = {}, {}
    for name, net in board["nets"].items():
        lines[name] = list(_segments(net, arc_geom))
        scopes[name] = [total]
        if net.get("class_name"):
            scopes[name].append(classes[net["class_name"]])
        routed = len(net["pads"]) - len(islands(net))
        for scope in scopes[name]:
            scope.measure(lines[name], routed, len(net["vias"]), len(net["pads"]) == 2, layers)
    for name in sorted(lines):
        for mate, bus in _mates(name):
            if mate in lines:
                for a, b in ((name, mate), (mate, name)):
                    for scope in scopes[a]:
                        scope.neighbors(lines[a], lines[b], bus)
    return {"board": total.report(), "classes": {key: counts.report() for key, counts in sorted(classes.items())}}


def table(rows):
    """Render one row per source and scope. No historical measurements means no table."""
    out = []
    for label, block in rows:
        if not block:
            continue
        for scope, q in [("board", block.get("board", {})), *block.get("classes", {}).items()]:
            def show(key):
                value = q.get(key)
                if value is None:
                    return "n/a"
                return f"{value:.5g}" if isinstance(value, float) else str(value)

            cells = [show(key) for key in ("connections", "bends_per_connection", "right_angle_corners",
                                            "acute_corners", "segments_per_connection", "jogs", "wrong_way_share",
                                            "vias_per_connection", "bus_coherence", "pair_uncoupled_mm")]
            out.append("| " + " | ".join([label.replace("|", r"\|"), scope.replace("|", r"\|"), *cells]) + " |")
    if not out:
        return []
    return ["Route quality. The via bins count connections with a net mean of 0, (0, 1], (1, 2] and above 2.",
            "", "| source | scope | connections | bends/conn | 90° | acute | segments/conn | jogs | wrong-way share "
            "| via bins | bus coherence | pair uncoupled (mm) |", "|" + "---|" * 12, *out, ""]
