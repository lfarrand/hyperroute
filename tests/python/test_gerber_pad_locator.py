# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Check pad selection. Set KR_LIVE_GERBER=1 to check KiCad exports."""

import contextlib
import hashlib
import io
import os
from pathlib import Path
import shutil
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest import mock

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[1] / "tools"))
sys.path.insert(0, str(HERE))
import gerber_pad_locator as g
import test_gerber_freshness as fixture


BOARD = """(kicad_pcb (version 20240108) (generator pcbnew)
 (general (thickness 1.6)) (paper "A4")
 (layers (0 "F.Cu" signal) (2 "B.Cu" signal)
 (13 "F.Paste" user) (15 "B.Paste" user) (5 "F.Mask" user) (7 "B.Mask" user)
 (25 "Edge.Cuts" user))
 (setup (pad_to_mask_clearance 0))
 (footprint "Test:R" (layer "B.Cu") (at 20 15 90)
 (property "Reference" "R1" (at 0 0 90) (layer "B.SilkS"))
 (pad "1" smd rect (at 0 -10 90) (size 2 2) (layers "B.Cu" "B.Mask" "B.Paste"))
 (pad "2" smd rect (at 0 10 90) (size 2 2) (layers "B.Cu" "B.Mask" "B.Paste")))
 (footprint "Test:J" (layer "F.Cu") (at 20 20)
 (property "Reference" "J1" (at 0 0 0) (layer "F.SilkS"))
 (pad "1" thru_hole circle (at 0 0) (size 2 2) (drill 1) (layers "*.Cu" "*.Mask")))
 (gr_rect (start 5 5) (end 35 25) (stroke (width 0.1) (type default)) (fill no) (layer "Edge.Cuts")))"""

FLASH = "%ADD10R,2X2*%\nD10*\nX10000000Y-15000000D03*\nX30000000Y-15000000D03*\n"
ROUND = "%ADD11C,2*%\nD11*\nX20000000Y-20000000D03*\n"
REGION = """G36*
X9000000Y-14000000D02*
X11000000D01*
Y-16000000D01*
X9000000D01*
Y-14000000D01*
G37*
"""


def plot(function, commands):
    return fixture.ART.format(function).split("X100Y200")[0] + commands + "M02*\n"


class LocatorTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.board = Path(tmp.name) / "board.kicad_pcb"
        self.board.write_text(BOARD)
        self.folder = Path(tmp.name) / "plots"
        self.folder.mkdir()
        self.art = {name: plot(function, (FLASH if name in ("rear.gbl", "bottom.gbs") else "") + ROUND)
                    for name, function in fixture.FUNCTIONS.items()}
        self.art["solder.data"] = plot("Paste,Bot", FLASH)
        self.art["front.gtp"] = plot("Paste,Top", "")
        self.art["holes.drl"] = fixture.drill("Plated", "T1C1.0", "T1\nX20.0Y-20.0")
        self.save()
        patch = mock.patch.object(g.gf, "_run", self.export)
        patch.start()
        self.addCleanup(patch.stop)

    def save(self):
        for name, text in self.art.items():
            (self.folder / name).write_text(text)

    def export(self, cli, *args):
        if args == ("version",):
            return g.gf.VERSION
        self.assertNotEqual(Path(args[-1]), self.board)
        self.assertEqual(Path(args[-1]).read_bytes(), self.board.read_bytes())
        target = Path(args[args.index("--output")+1])
        for name, text in self.art.items():
            if name.endswith(".drl") == (args[2] == "drill"):
                (target / name).write_text(text)

    def open(self):
        return g.Locator(self.board, self.folder)

    def test_round_trip(self):
        loc = self.open()
        self.assertEqual(loc.revision, hashlib.sha256(self.board.read_bytes()).hexdigest())
        first, second, through = loc.pads
        self.assertEqual(first.center, (10000000, 15000000))
        self.assertEqual(second.center, (30000000, 15000000))
        self.assertEqual(through.layers, ("F.Cu", "B.Cu", "F.Mask", "B.Mask", "Drill"))
        for pad in loc.pads:
            for layer, match in loc.forward(pad).items():
                with self.subTest(pad=pad.key, layer=layer):
                    self.assertEqual(match.status, "unique")
                    aperture, = match.apertures
                    self.assertEqual(aperture.kind, "drill" if layer == "Drill" else "flash")
                    self.assertEqual(loc.reverse(layer, aperture=aperture), match)
                    self.assertIs(loc.selected, pad)
                    self.assertEqual(loc.reverse(layer, pixel=loc.plot_camera.screen(pad.center)), match)

    def test_independent_mirrors(self):
        loc = self.open()
        pad = loc.pads[0]
        loc.plot_camera = g.Camera(1e-5, 400, 0, True)
        self.assertEqual(loc.reverse("B.Cu", pixel=(300, 150)).pads, (pad,))
        self.assertIs(loc.selected, pad)
        loc.board_camera = g.Camera(2e-5, 900, -20, True)
        loc.plot_camera = g.Camera(3e-5, -12, 72)
        self.assertIs(loc.selected, pad)
        self.assertEqual(loc.pick_board((700, 280)).pads, (pad,))
        self.assertEqual(loc.reverse("B.Mask", pixel=(288, 522)).pads, (pad,))
        self.assertEqual(loc.pick_board((0, 0)).status, "missing")
        self.assertEqual(loc.reverse("B.Cu", pixel=(0, 0)).status, "missing")
        with self.assertRaises(ValueError):
            g.Camera(0).board((0, 0))
        with self.assertRaises(ValueError):
            loc.reverse("B.Cu")
        with self.assertRaises(ValueError):
            loc.forward(None)

    def test_overlap_away_from_centres(self):
        self.board.write_text(BOARD.replace("(at 0 10 90)", "(at 0 -8.5 90)"))
        self.art["rear.gbl"] = plot("Copper,L2,Bot", FLASH.replace("X30000000", "X11500000"))
        self.save()
        loc = self.open()
        match = loc.forward(loc.pads[0])["B.Cu"]
        self.assertEqual(match.status, "ambiguous")
        self.assertEqual(match.pads, loc.pads[:2])
        self.assertEqual(len(match.apertures), 2)
        loc = self.open()
        self.assertEqual(loc.reverse("B.Cu", pixel=(108, 150)), match)
        self.assertEqual(loc.pick_board((108, 150)).status, "ambiguous")
        self.assertIsNone(loc.selected)
        for obj in loc.reverse("B.Cu", pixel=(108, 150)).apertures:
            self.assertEqual(loc.reverse("B.Cu", aperture=obj), match)
            self.assertIsNone(loc.selected)

    def test_duplicate_apertures_and_duplicate_pads(self):
        self.art["rear.gbl"] = plot("Copper,L2,Bot", FLASH + "X10000000Y-15000000D03*\n")
        self.save()
        loc = self.open()
        result = loc.reverse("B.Cu", pixel=(100, 150))
        self.assertEqual((result.status, len(result.pads), len(result.apertures)), ("ambiguous", 1, 2))
        self.board.write_text(BOARD.replace("(at 0 10 90)", "(at 0 -10 90)"))
        loc = self.open()
        hit = loc.reverse("B.Mask", pixel=(100, 150))
        self.assertEqual((hit.status, hit.pads), ("ambiguous", loc.pads[:2]))
        self.assertIsNone(loc.selected)

    def test_unnamed_region_and_missing_paste(self):
        self.art["rear.gbl"] = plot("Copper,L2,Bot", REGION)
        self.art["solder.data"] = plot("Paste,Bot", "")
        self.save()
        loc = self.open()
        pad = loc.pads[0]
        matches = loc.forward(pad)
        self.assertEqual(matches["B.Paste"], g.Match("missing"))
        self.assertEqual(matches["B.Mask"].apertures[0].kind, "flash")
        self.assertEqual(matches["B.Cu"].apertures[0].kind, "region")
        self.assertEqual(loc.reverse("B.Cu", pixel=(91, 159)), g.Match(
            "unique", (pad,), matches["B.Cu"].apertures))
        self.assertEqual(loc.reverse("B.Cu", pixel=(89, 159)).status, "missing")
        (self.folder / "solder.data").unlink()
        loc = self.open()
        self.assertEqual(loc.forward(loc.pads[0])["B.Paste"].status, "missing")

    def test_conflicting_pin_and_off_centre_flash(self):
        for commands in (FLASH.replace("D10*", "D10*\n%TO.P,R1,2*%"),
                         FLASH.replace("X10000000", "X10000001")):
            self.art["rear.gbl"] = plot("Copper,L2,Bot", commands)
            self.save()
            loc = self.open()
            self.assertEqual(loc.reverse("B.Cu", pixel=(100, 150)).status, "ambiguous")
            self.assertIsNone(loc.selected)

    def test_same_bounds_do_not_prove_the_same_outline(self):
        cut_corner = REGION.replace("X11000000D01*", "X10000000D01*\nX11000000Y-15000000D01*")
        self.art["rear.gbl"] = plot("Copper,L2,Bot", cut_corner)
        self.art["solder.data"] = plot("Paste,Bot", "%TO.C,R2*%\n" + FLASH + "%TD*%\n")
        self.save()
        loc = self.open()
        for layer in ("B.Cu", "B.Paste"):
            self.assertEqual(loc.reverse(layer, pixel=(100, 150)).status, "ambiguous")
            self.assertIsNone(loc.selected)

    def test_change_during_selection(self):
        loc = self.open()
        original = loc._match

        def change(layer, hits):
            self.board.write_text(BOARD + "\n")
            return original(layer, hits)

        with mock.patch.object(loc, "_match", change), self.assertRaises(g.StalePlot):
            loc.reverse("B.Cu", pixel=(100, 150))

    def test_refuse_new_revision_before_each_selection(self):
        loc = self.open()
        pad = loc.pads[0]
        loc.forward(pad)
        self.board.write_text(BOARD + "\n")
        for lookup in (lambda: loc.selected, lambda: loc.forward(pad),
                       lambda: loc.reverse("B.Cu", pixel=(100, 150)), lambda: loc.pick_board((100, 150))):
            with self.assertRaisesRegex(g.StalePlot, "stale_plot"):
                lookup()
        self.board.write_text(BOARD)
        self.assertIsNone(loc.selected)
        self.board.with_suffix(".kicad_pro").write_text("{}")
        with self.assertRaises(g.StalePlot):
            loc.forward(pad)
        loc = self.open()
        (self.folder / "holes.drl").unlink()
        with self.assertRaises(g.StalePlot):
            loc.reverse("Drill", pixel=(200, 200))
        self.board.unlink()
        with self.assertRaises(g.StalePlot):
            loc.forward(pad)

    def test_refuse_wrong_set(self):
        for name, old, new in (("rear.gbl", "L2", "L7"), ("rear.gbl", "X10000000", "X10000001"),
                               ("solder.data", "2X2", "3X3"), ("holes.drl", "T1C1", "T1C2")):
            with self.subTest(name=name):
                (self.folder / name).write_text(self.art[name].replace(old, new))
                with self.assertRaisesRegex(g.StalePlot, "stale_plot"):
                    self.open()
                self.save()
        (self.folder / "duplicate.gbp").write_text(self.art["solder.data"])
        with self.assertRaises(g.StalePlot):
            self.open()
        with mock.patch.object(g.gf, "_run", return_value="10.0.8"), self.assertRaises(g.StalePlot):
            self.open()

    def exercise_view(self, view):
        loc = view.locator
        first = loc.pads[0]
        view.layer.set("B.Cu")
        view.pick(0, loc.board_camera.screen(first.center))
        self.assertIn("B.Cu  unique  flash", view.message.get())
        self.assertIn("solder.data", view.message.get())
        view.mirror(1)
        view.start(SimpleNamespace(x=40, y=30))
        event = SimpleNamespace(x=52, y=34)
        view.pan(0, event)
        view.zoom(1, event, True)
        self.assertIs(loc.selected, first)
        view.pick(1, loc.plot_camera.screen(loc.pads[1].center))
        self.assertIs(loc.selected, loc.pads[1])
        view.pick(1, (-500, -500))
        self.assertEqual(view.message.get(), "missing")
        self.board.write_text(BOARD + "\n")
        view.pick(1, (100, 100))
        self.assertIn("stale_plot", view.message.get())
        self.assertFalse(view.matches)

    def test_controls_without_display(self):
        tk = mock.MagicMock()

        def variable(root, value):
            var = SimpleNamespace(value=value)
            var.get = lambda: var.value
            var.set = lambda v: setattr(var, "value", v)
            return var

        tk.StringVar.side_effect = variable
        tk.Canvas.return_value.winfo_width.return_value = 480
        with mock.patch.dict(sys.modules, {"tkinter": tk}):
            self.exercise_view(g.View(tk.Tk(), self.open()))
            self.board.write_text(BOARD)
            g.main([str(self.board), str(self.folder)])
            tk.Tk.return_value.mainloop.assert_called_once()
            with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
                g.main([str(self.board), str(self.folder / "absent")])

    @unittest.skipUnless(sys.platform == "win32", "Use the Windows desktop for this check")
    def test_windows_controls(self):
        import tkinter as tk
        root = tk.Tk()
        self.addCleanup(root.destroy)
        root.withdraw()
        view = g.View(root, self.open())
        root.update_idletasks()
        self.exercise_view(view)

    def test_shapes(self):
        oval = g._flash("O", [400, 200], 20, 30)
        self.assertTrue(oval.contains((220, 30)))
        self.assertFalse(oval.contains((220, 130)))
        canvas = mock.Mock()
        g._draw(canvas, g.Camera(), oval, "red")
        canvas.create_line.assert_called_once()
        rounded = g._flash("RoundRect", [10, -50, -30, 50, -30, 50, 30, -50, 30], 0, 0)
        self.assertTrue(rounded.contains((0, 40)))
        self.assertFalse(rounded.contains((60, 40)))
        with self.assertRaises(ValueError):
            g._flash("Unknown", [], 0, 0)
        for body in ("G37*", "G36*", "G36*\nX1Y2D02*\nG03*\nX2Y3D01*",
                     "%LPC*%", "X1D03*", "X1Y1D03*"):
            with self.subTest(body=body), self.assertRaises(ValueError):
                list(g._gerber("test", plot("Copper,L1,Top", body+"\n")))
        with self.assertRaises(ValueError):
            list(g._gerber("test", "%MOIN*%"))


@unittest.skipUnless(os.environ.get("KR_LIVE_GERBER") == "1", "Set KR_LIVE_GERBER=1 for KiCad 10.0.9")
class Live(unittest.TestCase):
    def exercise(self, source=None):
        self.assertEqual(g.gf._run("kicad-cli", "version"), "10.0.9")
        with tempfile.TemporaryDirectory() as tmp:
            board = Path(tmp) / (source.name if source else "bottom.kicad_pcb")
            if source:
                shutil.copyfile(source, board)
                if source.with_suffix(".kicad_pro").exists():
                    shutil.copyfile(source.with_suffix(".kicad_pro"), board.with_suffix(".kicad_pro"))
            else:
                board.write_text(BOARD)
            folder = Path(tmp) / "fabrication"
            layers = g.gf._settings(board)[0] + list(g.PASTE)
            g.gf._export("kicad-cli", board, folder, layers, "default", "mm", "absolute")
            loc = g.Locator(board, folder)
            loc.plot_camera = g.Camera(1e-5, 500, 50, True)
            required = ("B.Cu", "B.Mask", "Drill") if source else ("B.Cu", "B.Mask", "B.Paste")
            for pad in loc.pads:
                if not all(layer in pad.layers for layer in required):
                    continue
                matches = loc.forward(pad)
                if all(matches[layer].status == "unique" for layer in required):
                    for layer in required:
                        result = loc.reverse(layer, pixel=loc.plot_camera.screen(pad.center))
                        self.assertEqual(result, matches[layer])
                        self.assertIs(loc.selected, pad)
                    break
            else:
                self.fail(f"No pad has a unique match on {required}")
            board.write_bytes(board.read_bytes() + b"\n")
            with self.assertRaises(g.StalePlot):
                loc.reverse("B.Cu", pixel=(0, 0))

    def test_bottom_export(self):
        self.exercise()

    def test_ecc83_export(self):
        self.exercise(Path("/usr/share/kicad/demos/ecc83/ecc83-pp.kicad_pcb"))


if __name__ == "__main__":
    unittest.main()
