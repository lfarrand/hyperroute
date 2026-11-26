# SPDX-License-Identifier: AGPL-3.0-or-later
"""Partition StudyPC elapsed window time by exact search mode and clipped layer-cell count."""
import argparse
from collections import Counter, defaultdict
import hashlib
import json
from pathlib import Path
from zipfile import ZipFile
from handoff_budget import source_windows
from mode_coverage import checked_windows
from path_exit_check import paths
from window_budget import oracle, reconcile, specialised_modes


def window_modes():
    with ZipFile(Path(__file__).with_name("m4-window-modes.zip")) as archive:
        lines = archive.read("checks/video-0-metal.log").decode().splitlines()
    return list(checked_windows(lines, source_windows()[0]))


def coverage(lines, phases, identities=None, modes=None, specialised=None, found=None):
    identities = oracle() if identities is None else identities
    modes = window_modes() if modes is None else modes
    specialised = specialised_modes() if specialised is None else specialised
    budget = reconcile(lines, identities, phases, specialised)
    clocks = (s for s in lines if s.startswith("hr_window_clock\t"))
    result = defaultdict(lambda: defaultdict(Counter))
    cuts = defaultdict(Counter)
    by_outcome = defaultdict(lambda: defaultdict(Counter))
    outcomes = [None] * len(identities) if found is None else found
    for (phase, identity), mode, special, line, success in zip(identities, modes, specialised, clocks, outcomes, strict=True):
        if (mode["phase"] != phase or mode["net"] != identity[0] or mode["count"] != identity[-1]
                or (identity[3]-identity[1]+1)*(identity[4]-identity[2]+1)*mode["layers"] != mode["cells"]):
            raise ValueError("mode and clock windows differ")
        label = "negotiation" if phase.startswith("negotiate ") else phase
        if label not in ("negotiation", "second chance"):
            continue
        full, coarse, suffix, nested_suffix = map(int, line.split("\t")[-1].split()[-4:])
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
            if size == "large":
                t["large_entry_or_suffix"] += eligible
            if special:
                t["special_entry_or_suffix"] += eligible

    for label, t in cuts.items():
        if (abs(t["entry_or_suffix"]/1e9-budget[label]["entry_or_suffix_s"]) > 1e-7
                or abs((t["all_coarse"]+t["all_fine"])/1e9-budget[label]["window_s"]) > 1e-7):
            raise ValueError("elapsed mode partition differs from full clock")
    return dict(budget=budget, modes=result, cut_ns=cuts, outcomes=by_outcome)

def original_outcomes():
    with ZipFile(Path(__file__).with_name("m4-path-only-exit.zip")) as archive:
        source = json.loads(archive.read("original-streams.json"))
        raw = archive.read(source["pathname"])
        if hashlib.sha256(raw).hexdigest() != source["sha256"]:
            raise ValueError("original CPU paths differ")
        summary = json.loads(archive.read("summary.json"))
        board_nodes, count = summary["board_nodes"], summary["original_windows"]
    return [bool(p) for p in paths(raw, count, board_nodes)]


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("report", type=Path)
    parser.add_argument("stderr", type=Path)
    args = parser.parse_args()
    report = json.loads(args.report.read_bytes())
    if report["workers"] != 1:
        raise ValueError("single-worker clock required")
    print(json.dumps(coverage(args.stderr.read_text().splitlines(), report["phases"], found=original_outcomes()), indent=2))
