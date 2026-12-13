# SPDX-License-Identifier: AGPL-3.0-or-later
import unittest
from repeat_windows import count_repeats


def stream(count, digest, net=1, end=9):
    return f"hr_live_indexed {net} 0 0 {end} 9 {count} " + digest*32


class RepeatTest(unittest.TestCase):
    def test_history_is_strictly_prior_and_scoped_to_net_bounds_and_phase_family(self):
        a, b, empty = stream(8, "a1"), stream(8, "b2"), stream(0, "00")
        rows = [("negotiate 1", a), ("negotiate 2", a), ("negotiate 2", b),
                ("negotiate 3", a), ("negotiate 3", stream(8, "a1", net=2)),
                ("negotiate 3", stream(8, "a1", end=8)), ("second chance", a),
                ("second chance", empty), ("second chance", empty)]
        result = count_repeats(rows)
        n = result["families"]["negotiation"]
        self.assertEqual((n["pops"], n["prior_box_pops"], n["last_match_pops"], n["any_match_pops"]),
                         (48, 24, 8, 16))
        s = result["families"]["second chance"]
        self.assertEqual((s["windows"], s["nonempty"], s["any_match_nonempty"], s["any_match_pops"]),
                         (3, 1, 0, 0))
        self.assertEqual(result["per_phase"]["negotiate 3"]["last_match_nonempty"], 0)
