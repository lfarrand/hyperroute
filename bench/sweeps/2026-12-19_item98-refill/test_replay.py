# SPDX-License-Identifier: AGPL-3.0-or-later
"""Check the item 98 evidence without a router or a KiCad installation."""
import json
import unittest

from replay import HERE, repair


class RefillTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.cases = {(r["board"], r["mode"]): r for r in json.loads((HERE / "groups.json").read_bytes())}

    def test_only_the_verified_session_can_receive_the_patch(self):
        # A matching net name alone must never select this board-specific change.
        with self.assertRaisesRegex(ValueError, "wrong session"):
            repair(b"(net /X_IRQ\n")

    def test_power_groups_account_for_every_gap(self):
        saved = HERE.parent / "2026-12-18_item98-pour-layer-cost/retained.json"
        for row in json.loads(saved.read_bytes()):
            case = self.cases[row["board"], row["mode"]]
            self.assertEqual(row["session_sha256"], case["session_sha256"])
            self.assertEqual(row["score"]["unconnected"], case["opens"])
            for net, gap in row["excess_kicad_opens"].items():
                with self.subTest(board=row["board"], mode=row["mode"], net=net):
                    parts = case["groups"][net]
                    self.assertEqual(gap, len(parts) - 1 - row["router_opens"].get(net, 0))
                    self.assertTrue(all(g["pads"] for g in parts))
                    pads = [p for g in parts for p in g["pads"]]
                    self.assertEqual(len(pads), len(set(pads)))

    def test_open_power_pads_without_zone_contact(self):
        video = self.cases["video", "after"]["groups"]
        for net, expected in (("GND", ["U9-4"]), ("+5V", ["L2-1", "U22-12", "U22-89", "U24-60"])):
            isolated = [p for g in video[net] if not g["zone"] for p in g["pads"]]
            self.assertEqual(expected, isolated)
        cold = self.cases["kit-dev-coldfire-xilinx_5213", "after"]["groups"]
        for net, count in (("GND", 6), ("+3.3V", 5)):
            self.assertEqual(count, len(cold[net]))
            self.assertTrue(all(g["zone"] for g in cold[net]))

    def test_signal_repair_preserves_power_groups(self):
        control, cost, fixed = (self.cases["video", m] for m in ("before", "after", "repair"))
        self.assertEqual([["RR5-4", "U11-109"], ["U24-11"]], [g["pads"] for g in cost["groups"]["/X_IRQ"]])
        self.assertEqual(control["groups"]["/X_IRQ"][0]["pads"], fixed["groups"]["/X_IRQ"][0]["pads"])
        self.assertEqual(1, len(fixed["groups"]["/X_IRQ"]))
        self.assertEqual(cost["opens"] - 1, fixed["opens"])
        self.assertEqual(0, fixed["violations"])
        for net in ("GND", "+5V"):
            self.assertEqual(cost["groups"][net], fixed["groups"][net])


if __name__ == "__main__":
    unittest.main()
