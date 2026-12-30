# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Item 772. Local worker protocol, independent fidelity checks and refusal paths."""
import io
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import prompt_ai_translator as ai
import prompt_spec as ps


def offline(text, *edits):
    return ai.translate(text, edits=edits, worker="")


def resistors(result):
    return [c["nominal"] for c in result["components"] if c["part_id"] == "R"]


class Translation(unittest.TestCase):
    def test_grammar_and_transport(self):
        def worker(request):
            seed = request["spec"]
            grammar = request["grammar"]
            self.assertEqual(grammar, ai.board_spec_gbnf(seed))
            self.assertTrue(grammar.startswith("root ::= "))
            self.assertIn(r'\"kr_board_spec_v1\"', grammar)
            self.assertIn(r'\"led_indicator\"', grammar)
            self.assertIn('layers ::= "2" | "4"', grammar)
            self.assertIn(r'\"interior\"', grammar)
            self.assertEqual(request["edits"], ["make it 4 layers"])
            seed["project_name"] = "status_board"
            seed["board"]["width_mm"] = 48
            seed["blocks"][0]["edge"] = "bottom"
            return json.dumps(seed)

        result = ai.translate("5 V LED", edits=["make it 4 layers"], transport=worker)
        spec = ps.validate_board_spec(result["spec"])
        self.assertTrue(result["verified"], result)
        self.assertEqual(result["provenance"], "local_ai_gbnf")
        self.assertEqual(spec["project_name"], "status_board")
        self.assertEqual(spec["blocks"][0]["edge"], "bottom")
        self.assertEqual(spec["board"]["width_mm"], 48)
        self.assertEqual(spec["board"]["layers"], 4)
        self.assertTrue(any(a["field"] == "board.width_mm" and a["value"] == 48 for a in spec["assumptions"]))

    def test_real_stdio(self):
        with tempfile.TemporaryDirectory() as tmp:
            body = """import json, sys
req = json.load(sys.stdin)
assert req['grammar'].startswith('root ::= ')
assert req['prompt'] == '3.3V I2C with 4.7k pull-ups'
spec = req['spec']
spec['project_name'] = 'local_bus'
print(json.dumps(spec))
"""
            if os.name == "nt":
                script = Path(tmp) / "worker.py"
                script.write_text(body, encoding="utf-8")
                worker = Path(tmp) / "hyperroute-ai-worker.cmd"
                worker.write_text(f'@"{sys.executable}" "{script}"\n', encoding="utf-8")
            else:
                worker = Path(tmp) / "hyperroute-ai-worker"
                worker.write_text(f"#!{sys.executable}\n" + body, encoding="utf-8")
                worker.chmod(0o700)
            path = Path(tmp) / "spec.json"
            self.assertEqual(ai.main(["--prompt", "3.3V I2C with 4.7k pull-ups", "--worker", str(worker),
                                      "--out", str(path)]), 0)
            result = json.loads(path.read_bytes())
            self.assertEqual(result["spec"]["project_name"], "local_bus")
            self.assertEqual(result["provenance"], "local_ai_gbnf")
            self.assertEqual(resistors(result), [4700, 4700])
            self.assertTrue(result["verified"])

    def test_worker_cannot_substitute_or_delete(self):
        prompt = "40x20 mm 4-layer 5V LED on left"
        for attack in (lambda s: s["board"].update(width_mm=50), lambda s: s["board"].update(layers=2),
                       lambda s: s["blocks"].clear(), lambda s: s["blocks"][0].update(edge="right"),
                       lambda s: s["blocks"][0].update(id="other"), lambda s: s.update(verified=True),
                       lambda s: s["rails"][1].update(voltage_v=3.3), lambda s: s["assumptions"].clear(),
                       lambda s: s.update(project_name="<script>")):
            def worker(req):
                attack(req["spec"])
                return req["spec"]
            result = ai.translate(prompt, transport=worker)
            self.assertFalse(result["verified"])
            self.assertIn(ps.FALLBACK, result["diagnostics"])
            self.assertEqual(result["spec"]["board"]["width_mm"], 40)
            self.assertEqual(result["spec"]["blocks"][0]["edge"], "left")
        for malformed in ('{"a":1,"a":2}', b"{}", b"x" * 1048577, None):
            self.assertFalse(ai.translate(prompt, transport=lambda _: malformed)["verified"])

    def test_fallback_is_reproducible(self):
        with mock.patch.object(ai.shutil, "which", return_value=None):
            result = ai.translate("USB-C 5V status LED")
        self.assertEqual(result, ai.translate("USB-C 5V status LED", worker="/missing/worker"))
        self.assertEqual(result["provenance"], "deterministic_fallback")
        self.assertTrue(result["verified"])
        ps.validate_board_spec(result["spec"])

    def test_values_quantities_and_geometry(self):
        p = "42 × 31 mm four-layer board with three status LEDs and a 1k resistor each"
        result = offline(p)
        spec = ps.validate_board_spec(result["spec"])
        self.assertEqual(spec["prompt"], p)
        self.assertEqual([spec["board"][k] for k in ("width_mm", "height_mm", "layers")], [42, 31, 4])
        self.assertEqual(len({b["id"] for b in spec["blocks"]}), 3)
        self.assertEqual(sum(c["part_id"] == "LED" for c in result["components"]), 3)
        self.assertEqual(resistors(result), [1000] * 3)
        self.assertEqual(len([a for a in spec["assumptions"] if a["field"].endswith("resistance_ohm")]), 3)
        self.assertTrue(result["verified"])
        unmatched = offline("3.3V I2C with 1k pull-ups")
        self.assertFalse(unmatched["verified"])
        self.assertIn("1000 ohm", unmatched["diagnostics"][0])
        self.assertEqual(resistors(offline("1 kΩ resistor")), [1000])
        self.assertEqual(resistors(offline("4.7k pull-up")), [4700])
        self.assertEqual(resistors(offline("3.3V I2C with 2.2k pull-ups")), [2200, 2200])
        self.assertTrue(offline("5V LED with 620 ohm resistor")["verified"])
        self.assertTrue(offline("three status LEDs")["verified"])

    def test_dimensions_units_and_ambiguous_requests(self):
        result = offline("72mm wide, 28mm tall 5V board with two status LEDs with 330Ω each")
        self.assertEqual(resistors(result), [330, 330])
        self.assertEqual(result["spec"]["board"]["width_mm"], 72)
        self.assertEqual(result["spec"]["board"]["height_mm"], 28)
        self.assertEqual(resistors(offline("1M resistor")), [1e6])
        self.assertEqual(resistors(offline("1mΩ resistor")), [.001])
        self.assertFalse(offline("5V LED at 20mA")["verified"])
        self.assertTrue(offline("12V to 5V buck regulator")["verified"])
        for bad in ("2 layers and four layers LED", "40x20 and 30x40 LED", "two headers and header", None):
            with self.assertRaises(ValueError):
                offline(bad)
        result = ai.translate("USB-C 5V", edits="add one LED", worker="")
        self.assertEqual(sum(c["part_id"] == "LED" for c in result["components"]), 1)

    def test_unbound_components_keep_quantities_and_values(self):
        result = offline("three 1k resistors, two 100nF capacitors, 10uH inductor")
        self.assertFalse(result["verified"])
        self.assertEqual(resistors(result), [1000] * 3)
        caps = [c for c in result["components"] if c["part_id"] == "C"]
        self.assertEqual(len(caps), 2)
        self.assertAlmostEqual(caps[0]["nominal"], 1e-7)
        self.assertAlmostEqual(result["components"][-1]["nominal"], 1e-5)
        with self.assertRaises(ValueError):
            offline("LED with 0 nF capacitor")
        self.assertTrue(offline("gain of 2 op-amp")["verified"])
        self.assertTrue(offline("8-pin GPIO header")["verified"])

    def test_group_edit_and_immutable_relative_dimensions(self):
        self.assertEqual(resistors(offline("I2C with 4.7k pull-ups")), [4700, 4700])
        result = offline("3xLEDs on left", "move LEDs to right")
        self.assertEqual([b["edge"] for b in result["spec"]["blocks"]], ["right"] * 3)
        self.assertFalse(offline("LED with 15 kHz")["verified"])
        self.assertTrue(offline("1 kHz low-pass RC filter")["verified"])

        def worker(req):
            req["spec"]["board"]["width_mm"] = 99
            return req["spec"]

        result = ai.translate("5V LED", edits="make it 3mm wider", transport=worker)
        self.assertEqual(result["spec"]["board"]["width_mm"], 53)
        self.assertFalse(result["verified"])

    def test_refinements(self):
        result = offline("5 V LED", "add two status LEDs", "set width to 60mm", "change resistor to 1k")
        self.assertEqual(resistors(result), [1000, 1000, 1000])
        self.assertEqual(result["spec"]["board"]["width_mm"], 60)
        result = offline("5 V LED", "make it three LEDs", "set two LEDs")
        self.assertEqual(len(result["spec"]["blocks"]), 2)
        for edit in ("<img src=x>", "width 33mm <b>", "&#60;script", "javascript:foo", "!!!", " ", "blorp",
                     "move LED to interior", "change to 2 layers", "width 33mm and nonsense",
                     "5V LED and wireless radio"):
            with self.subTest(edit=edit), self.assertRaises(ValueError):
                offline("5V LED", edit)

    def test_refuse_even_mixed_and_do_not_call_model(self):
        worker = mock.Mock()
        for demand in ("2.4 GHz PCB antenna", "wireless radio", "Wi-Fi", "bluetooth", "RF", "ESP32 breakout",
                       "ATmega328P", "RP2040", "STM32F407", "mystery MCU", "medical life-support",
                       "mains supply", "240 VAC", ">60V", "100 V DC", "high-voltage", "75kV", "6 layers"):
            with self.subTest(demand=demand), self.assertRaises(ValueError):
                ai.translate("5 V LED and " + demand, transport=worker)
        worker.assert_not_called()
        self.assertTrue(offline("3.3V STM32F030K6T6 MCU breakout")["verified"])
        for demand in ("custom oscillator", "5A battery charger", "3V supply", "40 V"):
            result = offline("5V LED and " + demand)
            self.assertFalse(result["verified"])
            self.assertTrue(result["diagnostics"])
        for bad in ("0 LEDs", "100 LEDs", "LED and LED", "0k resistor", "1k resistor and 2k resistor",
                    "hello", "64 LEDs with USB-C"):
            with self.subTest(bad=bad), self.assertRaises(ValueError):
                offline(bad)

    def test_cli(self):
        buf = io.BytesIO()
        with mock.patch.object(ai.sys, "stdout", io.TextIOWrapper(buf, encoding="utf-8")):
            self.assertEqual(ai.main(["--prompt", "3.3V I2C with 1k pull-ups", "--worker", "/missing/worker"]), 2)
            self.assertFalse(json.loads(buf.getvalue())["verified"])
        with mock.patch.object(ai.sys, "stderr", io.StringIO()), self.assertRaises(SystemExit):
            ai.main(["--prompt", "mains"])
        proc = subprocess.run([sys.executable, ai.__file__, "--prompt", "5V LED", "--edit", "xyz"],
                              capture_output=True)
        self.assertIn(b"refinement", proc.stderr)
        self.assertFalse(proc.stdout)


if __name__ == "__main__":
    unittest.main()
