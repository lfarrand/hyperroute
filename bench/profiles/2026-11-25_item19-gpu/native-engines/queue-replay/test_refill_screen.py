# SPDX-License-Identifier: AGPL-3.0-or-later
import unittest
from refill_screen import trial_order, verify


class RefillScreenTest(unittest.TestCase):
    def test_all_arms_once_per_round_per_capture(self):
        records = [{"file": f"refill-{w}.bin"} for w in range(13, 21)]
        schedule = trial_order(records)
        self.assertEqual(schedule, trial_order(records))
        self.assertEqual(len(schedule), 192)
        self.assertEqual(len(set(schedule)), 192)
        for r in range(8):
            for record in records:
                self.assertEqual({mode for rnd, name, mode in schedule if (rnd, name) == (r, record["file"])},
                                 {"cpu", "resident", "staged"})

    def test_accept_only_the_confirmed_key_count_and_time(self):
        trial = (1, "refill-13.bin", "resident")
        record = {"keys": 5993}
        row = dict(round=1, file=trial[1], mode=trial[2], stdout="ok resident 5993 1.25", host_ms=1.25)
        verify(row, trial, record)
        for change in (dict(round=0), dict(mode="cpu"), dict(stdout="ok staged 5993 1.25"),
                       dict(stdout="ok resident 5992 1.25"), dict(stdout="unexpected"), dict(host_ms=1.3),
                       dict(stdout="ok resident 5993 inf", host_ms=float("inf")),
                       dict(stdout="ok resident 5993 -2", host_ms=-2)):
            with self.subTest(change=change), self.assertRaises(ValueError):
                verify({**row, **change}, trial, record)


if __name__ == "__main__":
    unittest.main()
