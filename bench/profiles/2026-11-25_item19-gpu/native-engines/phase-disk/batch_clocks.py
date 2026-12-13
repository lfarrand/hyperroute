# SPDX-License-Identifier: AGPL-3.0-or-later
"""Price the exact existing net dependencies using six complete StudyPC video clocks."""
from collections import defaultdict
import hashlib
import json
from pathlib import Path
import sys
from zipfile import ZipFile

from clock_modes import window_modes
from window_budget import oracle, reconcile

root = Path(__file__).resolve().parent
sys.path.insert(0, str(root.parent/"indexed-search"))
from batch_span import analyze


def overlap_ns(chains, durations):
    """All members may start together. Preserve every window dependency within a member."""
    costs = [sum(durations[i] for i in chain) for chain in chains]
    return sum(costs) - max(costs, default=0)


def study():
    with ZipFile(root.parent/"indexed-search/m4-video-batches.zip") as z:
        lines = z.read("checks/video-0-metal.log").decode().splitlines()
        saved = json.loads(z.read("span.json"))
        batches = analyze(lines, include_ordinals=True)
        original = analyze(lines)
        if json.loads(json.dumps(original)) != {k:saved[k] for k in original}:
            raise ValueError("original batch membership differs")
    ids = oracle()
    modes = window_modes()
    results = []
    with ZipFile(root/"studypc-window-clocks.zip") as z:
        for raw in z.read("timings/runs.jsonl").splitlines():
            row = json.loads(raw)
            stem = f"timings/video-{row['round']}-{row['mode']}"
            stderr = z.read(stem+".stderr")
            if hashlib.sha256(stderr).hexdigest() != row["stderr_sha256"]:
                raise ValueError("clock digest differs")
            phases = json.loads(z.read(stem+".json"))["phases"]
            clocks = [s for s in stderr.decode().splitlines() if s.startswith("hr_window_clock\t")]
            budget = reconcile(clocks, ids, phases)
            full, faster = [], []
            for line, mode in zip(clocks, modes, strict=True):
                elapsed, coarse, suffix, suffix_coarse = map(int, line.split()[-4:])
                eligible = elapsed-coarse if mode["predicted"] else suffix-suffix_coarse
                full.append(elapsed)
                faster.append(elapsed - eligible*(2/3))
            costs = defaultdict(lambda: dict(batches=0, overlap_s=0., overlap_after_3x_s=0.))
            for batch in batches["batches"]:
                chains = [member["ordinals"] for member in batch["nets"].values()]
                for member in batch["nets"].values():
                    for i, pops in zip(member["ordinals"], member["pops"], strict=True):
                        if (batch["phase"], member["net"], pops) != (ids[i][0], ids[i][1][0], ids[i][1][-1]):
                            raise ValueError("phase, net or chain count differs")
                p = costs[batch["phase"]]
                p["batches"] += 1
                p["overlap_s"] += overlap_ns(chains, full)/1e9
                p["overlap_after_3x_s"] += overlap_ns(chains, faster)/1e9
            targets = {}
            for name in ("negotiation", "second chance"):
                group = [v for k,v in costs.items() if ("negotiation" if k.startswith("negotiate ") else k)==name]
                g = budget[name]
                saved_s = sum(v["overlap_s"] for v in group)
                allowance = g["setup_budget_s_at_3x_search"] + sum(v["overlap_after_3x_s"] for v in group)
                targets[name] = dict(phase_s=g["phase_s"], overlap_s=saved_s,
                                     ideal_phase_s=g["phase_s"]-saved_s, integration_s_at_3x=allowance)
            results.append(dict(round=row["round"], engine=row["mode"], whole_s=row["wall_s"],
                                combined_s=budget["combined"]["phase_s"], phases=costs, targets=targets))
    return results


if __name__ == "__main__":
    print(json.dumps(study(), indent=2))
