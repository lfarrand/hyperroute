#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""How negotiation converges, read from router reports (plan item 28).

  tools/convergence.py REPORT.json [REPORT.json ...] [--last 5] [--json OUT] [--markdown]
  tools/convergence.py --compare BASE.json CANDIDATE.json [...pairs]

Each report is `hyperroute --report` output, made with `--profile-nets` for the parts that
name nets (without it only the per-pass table is given). Nothing here is a time: every figure
is a count that is the same on every machine and for every thread count.

Per board it gives, for each negotiation pass: the nets routed, the searches, the expansions,
the expansions per search and per net, the nets left in conflict, and how much of the pass's
expansions its most expensive net took. For the last passes (`--last`) it names the nets in
conflict, how many passes in a row each has been in conflict, and whether it is in conflict at
exactly the cells of an earlier pass (a net that trades the same cells back and forth).

`--compare` prints, for pairs of reports of the same board, the passes, the expansions of
negotiation and of the whole run, and the routed counts side by side.
"""
import argparse
import json
import os
import sys

NET_COLUMNS = ["order", "net", "batch", "x0", "y0", "x1", "y1", "expansions", "solo_expansions"]
CONFLICT_COLUMNS = ["net", "name", "vertices", "x0", "y0", "x1", "y1", "cells_hash"]


def passes(report):
    """The negotiation passes of a report, in order."""
    return [p for p in report.get("phases", []) if p.get("phase", "").startswith("negotiate ")]


def rows(phase, key, columns_key, default):
    """A phase's list of arrays as dicts, by the columns the report names."""
    cols = phase.get(columns_key) or default
    return [dict(zip(cols, r)) for r in phase.get(key, [])]


def pass_table(report):
    """One dict per pass: what it routed and what it cost."""
    out = []
    for i, p in enumerate(passes(report)):
        nets = rows(p, "nets", "net_columns", NET_COLUMNS)
        per_net = sorted((n["expansions"] + n.get("solo_expansions", 0) for n in nets), reverse=True)
        exp, searches = p.get("expansions", 0), p.get("searches", 0)
        routed = p.get("batched_nets", len(nets))
        out.append({
            "pass": i + 1,
            "nets": routed,
            "searches": searches,
            "expansions": exp,
            "per_search": exp / searches if searches else 0.0,
            "per_net": exp / routed if routed else 0.0,
            "conflict_nets": p.get("conflict_nets", -1),
            "top_net_share": per_net[0] / exp if per_net and exp else None,
        })
    return out


def conflict_history(report):
    """Per pass, {net index: conflict row}; empty dicts when the report has no record."""
    return [{c["net"]: c for c in rows(p, "conflicts", "conflict_columns", CONFLICT_COLUMNS)} for p in passes(report)]


def streaks(history):
    """Per pass, {net: (passes in a row it has been in conflict, passes since it was last in
    conflict at exactly these cells or 0 if never)}."""
    out = []
    run = {}
    seen = {}  # net -> {hash: last pass index}
    for i, cur in enumerate(history):
        run = {n: run.get(n, 0) + 1 for n in cur}
        row = {}
        for n, c in cur.items():
            last = seen.setdefault(n, {}).get(c["cells_hash"])
            row[n] = (run[n], i - last if last is not None else 0)
            seen[n][c["cells_hash"]] = i
        out.append(row)
    return out


def tail(report, last):
    """The last `last` passes: the nets in conflict, with their streaks and their cost."""
    ps = passes(report)
    hist = conflict_history(report)
    st = streaks(hist)
    out = []
    for i in range(max(0, len(ps) - last), len(ps)):
        cost = {}
        for n in rows(ps[i], "nets", "net_columns", NET_COLUMNS):
            cost[n["net"]] = cost.get(n["net"], 0) + n["expansions"] + n.get("solo_expansions", 0)
        nets = []
        for n, c in hist[i].items():
            nets.append({
                "net": n, "name": c.get("name", ""), "vertices": c["vertices"],
                "box": [c["x0"], c["y0"], c["x1"], c["y1"]],
                "in_conflict_for": st[i][n][0], "same_cells_as_passes_ago": st[i][n][1],
                "expansions_this_pass": cost.get(n),
            })
        out.append({"pass": i + 1, "nets": nets})
    return out


def summary(report, last=5):
    """Everything this tool says about one report."""
    table = pass_table(report)
    hist = conflict_history(report)
    st = streaks(hist)
    # Over the last passes: the nets in conflict in every one of them, and how often a net was
    # in conflict at the cells of an earlier pass.
    lastn = hist[-last:] if hist else []
    always = set(lastn[0]) if lastn else set()
    for h in lastn[1:]:
        always &= set(h)
    ever = set()
    for h in lastn:
        ever |= set(h)
    entries = sum(len(h) for h in lastn)
    repeats = sum(1 for row in st[-last:] for (_, ago) in row.values() if ago)
    neg = sum(r["expansions"] for r in table)
    return {
        "board": os.path.splitext(os.path.basename(report.get("input", "")))[0],
        "connections": report.get("connections"), "connections_routed": report.get("connections_routed"),
        "passes": len(table), "expansions": report.get("expansions"), "negotiation_expansions": neg,
        "first_pass_expansions": table[0]["expansions"] if table else 0,
        "last_pass_expansions": table[-1]["expansions"] if table else 0,
        "passes_table": table,
        "has_conflict_record": any(hist),
        "last": last,
        "last_nets_in_every_pass": len(always), "last_nets_in_any_pass": len(ever),
        "last_conflict_entries": entries, "last_entries_at_earlier_cells": repeats,
        "tail": tail(report, last),
    }


def text(s):
    """A board's summary as plain text."""
    out = ["%s: %s/%s routed, %d passes, %d expansions in negotiation of %s in all" % (
        s["board"], s["connections_routed"], s["connections"], s["passes"], s["negotiation_expansions"], s["expansions"])]
    out.append("  pass   nets searches  expansions  exp/search    exp/net  in conflict  top net")
    for r in s["passes_table"]:
        top = "%5.1f%%" % (100 * r["top_net_share"]) if r["top_net_share"] is not None else "     -"
        out.append("  %4d %6d %8d %11d %11.0f %10.0f %12d  %s" % (
            r["pass"], r["nets"], r["searches"], r["expansions"], r["per_search"], r["per_net"], r["conflict_nets"], top))
    if s["has_conflict_record"]:
        out.append("  last %d passes: %d nets in conflict in every one, %d in any; %d of %d entries are at the cells of an earlier pass" % (
            min(s["last"], s["passes"]), s["last_nets_in_every_pass"], s["last_nets_in_any_pass"],
            s["last_entries_at_earlier_cells"], s["last_conflict_entries"]))
        for t in s["tail"]:
            out.append("  pass %d:" % t["pass"])
            for n in t["nets"]:
                ago = ", the cells of %d passes ago" % n["same_cells_as_passes_ago"] if n["same_cells_as_passes_ago"] else ""
                exp = ", %d expansions" % n["expansions_this_pass"] if n["expansions_this_pass"] is not None else ""
                out.append("    %-24s %3d vertices in x %d..%d y %d..%d, in conflict for %d passes%s%s" % (
                    n["name"] or n["net"], n["vertices"], n["box"][0], n["box"][2], n["box"][1], n["box"][3],
                    n["in_conflict_for"], ago, exp))
    return "\n".join(out)


def markdown(summaries):
    """The per-pass record as Markdown: a row per board, then a table per board."""
    out = ["| board | routed | passes | negotiation exp | pass 1 | last pass | last/first | nets in the last pass | in conflict at the end |",
           "|---|---|---|---|---|---|---|---|---|"]
    for s in summaries:
        t = s["passes_table"]
        ratio = "%.2f" % (s["last_pass_expansions"] / s["first_pass_expansions"]) if s["first_pass_expansions"] else "-"
        out.append("| %s | %s/%s | %d | %d | %d | %d | %s | %s | %s |" % (
            s["board"], s["connections_routed"], s["connections"], s["passes"], s["negotiation_expansions"],
            s["first_pass_expansions"], s["last_pass_expansions"], ratio,
            t[-1]["nets"] if t else "-", t[-1]["conflict_nets"] if t else "-"))
    for s in summaries:
        out += ["", "**%s**" % s["board"], "", "| pass | nets | searches | expansions | exp/net | in conflict |", "|---|---|---|---|---|---|"]
        for r in s["passes_table"]:
            out.append("| %d | %d | %d | %d | %.0f | %d |" % (
                r["pass"], r["nets"], r["searches"], r["expansions"], r["per_net"], r["conflict_nets"]))
    return "\n".join(out)


def compare(base, cand):
    """Two reports of one board side by side: a dict of (base, candidate) pairs."""
    a, b = summary(base), summary(cand)
    return {
        "board": a["board"],
        "routed": (a["connections_routed"], b["connections_routed"]),
        "connections": a["connections"],
        "passes": (a["passes"], b["passes"]),
        "negotiation_expansions": (a["negotiation_expansions"], b["negotiation_expansions"]),
        "expansions": (a["expansions"], b["expansions"]),
        "ratio": b["expansions"] / a["expansions"] if a["expansions"] else None,
    }


def compare_text(c):
    ratio = "%.3fx" % c["ratio"] if c["ratio"] is not None else "-"
    return "%-30s routed %s -> %s of %s, passes %d -> %d, negotiation %d -> %d, all %d -> %d (%s)" % (
        (c["board"],) + c["routed"] + (c["connections"],) + c["passes"] + c["negotiation_expansions"] + c["expansions"] + (ratio,))


def load(path):
    with open(path, encoding="utf-8") as f:
        return json.load(f)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("reports", nargs="+", metavar="REPORT.json")
    ap.add_argument("--last", type=int, default=5, help="how many of the last passes to name the nets of (default 5)")
    ap.add_argument("--json", metavar="OUT", help="also write everything as JSON")
    ap.add_argument("--markdown", action="store_true", help="print the per-pass record as Markdown tables")
    ap.add_argument("--compare", action="store_true", help="the reports are pairs: BASE CANDIDATE [BASE CANDIDATE ...]")
    args = ap.parse_args(argv)
    if args.last < 1:
        ap.error("--last must be at least 1")
    if args.compare:
        if len(args.reports) % 2:
            ap.error("--compare takes pairs of reports")
        result = [compare(load(args.reports[i]), load(args.reports[i + 1])) for i in range(0, len(args.reports), 2)]
        print("\n".join(compare_text(c) for c in result))
    else:
        result = [summary(load(p), args.last) for p in args.reports]
        print(markdown(result) if args.markdown else "\n\n".join(text(s) for s in result))
    if args.json:
        with open(args.json, "w", encoding="utf-8") as f:
            json.dump(result, f, indent=1)
            f.write("\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())
