# SPDX-License-Identifier: AGPL-3.0-or-later
import csv
import struct
import unittest

from block_dictionary import ROOT, decode, encode, nested_decode, nested_encode, study


class BlockDictionaryTests(unittest.TestCase):
    def test_all_chronological_captures(self):
        with (ROOT / "block-dictionary-runs.csv").open() as stream:
            expected = csv.DictReader(stream)
            count = 0
            for actual, saved in zip(study(), expected, strict=True):
                self.assertEqual({k: str(v) for k, v in actual.items()}, saved)
                count += 1
            self.assertEqual(count, (286 + 36) * 8)

    def test_literal_does_not_seed_either_dictionary(self):
        for group in (0, 8):
            leaves, groups, a, b = {}, {}, [], []
            for raw in (bytes(range(61)), b"a" * 999, b"a" * 1000):
                if group:
                    wire = nested_encode(raw, 16, group, leaves, groups)
                    value = nested_decode(wire, 16, group, a, b)
                else:
                    wire = encode(raw, 16, leaves)
                    value = decode(wire, a, 16)
                self.assertEqual(raw, value)
                if len(raw) == 61:
                    self.assertEqual((leaves, groups, a, b), ({}, {}, [], []))

    def test_short_ids_widen_at_65537(self):
        blocks = [struct.pack("<I", i) * 4 for i in range(65536)]
        known = {b: i for i, b in enumerate(blocks)}
        raw = b"x" * 1600
        packet = encode(raw, 16, known)
        self.assertEqual(len(packet), 16 + 16 + 100 * 4)
        self.assertEqual(decode(packet, blocks, 16), raw)
