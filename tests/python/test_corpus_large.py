# SPDX-License-Identifier: AGPL-3.0-or-later
"""The public large boards use their own source licences and checksums."""

import hashlib
import json
from pathlib import Path
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import corpus  # noqa: E402

LARGE = ROOT / "bench/corpus/large"


class LargeCorpusTest(unittest.TestCase):
    def test_inventory(self):
        manifest = corpus.load(LARGE)
        self.assertFalse(manifest["synthetic"])
        files = corpus.find_boards(LARGE)
        self.assertEqual(files, [b["file"] for b in manifest["boards"]])
        self.assertTrue(6 <= len(files) <= 8)
        corpus.check_large_sources(LARGE, files)
        sources = json.loads((LARGE / "large-sources.json").read_text(encoding="utf-8"))
        readme = (LARGE / "README.md").read_text(encoding="utf-8")
        expected = {"README.md", "large-sources.json", "corpus.json"}
        for b in manifest["boards"]:
            rel = b["file"]
            row = sources[rel]
            self.assertRegex(row["net_classes_sha256"], r"^[0-9a-f]{64}$")
            self.assertIn(row["source"] + "/tree/" + row["commit"], readme)
            self.assertIn(row["copyright"], readme)
            self.assertGreaterEqual(b["layers"], 6)
            self.assertFalse(b["keep_pours"])
            self.assertGreater(row["connections"], 0)
            cols, rows = row["grid_columns"], row["grid_rows"]
            self.assertGreater(min(cols, rows), 0)
            self.assertIn(f"| {Path(rel).parent.name} | {row['connections']:,} | {b['layers']} | "
                          f"{cols:,} | {rows:,} | {cols * rows * b['layers']:,} |", readme)
            expected.update((Path(rel).parent / name).as_posix() for name in row["sha256"])
        self.assertEqual(expected, {f.relative_to(LARGE).as_posix() for f in LARGE.rglob("*") if f.is_file()})


class LargeClassTest(unittest.TestCase):
    def test_ddr4_has_no_assignment_but_keeps_clearance_floor(self):
        import kicad_roundtrip as rt

        board, = (LARGE / "rdimm-ddr4-tester").glob("*.kicad_pcb")
        settings = json.loads(board.with_suffix(".kicad_pro").read_text(encoding="utf-8"))["net_settings"]
        self.assertIsNone(settings["netclass_assignments"])
        self.assertEqual(settings["netclass_patterns"], [])
        classes = {c["name"]: c["clearance"] for c in settings["classes"]}
        self.assertEqual(classes["Default"], 0.09)
        self.assertEqual(classes["40Ohm-se_DQ"], 0.1)
        args = rt.project_rules(str(board))
        self.assertIn(("--class-clearance-um", "40Ohm-se_DQ=100.0"), list(zip(args[::2], args[1::2])))

    def test_lost_class_or_clearance(self):
        text = ('(pcb example (unit um) (network (net HR_DQ0) (net "other net") '
                '(class kicad_default "other net" (rule (clearance 90))) '
                '(class "40Ohm-se_DQ" HR_DQ0 (rule (clearance 100)))))')
        expected = {"HR_DQ0": ("40Ohm-se_DQ", 100000), "other net": ("Default", 90000)}
        corpus.check_classes("example", expected, corpus.dsn_classes(text), "DSN")
        for changed in (text.replace("40Ohm-se_DQ", "kicad_default"), text.replace("100", "90"),
                        text.replace("(net HR_DQ0)", "").replace(" HR_DQ0 ", " ")):
            with self.assertRaisesRegex(ValueError, "DSN changed 'HR_DQ0'"):
                corpus.check_classes("example", expected, corpus.dsn_classes(changed), "DSN")
        for changed in (text.replace(" HR_DQ0 (rule", " (rule"), text.replace(" HR_DQ0 (rule", " HR_DQ0 HR_DQ0 (rule"),
                        text.replace("unit um", "unit mm"), text.replace("(clearance 100)", "")):
            with self.assertRaises(ValueError):
                corpus.dsn_classes(changed)


class LargeRuleTest(unittest.TestCase):
    def test_pinned_preferences_and_minima(self):
        import kicad_roundtrip as rt
        from collections import Counter

        preferences = Counter()
        minima = []
        for board in corpus.load(LARGE)["boards"]:
            path = (LARGE / board["file"]).with_suffix(".kicad_dru")
            floors, notes = rt.custom_rule_floors(path)
            self.assertEqual((floors, notes), (board["rule_floors"], board["rule_notes"]))
            counts, _ = corpus.large_rule_summary(path, {})
            self.assertEqual(sum(counts.values()), len(notes))
            preferences.update(counts)
            if not path.exists():
                continue
            index = 0
            for rule in corpus._children(corpus.sexpr_parse(path.read_text(encoding="utf-8")), "rule"):
                for con in corpus._children(rule, "constraint"):
                    if corpus._children(con, "min"):
                        [minimum] = corpus._children(con, "min")
                        minima.append((path.parent.name, con[1], minimum[1]))
                    else:
                        self.assertEqual([v[0] for v in con[2:]], ["opt"])
                        self.assertTrue(notes[index].startswith(f"rule '{rule[1]}': {con[1]} "))
                        index += 1
        self.assertEqual(preferences, {"track_width": 66, "clearance": 58, "diff_pair_gap": 47})
        self.assertCountEqual(minima, [("jetson-agx-thor-baseboard", "clearance", "1mm")]
                              + [("rdimm-ddr4-tester", "clearance", "0.1mm")] * 4)

    def test_candidate_classes_and_courtyards(self):
        cases = [
            ("jetson-agx-thor-baseboard", ["85Ohm-diff_DP,Default", "90Ohm-diff_CSI,Default"],
             {"layer only": 8}),
            ("kintex-410t-devboard", ["100Ohm-diff", "85Ohm-diff_PCIe", "90Ohm-diff"],
             {"inside": 9, "outside": 15, "layer only": 3, "no class match": 14}),
            ("rdimm-ddr4-tester", ["Default"], {"no class match": 68}),
            ("rdimm-ddr5-tester", ["50Ohm-se", "85Ohm-diff_PCIe", "100Ohm-diff",
                                   "80Ohm-diff_DQS", "40Ohm-se_DQ"],
             {"layer only": 23, "inside": 6, "no class match": 3}),
        ]
        for folder, classes, expected in cases:
            with self.subTest(folder=folder):
                path, = (LARGE / folder).glob("*.kicad_dru")
                assignments = {i: (name, 100000) for i, name in enumerate(classes)}
                self.assertEqual(corpus.large_rule_summary(path, assignments)[1], expected)

    def test_large_series_cannot_run(self):
        with self.assertRaisesRegex(ValueError, "PolarFire drill and Jetson zone scope"):
            corpus.for_bench(LARGE)

    def test_jetson_uses_the_net_name_for_the_usb_exception(self):
        assignments = {"/CAM": ("85Ohm-diff_USB_SS,Default", 100000),
                       "/usb/CLK": ("90Ohm-diff_CSI,Default", 100000),
                       "/OTHER": ("Default", 100000)}
        self.assertEqual(corpus.jetson_scope(assignments), ({"/CAM"}, {"/usb/CLK"}))

    def test_polarfire_through_drill(self):
        project, = (LARGE / "polarfire-som").glob("*.kicad_pro")
        settings = json.loads(project.read_text(encoding="utf-8"))
        layers = " ".join(f"(layer L{i})" for i in range(14))
        pads = " ".join(f"(shape (circle L{i} 450))" for i in range(14))
        text = (f'(pcb example (unit um) (structure {layers} (via "Via[0-13]_450:100_um")) '
                f'(library (padstack "Via[0-13]_450:100_um" {pads})) '
                '(network (class kicad_default (circuit (use_via "Via[0-13]_450:100_um")))))')

        def check(dsn):
            return corpus.large_drill_check(corpus._dsn_board(dsn), 14, settings)

        with self.assertRaisesRegex(ValueError, "100 um is below the project minimum 150 um"):
            check(text)
        valid = text.replace(":100", ":150")
        self.assertIn("pad 450 um, ring 150 um", check(valid))
        self.assertIn("ring 100 um", check(valid.replace("450", "350")))
        with self.assertRaisesRegex(ValueError, "pad diameter"):
            check(valid.replace("450", "349"))
        with self.assertRaisesRegex(ValueError, "annular ring"):
            check(valid.replace(":150", ":251"))
        for bad in (valid.replace("L7 450", "L7 349"), valid.replace("L7 450", "L8 450"),
                    valid.replace("(shape (circle L7 450))", ""), valid.replace("L7 450", "L7 450 1 0"),
                    valid.replace("circle L7", "rect L7"), valid.replace("layer L7", "layer L8")):
            with self.assertRaisesRegex(ValueError, "via pads"):
                check(bad)
        with self.assertRaisesRegex(ValueError, "class kicad_default"):
            check(text.replace(":100", ":150", 1))
        for bad in (text.replace("0-13", "0-1"), text.replace(":100", ":?"),
                    text.replace("use_via", "missing"), text.replace("class ", "not_class ")):
            with self.assertRaises(ValueError):
                check(bad)


class LargeCorpusValidationTest(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.project = self.root / "example"
        self.project.mkdir()
        self.licence = self.project / "LICENSE"
        self.licence.write_bytes((LARGE / "polarfire-som/LICENSE").read_bytes())
        (self.project / "test.kicad_pcb").write_bytes(b"(kicad_pcb)")
        (self.project / "test.kicad_pro").write_bytes(b"{}")
        self.record = {"licence": "Apache-2.0", "source": "https://github.com/antmicro/example",
                       "commit": "a" * 40, "sha256": {f.name: hashlib.sha256(f.read_bytes()).hexdigest()
                                                       for f in self.project.iterdir()}}
        self.save_record()

    def save_record(self):
        (self.root / "large-sources.json").write_text(
            json.dumps({"example/test.kicad_pcb": self.record}), encoding="utf-8")

    def test_missing_licence_blocks_manifest_and_bench(self):
        corpus.write(self.root, corpus.build(self.root))
        self.licence.unlink()
        for func in (corpus.build, corpus.for_bench):
            with self.assertRaisesRegex(ValueError, "licence"):
                func(self.root)

    def test_disallowed_licences(self):
        for label in ("GPL-3.0", "CC-BY-SA-4.0", "CERN-OHL-S-2.0", "CERN-OHL-W-2.0", ""):
            self.record["licence"] = label
            self.save_record()
            with self.subTest(label=label), self.assertRaisesRegex(ValueError, "licence"):
                corpus.build(self.root)

    def test_substitute_text_even_with_updated_checksum(self):
        self.licence.write_bytes(b"Apache-2.0 header only")
        self.record["sha256"]["LICENSE"] = hashlib.sha256(self.licence.read_bytes()).hexdigest()
        self.save_record()
        with self.assertRaisesRegex(ValueError, "licence"):
            corpus.build(self.root)

    def test_changed_board_or_project(self):
        for name in ("test.kicad_pcb", "test.kicad_pro"):
            path = self.project / name
            original = path.read_bytes()
            path.write_bytes(original + b" ")
            with self.subTest(name=name), self.assertRaisesRegex(ValueError, "SHA-256"):
                corpus.for_bench(self.root)
            path.write_bytes(original)

    def test_unlisted_rules_and_boards(self):
        rules = self.project / "test.kicad_dru"
        rules.touch()
        with self.assertRaisesRegex(ValueError, "checksums"):
            corpus.build(self.root)
        rules.unlink()
        (self.project / "new.kicad_pcb").touch()
        with self.assertRaisesRegex(ValueError, "list each"):
            corpus.build(self.root)

    def test_unpinned(self):
        self.record["commit"] = "main"
        self.save_record()
        with self.assertRaisesRegex(ValueError, "commit"):
            corpus.build(self.root)

    def test_source_must_match_project(self):
        self.record["source"] = "https://github.com/antmicro/another-project"
        self.save_record()
        with self.assertRaisesRegex(ValueError, "source"):
            corpus.build(self.root)

    def test_reject_malformed_record(self):
        self.record = []
        self.save_record()
        with self.assertRaisesRegex(ValueError, "source record"):
            corpus.build(self.root)
