#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Fit --estimate to recorded PC process seconds. Never run a router."""
import csv
import json
import math
from pathlib import Path
from statistics import mean

BENCH = Path(__file__).resolve().parents[1] / "bench"
GRIDS = BENCH / "sweeps/2026-12-19_item123-estimate/grids.csv"
FIT = ("0033", "0026", "2026-12-18_item82-conflict-repair")
REPLAY = ("0034", "0027", "2026-12-19_item94-escape-lanes")


def records(ids):
    """The router counts on-board tree edges. KiCad can count fewer."""
    ledger = json.loads((BENCH / "sweeps" / ids[2] / "results.json").read_text(encoding="utf-8"))
    counts = {r["board"]: r["router_connections"] for r in ledger}
    times = {}
    for suite, number in zip(("pc", "krt-boards"), ids):
        path, = (BENCH / "history" / suite).glob(number + "_*.json")
        for row in json.loads(path.read_text(encoding="utf-8"))["routers"]["hyperroute"]:
            times[row["board"]] = row["seconds"]
    if len(times) != 29 or times.keys() != counts.keys():
        raise ValueError("Expected the same 29 boards in the records and the router ledger")
    with GRIDS.open(encoding="utf-8", newline="") as stream:
        grids = {name: (int(nx), int(ny), int(layers))
                 for name, nx, ny, layers in list(csv.reader(stream))[1:]}
    if grids.keys() != times.keys():
        raise ValueError("Grid data and PC boards differ")
    return {name: (*grids[name], counts[name], times[name]) for name in times}


def factors(row):
    nx, ny, layers, connections, _ = row
    return math.log1p(connections / 32), math.log1p(nx * ny * layers / 1e6)


def fit(rows):
    """Least squares in log seconds. Use nearest-rank 5% and 95% residuals."""
    x, z = zip(*(factors(row) for row in rows))
    y = [math.log(row[-1]) for row in rows]

    def cross(u, v):
        mu, mv = mean(u), mean(v)
        return sum((a - mu) * (b - mv) for a, b in zip(u, v))

    xx, zz, xz = cross(x, x), cross(z, z), cross(x, z)
    xy, zy = cross(x, y), cross(z, y)
    det = xx * zz - xz * xz
    b = (xy * zz - zy * xz) / det
    c = (zy * xx - xy * xz) / det
    residual = sorted(t - b * u - c * v for t, u, v in zip(y, x, z))
    low, high = (residual[math.ceil(p * len(y)) - 1] for p in (0.05, 0.95))
    return tuple(round(v, 8) for v in (b, c, low, high))


def interval(model, row):
    b, c, low, high = model
    x, z = factors(row)
    scale = b * x + c * z
    return math.floor(100 * math.exp(low + scale)) / 100, math.ceil(100 * math.exp(high + scale)) / 100


def family(name):
    return "fb_t2q" if name.startswith("fb_t2q_") else name


def report():
    training = records(FIT)
    model = fit(training.values())
    print("Connection slope, cell slope, low and high intercepts:", *model)
    for label, rows, holdout in (("Fit", training, False),
                                 ("Later records, same boards", records(REPLAY), False),
                                 ("Leave one family out", training, True)):
        misses = []
        for name, row in rows.items():
            current = model
            if holdout:
                current = fit([v for k, v in training.items() if family(k) != family(name)])
            lo, hi = interval(current, row)
            if not lo <= row[-1] <= hi:
                misses.append(name)
        print(f"{label}: {len(rows) - len(misses)}/{len(rows)}. Outside: {', '.join(misses)}")


if __name__ == "__main__":
    report()
