#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Measure tiled video with two all-core routes and one serial route per size."""
import argparse
from collections import defaultdict
import hashlib
import json
import math
import os
from pathlib import Path
import platform
import re
from statistics import linear_regression, mean, median
import subprocess
import sys

import kicad_roundtrip as kr
import tiled_video

SCALES = (1, 2, 4, 8, 16, 32)
METRICS = ("seconds", "expansions", "searches", "coarse_expansions")
LABEL = ("ub-4 Linux — deterministic scaling, expansion, peak RSS memory, SHA-256 determinism, "
         "and phase-growth exponent record (descriptive Linux times only; "
         "exclusive StudyPC wall-clock timing to follow)")


def sha256(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def prepare(video, work):
    """Run the pinned tiler, extending its serpentine layout for this study only."""
    boards = work / "boards"
    original = tiled_video.LAYOUTS
    try:
        tiled_video.LAYOUTS = {**original, 32: (4, 8)}
        tiled_video.generate(video, boards)
    finally:
        tiled_video.LAYOUTS = original

    rows = []
    for scale in SCALES:
        name = "video" if scale == 1 else f"video-{scale}x"
        board = (video if scale == 1 else boards / name) / (name + ".kicad_pcb")
        # Release pcbnew's board allocations before measuring the router.
        kr.run_hidden([sys.executable, kr.__file__, "prepare", str(board), str(work)],
                      env=dict(os.environ, KR_NO_SWIG="0"), check=True)
        dsn = work / (name + ".dsn")
        with dsn.open("rb") as source:
            version = re.search(rb'\(host_version "(10\.0\.9(?:-[^"]+)?)"\)', source.read(4096))
            if not version:
                raise ValueError(f"{name} needs KiCad 10.0.9 with pcbnew")
        rows.append(dict(scale=scale, dsn=dsn.name, dsn_sha256=kr.canonical_dsn_sha256(dsn),
                         kicad=version[1].decode(), rules=kr.project_rules(str(board)), runs=[]))
    return rows


def power_law(points):
    """OLS in log space. A missing/zero measurement contributes no log observation."""
    logs = [(math.log(x), math.log(y)) for x, y in points if x > 0 and y > 0]
    if len(logs) < 2:
        return None
    x, y = zip(*logs)
    alpha, intercept = linear_regression(x, y)
    centre = mean(y)
    total = sum((v - centre) ** 2 for v in y)
    residual = sum((v - intercept - alpha * u) ** 2 for u, v in logs)
    return dict(n=len(x), alpha=alpha, C=math.exp(intercept),
                r2=1 - residual / total if total else None)


def phase_totals(run):
    """Count each negotiation pass once, keeping pass profiles in the record."""
    totals = defaultdict(lambda: dict.fromkeys(METRICS, 0))
    for phase in run["phases"]:
        name = re.sub(r"^negotiate [0-9]+$", "negotiate", phase["phase"])
        for metric in METRICS:
            totals[name][metric] += phase[metric]
    return totals


def growth(rows, threads):
    """Use one median per size and thread count so repeats carry equal weight."""
    series = defaultdict(list)
    phases = defaultdict(lambda: defaultdict(list))
    scales = []
    for row in rows:
        runs = [r for r in row["runs"] if r["threads"] == threads]
        if not runs:
            continue
        scales.append(row["scale"])
        n = row["connections"]
        for key in ("seconds", "peak_rss_mib", "expansions"):
            series[key].append((n, median(r[key] for r in runs)))
        totals = [phase_totals(run) for run in runs]
        for name in sorted(set().union(*totals)):
            for key in METRICS:
                phases[name][key].append((n, median(t[name][key] for t in totals)))

    fits = {name: {k: power_law(v) for k, v in metrics.items()}
            for name, metrics in phases.items()}
    # Compare phases over the same span. A late, optional phase may have only two points.
    fastest = {}
    for key in METRICS:
        candidates = {name: f[key]["alpha"] for name, f in fits.items()
                      if f[key] and f[key]["n"] == len(scales)}
        fastest[key] = max(candidates, key=candidates.get, default=None)
    return dict(scales=scales, totals={k: power_law(v) for k, v in series.items()},
                phases=fits, fastest=fastest)


def check_runs(runs, threads):
    """Validate each completed prefix. Missing runs cannot count as passes."""
    if threads <= 1 or [r["threads"] for r in runs] != [threads, threads, 1][:len(runs)]:
        raise ValueError("expected two all-core runs followed by one serial run")
    for run in runs:
        if not re.fullmatch("[0-9a-f]{64}", run["ses_sha256"]):
            raise ValueError("invalid session SHA-256")
        for key in ("ses_sha256", "expansions", "searches", "routed", "open", "vias", "commit"):
            if run[key] != runs[0][key]:
                comparison = "1t != Nt" if run["threads"] == 1 else "repeat"
                raise ValueError(f"{comparison} mismatch in {key}")
    return dict(repeat=True if len(runs) >= 2 else None,
                parity=True if len(runs) == 3 else None)


def command(router, work, row, threads):
    return [str(router), "--input", str(work / row["dsn"]), "--threads", str(threads), *row["rules"]]


def dimensions(router, work, row, threads):
    """Check the actual stripped DSN even for scales beyond the last measured route."""
    report = work / f'{row["scale"]}x.estimate.json'
    kr.run_hidden(command(router, work, row, threads) + ["--estimate", "--report", str(report)],
                  check=True, capture_output=True)
    data = json.loads(report.read_bytes())
    if data["connections"] != 1458 * row["scale"]:
        raise ValueError(f'unexpected connection count for {row["dsn"]}')
    row.update({k: data[k] for k in ("connections", "grid_um", "cells")})


def measure(cmd, folder):
    """Measure a fresh child. A running RUSAGE_CHILDREN maximum would mix sizes."""
    with (folder / "router.log").open("wb") as log:
        if sys.platform == "win32":
            from local_circuit_runtime import _peak
            with kr.windows_job_process(cmd, stdout=log, stderr=subprocess.STDOUT) as (proc, _):
                code = proc.wait()
                peak = _peak(proc)
        else:
            rss = folder / "peak-kib"
            code = subprocess.run(["/usr/bin/time", "-q", "-f", "%M", "-o", str(rss), *cmd],
                                  stdout=log, stderr=subprocess.STDOUT).returncode
            peak = int(rss.read_text()) * 1024
    if code not in (0, 2):  # Exit 2 is a completed route with open connections.
        raise subprocess.CalledProcessError(code, cmd)
    return peak


def phase_profile(phase):
    """Retain every phase counter. Sum per-net via traces by mode and outcome."""
    if "via_attempts" not in phase:
        return phase
    profile = phase.copy()
    groups = defaultdict(lambda: defaultdict(int))
    for attempt in profile.pop("via_attempts"):
        group = groups[attempt["mode"], attempt["outcome"]]
        group["attempts"] += 1
        for key in ("old_vias", "new_vias", "expansions", "coarse_expansions", "searches"):
            group[key] += attempt[key]
    profile["via_attempt_totals"] = [
        dict(mode=mode, outcome=outcome, **totals)
        for (mode, outcome), totals in sorted(groups.items())
    ]
    return profile


def route(router, work, row, threads):
    folder = work / f'{row["scale"]}x-run{len(row["runs"]) + 1}'
    folder.mkdir()
    ses = folder / "video.ses"
    report = folder / "route.json"
    cmd = command(router, work, row, threads)
    peak = measure(cmd + ["--output", str(ses), "--report", str(report)], folder)
    data = json.loads(report.read_bytes())
    if (data["stopped_early"] or data["connections"] != row["connections"]
            or data["verifier_violations"] != [] or not ses.stat().st_size):
        raise ValueError(f"incomplete or invalid route in {folder}")
    phases = data["phases"]
    if not phases or peak <= 0 or not 1 <= data["workers"] <= threads:
        raise ValueError(f"invalid profile in {folder}")
    # Include transient allocation peaks sampled by the router itself.
    peak = max(peak, max(p["memory"]["peak_working_set_bytes"] for p in phases))
    routed = data["connections_routed"]
    return dict(threads=threads, workers=data["workers"], commit=data["commit"],
                ses_sha256=sha256(ses), searches=data["searches"],
                routed=routed, open=data["connections"] - routed, vias=data["copper_audit"]["vias"],
                expansions=data["expansions"], seconds=data["seconds"], peak_rss_mib=peak / 2**20,
                phases=[phase_profile(p) for p in phases])


def save(output, record):
    tmp = output.with_suffix(".tmp")
    tmp.write_bytes((json.dumps(record, ensure_ascii=False, allow_nan=False, indent=2) + "\n").encode())
    tmp.replace(output)


def sweep(router, work, rows, threads, output, label):
    """Checkpoint after each verified run. Never report a missing comparison as equal."""
    if threads < 2:
        raise ValueError("the all-core arm needs at least two threads")
    record = dict(label=label, platform=platform.platform(), threads=threads,
                  router_sha256=sha256(router), rows=rows)
    for row in rows:
        dimensions(router, work, row, threads)
        row["checks"] = check_runs([], threads)
    save(output, record)
    for row in rows:
        for count in (threads, threads, 1):
            print(f'{row["scale"]}x, {count} threads, run {len(row["runs"]) + 1}', flush=True)
            row["runs"].append(route(router, work, row, count))
            row["checks"] = check_runs(row["runs"], threads)
            record["fits"] = {str(t): growth(rows, t) for t in (threads, 1)}
            save(output, record)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--router", type=Path, required=True)
    parser.add_argument("--video", type=Path, required=True, help="installed demo directory")
    parser.add_argument("--work", type=Path, required=True, help="new folder outside the repository")
    parser.add_argument("--threads", type=int, default=os.cpu_count(), help="all-core thread count")
    parser.add_argument("--label", default="Descriptive scaling only, no speed claim")
    args = parser.parse_args(argv)
    args.work.mkdir(parents=True)
    sweep(args.router, args.work, prepare(args.video, args.work), args.threads,
          args.work / "results.json", args.label)


if __name__ == "__main__":
    main()
