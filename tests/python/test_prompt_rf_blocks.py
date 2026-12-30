# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Item 722. RF prompt, emitted copper, safety and native handoff regressions."""
import contextlib
import hashlib
import io
import json
import math
from pathlib import Path
import shutil
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import prompt_rf_blocks as rf
from kicad_roundtrip import run_hidden, sexpr_parse


CASES = (
    ("2.4 GHz BLE/Wi-Fi PCB-MIFA sensor node", rf.PCB, "MIFA"),
    ("915 MHz ISM meander", rf.PCB, "ISM"),
    ("4-layer 868 MHz PCB antenna", rf.PCB, "ISM"),
    ("chip-antenna wireless breakout", rf.CHIP, "2450AT43F0100"),
    ("4-layer 1575.42 MHz GNSS ceramic antenna", rf.CHIP, "1575AT43A0040"),
    ("edge-SMA external-antenna board", rf.COAX, "132289"),
    ("U.FL coaxial launch", rf.COAX, "U.FL-R-SMT-1"),
    ("4-layer IPEX MHF4", rf.COAX, "20449"),
    ("13.56 MHz ISO 14443 NFC tag", rf.NFC, "ISO14443"),
    ("4-layer series NFC", rf.NFC, "ISO14443"),
)
KICAD = shutil.which("kicad-cli")
ROUTER = shutil.which("hyperroute") or shutil.which("hyperroute", path=str(ROOT / "build"))


def children(node, tag):
    return [c for c in node if isinstance(c, list) and c[0] == tag]


def field(node, tag):
    return children(node, tag)[0][1]


def load(path):
    return json.loads(path.read_bytes())


def digest(data):
    return hashlib.sha256(data).hexdigest()


def block(prompt, **options):
    return rf.compile_rf_blocks(prompt, **options)["blocks"][0]


class Wireless(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)

    def build(self, prompt, name="test", **options):
        out = self.root / name
        result = rf.build_rf_project(prompt, out, **options)
        self.assertEqual(load(out / "rf_blocks.json"), result)
        return out / result["blocks"][0]["id"]

    def review(self, report):
        self.assertEqual(report["rf_verification_status"],
                         "UNVERIFIED_ANALYTICAL_REQUIRES_EM_AND_VNA_TUNING")
        self.assertEqual(report["regulatory_notice"],
                         "Intentional radiator requires FCC/ETSI/ISED accredited lab certification")
        self.assertTrue(report["review_required"])
        self.assertFalse(report["verified"])
        self.assertEqual(report["status"], "review_required")

    def test_recognition_provenance_and_safety(self):
        with patch("socket.socket", side_effect=AssertionError("network access")):
            for prompt, kind, key in CASES:
                with self.subTest(prompt=prompt):
                    spec = rf.compile_rf_blocks(prompt)
                    self.review(spec)
                    self.assertEqual(spec["safety"]["status"], "review_required")
                    item, = spec["blocks"]
                    self.review(item)
                    self.assertEqual((item["kind"], item["catalog"]["part_id"]), (kind, key))
                    part = item["catalog"]
                    expected = part.pop("sha256")
                    blob = (json.dumps(part, sort_keys=True, indent=2) + "\n").encode()
                    self.assertEqual(expected, digest(blob))
                    if part["pads"]:
                        self.assertRegex(part["source_sha256"], "^[0-9a-f]{64}$")
                        self.assertEqual(block(key)["catalog"]["sha256"], expected)
                    self.assertEqual(block(prompt)["catalog"]["sha256"], expected)

    def test_regional_variants_and_explicit_kinds(self):
        for kind in (rf.PCB, rf.CHIP, rf.COAX, rf.NFC):
            self.assertEqual(block(kind)["kind"], kind)
        spec = rf.compile_rf_blocks("915/868 MHz ISM meander")
        self.assertEqual([b["params"]["frequency_mhz"] for b in spec["blocks"]], [915, 868])
        self.assertEqual(block("GNSS SMA connector")["kind"], rf.COAX)
        self.assertEqual(block("915 ISM meander")["params"]["frequency_mhz"], 915)

    def test_refusal_and_unverified_parts_have_no_copper(self):
        briefs = ["a 5 GHz PCB antenna", "mystery RF module", "chip antenna ZZ-876", "chip antenna 915 MHz",
                  "433/915 MHz PCB antenna", "433-MHz PCB antenna", "SMA 28GHz", "GNSS 2.4GHz",
                  "UWB monopole", "unverified NFC module",
                  "GPS L2",
                  "2450AT43F0100 with GPS", "SMA or U.FL", "2.4 GHz and 5 GHz chip antenna"]
        for i, prompt in enumerate(briefs):
            result = rf.build_rf_project(prompt, self.root / str(i))
            item, = result["blocks"]
            self.review(item)
            self.assertEqual(item["kind"], "unverified_rf_placeholder", prompt)
            self.assertNotIn("catalog", item)
        result = rf.build_rf_project("230 V mains and BLE PCB antenna", self.root / "refusal")
        self.assertEqual(result["status"], "refused")
        self.assertEqual(result["blocks"], [])
        self.assertFalse(list(self.root.rglob("*.kicad_pcb")))

    def test_counterpoise_and_geometry_guards(self):
        self.assertEqual(block("20x60 mm GNSS chip antenna")["params"]["counterpoise_mm"], 49.9)
        self.assertEqual(block("chip", counterpoise_mm=40)["params"]["counterpoise_mm"], 40)
        for options in (dict(counterpoise_mm=39.99), dict(height_mm=.05), dict(height_mm=1, layers=4),
                        dict(height_mm=.1, er=5), dict(er=math.inf), dict(er=math.nan), dict(layers=3)):
            with self.assertRaises(ValueError):
                block("chip antenna", **options)
        for brief in ("10x60 mm chip antenna", "20x30 mm chip antenna",
                      "chip antenna counterpoise 15 mm", "20x40 mm chip antenna counterpoise 45 mm"):
            with self.assertRaises(ValueError):
                block(brief)

    def test_scaled_arm_and_feed(self):
        low, high, thick = [block("BLE MIFA", er=er, height_mm=h)["params"]
                            for er, h in ((3.5, .2), (4.5, .2), (4.5, .8))]
        parsed = block("MIFA Er=3.5 substrate height 0.2 mm")["params"]
        self.assertEqual(parsed, low)
        self.assertEqual(len(rf.compile_rf_blocks("BLE and Wi-Fi PCB antenna")["blocks"]), 1)
        self.assertGreater(low["arm_mm"], high["arm_mm"])
        self.assertGreater(thick["arm_mm"], high["arm_mm"])
        self.assertGreater(thick["feedline"]["width_mm"], high["feedline"]["width_mm"])
        self.assertGreater(low["feedline"]["width_mm"], high["feedline"]["width_mm"])
        self.assertAlmostEqual(low["arm_mm"] * math.sqrt(low["effective_er"]), 299792.458 / 9600, places=4)
        l868, l915 = (block(f"{band} MHz ISM meander")["params"]["arm_mm"] for band in (868, 915))
        self.assertAlmostEqual(l868/l915, 915/868, places=6)
        folder = self.build("4-layer MIFA", er=3.7, height_mm=.15)
        pcb = (folder / "rf.kicad_pcb").read_text()
        self.assertIn('(layer "dielectric 1" (type "prepreg") (thickness 0.15)', pcb)
        self.assertIn('(layer "dielectric 2" (type "core") (thickness 1.14)', pcb)
        self.assertEqual(pcb.count("(epsilon_r 3.7)"), 3)

    def test_deterministic_independent_projects_and_cli(self):
        prompt = "SMA, U.FL and IPEX"
        with contextlib.redirect_stdout(io.StringIO()) as output:
            self.assertEqual(rf.main(["--prompt", prompt, "--out-dir", str(self.root / "a")]), 0)
        result = json.loads(output.getvalue())
        self.assertEqual(len({b["id"] for b in result["blocks"]}), 3)
        self.build(prompt, "b")
        for path in (self.root / "a").rglob("*"):
            if path.is_file():
                data = path.read_bytes()
                self.assertNotIn(b"\r", data)
                self.assertEqual(data, (self.root / "b" / path.relative_to(self.root / "a")).read_bytes())
        with self.assertRaises(FileExistsError):
            self.build("NFC", "b")
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(rf.main(["--prompt", "unknown RF module", "--out-dir", str(self.root / "c")]), 1)

    def test_matching_and_lands(self):
        for i, (prompt, kind, key) in enumerate(CASES[:5]):
            folder = self.build(prompt, str(i))
            bom = {c["ref"]: c for c in load(folder / "bom.json")["items"]}
            self.assertEqual(bom["L_m1"]["connections"], {"1": "ANT", "2": "RF"})
            for ref, net in (("C_m1", "RF"), ("C_m2", "ANT")):
                self.assertEqual(bom[ref]["connections"], {"1": net, "2": "GND"})
            pcb = (folder / "rf.kicad_pcb").read_text()
            if kind == rf.CHIP:
                self.assertIsNone(bom["AE1"]["connections"]["2"])
                self.assertIn("unconnected-(AE1-NC-Pad2)", pcb)
                part = block(prompt)["catalog"]
                self.assertEqual(part["pinout"], {"1": "FEED", "2": "NC"})
                self.assertEqual(part["pads"][1]["y_mm"], -7 if key.startswith("1575") else -5.9)
            else:
                self.assertIn('(net_tie_pad_groups "1,2")', pcb)
                self.assertEqual(bom["AE1"]["connections"]["2"], "GND")
                self.assertGreaterEqual(pcb.count("(gr_poly"), 8)

    def test_spiral_and_tank(self):
        for i, style in enumerate(("series", "parallel")):
            prompt = style + " NFC"
            folder = self.build(prompt, str(i))
            params = block(prompt)["params"]
            self.assertEqual(params["resonance"], style)
            self.assertAlmostEqual(1 / (2*math.pi*math.sqrt(params["inductance_uh"]*params["tuning_pf"]*1e-18))
                                   / 1e6, 13.56, places=3)
            parts = {c["role"]: c for c in load(folder / "bom.json")["items"]}
            self.assertEqual(parts["C_tune"]["connections"]["2"], "TANK" if i == 0 else "GND")
            self.assertEqual(parts["R_damp"]["connections"]["2"], "RF")
            pcb = (folder / "rf.kicad_pcb").read_text()
            self.assertEqual(pcb.count("(gr_poly"), 4 * params["turns"])
            self.assertRegex(pcb, r'\(segment [^\n]+\(layer "B.Cu"\)')

    def test_copper_and_handoffs(self):
        for i, (prompt, kind, _) in enumerate(CASES):
            folder = self.build(prompt, str(i))
            data = (folder / "rf.kicad_pcb").read_bytes()
            board, = sexpr_parse(data.decode())
            report = load(folder / "report.json")
            audit = load(folder / "antenna_feed_audit.json")
            em = report["em_cutout"]
            for doc in (report, audit, em, load(folder / "bom.json")):
                self.review(doc)
            for doc in (report, audit, em):
                self.assertEqual(doc["board_sha256"], digest(data))
            self.assertEqual(em["schema"], "kr.em3d.cutout")
            self.assertEqual(em["version"], 1)
            self.assertEqual(em["request_sha256"], digest((folder / "em_request.json").read_bytes()))
            self.assertEqual(em["request"], load(folder / "em_request.json"))
            port, = em["request"]["ports"]
            self.assertEqual(port["return"]["net"], "GND")
            self.assertEqual(port["signal"]["pad"], {"ref": "J1", "number": "1"})
            request = audit["request"]
            self.assertEqual(request["ground_nets"], ["GND"])
            self.assertEqual(request["rule"]["units"], "mm")
            self.assertTrue(any(layer["required_ground"] for layer in request["rule"]["layers"]))
            self.assertTrue(any(layer["forbidden_copper"] for layer in request["rule"]["layers"]))
            self.assertEqual(request["antenna"]["ref"], "AE1")
            if kind in (rf.PCB, rf.CHIP):
                self.assertEqual(request["matching"], [{"ref": "L_m1", "in": "1", "out": "2"}])
            layers = block(prompt)["params"]["substrate"]["layers"]
            zones = children(board, "zone")
            areas = [z for z in zones if children(z, "keepout")]
            if kind == rf.COAX:
                self.assertEqual(field(areas[0], "name"), "antipad")
                self.assertEqual(field(areas[0], "layer"), layers[1])
                self.assertGreaterEqual(len(children(board, "via")), 18)
                self.assertIn("(gr_poly", data.decode())
            else:
                self.assertEqual([field(z, "layer") for z in areas], layers)
            for area in areas:
                rule, = children(area, "keepout")
                for item in ("copperpour", "tracks", "vias"):
                    self.assertEqual(field(rule, item), "not_allowed")
            if kind != rf.NFC:
                feed = block(prompt)["params"]["feedline"]
                self.assertEqual(feed["target_ohm"], 50)
                self.assertIn(feed["width_mm"], [float(field(t, "width")) for t in children(board, "segment")])
                rails = [z for z in zones if children(z, "filled_polygon") and field(z, "layer") == "F.Cu"]
                self.assertEqual(len(rails), 2)
                limits = [float(children(children(children(z, "polygon")[0], "pts")[0], "xy")[j][1])
                          for z, j in zip(rails, (1, 0))]
                self.assertAlmostEqual(limits[1]-limits[0], feed["width_mm"] + 2*feed["gap_mm"], places=5)

    @unittest.skipUnless(KICAD, "KiCad CLI unavailable")
    def test_live_erc_drc_refill_and_parity(self):
        for i, (prompt, kind, _) in enumerate(CASES):
            with self.subTest(prompt=prompt):
                folder = self.build(prompt, str(i))
                for args in (["sch", "erc", "rf.kicad_sch"],
                             ["pcb", "drc", "--refill-zones", "--save-board", "--schematic-parity", "rf.kicad_pcb"]):
                    run = run_hidden([KICAD, *args[:2], "--exit-code-violations", "--format", "json",
                                      "-o", "check.json", *args[2:]], cwd=folder, capture_output=True, timeout=90)
                    report = load(folder / "check.json")
                    self.assertEqual(run.returncode, 0, (run.stderr, report))
                    if args[0] == "pcb":
                        for key in ("violations", "unconnected_items", "schematic_parity"):
                            self.assertEqual(report[key], [])
                board, = sexpr_parse((folder / "rf.kicad_pcb").read_text())
                fills = [p for z in children(board, "zone") for p in children(z, "filled_polygon")]
                self.assertTrue(fills)
                if kind != rf.COAX:
                    for fill in fills:
                        ys = [float(pt[2]) for pt in children(children(fill, "pts")[0], "xy")]
                        self.assertGreaterEqual(min(ys), block(prompt)["params"]["clearance_mm"])

    @unittest.skipUnless(ROUTER, "Native cutout exporter unavailable")
    def test_live_cutout_contract(self):
        for i, (prompt, _, _) in enumerate(CASES):
            folder = self.build(prompt, str(i))
            run_hidden([ROUTER, "--pcb-in", "rf.kicad_pcb", "--em-cutout", "em_request.json",
                        "--report", "cutout.json"], cwd=folder, timeout=60, check=True)
            package = load(folder / "cutout.json")
            self.assertEqual((package["schema"], package["schema_version"]), ("kr.em3d.cutout", 1))
            self.assertEqual(package["board_sha256"], load(folder / "report.json")["board_sha256"])
            self.assertTrue(package["included"])
            self.assertFalse(package["excluded"])


if __name__ == "__main__":
    unittest.main()
