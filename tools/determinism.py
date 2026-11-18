#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Check that hyperroute is deterministic: the same session, byte for byte, and the same work
(A* expansions and searches), on two runs with N threads and one run with a single thread.

Usage:
  python3 tools/determinism.py --router build/hyperroute [--threads N] [--project-rules] [--json out.json] \
      BOARD.dsn... [-- ROUTER ARGS]

Each DSN is routed three times into a scratch directory. A board fails if any run errors, if
any run stopped early (a time limit or a cancel makes a run depend on timing, so don't pass
--time-limit-s), if a report lacks its work counts, or if the sessions or the work counts
differ. Exit status 1 on any failure.

--project-rules adds, per DSN, the options the round trip derives from the KiCad project next
to it (BOARD.kicad_pro and .kicad_dru, as tools/bench.py leaves them), so the replay routes the
same problem the gate measured. ROUTER ARGS may not set what this tool controls (threads,
input, output, report, time limit, cancel file).
"""
import argparse
import hashlib
import json
import os
import shutil
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from kicad_roundtrip import project_rules, run_tree  # noqa: E402

# Report fields that must match between runs, besides the session itself.
WORK_FIELDS = ("connections_routed", "expansions", "searches")
# Options this tool sets itself: forwarded arguments may not override them.
CONTROLLED = ("--threads", "--input", "--output", "--report", "--time-limit-s", "--cancel-file")


def report_problems(report):
    """What is missing or malformed in one report (the work counts and the stop flag)."""
    out = []
    for f in WORK_FIELDS:
        v = report.get(f)
        if isinstance(v, bool) or not isinstance(v, int) or v < 0:
            out.append("%s is %r, not a count" % (f, v))
    if not isinstance(report.get("stopped_early"), bool):
        out.append("stopped_early is %r, not true or false" % (report.get("stopped_early"),))
    return out


def route_once(router, dsn, workdir, tag, threads, router_args, timeout=None, runner=run_tree):
    """Route `dsn` once; {"sha256", "report"} or {"error"}."""
    # Same file name for every run, each in its own directory: the session's header names it.
    stem = os.path.splitext(os.path.basename(dsn))[0]
    rundir = os.path.join(workdir, tag)
    os.makedirs(rundir, exist_ok=True)
    ses = os.path.join(rundir, stem + ".ses")
    rep = os.path.join(rundir, stem + ".json")
    cmd = [router, "--input", dsn, "--output", ses, "--report", rep, "--threads", str(threads)] + list(router_args)
    code, _, err = runner(cmd, timeout)
    if code not in (0, 2):  # 2 = some connections unrouted, still a result
        return {"error": "timeout" if code is None else f"router exited with {code}: {(err or '')[-300:]}"}
    try:
        with open(ses, "rb") as f:
            digest = hashlib.sha256(f.read()).hexdigest()
        with open(rep, encoding="utf-8") as f:
            report = json.load(f)
    except (OSError, ValueError) as e:
        return {"error": f"no usable output: {e}"}
    return {"sha256": digest, "report": report}


def compare(board, runs):
    """Failure messages for one board's runs ({label: route_once result})."""
    failures = []
    for label, r in runs.items():
        if "error" in r:
            failures.append(f"{board} ({label}): {r['error']}")
            continue
        problems = report_problems(r["report"])
        if problems:
            failures += [f"{board} ({label}): report {p}" for p in problems]
        elif r["report"]["stopped_early"]:
            failures.append(f"{board} ({label}): stopped early (time limit or cancel), so not reproducible")
    if failures:
        return failures
    labels = list(runs)
    ref = runs[labels[0]]
    for label in labels[1:]:
        r = runs[label]
        if r["sha256"] != ref["sha256"]:
            failures.append(f"{board}: session differs between {labels[0]} and {label}")
        for field in WORK_FIELDS:
            a, b = ref["report"].get(field), r["report"].get(field)
            if a != b:
                failures.append(f"{board}: {field} differs between {labels[0]} ({a}) and {label} ({b})")
    return failures


def check(router, dsns, threads, router_args=(), timeout=None, runner=run_tree, workdir=None, rules=None):
    """(rows, failures): per-board summaries and every failure message. `rules(dsn)` gives
    extra router options per board (the project's rules), if set."""
    rows, failures = [], []
    own = workdir is None
    workdir = workdir or tempfile.mkdtemp(prefix="hr-determinism-")
    try:
        for dsn in dsns:
            board = os.path.splitext(os.path.basename(dsn))[0]
            runs = {}
            args = (list(rules(dsn)) if rules else []) + list(router_args)
            for tag, n in ((f"{threads}t-a", threads), (f"{threads}t-b", threads), ("1t", 1)):
                runs[tag] = route_once(router, dsn, workdir, tag, n, args, timeout, runner)
            fails = compare(board, runs)
            first = next(iter(runs.values()))
            rows.append({"board": board, "ok": not fails, "sha256": first.get("sha256"),
                         **{f: first.get("report", {}).get(f) for f in WORK_FIELDS}})
            failures += fails
    finally:
        if own:
            shutil.rmtree(workdir, ignore_errors=True)
    return rows, failures


def main(argv, runner=run_tree):
    router_args = []
    if "--" in argv:
        cut = argv.index("--")
        argv, router_args = argv[:cut], argv[cut + 1:]
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--router", required=True)
    ap.add_argument("--threads", type=int, default=max(2, os.cpu_count() or 2),
                    help="threads for the two multi-threaded runs (default: all cores, at least 2)")
    ap.add_argument("--timeout", type=float, default=None, help="cap per router run, seconds")
    ap.add_argument("--json", help="write the per-board summary here")
    ap.add_argument("--project-rules", action="store_true",
                    help="add each DSN's KiCad project rules, as the round trip does")
    ap.add_argument("dsns", nargs="+")
    args = ap.parse_args(argv)
    for a in router_args:
        if a.split("=", 1)[0] in CONTROLLED:
            ap.error("%s is set by this tool; leave it out of the router arguments" % a)
    rules = project_rules if args.project_rules else None
    rows, failures = check(args.router, args.dsns, args.threads, router_args, args.timeout, runner, rules=rules)
    for r in rows:
        print(f"{r['board']:<20} {'same' if r['ok'] else 'DIFFERENT'}: routed {r['connections_routed']}, "
              f"{r['expansions']} expansions, {r['searches']} searches")
    for f in failures:
        print("FAIL:", f)
    if args.json:
        with open(args.json, "w", encoding="utf-8") as f:
            json.dump({"rows": rows, "failures": failures}, f, indent=2)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
