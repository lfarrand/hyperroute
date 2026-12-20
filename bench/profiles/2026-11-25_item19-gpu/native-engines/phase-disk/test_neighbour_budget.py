# SPDX-License-Identifier: AGPL-3.0-or-later
import unittest
from neighbour_budget import budget


class DiskBudget(unittest.TestCase):
    def test_charges_full_scan_on_misses_and_common_reads_on_hits(self):
        row = dict(calls=5, cells=45, hits=3, positive=2, original=27, fringe=9, common=4, probes=12, zero=1)
        phases = {"negotiate 1": row, "negotiate 2": row, "second chance": row}
        result = budget(phases, True)
        self.assertEqual(result["negotiation"]["occupancy_reads_left"], 62)
        self.assertEqual(result["second chance"]["occupancy_reads_saved"], 14)
        empty = {k: {f:n for f,n in v.items() if f not in ("common","probes","zero")} for k,v in phases.items()}
        self.assertEqual(budget(empty, False)["second chance"]["occupancy_reads_saved"],18)

    def test_invalid_counts_rejected(self):
        row = dict(calls=1,cells=12,hits=1,positive=1,original=12,fringe=2,common=11,probes=1,zero=0)
        with self.assertRaisesRegex(ValueError, "disk work"):
            budget({"negotiate 1":row},True)
        with self.assertRaisesRegex(ValueError, "cache counts"):
            budget({"negotiate 1":dict(row,common=2,probes=0)},True)
