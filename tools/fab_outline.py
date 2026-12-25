# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Check Gerber profile centre lines in the plot frame (um, Y up).

Each draw has start and end X,Y. An arc also has centre X,Y and direction
(+1 counterclockwise, -1 clockwise). A full circle has equal endpoints.
"""
from __future__ import annotations

import cmath
from collections import defaultdict, deque
from dataclasses import dataclass
import math

from kicad_noswig import SExpr, _arc_center, kicad_rotate, outline_shape, plain_node

TOL_UM = 1.0
EPS = 1e-7  # Numeric error in um. Never use this to join endpoints.


def cross(a: complex, b: complex) -> float:
    return (a.conjugate() * b).imag


def board_draws(root: SExpr) -> list[list[float]]:
    """Use the drill origin selected by plot_board_fab_outputs."""
    setup = root.find("setup")
    origin = setup.find("aux_axis_origin") if setup else None
    ox, oy = (origin.num(1), origin.num(2)) if origin else (0, 0)
    draws = []
    for owner in [root, *root.find_all("footprint")]:
        at = owner.find("at")
        x, y, angle = (at.num(1), at.num(2), at.num(3)) if at else (0, 0, 0)

        def plot(p):
            dx, dy = kicad_rotate(*p, angle)
            return [round((x + dx - ox) * 1000, 3), round((oy - y - dy) * 1000, 3)]

        for item in owner.items:
            if not item.head.startswith(("gr_", "fp_")):
                continue
            shape = outline_shape(plain_node(item))
            if shape is None:
                continue
            kind, parts = shape
            if kind == "unsupported":
                raise ValueError(f"cannot check {item.head} on Edge.Cuts")
            for name, *points in parts:
                a, b = plot(points[0]), plot(points[-1])
                if name == "line":
                    draws.append(a + b)
                elif name == "circle":
                    draws.append(b + b + a + [1])
                elif name == "arc":
                    mid = plot(points[1])
                    nm = [tuple(round(v * 1000) for v in p) for p in (a, mid, b)]
                    center = [v / 1000 for v in _arc_center(*nm)]
                    turn = cross(complex(*mid) - complex(*a), complex(*b) - complex(*a))
                    draws.append(a + b + center + [1 if turn > 0 else -1])
                else:
                    raise ValueError(f"cannot check {name} on Edge.Cuts")
    return draws


@dataclass(frozen=True)
class Edge:
    a: complex
    b: complex
    center: complex | None = None  # Store arcs counterclockwise.

    @classmethod
    def read(cls, row):
        a, b = complex(*row[:2]), complex(*row[2:4])
        if len(row) == 4:
            return cls(a, b)
        center = complex(*row[4:6])
        return cls(a, b, center) if row[6] == 1 else cls(b, a, center)

    @property
    def sweep(self):
        return math.tau if self.a == self.b else cmath.phase((self.b - self.center) / (self.a - self.center)) % math.tau

    def point(self, t):
        if self.center is None:
            return self.a + t * (self.b - self.a)
        return self.center + (self.a - self.center) * cmath.exp(1j * t * self.sweep)

    def parameter(self, p):
        if abs(p - self.a) < EPS:
            return 0.
        if abs(p - self.b) < EPS:
            return 1.
        if self.center is None:
            return ((p - self.a) / (self.b - self.a)).real
        return (cmath.phase((p - self.center) / (self.a - self.center)) % math.tau) / self.sweep

    def distance(self, p):
        if 0 <= self.parameter(p) <= 1:
            if self.center is not None:
                return abs(abs(p - self.center) - abs(self.a - self.center))
            return abs(cross(p - self.a, self.b - self.a)) / abs(self.b - self.a)
        return min(abs(p - self.a), abs(p - self.b))

    def bounds(self):
        if self.center is None:
            return (min(self.a.real, self.b.real), min(self.a.imag, self.b.imag),
                    max(self.a.real, self.b.real), max(self.a.imag, self.b.imag))
        r = max(abs(self.a - self.center), abs(self.b - self.center))
        return self.center.real - r, self.center.imag - r, self.center.real + r, self.center.imag + r

    def borders(self):
        """Infinite lines or circles that bound the 1 um band around this edge."""
        for p in (self.a, self.b):
            yield Edge(p + TOL_UM, p + TOL_UM, p)
        for side in (-TOL_UM, TOL_UM):
            if self.center is None:
                shift = side * 1j * (self.b - self.a) / abs(self.b - self.a)
                yield Edge(self.a + shift, self.b + shift)
            else:
                radius = abs(self.a - self.center) + side
                if radius > 0:
                    p = self.center + radius
                    yield Edge(p, p, self.center)


def intersections(e, f):
    """Intersect the supporting lines or circles. The caller clips the results."""
    if e.center is None and f.center is None:
        u, v = e.b - e.a, f.b - f.a
        det = cross(u, v)
        if det:
            yield e.a + u * (cross(f.a - e.a, v) / det)
        return
    if e.center is None:
        e, f = f, e
    r = abs(e.a - e.center)
    if f.center is None:
        along = (f.b - f.a) / abs(f.b - f.a)
        foot = f.a + along * ((e.center - f.a) / along).real
    else:
        delta = f.center - e.center
        d = abs(delta)
        if not d:
            return
        s = abs(f.a - f.center)
        if d > r + s + EPS or d < abs(r - s) - EPS:
            return
        foot = e.center + delta / d * ((r - s) * (r + s) + d*d) / (2*d)
        along = 1j * delta / d
    h = abs(foot - e.center)
    if h <= r + EPS:
        offset = along * math.sqrt(max(0, (r - h) * (r + h)))
        yield foot + offset
        yield foot - offset


def near(a, b, margin):
    return (a[0] <= b[2] + margin and a[1] <= b[3] + margin
            and b[0] <= a[2] + margin and b[1] <= a[3] + margin)


def uncovered(source, target):
    """Distance can cross the limit only at a border. Test every interval."""
    indexed = [(f.bounds(), f) for f in target]
    for e in source:
        bounds = e.bounds()
        candidates = [f for box, f in indexed if near(bounds, box, TOL_UM + EPS)]
        cuts = {0., 1.}
        for p in (e.a, e.b):
            if all(f.distance(p) > TOL_UM + EPS for f in candidates):
                return p
        for f in candidates:
            for border in f.borders():
                for p in intersections(e, border):
                    t = e.parameter(p)
                    if 0 < t < 1:
                        cuts.add(t)
        cuts = sorted(cuts)
        for a, b in zip(cuts, cuts[1:]):
            p = e.point((a + b) / 2)
            if all(f.distance(p) > TOL_UM + EPS for f in candidates):
                return p
    return None


def inside(p, loop):
    """Count crossings of a ray to the right. Split arcs at their Y extrema."""
    count = 0
    for edge in loop:
        c = edge.center
        if c is None:
            a, b = edge.a, edge.b
            if (a.imag > p.imag) != (b.imag > p.imag):
                count += a.real + (p.imag - a.imag) * (b.real - a.real) / (b.imag - a.imag) > p.real
            continue
        r = abs(edge.a - c)
        limits = [(0., edge.a), (1., edge.b)]
        for pole in (c + 1j*r, c - 1j*r):
            t = edge.parameter(pole)
            if 0 < t < 1:
                limits.append((t, pole))
        limits.sort(key=lambda pair: pair[0])
        for (_, a), (_, b) in zip(limits, limits[1:]):
            if (a.imag > p.imag) != (b.imag > p.imag):
                dx = math.sqrt(max(0, r*r - (p.imag - c.imag)**2))
                count += c.real + (dx if b.imag > a.imag else -dx) > p.real
    return count % 2 == 1


def topology(edges, loops):
    """Put the outer loop first, then its cutouts. Return the first fault and its position."""
    boxes = [edge.bounds() for edge in edges]
    incident = defaultdict(list)
    for i, e in enumerate(edges):
        for p in (e.a, e.b):
            incident[p].append(i)
        if e.center is None:
            if e.a == e.b:
                return "duplicate", e.a
        elif (e.a == e.center or e.b == e.center or not e.sweep
              or abs(abs(e.a - e.center) - abs(e.b - e.center)) > TOL_UM):
            return "mismatch", e.a
        for j in range(i):
            if not near(boxes[i], boxes[j], EPS):
                continue
            f = edges[j]
            if e == f or (e.center is None and f == Edge(e.b, e.a)):
                return "duplicate", e.a
            common = {e.a, e.b} & {f.a, f.b}
            # Coincident supports and T junctions have no isolated crossing.
            for u, v in ((e, f), (f, e)):
                for p in (u.a, u.b, u.point(.5)):
                    if p not in common and v.distance(p) < EPS:
                        if u.center == v.center and (u.center is not None or
                                                     abs(cross(u.b - u.a, v.b - v.a)) < EPS):
                            return "duplicate", p
                        return "crossing", p
            for p in intersections(e, f):
                if any(abs(p - q) < EPS for q in common):
                    continue
                if e.distance(p) < EPS and f.distance(p) < EPS:
                    return "crossing", p

    for p, ids in incident.items():
        if len(ids) > 2:
            return "crossing", p
    ends = []
    seen = set()
    for i in range(len(edges)):
        if i in seen:
            continue
        pending, component, loose = [i], [], []
        while pending:
            j = pending.pop()
            if j in seen:
                continue
            seen.add(j)
            e = edges[j]
            component.append(e)
            for p in (e.a, e.b):
                if len(incident[p]) == 1:
                    loose.append(p)
                pending.extend(incident[p])
        if loose:
            ends.extend(loose)
        else:
            loops.append(component)
    if ends:
        if all(any(inside(p, loop) for loop in loops) for p in ends):
            return "open_cutout", ends[0]
        return "gap", ends[-1]
    outer = None
    for index, loop in enumerate(loops):
        p = loop[0].a
        depth = sum(inside(p, other) for other in loops if other is not loop)
        if depth > 1 or (depth == 0 and outer is not None):
            return "containment", p
        if depth == 0:
            outer = index
    if outer is None:
        return "containment", edges[0].a
    loops[0], loops[outer] = loops[outer], loops[0]
    return None


def boundary_difference(a, b):
    """Return a point outside the tolerance band of the other boundary."""
    p = uncovered(a, b)
    return p if p is not None else uncovered(b, a)


def match_cutout(start, candidates, owner):
    """Find a free board cutout, moving earlier matches if necessary."""
    pending = deque([start])
    previous = {start: None}
    while pending:
        i = pending.popleft()
        for j in candidates[i]:
            if j not in owner:
                # Follow the path back to the new plot cutout. Each board
                # cutout on the path gets a different owner.
                owner[j] = i
                while i != start:
                    i, j = previous[i]
                    owner[j] = i
                return True
            if owner[j] not in previous:
                previous[owner[j]] = (i, j)
                pending.append(owner[j])
    return False


def unmatched_cutout(plot, board):
    """Find a distinct board cutout for each plot cutout, in any drawing order."""
    if len(plot) != len(board):
        more = plot if len(plot) > len(board) else board
        return more[-1][0].a

    candidates = []
    owner = {}  # Board index to plot index.
    for i, loop in enumerate(plot):
        candidates.append([j for j, other in enumerate(board)
                           if boundary_difference(loop, other) is None])
        if not match_cutout(i, candidates, owner):
            return loop[0].a
    return None


MESSAGES = {
    "gap": "Close the gap in the outer profile.",
    "duplicate": "Remove the repeated or zero-length edge.",
    "open_cutout": "Close the cutout.",
    "wrong_layer": "Put the outline on one Profile layer. Check the file and job attributes.",
    "crossing": "Remove the crossing or contact between edges.",
    "containment": "Keep one outer loop. Put each cutout directly inside it.",
    "mismatch": "Check the profile against Edge.Cuts and the 1 um limit.",
}


def check(layers, reference=None):
    """Check the plot even when the board is not available."""
    profiles = [layer for layer in layers if layer["role"] == "profile"]
    conflicts = [layer for layer in layers if layer.get("file_function") and
                 (layer["file_function"].split(",")[0].lower() == "profile") != (layer["role"] == "profile")]
    layer = next(iter(conflicts or profiles), {})

    def finding(reason, p):
        return [{"code": "release.outline_" + reason, "file": layer.get("path"),
                 "position_um": [round(p.real, 6), round(p.imag, 6)] if p is not None else None,
                 "message": MESSAGES[reason]}]

    rows = layer.get("profile_draws_um")
    if conflicts or len(profiles) != 1 or not rows:
        pos = layer.get("first_draw_um") or (reference[0][:2] if reference else None)
        return finding("wrong_layer", complex(*pos) if pos else None)
    edges = [Edge.read(row) for row in rows]
    if layer.get("invalid_profile_ink"):
        return finding("mismatch", edges[0].a)
    loops = []
    fault = topology(edges, loops)
    if fault:
        return finding(*fault)
    if reference is not None:
        expected = [Edge.read(row) for row in reference]
        if not expected:
            return finding("mismatch", edges[0].a)
        board_loops = []
        fault = topology(expected, board_loops)
        if fault:
            return finding("mismatch", fault[1])
        p = boundary_difference(loops[0], board_loops[0])
        if p is None:
            p = unmatched_cutout(loops[1:], board_loops[1:])
        if p is not None:
            return finding("mismatch", p)
    return []
