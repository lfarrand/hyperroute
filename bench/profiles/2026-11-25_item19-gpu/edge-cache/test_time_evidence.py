# SPDX-License-Identifier: AGPL-3.0-or-later
from pathlib import Path
import struct
from tempfile import TemporaryDirectory
import unittest

from time_evidence import make_oracle, offset, summarize


class EdgeMissTimeTest(unittest.TestCase):
    def setUp(self):
        self.directory = TemporaryDirectory()
        self.addCleanup(self.directory.cleanup)
        self.samples = Path(self.directory.name) / "samples.tsv"
        self.header = "ordinal\tblock_size\tcertified\tquery_ns\tempty_ns\n"
        header = struct.pack("<4I", 0x31444548, 33, 1, 1) + bytes.fromhex("ffffffff01")
        self.trace = header + b"".join(struct.pack("<IIi", node, 8, -1) for node in range(33))
        self.certificates = struct.pack("<33i", *([-1] * 32 + [-(1 << 31)]))
        self.oracle = make_oracle(self.trace, self.certificates)
        self.first = offset(0, 2, 32)
        self.valid = f"{self.first}\t32\t1\t100\t20\n32\t1\t0\t50\t10\n"

    def test_weight_and_partial_block(self):
        self.samples.write_text(self.header + self.valid)
        self.assertEqual(struct.unpack_from("<IIii", self.oracle, 32 * 16), (32, 8, -1, -(1 << 31)))
        self.assertEqual(summarize(self.oracle, self.samples, 2)["weighted"], {
            "certified": {"samples": 1, "query_ns": 3200, "empty_ns": 640},
            "ambiguous": {"samples": 1, "query_ns": 50, "empty_ns": 10},
        })

    def test_invalid_rows_and_certificates(self):
        for trace, certs in ((self.trace[:-1], self.certificates), (self.trace, bytes(132))):
            with self.assertRaises(ValueError):
                make_oracle(trace, certs)
        for data in ("", self.valid[:-len("32\t1\t0\t50\t10\n")], self.valid * 2,
                     self.valid.replace("\t32\t1", "\t31\t1"), self.valid.replace("\t1\t0\t50", "\t1\t1\t50"),
                     self.valid.replace(f"{self.first}\t32", "32\t32"), self.valid.replace("\t50\t", "\t-1\t")):
            with self.subTest(data=data):
                self.samples.write_text(self.header + data)
                with self.assertRaises(ValueError):
                    summarize(self.oracle, self.samples, 2)
