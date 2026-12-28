#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Export a local board and its 3D scene for Blender.

Use the scene from HyperRoute or a KiCad GLB with the default origin.
Use the same board revision for both files. No model file is read.

    python tools/blender_assembly_export.py board.kicad_pcb scene.glb review.glb

To open the new file, add --open-blender. If necessary, set --blender to
the full path of a trusted Blender installation. Never select a program
from the project folder.

Add --explode-mm 8 to separate the parts. To assemble them again, use
the exploded GLB as the scene input and set --explode-mm 0.
The GLB scene extras contain the missing references. Each part has its
assembled transform in its extras. Distances in the GLB are in metres.
"""
import argparse
import json
import math
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

from kicad_noswig import parse_sexpr


def local_path(value):
    path = Path(value)
    if str(value).replace("\\", "/").startswith("//") or "://" in str(value):
        raise ValueError("Use a local file.")
    return Path(os.path.abspath(path))


def placements(text):
    board, = parse_sexpr(text)
    if board.head != "kicad_pcb":
        raise ValueError("Select a KiCad board.")
    thickness = float(board.find("general").find("thickness").atom(1))
    if not math.isfinite(thickness) or thickness <= 0:
        raise ValueError("Check the board thickness.")
    parts = {}
    hidden = {}
    for fp in board.find_all("footprint") + board.find_all("module"):
        fields = fp.find_all("property") + fp.find_all("fp_text")
        ref = next((f.atom(2) for f in fields if f.atom(1).lower() == "reference"), "")
        if not ref or ref in parts:
            raise ValueError(f"Empty or duplicate reference: {ref!r}")
        layer = fp.find("layer").atom(1)
        if layer not in ("F.Cu", "B.Cu"):
            raise ValueError(f"Check the board face for {ref}.")
        back = layer == "B.Cu"
        at = fp.find("at")
        x, y = float(at.atom(1)), float(at.atom(2))
        angle = math.radians(float(at.atom(3, "0")))
        if not all(map(math.isfinite, (x, y, angle))):
            raise ValueError(f"Check the placement of {ref}.")
        s, c = math.sin(angle / 2), math.cos(angle / 2)
        # KiCad uses Y down. glTF uses Y up. Blender maps (x, z, y) to (x, -y, z).
        # On the back, turn the part 180 degrees about its local X axis first.
        rotation = [c, 0, -s, 0] if back else [0, s, 0, c]
        parts[ref] = {
            "name": ref,
            "children": [],
            "extras": {
                "face": "Back" if back else "Front",
                "assembledTranslation": [x / 1000, 0 if back else thickness / 1000, y / 1000],
                "assembledRotation": rotation,
                "assembledScale": [1, 1, 1],
            },
        }
        # The scene worker replaces names that cannot go in the viewer.
        if (len(ref.encode()) > 128 or ref.startswith("Hidden reference ")
                or any(ord(ch) < 32 or ch in '\\/":' for ch in ref)):
            hidden[f"Hidden reference {len(hidden) + 1}"] = ref
    return parts, hidden


def set_explosion(doc, distance_mm):
    """Set the distance from the board. Zero restores the stored transforms."""
    if not math.isfinite(distance_mm) or distance_mm < 0:
        raise ValueError("Use a finite distance of zero or more.")
    doc["extras"]["explode_mm"] = distance_mm
    for index in doc["scenes"][0]["nodes"]:
        node = doc["nodes"][index]
        state = node.get("extras", {})
        if "assembledTranslation" not in state:
            continue
        node["translation"] = state["assembledTranslation"].copy()
        node["rotation"] = state["assembledRotation"].copy()
        node["scale"] = state["assembledScale"].copy()
        if distance_mm:
            sign = -1 if state["face"] == "Back" else 1
            node["translation"][1] += sign * distance_mm / 1000


def read_glb(data):
    magic, version, total, size, kind = struct.unpack_from("<4sIII4s", data)
    if (magic, version, total, kind) != (b"glTF", 2, len(data), b"JSON") or size % 4:
        raise ValueError("Invalid GLB header.")
    doc = json.loads(data[20:20 + size].decode("utf-8"))
    length, kind = struct.unpack_from("<I4s", data, 20 + size)
    binary = data[28 + size:]
    if kind != b"BIN\0" or length % 4 or length != len(binary):
        raise ValueError("Invalid GLB data chunk.")
    buffer, = doc["buffers"]
    if (doc.get("scene", 0) != 0 or doc["asset"]["version"] != "2.0"
            or not 0 <= length - buffer["byteLength"] <= 3
            or set(doc) - {"asset", "scene", "scenes", "nodes", "meshes", "materials",
                           "buffers", "bufferViews", "accessors", "extras", "name"}):
        raise ValueError("Use a static KiCad scene with one internal buffer.")
    return doc, binary


def check_content(value):
    if isinstance(value, dict):
        if value.keys() & {"uri", "extensions", "sparse", "matrix", "skin", "camera"}:
            raise ValueError("The scene contains an external link or an unsupported field.")
        for child in value.values():
            check_content(child)
    elif isinstance(value, list):
        for child in value:
            check_content(child)


def element(items, index):
    if type(index) is not int or not 0 <= index < len(items):
        raise ValueError("Invalid GLB index.")
    return items[index]


def check_meshes(doc, binary):
    """Check the buffer ranges. Restore the limits that the viewer removes."""
    checked = set()
    for mesh in doc["meshes"]:
        if not mesh["primitives"]:
            raise ValueError("Empty mesh.")
        for primitive in mesh["primitives"]:
            if "material" in primitive:
                element(doc["materials"], primitive["material"])
            positions = primitive["attributes"]["POSITION"]
            for index in [*primitive["attributes"].values(), primitive["indices"]]:
                acc = element(doc["accessors"], index)
                if index in checked:
                    continue
                checked.add(index)
                view = element(doc["bufferViews"], acc["bufferView"])
                base, size = view.get("byteOffset", 0), view["byteLength"]
                width = {5121: 1, 5123: 2, 5125: 4, 5126: 4}[acc["componentType"]]
                width *= {"SCALAR": 1, "VEC3": 3}[acc["type"]]
                offset, count = acc.get("byteOffset", 0), acc["count"]
                stride = view.get("byteStride", width)
                if (view["buffer"] != 0 or base < 0 or base + size > doc["buffers"][0]["byteLength"]
                        or offset < 0 or count < 1 or stride < width
                        or offset + (count - 1) * stride + width > size):
                    raise ValueError("Invalid GLB buffer range.")
                if index == positions and ("min" not in acc or "max" not in acc):
                    if acc["componentType"] != 5126 or acc["type"] != "VEC3":
                        raise ValueError("Invalid position format.")
                    low, high = [math.inf] * 3, [-math.inf] * 3
                    for i in range(count):
                        xyz = struct.unpack_from("<3f", binary, base + offset + i * stride)
                        for axis, value in enumerate(xyz):
                            low[axis] = min(low[axis], value)
                            high[axis] = max(high[axis], value)
                    acc.update(min=low, max=high)


def relative_model(node, part):
    """Move the model under the footprint. Keep its world transform and scale."""
    origin = part["extras"]["assembledTranslation"]
    x, y, z = (a - b for a, b in zip(node.get("translation", [0, 0, 0]), origin, strict=True))
    # Apply the inverse unit quaternion to the displacement and the model.
    i, j, k, w = part["extras"]["assembledRotation"]
    i, j, k = -i, -j, -k
    u, v, t = 2 * (j*z - k*y), 2 * (k*x - i*z), 2 * (i*y - j*x)
    node["translation"] = [x + w*u + j*t - k*v, y + w*v + k*u - i*t, z + w*t + i*v - j*u]
    a, b, c, d = node.get("rotation", [0, 0, 0, 1])
    node["rotation"] = [w*a + i*d + j*c - k*b, w*b - i*c + j*d + k*a,
                        w*c + i*b - j*a + k*d, w*d - i*a - j*b - k*c]
    node.pop("name")


def check_tree(nodes, roots, meshes):
    seen = set()
    pending = roots.copy()
    while pending:
        index = pending.pop()
        node = element(nodes, index)
        if index in seen:
            raise ValueError("A scene node has more than one parent or a cycle.")
        seen.add(index)
        if "mesh" in node:
            element(meshes, node["mesh"])
        pending.extend(node.get("children", []))
    if len(seen) != len(nodes):
        raise ValueError("The scene has unused nodes.")


def assemble(board_text, data, distance_mm=0):
    parts, hidden = placements(board_text)
    doc, binary = read_glb(data)
    check_content(doc)
    check_meshes(doc, binary)
    nodes = doc["nodes"]
    scene, = doc["scenes"]
    if doc["asset"].get("generator") == "HyperRoute assembly":
        check_tree(nodes, scene["nodes"], doc["meshes"])
        board_index, *instances = scene["nodes"]
        if (nodes[board_index]["name"] != "Bare board"
                or [nodes[i]["name"] for i in instances] != list(parts)
                or any(nodes[i]["extras"] != part["extras"]
                       for i, part in zip(instances, parts.values()))):
            raise ValueError("The assembly does not match the board.")
        set_explosion(doc, distance_mm)
        return doc, binary

    # KiCad groups the models and the board layers under one empty node.
    roots = scene["nodes"]
    board_index = len(nodes)
    if len(roots) == 1 and set(element(nodes, roots[0])) <= {"name", "children"}:
        board_index, = roots
        roots = nodes[board_index]["children"]
    board = {"name": "Bare board", "children": []}
    missing = {hidden.get(ref, ref) for ref in doc.get("extras", {}).get("missing", [])}
    for index in roots:
        node = element(nodes, index)
        name = node.get("name")
        ref = hidden.get(name, name)
        if ref in parts:
            relative_model(node, parts[ref])
            parts[ref]["children"].append(index)
        else:
            mesh = element(doc["meshes"], node["mesh"])
            if mesh.get("name", "").split("_")[-1] not in {
                    "PCB", "copper", "via", "pad", "soldermask", "silkscreen"}:
                raise ValueError("The scene does not match the board.")
            board["children"].append(index)
    if not any(doc["meshes"][nodes[i]["mesh"]]["name"].split("_")[-1] == "PCB"
               for i in board["children"]):
        raise ValueError("The scene has no board.")
    for ref, part in parts.items():
        if not part["children"]:
            del part["children"]
            missing.add(ref)
    if board_index == len(nodes):
        nodes.append(board)
    else:
        nodes[board_index] = board
    start = len(nodes)
    nodes.extend(parts.values())
    scene["nodes"] = [board_index, *range(start, len(nodes))]
    check_tree(nodes, scene["nodes"], doc["meshes"])
    doc["asset"]["generator"] = "HyperRoute assembly"
    doc["extras"] = {"missing": sorted(missing)}
    set_explosion(doc, distance_mm)
    return doc, binary


def encode_glb(doc, binary):
    header = json.dumps(doc, allow_nan=False, separators=(",", ":")).encode()
    header += b" " * (-len(header) % 4)
    return (struct.pack("<4sIII4s", b"glTF", 2, 28 + len(header) + len(binary), len(header), b"JSON")
            + header + struct.pack("<I4s", len(binary), b"BIN\0") + binary)


# Blender cannot open a GLB as a .blend file. Pass only this fixed import
# command to Python. The file name is a separate argument after the separator.
IMPORT_SCENE = ("import bpy, sys\n"
                "bpy.ops.wm.read_factory_settings(use_empty=True)\n"
                "bpy.ops.import_scene.gltf(filepath=sys.argv[-1])")


def open_blender(output, executable, *, requested=False, inputs=()):
    if not requested:
        return
    if executable is None:
        if sys.platform == "win32":
            installs = Path(os.environ["ProgramFiles"]) / "Blender Foundation"
            executable = next(iter(sorted(installs.glob("Blender */blender.exe"), reverse=True)), None)
        elif sys.platform == "darwin":
            executable = "/Applications/Blender.app/Contents/MacOS/Blender"
        else:
            executable = "/usr/bin/blender"
    if not executable or not Path(executable).is_absolute():
        raise ValueError("Set --blender to the full path of the local Blender program.")
    program = local_path(executable)
    if program.name.lower() not in ("blender", "blender.exe") or not program.is_file():
        raise ValueError("Select the local Blender program.")
    # Check both the selected file and the target of any installation link.
    # A project can ship a file named blender.exe beside its board.
    target = local_path(program.resolve(strict=True))
    for path in (*inputs, output):
        folders = (path.parent, path.resolve().parent)
        if any(candidate.is_relative_to(folder) for folder in folders for candidate in (program, target)):
            raise ValueError("Select a Blender installation outside the project folder.")
    env = {k: v for k, v in os.environ.items() if not k.upper().startswith(("BLENDER_", "PYTHON"))}
    subprocess.Popen([str(program), "--factory-startup", "--disable-autoexec", "--offline-mode",
                      "--python-exit-code", "1", "--python-expr", IMPORT_SCENE, "--", str(output)],
                     cwd=program.parent, env=env, shell=False)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("board")
    parser.add_argument("scene")
    parser.add_argument("output")
    parser.add_argument("--explode-mm", type=float, default=0.0)
    parser.add_argument("--open-blender", action="store_true")
    parser.add_argument("--blender", help="Full path to Blender. Use with --open-blender.")
    args = parser.parse_args(argv)
    try:
        board, scene, output = map(local_path, (args.board, args.scene, args.output))
        if (output.suffix.lower() != ".glb" or output in (board, scene)
                or output.parent.resolve() / output.name in (board.resolve(), scene.resolve())):
            raise ValueError("Select a separate GLB output file.")
        doc, binary = assemble(board.read_text(encoding="utf-8-sig"), scene.read_bytes(), args.explode_mm)
        data = encode_glb(doc, binary)
        # Replace the directory entry. Never write through a link to the board.
        with tempfile.TemporaryDirectory(dir=output.parent) as directory:
            staged = Path(directory) / "assembly.glb"
            staged.write_bytes(data)
            os.replace(staged, output)
        print(f"Saved {output}")
        print("Missing models:", json.dumps(doc["extras"]["missing"]))
        open_blender(output, args.blender, requested=args.open_blender, inputs=(board, scene))
    except (OSError, ValueError, AttributeError, TypeError, KeyError, struct.error) as error:
        print(f"Assembly export: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
