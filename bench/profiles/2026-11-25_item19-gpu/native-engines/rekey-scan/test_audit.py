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

    def test_bitmap_events_preserve_each_rebuild(self):
        from check_bits import compare
        with TemporaryDirectory() as directory:
            root = Path(directory)
            scan, bits = root / "scan", root / "bits"
            boards = ["ecc83-pp", "StickHub", "video"]
            for folder in (scan, bits):
                folder.mkdir()
                rows = [dict(board=b, mode="metal", device_opened=True, session=b,
                             dsn_sha256=b, searches=2, expansions=7) for b in boards]
                (folder / "runs.jsonl").write_text("".join(json.dumps(r) + "\n" for r in rows))
                for b in boards:
                    (folder / (b + "-0-metal.log")).write_text("")
            (scan / "video-0-metal.log").write_text("hr_rekey_scan 7 5\nhr_rekey_scan 0 0\n")
            log = bits / "video-0-metal.log"
            events = "hr_rekey_bits 7 5 3 2 16\nhr_rekey_bits 0 0 0 0 16\n"
            log.write_text(events)
            result = compare(bits, scan, "metal")
            self.assertEqual(result[-1], dict(board="video", rekeys=2, entries=7, survivors=5,
                                              unique=3, occupied_words=2, bitmap_bytes=128))
            for old, new, error in [("7 5", "7 4", "different input"), ("3 2", "3 4", "inconsistent")]:
                log.write_text(events.replace(old, new))
                with self.assertRaisesRegex(ValueError, error):
                    compare(bits, scan, "metal")
