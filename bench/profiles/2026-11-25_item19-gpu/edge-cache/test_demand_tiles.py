# SPDX-License-Identifier: AGPL-3.0-or-later
import struct
import unittest

from demand_tiles import summarize


class DemandTilesTest(unittest.TestCase):
    def test_tile_lag_uses_original_requests_and_excludes_repeated_slots(self):
        header = struct.pack("<4I", 0x31444548, 5, 1, 2) + bytes([0x33, 0])
        events = [(0,8,-1), (1,10,3), (1,10,3), (2,0,-2), (4,8,-1), (5,8,4)]
        raw = header + b"".join(struct.pack("<IIi", *r) for r in events)
        report = dict(grid_nx=5, grid_ny=1, work=dict(edge_cache_misses=6))
        r = summarize(raw, report, (4,))
        t = r["tiles"][0]
        self.assertEqual((t["submissions_if_unbatched"],t["possible_slots"],t["unique"],t["uncached"],t["repeated"]), (3,32,4,1,1))
        self.assertEqual(t["future_by_lag"], {1:1,64:0,256:0,1024:0})
        directional = r["tiles"][1]
        self.assertEqual((directional["submissions_if_unbatched"], directional["possible_slots"]), (4, 6))
        self.assertEqual(directional["future_by_lag"][1], 0)
        with self.assertRaisesRegex(ValueError, "incomplete"):
            summarize(raw[:-1], report)
        with self.assertRaisesRegex(ValueError, "slot map"):
            summarize(header[:16] + b"\x00\x00" + raw[18:], report)

        certs = struct.pack("<6i", -(1 << 31), 3, 3, -2, -1, 4)
        replay = summarize(raw, report, (4,), certs)["tiles"][0]
        self.assertEqual(replay["certified"], 5)
        self.assertEqual(replay["certified_future_by_lag"][1], 1)
        with self.assertRaisesRegex(ValueError, "GPU owner"):
            summarize(raw, report, (4,), bytes(len(certs)))
