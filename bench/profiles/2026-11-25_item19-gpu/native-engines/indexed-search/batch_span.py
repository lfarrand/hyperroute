# SPDX-License-Identifier: AGPL-3.0-or-later
"""Count dependency-constrained expansion steps in actual one-worker fine-search batches."""
import argparse
from collections import Counter, defaultdict
from itertools import zip_longest
import json
from pathlib import Path

from live_queue_check import check


def batch_counts(chains):
    total = sum(map(sum, chains))
    # Different nets run independently while a batch is open. Windows on the same net form a chain.
    independent = max(map(sum, chains), default=0)
    waves = list(zip_longest(*chains, fillvalue=0))
    lockstep = sum(map(max, waves))
    if not independent <= lockstep <= total:
        raise ValueError("inconsistent batch dependency costs")
    return dict(windows=sum(map(len, chains)), pops=total, asynchronous=independent,
                lockstep=lockstep, groups=1, parallel_pops=total if len(chains) > 1 else 0)


def analyze(lines, *, include_ordinals=False):
    phases = defaultdict(Counter)
    batches = []
    ordinal = 0
    batch = member = window = None
    for line in lines:
        if line.startswith("hr_batch_begin\t"):
            _, phase, count = line.split("\t")
            if batch is not None or window is not None or int(count) < 1:
                raise ValueError("unexpected batch start")
            batch = dict(phase=phase, size=int(count), nets={})
        elif line.startswith("hr_member_begin\t"):
            _, raw_idx, net = line.split("\t")
            idx = int(raw_idx)
            if (batch is None or member is not None or window is not None or
                    not 0 <= idx < batch["size"] or idx in batch["nets"]):
                raise ValueError("unexpected batch member")
            member = dict(net=int(net), pops=[])
            if include_ordinals:
                member["ordinals"] = []
            batch["nets"][idx] = member
        elif line.startswith("hr_window_phase\t"):
            _, phase, concurrent = line.split("\t")
            if window is not None or concurrent not in ("0", "1"):
                raise ValueError("unexpected window")
            if batch is not None and (member is None or phase != batch["phase"]
                    or (concurrent == "1") != (batch["size"] > 1)):
                raise ValueError("wrong window context")
            window = phase
            if batch is None and concurrent == "1":
                phases[phase]["unattributed_concurrent"] += 1
        elif line.startswith("hr_live_indexed "):
            _, net, _, _, _, _, n, _ = line.split()
            if window is None or int(n) < 0:
                raise ValueError("window cost without context")
            if member is not None:
                if member["net"] != int(net):
                    raise ValueError("window belongs to different net")
                member["pops"].append(int(n))
                if include_ordinals:
                    member["ordinals"].append(ordinal)
            else:
                phases[window].update(windows=1, pops=int(n), asynchronous=int(n), lockstep=int(n))
            ordinal += 1
            window = None
        elif line == "hr_member_end":
            if member is None or window is not None:
                raise ValueError("unmatched member end")
            member = None
        elif line == "hr_batch_end":
            if batch is None or member is not None or window is not None:
                raise ValueError("unmatched batch end")
            nets = list(batch["nets"].values())
            if len(nets) != batch["size"]:
                raise ValueError("missing batch member")
            if len({n["net"] for n in nets}) != len(nets):
                raise ValueError("net repeated in batch")
            result = batch_counts([n["pops"] for n in nets])
            phases[batch["phase"]].update(result)
            batches.append({**batch, **result})
            batch = None
    if any(x is not None for x in (window, member, batch)):
        raise ValueError("incomplete search or batch")
    return dict(phases=dict(phases), batches=batches)


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    for name in ("reference", "candidate", "output"):
        p.add_argument(name, type=Path)
    args = p.parse_args()
    trace = check(args.reference, args.candidate, "video")
    evidence = analyze((args.candidate / "video-0-metal.log").read_text().splitlines())
    phases = evidence["phases"]
    if any(values["unattributed_concurrent"] for values in phases.values()):
        raise ValueError("concurrent search outside the measured batches")
    expected = Counter()
    for phase in json.loads((args.candidate / "video-0-metal.json").read_bytes())["phases"]:
        expected[phase["phase"]] += phase["expansions"] - phase["coarse_expansions"]
    actual = Counter({name: values["pops"] for name, values in phases.items()})
    if +actual != +expected or sum(v["windows"] for v in phases.values()) != trace["searches"]:
        raise ValueError("fine search costs differ from the phase report")
    if sum(actual.values()) != trace["accepted"]:
        raise ValueError("incomplete ordered trace")
    args.output.write_text(json.dumps(dict(trace=trace, **evidence), separators=(",", ":")) + "\n")
