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
