# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand

import contextlib
import io
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import wire_antenna_nec2 as wire

HELPER = os.environ.get("KR_WIRE_ANTENNA") or shutil.which("kr_wire_antenna")
NEC = shutil.which("nec2c")
MINI = shutil.which("pymininec")


def fixture(**fields):
    model = dict(schema="kr.em3d.wire_antenna", schema_version=1, topology="dipole",
                 ground="free_space", frequency_hz=299792458, radius_m=.00001, phi_count=4)
    return dict(model, **fields)


def response(n):
    rows = ["FREQUENCY : 2.9979E+02 MHz", "ANTENNA INPUT PARAMETERS",
            f"1 {n//2+1} 1 0 .02 0 50 0 .02 0 .01", "CURRENTS AND LOCATION"]
    rows.extend(f"{i+1} 1 0 0 0 0.01 .02 0 .02 0" for i in range(n))
    rows += ["POWER BUDGET", "EFFICIENCY = 98.2 Percent", "RADIATION PATTERNS"]
    rows.extend(f"{t} 0 2 -999.99 2 .1 0 LINEAR .5 90 0 0" for t in range(0, 181, 10))
    return "\n".join(rows).encode()


class Adapter(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.model = self.root / "input.json"

    def invoke(self, model, *args):
        self.model.write_text(json.dumps(model), encoding="ascii")
        self.out = self.root / str(len(list(self.root.iterdir())))
        argv = [str(self.model), str(self.out), "--helper", HELPER or "kr_wire_antenna", *args]
        with contextlib.redirect_stdout(io.StringIO()) as stdout:
            status = wire.main(argv)
        result = json.loads(stdout.getvalue())
        self.assertEqual(result, json.loads((self.out / "run.json").read_bytes()))
        self.assertEqual(status, 0 if result["verdict"] in ("pass", "prepared") else 2)
        return result

    def test_refuse_bad_manifest_and_limits(self):
        for model in ([], fixture(reference_ohm=True), fixture(reference_ohm=-1),
                      fixture(frequency_hz=float("nan"))):
            self.assertEqual(self.invoke(model)["verdict"], "fail")
        self.assertIn("timeout", self.invoke(fixture(), "--timeout", "0")["diagnostic"])
        self.assertIn("build", self.invoke(fixture(), "--helper", str(self.root / "absent"))["diagnostic"])

    def test_preserve_existing_directory(self):
        self.model.touch()
        with self.assertRaisesRegex(ValueError, "empty"):
            wire.run(mock.Mock(output=self.root))

    def test_subprocess_exit(self):
        with self.assertRaisesRegex(ValueError, "exited with 3"):
            wire.invoke([sys.executable, "-c", "raise SystemExit(3)"], self.root, 5)

    @unittest.skipUnless(HELPER, "requires kr_wire_antenna")
    def test_preparation_and_unavailable(self):
        missing = ["--nec2c", str(self.root / "absent")]
        self.assertEqual(self.invoke(fixture(), "--prepare", *missing)["verdict"], "prepared")
        deck = (self.out / "fine/model.nec").read_bytes()
        self.assertIn(b"GW 1 43 ", deck)
        self.assertEqual(self.invoke(fixture(), *missing)["verdict"], "unavailable")
        self.assertEqual(deck, (self.out / "fine/model.nec").read_bytes())

    @unittest.skipUnless(HELPER, "requires kr_wire_antenna")
    def test_refuse_before_export_or_solve(self):
        for fields in (dict(topology="chip"), dict(schema_version=2), dict(schema="other"),
                       dict(radius_m=.002), dict(substrate_er=4.2), dict(pcb_trace=True),
                       dict(ground="sommerfeld_norton"), dict(ground="invented"),
                       dict(segments=1.5), dict(segments=1025), dict(stackup=["copper"]),
                       dict(frequency_hz=True), dict(ground="perfect", height_m=.00001)):
            with self.subTest(fields=fields):
                r = self.invoke(fixture(**fields), "--prepare")
                self.assertEqual(r["verdict"], "fail")
                self.assertFalse((self.out / "coarse").exists())
                if "pcb_trace" in fields or "substrate_er" in fields:
                    self.assertIn("FDTD/FEM", r["diagnostic"])

    @unittest.skipUnless(HELPER, "requires kr_wire_antenna")
    def test_synthetic_solve(self):
        real = wire.invoke

        def simulate(command, folder, timeout, data=b""):
            if "-i" in command:
                n = 21 if folder.name == "coarse" else 43
                (folder / "model.out").write_bytes(response(n))
                return b""
            return real(command, folder, timeout, data)

        with mock.patch.object(wire, "invoke", simulate):
            for reference in (50, 75):
                r = self.invoke(fixture(phi_count=1, reference_ohm=reference), "--nec2c", sys.executable)
                self.assertEqual(r["verdict"], "pass")
                fine = r["fine"]
                self.assertAlmostEqual(fine["vswr"], reference/50)
                self.assertEqual(fine["s11_db"] is None, reference == 50)
                self.assertAlmostEqual(fine["pattern"][1]["r_e_theta_v"][1], .5)
                self.assertEqual(len(fine["pattern"]), 19)
                self.assertEqual(max(r["delta"].values()), 0)
                header, point = (self.out / "antenna.s1p").read_text().splitlines()
                self.assertEqual(header, f"# Hz S RI R {reference}")
                self.assertEqual(list(map(float, point.split())), [299792458, *fine["s11"]])
                deck = (self.out / "fine/model.nec").read_bytes()
                for key, value in (("frequency_hz", 1), ("feed_segment", 1),
                                   ("pattern", []), ("impedance_ohm", [1, 2])):
                    with self.assertRaises(ValueError):
                        wire.audit_response(deck, dict(fine, **{key: value}), 299792458)

    @unittest.skipUnless(HELPER and NEC, "requires local nec2c and kr_wire_antenna")
    def test_ideal_live_controls(self):
        for topology, ground, n, gain, z in (("dipole", "free_space", 21, 2.15, 73+42.5j),
                                              ("whip", "perfect", 11, 5.15, 36.5+21.25j)):
            model = fixture(topology=topology, ground=ground, segments=n, phi_count=36)
            r = self.invoke(model)
            self.assertEqual(r["verdict"], "pass", r.get("diagnostic"))
            self.assertLess(abs(complex(*r["fine"]["impedance_ohm"])-z), .08*abs(z))
            self.assertAlmostEqual(r["fine"]["peak_gain_dbi"], gain, delta=.2)
            self.assertEqual(r, self.invoke(model))

    @unittest.skipUnless(HELPER and NEC, "requires local nec2c and kr_wire_antenna")
    def test_live_array_and_ground(self):
        for model in (fixture(topology="yagi", directors=2, spacing_m=.2, reflector_m=.52, director_m=.45),
                      fixture(topology="whip", segments=11),
                      fixture(topology="whip", segments=11, ground="sommerfeld_norton", ground_er=13,
                              height_m=.1, conductivity_s_m=.005),
                      fixture(load_ohm=5, extended_kernel=True, length_m=.48)):
            r = self.invoke(model)
            self.assertEqual(r["verdict"], "pass", r.get("diagnostic"))

    @unittest.skipUnless(HELPER and NEC, "requires local nec2c and kr_wire_antenna")
    def test_live_helix_refinements(self):
        model = fixture(topology="helix", turns=3, pitch_m=.05, coil_radius_m=.02, radius_m=.0001)
        failed = self.invoke(dict(model, segments=31))
        self.assertIn("refinement", failed["diagnostic"])
        self.assertFalse((self.out / "antenna.s1p").exists())
        medium = self.invoke(dict(model, segments=63))
        fine = self.invoke(dict(model, segments=127))
        self.assertEqual(medium["verdict"], "pass")
        self.assertEqual(fine["verdict"], "pass")
        self.assertEqual(medium["fine"], fine["coarse"])

    @unittest.skipUnless(HELPER and NEC, "requires local nec2c and kr_wire_antenna")
    def test_live_large_circumference_helix(self):
        model = fixture(topology="helix", turns=3, pitch_m=.22, coil_radius_m=.15, radius_m=.0001)
        coarse = self.invoke(dict(model, segments=127))
        self.assertLess(coarse["delta"]["peak_gain_db"], .1)
        self.assertIn("feed_current_relative", coarse["diagnostic"])
        self.assertEqual(self.invoke(dict(model, segments=511))["verdict"], "pass")

    @unittest.skipUnless(HELPER and NEC and MINI, "requires both local wire solvers and kr_wire_antenna")
    def test_helix_independent_method(self):
        # MININEC places its pulses at junctions. 128 chords give 127 interior
        # pulses with a centre feed, against NEC's 127 segment centres.
        r = self.invoke(fixture(topology="helix", turns=3, segments=63, radius_m=.0001))
        self.assertEqual(r["verdict"], "pass")
        fine = r["fine"]
        text = subprocess.check_output([MINI, "-f", "299.792458", "-H", "128,.15,.05,.0001,.02,.02",
                                        "--excitation-pulse", "64", "--phi", "0,90,4",
                                        "--theta", "0,10,19"], cwd=self.root, text=True, timeout=60)
        for name, actual in (("IMPEDANCE", fine["impedance_ohm"]), ("CURRENT", fine["currents_a"][63])):
            match = re.search(name + r"\s*=\s*\(\s*(\S+)\s*,\s*(\S+)\s+J\)", text)
            self.assertIsNotNone(match)
            expected = complex(*map(float, match.groups()))
            self.assertLess(abs(complex(*actual)/expected-1), .05)
        rows = [line.split() for line in text.split("PATTERN DATA")[-1].splitlines()[3:] if line.strip()]
        self.assertEqual(len(rows), len(fine["pattern"]))
        for row, p in zip(rows, fine["pattern"]):
            self.assertEqual(list(map(float, row[:2])), [p["theta_deg"], p["phi_deg"]])
            self.assertAlmostEqual(float(row[-1]), p["gain_dbi"], delta=.5)


if __name__ == "__main__":
    unittest.main()
