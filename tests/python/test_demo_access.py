# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
from copy import deepcopy
import importlib.util
import json
from pathlib import Path
import unittest

HERE = Path(__file__).resolve().parents[2] / "bench/sweeps/2026-12-19_c10-demo-access"
SPEC = importlib.util.spec_from_file_location("demo_access", HERE / "demo_access.py")
access = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(access)


class DemoAccessTest(unittest.TestCase):
    def test_all_open_pads_and_only_those_pads(self):
        groups = access.targets()
        self.assertEqual({name: len(nets) for name, nets in groups.items()},
                         {"StickHub": 3, "interf_u": 2, "video": 22})
        self.assertEqual(sum(len(pads) for nets in groups.values() for pads in nets.values()), 30)
        self.assertEqual(groups["video"]["/DQ1"], ["U24-22", "U10-93"])
        self.assertNotIn("/TVG1", groups["video"])
        self.assertNotIn("/CLKCDA", groups["video"])

    def test_reject_incomplete_evidence(self):
        data = json.loads((HERE / "results.json").read_text())
        access.check(data)
        for key, value in [("new_violations", ["short"]), ("class_width_issues", ["width"]),
                           ("dsn_body_sha256", "wrong"), ("router_exit", 3)]:
            with self.subTest(key=key):
                bad = deepcopy(data)
                bad["StickHub"]["selected"][key] = value
                with self.assertRaises(ValueError):
                    access.check(bad)

    def test_two_gaps_on_one_net_need_both_pads(self):
        data = json.loads((HERE / "results.json").read_text())
        data["video"]["targets"]["/DQ1"].pop()
        with self.assertRaises(ValueError):
            access.check(data)

    def test_no_credit_for_missing_or_open_net(self):
        data = json.loads((HERE / "results.json").read_text())
        for missing in (True, False):
            with self.subTest(missing=missing):
                bad = deepcopy(data)
                counts = bad["StickHub"]["selected"]["open_by_target"]
                if missing:
                    del counts["+1V8"]
                else:
                    counts["+1V8"] = 1
                with self.assertRaises(ValueError):
                    access.check(bad)

    def test_selective_recovery_and_tradeoffs(self):
        data = json.loads((HERE / "results.json").read_text())
        for name, mode, changes in [
                ("StickHub", "fixed", {"+1V8": 2}),
                ("StickHub", "narrow", {}),
                ("interf_u", "fixed", {}),
                ("video", "fixed", {"/graphic/HDREFOUT": 1, "/TVG3": 1, "/CSYNC-OUT": 1, "/X_CLK": 1,
                                    "/DQ5": -1, "/BE-2": -1, "/ADR4": -1, "/PTWR": -1}),
                ("video", "narrow", {"/graphic/HDREFOUT": 1, "/TVG3": 1, "/X_CLK": 1})]:
            before = data[name]["default_open"]
            after = data[name][mode]["open_by_target"]
            self.assertEqual({n: before[n] - after[n] for n in before if before[n] != after[n]},
                             changes)
        self.assertEqual(data["video"]["fixed"]["routed"], 1434)
        self.assertEqual(data["StickHub"]["narrow"]["routed"], 222)

    def test_reject_changed_background_and_bad_total(self):
        data = json.loads((HERE / "results.json").read_text())
        for key, value in [("other_copper_changed", ["/DQ1"]), ("other_copper_changed", None),
                           ("routed", 1458)]:
            with self.subTest(key=key):
                bad = deepcopy(data)
                bad["video"]["narrow"][key] = value
                with self.assertRaises(ValueError):
                    access.check(bad)

    def test_require_explanation_for_each_gap_on_rerouted_nets(self):
        data = json.loads((HERE / "results.json").read_text())
        data["video"]["fixed"]["explain"]["/DQ1"].pop()
        with self.assertRaises(ValueError):
            access.check(data)

    def test_one_pad_cannot_explain_both_gaps(self):
        data = json.loads((HERE / "results.json").read_text())
        pads = data["video"]["fixed"]["explain"]["/DQ1"]
        pads[1] = deepcopy(pads[0])
        with self.assertRaises(ValueError):
            access.check(data)

    def test_selected_count_must_match_router_and_kicad(self):
        data = json.loads((HERE / "results.json").read_text())
        self.assertEqual({name: row["selected"]["routed"] for name, row in data.items()},
                         {"StickHub": 11, "interf_u": 3, "video": 58})
        data["video"]["selected"]["routed"] -= 1
        with self.assertRaises(ValueError):
            access.check(data)

    def test_copper_trace_records_video_gains_and_losses(self):
        data = json.loads((HERE / "results.json").read_text())
        vt = data["video"]["copper_trace"]
        self.assertEqual(vt["clearance_um"], 200.0)
        self.assertEqual(vt["grid_um"], {"fixed": 90.7143, "narrow": 100.0})
        self.assertEqual(set(vt["nets"].keys()), {
            "/graphic/HDREFOUT", "/TVG3", "/CSYNC-OUT", "/X_CLK",
            "/DQ5", "/BE-2", "/ADR4", "/PTWR",
        })
        # /PTWR lost U24-12 to U11-108 via direct overlap with /CSYNC-OUT and /DQ1.
        ptwr = vt["nets"]["/PTWR"]
        self.assertEqual(ptwr["groups_ref"], [["U11-108", "U24-12"], ["U23-16"]])
        self.assertEqual(ptwr["groups_fixed"], [["U11-108"], ["U23-16"], ["U24-12"]])
        self.assertEqual(ptwr["segments_ref"], 3)
        self.assertEqual(ptwr["segments_fixed"], 0)
        self.assertEqual(set(ptwr["removed_ref_conflicts_in_fixed_um"].keys()),
                         {"/CSYNC-OUT", "/DQ1"})
        # /CSYNC-OUT closed U24-13 in fixed by crossing vacated /PTWR and /DQ5 corridors.
        csync = vt["nets"]["/CSYNC-OUT"]
        self.assertEqual(csync["groups_fixed"], [["R30-2", "U22-9", "U24-13", "U9-8"]])
        self.assertEqual(csync["groups_narrow"], [["R30-2", "U22-9", "U9-8"], ["U24-13"]])
        self.assertIn("/PTWR", csync["added_fixed_conflicts_in_narrow_um"])
        self.assertIn("/DQ5", csync["added_fixed_conflicts_in_narrow_um"])
        # /ADR4 and /BE-2 lost their 3-segment connections with zero copper intrusion.
        for net, pair in (("/ADR4", ["U23-43", "U24-139"]), ("/BE-2", ["U23-36", "U24-146"])):
            rec = vt["nets"][net]
            self.assertEqual(rec["groups_ref"][0], pair)
            self.assertEqual(rec["segments_ref"], 3)
            self.assertEqual(rec["segments_fixed"], 0)
            self.assertEqual(rec["removed_ref_conflicts_in_fixed_um"], {})
        # /DQ5 closed U10-97 while losing both U11-94 and U24-26.
        dq5 = vt["nets"]["/DQ5"]
        self.assertEqual(dq5["groups_ref"][1], ["U10-97"])
        self.assertIn("U10-97", dq5["groups_fixed"][0])
        self.assertEqual(dq5["groups_fixed"][1:], [["U11-94"], ["U24-26"]])
        self.assertIn("/DQ1", dq5["removed_ref_conflicts_in_fixed_um"])
        self.assertIn("/CSYNC-OUT", dq5["removed_ref_conflicts_in_fixed_um"])

    def test_copper_trace_records_stickhub_grid_phase_gain(self):
        data = json.loads((HERE / "results.json").read_text())
        st = data["StickHub"]["copper_trace"]
        self.assertEqual(st["clearance_um"], 150.0)
        self.assertEqual(st["grid_um"], {"fixed": 74.7059, "narrow": 74.7059})
        self.assertNotEqual(st["x_phase_um"]["fixed"], st["x_phase_um"]["narrow"])
        p1v8 = st["nets"]["+1V8"]
        self.assertEqual(p1v8["groups_fixed"], [sorted([
            "C11-1", "C12-1", "C13-1", "C4-1", "U1-21", "U1-25", "U1-28", "U1-6",
        ])])
        self.assertEqual(p1v8["added_fixed_conflicts_in_ref_um"], {})
        self.assertEqual(p1v8["added_fixed_conflicts_in_narrow_um"], {})
        self.assertEqual(p1v8["vias_fixed"], 0)

    def test_reject_invalid_copper_trace(self):
        data = json.loads((HERE / "results.json").read_text())
        bad = deepcopy(data)
        del bad["video"]["copper_trace"]
        with self.assertRaises(ValueError):
            access.check(bad)

        bad2 = deepcopy(data)
        del bad2["video"]["copper_trace"]["nets"]["/PTWR"]
        with self.assertRaises(ValueError):
            access.check(bad2)

        bad3 = deepcopy(data)
        bad3["video"]["copper_trace"]["nets"]["/PTWR"]["groups_fixed"] = [["U11-108", "U24-12"], ["U23-16"]]
        with self.assertRaises(ValueError):
            access.check(bad3)

        bad4 = deepcopy(data)
        bad4["StickHub"]["copper_trace"]["nets"]["+1V8"]["added_fixed_conflicts_in_ref_um"] = None
        with self.assertRaises(ValueError):
            access.check(bad4)


if __name__ == "__main__":
    unittest.main()
