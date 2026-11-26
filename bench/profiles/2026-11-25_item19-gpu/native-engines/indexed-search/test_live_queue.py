# SPDX-License-Identifier: AGPL-3.0-or-later
import hashlib
import json
from pathlib import Path
import struct
from tempfile import TemporaryDirectory
import unittest

from live_queue_check import check


def window(net, *keys):
    digest = hashlib.sha256(b"".join(struct.pack("<Q", k) for k in keys)).hexdigest()
    return f"hr_live_indexed {net} 0 0 31 31 {len(keys)} {digest}\n"


class LiveQueueTest(unittest.TestCase):
    def test_order_identity_and_completeness(self):
        with TemporaryDirectory() as temp:
            root = Path(temp)
            control, candidate = root / "control", root / "candidate"
            populated, empty = window(7, 0x123456789, 17), window(9)
            for directory in (control, candidate):
                directory.mkdir()
                (directory / "video-0-metal.json").write_text(json.dumps({
                    "searches": 5, "notes": ["coarse-grid corridors: 2 of 3 searches found a path inside their corridor"],
                    "phases": [{"expansions": 6, "coarse_expansions": 4}]}))
                (directory / "video-0-metal.log").write_text(populated + empty)
            valid = check(control, candidate, "video")
            self.assertEqual((valid["searches"], valid["populated"], valid["accepted"]), (2, 1, 2))
            for lines, error in [
                (window(7, 17, 0x123456789) + empty, "ordered trace differs"),
                (empty + populated, "ordered trace differs"),
                (populated + window(8), "ordered trace differs"),
                (populated + empty[:-3] + "z\n", "malformed"),
                (populated + empty.replace(hashlib.sha256(b"").hexdigest(), "0" * 64), "empty-window hash"),
                (populated, "incomplete fine-search"),
                (window(7, 17) + empty, "incomplete fine-search"),
            ]:
                with self.subTest(error=error, lines=lines):
                    (candidate / "video-0-metal.log").write_text(lines)
                    with self.assertRaisesRegex(ValueError, error):
                        check(control, candidate, "video")
