# SPDX-License-Identifier: AGPL-3.0-or-later
import json
from pathlib import Path
import tempfile
import unittest
from zipfile import ZipFile
from phase_times import summarize


class PhaseTimes(unittest.TestCase):
    def archive(self, bad_phase=False, duplicate=False):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        path = Path(temp.name) / "screen.zip"
        with ZipFile(path, "w") as z:
            journal = []
            for mode in ("hip", "cpu", "candidate-hip", "candidate-cpu"):
                for rnd, (neg, chance) in enumerate(((2, 7), (5, 1), (6, 4)), 1):
                    journal.append(json.dumps(dict(board="video", mode=mode, round=rnd, wall_s=11)))
                    phases = [dict(phase="negotiate 1", seconds=neg / 2), dict(
                        phase="negotiate 3" if bad_phase else "negotiate 2", seconds=neg / 2),
                        dict(phase="second chance", seconds=chance), dict(phase="cleanup second chance", seconds=.1)]
                    z.writestr(f"timings/video-{rnd}-{mode}.json", json.dumps(dict(phases=phases, iterations=2)))
            if duplicate:
                journal[-1] = journal[-2]
            z.writestr("timings/runs.jsonl", "\n".join(journal) + "\n")
        return path

    def test_keeps_paired_phase_sums_and_excludes_cleanup_retry(self):
        r = summarize(self.archive())
        self.assertEqual(len(r["trials"]), 12)
        self.assertEqual(r["arms"]["hip"]["combined"], dict(low=6, median=9, high=10))
        self.assertEqual(r["arms"]["cpu"]["second_chance"]["median"], 4)

    def test_rejects_missing_pass_and_repeated_round(self):
        with self.assertRaisesRegex(ValueError, "phase data"):
            summarize(self.archive(bad_phase=True))
        with self.assertRaisesRegex(ValueError, "three distinct trials"):
            summarize(self.archive(duplicate=True))
