# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Offline checks of the three validation tiers (item 568)."""

from contextlib import redirect_stderr, redirect_stdout
from copy import deepcopy
import hashlib
import html
import io
import json
import os
from pathlib import Path
import shutil
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import em3d_validation as em  # noqa: E402


class ValidationTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.manifest, cls.files = em.load_fixtures()
        cls.spec = cls.manifest["switching"]
        cls.deck = cls.files["bridge.cir"].decode("ascii")

    def test_published_sources(self):
        records = self.manifest["fixtures"]
        self.assertEqual(self.manifest["schema_version"], 1)
        self.assertEqual({v["tier"] for v in records.values()}, {1, 2, 3})
        self.assertTrue(all(v["license"] == "Apache-2.0" for v in records.values()))
        for name, repo in [("sim.csv", "antmicro/signal-integrity-test-board"),
                           ("vna.csv", "antmicro/gerber2ems"), (em.BOARD.name, "mjbots/moteus")]:
            self.assertRegex(records[name]["source"], rf"^https://github.com/{repo}/blob/[0-9a-f]{{40}}/")
        self.assertIn(b'"moteus-c1 r1.2"', self.files[em.BOARD.name])
        self.assertEqual(records["vna.csv"]["tier"], 2)
        self.assertEqual(records["bridge.cir"]["tier"], 3)

    def test_unverified_manifest(self):
        with tempfile.TemporaryDirectory() as work:
            path = Path(work) / "manifest.json"
            for key, value in [("license", None), ("source", None), ("sha256", None), ("tier", None),
                               ("license", "CC-BY-NC-4.0"), ("source", "some other board"),
                               ("sha256", "0" * 64), ("tier", 1)]:
                with self.subTest(key=key, value=value):
                    bad = deepcopy(self.manifest)
                    record = bad["fixtures"]["analytical.json"]
                    if value is None:
                        del record[key]
                    else:
                        record[key] = value
                    raw = (json.dumps(bad, indent=2) + "\n").encode()
                    path.write_bytes(raw)
                    with self.assertRaisesRegex(ValueError, "provenance"):
                        em.load_fixtures(path.parent)
                    # Check mandatory fields and licensing even if someone updates the pin.
                    if value is None or key == "license":
                        with patch.object(em, "MANIFEST_SHA256", hashlib.sha256(raw).hexdigest()):
                            with self.assertRaisesRegex(ValueError, "Invalid fixture provenance"):
                                em.load_fixtures(path.parent)

    def test_changed_fixture_bytes(self):
        with tempfile.TemporaryDirectory() as work:
            copy = Path(work) / "fixtures"
            shutil.copytree(em.FIXTURES, copy)
            for name in ("vna.csv", "sim.csv", "phase_a.json", "bridge.cir", "analytical.json"):
                with self.subTest(name=name):
                    (copy / name).write_bytes(self.files[name] + b"\n")
                    with self.assertRaisesRegex(ValueError, name):
                        em.load_fixtures(copy)
                    (copy / name).write_bytes(self.files[name])

    def test_line_and_passive_series_network(self):
        spec = json.loads(self.files["analytical.json"])
        result = em.analytical(spec)
        self.assertEqual(result["status"], "pass")
        self.assertAlmostEqual(result["z0_ohm"], 50)
        self.assertAlmostEqual(result["delay_s"] * 1e12, 149.270586, places=5)
        self.assertEqual(result["max_absolute_error"]["passivity_excess"], 0)
        for key, value, metric in [("width_mm", 0.4, "z0_ohm"), ("length_mm", 26, "phase_deg"),
                                   ("r_ohm", -1, "passivity_excess"), ("l_h", 1e-9, "rlc_s21")]:
            bad = deepcopy(spec)
            bad["microstrip" if key.endswith("_mm") else "series_rlc"][key] = value
            result = em.analytical(bad)
            self.assertEqual(result["status"], "fail")
            self.assertGreater(result["max_absolute_error"][metric], result["absolute_limits"][metric])

    def test_short_stub_replay(self):
        result = em.coupon(self.files["sim.csv"], self.files["vna.csv"], self.manifest["coupon"])
        self.assertEqual(result["status"], "compared")
        self.assertEqual(result["samples"], 655)
        self.assertEqual(result["range_hz"], [200000000, 3996997000])
        errors = result["s11_magnitude_difference"]
        self.assertAlmostEqual(errors["rms"], 0.08570493517)
        self.assertAlmostEqual(errors["max_absolute"], 0.172171466)
        self.assertEqual(errors["worst_hz"], 1349550000)
        self.assertIn("unknown", result["de_embedding"])
        self.assertIn("does not specify", result["calibration"])
        self.assertIsNone(result["laboratory_measurement_uncertainty"]["s11_absolute"])
        self.assertIsNone(result["simulated_uncertainty"]["s11_absolute"])
        with self.assertRaisesRegex(ValueError, "No common"):
            em.coupon(self.files["sim.csv"], b"Freq (MHz)\n6000\n", self.manifest["coupon"])

    def test_no_combined_budget(self):
        for merge in ("replace", "extra", "nested"):
            metadata = deepcopy(self.manifest["coupon"])
            if merge == "replace":
                del metadata["laboratory_measurement_uncertainty"]
            target = metadata["simulated_uncertainty"] if merge == "nested" else metadata
            target["combined_uncertainty"] = 0.25
            with self.assertRaisesRegex(ValueError, "separate"):
                em.coupon(self.files["sim.csv"], self.files["vna.csv"], metadata)

    @patch("socket.socket", side_effect=AssertionError("network"))
    @patch("subprocess.run", side_effect=AssertionError("solver"))
    @patch("importlib.util.find_spec", return_value=None)
    @patch("shutil.which", return_value=None)
    def test_offline_without_solvers(self, *_):
        report = em.validate()
        self.assertEqual(report["analytical"]["status"], "pass")
        self.assertEqual(report["coupon"]["status"], "compared")
        self.assertEqual(report["field_tools"], dict.fromkeys(("openEMS", "palace", "pypeec"), "unavailable"))
        for key in ("cutout", "switching"):
            self.assertEqual(report[key]["status"], "skipped")
        self.assertIn("ngspice unavailable", report["switching"]["reason"])
        self.assertIsNone(report["switching"]["simulated_uncertainty"])

    @patch.dict(os.environ, {"KR_ROUTER": ""})
    @patch.object(em, "ngspice", return_value=None)
    def test_reports_keep_both_fields(self, _):
        for fmt in ("json", "html", "text"):
            out = io.StringIO()
            with redirect_stdout(out):
                self.assertEqual(em.main(["--format", fmt]), 0)
            report = html.unescape(out.getvalue())
            self.assertEqual(report.count('"laboratory_measurement_uncertainty"'), 2)
            self.assertEqual(report.count('"simulated_uncertainty"'), 2)
            self.assertNotIn("combined", report)
            if fmt == "json":
                self.assertNotIn("status", json.loads(report))

    def test_solver_diagnostics(self):
        for log in ("high_peak = 90\n", "high_peak = nan\nlow_peak = 60\n"):
            with patch.object(em, "run_local", return_value=log), self.assertRaisesRegex(ValueError, "peak"):
                em.spice_peak("ngspice", self.deck, 3, 25)
        with self.assertRaisesRegex(ValueError, "bad input"):
            em.run_local([sys.executable, "-c", "import sys; sys.exit('bad input')"], ROOT)
        out = io.StringIO()
        with patch.object(em, "validate", side_effect=ValueError("bad deck")), redirect_stderr(out):
            self.assertEqual(em.main([]), 2)
        self.assertIn("bad deck", out.getvalue())

    def test_require_direction_magnitude_and_time_step(self):
        for values in ([60, 81, 60, 81], [65, 60, 65, 60], [95, 60, 95, 60], [82, 60, 81, 60]):
            with self.subTest(values=values), patch.object(em, "spice_peak", side_effect=values):
                self.assertEqual(em.switching("ngspice", self.deck, self.spec)["status"], "fail")

    def test_refuse_wrong_cutout(self):
        def wrong_board(args, work):
            board = (Path(work) / "c1.kicad_pcb").read_bytes()
            self.assertEqual(hashlib.sha256(board).hexdigest(), self.spec["prepared_board_sha256"])
            self.assertEqual((Path(work) / "request.json").read_bytes(), self.files["phase_a.json"])
            (Path(work) / "cutout.json").write_bytes(b'{"board_sha256":"wrong"}')

        with patch.object(em, "run_local", side_effect=wrong_board):
            with self.assertRaisesRegex(ValueError, "Wrong phase A"):
                em.cutout("hyperroute", self.files, self.spec)

    @unittest.skipUnless(em.ngspice(), "ngspice unavailable")
    def test_live_damping(self):
        result = em.switching(em.ngspice(), self.deck, self.spec)
        self.assertEqual(result["status"], "pass", result)
        self.assertEqual(result["damping_ohm"], [0.3, 3])
        self.assertGreater(result["peak_25ps_v"][0], 80)
        self.assertLess(result["peak_25ps_v"][1], 70)
        self.assertAlmostEqual(result["drop_v"], 21, delta=6)
        self.assertLessEqual(result["solver_error"]["max_step_delta_v"], 0.1)
        self.assertEqual(result["simulated_uncertainty"]["damping_sweep_peak_v"], result["peak_25ps_v"][::-1])
        self.assertIsNone(result["laboratory_measurement_uncertainty"])
        self.assertEqual(result["hardware_measurement"], "none")

    @unittest.skipUnless(os.getenv("KR_ROUTER"), "Set KR_ROUTER to check the real cutout")
    def test_live_phase_a(self):
        result = em.cutout(str(Path(os.environ["KR_ROUTER"]).resolve()), self.files, self.spec)
        self.assertEqual(result["status"], "exported")
        self.assertEqual(result["included"], 116)
        self.assertEqual(result["clip_nm"], [156500000, 85000000, 166000000, 95000000])


if __name__ == "__main__":
    unittest.main()
