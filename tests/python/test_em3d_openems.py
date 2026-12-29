# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Exercise the file boundary with test doubles and with a local solver when available."""

from contextlib import nullcontext, redirect_stdout, redirect_stderr
import hashlib
import io
import json
import math
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import em3d_openems as em


def fixture(pad=False):
    """12 mm line, 1 mm width over 0.5 mm FR4. Both ports use a solid ground pad."""
    box = [0, 0, 16_000_000, 6_000_000]
    geometry = [dict(kind="segment", layer="F.Cu", net="SIG", width_nm=1_000_000,
                     start=[2_000_000, 3_000_000], end=[14_000_000, 3_000_000])]
    ports = []
    for ref, x in (("J1", 2_000_000), ("J2", 14_000_000)):
        port = dict(name=ref)
        for key, layer, net, number in (("signal", "F.Cu", "SIG", "1"), ("return", "B.Cu", "GND", "2")):
            contact = dict(ref=ref, number=number)
            geometry.append(dict(kind="pad", type="smd", shape="rect", pad=contact, layers=[layer],
                                 net=net, at=[x, 3_000_000], size=[500_000, 1_000_000], corner_ratio=0,
                                 drill=[0, 0], offset=[0, 0], rotation_deg=0))
            port[key] = dict(pad=contact, layer=layer, net=net)
        ports.append(port)
    if pad:
        geometry.append(dict(geometry[1], pad=dict(ref="U1", number="1"), at=[8_000_000, 3_000_000],
                             size=[2_000_000, 2_000_000], shape="roundrect", corner_ratio=.15))
    ring = [[0, 0], [box[2], 0], box[2:], [0, box[3]]]
    geometry.append(dict(kind="zone", net="GND", outline=ring, cutouts=[],
                         fills=[dict(layer="B.Cu", island=False, points=ring)]))
    for i, g in enumerate(geometry):
        g["uuid"] = str(i)
    request = dict(box_nm=box, pads=[], margin_nm=0, boundary_padding_nm=2_000_000,
                   plating_nm=20_000, ports=ports)
    stackup = [dict(copper="F.Cu", thickness_nm=35_000),
               dict(dielectric="core", material="FR4", height_nm=500_000, dk=4.1, df=.012),
               dict(copper="B.Cu", thickness_nm=35_000)]
    return dict(schema="kr.em3d.cutout", schema_version=1, units="nm", y_axis="down",
                request=request, clip_nm=box, stackup=stackup, geometry=geometry,
                included=list(range(len(geometry))), excluded=[], excluded_nets=[],
                board_sha256=hashlib.sha256(b"synthetic line").hexdigest(),
                request_sha256=hashlib.sha256(json.dumps(request).encode()).hexdigest())


# The child imports these temporary test modules. Run the real generated script,
# including its drive selection, wave normalization and file writes.
ARRAY = """
import math
pi = math.pi
class Array(list):
    def tolist(self): return list(self)
    @property
    def T(self): return list(zip(*self))
def array(x, dtype=None): return Array(x)
"""

CSX = """
class ContinuousStructure:
    def GetGrid(self): return self
    def SetDeltaUnit(self, unit): assert unit == 1e-9
    def AddLine(self, axis, lines): assert lines == sorted(set(lines))
    def AddMetal(self, name): return self
    def AddMaterial(self, name): return self
    def SetMaterialProperty(self, epsilon, kappa): assert epsilon > 1 and kappa >= 0
    def AddBox(self, start, stop, priority): assert start[2] < stop[2]
    def AddLinPoly(self, points, axis, top, length, priority):
        assert len(points) == 2 and axis == 2 and length > 0
    def AddCylinder(self, a, b, r, priority): assert r > 0 and a[2] < b[2]
"""

SOLVER = """
import cmath, json, math, os
from pathlib import Path
__version__ = 'test'
mode = os.environ.get("TEST_EM", "")
model = json.loads(Path("model.json").read_bytes())
class Wave(list):
    def __truediv__(self, incident):
        return [v/incident for v in self]

class Port:
    def __init__(self, active):
        self.active = active
    def CalcPort(self, folder, freq, ref_impedance):
        assert ref_impedance == 50
        self.uf_inc = 2 if self.active else 0
        self.uf_ref = Wave()
        # Matched line with small loss and an optional shunt capacitance at its center.
        pad = any(len(g.get("points", [])) == 36 for g in model["shapes"])
        for f in freq:
            y = 2j*math.pi*f*50*(0.2e-12 if pad else 0)
            r = -y/(2+y)
            t = 2/(2+y)
            wave = .995*cmath.exp(-2j*math.pi*f*71e-12)*(r if self.active else t)
            if mode == "active": wave = .6
            if mode == "drift" and Path.cwd().name == "fine": wave = .2 if self.active else .7
            self.uf_ref.append(2*wave)

class openEMS:
    def __init__(self, NrTS, EndCriteria):
        assert NrTS > 0 and 0 < EndCriteria < 1
        self.active = []
    def SetGaussExcite(self, f0, fc): assert f0 == 0 and fc > 0
    def SetBoundaryCond(self, bc): assert bc == ["PML_4"]*6
    def SetCSX(self, csx): self.csx = csx
    def AddLumpedPort(self, i, r, start, stop, direction, excite, priority):
        assert r == 50 and start[2] > stop[2] and direction == "z"
        if excite: self.active.append(i-1)
        return Port(excite)
    def SetEndCriteria(self, limit):
        self.limit = limit
    def Write2XML(self, filename):
        assert self.active == [int(Path(filename).parent.name.split("-")[1])]
        if mode == "crash": raise RuntimeError("field error")
        final = Path(filename).stem == "final"
        # The mock executable is Python. Give it a program that checks the
        # command line and emits a solver log with no progress messages.
        log = [
            " | openEMS 64bit -- version test",
            "openEMS - fixed number of threads: " + str(model["threads"]),
            "FDTD simulation size: " + "x".join(str(len(g)) for g in model["lines_nm"])
            + " --> " + str(math.prod(map(len, model["lines_nm"]))) + " FDTD cells",
            "FDTD timestep is: 1.23e-13 s",
            "Excitation signal length is: 800 timesteps ( 1e-9 s )",
            "Exact-endcriteria: evaluating the end criteria every 50 timestep(s)",
        ]
        step = 990 if final else 900
        decay = (10 if mode == "rise" else 95) if final else 25
        if mode != "truncated":
            log.append(f"RunFDTD: end-criteria of -{-10*math.log10(self.limit)}dB reached after "
                       f"{step} timesteps (-{decay}dB)")
        flags = ["--numThreads=" + str(model["threads"]), "--exact-endcriteria"]
        Path(filename).write_text("import sys\\nassert sys.argv[1:] == " + repr(flags)
                                  + "\\nprint(" + repr("\\n".join(log)) + ")\\n")
        return True
"""


class Adapter(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.input = self.root / "input.json"
        self.count = 0
        self.modules = self.root / "modules"
        self.modules.mkdir()
        for name, source in (("numpy", ARRAY), ("CSXCAD", CSX), ("openEMS", SOLVER)):
            (self.modules / (name+".py")).write_text(source, encoding="utf-8")

    def invoke(self, cut, *flags, mode="", live=False):
        self.count += 1
        self.out = self.root / str(self.count)
        self.input.write_text(json.dumps(cut), encoding="utf-8")
        env = {} if live else dict(PYTHONPATH=str(self.modules), TEST_EM=mode)
        binary = nullcontext() if live else mock.patch.object(em.shutil, "which", return_value=sys.executable)
        with binary, mock.patch.dict(os.environ, env), redirect_stdout(io.StringIO()) as output:
            rc = em.main([str(self.input), str(self.out), "--em-solver", "openems", *flags])
        report = json.loads(output.getvalue())
        self.assertEqual(report, json.loads((self.out / "run.json").read_bytes()))
        self.assertEqual(rc, 0 if report["verdict"] in ("pass", "prepared") else 2)
        return report

    def check_line(self, result, pad):
        self.assertEqual(result["verdict"], "pass", result["diagnostics"])
        self.assertLessEqual(result["relative_delta"], .05)
        self.assertGreater(result["fine"]["elements"], result["coarse"]["elements"])
        # Quasi-static microstrip approximation, w/h = 2.
        effective = (4.1+1)/2 + (4.1-1)/(2*math.sqrt(7))
        z0 = 120*math.pi/(math.sqrt(effective)*(2+1.393+.667*math.log(2+1.444)))
        for name in ("coarse", "fine"):
            level = result[name]
            self.assertLessEqual(level["end_energy_fraction"], result["max_end_energy_fraction"])
            self.assertLessEqual(level["max_sigma_upper"], 1.01)
            self.assertLessEqual(level["max_reciprocity_error"], .01)
            self.assertGreater(level["dt_s"], 0)
            self.assertEqual(level["threads"], result["threads"])
            self.assertEqual(level["elements"], math.prod(level["cells_xyz"]))
            self.assertEqual(level["estimated_bytes"], 256*level["elements"])
            for start, end in level["energy_endpoints"]:
                self.assertGreaterEqual(start["step"], start["pulse_steps"])
                self.assertGreater(end["step"], start["step"])
                self.assertGreater(end["decay_db"] - start["decay_db"], 50)
            folder = self.out / name
            touch = (folder / "ports.s2p").read_text().splitlines()
            self.assertEqual(touch[0], "# Hz S RI R 50")
            self.assertEqual(len(touch), 65)
            rl = json.loads((folder / "rl.json").read_bytes())
            sample = rl["samples"][0]
            self.assertEqual(rl["schema_version"], 1)
            self.assertEqual(len(sample["r_ohm"]), 2)
            self.assertAlmostEqual(sample["x_ohm"][0][0], math.tau*sample["hz"]*sample["l_h"][0][0])
            loss = sample["return_loss_db"][0]
            self.assertTrue(loss is None or loss > 15)
            tdr = json.loads((folder / "tdr.json").read_bytes())
            trace = tdr["time_s_impedance_ohm"][0]
            self.assertEqual(len(trace), 129)
            self.assertAlmostEqual(trace[0][1], z0, delta=5)
            if pad:
                self.assertLess(min(z for t, z in trace), 49)
            else:
                self.assertAlmostEqual(level["metric"], z0, delta=5)

    def test_line_and_pad(self):
        for pad in (False, True):
            result = self.invoke(fixture(pad), "--tdr", "--threads", "2")
            self.check_line(result, pad)
            self.assertEqual(result["solver_version"], "openEMS test")
            self.assertEqual(result["license"], "GPL-3.0")
            self.assertAlmostEqual(result["coarse"]["end_energy_fraction"], 1e-7, places=12)
            self.assertEqual(result["threads"], 2)
            self.assertEqual(result["relative_delta"], 0)
            if pad:
                last = json.loads((self.out / "fine/rl.json").read_bytes())["samples"][-1]
                y = math.tau * 10e9 * 50 * .2e-12
                self.assertAlmostEqual(last["return_loss_db"][0], -20*math.log10(.995*y/math.hypot(2, y)))
            else:
                self.assertAlmostEqual(result["fine"]["metric"], 50)

    def test_live_if_installed(self):
        line = self.invoke(fixture(), "--tdr", live=True)
        if line["verdict"] == "unavailable":
            self.skipTest(line["diagnostics"][0])
        self.check_line(line, False)
        self.check_line(self.invoke(fixture(True), "--tdr", live=True), True)

    def test_missing_executable(self):
        with mock.patch.dict(os.environ, {"PATH": ""}), \
                mock.patch.object(em.subprocess, "run", side_effect=AssertionError):
            result = self.invoke(fixture(), live=True)
        self.assertEqual(result["verdict"], "unavailable")
        self.assertIn("PATH", result["diagnostics"][0])

    def test_unavailable(self):
        result = self.invoke(fixture(), "--python", str(self.root / "missing"))
        self.assertEqual(result["verdict"], "unavailable")
        (self.modules / "CSXCAD.py").write_text("raise ImportError('missing CSXCAD')")
        result = self.invoke(fixture())
        self.assertEqual(result["verdict"], "unavailable")
        self.assertIn("missing CSXCAD", result["diagnostics"][0])
        self.assertFalse((self.out / "fine/rl.json").exists())

    def test_empty_probe_output(self):
        with mock.patch.object(em.subprocess, "run", return_value=mock.Mock(returncode=0, stdout=b"")):
            result = self.invoke(fixture())
        self.assertEqual(result["verdict"], "unresolved")
        self.assertEqual(result["diagnostics"], ["probe: missing solver version"])

    def test_deterministic_grids_and_clipping(self):
        cut = fixture()
        cut["geometry"][0]["start"][0] = -500_000
        cut["excluded"] = [0]
        cut["geometry"].append(dict(kind="via", net="GND", uuid="v", at=[5_000_000, 1_000_000],
                                    layers=["F.Cu", "B.Cu"], diameter_nm=500_000, drill_nm=300_000))
        cut["included"].append(len(cut["geometry"])-1)
        cut["geometry"].append(dict(kind="arc"))
        first = self.invoke(cut, "--prepare")
        self.assertEqual(first["verdict"], "prepared", first["diagnostics"])
        previous = self.out
        self.assertEqual(self.invoke(cut, "--prepare"), first)
        for stage in ("coarse", "fine"):
            for file in ("model.json", "solve.py"):
                self.assertEqual((previous/stage/file).read_bytes(), (self.out/stage/file).read_bytes())
            model = json.loads((self.out/stage/"model.json").read_bytes())
            self.assertEqual(min(p[0] for p in model["shapes"][0]["points"]), 0)
            self.assertIn(5_170_000, model["lines_nm"][0])
            self.assertEqual(first[stage]["cells_xyz"], list(map(len, model["lines_nm"])))
            self.assertEqual(first[stage]["elements"], math.prod(first[stage]["cells_xyz"]))
            self.assertGreater(first[stage]["estimated_dt_s"], 0)
            for axis in model["lines_nm"]:
                widths = [b-a for a, b in zip(axis, axis[1:])]
                self.assertGreater(min(widths), 0)
                self.assertLessEqual(max(max(x/y, y/x) for x, y in zip(widths, widths[1:])), 2.000001)
        self.assertEqual(self.invoke(cut)["verdict"], "pass")

    def test_caps_and_limits_before_probe(self):
        for key, value in (("--max-cells", "8"), ("--max-mib", "1"), ("--pitch-nm", "1"),
                           ("--bins", "0"), ("--end-energy", "nan"), ("--scattering-tolerance", "1")):
            with mock.patch.object(em.subprocess, "run", side_effect=AssertionError):
                result = self.invoke(fixture(), key, value)
            self.assertEqual(result["verdict"], "unresolved")
            self.assertRegex(result["diagnostics"][0], "cap|limits")
        with redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
            em.main([str(self.input), str(self.out)])

    def test_preflight_and_fine_grid_cap(self):
        with mock.patch.object(em, "grade", side_effect=AssertionError):
            result = self.invoke(fixture(), "--pitch-nm", "1")
        self.assertIn("at least", result["diagnostics"][0])
        first = self.invoke(fixture(), "--prepare")
        with mock.patch.object(em.subprocess, "run", side_effect=AssertionError):
            result = self.invoke(fixture(), "--max-cells", str(first["coarse"]["elements"]))
        self.assertEqual(result["verdict"], "unresolved")
        self.assertIn("fine:", result["diagnostics"][0])
        self.assertIn("cap", result["diagnostics"][0])

    def test_boundary_cells_count_against_both_caps(self):
        prepared = self.invoke(fixture(), "--prepare")
        size = prepared["fine"]["elements"]
        with mock.patch.object(em.subprocess, "run", side_effect=AssertionError):
            for flag, limit in (("--max-cells", size-1), ("--max-mib", (size-1)//4096)):
                result = self.invoke(fixture(), flag, str(limit))
                self.assertEqual(result["verdict"], "unresolved")
                self.assertRegex(result["diagnostics"][0], "fine: .*cap")
        self.assertEqual(self.invoke(fixture(), "--prepare", "--max-cells", str(size))["verdict"],
                         "prepared")

    def test_solver_failures(self):
        for mode, message in (("active", "passivity"), ("rise", "energy rose"),
                              ("drift", "relative delta"), ("crash", "field error"),
                              ("truncated", "missing fixed-step energy")):
            result = self.invoke(fixture(), mode=mode)
            self.assertEqual(result["verdict"], "unresolved")
            self.assertIn(message, result["diagnostics"][0])
            if mode == "rise":
                self.assertFalse((self.out/"fine/drive-0").exists())

    def test_reject_inconsistent_child_results(self):
        original = json.loads
        for key, value, diagnostic in (("solver_version", "changed", "version"),
                                       ("ports", [], "port order"),
                                       ("frequencies_hz", [1], "frequency grid"),
                                       ("s", [[]], "dimensions")):
            def altered(data):
                result = original(data)
                if "drive" in result:
                    result[key] = value
                return result

            with mock.patch.object(em.json, "loads", altered):
                report = self.invoke(fixture())
            self.assertEqual(report["verdict"], "unresolved")
            self.assertIn(diagnostic, report["diagnostics"][0])

    def test_negative_pad_drill(self):
        cut = fixture(pad=True)
        cut["geometry"][-2]["drill"] = [-100_000, -100_000]
        result = self.invoke(cut, "--prepare")
        self.assertEqual(result["verdict"], "unresolved")
        self.assertEqual(result["diagnostics"], ["cutout: invalid drill"])
        self.assertFalse((self.out / "coarse/model.json").exists())

    def test_non_plated_hole_has_no_copper(self):
        cut = fixture()
        original = em.geometry(cut)[0]["shapes"]
        at = [8_000_000, 1_000_000]
        cut["included"].append(len(cut["geometry"]))
        cut["geometry"].append(dict(cut["geometry"][1], type="np_thru_hole", at=at,
                                    size=[0, 0], drill=[1_000_000, 1_000_000]))
        result = self.invoke(cut, "--prepare")
        self.assertEqual(result["verdict"], "prepared", result["diagnostics"])
        for level in ("coarse", "fine"):
            model = json.loads((self.out / level / "model.json").read_bytes())
            hole = dict(at=at, radius=500_000, z=[0, 570_000], hole=True)
            self.assertEqual(model["shapes"], original + [hole])

    def test_malformed_geometry(self):
        cut = fixture()
        cut["geometry"][-1]["fills"][0]["points"] = []
        self.assertIn("zone fill", self.invoke(cut)["diagnostics"][0])
        cut = fixture()
        cut["included"].append(0)
        self.assertIn("duplicate", self.invoke(cut)["diagnostics"][0])
        cut = fixture()
        cut["geometry"][1]["at"][0] = -1
        self.assertIn("outside", self.invoke(cut)["diagnostics"][0])
        cut["stackup"][1]["dk"] = math.inf
        self.assertEqual(self.invoke(cut)["verdict"], "unresolved")

    def test_bad_cutout_and_side_launch(self):
        cut = fixture()
        g = cut["geometry"][2]
        g.update(layers=["F.Cu"], at=[2_000_000, 1_000_000])
        cut["request"]["ports"][0]["return"]["layer"] = "F.Cu"
        port = em.geometry(cut)[0]["ports"][0]
        self.assertEqual(port["direction"], "y")
        self.assertEqual(port["start"], [2_000_000, 1_500_000, 0])
        g["at"][0] += 1
        self.assertIn("Cartesian", self.invoke(cut)["diagnostics"][0])
        cut["geometry"][0]["kind"] = "arc"
        self.assertIn("unsupported", self.invoke(cut)["diagnostics"][0])
        cut["schema_version"] = 2
        self.assertIn("cutout v1", self.invoke(cut)["diagnostics"][0])

    def test_solver_metadata_and_pulse_end(self):
        log = """ | openEMS 64bit -- version test
openEMS - fixed number of threads: 2
FDTD simulation size: 8x9x10 --> 720 FDTD cells
FDTD timestep is: 1e-13 s
Excitation signal length is: 800 timesteps
Exact-endcriteria: evaluating the end criteria every 50 timestep(s)
RunFDTD: end-criteria of -3.9794dB reached after 900 timesteps (-7.33294dB)"""
        level = dict(cells_xyz=[8, 9, 10], elements=720)
        reading = em.endpoint(log, level, 2)
        self.assertEqual(reading, dict(pulse_steps=800, step=900, decay_db=7.33))
        self.assertEqual(level["dt_s"], 1e-13)
        for old, new, error in (("8x9", "9x8", "grid"), ("720", "721", "grid"),
                                ("1e-13", "0", "timestep"), ("1e-13", "2e-13", "timestep"),
                                ("threads: 2", "threads: 1", "thread count"),
                                ("version test", "version other", "binary version"),
                                ("900", "700", "pulse end"), ("Exact-endcriteria", "", "fixed-step")):
            with self.assertRaisesRegex(ValueError, error):
                em.endpoint(log.replace(old, new), level, 2)

    def test_energy_evidence(self):
        reference = dict(pulse_steps=5, step=6, decay_db=20)
        for change in (dict(step=6), dict(pulse_steps=4), dict(decay_db=22), dict(decay_db=1e9)):
            with self.assertRaises(ValueError):
                em.energy([reference, {**reference, "step": 9, "decay_db": 80, **change}], 1e-5)

    def test_singular_matched_input_despite_invertible_impedance_matrix(self):
        job = dict(ports=["a", "b"], frequencies_hz=[1., 2.], cutout_sha256="abc")
        matrices = [[[0, 0], [0, 0]], [[1, .005j], [.005j, 0]]]
        with self.assertRaisesRegex(ValueError, "singular input impedance"):
            em.extract(self.root, job, matrices, {}, .01, False)
        self.assertFalse((self.root / "ports.s2p").exists())

    def test_matrix_checks_and_touchstone_order(self):
        self.assertAlmostEqual(em.spectral_bound([[.6, .6j], [.6j, -.6]]), 1.2)
        self.assertEqual(em.impedance([[.5j]]), [[30+40j]])
        with self.assertRaisesRegex(ValueError, "singular"):
            em.impedance([[1]])
        job = dict(ports=["a", "b"], frequencies_hz=[1.], cutout_sha256="abc")
        with self.assertRaisesRegex(ValueError, "reciprocity"):
            em.extract(self.root, job, [[[0, .2], [.1, 0]]], {}, .01, False)
        em.extract(self.root, job, [[[0, .2j], [.19j, 0]]], {}, .02, False)
        row = (self.root / "ports.s2p").read_text().splitlines()[1]
        self.assertEqual(list(map(float, row.split())), [1, 0, 0, 0, .19, 0, .2, 0, 0])
        with self.assertRaisesRegex(ValueError, "negative"):
            em.extract(self.root, dict(job, ports=["a"]), [[[-1.001]]], {}, .01, False)


if __name__ == "__main__":
    unittest.main()
