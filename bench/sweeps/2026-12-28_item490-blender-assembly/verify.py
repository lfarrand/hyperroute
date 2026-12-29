#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Measure saved GLB files independently, with optional real Blender imports."""
import argparse
import json
import math
from pathlib import Path
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
DISTANCE = 7.5


def check(condition, message):
    if not condition:
        raise ValueError(message)


def blender_check(folder):
    import bpy

    check(not bpy.app.online_access, "Blender must be offline")
    positions = json.loads((folder / "positions.json").read_text())
    peak = travel = 0.0
    matrices = {}
    for stage in ("assembled", "exploded", "restored"):
        bpy.ops.wm.read_factory_settings(use_empty=True)
        status = bpy.ops.import_scene.gltf(filepath=str(folder / (stage + ".glb")))
        check(status == {"FINISHED"}, stage)
        bpy.context.view_layer.update()
        objects = bpy.context.scene.objects
        check({o.name for o in objects if not o.parent} == {"Bare board", *positions}, stage)
        if stage == "assembled":
            matrices = {o.name: o.matrix_world.copy() for o in objects}
            if set(positions) == {"R1", "R2", "U1"}:
                check(not objects["U1"].children, "Missing part")
                for ref in ("R1", "R2"):
                    model, = [o for o in objects[ref].children_recursive if o.type == "MESH"]
                    check([m.name for m in model.data.materials] == ["Metal", "Ceramic"], ref)
        check(set(matrices) == set(objects.keys()), "Object identity changed")
        for obj in objects:
            root = obj
            while root.parent:
                root = root.parent
            expected = matrices[obj.name].copy()
            if root.name != "Bare board":
                x, y, z = positions[root.name]
                offset = (DISTANCE if z else -DISTANCE) if stage == "exploded" else 0
                expected[2][3] += offset / 1000
                if obj == root:
                    point = [v * 1000 for v in obj.matrix_world.translation]
                    peak = max(peak, math.dist(point, (x, -y, z + offset)))
            if stage == "exploded":
                travel = max(travel, (obj.matrix_world.translation - expected.translation).length * 1000)
                check(obj.matrix_world.to_3x3() == expected.to_3x3(), obj.name)
            else:
                check(list(map(tuple, obj.matrix_world)) == list(map(tuple, expected)), obj.name)
    check(max(peak, travel) <= 0.01, "Blender tolerance")
    (folder / "import.json").write_text(json.dumps({
        "version": bpy.app.version_string, "objects": len(matrices),
        "max_origin_error_mm_all_states": peak, "max_travel_error_mm": travel,
        "exact_restored_world_matrices": len(matrices),
    }))


def matrix(node):
    x, y, z, w = node.get("rotation", [0, 0, 0, 1])
    rotation = ((1-2*(y*y+z*z), 2*(x*y-z*w), 2*(x*z+y*w)),
                (2*(x*y+z*w), 1-2*(x*x+z*z), 2*(y*z-x*w)),
                (2*(x*z-y*w), 2*(y*z+x*w), 1-2*(x*x+y*y)))
    scale = node.get("scale", [1]*3)
    return [[r[i]*scale[i] for i in range(3)] + [t]
            for r, t in zip(rotation, node.get("translation", [0]*3))] + [[0, 0, 0, 1]]


def world(doc):
    result = {}

    def visit(index, parent):
        check(index not in result, "Duplicate node")
        node = doc["nodes"][index]
        columns = list(zip(*matrix(node)))
        result[index] = [[sum(a*b for a, b in zip(row, col)) for col in columns] for row in parent]
        for child in node.get("children", []):
            visit(child, result[index])

    for i in doc["scenes"][0]["nodes"]:
        visit(i, matrix({}))
    check(len(result) == len(doc["nodes"]), "Unreachable node")
    return result


def positions(text):
    # Read the board separately from the exporter. Expected coordinates are mm.
    from kicad_noswig import parse_sexpr

    board, = parse_sexpr(text)
    thickness = float(board.find("general").find("thickness").atom(1))
    points = {}
    for fp in board.find_all("footprint"):
        at = fp.find("at")
        name = next(f.atom(2) for f in fp.find_all("property") if f.atom(1) == "Reference")
        front = fp.find("layer").atom(1) == "F.Cu"
        points[name] = [float(at.atom(1)), float(at.atom(2)), thickness if front else 0]
    return points


def verify(folder, board, source, blender):
    from test_blender_assembly_export import export, roots, unpack

    board_bytes = board.read_bytes()
    text = board_bytes.decode("utf-8-sig")
    points = positions(text)
    original = source.read_bytes()
    raw, data = unpack(original)
    before = world(raw)
    states = []
    peak = 0.0
    for stage, distance in (("assembled", 0), ("exploded", DISTANCE), ("restored", 0)):
        output = folder / (stage + ".glb")
        scene = folder / "exploded.glb" if stage == "restored" else source
        check(export.main([str(board), str(scene), str(output), "--explode-mm", str(distance)]) == 0, stage)
        doc, binary = unpack(output.read_bytes())
        check(data == binary and doc["meshes"] == raw["meshes"]
              and doc["materials"] == raw["materials"], "Geometry or material change")
        parts = roots(doc)
        check(set(parts) == {"Bare board", *points}, "References")
        transforms = world(doc)
        states.append(transforms)
        for i in doc["scenes"][0]["nodes"][1:]:
            ref = doc["nodes"][i]["name"]
            x, y, z = points[ref]
            want = (x, z + (distance if z else -distance), y)
            peak = max(peak, math.dist([row[3]*1000 for row in transforms[i][:3]], want))
            check([r[:3] for r in transforms[i]] == [r[:3] for r in states[0][i]], ref)
    check(peak <= 0.01 and states[0] == states[2], "Origin or restoration error")
    meshes = [i for i, node in enumerate(raw["nodes"]) if "mesh" in node]
    error = max(abs(before[i][r][c] - states[0][i][r][c])
                for i in meshes for r in range(4) for c in range(4))
    check(error < 1e-12, "Source mesh transform")
    missing = sorted(ref for ref in points if not parts[ref].get("children"))
    check(doc["extras"]["missing"] == missing, "Missing references")
    check(board.read_bytes() == board_bytes and source.read_bytes() == original, "Input changed")
    result = {"parts": len(points), "back": sum(z == 0 for x, y, z in points.values()),
              "missing": missing, "mesh_nodes": len(meshes), "materials": len(raw["materials"]),
              "max_origin_error_mm_all_states": peak, "max_mesh_matrix_element_error": error,
              "exact_restored_world_matrices": len(states[0])}
    if blender:
        (folder / "positions.json").write_text(json.dumps(points))
        subprocess.run([blender, "--background", "--factory-startup", "--disable-autoexec",
                        "--offline-mode", "--python-exit-code", "1", "--python", str(Path(__file__).resolve()),
                        "--", str(folder)], check=True)
        result["blender"] = json.loads((folder / "import.json").read_text())
    return result


def main():
    sys.path.insert(0, str(HERE.parents[2] / "tests/python"))
    from test_blender_assembly_export import BOARD, BINARY, export, fixture

    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--blender", type=Path)
    parser.add_argument("--inputs", type=Path, required=True)
    args = parser.parse_args()
    results = {"explosion_mm": DISTANCE, "boards": {}}
    for name in ("fixture", "StickHub", "pic_programmer", "complex_hierarchy"):
        with tempfile.TemporaryDirectory() as temp:
            folder = Path(temp)
            base = folder if name == "fixture" else args.inputs
            board, scene = base / (name + ".kicad_pcb"), base / (name + ".glb")
            if name == "fixture":
                board.write_bytes(BOARD.encode())
                scene.write_bytes(export.encode_glb(fixture(), BINARY))
            results["boards"][name] = verify(folder, board, scene, args.blender)
    (args.inputs / "results.json").write_bytes((json.dumps(results, indent=2) + "\n").encode())


if __name__ == "__main__":
    if "--" in sys.argv:
        blender_check(Path(sys.argv[-1]))
    else:
        main()
