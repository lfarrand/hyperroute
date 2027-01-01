#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2027 Lee Farrand
"""Check port geometry, mode separation and the Palace file interface."""
import cmath
import contextlib
import io
import itertools
import json
import math
from pathlib import Path
import shutil
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import em3d_palace_waveport as wp


def face(x, tag, count=2):
    ports = [dict(Index=m, Mode=m, Offset=.25, Attributes=[tag], PolarityAttributes=[2, 3])
             for m in range(1, count+1)]
    return dict(low_nm=[x, 0, 0], high_nm=[x, 22860000, 10160000],
                trace_width_nm=2000000, substrate_height_nm=1000000,
                voltage_path_nm=[[x, 5715000, 10160000], [x, 5715000, 0]],
                Solver=dict(BoundaryMode=dict(Attributes=[tag], N=count, Save=count)),
                Boundaries=dict(WavePort=ports))


def request():
    return dict(hz=[14e9, 15e9], faces=[face(0, 7), face(1000000, 8)],
                Domains=dict(Materials=[dict(Attributes=[1], Permittivity=1.)]),
                Boundaries=dict(PEC=dict(Attributes=[1, 2, 3])))


def guide(mesh, ny=1, nz=1, line=None, length=1, symmetric=False):
    ys = [22.86*y/ny for y in range(ny+1)]
    zs = [10.16*z/nz for z in range(nz+1)]
    if line:
        # Refine the grid at both strip edges. All dimensions are in mm.
        half = [0, .25, .5, .75, .875, .9375, .96875, .99, .998, 1, 1.002, 1.01,
                1.03125, 1.0625, 1.125, 1.25, 1.5, 1.75, 2, 2.5, 3, 4, 5, 7, 10, 15]
        ys = [15-y for y in reversed(half)] + [15+y for y in half[1:]]
        zs = [0, .25, .5, .75, .875, .9375, .96875, .99, .998, 1, 1.002, 1.01,
              1.03125, 1.0625, 1.125, 1.25, 1.5, 1.75, 2, 2.5, 3, 4, 5, 7, 10, 15]
        ny, nz = len(ys)-1, len(zs)-1
    # Six tetrahedra per cell with a common body diagonal.
    points = list(itertools.product(range(2), range(ny+1), range(nz+1)))
    ids = {p: i for i, p in enumerate(points, 1)}
    cells, surfaces = [], {}
    for y, z in itertools.product(range(ny), range(nz)):
        # Mirror the diagonals to preserve even and odd mode symmetry.
        flip = symmetric and y >= ny//2
        for axes in itertools.permutations(range(3)):
            p = [0, y + int(flip), z]
            tet = [ids[tuple(p)]]
            for axis in axes:
                p[axis] += -1 if flip and axis == 1 else 1
                tet.append(ids[tuple(p)])
            if flip != (axes in ((0, 2, 1), (1, 0, 2), (2, 1, 0))):
                tet[1], tet[2] = tet[2], tet[1]
            substrate = 2 if line == "stripline" else 1
            cells.append((4, 2 if line and zs[z] < substrate else 1, tet))
            for tri in itertools.combinations(tet, 3):
                key = tuple(sorted(tri))
                surfaces[key] = surfaces.get(key, 0)+1
    elements = []
    for tri, count in surfaces.items():
        x, y, z = (set(a) for a in zip(*(points[i-1] for i in tri)))
        if count == 1:
            tag = 7 if x == {0} else 8 if x == {1} else 3 if z == {0} else 1
            if z == {nz} and not line:
                tag = 2
        elif line and z == {zs.index(1)} and all(14 <= ys[i] <= 16 for i in y):
            tag = 2
        elif line == "stripline" and z == {zs.index(2)}:
            tag = 3
        else:
            continue
        elements.append((2, tag, tri))
    elements.extend(cells)
    lines = ["$MeshFormat", "2.2 0 8", "$EndMeshFormat", "$Nodes", str(len(points))]
    lines += [f"{i} {x*length} {ys[y]} {zs[z]}" for (x, y, z), i in ids.items()]
    lines += ["$EndNodes", "$Elements", str(len(elements))]
    lines += [f"{i} {kind} 2 {tag} {tag} " + " ".join(map(str, nodes))
              for i, (kind, tag, nodes) in enumerate(elements, 1)]
    mesh.write_text("\n".join(lines + ["$EndElements", ""]))


def solve(args, root, timeout):
    """Supply synthetic Palace CSV files with distinct rows and columns."""
    deck = json.loads((root/args[-1]).read_text())
    folder = root/deck["Problem"]["Output"]
    folder.mkdir()
    if "BoundaryMode" in deck["Solver"]:
        spec = deck["Solver"]["BoundaryMode"]
        k = 2*math.pi*spec["Freq"]*1e9/299792458
        lines = ["m, Re{kn} (1/m), Im{kn} (1/m), Re{n_eff}, Im{n_eff}, Error (Bkwd.)"]
        for m in (2, 1):
            lines.append(f"{m},{k*m},-0.1,{m},{-.1/k},1e-13")
        (folder/"mode-kn.csv").write_text("\n".join(lines))
        (folder/"mode-Z.csv").write_text("m, Re{Z_PV[1]} (Ohm), Im{Z_PV[1]} (Ohm)\n1,50,-1\n2,60,-2")
        return
    ports = deck["Boundaries"]["WavePort"]
    drive = int(folder.name.split("-")[1])
    header, values = ["f (GHz)"], []
    for port in ports:
        i = port["Index"]
        header += [f"|S[{i}][1]| (dB)", f"arg(S[{i}][1]) (deg.)"]
        values += [str(20*math.log10(.01*(port["Attributes"][0]+port["Mode"]+drive))), "90"]
    lines = [",".join(header)] + [",".join([str(f)] + values) for f in (14, 15)]
    (folder/"port-S.csv").write_text("\n".join(lines))


class WavePort(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.mesh = self.root/"mesh.msh"
        self.job = request()
        guide(self.mesh)

    def test_drive_order_and_units(self):
        decks = wp.decks(self.job)
        self.assertEqual(len(decks), 8)
        self.assertEqual(decks[0]["Solver"]["BoundaryMode"]["Freq"], 14.)
        self.assertEqual(decks[0]["Boundaries"]["Postprocessing"]["Impedance"][0]["VoltagePath"],
                         [[0, 5.715, 10.16], [0, 5.715, 0]])
        for i, deck in enumerate(decks[4:]):
            ports = deck["Boundaries"]["WavePort"]
            self.assertEqual(ports[0]["Mode"], i % 2 + 1)
            self.assertEqual(ports[0]["Attributes"], [i//2+7])
            self.assertEqual(ports[0]["Offset"], .25)
            self.assertEqual(sum(p["Excitation"] for p in ports), 1)
            self.assertEqual(sorted((p["Attributes"], p["Mode"]) for p in ports if p["Active"]),
                             [([7], i % 2 + 1), ([8], i % 2 + 1)])
        self.job["faces"][1] = face(1000000, 8, 1)
        ports = wp.decks(self.job)[5]["Boundaries"]["WavePort"]
        self.assertEqual([p["Mode"] for p in ports if p["Active"]], [2, 1])

    @patch.object(wp.shutil, "which", return_value=None)
    def test_missing_solver_and_existing_directory(self, _):
        path = self.root/"job.json"
        path.write_text(json.dumps(self.job))
        out = self.root/"out"
        with contextlib.redirect_stdout(io.StringIO()) as output:
            self.assertEqual(wp.main([str(path), str(self.mesh), str(out)]), 1)
        self.assertEqual(json.loads(output.getvalue())["status"], "unavailable")
        self.assertTrue((out/"drive-4.json").is_file())
        self.assertEqual(wp.run(out, self.mesh, self.job)["status"], "unresolved")

    @patch.object(wp.shutil, "which", return_value="palace")
    @patch.object(wp.em, "invoke", side_effect=solve)
    def test_separation(self, invoke, _):
        result = wp.run(self.root/"out", self.mesh, self.job)
        self.assertEqual(result["status"], "pass", result)
        self.assertEqual(invoke.call_count, 8)
        self.assertEqual(result["basis"], "Driven Modal")
        self.job["faces"][0]["Boundaries"]["WavePort"][0]["Offset"] = 200000
        refused = wp.run(self.root/"unstable", self.mesh, self.job)
        self.assertIn("Ill-conditioned", refused["diagnostic"])
        self.assertNotIn("samples", refused)
        for sample in result["samples"]:
            for i, channel in enumerate(sample["channels"]):
                self.assertEqual(channel["port"], 7+i//2)
                self.assertEqual(channel["mode"], 1+i % 2)
                self.assertEqual(channel["gamma_per_m"][0], .1)
                self.assertAlmostEqual(channel["gamma_per_m"][1],
                                       2*math.pi*sample["hz"]*(1+i % 2)/299792458)
                self.assertEqual(channel["impedance_ohm"], [[50, -1], [60, -2]][i % 2])
                for j, (_, imag) in enumerate(sample["s"][i], 1):
                    self.assertAlmostEqual(imag, .01*(channel["port"]+channel["mode"]+j))

    def test_truncation_and_polarity(self):
        with self.assertRaisesRegex(ValueError, "material"):
            wp.check_mesh(self.mesh, self.job["faces"], [dict(Attributes=[99])])
        for name in ("trace_width_nm", "substrate_height_nm"):
            job = request()
            job["faces"][0][name] = 5000000
            result = wp.run(self.root/name, self.mesh, job)
            self.assertIn("Truncated", result["diagnostic"])
        self.mesh.write_text(self.mesh.read_text().replace(" 2 2 7 7 ", " 2 2 1 1 ", 1))
        with self.assertRaisesRegex(ValueError, "incomplete"):
            wp.check_mesh(self.mesh, self.job["faces"], self.job["Domains"]["Materials"])
        guide(self.mesh)
        self.mesh.write_text(self.mesh.read_text().replace(" 2 2 2 2 ", " 2 2 1 1 "))
        with self.assertRaisesRegex(ValueError, "polarity"):
            wp.check_mesh(self.mesh, self.job["faces"], self.job["Domains"]["Materials"])

    def test_bad_data(self):
        deck = wp.decks(self.job)[0]
        wp.em.write_json(self.root/"test.json", deck)
        solve(["test.json"], self.root, 1)
        folder = self.root/"face-7-0"
        spec = deck["Solver"]["BoundaryMode"]
        with self.assertRaisesRegex(ValueError, "frequency"):
            wp.modes(folder, dict(spec, Freq=3.))
        with self.assertRaisesRegex(ValueError, "Incomplete"):
            wp.modes(folder, dict(spec, N=1))
        self.job["faces"][1]["Boundaries"]["WavePort"][0]["Mode"] = 2
        with self.assertRaisesRegex(ValueError, "mode"):
            wp.decks(self.job)

    def test_repeated_frequency(self):
        deck = wp.decks(self.job)[4]
        wp.em.write_json(self.root/"drive.json", deck)
        solve(["drive.json"], self.root, 1)
        table = self.root/"drive-1/port-S.csv"
        table.write_text(table.read_text().replace("\n15,", "\n14,"))
        with self.assertRaisesRegex(ValueError, "frequency"):
            wp.scattering(self.root, [deck]*4, [14e9, 14e9+1], [(7, 1), (7, 2), (8, 1), (8, 2)])

    def test_nonpassive_correlated_drives(self):
        drives = wp.decks(self.job)[4:]
        for i, deck in enumerate(drives):
            path = self.root/f"{i}.json"
            wp.em.write_json(path, deck)
            solve([path.name], self.root, 1)
            table = self.root/deck["Problem"]["Output"]/"port-S.csv"
            header = table.read_text().splitlines()[0]
            table.write_text(header + "\n14" + ",-10,0"*4 + "\n15" + ",-10,0"*4)
        with self.assertRaisesRegex(ValueError, "Passivity"):
            wp.scattering(self.root, drives, self.job["hz"], [(7, 1), (7, 2), (8, 1), (8, 2)])

    def test_line_sections(self):
        for line in ("microstrip", "stripline"):
            with self.subTest(line=line):
                guide(self.mesh, line=line)
                port = face(0, 7, 1)
                port["high_nm"] = [0, 30000000, 15000000]
                port["voltage_path_nm"] = [[0, 15000000, 1000000], [0, 15000000, 0]]
                self.job["faces"] = [port]
                self.job["hz"] = [1e9]
                self.job["Domains"]["Materials"] = [dict(Attributes=[i], Permittivity=er)
                                                      for i, er in ((1, 1.), (2, 4.))]
                wp.check_mesh(self.mesh, [port], self.job["Domains"]["Materials"])
                deck = wp.decks(self.job)[0]
                if not shutil.which("palace"):
                    self.skipTest("The section mesh passed. Palace is unavailable")
                folder = self.root/line
                folder.mkdir()
                shutil.copyfile(self.mesh, folder/"mesh.msh")
                wp.em.write_json(folder/"section.json", deck)
                wp.em.invoke(["palace", "-np", "1", "section.json"], folder, 300)
                mode, = wp.modes(folder/"face-7-0", deck["Solver"]["BoundaryMode"])
                z, eps = (51.04, 3.067) if line == "microstrip" else (32.67, 4.)
                self.assertLess(abs(mode["impedance_ohm"][0]/z-1), .01)
                self.assertLess(abs(mode["effective_eps"][0]/eps-1), .01)

    @unittest.skipUnless(shutil.which("palace"), "Palace is unavailable")
    def test_live_offset(self):
        results = []
        for length in (1, 2):
            guide(self.mesh, 12, 4, length=length)
            job = request()
            job["hz"] = [10e9]
            job["Domains"]["Materials"][0]["LossTan"] = .01
            job["faces"] = [face(0, 7, 1), face(length*1000000, 8, 1)]
            for port in job["faces"]:
                port["Boundaries"]["WavePort"][0]["Offset"] = (length-.5)/2
            result = wp.run(self.root/f"length-{length}", self.mesh, job)
            self.assertEqual(result["status"], "pass", result)
            results.append(result["samples"][0]["s"])
        for i, j in itertools.product(range(2), repeat=2):
            a, b = (complex(*s[i][j]) for s in results)
            self.assertLess(abs(a-b), .005)

    @unittest.skipUnless(shutil.which("palace"), "Palace is unavailable")
    def test_live_mode_terminations(self):
        self.job["hz"] = [14e9]
        for loss in (0., .01):
            with self.subTest(loss=loss):
                guide(self.mesh, 12, 4, symmetric=loss == 0)
                self.job["Domains"]["Materials"][0]["LossTan"] = loss
                result = wp.run(self.root/f"pair-{loss}", self.mesh, self.job)
                self.assertEqual(result["status"], "pass", result)
                sample, = result["samples"]
                # The two 0.25 mm offsets leave 0.5 mm of uniform guide.
                for j, channel in enumerate(sample["channels"]):
                    gamma = complex(*channel["gamma_per_m"])
                    for i, row in enumerate(sample["s"]):
                        target = cmath.exp(-.0005*gamma) if abs(i-j) == 2 else 0
                        self.assertLess(abs(complex(*row[j])-target), .005)

    @unittest.skipUnless(shutil.which("palace"), "Palace is unavailable")
    def test_live_te_dispersion(self):
        guide(self.mesh, 24, 8)
        deck = wp.decks(self.job)[0]
        wp.em.write_json(self.root/"mode.json", deck)
        wp.em.invoke(["palace", "-np", "1", "mode.json"], self.root, 300)
        modes = wp.modes(self.root/"face-7-0", deck["Solver"]["BoundaryMode"])
        for m, mode in enumerate(modes, 1):
            beta = math.sqrt((2*math.pi*14e9/299792458)**2 - (m*math.pi/.02286)**2)
            self.assertLess(abs(mode["gamma_per_m"][1]/beta-1), .005)


if __name__ == "__main__":
    unittest.main()
