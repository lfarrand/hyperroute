# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Offline consistency checks for the M1 Max qualification tables."""
import itertools
import json
import math
from pathlib import Path
import re
import unittest


ROOT = Path(__file__).resolve().parents[2]
SWEEP = ROOT / "bench/sweeps/2026-12-30_m1max-item257-and-item249-qual"
BASE = "2829a362f608ff4308aba81e9cd347aa33ee9af8"
DEMOS = {"StickHub", "coldfire", "complex_hierarchy", "ecc83-pp", "interf_u",
         "multichannel_mixer-unrouted", "pic_programmer", "video"}
# Queries, rejected paths and through vias at the pinned commit.
SURFACE = {
    "slotted": (8, 0, 0), "unslotted": (5, 1, 0), "undersized": (5, 1, 0),
    "four-layer": (12, 0, 1), "via-crossing": (12, 0, 1), "inner-track": (20, 0, 2),
    "front-slot": (4, 0, 0), "front-flat": (1, 1, 0), "raised-no-credit": (1, 1, 0),
    "coldfire": (8, 0, 0), "video": (8, 0, 0), "multichannel_mixer-unrouted": (24, 0, 0),
}


class QualificationRecords(unittest.TestCase):
    def record(self, item):
        data = json.loads((SWEEP / f"item{item}_results.json").read_text(encoding="utf-8"))
        self.assertEqual(data["schema_version"], 1)
        self.assertEqual(data["item"], item)
        self.assertEqual(data["base_commit"], BASE)
        self.assertEqual(data["platform"], "macos-arm64")
        self.assertEqual(data["hardware"], "Apple M1 Max")
        for key in ("kicad_cli", "pcbnew", "dsn_host_version"):
            self.assertEqual(data[key], "10.0.9")
        return data

    def digest(self, value):
        self.assertIsNotNone(re.fullmatch("[0-9a-f]{64}", value))
        self.assertNotEqual(value, "0" * 64)

    def counts(self, row):
        for key in ("routed", "total", "vias", "expansions"):
            self.assertIs(type(row[key]), int)
            self.assertGreaterEqual(row[key], 0)
        self.assertGreater(row["total"], 0)
        self.assertLessEqual(row["routed"], row["total"])
        if row["routed"]:
            self.assertGreater(row["expansions"], 0)

    def test_permutations(self):
        data = self.record(257)
        self.assertEqual(set(data["demos"]), DEMOS)
        self.assertEqual(data["contract_schema_version"], 1)
        for source in data["demos"].values():
            self.digest(source["sha256"])
            if source["project_sha256"] is not None:
                self.digest(source["project_sha256"])
        rows = data["groups"]
        self.assertEqual({r["board"] for r in rows}, DEMOS | {"cross-bga", "cross-header"})
        self.assertEqual(len({(r["board"], r["group"]["name"]) for r in rows}), len(rows))
        self.assertEqual(len(rows), 13)
        self.assertEqual(sum(len(r["trials"]) for r in rows), 46)
        for board in ("cross-bga", "cross-header"):
            self.assertEqual({r["group"]["name"] for r in rows if r["board"] == board},
                             {"bank0", "bank1"})
        for row in rows:
            group = row["group"]
            with self.subTest(board=row["board"], group=group["name"]):
                self.assertEqual(group["type"], "pins")
                self.assertTrue(group["ref"])
                pins = group["pins"]
                self.assertTrue(2 <= len(pins) <= 8)
                self.assertEqual(row["pin_count"], len(pins))
                self.assertEqual(len(set(pins)), len(pins))
                self.assertEqual(set(row["nets"]), set(pins))
                self.assertEqual(len(set(row["nets"].values())), len(pins))
                trials = row["trials"]
                self.assertEqual(row["permutations"], math.factorial(len(pins)))
                self.assertEqual([tuple(t["destinations"]) for t in trials],
                                 list(itertools.permutations(pins)))
                self.assertEqual(row["max_expansions"], 1_000_000)
                self.assertEqual(row["default_index"], 0)
                self.assertIs(row["default_byte_identical"], True)
                self.assertIs(row["identical_1t_4t"], True)
                original = trials[0]
                self.assertEqual(original["ses_1t"], row["base_ses"])
                for trial in trials:
                    self.counts(trial)
                    self.assertEqual(trial["total"], original["total"])
                    self.assertEqual(trial["opens"], trial["total"] - trial["routed"])
                    self.assertEqual(trial["opens"], original["opens"] - trial["closed"] + trial["lost"])
                    self.assertGreater(trial["wire_mm"], 0)
                    self.assertEqual(trial["new_drc"], 0)
                    self.assertEqual(trial["imported_drc"], trial["baseline_drc"])
                    self.digest(trial["dsn_sha256"])
                    self.digest(trial["ses_1t"])
                    self.assertEqual(trial["ses_1t"], trial["ses_pool_4t"])
                    if trial["stopped_early"]:
                        self.assertIsNone(trial["ses_router_4t"])
                        self.assertGreaterEqual(trial["expansions"], row["max_expansions"])
                    else:
                        self.assertEqual(trial["ses_router_4t"], trial["ses_1t"])
                best = min(trials, key=lambda t: (t["opens"], t["vias"], t["wire_mm"]))
                self.assertEqual(row["best_index"], trials.index(best))
                self.assertEqual(row["delta_opens"], best["opens"] - original["opens"])
                self.assertEqual(row["kicad_delta_opens"], best["kicad_opens"] - original["kicad_opens"])
                expected = 0 if row["board"] in DEMOS else -2
                self.assertEqual(row["delta_opens"], expected)
                self.assertEqual(row["kicad_delta_opens"], expected)

    def test_surface(self):
        cases = self.record(249)["cases"]
        self.assertCountEqual([c["board"] for c in cases], SURFACE.keys())
        for case in cases:
            with self.subTest(board=case["board"]):
                self.digest(case["dsn_sha256"])
                domains = case["domains"]
                self.assertTrue({"HV", "LV"} <= domains.keys())
                self.assertTrue(all(domains.values()))
                if case["board"] in DEMOS:
                    self.assertEqual(case["kind"], "demo subset")
                    self.assertEqual(case["source"], self.record(257)["demos"][case["board"]])
                    self.assertEqual(set(case["pins"]), set(itertools.chain(*domains.values())))
                self.assertEqual(case["working_voltage_v"], 400)
                distances = (2.5, 6.4) if case["board"] in DEMOS else (0.5, 5.5)
                self.assertEqual((case["clearance_mm"], case["creepage_mm"]), distances)
                self.assertEqual(case["slot_min_mm"], 0.8)
                self.assertIs(case["identical_1t_4t"], True)
                self.assertIs(case["default_byte_identical"], True)
                default, surface = case["default"], case["surface_1t"]
                self.assertEqual(default["ses_sha256"], case["default_repeat_ses"])
                self.assertEqual(default["queries"], 0)
                self.assertEqual(surface, case["surface_4t"])
                self.assertEqual(surface["workers"], 1)
                self.assertEqual(surface["total"], default["total"])
                self.assertEqual(case["delta_routed"], surface["routed"] - default["routed"])
                self.assertEqual((surface["queries"], surface["rejections"], surface["vias"]),
                                 SURFACE[case["board"]])
                for run, outputs in ((default, ["imported"]), (surface, ["imported", "native"])):
                    self.counts(run)
                    self.digest(run["ses_sha256"])
                    for key in outputs:
                        audit = run[key]
                        self.assertEqual(audit["new_drc"], 0)
                        self.assertEqual(audit["kicad_opens"], run["total"] - run["routed"])
                        self.assertEqual(audit["insulation_violations"], 0)
                        self.assertEqual(audit["unknown"], 0)
                        self.assertCountEqual([sorted(p["between"]) for p in audit["pairs"]],
                                              [list(p) for p in itertools.combinations(sorted(domains), 2)])
                        for pair in audit["pairs"]:
                            self.assertEqual(pair["result"], "pass")
                            self.assertGreaterEqual(pair["air_distance_mm"], case["clearance_mm"])
                            self.assertGreaterEqual(pair["surface_distance_mm"], case["creepage_mm"])
