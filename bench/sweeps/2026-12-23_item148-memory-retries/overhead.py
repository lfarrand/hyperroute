#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Check the 0.1% overhead limit of plan item 148 in one command. The PC must be free.

An A/B run cannot show 0.1%, because the times of one board change by more than that. Thus:
1. The script measures the added work on the free PC: one phase close, with its memory query, and one
   attempt. It multiplies these times by the counts of each board. The limit applies to the sum of the
   29 boards: added time / router time < 0.1%. The script also gives the share of each board.
2. It alternates the base and the new router (base new, new base, ...) with 8 to 200 pairs on each board
   below 10 s, one pair on each longer board, and only the new router above 100 s. The sessions, counts
   and expansions must agree. A board fails if the 99% interval of the median difference is above
   1% of the base time plus two times the calculated time.

Return codes: 0 pass, 1 fail, 2 error, 3 not valid (other programs used the CPU).
The script builds nothing and uses the DSN files that tools/bench.py left in its output folders.
"""
import argparse
import json
import math
import os
from pathlib import Path
import statistics
import subprocess
import sys
import time

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / "tools"))
import ab_bench  # noqa: E402
import bench  # noqa: E402
import kicad_roundtrip as kr  # noqa: E402

LIMIT = 0.001
FOREIGN_LIMIT = 0.05  # the CPU share of other programs
SAME = ("session_sha256", "connections_routed", "expansions", "searches")


def unit_costs(tests):
    """The largest of three medians for each kind of work, in nanoseconds."""
    runs = []
    for _ in range(3):
        out = subprocess.run([tests, "[.phase-cost]"], capture_output=True, text=True, check=True).stdout
        runs.append(json.loads(next(line for line in out.splitlines() if line.startswith("{"))))
    return {key: max(run[key] for run in runs) for key in runs[0]}


def cpu_busy():
    """The CPU seconds that all programs of this system used since the start."""
    v = [int(x) for x in Path("/proc/stat").read_text().split("\n", 1)[0].split()[1:9]]
    return (sum(v) - v[3] - v[4]) / os.sysconf("SC_CLK_TCK")


def median_interval(values, confidence=0.99):
    """A distribution-free interval of the median, or None if there are too few values."""
    v, n, tail, k = sorted(values), len(values), 0.0, 0
    while k < n // 2:
        tail += math.comb(n, k) / 2 ** n
        if 2 * tail > 1 - confidence:
            break
        k += 1
    return (v[k - 1], v[n - k]) if k else None


def pair_count(seconds, args):
    if args.pairs:
        return args.pairs
    return 1 if seconds > 10 else min(200, max(8, math.ceil(10 / seconds)))


def measure(board, dsn, args, raw):
    rules, options = kr.project_rules(str(board)), ["--threads", args.threads]
    exe, rows, busy, wall = {"base": args.base, "new": args.new}, {"base": [], "new": []}, cpu_busy(), time.monotonic()

    def run(name, number):
        row = ab_bench.run_once(name, exe[name], options, board.stem, str(dsn), rules, str(args.out / "runs"), 0)
        row["round"], phases = number, row.pop("phases", None) or []
        row.pop("work", None)
        row["phase_count"] = len(phases)
        row["attempts"] = sum(int(n) * c for p in phases for n, c in (p.get("connection_attempts") or {}).items())
        raw.write(json.dumps(row) + "\n")
        raw.flush()
        if "error" in row or row["stopped_early"]:
            raise RuntimeError(f"{board.stem} {name}: {row.get('error', 'stopped early')}")
        return row

    first = run("new", 0)  # the warm-up run; it also gives the number of pairs
    long = first["router_seconds"] > 100
    if first["router_seconds"] > 10:
        rows["new"].append(first)
        if not long:
            rows["base"].append(run("base", 1))
    else:
        run("base", 0)
        for i in range(pair_count(first["router_seconds"], args)):
            for name in (("base", "new"), ("new", "base"))[i % 2]:
                rows[name].append(run(name, i + 1))
    wall = time.monotonic() - wall
    own = sum(r["cpu_s"] for v in rows.values() for r in v)
    if first["router_seconds"] <= 10:
        own += first["cpu_s"] * 2  # the two warm-up runs
    foreign = max(0.0, cpu_busy() - busy - own) / (wall * os.cpu_count())
    return rows, foreign


def evaluate(rows, costs):
    seconds = {k: [r["router_seconds"] for r in v] for k, v in rows.items()}
    new, base = rows["new"][0], seconds["base"]
    added = (new["phase_count"] * costs["close_ns"] + new["attempts"] * costs["attempt_ns"]) / 1e9
    time_new = statistics.median(seconds["new"])
    diff = [n - b for b, n in zip(base, seconds["new"])]
    interval = median_interval(diff)
    allowed = 0.01 * statistics.median(base) + 2 * added if base else None
    return {"pairs": len(diff), "phases": new["phase_count"], "attempts": new["attempts"], "added_seconds": added,
            "router_seconds": time_new, "share": added / time_new,
            "base_seconds": statistics.median(base) if base else None,
            "difference": statistics.median(diff) if diff else None, "difference_interval": interval,
            "unexplained_loss": bool(interval and interval[0] > allowed),
            "same": all(r[k] == new[k] for v in rows.values() for r in v for k in SAME)}


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--base", required=True, help="hyperroute built from main")
    ap.add_argument("--new", required=True, help="hyperroute built from the branch")
    ap.add_argument("--tests", required=True, help="kr_tests built from the branch")
    ap.add_argument("--dsn", action="append", required=True, help="output folder of tools/bench.py")
    ap.add_argument("--out", required=True, type=Path, help="new output folder")
    ap.add_argument("--threads", default="16")
    ap.add_argument("--pairs", type=int, help="a fixed number of pairs, for a trial")
    ap.add_argument("--only", nargs="+", metavar="BOARD", help="only these boards, for a trial")
    ap.add_argument("--screen", action="store_true", help="the PC is in use: the result is not a verdict")
    args = ap.parse_args()
    boards = [Path(p) for p in [*bench.demo_boards(), *(p for p, _ in bench.corpus_boards(str(ROOT / "bench/corpus/krt"))[1])]]
    if args.only:
        boards = [b for b in boards if b.stem in args.only]
    dsn = {b: next(p for d in args.dsn for p in [Path(d) / (b.stem + ".dsn")] if p.exists()) for b in boards}
    args.out.mkdir(parents=True)
    start, costs, result = time.monotonic(), unit_costs(args.tests), {}
    print("Times of one call (ns):", costs, flush=True)
    print("| board | pairs | phases | attempts | added (ms) | router (s) | share | new - base (ms) | 99% interval (ms) | same | other CPU |")
    print("|---|---:|---:|---:|---:|---:|---:|---:|---:|---|---:|")
    with open(args.out / "raw.jsonl", "w", encoding="utf-8") as raw:
        raw.write(json.dumps({"unit_costs_ns": costs}) + "\n")
        for board in boards:
            rows, foreign = measure(board, dsn[board], args, raw)
            r = result[board.stem] = {**evaluate(rows, costs), "foreign_cpu": foreign}
            ms = lambda x: "-" if x is None else f"{x * 1e3:.3f}"  # noqa: E731
            span = " to ".join(ms(x) for x in r["difference_interval"]) if r["difference_interval"] else "-"
            print(f"| {board.stem} | {r['pairs']} | {r['phases']} | {r['attempts']} | {ms(r['added_seconds'])} | "
                  f"{r['router_seconds']:.3f} | {r['share']:.4%} | {ms(r['difference'])} | {span} | "
                  f"{'yes' if r['same'] else 'NO'} | {foreign:.1%} |", flush=True)
    added, router = (sum(r[k] for r in result.values()) for k in ("added_seconds", "router_seconds"))
    different = [b for b, r in result.items() if not r["same"]]
    loss = [b for b, r in result.items() if r["unexplained_loss"]]
    busy = [b for b, r in result.items() if r["foreign_cpu"] > FOREIGN_LIMIT]
    over = [b for b, r in result.items() if r["share"] >= LIMIT]
    ok = added / router < LIMIT and not different and not loss
    code = 0 if ok else 1
    if busy and not args.screen and not different:
        code = 3
    verdict = {0: "pass", 1: "fail", 3: "not valid: other programs used the CPU"}[code]
    summary = {"limit": LIMIT, "unit_costs_ns": costs, "threads": args.threads, "added_seconds": added,
               "router_seconds": router, "share": added / router, "boards_above_limit": over, "different": different,
               "unexplained_loss": loss, "busy": busy, "screen": args.screen, "verdict": verdict, "return_code": code,
               "elapsed_seconds": time.monotonic() - start, "boards": result}
    (args.out / "summary.json").write_text(json.dumps(summary, indent=2) + "\n", encoding="utf-8")
    print(f"\nTotal of {len(result)} boards: {added * 1e3:.3f} ms added in {router:.3f} s = {added / router:.5%} (limit {LIMIT:.1%})")
    for name, value in (("Boards above the limit (information only)", over), ("Different sessions or counts", different),
                        ("Loss that the added work does not explain", loss), ("Boards with other CPU use above 5%", busy)):
        print(f"{name}: {', '.join(value) or 'none'}")
    print(f"Elapsed: {summary['elapsed_seconds']:.0f} s\nVerdict: {'TRIAL, no verdict; it would be: ' if args.screen else ''}{verdict}")
    return code


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (OSError, RuntimeError, ValueError, StopIteration, subprocess.CalledProcessError) as error:
        print(f"ERROR: {error!r}", file=sys.stderr)
        sys.exit(2)
