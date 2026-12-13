# SPDX-License-Identifier: AGPL-3.0-or-later
"""Attribute accepted speculative work to readiness and time available before demand."""
import argparse
import gzip
import json
from pathlib import Path


def summarize(row):
    bins = [(0, 1000), (1000, 10_000), (10_000, 100_000), (100_000, None)]
    bands = [dict(min_us=lo, max_exclusive_us=hi, requested=0, accepted=0, ready_accepted=0) for lo, hi in bins]
    states = {}
    requested = []
    obs = row["observations"]
    profiled = row.get("profile_residual", False)
    for index, (kind, net, phase, arg, lead, state, calls, accepted) in enumerate(obs):
        if calls < 0 or accepted < 0 or (lead < 0) != (state == -1) or state not in (-1, 0, 1, 2):
            raise ValueError(f"malformed observation {index}")
        label = {-1: "never_requested", 0: "queued" if profiled else "unfinished", 1: "active", 2: "ready"}[state]
        value = states.setdefault(label, dict(units=0, accepted=0))
        value["units"] += 1
        value["accepted"] += accepted
        if state == -1:
            if accepted or calls:
                raise ValueError(f"never-requested work accepted at observation {index}")
            continue
        band = next(b for b in bands if b["max_exclusive_us"] is None or lead < b["max_exclusive_us"])
        band["requested"] += 1
        band["accepted"] += accepted
        if state == 2:
            band["ready_accepted"] += accepted
        requested.append(dict(index=index, kind=kind, net=net, phase=phase, arg=arg,
                              lead_us=lead, state=label, calls=calls, accepted=accepted))
    phases = dict(row["phases"])
    if (len(obs) != sum(p["units"] for p in phases.values())
            or sum(r["accepted"] for r in requested) != sum(p["used_expansions"] for p in phases.values())):
        raise ValueError("per-unit counts disagree with router phases")
    largest = sorted(requested, key=lambda r: (-r["accepted"], r["index"]))[:5]
    return dict(round=row["round"], width=row["speculate"], profile_residual=profiled,
                states=states, lead_bands=bands, largest_accepted_units=largest)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("rows", type=Path, nargs="+", help="archived jsonl.gz or individual .checked file")
    args = parser.parse_args()
    for path in args.rows:
        opener = gzip.open if path.suffix == ".gz" else open
        with opener(path, "rt") as src:
            for line in src:
                print(json.dumps(summarize(json.loads(line))))
