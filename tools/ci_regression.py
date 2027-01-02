#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Fail if a benchmark run regressed. A board fails on:
  * a router error, a run the harness timed out, or one that stopped early (its time limit
    was too tight to measure it);
  * any new KiCad DRC violation (custom rules included), or a net routed without a track at
    its net class's width (KiCad's DRC doesn't check class widths);
  * fewer connections routed than its floors: the router's own count, and KiCad's count of
    the imported board (which also catches copper lost on the way to KiCad);
  * more A* expansions than its baseline allows (EXPANSIONS_ALLOWANCE over it). Expansions
    are the speed measure: the router's work count is the same on any machine and for any
    thread count, so unlike wall time it can be held tightly;
  * wall time of the whole router process (parsing and writing included) over WALL_FACTOR
    times its baseline (plus WALL_SLACK_S), a loose guard only, because shared CI runners are
    noisy.
Determinism (the same session on every run and for any thread count) is checked separately
by tools/determinism.py.

Usage: python3 tools/ci_regression.py [--baselines NAME] bench.json

bench.json is what tools/bench.py --json wrote. If it holds several routers (a comparison run),
only the rows labelled "hyperroute" are checked.

NAME picks the set of baselines the run is compared with (default "default"): "escape-planner"
holds the boards the gate routes with --escape-planner, in a run of their own, and "full" holds
all 8 KiCad demos at default settings (the weekly full gate, and the release gate).

The baselines are what the router reached when they were last set. Routing is deterministic
for a given build, so a change that moves a board moves it exactly; when one does so on
purpose, update that board's line here in the same PR (a run prints the numbers to use).
"""
import json
import sys

from kicad_roundtrip import drc_comparison, evaluate_saved_drc

# board -> {routed: minimum connections the router reports routed (of the total in the
#           comment), kicad: minimum KiCad counts routed on the imported board, expansions: A*
#           expansions at the last update, seconds: router process wall time then}
# Since plan item 36 both counts are of connections between pads on the board: one to a pad that
# is not wholly inside the outline is in neither, and a run where the router and KiCad name
# different pads off the board fails. The floors are routed counts, which the rule does not move.
# Set at PR #8 (routing unchanged from PR #7) on a 2-core VM with KiCad 10.0.8, the CI job's
# boards and options. Expansions include the coarse corridor and post-negotiation backward
# heuristic searches. Updated at plan item 9 (pc/0002, 2026-11-22: corridor/window-clipped target
# box, 3D B=4 coarse backward A* with Stage-2 capped fine backward A*, exact failure test, and
# kExtraWorkFloor raised from 40M to 65M; interf_u 194 -> 198/200, expansions down on all boards).
# The seconds stay the 2-core cloud VM's, because kicad-roundtrip runs on GitHub's runners.
# Updated at PR #113 (item 16, pc/0014, 2026-12-13: bounded post-cleanup via pair removal and
# layer-change reroute; routed counts unchanged, 0 new DRC, total demo vias 1,190 -> 1,049 (-11.8%),
# expansions +0.00% to +3.47% within the 5% gate).
# Updated at PR #112 (item 40, pc/0015, 2026-12-13: confirm padded conflict-disk rim hits against
# exact copper geometry in both directions and drop +2m bloat from count_m_; interf_u 198 -> 197/200
# accepted by Lee 2026-11-24 and 2026-11-30, StickHub-rules 197 -> 216/226 (+19) with 2-core cloud
# runner wall time updated from 3.6 s to 8.3 s from run 49105107707, pic_programmer 6.50M expansions
# at 125/125, 0 new DRC on every board).
# Updated at PR #157 (Step C6 / item 16, pc/0018, 2026-12-14: 4-tier via reduction, 4-stage
# pull-tight, #144 final-copper audit; routed counts hold at 2,798/2,835 with 0 new DRC, demo vias
# drop 1,423 -> 1,309 (-8.01%; interf_u 88 -> 66, coldfire 287 -> 251, video 951 -> 902,
# pic_programmer 5 -> 1), expansions +0.00% to +3.16% within the 5% gate).
# Updated at Step S12 (item 40 / decision 32, pc/0022, 2026-12-16: M=40M sequential negotiation
# marginal-yield stop rule yield_w4_m40M_p10 on KiCad 10.0.9, aligned with ci.yml / full-gate.yml
# version "10.0.9"; KiCad 10.0.9 RoundRect pad corner radius export shifts pic_programmer,
# complex_hierarchy, StickHub, and rule-corpus variants while ecc83-pp and interf_u hold exact,
# all with 0 new DRC). Cloud seconds stay the 2-core cloud VM's.
# Updated at Step S8 (plan item 64, pc/0023, 2026-12-16: promote --wide-batch to default with
# max_iterations=20 and add --no-wide-batch on KiCad 10.0.9; interf_u 197 -> 198/200 (+1),
# StickHub-rules 214 -> 217/226 (+3), pic_programmer 6.25M -> 3.25M exp (-48.0%), 0 new DRC on
# every board). Verified unchanged at Step C9 (plan item 15, pc/0024, 2026-12-16) and updated at
# PR #239 (Steps C4 & C5, plan items 14 & 53, pc/0026, 2026-12-16: witnessed-neighbourhood
# legal-approach & bounded multi-tree regional repair; 0 new DRC on every board, exact routed-count
# parity, StickHub +1.01% exp, interf_u +2.79% exp, StickHub-rules +0.66% exp).
# Cloud seconds stay the 2-core cloud VM's (scaled conservatively where wide-batch expands more
# nodes on 2 cores).
BASELINES = {
    "ecc83-pp": {"routed": 20, "kicad": 20, "expansions": 51955, "seconds": 0.1},                   # (20)
    "complex_hierarchy": {"routed": 112, "kicad": 112, "expansions": 1029658, "seconds": 1.9},      # (112)
    "pic_programmer": {"routed": 125, "kicad": 125, "expansions": 3247439, "seconds": 5.9},         # (125)
    "StickHub": {"routed": 222, "kicad": 222, "expansions": 8840897, "seconds": 18.0},              # (226)
    "interf_u": {"routed": 198, "kicad": 198, "expansions": 32889047, "seconds": 32.0},             # (200)
    # The rule-fidelity corpus (tools/rule_corpus.py): POWER width and HV clearance custom rules.
    # PR #104 preserves the exact copper glyphs on pic_programmer and its rule variant.
    "pic_programmer-rules": {"routed": 125, "kicad": 125, "expansions": 5326201, "seconds": 5.2},   # (125)
    "complex_hierarchy-rules": {"routed": 112, "kicad": 112, "expansions": 1095336, "seconds": 4.8}, # (112)
    # Joined at plan item 10 (2026-11-22), once its high-clearance class no longer cost minutes:
    # the 2-core VM, KiCad 10.0.8, the router of that item on top of item 9's heuristic.
    "StickHub-rules": {"routed": 217, "kicad": 217, "expansions": 7580273, "seconds": 8.3},         # (226)
}
# The boards gated with --escape-planner, weekly, by .github/workflows/planner-gate.yml (docs/PLAN.md
# decision 7): coldfire, the dense 4-layer QFP board the planner was built for. Updated at plan
# item 9 (2026-11-22: routed 539 -> 541, KiCad 530 -> 532, 0 new DRC; expansions 287,853,392 with
# the clipped target box and 65M extra-work floor). Cloud seconds kept from the 2-core VM.
PLANNER_BASELINES = {
    # After #98 removed duplicate pad memberships, the router counts the same 534 connections
    # as KiCad. Updated at Step C9 (--escape-planner default + 1.0 um KiCad 10.0.9 RoundRect
    # quantization tolerance, pc/0024, 2026-12-16): 534/534 (100.0%, +4 vs pc/0023) routed with
    # 0 new DRC, 359 vias, 175/183 fine-pitch pins planned (153 used), and 251,654,514 expansions.
    # Cloud seconds scaled conservatively (+44% vs pc/0023) for the 2-core VM.
    "kit-dev-coldfire-xilinx_5213": {"routed": 534, "kicad": 534, "expansions": 251654514, "seconds": 520.0},  # (534)
}
# All 8 KiCad demos at default settings, gated weekly, by hand, and before a release by
# .github/workflows/full-gate.yml (docs/PLAN.md item 26, decision 13). Set at plan item 26 with
# KiCad 10.0.8: KiCad's count, the expansions and the seconds are benchmark record 0012's (the
# 2-core VM; routing unchanged since), and the router's own count, which a record did not hold
# then (one filed since plan item 88 does, as `router_routed`, and record_problems reads it),
# is from a run of the same router on that VM. A pull request that changes output updates these
# lines from its own benchmark run (`--baselines full` on the benchmark's JSON prints them);
# tests/python/test_tools.py fails while they disagree with the newest benchmark record or with
# BASELINES on the five boards both hold. Since plan item 35 (decision 29) that record is the
# newest one at default settings in the PC's series, bench/history/pc/ (baseline_record below):
# KiCad's counts and the expansions are the same on every machine. The seconds here stay the
# 2-core cloud runner's, because the gate that reads them (full-gate.yml) runs there; a PC
# record's seconds are never copied into these lines.
# Item 41, Step C10 (pc/0027, 2026-12-17). KiCad 10.0.9 counts 2,805 of 2,835 connections
# and no new DRC violations. Only video differs from pc/0026. Keep the cloud time limits.
FULL_BASELINES = {
    "ecc83-pp": {"routed": 20, "kicad": 20, "expansions": 51955, "seconds": 0.1},                         # (20)
    "interf_u": {"routed": 198, "kicad": 198, "expansions": 32889047, "seconds": 32.0},                   # (200)
    "pic_programmer": {"routed": 125, "kicad": 125, "expansions": 3247439, "seconds": 3.5},               # (125)
    "StickHub": {"routed": 222, "kicad": 222, "expansions": 8840897, "seconds": 18.0},                    # (226)
    # Plan item 36 (pc/0006): 40 off-board pads not counted. Updated at Step S8 (pc/0023).
    "multichannel_mixer-unrouted": {"routed": 160, "kicad": 160, "expansions": 4342918, "seconds": 5.0},  # (160; 40 off the board are not counted: plan item 36. pc/0005 and earlier counted 200)
    "complex_hierarchy": {"routed": 112, "kicad": 112, "expansions": 1029658, "seconds": 1.1},            # (112)
    # Step C9 / KiCad 10.0.9 (pc/0024): 534/534 routed (100.0%, +4), 359 vias, 251.65M exp. Cloud seconds scaled conservatively.
    "kit-dev-coldfire-xilinx_5213": {"routed": 534, "kicad": 534, "expansions": 251654514, "seconds": 520.0},  # (534)
    # Step C10 connects /TVG1 and /CLKCDA after via removal (+2 connections, +3,481,423 expansions).
    "video": {"routed": 1434, "kicad": 1434, "expansions": 1003230893, "seconds": 920.0},                 # (1458)
}
BASELINE_SETS = {"default": BASELINES, "escape-planner": PLANNER_BASELINES, "full": FULL_BASELINES}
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
        if r.get("timed_out"):
            failures.append("%s: the router hit the harness's time cap (%.0f s)" % (board, r.get("route_seconds", 0)))
        ev = evaluate_saved_drc(r, verify_saved=True)
        if ev.unknown:
            failures.append("%s: DRC unknown. %s" % (board, " ".join(ev.reasons)))
        elif not ev.clean:
            failures.append("%s: %d new DRC violations: %s" % (board, ev.count, (ev.new_violations or [])[:3]))
        if r.get("class_width_issues"):
            failures.append("%s: net class widths ignored: %s" % (board, r["class_width_issues"][:3]))
        rr = r.get("router", {})
        base = baselines.get(board)
        # Plan item 36: the router (from the DSN) and the benchmark (from the board file, with
        # KiCad's polygons) must leave the same pads out, or their counts are of different things.
        off = r.get("off_board") or {}
        if off.get("router_agrees") is False:
            failures.append("%s: the router and KiCad disagree on the pads off the board (only KiCad: %s; only the "
                            "router: %s)" % (board, off.get("only_kicad", [])[:5], off.get("only_router", [])[:5]))
        if rr.get("stopped_early"):
            failures.append("%s: stopped early (time limit or cancel), so its work can't be compared" % board)
        if base is None:
            continue
        routed = rr.get("connections_routed")
        if routed is None or routed < base["routed"]:
            failures.append("%s: routed %s, floor is %d" % (board, routed, base["routed"]))
        if base.get("kicad"):
            kicad = r.get("score", {}).get("routed")
            if kicad is None or kicad < base["kicad"]:
                failures.append("%s: KiCad counts %s routed, floor is %d" % (board, kicad, base["kicad"]))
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
            secs = r.get("route_seconds", rr.get("seconds"))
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
        kicad = r.get("score", {}).get("routed", 0)
        if (rr.get("connections_routed", 0) > base["routed"] or kicad > base.get("kicad", 0)
                or rr["expansions"] != base.get("expansions")):
            out.append('    "%s": {"routed": %d, "kicad": %d, "expansions": %d, "seconds": %.1f},'
                       % (board, max(base["routed"], rr.get("connections_routed", 0)), max(base.get("kicad", 0), kicad),
                          rr["expansions"], max(0.1, r.get("route_seconds", rr.get("seconds", 0.0)))))
    return out


def record_problems(record, baselines, column="hyperroute", *, require_physical=False):
    """How a set of baselines disagrees with a benchmark record (a file of bench/history, read
    as JSON): the record's KiCad count and expansions of every board must be the baseline's, and
    so must the router's own count where the record holds it (`router_routed`, in records filed
    since plan item 88; an older record does not hold it, and nothing is read in its place). The
    record holds no comparable time, so that is not read.

    Uses the shared physical DRC evidence reader: any unknown, null, missing, or truncated DRC
    result fails. Pass `require_physical=True` to refuse archived signature-only records as well."""
    rows = {r.get("board"): r for r in record.get("routers", {}).get(column, [])}
    problems = []
    for board, base in baselines.items():
        row = rows.get(board)
        if row is None:
            problems.append("%s: not in the record" % board)
            continue
        kicad = row.get("routed") if row.get("measure") == "kicad" else None  # else the router's own count
        if kicad != base.get("kicad"):
            problems.append("%s: the record has KiCad counting %s routed, the baseline %s" % (board, kicad, base.get("kicad")))
        own = row.get("router_routed")
        if own is not None and own != base.get("routed"):
            problems.append("%s: the record has the router counting %s routed, the baseline %s" % (board, own, base.get("routed")))
        if row.get("expansions") != base.get("expansions"):
            problems.append("%s: the record has %s expansions, the baseline %s"
                            % (board, row.get("expansions"), base.get("expansions")))
        ev = evaluate_saved_drc(row, allow_legacy=not require_physical)
        if not ev.clean or row.get("timed_out") or "error" in row or row.get("drc_truncated"):
            problems.append("%s: the record's run did not pass (new violations, a cap or an error)" % board)
    return problems


# Options a record's settings line may name and still be the router's default routing: they
# change no route and no count of work. The PC's records are taken with --large-pages since
# 2026-11-22 (docs/BENCHMARKS.md, "Tracking progress"). --speculate N (plan item 13) gives the
# same session, expansions and searches for every N; its number stays in the line and is no option.
SAME_ROUTES_OPTIONS = ("--large-pages", "--speculate")


def default_settings(record, column="hyperroute"):
    """Whether a benchmark record measured the router's default routing: it has per-board
    expansions for the column, and its settings line names no option that changes the routes
    or the work (as "--no-escape-planner", "--no-wide-batch", "--escape-planner", or
    "--time-limit-s" would). Options in SAME_ROUTES_OPTIONS do not count."""
    rows = record.get("routers", {}).get(column, [])
    settings = record.get("settings", "")
    for option in SAME_ROUTES_OPTIONS:
        settings = settings.replace(option, "")
    return bool(rows) and all("expansions" in r for r in rows) and "--" not in settings


def baseline_record(history, baselines=None, pc_series="pc", column="hyperroute"):
    """The newest benchmark record at default settings covering all boards in `baselines`
    (plan decision 29). Once the PC series (`bench/history/pc/`) has such a record, baselines
    follow it; otherwise they fall back to the root cloud records in `bench/history/`.
    Returns (display_name, record) or (None, None) when none exists."""
    import os
    baselines = FULL_BASELINES if baselines is None else baselines
    wanted = set(baselines)

    def scan(directory, prefix=""):
        found = []
        if not os.path.isdir(directory):
            return found
        for name in sorted(os.listdir(directory)):
            if not name.endswith(".json"):
                continue
            with open(os.path.join(directory, name), encoding="utf-8") as f:
                rec = json.load(f)
            boards = {r.get("board") for r in rec.get("routers", {}).get(column, [])}
            if default_settings(rec, column=column) and wanted <= boards:
                found.append((prefix + name, rec))
        return found

    pc_records = scan(os.path.join(history, pc_series), prefix=pc_series + "/")
    if pc_records:
        return pc_records[-1]
    cloud_records = scan(history)
    return cloud_records[-1] if cloud_records else (None, None)


def own_rows(results, label="hyperroute"):
    """The rows to gate. A benchmark that also ran other routers (tools/bench.py --others) holds
    their rows for the same boards: with more than one label in the results, only this router's
    rows are compared. A run of one router is taken whole, whatever its label."""
    labels = {r.get("label") for r in results}
    if len(labels) <= 1:
        return list(results)
    return [r for r in results if r.get("label") == label]


def main(argv):
    args = list(argv[1:])
    name = "default"
    if args[:1] == ["--baselines"]:
        if len(args) < 2:
            print(__doc__)
            return 64
        name, args = args[1], args[2:]
    if len(args) != 1 or name not in BASELINE_SETS:
        print(__doc__)
        return 64
    baselines = BASELINE_SETS[name]
    with open(args[0]) as f:
        results = own_rows(json.load(f))
    failures = check(results, baselines)
    for r in results:
        rr = r.get("router", {})
        left_out = rr.get("connections_off_board")
        ev = evaluate_saved_drc(r)
        audit = ev.audit or {"old_uuid_verdict": "unknown", "new_physical_verdict": ev.verdict.value,
                             "reasons": ev.reasons}
        print("%-20s routed %s/%s%s, new violations %s, %s expansions, %s s"
              % (r.get("board"), rr.get("connections_routed"), rr.get("connections"),
                 " (%d off the board, not counted)" % left_out if left_out else "",
                 "unknown" if ev.unknown else ev.count, rr.get("expansions"), rr.get("seconds")))
        print("  UUID %s, physical %s. %s" % (audit["old_uuid_verdict"], ev.verdict.value,
                                              " ".join(ev.reasons)))
    lines = suggestions(results, baselines)
    if lines:
        print("Baselines from this run (update BASELINES only if the change is intended):")
        for line in lines:
            print(line)
    for f in failures:
        print("FAIL:", f)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
