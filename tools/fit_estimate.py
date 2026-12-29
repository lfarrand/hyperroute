#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Reproduce the original time fit and compare structural memory estimates with process peaks."""
import csv
import json
import math
from pathlib import Path
from statistics import mean

BENCH = Path(__file__).resolve().parents[1] / "bench"
SWEEP = BENCH / "sweeps/2026-12-28_item123-estimate"
RECORDS = ("pc/0038", "krt-boards/0032")
MEMORY_SWEEP = BENCH / "sweeps/2026-12-28_item292-memory-estimate-check"


def memory_point(row):
    """Replay the pre-route model from a C++ storage probe, without reading the outcome."""
    plan = row["storage"]
    workers = plan["workers"]
    layers = row["layers"]
    sites = row["cols"] * row["rows"]
    cells = sites * layers
    density = 1000 * plan["pads"] / sites
    jobs = plan["nets"] / workers
    scratch = plan["scratch_bytes"] / 2**20
    tables = plan["heuristic_bytes"] / 2**20
    base = 16 + 13 + plan["grid_bytes"] / 2**20
    if plan["paged"]:
        fill = min(1, 2.8 * density**1.25)
        full = (16 * cells + 8 * sites) * workers / 2**20
        extra = 0.5 + 0.125 * min(4, math.log2(max(1, jobs / 32)))
        if row["time_limit_s"] > 0:
            extra = min(extra, 65536 * row["time_limit_s"] / sites)
        return base + fill * (scratch + tables + extra * full)
    scale = min(2, 100 / row["grid_um"])
    load = plan["nets"] * min(1, sites / 65536) * min(1, scale)**2.5
    active = min(workers, max(1, math.floor(load + 0.5)))
    extra = (8.5 * max(0, layers - 4) + 35 * max(0, scale - 1)**2 +
             4.5 * min(12, max(0, jobs - 4)) * 2 / layers +
             4 * min(density, 5) * min(1, jobs / 3))
    return base + (scratch + 0.65 * tables) * active / workers + extra * active * cells / 2**20


def peak_ratio(row):
    """Check the point against the unrounded process peak."""
    name = row["board"]
    peak = row["peak_bytes"]
    point = row["estimate_mib"]
    if row["page_mode"] != "ordinary" or type(peak) is not int or peak <= 0 or not math.isfinite(point):
        raise ValueError(f"{name}: invalid page mode, estimate or peak")
    if peak < row["capacities"]["peak_working_set_bytes"]:
        raise ValueError(f"{name}: process peak below phase peak")
    if point * 2**20 < peak:
        raise ValueError(f"{name}: estimate below peak RSS")
    if point * 2**20 > peak * 1.25:
        raise ValueError(f"{name}: estimate exceeds 125% of peak RSS")
    return point * 2**20 / peak


def check_peaks(rows):
    """Check unrounded process peaks. A phase sample cannot replace a process peak."""
    expected = {r["board"] for r in observations()}
    large = json.loads((BENCH / "corpus/large/corpus.json").read_text(encoding="utf-8"))
    limited = {Path(b["file"]).stem for b in large["boards"]}
    expected.update(limited)
    expected.update(f"video-{n}x" for n in (4, 8, 16))
    if len(rows) != len(expected) or {r["board"] for r in rows} != expected:
        raise ValueError("Expected one process peak for each of the 38 boards")
    ratios = {}
    for row in rows:
        name = row["board"]
        if row["time_limit_s"] != (15 if name in limited else 0) or (name not in limited and row["stopped_early"]):
            raise ValueError(f"{name}: wrong time limit or incomplete run")
        ratios[name] = peak_ratio(row)
        if not math.isclose(memory_point(row), row["estimate_mib"], abs_tol=0.0001, rel_tol=0):
            raise ValueError(f"{name}: recorded estimate differs from the storage probe")
    return ratios


def observations():
    with (SWEEP / "inputs.csv").open(encoding="utf-8", newline="") as stream:
        probes = list(csv.DictReader(stream))
    by_name = {r["board"]: r for r in probes}
    rows = []
    for record in RECORDS:
        path, = (BENCH / "history").glob(record + "_*.json")
        data = json.loads(path.read_text(encoding="utf-8"))
        for result in data["routers"]["hyperroute"]:
            name = result["board"]
            probe = by_name.pop(name)
            row = {k: int(v) for k, v in probe.items() if k != "board"}
            peak = max(p["memory"]["peak_working_set_bytes"] for p in result["phases"])
            rows.append(dict(row, board=name, record=record, seconds=result["seconds"],
                             peak_mib=peak / 2**20, cells=row["cols"] * row["rows"] * row["layers"]))
    if by_name or len(rows) != len(probes) or len(rows) != 29:
        raise ValueError("Expected one probe for each of the 29 boards")
    return rows


def factors(row):
    return math.log1p(row["connections"] / 16), math.log1p(row["cells"] / 100000)


def fit(rows, key):
    """Least squares in log space. Discard one residual at each end of the range."""
    x, z = zip(*(factors(row) for row in rows))
    y = [math.log(row[key]) for row in rows]

    def cross(a, b):
        ma, mb = mean(a), mean(b)
        return math.fsum((u - ma) * (v - mb) for u, v in zip(a, b))

    xx, zz, xz = cross(x, x), cross(z, z), cross(x, z)
    xy, zy = cross(x, y), cross(z, y)
    det = xx * zz - xz * xz
    b = (xy * zz - zy * xz) / det
    c = (zy * xx - xy * xz) / det
    a = mean(y) - b * mean(x) - c * mean(z)
    residuals = sorted(t - (a + b * u + c * v) for u, v, t in zip(x, z, y))
    return dict(intercept=round(a, 10), connections=round(b, 10), cells=round(c, 10),
                low=math.floor(residuals[1] * 1000) / 1000,
                high=math.ceil(residuals[-2] * 1000) / 1000)


def predict(row, model):
    x, z = factors(row)
    center = model["intercept"] + model["connections"] * x + model["cells"] * z
    return [round(math.exp(center + d), 6) for d in (model["low"], 0, model["high"])]


def evaluate(rows):
    if len(rows) != 29 or len({r["board"] for r in rows}) != 29:
        raise ValueError("Expected 29 distinct boards")
    models = {k: fit(rows, k) for k in ("seconds", "peak_mib")}
    hits = dict.fromkeys(models, 0)
    results = []
    for row in rows:
        result = row.copy()
        for key, model in models.items():
            low, point, high = predict(row, model)
            hit = low <= row[key] <= high
            hits[key] += hit
            result[key + "_range"] = [low, point, high]
            result[key + "_hit"] = hit
        results.append(result)
    if hits["seconds"] < 26 or not all(0 <= r["estimate_us"] < 1000000 for r in rows):
        raise ValueError("Check the 26/29 time range and the one-second estimator limit")
    domain = {k: [min(r[k] for r in rows), max(r[k] for r in rows)]
              for k in ("cells", "connections", "layers")}
    return dict(records=list(RECORDS), models=models, domain=domain, hits=hits, boards=results)


def report(data):
    lines = [
        "# Item 123. Pre-run estimates on StudyPC, 28 December 2026",
        "",
        "Run `python3 tools/fit_estimate.py` from the repository root to regenerate both files.",
        "The fit and the check use the same 29 boards from pc/0038 and krt-boards/0032.",
        "Both records used ordinary pages and 16 requested threads. The PC was in use.",
        "The ranges describe the saved samples. They do not measure a speed change or guarantee a peak.",
        "",
        "The input table records the C++ estimator on KiCad 10.0.9 exports with tracks and pours",
        "stripped and project rules applied. The last column times the library call in microseconds.",
        "It excludes export, DSN reading, formatting and process startup. See docs/PERFORMANCE.md.",
        "",
        "The fitted log value is a + b log(1 + connections/16) + c log(1 + cells/100000).",
        "Add the log offsets before exponentiation. The limits exclude the most negative and",
        "most positive residual and round outwards to 0.001 log units.",
        "",
        "| Target | a | b | c | Low offset | High offset | Hits |",
        "|---|---:|---:|---:|---:|---:|---:|",
    ]
    for key, model in data["models"].items():
        values = " | ".join(map(str, model.values()))
        lines.append(f"| {key} | {values} | {data['hits'][key]}/29 |")
    lines += [
        "",
        "Each estimate gives low / point / high. An asterisk marks a miss.",
        "Time is process wall time. Memory is the highest recorded phase working set.",
        "",
        "| Board | Grid | Connections | Time (s) | Estimate (s) | Peak (MiB) | Estimate (MiB) | Call (us) |",
        "|---|---|---:|---:|---:|---:|---:|---:|",
    ]
    for row in data["boards"]:
        def display(key):
            mark = "" if row[key + "_hit"] else " *"
            return " / ".join(f"{x:.4g}" for x in row[key + "_range"]) + mark

        lines.append(f"| {row['board']} | {row['cols']} x {row['rows']} x {row['layers']} "
                     f"| {row['connections']} | {row['seconds']} | {display('seconds')} "
                     f"| {row['peak_mib']:.2f} | {display('peak_mib')} | {row['estimate_us']} |")
    return "\n".join(lines) + "\n"


def main(output=SWEEP):
    data = evaluate(observations())
    (output / "results.json").write_text(json.dumps(data, indent=2) + "\n", encoding="utf-8", newline="\n")
    (output / "README.md").write_text(report(data), encoding="utf-8", newline="\n")
    print(data["hits"])
    if output == SWEEP:
        rows = json.loads((MEMORY_SWEEP / "results.json").read_text(encoding="utf-8"))["boards"]
        ratios = check_peaks(rows)
        print(f"Peak RSS ({len(rows)} boards): {min(ratios.values()):.2%} to {max(ratios.values()):.2%}")


if __name__ == "__main__":
    main()
