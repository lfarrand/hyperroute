# SPDX-License-Identifier: AGPL-3.0-or-later
import struct
import unittest
from path_exit_check import compare, paths


class PathExit(unittest.TestCase):
    def setUp(self):
        self.wins = [dict(ordinal=n, phase="negotiate 2", net=4, count=n+1) for n in (0, 1)]
        self.payload = struct.pack("<II", 127, 128)
        self.raw = struct.pack("<IIII", 0, 0, 1, 2) + self.payload
        self.events = ["hr_path_exit 0 256 1 -1 2 1 1 0 0 0",
                       "hr_path_exit 1 256 2 128 3 2 1 2 1 4"]

    def check(self):
        return compare(self.wins, self.events, self.raw, lambda n: self.payload, 256, {"negotiate": [4]})

    def test_device_only_path_and_failed_window(self):
        group = self.check()["phases"]["negotiate"]
        self.assertEqual((group["failed"], group["returned_bytes"], group["exit_input_bytes"]), (1, 8, 24))
        self.payload = struct.pack("<II", 126, 128)
        with self.assertRaisesRegex(ValueError, "device path"):
            self.check()

    def test_reject_partial_stream_duplicate_and_spurious_failed_result(self):
        for raw in (self.raw[:-1], self.raw[8:], self.raw + bytes(8)):
            with self.assertRaises(ValueError):
                list(paths(raw, 2, 256))
        self.events[0] = self.events[0][:-1] + "1"
        with self.assertRaisesRegex(ValueError, "failed window"):
            self.check()
