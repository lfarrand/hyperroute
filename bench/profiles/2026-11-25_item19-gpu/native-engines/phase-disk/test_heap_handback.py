# SPDX-License-Identifier: AGPL-3.0-or-later
import json
from pathlib import Path
import struct
import unittest
from zipfile import ZipFile

from heap_handback_evidence import check_run, replay

ROOT = Path(__file__).resolve().parent


class HeapHandback(unittest.TestCase):
    def test_all_full_heap_boundaries(self):
        with ZipFile(ROOT/"m4-heap-handback.zip") as archive:
            values=check_run(archive.read,archive.read("live/checks/video-0-metal.log").decode())
            self.assertEqual(values,json.loads(archive.read("summary.json"))["samples"])

    def test_equal_entries_below_initial_pivot(self):
        def blob(pivot,keys):
            return struct.pack(f"<{2+len(keys)}Q",pivot,len(keys),*keys)
        row=(3,0,1,0,0,0,0,3,0,0,0,0,0)
        # The first 3 is already popped. Its offer duplicates the still-pending 3.
        initial=blob(8,[3,6])
        terminal=blob(8,[3,6])
        self.assertEqual(replay(initial,terminal,[row,(3,0,0,0,0,0,0)]),(2,1))
        with self.assertRaisesRegex(ValueError,"pivot"):
            replay(initial,blob(3,[3,6]),[row,(3,0,0,0,0,0)])
