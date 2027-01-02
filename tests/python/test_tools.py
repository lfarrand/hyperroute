# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Unit tests for tools/kicad_roundtrip.py and tools/bench.py (no KiCad needed)."""
import contextlib
import hashlib
import io
import json
import math
import os
from pathlib import Path
import re
import shutil
import socket
import subprocess
import sys
import tempfile
import time
import unittest
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "tools"))

import ab_bench  # noqa: E402
import bench  # noqa: E402
import benchmark_graph  # noqa: E402
import bench_history as bh  # noqa: E402
import corpus  # noqa: E402
import other_routers as orr  # noqa: E402
import ready_set  # noqa: E402
import convergence  # noqa: E402
import endgame_overlap  # noqa: E402
import hidden  # noqa: E402
import kicad_roundtrip as kr  # noqa: E402
import ci_regression  # noqa: E402
import determinism  # noqa: E402
import rule_corpus  # noqa: E402
import compare_routes as cr  # noqa: E402


def viol(vtype, *uuids):
    return {"type": vtype, "items": [{"uuid": u, "description": "x"} for u in uuids]}


def drc_pair(new=()):
    def raw(signatures):
        return {"coordinate_units": "mm", "included_severities": ["error", "warning"], "unconnected_items": [],
                "violations": [{"type": s.split("|")[0], "severity": "error",
                                "items": [{"description": "Pad 1", "uuid": s, "pos": {"x": i, "y": 2}}]}
                               for i, s in enumerate(signatures)]}
    return {"unrouted_baseline": raw([]), "drc": raw(new)}


class EndgameOverlap(unittest.TestCase):
    @staticmethod
    def report():
        def work(ns, exp):
            return {"route_ns": ns, "expansions": exp}
        rows = [{"net": 4, "has_seed": True, "seeded": work(10, 2), "whole": work(6, 3), "kept": "whole",
                 "seed_to_fallback_ns": 15},
                {"net": 7, "has_seed": True, "seeded": work(2, 1), "whole": work(7, 2), "kept": "trimmed",
                 "seed_to_fallback_ns": 5},
                {"net": 4, "has_seed": True, "seeded": work(3, 1), "whole": None, "kept": "seeded"},
                {"net": 9, "has_seed": False, "seeded": None, "whole": work(8, 0), "kept": "removed"}]
        return {"stopped_early": False, "phases": [{"phase": "endgame", "endgame_attempts": rows,
                                                    "expansions": 9, "searches": 4, "seconds": 0.01}]}

    def test_only_same_selection_overlaps(self):
        result = endgame_overlap.summarize_report(self.report())
        self.assertEqual((result["fallback_pairs"], result["ideal_overlap_upper_ns"]), (2, 11))
        self.assertEqual((result["seed_route_ns"], result["whole_route_ns"]), (15, 21))

    def test_rejected_seed_leaves_the_worker_nine_more_milliseconds(self):
        report = self.report()
        phase = report["phases"][0]
        choice = phase["endgame_attempts"][0]
        phase.update(endgame_attempts=[choice], expansions=5, seconds=0.020)
        choice["seeded"]["route_ns"] = 1_000_000
        choice["whole"]["route_ns"] = 10_000_000
        choice["seed_to_fallback_ns"] = 10_000_000
        result = endgame_overlap.summarize_report(report)
        self.assertEqual(result["route_only_overlap_ns"], 1_000_000)
        self.assertEqual(result["ideal_overlap_upper_ns"], 10_000_000)
        del choice["seed_to_fallback_ns"]
        with self.assertRaisesRegex(ValueError, "launch interval"):
            endgame_overlap.summarize_report(report)

    def test_cancel_missing_trace_and_work_mismatch(self):
        report = self.report()
        with self.assertRaisesRegex(ValueError, "stopped"):
            endgame_overlap.summarize_report(dict(report, stopped_early=True))
        report["phases"][0]["expansions"] += 1
        with self.assertRaisesRegex(ValueError, "sum"):
            endgame_overlap.summarize_report(report)
        del report["phases"][0]["endgame_attempts"]
        with self.assertRaisesRegex(ValueError, "missing"):
            endgame_overlap.summarize_report(report)

    @staticmethod
    def write_sweep(directory, reports):
        runs = []
        for r, trace in enumerate(reports, 1):
            trace = dict(trace, expansions=17, searches=7, connections=2, connections_routed=2, seconds=1)
            off = dict(trace, phases=[dict(trace["phases"][0])])
            del off["phases"][0]["endgame_attempts"]
            for variant, report in (("trace", trace), ("off", off)):
                folder = directory / f"r{r}_{variant}"
                folder.mkdir(exist_ok=True)
                (folder / "board.json").write_text(json.dumps(report))
                runs.append({"board": "board", "round": r, "variant": variant, "stopped_early": False, "expansions": 17,
                             "searches": 7, "connections": 2, "connections_routed": 2, "router_seconds": 1})
        summary = {"variants": ["off", "trace"], "require_identical": True, "failures": [], "differences": [],
                   "rounds": len(reports), "boards": {"board": {}}, "runs": runs}
        (directory / "summary.json").write_text(json.dumps(summary))
        return summary

    def test_sweep_requires_both_controls_and_uses_this_rounds_report(self):
        with tempfile.TemporaryDirectory() as temp:
            directory = Path(temp)
            second = self.report()
            # The identity stays the same when only the measured durations change.
            pair = second["phases"][0]["endgame_attempts"][1]
            pair["seeded"]["route_ns"] = 4
            pair["whole"]["route_ns"] = 9
            pair["seed_to_fallback_ns"] = 7
            summary = self.write_sweep(directory, [self.report(), second])
            bound = endgame_overlap.summarize_sweep(directory)["board"]["ideal_overlap_upper_ns"]
            self.assertEqual(bound, {"min": 11, "median": 12, "max": 13})
            summary["runs"].pop()
            (directory / "summary.json").write_text(json.dumps(summary))
            with self.assertRaisesRegex(ValueError, "incomplete"):
                endgame_overlap.summarize_sweep(directory)

    def test_clean_up_counts_observed_rollbacks_and_models_only_successive_eligible_pairs(self):
        def attempt(net, revision, outcome, expansions):
            return dict(net=net, revision=revision, outcome=outcome, expansions=expansions,
                        route_ns=12, rollback_ns=0 if outcome == "committed" else 7, refreshed_conflicts=2,
                        search_window=[1, 1, 4, 4], old_box=[10, 10, 11, 11], proposed_box=[4, 4, 5, 5])
        choices = [attempt(2, 0, "committed", 10), dict(net=4, revision=1, outcome="no_vias"),
                   attempt(1, 1, "no_improvement", 6), attempt(5, 1, "new_conflict", 3)]
        phase = dict(cleanup_choices=choices, expansions=19, seconds=0.001)
        totals, signature = endgame_overlap.summarize_cleanup(phase)
        self.assertEqual((totals["attempts"], totals["commits"], totals["rollbacks"]), (3, 1, 2))
        self.assertEqual((totals["rollback_ns"], totals["neighbor_counts_restored"]), (14, 4))
        self.assertEqual(totals["prior_commit_boxes_intersecting_next_eligible_window_pairs"], 1)
        choices[2]["search_window"] = [0, 0, -1, -1]
        disjoint, _ = endgame_overlap.summarize_cleanup(phase)
        self.assertEqual(disjoint["prior_commit_boxes_intersecting_next_eligible_window_pairs"], 0)
        choices[2]["search_window"] = [1, 1, 4, 4]
        self.assertEqual(totals["modeled_one_ahead"], {"adjacent_eligible_pairs": 2, "stale_whole_board_snapshots": 1})
        choices[-1]["rollback_ns"] = 99
        self.assertEqual(signature, endgame_overlap.summarize_cleanup(phase)[1])
        choices[-1]["revision"] = 0
        with self.assertRaisesRegex(ValueError, "revision"):
            endgame_overlap.summarize_cleanup(phase)

    def test_residual_sweep_requires_clean_up_and_crew_on_each_trace(self):
        with tempfile.TemporaryDirectory() as temp:
            directory = Path(temp)
            self.write_sweep(directory, [self.report(), self.report()])
            with self.assertRaisesRegex(ValueError, "residual"):
                endgame_overlap.summarize_sweep(directory, require_residual=True)
            for variant in ("trace", "off"):
                path = directory / f"r1_{variant}" / "board.json"
                report = json.loads(path.read_text())
                phase = dict(phase="cleanup", expansions=0, searches=0, seconds=0.002)
                report["phases"].append(phase)
                if variant == "trace":
                    phase["cleanup_choices"] = []
                    report["work"] = dict(spec_replicas=1, crew_profile=dict(pages_tracked=True, final_wait_ns=20, phase_drain_sum_ns=40,
                        preparing_at_final_wait=1, cancelled_queued=2, cancelled_active=3, discarded_done=4,
                        cancel_to_done_sum_ns=100, process_peak_private_bytes=None, replicas=[
                            dict(prepared=True, prepare_ns=15, sync_ns=20, sync_calls=2,
                                 peak_page_bytes=1024, peak_by_array={"nodes": 640, "sites": 512})]))
                path.write_text(json.dumps(report))
                (directory / f"r2_{variant}" / "board.json").write_text(json.dumps(report))
            measured = endgame_overlap.summarize_sweep(directory, True)["board"]["rounds"][1]
            self.assertEqual(measured["cleanup"]["attempts"], 0)
            self.assertEqual(measured["existing_crew"]["replicas"][0]["peak_page_bytes"], 1024)
            self.assertEqual(measured["existing_crew"]["final_wait_ns"], 20)
            path = directory / "r2_trace" / "board.json"
            report = json.loads(path.read_text())
            report["phases"][-1]["cleanup_choices"].append(dict(net=3, revision=0, outcome="no_vias"))
            path.write_text(json.dumps(report))
            with self.assertRaisesRegex(ValueError, "ordered clean-up choices differ"):
                endgame_overlap.summarize_sweep(directory, True)

    def test_same_total_cannot_hide_distinct_attempts(self):
        with tempfile.TemporaryDirectory() as temp:
            directory = Path(temp)
            for change in ("net", "order", "verdict", "work", "seed", "missing net"):
                with self.subTest(change=change):
                    second = self.report()
                    rows = second["phases"][0]["endgame_attempts"]
                    if change == "net":
                        rows[0]["net"] = 0
                    elif change == "order":
                        rows.reverse()
                    elif change == "verdict":
                        rows[1]["kept"] = "whole"
                    elif change == "work":
                        rows[0]["seeded"]["expansions"] -= 1
                        rows[0]["whole"]["expansions"] += 1
                    elif change == "seed":
                        rows[-1].update(has_seed=True, seeded={"expansions": 0, "route_ns": 0}, seed_to_fallback_ns=0)
                    else:
                        del rows[0]["net"]
                    self.write_sweep(directory, [self.report(), second])
                    with self.assertRaisesRegex(ValueError, "attempts differ|selection identity"):
                        endgame_overlap.summarize_sweep(directory)


class ViolationIdentity(unittest.TestCase):
    def test_signature_ignores_item_order(self):
        self.assertEqual(kr.violation_signature(viol("clearance", "b", "a")),
                         kr.violation_signature(viol("clearance", "a", "b")))

    def test_signature_falls_back_to_description(self):
        v = {"type": "t", "items": [{"description": "pad 1"}]}
        self.assertEqual(kr.violation_signature(v), "t|pad 1")

    def test_removed_violation_does_not_hide_a_new_one(self):
        base = {"signatures": [kr.violation_signature(viol("clearance", "a", "b"))]}
        routed = {"signatures": [kr.violation_signature(viol("clearance", "c", "d"))]}
        self.assertEqual(len(kr.new_violations(routed, base)), 1)

    def test_multiplicity_is_respected(self):
        s = kr.violation_signature(viol("silk_overlap", "a"))
        self.assertEqual(kr.new_violations({"signatures": [s, s]}, {"signatures": [s]}), [s])
        self.assertEqual(kr.new_violations({"signatures": [s]}, {"signatures": [s, s]}), [])


class CheckerComparison(unittest.TestCase):
    def setUp(self):
        # Synthetic arc. KiCad 10.0.9 reports its centre, and the start of the straight track.
        self.arc = {"uuid": "arc-id", "description": "Track (arc) [A] on F.Cu, length 15.7080 mm",
                    "pos": {"x": 15, "y": 15}}
        track = {"uuid": "track-id", "description": "Track [B] on F.Cu, length 10.0000 mm",
                 "pos": {"x": 10, "y": 9.6}}
        self.error = {"type": "clearance", "items": [track, self.arc],
                      "description": "Clearance violation ( clearance 0.2000 mm; actual 0.1500 mm)"}
        self.finding = {"net": "A", "other": "B", "x_mm": 15, "y_mm": -15,
                        "clearance": {"layer": "F.Cu", "actual_um": 155, "other_x_mm": 10, "other_y_mm": -9.6}}

    def compare(self, findings, errors, baseline=(), counts=None):
        return kr.compare_clearances({"verifier_violations": findings},
                                     {"clearances": errors, "violation_types": counts or {}},
                                     {"signatures": list(baseline)})

    def check_board(self, copper, *, measure=False, all_errors=False, via_dsn=False, run_router=False):
        fixture = os.environ.get("KR_VERIFY_FIXTURE")
        router = os.environ.get("KR_ROUTER")
        if not shutil.which("kicad-cli") or ((measure or via_dsn) and not fixture):
            if os.environ.get("KR_REQUIRE_LIVE") == "1":
                self.fail("The clearance check needs kicad-cli and KR_VERIFY_FIXTURE")
            self.skipTest("The clearance check needs kicad-cli and KR_VERIFY_FIXTURE")
        if run_router and not router and os.environ.get("KR_REQUIRE_LIVE") == "1":
            self.fail("The live router report check needs KR_ROUTER")
        with tempfile.TemporaryDirectory() as d:
            board = os.path.join(d, "clearance.kicad_pcb")
            board_text = f"""(kicad_pcb (version 20241229) (generator "pcbnew")
 (general (thickness 1.6))
 (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
 (setup (pad_to_mask_clearance 0))
 (net 0 "") (net 1 "A") (net 2 "B")
 (gr_rect (start 0 0) (end 40 40) (stroke (width 0.1) (type default)) (fill no) (layer "Edge.Cuts"))
 {copper}
)"""
            with open(board, "w", encoding="utf-8") as f:
                f.write(board_text)
            report = None
            cli_report = None
            used_pcbnew = False
            if via_dsn:
                dsn = os.path.join(d, "clearance.dsn")
                if not kr.use_no_swig():
                    pcbnew = kr._pcbnew()
                    loaded = pcbnew.LoadBoard(board)
                    self.assertTrue(pcbnew.ExportSpecctraDSN(loaded, dsn))
                    used_pcbnew = True
                else:
                    dsn_text = kr._noswig().export_dsn_text(
                        board_text, "clearance.dsn", board_path=board, keep_tracks=True)
                    with open(dsn, "w", encoding="utf-8") as f:
                        f.write(dsn_text)
                proc = kr.run_hidden([fixture, dsn], capture_output=True, check=True, text=True)
                report = json.loads(proc.stdout)
                if run_router and router:
                    out_ses = os.path.join(d, "clearance.ses")
                    rep_path = os.path.join(d, "clearance.route.json")
                    kr.run_hidden([router, "--input", dsn, "--output", out_ses, "--report", rep_path],
                                  capture_output=True, check=True, text=True)
                    with open(rep_path, encoding="utf-8") as f:
                        cli_report = json.load(f)
            elif measure:
                proc = kr.run_hidden([fixture, board], capture_output=True, check=True, text=True)
                report = json.loads(proc.stdout)
            drc = kr.drc(board, all_track_errors=all_errors)
            if via_dsn:
                return report, drc, cli_report, used_pcbnew
            return report, drc

    def test_measured_segments(self):
        # Move one start by 40 nm, then put it at the junction. Both checkers read the same file.
        a = '(segment (start 10 10) (end 20 10) (width 0.25) (layer "F.Cu") (net 1))'
        b = '(segment (start 10 10.4) (end 20 10.4) (width 0.25) (layer "F.Cu") (net 2))'
        for y in ("10.00004", "10"):
            with self.subTest(start=y):
                other = f'(segment (start 10 {y}) (end 17 8) (width 0.25) (layer "F.Cu") (net 1))'
                # The default DRC can stop after the first error on the common track.
                report, drc = self.check_board("\n".join([a, b, other]), measure=True, all_errors=True)
                findings = report["verifier_violations"]
                self.assertEqual(len(findings), 2)
                self.assertEqual(len(drc["clearances"]), 2)
                c = kr.compare_clearances(report, drc, {"signatures": []})
                self.assertEqual(c["disagreements"], [])
                if y == "10":
                    self.assertEqual(c["matched"], 0)
                    self.assertEqual([u["reason"] for u in c["uncompared"]], ["ambiguous_items"])
                else:
                    gaps = sorted(f["clearance"]["actual_um"] for f in findings)
                    self.assertAlmostEqual(gaps[0], 149.96)
                    self.assertAlmostEqual(gaps[1], 150)
                    self.assertEqual(c["matched"], 2)
                    self.assertEqual(c["uncompared"], [])
                    table = bh.checker_table([dict(board="segments", checker_comparison=c)], ["segments"])
                    self.assertIn("| within tolerance |", table[0])
                    self.assertIn("| segments | 0 | 2 | 0 | no |", table)
                    for error in drc["clearances"]:
                        self.assertIn("actual 0.1500 mm", error["description"])

    def test_measured_rounding_limit_and_one_sided_finding(self):
        for y, expected in (("10.4001", 150.05), ("10.45055", 200.5)):
            with self.subTest(gap=expected):
                report, drc = self.check_board(f"""
 (segment (start 10 10.00005) (end 20 10.00005) (width 0.25) (layer "F.Cu") (net 1))
 (segment (start 10 {y}) (end 20 {y}) (width 0.25) (layer "F.Cu") (net 2))""", measure=True)
                finding, = report["verifier_violations"]
                self.assertAlmostEqual(finding["clearance"]["actual_um"], expected)
                c = kr.compare_clearances(report, drc, {"signatures": []})
                self.assertEqual(c["uncompared"], [])
                if expected == 150.05:
                    self.assertEqual(c["matched"], 1)
                    self.assertEqual(c["disagreements"], [])
                else:
                    # The verifier includes the routed margin. A KiCad pass gives no gap.
                    self.assertEqual(drc["clearances"], [])
                    event, = c["disagreements"]
                    self.assertEqual(event["reason"], "verifier_only")
                    self.assertAlmostEqual(event["verifier_um"], 200.5)
                    self.assertIsNone(event["kicad_um"])
                    saved = bh.condense(bench_row("segments", 0, 0, 0, checker_comparison=c))
                    self.assertEqual(saved["checker_comparison"]["disagreements"], [event])
                    self.assertIn("| segments | 1 | 0 | 0 | no |", bh.checker_table([saved], ["segments"]))

    def test_measured_roundrect_corner_arc_discrepancy(self):
        # Round-rectangle pad (radius 2.0 mm) exported to DSN as a circumscribed polygon.
        # The net B track sits 150 um from the true arc along a DSN polygon vertex.
        copper = """
 (footprint "Test:Pad" (layer "F.Cu") (at 15 15)
  (property "Reference" "J1" (at 0 0 0) (layer "F.SilkS"))
  (pad "1" smd roundrect (at 0 0) (size 4 4) (layers "F.Cu") (roundrect_rratio 0.5) (net 1 "A"))
 )
 (footprint "Test:Pad" (layer "F.Cu") (at 30 30)
  (property "Reference" "J2" (at 0 0 0) (layer "F.SilkS"))
  (pad "1" smd circle (at 0 0) (size 1 1) (layers "F.Cu") (net 2 "B"))
 )
 (segment (start 11.3161 15.7774) (end 15.2453 11.2429) (width 0.25) (layer "F.Cu") (net 2))"""
        report, drc, cli_report, _ = self.check_board(copper, via_dsn=True, run_router=True)
        finding, = report["verifier_violations"]
        if cli_report is not None:
            # The hyperroute CLI report measures the same exported DSN polygon.
            self.assertEqual(cli_report["verifier_violations"], [])
            existing, = cli_report["existing_violations"]
            self.assertAlmostEqual(existing["clearance"]["actual_um"], finding["clearance"]["actual_um"], places=6)
            self.assertEqual((existing["x_mm"], existing["y_mm"]), (finding["x_mm"], finding["y_mm"]))
            self.assertEqual((existing["clearance"]["other_x_mm"], existing["clearance"]["other_y_mm"]),
                             (finding["clearance"]["other_x_mm"], finding["clearance"]["other_y_mm"]))
        c = kr.compare_clearances(report, drc, {"signatures": []})
        self.assertEqual(c["matched"], 0)
        self.assertEqual(c["uncompared"], [])
        event, = c["disagreements"]
        self.assertEqual(event["reason"], "distance")
        self.assertEqual(event["kicad_um"], 150.0)
        # Both exporters use the KiCad 10.0.9 corner polygon after item 371.
        self.assertAlmostEqual(event["verifier_um"], 144.894, delta=0.1)
        self.assertAlmostEqual(event["delta_um"], 5.106, delta=0.1)
        row = dict(bench_row("arc", 1, 1, 1), checker_comparison=c)
        with tempfile.TemporaryDirectory() as d:
            results = os.path.join(d, "results.json")
            with open(results, "w", encoding="utf-8") as f:
                json.dump([row], f)
            history = os.path.join(d, "history")
            bh.record(results, "fixture", "abc", machine="test", kicad="10.0.9", history=history)
            saved = bh.load(history)[0]["routers"]["hyperroute"][0]
        self.assertEqual(saved["checker_comparison"], c)
        self.assertIn("| arc | 1 | 0 | 0 | no |", bh.checker_table([saved], ["arc"]))

    def test_measured_copper_arc_dsn_drop(self):
        # KiCad ExportSpecctraDSN replaces a copper arc with its straight start-to-end chord.
        copper = """
 (footprint "Test:Pad" (layer "F.Cu") (at 10 15)
  (property "Reference" "J1" (at 0 0 0) (layer "F.SilkS"))
  (pad "1" smd circle (at 0 0) (size 0.5 0.5) (layers "F.Cu") (net 1 "A"))
 )
 (footprint "Test:Pad" (layer "F.Cu") (at 10 9.6)
  (property "Reference" "J2" (at 0 0 0) (layer "F.SilkS"))
  (pad "1" smd circle (at 0 0) (size 0.5 0.5) (layers "F.Cu") (net 2 "B"))
 )
 (arc (start 10 15) (mid 15 10) (end 20 15) (width 0.25) (layer "F.Cu") (net 1) (uuid "38620d67-90e4-44d6-9cde-3bf218663852"))
 (segment (start 10 9.60) (end 20 9.60) (width 0.25) (layer "F.Cu") (net 2) (uuid "28a1d5f3-d091-4e09-b844-df58d0c51952"))"""
        report, drc, _, used_pcbnew = self.check_board(copper, via_dsn=True)
        c = kr.compare_clearances(report, drc, {"signatures": []})
        if used_pcbnew:
            self.assertEqual(report["verifier_violations"], [])
            self.assertEqual(c["uncompared"], [])
            event, = c["disagreements"]
            self.assertEqual(event["reason"], "kicad_only")
            self.assertIsNone(event["verifier_um"])
            self.assertEqual(event["kicad_um"], 150.0)
            self.assertIn("38620d67-90e4-44d6-9cde-3bf218663852", [item["uuid"] for item in event["kicad"]["items"]])
        else:
            # The SWIG-free exporter samples the arc into chords whose starts differ from KiCad's arc centre.
            self.assertTrue(c["disagreements"])

    def test_arc_with_synthetic_verifier_input(self):
        _, routed = self.check_board("""(arc (start 10 15) (mid 15 10) (end 20 15) (width 0.25) (layer "F.Cu") (net 1) (uuid "38620d67-90e4-44d6-9cde-3bf218663852"))
 (segment (start 10 9.60) (end 20 9.60) (width 0.25) (layer "F.Cu") (net 2) (uuid "28a1d5f3-d091-4e09-b844-df58d0c51952"))""")
        c = kr.compare_clearances({"verifier_violations": [self.finding]}, routed, {"signatures": []})
        self.assertEqual(len(c["disagreements"]), 1)
        event = c["disagreements"][0]
        self.assertEqual((event["verifier_um"], event["kicad_um"], event["delta_um"]), (155, 150, 5))
        self.assertIn("38620d67-90e4-44d6-9cde-3bf218663852", [item["uuid"] for item in event["kicad"]["items"]])

    def test_one_arc_difference_survives_history(self):
        c = self.compare([self.finding], [self.error])
        self.assertEqual(len(c["disagreements"]), 1)
        event = c["disagreements"][0]
        self.assertEqual(event["kicad"]["items"][1], self.arc)
        self.assertEqual((event["verifier_um"], event["kicad_um"], event["delta_um"]), (155, 150, 5))
        self.assertEqual(c["uncompared"], [])
        row = dict(bench_row("arc", 1, 1, 1), checker_comparison=c)
        with tempfile.TemporaryDirectory() as d:
            results = os.path.join(d, "results.json")
            with open(results, "w", encoding="utf-8") as f:
                json.dump([row], f)
            history = os.path.join(d, "history")
            bh.record(results, "fixture", "abc", machine="test", kicad="10.0.9", history=history)
            saved = bh.load(history)[0]["routers"]["hyperroute"][0]
        self.assertEqual(saved["checker_comparison"], c)
        old = bh.condense(bench_row("old", 1, 1, 1))
        self.assertNotIn("checker_comparison", old)
        self.assertEqual(bh.checker_table([old], ["old"]), [])
        entry = dict(label="fixture", commit="abc", date="2026-12-19", routers={"hyperroute": [old, saved]})
        block = bh.version_block(entry, ["arc", "old"], {})
        self.assertIn("| arc | 1 | 0 | 0 | no |", block)
        self.assertIn("| old | unavailable | | | |", block)
        entry["routers"]["hyperroute"] = [old]
        self.assertIn("| old | unavailable | | | |", bh.series_section("pc", [entry]))

    def test_match_in_either_order_and_with_report_rounding(self):
        for gap in (150, 149.96):
            self.finding["clearance"]["actual_um"] = gap
            self.error["items"].reverse()
            c = self.compare([self.finding], [self.error])
            self.assertEqual(c["matched"], 1)
            self.assertEqual(c["disagreements"], [])
        self.finding["net"] = "U{slash}A"
        self.arc["description"] = "Track (arc) [U/A] on F.Cu"
        self.assertEqual(self.compare([self.finding], [self.error])["matched"], 1)
        clean = self.compare([], [])
        self.assertIn("| arc | 0 | 0 | 0 | no |",
                      bh.checker_table([dict(board="arc", checker_comparison=clean)], ["arc"]))

    def test_only_router_names_use_dsn_escapes(self):
        self.arc["description"] = "Track (arc) [U{slash}A] on F.Cu"
        self.finding["clearance"]["actual_um"] = 150
        self.finding["net"] = "U{brace}slash}A"
        self.assertEqual(self.compare([self.finding], [self.error])["matched"], 1)
        self.finding["net"] = "U{slash}A"
        self.assertEqual(self.compare([self.finding], [self.error])["matched"], 0)
        changes = {"U{slash}A": {"clearance": [200, 150]}}
        self.assertEqual(kr.attribute_fab_error(self.error, changes)["matches"], ["U{slash}A"])

    def test_gap_tolerance_includes_both_limits(self):
        for gap in (149.95, 150.05, 149.949, 150.051):
            with self.subTest(gap=gap):
                self.finding["clearance"]["actual_um"] = gap
                c = self.compare([self.finding], [self.error])
                if 149.95 <= gap <= 150.05:
                    self.assertEqual(c["matched"], 1)
                    self.assertEqual(c["disagreements"], [])
                else:
                    self.assertEqual(c["matched"], 0)
                    self.assertEqual([e["delta_um"] for e in c["disagreements"]], [0.051])

    def test_incomplete_measurements_and_positions(self):
        del self.finding["clearance"]["actual_um"]
        c = self.compare([self.finding], [self.error])
        self.assertEqual(c["disagreements"], [])
        self.assertEqual([u["reason"] for u in c["uncompared"]], ["missing_distance"])
        self.assertIsNone(c["uncompared"][0]["verifier_um"])
        self.assertEqual(c["uncompared"][0]["kicad_um"], 150)
        for source, key in ((self.finding, "y_mm"), (self.arc["pos"], "x")):
            with self.subTest(key=key), mock.patch.dict(source, {key: None}):
                c = self.compare([self.finding], [self.error])
                self.assertEqual(c["matched"], 0)
                self.assertEqual(c["disagreements"], [])
                self.assertEqual([u["reason"] for u in c["uncompared"]], ["unknown_items"] * 2)

    def test_only_new_errors_count_and_zero_is_a_measurement(self):
        self.error["description"] = "Clearance violation ( clearance 0.2000 mm; actual 0.0000 mm)"
        signature = kr.violation_signature(self.error)
        c = self.compare([], [self.error, self.error], [signature])
        self.assertEqual(len(c["disagreements"]), 1)
        e = c["disagreements"][0]
        self.assertEqual((e["reason"], e["kicad_um"], e["verifier_um"]), ("kicad_only", 0, None))
        self.finding["clearance"]["actual_um"] = 0
        self.assertEqual(self.compare([self.finding], [self.error])["matched"], 1)

    def test_layer_and_position_identify_distinct_pairs_on_the_same_nets(self):
        for change in ({"layer": "B.Cu"}, {"other_x_mm": 10.000001}):
            self.finding["clearance"].update(change)
            c = self.compare([self.finding], [self.error])
            self.assertEqual([e["reason"] for e in c["disagreements"]], ["verifier_only", "kicad_only"])
            self.assertIsNone(c["disagreements"][0]["kicad_um"])
            self.finding["clearance"]["layer"] = "F.Cu"

    def test_uncertain_evidence_is_not_a_measurement(self):
        self.assertIsNone(kr.compare_clearances({"existing_violations": []}, {"clearances": []}, {}))
        self.assertIsNone(kr.compare_clearances({"verifier_violations": []}, {}, {}))
        cases = [(self.compare([self.finding], [], counts={"clearance": 499}), "truncated"),
                 (self.compare([self.finding], [self.error, self.error]), "ambiguous_items"),
                 (self.compare([], [dict(self.error, items=[])]), "unknown_items"),
                 (self.compare([self.finding], [dict(self.error, description="No gap")]), "missing_distance")]
        gap = dict(self.finding["clearance"])
        del gap["other_x_mm"]
        uncertain = self.compare([dict(self.finding, clearance=gap)], [self.error])
        self.assertEqual(len(uncertain["uncompared"]), 2)
        self.assertEqual(uncertain["disagreements"], [])
        for c, reason in cases:
            self.assertEqual(c["disagreements"], [])
            self.assertEqual(c["uncompared"][0]["reason"], reason)


class FileIdentity(unittest.TestCase):
    def test_same_file_through_aliases(self):
        with tempfile.TemporaryDirectory() as d:
            f = os.path.join(d, "board.kicad_pcb")
            open(f, "w").close()
            self.assertTrue(kr.same_file(f, os.path.join(d, ".", "board.kicad_pcb")))
            self.assertFalse(kr.same_file(f, os.path.join(d, "other.kicad_pcb")))
            if hasattr(os, "symlink"):
                try:
                    link = os.path.join(d, "linkdir")
                    os.symlink(d, link)
                except OSError:
                    return  # symlinks unavailable (e.g. Windows without privilege)
                self.assertTrue(kr.same_file(f, os.path.join(link, "board.kicad_pcb")))
                self.assertTrue(kr.same_file(os.path.join(d, "new.ses"), os.path.join(link, "new.ses")))

    def test_project_rules_follow_the_board_stem(self):
        with tempfile.TemporaryDirectory() as d:
            src = os.path.join(d, "a.kicad_pcb")
            with open(os.path.join(d, "a.kicad_pro"), "w") as f:
                json.dump({"board": {"design_settings": {"rules": {"min_copper_edge_clearance": 0.3,
                                                                    "min_clearance": 0.15,
                                                                    "min_hole_clearance": 0.25,
                                                                    "min_hole_to_hole": 0.2}}}}, f)
            dst = os.path.join(d, "out", "a.routed.kicad_pcb")
            os.makedirs(os.path.dirname(dst))
            (Path(d) / "out" / "a.routed.kicad_dru").write_text("stale")
            kr.copy_project_rules(src, dst)
            self.assertTrue(os.path.exists(os.path.join(d, "out", "a.routed.kicad_pro")))
            self.assertFalse(os.path.exists(os.path.join(d, "out", "a.routed.kicad_dru")))  # stale one removed
            args = kr.project_rules(src)
            self.assertEqual(args[args.index("--edge-clearance-um") + 1], "300.0")
            self.assertIn("--hole-to-hole-um", args)
            self.assertEqual(kr.project_rules(os.path.join(d, "missing.kicad_pcb")), [])


class RouterCommands(unittest.TestCase):
    def test_hyperroute_gets_rules_and_report(self):
        kind, cmd = kr.router_command("build/hyperroute", "b.dsn", "b.ses", "b.json", ["--edge-clearance-um", "300"], ["-v"])
        self.assertEqual(kind, "hyperroute")
        self.assertEqual(cmd, ["build/hyperroute", "--input", "b.dsn", "--output", "b.ses", "--report", "b.json",
                               "--edge-clearance-um", "300", "-v"])

    def test_jar_is_freerouting_run_headless(self):
        old = os.environ.pop("KR_JAVA", None)
        try:
            kind, cmd = kr.router_command("tools/Freerouting-2.2.4.JAR", "b.dsn", "b.ses", "b.json", ["--x"], ["-mp", "20"])
            self.assertEqual(kind, "freerouting")
            self.assertEqual(cmd, ["java", "-jar", "tools/Freerouting-2.2.4.JAR", "-de", "b.dsn", "-do", "b.ses",
                                   "--gui.enabled=false", "-da", "-mp", "20"])
            os.environ["KR_JAVA"] = "/opt/jdk25/bin/java"
            _, cmd = kr.router_command("fr.jar", "b.dsn", "b.ses", "b.json", [], [])
            self.assertEqual(cmd[0], "/opt/jdk25/bin/java")
        finally:
            os.environ.pop("KR_JAVA", None)
            if old is not None:
                os.environ["KR_JAVA"] = old

    def test_template_substitutes_placeholders(self):
        kind, cmd = kr.router_command("/opt/fast route/fr -de {dsn} -do {ses} --report={report}",
                                      "a b.dsn", "o.ses", "r.json", ["--rules-only-for-kr"], ["-v"])
        self.assertEqual(kind, "template")  # quoting is shlex's: a path with spaces needs quotes
        self.assertEqual(cmd, ["/opt/fast", "route/fr", "-de", "a b.dsn", "-do", "o.ses", "--report=r.json", "-v"])
        _, cmd = kr.router_command("'/opt/fast route/fr' {dsn} -o {ses}", "x.dsn", "y.ses", "r", [], [])
        self.assertEqual(cmd, ["/opt/fast route/fr", "x.dsn", "-o", "y.ses"])

    def test_windows_paths_keep_their_backslashes(self):
        self.assertEqual(kr.split_command(r"C:\Py\python.exe C:\a\r.py {pcb} {pcb_out}", windows=True),
                         [r"C:\Py\python.exe", r"C:\a\r.py", "{pcb}", "{pcb_out}"])
        self.assertEqual(kr.split_command('"C:\\Program Files\\fr.exe" -de {dsn} \'x y\'', windows=True),
                         ["C:\\Program Files\\fr.exe", "-de", "{dsn}", "x y"])
        self.assertEqual(kr.split_command("'/opt/a b/fr' {dsn}", windows=False), ["/opt/a b/fr", "{dsn}"])

    def test_quoted_paths_survive_splitting(self):
        for windows in (False, True):
            arg = kr.quote_arg("/tmp/my routers/fr.jar" if not windows else r"C:\my routers\fr.jar", windows=windows)
            parts = kr.split_command(f"java -jar {arg} -de {{dsn}}", windows=windows)
            self.assertEqual(parts[2], "/tmp/my routers/fr.jar" if not windows else r"C:\my routers\fr.jar")
        self.assertEqual(kr.quote_arg(r"C:\tools\fr.exe", windows=True), r"C:\tools\fr.exe")

    def test_template_needs_ses(self):
        with self.assertRaises(ValueError):
            kr.router_command("tool {dsn}", "a.dsn", "a.ses", "r", [], [])

    def test_board_template(self):
        kind, cmd = kr.router_command("python3 r.py {pcb} {pcb_out} --x", "a.dsn", "a.ses", "r", ["--kr-only"], ["-v"],
                                      pcb="in.kicad_pcb", pcb_out="out.kicad_pcb")
        self.assertEqual((kind, cmd), ("template-pcb", ["python3", "r.py", "in.kicad_pcb", "out.kicad_pcb", "--x", "-v"]))
        with self.assertRaises(ValueError):
            kr.router_command("r {pcb_out}", "a.dsn", "a.ses", "r", [], [], pcb="i", pcb_out="o")
        with self.assertRaises(ValueError):
            kr.router_command("r {pcb} {pcb_out}", "a.dsn", "a.ses", "r", [], [])

    def test_kinds(self):
        self.assertEqual(kr.router_kind("build/hyperroute"), "hyperroute")
        self.assertEqual(kr.router_kind("x/FR.Jar"), "freerouting")
        self.assertEqual(kr.router_kind("autoroute {dsn} -o {ses}"), "template")
        self.assertEqual(kr.router_kind("krt {pcb} {pcb_out}"), "template-pcb")
        self.assertEqual(kr.split_label("python3 /x/autoroute.py {pcb} {pcb_out}")[0], "python3")


class Labels(unittest.TestCase):
    def test_explicit_label(self):
        self.assertEqual(kr.split_label("fast=/opt/fr -de {dsn} -do {ses}"), ("fast", "/opt/fr -de {dsn} -do {ses}"))
        self.assertEqual(kr.split_label("kr-v9=build/hyperroute"), ("kr-v9", "build/hyperroute"))

    def test_label_from_file_name(self):
        self.assertEqual(kr.split_label("build/hyperroute"), ("hyperroute", "build/hyperroute"))
        self.assertEqual(kr.split_label("/x/freerouting-2.5.0.jar"), ("freerouting-2.5.0", "/x/freerouting-2.5.0.jar"))
        self.assertEqual(kr.split_label("/opt/bin/autoroute {dsn} -o {ses}")[0], "autoroute")

    def test_equals_in_a_path_is_not_a_label(self):
        self.assertEqual(kr.split_label("/tmp/a=b/hyperroute"), ("hyperroute", "/tmp/a=b/hyperroute"))
        self.assertEqual(kr.split_label("tool --opt=1 {dsn} {ses}")[0], "tool")


class ProfileBuild(unittest.TestCase):
    def test_profile_generation_links_all_core_executables(self):
        # Use the Catch2 sources from this build. Do not fetch a second copy.
        catch = Path(os.environ.get("KR_ROUTER", "build/hyperroute")).resolve().parent / "_deps" / "catch2-src"
        if not (sys.platform == "linux" and catch.is_dir() and all(shutil.which(x) for x in ("cmake", "ninja", "g++"))):
            self.skipTest("Needs Linux, CMake, Ninja, GCC and a local Catch2 source tree")
        with tempfile.TemporaryDirectory() as d:
            root = Path(HERE).parents[1]
            config = subprocess.run(["cmake", "-S", root, "-B", d, "-G", "Ninja", "-DCMAKE_CXX_COMPILER=g++",
                                     f"-DFETCHCONTENT_SOURCE_DIR_CATCH2={catch}", "-DKR_PGO=GENERATE",
                                     f"-DKR_PGO_DATA={d}/profiles"], capture_output=True, text=True)
            self.assertEqual(config.returncode, 0, config.stdout + config.stderr)
            commands = subprocess.check_output(["ninja", "-C", d, "-t", "commands"], text=True).splitlines()
            for target in ("hyperroute", "tests/kr_tests", "tests/kr_verify_fixture", "fuzz_kicad_pcb"):
                with self.subTest(target=target):
                    link, = [line for line in commands if f" -o {target} " in line]
                    self.assertIn("-flto", link)
                    self.assertIn("-fprofile-generate", link)


class Scoring(unittest.TestCase):
    def test_score(self):
        self.assertEqual(kr.score(200, 12), {"connections": 200, "routed": 188, "unconnected": 12, "percent": 94.0})

    def test_score_of_nothing_to_route(self):
        self.assertEqual(kr.score(0, 0)["percent"], 100.0)

    def test_plain_net_name(self):
        self.assertEqual(kr.plain_net_name("/CLKIN{slash}EXTAL"), "/CLKIN/EXTAL")
        self.assertEqual(kr.plain_net_name("a{space}b{colon}{backslash}{dblquote}{quote}{lt}{gt}{brace}x"), "a b:\\\"'<>{x")
        self.assertEqual(kr.plain_net_name("{tab}{return}"), "\t\n")
        self.assertEqual(kr.plain_net_name("Net-(U1-{Pad1})"), "Net-(U1-{Pad1})")  # braces that are no code stay
        self.assertEqual(kr.plain_net_name("{unknown}{slash"), "{unknown}{slash")
        self.assertEqual(kr.plain_net_name(""), "")

    def test_open_nets_are_read_from_the_drc_reports_items(self):
        # The shape of KiCad 10.0.8's report, from coldfire routed by `main` on 2026-11-22.
        items = [{"description": "Missing connection between items", "type": "unconnected_items",
                  "items": [{"description": "Pad 2 [GND] of C115 on Top_layer"},
                            {"description": "Pad 56 [GND] of U102 on Top_layer"}]},
                 {"items": [{"description": "Pad 26 [Net-(BDM_PORT101-P22-Pad26)] of BDM_PORT101 on all copper layers"},
                            {"description": "Pad 1 [Net-(BDM_PORT101-P22-Pad26)] of TA-101 on all copper layers"}]},
                 {"items": [{"description": "Track [/CLKIN{slash}EXTAL] on F.Cu, length 1.2 mm"}]},
                 {"items": [{"description": "Via [/BUS[3]] on F.Cu - B.Cu"}, {"description": "Pad 1 [GND] of R1"}]},
                 {"items": [{"description": "no net named"}, {"description": "Pad 7 [GND] of U1 on F.Cu"}]},
                 {"items": [{"description": "something else"}, {}]},
                 {}]
        self.assertEqual(kr.open_nets(items), {"GND": 2, "Net-(BDM_PORT101-P22-Pad26)": 1, "/CLKIN{slash}EXTAL": 1,
                                               "/BUS[3]": 1, "": 2})
        self.assertEqual(kr.open_nets([]), {})

    def test_net_field_excludes_pad_and_reference_indices(self):
        items = [{"items": [{"description": text}]} for text in (
            "Pad 1 [GND] of R[1] on F.Cu",
            "Pad A[2] [DATA[3]] of U[1] on all copper layers",
            "Pad [4] [DATA[3]] of U2",
            "Pad A[2] of U[1] on F.Cu",
        )]
        self.assertEqual(kr.open_nets(items), {"GND": 1, "DATA[3]": 2, "": 1})

    def test_literal_escape_in_drc_and_pour_names(self):
        opens = kr.open_nets([{"items": [{"description": f"Track [{name}] on F.Cu"}]}
                              for name in ("U/A", "U{slash}A")])
        self.assertEqual(opens, {"U/A": 1, "U{slash}A": 1})
        self.assertEqual(kr.open_not_reported(opens, {}, left_alone=["U{slash}A"]), ["U/A"])
        self.assertEqual(kr.open_not_reported(opens, {"unrouted_nets": ["U{slash}A"]}), ["U{slash}A"])
        self.assertEqual(kr.open_not_reported(opens, {"pins_not_found": [{"net": "U{brace}slash}A"}]}), ["U/A"])

    def test_open_not_reported_is_what_kicad_counts_open_and_the_report_does_not_name(self):
        open_by_kicad = {"GND": 1, "Net-(BDM_PORT101-P22-Pad26)": 1, "/CLKIN/EXTAL": 2, "+5V": 3, "/lost": 1}
        report = {"unrouted_nets": ["GND", "/CLKIN{slash}EXTAL"], "pins_not_found": [{"net": "/lost", "pin": "U9-1"}]}
        # coldfire before plan item 37: the net of the quoted part is open and nowhere in the report
        self.assertEqual(kr.open_not_reported(open_by_kicad, report), ["+5V", "Net-(BDM_PORT101-P22-Pad26)"])
        self.assertEqual(kr.open_not_reported(open_by_kicad, report, left_alone=["+5V"]), ["Net-(BDM_PORT101-P22-Pad26)"])
        self.assertEqual(kr.open_not_reported(open_by_kicad, {}), sorted(open_by_kicad))  # a report from before item 37
        self.assertEqual(kr.open_not_reported({}, report), [])
        self.assertEqual(kr.open_not_reported({"GND": 1}, {"pins_not_found": [{}]}), ["GND"])
        # Plan item 36: a pad the report names off the board accounts for its net's open
        # connection; another net KiCad counts open is still named.
        off = {"off_board_pads": [{"pad": "C20-1", "net": "GND", "why": "outside the board outline"}, {}]}
        self.assertEqual(kr.open_not_reported({"GND": 3, "/MIX": 1}, off), ["/MIX"])

    def test_run_options(self):
        self.assertEqual(kr.split_run_options(["--keep-pours", "--route-timeout", "60", "-v"]), (True, 60.0, ["-v"]))
        self.assertEqual(kr.split_run_options(["--route-timeout=7.5"]), (False, 7.5, []))
        self.assertEqual(kr.split_run_options(["--route-timeout"]), (False, None, ["--route-timeout"]))
        self.assertEqual(kr.split_run_options([]), (False, None, []))


FAKE_ROUTER = """import sys, time
dsn, ses, mode = sys.argv[1], sys.argv[2], sys.argv[3]
if mode in ("ok", "partial-exit", "slow-with-file"):
    with open(ses, "w") as f:
        f.write("(session x)")
if mode == "slow-with-file" or mode == "slow":
    time.sleep(30)
sys.exit(3 if mode in ("partial-exit", "fail") else 0)
"""


class RunPipeline(unittest.TestCase):
    """kicad_roundtrip.run with KiCad stubbed out: which router outcomes get scored."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix="router test ")
        d = self.tmp.name
        script = os.path.join(d, "fake_router.py")
        self.router = f"{kr.quote_arg(sys.executable)} {kr.quote_arg(script)}"
        with open(script, "w") as f:
            f.write(FAKE_ROUTER)
        self.saved = {n: getattr(kr, n) for n in ("prepare", "drc", "import_ses", "copper_stats", "project_rules",
                                                  "unconnected_count", "connection_counts", "finish_routed_board",
                                                  "class_width_issues")}
        self.refills = []
        self.drc_refills = []
        out = os.path.join(d, "out")

        def prepare(board, outdir, keep_pours=False, reader=None):
            os.makedirs(outdir, exist_ok=True)
            stripped, dsn = os.path.join(outdir, "b.kicad_pcb"), os.path.join(outdir, "b.dsn")
            open(dsn, "w").close()
            open(stripped, "w").close()
            return (stripped, dsn, ["GND"]) if keep_pours else (stripped, dsn)

        def drc(path, report=None, refill=False):
            self.drc_refills.append((os.path.basename(path), refill))
            routed = path.endswith(".routed.kicad_pcb")
            sigs = ["clearance|u1|u2"] if routed else []
            return {"unconnected": 3 if routed else 10, "signatures": sigs, "violations": len(sigs),
                    "physical_report": drc_pair(sigs)["drc"],
                    "report": path[:-len(".kicad_pcb")] + (".drc.json" if routed else ".unrouted.drc.json")}

        def unconnected_count(path, refill=False, reader=None):
            self.refills.append((os.path.basename(path), refill))
            return 3 if path.endswith(".routed.kicad_pcb") else 10

        # Plan item 36: `run` scores through connection_counts. self.off_board is the pads
        # KiCad's geometry would find off the board, each costing one connection of both counts.
        self.off_board = []

        def connection_counts(path, refill=False, reader=None):
            n = unconnected_count(path, refill)
            return {"unconnected": n - len(self.off_board), "unconnected_all": n, "off_board_pads": list(self.off_board),
                    "unconnected_source": "kicad-cli" if n == 3 else "geometry"}

        kr.prepare = prepare
        kr.drc = drc
        kr.import_ses = lambda b, s, o, reader=None: open(o, "w").close() or o
        kr.copper_stats = lambda p, reader=None: {"tracks": 1, "track_mm": 2.0, "vias": 3}
        kr.class_width_issues = lambda p, reader=None: []
        kr.project_rules = lambda b: []
        kr.unconnected_count = unconnected_count
        kr.connection_counts = connection_counts
        kr.finish_routed_board = lambda stripped, routed, reader=None: self.refills.append(("finished", routed))
        self.out = out

    def tearDown(self):
        for n, f in self.saved.items():
            setattr(kr, n, f)
        self.tmp.cleanup()

    def run_mode(self, mode, timeout=None, keep_pours=False, refill=None):
        router = f"{self.router} {{dsn}} {{ses}} {mode}"
        return kr.run("/boards/b.kicad_pcb", self.out, router, [], keep_pours=keep_pours,
                      route_timeout=timeout, refill=refill)

    def test_final_checker_evidence_reaches_the_scored_row(self):
        def run_tree(cmd, timeout):
            with open(cmd[cmd.index("--output") + 1], "w") as f:
                f.write("(session x)")
            with open(cmd[cmd.index("--report") + 1], "w") as f:
                json.dump({"verifier_violations": []}, f)
            return 0, "", ""

        plain_drc = kr.drc
        kr.drc = lambda *args, **kw: dict(plain_drc(*args, **kw), clearances=[], signatures=[], violations=0)
        with mock.patch.object(kr, "run_tree", run_tree):
            row = kr.run("/boards/b.kicad_pcb", self.out, "hyperroute", [])
        self.assertEqual(row["checker_comparison"], {
            "disagreements": [], "uncompared": [], "matched": 0, "truncated": False})

    def test_explicit_refill_controls_both_drc_and_scoring(self):
        import connectivity_score as cs

        for enabled in (False, True):
            row = self.run_mode("ok", keep_pours=not enabled, refill=enabled)
            expected = [("b.kicad_pcb", enabled), ("b.routed.kicad_pcb", enabled)]
            self.assertEqual(self.drc_refills[-2:], expected)
            self.assertEqual(self.refills[-3:], expected + [("b.kicad_pcb", False)])  # original, as saved
            kr.rescore([row])
            self.assertEqual(self.refills[-2:], expected)
            with mock.patch.object(cs, "score_kicad_pair", side_effect=RuntimeError("stop")) as replay:
                with self.assertRaisesRegex(RuntimeError, "stop"):
                    cs.score_bench_run([row], self.out)
            self.assertIs(replay.call_args.kwargs["refill_baseline"], enabled)
            self.assertIs(replay.call_args.kwargs["refill_routed"], enabled)
        self.assertEqual(kr.replay_refill({"router_kind": "template-pcb"}), (False, True))

    def test_paired_board_template_keeps_all_three_refill_modes(self):
        import paired_bench as pb

        template = f"{self.router} {{pcb}} {{pcb_out}} ok"
        board = dict(board="b", dsn_path="b.dsn", pcb_path="/boards/b.kicad_pcb",
                     derived_project_rules=[], explicit_rule_args=[])
        cfg = dict(pb.prepare_arm_configs([("template", template, [])])[0], arm_key="template")
        keys = set()
        for flag, expected in ((None, (False, True)), (False, (False, False)), (True, (True, True))):
            mode = pb.make_verification_mode(verify="drc", refill=flag)
            keys.add(pb.sha256_canonical(mode))
            result, _ = pb._default_arm_runner(board, cfg, self.out, mode)
            self.assertEqual(result["status"], "ok")
            self.assertEqual(kr.replay_refill(result), expected)
            self.assertEqual(tuple(v for _, v in self.drc_refills[-2:]), expected)
        self.assertEqual(len(keys), 3)

    def test_success_is_scored_by_kicad(self):
        r = self.run_mode("ok", keep_pours=True)
        self.assertNotIn("error", r)
        self.assertEqual(r["router_kind"], "template")
        self.assertEqual(r["score"]["routed"], 7)
        self.assertEqual(r["score"]["count_method"], {"connections": "geometry", "unconnected": "kicad-cli"})
        self.assertEqual(r["new_violations"], [kr.violation_signature(r["drc"]["physical_report"]["violations"][0])])
        self.assertEqual(r["copper"]["vias"], 3)
        self.assertEqual(r["pour_nets"], ["GND"])
        self.assertFalse(r["timed_out"])
        self.assertNotIn("router", r)  # only hyperroute writes a report

    @unittest.skipUnless(os.name == "posix", "the stand-in for the router is an executable script")
    def test_hyperroutes_row_names_the_nets_kicad_counts_open_and_its_report_does_not(self):
        # Plan item 37: a connection the router never knew of (a pin its reader lost) is in no
        # figure of its report. The row carries the nets KiCad counts open that the report omits.
        fake = os.path.join(self.tmp.name, "hyperroute")
        with open(fake, "w") as f:
            f.write("#!%s\nimport json, sys\na = sys.argv\n"
                    "with open(a[a.index('--output') + 1], 'w') as f: f.write('(session x)')\n"
                    "with open(a[a.index('--report') + 1], 'w') as f: "
                    "json.dump({'unrouted_nets': ['/told'], 'pins_not_found': [{'net': '/pin', 'pin': 'U9-1'}]},"
                    " f)\nsys.exit(2)\n" % sys.executable)
        os.chmod(fake, 0o755)
        plain_drc = kr.drc

        def drc(path, report=None, refill=False):
            return dict(plain_drc(path, report, refill), unconnected_nets={"/told": 1, "/pin": 1, "GND": 2, "/lost": 1})

        kr.drc = drc
        r = kr.run("/boards/b.kicad_pcb", self.out, fake, [], keep_pours=True)
        self.assertNotIn("error", r)
        self.assertEqual(r["router_kind"], "hyperroute")
        self.assertEqual(r["router"]["unrouted_nets"], ["/told"])
        self.assertEqual(r["open_not_reported"], ["/lost"])  # GND is a pour net this run left to its pour
        # A DRC result without the nets (an older harness's) gives an empty list, not an error.
        kr.drc = plain_drc
        self.assertEqual(kr.run("/boards/b.kicad_pcb", self.out, fake, [])["open_not_reported"], [])

    def test_round_trip_stages_are_timed_apart(self):
        r = self.run_mode("ok")
        st = r["stages"]
        self.assertEqual(sorted(st), sorted(["export", "route", "baseline_drc", "import", "drc", "score", "original"]))
        # the routing the board came with is read from the board as given, its pours as the file has them
        self.assertEqual(r["original"], {"tracks": 1, "track_mm": 2.0, "vias": 3, "unconnected": 10,
                                         "unconnected_source": "geometry"})
        self.assertIn(("b.kicad_pcb", False), self.refills)
        self.assertTrue(all(v >= 0 for v in st.values()))
        self.assertEqual(st["route"], r["route_seconds"])
        share = kr.round_trip_share(st)
        self.assertTrue(0 <= share <= 1)
        # A router that fails stops the clock after the baseline DRC: no import or DRC stage.
        bad = self.run_mode("no-session")
        self.assertIn("error", bad)
        self.assertEqual(sorted(bad["stages"]), ["baseline_drc", "export", "route"])
        self.assertIsNone(kr.round_trip_share(bad["stages"]))

    def test_a_board_that_came_unrouted_has_no_original_routing(self):
        kr.copper_stats = lambda p, reader=None: {"tracks": 0, "track_mm": 0.0, "vias": 0}
        asked = []
        kr.connection_counts = lambda path, reader=None: asked.append(path) or {"unconnected": 5, "unconnected_source": "pcbnew"}
        self.assertIsNone(kr.original_routing("/boards/b.kicad_pcb"))
        self.assertEqual(asked, [])
        kr.copper_stats = lambda p, reader=None: {"tracks": 0, "track_mm": 0.0, "vias": 2}  # vias alone are routing
        self.assertEqual(kr.original_routing("/boards/b.kicad_pcb"),
                         {"tracks": 0, "track_mm": 0.0, "vias": 2, "unconnected": 5, "unconnected_source": "pcbnew"})
        self.assertEqual(asked, ["/boards/b.kicad_pcb"])

    def test_round_trip_share(self):
        self.assertAlmostEqual(kr.round_trip_share({"export": 1, "route": 6, "import": 1, "drc": 2}), 0.4)
        self.assertIsNone(kr.round_trip_share({}))
        self.assertIsNone(kr.round_trip_share(None))
        self.assertIsNone(kr.round_trip_share({"export": 0, "route": 0, "import": 0, "drc": 0}))

    def test_template_with_a_session_counts_despite_its_exit_code(self):
        r = self.run_mode("partial-exit")
        self.assertEqual(r["router_exit"], 3)
        self.assertIn("score", r)

    def test_no_session_is_an_error(self):
        r = self.run_mode("fail")
        self.assertEqual(r["error"], "router exited with 3")
        self.assertNotIn("score", r)

    def test_timeout_keeps_a_session_on_disk(self):
        r = self.run_mode("slow-with-file", timeout=2)
        self.assertTrue(r["timed_out"])
        self.assertIsNone(r["router_exit"])
        self.assertEqual(r["score"]["routed"], 7)
        self.assertLess(r["route_seconds"], 20)

    def test_timeout_without_a_session(self):
        r = self.run_mode("slow", timeout=2)
        self.assertEqual(r["error"], "timeout")

    def test_board_writing_router(self):
        script = os.path.join(self.tmp.name, "board_router.py")
        with open(script, "w") as f:
            f.write("import shutil, sys\nopen(sys.argv[2], 'w').write('(kicad_pcb)')\n")
        template = f"{kr.quote_arg(sys.executable)} {kr.quote_arg(script)} {{pcb}} {{pcb_out}}"
        r = kr.run("/boards/b.kicad_pcb", self.out, template, [])
        self.assertEqual(r["router_kind"], "template-pcb")
        self.assertEqual(r["score"]["routed"], 7)
        self.assertIn(("b.routed.kicad_pcb", True), self.refills)  # its own pours are refilled
        self.assertTrue(any(x[0] == "finished" for x in self.refills))

    def test_rescore_from_saved_boards(self):
        r = self.run_mode("ok")
        r["score"] = {"routed": -1}
        rows = kr.rescore([r, {"board": "x", "error": "timeout"}])
        self.assertEqual(rows[0]["score"]["routed"], 7)
        self.assertEqual(rows[1], {"board": "x", "error": "timeout"})
        os.remove(os.path.join(self.out, "b.routed.kicad_pcb"))
        r["score"] = "kept"
        self.assertEqual(kr.rescore([r])[0]["score"], "kept")  # no board on disk: left alone

    def test_rescore_command_keeps_a_single_result_a_single_result(self):
        path = os.path.join(self.tmp.name, "one.json")
        with open(path, "w") as f:
            json.dump({"board": "b", "error": "timeout"}, f)
        self.assertEqual(kr.main(["x", "rescore", path]), 0)
        with open(path) as f:
            self.assertEqual(json.load(f), {"board": "b", "error": "timeout"})
        with open(path, "w") as f:
            json.dump([{"board": "b", "error": "timeout"}], f)
        self.assertEqual(kr.main(["x", "rescore", path]), 0)
        with open(path) as f:
            self.assertEqual(json.load(f), [{"board": "b", "error": "timeout"}])

    def test_stale_session_is_never_scored(self):
        os.makedirs(self.out, exist_ok=True)
        with open(os.path.join(self.out, "b.ses"), "w") as f:
            f.write("(old session)")
        r = self.run_mode("fail")
        self.assertIn("error", r)


class BenchmarkGraph(unittest.TestCase):
    def setUp(self):
        self.boards = ["a", "b"]
        self.rows = [dict(board=b, label=r, score=kr.score(10, 0, 1), route_seconds=2.5,
                          copper=dict(vias=4, tracks=15), new_violations=[])
                     for r in ("hyperroute", "krt") for b in self.boards]

    def summary(self):
        return benchmark_graph.summarize(self.boards, self.rows)

    def test_partial_coverage_never_looks_like_a_fast_clean_run(self):
        self.rows[-1] = dict(label="krt", board="b", error="timeout", route_seconds=1200)
        self.rows[2]["new_violations"] = ["clearance", "clearance"]
        result = self.summary()
        self.assertEqual(result["hyperroute"].seconds, 5)
        self.assertEqual(result["hyperroute"].clean, 2)
        krt = result["krt"]
        self.assertEqual((krt.scored, krt.timeouts, krt.clean, krt.errors), (1, 1, 0, 2))
        self.assertEqual((krt.routed, krt.total, krt.vias, krt.tracks), (10, 20, 4, 15))
        self.assertEqual(krt.seconds, 1202.5)
        self.assertEqual(result["freerouting"].scored, 0)
        self.assertIsNone(result["freerouting"].seconds)
        self.rows[-1].update(error="no result: its run did not reach this board", route_seconds=0)
        self.assertIsNone(self.summary()["krt"].seconds)
        self.rows[2]["router_version"] = "version 1"
        self.rows[3]["router_version"] = "version 2"
        with self.assertRaisesRegex(ValueError, "Mixed versions"):
            self.summary()

    def test_keep_a_scored_timeout_and_flag_it(self):
        self.rows[-1].update(timed_out=True, route_seconds=1200, score=kr.score(10, 4, 1))
        krt = self.summary()["krt"]
        self.assertEqual((krt.scored, krt.timeouts, krt.clean, krt.routed), (2, 1, 1, 16))
        self.assertEqual(krt.seconds, 1202.5)

    def test_require_the_same_boards_and_a_valid_reference(self):
        for field in (dict(board="other"), dict(score=kr.score(11, 0, 1)),
                      dict(score=kr.score(10, 0, 2)), dict(route_seconds=float("nan")),
                      dict(new_violations=None), dict(label="hyperroute")):
            with self.subTest(field=field), self.assertRaises(ValueError):
                benchmark_graph.summarize(self.boards, self.rows[:-1] + [dict(self.rows[-1], **field)])
        for rows in (self.rows[1:], self.rows[:2], self.rows + self.rows[:1]):
            with self.assertRaises(ValueError):
                benchmark_graph.summarize(self.boards, rows)

    def test_build_both_suites_from_merged_files(self):
        import xml.etree.ElementTree as ET
        self.assertEqual(list(benchmark_graph.NAMES), ["hyperroute", *orr.ROUTERS])
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp)
            for suite, boards in benchmark_graph.suites().items():
                rows = [dict(self.rows[0], label=router, board=b, router_version="<script>|[url](x)")
                        for router in ("hyperroute", "krt") for b in boards]
                (folder / f"benchmark-{suite}.json").write_text(json.dumps(rows), encoding="utf-8")
            benchmark_graph.build(folder, folder / "chart", "a" * 40, "lfarrand/hyperroute", 123)
            svg = (folder / "chart/summary.svg").read_text(encoding="utf-8")
            table = (folder / "chart/README.md").read_text(encoding="utf-8")
            ET.fromstring(svg)
            self.assertIn("80/80", svg)
            self.assertIn("210/210", svg)
            self.assertIn("HyperRoute", svg)
            self.assertIn("No result", svg)
            self.assertIn("actions/runs/123", table)
            self.assertIn("aaaaaaaa", table)
            self.assertNotIn("<script>", table + svg)
            self.assertNotIn("[url]", table + svg)


class Table(unittest.TestCase):
    def row(self, label, board, routed, conns, secs, new=(), timed_out=False):
        return {**drc_pair(new), "board": board, "label": label, "route_seconds": secs, "timed_out": timed_out,
                "score": kr.score(conns, conns - routed), "copper": {"vias": 4, "track_mm": 12.5},
                "new_violations": list(new)}

    def test_rows_and_totals(self):
        rows = [self.row("kr", "a", 10, 10, 1.0), self.row("fr", "a", 8, 10, 30.0, new=["clearance|x|y"], timed_out=True),
                self.row("kr", "b", 5, 10, 2.0), {"board": "b", "label": "fr", "error": "timeout", "route_seconds": 99}]
        md = bench.table(rows)
        self.assertIn("| a | kr | 10/10 | 100.0 | 1.00 | 4 | 12.5 | 0 |", md)
        self.assertIn('| a | fr | 8/10 | 80.0 | 30.00 (cap) | 4 | 12.5 | 1 {"clearance": 1} |', md)
        self.assertIn("| b | fr | timeout |", md)
        self.assertIn("| kr | 2/2 | 15/20 (75.0%) | 3.0 | 0 |", md)
        # fr timed out on b: it counts as nothing routed against the 10 connections kr saw there
        self.assertIn("| fr | 1/2 | 8/20 (40.0%) | 30.0 | 1 |", md)

    def test_write_json_retries_a_windows_lock(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = os.path.join(tmp, "out.json")
            bench.write_json(path, ["one"])
            replace = os.replace
            attempts = []

            def locked_once(src, dst):
                attempts.append(src)
                if len(attempts) == 1:
                    raise PermissionError("locked")
                replace(src, dst)

            with mock.patch.object(os, "name", "nt"), mock.patch.object(os, "replace", locked_once):
                bench.write_json(path, ["one", "two"])
            self.assertEqual(attempts, [path + ".tmp"] * 2)
            with open(path, encoding="utf-8") as f:
                self.assertEqual(json.load(f), ["one", "two"])

    def test_main_runs_every_router_on_every_board(self):
        calls = []

        def fake_run_tree(cmd, timeout):
            calls.append((cmd, timeout))
            board, router = os.path.splitext(os.path.basename(cmd[3]))[0], cmd[5]
            if board == "slow":
                return None, "", ""
            if board == "broken":
                return 1, "", "Traceback: boom"
            row = {"board": board, "route_seconds": 1.5, "score": kr.score(10, 2), "new_violations": [],
                   "copper": {"vias": 1, "track_mm": 3.0}, "timed_out": False}
            if router == "build/hyperroute":
                row["router"] = {"clearance_min_ratio": 1.005, "tight_segment_share": 0.0}
            return 0, "noise\n" + json.dumps(row) + "\n", ""

        saved_rt, saved_argv = bench.run_tree, sys.argv
        bench.run_tree = fake_run_tree
        try:
            with tempfile.TemporaryDirectory() as d:
                js, md = os.path.join(d, "r.json"), os.path.join(d, "r.md")
                sys.argv = ["bench.py", "--out", d, "--json", js, "--md", md, "--route-timeout", "60", "--keep-pours",
                            "--router", "build/hyperroute", "--router", "fr=/x/fr.jar", "--router", "ar=ar {dsn} -o {ses}",
                            "/b/ok.kicad_pcb", "/b/slow.kicad_pcb", "/b/broken.kicad_pcb", "--", "--time-limit-s", "5"]
                self.assertEqual(bench.main(), 0)
                rows = json.loads(Path(js).read_text(encoding="utf-8"))
                self.assertEqual(len(rows), 9)
                self.assertEqual([r["label"] for r in rows[:3]], ["hyperroute", "fr", "ar"])
                self.assertEqual(rows[0]["clearance_min_ratio"], 1.005)
                self.assertEqual(rows[0]["tight_segment_share"], 0.0)
                self.assertNotIn("clearance_min_ratio", rows[1])
                self.assertNotIn("tight_segment_share", rows[3])
                self.assertEqual(rows[3]["error"], "timeout")
                self.assertEqual(rows[3]["label"], "hyperroute")
                self.assertEqual(rows[3]["route_seconds"], 960)
                self.assertIn("boom", rows[6]["error"])
                self.assertIn("| hyperroute | 1/3 | 8/10 (80.0%)", Path(md).read_text(encoding="utf-8"))
        finally:
            bench.run_tree, sys.argv = saved_rt, saved_argv
        kr_cmd, timeout = calls[0]
        self.assertEqual(timeout, 960)  # route cap + 900 s for prepare and DRC
        self.assertEqual(kr_cmd[-2:], ["--time-limit-s", "5"])  # extra options reach hyperroute only
        self.assertIn("--keep-pours", kr_cmd)
        self.assertEqual(kr_cmd[kr_cmd.index("--route-timeout") + 1], "60.0")
        self.assertNotIn("--time-limit-s", calls[1][0])
        self.assertEqual(calls[1][0][4], os.path.join(d, "fr"))  # one output folder per router
        self.assertEqual(calls[2][0][5], "ar {dsn} -o {ses}")

    def test_boards_folder_runs_each_board_with_its_manifest_entry(self):
        calls = []

        def fake_run_tree(cmd, timeout):
            calls.append(cmd)
            board = os.path.splitext(os.path.basename(cmd[3]))[0]
            row = {"board": board, "route_seconds": 1.5, "score": kr.score(10, 2), "new_violations": [],
                   "copper": {"vias": 1, "track_mm": 3.0}, "timed_out": False,
                   "router": {"stopped_early": board == "ruled"}}
            return 0, json.dumps(row) + "\n", ""

        def run(argv):
            sys.argv = ["bench.py"] + argv
            out = io.StringIO()
            errs.truncate(0)
            errs.seek(0)
            with contextlib.redirect_stdout(out), contextlib.redirect_stderr(errs):
                code = bench.main()
            return code, out.getvalue()

        errs = io.StringIO()

        saved_rt, saved_argv = bench.run_tree, sys.argv
        bench.run_tree = fake_run_tree
        try:
            with tempfile.TemporaryDirectory() as d:
                folder, js = os.path.join(d, "my-boards"), os.path.join(d, "r.json")
                write_board(folder, "plain")
                write_board(os.path.join(folder, "sub"), "ruled", PRO, DRU)
                # no manifest: the folder as it stands, no pours kept, nothing synthetic
                code, text = run(["--router", "build/hyperroute", "--out", d, "--json", js, "--boards", folder])
                self.assertEqual(code, 0)
                self.assertEqual([os.path.relpath(c[3], folder) for c in calls],
                                 ["plain.kicad_pcb", os.path.join("sub", "ruled.kicad_pcb")])
                self.assertFalse(any("--keep-pours" in c for c in calls))
                rows = json.loads(Path(js).read_text(encoding="utf-8"))
                self.assertEqual([(r["corpus"], r["manifest"]["board"], r.get("synthetic")) for r in rows],
                                 [("my-boards", "plain", None), ("my-boards", "ruled", None)])
                self.assertEqual(rows[1]["manifest"]["largest_clearance_mm"], 2.5)
                self.assertIn("Corpus `my-boards`:", text)
                self.assertNotIn("ynthetic", text)
                self.assertIn("| ruled | hyperroute | 8/10 | 80.0 | 1.50 (limit) |", text)   # the router's own limit
                self.assertIn("(limit): the router reached its `--time-limit-s`", text)
                self.assertIn("| plain | hyperroute | 8/10 | 80.0 | 1.50 |", text)
                # a synthetic manifest that keeps one board's pours
                corpus.write(folder, corpus.build(folder, synthetic=True, source="made up", keep_pours=["ruled"]))
                del calls[:]
                code, text = run(["--router", "build/hyperroute", "--out", d, "--json", js, "--boards", folder + os.sep])
                self.assertEqual(code, 0)
                self.assertEqual(["--keep-pours" in c for c in calls], [False, True])
                rows = json.loads(Path(js).read_text(encoding="utf-8"))
                self.assertEqual([(r["corpus"], r["synthetic"], r["corpus_source"]) for r in rows],
                                 [("my-boards", True, "made up")] * 2)
                self.assertIn("SYNTHETIC", text)
                self.assertEqual(text.count("| ruled (synthetic) |"), 3)   # manifest, results and stage tables
                # --keep-pours on the command keeps every board's pours: the rows and the table say so
                # (the manifest on disk has plain's pours stripped)
                del calls[:]
                code, text = run(["--router", "build/hyperroute", "--out", d, "--json", js, "--keep-pours",
                                  "--boards", folder])
                self.assertEqual(["--keep-pours" in c for c in calls], [True, True])
                self.assertEqual([r["manifest"]["keep_pours"] for r in json.loads(Path(js).read_text(encoding="utf-8"))], [True, True])
                self.assertEqual(text.count(", kept |"), 2)
                self.assertNotIn("stripped", text)
                self.assertEqual([b["keep_pours"] for b in corpus.load(folder)["boards"]], [False, True])  # disk untouched
                with open(js) as f:
                    self.assertEqual([b["keep_pours"] for b in bh.corpus_of(json.load(f))["boards"]], [True, True])
                # Review of #30: an --out inside the corpus would be read as corpus boards next time
                del calls[:]
                for out in (os.path.join(folder, "bench-out"), folder, os.path.join(folder, "sub", "..")):
                    with self.assertRaises(SystemExit):
                        run(["--router", "build/hyperroute", "--out", out, "--boards", folder])
                    self.assertIn("is inside the corpus", errs.getvalue())
                self.assertEqual(calls, [])  # refused before anything is routed
                self.assertFalse(bench.inside(d, folder))
                self.assertTrue(bench.inside(os.path.join(folder, "x", "y"), folder + os.sep))
                with mock.patch("os.path.commonpath", side_effect=ValueError("different drives")):
                    self.assertFalse(bench.inside("D:\\out", "C:\\boards"))
                # a board given by path beside the folder carries no manifest entry
                other = write_board(os.path.join(d, "elsewhere"), "other")
                code, _ = run(["--router", "build/hyperroute", "--out", d, "--json", js, "--boards", folder, other])
                self.assertEqual([("corpus" in r, "synthetic" in r) for r in json.loads(Path(js).read_text(encoding="utf-8"))],
                                 [(False, False), (True, True), (True, True)])
                # the same board name twice: results are filed by name, so refuse
                with self.assertRaises(SystemExit):
                    run(["--router", "build/hyperroute", "--boards", folder, write_board(os.path.join(d, "x"), "plain")])
                self.assertIn("two boards share a name: plain", errs.getvalue())
                # a manifest that no longer matches the folder, and a folder with no board
                write_board(folder, "late")
                for bad, message in ((folder, "does not list the boards"), (os.path.join(d, "x", "none"), "no .kicad_pcb")):
                    with self.assertRaises(SystemExit):
                        run(["--router", "build/hyperroute", "--boards", bad])
                    self.assertIn(message, errs.getvalue())
                with self.assertRaises(SystemExit):
                    run(["--router", "build/hyperroute"])
                self.assertIn("--boards DIR", errs.getvalue())
        finally:
            bench.run_tree, sys.argv = saved_rt, saved_argv

    EXPLAINED = {"unrouted_details": [
        {"net": "+5V", "missing": 2, "reasons": ["no way out"], "explain": [
            {"pad": "J7-1", "kind": "plane fan-out", "stage": "no legal via site", "x_mm": 148.15, "y_mm": -96.25,
             "blockers": []},
            {"pad": "U1-3", "kind": "signal", "stage": "negotiation", "x_mm": 1.0, "y_mm": 2.0,
             "blockers": [{"net": "/A|B", "cells": 7, "reverse_cells": 2}, {"net": "GND"}]}]},
        {"net": "/X", "missing": 1, "reasons": ["dropped by the verifier", "again"]}]}

    def test_explain_rows(self):
        rows, pads = kr.explain_rows(self.EXPLAINED)
        self.assertEqual(rows, [("+5V", "J7-1", "plane fan-out", "", "148.150, 96.250", "no legal via site"),
                                ("+5V", "U1-3", "signal", "/A|B (7; 2 of its own), GND (0)", "1.000, -2.000", "negotiation"),
                                ("/X", "", "", "", "", "dropped by the verifier; again")])
        self.assertEqual(pads, ["J7-1", "U1-3", ""])
        self.assertEqual(kr.explain_rows({}), ([], []))

    def test_a_router_released_on_npm_is_installed_at_its_latest(self):
        calls = []

        def runner(cmd, cwd=None):
            calls.append((cmd, cwd))
            if cmd[0] == "npm":
                pkg = os.path.join(cwd, "node_modules", "@tscircuit", "capacity-autorouter")
                os.makedirs(pkg)
                with open(os.path.join(pkg, "package.json"), "w") as f:
                    json.dump({"version": "0.0.77"}, f)
            return ""

        with tempfile.TemporaryDirectory() as d:
            with mock.patch.object(orr.shutil, "which", return_value=None):   # no npm found: the bare name
                entry = orr.update_one("tscircuit", orr.ROUTERS["tscircuit"], d, runner=runner)
            self.assertEqual((entry["version"], entry["commit"], entry["licence"]), ("0.0.77", None, "MIT"))
            npm = [c for c in calls if c[0][0] == "npm"]
            self.assertEqual(npm, [(["npm", "install", "--no-audit", "--no-fund", "@tscircuit/capacity-autorouter@latest"],
                                    os.path.join(d, "tscircuit"))])
            with mock.patch.object(orr.shutil, "which", return_value=r"C:\\node\\npm.cmd"):   # Windows: npm is npm.cmd
                seen = []
                orr.update_one("tscircuit", orr.ROUTERS["tscircuit"], d, runner=lambda c, cwd=None: seen.append(c) or "")
                self.assertEqual([c[0] for c in seen if "install" in c], [r"C:\\node\\npm.cmd"])
            self.assertTrue(os.path.exists(os.path.join(d, "tscircuit", "package.json")))
            t = entry["template"]
            self.assertIn("tscircuit_bridge.py", t)
            self.assertIn(os.path.join(d, "tscircuit"), t)
            self.assertIn("{dsn}", t)
            self.assertIn("{ses}", t)
            self.assertIn("--time-limit {time_limit}", t)
            self.assertNotIn("{dir}", t)
            self.assertNotIn("{tools}", t)
            self.assertNotIn("{python}", t)
            orr.update_one("tscircuit", orr.ROUTERS["tscircuit"], d, runner=lambda c, cwd=None: "")  # a second time: no new package.json

    def test_merge_joins_runs_made_one_router_at_a_time(self):
        def row(board, label, routed, **extra):
            return dict({"board": board, "label": label, "route_seconds": 1.5,
                         "score": {"routed": routed, "connections": 10, "percent": 10.0 * routed},
                         "new_violations": []}, **extra)
        ours = [row("a", "hyperroute", 9), row("b", "hyperroute", 10)]
        theirs = [row("b", "fastroute", 7, router_version="tip v1-2-gabc"), row("a", "fastroute", 8, router_version="tip v1-2-gabc"),
                  row("c", "fastroute", 1, router_version="tip v1-2-gabc")]
        failed = [{"board": "a", "label": "krt", "error": "timeout", "route_seconds": 5}]
        rows = bench.merge_rows([ours, theirs, failed, ours])  # a run given twice adds nothing
        # Every router has a row on every board: a board its run never reached is "no result".
        self.assertEqual([(r["board"], r["label"]) for r in rows],
                         [(b, l) for b in "abc" for l in ("hyperroute", "fastroute", "krt")])
        gaps = [(r["board"], r["label"]) for r in rows if str(r.get("error", "")).startswith("no result")]
        self.assertEqual(gaps, [("b", "krt"), ("c", "hyperroute"), ("c", "krt")])
        self.assertEqual([r["router_version"] for r in bench.merge_rows([theirs[:1], ours]) if r["label"] == "fastroute"],
                         ["tip v1-2-gabc", "tip v1-2-gabc"])   # a filled row keeps the router's version
        self.assertEqual(bench.merge_rows([[], []]), [])
        self.assertEqual(bench.versions_table(rows), "| router | version |\n|---|---|\n| fastroute | tip v1-2-gabc |")
        self.assertIsNone(bench.versions_table(ours))
        with tempfile.TemporaryDirectory() as d:
            paths = []
            for i, run in enumerate((ours, theirs, failed)):
                paths.append(os.path.join(d, "r%d.json" % i))
                with open(paths[-1], "w") as f:
                    json.dump(run, f)
            md, js = os.path.join(d, "all.md"), os.path.join(d, "all.json")
            with contextlib.redirect_stdout(io.StringIO()) as out:
                self.assertEqual(bench.merge_main(paths, md, js), 0)
            text = Path(md).read_text(encoding="utf-8")
            self.assertEqual(out.getvalue(), text)
            self.assertIn("| a | fastroute | 8/10 |", text)
            # totals are over all three boards for every router, whatever its run reached
            self.assertIn("| hyperroute | 2/3 | 19/30 (63.3%) |", text)
            self.assertIn("| fastroute | 3/3 | 16/30 (53.3%) |", text)
            self.assertIn("| krt | 0/3 | 0/30 (0.0%) |", text)
            self.assertFalse(os.path.exists(js + ".tmp"))
            self.assertIn("| fastroute | tip v1-2-gabc |", text)
            self.assertEqual(json.loads(Path(js).read_text(encoding="utf-8")), bench.merge_rows([ours, theirs, failed]))
            # through the command line, with nothing routed
            p = subprocess.run([sys.executable, os.path.join(HERE, "..", "..", "tools", "bench.py"), "--merge"] + paths + ["--md", md],
                               capture_output=True, text=True)
            self.assertEqual(p.returncode, 0, p.stderr)
            self.assertIn("| a | krt | timeout |", p.stdout)
            empty = os.path.join(d, "empty.json")
            with open(empty, "w") as f:
                f.write("[]")
            with self.assertRaisesRegex(SystemExit, "no result rows"):
                bench.merge_main([empty], None, None)
            # a file cut off mid-write is left out with a note; the other runs still make their table
            cut = os.path.join(d, "cut.json")
            with open(cut, "w") as f:
                f.write('[{"board": "a", "lab')
            with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()) as err:
                self.assertEqual(bench.merge_main([cut, paths[0], os.path.join(d, "absent.json")], None, None), 0)
            self.assertIn("cut.json left out", err.getvalue())
            self.assertIn("absent.json left out", err.getvalue())
            with open(empty, "w") as f:
                f.write("{}")
            with self.assertRaisesRegex(SystemExit, "not a list"):
                bench.merge_main([empty], None, None)

    def test_merge_joins_sharded_router_runs_into_one_column(self):
        def row(board, label, routed, conns, sec=1.0, **extra):
            return dict({**drc_pair(), "board": board, "label": label, "route_seconds": sec,
                         "score": {"routed": routed, "connections": conns, "percent": round(100.0 * routed / conns, 1)},
                         "new_violations": []}, **extra)

        ver = "tip v0.12.1-124-gc9644392"
        hr = [row("ecc83-pp", "hyperroute", 20, 20), row("interf_u", "hyperroute", 197, 200),
              row("kit-dev-coldfire-xilinx_5213", "hyperroute", 530, 534), row("video", "hyperroute", 1424, 1458)]
        tm_small = [row("ecc83-pp", "tracemaker", 20, 20, 0.3, router_version=ver),
                    row("interf_u", "tracemaker", 200, 200, 131.1, router_version=ver)]
        tm_coldfire = [{"board": "kit-dev-coldfire-xilinx_5213", "label": "tracemaker",
                        "error": "timeout", "route_seconds": 1200.1, "router_version": ver}]
        tm_video_oom = [{"board": "video", "label": "tracemaker",
                         "error": "router exited with -9", "route_seconds": 710.0, "router_version": ver}]

        # Shards arrive out of canonical board order (e.g. coldfire, small, video from glob sorting);
        # hyperroute sets canonical board order and all three shards fold into one tracemaker column.
        merged = bench.merge_rows([hr, tm_coldfire, tm_small, tm_video_oom])
        self.assertEqual([(r["board"], r["label"]) for r in merged],
                         [(b, l) for b in ("ecc83-pp", "interf_u", "kit-dev-coldfire-xilinx_5213", "video")
                          for l in ("hyperroute", "tracemaker")])
        self.assertEqual(bench.versions_table(merged), f"| router | version |\n|---|---|\n| tracemaker | {ver} |")

        with tempfile.TemporaryDirectory() as d:
            paths = []
            for name, data in (("hr.json", hr), ("tm-coldfire.json", tm_coldfire),
                               ("tm-small.json", tm_small), ("tm-video.json", tm_video_oom)):
                p = os.path.join(d, name)
                with open(p, "w", encoding="utf-8") as f:
                    json.dump(data, f)
                paths.append(p)
            md = os.path.join(d, "demos.md")
            with contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(bench.merge_main(paths, md, None), 0)
            with open(md, encoding="utf-8") as f:
                text = f.read()
            self.assertIn("| interf_u | tracemaker | 200/200 | 100.0 | 131.10 |", text)
            self.assertIn("| kit-dev-coldfire-xilinx_5213 | tracemaker | timeout | | 1200.1 |", text)
            self.assertIn("| video | tracemaker | router exited with -9 | | 710.0 |", text)
            # 2 scored of 4 boards; total denominator includes coldfire (534) and video (1458).
            self.assertIn("| tracemaker | 2/4 | 220/2212 (9.9%) | 131.4 | 0 |", text)

            # If the video shard produced an empty list (or died before upload), small + coldfire
            # still merge and video gets a placeholder row carrying TraceMaker's version.
            empty_video = os.path.join(d, "tm-video-empty.json")
            with open(empty_video, "w", encoding="utf-8") as f:
                f.write("[]")
            partial = bench.merge_rows([hr, tm_small, tm_coldfire, []])
            vid_row = [r for r in partial if r["board"] == "video" and r["label"] == "tracemaker"][0]
            self.assertEqual(vid_row["error"], "no result: its run did not reach this board")
            self.assertEqual(vid_row["router_version"], ver)
            with contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(bench.merge_main(paths[:3] + [empty_video], md, None), 0)
            with open(md, encoding="utf-8") as f:
                partial_text = f.read()
            self.assertIn("| video | tracemaker | no result: its run did not reach this board |", partial_text)

    def test_unrouted_table(self):
        rows = [{"board": "a", "label": "hr", "synthetic": True, "router": self.EXPLAINED},
                {"board": "b", "label": "hr", "router": {"unrouted_details": [{"net": "/Y", "missing": 1, "reasons": ["r"]}]}},
                {"board": "c", "label": "fr"}, {"board": "d", "label": "hr", "error": "timeout"}]
        lines = bench.unrouted_table(rows).splitlines()
        self.assertEqual(lines[0], "| board | router | net | pad | kind | nets in the way (cells) | at (mm) | lost at |")
        self.assertEqual(len(lines), 5)  # the heading, its rule, and a's three rows: b was not asked to explain
        self.assertEqual(lines[2], "| a (synthetic) | hr | +5V | J7-1 | plane fan-out |  | 148.150, 96.250 | no legal via site |")
        self.assertIn("| /A\\|B (7; 2 of its own), GND (0) |", lines[3])  # a bar in a net name does not split the cell
        self.assertTrue(lines[4].startswith("| a (synthetic) | hr | /X |  |  |  |  | dropped by the verifier; again |"))
        self.assertEqual(bench.unrouted_table(rows[1:]), "")

    def test_unreported_table(self):
        rows = [{"board": "a", "label": "hr", "synthetic": True, "open_not_reported": ["/x|y", "Net-(TA-101-Pad1)"],
                 "router": {"connections_not_attempted": 0, "pins_not_found": []}},
                {"board": "b", "label": "hr", "open_not_reported": [],
                 "router": {"connections_not_attempted": 2,
                            "pins_not_found": [{"net": "/n", "pin": "TA-999-1"}, {"net": "/n", "pin": "U9-A 1"}]}},
                {"board": "c", "label": "hr", "open_not_reported": [], "router": {"pins_not_found": []}},
                {"board": "d", "label": "fr"}, {"board": "e", "label": "hr", "error": "timeout"},
                {"board": "f", "label": "old", "open_not_reported": ["/z"], "router": {}}]
        lines = bench.unreported_table(rows).splitlines()
        self.assertEqual(lines[0], "| board | router | open by KiCad's count, not in the router's report | "
                                   "connections not attempted | pins not found (net) |")
        self.assertEqual(lines[1], "|---|---|---|---|---|")
        self.assertEqual(lines[2], "| a (synthetic) | hr | /x\\|y, Net-(TA-101-Pad1) | 0 |  |")
        self.assertEqual(lines[3], "| b | hr |  | 2 | TA-999-1 (/n), U9-A 1 (/n) |")
        self.assertEqual(lines[4], "| f | old | /z | 0 |  |")  # a report from before the field: 0, not an error
        self.assertEqual(len(lines), 5)  # c, d and e have nothing to show
        self.assertEqual(bench.unreported_table(rows[2:5]), "")
        self.assertEqual(bench.unreported_table([]), "")

    def test_original_table(self):
        rows = [{"board": "a", "label": "hr", "score": kr.score(10, 0), "copper": {"vias": 30, "track_mm": 150.0},
                 "original": {"tracks": 90, "vias": 20, "track_mm": 100.0, "unconnected": 0}},
                {"board": "b", "label": "hr", "synthetic": True, "score": kr.score(10, 4), "copper": {"vias": 5, "track_mm": 9.0},
                 "original": {"tracks": 3, "vias": 0, "track_mm": 0.0, "unconnected": 2}},
                {"board": "c", "label": "hr", "score": kr.score(10, 0), "copper": {"vias": 1, "track_mm": 1.0}, "original": None},
                {"board": "d", "label": "hr", "error": "timeout", "original": {"tracks": 1, "vias": 1, "track_mm": 1.0}},
                {"board": "e", "label": "hr", "score": kr.score(10, 0),
                 "original": {"tracks": 1, "vias": 2, "track_mm": 4.0, "unconnected": 0}},
                {"board": "f", "label": "hr", "score": kr.score(10, 0), "copper": {"vias": 5, "track_mm": 9.0},
                 "original": {"tracks": 3, "vias": 0, "track_mm": 3.0, "unconnected": 0}},
                {"board": "g", "label": "hr", "score": kr.score(10, 0), "copper": {"vias": 5, "track_mm": 9.0},
                 "original": {"tracks": 3, "vias": 1, "track_mm": 3.0}}]
        text = bench.original_table(rows)
        self.assertIn("| a | hr | 0 | 0 | 30 | 20 | 1.50x | 150.0 | 100.0 | 1.50x |", text)
        self.assertIn("| b (synthetic) | hr | 4 | 2 | 5 | 0 |  | 9.0 | 0.0 |  |", text)  # not the same connections: no ratio
        self.assertIn("| f | hr | 0 | 0 | 5 | 0 |  | 9.0 | 3.0 | 3.00x |", text)       # no via to take a ratio of
        self.assertIn("| e | hr | 0 | 0 |  | 2 |  |  | 4.0 |  |", text)  # a row without copper figures
        self.assertIn("| g | hr | 0 |  | 5 | 1 |  | 9.0 | 3.0 |  |", text)   # the original's open connections unknown: no ratio
        self.assertNotIn("| c |", text)   # came unrouted
        self.assertNotIn("| d |", text)   # no result to compare
        self.assertIn("A ratio is given only where", text)
        self.assertEqual(bench.original_table(rows[2:4]), "")

    def test_explain_unrouted_is_passed_to_hyperroute_only_and_the_tables_are_added(self):
        calls = []

        def fake_run_tree(cmd, timeout):
            calls.append(cmd)
            row = {"board": "ok", "route_seconds": 1.0, "score": kr.score(10, 2), "new_violations": [],
                   "copper": {"vias": 4, "track_mm": 3.0}, "timed_out": False,
                   "original": {"tracks": 5, "vias": 2, "track_mm": 6.0, "unconnected": 0}}
            if "--explain-unrouted" in cmd:
                row["router"] = self.EXPLAINED
            return 0, json.dumps(row) + "\n", ""

        saved_rt, saved_argv = bench.run_tree, sys.argv
        bench.run_tree = fake_run_tree
        try:
            with tempfile.TemporaryDirectory() as d, contextlib.redirect_stdout(io.StringIO()), \
                    contextlib.redirect_stderr(io.StringIO()):
                md = os.path.join(d, "r.md")
                sys.argv = ["bench.py", "--out", os.path.join(d, "o"), "--md", md, "--explain-unrouted", "--router",
                            "build/hyperroute", "--router", "fr=/x/fr.jar", "/b/ok.kicad_pcb"]
                self.assertEqual(bench.main(), 0)
                text = Path(md).read_text(encoding="utf-8")
                self.assertEqual(text.count("| +5V | J7-1 |"), 1)                 # hyperroute's row only
                self.assertIn("| ok | fr | 2 | 0 | 4 | 2 |  | 3.0 | 6.0 |  |", text)
                self.assertEqual(["--explain-unrouted" in c for c in calls], [True, False])
                del calls[:]
                sys.argv = ["bench.py", "--out", os.path.join(d, "o"), "--md", md, "--explain-unrouted", "--router",
                            "build/hyperroute", "/b/ok.kicad_pcb", "--", "--explain-unrouted"]
                self.assertEqual(bench.main(), 0)
                self.assertEqual(calls[0].count("--explain-unrouted"), 1)         # not given twice
                del calls[:]
                sys.argv = ["bench.py", "--out", os.path.join(d, "o"), "--md", md, "--router", "build/hyperroute", "/b/ok.kicad_pcb"]
                self.assertEqual(bench.main(), 0)
                self.assertNotIn("--explain-unrouted", calls[0])
                self.assertNotIn("nets in the way", Path(md).read_text(encoding="utf-8"))
        finally:
            bench.run_tree, sys.argv = saved_rt, saved_argv

    def test_parse_threads(self):
        self.assertEqual(bench.parse_threads("1,2,4"), [1, 2, 4])
        self.assertEqual(bench.parse_threads(" 8, 1 ,8"), [8, 1])  # distinct, in the order given
        for bad in ("", "0", "1,x", "-2", "1.5", "1,,2"):
            with self.assertRaises(bench.argparse.ArgumentTypeError):
                bench.parse_threads(bad)

    def test_stage_and_sweep_tables(self):
        rows = [{"board": "a", "label": "hr-t1", "threads": 1, "route_seconds": 10.0, "score": kr.score(10, 0),
                 "router": {"seconds": 8.0, "expansions": 500},
                 "stages": {"export": 1.0, "route": 10.0, "import": 1.0, "drc": 3.0}},
                {"board": "a", "label": "hr-t4", "threads": 4, "route_seconds": 4.0, "score": kr.score(10, 0),
                 "router": {"seconds": 2.0, "expansions": 500},
                 "stages": {"export": 1.0, "route": 4.0}},
                {"board": "a", "label": "hr-t8", "threads": 8, "error": "timeout", "route_seconds": 9.0}]
        st = bench.stage_table(rows)
        self.assertIn("| a | hr-t1 | 1.00 | 10.00 | 1.00 | 3.00 | 33% |", st)
        self.assertIn("| a | hr-t4 | 1.00 | 4.00 |  |  |  |", st)  # an incomplete row has no share
        for r in rows:
            r["sweep_router"] = "hr"
        sw = bench.sweep_table(rows)
        self.assertIn("| board | router | threads | route (s) | router (s) | speed-up | efficiency | expansions | routed |", sw)
        # Efficiency: the speed-up over the growth in threads (plan item 27). 4x at 4 threads is all of it.
        self.assertIn("| a | hr | 1 | 10.00 | 8.00 | 1.00x | 100% | 500 | 10/10 |", sw)
        self.assertIn("| a | hr | 4 | 4.00 | 2.00 | 4.00x | 100% | 500 | 10/10 |", sw)
        self.assertIn("| a | hr | 8 | 9.00 |  |  |  |  | / |", sw)
        half = bench.sweep_table([rows[0], dict(rows[1], threads=8)])
        self.assertIn("| a | hr | 8 | 4.00 | 2.00 | 4.00x | 50% |", half)  # 4x from 8 threads
        self.assertNotIn("| b |", bench.sweep_table([{"board": "b", "label": "x"}]))  # rows of no sweep are left out
        # A first count without a result: the base is the first count that has one.
        sw = bench.sweep_table([dict(rows[2], threads=1), dict(rows[1], threads=2), dict(rows[0], threads=4)])
        self.assertIn("| a | hr | 2 | 4.00 | 2.00 | 1.00x | 100% |", sw)
        self.assertIn("| a | hr | 4 | 10.00 | 8.00 | 0.25x | 12% |", sw)  # a quarter of the speed on twice the threads
        # Two routers swept on one board: each is measured against its own first count
        # (review: the second used the first's baseline, and the rows looked alike).
        other = [dict(rows[0], sweep_router="old", router={"seconds": 16.0, "expansions": 900}),
                 dict(rows[1], sweep_router="old", router={"seconds": 8.0, "expansions": 900})]
        sw = bench.sweep_table(rows[:2] + other)
        self.assertIn("| a | hr | 1 | 10.00 | 8.00 | 1.00x |", sw)
        self.assertIn("| a | old | 1 | 10.00 | 16.00 | 1.00x |", sw)
        self.assertIn("| a | old | 4 | 4.00 | 8.00 | 2.00x |", sw)

    def test_thread_sweep_runs_each_count(self):
        calls = []

        def fake_run_tree(cmd, timeout):
            calls.append(cmd)
            t = int(cmd[cmd.index("--threads") + 1])
            row = {"board": "ok", "route_seconds": 8.0 / t, "score": kr.score(10, 0), "new_violations": [],
                   "router": {"seconds": 6.0 / t, "expansions": 42},
                   "stages": {"export": 1.0, "route": 8.0 / t, "import": 0.5, "drc": 2.0}}
            return 0, json.dumps(row) + "\n", ""

        saved_rt, saved_argv = bench.run_tree, sys.argv
        bench.run_tree = fake_run_tree
        try:
            with tempfile.TemporaryDirectory() as d:
                js, md = os.path.join(d, "r.json"), os.path.join(d, "r.md")
                sys.argv = ["bench.py", "--out", d, "--json", js, "--md", md, "--router", "build/hyperroute",
                            "--threads", "1,2,4", "/b/ok.kicad_pcb", "--", "--time-limit-s", "5"]
                self.assertEqual(bench.main(), 0)
                with open(js, encoding="utf-8") as f:
                    rows = json.load(f)
                self.assertEqual([(r["label"], r["threads"]) for r in rows],
                                 [("hyperroute-t1", 1), ("hyperroute-t2", 2), ("hyperroute-t4", 4)])
                with open(md, encoding="utf-8") as f:
                    text = f.read()
                self.assertIn("| ok | hyperroute | 4 | 2.00 | 1.50 | 4.00x | 100% | 42 | 10/10 |", text)
                self.assertEqual(rows[0]["sweep_router"], "hyperroute")
                self.assertIn("| ok | hyperroute-t1 | 1.00 | 8.00 | 0.50 | 2.00 | 30% |", text)
                self.assertEqual(calls[0][4], os.path.join(d, "hyperroute-t1"))  # a folder per count
                self.assertEqual(calls[2][-4:], ["--time-limit-s", "5", "--threads", "4"])
                # Only hyperroute sweeps, and the sweep owns --threads.
                for argv in (["bench.py", "--router", "fr=/x/fr.jar", "--threads", "1,2", "/b/ok.kicad_pcb"],
                             ["bench.py", "--router", "build/hyperroute", "--threads", "1,2", "/b/ok.kicad_pcb",
                              "--", "--threads", "3"],
                             ["bench.py", "--router", "build/hyperroute", "--threads", "0", "/b/ok.kicad_pcb"]):
                    sys.argv = argv
                    with self.assertRaises(SystemExit), contextlib.redirect_stderr(io.StringIO()):
                        bench.main()
        finally:
            bench.run_tree, sys.argv = saved_rt, saved_argv

    def test_others_manifest_adds_routers_with_versions(self):
        seen = []

        def fake_run_tree(cmd, timeout):
            seen.append(cmd[5])
            row = {"board": "ok", "route_seconds": 1.0, "score": kr.score(4, 0), "new_violations": []}
            return 0, json.dumps(row) + "\n", ""

        saved_rt, saved_argv = bench.run_tree, sys.argv
        bench.run_tree = fake_run_tree
        try:
            with tempfile.TemporaryDirectory() as d:
                man = os.path.join(d, "routers.json")
                with open(man, "w") as f:
                    json.dump({"routers": [{"label": "fastroute", "version": "0.1.14", "commit": "19c3b75",
                                            "template": "/f -de {dsn} -do {ses} --max-time={time_limit}"}]}, f)
                js = os.path.join(d, "r.json")
                sys.argv = ["bench.py", "--out", d, "--json", js, "--route-timeout", "100", "--others", man, "/b/ok.kicad_pcb"]
                self.assertEqual(bench.main(), 0)
                rows = json.loads(Path(js).read_text(encoding="utf-8"))
                self.assertEqual(rows[0]["router_version"], "0.1.14 (19c3b75)")
                sys.argv = ["bench.py", "/b/ok.kicad_pcb"]
                with self.assertRaises(SystemExit):
                    bench.main()  # no routers at all
        finally:
            bench.run_tree, sys.argv = saved_rt, saved_argv
        self.assertEqual(seen, ["/f -de {dsn} -do {ses} --max-time=90"])

    def test_duplicate_labels_are_rejected(self):
        saved = sys.argv
        sys.argv = ["bench.py", "--router", "a/hyperroute", "--router", "b/hyperroute", "x.kicad_pcb"]
        try:
            with self.assertRaises(SystemExit):
                bench.main()
        finally:
            sys.argv = saved

    def test_violation_types(self):
        self.assertEqual(bench.violation_types(["a|1", "a|2", "b|3"]), {"a": 2, "b": 1})


class ProcessTree(unittest.TestCase):
    @unittest.skipUnless(os.name == "nt", "Windows job assignment")
    def test_assignment_failure_kills_the_unassigned_child(self):
        import ctypes
        kernel = mock.Mock()
        kernel.CreateJobObjectW.return_value = 1
        kernel.AssignProcessToJobObject.return_value = 0
        with mock.patch.object(ctypes, "WinDLL", return_value=kernel), \
                mock.patch.object(subprocess, "Popen") as popen, self.assertRaises(OSError):
            proc = popen.return_value.__enter__.return_value
            proc._handle = 2
            kr.run_tree(["router"], timeout=1)
        proc.kill.assert_called_once_with()
        proc.wait.assert_called_once_with()
        kernel.TerminateJobObject.assert_not_called()
        kernel.CloseHandle.assert_called_once()

    @unittest.skipUnless(os.name == "nt", "Windows suspended process startup")
    def test_setup_failure_reaps_the_suspended_child(self):
        real_popen = subprocess.Popen
        started = []

        def capture(*args, **kwargs):
            proc = real_popen(*args, **kwargs)
            started.append(proc)
            return proc

        with mock.patch.object(kr.subprocess, "Popen", side_effect=capture), \
                mock.patch.object(kr, "_resume_windows_child", side_effect=OSError("cannot resume")):
            with self.assertRaisesRegex(OSError, "cannot resume"):
                kr.run_tree([sys.executable, "-c", "pass"], timeout=1)
        self.assertEqual(len(started), 1)
        self.assertIsNotNone(started[0].returncode)

    @unittest.skipUnless(os.name == "nt", "Windows suspended process startup")
    def test_interrupt_after_resume_kills_grandchild(self):
        resume = kr._resume_windows_child
        for runner in (bench.run_tree, ab_bench.run_process):
            with self.subTest(runner=runner), socket.socket() as listener, contextlib.ExitStack() as stack:
                listener.bind(("127.0.0.1", 0))
                listener.listen()
                listener.settimeout(8)
                grandchild = (
                    f"import socket; s = socket.create_connection({listener.getsockname()!r}, timeout=15); "
                    "s.sendall(b'R'); s.recv(1); s.sendall(b'A')"
                )
                child = (f"import subprocess, sys, time; subprocess.Popen([sys.executable, '-c', {grandchild!r}]); "
                         "time.sleep(15)")
                peer = None
                launched = []
                popen = subprocess.Popen

                def capture(*args, **kwargs):
                    proc = popen(*args, **kwargs)
                    # Exercise the case where Popen has used its short interrupt wait.
                    proc._sigint_wait_secs = 0
                    launched.append(proc)
                    return proc

                def interrupt(kernel, pid):
                    nonlocal peer
                    resume(kernel, pid)
                    peer = stack.enter_context(listener.accept()[0])
                    peer.settimeout(8)
                    self.assertEqual(peer.recv(1), b"R")
                    raise KeyboardInterrupt()

                start = time.monotonic()
                with mock.patch.object(subprocess, "Popen", capture), \
                        mock.patch.object(kr, "_resume_windows_child", interrupt), self.assertRaises(KeyboardInterrupt):
                    runner([sys.executable, "-c", child], timeout=1)
                self.assertLess(time.monotonic() - start, 10)
                self.assertIsNotNone(launched[0].returncode, "launcher was not reaped")
                try:
                    peer.sendall(b"?")
                    answer = peer.recv(1)
                except (BrokenPipeError, ConnectionResetError, ConnectionAbortedError):
                    answer = b""
                self.assertEqual(answer, b"", "grandchild answered after interrupted startup")

    def test_timeout_with_exited_launcher_and_inherited_pipe(self):
        self.check_grandchild_timeout(launcher_exits=True)

    def test_timeout_kills_grandchildren(self):
        self.check_grandchild_timeout(launcher_exits=False)

    def check_grandchild_timeout(self, launcher_exits):
        # Start the timeout only after the grandchild signals that it has the pipe.
        for runner in (bench.run_tree, ab_bench.run_process):
            with self.subTest(runner=runner), socket.socket() as listener, contextlib.ExitStack() as stack:
                listener.bind(("127.0.0.1", 0))
                listener.listen()
                listener.settimeout(8)
                marker = os.path.join(stack.enter_context(tempfile.TemporaryDirectory()), "alive")
                grandchild = (
                    "import socket\n"
                    f"s = socket.create_connection(('127.0.0.1', {listener.getsockname()[1]}))\n"
                    "s.sendall(b'R')\n"
                    "s.settimeout(5)\n"
                    "try: s.recv(1)\n"
                    "except TimeoutError: pass\n"
                    f"open({marker!r}, 'w').close()\n"  # survived the probe or the watchdog
                    "s.sendall(b'A')\n"
                )
                child = f"import subprocess, sys; subprocess.Popen([sys.executable, '-c', {grandchild!r}])"
                if not launcher_exits:
                    child += ".wait()"
                communicate = subprocess.Popen.communicate
                peer = None

                def after_ready(proc, *args, **kwargs):
                    nonlocal peer
                    if peer is None:
                        peer = stack.enter_context(listener.accept()[0])
                        peer.settimeout(8)
                        self.assertEqual(peer.recv(1), b"R")
                        if launcher_exits:
                            self.assertEqual(proc.wait(timeout=8), 0)
                        else:
                            self.assertIsNone(proc.poll())
                    return communicate(proc, *args, **kwargs)

                with mock.patch.object(subprocess.Popen, "communicate", after_ready):
                    start = time.monotonic()
                    result = runner([sys.executable, "-c", child], timeout=1)
                self.assertIsNone(result[0])
                self.assertLess(time.monotonic() - start, 10)
                # A killed process closes the connection. A survivor answers, even if the
                # harness blocked draining stderr until the watchdog let the grandchild exit.
                try:
                    peer.sendall(b"?")
                    answer = peer.recv(1)
                except (BrokenPipeError, ConnectionResetError, ConnectionAbortedError):
                    answer = b""
                self.assertEqual(answer, b"", "grandchild answered after the timeout")
                self.assertFalse(os.path.exists(marker), "grandchild survived the timeout")

    @unittest.skipIf(os.name == "nt", "POSIX process groups; Windows uses job objects")
    def test_a_group_that_cannot_be_signalled_is_treated_as_gone(self):
        """macOS answers EPERM, not ESRCH, for a group whose members have all exited and are
        not yet reaped. Seen on the macOS runner in test_timeout_kills_grandchildren: the
        SIGKILL after the grace period raised PermissionError out of run_tree."""
        for error, sent in ((None, True), (ProcessLookupError(), False), (PermissionError(1, "Operation not permitted"), False)):
            with mock.patch.object(kr.os, "killpg", side_effect=error) as killpg:
                self.assertIs(kr._signal_group(4321, kr.signal.SIGKILL), sent, repr(error))
                killpg.assert_called_once_with(4321, kr.signal.SIGKILL)
        # any other error is not swallowed
        with mock.patch.object(kr.os, "killpg", side_effect=OSError(22, "Invalid argument")):
            with self.assertRaises(OSError):
                kr._signal_group(4321, kr.signal.SIGKILL)

    @unittest.skipIf(os.name == "nt", "POSIX process groups; Windows uses job objects")
    def test_timeout_returns_when_the_kill_after_the_grace_period_is_refused(self):
        """run_tree as a whole: SIGTERM is delivered, the child exits within the grace period,
        and the SIGKILL that follows is refused as macOS refuses it. The timeout must still be
        reported as a timeout, with the child's output."""
        real = kr.os.killpg
        calls = []

        def killpg(pgid, sig):
            calls.append(sig)
            if sig == kr.signal.SIGKILL:
                raise PermissionError(1, "Operation not permitted")
            real(pgid, sig)

        child = "import sys, time; print('started', flush=True); time.sleep(30)"
        with mock.patch.object(kr.os, "killpg", side_effect=killpg):
            t0 = time.time()
            code, out, _ = kr.run_tree([sys.executable, "-c", child], timeout=1)
        self.assertIsNone(code)
        self.assertEqual(out.strip(), "started")
        self.assertEqual(calls, [kr.signal.SIGTERM, kr.signal.SIGKILL])
        self.assertLess(time.time() - t0, 10)
        self.assertEqual(kr._CHILDREN, set())

    @unittest.skipIf(os.name == "nt", "POSIX process groups; Windows uses job objects")
    def test_cleanup_handler_survives_a_refused_kill(self):
        """The signal handler kills every group still registered; one refusal must not stop it
        from reaching the others or from exiting."""
        handlers = {}
        killed = []

        def killpg(pgid, sig):
            killed.append(pgid)
            if pgid == 111:
                raise PermissionError(1, "Operation not permitted")
            if pgid == 222:
                raise ProcessLookupError()

        with mock.patch.object(kr.signal, "signal", side_effect=lambda s, h: handlers.__setitem__(s, h)), \
                mock.patch.object(kr.os, "killpg", side_effect=killpg), \
                mock.patch.object(kr.os, "_exit") as leave, \
                mock.patch.object(kr, "_CHILDREN", {111, 222, 333}):
            kr.install_cleanup_handler()
            self.assertEqual(set(handlers), {kr.signal.SIGTERM, kr.signal.SIGINT})
            handlers[kr.signal.SIGTERM](kr.signal.SIGTERM, None)
        self.assertEqual(sorted(killed), [111, 222, 333])
        leave.assert_called_once_with(128 + kr.signal.SIGTERM)

    def test_outer_timeout_kills_a_nested_router_group(self):
        """bench.py's whole-board timeout must also stop the router that kicad_roundtrip started
        in a session of its own."""
        with tempfile.TemporaryDirectory() as d:
            marker = os.path.join(d, "alive")
            router = f"import time; time.sleep(4); open({marker!r}, 'w').close()"
            worker = (f"import sys; sys.path.insert(0, {os.path.join(HERE, '..', '..', 'tools')!r}); "
                      f"import kicad_roundtrip as kr; kr.install_cleanup_handler(); "
                      f"kr.run_tree([sys.executable, '-c', {router!r}], 60)")
            t0 = time.time()
            code, _, _ = bench.run_tree([sys.executable, "-c", worker], timeout=1.5)
            self.assertIsNone(code)
            self.assertLess(time.time() - t0, 10)
            time.sleep(5)
            self.assertFalse(os.path.exists(marker), "the nested router outlived the outer timeout")

    @unittest.skipIf(os.name == "nt", "POSIX signals")
    def test_ctrl_c_also_stops_the_router(self):
        import signal
        import subprocess
        with tempfile.TemporaryDirectory() as d:
            marker = os.path.join(d, "alive")
            router = f"import time; time.sleep(4); open({marker!r}, 'w').close()"
            worker = (f"import sys; sys.path.insert(0, {os.path.join(HERE, '..', '..', 'tools')!r}); "
                      f"import kicad_roundtrip as kr; kr.install_cleanup_handler(); "
                      f"kr.run_tree([sys.executable, '-c', {router!r}], 60)")
            proc = subprocess.Popen([sys.executable, "-c", worker], start_new_session=True)
            time.sleep(1.5)
            proc.send_signal(signal.SIGINT)
            self.assertEqual(proc.wait(timeout=10), 128 + signal.SIGINT)
            time.sleep(4)
            self.assertFalse(os.path.exists(marker), "the router outlived Ctrl-C")

    def test_timeout_returns_partial_output(self):
        code, out, _ = bench.run_tree([sys.executable, "-u", "-c", "import time; print('so far', flush=True); time.sleep(30)"],
                                      timeout=2)
        self.assertIsNone(code)
        self.assertIn("so far", out)

    def test_normal_exit_returns_output(self):
        code, out, _ = bench.run_tree([sys.executable, "-c", "print('hi')"], timeout=30)
        self.assertEqual(code, 0)
        self.assertEqual(out.strip(), "hi")


class DsnKeepouts(unittest.TestCase):
    def test_polygon_is_closed_and_flipped(self):
        line = kr.dsn_keepout_line("wire_keepout", "F.Cu", [(0, 0), (2000000, 0), (2000000, 1000000)])
        self.assertEqual(line, '    (wire_keepout "" (polygon F.Cu 0  0 0  2000 0  2000 -1000  0 0))')

    def test_already_closed_polygon_is_not_doubled(self):
        line = kr.dsn_keepout_line("via_keepout", "B.Cu", [(0, 0), (1000, 0), (1000, 1000), (0, 0)])
        self.assertEqual(line.count("  0 0"), 2)

    def test_layer_names_are_quoted_when_needed(self):
        self.assertEqual(kr.dsn_token("top_layer"), "top_layer")
        self.assertEqual(kr.dsn_token("In1.Cu"), "In1.Cu")
        self.assertEqual(kr.dsn_token("My layer"), '"My layer"')
        self.assertEqual(kr.dsn_token('bad"name'), '"badname"')
        self.assertEqual(kr.dsn_token(""), '""')
        self.assertIn('"Inner 1"', kr.dsn_keepout_line("keepout", "Inner 1", [(0, 0), (1, 0), (1, 1)]))

    def test_bad_input_is_rejected(self):
        with self.assertRaises(ValueError):
            kr.dsn_keepout_line("pour", "F.Cu", [(0, 0), (1, 0), (1, 1)])
        with self.assertRaises(ValueError):
            kr.dsn_keepout_line("keepout", "F.Cu", [(0, 0), (1, 0)])
        with self.assertRaises(ValueError):
            kr.dsn_keepout_line("keepout", "F.Cu", [(0, 0), (1, 0), (1, 1)], holes_nm=[[(0, 0), (1, 0)]])

    def test_window_holes_are_emitted_and_flipped(self):
        outer = [(0, 0), (10000000, 0), (10000000, 8000000), (0, 8000000)]
        hole = [(2000000, 2000000), (8000000, 2000000), (8000000, 6000000), (2000000, 6000000)]
        line = kr.dsn_keepout_line("wire_keepout", "F.Cu", outer, holes_nm=[hole])
        self.assertEqual(
            line,
            '    (wire_keepout "" (polygon F.Cu 0  0 0  10000 0  10000 -8000  0 -8000  0 0) '
            '(window (polygon F.Cu 0  2000 -2000  8000 -2000  8000 -6000  2000 -6000  2000 -2000)))',
        )

    def test_partial_rule_area_keepouts_preserve_holes(self):
        class Chain:
            def __init__(self, pts):
                self._pts = pts
            def PointCount(self):
                return len(self._pts)
            def CPoint(self, i):
                return type("P", (), {"x": self._pts[i][0], "y": self._pts[i][1]})()

        class PolySet:
            def __init__(self, outer, holes):
                self._outer, self._holes = outer, holes
            def OutlineCount(self):
                return 1
            def Outline(self, _k):
                return Chain(self._outer)
            def HoleCount(self, _k):
                return len(self._holes)
            def Hole(self, _k, h):
                return Chain(self._holes[h])

        class Zone:
            def __init__(self, tracks, vias, outline):
                self._tracks, self._vias, self._outline = tracks, vias, outline
            def GetIsRuleArea(self):
                return True
            def GetZoneName(self):
                return ""
            def GetDoNotAllowTracks(self):
                return self._tracks
            def GetDoNotAllowVias(self):
                return self._vias
            def Outline(self):
                return self._outline
            def GetLayerSet(self):
                return type("LS", (), {"Seq": lambda s: [0]})()

        outer = [(0, 0), (10000000, 0), (10000000, 10000000), (0, 10000000)]
        hole = [(2000000, 2000000), (8000000, 2000000), (8000000, 8000000), (2000000, 8000000)]
        z_wire = Zone(True, False, PolySet(outer, [hole]))
        z_both = Zone(True, True, PolySet(outer, [hole]))
        deleted = []
        board = type("B", (), {
            "Zones": lambda s: [z_wire, z_both],
            "GetLayerName": lambda s, l: "F.Cu",
            "Delete": lambda s, z: deleted.append(z),
        })()
        fake_pcbnew = type("P", (), {"IsCopperLayer": staticmethod(lambda l: l == 0)})()
        lines = kr.partial_rule_area_keepouts(fake_pcbnew, board)
        self.assertEqual(len(lines), 1)
        self.assertIn('(wire_keepout "" (polygon F.Cu 0 ', lines[0])
        self.assertIn('(window (polygon F.Cu 0 ', lines[0])
        self.assertEqual(deleted, [z_wire])

    def test_live_kicad_hollow_keepout_roundtrip_and_drc(self):
        router = os.environ.get("KR_ROUTER", "")
        require_live = os.environ.get("KR_REQUIRE_LIVE") == "1"
        try:
            import pcbnew
        except Exception as exc:
            if require_live:
                self.fail(f"KR_REQUIRE_LIVE=1 but pcbnew unavailable: {exc}")
            self.skipTest("pcbnew not installed")
        if not router or not os.path.exists(router):
            if require_live:
                self.fail("KR_REQUIRE_LIVE=1 but KR_ROUTER is missing")
            self.skipTest("KR_ROUTER not set")

        mm = pcbnew.FromMM
        with tempfile.TemporaryDirectory() as d:
            pcb_path = os.path.join(d, "hollow_ko.kicad_pcb")
            board = pcbnew.BOARD()

            # 30 x 20 mm outline at (50..80, 70..90) mm
            corners = [(50, 70), (80, 70), (80, 90), (50, 90)]
            for i in range(4):
                seg = pcbnew.PCB_SHAPE(board)
                seg.SetShape(pcbnew.SHAPE_T_SEGMENT)
                seg.SetLayer(pcbnew.Edge_Cuts)
                seg.SetStart(pcbnew.VECTOR2I(mm(corners[i][0]), mm(corners[i][1])))
                seg.SetEnd(pcbnew.VECTOR2I(mm(corners[(i + 1) % 4][0]), mm(corners[(i + 1) % 4][1])))
                board.Add(seg)

            # Perimeter rule-area keepout on F.Cu & B.Cu with an interior window cutout [52..78, 72..88] mm.
            zone = pcbnew.ZONE(board)
            zone.SetIsRuleArea(True)
            zone.SetDoNotAllowTracks(True)
            zone.SetDoNotAllowVias(True)
            zone.SetDoNotAllowPads(False)
            zone.SetDoNotAllowZoneFills(False)
            zone.SetDoNotAllowFootprints(False)
            lset = pcbnew.LSET()
            lset.AddLayer(pcbnew.F_Cu)
            lset.AddLayer(pcbnew.B_Cu)
            zone.SetLayerSet(lset)
            outline = zone.Outline()
            outline.NewOutline()
            for x, y in corners:
                outline.Append(mm(x), mm(y))
            outline.NewHole()
            for x, y in ((52, 72), (78, 72), (78, 88), (52, 88)):
                outline.Append(mm(x), mm(y), 0, 0)
            board.Add(zone)

            # Add interior SMD net (F.Cu), interior back SMD net (B.Cu), a front-to-back net
            # requiring a via inside the window, and a rim-blocked pad.
            nets = {}
            for name in ("N_FRONT", "N_BACK", "N_VIA", "N_RIM"):
                nets[name] = pcbnew.NETINFO_ITEM(board, name)
                board.Add(nets[name])

            def add_smd(ref, net, x, y, back=False):
                fp = pcbnew.FOOTPRINT(board)
                fp.SetReference(ref)
                fp.SetPosition(pcbnew.VECTOR2I(mm(x), mm(y)))
                pad = pcbnew.PAD(fp)
                pad.SetNumber("1")
                pad.SetAttribute(pcbnew.PAD_ATTRIB_SMD)
                layer = pcbnew.B_Cu if back else pcbnew.F_Cu
                pad.SetShape(layer, pcbnew.PAD_SHAPE_RECT)
                pad.SetSize(layer, pcbnew.VECTOR2I(mm(0.8), mm(0.8)))
                plset = pcbnew.LSET()
                plset.AddLayer(layer)
                plset.AddLayer(pcbnew.B_Mask if back else pcbnew.F_Mask)
                pad.SetLayerSet(plset)
                pad.SetPosition(pcbnew.VECTOR2I(mm(x), mm(y)))
                pad.SetNet(nets[net])
                fp.Add(pad)
                board.Add(fp)

            add_smd("U1", "N_FRONT", 58, 76, back=False)
            add_smd("U2", "N_FRONT", 72, 76, back=False)
            add_smd("U3", "N_BACK", 58, 84, back=True)
            add_smd("U4", "N_BACK", 72, 84, back=True)
            add_smd("UV1", "N_VIA", 58, 80, back=False)
            add_smd("UV2", "N_VIA", 72, 80, back=True)
            add_smd("UR1", "N_RIM", 51, 80, back=False)   # inside keepout rim -> must stay unrouted
            add_smd("UR2", "N_RIM", 65, 80, back=False)   # inside window -> legal

            pcbnew.SaveBoard(pcb_path, board)
            out_dir = os.path.join(d, "out")
            row = kr.run(pcb_path, out_dir, router, [])
            with open(os.path.join(out_dir, "hollow_ko.dsn"), encoding="utf-8") as f:
                dsn_text = f.read()
            self.assertIn("(window (polygon", dsn_text)
            self.assertEqual(row["new_violations"], [])
            self.assertEqual(row["score"]["connections"], 4)
            self.assertEqual(row["score"]["routed"], 3)  # N_FRONT, N_BACK, N_VIA routed; N_RIM blocked
            self.assertGreaterEqual(row["copper"]["vias"], 1)
            imported = pcbnew.LoadBoard(os.path.join(out_dir, "hollow_ko.routed.kicad_pcb"))
            layers = {}
            via_nets = set()
            for item in imported.GetTracks():
                net = item.GetNetname()
                if item.GetClass() == "PCB_VIA":
                    via_nets.add(net)
                    if net == "N_VIA":
                        self.assertEqual((item.TopLayer(), item.BottomLayer()), (pcbnew.F_Cu, pcbnew.B_Cu))
                else:
                    layers.setdefault(net, set()).add(item.GetLayer())
            self.assertIn(pcbnew.F_Cu, layers.get("N_FRONT", set()))
            self.assertIn(pcbnew.B_Cu, layers.get("N_BACK", set()))
            # A legal via at the pad can leave all wire segments on just one side.
            self.assertTrue(layers.get("N_VIA"))
            self.assertIn("N_VIA", via_nets)
            notes = row["router"].get("notes", [])
            self.assertTrue(any("UR1-1" in n and "no legal grid terminal" in n for n in notes), notes)
            self.assertFalse(
                any(p in n for n in notes for p in ("U1-1", "U2-1", "U3-1", "U4-1", "UV1-1", "UV2-1", "UR2-1")),
                notes,
            )

    def test_inject_goes_inside_structure(self):
        dsn = "(pcb x\n  (structure\n    (layer F.Cu)\n  )\n)\n"
        out = kr.inject_structure(dsn, ["    (wire_keepout A)", "    (via_keepout B)"])
        self.assertEqual(out, "(pcb x\n  (structure\n    (wire_keepout A)\n    (via_keepout B)\n    (layer F.Cu)\n  )\n)\n")
        self.assertEqual(kr.inject_structure(dsn, []), dsn)
        named = dsn.replace("pcb x", 'pcb "a(structure board"')
        self.assertEqual(kr.inject_structure(named, ["extra"]), named.replace("    (layer", "extra\n    (layer"))
        with self.assertRaises(ValueError):
            kr.inject_structure("(pcb x)", ["a"])
        with self.assertRaises(ValueError):
            kr.inject_structure("(pcb x (structure", ["a"])


class CustomRules(unittest.TestCase):
    DRU = """(version 1)
# high voltage
(rule "HV"
  (condition "A.NetClass == 'HV' && B.NetClass != 'HV'")
  (constraint clearance (min 2.5mm)))
(rule "HV again" (condition "A.hasNetclass('HV')") (constraint clearance (min 1mm)))
(rule "Power" (layer outer) (condition "A.NetClass == 'PWR*' || B.NetName == '/VIN'")
  (constraint track_width (min 0.8mm) (opt 1mm)))
(rule "board" (constraint clearance (min 8mil)) (constraint hole_clearance (min 0.3mm))
  (constraint edge_clearance (min 0.6mm)) (constraint track_width (min 0.15mm)))
(rule "vias" (condition "A.Type == 'Via'") (constraint clearance (min 0.4mm)))
(rule "no min" (condition "A.NetClass == 'X'") (constraint clearance (max 1mm)))
(rule "courtyard" (condition "A.NetClass == 'X'") (constraint courtyard_clearance (min 1mm)))
(rule "edge" (condition "A.NetClass == 'X'") (constraint edge_clearance (min 1mm)))
(rule "off" (condition "A.NetClass == 'OFF'") (constraint clearance (min 9mm)) (severity ignore))
(rule "odd" (condition "A.NetClass == 'Y'") (constraint clearance (min (1mm))))
(rule "dp" (condition "A.inDiffPair('*')") (constraint diff_pair_gap (min 0.2mm)))
(rule "drills" (constraint hole_to_hole (min 0.4mm)))
(rule "off2" (constraint via_diameter (min 9mm)) (severity ignore))
"""

    def floors(self, text):
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, "b.kicad_dru")
            with open(path, "w") as f:
                f.write(text)
            return kr.custom_rule_floors(path)

    def test_grouped_selectors_and_surface_distance(self):
        args, notes = self.floors("""
(rule "barrier" (condition "(A.NetName == 'P*' || A.NetClass == 'ISO') && !(B.NetName == 'X')")
  (constraint clearance (min 8mm)))
(rule "surface" (layer outer) (condition "A.Type != 'Zone' && (A.NetName == 'P*' || A.NetName == 'Q')")
  (constraint creepage (min 11mm)))
(rule "area" (condition "A.insideArea('ISO')") (constraint creepage (min 12mm)))
(rule "mixed" (condition "(A.NetName == 'X' || B.Type == 'Pad') && !A.hasNetclass('Y')")
  (constraint clearance (min 13mm)))
""")
        self.assertEqual(args, ["--class-clearance-um", "ISO=8000.0", "--net-clearance-um", "P*=11000.0",
                                "--net-clearance-um", "Q=11000.0"])
        self.assertEqual(len(notes), 3)
        self.assertIn("clearance floor", notes[0])
        self.assertIn("'area': creepage is not applied", notes[1])
        self.assertIn("'mixed': clearance for condition", notes[2])

    def test_only_the_surface_proxy_leaves_the_radius(self):
        with tempfile.TemporaryDirectory() as d:
            src = os.path.join(d, "original.kicad_pcb")
            copy = os.path.join(d, "stripped.kicad_pcb")
            rules = """(rule "HV" (condition "A.NetName == 'HV'")
                (constraint clearance (min 2mm)) (constraint creepage (min 5.5mm)))"""
            with open(os.path.splitext(src)[0] + ".kicad_dru", "w") as f:
                f.write(rules)
            with self.assertRaisesRegex(ValueError, "same project"):
                kr.project_rules(src, surface_board=copy)
            kr.copy_project_rules(src, copy)
            self.assertEqual(kr.project_rules(src), ["--net-clearance-um", "HV=5500.0"])
            self.assertEqual(kr.project_rules(src, surface_board=copy),
                             ["--route-surface", "--pcb-in", copy, "--net-clearance-um", "HV=2000.0"])
            with open(os.path.splitext(copy)[0] + ".kicad_dru", "w") as f:
                f.write("(")
            with self.assertRaises((ValueError, IndexError)):
                kr.project_rules(copy, surface_board=copy)
            self.assertEqual(kr.project_rules("missing.kicad_pcb", surface_board="missing.kicad_pcb"),
                             ["--route-surface", "--pcb-in", "missing.kicad_pcb"])

    def test_plated_holes_to_tracks_use_board_minima(self):
        args, notes = self.floors("""
(rule "holes" (condition "(A.Pad_Type == 'NPTH, mechanical' || A.isPlated()) && B.Type == 'track'")
  (constraint clearance (min 0.25mm)) (constraint hole_clearance (min 0.3mm)))
(rule "reversed" (condition "A.Type == 'Track' && B.isPlated()") (constraint clearance (min 0.2mm)))
(rule "except" (condition "!A.isPlated() && B.Type == 'track'") (constraint clearance (min 2mm)))
(rule "same" (condition "A.isPlated() && A.Type == 'track'") (constraint clearance (min 3mm)))
""")
        self.assertEqual(args, ["--hole-clearance-um", "300.0", "--min-clearance-um", "250.0"])
        self.assertEqual(len(notes), 2)
        self.assertIn("'except'", notes[0])
        self.assertIn("'same'", notes[1])

    def test_different_net_hole_to_hole_floor(self):
        args, notes = self.floors("""
(rule "h2h_other" (condition "A.Net != B.Net") (constraint hole_to_hole (min 0.5mm)))
(rule "h2h_name" (condition "(B.NetName != A.NetName)") (constraint hole_to_hole (min 0.45mm)))
(rule "h2h_neg" (condition "!(A.Net == B.Net)") (constraint hole_to_hole (min 0.6mm)))
(rule "h2h_same" (condition "A.Net == B.Net") (constraint hole_to_hole (min 0.3mm)))
(rule "h2h_all" (constraint hole_to_hole (min 0.254mm)))
""")
        self.assertEqual(args, ["--hole-to-hole-other-net-um", "600.0", "--hole-to-hole-um", "254.0"])
        self.assertEqual(len(notes), 1)
        self.assertIn("'h2h_same'", notes[0])
        merged = kr.merge_board_options([
            "--hole-to-hole-other-net-um", "500.0",
            "--hole-to-hole-um", "254.0",
            "--hole-to-hole-other-net-um", "600.0",
        ])
        self.assertEqual(merged, ["--hole-to-hole-other-net-um", "600.0", "--hole-to-hole-um", "254.0"])

    def test_translates_what_it_can_and_reports_the_rest(self):
        args, notes = self.floors(self.DRU)
        self.assertEqual(args, [
            "--edge-clearance-um", "600.0", "--hole-clearance-um", "300.0", "--hole-to-hole-um", "400.0",
            "--min-clearance-um", "203.2",
            "--class-clearance-um", "HV=2500.0", "--class-width-um", "PWR*=800.0", "--net-width-um", "/VIN=800.0"])
        self.assertEqual(len(notes), 6, notes)
        self.assertIn("rule 'dp': diff_pair_gap is not applied by the router; KiCad's DRC still checks it", notes)
        self.assertFalse(any("courtyard" in n or "via_diameter" in n for n in notes))  # not routing / ignored
        self.assertTrue(any("'odd': clearance has no minimum" in n for n in notes))
        self.assertFalse(any("OFF" in a for a in args))  # severity ignore: KiCad doesn't check it
        self.assertTrue(any("'board': an unconditional track_width" in n for n in notes))
        self.assertTrue(any("'vias': clearance for condition" in n for n in notes))
        self.assertTrue(any("'no min': clearance has no minimum" in n for n in notes))
        self.assertTrue(any("'edge': edge_clearance for condition" in n for n in notes))

    def test_missing_and_broken_files(self):
        self.assertEqual(kr.custom_rule_floors("/nonexistent/x.kicad_dru"), ([], []))
        args, notes = self.floors("(rule (condition \"x\")")
        self.assertEqual(args, [])
        self.assertIn("can't read the custom rules", notes[0])
        self.assertEqual(self.floors(") ("), ([], ["b.kicad_dru: can't read the custom rules (unbalanced ')'); none applied"]))

    def test_lengths(self):
        self.assertEqual(kr.dru_length_um("0.5mm"), 500.0)
        self.assertEqual(kr.dru_length_um("2"), 2000.0)
        self.assertAlmostEqual(kr.dru_length_um("20mil"), 508.0)
        self.assertEqual(kr.dru_length_um("1e-1 mm"), 100.0)
        self.assertIsNone(kr.dru_length_um("5 furlongs"))
        self.assertIsNone(kr.dru_length_um("mm"))

    def test_conditions(self):
        t = kr._condition_targets
        self.assertEqual(t("A.NetClass == 'HV' && B.NetClass != 'HV'"), [("class", "HV")])
        self.assertEqual(t("A.hasNetclass('X') || B.NetName == '/N'"), [("class", "X"), ("net", "/N")])
        self.assertEqual(t("(A.NetClass == 'HV' && (B.Type == 'Pad' || B.Type == 'Via'))"), [("class", "HV")])
        self.assertEqual(t("(A.NetClass == 'A') || (B.NetClass == 'B')"), [("class", "A"), ("class", "B")])
        self.assertEqual(t("(A.NetClass == 'A') && (B.Type == 'Pad')"), [("class", "A")])
        self.assertEqual(t("A.NetClass == 'a || b'"), [("class", "a || b")])
        for c in ("A.Type == 'Via'", "!A.NetClass == 'HV'", "A.NetClass != 'HV'", "A.NetClass == 'HV' || A.Type == 'Pad'"):
            self.assertIsNone(t(c), c)

    def test_project_rules_merge_with_the_project_and_keep_the_strictest(self):
        with tempfile.TemporaryDirectory() as d:
            src = os.path.join(d, "a.kicad_pcb")
            with open(os.path.join(d, "a.kicad_pro"), "w") as f:
                json.dump({"board": {"design_settings": {"rules": {"min_copper_edge_clearance": 0.3,
                                                                    "min_clearance": 0.25}}}}, f)
            with open(os.path.join(d, "a.kicad_dru"), "w") as f:
                f.write(self.DRU)
            notes = []
            with self.assertRaisesRegex(kr.UnsupportedDsnRule, "unconditional track_width"):
                kr.project_rules(src, notes)
            args = kr.project_rules(src, notes, for_routing=False)
            self.assertEqual(args.count("--edge-clearance-um"), 1)
            self.assertEqual(args[args.index("--edge-clearance-um") + 1], "600.0")   # the rule's, stricter
            self.assertEqual(args[args.index("--min-clearance-um") + 1], "250.0")    # the project's, stricter
            self.assertIn("HV=2500.0", args)
            self.assertEqual(len(notes), 6)
            self.assertEqual(kr.merge_board_options(["--x", "--min-clearance-um", "1", "--min-clearance-um", "3", "y"]),
                             ["--x", "--min-clearance-um", "3.0", "y"])


class ClassWidths(unittest.TestCase):
    def test_issues(self):
        widths = {"Default": 250000, "POWER": 800000, "HV": 250000}
        tracks = [("VCC", "POWER", 800000, 3.0), ("VCC", "POWER", 250000, 1.0),   # full width somewhere: fine
                  ("VPP", "POWER", 250000, 2.0), ("VPP", "POWER", 250000, 1.0),   # never at class width
                  ("V5", "POWER", 250000, 2.0),                                   # short: may be all neck-down
                  ("SIG", "Default", 250000, 9.0), ("X", "Odd,Multi", 1, 9.0),
                  ("HT", "POWER,Default", 250000, 5.0),   # composite: held to its narrowest class, 0.25
                  ("HV2", "POWER,HV", 250000, 5.0)]       # composite of 0.8 and 0.25: 0.25 is fine
        self.assertEqual(kr.class_width_issues("b.kicad_pcb", tracks, widths),
                         ["VPP: widest track 0.250 mm, class width 0.800 mm"])
        self.assertEqual(kr.class_width_issues("b.kicad_pcb", [], widths), [])
        # The reference is the project's narrowest class, even with none of its nets routed.
        self.assertEqual(kr.class_width_issues("b.kicad_pcb", [("P", "POWER", 250000, 10.0)], widths),
                         ["P: widest track 0.250 mm, class width 0.800 mm"])
        wide = {"Default": 250000, "POWER": 800000, "PWR2": 600000}
        self.assertEqual(kr.class_width_issues("b.kicad_pcb", [("P", "POWER,PWR2", 250000, 5.0), ("S", "Default", 250000, 1.0)], wide),
                         ["P: widest track 0.250 mm, class width 0.600 mm"])
        self.assertEqual(kr.class_width_issues("b.kicad_pcb", tracks, {}), [])

    def test_widths_from_the_project(self):
        with tempfile.TemporaryDirectory() as d:
            board = os.path.join(d, "b.kicad_pcb")
            self.assertEqual(kr.class_track_widths(board), {})
            with open(os.path.join(d, "b.kicad_pro"), "w") as f:
                json.dump({"net_settings": {"classes": [{"name": "Default", "track_width": 0.25},
                                                        {"name": "P", "track_width": 0.8}, {"name": "x"}]}}, f)
            self.assertEqual(kr.class_track_widths(board), {"Default": 250000, "P": 800000})


class FakePos:
    def __init__(self, x_mm, y_mm):
        self.x, self.y = int(x_mm * 1e6), int(y_mm * 1e6)


class FakeBox:
    def __init__(self, x_mm, y_mm, w_mm, h_mm):
        self.box = tuple(int(round(v * 1e6)) for v in (x_mm - w_mm / 2, y_mm - h_mm / 2, x_mm + w_mm / 2, y_mm + h_mm / 2))

    def GetLeft(self):
        return self.box[0]

    def GetTop(self):
        return self.box[1]

    def GetRight(self):
        return self.box[2]

    def GetBottom(self):
        return self.box[3]


class FakeShape:
    """A pad's copper: a circle of diameter w when round, else its box. Collide answers as
    pcbnew's SHAPE does: whether the two come within the clearance (nm) of each other."""
    asked = 0

    def __init__(self, box, centre_nm=None, radius_nm=None):
        self.box, self.centre, self.radius = box, centre_nm, radius_nm

    def distance(self, other):
        if self.radius is not None and other.radius is not None:
            return max(0.0, math.hypot(self.centre[0] - other.centre[0], self.centre[1] - other.centre[1])
                       - self.radius - other.radius)
        a, b = self.box, other.box
        return math.hypot(max(a[0] - b[2], b[0] - a[2], 0), max(a[1] - b[3], b[1] - a[3], 0))

    def Collide(self, other, clearance=0):
        FakeShape.asked += 1
        return self.distance(other) <= 0 if clearance == 0 else self.distance(other) < clearance


class FakeLayers:
    def __init__(self, layers):
        self.layers = layers

    def CuStack(self):
        return list(self.layers)


class FakePad:
    """A pad at pos with a w x h mm box of copper on `layers` (a point on F.Cu by default);
    round: a circle of diameter w; per_layer: {layer: (w, h)} where a layer's copper differs."""
    def __init__(self, net, pos, w=0.0, h=0.0, layers=(0,), round=False, per_layer=None):
        self.net, self.pos, self.size, self.layers, self.round = net, pos, (w, h), layers, round
        self.per_layer = per_layer or {}

    def GetNetname(self):
        return self.net

    def GetPosition(self):
        return self.pos

    def GetBoundingBox(self):
        w = max([self.size[0]] + [s[0] for s in self.per_layer.values()])
        h = max([self.size[1]] + [s[1] for s in self.per_layer.values()])
        return FakeBox(self.pos.x / 1e6, self.pos.y / 1e6, w, h)

    def GetLayerSet(self):
        return FakeLayers(self.layers)

    def GetEffectiveShape(self, layer):
        w, h = self.per_layer.get(layer, self.size)
        box = FakeBox(self.pos.x / 1e6, self.pos.y / 1e6, w, h).box
        if self.round:
            return FakeShape(box, (self.pos.x, self.pos.y), w * 1e6 / 2)
        return FakeShape(box)


class FakeFootprint:
    """Pads are net names, (net, x mm, y mm), or (net, x mm, y mm, {FakePad options}); a bare
    name sits 100 mm from everything."""
    def __init__(self, nets, index):
        self.pads = []
        for i, n in enumerate(nets):
            n = n if isinstance(n, tuple) else (n, 1000.0 * (index + 1), 100.0 * i)
            self.pads.append(FakePad(n[0], FakePos(n[1], n[2]), **(n[3] if len(n) > 3 else {})))

    def Pads(self):
        return self.pads


class FakeZone:
    def __init__(self, net, rule_area=False):
        self.net, self.rule_area = net, rule_area

    def GetNetname(self):
        return self.net

    def GetIsRuleArea(self):
        return self.rule_area


class FakeBoardPcbnew:
    """Just enough pcbnew for rule_corpus: LoadBoard -> footprints -> pads -> nets and places,
    and the board's zones."""

    def __init__(self, footprints, zones=()):
        self.footprints = footprints
        self.zones = zones

    def LoadBoard(self, path):
        fps, zones = self.footprints, self.zones

        class B:
            def GetFootprints(self):
                return [FakeFootprint(n, i) for i, n in enumerate(fps)]

            def Zones(self):
                return list(zones)
        return B()


# A fine-pitch part U (pads 0.5 mm apart) whose pins carry /A and /B, and three nets with room.
FINE = [[("/A", 0.0, 0.0), ("/B", 0.5, 0.0), ("VCC", 1.0, 0.0), ("GND", 1.5, 0.0)],
        [("/A", 20.0, 0.0), ("VCC", 30.0, 0.0)], [("/B", 20.0, 10.0), ("VCC", 30.0, 10.0)],
        [("/C", 40.0, 0.0), ("/C", 44.0, 0.0), ("VCC", 50.0, 0.0)],
        [("/D", 40.0, 10.0), ("/D", 42.0, 10.0), ("", 40.0, 12.0)],
        [("/E", 60.0, 0.0), ("/E", 61.2, 0.0), ("GND", 62.4, 0.0)]]


class RuleCorpus(unittest.TestCase):
    COUNTS = {"GND": 9, "VCC": 6, "/A": 2, "/B": 2, "/C": 2, "/D": 3, "": 4}

    def test_choose_nets(self):
        self.assertEqual(rule_corpus.choose_nets(self.COUNTS, []), ("VCC", ["/A", "/B"]))
        self.assertEqual(rule_corpus.choose_nets(self.COUNTS, ["VCC", "/A"]), (None, ["/B", "/C"]))
        self.assertEqual(rule_corpus.choose_nets({"GND": 2, "AGND": 5}, []), (None, []))
        self.assertTrue(rule_corpus.is_ground("/sub/GND"))
        self.assertFalse(rule_corpus.is_ground("VCC"))

    def test_net_rooms(self):
        pads = [("/A", 0.0, 0.0), ("/B", 0.5, 0.0), ("", 0.0, 0.3), ("/A", 10.0, 0.0), ("/B", 10.0, 4.0)]
        rooms = rule_corpus.net_rooms(pads, ["/A", "/B", "/none"])
        self.assertAlmostEqual(rooms["/A"], 0.3)   # a pad with no net is another net's pad
        self.assertAlmostEqual(rooms["/B"], 0.5)   # the nearest pad of any of its pads counts
        self.assertEqual(rule_corpus.net_rooms([("/A", 0, 0), ("/A", 1, 0)], ["/A"]), {"/A": float("inf")})
        self.assertEqual(rooms["/none"], float("inf"))  # no pad to measure from (make_variant asks for nets with pads)

    def test_hv_is_placed_where_there_is_room(self):
        counts = {"VCC": 6, "/A": 2, "/B": 2, "/C": 2, "/D": 2, "/E": 2}
        rooms = {"/A": 0.5, "/B": 0.5, "/C": 4.0, "/D": 2.0, "/E": 1.2}
        # the first two by name with at least 1 mm of room: not the fine-pitch /A and /B
        self.assertEqual(rule_corpus.choose_nets(counts, [], rooms), ("VCC", ["/C", "/D"]))
        # the room asked for is the caller's: exactly at the floor counts as room
        self.assertEqual(rule_corpus.choose_nets(counts, [], rooms, min_room_mm=2.0), ("VCC", ["/C", "/D"]))
        self.assertEqual(rule_corpus.choose_nets(counts, [], rooms, min_room_mm=3.0), ("VCC", ["/C"]))
        # none has it: the single roomiest, so the rule is still exercised
        self.assertEqual(rule_corpus.choose_nets(counts, [], rooms, min_room_mm=9.0), ("VCC", ["/C"]))
        self.assertEqual(rule_corpus.choose_nets({"/A": 2, "/B": 2}, [], {"/A": 0.5, "/B": 0.5}), (None, ["/A"]))
        self.assertEqual(rule_corpus.choose_nets({"GND": 4}, [], {}), (None, []))
        # the sealed case is the old choice, whatever the room
        self.assertEqual(rule_corpus.choose_nets(counts, [], None), ("VCC", ["/A", "/B"]))
        # nets of kept pours take neither class
        self.assertEqual(rule_corpus.choose_nets(dict(counts, P5V=9), [], rooms, exclude=["P5V", "/C"]),
                         ("VCC", ["/D", "/E"]))

    def test_project_and_rules(self):
        pro = rule_corpus.make_project({}, "VCC", ["/A", "/B"])
        classes = {c["name"]: c for c in pro["net_settings"]["classes"]}
        self.assertEqual(classes["POWER"]["track_width"], rule_corpus.POWER_WIDTH_MM)
        self.assertIn("HV", classes)
        pats = pro["net_settings"]["netclass_patterns"]
        self.assertIn({"netclass": "POWER", "pattern": "VCC"}, pats)
        self.assertIn({"netclass": "HV", "pattern": "/B"}, pats)
        existing = {"net_settings": {"classes": [{"name": "Default", "clearance": 0.2, "track_width": 0.3},
                                                 {"name": "POWER", "track_width": 1.2}]}}
        pro = rule_corpus.make_project(existing, None, [])
        widths = {c["name"]: c["track_width"] for c in pro["net_settings"]["classes"]}
        self.assertEqual(widths, {"Default": 0.3, "POWER": 1.2, "HV": 0.3})  # never narrowed
        args, notes = [], []
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, "x.kicad_dru")
            with open(path, "w") as f:
                f.write(rule_corpus.dru_text())
            args, notes = kr.custom_rule_floors(path)
        self.assertEqual(notes, [])  # everything the corpus asks for reaches the router
        self.assertEqual(args, ["--class-clearance-um", "HV=1500.0", "--class-width-um", "POWER=800.0"])

    def test_one_factor_projects_and_rules(self):
        # a wider POWER class alone: no HV class, no HV rule
        pro = rule_corpus.make_project({}, "VCC", [], power_width_mm=1.6, hv=False)
        self.assertEqual([c["name"] for c in pro["net_settings"]["classes"]], ["POWER"])
        self.assertEqual(pro["net_settings"]["classes"][0]["track_width"], 1.6)
        self.assertEqual(rule_corpus.dru_text(None, 1.6).count("(rule"), 1)
        self.assertIn("(min 1.6mm)", rule_corpus.dru_text(None, 1.6))
        # an HV class alone: the board's POWER class is left as it is
        existing = {"net_settings": {"classes": [{"name": "POWER", "track_width": 0.5}]}}
        pro = rule_corpus.make_project(existing, "VCC", ["/A"], power_width_mm=None)
        self.assertEqual({c["name"]: c["track_width"] for c in pro["net_settings"]["classes"]},
                         {"POWER": 0.5, "HV": 0.25})
        self.assertEqual(pro["net_settings"]["netclass_patterns"], [{"netclass": "HV", "pattern": "/A"}])
        text = rule_corpus.dru_text(3.0, None)
        self.assertIn("(min 3mm)", text)
        self.assertNotIn("POWER", text)
        self.assertEqual(rule_corpus.dru_text(None, None), "(version 1)\n")

    def test_make_variant_and_main(self):
        fake = FakeBoardPcbnew([["GND", "VCC", "/A"], ["VCC", "/A", "/B", "/B", "VCC", "VCC", "VCC"]])
        with tempfile.TemporaryDirectory() as d:
            src = os.path.join(d, "b.kicad_pcb")
            Path(src).write_text("(kicad_pcb)")
            with open(os.path.join(d, "b.kicad_pro"), "w") as f:
                json.dump({"net_settings": {"classes": [], "netclass_patterns": []}}, f)
            out = os.path.join(d, "out")
            path, chosen = rule_corpus.make_variant(src, out, pcbnew=fake)
            self.assertEqual(path, os.path.join(out, "b-rules.kicad_pcb"))
            self.assertEqual(chosen, {"power": "VCC", "hv": ["/A", "/B"], "hv_room_mm": [100.0, 100.0],
                                      "hv_gap_mm": [100.0, 100.0]})
            self.assertTrue(os.path.exists(os.path.join(out, "b-rules.kicad_dru")))
            with open(os.path.join(out, "b-rules.kicad_pro")) as f:
                self.assertEqual(len(json.load(f)["net_settings"]["netclass_patterns"]), 3)
            src2 = os.path.join(d, "noproject.kicad_pcb")
            Path(src2).write_text("(kicad_pcb)")
            _, chosen = rule_corpus.make_variant(src2, out, pcbnew=FakeBoardPcbnew([["GND", "GND"]]))
            self.assertEqual(chosen, {"power": [], "hv": []})
        self.assertEqual(rule_corpus.main(["x"]), 64)
        self.assertEqual(rule_corpus.main(["x", "--help"]), 0)
        saved = rule_corpus.demo_root
        try:
            rule_corpus.demo_root = lambda: None
            self.assertEqual(rule_corpus.main(["x", "out", "--demos"]), 1)
            with contextlib.redirect_stderr(io.StringIO()) as err:
                self.assertEqual(rule_corpus.main(["x", "out", "--stand-in"]), 1)
                self.assertEqual(rule_corpus.main(["x", "out", "--stand-in", "--bogus"]), 64)
                self.assertEqual(rule_corpus.main(["x", "out", "--stand-in", "--power-widths"]), 64)
                self.assertEqual(rule_corpus.main(["x", "out", "--stand-in", "--hv-clearances", "3,1.5"]), 64)
            self.assertIn("were not found", err.getvalue())
            self.assertIn("unknown option --bogus", err.getvalue())
            self.assertIn("an option needs a value", err.getvalue())
            self.assertIn("increasing figures", err.getvalue())
        finally:
            rule_corpus.demo_root = saved

    def test_variant_keeps_hv_off_the_fine_pitch_part_and_sealed_keeps_the_old_case(self):
        fake = FakeBoardPcbnew(FINE, zones=[FakeZone("VCC"), FakeZone("/C", rule_area=True), FakeZone("")])
        with tempfile.TemporaryDirectory() as d:
            src = write_board(d, "b")
            out = os.path.join(d, "out")
            path, chosen = rule_corpus.make_variant(src, out, pcbnew=fake)
            self.assertEqual(chosen["hv"], ["/C", "/D"])           # /A and /B sit on U's 0.5 mm pins
            self.assertEqual(chosen["hv_room_mm"], [6.0, 2.0])
            self.assertEqual(chosen["hv_gap_mm"], [6.0, 2.0])      # the stand-ins' pads are points
            self.assertEqual(chosen["power"], "VCC")
            path, chosen = rule_corpus.make_variant(src, out, pcbnew=fake, sealed=True, suffix="-rules-sealed")
            self.assertEqual(os.path.basename(path), "b-rules-sealed.kicad_pcb")
            self.assertEqual((chosen["hv"], chosen["hv_room_mm"], chosen["hv_gap_mm"]), (["/A", "/B"], [0.5, 0.5], [0.5, 0.5]))
            # pours kept: the pour's net (VCC) takes no class; a rule area's net is no pour
            _, chosen = rule_corpus.make_variant(src, out, pcbnew=fake, keep_pours=True, name="kept")
            self.assertEqual((chosen["power"], chosen["hv"]), ([], ["/C", "/D"]))
            self.assertTrue(os.path.exists(os.path.join(out, "kept.kicad_dru")))
            # the command: --sealed writes the hard case beside the default
            saved = rule_corpus.make_variant
            calls = []
            try:
                rule_corpus.make_variant = lambda b, o, **kw: (calls.append((b, kw)), ("p", {}))[1]
                with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
                    self.assertEqual(rule_corpus.main(["x", out, "--sealed", src]), 0)
                    self.assertEqual(rule_corpus.main(["x", out, src]), 0)
                    self.assertEqual(rule_corpus.main(["x", out, "--sealed"]), 1)
            finally:
                rule_corpus.make_variant = saved
            self.assertEqual(calls, [(src, {"reader": None, "sealed": True, "suffix": "-rules-sealed"}),
                                     (src, {"reader": None, "sealed": False, "suffix": "-rules"})])
            # the folder is a synthetic corpus: bench.py --boards labels it so (review of #30)
            m = corpus.load(out)
            self.assertEqual((m["synthetic"], m["source"]), (True, rule_corpus.RULES_SOURCE))
            self.assertEqual(sorted(b["board"] for b in m["boards"]), ["b-rules", "b-rules-sealed", "kept"])
            self.assertTrue(corpus.for_bench(out)["synthetic"])

    def test_variant_note_and_manifest_notes(self):
        self.assertEqual(rule_corpus.variant_note({"power": "VCC", "hv": ["/C", "/D"]}), "POWER on VCC; HV on /C, /D")
        self.assertEqual(rule_corpus.variant_note({"power": [], "hv": []}), "POWER on no net; HV on no net")
        self.assertEqual(rule_corpus.variant_note({}), "POWER on no net; HV on no net")
        self.assertEqual(rule_corpus.variant_note({"power": "VCC", "hv": ["/C"], "hv_room_mm": [5.0], "hv_gap_mm": [3.4]}),
                         "POWER on VCC; HV on /C (pitch room 5 mm, copper gap 3.4 mm)")
        with tempfile.TemporaryDirectory() as d:
            write_board(d, "x-rules")
            rule_corpus.write_manifest(d, "src", {"x-rules": "POWER on A; HV on no net", "absent": "ignored"})
            m = corpus.load(d)
            self.assertEqual([(b["board"], b["note"]) for b in m["boards"]], [("x-rules", "POWER on A; HV on no net")])
            rule_corpus.write_manifest(d, "src", {})  # a later run keeps what an earlier one noted
            self.assertEqual(corpus.load(d)["boards"][0]["note"], "POWER on A; HV on no net")

    def test_a_control_carries_only_todays_rules(self):
        # Review of #30: a source rule file removed since an earlier run must not survive in the control.
        with tempfile.TemporaryDirectory() as d:
            src = write_board(os.path.join(d, "src"), "b", PRO, DRU)
            out = os.path.join(d, "out")
            dst = rule_corpus.copy_control(src, out, "ctl")
            self.assertTrue(os.path.exists(os.path.join(out, "ctl.kicad_dru")))
            os.remove(os.path.join(d, "src", "b.kicad_dru"))
            os.remove(os.path.join(d, "src", "b.kicad_pro"))
            self.assertEqual(rule_corpus.copy_control(src, out, "ctl"), dst)
            self.assertEqual(sorted(os.listdir(out)), ["ctl.kicad_pcb"])

    def test_stand_in_set(self):
        self.assertEqual(rule_corpus.stand_in_name("StickHub", "hv", 3.0), "synthetic-StickHub-hv30")
        self.assertEqual(rule_corpus.stand_in_name("b", "pw", 0.8), "synthetic-b-pw08")
        self.assertEqual(rule_corpus.stand_in_name("b", "pw", 1.6, keep_pours=True), "synthetic-b-pours-pw16")
        self.assertEqual(rule_corpus.stand_in_name("b", "base"), "synthetic-b-base")
        fake = FakeBoardPcbnew(FINE, zones=[FakeZone("VCC")])
        with tempfile.TemporaryDirectory() as d:
            write_board(d, "one", PRO, DRU)
            write_board(d, "two")
            out = os.path.join(d, "standin")
            made = rule_corpus.stand_in(out, [(os.path.join(d, "one.kicad_pcb"), False),
                                              (os.path.join(d, "two.kicad_pcb"), True)], pcbnew=fake)
            names = [os.path.splitext(os.path.basename(p))[0] for p, _ in made]
            self.assertEqual(names, ["synthetic-one-base", "synthetic-one-pw08", "synthetic-one-pw16",
                                     "synthetic-one-hv15", "synthetic-one-hv30", "synthetic-two-pours-base",
                                     "synthetic-two-pours-pw08", "synthetic-two-pours-pw16",
                                     "synthetic-two-pours-hv15", "synthetic-two-pours-hv30"])
            # the control is the board and its rules untouched; a board without a project gets none
            for ext in (".kicad_pcb", ".kicad_pro", ".kicad_dru"):
                with open(os.path.join(d, "one" + ext)) as f, open(os.path.join(out, "synthetic-one-base" + ext)) as g:
                    self.assertEqual(f.read(), g.read())
            self.assertFalse(os.path.exists(os.path.join(out, "synthetic-two-pours-base.kicad_pro")))
            chosen = dict(zip(names, (c for _, c in made)))
            # one factor per board; both clearance steps on the same nets, with room for the larger
            self.assertEqual(chosen["synthetic-one-pw16"], {"power": ["VCC", "+5V"], "hv": []})   # PRO's POWER nets
            self.assertEqual(chosen["synthetic-one-hv15"], chosen["synthetic-one-hv30"])
            self.assertEqual(chosen["synthetic-one-hv30"]["hv"], ["/C"])   # /D has 2 mm: not enough for 3 mm
            self.assertEqual(chosen["synthetic-two-pours-pw08"]["power"], [])    # VCC is the kept pour's net
            manifest = corpus.load(out)
            self.assertTrue(manifest["synthetic"])
            self.assertIn("SYNTHETIC", manifest["source"])
            by = {b["board"]: b for b in manifest["boards"]}
            self.assertEqual(sorted(by), sorted(names))
            self.assertEqual([b["keep_pours"] for b in manifest["boards"]], [False] * 5 + [True] * 5)
            self.assertEqual(by["synthetic-one-base"]["note"], "control: the demo board and its rules unchanged (sha256 %s)"
                             % rule_corpus.file_sha256(os.path.join(d, "one.kicad_pcb")))  # of the file as it is on disk
            self.assertEqual(manifest["source"], rule_corpus.STAND_IN_SOURCE + "; POWER 0.8, 1.6 mm, HV 1.5, 3 mm")
            self.assertEqual(by["synthetic-two-pours-hv30"]["largest_clearance_mm"], 3.0)
            self.assertEqual(by["synthetic-two-pours-hv30"]["rule_floors"], ["--class-clearance-um", "HV=3000.0"])
            self.assertEqual(by["synthetic-one-pw16"]["widest_track_mm"], 1.6)
            self.assertEqual(by["synthetic-one-hv15"]["note"], "HV (1.5 mm) on /C (pitch room 6 mm, copper gap 6 mm)")
            self.assertEqual(by["synthetic-one-pw08"]["note"], "POWER (0.8 mm) on VCC, +5V")
            self.assertEqual(by["synthetic-two-pours-pw08"]["note"], "POWER (0.8 mm) on no net")
            text = "\n".join(corpus.table(manifest))
            self.assertTrue(text.startswith("**SYNTHETIC boards"))
            for line in text.splitlines():
                if line.startswith("| synthetic") or line.startswith("- "):
                    self.assertIn("synthetic", line)

    def test_copper_gap_is_copper_to_copper_not_centre_to_centre(self):
        # The defect: a large pad close to a small one was given its pitch as room.
        def copper(*pads):
            return rule_corpus.board_copper(FakeBoardPcbnew([list(pads)]).LoadBoard("x"))

        big_and_small = copper(("/A", 0.0, 0.0, {"w": 4.0, "h": 4.0}), ("/A", 50.0, 0.0), ("/B", 3.0, 0.0, {"w": 0.5, "h": 0.5}))
        self.assertEqual(rule_corpus.net_rooms([(c["net"], (c["box"][0] + c["box"][2]) / 2, 0.0) for c in big_and_small],
                                               ["/A"]), {"/A": 3.0})
        self.assertEqual(rule_corpus.net_gaps(big_and_small, ["/A", "/none"]), {"/A": 0.75, "/none": float("inf")})
        # exact on the pads' own shapes, not their boxes: two round pads on a diagonal
        a, b = copper(("/A", 0.0, 0.0, {"w": 1.6, "h": 1.6, "round": True}), ("/B", 2.0, 2.0, {"w": 1.6, "h": 1.6, "round": True}))
        self.assertAlmostEqual(rule_corpus.box_gap_mm(a["box"], b["box"]), math.hypot(0.4, 0.4))
        self.assertAlmostEqual(rule_corpus.copper_gap_mm(a, b), math.hypot(2, 2) - 1.6, delta=0.0011)
        self.assertGreater(rule_corpus.copper_gap_mm(a, b), rule_corpus.box_gap_mm(a["box"], b["box"]))
        # boxes that overlap around copper that does not touch: two round pads corner to corner
        a, b = copper(("/A", 0.0, 0.0, {"w": 1.6, "h": 1.6, "round": True}), ("/B", 1.4, 1.4, {"w": 1.6, "h": 1.6, "round": True}))
        self.assertEqual(rule_corpus.box_gap_mm(a["box"], b["box"]), 0.0)
        self.assertAlmostEqual(rule_corpus.copper_gap_mm(a, b), math.hypot(1.4, 1.4) - 1.6, delta=0.0011)
        # touching and overlapping copper has no gap
        a, b = copper(("/A", 0.0, 0.0, {"w": 1.0, "h": 1.0}), ("/B", 0.9, 0.0, {"w": 1.0, "h": 1.0}))
        self.assertEqual(rule_corpus.copper_gap_mm(a, b), 0.0)
        a, b = copper(("/A", 0.0, 0.0, {"w": 1.0, "h": 1.0}), ("/B", 1.0, 0.0, {"w": 1.0, "h": 1.0}))
        self.assertEqual(rule_corpus.copper_gap_mm(a, b), 0.0)
        # copper on different layers is not a neighbour; a pad with no copper is not counted
        top, bottom, hole = copper(("/A", 0.0, 0.0, {"w": 1.0, "h": 1.0}), ("/B", 0.2, 0.0, {"w": 1.0, "h": 1.0, "layers": (2,)}),
                                   ("/C", 0.1, 0.0, {"layers": ()})) + [None]
        self.assertIsNone(hole)
        self.assertEqual(rule_corpus.copper_gap_mm(top, bottom), float("inf"))
        self.assertEqual(rule_corpus.net_gaps([top, bottom], ["/A"]), {"/A": float("inf")})
        # a through-hole pad is measured on every shared layer: the closest counts
        a, b = copper(("/A", 0.0, 0.0, {"w": 1.0, "h": 1.0, "layers": (0, 2)}),
                      ("/B", 3.0, 0.0, {"w": 1.0, "h": 1.0, "layers": (0, 2), "per_layer": {2: (3.0, 1.0)}}))
        self.assertAlmostEqual(rule_corpus.copper_gap_mm(a, b), 1.0, delta=0.0011)
        # beyond the limit a lower bound is enough, and KiCad's shapes are not asked
        a, b = copper(("/A", 0.0, 0.0), ("/B", 30.0, 0.0))
        FakeShape.asked = 0
        self.assertEqual(rule_corpus.copper_gap_mm(a, b), 30.0)
        self.assertEqual(rule_corpus.copper_gap_mm(a, b, limit_mm=40.0), 30.0 - 0.001 * 0)  # found to the step
        self.assertGreater(FakeShape.asked, 0)
        a, b = copper(("/A", 0.0, 0.0, {"w": 1.6, "h": 1.6, "round": True}), ("/B", 8.0, 8.0, {"w": 1.6, "h": 1.6, "round": True}))
        self.assertEqual(rule_corpus.copper_gap_mm(a, b, limit_mm=9.5), 9.5)  # boxes 9.05 apart, copper 9.71: at least the limit
        # the closest pad of any other net decides, a pad with no net included
        board = copper(("/A", 0.0, 0.0), ("/A", 10.0, 0.0), ("/B", 0.0, 4.0), ("", 12.0, 0.0), ("/B", 99.0, 0.0))
        self.assertEqual(rule_corpus.net_gaps(board, ["/A", "/B"]), {"/A": 2.0, "/B": 4.0})

    def test_stand_in_makes_an_hv_step_only_where_there_is_copper_room_for_it(self):
        counts = {"/A": 2, "/B": 2, "/C": 2, "VCC": 5, "GND": 2}
        nets = rule_corpus.stand_in_hv_nets
        self.assertEqual(nets(counts, [], {"/A": 3.4, "/B": 2.0, "/C": 0.2}, (1.5, 3.0)), (["/A"], [1.5, 3.0]))
        self.assertEqual(nets(counts, [], {"/A": 3.4, "/B": 3.0, "/C": 9.0}, (1.5, 3.0)), (["/A", "/B"], [1.5, 3.0]))
        self.assertEqual(nets(counts, [], {"/A": 2.9, "/B": 2.0, "/C": 0.2}, (1.5, 3.0)), (["/A", "/B"], [1.5]))
        self.assertEqual(nets(counts, [], {"/A": 1.14, "/B": 1.0, "/C": 0.2}, (1.5, 3.0)), ([], []))
        self.assertEqual(nets(counts, [], {"/A": 9.0}, (1.5, 3.0), exclude=["/A"]), ([], []))
        self.assertEqual(nets({"GND": 2}, [], {}, (1.5, 3.0)), ([], []))
        self.assertEqual(nets(counts, ["/A"], {"/A": 9.0, "/B": 1.6}, (1.5, 3.0)), (["/B"], [1.5]))  # /A is POWER
        # a dense board: /A and /B sit 1 mm copper to copper from their neighbours
        dense = [[("/A", 0.0, 0.0, {"w": 1.5, "h": 1.5}), ("/B", 2.5, 0.0, {"w": 1.5, "h": 1.5}), ("VCC", 5.0, 0.0, {"w": 1.5, "h": 1.5})],
                 [("/A", 0.0, 2.5, {"w": 1.5, "h": 1.5}), ("/B", 2.5, 2.5, {"w": 1.5, "h": 1.5}), ("VCC", 5.0, 2.5, {"w": 1.5, "h": 1.5})],
                 ["VCC"]]
        with tempfile.TemporaryDirectory() as d:
            src, out = write_board(d, "dense"), os.path.join(d, "standin")
            for stale in ("synthetic-dense-hv15", "synthetic-dense-hv30"):  # left by an earlier, laxer run
                write_board(out, stale, PRO, DRU)
            made = rule_corpus.stand_in(out, [(src, False)], pcbnew=FakeBoardPcbnew(dense))
            self.assertEqual([os.path.basename(p) for p, _ in made],
                             ["synthetic-dense-base.kicad_pcb", "synthetic-dense-pw08.kicad_pcb", "synthetic-dense-pw16.kicad_pcb"])
            self.assertEqual(sorted(os.listdir(out)), sorted(
                ["corpus.json"] + ["synthetic-dense-%s.%s" % (k, e) for k in ("pw08", "pw16") for e in ("kicad_pcb", "kicad_pro", "kicad_dru")]
                + ["synthetic-dense-base.kicad_pcb"]))
            by = {b["board"]: b for b in corpus.load(out)["boards"]}
            self.assertEqual(sorted(by), ["synthetic-dense-base", "synthetic-dense-pw08", "synthetic-dense-pw16"])
            self.assertTrue(by["synthetic-dense-base"]["note"].endswith(
                "; no HV variant at 1.5, 3 mm: the most copper gap a two-pad net has is 1 mm"))
            # the figures are options (decision 15): a clearance the board has room for is made
            made = rule_corpus.stand_in(out, [(src, False)], pcbnew=FakeBoardPcbnew(dense), widths=(0.5,), clearances=(0.6, 1.0, 2.0))
            self.assertEqual([os.path.basename(p)[len("synthetic-dense-"):-len(".kicad_pcb")] for p, _ in made],
                             ["base", "pw05", "hv06", "hv10"])
            m = corpus.load(out)
            self.assertTrue(m["source"].endswith("; POWER 0.5 mm, HV 0.6, 1, 2 mm"))
            by = {b["board"]: b for b in m["boards"]}
            self.assertEqual(by["synthetic-dense-hv10"]["note"],
                             "HV (1 mm) on /A (pitch room 2.5 mm, copper gap 1 mm), /B (pitch room 2.5 mm, copper gap 1 mm)")
            self.assertIn("; no HV variant at 2 mm: the most copper gap a two-pad net has is 1 mm", by["synthetic-dense-base"]["note"])
            # Review of #35: a run with other figures leaves none of the last run's variants behind
            # (the manifest lists every board in the folder), and touches nothing it did not name
            write_board(out, "synthetic-other-pw08")       # another board's variant
            write_board(out, "synthetic-dense-notes")      # not a name the generator gives
            write_board(out, "mine")
            made = rule_corpus.stand_in(out, [(src, False)], pcbnew=FakeBoardPcbnew(dense), widths=(0.5,), clearances=(0.6,))
            self.assertEqual(sorted(f[:-len(".kicad_pcb")] for f in os.listdir(out) if f.endswith(".kicad_pcb")),
                             ["mine", "synthetic-dense-base", "synthetic-dense-hv06", "synthetic-dense-notes",
                              "synthetic-dense-pw05", "synthetic-other-pw08"])
            self.assertFalse([f for f in os.listdir(out) if "hv10" in f or "pw16" in f])   # projects and rules too
            for extra in ("synthetic-other-pw08", "synthetic-dense-notes", "mine"):
                os.remove(os.path.join(out, extra + ".kicad_pcb"))
            # two figures that would name two boards alike are refused before anything is written
            before = sorted(os.listdir(out))
            with self.assertRaisesRegex(ValueError, "two figures of 0.21, 0.24 give boards the same name"):
                rule_corpus.stand_in(out, [(src, False)], pcbnew=FakeBoardPcbnew(dense), clearances=(0.21, 0.24))
            with self.assertRaisesRegex(ValueError, "two figures of 1, 1.04"):
                rule_corpus.stand_in(out, [(src, False)], pcbnew=FakeBoardPcbnew(dense), widths=(1.0, 1.04))
            self.assertEqual(sorted(os.listdir(out)), before)
            # a board with no two-pad net at all
            rule_corpus.stand_in(out, [(src, False)], pcbnew=FakeBoardPcbnew([["VCC", "VCC", "VCC"]]))
            self.assertTrue(corpus.load(out)["boards"][0]["note"].endswith("the board has no two-pad net to give the class to"))

    def test_a_clearance_past_the_usual_limit_is_still_measured_exactly(self):
        # Review of #35: past 10 mm a gap was only the boxes' lower bound, so a step with room was left out.
        far = [[("/A", 0.0, 0.0, {"w": 1.6, "h": 1.6, "round": True}), ("/B", 10.0, 10.0, {"w": 1.6, "h": 1.6, "round": True}),
                ("VCC", 80.0, 0.0)], [("/A", 0.0, 0.0, {"w": 1.6, "h": 1.6, "round": True}), ("VCC", 80.0, 40.0), ("VCC", 90.0, 0.0)],
               [("/B", 10.0, 10.0, {"w": 1.6, "h": 1.6, "round": True})]]
        copper = rule_corpus.board_copper(FakeBoardPcbnew(far).LoadBoard("x"))
        self.assertAlmostEqual(rule_corpus.net_gaps(copper, ["/A"])["/A"], 11.879, places=3)        # the boxes, at the default limit
        self.assertAlmostEqual(rule_corpus.net_gaps(copper, ["/A"], 12.0)["/A"], 12.0, places=3)    # at least the limit
        self.assertAlmostEqual(rule_corpus.net_gaps(copper, ["/A"], 13.0)["/A"], 12.542, places=2)  # the copper
        with tempfile.TemporaryDirectory() as d:
            src, out = write_board(d, "far"), os.path.join(d, "standin")
            made = rule_corpus.stand_in(out, [(src, False)], pcbnew=FakeBoardPcbnew(far), widths=(0.8,), clearances=(12.0, 12.5, 13.0))
            self.assertEqual([os.path.basename(p)[len("synthetic-far-"):-len(".kicad_pcb")] for p, _ in made],
                             ["base", "pw08", "hv120", "hv125"])
            by = {b["board"]: b for b in corpus.load(out)["boards"]}
            self.assertIn("copper gap 12.54", by["synthetic-far-hv125"]["note"])
            self.assertIn("no HV variant at 13 mm: the most copper gap a two-pad net has is 12.54", by["synthetic-far-base"]["note"])

    def test_mm_lists(self):
        self.assertEqual(rule_corpus.parse_mm_list("0.8,1.6"), (0.8, 1.6))
        self.assertEqual(rule_corpus.parse_mm_list("3"), (3.0,))
        for bad in ("", "a", "1.6,0.8", "1,1", "0,1", "-1", "nan", "inf", "1,,2"):
            with self.assertRaises(ValueError, msg=bad):
                rule_corpus.parse_mm_list(bad)

    def test_stand_in_sources_are_pinned(self):
        with tempfile.TemporaryDirectory() as d:
            def put(rel, text):
                os.makedirs(os.path.dirname(os.path.join(d, rel)), exist_ok=True)
                with open(os.path.join(d, rel), "w") as f:
                    f.write(text)
                return hashlib.sha256(text.encode()).hexdigest()
            pins = {"a/a.kicad_pcb": put("a/a.kicad_pcb", "A"), "a/a.kicad_pro": put("a/a.kicad_pro", "{}"),
                    "b/b.kicad_pcb": put("b/b.kicad_pcb", "B")}
            self.assertEqual(rule_corpus.file_sha256(os.path.join(d, "a/a.kicad_pcb")), pins["a/a.kicad_pcb"])
            self.assertEqual(rule_corpus.pin_differences(d, pins), [])
            put("a/a.kicad_pcb", "A2")               # changed
            os.remove(os.path.join(d, "a/a.kicad_pro"))  # gone
            put("b/b.kicad_dru", "(version 1)")      # a rule file the pinned board did not have
            put("b/b.kicad_pro", "{}")
            put("c/c.kicad_pcb", "not a source")     # other demos are not the stand-in's business
            self.assertEqual(rule_corpus.pin_differences(d, pins),
                             ["a/a.kicad_pcb has changed", "a/a.kicad_pro is missing", "b/b.kicad_pro is new", "b/b.kicad_dru is new"])
        # the real pins: every stand-in board's .kicad_pcb and .kicad_pro, by sha256
        files = rule_corpus.STAND_IN_PINS["files"]
        self.assertEqual(sorted(files), sorted(b + e for b in {b for b, _ in rule_corpus.STAND_IN_BOARDS} for e in (".kicad_pcb", ".kicad_pro")))
        self.assertTrue(all(len(h) == 64 and set(h) <= set("0123456789abcdef") for h in files.values()))
        self.assertEqual(rule_corpus.stand_in_source((0.8, 1.6), (1.5, 3.0)), rule_corpus.STAND_IN_SOURCE + "; POWER 0.8, 1.6 mm, HV 1.5, 3 mm")
        self.assertEqual(rule_corpus.stand_in_source((1.0,), (2.0,), ["x has changed", "y is new"]),
                         rule_corpus.STAND_IN_SOURCE + "; POWER 1 mm, HV 2 mm; UNPINNED: 2 source file(s) differ from "
                         "kicad-demos 10.0.8, which the records before it were made from (x has changed; y is new)")

    def test_stand_in_command_refuses_sources_that_are_not_the_pinned_ones(self):
        with tempfile.TemporaryDirectory() as d:
            root, out = os.path.join(d, "demos"), os.path.join(d, "out")
            for board, _ in rule_corpus.STAND_IN_BOARDS:
                write_board(os.path.join(root, os.path.dirname(board)), os.path.basename(board), PRO)
            saved = rule_corpus.demo_root, rule_corpus.stand_in, rule_corpus.STAND_IN_PINS
            calls = []
            try:
                rule_corpus.demo_root = lambda: root
                rule_corpus.stand_in = lambda o, boards, **kw: (calls.append((len(boards), kw)), [("p", {"hv": []})])[1]
                with contextlib.redirect_stdout(io.StringIO()) as shown, contextlib.redirect_stderr(io.StringIO()) as err:
                    self.assertEqual(rule_corpus.main(["x", out, "--stand-in"]), 1)   # these are not KiCad's demos
                    self.assertEqual(calls, [])
                    self.assertIn("pic_programmer/pic_programmer.kicad_pcb has changed", err.getvalue())
                    self.assertIn("--unpinned", err.getvalue())
                    self.assertEqual(rule_corpus.main(["x", out, "--stand-in", "--unpinned", "--hv-clearances", "2",
                                                       "--power-widths", "1,2"]), 0)
                    self.assertEqual(shown.getvalue(), "p\n")
                    rule_corpus.stand_in = saved[1]   # the real one refuses figures that name two boards alike
                    self.assertEqual(rule_corpus.main(["x", out, "--stand-in", "--unpinned", "--hv-clearances", "0.21,0.24"]), 64)
                    self.assertIn("give boards the same name", err.getvalue())
                    self.assertFalse(os.path.exists(out))
                    rule_corpus.stand_in = lambda o, boards, **kw: (calls.append((len(boards), kw)), [("p", {"hv": []})])[1]
                    (n, kw), = calls
                    self.assertEqual((n, kw["widths"], kw["clearances"]), (5, (1.0, 2.0), (2.0,)))
                    self.assertIn("; UNPINNED: 8 source file(s) differ from kicad-demos 10.0.8", kw["source"])
                    # sources that are the pinned ones need no flag, and the source line says nothing more
                    rule_corpus.STAND_IN_PINS = dict(saved[2], files={
                        os.path.relpath(os.path.join(dp, f), root).replace(os.sep, "/"): rule_corpus.file_sha256(os.path.join(dp, f))
                        for dp, _, fs in os.walk(root) for f in fs})
                    self.assertEqual(rule_corpus.main(["x", out, "--stand-in"]), 0)
                    self.assertEqual(calls[-1][1], {"reader": None, "widths": rule_corpus.STAND_IN_WIDTHS_MM,
                                                    "clearances": rule_corpus.STAND_IN_CLEARANCES_MM,
                                                    "source": rule_corpus.stand_in_source(rule_corpus.STAND_IN_WIDTHS_MM,
                                                                                          rule_corpus.STAND_IN_CLEARANCES_MM)})
            finally:
                rule_corpus.demo_root, rule_corpus.stand_in, rule_corpus.STAND_IN_PINS = saved


PCB_TEXT = """(kicad_pcb (version 20250907) (generator "pcbnew")
  (layers (0 "F.Cu" signal) (4 "In1.Cu" power) (2 "B.Cu" signal) (5 "F.SilkS" user "F.Silkscreen") (25 "Edge.Cuts" user))
  (net 0 "") (net 1 "GND")
  (footprint "R" (layer "F.Cu") (zone_connect 1))
  (zone (net 1) (net_name "GND") (layer "F.Cu") (fill yes))
  (zone (net 1) (net_name "GND") (layer "B.Cu"))
  (zone (net "+5V") (layer "B.Cu"))
  (zone (net 0) (net_name "") (layers "F.Cu" "B.Cu") (keepout (tracks not_allowed) (vias allowed)))
  (zone (net 1) (net_name "GND") (layer "F.Cu") (keepout (tracks allowed)))
  (zone (net 0) (net_name "") (layer "F.Cu"))
)
"""


def write_board(folder, stem, pro=None, dru=None, text=PCB_TEXT):
    os.makedirs(folder, exist_ok=True)
    path = os.path.join(folder, stem + ".kicad_pcb")
    with open(path, "w", encoding="utf-8") as f:
        f.write(text)
    if pro is not None:
        with open(os.path.join(folder, stem + ".kicad_pro"), "w", encoding="utf-8") as f:
            json.dump(pro, f)
    if dru is not None:
        with open(os.path.join(folder, stem + ".kicad_dru"), "w", encoding="utf-8") as f:
            f.write(dru)
    return path


PRO = {"board": {"design_settings": {"rules": {"min_clearance": 0.3}}},
       "net_settings": {"classes": [{"name": "Default", "clearance": 0.2, "track_width": 0.25},
                                    {"name": "POWER", "clearance": 0.25, "track_width": 1.0}, {"name": "bare"}],
                        "netclass_patterns": [{"netclass": "POWER", "pattern": "VCC"},
                                              {"netclass": "POWER", "pattern": "+5V"}]}}
DRU = ('(version 1)\n(rule "HV" (condition "A.NetClass == \'HV\'") (constraint clearance (min 2.5mm)))\n'
       '(rule "W" (condition "A.NetName == \'/VIN\'") (constraint track_width (min 2mm)))\n'
       '(rule "all" (constraint clearance (min 0.4mm)))\n'
       '(rule "len" (condition "A.NetClass == \'HV\'") (constraint length (max 10mm)))\n')


class Corpus(unittest.TestCase):
    def test_find_boards_skips_kicads_own_copies(self):
        with tempfile.TemporaryDirectory() as d:
            for folder, stem in (("", "b"), ("a/deep", "c"), ("a-backups", "old"), (".git", "x"), ("", "_autosave-b")):
                write_board(os.path.join(d, folder), stem)
            open(os.path.join(d, "notes.txt"), "w").close()
            self.assertEqual(corpus.find_boards(d), ["a/deep/c.kicad_pcb", "b.kicad_pcb"])
            self.assertEqual(corpus.find_boards(os.path.join(d, "nowhere")), [])

    def test_board_facts(self):
        self.assertEqual(corpus.board_facts(PCB_TEXT), (3, 3, ["+5V", "GND"]))
        self.assertEqual(corpus.board_facts("(kicad_pcb (version 1))"), (0, 0, []))
        # Review of #30: a KiCad 10 pour on a net named with digits only is a pour; a legacy zone
        # with no net (net 0, net_name "") and a KiCad 10 zone with an empty name are not.
        text = ('(kicad_pcb (zone (net "123") (layer "F.Cu")) (zone (net "") (layer "F.Cu"))\n'
                '  (zone (net 0) (net_name "") (layer "B.Cu")) (zone (net 7) (net_name "-5V") (layer "B.Cu")))')
        self.assertEqual(corpus.board_facts(text), (0, 2, ["-5V", "123"]))
        for bad in ("", "(module x)", "words"):
            with self.assertRaises(ValueError):
                corpus.board_facts(bad)
        with self.assertRaises(ValueError):
            corpus.board_facts("(kicad_pcb (layers")

    def test_project_facts(self):
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, "p.kicad_pro")
            self.assertEqual(corpus.project_facts(path), ([], None))
            with open(path, "w") as f:
                json.dump(PRO, f)
            classes, min_clearance = corpus.project_facts(path)
            self.assertEqual(min_clearance, 0.3)
            self.assertEqual(classes[1], {"name": "POWER", "track_width_mm": 1.0, "clearance_mm": 0.25, "patterns": 2})
            self.assertEqual(classes[2], {"name": "bare", "track_width_mm": None, "clearance_mm": None, "patterns": 0})
            for text in ("not json", "[1]", '{"net_settings": null, "board": null}'):
                with open(path, "w") as f:
                    f.write(text)
                self.assertEqual(corpus.project_facts(path), ([], None))

    def test_floor_values(self):
        self.assertEqual(corpus.floor_values([]), (None, None))
        self.assertEqual(corpus.floor_values(["--min-clearance-um", "400.0", "--class-clearance-um", "HV=2500.0",
                                              "--net-clearance-um", "/A=B=100.0", "--edge-clearance-um", "9000.0",
                                              "--class-width-um", "P=800.0", "--net-width-um", "/VIN=2000.0"]),
                         (2.5, 2.0))

    def test_manifest_of_a_folder(self):
        with tempfile.TemporaryDirectory() as d:
            write_board(d, "plain")
            write_board(os.path.join(d, "sub"), "ruled", PRO, DRU)
            m = corpus.build(d, keep_pours=["ruled"], notes={"ruled": "a note"})
            self.assertEqual((m["schema"], m["synthetic"], m["source"]), (1, False, ""))
            plain, ruled = m["boards"]
            self.assertEqual(plain, {"board": "plain", "file": "plain.kicad_pcb", "layers": 3, "classes": [],
                                     "rule_floors": [], "rule_notes": [], "largest_clearance_mm": None,
                                     "widest_track_mm": None, "pours": {"zones": 3, "nets": ["+5V", "GND"]},
                                     "keep_pours": False})
            self.assertEqual(ruled["file"], "sub/ruled.kicad_pcb")
            self.assertEqual(ruled["largest_clearance_mm"], 2.5)   # the custom rule, above every class
            self.assertEqual(ruled["widest_track_mm"], 2.0)
            self.assertEqual(len(ruled["rule_notes"]), 1)          # the length rule the router can't take
            self.assertTrue(ruled["keep_pours"])
            self.assertEqual(corpus.load(d), None)
            corpus.write(d, m)
            self.assertEqual(corpus.load(d), m)
            self.assertEqual(corpus.for_bench(d), m)
            # a second reading keeps what was set, unless it is given again
            again = corpus.build(d, old=dict(m, synthetic=True, source="made up"))
            self.assertEqual((again["synthetic"], again["source"]), (True, "made up"))
            self.assertEqual([(b["keep_pours"], b.get("note")) for b in again["boards"]], [(False, None), (True, "a note")])
            self.assertEqual([b["keep_pours"] for b in corpus.build(d, keep_pours=[], old=m)["boards"]], [False, False])
            self.assertFalse(corpus.build(d, synthetic=False, old=dict(m, synthetic=True))["synthetic"])
            with self.assertRaisesRegex(ValueError, "names no board"):
                corpus.build(d, keep_pours=["nope"])
            # a board added after the manifest was written: bench must not route a stale list
            write_board(d, "late")
            with self.assertRaisesRegex(ValueError, "late.kicad_pcb"):
                corpus.for_bench(d)
            write_board(os.path.join(d, "other"), "plain")
            with self.assertRaisesRegex(ValueError, "share a name.*plain"):
                corpus.build(d)

    def test_bench_reads_board_facts_afresh_and_keeps_the_manifests_settings(self):
        # Review of #30: a project edited after corpus.json was written must not leave the old
        # widths in the record of a run routed with the new ones.
        with tempfile.TemporaryDirectory() as d:
            write_board(d, "b", PRO, DRU)
            corpus.write(d, corpus.build(d, synthetic=True, source="gen", keep_pours=["b"], notes={"b": "n"}))
            pro = json.loads(json.dumps(PRO))
            pro["net_settings"]["classes"][1]["track_width"] = 3.0
            write_board(d, "b", pro, DRU.replace("2.5mm", "3.5mm"))
            m = corpus.for_bench(d)
            b = m["boards"][0]
            self.assertEqual([c["track_width_mm"] for c in b["classes"] if c["name"] == "POWER"], [3.0])
            self.assertEqual((b["widest_track_mm"], b["largest_clearance_mm"]), (3.0, 3.5))
            self.assertEqual((m["synthetic"], m["source"], b["keep_pours"], b["note"]), (True, "gen", True, "n"))
            with open(os.path.join(d, corpus.MANIFEST), encoding="utf-8") as f:
                self.assertEqual(json.load(f)["boards"][0]["widest_track_mm"], 2.0)  # the file is not rewritten

    def test_a_folder_without_a_manifest_is_read_as_it_stands(self):
        with tempfile.TemporaryDirectory() as d:
            with self.assertRaisesRegex(ValueError, "no .kicad_pcb"):
                corpus.for_bench(d)
            write_board(d, "b", PRO)
            m = corpus.for_bench(d)
            self.assertEqual([(b["board"], b["keep_pours"]) for b in m["boards"]], [("b", False)])
            self.assertFalse(os.path.exists(os.path.join(d, corpus.MANIFEST)))  # reading writes nothing

    def test_manifest_parsing_rejects_what_build_would_not_write(self):
        good = {"schema": 1, "synthetic": False, "source": "", "boards": [{"board": "b", "file": "x/b.kicad_pcb"}]}
        self.assertIs(corpus.check(good), good)
        for change, message in (({"boards": {}}, "list of boards"), ({"schema": 2}, "schema"),
                                ({"synthetic": "no"}, "synthetic"), ({"synthetic": None}, "synthetic"),
                                ({"boards": [{"board": "b"}]}, "name"), ({"boards": ["b"]}, "name"),
                                ({"boards": [{"board": "b", "file": "/abs/b.kicad_pcb"}]}, "inside"),
                                ({"boards": [{"board": "b", "file": "a/../../b.kicad_pcb"}]}, "inside"),
                                ({"boards": good["boards"] * 2}, "twice")):
            with self.assertRaisesRegex(ValueError, message):
                corpus.check(dict(good, **change))
        with self.assertRaisesRegex(ValueError, "list of boards"):
            corpus.check([])

    def test_a_boards_file_stays_inside_the_folder_on_every_platform(self):
        # Seen red on Windows: os.path.isabs("/abs/b.kicad_pcb") is False there, so the manifest
        # was accepted on one platform and refused on the others. The rule is now the tool's own.
        for good in ("b.kicad_pcb", "sub/b.kicad_pcb", "sub\\b.kicad_pcb", "a..b/c.kicad_pcb", "..a/b.kicad_pcb"):
            self.assertTrue(corpus.inside_folder(good), good)
        for bad in ("", "/abs/b.kicad_pcb", "\\abs\\b.kicad_pcb", "\\\\server\\share\\b.kicad_pcb", "C:/x/b.kicad_pcb",
                    "C:\\x\\b.kicad_pcb", "c:b.kicad_pcb", "../b.kicad_pcb", "a/../../b.kicad_pcb", "a\\..\\b.kicad_pcb", ".."):
            self.assertFalse(corpus.inside_folder(bad), bad)
            with self.assertRaisesRegex(ValueError, "inside"):
                corpus.check({"schema": 1, "synthetic": False, "boards": [{"board": "b", "file": bad}]})
        with tempfile.TemporaryDirectory() as d:
            with open(os.path.join(d, corpus.MANIFEST), "w") as f:
                f.write("{not json")
            with self.assertRaisesRegex(ValueError, "not JSON"):
                corpus.load(d)

    def test_table_and_labels(self):
        self.assertEqual(corpus.board_label("b", True), "b (synthetic)")
        self.assertEqual(corpus.board_label("Synthetic-b", True), "Synthetic-b")
        self.assertEqual(corpus.board_label("b", False), "b")
        with tempfile.TemporaryDirectory() as d:
            write_board(d, "ruled", PRO, DRU)
            write_board(d, "bare", text="(kicad_pcb (layers (0 \"F.Cu\" signal)))")
            m = corpus.build(d, keep_pours=["ruled"], notes={"ruled": "why"})
            lines = corpus.table(m)
            self.assertNotIn("SYNTHETIC", "\n".join(lines))
            self.assertIn("| ruled | 3 | Default 0.25/0.2, POWER 1/0.25, bare / | min clearance 0.4, HV clearance 2.5, "
                          "/VIN width 2 | 2.5 | 2 | 3 (+5V, GND), kept | 1 |", lines)
            self.assertIn("| bare | 1 |  |  |  |  | none | none |", lines)
            self.assertEqual(lines[-1], "- ruled: why")
            syn = corpus.table(dict(m, synthetic=True, source="made up."))
            self.assertEqual(syn[:4], ["**%s**" % corpus.SYNTHETIC_NOTE, "", "Source: made up.", ""])
            self.assertIn("| ruled (synthetic) | 3 |", "\n".join(syn))
            self.assertEqual(syn[-1], "- ruled (synthetic): why")
            self.assertIn("stripped", corpus.pours_text(dict(m["boards"][1], keep_pours=False)))
            many = {"pours": {"zones": 9, "nets": ["a", "b", "c", "d", "e", "f"]}, "keep_pours": True}
            self.assertEqual(corpus.pours_text(many), "9 (a, b, c, d, and 2 more), kept")

    def test_commands(self):
        with tempfile.TemporaryDirectory() as d:
            write_board(d, "b", PRO)
            out = io.StringIO()
            with contextlib.redirect_stdout(out):
                self.assertEqual(corpus.main(["manifest", d, "--synthetic", "--source", "made up", "--keep-pours", "b"]), 0)
                self.assertEqual(corpus.main(["manifest", d]), 0)      # run again: nothing set is lost
                self.assertEqual(corpus.main(["show", d]), 0)
            m = corpus.load(d)
            self.assertEqual((m["synthetic"], m["source"], m["boards"][0]["keep_pours"]), (True, "made up", True))
            self.assertEqual(out.getvalue().count("| b (synthetic) |"), 3)
            err = io.StringIO()
            with contextlib.redirect_stderr(err), contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(corpus.main(["manifest", d, "--keep-pours", "nope"]), 1)
                self.assertEqual(corpus.main(["show", os.path.join(d, "empty")]), 1)
            self.assertIn("names no board", err.getvalue())


class Regression(unittest.TestCase):
    BASE = {"a": {"routed": 10, "kicad": 9, "expansions": 1000, "seconds": 10.0},
            "b": {"routed": 5, "expansions": 0, "seconds": 0.0},  # no KiCad, work or time baseline yet
            "gone": {"routed": 1, "kicad": 1, "expansions": 1, "seconds": 1.0}}

    def ok(self, board, routed, expansions=1000, seconds=10.0, stopped=False, kicad=None):
        return {**drc_pair(), "board": board, "new_violations": [], "route_seconds": seconds,
                "score": {"routed": routed - 1 if kicad is None else kicad},
                "router": {"connections_routed": routed, "expansions": expansions, "seconds": seconds - 1,
                           "stopped_early": stopped}}

    def test_passes_at_or_inside_the_baselines(self):
        base = {k: v for k, v in self.BASE.items() if k != "gone"}
        rows = [self.ok("a", 10, expansions=1050, seconds=19.9), self.ok("b", 7, expansions=10 ** 9, seconds=999),
                self.ok("c", 0)]
        self.assertEqual(ci_regression.check(rows, base), [])

    def test_each_measure_turns_the_gate_red(self):
        base = {"a": self.BASE["a"]}
        cases = {
            "routed": (self.ok("a", 9, kicad=9), "a: routed 9, floor is 10"),
            "expansions": (self.ok("a", 10, expansions=1051), "a: 1051 A* expansions, 5.1% over the baseline 1000"),
            "wall time": (self.ok("a", 10, seconds=20.1), "a: 20.1 s, over the wall-time guard of 20.0 s"),
            "stopped early": (self.ok("a", 10, stopped=True), "a: stopped early"),
            "timed out": (dict(self.ok("a", 10), timed_out=True), "a: the router hit the harness's time cap"),
            "KiCad count": (self.ok("a", 10, kicad=8), "a: KiCad counts 8 routed, floor is 9"),
            "KiCad score missing": ({k: v for k, v in self.ok("a", 10).items() if k != "score"}, "a: KiCad counts None"),
            "new DRC": (dict(self.ok("a", 10), **drc_pair(["x"])), "a: 1 new DRC violations"),
            "class width": (dict(self.ok("a", 10), class_width_issues=["P: widest 0.2"]), "a: net class widths ignored"),
            "error": ({"board": "a", "error": "router exited with 1"}, "a: router exited with 1"),
            "no expansions": ({**drc_pair(), "board": "a", "new_violations": [], "score": {"routed": 9},
                               "router": {"connections_routed": 10}},
                              "a: the router reported no expansions"),
        }
        for what, (row, msg) in cases.items():
            with self.subTest(what):
                msgs = ci_regression.check([row], base)
                self.assertEqual(len(msgs), 1, msgs)
                self.assertTrue(msgs[0].startswith(msg), msgs)

    def test_missing_boards_and_unbaselined_ones(self):
        msgs = ci_regression.check([self.ok("c", 0, stopped=True)], self.BASE)
        self.assertIn("gone: missing from the results", msgs)
        self.assertIn("a: missing from the results", msgs)
        self.assertIn("c: stopped early (time limit or cancel), so its work can't be compared", msgs)

    def test_wall_time_is_the_whole_process(self):
        # The process took 30 s though routing itself reports 1 s: parsing or writing slowed.
        row = {**drc_pair(), "board": "a", "new_violations": [], "route_seconds": 30.0, "score": {"routed": 9},
               "router": {"connections_routed": 10, "expansions": 1000, "seconds": 1.0}}
        msgs = ci_regression.check([row], {"a": self.BASE["a"]})
        self.assertEqual(msgs, ["a: 30.0 s, over the wall-time guard of 20.0 s (baseline 10.0 s)"])
        del row["route_seconds"]  # older results: the router's own time
        self.assertEqual(ci_regression.check([row], {"a": self.BASE["a"]}), [])

    def test_suggestions(self):
        rows = [self.ok("a", 11, expansions=900, seconds=8.0), self.ok("b", 5, expansions=0),
                self.ok("c", 3), {"board": "a", "error": "x"}]
        lines = ci_regression.suggestions(rows, self.BASE)
        self.assertEqual(lines, ['    "a": {"routed": 11, "kicad": 10, "expansions": 900, "seconds": 8.0},',
                                 '    "b": {"routed": 5, "kicad": 4, "expansions": 0, "seconds": 10.0},'])  # a first KiCad floor
        self.assertEqual(ci_regression.suggestions([self.ok("a", 10, kicad=9)], self.BASE), [])
        self.assertEqual(len(ci_regression.suggestions([self.ok("a", 10, kicad=10)], self.BASE)), 1)

    def test_the_shipped_baselines_are_complete(self):
        boards = [(b, v) for s in ci_regression.BASELINE_SETS.values() for b, v in s.items()]
        self.assertIn("kit-dev-coldfire-xilinx_5213", ci_regression.PLANNER_BASELINES)
        for board, base in boards:
            self.assertGreater(base["routed"], 0, board)
            self.assertGreater(base["kicad"], 0, board)
            self.assertGreater(base["expansions"], 0, board)
            self.assertGreater(base["seconds"], 0, board)

    def test_main(self):
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, "r.json")
            with open(path, "w") as f:
                json.dump([self.ok(b, v["routed"], v["expansions"], v["seconds"], kicad=v["kicad"])
                           for b, v in ci_regression.BASELINES.items()], f)
            self.assertEqual(ci_regression.main(["x", path]), 0)
            with open(path, "w") as f:
                json.dump([self.ok(b, v["routed"] + 1, v["expansions"], v["seconds"], kicad=v["kicad"] + 1)
                           for b, v in ci_regression.BASELINES.items()], f)
            self.assertEqual(ci_regression.main(["x", path]), 0)  # an improvement passes (and prints new lines)
            with open(path, "w") as f:
                json.dump([], f)
            self.assertEqual(ci_regression.main(["x", path]), 1)
            self.assertEqual(ci_regression.main(["x"]), 64)

    def test_coldfire_planner_floors_after_pad_deduplication(self):
        board = "kit-dev-coldfire-xilinx_5213"
        baseline = ci_regression.PLANNER_BASELINES[board]
        floor = baseline["routed"]
        self.assertEqual(baseline["kicad"], floor)

        def check(router, kicad):
            row = self.ok(board, router, expansions=baseline["expansions"], kicad=kicad)
            return ci_regression.check([row], {board: baseline})

        self.assertEqual(check(floor, floor), [])
        self.assertEqual(check(floor - 1, floor), [f"{board}: routed {floor - 1}, floor is {floor}"])
        self.assertEqual(check(floor, floor - 1), [f"{board}: KiCad counts {floor - 1} routed, floor is {floor}"])

    def test_main_with_the_planner_baselines(self):
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, "r.json")
            rows = [self.ok(b, v["routed"], v["expansions"], v["seconds"], kicad=v["kicad"])
                    for b, v in ci_regression.PLANNER_BASELINES.items()]
            with open(path, "w") as f:
                json.dump(rows, f)
            self.assertEqual(ci_regression.main(["x", "--baselines", "escape-planner", path]), 0)
            # Against the default set the same rows miss every default board.
            self.assertEqual(ci_regression.main(["x", path]), 1)
            rows[0]["router"]["connections_routed"] -= 1
            with open(path, "w") as f:
                json.dump(rows, f)
            self.assertEqual(ci_regression.main(["x", "--baselines", "escape-planner", path]), 1)
            self.assertEqual(ci_regression.main(["x", "--baselines", "nope", path]), 64)
            self.assertEqual(ci_regression.main(["x", "--baselines"]), 64)

    RECORD = {"settings": "hyperroute with all threads and no time limit; pours stripped",
              "routers": {"hyperroute": [
                  {"board": "a", "routed": 9, "measure": "kicad", "expansions": 1000, "new_violations": 0},
                  {"board": "gone", "routed": 1, "measure": "kicad", "expansions": 1, "new_violations": 0}],
                  "other": [{"board": "a", "routed": 3, "measure": "kicad", "new_violations": 0}]}}

    def test_record_problems(self):
        base = {k: self.BASE[k] for k in ("a", "gone")}
        self.assertEqual(ci_regression.record_problems(self.RECORD, base), [])
        rec = json.loads(json.dumps(self.RECORD))
        a = rec["routers"]["hyperroute"][0]
        a["routed"] = 8
        self.assertEqual(ci_regression.record_problems(rec, base),
                         ["a: the record has KiCad counting 8 routed, the baseline 9"])
        a["routed"], a["measure"] = 9, "router"  # the router's own count is not KiCad's
        self.assertEqual(ci_regression.record_problems(rec, base),
                         ["a: the record has KiCad counting None routed, the baseline 9"])
        a["measure"], a["expansions"] = "kicad", 1001
        self.assertEqual(ci_regression.record_problems(rec, base), ["a: the record has 1001 expansions, the baseline 1000"])
        del a["expansions"]
        self.assertEqual(ci_regression.record_problems(rec, base), ["a: the record has None expansions, the baseline 1000"])
        a["expansions"] = 1000
        for bad in ({"new_violations": 2}, {"timed_out": True}, {"error": "timeout"}):
            with self.subTest(bad):
                rec2 = json.loads(json.dumps(rec))
                rec2["routers"]["hyperroute"][0].update(bad)
                self.assertEqual(ci_regression.record_problems(rec2, base),
                                 ["a: the record's run did not pass (new violations, a cap or an error)"])
        del rec["routers"]["hyperroute"][1]
        self.assertEqual(ci_regression.record_problems(rec, base), ["gone: not in the record"])
        self.assertEqual(ci_regression.record_problems({}, {"a": self.BASE["a"]}), ["a: not in the record"])
        # Plan item 88: a record that holds the router's own count is held to the `routed` of the
        # baseline, which is of that count. RECORD above holds none, as every older record.
        rec = json.loads(json.dumps(self.RECORD))
        a = rec["routers"]["hyperroute"][0]
        a["router_routed"] = 10
        self.assertEqual(ci_regression.record_problems(rec, base), [])
        for own in (9, 11, 0):
            a["router_routed"] = own
            self.assertEqual(ci_regression.record_problems(rec, base),
                             ["a: the record has the router counting %d routed, the baseline 10" % own])
        # Another column of the same record is another router.
        self.assertEqual(ci_regression.record_problems(self.RECORD, {"a": self.BASE["a"]}, column="other"),
                         ["a: the record has KiCad counting 3 routed, the baseline 9",
                          "a: the record has None expansions, the baseline 1000"])

    def test_own_rows(self):
        ours, theirs = dict(self.ok("a", 10), label="hyperroute"), dict(self.ok("a", 2), label="freerouting")
        self.assertEqual(ci_regression.own_rows([ours, theirs]), [ours])
        self.assertEqual(ci_regression.own_rows([theirs, ours], label="freerouting"), [theirs])
        self.assertEqual(ci_regression.own_rows([dict(ours, label="hr-build")]), [dict(ours, label="hr-build")])
        self.assertEqual(ci_regression.own_rows([self.ok("a", 10)]), [self.ok("a", 10)])  # older results: no label
        self.assertEqual(ci_regression.own_rows([]), [])
        with tempfile.TemporaryDirectory() as d:  # a comparison run passes on our rows alone
            path = os.path.join(d, "r.json")
            rows = [dict(self.ok(b, v["routed"], v["expansions"], v["seconds"], kicad=v["kicad"]), label="hyperroute")
                    for b, v in ci_regression.BASELINES.items()]
            with open(path, "w") as f:
                json.dump(rows + [dict(self.ok(b, 0), label="other") for b in ci_regression.BASELINES], f)
            self.assertEqual(ci_regression.main(["x", path]), 0)

    def test_default_settings(self):
        self.assertTrue(ci_regression.default_settings(self.RECORD))
        self.assertFalse(ci_regression.default_settings(self.RECORD, column="other"))  # no expansions
        self.assertFalse(ci_regression.default_settings(dict(self.RECORD, settings="hyperroute --escape-planner")))
        self.assertFalse(ci_regression.default_settings(dict(self.RECORD, settings="hyperroute --no-escape-planner")))
        self.assertFalse(ci_regression.default_settings(dict(self.RECORD, settings="hyperroute --no-wide-batch")))
        self.assertFalse(ci_regression.default_settings(dict(self.RECORD, settings="hyperroute --no-pass-rollback")))
        # --large-pages changes no route and is how the PC's records are taken: such a record
        # is still the default routing, alone or beside the words a record usually carries; any
        # other option beside it still disqualifies the record.
        self.assertTrue(ci_regression.default_settings(dict(self.RECORD, settings="--large-pages")))
        self.assertTrue(ci_regression.default_settings(
            dict(self.RECORD, settings="all threads (32), 1200 s cap, pours stripped, --large-pages")))
        self.assertFalse(ci_regression.default_settings(
            dict(self.RECORD, settings="pours stripped, --large-pages, --escape-planner")))
        self.assertFalse(ci_regression.default_settings(dict(self.RECORD, settings="--large-pages --time-limit-s 60")))
        # Plan item 13: --speculate N changes no route and no count of work, whatever N.
        self.assertTrue(ci_regression.default_settings(dict(self.RECORD, settings="--speculate 4")))
        self.assertTrue(ci_regression.default_settings(
            dict(self.RECORD, settings="all threads (32), --large-pages, --speculate 8")))
        self.assertFalse(ci_regression.default_settings(dict(self.RECORD, settings="--speculate 4, --escape-planner")))
        self.assertFalse(ci_regression.default_settings({"settings": "", "routers": {}}))
        self.assertFalse(ci_regression.default_settings({}))

    def test_the_full_set_is_the_8_demos(self):
        full = ci_regression.FULL_BASELINES
        self.assertIs(ci_regression.BASELINE_SETS["full"], full)
        self.assertEqual(sorted(full), sorted(d.split("/")[1] for d in bench.DEMOS))
        self.assertEqual(len(full), 8)
        for board, base in full.items():
            # The router counts airwires and KiCad counts connections, so neither bounds the other:
            # only that both floors are there.
            self.assertEqual(sorted(base), ["expansions", "kicad", "routed", "seconds"], board)

    def test_the_full_set_agrees_with_the_default_set(self):
        # The five demos the per-pull-request gate also routes, at the same settings: one router,
        # one result. The seconds may differ: they were set on different days.
        shared = [b for b in ci_regression.FULL_BASELINES if b in ci_regression.BASELINES]
        self.assertEqual(len(shared), 5)
        for board in shared:
            for key in ("routed", "kicad", "expansions"):
                self.assertEqual(ci_regression.FULL_BASELINES[board][key], ci_regression.BASELINES[board][key],
                                 "%s %s: update FULL_BASELINES and BASELINES together" % (board, key))

    def test_the_full_set_agrees_with_the_newest_benchmark_record(self):
        history = os.path.join(HERE, "..", "..", "bench", "history")
        name, newest = ci_regression.baseline_record(history, ci_regression.FULL_BASELINES)
        self.assertIsNotNone(newest, "no benchmark record of the 8 demos at default settings")
        # Plan decision 29: once the PC series holds such a record, it is the one followed.
        self.assertTrue(name.startswith("pc/"), name)
        self.assertEqual(ci_regression.record_problems(newest, ci_regression.FULL_BASELINES), [],
                         "FULL_BASELINES in tools/ci_regression.py and %s disagree: a change of output "
                         "updates the baselines from its own benchmark run" % name)

    def test_main_with_the_full_baselines(self):
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, "r.json")
            rows = [self.ok(b, v["routed"], v["expansions"], v["seconds"], kicad=v["kicad"])
                    for b, v in ci_regression.FULL_BASELINES.items()]
            with open(path, "w") as f:
                json.dump(rows, f)
            out = io.StringIO()
            with contextlib.redirect_stdout(out):
                self.assertEqual(ci_regression.main(["x", "--baselines", "full", path]), 0)
            self.assertNotIn("FAIL", out.getvalue())
            self.assertNotIn("Baselines from this run", out.getvalue())  # nothing moved: nothing to paste
            video = [r for r in rows if r["board"] == "video"][0]
            video["score"]["routed"] -= 1  # copper lost on the way to KiCad, on a board only this set holds
            with open(path, "w") as f:
                json.dump(rows, f)
            out = io.StringIO()
            with contextlib.redirect_stdout(out):
                self.assertEqual(ci_regression.main(["x", "--baselines", "full", path]), 1)
            self.assertIn("FAIL: video: KiCad counts %d routed, floor is %d"
                          % (ci_regression.FULL_BASELINES["video"]["kicad"] - 1, ci_regression.FULL_BASELINES["video"]["kicad"]),
                          out.getvalue())
            # The default set does not hold video, so the same rows pass nothing there but the five shared boards.
            self.assertEqual(ci_regression.main(["x", path]), 1)


class FakeRouter:
    """Stands in for run_tree + hyperroute: writes a session and report per call."""

    def __init__(self, sessions=None, reports=None, codes=None, write=True):
        self.sessions = sessions or {}   # threads -> session text
        self.reports = reports or {}     # threads -> extra report fields
        self.codes = codes or {}         # call index -> exit code (None = timeout)
        self.write = write
        self.calls = []

    def __call__(self, cmd, timeout):
        n = len(self.calls)
        self.calls.append(cmd)
        code = self.codes.get(n, 2)
        threads = int(cmd[cmd.index("--threads") + 1])
        if self.write and code in (0, 2):
            with open(cmd[cmd.index("--output") + 1], "w") as f:
                f.write(self.sessions.get(threads, "(session x)"))
            rep = {"connections_routed": 5, "expansions": 123, "searches": 7, "stopped_early": False}
            rep.update(self.reports.get(threads, {}))
            with open(cmd[cmd.index("--report") + 1], "w") as f:
                json.dump(rep, f)
        return code, "", "boom" if code not in (0, 2) else ""


class Determinism(unittest.TestCase):
    def run_check(self, fake, threads=4):
        with tempfile.TemporaryDirectory() as d:
            return determinism.check("hr", ["/x/board.dsn"], threads, ["--grid-um", "50"], runner=fake, workdir=d)

    def test_identical_runs_pass(self):
        fake = FakeRouter()
        rows, fails = self.run_check(fake)
        self.assertEqual(fails, [])
        self.assertEqual(len(fake.calls), 3)
        self.assertEqual([c[c.index("--threads") + 1] for c in fake.calls], ["4", "4", "1"])
        self.assertTrue(all(c[-2:] == ["--grid-um", "50"] for c in fake.calls))
        outs = [c[c.index("--output") + 1] for c in fake.calls]
        self.assertEqual({os.path.basename(o) for o in outs}, {"board.ses"})  # the header names the file
        self.assertEqual(len(set(outs)), 3)
        self.assertEqual(rows[0]["board"], "board")
        self.assertTrue(rows[0]["ok"])
        self.assertEqual(rows[0]["expansions"], 123)

    def test_a_different_session_fails(self):
        rows, fails = self.run_check(FakeRouter(sessions={1: "(session y)"}))
        self.assertEqual(fails, ["board: session differs between 4t-a and 1t"])
        self.assertFalse(rows[0]["ok"])

    def test_different_work_fails(self):
        _, fails = self.run_check(FakeRouter(reports={1: {"expansions": 124}}))
        self.assertEqual(fails, ["board: expansions differs between 4t-a (123) and 1t (124)"])

    def test_reports_must_carry_the_work(self):
        _, fails = self.run_check(FakeRouter(reports={4: {"searches": None}, 1: {"searches": None}}))
        self.assertEqual(len(fails), 3)
        self.assertTrue(all("report searches is None, not a count" in f for f in fails), fails)
        _, fails = self.run_check(FakeRouter(reports={1: {"expansions": -1}}))
        self.assertEqual(fails, ["board (1t): report expansions is -1, not a count"])
        _, fails = self.run_check(FakeRouter(reports={1: {"expansions": True}}))
        self.assertEqual(fails, ["board (1t): report expansions is True, not a count"])
        _, fails = self.run_check(FakeRouter(reports={1: {"stopped_early": None}}))
        self.assertEqual(fails, ["board (1t): report stopped_early is None, not true or false"])
        self.assertEqual(determinism.report_problems({"connections_routed": 1, "expansions": 2, "searches": 3,
                                                      "stopped_early": False}), [])

    def test_project_rules_per_board(self):
        fake = FakeRouter()
        with tempfile.TemporaryDirectory() as d:
            determinism.check("hr", ["/x/a.dsn", "/x/b.dsn"], 2, ["--via-cost", "3"], runner=fake, workdir=d,
                              rules=lambda dsn: ["--edge-clearance-um", "1" if dsn.endswith("a.dsn") else "2"])
        args = [c[c.index("--threads") + 2:] for c in fake.calls]
        self.assertEqual(args[0], ["--edge-clearance-um", "1", "--via-cost", "3"])
        self.assertEqual(args[3], ["--edge-clearance-um", "2", "--via-cost", "3"])

    def test_errors_and_early_stops_fail(self):
        _, fails = self.run_check(FakeRouter(codes={0: 1, 1: None}))
        self.assertTrue(fails[0].startswith("board (4t-a): router exited with 1: boom"), fails)
        self.assertEqual(fails[1], "board (4t-b): timeout")
        _, fails = self.run_check(FakeRouter(reports={4: {"stopped_early": True}}))
        self.assertEqual(len(fails), 2)
        self.assertTrue(all("stopped early" in f for f in fails))
        _, fails = self.run_check(FakeRouter(write=False))
        self.assertTrue(all("no usable output" in f for f in fails))

    def test_main(self):
        with tempfile.TemporaryDirectory() as d:
            out = os.path.join(d, "det.json")
            self.assertEqual(determinism.main(["--router", "hr", "--threads", "3", "--json", out, "/x/b.dsn"],
                                              runner=FakeRouter()), 0)
            with open(out) as f:
                self.assertEqual(json.load(f)["failures"], [])
            self.assertEqual(determinism.main(["--router", "hr", "/x/b.dsn", "--", "--via-cost", "3"],
                                              runner=FakeRouter(sessions={1: "other"})), 1)
            for bad in (["--time-limit-s", "5"], ["--threads", "4"], ["--output=x.ses"], ["--report", "r"],
                        ["--input", "y.dsn"], ["--cancel-file", "c"]):
                with self.assertRaises(SystemExit):
                    determinism.main(["--router", "hr", "/x/b.dsn", "--"] + bad, runner=FakeRouter())
            # --project-rules: no project next to the DSN means no extra options.
            fake = FakeRouter()
            self.assertEqual(determinism.main(["--router", "hr", "--project-rules", "/x/b.dsn"], runner=fake), 0)
            self.assertEqual(fake.calls[0][fake.calls[0].index("--threads") + 2:], [])


class DeclarationOrder(unittest.TestCase):
    components = ('(component "chip (net A)" (place "U 1" 2 3 front 0) (place U2 4 5 back 90))',
                  '(component R (place R1 9 7 front 0))', '(component C (place C1 0 3 front 0))')
    nets = ('(net "N (1)" (pins "U 1"-"A (1)" C1-1))',
            '(net B (pins U2-"A (1)" R1-1))', '(net C (pins R1-2 C1-2))')

    def board(self, nets=(0, 1, 2), components=(0, 1, 2)):
        # Expected bytes are independent of the tokenizer. Include CRLF, quoted pins,
        # repeated pads, a nested net, and fixed lists between movable declarations.
        return ('(pcb "µ test" (parser (string_quote "))\r\n'
                '(placement {} (unit um) {}\r\n  {})'
                '(library (image "chip (net A)" (pin P "A (1)" 0 0) (pin P "A (1)" 1 2)))'
                '(network {} (class all B C (rule (width 10))) {}  {})'
                '(wiring (wire (path F.Cu 10 1 2 3 4) (net B))))\r\n').format(
                    *(self.components[i] for i in components), *(self.nets[i] for i in nets)).encode()

    def test_exact_permutations(self):
        with tempfile.TemporaryDirectory() as tmp:
            board = Path(tmp) / "test.dsn"
            board.write_bytes(self.board())
            expected = [self.board((1, 2, 0), (2, 1, 0)), self.board((1, 0, 2), (1, 0, 2))]
            for name in ("a", "b"):
                out = Path(tmp) / name
                args = ["--permutations", "2", "--emit-only", "--out-dir", str(out), str(board)]
                self.assertEqual(determinism.main(args, runner=self.fail), 0)
                row, = json.loads((out / "results.json").read_text())["rows"]
                self.assertNotIn("ranges", row)
                self.assertEqual(len(row["runs"]), 2)
                for i, data in enumerate(expected):
                    self.assertEqual((out / "test" / str(i) / board.name).read_bytes(), data)
                    self.assertEqual(row["runs"][i], {"seed": i, "dsn_sha256": hashlib.sha256(data).hexdigest()})
            self.assertEqual(board.read_bytes(), self.board())

    def test_ranges_for_each_board(self):
        with tempfile.TemporaryDirectory() as tmp, mock.patch.object(
                determinism, "project_rules", side_effect=lambda path: ["--grid-um", Path(path).stem]) as rules:
            paths = [Path(tmp) / f"{n}.dsn" for n in (25, 50)]
            for path in paths:
                path.write_bytes(self.board())
            out = Path(tmp) / "run"
            fake = FakeRouter()
            samples = [(0, 5, 1.125), (9, 0, 4.25), (3, 2, 0), (1, 2, 3), (1, 2, 3), (1, 2, 3)]

            def run(cmd, timeout):
                routed, vias, length = samples[len(fake.calls)]
                fake.reports[3] = {"connections_routed": routed, "copper_audit": {"vias": vias, "track_mm": length}}
                return fake(cmd, timeout)

            args = ["--router", "hr", "--threads", "3", "--permutations", "3", "--seed", "1",
                    "--out-dir", str(out), "--project-rules", *map(str, paths), "--", "--via-cost", "4"]
            self.assertEqual(determinism.main(args, runner=run), 0)
            self.assertEqual(rules.call_args_list, [mock.call(str(path)) for path in paths])
            a, b = json.loads((out / "results.json").read_text())["rows"]
            self.assertEqual(a["ranges"], {"connections_routed": [0, 9], "vias": [0, 5], "track_mm": [0, 4.25]})
            self.assertEqual(b["ranges"], {"connections_routed": [1, 1], "vias": [2, 2], "track_mm": [3, 3]})
            self.assertEqual([r["seed"] for r in a["runs"]], [1, 2, 3])
            self.assertEqual([tuple(r[k] for k in ("connections_routed", "vias", "track_mm"))
                              for row in (a, b) for r in row["runs"]], samples)
            self.assertEqual(len(fake.calls), 6)
            for i, cmd in enumerate(fake.calls):
                self.assertEqual(cmd[-4:], ["--grid-um", paths[i // 3].stem, "--via-cost", "4"])
                dsn = Path(cmd[cmd.index("--input") + 1])
                self.assertEqual(dsn, out / paths[i // 3].stem / str(1 + i % 3) / paths[i // 3].name)
            self.assertEqual((out / "25/1/25.dsn").read_bytes(), self.board((1, 0, 2), (1, 0, 2)))

    def test_incomplete_sweep_has_no_ranges(self):
        with tempfile.TemporaryDirectory() as tmp:
            board = Path(tmp) / "test.dsn"
            board.write_bytes(self.board())
            out = Path(tmp) / "run"
            fake = FakeRouter(codes={1: None}, reports={2: {"copper_audit": {"vias": 0, "track_mm": 0}}})
            args = ["--router", "hr", "--threads", "2", "--permutations", "2", "--out-dir", str(out), str(board)]
            self.assertEqual(determinism.main(args, runner=fake), 1)
            result = json.loads((out / "results.json").read_text())
            self.assertEqual(result["failures"], ["test seed 1: timeout"])
            self.assertNotIn("ranges", result["rows"][0])
            with contextlib.redirect_stderr(io.StringIO()):
                for bad in (args, args + [str(board)], args + ["--json", str(board)],
                            ["--seed", "1", "--router", "hr", str(board)],
                            ["--emit-only", "--permutations", "0", str(board)], ["--permutations", "1", str(board)]):
                    with self.assertRaises(SystemExit):
                        determinism.main(bad, runner=self.fail)

    def test_bad_inputs_and_bad_reports(self):
        for bad in ("", "(pcb", ")", "()", "((pcb x))", "(pcb x) x", '(pcb "x)', "(pcb x (parser (string_quote ')))",
                    "(pcb (network) (network))"):
            with self.subTest(bad=bad), self.assertRaises(ValueError):
                determinism.declaration_spans(bad)
        report = {"connections_routed": 4, "expansions": 9, "searches": 1, "stopped_early": False}
        for bad in (None, {}, report, dict(report, stopped_early=True),
                    *(dict(report, copper_audit={"vias": v, "track_mm": t})
                      for v, t in [(True, 0), (-1, 0), (0, False), (0, -1), (0, None), (0, math.inf), (0, math.nan)])):
            with self.subTest(bad=bad), self.assertRaises(ValueError):
                determinism.variance_metrics({"report": bad, "sha256": "unused"})


class FakeGit:
    """Stands in for git/cargo: records commands, answers ls-remote and rev-parse."""

    def __init__(self, tags):
        self.tags, self.calls = tags, []

    def __call__(self, cmd, cwd=None):
        self.calls.append((cmd, cwd))
        if cmd[:2] == ["git", "ls-remote"]:
            return "".join(f"abc\trefs/tags/{t}\n" for t in self.tags)
        if cmd[:2] == ["git", "clone"]:
            os.makedirs(os.path.join(cmd[-1], ".git"))
        if "rev-parse" in cmd:
            return "1234abc\n"
        if "describe" in cmd:
            return self.describe
        return ""

    describe = "v0.1.14-12-g1234abc\n"


class OtherRouters(unittest.TestCase):
    def test_latest_release(self):
        self.assertEqual(orr.latest_release(["v1.9.0", "v2.10.1", "v2.9.9", "v3.0.0-rc1", "nightly"]), "v2.10.1")
        self.assertEqual(orr.latest_release(["0.2.0", "0.10.0"]), "0.10.0")
        self.assertIsNone(orr.latest_release(["snapshot", "v1.0-beta"]))
        self.assertIsNone(orr.latest_release([]))

    def test_paths_with_spaces_are_quoted(self):
        with tempfile.TemporaryDirectory() as base:
            d = os.path.join(base, "my routers")
            e = orr.update_one("krt", dict(orr.ROUTERS["krt"], python_deps=[]), d, runner=FakeGit([]))
            argv = kr.split_command(e["template"])
            self.assertEqual(argv[0], sys.executable)
            self.assertEqual(argv[1], os.path.join(d, "krt") + "/py_router/autoroute.py")
            self.assertEqual(argv[2:], ["{pcb}", "{pcb_out}"])

    def test_source_router_at_branch_tip_by_default(self):
        with tempfile.TemporaryDirectory() as d:
            git = FakeGit(["v0.1.13", "v0.1.14"])
            e = orr.update_one("fastroute", orr.ROUTERS["fastroute"], d, runner=git)
            self.assertEqual(e["version"], "tip v0.1.14-12-g1234abc")
            self.assertTrue(any(c[-1] == "origin/HEAD" for c, _ in git.calls))

    def test_source_router_at_latest_release(self):
        with tempfile.TemporaryDirectory() as d:
            git = FakeGit(["v0.1.13", "v0.1.14"])
            e = orr.update_one("fastroute", orr.ROUTERS["fastroute"], d, runner=git, releases=True)
            path = os.path.join(d, "fastroute")
            self.assertEqual(e["version"], "0.1.14")
            self.assertEqual(e["commit"], "1234abc")
            self.assertEqual(e["template"], path + "/target/release/fastroute -de {dsn} -do {ses} --max-time={time_limit}")
            cmds = [c for c, _ in git.calls]
            self.assertIn(["git", "-C", path, "checkout", "--quiet", "--force", "--detach", "v0.1.14"], cmds)
            self.assertIn((["cargo", "build", "--release", "-p", "fastroute"], path), git.calls)
            git.calls.clear()  # second update: no clone, just fetch and check out again
            orr.update_one("fastroute", orr.ROUTERS["fastroute"], d, runner=git, releases=True)
            self.assertFalse(any(c[:2] == ["git", "clone"] for c, _ in git.calls))
            self.assertTrue(any("fetch" in c for c, _ in git.calls))

    def test_tracemaker_is_configured_then_built_and_routes_the_board_file(self):
        with tempfile.TemporaryDirectory(prefix="router test ") as d:
            git = FakeGit(["v0.12.1"])
            e = orr.update_one("tracemaker", orr.ROUTERS["tracemaker"], d, runner=git)
            path = os.path.join(d, "tracemaker")
            self.assertEqual(e["version"], "tip v0.1.14-12-g1234abc")
            self.assertEqual(e["licence"], "GPL-3.0")
            # Two build steps, in order, both in the checkout: configure, then build the program.
            builds = [(c, cwd) for c, cwd in git.calls if c[0] == "cmake"]
            self.assertEqual(len(builds), 2)
            self.assertEqual(builds[0][0][:3], ["cmake", "--preset", orr.TRACEMAKER_PRESET])
            self.assertIn("-DTM_BUILD_TESTS=OFF", builds[0][0])
            self.assertIn("-DTM_WERROR=OFF", builds[0][0])
            self.assertEqual(builds[1][0], ["cmake", "--build", "build/kr", "--target", "tracemaker"])
            self.assertTrue(all(cwd == path for _, cwd in builds))
            argv = kr.split_command(e["template"])
            self.assertEqual(argv[0], path + "/build/kr/src/app/tracemaker")
            self.assertEqual(argv[1:], ["route", "{pcb}", "-o", "{pcb_out}", "--time-total", "{time_limit}"])
            self.assertEqual(kr.router_kind(e["template"]), "template-pcb")
            manifest = os.path.join(d, "routers.json")
            with open(manifest, "w") as f:
                json.dump({"routers": [e]}, f)
            (label, spec, _), = orr.load_manifest(manifest, 1200)
            self.assertEqual(label, "tracemaker")
            self.assertTrue(spec.endswith("--time-total 1200"))

    def test_tracemaker_failed_step_leaves_no_runnable_manifest_entry(self):
        for failed_step in ("--preset", "--build"):
            with self.subTest(step=failed_step), tempfile.TemporaryDirectory() as d:
                git = FakeGit([])

                def runner(cmd, cwd=None):
                    result = git(cmd, cwd)
                    if cmd[:2] == ["cmake", failed_step]:
                        raise RuntimeError("step failed")
                    return result

                path, manifest = orr.update(d, {"tracemaker"}, runner=runner)
                self.assertEqual(manifest["failed"], {"tracemaker": "step failed"})
                self.assertEqual(orr.load_manifest(path, 1200), [])
                self.assertEqual(git.calls[-1][0][:2], ["cmake", failed_step])

    def test_a_single_build_command_is_still_one_step(self):
        with tempfile.TemporaryDirectory() as d:
            git = FakeGit([])
            orr.update_one("autoroute", orr.ROUTERS["autoroute"], d, runner=git)
            self.assertEqual([c for c, _ in git.calls if c[0] == "cargo"],
                             [["cargo", "build", "--release", "-p", "autoroute-cli"]])

    def test_source_router_without_releases_uses_the_tip(self):
        with tempfile.TemporaryDirectory() as d:
            git = FakeGit([])
            git.describe = "1234abc\n"  # no tags at all: describe --always gives the commit
            e = orr.update_one("autoroute", orr.ROUTERS["autoroute"], d, runner=git, releases=True)
            self.assertEqual(e["version"], "tip (1234abc)")
            self.assertTrue(any(c[-1] == "origin/HEAD" for c, _ in git.calls))
            self.assertTrue(any("set-head" in c for c, _ in git.calls))

    def test_jar_router(self):
        with tempfile.TemporaryDirectory() as d:
            fetched = []

            def fetch(url, dest):
                fetched.append(url)
                open(dest, "w").close()

            old = os.environ.get("KR_JAVA")
            os.environ["KR_JAVA"] = "/jdk/bin/java"
            try:
                e = orr.update_one("freerouting", orr.ROUTERS["freerouting"], d, runner=FakeGit(["v2.4.1", "v2.5.0"]),
                                   fetch=fetch)
                orr.update_one("freerouting", orr.ROUTERS["freerouting"], d, runner=FakeGit(["v2.5.0"]), fetch=fetch)
            finally:
                if old is None:
                    os.environ.pop("KR_JAVA")
                else:
                    os.environ["KR_JAVA"] = old
            self.assertEqual(fetched, ["https://github.com/freerouting/freerouting/releases/download/v2.5.0/freerouting-2.5.0.jar"])
            self.assertEqual(e["version"], "2.5.0")
            self.assertTrue(e["template"].startswith("/jdk/bin/java -jar " + os.path.join(d, "freerouting-2.5.0.jar")))
            with self.assertRaises(RuntimeError):
                orr.update_one("freerouting", orr.ROUTERS["freerouting"], d, runner=FakeGit([]), fetch=fetch)

    def test_missing_python_deps_stop_the_build(self):
        spec = dict(orr.ROUTERS["krt"], python_deps=["json", "no_such_module_xyz"])
        with tempfile.TemporaryDirectory() as d:
            git = FakeGit([])
            with self.assertRaises(RuntimeError) as cm:
                orr.update_one("krt", spec, d, runner=git)
            self.assertIn("no_such_module_xyz", str(cm.exception))
            self.assertFalse(any(c == spec["build"] for c, _ in git.calls))

    def test_pcb_routing_bridge_and_engine_are_both_in_the_checkout(self):
        # The template names the checkout twice (the bridge script and the engine): both must
        # become one quoted argument each, also under a folder with a space in its name.
        with tempfile.TemporaryDirectory() as base:
            d = os.path.join(base, "my routers")
            git = FakeGit([])
            e = orr.update_one("pcb-routing", dict(orr.ROUTERS["pcb-routing"], python_deps=[]), d, runner=git)
            path = os.path.join(d, "pcb-routing")
            self.assertEqual(kr.split_command(e["template"]),
                             [sys.executable, path + "/tools/kicad_route.py", "{pcb}", "-o", "{pcb_out}",
                              "--engine", path + "/target/release/pcb-routing"])
            self.assertNotIn("{dir}", e["template"])
            self.assertIn((["cargo", "build", "--release"], path), git.calls)
            self.assertEqual(e["source"], "https://github.com/9thAxis/pcb-routing")
            self.assertEqual(e["licence"], "MIT OR Apache-2.0")
            self.assertEqual(e["version"], "tip v0.1.14-12-g1234abc")
            self.assertEqual(kr.router_kind(e["template"]), "template-pcb")

    def test_pcb_routing_is_a_known_router(self):
        self.assertIn("pcb-routing", orr.ROUTERS)
        self.assertEqual(orr.ROUTERS["pcb-routing"]["python_deps"], ["pcbnew"])
        with tempfile.TemporaryDirectory() as d:
            path, m = orr.update(d, only={"pcb-routing"}, runner=FakeGit([]))
            if m["failed"]:  # no KiCad here: left out with the reason, as any router that fails
                self.assertIn("pcbnew", m["failed"]["pcb-routing"])
                self.assertEqual(m["routers"], [])
            else:
                self.assertEqual([r["label"] for r in m["routers"]], ["pcb-routing"])
                self.assertEqual(orr.load_manifest(path, 1190)[0][0], "pcb-routing")

    def test_a_missing_application_module_is_not_a_pip_install(self):
        # pcbnew ships with KiCad: telling the user to pip-install it would send them wrong.
        with tempfile.TemporaryDirectory() as d:
            git = FakeGit([])
            spec = dict(orr.ROUTERS["pcb-routing"], python_deps=["no_such_module_xyz", "json"])
            saved = dict(orr.NOT_FROM_PIP)
            orr.NOT_FROM_PIP["no_such_module_xyz"] = "use the application's Python"
            try:
                with self.assertRaises(RuntimeError) as cm:
                    orr.update_one("pcb-routing", spec, d, runner=git)
                self.assertEqual(str(cm.exception), "pcb-routing: use the application's Python")
                spec["python_deps"] = ["no_such_module_xyz", "no_such_pip_package"]
                with self.assertRaises(RuntimeError) as cm:
                    orr.update_one("pcb-routing", spec, d, runner=git)
                self.assertEqual(str(cm.exception), "pcb-routing: use the application's Python; "
                                 "install the Python packages no_such_pip_package first")
            finally:
                orr.NOT_FROM_PIP.clear()
                orr.NOT_FROM_PIP.update(saved)
            self.assertFalse(any(c == spec["build"] for c, _ in git.calls))
            self.assertIn("pcbnew", orr.NOT_FROM_PIP)

    def test_only_accepts_and_rejects_labels(self):
        with tempfile.TemporaryDirectory() as d:
            with self.assertRaises(SystemExit):
                orr.main(["update", d, "--only", "pcb-routing,nope"])

    def test_update_writes_manifest_and_load(self):
        with tempfile.TemporaryDirectory() as d:
            path, m = orr.update(d, only={"autoroute", "fastroute"}, runner=FakeGit(["v0.1.14"]), releases=True)
            self.assertEqual([r["label"] for r in m["routers"]], ["fastroute", "autoroute"])
            loaded = orr.load_manifest(path, 1190)
            self.assertEqual(loaded[0][0], "fastroute")
            self.assertTrue(loaded[0][1].endswith("--max-time=1190"))
            self.assertEqual(loaded[0][2], "0.1.14 (1234abc)")
            self.assertEqual(loaded[1][2], "0.1.14 (1234abc)")

            def broken(cmd, cwd=None):
                raise RuntimeError("network down")
            _, m = orr.update(d, only={"autoroute"}, runner=broken)
            self.assertEqual(m["routers"], [])
            self.assertIn("network down", m["failed"]["autoroute"])

    def test_run_raises_with_output(self):
        self.assertEqual(orr.run([sys.executable, "-c", "print('x')"]).strip(), "x")
        with self.assertRaises(RuntimeError):
            orr.run([sys.executable, "-c", "import sys; sys.exit(3)"])

    def test_java_probe(self):
        self.assertIsNone(orr.java_version("/no/such/java"))
        self.assertTrue(orr.find_java())

    def _write_java25_jar(self, path):
        import zipfile
        with zipfile.ZipFile(path, "w") as jar:
            jar.writestr("META-INF/MANIFEST.MF", b"Main-Class: app.Main\r\n")
            jar.writestr("app/Main.class", bytes.fromhex("CAFEBABE 0000 0045"))
            jar.writestr("app/Optional.class", bytes.fromhex("CAFEBABE 0000 0046"))

    def test_jar_checks_only_the_entry_point(self):
        with tempfile.TemporaryDirectory() as d:
            jar = os.path.join(d, "freerouting-2.6.0.jar")
            self.assertIsNone(orr.jar_required_java(jar))
            self._write_java25_jar(jar)
            self.assertEqual(orr.jar_required_java(jar), 25)
            with mock.patch.object(orr, "java_version", return_value=None):
                self.assertIn("requires Java 25", orr.java_version_error("java", jar))
            with mock.patch.object(orr, "java_version", return_value=25):
                self.assertIsNone(orr.java_version_error("java", jar))

    def test_update_one_rejects_too_old_java_for_freerouting_jar(self):
        with tempfile.TemporaryDirectory() as d:
            def fetch(_url, dest):
                self._write_java25_jar(dest)

            with mock.patch.object(orr, "find_java", return_value="/jdk21/bin/java"), \
                    mock.patch.object(orr, "java_version", return_value=21):
                _, manifest = orr.update(d, only={"freerouting"}, runner=FakeGit(["v2.6.0"]), fetch=fetch)
            self.assertEqual(manifest["routers"], [])
            self.assertIn("freerouting", manifest["failed"])
            self.assertIn("Java 25", manifest["failed"]["freerouting"])
            self.assertIn("Java 21", manifest["failed"]["freerouting"])

    def test_diagnose_java_error_from_stderr_and_jar(self):
        stderr = (
            "Error: LinkageError occurred while loading main class app.freerouting.Freerouting\n"
            "\tjava.lang.UnsupportedClassVersionError: app/freerouting/Freerouting has been compiled by a more "
            "recent version of the Java Runtime (class file version 69.0), this version of the Java Runtime "
            "only recognizes class file versions up to 65.0\n"
        )
        self.assertIs(orr.diagnose_java_error, kr.diagnose_java_error)
        self.assertIsNone(kr.diagnose_java_error(None))
        self.assertIsNone(kr.diagnose_java_error("plain error"))
        self.assertIsNone(kr.diagnose_java_error("class file version 65.0 up to 65.0"))
        self.assertEqual(
            kr.diagnose_java_error(stderr),
            "The jar requires Java 25. The selected runtime is Java 21.",
        )
        with tempfile.TemporaryDirectory() as d:
            jar25 = os.path.join(d, "freerouting-2.6.0.jar")
            self._write_java25_jar(jar25)
            pcb = os.path.join(d, "b.kicad_pcb")
            dsn = os.path.join(d, "b.dsn")
            Path(pcb).write_text("(kicad_pcb)", encoding="utf-8")
            Path(dsn).write_text("(pcb b)", encoding="utf-8")
            out = Path(d) / "out"
            out.mkdir()

            def run_failure(code, outcome=None, router=jar25):
                def launch(cmd, timeout):
                    if outcome:
                        report = {"backend": "jvm", "stages": [], **outcome}
                        (out / "b.route.json").write_text(json.dumps(report), encoding="utf-8")
                    return code, "", stderr

                with mock.patch.dict(sys.modules, {"other_routers": None}), \
                        mock.patch.object(kr, "prepare", return_value=(pcb, dsn)), \
                        mock.patch.object(kr, "run_tree", side_effect=launch), \
                        mock.patch.object(kr, "drc", return_value={"violations": 0, "signatures": []}):
                    return kr.run(pcb, str(out), router, [])

            res = run_failure(1)
            self.assertIn("router exited with 1", res["error"])
            self.assertIn("Java 25", res["error"])
            self.assertIn("Java 21", res["error"])
            self.assertEqual(res["provenance"]["backend"], "jvm")
            self.assertEqual(res["provenance"]["failed_stage"], "route")
            self.assertEqual(res["provenance"]["binary_sha256"], kr.file_sha256(jar25))
            self.assertIn(kr.canonical_dsn_sha256(dsn), res["inputs"].values())
            self.assertEqual(run_failure(1, router="hyperroute")["error"], "router exited with 1")
            self.assertEqual(run_failure(0)["error"], "router exited with 0")
            self.assertEqual(run_failure(None)["error"], "timeout")
            for outcome, expected in [
                ({"outcome": "time_limit"}, "timeout"),
                ({"outcome": "build_failure"}, "build_failure"),
                ({"outcome": "crash", "signal": 11}, "crash (signal 11)"),
                ({"outcome": "crash", "exit_code": 101}, "crash (exit 101)"),
            ]:
                with self.subTest(outcome=outcome):
                    row = run_failure(1, outcome)
                    self.assertEqual(row["error"], expected)
                    self.assertEqual(row["provenance"]["outcome"], outcome["outcome"])
                    self.assertEqual(row["timed_out"], outcome["outcome"] == "time_limit")

    def test_main_rejects_unknown_router(self):
        with self.assertRaises(SystemExit):
            orr.main(["update", "/tmp/x", "--only", "nope"])


def bench_row(board, routed, conns, secs, label=None, new=(), **extra):
    row = {**drc_pair(new), "board": board, "route_seconds": secs, "score": {"routed": routed, "connections": conns},
           "new_violations": list(new), "copper": {"vias": 2, "tracks": 9, "track_mm": 10.0}}
    if label:
        row["label"] = label
    row.update(extra)
    return row


class DesignerParity(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.folder = Path(folder.name)

    def board(self, name, items):
        path = self.folder / (name + ".kicad_pcb")
        path.write_text(f"""(kicad_pcb (version 20240101)
            (layers (0 "F.Cu" signal) (1 "In1.Cu" signal "Power") (31 "B.Cu" signal))
            (net 0 "") (net 1 "GND") (net 2 "D") {items})""", encoding="utf-8")
        return path

    def test_width_medians_length_shares_and_ratios(self):
        via = '(via (at 0 0) (size 1) (drill 0.5) (layers "F.Cu" "B.Cu") (net 1))'
        original = self.board("a", """
            (segment (start 0 0) (end 1 0) (width 0.2) (layer "F.Cu") (net 1))
            (arc (start 1 0) (mid 2 1) (end 3 0) (width 0.4) (layer "In1.Cu") (net 1))
            (segment (start 0 0) (end 0 0) (width 1) (layer "B.Cu") (net 2))""" + via * 2)
        routed = self.board("b", """
            (segment (start 0 0) (end 2 0) (width 0.25) (layer "B.Cu") (net 1))
            (segment (start 0 0) (end 1 0) (width 0.8) (layer "F.Cu") (net 2))""" + via)
        survey = cr.designer_parity(original, routed)
        self.assertEqual(survey["designer"]["width_mm"], [0.2, 0.3, 0.4])
        for key in ("inner_share", "wide_share"):
            self.assertAlmostEqual(survey["designer"][key], math.pi / (1 + math.pi))
        self.assertAlmostEqual(survey["routed"]["wide_share"], 1 / 3)
        self.assertEqual(survey["routed"]["inner_share"], 0)
        self.assertEqual((survey["narrower_nets"], survey["common_nets"]), (1, 1))
        self.assertEqual(survey["via_ratio"], 0.5)
        self.assertEqual(cr.designer_parity(routed, original)["narrower_nets"], 0)

    def test_strip_keeps_rule_areas_and_netless_copper(self):
        import kicad_noswig as ns

        path = self.board("shapes", """
            (gr_poly (layer "F.Cu") (net 1))
            (gr_arc (layer "In1.Cu") (net "D"))
            (gr_line (layer "B.Cu") (net 0))
            (gr_circle (layer "F.SilkS") (net 1))
            (footprint "R" (layer "F.Cu") (at 0 0) (fp_poly (layer "F.Cu") (net 1)))
            (zone (net 2) (layer "B.Cu") (attr (teardrop (type padvia))))
            (zone (net 1) (layer "F.Cu") (polygon (pts (xy 0 0) (xy 1 0) (xy 1 1)))
              (filled_polygon (layer "F.Cu") (pts (xy 0 0) (xy 1 0) (xy 1 1))) (fill_segments))
            (zone (layer "F.Cu") (keepout (tracks not_allowed)))""")
        text = path.read_text(encoding="utf-8")
        clean, pours = ns.strip_pcb_text(text, keep_pours=True)
        self.assertEqual(pours, ["GND"])
        for tag in ("gr_poly", "gr_arc", "teardrop", "filled_polygon", "fill_segments"):
            self.assertNotIn(tag, clean)
        for tag in ("gr_line", "gr_circle", "fp_poly", "(polygon", "keepout"):
            self.assertIn(tag, clean)
        stripped, pours = ns.strip_pcb_text(text)
        self.assertNotIn("(polygon", stripped)
        self.assertIn("keepout", stripped)
        self.assertEqual(pours, [])
        kept, kept_pours = ns.strip_pcb_text(text, keep_tracks=True, keep_pours=True)
        self.assertEqual((kept, kept_pours), (text, ["GND"]))
        kept_no_pours, no_pours = ns.strip_pcb_text(text, keep_tracks=True, keep_pours=False)
        self.assertIn("teardrop", kept_no_pours)
        self.assertNotIn("(polygon", kept_no_pours)
        self.assertEqual(no_pours, [])

    def test_strip_loaded_board_before_graphic_keepouts(self):
        pcb = mock.Mock(PCB_SHAPE=mock.Mock)
        pcb.IsCopperLayer.side_effect = lambda layer: layer == "F.Cu"
        board = mock.Mock()
        board.GetTracks.return_value = []
        shape, obstacle, silk = mock.Mock(), mock.Mock(), mock.Mock()
        board.GetDrawings.return_value = [shape, obstacle, silk]
        for item, layer, net in ((shape, "F.Cu", "D"), (obstacle, "F.Cu", ""), (silk, "F.SilkS", "D")):
            item.GetLayer.return_value = layer
            item.GetNetname.return_value = net
        drop, pour = mock.Mock(), mock.Mock()
        board.Zones.return_value = [drop, pour]
        for zone, net in ((drop, "D"), (pour, "GND")):
            zone.GetIsRuleArea.return_value = False
            zone.IsTeardropArea.return_value = zone is drop
            zone.GetNetname.return_value = net
        with mock.patch.object(kr, "add_graphic_keepouts"):
            self.assertEqual(kr.strip_for_routing(pcb, board, keep_pours=True), ["GND"])
            self.assertEqual(board.Delete.call_args_list, [mock.call(shape), mock.call(drop)])
            pour.UnFill.assert_called_once_with()
            board.reset_mock()
            self.assertEqual(kr.strip_for_routing(pcb, board, keep_pours=True, keep_tracks=True), ["GND"])
            board.Delete.assert_not_called()
            pour.UnFill.assert_called_once_with()
            board.reset_mock()
            self.assertEqual(kr.strip_for_routing(pcb, board, keep_pours=False, keep_tracks=True), [])
            self.assertEqual(board.Delete.call_args_list, [mock.call(pour)])

    def test_bench_and_history_keep_measured_zero(self):
        source = self.board("demo", '(segment (start 0 0) (end 2 0) (width 0.4) (layer "F.Cu") (net 1))')
        routed = self.board("demo.routed", '(segment (start 0 0) (end 1 0) (width 0.4) (layer "B.Cu") (net 1))')
        result = self.folder / "result.json"
        row = dict(board="demo", router_kind="hyperroute", score=kr.score(1, 0), route_seconds=1,
                   copper=dict(tracks=1, vias=0, track_mm=1), new_violations=[])
        args = ["bench.py", "--out", str(self.folder), "--json", str(result), "--router", "hyperroute", str(source)]
        with mock.patch.object(bench, "run_tree", return_value=(0, json.dumps(row), "")), \
                mock.patch.object(sys, "argv", args), contextlib.redirect_stdout(io.StringIO()), \
                contextlib.redirect_stderr(io.StringIO()):
            self.assertEqual(bench.main(), 0)
        compact = bh.condense(json.loads(result.read_text(encoding="utf-8"))[0])
        with contextlib.redirect_stdout(io.StringIO()) as output:
            self.assertEqual(cr.main(["survey", str(source), str(routed)]), 0)
            self.assertEqual(cr.main(["survey", str(source)]), 2)
        self.assertEqual(compact["designer_parity"], json.loads(output.getvalue().splitlines()[0]))
        self.assertNotIn("designer_parity", bh.condense(row))
        self.assertEqual(bh.parity_table([row], str), [])
        table = bh.parity_table([compact, {"board": "failed"}], str)
        self.assertIn("0.00% / 0.00% | 0 / 1 | 0 / 0 | - |", table[-2])
        self.assertIn("failed | - | - |", table[-1])

    def test_offline_supplement_must_match_the_record(self):
        name = "0001.json"
        record = {"commit": "abc", "routers": {"hyperroute": [{"board": "demo"}]}}
        (self.folder / name).write_text(json.dumps(record), encoding="utf-8")
        folder = self.folder / "designer-parity"
        folder.mkdir()
        for commit, boards in (("bad", {"demo": {}}), ("abc", {})):
            (folder / name).write_text(json.dumps(dict(commit=commit, boards=boards)), encoding="utf-8")
            with self.assertRaisesRegex(ValueError, "Designer survey"):
                bh.load(self.folder)

    def test_live_survey_covers_both_suites_without_replacing_offline_results(self):
        page = bh.report()
        history, live = page.split("## Live comparison on 21 December 2026")
        self.assertIn("This offline survey uses the saved boards", history)
        checks, survey = live.split("Designer parity (item 112)")
        self.assertNotIn("unavailable", checks)
        expected = {bh.SHORT.get(name, name) for name in ci_regression.FULL_BASELINES}
        expected.update(p.stem for p in (Path(bh.ROOT) / "bench/corpus/krt").glob("*.kicad_pcb"))
        self.assertEqual(len(expected), 29)
        for table in (checks, survey):
            names = [line.split("|")[1].strip() for line in table.splitlines() if line.startswith("| ")][1:]
            self.assertCountEqual(names, expected)

    def test_empty_reference_has_no_width_or_ratio(self):
        empty = self.board("empty", "")
        survey = cr.designer_parity(empty, empty)
        self.assertEqual(survey["designer"], dict(width_mm=None, wide_share=None, inner_share=None, vias=0))
        self.assertEqual(survey["common_nets"], 0)
        self.assertIsNone(survey["narrower_nets"])
        self.assertIsNone(survey["via_ratio"])


class History(unittest.TestCase):
    def test_condense_kicad_score(self):
        c = bh.condense(bench_row("video", 5, 9, 12.345, new=["clearance|a|b", "clearance|c|d"], timed_out=True))
        self.assertEqual(c.pop("drc_comparison")["new_physical_verdict"], "new")
        self.assertEqual(c, {"board": "video", "routed": 5, "connections": 9, "measure": "kicad", "seconds": 12.35,
                             "timed_out": True, "new_violations": 2, "violation_types": {"clearance": 2},
                             "vias": 2, "tracks": 9, "track_mm": 10.0})

    def test_truncation_comes_from_the_raw_drc_report(self):
        # KiCad lists 499 clearance errors. The input has 400 of them.
        row = bench_row("b", 5, 5, 1.0, new=["clearance"] * 499,
                        unrouted_baseline=drc_pair(["clearance"] * 400)["drc"])
        c = bh.condense(row)
        self.assertEqual(c["drc_truncated"], ["clearance"])
        self.assertTrue(bh.capped(c))
        self.assertEqual(bh.cell(c), "5/5 ⚠unknown")
        # a full DRC report that stayed under the measured KiCad 10.0.9 cap is exact
        c = bh.condense(bench_row("b", 5, 5, 1.0, new=["clearance|%d" % i for i in range(5)]))
        self.assertNotIn("drc_truncated", c)
        self.assertFalse(bh.capped(dict(c, drc_truncated=[], new_violations=300, violation_types={"clearance": 300})))
        self.assertTrue(bh.capped(dict(c, drc_truncated=[], new_violations=199, violation_types={"x": 199})))
        self.assertTrue(bh.capped(dict(c, drc_truncated=[], new_violations=499, violation_types={"clearance": 499})))

    def test_condense_keeps_the_original_routing(self):
        row = dict(bench_row("b", 5, 5, 1.0), original={"tracks": 9, "vias": 2, "track_mm": 30.5, "unconnected": 1, "x": 0})
        self.assertEqual(bh.condense(row)["original"], {"vias": 2, "tracks": 9, "track_mm": 30.5, "unconnected": 1})
        self.assertNotIn("original", bh.condense(dict(bench_row("b", 5, 5, 1.0), original=None)))
        self.assertNotIn("original", bh.condense(bench_row("b", 5, 5, 1.0)))

    def test_condense_keeps_the_count_method(self):
        method = {"connections": "geometry", "unconnected": "kicad-cli"}
        row = bench_row("b", 5, 9, 1.0, original={"unconnected": 1, "unconnected_source": "geometry"})
        row["score"]["count_method"] = method
        kept = bh.condense(row)
        self.assertEqual((kept["count_method"], kept["original"]),
                         (method, {"unconnected": 1, "unconnected_source": "geometry"}))
        self.assertNotIn("count_method", bh.condense(bench_row("b", 5, 9, 1.0)))

    def test_condense_keeps_the_routers_own_count(self):
        # Plan item 88: beside KiCad's count, and where the router's count is the only one.
        report = {"connections_routed": 7, "connections": 9}
        scored = bh.condense(bench_row("b", 5, 9, 1.0, router=report))
        self.assertEqual((scored["routed"], scored["measure"], scored["router_routed"]), (5, "kicad", 7))
        row = bench_row("b", 5, 9, 1.0, router=report)
        del row["score"]
        own = bh.condense(row)
        self.assertEqual((own["routed"], own["measure"], own["router_routed"]), (7, "router", 7))
        # A count of 0 is a count. A report without one, and a board that failed, store none.
        self.assertEqual(bh.condense(bench_row("b", 0, 9, 1.0, router={"connections_routed": 0}))["router_routed"], 0)
        self.assertNotIn("router_routed", bh.condense(bench_row("b", 5, 9, 1.0, router={"expansions": 3})))
        self.assertNotIn("router_routed", bh.condense(bench_row("b", 5, 9, 1.0)))
        self.assertNotIn("router_routed", bh.condense({"board": "b", "error": "timeout", "router": report}))

    def test_a_record_holds_the_routers_own_count_for_the_baseline_check(self):
        # Plan item 88: a bench.py row, the record filed from it, and ci_regression's reading of it.
        base = {"a": {"routed": 10, "kicad": 9, "expansions": 1000, "seconds": 1.0}}
        problem = "a: the record has the router counting 11 routed, the baseline 10"
        with tempfile.TemporaryDirectory() as d:
            hist, page = os.path.join(d, "history"), os.path.join(d, "page.md")
            for n, (own, problems) in enumerate(((10, []), (11, [problem]))):
                run = os.path.join(d, "run%d.json" % n)
                with open(run, "w") as f:
                    json.dump([bench_row("a", 9, 12, 1.0, router={"connections_routed": own, "connections": 12,
                                                                   "expansions": 1000, "seconds": 0.9})], f)
                self.assertEqual(bh.main(["record", run, "--label", "run %d" % n, "--commit", "abcdef1", "--date",
                                          "2026-12-16", "--history", hist, "--page", page, "--machine", "m",
                                          "--kicad", "10"]), 0)
                saved = bh.load(hist)[-1]
                row = saved["routers"]["hyperroute"][0]
                self.assertEqual((row["routed"], row["measure"], row["router_routed"]), (9, "kicad", own))
                self.assertEqual(ci_regression.record_problems(saved, base), problems)
            # The count is stored and not shown: the page is the one the same records give without
            # it, and a record without it (every one filed before this) has nothing read in its place.
            with open(page, encoding="utf-8") as f:
                text = f.read()
            entries = bh.load(hist)
            for e in entries:
                del e["routers"]["hyperroute"][0]["router_routed"]
            self.assertEqual(bh.render(entries), text)
            self.assertEqual(ci_regression.record_problems(entries[-1], base), [])

    def test_condense_keeps_the_gap_groups_and_the_stripped_pours(self):
        groups = {"stripped_pour": 2, "pad_access": 1, "congestion": 0, "cap_timeout": 0, "other": 0}
        c = bh.condense(bench_row("b", 5, 9, 1.0, gap_counts={"fine-pitch": 3}, gap_excluded=0, gap_groups=groups,
                                  gap_stripped_pours=["GND"]))
        self.assertEqual((c["gap_groups"], c["gap_stripped_pours"]), (groups, ["GND"]))
        c = bh.condense(bench_row("b", 5, 9, 1.0, gap_counts={}))
        self.assertNotIn("gap_groups", c)
        self.assertNotIn("gap_stripped_pours", c)

    def test_groups_text(self):
        self.assertEqual(bh.groups_text({g: 0 for g in bh.GROUP_ORDER}), "none")
        self.assertEqual(bh.groups_text({}), "none")
        self.assertEqual(bh.groups_text({"other": 1, "cap_timeout": 4, "congestion": 0, "pad_access": 2, "stripped_pour": 3}),
                         "stripped pour 3, pad access 2, cap / limit 4, other 1")
        # Every group gap_report names has a word here, and one it names later is still shown.
        self.assertEqual(sorted(bh.GROUP_LABELS), sorted(bh.GROUP_ORDER))
        self.assertEqual(bh.groups_text({"congestion": 1, "new_group": 2, "a_group": 0}), "congestion 1, new_group 2")

    def test_pours_text(self):
        self.assertEqual(bh.pours_text([]), "none")
        self.assertEqual(bh.pours_text(["GND", "+3V3"]), "`GND`, `+3V3`")
        self.assertEqual(bh.pours_text(["A|B"]), r"`A\|B`")              # a cell of a table
        self.assertEqual(bh.pours_text(["a`b", "`c", "d``e`"]), "``a`b``, `` `c ``, ``` d``e` ```")

    def test_the_groups_and_the_stripped_pours_are_columns_where_a_row_has_them(self):
        # Plan item 88. A column is there when a row of the table has the field. A row without it
        # reads "unknown", and a row that was analysed and had no pour stripped reads "none".
        def table(rows):
            e = {"label": "run", "date": "2026-12-16", "commit": "abcdef1", "routers": {"hyperroute": rows}}
            lines = bh.version_block(e, [r["board"] for r in rows], {})
            start = next(i for i, line in enumerate(lines) if line.startswith("| board |"))
            return lines[start:lines.index("", start)]

        def cells(line):
            return len(re.findall(r"(?<!\\)\|", line)) - 1
        zero = {g: 0 for g in bh.GROUP_ORDER}
        full = bh.condense(bench_row("a", 5, 9, 1.0, gap_counts={"fine-pitch": 2, "off-board": 1}, gap_excluded=1,
                                     gap_groups=dict(zero, stripped_pour=1, pad_access=2),
                                     gap_stripped_pours=["GND", "A|B"]))
        kept = bh.condense(bench_row("b", 9, 9, 1.0, gap_counts={}, gap_excluded=0, gap_groups=zero))
        causes = bh.condense(bench_row("c", 8, 9, 1.0, gap_counts={"congestion": 1}, gap_excluded=0))
        plain = bh.condense(bench_row("d", 9, 9, 1.0))
        failed = {"board": "e", "error": "timeout", "seconds": 3.0}
        rest = " % | change | time (s) | change | vias | track (mm) | new DRC violations |"
        by_cause = " open by cause (other edges) | off-board edges / excluded |"
        # The records made before this have neither field: their tables are what they were.
        self.assertEqual(table([plain])[:2], ["| board | routed |" + rest, "|" + "---|" * 9])
        older = table([causes, plain])
        self.assertEqual(older[:2], ["| board | routed |" + by_cause + rest, "|" + "---|" * 11])
        self.assertEqual(older[-1], "| **total** | **17/18** | | | 94.4 | | 2.0 | | | | 0 |")
        lines = table([full, kept, causes, plain, failed])
        self.assertEqual(lines[:2], ["| board | routed |" + by_cause + " open by group | stripped pours |" + rest,
                                     "|" + "---|" * 13])
        self.assertEqual([cells(line) for line in lines], [13] * 8)
        self.assertIn(r"| a | 5/9 | fine-pitch 2 | 1 / 1 | stripped pour 1, pad access 2 | `GND`, `A\|B` | 55.6 |", lines[2])
        self.assertIn("| b | 9/9 | none | 0 / 0 | none | none | 100.0 |", lines[3])
        self.assertIn("| c | 8/9 | congestion 1 | 0 / 0 | unknown | unknown | 88.9 |", lines[4])
        self.assertIn("| d | 9/9 | unknown | unknown | unknown | unknown | 100.0 |", lines[5])
        self.assertEqual(lines[6], "| e | timeout | unknown | unknown | unknown | unknown | | | 3.0 (timeout) | | | | |")
        # The board that failed has no count from any router here, so the total is of the other four.
        self.assertEqual(lines[7], "| **total** | **31/36** | | | | | 86.1 | | 4.0 | | | | 0 |")
        # Each of the two is a column on its own.
        groups = table([dict(plain, gap_groups=dict(zero, other=3)), dict(plain, board="x")])
        self.assertEqual(groups[0], "| board | routed | open by group |" + rest)
        self.assertIn("| d | 9/9 | other 3 | 100.0 |", groups[2])
        self.assertIn("| x | 9/9 | unknown | 100.0 |", groups[3])
        self.assertEqual([cells(line) for line in groups], [10] * 5)
        pours = table([dict(plain, gap_stripped_pours=["GND"]), dict(plain, board="x")])
        self.assertEqual(pours[0], "| board | routed | stripped pours |" + rest)
        self.assertIn("| d | 9/9 | `GND` | 100.0 |", pours[2])
        self.assertIn("| x | 9/9 | unknown | 100.0 |", pours[3])
        self.assertEqual([cells(line) for line in pours], [10] * 5)

    def test_phase_measurements_distinguish_zero_from_absence(self):
        for fields in (dict(pool_tasks=0, pool_stolen=0, worker_busy_seconds=[], conflict_nets=0),
                       dict(pool_tasks=7, pool_stolen=2, worker_busy_seconds=[0.0, 0.125], conflict_nets=-1),
                       {}):
            phase = dict(phase="negotiate 1", seconds=0.0, **fields)
            self.assertEqual(bh.condense_phase(phase), phase)

    def test_phase_memory_and_attempts_survive_history(self):
        memory = dict(peak_working_set_bytes=2**34, grid_bytes=2**32, heuristic_bytes=1024,
                      scratch_bytes=4096, overlay_bytes=0)
        phases = [dict(phase="setup", seconds=0.0, memory=dict(memory, peak_working_set_bytes=None),
                       connection_attempts=None),
                  dict(phase="endgame", seconds=0.0, memory=memory, connection_attempts={}),
                  dict(phase="repair", seconds=0.125, memory=memory, connection_attempts={"1": 7, "3": 2}),
                  dict(phase="old", seconds=0.5)]
        row = bench_row("board", 3, 5, 1.0, router={"phases": phases})
        self.assertEqual(bh.condense(row)["phases"], phases)

    def test_condense_keeps_the_repeat_counts(self):
        # Plan item 23: the nested repeats object is kept, without its zero counts, and left out
        # when every count is zero or the report predates it.
        phases = [{"phase": "negotiate 1", "seconds": 1.23456, "expansions": 10, "batches": 0,
                   "repeats": {"failed": 2, "failed_expansions": 7, "repeat_failed": 0}},
                  {"phase": "endgame", "seconds": 0.5, "expansions": 3, "repeats": {"failed": 0}},
                  {"phase": "repair", "seconds": 0.25, "expansions": 1}]
        row = dict(bench_row("b", 5, 5, 1.0))
        row["router"] = dict(row.get("router", {}), phases=phases)
        got = bh.condense(row)["phases"]
        self.assertEqual(got[0], {"phase": "negotiate 1", "seconds": 1.235, "expansions": 10,
                                  "repeats": {"failed": 2, "failed_expansions": 7}})
        self.assertEqual(got[1], {"phase": "endgame", "seconds": 0.5, "expansions": 3})
        self.assertEqual(got[2], {"phase": "repair", "seconds": 0.25, "expansions": 1})
        self.assertEqual(bh.condense_phase({"repeats": None}), {"phase": "?", "seconds": 0.0})

    def test_condense_old_router_report(self):
        c = bh.condense({"board": "b", "route_seconds": 9.0, "new_violations": [],
                         "router": {"connections_routed": 7, "connections": 8, "seconds": 1.234}})
        self.assertEqual((c["routed"], c["connections"], c["measure"], c["seconds"]), (7, 8, "router", 1.23))

    def test_condense_error(self):
        self.assertEqual(bh.condense({"board": "b", "error": "timeout", "route_seconds": 1200.0}),
                         {"board": "b", "error": "timeout", "seconds": 1200.0})
        self.assertEqual(bh.condense({"error": "x" * 300})["error"], "x" * 200)

    def test_unlabelled_rows_are_ours_and_rename(self):
        rows = [bench_row("a", 1, 1, 0.1), bench_row("a", 1, 1, 0.1, label="kr-v9"), bench_row("a", 1, 1, 0.1, label="fr")]
        self.assertEqual(sorted(bh.condense_run(rows)), ["fr", "hyperroute", "kr-v9"])
        self.assertEqual(sorted(bh.condense_run(rows[1:], {"kr-v9": "hyperroute"})), ["fr", "hyperroute"])

    def test_condense_schema_2_profile_and_stages(self):
        phases = [{"phase": "setup", "seconds": 0.01234, "expansions": 0, "searches": 0, "coarse_expansions": 0,
                   "batches": 0, "batched_nets": 0, "solo_reroutes": 0, "parallel_expansions": 0},
                  {"phase": "negotiate 1", "seconds": 2.5, "expansions": 800, "searches": 40, "coarse_expansions": 10,
                   "batches": 5, "batched_nets": 20, "solo_reroutes": 1, "parallel_expansions": 600}]
        row = bench_row("video", 5, 9, 3.0, router={"seconds": 2.6, "expansions": 800, "phases": phases},
                        stages={"export": 1.234, "route": 3.0, "import": 0.5, "drc": 2.0, "baseline_drc": 2.1,
                                "score": 4.0, "junk": 1})
        c = bh.condense(row)
        self.assertEqual(c["expansions"], 800)
        self.assertEqual(c["router_seconds"], 2.6)
        # a synthetic run's boards say so in the phase and round-trip tables too (review of #30)
        for synthetic, label in ((False, "| video |"), (True, "| video (synthetic) |")):
            self.assertTrue(bh.phase_table([c], ["video"], synthetic)[-1].startswith(label))
            self.assertTrue(bh.stage_table([c], ["video"], synthetic)[-1].startswith(label))
        self.assertTrue(bh.phase_table([c], ["video"])[-1].startswith("| video |"))
        self.assertEqual(c["phases"], [{"phase": "setup", "seconds": 0.012},
                                       {"phase": "negotiate 1", "seconds": 2.5, "expansions": 800, "searches": 40,
                                        "coarse_expansions": 10, "batches": 5, "batched_nets": 20,
                                        "solo_reroutes": 1, "parallel_expansions": 600}])
        self.assertEqual(c["stages"], {"export": 1.23, "route": 3.0, "import": 0.5, "drc": 2.0, "baseline_drc": 2.1,
                                       "score": 4.0})
        # schema 1 rows (no profile, no stages) condense as before
        self.assertNotIn("phases", bh.condense(bench_row("a", 1, 1, 0.1)))
        self.assertNotIn("stages", bh.condense(bench_row("a", 1, 1, 0.1)))
        # Item 206: wave_columns and waves are preserved when present and omitted when absent.
        self.assertNotIn("wave_columns", c["phases"][1])
        self.assertNotIn("waves", c["phases"][1])
        wave_cols = ["net", "searches", "expansions", "solo_searches", "solo_expansions"]
        waves = [[[0, 2, 120, 0, 0], [1, 1, 80, 1, 40]]]
        with_waves = bh.condense(bench_row("video", 5, 9, 3.0, router={
            "seconds": 2.6, "expansions": 800,
            "phases": [dict(phases[1], wave_columns=wave_cols, waves=waves)],
        }))
        self.assertEqual(with_waves["phases"][0]["wave_columns"], wave_cols)
        self.assertEqual(with_waves["phases"][0]["waves"], waves)

    def test_phase_groups(self):
        g = bh.phase_groups([{"phase": "setup", "seconds": 1.0}, {"phase": "static build", "seconds": 2.0},
                             {"phase": "escape planning", "seconds": 0.5},
                             {"phase": "escape lanes", "seconds": 0.25},
                             {"phase": "negotiate 1", "seconds": 3.0, "expansions": 100, "parallel_expansions": 40},
                             {"phase": "negotiate 2", "seconds": 1.0, "expansions": 100, "parallel_expansions": 10},
                             {"phase": "endgame", "seconds": 1.0, "expansions": 50},
                             {"phase": "second chance", "seconds": 1.0, "expansions": 5},
                             {"phase": "cleanup second chance", "seconds": 1.0, "expansions": 5},
                             {"phase": "repair", "seconds": 4.0, "expansions": 30},
                             {"phase": "cleanup", "seconds": 1.0, "expansions": 7},
                             {"phase": "via pair removal", "seconds": 0.25, "expansions": 3},
                             {"phase": "layer-change reroute", "seconds": 0.75, "expansions": 4},
                             {"phase": "post-via recovery", "seconds": 0.25, "expansions": 2},
                             {"phase": "smoothing", "seconds": 1.0},
                             {"phase": "export", "seconds": 0.25}, {"phase": "verify", "seconds": 0.25},
                             {"phase": "finish escapes", "seconds": 0.5}])
        self.assertEqual(g["setup"], {"seconds": 3.75, "expansions": 0})
        self.assertEqual(g["negotiation"], {"seconds": 4.0, "expansions": 200})
        self.assertEqual(g["second chance"], {"seconds": 2.25, "expansions": 12})
        self.assertEqual(g["cleanup"], {"seconds": 3.0, "expansions": 14})
        self.assertEqual(g["other"], {"seconds": 1.0, "expansions": 0})
        self.assertAlmostEqual(g["parallel"], 0.25)
        self.assertIsNone(bh.phase_groups([{"phase": "setup", "seconds": 1.0}])["parallel"])
        gg = bh.phase_groups([{"phase": "global route", "seconds": 0.4, "expansions": 40},
                              {"phase": "global replan", "seconds": 0.1, "expansions": 10}])
        self.assertEqual(gg["negotiation"], {"seconds": 0.5, "expansions": 50})

    def test_parallel_share_counts_only_negotiation(self):
        later = [{"phase": name, "expansions": 30, "parallel_expansions": 25}
                 for name in ("repair", "second chance", "cleanup", "layer-change reroute")]
        self.assertIsNone(bh.phase_groups(later)["parallel"])
        negotiation = [{"phase": "negotiate 1", "expansions": 80, "parallel_expansions": 50},
                       {"phase": "global replan", "expansions": 20, "parallel_expansions": 10}]
        self.assertAlmostEqual(bh.phase_groups(negotiation + later)["parallel"], 0.6)
        self.assertEqual(bh.phase_groups([{"phase": "negotiate 1", "expansions": 10}] + later)["parallel"], 0)

    def test_schema_1_and_2_records_render_together(self):
        with tempfile.TemporaryDirectory() as d:
            hist, page = os.path.join(d, "history"), os.path.join(d, "page.md")
            r1, r2 = os.path.join(d, "r1.json"), os.path.join(d, "r2.json")
            with open(r1, "w") as f:
                json.dump([bench_row("ecc83-pp", 20, 20, 0.1)], f)
            phases = [{"phase": "setup", "seconds": 0.5}, {"phase": "negotiate 1", "seconds": 2.0, "expansions": 300,
                                                           "parallel_expansions": 150},
                      {"phase": "repair", "seconds": 1.5, "expansions": 100}]
            with open(r2, "w") as f:
                json.dump([bench_row("ecc83-pp", 20, 20, 4.5, router={"seconds": 4.0, "expansions": 400,
                                                                       "phases": phases},
                                     stages={"export": 1.0, "route": 4.5, "import": 0.5, "drc": 4.0}),
                           bench_row("video", 1, 2, 9.0)], f)
            common = ["--history", hist, "--page", page, "--machine", "m", "--kicad", "10"]
            self.assertEqual(bh.main(["record", r1, "--label", "old", "--commit", "aaaaaaa", "--date", "2026-11-16"]
                                     + common), 0)
            # Make the first record a real schema 1 file, as the ones in bench/history are.
            first = os.path.join(hist, sorted(os.listdir(hist))[0])
            with open(first, encoding="utf-8") as f:
                e = json.load(f)
            e["schema"] = 1
            with open(first, "w", encoding="utf-8") as f:
                json.dump(e, f)
            self.assertEqual(bh.main(["record", r2, "--label", "new", "--commit", "bbbbbbb", "--date", "2026-11-18"]
                                     + common), 0)
            entries = bh.load(hist)
            self.assertEqual([x["schema"] for x in entries], [1, 2])
            with open(page, encoding="utf-8") as f:
                text = f.read()
            self.assertIn("| old | 2026-11-16 | aaaaaaa | 20/20 |", text)
            self.assertIn("Phase profile:", text)
            self.assertIn("| ecc83-pp | 4.0 | 0.5 (0%) | 2.0 (75%) | 0.0 (0%) | 0.0 (0%) | 1.5 (25%) | 0.0 (0%) | "
                          "0.0 (0%) | 50% |", text)
            self.assertIn("| ecc83-pp | 1.00 | 4.50 | 0.50 | 4.00 | 55% |", text)
            # Only the new run has the tables; the old run's section has none, and video (no profile) no row.
            old_section = text[text.index("### old: 2026-11-16"):]
            self.assertNotIn("Phase profile:", old_section)
            self.assertNotIn("| video | 9.0 |", text)
            self.assertEqual(bh.main(["check", "--history", hist, "--page", page]), 0)

    def test_slug(self):
        self.assertEqual(bh.slug("PR #3"), "pr-3")
        self.assertEqual(bh.slug("###"), "run")

    def test_record_report_and_check(self):
        with tempfile.TemporaryDirectory() as d:
            hist, page = os.path.join(d, "history"), os.path.join(d, "page.md")
            r1, r2 = os.path.join(d, "r1.json"), os.path.join(d, "r2.json")
            with open(r1, "w") as f:
                json.dump([bench_row("ecc83-pp", 20, 20, 0.1), bench_row("video", 400, 1458, 600.0, timed_out=True),
                           {"board": "custom", "error": "router exited with 1"}], f)
            with open(r2, "w") as f:
                json.dump([bench_row("ecc83-pp", 20, 20, 0.05, label="kr"),
                           bench_row("video", 1300, 1458, 900.0, label="kr"),
                           {"board": "pic_programmer", "label": "kr", "error": "router exited with 1"},
                           bench_row("pic_programmer", 125, 125, 7.0, label="freerouting"),
                           bench_row("ecc83-pp", 19, 20, 4.0, label="freerouting", new=["clearance|x|y"]),
                           bench_row("video", 1458, 1458, 950.0, label="fast", new=["track_width|%d" % i for i in range(199)]),
                           {"board": "video", "label": "freerouting", "error": "timeout", "route_seconds": 1200}], f)
            common = ["--history", hist, "--page", page, "--machine", "test box", "--kicad", "10.0.8"]
            self.assertEqual(bh.main(["record", r1, "--label", "v0.1", "--commit", "51b8ab0deadbeef",
                                      "--date", "2026-11-16", "--settings", "1 thread"] + common), 0)
            self.assertEqual(bh.main(["record", r2, "--label", "PR #4", "--commit", "abcdef1", "--date", "2026-11-17",
                                      "--rename", "kr=hyperroute", "--notes", "With Freerouting.",
                                      "--version", "freerouting=2.5.0"] + common), 0)
            self.assertEqual(sorted(os.listdir(hist)), ["0001_2026-11-16_v0-1_51b8ab0.json", "0002_2026-11-17_pr-4_abcdef1.json"])
            with open(page, encoding="utf-8") as f:
                text = f.read()
            self.assertIn("| v0.1 | 2026-11-16 | 51b8ab0 | 20/20 |", text)
            self.assertIn("400/1458", text)
            self.assertIn("600.0 (cap)", text)
            self.assertIn("| custom |", text.replace("custom |", "custom |"))  # an extra board gets a column
            self.assertIn("error", text)
            self.assertIn("## Latest comparison with other routers: PR #4 (2026-11-17)", text)
            self.assertIn("| freerouting 2.5.0 | 19/20 ⚠1 |", text)
            self.assertIn("**freerouting** 2.5.0", text)
            self.assertIn("timeout", text)
            self.assertIn("With Freerouting.", text)
            self.assertIn("Settings: 1 thread.", text)
            # per-version tables, newest first, with the change against the version before
            self.assertLess(text.index("### PR #4: 2026-11-17, `abcdef1`"), text.index("### v0.1: 2026-11-16, `51b8ab0`"))
            self.assertIn("**hyperroute** (change against v0.1)", text)
            self.assertIn("| ecc83-pp | 20/20 | 100.0 | = | 0.1 | -0.1 | 2 | 10.0 | 0 |", text)
            self.assertIn("| ecc83-pp | 19/20 | 95.0 |  | 4.0 |  | 2 | 10.0 | 1 (clearance 1) |", text)
            self.assertIn("| video | timeout | | | 1200.0 (timeout) | | | | |", text)
            # a board without a result counts as nothing routed, against the connections others saw
            self.assertIn("| **total** | **144/1603** | 9.0 | | 11.0 | | | | 1 |", text)
            self.assertIn("144/1603 (9.0%), 1 without a result | 11.0 | 1 |", text)
            # the overview counts our failed board too, against the connections freerouting saw
            self.assertIn("| PR #4 | 2026-11-17 | abcdef1 | 20/20 | – | error |", text)
            self.assertIn("| 1320/1603 | 900.0 |", text)
            self.assertIn("1458/1458 ⚠unknown", text)
            self.assertIn("| 950.0 | unknown |", text)
            self.assertIn("| 950.0 |  | 2 | 10.0 | unknown |", text)
            self.assertIn("| **total** | **420/1478** | 28.4 | | 600.1 | | | | 0 |", text)
            self.assertLess(text.index("**hyperroute** (change"), text.index("**freerouting**"))
            with self.assertRaises(SystemExit):
                bh.main(["record", r1, "--label", "x", "--commit", "c", "--version", "bad"] + common)
            self.assertEqual(bh.main(["check", "--history", hist, "--page", page]), 0)
            with open(page, "a", encoding="utf-8") as f:
                f.write("edited by hand\n")
            self.assertEqual(bh.main(["check", "--history", hist, "--page", page]), 1)
            os.remove(page)
            self.assertEqual(bh.main(["check", "--history", hist, "--page", page]), 1)
            with self.assertRaises(SystemExit):
                bh.main(["record", r1, "--label", "x", "--commit", "c", "--rename", "nope"] + common)

    def corpus_rows(self, seconds=3.0, synthetic=True, **router):
        entry = {"board": "synthetic-b-hv30", "file": "synthetic-b-hv30.kicad_pcb", "layers": 2,
                 "classes": [{"name": "HV", "track_width_mm": 0.25, "clearance_mm": 0.2, "patterns": 1}],
                 "rule_floors": ["--class-clearance-um", "HV=3000.0"], "rule_notes": [], "largest_clearance_mm": 3.0,
                 "widest_track_mm": 0.25, "pours": {"zones": 1, "nets": ["GND"]}, "keep_pours": True, "note": "HV on /A"}
        rows = [bench_row("synthetic-b-hv30", 9, 10, seconds, label="hyperroute", corpus="standin", manifest=entry,
                          corpus_source="made up", router=dict({"seconds": seconds, "expansions": 5}, **router)),
                bench_row("plainname", 4, 4, 1.0, label="hyperroute", corpus="standin",
                          manifest=dict(entry, board="plainname", file="plainname.kicad_pcb", note=""))]
        if synthetic:
            for r in rows:
                r["synthetic"] = True
        return rows

    def test_series_are_recorded_and_shown_apart_from_the_demos(self):
        with tempfile.TemporaryDirectory() as d:
            hist, page = os.path.join(d, "history"), os.path.join(d, "page.md")
            demo, run1, run2 = (os.path.join(d, n) for n in ("demo.json", "run1.json", "run2.json"))
            with open(demo, "w") as f:
                json.dump([bench_row("ecc83-pp", 20, 20, 0.1)], f)
            with open(run1, "w") as f:
                json.dump(self.corpus_rows(), f)
            with open(run2, "w") as f:
                json.dump(self.corpus_rows(seconds=180.5, stopped_early=True), f)
            common = ["--history", hist, "--page", page, "--machine", "test box", "--kicad", "10.0.8"]
            self.assertEqual(bh.main(["record", demo, "--label", "v0.1", "--commit", "51b8ab0", "--date", "2026-11-16"] + common), 0)
            with open(page, encoding="utf-8") as f:
                before = f.read()
            self.assertNotIn("Series", before)
            self.assertEqual(before, bh.render(bh.load(hist)))   # no series: the page is what it always was
            # corpus results are refused among the demos, and a series name is a plain folder name
            for bad in ([], ["--series", "../up"], ["--series", "Bad Name"], ["--series", ""]):
                with self.assertRaises(SystemExit), contextlib.redirect_stderr(io.StringIO()) as err:
                    bh.main(["record", run1, "--label", "x", "--commit", "c"] + bad + common)
                self.assertIn("--series NAME" if not bad else "series name", err.getvalue())
            self.assertEqual(sorted(os.listdir(hist)), ["0001_2026-11-16_v0-1_51b8ab0.json"])
            for path, label in ((run1, "stand-in"), (run2, "stand-in again")):
                self.assertEqual(bh.main(["record", path, "--series", "synthetic-hv", "--label", label, "--commit",
                                          "abcdef1", "--date", "2026-11-19"] + common), 0)
            # numbered on its own, in its own folder: the demo records are untouched
            self.assertEqual(sorted(os.listdir(hist)), ["0001_2026-11-16_v0-1_51b8ab0.json", "synthetic-hv"])
            self.assertEqual(sorted(os.listdir(os.path.join(hist, "synthetic-hv"))),
                             ["0001_2026-11-19_stand-in_abcdef1.json", "0002_2026-11-19_stand-in-again_abcdef1.json"])
            self.assertEqual(len(bh.load(hist)), 1)
            entry = bh.load_series(hist)["synthetic-hv"][1]
            self.assertEqual((entry["series"], entry["synthetic"], entry["corpus"]["name"], entry["corpus"]["source"]),
                             ("synthetic-hv", True, "standin", "made up"))
            self.assertEqual([b["board"] for b in entry["corpus"]["boards"]], ["synthetic-b-hv30", "plainname"])
            self.assertTrue(entry["routers"]["hyperroute"][0]["stopped_early"])
            with open(page, encoding="utf-8") as f:
                text = f.read()
            self.assertTrue(text.startswith(before.rstrip("\n")))    # the demos' part is byte for byte the same
            tail = text[len(before.rstrip("\n")):]
            self.assertIn("## Series `synthetic-hv` (synthetic)", tail)
            self.assertIn("### stand-in again (synthetic): 2026-11-19, `abcdef1`", tail)
            self.assertLess(tail.index("### stand-in again (synthetic)"), tail.index("### stand-in (synthetic)"))
            self.assertIn("**hyperroute** (change against stand-in)", tail)
            # the router's own limit is a marked result, not an error
            self.assertIn("| synthetic-b-hv30 | 9/10 | 90.0 | = | 180.5 (limit) | +177.5 | 2 | 10.0 | 0 |", tail)
            self.assertIn("| plainname (synthetic) | 4/4 | 100.0 | = | 1.0 | +0.0 | 2 | 10.0 | 0 |", tail)
            self.assertIn("| plainname (synthetic) | 2 | HV 0.25/0.2 | HV clearance 3 | 3 | 0.25 | 1 (GND), kept | none |", tail)
            self.assertIn("- synthetic-b-hv30: HV on /A", tail)
            self.assertIn("not evidence about any real board", tail)
            # every line of the section that names a board says synthetic
            for line in tail.splitlines():
                if "plainname" in line or "hv30" in line:
                    self.assertIn("synthetic", line)
            self.assertNotIn("plainname", before)
            self.assertNotIn("plainname", text[:text.index("## Series")])   # never in the demo tables
            self.assertEqual(bh.main(["check", "--history", hist, "--page", page]), 0)

    def test_a_series_of_real_boards_is_not_called_synthetic(self):
        with tempfile.TemporaryDirectory() as d:
            hist, page, run = os.path.join(d, "history"), os.path.join(d, "page.md"), os.path.join(d, "run.json")
            with open(run, "w") as f:
                json.dump(self.corpus_rows(synthetic=False), f)
            self.assertEqual(bh.main(["record", run, "--series", "lee-boards", "--label", "first", "--commit", "abcdef1",
                                      "--history", hist, "--page", page, "--machine", "m", "--kicad", "k"]), 0)
            with open(page, encoding="utf-8") as f:
                text = f.read()
            self.assertIn("## Series `lee-boards`\n", text)
            self.assertIn("### first: ", text)
            self.assertIn("| plainname | 4/4 |", text)
            self.assertNotIn("(synthetic)", text)
            self.assertNotIn("SYNTHETIC", text)
            self.assertFalse(bh.load_series(hist)["lee-boards"][0]["synthetic"])
            # plain boards may be filed in a series too (no manifest to show)
            with open(run, "w") as f:
                json.dump([bench_row("ecc83-pp", 20, 20, 0.1)], f)
            self.assertEqual(bh.main(["record", run, "--series", "lee-boards", "--label", "second", "--commit", "abcdef1",
                                      "--history", hist, "--page", page, "--machine", "m", "--kicad", "k"]), 0)
            self.assertNotIn("corpus", bh.load_series(hist)["lee-boards"][1])
            # rows of a corpus mixed with rows of none can't be told apart later: refused
            with open(run, "w") as f:
                json.dump(self.corpus_rows() + [bench_row("ecc83-pp", 20, 20, 0.1)], f)
            with self.assertRaisesRegex(ValueError, "record them apart"):
                bh.record(run, "x", "c", history=hist, series="lee-boards")
            self.assertEqual(bh.load_series(os.path.join(d, "missing")), {})
            os.makedirs(os.path.join(hist, "empty"))
            self.assertEqual(sorted(bh.load_series(hist)), ["lee-boards"])

    def test_a_series_is_all_synthetic_or_all_real(self):
        # Review of #30 (Codex): one synthetic run made the whole series render as synthetic.
        with tempfile.TemporaryDirectory() as d:
            hist, page, run = os.path.join(d, "history"), os.path.join(d, "page.md"), os.path.join(d, "run.json")
            common = ["--history", hist, "--page", page, "--machine", "m", "--kicad", "k", "--commit", "abcdef1"]
            with open(run, "w") as f:
                json.dump(self.corpus_rows(synthetic=False), f)
            self.assertEqual(bh.main(["record", run, "--series", "s", "--label", "real"] + common), 0)
            with open(run, "w") as f:
                json.dump(self.corpus_rows(), f)
            with self.assertRaisesRegex(ValueError, "holds real-board runs \\(real\\); these results are synthetic"):
                bh.record(run, "syn", "c", history=hist, series="s")
            self.assertEqual(len(bh.load_series(hist)["s"]), 1)
            # a series mixed before this was refused renders each run as what it is
            real = bh.load_series(hist)["s"][0]
            syn = dict(real, label="syn", synthetic=True, corpus=dict(real["corpus"], synthetic=True))
            text = "\n".join(bh.series_section("s", [real, syn]))
            self.assertIn("## Series `s` (some runs synthetic)", text)
            self.assertIn("### syn (synthetic):", text)
            self.assertIn("### real: ", text)
            real_part = text[text.index("### real: "):]
            self.assertNotIn("(synthetic)", real_part)

    def test_limit_mark(self):
        self.assertEqual(bh.time_cell({"seconds": 180.04, "stopped_early": True}), "180.0 (limit)")
        self.assertEqual(bh.time_cell({"seconds": 600.0, "stopped_early": True, "timed_out": True}), "600.0 (cap)")
        self.assertNotIn("stopped_early", bh.condense(bench_row("a", 1, 1, 0.1, router={"stopped_early": False})))
        self.assertIsNone(bh.corpus_of([bench_row("a", 1, 1, 0.1)]))

    def test_a_record_is_of_one_corpus(self):
        # Review of #30: rows of a real and a synthetic corpus in one file were all marked synthetic
        # and filed under the first corpus's name.
        rows = self.corpus_rows()
        self.assertEqual(bh.corpus_of(rows)["name"], "standin")
        with self.assertRaisesRegex(ValueError, r"more than one corpus \(lee-boards, standin\)"):
            bh.corpus_of([rows[0], dict(rows[1], corpus="lee-boards")])
        with self.assertRaisesRegex(ValueError, r"more than one corpus \(made up, other source\)"):
            bh.corpus_of([rows[0], dict(rows[1], corpus_source="other source")])
        with self.assertRaisesRegex(ValueError, "some rows of the corpus standin are synthetic and some are not"):
            bh.corpus_of([rows[0], dict(rows[1], synthetic=False)])
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, "r.json")
            with open(path, "w") as f:
                json.dump([rows[0], dict(rows[1], corpus="lee-boards", synthetic=False)], f)
            with self.assertRaisesRegex(ValueError, "more than one corpus"):
                bh.record(path, "x", "abcdef0", series="mixed", history=os.path.join(d, "h"))
            self.assertFalse(os.path.exists(os.path.join(d, "h")))  # nothing was filed

    def test_empty_history_renders(self):
        with tempfile.TemporaryDirectory() as d:
            text = bh.render(bh.load(os.path.join(d, "missing")))
            self.assertIn("# Benchmark history", text)
            self.assertNotIn("by version", text)

    def test_machine_and_kicad_probes(self):
        self.assertIn("logical CPUs", bh.machine_description())
        v = bh.kicad_version()
        self.assertTrue(v is None or isinstance(v, str))

    def test_committed_page_is_up_to_date(self):
        """docs/BENCHMARK_HISTORY.md must be regenerated whenever bench/history changes."""
        with open(bh.PAGE, encoding="utf-8", newline="") as f:
            self.assertEqual(f.read(), bh.report(),
                             "run: python3 tools/bench_history.py report")

    def test_machine_description_reads_the_processor_name_on_windows(self):
        """Plan item 35: the PC's record names its processor from the registry, as /proc/cpuinfo
        names it on Linux (run here with the registry stood in for)."""
        class Key:
            def __enter__(self):
                return self

            def __exit__(self, *a):
                return False

        class Winreg:
            HKEY_LOCAL_MACHINE = "HKLM"
            name = "  AMD Ryzen 9 9950X3D2 16-Core Processor  "
            opened = []

            @classmethod
            def OpenKey(cls, root, path):
                cls.opened.append((root, path))
                if cls.name is None:
                    raise OSError("no such key")
                return Key()

            @classmethod
            def QueryValueEx(cls, key, value):
                return cls.name, 1
        with mock.patch.object(bh.os, "name", "nt"), mock.patch.dict(sys.modules, {"winreg": Winreg}), \
                mock.patch.object(bh.platform, "processor", return_value="AMD64 Family 26"):
            self.assertTrue(bh.machine_description().endswith(", AMD Ryzen 9 9950X3D2 16-Core Processor"))
            self.assertEqual(Winreg.opened[0], ("HKLM", r"HARDWARE\DESCRIPTION\System\CentralProcessor\0"))
            for unusable in ("   ", None):  # an empty name, or no key: what the platform says stands
                Winreg.name = unusable
                self.assertTrue(bh.machine_description().endswith(", AMD64 Family 26"))

    def test_pc_series_filing_rendering_and_baseline_selection(self):
        """Plan item 35 / decision 29: PC records file in bench/history/pc/, render apart from
        cloud records without comparing their seconds, and FULL_BASELINES follows the PC series
        once it holds a default-settings 8-demo record."""
        with tempfile.TemporaryDirectory() as d:
            hist, page = os.path.join(d, "history"), os.path.join(d, "page.md")
            cloud_run = os.path.join(d, "cloud.json")
            pc_run = os.path.join(d, "pc.json")
            pc_opt_run = os.path.join(d, "pc_opt.json")
            pc_bad_run = os.path.join(d, "pc_bad.json")
            base_rows = [
                bench_row(b, v["kicad"], v["kicad"], v["seconds"],
                          router={"seconds": v["seconds"], "expansions": v["expansions"]})
                for b, v in ci_regression.FULL_BASELINES.items()
            ]
            pc_rows = [
                bench_row(b, v["kicad"], v["kicad"], max(0.05, round(v["seconds"] / 2.0, 2)),
                          router={"seconds": max(0.05, round(v["seconds"] / 2.0, 2)), "expansions": v["expansions"]})
                for b, v in ci_regression.FULL_BASELINES.items()
            ]
            bad_rows = [dict(r) for r in pc_rows]
            bad_rows[0] = bench_row(
                bad_rows[0]["board"], bad_rows[0]["score"]["routed"], bad_rows[0]["score"]["connections"], 0.1,
                router={"seconds": 0.1, "expansions": bad_rows[0]["router"]["expansions"] + 99},
            )
            for path, rows in ((cloud_run, base_rows), (pc_run, pc_rows), (pc_opt_run, pc_rows), (pc_bad_run, bad_rows)):
                with open(path, "w", encoding="utf-8") as f:
                    json.dump(rows, f)
            common = ["--history", hist, "--page", page, "--kicad", "10.0.8"]
            # Before any PC record exists, baseline_record follows the root cloud records.
            self.assertEqual(bh.main(["record", cloud_run, "--label", "cloud-1", "--commit", "1111111",
                                      "--date", "2026-11-20", "--machine", "2-core VM",
                                      "--settings", "all threads"] + common), 0)
            name, rec = ci_regression.baseline_record(hist, ci_regression.FULL_BASELINES)
            self.assertTrue(name.startswith("0001_"), name)
            self.assertEqual(ci_regression.record_problems(rec, ci_regression.FULL_BASELINES), [])
            # A non-default PC record (--escape-planner) is filed in pc/ but does not become the default baseline.
            self.assertEqual(bh.main(["record", pc_opt_run, "--series", "pc", "--label", "pc-planner",
                                      "--commit", "2222222", "--date", "2026-11-21",
                                      "--machine", "9950X3D2", "--compiler", "Clang 23.1.6",
                                      "--settings", "all threads, --escape-planner"] + common), 0)
            name, _ = ci_regression.baseline_record(hist, ci_regression.FULL_BASELINES)
            self.assertTrue(name.startswith("0001_"), name)
            # Once a default-settings PC record exists, baseline_record switches to pc/.
            self.assertEqual(bh.main(["record", pc_run, "--series", "pc", "--label", "pc-1",
                                      "--commit", "3333333", "--date", "2026-11-21",
                                      "--machine", "9950X3D2", "--compiler", "Clang 23.1.6",
                                      "--settings", "all threads (32), pours stripped"] + common), 0)
            self.assertEqual(len([n for n in os.listdir(hist) if n.endswith(".json")]), 1)
            self.assertEqual(len([n for n in os.listdir(os.path.join(hist, "pc")) if n.endswith(".json")]), 2)
            name, rec = ci_regression.baseline_record(hist, ci_regression.FULL_BASELINES)
            self.assertTrue(name.startswith("pc/0002_"), name)
            self.assertEqual(rec["compiler"], "Clang 23.1.6")
            self.assertEqual(ci_regression.record_problems(rec, ci_regression.FULL_BASELINES), [])
            # Rendered page holds both cloud and PC sections, shows compiler, and passes check.
            with open(page, encoding="utf-8") as f:
                text = f.read()
            self.assertIn("## Series `pc`", text)
            self.assertIn("### hyperroute by version (pc)", text)
            self.assertIn("### Router time per board (s) (pc)", text)
            self.assertIn("Clang 23.1.6", text)
            self.assertIn("never compared with the cloud records above", text)
            self.assertEqual(bh.main(["check", "--history", hist, "--page", page]), 0)
            # A newer PC record with changed expansions fails record_problems against FULL_BASELINES.
            self.assertEqual(bh.main(["record", pc_bad_run, "--series", "pc", "--label", "pc-2",
                                      "--commit", "4444444", "--date", "2026-11-22",
                                      "--machine", "9950X3D2", "--compiler", "Clang 23.1.6",
                                      "--settings", "all threads (32)"] + common), 0)
            name, rec = ci_regression.baseline_record(hist, ci_regression.FULL_BASELINES)
            self.assertTrue(name.startswith("pc/0003_"), name)
            self.assertTrue(ci_regression.record_problems(rec, ci_regression.FULL_BASELINES))


class TestABBench(unittest.TestCase):
    """Plan item 35: cross-platform interleaved A/B harness (tools/ab_bench.py)."""

    def test_m2_large_pages_need_full_coverage_for_all_eligible_blocks(self):
        check = ab_bench._check_pages
        check({"requested": False, "status": "off"}, False)
        array = dict(name="grid", blocks=2, large_blocks=1, bytes=4300, large_bytes=4096, refused=0)
        pages = dict(requested=True, status="ok", page_bytes=4096, bytes=4300, large_bytes=4096,
                     arrays=[array], events=[dict(bytes=4096, large_granted=True)], first_refusal=None)
        check(pages, True)
        with self.assertRaises(ValueError):
            check(pages, False)
        for bad in (None, {}, dict(pages, status="unsupported"), dict(pages, first_refusal={}),
                    {k: v for k, v in pages.items() if k != "first_refusal"},
                    dict(pages, events=[]), dict(pages, events=[dict(bytes=4096, large_granted=False)]),
                    dict(pages, page_bytes=0), dict(pages, arrays=[{}]), dict(pages, arrays=None),
                    dict(pages, arrays=[dict(array, refused=1)]),
                    dict(pages, arrays=[dict(array, bytes=8192)], bytes=8192)):
            with self.subTest(pages=bad), self.assertRaises(ValueError):
                check(bad, True)

    def test_m2_power_and_sleep_checks(self):
        plan = "8c5e7fda-e8bf-4a96-9a85-a6e23a8c635c"
        values = " 0x0 0xffffffff 0x1 0x00000000 0x0000abcd"
        sleep = (plan + "\n29f6c1db-86da-48c5-9fdb-f2b67b1f44da" + values
                 + "\n9d7815a6-7ee4-497e-8888-515a05f02364" + values)
        kernel = mock.Mock()
        def ac(ptr):
            ptr._obj[0] = 1
            return True

        def memory(ptr, size):
            info = ptr._obj
            info.physical, info.commit, info.page_size = 10, 5, 4096
            return True

        kernel.GetSystemPowerStatus.side_effect = ac
        kernel.K32GetPerformanceInfo.side_effect = memory
        kernel.GetTickCount64.return_value = 1000
        kernel.QueryUnbiasedInterruptTime.side_effect = lambda ptr: setattr(ptr._obj, "value", 10**7) or True
        kernel.SetThreadExecutionState.return_value = 0x80000000
        with mock.patch.object(ab_bench, "_win_kernel32", return_value=kernel), \
                mock.patch.object(ab_bench, "_command_text") as command, mock.patch.object(os, "name", "nt"):
            command.side_effect = [plan, sleep]
            self.assertTrue(ab_bench._power_state()["ac"])
            self.assertEqual(ab_bench._memory_state()["commit_fraction"], 0.5)
            self.assertEqual(ab_bench._clocks()[1], 1)
            for bad in (["unknown"], [plan, ""], [plan, sleep.replace("0x00000000", "0x1")],
                        [plan, sleep.split("9d7815a6")[0]]):
                command.side_effect = bad
                with self.assertRaises(ValueError):
                    ab_bench._power_state()
            kernel.GetSystemPowerStatus.side_effect = None
            command.side_effect = [plan, sleep]
            with self.assertRaisesRegex(ValueError, "AC power"):
                ab_bench._power_state()
            command.side_effect = ['"other.exe","1"', '"CL.exe","2"', ""]
            ab_bench._check_slot(["hr.exe"])
            for _ in range(2):
                with self.assertRaises(ValueError):
                    ab_bench._check_slot([])
            with mock.patch.object(ab_bench, "_power_state", side_effect=[{"plan": 1}, {"plan": 2}]):
                with self.assertRaisesRegex(ValueError, "changed"), ab_bench._timing_guard({}):
                    pass
            self.assertEqual(kernel.SetThreadExecutionState.call_args_list,
                             [mock.call(0x80000001), mock.call(0x80000000)])
            with mock.patch.object(ab_bench, "_clocks", return_value=(10, 7)):
                with self.assertRaisesRegex(ValueError, "Sleep"):
                    ab_bench._drift((0, 0))

    def test_m2_rejects_mixed_modes_and_bad_warmup(self):
        with tempfile.TemporaryDirectory() as d:
            variants = [("A", "hr", []), ("B", "hr", ["--large-pages"])]
            boards = [("test", "test.dsn", [])]
            with self.assertRaisesRegex(ValueError, "same page mode"):
                ab_bench.run_benchmark(variants, boards, 3, d)
            with self.assertRaisesRegex(ValueError, "Warm-up failed"):
                ab_bench.run_benchmark(variants[:1], boards, 3, d, warmup=1,
                                       runner=lambda *args: (1, 0, 0, "error"))
            for flags in (["--warmup", "-1"], ["--idle", "--warmup", "0"], ["--idle", "--rounds", "2"]):
                with self.assertRaises(SystemExit), contextlib.redirect_stderr(io.StringIO()):
                    ab_bench.main(flags)

    def test_m2_rejects_an_early_stop_even_with_a_session(self):
        def result(variant, exe, args, board, dsn, rules, out, index, **kwargs):
            return dict(board=board, variant=variant, round=index + 1, session_sha256="abc",
                        expansions=100, connections_routed=1, wall_s=2 if variant == "a" else 1,
                        stopped_early=variant == "b" and index == 1)

        with tempfile.TemporaryDirectory() as d:
            dsn = os.path.join(d, "test.dsn")
            with open(dsn, "w") as f:
                f.write("(pcb test)")
            with mock.patch.object(ab_bench, "run_once", side_effect=result), \
                    mock.patch.object(ab_bench, "_clocks", return_value=(10, 10)), \
                    mock.patch.object(ab_bench, "_timing_guard", return_value=contextlib.nullcontext()), \
                    mock.patch.object(ab_bench, "_check_slot"), contextlib.redirect_stdout(io.StringIO()), \
                    contextlib.redirect_stderr(io.StringIO()):
                rc = ab_bench.main(["--variant", "a=hr", "--variant", "b=hr", "--idle", "--out", d, dsn],
                                   runner=mock.Mock())
            with open(os.path.join(d, "summary.json"), encoding="utf-8") as f:
                data = json.load(f)
            self.assertEqual(rc, 1)
            self.assertFalse(data["timing"]["valid"])
            self.assertIn("stopped early", data["failures"][0])
            self.assertIsNone(data["boards"]["test"]["comparisons"]["b"]["ratio"])

    def test_m2_invalidates_results_after_a_power_change(self):
        with tempfile.TemporaryDirectory() as d:
            dsn = os.path.join(d, "test.dsn")
            with open(dsn, "w") as f:
                f.write("(pcb test)")
            row = {"wall_s": 1, "session_sha256": "abc", "expansions": 1, "connections_routed": 1}
            kernel = mock.Mock()
            with mock.patch.object(ab_bench, "_win_kernel32", return_value=kernel), \
                    mock.patch.object(ab_bench, "_power_state", side_effect=[{"plan": 1}, {"plan": 2}]), \
                    mock.patch.object(ab_bench, "_check_slot") as slot, \
                    mock.patch.object(ab_bench, "_clocks", return_value=(10, 10)), \
                    mock.patch.object(ab_bench, "run_once", side_effect=lambda v, *a, **kw: dict(
                        row, board="test", variant=v, wall_s=1 if v == "a" else 2)) as run, \
                    mock.patch.object(os, "name", "nt"), contextlib.redirect_stdout(io.StringIO()), \
                    contextlib.redirect_stderr(io.StringIO()):
                rc = ab_bench.main(["--variant", "a=hr", "--variant", "b=hr", "--idle", "--warmup", "2",
                                    "--out", d, "--machine", "test", dsn], runner=mock.Mock())
            self.assertEqual(rc, 1)
            self.assertEqual(run.call_count, 10)
            self.assertEqual(slot.call_count, 20)
            with open(os.path.join(d, "summary.json"), encoding="utf-8") as f:
                data = json.load(f)
            self.assertEqual(len(data["runs"]), 6)
            self.assertFalse(data["timing"]["valid"])
            self.assertIn("changed", data["failures"][0])
            self.assertIsNone(data["boards"]["test"]["comparisons"]["b"]["ratio"])

    def test_rotation_gives_every_variant_every_position(self):
        vs = ["a", "b", "c"]
        seen_pos = {v: set() for v in vs}
        for r in range(len(vs)):
            order = ab_bench.rotate_variants(vs, r)
            self.assertEqual(sorted(order), vs)
            for pos, v in enumerate(order):
                seen_pos[v].add(pos)
        for v in vs:
            self.assertEqual(seen_pos[v], {0, 1, 2})
        self.assertEqual(ab_bench.rotate_variants([], 0), [])

    def test_parse_variant(self):
        self.assertEqual(ab_bench.parse_variant("base=C:\\build\\hyperroute.exe"),
                         ("base", "C:\\build\\hyperroute.exe", []))
        self.assertEqual(ab_bench.parse_variant("esc=/opt/hr::--escape-planner --threads 4"),
                         ("esc", "/opt/hr", ["--escape-planner", "--threads", "4"]))
        # Windows path separators in variant arguments must be preserved (not stripped as POSIX escapes).
        self.assertEqual(
            ab_bench.parse_variant(
                r'opt=C:\build\hyperroute.exe::--cancel-file C:\bench\stop --log "C:\my dir\out.txt"',
                windows=True,
            ),
            ("opt", r"C:\build\hyperroute.exe", ["--cancel-file", r"C:\bench\stop", "--log", r"C:\my dir\out.txt"]),
        )
        for bad in ("noequals", "=path", "name=", "name=::--flag"):
            with self.assertRaises(ValueError):
                ab_bench.parse_variant(bad)

    def test_session_hash_ignores_only_filename_lines(self):
        with tempfile.TemporaryDirectory() as d:
            s1 = os.path.join(d, "a.ses")
            s2 = os.path.join(d, "b.ses")
            s3 = os.path.join(d, "c.ses")
            body = "  (routes\n    (resolution um 10)\n    (network_out (net N1 (wire (path F.Cu 250 0 0 100 0))))\n  )\n)\n"
            with open(s1, "wb") as f:
                f.write(b'(session "dir1/a.ses"\n  (base_design "dir1/a.dsn")\n' + body.encode())
            with open(s2, "wb") as f:
                f.write(b'(session "dir2/sub/b.ses"\n  (base_design "other/b.dsn")\n' + body.encode())
            with open(s3, "wb") as f:
                f.write(b'(session "dir1/a.ses"\n  (base_design "dir1/a.dsn")\n' +
                        body.replace("100 0", "101 0").encode())
            self.assertEqual(ab_bench.session_hash(s1), ab_bench.session_hash(s2))
            self.assertNotEqual(ab_bench.session_hash(s1), ab_bench.session_hash(s3))
            # Only a line that starts with one of the two headers is left out: the same words
            # further along a line, or a line that merely begins like them, still count.
            s4, s5 = os.path.join(d, "d.ses"), os.path.join(d, "e.ses")
            with open(s4, "wb") as f:
                f.write(b'(session "x")\n  (routes (comment "(session a)"))\n(sessions 1)\n')
            with open(s5, "wb") as f:
                f.write(b'(session "y")\n  (routes (comment "(session b)"))\n(sessions 1)\n')
            self.assertNotEqual(ab_bench.session_hash(s4), ab_bench.session_hash(s5))
            with open(s5, "wb") as f:
                f.write(b'(session "y")\n  (routes (comment "(session a)"))\n(sessions 2)\n')
            self.assertNotEqual(ab_bench.session_hash(s4), ab_bench.session_hash(s5))

    def test_compare_ranges(self):
        def st(lo, hi, runs=3, failures=0):
            return {"wall_min": lo, "wall_max": hi, "wall_median": (lo + hi) / 2, "runs": runs, "failures": failures}
        base = st(10.0, 12.0)
        # Disjoint faster and slower.
        self.assertEqual(ab_bench.compare_ranges(base, st(8.0, 9.5)), "faster")
        self.assertEqual(ab_bench.compare_ranges(base, st(12.5, 14.0)), "slower")
        # Touching boundary and overlapping inside the range are both "not resolved".
        self.assertEqual(ab_bench.compare_ranges(base, st(8.0, 10.0)), "not resolved")
        self.assertEqual(ab_bench.compare_ranges(base, st(12.0, 14.0)), "not resolved")
        self.assertEqual(ab_bench.compare_ranges(base, st(10.5, 11.5)), "not resolved")
        self.assertEqual(ab_bench.compare_ranges(base, st(8.0, 9.0, failures=1)), "error")
        self.assertEqual(ab_bench.compare_ranges(None, base), "error")
        self.assertEqual(ab_bench.compare_ranges(base, {"runs": 3, "failures": 0}), "error")  # no good run
        # Fewer than three good runs on either side resolve nothing, however far apart they are.
        self.assertEqual(ab_bench.MIN_RUNS_FOR_VERDICT, 3)
        for runs in (0, 1, 2):
            self.assertEqual(ab_bench.compare_ranges(base, st(1.0, 1.0, runs=runs)), "not resolved")
            self.assertEqual(ab_bench.compare_ranges(st(10.0, 12.0, runs=runs), st(1.0, 2.0)), "not resolved")
        self.assertEqual(ab_bench.compare_ranges(base, {"wall_min": 1.0, "wall_max": 2.0, "failures": 0}),
                         "not resolved")  # a count that is not there is not three

    def test_route_identity_ignores_phase_memory_and_scheduling(self):
        rows = [dict(board="b", variant=name, round=1, returncode=0, wall_s=1.0,
                     connections_routed=5, expansions=100, session_sha256="same",
                     phases=[dict(phase="repair", seconds=i / 10, pool_tasks=i, pool_stolen=i,
                                  worker_busy_seconds=[i / 10], memory=dict(peak_working_set_bytes=i * 4096))])
                for i, name in enumerate(("a", "b"), 1)]
        self.assertEqual(ab_bench.summarize(rows, ["a", "b"], ["b"])["differences"], [])
        rows[1]["expansions"] += 1
        self.assertTrue(ab_bench.summarize(rows, ["a", "b"], ["b"])["differences"])

    def test_summarize_medians_ranges_and_differences(self):
        def row(board, variant, rnd, wall, sha="h", exp=100, routed=5, cpu=None, error=None):
            r = {"round": rnd, "board": board, "variant": variant, "returncode": 0, "wall_s": wall, "cpu_s": cpu}
            if error:
                r["error"] = error
            else:
                r.update(session_sha256=sha, expansions=exp, connections_routed=routed)
            return r
        runs = [row("same", "a", i + 1, w, cpu=w / 2) for i, w in enumerate((3.0, 1.0, 2.0))]
        runs += [row("same", "b", i + 1, w) for i, w in enumerate((0.5, 0.7, 0.6))]
        # Two variants that each agree with themselves and not with each other.
        runs += [row("apart", "a", i + 1, 1.0) for i in range(3)]
        runs += [row("apart", "b", i + 1, 1.0, sha="other", exp=101) for i in range(3)]
        # One variant that differs between its own runs.
        runs += [row("shaky", "a", i + 1, 1.0) for i in range(3)]
        runs += [row("shaky", "b", i + 1, 1.0, sha="h" if i else "h2") for i in range(3)]
        # The same session and expansions, another routed count.
        runs += [row("count", "a", i + 1, 1.0) for i in range(3)]
        runs += [row("count", "b", i + 1, 1.0, routed=4) for i in range(3)]
        # A failed run, and a variant with no good run at all.
        runs += [row("broke", "a", i + 1, 1.0) for i in range(3)]
        runs += [row("broke", "b", i + 1, 1.0, error="exit 1: boom") for i in range(3)]
        s = ab_bench.summarize(runs, ["a", "b"], ["same", "apart", "shaky", "count", "broke"])
        a, b = s["boards"]["same"]["variants"]["a"], s["boards"]["same"]["variants"]["b"]
        self.assertEqual((a["wall_median"], a["wall_min"], a["wall_max"], a["runs"], a["failures"]), (2.0, 1.0, 3.0, 3, 0))
        self.assertEqual((a["cpu_median"], a["cpu_min"], a["cpu_max"]), (1.0, 0.5, 1.5))
        self.assertNotIn("cpu_median", b)  # no processor time was measured for it
        self.assertEqual(s["boards"]["same"]["comparisons"]["b"], {"ratio": round(2.0 / 0.6, 3), "verdict": "faster"})
        self.assertTrue(s["boards"]["same"]["sessions_match"] and s["boards"]["same"]["expansions_match"])
        self.assertTrue(a["self_consistent"] and b["self_consistent"])
        self.assertEqual(s["boards"]["same"]["unstable_variants"], [])
        apart = s["boards"]["apart"]
        self.assertFalse(apart["sessions_match"] or apart["expansions_match"])
        self.assertEqual(apart["unstable_variants"], [])  # each variant agrees with itself
        shaky = s["boards"]["shaky"]
        self.assertFalse(shaky["sessions_match"])
        self.assertTrue(shaky["expansions_match"])
        self.assertEqual(shaky["unstable_variants"], ["b"])
        self.assertFalse(shaky["variants"]["b"]["self_consistent"])
        self.assertTrue(shaky["variants"]["a"]["self_consistent"])
        self.assertTrue(s["boards"]["count"]["sessions_match"])
        self.assertFalse(s["boards"]["count"]["expansions_match"])
        broke = s["boards"]["broke"]
        self.assertEqual(broke["variants"]["b"], {"runs": 3, "failures": 3})
        self.assertEqual(broke["comparisons"]["b"], {"ratio": None, "verdict": "error"})
        self.assertFalse(broke["sessions_match"] or broke["expansions_match"])
        self.assertEqual(s["failures"], ["broke (b, r%d): exit 1: boom" % i for i in (1, 2, 3)])
        # A failure is a failure and not also a difference; the rest are named once each.
        self.assertEqual(s["differences"], ["apart: the variants' sessions differ",
                                            "apart: the variants' expansions or routed counts differ",
                                            "shaky (b): its own runs differ from one another",
                                            "count: the variants' expansions or routed counts differ"])
        table = ab_bench.format_table(s)
        self.assertIn("| same | 2.00 [1.00..3.00] | 0.60 [0.50..0.70] | 3.33x (faster) | same | same |", table)
        self.assertIn("| apart | 1.00 [1.00..1.00] | 1.00 [1.00..1.00] | 1.00x (not resolved) | DIFF | DIFF |", table)
        self.assertIn("| DIFF (within b) | same |", table)
        self.assertIn("| broke | 1.00 [1.00..1.00] | error | - (error) | DIFF | DIFF |", table)
        table.encode("ascii")  # nothing a console's code page could refuse
        # Three variants: each is judged against the first.
        three = [row("x", v, i + 1, w) for v, w in (("a", 5.0), ("b", 2.0), ("c", 9.0)) for i in range(3)]
        s3 = ab_bench.summarize(three, ["a", "b", "c"], ["x"])
        self.assertEqual(s3["boards"]["x"]["comparisons"], {"b": {"ratio": 2.5, "verdict": "faster"},
                                                           "c": {"ratio": round(5 / 9, 3), "verdict": "slower"}})
        self.assertIn("| board | a (s) | b (s) | b vs a | c (s) | c vs a | session | exp |", ab_bench.format_table(s3))

    def test_run_once_rows(self):
        with tempfile.TemporaryDirectory() as d:
            seen = []

            def writes(report, session=b"(session s)\n(routes)\n"):
                def runner(cmd, timeout):
                    seen.append((cmd, timeout))
                    if session is not None:
                        with open(cmd[cmd.index("--output") + 1], "wb") as f:
                            f.write(session)
                    if report is not None:
                        with open(cmd[cmd.index("--report") + 1], "w", encoding="utf-8") as f:
                            f.write(report)
                    return 0, 1.23456, 0.98765, ""
                return runner
            good = json.dumps({"seconds": 1.2, "expansions": 7, "searches": 2, "connections_routed": 3,
                               "connections": 4, "stopped_early": False, "work": {"w": 1}, "phases": [{"p": 1}]})
            row = ab_bench.run_once("v", "exe", ["--x"], "brd", "in.dsn", ["--rule", "1"], d, 1, timeout=9,
                                    runner=writes(good))
            cmd, timeout = seen[-1]
            self.assertEqual(timeout, 9)
            run_dir = os.path.join(d, "r2_v")  # the round is counted from 1 in names and rows
            self.assertEqual(cmd, ["exe", "--input", "in.dsn", "--output", os.path.join(run_dir, "brd.ses"),
                                   "--report", os.path.join(run_dir, "brd.json"), "--rule", "1", "--x"])
            self.assertEqual({k: row[k] for k in ("round", "board", "variant", "returncode", "wall_s", "cpu_s",
                                                  "router_seconds", "expansions", "searches", "connections_routed",
                                                  "connections", "stopped_early", "work", "phases")},
                             {"round": 2, "board": "brd", "variant": "v", "returncode": 0, "wall_s": 1.2346,
                              "cpu_s": 0.9877, "router_seconds": 1.2, "expansions": 7, "searches": 2,
                              "connections_routed": 3, "connections": 4, "stopped_early": False,
                              "work": {"w": 1}, "phases": [{"p": 1}]})
            self.assertEqual(row["session_sha256"], ab_bench.session_hash(os.path.join(run_dir, "brd.ses")))
            self.assertNotIn("error", row)
            # A router that says it succeeded and left no report, a broken one, or no session.
            for runner in (writes(None), writes("{not json"), writes("[]"), writes(good, session=None)):
                with tempfile.TemporaryDirectory() as d2:
                    bad = ab_bench.run_once("v", "exe", [], "brd", "in.dsn", [], d2, 0, runner=runner)
                    self.assertTrue(bad["error"].startswith("missing or invalid output: "), bad)
                    self.assertNotIn("session_sha256", bad)
            bad = ab_bench.run_once("v", "exe", ["--large-pages"], "brd", "in.dsn", [], d, 0,
                                    runner=writes(good))
            self.assertIn("large page report", bad["error"])
            large = dict(requested=True, status="ok", first_refusal=None, page_bytes=4096, bytes=4096,
                         large_bytes=4096, events=[dict(bytes=4096, large_granted=True)],
                         arrays=[dict(name="grid", bytes=4096, large_bytes=4096, blocks=1, large_blocks=1, refused=0)])
            with mock.patch.object(os, "name", "nt"), mock.patch.object(ab_bench, "_check_slot"), \
                    mock.patch.object(ab_bench, "_memory_state", return_value={"uptime_s": 10}), \
                    mock.patch.object(ab_bench, "_clocks", return_value=(10, 10)):
                rows = ab_bench.run_benchmark([("a", "hr", [])], [("brd", "in.dsn", [])], 1, d,
                                             common_args=["--large-pages"], idle=True,
                                             runner=writes(json.dumps(dict(json.loads(good), large_pages=large))))
            self.assertEqual(rows[0]["memory"], {"uptime_s": 10})
            self.assertEqual(rows[0]["large_pages"]["backing_ratio_eligible"], 1)
            # A folder used before: a run that exits 0 and writes nothing (a variant given
            # --version, say) is not credited with the earlier run's session and report.
            row = ab_bench.run_once("v", "exe", [], "brd", "in.dsn", [], d, 1, runner=writes(good))
            self.assertNotIn("error", row)
            again = ab_bench.run_once("v", "exe", [], "brd", "in.dsn", [], d, 1,
                                      runner=lambda cmd, timeout: (0, 0.001, 0.001, ""))
            self.assertTrue(again["error"].startswith("missing or invalid output: "), again)
            self.assertNotIn("expansions", again)
            self.assertFalse(os.path.exists(os.path.join(run_dir, "brd.ses")))
            self.assertFalse(os.path.exists(os.path.join(run_dir, "brd.json")))
            # A timeout and a crash, with the end of what the router said.
            timed = ab_bench.run_once("v", "exe", [], "brd", "in.dsn", [], d, 0,
                                      runner=lambda cmd, timeout: (None, 5.0, None, "timeout"))
            self.assertEqual((timed["error"], timed["returncode"], timed["cpu_s"]), ("timeout", None, None))
            crashed = ab_bench.run_once("v", "exe", [], "brd", "in.dsn", [], d, 0,
                                        runner=lambda cmd, timeout: (-11, 0.1, 0.1, " segfault \n"))
            self.assertEqual(crashed["error"], "exit -11: segfault")

    def test_run_process_real_child_and_timeout(self):
        rc, wall, cpu, err = ab_bench.run_process([sys.executable, "-c", "import sys; sys.exit(2)"], timeout=10)
        self.assertEqual(rc, 2)
        self.assertGreaterEqual(wall, 0.0)
        self.assertIsNotNone(cpu)
        self.assertGreaterEqual(cpu, 0.0)
        self.assertEqual(err, "")
        rc_to, wall_to, cpu_to, err_to = ab_bench.run_process(
            [sys.executable, "-c", "import time; time.sleep(5)"], timeout=0.2)
        self.assertIsNone(rc_to)
        self.assertIsNone(cpu_to)
        self.assertEqual(err_to, "timeout")
        self.assertGreaterEqual(wall_to, 0.1)
        self.assertLess(wall_to, 4.5, "the child was killed at the timeout, not waited for")
        # What the child writes to its error stream comes back, its end only; its output is dropped.
        rc, _, _, err = ab_bench.run_process(
            [sys.executable, "-c", "import sys; print('out'); sys.stderr.write('x' * 500 + 'END'); sys.exit(3)"],
            timeout=10)
        self.assertEqual((rc, len(err), err[-3:]), (3, 400, "END"))
        # Processor time is the child's own: a child that spins for a while shows it, one that sleeps does not.
        _, wall, cpu, _ = ab_bench.run_process(
            [sys.executable, "-c", "import time\nwhile time.process_time() < 0.3: pass"], timeout=60)
        self.assertGreaterEqual(cpu, 0.25)
        self.assertLess(cpu, wall + 0.2)
        _, wall, cpu, _ = ab_bench.run_process([sys.executable, "-c", "import time; time.sleep(0.5)"], timeout=60)
        self.assertLess(cpu, wall, "a sleeping child's wall time is not its processor time")
        # A program that cannot be started is a failed run with a reason, not a traceback.
        rc, wall, cpu, err = ab_bench.run_process([os.path.join(tempfile.gettempdir(), "hr-no-such-router")], timeout=5)
        self.assertEqual(rc, ab_bench.NOT_STARTED)
        self.assertNotIn(rc, (0, 2))
        self.assertIsNone(cpu)
        self.assertTrue(err.startswith("could not start: "), err)

    def test_terminate_child_fallbacks(self):
        class Proc:
            pid = 4242

            def __init__(self, communicate_error=None):
                self.calls, self.communicate_error = [], communicate_error

            def kill(self):
                self.calls.append("kill")
                raise OSError("already gone")

            def communicate(self):
                self.calls.append("communicate")
                if self.communicate_error:
                    raise self.communicate_error

            def wait(self):
                self.calls.append("wait")
        # POSIX: the group cannot be signalled (gone, or not ours), so the process itself is
        # killed; that failing too is not an error. A communicate() that is interrupted still reaps.
        with mock.patch.object(ab_bench.os, "name", "posix"), \
                mock.patch.object(ab_bench.signal, "SIGKILL", 9, create=True), \
                mock.patch.object(ab_bench.os, "killpg", side_effect=ProcessLookupError(), create=True) as killpg:
            p = Proc()
            ab_bench._terminate_child(p)
            self.assertEqual(p.calls, ["kill", "communicate"])
            killpg.assert_called_once_with(4242, ab_bench.signal.SIGKILL)
            p = Proc(communicate_error=KeyboardInterrupt())
            ab_bench._terminate_child(p)
            self.assertEqual(p.calls, ["kill", "communicate", "wait"])
        with mock.patch.object(ab_bench.os, "name", "posix"), \
                mock.patch.object(ab_bench.signal, "SIGKILL", 9, create=True), \
                mock.patch.object(ab_bench.os, "killpg", create=True) as killpg:
            p = Proc()
            ab_bench._terminate_child(p)
            self.assertEqual(p.calls, ["communicate"])  # the group was killed: nothing else to kill
            killpg.assert_called_once_with(4242, 9)
        # The signalling goes through the round trip's helper (AGENTS.md: every caller of killpg does).
        with mock.patch.object(ab_bench.os, "name", "posix"), \
                mock.patch.object(ab_bench.signal, "SIGKILL", 9, create=True), \
                mock.patch.object(ab_bench, "_signal_group", return_value=False) as helper:
            p = Proc()
            ab_bench._terminate_child(p)
            helper.assert_called_once_with(4242, 9)
            self.assertEqual(p.calls, ["kill", "communicate"])

    def test_windows_branch_with_the_system_stood_in_for(self):
        """The Windows half of run_process and its processor-time call, run on any system with
        the Windows calls stood in for; the Windows CI job runs the real ones in the tests above."""
        class Kernel32:
            def __init__(self, ok=1, kernel=3 * 10**7, user=(1 << 32) + 5 * 10**6):
                self.ok, self.kernel, self.user, self.handles = ok, kernel, user, []

            def GetProcessTimes(self, handle, created, exited, kernel, user):
                self.handles.append(handle.value)
                for ref, value in ((kernel, self.kernel), (user, self.user)):
                    ft = ref._obj
                    ft.dwLowDateTime, ft.dwHighDateTime = value & 0xFFFFFFFF, value >> 32
                return self.ok

        class Windll:
            def __init__(self, kernel32):
                self.kernel32 = kernel32

        class Handle:
            def __int__(self):
                return 77

        class Proc:
            _handle = Handle()
        k = Kernel32()
        with mock.patch.object(ab_bench.ctypes, "windll", Windll(k), create=True):
            # 100 ns units, kernel plus user, the high word counted.
            self.assertAlmostEqual(ab_bench._win_process_cpu_seconds(Proc()), (3 * 10**7 + (1 << 32) + 5 * 10**6) * 1e-7)
            self.assertEqual(k.handles, [77])
        with mock.patch.object(ab_bench.ctypes, "windll", Windll(Kernel32(ok=0)), create=True):
            self.assertIsNone(ab_bench._win_process_cpu_seconds(Proc()))  # the call failed

        class NoHandle:
            pass
        self.assertIsNone(ab_bench._win_process_cpu_seconds(NoHandle()))  # needs no Windows call

        class FakePopen:
            made = []

            def __init__(self, cmd, **kw):
                self.cmd, self.kw, self.pid, self.returncode, self.communicated = cmd, kw, 99, 2, 0
                FakePopen.made.append(self)

            def communicate(self, timeout=None):
                self.communicated += 1
                if self.cmd[0] == "slow" and self.communicated == 1:
                    raise subprocess.TimeoutExpired(self.cmd, timeout)
                if self.cmd[0] == "interrupted" and self.communicated == 1:
                    raise KeyboardInterrupt()
                return b"", b"said"

            def wait(self):
                pass

        terminate = mock.Mock()

        @contextlib.contextmanager
        def job_process(cmd, **kw):
            if cmd[0] == "absent":
                raise PermissionError("access denied")
            try:
                yield FakePopen(cmd, **kw), terminate
            except BaseException:
                terminate()
                raise

        with mock.patch.object(ab_bench.os, "name", "nt"), \
                mock.patch.object(ab_bench, "windows_job_process", job_process), \
                mock.patch.object(ab_bench, "_win_process_cpu_seconds", return_value=1.5):
            rc, wall, cpu, err = ab_bench.run_process(["router"], timeout=5)
            self.assertEqual((rc, cpu, err), (2, 1.5, "said"))
            self.assertGreaterEqual(wall, 0.0)
            terminate.assert_not_called()
            rc, _, cpu, err = ab_bench.run_process(["slow"], timeout=5)
            self.assertEqual((rc, cpu, err), (None, None, "timeout"))
            terminate.assert_called_once_with()
            with self.assertRaises(KeyboardInterrupt):
                ab_bench.run_process(["interrupted"], timeout=5)
            self.assertEqual(terminate.call_count, 2)
            rc, _, cpu, err = ab_bench.run_process(["absent"], timeout=5)
            self.assertEqual((rc, cpu), (ab_bench.NOT_STARTED, None))
            self.assertTrue(err.startswith("could not start: "))

    def test_run_process_terminates_and_reaps_child_on_interrupt(self):
        real_popen = ab_bench.subprocess.Popen
        started = []

        def interrupting_popen(*a, **kw):
            p = real_popen(*a, **kw)
            if not started:
                started.append(p)
                orig_comm = p.communicate
                calls = [0]

                def comm(*ca, **ckw):
                    calls[0] += 1
                    if calls[0] == 1:
                        raise KeyboardInterrupt()
                    return orig_comm(*ca, **ckw)

                p.communicate = comm
            return p

        with mock.patch.object(ab_bench.subprocess, "Popen", side_effect=interrupting_popen):
            with self.assertRaises(KeyboardInterrupt):
                ab_bench.run_process([sys.executable, "-c", "import time; time.sleep(30)"], timeout=10)
        self.assertEqual(len(started), 1)
        self.assertIsNotNone(started[0].poll(), "child process must be killed and reaped on interrupt")
        if os.name != "nt":
            with self.assertRaises(ProcessLookupError):
                os.kill(started[0].pid, 0)

    def test_main_interleaved_exit2_kept_and_failure_reported(self):
        with tempfile.TemporaryDirectory() as d:
            dsn_dir = os.path.join(d, "dsns")
            os.makedirs(dsn_dir)
            dsn = os.path.join(dsn_dir, "demo.dsn")
            with open(dsn, "w", encoding="utf-8") as f:
                f.write("(pcb demo)\n")
            rules_file = os.path.join(d, "rules.json")
            with open(rules_file, "w", encoding="utf-8") as f:
                json.dump({"demo": ["--min-clearance-um", "150"]}, f)
            out_dir = os.path.join(d, "out")
            summary_json = os.path.join(d, "summary.json")

            call_order = []
            timings = {"t1": [99.0, 10.0, 11.0, 12.0], "t4": [99.0, 5.0, 6.0, 7.0]}
            idx = {"t1": 0, "t4": 0}

            def fake_runner(cmd, timeout):
                ses = cmd[cmd.index("--output") + 1]
                rep = cmd[cmd.index("--report") + 1]
                th = cmd[cmd.index("--threads") + 1]
                tag = f"t{th}"
                call_order.append(tag)
                self.assertIn("--min-clearance-um", cmd)
                with open(ses, "wb") as f:
                    f.write(f'(session "{ses}"\n  (base_design "{dsn}")\n  (routes (ok 1))\n)\n'.encode())
                with open(rep, "w", encoding="utf-8") as f:
                    json.dump({"seconds": timings[tag][idx[tag]], "expansions": 1000, "searches": 5,
                               "connections_routed": 3, "connections": 4, "stopped_early": False}, f)
                w = timings[tag][idx[tag]]
                idx[tag] += 1
                # Exit code 2 (incomplete routing) must be accepted as a valid result.
                return 2, w, w * 0.9, ""

            buf = io.StringIO()
            with contextlib.redirect_stdout(buf), \
                    mock.patch.object(ab_bench, "_timing_guard", return_value=contextlib.nullcontext()), \
                    mock.patch.object(ab_bench, "_check_slot"):
                rc = ab_bench.main(["--router", "fake-hr", "--threads", "1,4", "--dsn-dir", dsn_dir,
                                    "--rules-json", rules_file, "--rounds", "3", "--out", out_dir,
                                    "--json", summary_json, "--idle"], runner=fake_runner)
            self.assertEqual(rc, 0)
            # Round 1: t1, t4; Round 2: t4, t1; Round 3: t1, t4.
            self.assertEqual(call_order, ["t1", "t4", "t1", "t4", "t4", "t1", "t1", "t4"])
            with open(summary_json, encoding="utf-8") as f:
                data = json.load(f)
            self.assertEqual(data["machine_state"], "idle")
            rec = data["boards"]["demo"]
            self.assertTrue(rec["sessions_match"])
            self.assertTrue(rec["expansions_match"])
            self.assertEqual(rec["variants"]["t1"]["wall_median"], 11.0)
            self.assertEqual(rec["variants"]["t4"]["wall_median"], 6.0)
            self.assertEqual(rec["comparisons"]["t4"]["verdict"], "faster")
            self.assertIn("faster", buf.getvalue())
            self.assertEqual(data["differences"], [])
            self.assertEqual((data["rounds"], data["variants"], data["failures"]), (3, ["t1", "t4"], []))
            # The summary's rows are the six runs without their bulky parts; runs.jsonl has them whole.
            self.assertEqual([(r["round"], r["variant"]) for r in data["runs"]],
                             [(1, "t1"), (1, "t4"), (2, "t4"), (2, "t1"), (3, "t1"), (3, "t4")])
            self.assertTrue(all("phases" not in r and "work" not in r for r in data["runs"]))
            with open(os.path.join(out_dir, "runs.jsonl"), encoding="utf-8") as f:
                lines = [json.loads(line) for line in f]
            self.assertEqual(len(lines), 6)
            self.assertTrue(all("phases" in r and "work" in r for r in lines))
            with open(os.path.join(out_dir, "summary.json"), encoding="utf-8") as f:
                self.assertEqual(json.load(f), data)

            # Non-zero exit code other than 2 is reported as a failure and returns exit status 1.
            def failing_runner(cmd, timeout):
                return 1, 0.2, 0.1, "boom"

            buf2 = io.StringIO()
            with contextlib.redirect_stdout(buf2):
                rc2 = ab_bench.main(["--variant", "a=hr1", "--variant", "b=hr2", "--rounds", "1", dsn],
                                    runner=failing_runner)
            self.assertEqual(rc2, 1)
            self.assertIn("error", buf2.getvalue())

    def test_main_needs_three_rounds_for_a_verdict_and_can_require_identical_output(self):
        with tempfile.TemporaryDirectory() as d:
            dsn = os.path.join(d, "demo.dsn")
            with open(dsn, "w", encoding="utf-8") as f:
                f.write("(pcb demo)\n")
            seen = []

            def runner(cmd, timeout):
                seen.append(cmd)
                other = "--other" in cmd
                with open(cmd[cmd.index("--output") + 1], "wb") as f:
                    f.write(b"(session s)\n(routes %d)\n" % other)
                with open(cmd[cmd.index("--report") + 1], "w", encoding="utf-8") as f:
                    json.dump({"seconds": 1.0, "expansions": 10 + other, "connections_routed": 1, "connections": 1}, f)
                return 0, (9.0 if other else 1.0), 0.5, ""

            def run(argv):
                out, err = io.StringIO(), io.StringIO()
                with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
                    rc = ab_bench.main(argv, runner=runner)
                return rc, out.getvalue(), err.getvalue()
            same = ["--variant", "a=hr", "--variant", "b=hr", dsn]
            apart = ["--variant", "a=hr", "--variant", "b=hr::--other", dsn]
            # A shared PC cannot supply a speed verdict.
            for rounds in ("1", "2", "3"):
                rc, out, err = run(apart + ["--rounds", rounds])
                self.assertIn("- (not resolved)", out)
                self.assertIn("| DIFF | DIFF |", out)
                self.assertEqual(rc, 0, "differing output fails the run only when asked to")
                self.assertIn("differs: demo: the variants' sessions differ", err)
            js = os.path.join(d, "nested", "s.json")
            rc, out, err = run(apart + ["--rounds", "3", "--require-identical", "--json", js])
            self.assertEqual(rc, 1)
            with open(js, encoding="utf-8") as f:
                data = json.load(f)
            self.assertTrue(data["require_identical"])
            self.assertEqual(len(data["differences"]), 2)
            self.assertEqual(data["machine_state"], "in use")
            rc, out, err = run(same + ["--rounds", "3", "--require-identical"])
            self.assertEqual(rc, 0)
            self.assertIn("| same | same |", out)
            self.assertNotIn("differs:", err)
            # Arguments after -- go to every variant, before the variant's own.
            seen.clear()
            rc, _, _ = run(apart + ["--rounds", "1", "--timeout", "7", "--", "--threads", "2"])
            self.assertEqual([c[-2:] for c in seen if "--other" not in c], [["--threads", "2"]])
            self.assertEqual([c[-3:] for c in seen if "--other" in c], [["--threads", "2", "--other"]])
            # The summary is on disk before the table is printed, so a console that cannot print it loses nothing.
            js2 = os.path.join(d, "s2.json")
            with mock.patch.object(ab_bench, "format_table", side_effect=UnicodeEncodeError("cp437", "x", 0, 1, "no")):
                with self.assertRaises(UnicodeEncodeError):
                    run(same + ["--rounds", "1", "--json", js2])
            self.assertTrue(os.path.exists(js2))

    def test_main_refuses_bad_variants_boards_and_missing_programs(self):
        with tempfile.TemporaryDirectory() as d:
            dsn = os.path.join(d, "demo.dsn")
            with open(dsn, "w", encoding="utf-8") as f:
                f.write("(pcb demo)\n")
            here = sys.executable

            def refused(argv, **kw):
                err = io.StringIO()
                with self.assertRaises(SystemExit) as cm, contextlib.redirect_stderr(err), \
                        contextlib.redirect_stdout(io.StringIO()):
                    ab_bench.main(argv, **kw)
                self.assertEqual(cm.exception.code, 2)
                return err.getvalue()
            # A name is a folder under --out: nothing in it may be a path.
            for name in ("../../up", "a/b", "a\\b", ".hidden", "c:d", "a b", "-x"):
                with self.assertRaises(ValueError, msg=name):
                    ab_bench.parse_variant(name + "=/opt/hr")
                if not name.startswith("-"):  # the argument parser takes that one for an option
                    self.assertIn("variant name", refused(["--variant", name + "=" + here, "--variant", "ok=" + here, dsn]))
            for name in ("base", "opt-2", "v1.2_x+y", "T32"):
                self.assertEqual(ab_bench.parse_variant(name + "=/opt/hr")[0], name)
            self.assertIn("NAME=PATH", refused(["--variant", "nopath", "--variant", "ok=" + here, dsn]))
            # Names that differ only in case would share a folder on Windows.
            self.assertIn("distinct", refused(["--variant", "A=" + here, "--variant", "a=" + here, dsn]))
            # A program that is not there is found before the first round, with its variant named.
            gone = os.path.join(d, "no-such-router")
            self.assertIn("variant b: no executable at", refused(["--variant", "a=" + here, "--variant", "b=" + gone, dsn]))
            self.assertIn("variant t1: no executable at", refused(["--router", gone, "--threads", "1,2", dsn]))
            # Boards: a folder that is not there, a rules file that is not JSON, a failed export.
            ok = ["--variant", "a=" + here, "--variant", "b=" + here]
            self.assertIn("no-such-dir", refused(ok + ["--dsn-dir", os.path.join(d, "no-such-dir")]))
            self.assertIn("no boards given", refused(ok))
            self.assertIn("unsupported board file", refused(ok + [os.path.join(d, "x.txt")]))
            pcb = os.path.join(d, "b.kicad_pcb")
            with open(pcb, "w", encoding="utf-8") as f:
                f.write("(kicad_pcb)\n")

            def failing_exporter(p, ed):
                raise RuntimeError("prepare failed on %s: no pcbnew" % p)
            self.assertIn("prepare failed", refused(ok + [pcb], exporter=failing_exporter))

    def test_collect_boards_pcb_and_cli_errors(self):
        with tempfile.TemporaryDirectory() as d:
            pcb = os.path.join(d, "b.kicad_pcb")
            with open(pcb, "w", encoding="utf-8") as f:
                f.write("(kicad_pcb)\n")
            exported = []

            def fake_exporter(p, ed):
                out = os.path.join(ed, "b.dsn")
                with open(out, "w", encoding="utf-8") as f:
                    f.write("(pcb b)\n")
                exported.append(p)
                return out

            boards = ab_bench.collect_boards(board_paths=[pcb], export_dir=os.path.join(d, "e"),
                                             exporter=fake_exporter)
            self.assertEqual(len(boards), 1)
            self.assertEqual(boards[0][0], "b")
            self.assertEqual(boards[0][1], os.path.join(d, "e", "b.dsn"))
            self.assertEqual(exported, [pcb])
            # A board to export needs somewhere to export to.
            with self.assertRaises(ValueError):
                ab_bench.collect_boards(board_paths=[pcb], exporter=fake_exporter)
            # With no exporter given, KiCad's export is run as the benchmark runs it: this
            # interpreter, tools/kicad_roundtrip.py prepare, the board, the folder.
            ran = []

            def fake_run(cmd, **kw):
                ran.append((cmd, kw))
                return subprocess.CompletedProcess(cmd, fake_run.rc, stdout="", stderr="x" * 400 + "no pcbnew")
            fake_run.rc = 0
            with mock.patch.object(ab_bench, "run_hidden", side_effect=fake_run):
                got = ab_bench.collect_boards(board_paths=[pcb], export_dir=os.path.join(d, "e3"))
                self.assertEqual(got, [("b", os.path.join(d, "e3", "b.dsn"), [])])
                self.assertEqual(ran[0][0], [sys.executable, os.path.join(ab_bench.HERE, "kicad_roundtrip.py"),
                                             "prepare", pcb, os.path.join(d, "e3")])
                self.assertTrue(os.path.isdir(os.path.join(d, "e3")))
                fake_run.rc = 1
                with self.assertRaises(RuntimeError) as cm:
                    ab_bench.collect_boards(board_paths=[pcb], export_dir=os.path.join(d, "e3"))
                self.assertIn("prepare failed on " + pcb, str(cm.exception))
                self.assertTrue(str(cm.exception).endswith("no pcbnew"))  # the end of what it said
            # --demos takes KiCad's demo boards as tools/bench.py finds them; a .dsn's options are the
            # rules file's for its name when it has them, else the project's beside it.
            d1, d2 = os.path.join(d, "one.dsn"), os.path.join(d, "two.dsn")
            for path in (d1, d2):
                with open(path, "w", encoding="utf-8") as f:
                    f.write("(pcb)\n")
            with open(os.path.join(d, "two.kicad_pro"), "w", encoding="utf-8") as f:
                json.dump({"board": {"design_settings": {"rules": {"min_clearance": 0.2}}}}, f)
            rules = os.path.join(d, "rules.json")
            with open(rules, "w", encoding="utf-8") as f:
                json.dump({"one": ["--min-clearance-um", "150"]}, f)
            with mock.patch.object(ab_bench.bench, "demo_boards", return_value=[d2]):
                got = ab_bench.collect_boards(demos=True, board_paths=[d1], rules_json=rules)
            self.assertEqual(got, [("two", d2, ["--min-clearance-um", "200.0"]),
                                   ("one", d1, ["--min-clearance-um", "150"])])
            # A folder of DSN files is taken in name order, and only its .dsn files.
            self.assertEqual([b[0] for b in ab_bench.collect_boards(dsn_dir=d)], ["one", "two"])
            # Duplicate board stems must be rejected before any exporter runs.
            dir_a, dir_b = os.path.join(d, "a"), os.path.join(d, "b")
            os.makedirs(dir_a)
            os.makedirs(dir_b)
            pcb_a = os.path.join(dir_a, "main.kicad_pcb")
            pcb_b = os.path.join(dir_b, "main.kicad_pcb")
            dsn_a = os.path.join(dir_a, "Main.dsn")
            for path in (pcb_a, pcb_b, dsn_a):
                with open(path, "w", encoding="utf-8") as f:
                    f.write("(board)\n")
            exported.clear()
            with self.assertRaises(ValueError):
                ab_bench.collect_boards(board_paths=[pcb_a, pcb_b], export_dir=os.path.join(d, "e2"),
                                         exporter=fake_exporter)
            self.assertEqual(exported, [], "duplicate stems must be rejected before exporting")
            with self.assertRaises(ValueError):
                ab_bench.collect_boards(board_paths=[pcb_a, dsn_a], export_dir=os.path.join(d, "e2"),
                                         exporter=fake_exporter)
            self.assertEqual(exported, [], "case-colliding duplicate stems must be rejected before exporting")
            with self.assertRaises(ValueError):
                ab_bench.collect_boards(board_paths=[os.path.join(d, "bad.txt")])
            with self.assertRaises(ValueError):
                ab_bench.collect_boards()
            for bad_argv in (
                ["--rounds", "0", "--variant", "a=x", "--variant", "b=y", pcb],
                ["--variant", "a=x", pcb],
                ["--variant", "a=x", "--variant", "a=y", pcb],
                ["--router", "x", "--threads", "0", pcb],
                ["--router", "x", "--threads", "1,two", pcb],
                ["--router", "x", "--variant", "a=y", "--variant", "b=z", pcb],
                ["--threads", "1,2", pcb],
            ):
                with self.assertRaises(SystemExit):
                    with contextlib.redirect_stderr(io.StringIO()):
                        ab_bench.main(bad_argv)

    def test_demo_board_through_kicads_export_and_two_real_runs(self):
        """The path --demos and .kicad_pcb boards take, with KiCad's own export and the built
        router: skipped where KiCad's Python module, its demos or the router are not there
        (CI's kicad-roundtrip job has all three)."""
        router = os.environ.get("KR_ROUTER") or os.path.join(HERE, "..", "..", "build", "hyperroute")
        demos = [b for b in bench.demo_boards() if os.path.basename(b) == "ecc83-pp.kicad_pcb"]
        try:
            import pcbnew  # noqa: F401
        except ImportError:
            pcbnew = None
        if pcbnew is None or not demos or not os.path.isfile(router):
            self.skipTest("needs KiCad's Python module, KiCad's demos and a built router")
        with tempfile.TemporaryDirectory() as d:
            js = os.path.join(d, "s.json")
            out, err = io.StringIO(), io.StringIO()
            with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
                rc = ab_bench.main(["--router", router, "--threads", "1,2", "--rounds", "3", "--out",
                                    os.path.join(d, "o"), "--json", js, "--require-identical", demos[0]])
            self.assertEqual(rc, 0, err.getvalue())
            self.assertTrue(os.path.isfile(os.path.join(d, "o", "dsns", "ecc83-pp.dsn")))
            with open(js, encoding="utf-8") as f:
                data = json.load(f)
            rec = data["boards"]["ecc83-pp"]
            self.assertTrue(rec["sessions_match"] and rec["expansions_match"])
            self.assertEqual(rec["variants"]["t1"]["connections_routed"], 20)
            self.assertEqual(rec["variants"]["t1"]["expansions"], ci_regression.FULL_BASELINES["ecc83-pp"]["expansions"])
            self.assertEqual(len(data["runs"]), 6)

    def test_pin_main_cpu_topology_and_validation(self):
        """Step M3: Windows topology parsing and opt-in --pin-main-cpu validation."""
        import ctypes
        import struct

        def make_core(flags, mask, grp=0):
            # SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX: rel(4), sz(4), flags(1), eff(1), res(20), gcnt(2), mask(8), grp(2), res(6) = 48B
            return struct.pack("<IIBB20sHQH6s", 0, 48, flags, 0, b"\x00" * 20, 1, mask, grp, b"\x00" * 6)

        def make_cache(level, size_bytes, mask, grp=0):
            # rel(4), sz(4), level(1), assoc(1), line(2), size(4), type(4), res(18), gcnt(2), mask(8), grp(2), res(6) = 56B
            return struct.pack("<IIBBHII18sHQH6s", 2, 56, level, 16, 64, size_bytes, 0, b"\x00" * 18, 1, mask, grp, b"\x00" * 6)

        core_buf = make_core(1, 0x3) + make_core(1, 0x30) + make_core(1, 0x300000) + make_core(1, 0x3, grp=1)
        cache_buf = (
            make_cache(1, 32768, 0x3)
            + make_cache(3, 100663296, 0xFFFF)
            + make_cache(3, 100663296, 0xFFFF0000)
            + make_cache(3, 100663296, 0xFFFF, grp=1)
        )
        topo = ab_bench._parse_win_topology_buffers(core_buf, cache_buf)
        self.assertEqual(len(topo["cores"]), 3)
        self.assertEqual(topo["cores"][2]["cpus"], [20, 21])
        self.assertEqual(len(topo["l3_caches"]), 2)
        self.assertEqual(topo["l3_caches"][1]["ccd"], 1)
        self.assertEqual(topo["l3_caches"][1]["size_bytes"], 100663296)

        # Truncated trailing records stop cleanly without raising
        short_topo = ab_bench._parse_win_topology_buffers(core_buf + struct.pack("<II", 0, 10) + b"\x00" * 40,
                                                          cache_buf + struct.pack("<II", 2, 10) + b"\x00" * 50)
        self.assertEqual(len(short_topo["cores"]), 3)
        self.assertEqual(len(short_topo["l3_caches"]), 2)

        topo["process_mask"] = 0xFFFFFFFF
        info = ab_bench.validate_pin_main_cpu(20, topology=topo)
        self.assertEqual(info, {
            "cpu": 20, "mask": "0x100000", "core": 2, "smt_siblings": [20, 21],
            "ccd": 1, "l3_size_bytes": 100663296, "process_mask": "0xffffffff",
        })
        for bad in (-1, 64, True, "20"):
            with self.assertRaises(ValueError):
                ab_bench.validate_pin_main_cpu(bad, topology=topo)
        with self.assertRaises(ValueError):
            ab_bench.validate_pin_main_cpu(20, topology={**topo, "process_mask": 0xFFFF})
        with self.assertRaises(ValueError):
            ab_bench.validate_pin_main_cpu(2, topology=topo)
        with mock.patch.object(ab_bench.os, "name", "posix"):
            with self.assertRaises(ValueError):
                ab_bench.validate_pin_main_cpu(20)
            with self.assertRaises(RuntimeError):
                ab_bench.query_windows_cpu_topology()
            with self.assertRaises(ValueError):
                ab_bench.run_process(["router"], pin_main_cpu=20)

        # Mocked query_windows_cpu_topology runs on any OS
        class FakeKernel:
            def __init__(self, fail_ex=False, fail_aff=False):
                self.fail_ex = fail_ex
                self.fail_aff = fail_aff
                self.GetLogicalProcessorInformationEx = mock.MagicMock(side_effect=self._get_ex)
                self.GetCurrentProcess = mock.MagicMock(return_value=1234)
                self.GetProcessAffinityMask = mock.MagicMock(side_effect=self._get_aff)

            def _get_ex(self, rel, buf, sz_ptr):
                data = core_buf if rel == 0 else cache_buf
                if buf is None:
                    sz_ptr._obj.value = len(data)
                    return 0
                if self.fail_ex:
                    return 0
                ctypes.memmove(buf, data, len(data))
                sz_ptr._obj.value = len(data)
                return 1

            def _get_aff(self, proc, pm, sm):
                if self.fail_aff:
                    return 0
                pm._obj.value = 0xFFFFFFFF
                sm._obj.value = 0xFFFFFFFF
                return 1

        with mock.patch.object(ab_bench.os, "name", "nt"), \
                mock.patch.object(ab_bench, "_win_kernel32", return_value=FakeKernel()):
            queried = ab_bench.query_windows_cpu_topology()
            self.assertEqual(queried["process_mask"], 0xFFFFFFFF)
            self.assertEqual(ab_bench.validate_pin_main_cpu(20)["ccd"], 1)
        with mock.patch.object(ab_bench.os, "name", "nt"), \
                mock.patch.object(ab_bench, "_win_kernel32", return_value=FakeKernel(fail_ex=True)):
            with self.assertRaises(OSError):
                ab_bench.query_windows_cpu_topology()
        with mock.patch.object(ab_bench.os, "name", "nt"), \
                mock.patch.object(ab_bench, "_win_kernel32", return_value=FakeKernel(fail_aff=True)):
            with self.assertRaises(OSError):
                ab_bench.query_windows_cpu_topology()

    def test_win_pinned_runner_mocked(self):
        """Step M3: mocked Windows main-thread pinning, worker-mask audit, errors and timeout."""
        import ctypes

        class FakeKernel:
            def __init__(self, thread_masks, thread_lists, owner_map=None, cpu_ok=True,
                         set_mask_ok=True, snap_ok=True, open_ok=True, group=0):
                self.thread_masks = dict(thread_masks)
                self.thread_lists = list(thread_lists)
                self.owner_map = dict(owner_map or {})
                self.cpu_ok = cpu_ok
                self.set_mask_ok = set_mask_ok
                self.snap_ok = snap_ok
                self.open_ok = open_ok
                self.group = group
                self._snap_cursor = {}
                self.OpenThread = mock.MagicMock(side_effect=self._open_thread)
                self.CloseHandle = mock.MagicMock(return_value=1)
                self.GetProcessIdOfThread = mock.MagicMock(side_effect=self._owner)
                self.SetThreadAffinityMask = mock.MagicMock(side_effect=self._set_mask)
                self.GetThreadGroupAffinity = mock.MagicMock(side_effect=self._get_mask)
                self.GetThreadTimes = mock.MagicMock(side_effect=self._get_times)
                self.CreateToolhelp32Snapshot = mock.MagicMock(side_effect=self._snap)
                self.Thread32First = mock.MagicMock(side_effect=self._tfirst)
                self.Thread32Next = mock.MagicMock(side_effect=self._tnext)

            def _snap(self, flags, pid):
                if not self.snap_ok:
                    return ctypes.c_void_p(-1).value
                sid = len(self._snap_cursor) + 100
                cur = self.thread_lists.pop(0) if len(self.thread_lists) > 1 else self.thread_lists[0]
                self._snap_cursor[sid] = [list(cur), 0]
                return sid

            def _tfirst(self, snap, entry_ptr):
                items, _ = self._snap_cursor[snap.value]
                if not items:
                    return 0
                pid, tid = items[0]
                entry_ptr._obj.th32OwnerProcessID = pid
                entry_ptr._obj.th32ThreadID = tid
                self._snap_cursor[snap.value][1] = 1
                return 1

            def _tnext(self, snap, entry_ptr):
                items, idx = self._snap_cursor[snap.value]
                if idx >= len(items):
                    return 0
                pid, tid = items[idx]
                entry_ptr._obj.th32OwnerProcessID = pid
                entry_ptr._obj.th32ThreadID = tid
                self._snap_cursor[snap.value][1] = idx + 1
                return 1

            def _open_thread(self, access, inherit, tid):
                return tid if self.open_ok else 0

            def _owner(self, h):
                return self.owner_map.get(h.value, 555)

            def _set_mask(self, h, mask):
                if not self.set_mask_ok:
                    return 0
                prev = self.thread_masks[h.value]
                self.thread_masks[h.value] = mask.value
                return prev

            def _get_mask(self, h, ga_ptr):
                if h.value not in self.thread_masks:
                    return 0
                ga_ptr._obj.Mask = self.thread_masks[h.value]
                ga_ptr._obj.Group = self.group
                return 1

            def _get_times(self, h, ct, et, kt, ut):
                if not self.cpu_ok:
                    return 0
                kt._obj.value = 10_000_000
                ut._obj.value = 25_000_000
                return 1

        def make_job(polls, rc=0, err_bytes=b"ok-stderr", raise_start=False):
            @contextlib.contextmanager
            def job_ctx(cmd, **kwargs):
                if raise_start:
                    raise OSError("missing binary")
                terminated = []

                class FakeProc:
                    pid = 555
                    _handle = 999
                    returncode = rc

                    def __init__(self):
                        self._polls = list(polls)

                    def poll(self):
                        return self._polls.pop(0) if self._polls else rc

                    def wait(self, timeout=None):
                        if timeout is not None and self._polls and self._polls[0] is None:
                            raise subprocess.TimeoutExpired(cmd, timeout)
                        return rc

                proc = FakeProc()
                ab_bench.kicad_roundtrip._resume_windows_child(None, proc.pid)
                if kwargs.get("stderr") is not None:
                    kwargs["stderr"].write(err_bytes)
                yield proc, lambda: terminated.append(True)
            return job_ctx

        # 1. Clean pinned run with worker audit passing
        fk = FakeKernel(
            thread_masks={10: 0xFFFFFFFF, 11: 0xFFFFFFFF},
            thread_lists=[[(555, 10)], [(555, 10), (555, 11), (999, 99)]],
        )
        audit = {}
        with mock.patch.object(ab_bench.os, "name", "nt"), \
                mock.patch.object(ab_bench, "_win_kernel32", return_value=fk), \
                mock.patch.object(ab_bench, "windows_job_process", make_job([None, 0])), \
                mock.patch.object(ab_bench.kicad_roundtrip, "_resume_windows_child", lambda k, p: None), \
                mock.patch.object(ab_bench, "_win_process_cpu_seconds", return_value=4.0):
            rc, wall, cpu, err = ab_bench.run_process(["hr"], timeout=10, pin_main_cpu=20, audit_out=audit)
        self.assertEqual((rc, cpu, err), (0, 4.0, "ok-stderr"))
        self.assertTrue(audit["main_mask_ok"] and audit["worker_all_full"])
        self.assertEqual(audit["main_mask"], "0x100000")
        self.assertEqual(audit["worker_masks"], ["0xffffffff"])
        self.assertEqual(audit["worker_checks"], 1)
        self.assertAlmostEqual(audit["main_cpu_s"], 3.5)

        topo = {"l3_caches": [{"mask": 0xffff0000}, {"mask": 0xffff}]}
        self.assertEqual(ab_bench._ccd_masks(0xffffffff, topo), [0xffff, 0xffff0000])
        self.assertEqual(ab_bench._ccd_masks(0xffff, topo), [])
        self.assertEqual(ab_bench._ccd_masks(7, {"l3_caches": [{"mask": 3}, {"mask": 6}]}), [])
        for main, worker, expected in ((0xffff, 0xffff0000, 0), (0xffff0000, 0xffff, 1),
                                      (0xffff, 0xff, 1)):
            kernel = FakeKernel({10: 0xffffffff, 11: worker}, [[(555, 10)], [(555, 10), (555, 11)]])
            audit = {}
            def resume(k, pid):
                kernel.thread_masks[10] = main
            with mock.patch.object(ab_bench.os, "name", "nt"), \
                    mock.patch.object(ab_bench, "_win_kernel32", return_value=kernel), \
                    mock.patch.object(ab_bench, "query_windows_cpu_topology", return_value=topo), \
                    mock.patch.object(ab_bench, "windows_job_process", make_job([None, 0])), \
                    mock.patch.object(ab_bench.kicad_roundtrip, "_resume_windows_child", resume), \
                    mock.patch.object(ab_bench, "_win_process_cpu_seconds", return_value=4.0):
                rc, _, _, _ = ab_bench.run_process(["hr"], timeout=10, pin_main_cpu=20, audit_out=audit)
            self.assertEqual(rc, expected)
            self.assertFalse(audit["worker_all_full"])
            self.assertEqual(audit["main_masks"], [hex(main)])

        # 2. Worker affinity audit failure (worker restricted to non-full mask)
        fk_bad_w = FakeKernel(
            thread_masks={10: 0xFFFFFFFF, 11: 0x100000},
            thread_lists=[[(555, 10)], [(555, 10), (555, 11)]],
        )
        audit2 = {}
        with mock.patch.object(ab_bench.os, "name", "nt"), \
                mock.patch.object(ab_bench, "_win_kernel32", return_value=fk_bad_w), \
                mock.patch.object(ab_bench, "query_windows_cpu_topology", return_value={"l3_caches": []}), \
                mock.patch.object(ab_bench, "windows_job_process", make_job([None, 0])), \
                mock.patch.object(ab_bench.kicad_roundtrip, "_resume_windows_child", lambda k, p: None), \
                mock.patch.object(ab_bench, "_win_process_cpu_seconds", return_value=2.0):
            rc, _, _, err = ab_bench.run_process(["hr"], timeout=10, pin_main_cpu=20, audit_out=audit2)
        self.assertEqual(rc, 1)
        self.assertFalse(audit2["worker_all_full"])
        self.assertIn("affinity audit failed", err)

        # 3. Timeout
        fk_to = FakeKernel(thread_masks={10: 0xFFFFFFFF}, thread_lists=[[(555, 10)]])
        with mock.patch.object(ab_bench.os, "name", "nt"), \
                mock.patch.object(ab_bench, "_win_kernel32", return_value=fk_to), \
                mock.patch.object(ab_bench, "windows_job_process", make_job([None, None])), \
                mock.patch.object(ab_bench.kicad_roundtrip, "_resume_windows_child", lambda k, p: None):
            rc, _, cpu, err = ab_bench.run_process(["hr"], timeout=0.0, pin_main_cpu=20)
        self.assertEqual((rc, cpu, err), (None, None, "timeout"))

        # 4. OSError on start -> NOT_STARTED
        fk_err = FakeKernel(thread_masks={10: 0xFFFFFFFF}, thread_lists=[[(555, 10)]])
        with mock.patch.object(ab_bench.os, "name", "nt"), \
                mock.patch.object(ab_bench, "_win_kernel32", return_value=fk_err), \
                mock.patch.object(ab_bench, "windows_job_process", make_job([], raise_start=True)):
            rc, _, cpu, err = ab_bench.run_process(["hr"], timeout=5, pin_main_cpu=20)
        self.assertEqual((rc, cpu), (ab_bench.NOT_STARTED, None))
        self.assertIn("could not start", err)

        # 5. Low-level helper error branches (group != 0, snapshot fail, GetThreadTimes fail, bad pin setup)
        fk_g1 = FakeKernel(thread_masks={10: 0x1}, thread_lists=[[(555, 10)]], group=1, cpu_ok=False, snap_ok=False)
        with self.assertRaises(OSError):
            ab_bench._win_thread_mask(fk_g1, 10)
        with self.assertRaises(OSError):
            ab_bench._win_list_thread_ids(fk_g1, 555)
        self.assertIsNone(ab_bench._win_thread_cpu_seconds(fk_g1, 10))
        with mock.patch.object(ab_bench.os, "name", "nt"), \
                mock.patch.object(ab_bench, "_win_kernel32", return_value=FakeKernel(
                    thread_masks={10: 0xFFFF}, thread_lists=[[(555, 10)]])), \
                mock.patch.object(ab_bench, "windows_job_process", make_job([0])), \
                mock.patch.object(ab_bench.kicad_roundtrip, "_resume_windows_child", lambda k, p: None):
            rc, _, _, err = ab_bench.run_process(["hr"], timeout=5, pin_main_cpu=20)
            self.assertEqual(rc, ab_bench.NOT_STARTED)
            self.assertIn("not in child affinity mask", err)
        with mock.patch.object(ab_bench.os, "name", "nt"), \
                mock.patch.object(ab_bench, "_win_kernel32", return_value=FakeKernel(
                    thread_masks={10: 0xFFFFFFFF}, thread_lists=[[(555, 10), (555, 11)]])), \
                mock.patch.object(ab_bench, "windows_job_process", make_job([0])), \
                mock.patch.object(ab_bench.kicad_roundtrip, "_resume_windows_child", lambda k, p: None):
            rc, _, _, err = ab_bench.run_process(["hr"], timeout=5, pin_main_cpu=20)
            self.assertEqual(rc, ab_bench.NOT_STARTED)
            self.assertIn("expected 1 thread", err)

        # 6. run_once forwards pin_main_cpu and attaches affinity_audit; main() records summary["pin_main_cpu"]
        with tempfile.TemporaryDirectory() as d:
            dsn = os.path.join(d, "b.dsn")
            with open(dsn, "w", encoding="utf-8") as f:
                f.write("(pcb b)\n")
            js = os.path.join(d, "s.json")

            def fake_pinned_run(cmd, timeout, pin_main_cpu=None, audit_out=None):
                out_ses = cmd[cmd.index("--output") + 1]
                out_rep = cmd[cmd.index("--report") + 1]
                with open(out_ses, "w", encoding="utf-8") as f:
                    f.write("(session b)\n(routes)\n")
                with open(out_rep, "w", encoding="utf-8") as f:
                    json.dump({"seconds": 1.0, "expansions": 100, "searches": 5,
                               "connections_routed": 2, "connections": 2}, f)
                if audit_out is not None:
                    audit_out.update({"pinned_cpu": pin_main_cpu, "main_mask_ok": True, "worker_all_full": True})
                return 0, 1.0, 1.0, ""

            with mock.patch.object(ab_bench, "run_process", side_effect=fake_pinned_run):
                row = ab_bench.run_once("a", "hr1", [], "b", dsn, [], d, 0,
                                        runner=ab_bench.run_process, pin_main_cpu=20)
            self.assertEqual(row["affinity_audit"]["pinned_cpu"], 20)

            def ok_runner(cmd, timeout):
                return fake_pinned_run(cmd, timeout)

            fake_pin = {"cpu": 20, "mask": "0x100000", "core": 10, "smt_siblings": [20, 21],
                        "ccd": 1, "l3_size_bytes": 100663296, "process_mask": "0xffffffff"}
            with mock.patch.object(ab_bench, "validate_pin_main_cpu", return_value=fake_pin), \
                    contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
                rc = ab_bench.main(["--variant", "a=hr1", "--variant", "b=hr2", "--rounds", "1",
                                    "--pin-main-cpu", "20", "--json", js, dsn], runner=ok_runner)
            self.assertEqual(rc, 0)
            with open(js, encoding="utf-8") as f:
                data = json.load(f)
            self.assertEqual(data["pin_main_cpu"], fake_pin)

            with mock.patch.object(ab_bench, "validate_pin_main_cpu", side_effect=ValueError("bad cpu")), \
                    self.assertRaises(SystemExit), contextlib.redirect_stderr(io.StringIO()):
                ab_bench.main(["--variant", "a=hr1", "--variant", "b=hr2", "--pin-main-cpu", "99", dsn],
                              runner=ok_runner)



class ReadySet(unittest.TestCase):
    """Plan item 27, step 2: tools/ready_set.py replays a pass's nets under each rule."""

    @staticmethod
    def net(order, cost, box, batch=0, solo_cost=0, solo=0, inside=1):
        return [order, 100 + order, batch, box[0], box[1], box[2], box[3], cost, solo_cost, solo, inside, 1]

    @staticmethod
    def report(*passes, expansions=None):
        phases = [{"phase": "setup", "expansions": 0}]
        for i, nets in enumerate(passes):
            phases.append({"phase": "negotiate %d" % (i + 1), "net_columns": ready_set.COLUMNS, "nets": nets})
        work = sum(n[7] + n[8] for nets in passes for n in nets)
        return {"expansions": work if expansions is None else expansions, "phases": phases}

    def test_overlap_is_the_routers_test(self):
        box = lambda x0, y0, x1, y1: {"x0": x0, "y0": y0, "x1": x1, "y1": y1}  # noqa: E731
        self.assertTrue(ready_set.overlap(box(0, 0, 10, 10), box(5, 5, 20, 20)))
        self.assertTrue(ready_set.overlap(box(0, 0, 10, 10), box(10, 10, 20, 20)))  # touching counts
        self.assertFalse(ready_set.overlap(box(0, 0, 10, 10), box(10.5, 0, 20, 10)))
        self.assertFalse(ready_set.overlap(box(0, 0, 10, 10), box(0, 11, 10, 20)))
        self.assertTrue(ready_set.overlap(box(0, 0, 100, 100), box(40, 40, 50, 50)))  # one inside the other

    def test_independent_nets(self):
        apart = [self.net(0, 10, (0, 0, 9, 9)), self.net(1, 20, (20, 0, 29, 9)), self.net(2, 30, (40, 0, 49, 9))]
        nets = ready_set.phase_nets({"net_columns": ready_set.COLUMNS, "nets": apart})
        any_w = ready_set.UNLIMITED
        # One batch of three: as long as its longest net with workers to spare.
        self.assertEqual(ready_set.batches_span(nets, any_w), 30)
        self.assertEqual(ready_set.batches_span(nets, 3), 30)
        # Two workers: 10 and 20 start, and 30 follows the 10.
        self.assertEqual(ready_set.batches_span(nets, 2), 40)
        self.assertEqual(ready_set.batches_span(nets, 1), 60)
        self.assertEqual(ready_set.dependence_span(nets, any_w), (30, 1))
        self.assertEqual(ready_set.dependence_span(nets, 2), (40, 1))
        self.assertEqual(ready_set.dependence_span(nets, 1), (60, 1))
        # Groups of two in order: (10, 20) then (30).
        self.assertEqual(ready_set.snapshot_span(nets, any_w, 2), 50)
        self.assertEqual(ready_set.snapshot_span(nets, any_w, 3), 30)
        self.assertEqual(ready_set.snapshot_span(nets, 1, 3), 60)
        self.assertEqual(ready_set.snapshot_span(nets, any_w, 1), 60)
        self.assertEqual(ready_set.greedy_span([], 4), 0)
        self.assertEqual(ready_set.dependence_span([], 4), (0, 0))

    def test_overlapping_nets_wait_and_the_order_is_the_passes(self):
        # 0 and 2 overlap; 1 stands apart. Given out of order: the tool sorts by `order`.
        rows = [self.net(2, 30, (5, 0, 14, 9), batch=1), self.net(0, 10, (0, 0, 9, 9)), self.net(1, 20, (50, 0, 59, 9))]
        nets = ready_set.phase_nets({"net_columns": ready_set.COLUMNS, "nets": rows})
        self.assertEqual([n["order"] for n in nets], [0, 1, 2])
        any_w = ready_set.UNLIMITED
        # 2 waits for 0 only: 10 + 30, beside the 20.
        self.assertEqual(ready_set.dependence_span(nets, any_w), (40, 2))
        self.assertEqual(ready_set.dependence_span(nets, 1), (60, 2))
        # Today's batches: (0, 1) then (2).
        self.assertEqual(ready_set.batches_span(nets, any_w), 20 + 30)
        # A chain: every net overlaps the one before, so nothing runs beside anything.
        chain = ready_set.phase_nets({"nets": [self.net(k, 10 * (k + 1), (5 * k, 0, 5 * k + 9, 9), batch=k)
                                               for k in range(4)]})
        self.assertEqual(ready_set.dependence_span(chain, any_w), (10 + 20 + 30 + 40, 4))
        self.assertEqual(ready_set.snapshot_span(chain, any_w, 4), 40)  # the ceiling ignores the overlaps
        # A free worker takes the ready net that comes first in the order, not the cheapest.
        five = ready_set.phase_nets({"nets": [self.net(0, 50, (0, 0, 9, 9)), self.net(1, 40, (20, 0, 29, 9)),
                                              self.net(2, 1, (40, 0, 49, 9)), self.net(3, 1, (60, 0, 69, 9))]})
        self.assertEqual(ready_set.dependence_span(five, 2), (50, 1))  # 2 and 3 follow net 1 on its worker

    def test_nets_that_finish_together_release_their_dependents_together(self):
        # Review of #63. Two workers; nets 0 and 1 both end at 10; 2 and 3 wait for 1 and 4 for 0.
        # At 10 all three are ready, and the first in the order go first: 2 and 3 (to 15), then
        # 4 (to 25). Handling net 0's end alone would have started 4 ahead of 3 and ended at 20.
        def net(order, cost, read, old):
            return self.net(order, cost, (0, 0, 100, 100)) + [read, old, old]
        rows = [net(0, 10, [0, 0, 1, 1], [50, 50, 51, 51]),
                net(1, 10, [5, 5, 6, 6], [10, 10, 11, 11]),
                net(2, 5, [10, 10, 11, 11], [20, 20, 21, 21]),
                net(3, 5, [10, 10, 11, 11], [30, 30, 31, 31]),
                net(4, 10, [50, 50, 51, 51], [40, 40, 41, 41])]
        nets = ready_set.phase_nets({"net_columns": ready_set.COLUMNS, "nets": rows})
        waits = ready_set.reads_what_changes
        self.assertEqual([[j for j in range(k) if waits(nets[j], nets[k])] for k in range(5)], [[], [], [1], [1], [0]])
        self.assertEqual(ready_set.dependence_span(nets, 2, waits), (25, 2))
        self.assertEqual(ready_set.dependence_span(nets, ready_set.UNLIMITED, waits), (20, 2))
        self.assertEqual(ready_set.dependence_span(nets, 1, waits), (40, 2))
        # Nets that cost nothing finish the moment they start and hold nothing up.
        free = ready_set.phase_nets({"nets": [self.net(k, 0, (10 * k, 0, 10 * k + 5, 5)) for k in range(4)]})
        self.assertEqual(ready_set.dependence_span(free, 2), (0, 1))

    def test_a_run_with_no_work_has_no_speed_up_and_still_reports(self):
        # Review of #63: a board whose nets need no search (pads that already touch) has zero
        # expansions; the table says n/a and the other boards are still written.
        idle = self.report([self.net(0, 0, (0, 0, 9, 9))], expansions=0)
        busy = self.report([self.net(0, 10, (0, 0, 9, 9)), self.net(1, 30, (50, 0, 59, 9))])
        r = ready_set.analyse(idle, [2, ready_set.UNLIMITED], groups=[8])
        self.assertEqual(r["rules"]["batches"]["2"], {"span": 0, "negotiation_speedup": None, "run_speedup": None})
        self.assertEqual(ready_set.times(None), "n/a")
        self.assertEqual(ready_set.times(1.5), "1.50x")
        with tempfile.TemporaryDirectory() as d:
            a, b, out = os.path.join(d, "idle.json"), os.path.join(d, "busy.json"), os.path.join(d, "o.json")
            for path, rep in ((a, idle), (b, busy)):
                with open(path, "w", encoding="utf-8") as f:
                    json.dump(rep, f)
            buf = io.StringIO()
            with contextlib.redirect_stdout(buf):
                self.assertEqual(ready_set.main([a, b, "--workers", "2", "--json", out]), 0)
            self.assertIn("| idle | batches | 1 | 0 | n/a (n/a) | n/a (n/a) |", buf.getvalue())
            self.assertIn("| busy | batches | 2 | 0 | 1.33x (1.33x) |", buf.getvalue())
            self.assertIn("idle: 1 nets in 1 batches (1.00 a batch); width with workers to spare n/a by batches", buf.getvalue())
            with open(out, encoding="utf-8") as f:
                self.assertEqual(sorted(json.load(f)), ["busy", "idle"])

    def test_a_net_outside_its_window_is_a_barrier(self):
        any_w = ready_set.UNLIMITED
        for kind in ({"inside": 0}, {"solo": 1, "solo_cost": 5}):
            rows = [self.net(0, 10, (0, 0, 9, 9)), self.net(1, 20, (50, 0, 59, 9), **kind),
                    self.net(2, 30, (100, 0, 109, 9)), self.net(3, 7, (150, 0, 159, 9))]
            nets = ready_set.phase_nets({"nets": rows})
            extra = kind.get("solo_cost", 0)
            # 1 waits for 0 although they are apart, and 2 and 3 wait for 1.
            self.assertEqual(ready_set.dependence_span(nets, any_w), (10 + 20 + extra + 30, 3))
            # The batch runs its nets side by side, then the net that failed alone.
            self.assertEqual(ready_set.batches_span(nets, any_w), 30 + extra)
        # Two barriers: the nets between them wait for the first and the second for all of them.
        rows = [self.net(0, 10, (0, 0, 9, 9), inside=0), self.net(1, 3, (50, 0, 59, 9)), self.net(2, 4, (100, 0, 109, 9)),
                self.net(3, 10, (150, 0, 159, 9), inside=0), self.net(4, 2, (200, 0, 209, 9))]
        self.assertEqual(ready_set.dependence_span(ready_set.phase_nets({"nets": rows}), any_w), (10 + 4 + 10 + 2, 4))

    def test_the_exact_schedule_waits_only_for_routes_in_what_a_net_read(self):
        any_w = ready_set.UNLIMITED
        self.assertTrue(ready_set.boxes_meet([0, 0, 5, 5], [5, 5, 9, 9]))    # a shared cell
        self.assertFalse(ready_set.boxes_meet([0, 0, 5, 5], [6, 0, 9, 9]))
        self.assertFalse(ready_set.boxes_meet([0, 0, 5, 5], [0, 0, -1, -1]))  # an empty box meets nothing
        self.assertFalse(ready_set.boxes_meet(None, [0, 0, 5, 5]))

        def net(order, cost, read, old, new):
            return self.net(order, cost, (0, 0, 100, 100)) + [read, old, new]  # every window overlaps
        # Net 1 reads where net 0's new route went; net 2 reads where net 0's old route was;
        # net 3 reads cells no earlier route touched, though its window overlaps them all.
        rows = [net(0, 10, [0, 0, 9, 9], [0, 0, 3, 3], [20, 20, 23, 23]),
                net(1, 20, [18, 18, 30, 30], [25, 25, 26, 26], [25, 25, 26, 26]),
                net(2, 30, [2, 2, 5, 5], [4, 4, 5, 5], [4, 4, 5, 5]),
                net(3, 40, [60, 60, 70, 70], [0, 0, -1, -1], [61, 61, 62, 62])]
        nets = ready_set.phase_nets({"net_columns": ready_set.COLUMNS, "nets": rows})
        self.assertTrue(ready_set.has_read_boxes(nets))
        self.assertTrue(ready_set.reads_what_changes(nets[0], nets[1]))   # the new route
        self.assertTrue(ready_set.reads_what_changes(nets[0], nets[2]))   # the old one
        self.assertFalse(ready_set.reads_what_changes(nets[0], nets[3]))
        self.assertFalse(ready_set.reads_what_changes(nets[1], nets[2]))
        # By windows everything waits for everything: 100. By what was read: 1 and 2 wait for 0
        # only and 3 for nobody, so the span is the longest of 10 + 20, 10 + 30 and 40.
        self.assertEqual(ready_set.dependence_span(nets, any_w), (100, 4))
        self.assertEqual(ready_set.dependence_span(nets, any_w, ready_set.reads_what_changes), (40, 2))
        self.assertEqual(ready_set.dependence_span(nets, 1, ready_set.reads_what_changes), (100, 2))
        r = ready_set.analyse(self.report(rows), [ready_set.UNLIMITED], groups=[4])
        self.assertEqual(r["rules"]["exact"]["0"], {"span": 40, "negotiation_speedup": 2.5, "run_speedup": 2.5})
        self.assertEqual(sorted(r["rules"]), ["batches", "dependence", "exact", "snapshot-4"])
        self.assertIn("| exact |", ready_set.table({"b": r}, [ready_set.UNLIMITED], [4]))
        # A report made before the boxes were recorded has no exact rule, and says nothing of one.
        old = [row[:12] for row in rows]
        self.assertFalse(ready_set.has_read_boxes(ready_set.phase_nets({"net_columns": ready_set.COLUMNS[:12], "nets": old})))
        phases = [{"phase": "negotiate 1", "net_columns": ready_set.COLUMNS[:12], "nets": old}]
        r_old = ready_set.analyse({"expansions": 100, "phases": phases}, [ready_set.UNLIMITED])
        self.assertNotIn("exact", r_old["rules"])
        self.assertNotIn("| exact |", ready_set.table({"b": r_old}, [ready_set.UNLIMITED]))

    def test_analyse_and_main(self):
        p1 = [self.net(0, 10, (0, 0, 9, 9)), self.net(1, 30, (50, 0, 59, 9))]
        p2 = [self.net(0, 20, (0, 0, 9, 9)), self.net(1, 20, (5, 0, 14, 9), batch=1)]
        rep = self.report(p1, p2, expansions=100)  # 80 in the nets, 20 elsewhere
        r = ready_set.analyse(rep, [2, ready_set.UNLIMITED], groups=[2])
        self.assertEqual((r["work"], r["rest"], r["nets"], r["batches"], r["outside"]), (80, 20, 4, 3, 0))
        self.assertEqual(r["mean_nets_per_batch"], round(4 / 3, 3))
        self.assertEqual([p["phase"] for p in r["passes"]], ["negotiate 1", "negotiate 2"])
        self.assertEqual(r["passes"][1]["levels"], 2)
        # Pass 1 is 30 either way; pass 2 is 40 by batches and by dependence, 20 as a snapshot group.
        self.assertEqual(r["rules"]["batches"]["2"], {"span": 70, "negotiation_speedup": round(80 / 70, 3),
                                                      "run_speedup": round(100 / 90, 3)})
        self.assertEqual(r["rules"]["dependence"]["0"]["span"], 70)
        self.assertEqual(r["rules"]["snapshot-2"]["0"], {"span": 50, "negotiation_speedup": 1.6,
                                                         "run_speedup": round(100 / 70, 3)})
        with self.assertRaises(ValueError):
            ready_set.analyse({"expansions": 5, "phases": [{"phase": "negotiate 1"}]}, [2])
        with tempfile.TemporaryDirectory() as d:
            a, b = os.path.join(d, "video.route.json"), os.path.join(d, "plain.json")
            for path in (a, b):
                with open(path, "w", encoding="utf-8") as f:
                    json.dump(rep, f)
            out_json = os.path.join(d, "out.json")
            buf = io.StringIO()
            with contextlib.redirect_stdout(buf):
                self.assertEqual(ready_set.main([a, b, "--workers", "2,2,4", "--snapshot", "2", "--json", out_json]), 0)
            text = buf.getvalue()
            self.assertIn("| board | rule | nets | outside window | 2 workers | 4 workers | any workers |", text)
            self.assertIn("| video | batches | 4 | 0 | 1.14x (1.11x) | 1.14x (1.11x) | 1.14x (1.11x) |", text)
            self.assertIn("| plain | snapshot-2 | 4 | 0 | 1.60x (1.43x) |", text)
            self.assertIn("video: 4 nets in 3 batches (1.33 a batch)", text)
            self.assertIn("20% of the run's expansions are outside the nets' routing", text)
            with open(out_json, encoding="utf-8") as f:
                self.assertEqual(sorted(json.load(f)), ["plain", "video"])
            empty = os.path.join(d, "empty.json")
            with open(empty, "w", encoding="utf-8") as f:
                json.dump({"expansions": 1, "phases": []}, f)
            twin = os.path.join(d, "sub")
            os.makedirs(twin)
            with open(os.path.join(twin, "plain.json"), "w", encoding="utf-8") as f:
                json.dump(rep, f)
            for bad in ([empty], [os.path.join(d, "missing.json")], [b, os.path.join(twin, "plain.json")],
                        [a, "--workers", "0"], [a, "--workers", "two"], [a, "--snapshot", "x"]):
                with self.assertRaises(SystemExit), contextlib.redirect_stderr(io.StringIO()), \
                        contextlib.redirect_stdout(io.StringIO()):
                    ready_set.main(bad)


# ---- tools/compare_routes.py: every board below is synthetic, built by hand ----

def cr_pad(ref, pin, x, y, layers=("F.Cu",)):
    return {"ref": ref, "pin": pin, "x": x, "y": y, "layers": list(layers)}


def cr_track(x1, y1, x2, y2, layer="F.Cu", width=0.2):
    return {"layer": layer, "x1": x1, "y1": y1, "x2": x2, "y2": y2, "width": width}


def cr_via(x, y, layers=("F.Cu", "B.Cu"), diameter=0.6):
    return {"x": x, "y": y, "layers": list(layers), "diameter": diameter, "drill": 0.3}


def cr_net(pads, tracks=(), vias=(), links=()):
    return {"pads": list(pads), "tracks": list(tracks), "vias": list(vias), "links": [list(l) for l in links]}


def cr_pair():
    """Synthetic: one board, two routings. Net N has four pads in a row, 10 mm apart. A joins
    the first two on the top; B joins all four, going under through two vias between pads 2
    and 3. Net M, two pads, crosses N's gap on the top in A and runs on the bottom in B."""
    n_pads = [cr_pad("U1", str(k + 1), 10.0 * k, 0.0) for k in range(4)]
    m_pads = [cr_pad("J1", "1", 15.0, -5.0, ("F.Cu", "B.Cu")), cr_pad("J1", "2", 15.0, 5.0, ("F.Cu", "B.Cu"))]
    a = {"board": "pair", "kicad_unconnected": 2, "zone_nets": [], "nets": {
        "N": cr_net(n_pads, [cr_track(0, 0, 10, 0)], links=[("p0", "t0"), ("p1", "t0")]),
        "M": cr_net(m_pads, [cr_track(15, -5, 15, 5)], links=[("p0", "t0"), ("p1", "t0")])}}
    b = {"board": "pair", "kicad_unconnected": 0, "zone_nets": [], "nets": {
        "N": cr_net(n_pads,
                    [cr_track(0, 0, 10, 0), cr_track(10, 0, 12, 0), cr_track(12, 0, 18, 0, "B.Cu"),
                     cr_track(18, 0, 20, 0), cr_track(20, 0, 30, 0)],
                    [cr_via(12, 0), cr_via(18, 0)],
                    [("p0", "t0"), ("p1", "t0"), ("p1", "t1"), ("t1", "v0"), ("t2", "v0"), ("t2", "v1"),
                     ("t3", "v1"), ("p2", "t3"), ("p2", "t4"), ("p3", "t4")]),
        "M": cr_net(m_pads, [cr_track(15, -5, 15, 5, "B.Cu")], links=[("p0", "t0"), ("p1", "t0")])}}
    return a, b


class RouteQuality(unittest.TestCase):
    def test_saved_arc_uses_tangents_and_does_not_infer_coupling_from_the_chord(self):
        path = os.path.join(HERE, "..", "fixtures", "arc-pair.kicad_pcb")
        q = cr.designer_quality(path)
        self.assertEqual(q["board"], q["classes"]["Default"])
        self.assertEqual(q["board"]["connections"], 2)
        self.assertEqual(q["board"]["segments"], 4)
        self.assertEqual(q["board"]["right_angle_corners"], 1)
        self.assertAlmostEqual(q["board"]["wrong_way_share"], math.pi / (16 + 2 * math.pi))
        self.assertIsNone(q["board"]["pair_uncoupled_mm"])
        json.dumps(q, allow_nan=False)

    def test_quality_counts_and_class_scopes(self):
        pads = [cr_pad("U", str(i), i, 0) for i in range(3)]
        a = cr_net(pads[:2], [cr_track(0, 0, 1, 0), cr_track(1, 0, 1, 0), cr_track(2, .4, 1, .4),
                              cr_track(1, .4, 1, 0)], [cr_via(1, 0)] * 3, [("p0", "p1")])
        b = cr_net(pads, [cr_track(0, 0, 1, 0, "B.Cu"), cr_track(1, 0, 0, 1, "B.Cu")],
                   [cr_via(1, 0)] * 3, [("p0", "p1"), ("p1", "p2")])
        board = {"nets": {"A": dict(a, class_name="Default"), "B": dict(b, class_name="Clock")},
                 "layers": ["F.Cu", "B.Cu"]}
        q = cr.quality(board)
        row = q["board"]
        self.assertEqual(row["connections"], 3)
        self.assertEqual(row["bends_per_connection"], 1)
        self.assertEqual(row["segments_per_connection"], 5 / 3)
        self.assertEqual(row["right_angle_corners"], 2)
        self.assertEqual(row["acute_corners"], 1)
        self.assertEqual(row["jogs"], 1)
        self.assertEqual(row["vias_per_connection"], [0, 0, 2, 1])
        self.assertEqual(row["two_pad_vias"], {"3": 1})
        self.assertAlmostEqual(q["classes"]["Default"]["wrong_way_share"], 1 / 6)
        self.assertEqual(q["classes"]["Clock"]["acute_corners"], 1)
        self.assertIsNone(row["pair_uncoupled_mm"])
        self.assertIsNone(row["bus_coherence"])

    def test_overlap_order_and_missing_values(self):
        straight = cr_net([], [cr_track(0, 0, 2, 0, width=.1)])
        side = cr_net([], [cr_track(0, .3, 1, .3, width=.1), cr_track(2, -.3, 1, -.3, width=.1)])
        overlap = cr_net([], [cr_track(0, .3, .8, .3, width=.1), cr_track(.5, .3, 1, .3, width=.1),
                              cr_track(1, .3, 2, .3, "B.Cu", .1)])
        vertical = cr_net([], [cr_track(0, 1, 0, 0, "B.Cu", .1)])
        nets = {"D[0]": straight, "D[1]": side, "USB_P": straight, "USB_N": overlap, "A00": vertical,
                "A01": cr_net([], [cr_track(.3, 0, .3, 1, "B.Cu", .1)]), "X+": vertical,
                "X-": cr_net([], [cr_track(.7, 0, .7, 1, "B.Cu", .1)]),
                "T": cr_net([], [cr_track(0, 0, 0, .5), cr_track(0, .5, 0, 1), cr_track(0, .5, .5, .5)])}
        q = cr.quality({"nets": nets})
        self.assertEqual(q["classes"], {})
        self.assertEqual(q["board"]["bends"], 0)
        self.assertAlmostEqual(q["board"]["bus_coherence"], 2 / 3)
        self.assertAlmostEqual(q["board"]["pair_uncoupled_mm"], 4)
        for key in ("bends_per_connection", "segments_per_connection", "wrong_way_share"):
            self.assertIsNone(q["board"][key])

    def test_comparison_and_history_show_both_sources(self):
        a, b = cr_pair()
        result = cr.compare(a, b)
        ours, designer = result["quality"]
        self.assertEqual(ours["board"]["connections"], 2)
        self.assertEqual(designer["board"]["vias_per_connection"], [1, 3, 0, 0])
        text = cr.render(a, b, result, ["router", "designer"])
        self.assertIn("| designer | board | 4 |", text)
        self.assertIn("| router | board | 2 |", text)
        row = {"board": "pair", "router": {"connections_routed": 2, "connections": 4, "quality": ours},
               "designer_quality": designer}
        entry = {"date": "2026-12-19", "commit": "abc", "label": "test", "routers": bh.condense_run([row])}
        page = "\n".join(bh.version_block(entry, ["pair"], {}))
        self.assertIn("| pair router | board | 2 |", page)
        self.assertIn("| pair designer | board | 4 |", page)
        self.assertIn("n/a", page)
        self.assertEqual(cr.route_quality.table([("old", None)]), [])

    def test_bus_arc_marks_bus_coherence_unavailable(self):
        arc = {"layer": "F.Cu", "width": 0.2, "x1": 0, "y1": 0, "x2": 2, "y2": 0, "mid": [1, 1], "length": math.pi}
        nets = {"D0": cr_net([], [arc]), "D1": cr_net([], [cr_track(0, 0.3, 2, 0.3)])}
        q = cr.quality({"nets": nets, "layers": ["F.Cu"]})
        self.assertIsNone(q["board"]["bus_coherence"])
        json.dumps(q, allow_nan=False)

    def test_bench_records_designer_quality_once_per_board(self):
        ours = {"board": {"connections": 1}, "classes": {}}
        designer = {"board": {"connections": 2}, "classes": {}}

        def fake_run_tree(cmd, timeout):
            row = {"board": "ok", "route_seconds": 1.0, "score": kr.score(1, 0), "new_violations": [],
                   "copper": {"vias": 0, "track_mm": 1.0}, "timed_out": False, "router": {"quality": ours}}
            return 0, json.dumps(row) + "\n", ""

        with (tempfile.TemporaryDirectory() as d,
              mock.patch.object(bench, "run_tree", side_effect=fake_run_tree),
              mock.patch.object(bench.compare_routes, "designer_quality", return_value=designer) as dq,
              mock.patch.object(sys, "argv", ["bench.py", "--out", d, "--json", os.path.join(d, "r.json"),
                                              "--router", "r1=build/hyperroute",
                                              "--router", "r2=build/hyperroute", "/b/ok.kicad_pcb"])):
            self.assertEqual(bench.main(), 0)
            with open(os.path.join(d, "r.json"), encoding="utf-8") as f:
                rows = json.load(f)
        self.assertEqual(dq.call_args_list, [mock.call("/b/ok.kicad_pcb")])
        self.assertEqual([r["designer_quality"] for r in rows], [designer, designer])


class CompareRoutes(unittest.TestCase):
    def test_detours_measure_each_airline_and_keep_missing_values(self):
        a, b = cr_pair()
        rows = cr.detours(b, 1, 1)
        self.assertEqual([(r["net"], r["routed_mm"], r["airline_mm"], r["ratio"],
                           r["vias"], r["flagged"]) for r in rows],
                         [("M", 10, 10, 1, 0, False), ("N", 10, 10, 1, 0, False),
                          ("N", 10, 10, 1, 2, True), ("N", 10, 10, 1, 0, False)])
        self.assertFalse(any(r["flagged"] for r in cr.detours(b, 1, 2)))
        missing = cr.detours(a, 0, 0)[-1]
        self.assertEqual([missing[k] for k in ("routed_mm", "ratio", "vias", "flagged")],
                         [None, None, None, False])
        pads = [cr_pad("J", "1", 0, 0), cr_pad("J", "2", 0, 0)]
        zero, = cr.detours({"nets": {"Z": cr_net(pads, links=[("p0", "p1")])}}, 0, 0)
        self.assertEqual([zero[k] for k in ("airline_mm", "routed_mm", "ratio", "vias", "flagged")],
                         [0, 0, None, 0, False])

    def test_detour_table_distinguishes_repeated_pad_names(self):
        pads = [cr_pad("U8", "29", x, 0) for x in (0, 1, 2)]
        board = {"nets": {"GND": cr_net(pads, links=[("p0", "p1")])}}
        rows = cr.detours(board, 3, 2)
        result = cr.compare(board, board)
        result["detours"] = {"ratio_limit": 3, "via_limit": 2, "connections": [rows, rows]}
        text = cr.render(board, board, result, ["A", "B"])
        self.assertIn("| GND | U8-29 (0) | U8-29 (1) | 0 | 1 | 0 | 0 | no |", text)
        self.assertIn("| GND | U8-29 (1) | U8-29 (2) | - | 1 | - | - | no |", text)

    def test_detours_skip_single_pad_net_and_load_board_reads_synthetic_pcb(self):
        one_pad = {"nets": {"NC": cr_net([cr_pad("J1", "1", 0, 0)])}}
        self.assertEqual(cr.detours(one_pad, 3, 2), [])
        pcb = """(kicad_pcb
  (version 20241229)
  (generator "test")
  (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
  (net 0 "")
  (net 1 "SIG")
  (gr_rect (start 0 0) (end 20 10) (stroke (width 0.1) (type solid)) (fill none) (layer "Edge.Cuts"))
  (footprint "SMD" (layer "F.Cu") (at 2 2)
    (property "Reference" "J1" (at 0 0 0) (layer "F.SilkS"))
    (pad "1" smd rect (at 0 0) (size 0.8 0.8) (layers "F.Cu") (net 1 "SIG"))
  )
  (footprint "SMD" (layer "F.Cu") (at 12 2)
    (property "Reference" "J2" (at 0 0 0) (layer "F.SilkS"))
    (pad "1" smd rect (at 0 0) (size 0.8 0.8) (layers "F.Cu") (net 1 "SIG"))
  )
  (segment (start 2 2) (end 12 2) (width 0.25) (layer "F.Cu") (net 1))
)
"""
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, "detour.kicad_pcb")
            with open(path, "w", encoding="utf-8", newline="\n") as f:
                f.write(pcb)
            import kicad_noswig as ns
            parsed = ns.parse_board(pcb, board_path=path)
            direct = cr._graph(path, parsed, None)
            rows = cr.detours(direct, 3, 2)
            self.assertEqual(len(rows), 1)
            self.assertAlmostEqual(rows[0]["airline_mm"], 10.0, places=3)
            self.assertAlmostEqual(rows[0]["routed_mm"], 10.0, places=3)
            self.assertEqual(rows[0]["vias"], 0)
            self.assertFalse(rows[0]["flagged"])
            with mock.patch.object(ns, "read_for_scoring",
                                   return_value={"board": parsed, "unconnected_all": 0}):
                loaded = cr.load_board(path)
            self.assertEqual(loaded["kicad_unconnected"], 0)
            self.assertEqual(cr.detours(loaded, 3, 2), rows)

    def test_union_find_joins_and_keeps_apart(self):
        uf = cr.UnionFind()
        uf.union("a", "b")
        uf.union("c", "b")
        self.assertEqual(uf.find("a"), uf.find("c"))
        self.assertNotEqual(uf.find("a"), uf.find("d"))

    def test_islands_follow_links_through_tracks_and_vias(self):
        a, b = cr_pair()
        self.assertEqual(cr.islands(a["nets"]["N"]), [[0, 1], [2], [3]])
        self.assertEqual(cr.islands(b["nets"]["N"]), [[0, 1, 2, 3]])
        self.assertEqual(cr.islands(cr_net([])), [])

    def test_missed_connections_are_the_shortest_links_between_islands(self):
        a, b = cr_pair()
        self.assertEqual(cr.missed_connections(a["nets"]["N"]), [(1, 2, 10.0), (2, 3, 10.0)])
        self.assertEqual(cr.missed_connections(b["nets"]["N"]), [])

    def test_missed_connection_count_is_islands_less_one_whatever_the_shape(self):
        # Synthetic: pads 0 and 2 joined, 1 and 3 joined: two islands, one connection missing.
        pads = [cr_pad("R", str(k), float(k), 0.0) for k in range(4)]
        net = cr_net(pads, [cr_track(0, 0, 2, 0), cr_track(1, 0, 3, 0, "B.Cu")],
                     links=[("p0", "t0"), ("p2", "t0"), ("p1", "t1"), ("p3", "t1")])
        self.assertEqual(cr.missed_connections(net), [(0, 1, 1.0)])
        self.assertTrue(cr.joined(net, 0, 2))
        self.assertFalse(cr.joined(net, 0, 1))

    def test_net_stats_count_routed_vias_length_and_layers(self):
        _, b = cr_pair()
        s = cr.net_stats(b["nets"]["N"])
        self.assertEqual((s["pads"], s["connections"], s["routed"], s["vias"], s["segments"]), (4, 3, 4 - 1, 2, 5))
        self.assertAlmostEqual(s["track_mm"], 30.0)
        self.assertAlmostEqual(s["layers"]["B.Cu"], 6.0)
        self.assertAlmostEqual(s["layers"]["F.Cu"], 24.0)
        self.assertEqual(cr.net_stats(cr_net([]))["routed"], 0)

    def test_track_length_prefers_the_recorded_length(self):
        self.assertEqual(cr.track_len(dict(cr_track(0, 0, 3, 4), length=7.5)), 7.5)  # an arc's true length
        self.assertEqual(cr.track_len(cr_track(0, 0, 3, 4)), 5.0)

    def test_compare_says_who_routed_each_missed_connection(self):
        a, b = cr_pair()
        r = cr.compare(a, b)
        self.assertEqual(r["problems"], [])
        self.assertEqual([(m["net"], m["pad_a"], m["pad_b"], m["missed_by"], m["other_routed"]) for m in r["missed"]],
                         [("N", "U1-2", "U1-3", 0, True), ("N", "U1-3", "U1-4", 0, True)])
        self.assertEqual((r["totals"][0]["routed"], r["totals"][1]["routed"], r["totals"][0]["connections"]), (2, 4, 4))
        self.assertEqual((r["totals"][0]["vias"], r["totals"][1]["vias"]), (0, 2))
        back = cr.compare(b, a)  # the other way round: B misses them, A does not route them either
        self.assertEqual([(m["missed_by"], m["other_routed"]) for m in back["missed"]], [(1, True), (1, True)])

    def test_a_connection_both_miss_is_said_to_be_left_by_both(self):
        a, _ = cr_pair()
        r = cr.compare(a, a)
        self.assertEqual([m["other_routed"] for m in r["missed"]], [False] * 4)
        self.assertEqual(sorted(m["missed_by"] for m in r["missed"]), [0, 0, 1, 1])

    def test_boards_that_differ_are_reported_and_those_nets_left_out(self):
        a, b = cr_pair()
        b["nets"]["M"]["pads"].pop()
        b["nets"]["X"] = cr_net([cr_pad("C1", "1", 0, 9)])
        b["nets"]["Empty"] = cr_net([])
        r = cr.compare(a, b)
        self.assertEqual(r["problems"], ["net M: the pads differ (2 against 1)", "net X is only in the second board"])
        self.assertEqual([n["net"] for n in r["nets"]], ["N"])
        a["nets"]["Y"] = cr_net([cr_pad("C2", "1", 0, 9)])
        self.assertIn("net Y is only in the first board", cr.check_same_board(a, b))

    def test_copper_path_is_the_shortest_and_none_when_not_joined(self):
        a, b = cr_pair()
        nb = b["nets"]["N"]
        self.assertEqual(cr.copper_path(nb, 1, 2), ["p1", "t1", "v0", "t2", "v1", "t3", "p2"])
        self.assertIsNone(cr.copper_path(a["nets"]["N"], 1, 2))
        s = cr.path_stats(nb, cr.copper_path(nb, 0, 3))
        self.assertAlmostEqual(s["track_mm"], 30.0)
        self.assertEqual((s["vias"], s["pads_on_path"]), (2, ["U1-2", "U1-3"]))
        # Synthetic: two ways between the pads; the shorter is taken though it is listed last.
        pads = [cr_pad("R", "1", 0, 0), cr_pad("R", "2", 4, 0)]
        net = cr_net(pads, [cr_track(0, 0, 0, 9), cr_track(0, 9, 4, 0), cr_track(0, 0, 4, 0)],
                     links=[("p0", "t0"), ("t0", "t1"), ("p1", "t1"), ("p0", "t2"), ("p1", "t2")])
        self.assertEqual(cr.copper_path(net, 0, 1), ["p0", "t2", "p1"])

    def test_segment_distance(self):
        self.assertEqual(cr.seg_dist((0, 0, 10, 0), (5, -1, 5, 1)), 0.0)        # crossing
        self.assertAlmostEqual(cr.seg_dist((0, 0, 10, 0), (0, 2, 10, 2)), 2.0)  # parallel
        self.assertAlmostEqual(cr.seg_dist((0, 0, 10, 0), (13, 4, 13, 9)), 5.0)  # end to end
        self.assertAlmostEqual(cr.seg_dist((0, 0, 0, 0), (3, 4, 3, 4)), 5.0)    # two points (vias)
        self.assertAlmostEqual(cr.seg_dist((0, 0, 10, 0), (5, 1, 5, 3)), 1.0)   # T, not touching

    def test_nets_on_path_need_the_same_layer_and_the_gap(self):
        a, b = cr_pair()
        nb = b["nets"]["N"]
        on_top = cr.shapes(nb, ["t1", "t3"])                 # B's top copper beside the crossing
        self.assertEqual(cr.nets_on_path(on_top, a, "N", 0.2), {})  # 3 mm from M: too far
        under = cr.shapes(nb, cr.copper_path(nb, 1, 2))      # its bottom track passes under A's M...
        self.assertEqual(cr.nets_on_path(under, a, "N", 0.2), {})   # ...which is on the top: not in the way
        top = [("F.Cu", (10, 0, 20, 0), 0.1, "straight")]    # the straight top route B did not take
        hit = cr.nets_on_path(top, a, "N", 0.2)
        self.assertEqual(list(hit), ["M"])
        self.assertEqual((hit["M"]["items"], hit["M"]["layers"]), (1, ["F.Cu"]))
        self.assertAlmostEqual(hit["M"]["min_gap_mm"], -0.2)  # crossing: overlap by both half widths
        self.assertEqual(list(cr.nets_on_path(top, a, "M", 0.2)), ["N"])  # the named net is skipped; N's own top track ends at x = 10
        near = [("F.Cu", (15.5, -5, 15.5, 5), 0.1, "beside")]  # 0.5 mm centre to centre, 0.3 edge to edge
        self.assertEqual(cr.nets_on_path(near, a, "N", 0.2), {})
        self.assertEqual(list(cr.nets_on_path(near, a, "N", 0.31)), ["M"])

    def test_a_via_is_on_every_layer_it_spans(self):
        net = cr_net([], [], [cr_via(1, 1, ("F.Cu", "In1.Cu", "B.Cu"))])
        self.assertEqual([s[0] for s in cr.shapes(net)], ["F.Cu", "In1.Cu", "B.Cu"])
        self.assertEqual(cr.shapes(net)[0][2], 0.3)

    def test_paths_report_names_what_lies_where_the_other_router_went(self):
        a, b = cr_pair()
        # Synthetic: give A a net K on the bottom, right where B's N runs under.
        k_pads = [cr_pad("J2", "1", 13, 0.1, ("F.Cu", "B.Cu")), cr_pad("J2", "2", 17, 0.1, ("F.Cu", "B.Cu"))]
        for board in (a, b):
            board["nets"]["K"] = cr_net(k_pads)
        a["nets"]["K"] = cr_net(k_pads, [cr_track(13, 0.1, 17, 0.1, "B.Cu")], links=[("p0", "t0"), ("p1", "t0")])
        r = cr.compare(a, b)
        rows = cr.paths_report(a, b, r, 0.2)
        self.assertEqual([(m["pad_a"], sorted(m["in_the_way"])) for m in rows], [("U1-2", ["K"]), ("U1-3", [])])
        self.assertEqual(rows[0]["path"]["vias"], 2)
        text = cr.render(a, b, r, ["ours", "theirs"], show_paths=True)
        self.assertIn("**N, U1-2 to U1-3** (10.0 mm apart): theirs uses 10.0 mm of track, 2 vias, on B.Cu 6, F.Cu 4.", text)
        self.assertIn("| K | 1 | -0.100 | B.Cu | 0, 4.0, B.Cu 4 | 0, 0.0, none |", text)
        self.assertIn("No copper of ours lies on it.", text)

    def test_paths_report_skips_a_dump_whose_links_were_lost(self):
        a, b = cr_pair()
        r = cr.compare(a, b)
        b["nets"]["N"]["links"] = []
        self.assertEqual(cr.paths_report(a, b, r, 0.2), [])
        self.assertIn("No such connection.", cr.render(a, b, r, ["A", "B"], show_paths=True))

    def test_via_causes(self):
        # Synthetic: S has an SMD pad at the origin; one via 1 mm from it, one 9 mm away.
        # T has only through-hole pads. P is a plane net with a via at its SMD pad.
        board = {"nets": {
            "S": cr_net([cr_pad("U1", "1", 0, 0), cr_pad("J1", "1", 20, 0, ("F.Cu", "B.Cu"))], vias=[cr_via(1, 0), cr_via(9, 0)]),
            "T": cr_net([cr_pad("J1", "2", 0, 5, ("F.Cu", "B.Cu"))], vias=[cr_via(3, 5)]),
            "P": cr_net([cr_pad("C1", "1", 0, 9)], vias=[cr_via(0, 11)]),
            "Q": cr_net([cr_pad("C1", "2", 0, 12)])}}
        v = cr.via_causes(board, plane_nets=["P"], escape_mm=2.0)
        self.assertEqual(v["groups"], {("signal", "escape"): 1, ("signal", "mid_route"): 1,
                                       ("signal", "th_only"): 1, ("plane", "escape"): 1})
        self.assertEqual(v["per_net"]["S"], {"vias": 2, "kind": "signal", "escape": 1, "mid_route": 1, "th_only": False})
        self.assertTrue(v["per_net"]["T"]["th_only"])
        self.assertNotIn("Q", v["per_net"])
        self.assertEqual(cr.via_causes(board, escape_mm=0.5)["groups"][("signal", "mid_route")], 3)  # the limit is the caller's

    def test_explain_groups_by_kind_blockers_and_stage(self):
        report = {"unrouted_details": [  # synthetic report
            {"net": "A", "missing": 2, "reasons": ["no room left by other nets' routing"], "explain": [
                {"pad": "U1-1", "kind": "blocked by other nets", "stage": "endgame", "conflict_cells": 10,
                 "blockers": [{"net": "B"}]},
                {"pad": "U1-2", "kind": "blocked by other nets", "stage": "endgame", "conflict_cells": 30,
                 "blockers": [{"net": "B"}, {"net": "C"}, {"net": "D"}, {"net": "E"}]}]},
            {"net": "B", "missing": 1, "reasons": ["x"], "explain": [
                {"pad": "U2-1", "kind": "blocked by other nets", "stage": "endgame", "conflict_cells": 20,
                 "blockers": [{"net": "A"}]},
                {"pad": "U2-2", "kind": "static", "stage": "", "conflict_cells": 0, "blockers": []},
                {"pad": "U2-3", "kind": "blocked by other nets", "stage": "", "conflict_cells": 0, "blockers": []},
                {"pad": "U2-4", "kind": "blocked by other nets", "stage": "", "conflict_cells": 4,
                 "blockers": [{"net": "A"}, {"net": "C"}]},
                {"pad": "U2-5", "kind": "blocked by other nets", "stage": "", "conflict_cells": 0,
                 "reverse_cells": 3, "blockers": [{"net": "A"}]}]}]}
        rows, pads = cr.explain_groups(report)
        self.assertEqual(pads, 7)
        self.assertEqual(rows[0], {"cause": "blocked by other nets: 1 net (lost: endgame)", "pads": 2, "nets": 2,
                                   "median_conflicts": 15.0, "median_blockers": 1.0})
        self.assertEqual(sorted(r["cause"] for r in rows[1:]),
                         ["blocked by other nets (reverse only): 1 net", "blocked by other nets: 2 to 3 nets",
                          "blocked by other nets: 4 or more nets (lost: endgame)",
                          "blocked by other nets: no net named", "static"])
        self.assertIn("| static | 1 | 1 | 0 | 0 |", cr.render_explain(rows, pads, "r.json"))

    def test_explain_without_the_option_groups_by_reason(self):
        rows, pads = cr.explain_groups({"unrouted_details": [{"net": "A", "missing": 3, "reasons": ["boxed in", "x"]},
                                                              {"net": "B", "missing": 1, "reasons": []}]})
        self.assertEqual(pads, 4)
        self.assertEqual([(r["cause"], r["pads"]) for r in rows], [("boxed in; x", 3), ("no reason given", 1)])
        self.assertEqual(cr.explain_groups({}), ([], 0))
        self.assertEqual(cr._median([]), 0)

    def test_render_shows_totals_misses_and_kicads_count(self):
        a, b = cr_pair()
        r = cr.compare(a, b)
        text = cr.render(a, b, r, ["ours", "theirs"])
        self.assertIn("| connections routed | 2/4 | 4/4 |", text)
        self.assertIn("| unrouted, KiCad's count | 2 | 0 |", text)
        self.assertIn("| N | U1-2 to U1-3 | 10.0 | ours | routed it |", text)
        self.assertIn("ours leaves 2; theirs routes 2 of them.", text)
        self.assertIn("theirs leaves 0; ours routes 0 of them.", text)
        self.assertIn("| N | 4 | 1/3, 0, 10.0, F.Cu 10 | 3/3, 2, 30.0, B.Cu 6, F.Cu 24 |", text)
        self.assertNotIn("KiCad counts", text)
        a["kicad_unconnected"], b["kicad_unconnected"] = 5, None   # a zone the tool did not follow
        text = cr.render(a, b, r, ["ours", "theirs"])
        self.assertIn("**ours: KiCad counts 5 unrouted and this tool 2.**", text)
        self.assertIn("| unrouted, KiCad's count | 5 | not read |", text)
        same = cr.render(b, b, cr.compare(b, b), ["x", "y"])
        self.assertIn("None by either router.", same)
        self.assertIn("(0 of 2;", same)

    def test_render_vias_table(self):
        a, b = cr_pair()
        va, vb = cr.via_causes(a), cr.via_causes(b, escape_mm=1.5)
        text = cr.render(a, b, cr.compare(a, b), ["ours", "theirs"], via_rows=(va, vb))
        self.assertIn("| signal | mid_route | 0 | 2 |", text)   # the vias are 2 mm from pads 2 and 3: past a 1.5 mm limit
        self.assertIn("| all | | 0 | 2 |", text)
        vb = cr.via_causes(b, escape_mm=2.0)  # at the limit counts as within it
        text = cr.render(a, b, cr.compare(a, b), ["ours", "theirs"], via_rows=(va, vb))
        self.assertIn("| N | signal | 0 | 2 (2, 0) |", text)

    def test_main_compares_dumps_and_writes_files(self):
        a, b = cr_pair()
        with tempfile.TemporaryDirectory() as d:
            pa, pb, po = (os.path.join(d, n) for n in ("a.json", "b.json", "orig.json"))
            for path, board in ((pa, a), (pb, b), (po, dict(a, zone_nets=["M"]))):
                with open(path, "w", encoding="utf-8") as f:
                    json.dump(board, f)
            out = io.StringIO()
            with contextlib.redirect_stdout(out):
                code = cr.main([pa, pb, "--labels", "ours,theirs", "--paths", "--vias", "--planes-from", po,
                                "--detours", "--detour-ratio", "0", "--detour-vias", "0",
                                "--md", os.path.join(d, "o.md"), "--json", os.path.join(d, "o.json")])
            self.assertEqual(code, 0)
            with open(os.path.join(d, "o.md"), encoding="utf-8") as f:
                self.assertEqual(f.read(), out.getvalue())
            with open(os.path.join(d, "o.json"), encoding="utf-8") as f:
                data = json.load(f)
            self.assertEqual(data["labels"], ["ours", "theirs"])
            self.assertIn("## Connection detours", out.getvalue())
            self.assertEqual(data["detours"]["ratio_limit"], 0)
            self.assertEqual(data["detours"]["via_limit"], 0)
            self.assertTrue(all(row["flagged"] for row in data["detours"]["connections"][1]))
            self.assertIsNone(data["detours"]["connections"][0][-1]["routed_mm"])
            self.assertEqual(data["vias"][1]["groups"], {"signal/escape": 2})
            self.assertEqual(len(data["missed"]), 2)
            with contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(cr.main(["dump", pa, os.path.join(d, "copy.json")]), 0)
                self.assertEqual(cr.main(["dump", pa]), 2)
            with open(os.path.join(d, "copy.json"), encoding="utf-8") as f:
                self.assertEqual(json.load(f), a)
            b["nets"].pop("M")
            with open(pb, "w", encoding="utf-8") as f:
                json.dump(b, f)
            with contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(cr.main([pa, pb]), 1)   # not the same board: said, and a failing exit
            with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
                cr.main([pa, pb, "--labels", "one"])
            for bad in (["--detour-ratio", "nan"], ["--detour-vias", "-1"], ["--detour-vias", "0.5"]):
                with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
                    cr.main([pa, pb, "--detours", *bad])

    def test_main_explain(self):
        with tempfile.TemporaryDirectory() as d:
            rp = os.path.join(d, "r.json")
            with open(rp, "w", encoding="utf-8") as f:
                json.dump({"unrouted_details": [{"net": "A", "missing": 1, "explain": [
                    {"pad": "U1-1", "kind": "static", "stage": "", "blockers": []}]}]}, f)
            out = io.StringIO()
            with contextlib.redirect_stdout(out):
                self.assertEqual(cr.main(["explain", rp, "--md", os.path.join(d, "e.md")]), 0)
            self.assertIn("# r.json: unrouted pads by cause (1)", out.getvalue())
            self.assertTrue(os.path.exists(os.path.join(d, "e.md")))

    def test_trimmed_paths_ignore_unused_tails_and_match_split_copper(self):
        # Review of #81: pads at x=0 and x=10 on a 100 mm track must report 10 mm and ignore a
        # blocker crossing the unused tail at x=90; pads 1 mm apart on a 100 mm track must still
        # beat a 3 mm detour and match a split representation of the same copper.
        pads = [cr_pad("U1", "1", 0, 0), cr_pad("U1", "2", 10, 0)]
        blocker_pads = [cr_pad("J1", "1", 90, -5), cr_pad("J1", "2", 90, 5)]
        a = {"board": "tail", "kicad_unconnected": 1, "zone_nets": [], "nets": {
            "N": cr_net(pads),
            "B": cr_net(blocker_pads, [cr_track(90, -5, 90, 5)], links=[("p0", "t0"), ("p1", "t0")])}}
        b = {"board": "tail", "kicad_unconnected": 0, "zone_nets": [], "nets": {
            "N": cr_net(pads, [cr_track(0, 0, 100, 0)], links=[("p0", "t0"), ("p1", "t0")]),
            "B": cr_net(blocker_pads)}}
        r = cr.compare(a, b)
        rows = cr.paths_report(a, b, r, 0.2)
        self.assertEqual(len(rows), 1)
        self.assertAlmostEqual(rows[0]["path"]["track_mm"], 10.0)
        self.assertEqual(rows[0]["in_the_way"], {})

        # Split vs unsplit copper with a 3 mm detour: both pick the 1 mm segment over the detour.
        short_pads = [cr_pad("R1", "1", 0, 0), cr_pad("R1", "2", 1, 0)]
        detour = [cr_track(0, 0, 0, 1), cr_track(0, 1, 1, 1), cr_track(1, 1, 1, 0)]
        unsplit = cr_net(short_pads, [cr_track(0, 0, 100, 0)] + detour,
                         links=[("p0", "t0"), ("p1", "t0"), ("p0", "t1"), ("t1", "t2"), ("t2", "t3"), ("t3", "p1")])
        split = cr_net(short_pads, [cr_track(0, 0, 1, 0), cr_track(1, 0, 100, 0)] + detour,
                       links=[("p0", "t0"), ("p1", "t0"), ("t0", "t1"), ("p0", "t2"), ("t2", "t3"), ("t3", "t4"), ("t4", "p1")])
        pu, ps = cr.copper_path(unsplit, 0, 1), cr.copper_path(split, 0, 1)
        self.assertEqual(pu, ["p0", "t0", "p1"])
        self.assertEqual(ps, ["p0", "t0", "p1"])
        self.assertEqual(cr.path_stats(unsplit, pu), cr.path_stats(split, ps))
        self.assertAlmostEqual(cr.path_stats(unsplit, pu)["track_mm"], 1.0)
        self.assertEqual(cr.nets_on_path(cr.shapes(unsplit, pu), a, "N", 0.2),
                         cr.nets_on_path(cr.shapes(split, ps), a, "N", 0.2))

        # T-junction branch and collinear overlap: trim unused tail and avoid double counting.
        t_pads = [cr_pad("U2", "1", 0, 0), cr_pad("U2", "2", 10, 5)]
        t_net = cr_net(t_pads, [cr_track(0, 0, 100, 0), cr_track(10, 0, 10, 5)],
                       links=[("p0", "t0"), ("t0", "t1"), ("t1", "p1")])
        tp = cr.copper_path(t_net, 0, 1)
        self.assertEqual(tp, ["p0", "t0", "t1", "p1"])
        self.assertAlmostEqual(cr.path_stats(t_net, tp)["track_mm"], 15.0)
        self.assertEqual(cr.nets_on_path(cr.shapes(t_net, tp), a, "N", 0.2), {})

        ov_pads = [cr_pad("U3", "1", 0, 0), cr_pad("U3", "2", 15, 0)]
        ov_net = cr_net(ov_pads, [cr_track(0, 0, 10, 0), cr_track(5, 0, 15, 0)],
                        links=[("p0", "t0"), ("t0", "t1"), ("t1", "p1")])
        self.assertAlmostEqual(cr.path_stats(ov_net, cr.copper_path(ov_net, 0, 1))["track_mm"], 15.0)

        # Near-touching (non-intersecting) linked tracks fall back to closest endpoints cleanly.
        near_net = cr_net([cr_pad("U4", "1", 0, 0), cr_pad("U4", "2", 10, 0.05)],
                          [cr_track(0, 0, 5, 0), cr_track(5, 0.05, 10, 0.05)],
                          links=[("p0", "t0"), ("t0", "t1"), ("t1", "p1")])
        self.assertAlmostEqual(cr.path_stats(near_net, cr.copper_path(near_net, 0, 1))["track_mm"], 10.0)

        # Width-overlapping parallel tracks (x=0..100 at y=0 and y=0.15, width=0.2) with pads at
        # x=6 and x=7: must report 1.0 mm (not 13 or 187 mm), beat a 5 mm detour, ignore unused
        # tails in blocker checks, and be invariant to reversing both tracks.
        ovp_pads = [cr_pad("U5", "1", 6, 0), cr_pad("U5", "2", 7, 0.15)]
        det = [cr_track(6, 0, 6, -2), cr_track(6, -2, 7, -2), cr_track(7, -2, 7, 0.15)]
        ovp_fwd = cr_net(ovp_pads, [cr_track(0, 0, 100, 0, width=0.2), cr_track(0, 0.15, 100, 0.15, width=0.2)] + det,
                         links=[("p0", "t0"), ("t0", "t1"), ("t1", "p1"),
                                ("p0", "t2"), ("t2", "t3"), ("t3", "t4"), ("t4", "p1")])
        ovp_rev = cr_net(ovp_pads, [cr_track(100, 0, 0, 0, width=0.2), cr_track(100, 0.15, 0, 0.15, width=0.2)] + det,
                         links=[("p0", "t0"), ("t0", "t1"), ("t1", "p1"),
                                ("p0", "t2"), ("t2", "t3"), ("t3", "t4"), ("t4", "p1")])
        pf, pr = cr.copper_path(ovp_fwd, 0, 1), cr.copper_path(ovp_rev, 0, 1)
        self.assertEqual(pf, ["p0", "t0", "t1", "p1"])
        self.assertEqual(pr, ["p0", "t0", "t1", "p1"])
        self.assertAlmostEqual(cr.path_stats(ovp_fwd, pf)["track_mm"], 1.0)
        self.assertAlmostEqual(cr.path_stats(ovp_rev, pr)["track_mm"], 1.0)
        ovp_board = {"nets": {
            "LEFT": cr_net([], [cr_track(2, -1, 2, 1)]),
            "RIGHT": cr_net([], [cr_track(95, -1, 95, 1)]),
            "MID": cr_net([], [cr_track(6.5, -1, 6.5, 1)]),
        }}
        self.assertEqual(list(cr.nets_on_path(cr.shapes(ovp_fwd, pf), ovp_board, "N", 0.2)), ["MID"])
        self.assertEqual(list(cr.nets_on_path(cr.shapes(ovp_rev, pr), ovp_board, "N", 0.2)), ["MID"])

        # Partial parallel overlap (0..50 vs 20..100) and 3-track chain overlap stay exact and orientation-invariant.
        part_pads = [cr_pad("U6", "1", 5, 0), cr_pad("U6", "2", 80, 0.15)]
        part_fwd = cr_net(part_pads, [cr_track(0, 0, 50, 0, width=0.2), cr_track(20, 0.15, 100, 0.15, width=0.2)],
                          links=[("p0", "t0"), ("t0", "t1"), ("t1", "p1")])
        part_rev = cr_net(part_pads, [cr_track(50, 0, 0, 0, width=0.2), cr_track(100, 0.15, 20, 0.15, width=0.2)],
                          links=[("p0", "t0"), ("t0", "t1"), ("t1", "p1")])
        self.assertAlmostEqual(cr.path_stats(part_fwd, cr.copper_path(part_fwd, 0, 1))["track_mm"], 75.0)
        self.assertAlmostEqual(cr.path_stats(part_rev, cr.copper_path(part_rev, 0, 1))["track_mm"], 75.0)

        chain_pads = [cr_pad("U7", "1", 6, 0), cr_pad("U7", "2", 7, 0.30)]
        chain = cr_net(chain_pads, [cr_track(0, 0, 100, 0, width=0.2), cr_track(100, 0.15, 0, 0.15, width=0.2),
                                    cr_track(0, 0.30, 100, 0.30, width=0.2)],
                       links=[("p0", "t0"), ("t0", "t1"), ("t1", "t2"), ("t2", "p1")])
        self.assertAlmostEqual(cr.path_stats(chain, cr.copper_path(chain, 0, 1))["track_mm"], 1.0)

        # Short 90-degree corner segment (0.15 mm) must NOT be collapsed by width-overlap handling.
        corner_net = cr_net([cr_pad("U8", "1", 9.85, 0), cr_pad("U8", "2", 10, 5)],
                            [cr_track(9.85, 0, 10, 0, width=0.2), cr_track(10, 0, 10, 5, width=0.2)],
                            links=[("p0", "t0"), ("t0", "t1"), ("t1", "p1")])
        self.assertAlmostEqual(cr.path_stats(corner_net, cr.copper_path(corner_net, 0, 1))["track_mm"], 5.15)

    def test_arcs_use_curved_geometry_and_reject_missing_midpoint(self):
        # Review of #81: an arc from (0,0) through (5,5) to (10,0) curves up to y=5, so a track at
        # the straight chord (5,0) is missed while a track at the apex (5,5) is hit.
        arc_ccw = dict(cr_track(0, 0, 10, 0), mid=[5.0, 5.0])
        arc_cw = dict(cr_track(10, 0, 0, 0), mid=[5.0, 5.0])
        self.assertAlmostEqual(cr.track_len(arc_ccw), 5.0 * math.pi, places=4)
        self.assertAlmostEqual(cr.track_len(arc_cw), 5.0 * math.pi, places=4)
        # Collinear mid falls back to the straight chord.
        self.assertAlmostEqual(cr.track_len(dict(cr_track(0, 0, 10, 0), mid=[5.0, 0.0])), 10.0)
        self.assertEqual(len(cr._arc_points(0, 0, 5, 0, 10, 0)), 2)

        arc_net = cr_net([cr_pad("U1", "1", 0, 0), cr_pad("U1", "2", 5, 5), cr_pad("U1", "3", 10, 0)],
                         [arc_ccw], links=[("p0", "t0"), ("p1", "t0"), ("p2", "t0")])
        board_chord = {"nets": {"C": cr_net([], [cr_track(5, -1, 5, 1)])}}
        board_apex = {"nets": {"A": cr_net([], [cr_track(5, 4, 5, 6)])}}
        board_tail = {"nets": {"T": cr_net([], [cr_track(9, 2, 9, 4)])}}
        full_shapes = cr.shapes(arc_net)
        self.assertEqual(cr.nets_on_path(full_shapes, board_chord, "N", 0.2), {})
        self.assertEqual(list(cr.nets_on_path(full_shapes, board_apex, "N", 0.2)), ["A"])
        self.assertEqual(cr.nets_on_path(full_shapes, board_apex, "N", 0.2)["A"]["items"], 1)
        # Trimming the arc from (0,0) to (5,5) excludes the second quarter-circle near x=9.
        q_path = cr.copper_path(arc_net, 0, 1)
        self.assertAlmostEqual(cr.path_stats(arc_net, q_path)["track_mm"], 2.5 * math.pi, places=2)
        self.assertEqual(cr.nets_on_path(cr.shapes(arc_net, q_path), board_tail, "N", 0.2), {})

        # An arc dump without `mid` is rejected explicitly for spatial comparison.
        no_mid = cr_net([cr_pad("U1", "1", 0, 0), cr_pad("U1", "2", 10, 0)],
                        [dict(cr_track(0, 0, 10, 0), length=15.708)],
                        links=[("p0", "t0"), ("p1", "t0")])
        with self.assertRaises(ValueError):
            cr.shapes(no_mid)
        with self.assertRaises(ValueError):
            cr.copper_path(no_mid, 0, 1)

        # Large-radius arc (r=100 mm semicircle) honors the 5 um sagitta limit without a 128-chord cap.
        big_pts = cr._arc_points(-100.0, 0.0, 0.0, 100.0, 100.0, 0.0, max_sagitta=0.005)
        self.assertGreater(len(big_pts) - 1, 128)
        for a, b in zip(big_pts, big_pts[1:]):
            mx, my = 0.5 * (a[0] + b[0]), 0.5 * (a[1] + b[1])
            self.assertLessEqual(100.0 - math.hypot(mx, my), 0.005 + 1e-9)

        # Arc intersecting a track twice: path length and blockers must not depend on arc orientation.
        fwd_arc = dict(cr_track(0, 0, 10, 0), mid=[5.0, 5.0])
        rev_arc = dict(cr_track(10, 0, 0, 0), mid=[5.0, 5.0])
        two_pads = [cr_pad("U1", "1", 10, 0), cr_pad("U1", "2", 15, 3)]
        line = cr_track(0, 3, 15, 3)
        net_fwd = cr_net(two_pads, [fwd_arc, line], links=[("p0", "t0"), ("t0", "t1"), ("t1", "p1")])
        net_rev = cr_net(two_pads, [rev_arc, line], links=[("p0", "t0"), ("t0", "t1"), ("t1", "p1")])
        pf, pr = cr.copper_path(net_fwd, 0, 1), cr.copper_path(net_rev, 0, 1)
        sf, sr = cr.path_stats(net_fwd, pf), cr.path_stats(net_rev, pr)
        expected_mm = 5.0 * math.atan2(3.0, 4.0) + 6.0  # arc (10,0)->(9,3) + straight (9,3)->(15,3)
        self.assertAlmostEqual(sf["track_mm"], expected_mm, delta=0.02)
        self.assertAlmostEqual(sr["track_mm"], expected_mm, delta=0.02)
        self.assertAlmostEqual(sf["track_mm"], sr["track_mm"], places=6)
        # Unused arc apex at (5,5) and unused line tail at (5,3) must be excluded in both orientations.
        board_unused = {"nets": {
            "APEX": cr_net([], [cr_track(5, 4, 5, 6)]),
            "TAIL": cr_net([], [cr_track(5, 2, 5, 4)]),
            "USED": cr_net([], [cr_track(12, 2, 12, 4)]),
        }}
        self.assertEqual(list(cr.nets_on_path(cr.shapes(net_fwd, pf), board_unused, "N", 0.2)), ["USED"])
        self.assertEqual(list(cr.nets_on_path(cr.shapes(net_rev, pr), board_unused, "N", 0.2)), ["USED"])

    def test_render_includes_nets_with_different_per_layer_split(self):
        # Review of #81: same routed count, vias, total length (10 mm) and layer keys, but swapped
        # per-layer lengths (F.Cu 2 / B.Cu 8 vs F.Cu 8 / B.Cu 2) must appear in the diff table.
        pads = [cr_pad("U1", "1", 0, 0), cr_pad("U1", "2", 10, 0, ("F.Cu", "B.Cu"))]
        a = {"board": "split", "kicad_unconnected": 0, "zone_nets": [], "nets": {
            "S": cr_net(pads, [cr_track(0, 0, 2, 0, "F.Cu"), cr_track(2, 0, 10, 0, "B.Cu")],
                        [cr_via(2, 0)], [("p0", "t0"), ("t0", "v0"), ("v0", "t1"), ("t1", "p1")])}}
        b = {"board": "split", "kicad_unconnected": 0, "zone_nets": [], "nets": {
            "S": cr_net(pads, [cr_track(0, 0, 8, 0, "F.Cu"), cr_track(8, 0, 10, 0, "B.Cu")],
                        [cr_via(8, 0)], [("p0", "t0"), ("t0", "v0"), ("v0", "t1"), ("t1", "p1")])}}
        text = cr.render(a, b, cr.compare(a, b), ["A", "B"])
        self.assertIn("Nets routed differently (1 of 1;", text)
        self.assertIn("| S | 2 | 1/1, 1, 10.0, B.Cu 8, F.Cu 2 | 1/1, 1, 10.0, B.Cu 2, F.Cu 8 |", text)
        # Differences below the 0.05 mm display tolerance stay omitted.
        b_near = {"board": "split", "kicad_unconnected": 0, "zone_nets": [], "nets": {
            "S": cr_net(pads, [cr_track(0, 0, 2.02, 0, "F.Cu"), cr_track(2.02, 0, 10, 0, "B.Cu")],
                        [cr_via(2.02, 0)], [("p0", "t0"), ("t0", "v0"), ("v0", "t1"), ("t1", "p1")])}}
        self.assertIn("Nets routed differently (0 of 1;", cr.render(a, b_near, cr.compare(a, b_near), ["A", "B"]))

    def test_item24_study_scripts_explain_schema_and_legal_width_connectivity(self):
        # Review of #81: followup.py must read `unrouted_details[].explain` (not `pads`), and
        # run_study.py must check legal-width connectivity after excluding sub-minimum tracks so a
        # narrow shortcut does not mask a longer legal-width path.
        import importlib.util
        scripts_dir = os.path.join(HERE, "..", "..", "bench", "sweeps", "2026-11-23_item24-differential-study", "scripts")

        def load_mod(name):
            spec = importlib.util.spec_from_file_location(name, os.path.join(scripts_dir, name + ".py"))
            mod = importlib.util.module_from_spec(spec)
            spec.loader.exec_module(mod)
            return mod

        run_study = load_mod("run_study")
        followup = load_mod("followup")

        pads = [cr_pad("U1", "1", 0, 0), cr_pad("U1", "2", 2, 0)]
        a = {"board": "w", "kicad_unconnected": 2, "zone_nets": [], "nets": {
            "N_ONLY_NARROW": cr_net(pads),
            "N_HAS_LEGAL": cr_net(pads)}}
        b = {"board": "w", "kicad_unconnected": 0, "zone_nets": [], "nets": {
            "N_ONLY_NARROW": cr_net(pads, [cr_track(0, 0, 2, 0, width=0.15)], links=[("p0", "t0"), ("p1", "t0")]),
            "N_HAS_LEGAL": cr_net(pads,
                                  [cr_track(0, 0, 2, 0, width=0.15),
                                   cr_track(0, 0, 0, 5, width=0.20), cr_track(0, 5, 2, 5, width=0.20),
                                   cr_track(2, 5, 2, 0, width=0.20)],
                                  links=[("p0", "t0"), ("p1", "t0"),
                                         ("p0", "t1"), ("t1", "t2"), ("t2", "t3"), ("t3", "p1")])}}
        audit = run_study.audit_width_legality(cr.compare(a, b), b, min_width_mm=0.1995)
        self.assertEqual(audit["requires_sub_min_width"], 1)
        self.assertEqual(audit["has_legal_width_path"], 1)
        self.assertEqual(audit["fr_path_has_sub_min_width"], 2)  # shortest path was narrow on both

        report = {"unrouted_details": [
            {"net": "N_ONLY_NARROW", "explain": [
                {"pad": "U1-1", "conflict_cells": 0, "reverse_cells": 4, "blockers": [{"net": "X"}]}]},
            {"net": "N_HAS_LEGAL", "explain": [
                {"pad": "U1-2", "conflict_cells": 3, "reverse_cells": 0, "blockers": [{"net": "Y"}]}]},
            {"net": "N_BUDGET", "explain": [
                {"pad": "U2-1", "conflict_cells": 0, "reverse_cells": 0, "blockers": []}]}]}
        audit["per_conn"].append({"net": "N_BUDGET", "pad_a": "U2-1", "pad_b": "U2-2", "has_legal_width_path": True})
        xtab = followup.video_width_crosstab(report, audit)
        self.assertEqual(xtab, {
            ("reverse_only", "illegal_<0.20mm"): 1,
            ("copper_blocked", "legal_>=0.20mm"): 1,
            ("no_blocker", "legal_>=0.20mm"): 1,
        })
        self.assertFalse(any(k[0] == "other" for k in xtab))

        # run_hyperroute_checked must delete stale outputs and reject exits other than 0 and 2.
        with tempfile.TemporaryDirectory() as d:
            stale = os.path.join(d, "report.json")
            for ok_code in (0, 2):
                with open(stale, "w", encoding="utf-8") as f:
                    f.write("stale")
                p = followup.run_hyperroute_checked([sys.executable, "-c", f"import sys; sys.exit({ok_code})"], [stale])
                self.assertEqual(p.returncode, ok_code)
                self.assertFalse(os.path.exists(stale))
            with open(stale, "w", encoding="utf-8") as f:
                f.write("stale")
            with self.assertRaises(RuntimeError):
                followup.run_hyperroute_checked([sys.executable, "-c", "import sys; sys.exit(64)"], [stale])
            self.assertFalse(os.path.exists(stale))

            # run_compare_checked must remove stale and partial outputs and raise on nonzero exit.
            cmp_md = os.path.join(d, "cmp.md")
            cmp_js = os.path.join(d, "cmp.json")
            for pth in (cmp_md, cmp_js):
                with open(pth, "w", encoding="utf-8") as f:
                    f.write("stale")
            run_study.run_compare_checked([sys.executable, "-c", "import sys; sys.exit(0)"], (cmp_md, cmp_js))
            self.assertFalse(os.path.exists(cmp_md) or os.path.exists(cmp_js))
            with self.assertRaises(RuntimeError):
                run_study.run_compare_checked(
                    [sys.executable, "-c", f"from pathlib import Path; Path({cmp_js!r}).write_text('partial'); import sys; sys.exit(1)"],
                    (cmp_md, cmp_js),
                )
            self.assertFalse(os.path.exists(cmp_js))

            # run_drc_checked must remove stale reports and reject nonzero exit or missing report.
            drc_js = os.path.join(d, "board.drc.json")
            with open(drc_js, "w", encoding="utf-8") as f:
                f.write('{"violations": ["stale"]}')
            with self.assertRaises(RuntimeError):
                run_study.run_drc_checked([sys.executable, "-c", "import sys; sys.exit(1)"], drc_js)
            self.assertFalse(os.path.exists(drc_js))
            with self.assertRaises(RuntimeError):
                run_study.run_drc_checked([sys.executable, "-c", "import sys; sys.exit(0)"], drc_js)
            rc, parsed = run_study.run_drc_checked(
                [sys.executable, "-c", f"from pathlib import Path; Path({drc_js!r}).write_text('{{\"violations\": []}}')"],
                drc_js,
            )
            self.assertEqual((rc, parsed), (0, {"violations": []}))

            # dump_board must regenerate over an existing dump and remove stale dumps on failure.
            dump_js = os.path.join(d, "sub", "board.routes.json")
            os.makedirs(os.path.dirname(dump_js), exist_ok=True)
            with open(dump_js, "w", encoding="utf-8") as f:
                json.dump({"board": "old", "nets": {}}, f)
            with contextlib.redirect_stdout(io.StringIO()):
                run_study.dump_board("fake.kicad_pcb", dump_js, loader=lambda p: {"board": "new", "src": p})
            with open(dump_js, encoding="utf-8") as f:
                self.assertEqual(json.load(f), {"board": "new", "src": "fake.kicad_pcb"})
            with self.assertRaises(RuntimeError):
                run_study.dump_board("fake.kicad_pcb", dump_js, loader=lambda p: (_ for _ in ()).throw(RuntimeError("boom")))
            self.assertFalse(os.path.exists(dump_js))


class ConvergenceTest(unittest.TestCase):
    """Plan item 28: tools/convergence.py reads how negotiation converged from a report."""

    @staticmethod
    def report(profile=True):
        def net(order, net, exp, solo=0):
            return [order, net, 0, 0.0, 0.0, 9.0, 9.0, exp, solo, 0, 1, 1, [0, 0, 9, 9], [0, 0, 9, 9], [0, 0, 9, 9]]

        def phase(i, nets, conflicts, searches):
            p = {"phase": "negotiate %d" % i, "expansions": sum(n[7] + n[8] for n in nets), "searches": searches,
                 "batched_nets": len(nets), "conflict_nets": len(conflicts)}
            if profile:
                p.update({"net_columns": ready_set.COLUMNS, "nets": nets,
                          "conflict_columns": convergence.CONFLICT_COLUMNS, "conflicts": conflicts})
            return p

        phases = [
            {"phase": "setup", "expansions": 0, "searches": 0, "conflict_nets": -1},
            phase(1, [net(0, 0, 100), net(1, 1, 300), net(2, 2, 600)],
                  [[1, "A", 4, 1, 1, 4, 1, "11"], [2, "B", 4, 1, 1, 4, 1, "21"]], 10),
            phase(2, [net(0, 1, 250, 50), net(1, 2, 700)],
                  [[1, "A", 3, 2, 2, 4, 2, "12"], [2, "B", 3, 2, 2, 4, 2, "22"]], 5),
            phase(3, [net(0, 1, 300), net(1, 2, 700)],
                  [[1, "A", 4, 1, 1, 4, 1, "11"], [2, "B", 4, 1, 1, 4, 1, "21"]], 5),
            phase(4, [net(0, 1, 200), net(1, 2, 300)], [[0, "", 1, 5, 5, 5, 5, "7"], [2, "B", 1, 5, 5, 5, 5, "8"]], 0),
            {"phase": "endgame", "expansions": 40, "searches": 1, "conflict_nets": -1},
        ]
        return {"input": "/some/where/board.dsn", "connections": 9, "connections_routed": 8, "expansions": 3540,
                "phases": phases}

    def test_pass_table(self):
        t = convergence.pass_table(self.report())
        self.assertEqual([r["pass"] for r in t], [1, 2, 3, 4])
        self.assertEqual([r["nets"] for r in t], [3, 2, 2, 2])
        self.assertEqual([r["expansions"] for r in t], [1000, 1000, 1000, 500])
        self.assertEqual([r["conflict_nets"] for r in t], [2, 2, 2, 2])
        self.assertEqual(t[0]["per_search"], 100.0)
        self.assertEqual(t[3]["per_search"], 0.0)  # no search: no division
        self.assertAlmostEqual(t[0]["per_net"], 1000 / 3)
        self.assertEqual(t[0]["top_net_share"], 0.6)
        self.assertEqual(t[1]["top_net_share"], 0.7)  # a net's solo expansions count as its own
        # Without --profile-nets the table is still there, from the pass's own totals.
        plain = convergence.pass_table(self.report(profile=False))
        self.assertEqual([r["nets"] for r in plain], [3, 2, 2, 2])
        self.assertEqual([r["top_net_share"] for r in plain], [None] * 4)
        self.assertEqual(convergence.pass_table({}), [])

    def test_streaks_and_repeated_cells(self):
        hist = convergence.conflict_history(self.report())
        self.assertEqual([sorted(h) for h in hist], [[1, 2], [1, 2], [1, 2], [0, 2]])
        st = convergence.streaks(hist)
        self.assertEqual(st[0], {1: (1, 0), 2: (1, 0)})
        self.assertEqual(st[1], {1: (2, 0), 2: (2, 0)})
        self.assertEqual(st[2], {1: (3, 2), 2: (3, 2)})  # the cells of two passes ago
        self.assertEqual(st[3], {0: (1, 0), 2: (4, 0)})  # net 1 is out; net 0 is new
        # A net that leaves and comes back starts its streak again, and its cells are remembered.
        back = convergence.streaks([{5: {"cells_hash": "a"}}, {}, {5: {"cells_hash": "a"}}])
        self.assertEqual(back, [{5: (1, 0)}, {}, {5: (1, 2)}])
        self.assertEqual(convergence.conflict_history(self.report(profile=False)), [{}, {}, {}, {}])

    def test_summary_and_tail(self):
        s = convergence.summary(self.report(), last=3)
        self.assertEqual((s["board"], s["passes"], s["negotiation_expansions"], s["expansions"]), ("board", 4, 3500, 3540))
        self.assertEqual((s["first_pass_expansions"], s["last_pass_expansions"]), (1000, 500))
        self.assertTrue(s["has_conflict_record"])
        # Passes 2 to 4: net 2 in all three, nets 0, 1 and 2 in any; 6 entries, 2 at earlier cells.
        self.assertEqual((s["last_nets_in_every_pass"], s["last_nets_in_any_pass"]), (1, 3))
        self.assertEqual((s["last_conflict_entries"], s["last_entries_at_earlier_cells"]), (6, 2))
        self.assertEqual([t["pass"] for t in s["tail"]], [2, 3, 4])
        a = s["tail"][1]["nets"][0]
        self.assertEqual((a["net"], a["name"], a["vertices"], a["box"]), (1, "A", 4, [1, 1, 4, 1]))
        self.assertEqual((a["in_conflict_for"], a["same_cells_as_passes_ago"], a["expansions_this_pass"]), (3, 2, 300))
        self.assertEqual(s["tail"][0]["nets"][0]["expansions_this_pass"], 300)  # 250 in its batch and 50 alone
        self.assertIsNone(s["tail"][2]["nets"][0]["expansions_this_pass"])  # net 0 was not routed in pass 4
        # More passes asked for than there are: all of them.
        self.assertEqual(len(convergence.summary(self.report(), last=50)["tail"]), 4)
        empty = convergence.summary({"phases": []})
        self.assertEqual((empty["passes"], empty["negotiation_expansions"], empty["tail"]), (0, 0, []))
        self.assertFalse(empty["has_conflict_record"])
        self.assertEqual((empty["first_pass_expansions"], empty["last_nets_in_every_pass"]), (0, 0))

    def test_text_and_markdown(self):
        s = convergence.summary(self.report(), last=2)
        text = convergence.text(s)
        self.assertIn("board: 8/9 routed, 4 passes, 3500 expansions in negotiation of 3540 in all", text)
        self.assertIn("last 2 passes: 1 nets in conflict in every one, 3 in any; 2 of 4 entries are at the cells of an earlier pass", text)
        self.assertIn("in conflict for 3 passes, the cells of 2 passes ago, 300 expansions", text)
        self.assertIn("  pass 4:", text)
        self.assertRegex(text, r"\n    0 +1 vertices in x 5\.\.5 y 5\.\.5, in conflict for 1 passes\n")  # no name, not routed
        plain = convergence.text(convergence.summary(self.report(profile=False)))
        self.assertNotIn("last ", plain)
        self.assertIn("     -", plain)  # no per-net figures
        md = convergence.markdown([s, convergence.summary({"phases": []})])
        self.assertIn("| board | 8/9 | 4 | 3500 | 1000 | 500 | 0.50 | 2 | 2 |", md)
        self.assertIn("| 2 | 2 | 5 | 1000 | 500 | 2 |", md)
        self.assertIn("|  | None/None | 0 | 0 | 0 | 0 | - | - | - |", md)

    def test_compare(self):
        cand = self.report()
        cand["phases"] = cand["phases"][:3]
        cand["expansions"] = 1770
        cand["connections_routed"] = 9
        c = convergence.compare(self.report(), cand)
        self.assertEqual((c["routed"], c["passes"], c["negotiation_expansions"], c["expansions"]),
                         ((8, 9), (4, 2), (3500, 2000), (3540, 1770)))
        self.assertEqual(c["ratio"], 0.5)
        self.assertIn("routed 8 -> 9 of 9, passes 4 -> 2, negotiation 3500 -> 2000, all 3540 -> 1770 (0.500x)",
                      convergence.compare_text(c))
        zero = convergence.compare({"phases": [], "expansions": 0}, cand)
        self.assertIsNone(zero["ratio"])
        self.assertIn("(-)", convergence.compare_text(zero))

    def test_main(self):
        with tempfile.TemporaryDirectory() as d:
            a, b, out = os.path.join(d, "a.json"), os.path.join(d, "b.json"), os.path.join(d, "out.json")
            for path, profile in ((a, True), (b, False)):
                with open(path, "w", encoding="utf-8") as f:
                    json.dump(self.report(profile), f)
            buf = io.StringIO()
            with contextlib.redirect_stdout(buf):
                self.assertEqual(convergence.main([a, b, "--last", "2", "--json", out]), 0)
            self.assertEqual(buf.getvalue().count("board: 8/9 routed"), 2)
            with open(out, encoding="utf-8") as f:
                saved = json.load(f)
            self.assertEqual([s["passes"] for s in saved], [4, 4])
            buf = io.StringIO()
            with contextlib.redirect_stdout(buf):
                self.assertEqual(convergence.main([a, "--markdown"]), 0)
            self.assertIn("| pass | nets | searches | expansions | exp/net | in conflict |", buf.getvalue())
            buf = io.StringIO()
            with contextlib.redirect_stdout(buf):
                self.assertEqual(convergence.main(["--compare", a, b]), 0)
            self.assertIn("(1.000x)", buf.getvalue())
            for bad in (["--compare", a], [a, "--last", "0"], []):
                with self.assertRaises(SystemExit), contextlib.redirect_stderr(io.StringIO()):
                    convergence.main(bad)


class HiddenRunner(unittest.TestCase):
    def test_hidden_cli_options_and_errors(self):
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            self.assertEqual(hidden.main([]), 64)
            self.assertEqual(hidden.main(["--"]), 64)
            self.assertEqual(hidden.main(["--help"]), 0)
            self.assertEqual(hidden.main(["-h"]), 0)
        self.assertIn("Usage:", out.getvalue())
        self.assertIn("Usage:", err.getvalue())
        seen = []

        def fake_run(cmd):
            seen.append(cmd)
            return subprocess.CompletedProcess(cmd, 9)

        with mock.patch.object(hidden, "run_hidden", side_effect=fake_run):
            self.assertEqual(hidden.main(["--", "ctest", "--help"]), 9)
            self.assertEqual(hidden.main(["ctest", "-j", "8"]), 9)
        self.assertEqual(seen, [["ctest", "--help"], ["ctest", "-j", "8"]])
        with mock.patch.object(hidden, "run_hidden", side_effect=KeyboardInterrupt):
            self.assertEqual(hidden.main(["ctest"]), 130)
        err = io.StringIO()
        with mock.patch.object(hidden, "run_hidden", side_effect=FileNotFoundError("missing")), \
                contextlib.redirect_stderr(err):
            self.assertEqual(hidden.main(["no-such-tool"]), 127)
        self.assertIn("no-such-tool", err.getvalue())

    def test_popen_and_run_hidden_flags_and_forwarding(self):
        with mock.patch.object(kr.os, "name", "posix"), mock.patch.object(kr.subprocess, "Popen") as popen, \
                mock.patch.object(kr.subprocess, "run") as srun:
            kr.popen_hidden(["cmd"], stdout=subprocess.PIPE)
            popen.assert_called_once_with(["cmd"], stdout=subprocess.PIPE)
            kr.run_hidden(["cmd"])
            srun.assert_called_once_with(["cmd"], input=None, capture_output=False, timeout=None, check=False)

        with mock.patch.object(kr.os, "name", "nt"), mock.patch.object(kr.subprocess, "Popen") as popen, \
                mock.patch.object(kr.subprocess, "run") as srun:
            kr.popen_hidden(["cmd"], creationflags=0x200)
            self.assertEqual(popen.call_args.kwargs["creationflags"], 0x200 | kr.CREATE_NO_WINDOW)
            with self.assertRaises(ValueError):
                kr.run_hidden(["cmd"], capture_output=True, stdout=subprocess.PIPE)
            with self.assertRaises(ValueError):
                kr.run_hidden(["cmd"], input=b"x", stdin=subprocess.PIPE)

        raw = io.BytesIO()
        target = mock.Mock(buffer=raw)
        kr._forward_stream(io.BytesIO(b"raw\xff"), target, "utf-8", "replace")
        self.assertEqual(raw.getvalue(), b"raw\xff")
        broken = mock.Mock()
        broken.buffer.write.side_effect = BrokenPipeError()
        kr._forward_stream(io.BytesIO(b"abc"), broken, "utf-8", "replace")
        kr._forward_stream(io.BytesIO(b"abc"), None, "utf-8", "replace")


class CopperAuditHistory(unittest.TestCase):
    def test_quality_keeps_classes_and_does_not_invent_old_results(self):
        old = bh.condense({"board": "old"})
        self.assertNotIn("quality", old)
        self.assertNotIn("designer_quality", old)
        ours = {"board": {"bus_coherence": None}, "classes": {"USB": {"jogs": 0}}}
        designer = {"board": {"jogs": 3}, "classes": {}}
        row = bh.condense({"router": {"quality": ours}, "designer_quality": designer})
        self.assertEqual(row["quality"], ours)
        self.assertEqual(row["designer_quality"], designer)

    def test_clearance_ratios_keep_precision_and_missing_values(self):
        row = {"board": "sample", "score": kr.score(1, 0), "route_seconds": 1, "new_violations": []}
        self.assertNotIn("clearance_min_ratio", bh.condense(row))
        for minimum, share in [(1.000123456, 1 / 3), (None, None)]:
            row["router"] = {"clearance_min_ratio": minimum, "tight_segment_share": share}
            record = bh.condense(row)
            self.assertEqual(record["clearance_min_ratio"], minimum)
            self.assertEqual(record["tight_segment_share"], share)

    def test_condense_and_quality_table(self):
        row = {
            "board": "interf_u",
            "score": {"routed": 197, "connections": 200, "off_board": 0},
            "route_seconds": 1.25,
            "new_violations": [],
            "copper": {"vias": 67, "tracks": 420, "track_mm": 1234.5},
            "router": {
                "expansions": 28000000,
                "seconds": 1.2,
                "copper_audit": {
                    "vias": 67,
                    "segments": 420,
                    "track_mm": 1234.5678,
                    "right_angle_corners": 3,
                    "acute_corners": 1,
                    "stubs": 0,
                    "vias_in_smd_pads": 2,
                    "width_changes_neckdown": 4,
                    "width_changes_other": 0,
                    "close_run_mm": 12.3456,
                },
            },
        }
        c = bh.condense(row)
        self.assertIn("audit", c)
        self.assertEqual(c["audit"]["vias"], 67)
        self.assertEqual(c["audit"]["segments"], 420)
        self.assertEqual(c["audit"]["track_mm"], 1234.568)
        self.assertEqual(c["audit"]["right_angle_corners"], 3)
        self.assertEqual(c["audit"]["acute_corners"], 1)
        self.assertEqual(c["audit"]["stubs"], 0)
        self.assertEqual(c["audit"]["vias_in_smd_pads"], 2)
        self.assertEqual(c["audit"]["width_changes_neckdown"], 4)
        self.assertEqual(c["audit"]["width_changes_other"], 0)
        self.assertEqual(c["audit"]["close_run_mm"], 12.346)
        self.assertEqual(bh.quality_table([{"board": "interf_u"}], ["interf_u"]), [])
        tbl = bh.quality_table([c], ["interf_u"])
        self.assertTrue(any("| board | vias | segments |" in line for line in tbl))
        self.assertTrue(any("| interf_u | 67 | 420 | 1234.6 | 3 | 1 | 0 | 2 | 4/0 | 12.35 |" in line for line in tbl))

    def test_prepare_keep_pours_preserves_pour_only_rule_area(self):
        pcb = (
            '(kicad_pcb (version 20241229) (generator "test")\n'
            '  (layers (0 "F.Cu" signal) (31 "B.Cu" signal) (44 "Edge.Cuts" user))\n'
            '  (net 0 "") (net 1 "GND")\n'
            '  (gr_rect (start 0 0) (end 40 30) (stroke (width 0.1) (type solid)) (fill none) (layer "Edge.Cuts"))\n'
            '  (footprint "Test:FP" (layer "F.Cu") (at 10 15)\n'
            '    (property "Reference" "U1")\n'
            '    (pad "1" smd rect (at 0 0) (size 0.8 0.8) (layers "F.Cu") (net 1 "GND")))\n'
            '  (zone (net 1) (net_name "GND") (layer "B.Cu")\n'
            '    (polygon (pts (xy 2 2) (xy 38 2) (xy 38 28) (xy 2 28))))\n'
            '  (zone (net 0) (net_name "") (layers "F.Cu" "B.Cu") (name "POUR_ONLY_STRIP")\n'
            '    (keepout (tracks allowed) (vias allowed) (pads allowed) (copperpour not_allowed) (footprints allowed))\n'
            '    (polygon (pts (xy 18 2) (xy 22 2) (xy 22 28) (xy 18 28))))\n'
            ')\n'
        )
        with tempfile.TemporaryDirectory() as d:
            src = os.path.join(d, "b.kicad_pcb")
            with open(src, "w", encoding="utf-8") as f:
                f.write(pcb)
            stripped, dsn, pours = kr.prepare(src, os.path.join(d, "noswig"), keep_pours=True,
                                              reader=kr.BoardReader(no_swig=True))
            self.assertEqual(pours, ["GND"])
            with open(stripped, encoding="utf-8") as f:
                self.assertIn("POUR_ONLY_STRIP", f.read())
            with open(dsn, encoding="utf-8") as f:
                dsn_txt = f.read()
            self.assertNotIn("POUR_ONLY_STRIP", dsn_txt)
            self.assertNotIn("(keepout", dsn_txt)
            try:
                import pcbnew  # noqa: F401
            except ImportError:
                pcbnew = None
            if pcbnew is not None:
                s2, d2, p2 = kr.prepare(src, os.path.join(d, "swig"), keep_pours=True,
                                        reader=kr.BoardReader(no_swig=False))
                self.assertEqual(p2, ["GND"])
                with open(s2, encoding="utf-8") as f:
                    self.assertIn("POUR_ONLY_STRIP", f.read())
                with open(d2, encoding="utf-8") as f:
                    self.assertNotIn("POUR_ONLY_STRIP", f.read())


class CheckEnvTests(unittest.TestCase):
    def test_macos_demo_paths_can_be_used_for_record_and_repeat(self):
        root = "/Library/Application Support/kicad/demos"
        with mock.patch.object(os.path, "isdir", side_effect=lambda path: path == root), \
                mock.patch.object(os.path, "exists", return_value=True):
            self.assertEqual(kr.find_demo_root(), root)
            self.assertEqual(bench.demo_boards(), [os.path.join(root, name + ".kicad_pcb")
                                                   for name in bench.DEMOS])

    def test_macos_env_parses_perflevels_power_thermal_and_warnings(self):
        sysctls = {
            "hw.model": "Mac17,6",
            "kern.osproductversion": "27.3",
            "kern.osversion": "26C62",
            "machdep.cpu.brand_string": "Apple M5 Max",
            "hw.physicalcpu": "18",
            "hw.logicalcpu": "18",
            "hw.activecpu": "18",
            "hw.memsize": str(128 * 1024 ** 3),
            "hw.nperflevels": "2",
            "hw.perflevel0.name": "Super",
            "hw.perflevel0.physicalcpu": "6",
            "hw.perflevel0.logicalcpu": "6",
            "hw.perflevel1.name": "Performance",
            "hw.perflevel1.physicalcpu": "12",
            "hw.perflevel1.logicalcpu": "12",
        }

        def fake_cmd(cmd, timeout=15):
            if cmd[:2] == ["sysctl", "-n"]:
                return sysctls.get(cmd[2])
            if cmd == ["pmset", "-g", "batt"]:
                return "Now drawing from 'AC Power'\n -InternalBattery-0\t80%; AC attached; not charging"
            if cmd == ["pmset", "-g"]:
                return " sleep 0 (sleep prevented by caffeinate, apsd)\n powermode 0\n"
            if cmd == ["pmset", "-g", "therm"]:
                return ("Note: No thermal warning level has been recorded\n"
                        "Note: No performance warning level has been recorded\n")
            if cmd == ["kicad-cli", "version"]:
                return "10.0.9"
            if cmd == ["ps", "-eo", "comm="]:
                return "/bin/zsh\n/usr/sbin/syslogd\n"
            return None

        with mock.patch.object(bench.platform, "system", return_value="Darwin"), \
                mock.patch.object(bench.platform, "machine", return_value="arm64"), \
                mock.patch.object(bench, "_probe_cmd", side_effect=fake_cmd), \
                mock.patch.object(bench, "_pcbnew", return_value=None), \
                mock.patch.object(bench, "_macos_thermal_state", return_value=(0, "nominal")):
            env = bench.collect_env()
        self.assertEqual(env["model"], "Mac17,6")
        self.assertEqual(env["os_version"], "macOS 27.3 (26C62)")
        self.assertEqual(env["cpu"]["brand"], "Apple M5 Max")
        self.assertEqual(env["cpu"]["active_cpus"], 18)
        self.assertEqual(env["cpu"]["performance_cpus"], 18)
        self.assertEqual(env["cpu"]["efficiency_cpus"], 0)
        self.assertEqual(len(env["cpu"]["perflevels"]), 2)
        self.assertEqual(env["power"]["source"], "ac")
        self.assertEqual(env["power"]["battery_percent"], 80)
        self.assertEqual(env["power"]["power_mode"], "automatic")
        self.assertFalse(env["power"]["low_power_mode"])
        self.assertEqual(env["power"]["sleep_prevented_by"], ["caffeinate", "apsd"])
        self.assertEqual(env["thermal"]["state"], "nominal")
        self.assertFalse(env["thermal"]["throttled"])
        self.assertEqual(env["kicad"]["cli_version"], "10.0.9")
        text = bench.format_env(env)
        self.assertIn("Apple M5 Max", text)
        self.assertIn("levels=[Super=6, Performance=12]", text)
        self.assertIn("source=ac", text)
        self.assertIn("throttled=no", text)

    def test_macos_env_detects_efficiency_cores_battery_low_power_and_throttling(self):
        sysctls = {
            "hw.model": "Mac16,11",
            "kern.osproductversion": "15.4",
            "kern.osversion": "24E248",
            "machdep.cpu.brand_string": "Apple M4 Pro",
            "hw.physicalcpu": "14",
            "hw.logicalcpu": "14",
            "hw.activecpu": "14",
            "hw.nperflevels": "2",
            "hw.perflevel0.name": "Performance",
            "hw.perflevel0.physicalcpu": "10",
            "hw.perflevel0.logicalcpu": "10",
            "hw.perflevel1.name": "Efficiency",
            "hw.perflevel1.physicalcpu": "4",
            "hw.perflevel1.logicalcpu": "4",
        }

        def fake_cmd(cmd, timeout=15):
            if cmd[:2] == ["sysctl", "-n"]:
                return sysctls.get(cmd[2])
            if cmd == ["pmset", "-g", "batt"]:
                return "Now drawing from 'Battery Power'\n -InternalBattery-0\t42%; discharging"
            if cmd == ["pmset", "-g"]:
                return " powermode 1\n lowpowermode 1\n"
            if cmd == ["pmset", "-g", "therm"]:
                return "CPU_Speed_Limit = 75\nCPU_Available_CPUs = 12\nCPU_Scheduler_Limit = 80\n"
            if cmd == ["kicad-cli", "version"]:
                return "10.0.9"
            if cmd == ["ps", "-eo", "comm="]:
                return "/bin/zsh\n/usr/sbin/syslogd\n"
            return None

        with mock.patch.object(bench.platform, "system", return_value="Darwin"), \
                mock.patch.object(bench.platform, "machine", return_value="arm64"), \
                mock.patch.object(bench, "_probe_cmd", side_effect=fake_cmd), \
                mock.patch.object(bench, "_pcbnew", return_value=None), \
                mock.patch.object(bench, "_macos_thermal_state", return_value=(2, "serious")):
            env = bench.collect_env()
        self.assertEqual(env["cpu"]["performance_cpus"], 10)
        self.assertEqual(env["cpu"]["efficiency_cpus"], 4)
        self.assertEqual(env["power"]["source"], "battery")
        self.assertEqual(env["power"]["power_mode"], "low_power")
        self.assertTrue(env["power"]["low_power_mode"])
        self.assertTrue(env["thermal"]["throttled"])
        self.assertEqual(env["thermal"]["cpu_speed_limit"], 75)
        self.assertEqual(env["thermal"]["cpu_available_cpus"], 12)
        self.assertEqual(env["thermal"]["cpu_scheduler_limit"], 80)
        warnings = "\n".join(env["warnings"])
        self.assertIn("battery power", warnings)
        self.assertIn("Low Power Mode", warnings)
        self.assertIn("Thermal limit", warnings)
        text = bench.format_env(env)
        self.assertIn("cpu_speed_limit=75", text)
        self.assertIn("Warning:", text)

    def test_linux_env_reads_cpuinfo_power_and_thermal(self):
        with tempfile.TemporaryDirectory() as d:
            ps = os.path.join(d, "ps")
            os.makedirs(os.path.join(ps, "AC"))
            os.makedirs(os.path.join(ps, "BAT0"))
            with open(os.path.join(ps, "AC", "type"), "w", encoding="utf-8") as f:
                f.write("Mains\n")
            with open(os.path.join(ps, "AC", "online"), "w", encoding="utf-8") as f:
                f.write("1\n")
            with open(os.path.join(ps, "BAT0", "type"), "w", encoding="utf-8") as f:
                f.write("Battery\n")
            with open(os.path.join(ps, "BAT0", "capacity"), "w", encoding="utf-8") as f:
                f.write("95\n")
            tz = os.path.join(d, "tz")
            os.makedirs(os.path.join(tz, "thermal_zone0"))
            with open(os.path.join(tz, "thermal_zone0", "temp"), "w", encoding="utf-8") as f:
                f.write("48500\n")
            cpuinfo = os.path.join(d, "cpuinfo")
            with open(cpuinfo, "w", encoding="utf-8") as f:
                f.write("model name\t: AMD Ryzen 9 9950X3D2\n")
            meminfo = os.path.join(d, "meminfo")
            with open(meminfo, "w", encoding="utf-8") as f:
                f.write("MemTotal:       131072000 kB\n")
            gov = os.path.join(d, "gov")
            with open(gov, "w", encoding="utf-8") as f:
                f.write("performance\n")

            real_open = open
            real_isdir = os.path.isdir
            real_listdir = os.listdir

            def fake_open(path, *a, **kw):
                mapping = {
                    "/proc/cpuinfo": cpuinfo,
                    "/proc/meminfo": meminfo,
                    "/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor": gov,
                }
                if path in mapping:
                    return real_open(mapping[path], *a, **kw)
                if isinstance(path, str) and path.startswith("/sys/class/power_supply"):
                    return real_open(path.replace("/sys/class/power_supply", ps, 1), *a, **kw)
                if isinstance(path, str) and path.startswith("/sys/class/thermal"):
                    return real_open(path.replace("/sys/class/thermal", tz, 1), *a, **kw)
                return real_open(path, *a, **kw)

            def fake_isdir(path):
                if path == "/sys/class/power_supply":
                    return True
                if path == "/sys/class/thermal":
                    return True
                return real_isdir(path)

            def fake_listdir(path):
                if path == "/sys/class/power_supply":
                    return real_listdir(ps)
                if path == "/sys/class/thermal":
                    return real_listdir(tz)
                return real_listdir(path)

            with mock.patch.object(bench.platform, "system", return_value="Linux"), \
                    mock.patch.object(bench.platform, "machine", return_value="x86_64"), \
                    mock.patch.object(bench.os, "name", "posix"), \
                    mock.patch.object(bench, "_probe_cmd", side_effect=lambda cmd, timeout=15: "10.0.9" if cmd[0] == "kicad-cli" else "/usr/bin/clang\n"), \
                    mock.patch.object(bench, "_pcbnew", return_value=None), \
                    mock.patch("builtins.open", side_effect=fake_open), \
                    mock.patch.object(bench.os.path, "isdir", side_effect=fake_isdir), \
                    mock.patch.object(bench.os, "listdir", side_effect=fake_listdir):
                env = bench.collect_env()
            self.assertFalse(env["slot"]["exclusive"])
            self.assertEqual(env["slot"]["competing_processes"], ["clang"])
            self.assertTrue(any("Competing processes" in w for w in env["warnings"]))
            self.assertEqual(env["cpu"]["brand"], "AMD Ryzen 9 9950X3D2")
            self.assertEqual(env["memory_bytes"], 131072000 * 1024)
            self.assertEqual(env["power"]["source"], "ac")
            self.assertEqual(env["power"]["battery_percent"], 95)
            self.assertEqual(env["power"]["power_mode"], "performance")
            self.assertEqual(env["thermal"]["notes"], ["max_zone_c=48.5"])

    def test_windows_env_reads_registry_and_power_status(self):
        class Key:
            def __enter__(self):
                return self

            def __exit__(self, *a):
                return False

        class Winreg:
            HKEY_LOCAL_MACHINE = "HKLM"

            @staticmethod
            def OpenKey(root, path):
                return Key()

            @staticmethod
            def QueryValueEx(key, value):
                return "AMD Ryzen 9 9950X3D2", 1

        class FakeKernel:
            @staticmethod
            def GetSystemPowerStatus(ptr):
                arr = bench.ctypes.cast(ptr, bench.ctypes.POINTER(bench.ctypes.c_ubyte))
                arr[0] = 1
                arr[2] = 100
                return 1

        with mock.patch.object(bench.platform, "system", return_value="Windows"), \
                mock.patch.object(bench.platform, "machine", return_value="AMD64"), \
                mock.patch.object(bench.os, "name", "nt"), \
                mock.patch.dict(sys.modules, {"winreg": Winreg}), \
                mock.patch.object(bench.ctypes, "WinDLL", create=True, return_value=FakeKernel()), \
                mock.patch.object(bench, "_pcbnew", return_value=None), \
                mock.patch.object(bench, "_probe_cmd", side_effect=["10.0.9", '"explorer.exe","1"\n"cl.exe","2"', "High performance"]):
            env = bench.collect_env()
        self.assertEqual(env["slot"]["competing_processes"], ["cl.exe"])
        self.assertEqual(env["cpu"]["brand"], "AMD Ryzen 9 9950X3D2")
        self.assertEqual(env["power"]["source"], "ac")
        self.assertEqual(env["power"]["battery_percent"], 100)
        self.assertEqual(env["power"]["power_mode"], "High performance")

    def test_cli_check_env_writes_json_and_prints_report(self):
        sample = {
            "platform": "Darwin", "machine": "arm64", "os_version": "macOS 27.3", "model": "Mac17,6",
            "cpu": {"brand": "Apple M5 Max", "logical_cpus": 18, "physical_cpus": 18, "active_cpus": 18,
                    "perflevels": [{"level": 0, "name": "Super", "physical_cpus": 6, "logical_cpus": 6}],
                    "performance_cpus": 6, "efficiency_cpus": 0},
            "memory_bytes": 128 * 1024 ** 3,
            "power": {"source": "ac", "battery_percent": 80, "power_mode": "automatic",
                      "power_mode_raw": 0, "low_power_mode": False, "sleep_prevented_by": []},
            "thermal": {"state": "nominal", "state_code": 0, "cpu_speed_limit": None,
                        "cpu_available_cpus": None, "cpu_scheduler_limit": None,
                        "throttled": False, "notes": []},
            "kicad": {"cli_version": "10.0.9", "python_has_pcbnew": True, "pcbnew_version": "10.0.9"},
            "warnings": [],
        }
        with tempfile.TemporaryDirectory() as d:
            out_json = os.path.join(d, "env.json")
            buf = io.StringIO()
            with mock.patch.object(bench, "collect_env", return_value=sample), \
                    mock.patch.object(sys, "argv", ["bench.py", "--check-env", "--json", out_json]), \
                    contextlib.redirect_stdout(buf):
                rc = bench.main()
            self.assertEqual(rc, 0)
            self.assertIn("Host: Darwin arm64", buf.getvalue())
            self.assertIn("pcbnew_version=10.0.9", buf.getvalue())
            with open(out_json, encoding="utf-8") as f:
                saved = json.load(f)
            self.assertEqual(saved["cpu"]["brand"], "Apple M5 Max")

    def test_mac_series_renders_dedicated_note_and_darwin_machine_description(self):
        with mock.patch.object(bh.os, "name", "posix"), \
                mock.patch.object(bh.sys, "platform", "darwin"), \
                mock.patch.object(bh, "run_hidden", return_value=mock.Mock(stdout="Apple M5 Max\n")):
            self.assertTrue(bh.machine_description().endswith(", Apple M5 Max"))
        sample_run = {
            "schema": 2, "label": "Mac M5 Max demos run 1", "commit": "abcdef123456",
            "date": "2026-12-25", "machine": "MacBook Pro (Mac17,6), Apple M5 Max",
            "kicad": "10.0.9", "settings": "18 threads", "notes": "", "versions": {},
            "series": "mac", "synthetic": False,
            "routers": {"hyperroute": [{"board": "ecc83-pp", "routed": 20, "connections": 20,
                                        "measure": "kicad", "seconds": 0.02, "new_violations": 0}]},
        }
        text = "\n".join(bh.series_section("mac", [sample_run]))
        self.assertIn("## Series `mac`", text)
        self.assertIn("Apple timing protocol", text)
        self.assertIn("Never compare seconds here with PC or cloud records", text)

    def test_ab_bench_macos_slot_and_timing_guard(self):
        with mock.patch.object(ab_bench.os, "name", "posix"), \
                mock.patch.object(ab_bench.sys, "platform", "darwin"), \
                mock.patch.object(ab_bench, "_command_text", side_effect=[
                    "/bin/zsh\n/usr/sbin/syslogd\n",
                    "/Library/Developer/CommandLineTools/usr/bin/clang\n",
                    "",
                ]):
            ab_bench._check_slot(["/tmp/hyperroute"])
            with self.assertRaisesRegex(ValueError, "Other processes use the Mac"):
                ab_bench._check_slot(["/tmp/hyperroute"])
            with self.assertRaisesRegex(ValueError, "Cannot verify"):
                ab_bench._check_slot([])

        ok_env = {
            "cpu": {"physical_cpus": 18},
            "power": {"source": "ac", "power_mode": "automatic", "low_power_mode": False},
            "thermal": {
                "state": "nominal",
                "state_code": 0,
                "cpu_speed_limit": None,
                "cpu_available_cpus": None,
                "cpu_scheduler_limit": None,
                "throttled": False,
                "notes": ["Note: No thermal warning level has been recorded"],
            },
        }
        batt_env = dict(ok_env, power={"source": "battery", "power_mode": "automatic", "low_power_mode": False})
        low_env = dict(ok_env, power={"source": "ac", "power_mode": "low_power", "low_power_mode": True})
        hot_env = dict(ok_env, thermal={"state": "serious", "state_code": 2, "cpu_speed_limit": 75,
                                        "throttled": True, "notes": ["CPU_Speed_Limit = 75"]})
        with mock.patch.object(bench, "collect_env", return_value=ok_env):
            st = ab_bench._macos_timing_state()
            self.assertEqual(st["source"], "ac")
            self.assertEqual(st["power_mode"], "automatic")
            self.assertFalse(st["low_power_mode"])
            self.assertEqual(st["thermal_state"], "nominal")
        for bad, pat in ((batt_env, "AC power"), (low_env, "Low Power Mode"), (hot_env, "Thermal throttling")):
            with mock.patch.object(bench, "collect_env", return_value=bad):
                with self.assertRaisesRegex(ValueError, pat):
                    ab_bench._macos_timing_state()

        fake_proc = mock.Mock()
        fake_proc.poll.return_value = None
        proto = {}
        with mock.patch.object(ab_bench.os, "name", "posix"), \
                mock.patch.object(ab_bench.sys, "platform", "darwin"), \
                mock.patch.object(ab_bench, "_macos_timing_state", side_effect=[
                    {"source": "ac", "power_mode": "automatic", "low_power_mode": False, "thermal_state": "nominal"},
                    {"source": "ac", "power_mode": "automatic", "low_power_mode": False, "thermal_state": "fair"},
                ]), \
                mock.patch.object(ab_bench.shutil, "which", return_value="/usr/bin/caffeinate"), \
                mock.patch.object(ab_bench.subprocess, "Popen", return_value=fake_proc) as popen, \
                mock.patch.object(ab_bench, "_clocks", return_value=(10.0, 10.0)):
            with ab_bench._timing_guard(proto):
                pass
        self.assertTrue(popen.called)
        self.assertEqual(popen.call_args[0][0][:3], ["/usr/bin/caffeinate", "-dims", "-w"])
        self.assertTrue(fake_proc.terminate.called)
        self.assertEqual(proto["drift_s"], 0.0)
        self.assertEqual(proto["after"]["thermal_state"], "fair")

    def test_ab_bench_macos_rejects_unverifiable_power_thermal_and_sleep_guard(self):
        # Verify valid macOS conditions through bench.collect_env() and ab_bench._timing_guard().
        def make_probe(batt="Now drawing from 'AC Power'",
                       settings=" sleep 0 (sleep prevented by caffeinate)\n powermode 0\n",
                       therm="Note: No thermal warning level has been recorded\n",
                       phys="18"):
            def probe(cmd, *args, **kwargs):
                if cmd == ["sysctl", "-n", "hw.physicalcpu"]:
                    return phys
                if cmd == ["pmset", "-g", "batt"]:
                    return batt
                if cmd == ["pmset", "-g"]:
                    return settings
                if cmd == ["pmset", "-g", "therm"]:
                    return therm
                if cmd == ["kicad-cli", "version"]:
                    return "10.0.9"
                return None
            return probe

        def run_macos_state(probe, thermal=(0, "nominal")):
            with mock.patch.object(bench.platform, "system", return_value="Darwin"), \
                    mock.patch.object(bench, "_probe_cmd", side_effect=probe), \
                    mock.patch.object(bench, "_pcbnew", return_value=None), \
                    mock.patch.object(bench, "_macos_thermal_state", return_value=thermal):
                return ab_bench._macos_timing_state()

        # Valid automatic mode with documented no-warning notes passes.
        st_auto = run_macos_state(
            make_probe(
                therm=(
                    "Note: No thermal warning level has been recorded\n"
                    "\n"
                    "Note: No performance warning level has been recorded\n"
                    "Note: No CPU power status has been recorded\n"
                ),
            ),
            thermal=(0, "nominal"),
        )
        self.assertEqual(st_auto["power_mode"], "automatic")
        self.assertFalse(st_auto["low_power_mode"])
        self.assertEqual(st_auto["thermal_state"], "nominal")
        # Valid high-power mode with notify header and numeric limits passes.
        st_fair = run_macos_state(
            make_probe(
                settings=" sleep 0\n powermode 2\n",
                therm=(
                    "2026-12-26 12:00:00 +0000 CPU Power notify\n"
                    "\tCPU_Speed_Limit = 100\n"
                    "\tCPU_Available_CPUs = 18\n"
                    "\tCPU_Scheduler_Limit = 100\n"
                ),
            ),
            thermal=(1, "fair"),
        )
        self.assertEqual(st_fair["power_mode"], "high_power")
        self.assertEqual(st_fair["thermal_state"], "fair")
        self.assertEqual(st_fair["cpu_speed_limit"], 100)

        # Missing or unverifiable probe data must fail cleanly.
        probe_cases = [
            ("missing pmset -g batt", make_probe(batt=None), (0, "nominal"), "AC power"),
            ("battery power", make_probe(batt="Now drawing from 'Battery Power'"), (0, "nominal"), "AC power"),
            ("missing pmset -g", make_probe(settings=None), (0, "nominal"), "Low Power Mode"),
            ("unreadable pmset -g", make_probe(settings=" sleep 10\n"), (0, "nominal"), "Low Power Mode"),
            ("lowpowermode only without powermode", make_probe(settings=" lowpowermode 0\n"), (0, "nominal"), "power mode"),
            ("unknown powermode code", make_probe(settings=" powermode 9\n"), (0, "nominal"), "power mode"),
            ("low power mode enabled", make_probe(settings=" powermode 1\n"), (0, "nominal"), "Low Power Mode"),
            ("missing NSProcessInfo", make_probe(), (None, "unknown"), "thermal state"),
            ("unknown NSProcessInfo code", make_probe(), (9, "unknown(9)"), "thermal state"),
            ("serious NSProcessInfo state", make_probe(), (2, "serious"), "Thermal throttling"),
            ("missing pmset -g therm", make_probe(therm=None), (0, "nominal"), "thermal limits from pmset"),
            ("empty pmset -g therm", make_probe(therm=""), (0, "nominal"), "thermal limits from pmset"),
            ("notify header only", make_probe(therm="2026-12-26 12:00:00 +0000 CPU Power notify\n"), (0, "nominal"), "thermal limits from pmset"),
            ("speed limit unavailable", make_probe(therm="CPU_Speed_Limit = unavailable\n"), (0, "nominal"), "unrecognized line"),
            ("speed limit negative", make_probe(therm="CPU_Speed_Limit = -1\n"), (0, "nominal"), "unrecognized line"),
            ("speed limit zero", make_probe(therm="CPU_Speed_Limit = 0\n"), (0, "nominal"), "invalid CPU_Speed_Limit"),
            ("speed limit above 100", make_probe(therm="CPU_Speed_Limit = 101\n"), (0, "nominal"), "invalid CPU_Speed_Limit"),
            ("scheduler limit unknown", make_probe(therm="CPU_Scheduler_Limit = unknown\n"), (0, "nominal"), "unrecognized line"),
            ("scheduler limit zero", make_probe(therm="CPU_Scheduler_Limit = 0\n"), (0, "nominal"), "invalid CPU_Scheduler_Limit"),
            ("scheduler limit above 100", make_probe(therm="CPU_Scheduler_Limit = 150\n"), (0, "nominal"), "invalid CPU_Scheduler_Limit"),
            ("available cpus unavailable", make_probe(therm="CPU_Available_CPUs = unavailable\n"), (0, "nominal"), "thermal limits from pmset"),
            ("available cpus negative", make_probe(therm="CPU_Available_CPUs = -1\n"), (0, "nominal"), "thermal limits from pmset"),
            ("available cpus zero", make_probe(therm="CPU_Available_CPUs = 0\n", phys="18"), (0, "nominal"), "invalid CPU_Available_CPUs"),
            ("unrecognized thermal note", make_probe(therm="Note: cannot read thermal limits\n"), (0, "nominal"), "unrecognized line"),
            (
                "valid note mixed with speed limit unavailable",
                make_probe(therm="Note: No thermal warning level has been recorded\nCPU_Speed_Limit = unavailable\n"),
                (0, "nominal"),
                "unrecognized line",
            ),
            (
                "valid note mixed with unrecognized note",
                make_probe(therm="Note: No thermal warning level has been recorded\nNote: cannot read thermal limits\n"),
                (0, "nominal"),
                "unrecognized line",
            ),
            (
                "valid note mixed with available cpus unavailable",
                make_probe(therm="Note: No thermal warning level has been recorded\nCPU_Available_CPUs = unavailable\n"),
                (0, "nominal"),
                "unrecognized line",
            ),
            (
                "valid speed limit mixed with negative speed limit",
                make_probe(therm="CPU_Speed_Limit = 100\nCPU_Speed_Limit = -1\n"),
                (0, "nominal"),
                "unrecognized line",
            ),
            (
                "valid speed limit mixed with unknown scheduler limit",
                make_probe(therm="CPU_Speed_Limit = 100\nCPU_Scheduler_Limit = unknown\n"),
                (0, "nominal"),
                "unrecognized line",
            ),
            (
                "valid speed limit mixed with throttled duplicate",
                make_probe(therm="CPU_Speed_Limit = 100\nCPU_Speed_Limit = 75\n"),
                (0, "nominal"),
                "Thermal throttling",
            ),
            ("cpu speed limit below 100", make_probe(therm="CPU_Speed_Limit = 80\n"), (0, "nominal"), "Thermal throttling"),
            ("cpu scheduler limit below 100", make_probe(therm="CPU_Scheduler_Limit = 90\n"), (0, "nominal"), "Thermal throttling"),
            ("reduced available cpus", make_probe(therm="CPU_Available_CPUs = 12\n", phys="18"), (0, "nominal"), "Thermal throttling"),
            ("available cpus without physical count", make_probe(therm="CPU_Available_CPUs = 18\n", phys=None), (0, "nominal"), "physical CPU count"),
        ]
        for label, probe, thermal, pat in probe_cases:
            with self.subTest(case=label):
                with self.assertRaisesRegex(ValueError, pat):
                    run_macos_state(probe, thermal=thermal)

        # Malformed environment dicts and invalid thermal fields must fail cleanly.
        malformed_cases = [
            ("non-dict env", None, "host environment"),
            ("missing power dict", {"power": None, "thermal": {}}, "power or thermal"),
            ("missing thermal dict", {"power": {}, "thermal": None}, "power or thermal"),
            (
                "invalid state_code",
                {
                    "power": {"source": "ac", "power_mode": "automatic", "low_power_mode": False},
                    "thermal": {"state": "nominal", "state_code": None, "throttled": False,
                                "notes": ["Note: No thermal warning level has been recorded"]},
                },
                "thermal state code",
            ),
            (
                "boolean state_code",
                {
                    "power": {"source": "ac", "power_mode": "automatic", "low_power_mode": False},
                    "thermal": {"state": "nominal", "state_code": True, "throttled": False,
                                "notes": ["Note: No thermal warning level has been recorded"]},
                },
                "thermal state code",
            ),
            (
                "throttled flag with nominal state",
                {
                    "power": {"source": "ac", "power_mode": "automatic", "low_power_mode": False},
                    "thermal": {"state": "nominal", "state_code": 0, "throttled": True,
                                "notes": ["Note: No thermal warning level has been recorded"]},
                },
                "Thermal throttling",
            ),
            (
                "non-integer speed limit",
                {
                    "power": {"source": "ac", "power_mode": "automatic", "low_power_mode": False},
                    "thermal": {"state": "nominal", "state_code": 0, "cpu_speed_limit": "unavailable",
                                "throttled": False, "notes": []},
                },
                "invalid CPU_Speed_Limit",
            ),
            (
                "non-list notes",
                {
                    "power": {"source": "ac", "power_mode": "automatic", "low_power_mode": False},
                    "thermal": {"state": "nominal", "state_code": 0, "throttled": False,
                                "notes": "Note: No thermal warning level has been recorded"},
                },
                "invalid notes",
            ),
            (
                "non-string note entry",
                {
                    "power": {"source": "ac", "power_mode": "automatic", "low_power_mode": False},
                    "thermal": {"state": "nominal", "state_code": 0, "throttled": False,
                                "notes": [123]},
                },
                "invalid line type",
            ),
        ]
        for label, bad_env, pat in malformed_cases:
            with self.subTest(case=label):
                with mock.patch.object(bench, "collect_env", return_value=bad_env):
                    with self.assertRaisesRegex(ValueError, pat):
                        ab_bench._macos_timing_state()

        # Verify second pmset -g therm read failure also rejects the block.
        therm_calls = ["Note: No thermal warning level has been recorded\n", None]

        def flaky_therm_probe(cmd, *args, **kwargs):
            if cmd == ["pmset", "-g", "therm"]:
                return therm_calls.pop(0)
            return make_probe()(cmd, *args, **kwargs)

        with self.assertRaisesRegex(ValueError, "thermal limits from pmset"):
            run_macos_state(flaky_therm_probe, thermal=(0, "nominal"))

        # Reproduce the offline PR #465 defect: AC only, no pmset settings/thermal, no NSProcessInfo, no caffeinate.
        with mock.patch.object(ab_bench.os, "name", "posix"), \
                mock.patch.object(ab_bench.sys, "platform", "darwin"), \
                mock.patch.object(bench.platform, "system", return_value="Darwin"), \
                mock.patch.object(bench, "_probe_cmd", side_effect=make_probe(settings=None, therm=None, phys=None)), \
                mock.patch.object(bench, "_pcbnew", return_value=None), \
                mock.patch.object(bench, "_macos_thermal_state", return_value=(None, "unknown")), \
                mock.patch.object(ab_bench.shutil, "which", return_value=None):
            with self.assertRaisesRegex(ValueError, "Low Power Mode"):
                with ab_bench._timing_guard({}):
                    pass

        good_state = {"source": "ac", "power_mode": "automatic", "low_power_mode": False, "thermal_state": "nominal"}

        # Missing caffeinate fails cleanly.
        with mock.patch.object(ab_bench.os, "name", "posix"), \
                mock.patch.object(ab_bench.sys, "platform", "darwin"), \
                mock.patch.object(ab_bench, "_macos_timing_state", return_value=good_state), \
                mock.patch.object(ab_bench.shutil, "which", return_value=None):
            with self.assertRaisesRegex(ValueError, "Cannot find caffeinate"):
                with ab_bench._timing_guard({}):
                    pass

        # caffeinate start failure (OSError) fails cleanly.
        with mock.patch.object(ab_bench.os, "name", "posix"), \
                mock.patch.object(ab_bench.sys, "platform", "darwin"), \
                mock.patch.object(ab_bench, "_macos_timing_state", return_value=good_state), \
                mock.patch.object(ab_bench.shutil, "which", return_value="/usr/bin/caffeinate"), \
                mock.patch.object(ab_bench.subprocess, "Popen", side_effect=OSError("exec failed")):
            with self.assertRaisesRegex(ValueError, "Cannot start caffeinate"):
                with ab_bench._timing_guard({}):
                    pass

        # caffeinate immediate exit fails cleanly and reaps without terminate().
        early_proc = mock.Mock()
        early_proc.poll.return_value = 1
        with mock.patch.object(ab_bench.os, "name", "posix"), \
                mock.patch.object(ab_bench.sys, "platform", "darwin"), \
                mock.patch.object(ab_bench, "_macos_timing_state", return_value=good_state), \
                mock.patch.object(ab_bench.shutil, "which", return_value="/usr/bin/caffeinate"), \
                mock.patch.object(ab_bench.subprocess, "Popen", return_value=early_proc):
            with self.assertRaisesRegex(ValueError, "stopped before the timing block started"):
                with ab_bench._timing_guard({}):
                    pass
        self.assertFalse(early_proc.terminate.called)
        self.assertTrue(early_proc.wait.called)

        # caffeinate mid-block exit fails cleanly and reaps without terminate().
        mid_proc = mock.Mock()
        mid_proc.poll.side_effect = [None, 0]
        with mock.patch.object(ab_bench.os, "name", "posix"), \
                mock.patch.object(ab_bench.sys, "platform", "darwin"), \
                mock.patch.object(ab_bench, "_macos_timing_state", return_value=good_state), \
                mock.patch.object(ab_bench.shutil, "which", return_value="/usr/bin/caffeinate"), \
                mock.patch.object(ab_bench.subprocess, "Popen", return_value=mid_proc), \
                mock.patch.object(ab_bench, "_clocks", return_value=(10.0, 10.0)):
            with self.assertRaisesRegex(ValueError, "stopped during the timing block"):
                with ab_bench._timing_guard({}):
                    pass
        self.assertFalse(mid_proc.terminate.called)
        self.assertTrue(mid_proc.wait.called)

        # caffeinate timeout on terminate falls back to kill().
        stuck_proc = mock.Mock()
        stuck_proc.poll.return_value = None
        stuck_proc.wait.side_effect = [subprocess.TimeoutExpired("caffeinate", 5), 0]
        with mock.patch.object(ab_bench.os, "name", "posix"), \
                mock.patch.object(ab_bench.sys, "platform", "darwin"), \
                mock.patch.object(ab_bench, "_macos_timing_state", return_value=good_state), \
                mock.patch.object(ab_bench.shutil, "which", return_value="/usr/bin/caffeinate"), \
                mock.patch.object(ab_bench.subprocess, "Popen", return_value=stuck_proc), \
                mock.patch.object(ab_bench, "_clocks", return_value=(10.0, 10.0)):
            with ab_bench._timing_guard({}):
                pass
        self.assertTrue(stuck_proc.terminate.called)
        self.assertTrue(stuck_proc.kill.called)

        # Power mode change or sleep drift during the block invalidates the block and stops caffeinate.
        for label, states, clocks, pat in (
            (
                "power mode change",
                [good_state, dict(good_state, power_mode="high_power")],
                [(10.0, 10.0), (12.0, 12.0)],
                "power state changed",
            ),
            (
                "sleep clock drift",
                [good_state, good_state],
                [(10.0, 10.0), (20.0, 12.0)],
                "Sleep or clock change",
            ),
        ):
            with self.subTest(case=label):
                proc = mock.Mock()
                proc.poll.return_value = None
                with mock.patch.object(ab_bench.os, "name", "posix"), \
                        mock.patch.object(ab_bench.sys, "platform", "darwin"), \
                        mock.patch.object(ab_bench, "_macos_timing_state", side_effect=states), \
                        mock.patch.object(ab_bench.shutil, "which", return_value="/usr/bin/caffeinate"), \
                        mock.patch.object(ab_bench.subprocess, "Popen", return_value=proc), \
                        mock.patch.object(ab_bench, "_clocks", side_effect=clocks):
                    with self.assertRaisesRegex(ValueError, pat):
                        with ab_bench._timing_guard({}):
                            pass
                self.assertTrue(proc.terminate.called)

        # End-to-end ab_bench.main --idle marks the run invalid when caffeinate is absent.
        with tempfile.TemporaryDirectory() as d:
            dsn = os.path.join(d, "test.dsn")
            with open(dsn, "w", encoding="utf-8") as f:
                f.write("(pcb test)\n")
            with mock.patch.object(ab_bench.os, "name", "posix"), \
                    mock.patch.object(ab_bench.sys, "platform", "darwin"), \
                    mock.patch.object(ab_bench, "_macos_timing_state", return_value=good_state), \
                    mock.patch.object(ab_bench.shutil, "which", return_value=None), \
                    contextlib.redirect_stdout(io.StringIO()), \
                    contextlib.redirect_stderr(io.StringIO()):
                rc = ab_bench.main(["--variant", "a=hr", "--variant", "b=hr", "--idle", "--out", d, dsn],
                                   runner=mock.Mock())
            self.assertEqual(rc, 1)
            with open(os.path.join(d, "summary.json"), encoding="utf-8") as f:
                data = json.load(f)
            self.assertFalse(data["timing"]["valid"])
            self.assertIn("Cannot find caffeinate", data["timing"]["error"])
            self.assertEqual(data["boards"]["test"]["comparisons"]["b"]["verdict"], "error")


if HERE not in sys.path:
    sys.path.insert(0, HERE)
from test_no_swig_harness import NoSwigBoardPipeline, NoSwigParserAndGeometry  # noqa: E402,F401


if __name__ == "__main__":
    unittest.main()
