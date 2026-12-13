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


class PrefixDependencies(unittest.TestCase):
    def test_full_heap_and_original_cpu_continuations(self):
        from prefix_key_dependencies import collect
        root = Path(__file__).resolve().parent
        actual = collect(root)
        self.assertEqual(actual, json.loads((root / "prefix-key-dependencies.json").read_bytes()))
        for row in actual:
            for field in ("device_prefix", "cpu_continuation"):
                bounds = row[field]
                self.assertEqual(sum(bounds["contiguous_batch_sizes"]), bounds["expansions"])
                self.assertLessEqual(bounds["min_key_depth"], bounds["min_contiguous_batches"])

    def test_alternative_producer_and_absent_key(self):
        from prefix_key_dependencies import dependency_bounds

        def expansion(key, *offers):
            row = [key, 0, len(offers), 0, 0, 0, 0]
            for target in offers:
                row.extend([target, 0, 0, 0, 0, 0])
            return row

        rows = [expansion(1, 2), expansion(2, 3), expansion(7, 3), expansion(3)]
        result = dependency_bounds([1, 7], rows)
        self.assertEqual(result["min_key_depth"], 2)
        self.assertEqual(result["contiguous_batch_sizes"], [1, 2, 1])
        with self.assertRaisesRegex(ValueError, "no preceding offer"):
            dependency_bounds([1], rows)
