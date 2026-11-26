# SPDX-License-Identifier: AGPL-3.0-or-later
"""Reconcile a single-worker video clock trace and price the fine-search suffix."""
import argparse
import json
from collections import defaultdict
from pathlib import Path
from zipfile import ZipFile

from long_windows import read_windows


def oracle():
    path = Path(__file__).resolve().parent.parent / "indexed-search/m4-video-batches.zip"
    with ZipFile(path) as archive:
        lines = archive.read("checks/video-0-metal.log").decode().splitlines()
        phases = json.loads(archive.read("checks/video-0-metal.json"))["phases"]
        verified = read_windows(lines, phases)
        total = json.loads(archive.read("span.json"))["trace"]["searches"]
    # Preserve global order even if a phase label occurs again later.
    identities = []
    cursors = defaultdict(int)
    for line in lines:
        if line.startswith("hr_window_phase\t"):
            _, phase, _ = line.split("\t")
            entry = verified[phase][cursors[phase]]
            cursors[phase] += 1
            identities.append((phase, tuple(map(int, entry[:-1]))))
    if len(identities) != total:
        raise ValueError("original window count differs")
    return identities


def reconcile(lines, identities, phases):
    clocks = (line for line in lines if line.startswith("hr_window_clock\t"))
    prior = {}
    totals = defaultdict(lambda: dict(windows=0, fine_pops=0, window_ns=0, coarse_ns=0, fine_suffix_ns=0,
                                      entry_or_suffix_ns=0, entry_starts=0, suffix_starts=0))
    for line, expected in zip(clocks, identities, strict=True):
        _, phase, data = line.split("\t")
        *identity, full, coarse, suffix, coarse_suffix = map(int, data.split())
        if (phase, tuple(identity)) != expected:
            raise ValueError(f"window identity or count differs in {phase}")
        pops = identity[-1]
        if not (0 <= coarse_suffix <= suffix <= full and coarse_suffix <= coarse <= full
                and coarse - coarse_suffix <= full - suffix):
            raise ValueError("inconsistent nested clocks")
        if pops <= 8192 and suffix:
            raise ValueError("suffix present before pop 8193")
        t = totals[phase]
        t["windows"] += 1
        t["fine_pops"] += pops
        t["window_ns"] += full
        t["coarse_ns"] += coarse
        t["fine_suffix_ns"] += suffix - coarse_suffix
        family = "negotiation" if phase.startswith("negotiate ") else phase
        key = (family, *identity[:-1])
        start_at_entry = prior.get(key, 0) > 8192
        prior[key] = pops
        t["entry_or_suffix_ns"] += full - coarse if start_at_entry else suffix - coarse_suffix
        t["entry_starts"] += int(start_at_entry)
        t["suffix_starts"] += int(not start_at_entry and pops > 8192)

    groups = defaultdict(lambda: defaultdict(int))
    for p in phases:
        name = p["phase"]
        t = totals.pop(name, {})
        if t.get("fine_pops", 0) != p["expansions"] - p["coarse_expansions"]:
            raise ValueError(f"reported fine work differs in {name}")
        label = "negotiation" if name.startswith("negotiate ") else name
        if label in ("negotiation", "second chance"):
            g = groups[label]
            g["phase_s"] += p["seconds"]
            for k in ("window_ns", "coarse_ns", "fine_suffix_ns", "entry_or_suffix_ns"):
                g[k.removesuffix("_ns") + "_s"] += t.get(k, 0) / 1e9
            for k in ("entry_starts", "suffix_starts"):
                g[k] += t.get(k, 0)
    if totals or set(groups) != {"negotiation", "second chance"}:
        raise ValueError("unmatched phase")
    groups["combined"] = {k: groups["negotiation"][k] + groups["second chance"][k]
                          for k in groups["negotiation"]}
    for g in groups.values():
        phase, suffix = g["phase_s"], g["fine_suffix_s"]
        if phase <= 0 or g["window_s"] > phase + 0.001:
            raise ValueError("windows exceed single-worker phase clock")
        g["outside_windows_s"] = phase - g["window_s"]
        g["other_window_s"] = g["window_s"] - g["coarse_s"] - suffix
        # Hold all other measured time fixed and charge any integration costs to the suffix.
        g["suffix_speedup_to_halve_phase"] = suffix / (suffix - phase / 2) if suffix > phase / 2 else None
        eligible = g["entry_or_suffix_s"]
        g["entry_or_suffix_speedup_to_halve_phase"] = eligible / (eligible - phase / 2) if eligible > phase / 2 else None
        # Include short starts in the cost of placement. A deficit survives even free setup.
        headroom = eligible * (2 / 3) - phase / 2
        starts = g["entry_starts"] + g["suffix_starts"]
        g["setup_budget_s_at_3x_search"] = headroom
        g["mean_setup_budget_us_at_3x_search"] = 1e6 * headroom / starts if starts else None
    return groups


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("report", type=Path)
    parser.add_argument("stderr", type=Path)
    args = parser.parse_args()
    report = json.loads(args.report.read_bytes())
    if report["workers"] != 1:
        raise ValueError("only a single worker has additive window clocks")
    print(json.dumps(reconcile(args.stderr.read_text().splitlines(), oracle(), report["phases"]), indent=2))
