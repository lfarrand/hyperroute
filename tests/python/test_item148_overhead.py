#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""The verdict of the overhead script of plan item 148: a large loss must not pass."""
import importlib.util
from pathlib import Path
import unittest

SCRIPT = Path(__file__).resolve().parents[2] / "bench/sweeps/2026-12-23_item148-memory-retries/overhead.py"
spec = importlib.util.spec_from_file_location("item148_overhead", SCRIPT)
ov = importlib.util.module_from_spec(spec)
spec.loader.exec_module(ov)

COSTS = {"close_ns": 16000, "attempt_ns": 40}


def row(seconds, session="a"):
    return {"router_seconds": seconds, "phase_count": 20, "attempts": 1000, "session_sha256": session,
            "connections_routed": 5, "expansions": 100, "searches": 10}


def board(base, new, code_same=True, session="a"):
    rows = {"base": [row(s) for s in base], "new": [row(s, session) for s in new]}
    return {**ov.evaluate(row(new[0] if new else 100.0), rows, COSTS, code_same), "foreign_cpu": 0.0}


def code(**boards):
    return ov.conclude(boards)["return_code"]


NOISE = (0.99, 1.0, 1.01, 1.0, 0.98, 1.02, 1.0, 1.0)
GOOD = board([5 * n for n in NOISE], [5 * n for n in reversed(NOISE)])


class Verdict(unittest.TestCase):
    def test_equal_programs_pass(self):
        self.assertEqual(code(short=GOOD, one_pair=board([100.0], [104.0]), few=board([20, 21, 20], [21, 20, 20])), 0)

    def test_loss_of_half_on_a_short_board(self):
        slow = board([5 * n for n in NOISE], [7.5 * n for n in NOISE])
        self.assertTrue(slow["unexplained_loss"])
        self.assertEqual(code(good=GOOD, slow=slow), 1)

    def test_loss_of_half_on_a_board_with_few_pairs(self):
        for base, new in (([100.0], [150.0]), ([20.0, 21.0, 20.0], [30.0, 31.0, 30.0])):
            slow = board(base, new)
            self.assertTrue(slow["unexplained_loss"])
            self.assertEqual(code(good=GOOD, slow=slow), 1)

    def test_board_without_a_base_run_is_not_checked(self):
        for seconds in (100.0, 150.0):
            alone = board([], [])
            alone["router_seconds"] = seconds
            total = ov.conclude({"good": GOOD, "alone": alone})
            self.assertEqual(total["return_code"], 4)
            self.assertEqual(total["not_checked"], {"alone": "no base run"})
            self.assertAlmostEqual(total["not_checked_share"], seconds / (seconds + GOOD["router_seconds"]))

    def test_few_pairs_need_the_same_search_code(self):
        self.assertEqual(code(good=GOOD, one_pair=board([100.0], [104.0], code_same=False)), 4)
        self.assertEqual(code(good=GOOD, one_pair=board([100.0], [150.0], code_same=False)), 1)

    def test_loss_that_noise_hides_is_not_a_pass(self):
        wide = board([1.0] * 8, [0.9, 1.0, 1.0, 1.5, 1.5, 1.5, 1.6, 2.0])
        self.assertFalse(wide["unexplained_loss"])
        self.assertEqual(code(good=GOOD, wide=wide), 4)

    def test_loss_of_two_percent_with_a_narrow_interval(self):
        self.assertEqual(code(slow=board([5.0] * 8, [5.1] * 8)), 1)
        self.assertEqual(code(same=board([5.0] * 8, [5.04] * 8)), 0)

    def test_other_failures(self):
        self.assertEqual(code(different=board([5.0] * 8, [5.0] * 8, session="b")), 1)
        self.assertEqual(code(good=GOOD, busy={**GOOD, "foreign_cpu": 0.06}), 3)
        self.assertEqual(code(high={**GOOD, "added_seconds": 0.006}), 1)


class Pairs(unittest.TestCase):
    def test_added_pairs_stay_below_the_deadline(self):
        class Fake:
            def __init__(self, seconds):
                self.pair_wall, self.rows = seconds, {"base": [0]}

            def pair(self):
                clock[0] += self.pair_wall
                self.rows["base"].append(0)
        clock, boards = [0.0], [Fake(400), Fake(20), Fake(100)]
        ov.add_pairs(boards, lambda: clock[0], 500)
        self.assertLess(clock[0], 500)
        self.assertEqual([len(b.rows["base"]) for b in boards], [1, 5, 5])


class Code(unittest.TestCase):
    def program(self, **changes):
        code = {f"bool kr::grid_router::GridRouter::{part}kr::Ctx&)": [["mov 0x10(%rax),%rcx", "add $0x20,%rcx", "ret"]]
                for part in ov.SEARCH_CODE}
        code.update({f"bool kr::grid_router::GridRouter::{k}(kr::Ctx&)": v for k, v in changes.items()})
        return code

    def test_same_code_and_moved_fields(self):
        base = self.program()
        self.assertTrue(ov.compare_code(base, self.program())["same"])
        moved = ov.compare_code(base, self.program(search=[["mov 0x78(%rax),%rcx", "add $0x20,%rcx", "ret"]]))
        self.assertEqual((moved["same"], moved["field_offset_shifts"]), (True, [104]))

    def test_other_code(self):
        base = self.program()
        for lines in (["mov 0x10(%rax),%rdx", "add $0x20,%rcx", "ret"], ["mov 0x10(%rax),%rcx", "ret"],
                      ["mov 0x78(%rax),%rcx", "add $0x21,%rcx", "ret"]):
            self.assertFalse(ov.compare_code(base, self.program(search=[lines]))["same"])

    def test_missing_function(self):
        new = self.program()
        new.pop("bool kr::grid_router::GridRouter::search(kr::Ctx&)")
        self.assertFalse(ov.compare_code(self.program(), new)["same"])
        self.assertFalse(ov.compare_code({}, {})["same"])


if __name__ == "__main__":
    unittest.main()
