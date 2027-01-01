#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Offline AMR, dispersion, PROM and solver-boundary tests."""
import cmath
import copy
import json
import math
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2]/"tools"))
import em3d_palace_amr as amr


def driven():
    return dict(Problem=dict(Type="Driven"), Model={}, Solver=dict(Driven=dict(FreqStep=.1)),
                Domains=dict(Materials=[dict(Attributes=[1])]), Boundaries=dict(PEC=dict(Attributes=[2, 3])))


def msh(order=1, count=10):
    triangle, tetra = (2, 4) if order == 1 else (9, 11)
    return (f"$MeshFormat\n2.2 0 8\n$EndMeshFormat\n$Elements\n{count+1}\n1 {triangle}\n"
            + "".join(f"{i+2} {tetra}\n" for i in range(count))+"$EndElements\n")


def line_decks(root, hz, pair=False):
    from test_em3d_palace import fixture
    data = fixture(pair)
    if pair:
        # Mirror the two diagonal terminals to expose both ends of both strips.
        for i, port in enumerate(copy.deepcopy(data["request"]["ports"]), 3):
            port["name"] = f"P{i}"
            for end in ("signal", "return"):
                old = port[end]["pad"]
                pad = copy.deepcopy(next(g for g in data["geometry"] if g.get("pad") == old))
                pad["at"][0] = 4000000-pad["at"][0]
                pad["pad"]["ref"] = f"J{i}"
                port[end]["pad"] = pad["pad"]
                pad["uuid"] = str(len(data["geometry"]))
                data["included"].append(len(data["geometry"]))
                data["geometry"].append(pad)
            data["request"]["ports"].append(port)
    model = amr.em.Model(data)
    (root/"model.geo").write_text(model.geo(1.6, (.24, 1.4)))
    amr.em.invoke(["gmsh", "-3", "-nt", "1", "model.geo", "-o", "raw.msh"], root, 60)
    amr.em.mesh(root, model)
    return [amr.em.config(model, "Driven", hz, 50, j, 1) for j in range(1, len(model.ports)+1)]


def read_matrix(folder, hz, n):
    return amr.assemble(hz, [amr.column(folder, hz, j, n) for j in range(1, n+1)])


@unittest.skipUnless(os.environ.get("KR_PALACE_LIVE") == "1", "Opt-in offline solver qualification")
class TestPalaceLive(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)

    def test_line_and_pair_against_uniform(self):
        for pair in (False, True):
            root = self.root/("pair" if pair else "line")
            root.mkdir()
            hz = [1e8, 5e8]
            decks = line_decks(root, hz, pair)
            report = amr.run(root/"amr", root/"mesh.msh", decks, hz, tol=.40, max_its=1, delta_s_max=.015)
            self.assertEqual(report["status"], "pass", report)
            deck = amr.common_deck(decks)
            deck["Problem"]["Output"] = "uniform"
            deck["Model"]["Refinement"] = dict(UniformLevels=1)
            deck["Solver"]["Driven"]["SaveStep"] = 0
            amr.em.write_json(root/"uniform.json", deck)
            amr.em.invoke(["palace", "-np", "1", "uniform.json"], root, 300, 8192)
            count = json.loads((root/"uniform/palace.json").read_bytes())["Problem"]["MeshElements"]
            self.assertLess(report["elements"][-1], count)
            adaptive = read_matrix(root/"amr/out1", hz, len(decks))
            uniform = read_matrix(root/"uniform", hz, len(decks))
            amr.em.audit(uniform, .001)
            for (_, a), (_, b) in zip(adaptive, uniform):
                self.assertLess(amr.delta(a, b), .015)
                if pair:
                    # Near ports 1 and 4, far ports 3 and 2.
                    self.assertGreater(abs(a[2][0]-a[2][3]-a[1][0]+a[1][3])/2, .98)
                else:
                    self.assertGreater(abs(a[1][0]), .98)

    def test_dispersive_microstrip_repeats(self):
        hz = [1e8, 5e8]
        decks = line_decks(self.root, hz)
        results = []
        for name in ("a", "b"):
            root = self.root/name
            report = amr.run(root, self.root/"mesh.msh", decks, hz, tol=.4, max_its=1,
                             plies={2: dict(dk=4, df=.015, reference_hz=1e9)},
                             conductors={2: dict(sigma=5.8e7, model="Hammerstad", radius_m=1e-6)})
            self.assertEqual(report["status"], "pass", report)
            results.append([json.dumps(report, sort_keys=True).encode()] +
                           [(root/f"sample{k}-1/port-S.csv").read_bytes() for k in range(len(hz))])
        self.assertEqual(*results)

    def test_stub_bandpass_against_dense_sweep(self):
        hz = [1e9+i*5e5 for i in range(-8, 9)]
        decks = line_decks(self.root, hz)
        # Shunt LC equivalent of the stub near its 1 GHz resonance.
        for deck in decks:
            deck["Boundaries"]["LumpedPort"][0].update(L=1/(1e-8*(2*math.pi*1e9)**2), C=1e-8)
        samples = []
        for mode, adaptive in (("prom", .0001), ("discrete", None)):
            report = amr.run(self.root/mode, self.root/"mesh.msh", decks, hz, tol=.375, max_its=1,
                             adaptive_tol=adaptive, delta_s_max=.015)
            self.assertEqual(report["status"], "pass", report)
            if adaptive:
                self.assertLessEqual(report["max_holdout_error"], .005)
            samples.append(read_matrix(self.root/mode/"out1", hz, 2))
        self.assertGreater(abs(samples[1][8][1][1][0]), .98)
        self.assertLess(abs(samples[1][0][1][1][0]), .1)
        self.assertLessEqual(max(amr.delta(a, b) for (_, a), (_, b) in zip(*samples)), .005)

    def test_curved_barrel_impedance(self):
        for shape in ("via", "enclosure"):
            result = amr.mesh_curved(self.root/shape, shape, 1, 1, 0 if shape == "enclosure" else .5)
            self.assertEqual(result["status"], "pass", result)
        errors = []
        for order in (1, 2):
            root = self.root/str(order)
            result = amr.mesh_curved(root, "coax", 2.3, 4, 1, order=order)
            self.assertEqual(result["status"], "pass", result)
            deck = dict(Problem=dict(Type="Driven", Output="out"), Model=dict(Mesh="mesh.msh", L0=.001),
                        Solver=dict(Order=2, Driven=dict(MinFreq=5, MaxFreq=5, FreqStep=1)),
                        Domains=dict(Materials=[dict(Attributes=[1], Permittivity=1, Permeability=1)]),
                        Boundaries=dict(PEC=dict(Attributes=[2]), LumpedPort=[
                            dict(Index=j, Attributes=[2+j], R=50, Direction="+R", Excitation=j) for j in (1, 2)]))
            amr.em.write_json(root/"deck.json", deck)
            amr.em.invoke(["palace", "-np", "1", "deck.json"], root, 120, 8192)
            samples = read_matrix(root/"out", [5e9], 2)
            amr.em.audit(samples, .001)
            r, t = samples[0][1][0]
            z = 50*cmath.sqrt(((1+r)**2-t*t)/((1-r)**2-t*t))
            errors.append(abs(z-60*math.log(2.3)))
        self.assertLess(errors[1], errors[0])
        self.assertLess(errors[1], .1)


class TestAmr(unittest.TestCase):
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
            (folder/"mesh.msh").write_text(msh(2))
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)/"barrel"
            with patch.object(amr.shutil, "which", return_value=None):
                self.assertEqual(amr.mesh_curved(root, "via", 1, 1, .5)["status"], "unavailable")
            with patch.object(amr.shutil, "which", return_value="gmsh"), patch.object(amr.em, "invoke", mesh):
                self.assertEqual(amr.mesh_curved(root, "via", 1, 1, .5)["status"], "pass")
                self.assertEqual(amr.mesh_curved(root, "via", 1, 1, .5)["status"], "unresolved")

    def test_core_has_no_gmsh_link(self):
        project = Path(__file__).resolve().parents[2]
        self.assertNotIn("gmsh", (project/"CMakeLists.txt").read_text().lower())
        if library := os.environ.get("KR_CORE_LIBRARY"):
            symbols = subprocess.check_output(["nm", "-C", library], text=True)
            self.assertNotIn("gmsh", symbols.lower())

    def test_common_mesh_requires_complete_matching_drives(self):
        decks = [driven(), driven()]
        for j, deck in enumerate(decks, 1):
            deck["Boundaries"]["LumpedPort"] = [dict(Index=i, R=50, Excitation=i == j) for i in (1, 2)]
        common = amr.common_deck(decks)
        self.assertEqual([p["Excitation"] for p in common["Boundaries"]["LumpedPort"]], [1, 2])
        self.assertIs(decks[0]["Boundaries"]["LumpedPort"][1]["Excitation"], False)
        with self.assertRaises(ValueError):
            amr.common_deck(decks[:1])
        decks[1]["Boundaries"]["LumpedPort"][0]["R"] = 75
        with self.assertRaises(ValueError):
            amr.common_deck(decks)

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

    def test_item650_material_records(self):
        deck = driven()
        deck["Domains"]["Materials"][0]["Attributes"] = [1, 4]
        ply = dict(dk=4, df=.015, reference_hz=1e9, pole_low_hz=1e3, pole_high_hz=1e13,
                   min_hz=1e8, max_hz=5e9, glass_style=1080, resin_percent=60)
        metal = dict(sigma=5.8e7, model="cannonball_huray", rms_um=0, radius_um=1, area_ratio=13*math.pi/9)
        result = amr.sampled_materials(deck, 2e9, {4: ply}, {2: metal})
        air, core = result["Domains"]["Materials"]
        self.assertEqual(air, dict(Attributes=[1]))
        self.assertEqual(core["Attributes"], [4])
        self.assertLess(core["Permittivity"], 4)
        self.assertEqual(deck["Domains"]["Materials"][0]["Attributes"], [1, 4])
        self.assertAlmostEqual(amr.conductivity(2e9, **metal),
                               amr.conductivity(2e9, 5.8e7, "Huray", 1e-6, 13*math.pi/9))
        for rms in (0, 1):
            sigma = amr.conductivity(1e9, 5.8e7, "hammerstad_bekkadal", rms_um=rms)
            self.assertEqual(sigma, amr.conductivity(1e9, 5.8e7, "Hammerstad", 1e-6) if rms else 5.8e7)
        with self.assertRaises(ValueError):
            amr.dielectric(6e9, **ply)
        with self.assertRaises(ValueError):
            amr.conductivity(1e9, 5.8e7, "Huray", 1e-6, 0)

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

    def test_unseen_resonances_and_hidden_notch(self):
        grid = [1e9+i*1e6 for i in range(-20, 21)]
        dense = [(f, amr.reference("stub", f, q=10000)) for f in grid]
        trained = [grid[0], 1e9, grid[-1]]
        points = amr.holdouts(dense, trained)
        self.assertFalse(set(points) & set(trained))
        self.assertTrue({999e6, 1001e6} <= set(points))
        # A flat prediction hides this notch. Require an independent solve at the known frequency.
        flat = [(f, [[-1, 0], [0, -1]]) for f in grid]
        seeds = [grid[17]]
        reference = [(f, amr.reference("stub", f, center_hz=seeds[0], q=10000)) for f in grid]
        points = amr.holdouts(flat, trained, seeds)
        self.assertIn(seeds[0], points)
        discrete = [(f, s) for f, s in reference if f in points]
        report = amr.verify([flat]*2, [.2, .01], .01, .001, trained, discrete, seeds=seeds)
        self.assertEqual(report["status"], "unresolved")
        self.assertGreater(report["max_holdout_error"], .02)
        self.assertEqual(report["diagnostic"], "PROM holdout mismatch")
        with self.assertRaises(ValueError):
            amr.holdouts(flat, trained, [1e9])

    def test_flat_peak_has_two_independent_flanks(self):
        grid = [1e9+i*1e7 for i in range(31)]
        samples = [(f, [[.8 if 10 <= i <= 12 else .1]]) for i, f in enumerate(grid)]
        points = amr.holdouts(samples, [grid[0], grid[-1]])
        self.assertTrue(set(grid[9:14]) <= set(points))

    def test_every_pass_and_holdout_must_be_passive_and_reciprocal(self):
        grid = [1e9, 2e9, 3e9]
        good = [(f, [[0, .6], [.6, 0]]) for f in grid]
        for matrix in ([[.6, .6], [.6, .6]], [[0, .6j], [.6, 0]], [[0]], [[0], [0]]):
            bad = good.copy()
            bad[1] = (2e9, matrix)
            for passes, reference in (([bad, good, good], good), ([good]*3, bad)):
                report = amr.verify(passes, [.2, .1, .01], .01, .01, [1e9, 3e9], reference)
                self.assertEqual(report["status"], "unresolved")
        shifted = [(f, [[0, .6j], [.6j, 0]]) for f in grid]
        report = amr.verify([good, shifted, good], [.1, .01, .001], .01, .01)
        self.assertEqual(report["status"], "unresolved")
        self.assertEqual(report["pass_converged"], [False, False])
        self.assertEqual(amr.verify([shifted, good, good], [.1, .01, .001], .01, .01)["status"], "pass")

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
                if folder.name.startswith(("check", "sample")):
                    f = deck["Solver"]["Driven"]["MinFreq"]
                    self.assertNotIn("AdaptiveTol", deck["Solver"]["Driven"])
                    self.assertEqual(deck["Solver"]["Driven"]["MaxFreq"], f)
                    header, *rows = (p/"port-S.csv").read_text().splitlines()
                    (p/"port-S.csv").write_text(header+"\n"+rows[int(f)-1]+"\n")
                if root.name == "jump" and folder.name.startswith("check") and p == folder:
                    csv = p/"port-S.csv"
                    csv.write_text(csv.read_text().replace("-21,1", "-11,1"))
                if root.name == "sample-fail" and p == folder:
                    (p/"error-indicators.csv").write_text("Norm\n.5\n")
                if root.name == "late-cap" and p == folder:
                    amr.em.write_json(p/"palace.json", dict(Problem=dict(MeshElements=101)))
            return "Sampled frequencies (GHz): 1,\n    3\n"*2
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp)
            mesh = path/"mesh.msh"
            mesh.write_text(msh())
            def run(name, **kwargs):
                return amr.run(path/name, mesh, [driven()], [1e9, 2e9, 3e9], **kwargs)
            with patch.object(amr.shutil, "which", return_value=None):
                self.assertEqual(run("missing")["status"], "unavailable")
            with patch.object(amr.shutil, "which", return_value="palace"), patch.object(amr.em, "invoke", solve):
                a = run("a", adaptive_tol=.001)
                self.assertEqual(a["status"], "pass")
                b = run("b", adaptive_tol=.001)
                self.assertEqual(json.dumps(a).encode(), json.dumps(b).encode())
                self.assertEqual(run("c", max_elements=15)["status"], "unresolved")
                self.assertEqual(run("d")["status"], "pass")
                self.assertEqual(run("cap", max_elements=9)["status"], "unresolved")
                self.assertIn("cap", run("late-cap", max_elements=100)["diagnostic"])
                self.assertIn("Holdout", run("jump", adaptive_tol=.001)["diagnostic"])
                self.assertEqual(run("ram", memory_mib=1)["status"], "unresolved")
                metals = {2: dict(sigma=5.8e7, model="Groisse", radius_m=2e-6)}
                plies = {1: dict(dk=4, df=.01, reference_hz=1e9)}
                self.assertEqual(run("mixed", plies=plies, adaptive_tol=.001)["status"], "unresolved")
                self.assertEqual(run("sample-fail", conductors=metals)["status"], "unresolved")
                mesh.write_text(msh(2))
                result = run("loss", plies=plies, conductors=metals)
                self.assertEqual(result["status"], "pass", result)
                self.assertEqual([j["hz"] for j in result["samples"]], [1e9, 2e9, 3e9])
                first, last = [json.loads((path/"loss"/f"sample{k}-1.json").read_bytes()) for k in (0, 2)]
                self.assertFalse(first["Model"]["RemoveCurvature"])
                self.assertEqual(first["Solver"]["Order"], 2)
                self.assertLess(last["Domains"]["Materials"][0]["Permittivity"], 4)
                self.assertLess(last["Boundaries"]["Conductivity"][0]["Conductivity"],
                                first["Boundaries"]["Conductivity"][0]["Conductivity"])
                mesh.write_text("$MeshFormat\n2.2 0 8\n$EndMeshFormat\n")
                self.assertEqual(run("empty")["status"], "unresolved")
                mesh.write_bytes(b"invalid")
                self.assertEqual(run("malformed")["status"], "unresolved")
                self.assertEqual((path/"a/drive1.json").read_bytes(), (path/"b/drive1.json").read_bytes())


if __name__ == "__main__":
    unittest.main()
