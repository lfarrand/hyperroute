#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Unit and integration tests for Plan Item 147 (`tools/fab_output_check.py`)."""
from __future__ import annotations

import json
import os
import shutil
import stat
import sys
import tempfile
import unittest
from unittest import mock

REPO_ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
TOOLS_DIR = os.path.join(REPO_ROOT, "tools")
if TOOLS_DIR not in sys.path:
    sys.path.insert(0, TOOLS_DIR)

import fab_output_check as foc  # noqa: E402
from fab_outline import board_draws  # noqa: E402
from kicad_noswig import parse_sexpr  # noqa: E402


def _find_hyperroute_for_tests() -> str | None:
    env_bin = os.environ.get("HYPERROUTE_BIN")
    if env_bin and os.path.isfile(env_bin):
        return env_bin
    candidates = [
        os.path.join(REPO_ROOT, "build", "hyperroute"),
        os.path.join(REPO_ROOT, "build", "hyperroute.exe"),
        os.path.join(REPO_ROOT, "build", "Release", "hyperroute.exe"),
        os.path.join(os.path.dirname(REPO_ROOT), "build", "hyperroute"),
        os.path.join(os.path.dirname(REPO_ROOT), "build-clang", "hyperroute"),
    ]
    for path in candidates:
        if os.path.isfile(path):
            return path
    return shutil.which("hyperroute")


def _fmt_ipc_record(
    rec_type: str,
    net: str,
    ref: str,
    pin: str,
    x_um: float,
    y_um: float,
    *,
    access: str = "A00",
    drill_um: float = 800.0,
    plating: str = "P",
    midpoint: bool = False,
    step_um: float = 1.0,
) -> str:
    x_u = int(round(x_um / step_um))
    y_u = int(round(y_um / step_um))
    dash = "-" if pin else " "
    mid = "M" if midpoint else " "
    if drill_um > 0:
        d_u = int(round(drill_um / step_um))
        drill_col = f"D{d_u:04d}"
    else:
        drill_col = "     "
    plat = plating if plating else " "
    return (
        f"{rec_type:<3}{net:<14}   {ref:<6}{dash}{pin:<4}{mid}"
        f"{drill_col}{plat}{access}X{x_u:+07d}Y{y_u:+07d}X0160Y0160R000 S0      "
    )


def _write_two_net_fixture(
    directory: str,
    *,
    short_bridge: bool = False,
    missing_via_drill: bool = False,
    missing_pad_drill: bool = False,
    sever_u2_bcu_annulus: bool = False,
    shift_via_drill_um: tuple[float, float] = (0.0, 0.0),
    shift_all_drills_um: tuple[float, float] = (0.0, 0.0),
    mislabel_fcu_sig_a: str | None = None,
    disconnect_sig_a_same_label: bool = False,
    use_gbrjob: bool = False,
    cust_mode: int = 1,
) -> tuple[str, str]:
    """Create a deterministic 2-layer, 2-net Gerber + Excellon + IPC-D-356 fixture.

    Geometry (mm, Y-up):
      Board outline: 0..20 x 0..20
      Net SIG_A:
        - U1-1 (PTH at 5, 5) -> F.Cu trace to via (10, 5) -> B.Cu trace to U2-1 (PTH at 15, 5)
        - C1-1 (SMD B.Cu at 12.5, 5) sits directly on the B.Cu trace of SIG_A
      Net SIG_B:
        - U1-2 (PTH at 5, 12) -> F.Cu trace to U2-2 (PTH at 15, 12)
      Mechanical NPTH hole H1 at (2, 2).
    """
    os.makedirs(directory, exist_ok=True)
    sig_a_fcu_label = mislabel_fcu_sig_a if mislabel_fcu_sig_a is not None else "SIG_A"

    prof = (
        "%FSLAX46Y46*%\n"
        "%MOMM*%\n"
        "%TF.FileFunction,Profile,NP*%\n"
        "%ADD10C,0.100000*%\n"
        "D10*\nG01*\n"
        "X0Y0D02*\nX20000000Y0D01*\nX20000000Y20000000D01*\nX0Y20000000D01*\nX0Y0D01*\n"
        "M02*\n"
    )

    f_lines = [
        "%FSLAX46Y46*%",
        "%MOMM*%",
        "%TF.SameCoordinates,FIX147*%",
        "%TF.FileFunction,Copper,L1,Top*%",
        "%ADD10C,1.600000*%",
        "%ADD11C,0.500000*%",
        "%LPD*%",
        f"%TO.N,{sig_a_fcu_label}*%",
        "D10*",
        "X5000000Y5000000D03*",
        "X10000000Y5000000D03*",
        "X15000000Y5000000D03*",
    ]
    if not disconnect_sig_a_same_label:
        f_lines.extend([
            "D11*",
            "G01*",
            "X5000000Y5000000D02*",
            "X10000000Y5000000D01*",
        ])
    f_lines.extend([
        "%TO.N,SIG_B*%",
        "D10*",
        "X5000000Y12000000D03*",
        "X15000000Y12000000D03*",
        "D11*",
        "G01*",
        "X5000000Y12000000D02*",
        "X15000000Y12000000D01*",
    ])
    if short_bridge:
        f_lines.extend([
            "%TO.N,SIG_A*%",
            "D11*",
            "G01*",
            "X5000000Y5000000D02*",
            "X5000000Y12000000D01*",
        ])
    f_lines.append("M02*")

    b_lines = [
        "%FSLAX46Y46*%",
        "%MOMM*%",
        "%TF.SameCoordinates,FIX147*%",
        "%TF.FileFunction,Copper,L2,Bot*%",
        "%ADD10C,1.600000*%",
        "%ADD11C,0.500000*%",
        "%ADD12C,1.200000*%",
        "%LPD*%",
        "%TO.N,SIG_A*%",
        "D10*",
        "X5000000Y5000000D03*",
        "X10000000Y5000000D03*",
        "X12500000Y5000000D03*",
        "X15000000Y5000000D03*",
        "D11*",
        "G01*",
        "X10000000Y5000000D02*",
        "X15000000Y5000000D01*",
    ]
    if sever_u2_bcu_annulus:
        # Clear a 1.2mm circle around the 0.8mm plated drill at U2-1 (15,5) on B.Cu,
        # severing the annular ring from the plated barrel on B.Cu.
        b_lines.extend([
            "%LPC*%",
            "D12*",
            "X15000000Y5000000D03*",
            "%LPD*%",
        ])
    b_lines.extend([
        "%TO.N,SIG_B*%",
        "D10*",
        "X5000000Y12000000D03*",
        "X15000000Y12000000D03*",
        "M02*",
    ])

    sx_all, sy_all = shift_all_drills_um
    sx_via, sy_via = shift_via_drill_um
    pth_hits: list[tuple[float, float]] = []
    if not missing_pad_drill:
        pth_hits.append((5000.0 + sx_all, 5000.0 + sy_all))
    if not missing_via_drill:
        pth_hits.append((10000.0 + sx_all + sx_via, 5000.0 + sy_all + sy_via))
    pth_hits.append((15000.0 + sx_all, 5000.0 + sy_all))
    pth_hits.append((5000.0 + sx_all, 12000.0 + sy_all))
    pth_hits.append((15000.0 + sx_all, 12000.0 + sy_all))

    pth_lines = [
        "M48",
        ";#@! TF.SameCoordinates,FIX147",
        ";#@! TF.FileFunction,Plated,1,2,PTH",
        "FMAT,2",
        "METRIC",
        "T1C0.800",
        "%",
        "G90",
        "G05",
        "T1",
    ]
    for hx, hy in pth_hits:
        pth_lines.append(f"X{hx / 1000.0:.3f}Y{hy / 1000.0:.3f}")
    pth_lines.append("M30")

    npth_lines = [
        "M48",
        ";#@! TF.SameCoordinates,FIX147",
        ";#@! TF.FileFunction,NonPlated,1,2,NPTH",
        "FMAT,2",
        "METRIC",
        "T1C1.000",
        "%",
        "G90",
        "G05",
        "T1",
        f"X{(2000.0 + sx_all) / 1000.0:.3f}Y{(2000.0 + sy_all) / 1000.0:.3f}",
        "M30",
    ]

    with open(os.path.join(directory, "prof.gm1"), "w", encoding="utf-8", newline="\n") as f:
        f.write(prof)
    with open(os.path.join(directory, "f.gtl"), "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(f_lines) + "\n")
    with open(os.path.join(directory, "b.gbl"), "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(b_lines) + "\n")
    with open(os.path.join(directory, "board-PTH.drl"), "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(pth_lines) + "\n")
    with open(os.path.join(directory, "board-NPTH.drl"), "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(npth_lines) + "\n")

    if use_gbrjob:
        gbrjob = {
            "Header": {"GenerationSoftware": {"Vendor": "Test", "Application": "Fixture", "Version": "1"}},
            "GeneralSpecs": {"LayerNumber": 2, "Size": {"X": 20.0, "Y": 20.0}},
            "FilesAttributes": [
                {"Path": "f.gtl", "FileFunction": "Copper,L1,Top", "FilePolarity": "Positive"},
                {"Path": "b.gbl", "FileFunction": "Copper,L2,Bot", "FilePolarity": "Positive"},
                {"Path": "prof.gm1", "FileFunction": "Profile", "FilePolarity": "Positive"},
            ],
            "MaterialStackup": [
                {"Type": "Copper", "Name": "F.Cu"},
                {"Type": "Copper", "Name": "B.Cu"},
            ],
        }
        with open(os.path.join(directory, "board.gbrjob"), "w", encoding="utf-8", newline="\n") as f:
            json.dump(gbrjob, f, indent=2)
    else:
        manifest = {
            "manifest_version": 1,
            "unit": "mm",
            "copper_layers": ["F.Cu", "B.Cu"],
            "files": [
                {"path": "f.gtl", "role": "copper", "layer": "F.Cu", "copper_index": 0},
                {"path": "b.gbl", "role": "copper", "layer": "B.Cu", "copper_index": 1},
                {"path": "prof.gm1", "role": "profile"},
                {"path": "board-PTH.drl", "role": "drill", "plating": "plated", "span": [0, 1]},
                {"path": "board-NPTH.drl", "role": "drill", "plating": "non_plated", "span": [0, 1]},
            ],
        }
        with open(os.path.join(directory, "manifest.json"), "w", encoding="utf-8", newline="\n") as f:
            json.dump(manifest, f, indent=2)

    step = foc.IPC_CUST_STEP_UM[cust_mode]
    ipc_lines = [
        "P  JOB   two_net_fixture",
        f"P  UNITS CUST {cust_mode}",
        "P  NNAMEM0000 SIG_A",
        _fmt_ipc_record("317", "M0000", "U1", "1", 5000.0, 5000.0, access="A00", step_um=step),
        _fmt_ipc_record("317", "M0000", "VIA", "", 10000.0, 5000.0, access="A00", midpoint=True, step_um=step),
        _fmt_ipc_record("327", "M0000", "C1", "1", 12500.0, 5000.0, access="A02", drill_um=0.0, plating=" ", step_um=step),
        _fmt_ipc_record("317", "M0000", "U2", "1", 15000.0, 5000.0, access="A00", step_um=step),
        _fmt_ipc_record("317", "SIG_B", "U1", "2", 5000.0, 12000.0, access="A00", step_um=step),
        _fmt_ipc_record("317", "SIG_B", "U2", "2", 15000.0, 12000.0, access="A00", step_um=step),
        _fmt_ipc_record("367", "N/C", "H1", "", 2000.0, 2000.0, access="A00", drill_um=1000.0, plating="U", midpoint=True, step_um=step),
        "999",
    ]
    ipc_path = os.path.join(directory, "oracle.d356")
    with open(ipc_path, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(ipc_lines) + "\n")
    return directory, ipc_path


class TestIpcD356ParserAndGeometry(unittest.TestCase):
    def test_parse_cust_modes_aliases_and_errors(self):
        step = foc.IPC_CUST_STEP_UM[0]
        good = "\n".join([
            "C  comment line",
            "P  UNITS CUST 0",
            "P  NNAMEM0000 /LONG/NET/NAME",
            _fmt_ipc_record("317", "M0000", "U1", "1", 2540.0, 5080.0, step_um=step),
            _fmt_ipc_record("327", "GND", "C1", "2", 7620.0, 5080.0, access="A02", drill_um=0.0, plating=" ", step_um=step),
            _fmt_ipc_record("367", "N/C", "H1", "", 1000.0, 1000.0, drill_um=1000.0, plating="U", midpoint=True, step_um=step),
            "999",
        ])
        parsed = foc.parse_ipcd356_netlist(good)
        self.assertEqual(parsed["cust_mode"], 0)
        self.assertEqual(len(parsed["test_points"]), 2)
        self.assertEqual(len(parsed["mechanical_holes"]), 1)
        self.assertEqual(parsed["test_points"][0].net, "/LONG/NET/NAME")
        self.assertEqual(parsed["test_points"][0].pad_id(), "U1-1")
        self.assertEqual(parsed["test_points"][1].layer_index, 1)
        self.assertEqual(foc._normalize_net_label("/net/Vpil_0_3\\u002C3V"), "/net/vpil_0_3,3v")
        self.assertEqual(foc._normalize_net_label("Net-(D1-K)"), foc._normalize_net_label("NET-(D1-K)"))

        with self.assertRaises(ValueError):
            foc.parse_ipcd356_netlist("999\n")
        with self.assertRaises(ValueError):
            foc.parse_ipcd356_netlist("P  UNITS CUST 9\n999\n")
        with self.assertRaises(ValueError):
            foc.parse_ipcd356_netlist("P  UNITS CUST X\n999\n")
        with self.assertRaises(ValueError):
            foc.parse_ipcd356_netlist("P  UNITS CUST 0\n")
        with self.assertRaises(ValueError):
            foc.parse_ipcd356_netlist("P  UNITS CUST 0\n999BAD\n999\n")
        with self.assertRaises(ValueError):
            foc.parse_ipcd356_netlist("P  UNITS CUST 0\n317SHORT\n999\n")
        with self.assertRaises(ValueError):
            foc.parse_ipcd356_netlist("P  UNITS CUST 0\n317NET            U1    -1    D0100PZZZX+000000Y+000000\n999\n")

    def test_point_in_island_with_hole_and_slot_hole(self):
        island = {
            "bbox_um": [0.0, 0.0, 1000.0, 1000.0],
            "outer_um": [[0.0, 0.0], [1000.0, 0.0], [1000.0, 1000.0], [0.0, 1000.0]],
            "holes_um": [[[300.0, 300.0], [300.0, 700.0], [700.0, 700.0], [700.0, 300.0]]],
        }
        self.assertTrue(foc.point_hits_island(100.0, 100.0, island, 3.0))
        self.assertTrue(foc.point_hits_island(-2.0, 500.0, island, 3.0))
        self.assertFalse(foc.point_hits_island(-10.0, 500.0, island, 3.0))
        # Center of clear hole does NOT hit surviving copper.
        self.assertFalse(foc.point_hits_island(500.0, 500.0, island, 3.0))
        self.assertFalse(foc.point_hits_island(100.0, 100.0, {"bbox_um": None}, 3.0))

        slot = {"start_um": [0.0, 0.0], "end_um": [1000.0, 0.0], "diameter_um": 400.0, "is_slot": True}
        self.assertTrue(foc.point_hits_hole(500.0, 150.0, slot, 3.0))
        self.assertFalse(foc.point_hits_hole(500.0, 250.0, slot, 3.0))
        self.assertFalse(foc.point_hits_hole(0.0, 0.0, {"start_um": [0, 0], "diameter_um": 0.0}, 3.0))

    def test_second_checker_unavailable_disabled_and_mocked(self):
        with tempfile.TemporaryDirectory() as tmp:
            disabled = foc.run_second_checker(tmp, mode="none")
            self.assertFalse(disabled["available"])
            self.assertEqual(disabled["verdict"], "disabled")

            with mock.patch("shutil.which", return_value=None):
                unavail = foc.run_second_checker(tmp, mode="auto")
                self.assertFalse(unavail["available"])
                self.assertEqual(unavail["verdict"], "unavailable")
                self.assertEqual(unavail["checked_binaries"], ["klayout", "pcb-rnd"])

            fake_kl = os.path.join(tmp, "fake_klayout")
            fake_pr = os.path.join(tmp, "fake_pcbrnd")
            for p, out in ((fake_kl, "KLayout 0.29.0"), (fake_pr, "pcb-rnd 3.1.4")):
                with open(p, "w", encoding="utf-8", newline="\n") as f:
                    f.write(f"#!/bin/sh\necho '{out}'\nexit 0\n")
                os.chmod(p, os.stat(p).st_mode | stat.S_IEXEC)

            if os.name != "nt":
                kl_res = foc.run_second_checker(tmp, mode="klayout", klayout_bin=fake_kl)
                self.assertTrue(kl_res["available"])
                self.assertEqual(kl_res["tool"], "klayout")
                self.assertEqual(kl_res["verdict"], "pass")

                pr_res = foc.run_second_checker(tmp, mode="pcb-rnd", pcbrnd_bin=fake_pr)
                self.assertTrue(pr_res["available"])
                self.assertEqual(pr_res["tool"], "pcb-rnd")
                self.assertEqual(pr_res["verdict"], "pass")


class TestFabOutputFiveFaults(unittest.TestCase):
    def setUp(self):
        self.hr = _find_hyperroute_for_tests()
        if not self.hr:
            self.skipTest("hyperroute binary not built")

    def test_clean_two_net_fixture_passes_manifest_and_gbrjob(self):
        for use_gbrjob, cust in ((False, 1), (True, 0)):
            with tempfile.TemporaryDirectory() as tmp:
                gdir, ipc = _write_two_net_fixture(tmp, use_gbrjob=use_gbrjob, cust_mode=cust)
                with mock.patch("shutil.which", return_value=None):
                    rep = foc.check_fabrication_outputs(
                        gerber_dir=gdir,
                        ipcd356_path=ipc,
                        hyperroute_bin=self.hr,
                    )
                self.assertTrue(rep["geometry_ok"], rep)
                self.assertTrue(rep["attributes_ok"], rep)
                self.assertEqual(rep["geometry_verdict"], "pass")
                self.assertEqual(rep["attribute_verdict"], "pass")
                self.assertEqual(rep["opens"], [])
                self.assertEqual(rep["shorts"], [])
                self.assertEqual(rep["unmatched_test_points"], [])
                self.assertEqual(rep["missing_plated_drills"], [])
                self.assertEqual(rep["label_mismatches"], [])
                self.assertEqual(rep["summary"]["mechanical_holes"], 1)
                self.assertFalse(rep["second_checker"]["available"])

    def test_exported_outline_faults(self):
        close = "X0Y0D01*\nM02*"
        cut = "X2000000Y2000000D02*\nX4000000Y2000000D01*\nX4000000Y4000000D01*\n"
        for code, before, after, position in (
            ("gap", close, "X0Y5000D01*\nM02*", [0, 5]),
            ("duplicate", "M02*", "X0Y20000000D01*\nM02*", [0, 0]),
            ("open_cutout", "M02*", cut + "M02*", [2000, 2000]),
            ("wrong_layer", "Profile,NP", "Legend,Top", [0, 0]),
            ("crossing", "X20000000Y0D01*\nX20000000Y20000000D01*",
             "X20000000Y20000000D01*\nX20000000Y0D01*", [10000, 10000]),
        ):
            with self.subTest(code=code), tempfile.TemporaryDirectory() as tmp:
                gdir, ipc = _write_two_net_fixture(tmp, use_gbrjob=True, cust_mode=0)
                path = os.path.join(gdir, "prof.gm1")
                with open(path, encoding="utf-8") as f:
                    text = f.read()
                self.assertIn(before, text)
                with open(path, "w", encoding="utf-8") as f:
                    f.write(text.replace(before, after))
                report = foc.check_fabrication_outputs(
                    gerber_dir=gdir, ipcd356_path=ipc, hyperroute_bin=self.hr, second_checker_mode="none")
                self.assertFalse(report["geometry_ok"])
                self.assertEqual(report["geometry_verdict"], "fail")
                finding, = report["outline_findings"]
                self.assertEqual(finding["code"], "release.outline_" + code)
                self.assertEqual(finding["position_um"], position)
                self.assertEqual(finding["file"], "prof.gm1")

    def test_job_puts_the_profile_on_a_drawing_layer(self):
        with tempfile.TemporaryDirectory() as tmp:
            gdir, ipc = _write_two_net_fixture(tmp, use_gbrjob=True, cust_mode=0)
            path = os.path.join(gdir, "board.gbrjob")
            with open(path, encoding="utf-8") as f:
                job = json.load(f)
            next(e for e in job["FilesAttributes"] if e["Path"] == "prof.gm1")["FileFunction"] = "Legend,Top"
            with open(path, "w", encoding="utf-8") as f:
                json.dump(job, f)
            report = foc.check_fabrication_outputs(gerber_dir=gdir, ipcd356_path=ipc, hyperroute_bin=self.hr,
                                                   second_checker_mode="none")
            finding, = report["outline_findings"]
            self.assertFalse(report["geometry_ok"])
            self.assertEqual(finding["code"], "release.outline_wrong_layer")
            self.assertEqual(finding["position_um"], [0, 0])

    def test_profile_arcs_and_cutout_at_the_limit(self):
        with tempfile.TemporaryDirectory() as tmp:
            gdir, ipc = _write_two_net_fixture(tmp, use_gbrjob=False, cust_mode=1)
            path = os.path.join(gdir, "prof.gm1")
            with open(path, encoding="utf-8") as f:
                original = f.read()
            # Two clockwise arcs. The plot starts at the top of the cutout.
            cut = ("G75*\nX3000000Y4000000D02*\nG02*\n"
                   "X3000000Y2000000I0J-1000000D01*\nX3000000Y4000000I0J1000000D01*\n")
            with open(path, "w", encoding="utf-8") as f:
                f.write(original.replace("M02*", cut + "M02*"))
            for shift in (0, 1, 1.001):
                reference = board_draws(parse_sexpr(
                    '(kicad_pcb (gr_rect (start 0 0) (end 20 -20) (layer "Edge.Cuts"))'
                    f' (gr_circle (center {3+shift/1000} -3) (end {4+shift/1000} -3) (layer "Edge.Cuts")))')[0])
                report = foc.check_fabrication_outputs(gerber_dir=gdir, ipcd356_path=ipc, hyperroute_bin=self.hr,
                                                       second_checker_mode="none", outline_reference=reference)
                self.assertEqual(report["geometry_ok"], shift <= 1, report["outline_findings"])
                if shift > 1:
                    self.assertEqual(report["outline_findings"][0]["code"], "release.outline_mismatch")

    def test_fault_1_deliberate_copper_short_detected(self):
        with tempfile.TemporaryDirectory() as tmp:
            gdir, ipc = _write_two_net_fixture(tmp, short_bridge=True)
            out_json = os.path.join(tmp, "report.json")
            rc = foc.main([
                "--gerber-dir", gdir,
                "--ipcd356", ipc,
                "--hyperroute", self.hr,
                "--second-checker", "none",
                "--json", out_json,
            ])
            self.assertEqual(rc, 2)
            with open(out_json, encoding="utf-8") as f:
                rep = json.load(f)
            self.assertFalse(rep["geometry_ok"])
            self.assertEqual(rep["opens"], [])
            self.assertEqual(len(rep["shorts"]), 1)
            self.assertEqual(rep["shorts"][0]["nets"], ["SIG_A", "SIG_B"])

    def test_fault_2_missing_plated_drill_hit_detected_as_open(self):
        # Missing via drill breaks F.Cu-to-B.Cu bridge on SIG_A; SIG_B stays healthy.
        with tempfile.TemporaryDirectory() as tmp:
            gdir, ipc = _write_two_net_fixture(tmp, missing_via_drill=True)
            rep = foc.check_fabrication_outputs(
                gerber_dir=gdir, ipcd356_path=ipc, hyperroute_bin=self.hr, second_checker_mode="none"
            )
            self.assertFalse(rep["geometry_ok"])
            self.assertEqual(rep["shorts"], [])
            self.assertEqual([o["net"] for o in rep["opens"]], ["SIG_A"])
            self.assertIn("disconnected_groups", rep["opens"][0]["reasons"])

        # Missing PTH pad drill on U1-1 is detected as missing_plated_drill + split_through_hole_pad.
        with tempfile.TemporaryDirectory() as tmp:
            gdir, ipc = _write_two_net_fixture(tmp, missing_pad_drill=True)
            rep = foc.check_fabrication_outputs(
                gerber_dir=gdir, ipcd356_path=ipc, hyperroute_bin=self.hr, second_checker_mode="none"
            )
            self.assertFalse(rep["geometry_ok"])
            self.assertEqual([o["net"] for o in rep["opens"]], ["SIG_A"])
            self.assertEqual(len(rep["missing_plated_drills"]), 1)
            self.assertEqual(rep["missing_plated_drills"][0]["pad"], "U1-1")

    def test_fault_3_severed_pad_annulus_detected_as_open(self):
        with tempfile.TemporaryDirectory() as tmp:
            gdir, ipc = _write_two_net_fixture(tmp, sever_u2_bcu_annulus=True)
            rep = foc.check_fabrication_outputs(
                gerber_dir=gdir, ipcd356_path=ipc, hyperroute_bin=self.hr, second_checker_mode="none"
            )
            self.assertFalse(rep["geometry_ok"])
            self.assertEqual(rep["shorts"], [])
            self.assertEqual([o["net"] for o in rep["opens"]], ["SIG_A"])
            self.assertIn("disconnected_groups", rep["opens"][0]["reasons"])

    def test_fault_4_shifted_drill_registration_detected_without_repair(self):
        # Single drill shifted away from via pad -> open + drill registration failure.
        with tempfile.TemporaryDirectory() as tmp:
            gdir, ipc = _write_two_net_fixture(tmp, shift_via_drill_um=(2500.0, 0.0))
            rep = foc.check_fabrication_outputs(
                gerber_dir=gdir, ipcd356_path=ipc, hyperroute_bin=self.hr, second_checker_mode="none"
            )
            self.assertFalse(rep["geometry_ok"])
            self.assertFalse(rep["registration"]["drill_registration_ok"])
            self.assertEqual([o["net"] for o in rep["opens"]], ["SIG_A"])

        # Whole drill file shifted by +3mm in Y -> misses all pads, never repaired from expected netlist.
        with tempfile.TemporaryDirectory() as tmp:
            gdir, ipc = _write_two_net_fixture(tmp, shift_all_drills_um=(0.0, 3000.0))
            rep = foc.check_fabrication_outputs(
                gerber_dir=gdir, ipcd356_path=ipc, hyperroute_bin=self.hr, second_checker_mode="none"
            )
            self.assertFalse(rep["geometry_ok"])
            self.assertFalse(rep["registration"]["drill_registration_ok"])
            self.assertGreaterEqual(len(rep["opens"]), 2)
            self.assertGreaterEqual(len(rep["missing_plated_drills"]), 4)

    def test_fault_5_mislabelled_gerber_x2_attribute_keeps_geometry_verdict_and_reports_mismatch(self):
        # Physical copper and drills are unchanged; only %TO.N on F.Cu SIG_A is mislabelled as WRONG_NET.
        with tempfile.TemporaryDirectory() as tmp:
            gdir, ipc = _write_two_net_fixture(tmp, mislabel_fcu_sig_a="WRONG_NET")
            rc_default = foc.main([
                "--gerber-dir", gdir,
                "--ipcd356", ipc,
                "--hyperroute", self.hr,
                "--second-checker", "none",
                "--json", os.path.join(tmp, "r1.json"),
            ])
            rc_strict = foc.main([
                "--gerber-dir", gdir,
                "--ipcd356", ipc,
                "--hyperroute", self.hr,
                "--second-checker", "none",
                "--strict-labels",
                "--json", os.path.join(tmp, "r2.json"),
            ])
            self.assertEqual(rc_default, 0)
            self.assertEqual(rc_strict, 3)
            with open(os.path.join(tmp, "r1.json"), encoding="utf-8") as f:
                rep = json.load(f)
            # Geometry verdict is unchanged (pass, 0 opens, 0 shorts).
            self.assertTrue(rep["geometry_ok"])
            self.assertEqual(rep["geometry_verdict"], "pass")
            self.assertEqual(rep["opens"], [])
            self.assertEqual(rep["shorts"], [])
            # Attribute mismatch is reported without modifying geometry.
            self.assertFalse(rep["attributes_ok"])
            self.assertEqual(rep["attribute_verdict"], "mismatch")
            self.assertGreaterEqual(len(rep["label_mismatches"]), 1)

        # Physically disconnected islands sharing the SAME %TO.N label must NEVER be merged.
        with tempfile.TemporaryDirectory() as tmp:
            gdir, ipc = _write_two_net_fixture(tmp, disconnect_sig_a_same_label=True)
            rep = foc.check_fabrication_outputs(
                gerber_dir=gdir, ipcd356_path=ipc, hyperroute_bin=self.hr, second_checker_mode="none"
            )
            self.assertFalse(rep["geometry_ok"])
            self.assertEqual([o["net"] for o in rep["opens"]], ["SIG_A"])

    def test_isolated_thin_track_rejects_the_package_with_and_without_a_profile(self):
        # (track width in mm, profile, exit code). The reference profile has a limit of 90 um. The supplier does not
        # confirm the limit of 75 um of jlcpcb_8l_hdi.
        for width, profile, rc in ((0.05, None, 2), (0.10, None, 0), (0.05, "jlcpcb_2l_standard", 2),
                                   (0.05, "jlcpcb_8l_hdi", 2), (0.08, "jlcpcb_8l_hdi", 0)):
            with self.subTest(width=width, profile=profile), tempfile.TemporaryDirectory() as tmp:
                gdir, ipc = _write_two_net_fixture(tmp)
                path = os.path.join(gdir, "f.gtl")
                with open(path, encoding="utf-8") as f:
                    text = f.read()
                track = f"%TD*%\n%ADD20C,{width:.6f}*%\nD20*\nG01*\nX5000000Y16000000D02*\nX15000000Y16000000D01*\nM02*\n"
                with open(path, "w", encoding="utf-8", newline="\n") as f:
                    f.write(text.replace("M02*\n", track))
                out = os.path.join(tmp, "report.json")
                args = ["--gerber-dir", gdir, "--ipcd356", ipc, "--hyperroute", self.hr, "--second-checker", "none", "--json", out]
                self.assertEqual(foc.main(args + (["--fab-profile", profile] if profile else [])), rc)
                with open(out, encoding="utf-8") as f:
                    rep = json.load(f)
                self.assertEqual(rep["geometry_ok"], rc == 0)
                self.assertEqual(rep["opens"] + rep["shorts"] + rep["eroded_opens"], [])
                slivers = rep["fragile_sliver_connections"]
                self.assertEqual([s["code"] for s in slivers], ["below_min_track_width"] if rc else [])
                for s in slivers:
                    self.assertEqual(s["layer"], "F.Cu")
                    self.assertAlmostEqual(s["measured_width_um"], 1000.0 * width, delta=0.5)

    def test_cli_usage_and_error_paths(self):
        self.assertEqual(foc.main(["--tol-um", "-1", "--gerber-dir", "x", "--ipcd356", "y"]), 64)
        self.assertEqual(foc.main([]), 64)
        self.assertEqual(foc.main(["--gerber-dir", "x"]), 64)
        self.assertEqual(foc.main(["--gerber-dir", "/no/such/dir", "--ipcd356", "y", "--hyperroute", self.hr]), 1)
        with tempfile.TemporaryDirectory() as tmp:
            self.assertEqual(
                foc.main(["--gerber-dir", tmp, "--ipcd356", "y", "--hyperroute", "/no/such/hr"]),
                1,
            )

    def test_pcb_mode_mocked_kicad_cli_and_stdout(self):
        with tempfile.TemporaryDirectory() as tmp:
            src_dir = os.path.join(tmp, "fixture")
            gdir, ipc = _write_two_net_fixture(src_dir, use_gbrjob=True, cust_mode=0)
            plot_dir = os.path.join(tmp, "plotted")
            fake_pcb = os.path.join(tmp, "demo.kicad_pcb")
            with open(fake_pcb, "w", encoding="utf-8") as f:
                f.write('(kicad_pcb (gr_rect (start 0 0) (end 20 -20) (layer "Edge.Cuts")))\n')

            def fake_run(cmd, cwd=None, timeout_s=300.0):
                if "gerbers" in cmd:
                    out_d = cmd[cmd.index("--output") + 1]
                    os.makedirs(out_d, exist_ok=True)
                    for fn in ("f.gtl", "b.gbl", "prof.gm1", "board.gbrjob"):
                        shutil.copy2(os.path.join(gdir, fn), os.path.join(out_d, fn))
                    return mock.Mock(returncode=0, stdout="", stderr="")
                if "drill" in cmd:
                    out_d = cmd[cmd.index("--output") + 1]
                    for fn in ("board-PTH.drl", "board-NPTH.drl"):
                        shutil.copy2(os.path.join(gdir, fn), os.path.join(out_d, fn))
                    return mock.Mock(returncode=0, stdout="", stderr="")
                if "ipcd356" in cmd:
                    out_f = cmd[cmd.index("--output") + 1]
                    shutil.copy2(ipc, out_f)
                    return mock.Mock(returncode=0, stdout="", stderr="")
                return orig_run(cmd, cwd=cwd, timeout_s=timeout_s)

            orig_run = foc._run_cmd
            import io
            buf = io.StringIO()
            with mock.patch.object(foc, "_run_cmd", side_effect=fake_run), \
                 mock.patch.object(sys, "stdout", buf):
                rc = foc.main([
                    "--pcb", fake_pcb,
                    "--plot-dir", plot_dir,
                    "--hyperroute", self.hr,
                    "--kicad-cli", sys.executable,
                    "--second-checker", "none",
                ])
            self.assertEqual(rc, 0)
            rep = json.loads(buf.getvalue())
            self.assertTrue(rep["geometry_ok"])
            self.assertEqual(rep["inputs"]["mode"], "pcb")
            self.assertEqual(rep["inputs"]["board"], "demo.kicad_pcb")


class TestLiveKiCadDemoBoards(unittest.TestCase):
    def setUp(self):
        self.hr = _find_hyperroute_for_tests()
        self.kcli = shutil.which("kicad-cli")
        if not self.hr or not self.kcli:
            self.skipTest("hyperroute or kicad-cli not available")

    def _run_demo(self, board_path: str):
        if not os.path.isfile(board_path):
            self.skipTest(f"KiCad demo not installed: {board_path}")
        rep = foc.check_fabrication_outputs(
            board_path=board_path,
            hyperroute_bin=self.hr,
            kicad_cli=self.kcli,
            second_checker_mode="auto",
        )
        self.assertTrue(rep["geometry_ok"], json.dumps(rep, indent=2)[:2000])
        self.assertEqual(rep["opens"], [])
        self.assertEqual(rep["shorts"], [])
        self.assertEqual(rep["unmatched_test_points"], [])
        self.assertEqual(rep["missing_plated_drills"], [])
        self.assertGreater(rep["summary"]["ipc_pads"], 50)
        self.assertGreater(rep["summary"]["islands"], 10)
        self.assertIn("available", rep["second_checker"])

    def test_live_interf_u(self):
        self._run_demo("/usr/share/kicad/demos/interf_u/interf_u.kicad_pcb")

    def test_live_pic_programmer(self):
        self._run_demo("/usr/share/kicad/demos/pic_programmer/pic_programmer.kicad_pcb")


class TestDrcComparisonAndLedger(unittest.TestCase):
    def test_normalize_net_label_handles_gerber_ipcd356_and_drc_escapes(self):
        self.assertEqual(
            foc._normalize_net_label("/DDR3 16x1/SZQ"),
            foc._normalize_net_label("/DDR3?16X1/SZQ"),
        )
        self.assertEqual(
            foc._normalize_net_label("/{slash}PCRD"),
            foc._normalize_net_label("/{SLASH}PCRD"),
        )
        self.assertEqual(
            foc._normalize_net_label("Net-(U4-U0RXD{slash}PROG)"),
            foc._normalize_net_label("Net-(U4-U0RXD/PROG)"),
        )
        self.assertEqual(
            foc._normalize_net_label("SIG\\u002CA"),
            foc._normalize_net_label("SIG,A"),
        )
        self.assertNotEqual(
            foc._normalize_net_label("VCC"),
            foc._normalize_net_label("GND"),
        )

    def test_compare_with_kicad_drc_matches_and_classifies_disagreements(self):
        fab_report = {
            "opens": [
                {"net": "/DDR3?16X1/SA0", "reasons": ["disconnected_groups"]},
                {"net": "ONLY_FAB_OPEN", "reasons": ["disconnected_groups"]},
            ],
            "shorts": [
                {
                    "group_id": 1,
                    "nets": ["VREF", "VTARGET"],
                    "pads": [{"pad": "JP1-1", "is_via": False}, {"pad": "JP1-2", "is_via": False}],
                },
                {
                    "group_id": 2,
                    "nets": ["unconnected-(U8-VBAT-Pad15)", "unconnected-(U8-VBAT-Pad15)_1"],
                    "pads": [
                        {"pad": "U8-15", "is_via": False},
                        {"pad": "U8-15", "is_via": False},
                    ],
                },
                {
                    "group_id": 3,
                    "nets": ["+3V3", "/POWER/P3V3"],
                    "pads": [{"pad": "RP3-1", "is_via": False}, {"pad": "RP3-2", "is_via": False}],
                },
                {
                    "group_id": 4,
                    "nets": ["NET_X", "NET_Y"],
                    "pads": [{"pad": "R1-1", "is_via": False}, {"pad": "R2-1", "is_via": False}],
                },
            ],
        }
        drc_data = {
            "unconnected_items": [
                {"items": [{"description": "Pad 1 [/DDR3 16x1/SA0] of U1 on F.Cu"}]},
                {"items": [{"description": "Pad 2 [ONLY_KICAD_OPEN] of U2 on F.Cu"}]},
            ],
            "violations": [
                {
                    "type": "shorting_items",
                    "description": "Items shorting two nets (nets <no net> and VREF)",
                    "items": [
                        {"description": "Polygon [<no net>] of JP1 on B.Cu"},
                        {"description": "Pad 2 [VREF] of JP1 on B.Cu"},
                    ],
                },
                {
                    "type": "shorting_items",
                    "description": "Items shorting two nets (nets NET_P and NET_Q)",
                    "items": [
                        {"description": "Pad 1 [NET_P] of U3 on F.Cu"},
                        {"description": "Pad 2 [NET_Q] of U3 on F.Cu"},
                    ],
                },
                {
                    "type": "clearance",
                    "description": "Clearance violation ( clearance 0.2000 mm; actual 0.0000 mm)",
                    "items": [
                        {"description": "Pad 1 [/power/P3V3] of RP3 on B.Cu"},
                        {"description": "Polygon [<no net>] of RP3 on B.Cu"},
                    ],
                },
                {
                    "type": "clearance",
                    "description": "Clearance violation ( clearance 0.2000 mm; actual 0.0000 mm)",
                    "items": [
                        {"description": "Pad 2 [+3V3] of RP3 on B.Cu"},
                        {"description": "Polygon [<no net>] of RP3 on B.Cu"},
                    ],
                },
            ],
        }
        comp = foc.compare_with_kicad_drc(fab_report, drc_data)
        self.assertEqual(comp["open_matched"], 1)
        self.assertEqual(comp["short_matched"], 1)
        self.assertEqual(comp["matched"], 2)
        self.assertEqual(comp["uncompared"], [])
        self.assertEqual(comp["unattributed_disagreements"], 4)

        by_key = {(d["kind"], d["reason"], d["classification"]) for d in comp["disagreements"]}
        self.assertIn(("open", "fab_only", "unattributed"), by_key)
        self.assertIn(("open", "kicad_only", "unattributed"), by_key)
        self.assertIn(("short", "fab_only", "same_footprint_duplicate_pad_unconnected_net"), by_key)
        self.assertIn(("short", "fab_only", "footprint_copper_bridge_zero_gap_clearance"), by_key)
        self.assertIn(("short", "fab_only", "unattributed"), by_key)
        self.assertIn(("short", "kicad_only", "unattributed"), by_key)

    def test_cli_drc_json_integration_and_error_handling(self):
        hr = _find_hyperroute_for_tests()
        if not hr:
            self.skipTest("hyperroute binary not built")
        with tempfile.TemporaryDirectory(prefix="hr_fab_drc_cli_") as tmp:
            gdir, ipc = _write_two_net_fixture(tmp)
            drc_path = os.path.join(tmp, "drc.json")
            with open(drc_path, "w", encoding="utf-8") as f:
                json.dump({"unconnected_items": [], "violations": []}, f)
            out_json = os.path.join(tmp, "out.json")
            rc = foc.main([
                "--gerber-dir", gdir,
                "--ipcd356", ipc,
                "--hyperroute", hr,
                "--second-checker", "none",
                "--drc-json", drc_path,
                "--json", out_json,
            ])
            self.assertEqual(rc, 0)
            with open(out_json, encoding="utf-8") as f:
                rep = json.load(f)
            self.assertEqual(rep["drc_comparison"]["unattributed_disagreements"], 0)

            rc_bad = foc.main([
                "--gerber-dir", gdir,
                "--ipcd356", ipc,
                "--hyperroute", hr,
                "--second-checker", "none",
                "--drc-json", os.path.join(tmp, "missing.json"),
            ])
            self.assertEqual(rc_bad, 1)

    def test_committed_29_board_ledger_invariants(self):
        ledger_path = os.path.join(
            REPO_ROOT, "bench", "sweeps", "2026-12-20_item147-29boards", "results.json"
        )
        readme_path = os.path.join(
            REPO_ROOT, "bench", "sweeps", "2026-12-20_item147-29boards", "README.md"
        )
        self.assertTrue(os.path.isfile(ledger_path))
        self.assertTrue(os.path.isfile(readme_path))
        with open(ledger_path, encoding="utf-8") as f:
            raw = f.read()
        self.assertNotIn("/home/", raw)
        self.assertNotIn("C:\\Users\\", raw)
        data = json.loads(raw)
        self.assertEqual(data["plan_item"], 147)
        self.assertEqual(data["environment"]["slot"], "in use")
        self.assertFalse(data["environment"]["timing_claims"])
        self.assertEqual(data["environment"]["second_checker"], "unavailable")

        totals = data["totals"]
        self.assertEqual(totals["boards"], 29)
        self.assertEqual(totals["demos"], 8)
        self.assertEqual(totals["krt"], 21)
        self.assertEqual(totals["open_nets_matched"], totals["kicad_open_nets"])
        self.assertEqual(totals["open_nets_matched"], totals["fab_open_nets"])
        self.assertEqual(totals["unattributed_disagreements"], 0)
        self.assertEqual(totals["uncompared"], 0)
        self.assertEqual(totals["unmatched_test_points"], 0)
        self.assertEqual(totals["missing_plated_drills"], 0)
        self.assertEqual(len(data["boards"]), 29)

        for row in data["boards"]:
            comp = row["drc_comparison"]
            self.assertEqual(comp["unattributed_disagreements"], 0, row["board"])
            self.assertEqual(comp["open_matched"], comp["kicad_open_nets"], row["board"])
            self.assertEqual(comp["open_matched"], comp["fab_open_nets"], row["board"])
            self.assertEqual(row["unmatched_test_points"], 0, row["board"])
            self.assertEqual(row["missing_plated_drills"], 0, row["board"])
            self.assertEqual(row["second_checker"]["verdict"], "unavailable", row["board"])


if __name__ == "__main__":
    unittest.main()
