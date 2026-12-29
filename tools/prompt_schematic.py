# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Item 643. Expand reviewed circuit templates, then check their KiCad and DC/AC outputs."""
import argparse
from collections import Counter, defaultdict
import hashlib
import json
import math
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import uuid

# Manual IPC installs put the shared helper beside the launcher, one level above tools/.
if __package__ and Path(__file__).with_name("kicad_roundtrip.py").is_file():
    from .kicad_roundtrip import run_hidden
else:
    from kicad_roundtrip import run_hidden


def _json(obj):
    return (json.dumps(obj, sort_keys=True, indent=2, allow_nan=False) + "\n").encode()


def _sha(data):
    return hashlib.sha256(data).hexdigest()


def _require(ok, message):
    if not ok:
        raise ValueError(message)


def _catalog():
    """KiCad 10.0.9 symbols and numbered copper pad centres, in local mm.

    Keep duplicate physical pads (tab, shield, switch) distinct from logical
    pins. MP is a mechanical hold-down. The symbol source names the pin map.
    """
    parts = {}
    types = dict(P="passive", I="input", O="output", B="bidirectional",
                 V="power_in", W="power_out")

    def part(key, prefix, source, footprint, package, names, coords, rating,
             kinds="", numbers=None, extra=(), primitive=None):
        names = names.split()
        numbers = numbers or [str(i + 1) for i in range(len(names))]
        kinds = kinds or "P" * len(names)
        _require(len(set(numbers)) == len(names) == len(kinds) == len(coords), key)
        pins = [dict(number=n, name=name, type=types[t])
                for n, name, t in zip(numbers, names, kinds)]
        pads = [dict(number=n, x_mm=x, y_mm=y)
                for n, (x, y) in [*zip(numbers, coords), *extra]]
        parts[key] = dict(prefix=prefix, source=source, footprint=footprint,
                          package=package, pins=pins, pads=pads, rating=rating,
                          value=key, spice=primitive)

    def pair(x):
        return [(-x, 0), (x, 0)]

    part("R", "R", "Device:R", "Resistor_SMD:R_0805_2012Metric",
         "0805", "1 2", pair(.9125), "125 mW 1%", primitive="R")
    part("C", "C", "Device:C", "Capacitor_SMD:C_0805_2012Metric",
         "0805", "1 2", pair(.95), "25 V", primitive="C")
    part("Bulk", "C", "Device:C", "Capacitor_SMD:C_1210_3225Metric",
         "1210", "1 2", pair(1.475), "25 V", primitive="C")
    part("SRN6028", "L", "Device:L", "Inductor_SMD:L_Bourns-SRN6028",
         "SRN6028", "1 2", pair(2.35), "Isat >= 3 A", primitive="L")
    part("LED", "D", "Device:LED", "LED_SMD:LED_0805_2012Metric",
         "0805", "K A", pair(.9375), "red 2 V 20 mA", primitive="D")
    part("SS14", "D", "Diode:SS14", "Diode_SMD:D_SMA", "SMA",
         "K A", pair(2), "40 V 1 A", primitive="D")
    part("USB4125", "J", "Connector:USB_C_Receptacle_PowerOnly_6P",
         "Connector_USB:USB_C_Receptacle_GCT_USB4125-xx-x_6P_TopMnt_Horizontal",
         "USB-C 6P", "CC1 VBUS GND CC2 VBUS GND SHIELD",
         [(x, -3.08) for x in (-.5, 1.52, 2.75, .5, -1.52, -2.75)] + [(-4.32, -3)],
         "5 V sink", "BPPBPPP", "A5 A9 A12 B5 B9 B12 SH".split(),
         [("SH", xy) for xy in [(-4.32, .8), (4.32, -3), (4.32, .8)]])
    part("PJ-102AH", "J", "Connector:Barrel_Jack_Switch",
         "Connector_BarrelJack:BarrelJack_CUI_PJ-102AH_Horizontal",
         "PJ-102AH", "TIP SLEEVE SWITCH", [(0, 0), (0, 6), (4.7, 3)], "centre positive")
    part("Qwiic", "J", "Connector_Generic:Conn_01x04",
         "Connector_JST:JST_SH_SM04B-SRSS-TB_1x04-1MP_P1.00mm_Horizontal",
         "JST-SH", "GND VCC SDA SCL", [(x, -2) for x in (-1.5, -.5, .5, 1.5)],
         "3.3 V", extra=[("MP", (x, 1.875)) for x in (-2.8, 2.8)])
    part("PTS810", "SW", "Switch:SW_Push", "Button_Switch_SMD:SW_SPST_PTS810",
         "PTS810", "1 2", [(-2.075, -1.075), (-2.075, 1.075)], "momentary NO",
         extra=[("1", (2.075, -1.075)), ("2", (2.075, 1.075))])
    for n in range(2, 41):
        names = " ".join(str(i + 1) for i in range(n))
        source = f"Connector_Generic:Conn_01x{n:02}"
        part(f"Header{n}", "J", source,
             f"Connector_PinHeader_2.54mm:PinHeader_1x{n:02}_P2.54mm_Vertical",
             "PinHeader", names, [(0, i * 254 / 100) for i in range(n)], "2.54 mm")
        if n <= 16:
            part(f"Terminal{n}", "J", source, "TerminalBlock_Phoenix:"
                 f"TerminalBlock_Phoenix_MKDS-1,5-{n}-5.08_1x{n:02}_P5.08mm_Horizontal",
                 "MKDS", names, [(i * 508 / 100, 0) for i in range(n)], "5.08 mm")

    def two_rows(x, ys):
        return [(-x, y) for y in ys] + [(x, y) for y in reversed(ys)]

    part("TPS562200", "U", "Regulator_Switching:TPS562200",
         "Package_TO_SOT_SMD:SOT-23-6", "SOT-23-6", "GND SW VIN VFB EN VBST",
         two_rows(1.1375, [-.95, 0, .95]), "4.5-17 V 2 A", "VOVIIP")
    for v in ("1.8", "2.5", "3.3", "5.0"):
        part("AMS1117-" + v, "U", "Regulator_Linear:AMS1117-" + v,
             "Package_TO_SOT_SMD:SOT-223-3_TabPin2", "SOT-223", "GND VO VI",
             [(-3.15, -2.3), (-3.15, 0), (-3.15, 2.3)], v + " V", "VWV",
             extra=[("2", (3.15, 0))])
    part("MCP6002", "U", "Amplifier_Operational:MCP6002-xSN",
         "Package_SO:SOIC-8_3.9x4.9mm_P1.27mm", "SOIC-8",
         "OUTA INA- INA+ VSS INB+ INB- OUTB VDD",
         two_rows(2.475, [-1.905, -.635, .635, 1.905]), "1.8-6 V", "OIIVIIOV")
    side = [-2.8, -2, -1.2, -.4, .4, 1.2, 2, 2.8]
    part("STM32F030K6T6", "U", "MCU_ST_STM32F0:STM32F030K6Tx",
         "Package_QFP:LQFP-32_7x7mm_P0.8mm", "LQFP-32",
         "VDD PF0 PF1 NRST VDDA PA0 PA1 PA2 PA3 PA4 PA5 PA6 PA7 PB0 PB1 VSS "
         "VDD PA8 PA9 PA10 PA11 PA12 PA13 PA14 PA15 PB3 PB4 PB5 PB6 PB7 BOOT0 VSS",
         [(-4.175, y) for y in side] + [(x, 4.175) for x in side] +
         [(4.175, -y) for y in side] + [(-x, -4.175) for x in side],
         "2.4-3.6 V HSI", "VBBIV" + "B"*10 + "VV" + "B"*13 + "IP")
    part("DRV8837", "U", "Driver_Motor:DRV8837",
         "Package_SON:Texas_DSG0008A_WSON-8-1EP_2x2mm_P0.5mm_EP0.9x1.6mm",
         "WSON-8-EP", "VM OUT1 OUT2 GND IN2 IN1 nSLEEP VCC GND",
         two_rows(.95, [-.75, -.25, .25, .75]) + [(0, 0)],
         "VM <= 11 V VCC 1.8-7 V", "VOOVIIIVP")
    part("AO3400A", "Q", "Transistor_FET:AO3400A", "Package_TO_SOT_SMD:SOT-23",
         "SOT-23", "G S D", [(-.9375, -.95), (-.9375, .95), (.9375, 0)], "30 V", "IPP")
    part("G5LE-1-DC5", "K", "Relay:G5LE-1", "Relay_THT:Relay_SPDT_Omron-G5LE-1",
         "G5LE", "COM COIL- NO NC COIL+", [(0, 0), (-6, 2), (-6, 14.2), (6, 14.2), (6, 2)],
         "5 V coil")
    return parts


VERIFIED_PART_CATALOG = _catalog()
CATALOG_SHA256 = _sha(_json(VERIFIED_PART_CATALOG))
E24 = (10, 11, 12, 13, 15, 16, 18, 20, 22, 24, 27, 30,
       33, 36, 39, 43, 47, 51, 56, 62, 68, 75, 82, 91)


def _e24(value):
    scale = 10 ** (math.floor(math.log10(value)) - 1)
    return min((v * scale for v in (*E24, 100)), key=lambda v: abs(v - value))


def _number(value, low, high):
    _require(type(value) in (float, int) and low <= value <= high,
             f"Expected a number in [{low}, {high}]")
    return value


def _identifier(name):
    _require(isinstance(name, str) and re.fullmatch(r"[a-zA-Z0-9_][a-zA-Z0-9_.-]{0,63}", name),
             "Invalid identifier")
    return name


def _value(value, unit):
    for scale, suffix in [(1e6, "M"), (1e3, "k"), (1, ""), (1e-3, "m"),
                          (1e-6, "u"), (1e-9, "n"), (1e-12, "p")]:
        if value >= .999999 * scale:
            return f"{value / scale:.6g}{suffix}{unit}"
    return "0" + unit


def _blocks(spec):
    _require(isinstance(spec, dict), "Expected a board specification")
    safety = spec.get("safety", {})
    _require(isinstance(safety, dict), "Invalid safety record")
    _require(safety.get("status") != "refused", "Safety refused this board")
    _require(safety.get("status", "ok") in ("ok", "review_required"), "Unknown safety status")
    version = spec.get("schema_version", spec.get("schema", "kr_board_spec_v1"))
    _require(version == "kr_board_spec_v1", "Unknown schema")
    _require(_sha(_json(VERIFIED_PART_CATALOG)) == CATALOG_SHA256, "Catalog changed")
    blocks = spec.get("blocks")
    _require(isinstance(blocks, list) and 0 < len(blocks) <= 64, "Expected 1-64 blocks")
    result = {}
    for i, block in enumerate(blocks):
        _require(isinstance(block, dict) and isinstance(block.get("params", {}), dict),
                 "Invalid block")
        kind = _identifier(block.get("kind"))
        key = _identifier(block.get("id", block.get("block_id", f"b{i+1}")))
        _require(key not in result, "Duplicate block ID")
        params = {**block, **block.get("params", {})}
        _require(not {"pinout", "footprint", "pin_table"} & params.keys(), "Unverified override")
        result[key] = (kind, params)
    return result


class _Board:
    def __init__(self, spec):
        blocks = _blocks(spec)
        self.project = _identifier(spec.get("project_name", spec.get("name", "board")))
        # Store only design inputs needed to replay the templates. Free-text
        # prompts and unrelated project metadata stay out of the artifacts.
        fields = ("edge", "edge_preference", "voltage_v", "rail_voltage_v", "vin_v",
                  "vout_v", "output_voltage_v", "vout", "pins", "pin_count", "cutoff_hz",
                  "gain", "response", "resistance_ohm", "current_ma", "target_current_ma", "current_a")
        self.inputs = dict(project_name=self.project, blocks=[
            dict(id=key, kind=k, params={f: p[f] for f in fields if f in p})
            for key, (k, p) in blocks.items()])
        self.inputs["safety"] = dict(status=spec.get("safety", {}).get("status", "ok"))
        if "rail_voltage_v" in spec:
            self.inputs["rail_voltage_v"] = spec["rail_voltage_v"]
        for rail in spec.get("rails", []):
            voltage = rail["voltage_v"]
            if isinstance(voltage, (float, int)) and voltage > 17:
                raise ValueError(f"{rail['name']} is {voltage:g} V. The schematic catalog supports up to 17 V. "
                                 "Choose a lower supply or a design rated for the higher voltage.")
        rails = {r["name"]: _number(r["voltage_v"], 0, 17) for r in spec.get("rails", [])}
        _require(len(rails) == len(spec.get("rails", [])) and rails.get("GND", 0) == 0,
                 "Invalid rails")
        self.inputs["rails"] = [dict(name=k, voltage_v=v) for k, v in rails.items()]
        self.components = []
        self.counts = Counter()
        self.checks = []
        self.power = {"GND"}
        self.kinds = Counter(kind for kind, _ in blocks.values())
        for kind in ("buck_regulator", "ldo_regulator", "mcu_breakout", "rc_filter",
                     "opamp_stage", "usb_c_power", "barrel_jack"):
            _require(self.kinds[kind] <= 1, f"Ambiguous repeated {kind}")
        _require(not (self.kinds["barrel_jack"] and self.kinds["usb_c_power"]),
                 "Multiple input sources")
        self._resolve_rails(blocks, rails, spec)
        # Bind an explicit terminal to the functional output instead of
        # adding a second connector across the supply.
        self.filter_terminals = bool(self.kinds["rc_filter"] and not (self.kinds["opamp_stage"] or self.stages))
        outputs = sum(self.kinds[k] for k in ("opamp_stage", "hbridge_driver", "relay_driver"))
        self.terminal = None
        if self.kinds["screw_terminal"] and (outputs or self.filter_terminals):
            _require(outputs + self.filter_terminals == self.kinds["screw_terminal"] == 1,
                     "Ambiguous output terminal")
            self.terminal = next((key, p) for key, (k, p) in blocks.items() if k == "screw_terminal")
        for index, (key, (kind, params)) in enumerate(blocks.items(), 1):
            self.key = key
            self.edge = params.get("edge_preference", params.get("edge"))
            _require(self.edge in (None, "left", "right", "top", "bottom", "interior", "any"),
                     "Invalid edge")
            if kind != "screw_terminal" or not self.terminal:
                self._expand(kind, params, f"B{index}_")
        if self.kinds["header_gpio"]:
            # An explicit header replaces the full breakout. Mark unused
            # MCU and header pins as NC rather than inventing signal nets.
            uses = Counter(net for c in self.components for net in c["connections"].values())
            for c in self.components:
                for pin, net in c["connections"].items():
                    if net and net.startswith(("GPIO", "SDA", "SCL")) and uses[net] == 1:
                        c["connections"][pin] = None
                        for pad in c["pads"]:
                            if pad["number"] == pin:
                                pad["net"] = None
        terminal_supply = self.kinds["screw_terminal"] and not self.terminal
        if not (self.kinds["usb_c_power"] or self.kinds["barrel_jack"] or
                terminal_supply or self.kinds["header_gpio"] and not self.stages):
            if any(self.vin in c["connections"].values() for c in self.components):
                self.key = next(c["block_id"] for c in self.components
                                if self.vin in c["connections"].values())
                self.edge = None
                self.add("Header2", [self.vin, "GND"], "Supply")

    def _resolve_rails(self, blocks, rails, spec):
        self.vin = "VBUS" if self.kinds["usb_c_power"] else "VIN"
        self.rail = self.vin
        supply = rails.get("VIN", rails.get(self.vin, spec.get("rail_voltage_v")))
        if self.kinds["usb_c_power"]:
            _require(supply in (None, 5), "USB-C sink only supports 5 V")
        self.voltage = 5
        self.stages = {}
        # Resolve rails first. A consumer may precede its regulator in the spec.
        for kind in ("barrel_jack", "buck_regulator", "ldo_regulator"):
            for key, (k, p) in blocks.items():
                if k != kind:
                    continue
                if kind == "barrel_jack":
                    jack = supply if supply is not None else 5.4
                    self.voltage = _number(p.get("voltage_v", p.get("vin_v", jack)), 3, 17) - .4
                    continue
                intermediate = k == "buck_regulator" and self.kinds["ldo_regulator"]
                target = rails.get("VBUCK", 5) if intermediate else rails.get("VOUT", 3.3)
                v = _number(p.get("vout_v", p.get("output_voltage_v", p.get("vout", target))), 1, 6.5)
                if self.rail == "VIN" and not self.kinds["barrel_jack"]:
                    default = supply if supply is not None else max(5, v + 1.5)
                    self.voltage = _number(p.get("vin_v", default), 3, 17)
                _require(self.voltage > v, "Regulator needs a higher input voltage")
                self.stages[key] = (self.rail, self.voltage, v)
                self.rail = "VBUCK" if k == "buck_regulator" else "VCC"
                self.voltage = v
        if not self.stages and not (self.kinds["usb_c_power"] or self.kinds["barrel_jack"]):
            default = 3.3 if self.kinds["mcu_breakout"] or self.kinds["i2c_qwiic"] else 5
            for k, p in blocks.values():
                if k == "led_indicator" and supply is None:
                    supply = p.get("rail_voltage_v", p.get("voltage_v"))
            self.voltage = _number(default if supply is None else supply, 1.8, 17)
        self.power.update([self.vin, self.rail])

    def add(self, part_id, nets, value=None, nominal=None, *, block_id=None, edge=None, reference=None):
        _require(part_id in VERIFIED_PART_CATALOG, f"Unverified part {part_id}")
        part = VERIFIED_PART_CATALOG[part_id]
        _require(len(nets) == len(part["pins"]), "Pin count mismatch")
        prefix = part["prefix"]
        self.counts[prefix] += 1
        ref = reference or prefix + str(self.counts[prefix])
        connections = {pin["number"]: net for pin, net in zip(part["pins"], nets)}
        self.components.append(dict(
            ref=ref, block_id=block_id or self.key, part_id=part_id, value=value or part["value"],
            nominal=nominal, footprint=part["footprint"], package=part["package"],
            rating=part["rating"], pins=[pin.copy() for pin in part["pins"]], connections=connections,
            pads=[dict(pad, net=connections.get(pad["number"])) for pad in part["pads"]],
            edge_preference=(edge or self.edge or "interior") if prefix in ("J", "SW") else None))
        return ref

    def output(self, default, nets, label):
        if not self.terminal:
            return self.add(default, nets, label)
        key, params = self.terminal
        _require(params.get("pins", params.get("pin_count", len(nets))) == len(nets),
                 "Wrong terminal size for output")
        edge = params.get("edge_preference") or params.get("edge") or "interior"
        return self.add(f"Terminal{len(nets)}", nets, label, block_id=key, edge=edge)

    def resistor(self, a, b, ohms):
        return self.add("R", [a, b], _value(ohms, ""), ohms)

    def cap(self, a, farads, b="GND"):
        return self.add("Bulk" if farads >= 1e-5 else "C", [a, b], _value(farads, "F"), farads)

    def check(self, metric, target, refs, **args):
        self.checks.append(dict(block_id=self.key, metric=metric, target=target, refs=refs, **args))

    def _expand(self, kind, p, local):
        vin, rail, gnd = self.vin, self.rail, "GND"
        if kind == "usb_c_power":
            self.add("USB4125", ["CC1", vin, gnd, "CC2", vin, gnd, gnd])
            for cc in ("CC1", "CC2"):
                self.resistor(cc, gnd, 5100)
            self.cap(vin, 1e-6)
        elif kind == "barrel_jack":
            self.add("PJ-102AH", ["JACK", gnd, None])
            self.power.add("JACK")
            self.add("SS14", [vin, "JACK"])
            self.cap(vin, 47e-6)
        elif kind in ("screw_terminal", "header_gpio"):
            header = kind == "header_gpio"
            n = p.get("pins", p.get("pin_count", 8 if header else 2))
            _require(type(n) is int and 2 <= n <= (40 if header else 16), "Invalid connector size")
            signals = [f"GPIO{i}" for i in range(n - 2)]
            if header:
                if signals and self.kinds["button_reset"] and not self.kinds["mcu_breakout"]:
                    signals[-1] = "NRST"
                self.add(f"Header{n}", [gnd, rail, *signals])
            else:
                # Without an input jack the terminal supplies the board.
                output = self.kinds["barrel_jack"] or self.kinds["usb_c_power"]
                self.add(f"Terminal{n}", [rail if output else vin, gnd, *signals],
                         reference="J_OUT" if output and self.kinds["buck_regulator"]
                         and self.kinds["screw_terminal"] == 1 else None)
        elif kind == "buck_regulator":
            src, voltage, vout = self.stages[self.key]
            _number(voltage, 4.5, 17)
            self.power.update(["VBUCK", "SW"])
            self.add("TPS562200", [gnd, "SW", src, "FB", "EN", "BST"])
            self.resistor(src, "EN", 10000)
            inductance = 2.2e-6 if vout <= 1.8 else 3.3e-6 if vout <= 3.3 else 4.7e-6
            self.add("SRN6028", ["SW", "VBUCK"], _value(inductance, "H"), inductance)
            for _ in range(2):
                self.cap(src, 10e-6)
                self.cap("VBUCK", 22e-6)
            self.cap("BST", 100e-9, "SW")
            # TPS562200 SLVSCB0E eq. 2, 10k lower arm, three significant digits.
            top = self.resistor("VBUCK", "FB", float(f"{10000 * (vout / .765 - 1):.3g}"))
            bottom = self.resistor("FB", gnd, 10000)
            self.check("feedback_v", .765, [top, bottom], supply=vout)
        elif kind == "ldo_regulator":
            src, voltage, vout = self.stages[self.key]
            _number(voltage, vout + 1.3, 15)
            _require(vout in (1.8, 2.5, 3.3, 5), "Unverified LDO voltage")
            reg = self.add(f"AMS1117-{vout:.1f}", [gnd, rail, src])
            self.cap(src, 10e-6)
            self.cap(rail, 10e-6)
            self.check("ldo_v", vout, [reg], supply=voltage)
        elif kind == "rc_filter":
            hz = _number(p.get("cutoff_hz", 1000), 1, 1e6)
            c = _e24(1 / (math.tau * hz * 10000))
            r = _e24(1 / (math.tau * hz * c))
            if self.terminal and self.filter_terminals:
                self.add("Terminal2", ["IN", gnd], "Input", edge="left")
                self.output("Header2", ["FILTER", gnd], "Filtered")
            else:
                self.add("Header2", ["IN", gnd], "Input")
                self.add("Header2", ["FILTER", gnd], "Filtered")
            response = p.get("response", "low_pass")
            _require(response in ("low_pass", "high_pass"), "Invalid RC response")
            if response == "high_pass":
                refs = [self.resistor("FILTER", gnd, r), self.cap("IN", c, "FILTER")]
            else:
                refs = [self.resistor("IN", "FILTER", r), self.cap("FILTER", c)]
            self.check("cutoff_hz", hz, refs, response=response)
        elif kind == "opamp_stage":
            _number(self.voltage, 1.8, 6)
            gain = _number(p.get("gain", 2), 1, 101)
            src = "FILTER" if self.kinds["rc_filter"] else "IN"
            if src == "IN":
                self.add("Header2", [src, gnd], "Input")
            inv = "OUT" if gain == 1 else "INV"
            amp = self.add("MCP6002", ["OUT", inv, src, gnd, gnd, "SPARE", "SPARE", rail])
            self.output("Header2", ["OUT", gnd], "Output")
            self.cap(rail, 100e-9)
            if gain == 1:
                self.check("gain", gain, [amp])
            else:
                feedback = self.resistor("OUT", "INV", _e24((gain - 1) * 10000))
                self.check("gain", gain, [feedback, self.resistor("INV", gnd, 10000)])
        elif kind == "led_indicator":
            v = _number(p.get("rail_voltage_v", p.get("voltage_v", self.voltage)), 2.1, 15)
            _require(v == self.voltage, "LED voltage disagrees with supply")
            ma = _number(p.get("current_ma", p.get("target_current_ma", 5)), .1, 20)
            if "current_a" in p:
                ma = _number(p["current_a"], .0001, .02) * 1000
            if "resistance_ohm" in p:
                r = _number(p["resistance_ohm"], 1, 1e7)
                ma = (v - 2) * 1000 / r
            else:
                r = _e24((v - 2) * 1000 / ma)
            _require((v - 2)**2 / r <= .125 and (v - 2) / r <= .020, "LED rating exceeded")
            ref = self.resistor(rail, local + "A", r)
            self.add("LED", [gnd, local + "A"])
            self.check("current_a", ma / 1000, [ref], supply=v)
        elif kind == "mcu_breakout":
            _number(self.voltage, 2.4, 3.6)
            gpio = [f"GPIO{i}" for i in range(21)]
            self.add("STM32F030K6T6", [rail, *gpio[:2], "NRST", rail, *gpio[2:12],
                                      gnd, rail, *gpio[12:17], "SWDIO", "SWCLK",
                                      *gpio[17:], "SCL", "SDA", gnd, gnd])
            for c in (100e-9, 100e-9, 100e-9, 4.7e-6):
                self.cap(rail, c)
            self.add("Header5", [rail, "SWDIO", gnd, "SWCLK", "NRST"], "SWD")
            if not self.kinds["header_gpio"]:
                self.add("Header25", [gnd, rail, *gpio, "SCL", "SDA"], "GPIO")
        elif kind == "i2c_qwiic":
            _require(self.voltage == 3.3, "Qwiic requires 3.3 V")
            self.add("Qwiic", [gnd, rail, "SDA", "SCL"])
            for net in ("SDA", "SCL"):
                self.resistor(rail, net, 4700)
        elif kind == "button_reset":
            self.add("PTS810", ["NRST", gnd])
            self.resistor(rail, "NRST", 10000)
            self.cap("NRST", 100e-9)
        elif kind == "hbridge_driver":
            _number(self.voltage, 1.8, 7)
            a, b = local + "M1", local + "M2"
            self.power.update([a, b])
            self.add("DRV8837", [rail, a, b, gnd, "GPIO1", "GPIO0", rail, rail, gnd])
            self.cap(rail, 47e-6)
            self.cap(rail, 100e-9)
            self.output("Terminal2", [a, b], "Motor")
            self.add("Header3", [gnd, "GPIO0", "GPIO1"], "Control")
        elif kind == "relay_driver":
            _number(self.voltage, 4.5, 5.5)
            gate, coil = local + "G", local + "COIL"
            self.power.add(coil)
            self.add("AO3400A", [gate, gnd, coil])
            self.resistor("GPIO0", gate, 100)
            self.resistor(gate, gnd, 100000)
            self.add("SS14", [rail, coil])
            contacts = [local + name for name in ("COM", "NO", "NC")]
            self.add("G5LE-1-DC5", [contacts[0], coil, *contacts[1:], rail])
            self.output("Terminal3", contacts, "Contacts")
            self.add("Header2", [gnd, "GPIO0"], "Control")
        else:
            raise ValueError(f"Unverified block kind {kind}")

    def netlist(self):
        nets = defaultdict(list)
        for c in self.components:
            for pin, net in c["connections"].items():
                if net is not None:
                    nets[net].append(dict(ref=c["ref"], pin=pin))
        return dict(schema="kr_netlist_v1", project_name=self.project, inputs=self.inputs,
                    catalog_sha256=CATALOG_SHA256, components=self.components, checks=self.checks,
                    nets=[{"name": name, "class": "Power" if name in self.power else "Signal",
                           "endpoints": endpoints} for name, endpoints in sorted(nets.items())])


def _xy(x, y):
    return f"{x * 1.27:.2f} {y * 1.27:.2f}"


def _property(name, value, x, y, hide=False):
    hidden = " (hide yes)" if hide else ""
    return (f'(property "{name}" "{value}" (at {_xy(x, y)} 0)'
            f' (effects (font (size 1.27 1.27)){hidden}))')


def _graphics(key, rows):
    """Return symbol strokes and half-width in 50 mil grid units."""
    def line(*points):
        pts = " ".join(f"(xy {_xy(*p)})" for p in points)
        return f"(polyline (pts {pts}) (stroke (width 0.254) (type default)) (fill (type none)))"

    if key == "R":
        return [line((-2, 0), (-1.5, 1), (-.5, -1), (.5, 1), (1.5, -1), (2, 0))], 2
    if key in ("C", "Bulk"):
        return [line((x, -1.25), (x, 1.25)) for x in (-.5, .5)], .5
    if key == "SRN6028":
        return [f"(arc (start {_xy(i, 0)}) (mid {_xy(i+.5, .5)}) (end {_xy(i+1, 0)})"
                " (stroke (width 0.254) (type default)) (fill (type none)))"
                for i in range(-2, 2)], 2
    if key in ("LED", "SS14"):
        # Pin 1 (cathode) is on the left.
        drawing = [line((-1, 0), (1, 1), (1, -1), (-1, 0)), line((-1, -1), (-1, 1))]
        if key == "LED":
            for x in (-.5, .5):
                drawing.append(line((x, -.9), (x-.9, -1.8), (x-.5, -1.8)))
                drawing.append(line((x-.9, -1.8), (x-.9, -1.4)))
        else:
            drawing.extend([line((-1, 1), (-1.5, 1)), line((-1, -1), (-.5, -1))])
        return drawing, 1
    if key == "PTS810":
        return [line((-2, 0), (2, 1)), line((0, .5), (0, 1.5))], 2
    if key == "PWR_FLAG":
        return [line((-2, 0), (0, 1), (2, 0), (0, -1), (-2, 0))], 2
    return [f'(rectangle (start {_xy(-7, 1)}) (end {_xy(7, 1-2*rows)}) '
            '(stroke (width 0.254) (type default)) (fill (type background)))'], 7


def _symbol(key, part):
    """Define each pin once, including the sign change to sheet coordinates."""
    rows = (len(part["pins"]) + 1) // 2
    pins = []
    body, width = _graphics(key, rows)
    extent = 10 if width == 7 else 5
    for i, pin in enumerate(part["pins"]):
        side = -1 if i < rows else 1
        y = i % rows * 2
        pins.append((pin["number"], extent * side, y, side))
        body.append(f'(pin {pin["type"]} line (at {_xy(extent*side, -y)} {0 if side < 0 else 180})'
                    f' (length {(extent-width)*1.27:.3f}) (name "{pin["name"]}" (effects (font (size 1 1))))'
                    f' (number "{pin["number"]}" (effects (font (size 1 1)))))')
    props = [_property("Reference", part["prefix"], 0, 5, key == "PWR_FLAG"),
             _property("Value", key, 0, 3), _property("Footprint", part["footprint"], 0, 0, True)]
    include = "no" if key == "PWR_FLAG" else "yes"
    style = "" if width == 7 else "(pin_names (hide yes)) (pin_numbers (hide yes)) "
    lib = (f'{style}(in_bom {include}) (on_board {include}) ' + "\n".join(props) +
           f'\n(symbol "{key}_1_1" ' + "\n".join(body) + '))')
    return lib, pins, rows


def _schematic(netlist):
    project = netlist["project_name"]

    def uid(key):
        return str(uuid.uuid5(uuid.NAMESPACE_URL, project + "/" + key))

    root = uid("sheet")
    parts = {c["part_id"]: VERIFIED_PART_CATALOG[c["part_id"]] for c in netlist["components"]}
    components = list(netlist["components"])
    supplies = defaultdict(set)
    for c in components:
        for pin in c["pins"]:
            supplies[c["connections"][pin["number"]]].add(pin["type"])
    # Flag external supplies, ground and the passive side of the buck inductor.
    # Never place a flag against an existing regulator power output.
    for i, (net, types) in enumerate(sorted(supplies.items(), key=lambda x: str(x[0]))):
        if "power_in" in types and "power_out" not in types:
            parts["PWR_FLAG"] = dict(prefix="#FLG", footprint="",
                                     pins=[dict(number="1", name="~", type="power_out")])
            components.append(dict(ref=f"#FLG{i+1:03}", part_id="PWR_FLAG", value="PWR_FLAG",
                                   footprint="", connections={"1": net}))

    defs = {key: _symbol(key, part) for key, part in sorted(parts.items())}
    embedded = "\n".join(f'(symbol "HR:{key}" {d[0]}' for key, d in defs.items())
    library = "\n".join(f'(symbol "{key}" {d[0]}' for key, d in defs.items())
    content = []
    columns = min(8, max(3, math.ceil(math.sqrt(len(components)))))
    y = 18
    for start in range(0, len(components), columns):
        height = 0
        for j, c in enumerate(components[start:start+columns]):
            x = 30 + 50 * j
            ref, key = c["ref"], c["part_id"]
            _, pins, rows = defs[key]
            height = max(height, 2 * rows + 9)
            flag = key == "PWR_FLAG"
            include = "no" if flag else "yes"
            instance = [f'(symbol (lib_id "HR:{key}") (at {_xy(x, y)} 0) (unit 1)',
                        f'(in_bom {include}) (on_board {include}) (uuid "{uid(ref)}")',
                        _property("Reference", ref, x, y-5, flag),
                        _property("Value", c["value"], x, y-3),
                        _property("Footprint", c["footprint"], x, y, True)]
            for number, dx, dy, side in pins:
                net = c["connections"][number]
                stem = ref + "/" + number
                instance.append(f'(pin "{number}" (uuid "{uid(stem)}"))')
                a = _xy(x+dx, y+dy)
                b = _xy(x+dx+side*3, y+dy)
                if net is None:
                    content.append(f'(no_connect (at {a}) (uuid "{uid(stem+"/nc")}"))')
                    continue
                content.append(f'(wire (pts (xy {a}) (xy {b})) (stroke (width 0) (type default))'
                               f' (uuid "{uid(stem+"/wire")}"))')
                angle, align = (180, "right") if side < 0 else (0, "left")
                content.append(f'(label "{net}" (at {b} {angle}) (effects (font (size 1 1))'
                               f' (justify {align} bottom)) (uuid "{uid(stem+"/label")}"))')
            instance.append(f'(instances (project "{project}" (path "/{root}" '
                            f'(reference "{ref}") (unit 1)))))')
            content.extend(instance)
        y += height
    sheet = [f'(kicad_sch (version 20260306) (generator "hyperroute") (uuid "{root}")',
             f'(paper "User" {_xy(columns*50+12, y+44)})',
             f'(title_block (title "{project}") (comment 1 "Engineering review required"))',
             f'(lib_symbols {embedded})', *content, '(sheet_instances (path "/" (page "1"))))']
    return {
        project + ".kicad_sch": ("\n".join(sheet) + "\n").encode(),
        "HR.kicad_sym": f'(kicad_symbol_lib (version 20251024) (generator "hyperroute")\n{library})\n'.encode(),
        "sym-lib-table": (b'(sym_lib_table (version 7) (lib (name "HR") (type "KiCad") '
                          b'(uri "${KIPRJMOD}/HR.kicad_sym") (options "") (descr "")))\n'),
    }


def _files(netlist):
    classes = [dict(name=name, clearance=.2, track_width=width, via_diameter=.8, via_drill=.4)
               for name, width in (("Default", .25), ("Signal", .25), ("Power", .5))]
    patterns = [dict(netclass=net["class"], pattern="/" + net["name"]) for net in netlist["nets"]]
    project = dict(net_settings=dict(classes=classes, netclass_patterns=patterns))
    groups = {}
    for c in netlist["components"]:
        group = groups.setdefault((c["part_id"], c["value"]), dict(
            part_id=c["part_id"], value=c["value"], footprint=c["footprint"], rating=c["rating"],
            refs=[], quantity=0))
        group["refs"].append(c["ref"])
        group["quantity"] += 1
    return {**_schematic(netlist), netlist["project_name"] + ".kicad_pro": _json(project),
            "netlist.json": _json(netlist), "bom.json": _json(dict(items=list(groups.values())))}


def synthesize_schematic(spec, out_dir):
    """Write a complete project only after all blocks pass validation."""
    netlist = _Board(spec).netlist()
    files = _files(netlist)
    out = Path(out_dir)
    out.mkdir(parents=True, exist_ok=True)
    (out / "schematic_report.json").unlink(missing_ok=True)
    for name, data in files.items():
        (out / name).write_bytes(data)
    return netlist


def _erc(files, project, enabled):
    exe = shutil.which("kicad-cli")
    if not enabled or not exe:
        return dict(status="unavailable" if enabled else "disabled", errors=None, warnings=None)
    # KiCad can write local preferences beside its input. Keep them private.
    with tempfile.TemporaryDirectory() as folder:
        for name, data in files.items():
            (Path(folder) / name).write_bytes(data)
        run_hidden([exe, "sch", "erc", "--format", "json", "-o", "erc.json",
                    project + ".kicad_sch"], cwd=folder, check=True, capture_output=True, timeout=60)
        raw = json.loads((Path(folder) / "erc.json").read_bytes())
    _require(raw["sheets"] and "error" in raw["included_severities"], "Incomplete ERC output")
    violations = [dict(type=v["type"], severity=v["severity"], description=v["description"],
                       items=[i["description"] for i in v["items"]])
                  for sheet in raw["sheets"] for v in sheet["violations"]]
    violations.sort(key=_json)
    counts = Counter(v["severity"] for v in violations)
    return dict(status="failed" if counts["error"] else "passed", version=raw["kicad_version"],
                errors=counts["error"], warnings=counts["warning"], violations=violations)


def _probe(check, components):
    """Return independent idealized circuit cards, analysis, probe and closed form."""
    metric = check["metric"]
    parts = [components[ref] for ref in check["refs"]]
    if metric == "gain" and check["target"] == 1:
        pins = parts[0]["connections"]
        _require(pins["1"] == pins["2"] == "OUT", "Follower needs direct negative feedback")
        # Ideal closed-loop follower. Pin connectivity is checked above.
        return (["Vin in 0 0.01", "E1 out 0 in 0 1"], "op", "v(out)/v(in)", 1.0)
    a = parts[0]["nominal"]
    b = parts[-1]["nominal"]
    supply = check.get("supply")
    if metric == "cutoff_hz":
        # Recover the pole from the magnitude at the requested frequency.
        f = check["target"]
        if check["response"] == "high_pass":
            cards, op = [f"C1 in out {b}", f"R1 out 0 {a}"], "*"
        else:
            cards, op = [f"R1 in out {a}", f"C1 out 0 {b}"], "/"
        return (["Vin in 0 DC 0 AC 1", *cards], f"ac lin 1 {f} {f}",
                f"{f}{op}sqrt(1/mag(v(out))^2-1)", 1 / (math.tau * a * b))
    if metric == "gain":
        return (["Vin in 0 0.01", "E1 out 0 in fb 1e8", f"R1 out fb {max(a, 1e-6)}",
                 f"R2 fb 0 {b}"], "op", "v(out)/v(in)", 1 + a / b)
    if metric == "feedback_v":
        return ([f"Vout out 0 {supply}", f"R1 out fb {a}", f"R2 fb 0 {b}"],
                "op", "v(fb)", supply * b / (a + b))
    if metric == "current_a":
        return ([f"Vin in 0 {supply}", f"R1 in led {a}", "Vf led 0 2"],
                "op", "i(vf)", (supply - 2) / a)
    rated = float(parts[0]["part_id"].split("-")[1])
    return ([f"Vin in 0 {supply}", f"Breg out 0 V=min({rated},V(in)-1.3)", "Rload out 0 1000"],
            "op", "v(out)", min(rated, supply - 1.3))


def _spice(netlist, enabled):
    if not enabled or not netlist["checks"]:
        return dict(status="disabled" if not enabled else "not_applicable", checks=[])
    exe = shutil.which("ngspice_con") or shutil.which("ngspice")
    components = {c["ref"]: c for c in netlist["components"]}
    results = []
    for check in netlist["checks"]:
        cards, analysis, probe, expected = _probe(check, components)
        lines = ["HyperRoute ideal pre-check", *cards, ".control", "set numdgt=12",
                 analysis, "let measured = " + probe, "print measured", "quit", ".endc", ".end"]
        deck = ("\n".join(lines) + "\n").encode()
        measured = expected
        if exe:
            with tempfile.TemporaryDirectory() as folder:
                (Path(folder) / "check.cir").write_bytes(deck)
                proc = run_hidden([exe, "-n", "-b", "check.cir"], cwd=folder, capture_output=True,
                                  check=True, timeout=30)
            matches = re.findall(rb"^measured\s*=\s*([+\-.eE0-9]+)\s*$", proc.stdout, re.M)
            _require(len(matches) == 1, "Missing or ambiguous ngspice result")
            measured = float(matches[0])
            _require(math.isfinite(measured), "Nonfinite ngspice result")
        tolerance = .01 if check["metric"] in ("feedback_v", "ldo_v") else .10
        if check["metric"] == "gain" and check["target"] == 1:
            tolerance = 0
        passed = (math.isclose(measured, expected, rel_tol=1e-4) and
                  math.isclose(measured, check["target"], rel_tol=tolerance))
        results.append(dict(**check, analytical=expected, measured=measured, passed=passed,
                            deck_sha256=_sha(deck)))
    return dict(status="passed" if all(r["passed"] for r in results) else "failed",
                engine="ngspice" if exe else "analytical", checks=results)


def verify_schematic(out_dir, *, run_erc=True, run_spice=True):
    """Replay the design before reporting provenance or running any external tool."""
    out = Path(out_dir)
    report_path = out / "schematic_report.json"
    report_path.unlink(missing_ok=True)
    inputs = json.loads((out / "netlist.json").read_bytes())["inputs"]
    netlist = _Board(inputs).netlist()
    files = _files(netlist)
    for name, data in files.items():
        _require((out / name).read_bytes() == data, f"Changed schematic artifact {name}")
    erc = _erc(files, netlist["project_name"], run_erc)
    spice = _spice(netlist, run_spice)
    keys = sorted({c["part_id"] for c in netlist["components"]})
    report = dict(schema="kr_schematic_report_v1", catalog_sha256=CATALOG_SHA256,
                  digests={name: _sha(data) for name, data in files.items()},
                  verified_parts=[dict(part_id=k, source=VERIFIED_PART_CATALOG[k]["source"],
                                       sha256=_sha(_json(VERIFIED_PART_CATALOG[k]))) for k in keys],
                  erc=erc, spice=spice, safety=inputs["safety"], ready_to_fab=False,
                  passed="failed" not in (erc["status"], spice["status"]))
    report_path.write_bytes(_json(report))
    return report


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--spec", type=Path, required=True)
    parser.add_argument("--out-dir", type=Path, required=True)
    parser.add_argument("--no-erc", action="store_true")
    parser.add_argument("--no-spice", action="store_true")
    args = parser.parse_args(argv)
    try:
        synthesize_schematic(json.loads(args.spec.read_bytes()), args.out_dir)
        report = verify_schematic(args.out_dir, run_erc=not args.no_erc, run_spice=not args.no_spice)
    except (ValueError, OSError, KeyError, TypeError, subprocess.SubprocessError) as exc:
        print(f"Schematic failed: {exc}", file=sys.stderr)
        return 2
    return 0 if report["passed"] else 1


if __name__ == "__main__":
    sys.exit(main())
