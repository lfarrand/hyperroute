#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-previous
"""Fit --estimate to recorded PC process seconds. Never run a router."""
import csv
import gzip
import json
import math
from pathlib import Path
from statistics import mean

BENCH = Path(__file__).resolve().parents[1] / "bench"
GRIDS = BENCH / "sweeps/2026-12-19_item123-estimate/grids.csv"
PREVIOUS = ("0033", "0026", "2026-12-18_item82-conflict-repair")
FIT = ("0034", "0027", "2026-12-19_item94-escape-lanes")


def by_board(rows):
    result = {}
    for row in rows:
        name = row["board"]
        if name in result:
            raise ValueError(f"Duplicate board: {name}")
        result[name] = row
    return result


def checked_records(ids):
    """Check the history against the original reports before using its process seconds."""
    sweep = BENCH / "sweeps" / ids[2]
    run = json.loads((sweep / "run.json").read_text(encoding="utf-8"))
    if (run["threads"] != 32 or run["pages"] != "ordinary" or run["extra_router_flags"]
            or run["kicad_cli"] != "10.0.9" or run["pcbnew"] != "10.0.9"):
        raise ValueError(f"Incompatible run settings in {sweep}")
    ledger = by_board(json.loads((sweep / "results.json").read_text(encoding="utf-8")))
    with GRIDS.open(encoding="utf-8", newline="") as stream:
        grids = by_board(csv.DictReader(stream))
    rows = {}
    for suite, number, archive, size in (("pc", ids[0], "demos", 8), ("krt-boards", ids[1], "krt", 21)):
        path, = (BENCH / "history" / suite).glob(number + "_*.json")
        history = json.loads(path.read_text(encoding="utf-8"))
        if history["commit"] != run["commit"] or history["series"] != suite:
            raise ValueError(f"Wrong commit or series in {path}")
        times = by_board(history["routers"]["hyperroute"])
        with gzip.open(sweep / (archive + ".json.gz"), "rt", encoding="utf-8") as stream:
            reports = by_board(json.load(stream))
        if len(times) != size or times.keys() != reports.keys() or rows.keys() & times.keys():
            raise ValueError(f"Unexpected board set in {path}")
        for name, row in times.items():
            raw = reports[name]
            router = raw["router"]
            tiles = router["scratch_tiles"]
            nx, ny, layers = (int(grids[name][key]) for key in ("nx", "ny", "layers"))
            # The router counts on-board tree edges. KiCad can count fewer.
            count = ledger[name]["router_connections"]
            # Exit 2 also records a completed run with unconnected nets.
            if (raw["timed_out"] or router["stopped_early"] or raw["router_exit"] not in (0, 2)
                    or row["seconds"] != round(raw["route_seconds"], 2)
                    or count != router["connections"] or (nx, ny) != (router["grid_nx"], router["grid_ny"])
                    or not tiles["tiles_2d_total"]
                    or tiles["tiles_3d_total"] != layers * tiles["tiles_2d_total"]):
                raise ValueError(f"Incompatible report for {name} in {path}")
            rows[name] = (nx, ny, layers, count, row["seconds"])
    if rows.keys() != ledger.keys() or rows.keys() != grids.keys():
        raise ValueError("Grid data, router ledger and PC boards differ")
    return rows, {name: row["dsn_body_sha256"] for name, row in ledger.items()}


def records(ids):
    """Return the five numeric fields for each board in a single run."""
    return checked_records(ids)[0]


def samples():
    training, hashes = checked_records(FIT)
    previous, replay_hashes = checked_records(PREVIOUS)
    if hashes != replay_hashes or any(row[:-1] != previous[name][:-1] for name, row in training.items()):
        raise ValueError("The two runs have different inputs")
    check_families(hashes)
    return training, previous


def check_families(hashes):
    families = {}
    for name, digest in hashes.items():
        if not digest or families.setdefault(digest, family(name)) != family(name):
            raise ValueError(f"Missing or shared DSN hash across families: {name}")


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


def family_fits(training):
    """Remove all variants of the test board before fitting slopes and residual limits."""
    return {group: fit([row for name, row in training.items() if family(name) != group])
            for group in sorted({family(name) for name in training})}


def misses(rows, model_for):
    outside = []
    for name, row in rows.items():
        lo, hi = interval(model_for(name), row)
        if not lo <= row[-1] <= hi:
            outside.append((name, lo, hi, row[-1]))
    return outside


def report():
    training, previous = samples()
    model = fit(training.values())
    folds = family_fits(training)
    print(f"Fit: pc/{FIT[0]}, krt-boards/{FIT[1]}. Previous: pc/{PREVIOUS[0]}, krt-boards/{PREVIOUS[1]}.")
    print("Connection slope, cell slope, low and high intercepts:", *model)
    for label, model_for in (("Fixed fit", lambda _: model),
                             ("Leave one family out", lambda name: folds[family(name)])):
        for source, rows in (("current", training), ("previous", previous)):
            outside = misses(rows, model_for)
            print(f"{label}, {source}: {len(rows) - len(outside)}/{len(rows)}")
            for name, lo, hi, actual in outside:
                gap = actual - (lo if actual < lo else hi)
                print(f"  {name}: {lo:.2f} to {hi:.2f} s, recorded {actual:.2f} s ({gap:+.2f} s)")


if __name__ == "__main__":
    report()
