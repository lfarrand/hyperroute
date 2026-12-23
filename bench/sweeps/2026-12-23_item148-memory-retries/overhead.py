#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Check the 0.1% overhead limit of plan item 148 in one command.

An A/B run cannot resolve 0.1%: the range of a board is larger. Thus the script does two checks.
1. It measures the time of the added work (one memory query, one phase close, one attempt) and
   multiplies it by the counts of each board. Compare the result with the router seconds of that board.
2. It runs tools/ab_bench.py with both routers. Sessions, counts and expansions must agree, and no
   board can have a resolved loss.

Exclusive PC slot, 29 boards:
  python3 overhead.py --base BASE/hyperroute --new NEW/hyperroute --tests NEW/tests/kr_tests \\
      --out DIR --demos --boards bench/corpus/krt
A test of the script on a PC in use: add --screen --rounds 1 and one .dsn file. It gives no verdict.
"""
import argparse
import json
import os
from pathlib import Path
import statistics
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / "tools"))
import ab_bench  # noqa: E402
import bench  # noqa: E402

LIMIT = 0.001


def unit_costs(tests):
    """The largest of three medians for each kind of work, in nanoseconds."""
    runs = []
    for _ in range(3):
        out = subprocess.run([tests, "[.phase-cost]"], capture_output=True, text=True, check=True).stdout
        runs.append(json.loads(next(line for line in out.splitlines() if line.startswith("{"))))
    return {key: max(run[key] for run in runs) for key in runs[0]}


def estimate(costs, phases, seconds):
    """The added seconds of one run and their share of the router time."""
    attempts = sum(int(n) * count for p in phases for n, count in (p["connection_attempts"] or {}).items())
    added = (len(phases) * costs["close_ns"] + attempts * costs["attempt_ns"]) / 1e9
    return {"phases": len(phases), "attempts": attempts, "added_seconds": added, "router_seconds": seconds,
            "share": added / seconds if seconds else None}


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--base", required=True, help="hyperroute built from main")
    ap.add_argument("--new", required=True, help="hyperroute built from the branch")
    ap.add_argument("--tests", required=True, help="kr_tests built from the branch")
    ap.add_argument("--out", required=True, type=Path, help="new output folder")
    ap.add_argument("--rounds", type=int, default=3)
    ap.add_argument("--threads", default="16")
    ap.add_argument("--demos", action="store_true")
    ap.add_argument("--boards", help="corpus folder, for example bench/corpus/krt")
    ap.add_argument("--screen", action="store_true", help="the PC is in use: no exclusive check and no verdict")
    ap.add_argument("inputs", nargs="*")
    args = ap.parse_args()
    if not args.screen and os.name != "nt" and os.getloadavg()[0] > 1.5:
        ap.error("The PC is in use (load average %.1f). Use an exclusive slot." % os.getloadavg()[0])
    inputs = list(args.inputs)
    if args.boards:
        inputs += [path for path, _ in bench.corpus_boards(args.boards)[1]]
    args.out.mkdir(parents=True)
    costs = unit_costs(args.tests)
    cmd = ["--variant", f"base={args.base}", "--variant", f"new={args.new}", "--rounds", str(args.rounds),
           "--require-identical", "--warmup", "1", "--out", str(args.out / "ab"), "--json", str(args.out / "ab.json")]
    if not args.screen:
        cmd.append("--idle")
    if args.demos:
        cmd.append("--demos")
    ab_code = ab_bench.main(cmd + inputs + ["--", "--threads", args.threads])
    summary = json.loads((args.out / "ab.json").read_text(encoding="utf-8"))
    runs = [json.loads(line) for line in (args.out / "ab" / "runs.jsonl").read_text(encoding="utf-8").splitlines()]
    boards = {}
    for name in summary["boards"]:
        rows = [r for r in runs if r["board"] == name and r["variant"] == "new" and "error" not in r]
        if not rows:
            continue
        boards[name] = estimate(costs, rows[0]["phases"], statistics.median(r["router_seconds"] for r in rows))
        boards[name]["ab"] = summary["boards"][name]["comparisons"]["new"]["verdict"]
    total = {key: sum(b[key] for b in boards.values()) for key in ("phases", "attempts", "added_seconds", "router_seconds")}
    total["share"] = total["added_seconds"] / total["router_seconds"]
    over = sorted(name for name, b in boards.items() if b["share"] is None or b["share"] >= LIMIT)
    slower = sorted(name for name, b in boards.items() if b["ab"] == "slower")
    passed = ab_code == 0 and len(boards) == len(summary["boards"]) and total["share"] < LIMIT and not slower
    result = {"limit": LIMIT, "unit_costs_ns": costs, "total": total, "boards": boards, "over_limit": over,
              "slower": slower, "ab_exit": ab_code, "screen": args.screen,
              "verdict": "screen, no verdict" if args.screen else "pass" if passed and not over else
                         "pass on the total, not on each board" if passed else "fail"}
    (args.out / "overhead.json").write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    print("\n| board | phases | attempts | added (ms) | router (s) | share | A/B |\n|---|---:|---:|---:|---:|---:|---|")
    for name, b in [*boards.items(), ("total", {**total, "ab": ""})]:
        print(f"| {name} | {b['phases']} | {b['attempts']} | {b['added_seconds'] * 1e3:.3f} | "
              f"{b['router_seconds']:.3f} | {b['share']:.4%} | {b['ab']} |")
    print("Unit costs (ns):", costs, "\nOver the limit:", ", ".join(over) or "none", "\nVerdict:", result["verdict"])
    return 0 if args.screen and ab_code == 0 or passed else 1


if __name__ == "__main__":
    sys.exit(main())
