# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Check the model references and the data for the local viewer without KiCad."""

import json
from pathlib import Path
import struct
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import live_scene  # noqa: E402


class SceneTest(unittest.TestCase):
    def test_only_models_change(self):
        text = '''(kicad_pcb
          (setup (stackup (layer "F.Mask" (color "Purple"))))
          (footprint "A" (property "Reference" "U1")
            (property "Value" "${KISYS3DMOD}/a.wrl")
            (model "${KISYS3DMOD}/a.wrl")
            (model "${KICAD6_3DMODEL_DIR}/b.wrl"))
          (footprint "B" (property "Reference" "U2")
            (model "${KIPRJMOD}/my parts/c.step") (model "d.wrl"))
          (footprint "C" (property "Reference" "U3") (dnp yes)))'''
        with tempfile.TemporaryDirectory() as folder:
            project = Path(folder)
            updated, refs, mask = live_scene.prepare_board(text, project)
            self.assertEqual(refs, {"U1", "U2"})
            self.assertEqual(mask, "Purple")
            self.assertIn('(property "Value" "${KISYS3DMOD}/a.wrl")', updated)
            self.assertIn('(model "${KICAD10_3DMODEL_DIR}/a.step")', updated)
            self.assertIn('(model "${KICAD10_3DMODEL_DIR}/b.step")', updated)
            self.assertIn((project / "my parts/c.step").as_posix(), updated)
            self.assertIn((project / "d.wrl").as_posix(), updated)

    def test_paths_stay_local_and_binary_chunk_stays_intact(self):
        doc = {"nodes": [{"name": "U1", "children": [1]}, {"name": "/private/model", "mesh": 0}],
               "meshes": [{"name": "private_part"}, {"name": "private_silkscreen"}]}
        header = json.dumps(doc).encode()
        header += b" " * (-len(header) % 4)
        payload = struct.pack("<I4sfff", 12, b"BIN\0", 0, 0, 1)
        data = struct.pack("<4sIII4s", b"glTF", 2, 20 + len(header) + len(payload), len(header), b"JSON")
        scene = live_scene.scene_data(data + header + payload, {"U1", "U2"}, "Green")
        self.assertNotIn(b"private", scene)
        self.assertTrue(scene.endswith(payload))
        length, size = struct.unpack_from("<II", scene, 8)
        self.assertEqual(length, len(scene))
        self.assertEqual(size % 4, 0)
        clean = json.loads(scene[20:20 + size])
        self.assertEqual(clean["nodes"][0]["name"], "U1")
        self.assertEqual(clean["meshes"][1]["name"], "silkscreen")
        self.assertEqual(clean["extras"], {"mask": "Green", "missing": ["U2"]})
        for bad in (b"", scene[:-1], scene[:-len(payload)] + bytes(len(payload))):
            with self.assertRaises(ValueError):
                live_scene.scene_data(bad, set(), None)


if __name__ == "__main__":
    unittest.main()
