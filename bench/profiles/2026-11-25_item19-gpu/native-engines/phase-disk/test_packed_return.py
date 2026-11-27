# SPDX-License-Identifier: AGPL-3.0-or-later
import struct
import unittest

from packed_return_evidence import verify_packet


class PackedReturn(unittest.TestCase):
    # At the corner cell on layer 0 the east probe has no offer. The via to
    # layer 2 is offered. Neither the east probe nor its position may be lost.
    grid = (0, 0, 0, 3, 2, 4, 0, 17)
    rows = (1, 2, 0, 19, 1, 1, 0, 17, 3, 12, 25, 30, 0, 17, 5)
    probes = (2, 1, 12)
    mask = 1 | 1 << 10 | 1 << 22 | 1 << 24
    values = (1, 2, 8, 0, 19, mask, 17, 3, 25, 30, 5)

    def check(self, values, rows, probes):
        verify_packet(struct.pack(f'<{len(values)}I', *values), rows, probes, self.grid)

    def test_probe_only_and_via(self):
        self.check(self.values, self.rows, self.probes)
        self.check((0, 1, 0), (0, 1), ())

    def test_malformed_mask_and_header(self):
        for index, value in ((0, 2), (1, 4), (2, 7), (5, self.mask ^ 1),
                             (5, self.mask | 1 << 26), (5, self.mask | 1 << 13)):
            with self.subTest(index=index, value=value), self.assertRaises(ValueError):
                self.check((*self.values[:index], value, *self.values[index+1:]), self.rows, self.probes)

    def test_invalid_audit(self):
        for probes in ((2, 12, 1), (2, 1, 1), (2, 1, 0), (1, 1)):
            with self.subTest(probes=probes), self.assertRaises(ValueError):
                self.check(self.values, self.rows, probes)
        for index, value in ((12, 1), (13, 9)):
            with self.subTest(index=index), self.assertRaises(ValueError):
                self.check(self.values, (*self.rows[:index], value, *self.rows[index+1:]), self.probes)
