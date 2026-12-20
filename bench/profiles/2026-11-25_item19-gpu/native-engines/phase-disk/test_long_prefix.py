# SPDX-License-Identifier: AGPL-3.0-or-later
import json
from pathlib import Path
import unittest
from zipfile import ZipFile

from long_prefix_evidence import check_slices, queue_delta, transfer_budget


class LongPrefix(unittest.TestCase):
    def test_identical_keys_and_stale_entries_retain_multiplicity(self):
        events = [("pop", 1), ("push", 2), ("pop", 2), ("pop", 2), ("push", 4), ("push", 4)]
        result = queue_delta([1, 2, 3], events)
        self.assertEqual((result["initial_pops"], result["surviving_pushes"], result["internal_pairs"]), (2, 2, 1))

    def test_live_rows_and_second_oracle(self):
        with ZipFile(Path(__file__).with_name("m4-long-patch-prefix.zip")) as z:
            samples = check_slices(z.read, z.read, z.read("live/checks/video-0-metal.log").decode())
            saved = json.loads(z.read("summary.json"))
            self.assertEqual(samples, saved["samples"])
            self.assertEqual(transfer_budget(samples), saved["transfer_budget"])
