# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Full-board offline interchange and live KiCad DRC."""
import json
import math
import os
import contextlib
import io
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import tscircuit_circuit_json as bridge
import tscircuit_bridge


def rows():
    return [
        dict(type="pcb_board", pcb_board_id="b", center=dict(x=20, y=-15), width=40, height=30),
        dict(type="source_component", source_component_id="s", name="J1", value="Conn", footprint="Header"),
        dict(type="pcb_component", pcb_component_id="c", source_component_id="s",
             center=dict(x=15, y=-10), layer="top", rotation=37),
        dict(type="source_net", source_net_id="n", name="SIG"),
        dict(type="source_trace", source_trace_id="t", connected_source_net_ids=["n"],
             connected_source_port_ids=["p1", "p2"]),
        dict(type="source_port", source_port_id="p1", source_component_id="s", pin_number=1),
        dict(type="source_port", source_port_id="p2", source_component_id="s", pin_number=2),
        dict(type="pcb_port", pcb_port_id="pp1", source_port_id="p1", pcb_component_id="c"),
        dict(type="pcb_smtpad", pcb_smtpad_id="a", pcb_component_id="c", pcb_port_id="pp1",
             x=7.123456, y=-10, width=1.5, height=1.2, shape="rotated_rect", ccw_rotation=37, layer="top"),
        dict(type="pcb_plated_hole", pcb_plated_hole_id="h", pcb_component_id="c", source_port_id="p2",
             x=25.678912, y=-10, hole_diameter=0.8, outer_diameter=1.8, shape="circle"),
        dict(type="pcb_trace", pcb_trace_id="r", source_trace_id="t", route=[
            dict(route_type="wire", layer="top", x=7.123456, y=-10, width=0.3),
            dict(route_type="wire", layer="top", x=16, y=-10, width=0.3),
            dict(route_type="via", x=16, y=-10, from_layer="top", to_layer="bottom",
                 outer_diameter=0.8, hole_diameter=0.4),
            dict(route_type="wire", layer="bottom", x=16, y=-10, width=0.3),
            dict(route_type="wire", layer="bottom", x=25.678912, y=-10, width=0.3)]),
        dict(type="pcb_silkscreen_text", pcb_silkscreen_text_id="label", text='A "test"',
             anchor_position=dict(x=16, y=-5), font_size=1, layer="top"),
        dict(type="pcb_copper_pour", pcb_copper_pour_id="z", source_net_id="n",
             shape="rect", layer="top", center=dict(x=10, y=-11), width=10, height=6, clearance=0.4),
    ]


def of(elements, kind):
    return [e for e in elements if e["type"] == kind]


class CircuitJson(unittest.TestCase):
    def test_roundtrip(self):
        data = rows()
        board, losses = bridge.circuit_json_to_kicad(data[::-1])
        self.assertFalse(losses)
        self.assertEqual(board, bridge.circuit_json_to_kicad(data)[0])
        out, losses = bridge.kicad_to_circuit_json(board)
        self.assertEqual(of(out, "pcb_board")[0]["width"], 40)
        self.assertEqual(of(out, "pcb_component")[0]["rotation"], 37)
        self.assertEqual(of(out, "source_component")[0]["name"], "J1")
        for kind in ("pcb_smtpad", "pcb_plated_hole"):
            for axis in "xy":
                self.assertAlmostEqual(of(data, kind)[0][axis], of(out, kind)[0][axis], delta=0.001)
        self.assertEqual(of(out, "pcb_smtpad")[0]["ccw_rotation"], 37)
        self.assertEqual(of(out, "pcb_plated_hole")[0]["hole_diameter"], 0.8)
        self.assertEqual(of(out, "pcb_via")[0]["x"], 16)
        self.assertEqual(of(out, "pcb_copper_pour")[0]["clearance"], 0.4)
        self.assertEqual(of(out, "pcb_silkscreen_text")[0]["text"], 'A "test"')
        self.assertEqual([e["route"][0]["layer"] for e in of(out, "pcb_trace")], ["top", "bottom"])
        net, = of(out, "source_net")
        trace, = of(out, "source_trace")
        self.assertEqual(net["name"], "SIG")
        self.assertEqual(trace["connected_source_net_ids"], [net["source_net_id"]])
        self.assertCountEqual(trace["connected_source_port_ids"], [p["source_port_id"] for p in of(out, "source_port")])
        for e in of(out, "pcb_trace") + of(out, "pcb_via") + of(out, "pcb_copper_pour"):
            self.assertEqual(e["source_trace_id"], trace["source_trace_id"])
        again, _ = bridge.circuit_json_to_kicad(out)
        self.assertEqual(again.count('(net "SIG")'), 6)
        self.assertIn("(via ", again)

    def test_same_via_in_route_and_board(self):
        data = rows()
        data.append(dict(type="pcb_via", pcb_via_id="v", pcb_trace_id="r", x=16, y=-10,
                         outer_diameter=0.9, hole_diameter=0.45, layers=["top", "bottom"]))
        text, losses = bridge.circuit_json_to_kicad(data)
        self.assertEqual(text.count("(via "), 1)
        self.assertIn("(drill 0.45)", text)
        self.assertTrue(any(r["reason"] == "Coincident via" for r in losses))

    def test_separate_net_and_port_id_spaces(self):
        data = rows()
        data += [dict(type="source_net", source_net_id="p1", name="GND"),
                 dict(type="pcb_smtpad", pcb_smtpad_id="g", pcb_component_id="c",
                      source_net_id="p1", x=5, y=-20, shape="circle", radius=1, layer="bottom")]
        text, ledger = bridge.circuit_json_to_kicad(data)
        self.assertTrue(any(r["reason"] == "No pin number" for r in ledger))
        self.assertEqual(text.count('(net "GND")'), 1)
        self.assertEqual(text.count('(net "SIG")'), 6)
        data[-1]["net_name"] = "other"
        _, ledger = bridge.circuit_json_to_kicad(data)
        self.assertTrue(any(r["reason"] == "Conflicting net names" for r in ledger))

    def test_cli(self):
        with tempfile.TemporaryDirectory() as folder:
            src, board, report = [Path(folder)/p for p in ("input.json", "board.kicad_pcb", "loss.json")]
            src.write_text(json.dumps(rows() + [dict(type="pcb_future", pcb_future_id="planted")]))
            bridge.main(["--circuit-json-in", str(src), str(board), "--loss-report", str(report)])
            item, = json.loads(report.read_text())
            self.assertEqual(item["element_id"], "planted")
            self.assertEqual(set(item), {"element_type", "element_id", "reason", "approximation_applied"})
            bridge.main([str(board), "--circuit-json-out", str(src), "--loss-report", str(report)])
            self.assertTrue(of(json.loads(src.read_text()), "pcb_trace"))
            self.assertTrue(json.loads(report.read_text()))
            with self.assertRaises(SystemExit), contextlib.redirect_stderr(io.StringIO()):
                bridge.main([str(board), "--circuit-json-out", str(src), "--loss-report", str(src)])

    def test_offline_board_commands(self):
        with tempfile.TemporaryDirectory() as folder, \
             mock.patch("socket.socket", side_effect=AssertionError("socket")), \
             mock.patch("socket.getaddrinfo", side_effect=AssertionError("DNS")), \
             mock.patch("subprocess.Popen", side_effect=AssertionError("subprocess")), \
             mock.patch("os.system", side_effect=AssertionError("shell")):
            src, board, dst, report = [str(Path(folder)/p) for p in
                                       ("input.json", "board.kicad_pcb", "out.json", "loss.json")]
            args = ["--circuit-json-in", src, "--pcb-out", board]
            Path(src).write_text(json.dumps(rows()))
            with contextlib.redirect_stdout(io.StringIO()) as output:
                self.assertEqual(tscircuit_bridge.main(args), 0)
            self.assertEqual(json.loads(output.getvalue()),
                             dict(lossless=True, skipped=0, approximated=0, losses=[]))
            data = rows() + [dict(type="pcb_future", pcb_future_id="planted"),
                             dict(type="pcb_future", id="second")]
            data[8]["port_hints"] = ["1", "alias"]
            Path(src).write_text(json.dumps(data))
            copies = []
            for _ in range(3):
                self.assertEqual(tscircuit_bridge.main(args + ["--report", report]), 0)
                copies.append((Path(board).read_bytes(), Path(report).read_bytes()))
            self.assertEqual(len(set(copies)), 1)
            ledger = json.loads(Path(report).read_text())
            self.assertEqual((ledger["lossless"], ledger["skipped"], ledger["approximated"]), (False, 2, 1))
            self.assertEqual({e["element_id"] for e in ledger["losses"]}, {"planted", "second", "a"})
            self.assertEqual(tscircuit_bridge.main(["--pcb-in", board, "--circuit-json-out", dst,
                                                    "--report", report]), 0)
            self.assertEqual(of(json.loads(Path(dst).read_text()), "source_net")[0]["name"], "SIG")
            self.assertGreater(json.loads(Path(report).read_text())["approximated"], 0)
            with self.assertRaises(SystemExit), contextlib.redirect_stderr(io.StringIO()):
                tscircuit_bridge.main(args + ["--pcb-in", dst])

    def test_unsupported_zone_rings_and_edge_ids(self):
        out, losses = bridge.kicad_to_circuit_json("""(kicad_pcb
          (gr_rect (start 0 0) (end 20 20) (layer "Edge.Cuts"))
          (gr_ellipse (uuid "edge") (layer "Edge.Cuts"))
          (via blind (at 3 3) (size 1) (drill 0.5) (layers "F.Cu" "F.Cu") (uuid "blind"))
          (gr_text "foo" (uuid "text") (layer "Edge.Cuts"))
          (zone (layer "F.Cu") (uuid "hole") (polygon) (polygon))
          (zone (layer "F.Cu") (polygon (uuid "curve") (pts (arc)))))""")
        self.assertFalse(of(out, "pcb_copper_pour"))
        self.assertTrue({"edge", "text", "hole", "curve", "blind"} <= {e["element_id"] for e in losses})

    @unittest.skipUnless(shutil.which("kicad-cli"), "live KiCad not installed")
    def test_live_drc(self):
        self.check_drc(None)
        if os.getenv("KR_ROUTER"):
            self.check_drc(os.environ["KR_ROUTER"])

    def check_drc(self, router):
        with tempfile.TemporaryDirectory() as folder:
            board = Path(folder) / "demo.kicad_pcb"
            report = Path(folder) / "drc.json"
            data = rows()
            for _ in range(2):
                circuit = Path(folder) / "board.json"
                if router:
                    circuit.write_text(json.dumps(data))
                    result = subprocess.run([router, "--circuit-json-in", circuit, "--pcb-out", board],
                                            capture_output=True, check=True, timeout=60)
                    self.assertIn("losses", json.loads(result.stdout))
                else:
                    text, _ = bridge.circuit_json_to_kicad(data)
                    board.write_text(text)
                result = subprocess.run(["kicad-cli", "pcb", "drc", "--format", "json", "--refill-zones",
                                         "--exit-code-violations", "--save-board", "-o", str(report), str(board)],
                                        capture_output=True, text=True, timeout=60)
                self.assertTrue(report.exists(), result.stdout + result.stderr)
                drc = json.loads(report.read_text())
                self.assertEqual(drc["violations"], [])
                self.assertEqual(drc["unconnected_items"], [])
                self.assertEqual(result.returncode, 0)
                report.unlink()
                # Re-import the actual KiCad save, including its normalized nets and filled zone.
                if router:
                    result = subprocess.run([router, "--pcb-in", board, "--circuit-json-out", circuit],
                                            capture_output=True, check=True, timeout=60)
                    self.assertFalse(json.loads(result.stdout)["lossless"])
                    data = json.loads(circuit.read_text())
                else:
                    data, _ = bridge.kicad_to_circuit_json(board.read_text())
                self.assertEqual(len(of(data, "pcb_trace")), 2)
                self.assertEqual(len(of(data, "pcb_via")), 1)
                self.assertEqual(len(of(data, "pcb_copper_pour")), 1)
                self.assertEqual(of(data, "source_net")[0]["name"], "SIG")
                for kind in ("pcb_smtpad", "pcb_plated_hole"):
                    for axis in "xy":
                        self.assertAlmostEqual(of(rows(), kind)[0][axis], of(data, kind)[0][axis], delta=0.001)

    def test_report_each_bad_route_point(self):
        data = rows()
        data[10]["route"] = [dict(x=1, y=1), dict(x=1, y=1), {}, dict(route_type="jumper")]
        text, losses = bridge.circuit_json_to_kicad(data)
        self.assertNotIn("(segment ", text)
        self.assertEqual([e["element_id"] for e in losses], ["r", "r", "r"])
        self.assertIn("Zero-length", losses[0]["reason"])
        self.assertIn("Incomplete", losses[1]["reason"])
        self.assertIn("jumper", losses[2]["reason"])

    def test_loss_ledger(self):
        data = rows()
        data[0]["num_layers"] = 3
        data[0]["center"]["extra"] = "unsupported"
        data[8].update(shape="custom", layer="odd")
        data[7]["x"] = 33
        data[4]["connected_source_port_ids"].append("absent")
        data[9].update(shape="slot", layers=["top"])
        data.append(dict(type="pcb_copper_pour", id="star", layer="top", shape="star",
                         points=[dict(x=0, y=0), dict(x=0, y=1), dict(x=1, y=2)]))
        data[10]["route"] += [dict(route_type="wire", layer="top", x=26, y=-11, width=0.3),
                              dict(route_type="jumper", hint="air")]
        data[11].update(anchor_alignment="left", layer="unknown")
        data[12].update(shape="circle")
        data.extend([dict(type="pcb_smtpad", id="orphan"),
                     dict(type="pcb_smtpad", id="invalid", pcb_component_id="c"),
                     dict(type="source_port", id="lonely"),
                     dict(type="source_component", id="part"),
                     dict(type="source_trace", id="no-ports"),
                     dict(type="pcb_via", id="blind", x=17, y=9, layers=["top", "top"]),
                     dict(type="pcb_trace", id="short", route=[]),
                     dict(type="pcb_silkscreen_text", id="missing", layer="bottom")])
        text, ledger = bridge.circuit_json_to_kicad(data)
        self.assertIn("(size 0.8)", text)
        self.assertTrue({"b", "a", "h", "r", "label", "z", "star", "pp1", "t", "orphan", "invalid", "lonely",
                         "part", "no-ports", "blind", "short", "missing"} <= {r["element_id"] for r in ledger})
        self.assertTrue(any("jumper" in r["reason"] for r in ledger))
        self.assertTrue(any("extra" in r["reason"] for r in ledger))
        self.assertTrue(all(r["reason"] and r["approximation_applied"] for r in ledger))

    def test_numeric_nets_and_unsupported_kicad_children(self):
        board = """(kicad_pcb (version 20260206)
          (layers (0 "F.Cu" signal "front") (4 "In1.Cu" signal) (6 "In2.Cu" signal)
                  (2 "B.Cu" signal) (unknown_layer))
          (net 1 "123")
          (gr_rect (start 1 1) (end 20 10) (layer "Edge.Cuts"))
          (gr_circle (center 4 4) (end 5 4) (layer "Edge.Cuts"))
          (gr_ellipse (layer "Edge.Cuts"))
          (gr_unknown (uuid "planted"))
          (footprint "U" (at 5 5 90) (layer "B.Cu")
            (property "Reference" "U1")
            (fp_ellipse (uuid "ell"))
            (pad "A" smd roundrect (at 1 2) (size 1 1) (layers "B.Cu") (net 1)
              (roundrect_rratio 0.1) (future_pad (uuid "nested")))
            (pad "B" smd circle (at 2 3) (size 1 1) (layers "In1.Cu") (net 1))
            (pad "C" thru_hole oval (at 0 2) (size 2 1) (drill oval 0.5 0.8) (layers "*.Cu"))
            (pad "D" np_thru_hole circle (uuid "mechanical"))
            (pad "E" smd rect (layers "F.Mask"))
            (pad "F" smd circle (layers "F.Cu")))
          (segment (start 2 2) (end 3 3) (width 0.2) (layer "B.Cu") (net 99))
          (segment (layer "odd") (uuid "badlayer"))
          (zone (net 1) (layer "F.Cu"))
          (zone (keepout) (uuid "keep")))"""
        out, ledger = bridge.kicad_to_circuit_json(board)
        self.assertEqual(of(out, "source_net")[0]["name"], "123")
        self.assertEqual(of(out, "pcb_board")[0]["num_layers"], 4)
        pads = of(out, "pcb_smtpad")
        self.assertEqual((pads[0]["x"], pads[0]["y"]), (7, -4))
        self.assertEqual(pads[1]["radius"], 0.5)
        self.assertTrue({"planted", "ell", "nested", "mechanical", "badlayer", "keep"}
                        <= {r["element_id"] for r in ledger})
        self.assertTrue({"gr_ellipse", "gr_circle", "roundrect_rratio", "unknown_layer"}
                        <= {r["element_type"] for r in ledger})
        text, _ = bridge.circuit_json_to_kicad(out)
        self.assertIn('(4 "In1.Cu" signal)', text)
        self.assertIn('(pad "B" smd circle', text)
        self.assertIn('(net "123")', text)

    def test_malformed_and_incomplete_inputs(self):
        with self.assertRaises(ValueError):
            bridge.kicad_to_circuit_json("(symbol)")
        with self.assertRaises(ValueError):
            bridge.circuit_json_to_kicad([])
        with self.assertRaises(ValueError):
            bridge.circuit_json_to_kicad(rows() * 2)
        with self.assertRaises(ValueError):
            bridge.circuit_json_to_kicad([dict(type="pcb_board", outline=[dict(x=1, y=2)])])
        with self.assertRaises(ValueError):
            bridge.circuit_json_to_kicad([dict(type="pcb_board", width=math.inf, height=2, center=dict(x=1, y=1))])
        _, report = bridge.kicad_to_circuit_json("(kicad_pcb)")
        self.assertIn("No closed outline", report[0]["reason"])
        _, report = bridge.kicad_to_circuit_json(
            '(kicad_pcb (gr_line (layer "Edge.Cuts") (start 0 0) (end 10 10)))')
        self.assertIn("Open outline", report[0]["reason"])


if __name__ == "__main__":
    unittest.main()
