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


def trace_for(phases, *, upper_bound=False):
    """S14 dropped the coarse counter. Only its inclusive upper bound is available."""
    passes = []
    for i, p in enumerate(phases, 1):
        total = p["expansions"]
        coarse = 0 if upper_bound else p["coarse_expansions"]
        if (p["phase"] != f"negotiate {i}" or not 0 <= coarse <= total
                or p["conflict_nets"] < 0):
            raise ValueError(f"invalid negotiation pass {i}")
        passes.append(dict(p, expansions=total - coarse))
    if not 1 <= len(passes) <= 40:
        raise ValueError("invalid pass count")
    return tp.extract_pass_trace({"phases": passes})


def decision(trace, limit, *, wide_batch=False):
    # A zero multiplier in a price rule would stop at the first nonzero window.
    if wide_batch or limit == 0:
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
    predicted = decision(baseline, LIMIT)
    stop = predicted["stop_pass"]
    if current["total_passes"] != stop or on["passes"] != off["passes"][:stop]:
        raise ValueError("different negotiation prefixes")
    later = [dict(pass_number=p["pass"], best=p["best_conflict_nets"])
             for p in baseline["passes"][stop:] if p["delta_best_conflicts"]]
    return dict(tiles=size, reason=predicted["reason"], stop_pass=stop,
                disabled_passes=baseline["total_passes"], windows=windows(baseline),
                later_best_improvements=later,
                fine_negotiation_expansions_saved=predicted["neg_expansions_saved"],
                total_expansions_saved=off["expansions"] - on["expansions"],
                router_connections_lost=off["connections_routed"] - on["connections_routed"],
                kicad_connections_lost=off["score"]["routed"] - on["score"]["routed"])


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("pair", nargs="?", type=Path, help="omit for the S14 upper bounds")
    args = parser.parse_args()
    result = compare(json.loads(args.pair.read_text(encoding="utf-8"))) if args.pair else saved_screen()
    print(json.dumps(result, indent=2))
