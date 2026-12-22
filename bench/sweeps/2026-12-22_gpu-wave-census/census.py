#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Reduce HyperRoute --report files to the wave counts that a GPU batch needs.

  python3 census.py OUT.json NAME=REPORT.json [NAME=REPORT.json ...]

Each report comes from `hyperroute --report`. The script keeps counts only. It drops paths
and net names. Seconds are in the output for the share of each phase. They are not a speed record.
"""
import json
import sys


def reduce(report):
    total = report["seconds"]
    rows = []
    for p in report["phases"]:
        if p["seconds"] < 0.005 * total and not p["batches"]:
            continue
        busy = sum(p.get("worker_busy_seconds") or [])
        rows.append({
            "phase": p["phase"],
            "seconds": round(p["seconds"], 2),
            "share": round(p["seconds"] / total, 3),
            "expansions": p["expansions"],
            "searches": p["searches"],
            "waves": p["batches"],
            "nets_in_waves": p["batched_nets"],
            "mean_nets_per_wave": round(p["batched_nets"] / p["batches"], 1) if p["batches"] else 0,
            "worker_busy_seconds": round(busy, 1),
            "longest_worker_busy_seconds": round(max(p.get("worker_busy_seconds") or [0]), 2),
        })
    work = report["work"]
    keys = ("exact_edge_checks", "edge_cache_lookups", "edge_cache_misses", "class_disk_lookups",
            "class_disk_misses", "class_occupancy_lookups", "class_occupancy_misses", "via_checks",
            "stamps", "conflict_checks")
    return {
        "connections": report["connections"],
        "connections_routed": report["connections_routed"],
        "nets_to_route": report["nets_to_route"],
        "grid": [report["grid_nx"], report["grid_ny"]],
        "grid_um": report["grid_um"],
        "workers": report["workers"],
        "stopped_early": report["stopped_early"],
        "seconds": round(total, 2),
        "expansions": report["expansions"],
        "searches": report["searches"],
        "phases": rows,
        "work": {k: work[k] for k in keys if k in work},
    }


def main(argv):
    if len(argv) < 3:
        raise SystemExit(__doc__)
    out = {}
    for arg in argv[2:]:
        name, path = arg.split("=", 1)
        with open(path, encoding="utf8") as f:
            out[name] = reduce(json.load(f))
    with open(argv[1], "w", encoding="utf8") as f:
        json.dump(out, f, indent=1)
        f.write("\n")


if __name__ == "__main__":
    main(sys.argv)
