#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Plan item 267: both session importers keep the IPC-4761 protection type of a via."""
import contextlib
import io
import os
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "tools"))

import kicad_noswig as ns  # noqa: E402
import kicad_roundtrip as kr  # noqa: E402

FIXTURES = os.path.join(ROOT, "tests", "fixtures", "via_protection")
NAMES = ("tented_only", "filled_capped", "not_stated")
FIELDS = ("tenting", "covering", "plugging", "capping", "filling")


def read(name):
    with open(os.path.join(FIXTURES, name + ".kicad_pcb"), encoding="utf-8") as f:
        return f.read()


def session(x_mm):
    x = round(x_mm * 10000)
    return f"""(session a.ses (base_design a.dsn) (routes (resolution um 10) (parser (host_cad "test"))
      (library_out (padstack "Via[0-1]_600:300_um" (shape (circle F.Cu 6000 0 0))
        (shape (circle B.Cu 6000 0 0)) (attach off)))
      (network_out (net SIG (wire (path F.Cu 2500 50000 -50000 {x} -50000))
        (wire (path B.Cu 2500 {x} -50000 150000 -50000)) (via "Via[0-1]_600:300_um" {x} -50000)))))"""


def fields(text):
    """The protection fields of the one via, without white space."""
    via, = ns.parse_board(text)["vias"]
    return ["".join(text[n.start:n.end].split()) for n in via["node"].items[1:] if n.is_list and n.head in FIELDS]


def defaults(setup, version=20260206):
    text = f'(kicad_pcb (version {version}) (layers (0 "F.Cu" signal) (2 "B.Cu" signal)) {setup})'
    state = ns._default_via_protection(ns.parse_board(text))
    return sorted(k if isinstance(k, str) else " ".join(k) for k, on in state.items() if on)


class TextImport(unittest.TestCase):
    def imported(self, name, x_mm):
        err = io.StringIO()
        with contextlib.redirect_stderr(err):
            out = ns.import_ses_text(read(name), session(x_mm))
        return out, err.getvalue()

    def test_fixtures_keep_the_type_of_a_via_that_stays(self):
        for name in NAMES:
            # A DSN export and a session can move a coordinate by less than 1 um.
            for x_mm in (10, 10.0006):
                with self.subTest(name=name, x_mm=x_mm):
                    out, err = self.imported(name, x_mm)
                    self.assertEqual(fields(out), fields(read(name)))
                    self.assertEqual(err, "")

    def test_only_a_type_that_differs_from_the_board_is_a_loss(self):
        for name in NAMES:
            with self.subTest(name=name):
                out, err = self.imported(name, 12)
                self.assertEqual(fields(out), [])
                self.assertEqual("via_protection_dropped: 1 via(s)" in err, name == "filled_capped")
        self.assertIn("SIG at (10, 5) mm", self.imported("filled_capped", 12)[1])

    def test_board_defaults_agree_with_kicad(self):
        both = ["tenting back", "tenting front"]
        self.assertEqual(defaults(""), both)
        self.assertEqual(defaults("(setup (tenting front))"), ["tenting front"])
        self.assertEqual(defaults("(setup (tenting (front no) (back yes)))"), ["tenting back"])
        self.assertEqual(defaults("(setup (tenting none))"), [])
        self.assertEqual(defaults("(setup (tenting front back) (pcbplotparams (viasonmask yes)))"), [])
        self.assertEqual(defaults("(setup (plugging (front yes) (back no)) (capping yes) (filling yes))"),
                         ["capping", "filling", "plugging front"] + both)
        self.assertEqual(defaults("(setup (capping yes) (covering front))", version=20241229), both)


class PcbnewImport(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        try:
            import pcbnew
        except ImportError:
            raise unittest.SkipTest("pcbnew is not installed")
        if not hasattr(pcbnew.PCB_VIA, "GetFillingMode"):
            raise unittest.SkipTest("KiCad 10 is necessary")
        cls.pcbnew = pcbnew

    def modes(self, board):
        via, = [t for t in board.GetTracks() if t.Type() == self.pcbnew.PCB_VIA_T]
        return [getattr(via, f"Get{name}Mode")() for name, _ in kr.VIA_PROTECTION]

    def test_fixtures_return_from_kicad_without_change(self):
        with tempfile.TemporaryDirectory() as tmp:
            ses, out = os.path.join(tmp, "a.ses"), os.path.join(tmp, "a.kicad_pcb")
            for name in NAMES:
                before = self.modes(self.pcbnew.LoadBoard(os.path.join(FIXTURES, name + ".kicad_pcb")))
                for x_mm in (10, 12):
                    with self.subTest(name=name, x_mm=x_mm):
                        with open(ses, "w", encoding="utf-8") as f:
                            f.write(session(x_mm))
                        board = self.pcbnew.LoadBoard(os.path.join(FIXTURES, name + ".kicad_pcb"))
                        err = io.StringIO()
                        with contextlib.redirect_stderr(err):
                            self.assertTrue(kr.import_session(self.pcbnew, board, ses))
                        self.assertTrue(self.pcbnew.SaveBoard(out, board))
                        self.assertEqual(self.modes(self.pcbnew.LoadBoard(out)), before if x_mm == 10 else [0] * 8)
                        self.assertEqual("via_protection_dropped" in err.getvalue(),
                                         x_mm == 12 and name == "filled_capped")


if __name__ == "__main__":
    unittest.main()
