#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Unit and replay tests for Plan item 183 historical KRT pad-loss ledger."""
import importlib.util
import json
from pathlib import Path
import sys
import unittest

ROOT = Path(__file__).resolve().parents[2]
TOOLS = ROOT / "tools"
SWEEP = ROOT / "bench/sweeps/2026-12-20_item183-krt-pad-losses"

if str(TOOLS) not in sys.path:
    sys.path.insert(0, str(TOOLS))

import connectivity_diff as cd  # noqa: E402


def _load_trace_module():
    spec = importlib.util.spec_from_file_location("item183_trace_losses", SWEEP / "trace_losses.py")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


class TestHistoricalPadLossMatching(unittest.TestCase):
    def test_physical_pad_key_separates_shared_printed_numbers(self):
        k1 = cd.physical_pad_key("SW1", "1", 152.125, 119.7, "Net-(U2-GPIOR_35_CSO)")
        k2 = cd.physical_pad_key("SW1", "1", 152.125, 115.55, "Net-(U2-GPIOR_35_CSO)")
        self.assertNotEqual(k1, k2)
        self.assertEqual(k1[0], k2[0])
        self.assertEqual(k1[1], k2[1])
        self.assertEqual(cd.physical_pad_key("U1", "1", -0.0, 0.0, "GND")[2], 0.0)

    def test_extract_historical_pad_splits_finds_intra_net_split(self):
        # Baseline group [p1, p2, p3], singleton [p4]; candidate joins p4 and splits p3.
        meta = {
            "u1": {"ref_pin": "C1-1"},
            "u2": {"ref_pin": "C2-1"},
            "u3": {"ref_pin": "C68-1"},
            "u4": {"ref_pin": "R1-1"},
        }
        splits = cd.extract_historical_pad_splits(
            [["u1", "u2", "u3"], ["u4"]],
            [["u1", "u2", "u4"], ["u3"]],
            pad_metadata=meta,
            preferred_detached=["C68-1"],
        )
        self.assertEqual(len(splits), 1)
        self.assertEqual(splits[0]["detached_pad_ids"], ["u3"])
        self.assertEqual(splits[0]["detached_labels"], ["C68-1"])
        self.assertEqual(sorted(splits[0]["anchor_pad_ids"]), ["u1", "u2"])
        self.assertEqual(cd.extract_historical_pad_splits([], []), [])

    def test_classify_historical_pad_loss_all_three_dispositions(self):
        open_rows = [
            {
                "board": "b1",
                "edge": "10",
                "net": "NET_OPEN",
                "pad": "U1-2",
                "cause": "fine-pitch",
                "access": "other",
            },
            {
                "board": "b1",
                "edge": "11",
                "net": "NET_PARTIAL",
                "pad": "RN10-7",
                "cause": "fine-pitch",
                "access": "other",
            },
        ]
        inter = {
            ("b1", "10"): {
                "hits": '{"GND": 12, "CLK": 3}',
                "first_nets": '["GND"]',
            },
        }
        # Still open via direct pad match with interference blockers
        r_open = cd.classify_historical_pad_loss(
            "b1",
            "NET_OPEN",
            current_open_rows=open_rows,
            historical_pads=["U1-2"],
            interference_by_edge=inter,
        )
        self.assertEqual(r_open["disposition"], "still_open")
        self.assertEqual(r_open["matched_edges"], ["10"])
        self.assertEqual(r_open["blockers"], {"CLK": 3, "GND": 12})
        self.assertEqual(r_open["first_nets"], ["GND"])
        self.assertEqual(r_open["item127_causes"], ["fine-pitch"])
        self.assertEqual(r_open["item127_access"], ["other"])

        # Still open via 2-pad pair match on opposite endpoint
        r_pair = cd.classify_historical_pad_loss(
            "b1",
            "NET_OPEN",
            current_open_rows=open_rows,
            historical_pads=["U2-5"],
            baseline_group_pads=["U1-2", "U2-5"],
            interference_by_edge={("b1", "10"): {"hits": {"GND": 4}, "first_nets": ["GND"]}},
        )
        self.assertEqual(r_pair["disposition"], "still_open")
        self.assertEqual(r_pair["blockers"], {"GND": 4})

        # Recovered when net is complete in current ledger
        r_rec_full = cd.classify_historical_pad_loss(
            "b1",
            "NET_DONE",
            current_open_rows=open_rows,
            historical_pads=["R1-1"],
        )
        self.assertEqual(r_rec_full["disposition"], "recovered")
        self.assertEqual(r_rec_full["reason"], "net_complete_in_current_ledger")

        # Recovered when net has a different pre-existing open pad
        r_rec_pad = cd.classify_historical_pad_loss(
            "b1",
            "NET_PARTIAL",
            current_open_rows=open_rows,
            historical_pads=["J2-6"],
            baseline_group_pads=["J2-6", "U9-7"],
        )
        self.assertEqual(r_rec_pad["disposition"], "recovered")
        self.assertEqual(r_rec_pad["reason"], "detached_pad_not_open_in_current_ledger")

        # Unmatchable when historical pad identity is absent
        r_unm = cd.classify_historical_pad_loss(
            "b1",
            "NET_OPEN",
            current_open_rows=open_rows,
            historical_pads=None,
            unmatchable_reason="count_only_archive",
        )
        self.assertEqual(r_unm["disposition"], "unmatchable")
        self.assertEqual(r_unm["reason"], "count_only_archive")

        # Helper parsing edge cases (empty inputs)
        self.assertEqual(cd._parse_hits_json(""), {})
        self.assertEqual(cd._parse_first_nets(""), [])


class TestItem183ReplayLedger(unittest.TestCase):
    def test_stored_ledger_matches_fresh_replay(self):
        mod = _load_trace_module()
        self.assertEqual(mod.main(["--check"]), 0)

    def test_ledger_reconciles_all_historical_prs(self):
        mod = _load_trace_module()
        ledger = mod.build_ledger(ROOT)
        stored = json.loads((SWEEP / "ledger.json").read_text(encoding="utf-8"))
        self.assertEqual(ledger, stored)

        summary = ledger["summary"]
        self.assertEqual(summary["total_records"], 50)
        self.assertEqual(
            summary["by_disposition"],
            {"recovered": 29, "still_open": 19, "unmatchable": 2},
        )
        self.assertEqual(summary["by_pr"]["#100"], {"recovered": 26, "still_open": 7, "unmatchable": 0})
        self.assertEqual(summary["by_pr"]["#104"], {"recovered": 1, "still_open": 7, "unmatchable": 1})
        self.assertEqual(summary["by_pr"]["#98"], {"recovered": 2, "still_open": 5, "unmatchable": 1})

        # Verify every disposition belongs to HISTORICAL_DISPOSITIONS and rules are retained
        for entry in ledger["entries"]:
            self.assertIn(entry["disposition"], cd.HISTORICAL_DISPOSITIONS)
            self.assertTrue(entry["rule_retained"])
            if entry["disposition"] == "still_open":
                self.assertTrue(entry["item127_edge"])
                self.assertTrue(entry["pad_uuid"])

        # Spot-check key pad-level findings
        by_key = {(e["pr"], e["board"], e["net"], e["pad"]): e for e in ledger["entries"]}
        # OrangeCrab P1.1V C59-1 recovered despite higher net open count
        self.assertEqual(by_key[("#100", "orangecrab_ext_pll", "P1.1V", "C59-1")]["disposition"], "recovered")
        # OrangeCrab P1.35V C68-1 intra-net split recovered
        self.assertEqual(by_key[("#100", "orangecrab_ext_pll", "P1.35V", "C68-1")]["disposition"], "recovered")
        # PR #104 Case 1b walled pads still open
        self.assertEqual(by_key[("#104", "esp_prog", "Net-(C1-Pad1)", "U2-2")]["item127_access"], "walled")
        self.assertEqual(by_key[("#104", "watchy", "Net-(AE1-FEED)", "AE1-1")]["item127_access"], "walled")
        self.assertEqual(by_key[("#104", "watchy", "GND", "AE1-2")]["item127_access"], "walled")
        # PR #98 ulx3s FTDI_TXD still blocked by FTDI_nDTR
        ftdi = by_key[("#98", "ulx3s", "FTDI_TXD", "U6-17")]
        self.assertEqual(ftdi["disposition"], "still_open")
        self.assertIn("FTDI_nDTR", ftdi["item127_blockers"])
        # Priority experiments recorded and no new heuristic proposed
        pe = ledger["priority_experiments"]
        self.assertEqual(pe["clean_branch_priority_a09a4026"]["decision"], "do_not_propose_new_priority_heuristic")
        self.assertEqual(pe["installed_step_tie_break_823bb9b9"]["decision"], "rejected")


if __name__ == "__main__":
    unittest.main()
