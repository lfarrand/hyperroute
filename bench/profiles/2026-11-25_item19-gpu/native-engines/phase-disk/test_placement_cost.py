# SPDX-License-Identifier: AGPL-3.0-or-later
import unittest
from placement_cost import aggregate, entry_choices


class PlacementCosts(unittest.TestCase):
    def test_fallback_uses_only_prior_same_family_net_and_prefers_known_zero(self):
        windows = [(phase, (net, 0, 0, bound, 9, pops)) for phase, net, bound, pops in [
            ("negotiate 1", 3, 10, 0), ("negotiate 1", 3, 11, 8200),
            ("negotiate 2", 3, 12, 8192), ("negotiate 2", 3, 11, 9000),
            ("negotiate 2", 3, 10, 9000), ("second chance", 3, 11, 9000)]]
        flags = [r for _, r in entry_choices(windows)]
        self.assertEqual([r["net fallback"] for r in flags], [False, False, True, True, False, False])
        self.assertEqual([r["prior bounds"] for r in flags], [False, False, False, True, False, False])
        clocks = ["100 30 0 0" if w[1][-1] <= 8192 else "100 30 50 20" for w in windows]
        sizes = {1: 60, 3: 30, 4: 90, 5: 80}
        sums = aggregate(windows, clocks, sizes)["negotiation"]["net fallback"]["all"]
        self.assertEqual(dict(sums), dict(entry=2, short_entries=1, late=2,
                                          checkpoint_bytes=150, eligible_ns=200))
        with self.assertRaisesRegex(ValueError, "checkpoint"):
            aggregate(windows, clocks, {})
