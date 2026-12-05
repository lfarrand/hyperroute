# SPDX-License-Identifier: AGPL-3.0-or-later
import json
from pathlib import Path
import unittest

from frontier_mode_budget import allowances, group_windows, mode_name, study


class FrontierModeBudget(unittest.TestCase):
    def test_late_entry_and_fallback_crossing_modes(self):
        features = dict(disk=1, neck=0, count_dom=0, hard=0, corr=0, penalised=0, forbid=0)
        ids = [("negotiate 1", (4, 1, 1, 6, 6, 8193)), ("negotiate 2", (4, 3, 2, 7, 8, 7)),
               ("second chance", (4, 3, 2, 7, 8, 8192))]
        modes = [features | dict(phase=p, count=i[-1]) for p, i in ids]
        lines = [f"hr_window_clock\t{p}\t{' '.join(map(str,i))} {times}" for (p,i),times in
                 zip(ids, ["200 70 12 7", "100 31 0 0", "100 30 0 0"])]
        groups = group_windows(ids, modes, [1,0,0], lines)
        self.assertEqual(groups["negotiation"]["soft corridor"]["eligible_ns"], 5)
        self.assertEqual(groups["negotiation"]["soft open"]["eligible_ns"], 69)
        self.assertEqual(groups["second chance"]["soft open"]["eligible_pops"], 0)
        self.assertEqual(mode_name(features | dict(hard=1, corr=1), 0), "hard corridor")
        self.assertEqual(mode_name(features | dict(hard=1, forbid=1), 0), "other single-cell")
        self.assertEqual(mode_name(features | dict(disk=9, hard=1), 0), "wide, necked or dominance-counted")
        self.assertEqual(mode_name(features | dict(penalised=1, corr=1, forbid=1), 0), "penalised corridor and forbid")

    def test_omitting_a_mode_charges_its_forward_time_only(self):
        groups = {"penalised forbid": {"eligible_ns": 6e9}, "hard open": {"eligible_ns": 3e9}}
        budgets = allowances(groups, 14, 4e9)
        self.assertEqual(budgets["all_s"], 1)
        self.assertEqual(budgets["specialised_only_s"], -1)
        self.assertEqual(budgets["specialised_plus_open_s"], 1)
        self.assertEqual(budgets["without_mode_s"]["penalised forbid"], -3)

    def test_all_six_original_routes_reproduce_the_record(self):
        path = Path(__file__).with_name("studypc-frontier-mode-budget.json")
        self.assertEqual(study(), json.loads(path.read_bytes()))
