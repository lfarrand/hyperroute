#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Check the certificates from the command line. Set KR_CERT_DEMOS for the two live plots."""
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
from verify_gerber_netlist import verify

HEAD = "%FSLAX46Y46*%\n%MOMM*%\n%ADD10C,0.000100*%\n%LPD*%D10*"
TRACK = "X0Y0D02*X1000Y0D01*"
PINS = "pin 1 0 0 A 1 N\npin 1 1000 0 B 1 N\n"


@unittest.skipUnless(os.environ.get("KR_ROUTER"), "Set KR_ROUTER to the program path")
class Certificates(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)

    def run_case(self, expected, body, pins=PINS, extra="", before="", plot=None):
        (self.root / "front").write_text(HEAD + body + "M02*" if plot is None else plot, encoding="utf-8")
        spec = self.root / "spec"
        spec.write_text(before + "layer front\n" + extra + pins, encoding="utf-8")
        run = subprocess.run([os.environ["KR_ROUTER"], "--certify-gerber-netlist", str(spec)],
                             text=True, capture_output=True, check=False)
        self.assertEqual(run.returncode, {"certified": 0, "failed": 3, "inconclusive": 2}[expected],
                         run.stderr + run.stdout[:500])
        result = json.loads(run.stdout)
        self.assertEqual(verify(result, spec), expected)
        return result

    def test_witnesses(self):
        self.run_case("certified", TRACK)
        self.run_case("failed", "X0Y0D03*X1000Y0D03*")
        self.run_case("failed", TRACK + "%LPC*%G36*X500Y-60D02*X501Y-60D01*Y60D01*X500D01*Y-60D01*G37*")
        self.run_case("failed", TRACK + "%ADD11C,0.000002*%%LPC*%D11*X500Y-60D02*Y60D01*")
        self.run_case("inconclusive", "%AMUNKNOWN*1,1,1,0,0*%")
        self.run_case("inconclusive", TRACK + "%LPC*%X500Y0D03*")
        self.run_case("failed", "%TF.FilePolarity,Negative*%%ADD11R,0.000010X0.000400*%D11*X500Y0D03*",
                      before="outline -100 -100 1100 100\n")
        self.run_case("failed", "%TO.P,B,1*%X0Y0D03*%TD*%" + TRACK)
        self.run_case("failed", "X0Y0D03*")
        for x in (90, 95, 101):
            self.run_case("certified" if x > 100 else "failed", f"X0Y0D03*X{x}Y0D03*",
                          f"pin 1 0 0 A 1 N\npin 1 {x} 0 B 1 M\n")

    def test_drills(self):
        (self.root / "back").write_text(HEAD + TRACK + "M02*", encoding="utf-8")
        (self.root / "hole").write_text("M48\nMETRIC,TZ\nT1C0.000020\n%\nT1\nX0.0005Y0.0\nM30\n",
                                        encoding="utf-8")
        for plating, verdict in (("pth", "certified"), ("npth", "failed")):
            self.run_case(verdict, TRACK, PINS.replace("pin 1 1000", "pin 2 1000"),
                          f"layer back\n{plating} hole\n")

    def test_saved_tool_and_span(self):
        for name in ("inner", "back"):
            (self.root / name).write_text(HEAD + TRACK + "M02*", encoding="utf-8")
        hole = self.root / "hole"
        data = ("M48\n;#@! TF.FileFunction,MixedPlating,1,2,Blind\n;DRILL_SPAN=1-2\nFMAT,2\nMETRIC\n"
                ";#@! TA.AperFunction,NonPlated,NPTH,ComponentDrill\nT2C0.000020\n;#@! TD.AperFunction\n"
                ";#@! TA.AperFunction,Plated,Blind,ViaDrill\nT1C0.000020\n%\nG90\nG05\n"
                "T2\nX0.002Y0.0G85X0.003Y0.0\nT1\nG00X0.0004Y0.0\nM15\nG01X0.0005Y0.0\nM16\nM30\n")
        hole.write_text(data, encoding="utf-8")
        extra = "layer inner\nlayer back\nmixed hole 1 2\n"
        report = self.run_case("certified", TRACK, PINS.replace("pin 1 1000", "pin 2 1000"), extra)
        spec = self.root / "spec"
        saved = self.root / "report.json"
        saved.write_text(json.dumps(report), encoding="utf-8")

        def read():
            return json.loads(saved.read_text(encoding="utf-8"))

        verifier = Path(__file__).resolve().parents[2] / "tools" / "verify_gerber_netlist.py"
        command = [sys.executable, str(verifier), str(saved), "--manifest", str(spec)]
        self.assertEqual(subprocess.run(command, capture_output=True).returncode, 0)
        with self.assertRaises(ValueError):
            verify(read())
        for key in ("tools", "hits"):
            altered = read()
            altered["drills"][0][key][0]["tool"] = 9
            with self.assertRaises(ValueError):
                verify(altered, spec)
        for bound in ("must", "may"):
            altered = read()
            altered[bound]["atoms"][-1]["span"] = [1, 3]
            with self.assertRaises(ValueError):
                verify(altered, spec)
        altered = read()
        altered["must"]["pairs"].append([2, 3, "C", [400, 10]])
        with self.assertRaises(ValueError):
            verify(altered, spec)
        for change in (data.replace("T1\nG00", "T2\nG00"), data.replace("M16\n", ""),
                       data.replace("T1C0.000020", "T1C0.000030"), data.replace("1-2", "1-3"),
                       data.replace("Plated,Blind", "NonPlated,Blind")):
            hole.write_text(change, encoding="utf-8")
            with self.assertRaises(ValueError):
                verify(read(), spec)
        hole.write_text(data, encoding="utf-8")
        report["drills"][0]["tools"][0]["tool"] = 2
        saved.write_text(json.dumps(report), encoding="utf-8")
        self.assertEqual(subprocess.run(command, capture_output=True).returncode, 2)

    def test_replay_single_type_and_buried(self):
        for name in ("inner1", "inner2", "back"):
            (self.root / name).write_text(HEAD + TRACK + "M02*", encoding="utf-8")
        layers = "layer inner1\nlayer inner2\nlayer back\n"
        hole = self.root / "hole"
        hole.write_text("M48\n;TYPE=PLATED\n;#@! TF.FileFunction,Plated,2,3,Buried\n"
                        "METRIC\nT1C0.00002\n%\nT1\nX0.0005Y0.0\nM30\n", encoding="utf-8")
        self.run_case("failed", TRACK, PINS.replace("pin 1 1000", "pin 2 1000"), layers + "pth hole\n")
        self.run_case("certified", TRACK, "pin 2 0 0 A 1 N\npin 3 1000 0 B 1 N\n", layers + "pth hole 2 3\n")

    def test_aligned_blind_holes_do_not_form_a_through_barrel(self):
        for name in ("inner1", "inner2", "back"):
            (self.root / name).write_text(HEAD + TRACK + "M02*", encoding="utf-8")
        for name in ("top.drl", "bottom.drl"):
            (self.root / name).write_text("M48\n; aligned holes\nMETRIC\nT1C0.00002\n%\nT1\nX0.0005Y0.0\nM30\n",
                                          encoding="utf-8")
        layers = "layer inner1\nlayer inner2\nlayer back\n"
        extra = layers + "pth top.drl 1 2\npth bottom.drl 3 4\n"
        report = self.run_case("failed", TRACK, PINS.replace("pin 1 1000", "pin 4 1000"), extra)
        self.assertEqual(report["faults"][0]["kind"], "open")
        self.run_case("inconclusive", TRACK, extra=extra.replace("3 4", "2 4"))

    def test_tie(self):
        pins = "pin 1 0 0 J 1 N\npin 1 1000 0 J 2 M\ntie J 1 2\n"
        body = "%TO.P,J,1*%X0Y0D03*%TD*%%TO.P,J,2*%X1000Y0D03*%TD*%%TO.C,J*%" + TRACK + "%TD*%"
        self.run_case("certified", body, pins)
        self.run_case("failed", body.replace("TO.C,J", "TO.C,K"), pins)
        self.run_case("failed", body + "X500Y0D02*Y500D01*", pins + "pin 1 500 500 X 1 X\n")

    def test_reject_a_false_proof(self):
        report = self.run_case("failed", "X0Y0D03*X95Y0D03*", "pin 1 0 0 A 1 N\npin 1 95 0 B 1 M\n")
        report["must"]["pairs"][0][-1] = [50.0, 0]
        with self.assertRaises(ValueError):
            verify(report)
        report["must"]["pairs"][0][-1] = [0, 0]
        with self.assertRaises(ValueError):
            verify(report)
        report = self.run_case("certified", "X0Y0D03*X72Y72D03*", "pin 1 0 0 A 1 N\npin 1 72 72 B 1 M\n")
        report["may"]["pairs"][0][-1] = [1, 0]
        with self.assertRaises(ValueError):
            verify(report)
        report["may"]["pairs"].clear()
        with self.assertRaises(ValueError):
            verify(report)
        report = self.run_case("failed", "X0Y0D03*X1000Y0D03*")
        report["faults"][0]["nm"][0] = [1, 0]
        with self.assertRaises(ValueError):
            verify(report)

    @unittest.skipUnless(os.environ.get("KR_CERT_DEMOS"), "Set KR_CERT_DEMOS to the KiCad demos folder")
    def test_inject_faults_in_plots(self):
        self.assertEqual(subprocess.check_output(["kicad-cli", "version"], text=True).strip(), "10.0.9")
        for board in ("pic_programmer/pic_programmer", "stickhub/StickHub"):
            source = Path(os.environ["KR_CERT_DEMOS"]) / (board + ".kicad_pcb")
            dest = self.root / source.stem
            subprocess.run(["kicad-cli", "pcb", "export", "gerbers", "--layers", "F.Cu", "--precision", "6",
                            "--no-protel-ext", "--disable-aperture-macros", "-o", str(dest) + os.sep,
                            str(source)], check=True)
            file, = dest.glob("*.gbr")
            plot = file.read_text(encoding="utf-8")
            # Use a round flash from the plot. Move a copy to give a 5 nm short.
            tools = dict(re.findall(r"%ADD(\d+)C,(\d+\.\d{6})\*%", plot))
            for line in plot.splitlines():
                select = re.fullmatch(r"D(\d+)\*", line)
                if select:
                    tool = select[1]
                flash = re.fullmatch(r"X(-?\d+)Y(-?\d+)D03\*", line)
                if flash and tool in tools:
                    break
            else:
                self.fail("No round flash in " + board)
            x, y = map(int, flash.groups())
            width = int(tools[tool].replace(".", ""))
            pins = f"pin 1 {x} {y} A 1 N\npin 1 {x + width - 5} {y} B 1 M\n"
            extra = f"X{x + width - 5}Y{y}D03*"
            # The full plots contain arcs. Never certify a fault in an unsupported plot.
            self.run_case("inconclusive", "", pins, plot=plot.replace(line, line + "\n" + extra, 1))
            # Isolate the original flash and tool to check the exact fault and its control.
            original = f"%FSLAX46Y46*%%MOMM*%%ADD{tool}C,{tools[tool]}*%%LPD*%D{tool}*" + line
            fault = self.run_case("failed", "", pins, plot=original + extra + "M02*")
            self.assertEqual(fault["faults"][0]["kind"], "short")
            self.run_case("certified", "", pins, plot=original + f"X{x + width + 1}Y{y}D03*M02*")


if __name__ == "__main__":
    unittest.main()
