# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Item 402. Check the package files, the viewer and the KiCad assembly."""
from collections import defaultdict
import json
import math
import os
from pathlib import Path
import re
import struct
import subprocess
import tempfile
import unittest
import urllib.request

from test_footprint_gen import FAMILY_PRESETS, KICAD_CLI, REQUIRE_LIVE, ROUTER, _build_board, _embed_footprint


def split_glb(data):
    magic, version, total, size, tag = struct.unpack_from("<4sIII4s", data)
    if (magic, version, total, tag) != (b"glTF", 2, len(data), b"JSON") or size % 4:
        raise ValueError("Invalid GLB header")
    if struct.unpack_from("<I4s", data, 20 + size) != (total - 28 - size, b"BIN\0"):
        raise ValueError("Invalid GLB buffer")
    return json.loads(data[20:20 + size]), data[28 + size:]


class PackageTests(unittest.TestCase):
    def setUp(self):
        if not ROUTER or not Path(ROUTER).is_file():
            if REQUIRE_LIVE:
                self.fail("Set KR_ROUTER to the HyperRoute executable.")
            self.skipTest("No HyperRoute executable.")
        folder = tempfile.TemporaryDirectory(prefix="kr402-")
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)

    def check_mesh(self, data):
        doc, payload = split_glb(data)
        self.assertEqual(doc["asset"]["version"], "2.0")
        self.assertEqual(doc["buffers"], [{"byteLength": len(payload)}])

        def values(index, vector):
            a = doc["accessors"][index]
            view = doc["bufferViews"][a["bufferView"]]
            self.assertEqual(a["componentType"], 5126 if vector else 5125)
            self.assertEqual(a["type"], "VEC3" if vector else "SCALAR")
            offset = view["byteOffset"]
            raw = payload[offset:offset + view["byteLength"]]
            result = list(struct.iter_unpack("<fff" if vector else "<I", raw))
            self.assertEqual(len(result), a["count"])
            return result

        prims = doc["meshes"][0]["primitives"]
        self.assertEqual([p["material"] for p in prims], [0, 1, 2])
        for prim in prims:
            attr = prim["attributes"]
            points = values(attr["POSITION"], True)
            normals = values(attr["NORMAL"], True)
            self.assertEqual(len(points), len(normals))
            self.assertTrue(all(abs(math.hypot(*n) - 1) < 1e-5 for n in normals))
            idx = [i for i, in values(prim["indices"], False)]
            self.assertEqual(len(idx) % 3, 0)
            self.assertEqual(set(idx), set(range(len(points))))
            position = doc["accessors"][attr["POSITION"]]
            self.assertEqual(position["min"], list(map(min, zip(*points))))
            self.assertEqual(position["max"], list(map(max, zip(*points))))
        pbr = [m["pbrMetallicRoughness"] for m in doc["materials"]]
        self.assertLess(pbr[1]["roughnessFactor"], pbr[0]["roughnessFactor"])
        self.assertEqual([p["metallicFactor"] for p in pbr], [0, 1, 0])

    def generate(self, preset, threads):
        mod = self.root / (preset + ".kicad_mod")
        cmd = [ROUTER, "--gen-footprint", preset, "--package-3d", "--threads", str(threads), "--output", str(mod)]
        result = subprocess.run(cmd, capture_output=True, text=True, timeout=60)
        self.assertEqual(result.returncode, 0, result.stderr)
        return mod.read_text(), mod.with_suffix(".step").read_bytes(), mod.with_suffix(".glb").read_bytes()

    def test_families(self):
        for preset, _ in FAMILY_PRESETS:
            with self.subTest(preset=preset):
                mod, step, glb = self.generate(preset, 1)
                self.assertIn('(model "${KIPRJMOD}/' + preset + '.step"', mod)
                self.assertIn("(rotate (xyz 0 0 0))", mod)
                self.assertIn("(offset (xyz 0 0 0))", mod)
                self.assertIn(b"ADVANCED_BREP_SHAPE_REPRESENTATION", step)
                edges = defaultdict(list)
                for edge, sense in re.findall(rb"ORIENTED_EDGE\('',\*,\*,#(\d+),\.(.)\.\)", step):
                    edges[edge].append(sense)
                self.assertEqual(len(edges), step.count(b"=EDGE_CURVE("))
                self.assertTrue(edges and all(sorted(pair) == [b"F", b"T"] for pair in edges.values()))
                self.check_mesh(glb)
                self.assertTrue((mod, step, glb) == self.generate(preset, 4))

    def test_invalid_paths(self):
        base = [ROUTER, "--package-3d"]
        out = self.root / "x.kicad_mod"
        for args in ([], ["--gen-footprint", "0603", "--output", str(self.root / "x.step")],
                     ["--gen-footprint", "0603", "--output", str(out), "--report", str(out.with_suffix(".glb"))]):
            result = subprocess.run(base + args, capture_output=True, text=True, timeout=10)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn("error:", result.stderr)
        self.assertFalse(list(self.root.iterdir()))
        invalid = out.with_suffix(".glb")
        invalid.write_text("invalid")
        result = subprocess.run([ROUTER, "--live-board", str(invalid)], capture_output=True, text=True, timeout=10)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("Invalid KiCad GLB data", result.stderr)

    def test_viewer_without_kicad(self):
        _, _, original = self.generate("BGA-64", 1)
        env = dict(os.environ, KR_LIVE_NO_OPEN="1", PATH="")
        cmd = [str(Path(ROUTER).resolve()), "--live-board", str(self.root / "BGA-64.glb")]
        with subprocess.Popen(cmd, env=env, stderr=subprocess.PIPE, text=True) as process:
            try:
                line = process.stderr.readline()
                self.assertTrue(line.startswith("Live viewer: "), line)
                url = line.split()[-1]
                with urllib.request.urlopen(url, timeout=10) as response:
                    html = response.read().decode()
                token = re.search(r'const STOP_TOKEN = "([a-z0-9]+)"', html)[1]
                headers = {"X-HyperRoute-Token": token}
                for _ in range(2):
                    req = urllib.request.Request(url + "api/scene", headers=headers)
                    with urllib.request.urlopen(req, timeout=10) as response:
                        doc, payload = split_glb(response.read())
                    self.assertTrue(doc["extras"]["package"])
                    self.assertEqual(doc["extras"]["missing"], [])
                    self.assertTrue(payload == split_glb(original)[1])
                    self.assertEqual(doc["materials"][1]["pbrMetallicRoughness"]["metallicFactor"], 1)
                req = urllib.request.Request(url + "api/stop", data=b"", headers=headers)
                with urllib.request.urlopen(req, timeout=10) as response:
                    self.assertEqual(response.status, 200)
                self.assertEqual(process.wait(timeout=10), 0)
            finally:
                if process.poll() is None:
                    process.terminate()

    def test_live_step(self):
        if not KICAD_CLI:
            if REQUIRE_LIVE:
                self.fail("No kicad-cli.")
            self.skipTest("No kicad-cli.")
        version = subprocess.check_output([KICAD_CLI, "version"], text=True).strip()
        if version != "10.0.9" and not REQUIRE_LIVE:
            self.skipTest("This check needs KiCad 10.0.9.")
        self.assertEqual(version, "10.0.9")
        blocks = []
        for i, (preset, ref) in enumerate(FAMILY_PRESETS):
            mod, _, _ = self.generate(preset, 1)
            blocks.append(_embed_footprint(mod, ref, 15 + 25*(i % 4), 15 + 25*(i // 4), i+10))
        board = self.root / "assembly.kicad_pcb"
        board.write_text(_build_board(blocks, 105, 105))
        assembly = board.with_suffix(".step")
        result = subprocess.run([KICAD_CLI, "pcb", "export", "step", "-o", str(assembly), str(board)],
                                capture_output=True, text=True, timeout=240)
        log = result.stdout + result.stderr
        self.assertEqual(result.returncode, 0, log)
        self.assertNotRegex(log.lower(), r"warning|missing|no model|not found|failed")
        data = assembly.read_text(errors="replace")
        for _, ref in FAMILY_PRESETS:
            self.assertIn("'" + ref + "'", data, ref)


if __name__ == "__main__":
    unittest.main()
