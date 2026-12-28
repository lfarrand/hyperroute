# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Check the assembly export without Blender, KiCad, or a network."""
import contextlib
import io
import json
import math
import os
from pathlib import Path
import struct
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import blender_assembly_export as export


BOARD = """(kicad_pcb (general (thickness 1.6))
 (footprint "Resistor" (layer "F.Cu") (at 30.125 20)
  (property "Reference" "R1") (model "local.step"))
 (footprint "Resistor" (layer "B.Cu") (at 40 22.25 90)
  (property "Reference" "R2") (model "local.step"))
 (footprint "IC" (layer "F.Cu") (at 35 18 -45)
  (property "Reference" "U1") (model "https://invalid.example/missing.step")))"""

# Both resistors use the same mesh. R2 has a model offset and a scale.
BINARY = struct.pack("<9f3H2x", 0, 0, 0, 0.01, 0, 0, 0, 0, 0.02, 0, 1, 2)
HALF = math.sqrt(0.5)


def fixture():
    return {
        "asset": {"version": "2.0"},
        "buffers": [{"byteLength": 42}],
        "bufferViews": [{"buffer": 0, "byteLength": 36, "byteStride": 12},
                        {"buffer": 0, "byteOffset": 36, "byteLength": 6}],
        "accessors": [{"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3"},
                      {"bufferView": 1, "componentType": 5123, "count": 3, "type": "SCALAR"}],
        "materials": [{"name": "Mask"}, {"name": "Metal"}, {"name": "Ceramic"}],
        "meshes": [{"name": name, "primitives": [
            {"attributes": {"POSITION": 0}, "indices": 1, "material": i} for i in groups]}
            for name, groups in [("demo_PCB", [0]), ("part", [1, 2])]],
        "scene": 0, "scenes": [{"nodes": [0]}],
        "nodes": [{"children": [1, 2, 4]}, {"mesh": 0},
                  {"name": "R1", "translation": [0.030125, 0.0016, 0.02], "children": [3]},
                  {"mesh": 1},
                  {"name": "R2", "translation": [0.0403, -0.0005, 0.02205],
                   "rotation": [HALF, 0, -HALF, 0], "scale": [2, 1, 0.5], "children": [5]},
                  {"mesh": 1}],
    }


def unpack(data):
    # Decode the output independently of the reader in the tool.
    magic, version, length = struct.unpack_from("<4sII", data)
    if (magic, version, length) != (b"glTF", 2, len(data)):
        raise ValueError("Invalid file header.")
    size, kind = struct.unpack_from("<I4s", data, 12)
    count, chunk = struct.unpack_from("<I4s", data, 20 + size)
    if kind != b"JSON" or chunk != b"BIN\0" or size % 4 or count % 4 or 28 + size + count != length:
        raise ValueError("Invalid chunks.")
    return json.loads(data[20:20 + size]), data[28 + size:]


def roots(doc):
    return {doc["nodes"][i]["name"]: doc["nodes"][i] for i in doc["scenes"][0]["nodes"]}


def convert(scene, distance=0, board=BOARD):
    return export.assemble(board, export.encode_glb(scene, BINARY), distance)[0]


class AssemblyTest(unittest.TestCase):
    def test_metric_origins_material_groups_and_independent_instances(self):
        scene = fixture()
        doc, binary = unpack(export.encode_glb(convert(scene), BINARY))
        self.assertEqual(binary, BINARY)
        self.assertEqual(doc["materials"], scene["materials"])
        self.assertEqual(doc["meshes"], scene["meshes"])
        self.assertEqual(doc["accessors"][0]["min"], [0, 0, 0])
        for got, expected in zip(doc["accessors"][0]["max"], [0.01, 0, 0.02]):
            self.assertAlmostEqual(got, expected)
        self.assertEqual(struct.unpack_from("<3H", binary, doc["bufferViews"][1]["byteOffset"]), (0, 1, 2))
        parts = roots(doc)
        self.assertEqual(set(parts), {"Bare board", "R1", "R2", "U1"})
        self.assertEqual(parts["Bare board"]["children"], [1])
        # Each node must occur exactly once in the tree.
        links = doc["scenes"][0]["nodes"] + [i for n in doc["nodes"] for i in n.get("children", [])]
        self.assertEqual(sorted(links), list(range(len(doc["nodes"]))))
        for ref, expected in {"R1": (30.125, -20, 1.6), "R2": (40, -22.25, 0),
                              "U1": (35, -18, 1.6)}.items():
            x, y, z = parts[ref]["translation"]
            self.assertLessEqual(math.dist((1000*x, -1000*z, 1000*y), expected), 0.01)
        for actual, expected in zip(parts["R2"]["rotation"], [HALF, 0, -HALF, 0]):
            self.assertAlmostEqual(actual, expected, places=14)
        # The 90 degree turn and the back face map (x, y, z) to (-z, -y, -x).
        model = doc["nodes"][parts["R2"]["children"][0]]
        self.assertEqual(model["scale"], [2, 1, 0.5])
        dx, dy, dz = model["translation"]
        self.assertLess(math.dist((0.04-dz, -dy, 0.02225-dx), scene["nodes"][4]["translation"]), 1e-15)
        for actual, expected in zip(model["rotation"], [0, 0, 0, 1]):
            self.assertAlmostEqual(actual, expected)
        self.assertEqual([doc["nodes"][i]["mesh"] for i in (3, 5)], [1, 1])
        parts["R1"]["translation"][0] = 1.0
        self.assertEqual(parts["R2"]["translation"][0], 0.04)
        self.assertEqual(doc["extras"]["missing"], ["U1"])
        self.assertNotIn("mesh", parts["U1"])
        self.assertNotIn("children", parts["U1"])

    def test_explode_and_restore_exactly_after_serialization(self):
        original = convert(fixture())
        exploded = convert(fixture(), 7.5)
        data = export.encode_glb(exploded, BINARY)
        self.assertEqual(data, export.encode_glb(convert(fixture(), 7.5), BINARY))
        doc, _ = unpack(data)
        for ref, sign in [("R1", 1), ("R2", -1), ("U1", 1)]:
            before = roots(original)[ref]
            after = roots(doc)[ref]
            self.assertEqual(after["translation"], [before["translation"][0],
                             before["translation"][1] + sign * 0.0075, before["translation"][2]])
            self.assertEqual(after["rotation"], before["rotation"])
            self.assertEqual(after["scale"], before["scale"])
        export.set_explosion(doc, 7.5)
        self.assertEqual(doc, exploded)
        roots(doc)["R1"]["rotation"][0] = 1
        roots(doc)["R2"]["scale"][2] = 5
        export.set_explosion(doc, 0)
        self.assertEqual(doc, original)
        self.assertEqual(convert(exploded), original)
        with self.assertRaises(ValueError):
            convert(exploded, board=BOARD.replace("30.125", "31.125"))
        for invalid in [-0.01, math.nan, math.inf]:
            with self.assertRaises(ValueError):
                export.set_explosion(doc, invalid)

    def test_worker_missing_list_and_multiple_models(self):
        scene = fixture()
        scene["nodes"][2]["name"] = "Hidden reference 1"
        scene["extras"] = {"missing": ["Hidden reference 1", "U1"]}
        scene["nodes"].append({"name": "R2", "mesh": 1, "translation": [0.04, 0, 0.02225]})
        scene["nodes"][0]["children"].append(6)
        doc = convert(scene, board=BOARD.replace("R1", "R/1"))
        self.assertEqual(roots(doc)["R/1"]["children"], [2])
        self.assertEqual(roots(doc)["R2"]["children"], [4, 6])
        self.assertEqual(doc["extras"]["missing"], ["R/1", "U1"])

    def test_only_board_and_no_model_geometry(self):
        scene = fixture()
        scene["nodes"] = [{"mesh": 0}]
        scene["meshes"].pop()
        doc = convert(scene)
        self.assertEqual(doc["extras"]["missing"], ["R1", "R2", "U1"])
        self.assertEqual(roots(doc)["Bare board"]["children"], [0])

    def test_invalid_board_and_scene(self):
        for board in ["(other)", BOARD.replace("1.6", "-1"), BOARD.replace("R2", "R1"),
                      BOARD.replace("B.Cu", "Edge.Cuts"), BOARD.replace("30.125", "nan")]:
            with self.subTest(board=board), self.assertRaises(ValueError):
                convert(fixture(), board=board)
        for key, index, change in [
                ("buffers", 0, {"uri": "https://invalid.example/mesh"}),
                ("accessors", 0, {"count": 100}),
                ("accessors", 0, {"componentType": 5123}),
                ("meshes", 0, {"primitives": []}),
                ("meshes", 0, {"name": "part"}),
                ("nodes", 0, {"children": [2, 4]}),
                ("nodes", 0, {"children": [1, 2]}),
                ("nodes", 4, {"children": [3]}),
                ("nodes", 4, {"children": [-1]}),
                ("nodes", 4, {"children": [4]}),
                ("nodes", 4, {"extensions": {}})]:
            scene = fixture()
            scene[key][index].update(change)
            with self.subTest(change=change), self.assertRaises(ValueError):
                convert(scene)
        scene = fixture()
        scene["images"] = [{"uri": "external.png"}]
        with self.assertRaises(ValueError):
            convert(scene)
        raw = export.encode_glb(fixture(), BINARY)
        for bad in [raw[:-1], raw.replace(b"BIN\0", b"TEXT"), raw.replace(b"glTF", b"glTT")]:
            with self.assertRaises(ValueError):
                export.read_glb(bad)


class CommandTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.board = self.root / "test.kicad_pcb"
        self.board.write_bytes(BOARD.encode())
        self.scene = self.root / "source.glb"
        self.scene.write_bytes(export.encode_glb(fixture(), BINARY))
        self.out = self.root / "a 'quote' & --python.glb"
        self.args = list(map(str, [self.board, self.scene, self.out]))
        self.stdout = io.StringIO()
        for ctx in (contextlib.redirect_stdout(self.stdout), contextlib.redirect_stderr(self.stdout),
                    patch("socket.socket", side_effect=AssertionError("Network access")),
                    patch("socket.getaddrinfo", side_effect=AssertionError("Name lookup"))):
            ctx.__enter__()
            self.addCleanup(ctx.__exit__, None, None, None)

    @patch("subprocess.Popen")
    def test_offline_export_and_source_protection(self, launch):
        self.assertEqual(export.main(self.args + ["--explode-mm", "10", "--blender", "absent"]), 0)
        self.assertIn('Missing models: ["U1"]', self.stdout.getvalue())
        doc, _ = unpack(self.out.read_bytes())
        self.assertEqual(roots(doc)["R2"]["translation"][1], -0.01)
        os.link(self.board, self.root / "alias.glb")
        self.assertEqual(export.main(self.args[:2] + [str(self.root / "alias.glb")]), 0)
        for target in [str(self.board), str(self.scene), "//host/share/test.glb", "https://host/file.glb"]:
            self.assertEqual(export.main(self.args[:2] + [target]), 1)
        self.assertEqual(self.board.read_bytes(), BOARD.encode())
        self.assertEqual(self.scene.read_bytes(), export.encode_glb(fixture(), BINARY))
        export.open_blender(self.out, "blender")
        launch.assert_not_called()

    def test_board_symlink_to_output_is_protected(self):
        self.out.write_bytes(BOARD.encode())
        alias = self.root / "alias.kicad_pcb"
        try:
            alias.symlink_to(self.out)
        except OSError as exc:
            if getattr(exc, "winerror", None) != 1314:
                raise
            # Windows without link privileges can still check the resolved path.
            alias.write_bytes(BOARD.encode())
            resolve = Path.resolve
            self.enterContext(patch.object(Path, "resolve",
                                           lambda path: self.out if path == alias else resolve(path)))
        self.assertEqual(export.main([str(alias), *self.args[1:]]), 1)
        self.assertIn("separate GLB output", self.stdout.getvalue())
        self.assertEqual(alias.read_bytes(), BOARD.encode())
        self.assertEqual(self.out.read_bytes(), BOARD.encode())

    @patch("subprocess.Popen")
    def test_external_scene_cannot_reach_blender(self, launch):
        scene = fixture()
        scene["buffers"][0]["uri"] = "https://invalid.example/model.bin"
        self.scene.write_bytes(export.encode_glb(scene, BINARY))
        self.assertEqual(export.main(self.args + ["--open-blender"]), 1)
        self.assertFalse(self.out.exists())
        launch.assert_not_called()

    @patch.dict(os.environ, {"BLENDER_USER_SCRIPTS": "unsafe", "PYTHONPATH": "unsafe"})
    @patch("subprocess.Popen")
    def test_only_start_blender_on_request(self, launch):
        program = self.root / "blender.exe"
        for path in ["blender", str(program), str(self.board)]:
            self.assertEqual(export.main(self.args + ["--open-blender", "--blender", path]), 1)
            unpack(self.out.read_bytes())
        launch.assert_not_called()
        program.touch()
        self.assertEqual(export.main(self.args + ["--open-blender", "--blender", str(program)]), 1)
        self.assertIn("outside the project folder", self.stdout.getvalue())
        launch.assert_not_called()
        install = tempfile.TemporaryDirectory()
        self.addCleanup(install.cleanup)
        program = Path(install.name) / "blender.exe"
        program.touch()
        self.assertEqual(export.main(self.args + ["--open-blender", "--blender", str(program)]), 0)
        launch.assert_called_once()
        command, = launch.call_args.args
        self.assertEqual(command[:3], [str(program), "--factory-startup", "--disable-autoexec"])
        self.assertIn("--offline-mode", command)
        self.assertEqual(command[-2:], ["--", str(self.out)])
        script = command[command.index("--python-expr") + 1]
        self.assertIn("bpy.ops.import_scene.gltf(filepath=sys.argv[-1])", script)
        self.assertNotIn(str(self.out), script)
        self.assertNotIn(str(self.board), command)
        options = launch.call_args.kwargs
        self.assertFalse(options["shell"])
        self.assertNotIn("BLENDER_USER_SCRIPTS", options["env"])
        self.assertNotIn("PYTHONPATH", options["env"])
        self.assertEqual(self.board.read_bytes(), BOARD.encode())


if __name__ == "__main__":
    unittest.main()
