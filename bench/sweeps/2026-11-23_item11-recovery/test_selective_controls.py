import unittest

from selective_controls import verify_grants


def sample(**changes):
    event = dict(pass_=3, net=7, previous=11, current=10, after=5, total_before=20, total_after=15,
                 routed_before=1, routed_after=1, new_conflict=0, cancelled=0, reserved=65536,
                 fine=65000, coarse=536, board_charge=65536, guided_prev=2, guided_last=3,
                 corridors=0, kept=0)
    event["pass"] = event.pop("pass_")
    event.update(changes)
    note = "selective release " + " ".join(f"{k}={v}" for k, v in event.items())
    return dict(notes=[note], expansions=70000,
                phases=[dict(phase="negotiate 3", expansions=70000, coarse_expansions=1000)])


class SelectiveControlsTest(unittest.TestCase):
    def test_full_allowance_is_charged_on_rollback(self):
        self.assertEqual(verify_grants(sample())[0]["board_charge"], 65536)

    def test_guard_rejects_bad_eligibility_and_hidden_or_excess_work(self):
        for changes in (dict(guided_prev=1), dict(previous=0), dict(corridors=1), dict(kept=1),
                        dict(board_charge=65000), dict(fine=65001, board_charge=65537)):
            with self.subTest(changes=changes), self.assertRaises(ValueError):
                verify_grants(sample(**changes))

    def test_only_one_grant_for_a_net(self):
        router = sample()
        event = sample(**{"pass": 4}, guided_prev=3, guided_last=4, reserved=131072)
        router["notes"].extend(event["notes"])
        router["phases"].append(dict(phase="negotiate 4", expansions=70000, coarse_expansions=1000))
        router["expansions"] += 70000
        with self.assertRaisesRegex(ValueError, "invalid grant"):
            verify_grants(router)


if __name__ == "__main__":
    unittest.main()
