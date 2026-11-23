"""Offline regressions for the pinned capture reader. No router or KiCad installation needed."""
import copy
import unittest

import check_capture as audit


def unit(net, state, used, spent=0):
    return {"net": net, "pass": 3, "state": state, "used_before": used, "spent": spent, "inner_denials": 0}


def phase(name, before, after, units, expansions):
    return dict(phase=name, expansions=expansions, coarse_expansions=0, searches=len(units),
                budget=dict(limit=65_000_000, used_before=before, used_after=after, units=units))


class BudgetLedger(unittest.TestCase):
    def setUp(self):
        limit = 65_000_000
        self.report = dict(phases=[
            phase("second chance", 0, 10, [unit("GND", "admitted", 0, 10)], 42),
            phase("repair", 10, limit + 1, [unit("A", "admitted", 10, limit - 9),
                                           unit("B", "unvisited", limit + 1)], limit - 9),
            phase("cleanup second chance", limit + 1, limit + 1, [unit("GND", "denied", limit + 1)], 0),
        ])

    def test_shared_charge_and_unentered_work(self):
        summary, by_net = audit.ledger(self.report)
        self.assertEqual(summary["second chance"]["charged"], 10)
        self.assertEqual(summary["repair"]["available"], 64_999_990)
        self.assertEqual(summary["repair"]["requests"], 1)
        self.assertEqual(summary["repair"]["unvisited"], 1)
        self.assertEqual(summary["repair"]["overrun"], 1)
        self.assertEqual(summary["cleanup second chance"]["denials"], 1)
        self.assertEqual(summary["cleanup second chance"]["grants"], 0)
        self.assertEqual(by_net["GND"]["cleanup second chance"][0]["spent"], 0)

    def test_reject_missing_phase_or_unfunded_admission(self):
        for change in ("missing", "duplicate", "admitted", "charge", "balance"):
            with self.subTest(change=change):
                report = copy.deepcopy(self.report)
                last = report["phases"][-1]["budget"]
                if change == "missing":
                    report["phases"].pop()
                elif change == "duplicate":
                    report["phases"].append(report["phases"][-1])
                elif change == "admitted":
                    last["units"][0]["state"] = "admitted"
                elif change == "charge":
                    last["units"][0]["spent"] = 1
                else:
                    last["used_before"] -= 1
                with self.assertRaises(ValueError):
                    audit.ledger(report)

    def test_only_unique_endpoint_supports_a_pad_join(self):
        detail = dict(explanations=[dict(net="GND", pad="C115-2")], connections=[
            dict(cause="no-blocker", match="endpoint", explanation=0),
            dict(cause="indeterminate", match="ambiguous", candidates=[0]),
            dict(cause="off-board", match="off-board endpoint"),
        ], additional_on_board_connections=[dict(net="GND", cause="indeterminate")])
        self.assertEqual(audit.matched_pads(detail), [("GND", "C115-2")])


if __name__ == "__main__":
    unittest.main()
