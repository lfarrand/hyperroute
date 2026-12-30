# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Item 642. Offline BoardSpec compilation, safety and follow-up edits."""
from copy import deepcopy
import io
import json
import runpy
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import prompt_spec as ps
from prompt_spec import apply_prompt_edit as edit, compile_prompt_to_spec as compile_spec


def blocks(spec):
    return {b["kind"]: b for b in spec["blocks"]}


def ledger(spec):
    return {a["field"]: a["value"] for a in spec["assumptions"]}


class ParserTests(unittest.TestCase):
    def test_public_contract(self):
        spec = compile_spec("  Étude #42, USB-C!  ")
        self.assertEqual(spec["schema_version"], "kr_board_spec_v1")
        self.assertEqual(spec["prompt"], "  Étude #42, USB-C!  ")
        self.assertRegex(spec["project_name"], r"^[A-Za-z0-9_]+$")
        self.assertEqual(compile_spec("☀")["project_name"], "board")
        schema = json.loads(json.dumps(ps.BOARD_SPEC_SCHEMA))
        self.assertEqual(set(schema["required"]), spec.keys())
        self.assertIs(ps.validate_board_spec(spec), spec)
        self.assertEqual(spec["edits_applied"], [])
        self.assertEqual(spec["rails"][0]["name"], "GND")

    def test_dimensions_and_holes(self):
        for text, width, height, layers in (
                ("40x30 mm 2-layer", 40, 30, 2),
                ("50 mm by 35 mm, 4 layers", 50, 35, 4),
                ("2x1.5 inch", 50.8, 38.1, 2),
                ('2" × 30 mm', 50.8, 30, 2)):
            with self.subTest(text=text):
                spec = compile_spec(text + ", 4x M3 mounting holes, 1.2 mm thick, corner radius 2 mm")
                board = spec["board"]
                self.assertEqual([board[k] for k in ("width_mm", "height_mm", "layers",
                                                     "thickness_mm", "corner_radius_mm")],
                                 [width, height, layers, 1.2, 2])
                self.assertNotIn("board.width_mm", ledger(spec))
                self.assertEqual(len(board["mounting_holes"]), 4)
                self.assertEqual(board["mounting_holes"], ledger(spec)["board.mounting_holes"])
                self.assertEqual(board["mounting_holes"][0]["drill_mm"], 3.2)
        self.assertEqual(len(compile_spec("2x M2.5 mounting holes")["board"]["mounting_holes"]), 2)
        self.assertEqual(compile_spec("M2.5")["board"]["mounting_holes"][0]["drill_mm"], 2.7)

    def test_hole_count_is_separate_from_thread_size(self):
        for text, count in (("M3 mounting holes", 4), ("M2.5 mounting holes", 4),
                            ("two M2.5 mounting holes", 2), ("4xM2.5 mounting holes", 4)):
            self.assertEqual(len(compile_spec(text)["board"]["mounting_holes"]), count)

    def test_all_kinds_and_placement(self):
        prompt = ("USB-C on left edge, barrel jack at top, screw terminal on right, buck, LDO, "
                  "1 kHz low-pass RC filter, gain of 10 op-amp, status LED, ESP32 MCU breakout, "
                  "Qwiic I2C, reset and boot buttons, H-bridge motor driver, 5V relay driver, "
                  "8-pin GPIO header on bottom edge")
        found = blocks(compile_spec(prompt))
        self.assertEqual(set(found), set(ps.BLOCK_KINDS))
        self.assertEqual(len(found), 14)
        for kind, edge in (("usb_c_power", "left"), ("barrel_jack", "top"),
                           ("screw_terminal", "right"), ("header_gpio", "bottom")):
            self.assertEqual(found[kind]["edge"], edge)
        self.assertEqual(found["rc_filter"]["params"], {"response": "low_pass", "cutoff_hz": 1000})
        self.assertEqual(found["opamp_stage"]["params"], {"gain": 10})
        self.assertEqual(found["header_gpio"]["params"], {"pins": 8})
        self.assertEqual(found["button_reset"]["params"]["buttons"], ["reset", "boot"])
        self.assertEqual(found["mcu_breakout"]["params"]["family"], "ESP32")

    def test_variants(self):
        for family in ("ESP32", "STM32", "RP2040"):
            found = blocks(compile_spec(f"{family} MCU breakout, I2C Qwiic connector"))
            self.assertEqual(found["mcu_breakout"]["params"]["family"], family)
            self.assertEqual(len(found), 2)
        for freq, hz in (("50 Hz", 50), ("0.5 MHz", 500000)):
            block = blocks(compile_spec(freq + " high-pass filter"))["rc_filter"]
            self.assertEqual(block["params"], {"response": "high_pass", "cutoff_hz": hz})

    def test_power_units(self):
        for text, vin, vout, amps in (("5V to 3.3V 2A LDO", 5, 3.3, 2),
                                      ("12 volts to 5 V 500mA", 12, 5, .5)):
            spec = compile_spec(text)
            self.assertEqual([r["voltage_v"] for r in spec["rails"]], [0, vin, vout])
            self.assertEqual(spec["rails"][-1]["max_current_a"], amps)
            self.assertNotIn("rails.VIN.voltage_v", ledger(spec))

    def test_separate_input_and_output_currents(self):
        spec = compile_spec("12V DC 2A to 5V 1A")
        self.assertEqual([r["max_current_a"] for r in spec["rails"]], [0, 2, 1])

    def test_defaults_and_questions(self):
        spec = compile_spec("USB-C and an op-amp")
        assumed = ledger(spec)
        for key, value in spec["board"].items():
            self.assertEqual(assumed["board." + key], value)
        self.assertEqual(assumed["rails.VIN.voltage_v"], spec["rails"][1]["voltage_v"])
        self.assertEqual(assumed["blocks.usb_c_power.edge"], "left")
        self.assertTrue(all(a["reason"] for a in spec["assumptions"]))
        self.assertIn("gain", " ".join(spec["clarifying_questions"]))
        self.assertTrue(compile_spec("make me a board")["clarifying_questions"])
        self.assertIn("output voltage", " ".join(compile_spec("12V buck")["clarifying_questions"]))

    def test_templates_offline(self):
        with mock.patch("socket.socket", side_effect=AssertionError("network")):
            for prompt in ps.STARTER_TEMPLATES.values():
                spec = compile_spec(prompt)
                self.assertTrue(spec["blocks"])
                self.assertEqual(spec["safety"]["status"], "ok")
                self.assertEqual(json.dumps(spec, sort_keys=True), json.dumps(compile_spec(prompt), sort_keys=True))


class ValidationTests(unittest.TestCase):
    def test_required_fields(self):
        spec = compile_spec("USB-C with 4x M3 mounting holes")
        for path in ([], ["board"], ["board", "mounting_holes", 0], ["safety"],
                     ["rails", 0], ["blocks", 0], ["assumptions", 0]):
            target = spec
            for key in path:
                target = target[key]
            for key in [*target, "extra"]:
                with self.subTest(path=path, key=key), self.assertRaises(ValueError):
                    trial = deepcopy(spec)
                    obj = trial
                    for part in path:
                        obj = obj[part]
                    if key in obj:
                        del obj[key]
                    else:
                        obj[key] = "unknown"
                    ps.validate_board_spec(trial)

    def test_strict_types_ranges_and_uniqueness(self):
        for path, value in (
                (("assumptions", 0, "value"), object()), (("project_name",), "../board"), (("project_name",), "x\n"),
                (("schema_version",), "v2"), (("prompt",), ""),
                (("board", "layers"), 2.0), (("board", "layers"), 6),
                (("board", "width_mm"), True), (("board", "height_mm"), float("inf")),
                (("board", "thickness_mm"), 0), (("board", "corner_radius_mm"), -1),
                (("board", "mounting_holes"), {}), (("blocks", 0, "kind"), "unknown"),
                (("blocks", 0, "edge"), "middle"), (("blocks", 0, "params"), {"pins": 1}),
                (("blocks", 0, "params"), {"gain": -2}), (("rails", 0, "voltage_v"), 1),
                (("rails", 1, "voltage_v"), float("nan")), (("rails", 1, "max_current_a"), -1),
                (("rails", 1, "voltage_v"), 80), (("safety", "disclaimer"), "certified"),
                (("edits_applied",), ["mains"]), (("assumptions", 0, "value"), float("nan"))):
            with self.subTest(path=path, value=value), self.assertRaises(ValueError):
                spec = compile_spec("op-amp")
                obj = spec
                for key in path[:-1]:
                    obj = obj[key]
                obj[path[-1]] = value
                ps.validate_board_spec(spec)
        for key in ("blocks", "rails"):
            spec = compile_spec("USB-C")
            spec[key].append(spec[key][0])
            with self.assertRaises(ValueError):
                ps.validate_board_spec(spec)

    def test_geometry(self):
        for prompt in (" ", "0x20 mm", "-2x40 mm", "4x-1 mm", "3-layer", "2.4 layers", "corner radius 30mm",
                       "8x8 mm 4x M3 mounting holes", "5x5mm M3", "5x M3 mounting holes",
                       "M4 mounting holes"):
            with self.subTest(prompt=prompt), self.assertRaises(ValueError):
                compile_spec(prompt)
        for key, value in (("drill_mm", 7), ("x_mm", 50), ("y_mm", .5)):
            spec = compile_spec("M3 mounting holes")
            spec["board"]["mounting_holes"][0][key] = value
            with self.assertRaises(ValueError):
                ps.validate_board_spec(spec)
        spec = compile_spec("M3 mounting holes")
        spec["board"]["corner_radius_mm"] = 15
        with self.assertRaises(ValueError):
            ps.validate_board_spec(spec)


class SafetyTests(unittest.TestCase):
    def test_refusal(self):
        for phrase in ("230V mains", "110VAC", "120V AC", "240 V", "mains", "offline AC/DC",
                       "off-line AC to DC", "48 V alternating current", "48 V A.C.", "48V-AC", "> 60V DC",
                       "more than 30 V AC", "80V DC", "31 V AC RMS", "AC 48V", "-61 volts", "0.12kV", "medical",
                       "patient-connected", "pacemaker", "life support", "defibrillator",
                       "aviation", "flight-control", "explosives", "weapons"):
            with self.subTest(phrase=phrase):
                adapter = mock.Mock()
                spec = compile_spec(f"USB-C buck and relay driver for {phrase}", llm_adapter=adapter)
                adapter.assert_not_called()
                self.assertEqual(spec["safety"]["status"], "refused")
                self.assertTrue(spec["safety"]["warnings"])
                self.assertEqual(spec["blocks"], [])
                self.assertEqual([r["name"] for r in spec["rails"]], ["GND"])

    def test_review_thresholds(self):
        for phrase in ("LiPo charger", "battery charging", "Li-ion protection", "RF transmitter",
                       "automotive load-dump", "24.01V", "above 24V", "over 5A", "60V DC", "30VAC", "10A", "5001 mA"):
            with self.subTest(phrase=phrase):
                spec = compile_spec(phrase + " relay driver")
                self.assertEqual(spec["safety"]["status"], "review_required")
                self.assertIn("engineer", spec["safety"]["warnings"][0])
                self.assertTrue(spec["safety"]["flags"])
                self.assertTrue(spec["blocks"])
        self.assertEqual(compile_spec("24V 5A main power LED")["safety"]["status"], "ok")

    def test_history_and_tampering(self):
        spec = edit(compile_spec("USB-C"), "add a 10A H-bridge")
        self.assertEqual(spec["safety"]["status"], "review_required")
        spec = edit(spec, "change output to 80V DC")
        spec = edit(spec, "add status LED")
        self.assertEqual(spec["safety"]["status"], "refused")
        self.assertEqual(spec["blocks"], [])
        spec["blocks"] = compile_spec("buck")["blocks"]
        with self.assertRaises(ValueError):
            ps.validate_board_spec(spec)
        spec["safety"] = compile_spec("LED")["safety"]
        with self.assertRaises(ValueError):
            ps.validate_board_spec(spec)


class EditTests(unittest.TestCase):
    def test_sequence(self):
        base = compile_spec("50x30 mm USB-C on top, screw terminal on right, 12V to 3.3V 500mA")
        spec = deepcopy(base)
        edits = ["make board 5 mm narrower", "increase height to 45 mm", "change to 4 layers",
                 "move USB-C to left edge", "put screw terminal on bottom edge", "add status LED",
                 "add 4x M3 mounting holes", "change output to 5V", "add I2C Qwiic connector"]
        for instruction in edits:
            spec = edit(spec, instruction)
            ps.validate_board_spec(json.loads(json.dumps(spec)))
        self.assertEqual(spec["edits_applied"], edits)
        self.assertEqual(spec["prompt"], base["prompt"])
        self.assertEqual(base, compile_spec(base["prompt"]))
        self.assertEqual([spec["board"][key] for key in ("width_mm", "height_mm", "layers")], [45, 45, 4])
        self.assertNotIn("board.layers", ledger(spec))
        self.assertEqual(blocks(spec)["usb_c_power"]["edge"], "left")
        self.assertEqual(blocks(spec)["screw_terminal"]["edge"], "bottom")
        self.assertIn("led_indicator", blocks(spec))
        self.assertIn("i2c_qwiic", blocks(spec))
        self.assertEqual(spec["rails"][-1], dict(name="VOUT", voltage_v=5, max_current_a=.5))
        spec = edit(spec, "resize to 60x40 mm")
        self.assertEqual(len(spec["board"]["mounting_holes"]), 4)
        self.assertEqual(spec["board"]["mounting_holes"][1]["x_mm"], 56)
        spec = edit(edit(spec, "switch to 2 layers"), "remove mounting holes")
        self.assertEqual(spec["board"]["layers"], 2)
        self.assertEqual(spec["board"]["mounting_holes"], [])
        self.assertNotIn("board.mounting_holes", ledger(spec))

    def test_relative_size_keeps_provisional_origin(self):
        spec = edit(compile_spec("M3 mounting holes"), "make board 5 mm narrower")
        self.assertEqual(ledger(spec)["board.width_mm"], 45)
        self.assertEqual(spec["board"]["mounting_holes"][1]["x_mm"], 41)
        self.assertNotIn("board.width_mm", ledger(edit(spec, "resize to 60x40 mm")))

    def test_unrecognised_edit_asks_for_detail(self):
        spec = edit(compile_spec("12V buck"), "change the colour")
        self.assertIn("No change detected", spec["clarifying_questions"][-1])
        self.assertEqual(spec["edits_applied"], ["change the colour"])

    def test_new_rail_and_atomic_errors(self):
        spec = compile_spec("a 5V board")
        spec = edit(spec, "change output to 3.3V")
        spec = edit(spec, "change input to 12V")
        spec = edit(spec, "set current to 750mA")
        self.assertEqual([r["voltage_v"] for r in spec["rails"]], [0, 12, 3.3])
        self.assertEqual(spec["rails"][-1]["max_current_a"], .75)
        before = deepcopy(spec)
        for instruction in ("make board 100 mm narrower", "move USB-C to left edge", "", "use 8 layers"):
            with self.assertRaises(ValueError):
                edit(spec, instruction)
            self.assertEqual(spec, before)


class AdapterTests(unittest.TestCase):
    def test_valid_enrichment(self):
        prompt = "op-amp"
        proposal = {"project_name": "Signal_2", "board": {"width_mm": 61, "layers": 4},
                    "blocks": [dict(id="opamp_stage", kind="opamp_stage", edge="top", params={"gain": 4})]}
        spec = compile_spec(prompt, llm_adapter=lambda p: json.dumps(proposal))
        self.assertEqual(spec["project_name"], "Signal_2")
        self.assertEqual(spec["board"]["layers"], 4)
        self.assertEqual(spec["blocks"], proposal["blocks"])
        self.assertEqual(spec["safety"]["warnings"], [])
        self.assertEqual(ledger(spec)["blocks.opamp_stage.params.gain"], 4)
        self.assertEqual(ledger(spec)["board.width_mm"], 61)
        self.assertNotIn("gain", " ".join(spec["clarifying_questions"]))

    def test_fail_closed(self):
        prompt = "40x30 mm 10A USB-C on left"
        baseline = compile_spec(prompt)
        baseline["safety"]["warnings"].append(ps.FALLBACK)
        for reply in ("{", '[]', '{"board":{"layers":2,"layers":4}}', {"board": {"layers": 3}},
                      {"board": {"width_mm": 5}}, {"board": {"layers": True}}, {"prompt": "safe"},
                      {"project_name": "partial", "blocks": [{"kind": "invented"}]},
                      {"blocks": [dict(id="usb_c_power", kind="relay_driver", edge="top", params={})]},
                      {"blocks": [dict(id="usb_c_power", kind="usb_c_power", edge="right", params={})]},
                      {"safety": {"status": "ok"}}, {"rails": [{"voltage_v": 230}]}):
            with self.subTest(reply=reply):
                self.assertEqual(compile_spec(prompt, llm_adapter=lambda p: reply), baseline)
        self.assertEqual(compile_spec(prompt, llm_adapter=mock.Mock(side_effect=RuntimeError())), baseline)
        self.assertIn(ps.FALLBACK, edit(baseline, "add LED")["safety"]["warnings"])

    def test_predict_uses_private_copy(self):
        class Adapter:
            def predict(self, request):
                request["safety"]["status"] = "ok"
                return {"project_name": "Sensor"}

        spec = compile_spec("battery charger", llm_adapter=Adapter())
        self.assertEqual(spec["project_name"], "Sensor")
        self.assertEqual(spec["safety"]["status"], "review_required")


class CliTests(unittest.TestCase):
    def test_round_trip(self):
        args = ["--prompt", "USB-C", "--edit", "add LED", "--edit", "change to 4 layers"]
        cmd = [sys.executable, "-I", "-S", str(ROOT / "tools/prompt_spec.py"), *args]
        first = subprocess.check_output(cmd)
        self.assertEqual(first, subprocess.check_output(cmd))
        spec = ps.validate_board_spec(json.loads(first))
        self.assertEqual(spec["edits_applied"], args[3::2])
        self.assertEqual(first, (json.dumps(spec, sort_keys=True, indent=2) + "\n").encode())
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp) / "spec.json"
            ps.main([*args, "--out", str(path)])
            self.assertEqual(first, path.read_bytes())

    def test_templates_and_errors(self):
        with mock.patch("sys.stdout", new=io.TextIOWrapper(io.BytesIO())) as out:
            with mock.patch("sys.argv", ["prompt_spec.py", "--list-templates"]):
                runpy.run_path(str(ROOT / "tools/prompt_spec.py"), run_name="__main__")
            self.assertEqual(json.loads(out.buffer.getvalue()), ps.STARTER_TEMPLATES)
        for args in (["--prompt", "0x10mm"], ["--list-templates", "--edit", "add LED"]):
            with mock.patch("sys.stderr", new=io.StringIO()), self.assertRaises(SystemExit) as caught:
                ps.main(args)
            self.assertEqual(caught.exception.code, 2)


if __name__ == "__main__":
    unittest.main()
