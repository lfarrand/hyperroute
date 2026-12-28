# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Test the actual CLI and HTTP server with a synthetic KiCad export.

Run with KR_ROUTER set to the executable. With --serve, print the loopback
URL and wait for the browser test (tests/live_scene.mjs) to stop the server.
With --browser CHROME, run that test and stop the viewer on failure.
"""

import json
import os
from pathlib import Path
import re
import signal
import struct
import subprocess
import sys
import time
import tempfile
import unittest
import urllib.request


BOARD = """(kicad_pcb
 (version 20260206) (generator "pcbnew")
 (general (thickness 1.6))
 (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
 (setup (stackup (layer "F.Mask" (type "Top Solder Mask") (color "Purple"))))
 (footprint "Top" (layer "F.Cu") (at 8 10) (property "Reference" "U1")
   (property "Value" "MCU") (property "MPN" "STM32-TEST")
   (model "${KISYS3DMOD}/case.wrl"))
 (footprint "Back" (layer "B.Cu") (at 8 10) (property "Reference" "C2")
   (property "Value" "100nF") (property "MPN" "C0603-100N")
   (model "${KIPRJMOD}/part.step"))
 (footprint "Empty" (layer "F.Cu") (at 28 5) (property "Reference" "R3")
   (property "Value" "10k"))
 (gr_rect (start 0 0) (end 32 20) (layer "Edge.Cuts"))
 (gr_rect (start 14 7) (end 18 13) (layer "Edge.Cuts"))
 (gr_rect (start 21 5) (end 25 8) (layer "F.SilkS") (fill yes))
 (segment (start 2 3) (end 7 8) (width 0.25) (layer "F.Cu") (net "CLK"))
 (arc (start 7 8) (mid 8 9) (end 9 8) (width 0.25) (layer "F.Cu") (net "CLK"))
 (via (at 7 8) (size 0.9) (drill 0.5) (layers "F.Cu" "B.Cu") (net "CLK")))"""


def boxes():
    """Build a board with a through opening. Use only rectangular prisms."""
    raw = bytearray()
    doc = dict(scene=0, scenes=[dict(nodes=[])], nodes=[], meshes=[], accessors=[], bufferViews=[],
               materials=[dict(pbrMetallicRoughness=dict(baseColorFactor=[.01, .01, .01, 1]))])

    def accessor(values, scalar=False):
        start = len(raw)
        raw.extend(struct.pack("<" + ("H" if scalar else "f") * len(values), *values))
        index = len(doc["accessors"])
        doc["bufferViews"].append(dict(buffer=0, byteOffset=start, byteLength=len(raw) - start))
        doc["accessors"].append(dict(bufferView=index, type="SCALAR" if scalar else "VEC3",
                                     count=len(values) if scalar else len(values) // 3,
                                     componentType=5123 if scalar else 5126))
        return index

    def box(name, x, y, z, w, h, d, ref=None):
        points, normals, triangles = [], [], []
        for axis in range(3):
            for sign in (-1, 1):
                offset = len(points) // 3
                for a, b in ((-1, -1), (1, -1), (1, 1), (-1, 1)):
                    direction = [sign, a, b]
                    direction = direction[-axis:] + direction[:-axis]
                    points.extend((c + s * length / 2) / 1000 for c, s, length in
                                  zip((x, z, -y), direction, (w, d, h)))
                    normals.extend(sign if k == axis else 0 for k in range(3))
                triangles.extend(offset + i for i in (0, 1, 2, 0, 2, 3))
        attrs = dict(POSITION=accessor(points), NORMAL=accessor(normals))
        # KiCad can omit the optional glTF material index.
        prim = dict(attributes=attrs, indices=accessor(triangles, True))
        if name != "silkscreen":
            prim["material"] = 0
        doc["scenes"][0]["nodes"].append(len(doc["nodes"]))
        if ref:
            doc["nodes"].append(dict(name=ref, children=[len(doc["nodes"]) + 1]))
        doc["nodes"].append(dict(mesh=len(doc["meshes"])))
        doc["meshes"].append(dict(name="private_" + name, primitives=[prim]))

    for x, y, w, h in [(-9, 0, 14, 20), (9, 0, 14, 20), (0, -6.5, 4, 7), (0, 6.5, 4, 7)]:
        box("PCB", x, y, 0, w, h, 1.6)
        for side in (-1, 1):
            box("soldermask", x, y, .81 * side, w, h, .02)
    box("silkscreen", 7, 3.5, .85, 4, 3, .02)
    box("pad", 7, -3.5, .85, 4, 3, .02)
    box("part", -8, 0, 2, 6, 5, 2.35, "U1")
    box("part", -8, 0, -2, 6, 5, 2.35, "C2")
    doc["buffers"] = [dict(byteLength=len(raw))]
    header = json.dumps(doc).encode()
    header += b" " * (-len(header) % 4)
    return (struct.pack("<4sIII4s", b"glTF", 2, 28 + len(raw) + len(header), len(header), b"JSON") +
            header + struct.pack("<I4s", len(raw), b"BIN\0") + raw)


DSN = """(pcb test.dsn
  (parser (string_quote ") (space_in_quoted_tokens on) (host_cad "test"))
  (resolution um 10) (unit um)
  (structure (layer F.Cu (type signal) (property (index 0)))
    (boundary (path pcb 0  0 -20000  32000 -20000  32000 0  0 0  0 -20000))
    (rule (width 250) (clearance 200)))
  (placement (component Pin (place A 3000 -4000 front 0) (place B 9000 -4000 front 0)))
  (library (image Pin (pin Small 1 0 0)) (padstack Small (shape (circle F.Cu 500)) (attach off)))
  (network (net "CLK" (pins A-1 B-1))) (wiring))"""


def launch(root, route=False, wait=False):
    source = root / "test.kicad_pcb"
    source.write_text(BOARD)
    (root / "boxes.glb").write_bytes(boxes())
    exporter = root / "kicad-cli"
    exporter.write_text("""#!/bin/sh
set -eu
while [ "$1" != "-o" ]; do shift; done
cp "$3" "$TEST_DIR/copy"
cp "$TEST_DIR/boxes.glb" "$2"
echo 'No model for filename /private/part.step' >&2
exit 2
""")
    if wait:
        exporter.write_text("""#!/bin/sh
echo $$ > "$TEST_DIR/started"
exec sleep 10
""")
    exporter.chmod(0o700)
    env = dict(os.environ, PATH=str(root) + os.pathsep + os.environ["PATH"], TMPDIR=str(root),
               TEST_DIR=str(root), KR_LIVE_NO_OPEN="1")
    cmd = [os.environ["KR_ROUTER"]]
    if route:
        (root / "test.dsn").write_text(DSN)
        cmd += ["--input", str(root / "test.dsn"), "--output", str(root / "result.ses"),
                "--pcb-in", str(source), "--pcb-out", str(root / "result.kicad_pcb")]
        subprocess.run(cmd, check=True, env=env, timeout=10)
        for suffix in ("ses", "kicad_pcb"):
            (root / ("result." + suffix)).rename(root / ("baseline." + suffix))
        cmd += ["--live", "--live-hold"]
    else:
        cmd += ["--live-board", str(source), "--live-port", "0"]
    return subprocess.Popen(cmd, env=env, stderr=subprocess.PIPE, text=True)


@unittest.skipUnless(os.name == "posix" and os.environ.get("KR_ROUTER"), "Needs a POSIX test executable")
class SceneTest(unittest.TestCase):
    def check_viewer(self, root, route):
        with launch(root, route) as process:
            try:
                line = process.stderr.readline()
                self.assertTrue(line.startswith("Live viewer: "), line)
                url = line.split()[-1]
                with urllib.request.urlopen(url, timeout=5) as response:
                    token = re.search(r'const STOP_TOKEN = "([a-z0-9]+)"', response.read().decode())[1]
                headers = {"X-HyperRoute-Token": token}

                def get(target, **kw):
                    request = urllib.request.Request(url + target, headers=headers, **kw)
                    return urllib.request.urlopen(request, timeout=5)

                for _ in range(100):
                    with get("api/scene") as response:
                        if response.status == 200:
                            glb = response.read()
                            break
                        self.assertEqual(response.status, 202)
                    time.sleep(.05)
                else:
                    self.fail("No final scene")
                with get("api/scene") as response:
                    self.assertEqual(glb, response.read())
                with get("api/state") as response:
                    state = json.load(response)
                with get("api/stop", data=b"") as response:
                    self.assertEqual(response.status, 200)
                self.assertEqual(process.wait(timeout=5), 0)
                log = process.stderr.read()
                self.assertIn("returned 2", log)
                self.assertIn("R3", log)
                self.assertFalse(list(root.glob("hyperroute-scene-*")))
                self.assertEqual((root / "test.kicad_pcb").read_text(), BOARD)
                self.assertTrue(glb.startswith(b"glTF"))
                return glb, state
            finally:
                if process.poll() is None:
                    process.terminate()

    @unittest.skipUnless(sys.platform == "linux", "SIGHUP on Linux")
    def test_hangup(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            marker = root / "started"
            child = None
            with launch(root, wait=True) as process:
                try:
                    for _ in range(250):
                        if marker.exists() and marker.stat().st_size:
                            child = int(marker.read_text())
                            break
                        time.sleep(.02)
                    self.assertIsNotNone(child)
                    process.send_signal(signal.SIGHUP)
                    self.assertEqual(process.wait(timeout=5), 0)
                    self.assertFalse(list(root.glob("hyperroute-scene-*")))
                    self.assertFalse(Path(f"/proc/{child}").exists())
                finally:
                    if process.poll() is None:
                        process.terminate()
                    if child and Path(f"/proc/{child}").exists():
                        os.kill(child, signal.SIGTERM)

    def test_hold(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            self.check_viewer(root, True)
            for suffix in ("ses", "kicad_pcb"):
                self.assertEqual((root / ("baseline." + suffix)).read_bytes(),
                                 (root / ("result." + suffix)).read_bytes())
            self.assertGreater((root / "copy").read_text().count("(segment"), BOARD.count("(segment"))

    def test_export(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            glb, state = self.check_viewer(root, False)
            self.assertTrue(state["segments"])
            self.assertTrue(state["vias"])
            self.assertTrue(state["board"]["outline"])
            self.assertEqual(state["details"]["width_mm"], 32.0)
            self.assertEqual(state["details"]["height_mm"], 20.0)
            self.assertEqual(state["details"]["copper_layers"], 2)
            self.assertEqual(state["details"]["thickness_mm"], 1.6)
            self.assertEqual(state["details"]["footprint_count"], 3)
            parts_by_ref = {p["ref"]: p for p in state["parts"]}
            self.assertEqual(parts_by_ref["U1"]["mpn"], "STM32-TEST")
            self.assertEqual(parts_by_ref["C2"]["mpn"], "C0603-100N")
            self.assertFalse(parts_by_ref["R3"]["dnp"])
            self.assertNotIn(b"private", glb)
            length = struct.unpack_from("<I", glb, 12)[0]
            header = json.loads(glb[20:20 + length])
            self.assertEqual(header["extras"]["mask"], "Purple")
            self.assertEqual(header["extras"]["missing"], ["R3"])
            self.assertEqual(header["extras"]["exitCode"], 2)
            self.assertIn("silkscreen", {mesh["name"] for mesh in header["meshes"]})
            self.assertIn("KICAD10_3DMODEL_DIR}/case.step", (root / "copy").read_text())
            self.assertIn((root / "part.step").as_posix(), (root / "copy").read_text())

    def test_projections_and_offline_export(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            with launch(root, False) as process:
                try:
                    line = process.stderr.readline()
                    self.assertTrue(line.startswith("Live viewer: "), line)
                    url = line.split()[-1]
                    with urllib.request.urlopen(url, timeout=5) as response:
                        html = response.read().decode("utf-8")
                    token = re.search(r'const STOP_TOKEN = "([a-z0-9]+)"', html)[1]
                    projections = (
                        "plan", "elevation", "first-angle", "third-angle",
                        "isometric", "dimetric", "trimetric",
                        "cabinet", "cavalier", "military",
                        "1-point", "2-point", "3-point", "curvilinear",
                    )
                    for proj in projections:
                        self.assertIn(f'data-proj="{proj}"', html)
                        self.assertIn(f'data-proj3d="{proj}"', html)
                    self.assertIn('id="scene-save"', html)
                    self.assertIn('id="scene-stage"', html)
                    self.assertIn('id="sel-stage"', html)
                    self.assertIn("Studio Gray", html)
                    self.assertIn("Lightbox White", html)
                    self.assertIn("Studio Dark", html)
                    self.assertIn('id="scene-video"', html)
                    self.assertIn('id="scene-flythrough"', html)
                    self.assertIn('id="scene-flythrough-video"', html)
                    self.assertIn('id="btn-3d-png"', html)
                    self.assertIn('id="btn-3d-video"', html)
                    self.assertIn('id="btn-3d-flythrough"', html)
                    self.assertIn('id="btn-3d-flythrough-video"', html)
                    self.assertIn("setFlythrough", html)
                    self.assertIn("MediaRecorder", html)
                    self.assertIn("captureStream", html)
                    self.assertIn('id="board-details"', html)
                    self.assertIn('id="tab-bom"', html)
                    self.assertIn('id="scene-bom-btn"', html)
                    self.assertIn('id="scene-to-2d"', html)
                    self.assertIn("transitionTo2D", html)
                    self.assertIn("focusPart", html)
                    self.assertNotIn("http://", html)
                    self.assertNotIn("https://", html)
                    req = urllib.request.Request(url + "api/stop", data=b"",
                                                 headers={"X-HyperRoute-Token": token})
                    with urllib.request.urlopen(req, timeout=5) as response:
                        self.assertEqual(response.status, 200)
                    self.assertEqual(process.wait(timeout=5), 0)
                finally:
                    if process.poll() is None:
                        process.terminate()

    def test_live_board_stackup_thickness_and_pad_boxes(self):
        board_text = """(kicad_pcb
 (version 20260206) (generator "pcbnew")
 (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (44 "Edge.Cuts" user))
 (setup (stackup
   (layer "F.Cu" (type "copper") (thickness 0.035))
   (layer "dielectric 1" (type "core") (thickness 1.53))
   (layer "B.Cu" (type "copper") (thickness 0.035))))
 (net 0 "") (net 1 "GND")
 (gr_rect (start 0 0) (end 20 15) (layer "Edge.Cuts"))
 (footprint "R:0603" (layer "F.Cu") (at 10 8)
   (property "Reference" "R1") (property "Value" "10k") (property "DNP" "yes")
   (pad "1" smd rect (at -0.8 0) (size 0.8 0.8) (layers "F.Cu") (net 1 "GND"))
   (pad "2" smd rect (at 0.8 0) (size 0.8 0.8) (layers "F.Cu") (net 1 "GND"))))"""
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            src = root / "stack.kicad_pcb"
            src.write_text(board_text)
            env = dict(os.environ, KR_LIVE_NO_OPEN="1")
            with subprocess.Popen(
                [os.environ["KR_ROUTER"], "--live-board", str(src), "--live-port", "0"],
                env=env, stderr=subprocess.PIPE, text=True,
            ) as proc:
                try:
                    line = proc.stderr.readline()
                    self.assertTrue(line.startswith("Live viewer: "), line)
                    url = line.split()[-1]
                    with urllib.request.urlopen(url, timeout=5) as r:
                        token = re.search(r'const STOP_TOKEN = "([a-z0-9]+)"', r.read().decode())[1]
                    with urllib.request.urlopen(url + "api/state", timeout=5) as r:
                        st = json.load(r)
                    self.assertEqual(st["details"]["width_mm"], 20.0)
                    self.assertEqual(st["details"]["height_mm"], 15.0)
                    self.assertAlmostEqual(st["details"]["thickness_mm"], 1.6, places=3)
                    self.assertEqual(st["details"]["footprint_count"], 1)
                    self.assertEqual(len(st["parts"]), 1)
                    self.assertTrue(st["parts"][0]["dnp"])
                    self.assertLess(st["parts"][0]["box"][0], st["parts"][0]["box"][2])
                    req = urllib.request.Request(url + "api/stop", data=b"",
                                                 headers={"X-HyperRoute-Token": token})
                    with urllib.request.urlopen(req, timeout=5) as r:
                        self.assertEqual(r.status, 200)
                    self.assertEqual(proc.wait(timeout=5), 0)
                finally:
                    if proc.poll() is None:
                        proc.terminate()


if __name__ == "__main__":
    if "--browser" in sys.argv:
        chrome = sys.argv[sys.argv.index("--browser") + 1]
        script = Path(__file__).resolve().parents[1] / "live_scene.mjs"
        with tempfile.TemporaryDirectory() as folder, launch(Path(folder)) as viewer:
            try:
                url = viewer.stderr.readline().strip().removeprefix("Live viewer: ")
                subprocess.run(["node", str(script), url, chrome], check=True, timeout=3000)
                sys.exit(viewer.wait(timeout=10))
            finally:
                if viewer.poll() is None:
                    viewer.kill()
    if "--serve" in sys.argv:
        with tempfile.TemporaryDirectory() as folder, launch(Path(folder)) as viewer:
            print(viewer.stderr.readline().strip().removeprefix("Live viewer: "), flush=True)
            sys.exit(viewer.wait())
    unittest.main()
