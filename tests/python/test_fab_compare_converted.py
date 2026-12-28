# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Tests for item 486. Set KR_LIVE_FAB_COMPARE=1 to use KiCad 10.0.9."""

import contextlib
import importlib.util
import io
import json
import os
from pathlib import Path
import shutil
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import fab_compare_converted as fc

GEOMETRY = all(importlib.util.find_spec(name) for name in ("shapely", "gerbonara"))
LAYERS = {"F.Cu": "top.gtl", "B.Cu": "bottom.gbl", "F.Mask": "top.gts",
          "B.Mask": "bottom.gbs", "Edge.Cuts": "outline.gm1"}
BOARD = '(kicad_pcb (layers (0 "F.Cu" signal) (2 "B.Cu" signal)))'
FLASH = "X3000000Y-4000000D03*"
PLOT = """%FSLAX46Y46*%
%MOMM*%
%ADD10R,2X1*%
%LPD*%
D10*
X3000000Y-4000000D03*
M02*
"""
DRILL = """M48
METRIC
T1C0.600
%
G90
T1
X2.0Y-3.0
X5.0Y-7.0G85X8.0Y-7.0
M30
"""


class Project:
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name)
        self.spec = {"project": "radio", "board": "radio.kicad_pcb", "layers": LAYERS.copy(),
                     "drills": ["radio-PTH.drl", "radio-NPTH.drl"], "units": "mm",
                     "origin": "absolute", "tolerance": 0}
        (self.root / self.spec["board"]).write_text(BOARD)
        self.files = {name: PLOT for name in LAYERS.values()}
        self.files.update(dict.fromkeys(self.spec["drills"], DRILL))
        for name, text in self.files.items():
            (self.root / name).write_text(text)
        patch = mock.patch.object(fc.gf, "_run", self.export)
        patch.start()
        self.addCleanup(patch.stop)

    def export(self, cli, *args):
        if args == ("version",):
            return "10.0.9"
        folder = Path(args[args.index("--output") + 1])
        for name, text in self.files.items():
            if name.endswith(".drl") == ("drill" in args):
                (folder / name).write_text(text)

    def check(self, status, **options):
        result = fc.compare(self.spec | options, self.root)
        self.assertEqual(result["status"], status, str(result)[:500])
        return result

class Inputs(Project, unittest.TestCase):
    def test_required_fields(self):
        for name in self.spec:
            with self.subTest(name=name):
                spec = self.spec.copy()
                del spec[name]
                self.assertEqual(fc.compare(spec, self.root)["status"], "incomplete")
        for options in ({"origin": "plot"}, {"units": "mil"}, {"tolerance": -1},
                        {"tolerance": 0.0000001}, {"layers": []}, {"drills": []},
                        {"layers": LAYERS | {"F.Cu": "bottom.gbl"}}, {"drills": ["radio-PTH.drl"]}):
            self.check("incomplete", **options)

    def test_missing_layer(self):
        del self.spec["layers"]["F.Mask"]
        self.assertIn("F.Mask", self.check("incomplete")["error"])
        self.spec["layers"] = LAYERS.copy()
        del self.files["top.gts"]
        self.assertIn("F.Mask", self.check("incomplete")["error"])
        (self.root / "top.gts").unlink()
        self.assertIn("top.gts", self.check("incomplete")["error"])

    def test_incomplete_export(self):
        with mock.patch.object(fc.gf, "_run", return_value="10.0.8"):
            self.assertIn("10.0.9", self.check("incomplete")["error"])
        self.files["radio-PTH.drl"] = "M48"
        self.assertIn("Incomplete", self.check("incomplete")["error"])

    def test_invalid_drill(self):
        for text in (DRILL.replace("METRIC", "INCH"), DRILL.replace("M48", "M48\n; /relative/")):
            (self.root / "radio-PTH.drl").write_text(text)
            self.check("incomplete")

    def test_bad_batch(self):
        batch = self.root / "batch.json"
        batch.write_text("[]")
        with self.assertRaises(SystemExit), contextlib.redirect_stderr(io.StringIO()):
            fc.main([str(batch)])


@unittest.skipUnless(GEOMETRY, "Install Gerbonara and Shapely for the geometry tests")
class Geometry(Project, unittest.TestCase):
    def test_aperture_numbers_and_duplicate_dark_flash(self):
        self.files["top.gtl"] = PLOT.replace("D10", "D47").replace(FLASH, FLASH + "\n" + FLASH)
        result = self.check("pass")
        self.assertEqual((result["differences"], result["layers"], result["drills"]), (0, {}, []))

    def test_clear_then_dark(self):
        self.files["top.gtl"] = PLOT.replace("M02*", "%LPC*%\n" + FLASH + "\n%LPD*%\n" + FLASH + "\nM02*")
        self.check("pass")
        self.files["top.gtl"] = PLOT.replace("M02*", "%LPC*%\n" + FLASH + "\nM02*")
        self.assertEqual(self.check("fail")["layers"]["F.Cu"]["added"], [])

    def test_mask_aperture(self):
        self.files["top.gts"] = PLOT.replace(FLASH, "")
        result = self.check("fail")
        self.assertEqual(result["differences"], 1)
        self.assertEqual(list(result["layers"]), ["F.Mask"])
        region, = result["layers"]["F.Mask"]["lost"]
        self.assertEqual(region["bounds_nm"], [2000000, 3500000, 4000000, 4500000])
        self.assertEqual(len(region["rings_nm"][0]), 5)

    def test_mirror_and_shift(self):
        for x, left in [("-3000000", -4000000), ("6000000", 5000000)]:
            with self.subTest(x=x):
                for name in LAYERS.values():
                    self.files[name] = PLOT.replace("X3000000", "X" + x)
                result = self.check("fail")
                self.assertEqual(result["differences"], 10)
                for layer in LAYERS:
                    change = result["layers"][layer]
                    self.assertEqual(change["added"][0]["bounds_nm"][0], left)
                    self.assertEqual(change["lost"][0]["bounds_nm"][0], 2000000)

    def test_image_commands(self):
        for command, left in [("%MIA1B0*%", -4000000), ("%OFA3B0*%", 5000000)]:
            self.files["top.gtl"] = PLOT.replace("%LPD*%", command + "\n%LPD*%")
            change = self.check("fail")["layers"]["F.Cu"]
            self.assertEqual(change["added"][0]["bounds_nm"][0], left)

    def test_inches(self):
        for name in LAYERS.values():
            (self.root / name).write_text(PLOT.replace("MOMM", "MOIN"))
            self.files[name] = PLOT.replace("2X1", "50.8X25.4").replace(FLASH, "X76200000Y-101600000D03*")
        for name in self.spec["drills"]:
            (self.root / name).write_text(DRILL.replace("METRIC", "INCH"))
            self.files[name] = DRILL.replace("0.600", "15.24").replace("X2.0Y-3.0", "X50.8Y-76.2").replace(
                "X5.0Y-7.0G85X8.0Y-7.0", "X127.0Y-177.8G85X203.2Y-177.8")
        self.check("pass", units="in")

    def test_tolerance(self):
        self.files["outline.gm1"] = PLOT.replace("X3000000", "X3001000")
        self.files["radio-PTH.drl"] = DRILL.replace("X2.0", "X2.001")
        self.assertEqual(self.check("pass", tolerance=0.001)["tolerance_nm"], 1000)
        self.assertEqual(self.check("fail", tolerance=0.000999)["differences"], 3)

    def test_moved_drill(self):
        self.files["radio-PTH.drl"] = DRILL.replace("X2.0Y-3.0", "X2.25Y-2.5")
        change, = self.check("fail")["drills"]
        self.assertEqual((change["plating"], change["kind"], change["span"]), ("PTH", "hole", "1-2"))
        self.assertEqual(change["lost"]["start_nm"], [2000000, 3000000])
        self.assertEqual(change["added"]["bounds_nm"], [1950000, 2200000, 2550000, 2800000])
        self.assertEqual(change["delta_nm"], [250000, -500000])

    def test_slot_length_angle_and_direction(self):
        slot = "X5.0Y-7.0G85X8.0Y-7.0"
        self.files["radio-NPTH.drl"] = DRILL.replace(slot, "X8.0Y-7.0G85X5.0Y-7.0")
        self.check("pass")
        for kind in ("PTH", "NPTH"):
            for end, point in (("X9.0Y-7.0", [9000000, 7000000]), ("X5.0Y-4.0", [5000000, 4000000])):
                self.files[f"radio-{kind}.drl"] = DRILL.replace("X8.0Y-7.0", end)
                change, = self.check("fail")["drills"]
                self.assertEqual((change["plating"], change["kind"]), (kind, "slot"))
                self.assertEqual(change["added"]["end_nm"], point)
            self.files[f"radio-{kind}.drl"] = DRILL

    def test_plating_and_count(self):
        self.files["radio-NPTH.drl"] = DRILL.replace("X2.0Y-3.0", "")
        self.files["radio-PTH.drl"] = DRILL.replace("M30", "X2.0Y-3.0\nM30")
        lost, added = self.check("fail", tolerance=0.001)["drills"]
        self.assertEqual(lost["plating"], "NPTH")
        self.assertNotIn("added", lost)
        self.assertEqual(added["plating"], "PTH")
        self.assertNotIn("lost", added)

    def test_curve_and_stroke(self):
        for aperture, command in [("C,1", FLASH), ("C,1", FLASH.replace("D03", "D02") + "\nX6000000Y-4000000D01*"),
                                  ("C,1X0.5", FLASH)]:
            self.files["top.gtl"] = PLOT.replace("R,2X1", aperture).replace(FLASH, command)
            self.assertTrue(self.check("fail")["layers"]["F.Cu"]["lost"])
        region = "G36*\nX2000000Y-3500000D02*\nX4000000Y-3500000D01*\nX4000000Y-4500000D01*\n"
        region += "X2000000Y-4500000D01*\nX2000000Y-3500000D01*\nG37*"
        self.files["top.gtl"] = PLOT.replace(FLASH, region)
        self.check("pass")

    def test_round_arc_caps(self):
        path = "G75*\nX3000000Y-4000000D02*\nG03X2000000Y-3000000I-1000000J0D01*"
        self.files["top.gtl"] = PLOT.replace("R,2X1", "C,1").replace(FLASH, path)
        changes = self.check("fail")["layers"]["F.Cu"]
        self.assertEqual(min(part["bounds_nm"][0] for part in changes["added"]), 1500000)
        self.assertEqual(min(part["bounds_nm"][1] for part in changes["added"]), 2500000)

    def test_mixed_drill_and_two_possible_matches(self):
        mixed = DRILL.replace("T1C0.600", "; #@! TA.AperFunction,Plated\nT1C0.600\n"
                              "; #@! TA.AperFunction,NonPlated\nT2C0.600")
        mixed = mixed.replace("M30", "T2\nX2.0Y-3.0\nX5.0Y-7.0G85X8.0Y-7.0\nM30")
        (self.root / "combined.drl").write_text(mixed)
        self.check("pass", drills=["combined.drl"])

        def hit(x, y):
            return fc.gf.Hole("PTH", "1-2", 500000, (x, y), (x, y))

        self.assertEqual(fc._match([hit(0, 0), hit(2, 0)], [hit(1, 0), hit(0, 1)], 1), ([], []))

    def test_aperture_hole_does_not_erase_existing_copper(self):
        annulus = "%ADD11C,1X0.5*%\nD11*\n" + FLASH
        self.files["top.gtl"] = PLOT.replace("M02*", annulus + "\nM02*")
        self.check("pass")

    def test_invalid_original(self):
        for text in ("", PLOT.replace("MOMM", "MOIN"), "%TF.FileFunction,Soldermask,Top*%\n" + PLOT,
                     "%TF.SameCoordinates,Shifted*%\n" + PLOT, PLOT.replace("D10*", "D45*"),
                     PLOT.replace(FLASH, FLASH.replace("D03", "D02") + "\nX4000000Y-3000000D01*")):
            (self.root / "top.gtl").write_text(text)
            self.check("incomplete")

    def test_batch(self):
        batch = self.root / "batch.json"
        batch.write_text(json.dumps([self.spec, {"project": "missing"}, self.spec | {"project": "third"}]))
        with contextlib.redirect_stdout(io.StringIO()) as output:
            self.assertEqual(fc.main([str(batch)]), 2)
        self.assertEqual([(r["project"], r["status"]) for r in json.loads(output.getvalue())],
                         [("radio", "pass"), ("missing", "incomplete"), ("third", "pass")])


@unittest.skipUnless(os.environ.get("KR_LIVE_FAB_COMPARE") == "1", "Set KR_LIVE_FAB_COMPARE=1 for KiCad")
class Live(unittest.TestCase):
    def test_pic_programmer(self):
        source = Path("/usr/share/kicad/demos/pic_programmer/pic_programmer.kicad_pcb")
        self.assertEqual(fc.gf._run("kicad-cli", "version"), "10.0.9")
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            board = root / source.name
            shutil.copyfile(source, board)
            project = source.with_suffix(".kicad_pro")
            if project.is_file():
                shutil.copyfile(project, board.with_suffix(".kicad_pro"))
            layers, _, _ = fc.gf._settings(board)
            plots = fc.gf._export("kicad-cli", board, root / "plots", layers, "default", "mm", "absolute")
            spec = {"project": board.stem, "board": board.name, "origin": "absolute", "units": "mm",
                    "tolerance": 0, "layers": {k: "plots/" + v[0][0] for k, v in plots.layers.items()},
                    "drills": ["plots/" + v[0] for v in plots.drills.values()]}
            result = fc.compare(spec, root)
            self.assertEqual(result["status"], "pass", str(result)[:500])
            self.assertEqual(result["differences"], 0)


if __name__ == "__main__":
    unittest.main()
