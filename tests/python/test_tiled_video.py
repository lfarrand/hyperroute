# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Item 31 input preparation. The KiCad integration case also runs on demand on the full demo."""
from collections import Counter
from copy import deepcopy
from decimal import Decimal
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
from session_copper import tree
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


class ExportChecks(unittest.TestCase):
    def assert_project_rules(self, path, source, tiles):
        expected = deepcopy(source)
        expected["meta"]["filename"] = path.name
        expected["net_settings"]["netclass_patterns"] = [
            dict(rule, pattern=f"T{i:02}_{rule['pattern']}")
            for i in range(1, tiles + 1) for rule in source["net_settings"]["netclass_patterns"]
        ]
        self.assertEqual(json.loads(path.read_bytes()), expected)

    def assert_dsn_matches(self, text, pads, source):
        # pads is the independently tiled expectation from the original KiCad board.
        endpoints = Counter()
        members = {}
        for (ref, pin, _x, _y, net, cls), count in pads.items():
            if net:
                endpoints[net, f"{ref}-{pin}"] += count
                members.setdefault(cls, set()).add(net)
        expected = {}
        for (net, pin), count in endpoints.items():
            # KiCad gives repeated pad numbers unique DSN ids: 2, 2@1, 2@2, ...
            expected.setdefault(net, Counter()).update([pin] + [f"{pin}@{i}" for i in range(1, count)])

        board, = tree(text)
        self.assertEqual(children(board, "unit"), [["unit", "um"]])
        structure, = children(board, "structure")
        layers = [layer[1] for layer in children(structure, "layer")]
        available_vias, = children(structure, "via")
        library, = children(board, "library")
        network, = children(board, "network")
        nets = children(network, "net")
        self.assertCountEqual([net[1] for net in nets], expected.keys())
        for _, name, *body in nets:
            pins, = children(body, "pins")
            self.assertEqual(Counter(pins[1:]), expected[name], name)

        classes = {c["name"]: c for c in source["net_settings"]["classes"]}
        exported = children(network, "class")
        names = ["Default" if c[1] == "kicad_default" else c[1] for c in exported]
        self.assertCountEqual(names, classes.keys())
        for name, entry in zip(names, exported):
            self.assertCountEqual([v for v in entry[2:] if isinstance(v, str)], members[name])
            cls = classes[name]
            rule, = children(entry, "rule")
            for tag, field in (("width", "track_width"), ("clearance", "clearance")):
                value, = children(rule, tag)
                self.assertEqual(Decimal(value[1]), Decimal(str(cls[field])) * 1000, (name, tag))
            circuit, = children(entry, "circuit")
            diameter = Decimal(str(cls["via_diameter"])) * 1000
            drill = Decimal(str(cls["via_drill"])) * 1000
            via = f"Via[0-3]_{diameter:.0f}:{drill:.0f}_um"
            self.assertEqual(children(circuit, "use_via"), [["use_via", via]], name)
            self.assertIn(via, available_vias[1:])
            stack, = [s for s in children(library, "padstack") if s[1] == via]
            circles = [circle for shape in children(stack, "shape") for circle in children(shape, "circle")]
            self.assertCountEqual([(c[1], Decimal(c[2])) for c in circles],
                                  [(layer, diameter) for layer in layers], name)


class TiledVideo(ExportChecks):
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
        project = json.dumps({"meta": {}, "board": {"design_settings": {"rules": {"min_clearance": 0.13,
                                                                                  "min_via_annular_width": 0.05}}},
                              "net_settings": {"classes": [{"name": "pwr", "track_width": 0.25}],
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
                source = json.loads((self.demo / "video.kicad_pro").read_bytes())
                self.assert_project_rules(path.with_suffix(".kicad_pro"), source, count)

    def test_changed_project_rules_fail(self):
        source = json.loads((self.demo / "video.kicad_pro").read_bytes())
        out = self.root / "generated"
        tiled.generate(self.demo, out)
        path = out / "video-2x" / "video-2x.kicad_pro"
        project = json.loads(path.read_bytes())
        self.assert_project_rules(path, source, 2)
        for field in ("track_width", "min_via_annular_width"):
            with self.subTest(field=field):
                changed = deepcopy(project)
                if field == "track_width":
                    changed["net_settings"]["classes"][0][field] = 0.45
                else:
                    changed["board"]["design_settings"]["rules"][field] = 0
                path.write_text(json.dumps(changed), encoding="utf-8")
                with self.assertRaises(AssertionError):
                    self.assert_project_rules(path, source, 2)

    def test_dsn_rejects_swapped_endpoints_and_rule_changes(self):
        pads = Counter({
            ("T01_BUS1", "A58", 0, 0, "T02_AD0", "pwr"): 1,
            ("T02_U11", "56", 0, 0, "T02_AD0", "pwr"): 1,
            ("T02_BUS1", "A58", 0, 0, "T01_AD0", "pwr"): 1,
            ("T01_U11", "56", 0, 0, "T01_AD0", "pwr"): 1,
            ("T01_P1", "2", 0, 0, "T01_GND", "pwr"): 2,
        })
        source = {"net_settings": {"classes": [{"name": "pwr", "track_width": 0.25, "clearance": 0.2,
                                                "via_diameter": 0.8, "via_drill": 0.4}]}}
        dsn = """(pcb fixture (unit um)
            (structure (layer F.Cu) (layer In1.Cu) (layer In2.Cu) (layer B.Cu) (via "Via[0-3]_800:400_um"))
            (library (padstack "Via[0-3]_800:400_um" (shape (circle F.Cu 800)) (shape (circle In1.Cu 800))
                (shape (circle In2.Cu 800)) (shape (circle B.Cu 800))))
            (network
            (net T02_AD0 (pins T01_BUS1-A58 T02_U11-56))
            (net T01_AD0 (pins T02_BUS1-A58 T01_U11-56))
            (net T01_GND (pins T01_P1-2 T01_P1-2@1))
            (class pwr T01_AD0 T02_AD0 T01_GND (circuit (use_via "Via[0-3]_800:400_um"))
                (rule (width 250) (clearance 200)))))"""
        self.assert_dsn_matches(dsn, pads, source)
        swap = {"T01_U11-56": "T02_U11-56", "T02_U11-56": "T01_U11-56"}
        changed = re.sub(r"T0[12]_U11-56", lambda m: swap[m[0]], dsn)
        self.assertEqual(len(changed.encode()), len(dsn.encode()))
        for mutation in (changed, dsn.replace("2@1", "2@2"), dsn.replace("width 250", "width 450"),
                         dsn.replace("clearance 200", "clearance 100"), dsn.replace("800:400", "889:400"),
                         dsn.replace("circle B.Cu 800", "circle B.Cu 700")):
            with self.subTest(mutation=mutation), self.assertRaises(AssertionError):
                self.assert_dsn_matches(mutation, pads, source)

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
class PinnedVideo(ExportChecks):
    def test_all_sizes_in_kicad(self):
        import pcbnew
        demo = Path(os.environ["TILED_VIDEO_DEMO"])
        source = pcbnew.LoadBoard(str(demo / "video.kicad_pcb"))
        source_project = json.loads((demo / "video.kicad_pro").read_bytes())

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
                self.assert_project_rules(path.with_suffix(".kicad_pro"), source_project, n)
                _, dsn = kr.prepare(str(path), str(Path(tmp) / "exports"))
                self.assert_dsn_matches(Path(dsn).read_text(encoding="utf-8"), expected, source_project)


if __name__ == "__main__":
    unittest.main()
