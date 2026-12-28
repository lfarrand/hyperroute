#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Tests for item 508. Set KR_LIVE_GERBER=1 for the two KiCad demos."""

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

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent.parent / "tools"))
sys.path.insert(0, str(HERE))
import fab_output_check as fab
import gerber_freshness as gf
import test_review_record as review

FUNCTIONS = {"front.gtl": "Copper,L1,Top", "rear.gbl": "Copper,L2,Bot",
             "top.gts": "Soldermask,Top", "bottom.gbs": "Soldermask,Bot", "edge.gm1": "Profile,NP"}
BOARD = '(kicad_pcb (layers (0 "F.Cu" signal) (2 "B.Cu" signal)))'
ART = """%TF.GenerationSoftware,KiCad,Pcbnew,10.0.9*%
%TF.CreationDate,2026-12-22T19:33:50+00:00*%
%TF.SameCoordinates,Original*%
%TF.FileFunction,{}*%
G04 Created by KiCad (PCBNEW 10.0.9) date 2026-12-22 19:33:50*
%FSLAX46Y46*%
%MOMM*%
X100Y200D02*
X200Y300D01*
M02*
"""


def drill(kind, tools, hits, unit="METRIC"):
    return (f"M48\n; DRILL file KiCad 10.0.9 date 2026-12-22T19:33:49\n"
            f"; #@! TF.FileFunction,{kind},1,2\nFMAT,2\n{unit}\n{tools}\n%\nG90\nG05\n{hits}\nM30\n")


PTH = drill("Plated", "; #@! TA.AperFunction,Plated,PTH,ViaDrill\nT1C1.270", "T1\nX25.4Y-12.7")
NPTH = drill("NonPlated", "T1C2.540", "T1\nX50.8Y25.4")
MIXED = drill("MixedPlating", "; #@! TA.AperFunction,Plated,PTH,ViaDrill\nT3C0.05\n"
              "; #@! TA.AperFunction,NonPlated,NPTH,ComponentDrill\nT4C0.1",
              "T4\nX2.0Y1.0\nT3\nX1.0Y-0.5", "INCH")


def snapshot(folder):
    return {p.name: p.read_bytes() for p in folder.iterdir() if p.is_file()}


class Compare(unittest.TestCase):
    def setUp(self):
        work = tempfile.TemporaryDirectory()
        self.addCleanup(work.cleanup)
        self.root = Path(work.name)
        self.board = self.root / "board.kicad_pcb"
        self.board.write_text(BOARD)
        self.board.with_suffix(".kicad_pro").write_text("{}")
        self.folder = self.root / "mfg"
        self.folder.mkdir()
        for name, function in FUNCTIONS.items():
            (self.folder / name).write_text(ART.format(function))
        (self.folder / "p.drl").write_text(PTH)
        (self.folder / "n.drl").write_text(NPTH)
        self.reference = snapshot(self.folder)
        self.args = ["--pcb", str(self.board), "--check-gerber-freshness", str(self.folder)]
        self.calls = []

    def export(self, cli, *args):
        if args == ("version",):
            return "10.0.9"
        self.calls.append(args)
        copy = Path(args[-1])
        self.assertNotEqual(copy, self.board)
        self.assertEqual(copy.read_bytes(), self.board.read_bytes())
        self.assertTrue(copy.with_suffix(".kicad_pro").is_file())
        output = Path(args[args.index("--output") + 1])
        for name, data in self.reference.items():
            if name.endswith(".drl") == (args[2] == "drill"):
                (output / name).write_bytes(data)

    def check(self, status):
        before = snapshot(self.folder), snapshot(self.root)
        with mock.patch.object(gf, "_run", self.export):
            result = gf.check(self.board, self.folder)
        self.assertEqual(before, (snapshot(self.folder), snapshot(self.root)))
        self.assertEqual(result["status"], status, gf.summary(result))
        return result

    def replace(self, name, old, new):
        path = self.folder / name
        text = path.read_text()
        self.assertIn(old, text)
        path.write_text(text.replace(old, new))

    def test_default_and_renamed_exports(self):
        self.assertEqual(self.check("fresh")["export_mode"], "default")
        self.assertEqual(len(self.calls), 2)
        self.assertIn("F.Cu,B.Cu,F.Mask,B.Mask,Edge.Cuts", self.calls[0])
        for name in ("front.gtl", "p.drl", "n.drl"):
            (self.folder / name).rename(self.folder / (name + ".data"))
        self.replace("top.gts", "%TF.FileFunction,Soldermask,Top*%", "G04 #@! TF.FileFunction,Soldermask,Top*")
        self.replace("rear.gbl", "%TF.FileFunction,Copper,L2,Bot*%", "G04 Layer: B.Cu*")
        self.replace("edge.gm1", "%TF.FileFunction,Profile,NP*%", "")
        self.replace("bottom.gbs", "2026-12-22", "2026-12-27")
        (self.folder / "notes.txt").write_text("Keep this file.")
        (self.folder / "legend.gto").write_text(ART.format("Legend,Top"))
        self.check("fresh")

    def test_use_board_parameters_if_default_does_not_match(self):
        self.replace("front.gtl", "X100", "X700")
        self.board.write_text(BOARD[:-1] + "(setup (pcbplotparams (useauxorigin yes))))")

        def export(cli, *args):
            result = self.export(cli, *args)
            if "--board-plot-params" in args:
                output = Path(args[args.index("--output") + 1])
                shutil.copyfile(self.folder / "front.gtl", output / "front.gtl")
            return result

        with mock.patch.object(gf, "_run", export):
            result = gf.check(self.board, self.folder)
            self.assertEqual(result["status"], "fresh")
            self.assertEqual(result["export_mode"], "board")
            self.assertIn("plot", self.calls[-1])

    def test_all_changed_layers(self):
        for name in ("front.gtl", "rear.gbl", "top.gts", "bottom.gbs", "edge.gm1"):
            self.replace(name, "X100", "X101")
        result = self.check("stale")
        self.assertEqual([s.split(":")[0] for s in result["changed_layers"]],
                         ["B.Cu", "B.Mask", "Edge.Cuts", "F.Cu", "F.Mask"])
        self.assertEqual(result, self.check("stale"))

    def test_holes(self):
        for old, new, key, expected in (("25.4", "25.401", "start_nm", (25401000, -12700000)),
                                        ("1.270", "1.271", "diameter_nm", 1271000)):
            with self.subTest(key=key):
                (self.folder / "p.drl").write_text(PTH.replace(old, new))
                report = self.check("stale")
                self.assertEqual(report["extra_holes"][0][key], expected)
                self.assertEqual(len(report["missing_holes"]), 1)
        (self.folder / "p.drl").write_text(PTH.replace("M30", "X25.4Y-12.7\nM30"))
        self.assertEqual(len(self.check("stale")["extra_holes"]), 1)
        (self.folder / "p.drl").write_text(PTH.replace("X25.4Y-12.7", ""))
        self.replace("n.drl", "M30", "T1\nX25.4Y-12.7\nM30")
        self.replace("n.drl", "2.540", "1.270")
        self.assertIn("NPTH", gf.summary(self.check("stale")))

    def test_inch_combined_and_plating_only_change(self):
        for name in ("p.drl", "n.drl"):
            (self.folder / name).unlink()
        (self.folder / "all.bin").write_text(MIXED)
        self.check("fresh")
        self.replace("all.bin", "Plated,PTH", "NonPlated,NPTH")
        report = self.check("stale")
        self.assertEqual(len(report["missing_holes"]), 1)
        self.assertEqual(report["missing_holes"][0]["plating"], "PTH")
        self.assertEqual(report["extra_holes"][0]["plating"], "NPTH")

    def test_kicad_inch_precision(self):
        # KiCad rounds 1 mm to 0.0394 in. Keep the original precision of each export.
        self.reference["p.drl"] = PTH.replace("1.270", "1.000").encode()
        (self.folder / "p.drl").write_text(drill("Plated", "T1C0.0394", "T1\nX1.0Y-0.5", "INCH"))
        (self.folder / "n.drl").write_text(drill("NonPlated", "T1C0.1", "T1\nX2.0Y1.0", "INCH"))

        def export(cli, *args):
            result = self.export(cli, *args)
            if "in" in args:
                output = Path(args[args.index("--output") + 1])
                for name in ("p.drl", "n.drl"):
                    shutil.copyfile(self.folder / name, output / name)
            return result

        with mock.patch.object(gf, "_run", export):
            report = gf.check(self.board, self.folder)
        self.assertEqual(report["status"], "fresh")
        self.assertEqual(report["drill_units"], "in")

    def test_slot_forms(self):
        first = PTH.replace("Y-12.7", "Y-12.7G85X30.0Y-12.7")
        second = PTH.replace("X25.4Y-12.7", "G00X30.0Y-12.7\nM15\nG01X25.4Y-12.7\nM16\nG05")
        self.assertEqual(gf._drill(Path("one"), first), gf._drill(Path("two"), second))
        (self.folder / "p.drl").write_text(second)
        self.assertEqual(self.check("stale")["extra_holes"][0]["end_nm"], (30000000, -12700000))

    def test_missing_extra_and_ambiguous(self):
        (self.folder / "top.gts").unlink()
        (self.folder / "p.drl").unlink()
        (self.folder / "another").write_text(ART.format("Copper,L1,Top"))
        (self.folder / "bad.gbr").write_text("M02*")
        (self.folder / "internal.g2").write_text(ART.format("Copper,L3,Inr"))
        (self.folder / "extra.drl").write_text(NPTH)
        report = self.check("incomplete")
        self.assertEqual(report["missing"], ["F.Mask", "PTH drills 1-2"])
        for message in ("Ambiguous F.Cu", "bad.gbr", "In2.Cu: internal.g2", "extra.drl", "n.drl"):
            self.assertIn(message, gf.summary(report))

    def test_drill_origin_and_board_settings(self):
        setup = "(setup (aux_axis_origin 1 2) (pcbplotparams (useauxorigin no)))"
        self.board.write_text(BOARD[:-1] + setup + ")")
        self.replace("p.drl", "X25.4Y-12.7", "X24.4Y-10.7")
        self.replace("n.drl", "X50.8Y25.4", "X49.8Y27.4")
        report = self.check("age_unknown")
        self.assertIn("different board origin", gf.summary(report))
        self.board.write_text(BOARD[:-1] + setup.replace("no", "yes") + ")")
        self.assertEqual(gf._settings(self.board)[1:], ((-1000000, 2000000), True))

    def test_unsupported_reference_and_extra_drill_file(self):
        (self.folder / "blind.drl").write_text(PTH.replace("1,2", "1,3"))
        (self.folder / "maps").mkdir()
        del self.reference["top.gts"]
        self.reference["bad.gbr"] = b"M02*"
        report = self.check("incomplete")
        self.assertIn("blind.drl", report["extra"])
        self.assertIn("reference for F.Mask", gf.summary(report))

    def test_drill_without_file_function(self):
        self.replace("p.drl", "; #@! TF.FileFunction,Plated,1,2", "")
        (self.folder / "p.drl").rename(self.folder / "demo-PTH.drl")
        self.check("fresh")

    def test_unknown_age(self):
        for name, old, new in (("front.gtl", "KiCad", "Other"), ("top.gts", "10.0.9", "10.0.8"),
                               ("edge.gm1", "Original", "Offset"), ("n.drl", "KiCad", "Other"),
                               ("p.drl", "G90", "G91"), ("p.drl", "G90", "; #@! TF.SameCoordinates,Offset\nG90")):
            self.replace(name, old, new)
            self.assertIn(name, gf.summary(self.check("age_unknown")))
            (self.folder / name).write_bytes(self.reference[name])
        with mock.patch.object(gf, "_run", return_value="10.0.8"):
            self.assertEqual(gf.check(self.board, self.folder)["status"], "age_unknown")

    def test_invalid_inputs(self):
        with self.assertRaises(ValueError):
            gf.check(self.board, self.root / "absent")
        for text in ("", "(kicad_pcb (layers (0 F.Cu signal)))"):
            self.board.write_text(text)
            with self.assertRaises(ValueError):
                gf._settings(self.board)
        for text in (PTH.replace("M30", ""), PTH.replace("G90", "R2X1Y2"),
                     PTH.replace("T1\n", "T9\n"), PTH.replace("METRIC", "INCH,LZ"),
                     PTH.replace("1.270", "0.0"), PTH.replace("Plated,PTH", "NonPlated,NPTH"),
                     PTH.replace("25.4", "25400"), MIXED.replace("; #@! TA.AperFunction,Plated,PTH,ViaDrill", ""),
                     PTH.replace("M30", "G00X1.0Y2.0\nM30"), PTH.replace("Plated,1", "Other,1"),
                     PTH.replace("FMAT", "; TF.FileFunction,Plated,1,2\nFMAT")):
            with self.subTest(text=text), self.assertRaises(ValueError):
                gf._drill(Path("file"), text)
        with self.assertRaises(ValueError):
            gf._artwork("G04 end*")
        with self.assertRaises(ValueError):
            gf._layer(Path("bad.gbr"), "%TF.FileFunction,Unknown*%")
        self.assertEqual(gf._layer(Path("test.g1"), ""), "In1.Cu")

    def test_cli(self):
        out = self.root / "report.json"
        with mock.patch.object(gf, "_run", self.export), contextlib.redirect_stderr(io.StringIO()) as err:
            with contextlib.redirect_stdout(io.StringIO()) as stream:
                self.assertEqual(fab.main(self.args), 0)
            self.assertEqual(json.loads(stream.getvalue())["status"], "fresh")
            self.replace("edge.gm1", "X100", "X102")
            self.assertEqual(fab.main(self.args + ["--json", str(out)]), 2)
            self.assertEqual(json.loads(out.read_text())["status"], "stale")
            self.assertIn("Edge.Cuts", err.getvalue())
            before = snapshot(self.folder), snapshot(self.root)
            for target in (self.board, self.folder / "new.json", self.folder / "edge.gm1"):
                self.assertEqual(fab.main(self.args + ["--json", str(target)]), 64)
            self.assertEqual(fab.main(self.args[2:]), 64)
            with mock.patch.object(tempfile, "gettempdir", return_value=str(self.folder)):
                self.assertEqual(fab.main(self.args), 64)
            self.assertEqual(before, (snapshot(self.folder), snapshot(self.root)))

    def test_cli_error(self):
        with mock.patch.object(subprocess, "run", return_value=subprocess.CompletedProcess([], 1, "", "plot failed")):
            with self.assertRaisesRegex(RuntimeError, "plot failed"):
                gf._run("kicad-cli", "version")
        with mock.patch.object(subprocess, "run", return_value=subprocess.CompletedProcess([], 0, "10.0.9\n", "")):
            self.assertEqual(gf._run("kicad-cli", "version"), gf.VERSION)


class Review(review.Run):
    def test_section(self):
        report = {"status": "stale", "export_mode": "board", "changed_layers": ["F.Cu: <test>"]}
        with mock.patch.object(gf, "check", return_value=report) as check:
            code, out, err = self.main("--audit-json", self.path("audit.json"),
                                       "--check-gerber-freshness", self.path("mfg"))
            self.assertEqual(code, 0, err)
            check.assert_called_once_with(self.path("demo.routed.kicad_pcb"), self.path("mfg"), "kicad-cli")
            self.assertEqual(json.loads(out)["gerber_freshness"], "stale")
            record = self.load("demo.review.json")
            self.assertEqual(review.schema_errors(record, review.SCHEMA), [])
            self.assertEqual(record["gerber_freshness"], report)
            self.assertIn("&lt;test&gt;", Path(self.path("demo.review.html")).read_text(encoding="utf-8"))
        self.assertEqual(self.main("--audit-json", self.path("audit.json"), "--check-gerber-freshness", self.dir)[0], 1)
        with self.assertRaises(review.rr.ReviewRecordError):
            self.record(gerber_dir=self.path("absent"))


@unittest.skipUnless(os.environ.get("KR_LIVE_GERBER") == "1", "Set KR_LIVE_GERBER=1 for KiCad 10.0.9")
class Live(unittest.TestCase):
    def test_pic_programmer(self):
        self.exercise("pic_programmer/pic_programmer.kicad_pcb")

    def test_stickhub(self):
        self.exercise("stickhub/StickHub.kicad_pcb")

    def exercise(self, name):
        self.assertEqual(subprocess.check_output(["kicad-cli", "version"], text=True).strip(), gf.VERSION)
        source = Path("/usr/share/kicad/demos") / name
        with tempfile.TemporaryDirectory() as work:
            board = Path(work) / source.name
            shutil.copyfile(source, board)
            project = source.with_suffix(".kicad_pro")
            if project.exists():
                shutil.copyfile(project, board.with_suffix(".kicad_pro"))
            original = board.read_text(encoding="utf-8")
            folder = Path(work) / "plots"
            folder.mkdir()

            def verify(status):
                before = snapshot(folder), snapshot(board.parent)
                report = gf.check(board, folder)
                self.assertEqual(before, (snapshot(folder), snapshot(board.parent)))
                self.assertEqual(report["status"], status, gf.summary(report)[:2000])
                return report

            subprocess.run(["kicad-cli", "pcb", "export", "gerbers", "--layers",
                            "F.Cu,B.Cu,F.Mask,B.Mask,Edge.Cuts", "--output", folder, board], check=True)
            subprocess.run(["kicad-cli", "pcb", "export", "drill", "--excellon-separate-th",
                            "--output", folder, board], check=True)
            verify("fresh")
            for n, path in enumerate(sorted(folder.iterdir())):
                if path.suffix != ".gbrjob":
                    path.rename(folder / f"renamed-{n}.data")
            verify("fresh")
            front = folder / gf._read(folder).layers["F.Cu"][0][0]
            saved = front.read_text(encoding="utf-8")
            dated = re.sub(r"\d{4}-\d\d-\d\d", "2001-01-01", saved)
            self.assertNotEqual(dated, saved)
            front.write_text(dated, encoding="utf-8")
            verify("fresh")
            front.write_text(saved.replace("KiCad", "Foreign"), encoding="utf-8")
            verify("age_unknown")
            front.write_text(saved, encoding="utf-8")
            for pattern, delta, key in ((r"(\(segment\s+\(start\s+)([\d.]+)", 0.1, "changed_layers"),
                                        (r"(\(via\s+\(at[^)]*\)\s+\(size[^)]*\)\s+\(drill\s+)([\d.]+)",
                                         0.05, "missing_holes")):
                edited, count = re.subn(pattern, lambda m: m[1] + f"{float(m[2]) + delta:.4f}", original, count=1)
                self.assertEqual(count, 1)
                board.write_text(edited, encoding="utf-8")
                self.assertTrue(verify("stale")[key])
                board.write_text(original, encoding="utf-8")
            for path in folder.iterdir():
                if path.read_bytes().startswith(b"M48"):
                    path.unlink()
            subprocess.run(["kicad-cli", "pcb", "export", "drill", "--excellon-units", "in",
                            "--output", folder, board], check=True)
            verify("fresh")


if __name__ == "__main__":
    unittest.main()
