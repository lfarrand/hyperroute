# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
import copy
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
from drc_physical_compare import Verdict, compare_reports  # noqa: E402


def report(count=1, severity="error"):
    row = {"type": "clearance", "severity": severity, "layers": ["F.Cu", "B.Cu"],
           "items": [{"description": "Pad 1 [GND] of J1", "uuid": "a", "pos": {"x": 1, "y": -2}},
                     {"description": "Via [A]", "uuid": "b", "pos": {"x": 0, "y": 2}}]}
    return {"coordinate_units": "mm", "violations": [copy.deepcopy(row) for _ in range(count)],
            "unconnected_items": []}


class PhysicalComparison(unittest.TestCase):
    def test_churn_and_order(self):
        after = report()
        row = after["violations"][0]
        item = row["items"][0]
        item["uuid"] = "12345678-90ab-4123-8123-456789abcdef"
        item["description"] += " UUID: {" + item["uuid"] + "}"
        row["items"].reverse()
        row["layers"].reverse()
        result = compare_reports(report(), after)
        self.assertTrue(result.ci_pass)
        self.assertEqual(result.old_uuid_verdict, Verdict.NEW)
        self.assertEqual(result.after[0].uuids, ("b", item["uuid"]))
        self.assertEqual(json.loads(json.dumps(result.as_dict()))["new_physical_verdict"], "clean")

    def test_move_and_multiplicity(self):
        after = report()
        after["violations"][0]["items"][0]["pos"]["x"] = 2
        result = compare_reports(report(), after)
        self.assertEqual(result.old_uuid_verdict, Verdict.CLEAN)
        self.assertEqual(result.new_physical_verdict, Verdict.NEW)
        self.assertFalse(result.ci_pass)
        self.assertEqual(len(result.new_violations), 1)
        after = report(2)
        after["violations"][1]["items"][0]["uuid"] = "third"
        self.assertEqual(compare_reports(report(), after).new_violations[0].uuids, ("third", "b"))
        self.assertTrue(compare_reports(after, report()).clean)

    def test_layer_severity_location_and_description(self):
        for changes in ({"layer": "In1.Cu"}, {"layers": "F.Cu"}, {"pos": {"x": 1, "y": 2}},
                        {"severity": "error"}, {"type": "shorting_items"}):
            after = report(severity="warning")
            after["violations"][0].update(changes)
            self.assertFalse(compare_reports(report(severity="warning"), after).clean)
        for changes in ({"layer": "B.Cu"}, {"description": "Pad 2 [GND] of J1"}):
            after = report()
            after["violations"][0]["items"][0].update(changes)
            self.assertFalse(compare_reports(report(), after).clean)

    def test_units(self):
        for unit, factor in (("mils", 1/0.0254), ("in", 1/25.4), ("nm", 1000000)):
            after = report()
            after["coordinate_units"] = unit
            for item in after["violations"][0]["items"]:
                item["pos"] = {k: v * factor for k, v in item["pos"].items()}
            self.assertTrue(compare_reports(report(), after).clean)
        after["violations"][0]["items"][0]["pos"]["y"] -= 0.5
        self.assertFalse(compare_reports(report(), after).clean)

    def unknown(self, first, second):
        result = compare_reports(first, second)
        self.assertEqual(result.new_physical_verdict, Verdict.UNKNOWN)
        self.assertFalse(result.clean or result.ci_pass)
        self.assertTrue(result.reasons)

    def test_rendered_track_length(self):
        before = report()
        before["violations"][0]["items"][1]["description"] = "Track [A] on F.Cu, length 2.0000 mm"
        after = copy.deepcopy(before)
        after["coordinate_units"] = "in"
        for item in after["violations"][0]["items"]:
            item["pos"] = {k: v / 25.4 for k, v in item["pos"].items()}
        track = after["violations"][0]["items"][1]
        track["description"] = "Track [A] on F.Cu, length 0.0787 in"
        self.assertEqual(compare_reports(before, after).verdict, Verdict.CLEAN)
        track["description"] = "Track [A] on F.Cu, length 0.1181 in"
        self.assertEqual(compare_reports(before, after).verdict, Verdict.NEW)

    def test_display_rounding_at_a_boundary(self):
        # The same 1.23456 mm rounds up to 1.2346 mm but down to 48.60 mils.
        first, second = report(), report()
        for raw, length in ((first, "1.2346 mm"), (second, "48.60 mils")):
            raw["violations"][0]["items"][0]["description"] = "Track [B] on F.Cu, length " + length
        self.assertTrue(compare_reports(first, second).clean)
        self.assertTrue(compare_reports(second, first).clean)

    def test_boundaries(self):
        for severity in ("error", "warning"):
            self.assertTrue(compare_reports(report(198, severity), report(198, severity)).clean)
            for n in (199, 499, 500):
                capped = report(n, severity)
                self.unknown(capped, capped)
                self.unknown(capped, report())
                self.unknown(report(), capped)

    def test_connectivity(self):
        after = report()
        after["unconnected_items"] = report(498)["violations"]
        result = compare_reports(report(), after)
        self.assertTrue(result.clean)
        self.assertEqual(result.connectivity["after"].exact, 498)
        after["unconnected_items"].extend(report()["violations"])
        self.unknown(after, after)
        self.assertIsNone(compare_reports(after, after).connectivity["before"].exact)

    def test_incomplete(self):
        for patch in ({"status": "failed"}, {"complete": False}, {"truncated": True},
                      {"included_severities": ["error"]}, {"unconnected_items": None},
                      {"unconnected_truncated": True}, {"violations": 0}, {"coordinate_units": "cm"}):
            self.unknown(report(), dict(report(), **patch))
        self.assertIsNone(compare_reports(dict(report(), complete=False), report()).connectivity["before"].exact)
        for bad in (None, {}, [], {"violations": []}):
            self.unknown(bad, report())
        for patch in ({"items": []}, {"layers": 3}, {"type": ""}, {"severity": "bad"},
                      {"pos": {"x": None}}, {"pos": {"x": float("nan")}}):
            bad = report()
            bad["violations"][0].update(patch)
            self.unknown(bad, report())

    def test_archived_raw_report(self):
        base = ROOT / "bench/sweeps/2026-12-19_item111-engine"
        before, after = (json.loads((base / name).read_text())
                         for name in ("drc.json", "item105-replay.drc.json"))
        self.assertTrue(compare_reports(after, after).clean)
        self.assertEqual(len(compare_reports(before, after).new_violations), 1)

    @unittest.skipUnless(shutil.which("kicad-cli"), "needs KiCad CLI")
    def test_live_limits(self):
        if subprocess.check_output(["kicad-cli", "version"], text=True).strip() != "10.0.9":
            self.skipTest("calibration is specific to KiCad 10.0.9")
        header = """(kicad_pcb (version 20241229) (generator "probe")
(layers (0 "F.Cu" signal) (31 "B.Cu" signal) (44 "Edge.Cuts" user))
(net 0 "") (net 1 "A")
(gr_rect (start 0 0) (end 80 80) (stroke (width 0.05) (type solid)) (fill none) (layer "Edge.Cuts"))
"""
        with tempfile.TemporaryDirectory() as folder:
            board = Path(folder) / "probe.kicad_pcb"
            for n in (198, 210, 501):
                segments = []
                for i in range(n):
                    x, y = 2 + i % 25 * 3, 2 + i // 25 * 3
                    segments.append(f'(segment (start {x-1} {y}) (end {x+1} {y}) '
                                    '(width 0.05) (layer "F.Cu") (net 1))')
                board.write_text(header + "\n".join(segments) + ")")
                subprocess.run(["kicad-cli", "pcb", "drc", "--format", "json", "-o", "out.json",
                                board.name], cwd=folder, check=True, capture_output=True)
                raw = json.loads((Path(folder) / "out.json").read_text())
                for kind, severity in (("track_width", "error"), ("track_dangling", "warning")):
                    self.assertEqual(sum((f["type"], f["severity"]) == (kind, severity)
                                         for f in raw["violations"]), min(n, 199))
                self.assertEqual(len(raw["unconnected_items"]), min(n-1, 499))
                self.assertEqual(compare_reports(raw, raw).clean, n < 199)
                if n == 198:
                    for unit in ("in", "mils"):
                        subprocess.run(["kicad-cli", "pcb", "drc", "--format", "json", "--units", unit,
                                        "-o", "converted.json", board.name], cwd=folder,
                                       check=True, capture_output=True)
                        converted = json.loads((Path(folder) / "converted.json").read_text())
                        self.assertTrue(compare_reports(raw, converted).clean)
