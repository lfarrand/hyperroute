# SPDX-License-Identifier: AGPL-3.0-or-later
from pathlib import Path
import struct
import tempfile
import unittest

from compare_distances import summarize


def record(stamp, sources, corners):
    header = struct.pack("<11I4Q", 0x31445248, 1, 0, 0, 5, 5, 0, 0, 0, 1, len(sources),
                         stamp, 0, 0, 0)
    sets = struct.pack("<I", 1) + b"".join(struct.pack("<I", s) for s in sources)
    return (header + sets + struct.pack("<3I", len(corners), 1, 0)
            + b"".join(struct.pack("<If", n, d) for n, d in corners))


class RepeatedFieldsTest(unittest.TestCase):
    def read(self, data):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "trace"
            path.write_bytes(data)
            return summarize(path)

    def test_prior_with_same_context_can_precede_last_layout(self):
        a = record(1, [1,2], [(3, 1), (1, 0), (5, 4), (7, 3)])
        b = record(2, [1], [(1, 0)])
        c = record(2, [1,2], [(3, 0.5), (5, 5), (1, 0), (6, 2)])
        r = self.read(a + b + c)
        pair = r["rows"][2]["context"]
        self.assertEqual((pair["prior"], pair["increased"], pair["decreased"], pair["identical"],
                          pair["only_prior"], pair["only_current"]), (0, 1, 1, 1, 1, 1))
        self.assertEqual(r["rows"][2]["layout"]["prior"], 1)
        self.assertEqual(r["totals"]["layout_changed_stamp"]["pairs"], 1)
        self.assertEqual(r["settled"], 9)

    def test_reopened_corner_uses_last_observed_pop(self):
        a = record(1, [1], [(3, 3), (1, 0), (3, 2)])
        b = record(2, [1], [(3, 2)])
        r = self.read(a + b)
        self.assertEqual((r["rows"][0]["distinct"], r["rows"][0]["settled"]), (2, 3))
        self.assertEqual(r["rows"][1]["context"]["identical"], 1)

    def test_corrupt_or_incomplete_records(self):
        for data in (b"", record(1, [], [])[:-1], record(1, [2,1], []),
                     record(1, [], [(1, 1), (1, 2)]), record(1, [], [(1, float("inf"))])):
            with self.subTest(data=data), self.assertRaises(ValueError):
                self.read(data)
