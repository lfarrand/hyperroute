#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Check the 0.1% overhead limit of plan item 148 in one command. The PC must be free.

An A/B run cannot show 0.1%, because the times of one board change by more than that. Thus:
1. The script measures the added work on the free PC: one phase close, with its memory query, and one
   attempt. It multiplies these times by the counts of each board. The limit applies to the sum of the
   29 boards: added time / router time < 0.1%. The script also gives the share of each board.
2. An A/B comparison looks for a loss that the added work does not explain. Its limit is 1%, not 0.1%.
   The pairs alternate the order (new base, base new). A board below 10 s first gets a warm-up run of
   each program.
   - Eight pairs or more (boards below 10 s): the 99% interval of the median difference must not be
     above 1% of the base time plus two times the calculated time. An interval that extends above 25% of
     the base time is not sufficient evidence.
   - One to seven pairs (boards above 10 s): the median of new / base must not be above 1.25. This limit
     finds only a large loss. Thus the machine code of the search must also be the same in the two
     programs. The script removes the addresses and compares each function. One difference is permitted:
     all changed field offsets move by the same number of bytes, because a structure has a new field.
   Boards above 10 s get one pair first. Then the script adds pairs, to a maximum of seven, while the
   calculated end stays below --max-minutes.
   The sessions, counts and expansions must agree.
A board without this evidence does not count as checked. The summary gives the number of these boards and
their part of the router time.

Return codes: 0 pass, 1 fail, 2 error, 3 not valid (other programs used the CPU), 4 the evidence is not
sufficient. A failure has priority over 4.
The script builds nothing and uses the DSN files that tools/bench.py left in its output folders.
"""
import argparse
import json
import math
import os
import re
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
AB_LIMIT = 0.01        # a loss above this part of the base time, plus the calculated time, is a failure
FEW_PAIRS_LIMIT = 0.25  # the same limit for a board with one to seven pairs
MAX_FEW_PAIRS = 7       # eight values are necessary for a 99% interval
# The functions that expand the nodes. All of them must exist in the two programs.
SEARCH_CODE = ("search(", "route_connection(", "corridor_search(", "search_window(",
               "search_window_impl<false, false>(", "search_window_impl<false, true>(",
               "search_window_impl<true, false>(", "search_window_impl<true, true>(",
               "search_window_parallel_impl<false>(", "search_window_parallel_impl<true>(",
               "activate_coarse_heuristic(", "activate_coarse_heuristic_impl<false>(", "activate_coarse_heuristic_impl<true>(")
NUMBER = re.compile(r"-?0x[0-9a-f]+")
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


def machine_code(program):
    """The instructions of each router function, without addresses."""
    out = subprocess.run(["objdump", "-d", "--no-show-raw-insn", "--no-addresses", program],
                         capture_output=True, text=True, check=True).stdout
    functions = {}
    for block in out.split("\n\n"):
        name, _, body = block.strip().partition("\n")
        if "GridRouter" not in name or not name.endswith(">:"):
            continue
        lines = [re.sub(r"\s*#.*", "", re.sub(r"-?0x[0-9a-f]+\(%rip\)", "(%rip)", x)).strip() for x in body.splitlines()]
        while lines and re.match(r"(data16 |cs |xchg +%ax,%ax|nop|int3)", lines[-1]):
            lines.pop()  # the space before the next function
        functions.setdefault(name[1:-2], []).append(lines)
    names = subprocess.run(["c++filt"], input="\n".join(functions), capture_output=True, text=True, check=True).stdout
    return dict(zip(names.splitlines(), functions.values()))


def offset_shifts(a, b):
    """None if the instructions are different, else the set of all changes of a number."""
    if [len(f) for f in a] != [len(f) for f in b]:
        return None
    shifts = set()
    for x, y in ((x, y) for f, g in zip(a, b) for x, y in zip(f, g) if x != y):
        if NUMBER.sub("N", x) != NUMBER.sub("N", y):
            return None
        shifts |= {int(n, 16) - int(m, 16) for m, n in zip(NUMBER.findall(x), NUMBER.findall(y))} - {0}
    return shifts


def compare_code(base, new):
    """Compare the search functions. A function that is not in the two programs is a difference."""
    search, shifts = {}, set()
    for part in SEARCH_CODE:
        named = re.compile(r"(bool |void |int )?kr::grid_router::GridRouter::" + re.escape(part) + r"(?!.*\)::)")
        a, b = ([f for k, v in code.items() if named.match(k) for f in v] for code in (base, new))
        found = offset_shifts(a, b) if a and b else None
        search[part[:-1]] = found is not None
        shifts |= found or set()
    return {"search": search, "field_offset_shifts": sorted(shifts), "same": all(search.values()) and len(shifts) <= 1}


class Board:
    """The runs of one board."""

    def __init__(self, path, dsn, args, raw):
        self.path, self.dsn, self.args, self.raw = path, str(dsn), args, raw
        self.rules = kr.project_rules(str(path))
        self.rows, self.busy, self.wall, self.pair_wall = {"base": [], "new": []}, 0.0, 0.0, 0.0
        self.first = self.timed(lambda: self.run("new", 0))  # it also gives the number of pairs
        self.long = self.first["router_seconds"] > 10

    def run(self, name, number):
        exe = {"base": self.args.base, "new": self.args.new}[name]
        row = ab_bench.run_once(name, exe, ["--threads", self.args.threads], self.path.stem, self.dsn, self.rules,
                                str(self.args.out / "runs"), 0)
        row["round"], phases = number, row.pop("phases", None) or []
        row.pop("work", None)
        row["phase_count"] = len(phases)
        row["attempts"] = sum(int(n) * c for p in phases for n, c in (p.get("connection_attempts") or {}).items())
        self.raw.write(json.dumps(row) + "\n")
        self.raw.flush()
        if "error" in row or row["stopped_early"]:
            raise RuntimeError(f"{self.path.stem} {name}: {row.get('error', 'stopped early')}")
        self.own += row["cpu_s"]
        return row

    def timed(self, work):
        """Add the time and the CPU use of other programs during this work."""
        self.own, busy, wall = 0.0, cpu_busy(), time.monotonic()
        result = work()
        wall = time.monotonic() - wall
        self.wall += wall
        self.busy += max(0.0, cpu_busy() - busy - self.own)
        return result

    def pair(self):
        number = len(self.rows["base"]) + 1

        def work():
            for name in (("base", "new"), ("new", "base"))[number % 2]:
                again = self.long and name == "new" and number == 1  # a long board needs no warm-up run
                self.rows[name].append(self.first if again else self.run(name, number))
        self.timed(work)
        self.pair_wall = sum(self.rows[k][-1]["wall_s"] for k in self.rows)

    def short_series(self):
        self.timed(lambda: self.run("base", 0))
        for _ in range(self.args.pairs or min(200, max(8, math.ceil(10 / self.first["router_seconds"])))):
            self.pair()

    def foreign(self):
        return self.busy / (self.wall * os.cpu_count())


def add_pairs(boards, now, deadline):
    """Give each long board a second pair, then a third pair, while there is time. Short boards come first."""
    for wanted in range(2, MAX_FEW_PAIRS + 1):
        for b in sorted(boards, key=lambda b: b.pair_wall):
            if len(b.rows["base"]) < wanted and now() + 1.1 * b.pair_wall < deadline:
                b.pair()


def evaluate(first, rows, costs, code_same):
    """The result of one board. "checked" is true only if a loss of 25% could not stay hidden."""
    seconds = {k: [r["router_seconds"] for r in v] for k, v in rows.items()}
    base = statistics.median(seconds["base"]) if seconds["base"] else None
    time_new = statistics.median(seconds["new"] or [first["router_seconds"]])
    added = (first["phase_count"] * costs["close_ns"] + first["attempts"] * costs["attempt_ns"]) / 1e9
    diff = [n - b for b, n in zip(seconds["base"], seconds["new"])]
    interval, loss, reason = median_interval(diff), False, None
    if not diff:
        reason = "no base run"
    elif interval:
        loss = interval[0] > AB_LIMIT * base + 2 * added
        if interval[1] > FEW_PAIRS_LIMIT * base + 2 * added:
            reason = "the interval is too wide"
    else:
        loss = statistics.median(n / b for b, n in zip(seconds["base"], seconds["new"])) > 1 + FEW_PAIRS_LIMIT
        if not code_same:
            reason = "few pairs, and the search code is different"
    return {"pairs": len(diff), "phases": first["phase_count"], "attempts": first["attempts"], "added_seconds": added,
            "router_seconds": time_new, "share": added / time_new, "base_seconds": base,
            "difference": statistics.median(diff) if diff else None, "difference_interval": interval,
            "unexplained_loss": loss, "checked": reason is None, "not_checked_reason": reason,
            "same": all(r[k] == first[k] for v in rows.values() for r in v for k in SAME)}


def conclude(result, screen=False):
    """The total result and the return code."""
    added, router = (sum(r[k] for r in result.values()) for k in ("added_seconds", "router_seconds"))
    names = lambda test: [b for b, r in result.items() if test(r)]  # noqa: E731
    out = {"added_seconds": added, "router_seconds": router, "share": added / router,
           "boards_above_limit": names(lambda r: r["share"] >= LIMIT), "different": names(lambda r: not r["same"]),
           "unexplained_loss": names(lambda r: r["unexplained_loss"]),
           "not_checked": {b: result[b]["not_checked_reason"] for b in names(lambda r: not r["checked"])},
           "busy": names(lambda r: r["foreign_cpu"] > FOREIGN_LIMIT)}
    out["not_checked_share"] = sum(result[b]["router_seconds"] for b in out["not_checked"]) / router
    if out["different"]:
        code = 1
    elif out["busy"] and not screen:
        code = 3
    elif out["share"] >= LIMIT or out["unexplained_loss"]:
        code = 1
    else:
        code = 4 if out["not_checked"] else 0
    out["return_code"], out["verdict"] = code, {0: "pass", 1: "fail", 3: "not valid: other programs used the CPU",
                                                4: "the evidence is not sufficient"}[code]
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--base", required=True, help="hyperroute built from main")
    ap.add_argument("--new", required=True, help="hyperroute built from the branch")
    ap.add_argument("--tests", required=True, help="kr_tests built from the branch")
    ap.add_argument("--dsn", action="append", required=True, help="output folder of tools/bench.py")
    ap.add_argument("--out", required=True, type=Path, help="new output folder")
    ap.add_argument("--threads", default="16")
    ap.add_argument("--pairs", type=int, help="a fixed number of pairs for the boards below 10 s, for a trial")
    ap.add_argument("--max-minutes", type=float, default=40, help="add no pair after this time")
    ap.add_argument("--only", nargs="+", metavar="BOARD", help="only these boards, for a trial")
    ap.add_argument("--screen", action="store_true", help="the PC is in use: the result is not a verdict")
    args = ap.parse_args()
    boards = [Path(p) for p in [*bench.demo_boards(), *(p for p, _ in bench.corpus_boards(str(ROOT / "bench/corpus/krt"))[1])]]
    if args.only:
        boards = [b for b in boards if b.stem in args.only]
    dsn = {b: next(p for d in args.dsn for p in [Path(d) / (b.stem + ".dsn")] if p.exists()) for b in boards}
    args.out.mkdir(parents=True)
    start = time.monotonic()
    code = compare_code(machine_code(args.base), machine_code(args.new))
    print(f"Search code: {'the same' if code['same'] else 'DIFFERENT'} ({sum(code['search'].values())} of "
          f"{len(code['search'])} functions agree; field offsets moved by {code['field_offset_shifts'] or 0} bytes)", flush=True)
    costs = unit_costs(args.tests)
    print("Times of one call (ns):", costs, flush=True)
    runs = {}
    with open(args.out / "raw.jsonl", "w", encoding="utf-8") as raw:
        raw.write(json.dumps({"unit_costs_ns": costs, "code": code}) + "\n")
        for path in boards:
            b = runs[path.stem] = Board(path, dsn[path], args, raw)
            b.pair() if b.long else b.short_series()
            print(f"{time.monotonic() - start:.0f} s: {path.stem}, {len(b.rows['base'])} pairs", flush=True)
        add_pairs([b for b in runs.values() if b.long], time.monotonic, start + 60 * args.max_minutes)
    print("\n| board | pairs | phases | attempts | added (ms) | router (s) | share | new - base (ms) | 99% interval (ms) | same | checked | other CPU |")
    print("|---|---:|---:|---:|---:|---:|---:|---:|---:|---|---|---:|")
    result = {}
    for name, b in runs.items():
        r = result[name] = {**evaluate(b.first, b.rows, costs, code["same"]), "foreign_cpu": b.foreign()}
        ms = lambda x: "-" if x is None else f"{x * 1e3:.3f}"  # noqa: E731
        span = " to ".join(ms(x) for x in r["difference_interval"]) if r["difference_interval"] else "-"
        print(f"| {name} | {r['pairs']} | {r['phases']} | {r['attempts']} | {ms(r['added_seconds'])} | "
              f"{r['router_seconds']:.3f} | {r['share']:.4%} | {ms(r['difference'])} | {span} | "
              f"{'yes' if r['same'] else 'NO'} | {'yes' if r['checked'] else 'NO'} | {r['foreign_cpu']:.1%} |")
    total = conclude(result, args.screen)
    summary = {"limit": LIMIT, "ab_limit": AB_LIMIT, "few_pairs_limit": FEW_PAIRS_LIMIT, "unit_costs_ns": costs,
               "threads": args.threads, "screen": args.screen, **total, "code": code,
               "elapsed_seconds": time.monotonic() - start, "boards": result}
    (args.out / "summary.json").write_text(json.dumps(summary, indent=2) + "\n", encoding="utf-8")
    print(f"\nTotal of {len(result)} boards: {total['added_seconds'] * 1e3:.3f} ms added in {total['router_seconds']:.3f} s = "
          f"{total['share']:.5%} (limit {LIMIT:.1%})")
    for name, value in (("Boards above the limit (information only)", total["boards_above_limit"]),
                        ("Different sessions or counts", total["different"]),
                        ("Loss that the added work does not explain", total["unexplained_loss"]),
                        ("Boards with other CPU use above 5%", total["busy"])):
        print(f"{name}: {', '.join(value) or 'none'}")
    print(f"Boards not checked: {len(total['not_checked'])}, {total['not_checked_share']:.1%} of the router time"
          + "".join(f"\n  {b}: {why}" for b, why in total["not_checked"].items()))
    print(f"Elapsed: {summary['elapsed_seconds']:.0f} s\nVerdict: "
          f"{'TRIAL, no verdict; it would be: ' if args.screen else ''}{total['verdict']}")
    return total["return_code"]


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (OSError, RuntimeError, ValueError, StopIteration, subprocess.CalledProcessError) as error:
        print(f"ERROR: {error!r}", file=sys.stderr)
        sys.exit(2)
