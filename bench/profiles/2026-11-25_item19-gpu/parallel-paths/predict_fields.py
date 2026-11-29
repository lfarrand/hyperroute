# SPDX-License-Identifier: AGPL-3.0-or-later
"""Predict the next group of geometric fields using only previously observed windows."""
import argparse
from collections import OrderedDict
from dataclasses import dataclass
from functools import cached_property, lru_cache
import gzip
import hashlib
import json
from pathlib import Path
import struct

import numpy as np

from batched_screen import first_pass_groups, weighted_groups, sha


@dataclass(frozen=True)
class Layout:
    width: int
    height: int
    layers: int
    goals: tuple

    @cached_property
    def key(self):
        words = (self.width, self.height, self.layers, *self.goals)
        return hashlib.sha256(struct.pack(f"<{len(words)}I", *words)).hexdigest()

    @property
    def shape(self):
        return self.layers, self.height, self.width

    @property
    def cells(self):
        return self.width * self.height * self.layers


def capture_layout(path):
    words = np.fromfile(path, dtype="<u4")
    magic, width, height, layers = map(int, words[:4])
    if magic not in (0x46574431, 0x46574432):
        raise ValueError(f"bad capture {path}")
    weighted = magic == 0x46574432
    count = 9 + 72 + 8 * layers
    start = count + 1 + int(words[count]) * (2 if weighted else 1)
    stride = 4 if weighted else 2
    flags = words[start:start + width * height * layers * stride:stride]
    goals = tuple(map(int, np.flatnonzero(flags & 256)))
    if not goals or len(flags) != width * height * layers:
        raise ValueError(f"unsupported goal layout {path}")
    return Layout(width, height, layers, goals)


@lru_cache(maxsize=48)
def distances(layout):
    covered = np.zeros(layout.shape, dtype=bool)
    covered.flat[list(layout.goals)] = True
    values = np.zeros(layout.shape, dtype=np.uint32)
    depth = 0
    while not covered.all():
        padded = np.pad(covered, ((0, 0), (1, 1), (1, 1)))
        expanded = np.broadcast_to(covered.any(axis=0), layout.shape).copy()
        for dy in range(3):
            for dx in range(3):
                expanded |= padded[:, dy:dy+layout.height, dx:dx+layout.width]
        depth += 1
        values[expanded & ~covered] = depth
        covered = expanded
    return values.ravel()


def extrapolate(previous, latest):
    # Extend one observed change in extent and local goal position. No board
    # origin is assumed. Any alignment must be checked against the actual goals.
    if previous.layers != latest.layers:
        return None
    dw, dh = latest.width - previous.width, latest.height - previous.height
    width, height = latest.width + dw, latest.height + dh
    if max(abs(dw), abs(dh)) > 16 or min(width, height) < 1 or width * height * latest.layers > 32768:
        return None

    def centre(layout):
        xy = [(i % layout.width, i // layout.width % layout.height) for i in layout.goals]
        return np.mean(xy, axis=0)

    dx, dy = map(int, np.rint(centre(latest) - centre(previous)))
    if max(abs(dx), abs(dy)) > 8:
        return None
    goals = []
    for i in latest.goals:
        x = i % latest.width + dx
        y = i // latest.width % latest.height + dy
        layer = i // (latest.width * latest.height)
        if 0 <= x < width and 0 <= y < height:
            goals.append((layer * height + y) * width + x)
    if goals:
        return Layout(width, height, latest.layers, tuple(goals))
    return None


def proposals(history):
    if not history:
        return []
    newest = history[-1]
    results = [("latest", newest)]
    if len(history) > 1:
        previous = history[-2]
        moved = extrapolate(previous, newest)
        if moved:
            results.append(("extrapolate", moved))
        if previous.shape == newest.shape:
            union = tuple(sorted(set(previous.goals).union(newest.goals)))
            results.append(("union", Layout(newest.width, newest.height, newest.layers, union)))
    chosen = {}
    for name, layout in results + [("recent", h) for h in reversed(history)]:
        chosen.setdefault(layout, name)
        if len(chosen) == 4:
            break
    return [(name, layout) for layout, name in chosen.items()]


def run_suite(suite, inputs, reference, sidecar, dump):
    refs = json.loads(reference.read_text())["rows"]
    paths = [inputs / r["file"] for r in refs]
    order, groups = weighted_groups(paths, sidecar) if sidecar else first_pass_groups(paths)
    # The sidecar defines the evaluation boundaries. The predictor sees only
    # history. Members of one concurrent group cannot train one another.
    history, seen, resident = [], {}, OrderedDict()
    records, cursor = [], 0
    for batch, (_, size) in enumerate(groups):
        choices = proposals(history)
        issued = []
        for method, layout in choices:
            fill = layout not in resident
            resident[layout] = None
            resident.move_to_end(layout)
            if len(resident) > 32:
                resident.popitem(last=False)
            issued.append(dict(method=method, key=layout.key, cells=layout.cells, fill=fill))
        # Materialize all proposed fields, including those that will miss.
        guesses = [distances(layout) for _, layout in choices]
        observations = []
        for j in order[cursor:cursor+size]:
            ref, path = refs[j], paths[j]
            if sha(path) != ref["sha256"]:
                raise ValueError(f"capture changed {path}")
            actual = capture_layout(path)
            observations.append(actual)
            matches = []
            for rank, ((_, candidate), field) in enumerate(zip(choices, guesses)):
                if candidate.shape == actual.shape:
                    radius = int(field[list(actual.goals)].max())
                    matches.append((radius, candidate != actual, rank))
            chosen = min(matches, default=None)
            hit = chosen is not None and chosen[0] <= 2
            exact = hit and not chosen[1]
            correct = distances(actual)
            if hit:
                radius, _, rank = chosen
                field = guesses[rank]
                effective = field - np.minimum(field, radius)
                if np.any(effective > correct):
                    raise ValueError("clipped prediction exceeds true open-grid distance")
            else:
                effective = correct
            if dump:
                effective.astype("<u4").tofile(dump / (path.name + ".field"))
            records.append(dict(suite=suite, batch=batch, file=path.name, capture=ref["sha256"],
                                actual=actual.key, dimensions=list(reversed(actual.shape)),
                                goal_count=len(actual.goals), seen=actual in seen, candidates=issued,
                                selected=chosen[2] if hit else None, radius=chosen[0] if hit else None,
                                exact=bool(exact), nearest_radius=chosen[0] if chosen else None,
                                cells=actual.cells, true_distance_sum=int(correct.sum()),
                                effective_distance_sum=int(effective.sum()),
                                effective_sha256=hashlib.sha256(effective.astype("<u4").tobytes()).hexdigest()))
        for layout in observations:
            seen.setdefault(layout, batch)
        history.extend(observations)
        cursor += size
    return records


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("first_pass", type=Path)
    parser.add_argument("congested", type=Path)
    parser.add_argument("out", type=Path)
    parser.add_argument("--dump-fields", type=Path, help="write checked fields for the directional replay")
    args = parser.parse_args()
    if args.dump_fields:
        args.dump_fields.mkdir(exist_ok=True)
    here = Path(__file__).resolve().parent
    rows = run_suite("first_pass", args.first_pass, here / "apple-first-compact.json", None, args.dump_fields)
    rows += run_suite("congested", args.congested, here / "apple-weighted-compact.json",
                      here.parent / "forward-batches/weighted-batches.tsv", args.dump_fields)
    data = "".join(json.dumps(row) + "\n" for row in rows).encode()
    args.out.write_bytes(gzip.compress(data, mtime=0))


if __name__ == "__main__":
    main()
