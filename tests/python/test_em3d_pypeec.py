#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Offline tests of the Item 562 PyPEEC file adapter."""

from __future__ import annotations

import contextlib
import copy
import hashlib
import io
import json
import math
import os
from pathlib import Path
import runpy
import sys
import tempfile
import unittest
from unittest.mock import Mock, patch

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))

import em3d_pypeec as em
import kicad_noswig as pcb

BASE = ROOT / "bench/sweeps/2026-12-25_item307-partial-inductance"
REFERENCE = em.read(BASE / "results.json")
LOOP, = em.read(BASE / "fixtures/loops.json")


def point(node):
    return [round(node.num(i) * 1e6) for i in (1, 2)]


def fixture(row):
    """Read the stored board. Use the two active layers and the full-loop closure of item 307."""
    raw = (BASE / row["pcb_file"]).read_bytes()
    board, = pcb.parse_sexpr(raw.decode())
    zone = board.find("zone")
    plane = zone.find("layer").atom(1)
    stack = board.find("setup").find("stackup").find_all("layer")
    copper = round(stack[0].find("thickness").num(1) * 1e6)
    gap = round(stack[1].find("thickness").num(1) * 1e6)
    stackup = [{"copper": "F.Cu", "thickness_nm": copper},
               {"dielectric": "dielectric 1", "height_nm": gap,
                "dk": stack[1].find("epsilon_r").num(1), "material": "FR4", "df": 0.0},
               {"copper": plane, "thickness_nm": copper}]
    geometry = [{"kind": "zone", "net": LOOP["return_net"], "fills": [
        {"layer": plane, "points": [point(p) for p in zone.find("filled_polygon").find("pts").find_all("xy")]}]}]
    for track in board.find_all("segment"):
        geometry.append({"kind": "segment", "layer": track.find("layer").atom(1),
                         "net": LOOP["supply_net"], "start": point(track.find("start")),
                         "end": point(track.find("end")), "width_nm": round(track.find("width").num(1) * 1e6)})
    for via in board.find_all("via"):
        geometry.append({"kind": "via", "net": LOOP["return_net"], "at": point(via.find("at")),
                         "diameter_nm": round(via.find("size").num(1) * 1e6),
                         "drill_nm": round(via.find("drill").num(1) * 1e6), "layers": ["F.Cu", plane]})
    port = {"name": LOOP["name"]}
    for fp in board.find_all("footprint"):
        ref = fp.find("property").atom(2)
        x, y = point(fp.find("at"))
        if ref == LOOP["high_switch_ref"]:
            # The solver reference replaces U1 with a rectangular copper bridge.
            bridge = {"layer": "F.Cu", "points": [[x + dx, y + dy] for dx, dy in (
                (-1000000, -1500000), (1000000, -1500000), (1000000, 2000000), (-1000000, 2000000))]}
            continue
        for pad in fp.find_all("pad"):
            dx, dy = point(pad.find("at"))
            terminal = {"pad": {"ref": ref, "number": pad.atom(1)}, "net": pad.find("net").atom(2)}
            geometry.append(dict(terminal, kind="pad", at=[x + dx, y + dy], shape=pad.atom(3),
                                 size=point(pad.find("size")), layers=["F.Cu"], rotation_deg=0,
                                 corner_ratio=0, drill=[0, 0], offset=[0, 0]))
            port["signal" if terminal["net"] == LOOP["supply_net"] else "return"] = dict(terminal, layer="F.Cu")
    clip = [750000, 750000, 41250000, 31250000]
    request = {"ports": [port], "box_nm": clip, "pads": [], "margin_nm": 0,
               "boundary_padding_nm": 0, "plating_nm": 25000}
    cutout = {"schema": "kr.em3d.cutout", "schema_version": 1, "units": "nm", "y_axis": "down",
              "stackup": stackup, "geometry": geometry, "included": list(range(len(geometry))),
              "excluded": [], "excluded_nets": [], "clip_nm": clip, "request": request,
              "board_sha256": hashlib.sha256(raw).hexdigest(),
              "request_sha256": hashlib.sha256(json.dumps(request, separators=(",", ":")).encode()).hexdigest()}
    solver = REFERENCE["primary_solver"]
    analysis = {"radiation": False, "capacitive": False, "displacement_dominates": False,
                "frequencies_hz": [solver["frequency_hz"]], "rho_ohm_m": solver["copper_resistivity_ohm_m"],
                "path_length_nm": (row["forward_path_length_mm"] + row["lx_mm"] + 6) * 1e6 + 2 * gap,
                "xy_nm": round(solver["voxel_xy_mm"] * 1e6), "z_nm": copper, "bridges": [bridge]}
    return cutout, analysis


def full_loop(row):
    """Use the square track ends in the reference solver's full-loop model."""
    cutout, analysis = fixture(row)
    for track in cutout["geometry"]:
        if track["kind"] == "segment":
            r = track["width_nm"] // 2
            x, y = zip(track["start"], track["end"])
            left, right = min(x) - r, max(x) + r
            top, bottom = min(y) - r, max(y) + r
            fill = {"layer": track["layer"], "points": [[left, top], [right, top],
                                                        [right, bottom], [left, bottom]]}
            track.update(kind="zone", fills=[fill])
    return cutout, analysis


def two_branches():
    """Add a second capacitor and its own return via to the short four-layer loop."""
    cut, job = full_loop(REFERENCE["fixtures"][0])
    second = copy.deepcopy(cut["request"]["ports"][0])
    second["name"] = "C2"
    for pad, side in zip(cut["geometry"][-2:], ("signal", "return")):
        extra = copy.deepcopy(pad)
        extra["at"][0] += 3000000
        extra["pad"]["ref"] = second[side]["pad"]["ref"] = "C2"
        cut["included"].append(len(cut["geometry"]))
        cut["geometry"].append(extra)
    via = next(g for g in cut["geometry"] if g["kind"] == "via")
    cut["included"].append(len(cut["geometry"]))
    cut["geometry"].append(dict(via, at=cut["geometry"][-1]["at"]))
    cut["request"]["ports"].append(second)
    job["frequencies_hz"] = [1e6, 100e6]
    return cut, job


# A separate interpreter reads the emitted solver files. Select the stored
# reactance by track extent and layer spacing, never by the fixture name.
REPLAY = """
import json
import math
import os

def run_mesher_data(mesh):
    data = mesh["data_voxelize"]
    param = data["param"]
    assert math.isclose(param["dx"], 0.0005) and math.isclose(param["dz"], 0.000035)
    assert not mesh["data_conflict"]["resolve_random"]
    shapes = data["geometry_shape"]
    copper = shapes["copper"]
    assert len(shapes["t0"]) == len(shapes["t1"]) == 1
    assert sum(len(g["shape_layer"]) == 3 for g in copper) == (3 if "t2" in shapes else 2)
    assert len(copper[-1]["shape_data"]["coord_shell"]) == 4
    return data

def run_solver_data(data, problem, tolerance):
    assert tolerance["parallel_sweep"]["n_jobs"] == 0
    assert tolerance["dense_options"]["fft_options"]["scipy_worker"] == 1
    assert tolerance["integral_simplify"] > 0 and tolerance["biot_savart"] == "face"
    assert "segregated_options" in tolerance["solver_options"]
    assert tolerance["condition_options"]["norm_options"]["t_accuracy"] > 0
    top = data["geometry_shape"]["copper"]
    width = round(max(x for g in top if g["shape_layer"] == ["z2"]
                      for x, y in g["shape_data"]["coord_shell"]) * 1000) - 11
    gap = data["layer_stack"][1]["n_layer"]
    with open(os.environ["REFERENCE_FILE"]) as f:
        row, = [r for r in json.load(f)["fixtures"] if r["lx_mm"] == width
                and round(r["layer_distance_mm"] / 0.035) == gap]
    sweeps = {}
    for tag, case in problem["sweep_solver"].items():
        p = case["param"]
        assert p["material_val"]["cu"]["rho_re"] == 1.724e-8
        src, = [key for key, v in p["source_val"].items() if v.get("I_re") == 1]
        current = 2j
        if len(p["source_val"]) == 2:
            assert p["freq"] == 100e6
            z = [complex(0.01, math.tau * 100e6 * row["pypeec_full_loop_nh"] * 1e-9)]
        else:
            # Negative mutual coupling and distinct self terms catch port reordering.
            values = [(0.01, 4), (-0.002, -1)] if src == "t0" else [(-0.002, -1), (0.03, 9)]
            z = [complex(r, math.tau * p["freq"] * l * 1e-9) for r, l in values]
        sv = {k: {"V": 1j, "I": current if k == src else 0} for k in p["source_val"]}
        for i, v in enumerate(z):
            sv["t" + str(2*i)]["V"] += current * v
        sweeps[tag] = {"freq": p["freq"], "source_values": sv,
                       "field_values": {"J_c": {"var": [[6j, 8, 0], [0, 2j, 0]]}}}
    return {"status": True, "data_sweep": sweeps, "data_init": {"idx_vc": [5, 1],
            "n": [3, 2, 1], "d": [0.001, 0.001, 0.000035], "c": [0.002, 0.0015, 0]}}
"""


class Adapter(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.out = self.root / "decks"
        self.cut, self.job = fixture(REFERENCE["fixtures"][0])
        self.module = self.root / "pypeec.py"
        self.module.write_text(REPLAY, encoding="utf8")
        env = patch.dict(os.environ, PYTHONPATH=str(self.root), REFERENCE_FILE=str(BASE / "results.json"),
                         PYTHONDONTWRITEBYTECODE="1")
        env.start()
        self.addCleanup(env.stop)

    def run_adapter(self):
        return em.extract(self.cut, self.job, self.out)

    def test_six_full_loop_file_replays(self):
        self.assertEqual(len(REFERENCE["fixtures"]), 6)
        reference = runpy.run_path(str(BASE / "run_solver.py"))
        for row in REFERENCE["fixtures"]:
            with self.subTest(board=row["id"]):
                self.cut, self.job = full_loop(row)
                result = self.run_adapter()
                self.assertEqual(result["status"], "extracted", result.get("reason"))
                sample, = result["samples"]
                self.assertEqual(sample["frequency_hz"], 100e6)
                self.assertAlmostEqual(sample["L_H"][0][0] * 1e9, row["pypeec_full_loop_nh"], places=6)
                self.assertTrue(result["warnings"])
                self.assertEqual(sample["K"], [[1.0]])
                # Capture the original pre-mesh deck without running a solver.
                spec, = [s for s in reference["FIXTURES"] if s["id"] == row["id"]]
                capture = Mock()
                capture.run_mesher_data.side_effect = StopIteration
                with patch.dict(sys.modules, pypeec=capture), self.assertRaises(StopIteration):
                    reference["solve_pypeec"](spec)
                original = capture.run_mesher_data.call_args.args[0]["data_voxelize"]
                actual = em.read(self.out / "geometry.json")["data_voxelize"]
                self.compare_mesh(original, actual)

    def compare_mesh(self, original, actual):
        # Compare the plane and track edges before rounding to nanometers.
        # A one-ulp difference can change which voxel centers lie inside.
        for expected, emitted in zip(original["geometry_shape"]["copper"], actual["geometry_shape"]["copper"]):
            if len(emitted["shape_layer"]) > 1:
                break  # The first via follows the last track.
            self.assertEqual(expected["shape_data"]["coord_shell"], emitted["shape_data"]["coord_shell"])

        def boxes(data, name):
            tags = [p["tag_layer"] for p in data["layer_stack"]]
            result = []
            for shape in data["geometry_shape"][name]:
                layers = tuple(tags.index(t) for t in shape["shape_layer"])
                xy = tuple((round(x * 1e9), round(y * 1e9)) for x, y in shape["shape_data"]["coord_shell"])
                result.append((layers, xy))
            return sorted(result)

        for key in ("dx", "dy", "dz", "cz"):
            self.assertAlmostEqual(original["param"][key], actual["param"][key])
        for key in ("xy_min", "xy_max"):
            for a, b in zip(original["param"][key], actual["param"][key]):
                self.assertAlmostEqual(a, b)
        self.assertEqual([p["n_layer"] for p in original["layer_stack"]],
                         [p["n_layer"] for p in actual["layer_stack"]])
        self.assertEqual(boxes(original, "src"), boxes(actual, "t0"))
        self.assertEqual(boxes(original, "sink"), boxes(actual, "t1"))
        copper = boxes(actual, "copper")
        # Item 558 retains the source pad inside the first track rectangle.
        copper.remove(((2,), ((9400000, 17400000), (10600000, 17400000),
                              (10600000, 18600000), (9400000, 18600000))))
        self.assertEqual(boxes(original, "copper"), copper)

    def test_limits_before_start(self):
        for key, value in (("path_length_nm", 80000000), ("frequencies_hz", [100, 1e9]),
                           ("capacitive", True), ("displacement_dominates", True), ("radiation", True)):
            with self.subTest(key=key):
                result = em.extract(self.cut, dict(self.job, **{key: value}), self.out)
                self.assertEqual(result["status"], "escalate")
                self.assertEqual(result["solvers"], ["palace", "openems"])
        del self.job["capacitive"]
        self.assertEqual(self.run_adapter()["status"], "escalate")
        self.assertFalse(self.out.exists())

    def test_folded_track_and_dielectric_limit(self):
        # A 90 mm trace folded into the original 40 mm box.
        for start, end in [([10000000, 18000000], [40000000, 18000000]),
                           ([40000000, 18000000], [40000000, 2000000]),
                           ([40000000, 2000000], [2000000, 2000000])]:
            self.cut["included"].append(len(self.cut["geometry"]))
            self.cut["geometry"].append(dict(self.cut["geometry"][1], start=start, end=end))
        report = self.run_adapter()
        self.assertEqual(report["status"], "escalate")
        self.assertIn("lambda/20", report["reason"])
        self.cut["stackup"][1]["dk"] = 1
        self.assertEqual(em.bounds(self.cut, self.job)["length_nm"], 90000000)

    def test_invalid_inputs(self):
        for key, value in (("frequencies_hz", []), ("frequencies_hz", [2, 1]), ("frequencies_hz", {}),
                           ("path_length_nm", math.nan), ("z_nm", 90000), ("xy_nm", 100000),
                           ("capacitance", True), ("rho_ohm_m", 0)):
            with self.subTest(key=key):
                report = em.extract(self.cut, dict(self.job, **{key: value}), self.out)
                self.assertEqual(report["status"], "unresolved")
        for key, value in (("units", "um"), ("included", [-1]), ("included", [0])):
            self.assertEqual(em.extract(dict(self.cut, **{key: value}), self.job, self.out)["status"], "unresolved")
        self.cut["request"]["ports"] *= 2
        self.assertIn("distinct", self.run_adapter()["reason"])

    def test_duplicate_geometry_and_copper_layers(self):
        self.cut["included"].append(1)
        for check in (em.bounds, em.geometry):
            with self.assertRaisesRegex(ValueError, "duplicate included index"):
                check(self.cut, self.job)
        self.cut["included"].pop()
        self.cut["stackup"].append(self.cut["stackup"][0].copy())
        with self.assertRaisesRegex(ValueError, "duplicate copper layer"):
            em.geometry(self.cut, self.job)

    def test_pad_dimensions_and_square_corners(self):
        pad = self.cut["geometry"][-1]
        for size in ([0, 1200000], [1200000, -1], [math.nan, 1200000]):
            with patch.dict(pad, size=size), self.assertRaisesRegex(ValueError, "positive finite"):
                em.geometry(self.cut, self.job)
        original, _, _ = em.geometry(self.cut, self.job)
        pad["corner_ratio"] = 0.25
        self.assertEqual(em.geometry(self.cut, self.job)[0], original)
        pad["shape"] = "roundrect"
        self.assertNotEqual(em.geometry(self.cut, self.job)[0], original)

    def test_via_dimensions_and_span(self):
        via = next(g for g in self.cut["geometry"] if g["kind"] == "via")
        for layers in ([], ["F.Cu"], ["F.Cu", "F.Cu"]):
            with patch.dict(via, layers=layers), self.assertRaisesRegex(ValueError, "via layers"):
                em.geometry(self.cut, self.job)
        for diameter in (0, math.nan, via["drill_nm"] - 1, via["drill_nm"]):
            with patch.dict(via, diameter_nm=diameter), self.assertRaises(ValueError):
                em.geometry(self.cut, self.job)
        self.cut["stackup"].extend([self.cut["stackup"][1].copy(), {"copper": "B.Cu", "thickness_nm": 35000}])
        via["layers"] = ["F.Cu", "B.Cu", "In1.Cu"]
        mesh, _, _ = em.geometry(self.cut, self.job)
        copper = mesh["data_voxelize"]["geometry_shape"]["copper"]
        self.assertIn(["z0", "z1", "z2", "z3", "z4"], [shape["shape_layer"] for shape in copper])

    def test_geometry(self):
        self.job["xy_nm"] = 20000
        self.cut["geometry"][1].update(kind="arc", mid=[13000000, 15000000])
        self.cut["geometry"][-1]["shape"] = "circle"
        self.cut["geometry"].append({"kind": "unknown"})
        mesh, pairs, warnings = em.geometry(self.cut, self.job)
        self.assertFalse(warnings)
        self.assertEqual(pairs, [["t0", "t1"]])
        data = mesh["data_voxelize"]
        self.assertEqual([p["n_layer"] for p in data["layer_stack"]], [1, 6, 1])
        copper = data["geometry_shape"]["copper"]
        self.assertGreater(len(copper), 10)
        self.assertEqual([s["shape_operation"] for s in copper[-2:]], ["sub", "sub"])
        self.assertEqual(copper[-1]["shape_layer"], ["z0", "z1", "z2"])
        self.cut["included"].append(len(self.cut["geometry"]) - 1)
        self.assertIn("unsupported geometry", self.run_adapter()["reason"])

    def test_branches(self):
        self.cut, self.job = two_branches()
        result = self.run_adapter()
        self.assertEqual(result["status"], "extracted", result.get("reason"))
        files = {p.name: p.read_bytes() for p in self.out.glob("*.json")}
        self.assertEqual(result, self.run_adapter())
        self.assertEqual(files, {p.name: p.read_bytes() for p in self.out.glob("*.json")})
        self.assertEqual([p["name"] for p in result["ports"]], ["buck_main", "C2"])
        for i, hz in enumerate(self.job["frequencies_hz"]):
            sample = result["samples"][i]
            self.assertAlmostEqual(sample["R_ohm"][1][1], 0.03)
            self.assertAlmostEqual(sample["R_ohm"][0][1], -0.002)
            self.assertAlmostEqual(sample["L_H"][0][0] * 1e9, 4)
            self.assertAlmostEqual(sample["L_H"][1][1] * 1e9, 9)
            self.assertAlmostEqual(sample["K"][0][1], -1 / 6)
            self.assertEqual(sample["K"][0][1], sample["K"][1][0])
            self.assertEqual([o["drive"] for o in sample["overlays"]], ["buck_main", "C2"])
            overlay = sample["overlays"][0]
            self.assertEqual(overlay["frequency_hz"], hz)
            self.assertEqual(overlay["unit"], "A/m^2")
            self.assertEqual(overlay["scale"], [0.0, 5.0])
            self.assertEqual(overlay["cells"], [[1, 1.0], [5, 5.0]])
            self.assertEqual(overlay["first_center_m"], [0.001, 0.001, 0.0])
        deck = em.read(self.out / "problem-1.json")
        self.assertEqual(deck["source_def"]["t1"]["source_type"], "current")
        self.assertEqual(deck["source_def"]["t3"]["source_type"], "voltage")

    def test_shared_return(self):
        second = copy.deepcopy(self.cut["request"]["ports"][0])
        second["name"] = "C2"
        second["signal"]["pad"]["ref"] = "C2"
        pad = copy.deepcopy(self.cut["geometry"][-2])
        pad["at"][0] += 2000000
        pad["pad"]["ref"] = "C2"
        self.cut["included"].append(len(self.cut["geometry"]))
        self.cut["geometry"].append(pad)
        self.cut["request"]["ports"].append(second)
        _, pairs, _ = em.geometry(self.cut, self.job)
        self.assertEqual(pairs, [["t0", "t1"], ["t2", "t1"]])
        deck = em.problem(pairs, 1, self.job)
        values = deck["sweep_solver"]["f0"]["param"]["source_val"]
        self.assertEqual(values["t0"]["I_re"], 0)
        self.assertEqual(values["t2"]["I_re"], 1)
        self.assertEqual(values["t1"]["V_re"], 0)

    def test_wrong_sweep_length(self):
        sample = {"hz": self.job["frequencies_hz"][0], "z": [[1, 1]], "overlay": {}}
        for drive in ([], [sample, sample]):
            with patch.object(em.subprocess, "run", return_value=Mock(returncode=0)), \
                    patch.object(em, "read", return_value=[drive]):
                report = self.run_adapter()
            self.assertEqual(report["status"], "unresolved")
            self.assertIn("sweep sample count", report["reason"])
            self.assertNotIn("samples", report)

    def test_incomplete_solver_output(self):
        for drives in ([], [[{"hz": 1, "z": []}]], [[{"hz": 2, "z": [[-1, 1]]}]],
                       [[{"hz": 2, "z": [[math.nan, 1]]}]]):
            with self.assertRaises(ValueError):
                em.matrices(drives, 2, 0, self.cut["request"]["ports"])
        init = {"n": [1, 1, 1], "d": [1, 1, 1], "c": [0, 0, 0], "idx_vc": [1]}
        for vectors in ([], [[1, 2, 3]]):
            with self.assertRaises(ValueError):
                em.overlay(init, {"field_values": {"J_c": vectors}}, 1)
        init["idx_vc"] = [0, 0]
        with self.assertRaisesRegex(ValueError, "duplicate"):
            em.overlay(init, {"field_values": {"J_c": [[1, 2, 3]] * 2}}, 1)

    def test_worker_and_errors(self):
        # Exercise the same worker in-process for line coverage, with the
        # replay module loaded only for this test.
        self.assertEqual(em.extract(self.cut, self.job, self.out, str(self.root / "absent"))["status"],
                         "unavailable")
        import types
        solver = types.ModuleType("pypeec")
        exec(REPLAY, solver.__dict__)
        with patch.dict(sys.modules, pypeec=solver):
            self.assertEqual(em.main(["--worker", str(self.out)]), 0)
            with patch.object(solver, "run_solver_data", return_value={"status": False}):
                with self.assertRaisesRegex(ValueError, "converge"):
                    em.solve_files(self.out, solver)
            for sweep in ({"f0": {}, "extra": {}}, {"f0": {"freq": 1}}):
                with patch.object(solver, "run_solver_data", return_value={"status": True, "data_sweep": sweep}):
                    with self.assertRaisesRegex(ValueError, "unexpected PyPEEC"):
                        em.solve_files(self.out, solver)
        self.module.write_text("raise ModuleNotFoundError('missing', name='pypeec')", encoding="utf8")
        report = self.run_adapter()
        self.assertEqual(report["status"], "unavailable")
        self.assertFalse((self.out / "response.json").exists())
        self.module.write_text("raise RuntimeError('broken environment')", encoding="utf8")
        report = self.run_adapter()
        self.assertEqual(report["status"], "unresolved")
        self.assertIn("broken environment", report["reason"])

    def test_cli(self):
        em.write(self.root / "cut.json", self.cut)
        em.write(self.root / "job.json", self.job)
        buf = io.StringIO()
        with contextlib.redirect_stdout(buf):
            self.assertEqual(em.main(["--em-solver", "pypeec", str(self.root / "cut.json"),
                                      str(self.root / "job.json")]), 0)
        self.assertEqual(json.loads(buf.getvalue())["status"], "extracted")
        (self.root / "job.json").write_text("{", encoding="utf8")
        with contextlib.redirect_stdout(io.StringIO()) as buf:
            self.assertEqual(em.main([str(self.root / "cut.json"), str(self.root / "job.json")]), 2)
        self.assertEqual(json.loads(buf.getvalue())["status"], "unresolved")


@unittest.skipUnless(os.environ.get("KR_PYPEEC_PYTHON"), "set KR_PYPEEC_PYTHON for the live solves")
class Live(unittest.TestCase):
    def test_full_loop(self):
        for row in REFERENCE["fixtures"]:
            with self.subTest(board=row["id"]), tempfile.TemporaryDirectory() as folder:
                cut, job = full_loop(row)
                result = em.extract(cut, job, Path(folder), os.environ["KR_PYPEEC_PYTHON"])
                self.assertEqual(result["status"], "extracted", result.get("reason"))
                nh = result["samples"][0]["L_H"][0][0] * 1e9
                self.assertLessEqual(abs(nh / row["pypeec_full_loop_nh"] - 1), 0.02)

    def test_two_branches(self):
        cut, job = two_branches()
        with tempfile.TemporaryDirectory() as folder:
            args = cut, job, Path(folder), os.environ["KR_PYPEEC_PYTHON"]
            result = em.extract(*args)
            self.assertEqual(result["status"], "extracted", result.get("reason"))
            self.assertEqual(result, em.extract(*args))
        self.assertEqual([s["frequency_hz"] for s in result["samples"]], job["frequencies_hz"])
        for sample in result["samples"]:
            for key in ("R_ohm", "L_H", "K"):
                matrix = sample[key]
                self.assertGreater(matrix[0][1], 0)
                self.assertTrue(math.isclose(matrix[0][1], matrix[1][0], rel_tol=0.001))
            self.assertLess(sample["K"][0][1], 1)
            a, b = sample["overlays"]
            self.assertEqual([a["drive"], b["drive"]], ["buck_main", "C2"])
            self.assertNotEqual(a["cells"], b["cells"])
            for field in (a, b):
                self.assertGreater(field["scale"][1], 0)
                self.assertEqual(field["scale"][1], max(value for _, value in field["cells"]))


if __name__ == "__main__":
    unittest.main()
