# SPDX-License-Identifier: AGPL-3.0-or-later
"""Price fine-search coverage by routing mode at the causal net-fallback placements."""
from collections import Counter, defaultdict
from hashlib import sha256
import json
from pathlib import Path
from zipfile import ZipFile

from handoff_budget import source_windows
from mode_coverage import checked_windows
from placement_cost import entry_choices
from search_mode_counts import count_modes
from window_budget import oracle, reconcile


def mode_name(mode, selected):
    if selected:
        return {1: "soft corridor", 2: "penalised forbid"}[selected]
    if mode["disk"] != 1 or mode["neck"] or mode["count_dom"]:
        return "wide, necked or dominance-counted"
    if mode["hard"]:
        if mode["forbid"] or mode["penalised"]:
            return "other single-cell"
        return "hard corridor" if mode["corr"] else "hard open"
    if mode["penalised"] and mode["corr"] and mode["forbid"]:
        return "penalised corridor and forbid"
    if not any(mode[k] for k in ("penalised", "corr", "forbid")):
        return "soft open"
    return "other single-cell"


def group_windows(identities, modes, selections, clocks):
    groups = defaultdict(lambda: defaultdict(Counter))
    for (phase, choices), (_, identity), mode, selected, line in zip(
            entry_choices(identities), identities, modes, selections, clocks, strict=True):
        if phase not in ("negotiation", "second chance"):
            continue
        _, phase_name, fields = line.split("\t")
        *actual, full, coarse, suffix, nested = map(int, fields.split())
        if tuple(actual) != identity or mode["phase"] != phase_name or mode["count"] != identity[-1]:
            raise ValueError("clock and route mode differ")
        at_entry = choices["net fallback"]
        late = not at_entry and mode["count"] > 8192
        eligible = full - coarse if at_entry else suffix - nested
        pops = mode["count"] if at_entry else max(0, mode["count"] - 8192)
        g = groups[phase][mode_name(mode, selected)]
        g.update(windows=1, entries=int(at_entry), checkpoints=int(late),
                 eligible_pops=pops, eligible_ns=eligible)
    return groups


def allowances(groups, phase_s, block_ns):
    # The two accelerated intervals are disjoint. Use only unambiguous block-grid time.
    total = sum(g["eligible_ns"] for g in groups.values())
    def headroom(ns):
        return ns * (2 / 3) / 1e9 + block_ns / 2e9 - phase_s / 2
    special = sum(g["eligible_ns"] for name, g in groups.items() if name in ("soft corridor", "penalised forbid"))
    open_windows = sum(g["eligible_ns"] for name, g in groups.items() if name in ("soft open", "hard open"))
    return dict(all_s=headroom(total), specialised_only_s=headroom(special),
                specialised_plus_open_s=headroom(special + open_windows),
                without_mode_s={name: headroom(total-g["eligible_ns"]) for name, g in groups.items()})


def study():
    root = Path(__file__).resolve().parent
    reference = source_windows()[0]
    ids = oracle()
    with ZipFile(root/"studypc-search-modes-checks.zip") as z:
        lines = z.read("audit/checks/video-0-hip.log").decode().splitlines()
        modes = list(checked_windows(lines, reference))
        counts = count_modes(lines, [stream for _, stream in reference])
        if counts != json.loads(z.read("modes.json"))["video"]:
            raise ValueError("specialisation counts differ")
        selections = [int(s.split()[1]) for s in lines if s.startswith("hr_search_mode ")]
    placement = {(r["round"], r["engine"]): r for r in json.loads((root/"studypc-placement-cost.json").read_bytes())}
    result = []
    with ZipFile(root/"studypc-window-clocks.zip") as z:
        prior = {(r["round"], r["mode"]): r for r in json.loads(z.read("budgets.json"))}
        for row in map(json.loads, z.read("timings/runs.jsonl").splitlines()):
            key = row["round"], row["mode"]
            stem = f"timings/video-{key[0]}-{key[1]}"
            raw = z.read(stem+".stderr")
            saved = placement.pop(key)
            if sha256(raw).hexdigest() != row["stderr_sha256"] or saved["whole_s"] != row["wall_s"]:
                raise ValueError("clock journal or placement differs")
            clocks = [s for s in raw.decode().splitlines() if s.startswith("hr_window_clock\t")]
            measured = reconcile(clocks, ids, json.loads(z.read(stem+".json"))["phases"])
            groups = group_windows(ids, modes, selections, clocks)
            stages = prior.pop(key)["activation_ns"]
            budgets = {}
            for phase, values in groups.items():
                policy = saved["policies"][phase]["net fallback"]["all"]
                totals = sum(values.values(), Counter())
                if (totals["entries"], totals["checkpoints"], totals["eligible_ns"]) != (
                        policy["entry"], policy["late"], policy["eligible_ns"]):
                    raise ValueError("partition does not reproduce measured placement")
                budgets[phase] = allowances(values, measured[phase]["phase_s"], stages[phase]["block_only"])
                if abs(budgets[phase]["all_s"]-policy["headroom_with_2x_block_s"]) > 1e-8:
                    raise ValueError("all-mode allowance differs")
            result.append({k: saved[k] for k in ("round", "engine", "whole_s", "negotiation_s", "second_chance_s", "combined_s")}
                          | dict(groups=groups, integration_allowance=budgets))
    if prior or placement or len(result) != 6:
        raise ValueError("missing clock trial")
    return result


if __name__ == "__main__":
    print(json.dumps(study(), indent=2))
