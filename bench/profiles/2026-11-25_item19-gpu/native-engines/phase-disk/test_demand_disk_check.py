# SPDX-License-Identifier: AGPL-3.0-or-later
import struct
import unittest

from demand_disk_check import verify_batch


class DemandDiskTest(unittest.TestCase):
    def setUp(self):
        # Two predicted sites in the same tile. A third demand uses its halo, and
        # the last demand is outside the supplied tile.
        self.data = {}
        for name, kind, seq in (
            ("previous", "I", [17, 0, 18, 4]), ("sites", "I", [17, 18]),
            ("tiles", "I", [0]), ("centres", "I", [22, 23]),
            ("offsets", "i", [-10, -1, 0, 1, 10]), ("answers", "H", [3, 3]),
            ("actual", "I", [17, 3, 19, 3, 25, 9]),
        ):
            self.data["forecast-0." + name] = struct.pack("<" + str(len(seq)) + kind, *seq)
        cells = [0]*100
        cells[23] = 3
        self.data["forecast-0.values"] = struct.pack("<100H", *cells)

    def verify(self):
        return verify_batch(self.data.__getitem__, 0, (16, 16), [0, 0, 15, 15],
                            [4, 2], [16, 16, 1, 5, 2, 1, 100, 5], [3, 1])

    def test_computes_coverage_and_current_values(self):
        row = self.verify()
        self.assertEqual((row["hits"], row["changed_hits"], row["unused"], row["tile_only"]), (1, 1, 1, 1))
        self.assertEqual(row["buffer_bytes"], 240)

    def test_rejects_wrong_current_answer(self):
        self.data["forecast-0.answers"] = struct.pack("<2H", 0, 3)
        with self.assertRaisesRegex(ValueError, "maximum"):
            self.verify()

    def test_rejects_wrong_tile_only_scalar(self):
        self.data["forecast-0.actual"] = struct.pack("<6I", 17, 3, 19, 8, 25, 9)
        with self.assertRaisesRegex(ValueError, "tile-only"):
            self.verify()

    def test_rejects_offset_that_crosses_a_row(self):
        self.data["forecast-0.offsets"] = struct.pack("<5i", -11, -1, 0, 1, 10)
        with self.assertRaisesRegex(ValueError, "footprint"):
            self.verify()
