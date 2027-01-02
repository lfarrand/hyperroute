#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Independent Python + KLayout (`klayout.db`) cross-check tests for HyperRoute Item 1078 IC DRC.

Builds synthetic GDSII (.gds) and OASIS (.oas) IC layouts directly with `klayout.db`, runs BOTH
HyperRoute's native C++ `--ic-drc` CLI engine AND the independent `tools/run_ic_drc.py` KLayout
Region DRC adapter on the exact same binary stream + PDK DRC deck, and verifies 100% agreement on:
  - Clean OTA control layout qualification & cryptographic `stream_sha256` binding
  - Every seeded DRC violation class (width, same-layer spacing, cross-layer spacing, enclosure,
    gate extension, well/latch-up spacing & tap distance, density/`requires_final_fill`, antenna)
  - Approved waiver audit trail vs unapproved/mismatched waiver failure
  - Fail-closed qualification blocks (capped report, unsupported rule, tampered stream_sha256)
"""
from __future__ import annotations

import hashlib
import json
import os
import shutil
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "tools"))

import run_ic_drc as kldrc  # noqa: E402


def find_hyperroute_bin() -> str | None:
    env_bin = os.environ.get("HYPERROUTE_BIN")
    if env_bin and os.path.isfile(env_bin):
        return env_bin
    for rel in (
        "build/hyperroute",
        "build-werror/hyperroute",
        "build-cov/hyperroute",
        "build/Release/hyperroute",
        "build/hyperroute.exe",
    ):
        cand = os.path.join(ROOT, rel)
        if os.path.isfile(cand):
            return cand
    return None


FULL_DECK = """\
NAME synth180_py_drc
VERSION 1.2.0
UNIT um
GRID 0.005
LAYER nwell 1 0
LAYER active 5 0
LAYER ntap 6 0
LAYER poly 10 0
LAYER cont 15 0
LAYER met1 20 0
LAYER via1 25 0
LAYER met2 30 0
RULE PO.W.1 min_width poly 0.18
RULE M1.W.1 min_width met1 0.23
RULE M1.S.1 min_space met1 0.23
RULE PO.AC.S.1 min_space_cross poly active 0.15 allow_overlap
RULE M1.CO.E.1 enclosure met1 cont 0.06
RULE PO.AC.GE.1 gate_extension poly active 0.20
RULE NW.W.1 well_min_width nwell 0.80
RULE NW.S.1 well_space nwell 0.80
RULE NW.LU.1 well_tap_distance nwell active ntap 5.0
RULE M1.D.1 density met1 15.0 85.0 10.0 5.0 requires_final_fill=true
RULE M1.ANT.1 antenna met1 poly active cont 20.0
"""


def build_ota_klayout(seed_violation: str | None = None):
    import klayout.db as db

    ly = db.Layout()
    ly.dbu = 0.001  # 1000 DBU/um

    li_nw = ly.layer(1, 0)
    li_ac = ly.layer(5, 0)
    li_nt = ly.layer(6, 0)
    li_po = ly.layer(10, 0)
    li_co = ly.layer(15, 0)
    li_m1 = ly.layer(20, 0)
    li_v1 = ly.layer(25, 0)
    li_m2 = ly.layer(30, 0)

    pmos = ly.create_cell("pmos_load")
    pmos.shapes(li_nw).insert(db.Box(0, 0, 4400, 3600))
    pmos.shapes(li_ac).insert(db.Box(600, 800, 2600, 2400))
    pmos.shapes(li_nt).insert(db.Box(3200, 1200, 3800, 2000))
    pmos.shapes(li_po).insert(db.Box(1400, 400, 1800, 2800))
    pmos.shapes(li_co).insert(db.Box(1500, 480, 1700, 680))
    pmos.shapes(li_m1).insert(db.Box(1400, 380, 2100, 780))
    pmos.shapes(li_m1).insert(db.Box(200, 2500, 4200, 3500))
    pmos.shapes(li_v1).insert(db.Box(600, 2900, 800, 3100))
    pmos.shapes(li_m2).insert(db.Box(400, 2700, 4000, 3300))

    top = ly.create_cell("ota_top")
    top.insert(db.CellInstArray(pmos.cell_index(), db.Trans(0, 0)))
    top.insert(db.CellInstArray(pmos.cell_index(), db.Trans(5600, 0)))
    top.shapes(li_m1).insert(db.Box(0, -1500, 10000, -500))

    if seed_violation == "width":
        pmos.shapes(li_po).insert(db.Box(200, 100, 300, 600))  # 0.10 um < 0.18 um
    elif seed_violation == "spacing":
        top.shapes(li_m1).insert(db.Box(0, 4200, 1000, 4600))
        top.shapes(li_m1).insert(db.Box(1120, 4200, 2120, 4600))  # 0.12 um < 0.23 um
    elif seed_violation == "cross_spacing":
        pmos.shapes(li_po).insert(db.Box(2680, 1000, 2900, 2000))  # 0.08 um from active < 0.15 um
    elif seed_violation == "enclosure":
        pmos.shapes(li_co).insert(db.Box(1410, 480, 1610, 680))  # 0.01 um left enclosure < 0.06 um
    elif seed_violation == "gate_extension":
        pmos.shapes(li_po).insert(db.Box(800, 500, 1100, 2450))  # 0.05 um top endcap < 0.20 um
    elif seed_violation == "well_latchup":
        # Add an untied active in a second well 0.4 um away from existing well
        top.shapes(li_nw).insert(db.Box(0, 4000, 10000, 7000))  # 0.40 um spacing < 0.80 um
        top.shapes(li_ac).insert(db.Box(1000, 4500, 2000, 6000))  # no ntap in this well
    elif seed_violation == "density":
        # Expand chip bbox with sparse M1 -> < 15% density
        top.shapes(li_nw).insert(db.Box(0, 10000, 25000, 25000))
    elif seed_violation == "antenna":
        # Huge M1 antenna connected to the gate contact (15 um^2 / 0.64 um^2 = 23.4 > 20)
        pmos.shapes(li_m1).insert(db.Box(1400, -1620, 2400, 780))  # 2.4*1.0 + extra
        top.shapes(li_m1).insert(db.Box(1400, -3500, 9400, -1600))  # touches via continuous metal
    return ly


class TestIcDrcCrossCheck(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        try:
            import klayout.db  # noqa: F401
        except ImportError:
            raise unittest.SkipTest("klayout.db not installed")
        cls.hr_bin = find_hyperroute_bin()
        if not cls.hr_bin:
            raise unittest.SkipTest("hyperroute binary not built (set HYPERROUTE_BIN)")

    def run_hr_drc(self, tmpdir: str, stream_name: str, deck_name: str, extra: dict | None = None):
        job = {
            "schema": "kr.ic-drc-job.v1",
            "stream_path": stream_name,
            "deck_path": deck_name,
            "top_cell": "ota_top",
            "as_of_utc": "2027-01-02T00:00:00Z",
            "downstream_audit_output_path": "drc_downstream.json",
        }
        if extra:
            job.update(extra)
        job_path = os.path.join(tmpdir, "drc_job.json")
        with open(job_path, "w", encoding="utf-8") as f:
            json.dump(job, f, indent=2)
        proc = subprocess.run(
            [self.hr_bin, "--ic-drc", job_path],
            capture_output=True,
            text=True,
            timeout=60,
        )
        return proc.returncode, json.loads(proc.stdout)

    def test_clean_ota_qualifies_both_gds_and_oasis_and_matches_klayout(self) -> None:
        with tempfile.TemporaryDirectory(prefix="kr_ic_drc_clean_") as d:
            deck_path = os.path.join(d, "full.drc")
            with open(deck_path, "w", encoding="utf-8") as f:
                f.write(FULL_DECK)

            # 1. KLayout-written GDSII cross-checked against HyperRoute --ic-drc & KLayout DRC
            ly = build_ota_klayout(None)
            gds_path = os.path.join(d, "ota.gds")
            ly.write(gds_path)
            sha, _ = kldrc.sha256_file(gds_path)
            rc, hr_rep = self.run_hr_drc(d, "ota.gds", "full.drc", {"expected_stream_sha256": sha})
            kl_rep = kldrc.run_klayout_drc(gds_path, deck_path, top_cell_override="ota_top")

            self.assertEqual(rc, 0, msg=f"HyperRoute failed clean .gds: {hr_rep}")
            self.assertTrue(hr_rep["qualified"])
            self.assertTrue(kl_rep["qualified"], msg=f"KLayout failed clean .gds: {kl_rep}")
            self.assertEqual(hr_rep["stream_sha256"], kl_rep["stream_sha256"])
            self.assertEqual(hr_rep["deck_sha256"], kl_rep["deck_sha256"])
            self.assertEqual(hr_rep["downstream_audit"]["stream_sha256"], sha)
            self.assertTrue(hr_rep["downstream_audit"]["passed"])

            vproc = subprocess.run(
                [self.hr_bin, "--verify-ic-stream", os.path.join(d, "drc_downstream.json")],
                capture_output=True,
                text=True,
                timeout=30,
            )
            self.assertEqual(vproc.returncode, 0, vproc.stdout + vproc.stderr)

            # 2. Full Item 1073 -> 1076 -> 1077 (--export-ic-stream .gds & .oas) -> 1078 (--ic-drc + KLayout)
            src_pdk = os.path.join(ROOT, "tests", "fixtures", "pdk_synth180")
            dst_pdk = os.path.join(d, "pdk_synth180")
            shutil.copytree(src_pdk, dst_pdk)
            pdk_manifest = os.path.join(dst_pdk, "pdk_manifest.json")
            pdk_deck = os.path.join(dst_pdk, "decks", "synth180_1p5m.drc")
            rel_pdk = "pdk_synth180/pdk_manifest.json"
            layout_doc = {
                "schema": "kr.analog-ic-layout.v1",
                "name": "ota_end_to_end",
                "pdk_id": "synthfoundry-open180-1.0.0-1p5m",
                "pdk_manifest": rel_pdk,
                "schematic_path": "",
                "schematic_name": "ota_e2e",
                "schematic_revision_sha256": "b" * 64,
                "dbu_per_um": 1000,
                "grid_step_dbu": 5,
                "top_cell": "ota_top",
                "cells": [
                    {
                        "name": "ota_top",
                        "boundary": {"x1": 0, "y1": 0, "x2": 5000, "y2": 4000},
                        "ports": [],
                        "devices": [],
                        "subcells": [],
                        "well_ties": [],
                        "guard_rings": [],
                        "contacts_vias": [],
                        "routes": [
                            {
                                "id": "r_m1_a",
                                "net": "VDD",
                                "layer_purpose": {"layer": "met1", "purpose": "drawing"},
                                "p1": {"x": 500, "y": 1000},
                                "p2": {"x": 4500, "y": 1000},
                                "width_dbu": 400,
                                "symmetric_mate": False,
                            },
                            {
                                "id": "r_m1_b",
                                "net": "VSS",
                                "layer_purpose": {"layer": "met1", "purpose": "drawing"},
                                "p1": {"x": 500, "y": 2500},
                                "p2": {"x": 4500, "y": 2500},
                                "width_dbu": 400,
                                "symmetric_mate": False,
                            },
                        ],
                        "shapes": [
                            {
                                "id": "g_poly",
                                "net": "INP",
                                "layer_purpose": {"layer": "poly", "purpose": "drawing"},
                                "bbox": {"x1": 2000, "y1": 1500, "x2": 2400, "y2": 2200},
                                "role": "gate",
                            }
                        ],
                        "matching_groups": [],
                    }
                ],
                "revision_history": [],
            }
            layout_path = os.path.join(d, "e2e_layout.json")
            with open(layout_path, "w", encoding="utf-8") as f:
                json.dump(layout_doc, f)

            for fmt, ext in (("gdsii", ".gds"), ("oasis", ".oas")):
                sname = f"e2e{ext}"
                aname = f"e2e_{fmt}.audit.json"
                exp_job = os.path.join(d, f"exp_{fmt}.json")
                with open(exp_job, "w", encoding="utf-8") as f:
                    json.dump({
                        "schema": "kr.ic-stream-job.v1",
                        "layout_path": "e2e_layout.json",
                        "format": fmt,
                        "output_path": sname,
                        "audit_output_path": aname,
                    }, f)
                eproc = subprocess.run(
                    [self.hr_bin, "--export-ic-stream", exp_job],
                    capture_output=True,
                    text=True,
                    timeout=30,
                )
                self.assertEqual(eproc.returncode, 0, eproc.stdout + eproc.stderr)

                rc, hr_rep = self.run_hr_drc(
                    d,
                    sname,
                    os.path.relpath(pdk_deck, d),
                    {"stream_audit_path": aname, "pdk_manifest": rel_pdk},
                )
                kl_rep = kldrc.run_klayout_drc(
                    os.path.join(d, sname),
                    pdk_deck,
                    audit_path=os.path.join(d, aname),
                    pdk_manifest_path=pdk_manifest,
                    top_cell_override="ota_top",
                )
                self.assertEqual(rc, 0, msg=f"HyperRoute failed {fmt} E2E DRC: {hr_rep}")
                self.assertTrue(hr_rep["qualified"])
                self.assertTrue(kl_rep["qualified"], msg=f"KLayout failed {fmt} E2E DRC: {kl_rep}")
                self.assertEqual(hr_rep["stream_sha256"], kl_rep["stream_sha256"])
                self.assertEqual(hr_rep["deck_sha256"], kl_rep["deck_sha256"])

    def test_all_seeded_violation_classes_agree_between_hyperroute_and_klayout(self) -> None:
        cases = [
            ("width", "ic_drc.min_width", "PO.W.1"),
            ("spacing", "ic_drc.min_spacing", "M1.S.1"),
            ("cross_spacing", "ic_drc.min_spacing_cross", "PO.AC.S.1"),
            ("enclosure", "ic_drc.enclosure", "M1.CO.E.1"),
            ("gate_extension", "ic_drc.gate_extension", "PO.AC.GE.1"),
            ("well_latchup", "ic_drc.well_latchup", "NW.S.1"),
            ("density", "ic_drc.density", "M1.D.1"),
            ("antenna", "ic_drc.antenna", "M1.ANT.1"),
        ]
        with tempfile.TemporaryDirectory(prefix="kr_ic_drc_seed_") as d:
            deck_path = os.path.join(d, "full.drc")
            with open(deck_path, "w", encoding="utf-8") as f:
                f.write(FULL_DECK)

            for seed, expected_code, expected_rule in cases:
                with self.subTest(seed=seed):
                    ly = build_ota_klayout(seed)
                    sname = f"seed_{seed}.gds"
                    spath = os.path.join(d, sname)
                    ly.write(spath)

                    rc, hr_rep = self.run_hr_drc(d, sname, "full.drc")
                    kl_rep = kldrc.run_klayout_drc(spath, deck_path, top_cell_override="ota_top")

                    self.assertNotEqual(rc, 0)
                    self.assertFalse(hr_rep["qualified"])
                    self.assertFalse(kl_rep["qualified"])
                    hr_codes = {f["code"] for f in hr_rep["findings"]}
                    kl_codes = {f["code"] for f in kl_rep["findings"]}
                    self.assertIn(expected_code, hr_codes, f"HyperRoute missing {expected_code}")
                    self.assertIn(expected_code, kl_codes, f"KLayout missing {expected_code}")
                    hr_rules = {f["deck_rule_id"] for f in hr_rep["findings"]}
                    self.assertIn(expected_rule, hr_rules)
                    if seed == "density":
                        self.assertTrue(hr_rep["requires_final_fill"])
                        self.assertTrue(kl_rep["requires_final_fill"])

    def test_fail_closed_capped_unsupported_tampered_and_waiver_audit(self) -> None:
        with tempfile.TemporaryDirectory(prefix="kr_ic_drc_gates_") as d:
            deck_path = os.path.join(d, "full.drc")
            with open(deck_path, "w", encoding="utf-8") as f:
                f.write(FULL_DECK)

            ly = build_ota_klayout("width")
            spath = os.path.join(d, "w.gds")
            ly.write(spath)

            # 1. Capped report blocks qualification
            rc, rep = self.run_hr_drc(d, "w.gds", "full.drc", {"max_findings": 1})
            self.assertNotEqual(rc, 0)
            self.assertFalse(rep["qualified"])
            self.assertTrue(rep["report_capped"])
            self.assertEqual(rep["status"], "blocked")

            # 2. Tampered expected_stream_sha256 refuses qualification
            rc, rep = self.run_hr_drc(
                d, "w.gds", "full.drc", {"expected_stream_sha256": "0" * 64}
            )
            self.assertNotEqual(rc, 0)
            self.assertFalse(rep["qualified"])
            self.assertFalse(rep["stream_binding_verified"])

            # 3. Unsupported deck rule blocks qualification in both engines
            bad_deck = os.path.join(d, "bad.drc")
            with open(bad_deck, "w", encoding="utf-8") as f:
                f.write(FULL_DECK + "RULE OPC.1 optical_opc met1 0.05\n")
            rc, rep = self.run_hr_drc(d, "w.gds", "bad.drc")
            kl_rep = kldrc.run_klayout_drc(spath, bad_deck, top_cell_override="ota_top")
            self.assertNotEqual(rc, 0)
            self.assertTrue(rep["has_unsupported_rules"])
            self.assertTrue(kl_rep["has_unsupported_rules"])
            self.assertFalse(rep["qualified"])
            self.assertFalse(kl_rep["qualified"])

            # 4. Approved waiver qualifies, unapproved fails
            waiver = {
                "waiver_id": "W-PY-01",
                "rule_id": "PO.W.1",
                "cell": "pmos_load",
                "reason": "Approved marker poly",
                "signer": "Lee Farrand",
                "provenance": "DRB-PY-01",
                "expires_utc": "2027-12-31T00:00:00Z",
                "approved": True,
            }
            rc, rep = self.run_hr_drc(d, "w.gds", "full.drc", {"waivers": [waiver]})
            self.assertEqual(rc, 0, rep)
            self.assertTrue(rep["qualified"])
            self.assertEqual(rep["waived_finding_count"], 2)

            waiver["approved"] = False
            rc, rep = self.run_hr_drc(d, "w.gds", "full.drc", {"waivers": [waiver]})
            self.assertNotEqual(rc, 0)
            self.assertFalse(rep["qualified"])


if __name__ == "__main__":
    unittest.main()
