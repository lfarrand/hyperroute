#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Aggregate 8-worker disjoint-padded-corridor upper bounds from --profile-corridors reports.

Reads one or more hyperroute --report JSON files produced with --profile-corridors and computes,
per negotiation pass and across the whole negotiation phase on 8 workers:
  - share of negotiation A* expansions in explicit coarse corridors, sub-board windows and
    full-board searches;
  - share of negotiation A* expansions running concurrently (>= 2 searches active at once with
    pairwise-disjoint padded corridors on 8 workers);
  - 8-worker negotiation speed-up bounds (and whole-run Amdahl speed-up bounds) under four padded
    corridor footprint definitions:
      * strict_corridor:    explicit coarse corridors (cx.corr_on) padded by clearance margin;
                            non-corridor searches are full-board;
      * confined_domain:    explicit coarse corridors when cx.corr_on, else the search's window,
                            padded by clearance margin;
      * expanded_footprint: exact 2D cells expanded by the search, padded by clearance margin
                            (subset of any corridor that preserves the A* search);
      * path_footprint:     exact 2D vertices of the chosen path (or start cells on failure),
                            padded by clearance margin (zero-slack minimum-clearance path tube);
    and six 8-worker span models (oracle_search, oracle_net, unordered, net_ordered,
    fixed_order_dag, fixed_order_batch), both with Pass 1 held to disjoint corridors and with
    Pass 1 free (--first-pass-at-once).
"""

import argparse
import json
import os
import sys

DOMAINS = ("strict_corridor", "confined_domain", "expanded_footprint", "path_footprint")
SPAN_KEYS = (
    ("oracle_search", "oracle_search_span_8", None),
    ("oracle_net", "oracle_net_span_8", None),
    ("unordered", "unordered_span_8", "unordered_concurrent_expansions"),
    ("net_ordered", "net_ordered_span_8", "net_ordered_concurrent_expansions"),
    ("fixed_order_dag", "fixed_order_dag_span_8", "fixed_order_dag_concurrent_expansions"),
    ("fixed_order_batch", "fixed_order_batch_span_8", "fixed_order_batch_concurrent_expansions"),
)


def free_pass1_span_8(corr_pass):
    """Lower bound on the 8-worker span of Pass 1 when --first-pass-at-once runs all nets without corridor waits."""
    exp = int(corr_pass["expansions"])
    if exp <= 0:
        return 0
    return max((exp + 7) // 8, int(corr_pass["max_net_expansions"]))


def speedup(work, span):
    if work <= 0 or span <= 0:
        return None
    return round(work / span, 4)


def pct(part, whole):
    if whole <= 0:
        return 0.0
    return round(100.0 * part / whole, 2)


def analyse_report(report, board_name=None):
    """Summarise one --profile-corridors report dict."""
    if board_name is None:
        inp = report.get("input", "")
        board_name = os.path.splitext(os.path.basename(inp))[0]

    total_exp = int(report.get("expansions", 0))
    neg_phases = [p for p in report.get("phases", []) if str(p.get("phase", "")).startswith("negotiate ")]
    if not neg_phases:
        raise ValueError(f"{board_name}: report has no negotiation phases")
    for p in neg_phases:
        if "corridors" not in p:
            raise ValueError(f"{board_name}: phase {p.get('phase')} has no 'corridors' object (--profile-corridors missing)")
        if int(p["corridors"]["expansions"]) != int(p["expansions"]):
            raise ValueError(
                f"{board_name}: {p['phase']} corridors.expansions={p['corridors']['expansions']} != phase.expansions={p['expansions']}"
            )

    neg_exp = sum(int(p["expansions"]) for p in neg_phases)
    rest_exp = max(0, total_exp - neg_exp)
    pass1_exp = int(neg_phases[0]["expansions"])
    # Each expansion outside the largest net can overlap at most one expansion of that net.
    largest_net = int(neg_phases[0]["corridors"]["max_net_expansions"])
    solo_min = max(0, largest_net - (pass1_exp - largest_net))
    pass1_concurrent_upper = pass1_exp - solo_min
    later_exp = neg_exp - pass1_exp

    corr_exp = sum(int(p["corridors"]["corridor_expansions"]) for p in neg_phases)
    win_exp = sum(int(p["corridors"]["window_expansions"]) for p in neg_phases)
    full_exp = sum(int(p["corridors"]["full_board_expansions"]) for p in neg_phases)
    corr_searches = sum(int(p["corridors"]["corridor_searches"]) for p in neg_phases)
    win_searches = sum(int(p["corridors"]["window_searches"]) for p in neg_phases)
    full_searches = sum(int(p["corridors"]["full_board_searches"]) for p in neg_phases)
    tot_searches = sum(int(p["corridors"]["searches"]) for p in neg_phases)

    domains_out = {}
    for dom in DOMAINS:
        d_rows = [p["corridors"][dom] for p in neg_phases]
        conf_exp = sum(int(d["confined_expansions"]) for d in d_rows)
        conf_srch = sum(int(d["confined_searches"]) for d in d_rows)
        max_cell_sum = sum(int(d["max_cell_expansions"]) for d in d_rows)
        rules = {}
        for name, span_key, conc_key in SPAN_KEYS:
            span_all = sum(int(d[span_key]) for d in d_rows)
            p1_free = free_pass1_span_8(neg_phases[0]["corridors"])
            span_p1_free = p1_free + sum(int(d[span_key]) for d in d_rows[1:])
            entry = {
                "span_8": span_all,
                "negotiation_speedup_8": speedup(neg_exp, span_all),
                "run_speedup_8": speedup(total_exp, span_all + rest_exp),
                "span_8_with_free_pass1": span_p1_free,
                "negotiation_speedup_8_with_free_pass1": speedup(neg_exp, span_p1_free),
                "run_speedup_8_with_free_pass1": speedup(total_exp, span_p1_free + rest_exp),
                "passes_2_to_n_span_8": sum(int(d[span_key]) for d in d_rows[1:]),
                "passes_2_to_n_speedup_8": speedup(later_exp, sum(int(d[span_key]) for d in d_rows[1:])),
            }
            if conc_key is not None:
                conc = sum(int(d[conc_key]) for d in d_rows)
                conc_p1_free_upper = pass1_concurrent_upper + sum(int(d[conc_key]) for d in d_rows[1:])
                entry["concurrent_expansions_8"] = conc
                entry["concurrent_pct_8"] = pct(conc, neg_exp)
                entry["concurrent_pct_8_with_free_pass1_upper_bound"] = pct(conc_p1_free_upper, neg_exp)
            rules[name] = entry
        domains_out[dom] = {
            "confined_searches": conf_srch,
            "confined_expansions": conf_exp,
            "confined_pct": pct(conf_exp, neg_exp),
            "sum_max_cell_expansions": max_cell_sum,
            "rules": rules,
        }

    passes_out = []
    for idx, p in enumerate(neg_phases, start=1):
        c = p["corridors"]
        pe = int(c["expansions"])
        passes_out.append({
            "pass": idx,
            "phase": p["phase"],
            "conflict_nets_after": int(p.get("conflict_nets", -1)),
            "batched_nets": int(p.get("batched_nets", 0)),
            "batches": int(p.get("batches", 0)),
            "solo_reroutes": int(p.get("solo_reroutes", 0)),
            "searches": int(c["searches"]),
            "expansions": pe,
            "corridor_expansions": int(c["corridor_expansions"]),
            "window_expansions": int(c["window_expansions"]),
            "full_board_expansions": int(c["full_board_expansions"]),
            "max_search_expansions": int(c["max_search_expansions"]),
            "max_net_expansions": int(c["max_net_expansions"]),
            "strict_corridor": {
                "oracle_search_8": speedup(pe, int(c["strict_corridor"]["oracle_search_span_8"])),
                "fixed_order_dag_8": speedup(pe, int(c["strict_corridor"]["fixed_order_dag_span_8"])),
                "concurrent_pct_8": pct(int(c["strict_corridor"]["unordered_concurrent_expansions"]), pe),
            },
            "confined_domain": {
                "max_cell_expansions": int(c["confined_domain"]["max_cell_expansions"]),
                "oracle_search_8": speedup(pe, int(c["confined_domain"]["oracle_search_span_8"])),
                "oracle_net_8": speedup(pe, int(c["confined_domain"]["oracle_net_span_8"])),
                "unordered_8": speedup(pe, int(c["confined_domain"]["unordered_span_8"])),
                "fixed_order_dag_8": speedup(pe, int(c["confined_domain"]["fixed_order_dag_span_8"])),
                "concurrent_pct_8": pct(int(c["confined_domain"]["unordered_concurrent_expansions"]), pe),
            },
            "expanded_footprint": {
                "max_cell_expansions": int(c["expanded_footprint"]["max_cell_expansions"]),
                "oracle_search_8": speedup(pe, int(c["expanded_footprint"]["oracle_search_span_8"])),
                "oracle_net_8": speedup(pe, int(c["expanded_footprint"]["oracle_net_span_8"])),
                "unordered_8": speedup(pe, int(c["expanded_footprint"]["unordered_span_8"])),
                "fixed_order_dag_8": speedup(pe, int(c["expanded_footprint"]["fixed_order_dag_span_8"])),
                "concurrent_pct_8": pct(int(c["expanded_footprint"]["unordered_concurrent_expansions"]), pe),
            },
            "path_footprint": {
                "max_cell_expansions": int(c["path_footprint"]["max_cell_expansions"]),
                "oracle_search_8": speedup(pe, int(c["path_footprint"]["oracle_search_span_8"])),
                "oracle_net_8": speedup(pe, int(c["path_footprint"]["oracle_net_span_8"])),
                "unordered_8": speedup(pe, int(c["path_footprint"]["unordered_span_8"])),
                "fixed_order_dag_8": speedup(pe, int(c["path_footprint"]["fixed_order_dag_span_8"])),
                "concurrent_pct_8": pct(int(c["path_footprint"]["unordered_concurrent_expansions"]), pe),
            },
        })

    return {
        "board": board_name,
        "grid_um": report.get("grid_um"),
        "grid_nx": report.get("grid_nx"),
        "grid_ny": report.get("grid_ny"),
        "connections": int(report.get("connections", 0)),
        "connections_routed": int(report.get("connections_routed", 0)),
        "connections_off_board": int(report.get("connections_off_board", 0)),
        "iterations": int(report.get("iterations", len(neg_phases))),
        "total_expansions": total_exp,
        "negotiation_expansions": neg_exp,
        "negotiation_share_pct": pct(neg_exp, total_exp),
        "pass1_expansions": pass1_exp,
        "pass1_share_of_negotiation_pct": pct(pass1_exp, neg_exp),
        "passes_2_to_n_expansions": later_exp,
        "searches": tot_searches,
        "corridor_searches": corr_searches,
        "corridor_expansions": corr_exp,
        "corridor_pct": pct(corr_exp, neg_exp),
        "window_searches": win_searches,
        "window_expansions": win_exp,
        "window_pct": pct(win_exp, neg_exp),
        "full_board_searches": full_searches,
        "full_board_expansions": full_exp,
        "full_board_pct": pct(full_exp, neg_exp),
        "domains": domains_out,
        "passes": passes_out,
    }


def fmt_x(val):
    return "n/a" if val is None else f"{val:.2f}x"


def markdown_summary_table(boards):
    lines = [
        "| Board | Passes | Neg. exp (% of run) | Explicit corridor % | Confined (corr+win) % | Confined DAG 8w | Confined Unord 8w | Confined Oracle 8w | Expanded Oracle 8w (free P1) | Path-tube Oracle 8w (free P1) |",
        "|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|",
    ]
    for b in boards:
        cd = b["domains"]["confined_domain"]["rules"]
        ef = b["domains"]["expanded_footprint"]["rules"]
        pf = b["domains"]["path_footprint"]["rules"]
        lines.append(
            f"| {b['board']} | {b['iterations']} | {b['negotiation_expansions']:,} ({b['negotiation_share_pct']:.1f}%) "
            f"| {b['corridor_pct']:.1f}% | {b['domains']['confined_domain']['confined_pct']:.1f}% "
            f"| {fmt_x(cd['fixed_order_dag']['negotiation_speedup_8'])} "
            f"| {fmt_x(cd['unordered']['negotiation_speedup_8'])} "
            f"| {fmt_x(cd['oracle_search']['negotiation_speedup_8'])} "
            f"| {fmt_x(ef['oracle_search']['negotiation_speedup_8'])} ({fmt_x(ef['oracle_search']['negotiation_speedup_8_with_free_pass1'])}) "
            f"| {fmt_x(pf['oracle_search']['negotiation_speedup_8'])} ({fmt_x(pf['oracle_search']['negotiation_speedup_8_with_free_pass1'])}) |"
        )
    return "\n".join(lines)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("reports", nargs="+", help="--report JSON files produced with --profile-corridors")
    ap.add_argument("--json", dest="json_out", help="Write aggregated summary JSON to this path")
    args = ap.parse_args(argv)

    summaries = []
    for path in args.reports:
        with open(path, encoding="utf-8") as f:
            rep = json.load(f)
        summaries.append(analyse_report(rep))

    print(markdown_summary_table(summaries))
    if args.json_out:
        os.makedirs(os.path.dirname(os.path.abspath(args.json_out)), exist_ok=True)
        with open(args.json_out, "w", encoding="utf-8") as f:
            json.dump({"boards": summaries}, f, indent=2)
            f.write("\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())
