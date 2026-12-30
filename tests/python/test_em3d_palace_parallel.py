#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Offline parallel scheduling and modal postprocessing tests."""
import contextlib
import io
import json
import math
import os
from pathlib import Path
import random
import sys
import tempfile
import time
import unittest
from unittest.mock import patch
from types import SimpleNamespace

sys.path.insert(0, str(Path(__file__).resolve().parents[2]/"tools"))
import em3d_palace_eigenmode as eig
import em3d_palace_parallel as par


class TemporaryCase(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)


class Parallel(TemporaryCase):
    def test_partitions(self):
        hz = [1e9+k*1e6 for k in range(13)]
        cases = {"z": 2, "a": 4}
        def solve(name, drive, chunk):
            time.sleep(random.Random(chunk[0]+drive).random()/1000)
            return [[complex((i+drive)/100, f/1e11) for i in range(1, cases[name]+1)] for f in chunk]
        golden = par.schedule(cases, hz, 1, 13, solve)
        files = None
        for workers, chunk in ((1, 13), (4, 4), (8, 2)):
            result = par.schedule(cases, hz, workers, chunk, solve)
            self.assertEqual(par.parity(result, golden), 0)
            par.export(self.root, result)
            current = {p.name: p.read_bytes() for p in self.root.iterdir()}
            self.assertEqual(current, files or current)
            files = current
            for name, ports in cases.items():
                self.assertLess(par.parity({name: par.em.touchstone(self.root/f"{name}.s{ports}p", ports, 50)},
                                           {name: golden[name]}), 1e-9)
        result["a"][0][1][0][1] += .00011j
        with self.assertRaises(ValueError):
            par.parity(result, golden)
        with self.assertRaises(ValueError):
            par.schedule(cases, hz, 1, 2, lambda *args: [])

    def test_admission_and_probe(self):
        for backend in ("HIP", "CUDA"):
            caps = dict(backend=backend, devices=[dict(total_mib=8192)])
            self.assertEqual(par.admit(caps, 4, 1, 2, 8192, 1024, 8192, 1024)["device"], "GPU")
            self.assertEqual(par.admit(caps, 4, 1, 2, 8192, 1024, 4096, 1024)["events"][0]["reason"], "VRAM")
            with self.assertRaises(ValueError):
                par.admit(caps, 4, 1, 2, 4096, 1024, 8192, 1024)
        with patch.object(par.subprocess, "check_output", return_value="device, 2048\n"):
            self.assertEqual(par.probe("CUDA")["devices"][0]["total_mib"], 2048)
        with patch.object(par.ctypes, "CDLL", side_effect=OSError):
            self.assertFalse(par.probe("HIP")["devices"])
        class Hip:
            def hipGetDeviceCount(self, ptr):
                ptr._obj.value = 1
                return 0
            def hipDeviceGetName(self, name, size, index):
                name.value = b"test"
                return 0
            def hipDeviceTotalMem(self, ptr, index):
                ptr._obj.value = 2**30
                return 0
        with patch.object(par.ctypes, "CDLL", return_value=Hip()):
            self.assertEqual(par.probe("HIP")["devices"], [dict(name="test", total_mib=1024)])

    def test_dispatch(self):
        mesh = self.root/"mesh.msh"
        mesh.touch()
        variant = dict(mesh=mesh.name, decks=[dict(Model={}, Problem={}, Solver=dict(Driven={}))])
        data = dict(variations={"v": variant}, frequencies_hz=[1e9, 2e9])
        path = self.root/"input.json"
        par.em.write_json(path, data)
        with patch.object(par.shutil, "which", return_value=None):
            self.assertEqual(par.run(self.root, {}, [])["status"], "unavailable")

        def palace(argv, cwd, **kwargs):
            self.assertIn("-np", argv)
            self.assertIn("-nt", argv)
            self.assertEqual(kwargs["env"]["OMP_NUM_THREADS"], "4")
            deck = json.loads((cwd/"deck.json").read_text())
            self.assertFalse(deck["Solver"]["Linear"]["InitialGuess"])
            if deck["Solver"]["Device"] == "GPU":
                return SimpleNamespace(returncode=0, stdout="Device configuration: omp,cpu")
            (cwd/"out").mkdir()
            par.em.write_json(cwd/"out/palace.json", dict(Problem=dict(MPISize=4, OpenMPThreads=4)))
            (cwd/"out/port-S.csv").write_text("GHz,S[1][1] dB,S[1][1] deg\n1,-10,1\n2,-11,3\n")
            return SimpleNamespace(returncode=0, stdout="")
        output = io.StringIO()
        args = [str(path), "--output", str(self.root/"results"), "--threads", "4", "--ranks", "4",
                "--backend", "CUDA", "--vram-mib", "8192"]
        with patch.object(par.shutil, "which", return_value="found"), patch.object(
                par.subprocess, "check_output", return_value="cuda, 16384\n"), patch.object(
                par.subprocess, "run", palace), contextlib.redirect_stdout(output):
            self.assertEqual(par.main(args), 0)
            self.assertEqual(par.main(args), 1)
            replay = list(args)
            replay[2] = str(self.root/"replay")
            self.assertEqual(par.main(replay+["--golden", str(self.root/"results")]), 0)
        report = json.loads(output.getvalue().splitlines()[0])
        self.assertEqual(report["dispatch"]["events"][0]["event"], "DeviceBackoff")
        self.assertEqual(report["dispatch"]["device"], "CPU")


class Eigenmode(TemporaryCase):
    @unittest.skipUnless(os.environ.get("KR_PALACE_LIVE") == "1", "Opt-in offline solver qualification")
    def test_live_resonators(self):
        for shape, target, sizes, tol in (("shield", 6.5e9, (3.5, 2.6), 1e-7),
                                          ("siw", 6.2e9, (2.4, 1.6), 1e-9)):
            deck = eig.config(target, 1, [dict(Attributes=[1], Permittivity=4)], {2: 5.8e7},
                              [[8, 7, .8], [14, 7, .8]], solver_tol=tol)
            report = eig.run(self.root/shape, deck, [eig.cavity_geo(shape, s) for s in sizes])
            self.assertEqual(report["status"], "pass", report)
            mode = report["modes"][0]
            self.assertTrue(mode["slice"])
            if shape == "siw":
                # Equivalent width of the two via fences, 14 mm pitch between rows.
                width = .014-.0011**2/(.95*.002)
                estimate = 299792458/4*math.hypot(1/.024, 1/width)
                self.assertLess(abs(mode["frequency_hz"]/estimate-1), .02)

    def modal_files(self, folder, f=6, gamma=.003, field="B", points=1):
        folder.mkdir(exist_ok=True)
        (folder/"eig.csv").write_text("m, Re{f} (GHz), Im{f} (GHz), Q\n0,0,0,inf\n"
                                      f"1,{f},{gamma},1000\n")
        (folder/"domain-E.csv").write_text("m, p_elec[1]\n1,1\n")
        for key in ("E", field):
            columns = [part+"{"+f"{key}_{axis}[{i}]"+"} (unit)" for i in range(1, points+1)
                       for axis in "xyz" for part in ("Re", "Im")]
            (folder/f"probe-{key}.csv").write_text("m,"+",".join(columns)+"\n1"+",3,4,0,0,0,0"*points+"\n")

    def test_complex_modes(self):
        mat = dict(Attributes=[1], Permittivity=4, LossTan=.0002)
        deck = eig.config(5e9, 1, [mat], {2: 5.8e7}, [[1, 2, 3]])
        self.modal_files(self.root)
        (self.root/"surface-Q.csv").write_text("m,Q[2],p_surf[3]\n1,2000,.3\n")
        fine = eig.parse(self.root, deck)
        self.assertEqual(fine["rejected_dc"], [0])
        mode = fine["modes"][1]
        self.assertEqual(mode["unloaded_q"], 1000)
        self.assertAlmostEqual(mode["dielectric_fraction"]["1"], .2)
        self.assertAlmostEqual(mode["conductor_fraction"]["Q[2]"], .5)
        self.assertAlmostEqual(mode["slice"][0]["H"][0][0], 1)
        self.modal_files(self.root, f=5.999, field="H")
        coarse = eig.parse(self.root, deck)
        report = eig.evaluate(coarse, fine, [("clock", 2.9e9, 3e9, 2)])
        self.assertEqual(report["status"], "pass")
        self.assertEqual(report["modes"][0]["alerts"], [dict(band="clock", harmonic=2)])
        coarse["modes"][1]["unloaded_q"] = 900
        self.assertEqual(eig.evaluate(coarse, fine)["status"], "unresolved")
        self.assertEqual(eig.evaluate(dict(modes={}), fine)["status"], "unresolved")
        self.modal_files(self.root, gamma=-.001)
        with self.assertRaises(ValueError):
            eig.parse(self.root, deck)

    def test_runner(self):
        self.assertIn("Cylinder", eig.cavity_geo("siw", 2))
        self.assertIn("BooleanDifference", eig.cavity_geo("shield", 2))
        with patch.object(eig.shutil, "which", return_value=None):
            self.assertEqual(eig.run(self.root, {}, [])["status"], "unavailable")
        def solve(argv, folder, *args):
            if argv[0] == "palace":
                self.modal_files(folder/"eig", points=2)
                n = 20 if folder.name == "fine" else 10
                eig.em.write_json(folder/"eig/palace.json", dict(Problem=dict(MeshElements=n)))
        args = ["--mode", "Eigenmode", "--output", str(self.root), "--count", "1", "--fixed-wall", "--band", "radio", "2.9e9", "3e9", "2"]
        with patch.object(eig.shutil, "which", return_value="found"), patch.object(eig.em, "invoke", solve):
            self.assertEqual(eig.main(args), 0)
            result = json.loads((self.root/"eigenmode.json").read_text())
            self.assertEqual(result["status"], "pass")
            self.assertEqual(result["wall_model"], "fixed_Rs")
            self.assertEqual(result["modes"][0]["conductor_source"], "closed_cavity_balance")
            self.assertEqual(result["modes"][0]["alerts"][0]["harmonic"], 2)
            self.assertEqual(eig.main(args), 1)


if __name__ == "__main__":
    unittest.main()
