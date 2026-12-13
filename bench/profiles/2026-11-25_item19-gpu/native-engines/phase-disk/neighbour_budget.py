# SPDX-License-Identifier: AGPL-3.0-or-later
"""Reconcile per-phase audit counts for the two neighbouring-disk policies."""
import argparse
import json
from pathlib import Path
from zipfile import ZipFile


def budget(phases, bounded):
    result = {}
    for group in ("negotiation", "second chance"):
        rows = [v for k, v in phases.items() if
                (k.startswith("negotiate ") if group == "negotiation" else k == group)]
        if not rows:
            raise ValueError(f"missing {group}")
        sums = {key: sum(row[key] for row in rows) for key in rows[0]}
        for r in rows:
            if any(type(n) is not int or n < 0 for n in r.values()):
                raise ValueError("invalid count")
            if not (r["positive"] <= r["hits"] <= r["calls"] and
                    r["fringe"] + r.get("common", 0) <= r["original"] <= r["cells"]):
                raise ValueError("inconsistent disk work")
            if bounded and not (r["zero"] <= r["hits"] and r["calls"] <= r["probes"] <= 4*r["calls"]):
                raise ValueError("inconsistent cache counts")
        replaced = sums["original"] - sums["fringe"] - sums.get("common", 0)
        result[group] = dict(**sums, occupancy_reads_saved=replaced,
                             occupancy_reads_left=sums["cells"]-replaced)
    return result


def summarize(empty_archive, bounded_archive, board):
    def read(p):
        with ZipFile(p) as z:
            return json.loads(z.read("checked-counts.json"))[board]
    empty, bounded = read(empty_archive), read(bounded_archive)
    if list(empty) != list(bounded) or any((v["calls"],v["cells"]) !=
        (bounded[k]["calls"],bounded[k]["cells"]) for k,v in empty.items()):
        raise ValueError("eligible work changed between policies")
    return dict(empty=budget(empty, False), bounded=budget(bounded, True))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("empty_archive", type=Path)
    parser.add_argument("bounded_archive", type=Path)
    parser.add_argument("--board", default="video")
    args = parser.parse_args()
    print(json.dumps(summarize(args.empty_archive, args.bounded_archive, args.board),indent=2))
