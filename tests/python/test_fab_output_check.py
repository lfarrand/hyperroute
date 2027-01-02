#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Unit and integration tests for Plan Item 147 (`tools/fab_output_check.py`)."""
from __future__ import annotations

import builtins
import importlib.util
import json
import os
import shutil
import stat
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
import netlist_check as nc  # noqa: E402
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
    sig_b_track: bool = True,
    sig_b_x2_label: str | None = "SIG_B",
    u1_2_spec: tuple[str, str, str] = ("SIG_B", "U1", "2"),
    u2_2_spec: tuple[str, str, str] = ("SIG_B", "U2", "2"),
    u2_2_record_type: str = "317",
    u2_2_plating: str = "P",
    u2_2_access: str = "A00",
    u2_2_drill_um: float = 800.0,
    u2_2_midpoint: bool = False,
    u2_2_is_npth_drill: bool = False,
    extra_ipc_lines: list[str] | None = None,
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
    f_lines.append(f"%TO.N,{sig_b_x2_label}*%" if sig_b_x2_label else "%TD.N*%")
    f_lines.extend([
        "D10*",
        "X5000000Y12000000D03*",
        "X15000000Y12000000D03*",
    ])
    if sig_b_track:
        f_lines.extend([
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
    b_lines.append(f"%TO.N,{sig_b_x2_label}*%" if sig_b_x2_label else "%TD.N*%")
    b_lines.extend([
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
    if not u2_2_is_npth_drill:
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
    ]
    if u2_2_is_npth_drill:
        npth_lines.append(f"X{(15000.0 + sx_all) / 1000.0:.3f}Y{(12000.0 + sy_all) / 1000.0:.3f}")
    npth_lines.append("M30")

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
    u1_2_net, u1_2_ref, u1_2_pin = u1_2_spec
    u2_2_net, u2_2_ref, u2_2_pin = u2_2_spec
    ipc_lines = [
        "P  JOB   two_net_fixture",
        f"P  UNITS CUST {cust_mode}",
        "P  NNAMEM0000 SIG_A",
        _fmt_ipc_record("317", "M0000", "U1", "1", 5000.0, 5000.0, access="A00", step_um=step),
        _fmt_ipc_record("317", "M0000", "VIA", "", 10000.0, 5000.0, access="A00", midpoint=True, step_um=step),
        _fmt_ipc_record("327", "M0000", "C1", "1", 12500.0, 5000.0, access="A02", drill_um=0.0, plating=" ", step_um=step),
        _fmt_ipc_record("317", "M0000", "U2", "1", 15000.0, 5000.0, access="A00", step_um=step),
        _fmt_ipc_record(
            "317", u1_2_net, u1_2_ref, u1_2_pin, 5000.0, 12000.0,
            access="A00", midpoint=(not u1_2_pin), step_um=step,
        ),
        _fmt_ipc_record(
            u2_2_record_type, u2_2_net, u2_2_ref, u2_2_pin, 15000.0, 12000.0,
            access=u2_2_access, drill_um=u2_2_drill_um, plating=u2_2_plating,
            midpoint=(u2_2_midpoint or not u2_2_pin), step_um=step,
        ),
        _fmt_ipc_record("367", "N/C", "H1", "", 2000.0, 2000.0, access="A00", drill_um=1000.0, plating="U", midpoint=True, step_um=step),
    ]
    if extra_ipc_lines:
        ipc_lines.extend(extra_ipc_lines)
    ipc_lines.append("999")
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

    def test_second_checker_disabled_or_missing(self):
        with tempfile.TemporaryDirectory() as tmp, mock.patch("shutil.which", return_value=None):
            for mode in ("none", "auto", "klayout"):
                result = foc.run_second_checker(tmp, mode=mode)
                self.assertFalse(result["available"])
                self.assertEqual(result["verdict"], "not_run")
            self.assertEqual(foc.run_second_checker(tmp)["checked_binaries"], ["klayout", "pcb-rnd"])

    @unittest.skipIf(os.name == "nt", "Uses a POSIX executable")
    def test_version_only_binary_cannot_pass_a_clean_package(self):
        with tempfile.TemporaryDirectory() as tmp:
            gdir, ipc = _write_two_net_fixture(tmp)
            binary = os.path.join(tmp, "version-only")
            with open(binary, "w", encoding="utf-8") as f:
                f.write("#!/bin/sh\necho 'KLayout 0.29.0'\nexit 0\n")
            os.chmod(binary, os.stat(binary).st_mode | stat.S_IEXEC)
            result = foc.run_second_checker(gdir, klayout_bin=binary, ipcd356_path=ipc)
            self.assertEqual(result["returncode"], 0)
            self.assertEqual(result["verdict"], "unverified")
            self.assertEqual(foc.run_second_checker(gdir, klayout_bin=binary)["verdict"], "not_run")
            pcb = foc.run_second_checker(gdir, mode="pcb-rnd", pcbrnd_bin=binary, ipcd356_path=ipc)
            self.assertTrue(pcb["available"])
            self.assertEqual(pcb["verdict"], "not_run")

    def test_second_checker_rejects_incomplete_results(self):
        with tempfile.TemporaryDirectory() as tmp:
            gdir, ipc = _write_two_net_fixture(tmp)

            def incomplete(cmd):
                self.assertIn("-r", cmd)
                with open(os.path.join(os.path.dirname(cmd[-1]), "result.json"), "w") as f:
                    f.write("{}")
                return mock.Mock(returncode=0)

            for effect in (incomplete, OSError("cannot start KLayout")):
                with mock.patch.object(foc, "_run_cmd", side_effect=effect):
                    result = foc.run_second_checker(gdir, klayout_bin=__file__, ipcd356_path=ipc)
                    self.assertEqual(result["verdict"], "unverified")

    def test_klayout_reads_package_copper_and_ipc_points(self):
        try:
            kdb = nc.load_klayout()
        except nc.CheckError as exc:
            self.skipTest(str(exc))
        for short in (False, True):
            with tempfile.TemporaryDirectory() as tmp, tempfile.TemporaryDirectory() as work:
                gdir, ipc = _write_two_net_fixture(tmp, short_bridge=short, use_gbrjob=short)
                before = sorted(os.listdir(gdir))
                row = nc.check_ipc_package(kdb, gdir, ipc, work)
                self.assertEqual(sorted(os.listdir(gdir)), before)
                self.assertEqual(row["test_points"], 6)
                self.assertEqual(row["extracted_nets"], 1 if short else 2)
                self.assertEqual(row["no_copper"], [])
                self.assertEqual(row["opens"], [])
                self.assertEqual([s["nets"] for s in row["shorts"]], [["SIG_A", "SIG_B"]] if short else [])
        with tempfile.TemporaryDirectory() as tmp, tempfile.TemporaryDirectory() as work:
            gdir, ipc = _write_two_net_fixture(tmp, u2_2_spec=("N/C", "U2", "2"),
                                               disconnect_sig_a_same_label=True)
            row = nc.check_ipc_package(kdb, gdir, ipc, work)
            self.assertEqual([o["net"] for o in row["opens"]], ["SIG_A"])
            self.assertEqual(row["shorts"][0]["nets"], ["N/C U2-2", "SIG_B"])
            gdir, ipc = _write_two_net_fixture(tmp, u2_2_access="A03")
            with self.assertRaisesRegex(nc.CheckError, "invalid layer"):
                nc.check_ipc_package(kdb, gdir, ipc, work)
            with open(ipc, "w", encoding="utf-8") as f:
                f.write("P  UNITS CUST 1\n999\n")
            with self.assertRaisesRegex(nc.CheckError, "named IPC"):
                nc.check_ipc_package(kdb, gdir, ipc, work)


class TestGerbonaraAreaCheckGuard(unittest.TestCase):
    """Item 1094: require compared copper layers and distinct non-pass verdicts."""

    def _fake_gerbonara(self, area_by_name: dict[str, Any], *, version: str = "1.6.test"):
        def _open(path: str):
            name = os.path.basename(path)
            value = area_by_name[name]
            if isinstance(value, Exception):
                raise value
            if isinstance(value, (int, float)):
                return types.SimpleNamespace(copper_area_mm2=lambda v=value: v)
            return value

        return types.SimpleNamespace(
            __version__=version,
            GerberFile=types.SimpleNamespace(open=_open),
        )

    def _write_files(self, directory: str, names: tuple[str, ...]) -> None:
        for name in names:
            with open(os.path.join(directory, name), "w", encoding="utf-8") as f:
                f.write("M02*\n")

    def test_empty_and_profile_only_inputs_refuse_pass(self):
        fake_mod = self._fake_gerbonara({})
        with tempfile.TemporaryDirectory() as tmp:
            self._write_files(tmp, ("prof.gm1",))
            cases = (
                ("empty", {"layers": [], "islands": []}),
                (
                    "profile_only",
                    {
                        "layers": [{"name": "Edge.Cuts", "path": "prof.gm1", "role": "profile"}],
                        "islands": [],
                    },
                ),
            )
            for label, state in cases:
                with self.subTest(case=label):
                    with mock.patch("importlib.util.find_spec", return_value=object()), \
                         mock.patch("importlib.import_module", return_value=fake_mod):
                        res = foc.run_gerbonara_area_check(tmp, state)
                    self.assertTrue(res["available"])
                    self.assertEqual(res["verdict"], "unverified", res)
                    self.assertEqual(res["compared_layers"], 0)
                    self.assertEqual(res["layers"], [])
                    self.assertIn("No copper layers", res["reason"])

    def test_missing_module_and_missing_klayout_dependency_are_unavailable(self):
        with tempfile.TemporaryDirectory() as tmp:
            self._write_files(tmp, ("f.gtl",))
            state = {
                "layers": [{"name": "F.Cu", "path": "f.gtl", "role": "copper", "copper_index": 0}],
                "islands": [{"layer_index": 0, "area_um2": 10_000_000.0}],
            }
            with mock.patch("importlib.util.find_spec", return_value=None):
                res = foc.run_gerbonara_area_check(tmp, state)
            self.assertFalse(res["available"])
            self.assertEqual(res["verdict"], "unavailable")
            self.assertEqual(res["compared_layers"], 0)
            self.assertEqual(res["layers"], [])
            self.assertIn("gerbonara", res["reason"])

            # Gerbonara 1.6 to_primitives path without klayout Python package.
            prim_obj = types.SimpleNamespace(to_primitives=lambda _u: [])
            fake_mod = self._fake_gerbonara({"f.gtl": types.SimpleNamespace(objects=[prim_obj])})
            real_import = __import__

            def _missing_klayout(name, *args, **kwargs):
                if name == "klayout" or name.startswith("klayout."):
                    raise ModuleNotFoundError("No module named 'klayout'", name="klayout")
                if name == "gerbonara":
                    return types.SimpleNamespace(MM="mm")
                return real_import(name, *args, **kwargs)

            with mock.patch("importlib.util.find_spec", return_value=object()), \
                 mock.patch.object(builtins, "__import__", side_effect=_missing_klayout), \
                 mock.patch("importlib.import_module", return_value=fake_mod):
                res_no_kl = foc.run_gerbonara_area_check(tmp, state)
            self.assertFalse(res_no_kl["available"])
            self.assertEqual(res_no_kl["verdict"], "unavailable")
            self.assertEqual(res_no_kl["compared_layers"], 0)
            self.assertEqual(res_no_kl["layers"][0]["verdict"], "unavailable")
            self.assertIn("klayout", res_no_kl["reason"])

    def test_missing_copper_plot_unreadable_plot_and_invalid_area_are_errors(self):
        with tempfile.TemporaryDirectory() as tmp:
            self._write_files(tmp, ("f.gtl", "bad.gbl"))
            fake_mod = self._fake_gerbonara({
                "f.gtl": 10.0,
                "bad.gbl": RuntimeError("corrupt gerber"),
            })
            # 1. Missing copper plot on disk alongside a valid copper layer.
            state_missing = {
                "layers": [
                    {"name": "F.Cu", "path": "f.gtl", "role": "copper", "copper_index": 0},
                    {"name": "B.Cu", "path": "missing.gbl", "role": "copper", "copper_index": 1},
                ],
                "islands": [
                    {"layer_index": 0, "area_um2": 10_000_000.0},
                    {"layer_index": 1, "area_um2": 8_000_000.0},
                ],
            }
            with mock.patch("importlib.util.find_spec", return_value=object()), \
                 mock.patch("importlib.import_module", return_value=fake_mod):
                res_missing = foc.run_gerbonara_area_check(tmp, state_missing)
            self.assertTrue(res_missing["available"])
            self.assertEqual(res_missing["verdict"], "error")
            self.assertEqual(res_missing["compared_layers"], 1)
            self.assertEqual([r["verdict"] for r in res_missing["layers"]], ["pass", "error"])
            self.assertIn("B.Cu", res_missing["reason"])

            # 2. Unreadable copper plot raises on GerberFile.open.
            state_corrupt = {
                "layers": [{"name": "B.Cu", "path": "bad.gbl", "role": "copper", "copper_index": 1}],
                "islands": [{"layer_index": 1, "area_um2": 8_000_000.0}],
            }
            with mock.patch("importlib.util.find_spec", return_value=object()), \
                 mock.patch("importlib.import_module", return_value=fake_mod):
                res_corrupt = foc.run_gerbonara_area_check(tmp, state_corrupt)
            self.assertEqual(res_corrupt["verdict"], "error")
            self.assertEqual(res_corrupt["compared_layers"], 0)
            self.assertEqual(res_corrupt["layers"][0]["verdict"], "error")

            # 3. Non-finite / negative area value is reported as an error, not a mismatch.
            fake_nan = self._fake_gerbonara({"f.gtl": float("nan")})
            state_nan = {
                "layers": [{"name": "F.Cu", "path": "f.gtl", "role": "copper", "copper_index": 0}],
                "islands": [{"layer_index": 0, "area_um2": 10_000_000.0}],
            }
            with mock.patch("importlib.util.find_spec", return_value=object()), \
                 mock.patch("importlib.import_module", return_value=fake_nan):
                res_nan = foc.run_gerbonara_area_check(tmp, state_nan)
            self.assertEqual(res_nan["verdict"], "error")
            self.assertEqual(res_nan["compared_layers"], 0)
            self.assertEqual(res_nan["layers"][0]["verdict"], "error")

    def test_unsupported_area_reader_is_distinct_from_error_and_unavailable(self):
        with tempfile.TemporaryDirectory() as tmp:
            self._write_files(tmp, ("f.gtl",))
            fake_mod = self._fake_gerbonara({"f.gtl": object()})
            state = {
                "layers": [{"name": "F.Cu", "path": "f.gtl", "role": "copper", "copper_index": 0}],
                "islands": [{"layer_index": 0, "area_um2": 10_000_000.0}],
            }
            with mock.patch("importlib.util.find_spec", return_value=object()), \
                 mock.patch("importlib.import_module", return_value=fake_mod):
                res = foc.run_gerbonara_area_check(tmp, state)
            self.assertTrue(res["available"])
            self.assertEqual(res["verdict"], "unsupported")
            self.assertEqual(res["compared_layers"], 0)
            self.assertEqual(res["layers"][0]["verdict"], "unsupported")
            self.assertIn("F.Cu", res["reason"])

    def test_two_copper_layers_exclude_profile_and_pinpoint_mismatch(self):
        with tempfile.TemporaryDirectory() as tmp:
            self._write_files(tmp, ("f.gtl", "b.gbl", "prof.gm1"))
            state = {
                "job": {"copper_layer_count": 2, "copper_layer_names": ["F.Cu", "B.Cu"]},
                "layers": [
                    {"name": "F.Cu", "path": "f.gtl", "role": "copper", "copper_index": 0},
                    {"name": "B.Cu", "path": "b.gbl", "role": "copper", "copper_index": 1},
                    {"name": "Edge.Cuts", "path": "prof.gm1", "role": "profile"},
                ],
                "islands": [
                    {"layer_index": 0, "area_um2": 10_000_000.0},
                    {"layer_index": 1, "area_um2": 8_000_000.0},
                ],
            }
            # Matching copper layers; profile layer must be excluded from layers & count.
            fake_match = self._fake_gerbonara({"f.gtl": 10.02, "b.gbl": 7.99})
            with mock.patch("importlib.util.find_spec", return_value=object()), \
                 mock.patch("importlib.import_module", return_value=fake_match):
                res_ok = foc.run_gerbonara_area_check(tmp, state)
            self.assertEqual(res_ok["verdict"], "pass")
            self.assertEqual(res_ok["compared_layers"], 2)
            self.assertEqual([r["layer"] for r in res_ok["layers"]], ["F.Cu", "B.Cu"])
            self.assertEqual([r["verdict"] for r in res_ok["layers"]], ["pass", "pass"])
            self.assertNotIn("reason", res_ok)

            # Change B.Cu beyond BOTH abs_tol_mm2 (0.05) and rel_tol (0.02): delta=0.5, rel=0.0588.
            fake_mismatch = self._fake_gerbonara({"f.gtl": 10.02, "b.gbl": 8.50})
            with mock.patch("importlib.util.find_spec", return_value=object()), \
                 mock.patch("importlib.import_module", return_value=fake_mismatch):
                res_bad = foc.run_gerbonara_area_check(tmp, state)
            self.assertEqual(res_bad["verdict"], "mismatch")
            self.assertEqual(res_bad["compared_layers"], 2)
            by_layer = {r["layer"]: r for r in res_bad["layers"]}
            self.assertEqual(set(by_layer.keys()), {"F.Cu", "B.Cu"})
            self.assertEqual(by_layer["F.Cu"]["verdict"], "pass")
            self.assertEqual(by_layer["B.Cu"]["verdict"], "mismatch")
            self.assertAlmostEqual(by_layer["B.Cu"]["delta_mm2"], 0.5, places=6)
            self.assertGreater(by_layer["B.Cu"]["relative_delta"], 0.02)
            self.assertIn("B.Cu", res_bad["reason"])

    def test_missing_expected_copper_layers_and_empty_gerber_layer(self):
        with tempfile.TemporaryDirectory() as tmp:
            self._write_files(tmp, ("f.gtl",))
            fake_ok = self._fake_gerbonara({"f.gtl": 10.0})

            # Job expects 2 copper layers, physical_state["layers"] only supplies F.Cu.
            state_short = {
                "job": {"copper_layer_count": 2, "copper_layer_names": ["F.Cu", "B.Cu"]},
                "layers": [{"name": "F.Cu", "path": "f.gtl", "role": "copper", "copper_index": 0}],
                "islands": [{"layer_index": 0, "area_um2": 10_000_000.0}],
            }
            with mock.patch("importlib.util.find_spec", return_value=object()), \
                 mock.patch("importlib.import_module", return_value=fake_ok):
                res = foc.run_gerbonara_area_check(tmp, state_short)
            self.assertEqual(res["verdict"], "unverified")
            self.assertEqual(res["compared_layers"], 1)
            self.assertEqual(res["missing_copper_layers"], ["B.Cu"])
            self.assertIn("B.Cu", res["reason"])

            # Job expects 2 copper layers, physical_state["layers"] is empty.
            state_none = {
                "job": {"copper_layer_count": 2, "copper_layer_names": ["F.Cu", "B.Cu"]},
                "layers": [],
                "islands": [],
            }
            with mock.patch("importlib.util.find_spec", return_value=object()), \
                 mock.patch("importlib.import_module", return_value=fake_ok):
                res_none = foc.run_gerbonara_area_check(tmp, state_none)
            self.assertEqual(res_none["verdict"], "unverified")
            self.assertEqual(res_none["compared_layers"], 0)
            self.assertEqual(res_none["missing_copper_layers"], ["F.Cu", "B.Cu"])

            # Islands contain layer_index 1 without a matching copper layer entry, while F.Cu mismatches.
            fake_bad = self._fake_gerbonara({"f.gtl": 12.0})
            state_island_missing = {
                "layers": [{"name": "F.Cu", "path": "f.gtl", "role": "copper", "copper_index": 0}],
                "islands": [
                    {"layer_index": 0, "area_um2": 10_000_000.0},
                    {"layer_index": 1, "area_um2": 2_000_000.0},
                ],
            }
            with mock.patch("importlib.util.find_spec", return_value=object()), \
                 mock.patch("importlib.import_module", return_value=fake_bad):
                res_both = foc.run_gerbonara_area_check(tmp, state_island_missing)
            self.assertEqual(res_both["verdict"], "mismatch")
            self.assertEqual(res_both["compared_layers"], 1)
            self.assertEqual(res_both["missing_copper_layers"], ["L2"])
            self.assertIn("F.Cu", res_both["reason"])
            self.assertIn("L2", res_both["reason"])

            # Real-style empty GerberFile (objects=[], bounds=None) yields 0.0 mm^2 and passes.
            fake_empty_layer = self._fake_gerbonara({"f.gtl": types.SimpleNamespace(objects=[], bounds=None)})
            state_zero = {
                "layers": [{"name": "F.Cu", "path": "f.gtl", "role": "copper", "copper_index": 0}],
                "islands": [],
            }
            with mock.patch("importlib.util.find_spec", return_value=object()), \
                 mock.patch("importlib.import_module", return_value=fake_empty_layer):
                res_zero = foc.run_gerbonara_area_check(tmp, state_zero)
            self.assertEqual(res_zero["verdict"], "pass")
            self.assertEqual(res_zero["compared_layers"], 1)
            self.assertEqual(res_zero["layers"][0]["gerbonara_area_mm2"], 0.0)

    def test_gerbonara_non_pass_preserves_independent_netlist_verdict_unit(self):
        with tempfile.TemporaryDirectory() as tmp:
            gdir, ipc = _write_two_net_fixture(tmp)
            # Minimal physical state where U1-1/VIA/C1-1/U2-1 share group 0 and U1-2/U2-2 share group 1,
            # while layers has only a profile layer so Gerbonara returns unverified with 0 compared layers.
            fake_physical = {
                "job": {"source_name": "fixture", "copper_layer_count": 2, "copper_layer_names": ["F.Cu", "B.Cu"]},
                "registration": {"file_registration_ok": True, "drill_registration_ok": True, "issues": []},
                "layers": [
                    {
                        "name": "Edge.Cuts",
                        "path": "prof.gm1",
                        "role": "profile",
                        "copper_index": -1,
                        "bbox_um": [0.0, 0.0, 20000.0, 20000.0],
                        "draws": [
                            {"kind": "line", "start_um": [0.0, 0.0], "end_um": [20000.0, 0.0]},
                            {"kind": "line", "start_um": [20000.0, 0.0], "end_um": [20000.0, 20000.0]},
                            {"kind": "line", "start_um": [20000.0, 20000.0], "end_um": [0.0, 20000.0]},
                            {"kind": "line", "start_um": [0.0, 20000.0], "end_um": [0.0, 0.0]},
                        ],
                    },
                ],
                "islands": [
                    {
                        "id": 0, "group_id": 0, "layer_index": 0, "layer_name": "F.Cu",
                        "area_um2": 10_000_000.0,
                        "bbox_um": [4000.0, 4000.0, 16000.0, 6000.0],
                        "outer_um": [[4000.0, 4000.0], [16000.0, 4000.0], [16000.0, 6000.0], [4000.0, 6000.0]],
                        "holes_um": [],
                    },
                    {
                        "id": 1, "group_id": 0, "layer_index": 1, "layer_name": "B.Cu",
                        "area_um2": 10_000_000.0,
                        "bbox_um": [4000.0, 4000.0, 16000.0, 6000.0],
                        "outer_um": [[4000.0, 4000.0], [16000.0, 4000.0], [16000.0, 6000.0], [4000.0, 6000.0]],
                        "holes_um": [],
                    },
                    {
                        "id": 2, "group_id": 1, "layer_index": 0, "layer_name": "F.Cu",
                        "area_um2": 10_000_000.0,
                        "bbox_um": [4000.0, 11000.0, 16000.0, 13000.0],
                        "outer_um": [[4000.0, 11000.0], [16000.0, 11000.0], [16000.0, 13000.0], [4000.0, 13000.0]],
                        "holes_um": [],
                    },
                ],
                "groups": [
                    {"id": 0, "island_ids": [0, 1], "layer_indices": [0, 1], "bbox_um": [4000.0, 4000.0, 16000.0, 6000.0]},
                    {"id": 1, "island_ids": [2], "layer_indices": [0], "bbox_um": [4000.0, 11000.0, 16000.0, 13000.0]},
                ],
                "holes": [
                    {"index": 0, "plating": "plated", "diameter_um": 800.0, "start_um": [5000.0, 5000.0], "span_from": 0, "span_to": 1, "touched_island_ids": [0, 1]},
                    {"index": 1, "plating": "plated", "diameter_um": 800.0, "start_um": [10000.0, 5000.0], "span_from": 0, "span_to": 1, "touched_island_ids": [0, 1]},
                    {"index": 2, "plating": "plated", "diameter_um": 800.0, "start_um": [15000.0, 5000.0], "span_from": 0, "span_to": 1, "touched_island_ids": [0, 1]},
                    {"index": 3, "plating": "plated", "diameter_um": 800.0, "start_um": [5000.0, 12000.0], "span_from": 0, "span_to": 1, "touched_island_ids": [2]},
                    {"index": 4, "plating": "plated", "diameter_um": 800.0, "start_um": [15000.0, 12000.0], "span_from": 0, "span_to": 1, "touched_island_ids": [2]},
                ],
            }
            fake_mod = self._fake_gerbonara({})
            with mock.patch.object(foc, "find_hyperroute", return_value="/fake/hyperroute"), \
                 mock.patch.object(foc, "reconstruct_physical_islands", return_value=fake_physical), \
                 mock.patch("fab_outline.check", return_value=[]), \
                 mock.patch("importlib.util.find_spec", return_value=object()), \
                 mock.patch("importlib.import_module", return_value=fake_mod):
                rep = foc.check_fabrication_outputs(
                    gerber_dir=gdir,
                    ipcd356_path=ipc,
                    hyperroute_bin="/fake/hyperroute",
                    second_checker_mode="none",
                )
            self.assertTrue(rep["geometry_ok"], rep)
            self.assertEqual(rep["geometry_verdict"], "pass")
            self.assertEqual(rep["opens"], [])
            self.assertEqual(rep["shorts"], [])
            self.assertEqual(rep["second_checker"]["verdict"], "not_run")
            self.assertEqual(rep["gerbonara_check"]["verdict"], "unverified")
            self.assertEqual(rep["gerbonara_check"]["compared_layers"], 0)

    def test_real_gerbonara_two_copper_layers_and_profile_exclusion(self):
        if not all(importlib.util.find_spec(name) for name in ("gerbonara", "klayout")):
            self.skipTest("Gerbonara and the KLayout Python module are required")
        with tempfile.TemporaryDirectory() as tmp:
            # F.Cu: two overlapping 2x2 mm squares minus 1x1 mm clear -> 5.0 mm^2.
            with open(os.path.join(tmp, "f.gtl"), "w", encoding="utf-8") as f:
                f.write(
                    "%FSLAX46Y46*%\n%MOMM*%\n%ADD10R,2X2*%\n%ADD11R,1X1*%\n"
                    "%LPD*%\nD10*\nX2000000Y2000000D03*\nX3000000Y2000000D03*\n"
                    "%LPC*%\nD11*\nX2500000Y2000000D03*\nM02*\n"
                )
            # B.Cu: one 3x2 mm rectangle -> 6.0 mm^2.
            with open(os.path.join(tmp, "b.gbl"), "w", encoding="utf-8") as f:
                f.write(
                    "%FSLAX46Y46*%\n%MOMM*%\n%ADD10R,3X2*%\n"
                    "%LPD*%\nD10*\nX2000000Y2000000D03*\nM02*\n"
                )
            with open(os.path.join(tmp, "prof.gm1"), "w", encoding="utf-8") as f:
                f.write(
                    "%FSLAX46Y46*%\n%MOMM*%\n%ADD10C,0.1*%\nD10*\nG01*\n"
                    "X0Y0D02*\nX10000000Y0D01*\nX10000000Y10000000D01*\nX0Y10000000D01*\nX0Y0D01*\nM02*\n"
                )
            state_ok = {
                "job": {"copper_layer_count": 2, "copper_layer_names": ["F.Cu", "B.Cu"]},
                "layers": [
                    {"name": "F.Cu", "path": "f.gtl", "role": "copper", "copper_index": 0},
                    {"name": "B.Cu", "path": "b.gbl", "role": "copper", "copper_index": 1},
                    {"name": "Edge.Cuts", "path": "prof.gm1", "role": "profile"},
                ],
                "islands": [
                    {"layer_index": 0, "area_um2": 5_000_000.0},
                    {"layer_index": 1, "area_um2": 6_000_000.0},
                ],
            }
            area_ok = foc.run_gerbonara_area_check(tmp, state_ok)
            self.assertEqual(area_ok["verdict"], "pass", area_ok)
            self.assertEqual(area_ok["compared_layers"], 2)
            self.assertEqual([r["layer"] for r in area_ok["layers"]], ["F.Cu", "B.Cu"])
            self.assertAlmostEqual(area_ok["layers"][0]["gerbonara_area_mm2"], 5.0)
            self.assertAlmostEqual(area_ok["layers"][1]["gerbonara_area_mm2"], 6.0)

            # Mutate B.Cu HyperRoute island area beyond both abs (0.05) and rel (0.02) tolerances.
            state_bad = {
                **state_ok,
                "islands": [
                    {"layer_index": 0, "area_um2": 5_000_000.0},
                    {"layer_index": 1, "area_um2": 6_500_000.0},
                ],
            }
            area_bad = foc.run_gerbonara_area_check(tmp, state_bad)
            self.assertEqual(area_bad["verdict"], "mismatch", area_bad)
            self.assertEqual(area_bad["compared_layers"], 2)
            by_layer = {r["layer"]: r for r in area_bad["layers"]}
            self.assertEqual(by_layer["F.Cu"]["verdict"], "pass")
            self.assertEqual(by_layer["B.Cu"]["verdict"], "mismatch")
            self.assertAlmostEqual(by_layer["B.Cu"]["delta_mm2"], 0.5, places=6)


class TestFabOutputFiveFaults(unittest.TestCase):
    def setUp(self):
        self.hr = _find_hyperroute_for_tests()
        if not self.hr:
            self.skipTest("hyperroute binary not built")

    def test_gerbonara_area_counts_overlaps_once_and_respects_clear_polarity(self):
        if not all(importlib.util.find_spec(name) for name in ("gerbonara", "klayout")):
            self.skipTest("Gerbonara and the KLayout Python module are required")
        with tempfile.TemporaryDirectory() as tmp:
            with open(os.path.join(tmp, "top.gbr"), "w", encoding="utf-8") as f:
                # Two overlapping 2 mm squares cover 6 mm². Remove a 1 mm square.
                f.write("%FSLAX46Y46*%\n%MOMM*%\n%ADD10R,2X2*%\n%ADD11R,1X1*%\n"
                        "%LPD*%\nD10*\nX2000000Y2000000D03*\nX3000000Y2000000D03*\n"
                        "%LPC*%\nD11*\nX2500000Y2000000D03*\nM02*\n")
            state = {"layers": [{"path": "top.gbr", "role": "copper", "copper_index": 0}],
                     "islands": [{"layer_index": 0, "area_um2": 5_000_000}]}
            area = foc.run_gerbonara_area_check(tmp, state)
            self.assertEqual(area["verdict"], "pass", area)
            self.assertEqual(area["compared_layers"], 1)
            self.assertAlmostEqual(area["layers"][0]["gerbonara_area_mm2"], 5.0)

    def test_gerbonara_non_pass_preserves_independent_netlist_verdict(self):
        with tempfile.TemporaryDirectory() as tmp:
            gdir, ipc = _write_two_net_fixture(tmp)
            fake_non_pass = {
                "available": True,
                "tool": "gerbonara",
                "version": "1.6.test",
                "verdict": "unverified",
                "compared_layers": 0,
                "layers": [],
                "reason": "No copper layers were compared.",
            }
            with mock.patch.object(foc, "run_gerbonara_area_check", return_value=fake_non_pass):
                rep = foc.check_fabrication_outputs(
                    gerber_dir=gdir,
                    ipcd356_path=ipc,
                    hyperroute_bin=self.hr,
                    second_checker_mode="none",
                )
            self.assertTrue(rep["geometry_ok"], rep)
            self.assertEqual(rep["geometry_verdict"], "pass")
            self.assertEqual(rep["opens"], [])
            self.assertEqual(rep["shorts"], [])
            self.assertEqual(rep["second_checker"]["verdict"], "not_run")
            self.assertEqual(rep["gerbonara_check"]["verdict"], "unverified")
            self.assertEqual(rep["gerbonara_check"]["compared_layers"], 0)

    @unittest.skipUnless(shutil.which("klayout"), "KLayout executable not installed")
    def test_second_checker_on_clean_and_shorted_gerbers(self):
        for short in (False, True):
            with tempfile.TemporaryDirectory() as tmp:
                gdir, ipc = _write_two_net_fixture(tmp, short_bridge=short, use_gbrjob=short)
                report = foc.check_fabrication_outputs(
                    gerber_dir=gdir, ipcd356_path=ipc, hyperroute_bin=self.hr, second_checker_mode="klayout")
                second = report["second_checker"]
                self.assertEqual(second["verdict"], "fail" if short else "pass", second)
                row = second["comparison"]
                self.assertEqual(row["extracted_nets"], 1 if short else 2)
                self.assertEqual([s["nets"] for s in row["shorts"]], [["SIG_A", "SIG_B"]] if short else [])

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
                if profile == "jlcpcb_8l_hdi":
                    bpath = os.path.join(gdir, "b.gbl")
                    with open(bpath, encoding="utf-8") as bf:
                        btxt = bf.read().replace("%TF.FileFunction,Copper,L2,Bot*%", "%TF.FileFunction,Copper,L8,Bot*%")
                    with open(bpath, "w", encoding="utf-8", newline="\n") as bf:
                        bf.write(btxt)
                    for dname, old_hdr, new_hdr in (
                        ("board-PTH.drl", "Plated,1,2,PTH", "Plated,1,8,PTH"),
                        ("board-NPTH.drl", "NonPlated,1,2,NPTH", "NonPlated,1,8,NPTH"),
                    ):
                        dpath = os.path.join(gdir, dname)
                        with open(dpath, encoding="utf-8") as df:
                            dtxt = df.read().replace(old_hdr, new_hdr)
                        with open(dpath, "w", encoding="utf-8", newline="\n") as df:
                            df.write(dtxt)
                    inner_files = []
                    for idx in range(2, 8):
                        fname = f"in{idx - 1}.g{idx - 1}"
                        ipath = os.path.join(gdir, fname)
                        with open(ipath, "w", encoding="utf-8", newline="\n") as inf:
                            inf.write(
                                "%FSLAX46Y46*%\n%MOMM*%\n%TF.SameCoordinates,FIX147*%\n"
                                f"%TF.FileFunction,Copper,L{idx},Inr*%\nM02*\n"
                            )
                        inner_files.append({"path": fname, "role": "copper", "layer": f"In{idx - 1}.Cu", "copper_index": idx - 1})
                    mpath = os.path.join(gdir, "manifest.json")
                    with open(mpath, encoding="utf-8") as mf:
                        man = json.load(mf)
                    man["copper_layers"] = ["F.Cu", "In1.Cu", "In2.Cu", "In3.Cu", "In4.Cu", "In5.Cu", "In6.Cu", "B.Cu"]
                    new_files = []
                    for entry in man["files"]:
                        if entry["path"] == "f.gtl":
                            new_files.append(entry)
                            new_files.extend(inner_files)
                        elif entry["path"] == "b.gbl":
                            e = dict(entry)
                            e["copper_index"] = 7
                            new_files.append(e)
                        elif entry.get("role") == "drill":
                            e = dict(entry)
                            e["span"] = [0, 7]
                            new_files.append(e)
                        else:
                            new_files.append(entry)
                    man["files"] = new_files
                    with open(mpath, "w", encoding="utf-8", newline="\n") as mf:
                        json.dump(man, mf, indent=2)
                    with open(ipc, encoding="utf-8") as ipcf:
                        ipctxt = ipcf.read().replace("A02", "A08")
                    with open(ipc, "w", encoding="utf-8", newline="\n") as ipcf:
                        ipcf.write(ipctxt)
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

    def test_bent_rotated_track_and_narrow_branch_package_verdicts(self):
        # Bent track rotated 33 deg joining SIG_B pads at 89, 90, and 93 um (limit 90 um).
        for width_mm, expected_rc in ((0.089, 2), (0.090, 0), (0.093, 0)):
            with self.subTest(kind="bent_bridge", width_mm=width_mm), tempfile.TemporaryDirectory() as tmp:
                gdir, ipc = _write_two_net_fixture(tmp, sig_b_track=False)
                fpath = os.path.join(gdir, "f.gtl")
                with open(fpath, encoding="utf-8") as f:
                    text = f.read()
                bend = (
                    f"%TO.N,SIG_B*%\n%ADD21C,{width_mm:.6f}*%\nD21*\nG01*\n"
                    "X5000000Y12000000D02*\nX10800000Y15766000D01*\nX15000000Y12000000D01*\nM02*\n"
                )
                with open(fpath, "w", encoding="utf-8", newline="\n") as f:
                    f.write(text.replace("M02*\n", bend))
                out = os.path.join(tmp, "report.json")
                rc = foc.main([
                    "--gerber-dir", gdir,
                    "--ipcd356", ipc,
                    "--hyperroute", self.hr,
                    "--second-checker", "none",
                    "--json", out,
                ])
                self.assertEqual(rc, expected_rc)
                with open(out, encoding="utf-8") as f:
                    rep = json.load(f)
                self.assertEqual(rep["geometry_ok"], expected_rc == 0, rep)
                if expected_rc == 0:
                    self.assertEqual(rep["fragile_sliver_connections"], [])
                    self.assertEqual(rep["eroded_opens"], [])
                else:
                    self.assertGreaterEqual(len(rep["fragile_sliver_connections"]), 1)
                    self.assertTrue(
                        all(s["code"] == "fragile_sliver_connection" for s in rep["fragile_sliver_connections"])
                    )

        # Narrow 60 um branch protruding from a 1.0 x 1.0 mm pad: 60 um passes, 62 um fails.
        for length_um, expected_rc in ((60, 0), (62, 2)):
            with self.subTest(kind="narrow_branch", length_um=length_um), tempfile.TemporaryDirectory() as tmp:
                gdir, ipc = _write_two_net_fixture(tmp)
                fpath = os.path.join(gdir, "f.gtl")
                with open(fpath, encoding="utf-8") as f:
                    text = f.read()
                x1 = 10000000 + length_um * 1000
                stub = (
                    "%TD*%\nG36*\nG01*\n"
                    "X9000000Y15500000D02*\nX10000000Y15500000D01*\n"
                    "X10000000Y15970000D01*\n"
                    f"X{x1}Y15970000D01*\nX{x1}Y16030000D01*\n"
                    "X10000000Y16030000D01*\nX10000000Y16500000D01*\n"
                    "X9000000Y16500000D01*\nX9000000Y15500000D01*\nG37*\nM02*\n"
                )
                with open(fpath, "w", encoding="utf-8", newline="\n") as f:
                    f.write(text.replace("M02*\n", stub))
                out = os.path.join(tmp, "report.json")
                rc = foc.main([
                    "--gerber-dir", gdir,
                    "--ipcd356", ipc,
                    "--hyperroute", self.hr,
                    "--second-checker", "none",
                    "--json", out,
                ])
                self.assertEqual(rc, expected_rc)
                with open(out, encoding="utf-8") as f:
                    rep = json.load(f)
                self.assertEqual(rep["geometry_ok"], expected_rc == 0, rep)
                if expected_rc == 0:
                    self.assertEqual(rep["fragile_sliver_connections"], [])
                else:
                    self.assertGreaterEqual(len(rep["fragile_sliver_connections"]), 1)
                    self.assertTrue(
                        all(s["code"] == "fragile_sliver_connection" for s in rep["fragile_sliver_connections"])
                    )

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
        area = rep["gerbonara_check"]
        if area["available"] and importlib.util.find_spec("klayout"):
            self.assertGreaterEqual(area["compared_layers"], 2)
            self.assertEqual(area["compared_layers"], len(area["layers"]))
            self.assertEqual(area["verdict"], "pass", area)
        elif not area["available"]:
            self.assertEqual(area["verdict"], "unavailable", area)
            self.assertEqual(area["compared_layers"], 0)

    def test_live_interf_u(self):
        self._run_demo("/usr/share/kicad/demos/interf_u/interf_u.kicad_pcb")

    def test_live_pic_programmer(self):
        self._run_demo("/usr/share/kicad/demos/pic_programmer/pic_programmer.kicad_pcb")

    def test_live_kicad_bridged_and_unbridged_nc_pads(self):
        pcb_template = """(kicad_pcb (version 20241229) (generator "test_item318")
  (general (thickness 1.6))
  (layers
    (0 "F.Cu" signal)
    (31 "B.Cu" signal)
    (44 "Edge.Cuts" user)
  )
  (setup (pad_to_mask_clearance 0))
  (net 0 "")
  (gr_rect (start 0 0) (end 20 20) (stroke (width 0.1) (type solid)) (layer "Edge.Cuts"))
  (footprint "Test:Pad" (layer "F.Cu") (at 5 10)
    (property "Reference" "U1" (at 0 0) (layer "F.SilkS"))
    (pad "2" thru_hole circle (at 0 0) (size 1.6 1.6) (drill 0.8) (layers "*.Cu" "*.Mask") (net 0 ""))
  )
  (footprint "Test:Pad" (layer "F.Cu") (at 15 10)
    (property "Reference" "U2" (at 0 0) (layer "F.SilkS"))
    (pad "2" thru_hole circle (at 0 0) (size 1.6 1.6) (drill 0.8) (layers "*.Cu" "*.Mask") (net 0 ""))
  )
{bridge}
)
"""
        with tempfile.TemporaryDirectory() as tmp:
            bridged_pcb = os.path.join(tmp, "bridged.kicad_pcb")
            with open(bridged_pcb, "w", encoding="utf-8", newline="\n") as f:
                f.write(
                    pcb_template.format(
                        bridge='  (segment (start 5 10) (end 15 10) (width 0.5) (layer "F.Cu") (net 0))'
                    )
                )
            rep_bad = foc.check_fabrication_outputs(
                board_path=bridged_pcb,
                hyperroute_bin=self.hr,
                kicad_cli=self.kcli,
                second_checker_mode="none",
            )
            self.assertFalse(rep_bad["geometry_ok"])
            self.assertEqual(rep_bad["geometry_verdict"], "fail")
            self.assertEqual(len(rep_bad["shorts"]), 1)
            sh = rep_bad["shorts"][0]
            self.assertEqual(sh["kind"], "unassigned_pin_short")
            self.assertEqual(sh["nets"], ["N/C:U1-2", "N/C:U2-2"])
            self.assertEqual([p["pin_id"] for p in sh["unassigned_pins"]], ["U1-2", "U2-2"])
            self.assertEqual(sh["layers"], ["F.Cu", "B.Cu"])

            clean_pcb = os.path.join(tmp, "clean.kicad_pcb")
            with open(clean_pcb, "w", encoding="utf-8", newline="\n") as f:
                f.write(pcb_template.format(bridge=""))
            rep_ok = foc.check_fabrication_outputs(
                board_path=clean_pcb,
                hyperroute_bin=self.hr,
                kicad_cli=self.kcli,
                second_checker_mode="none",
            )
            self.assertTrue(rep_ok["geometry_ok"], rep_ok)
            self.assertEqual(rep_ok["geometry_verdict"], "pass")
            self.assertEqual(rep_ok["shorts"], [])
            self.assertEqual(rep_ok["unassigned_pin_ambiguities"], [])


class TestUnassignedPinIdentity(unittest.TestCase):
    """Offline unit tests for Item 318 unassigned-pin identity and ambiguity rules."""

    @staticmethod
    def _single_group_state() -> dict:
        return {
            "job": {"copper_layer_count": 2, "copper_layer_names": ["F.Cu", "B.Cu"]},
            "registration": {"file_registration_ok": True, "drill_registration_ok": True, "issues": []},
            "islands": [
                {
                    "id": 10,
                    "layer_index": 0,
                    "layer_name": "F.Cu",
                    "group_id": 7,
                    "bbox_um": [0.0, 0.0, 20000.0, 20000.0],
                    "outer_um": [[0.0, 0.0], [20000.0, 0.0], [20000.0, 20000.0], [0.0, 20000.0]],
                    "holes_um": [],
                    "observed_nets": [],
                },
                {
                    "id": 11,
                    "layer_index": 1,
                    "layer_name": "B.Cu",
                    "group_id": 7,
                    "bbox_um": [0.0, 0.0, 20000.0, 20000.0],
                    "outer_um": [[0.0, 0.0], [20000.0, 0.0], [20000.0, 20000.0], [0.0, 20000.0]],
                    "holes_um": [],
                    "observed_nets": [],
                },
            ],
            "groups": [
                {
                    "id": 7,
                    "island_ids": [10, 11],
                    "layer_indices": [0, 1],
                    "bbox_um": [0.0, 0.0, 20000.0, 20000.0],
                    "observed_nets": [],
                },
            ],
            "holes": [
                {"index": 0, "plating": "plated", "start_um": [5000.0, 12000.0], "diameter_um": 800.0, "span_from": 0, "span_to": 1, "touched_island_ids": [10, 11]},
                {"index": 1, "plating": "plated", "start_um": [15000.0, 12000.0], "diameter_um": 800.0, "span_from": 0, "span_to": 1, "touched_island_ids": [10, 11]},
            ],
            "attribute_conflicts": [],
        }

    def _run_ipc(self, record_lines: list[str]) -> dict:
        text = "\n".join(["P  UNITS CUST 1", *record_lines, "999"])
        ipc = foc.parse_ipcd356_netlist(text)
        return foc.compare_physical_against_ipcd356(self._single_group_state(), ipc)

    def test_unassigned_pin_short_reports_both_pins_coords_layers_and_group(self):
        rep = self._run_ipc([
            _fmt_ipc_record("317", "N/C", "U1", "2", 5000.0, 12000.0, access="A00"),
            _fmt_ipc_record("317", "N/C", "U2", "2", 15000.0, 12000.0, access="A00"),
        ])
        self.assertFalse(rep["geometry_ok"])
        self.assertEqual(rep["geometry_verdict"], "fail")
        self.assertEqual(rep["unassigned_pin_ambiguities"], [])
        self.assertEqual(rep["summary"]["unassigned_pin_shorts"], 1)
        self.assertEqual(len(rep["shorts"]), 1)
        sh = rep["shorts"][0]
        self.assertEqual(sh["kind"], "unassigned_pin_short")
        self.assertEqual(sh["group_id"], 7)
        self.assertEqual(sh["nets"], ["N/C:U1-2", "N/C:U2-2"])
        self.assertEqual(sh["layers"], ["F.Cu", "B.Cu"])
        self.assertEqual(sh["layer_indices"], [0, 1])
        pins = {p["pin_id"]: p for p in sh["unassigned_pins"]}
        self.assertEqual(set(pins.keys()), {"U1-2", "U2-2"})
        self.assertEqual((pins["U1-2"]["x_um"], pins["U1-2"]["y_um"]), (5000.0, 12000.0))
        self.assertEqual((pins["U2-2"]["x_um"], pins["U2-2"]["y_um"]), (15000.0, 12000.0))
        self.assertEqual(pins["U1-2"]["layers"], ["F.Cu", "B.Cu"])
        self.assertEqual(pins["U2-2"]["layers"], ["F.Cu", "B.Cu"])

        # Unnumbered plated hole H1 bridged to U1-2 on a state without explicit copper_layer_names.
        state_fallback = self._single_group_state()
        state_fallback["job"] = {"copper_layer_count": 4}
        state_fallback["islands"][0]["layer_name"] = ""
        state_fallback["islands"][1]["layer_index"] = 3
        state_fallback["islands"][1]["layer_name"] = ""
        state_fallback["groups"][0]["layer_indices"] = [0, 1, 3]
        state_fallback["holes"][0]["span_to"] = 3
        state_fallback["holes"][1]["span_to"] = 3
        ipc_h1 = foc.parse_ipcd356_netlist("\n".join([
            "P  UNITS CUST 1",
            _fmt_ipc_record("317", "N/C", "U1", "2", 5000.0, 12000.0, access="A00"),
            _fmt_ipc_record("317", "N/C", "H1", "", 15000.0, 12000.0, access="A00", midpoint=True),
            "999",
        ]))
        rep_h1 = foc.compare_physical_against_ipcd356(state_fallback, ipc_h1)
        self.assertFalse(rep_h1["geometry_ok"])
        self.assertEqual(rep_h1["shorts"][0]["nets"], ["N/C:H1", "N/C:U1-2"])
        self.assertEqual(rep_h1["shorts"][0]["layers"], ["F.Cu", "In1.Cu", "B.Cu"])
        self.assertEqual(
            foc._layer_name_map({"job": {}, "islands": [{"layer_index": 1, "layer_name": "Inner1"}]}, 3),
            {0: "F.Cu", 1: "Inner1", 2: "B.Cu"},
        )

    def test_vias_mechanical_holes_and_duplicate_observations_do_not_add_extra_pins(self):
        # Single unassigned pin plus through via, blind/buried via (307), unplated mechanical hole (367),
        # unplated 317 hole, and duplicate top/bottom observations of U1-2 at the same location.
        rep = self._run_ipc([
            _fmt_ipc_record("327", "N/C", "U1", "2", 5000.0, 12000.0, access="A01", drill_um=0.0, plating=" "),
            _fmt_ipc_record("327", "N/C", "U1", "2", 5000.0, 12000.0, access="A02", drill_um=0.0, plating=" "),
            _fmt_ipc_record("317", "N/C", "VIA", "", 5000.0, 12000.0, access="A00", midpoint=True),
            _fmt_ipc_record("307", "N/C", "VIA", "", 15000.0, 12000.0, access="A00", midpoint=True),
            _fmt_ipc_record("367", "N/C", "H1", "", 15000.0, 12000.0, access="A00", drill_um=1000.0, plating="U", midpoint=True),
            _fmt_ipc_record("317", "N/C", "H2", "", 15000.0, 12000.0, access="A00", drill_um=1000.0, plating="U", midpoint=True),
        ])
        self.assertTrue(rep["geometry_ok"], rep)
        self.assertEqual(rep["geometry_verdict"], "pass")
        self.assertEqual(rep["shorts"], [])
        self.assertEqual(rep["unassigned_pin_ambiguities"], [])

        # Repeated pad number on one annotated component (e.g. U1-2 at two pads or crossed U1-X).
        rep_repeat = self._run_ipc([
            _fmt_ipc_record("317", "N/C", "U1", "2", 5000.0, 12000.0, access="A00"),
            _fmt_ipc_record("317", "N/C", "U1", "2", 15000.0, 12000.0, access="A00"),
        ])
        self.assertTrue(rep_repeat["geometry_ok"], rep_repeat)
        self.assertEqual(rep_repeat["shorts"], [])
        self.assertEqual(rep_repeat["unassigned_pin_ambiguities"], [])

    def test_indistinguishable_unassigned_pins_withhold_pass(self):
        # 1. Missing pin numbers on a shared ref (watchy J2 pattern: 317 + 327 at same coordinates).
        rep_nopin = self._run_ipc([
            _fmt_ipc_record("317", "N/C", "J2", "", 5000.0, 12000.0, access="A00", midpoint=True),
            _fmt_ipc_record("327", "N/C", "J2", "", 5000.0, 12000.0, access="A01", drill_um=0.0, plating=" ", midpoint=True),
        ])
        self.assertFalse(rep_nopin["geometry_ok"])
        self.assertEqual(rep_nopin["geometry_verdict"], "ambiguous")
        self.assertEqual(rep_nopin["shorts"], [])
        self.assertEqual(len(rep_nopin["unassigned_pin_ambiguities"]), 1)
        amb = rep_nopin["unassigned_pin_ambiguities"][0]
        self.assertEqual(amb["code"], "unassigned_pin_ambiguous")
        self.assertEqual(amb["group_id"], 7)
        self.assertEqual(amb["reasons"], ["missing_pin_number"])
        self.assertEqual(amb["layers"], ["F.Cu", "B.Cu"])
        self.assertEqual(len(amb["pads"]), 2)

        # 2. Missing component reference.
        rep_noref = self._run_ipc([
            _fmt_ipc_record("327", "N/C", "", "", 5000.0, 12000.0, access="A01", drill_um=0.0, plating=" ", midpoint=True),
            _fmt_ipc_record("327", "N/C", "", "", 15000.0, 12000.0, access="A01", drill_um=0.0, plating=" ", midpoint=True),
        ])
        self.assertFalse(rep_noref["geometry_ok"])
        self.assertEqual(rep_noref["geometry_verdict"], "ambiguous")
        self.assertEqual(rep_noref["shorts"], [])
        self.assertEqual(rep_noref["unassigned_pin_ambiguities"][0]["reasons"], ["missing_ref"])

        # 3. IPC-D-356 6-char ref truncation collision at distinct coordinates (e.g. UARTCA-SH).
        rep_trunc = self._run_ipc([
            _fmt_ipc_record("317", "N/C", "UARTCA", "SH", 5000.0, 12000.0, access="A00"),
            _fmt_ipc_record("317", "N/C", "UARTCA", "SH", 15000.0, 12000.0, access="A00"),
        ])
        self.assertFalse(rep_trunc["geometry_ok"])
        self.assertEqual(rep_trunc["geometry_verdict"], "ambiguous")
        self.assertEqual(rep_trunc["shorts"], [])
        self.assertEqual(rep_trunc["unassigned_pin_ambiguities"][0]["reasons"], ["truncated_identifier"])

        # 4. Placeholder / unannotated ref collision at distinct coordinates (e.g. Ref*-1 and Ref*-Fid1).
        rep_wild = self._run_ipc([
            _fmt_ipc_record("327", "N/C", "Ref*", "1", 5000.0, 12000.0, access="A01", drill_um=0.0, plating=" "),
            _fmt_ipc_record("327", "N/C", "Ref*", "1", 15000.0, 12000.0, access="A01", drill_um=0.0, plating=" "),
        ])
        self.assertFalse(rep_wild["geometry_ok"])
        self.assertEqual(rep_wild["geometry_verdict"], "ambiguous")
        self.assertEqual(rep_wild["shorts"], [])
        self.assertEqual(rep_wild["unassigned_pin_ambiguities"][0]["reasons"], ["placeholder_ref"])

        rep_wild_trunc = self._run_ipc([
            _fmt_ipc_record("327", "N/C", "Ref*", "Fid1", 5000.0, 12000.0, access="A01", drill_um=0.0, plating=" "),
            _fmt_ipc_record("327", "N/C", "Ref*", "Fid1", 15000.0, 12000.0, access="A01", drill_um=0.0, plating=" "),
        ])
        self.assertEqual(
            rep_wild_trunc["unassigned_pin_ambiguities"][0]["reasons"],
            ["placeholder_ref", "truncated_identifier"],
        )

        # 5. Single unnumbered pad alone on a group is unambiguous and passes.
        rep_single = self._run_ipc([
            _fmt_ipc_record("327", "N/C", "FID1", "", 5000.0, 12000.0, access="A01", drill_um=0.0, plating=" ", midpoint=True),
        ])
        self.assertTrue(rep_single["geometry_ok"], rep_single)
        self.assertEqual(rep_single["geometry_verdict"], "pass")

        # 6. Ambiguity on one ref must not suppress a confirmed short to a second ref.
        rep_both = self._run_ipc([
            _fmt_ipc_record("317", "N/C", "J2", "", 5000.0, 12000.0, access="A00", midpoint=True),
            _fmt_ipc_record("327", "N/C", "J2", "", 5000.0, 12000.0, access="A01", drill_um=0.0, plating=" ", midpoint=True),
            _fmt_ipc_record("317", "N/C", "U2", "2", 15000.0, 12000.0, access="A00"),
        ])
        self.assertFalse(rep_both["geometry_ok"])
        self.assertEqual(rep_both["geometry_verdict"], "fail")
        self.assertEqual(len(rep_both["shorts"]), 1)
        self.assertEqual(rep_both["shorts"][0]["nets"], ["N/C:J2", "N/C:U2-2"])
        self.assertEqual(len(rep_both["unassigned_pin_ambiguities"]), 1)

        # 7. Missing-ref N/C records joined to a named net still report the named-vs-N/C short.
        rep_named_missing_ref = self._run_ipc([
            _fmt_ipc_record("317", "SIG_B", "U1", "2", 5000.0, 12000.0, access="A00"),
            _fmt_ipc_record("327", "N/C", "", "", 5000.0, 12000.0, access="A01", drill_um=0.0, plating=" ", midpoint=True),
            _fmt_ipc_record("327", "N/C", "", "", 15000.0, 12000.0, access="A01", drill_um=0.0, plating=" ", midpoint=True),
        ])
        self.assertFalse(rep_named_missing_ref["geometry_ok"])
        self.assertEqual(rep_named_missing_ref["geometry_verdict"], "fail")
        self.assertEqual(len(rep_named_missing_ref["shorts"]), 1)
        self.assertEqual(rep_named_missing_ref["shorts"][0]["kind"], "named_and_unassigned_short")
        self.assertEqual(rep_named_missing_ref["shorts"][0]["nets"], ["SIG_B", "N/C"])
        self.assertEqual(len(rep_named_missing_ref["unassigned_pin_ambiguities"]), 1)


class TestItem318UnassignedPinBridges(unittest.TestCase):
    """End-to-end Gerber + Excellon + IPC-D-356 tests for Item 318."""

    def setUp(self):
        self.hr = _find_hyperroute_for_tests()
        if not self.hr:
            self.skipTest("hyperroute binary not built")

    def test_item318_two_nc_pads_bridged_fails_and_unbridged_passes(self):
        # Bridged U1-2 (N/C) and U2-2 (N/C) on the two-net fixture must fail as a short.
        with tempfile.TemporaryDirectory() as tmp:
            gdir, ipc = _write_two_net_fixture(
                tmp,
                sig_b_track=True,
                sig_b_x2_label=None,
                u1_2_spec=("N/C", "U1", "2"),
                u2_2_spec=("N/C", "U2", "2"),
            )
            out_json = os.path.join(tmp, "bridged.json")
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
            self.assertEqual(rep["geometry_verdict"], "fail")
            self.assertTrue(rep["attributes_ok"])
            self.assertEqual(rep["opens"], [])
            self.assertEqual(rep["unassigned_pin_ambiguities"], [])
            self.assertEqual(len(rep["shorts"]), 1)
            sh = rep["shorts"][0]
            self.assertEqual(sh["kind"], "unassigned_pin_short")
            self.assertEqual(sh["nets"], ["N/C:U1-2", "N/C:U2-2"])
            self.assertEqual(sh["layers"], ["F.Cu", "B.Cu"])
            self.assertEqual([p["pin_id"] for p in sh["unassigned_pins"]], ["U1-2", "U2-2"])
            self.assertEqual(
                [(p["x_um"], p["y_um"]) for p in sh["unassigned_pins"]],
                [(5000.0, 12000.0), (15000.0, 12000.0)],
            )

        # Removing the bridge separates U1-2 and U2-2 into two groups and passes.
        with tempfile.TemporaryDirectory() as tmp:
            gdir, ipc = _write_two_net_fixture(
                tmp,
                sig_b_track=False,
                sig_b_x2_label=None,
                u1_2_spec=("N/C", "U1", "2"),
                u2_2_spec=("N/C", "U2", "2"),
            )
            out_json = os.path.join(tmp, "clean.json")
            rc = foc.main([
                "--gerber-dir", gdir,
                "--ipcd356", ipc,
                "--hyperroute", self.hr,
                "--second-checker", "none",
                "--json", out_json,
            ])
            self.assertEqual(rc, 0)
            with open(out_json, encoding="utf-8") as f:
                rep = json.load(f)
            self.assertTrue(rep["geometry_ok"], rep)
            self.assertEqual(rep["geometry_verdict"], "pass")
            self.assertEqual(rep["shorts"], [])
            self.assertEqual(rep["opens"], [])
            self.assertEqual(rep["unassigned_pin_ambiguities"], [])

    def test_item318_named_net_control_and_repeated_pad_number_control(self):
        # One named net (SIG_B) bridged to an N/C pad (U1-2) fails.
        with tempfile.TemporaryDirectory() as tmp:
            gdir, ipc = _write_two_net_fixture(
                tmp,
                sig_b_track=True,
                sig_b_x2_label=None,
                u1_2_spec=("N/C", "U1", "2"),
                u2_2_spec=("SIG_B", "U2", "2"),
            )
            rep = foc.check_fabrication_outputs(
                gerber_dir=gdir, ipcd356_path=ipc, hyperroute_bin=self.hr, second_checker_mode="none"
            )
            self.assertFalse(rep["geometry_ok"])
            self.assertEqual(len(rep["shorts"]), 1)
            self.assertEqual(rep["shorts"][0]["kind"], "named_and_unassigned_short")
            self.assertEqual(rep["shorts"][0]["nets"], ["SIG_B", "N/C:U1-2"])

        # Removing the bridge lets the single-pad named net SIG_B and N/C pin U1-2 pass.
        with tempfile.TemporaryDirectory() as tmp:
            gdir, ipc = _write_two_net_fixture(
                tmp,
                sig_b_track=False,
                sig_b_x2_label=None,
                u1_2_spec=("N/C", "U1", "2"),
                u2_2_spec=("SIG_B", "U2", "2"),
            )
            rep = foc.check_fabrication_outputs(
                gerber_dir=gdir, ipcd356_path=ipc, hyperroute_bin=self.hr, second_checker_mode="none"
            )
            self.assertTrue(rep["geometry_ok"], rep)
            self.assertEqual(rep["shorts"], [])

        # Repeated pad number on one footprint (U1-2 at both ends) plus duplicate observation and N/C via passes.
        with tempfile.TemporaryDirectory() as tmp:
            extra = [
                _fmt_ipc_record("327", "N/C", "U1", "2", 5000.0, 12000.0, access="A01", drill_um=0.0, plating=" "),
                _fmt_ipc_record("317", "N/C", "VIA", "", 5000.0, 12000.0, access="A00", midpoint=True),
            ]
            gdir, ipc = _write_two_net_fixture(
                tmp,
                sig_b_track=True,
                sig_b_x2_label=None,
                u1_2_spec=("N/C", "U1", "2"),
                u2_2_spec=("N/C", "U1", "2"),
                extra_ipc_lines=extra,
            )
            rep = foc.check_fabrication_outputs(
                gerber_dir=gdir, ipcd356_path=ipc, hyperroute_bin=self.hr, second_checker_mode="none"
            )
            self.assertTrue(rep["geometry_ok"], rep)
            self.assertEqual(rep["shorts"], [])
            self.assertEqual(rep["unassigned_pin_ambiguities"], [])

    def test_item318_plated_hole_and_unplated_hole_controls(self):
        # Plated mounting hole (317, P, N/C, H2-1) bridged to U1-2 (N/C) is a real electrical short.
        with tempfile.TemporaryDirectory() as tmp:
            gdir, ipc = _write_two_net_fixture(
                tmp,
                sig_b_track=True,
                sig_b_x2_label=None,
                u1_2_spec=("N/C", "U1", "2"),
                u2_2_spec=("N/C", "H2", "1"),
                u2_2_record_type="317",
                u2_2_plating="P",
            )
            rep = foc.check_fabrication_outputs(
                gerber_dir=gdir, ipcd356_path=ipc, hyperroute_bin=self.hr, second_checker_mode="none"
            )
            self.assertFalse(rep["geometry_ok"])
            self.assertEqual(len(rep["shorts"]), 1)
            self.assertEqual(rep["shorts"][0]["kind"], "unassigned_pin_short")
            self.assertEqual(rep["shorts"][0]["nets"], ["N/C:H2-1", "N/C:U1-2"])

        # Unbridged plated mounting hole H2-1 and U1-2 pass.
        with tempfile.TemporaryDirectory() as tmp:
            gdir, ipc = _write_two_net_fixture(
                tmp,
                sig_b_track=False,
                sig_b_x2_label=None,
                u1_2_spec=("N/C", "U1", "2"),
                u2_2_spec=("N/C", "H2", "1"),
                u2_2_record_type="317",
                u2_2_plating="P",
            )
            rep = foc.check_fabrication_outputs(
                gerber_dir=gdir, ipcd356_path=ipc, hyperroute_bin=self.hr, second_checker_mode="none"
            )
            self.assertTrue(rep["geometry_ok"], rep)

        # Unplated mechanical hole (367, U, N/C, H2) on the copper group of U1-2 is not an extra electrical pin.
        with tempfile.TemporaryDirectory() as tmp:
            gdir, ipc = _write_two_net_fixture(
                tmp,
                sig_b_track=True,
                sig_b_x2_label=None,
                u1_2_spec=("N/C", "U1", "2"),
                u2_2_spec=("N/C", "H2", ""),
                u2_2_record_type="367",
                u2_2_plating="U",
                u2_2_drill_um=1000.0,
                u2_2_midpoint=True,
                u2_2_is_npth_drill=True,
            )
            rep = foc.check_fabrication_outputs(
                gerber_dir=gdir, ipcd356_path=ipc, hyperroute_bin=self.hr, second_checker_mode="none"
            )
            self.assertTrue(rep["geometry_ok"], rep)
            self.assertEqual(rep["shorts"], [])
            self.assertEqual(rep["summary"]["mechanical_holes"], 2)

    def test_item318_ambiguous_unassigned_pins_withhold_pass_on_fixture(self):
        # Two unnumbered pads on the same component J2 joined on one group cannot be distinguished from IPC-D-356.
        with tempfile.TemporaryDirectory() as tmp:
            gdir, ipc = _write_two_net_fixture(
                tmp,
                sig_b_track=True,
                sig_b_x2_label=None,
                u1_2_spec=("N/C", "J2", ""),
                u2_2_spec=("N/C", "J2", ""),
            )
            out_json = os.path.join(tmp, "ambiguous.json")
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
            self.assertEqual(rep["geometry_verdict"], "ambiguous")
            self.assertEqual(rep["shorts"], [])
            self.assertEqual(len(rep["unassigned_pin_ambiguities"]), 1)
            amb = rep["unassigned_pin_ambiguities"][0]
            self.assertEqual(amb["code"], "unassigned_pin_ambiguous")
            self.assertEqual(amb["reasons"], ["missing_pin_number"])
            self.assertEqual(amb["layers"], ["F.Cu", "B.Cu"])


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

    def test_compare_with_kicad_drc_handles_unassigned_pin_ambiguities(self):
        fab_report = {
            "opens": [],
            "shorts": [],
            "unassigned_pin_ambiguities": [
                {
                    "code": "unassigned_pin_ambiguous",
                    "group_id": 254,
                    "reasons": ["missing_pin_number"],
                    "layers": ["F.Cu", "B.Cu"],
                    "pads": [
                        {"pad": "J2", "ref": "J2", "pin": "", "x_um": 29649.4, "y_um": 19928.8},
                        {"pad": "J2", "ref": "J2", "pin": "", "x_um": 29649.4, "y_um": 19928.8},
                    ],
                },
                {
                    "code": "unassigned_pin_ambiguous",
                    "group_id": 999,
                    "reasons": ["missing_ref"],
                    "layers": ["F.Cu"],
                    "pads": [
                        {"pad": "L10", "ref": "", "pin": "", "x_um": 1000.0, "y_um": 1000.0},
                        {"pad": "L11", "ref": "", "pin": "", "x_um": 2000.0, "y_um": 1000.0},
                    ],
                    "message": "Missing reference.",
                },
            ],
        }
        drc_data = {
            "unconnected_items": [],
            "violations": [
                {
                    "type": "clearance",
                    "description": "Clearance violation ( clearance 0.2000 mm; actual 0.0000 mm)",
                    "items": [
                        {"description": "PTH pad [<no net>] of J2"},
                        {"description": "Pad [<no net>] of J2 on F.Cu"},
                    ],
                },
            ],
        }
        comp = foc.compare_with_kicad_drc(fab_report, drc_data)
        self.assertEqual(comp["fab_unassigned_pin_ambiguities"], 2)
        self.assertEqual(comp["unattributed_disagreements"], 0)
        self.assertEqual(len(comp["disagreements"]), 1)
        self.assertEqual(
            comp["disagreements"][0]["classification"],
            "unnumbered_nc_pad_overlap_zero_gap_clearance",
        )
        self.assertEqual(len(comp["uncompared"]), 1)
        self.assertEqual(comp["uncompared"][0]["group_id"], 999)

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


class TestPlatedSlotAuditItem399(unittest.TestCase):
    """End-to-end checks for Plan Item 399 through tools/fab_output_check.py."""

    def setUp(self):
        self.hr = _find_hyperroute_for_tests()
        if not self.hr:
            self.skipTest("hyperroute binary not built")

    def _write_slot_fixture(
        self,
        directory: str,
        *,
        pth_slots: list[str],
        pth_tools: list[str] | None = None,
        npth_slots: list[str] | None = None,
        unknown_slots: list[str] | None = None,
        layers: int = 2,
    ) -> tuple[str, str]:
        os.makedirs(directory, exist_ok=True)
        prof = (
            "%FSLAX46Y46*%\n%MOMM*%\n%TF.SameCoordinates,SLOT399PY*%\n%TF.FileFunction,Profile,NP*%\n"
            "%ADD10C,0.100000*%\nD10*\nG01*\nX0Y0D02*\nX30000000Y0D01*\nX30000000Y30000000D01*\n"
            "X0Y30000000D01*\nX0Y0D01*\nM02*\n"
        )
        with open(os.path.join(directory, "prof.gm1"), "w", encoding="utf-8", newline="\n") as f:
            f.write(prof)

        layer_names = ["F.Cu"] + [f"In{i}.Cu" for i in range(1, layers - 1)] + ["B.Cu"]
        manifest_files: list[dict[str, object]] = [{"path": "prof.gm1", "role": "profile"}]
        for idx, lname in enumerate(layer_names):
            fname = f"cu{idx}.gbr"
            side = "Top" if idx == 0 else ("Bot" if idx == layers - 1 else "Inr")
            cu = (
                f"%FSLAX46Y46*%\n%MOMM*%\n%TF.SameCoordinates,SLOT399PY*%\n"
                f"%TF.FileFunction,Copper,L{idx + 1},{side}*%\n"
                "%ADD10C,4.000000*%\n%LPD*%\n%TO.N,SIG_A*%\n"
                "G36*\nG01*\nX1000000Y1000000D02*\nX29000000Y1000000D01*\n"
                "X29000000Y29000000D01*\nX1000000Y29000000D01*\nX1000000Y1000000D01*\nG37*\n"
                "%LPC*%\nD10*\nX25000000Y25000000D03*\n%LPD*%\nM02*\n"
            )
            with open(os.path.join(directory, fname), "w", encoding="utf-8", newline="\n") as f:
                f.write(cu)
            manifest_files.append({"path": fname, "role": "copper", "layer": lname, "copper_index": idx})

        tools = pth_tools or ["T1C0.500", "T2C0.800"]
        pth_lines = [
            "M48",
            ";#@! TF.SameCoordinates,SLOT399PY",
            f";#@! TF.FileFunction,Plated,1,{layers},PTH",
            "FMAT,2",
            "METRIC",
            *tools,
            "%",
            "G90",
            "G05",
            "T2",
            "X3.000Y3.000",
            *pth_slots,
            "M30",
        ]
        with open(os.path.join(directory, "board-PTH.drl"), "w", encoding="utf-8", newline="\n") as f:
            f.write("\n".join(pth_lines) + "\n")
        manifest_files.append(
            {"path": "board-PTH.drl", "role": "drill", "plating": "plated", "span": [0, layers - 1]}
        )

        if npth_slots:
            npth_lines = [
                "M48",
                ";#@! TF.SameCoordinates,SLOT399PY",
                f";#@! TF.FileFunction,NonPlated,1,{layers},NPTH",
                "FMAT,2",
                "METRIC",
                "T1C0.300",
                "%",
                "G90",
                "G05",
                "T1",
                *npth_slots,
                "M30",
            ]
            with open(os.path.join(directory, "board-NPTH.drl"), "w", encoding="utf-8", newline="\n") as f:
                f.write("\n".join(npth_lines) + "\n")
            manifest_files.append(
                {"path": "board-NPTH.drl", "role": "drill", "plating": "non_plated", "span": [0, layers - 1]}
            )

        if unknown_slots:
            unk_lines = [
                "M48",
                ";#@! TF.SameCoordinates,SLOT399PY",
                "FMAT,2",
                "METRIC",
                "T1C0.300",
                "%",
                "G90",
                "G05",
                "T1",
                *unknown_slots,
                "M30",
            ]
            with open(os.path.join(directory, "slots.drl"), "w", encoding="utf-8", newline="\n") as f:
                f.write("\n".join(unk_lines) + "\n")
            manifest_files.append(
                {"path": "slots.drl", "role": "drill", "plating": "unknown", "span": [0, layers - 1]}
            )

        manifest = {
            "manifest_version": 1,
            "unit": "mm",
            "copper_layers": layer_names,
            "files": manifest_files,
        }
        with open(os.path.join(directory, "manifest.json"), "w", encoding="utf-8", newline="\n") as f:
            json.dump(manifest, f, indent=2)

        ipc_path = os.path.join(directory, "oracle.d356")
        ipc_lines = [
            "P  JOB   slot_399",
            "P  UNITS CUST 1",
            _fmt_ipc_record("317", "SIG_A", "U1", "1", 3000.0, 3000.0, access="A00", drill_um=800.0, step_um=1.0),
            "999",
        ]
        with open(ipc_path, "w", encoding="utf-8", newline="\n") as f:
            f.write("\n".join(ipc_lines) + "\n")
        return directory, ipc_path

    def test_profile_verdict_and_no_profile_control(self):
        cases = [
            # Exact equality: 0.50 mm width, 0.50 mm travel -> 1.00 mm overall, ratio 2.0 -> pass.
            ("equal_2l", ["T1C0.500", "T2C0.800"], ["T1", "X5.000Y5.000G85X5.500Y5.000"], "jlcpcb_2l_standard", 0, None),
            # 0.499 mm travel at 0.50 mm width -> fail with profile, unchanged without profile.
            ("short_with_profile", ["T1C0.500", "T2C0.800"], ["T1", "X5.000Y5.000G85X5.499Y5.000"], "jlcpcb_2l_standard", 2, "below_min_plated_slot_length_ratio"),
            ("short_without_profile", ["T1C0.500", "T2C0.800"], ["T1", "X5.000Y5.000G85X5.499Y5.000"], None, 0, None),
            # 0.499 mm width with ample travel -> fail width only with profile.
            ("narrow_with_profile", ["T1C0.499", "T2C0.800"], ["T1", "X5.000Y5.000G85X6.500Y5.000"], "jlcpcb_2l_standard", 2, "below_min_plated_slot_width"),
            # Different profile (OSH Park 2L): missing limits -> pass.
            ("oshpark_missing", ["T1C0.400", "T2C0.800"], ["T1", "X5.000Y5.000G85X5.200Y5.000"], "oshpark_2l", 0, None),
        ]
        for label, tools, slots, profile, expected_rc, expected_code in cases:
            with self.subTest(label=label), tempfile.TemporaryDirectory() as tmp:
                gdir, ipc = self._write_slot_fixture(tmp, pth_tools=tools, pth_slots=slots)
                out_json = os.path.join(tmp, "rep.json")
                argv = ["--gerber-dir", gdir, "--ipcd356", ipc, "--hyperroute", self.hr,
                        "--second-checker", "none", "--json", out_json]
                if profile:
                    argv.extend(["--fab-profile", profile])
                rc = foc.main(argv)
                self.assertEqual(rc, expected_rc, label)
                with open(out_json, encoding="utf-8") as f:
                    rep = json.load(f)
                fa = rep["fab_profile_audit"]
                if profile is None:
                    self.assertEqual(fa["profile_verdict"], "not_selected")
                    self.assertTrue(rep["geometry_ok"])
                elif expected_rc == 0:
                    self.assertEqual(fa["profile_verdict"], "pass")
                    self.assertTrue(rep["geometry_ok"])
                else:
                    self.assertEqual(fa["profile_verdict"], "fail")
                    self.assertFalse(rep["geometry_ok"])
                    codes = [x["code"] for x in fa["hard_limit_findings"]]
                    self.assertEqual(codes, [expected_code])

    def test_controls_and_equivalent_cuts_through_fab_output_check(self):
        with tempfile.TemporaryDirectory() as tmp:
            gdir, ipc = self._write_slot_fixture(
                tmp,
                pth_tools=["T1C0.500", "T2C0.800"],
                pth_slots=[
                    "T1",
                    "X5.000Y5.000G85X5.500Y5.000",
                    "G00X10.500Y5.000",
                    "M15",
                    "G01X10.000Y5.000",
                    "M16",
                    "G00X15.000Y5.000",
                    "M15",
                    "G01X15.300Y5.000",
                    "G01X15.600Y5.000",
                    "M16",
                ],
                npth_slots=["X25.000Y25.000G85X25.100Y25.000"],
            )
            rep = foc.check_fabrication_outputs(
                gerber_dir=gdir,
                ipcd356_path=ipc,
                hyperroute_bin=self.hr,
                second_checker_mode="none",
                fab_profile="jlcpcb_2l_standard",
            )
            self.assertTrue(rep["geometry_ok"], rep)
            self.assertEqual(rep["fab_profile_audit"]["profile_verdict"], "pass")
            ps = rep["fab_profile_audit"]["plated_slots"]
            self.assertEqual(ps["straight_plated_checked"], 2)
            self.assertEqual(ps["excluded_round_holes"], 1)
            self.assertEqual(ps["excluded_unplated_slots"], 1)
            self.assertEqual(ps["unassessed_count"], 1)
            self.assertEqual(ps["unassessed_slots"][0]["reason"], "unsupported_compound_path")
            self.assertEqual(ps["confirmed_breach_count"], 0)
            a, b = ps["assessed_slots"]
            self.assertAlmostEqual(a["width_um"], b["width_um"], places=4)
            self.assertAlmostEqual(a["travel_um"], b["travel_um"], places=4)
            self.assertAlmostEqual(a["overall_length_um"], b["overall_length_um"], places=4)
            self.assertAlmostEqual(a["length_to_width_ratio"], b["length_to_width_ratio"], places=6)

        # Unknown plating slot reported as unassessed without producing a plated-slot breach.
        with tempfile.TemporaryDirectory() as tmp:
            gdir, ipc = self._write_slot_fixture(
                tmp,
                pth_tools=["T1C0.500", "T2C0.800"],
                pth_slots=[],
                unknown_slots=["X15.000Y15.000G85X15.100Y15.000"],
            )
            rep = foc.check_fabrication_outputs(
                gerber_dir=gdir,
                ipcd356_path=ipc,
                hyperroute_bin=self.hr,
                second_checker_mode="none",
                fab_profile="jlcpcb_2l_standard",
            )
            self.assertEqual(rep["fab_profile_audit"]["profile_verdict"], "pass")
            self.assertEqual(rep["summary"]["plated_slot_breaches"], 0)
            self.assertEqual(rep["summary"]["plated_slot_unassessed"], 1)
            ps = rep["fab_profile_audit"]["plated_slots"]
            self.assertEqual(ps["unassessed_slots"][0]["reason"], "unknown_plating")


class UserFabLimitsAndUncheckedTests(unittest.TestCase):
    """Plan item 414: --fab-limits-file strict parsing, mutual exclusion, and unchecked_limits."""

    def setUp(self):
        self.hr = foc.find_hyperroute(os.environ.get("KR_ROUTER") or os.environ.get("HYPERROUTE_BIN"))

    def test_mutual_exclusion_with_fab_profile(self):
        with tempfile.TemporaryDirectory() as tmp:
            lim = os.path.join(tmp, "limits.json")
            with open(lim, "w", encoding="utf-8") as f:
                json.dump({"units": "mm", "limits": {"min_track_width": 0.15}}, f)
            rc = foc.main([
                "--gerber-dir", tmp,
                "--ipcd356", os.path.join(tmp, "x.d356"),
                "--fab-profile", "jlcpcb_2l_standard",
                "--fab-limits-file", lim,
            ])
            self.assertEqual(rc, 64)
            with self.assertRaisesRegex(ValueError, "cannot be combined"):
                foc.check_fabrication_outputs(
                    gerber_dir=tmp,
                    ipcd356_path=os.path.join(tmp, "x.d356"),
                    fab_profile="jlcpcb_2l_standard",
                    fab_limits_file=lim,
                )

    def test_user_limits_file_gerber_audit_and_unchecked_limits(self):
        if not self.hr:
            self.skipTest("hyperroute binary not built")
        slot_helper = TestPlatedSlotAuditItem399()
        with tempfile.TemporaryDirectory() as tmp:
            gdir, ipc = slot_helper._write_slot_fixture(
                os.path.join(tmp, "pkg"),
                pth_tools=["T1C0.500", "T2C0.800"],
                pth_slots=["T1", "X5.000Y5.000G85X5.600Y5.000"],
            )

            # 1. Malformed user limits file rejected with exit code 64.
            for label, payload in (
                ("unknown_key", {"units": "mm", "limits": {"bogus_key": 0.2}}),
                ("missing_units", {"limits": {"min_track_width": 0.15}}),
                ("negative_limit", {"units": "mm", "limits": {"min_track_width": -0.1}}),
            ):
                with self.subTest(malformed=label):
                    bad_path = os.path.join(tmp, f"{label}.json")
                    with open(bad_path, "w", encoding="utf-8") as f:
                        json.dump(payload, f)
                    rc = foc.main([
                        "--gerber-dir", gdir,
                        "--ipcd356", ipc,
                        "--hyperroute", self.hr,
                        "--second-checker", "none",
                        "--fab-limits-file", bad_path,
                    ])
                    self.assertEqual(rc, 64)

            # 2. Partial user limits file: passing slot width (0.45 mm <= 0.50 mm) does NOT false-pass omitted limits.
            partial_path = os.path.join(tmp, "partial.json")
            with open(partial_path, "w", encoding="utf-8") as f:
                json.dump({
                    "schema_version": 1,
                    "name": "shop-partial",
                    "units": "mm",
                    "limits": {
                        "min_plated_slot_width": 0.45,
                        "min_plated_slot_length_ratio": 2.0,
                    },
                }, f)
            out_json = os.path.join(tmp, "partial_out.json")
            rc = foc.main([
                "--gerber-dir", gdir,
                "--ipcd356", ipc,
                "--hyperroute", self.hr,
                "--second-checker", "none",
                "--fab-limits-file", partial_path,
                "--json", out_json,
            ])
            self.assertEqual(rc, 0)
            with open(out_json, encoding="utf-8") as f:
                rep = json.load(f)
            fa = rep["fab_profile_audit"]
            self.assertEqual(fa["profile"]["source"], "user-supplied")
            self.assertEqual(fa["profile"]["id"], "shop-partial")
            self.assertEqual(fa["profile_verdict"], "partial")
            self.assertFalse(fa["summary"]["all_limits_checked"])
            self.assertEqual(fa["unchecked_limits"], sorted(fa["unchecked_limits"]))
            self.assertNotIn("min_plated_slot_width", fa["unchecked_limits"])
            self.assertNotIn("min_plated_slot_length_ratio", fa["unchecked_limits"])
            for omitted in ("min_track_width", "min_copper_spacing", "min_via_drill",
                            "min_copper_to_vcut_edge", "via_protection"):
                self.assertIn(omitted, fa["unchecked_limits"])
            self.assertEqual(rep["inputs"]["fab_limits_file"], "partial.json")

            # 3. Stricter user limit fails slot width (0.60 mm > 0.50 mm) -> exit 2 and profile_verdict == "fail".
            strict_path = os.path.join(tmp, "strict.json")
            with open(strict_path, "w", encoding="utf-8") as f:
                json.dump({
                    "units": "um",
                    "limits": {
                        "min_plated_slot_width": 600,
                        "min_plated_slot_length_ratio": 2.0,
                    },
                }, f)
            strict_out = os.path.join(tmp, "strict_out.json")
            rc = foc.main([
                "--gerber-dir", gdir,
                "--ipcd356", ipc,
                "--hyperroute", self.hr,
                "--second-checker", "none",
                "--fab-limits-file", strict_path,
                "--json", strict_out,
            ])
            self.assertEqual(rc, 2)
            with open(strict_out, encoding="utf-8") as f:
                srep = json.load(f)
            sfa = srep["fab_profile_audit"]
            self.assertEqual(sfa["profile"]["source"], "user-supplied")
            self.assertEqual(sfa["profile_verdict"], "fail")
            self.assertFalse(srep["geometry_ok"])
            self.assertEqual([x["code"] for x in sfa["hard_limit_findings"]], ["below_min_plated_slot_width"])

            # 4. Built-in profile carries explicit unchecked_limits and source == "built-in".
            builtin_rep = foc.check_fabrication_outputs(
                gerber_dir=gdir,
                ipcd356_path=ipc,
                hyperroute_bin=self.hr,
                second_checker_mode="none",
                fab_profile="oshpark_2l",
            )
            bfa = builtin_rep["fab_profile_audit"]
            self.assertEqual(bfa["profile"]["source"], "built-in")
            self.assertIn("min_copper_to_vcut_edge", bfa["unchecked_limits"])
            self.assertIn("via_protection", bfa["unchecked_limits"])
            self.assertIn("min_plated_slot_width", bfa["unchecked_limits"])


if __name__ == "__main__":
    unittest.main()
