# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Verify recovered item-24 / completeness-gaps net-level evidence for plan item 14 (step 24).

Cross-checks bench/sweeps/2026-11-23_item14-region-fixtures/evidence.json against the saved
upstream repository artifacts (no KiCad required, no PC timing run, no private sources).
"""
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
ART_DIR = os.path.join(ROOT, "bench", "sweeps", "2026-11-23_item14-region-fixtures")


def read_json(rel):
    with open(os.path.join(ROOT, *rel.split("/")), encoding="utf-8") as f:
        return json.load(f)


def read_text(rel):
    with open(os.path.join(ROOT, *rel.split("/")), encoding="utf-8") as f:
        return f.read()


def sha256_lf(rel):
    with open(os.path.join(ROOT, *rel.split("/")), "rb") as f:
        data = f.read().replace(b"\r\n", b"\n")
    return hashlib.sha256(data).hexdigest()


class Item14RecoveredEvidence(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.ev = read_json("bench/sweeps/2026-11-23_item14-region-fixtures/evidence.json")

    def test_hosted_regional_screens_replay_against_the_filed_control(self):
        folder = Path(ART_DIR).with_name("2026-11-23_item14-region-screen")
        for number in (1, 2):
            with self.subTest(screen=number):
                stem = folder / f"screen-{number}"
                command = [sys.executable, str(folder / "check_screen.py"), str(stem.with_suffix(".zip")),
                           str(folder / "step18-control.json")]
                audited = json.loads(subprocess.check_output(command, text=True))
                self.assertEqual(audited, json.loads(stem.with_suffix(".json").read_text()))

    def test_upstream_evidence_files_exist_and_match_sha256(self):
        digests = self.ev["source_sha256_lf"]
        self.assertGreaterEqual(len(digests), 17)
        for rel, expected in digests.items():
            full = os.path.join(ROOT, *rel.split("/"))
            self.assertTrue(os.path.isfile(full), f"missing upstream evidence file: {rel}")
            self.assertEqual(sha256_lf(rel), expected, f"sha256 mismatch for {rel}")

    def test_interf_u_evidence_matches_saved_artifacts(self):
        iu = self.ev["boards"]["interf_u"]

        # 1. pc/0006 baseline
        pc6 = read_json("bench/history/pc/0006_2026-11-23_pr-79-plan-item-36-pads-off-the-board-not-counted_8873c92.json")
        row = next(r for r in pc6["routers"]["hyperroute"] if r["board"] == "interf_u")
        for k in ("routed", "connections", "new_violations", "vias", "expansions"):
            self.assertEqual(iu["pc0006_baseline"][k], row[k], f"interf_u pc/0006 {k}")

        # 2. completeness-gaps causes & explain report
        causes = read_json("bench/sweeps/2026-11-22_completeness-gaps/causes/interf_u.causes.json")
        self.assertEqual(iu["rules"]["default_width_um"], causes["default_width_um"])
        self.assertEqual(iu["rules"]["default_clearance_um"], causes["default_clearance_um"])
        by_net = {p["net"]: p for p in causes["pads"]}
        for net_name in ("/DONE", "/MA10"):
            got = iu["missed_nets"][net_name]
            src = by_net[net_name]
            self.assertEqual(got["explain_pad"], src["pad"])
            self.assertEqual(got["conflict_cells"], src["conflict_cells"])
            self.assertEqual(got["reverse_cells"], src["reverse_cells"])
            self.assertAlmostEqual(got["path_mm"], src["path_mm"], places=3)
            self.assertEqual(got["path_vias"], src["path_vias"])
            src_blockers = [{"net": n, "cells": c, "reverse_cells": rc} for n, c, rc in src["blockers"]]
            self.assertEqual(got["blockers"], src_blockers)

        # 3. Item-24 route summary, T1 fixed-grid, and compare markdown
        summary = read_json("bench/sweeps/2026-11-23_item24-differential-study/legality/route_and_margin_summary.json")
        for ref in ("pcb-routing", "fastroute"):
            rsum = summary["routes"][f"interf_u__{ref}"]
            for k in ("routed", "connections", "new_drc", "vias"):
                self.assertEqual(iu["reference_totals"][ref][k], rsum[k], f"interf_u {ref} {k}")
            t1 = read_json(f"bench/sweeps/2026-11-23_item24-differential-study/legality/t1_interf_u_{ref}.json")
            for k in ("routed", "connections", "existing_violations", "grid_um"):
                self.assertEqual(iu["t1_together"][ref][k], t1["together"][k])
            for entry in t1["single"]:
                net_name = entry["nets"][0]
                for k in ("routed", "connections", "existing_violations", "grid_um"):
                    self.assertEqual(iu["missed_nets"][net_name]["t1_fixed_grid"][ref][k], entry[k])

        cmp_pcb = read_text("bench/sweeps/2026-11-23_item24-differential-study/compare/interf_u__hyperroute_vs_pcb-routing.md")
        for net_name in ("/OE-", "/MA0", "/CS1-"):
            self.assertIn(f"| {net_name} |", cmp_pcb)

        # 4. E-tests and seeded negative control
        e_tests = {e["tag"]: e for e in read_json("bench/sweeps/2026-11-23_item24-differential-study/legality/e_tests.json")
                   if e["board"] == "interf_u"}
        for tag, got in iu["e_tests"].items():
            src = e_tests[tag]
            for k in ("reroute_nets", "router_routed", "unrouted_nets", "kicad_unconnected", "new_drc", "expansions"):
                self.assertEqual(got[k], src[k], f"interf_u E-test {tag} {k}")

        seeded = read_json("bench/sweeps/2026-11-22_completeness-gaps/seeded/interf_u.result.json")
        for k in ("seed_nets", "stage1_routed", "kicad_routed", "kicad_connections", "kicad_unconnected", "violations_routed"):
            self.assertEqual(iu["seeded_negative_control"][k], seeded[k])

    def test_stickhub_evidence_matches_saved_artifacts(self):
        sh = self.ev["boards"]["StickHub"]

        # 1. pc/0006 baseline
        pc6 = read_json("bench/history/pc/0006_2026-11-23_pr-79-plan-item-36-pads-off-the-board-not-counted_8873c92.json")
        row = next(r for r in pc6["routers"]["hyperroute"] if r["board"] == "StickHub")
        for k in ("routed", "connections", "new_violations", "vias", "expansions"):
            self.assertEqual(sh["pc0006_baseline"][k], row[k], f"StickHub pc/0006 {k}")

        # 2. completeness-gaps causes
        causes = read_json("bench/sweeps/2026-11-22_completeness-gaps/causes/StickHub.causes.json")
        self.assertEqual(sh["pc0006_baseline"]["router_routed"], causes["router_routed"])
        self.assertEqual(sh["pc0006_baseline"]["router_connections"], causes["router_connections"])
        self.assertEqual(sh["rules"]["default_width_um"], causes["default_width_um"])
        self.assertEqual(sh["rules"]["default_clearance_um"], causes["default_clearance_um"])
        by_pad = {p["pad"]: p for p in causes["pads"]}
        for pad_name, got in sh["missed_net"]["explain_pads"].items():
            src = by_pad[pad_name]
            self.assertEqual(src["net"], "+1V8")
            self.assertEqual(got["conflict_cells"], src["conflict_cells"])
            self.assertEqual(got["reverse_cells"], src["reverse_cells"])
            self.assertAlmostEqual(got["path_mm"], src["path_mm"], places=3)
            self.assertEqual(got["path_vias"], src["path_vias"])
            src_blockers = [{"net": n, "cells": c, "reverse_cells": rc} for n, c, rc in src["blockers"]]
            self.assertEqual(got["blockers"], src_blockers)

        # 3. Item-24 route summary and fixed-grid T1
        summary = read_json("bench/sweeps/2026-11-23_item24-differential-study/legality/route_and_margin_summary.json")
        t1_all = read_json("bench/sweeps/2026-11-23_item24-differential-study/legality/t1_fixed_grid.json")
        for ref in ("pcb-routing", "fastroute"):
            rsum = summary["routes"][f"StickHub__{ref}"]
            for k in ("routed", "connections", "new_drc", "vias"):
                self.assertEqual(sh["reference_totals"][ref][k], rsum[k], f"StickHub {ref} {k}")
            t1_entry = t1_all[f"StickHub__{ref}"]["single"][0]
            for k in ("routed", "connections", "grid_um", "existing_violations"):
                self.assertEqual(sh["missed_net"]["t1_fixed_grid"][ref][k], t1_entry[k])
        pcb_pads = [e["pad"] for e in t1_all["StickHub__pcb-routing"]["single"][0]["details"][0]["explain"]]
        self.assertEqual(sh["missed_net"]["t1_fixed_grid"]["pcb-routing"]["remaining_static_pads"], pcb_pads)

        # 4. E-tests and seeded negative control
        e_tests = {e["tag"]: e for e in read_json("bench/sweeps/2026-11-23_item24-differential-study/legality/e_tests.json")
                   if e["board"] == "StickHub"}
        for tag, got in sh["e_tests"].items():
            src = e_tests[tag]
            for k in ("reroute_nets", "router_routed", "unrouted_nets", "kicad_unconnected", "new_drc", "expansions"):
                self.assertEqual(got[k], src[k], f"StickHub E-test {tag} {k}")

        seeded = read_json("bench/sweeps/2026-11-22_completeness-gaps/seeded/StickHub.result.json")
        for k in ("seed_nets", "stage1_routed", "kicad_routed", "kicad_connections", "kicad_unconnected", "violations_routed"):
            self.assertEqual(sh["seeded_negative_control"][k], seeded[k])
        self.assertTrue(any(u[0] == "+3.3V" and "C5-1" in u[2][0] and "U1-26" in u[2][0] for u in seeded["stage2_unrouted"]))

    def test_artifact_is_license_safe_and_contains_no_private_or_board_files(self):
        for root_dir, _, files in os.walk(ART_DIR):
            for name in files:
                self.assertFalse(name.endswith((".kicad_pcb", ".dsn", ".ses")), f"unexpected board file in artifact: {name}")
                with open(os.path.join(root_dir, name), encoding="utf-8") as f:
                    text = f.read()
                self.assertNotIn("D:\\", text)
                self.assertNotIn("C:\\Users", text)
        self.assertTrue(os.path.isfile(os.path.join(ROOT, "tests", "region_oracle.hpp")))
        self.assertTrue(os.path.isfile(os.path.join(ROOT, "tests", "test_region_fixtures.cpp")))

    def test_step18_handoff_four_open_edges_agree_with_recovered_evidence(self):
        h = self.ev["step18_handoff"]
        self.assertEqual(h["pr"], 106)
        self.assertTrue(h["interf_u_and_stickhub_unchanged"])
        edges = [(e["board"], e["net"], tuple(e["endpoints"])) for e in h["four_open_edges"]]
        self.assertEqual(edges, [
            ("interf_u", "/DONE", ("U8-20", "U9-L11")),
            ("interf_u", "/MA10", ("U5-23", "U9-C9")),
            ("StickHub", "+1V8", ("U1-25", "U1-28")),
            ("StickHub", "+1V8", ("U1-28", "C13-1")),
        ])
        iu = self.ev["boards"]["interf_u"]["missed_nets"]
        self.assertEqual(tuple(iu["/DONE"]["pads"]), ("U8-20", "U9-L11"))
        self.assertEqual(tuple(iu["/MA10"]["pads"]), ("U5-23", "U9-C9"))
        sh = self.ev["boards"]["StickHub"]["missed_net"]["open_connections"]
        self.assertEqual([tuple(p) for p in sh], [("U1-25", "U1-28"), ("U1-28", "C13-1")])


if __name__ == "__main__":
    unittest.main()
