# SPDX-License-Identifier: AGPL-3.0-or-later
"""Summarize the coarse square demand rows of one verified video route."""
import argparse
from collections import Counter
import json
from pathlib import Path
from statistics import median

FIELDS = ("hard", "single_no_neck", "window_squares", "window_cells", "requested", "requested_cells",
          "scanned", "scan_area", "visited", "unit_returns")


def summarize(log):
    groups = {}
    for line in log.splitlines():
        if not line.startswith("hr_square_demand "):
            continue
        r = dict(zip(FIELDS, map(int, line.split()[1:]), strict=True))
        if (r["hard"] not in (0, 1) or r["single_no_neck"] not in (0, 1)
                or not 0 <= r["unit_returns"] <= r["scanned"] <= r["requested"] <= r["window_squares"]
                or not r["scanned"] <= r["visited"] <= r["scan_area"] <= r["requested_cells"] <= r["window_cells"]
                or not r["requested"] <= r["requested_cells"] <= 16 * r["requested"]
                or not r["window_squares"] <= r["window_cells"] <= 16 * r["window_squares"]
                or r["scan_area"] > 16 * r["scanned"]):
            raise ValueError(f"invalid demand row: {line}")
        group = ("hard" if r["hard"] else "negotiated") + (" single without neck" if r["single_no_neck"] else " other track")
        for key in ("all", group):
            totals, sizes = groups.setdefault(key, (Counter(), []))
            totals.update({k: r[k] for k in FIELDS[2:]})
            sizes.append(r["requested"])
    if not groups:
        raise ValueError("no coarse square demand records")
    return {key: dict(builds=len(sizes), totals=dict(totals),
                      requested_per_build=dict(minimum=min(sizes), median=median(sizes), maximum=max(sizes)),
                      builds_without_demand=sizes.count(0)) for key, (totals, sizes) in groups.items()}


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("log", type=Path)
    print(json.dumps(summarize(parser.parse_args().log.read_text()), indent=2))
