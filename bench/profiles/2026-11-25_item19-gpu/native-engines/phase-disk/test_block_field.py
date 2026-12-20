# SPDX-License-Identifier: AGPL-3.0-or-later
import unittest

from block_field_evidence import expand, float_word


class BlockFieldTest(unittest.TestCase):
    header=(16,8,2,1,4,3,0,0x3ff00000,1,4,1,1,1,14,5)
    bounds=tuple(float_word(20+i) for i in range(16))

    def test_clip_and_slot_append(self):
        slots=[]
        first=expand(self.header+(0,0)+self.bounds,slots)
        self.assertEqual(first[0],float_word(1+2**0.5))
        self.assertEqual(first[9],self.bounds[0])
        self.assertEqual(first[4*8+4],self.bounds[3])
        self.assertEqual(first[64+9],self.bounds[4])
        self.assertEqual(expand(self.header+(1,0),slots),first)
        expand(self.header+(1,257)+self.bounds,slots)
        self.assertEqual([s[0] for s in slots],[0,1])

    def test_mismatched_slot_and_generation(self):
        slots=[(0,self.bounds)]
        for suffix in [(0,256),(1,256),(1,258)]:
            with self.assertRaises(ValueError):
                expand(self.header+suffix,slots)

    def test_no_backward_field(self):
        header=(*self.header[:10],0,*self.header[11:])
        slots=[]
        self.assertEqual(expand(header+(0,0),slots)[9],float_word(1))
        self.assertEqual(slots,[])
