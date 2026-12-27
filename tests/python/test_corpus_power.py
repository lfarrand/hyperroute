# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Item 255. Check the original power boards and their public records."""

from copy import deepcopy
import json
from pathlib import Path
import shutil
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import corpus  # noqa: E402

POWER = ROOT / "bench/corpus/power"


class PowerCorpusTest(unittest.TestCase):
    def test_public_inputs_and_original_drc(self):
        manifest = corpus.load(POWER)
        self.assertEqual(corpus.for_bench(POWER), manifest)
        self.assertFalse(manifest["synthetic"])
        expected = {"moteus_c1": (4, 51, 20, 18, 40, 0), "moteus_r5": (4, 34, 100, 5, 35, 61),
                    "moteus_x1": (6, 54, 120, 3, 45, 5)}
        self.assertEqual([b["board"] for b in manifest["boards"]], sorted(expected))
        inventory = {"README.md", "LICENSE", "corpus.json"}
        for board in manifest["boards"]:
            record = board["power"]
            path = Path(board["file"])
            self.assertTrue(board["keep_pours"])
            self.assertEqual(manifest["source"], "https://github.com/mjbots/moteus/tree/" + record["commit"])
            self.assertEqual(record["license"], "Apache-2.0")
            self.assertEqual(set(record["sha256"]), {"LICENSE", path.as_posix(), path.with_suffix(".kicad_pro").as_posix()})
            inventory.update(record["sha256"])
            self.assertIn("(version " + record["kicad_format"] + ")", (POWER / path).read_text(encoding="utf-8")[:80])
            self.assertFalse(record["custom_creepage_rules"])
            ratings = record["ratings"]
            drc = record["original_drc"]
            self.assertEqual(drc["kicad"], "10.0.9")
            self.assertEqual(drc["unconnected"], 0)
            self.assertFalse(drc["refill_zones"])
            self.assertEqual((board["layers"], ratings["input_v"][1], ratings["phase_peak_a"],
                              sum(drc["errors"].values()), sum(drc["warnings"].values()),
                              sum(drc["excluded_errors"].values()) + sum(drc["excluded_warnings"].values())),
                             expected[board["board"]])
        self.assertEqual(inventory, {p.relative_to(POWER).as_posix() for p in POWER.rglob("*") if p.is_file()})

    def test_first_record_uses_the_designer_copper(self):
        path, = (ROOT / "bench/history/power-boards").glob("0001_*.json")
        run = json.loads(path.read_bytes())
        manifest = corpus.load(POWER)
        self.assertEqual(run["series"], "power-boards")
        self.assertEqual(run["kicad"], "10.0.9")
        self.assertFalse(run["synthetic"])
        self.assertEqual(run["corpus"]["boards"], manifest["boards"])
        rows = run["routers"]["hyperroute"]
        self.assertEqual([r["board"] for r in rows], [b["board"] for b in manifest["boards"]])
        for row in rows:
            self.assertEqual(row["original"]["unconnected"], 0)
            self.assertGreater(row["original"]["track_mm"], 0)
            self.assertGreater(row["designer_parity"]["common_nets"], 0)
            self.assertEqual(row["new_violations"], 0)
            self.assertEqual(row["measure"], "kicad")

    def test_each_field_is_required(self):
        manifest = corpus.load(POWER)
        for i, board in enumerate(manifest["boards"]):
            for section in ((), ("power",), ("power", "ratings"), ("power", "original_drc"), ("power", "sha256")):
                entry = board
                for key in section:
                    entry = entry[key]
                for field in entry:
                    with self.subTest(board=board["board"], section=section, field=field):
                        copy = deepcopy(manifest)
                        target = copy["boards"][i]
                        for key in section:
                            target = target[key]
                        del target[field]
                        with self.assertRaises(ValueError):
                            corpus.check(copy)

    def test_unrelated_folder_can_still_generate_a_manifest(self):
        with tempfile.TemporaryDirectory() as work:
            self.assertEqual(corpus.build(work)["boards"], [])

    def test_wrong_source_and_incomplete_board_list(self):
        manifest = corpus.load(POWER)
        for change in (dict(source=""), dict(synthetic=True), dict(boards=manifest["boards"][:-1])):
            with self.assertRaisesRegex(ValueError, "approved source"):
                corpus.check(dict(manifest, **change))

    def test_copy_cannot_replace_the_reference(self):
        with tempfile.TemporaryDirectory() as work:
            folder = Path(work) / "copy"
            shutil.copytree(POWER, folder)
            manifest = corpus.load(folder)
            board = manifest["boards"][0]
            self.assertEqual(corpus.build(folder), manifest)
            (folder / corpus.MANIFEST).unlink()
            with self.assertRaisesRegex(ValueError, "needs its manifest"):
                corpus.build(folder)
            corpus.write(folder, manifest)
            with self.assertRaisesRegex(ValueError, "changed power record"):
                corpus.build(folder, old=manifest, keep_pours=[])
            rules = (folder / board["file"]).with_suffix(".kicad_dru")
            rules.write_text("(version 1)", encoding="utf-8")
            with self.assertRaisesRegex(ValueError, "unexpected power board rules"):
                corpus.for_bench(folder)
            rules.unlink()
            for name in board["power"]["sha256"]:
                path = folder / name
                original = path.read_bytes()
                path.write_bytes(original + b"\n")
                with self.assertRaisesRegex(ValueError, "SHA-256"):
                    corpus.for_bench(folder)
                path.write_bytes(original)
            del board["power"]["ratings"]
            corpus.write(folder, manifest)
            with self.assertRaisesRegex(ValueError, "incomplete"):
                corpus.for_bench(folder)


if __name__ == "__main__":
    unittest.main()
