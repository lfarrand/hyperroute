#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2027 Lee Farrand
"""Offline checks for periodic mesh pairs and the Palace Floquet table."""

import contextlib
import io
import json
import math
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import em3d_palace_floquet as em


DOMAINS = {"Materials": [{"Attributes": [7], "Permittivity": 1.0}]}


def fixture(offset=0., pol="TE", order=1, angle=0.):
    dx = .01
    dy = math.sqrt(dx**2 - offset**2)
    pairs = [{"DonorAttributes": [1], "ReceiverAttributes": [2], "Translation": [dx, 0, 0]},
             {"DonorAttributes": [3], "ReceiverAttributes": [4], "Translation": [offset, dy, 0]}]
    kx = math.tau / dx * math.sin(math.radians(angle))
    periodic = {"BoundaryPairs": pairs, "FloquetWaveVector": [kx, 0, 0],
                "FloquetReferenceFrequency": 29.9792458}
    ports = [{"Index": 1, "Attributes": [5], "Excitation": True,
              "IncidentPolarization": pol, "MaxOrder": order},
             {"Index": 2, "Attributes": [6], "MaxOrder": order}]
    fragment = json.dumps({"Boundaries": {"Periodic": periodic, "FloquetPort": ports}})
    points = [(x*dx + y*offset, y*dy, .004*z)
              for z in (0, 1) for y in (0, 1) for x in (0, 1)]
    nodes = [f"{i} {x} {y} {z}" for i, (x, y, z) in enumerate(points, 1)]
    elements = []
    for attr, (a, b, c, d) in enumerate([(1, 3, 5, 7), (2, 4, 6, 8), (1, 2, 5, 6),
                                          (3, 4, 7, 8), (5, 6, 7, 8), (1, 2, 3, 4)], 1):
        for tri in ((a, b, d), (d, c, a)):
            elements.append(f"{len(elements)+1} 2 2 {attr} {attr} " + " ".join(map(str, tri)))
    for tet in ("1 2 4 8", "1 2 6 8", "1 3 4 8", "1 3 7 8", "1 5 6 8", "1 5 7 8"):
        elements.append(f"{len(elements)+1} 4 2 7 7 {tet}")
    mesh = "\n".join(["$MeshFormat", "2.2 0 8", "$EndMeshFormat", "$Nodes", "8", *nodes,
                      "$EndNodes", "$Elements", str(len(elements)), *elements, "$EndElements", ""])
    return fragment, mesh


def table(basis=("TE", "TM"), oblique=False):
    labels, values = ["f (GHz)"], ["29.9792458"]
    for m in (-1, 0, 1):
        for port in (1, 2):
            for pol in basis:
                key = f"S[P{port}({m};0){pol}][1]"
                labels += [f"|{key}| (dB)", f"arg({key}) (deg.)"]
                values += ["-10", "90"] if m == 0 or (oblique and m == 1) else ["nan", "nan"]
    return ", ".join(labels) + "\n" + ",".join(values) + "\n"


class FloquetTest(unittest.TestCase):
    def test_mesh_before_launch(self):
        for offset in (0., .005):
            fragment, mesh = fixture(offset)
            self.assertEqual(em.run(fragment, mesh, DOMAINS, "absent-palace-931")["status"],
                             "unavailable")
            wrong = mesh.replace("2 4 8\n", "2 4 6\n", 1).replace("8 6 2\n", "8 6 4\n", 1)
            split = mesh.replace("$Nodes\n8", "$Nodes\n9").replace(
                "$EndNodes", "9 0.01 0.0 0.0\n$EndNodes").replace("8 6 2\n", "8 6 9\n")
            with patch.object(em.subprocess, "run") as launch:
                for invalid in (wrong, split, mesh.replace("2 0.01 ", "2 0.010001 "),
                                mesh.replace("2.2 0 8", "4.1 0 8"), mesh.replace("8 6 2", "8 6 6")):
                    with self.assertRaises(ValueError):
                        em.run(fragment, invalid, DOMAINS, sys.executable)
                launch.assert_not_called()

    def test_quadrilateral_connectivity(self):
        fragment, mesh = fixture(.005)
        faces = ["1 3 7 5", "8 4 2 6", "1 2 6 5", "3 4 8 7", "5 6 8 7", "1 2 4 3"]
        elements = [f"{i} 3 2 {i} {i} {face}" for i, face in enumerate(faces, 1)]
        mesh = mesh.split("$Elements")[0] + "\n".join(
            ["$Elements", "7", *elements, "7 5 2 7 7 1 2 4 3 5 6 8 7", "$EndElements", ""])
        self.assertEqual(em.configuration(fragment, mesh, DOMAINS)["Model"]["L0"], 1.)
        with self.assertRaises(ValueError):
            em.configuration(fragment, mesh.replace("8 4 2 6", "8 2 4 6"), DOMAINS)

    def test_circular_and_linear(self):
        for pol in ("TE", "TM", "RHC", "LHC"):
            fragment, mesh = fixture(.005, pol)
            config = em.configuration(fragment, mesh, DOMAINS, [8])
            boundaries = config["Boundaries"]
            self.assertEqual(boundaries["PEC"]["Attributes"], [8])
            self.assertEqual(config["Solver"]["Driven"]["Samples"][0]["Freq"], [29.9792458])
            basis = ("TE", "TM") if pol in ("TE", "TM") else ("RHC", "LHC")
            waves, power = em.read_ports(io.StringIO(table(basis)), boundaries)
            self.assertEqual([w[2] for w in waves], list(basis))
            self.assertAlmostEqual(power, .4)
            self.assertAlmostEqual(waves[0][-1], math.sqrt(.1))

    def test_oblique_open_order_and_passivity(self):
        fragment, mesh = fixture(angle=30)
        boundaries = em.configuration(fragment, mesh, DOMAINS)["Boundaries"]
        data = table(oblique=True)
        waves, power = em.read_ports(io.StringIO(data), boundaries)
        self.assertEqual([w[0] for w in waves], [-1, -1, 0, 0])
        self.assertAlmostEqual(power, .8)
        for invalid in (table(), data.replace("-10", "-5"), data.replace("29.9792458", "12"),
                        data.replace("90", "nan"), data + "1,2,3\n"):
            with self.assertRaises(ValueError):
                em.read_ports(io.StringIO(invalid), boundaries)

    def test_command(self):
        fragment, mesh = fixture()
        with tempfile.TemporaryDirectory() as directory:
            folder = Path(directory)
            paths = [folder / name for name in ("request", "mesh", "domains")]
            for path, text in zip(paths, (fragment, mesh, json.dumps(DOMAINS))):
                path.write_text(text)
            output = folder / "waves"
            args = [*map(str, paths), "--waves", str(output), "--palace", sys.executable]

            def solve(command, cwd, **kwargs):
                config = json.loads((cwd / command[-1]).read_text())
                self.assertEqual(config["Boundaries"], json.loads(fragment)["Boundaries"])
                self.assertEqual((cwd / config["Model"]["Mesh"]).read_text(), mesh)
                (cwd / "out").mkdir()
                (cwd / "out/port-floquet-S.csv").write_text(table())

            with patch.object(em.subprocess, "run", solve), contextlib.redirect_stdout(io.StringIO()) as log:
                self.assertEqual(em.main(args), 0)
                self.assertAlmostEqual(json.loads(log.getvalue())["outgoing_power"], .4)
                header, te, tm = output.read_text().splitlines()
                self.assertEqual(header, fragment)
                self.assertTrue(te.startswith("0 0 TE "))
                self.assertTrue(tm.startswith("0 0 TM "))
                paths[1].write_text("bad mesh")
                self.assertEqual(em.main(args), 1)


if __name__ == "__main__":
    unittest.main()
