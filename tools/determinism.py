#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Check that hyperroute is deterministic: the same session, byte for byte, and the same work
(A* expansions and searches), on two runs with N threads and one run with a single thread.

Usage:
  python3 tools/determinism.py --router build/hyperroute [--threads N] [--project-rules] [--json out.json] \
      BOARD.dsn... [-- ROUTER ARGS]

For a separate order test, add --permutations N --out-dir NEW_DIR [--seed S].
Use --emit-only to write inputs without a router. The default check is unchanged.

In the default check, each DSN is routed three times into a scratch directory. A board fails if any run errors, if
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
import math
import os
from pathlib import Path
import shutil
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from session_copper import _tokens  # noqa: E402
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


def declaration_spans(text):
    """Locate only direct declarations. Use KiCad's lexer so quoted pins cannot open lists."""
    groups = {"net": [], "component": []}
    parents = {"network": "net", "placement": "component"}
    stack = []
    sections = set()
    closed = False
    for kind, start, end, value in _tokens(text):
        if closed:
            raise ValueError("unexpected data after pcb")
        if kind == "(":
            if stack and stack[-1][0] is None:
                raise ValueError("expected a list name")
            stack.append((None, start))
        elif not stack:
            raise ValueError("expected a pcb list")
        elif kind == ")":
            head, opening = stack.pop()
            if not stack:
                if head not in ("pcb", "PCB"):
                    raise ValueError("expected a pcb list")
                closed = True
            elif len(stack) == 1 and head in parents:
                if head in sections:
                    raise ValueError(f"duplicate {head} section")
                sections.add(head)
            elif len(stack) == 2 and head and head == parents.get(stack[-1][0]):
                groups[head].append((opening, end))
        elif stack[-1][0] is None:
            stack[-1] = (value, stack[-1][1])
        elif stack[-1][0] == "string_quote" and value != '"':
            raise ValueError("only KiCad double quotes are supported")
    if not closed:
        raise ValueError("incomplete pcb list")
    return groups


def permute_dsn(text, groups, seed):
    """Reorder whole lists in their original slots. All other text stays byte-for-byte intact."""
    replacements = []
    for name, spans in groups.items():
        # Hash the slot index, not its contents. This order needs no library-specific shuffle.
        order = sorted(range(len(spans)), key=lambda i: hashlib.sha256(f"{seed}:{name}:{i}".encode()).digest())
        for (start, end), i in zip(spans, order):
            a, b = spans[i]
            replacements.append((start, end, text[a:b]))
    pieces = []
    pos = 0
    for start, end, declaration in sorted(replacements):
        pieces.extend((text[pos:start], declaration))
        pos = end
    pieces.append(text[pos:])
    return "".join(pieces)


METRICS = ("connections_routed", "vias", "track_mm")


def variance_metrics(result):
    """Require a complete run and the router's copper audit. A partial route is valid."""
    if "error" in result:
        raise ValueError(result["error"])
    report = result["report"]
    if not isinstance(report, dict):
        raise ValueError("invalid router report")
    problems = report_problems(report)
    if problems:
        raise ValueError(", ".join(problems))
    if report["stopped_early"]:
        raise ValueError("stopped early")
    audit = report.get("copper_audit")
    if not isinstance(audit, dict):
        raise ValueError("missing copper_audit")
    vias, length = audit.get("vias"), audit.get("track_mm")
    if type(vias) is not int or vias < 0:
        raise ValueError("invalid via count")
    if not (type(length) is int or (type(length) is float and math.isfinite(length))) or length < 0:
        raise ValueError("invalid track length")
    return {"connections_routed": report["connections_routed"], "vias": vias, "track_mm": length,
            "sha256": result["sha256"], "expansions": report["expansions"], "searches": report["searches"]}


def sweep(args, router_args, runner):
    """Use a new directory so an old report cannot count as a new measurement."""
    out = Path(args.out_dir)
    out.mkdir(parents=True)
    rows, failures = [], []
    for path in map(Path, args.dsns):
        flags = (project_rules(str(path)) if args.project_rules else []) + router_args
        raw = path.read_bytes()
        text = raw.decode("utf-8")
        groups = declaration_spans(text)
        row = {"board": path.stem, "source_sha256": hashlib.sha256(raw).hexdigest(),
               "threads": args.threads, "router_args": flags, "runs": []}
        rows.append(row)
        for seed in range(args.seed, args.seed + args.permutations):
            dsn = out / path.stem / str(seed) / path.name
            dsn.parent.mkdir(parents=True)
            data = permute_dsn(text, groups, seed).encode("utf-8")
            dsn.write_bytes(data)
            run = {"seed": seed, "dsn_sha256": hashlib.sha256(data).hexdigest()}
            row["runs"].append(run)
            if args.emit_only:
                continue
            result = route_once(args.router, str(dsn), dsn.parent, "route", args.threads,
                                flags, args.timeout, runner)
            try:
                run.update(variance_metrics(result))
            except ValueError as exc:
                run["error"] = str(exc)
                failures.append(f"{path.stem} seed {seed}: {exc}")
        if not args.emit_only and all("error" not in r for r in row["runs"]):
            ranges = {}
            for name in METRICS:
                values = [r[name] for r in row["runs"]]
                ranges[name] = [min(values), max(values)]
            row["ranges"] = ranges
            print(path.stem, " ".join(f"{key} {lo}..{hi}" for key, (lo, hi) in ranges.items()), flush=True)
    return rows, failures


def main(argv, runner=run_tree):
    router_args = []
    if "--" in argv:
        cut = argv.index("--")
        argv, router_args = argv[:cut], argv[cut + 1:]
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--router")
    ap.add_argument("--permutations", type=int, help="measure N input orders per board")
    ap.add_argument("--seed", type=int, help="first integer seed (default 0)")
    ap.add_argument("--out-dir", help="new directory for variants, reports and results.json")
    ap.add_argument("--emit-only", action="store_true", help="write the variants without routing")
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
    if not args.router and not args.emit_only:
        ap.error("--router is required unless you use --emit-only")
    if args.permutations is None:
        if args.emit_only or args.out_dir or args.seed is not None:
            ap.error("--emit-only, --out-dir and --seed require --permutations")
        rules = project_rules if args.project_rules else None
        rows, failures = check(args.router, args.dsns, args.threads, router_args, args.timeout, runner, rules=rules)
        for r in rows:
            print(f"{r['board']:<20} {'same' if r['ok'] else 'DIFFERENT'}: routed {r['connections_routed']}, "
                  f"{r['expansions']} expansions, {r['searches']} searches")
    else:
        if args.permutations < 1 or not args.out_dir or args.threads < 1:
            ap.error("use positive counts and a new --out-dir for permutations")
        names = {Path(d).stem.casefold() for d in args.dsns}
        if names & {".", ".."} or len(names) != len(args.dsns):
            ap.error("each DSN needs a distinct board name")
        if args.json and Path(args.json).suffix.lower() == ".dsn":
            ap.error("the summary must not overwrite a DSN")
        if args.seed is None:
            args.seed = 0
        try:
            rows, failures = sweep(args, router_args, runner)
        except (OSError, ValueError) as exc:
            ap.error(str(exc))
        args.json = args.json or os.path.join(args.out_dir, "results.json")
    for f in failures:
        print("FAIL:", f)
    if args.json:
        with open(args.json, "w", encoding="utf-8") as f:
            json.dump({"rows": rows, "failures": failures}, f, indent=2)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
