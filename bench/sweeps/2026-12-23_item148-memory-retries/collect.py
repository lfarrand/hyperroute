#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Compare the routes of two routers, then write the counters of plan item 148 to results.json.

`route` uses the DSN files that tools/bench.py left in its output folder. It runs each router at the
thread counts given, with a maximum of two boards at the same time. The run needs no exclusive PC slot.
`table` joins these runs with the rows of tools/bench.py. It does not use a time.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / "tools"))
import kicad_roundtrip as kr  # noqa: E402

RETRY = ("endgame", "second chance", "repair", "cleanup second chance", "post-via recovery", "conflict repair", "shove")
MEMORY = ("peak_working_set_bytes", "grid_bytes", "heuristic_bytes", "scratch_bytes", "overlay_bytes")
SAME = ("ses_sha256", "routed", "vias", "expansions", "searches")


def sha(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def session_sha(path):
    """The hash of a session without its first line. That line holds the name of the output file."""
    first, body = Path(path).read_bytes().split(b"\n", 1)
    if not first.startswith(b"(session "):
        raise ValueError(f"{path}: not a session file")
    return hashlib.sha256(body).hexdigest()


def facts(ses, report):
    r = json.loads(Path(report).read_text(encoding="utf-8"))
    if r["stopped_early"]:
        raise ValueError(f"{report}: the run stopped early")
    if sum(p["expansions"] for p in r["phases"]) != r["expansions"]:
        raise ValueError(f"{report}: the phases do not add up to the total")
    return {"ses_sha256": session_sha(ses), "routed": r["connections_routed"], "vias": Path(ses).read_text(encoding="utf-8").count("(via "),
            "expansions": r["expansions"], "searches": r["searches"], "workers": r["workers"],
            "phase_work": [[p["phase"], p["expansions"], p["searches"]] for p in r["phases"]],
            "attempts": [[p["phase"], p.get("connection_attempts", "absent")] for p in r["phases"]]}


def route(args):
    boards = [Path(b) for b in args.boards]
    jobs = [(b, name, exe, t) for b in boards for name, exe in (("base", args.base), ("new", args.new))
            for t in args.threads]

    def one(job):
        board, name, exe, threads = job
        folder = args.out / board.stem
        folder.mkdir(parents=True, exist_ok=True)
        stem = folder / f"{name}-{threads}"
        ses, report = f"{stem}.ses", f"{stem}.json"
        dsn = next(p for d in args.dsn for p in [Path(d) / (board.stem + ".dsn")] if p.exists())
        _, cmd = kr.router_command(exe, str(dsn), ses, report, kr.project_rules(str(board)), ["--threads", str(threads)])
        done = Path(f"{stem}.done")  # a second call continues a stopped series
        if not done.exists():
            run = subprocess.run(cmd, capture_output=True, text=True)
            if run.returncode not in (0, 2):
                raise RuntimeError(f"{board.stem} {name} {threads}: exit {run.returncode}: {run.stderr[-500:]}")
            done.touch()
        print(board.stem, name, threads, "done", flush=True)
        return board.stem, f"{name}-{threads}", {**facts(ses, report), "dsn_sha256": sha(dsn)}

    result = {}
    with ThreadPoolExecutor(max_workers=2) as pool:
        for board, key, row in pool.map(one, jobs):
            result.setdefault(board, {})[key] = row
    bad = []
    for board, rows in result.items():
        first = rows[f"base-{args.threads[0]}"]
        for key, row in rows.items():
            if any(row[k] != first[k] for k in SAME) or row["phase_work"] != first["phase_work"]:
                bad.append(f"{board} {key}")
        news = [row["attempts"] for key, row in rows.items() if key.startswith("new-")]
        if any(a != news[0] for a in news):
            bad.append(f"{board}: the attempts depend on the thread count")
    out = {"base_sha256": sha(args.base), "new_sha256": sha(args.new), "threads": args.threads,
           "different": bad, "boards": result}
    (args.out / "identity.json").write_text(json.dumps(out, indent=1) + "\n", encoding="utf-8")
    print(f"{len(result)} boards, {len(jobs)} runs, different: {bad or 'none'}")
    return 1 if bad else 0


def counters(phases):
    """Sums for each phase that counts attempts. A share is null when its denominator is 0."""
    out = {}
    for name in (*RETRY, "all"):
        rows = [p for p in phases if p["phase"] == name or (name == "all" and p["phase"] in RETRY)]
        if not rows and name in ("conflict repair", "shove"):
            continue  # these two phases need an option
        hist = [(int(k), n) for p in rows for k, n in (p["connection_attempts"] or {}).items()]
        rep = [p.get("repeats") or {} for p in rows]
        c = {"attempts": sum(k * n for k, n in hist), "repeat_attempts": sum((k - 1) * n for k, n in hist),
             "expansions": sum(p.get("expansions", 0) for p in rows),
             "repeat_failed_expansions": sum(r.get("repeat_failed_expansions", 0) for r in rep),
             "repeat_found_expansions": sum(r.get("repeat_found_expansions", 0) for r in rep)}
        c["repeat_expansions"] = c["repeat_failed_expansions"] + c["repeat_found_expansions"]
        c["repeat_share"] = c["repeat_expansions"] / c["expansions"] if c["expansions"] else None
        out[name] = c
    return out


def table(args):
    identity = {}
    for path in args.identity:
        data = json.loads(Path(path).read_text(encoding="utf-8"))
        identity.update({b: {k: {f: r[f] for f in (*SAME, "workers")} for k, r in rows.items()}
                         for b, rows in data["boards"].items()})
    boards, groups = [], {}
    for spec in args.rows:
        suite, path = spec.split("=", 1)
        for row in json.loads(Path(path).read_text(encoding="utf-8")):
            r = row["router"]
            entry = {"board": row["board"], "suite": suite, "kicad_routed": row["score"]["routed"],
                     "connections": row["score"]["connections"], "new_violations": len(row["new_violations"]),
                     "router_routed": r["connections_routed"], "expansions": r["expansions"], "workers": r["workers"],
                     "search_table_drops": r["work"].get("search_table_drops"),
                     "phase_count": len(r["phases"]),
                     "largest_memory": {k: max((p["memory"][k] for p in r["phases"] if p["memory"][k] is not None),
                                               default=None) for k in MEMORY},
                     "phases": [{"phase": p["phase"], "expansions": p["expansions"], "memory": p["memory"],
                                 "connection_attempts": p["connection_attempts"]} for p in r["phases"]],
                     "retry_phases": counters(r["phases"]), "identity": identity.get(row["board"])}
            boards.append(entry)
            groups.setdefault(suite, []).extend(r["phases"])
            if suite in ("pc", "krt-boards"):
                groups.setdefault("29 boards", []).extend(r["phases"])
    out = {"item": 148, "retry_phases": {name: counters(phases) for name, phases in groups.items()}, "boards": boards}
    args.out.write_text(json.dumps(out, indent=1) + "\n", encoding="utf-8")
    for name, c in out["retry_phases"].items():
        for phase, v in c.items():
            share = "-" if v["repeat_share"] is None else f"{v['repeat_share']:.4%}"
            print(f"| {name} | {phase} | {v['repeat_attempts']:,} / {v['attempts']:,} | "
                  f"{v['repeat_expansions']:,} / {v['expansions']:,} | {share} |")
    mib = 1024 * 1024
    for b in boards:
        m = b["largest_memory"]
        cells = " | ".join("-" if m[k] is None else f"{m[k] / mib:,.1f}" for k in MEMORY)
        e = b["retry_phases"]["endgame"]
        print(f"| `{b['board']}` | {b['workers']} | {cells} | {b['kicad_routed']}/{b['connections']} | "
              f"{b['new_violations']} | {e['attempts']} | {e['expansions']:,} |")
    return 0


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    r = sub.add_parser("route")
    r.add_argument("--base", required=True)
    r.add_argument("--new", required=True)
    r.add_argument("--threads", type=int, nargs="+", default=[1, 4])
    r.add_argument("--dsn", action="append", required=True, help="output folder of tools/bench.py")
    r.add_argument("--out", type=Path, required=True)
    r.add_argument("boards", nargs="+", help="the source boards, for their project rules")
    t = sub.add_parser("table")
    t.add_argument("--rows", action="append", required=True, metavar="SUITE=BENCH.json")
    t.add_argument("--identity", action="append", default=[])
    t.add_argument("--out", type=Path, required=True)
    args = ap.parse_args()
    return route(args) if args.cmd == "route" else table(args)


if __name__ == "__main__":
    sys.exit(main())
