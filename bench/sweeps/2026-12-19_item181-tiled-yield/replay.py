# SPDX-License-Identifier: AGPL-3.0-or-later
"""Item 181. Replay the sequential stop on synthetic tiled video. No router calls."""
import argparse
import json
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / "tools"))
import tail_pricing as tp  # noqa: E402

S14 = ROOT / "bench/sweeps/2026-12-15_s14-tiled-video-two-level/results.json"
SIZES = (2, 4, 8, 16)
LIMIT = 40_000_000
POOL = 65_000_000
COMMON = ["--no-wide-batch", "--threads", "32", "--max-iterations", "40",
          "--stall-iterations", "6", "--profile-budget", "--progress", "--yield-stop-exp"]


THRESHOLDS = (20_000_000, 25_000_000, 30_000_000, 40_000_000, 50_000_000, 60_000_000, 80_000_000, 100_000_000)


def trace_for(phases, *, upper_bound=False):
    """S14 omitted the coarse counter. Only its inclusive upper bound is available."""
    passes = []
    for i, p in enumerate(phases, 1):
        total = p["expansions"]
        coarse = 0 if upper_bound else p["coarse_expansions"]
        if (p["phase"] != f"negotiate {i}" or not 0 <= coarse <= total
                or p["conflict_nets"] < 0):
            raise ValueError(f"invalid negotiation pass {i}")
        entry = dict(p)
        if upper_bound:
            entry["coarse_expansions"] = 0
        passes.append(entry)
    if not 1 <= len(passes) <= 40:
        raise ValueError("invalid pass count")
    return tp.extract_pass_trace({"phases": passes})


def decision(trace, limit, *, wide_batch=False):
    if wide_batch:
        rule = tp.StopRule("no_yield", "max_passes")
    else:
        rule = tp.StopRule("sequential", "window_exp_per_cleared",
                           window=4, min_pass=10, max_exp_per_cleared=limit)
    return tp.simulate_stop_rule(trace, rule)


def windows(trace):
    rows = tp.build_yield_curve(trace, window=4)["passes"]
    return [dict(first_pass=p["pass"] - 3, last_pass=p["pass"],
                 previous_best=rows[p["pass"] - 5]["best_conflict_nets"],
                 best=p["best_conflict_nets"], cleared=p["window_cleared"],
                 expansions=p["window_expansions"],
                 window_effective_exp_per_cleared=p["window_effective_exp_per_cleared"])
            for p in rows[9:]]


def saved_screen():
    """Use the pre-S12 sequential binary only. Keep global guidance separate."""
    data = json.loads(S14.read_text(encoding="utf-8"))
    if data["provenance"]["commit"] != "7e99333f":
        raise ValueError("unexpected S14 source")
    results = []
    for n in SIZES:
        board = f"video-{n}x"
        for arm in (["default", "global_route"] if n == 2 else ["global_route"]):
            run, = [r for r in data["runs"] if r["board"] == board and r["arm"] == arm]
            args = (["--global-route"] if arm == "global_route" else []) + ["--threads", "32"]
            if (run["args"] != args or run["stopped_early"] or run["timed_out"]
                    or run["returncode"] not in (0, 2)
                    or run["iterations"] != len(run["negotiate_passes"])):
                raise ValueError(f"unexpected S14 run for {board}")
            t = trace_for(run["negotiate_passes"], upper_bound=True)
            possible = decision(t, LIMIT)
            first = possible["stop_pass"]
            results.append(dict(board=board, args=args, passes=t["total_passes"],
                                first_possible_window=windows(t)[first - 10]
                                if possible["reason"] == "marginal_yield" else None,
                                final_best=t["passes"][-1]["best_conflict_nets"]))
    return {"source": "S14 7e99333f, KiCad 10.0.8, synthetic tiled video",
            "scope": "Sequential only. Inclusive upper bounds. No observed yield stops.",
            "runs": results}


def check_arm(arm, limit, connections):
    if arm["args"] != COMMON + [str(limit)] or arm["yield_stop_exp"] != limit:
        raise ValueError("unexpected routing mode or threshold")
    if (arm["stopped_early"] or arm["iterations"] != len(arm["passes"])
            or arm["pool"] != POOL or arm["connections"] != connections
            or arm["score"]["connections"] != connections or arm["new_violations"] != 0):
        raise ValueError("incomplete run, unequal budget, wrong board or DRC regression")
    t = trace_for(arm["passes"])
    actual = decision(t, limit)
    count = t["total_passes"]
    note = f"negotiation stopped after {count} passes on marginal yield"
    expected = [note] if actual["reason"] == "marginal_yield" else []
    if (actual["stop_pass"] != count or arm["yield_notes"] != expected
            or (count < 40 and actual["reason"] == "baseline_end")):
        raise ValueError("report disagrees with the replay")
    return t


def compare(pair):
    size = pair["tiles"]
    if size not in SIZES or pair["kicad"] != "10.0.9":
        raise ValueError("wrong size or KiCad version")
    on, off = pair["current"], pair["disabled"]
    current = check_arm(on, LIMIT, 1458 * size)
    baseline = check_arm(off, 0, 1458 * size)
    disabled_stop = decision(baseline, 0)
    predicted = decision(baseline, LIMIT)
    stop = predicted["stop_pass"]
    if current["total_passes"] != stop or on["passes"] != off["passes"][:stop]:
        raise ValueError("different negotiation prefixes")
    win = windows(baseline)
    stop_win = win[stop - 10] if predicted["reason"] == "marginal_yield" else None
    peak_win = max(win, key=lambda w: w["window_effective_exp_per_cleared"]) if win else None
    later = [dict(pass_number=p["pass"], best=p["best_conflict_nets"])
             for p in baseline["passes"][stop:] if p["delta_best_conflicts"]]
    counterfactuals = []
    for threshold in THRESHOLDS:
        sim = decision(baseline, threshold)
        counterfactuals.append(dict(
            threshold=threshold,
            stop_pass=sim["stop_pass"],
            reason=sim["reason"],
            fine_negotiation_expansions_saved=sim["fine_neg_expansions_saved"],
        ))
    return dict(tiles=size, reason=predicted["reason"], stop_pass=stop,
                disabled_passes=baseline["total_passes"],
                disabled_reason=disabled_stop["reason"],
                final_disabled_best=baseline["passes"][-1]["best_conflict_nets"],
                stop_window=stop_win, peak_window=peak_win,
                windows=win, later_best_improvements=later,
                fine_negotiation_expansions_saved=predicted["fine_neg_expansions_saved"],
                negotiation_expansions_saved=predicted["neg_expansions_saved"],
                total_expansions_saved=off["expansions"] - on["expansions"],
                router_connections_lost=off["connections_routed"] - on["connections_routed"],
                kicad_connections_lost=off["score"]["routed"] - on["score"]["routed"],
                counterfactuals=counterfactuals)


def summarize_all(folder=None):
    base = Path(__file__).resolve().parent if folder is None else Path(folder)
    rows = []
    tot_conns = tot_cur_routed = tot_dis_routed = 0
    tot_cur_exp = tot_dis_exp = tot_fine_saved = 0
    for size in SIZES:
        pair = json.loads((base / f"video-{size}x.json").read_text(encoding="utf-8"))
        comp = compare(pair)
        on, off = pair["current"], pair["disabled"]
        tot_conns += on["connections"]
        tot_cur_routed += on["score"]["routed"]
        tot_dis_routed += off["score"]["routed"]
        tot_cur_exp += on["expansions"]
        tot_dis_exp += off["expansions"]
        tot_fine_saved += comp["fine_negotiation_expansions_saved"]
        rows.append(dict(
            board=f"video-{size}x",
            tiles=size,
            connections=on["connections"],
            stop_pass=comp["stop_pass"],
            reason=comp["reason"],
            disabled_passes=comp["disabled_passes"],
            disabled_reason=comp["disabled_reason"],
            stop_window=comp["stop_window"],
            peak_window=comp["peak_window"],
            final_disabled_best=comp["final_disabled_best"],
            later_best_improvements=comp["later_best_improvements"],
            current_routed_kicad=on["score"]["routed"],
            disabled_routed_kicad=off["score"]["routed"],
            kicad_connections_lost=comp["kicad_connections_lost"],
            router_connections_lost=comp["router_connections_lost"],
            current_total_expansions=on["expansions"],
            disabled_total_expansions=off["expansions"],
            fine_negotiation_expansions_saved=comp["fine_negotiation_expansions_saved"],
            total_expansions_saved=comp["total_expansions_saved"],
            new_violations_current=on["new_violations"],
            new_violations_disabled=off["new_violations"],
            counterfactuals=comp["counterfactuals"],
        ))
    return dict(
        kicad="10.0.9",
        threshold=LIMIT,
        pool=POOL,
        timing_claims_excluded=True,
        recommendation="retain_40M",
        boards=rows,
        totals=dict(
            connections=tot_conns,
            current_routed_kicad=tot_cur_routed,
            disabled_routed_kicad=tot_dis_routed,
            kicad_connections_lost=tot_dis_routed - tot_cur_routed,
            current_total_expansions=tot_cur_exp,
            disabled_total_expansions=tot_dis_exp,
            fine_negotiation_expansions_saved=tot_fine_saved,
            total_expansions_saved=tot_dis_exp - tot_cur_exp,
            new_violations_current=sum(r["new_violations_current"] for r in rows),
            new_violations_disabled=sum(r["new_violations_disabled"] for r in rows),
        ),
    )


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("pair", nargs="?", type=Path, help="omit for the S14 upper bounds")
    parser.add_argument("--summary", action="store_true", help="replay all four saved tiled-video pairs")
    args = parser.parse_args()
    if args.summary:
        result = summarize_all()
    elif args.pair:
        result = compare(json.loads(args.pair.read_text(encoding="utf-8")))
    else:
        result = saved_screen()
    print(json.dumps(result, indent=2))
