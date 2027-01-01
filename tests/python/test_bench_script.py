# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2027 Lee Farrand
"""Check Item 828 with offline supplies, a meter and a scope."""
import ast
import contextlib
import io
import json
import os
from pathlib import Path
import sys
import unittest
from unittest.mock import Mock, patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
from check_bench_script import template, verify  # noqa: E402


def encode(plan):
    before, after = template()
    return before + json.dumps(plan).encode().hex().upper() + after


def sample():
    if path := os.environ.get("KR_BENCH_SCRIPT"):
        return Path(path).read_text(encoding="utf-8")
    rail = dict(net="VCC", after="", input="J1.1", sense="TP1.1", start=0.02, limit=0.1,
                lo=3.2, v=3.3, hi=3.4, ovp=3.5, ripple=0.05, ohms=100)
    steps = [dict(stage=0, action="Check ground")]
    steps.extend(dict(stage=7, action="Check " + bus, ref="U1", pin=str(i), net=bus)
                 for i, bus in enumerate(("UART", "I2C", "SPI", "SWD", "JTAG"), 1))
    return encode(dict(rails=[rail, dict(rail, net="VIN", after="VCC", input="J2.1", sense="TP2.1")],
                       steps=steps))


class Bench(unittest.TestCase):
    def setUp(self):
        self.text = sample()
        self.plan = verify(self.text)
        self.script = {"__name__": "bench"}
        path = os.environ.get("KR_BENCH_SCRIPT", "bench.py")
        exec(compile(ast.parse(self.text), path, "exec"), self.script)
        output = contextlib.redirect_stdout(io.StringIO())
        self.log = output.__enter__()
        self.addCleanup(output.__exit__, None, None, None)

    def test_simulation(self):
        with patch.object(sys, "argv", ["bench.py", "--simulate"]):
            self.script["main"]()
        text = self.log.getvalue()
        for bus in ("UART", "I2C", "SPI", "SWD", "JTAG"):
            self.assertIn(bus, text)
        self.assertEqual(text.count("OUTP ON"), 2)
        self.assertTrue(text.endswith("OUTP OFF\nOUTP OFF\n"))
        self.assertIn("SING", text)

    def test_local_usb(self):
        endpoints = [f"USB0::123::456::{i}::INSTR" for i in range(4)]
        devices = [self.script["Simulation"]() for _ in endpoints]
        for device in devices:
            device.close = Mock()
        visa = Mock()
        manager = visa.ResourceManager.return_value
        manager.open_resource.side_effect = devices
        argv = ["bench.py", "--psu", endpoints[0], "--psu", endpoints[1],
                "--dmm", endpoints[2], "--scope", endpoints[3]]
        with patch.dict(sys.modules, pyvisa=visa), patch.object(sys, "argv", argv), \
                patch("builtins.input", return_value="yes"):
            self.script["main"]()
        for device in devices:
            device.close.assert_called_once()
        for psu in devices[:2]:
            self.assertEqual(psu.values["OUTP"], "0")
        manager.close.assert_called_once()

    def test_reject_network(self):
        with patch.object(sys, "argv", ["bench.py", "--psu", "TCPIP::host::INSTR", "--psu",
                                        "USB::2::3::4::INSTR", "--dmm", "USB::3::4::5::INSTR",
                                        "--scope", "USB::4::5::6::INSTR"]):
            with self.assertRaisesRegex(RuntimeError, "local USB"):
                self.script["main"]()

    def test_guard_order(self):
        enable = "    psu.write('OUTP ON')\n"
        for line in ("    psu.write(f'CURR {start}')\n", "    psu.write(f'VOLT:PROT {ovp}')\n"):
            missing = self.text.replace(line, "")
            for text in (missing, missing.replace(enable, enable + line),
                         missing.replace(enable, "    if False:\n    " + line + enable)):
                with self.assertRaises(ValueError):
                    verify(text)
        for text in (self.text.replace(enable, enable * 2),
                     self.text.replace("stack.callback(psu.write, 'OUTP OFF')", "pass"),
                     self.text.replace("bytes.fromhex(\"", "bytes.fromhex(\"!"),
                     self.text.replace("def program", "def !")):
            with self.assertRaises((ValueError, SyntaxError)):
                verify(text)
        for bad in (dict(start=0), dict(ovp=0), dict(after="missing"), dict(input=None)):
            with self.assertRaises(ValueError):
                verify(encode(dict(self.plan, rails=[dict(self.plan["rails"][0], **bad)])))

    def test_ovp_trip_during_second_ramp(self):
        events = []

        class Supply(self.script["Simulation"]):
            def write(self, command):
                events.append((self, command))
                super().write(command)

            def query(self, command):
                if command == "VOLT:PROT:TRIP?" and self is second and self.values["OUTP"] == "1":
                    events.append((self, "trip"))
                    return "1"
                return super().query(command)

        first, second = Supply(), Supply()
        with self.assertRaisesRegex(RuntimeError, "OVP trip"):
            self.script["run"]([first, second], Supply(), Supply(), lambda _: None)
        self.assertIn((first, "OUTP ON"), events)
        self.assertIn((second, "OUTP ON"), events)
        self.assertEqual(events[-3:], [(second, "trip"), (second, "OUTP OFF"), (first, "OUTP OFF")])

    def test_trips(self):
        cases = (("CURR?", 0), ("VOLT:PROT?", 0), ("SYST:ERR?", "1,error"), ("MEAS:RES?", 0),
                 ("VOLT:PROT:TRIP?", 1), ("MEAS:RISE? CHAN1", 0), ("MEAS:FALL? CHAN1", 0),
                 ("MEAS:CURR?", 20), ("MEAS:VOLT?", 99), ("MEAS:VOLT:DC?", float("nan")),
                 ("MEAS:DELT? CHAN1,CHAN2", -1), ("MEAS:VPP? CHAN1", 99), ("MEAS:VPP? CHAN1", 0),
                 ("MEAS:CURR?", TimeoutError()))
        for fault, value in cases:
            events = []

            class Mock(self.script["Simulation"]):
                def write(self, command):
                    events.append((self, command))
                    super().write(command)

                def query(self, command):
                    if command == fault:
                        events.append((self, "fault"))
                        if isinstance(value, Exception):
                            raise value
                        return value
                    return super().query(command)

            supplies = [Mock(), Mock()]
            with self.subTest(fault=fault, value=value):
                with self.assertRaises((RuntimeError, TimeoutError)):
                    self.script["run"](supplies, Mock(), Mock(), lambda _: None)
                self.assertEqual(events[-2:], [(unit, "OUTP OFF") for unit in reversed(supplies)])
                self.assertEqual(events[-3][1], "fault")
                if fault in ("CURR?", "VOLT:PROT?", "SYST:ERR?", "MEAS:RES?", "VOLT:PROT:TRIP?"):
                    self.assertFalse(any(cmd == "OUTP ON" for _, cmd in events))
                for unit in supplies:
                    commands = [cmd for device, cmd in events if device is unit]
                    if "OUTP ON" in commands:
                        previous = commands[:commands.index("OUTP ON")]
                        self.assertTrue(any(cmd.startswith("CURR ") for cmd in previous))
                        self.assertTrue(any(cmd.startswith("VOLT:PROT ") for cmd in previous))


if __name__ == "__main__":
    unittest.main()
