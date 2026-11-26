# SPDX-License-Identifier: AGPL-3.0-or-later
import json
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest

from audit import summarize


class RekeyAuditTest(unittest.TestCase):
    def test_independent_video_count_and_filter(self):
        with TemporaryDirectory() as directory:
            root = Path(directory)
            boards = ["ecc83-pp", "StickHub", "video"]
            (root / "runs.jsonl").write_text("".join(json.dumps(dict(
                board=b, mode="hip", device_opened=True)) + "\n" for b in boards))
            for b in boards[:2]:
                (root / (b + "-0-hip.log")).write_text("device ready\n")
            video = root / "video-0-hip.log"
            lines = "hr_rekey_scan 1 0\n" * 990 + "hr_rekey_scan 22577976 15\n"
            video.write_text(lines)
            results = summarize(root, "hip")
            self.assertEqual([r["rekeys"] for r in results], [0, 0, 991])
            self.assertEqual(results[-1]["survivors_with_duplicates"], 15)
            for log, error in [
                (lines.replace("22577976", "22577975"), "original queue"),
                (lines.replace("1 0", "1 2"), "invalid rekey"),
            ]:
                video.write_text(log)
                with self.assertRaisesRegex(ValueError, error):
                    summarize(root, "hip")
            (root / "runs.jsonl").write_text("")
            with self.assertRaisesRegex(ValueError, "incomplete"):
                summarize(root, "hip")
