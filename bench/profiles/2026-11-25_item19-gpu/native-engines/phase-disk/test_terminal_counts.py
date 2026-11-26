# SPDX-License-Identifier: AGPL-3.0-or-later
import json
from pathlib import Path
import unittest
from zipfile import ZipFile
from terminal_counts import batch_queries, check_video, counts


class TerminalCounts(unittest.TestCase):
    def test_repeated_scan_with_partial_tail(self):
        self.assertEqual(batch_queries([2, 2, 1], capacity=3, lookahead=4), 4+3+1)
        self.assertEqual(batch_queries([]), 0)
        with self.assertRaisesRegex(ValueError, "size"):
            batch_queries([32])

    def test_complete_phase_order_and_zero_counts(self):
        report = {"phases": [{"phase": "negotiate 1"}, {"phase": "second chance"}]}
        log = "hr_terminal_box negotiate 1 12 45 0 0\nhr_terminal_box second chance 0 0 0 0"
        self.assertEqual(counts(log, report)["negotiate 1"]["original_terminal_visits"], 45)
        with self.assertRaisesRegex(ValueError, "sequence"):
            counts(log.splitlines()[0], report)

    def test_video_replays_original_batches_and_studypc_samples(self):
        path = Path(__file__).with_name("m4-terminal-box-checks.zip")
        with ZipFile(path) as z:
            rows = counts(z.read("audit/checks/video-0-metal.log").decode(),
                          json.loads(z.read("audit/checks/video-0-metal.json")))
            self.assertEqual(check_video(rows), json.loads(z.read("video-budget.json")))
        rows["negotiate 3"]["queries"] += 1
        with self.assertRaisesRegex(ValueError, "independent batches"):
            check_video(rows)
