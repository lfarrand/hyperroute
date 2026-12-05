# SPDX-License-Identifier: AGPL-3.0-or-later
import struct
import unittest
from sparse_page_check import verify


class SparsePageCheck(unittest.TestCase):
    def setUp(self):
        self.header = [3,130,77,65,3,2,1,2]
        self.entries = struct.pack("<6I",64,0,2,66,65,1)
        self.records = b"".join(struct.pack("<fiII",1.,p,tag,0) for p,tag in [(-1,76),(-1,77),(2,77)])
        self.path = struct.pack("<II",2,65)
        self.earlier = struct.pack("<III",2,2,64)

    def check(self):
        return verify(self.header,self.entries,self.records,self.path,self.earlier)

    def test_counts_actual_reservation_and_recovers_ordered_chain(self):
        result = self.check()
        self.assertEqual(result["state_bytes"], 12+262144)
        self.assertEqual((result["current_generation"],result["earlier_references"]), (2,3))
        self.assertEqual(result["exit_buffer_bytes"], 8+24+48+16+16)
        self.header[3], self.header[-1], self.path = -1, 0, b""
        self.assertEqual(self.check()["exit_buffer_bytes"], 8+24+48)

    def test_reject_bad_slot_stale_parent_and_unrecorded_reference(self):
        self.earlier = struct.pack("<I",3)
        with self.assertRaisesRegex(ValueError,"prior node"): self.check()
        self.earlier = struct.pack("<I",2)
        self.entries = struct.pack("<6I",64,0,2,66,65,0)
        with self.assertRaisesRegex(ValueError,"mapping"): self.check()
        self.entries = struct.pack("<6I",64,0,2,66,65,1)
        self.records = self.records[:8]+self.records[8:24]+struct.pack("<I",76)+self.records[28:]
        with self.assertRaisesRegex(ValueError,"stale"): self.check()

    def test_reject_duplicate_future_generation_and_cyclic_chain(self):
        self.entries = struct.pack("<6I", 64, 0, 2, 66, 2, 66)
        with self.assertRaisesRegex(ValueError, "touched twice"):
            self.check()
        self.setUp()
        records = bytearray(self.records)
        struct.pack_into("<I", records, 8, 78)
        self.records = records
        with self.assertRaisesRegex(ValueError, "generation"):
            self.check()
        struct.pack_into("<I", records, 8, 76)
        struct.pack_into("<i", records, 20, 65)
        with self.assertRaisesRegex(ValueError, "reach a seed"):
            self.check()
