# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Item 173. A disclosed size never cancels an original KiCad error."""
import json
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import bench
import fab_rules as fab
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
               "router_exit": 2, "score": kr.score(1, 0)}
        for key, issues in (("drc", errors), ("unrouted_baseline", before)):
            path = self.root / (key + ".json")
            path.write_text(json.dumps({"violations": issues}), encoding="utf-8")
            row[key] = {"report": str(path), "signatures": [kr.violation_signature(v) for v in issues]}
        row["new_violations"] = kr.new_violations(row["drc"], row["unrouted_baseline"])
        return row

    def test_legal_relaxation_and_discarded_pass(self):
        row = self.row()
        check = fab.evaluate(row, "advanced", True)
        self.assertEqual(check["verdict"], "complete-escalated")
        self.assertEqual(check["exit_code"], 0)
        self.assertEqual(check["changes_um"], {"A/B[0]": {"width": [250, 90], "clearance": [200, 90]}})
        self.report.update(used_fab_floor_escalation=False, escalated_nets=[])
        strict = fab.evaluate(row, "advanced", True)
        self.assertEqual(strict["verdict"], "complete-clean")
        self.assertEqual(strict["changes_um"], {})

    def test_board_minimum_mask_bridge_and_duplicate_errors(self):
        item = {"uuid": "a", "description": "Track [A/B[0]] on F.Cu"}
        width = {"type": "track_width", "items": [item],
                 "description": "Track width (board setup constraints min width 0.2000 mm; actual 0.0900 mm)"}
        bridge = {"type": "solder_mask_bridge", "items": [item, {"uuid": "b", "description": "Pad 2 [GND]"}],
                  "description": "Front solder mask aperture bridges items with different nets"}
        row = self.row([width, width, bridge], [width])
        row["fab_check"] = check = fab.evaluate(row, "advanced", True)
        self.assertEqual(check["verdict"], "drc-failed")
        self.assertEqual(check["original_kicad_drc"], "failed")
        self.assertEqual(bench.fab_exit([row]), 3)
        self.assertIn("original KiCad DRC failed", bench.table([row]))
        first, second = check["findings"]
        self.assertEqual(first["matches"], ["A/B[0]"])
        self.assertEqual(first["cause"], "disclosed-size")
        self.assertEqual(second["changed_nets"], ["A/B[0]"])
        self.assertEqual(second["nets"], ["A/B[0]", "GND"])
        self.assertEqual(second["cause"], "rule-breach")

    def test_clearance_below_disclosure_or_on_unrelated_net(self):
        error = {"type": "clearance", "items": [{"description": "Track [A/B[0]] on F.Cu"}],
                 "description": "Clearance violation ( clearance 0.2000 mm; actual 0.1200 mm)"}
        changes = fab.selected_changes(self.report)
        self.assertEqual(fab.attribute(error, changes)["matches"], ["A/B[0]"])
        error["description"] = "Clearance violation ( clearance 0.2000 mm; actual 0.0800 mm)"
        self.assertEqual(fab.attribute(error, changes)["matches"], [])
        error["items"] = [{"description": "Track [unused] on F.Cu"}]
        self.assertEqual(fab.attribute(error, changes)["changed_nets"], [])

    def test_missing_inconsistent_or_incomplete_evidence(self):
        row = self.row()
        for change in ({"drc": {}}, {"new_violations": ["stale"]}, {"score": kr.score(1, 1)},
                       {"router": {}}, {"timed_out": True}, {"router_exit": 1}):
            check = fab.evaluate(dict(row, **change), "advanced", True)
            self.assertEqual(check["exit_code"], 2)
            self.assertEqual(check["verdict"], "incomplete")
        self.assertEqual(fab.evaluate(row, "advanced", False)["original_kicad_drc"], "unchecked")
        row["router_exit"] = 3
        self.assertEqual(fab.evaluate(row, "advanced", True)["exit_code"], 3)
        row["drc"]["signatures"] = ["wrong"]
        self.assertEqual(fab.evaluate(row, "advanced", True)["original_kicad_drc"], "unchecked")

    def test_original_companions_do_not_change(self):
        original = self.root / "source.kicad_pcb"
        copy = self.root / "source.routed.kicad_pcb"
        for ext in (".kicad_pro", ".kicad_dru"):
            original.with_suffix(ext).write_bytes(b"original")
        kr.copy_project_rules(str(original), str(copy))
        self.assertTrue(fab.same_rules(original, copy))
        copy.with_suffix(".kicad_dru").write_bytes(b"different")
        self.assertFalse(fab.same_rules(original, copy))
        with self.assertRaisesRegex(SystemExit, "overwrite source rules"):
            kr.copy_project_rules(str(original), str(original))
        for ext in (".kicad_pro", ".kicad_dru"):
            self.assertEqual(original.with_suffix(ext).read_bytes(), b"original")


if __name__ == "__main__":
    unittest.main()
