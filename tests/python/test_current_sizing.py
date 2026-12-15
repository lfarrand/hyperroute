#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Unit tests for tools/ipc2152_calibration.py (plan item 17 / Step W2, no KiCad required)."""

from __future__ import annotations

from contextlib import redirect_stderr, redirect_stdout
import io
import json
import math
from pathlib import Path
import sys
import unittest

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent.parent
sys.path.insert(0, str(ROOT / "tools"))

import ipc2152_calibration as cal  # noqa: E402


class TestIpc2152Calibration(unittest.TestCase):
    def test_copper_resistivity_and_loss(self):
        rho20 = cal.copper_resistivity_ohm_m(20.0)
        self.assertAlmostEqual(rho20, 1.7241e-8, places=15)
        rho35 = cal.copper_resistivity_ohm_m(35.0)
        self.assertGreater(rho35, rho20)
        with self.assertRaises(ValueError):
            cal.copper_resistivity_ohm_m(-60.0)
        with self.assertRaises(ValueError):
            cal.copper_resistivity_ohm_m(300.0)

        loss = cal.resistive_loss_w_per_m(2.0, 1000.0, 35.0, ambient_c=25.0, delta_t_c=10.0)
        expected = 4.0 * rho35 / (1e-3 * 35e-6)
        self.assertAlmostEqual(loss, expected, places=12)

        for bad_args in (
            (-1.0, 1000.0, 35.0, 25.0, 10.0),
            (1.0, 0.0, 35.0, 25.0, 10.0),
            (1.0, 1000.0, 0.0, 25.0, 10.0),
            (1.0, 1000.0, 35.0, 25.0, -1.0),
        ):
            with self.assertRaises(ValueError):
                cal.resistive_loss_w_per_m(*bad_args)

    def test_item17_arithmetic_fixture(self):
        i_a = cal.empirical_item17_ampacity_a(1.0, 0.070, 60.0, k=3.3)
        self.assertAlmostEqual(i_a, 3.3 * math.sqrt(0.070) * math.sqrt(60.0), places=12)
        self.assertAlmostEqual(i_a, 6.762988, places=5)
        w_mm = cal.empirical_item17_width_mm(i_a, 0.070, 60.0, k=3.3)
        self.assertAlmostEqual(w_mm, 1.0, places=12)

        for bad in (
            (0.0, 0.070, 60.0, 3.3),
            (1.0, 0.0, 60.0, 3.3),
            (1.0, 0.070, 0.0, 3.3),
            (1.0, 0.070, 60.0, 0.0),
        ):
            with self.assertRaises(ValueError):
                cal.empirical_item17_ampacity_a(*bad)
            with self.assertRaises(ValueError):
                cal.empirical_item17_width_mm(*bad)

    def test_copper_weight_and_layer_scaling(self):
        w_1oz_out = cal.ipc2152_universal_width_um(2.0, 35.0, is_outer=True, delta_t_c=10.0)
        w_2oz_out = cal.ipc2152_universal_width_um(2.0, 70.0, is_outer=True, delta_t_c=10.0)
        w_05oz_out = cal.ipc2152_universal_width_um(2.0, 17.5, is_outer=True, delta_t_c=10.0)
        self.assertAlmostEqual(w_2oz_out, 0.5 * w_1oz_out, places=10)
        self.assertAlmostEqual(w_05oz_out, 2.0 * w_1oz_out, places=10)

        w_1oz_in = cal.ipc2152_universal_width_um(2.0, 35.0, is_outer=False, delta_t_c=10.0)
        w_2oz_in = cal.ipc2152_universal_width_um(2.0, 70.0, is_outer=False, delta_t_c=10.0)
        self.assertGreater(w_1oz_in, w_1oz_out)
        self.assertAlmostEqual(w_2oz_in, 0.5 * w_1oz_in, places=10)

        # Round-trip inverse.
        i_back = cal.ipc2152_universal_ampacity_a(w_1oz_out, 35.0, is_outer=True, delta_t_c=10.0)
        self.assertAlmostEqual(i_back, 2.0, places=12)

        # Invalid/out-of-range checks raise ValueError.
        with self.assertRaises(ValueError):
            cal.ipc2152_universal_width_um(0.0, 35.0)
        with self.assertRaises(ValueError):
            cal.ipc2152_universal_width_um(100.0, 35.0)
        with self.assertRaises(ValueError):
            cal.ipc2152_universal_width_um(1.0, 35.0, outer_cooling=0.0)
        with self.assertRaises(ValueError):
            cal.ipc2152_universal_width_um(0.05, 35.0)  # area < 1 mil^2
        with self.assertRaises(ValueError):
            cal.ipc2152_universal_ampacity_a(0.0, 35.0)
        with self.assertRaises(ValueError):
            cal.ipc2152_universal_ampacity_a(500.0, 0.0)
        with self.assertRaises(ValueError):
            cal.ipc2152_universal_ampacity_a(500.0, 35.0, delta_t_c=0.0)
        with self.assertRaises(ValueError):
            cal.ipc2152_universal_ampacity_a(500.0, 35.0, outer_cooling=-1.0)

    def test_ses_tick_ceiling_floors(self):
        # Exact docs/POWER_CURRENT.md ceiling fixture.
        res = cal.apply_width_floors_ses_ceil(150.0, 250.0, 250.04, units_per_um=10.0)
        self.assertEqual(res["ses_ticks"], 2501)
        self.assertAlmostEqual(res["encoded_um"], 250.1, places=9)
        self.assertGreaterEqual(res["encoded_um"], res["required_um"])
        self.assertEqual(res["governing_source"], "electrical")

        hard = cal.apply_width_floors_ses_ceil(150.0, 250.0, 200.0, units_per_um=10.0)
        self.assertEqual(hard["governing_source"], "hard_floor")
        self.assertEqual(hard["ses_ticks"], 2500)

        nom = cal.apply_width_floors_ses_ceil(300.0, 250.0, 200.0, units_per_um=10.0)
        self.assertEqual(nom["governing_source"], "nominal")

        for bad in (
            (-1.0, 250.0, 200.0, 10.0),
            (150.0, 250.0, 200.0, 0.0),
            (0.0, 0.0, 0.0, 10.0),
        ):
            with self.assertRaises(ValueError):
                cal.apply_width_floors_ses_ceil(*bad)

    def test_full_calibration_audit_and_underestimate_bounds(self):
        report = cal.run_calibration_audit()
        # 6 currents x 4 copper weights x 2 layer roles x 4 delta_t = 192 points.
        self.assertEqual(report["audit_grid"]["point_count"], 192)
        self.assertEqual(len(report["rows"]), 192)

        # Conservative IPC-2152 model must not underestimate any tabulated Fig 5-1 point.
        s = report["summary"]
        self.assertLessEqual(s["ipc2152_worst_underestimate_pct"], 0.01)
        self.assertLess(s["ipc2152_max_overestimate_pct"], 6.0)

        # Empirical fit underestimates conservative IPC-2152 (especially on inner / 0.5 oz),
        # which is the exact quantitative audit result required by Plan Item 17.
        self.assertGreater(s["empirical_worst_underestimate_pct"], 25.0)
        self.assertGreater(
            s["empirical_inner_worst_underestimate_pct"],
            s["empirical_outer_worst_underestimate_pct"],
        )

        # Item 17 fixture inside report.
        fx = report["item17_fixture"]
        self.assertAlmostEqual(fx["computed_current_a"], 6.762988, places=5)
        self.assertLess(fx["inverse_abs_error_mm"], 1e-12)

        # Reference lookup rejects unknown points.
        with self.assertRaises(KeyError):
            cal.reference_width_um(7.5, 35.0, True, 10.0)

    def test_cli_modes_and_preview_unresolved(self):
        # Default text audit.
        buf = io.StringIO()
        with redirect_stdout(buf):
            rc = cal.main([])
        self.assertEqual(rc, 0)
        self.assertIn("192 points", buf.getvalue())

        # JSON audit.
        buf = io.StringIO()
        with redirect_stdout(buf):
            rc = cal.main(["--json"])
        self.assertEqual(rc, 0)
        parsed = json.loads(buf.getvalue())
        self.assertEqual(parsed["audit_grid"]["point_count"], 192)

        # Markdown audit.
        buf = io.StringIO()
        with redirect_stdout(buf):
            rc = cal.main(["--markdown"])
        self.assertEqual(rc, 0)
        self.assertIn("# IPC-2152 & Plan Item 17 Empirical-Fit Calibration Audit", buf.getvalue())

        # CLI preview (IPC-2152 2 oz outer vs empirical).
        buf = io.StringIO()
        with redirect_stdout(buf):
            rc = cal.main(["--preview", "--current", "2.0", "--copper-oz", "2.0", "--floor-um", "250", "--json"])
        self.assertEqual(rc, 0)
        prev = json.loads(buf.getvalue())
        self.assertTrue(prev["resolved"])
        self.assertEqual(prev["thickness_um"], 70.0)
        self.assertGreaterEqual(prev["encoded_um"], prev["required_um"])

        buf = io.StringIO()
        with redirect_stdout(buf):
            rc = cal.main(["--preview", "--current", "1.5", "--inner", "--model", "empirical"])
        self.assertEqual(rc, 0)
        self.assertIn("empirical", buf.getvalue())

        # Out-of-range / invalid preview returns exit code 2 and resolved=False.
        err_buf = io.StringIO()
        with redirect_stderr(err_buf):
            rc = cal.main(["--preview", "--current", "-5.0", "--thickness-um", "35.0"])
        self.assertEqual(rc, 2)
        self.assertIn("UNRESOLVED", err_buf.getvalue())

        # Direct preview error paths.
        self.assertFalse(cal.preview_trace_width(1.0, 35.0, model="invalid")["resolved"])
        self.assertFalse(cal.preview_trace_width(1.0, 35.0, ambient_c=100.0, delta_t_c=60.0)["resolved"])
        self.assertFalse(cal.preview_trace_width(1.0, 5.0)["resolved"])
        self.assertFalse(cal.preview_trace_width(1.0, 35.0, delta_t_c=0.5)["resolved"])
        self.assertFalse(cal.preview_trace_width(1.0, 35.0, ambient_c=-50.0)["resolved"])
        self.assertFalse(cal.preview_trace_width(0.05, 35.0)["resolved"])


if __name__ == "__main__":
    unittest.main()
