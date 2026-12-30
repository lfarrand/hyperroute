#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Offline AMR, dispersion, PROM and solver-boundary tests."""
import json
import math
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2]/"tools"))
import em3d_palace_amr as amr


def driven():
    return dict(Problem=dict(Type="Driven"), Model={}, Solver=dict(Driven=dict(FreqStep=.1)),
                Domains=dict(Materials=[dict(Attributes=[1])]), Boundaries=dict(PEC=dict(Attributes=[2, 3])))


class TestAmr(unittest.TestCase):
    @unittest.skipUnless(os.environ.get("KR_PALACE_LIVE") == "1", "Opt-in offline solver qualification")
    def test_live_driven_and_quadratic_mesh(self):
        from test_em3d_palace import fixture
        em = amr.em
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            for shape in ("coax", "via", "enclosure"):
                result = amr.mesh_curved(root/shape, shape, 1, 1, 0 if shape == "enclosure" else .5)
                self.assertEqual(result["status"], "pass", result)
            model = em.Model(fixture())
            (root/"model.geo").write_text(model.geo(1.6, (.24, 1.4)))
            em.invoke(["gmsh", "-3", "-nt", "1", "model.geo", "-o", "raw.msh"], root, 30)
            em.mesh(root, model)
            hz = [1e8, 3e8, 5e8, 7e8, 9e8]
            decks = [em.config(model, "Driven", hz, 50, j, 1) for j in (1, 2)]
            report = amr.run(root/"prom", root/"mesh.msh", decks, hz, tol=.34, max_its=1, adaptive_tol=.001)
            self.assertEqual(report["status"], "pass", report)
            self.assertLessEqual(report["max_holdout_error"], .005)

    def test_curvature(self):
        for shape in ("via", "coax", "enclosure"):
            geo = amr.curved_geo(shape, 2, 1, 0 if shape == "enclosure" else .5)
            self.assertIn("Cylinder", geo)
            self.assertIn("Mesh.ElementOrder = 2", geo)
            self.assertIn("Mesh.HighOrderOptimize = 2", geo)
            self.assertNotIn("\r", geo)
        with self.assertRaises(ValueError):
            amr.curved_geo("via", 1, 1, 1)

    def test_gmsh_boundary(self):
        def mesh(argv, folder, timeout, memory):
            self.assertEqual(argv[0], "gmsh")
            (folder/"mesh.msh").write_text("$Elements\n2\n1 9\n2 11\n$EndElements\n")
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)/"barrel"
            with patch.object(amr.shutil, "which", return_value=None):
                self.assertEqual(amr.mesh_curved(root, "via", 1, 1, .5)["status"], "unavailable")
            with patch.object(amr.shutil, "which", return_value="gmsh"), patch.object(amr.em, "invoke", mesh):
                self.assertEqual(amr.mesh_curved(root, "via", 1, 1, .5)["status"], "pass")
                self.assertEqual(amr.mesh_curved(root, "via", 1, 1, .5)["status"], "unresolved")

    def test_materials(self):
        ply = dict(dk=4, df=.01, reference_hz=1e9, low_hz=1e5, high_hz=1e12)
        metal = dict(sigma=5.8e7, radius_m=2e-6)
        for model in ("Hammerstad", "Groisse", "Huray"):
            result = amr.sampled_materials(driven(), 1e9, {1: ply}, {2: dict(metal, model=model)})
            self.assertEqual(result["Boundaries"]["PEC"]["Attributes"], [3])
            effective = result["Boundaries"]["Conductivity"][0]["Conductivity"]
            self.assertTrue(0 < effective < metal["sigma"])
            mat = result["Domains"]["Materials"][0]
            self.assertAlmostEqual(mat["LossTan"], .01)
            self.assertAlmostEqual(mat["Permittivity"], 4)
        self.assertLess(amr.dielectric(2e9, **ply)["Permittivity"], 4)
        self.assertNotIn("PEC", amr.sampled_materials(driven(), 1e9, {}, {2: metal, 3: metal})["Boundaries"])
        with self.assertRaises(ValueError):
            amr.conductivity(1e9, model="unknown", **metal)

    def test_caps(self):
        limits = dict(tol=.1, max_its=3, max_elements=100000, memory_mib=256)
        deck = driven()
        result = amr.config(deck, adaptive_tol=.001, **limits)
        self.assertEqual(result["Solver"]["Driven"]["AdaptiveTol"], .001)
        self.assertEqual(result["Model"]["Refinement"]["MaxIts"], 3)
        self.assertEqual(deck, driven())
        limits["memory_mib"] = 1
        with self.assertRaises(ValueError):
            amr.config(deck, **limits)

    def test_reference_lines_and_sharp_notch(self):
        for kind in ("microstrip", "coax", "pair", "stub"):
            amr.em.audit([(1e9, amr.reference(kind, 1e9))], 1e-10)
        self.assertAlmostEqual(abs(amr.reference("stub", 1e9)[0][1]), 1)
        self.assertLess(abs(amr.reference("microstrip", 1e9)[0][0]), .01)
        pair = amr.reference("pair", 1e9)
        self.assertAlmostEqual(abs(pair[2][0]-pair[2][1]), 1)
        grid = [1e9+i*1e6 for i in range(-5, 6)]
        samples = [(f, amr.reference("stub", f, q=10000)) for f in grid]
        training = [grid[0], grid[-1]]
        self.assertIn(1e9, amr.holdouts(samples, training))
        def check(discrete):
            return amr.verify([samples]*2, [.3, .01], .01, .001, training, discrete)
        self.assertEqual(check(samples)["status"], "pass")
        for missing in (None, samples[:5]+samples[6:]):
            self.assertEqual(check(missing)["status"], "unresolved")
        for error in (.004, .006, .03):
            altered = samples.copy()
            altered[5] = (1e9, [[error, 1-error], [1-error, error]])
            self.assertEqual(check(altered)["status"], "pass" if error < .005 else "unresolved")
        with self.assertRaises(ValueError):
            amr.holdouts(samples, grid)

    def test_convergence_is_complex_and_checks_every_entry(self):
        samples = [(1e9, [[.1, 0], [0, .2]])]
        for matrix in ([[.1, 0], [0, .2j]], [[.1, .01], [0, .2]], [[1.1, 0], [0, .2]],
                       [[.1, 0], [0, math.nan]]):
            report = amr.verify([samples, [(1e9, matrix)]], [.1, .01], .02, .01)
            self.assertEqual(report["status"], "unresolved")
        for norms in ([.1, .05], [.01], [0, math.nan]):
            self.assertEqual(amr.verify([samples]*2, norms, .02, .01)["status"], "unresolved")

    def test_runner(self):
        def solve(argv, root, *args):
            deck = json.loads((root/argv[-1]).read_text())
            folder = root/deck["Problem"]["Output"]
            for p, n in ((folder/"iteration1", 10), (folder, 20)):
                p.mkdir(parents=True, exist_ok=True)
                (p/"error-indicators.csv").write_text(" Norm, Maximum\n .001,.0001\n")
                amr.em.write_json(p/"palace.json", dict(Problem=dict(MeshElements=n)))
                (p/"port-S.csv").write_text(" f (GHz), |S[1][1]| (dB), arg(S[1][1]) (deg.)\n"
                                           "1,-20,0\n2,-21,1\n3,-20,2\n")
                if folder.name.startswith("check"):
                    f = deck["Solver"]["Driven"]["MinFreq"]
                    self.assertNotIn("AdaptiveTol", deck["Solver"]["Driven"])
                    self.assertEqual(deck["Solver"]["Driven"]["MaxFreq"], f)
                    header, *rows = (p/"port-S.csv").read_text().splitlines()
                    (p/"port-S.csv").write_text(header+"\n"+rows[int(f)-1]+"\n")
            return "Sampled frequencies (GHz): 1, 3\n"
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp)
            mesh = path/"mesh.msh"
            mesh.write_bytes(b"$Elements\n10\n")
            def run(name, **kwargs):
                return amr.run(path/name, mesh, [driven()], [1e9, 2e9, 3e9], **kwargs)
            with patch.object(amr.shutil, "which", return_value=None):
                self.assertEqual(run("missing")["status"], "unavailable")
            with patch.object(amr.shutil, "which", return_value="palace"), patch.object(amr.em, "invoke", solve):
                a = run("a", adaptive_tol=.001)
                self.assertEqual(a["status"], "pass")
                self.assertEqual(a, run("b", adaptive_tol=.001))
                self.assertEqual(run("c", max_elements=15)["status"], "unresolved")
                self.assertEqual(run("d")["status"], "pass")
                self.assertEqual(run("cap", max_elements=9)["status"], "unresolved")
                mesh.write_bytes(b"invalid")
                self.assertEqual(run("malformed")["status"], "unresolved")
                self.assertEqual((path/"a/drive1.json").read_bytes(), (path/"b/drive1.json").read_bytes())


if __name__ == "__main__":
    unittest.main()
