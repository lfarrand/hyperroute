# SPDX-License-Identifier: AGPL-3.0-or-later
"""Partition StudyPC elapsed window time by exact search mode and clipped layer-cell count."""
import argparse
from collections import Counter, defaultdict
import hashlib
import json
from pathlib import Path
from zipfile import ZipFile
from activation_stages import observed, split_clock
from handoff_budget import source_windows
from mode_coverage import checked_windows
from path_exit_check import paths
from window_budget import oracle, reconcile, specialised_modes


def window_modes():
    with ZipFile(Path(__file__).with_name("m4-window-modes.zip")) as archive:
        lines = archive.read("checks/video-0-metal.log").decode().splitlines()
    return list(checked_windows(lines, source_windows()[0]))


def backward_budget(headroom_s, stages_ns):
    """Integration budget after a 3× eligible search and a faster backward heuristic."""
    block, fine, mixed = (stages_ns[name] / 1e9 for name in ("block_only", "fine_only", "mixed"))
    total = block + fine + mixed
    required = 1.0
    if headroom_s < 0:
        remaining = total + headroom_s
        required = total / remaining if remaining > 0 else None
    return dict(
        required_all_backward_speedup=required,
        headroom_s_with_2x_backward=headroom_s + total / 2,
        headroom_s_with_2x_block_lower=headroom_s + block / 2,
        headroom_s_with_2x_block_upper=headroom_s + (block + mixed) / 2,
    )


def coverage(lines, phases, identities=None, modes=None, specialised=None, found=None, activations=None):
    identities = oracle() if identities is None else identities
    modes = window_modes() if modes is None else modes
    specialised = specialised_modes() if specialised is None else specialised
    budget = reconcile(lines, identities, phases, specialised)
    clocks = (s for s in lines if s.startswith("hr_window_clock\t"))
    result = defaultdict(lambda: defaultdict(Counter))
    cuts = defaultdict(Counter)
    by_outcome = defaultdict(lambda: defaultdict(Counter))
    stage_ns = defaultdict(Counter)
    if activations is not None and len(activations) != len(modes):
        raise ValueError("activation trace length differs")
    outcomes = [None] * len(identities) if found is None else found
    for (phase, identity), mode, special, line, success in zip(identities, modes, specialised, clocks, outcomes, strict=True):
        if (mode["phase"] != phase or mode["net"] != identity[0] or mode["count"] != identity[-1]
                or (identity[3]-identity[1]+1)*(identity[4]-identity[2]+1)*mode["layers"] != mode["cells"]):
            raise ValueError("mode and clock windows differ")
        label = "negotiation" if phase.startswith("negotiate ") else phase
        full, coarse, suffix, nested_suffix = map(int, line.split("\t")[-1].split()[-4:])
        if activations is not None:
            stage_ns[label].update(split_clock(activations[mode["ordinal"]], coarse, nested_suffix))
        if label not in ("negotiation", "second chance"):
            continue
        fine = full-coarse
        after = suffix-nested_suffix
        late = mode["count"] > 8192
        size = "large" if mode["cells"] > 524288 else "fits"
        field = {-1: "no legal goal", 0: "fixed", 1: "adaptive"}[mode["adaptive"]]
        result[label][f"{size}, {field}"].update(windows=1, pops=mode["count"], full_ns=full,
                                                 coarse_ns=coarse, exclusive_ns=fine, exclusive_suffix_ns=after)
        if success is not None:
            by_outcome[label]["success" if success else "failure"].update(
                windows=1, pops=mode["count"], full_ns=full, coarse_ns=coarse,
                exclusive_ns=fine, exclusive_suffix_ns=after)
        t = cuts[label]
        t["all_fine"] += fine
        t["all_coarse"] += coarse
        if size == "large":
            t["large_fine"] += fine
            t["large_coarse"] += coarse
        if field == "adaptive":
            t["adaptive_fine"] += fine
            t["adaptive_coarse"] += coarse
        if mode["predicted"] or late:
            eligible = fine if mode["predicted"] else after
            t["entry_or_suffix"] += eligible
            t["eligible_pops"] += mode["count"] if mode["predicted"] else mode["count"]-8192
            if size == "large":
                t["large_entry_or_suffix"] += eligible
            if special:
                t["special_entry_or_suffix"] += eligible

    for label, t in cuts.items():
        if (abs(t["entry_or_suffix"]/1e9-budget[label]["entry_or_suffix_s"]) > 1e-7
                or abs((t["all_coarse"]+t["all_fine"])/1e9-budget[label]["window_s"]) > 1e-7):
            raise ValueError("elapsed mode partition differs from full clock")
    limits = {}
    for label in ("negotiation", "second chance"):
        t = cuts[label]
        eligible = t.pop("eligible_pops", 0)
        allowance = t["entry_or_suffix"] - budget[label]["phase_s"] * 5e8
        limits[label] = dict(eligible_pops=eligible, signed_total_ns_for_replacement=allowance,
                             ns_per_eligible_pop=allowance/eligible if eligible else None)
        if activations is not None:
            limits[label].update(backward_budget(budget[label]["setup_budget_s_at_3x_search"], stage_ns[label]))
    return dict(budget=budget, modes=result, cut_ns=cuts, outcomes=by_outcome,
                replacement_limits=limits, activation_ns=stage_ns)


def original_outcomes():
    with ZipFile(Path(__file__).with_name("m4-path-only-exit.zip")) as archive:
        source = json.loads(archive.read("original-streams.json"))
        raw = archive.read(source["pathname"])
        if hashlib.sha256(raw).hexdigest() != source["sha256"]:
            raise ValueError("original CPU paths differ")
        summary = json.loads(archive.read("summary.json"))
        board_nodes, count = summary["board_nodes"], summary["original_windows"]
    return [bool(p) for p in paths(raw, count, board_nodes)]


def original_activations(modes):
    with ZipFile(Path(__file__).with_name("m4-activation-stages.zip")) as z:
        lines = z.read("audit/checks/video-0-metal.log").decode().splitlines()
    if list(checked_windows(lines, source_windows()[0])) != modes:
        raise ValueError("activation modes differ from original ordered search trace")
    return observed(lines, modes)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("report", type=Path)
    parser.add_argument("stderr", type=Path)
    args = parser.parse_args()
    report = json.loads(args.report.read_bytes())
    if report["workers"] != 1:
        raise ValueError("single-worker clock required")
    modes = window_modes()
    print(json.dumps(coverage(args.stderr.read_text().splitlines(), report["phases"], modes=modes,
                              found=original_outcomes(), activations=original_activations(modes)), indent=2))
