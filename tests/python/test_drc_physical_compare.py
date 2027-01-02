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


def report(count=1, severity="error", kind="clearance"):
    row = {"type": kind, "severity": severity, "layers": ["F.Cu", "B.Cu"],
           "items": [{"description": "Pad 1 [GND] of J1", "uuid": "a", "pos": {"x": 1, "y": -2}},
                     {"description": "Via [A]", "uuid": "b", "pos": {"x": 0, "y": 2}}]}
    return {"coordinate_units": "mm", "included_severities": ["error", "warning"],
            "violations": [copy.deepcopy(row) for _ in range(count)],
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
        for kind, cap in (("track_width", 199), ("clearance", 499)):
            for severity in ("error", "warning"):
                below = report(cap - 1, severity, kind=kind)
                self.assertTrue(compare_reports(below, below).clean)
                for n in (cap, cap + 1):
                    capped = report(n, severity, kind=kind)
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
        missing_sev = report()
        del missing_sev["included_severities"]
        self.unknown(missing_sev, report())
        self.unknown(report(), missing_sev)
        for patch in ({"status": "failed"}, {"complete": False}, {"truncated": True},
                      {"included_severities": ["error"]}, {"included_severities": None},
                      {"unconnected_items": None}, {"unconnected_truncated": True},
                      {"violations": 0}, {"coordinate_units": "cm"}):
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


class Item1061UnifiedReadersAndBoundaries(unittest.TestCase):
    """Item 1061: Every DRC reader shares one completeness rule and one set of KiCad 10.0.9 limits."""

    @staticmethod
    def _viol(kind="clearance", severity="error", idx=0, uid=None):
        return {
            "type": kind,
            "severity": severity,
            "description": f"{kind} #{idx}",
            "layers": ["F.Cu"],
            "items": [
                {
                    "description": f"Track [SIG] on F.Cu",
                    "uuid": uid or f"u-{kind}-{severity}-{idx}",
                    "pos": {"x": float(idx % 50) + 1.0, "y": float(idx // 50) + 2.0},
                }
            ],
        }

    @classmethod
    def _raw(cls, violations=(), opens=(), *, severities=("error", "warning"),
             version="10.0.9", units="mm", extra=None):
        rep = {
            "coordinate_units": units,
            "violations": list(violations),
            "unconnected_items": list(opens),
        }
        if version is not None:
            rep["kicad_version"] = version
        if severities is not None:
            rep["included_severities"] = list(severities)
        if extra:
            rep.update(extra)
        return rep

    @staticmethod
    def _row(before_raw, after_raw, *, routed=5, connections=5):
        before = kr.drc_summary(before_raw, "input.drc.json") if isinstance(before_raw, dict) else before_raw
        after = kr.drc_summary(after_raw, "output.drc.json") if isinstance(after_raw, dict) else after_raw
        row = {
            "board": "probe",
            "kicad_version": "10.0.9",
            "router_exit": 0,
            "timed_out": False,
            "route_seconds": 1.0,
            "score": kr.score(connections, connections - routed),
            "router": {"connections_routed": routed, "connections": connections, "expansions": 100, "seconds": 0.5},
            "copper": {"vias": 1, "tracks": 4, "track_mm": 12.0},
            "unrouted_baseline": before,
            "drc": after,
            "provenance": {
                "status": "complete",
                "outcome": "ok",
                "source_unchanged": True,
                "rules_preserved": True,
                "network_isolation": {"blocked": True},
            },
        }
        new, audit = kr.drc_comparison(row)
        row["new_violations"] = new
        row["drc_comparison"] = audit
        return row

    def test_all_list_boundaries_one_below_and_at_limit_input_and_output(self):
        import drc_physical_compare as dpc

        open_item = self._viol("unconnected_items", "error", 0)
        parity_item = self._viol("schematic_parity", "error", 0)

        # 1. General violation types (198 passes, 199 fails): error, warning, and mixed error+warning.
        for kind in ("track_width", "track_dangling"):
            mixed_198 = [self._viol(kind, "error", i) for i in range(99)] + [
                self._viol(kind, "warning", i) for i in range(99)
            ]
            mixed_199 = mixed_198 + [self._viol(kind, "warning", 199)]
            for below_list, at_list in (
                ([self._viol(kind, "error", i) for i in range(198)],
                 [self._viol(kind, "error", i) for i in range(199)]),
                ([self._viol(kind, "warning", i) for i in range(198)],
                 [self._viol(kind, "warning", i) for i in range(199)]),
                (mixed_198, mixed_199),
            ):
                below = self._raw(violations=below_list)
                at_cap = self._raw(violations=at_list)
                clean = self._raw()
                self.assertEqual(dpc.compare_reports(below, below).verdict, Verdict.CLEAN)
                self.assertEqual(dpc.compare_reports(clean, below).verdict, Verdict.NEW)
                self.assertEqual(dpc.compare_reports(below, clean).verdict, Verdict.CLEAN)
                for pair in ((at_cap, clean), (clean, at_cap), (at_cap, at_cap)):
                    comp = dpc.compare_reports(*pair)
                    self.assertEqual(comp.verdict, Verdict.UNKNOWN)
                    self.assertIn(kind, comp.capped_types)
                    self.assertFalse(comp.ci_pass)

        # 2. Clearance (498 passes, 499 fails): error, warning, and mixed error+warning.
        clr_mixed_498 = [self._viol("clearance", "error", i) for i in range(249)] + [
            self._viol("clearance", "warning", i) for i in range(249)
        ]
        clr_mixed_499 = clr_mixed_498 + [self._viol("clearance", "warning", 499)]
        for below_list, at_list in (
            ([self._viol("clearance", "error", i) for i in range(498)],
             [self._viol("clearance", "error", i) for i in range(499)]),
            ([self._viol("clearance", "warning", i) for i in range(498)],
             [self._viol("clearance", "warning", i) for i in range(499)]),
            (clr_mixed_498, clr_mixed_499),
        ):
            below = self._raw(violations=below_list)
            at_cap = self._raw(violations=at_list)
            clean = self._raw()
            self.assertEqual(dpc.compare_reports(below, below).verdict, Verdict.CLEAN)
            for pair in ((at_cap, clean), (clean, at_cap), (at_cap, at_cap)):
                comp = dpc.compare_reports(*pair)
                self.assertEqual(comp.verdict, Verdict.UNKNOWN)
                self.assertIn("clearance", comp.capped_types)

        # 3. unconnected_items (498 passes, 499 fails) on input-only, output-only, and both.
        open_498 = self._raw(opens=[open_item] * 498)
        open_499 = self._raw(opens=[open_item] * 499)
        clean = self._raw()
        self.assertEqual(dpc.compare_reports(open_498, clean).verdict, Verdict.CLEAN)
        self.assertEqual(dpc.compare_reports(clean, open_498).verdict, Verdict.CLEAN)
        self.assertEqual(dpc.compare_reports(open_498, open_498).verdict, Verdict.CLEAN)
        self.assertEqual(dpc.compare_reports(open_498, open_498).connectivity["before"].exact, 498)
        self.assertEqual(dpc.compare_reports(open_498, open_498).connectivity["after"].exact, 498)
        for pair in ((open_499, clean), (clean, open_499), (open_499, open_499)):
            comp = dpc.compare_reports(*pair)
            self.assertEqual(comp.verdict, Verdict.UNKNOWN)
            self.assertIn("unconnected_items", comp.capped_types)

        # 4. schematic_parity (198 passes, 199 fails) on input-only and output-only.
        par_198 = self._raw(extra={"schematic_parity": [parity_item] * 198})
        par_199 = self._raw(extra={"schematic_parity": [parity_item] * 199})
        self.assertEqual(dpc.compare_reports(par_198, clean).verdict, Verdict.CLEAN)
        self.assertEqual(dpc.compare_reports(clean, par_198).verdict, Verdict.CLEAN)
        for pair in ((par_199, clean), (clean, par_199)):
            comp = dpc.compare_reports(*pair)
            self.assertEqual(comp.verdict, Verdict.UNKNOWN)
            self.assertIn("schematic_parity", comp.capped_types)

    def test_cross_reader_agreement_on_all_evidence_fixtures(self):
        """Every unified reader agrees on clean, unchanged, new warning, new error, missing/null/capped."""
        import benchmark_graph
        import connectivity_diff as cd
        import connectivity_score as cs
        import drc_physical_compare as dpc
        import external_bench as eb
        import gap_report
        import hard_regions
        import kelvin_adapter as ka
        import qualify_optional_modes as qom
        import review_record as rr
        import tail_pricing as tp
        import variant_matrix as vm

        sys.path.insert(0, str(ROOT / "kicad_plugin" / "hyperroute_ipc"))
        import route_preview as rp

        existing_err = self._viol("clearance", "error", 1, uid="uid-before")
        existing_churn = self._viol("clearance", "error", 1, uid="uid-after")
        new_warn = self._viol("track_dangling", "warning", 2, uid="uid-warn")
        new_err = self._viol("track_width", "error", 3, uid="uid-err")

        fixtures = {
            "clean": (self._raw(), self._raw(), "clean"),
            "unchanged_uuid_churn": (self._raw([existing_err]), self._raw([existing_churn]), "clean"),
            "new_warning": (self._raw([existing_err]), self._raw([existing_churn, new_warn]), "new"),
            "new_error": (self._raw([existing_err]), self._raw([existing_churn, new_err]), "new"),
            "missing_severities_in": (self._raw(severities=None), self._raw(), "unknown"),
            "missing_severities_out": (self._raw(), self._raw(severities=None), "unknown"),
            "error_only_severities": (self._raw(), self._raw(severities=["error"]), "unknown"),
            "null_severities": (self._raw(), dict(self._raw(), included_severities=None), "unknown"),
            "missing_report_in": (None, self._raw(), "unknown"),
            "missing_report_out": (self._raw(), None, "unknown"),
            "capped_clearance_out": (self._raw(), self._raw([self._viol("clearance", "error", i) for i in range(499)]), "unknown"),
            "capped_general_in": (self._raw([self._viol("track_width", "warning", i) for i in range(199)]), self._raw(), "unknown"),
            "capped_opens_in": (self._raw(opens=[self._viol("unconnected_items", "error", 0)] * 499), self._raw(), "unknown"),
            "capped_opens_out": (self._raw(), self._raw(opens=[self._viol("unconnected_items", "error", 0)] * 499), "unknown"),
        }

        for name, (before_raw, after_raw, expected) in fixtures.items():
            with self.subTest(fixture=name):
                row = self._row(before_raw, after_raw, routed=5, connections=5)
                ev = dpc.evaluate_saved_drc(row)
                self.assertEqual(ev.verdict.value, expected)
                self.assertEqual(ev.qualified, expected == "clean")

                # kicad_roundtrip.drc_comparison
                new_sigs, audit = kr.drc_comparison(row)
                self.assertEqual(audit["new_physical_verdict"], expected)
                self.assertEqual(new_sigs is None, expected == "unknown")

                # ci_regression.check
                ci_fails = ci.check([row], {})
                self.assertEqual(len(ci_fails) == 0, expected == "clean", ci_fails)

                # bench_history.condense & cell & totals
                cond = history.condense(row)
                self.assertEqual(cond["drc_comparison"]["new_physical_verdict"], expected)
                if expected == "unknown":
                    self.assertIsNone(cond["new_violations"])
                    self.assertIn("unknown", history.cell(cond))
                    self.assertIsNone(history.totals({"probe": cond}, ["probe"])[3])
                elif expected == "clean":
                    self.assertEqual(cond["new_violations"], 0)
                    self.assertNotIn("⚠", history.cell(cond))
                else:
                    self.assertGreater(cond["new_violations"], 0)
                    self.assertIn("⚠", history.cell(cond))

                # bench.table
                md = bench.table([row])
                if expected == "unknown":
                    self.assertIn("Physical unknown.", md)
                    self.assertIn("| unknown |", md)
                elif expected == "clean":
                    self.assertIn("| 0 |", md)
                    self.assertNotIn("Physical unknown.", md)
                    self.assertNotIn("Physical new.", md)
                else:
                    self.assertIn("Physical new.", md)

                # kelvin_adapter.classify_kelvin_row
                k_status, _ = ka.classify_kelvin_row(row, require_physical=True)
                self.assertEqual(k_status == ka.STATUS_COMPLETE, expected == "clean")

                # benchmark_graph.summarize
                hr_row = dict(row, label="hyperroute")
                comp_row = dict(self._row(self._raw(), self._raw(), routed=5, connections=5), label="freerouting")
                if expected == "unknown":
                    with self.assertRaises(ValueError):
                        benchmark_graph.summarize(["probe"], [hr_row, comp_row], require_physical=True)
                else:
                    bg = benchmark_graph.summarize(["probe"], [hr_row, comp_row], require_physical=True)
                    self.assertEqual(bg["hyperroute"].clean, 1 if expected == "clean" else 0)
                    self.assertEqual(bg["hyperroute"].errors == 0, expected == "clean")

                # external_bench.hyperroute_score
                eb_score = eb.hyperroute_score(row)
                self.assertEqual(eb_score["pass"], expected == "clean")
                if expected == "unknown":
                    self.assertIsNone(eb_score["new_violations"])

                # variant_matrix.from_bench
                vm_row = vm.from_bench(row)
                if expected == "unknown":
                    self.assertIsNone(vm_row["new_violations"])
                elif expected == "clean":
                    self.assertEqual(vm_row["new_violations"], 0)
                else:
                    self.assertGreater(vm_row["new_violations"], 0)

                # hard_regions.classify_region_result
                self.assertEqual(hard_regions.classify_region_result(row),
                                 "complete" if expected == "clean" else "failed")

                # gap_report.suite_summary
                gs = gap_report.suite_summary(
                    {"probe": {"counts": {}, "kicad_on_board_open": 0}},
                    [row],
                )
                if expected == "unknown":
                    self.assertIsNone(gs["totals"]["new_violations"])
                elif expected == "clean":
                    self.assertEqual(gs["totals"]["new_violations"], 0)
                else:
                    self.assertGreater(gs["totals"]["new_violations"], 0)

                # tail_pricing.extract_pass_trace
                tp_row = dict(row, router={"phases": [{"phase": "negotiate 1", "expansions": 100, "seconds": 0.1}],
                                           "expansions": 100, "connections_routed": 5, "connections": 5})
                trace = tp.extract_pass_trace(tp_row)
                if expected == "unknown":
                    self.assertIsNone(trace["new_violations"])
                elif expected == "clean":
                    self.assertEqual(trace["new_violations"], 0)
                else:
                    self.assertGreater(trace["new_violations"], 0)

                # qualify_optional_modes.classify_item173_outcome
                q_out = qom.classify_item173_outcome(5, 5, ev.count, 0, False)
                if expected == "clean":
                    self.assertEqual(q_out, "strict_clean")
                elif expected == "unknown":
                    self.assertEqual(q_out, "strict_drc_unknown")
                    self.assertEqual(qom.classify_item173_outcome(5, 5, ev.count, 0, True), "escalated_pending_drc")
                else:
                    self.assertEqual(q_out, "strict_drc_fail")

                # route_preview.classify_drc_findings
                rp_drc = rp.classify_drc_findings(before_raw, after_raw)
                self.assertEqual(rp_drc["verdict"], expected)
                self.assertEqual(rp_drc["complete"], expected != "unknown")
                if expected == "unknown":
                    self.assertIsNone(rp_drc["counts"]["new"])
                elif expected == "clean":
                    self.assertEqual(rp_drc["counts"]["new"], 0)
                else:
                    self.assertGreater(rp_drc["counts"]["new"], 0)

                # review_record.drc_difference (when both raw dicts present)
                if isinstance(before_raw, dict) and isinstance(after_raw, dict):
                    rdiff = rr.drc_difference(before_raw, after_raw)
                    self.assertEqual(rdiff["physical_verdict"], expected)
                    if expected == "clean":
                        self.assertEqual(rdiff["new"], [])
                    elif expected == "new":
                        self.assertGreater(len(rdiff["new"]), 0)

    def test_full_connection_score_with_incomplete_drc_evidence_never_counts_clean(self):
        """100% raw routed (0 opens) with incomplete DRC evidence gets 0% clean score and fails every gate."""
        import connectivity_diff as cd
        import connectivity_score as cs

        pads = [
            {"uuid": "p1", "ref": "R1", "pad_number": "1", "x_nm": 1_000_000, "y_nm": 1_000_000,
             "layers": ["F.Cu"], "net": "SIG", "off_board": False},
            {"uuid": "p2", "ref": "R2", "pad_number": "1", "x_nm": 5_000_000, "y_nm": 1_000_000,
             "layers": ["F.Cu"], "net": "SIG", "off_board": False},
        ]
        before_snap = {"board": "full_incomp", "pads": pads, "pad_groups_by_net": {"SIG": [["p1"], ["p2"]]}}
        after_snap = {"board": "full_incomp", "pads": pads, "pad_groups_by_net": {"SIG": [["p1", "p2"]]}}

        clean_drc = self._raw()
        for label, bad_after in (
            ("missing_severities", self._raw(severities=None)),
            ("error_only", self._raw(severities=["error"])),
            ("missing_report", None),
            ("capped_clearance", self._raw([self._viol("clearance", "error", i) for i in range(499)])),
            ("capped_opens", self._raw(opens=[self._viol("unconnected_items", "error", 0)] * 499)),
        ):
            with self.subTest(case=label):
                b_score = cs.score_board_snapshot(
                    "full_incomp", before_snap, before_snap, require_drc=False
                )
                a_score = cs.score_board_snapshot(
                    "full_incomp", before_snap, after_snap,
                    baseline_drc=clean_drc, routed_drc=bad_after, require_drc=True,
                )
                # Raw connectivity is 100% (1/1), yet clean connectivity MUST be 0/1 (0.0%) and DRC None!
                self.assertEqual(a_score["independent_connections"]["raw_connected"], 1)
                self.assertEqual(a_score["independent_connections"]["total"], 1)
                self.assertEqual(a_score["independent_connections"]["clean_connected"], 0)
                self.assertEqual(a_score["independent_connections"]["clean_percent"], 0.0)
                self.assertEqual(a_score["whole_nets"]["raw_complete"], 1)
                self.assertEqual(a_score["whole_nets"]["clean_complete"], 0)
                self.assertIsNone(a_score["native_metrics"]["new_drc_violations"])
                self.assertFalse(a_score["nets"]["SIG"]["drc_clean"])
                self.assertIsNone(a_score["nets"]["SIG"]["new_drc_violations"])

                # connectivity_diff preserves None and fails max_new_drc_violations=0 floor!
                diff = cd.compare_board_scores(b_score, a_score)
                self.assertIsNone(diff["totals"]["candidate_new_drc_violations"])
                self.assertIsNone(diff["totals"]["delta_new_drc_violations"])
                floors = cd.evaluate_accepted_floors({"boards": [diff]}, {"max_new_drc_violations": 0})
                self.assertFalse(floors["evaluation"]["all_floors_met"])
                self.assertIn("unknown", floors["evaluation"]["board_checks"][0]["failures"][0])

    def test_archived_signature_only_records_kept_separate_from_current_qualification(self):
        import benchmark_graph
        import drc_physical_compare as dpc
        import kelvin_adapter as ka

        legacy_zero = {
            "board": "b",
            "routed": 10,
            "connections": 10,
            "measure": "kicad",
            "expansions": 100,
            "new_violations": 0,
            "kicad_version": "10.0.9",
            "router_exit": 0,
            "timed_out": False,
            "score": kr.score(10, 0),
            "provenance": {"status": "complete", "outcome": "ok", "source_unchanged": True,
                           "rules_preserved": True, "network_isolation": {"blocked": True}},
        }
        # Strict current qualification rejects signature-only row.
        ev_strict = dpc.evaluate_saved_drc(legacy_zero, allow_legacy=False)
        self.assertEqual(ev_strict.verdict, Verdict.UNKNOWN)
        self.assertIsNone(ev_strict.count)
        self.assertTrue(ev_strict.legacy_signature_only)
        self.assertFalse(ev_strict.qualified)

        # Historical display allows reading legacy count while STILL marking qualified=False!
        ev_legacy = dpc.evaluate_saved_drc(legacy_zero, allow_legacy=True)
        self.assertEqual(ev_legacy.count, 0)
        self.assertTrue(ev_legacy.legacy_signature_only)
        self.assertFalse(ev_legacy.qualified)

        # Null, missing, or truncated-zero legacy rows NEVER count as zero even with allow_legacy=True!
        for bad_legacy in (
            dict(legacy_zero, new_violations=None),
            {k: v for k, v in legacy_zero.items() if k != "new_violations"},
            dict(legacy_zero, new_violations=0, drc_truncated=["clearance"]),
            dict(legacy_zero, new_violations=0, drc_truncated=True),
        ):
            ev_bad = dpc.evaluate_saved_drc(bad_legacy, allow_legacy=True)
            self.assertEqual(ev_bad.verdict, Verdict.UNKNOWN)
            self.assertIsNone(ev_bad.count)
            self.assertIsNone(ev_bad.legacy_floor)
            self.assertFalse(ev_bad.qualified)
            self.assertIn("unknown", history.cell(bad_legacy))

        # ci_regression.record_problems, kelvin_adapter, benchmark_graph keep legacy separate from require_physical=True.
        rec = {"routers": {"hyperroute": [legacy_zero]}}
        base = {"b": {"routed": 10, "kicad": 10, "expansions": 100, "seconds": 1.0}}
        self.assertEqual(ci.record_problems(rec, base, require_physical=False), [])
        self.assertTrue(ci.record_problems(rec, base, require_physical=True))
        self.assertEqual(ka.classify_kelvin_row(legacy_zero, require_physical=False)[0], ka.STATUS_COMPLETE)
        self.assertEqual(ka.classify_kelvin_row(legacy_zero, require_physical=True)[0], ka.STATUS_FAILED)
        bg_rows = [
            dict(legacy_zero, label="hyperroute", route_seconds=1.0, copper={"tracks": 1, "vias": 0}),
            dict(legacy_zero, label="freerouting", route_seconds=1.0, copper={"tracks": 1, "vias": 0}),
        ]
        self.assertEqual(benchmark_graph.summarize(["b"], bg_rows, require_physical=False)["hyperroute"].clean, 1)
        with self.assertRaises(ValueError):
            benchmark_graph.summarize(["b"], bg_rows, require_physical=True)

        # Malformed/non-dict rows and inconsistent condensed drc_comparison blocks always fail closed as UNKNOWN.
        self.assertEqual(dpc.evaluate_saved_drc(None).verdict, Verdict.UNKNOWN)
        self.assertEqual(dpc.evaluate_saved_drc({"drc_comparison": "bad"}).verdict, Verdict.UNKNOWN)
        self.assertEqual(dpc.evaluate_saved_drc({"drc_comparison": {"new_physical_verdict": "bogus"}}).verdict,
                         Verdict.UNKNOWN)
        good_audit = {"old_uuid_verdict": "clean", "new_physical_verdict": "clean", "reasons": [], "capped_types": []}
        for bad_condensed in (
            {"drc_comparison": good_audit},
            {"drc_comparison": good_audit, "new_violations": None},
            {"drc_comparison": good_audit, "new_violations": [123]},
            {"drc_comparison": good_audit, "new_violations": "0"},
            {"drc_comparison": good_audit, "new_violations": 1},
            {"drc_comparison": good_audit, "new_violations": 0, "violation_types": {"clearance": 1}},
            {"drc_comparison": dict(good_audit, new_physical_verdict="new"), "new_violations": 0},
            {"new_violations": [None]},
            {"new_violations": "bad"},
            {"new_violations": 1, "violation_types": {"clearance": 2}},
        ):
            ev_m = dpc.evaluate_saved_drc(bad_condensed, allow_legacy=True)
            self.assertEqual(ev_m.verdict, Verdict.UNKNOWN, bad_condensed)
            self.assertIsNone(ev_m.count)
            self.assertFalse(ev_m.passes_gate)


if __name__ == "__main__":
    unittest.main()
