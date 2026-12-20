#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Condense option screens (`tools/bench.py --explain-unrouted ... -- ROUTER ARGS`) into one JSON.

Usage: screen_summary.py OUT.json --screen NAME "ROUTER ARGS" BENCH.json [--screen ...]

A screen is the benchmark run again with router options that exist today. It changes no router
source. For each screen and board this keeps what the ledger's README quotes: KiCad's counts,
the new DRC violations, the copper, the session's SHA-256, the causes `tools/gap_report.py`
gave the open connections, each open pad with the nets in its way, and for `--portfolio` the
result of every attempt. Seconds are left out: the PC was in use.
"""
import argparse
from collections import Counter
import hashlib
import json
from pathlib import Path
import sys


def board_row(row):
    if "error" in row or "score" not in row:
        return dict(board=row.get("board"), error=row.get("error", "no score"),
                    router_exit=row.get("router_exit"), timed_out=row.get("timed_out"))
    report = row.get("router") or {}
    out = dict(board=row["board"], connections=row["score"]["connections"], routed=row["score"]["routed"],
               open=row["score"]["unconnected"], off_board=row["score"]["off_board"],
               new_violations=len(row["new_violations"]),
               new_violation_types=Counter(v.split("|", 1)[0] for v in row["new_violations"]),
               vias=row["copper"]["vias"], tracks=row["copper"]["tracks"],
               timed_out=row.get("timed_out"), stopped_early=report.get("stopped_early"),
               expansions=report.get("expansions"),
               ses_sha256=hashlib.sha256(Path(report["output"]).read_bytes()).hexdigest(),
               open_by_net=row["drc"].get("unconnected_nets", {}),
               causes=row.get("gap_counts", {}), groups=row.get("gap_groups", {}),
               open_not_reported=len(row.get("open_not_reported") or []),
               used_fab_floor_escalation=report.get("used_fab_floor_escalation"),
               escalated_nets=len(report.get("escalated_nets") or []))
    out["open_pads"] = [
        dict(net=d["net"], pad=e["pad"], kind=e["kind"], conflict_cells=e.get("conflict_cells"),
             reverse_cells=e.get("reverse_cells"), in_way=[b["net"] for b in e.get("blockers") or []])
        for d in report.get("unrouted_details") or [] for e in d.get("explain") or []]
    portfolio = report.get("portfolio")
    if portfolio:
        out["portfolio"] = dict(
            size=portfolio["size"], winner_index=portfolio["winner_index"], winner_label=portfolio["winner_label"],
            attempts=[{k: a[k] for k in ("index", "label", "routed", "connections", "violations", "vias",
                                         "expansions", "stopped_early")} for a in portfolio["attempts"]])
    return out


def main(argv):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("out")
    parser.add_argument("--screen", nargs=3, action="append", required=True,
                        metavar=("NAME", "ROUTER_ARGS", "BENCH_JSON"))
    args = parser.parse_args(argv[1:])
    screens = []
    for name, router_args, bench_json in args.screen:
        rows = json.loads(Path(bench_json).read_text(encoding="utf-8"))
        screens.append(dict(screen=name, router_args=router_args, boards=[board_row(r) for r in rows]))
    Path(args.out).write_text(json.dumps(screens, indent=1) + "\n", encoding="utf-8")
    for s in screens:
        done = [b for b in s["boards"] if "error" not in b]
        print("%-22s %d boards, %d/%d routed, %d new DRC violations, %d errors" % (
            s["screen"], len(s["boards"]), sum(b["routed"] for b in done), sum(b["connections"] for b in done),
            sum(b["new_violations"] for b in done), len(s["boards"]) - len(done)))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
