# SPDX-License-Identifier: AGPL-3.0-or-later
"""Reconcile active map reads avoided and extra history reads in the early-bound audit."""
import argparse
import json
from pathlib import Path


def counts(lines):
    fields = ("directions", "dominated", "corridor", "corridor_saved", "forbid", "forbid_saved",
              "map_excluded", "extra_history")
    parts = [list(map(int, line.split()[1:])) for line in lines if line.startswith("hr_early_bound ")]
    if not parts:
        raise ValueError("missing audit")
    for row in parts:
        if len(row) != len(fields) or min(row) < 0:
            raise ValueError("malformed audit row")
        directions, dominated, corr, cs, forbid, fs, excluded, extra = row
        if (max(dominated, corr, forbid, excluded) > directions or cs > min(corr, dominated)
                or fs > min(forbid, dominated) or extra > excluded or excluded > corr + forbid):
            raise ValueError("inconsistent bounds or map counters")
    return dict(zip(fields, map(sum, zip(*parts))))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("suite", type=Path)
    parser.add_argument("out", type=Path)
    args = parser.parse_args()
    rows = [json.loads(s) for s in (args.suite / "runs.jsonl").read_bytes().splitlines()]
    out = {}
    for row in rows:
        path = args.suite / "{board}-{round}-{mode}.log".format_map(row)
        out[row["board"]] = counts(path.read_text().splitlines())
    args.out.write_text(json.dumps(out, indent=2) + "\n")
