# SPDX-License-Identifier: AGPL-3.0-or-later
import json
import os
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import region_agreement as ra


class RegionAgreement(unittest.TestCase):
    def test_split_and_anchors(self):
        cases = json.loads((ra.LABELS / "labels.json").read_text(encoding="utf-8"))
        by_name = {Path(c["file"]).stem: c for c in cases}
        self.assertEqual(len(cases), 29)
        self.assertEqual(len(by_name), 29)
        self.assertEqual({c["split"] for c in cases}, {"calibration", "verification"})
        self.assertEqual({c["split"] for key, c in by_name.items() if key.startswith("fb_t2q_")},
                         {"verification"})
        self.assertEqual(by_name["flat_hierarchy"]["split"], by_name["pic_programmer"]["split"])
        motor = by_name["splitflap_driver"]
        self.assertEqual(motor["split"], "calibration")
        self.assertEqual(set(motor["channels"]), set("ABCDEF"))
        for channel, (connector, *drivers) in motor["channels"].items():
            self.assertEqual(len(drivers), 4)
            self.assertTrue(connector.startswith("J"))
            for phase in "ABCD":
                self.assertEqual(motor["nets"][f"/OUT_{channel}_PHASE_{phase}"], "switching_node")
        self.assertEqual(motor["channels"]["B"][1:], ["U2", "U2", "U6", "U6"])
        self.assertEqual(motor["channels"]["E"][1:], ["U8", "U8", "U10", "U10"])

    def test_separate_motor_verification(self):
        case = json.loads((ra.LABELS / "buildbotics.json").read_text(encoding="utf-8"))
        self.assertEqual(case["split"], "verification")
        self.assertEqual(case["source"]["sha256"],
                         "ebb04cd1dbe209d47549058fcfb60bf4d0a0e031e51e54984329804ec1b61733")
        self.assertEqual(case["driver_pins"]["outputs"], [37, 30, 28, 21])
        self.assertEqual(set(case["channels"]), set("0123"))
        logic = [case["controller"]]
        nets = {}
        # Read the switch pairs in connector pin order, not reference order.
        for key, row in enumerate(("U1 J1 Q1 Q2 Q3 Q4", "U9 J7 Q12 Q14 Q11 Q13",
                                   "U11 J8 Q16 Q18 Q15 Q17", "U12 J9 Q20 Q22 Q19 Q21")):
            channel = case["channels"][str(key)]
            self.assertEqual([channel["driver"], channel["connector"], *channel["switches"]],
                             row.split())
            self.assertEqual(case["regions"][f"motor{key}"], ["power", row])
            logic.extend(channel["buffers"])
            for signal in ("step", "dir", "cs"):
                nets[f"/Microprocessor/{signal}_{key}"] = "control_or_enable"
            for switch, pin in zip(channel["switches"], ("S1", "D1", "S1", "D1")):
                nets[f"Net-({switch}A-{pin})"] = "switching_node"
        self.assertCountEqual(logic, ["U3", "U17", "U18", "U19", "U20", "U21", "U22", "U23", "U24"])
        self.assertEqual(case["regions"]["logic"], ["digital", " ".join(logic)])
        self.assertEqual(case["nets"], nets)

    def test_missing_evidence_merged_blocks_and_unlabelled_cases(self):
        case = dict(regions={"a": ["power", "U1 U2"], "b": ["power", "U3"], "c": ["digital", "U4"]},
                    nets={"CLK": "clock_or_high_speed", "A": "unknown", "B": "power_rail"},
                    excluded={"J1": "ambiguous", "X1": "unknown"})
        report = dict(total_parts=7, total_nets=4, nets=[dict(name="B", role="digital_signal")],
                      regions=[dict(kind="power", member_refs=["U1", "U2", "U3", "J1", "C1"],
                                    evidence=dict(has_evidence=True)),
                               dict(kind="digital", member_refs=["U4"], evidence=dict(has_evidence=False))])
        counts, errors = ra.score(case, report)
        self.assertEqual((counts["part_ok"], counts["part"], counts["part_missing"]), (3, 4, 1))
        self.assertEqual((counts["region_ok"], counts["region_missing"]), (0, 1))
        self.assertEqual((counts["net"], counts["net_missing"], counts["net_unknown"]), (2, 1, 1))
        self.assertIn("region a | power U1 U2 | power U1 U2 U3", errors)
        self.assertIn("part U4 | digital | unclassified", errors)
        self.assertIn("net B | power_rail | digital_signal", errors)
        self.assertEqual(len(errors), 6)
        self.assertIn("3/4 | 0/3 | 0/2 | 7/4 | 1/0 | 1/1 | 1/1/1", ra.summary("example", "fixture", counts))
        case["excluded"]["U2"] = "unknown"
        with self.assertRaisesRegex(ValueError, "U2"):
            ra.score(case, report)

    def test_read_only_exports(self):
        exe = os.environ.get("KR_ROUTER")
        if not exe:
            self.skipTest("Set KR_ROUTER to the built program")
        with tempfile.TemporaryDirectory() as tmp:
            dest = Path(tmp) / "test.svg"
            empty, _ = ra.export(exe, ra.LABELS / "empty.kicad_pcb", dest)
            self.assertEqual(empty["total_parts"], 1)
            self.assertFalse(empty["regions"][0]["evidence"]["has_evidence"])
            cases = json.loads((ra.LABELS / "labels.json").read_text(encoding="utf-8"))
            motor = next(c for c in cases if c["file"].endswith("/splitflap_driver.kicad_pcb"))
            ra.measure(exe, None, Path(tmp), [motor])
            rows = (Path(tmp) / "results.md").read_text(encoding="utf-8")
            self.assertIn("| splitflap_driver | calibration |", rows)
            self.assertIn("/16 |", rows)
            self.assertIn("/53 | 65/83 |", rows)
            self.assertIn("splitflap_driver.svg", (Path(tmp) / "svg.sha256").read_text(encoding="utf-8"))
            self.assertIn("<title>U10</title>", (Path(tmp) / "splitflap_driver.svg").read_text(encoding="utf-8"))


if __name__ == "__main__":
    unittest.main()
