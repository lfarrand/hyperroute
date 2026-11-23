# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Summarize serial endgame route calls from a successful ab_bench trace/off comparison."""
import argparse
import json
from pathlib import Path
from statistics import median


def endgame_phase(report):
    if report["stopped_early"]:
        raise ValueError("stopped run cannot estimate full-run overlap")
    phases = [p for p in report["phases"] if p["phase"] == "endgame"]
    if len(phases) != 1 or "endgame_attempts" not in phases[0]:
        raise ValueError("missing endgame trace: run with --profile-endgame")
    return phases[0]


def summarize_report(report):
    phase = endgame_phase(report)
    rows = phase["endgame_attempts"]
    seed_ns = whole_ns = route_overlap_ns = overlap_ns = expansions = pairs = seeded = 0
    for choice in rows:
        seed, whole = choice["seeded"], choice["whole"]
        kept = choice["kept"]
        if type(choice.get("net")) is not int or choice["net"] < 0 or type(choice.get("has_seed")) is not bool:
            raise ValueError("invalid endgame selection identity or seed flag")
        if (choice["has_seed"] != (seed is not None)
                or kept not in ("seeded", "whole", "trimmed", "removed")
                or (kept == "seeded") != (whole is None)
                or (kept in ("seeded", "trimmed") and seed is None)):
            raise ValueError("inconsistent endgame branch sequence")
        for work in (seed, whole):
            if work is not None:
                for key in ("route_ns", "expansions"):
                    if type(work[key]) is not int or work[key] < 0:
                        raise ValueError(f"invalid {key}")
                expansions += work["expansions"]
        if seed is not None:
            seeded += 1
            seed_ns += seed["route_ns"]
        if whole is not None:
            whole_ns += whole["route_ns"]
        interval = choice.get("seed_to_fallback_ns")
        if seed is not None and whole is not None:
            if type(interval) is not int or interval < seed["route_ns"]:
                raise ValueError("missing or invalid seed-to-fallback launch interval")
            pairs += 1
            route_overlap_ns += min(seed["route_ns"], whole["route_ns"])
            overlap_ns += min(interval, whole["route_ns"])
        elif interval is not None:
            raise ValueError("seed-to-fallback interval without a fallback pair")
    if expansions != phase["expansions"]:
        raise ValueError("recorded route expansions do not sum to the endgame total")
    return {"selections": len(rows), "seeded_calls": seeded, "fallback_pairs": pairs,
            "phase_expansions": expansions, "endgame_s": phase["seconds"],
            "seed_route_ns": seed_ns, "whole_route_ns": whole_ns,
            "route_only_overlap_ns": route_overlap_ns, "ideal_overlap_upper_ns": overlap_ns}


def summarize_cleanup(phase):
    """Replay actual commits; model one whole-board snapshot ahead among the visited eligible nets."""
    counts = {}
    attempts = rollbacks = route_ns = rollback_ns = expansions = restored = 0
    commits = invalidated = 0
    last_commit_boxes = ()
    intersecting_windows = 0
    signature = []
    for choice in phase["cleanup_choices"]:
        outcome = choice["outcome"]
        if choice["revision"] != commits or type(choice["net"]) is not int or choice["net"] < 0:
            raise ValueError("invalid clean-up selection or revision")
        counts[outcome] = counts.get(outcome, 0) + 1
        skipped = outcome in ("empty", "no_vias", "conflicted")
        if not skipped and outcome not in ("committed", "lost_connections", "no_improvement", "new_conflict"):
            raise ValueError(f"unknown clean-up outcome: {outcome}")
        if skipped != ("expansions" not in choice):
            raise ValueError("clean-up outcome disagrees with attempted work")
        # Durations are machine observations. All other fields describe the serial decision.
        signature.append({k: v for k, v in choice.items() if k not in ("route_ns", "rollback_ns")})
        if skipped:
            continue
        for k in ("expansions", "route_ns", "rollback_ns", "refreshed_conflicts"):
            if type(choice[k]) is not int or choice[k] < 0:
                raise ValueError(f"invalid clean-up {k}")
        attempts += 1
        expansions += choice["expansions"]
        route_ns += choice["route_ns"]
        # A read window recorded after the commit can show spatial overlap, but cannot
        # predict the search window or decisions on the pre-commit board.
        if last_commit_boxes:
            invalidated += 1
            x0, y0, x1, y1 = choice["search_window"]
            intersecting_windows += any(max(x0, a) <= min(x1, c) and max(y0, b) <= min(y1, d)
                                        for a, b, c, d in last_commit_boxes)
        last_commit_boxes = ()
        if outcome == "committed":
            last_commit_boxes = (choice["old_box"], choice["proposed_box"])
            if choice["rollback_ns"]:
                raise ValueError("committed clean-up has rollback time")
            commits += 1
        else:
            rollbacks += 1
            rollback_ns += choice["rollback_ns"]
            restored += choice["refreshed_conflicts"]
    if expansions != phase["expansions"]:
        raise ValueError("clean-up attempts do not account for the phase expansions")
    return ({"outcomes": counts, "attempts": attempts, "commits": commits, "rollbacks": rollbacks,
             "expansions": expansions, "route_ns": route_ns, "rollback_ns": rollback_ns,
             "neighbor_counts_restored": restored, "phase_s": phase["seconds"],
             "prior_commit_boxes_intersecting_next_eligible_window_pairs": intersecting_windows,
             "modeled_one_ahead": {"adjacent_eligible_pairs": max(0, attempts - 1),
                                   "stale_whole_board_snapshots": invalidated}}, signature)


def existing_crew(report):
    crew = report["work"]["crew_profile"]
    for field in ("final_wait_ns", "phase_drain_sum_ns", "preparing_at_final_wait", "cancelled_queued", "cancelled_active",
                  "discarded_done", "cancel_to_done_sum_ns"):
        if type(crew[field]) is not int or crew[field] < 0:
            raise ValueError(f"invalid crew {field}")
    replicas = crew["replicas"]
    if sum(r["prepared"] for r in replicas) != report["work"]["spec_replicas"]:
        raise ValueError("crew prepared count differs from the work report")
    for r in replicas:
        if crew["pages_tracked"] and not 0 <= max(r["peak_by_array"].values(), default=0) <= r["peak_page_bytes"]:
            raise ValueError("replica named-array peak exceeds its page-pool peak")
    return dict(crew, discarded_expansions_by_phase={
        p["phase"]: p["speculation"]["wasted_expansions"] for p in report["phases"]
        if p["phase"] in ("second chance", "repair", "cleanup second chance")})


def summarize_sweep(directory, require_residual=False):
    summary = json.loads((directory / "summary.json").read_text(encoding="utf-8"))
    if (set(summary["variants"]) != {"trace", "off"} or not summary["require_identical"]
            or summary["failures"] or summary["differences"]):
        raise ValueError("need a successful trace/off --require-identical comparison")
    results = {}
    work_by_board = {}
    attempts_by_board = {}
    cleanup_by_board = {}
    residual_by_board = {}
    expected = {(board, r, v) for board in summary["boards"]
                for r in range(1, summary["rounds"] + 1) for v in ("off", "trace")}
    for row in summary["runs"]:
        board, r, variant = row["board"], row["round"], row["variant"]
        key = (board, r, variant)
        if key not in expected or row["stopped_early"]:
            raise ValueError(f"unexpected, duplicate or stopped run: {key}")
        expected.remove(key)
        report = json.loads((directory / f"r{r}_{variant}" / f"{board}.json").read_text(encoding="utf-8"))
        fields = ("expansions", "searches", "connections_routed", "connections", "stopped_early")
        if any(row[k] != report[k] for k in fields) or report["seconds"] != row["router_seconds"]:
            raise ValueError(f"report differs from A/B record: {key}")
        work = [(p["phase"], p["expansions"], p["searches"]) for p in report["phases"]]
        if work != work_by_board.setdefault(board, work):
            raise ValueError(f"phase work differs between runs: {key}")
        if variant == "trace":
            measurement = summarize_report(report)
            attempts = [(c["net"], c["has_seed"], c["kept"],
                         None if c["seeded"] is None else c["seeded"]["expansions"],
                         None if c["whole"] is None else c["whole"]["expansions"])
                        for c in endgame_phase(report)["endgame_attempts"]]
            if attempts != attempts_by_board.setdefault(board, attempts):
                raise ValueError(f"ordered endgame attempts differ between trace rounds: {key}")
            crew = report.get("work", {}).get("crew_profile")
            has_residual = crew is not None
            if has_residual != residual_by_board.setdefault(board, has_residual) or (require_residual and not has_residual):
                raise ValueError(f"missing or mixed residual profile: {key}")
            if has_residual:
                cleanups = [p for p in report["phases"] if p["phase"] == "cleanup"]
                if len(cleanups) != 1 or "cleanup_choices" not in cleanups[0]:
                    raise ValueError(f"missing clean-up phase or choices: {key}")
                measurement["cleanup"], choices = summarize_cleanup(cleanups[0])
                if choices != cleanup_by_board.setdefault(board, choices):
                    raise ValueError(f"ordered clean-up choices differ between trace rounds: {key}")
                measurement["existing_crew"] = existing_crew(report)
            results.setdefault(board, {})[r] = measurement
        elif ("crew_profile" in report.get("work", {})
              or any("endgame_attempts" in p or "cleanup_choices" in p for p in report["phases"])):
            raise ValueError(f"off control contains a trace: {key}")
    if expected or not results:
        raise ValueError("incomplete A/B run matrix")
    boards = {}
    for board, rounds in sorted(results.items()):
        values = [row["ideal_overlap_upper_ns"] for row in rounds.values()]
        boards[board] = {"rounds": rounds, "ideal_overlap_upper_ns":
                         {"min": min(values), "median": median(values), "max": max(values)}}
    return boards


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("sweep", type=Path, help="ab_bench output directory with summary.json and r*_trace")
    parser.add_argument("--require-residual", action="store_true", help="require clean-up and crew traces for every board")
    args = parser.parse_args()
    try:
        boards = summarize_sweep(args.sweep, require_residual=args.require_residual)
    except (OSError, ValueError, KeyError, TypeError) as error:
        parser.exit(1, f"{args.sweep}: {error}\n")
    print(json.dumps(boards, indent=2))


if __name__ == "__main__":
    main()
