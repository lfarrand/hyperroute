# SPDX-License-Identifier: AGPL-3.0-or-later
"""Read the two targeted phase times in each trial of a previously checked four-arm archive."""
import argparse
import json
import math
from pathlib import Path
from statistics import median
from zipfile import ZipFile


def summarize(archive, board="video"):
    with ZipFile(archive) as z:
        journals = [n for n in z.namelist() if n.endswith("runs.jsonl") and "checks/" not in n]
        values = []
        for journal in journals:
            folder = journal.removesuffix("runs.jsonl")
            for row in map(json.loads, z.read(journal).splitlines()):
                if row["board"] != board:
                    continue
                key = f"{board}-{row['round']}-{row['mode']}"
                report = json.loads(z.read(folder + key + ".json"))
                phases = report["phases"]
                passes = [p for p in phases if p["phase"].startswith("negotiate ")]
                if ([p["phase"] for p in passes] != [f"negotiate {n + 1}" for n in range(report["iterations"])]
                        or any(not math.isfinite(p["seconds"]) or p["seconds"] < 0 for p in phases)):
                    raise ValueError(f"invalid phase data in {key}")
                chance, = [p["seconds"] for p in phases if p["phase"] == "second chance"]
                negotiation = sum(p["seconds"] for p in passes)
                values.append(dict(mode=row["mode"], round=row["round"], wall=row["wall_s"],
                                   negotiation=negotiation, second_chance=chance, combined=negotiation + chance))
    arms = {}
    for row in values:
        arms.setdefault(row["mode"], []).append(row)
    if len(arms) != 4 or any(sorted(r["round"] for r in rows) != [1, 2, 3] for rows in arms.values()):
        raise ValueError("expected three distinct trials in each of four arms")
    def interval(numbers):
        return dict(median=median(numbers), low=min(numbers), high=max(numbers))
    return dict(board=board, trials=values, arms={mode: {
        field: interval([r[field] for r in rows]) for field in ("negotiation", "second_chance", "combined", "wall")
    } for mode, rows in arms.items()})


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("archive", type=Path)
    p.add_argument("--board", default="video")
    args = p.parse_args()
    print(json.dumps(summarize(args.archive, args.board), indent=2))
