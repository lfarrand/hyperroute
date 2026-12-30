# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Item 643. Check template topology offline and compare to real exported KiCad nets."""
import hashlib
import io
import json
import math
import os
from pathlib import Path
import runpy
import shutil
import sys
import tempfile
import unittest
from unittest import mock
import uuid
import xml.etree.ElementTree as ET

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import prompt_schematic as ps


CASES = (
    "usb_c_power buck_regulator led_indicator screw_terminal",
    "mcu_breakout ldo_regulator i2c_qwiic button_reset header_gpio",
    "rc_filter opamp_stage",
    "relay_driver barrel_jack",
    "hbridge_driver",
)
KINDS = " ".join(CASES).split()
LIVE = os.getenv("KR_REQUIRE_LIVE") == "1"


def spec(kinds, **params):
    return dict(schema_version="kr_board_spec_v1", project_name="demo",
                safety=dict(status="ok"), blocks=[
                    dict(id=k, kind=k, edge="left", params=params.get(k, {}))
                    for k in kinds.split()])


def by_id(netlist, part):
    return next(c for c in netlist["components"] if c["part_id"] == part)


class SchematicTests(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.out = Path(folder.name) / "design"

    def build(self, kinds, **params):
        return ps.synthesize_schematic(spec(kinds, **params), self.out)

    def test_catalog(self):
        self.assertEqual(ps.CATALOG_SHA256, "cfa666dd909cda7f5620e63b15bfb1d344d4408d8d32b48e8691cb8b5f570995")
        for key, part in ps.VERIFIED_PART_CATALOG.items():
            pins = {p["number"] for p in part["pins"]}
            self.assertEqual(len(pins), len(part["pins"]))
            self.assertEqual(pins, {p["number"] for p in part["pads"]} - {"MP"}, key)
            self.assertTrue(part["source"] and part["rating"] and ":" in part["footprint"])
            for p in part["pins"]:
                self.assertIn(p["type"], ("passive", "input", "output", "bidirectional",
                                          "power_in", "power_out"))
        with mock.patch.dict(ps.VERIFIED_PART_CATALOG, {"fake": {}}), self.assertRaisesRegex(
                ValueError, "Catalog changed"):
            self.build("led_indicator")

    def test_all_blocks_and_repeatability(self):
        self.assertEqual(len(set(KINDS)), 14)
        for kinds in (*KINDS, *CASES):
            with self.subTest(kinds=kinds):
                netlist = self.build(kinds)
                self.assertEqual(netlist, json.loads((self.out / "netlist.json").read_bytes()))
                files = {f.name: f.read_bytes() for f in self.out.iterdir()}
                self.assertEqual(set(files), {"demo.kicad_sch", "demo.kicad_pro", "netlist.json",
                                              "bom.json", "HR.kicad_sym", "sym-lib-table"})
                self.build(kinds)
                self.assertEqual(files, {f.name: f.read_bytes() for f in self.out.iterdir()})
                self.assertNotIn(b"\r", b"".join(files.values()))
                bom = json.loads(files["bom.json"])["items"]
                refs = [c["ref"] for c in netlist["components"]]
                self.assertCountEqual(refs, [ref for row in bom for ref in row["refs"]])
                self.assertEqual(len(set(refs)), sum(row["quantity"] for row in bom))
                self.assertEqual(set(kinds.split()), {c["block_id"] for c in netlist["components"]})
                for c in netlist["components"]:
                    part = ps.VERIFIED_PART_CATALOG[c["part_id"]]
                    self.assertEqual(c["footprint"], part["footprint"])
                    self.assertEqual(c["pins"], part["pins"])
                    for pad in c["pads"]:
                        self.assertEqual(pad["net"], c["connections"].get(pad["number"]))
                    self.assertIn(str(uuid.uuid5(uuid.NAMESPACE_URL, "demo/" + c["ref"])).encode(),
                                  files["demo.kicad_sch"])

    def test_usb_buck_led(self):
        n = self.build(CASES[0])
        usb = by_id(n, "USB4125")
        self.assertEqual(usb["edge_preference"], "left")
        self.assertEqual(usb["connections"], dict(A5="CC1", A9="VBUS", A12="GND",
                                                  B5="CC2", B9="VBUS", B12="GND", SH="GND"))
        resistors = [c for c in n["components"] if c["part_id"] == "R"]
        for i, resistor in enumerate(resistors[:2], 1):
            self.assertEqual(resistor["nominal"], 5100)
            self.assertEqual(resistor["connections"], {"1": f"CC{i}", "2": "GND"})
        self.assertEqual(list(by_id(n, "TPS562200")["connections"].values()),
                         ["GND", "SW", "VBUS", "FB", "EN", "BST"])
        self.assertEqual(by_id(n, "Terminal2")["connections"]["1"], "VBUCK")
        self.assertEqual(resistors[-1]["nominal"], 270)
        self.assertEqual(resistors[-1]["connections"]["1"], "VBUCK")
        self.assertEqual(by_id(n, "LED")["connections"]["1"], "GND")
        self.assertEqual(by_id(n, "SRN6028")["connections"], {"1": "SW", "2": "VBUCK"})
        self.assertTrue(any(c["connections"] == {"1": "BST", "2": "SW"} and c["value"] == "100nF"
                            for c in n["components"]))

    def test_logic(self):
        n = self.build(CASES[1], header_gpio={"pins": 6})
        pins = by_id(n, "STM32F030K6T6")["connections"]
        self.assertEqual([pins[str(i)] for i in [1, 4, 5, 16, 17, 23, 24, 29, 30, 31, 32]],
                         "VCC NRST VCC GND VCC SWDIO SWCLK SCL SDA GND GND".split())
        self.assertEqual(list(by_id(n, "Qwiic")["connections"].values()), ["GND", "VCC", "SDA", "SCL"])
        self.assertEqual(by_id(n, "Header6")["connections"]["3"], pins["2"])
        self.assertEqual(by_id(n, "PTS810")["connections"]["1"], "NRST")
        self.assertEqual([pad["net"] for pad in by_id(n, "AMS1117-3.3")["pads"] if pad["number"] == "2"],
                         ["VCC", "VCC"])
        self.assertEqual(sum(c["value"] == "4.7k" for c in n["components"]), 2)

    def test_contacts_and_motor(self):
        n = self.build(CASES[3])
        coil = by_id(n, "G5LE-1-DC5")["connections"]
        self.assertEqual(coil["5"], "VIN")
        self.assertEqual(coil["2"], by_id(n, "AO3400A")["connections"]["3"])
        self.assertEqual(by_id(n, "SS14")["connections"], {"1": "VIN", "2": coil["2"]})
        self.assertEqual([coil[str(i)] for i in (1, 3, 4)], list(by_id(n, "Terminal3")["connections"].values()))
        n = self.build(CASES[4])
        driver = by_id(n, "DRV8837")["connections"]
        self.assertEqual(driver["9"], "GND")
        self.assertEqual([driver["2"], driver["3"]], list(by_id(n, "Terminal2")["connections"].values()))

    def test_rails_and_cascade(self):
        design = spec("screw_terminal buck_regulator led_indicator", screw_terminal={"pins": 4})
        design["rails"] = [dict(name=k, voltage_v=v, max_current_a=0)
                           for k, v in [("GND", 0), ("VIN", 12), ("VOUT", 5)]]
        n = ps.synthesize_schematic(design, self.out)
        self.assertEqual(n["checks"][0]["supply"], 5)
        self.assertEqual(by_id(n, "Terminal4")["pads"][-1]["x_mm"], 15.24)
        self.assertEqual(n["components"][-2]["value"], "620")
        n = self.build("buck_regulator ldo_regulator", buck_regulator={"vin_v": 12})
        self.assertEqual(by_id(n, "AMS1117-3.3")["connections"]["3"], "VBUCK")

    def test_explicit_indicator_resistance_survives_replay(self):
        import prompt_spec
        for value in ("1k resistor", "1 kOhm", "1 kΩ"):
            with self.subTest(value=value):
                board = prompt_spec.compile_prompt_to_spec("5 V LED indicator with " + value)
                netlist = ps.synthesize_schematic(board, self.out)
                self.assertEqual(by_id(netlist, "R")["value"], "1k")
                ps.verify_schematic(self.out, run_erc=False, run_spice=False)

    def test_values(self):
        n = self.build("led_indicator", led_indicator={"rail_voltage_v": 3.3, "current_a": .01})
        self.assertEqual(by_id(n, "R")["value"], "130")
        for response in ("low_pass", "high_pass"):
            n = self.build(CASES[2], rc_filter={"cutoff_hz": 2300, "response": response},
                           opamp_stage={"gain": 4.3})
            r, c = by_id(n, "R"), by_id(n, "C")
            self.assertAlmostEqual(1 / (math.tau * r["nominal"] * c["nominal"]), 2300, delta=150)
            self.assertEqual("IN" in c["connections"].values(), response == "high_pass")
            self.assertEqual(by_id(n, "MCP6002")["connections"]["3"], "FILTER")
            self.assertEqual(n["checks"][1]["target"], 4.3)
        follower = self.build("opamp_stage", opamp_stage={"gain": 1})
        amp = by_id(follower, "MCP6002")
        self.assertEqual(amp["connections"]["1"], amp["connections"]["2"])
        self.assertFalse(any(p["part_id"] == "R" for p in follower["components"]))

    def test_package_api_and_review(self):
        with mock.patch.object(sys, "path", [str(ROOT), *sys.path]):
            from tools import prompt_schematic
        design = dict(spec("led_indicator"), rail_voltage_v=3.3,
                      prompt="private", safety=dict(status="review_required"))
        n = prompt_schematic.synthesize_schematic(design, self.out)
        self.assertEqual(by_id(n, "R")["nominal"], 270)
        self.assertNotIn("prompt", n["inputs"])
        report = ps.verify_schematic(self.out, run_erc=False, run_spice=False)
        self.assertEqual(report["safety"]["status"], "review_required")
        self.assertFalse(report["ready_to_fab"])

    def test_refused_and_unverified(self):
        with self.assertRaisesRegex(ValueError, "Safety refused"):
            ps.synthesize_schematic(dict(safety=dict(status="refused")), self.out)
        with self.assertRaisesRegex(ValueError, "Unverified block"):
            self.build("led_indicator custom")
        self.assertFalse(self.out.exists())

    def test_invalid_inputs(self):
        for design in [dict(blocks=[]), dict(spec("rc_filter"), project_name="../demo"),
                       dict(spec("rc_filter"), schema_version="v2"),
                       spec("rc_filter", rc_filter={"cutoff_hz": float("nan")}),
                       spec("rc_filter", rc_filter={"pinout": "invented"}),
                       spec("rc_filter", rc_filter={"response": "band_pass"}),
                       spec("header_gpio", header_gpio={"pins": 41}),
                       spec("led_indicator", led_indicator={"voltage_v": 12, "current_ma": 20}),
                       spec("barrel_jack usb_c_power"), spec("usb_c_power i2c_qwiic"),
                       spec("ldo_regulator", ldo_regulator={"vout_v": 3.1}),
                       spec("usb_c_power buck_regulator", buck_regulator={"vout_v": 5}),
                       spec("opamp_stage opamp_stage")]:
            with self.subTest(design=design), self.assertRaises(ValueError):
                ps.synthesize_schematic(design, self.out)
        self.assertFalse(self.out.exists())

    @mock.patch("shutil.which", return_value=None)
    def test_offline_report(self, _):
        for kinds in CASES:
            n = self.build(kinds)
            report = ps.verify_schematic(self.out)
            self.assertEqual(report["erc"]["status"], "unavailable")
            self.assertIsNone(report["erc"]["errors"])
            self.assertFalse(report["ready_to_fab"])
            self.assertEqual({r["part_id"] for r in report["verified_parts"]},
                             {c["part_id"] for c in n["components"]})
            for name, digest in report["digests"].items():
                self.assertEqual(digest, hashlib.sha256((self.out / name).read_bytes()).hexdigest())
            if n["checks"]:
                self.assertEqual(report["spice"]["engine"], "analytical")
                self.assertTrue(report["passed"])
            self.assertEqual(report, ps.verify_schematic(self.out))
        (self.out / "bom.json").write_text("{}")
        with self.assertRaisesRegex(ValueError, "Changed schematic artifact"):
            ps.verify_schematic(self.out)
        self.assertFalse((self.out / "schematic_report.json").exists())

    def test_cli(self):
        source = self.out.parent / "spec.json"
        source.write_bytes(json.dumps(spec(CASES[0])).encode())
        args = ["--spec", str(source), "--out-dir", str(self.out), "--no-erc", "--no-spice"]
        with mock.patch.object(sys, "argv", ["prompt_schematic.py", *args]), self.assertRaises(SystemExit) as ex:
            runpy.run_path(ps.__file__, run_name="__main__")
        self.assertEqual(ex.exception.code, 0)
        report = json.loads((self.out / "schematic_report.json").read_bytes())
        self.assertEqual(report["erc"]["status"], "disabled")
        self.assertEqual(report["spice"]["status"], "disabled")
        source.write_text("{}")
        with mock.patch("sys.stderr", new_callable=io.StringIO):
            self.assertEqual(ps.main(args), 2)

    @mock.patch("shutil.which", return_value="tool")
    def test_verifier_failures(self, _):
        self.build("led_indicator")
        def bad_erc(cmd, cwd, **kwargs):
            violations = [dict(type="test", severity=s, description=s, items=[])
                          for s in ("error", "warning")]
            (Path(cwd) / "erc.json").write_text(json.dumps(dict(
                kicad_version="10", included_severities=["error", "warning"],
                sheets=[dict(violations=violations)])))
        with mock.patch.object(ps, "run_hidden", side_effect=bad_erc):
            report = ps.verify_schematic(self.out, run_spice=False)
            self.assertFalse(report["passed"])
            self.assertEqual((report["erc"]["errors"], report["erc"]["warnings"]), (1, 1))
        with mock.patch.object(ps, "run_hidden") as run:
            run.return_value.stdout = b"measured = 1.0\n"
            self.assertFalse(ps.verify_schematic(self.out, run_erc=False)["passed"])
            run.return_value.stdout = b""
            with self.assertRaisesRegex(ValueError, "Missing or ambiguous"):
                ps.verify_schematic(self.out, run_erc=False)

    @unittest.skipUnless(LIVE or shutil.which("ngspice_con") or shutil.which("ngspice"), "ngspice unavailable")
    def test_live_ngspice(self):
        seen = set()
        for kinds in (*CASES[:3], "rc_filter"):
            self.build(kinds, rc_filter=dict(response="high_pass" if kinds == "rc_filter" else "low_pass"))
            result = ps.verify_schematic(self.out, run_erc=False)["spice"]
            self.assertEqual(result["engine"], "ngspice")
            self.assertEqual(result["status"], "passed", result)
            for check in result["checks"]:
                self.assertTrue(math.isclose(check["analytical"], check["measured"], rel_tol=1e-5))
                seen.add(check["metric"])
        self.assertEqual(seen, {"feedback_v", "ldo_v", "cutoff_hz", "gain", "current_a"})

    @unittest.skipUnless(LIVE or shutil.which("kicad-cli"), "KiCad unavailable")
    def test_live_erc_and_exported_connectivity(self):
        for kinds in CASES:
            with self.subTest(kinds=kinds):
                n = self.build(kinds)
                report = ps.verify_schematic(self.out, run_spice=False)["erc"]
                self.assertEqual(report["errors"], 0, report)
                self.assertFalse([v for v in report["violations"] if "lib_symbol" in v["type"]])
                ps.run_hidden(["kicad-cli", "sch", "export", "netlist", "--format", "kicadxml",
                               "-o", "nets.xml", "demo.kicad_sch"], cwd=self.out,
                              capture_output=True, check=True, timeout=60)
                xml = ET.parse(self.out / "nets.xml")
                actual = {net.get("name"): (net.get("class").split(",")[0],
                          sorted((node.get("ref"), node.get("pin")) for node in net.findall("node")))
                          for net in xml.findall("./nets/net") if net.get("name").startswith("/")}
                self.assertEqual(actual, {"/" + net["name"]: (net["class"],
                                 sorted((p["ref"], p["pin"]) for p in net["endpoints"]))
                                 for net in n["nets"]})
                self.assertEqual({c.get("ref"): c.findtext("footprint") for c in xml.findall("./components/comp")},
                                 {c["ref"]: c["footprint"] for c in n["components"]})


if __name__ == "__main__":
    unittest.main()
