# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
import hashlib
import importlib.util
import json
import os
import shutil
import subprocess
import sys
import xml.etree.ElementTree as ET
import zipfile
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
SCRIPT = ROOT / "tools/easyeda_to_kicad.py"
SPEC = importlib.util.spec_from_file_location("easyeda_to_kicad", SCRIPT)
tool = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(tool)


@pytest.fixture(scope="session")
def binary(tmp_path_factory):
    exe = os.environ.get("KR_EASYEDA_CONVERTER") or shutil.which("easyeda-convert")
    if exe:
        return exe
    build = Path(os.environ.get("KR_BUILD_DIR", ROOT / "build"))
    core = build / "libkr_core.a"
    if not core.is_file():
        pytest.skip("Set KR_EASYEDA_CONVERTER or KR_BUILD_DIR for native conversion")
    temp = tmp_path_factory.mktemp("converter")
    return tool.converter(type("Options", (), {"core": core, "converter": None}), temp)


def standard(tmp):
    folder = tmp / "src"
    folder.mkdir()
    shapes = ["TRACK~1~10~~0 0 120 0 120 80 0 80 0 0~e~0"]
    for ref, x in [("J1", 20), ("J2", 70)]:
        symbol = f"LIB~0~0~name`{ref}`value`Port#@$P~show~4~1~0~0~0"
        data = {"head": {"docType": "1"}, "shape": [symbol, "N~0~0~0~BUS_A"]}
        (folder / f"{ref}.json").write_text(json.dumps(data))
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
    (folder / "pcb.json").write_text(json.dumps(board))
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


@pytest.mark.parametrize("make", [standard, pro])
def test_live_roundtrip(tmp_path, binary, make):
    if not shutil.which("kicad-cli"):
        pytest.skip("live KiCad not installed")
    source = make(tmp_path)
    dest = tmp_path / "project"
    assert convert(source, dest, binary) == 0
    report = json.loads((dest / "import_cleanup_report.json").read_text())
    conversion = json.loads((dest / "conversion_report.json").read_text())
    assert conversion["source_pins"] == conversion["emitted_pins"] == conversion["pcb_pads"]
    assert not conversion["mismatches"]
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
            netlist,
            readback / "test.kicad_sch",
        ],
        check=True,
    )
    pins = {
        (node.attrib["ref"], node.attrib["pin"]): net.attrib["name"]
        for net in ET.parse(netlist).findall("./nets/net")
        for node in net.findall("node")
    }
    assert pins == {("J1", "1"): "BUS_A", ("J2", "1"): "BUS_A"}
    assert report["isomorphic"]
    assert (dest / "import_cleanup_report.md").is_file()
    for key in ["erc", "drc"]:
        assert report["checks"][key]["status"] in ("findings", "clean")
        assert not any(f["location"] == "schematic_parity" for f in report["checks"][key]["findings"])
    repeat = tmp_path / "repeat"
    assert convert(source, repeat, binary) == 0
    assert hashes(dest) == hashes(repeat)


def test_offline_and_skipped(tmp_path, monkeypatch, binary):
    trace = shutil.which("strace")
    if not trace:
        pytest.skip("strace unavailable")
    log = tmp_path / "network"
    monkeypatch.setenv("PATH", "")
    for source in (standard(tmp_path), pro(tmp_path)):
        out = tmp_path / ("out-" + source.stem)
        subprocess.run(
            [
                trace,
                "-qq",
                "-f",
                "-e",
                "trace=network",
                "-e",
                "signal=none",
                "-o",
                log,
                sys.executable,
                SCRIPT,
                source,
                "-o",
                out,
                "--converter",
                binary,
            ],
            check=True,
        )
        assert not log.read_text()
        checks = json.loads((out / "import_cleanup_report.json").read_text())["checks"]
        assert all(c["status"] == "skipped" for c in checks.values())


@pytest.mark.parametrize("malformed", ["zip-slip", "url", "limit", "entries", "broken"])
def test_no_partial_projects(tmp_path, binary, malformed):
    source = pro(tmp_path)
    with zipfile.ZipFile(source, "a", zipfile.ZIP_DEFLATED) as z:
        if malformed == "zip-slip":
            z.writestr("../outside", "data")
        elif malformed == "url":
            z.writestr("project.json", '{"remote":"https://example.invalid"}')
        elif malformed == "limit":
            z.writestr("big", b"x" * (8 * 1024 * 1024 + 1))
        elif malformed == "entries":
            for i in range(257):
                z.writestr(str(i), "x")
        else:
            z.writestr("bad.esch", "[")
    with pytest.raises(SystemExit):
        convert(source, tmp_path / "out", binary)
    assert not (tmp_path / "out").exists()
    assert not (tmp_path / "outside").exists()


def test_checks_distinguish_failures_from_findings(tmp_path, monkeypatch):
    project = tmp_path / "demo"
    assert tool.run_check("missing-command", project, "erc", tmp_path)["status"] == "failed"
    monkeypatch.setattr(tool.subprocess, "run", lambda *a, **k: subprocess.CompletedProcess(a, 1))
    assert tool.run_check("cli", project, "drc", tmp_path)["status"] == "failed"
    monkeypatch.setattr(tool.subprocess, "run", lambda *a, **k: subprocess.CompletedProcess(a, 0))
    (tmp_path / "erc.json").write_text('{"sheets":[]}')
    assert tool.run_check("cli", project, "erc", tmp_path)["status"] == "failed"
    violation = {"type": "short", "severity": "error", "description": "short circuit"}
    (tmp_path / "drc.json").write_text(
        json.dumps({"violations": [], "unconnected_items": [violation], "schematic_parity": []})
    )
    assert tool.run_check("cli", project, "drc", tmp_path)["status"] == "findings"


def test_no_cli_no_clean_claim(tmp_path, monkeypatch, binary):
    monkeypatch.setattr(shutil, "which", lambda cmd: None)
    source = standard(tmp_path)
    target = tmp_path / "project"
    assert convert(source, target, binary) == 0
    text = (target / "import_cleanup_report.md").read_text()
    assert "clean" not in text.replace("cleanup", "")
    assert "skipped" in text
    with pytest.raises(SystemExit):
        convert(source, target, binary)
    with pytest.raises(ValueError):
        tool.converter(type("Options", (), {"core": tmp_path / "none", "converter": None}), tmp_path)


if __name__ == "__main__":
    raise SystemExit(pytest.main([__file__]))
