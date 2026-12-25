# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Item 374. Run directly under KiCad 10.0.9. Only synthetic boards in a temporary directory."""
import json
from pathlib import Path
import subprocess
import tempfile
import unittest


def board(layer="F.Cu", inner=False, gap=0.5, extra="", second=None):
    layers = '(4 "In1.Cu" signal "GND") (6 "In2.Cu" signal)' if inner else ""
    if second is None:
        second = f'(segment (start 5 {10+gap}) (end 15 {10+gap}) (width 0.2) (layer "{layer}") (net 2))'
    return f"""(kicad_pcb (version 20260206) (generator "test")
    (general (thickness 1.6)) (paper "A4")
    (layers (0 "F.Cu" signal) {layers} (2 "B.Cu" signal) (25 "Edge.Cuts" user))
    (net 0 "") (net 1 "A") (net 2 "B")
    (gr_rect (start 0 0) (end 30 30) (stroke (width 0.05) (type solid)) (fill no) (layer "Edge.Cuts"))
    (segment (start 5 10) (end 15 10) (width 0.2) (layer "{layer}") (net 1))
    {second} {extra})"""


def via(kind="", layers="F.Cu B.Cu", drill=0.3, x=20, net=1):
    return f'(via {kind} (at {x} 10) (size 1) (drill {drill}) (layers {layers}) (net {net}))'


class Reference(unittest.TestCase):
    def drc(self, rule, **kw):
        # A separate width rule detects rejection of the whole file even when the CLI exits 0.
        with tempfile.TemporaryDirectory() as d:
            base = Path(d) / "probe"
            base.with_suffix(".kicad_pcb").write_text(board(**kw), encoding="utf-8")
            base.with_suffix(".kicad_pro").write_text("{}", encoding="utf-8")
            base.with_suffix(".kicad_dru").write_text(
                '(version 1)\n(rule sentinel (constraint track_width (min 1mm)))\n' + rule, encoding="utf-8")
            subprocess.run(["kicad-cli", "pcb", "drc", "--format", "json", "--severity-all",
                            "-o", "out.json", "probe.kicad_pcb"], cwd=d, capture_output=True, check=True)
            return [v["type"] for v in json.loads((Path(d) / "out.json").read_text(encoding="utf-8"))["violations"]]

    def test_clearance(self):
        for clause, active, valid in [
                ("", True, True), ("(layer GND)", True, True), ("(layer In1.Cu)", True, True),
                ("(layer inner)", True, True), ("(layer outer)", False, True),
                ('(layer "inner")', False, False), ('(layer "outer")', False, False),
                ("(layer B.Cu)", False, True), ('(condition "L == \'In1.Cu\'")', True, True),
                ('(condition "A.Layer == \'In1.Cu\'")', True, True),
                ('(condition "A.Layer == \'GND\'")', True, True),
                ('(condition "A.Footprint == \'U1\'")', False, False),
                *[(f"(layer {x})", False, False) for x in ("all", "outer_layers", "inner_layers", "f.cu", "", "bogus")]]:
            for gap in (0.5, 2):
                with self.subTest(clause=clause, gap=gap):
                    v = self.drc(f"(rule r {clause} (constraint clearance (min 1mm)))",
                                 layer="In1.Cu", inner=True, gap=gap)
                    self.assertEqual("track_width" in v, valid, v)
                    self.assertEqual("clearance" in v, active and gap < 1, v)

    def test_syntax(self):
        for name in ("A", "absent"):
            v = self.drc(f"""(rule stop (condition "A.NetName == '{name}'") (constraint disallow track))""")
            self.assertIn("track_width", v)
            self.assertEqual("items_not_allowed" in v, name == "A", v)
        for rule, valid in [
                ('(rule r (constraint assertion "A.Width > 0.1mm"))', True),
                ('(rule r (constraint zone_connection solid))', True),
                ('(rule r (condition "A.fromTo(\'U1-1\', \'U2-1\')") (constraint clearance (min 1mm)))', True),
                ('(assign_component_class HV (condition "A.Reference == \'U1\'"))', False),
                ('(rule r (constraint min_resolved_spokes 4))', True),
                ('(rule r (constraint unknown (min 1mm)))', False),
                ('(rule r (constraint via_drill (min 1mm)))', False),
                ('(rule r (constraint clearance (opt 1mm)))', True)]:
            for gap in (0.5, 2):
                with self.subTest(rule=rule, gap=gap):
                    v = self.drc(rule, gap=gap)
                    self.assertEqual("track_width" in v, valid, v)
                    self.assertNotIn("clearance", v)

    def test_unreadable_project(self):
        # KiCad's CLI accepts the board even when its project path is a directory.
        for directory in (False, True):
            with tempfile.TemporaryDirectory() as d:
                base = Path(d) / "probe"
                base.with_suffix(".kicad_pcb").write_text(board(), encoding="utf-8")
                if directory:
                    base.with_suffix(".kicad_pro").mkdir()
                result = subprocess.run(["kicad-cli", "pcb", "drc", "--format", "json",
                                         "-o", "out.json", "probe.kicad_pcb"], cwd=d, capture_output=True)
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertTrue((Path(d) / "out.json").is_file())

    def test_vias(self):
        for item, shape in [("through", via()), ("blind", via("blind", "F.Cu In1.Cu")),
                            ("buried", via("buried", "In1.Cu In2.Cu")), ("micro", via("micro", "F.Cu In1.Cu"))]:
            for banned in ("through", "blind", "buried", "micro"):
                with self.subTest(item=item, banned=banned):
                    v = self.drc(f"(rule r (constraint disallow {banned}_via))", inner=True, extra=shape)
                    self.assertEqual("items_not_allowed" in v, banned == item, v)
        for drill in (0.3, 0.6):
            v = self.drc("(rule r (constraint hole_size (min 0.5mm)))", extra=via(drill=drill))
            self.assertEqual("drill_out_of_range" in v, drill < 0.5, v)
        for distance in (3.299, 3.3, 3.301, 5):
            v = self.drc("(rule r (constraint hole_to_hole (min 3mm)))", extra=via() + via(x=20+distance))
            self.assertEqual("hole_to_hole" in v, distance < 3.3, v)
        for distance in (3.249, 3.25, 3.251):
            v = self.drc("(rule r (constraint hole_clearance (min 3mm)))", second=via(x=15+distance, net=2))
            self.assertEqual("hole_clearance" in v, distance < 3.25, v)

    def test_netless(self):
        for gap in (0.8, 2):
            for shape in [via(x=15+gap, net=0),
                          f'(segment (start 5 {10+gap}) (end 15 {10+gap}) (width 0.2) (layer "F.Cu") (net 0))',
                          f'(gr_line (start 5 {10+gap}) (end 15 {10+gap}) (stroke (width 0.2) (type solid)) (layer "F.Cu"))']:
                with self.subTest(shape=shape):
                    v = self.drc("(rule r (constraint clearance (min 1mm)))", second=shape)
                    self.assertEqual("clearance" in v, gap < 1, v)

    def test_inner_pads(self):
        # Only the primitive reaches the track. The 0.2 mm anchor stays clear in both cases.
        for y in (9.4, 7):
            footprint = f"""(footprint "L:P" (layer "F.Cu") (at 10 {y})
                (pad "" smd custom (at 0 0) (size 0.2 0.2) (layers "*In.Cu")
                (options (clearance outline) (anchor circle))
                (primitives (gr_rect (start -0.1 0) (end 0.1 0.7) (width 0) (fill yes)))))"""
            v = self.drc("", layer="In1.Cu", inner=True, second=footprint)
            self.assertEqual("shorting_items" in v, y == 9.4, v)
        for y in (10.55, 13):
            for pad in ['np_thru_hole circle (drill 0.4) (layers "*In.Cu")', 'np_thru_hole circle (drill 0.4)',
                        'smd custom (layers "*In.Cu") (options (clearance outline) (anchor circle))']:
                with self.subTest(y=y, pad=pad):
                    footprint = f"""(footprint "L:P" (layer "F.Cu") (at 10 {y})
                        (pad "" {pad} (at 0 0) (size 1.2 1.2)))"""
                    v = self.drc("", layer="In1.Cu", inner=True, second=footprint)
                    self.assertEqual("shorting_items" in v, y < 11, v)


if __name__ == "__main__":
    if subprocess.check_output(["kicad-cli", "version"], text=True).strip() != "10.0.9":
        raise SystemExit("requires KiCad 10.0.9")
    unittest.main()
