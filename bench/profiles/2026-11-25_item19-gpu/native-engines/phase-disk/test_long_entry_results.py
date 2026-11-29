# SPDX-License-Identifier: AGPL-3.0-or-later
import json
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest
from zipfile import ZipFile
from batch_clocks import overlap_ns, study
from long_entry_results import times, verify

root = Path(__file__).resolve().parent


class LongEntryResults(unittest.TestCase):
    def test_frozen_originals_and_published_trials(self):
        with TemporaryDirectory() as work, ZipFile(root/"studypc-long-entry-replay.zip") as archive:
            archive.extractall(work)
            self.assertEqual(len(verify(Path(work), root/"m4-long-entry-replay.zip")), 84)

    def test_elapsed_output_and_device(self):
        for lines in (["ready", "resident 1 1 4", "resident 2 1 4"],
                      ["ready AMD Radeon RX 9070 XT", "resident 1 1 3", "resident 2 1 4"]):
            with self.assertRaises(ValueError):
                times(lines, "resident", 4)
        with self.assertRaises(ValueError):
            times(["ready", "nan", "1"], "cpu", 4)

    def test_chain_members_cannot_overlap_their_own_windows(self):
        self.assertEqual(overlap_ns([[0, 2], [1]], [4, 8, 5]), 8)
        self.assertEqual(overlap_ns([[0, 1]], [4, 8]), 0)
        self.assertEqual(study(), json.loads((root/"studypc-batch-clocks.json").read_bytes()))
