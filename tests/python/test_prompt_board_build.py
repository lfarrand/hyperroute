# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Item 644. Check placement independently and read the results with KiCad."""
from contextlib import redirect_stdout
import io
import itertools
import json
import math
import os
from pathlib import Path
import re
import runpy
import shutil
import sys
import tempfile
import unittest
import uuid
from unittest.mock import patch
from xml.etree import ElementTree

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import prompt_board_build as board
from kicad_roundtrip import run_hidden


def spec(width=60, height=45, layers=2, **options):
    return dict(schema_version="kr_board_spec_v1", project_name="demo",
                safety={"status": "ok"}, rails=[{"name": "VCC"}, {"name": "GND"}],
                board=dict(width_mm=width, height_mm=height, layers=layers, **options))


def part(ref, footprint, block="", **fields):
    return dict(ref=ref, footprint=footprint, block_id=block, **fields)


def net(name, *nodes):
    return {"name": name, "class": "Power" if name in ("VCC", "GND") else "Signal",
            "endpoints": [dict(ref=r, pin=str(n)) for r, n in nodes]}


def indicator():
    # The catalog has one logical pin per connection, plus physical pad rows.
    return dict(schema="kr_netlist_v1", project_name="demo", components=[
        part("J1", "TerminalBlock_Phoenix:TerminalBlock_Phoenix_MKDS-1,5-2-5.08_1x02_P5.08mm_Horizontal",
             "input", value="Input", edge_preference="left"),
        part("D1", "LED_SMD:LED_0805_2012Metric", "light", value="Red"),
        part("R1", "Resistor_SMD:R_0805_2012Metric", "light", value="680",
             pins=[dict(number="1"), dict(number="2")], connections={"1": "VCC", "2": "LED"},
             pads=[dict(number="1", x_mm=-.9125, y_mm=0, net="VCC"),
                   dict(number="2", x_mm=.9125, y_mm=0, net="LED")])],
        nets=[net("VCC", ("J1", 1), ("R1", 1)), net("LED", ("R1", 2), ("D1", 2)),
              net("GND", ("D1", 1), ("J1", 2))])


def catalog():
    components = []
    nets = {}
    for i, (name, pkg) in enumerate(board.PACKAGES.items(), 1):
        ref = f"U{i}"
        components.append(part(ref, name, value="3.3V", edge=list(board.EDGES)[i % 4]))
        for j, pin in enumerate(dict.fromkeys(a.number for a in pkg.pads if a.number)):
            name = "GND" if not j else "VCC" if j == 1 else f"{ref}_{pin}"
            nets.setdefault(name, []).append((ref, pin))
    return dict(components=components, nets=[net(k, *v) for k, v in nets.items()])


def index(report):
    return {p["ref"]: p for p in report["placements"]}


class Placement(unittest.TestCase):
    def check_geometry(self, report):
        self.assertEqual(report["courtyard_overlaps"], 0)
        _, _, w, h = report["bounds_mm"]
        boxes = [p["courtyard_mm"] for p in report["placements"]]
        for l, t, r, b in boxes:
            self.assertTrue(0 < l < r < w and 0 < t < b < h)
        for a, b in itertools.combinations(boxes, 2):
            self.assertTrue(a[2] < b[0] or b[2] < a[0] or a[3] < b[1] or b[3] < a[1])

    def test_outward_rotations_and_fixed_keepouts(self):
        holes = [dict(x_mm=x, y_mm=y, drill_mm=3.2, pad_mm=6) for x in (4, 56) for y in (4, 41)]
        holes.append(dict(x_mm=4, y_mm=22.5, drill_mm=2.7, pad_mm=5, keepout_radius_mm=3.5))
        s = spec(mounting_holes=holes, corner_radius_mm=2)
        s["blocks"] = [dict(id="usb", edge="left")]
        parts = [part("J1", "USB_C_Receptacle_Power6", "usb", edge_preference="any"),
                 part("J2", "BarrelJack_THT", edge="right"),
                 part("J3", "PinHeader_1x06_2.54mm", edge="top"),
                 part("J4", "JST_SH_4P_1mm", edge="bottom"),
                 part("J5", "JST_SH_4P_1mm", edge="bottom"),
                 part("R1", "R_0805", "usb", edge="left")]
        report = board.place_components(s, dict(components=parts, nets=[]))
        self.check_geometry(report)
        self.assertEqual(len(report["edge_placements"]), 5)
        rows = index(report)
        self.assertEqual(rows["R1"]["edge"], "interior")
        for i, (rot, side, expected) in enumerate([(270, 0, .3), (90, 2, 59.7),
                                                  (180, 1, .3), (0, 3, 44.7)], 1):
            row = rows[f"J{i}"]
            self.assertEqual(row["rot"], rot)
            self.assertAlmostEqual(row["courtyard_mm"][side], expected)
        self.assertEqual(rows["H5"]["courtyard_mm"], [.5, 19, 7.5, 26])
        self.assertGreater(abs(rows["J1"]["y"]-22.5), 3.5)

    def test_functional_clusters(self):
        parts = [part("U1", "SOIC-8", "amp"), part("C1", "C_0805", "amp"),
                 part("U2", "LQFP-32", "cpu"), part("C2", "C_0805", "cpu"),
                 part("J1", "JST_SH_4P_1mm", "i2c", edge="right"),
                 part("R1", "R_0805", "i2c"), part("D1", "LED_0805", "lamp"),
                 part("R2", "R_0805", "lamp"), part("SW1", "SW_SPST_PTS810", "reset"),
                 part("R3", "R_0805", "reset")]
        nets = [net("VCC", *((r, 1) for r in ("U1", "U2", "C1", "C2", "R1", "R2", "R3"))),
                net("SDA", ("J1", 3), ("R1", 2)), net("LED", ("D1", 2), ("R2", 2)),
                net("RESET", ("SW1", 1), ("U2", 4), ("R3", 2))]
        report = board.place_components(spec(), dict(components=parts, nets=nets))
        self.check_geometry(report)
        rows = index(report)
        for ref, parent in [("C1", "U1"), ("C2", "U2"), ("R1", "J1"), ("R2", "D1"), ("R3", "SW1")]:
            a, b = rows[ref]["courtyard_mm"], rows[parent]["courtyard_mm"]
            gap = max(a[0]-b[2], b[0]-a[2], a[1]-b[3], b[1]-a[3])
            self.assertLessEqual(gap, .26, ref)

    def test_dense_and_rounded(self):
        parts = [part(f"R{i}", "R_0805") for i in range(72)]
        report = board.place_components(spec(50, 40, corner_radius_mm=6), dict(components=parts, nets=[]))
        self.check_geometry(report)
        self.assertGreater(report["utilization_pct"], 64)
        for p in report["placements"]:
            l, t, r, b = p["courtyard_mm"]
            for x, y in itertools.product((l, r), (t, b)):
                self.assertLess(math.hypot(max(0, 6-x, x-44), max(0, 6-y, y-34)), 6)

    def test_recommendation_is_legal(self):
        with self.assertRaises(board.PlacementError) as ctx:
            board.place_components(spec(5, 4), indicator())
        result = ctx.exception.details
        self.assertEqual(result["code"], "board_too_small")
        larger = spec(result["recommended_width_mm"], result["recommended_height_mm"])
        self.check_geometry(board.place_components(larger, indicator()))

    def test_fixed_hole_beyond_right_edge_needs_more_width(self):
        hole = dict(x_mm=34, y_mm=10, drill_mm=2.7, pad_mm=5)
        with self.assertRaises(board.PlacementError) as ctx:
            board.place_components(spec(30, 25, mounting_holes=[hole]), indicator())
        self.assertGreaterEqual(ctx.exception.details["recommended_width_mm"], 37)

    def test_adjacent_headers_share_one_edge(self):
        nl = dict(components=[part(f"J{i}", "PinHeader_1x04_2.54mm", edge="top") for i in (1, 2)],
                  nets=[])
        report = board.place_components(spec(24, 10), nl)
        self.check_geometry(report)
        self.assertEqual(len(report["edge_placements"]), 2)

    def test_independent_final_check_rejects_bad_candidate(self):
        # Even a regression in the candidate search must fail before serialization.
        def collision(p, *args):
            return board.Position(p, 20, 20, 0)
        with patch.object(board, "_find", collision), self.assertRaisesRegex(RuntimeError, "Illegal"):
            board.place_components(spec(), indicator())

    def test_catalog_origin_and_rotation(self):
        # The catalog origin of vertical headers is pin 1. Board placement
        # uses the centre of a horizontal row instead.
        pads = [dict(number=str(i+1), x_mm=0, y_mm=2.54*i, net=None) for i in range(6)]
        c = part("J1", "Connector_PinHeader_2.54mm:PinHeader_1x06_P2.54mm_Vertical", pads=pads)
        nl = dict(components=[c], nets=[])
        self.check_geometry(board.place_components(spec(), nl))
        pads[3]["y_mm"] += .01
        with self.assertRaisesRegex(ValueError, "Catalog pad mismatch"):
            board.place_components(spec(), nl)

    def test_invalid_holes_and_dimensions(self):
        hole = dict(x_mm=4, y_mm=4, drill_mm=3.2)
        for options in [dict(mounting_holes=[hole, hole]), dict(mounting_holes=[dict(hole, x_mm=1)]),
                        dict(mounting_holes=[dict(hole, pad_mm=2)]), dict(corner_radius_mm=30),
                        dict(layers=3), dict(thickness_mm=0), dict(height=float("nan"))]:
            with self.subTest(options=options), self.assertRaises(ValueError):
                board.place_components(spec(**options), indicator())

    def test_reject_inconsistent_inputs(self):
        for field, value in [("footprint", "not_a_part"), ("edge_preference", "middle"), ("ref", "D1")]:
            nl = indicator()
            nl["components"][0][field] = value
            with self.assertRaises(ValueError):
                board.place_components(spec(), nl)
        for n in [net("VCC"), net("x", ("X1", 1)), net("x", ("D1", 3)), net("x", ("R1", 2))]:
            nl = indicator()
            nl["nets"].append(n)
            with self.assertRaises(ValueError):
                board.place_components(spec(), nl)
        for field, value in [("connections", {"1": "GND"}), ("pads", [])]:
            nl = indicator()
            nl["components"][2][field] = value
            with self.assertRaises(ValueError):
                board.place_components(spec(), nl)


class Project(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.out = Path(tmp.name)
        self.pcb = self.out / "demo.kicad_pcb"

    def test_determinism_stackup_and_svg(self):
        s = spec(layers=4, corner_radius_mm=3, thickness_mm=1.2)
        nl = indicator()
        nl["components"][1]["value"] = 'Red & <LED> "A"'
        pro = self.out / "demo.kicad_pro"
        pro.write_text('{"schematic":{"keep":true}}', encoding="utf-8")
        report = board.build_kicad_pcb(s, nl, self.out)
        before = {p.name: p.read_bytes() for p in self.out.iterdir()}
        with tempfile.TemporaryDirectory() as second:
            (Path(second)/pro.name).write_bytes(pro.read_bytes())
            board.build_kicad_pcb(s, nl, second)
            self.assertEqual(before, {p.name: p.read_bytes() for p in Path(second).iterdir()})
        self.assertTrue(json.loads(before[pro.name])["schematic"]["keep"])
        self.assertEqual(json.loads(before["placement_report.json"]), report)
        svg = ElementTree.fromstring(before["preview.svg"])
        self.assertEqual([g.get("id") for g in svg.findall("{*}g")], ["top", "bottom"])
        self.assertIn('D1 Red & <LED> "A"', "".join(svg.itertext()))
        pcb = before[self.pcb.name].decode()
        ids = re.findall(r'\(uuid "([^"]+)"\)', pcb)
        self.assertGreater(len(ids), 25)
        self.assertEqual(len(ids), len(set(ids)))
        self.assertTrue(all(uuid.UUID(u).version == 5 for u in ids))
        self.assertEqual(pcb.count("(gr_arc "), 4)
        self.assertIn('(layer "In1.Cu")', pcb.split("(zone ")[1])
        self.assertIn('(thickness 1.2)', pcb)
        self.assertIn('(6 "In2.Cu" signal)', pcb)
        self.assertEqual(pcb.count('(net 3 "VCC")'), 3)
        self.assertNotIn("\r", pcb)

    def test_catalog_pitches_and_repeated_pads(self):
        for name, count, pitch in [("SOIC-8", 8, 1.27), ("SOIC-16", 16, 1.27),
                                   ("LQFP-32", 32, .8), ("SOT-23-6", 6, .95), ("QFN-24", 25, .5)]:
            pads = [p for p in board.PACKAGES[name].pads if p.number]
            self.assertEqual(len(pads), count)
            self.assertAlmostEqual(pads[1].y-pads[0].y, pitch)
        parts = [part("J1", "USB_C_Receptacle_Power6", edge_preference="any"),
                 part("J2", "Connector_PinHeader_2.54mm:PinHeader_1x12_P2.54mm_Vertical"),
                 part("U1", "Package_TO_SOT_SMD:SOT-223-3_TabPin2"), part("SW1", "SW_Tactile_6x6")]
        nl = dict(components=parts, nets=[net("GND", ("J1", "SH"), ("U1", 2), ("SW1", 1))])
        board.build_kicad_pcb(spec(gnd_pour=False), nl, self.out)
        data = self.pcb.read_text(encoding="utf-8")
        self.assertNotIn("(zone ", data)
        self.assertIn("(gr_rect ", data)
        self.assertNotIn("In1.Cu", data)
        self.assertEqual(data.count('(net 1 "GND")'), 9)
        self.assertEqual(data.count('(drill oval 0.6 1.2)'), 4)
        self.assertEqual(data.count('(drill 1)'), 12)

    def test_call_and_errors(self):
        args = ["--spec", str(self.out/"spec.json"), "--netlist", str(self.out/"netlist.json"),
                "--out-dir", str(self.out)]
        Path(args[3]).write_text(json.dumps(indicator()), encoding="utf-8")
        for s, expected in [(dict(spec(), safety={"status": "refused"}), 2),
                            (dict(spec(), project_name="../escape"), 2), (spec(3, 2), 2), (spec(), 0)]:
            Path(args[1]).write_text(json.dumps(s), encoding="utf-8")
            with redirect_stdout(io.StringIO()) as output:
                self.assertEqual(board.main(args), expected)
            self.assertEqual(json.loads(output.getvalue())["status"], "error" if expected else "ok")
            self.assertEqual(self.pcb.exists(), not expected)

    def test_module_entry_point(self):
        with patch.object(sys, "argv", ["prompt_board_build", "--spec", str(self.out/"absent.json"),
                                        "--netlist", "absent", "--out-dir", str(self.out)]):
            with redirect_stdout(io.StringIO()) as output, self.assertRaises(SystemExit) as exc:
                runpy.run_path(board.__file__, run_name="__main__")
            self.assertEqual(exc.exception.code, 2)
            self.assertEqual(json.loads(output.getvalue())["status"], "error")

    def require_tool(self, name):
        tool = shutil.which(name)
        if not tool:
            if os.environ.get("KR_REQUIRE_LIVE") == "1":
                self.fail(f"Required live tool missing: {name}")
            self.skipTest(f"Missing {name}")
        return tool

    def drc(self, path):
        cli = self.require_tool("kicad-cli")
        result = self.out / "drc.json"
        run_hidden([cli, "pcb", "drc", "--format", "json", "--refill-zones", "-o",
                    str(result), str(path)], capture_output=True, check=True, timeout=60)
        report = json.loads(result.read_text(encoding="utf-8"))
        self.assertEqual(report["violations"], [])
        return report["unconnected_items"]

    def test_live_entire_catalog(self):
        for layers in (2, 4):
            with self.subTest(layers=layers):
                s = spec(105, 85, layers, corner_radius_mm=2,
                         mounting_holes=[dict(x_mm=4, y_mm=4, drill_mm=3.2, pad_mm=6)])
                board.build_kicad_pcb(s, catalog(), self.out)
                data = self.pcb.read_text(encoding="utf-8")
                self.assertIn('(layer "B.Cu")' if layers == 2 else '(layer "In1.Cu")', data.split("(zone ")[1])
                self.assertIn('(connect_pads (clearance 0.25))', data)
                self.assertIn('(pad "" np_thru_hole circle', data)
                opens = self.drc(self.pcb)
                self.assertTrue(opens)
                self.assertEqual({o["type"] for o in opens}, {"unconnected_items"})

    def route(self):
        router = self.require_tool(os.environ.get("KR_ROUTER") or str(ROOT/"build"/"hyperroute"))
        routed = self.out / "routed.kicad_pcb"
        report = self.out / "route.json"
        run_hidden([router, "--pcb-in", str(self.pcb), "--pcb-out", str(routed),
                    "--report", str(report)], check=True, capture_output=True, timeout=60)
        self.assertEqual(self.drc(routed), [])
        return json.loads(report.read_text(encoding="utf-8"))

    def test_live_usb_power(self):
        holes = [dict(x_mm=x, y_mm=y, drill_mm=3.2, pad_mm=6)
                 for x in (4, 36) for y in (4, 26)]
        s = spec(40, 30, 4, corner_radius_mm=2, mounting_holes=holes)
        parts = [part("J1", "Connector_USB:USB_C_Receptacle_GCT_USB4125-xx-x_6P_TopMnt_Horizontal",
                      "usb", edge_preference="left", value="USB4125"),
                 part("R1", "R_0805", "usb", value="5.1k"),
                 part("R2", "R_0805", "usb", value="5.1k"),
                 part("C1", "C_0805", "usb", value="100nF"),
                 part("R3", "R_0805", "led", value="680"),
                 part("D1", "LED_0805", "led", value="Red")]
        nets = [net("GND", ("J1", "B12"), ("J1", "A12"), ("J1", "SH"), ("R1", 2),
                    ("R2", 2), ("C1", 2), ("D1", 1)),
                net("VCC", ("J1", "A9"), ("J1", "B9"), ("C1", 1), ("R3", 1)),
                net("CC1", ("J1", "A5"), ("R1", 1)), net("CC2", ("J1", "B5"), ("R2", 1)),
                net("LED", ("R3", 2), ("D1", 2))]
        board.build_kicad_pcb(s, dict(components=parts, nets=nets), self.out)
        self.assertTrue(self.drc(self.pcb))
        stats = self.route()
        self.assertEqual(stats["connections_routed"], 15)
        self.assertEqual(stats["nets_complete"], 5)

    def test_live_autoroute(self):
        for layers in (2, 4):
            with self.subTest(layers=layers):
                board.build_kicad_pcb(spec(36, 25, layers, corner_radius_mm=2), indicator(), self.out)
                self.assertIn('(connect_pads yes (clearance 0.25))', self.pcb.read_text(encoding="utf-8"))
                self.assertEqual(len(self.drc(self.pcb)), 3)
                stats = self.route()
                self.assertEqual(stats["connections_routed"], 3)
                self.assertEqual(stats["nets_complete"], 3)


if __name__ == "__main__":
    unittest.main()
