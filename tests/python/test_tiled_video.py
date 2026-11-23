# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Item 31 input preparation. The KiCad integration case also runs on demand on the full demo."""
from collections import Counter
import hashlib
import json
import os
from pathlib import Path
import re
import sys
import tempfile
import unittest
from unittest import mock
import uuid

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import corpus
import kicad_roundtrip as kr
import tiled_video as tiled


# Changing these boards changes the benchmark series. Keep the KiCad and generator inputs
# identifiable even when a later change would still pass the pad and connectivity checks.
BOARD_SHA256 = {
    2: "8a9a8f63f839b836aaa5b7a1f5262d8590caa37b9d64f67826bc6be114d084af",
    4: "f134fea09456239d81f3cf0e770979dc66b336e22fa902906ce2a03a53261349",
    8: "a5960e6a84aa336b0d17e7ae2c4f24459399739bfc385e2554b934366fea69cb",
    16: "7a393e78e27a03334fb4b72175682773cb3b176478214034c7e81510f80ea35f",
}


def children(node, tag):
    return [child for child in node if isinstance(child, list) and child[0] == tag]


def digests(root):
    return {path.relative_to(root): hashlib.sha256(path.read_bytes()).hexdigest()
            for path in root.rglob("*") if path.is_file()}


class TiledVideo(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.demo = self.root / "demo"
        self.demo.mkdir()
        # Original test shapes. A fractional origin, rotation, local pin, bus pin and
        # copper text exercise the transformations without shipping any demo objects.
        parts = ['(kicad_pcb', '\t(layers (0 "F.Cu" signal) (2 "B.Cu" signal))']
        for i, ref in enumerate(("BUS1", "U11")):
            parts.extend(['\t(footprint "fixture"', f'\t\t(at {2+i}.5 -1.25 90)',
                          f'\t\t(uuid "{uuid.UUID(int=i+1)}")',
                          f'\t\t(property "Reference" "{ref}")', '\t\t(path "/unit")',
                          '\t\t(pad "1" smd rect (at 0 0) (net "/buspci.sch/P_AD0"))',
                          '\t\t(pad "2" smd rect (at 1 -0.25) (net "+3.3V"))',
                          '\t\t(pad "3" smd rect (at 2 0))', '\t)'])
        parts.extend(['\t(gr_line (start 0 -3.5) (end 10 4.5) (layer "Edge.Cuts"))',
                      '\t(gr_text "copper"', '\t\t(at 4 -1 45)', '\t\t(layer "B.Cu"))',
                      '\t(segment (net "+3.3V"))', '\t(via (net "+3.3V"))',
                      '\t(zone (net "+3.3V"))', ')'])
        board = "\n".join(parts) + "\n"
        project = json.dumps({"meta": {}, "board": {"design_settings": {"rules": {"min_clearance": 0.13}}},
                              "net_settings": {"classes": [{"name": "pwr", "track_width": 0.3}],
                                               "netclass_patterns": [{"netclass": "pwr", "pattern": "+3.3V"}]}})
        inputs = {"video.kicad_pcb": board, "video.kicad_pro": project}
        for name, value in inputs.items():
            (self.demo / name).write_bytes(value.replace("\n", "\r\n").encode())
        pins = {name: hashlib.sha256(value.encode()).hexdigest() for name, value in inputs.items()}
        pin_patch = mock.patch.object(tiled, "PINS", pins)
        pin_patch.start()
        self.addCleanup(pin_patch.stop)

    def test_layout_nets_rules_and_repeatability(self):
        out = self.root / "first"
        tiled.main([str(self.demo), str(out)])
        second = self.root / "second"
        tiled.generate(self.demo, second)
        self.assertEqual(digests(out), digests(second))
        manifest = corpus.for_bench(out)
        self.assertTrue(manifest["synthetic"])
        self.assertIn("synthetic-tiled-video", manifest["source"])
        self.assertEqual(len(manifest["boards"]), 4)
        for count, cols in ((2, 1), (4, 2), (8, 2), (16, 4)):
            with self.subTest(count=count):
                path = out / f"video-{count}x" / f"video-{count}x.kicad_pcb"
                board, = kr.sexpr_parse(path.read_text())
                footprints = children(board, "footprint")
                texts = children(board, "gr_text")
                self.assertEqual(len(footprints), 2 * count)
                self.assertEqual(len(texts), count)
                self.assertEqual(len({children(f, "uuid")[0][1] for f in footprints}), 2 * count)
                self.assertFalse(any(children(board, tag) for tag in ("zone", "segment", "via", "gr_line")))
                outline, = children(board, "gr_rect")
                self.assertEqual(children(outline, "start")[0][1:], ["0", "-3.5"])
                self.assertEqual([float(v) for v in children(outline, "end")[0][1:]],
                                 [12 * cols - 2, 10 * (count // cols) - 5.5])
                for tile in range(count):
                    row, col = divmod(tile, cols)
                    x = 12 * (col if row % 2 == 0 else cols - 1 - col)
                    y = 10 * row
                    self.assertEqual([float(v) for v in children(texts[tile], "at")[0][1:]],
                                     [4 + x, -1 + y, 45])
                    for j, ref in enumerate(("BUS1", "U11")):
                        fp = footprints[2 * tile + j]
                        self.assertFalse(children(fp, "path"))
                        self.assertEqual(children(fp, "property")[0][2], f"T{tile+1:02}_{ref}")
                        self.assertEqual([float(v) for v in children(fp, "at")[0][1:]],
                                         [2.5 + j + x, -1.25 + y, 90])
                        bus, local, empty = children(fp, "pad")
                        owner = (tile + 1) % count if j == 0 else tile
                        self.assertEqual(children(bus, "net")[0][1], f"T{owner+1:02}_/buspci.sch/P_AD0")
                        self.assertEqual(children(local, "net")[0][1], f"T{tile+1:02}_+3.3V")
                        self.assertEqual(children(local, "at")[0][1:], ["1", "-0.25"])
                        self.assertFalse(children(empty, "net"))
                project = json.loads(path.with_suffix(".kicad_pro").read_bytes())
                self.assertEqual(project["meta"]["filename"], f"video-{count}x.kicad_pro")
                self.assertEqual(project["board"]["design_settings"]["rules"]["min_clearance"], 0.13)
                self.assertEqual(project["net_settings"]["netclass_patterns"],
                                 [{"netclass": "pwr", "pattern": f"T{i:02}_+3.3V"} for i in range(1, count+1)])

    def test_rejects_changed_inputs_and_existing_output(self):
        out = self.root / "output"
        for name in ("video.kicad_pcb", "video.kicad_pro", "video.kicad_dru"):
            path = self.demo / name
            original = path.read_bytes() if path.exists() else None
            path.write_bytes(b"changed")
            with self.assertRaisesRegex(ValueError, name):
                tiled.generate(self.demo, out)
            self.assertFalse(out.exists())
            if original is not None:
                path.write_bytes(original)
        out.mkdir()
        with self.assertRaisesRegex(ValueError, "already exists"):
            tiled.generate(self.demo, out)


@unittest.skipUnless(os.environ.get("TILED_VIDEO_DEMO"), "set TILED_VIDEO_DEMO to run the installed video demo")
class PinnedVideo(unittest.TestCase):
    def test_all_sizes_in_kicad(self):
        import pcbnew
        demo = Path(os.environ["TILED_VIDEO_DEMO"])
        source = pcbnew.LoadBoard(str(demo / "video.kicad_pcb"))

        def pads(board):
            return Counter((pad.GetParentFootprint().GetReference(), pad.GetNumber(),
                            pad.GetPosition().x, pad.GetPosition().y, pad.GetNetname(),
                            pad.GetNet().GetNetClassName() if pad.GetNetname() else "")
                           for pad in board.GetPads())

        original = pads(source)
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp) / "run1"
            tiled.generate(demo, out)
            second = Path(tmp) / "run2"
            tiled.generate(demo, second)
            fingerprints = digests(out)
            self.assertEqual(fingerprints, digests(second))
            for n, columns in ((2, 1), (4, 2), (8, 2), (16, 4)):
                stem = f"video-{n}x"
                path = out / stem / (stem + ".kicad_pcb")
                self.assertEqual(fingerprints[path.relative_to(out)], BOARD_SHA256[n])
                board = pcbnew.LoadBoard(str(path))
                board.BuildConnectivity()
                self.assertEqual(board.GetConnectivity().GetUnconnectedCount(False), 1458 * n)
                self.assertEqual(kr.off_board_pads(pcbnew, board), [])
                expected = Counter()
                for tile in range(n):
                    row, col = divmod(tile, columns)
                    dx = (col if row % 2 == 0 else columns - 1 - col) * 314039000
                    dy = row * 108680000
                    for (ref, pin, x, y, net, rule), multiplicity in original.items():
                        owner = tile
                        if ref == "BUS1" and re.fullmatch(r"/buspci\.sch/P_AD\d+", net):
                            owner = (tile + 1) % n
                        expected[(f"T{tile+1:02}_{ref}", pin, x + dx, y + dy,
                                  f"T{owner+1:02}_{net}" if net else "", rule)] += multiplicity
                self.assertEqual(pads(board), expected)
                _, dsn = kr.prepare(str(path), str(Path(tmp) / "exports"))
                self.assertGreater(Path(dsn).stat().st_size, 0)


if __name__ == "__main__":
    unittest.main()
