# SPDX-License-Identifier: AGPL-3.0-or-later
import unittest

from track_witness import builds


class WitnessTest(unittest.TestCase):
    log = "hr_track_witness\tsecond chance\t32 8 7 3 25 5 1 1 0 3 2 9 1"
    demand = "hr_square_demand 0 1 0 0 8 0 7 0 25 3"

    def test_probe_cost_includes_failure(self):
        row, = builds(self.log, self.demand)
        self.assertEqual(row["failed_probes"], 1)
        self.assertEqual(row["net_cell_visits_saved"], 6)

    def test_changed_scalar_visits(self):
        with self.assertRaisesRegex(ValueError, "scalar demand"):
            list(builds(self.log, self.demand.replace("25", "21")))

    def test_missing_and_inconsistent_rows(self):
        with self.assertRaisesRegex(ValueError, "number"):
            list(builds("", self.demand))
        with self.assertRaisesRegex(ValueError, "accounting"):
            list(builds(self.log.replace("5 1 1", "5 0 1"), self.demand))
