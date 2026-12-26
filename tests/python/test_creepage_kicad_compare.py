#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Plan item 248: compare HyperRoute surface creepage checks with KiCad 10.0.9 DRC.

Offline tests validate the fixture definitions, analytical hand values, rule file
generators, report parsers, table formatter, and CLI error paths without KiCad.

Live tests run every Item 247 fixture (10 um inside and 10 um outside the limit)
plus the KiCad issue 24523 staggered-NPTH slot fixture against both KiCad 10.0.9
and HyperRoute (1 thread and 4 threads). When KR_REQUIRE_LIVE=1 is set, missing
KiCad or HyperRoute fails instead of skipping.
"""
from __future__ import annotations

import io
import json
import os
import shutil
import sys
import tempfile
import unittest
from contextlib import redirect_stderr, redirect_stdout
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
TOOLS = os.path.join(ROOT, "tools")
if TOOLS not in sys.path:
    sys.path.insert(0, TOOLS)

import creepage_kicad_compare as ckc  # noqa: E402
import kicad_roundtrip as kr_rt  # noqa: E402

KICAD_CLI = shutil.which("kicad-cli")
ROUTER = os.environ.get("KR_ROUTER", "")
REQUIRE_LIVE = os.environ.get("KR_REQUIRE_LIVE") == "1"
LIVE = KICAD_CLI is not None and bool(ROUTER) and os.path.isfile(ROUTER)


class CreepageCompareOfflineTests(unittest.TestCase):
    """Offline tests for the Item 248 fixture matrix and helper functions."""

    def test_fixture_matrix_covers_all_item247_limits_and_issue24523(self):
        fixtures = ckc.build_fixtures()
        names = [f.name for f in fixtures]
        self.assertEqual(len(names), len(set(names)))
        expected = {
            "flat_surface",
            "rect_slot_end",
            "oval_npth_slot_end",
            "narrow_rect_slot",
            "narrow_oval_npth_slot",
            "npth_circle_hole",
            "narrow_npth_circle",
            "edge_wrap_direct",
            "edge_wrap_offset",
            "hole_wall_wrap",
            "wide_edge_notch",
            "issue24523_staggered_npth_slots",
        }
        self.assertEqual(set(names), expected)
        by_name = {f.name: f for f in fixtures}
        self.assertAlmostEqual(by_name["flat_surface"].hand_mm, 8.0, places=6)
        self.assertAlmostEqual(by_name["rect_slot_end"].hand_mm, 10.485281, places=5)
        self.assertAlmostEqual(by_name["oval_npth_slot_end"].hand_mm, 10.096120, places=5)
        self.assertAlmostEqual(by_name["npth_circle_hole"].hand_mm, 8.256966, places=5)
        self.assertAlmostEqual(by_name["edge_wrap_direct"].hand_mm, 5.6, places=6)
        self.assertAlmostEqual(by_name["edge_wrap_offset"].hand_mm, 6.881860, places=5)
        self.assertAlmostEqual(by_name["hole_wall_wrap"].hand_mm, 7.6, places=6)
        self.assertAlmostEqual(by_name["issue24523_staggered_npth_slots"].hand_mm, 2.998532, places=5)
        self.assertEqual(
            by_name["issue24523_staggered_npth_slots"].extra_limits_mm,
            (("rule_5mm", 5.0, "fail", "fail"),),
        )

    def test_rule_and_spec_generators_and_parsers(self):
        pro = ckc.build_kicad_project(1.0)
        self.assertEqual(pro["board"]["design_settings"]["rule_severities"]["creepage"], "error")
        self.assertEqual(pro["board"]["design_settings"]["rules"]["min_groove_width"], 1.0)

        dru = ckc.build_kicad_dru(8.010)
        self.assertIn("(constraint creepage (min 8.010000mm))", dru)
        self.assertIn("A.NetName == 'HV1' && B.NetName == 'LV'", dru)

        spec = ckc.build_insulation_spec(5.0, 8.010, 1.0)
        self.assertEqual(spec["schema_version"], 1)
        self.assertEqual(spec["pairs"][0]["min_creepage_mm"], 8.01)
        self.assertEqual(spec["pairs"][0]["min_slot_width_mm"], 1.0)

        self.assertEqual(ckc.parse_kicad_creepage_report({"violations": []}), ("pass", None))
        self.assertEqual(
            ckc.parse_kicad_creepage_report(
                {
                    "violations": [
                        {"type": "clearance", "description": "actual 0.1 mm"},
                        {
                            "type": "creepage",
                            "description": "Creepage violation (rule 'hv_lv_creepage' creepage 8.0100 mm; actual 8.0000 mm)",
                        },
                    ]
                }
            ),
            ("fail", 8.0),
        )
        self.assertEqual(
            ckc.parse_kicad_creepage_report({"violations": [{"type": "creepage", "description": "no distance"}]}),
            ("fail", None),
        )

        hr_audit = {
            "insulation": {
                "pairs": [
                    {
                        "surface_distance_mm": 8.0,
                        "checks": [
                            {"requirement": "clearance", "result": "pass"},
                            {"requirement": "creepage", "result": "fail"},
                        ],
                    }
                ]
            }
        }
        self.assertEqual(ckc.parse_hyperroute_creepage_report(hr_audit), ("fail", 8.0))
        with self.assertRaises(ValueError):
            ckc.parse_hyperroute_creepage_report({})
        with self.assertRaises(ValueError):
            ckc.parse_hyperroute_creepage_report({"insulation": {"pairs": [{"checks": []}]}})

    def test_markdown_formatter_and_cli_paths(self):
        row = ckc.ComparisonRow(
            fixture="flat_surface",
            title="Flat surface",
            variant="inside_10um",
            hand_mm=8.0,
            limit_mm=8.01,
            min_slot_width_mm=1.0,
            hyperroute_result="fail",
            hyperroute_mm=8.0,
            hyperroute_exit_1t=3,
            hyperroute_exit_4t=3,
            deterministic_1t_4t=True,
            kicad_result="fail",
            kicad_mm=8.0,
            agreement=True,
            cause=ckc.CAUSE_MATCH,
        )
        md = ckc.format_markdown_table([row])
        self.assertIn("| `flat_surface` | `inside_10um` |", md)
        self.assertIn("fail (8.0000 mm)", md)

        err = io.StringIO()
        with redirect_stderr(err):
            self.assertEqual(ckc.main(["--router", "", "--kicad-cli", ""]), 64)
        self.assertIn("HyperRoute", err.getvalue())

        with tempfile.TemporaryDirectory(prefix="kr_248_cli_") as tmp:
            fake_router = os.path.join(tmp, "router")
            fake_kicad = os.path.join(tmp, "kicad")
            out_json = os.path.join(tmp, "out.json")
            open(fake_router, "w", encoding="utf-8").close()
            open(fake_kicad, "w", encoding="utf-8").close()

            err2 = io.StringIO()
            with redirect_stderr(err2):
                self.assertEqual(ckc.main(["--router", fake_router, "--kicad-cli", ""]), 64)
            self.assertIn("kicad-cli", err2.getvalue())

            with mock.patch.object(ckc, "run_matrix", return_value=[row]):
                out = io.StringIO()
                with redirect_stdout(out):
                    self.assertEqual(
                        ckc.main(["--router", fake_router, "--kicad-cli", fake_kicad, "--markdown", "--json-out", out_json]),
                        0,
                    )
                self.assertIn("`flat_surface`", out.getvalue())
                with open(out_json, encoding="utf-8") as f:
                    saved = json.load(f)
                self.assertEqual(saved[0]["fixture"], "flat_surface")

                out2 = io.StringIO()
                with redirect_stdout(out2):
                    self.assertEqual(ckc.main(["--router", fake_router, "--kicad-cli", fake_kicad]), 0)
                self.assertEqual(json.loads(out2.getvalue())[0]["fixture"], "flat_surface")

    def test_run_single_case_reports_kicad_error(self):
        fixture = ckc.build_fixtures()[0]
        failed = mock.Mock(returncode=2, stderr="drc boom")
        with mock.patch.object(kr_rt, "run_hidden", return_value=failed):
            with self.assertRaisesRegex(RuntimeError, "drc boom"):
                ckc.run_single_case(fixture, "inside_10um", 8.01, "router", "kicad-cli")


class CreepageCompareLiveTests(unittest.TestCase):
    """Live KiCad 10.0.9 and HyperRoute surface distance comparison."""

    def setUp(self):
        if not LIVE:
            if REQUIRE_LIVE:
                self.fail("KR_REQUIRE_LIVE=1 but kicad-cli or KR_ROUTER is missing")
            self.skipTest("live KiCad 10.0.9 and KR_ROUTER required")

    def test_live_kicad_10_0_9_and_hyperroute_matrix(self):
        ver = kr_rt.run_hidden([KICAD_CLI, "version"], capture_output=True, text=True, check=True)
        self.assertTrue(
            ver.stdout.strip().startswith("10.0."),
            f"Expected KiCad 10.0.x, got {ver.stdout.strip()!r}",
        )

        fixtures = ckc.build_fixtures()
        by_name = {f.name: f for f in fixtures}
        rows = ckc.run_matrix(ROUTER, KICAD_CLI, fixtures)
        self.assertEqual(len(rows), 25)

        for row in rows:
            fixture = by_name[row.fixture]
            with self.subTest(fixture=row.fixture, variant=row.variant):
                # Determinism: 1 thread and 4 threads must produce identical audit JSON and exit code.
                self.assertTrue(row.deterministic_1t_4t, f"1t vs 4t mismatch on {row.fixture}/{row.variant}")

                # Analytical accuracy: HyperRoute must match the hand value within 1 um.
                self.assertIsNotNone(row.hyperroute_mm)
                self.assertLessEqual(abs(row.hyperroute_mm - row.hand_mm), ckc.DISTANCE_TOL_MM)

                if row.variant == "inside_10um":
                    # Zero known violations may pass in HyperRoute.
                    self.assertEqual(row.hyperroute_result, "fail")
                    self.assertEqual(row.hyperroute_exit_1t, 3)
                    self.assertEqual(row.kicad_result, fixture.expected_kicad_inside)
                    if row.kicad_result == "fail":
                        self.assertIsNotNone(row.kicad_mm)
                        self.assertLessEqual(abs(row.kicad_mm - row.hand_mm), ckc.DISTANCE_TOL_MM)
                elif row.variant == "outside_10um":
                    if fixture.expected_hardware_unknown:
                        # Item 251: an un-enveloped >= 2 mm NPTH hole refuses Pass (unknown, rc=2)
                        # while still matching the exact analytical surface distance above.
                        self.assertEqual(row.hyperroute_result, "unknown")
                        self.assertEqual(row.hyperroute_exit_1t, 2)
                    else:
                        self.assertEqual(row.hyperroute_result, "pass")
                        expected_exit = 0 if fixture.expected_clearance_pass else 2
                        self.assertEqual(row.hyperroute_exit_1t, expected_exit)
                    self.assertEqual(row.kicad_result, fixture.expected_kicad_outside)
                else:
                    # Cited KiCad issue 24523 rule: 3.0 mm winding path against 5.0 mm rule.
                    self.assertEqual(row.variant, "rule_5mm")
                    self.assertEqual(row.hyperroute_result, "fail")
                    self.assertEqual(row.hyperroute_exit_1t, 3)
                    self.assertEqual(row.kicad_result, "fail")
                    self.assertIsNotNone(row.kicad_mm)
                    self.assertLessEqual(abs(row.kicad_mm - row.hand_mm), ckc.DISTANCE_TOL_MM)


if __name__ == "__main__":
    unittest.main()
