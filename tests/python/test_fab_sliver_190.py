#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Unit and integration tests for Plan Item 190 (width-eroded Gerber connectivity,
hole-class rules, fab surcharges, five-mutation self-test, and optional gerbonara check).
"""
from __future__ import annotations

import json
import os
import shutil
import sys
import tempfile
import types
import unittest
from unittest import mock

REPO_ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
TOOLS_DIR = os.path.join(REPO_ROOT, "tools")
if TOOLS_DIR not in sys.path:
    sys.path.insert(0, TOOLS_DIR)

import fab_output_check as foc  # noqa: E402


def _find_hyperroute_for_tests() -> str | None:
    for env_key in ("KR_ROUTER", "HYPERROUTE_BIN"):
        env_bin = os.environ.get(env_key)
        if env_bin and os.path.isfile(env_bin):
            return env_bin
    candidates = [
        os.path.join(REPO_ROOT, "build", "hyperroute"),
        os.path.join(REPO_ROOT, "build", "hyperroute.exe"),
        os.path.join(REPO_ROOT, "build", "Release", "hyperroute.exe"),
    ]
    for path in candidates:
        if os.path.isfile(path):
            return path
    return shutil.which("hyperroute")


def _write_sliver_fixture(directory: str, bridge_width_mm: float) -> tuple[str, str]:
    """Create a 2-layer Gerber/drill/IPC fixture where SIG_A pads join via a bridge of `bridge_width_mm`."""
    os.makedirs(directory, exist_ok=True)
    prof = (
        "%FSLAX46Y46*%\n"
        "%MOMM*%\n"
        "%TF.SameCoordinates,SLIV190PY*%\n"
        "%TF.FileFunction,Profile,NP*%\n"
        "%ADD10C,0.100000*%\n"
        "D10*\nG01*\n"
        "X0Y0D02*\nX20000000Y0D01*\nX20000000Y20000000D01*\nX0Y20000000D01*\nX0Y0D01*\n"
        "M02*\n"
    )
    f_cu = "\n".join([
        "%FSLAX46Y46*%",
        "%MOMM*%",
        "%TF.SameCoordinates,SLIV190PY*%",
        "%TF.FileFunction,Copper,L1,Top*%",
        "%TA.AperFunction,ComponentPad*%",
        "%ADD10C,1.600000*%",
        "%TA.AperFunction,Conductor*%",
        f"%ADD11C,{bridge_width_mm:.6f}*%",
        "%LPD*%",
        "%TO.N,SIG_A*%",
        "D10*",
        "X5000000Y5000000D03*",
        "X15000000Y5000000D03*",
        "D11*",
        "G01*",
        "X5000000Y5000000D02*",
        "X15000000Y5000000D01*",
        "M02*",
    ]) + "\n"
    b_cu = "\n".join([
        "%FSLAX46Y46*%",
        "%MOMM*%",
        "%TF.SameCoordinates,SLIV190PY*%",
        "%TF.FileFunction,Copper,L2,Bot*%",
        "%ADD10C,1.600000*%",
        "%LPD*%",
        "%TO.N,SIG_A*%",
        "D10*",
        "X5000000Y5000000D03*",
        "X15000000Y5000000D03*",
        "M02*",
    ]) + "\n"
    pth = "\n".join([
        "M48",
        ";#@! TF.SameCoordinates,SLIV190PY",
        ";#@! TF.FileFunction,Plated,1,2,PTH",
        "FMAT,2",
        "METRIC",
        "T1C0.800",
        "%",
        "G90",
        "G05",
        "T1",
        "X5.000Y5.000",
        "X15.000Y5.000",
        "M30",
    ]) + "\n"
    manifest = {
        "manifest_version": 1,
        "unit": "mm",
        "copper_layers": ["F.Cu", "B.Cu"],
        "files": [
            {"path": "f.gtl", "role": "copper", "layer": "F.Cu", "copper_index": 0},
            {"path": "b.gbl", "role": "copper", "layer": "B.Cu", "copper_index": 1},
            {"path": "prof.gm1", "role": "profile"},
            {"path": "board-PTH.drl", "role": "drill", "plating": "plated", "span": [0, 1]},
        ],
    }
    for name, body in (
        ("prof.gm1", prof),
        ("f.gtl", f_cu),
        ("b.gbl", b_cu),
        ("board-PTH.drl", pth),
    ):
        with open(os.path.join(directory, name), "w", encoding="utf-8", newline="\n") as f:
            f.write(body)
    with open(os.path.join(directory, "manifest.json"), "w", encoding="utf-8", newline="\n") as f:
        json.dump(manifest, f, indent=2)

    ipc = "\n".join([
        "P  JOB   sliver_190",
        "P  UNITS CUST 1",
        foc._fmt_self_test_ipc("317", "SIG_A", "U1", "1", 5000.0, 5000.0, access="A00", drill_um=800.0),
        foc._fmt_self_test_ipc("317", "SIG_A", "U2", "1", 15000.0, 5000.0, access="A00", drill_um=800.0),
        "999",
    ]) + "\n"
    ipc_path = os.path.join(directory, "oracle.d356")
    with open(ipc_path, "w", encoding="utf-8", newline="\n") as f:
        f.write(ipc)
    return directory, ipc_path


class TestItem190SelfTestAndSliver(unittest.TestCase):
    def setUp(self):
        self.hr = _find_hyperroute_for_tests()
        if not self.hr:
            self.skipTest("hyperroute binary not built")

    def test_five_mutation_self_test_cli_and_codes(self):
        with tempfile.TemporaryDirectory() as tmp:
            out_json = os.path.join(tmp, "selftest.json")
            rc = foc.main([
                "--self-test",
                "--hyperroute", self.hr,
                "--json", out_json,
            ])
            self.assertEqual(rc, 0)
            with open(out_json, encoding="utf-8") as f:
                rep = json.load(f)
            self.assertTrue(rep["passed"], rep)
            self.assertTrue(rep["baseline_passed"], rep)
            self.assertEqual(rep["mutations_passed"], 5)
            self.assertEqual(rep["mutations_total"], 5)
            by_name = {m["mutation"]: m for m in rep["mutations"]}
            self.assertEqual(
                set(by_name.keys()),
                {
                    "cut_track",
                    "two_net_bridge",
                    "pad_gap_shift_50um",
                    "deleted_plated_via_drill",
                    "inner_plane_island_short",
                },
            )
            self.assertIn("open_circuit", by_name["cut_track"]["detected_codes"])
            self.assertIn("short_circuit", by_name["two_net_bridge"]["detected_codes"])
            self.assertIn("copper_spacing_violation", by_name["pad_gap_shift_50um"]["detected_codes"])
            self.assertAlmostEqual(by_name["pad_gap_shift_50um"]["location"]["measured_um"], 50.0, delta=3.0)
            self.assertIn("stacked_pads_without_plated_hole", by_name["deleted_plated_via_drill"]["detected_codes"])
            self.assertIn("inner_plane_short", by_name["inner_plane_island_short"]["detected_codes"])
            for m in rep["mutations"]:
                self.assertTrue(m["caught"], m)
                self.assertIsNotNone(m["location"], m)

    def test_sliver_40um_fails_and_150um_passes_without_net_label_repair(self):
        with tempfile.TemporaryDirectory() as tmp:
            g_bad, ipc_bad = _write_sliver_fixture(os.path.join(tmp, "sliver40"), 0.040)
            rep_bad = foc.check_fabrication_outputs(
                gerber_dir=g_bad,
                ipcd356_path=ipc_bad,
                hyperroute_bin=self.hr,
                second_checker_mode="none",
            )
            self.assertFalse(rep_bad["geometry_ok"])
            self.assertEqual(rep_bad["opens"], [])
            self.assertGreaterEqual(len(rep_bad["fragile_sliver_connections"]), 1)
            sf = rep_bad["fragile_sliver_connections"][0]
            self.assertEqual(sf["code"], "fragile_sliver_connection")
            self.assertEqual(sf["layer"], "F.Cu")
            self.assertAlmostEqual(sf["measured_width_um"], 40.0, delta=4.0)
            self.assertAlmostEqual(sf["y_um"], 5000.0, delta=15.0)
            self.assertGreaterEqual(len(rep_bad["eroded_opens"]), 1)
            self.assertEqual(rep_bad["eroded_opens"][0]["net"], "SIG_A")

            g_ok, ipc_ok = _write_sliver_fixture(os.path.join(tmp, "track150"), 0.150)
            rep_ok = foc.check_fabrication_outputs(
                gerber_dir=g_ok,
                ipcd356_path=ipc_ok,
                hyperroute_bin=self.hr,
                second_checker_mode="none",
            )
            self.assertTrue(rep_ok["geometry_ok"], rep_ok)
            self.assertEqual(rep_ok["fragile_sliver_connections"], [])
            self.assertEqual(rep_ok["eroded_opens"], [])

    def test_gbrjob_paste_and_soldermask_forwarding_and_surcharges(self):
        with tempfile.TemporaryDirectory() as tmp:
            prof = (
                "%FSLAX46Y46*%\n%MOMM*%\n%TF.SameCoordinates,PASTE190*%\n%TF.FileFunction,Profile,NP*%\n"
                "%ADD10C,0.100000*%\nD10*\nG01*\nX0Y0D02*\nX20000000Y0D01*\nX20000000Y20000000D01*\nX0Y20000000D01*\nX0Y0D01*\nM02*\n"
            )
            f_cu = (
                "%FSLAX46Y46*%\n%MOMM*%\n%TF.SameCoordinates,PASTE190*%\n%TF.FileFunction,Copper,L1,Top*%\n"
                "%TA.AperFunction,ViaPad*%\n%ADD10C,0.350000*%\n%LPD*%\n%TO.N,SIG_A*%\nD10*\nX10000000Y10000000D03*\nM02*\n"
            )
            b_cu = (
                "%FSLAX46Y46*%\n%MOMM*%\n%TF.SameCoordinates,PASTE190*%\n%TF.FileFunction,Copper,L2,Bot*%\n"
                "%TA.AperFunction,ViaPad*%\n%ADD10C,0.350000*%\n%LPD*%\n%TO.N,SIG_A*%\nD10*\nX10000000Y10000000D03*\nM02*\n"
            )
            f_paste = (
                "%FSLAX46Y46*%\n%MOMM*%\n%TF.SameCoordinates,PASTE190*%\n%TF.FileFunction,Paste,Top*%\n"
                "%ADD10R,1.000000X1.000000*%\n%LPD*%\nD10*\nX10000000Y10000000D03*\nM02*\n"
            )
            f_mask = (
                "%FSLAX46Y46*%\n%MOMM*%\n%TF.SameCoordinates,PASTE190*%\n%TF.FileFunction,SolderMask,Top*%\n"
                "%ADD10R,1.100000X1.100000*%\n%LPD*%\nD10*\nX10000000Y10000000D03*\nM02*\n"
            )
            pth = (
                "M48\n;#@! TF.SameCoordinates,PASTE190\n;#@! TF.FileFunction,Plated,1,2,PTH\n"
                "FMAT,2\nMETRIC\nT1C0.180\n%\nG90\nG05\nT1\nX10.000Y10.000\nM30\n"
            )
            gbrjob = {
                "GeneralSpecs": {"LayerNumber": 2},
                "FilesAttributes": [
                    {"Path": "f.gtl", "FileFunction": "Copper,L1,Top"},
                    {"Path": "b.gbl", "FileFunction": "Copper,L2,Bot"},
                    {"Path": "f.gtp", "FileFunction": "Paste,Top"},
                    {"Path": "f.gts", "FileFunction": "SolderMask,Top"},
                    {"Path": "prof.gm1", "FileFunction": "Profile"},
                ],
                "MaterialStackup": [
                    {"Type": "Copper", "Name": "F.Cu"},
                    {"Type": "Copper", "Name": "B.Cu"},
                ],
            }
            for fn, body in (
                ("prof.gm1", prof),
                ("f.gtl", f_cu),
                ("b.gbl", b_cu),
                ("f.gtp", f_paste),
                ("f.gts", f_mask),
                ("board-PTH.drl", pth),
            ):
                with open(os.path.join(tmp, fn), "w", encoding="utf-8", newline="\n") as f:
                    f.write(body)
            with open(os.path.join(tmp, "board.gbrjob"), "w", encoding="utf-8", newline="\n") as f:
                json.dump(gbrjob, f)
            ipc_path = os.path.join(tmp, "oracle.d356")
            with open(ipc_path, "w", encoding="utf-8", newline="\n") as f:
                f.write("P  UNITS CUST 1\n999\n")

            rep = foc.check_fabrication_outputs(
                gerber_dir=tmp,
                ipcd356_path=ipc_path,
                hyperroute_bin=self.hr,
                second_checker_mode="none",
                fab_profile="2026-standard-2layer",
            )
            fa = rep["fab_profile_audit"]
            self.assertFalse(fa["profile"]["is_live_price_quote"])
            profile = fa["profile"]
            self.assertEqual(profile["version"], "2026-12-26.1")
            self.assertTrue(profile["copper_assumed"])
            self.assertEqual(
                set(profile["sources"]),
                set(profile["limits_um"]) | set(profile["limits_ratio"]) | {"via_protection"},
            )
            self.assertTrue(profile["sources"]["min_track_width"]["confirmed"])
            self.assertFalse(profile["sources"]["small_via_mid_pad_min"]["confirmed"])
            self.assertEqual(fa["hard_limit_findings"], [])
            sc_codes = {s["code"] for s in fa["surcharge_findings"]}
            self.assertIn("small_via_surcharge", sc_codes)
            self.assertIn("filled_capped_via_required", sc_codes)


class TestGerbonaraCrossCheck(unittest.TestCase):
    def test_gerbonara_absent_reports_unavailable(self):
        with tempfile.TemporaryDirectory() as tmp:
            with mock.patch("importlib.util.find_spec", return_value=None):
                res = foc.run_gerbonara_area_check(tmp, {"layers": [], "islands": []})
            self.assertFalse(res["available"])
            self.assertEqual(res["verdict"], "unavailable")
            self.assertEqual(res["tool"], "gerbonara")

    def test_gerbonara_mocked_pass_mismatch_and_error_paths(self):
        with tempfile.TemporaryDirectory() as tmp:
            f_path = os.path.join(tmp, "f.gtl")
            with open(f_path, "w", encoding="utf-8") as f:
                f.write("M02*\n")
            phys = {
                "layers": [{"name": "F.Cu", "path": "f.gtl", "role": "copper", "copper_index": 0}],
                "islands": [{"layer_index": 0, "area_um2": 10_000_000.0}],  # 10.0 mm^2
            }

            class FakeObj:
                def __init__(self, area_val, dark=True):
                    self._area = area_val
                    self.polarity_dark = dark

                def area(self):
                    return self._area

            class FakeFile:
                def __init__(self, mode):
                    self._mode = mode
                    if mode == "objects":
                        self.objects = [FakeObj(12.0, True), FakeObj(2.0, False)]

                def copper_area_mm2(self):
                    if self._mode == "pass":
                        return 10.01
                    if self._mode == "mismatch":
                        return 5.0
                    raise RuntimeError("boom")

            for mode, expected in (("pass", "pass"), ("mismatch", "mismatch"), ("boom", "error")):
                fake_mod = types.SimpleNamespace(
                    __version__="0.9.test",
                    GerberFile=types.SimpleNamespace(open=lambda _p, m=mode: FakeFile(m)),
                )
                with mock.patch("importlib.util.find_spec", return_value=object()), \
                     mock.patch("importlib.import_module", return_value=fake_mod):
                    res = foc.run_gerbonara_area_check(tmp, phys)
                self.assertTrue(res["available"])
                self.assertEqual(res["verdict"], expected)

            # Test objects-list fallback area calculation.
            class FakeObjOnly:
                objects = [FakeObj(12.0, True), FakeObj(2.0, False)]

            fake_obj_mod = types.SimpleNamespace(
                __version__="0.9.obj",
                GerberFile=types.SimpleNamespace(open=lambda _p: FakeObjOnly()),
            )
            with mock.patch("importlib.util.find_spec", return_value=object()), \
                 mock.patch("importlib.import_module", return_value=fake_obj_mod):
                res_obj = foc.run_gerbonara_area_check(tmp, phys)
            self.assertEqual(res_obj["verdict"], "pass")

            # Test unsupported GerberFile with no area attribute.
            fake_unsup = types.SimpleNamespace(
                __version__="0.9.u",
                GerberFile=types.SimpleNamespace(open=lambda _p: object()),
            )
            with mock.patch("importlib.util.find_spec", return_value=object()), \
                 mock.patch("importlib.import_module", return_value=fake_unsup):
                res_unsup = foc.run_gerbonara_area_check(tmp, phys)
            self.assertEqual(res_unsup["verdict"], "unsupported")
            self.assertEqual(res_unsup["compared_layers"], 0)

            # Test import exception path.
            with mock.patch("importlib.util.find_spec", return_value=object()), \
                 mock.patch("importlib.import_module", side_effect=ImportError("broken")):
                res_imp = foc.run_gerbonara_area_check(tmp, phys)
            self.assertFalse(res_imp["available"])
            self.assertEqual(res_imp["verdict"], "error")


if __name__ == "__main__":
    unittest.main()
