# SPDX-License-Identifier: AGPL-3.0-or-later
import unittest

from resolve import attribute


class PhaseAttribution(unittest.TestCase):
    def setUp(self):
        self.raw = "run\t1\t1\t0\t1\t0\npc\t8\t0x100\npc\t10\t0x100\nexternal\t19\npc\t30\t0x104\n"
        self.log = "hr_phase\t10\tsetup\nhr_phase\t20\tsecond chance\nhr_phase\t30\trouter finalization\n"
        self.report = {"phases": [{"phase": "setup"}, {"phase": "second chance"}]}

    def resolve(self, raw, log):
        def sites(pcs):
            self.assertEqual(pcs, [0x100, 0x104])
            return {p: ("search_window", "router_search.cpp", p) for p in pcs}
        return attribute(raw, log, self.report, sites)

    def test_transition_tick_belongs_to_new_phase(self):
        result = self.resolve(self.raw, self.log)
        self.assertEqual(result["active_samples"], 4)
        self.assertEqual([r["samples"] for r in result["phases"]], [1, 2, 0, 1])
        self.assertEqual(result["phases"][1]["sites"][1]["function"], "(external)")

    def test_reject_mismatched_phase_and_unordered_tick(self):
        with self.assertRaisesRegex(ValueError, "phase transitions"):
            self.resolve(self.raw, self.log.replace("second chance", "repair"))
        with self.assertRaisesRegex(ValueError, "unordered samples"):
            self.resolve(self.raw.replace("external\t19", "external\t9"), self.log)

    def test_reject_missing_header_and_bad_record(self):
        with self.assertRaisesRegex(ValueError, "missing sampling header"):
            self.resolve("", self.log)
        with self.assertRaisesRegex(ValueError, "invalid instruction"):
            self.resolve(self.raw.replace("external\t19", "pc\t19"), self.log)
