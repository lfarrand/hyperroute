# SPDX-License-Identifier: AGPL-3.0-or-later
"""Summarize the observed accepted keys, checking the complete route's fine expansion count."""
import argparse
from collections import Counter, defaultdict
import json
from pathlib import Path


def summarize(log, report):
    groups = defaultdict(Counter)
    totals = Counter()
    fields = ("fast", "low", "high", "filtered", "rekeys", "drained")
    for line in log.splitlines():
        if not line.startswith("hr_priority_band "):
            continue
        width, height, layers, bits, *values = map(int, line.split()[1:])
        if (min(width, height, layers) <= 0 or bits != (width * height * layers - 1).bit_length()
                or len(values) != len(fields) or min(values) < 0):
            raise ValueError("invalid live selection record")
        row = dict(zip(fields, values))
        row["windows"] = 1
        row["accepted"] = row["fast"] + row["low"] + row["high"]
        row["active_windows"] = int(row["accepted"] > 0)
        groups[bits].update(row)
        totals.update(row)
    fine = sum(p["expansions"] - p["coarse_expansions"] for p in report["phases"])
    if not totals or totals["accepted"] != fine or sum(p["expansions"] for p in report["phases"]) != report["expansions"]:
        raise ValueError("observed pops do not account for the report's fine expansions")
    return {"total": dict(totals), "by_node_bits": {k: dict(v) for k, v in sorted(groups.items())}}


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("log", "report", "output"):
        parser.add_argument(name, type=Path)
    a = parser.parse_args()
    result = summarize(a.log.read_text(), json.loads(a.report.read_bytes()))
    a.output.write_text(json.dumps(result, indent=2) + "\n")
