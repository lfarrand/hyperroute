# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
import hashlib
import importlib.util
import json
import os
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest import mock
import xml.etree.ElementTree as ET
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SCRIPT = ROOT / "tools/easyeda_to_kicad.py"
SPEC = importlib.util.spec_from_file_location("easyeda_to_kicad", SCRIPT)
tool = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(tool)


def standard(tmp):
    folder = tmp / "src"
    folder.mkdir()
    shapes = ["TRACK~1~10~~0 0 120 0 120 80 0 80 0 0~e~0"]
    for ref, x in [("J1", 20), ("J2", 70)]:
        symbol = f"LIB~0~0~name`{ref}`value`Port#@$P~show~4~1~0~0~0"
        data = {"head": {"docType": "1"}, "shape": [symbol, "N~0~0~0~BUS_A"]}
        (folder / f"{ref}.json").write_text(json.dumps(data), encoding="utf-8")
        attr = f"designator`{ref}`package`Contact`value`Port"
        shapes.append(
            f"LIB~{x}~30~{attr}~0~~{ref}~~~0#@$PAD~RECT~{x}~30~6~4~1~BUS_A~1~0~~0~p{ref}~0~~Y~0"
        )
    shapes.append("TRACK~1~1~BUS_A~20 30 70 30~t~1")
    board = {
        "head": {"docType": "3", "x": 0, "y": 0},
        "layers": ["1~Top", "2~Bottom", "10~Outline"],
        "shape": shapes,
    }
    (folder / "pcb.json").write_text(json.dumps(board), encoding="utf-8")
    return folder


def pro(tmp):
    path = tmp / "sample.epro"
    with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED) as z:

        def rows(name, records):
            z.writestr(name, "\n".join(json.dumps(row) for row in records))

        pcb = [
            ["DOCTYPE", "PCB", "1.6"],
            ["LAYER", 1, "TOP", "Front", 1],
            ["LAYER", 2, "BOTTOM", "Back", 1],
            ["LAYER", 11, "OUTLINE", "Edge", 1],
            ["LAYER", 15, "SIGNAL", "Inner1", 1],
            ["LAYER", 16, "PLANE", "Inner2", 1],
            ["POLY", "edge", 0, "", 11, 0, [0, 0, "L", 100, 0, 100, 80, 0, 80], 0],
            ["NET", "BUS_A"],
            ["LINE", "t", 0, "BUS_A", 1, 20, 30, 70, 30, 1, 0],
        ]
        for ref, x in [("J1", 20), ("J2", 70)]:
            pcb.extend(
                [
                    ["COMPONENT", ref, 0, 1, x, 30, 0, {}, 0],
                    ["ATTR", ref + "a", 0, ref, 1, "Designator", ref],
                    ["ATTR", ref + "b", 0, ref, 1, "Footprint", "land"],
                    ["PAD_NET", ref, "1", "BUS_A"],
                ]
            )
            rows(
                f"SHEET/{ref}.esch",
                [
                    ["HEAD", {}],
                    ["COMPONENT", "c", "", 0, 0, 0, 0],
                    ["ATTR", "a", "c", "Designator", ref],
                    ["ATTR", "b", "c", "Symbol", "pin"],
                    ["ATTR", "v", "c", "Value", "Port"],
                    ["WIRE", "w", [[0, 0, 10, 0]], "style"],
                    ["ATTR", "n", "w", "NET", "BUS_A"],
                ],
            )
        rows(
            "SYMBOL/pin.esym",
            [
                ["HEAD", {}],
                ["PIN", "p", 0, 0, 0, 0, 1, 0],
                ["ATTR", "n", "p", "Pin Number", "1"],
                ["ATTR", "t", "p", "Pin Type", "passive"],
            ],
        )
        rows(
            "FOOTPRINT/land.efoo",
            [
                ["DOCTYPE", "FOOTPRINT", "1.6"],
                ["PAD", "p", 0, "", 1, "1", 0, 0, 0, None, ["RECT", 6, 4]],
            ],
        )
        rows("PCB/main.epcb", pcb)
    return path


def convert(source, dest, binary):
    return tool.main([str(source), "-o", str(dest), "--name", "test", "--converter", str(binary)])


def hashes(path):
    return {
        p.relative_to(path): hashlib.sha256(p.read_bytes()).hexdigest()
        for p in path.rglob("*")
        if p.is_file()
    }


class EasyEdaToKiCadTests(unittest.TestCase):
    _binary_tmp = None
    _binary_exe = None

    @classmethod
    def tearDownClass(cls):
        if cls._binary_tmp is not None:
            cls._binary_tmp.cleanup()
            cls._binary_tmp = None

    def get_binary(self):
        if self.__class__._binary_exe is not None:
            return self.__class__._binary_exe
        exe = os.environ.get("KR_EASYEDA_CONVERTER") or shutil.which("easyeda-convert")
        if exe:
            self.__class__._binary_exe = exe
            return exe
        build = Path(os.environ.get("KR_BUILD_DIR", ROOT / "build"))
        core = build / "libkr_core.a"
        if not core.is_file():
            self.skipTest("Set KR_EASYEDA_CONVERTER or KR_BUILD_DIR for native conversion")
        self.__class__._binary_tmp = tempfile.TemporaryDirectory()
        exe = tool.converter(
            type("Options", (), {"core": core, "converter": None}),
            Path(self.__class__._binary_tmp.name),
        )
        self.__class__._binary_exe = exe
        return exe

    def test_native_archive_detection_and_passive_urls(self):
        binary = self.get_binary()
        help_text = subprocess.check_output([binary, "--help"], text=True)
        for word in ("kr_easyeda_to_kicad", ".epro2", ".eprj3"):
            self.assertIn(word, help_text)
        fixtures = ROOT / "tests/fixtures"
        for name in ("review.epro", "review.epro2", "review.eprj3", "renamed.bin", "easyeda_std_review.json"):
            with self.subTest(name=name), tempfile.TemporaryDirectory() as td:
                root = Path(td)
                src = fixtures / ("easyeda" if name.endswith(".json") else "easyeda_pro") / name
                if name == "renamed.bin":
                    src = root / name
                    shutil.copyfile(fixtures / "easyeda_pro/review.epro2", src)
                dest = root / "converted"
                subprocess.run([binary, dest, "demo", src], check=True, capture_output=True)
                self.assertIn("(footprint ", (dest / "demo.kicad_pcb").read_text(encoding="utf8"))
                self.assertFalse((dest / "demo.kicad_sch").exists())
                report = (dest / "conversion_report.json").read_text(encoding="utf8")
                if name.endswith(".json"):
                    self.assertIn("Missing footprint geometry for U9", report)
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            src = pro(root)
            with zipfile.ZipFile(src, "a") as archive:
                archive.writestr("project.json", '{"datasheet":"https://example.invalid/data"}')
            convert(src, root / "out", binary)

    def test_live_roundtrip(self):
        if not shutil.which("kicad-cli"):
            self.skipTest("live KiCad not installed")
        binary = self.get_binary()
        for make in (standard, pro):
            with self.subTest(make=make.__name__), tempfile.TemporaryDirectory() as td:
                tmp_path = Path(td)
                source = make(tmp_path)
                dest = tmp_path / "project"
                self.assertEqual(convert(source, dest, binary), 0)
                report = json.loads((dest / "import_cleanup_report.json").read_text(encoding="utf-8"))
                conversion = json.loads((dest / "conversion_report.json").read_text(encoding="utf-8"))
                self.assertEqual(conversion["source_pins"], conversion["emitted_pins"])
                self.assertEqual(conversion["emitted_pins"], conversion["pcb_pads"])
                self.assertFalse(conversion["mismatches"])
                readback = shutil.copytree(dest, tmp_path / "readback")
                netlist = tmp_path / "readback.xml"
                subprocess.run(
                    [
                        "kicad-cli",
                        "sch",
                        "export",
                        "netlist",
                        "--format",
                        "kicadxml",
                        "-o",
                        str(netlist),
                        str(readback / "test.kicad_sch"),
                    ],
                    check=True,
                )
                pins = {
                    (node.attrib["ref"], node.attrib["pin"]): net.attrib["name"]
                    for net in ET.parse(netlist).findall("./nets/net")
                    for node in net.findall("node")
                }
                self.assertEqual(pins, {("J1", "1"): "BUS_A", ("J2", "1"): "BUS_A"})
                self.assertTrue(report["isomorphic"])
                self.assertTrue((dest / "import_cleanup_report.md").is_file())
                for key in ["erc", "drc"]:
                    self.assertIn(report["checks"][key]["status"], ("findings", "clean"))
                    self.assertFalse(
                        any(f["location"] == "schematic_parity" for f in report["checks"][key]["findings"])
                    )
                repeat = tmp_path / "repeat"
                self.assertEqual(convert(source, repeat, binary), 0)
                self.assertEqual(hashes(dest), hashes(repeat))

    def test_offline_and_skipped(self):
        # Only Linux strace understands trace=network. Still verify the
        # converter and skipped external checks on every other platform.
        trace = shutil.which("strace") if sys.platform.startswith("linux") else None
        binary = self.get_binary()
        with tempfile.TemporaryDirectory() as td:
            tmp_path = Path(td)
            log = tmp_path / "network"
            with mock.patch.dict(os.environ, {"PATH": ""}):
                for source in (standard(tmp_path), pro(tmp_path)):
                    out = tmp_path / ("out-" + source.stem)
                    command = [sys.executable, str(SCRIPT), str(source), "-o", str(out), "--converter", str(binary)]
                    if trace:
                        command = [trace, "-qq", "-f", "-e", "trace=network", "-e", "signal=none",
                                   "-o", str(log), *command]
                    subprocess.run(command, check=True)
                    if trace:
                        self.assertFalse(log.read_text(encoding="utf-8"))
                    checks = json.loads((out / "import_cleanup_report.json").read_text(encoding="utf-8"))["checks"]
                    self.assertTrue(all(c["status"] == "skipped" for c in checks.values()))

    def test_no_partial_projects(self):
        binary = self.get_binary()
        for malformed in ("zip-slip", "remote-path", "limit", "entries", "broken"):
            with self.subTest(malformed=malformed), tempfile.TemporaryDirectory() as td:
                tmp_path = Path(td)
                source = pro(tmp_path)
                with zipfile.ZipFile(source, "a", zipfile.ZIP_DEFLATED) as z:
                    if malformed == "zip-slip":
                        z.writestr("../outside", "data")
                    elif malformed == "remote-path":
                        z.writestr("https://example.invalid/board.epcb", "[]")
                    elif malformed == "limit":
                        z.writestr("big", b"x" * (8 * 1024 * 1024 + 1))
                    elif malformed == "entries":
                        for i in range(257):
                            z.writestr(str(i), "x")
                    else:
                        z.writestr("bad.esch", "[")
                with self.assertRaises(SystemExit):
                    convert(source, tmp_path / "out", binary)
                self.assertFalse((tmp_path / "out").exists())
                self.assertFalse((tmp_path / "outside").exists())

    def test_checks_distinguish_failures_from_findings(self):
        with tempfile.TemporaryDirectory() as td:
            tmp_path = Path(td)
            project = tmp_path / "demo"
            self.assertEqual(tool.run_check("missing-command", project, "erc", tmp_path)["status"], "failed")
            with mock.patch.object(tool.subprocess, "run", lambda *a, **k: subprocess.CompletedProcess(a, 1)):
                self.assertEqual(tool.run_check("cli", project, "drc", tmp_path)["status"], "failed")
            with mock.patch.object(tool.subprocess, "run", lambda *a, **k: subprocess.CompletedProcess(a, 0)):
                (tmp_path / "erc.json").write_text('{"sheets":[]}', encoding="utf-8")
                self.assertEqual(tool.run_check("cli", project, "erc", tmp_path)["status"], "failed")
                violation = {"type": "short", "severity": "error", "description": "short circuit"}
                (tmp_path / "drc.json").write_text(
                    json.dumps({"violations": [], "unconnected_items": [violation], "schematic_parity": []}),
                    encoding="utf-8",
                )
                self.assertEqual(tool.run_check("cli", project, "drc", tmp_path)["status"], "findings")

    def test_no_cli_no_clean_claim(self):
        binary = self.get_binary()
        with tempfile.TemporaryDirectory() as td:
            tmp_path = Path(td)
            with mock.patch.object(shutil, "which", lambda cmd: None):
                source = standard(tmp_path)
                target = tmp_path / "project"
                self.assertEqual(convert(source, target, binary), 0)
                text = (target / "import_cleanup_report.md").read_text(encoding="utf-8")
                self.assertNotIn("clean", text.replace("cleanup", ""))
                self.assertIn("skipped", text)
                with self.assertRaises(SystemExit):
                    convert(source, target, binary)
                with self.assertRaises(ValueError):
                    tool.converter(type("Options", (), {"core": tmp_path / "none", "converter": None}), tmp_path)


if __name__ == "__main__":
    unittest.main()
