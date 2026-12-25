# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Hand labels for synthetic floorplans. All dimensions below are in mm."""
import json
import os
from pathlib import Path
import subprocess
import tempfile
import unittest
import xml.etree.ElementTree as ET


def part(ref, x, y, pads, angle=0, back=False):
    layer = "B.Cu" if back else "F.Cu"
    body = [f'(footprint "Test:IC" (layer "{layer}") (at {x} {y} {angle})',
            f'(property "Reference" "{ref}" (at 0 0) (layer "F.SilkS"))']
    for number, dx, dy, net in pads:
        # The board file stores the reflected Y coordinate on the back.
        pin = '(pintype "power_in")' if net == "FEED" else ""
        body.append(f'(pad "{number}" smd rect (at {dx} {-dy if back else dy}) '
                    f'(size 0.4 0.4) (layers "{layer}") (net "{net}") {pin})')
    return "\n".join(body) + ")"


def board(parts, w=60, h=60):
    return f"""(kicad_pcb (version 20260101) (generator "pcbnew")
    (layers (0 "F.Cu" signal) (31 "B.Cu" signal) (44 "Edge.Cuts" user))
    (gr_rect (start 0 0) (end {w} {h}) (stroke (width 0.1) (type default)) (layer "Edge.Cuts"))
    {' '.join(parts)})"""


def pair(i, x, y, count, reverse=False):
    # The three supply pads are on the opposite edge of each part.
    def pads(sign, flip):
        signals = [(j + 1, sign * 2, (j - (count - 1) / 2) * (-1 if flip else 1), f"D{i}_{j}")
                   for j in range(count)]
        return signals + [(21, -sign * 2, -2, "GND"), (22, -sign * 2, 2, "/A/+3V3"),
                          (23, -sign * 2, 0, "FEED")]
    return [part(f"U{i}", x, y, pads(1, False)), part(f"J{i}", x + 14, y, pads(-1, reverse))]


def dense():
    return board([fp for i in range(16)
                  for fp in pair(i, 5 + 24 * (i % 4), 6 + 12 * (i // 4), 2 + i // 4)], 96, 48)


@unittest.skipUnless(os.getenv("KR_ROUTER"), "Set KR_ROUTER to the HyperRoute program.")
class FloorplanSignals(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)

    def preview(self, text, *options):
        pcb = self.root / "test.kicad_pcb"
        svg, report = self.root / "test.svg", self.root / "test.json"
        pcb.write_text(text, encoding="utf-8")
        result = subprocess.run([os.environ["KR_ROUTER"], "--pcb-in", pcb, "--report", report,
                                 "--floorplan-svg", svg, *options], capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(pcb.read_text(encoding="utf-8"), text)
        return json.loads(report.read_bytes())["input_pin_groups"], ET.parse(svg).getroot()

    def test_simple(self):
        groups, svg = self.preview(board(pair(1, 8, 10, 3, True), 30, 20))
        self.assertEqual(len(groups), 2)
        for group, ref, peer, side in zip(groups, ["U1", "J1"], ["J1", "U1"], ["right", "left"]):
            self.assertEqual((group["part"], group["connected_part"], group["package_side"]),
                             (ref, peer, side))
            self.assertEqual(group["pins"], ["1", "2", "3"])
            self.assertEqual(group["nets"], ["D1_0", "D1_1", "D1_2"])
            self.assertEqual((group["angle_deg"], group["crossings"], group["width_um"]), (0, 3, 1000))
        self.assertEqual([t.text for t in svg.findall(".//*[@class='net-count']")], ["3"])

    def test_only_electrical_pads_define_the_group(self):
        for face in ("F", "B"):
            u, j = pair(1, 8, 10, 3, True)
            u = u.replace("F.Cu", face + ".Cu")

            def with_pad(extra):
                return self.preview(board([u[:-1] + extra + ")", j], 30, 20))

            expected, drawing = with_pad("")
            self.assertEqual(expected[0]["package_side"], "right")
            self.assertEqual(expected[0]["pins"], ["1", "2", "3"])
            self.assertEqual(expected[0]["crossings"], 3)
            for name, kind, layers in [
                ("paste", "smd rect", f'(layers "{face}.Paste")'),
                ("mask", "smd rect", f'(layers "{face}.Mask")'),
                ("hole", "np_thru_hole circle", '(layers "*.Cu" "*.Mask")'),
                ("hole no layers", "np_thru_hole circle", ""),
                ("empty list", "smd rect", "(layers )"),
            ]:
                drill = "(drill 1)" if name.startswith("hole") else ""
                for pin, pos, net in [("", "6 0", ""), ("1", "-2 1", '(net "D1_0")'),
                                      ("1", "2 0", '(net "D1_0") (pintype "power_in")')]:
                    with self.subTest(face=face, name=name, pin=pin, pos=pos, net=net):
                        groups, svg = with_pad(f'(pad "{pin}" {kind} (at {pos}) (size 1 1) '
                                               f'{drill} {layers} {net})')
                        self.assertEqual(groups, expected)
                        self.assertEqual([m.attrib for m in svg.findall(".//*[@class='pin-group']")],
                                         [m.attrib for m in drawing.findall(".//*[@class='pin-group']")])

            # A second copper land of pin 1 changes the mean position and the crossings.
            for layers in (f'(layers "{face}.Cu" "{face}.Paste")', ""):
                with self.subTest(face=face, layers=layers):
                    groups, _ = with_pad(f'(pad "1" smd rect (at -2 1) (size .4 .4) '
                                         f'{layers} (net "D1_0"))')
                    self.assertEqual(groups[0]["pins"], ["1", "1", "2", "3"])
                    self.assertEqual(groups[0]["crossings"], 2)
                    self.assertIsNone(groups[0]["package_side"])

    def test_ignore_parts_without_an_electrical_endpoint(self):
        copper = part("U1", 10, 10, [(1, 0, 0, "DATA")])
        peer = part("U3", 30, 10, [(1, 0, 0, "DATA")])
        base = part("U2", 20, 10, [(1, 0, 0, "DATA")])
        non_electrical = [
            ("paste", base.replace('(layers "F.Cu")', '(layers "F.Paste")')),
            ("mask", base.replace('(layers "F.Cu")', '(layers "F.Mask")')),
            ("hole", base.replace('smd rect', 'np_thru_hole circle').replace(
                '(layers "F.Cu")', '(drill 1) (layers "*.Cu" "*.Mask")')),
        ]
        for kind, aperture in non_electrical:
            with self.subTest(kind=kind):
                groups, svg = self.preview(board([copper, aperture]))
                self.assertEqual(groups, [])
                self.assertFalse(svg.findall(".//*[@class='bus']"))
                # Keep the other two endpoints even if the aperture is first in file order.
                groups, _ = self.preview(board([aperture, copper, peer]))
                self.assertEqual([(g["part"], g["connected_part"]) for g in groups],
                                 [("U1", "U3"), ("U3", "U1")])

    def test_dense(self):
        groups, svg = self.preview(dense())
        # Four rows of four pairs. The rows carry 2, 3, 4 and 5 parallel signals.
        self.assertEqual(len(groups), 32)
        for i, size in enumerate([2]*4 + [3]*4 + [4]*4 + [5]*4):
            for ref, peer, side in [(f"U{i}", f"J{i}", "right"), (f"J{i}", f"U{i}", "left")]:
                g = next(g for g in groups if g["part"] == ref)
                self.assertEqual((g["connected_part"], g["package_side"], g["angle_deg"]), (peer, side, 0))
                self.assertEqual(g["pins"], list("12345"[:size]))
                self.assertEqual(g["nets"], [f"D{i}_{j}" for j in range(size)])
                self.assertEqual((g["net_count"], g["crossings"], g["width_um"]),
                                 (size, 0, {2: 600, 3: 1000, 4: 1400, 5: 1800}[size]))
        self.assertEqual([t.text for t in svg.findall(".//*[@class='net-count']")],
                         ["5"]*4 + ["4"]*4 + ["3"]*4)
        self.assertEqual(len(svg.findall(".//*[@class='pin-group']")), 24)
        self.assertIn("8 pin groups hidden", "".join(svg.itertext()))

    def test_two_corner_pins_on_one_edge(self):
        pads = [(1, 2, -2, "X"), (2, 2, 2, "Y"), (3, -2, 0, "GND")]
        groups, _ = self.preview(board([part("P1", 10, 10, pads), part("P2", 28, 10, pads)]))
        self.assertEqual([g["package_side"] for g in groups], ["right", "right"])
        self.assertEqual([g["angle_deg"] for g in groups], [0, 180])

    def test_two_clusters_and_shared_pads(self):
        # The rows are 10 mm apart. The last signal has two pads at each end.
        pads = [(str(i), i % 3, -5 if i < 3 else 5, f"S{i}") for i in range(6)]
        pads.extend([("A", 0, 0, "SYNC"), ("B", 2, 0, "SYNC")])
        groups, svg = self.preview(board([part("U", 10, 15, pads), part("U", 35, 15, pads)]))
        self.assertEqual([g["net_count"] for g in groups], [3, 3, 3, 3, 1, 1])
        self.assertEqual({tuple(g["nets"]) for g in groups},
                         {("S0", "S1", "S2"), ("S3", "S4", "S5"), ("SYNC",)})
        self.assertEqual(groups[-1]["pins"], ["A", "B"])
        self.assertEqual((groups[-1]["part_index"], groups[-1]["connected_part_index"]), (1, 0))
        self.assertEqual(len(svg.findall(".//*[@class='bus']")), 3)

    def test_crossed_lines_and_coincident_parts(self):
        # Keep the larger bus at the crossing. Two more groups have no line length.
        parts = []
        for x, y, ref, size in [(8, 8, "A", 3), (36, 36, "B", 3), (8, 36, "C", 2),
                                (36, 8, "D", 2), (22, 10, "E", 1), (22, 10, "F", 1)]:
            parts.append(part(ref, x, y, [(j, 0, j, f"S{size}_{j}") for j in range(size)]))
        groups, svg = self.preview(board(parts))
        self.assertEqual(len(groups), 6)
        self.assertEqual([t.text for t in svg.findall(".//*[@class='net-count']")], ["3"])
        self.assertIn("4 pin groups hidden", "".join(svg.itertext()))

    def test_three_parts_on_one_signal(self):
        pads = [(1, 2, 0, "CLK"), (2, -2, 0, "GND")]
        parts = [part("U1", 10, 10, pads), part("U2", 30, 30, pads), part("U3", 10, 30, pads)]
        groups, _ = self.preview(board(parts))
        self.assertEqual(len(groups), 6)
        self.assertEqual({(g["part"], g["connected_part"]): g["angle_deg"] for g in groups},
                         {("U1", "U2"): 45, ("U1", "U3"): 90, ("U2", "U1"): 135,
                          ("U2", "U3"): 180, ("U3", "U1"): 90, ("U3", "U2"): 0})

    def test_supply_only(self):
        pads = [(1, -1, 0, "GND"), (2, 1, 0, "/A/+3V3"), (3, 0, 0, "FEED")]
        text = board([part("U1", 10, 10, pads), part("U2", 30, 10, pads)])
        groups, svg = self.preview(text)
        self.assertEqual(groups, [])
        self.assertFalse(svg.findall(".//*[@class='signals']"))

    def test_four_edges(self):
        pads, peers = [], []
        for side, x, y in [("right", 1, 0), ("top", 0, -1), ("left", -1, 0), ("bottom", 0, 1)]:
            row = [(len(pads) + j + 2, x*6 + j*y, y*6 + j*x, f"{side}{j+2}") for j in (-1, 0, 1)]
            pads.extend(row)
            peers.append(part(side, 30 + x*20, 30 + y*20, row))
        for back in (False, True):
            for angle in (0, 90, 180, 270):
                with self.subTest(angle=angle, back=back):
                    groups, _ = self.preview(board([part("U", 30, 30, pads, angle, back), *peers]))
                    hub = [g for g in groups if g["part"] == "U"]
                    self.assertEqual(len(hub), 4)
                    for g in hub:
                        self.assertEqual(g["package_side"], g["connected_part"])
                        expected = min(angle, 360 - angle)
                        if back and g["package_side"] in ("top", "bottom"):
                            expected = 180 - expected
                        self.assertEqual(g["angle_deg"], expected)

    def test_no_side_and_layer_off(self):
        row = [(1, 5, 0, "A"), (2, 0, 5, "B"), (3, -5, 0, "C"), (4, 0, -5, "D")]
        text = board([part("U&1", 10, 10, row), part("J", 35, 10, row)])
        groups, svg = self.preview(text)
        self.assertEqual(len(groups), 2)
        for g in groups:
            self.assertIsNone(g["package_side"])
            self.assertIsNone(g["angle_deg"])
        self.assertEqual(len(svg.findall(".//*[@class='bus']")), 1)
        off, drawing = self.preview(text, "--no-floorplan-signals")
        self.assertEqual(groups, off)
        self.assertFalse(drawing.findall(".//*[@class='bus']"))


if __name__ == "__main__":
    unittest.main()
