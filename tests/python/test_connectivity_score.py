# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Unit and live KiCad tests for tools/connectivity_score.py (Plan item 50 / Step E1).

Pure-Python tests run everywhere with no KiCad dependency and cover all required Plan item 50
fixtures: partial multi-pad nets, ambiguous nested pad aliases in both net orders, unchanged
neighbouring net checks, missing and timed-out sessions, expected refusal, and false-accept /
false-refusal reporting. Live KiCad tests run whenever `pcbnew` imports (and fail instead of
skipping when `KR_REQUIRE_LIVE=1`).
"""
from collections import defaultdict
import contextlib
import io
import json
import os
import sys
import tempfile
import unittest
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "tools"))

import connectivity_score as cs  # noqa: E402
import kicad_roundtrip as rt  # noqa: E402

try:
    import pcbnew  # noqa: F401
    HAVE_PCBNEW = True
except ImportError:
    HAVE_PCBNEW = False

REQUIRE_LIVE = os.environ.get("KR_REQUIRE_LIVE") == "1"


def make_pad(uuid, ref, pad_number, x_nm, y_nm, net, layers=("F.Cu",), off_board=False, off_board_why=""):
    return {
        "uuid": uuid,
        "ref": ref,
        "pad_number": pad_number,
        "x_nm": x_nm,
        "y_nm": y_nm,
        "layers": list(layers),
        "net": net,
        "off_board": off_board,
        "off_board_why": off_board_why,
    }


def make_drc_violation(vtype, items, desc="violation"):
    return {
        "type": vtype,
        "severity": "error",
        "description": desc,
        "items": items,
    }


class PhysicalPadIdentitiesTest(unittest.TestCase):
    def test_duplicate_ref_pad_numbers_stay_distinct(self):
        # Two physical pads on U1 both numbered "1" (e.g. dual thermal/shield pins) on GND.
        raw = [
            make_pad("u-b", "U1", "1", 2_000_000, 0, "GND"),
            make_pad("u-a", "U1", "1", 1_000_000, 0, "GND"),
        ]
        pads_fwd, _, stats_fwd = cs.assign_physical_pad_ids(raw)
        pads_rev, _, stats_rev = cs.assign_physical_pad_ids(list(reversed(raw)))
        self.assertEqual(pads_fwd, pads_rev)
        self.assertEqual([p["pad_id"] for p in pads_fwd], ["u-a", "u-b"])
        self.assertEqual(stats_fwd["duplicate_ref_pad_groups"], 1)
        self.assertEqual(stats_fwd["duplicate_uuid_groups"], 0)
        self.assertEqual(stats_fwd, stats_rev)

    def test_duplicate_uuids_disambiguated_deterministically(self):
        # Mirrors cap_chain.kicad_pcb where copy-pasted footprints share pad UUIDs, plus stacked edge cases.
        raw = [
            make_pad("dup-1", "C2", "1", 17_520_000, 17_000_000, "DPA_N", ("F.Cu",)),
            make_pad("dup-1", "C1", "1", 17_520_000, 15_000_000, "DPA_P", ("F.Cu",)),
            # Same uuid, ref, pad_number, coords, different layers:
            make_pad("dup-2", "J1", "1", 10_000_000, 15_000_000, "N1", ("F.Cu",)),
            make_pad("dup-2", "J1", "1", 10_000_000, 15_000_000, "N1", ("B.Cu",)),
            # Identical full physical tuple repeated twice:
            make_pad("dup-3", "J2", "2", 5_000_000, 5_000_000, "N2", ("F.Cu",)),
            make_pad("dup-3", "J2", "2", 5_000_000, 5_000_000, "N2", ("F.Cu",)),
        ]
        pads_1, idx_map, stats = cs.assign_physical_pad_ids(raw)
        pads_2, _, _ = cs.assign_physical_pad_ids(list(reversed(raw)))
        self.assertEqual(len(pads_1), 6)
        self.assertEqual(len({p["pad_id"] for p in pads_1}), 6)
        self.assertEqual(pads_1, pads_2)
        self.assertEqual(stats["duplicate_uuid_groups"], 3)
        self.assertEqual(len(idx_map), 6)
        # Key helper matches normalized layers.
        self.assertEqual(cs.pad_physical_key(raw[0])[5], ("F.Cu",))

    def test_pad_identity_drift_detected(self):
        base_pads = [
            make_pad("p1", "R1", "1", 0, 0, "N1"),
            make_pad("p2", "R2", "1", 5_000_000, 0, "N1"),
        ]
        routed_pads = [
            make_pad("p1", "R1", "1", 100_000, 0, "N1"),  # moved!
            make_pad("p3", "R3", "1", 5_000_000, 0, "N1"),  # replaced p2!
        ]
        score = cs.score_board_snapshot(
            "drift",
            {"pads": base_pads},
            {"pads": routed_pads, "pad_groups_by_net": {"N1": [["p1", "p2"]]}},
        )
        self.assertFalse(score["reconciliation"]["pad_identities_preserved"])
        self.assertGreaterEqual(len(score["reconciliation"]["pad_identity_issues"]), 3)


class PartialMultiPadNetsTest(unittest.TestCase):
    def test_four_pad_net_two_components_and_topology_invariance(self):
        # Required fixture: 4-pad net split into 2 components of size 2 -> 2/3 independent, 0/1 complete.
        pads = [
            make_pad("a1", "U1", "1", 0, 0, "BUS"),
            make_pad("a2", "U1", "2", 1_000_000, 0, "BUS"),
            make_pad("a3", "U2", "1", 10_000_000, 0, "BUS"),
            make_pad("a4", "U2", "2", 11_000_000, 0, "BUS"),
        ]
        g_order1 = cs.canonical_pad_groups(["a1", "a2", "a3", "a4"], [("a1", "a2"), ("a3", "a4")])
        g_order2 = cs.canonical_pad_groups(["a4", "a2", "a1", "a3"], [("a4", "a3"), ("a2", "a1")])
        self.assertEqual(g_order1, [["a1", "a2"], ["a3", "a4"]])
        self.assertEqual(g_order1, g_order2)

        # Complete net topology invariance: star vs chain produce identical single group and 3/3.
        g_star = cs.canonical_pad_groups(["a1", "a2", "a3", "a4"], [("a1", "a2"), ("a1", "a3"), ("a1", "a4")])
        g_chain = cs.canonical_pad_groups(["a1", "a2", "a3", "a4"], [("a4", "a3"), ("a2", "a3"), ("a1", "a2")])
        self.assertEqual(g_star, g_chain)

        res = cs.score_board_snapshot(
            "partial_4pad",
            {"pads": pads, "kicad_unconnected": 3},
            {"pads": pads, "pad_groups_by_net": {"BUS": g_order1}, "kicad_unconnected": 1},
            baseline_drc={"violations": []},
            routed_drc={"violations": []},
        )
        self.assertEqual(res["execution_status"], "ok")
        self.assertEqual(res["whole_nets"]["clean_complete"], 0)
        self.assertEqual(res["whole_nets"]["routable"], 1)
        self.assertEqual(res["whole_nets"]["incomplete"], 1)
        self.assertEqual(res["independent_connections"]["clean_connected"], 2)
        self.assertEqual(res["independent_connections"]["total"], 3)
        self.assertEqual(res["independent_connections"]["open"], 1)
        self.assertEqual(res["native_metrics"]["opens"], 1)
        self.assertTrue(res["reconciliation"]["baseline_matches_kicad"])
        self.assertTrue(res["reconciliation"]["routed_matches_kicad"])
        self.assertEqual(res["nets"]["BUS"]["pad_groups"], [["a1", "a2"], ["a3", "a4"]])
        self.assertEqual(len(res["nets"]["BUS"]["joined_groups"]), 2)
        self.assertEqual(res["nets"]["BUS"]["split_groups"], [])

    def test_mixed_board_with_off_board_single_pad_preconnected_and_split(self):
        pads = [
            # Complete 2-pad net
            make_pad("n1a", "R1", "1", 0, 0, "N1"),
            make_pad("n1b", "R2", "1", 2_000_000, 0, "N1"),
            # 4-pad net with 2 pre-connected baseline pads -> C0=3 (total_indep=2), routed to C1=2 -> 1/2
            make_pad("g1", "U1", "1", 0, 1_000_000, "GND"),
            make_pad("g2", "U1", "1", 100_000, 1_000_000, "GND"),
            make_pad("g3", "U2", "1", 5_000_000, 1_000_000, "GND"),
            make_pad("g4", "U3", "1", 9_000_000, 1_000_000, "GND"),
            # Off-board pad on GND (excluded from denominators)
            make_pad("goff", "J9", "1", -5_000_000, 0, "GND", off_board=True, off_board_why="outside the board outline"),
            # Single-pad net (not routable)
            make_pad("solo", "TP1", "1", 3_000_000, 3_000_000, "SOLO"),
            # Baseline-joined net that gets split by a bad pour edit (C0=1 -> C1=2)
            make_pad("p1", "C1", "1", 4_000_000, 4_000_000, "PWR"),
            make_pad("p2", "C2", "1", 5_000_000, 4_000_000, "PWR"),
        ]
        base = {
            "pads": pads,
            "pad_groups_by_net": {
                "GND": [["g1", "g2"], ["g3"], ["g4"]],
                "PWR": [["p1", "p2"]],
            },
            "off_board_connections_excluded": 1,
        }
        routed = {
            "pads": pads,
            "pad_groups_by_net": {
                "N1": [["n1a", "n1b"]],
                "GND": [["g1", "g2", "g3"], ["g4"]],
                "PWR": [["p1"], ["p2"]],
            },
            "copper": {"vias": 2, "tracks": 5, "track_mm": 12.34},
        }
        res = cs.score_board_snapshot("mixed", base, routed, baseline_drc={"violations": []}, routed_drc={"violations": []})
        # Routable nets: N1 (C0=2) and GND (C0=3); SOLO (P=1) and PWR (C0=1) are not routable.
        self.assertEqual(res["denominators"]["routable_nets"], 2)
        self.assertEqual(res["denominators"]["total_independent_connections"], 3)
        self.assertEqual(res["denominators"]["physical_pad_connections_total"], 5)
        self.assertEqual(res["denominators"]["baseline_preconnected_connections"], 2)
        self.assertEqual(res["denominators"]["off_board_pad_count"], 1)
        self.assertEqual(res["denominators"]["off_board_connections_excluded"], 1)
        self.assertEqual(res["whole_nets"]["clean_complete"], 1)
        self.assertEqual(res["independent_connections"]["clean_connected"], 2)
        self.assertEqual(res["independent_connections"]["split_from_baseline"], 1)
        self.assertEqual(len(res["nets"]["PWR"]["split_groups"]), 1)
        self.assertEqual(res["native_metrics"]["vias"], 2)
        self.assertEqual(res["native_metrics"]["wire_length_mm"], 12.3)

    def test_duplicate_pad_in_multiple_groups_raises(self):
        pads = [make_pad("p1", "R1", "1", 0, 0, "N"), make_pad("p2", "R2", "1", 1, 0, "N")]
        with self.assertRaisesRegex(ValueError, "multiple connected groups"):
            cs.score_board_snapshot("bad", {"pads": pads, "pad_groups_by_net": {"N": [["p1"], ["p1", "p2"]]}})


class AmbiguousNestedPadAliasTest(unittest.TestCase):
    def test_ambiguous_nested_pad_alias_identical_in_both_net_orders(self):
        # Required fixture (docs/NEXT_50.md line 133):
        # NetA lists K ("U1-1"), NetB lists K@1 ("U1-1@1"), and unlisted physical pad is K@1@1 ("U1-1@1@1").
        # Also include an unambiguous inherited alias ("U1-2@1" -> NetA), a hyphenated ref ("TA-101-1"),
        # and an explicit multi-net collision ("U2-1").
        pads = [
            make_pad("k0", "U1", "1", 0, 0, ""),
            make_pad("k1", "U1", "1@1", 1_000_000, 0, ""),
            make_pad("k2", "U1", "1@1@1", 2_000_000, 0, ""),
            make_pad("m0", "U1", "2", 3_000_000, 0, ""),
            make_pad("m1", "U1", "2@1", 4_000_000, 0, ""),
            make_pad("h1", "TA-101", "1", 5_000_000, 0, ""),
            make_pad("c1", "U2", "1", 6_000_000, 0, ""),
            make_pad("free", "U3", "9", 7_000_000, 0, ""),
        ]
        order_ab = [
            ("NetA", ["U1-1", "U1-2", "TA-101-1", "U2-1", "BADTOKEN"]),
            ("NetB", ["U1-1@1", ("U2", "1")]),
        ]
        order_ba = list(reversed(order_ab))

        res_ab = cs.resolve_net_pad_aliases(pads, order_ab)
        res_ba = cs.resolve_net_pad_aliases(pads, order_ba)
        self.assertEqual(res_ab, res_ba)
        self.assertTrue(res_ab["order_invariant"])
        # Unambiguous bindings:
        self.assertEqual(res_ab["assignments"]["k0"], "NetA")
        self.assertEqual(res_ab["assignments"]["k1"], "NetB")
        self.assertEqual(res_ab["assignments"]["m0"], "NetA")
        self.assertEqual(res_ab["assignments"]["m1"], "NetA")
        self.assertEqual(res_ab["assignments"]["h1"], "NetA")
        # Ambiguous nested alias k2 ("U1-1@1@1") is NOT silently assigned to either NetA or NetB:
        self.assertNotIn("k2", res_ab["assignments"])
        self.assertNotIn("c1", res_ab["assignments"])
        self.assertEqual(res_ab["unassigned"], ["free"])
        self.assertEqual(res_ab["unknown_tokens"], [{"net": "NetA", "token": "BADTOKEN"}])

        amb_by_pad = {a["pad_id"]: a for a in res_ab["ambiguities"]}
        self.assertEqual(set(amb_by_pad), {"k2", "c1"})
        self.assertEqual(amb_by_pad["k2"]["kind"], "ambiguous_nested_alias")
        self.assertEqual(amb_by_pad["k2"]["candidate_nets"], ["NetA", "NetB"])
        self.assertEqual(amb_by_pad["c1"]["kind"], "multi_net_explicit")
        self.assertEqual(amb_by_pad["c1"]["candidate_nets"], ["NetA", "NetB"])

        # Applying alias resolution and scoring yields identical scores in both net orders.
        snap_ab, r1 = cs.apply_alias_resolution_to_snapshot({"pads": pads}, order_ab)
        snap_ba, r2 = cs.apply_alias_resolution_to_snapshot({"pads": list(reversed(pads))}, order_ba)
        score_ab = cs.score_board_snapshot(
            "nested_alias",
            snap_ab,
            {"pads": snap_ab["pads"], "pad_groups_by_net": {"NetA": [["h1", "k0", "m0", "m1"]]}},
            nested_alias_ambiguities=r1["ambiguities"],
        )
        score_ba = cs.score_board_snapshot(
            "nested_alias",
            snap_ba,
            {"pads": snap_ba["pads"], "pad_groups_by_net": {"NetA": [["h1", "k0", "m0", "m1"]]}},
            nested_alias_ambiguities=r2["ambiguities"],
        )
        self.assertEqual(score_ab, score_ba)
        self.assertFalse(score_ab["reconciliation"]["alias_resolution_clean"])
        self.assertEqual(score_ab["whole_nets"]["clean_complete"], 1)
        self.assertEqual(score_ab["independent_connections"]["clean_connected"], 3)

    def test_same_ref_pad_duplicate_distinct_nets_in_both_orders(self):
        # Two physical pads both labelled U1-1 on NetA and NetB directly on the physical board.
        pads_ab = [
            make_pad("p1", "U1", "1", 0, 0, "NetA"),
            make_pad("p2", "R1", "1", 1_000_000, 0, "NetA"),
            make_pad("p3", "U1", "1", 2_000_000, 0, "NetB"),
            make_pad("p4", "R2", "1", 3_000_000, 0, "NetB"),
        ]
        pads_ba = [pads_ab[2], pads_ab[3], pads_ab[0], pads_ab[1]]
        s1 = cs.score_board_snapshot("dup_phys", {"pads": pads_ab}, {"pads": pads_ab, "pad_groups_by_net": {"NetA": [["p1", "p2"]], "NetB": [["p3"], ["p4"]]}})
        s2 = cs.score_board_snapshot("dup_phys", {"pads": pads_ba}, {"pads": pads_ba, "pad_groups_by_net": {"NetB": [["p3"], ["p4"]], "NetA": [["p1", "p2"]]}})
        self.assertEqual(s1, s2)
        self.assertEqual(s1["whole_nets"]["clean_complete"], 1)
        self.assertEqual(s1["whole_nets"]["routable"], 2)
        self.assertEqual(s1["independent_connections"]["clean_connected"], 1)
        self.assertEqual(s1["independent_connections"]["total"], 2)

    def test_split_pin_token_edge_cases_and_preassigned_snapshot(self):
        # Multiple matching refs ("U1" and "U1-A" with token "U1-A-1") pick longest ref,
        # and unknown ref with dash falls back cleanly.
        self.assertEqual(cs._split_pin_token("U1-A-1", {"U1", "U1-A"}), ("U1-A", "1"))
        self.assertEqual(cs._split_pin_token("ZZ-9", {"U1"}), ("ZZ", "9"))
        self.assertIsNone(cs._split_pin_token("NODASH", {"U1"}))

        pads, _, _ = cs.assign_physical_pad_ids([
            make_pad("p1", "U1-A", "1", 0, 0, ""),
            make_pad("p2", "U1-A", "2", 1_000_000, 0, ""),
        ])
        resolved, res = cs.apply_alias_resolution_to_snapshot({"pads": pads}, {"N1": ["U1-A-1", "U1-A-2"]})
        self.assertEqual({p["net"] for p in resolved["pads"]}, {"N1"})
        self.assertEqual(res["ambiguities"], [])

    def test_normalize_groups_ignores_foreign_and_adds_omitted_singletons(self):
        groups = cs._normalize_groups(["p1", "p2", "p3"], [["foreign"], ["p1", "p2"]])
        self.assertEqual(groups, [["p1", "p2"], ["p3"]])

    def test_zero_routable_nets_and_routable_net_split(self):
        # Board with 0 routable nets (like qfn_underpad_coupling): 100% clean when 0 DRC, 0% when dirty.
        single_pads = [make_pad("s1", "U1", "1", 0, 0, "SOLO")]
        clean0 = cs.score_board_snapshot("empty_clean", {"pads": single_pads}, {"pads": single_pads}, routed_drc={"violations": []})
        self.assertEqual(clean0["whole_nets"]["clean_percent"], 100.0)
        self.assertEqual(clean0["independent_connections"]["clean_percent"], 100.0)
        dirty0 = cs.score_board_snapshot(
            "empty_dirty",
            {"pads": single_pads},
            {"pads": single_pads},
            routed_drc={"violations": [make_drc_violation("clearance", [{"uuid": "s1", "description": "Pad 1 [SOLO]"}])]},
        )
        self.assertEqual(dirty0["whole_nets"]["clean_percent"], 0.0)
        self.assertEqual(dirty0["independent_connections"]["clean_percent"], 0.0)

        # Routable net whose baseline component gets split (c0=2 -> c1=3).
        pads = [
            make_pad("a", "U1", "1", 0, 0, "N"),
            make_pad("b", "U1", "2", 1_000_000, 0, "N"),
            make_pad("c", "U2", "1", 5_000_000, 0, "N"),
        ]
        split_res = cs.score_board_snapshot(
            "split_routable",
            {"pads": pads, "pad_groups_by_net": {"N": [["a", "b"], ["c"]]}},
            {"pads": pads, "pad_groups_by_net": {"N": [["a"], ["b"], ["c"]]}},
            routed_drc={"violations": []},
        )
        self.assertEqual(split_res["independent_connections"]["raw_connected"], 0)
        self.assertEqual(split_res["independent_connections"]["split_from_baseline"], 1)
        self.assertEqual(split_res["native_metrics"]["opens"], 2)


class DrcAttributionAndCleanScoringTest(unittest.TestCase):
    def test_unknown_drc_keeps_the_raw_count_only(self):
        pads = [make_pad("a", "U1", "1", 0, 0, "A"), make_pad("b", "U2", "1", 10, 0, "A")]
        before = dict(coordinate_units="mm", included_severities=["error", "warning"],
                      violations=[], unconnected_items=[])
        after = dict(before, truncated=True)
        result = cs.score_board_snapshot("board", {"pads": pads}, {"pads": pads, "pad_groups_by_net": {"A": [["a", "b"]]}},
                                         baseline_drc=before, routed_drc=after)
        self.assertEqual(result["independent_connections"]["raw_connected"], 1)
        self.assertEqual(result["independent_connections"]["clean_connected"], 0)
        self.assertIsNone(result["native_metrics"]["new_drc_violations"])
        self.assertFalse(cs.evaluate_assertions({}, result)["passed"])
        self.assertEqual(cs.summarize_scores([result])["boards_clean_complete"], 0)

    def test_short_invalidates_both_nets_while_baseline_drc_ignored(self):
        pads = [
            make_pad("a1", "U1", "1", 0, 0, "/CLK"),
            make_pad("a2", "U2", "1", 2_000_000, 0, "{slash}CLK"),  # escaped KiCad net name normalized!
            make_pad("b1", "U1", "2", 0, 2_000_000, "DATA"),
            make_pad("b2", "U2", "2", 2_000_000, 2_000_000, "DATA"),
            make_pad("c1", "U1", "3", 0, 4_000_000, "CLEAN"),
            make_pad("c2", "U2", "3", 2_000_000, 4_000_000, "CLEAN"),
        ]
        pre_existing = make_drc_violation("clearance", [{"uuid": "c1", "description": "Pad 3 [CLEAN] of U1"}])
        short_ab = make_drc_violation(
            "shorting_items",
            [
                {"uuid": "t-a", "description": "Track [/CLK] on F.Cu"},
                {"uuid": "t-b", "description": "Track [DATA] on F.Cu"},
            ],
        )
        res = cs.score_board_snapshot(
            "short_test",
            {"pads": pads},
            {
                "pads": pads,
                "pad_groups_by_net": {
                    "/CLK": [["a1", "a2"]],
                    "DATA": [["b1", "b2"]],
                    "CLEAN": [["c1", "c2"]],
                },
            },
            baseline_drc={"violations": [pre_existing]},
            routed_drc={"violations": [pre_existing, short_ab]},
        )
        # All 3 nets are raw_complete, but only CLEAN is DRC-clean!
        self.assertEqual(res["whole_nets"]["raw_complete"], 3)
        self.assertEqual(res["whole_nets"]["clean_complete"], 1)
        self.assertEqual(res["whole_nets"]["drc_invalidated_complete"], 2)
        self.assertEqual(res["independent_connections"]["raw_connected"], 3)
        self.assertEqual(res["independent_connections"]["clean_connected"], 1)
        self.assertEqual(res["independent_connections"]["drc_invalidated"], 2)
        self.assertEqual(res["native_metrics"]["shorts"], 1)
        self.assertEqual(res["native_metrics"]["new_drc_violations"], 1)
        self.assertEqual(res["native_metrics"]["new_drc_by_type"], {"shorting_items": 1})
        self.assertTrue(res["nets"]["CLEAN"]["clean_complete"])
        self.assertFalse(res["nets"]["/CLK"]["drc_clean"])
        self.assertFalse(res["nets"]["DATA"]["drc_clean"])

    def test_duplicate_uuid_drc_disambiguated_by_pos_and_unattributed_invalidates_all(self):
        pads = [
            make_pad("shared-u", "C1", "1", 10_000_000, 15_000_000, "NetA"),
            make_pad("p-a2", "J1", "1", 20_000_000, 15_000_000, "NetA"),
            make_pad("shared-u", "C2", "1", 10_000_000, 25_000_000, "NetB"),
            make_pad("p-b2", "J2", "1", 20_000_000, 25_000_000, "NetB"),
        ]
        # Violation cites shared UUID with NO [net] in description, only pos at C1-1 (10mm, 15mm).
        v_pos = make_drc_violation(
            "clearance",
            [{"uuid": "shared-u", "description": "Pad 1 of C1", "pos": {"x": 10.0, "y": 15.0}}],
        )
        attr = cs.attribute_drc_violations([v_pos], pad_records=pads)
        self.assertEqual(list(attr["by_net"]), ["NetA"])
        self.assertEqual(attr["unattributed"], [])

        # Unattributed board-wide violation invalidates all nets.
        v_board = make_drc_violation("board_edge", [{"uuid": "edge-1", "description": "Board outline"}])
        res = cs.score_board_snapshot(
            "unattr",
            {"pads": pads},
            {
                "pads": pads,
                "pad_groups_by_net": {
                    "NetA": [["p-a2", "shared-u@C1:1@10000000,15000000"]],
                    "NetB": [["p-b2", "shared-u@C2:1@10000000,25000000"]],
                },
            },
            baseline_drc={"violations": []},
            routed_drc={"violations": [v_board]},
        )
        self.assertEqual(res["native_metrics"]["unattributed_new_drc_violations"], 1)
        self.assertEqual(res["whole_nets"]["clean_complete"], 0)
        self.assertEqual(res["independent_connections"]["clean_connected"], 0)

    def test_drc_item_nets_formats_no_net_and_load_report(self):
        self.assertEqual(cs._net_from_description("Pad 1 [<no net>] of U1"), "")
        self.assertIsNone(cs._pos_nm_from_drc_item({"uuid": "x"}))
        item_nets = {
            "u-str": "NET_STR",
            "u-list": ["NET_LIST"],
            "u-tup": [("NET_TUP", 1_000_000, 2_000_000)],
        }
        viols = [
            make_drc_violation("clearance", [{"uuid": "u-str", "description": "Track on F.Cu"}]),
            make_drc_violation("clearance", [{"uuid": "u-list", "description": "Via"}]),
            make_drc_violation("clearance", [{"uuid": "u-tup", "description": "Track"}]),
        ]
        attr = cs.attribute_drc_violations(viols, item_nets=item_nets)
        self.assertEqual(sorted(attr["by_net"]), ["NET_LIST", "NET_STR", "NET_TUP"])
        self.assertEqual(attr["unattributed"], [])

        with tempfile.TemporaryDirectory() as tmp:
            p = os.path.join(tmp, "drc.json")
            with open(p, "w", encoding="utf-8") as f:
                json.dump({"violations": viols, "unconnected_items": [{"type": "unconnected_items"}]}, f)
            loaded = cs.load_drc_report(p)
            self.assertEqual(len(loaded["violations"]), 3)
            self.assertEqual(len(loaded["unconnected_items"]), 1)
            self.assertEqual(loaded["report"], p)


class MissingAndTimedOutSessionsTest(unittest.TestCase):
    def _base(self):
        return {
            "pads": [
                make_pad("p1", "R1", "1", 0, 0, "A"),
                make_pad("p2", "R2", "1", 1_000_000, 0, "A"),
                make_pad("p3", "R3", "1", 0, 2_000_000, "B"),
                make_pad("p4", "R4", "1", 1_000_000, 2_000_000, "B"),
                make_pad("p5", "R5", "1", 2_000_000, 2_000_000, "B"),
            ],
            "kicad_unconnected": 3,
        }

    def test_missing_and_timed_out_count_zero_against_both_full_denominators(self):
        base = self._base()
        # Missing session (routed_snapshot=None)
        miss = cs.score_board_snapshot("b_miss", base, None, execution_status="ok")
        self.assertEqual(miss["execution_status"], "missing_session")
        self.assertEqual(miss["whole_nets"]["clean_complete"], 0)
        self.assertEqual(miss["whole_nets"]["routable"], 2)
        self.assertEqual(miss["independent_connections"]["clean_connected"], 0)
        self.assertEqual(miss["independent_connections"]["total"], 3)
        self.assertEqual(miss["native_metrics"]["opens"], 3)

        # Timed-out session (even if partial routed snapshot exists, default counts 0 against both!)
        partial_routed = {"pads": base["pads"], "pad_groups_by_net": {"A": [["p1", "p2"]]}}
        tout = cs.score_board_snapshot("b_tout", base, partial_routed, execution_status="timed_out")
        self.assertEqual(tout["execution_status"], "timed_out")
        self.assertEqual(tout["whole_nets"]["clean_complete"], 0)
        self.assertEqual(tout["whole_nets"]["routable"], 2)
        self.assertEqual(tout["independent_connections"]["clean_connected"], 0)
        self.assertEqual(tout["independent_connections"]["total"], 3)

        # Opt-in partial timeout scoring retains execution_status="timed_out" separately from quality.
        tout_partial = cs.score_board_snapshot(
            "b_tout_p", base, partial_routed, execution_status="timed_out", count_timed_out_as_zero=False
        )
        self.assertEqual(tout_partial["execution_status"], "timed_out")
        self.assertEqual(tout_partial["whole_nets"]["clean_complete"], 1)
        self.assertEqual(tout_partial["independent_connections"]["clean_connected"], 1)

        # Suite summary keeps full denominators of missing and timed-out boards!
        ok_board = cs.score_board_snapshot(
            "b_ok",
            base,
            {"pads": base["pads"], "pad_groups_by_net": {"A": [["p1", "p2"]], "B": [["p3", "p4", "p5"]]}},
            baseline_drc={"violations": []},
            routed_drc={"violations": []},
        )
        suite = cs.summarize_scores([ok_board, miss, tout])
        self.assertEqual(suite["boards_total"], 3)
        self.assertEqual(suite["boards_clean_complete"], 1)
        self.assertEqual(suite["execution_counts"], {"missing_session": 1, "ok": 1, "timed_out": 1})
        self.assertEqual(suite["whole_nets"]["clean_complete"], 2)
        self.assertEqual(suite["whole_nets"]["routable"], 6)
        self.assertEqual(suite["independent_connections"]["clean_connected"], 3)
        self.assertEqual(suite["independent_connections"]["total"], 9)
        md = cs.format_markdown_table(suite)
        self.assertIn("missing_session", md)
        self.assertIn("timed_out", md)
        self.assertIn("2/6", md)
        self.assertIn("3/9", md)

    def test_invalid_execution_status_and_bench_row_mapping(self):
        with self.assertRaises(ValueError):
            cs.score_board_snapshot("x", {"pads": []}, execution_status="bogus")
        self.assertEqual(cs.execution_status_from_bench_row({"timed_out": True})[0], "timed_out")
        self.assertEqual(cs.execution_status_from_bench_row({"error": "timeout"})[0], "timed_out")
        self.assertEqual(cs.execution_status_from_bench_row({"error": "no result: did not reach"})[0], "no_output")
        self.assertEqual(cs.execution_status_from_bench_row({"error": "missing session file"})[0], "missing_session")
        self.assertEqual(cs.execution_status_from_bench_row({"error": "router exited with 1"})[0], "failed")
        self.assertEqual(cs.execution_status_from_bench_row({})[0], "no_output")
        self.assertEqual(cs.execution_status_from_bench_row({"score": {}})[0], "ok")


class CopperBenchAssertionsTest(unittest.TestCase):
    def test_compact_reports_cannot_hide_a_split_or_an_illegal_join(self):
        import connectivity_diff as diff

        refusal = {"expect_refusal": True, "expected_refusal": {
            "require_unjoined_targets": [{"net": "TARGET", "pad_ids": ["t1", "t2"]}]}}
        with tempfile.TemporaryDirectory() as tmp:
            with open(os.path.join(tmp, "edit_case.kicad_pcb"), "w"):
                pass
            for split, spec in ((True, {}), (False, refusal)):
                full = self._two_net_scores(target_routed=True, split_neighbour=split)
                self.assertTrue(cs.evaluate_assertions(spec, full)["false_accept"])
                with mock.patch.object(cs, "score_kicad_pair", return_value=full):
                    summary = cs.score_bench_run([{"board": "edit_case"}], tmp, compact_nets=True)
                with self.assertRaisesRegex(ValueError, "full pad groups"):
                    cs.evaluate_assertions(spec, summary["boards"][0])
                compact = summary["boards"][0]
                for pair in ((full, compact), (compact, full), (compact, compact)):
                    with self.assertRaisesRegex(ValueError, "full pad groups"):
                        diff.compare_board_scores(*pair)

    def _two_net_scores(self, target_routed=True, target_drc_error=False, split_neighbour=False):
        pads = [
            make_pad("t1", "R1", "1", 0, 0, "TARGET"),
            make_pad("t2", "R2", "1", 2_000_000, 0, "TARGET"),
            make_pad("n1", "C1", "1", 0, 5_000_000, "NEIGHBOUR"),
            make_pad("n2", "C2", "1", 2_000_000, 5_000_000, "NEIGHBOUR"),
        ]
        base = {"pads": pads, "pad_groups_by_net": {"NEIGHBOUR": [["n1", "n2"]]}}
        routed = {
            "pads": pads,
            "pad_groups_by_net": {
                "TARGET": [["t1", "t2"]] if target_routed else [["t1"], ["t2"]],
                "NEIGHBOUR": [["n1"], ["n2"]] if split_neighbour else [["n1", "n2"]],
            },
        }
        viols = []
        if target_drc_error:
            viols.append(make_drc_violation("clearance", [{"uuid": "t1", "description": "Pad 1 [TARGET] of R1"}]))
        return cs.score_board_snapshot(
            "edit_case",
            base,
            routed,
            baseline_drc={"violations": []},
            routed_drc={"violations": viols},
        )

    def test_unchanged_neighbouring_net_passes_and_mutation_is_false_accept(self):
        # Required fixture: unchanged neighbouring net passes; mutating neighbour fails as false_accept!
        score = self._two_net_scores(target_routed=True)
        before_copper = [
            {"kind": "track", "net": "NEIGHBOUR", "layer": "F.Cu", "width": 250_000,
             "start": [0, 5_000_000], "end": [2_000_000, 5_000_000]},
        ]
        # After: NEIGHBOUR track kept (reversed endpoints -> still identical!), TARGET track added inside region.
        after_clean = [
            {"kind": "track", "net": "NEIGHBOUR", "layer": "F.Cu", "width": 250_000,
             "start": [2_000_000, 5_000_000], "end": [0, 5_000_000]},
            {"kind": "track", "net": "TARGET", "layer": "F.Cu", "width": 250_000,
             "start": [0, 0], "end": [2_000_000, 0]},
        ]
        # After (bad): NEIGHBOUR track moved!
        after_mutated = [
            {"kind": "track", "net": "NEIGHBOUR", "layer": "F.Cu", "width": 250_000,
             "start": [0, 5_500_000], "end": [2_000_000, 5_500_000]},
            {"kind": "track", "net": "TARGET", "layer": "F.Cu", "width": 250_000,
             "start": [0, 0], "end": [2_000_000, 0]},
        ]
        spec = {
            "case_id": "route_target_keep_neighbour",
            "expect_refusal": False,
            "intended_edit": {
                "required_complete_nets": ["TARGET"],
                "required_pad_joins": [{"net": "TARGET", "pad_ids": ["t1", "t2"]}],
                "preserve_existing_groups": True,
                "require_zero_new_drc": True,
                "min_clean_independent_connections": 1,
            },
            "permitted_copper_changes": {
                "allowed_nets": ["TARGET"],
                "unchanged_nets": ["NEIGHBOUR"],
                "allowed_regions_nm": [{"x_min": 0, "y_min": -500_000, "x_max": 2_000_000, "y_max": 500_000, "layers": ["F.Cu"]}],
            },
        }

        diff_clean = cs.diff_copper_items(before_copper, after_clean)
        self.assertEqual(diff_clean["kept"], 1)
        self.assertEqual(diff_clean["changed_nets"], ["TARGET"])
        verdict_ok = cs.evaluate_assertions(spec, score, copper_diff=diff_clean)
        self.assertTrue(verdict_ok["passed"])
        self.assertEqual(verdict_ok["outcome"], "true_accept")
        self.assertFalse(verdict_ok["false_accept"])
        self.assertFalse(verdict_ok["false_refusal"])

        diff_bad = cs.diff_copper_items(before_copper, after_mutated)
        self.assertEqual(diff_bad["changed_nets"], ["NEIGHBOUR", "TARGET"])
        verdict_bad = cs.evaluate_assertions(spec, score, copper_diff=diff_bad)
        self.assertFalse(verdict_bad["passed"])
        self.assertEqual(verdict_bad["outcome"], "false_accept")
        self.assertTrue(verdict_bad["false_accept"])
        self.assertFalse(verdict_bad["false_refusal"])
        self.assertFalse(verdict_bad["checks"]["permitted_copper_changes"])

        # Missing copper_diff when permitted_copper_changes is specified fails safely as false_accept.
        verdict_nodiff = cs.evaluate_assertions(spec, score, copper_diff=None)
        self.assertTrue(verdict_nodiff["false_accept"])

    def test_expected_refusal_false_accept_and_false_refusal(self):
        # Required fixture: expected refusal passes; illegal copper is false_accept; refusing feasible is false_refusal.
        refuse_spec = {
            "case_id": "impossible_corridor",
            "expect_refusal": True,
            "expected_refusal": {
                "require_no_new_drc": True,
                "require_no_copper_changes": True,
                "require_no_split_groups": True,
                "require_unjoined_targets": [{"net": "TARGET", "pad_ids": ["t1", "t2"]}],
                "require_refusal_signal": True,
            },
        }
        empty_diff = {"add": [], "remove": [], "kept": 1, "changed_nets": []}

        # 1. Positive refusal: target stays open, 0 new DRC, no copper changes, refusal signaled -> true_refusal!
        s_unrouted = self._two_net_scores(target_routed=False)
        r_true_refusal = cs.evaluate_assertions(refuse_spec, s_unrouted, copper_diff=empty_diff, refusal_reported=True)
        self.assertTrue(r_true_refusal["passed"])
        self.assertEqual(r_true_refusal["outcome"], "true_refusal")
        self.assertFalse(r_true_refusal["false_accept"])
        self.assertFalse(r_true_refusal["false_refusal"])

        # 2. Emitting illegal copper on impossible case -> false_accept!
        s_illegal = self._two_net_scores(target_routed=True, target_drc_error=True, split_neighbour=True)
        bad_diff = {
            "add": [{"kind": "via", "net": "TARGET", "pos": [1_000_000, 0], "diameter": 600_000, "drill": 300_000, "layers": ["B.Cu", "F.Cu"]}],
            "remove": [],
            "kept": 0,
            "changed_nets": ["TARGET"],
        }
        r_false_accept = cs.evaluate_assertions(refuse_spec, s_illegal, copper_diff=bad_diff, refusal_reported=False)
        self.assertFalse(r_false_accept["passed"])
        self.assertEqual(r_false_accept["outcome"], "false_accept")
        self.assertTrue(r_false_accept["false_accept"])
        self.assertFalse(r_false_accept["false_refusal"])
        self.assertGreaterEqual(len(r_false_accept["failures"]), 4)

        # 3. Refusing a feasible case -> false_refusal!
        feasible_spec = {
            "case_id": "feasible_edit",
            "expect_refusal": False,
            "intended_edit": {
                "required_complete_nets": ["TARGET"],
                "required_pad_joins": [{"net": "TARGET", "pad_ids": ["t1", "t2"]}],
            },
        }
        r_false_refusal = cs.evaluate_assertions(feasible_spec, s_unrouted, copper_diff=empty_diff, refusal_reported=True)
        self.assertFalse(r_false_refusal["passed"])
        self.assertEqual(r_false_refusal["outcome"], "false_refusal")
        self.assertFalse(r_false_refusal["false_accept"])
        self.assertTrue(r_false_refusal["false_refusal"])

        # 4. DRC-dirty complete net on feasible case (even with require_zero_new_drc=False) -> false_accept!
        relaxed_spec = {
            "case_id": "dirty_target",
            "expect_refusal": False,
            "intended_edit": {
                "required_complete_nets": ["TARGET"],
                "required_pad_joins": [{"net": "TARGET", "pad_ids": ["t1", "t2"]}],
                "require_zero_new_drc": False,
            },
        }
        s_dirty = self._two_net_scores(target_routed=True, target_drc_error=True)
        r_dirty = cs.evaluate_assertions(relaxed_spec, s_dirty)
        self.assertEqual(r_dirty["outcome"], "false_accept")
        self.assertTrue(r_dirty["false_accept"])

        # Summary aggregation counts all 4 cells accurately.
        summary = cs.summarize_assertions([r_true_refusal, r_false_accept, r_false_refusal, r_dirty])
        self.assertEqual(summary["total"], 4)
        self.assertEqual(summary["passed"], 1)
        self.assertEqual(summary["true_refusal"], 1)
        self.assertEqual(summary["false_accept"], 2)
        self.assertEqual(summary["false_refusal"], 1)
        self.assertEqual(summary["false_accept_cases"], ["impossible_corridor", "dirty_target"])
        self.assertEqual(summary["false_refusal_cases"], ["feasible_edit"])

    def test_copper_diff_from_dsn_ses_and_via_region_checks(self):
        dsn = (
            '(pcb b (parser (string_quote ") (space_in_quoted_tokens on)) (resolution um 10) (unit um)\n'
            ' (network (net N1 (pins R1-1 R2-1)) (net N2 (pins R1-2 R2-2)))\n'
            ' (wiring (wire (path F.Cu 250 0 0 1000 0)(net N2)(type route))))\n'
        )
        ses = (
            '(session b.ses (base_design b.dsn) (routes (resolution um 10)\n'
            ' (library_out (padstack "Via[0-1]_600:300_um" (shape (circle F.Cu 6000 0 0)) (shape (circle B.Cu 6000 0 0))))\n'
            ' (network_out (net N2 (wire (path F.Cu 2500 0 0 10000 0)))\n'
            '  (net N1 (wire (path F.Cu 2500 0 -10000 20000 -10000)) (via "Via[0-1]_600:300_um" 10000 -10000)))))\n'
        )
        diff = cs.copper_diff_from_dsn_ses(dsn, ses)
        self.assertEqual(diff["kept"], 1)
        self.assertEqual(diff["changed_nets"], ["N1"])
        self.assertEqual(len(diff["add"]), 2)
        # Via is at (1_000_000, 1_000_000) nm on F.Cu & B.Cu: passes full-layer region, fails F.Cu-only region.
        via = next(i for i in diff["add"] if i["kind"] == "via")
        self.assertTrue(cs._copper_item_in_region(via, {"x_min": 0, "y_min": 0, "x_max": 2_000_000, "y_max": 2_000_000, "layers": ["F.Cu", "B.Cu"]}))
        self.assertFalse(cs._copper_item_in_region(via, {"x_min": 0, "y_min": 0, "x_max": 2_000_000, "y_max": 2_000_000, "layers": ["F.Cu"]}))
        # Track wrong layer, unknown copper item kind, via canonicalization, and <2 pad join guard.
        track = next(i for i in diff["add"] if i["kind"] == "track")
        self.assertFalse(cs._copper_item_in_region(track, {"x_min": 0, "y_min": 0, "x_max": 5_000_000, "y_max": 5_000_000, "layers": ["B.Cu"]}))
        self.assertFalse(cs._copper_item_in_region({"kind": "zone", "net": "N1"}, {"x_min": 0, "y_min": 0, "x_max": 1, "y_max": 1}))
        cdiff_via = cs.diff_copper_items(
            [{"kind": "via", "net": "N1", "pos": [1, 2], "diameter": 600, "drill": 300, "layers": ["F.Cu", "B.Cu"]}, {"kind": "zone", "net": "N1"}],
            [{"kind": "via", "net": "N1", "pos": [1, 2], "diameter": 600, "drill": 300, "layers": ["B.Cu", "F.Cu"]}, {"kind": "zone", "net": "N1"}],
        )
        self.assertEqual(cdiff_via["kept"], 2)
        self.assertEqual(cdiff_via["changed_nets"], [])
        self.assertTrue(cs._pads_joined_in_net({}, ["only-one"]))

    def test_feasible_assertion_failure_branches_and_suite_discrepancies(self):
        # Cover require_zero_new_drc, preserve_existing_groups split, missing net, min_clean floor, non-ok status.
        s_bad = self._two_net_scores(target_routed=True, target_drc_error=True, split_neighbour=True)
        spec_all = {
            "case_id": "safety_and_missing",
            "expect_refusal": False,
            "intended_edit": {
                "required_complete_nets": ["MISSING_NET"],
                "required_pad_joins": [{"net": "MISSING_JOIN", "pad_ids": ["x", "y"]}],
                "preserve_existing_groups": True,
                "require_zero_new_drc": True,
                "min_clean_independent_connections": 2,
            },
        }
        r_bad = cs.evaluate_assertions(spec_all, s_bad)
        self.assertTrue(r_bad["false_accept"])
        self.assertGreaterEqual(len(r_bad["failures"]), 5)

        s_miss = cs.score_board_snapshot("miss_case", {"pads": [make_pad("a", "R1", "1", 0, 0, "T"), make_pad("b", "R2", "1", 1, 0, "T")]}, None)
        r_miss = cs.evaluate_assertions({"case_id": "miss_case", "intended_edit": {"required_complete_nets": ["T"]}}, s_miss)
        self.assertTrue(r_miss["false_refusal"])

        # Suite reconciliation discrepancy detection and Markdown formatting with assertions + offline + MISMATCH.
        pads = [make_pad("p1", "R1", "1", 0, 0, "N"), make_pad("p2", "R2", "1", 1_000_000, 0, "N")]
        s_mismatch = cs.score_board_snapshot(
            "bad_rec",
            {"pads": pads, "kicad_unconnected": 99},
            {"pads": [make_pad("p1", "R1", "1", 500, 0, "N"), pads[1]], "pad_groups_by_net": {"N": [["p1", "p2"]]}, "kicad_unconnected": 5},
        )
        s_mismatch["reconciliation"]["bench_matches"] = False
        s_offline = cs.score_board_snapshot("off_rec", {"pads": pads}, {"pads": pads, "pad_groups_by_net": {"N": [["p1", "p2"]]}})
        suite = cs.summarize_scores([s_mismatch, s_offline], assertion_results=[r_bad, r_miss])
        self.assertEqual(len(suite["reconciliation_discrepancies"]), 4)
        md = cs.format_markdown_table(suite)
        self.assertIn("MISMATCH", md)
        self.assertIn("offline", md)
        self.assertIn("Assertions: 0/2 passed", md)


class HarnessControlTest(unittest.TestCase):
    def test_incomplete_designer_cannot_pass_and_wrong_score_fails(self):
        pads = [make_pad("a", "J1", "1", 0, 0, "N"), make_pad("b", "J2", "1", 10, 0, "N")]
        base = dict(pads=pads, kicad_unconnected=1)
        record = dict(board="b", baseline=base, designer=dict(base))
        result = cs.control_report("gold", [record])
        self.assertEqual((result["skipped_checks"], result["passed"]), (1, 0))
        record["designer"]["kicad_unconnected"] = 0
        self.assertEqual(cs.control_report("gold", [record])["failed"], 1)
        record["designer"]["pad_groups_by_net"] = {"N": [["a", "b"]]}
        self.assertEqual(cs.control_report("gold", [record])["passed"], 1)
        record["designer"]["pads"] = pads[:1]
        self.assertEqual(cs.control_report("gold", [record])["failed"], 1)
        with self.assertRaisesRegex(ValueError, "duplicate board"):
            cs.control_report("noop", [record, record])
        with self.assertRaisesRegex(ValueError, "at least one"):
            cs.control_report("gold", [])

    def test_zero_opens_are_valid_but_invalid_baseline_counts_are_not(self):
        pad = make_pad("a", "J1", "1", 0, 0, "N")
        base = dict(pads=[pad], kicad_unconnected=0)
        record = dict(board="b", baseline=base, designer=dict(base))
        for mode in ("noop", "gold"):
            self.assertEqual(cs.control_verdict(mode, record)["status"], "passed")
        for count in (None, False, -1, "0"):
            with self.subTest(count=count), self.assertRaisesRegex(ValueError, "invalid KiCad count"):
                cs.control_verdict("gold", dict(record, baseline=dict(base, kicad_unconnected=count)))

    def test_a_count_from_geometry_is_named_and_judged(self):
        pads = [make_pad("a", "J1", "1", 0, 0, "N"), make_pad("b", "J2", "1", 10, 0, "N")]
        base = dict(pads=pads, kicad_unconnected=1, unconnected_source="geometry")
        record = dict(board="b", baseline=base, designer=dict(base))
        for mode, status in (("noop", "passed"), ("gold", "incomplete_design")):
            verdict = cs.control_verdict(mode, record)
            self.assertEqual(verdict["status"], status)
            self.assertIsNone(verdict["kicad_open"])
            self.assertEqual(verdict["geometry_open"], 1)
        # The geometry count includes copper without a pad, so 0 proves that the design is complete.
        record["designer"].update(kicad_unconnected=0, pad_groups_by_net={"N": [["a", "b"]]})
        verdict = cs.control_verdict("gold", record)
        self.assertEqual((verdict["status"], verdict["kicad_open"], verdict["geometry_open"]), ("passed", None, 0))
        # Copper without a pad stays open when all pads touch.
        record["designer"].update(kicad_unconnected=1)
        self.assertEqual(cs.control_verdict("gold", record)["status"], "incomplete_design")

    def test_replay_the_recorded_session_verdicts_without_kicad(self):
        path = os.path.join(ROOT, "bench/sweeps/2026-12-13_e1-net-pad-scoring/scores_29boards.json")
        with open(path, encoding="utf-8") as f:
            saved = json.load(f)
        with mock.patch.object(rt, "use_no_swig", side_effect=AssertionError("live call")):
            replay = cs._replay_assertions(saved)
        self.assertEqual(len(replay["assertion_results"]), 29)
        self.assertEqual(replay["assertions"]["passed"], 13)
        self.assertEqual(replay, saved)
        with tempfile.TemporaryDirectory() as tmp:
            output = os.path.join(tmp, "e1.json")
            self.assertEqual(cs.main(["--rescore", path, "--json", output]), 0)
            with open(path, "rb") as original, open(output, "rb") as copy:
                self.assertEqual(copy.read(), original.read())
        native = saved["boards"][0]["native_metrics"]
        native.pop("new_drc_violations")
        with self.assertRaisesRegex(ValueError, "DRC count"):
            cs._replay_assertions(saved)
        native["new_drc_violations"] = 0
        first = next(iter(saved["boards"][0]["nets"].values()))
        first["component_count"] += 1
        with self.assertRaisesRegex(ValueError, "inconsistent pad groups"):
            cs._replay_assertions(saved)

    def test_both_tools_replay_and_reject_an_altered_verdict(self):
        import paired_bench as pb
        with tempfile.TemporaryDirectory() as tmp:
            out = os.path.join(tmp, "report.json")
            replay = os.path.join(tmp, "replay.json")
            board = os.path.join(ROOT, "bench", "corpus", "krt", "cap_chain.kicad_pcb")
            with mock.patch.object(rt, "use_no_swig", return_value=True), \
                    mock.patch.object(rt, "prepare", return_value=(board, None)), \
                    mock.patch.object(cs, "extract_kicad_board_snapshot", return_value={
                        "pads": [make_pad("a", "U1", "1", 0, 0, "N"), make_pad("b", "U2", "1", 1, 0, "N")],
                        "kicad_unconnected": 1, "copper": {"tracks": 0, "vias": 0},
                    }):
                self.assertEqual(pb.main(["--mode", "noop", board, "--json", out]), 0)
            with mock.patch.object(rt, "use_no_swig", side_effect=AssertionError("live call")):
                self.assertEqual(cs.main(["--rescore", out, "--json", replay]), 0)
                with open(out, "rb") as a, open(replay, "rb") as b:
                    self.assertEqual(a.read(), b.read())
                with open(out, encoding="utf-8") as f:
                    saved = json.load(f)
                saved["verdicts"][0]["connected"] = 1
                with open(out, "w", encoding="utf-8") as f:
                    json.dump(saved, f)
                with contextlib.redirect_stderr(io.StringIO()) as err:
                    self.assertEqual(pb.main(["--rescore", out]), 2)
                self.assertIn("verdicts differ", err.getvalue())
                with contextlib.redirect_stderr(io.StringIO()) as err:
                    self.assertEqual(cs.main(["--rescore", out, "--json", out]), 2)
                    self.assertEqual(cs.main(["--mode", "noop", board, "--json", board]), 2)
                self.assertIn("different file", err.getvalue())
                self.assertIn("overwrite", err.getvalue())


class CliAndBenchReplayTest(unittest.TestCase):
    def test_cli_score_snapshot_and_check_assertions(self):
        pads = [make_pad("p1", "R1", "1", 0, 0, "N1"), make_pad("p2", "R2", "1", 1_000_000, 0, "N1")]
        snapshot = {
            "board": "cli_board",
            "baseline": {"pads": pads, "kicad_unconnected": 1},
            "routed": {"pads": pads, "pad_groups_by_net": {"N1": [["p1", "p2"]]}, "kicad_unconnected": 0},
            "baseline_drc": {"violations": []},
            "routed_drc": {"violations": []},
        }
        spec = {"case_id": "cli_ok", "expect_refusal": False, "intended_edit": {"required_complete_nets": ["N1"]}}
        with tempfile.TemporaryDirectory() as tmp:
            snap_path = os.path.join(tmp, "snap.json")
            score_path = os.path.join(tmp, "score.json")
            spec_path = os.path.join(tmp, "spec.json")
            out_path = os.path.join(tmp, "assert.json")
            with open(snap_path, "w", encoding="utf-8") as f:
                json.dump(snapshot, f)
            with open(spec_path, "w", encoding="utf-8") as f:
                json.dump(spec, f)

            self.assertEqual(cs.main(["score-snapshot", snap_path, "--json", score_path]), 0)
            with open(score_path, encoding="utf-8") as f:
                scored = json.load(f)
            self.assertEqual(scored["whole_nets"]["clean_complete"], 1)

            self.assertEqual(cs.main(["check-assertions", "--spec", spec_path, "--score", score_path, "--json", out_path]), 0)
            with open(out_path, encoding="utf-8") as f:
                ares = json.load(f)
            self.assertEqual(ares["summary"]["true_accept"], 1)

            # stdout paths too
            buf = io.StringIO()
            with contextlib.redirect_stdout(buf):
                self.assertEqual(cs.main(["score-snapshot", snap_path]), 0)
            self.assertEqual(json.loads(buf.getvalue())["board"], "cli_board")

    def test_score_bench_run_and_cli_mocked(self):
        pads = [make_pad("p1", "R1", "1", 0, 0, "N1"), make_pad("p2", "R2", "1", 1_000_000, 0, "N1")]
        fake_ok = cs.score_board_snapshot(
            "b1",
            {"pads": pads, "kicad_unconnected": 1},
            {"pads": pads, "pad_groups_by_net": {"N1": [["p1", "p2"]]}, "kicad_unconnected": 0},
            baseline_drc={"violations": []},
            routed_drc={"violations": []},
        )
        fake_miss = cs.score_board_snapshot("b2", {"pads": pads, "kicad_unconnected": 1}, None, execution_status="timed_out")

        with tempfile.TemporaryDirectory() as tmp:
            for name in ("b1.kicad_pcb", "b1.routed.kicad_pcb", "b2.kicad_pcb"):
                with open(os.path.join(tmp, name), "w", encoding="utf-8") as f:
                    f.write("(kicad_pcb)\n")
            rows = [
                {"board": "b1", "score": {"connections": 1, "routed": 1}},
                {"board": "b2", "timed_out": True, "error": "timeout"},
            ]
            bj = os.path.join(tmp, "bench.json")
            out_json = os.path.join(tmp, "out.json")
            out_md = os.path.join(tmp, "out.md")
            with open(bj, "w", encoding="utf-8") as f:
                json.dump(rows, f)

            with mock.patch.object(cs, "score_kicad_pair", side_effect=[fake_ok, fake_miss]):
                rc = cs.main(["score-bench", "--bench-json", bj, "--artifacts-dir", tmp, "--json", out_json, "--markdown", out_md])
            self.assertEqual(rc, 0)
            with open(out_json, encoding="utf-8") as f:
                summary = json.load(f)
            self.assertEqual(summary["boards_total"], 2)
            self.assertEqual(summary["whole_nets"]["clean_complete"], 1)
            self.assertEqual(summary["whole_nets"]["routable"], 2)
            self.assertTrue(summary["boards"][0]["reconciliation"]["bench_matches"])
            self.assertEqual(summary["reconciliation_discrepancies"], [])
            with open(out_md, encoding="utf-8") as f:
                self.assertIn("0 discrepancies", f.read())

            with mock.patch.object(cs, "score_kicad_pair", side_effect=[fake_ok, fake_miss]):
                self.assertEqual(cs.main(["score-bench", "--bench-json", bj, "--artifacts-dir", tmp,
                                          "--compact-nets", "--include-pads", "--json", out_json]), 0)
            with open(out_json, encoding="utf-8") as f:
                compact = json.load(f)
            for board in summary["boards"]:
                board["compact_nets"] = True
                for key in ("baseline_pad_groups", "pad_groups", "joined_groups", "split_groups"):
                    del board["nets"]["N1"][key]
            self.assertEqual(compact, summary)

            # stdout mode for score-bench + mismatched arg count error + missing stripped FileNotFoundError
            buf = io.StringIO()
            with mock.patch.object(cs, "score_kicad_pair", side_effect=[fake_ok, fake_miss]):
                with contextlib.redirect_stdout(buf):
                    self.assertEqual(cs.main(["score-bench", "--bench-json", bj, "--artifacts-dir", tmp]), 0)
            self.assertIn("0 discrepancies", buf.getvalue())

            with contextlib.redirect_stderr(io.StringIO()):
                with self.assertRaises(SystemExit):
                    cs.main(["score-bench", "--bench-json", bj, bj, "--artifacts-dir", tmp])

            # Fallback paths from unrouted_baseline.report and drc.report
            alt_dir = os.path.join(tmp, "alt")
            os.makedirs(alt_dir)
            base_pcb = os.path.join(alt_dir, "fb.kicad_pcb")
            routed_pcb = os.path.join(alt_dir, "fb.routed.kicad_pcb")
            base_drc = os.path.join(alt_dir, "fb.unrouted.drc.json")
            routed_drc = os.path.join(alt_dir, "fb.routed.drc.json")
            for p in (base_pcb, routed_pcb, base_drc, routed_drc):
                with open(p, "w", encoding="utf-8") as f:
                    f.write("{}\n")
            fb_rows = [{
                "board": "fb",
                "score": {"connections": 1, "routed": 1},
                "unrouted_baseline": {"report": base_drc},
                "drc": {"report": routed_drc},
            }]
            with mock.patch.object(cs, "score_kicad_pair", return_value=fake_ok) as mocked_pair:
                cs.score_bench_run(fb_rows, os.path.join(tmp, "empty_dir"))
                self.assertEqual(mocked_pair.call_args[0][0], base_pcb)
                self.assertEqual(mocked_pair.call_args[0][1], routed_pcb)

            with self.assertRaises(FileNotFoundError):
                cs.score_bench_run([{"board": "nope", "score": {"connections": 1, "routed": 0}}], tmp)

            # check-assertions CLI with --copper-diff, --dsn/--ses, and stdout
            score_p = os.path.join(tmp, "sc.json")
            spec_p = os.path.join(tmp, "sp.json")
            cdiff_p = os.path.join(tmp, "cd.json")
            dsn_p = os.path.join(tmp, "b.dsn")
            ses_p = os.path.join(tmp, "b.ses")
            with open(score_p, "w", encoding="utf-8") as f:
                json.dump(fake_ok, f)
            with open(spec_p, "w", encoding="utf-8") as f:
                json.dump({"case_id": "c", "permitted_copper_changes": {"allowed_nets": ["N1"]}}, f)
            with open(cdiff_p, "w", encoding="utf-8") as f:
                json.dump({"add": [], "remove": [], "kept": 0, "changed_nets": []}, f)
            with open(dsn_p, "w", encoding="utf-8") as f:
                f.write('(pcb b (parser (string_quote ") (space_in_quoted_tokens on)) (resolution um 10) (unit um) (network (net N1 (pins R1-1 R2-1))) (wiring))\n')
            with open(ses_p, "w", encoding="utf-8") as f:
                f.write('(session b.ses (base_design b.dsn) (routes (resolution um 10) (network_out (net N1 (wire (path F.Cu 2500 0 0 10000 0))))))\n')
            buf2 = io.StringIO()
            with contextlib.redirect_stdout(buf2):
                self.assertEqual(cs.main(["check-assertions", "--spec", spec_p, "--score", score_p, "--copper-diff", cdiff_p]), 0)
            self.assertEqual(json.loads(buf2.getvalue())["summary"]["true_accept"], 1)
            buf3 = io.StringIO()
            with contextlib.redirect_stdout(buf3):
                self.assertEqual(cs.main(["check-assertions", "--spec", spec_p, "--score", score_p, "--dsn", dsn_p, "--ses", ses_p]), 0)
            self.assertEqual(json.loads(buf3.getvalue())["summary"]["true_accept"], 1)

            # score-kicad-pair validation errors (pure-Python mocked)
            with self.assertRaises(ValueError):
                cs.score_kicad_pair(None, None)
            with self.assertRaises(FileNotFoundError):
                cs.score_kicad_pair(None, os.path.join(tmp, "does_not_exist.kicad_pcb"))
            buf4 = io.StringIO()
            with mock.patch.object(cs, "score_kicad_pair", return_value=fake_ok):
                with contextlib.redirect_stdout(buf4):
                    self.assertEqual(cs.main(["score-board", "--routed", "x.kicad_pcb", "--no-drc"]), 0)
            self.assertEqual(json.loads(buf4.getvalue())["board"], "b1")


@unittest.skipUnless(HAVE_PCBNEW or REQUIRE_LIVE, "pcbnew not available")
class LiveKiCadConnectivityScoreTest(unittest.TestCase):
    def setUp(self):
        if not HAVE_PCBNEW:
            self.fail("KR_REQUIRE_LIVE=1 but pcbnew could not be imported")

    def test_empty_and_designer_controls_across_both_suites(self):
        import bench
        if not bench.demo_boards() and not REQUIRE_LIVE:
            self.skipTest("KiCad demos not installed")
        corpus = os.path.join(ROOT, "bench", "corpus", "krt")
        paths = cs._control_paths([], corpus, True)
        self.assertEqual(len(paths), 29)
        records = [cs._control_inputs(p, "gold") for p in paths]
        empty = cs.control_report("noop", records)
        self.assertEqual(empty["passed"], 29)
        self.assertEqual(sum(v["total"] for v in empty["verdicts"]), 7523)
        self.assertTrue(all(v["connected"] == v["complete"] == 0 for v in empty["verdicts"]))
        gold = cs.control_report("gold", records)
        self.assertEqual((gold["passed"], gold["skipped_checks"], gold["failed"]), (8, 21, 0))
        for row in gold["verdicts"]:
            with self.subTest(board=row["board"]):
                opens = row["kicad_open"] if row["kicad_open"] is not None else row["geometry_open"]
                if opens > 0:
                    self.assertEqual(row["status"], "incomplete_design")
                else:
                    self.assertEqual(row["connected"], row["total"])
                    self.assertEqual(row["complete"], row["routable"])
        self.assertEqual(cs.control_report("gold", json.loads(json.dumps(records))), gold)

    def test_haasoscope_free_vias_explain_the_four_extra_opens(self):
        import shutil

        source = os.path.join(ROOT, "bench", "corpus", "krt", "haasoscope_pro_max_test.kicad_pcb")
        with tempfile.TemporaryDirectory() as tmp:
            path = shutil.copy(source, tmp)
            rt.copy_project_rules(source, path)
            checked = rt.drc(path)
            self.assertEqual((checked["unconnected"], checked["unconnected_truncated"]), (None, True))
            with mock.patch.object(rt, "use_no_swig", return_value=False):
                native = cs._control_inputs(path, "gold")
            with mock.patch.object(rt, "use_no_swig", return_value=True):
                geometric = cs._control_inputs(path, "gold")
            self.assertEqual(native["baseline"]["kicad_unconnected"], 544)
            self.assertEqual(cs.control_verdict("noop", geometric)["geometry_open"], 544)
            self.assertEqual(native["designer"]["kicad_unconnected"], 548)
            self.assertEqual(cs.control_verdict("gold", native)["status"], "incomplete_design")
            verdict = cs.control_verdict("gold", geometric)
            self.assertEqual((verdict["status"], verdict["kicad_open"], verdict["geometry_open"]),
                             ("incomplete_design", None, 548))

            # Compare the physical pad identities and groups on both sides of the strip.
            pads = native["baseline"]["pads"]
            self.assertEqual(len(pads), 1070)
            expected = defaultdict(list)
            for pad in pads:
                expected[pad["net"]].append([pad["pad_id"]])
            self.assertEqual(len(expected), 526)
            for pair in (native, geometric):
                for snap in (pair["baseline"], pair["designer"]):
                    self.assertEqual(snap["pads"], pads)
                    groups = {net: sorted(parts) for net, parts in snap["pad_groups_by_net"].items()}
                    self.assertEqual(groups, expected)

            board = pcbnew.LoadBoard(path)
            self.assertEqual(len(board.Zones()), 0)
            self.assertEqual(len(board.GetTracks()), 4)
            board.BuildConnectivity()
            by_net = {}
            for via in board.GetTracks():
                self.assertTrue(via.GetIsFree())
                self.assertEqual(len(board.GetConnectivity().GetConnectedItems(via)), 1)
                net = via.GetNetname()
                by_net[net] = len(expected[net]) - 1
                # Start each removal with all four vias.
                trial = pcbnew.LoadBoard(path)
                trial.Delete(next(v for v in trial.GetTracks() if v.GetNetname() == net))
                trial.BuildConnectivity()
                self.assertEqual(trial.GetConnectivity().GetUnconnectedCount(False), 547, net)
                # Disconnect the pads too. The remaining decrease is the pad count for this net.
                for pad in trial.GetPads():
                    if pad.GetNetname() == net:
                        pad.SetNetCode(0)
                trial.BuildConnectivity()
                self.assertEqual(trial.GetConnectivity().GetUnconnectedCount(False), 547 - by_net[net], net)
            self.assertEqual(by_net, {"/fpga_adc/VLVDS": 9, "/fpga_adc/VA19": 15,
                                      "/fpga_adc/VA11": 13, "/fpga_adc/VD11": 5})

    def _check_padless_copper(self, source, stripped, pad_open, expected, off_delta=0):
        import shutil

        def groups(snapshot):
            return {net: sorted(parts) for net, parts in snapshot["pad_groups_by_net"].items()}

        with tempfile.TemporaryDirectory() as tmp:
            path = shutil.copy(source, tmp)
            rt.copy_project_rules(source, path)
            with mock.patch.object(rt, "use_no_swig", return_value=False):
                native = cs._control_inputs(path, "gold")
            with mock.patch.object(rt, "use_no_swig", return_value=True):
                geometric = cs._control_inputs(path, "gold")
            for stage in ("baseline", "designer"):
                self.assertEqual(groups(native[stage]), groups(geometric[stage]))
            opens = pad_open + len(expected)
            for pair in (native, geometric):
                empty = cs.control_verdict("noop", pair)
                self.assertEqual((empty["status"], empty["kicad_open"]), ("passed", stripped))
                gold = cs.control_verdict("gold", pair)
                self.assertEqual((gold["status"], gold["pad_open"], gold["kicad_open"]),
                                 ("incomplete_design", pad_open, opens))

            board = pcbnew.LoadBoard(path)
            board.BuildConnectivity()
            graph = board.GetConnectivity()
            self.assertEqual(graph.GetUnconnectedCount(False), opens + off_delta)
            # Find components before the exclusion of off-board pads. Count each component once.
            components = {}
            for item in board.GetTracks():
                peers = list(graph.GetConnectedItems(item))
                if any(peer.Type() == pcbnew.PCB_PAD_T for peer in peers):
                    continue
                ids = frozenset(peer.m_Uuid.AsString() for peer in peers)
                # KiCad can return a PCB_TRACK wrapper for a via. Use its KiCad type.
                tracks = sum(peer.Type() == pcbnew.PCB_TRACE_T for peer in peers)
                vias = sum(peer.Type() == pcbnew.PCB_VIA_T for peer in peers)
                components[ids] = (item.GetNetname(), tracks, vias)
            self.assertCountEqual(components.values(), expected)

            def check_removal(ids, remaining):
                trial = pcbnew.LoadBoard(path)
                for item in list(trial.GetTracks()):
                    if item.m_Uuid.AsString() in ids:
                        trial.Delete(item)
                after = cs._control_snapshot(trial, pcbnew)
                self.assertEqual(after["kicad_unconnected"], remaining)
                self.assertEqual(groups(after), groups(native["designer"]))

            for ids in components:
                with self.subTest(component=sorted(ids)):
                    check_removal(ids, opens - 1)
            if len(components) > 1:
                check_removal(set().union(*components), pad_open)
            return native["designer"]

    def test_qfn_foreign_track_adds_one_open_without_a_pad(self):
        for name, pad_open in (("qfn_diffpair_escape", 1), ("qfn_interior_pads", 3)):
            with self.subTest(board=name):
                source = os.path.join(ROOT, "bench", "corpus", "krt", name + ".kicad_pcb")
                snap = self._check_padless_copper(source, pad_open, pad_open, [("FOREIGN", 1, 0)])
                labels = {p["pad_id"]: p["label"] for p in snap["pads"]}
                parts = snap["pad_groups_by_net"]["FOREIGN"]
                self.assertCountEqual([[labels[i] for i in group] for group in parts], [["U1-31"], ["U1-32"]])

    def test_mixer_seven_padless_components_and_zone_refill(self):
        import bench
        import shutil

        name = "multichannel_mixer-unrouted.kicad_pcb"
        source = next((p for p in bench.demo_boards() if os.path.basename(p) == name), None)
        if not source and not REQUIRE_LIVE:
            self.skipTest("KiCad mixer demo not installed")
        self.assertIsNotNone(source)
        expected = [("vbias", 0, 1)] * 4 + [("+12V", 3, 1)] * 2 + [("+12V", 1, 0)]
        snap = self._check_padless_copper(source, 160, 101, expected, off_delta=40)
        groups = {net: [part[:] for part in parts] for net, parts in snap["pad_groups_by_net"].items()}
        ids = {p["label"]: p["pad_id"] for p in snap["pads"]}
        bias = "C2-1 IC1-3 IC1-6 IC1-7 IC2-3 IC2-5 IC4-3 IC4-5 IC5-3 IC5-5"
        supply = "C3-2 C12-2 C30-2 IC1-8 IC2-8 IC4-8 J5-1 R1-2"
        self.assertCountEqual(groups["vbias"], [[ids[label]] for label in bias.split()])
        self.assertCountEqual(groups["+12V"], [[ids[label]] for label in supply.split()]
                              + [sorted([ids["C39-2"], ids["IC5-8"]])])

        # Refill closes one GND gap. The seven other gaps stay open.
        with tempfile.TemporaryDirectory() as tmp:
            path = shutil.copy(source, tmp)
            rt.copy_project_rules(source, path)
            board = pcbnew.LoadBoard(path)
            pcbnew.ZONE_FILLER(board).Fill(board.Zones())
            filled = cs._control_snapshot(board, pcbnew)
            geometric = cs.extract_kicad_board_snapshot(path, refill=True)
            groups["GND"].remove([ids["C29-1"]])
            ground = next(part for part in groups["GND"] if ids["C1-2"] in part)
            ground.append(ids["C29-1"])
            ground.sort()
            for result in (filled, geometric):
                self.assertEqual(result["kicad_unconnected"], 107)
                self.assertEqual(result["pad_groups_by_net"].keys(), groups.keys())
                for net, parts in groups.items():
                    self.assertCountEqual(result["pad_groups_by_net"][net], parts, net)

    def test_cap_chain_duplicate_uuids_reconcile_exactly_with_kicad(self):
        board_path = os.path.join(ROOT, "bench", "corpus", "krt", "cap_chain.kicad_pcb")
        snap = cs.extract_kicad_board_snapshot(board_path)
        self.assertEqual(snap["kicad_unconnected"], 4)
        self.assertEqual(len(snap["pads"]), 8)
        self.assertEqual(len({p["pad_id"] for p in snap["pads"]}), 8)

        # Standalone missing-session scoring keeps full denominators (4 nets, 4 independent connections).
        miss = cs.score_kicad_pair(board_path, None, execution_status="missing_session", run_drc_if_missing=False)
        self.assertEqual(miss["execution_status"], "missing_session")
        self.assertEqual(miss["denominators"]["routable_nets"], 4)
        self.assertEqual(miss["denominators"]["total_independent_connections"], 4)
        self.assertEqual(miss["whole_nets"]["clean_complete"], 0)
        self.assertEqual(miss["independent_connections"]["clean_connected"], 0)
        self.assertTrue(miss["reconciliation"]["baseline_matches_kicad"])
        self.assertEqual(miss["reconciliation"]["duplicate_uuid_groups"], 4)

    def test_rp2350_off_board_and_preconnected_reconcile_exactly_with_kicad(self):
        # rp2350 has 33 off-board pads, 5 duplicate Ref-PadNum groups, and pre-connected baseline pads!
        board_path = os.path.join(ROOT, "bench", "corpus", "krt", "rp2350_fpga_eensy_prePlane.kicad_pcb")
        with tempfile.TemporaryDirectory() as tmp:
            stripped, _ = rt.prepare(board_path, tmp)
            res = cs.score_kicad_pair(stripped, stripped, run_drc_if_missing=False)
            self.assertEqual(res["denominators"]["total_independent_connections"], 227)
            self.assertEqual(res["denominators"]["off_board_pad_count"], 33)
            self.assertEqual(res["denominators"]["baseline_preconnected_connections"], 14)
            self.assertTrue(res["reconciliation"]["baseline_matches_kicad"])
            self.assertTrue(res["reconciliation"]["routed_matches_kicad"])
            self.assertTrue(res["reconciliation"]["pad_identities_preserved"])
            self.assertEqual(res["reconciliation"]["duplicate_ref_pad_groups"], 5)

            # CLI score-board standalone mode (no --stripped) works cleanly too.
            out_json = os.path.join(tmp, "standalone.json")
            self.assertEqual(cs.main(["score-board", "--routed", stripped, "--no-drc", "--json", out_json]), 0)
            with open(out_json, encoding="utf-8") as f:
                standalone = json.load(f)
            self.assertTrue(standalone["reconciliation"]["routed_matches_kicad"])

    def test_live_board_with_track_via_zone_and_drc_reports(self):
        # Copy cap_chain, add a track + via + copper zone on DPA_P, and verify full live extraction + DRC loading.
        src_path = os.path.join(ROOT, "bench", "corpus", "krt", "cap_chain.kicad_pcb")
        with tempfile.TemporaryDirectory() as tmp:
            base_path = os.path.join(tmp, "base.kicad_pcb")
            routed_path = os.path.join(tmp, "routed.kicad_pcb")
            b = pcbnew.LoadBoard(src_path)
            pcbnew.SaveBoard(base_path, b)

            # Connect DPA_P pads (J1-1 and C1-1) with a track and add a via + zone on DPA_P.
            dpa_pads = [p for p in b.GetPads() if p.GetNetname() == "DPA_P"]
            self.assertEqual(len(dpa_pads), 2)
            net_code = dpa_pads[0].GetNetCode()
            p0, p1 = dpa_pads[0].GetPosition(), dpa_pads[1].GetPosition()
            trk = pcbnew.PCB_TRACK(b)
            trk.SetStart(p0)
            trk.SetEnd(p1)
            trk.SetWidth(250_000)
            trk.SetLayer(pcbnew.F_Cu)
            trk.SetNetCode(net_code)
            b.Add(trk)

            via = pcbnew.PCB_VIA(b)
            via.SetPosition(p0)
            via.SetWidth(600_000)
            via.SetDrill(300_000)
            via.SetLayerPair(pcbnew.F_Cu, pcbnew.B_Cu)
            via.SetNetCode(net_code)
            b.Add(via)

            zone = pcbnew.ZONE(b)
            zone.SetLayer(pcbnew.B_Cu)
            zone.SetNetCode(net_code)
            ol = zone.Outline()
            ol.NewOutline()
            for x, y in ((0, 0), (5_000_000, 0), (5_000_000, 5_000_000), (0, 5_000_000)):
                ol.Append(x, y)
            b.Add(zone)
            pcbnew.SaveBoard(routed_path, b)

            base_drc = os.path.join(tmp, "base.drc.json")
            routed_drc = os.path.join(tmp, "routed.drc.json")
            for dp in (base_drc, routed_drc):
                with open(dp, "w", encoding="utf-8") as f:
                    json.dump({"violations": [], "unconnected_items": [], "coordinate_units": "mm",
                               "included_severities": ["error", "warning"]}, f)

            res = cs.score_kicad_pair(
                base_path,
                routed_path,
                baseline_drc_path=base_drc,
                routed_drc_path=routed_drc,
                refill_routed=True,
                run_drc_if_missing=False,
            )
            self.assertEqual(res["whole_nets"]["clean_complete"], 1)
            self.assertEqual(res["independent_connections"]["clean_connected"], 1)
            self.assertEqual(res["native_metrics"]["tracks"], 1)
            self.assertEqual(res["native_metrics"]["vias"], 1)
            self.assertTrue(res["reconciliation"]["baseline_matches_kicad"])
            self.assertTrue(res["reconciliation"]["routed_matches_kicad"])
            self.assertTrue(res["nets"]["DPA_P"]["clean_complete"])

            # Also exercise run_drc_if_missing=True path using a mocked rt.drc returning the saved report.
            with mock.patch.object(rt, "drc", side_effect=[{"report": base_drc}, {"report": routed_drc}]):
                res2 = cs.score_kicad_pair(base_path, routed_path, run_drc_if_missing=True)
            self.assertEqual(res2["whole_nets"]["clean_complete"], 1)


if __name__ == "__main__":
    unittest.main()
