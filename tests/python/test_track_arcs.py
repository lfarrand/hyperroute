#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""A track arc of the input board stays an obstacle with its true shape (plan item 384).

KiCad writes a track arc to the DSN as one straight line. The live tests need KiCad 10 with pcbnew
and a router in KR_ROUTER. They are mandatory when KR_REQUIRE_LIVE=1."""
import json
import math
import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
import unittest.mock

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "tools"))

import kicad_roundtrip as kr  # noqa: E402

try:
    import pcbnew
except Exception:  # noqa: BLE001
    pcbnew = None

ROUTER = os.environ.get("KR_ROUTER", "")
LIVE = pcbnew is not None and shutil.which("kicad-cli") is not None and os.path.isfile(ROUTER)
ERRORS = {"shorting_items", "clearance", "tracks_crossing", "hole_clearance"}


def write_board(folder, locked=False, arc=True):
    """Net K has a half circle with a radius of 5 mm. The straight path of net S crosses it."""
    def pad(ref, net, x, y):
        return (f'(footprint "T:P" (layer "F.Cu") (at {x} {y}) (property "Reference" "{ref}" (at 0 0) (layer "F.SilkS"))\n'
                f' (pad "1" thru_hole circle (at 0 0) (size 1 1) (drill 0.5) (layers "*.Cu" "*.Mask") (net "{net}")))\n')
    track = ('(arc (start 10 10) (mid 15 15) (end 20 10) (width 0.25)' if arc else
             '(segment (start 10 10) (end 20 10) (width 0.25)')
    path = os.path.join(folder, "arc.kicad_pcb")
    with open(path, "w", encoding="utf-8") as f:
        f.write('(kicad_pcb (version 20260206) (generator "pcbnew") (generator_version "10.0") (general (thickness 1.6)) (paper "A4")\n'
                '(layers (0 "F.Cu" signal) (2 "B.Cu" signal) (1 "F.Mask" user) (3 "B.Mask" user) (5 "F.SilkS" user) (25 "Edge.Cuts" user))\n'
                '(gr_rect (start 0 0) (end 30 25) (stroke (width 0.1) (type default)) (fill none) (layer "Edge.Cuts"))\n'
                + pad("K1", "K", 10, 10) + pad("K2", "K", 20, 10) + pad("S1", "S", 15, 12.5) + pad("S2", "S", 15, 20)
                + track + (' (locked yes)' if locked else '') + ' (layer "F.Cu") (net "K") (uuid "00000000-0000-4000-8000-000000000001"))\n)\n')
    with open(os.path.join(folder, "arc.kicad_pro"), "w", encoding="utf-8") as f:
        json.dump({"board": {"design_settings": {"rules": {"min_clearance": 0.2}}},
                   "net_settings": {"classes": [{"name": "Default", "clearance": 0.2, "track_width": 0.25,
                                                 "via_diameter": 0.6, "via_drill": 0.3}], "meta": {"version": 4}}}, f)
    return path


def wires(dsn):
    """The points of each wire in a DSN, without an order."""
    with open(dsn, encoding="utf-8") as f:
        text = f.read()
    unit = re.search(r"\(resolution\s+(\w+)\s+(\d+)\)", text)
    assert unit and unit[1] == "um", "A DSN of KiCad uses um"
    segments = set()
    for path in re.findall(r"\(wire\s+\(path\s+\S+\s+[\d.]+\s+([-\d.\s]+)\)", text):
        v = [round(float(x), 1) for x in path.split()]
        points = list(zip(v[::2], v[1::2]))
        segments |= {frozenset(pair) for pair in zip(points, points[1:])}
    return segments


@unittest.skipUnless(LIVE or os.environ.get("KR_REQUIRE_LIVE") == "1", "needs KiCad 10 with pcbnew and KR_ROUTER")
class TrackArcLiveTests(unittest.TestCase):
    def route(self, folder, *args):
        done = subprocess.run([ROUTER, *args, "--threads", "1", "--net-layers", "S:F.Cu"],
                              capture_output=True, text=True, timeout=120, cwd=folder)
        self.assertEqual(done.returncode, 0, done.stdout + done.stderr)

    def check(self, board):
        """KiCad finds no error, and copper of net K is at the middle of the arc."""
        result = kr.drc(board)
        self.assertFalse(set(result["violation_types"]) & ERRORS, result["violation_types"])
        self.assertEqual(result["unconnected"], 0)
        loaded = pcbnew.LoadBoard(board)
        tracks = [t for t in loaded.GetTracks() if t.GetNetname() == "K"]
        self.assertTrue(any(t.HitTest(pcbnew.VECTOR2I(15000000, 15000000)) for t in tracks))
        for t in tracks:
            if t.Type() == pcbnew.PCB_ARC_T:
                continue
            for p in (t.GetStart(), t.GetEnd()):  # Each chord ends on the arc.
                self.assertLess(abs(math.hypot(p.x - 15e6, p.y - 10e6) - 5e6), 200)

    def test_chords_keep_the_track_properties(self):
        for locked in (False, True):
            with self.subTest(locked=locked), tempfile.TemporaryDirectory() as td:
                board = pcbnew.LoadBoard(write_board(td, locked))
                kr.track_arcs_to_chords(pcbnew, board)
                tracks = list(board.GetTracks())
                self.assertGreater(len(tracks), 16)
                for track in tracks:
                    self.assertEqual(track.Type(), pcbnew.PCB_TRACE_T)
                    self.assertEqual(track.GetNetname(), "K")
                    self.assertEqual(track.GetLayer(), pcbnew.F_Cu)
                    self.assertEqual(track.GetWidth(), 250000)
                    self.assertEqual(track.IsLocked(), locked)

    def test_the_two_readers_give_the_same_chords(self):
        with tempfile.TemporaryDirectory() as td:
            src = write_board(td)
            found = []
            for no_swig in (False, True):
                dsn = os.path.join(td, f"{no_swig}.dsn")
                kr.export_for_routing(src, dsn, reader=kr.BoardReader(no_swig))
                found.append(wires(dsn))
            self.assertGreater(len(found[0]), 16)
            self.assertEqual(found[0], found[1])

    def test_a_new_track_does_not_cross_the_arc(self):
        for no_swig in (False, True):
            for locked in (False, True):
                with self.subTest(no_swig=no_swig, locked=locked), tempfile.TemporaryDirectory() as td:
                    src, reader = write_board(td, locked), kr.BoardReader(no_swig)
                    dsn, ses, out = (os.path.join(td, name) for name in ("a.dsn", "a.ses", "out.kicad_pcb"))
                    kr.export_for_routing(src, dsn, reader=reader)
                    self.route(td, "--input", dsn, "--output", ses)
                    kr.import_ses(src, ses, out, reader=reader)
                    self.check(out)

    def test_a_dsn_file_of_kicad_with_the_board_file(self):
        # KiCad writes this DSN. The router gets the shape of the arc from --pcb-in.
        with tempfile.TemporaryDirectory() as td:
            src = write_board(td)
            dsn, ses, out = (os.path.join(td, name) for name in ("a.dsn", "a.ses", "out.kicad_pcb"))
            self.assertTrue(pcbnew.ExportSpecctraDSN(pcbnew.LoadBoard(src), dsn))
            self.assertEqual(len(wires(dsn)), 1)
            self.route(td, "--input", dsn, "--output", ses, "--pcb-in", src, "--pcb-out", out)
            shutil.copy(os.path.join(td, "arc.kicad_pro"), os.path.join(td, "out.kicad_pro"))
            self.check(out)

    def test_a_board_without_an_arc_has_the_same_dsn(self):
        with tempfile.TemporaryDirectory() as td:
            src = write_board(td, arc=False)
            a, b = os.path.join(td, "a", "x.dsn"), os.path.join(td, "b", "x.dsn")
            for path in (a, b):
                os.makedirs(os.path.dirname(path))
            kr.export_for_routing(src, a, reader=kr.BoardReader(False))
            with unittest.mock.patch.object(kr, "track_arcs_to_chords"):
                kr.export_for_routing(src, b, reader=kr.BoardReader(False))
            with open(a, "rb") as f, open(b, "rb") as g:
                self.assertEqual(f.read().split(b"\n")[1:], g.read().split(b"\n")[1:])  # Line 1 has the file name.


if __name__ == "__main__":
    unittest.main()
