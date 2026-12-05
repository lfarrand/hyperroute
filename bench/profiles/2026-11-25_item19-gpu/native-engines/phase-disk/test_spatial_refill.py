# SPDX-License-Identifier: AGPL-3.0-or-later
import csv
import struct
import unittest

from spatial_refill import ROOT, Reader, RegionStore, compress, decompress, study


class SpatialRefillTests(unittest.TestCase):
    def test_original_inputs_and_committed_writes(self):
        with (ROOT / "spatial-refills.csv").open() as f:
            rows = list(study())
            for saved, actual in zip(csv.DictReader(f), rows, strict=True):
                self.assertEqual(saved, {k: str(v) for k, v in actual.items()})
        self.assertEqual(len(rows), 286)

    def test_change_in_reused_record(self):
        cfg = [0] * 28
        cfg[2:6] = [1, 1, 1, 2]
        cfg[16:18] = [4, 4]
        cfg[23] = 2
        raw = struct.pack("<28I", *cfg) + bytes(4*20 + 32 + 2*16*12 + 16*2)
        sender, receiver = RegionStore(), RegionStore()
        for value in (raw, raw[:112] + b"x" + raw[113:]):
            wire, counts, _ = sender.encode(value)
            self.assertEqual(receiver.decode(wire)[0], value)
            self.assertEqual(counts["vertex_changed"], int(value != raw))

    def test_field_encodings_and_mask_bounds(self):
        for words, mode in (([2]*65, 0), (range(65), 1), ([1]*63+[7, 8], 2)):
            values = [struct.pack("<I", i) for i in words]
            packet = compress(values, 4)
            self.assertEqual(packet[0], mode)
            self.assertEqual(decompress(Reader(packet), 65, 4), values)
        with self.assertRaisesRegex(ValueError, "out-of-range"):
            decompress(Reader(b"\x02" + bytes(4) + struct.pack("<Q", 2)), 1, 4)
