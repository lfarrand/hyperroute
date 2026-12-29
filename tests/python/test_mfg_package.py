# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Exercise the saved manufacturing packages and the independent KiCad projections."""
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch
from zipfile import ZipFile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT/"tools"))
from verify_mfg_package import (archive, ipc, main, odb, odb_files, read_board, verify_ipc,
                                verify_odb, xml_tree)

SOURCE = ROOT/"tests/fixtures/mfg-mixed.kicad_pcb"


class Manufacturing(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.folder = Path(tmp.name)
        self.path = self.folder/"mixed.kicad_pcb"
        shutil.copyfile(SOURCE, self.path)
        self.board = read_board(self.path)
        self.xml = ipc(self.board)
        self.files = odb(self.board)

    def test_four_layer_board(self):
        self.assertEqual(["F.Cu", "In1.Cu", "In2.Cu", "B.Cu"],
                         [l.name for l in self.board.layers if l.kind == "CONDUCTOR"])
        self.assertEqual(8, len(list(self.board.drills())))
        self.assertEqual([True, False], [c.fitted for c in self.board.parts])
        self.assertEqual(5000001, self.board.tracks[0][2].start[0])
        self.assertIn(b"<PolyStepCurve", self.xml)
        self.assertIn(b"<Arc ", self.xml)
        self.assertIn(b'netPair="USB_N"', self.xml)
        self.assertIn(b'netPair="USB_P"', self.xml)
        self.assertIn(b'<Impedance value="90"', self.xml)
        self.assertIn(b"A 10 -7 14 -7 12 -7", self.files["steps/pcb/layers/in2.cu/features"])
        self.assertIn(b"OC 18 -7 18 -5 Y", self.files["steps/pcb/profile"])
        self.assertIn(b"USB_N", self.files["steps/pcb/eda/data"])
        with patch("socket.socket", side_effect=AssertionError("network")):
            for name in ("assembly.xml", "assembly.zip", "job"):
                path = self.folder/name
                self.assertEqual(0, main(["export", str(self.path), str(path)]))
                self.assertEqual(0, main(["verify", str(self.path), str(path)]))
                if path.is_dir():
                    self.assertEqual(odb_files(path), self.files)
                else:
                    self.assertEqual(path.read_bytes(), self.xml if name.endswith("xml") else archive(self.files))
        self.assertEqual(archive(self.files), archive(dict(reversed(list(self.files.items())))))

    def test_xml_controls(self):
        for before, after in [
            (b'<Layer name="In1.Cu"', b'<Layer name="deleted"'),
            (b'polarity="POSITIVE"', b'polarity="NEGATIVE"'),
            (b'net="USB_P"', b'net="GND"'),
            (b'name="USB_P"', b'name="lost"'),
            (b'pin="1"', b'pin="9"'),
            (b'<Component refDes="U1"', b'<Component refDes="J1"'),
            (b'mirror="true"', b'mirror="false"'),
            (b'layerRef="B.Cu" mountType', b'layerRef="F.Cu" mountType'),
            (b'MILLIMETER', b'INCH'), (b'populate="false"', b'populate="true"'),
            (b'quantity="0"', b'quantity="1"'), (b'A&amp;B', b'other'),
            (b'0.0175', b'0.0176'), (b'FR4', b'other'),
            (b'toLayer="In2.Cu"', b'toLayer="In1.Cu"'),
            (b'platingStatus="NONPLATED"', b'platingStatus="PLATED"'),
            (b'<Hole name="H0" diameter="1"', b'<Hole name="H0" diameter="2"'),
            (b'5.000001', b'5.000002'), (b'centerX="12"', b'centerX="13"'),
            (b'<PolyStepSegment x="17" y="-11"', b'<PolyStepSegment x="16" y="-11"'),
            (b'90 ohm', b'100 ohm'), (b'<Datum ', b'<Datum unknown="1" '),
            (b'<Pad padstackDefRef="PS1"', b'<Pad padstackDefRef="PS7"'),
        ]:
            with self.subTest(before=before):
                self.assertIn(before, self.xml)
                with self.assertRaisesRegex(ValueError, "feature_lost"):
                    verify_ipc(self.board, self.xml.replace(before, after, 1))

    def test_xml_limits(self):
        for data in (b'<!DOCTYPE x [<!ENTITY e SYSTEM "file:///missing">]><x>&e;</x>',
                     b'<!DOCTYPE x SYSTEM "https://invalid.example/"><x/>',
                     b'<?xml-stylesheet href="abc"?>'+self.xml, self.xml.decode().encode("utf-16"),
                     b'<IPC-2581 xmlns="http://webstds.ipc.org/2581">'+b"<a>"*60,
                     b" " * 16000001):
            with self.assertRaises(ValueError):
                xml_tree(data)
        path = self.folder/"bad.xml"
        path.write_bytes(self.xml[:-10])
        self.assertEqual(1, main(["verify", str(self.path), str(path)]))

    def test_odb_controls(self):
        for name, before, after in [
            ("matrix/matrix", b"NAME=IN2.CU", b"NAME=ALT"),
            ("matrix/matrix", b"END_NAME=IN2.CU", b"END_NAME=B.CU"),
            ("matrix/matrix", b"POSITIVE", b"NEGATIVE"),
            ("user/stackup.json", b"FR4", b"Other"),
            ("steps/pcb/eda/data", b"NET USB_P", b"NET missing"),
            ("steps/pcb/eda/data", b"FID C", b"FID H"),
            ("steps/pcb/layers/comp_+_top/components", b"A&B", b"C"),
            ("steps/pcb/layers/comp_+_bot/components", b";0", b";"),
            ("steps/pcb/layers/comp_+_bot/components", b"M U1", b"N U1"),
            ("steps/pcb/layers/comp_+_bot/components", b"14 -7", b"15 -7"),
            ("steps/pcb/layers/comp_+_bot/components", b"TOP 0", b"TOP 1"),
            ("steps/pcb/layers/drill_via_f.cu_in2.cu/tools", b"DRILL_SIZE=0.3", b"DRILL_SIZE=0.4"),
            ("steps/pcb/layers/drill_nonplated_f.cu_b.cu/tools", b"NON_PLATED", b"PLATED"),
            ("steps/pcb/layers/f.cu/features", b"5.000001", b"5.000002"),
            ("steps/pcb/layers/b.cu/features", b"rect1200", b"rect1300"),
            ("steps/pcb/layers/in1.cu/features", b"OS 17", b"OS 16"),
            ("steps/pcb/layers/in2.cu/features", b"12 -7", b"12 -8"),
            ("steps/pcb/profile", b"OC 18", b"OC 19"),
            ("steps/pcb/profile", b"UNITS=MM", b"UNITS=INCH"),
        ]:
            with self.subTest(name=name, before=before):
                self.assertIn(before, self.files[name])
                changed = self.files[name].replace(before, after, 1)
                with self.assertRaisesRegex(ValueError, "feature_lost"):
                    verify_odb(self.board, {**self.files, name: changed})

    def test_unsupported_board_features(self):
        for before, after in [("smd rect", "smd custom"), ("0.0175", "0.0175001"),
                              ("(size 0.8)", "(size 0.8) (remove_unused_layers yes)"),
                              ('(net 3 "USB_N")', ''), ("(drill 1)", "(drill oval 1 2)"),
                              ('(attr smd dnp)', '(attr smd exclude_from_bom)')]:
            self.path.write_text(SOURCE.read_text().replace(before, after, 1))
            with self.assertRaisesRegex(ValueError, "feature_lost"):
                read_board(self.path)

    def test_backdrill_and_rotation(self):
        self.path.write_text(SOURCE.read_text().replace("(drill 0.4)",
                             '(drill 0.4) (backdrill (size 0.5) (layers "B.Cu" "In2.Cu"))')
                             .replace("(at 14 7)", "(at 14 7 90)", 1))
        board = read_board(self.path)
        self.assertEqual(9, len(list(board.drills())))
        self.assertIn(b'<Xform rotation="90" mirror="true"', ipc(board))
        self.assertIn(b'<Backdrill type="MUST_NOT_CUT_LAYER"', ipc(board))
        verify_ipc(board, ipc(board))
        verify_odb(board, odb(board))
        with self.assertRaises(ValueError):
            verify_ipc(board, self.xml)

    def test_archive_limits(self):
        path = self.folder/"job.zip"
        with ZipFile(path, "w") as z:
            z.writestr("../outside", b"data")
        with self.assertRaises(ValueError):
            odb_files(path)
        self.assertFalse((self.folder/"outside").exists())

    def test_live_kicad(self):
        cli = shutil.which("kicad-cli")
        if not cli and os.environ.get("KR_REQUIRE_LIVE") != "1":
            self.skipTest("kicad-cli is not installed")
        self.assertTrue(cli)
        self.assertEqual("10.0.9", subprocess.check_output([cli, "version"], text=True).strip())
        self.cross_check(cli)
        self.path.write_text(SOURCE.read_text().replace("(at 14 7)", "(at 14 7 90)", 1)
                             .replace("(at 0 -2) (size 1.2", "(at 1 -2 90) (size 1.2"))
        self.cross_check(cli)

    def cross_check(self, cli):
        for fmt, opts, name in (("ipc2581", ["--version", "C"], "cross.xml"),
                                ("odb", ["--compression", "zip"], "cross.zip")):
            path = self.folder/name
            subprocess.run([cli, "pcb", "export", fmt, *opts, "--precision", "6", "-o", str(path),
                            str(self.path)], check=True, timeout=120)
            self.assertEqual(0, main(["cross-check", str(self.path), str(path)]))
            self.assertEqual(1, main(["verify", str(self.path), str(path)]))
            if fmt == "ipc2581":
                saved = path.read_bytes()
                path.write_bytes(saved.replace(b'polarity="POSITIVE"', b'polarity="NEGATIVE"'))
            else:
                job = odb_files(path)
                job["steps/pcb/eda/data"] = job["steps/pcb/eda/data"].replace(b"NET USB_N", b"NET LOST")
                path.write_bytes(archive(job))
            self.assertEqual(1, main(["cross-check", str(self.path), str(path)]))
            path.unlink()


if __name__ == "__main__":
    unittest.main()
