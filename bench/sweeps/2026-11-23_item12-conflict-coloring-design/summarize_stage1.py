#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Aggregate and validate Stage 1 GitHub Actions results for plan item 12.

Reads the 6 variant artifact directories (default, cc0, cc1, cc2, cc3, cc4), validates
functional/tally invariants (KiCad DRC, stopped_early, off-board agreement, determinism,
--profile-nets expansion sums, conflict-graph bounds), computes predicted 8-worker LPT
makespan speedups from the actual per-batch --profile-nets records, and renders a sensitivity
table comparing the 5.5x predicted screening heuristic against the canonical 5.0x measured PC
negotiation target.

Usage:
  python3 summarize_stage1.py --in parts --md stage1-summary.md --json stage1-summary.json
"""
import argparse
import collections
import glob
import heapq
import json
import os
import sys


VARIANTS = [
    ("default", -1),
    ("cc0", 0),
    ("cc1", 1),
    ("cc2", 2),
    ("cc3", 3),
    ("cc4", 4),
]
BOARDS = [
    "pic_programmer",
    "StickHub",
    "interf_u",
    "kit-dev-coldfire-xilinx_5213",
    "video",
]
SHORT = {
    "kit-dev-coldfire-xilinx_5213": "coldfire",
}


def load_json(path):
    with open(path, encoding="utf-8") as f:
        return json.load(f)


def makespan(xs, workers, lpt=False):
    if not xs:
        return 0
    if lpt:
        xs = sorted(xs, reverse=True)
    if workers <= 0 or len(xs) <= workers:
        return max(xs)
    loads = [0] * workers
    heapq.heapify(loads)
    for c in xs:
        heapq.heappush(loads, heapq.heappop(loads) + c)
    return max(loads)


def analyze_route_report(rep, mode):
    """Extract negotiation totals, conflict-graph stats, 8w LPT makespan, and tally checks."""
    neg = [p for p in rep.get("phases", []) if p.get("phase", "").startswith("negotiate ")]
    neg_exp = sum(p.get("expansions", 0) for p in neg)
    tot_exp = rep.get("expansions", 0)
    tot_batches = sum(p.get("batches", 0) for p in neg)
    tot_batched_nets = sum(p.get("batched_nets", 0) for p in neg)
    span_8_ord = 0
    span_8_lag = 0
    span_8_lpt = 0
    span_inf = 0
    sum_edges = 0
    sum_cut = 0
    max_edges = 0
    max_colors = 0
    p2_colors = []
    tally_errors = []
    prev_exp = {}

    for pi, p in enumerate(neg):
        cg = p.get("conflict_graph") or {}
        edges = cg.get("edges", 0)
        cut = cg.get("cut", 0)
        colors = cg.get("colors", 0)
        sum_edges += edges
        sum_cut += cut
        max_edges = max(max_edges, edges)
        max_colors = max(max_colors, colors)
        if pi > 0 and colors > 0:
            p2_colors.append(colors)
        if mode >= 0:
            if cut < 0 or cut > edges:
                tally_errors.append(f"{p['phase']}: invalid cut {cut} vs edges {edges}")
            if pi > 0 and mode == 0 and cut != edges:
                tally_errors.append(f"{p['phase']}: DSATUR cut {cut} != edges {edges}")
            if pi > 0 and mode >= 2 and colors > mode:
                tally_errors.append(f"{p['phase']}: colors {colors} > K={mode}")
            if not rep.get("stopped_early") and colors != p.get("batches", 0):
                tally_errors.append(f"{p['phase']}: colors {colors} != batches {p.get('batches')}")

        cols = p.get("net_columns") or []
        nets = p.get("nets") or []
        if cols and nets:
            ci = {c: i for i, c in enumerate(cols)}
            by_batch = collections.defaultdict(list)
            net_exp_sum = 0
            for row in sorted(nets, key=lambda r: r[ci["order"]]):
                e = row[ci["expansions"]] + row[ci["solo_expansions"]]
                nid = row[ci["net"]]
                win_a = max(1, (row[ci["x1"]] - row[ci["x0"]] + 1) * (row[ci["y1"]] - row[ci["y0"]] + 1))
                est = prev_exp.get(nid, win_a)
                net_exp_sum += e
                by_batch[row[ci["batch"]]].append((row[ci["order"]], nid, e, est))
            if net_exp_sum != p.get("expansions", 0):
                tally_errors.append(f"{p['phase']}: sum(net exp)={net_exp_sum} != phase exp={p.get('expansions')}")
            for g in by_batch.values():
                g_ord = [e for _, _, e, _ in g]
                g_lag = [e for _, _, e, _ in sorted(g, key=lambda t: (-t[3], t[0]))]
                span_8_ord += makespan(g_ord, 8, lpt=False)
                span_8_lag += makespan(g_lag, 8, lpt=False)
                span_8_lpt += makespan(g_ord, 8, lpt=True)
                span_inf += max(g_ord)
            for row in nets:
                prev_exp[row[ci["net"]]] = row[ci["expansions"]] + row[ci["solo_expansions"]]
        else:
            e = p.get("expansions", 0)
            span_8_ord += e
            span_8_lag += e
            span_8_lpt += e
            span_inf += e

    return {
        "passes": len(neg),
        "tot_exp": tot_exp,
        "neg_exp": neg_exp,
        "neg_batches": tot_batches,
        "avg_batch_size": round(tot_batched_nets / tot_batches, 2) if tot_batches else 0.0,
        "cg_edges_sum": sum_edges,
        "cg_cut_sum": sum_cut,
        "cg_cut_pct": round(100.0 * sum_cut / sum_edges, 1) if sum_edges else None,
        "cg_max_edges": max_edges,
        "cg_max_colors": max_colors,
        "cg_p2_colors": p2_colors,
        "pred_8w_ord": round(neg_exp / span_8_ord, 2) if span_8_ord else 0.0,
        "pred_8w_lag": round(neg_exp / span_8_lag, 2) if span_8_lag else 0.0,
        "pred_8w_lpt": round(neg_exp / span_8_lpt, 2) if span_8_lpt else 0.0,
        "pred_inf": round(neg_exp / span_inf, 2) if span_inf else 0.0,
        "stopped_early": bool(rep.get("stopped_early", False)),
        "workers": rep.get("workers"),
        "tally_errors": tally_errors,
    }


def find_variant_dir(root, label):
    for cand in (
        os.path.join(root, f"item12-stage1-{label}"),
        os.path.join(root, label),
        root,
    ):
        if os.path.isfile(os.path.join(cand, f"stage1-{label}.json")):
            return cand
    return None


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--in", dest="indir", required=True, help="Directory holding downloaded variant artifacts")
    ap.add_argument("--md", help="Write Markdown report here")
    ap.add_argument("--json", dest="out_json", help="Write combined JSON summary here")
    args = ap.parse_args()

    meta_by_var = {}
    rows_by_var = {}
    det_by_var = {}
    prof_by_var = {}

    for label, mode in VARIANTS:
        vdir = find_variant_dir(args.indir, label)
        if not vdir:
            continue
        meta_path = os.path.join(vdir, f"meta-{label}.json")
        if os.path.isfile(meta_path):
            meta_by_var[label] = load_json(meta_path)
        bench_rows = load_json(os.path.join(vdir, f"stage1-{label}.json"))
        rows_by_var[label] = {r["board"]: r for r in bench_rows}
        det_path = os.path.join(vdir, f"determinism-{label}.json")
        if os.path.isfile(det_path):
            det_by_var[label] = load_json(det_path)
        prof_by_var[label] = {}
        for rpath in glob.glob(os.path.join(vdir, "**", "*.route.json"), recursive=True):
            bname = os.path.basename(rpath)[:-len(".route.json")]
            prof_by_var[label][bname] = analyze_route_report(load_json(rpath), mode)

    base_rows = rows_by_var.get("default", {})
    base_prof = prof_by_var.get("default", {})

    summary = {
        "meta": meta_by_var,
        "determinism": det_by_var,
        "results": {},
        "validation_issues": [],
    }

    md = []
    md.append("# Item 12 Stage 1 Screen: Exact Copper Conflict-Graph K-Coloring")
    md.append("")
    md.append("> **Scope note:** This GitHub Actions run is a **5-board functional, chromatic-number, "
              "and expansion screen** (matched options: `--profile-nets --max-scratch-mb 8192 --conflict-color N`). "
              "Wall-clock speed verdicts are **not** claimed from a 5-board cloud subset; PC wall-clock timing "
              "across all 8 demos and all 21 KRT boards runs only after the coordinator grants the PC slot.")
    md.append("")

    if meta_by_var:
        sample = next(iter(meta_by_var.values()))
        md.append(f"- **Commit:** `{sample.get('head_sha', '?')}` (base `{sample.get('base_sha', '?')}`)")
        md.append(f"- **KiCad:** `{sample.get('kicad_version', '?')}` (`lfarrand/kicad-packages@{sample.get('kicad_packages_sha', '?')}`)")
        md.append(f"- **Compiler:** `{sample.get('compiler', '?')}`")
        md.append("")

    # Table 1: Per-board functional & expansion comparison
    md.append("## 1. Five-Board Functional, Stamp-Overlap Coloring, and Expansion Screen")
    md.append("")
    md.append("| Board | Variant | Routed (KiCad) | Δ Routed | New DRC | Passes | Total Exp | Exp vs Default | Neg Exp Ratio | Avg Batch | Max Colors | Cut % | Pred 8w Lag-LPT | Pred 8w Ora-LPT |")
    md.append("|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|")

    for board in BOARDS:
        short = SHORT.get(board, board)
        b_def = base_rows.get(board)
        p_def = base_prof.get(board)
        def_routed = (b_def.get("score") or {}).get("routed") if b_def and "error" not in b_def else None
        def_tot_exp = p_def.get("tot_exp") if p_def else None
        def_neg_exp = p_def.get("neg_exp") if p_def else None

        for label, mode in VARIANTS:
            r = (rows_by_var.get(label) or {}).get(board)
            p = (prof_by_var.get(label) or {}).get(board)
            if not r:
                md.append(f"| {short} | `{label}` | *missing* | | | | | | | | | | | |")
                summary["validation_issues"].append(f"{label}/{short}: missing bench result")
                continue
            if "error" in r or "score" not in r:
                err = r.get("error", "no score")
                md.append(f"| {short} | `{label}` | ERROR: {err[:40]} | | | | | | | | | | | |")
                summary["validation_issues"].append(f"{label}/{short}: {err}")
                continue
            sc = r["score"]
            routed = sc["routed"]
            conns = sc["connections"]
            d_routed = (routed - def_routed) if def_routed is not None else 0
            drc = len(r.get("new_violations", []))
            if drc > 0:
                summary["validation_issues"].append(f"{label}/{short}: {drc} new KiCad DRC violations")
            if (r.get("off_board") or {}).get("router_agrees") is False:
                summary["validation_issues"].append(f"{label}/{short}: off-board pad disagreement with KiCad")
            if p and p.get("stopped_early"):
                summary["validation_issues"].append(f"{label}/{short}: stopped_early=true")
            if p and p.get("tally_errors"):
                for e in p["tally_errors"]:
                    summary["validation_issues"].append(f"{label}/{short}: {e}")

            tot_exp = p["tot_exp"] if p else (r.get("router") or {}).get("expansions", 0)
            neg_exp = p["neg_exp"] if p else 0
            exp_ratio = (tot_exp / def_tot_exp) if (def_tot_exp and tot_exp) else None
            neg_ratio = (neg_exp / def_neg_exp) if (def_neg_exp and neg_exp) else None
            passes = p["passes"] if p else 0
            avg_b = p["avg_batch_size"] if p else 0.0
            max_c = p["cg_max_colors"] if p else 0
            cut_pct = f"{p['cg_cut_pct']:.1f}%" if (p and p["cg_cut_pct"] is not None) else "-"
            pred_lag = p["pred_8w_lag"] if p else 0.0
            pred_lpt = p["pred_8w_lpt"] if p else 0.0

            summary["results"].setdefault(label, {})[board] = {
                "routed": routed,
                "connections": conns,
                "delta_routed": d_routed,
                "new_drc": drc,
                "passes": passes,
                "tot_exp": tot_exp,
                "exp_vs_default": round(exp_ratio, 4) if exp_ratio is not None else None,
                "neg_exp": neg_exp,
                "neg_exp_vs_default": round(neg_ratio, 4) if neg_ratio is not None else None,
                "avg_batch_size": avg_b,
                "max_colors": max_c,
                "cut_pct": p["cg_cut_pct"] if p else None,
                "pred_8w_lag": pred_lag,
                "pred_8w_lpt": pred_lpt,
                "pred_8w_ord": p["pred_8w_ord"] if p else 0.0,
            }

            d_str = f"{d_routed:+d}" if label != "default" else "0"
            er_str = f"{exp_ratio:.3f}x" if exp_ratio is not None else "-"
            nr_str = f"{neg_ratio:.3f}x" if neg_ratio is not None else "-"
            md.append(
                f"| {short} | `{label}` | {routed}/{conns} | {d_str} | {drc} | {passes} | "
                f"{tot_exp:,} | {er_str} | {nr_str} | {avg_b:.1f} | {max_c} | {cut_pct} | {pred_lag:.2f}x | {pred_lpt:.2f}x |"
            )

    # Table 2: Sensitivity vs canonical 5.0x measured target on video
    md.append("")
    md.append("## 2. `video` Negotiation Speedup Sensitivity vs Canonical `5.0x` Measured Target")
    md.append("")
    md.append("The **`5.5x` predicted 8-worker lagged-LPT expansion speedup** is a **screening heuristic** "
              "(computed with an idealized list-scheduler proxy, not a `WorkerPool` simulator) — "
              "the canonical item 12 target remains **>= 5.0x measured negotiation wall-clock speedup on `video` "
              "at 8 threads vs 1 thread on Lee's PC** (with total expansions `<= 1.10x`, no fewer routed, `0` new DRC). "
              "The table below maps each variant's actual `video` predicted 8-worker lagged-LPT speedup (`E_8`) and "
              "negotiation expansion ratio (`R_neg` vs `default`) to its illustrative Amdahl wall-clock estimate "
              "`W_8(s) = 1 / (s + R_neg * (1 - s) / E_8)` across assumed serial fractions `s in {0%, 3%, 5%, 8%}`:")
    md.append("")
    md.append("| Variant | `R_neg` vs default | `E_8` (lag-LPT) | Heuristic (`E_8 >= 5.5x`) | Wall `s=0%` | Wall `s=3%` | Wall `s=5%` | Wall `s=8%` | Clears `5.0x` at `s=3%..5%`? |")
    md.append("|---|---:|---:|---|---:|---:|---:|---:|---|")
    for label, _ in VARIANTS:
        v = (summary["results"].get(label) or {}).get("video")
        if not v or not v.get("pred_8w_lag") or not v.get("neg_exp_vs_default"):
            md.append(f"| `{label}` | - | - | - | - | - | - | - | - |")
            continue
        e8 = v["pred_8w_lag"]
        rneg = v["neg_exp_vs_default"]
        ws = {s: 1.0 / (s + rneg * (1.0 - s) / e8) for s in (0.0, 0.03, 0.05, 0.08)}
        heur = "yes" if e8 >= 5.5 else "no"
        clears = "both" if ws[0.05] >= 5.0 else ("s=3% only" if ws[0.03] >= 5.0 else "no")
        md.append(
            f"| `{label}` | {rneg:.3f}x | {e8:.2f}x | {heur} | "
            f"{ws[0.0]:.2f}x | {ws[0.03]:.2f}x | {ws[0.05]:.2f}x | {ws[0.08]:.2f}x | {clears} |"
        )

    # Table 3: Determinism & Validation Checks
    md.append("")
    md.append("## 3. Determinism and Functional/Tally Validation")
    md.append("")
    for label, _ in VARIANTS:
        det = det_by_var.get(label)
        if not det:
            md.append(f"- `{label}` determinism: *not present*")
            summary["validation_issues"].append(f"{label}: missing determinism report")
            continue
        ok = det.get("ok", False)
        fails = det.get("failures") or []
        md.append(f"- `{label}` determinism (`pic_programmer`, `StickHub`, `interf_u`): "
                  f"{'PASS' if ok else 'FAIL: ' + '; '.join(fails)}")
        if not ok:
            summary["validation_issues"].append(f"{label}: determinism failed ({'; '.join(fails)})")

    if summary["validation_issues"]:
        md.append("")
        md.append("### Issues flagged")
        for issue in summary["validation_issues"]:
            md.append(f"- {issue}")
    else:
        md.append("")
        md.append("All functional, KiCad DRC, determinism, and `--profile-nets` / `conflict_graph` tally checks passed.")

    text = "\n".join(md) + "\n"
    print(text)
    if args.md:
        with open(args.md, "w", encoding="utf-8") as f:
            f.write(text)
    if args.out_json:
        with open(args.out_json, "w", encoding="utf-8") as f:
            json.dump(summary, f, indent=2)
            f.write("\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())
