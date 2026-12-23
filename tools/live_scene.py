# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Prepare a KiCad 10 board scene for the local viewer."""

import json
from pathlib import Path
import re
import struct
import tempfile

from kicad_roundtrip import run_hidden
from native_roundtrip_check import parse_kicad_sexpr


def prepare_board(text, project):
    """Change only model filenames. Keep all other board data intact."""
    board = parse_kicad_sexpr(text)
    if board.head() != "kicad_pcb":
        raise ValueError("Expected a KiCad board.")
    edits = []
    references = set()
    for part in board.find_all("footprint"):
        dnp = part.find("dnp")
        if dnp and dnp.atom_at(1) == "yes":
            continue
        for field in part.find_all("property"):
            if field.atom_at(1) == "Reference":
                references.add(field.atom_at(2))
        for model in part.find_all("model"):
            name = model.atom_at(1)
            if not name:
                continue
            path = re.sub(r"^\${(?:KISYS3DMOD|KICAD[0-9]+_3DMODEL_DIR)}/",
                          "${KICAD10_3DMODEL_DIR}/", name)
            if path.startswith("${KICAD10_3DMODEL_DIR}/"):
                path = re.sub(r"\.wrl$", ".step", path, flags=re.IGNORECASE)
            elif path.startswith("${KIPRJMOD}/"):
                path = project.as_posix() + path[len("${KIPRJMOD}"):]
            elif "$" not in path and not Path(path).is_absolute():
                path = (project / path).as_posix()
            if path != name:
                token = model.items[1]
                edits.append((token.byte_start, token.byte_end, json.dumps(path, ensure_ascii=False)))
    pieces = []
    start = 0
    for a, b, path in edits:
        pieces.extend((text[start:a], path))
        start = b
    pieces.append(text[start:])
    mask = None
    setup = board.find("setup")
    stack = setup and setup.find("stackup")
    if stack:
        for layer in stack.find_all("layer"):
            if layer.atom_at(1) == "F.Mask" and layer.find("color"):
                mask = layer.find("color").atom_at(1)
    return "".join(pieces), references, mask


def scene_data(data, references, mask):
    """Remove model and project names. Keep only references and the layer type."""
    if len(data) < 28:
        raise ValueError("Incomplete GLB header.")
    magic, version, length, size, kind = struct.unpack_from("<4sIII4s", data)
    if (magic, version, length, kind) != (b"glTF", 2, len(data), b"JSON"):
        raise ValueError("Invalid GLB header.")
    doc = json.loads(data[20:20 + size])
    payload = data[20 + size:]
    if len(payload) < 8 or struct.unpack_from("<I4s", payload) != (len(payload) - 8, b"BIN\0"):
        raise ValueError("Invalid GLB data.")
    present = set()
    for node in doc["nodes"]:
        name = node.pop("name", "")
        if name in references and "children" in node:
            node["name"] = name
            present.add(name)
    layers = {"PCB", "copper", "via", "pad", "soldermask", "silkscreen"}
    for mesh in doc["meshes"]:
        suffix = mesh.get("name", "").split("_")[-1]
        mesh["name"] = suffix if suffix in layers else "part"
    doc["asset"] = {"version": "2.0"}
    doc["extras"] = {"mask": mask, "missing": sorted(references - present)}
    header = json.dumps(doc, separators=(",", ":")).encode()
    header += b" " * (-len(header) % 4)
    total = 20 + len(header) + len(payload)
    return struct.pack("<4sIII4s", magic, version, total, len(header), kind) + header + payload


def export_scene(board, cli="kicad-cli"):
    """Return the scene and the export report. KiCad can return 2 for missing models."""
    board = Path(board).resolve()
    text, references, mask = prepare_board(board.read_text(encoding="utf-8"), board.parent)
    with tempfile.TemporaryDirectory(prefix="hyperroute-scene-") as folder:
        source = Path(folder) / "board.kicad_pcb"
        source.write_text(text, encoding="utf-8")
        output = source.with_suffix(".glb")
        result = run_hidden(
            [cli, "pcb", "export", "glb", "--no-dnp", "--subst-models", "--cut-vias-in-body",
             "--include-tracks", "--include-pads", "--include-zones", "--include-silkscreen",
             "--include-soldermask", "-o", str(output), str(source)],
            cwd=folder, capture_output=True, text=True,
            encoding="utf-8", errors="replace", timeout=300,
        )
        if result.returncode and not (result.returncode == 2 and output.is_file()
                                      and "No model for filename" in result.stdout + result.stderr):
            result.check_returncode()
        return scene_data(output.read_bytes(), references, mask), result
