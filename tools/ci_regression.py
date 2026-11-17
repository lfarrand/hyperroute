#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Fail if a benchmark run regressed: any new KiCad DRC violation, a router error, or fewer
connections routed than the floor recorded for a board.

Usage: python3 tools/ci_regression.py bench.json

The floors are what the router reached when they were last raised, minus a small allowance:
routing is deterministic for a given build, but legitimate algorithm changes move results a
little either way. Raise a floor when a change improves a board.
"""
import json
import sys

# board -> minimum connections routed (of the total in brackets)
FLOORS = {
    "ecc83-pp": 20,            # (20)
    "complex_hierarchy": 112,  # (112)
    "pic_programmer": 125,     # (125)
    "StickHub": 225,           # (233; 231 at PR #7)
    "interf_u": 188,           # (200; 193 at PR #7)
}


def check(results, floors=FLOORS):
    """List of failure messages (empty when everything passed)."""
    failures = []
    seen = set()
    for r in results:
        board = r.get("board", "?")
        seen.add(board)
        if "error" in r:
            failures.append("%s: %s" % (board, r["error"]))
            continue
        if r.get("new_violations"):
            failures.append("%s: %d new DRC violations: %s" % (board, len(r["new_violations"]), r["new_violations"][:3]))
        routed = r.get("router", {}).get("connections_routed")
        if board in floors and (routed is None or routed < floors[board]):
            failures.append("%s: routed %s, floor is %d" % (board, routed, floors[board]))
    for board in floors:
        if board not in seen:
            failures.append("%s: missing from the results" % board)
    return failures


def main(argv):
    if len(argv) != 2:
        print(__doc__)
        return 64
    with open(argv[1]) as f:
        results = json.load(f)
    failures = check(results)
    for r in results:
        rr = r.get("router", {})
        print("%-20s routed %s/%s, new violations %d" % (r.get("board"), rr.get("connections_routed"), rr.get("connections"),
                                                       len(r.get("new_violations", []))))
    for f in failures:
        print("FAIL:", f)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
