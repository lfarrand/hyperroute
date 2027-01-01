#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2027 Lee Farrand
"""Check the offline cavity solver. Set KR_PALACE_LIVE=1 for the FEM checks."""
import contextlib
import io
import json
import math
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import em3d_palace as em
import em3d_palace_eigenmode as eig


def reference(dk, a, b, c, n):
    """The field has one half wave along a and n along b. It is uniform along c."""
    k2 = (1/a)**2 + (n/b)**2
    f = 299792458/2 * math.sqrt(k2/dk)
    # Integrate tangential H squared over the six walls and divide by the volume integral.
    ratio = 2/c + 4*(1/a**3 + n**2/b**3)/k2
    skin_depth = 1/math.sqrt(math.pi*f*4e-7*math.pi*5.8e7)
    return f, 2/(skin_depth*ratio)


class Cavity(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.material = dict(Attributes=[1], Permittivity=4, LossTan=.0002)
        self.deck = eig.config(5e9, 2, [self.material], {2: 5.8e7, 3: 5.8e7})

    def files(self, folder):
        (folder/"eig.csv").write_text(
            "m,Re{f} (GHz),Im{f} (GHz),Error (Bkwd.)\n"
            "1,8,.004,0\n2,7,.0035,1e-7\n3,6,.003,1e-8\n4,5,0,0\n5,3,0,0\n0,-1e-10,0,inf\n")
        (folder/"domain-E.csv").write_text("m,p_elec[1]\n2,1\n3,1\n")
        (folder/"surface-Q.csv").write_text("m,p_surf[2],Q_surf[2],Q[3]\n2,.1,2000,4000\n3,.1,2000,4000\n")

    def test_selection_and_convergence(self):
        self.files(self.root)
        fine = eig.parse(self.root, self.deck)
        self.assertEqual(list(fine["modes"]), [3, 2])
        self.assertEqual(fine["rejected_dc"], [0])
        for mode in fine["modes"].values():
            self.assertEqual(mode["electric_participation"], {"1": 1})
            self.assertEqual(mode["dielectric_fraction"], {"1": .2})
            self.assertEqual(mode["conductor_fraction"], {"Q_surf[2]": .5, "Q[3]": .25})
            self.assertAlmostEqual(mode["unattributed_fraction"], .05)
        old = eig.parse(self.root, self.deck)
        report = eig.evaluate(old, fine, [("RF", 3e9, 3.1e9, 2)], expected=1)
        self.assertEqual(report["status"], "pass")
        self.assertEqual([m["index"] for m in report["modes"]], [3])
        self.assertEqual(report["modes"][0]["alerts"], [dict(band="RF", harmonic=2)])
        self.assertEqual(eig.evaluate(old, fine, expected=3)["status"], "unresolved")
        for key, value in (("frequency_hz", 6.02e9), ("unloaded_q", 1021), ("residual", 2e-6)):
            with patch.dict(old["modes"][3], {key: value}):
                result = eig.evaluate(old, fine)
                self.assertEqual(result["status"], "unresolved")
                self.assertEqual(result["modes"][0]["status"], "unresolved")
        with self.assertRaises(ValueError):
            eig.evaluate(old, fine, [("bad", 1, 2, 0)])

    def test_wall_power_and_interface_energy(self):
        self.files(self.root)
        self.deck = eig.config(5e9, 2, [self.material], {2: 5.8e7, 3: 5.8e7}, interfaces=[dict(Index=2)])
        path = self.root/"surface-F.csv"
        path.write_text("m,Φ_pow[2] (W),Φ_pow[3] (W)\n2,1,3\n3,2,2\n", encoding="utf-8")
        modes = eig.parse(self.root, self.deck)["modes"]
        self.assertEqual(modes[2]["interface"]["p_surf[2]"], .1)
        self.assertEqual(modes[2]["conductor_source"], "surface-F.csv")
        self.assertAlmostEqual(modes[2]["conductor_fraction"]["3"], .6)
        self.assertEqual(modes[3]["conductor_fraction"], {"2": .4, "3": .4})
        path.write_text("m,Φ_pow[2] (W),Φ_pow[3] (W)\n3,1,-1\n", encoding="utf-8")
        with self.assertRaises(ValueError):
            eig.parse(self.root, self.deck)

    def test_mesh_and_solver_failures(self):
        self.files(self.root)
        level = eig.parse(self.root, self.deck)
        with patch.object(eig.shutil, "which", return_value="tool"), patch.object(em, "invoke"):
            with patch.object(eig, "solve_level", return_value=(level, 5)):
                report = eig.run(self.root/"same", self.deck, ["a", "b"])
                self.assertEqual(report["status"], "unresolved")
                self.assertIn("refine", report["diagnostic"])
            with patch.object(eig, "solve_level", side_effect=ValueError("Solver did not converge")):
                report = eig.run(self.root/"failed", self.deck, ["a", "b"])
                self.assertEqual(report["status"], "unresolved")
                self.assertEqual(report["modes"], [])

    def test_bad_tables(self):
        self.files(self.root)
        for data in ("m,p_elec[1]\n3,.4\n", "m,p_elec[1]\n3,1\n3,1\n", "m,m\n", "m\n3.5\n"):
            (self.root/"domain-E.csv").write_text(data)
            with self.assertRaises(ValueError):
                eig.parse(self.root, self.deck)

    def cli(self, *args):
        stream = io.StringIO()
        with contextlib.redirect_stdout(stream):
            code = em.main(["--mode", "Eigenmode", "--output", str(self.root/"out"), *args])
        report = json.loads((self.root/"out/eigenmode.json").read_bytes())
        self.assertEqual(report, json.loads(stream.getvalue()))
        return code, report

    def test_no_palace(self):
        with patch.object(eig.shutil, "which", side_effect=["gmsh", None]):
            code, report = self.cli("--slice-grid", "3")
        self.assertEqual(code, 2)
        self.assertEqual(report["status"], "unavailable")
        self.assertFalse(report["modes"])

    def test_custom_geometry(self):
        model = self.root/"model.json"
        em.write_json(model, dict(coarse_geo="a.geo", fine_geo="b.geo", materials=[self.material],
                                  walls={"2": 5.8e7}, probes_mm=[[3, 4, 5]]))
        for name, size in (("a.geo", 5), ("b.geo", 4)):
            (self.root/name).write_text(eig.cavity_geo("box", size))

        def solve(argv, cwd, *unused):
            if argv[0] != "palace":
                return
            deck = json.loads((cwd/"palace.json").read_bytes())
            self.assertEqual(deck["Solver"]["Eigenmode"]["Target"], 5)
            self.assertIn("Box(1)", (cwd/"model.geo").read_text())
            folder = cwd/"eig"
            folder.mkdir()
            self.files(folder)
            em.write_json(folder/"palace.json", dict(Problem=dict(MeshElements=10 if cwd.name == "fine" else 5)))
            for key in ("E", "B"):
                columns = [part+"{"+key+"_"+axis+"[1]}" for axis in "xyz" for part in ("Re", "Im")]
                (folder/f"probe-{key}.csv").write_text("m,"+",".join(columns)+"\n3,0,4,0,0,0,0\n")

        with patch.object(eig.shutil, "which", return_value="tool"), patch.object(em, "invoke", solve):
            code, report = self.cli("--model", str(model), "--f-min-hz", "5e9", "--count", "1")
        self.assertEqual(code, 0, report)
        self.assertEqual(report["mesh_elements"], [5, 10])
        point = report["modes"][0]["slice"][0]
        self.assertEqual(point["xyz_mm"], [3, 4, 5])
        self.assertEqual(point["E"][0], [1, 0])
        self.assertAlmostEqual(point["H"][0][0], 1)
        with self.assertRaises(SystemExit), contextlib.redirect_stderr(io.StringIO()):
            self.cli("--model", str(model), "--slice-grid", "1")

    def test_extra_poles(self):
        def solve(argv, cwd, *unused):
            deck = json.loads((cwd/argv[-1]).read_bytes())
            count = deck["Solver"]["Eigenmode"]["N"]
            folder = cwd/deck["Problem"]["Output"]
            folder.mkdir()
            self.files(folder)
            if count == 2:
                (folder/"eig.csv").write_text("m,Re{f} (GHz),Im{f} (GHz)\n1,0,0\n2,7,.0035\n")
            else:
                self.assertEqual(count, 3)
                em.write_json(folder/"palace.json", dict(Problem=dict(MeshElements=42)))

        with patch.object(em, "invoke", solve):
            level, elements = eig.solve_level(self.root, self.deck, 20, 1024)
        self.assertEqual(elements, 42)
        self.assertEqual(list(level["modes"]), [3, 2])
        self.assertEqual(self.deck["Solver"]["Eigenmode"]["N"], 2)

    def test_grid_files(self):
        (self.root/"out/fine").mkdir(parents=True)
        points = [dict(xyz_mm=p, E=[[0, 1], [0, 0], [0, 0]], H=[[0, 0], [.3, .4], [0, 0]])
                  for p in eig.slice_grid("box", 2)]
        result = dict(status="pass", modes=[dict(index=2, frequency_hz=6e9, slice=points)])
        with patch.object(eig, "run", return_value=result):
            code, report = self.cli("--slice-grid", "2")
        self.assertEqual(code, 0)
        self.assertEqual(len(report["fields"]), 2)
        for field, value in zip(report["fields"], (1, .5)):
            data = json.loads((self.root/"out"/field["path"]).read_bytes())
            self.assertEqual(data["axes_mm"]["z"], [10, 30])
            self.assertEqual(data["values"], [value]*8)

    def test_slices(self):
        for shape in ("box", "shield", "siw"):
            grid = eig.slice_grid(shape, 4)
            self.assertEqual(len(grid), 32)
            self.assertLess(grid[0][0], grid[1][0])
            self.assertLess(grid[0][2], grid[16][2])
        with self.assertRaises(ValueError):
            eig.slice_grid("box", 0)

    @unittest.skipUnless(os.environ.get("KR_PALACE_LIVE") == "1", "Needs Palace and Gmsh")
    def test_live_rectangles(self):
        for dk in (1, 4):
            deck = eig.config(2e9, 4, [dict(Attributes=[1], Permittivity=dk)], {2: 5.8e7},
                              eig.slice_grid("box", 4))
            report = eig.run(self.root/str(dk), deck, [eig.cavity_geo("box", s) for s in (5, 4)])
            self.assertEqual(report["status"], "pass", report.get("diagnostic"))
            # TE011 is between TE101 and TE102.
            for index, dimensions in [(0, (.030, .040, .019, 1)), (2, (.030, .040, .019, 2)),
                                      (3, (.030, .019, .040, 1))]:
                f, q = reference(dk, *dimensions)
                mode = report["modes"][index]
                self.assertLess(abs(mode["frequency_hz"]/f-1), .002)
                self.assertLess(abs(mode["unloaded_q"]/q-1), .02)
                self.assertEqual(mode["conductor_fraction"], {"2": 1})
                self.assertEqual(len(mode["slice"]), 32)
                for field in ("E", "H"):
                    peak = max(math.hypot(*(v for pair in p[field] for v in pair)) for p in mode["slice"])
                    self.assertAlmostEqual(peak, 1)


if __name__ == "__main__":
    unittest.main()
