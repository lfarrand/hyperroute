# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2027 Lee Farrand
"""Check the same C++ cutouts at the mesher and solver boundaries."""
import contextlib
import io
import json
import math
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT/"tools"))
import em3d_bent_flex as flex

WINDOW = [400000, 1500000]


class BentFlex(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        folder = tempfile.TemporaryDirectory()
        cls.addClassCleanup(folder.cleanup)
        cls.root = Path(folder.name)
        cls.export = cls.root/"export"
        compiler = shutil.which("g++") or shutil.which("clang++")
        if not compiler:
            raise unittest.SkipTest("The export fixture needs a C++20 compiler")
        subprocess.run([compiler, "-std=c++20", "-ffp-contract=off", "-Iinclude",
                        "tests/fixtures/em3d_bent_flex.cpp", "src/em3d_bent_flex.cpp",
                        "src/em3d_flex_curved.cpp", "-o", cls.export], cwd=ROOT, check=True)

    def coupon(self, angle=180, line="microstrip", mode="through"):
        return json.loads(subprocess.check_output([self.export, str(angle), line, mode]))

    def test_reject_damage(self):
        data = self.coupon()
        with self.assertRaisesRegex(ValueError, "Unmatched"):
            flex.topology(data, [410000, 1500000])
        with self.assertRaisesRegex(ValueError, "facing arms"):
            flex.topology(data, [0, 1500000])
        data["geometry"]["nodes"][0][0] += 10
        with self.assertRaisesRegex(ValueError, "Flattened"):
            flex.topology(data, None)
        data = self.coupon()
        data["geometry"]["hex27"].pop(3)
        with self.assertRaises(ValueError):
            flex.topology(data, None)
        data = self.coupon()
        data["geometry"]["exit_tangent"][0] = 1
        with self.assertRaisesRegex(ValueError, "exit normal"):
            flex.topology(data, None)

    def test_hatch_remains_air(self):
        data = self.coupon(mode="hatch")
        points, cells, mids, _ = flex.topology(data, WINDOW)
        ref = data["reference_nm"]
        volume = 0
        for kind, material, ids in cells:
            if kind == 4 and min(ref[i][2] for i in ids) >= 118000:
                self.assertEqual(material, 1)
                volume += abs(flex.det(*(flex.delta(ref[i], ref[ids[0]]) for i in ids[1:])))/6
        self.assertAlmostEqual(volume/(100000*200000*18000), 1)
        if shutil.which("gmsh"):
            self.assertGreater(flex.elevate(self.root, points, cells, mids)["jacobian_lower_bound_mm3"], 0)

    def test_mid_edge_inversion(self):
        points = [(0, 0, 0), (1, 0, 0), (0, 1, 0), (0, 0, 1)]
        points += [tuple((a+b)/2 for a, b in zip(points[i], points[j])) for i, j in flex.EDGES]
        self.assertEqual(flex.certify(points), 1)
        points[4] = (.1, 0, 0)
        with self.assertRaisesRegex(ValueError, "Inverted"):
            flex.certify(points)

    def test_mesh(self):
        for angle in (0, 90, 180):
            data = self.coupon(angle)
            if not angle:
                data["bends"] = []
            points, cells, mids, faces = flex.topology(data, WINDOW if angle == 180 else None)
            self.assertEqual({tag for kind, tag, _ in cells if kind == 2}, {1, 2, 3, 7, 8})
            self.assertLess(math.dist(faces[1]["normal"], [math.cos(math.radians(angle)), 0,
                                                           -math.sin(math.radians(angle))]), 1e-12)
            curved = sum(math.dist(mid, [(a+b)/2 for a, b in zip(points[i], points[j])]) > 1e-8
                         for (i, j), mid in mids.items())
            self.assertEqual(bool(curved), bool(angle))
            if shutil.which("gmsh"):
                audit = flex.elevate(self.root, points, cells, mids)
                self.assertGreater(audit["jacobian_lower_bound_mm3"], 0)
                self.assertEqual(audit["tetrahedra"], sum(kind == 4 for kind, _, _ in cells))

    def solve(self, line, angle, mode="through", window=None):
        name = f"{line}-{angle}-{mode}" + ("-window" if window else "")
        work = self.root/name
        cut = self.root/(name+".json")
        flex.em.write_json(cut, self.coupon(angle, line, mode))
        args = ["flex", str(cut), str(work), "--hz", "5e9"]
        if window:
            args.extend(["--window-nm", *map(str, window)])
        with patch.object(sys, "argv", args), contextlib.redirect_stdout(io.StringIO()) as log:
            flex.main()
        result = json.loads(log.getvalue())
        for deck in work.glob("*.json"):
            doc = json.loads(deck.read_text())
            self.assertFalse(doc["Model"]["RemoveCurvature"])
            self.assertGreaterEqual(doc["Solver"]["Order"], 2)
        s = result["s"]
        self.assertLess(abs(complex(*s[1][0])-complex(*s[0][1])), .001)
        transmission = abs(complex(*s[1][0]))
        print(name, result["input_ohm"], 20*math.log10(transmission), result["tetrahedra"],
              result["jacobian_lower_bound_mm3"], flush=True)
        return complex(*result["input_ohm"]), transmission

    @unittest.skipUnless(os.environ.get("KR_PALACE_LIVE") == "1", "Set KR_PALACE_LIVE=1 for live solves")
    def test_live(self):
        for line in ("microstrip", "cpwg"):
            flat, through = self.solve(line, 0)
            self.assertGreater(through, .95)
            for angle in (90, 180):
                bent, through = self.solve(line, angle, window=WINDOW if angle == 180 else None)
                self.assertGreater(through, .95)
                self.assertGreater(abs(bent-flat), .01)
                self.assertLess(abs(bent-flat), .2*abs(flat))
            # Interrupt the strip over the arc. Only fields can reach the other arm.
            _, coupling = self.solve(line, 180, "split", WINDOW)
            _, shielded = self.solve(line, 180, "split")
            self.assertGreater(coupling, 10*shielded)
            self.assertLess(coupling, .1)


if __name__ == "__main__":
    unittest.main()
