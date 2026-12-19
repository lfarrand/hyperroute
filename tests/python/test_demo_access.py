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
        for name, mode, recovered in [
                ("StickHub", "fixed", {"+1V8": 2}),
                ("interf_u", "fixed", {}),
                ("video", "narrow", {"/graphic/HDREFOUT": 1, "/TVG3": 1, "/X_CLK": 1})]:
            before = data[name]["default_open"]
            after = data[name][mode]["open_by_target"]
            self.assertEqual({n: before[n] - after[n] for n in before if before[n] != after[n]},
                             recovered)
        video = data["video"]
        fixed = video["fixed"]["open_by_target"]
        self.assertEqual({n for n, v in fixed.items() if v > video["default_open"][n]},
                         {"/DQ5", "/BE-2", "/ADR4", "/PTWR"})
        self.assertEqual(video["fixed"]["routed"], 1434)
        self.assertEqual(data["StickHub"]["narrow"]["routed"], 222)

    def test_reject_changed_background_and_bad_total(self):
        data = json.loads((HERE / "results.json").read_text())
        for key, value in [("other_copper_changed", ["/DQ1"]), ("routed", 1458)]:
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

    def test_selected_count_must_match_router_and_kicad(self):
        data = json.loads((HERE / "results.json").read_text())
        data["video"]["selected"]["routed"] -= 1
        with self.assertRaises(ValueError):
            access.check(data)
