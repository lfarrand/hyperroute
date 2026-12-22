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

    def test_benchmark_copies_and_discloses_only_the_two_reviewed_cases(self):
        from unittest import mock
        manifest = corpus.load(LARGE)
        with mock.patch.object(corpus, "_current_manifest", return_value=manifest):
            entries = corpus.for_bench(LARGE)["boards"]
        for entry in entries:
            board = LARGE / entry["file"]
            project = board.with_suffix(".kicad_pro")
            with corpus.bench_input(str(board), entry) as path:
                if board.parent.name not in ("polarfire-som", "jetson-agx-thor-baseboard"):
                    self.assertEqual(str(board), path)
                    self.assertNotIn("benchmark_rules", entry)
                    continue
                copy = Path(path)
                self.assertNotEqual(board, copy)
                audit = entry["benchmark_rules"]
                self.assertEqual(audit["source_project_sha256"], corpus._sha256(project))
                exported = copy.with_suffix(".kicad_pro")
                self.assertEqual(audit["export_project_sha256"], corpus._sha256(exported))
                self.assertEqual(copy.with_suffix(".kicad_dru").read_bytes(),
                                 board.with_suffix(".kicad_dru").read_bytes())
                expected = json.loads(project.read_text(encoding="utf-8"))
                if board.parent.name == "polarfire-som":
                    for c in expected["net_settings"]["classes"]:
                        self.assertEqual(c["via_drill"] * 1000, audit["source_drill_um"])
                        c["via_drill"] = 0.15
                    self.assertEqual(audit["export_drill_um"], 150)
                    self.assertEqual(audit["export_project_sha256"],
                                     "35d88b8845841ceddaa9cb45dc7aea78065a6733bc09d60b5863ba5d5dfd01b7")
                else:
                    self.assertIn("93 USB", audit["router_scope"])
                    self.assertEqual(audit["clearance_um"], 1000)
                    self.assertEqual(project.read_bytes(), exported.read_bytes())
                self.assertEqual(expected, json.loads(exported.read_text(encoding="utf-8")))
            self.assertFalse(copy.exists())
        corpus.check_large_sources(LARGE, corpus.find_boards(LARGE))
        entries[0]["rule_floors"] = []
        with mock.patch.object(corpus, "_current_manifest", return_value=manifest),              self.assertRaisesRegex(ValueError, "Jetson clearance"):
            corpus.for_bench(LARGE)

    def test_bench_passes_the_copy_and_keeps_the_audit_on_timeout(self):
        from unittest import mock
        import bench
        import io

        manifest = corpus.load(LARGE)
        manifest["boards"] = [b for b in manifest["boards"] if b["board"] == "polarfire-som"]
        paths = []

        def timeout(cmd, limit):
            copy = Path(cmd[cmd.index("run") + 1])
            paths.append(copy)
            self.assertNotEqual(copy, LARGE / manifest["boards"][0]["file"])
            project = json.loads(copy.with_suffix(".kicad_pro").read_text(encoding="utf-8"))
            self.assertEqual({c["via_drill"] for c in project["net_settings"]["classes"]}, {0.15})
            return None, "", ""

        with tempfile.TemporaryDirectory() as work:
            output = Path(work) / "result.json"
            argv = ["bench.py", "--out", work, "--json", str(output), "--boards", str(LARGE),
                    "--router", "hyperroute", "--no-swig", "--", "--threads", "16"]
            with mock.patch.object(corpus, "_current_manifest", return_value=manifest),                  mock.patch.object(bench, "run_tree", side_effect=timeout),                  mock.patch.object(sys, "argv", argv), mock.patch("sys.stdout", new_callable=io.StringIO),                  mock.patch("sys.stderr", new_callable=io.StringIO):
                bench.main()
            row, = json.loads(output.read_text(encoding="utf-8"))
            self.assertEqual(row["error"], "timeout")
            self.assertEqual(row["manifest"]["benchmark_rules"]["export_drill_um"], 150)
            self.assertFalse(paths[0].exists())

    def test_polarfire_rejects_a_different_drill_minimum(self):
        with tempfile.TemporaryDirectory() as work:
            folder = Path(work) / "polarfire-som"
            folder.mkdir()
            board = folder / "example.kicad_pcb"
            board.touch()
            board.with_suffix(".kicad_pro").write_text(json.dumps({
                "net_settings": {"classes": []},
                "board": {"design_settings": {"rules": {"min_through_hole_diameter": 0.2}}}}))
            with self.assertRaisesRegex(ValueError, "PolarFire via"):
                corpus._copy_large_input(board, Path(work))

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


class LargeClassCheckTest(unittest.TestCase):
    """Cover check_large_classes, version matching, rule errors, and CLI dispatch offline."""

    def _make_corpus(self, folder_name="example", board_name="test", drill_um=150,
                     rules_text="", extra_nets=None, write_manifest=True):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        root = Path(temp.name)
        project = root / folder_name
        project.mkdir()
        licence = project / "LICENSE"
        licence.write_bytes((LARGE / "polarfire-som/LICENSE").read_bytes())
        board = project / f"{board_name}.kicad_pcb"
        board.write_text('(kicad_pcb (layers (0 "F.Cu" signal) (2 "B.Cu" signal)))', encoding="utf-8")
        pro = project / f"{board_name}.kicad_pro"
        pro_data = {
            "board": {"design_settings": {"rules": {
                "min_through_hole_diameter": 0.15,
                "min_via_diameter": 0.35,
                "min_via_annular_width": 0.10,
            }}},
            "net_settings": {"classes": [
                {"name": "Default", "track_width": 0.1, "clearance": 0.1},
            ]},
        }
        pro.write_text(json.dumps(pro_data), encoding="utf-8")
        if rules_text:
            (project / f"{board_name}.kicad_dru").write_text(rules_text, encoding="utf-8")

        nets = extra_nets if extra_nets is not None else {"N1": ("Default", 100000)}
        net_sha = hashlib.sha256(json.dumps(sorted(nets.items()), separators=(",", ":")).encode()).hexdigest()
        rel = f"{folder_name}/{board_name}.kicad_pcb"
        record = {
            "licence": "Apache-2.0",
            "source": f"https://github.com/antmicro/{folder_name}",
            "commit": "a" * 40,
            "net_classes_sha256": net_sha,
            "sha256": {f.name: hashlib.sha256(f.read_bytes()).hexdigest() for f in project.iterdir()},
        }
        (root / "large-sources.json").write_text(json.dumps({rel: record}), encoding="utf-8")
        if write_manifest:
            corpus.write(root, corpus.build(root))

        via = f"Via[0-1]_450:{drill_um}_um"
        net_decls = " ".join(f'(net "{n}")' for n in nets)
        by_class = {}
        for net, (cls, clr_nm) in nets.items():
            dsn_cls = "kicad_default" if cls == "Default" else cls
            by_class.setdefault((dsn_cls, clr_nm), []).append(net)
        class_decls = " ".join(
            f'(class "{cls}" {" ".join(json.dumps(n) for n in ns)} '
            f'(circuit (use_via "{via}")) (rule (clearance {clr_nm / 1000:g})))'
            for (cls, clr_nm), ns in by_class.items()
        )
        dsn = (
            f'(pcb "{board_name}.dsn" (unit um) '
            f'(structure (layer F.Cu) (layer B.Cu) (via "{via}")) '
            f'(library (padstack "{via}" (shape (circle F.Cu 450)) (shape (circle B.Cu 450)))) '
            f'(network {net_decls} {class_decls}))'
        )
        return root, rel, nets, dsn

    def _fake_pcbnew(self, nets, version="10.0.9-10.0.9~ubuntu24.04.1"):
        class FakeClass:
            def __init__(self, clearance):
                self._clearance = clearance

            def GetClearance(self):
                return self._clearance

        class FakeNet:
            def __init__(self, name, cls, clearance):
                self._name = name
                self._cls = cls
                self._clearance = clearance

            def GetNetname(self):
                return self._name

            def GetNetClassName(self):
                return self._cls

            def GetNetClassSlow(self):
                return FakeClass(self._clearance)

        class FakeBoard:
            def GetNetsByNetcode(self):
                items = {0: FakeNet("", "Default", 100000)}
                for idx, (name, (cls, clearance)) in enumerate(nets.items(), start=1):
                    items[idx] = FakeNet(name, cls, clearance)
                return items

        class FakePcbnew:
            @staticmethod
            def GetBuildVersion():
                return version

            @staticmethod
            def LoadBoard(_path):
                return FakeBoard()

        return FakePcbnew

    def test_kicad_version_matcher(self):
        self.assertTrue(corpus._is_kicad_10_0_9("10.0.9"))
        self.assertTrue(corpus._is_kicad_10_0_9("10.0.9-10.0.9~ubuntu24.04.1"))
        for wrong in ("10.0.8", "10.0.90", "11.0.0", ""):
            self.assertFalse(corpus._is_kicad_10_0_9(wrong), wrong)

    def test_large_rule_summary_rejects_unexpected_condition_and_constraint(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        dru = Path(temp.name) / "bad.kicad_dru"
        dru.write_text('(version 1) (rule "r1" (condition "A.Layer == \'F.Cu\'") '
                       '(constraint track_width (opt 0.1mm)))', encoding="utf-8")
        with self.assertRaisesRegex(ValueError, "review the condition for r1"):
            corpus.large_rule_summary(dru, {})

        dru.write_text('(version 1) (rule "r2" (condition "A.NetClass == \'Default\'") '
                       '(constraint via_diameter (opt 0.45mm)))', encoding="utf-8")
        with self.assertRaisesRegex(ValueError, "review the constraint for r2"):
            corpus.large_rule_summary(dru, {"N1": ("Default", 100000)})

    def test_check_large_classes_guards_and_happy_path(self):
        from unittest import mock
        import io
        import kicad_roundtrip as rt

        with mock.patch.object(rt, "use_no_swig", return_value=True):
            with self.assertRaisesRegex(ValueError, "use KiCad 10.0.9 with pcbnew"):
                corpus.check_large_classes()

        with mock.patch.object(rt, "use_no_swig", return_value=False), \
             mock.patch.object(rt, "_pcbnew", side_effect=ImportError("no pcbnew")):
            with self.assertRaisesRegex(ValueError, "cannot load pcbnew"):
                corpus.check_large_classes()

        with mock.patch.object(rt, "use_no_swig", return_value=False), \
             mock.patch.object(rt, "_pcbnew", return_value=self._fake_pcbnew({}, version="10.0.8")):
            with self.assertRaisesRegex(ValueError, "use KiCad 10.0.9 with pcbnew"):
                corpus.check_large_classes()

        root, _, nets, dsn = self._make_corpus(
            rules_text='(version 1) (rule "pref" (condition "A.NetClass == \'Default\'") '
                       '(constraint track_width (opt 0.1mm)))'
        )
        fake_pcb = self._fake_pcbnew(nets)

        def fake_prepare(src, out_dir):
            out = Path(out_dir)
            out.mkdir(parents=True, exist_ok=True)
            stripped = out / Path(src).name
            stripped.write_bytes(Path(src).read_bytes())
            rt.copy_project_rules(src, str(stripped))
            dsn_path = out / "out.dsn"
            dsn_path.write_text(dsn, encoding="utf-8")
            return str(stripped), str(dsn_path)

        with mock.patch.object(rt, "use_no_swig", return_value=False), \
             mock.patch.object(rt, "_pcbnew", return_value=fake_pcb), \
             mock.patch.object(rt, "prepare", side_effect=fake_prepare), \
             mock.patch("sys.stdout", new_callable=io.StringIO):
            corpus.check_large_classes(check_rules=False, root=root)
            corpus.check_large_classes(check_rules=True, root=root)

    def test_check_large_classes_detects_mismatches_and_collects_failures(self):
        from unittest import mock
        import io
        import kicad_roundtrip as rt

        # Missing manifest fails before loading boards.
        root_no_man, _, nets_nm, _ = self._make_corpus(write_manifest=False)
        with mock.patch.object(rt, "use_no_swig", return_value=False), \
             mock.patch.object(rt, "_pcbnew", return_value=self._fake_pcbnew(nets_nm)):
            with self.assertRaisesRegex(ValueError, "manifest must list all projects"):
                corpus.check_large_classes(root=root_no_man)

        # net_classes_sha256 mismatch.
        root_bad, _, nets_bad, dsn_bad = self._make_corpus()
        with mock.patch.object(rt, "use_no_swig", return_value=False), \
             mock.patch.object(rt, "_pcbnew",
                               return_value=self._fake_pcbnew({"N1": ("Default", 200000)})):
            with self.assertRaisesRegex(ValueError, "KiCad class assignments or clearances changed"):
                corpus.check_large_classes(root=root_bad)

        def make_prepare(dsn_text):
            def _prep(src, out_dir):
                out = Path(out_dir)
                out.mkdir(parents=True, exist_ok=True)
                stripped = out / Path(src).name
                stripped.write_bytes(Path(src).read_bytes())
                rt.copy_project_rules(src, str(stripped))
                dsn_path = out / "out.dsn"
                dsn_path.write_text(dsn_text, encoding="utf-8")
                return str(stripped), str(dsn_path)
            return _prep

        # same_project_rules False.
        with mock.patch.object(rt, "use_no_swig", return_value=False), \
             mock.patch.object(rt, "_pcbnew", return_value=self._fake_pcbnew(nets_bad)), \
             mock.patch.object(rt, "prepare", side_effect=make_prepare(dsn_bad)), \
             mock.patch.object(rt, "same_project_rules", return_value=False):
            with self.assertRaisesRegex(ValueError, "project or custom rules changed"):
                corpus.check_large_classes(root=root_bad)

        # Class floor mismatch.
        with mock.patch.object(rt, "use_no_swig", return_value=False), \
             mock.patch.object(rt, "_pcbnew", return_value=self._fake_pcbnew(nets_bad)), \
             mock.patch.object(rt, "prepare", side_effect=make_prepare(dsn_bad)), \
             mock.patch.object(rt, "project_rules", return_value=["--class-clearance-um", "X=500.0"]):
            with self.assertRaisesRegex(ValueError, "class floors changed"):
                corpus.check_large_classes(root=root_bad)

        # Custom rule notes mismatch under check_rules=True.
        def inject_note(_board, notes=None):
            if notes is not None:
                notes.append("unexpected note")
            return []

        with mock.patch.object(rt, "use_no_swig", return_value=False), \
             mock.patch.object(rt, "_pcbnew", return_value=self._fake_pcbnew(nets_bad)), \
             mock.patch.object(rt, "prepare", side_effect=make_prepare(dsn_bad)), \
             mock.patch.object(rt, "project_rules", side_effect=inject_note), \
             mock.patch("sys.stdout", new_callable=io.StringIO):
            with self.assertRaisesRegex(ValueError, "custom rule notes changed"):
                corpus.check_large_classes(check_rules=True, root=root_bad)

        # Jetson scope failure and PolarFire drill failure collected in failures.
        root_j, _, nets_j, dsn_j = self._make_corpus(
            folder_name="jetson-agx-thor-baseboard",
            board_name="jetson-agx-thor-baseboard",
            drill_um=100,
            extra_nets={
                "PCIE_P": ("85Ohm-diff_PCIE", 100000),
                "USB_P": ("90Ohm-diff_USB", 100000),
            },
        )
        with mock.patch.object(rt, "use_no_swig", return_value=False), \
             mock.patch.object(rt, "_pcbnew", return_value=self._fake_pcbnew(nets_j)), \
             mock.patch.object(rt, "prepare", side_effect=make_prepare(dsn_j)), \
             mock.patch("sys.stdout", new_callable=io.StringIO):
            with self.assertRaises(ValueError) as ctx:
                corpus.check_large_classes(check_rules=True, root=root_j)
        msg = str(ctx.exception)
        self.assertIn("covers 1 non-USB nets and 1 excluded USB nets", msg)
        self.assertIn("drill 100 um is below the project minimum 150 um", msg)

    def test_main_dispatches_large_check_subcommands(self):
        from unittest import mock
        import io

        with mock.patch.object(corpus, "check_large_classes") as check:
            self.assertEqual(corpus.main(["check-large-classes"]), 0)
            check.assert_called_once_with(check_rules=False)
        with mock.patch.object(corpus, "check_large_classes") as check:
            self.assertEqual(corpus.main(["check-large-rules"]), 0)
            check.assert_called_once_with(check_rules=True)
        with mock.patch.object(corpus, "check_large_classes", side_effect=ValueError("blocked")), \
             mock.patch("sys.stderr", new_callable=io.StringIO) as err:
            self.assertEqual(corpus.main(["check-large-rules"]), 1)
        self.assertIn("corpus: blocked", err.getvalue())


if __name__ == "__main__":
    unittest.main()
