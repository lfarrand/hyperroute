# SPDX-License-Identifier: AGPL-3.0-or-later
import copy
import json
from pathlib import Path
import unittest

from graphics_verdict import adjudicate
from native_contacts import key


class PhysicalWitnessTests(unittest.TestCase):
    def setUp(self):
        pc = json.loads(Path(__file__).with_name("windows-views.json").read_text())["esp_prog"]
        self.profile = pc["profiles"]["windows"]
        self.graphics, self.pad = set(pc["target_graphics"]), pc["pad"]
        self.sample = {"views":copy.deepcopy(self.profile["views"]),
                       "native_graphic_contacts":copy.deepcopy(self.profile["contacts"]),
                       "copper_sha256":self.profile["copper_sha256"]}
        self.assertTrue(self.matches("control"))

    def matches(self, arm):
        return adjudicate(self.sample, {"windows":self.profile}, arm, self.graphics, self.pad)["matching_controls"]

    def graphics_fix(self):
        for v in self.sample["views"].values():
            for d in v.values():
                for w in list(d):
                    if any(uuid in w for uuid in self.graphics):
                        del d[w]
        self.sample["native_graphic_contacts"] = {uuid:{} for uuid in self.graphics}
        self.assertTrue(self.matches("graphics"))

    def test_same_pad_rule_count_and_net_different_track(self):
        self.graphics_fix()
        for view in self.sample["views"].values():
            gained = view["only_right"]
            witness = next(w for w in gained if self.pad in w and '"PCB_TRACK"' in w)
            rule, detail, pair = json.loads(witness)
            track = next(i for i in pair if i[0] == "PCB_TRACK")
            track[-1][0][0] += 1  # 1 nm change to the same geometric witness
            gained[key([rule, detail, sorted(pair,key=key)])] = gained.pop(witness)
        self.assertFalse(self.matches("graphics"))

    def test_missing_residual_and_unrelated_stripped_only_witness(self):
        self.graphics_fix()
        view = self.sample["views"]["physical"]
        witness = next(iter(view["only_right"]))
        count = view["only_right"].pop(witness)
        self.assertFalse(self.matches("graphics"))
        view["only_right"][witness] = count
        view["only_left"][witness] = 1
        self.assertFalse(self.matches("graphics"))

    def test_extra_multiplicity_and_different_contact(self):
        view = self.sample["views"]["physical"]["only_right"]
        witness = next(iter(view))
        view[witness] += 1
        self.assertFalse(self.matches("control"))
        view[witness] -= 1
        contacts = next(c for c in self.sample["native_graphic_contacts"].values() if c)
        contacts["different physical track"] = contacts.pop(next(iter(contacts)))
        self.assertFalse(self.matches("control"))


if __name__ == "__main__":
    unittest.main()
