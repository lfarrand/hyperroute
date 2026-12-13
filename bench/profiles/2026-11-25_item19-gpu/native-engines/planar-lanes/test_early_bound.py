# SPDX-License-Identifier: AGPL-3.0-or-later
from pathlib import Path
import unittest

from early_bound import prepare
from early_counts import counts


class EarlyBoundTest(unittest.TestCase):
    def test_only_pure_filters_move(self):
        src = Path(__file__).resolve().parents[5] / "src/router_search.cpp"
        before = src.read_text()
        after = prepare(before)
        # All original lines occur in exactly their original multiplicities.
        self.assertCountEqual(before.splitlines(), after.splitlines())
        anchor = after.index("const uint32_t* const forbid_arr", after.index("// Fast specialized track loop"))
        sites = [after.index(text, anchor) for text in ("xx < rx0", "NodeRec& nr", "hist_nonneg &&",
                 "step * (1.0f + hist_arr[nb])", "if (corr_on", "if (forbid_on", "const uint8_t nrf")]
        self.assertEqual(sites, sorted(sites))
        audit = prepare(before, True)
        self.assertIn("static thread_local EarlyBoundCounts", audit)
        with self.assertRaisesRegex(ValueError, "pinned default-class"):
            prepare(after)

    def test_worker_totals_and_consistency(self):
        row = "hr_early_bound 100 80 50 40 75 60 5 2"
        result = counts([row, "other diagnostic", row])
        self.assertEqual((result["corridor_saved"], result["extra_history"]), (80, 4))
        for invalid in ([], [row.replace("75 60", "75 81")], [row + " 1"], [row.replace("5 2", "5 -2")]):
            with self.assertRaises(ValueError):
                counts(invalid)
