# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Item 647. Qualify the integrated catalog, native CLI and loopback studio."""
import hashlib
from http.client import HTTPConnection
import json
import os
from pathlib import Path
import re
import shutil
import sys
import tempfile
import threading
import unittest
from unittest.mock import patch
from xml.etree import ElementTree

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
from tools import prompt_board_build, prompt_schematic, prompt_spec, prompt_studio_ui, prompt_to_pcb
from tools.kicad_roundtrip import run_hidden


# Brief, outline, copper layers and expected electrical nets.
CASES = (
    ("1 kHz RC low-pass filter on a 35x25 mm 2-layer board with screw terminals", 35, 25, 2, 3),
    ("5V to 3.3V 2A buck converter on a 50x35 mm 2-layer board with USB-C power input on left edge, "
     "status LED, screw terminal output on right edge, and 4x M3 mounting holes", 50, 35, 2, 10),
    ("3.3V LDO power board on a 45x30 mm 2-layer board with USB-C input, "
     "I2C Qwiic connector, and status LED", 45, 30, 2, 8),
    ("Op-amp stage with gain of 10 on a 45x35 mm 2-layer board with 3.3V LDO, "
     "barrel jack input, and screw terminal output", 45, 35, 2, 8),
    ("MCU breakout board on a 55x45 mm 4-layer board with 3.3V LDO, USB-C power input, "
     "I2C Qwiic connector, reset button, and 8-pin GPIO header", 55, 45, 4, 16),
    ("H-bridge motor driver on a 55x40 mm 2-layer board with barrel jack input, "
     "screw terminal output, and status LED", 55, 40, 2, 8),
    ("5V relay driver on a 55x40 mm 2-layer board with barrel jack input, "
     "screw terminal output, and status LED", 55, 40, 2, 10),
    ("45x35 mm 4-layer board with USB-C power input, 3.3V LDO, status LED, "
     "reset button, and 6-pin GPIO header", 45, 35, 4, 7),
    ("make board 5 mm narrower and move screw terminal to bottom edge", 45, 35, 2, 10),
)
REFUSED = ("230V AC mains dimmer", "patient-connected medical defibrillator")
UNKNOWN = "custom XYZ9876 block"
ROUTER = os.getenv("KR_ROUTER") or shutil.which("hyperroute")
SVG = "{http://www.w3.org/2000/svg}"


def read(folder, name):
    return json.loads((folder / name).read_bytes())


def files(folder):
    return {p.name: p.read_bytes() for p in folder.iterdir() if p.is_file()}


class Contracts(unittest.TestCase):
    def design(self, number):
        prompt = CASES[number-1][0]
        spec = prompt_spec.compile_prompt_to_spec(prompt)
        with tempfile.TemporaryDirectory() as folder:
            netlist = prompt_schematic.synthesize_schematic(spec, folder)
            self.assertEqual(netlist, prompt_schematic.synthesize_schematic(spec, folder))
        return spec, netlist

    def test_starter_circuits(self):
        templates = prompt_studio_ui.PromptStudioController.list_templates()
        designs = []
        for template in templates[:4]:
            spec = prompt_spec.compile_prompt_to_spec(template["prompt"])
            with tempfile.TemporaryDirectory() as folder:
                netlist = prompt_schematic.synthesize_schematic(spec, folder)
                designs.append({p["ref"]: p for p in netlist["components"]})
                if "Op-Amp" in template["title"]:
                    proof = prompt_schematic.verify_schematic(folder, run_erc=False)["spice"]
                    gain, = [c for c in proof["checks"] if c["metric"] == "gain"]
                    self.assertEqual((gain["target"], gain["measured"], gain["passed"]), (1, 1, True))
                prompt_board_build.build_kicad_pcb(spec, netlist, folder)
        buck, follower, mcu, leds = designs
        self.assertEqual(buck["J_OUT"]["connections"], {"1": "VBUCK", "2": "GND"})
        self.assertEqual(follower["U1"]["connections"]["2"], "OUT")
        self.assertTrue(any(p["part_id"] == "Qwiic" for p in mcu.values()))
        self.assertEqual(set(leds), {"D1", "D2", "R1", "R2", "J1"})
        self.assertNotEqual(leds["D1"]["connections"]["2"], leds["D2"]["connections"]["2"])
        for i in ("1", "2"):
            self.assertIn(leds["D"+i]["connections"]["2"], leds["R"+i]["connections"].values())

    def test_ldo_output_and_explicit_supplies(self):
        for i in (3, 4, 5, 8):
            spec, netlist = self.design(i)
            self.assertEqual([r["voltage_v"] for r in spec["rails"]], [0, 5, 3.3])
            self.assertIn("rails.VIN.voltage_v", [a["field"] for a in spec["assumptions"]])
            self.assertIn("AMS1117-3.3", [p["part_id"] for p in netlist["components"]])
        spec = prompt_spec.compile_prompt_to_spec("9V input, 3.3V LDO")
        self.assertEqual([r["voltage_v"] for r in spec["rails"]], [0, 9, 3.3])

    def test_functional_terminals(self):
        for i, expected in [(1, [["IN", "GND"], ["FILTER", "GND"]]), (2, [["VBUCK", "GND"]]),
                            (4, [["OUT", "GND"]]), (6, [["B1_M1", "B1_M2"]]),
                            (7, [["B1_COM", "B1_NO", "B1_NC"]])]:
            with self.subTest(case=i):
                spec, netlist = self.design(i)
                terms = [c for c in netlist["components"] if c["part_id"].startswith("Terminal")]
                self.assertEqual([list(c["connections"].values()) for c in terms], expected)
                self.assertEqual(terms[-1]["edge_preference"], "right")
                self.assertEqual(prompt_board_build.place_components(spec, netlist)["courtyard_overlaps"], 0)

    def test_breakout_header_and_reset(self):
        for i, pins in ((5, 8), (8, 6)):
            spec, netlist = self.design(i)
            parts = {c["part_id"]: c for c in netlist["components"]}
            self.assertNotIn("Header25", parts)
            header = parts[f"Header{pins}"]["connections"]
            self.assertEqual(list(header.values())[:2], ["GND", "VCC"])
            if i == 5:
                self.assertEqual(list(header.values())[2:], [f"GPIO{k}" for k in range(6)])
                self.assertIsNone(parts["STM32F030K6T6"]["connections"]["10"])
            else:
                self.assertEqual(list(header.values())[2:], [None, None, None, "NRST"])
            self.assertTrue(all(len(n["endpoints"]) > 1 for n in netlist["nets"]))
            self.assertEqual(prompt_board_build.place_components(spec, netlist)["layers"], 4)

    def test_connector_descenders_clear_the_reference(self):
        spec, netlist = self.design(4)
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp)
            prompt_board_build.build_kicad_pcb(spec, netlist, folder)
            pcb, = folder.glob("*.kicad_pcb")
            board, = prompt_to_pcb.pcb.parse_sexpr(pcb.read_text(encoding="utf-8"))
            checked = set()
            for fp in board.find_all("footprint"):
                fields = {prop.atom(1): prop for prop in fp.find_all("property")}
                value, ref = fields["Value"], fields["Reference"]
                if value.atom(2) in ("Input", "Output"):
                    checked.add(value.atom(2))
                    self.assertEqual(value.find("layer").atom(1), "F.SilkS")
                    self.assertGreater(ref.find("at").num(2) - value.find("at").num(2), 1.3)
            self.assertEqual(checked, {"Input", "Output"})

    def test_terminal_binding_requires_one_output_and_keeps_the_supply(self):
        with tempfile.TemporaryDirectory() as folder:
            for brief in ("op-amp", "relay driver", "H-bridge motor driver"):
                spec = prompt_spec.compile_prompt_to_spec(brief + " with screw terminal output")
                parts = prompt_schematic.synthesize_schematic(spec, folder)["components"]
                self.assertIn("Supply", [p["value"] for p in parts])
            spec = prompt_spec.compile_prompt_to_spec("relay driver, motor driver, screw terminal")
            with self.assertRaisesRegex(ValueError, "Ambiguous output terminal"):
                prompt_schematic.synthesize_schematic(spec, folder)

    def test_requirements_cannot_disappear_behind_an_indicator(self):
        for clause in ("wireless", "RF transceiver", "antenna", "three status LEDs", "3 LEDs",
                       "3 LED indicators", "<em>extra</em>", "two LEDs each with a terminal"):
            with self.subTest(clause=clause), tempfile.TemporaryDirectory() as folder:
                report = prompt_to_pcb.run_prompt_to_pcb("5V LED with " + clause, folder)
                self.assertEqual(report["status"], "incomplete")
                self.assertFalse(report["unverified_placeholder"]["verified"])
                self.assertFalse(report["sha256"])

    def test_noop_edit_stops_before_board_build(self):
        with tempfile.TemporaryDirectory() as tmp:
            original = Path(tmp) / "original"
            original.mkdir()
            spec = prompt_spec.compile_prompt_to_spec("5V LED indicator")
            (original / "spec.json").write_text(json.dumps(spec))
            result = prompt_to_pcb.run_prompt_to_pcb("make it fly to Mars", Path(tmp) / "edit",
                                                      edit_from=original)
            self.assertEqual(result["status"], "incomplete")
            self.assertIn("No change detected", result["warnings"][0])
            self.assertFalse(result["sha256"])

    def test_no_placeholder_pinout(self):
        for text in (UNKNOWN, "status LED and unknown custom part XYZ9876", "RP2040 with 3.3V LDO"):
            with tempfile.TemporaryDirectory() as folder:
                result = prompt_to_pcb.run_prompt_to_pcb(text, folder)
                self.assertEqual(result["status"], "incomplete")
                self.assertEqual(result["unverified_placeholder"], {"description": text, "verified": False})
                self.assertFalse(result["sha256"])
                edited = prompt_to_pcb.run_prompt_to_pcb("add status LED", folder, edit_from=folder)
                self.assertIs(edited["unverified_placeholder"]["verified"], False)

    def test_studio_checks_the_netlist_digest(self):
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp)
            spec = prompt_spec.compile_prompt_to_spec(CASES[0][0])
            prompt_schematic.synthesize_schematic(spec, folder)
            prompt_schematic.verify_schematic(folder, run_erc=False, run_spice=False)
            from kicad_plugin.hyperroute_ipc import prompt_studio

            def verified():
                parts = prompt_studio._details({}, prompt_studio._collect(folder))["bom"]
                return [part["verified"] for part in parts]

            self.assertEqual(verified(), [True] * 4)
            path = folder / "netlist.json"
            path.write_bytes(path.read_bytes() + b" ")
            self.assertEqual(verified(), [False] * 4)

    def test_studio_collect_allows_symlinked_root_ancestor_but_rejects_interior_link(self):
        from unittest import mock
        from kicad_plugin.hyperroute_ipc import prompt_studio

        with tempfile.TemporaryDirectory() as tmp:
            real_folder = Path(tmp).resolve()
            data_file = real_folder / "netlist.json"
            data_file.write_text("{}", encoding="utf-8")
            alias_folder = Path(tmp) / "alias_root"
            alias_file = alias_folder / "netlist.json"

            real_resolve = Path.resolve

            def fake_resolve(self, *args, **kwargs):
                if self == alias_folder:
                    return real_folder
                if self == alias_file:
                    return data_file
                return real_resolve(self, *args, **kwargs)

            with mock.patch.object(Path, "resolve", fake_resolve), \
                 mock.patch.object(Path, "is_symlink", lambda self: False):
                prompt_studio._check_file(alias_folder, alias_file)

            with mock.patch.object(Path, "resolve", lambda self, *a, **kw: real_folder if self == alias_folder else real_folder.parent / "escaped.json"), \
                 mock.patch.object(Path, "is_symlink", lambda self: False):
                with self.assertRaisesRegex(ValueError, "Unsafe generated file"):
                    prompt_studio._check_file(alias_folder, alias_file)


class Live(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not (ROUTER and shutil.which("kicad-cli") and
                (shutil.which("ngspice_con") or shutil.which("ngspice"))):
            message = "Requires KR_ROUTER, kicad-cli and ngspice_con or ngspice"
            if os.getenv("KR_REQUIRE_LIVE") == "1":
                raise AssertionError(message)
            raise unittest.SkipTest(message)
        cls.router = str(Path(ROUTER).resolve())

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)

    def generate(self, prompt, folder, *, edit=False, code=0):
        args = ["--prompt-edit" if edit else "--prompt-out", str(folder)]
        result = run_hidden([self.router, "--prompt", prompt, *args], capture_output=True, timeout=180)
        self.assertEqual(result.returncode, code, result.stdout + result.stderr)
        return read(folder, "pipeline_report.json")

    def check_board(self, i, folder, report):
        _, w, h, layers, nets = CASES[i-1]
        self.assertEqual(report["status"], "verified", report["warnings"])
        self.assertEqual(report["bom_summary"]["unverified"], [])
        self.assertEqual(report["erc"]["errors"], 0)
        self.assertEqual(report["erc"]["status"], "passed")
        spice = report["spice"]
        self.assertEqual((spice["engine"], spice["status"]), ("ngspice", "passed"))
        self.assertTrue(spice["checks"] and all(c["passed"] for c in spice["checks"]))
        measured = {c["metric"]: c["measured"] for c in spice["checks"]}
        if i == 1:
            self.assertAlmostEqual(measured["cutoff_hz"], 1000, delta=10)
        if i == 4:
            self.assertAlmostEqual(measured["gain"], 10, delta=.11)
        placement = read(folder, "placement_report.json")
        self.assertEqual(placement["bounds_mm"], [0, 0, w, h])
        self.assertEqual(placement["courtyard_overlaps"], 0)
        route = read(folder, "route.json")
        self.assertEqual(len(read(folder, "netlist.json")["nets"]), nets)
        self.assertEqual((route["nets_complete"], route["nets_to_route"]), (nets, nets))
        self.assertGreater(route["connections"], 0)
        self.assertEqual(route["connections_routed"], route["connections"])
        self.assertEqual(route["verifier_violations"], [])
        drc = read(folder, "drc.json")
        self.assertEqual(drc["kicad_version"], report["erc"]["version"])
        self.assertTrue(drc["kicad_version"].startswith("10."))
        self.assertEqual(drc["violations"], [])
        self.assertEqual(drc["unconnected_items"], [])
        pcb, = folder.glob("*.kicad_pcb")
        board, = prompt_to_pcb.pcb.parse_sexpr(pcb.read_text(encoding="utf-8"))
        stack = board.find("setup").find("stackup").find_all("layer")
        copper = [row.atom(1) for row in stack if row.find("type").atom(1) == "copper"]
        inner = ["In1.Cu", "In2.Cu"] if layers == 4 else []
        self.assertEqual(copper, ["F.Cu", *inner, "B.Cu"])
        self.assertTrue(board.find_all("segment"))
        if i in (2, 9):
            edges = {p["block_id"]: p["edge"] for p in placement["edge_placements"]}
            self.assertEqual(edges["usb_c_power"], "left")
            self.assertEqual(edges["screw_terminal"], "bottom" if i == 9 else "right")
            drills = [p.find("drill").num(1) for fp in board.find_all("footprint")
                      for p in fp.find_all("pad") if p.atom(2) == "np_thru_hole"]
            self.assertEqual(drills, [3.2] * 4)
        hashes = {p.name: hashlib.sha256(p.read_bytes()).hexdigest() for p in folder.glob("*.kicad_*")}
        self.assertEqual(len(hashes), 4)
        self.assertEqual(hashes, report["sha256"])

    def test_projects_and_exact_undo(self):
        for i, (prompt, *_) in enumerate(CASES, 1):
            with self.subTest(case=i):
                for run in ("a", "b"):
                    folder = self.root / run / str(2 if i == 9 else i)
                    if i == 9:
                        before = files(folder)
                    report = self.generate(prompt, folder, edit=i == 9)
                    self.check_board(i, folder, report)
                    if i == 9:
                        snapshot = folder / "history/rev-001"
                        self.assertEqual(files(snapshot), before)
                        self.assertNotEqual(read(snapshot, "pipeline_report.json")["sha256"], report["sha256"])
                    # Raw timing, KiCad report dates and SVG timestamps vary.
                    design = files(folder)
                    for name in ("route.json", "drc.json", "preview.svg"):
                        design.pop(name)
                    if run == "a":
                        original = design
                    else:
                        self.assertEqual(design.keys(), original.keys())
                        for name, data in design.items():
                            self.assertEqual(data, original[name], name)

    def test_refusals_and_unknown(self):
        for i, text in enumerate((*REFUSED, UNKNOWN)):
            with self.subTest(text=text):
                folder = self.root / str(i)
                report = self.generate(text, folder, code=2 if text in REFUSED else 1)
                self.assertFalse(list(folder.rglob("*.kicad_*")))
                if text in REFUSED:
                    self.assertEqual(report["status"], "refused")
                else:
                    self.assertEqual(report["status"], "incomplete")
                    self.assertIs(report["unverified_placeholder"]["verified"], False)

    def test_studio(self):
        with patch.dict(os.environ, KR_ROUTER=self.router), prompt_studio_ui.StudioServer(self.root, 0) as studio:
            thread = threading.Thread(target=studio.serve_forever, args=(.01,))
            thread.start()
            try:
                self.exercise_studio(studio)
            finally:
                studio.shutdown()
                thread.join()

    def exercise_studio(self, studio):
        def request(path, data=None, expected=200):
            client = HTTPConnection(*studio.server_address, timeout=10)
            try:
                if data is None:
                    client.request("GET", path)
                else:
                    client.request("POST", path, json.dumps(data), {"Content-Type": "application/json",
                                   "Origin": studio.origin, "X-CSRF-Token": token})
                response = client.getresponse()
                body = response.read()
                self.assertEqual(response.status, expected, body)
                return json.loads(body) if response.headers.get_content_type() == "application/json" else body
            finally:
                client.close()

        def submit(path, data):
            job = request(path, data, 202)
            url = "/api/job/" + job["id"]
            state = request(url)
            if state["status"] == "running":
                studio.worker.submit(lambda: None).result(timeout=180)
                state = request(url)
            self.assertEqual(state["id"], job["id"])
            return state

        token = re.search(rb'name="csrf-token" content="([^"]+)"', request("/"))[1].decode()
        self.assertEqual(request("/api/job/current"), {})
        first = submit("/api/generate", {"prompt": CASES[0][0]})
        self.assertEqual(first["status"], "verified", first["warnings"])
        self.check_board(1, Path(first["folder"]), first["result"])
        original = Path(first["board"]).read_bytes()
        preview = "/api/preview/" + first["id"] + "/board.svg"
        svg = request(preview)
        root = ElementTree.fromstring(svg)
        self.assertEqual(root.tag, SVG + "svg")
        self.assertTrue(any(line.get("stroke") in ("#ffbd63", "#65c5f5") for line in root.iter(SVG + "line")))
        rejected = submit("/api/edit", {"id": first["id"], "edit": "Make board 500 mm narrower"})
        self.assertEqual(rejected["status"], "error")
        self.assertIn("width", rejected["warnings"][0])
        self.assertEqual(request("/api/job/current"), first)
        self.assertEqual(request(preview), svg)
        edited = submit("/api/edit", {"id": first["id"], "edit": "make board 5 mm wider"})
        self.assertEqual(edited["status"], "verified", edited["warnings"])
        self.assertEqual(edited["details"]["spec"]["board"]["width_mm"], 40)
        self.assertNotEqual(Path(edited["board"]).read_bytes(), original)
        restored = request("/api/undo", {"id": edited["id"]})
        self.assertEqual(restored, first)
        self.assertEqual(Path(restored["board"]).read_bytes(), original)
        self.assertEqual(request(preview), svg)
        refused = submit("/api/generate", {"prompt": REFUSED[0]})
        self.assertEqual(refused["status"], "refused")
        self.assertFalse(refused["preview"] or refused["board"])
        self.assertFalse(list(Path(refused["folder"]).rglob("*.kicad_*")))


if __name__ == "__main__":
    unittest.main()
