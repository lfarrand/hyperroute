#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Fail if a benchmark run regressed. A board fails on:
  * a router error, or a run that stopped early (its time limit was too tight to measure it);
  * any new KiCad DRC violation (custom rules included), or a net routed without a track at
    its net class's width (KiCad's DRC doesn't check class widths);
  * fewer connections routed than its floor;
  * more A* expansions than its baseline allows (EXPANSIONS_ALLOWANCE over it). Expansions
    are the speed measure: the router's work count is the same on any machine and for any
    thread count, so unlike wall time it can be held tightly;
  * wall time over WALL_FACTOR times its baseline (plus WALL_SLACK_S), a loose guard only,
    because shared CI runners are noisy.
Determinism (the same session on every run and for any thread count) is checked separately
by tools/determinism.py.

Usage: python3 tools/ci_regression.py bench.json

The baselines are what the router reached when they were last set. Routing is deterministic
for a given build, so a change that moves a board moves it exactly; when one does so on
purpose, update that board's line here in the same PR (a run prints the numbers to use).
"""
import json
import sys

# board -> {routed: minimum connections routed (of the total in the comment),
#           expansions: A* expansions at the last update, seconds: router seconds then}
# Set at PR #8 (routing unchanged from PR #7) on a 2-core VM with KiCad 10.0.8, the CI job's
# boards and options. Connections are the router's own count (KiCad's differs a little).
BASELINES = {
    "ecc83-pp": {"routed": 20, "expansions": 52290, "seconds": 0.1},                # (20)
    "complex_hierarchy": {"routed": 112, "expansions": 1184384, "seconds": 1.6},    # (112)
    "pic_programmer": {"routed": 125, "expansions": 5690577, "seconds": 5.6},       # (125)
    "StickHub": {"routed": 231, "expansions": 6894314, "seconds": 10.6},            # (233)
    "interf_u": {"routed": 193, "expansions": 55527271, "seconds": 34.6},           # (200)
    # The rule-fidelity corpus (tools/rule_corpus.py): POWER width and HV clearance custom rules.
    "pic_programmer-rules": {"routed": 125, "expansions": 5293012, "seconds": 5.8},      # (125)
    "complex_hierarchy-rules": {"routed": 112, "expansions": 1706242, "seconds": 5.3},   # (112)
}
EXPANSIONS_ALLOWANCE = 0.05  # fail above baseline * (1 + this)
WALL_FACTOR = 1.5            # fail above baseline * this + WALL_SLACK_S
WALL_SLACK_S = 5.0           # so start-up noise on the small boards can't fail them


def check(results, baselines=None):
    """List of failure messages (empty when everything passed)."""
    baselines = BASELINES if baselines is None else baselines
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
        if r.get("class_width_issues"):
            failures.append("%s: net class widths ignored: %s" % (board, r["class_width_issues"][:3]))
        rr = r.get("router", {})
        base = baselines.get(board)
        if rr.get("stopped_early"):
            failures.append("%s: stopped early (time limit or cancel), so its work can't be compared" % board)
        if base is None:
            continue
        routed = rr.get("connections_routed")
        if routed is None or routed < base["routed"]:
            failures.append("%s: routed %s, floor is %d" % (board, routed, base["routed"]))
        if base.get("expansions"):
            exp = rr.get("expansions")
            ceiling = base["expansions"] * (1 + EXPANSIONS_ALLOWANCE)
            if exp is None:
                failures.append("%s: the router reported no expansions" % board)
            elif exp > ceiling:
                failures.append("%s: %d A* expansions, %.1f%% over the baseline %d (allowed %.0f%%)"
                                % (board, exp, 100.0 * (exp / base["expansions"] - 1), base["expansions"],
                                   100 * EXPANSIONS_ALLOWANCE))
        if base.get("seconds"):
            secs = rr.get("seconds", r.get("route_seconds"))
            limit = base["seconds"] * WALL_FACTOR + WALL_SLACK_S
            if secs is not None and secs > limit:
                failures.append("%s: %.1f s, over the wall-time guard of %.1f s (baseline %.1f s)"
                                % (board, secs, limit, base["seconds"]))
    for board in baselines:
        if board not in seen:
            failures.append("%s: missing from the results" % board)
    return failures


def suggestions(results, baselines=None):
    """Baseline lines to paste when a board improved or its work changed (informational)."""
    baselines = BASELINES if baselines is None else baselines
    out = []
    for r in results:
        board, rr = r.get("board"), r.get("router", {})
        base = baselines.get(board)
        if base is None or "error" in r or "expansions" not in rr:
            continue
        if rr.get("connections_routed", 0) > base["routed"] or rr["expansions"] != base.get("expansions"):
            out.append('    "%s": {"routed": %d, "expansions": %d, "seconds": %.1f},'
                       % (board, max(base["routed"], rr.get("connections_routed", 0)), rr["expansions"],
                          max(0.1, rr.get("seconds", 0.0))))
    return out


def main(argv):
    if len(argv) != 2:
        print(__doc__)
        return 64
    with open(argv[1]) as f:
        results = json.load(f)
    failures = check(results)
    for r in results:
        rr = r.get("router", {})
        print("%-20s routed %s/%s, new violations %d, %s expansions, %s s"
              % (r.get("board"), rr.get("connections_routed"), rr.get("connections"),
                 len(r.get("new_violations", [])), rr.get("expansions"), rr.get("seconds")))
    lines = suggestions(results)
    if lines:
        print("Baselines from this run (update BASELINES only if the change is intended):")
        for line in lines:
            print(line)
    for f in failures:
        print("FAIL:", f)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
