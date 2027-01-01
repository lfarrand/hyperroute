# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Item 173. A disclosed size never cancels an original KiCad error."""
from contextlib import redirect_stderr, redirect_stdout
import io
import json
from pathlib import Path
import shutil
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import bench
import bench_history
import kicad_roundtrip as kr


class FabRules(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.report = {"used_fab_floor_escalation": True, "escalated_nets": ["A{slash}B[0]"],
                       "connections": 1, "connections_routed": 1, "escalation_report": {"entries": []}}
        for name in ("A{slash}B[0]", "unused"):
            entry = {"net_name": name, "accepted": True}
            for dim, original, effective in (("width", 250, 90), ("clearance", 200, 90),
                                             ("via_diameter", 600, 600), ("via_drill", 300, 300)):
                entry["original_" + dim + "_um"] = original
                entry["effective_" + dim + "_um"] = effective
            self.report["escalation_report"]["entries"].append(entry)

    def row(self, errors=(), before=()):
        row = {"board": "fixture", "label": "hyperroute", "router": self.report,
               "router_exit": 2, "score": kr.score(1, 0), "class_width_issues": []}
        for key, issues in (("drc", errors), ("unrouted_baseline", before)):
            path = self.root / (key + ".json")
            raw = {"coordinate_units": "mm", "included_severities": ["error", "warning"], "unconnected_items": [],
                   "violations": [dict(v, severity="error", items=[dict(item, pos={"x": 1, "y": 2})
                                                                   for item in v["items"]]) for v in issues]}
            path.write_text(json.dumps(raw), encoding="utf-8")
            row[key] = kr.drc_summary(raw, str(path))
        row["new_violations"] = kr.new_violations(row["drc"], row["unrouted_baseline"])
        return row

    def test_direct_and_saved_requests(self):
        self.assertEqual(kr.fab_request(["--fab-tier", "standard", "--fab-tier", "HDI"]), "hdi")
        self.assertEqual(kr.fab_request(["--strict-sizes"]), "none")
        self.assertEqual(kr.fab_request(["--plan", "saved.json"]), "unknown")
        report = {"rule_checks": {"requested_tier": "advanced"}}
        self.assertEqual(kr.fab_request(["--plan", "saved.json"], report), "advanced")
        self.assertIsNone(kr.fab_request([], {"rule_checks": {"requested_tier": "none"}}))

    def test_legal_relaxation_and_discarded_pass(self):
        row = self.row()
        check = kr.evaluate_fab_rules(row, "advanced", True)
        self.assertEqual(check["verdict"], "complete-escalated")
        self.assertEqual(check["routing_rules"], "disclosed")
        self.assertEqual(kr.evaluate_fab_rules(row, "none", True)["verdict"], "incomplete")
        self.assertEqual(check["exit_code"], 0)
        self.assertEqual(check["changes_um"], {"A/B[0]": {"width": [250, 90], "clearance": [200, 90]}})
        self.report.update(used_fab_floor_escalation=False, escalated_nets=[])
        strict = kr.evaluate_fab_rules(row, "advanced", True)
        self.assertEqual(strict["verdict"], "complete-clean")
        self.assertEqual(strict["routing_rules"], "strict")
        self.assertEqual(strict["changes_um"], {})

    def test_board_minimum_mask_bridge_and_duplicate_errors(self):
        item = {"uuid": "a", "description": "Track [A/B[0]] on F.Cu"}
        width = {"type": "track_width", "items": [item],
                 "description": "Track width (board setup constraints min width 0.2000 mm; actual 0.0900 mm)"}
        bridge = {"type": "solder_mask_bridge", "items": [item, {"uuid": "b", "description": "Pad 2 [GND]"}],
                  "description": "Front solder mask aperture bridges items with different nets"}
        baseline = dict(width, description="An earlier error on this track")
        row = self.row([baseline, width, bridge], [baseline])
        row["fab_check"] = check = kr.evaluate_fab_rules(row, "advanced", True)
        self.assertEqual(check["verdict"], "drc-failed")
        self.assertEqual(check["original_kicad_drc"], "failed")
        self.assertEqual(bench.fab_exit([row]), 3)
        self.assertIn("original KiCad DRC failed", bench.table([row]))
        history = bench_history.condense(row)
        self.assertIn("original KiCad DRC failed", bench_history.cell(history))
        self.assertIn("drc-failed", bench_history.cell(history))
        first, second = check["findings"]
        self.assertEqual(first["matches"], ["A/B[0]"])
        self.assertEqual(first["cause"], "disclosed-size")
        self.assertEqual(second["changed_nets"], ["A/B[0]"])
        self.assertEqual(second["nets"], ["A/B[0]", "GND"])
        self.assertEqual(second["cause"], "rule-breach")

    def test_merge_keeps_each_tier_and_the_worst_result(self):
        row = self.row()
        check = kr.evaluate_fab_rules(row, "advanced", True)
        passed = dict(row, fab_check=check)
        strict = dict(row, fab_check=dict(check, requested_tier="none"))
        failed = dict(row, fab_check=dict(check, exit_code=3, verdict="drc-failed"))
        for group in ([passed, failed], [failed, passed]):
            merged = bench.merge_rows([[strict], group])
            self.assertEqual(merged, [strict, failed])
            self.assertEqual(bench.fab_exit(merged), 3)
            history = bench_history.condense_run(merged)
            self.assertEqual(set(history), {"hyperroute (none)", "hyperroute (advanced)"})
            self.assertIn("drc-failed", bench_history.cell(history["hyperroute (advanced)"][0]))
        partial = bench.merge_rows([[strict, dict(strict, board="other")], [passed]])
        self.assertEqual(bench.fab_exit(partial), 2)
        self.assertEqual(partial[-1]["fab_check"]["original_kicad_drc"], "unchecked")
        self.assertIn("advanced", bench.table(partial))
        self.assertIn("unchecked", bench_history.cell(bench_history.condense(partial[-1])))
        source = self.root / "results.json"
        source.write_text(json.dumps([passed]), encoding="utf-8")
        with redirect_stdout(io.StringIO()), redirect_stderr(io.StringIO()) as errors:
            self.assertEqual(bench.merge_main([source, self.root / "absent.json"], None, None), 2)
        self.assertIn("absent.json left out", errors.getvalue())

    def rescore_open(self, row, expected_exit):
        row["fab_check"] = kr.evaluate_fab_rules(row, "advanced", True)
        for key, suffix in (("drc", ".routed"), ("unrouted_baseline", ".unrouted")):
            path = self.root / ("board" + suffix + ".drc.json")
            shutil.copyfile(row[key]["report"], path)
            row[key]["report"] = str(path)
        for suffix in ("", ".routed"):
            (self.root / ("board" + suffix + ".kicad_pcb")).touch()
        path = self.root / "results.json"
        path.write_text(json.dumps(row), encoding="utf-8")
        with patch.object(kr, "scored", return_value=(kr.score(1, 1), {})), \
                patch.object(kr, "drc", side_effect=AssertionError("Unexpected DRC call")), \
                patch.object(kr, "copper_stats", return_value={}), redirect_stdout(io.StringIO()):
            self.assertEqual(kr.main(["kr", "rescore", str(path)]), expected_exit)
        result = json.loads(path.read_bytes())
        self.assertEqual(result["score"]["unconnected"], 1)
        self.assertEqual(bench.fab_exit([result]), expected_exit)
        return result

    def test_rescore_cannot_keep_a_clean_verdict_after_a_change(self):
        row = self.rescore_open(self.row(), 2)
        self.assertEqual(row["fab_check"]["verdict"], "incomplete")
        self.assertEqual(row["fab_check"]["original_kicad_drc"], "unchecked")

    def test_rescore_keeps_failures_but_invalidates_a_native_pass(self):
        bridge = {"type": "solder_mask_bridge", "description": "Solder mask bridge",
                  "items": [{"uuid": "a", "description": "Track [A/B[0]] on F.Cu"}]}
        for errors, expected in (([], "unchecked"), ([bridge], "failed")):
            with self.subTest(expected=expected):
                row = self.row(errors)
                row["class_width_issues"] = ["VDD: widest track 0.100 mm, class width 0.300 mm"]
                result = self.rescore_open(row, 3)
                before = row["fab_check"]
                self.assertEqual(before["original_kicad_drc"], "failed" if errors else "passed")
                self.assertEqual(result["fab_check"], dict(before, original_kicad_drc=expected))
                self.assertEqual(result["fab_check"]["verdict"], "drc-failed")
                for text in (bench.table([result]), bench_history.fab_note(bench_history.condense(result))):
                    self.assertIn("original KiCad DRC " + expected, text)
                    self.assertNotIn("original KiCad DRC passed", text)

    def test_protected_class_width_is_independent_of_kicad_drc(self):
        row = self.row()
        self.report.update(used_fab_floor_escalation=False, escalated_nets=[])
        for width, code in ((100000, 3), (300000, 0)):
            row["class_width_issues"] = kr.class_width_issues(
                "", tracks=[("PWR", "HV", width, 20)], widths={"Default": 100000, "HV": 300000})
            check = kr.evaluate_fab_rules(row, "advanced", True)
            self.assertEqual(check["original_kicad_drc"], "passed")
            self.assertEqual(check["exit_code"], code)
            self.assertEqual(check["verdict"], "drc-failed" if code else "complete-clean")
            self.assertEqual(bool(check["class_width_issues"]), bool(code))

    def test_clearance_below_disclosure_or_on_unrelated_net(self):
        error = {"type": "clearance", "items": [{"description": "Track [A/B[0]] on F.Cu"}],
                 "description": "Clearance violation ( clearance 0.2000 mm; actual 0.1200 mm)"}
        changes = kr.selected_fab_changes(self.report)
        self.assertEqual(kr.attribute_fab_error(error, changes)["matches"], ["A/B[0]"])
        error["description"] = "Clearance violation ( clearance 0.2000 mm; actual 0.0800 mm)"
        self.assertEqual(kr.attribute_fab_error(error, changes)["matches"], [])
        error["items"] = [{"description": "Track [unused] on F.Cu"}]
        self.assertEqual(kr.attribute_fab_error(error, changes)["changed_nets"], [])

    def test_missing_inconsistent_or_incomplete_evidence(self):
        row = self.row()
        for change in ({"drc": {}}, {"new_violations": ["stale"]}, {"score": kr.score(1, 1)},
                       {"router": {}}, {"timed_out": True}, {"router_exit": 1}):
            check = kr.evaluate_fab_rules(dict(row, **change), "advanced", True)
            self.assertEqual(check["exit_code"], 2)
            self.assertEqual(check["verdict"], "incomplete")
        self.assertEqual(kr.evaluate_fab_rules(row, "advanced", False)["original_kicad_drc"], "unchecked")
        self.assertEqual(kr.evaluate_fab_rules(dict(row, class_width_issues=None), "advanced", True)["exit_code"], 2)
        self.report["rule_checks"] = {"escalated_nets": []}
        self.assertEqual(kr.evaluate_fab_rules(row, "advanced", True)["exit_code"], 2)
        self.report["rule_checks"] = {"router_original_findings": ["strict width failure"]}
        self.assertEqual(kr.evaluate_fab_rules(row, "advanced", True)["exit_code"], 3)
        del self.report["rule_checks"]
        row["router_exit"] = 3
        self.assertEqual(kr.evaluate_fab_rules(row, "advanced", True)["exit_code"], 3)
        self.assertEqual(kr.evaluate_fab_rules(row, "advanced", False)["exit_code"], 3)
        row["drc"]["signatures"] = ["wrong"]
        self.assertEqual(kr.evaluate_fab_rules(row, "advanced", True)["original_kicad_drc"], "unchecked")

    def test_original_companions_do_not_change(self):
        original = self.root / "source.kicad_pcb"
        copy = self.root / "source.routed.kicad_pcb"
        for ext in (".kicad_pro", ".kicad_dru"):
            original.with_suffix(ext).write_bytes(b"original")
        kr.copy_project_rules(str(original), str(copy))
        self.assertTrue(kr.same_project_rules(original, copy))
        copy.with_suffix(".kicad_dru").write_bytes(b"different")
        self.assertFalse(kr.same_project_rules(original, copy))
        with self.assertRaisesRegex(SystemExit, "overwrite source rules"):
            kr.copy_project_rules(str(original), str(original))
        for ext in (".kicad_pro", ".kicad_dru"):
            self.assertEqual(original.with_suffix(ext).read_bytes(), b"original")

    @unittest.skipUnless(shutil.which("kicad-cli"), "This test requires KiCad")
    def test_native_width_minimum_and_legal_change(self):
        # Use the same 90 um track on two synthetic boards. Only the project minimum changes.
        template = """(kicad_pcb (version 20241229) (generator "pcbnew")
          (general (thickness 1.6))
          (layers (0 "F.Cu" signal) (31 "B.Cu" signal) (44 "Edge.Cuts" user))
          (net 0 "") (net 1 "SIG")
          (gr_rect (start 0 0) (end 24 20) (stroke (width 0.1) (type default)) (fill none) (layer "Edge.Cuts"))
          (footprint "Test:P" (layer "F.Cu") (at 6 10) (property "Reference" "U1")
            (pad "1" smd circle (at 0 0) (size 0.6 0.6) (layers "F.Cu") (net 1 "SIG")))
          (footprint "Test:P" (layer "F.Cu") (at 18 10) (property "Reference" "U2")
            (pad "1" smd circle (at 0 0) (size 0.6 0.6) (layers "F.Cu") (net 1 "SIG")))
          %s)"""
        self.report["escalated_nets"] = ["SIG"]
        self.report["escalation_report"]["entries"][0]["net_name"] = "SIG"
        for minimum, expected in ((0.2, "drc-failed"), (0.08, "complete-escalated")):
            source = self.root / f"board-{minimum}.kicad_pcb"
            routed = self.root / f"board-{minimum}.routed.kicad_pcb"
            source.write_text(template % "", encoding="utf-8")
            rules = {"board": {"design_settings": {"rules": {"min_track_width": minimum}}}}
            source.with_suffix(".kicad_pro").write_text(json.dumps(rules), encoding="utf-8")
            track = '(segment (start 6 10) (end 18 10) (width 0.09) (layer "F.Cu") (net 1))'
            routed.write_text(template % track, encoding="utf-8")
            kr.copy_project_rules(str(source), str(routed))
            initial, final = kr.drc(str(source)), kr.drc(str(routed))
            row = {"drc": final, "unrouted_baseline": initial, "router": self.report, "router_exit": 2,
                   "class_width_issues": kr.class_width_issues("", tracks=[], widths={}),
                   "new_violations": kr.new_violations(final, initial),
                   "score": kr.score(initial["unconnected"], final["unconnected"])}
            check = kr.evaluate_fab_rules(row, "advanced", kr.same_project_rules(source, routed))
            self.assertEqual(check["verdict"], expected, check)
            if minimum > 0.09:
                self.assertEqual(check["findings"][0]["matches"], ["SIG"])
                self.assertEqual(check["exit_code"], 3)
            else:
                self.assertEqual(check["exit_code"], 0)


if __name__ == "__main__":
    unittest.main()
