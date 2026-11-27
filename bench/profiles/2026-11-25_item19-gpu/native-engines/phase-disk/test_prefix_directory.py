# SPDX-License-Identifier: AGPL-3.0-or-later
import json
from pathlib import Path
import shutil
import unittest

from prefix_directory_counts import count


class TileDirectory(unittest.TestCase):
    @unittest.skipUnless(shutil.which("c++"), "requires C++20")
    def test_original_and_direct_lookup_on_every_capture(self):
        root = Path(__file__).resolve().parent
        rows = count(root)
        self.assertEqual(rows, json.loads((root / "prefix-directory-counts.json").read_bytes()))
        self.assertEqual(len(rows), 41)
        self.assertTrue(any(row["remaining_binary_steps"] for row in rows))
        for row in rows:
            if row["rectangle_cells_used"]:
                self.assertLessEqual(row["rectangle_cells_used"], 512)
                self.assertEqual(row["remaining_binary_steps"], 0)
                self.assertEqual(row["direct_calls"], row["writable_calls"] + row["halo_calls"])
            else:
                self.assertEqual(row["remaining_binary_steps"], row["original_binary_steps"])
                self.assertEqual(row["direct_calls"], 0)
