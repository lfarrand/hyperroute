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
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
from drc_physical_compare import Verdict, compare_reports  # noqa: E402
import bench  # noqa: E402
import bench_history as history  # noqa: E402
import ci_regression as ci  # noqa: E402
import kicad_roundtrip as kr  # noqa: E402


def report(count=1, severity="error"):
    row = {"type": "clearance", "severity": severity, "layers": ["F.Cu", "B.Cu"],
           "items": [{"description": "Pad 1 [GND] of J1", "uuid": "a", "pos": {"x": 1, "y": -2}},
                     {"description": "Via [A]", "uuid": "b", "pos": {"x": 0, "y": 2}}]}
    return {"coordinate_units": "mm", "violations": [copy.deepcopy(row) for _ in range(count)],
            "unconnected_items": []}


class BenchmarkComparison(unittest.TestCase):
    @staticmethod
    def raw(count=1, kind="clearance", severity="error"):
        data = report(count, severity)
        data["included_severities"] = ["error", "warning"]
        for issue in data["violations"]:
            issue["type"] = kind
        return data

    def row(self, before, after):
        row = {"board": "probe", "route_seconds": 1, "score": kr.score(5, 0),
               "unrouted_baseline": kr.drc_summary(before, "input.json"),
               "drc": kr.drc_summary(after, "output.json")}
        row["new_violations"], row["drc_comparison"] = kr.drc_comparison(row)
        return json.loads(json.dumps(row))

    def check_pair(self, before, after, verdict):
        row = self.row(before, after)
        self.assertEqual(row["drc_comparison"]["new_physical_verdict"], verdict)
        self.assertEqual(kr.new_violations(row["drc"], row["unrouted_baseline"]), row["new_violations"])
        self.assertEqual(bool(ci.check([row], {})), verdict != "clean")
        record = history.condense(row)
        self.assertEqual(record["drc_comparison"], row["drc_comparison"])
        self.assertEqual(record["routed"], 5)
        if verdict == "unknown":
            self.assertIsNone(row["new_violations"])
            self.assertIsNone(record["new_violations"])
            self.assertIn("unknown", history.cell(record))
            self.assertEqual(bench.table([row]).count("| unknown |"), 2)
            self.assertIn("Physical unknown.", bench.table([row]))
            self.assertTrue(row["drc_comparison"]["reasons"])
        return row

    def test_physical_keys_and_uuid_evidence(self):
        first, last = self.raw(), self.raw()
        v = last["violations"][0]
        v["items"].reverse()
        v["layers"].reverse()
        v["items"][1]["uuid"] = "changed"
        row = self.check_pair(first, last, "clean")
        self.assertEqual(row["drc_comparison"]["old_uuid_verdict"], "new")
        self.assertEqual(row["drc"]["signatures"], row["unrouted_baseline"]["signatures"])
        self.assertNotEqual(kr.uuid_violation_signature(v), kr.uuid_violation_signature(first["violations"][0]))
        self.assertEqual(row["drc"]["physical_report"]["violations"][0]["items"][1]["uuid"], "changed")
        v["items"][1]["uuid"] = "a"
        last["coordinate_units"] = "nm"
        for item in v["items"]:
            item["pos"] = {k: x * 1000000 for k, x in item["pos"].items()}
        self.check_pair(first, last, "clean")
        v["items"][1]["pos"]["x"] += 1
        moved = self.check_pair(first, last, "new")
        self.assertEqual(moved["drc_comparison"]["old_uuid_verdict"], "clean")
        self.assertEqual(len(moved["new_violations"]), 1)
        self.assertNotEqual(kr.violation_signature(v, "nm"), kr.violation_signature(first["violations"][0]))
        for patch in ({"layer": "In1.Cu"}, {"severity": "warning"}, {"pos": {"x": 2, "y": 3}}):
            last = self.raw()
            last["violations"][0].update(patch)
            self.check_pair(first, last, "new")
        for patch in ({"layer": "B.Cu"}, {"description": "Via [B]"}):
            last = self.raw()
            last["violations"][0]["items"][1].update(patch)
            self.check_pair(first, last, "new")
        row = self.check_pair(first, self.raw(3), "new")
        self.assertEqual(row["new_violations"], row["drc"]["signatures"][1:])
        self.check_pair(self.raw(3), first, "clean")

    def test_per_type_limits_include_both_severities(self):
        for kind, cap in (("track_width", 199), ("clearance", 499)):
            for severity in ("error", "warning"):
                below = self.raw(cap - 1, kind, severity)
                full = self.raw(cap, kind, severity)
                self.check_pair(below, below, "clean")
                for pair in ((below, full), (full, below), (full, full)):
                    row = self.check_pair(*pair, "unknown")
                    self.assertEqual(row["drc_comparison"]["capped_types"], [kind])
                full["violations"][0]["severity"] = "error" if severity == "warning" else "warning"
                self.check_pair(full, full, "unknown")
        after = self.raw()
        after["unconnected_items"] = self.raw(499, "unconnected_items")["violations"]
        row = self.check_pair(self.raw(), after, "unknown")
        self.assertEqual(row["score"]["routed"], 5)
        self.assertIsNone(row["drc"]["unconnected"])

    def test_clearance_count_below_its_limit(self):
        row = self.row(self.raw(0), self.raw(200))
        record = history.condense(row)
        self.assertFalse(history.capped(record))
        self.assertEqual(history.cell(record), "5/5 ⚠200")

    def test_truncated_json(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "damaged.json"

            def damaged(cmd, **kwargs):
                path.write_bytes(b'{"violations": [')
                return subprocess.CompletedProcess(cmd, 0)

            with mock.patch.object(kr, "run_hidden", damaged):
                report = kr.drc("input.kicad_pcb", str(path))
            row = {"drc": report, "unrouted_baseline": self.raw()}
            self.assertIsNone(kr.drc_comparison(row)[0])
            self.assertIn("Expecting value", ci.check([row], {})[0])
            self.assertEqual(path.read_bytes(), b'{"violations": [')

    def test_archived_signatures_do_not_prove_a_clean_result(self):
        old = {"signatures": ["clearance|a"], "violations": 1, "violation_types": {"clearance": 1}}
        self.assertEqual(kr.new_violations(old, old), [])
        for change in ({"violations": 0}, {"violation_types": {}}, {"signatures": [None]}):
            self.assertIsNone(kr.new_violations(old, dict(old, **change)))
        row = dict(self.row(self.raw(), self.raw()), drc=old, unrouted_baseline=old)
        self.assertIn("unknown", ci.check([row], {})[0])
        self.assertIsNone(history.condense(row)["new_violations"])
        self.assertEqual(kr.replay_refill(row), (False, True))
        self.assertEqual(kr.replay_refill({}), (False, False))
        self.assertEqual(kr.replay_refill(dict(row, refill_routed=False)), (False, False))

    def test_gate_replays_evidence(self):
        row = self.row(self.raw(), self.raw())
        for key in ("drc", "unrouted_baseline"):
            for raw in (None, {}, {"signatures": []}):
                self.assertIn("unknown", ci.check([dict(row, **{key: raw})], {})[0])
            for patch in ({"included_severities": ["error"]}, {"complete": False}, {"violations": None},
                          {"unconnected_items": {}}, {"coordinate_units": "ft"}, {"truncated": True}):
                bad = copy.deepcopy(row)
                bad[key]["physical_report"].update(patch)
                self.assertIn("unknown", ci.check([bad], {})[0])
                self.assertIsNone(history.condense(bad)["new_violations"])
        self.assertTrue(ci.check([dict(row, new_violations=["stale"])], {}))
        for raw in (None, [], {"violations": 2}, dict(self.raw(), kicad_version="11.0.0")):
            self.check_pair(raw, self.raw(), "unknown")
        saturated = {"signatures": ["clearance|a"] * 499}
        self.assertIsNone(kr.new_violations(saturated, saturated))
        row["drc"]["physical_report"]["violations"][0]["items"][0]["pos"]["y"] += 1
        self.assertIn("1 new DRC", ci.check([row], {})[0])
        self.assertEqual(history.condense(row)["new_violations"], 1)

    @unittest.skipUnless(shutil.which("kicad-cli"), "needs KiCad CLI")
    def test_refilled_boards(self):
        if subprocess.check_output(["kicad-cli", "version"], text=True).strip() != "10.0.9":
            self.skipTest("These limits apply to KiCad 10.0.9.")
        header = """(kicad_pcb (version 20241229) (generator "probe")
(layers (0 "F.Cu" signal) (31 "B.Cu" signal) (44 "Edge.Cuts" user))
(net 0 "") (net 1 "A") (net 2 "B")
(gr_rect (start 0 0) (end 80 80) (stroke (width 0.05) (type solid)) (fill none) (layer "Edge.Cuts"))
"""
        with tempfile.TemporaryDirectory() as folder:
            def check(name, count=1, shift=0, prefix=1):
                board = Path(folder) / (name + ".kicad_pcb")
                parts = [header]
                for i in range(count):
                    x, y = 2 + i % 25 * 3 + shift, 2 + i // 25 * 3
                    for net in (1, 2):
                        height = y + net * 0.2
                        parts.append(f'(segment (start {x-1} {height}) (end {x+1} {height}) '
                                     f'(width 0.15) (layer "F.Cu") (net {net}) '
                                     f'(uuid "{prefix:08d}-0000-4000-8000-{2*i+net:012d}"))')
                board.write_text("\n".join(parts) + ")", encoding="utf-8")
                return kr.drc(str(board), refill=True)

            first = check("input")
            churn = check("churn", prefix=2)
            moved = check("moved", shift=1)
            self.assertEqual(kr.new_violations(churn, first), [])
            new, audit = kr.drc_comparison({"drc": moved, "unrouted_baseline": first})
            self.assertEqual(audit["old_uuid_verdict"], "clean")
            self.assertEqual(bench.violation_types(new), {"clearance": 1, "track_width": 2, "track_dangling": 2})
            full = check("full", count=510)
            raw = full["physical_report"]
            self.assertEqual(full["violation_types"], {"clearance": 499, "track_width": 199})
            self.assertEqual(sum(v["severity"] == "warning" for v in raw["violations"]), 199)
            self.assertEqual(len(raw["unconnected_items"]), 499)
            self.assertIsNone(kr.new_violations(full, full))

    def test_archived_pair(self):
        base = ROOT / "bench/sweeps/2026-12-19_item111-engine"
        paths = [base / name for name in ("drc.json", "item105-replay.drc.json")]
        saved = [path.read_bytes() for path in paths]
        before, after = map(json.loads, saved)
        self.check_pair(before, after, "new")
        self.check_pair(after, after, "clean")
        self.assertEqual([path.read_bytes() for path in paths], saved)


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


if __name__ == "__main__":
    unittest.main()
