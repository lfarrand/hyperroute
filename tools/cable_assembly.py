#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Draw a local assembly checklist from a cable manifest that passes the cable check."""
import argparse
from collections import defaultdict
import hashlib
from heapq import heappop, heappush
import json
from pathlib import Path
import sys

import cable_check


TEMPLATE = Path(__file__).with_suffix(".html")
BEND = 4
CROSS = 12
PASSES = 3
LOCKED, HORIZONTAL, VERTICAL = 0, 1, 2


def _path(start, end, bounds, reserved, occupied):
    """A* on (cell, arrival axis). Both terminal stubs are horizontal."""
    width, height = bounds
    if start in occupied or end in occupied:
        return []
    initial = (start, HORIZONTAL)
    parent = {initial: None}
    best = {initial: 0}
    queue = [(0, 0, initial)]
    finish = None
    while queue:
        estimate, cost, state = heappop(queue)
        if finish and estimate >= finish[0]:
            break
        if cost != best[state]:
            continue
        point, axis = state
        if point == end:
            total = cost + (BEND if axis != HORIZONTAL else 0)
            if not finish or total < finish[0]:
                finish = total, state
            continue
        x, y = point
        for other, direction in (((x - 1, y), HORIZONTAL), ((x + 1, y), HORIZONTAL),
                                 ((x, y - 1), VERTICAL), ((x, y + 1), VERTICAL)):
            if not (0 <= other[0] < width and 0 <= other[1] < height):
                continue
            if other in reserved and other != end:
                continue
            if point in occupied and direction != axis:
                continue  # Leave a crossing on the same axis.
            if occupied.get(other) in (LOCKED, direction):
                continue  # Only a single straight segment can be crossed.
            new = cost + 1 + BEND * (axis != direction) + CROSS * (other in occupied)
            candidate = other, direction
            if candidate not in best or new < best[candidate]:
                best[candidate] = new
                parent[candidate] = state
                distance = abs(end[0] - other[0]) + abs(end[1] - other[1])
                heappush(queue, (new + distance, new, candidate))
    if not finish:
        return []
    result = []
    state = finish[1]
    while state:
        result.append(state[0])
        state = parent[state]
    return result[::-1]


def _route(exits, bounds, reserved):
    """Retry failures first. Retain the first layout with the fewest missing wires."""
    order = list(exits)
    best = {}
    for _ in range(PASSES):
        occupied, paths = {}, {}
        for name in order:
            a, b = exits[name]
            path = _path(a[-1], b[-1], bounds, reserved, occupied)
            if not path:
                continue
            for prev, point, nxt in zip(path, path[1:], path[2:]):
                if point in occupied or (prev[0] != nxt[0] and prev[1] != nxt[1]):
                    occupied[point] = LOCKED  # Crossing or corner.
                else:
                    occupied[point] = HORIZONTAL if prev[1] == nxt[1] else VERTICAL
            paths[name] = a[:-1] + path + b[-2::-1]
        if len(paths) > len(best):
            best = paths
        retry = sorted(order, key=lambda name: name in paths)
        if order == retry:
            break
        order = retry
    return best


def _layout(pins, pairs):
    """Place alternate parts on opposite sides. Reserve the entire fan-out of each pin."""
    groups = defaultdict(list)
    for pin in sorted(pins):
        groups[pin.rsplit(".", 1)[0]].append(pin)
    branches = defaultdict(list)
    for name, ends in pairs.items():
        for pin in ends:
            branches[pin].append(name)
    span = 24 + 2 * max(map(len, branches.values()), default=0)
    rows = [1, 1]
    parts, reserved, stubs = [], set(), {}
    for index, (part, names) in enumerate(groups.items()):
        side = index % 2
        x, sign = (span, -1) if side else (0, 1)
        top = rows[side]
        bottom = top + 2 + 3 * len(names)
        rows[side] = bottom + 4
        parts.append(dict(name=part, side=side, top=top, bottom=bottom, pins=names))
        for y in range(top, bottom + 1):
            reserved.add((x, y))
        for i, pin in enumerate(names):
            y = top + 3 + 3 * i
            for j, name in enumerate(branches[pin]):
                stub = [(x + sign * k, y) for k in range(3 + j)]
                stubs[name, pin] = stub
                reserved.update(stub)
    exits = {name: [stubs[name, pin] for pin in ends] for name, ends in pairs.items()}
    paths = _route(exits, (span + 1, max(rows)), reserved)
    # A later wire can extend an earlier pin stub. Never show a dot for a
    # future or failed wire, even if the retry routed it first.
    dots = defaultdict(list)
    for pin, names in branches.items():
        visible = [name for name in names if name in paths]
        for first, later in zip(visible, visible[1:]):
            dots[later].append(stubs[first, pin][-1])
    return parts, span, max(rows), paths, dots


def _digest(values):
    return hashlib.sha256(json.dumps(values, sort_keys=True, allow_nan=False).encode()).hexdigest()


def diagram(report, design, revision, steps=None):
    if report["status"] != "pass" or report["findings"]:
        raise ValueError("Correct the cable faults before assembly. Run cable_check.py for the paths.")
    if not design.strip() or not revision.strip():
        raise ValueError("Give a design name and a revision.")
    pins, wires = report["terminals"], report["wires"]
    if steps is None:
        steps = [[name] for name in sorted(wires)]
    if (not isinstance(steps, list)
            or any(not isinstance(group, list) or not group or
                   any(not isinstance(name, str) for name in group) for group in steps)
            or sorted(name for group in steps for name in group) != sorted(wires)):
        raise ValueError("Give each wire once in a list of nonempty step lists.")
    pairs = {name: [wires[name]["from"], wires[name]["to"]] for group in steps for name in group}
    parts, span, height, paths, dots = _layout(pins, pairs)
    rows = []
    for step, group in enumerate(steps, 1):
        for name in group:
            ends = pairs[name]
            mark = _digest([(pin, pins[pin]) for pin in ends])
            rows.append(dict(name=name, ends=ends, step=step, path=paths.get(name, []),
                             dots=dots[name], mark=mark))
    return dict(design=design, revision=revision, key="cable:" + _digest([design, revision]),
                parts=parts, pins=pins, span=span, height=height, rows=rows, steps=len(steps),
                status="complete" if len(paths) == len(wires) else "incomplete")


def render(data):
    payload = json.dumps(data, sort_keys=True, allow_nan=False).replace("<", r"\u003c")
    return TEMPLATE.read_text(encoding="utf-8").replace("/*DATA*/", payload)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("manifest", type=Path)
    parser.add_argument("--router", default="hyperroute")
    parser.add_argument("--design", required=True)
    parser.add_argument("--revision", required=True)
    parser.add_argument("--steps", type=Path, help="JSON list of wire groups in assembly order")
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args(argv)
    try:
        manifest = json.loads(args.manifest.read_bytes(), object_pairs_hook=cable_check._unique)
        report = cable_check.check(manifest, args.manifest.parent, args.router)
        steps = json.loads(args.steps.read_bytes()) if args.steps else None
        if args.steps and steps is None:
            raise ValueError("Give a list of wire groups.")
        data = diagram(report, args.design, args.revision, steps)
        inputs = (TEMPLATE, args.manifest, args.steps)
        alias = args.out.exists() and (args.out.stat().st_nlink > 1 or
                                       any(args.out.samefile(path) for path in inputs if path))
        if args.out.suffix.lower() != ".html" or args.out.is_symlink() or alias:
            raise ValueError("Use a separate HTML output file.")
        args.out.write_bytes(render(data).encode())
    except (OSError, ValueError, RuntimeError) as exc:
        print(f"cable_assembly: {exc}", file=sys.stderr)
        return 2
    print(data["status"])
    return int(data["status"] == "incomplete")


if __name__ == "__main__":
    sys.exit(main())
