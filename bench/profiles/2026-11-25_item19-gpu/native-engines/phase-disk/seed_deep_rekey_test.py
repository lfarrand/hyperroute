# SPDX-License-Identifier: AGPL-3.0-or-later
import json
import math
from pathlib import Path
import struct
import subprocess
from tempfile import TemporaryDirectory
import unittest

from seed_deep_rekey import (HERE, PARAMS, QUERY, WORD, clock_parts, compile_fixture,
                             drain_counts, fixture, key, run)


def parameters(count, *, fine=1, exhausted=0, coarse_exhausted=0):
    return PARAMS.pack(*(0,0,7,1), *(0,0,7,1), *(0,0,0,0), *(0,0,0,0),
                       count,0,8,16,coarse_exhausted,exhausted,fine,5.,12.,1.,0.)


def row(n, g, goal=8, corner_tag=12, fine_tag=20):
    return QUERY.pack(n,n,0,g,0.,goal,*((5.,corner_tag)*4),8.,fine_tag)


class ResidentRekey(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.directory = TemporaryDirectory()
        cls.addClassCleanup(cls.directory.cleanup)
        cls.exe = compile_fixture(Path(cls.directory.name))

    def test_synthetic_duplicates_expanded_reopened_and_fine_generation(self):
        # Node 0 is held at the fine trigger. Node 3 was previously expanded and
        # reopened, with a lower current g than the old priorities would imply.
        qs = row(3,2.) + row(0,2.,fine_tag=23) + row(1,1.,fine_tag=12)
        old = [key(73,3), key(0,0), key(4,2), key(74,3), key(74,3), key(31,1)]
        _, replies, keys = fixture(self.exe,(8,2),parameters(3,exhausted=1),qs,old,[2])
        self.assertEqual(list(struct.iter_unpack('<Iff',replies)),
                         [(0,8.,10.),(1,math.inf,math.inf),(3,8.,10.)])
        self.assertEqual(list(WORD.iter_unpack(keys)), [(key(10,0),),(key(10,3),)])

    def test_synthetic_stale_settled_coarse_and_fine_fallback(self):
        # Old coarse settled tag 20 and current seen-only tag 10 are both unsettled.
        for tag in [20,10]:
            qs = row(1,2.,goal=0,corner_tag=tag,fine_tag=12)
            _, replies, keys = fixture(self.exe,(8,2),parameters(1),qs,[key(9,1)])
            self.assertEqual(list(struct.iter_unpack('<Iff',replies)),[(1,11.,13.)])
            self.assertEqual(keys,WORD.pack(key(13,1)))
            _, replies, keys = fixture(self.exe,(8,2),parameters(1,coarse_exhausted=1),qs,[key(9,1)])
            self.assertEqual(list(struct.iter_unpack('<Iff',replies)),[(1,math.inf,math.inf)])
            self.assertEqual(keys,b'')
        # A current settled coarse corner can supply a finite value even when exhausted.
        _, replies, _ = fixture(self.exe,(8,2),parameters(1,fine=0,coarse_exhausted=1),
                                row(1,2.,goal=0,corner_tag=15),[key(9,1)])
        self.assertEqual(list(struct.iter_unpack('<Iff',replies)),[(1,5.,7.)])

    def test_conflicting_shared_corner_is_rejected(self):
        with self.assertRaises(subprocess.CalledProcessError):
            fixture(self.exe,(8,2),parameters(2),row(0,1.)+row(1,1.,corner_tag=4),[key(1,0),key(2,1)])

    def test_clock_join_requires_the_two_observed_boundaries(self):
        calls = [(8192,0,1,1), (8200,1,1,2)]
        stages = [8192,8,0,3]
        parts = clock_parts(calls,stages,[0,8,0,3],(110,55,70,29))
        self.assertEqual([parts[k] for k in ('block_setup_ns','fine_setup_ns','exclusive_pre_split_ns',
                                             'exclusive_suffix_ns')], [26,29,14,41])
        for invalid in [[(8193,0,1,1),calls[1]], [calls[0],(8201,1,1,2)], [calls[0],(8200,1,0,2)]]:
            with self.assertRaises(ValueError):
                clock_parts(invalid,stages,[0,8,0,3],(110,55,70,29))

    def test_drain_totals_and_packet_membership_are_independent(self):
        args = ([dict(ordinal=19903, cells=64, layers=1, count=15)],
                [[(8,0,1,2), (12,1,1,4)]],
                [(8,8,1,6,10,0,5,2,2,28)])
        packets = [dict(count=3, occupied_bitmap_words=1), dict(count=6, occupied_bitmap_words=1)]
        bitmaps = [(8,5,3,1,1), (20,14,6,1,1)]
        drains = drain_counts(*args, bitmaps, packets)
        self.assertEqual([r['expanded_entries_removed'] for r in drains], [3,6])
        self.assertEqual([r['duplicate_occurrences_removed'] for r in drains], [2,8])
        for bad in [[(9,5,3,1,1), bitmaps[1]], [bitmaps[1],bitmaps[0]], bitmaps+bitmaps]:
            with self.assertRaises(ValueError):
                drain_counts(*args, bad, packets)

    def test_both_packets_and_all_archive_joins(self):
        self.assertEqual(json.loads(json.dumps(run())),json.loads((HERE/'seed_deep_rekey.json').read_text()))


if __name__ == '__main__':
    unittest.main()
