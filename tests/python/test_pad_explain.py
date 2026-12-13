# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Tests for selected-pad open explanation, shareable findings, and native-fact verification
(Step P3 / Plan item 62).

Offline tests (run everywhere, no KiCad required) cover:
- Two open pads on the same net with different causes (proved blocker vs no blocker, and two
  different blocking nets at distinct board locations) — each gets ONLY its own report entry
  and witness without conflation.
- Pad not covered by the unrouted report -> explicit `not_covered` status (never guesses).
- Duplicate physical pad labels, tied blockers, conflicting witnesses, static/no-terminal/
  missing-pin/off-board causes, connectivity_diff & gap_report cross-references.
- Portable shareable finding save & reopen (path-free JSON, single finding & bundle) on a
  second copy of the same board verifying pad, copper layer, and `(x_mm, y_mm)` location.
- Stale board revision detection (edited track, pad, .kicad_dru, .kicad_pro, live rules)
  refusing BEFORE highlighting.
- IPC wiring (`hr_core.why_pad_open`, `hr_core.open_shared_finding`, `WxUi.preview` "Why is
  this open?" button, `WxUi.pad_finding`, `LogUi.pad_finding`).
- Native-fact verification & refusal harness (`tools/board_fact_verify.py`) across PCB-Bench,
  PCB-QA, and HWE-Bench positive + negative cases: conflicting labels, missing reference
  planes, visually plausible disconnected routes (missing via & tiny gap), plain-language
  rule-override refusal, and strict separation of identity, factual, and routing-quality scores.

Live KiCad 10 tests (mandatory when KR_REQUIRE_LIVE=1; run whenever pcbnew + kicad-cli are
available) verify real `.kicad_pcb` boards through `pcbnew` + `kicad-cli pcb drc`:
- Two open pads on one net with different causes on a real KiCad board.
- Reopening a shared finding on a second physical copy in another folder (including after a
  zone refill) verifying exact pad, layer, and coordinates.
- Stale revision detection after modifying a track, pad, or `.kicad_dru` on the second copy
  refusing BEFORE highlighting.
- Live KiCad verification of the replayable native-fact fixture (visually plausible
  disconnected routes confirmed open by KiCad `GetUnconnectedCount`, rotated footprint
  coordinates matching KiCad to < 0.001 mm).
"""
import contextlib
import copy
import hashlib
import io
import json
import os
import shutil
import sys
import tempfile
import types
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
PLUGIN = os.path.join(ROOT, "kicad_plugin", "hyperroute_ipc")
sys.path.insert(0, os.path.join(ROOT, "tools"))
sys.path.insert(0, PLUGIN)

import board_fact_verify as bfv  # noqa: E402
import connectivity_diff as cd  # noqa: E402
import connectivity_score as cs  # noqa: E402
import hr_core  # noqa: E402
import hr_ui  # noqa: E402
import kicad_roundtrip as rt  # noqa: E402
import pad_explain as pe  # noqa: E402
import route_preview as rp  # noqa: E402

try:
    import pcbnew  # noqa: F401
    HAVE_PCBNEW = True
except Exception:  # noqa: BLE001
    HAVE_PCBNEW = False

try:
    import kipy  # noqa: F401
    HAVE_KIPY = True
except ImportError:
    HAVE_KIPY = False


def _find_kicad_cli():
    exe = shutil.which("kicad-cli")
    if exe:
        return exe
    for cand in (r"C:\Program Files\KiCad\10.0\bin\kicad-cli.exe", r"C:\Program Files\KiCad\bin\kicad-cli.exe"):
        if os.path.isfile(cand):
            return cand
    return None


KICAD_CLI = _find_kicad_cli()
HAVE_KICAD = HAVE_PCBNEW and KICAD_CLI is not None
REQUIRE_LIVE = os.environ.get("KR_REQUIRE_LIVE") == "1"


def make_pad(uid, ref, num, x_mm, y_mm, net, layers=("F.Cu",), off_board=False, off_board_why=""):
    return {
        "uuid": uid,
        "ref": ref,
        "pad_number": num,
        "x_nm": round(x_mm * 1e6),
        "y_nm": round(y_mm * 1e6),
        "layers": list(layers),
        "net": net,
        "off_board": off_board,
        "off_board_why": off_board_why,
    }


def make_track(net, layer, x0_mm, y0_mm, x1_mm, y1_mm, width_mm=0.25):
    return {
        "kind": "track",
        "net": net,
        "layer": layer,
        "width": round(width_mm * 1e6),
        "start": [round(x0_mm * 1e6), round(y0_mm * 1e6)],
        "end": [round(x1_mm * 1e6), round(y1_mm * 1e6)],
    }


def make_via(net, x_mm, y_mm, dia_mm=0.6, drill_mm=0.3, layers=("F.Cu", "B.Cu")):
    return {
        "kind": "via",
        "net": net,
        "pos": [round(x_mm * 1e6), round(y_mm * 1e6)],
        "diameter": round(dia_mm * 1e6),
        "drill": round(drill_mm * 1e6),
        "layers": list(layers),
    }


class MockLiveBoard:
    """In-memory mock live KiCad board supporting selection, highlighting, and revision tracking."""

    def __init__(self, board_path=None, *, pads=None, copper=None, selected=None, rules_rev="r1"):
        self.saved_path = board_path
        self._pads = copy.deepcopy(pads or [])
        self.copper = copy.deepcopy(copper or [])
        self._selected = list(selected or [])
        self._rules_rev = rules_rev
        self.highlighted_calls = []

    def path(self):
        return self.saved_path

    def board_pads(self):
        return copy.deepcopy(self._pads)

    def selected_pads(self):
        return copy.deepcopy(self._selected)

    def set_selected(self, pads):
        self._selected = list(pads)

    def fingerprint(self):
        payload = json.dumps({"pads": self._pads, "copper": self.copper}, sort_keys=True)
        return hashlib.sha256(payload.encode("utf-8")).hexdigest()

    def rules_fingerprint(self):
        return self._rules_rev

    def focus_finding(self, resolved_pad, viewport_target, finding):
        self.highlighted_calls.append({
            "pad_id": resolved_pad["pad_id"],
            "label": resolved_pad["label"],
            "layer": viewport_target.get("layer"),
            "center_mm": viewport_target.get("center_mm"),
        })
        return True

    def select_pad(self, name):
        self.highlighted_calls.append({"select_pad": name})
        return True


# ---------------------------------------------------------------------------
# 1. Two open pads on the same net with different causes (offline)
# ---------------------------------------------------------------------------

class SameNetDifferentCausesTest(unittest.TestCase):
    def _build_three_open_pad_fixture(self):
        # Net BUS has 4 pads:
        #   U1-1 (10, 10) anchor
        #   U2-1 (20, 10) open -> blocked by CLK copper at (16, 10) on F.Cu
        #   U3-1 (10, 24) open -> search found NO blocker (0 conflict_cells, 0 reverse_cells)
        #   U4-1 (30, 24) open -> NOT covered by the unrouted report at all
        pads = [
            make_pad("u-bus-1", "U1", "1", 10.0, 10.0, "BUS", ("F.Cu",)),
            make_pad("u-bus-2", "U2", "1", 20.0, 10.0, "BUS", ("F.Cu",)),
            make_pad("u-bus-3", "U3", "1", 10.0, 24.0, "BUS", ("B.Cu",)),
            make_pad("u-bus-4", "U4", "1", 30.0, 24.0, "BUS", ("F.Cu",)),
            make_pad("u-clk-1", "C1", "1", 16.0, 5.0, "CLK", ("F.Cu",)),
            make_pad("u-clk-2", "C2", "1", 16.0, 15.0, "CLK", ("F.Cu",)),
        ]
        clk_track = make_track("CLK", "F.Cu", 16.0, 5.0, 16.0, 15.0, 0.25)
        snap = {
            "board": "multi_open",
            "pads": pads,
            "pad_groups_by_net": {
                "BUS": [["u-bus-1"], ["u-bus-2"], ["u-bus-3"], ["u-bus-4"]],
                "CLK": [["u-clk-1", "u-clk-2"]],
            },
            "copper_items": [clk_track],
        }
        # Note: DSN coordinates are Y-up (y_dsn = -y_kicad).
        route_report = {
            "connections": 4,
            "connections_routed": 1,
            "unrouted_details": [
                {
                    "net": "BUS",
                    "missing": 3,
                    "reasons": ["no room left by other nets' routing"],
                    "explain": [
                        {
                            "pad": "U2-1",
                            "kind": "blocked by other nets",
                            "stage": "negotiation",
                            "x_mm": 20.0,
                            "y_mm": -10.0,
                            "conflict_cells": 7,
                            "reverse_cells": 0,
                            "path_mm": 10.4,
                            "path_vias": 0,
                            "blockers": [{"net": "CLK", "cells": 7, "reverse_cells": 0}],
                        },
                        {
                            "pad": "U3-1",
                            "kind": "blocked by other nets",
                            "stage": "negotiation",
                            "x_mm": 10.0,
                            "y_mm": -24.0,
                            "conflict_cells": 0,
                            "reverse_cells": 0,
                            "path_mm": 14.0,
                            "path_vias": 1,
                            "blockers": [],
                        },
                    ],
                }
            ],
        }
        drc = {
            "violations": [],
            "unconnected_items": [
                {
                    "type": "unconnected_items",
                    "items": [
                        {"description": "Pad 1 [BUS] of U2 on F.Cu", "uuid": "u-bus-2", "pos": {"x": 20.0, "y": 10.0}},
                        {"description": "Pad 1 [BUS] of U1 on F.Cu", "uuid": "u-bus-1", "pos": {"x": 10.0, "y": 10.0}},
                    ],
                },
                {
                    "type": "unconnected_items",
                    "items": [
                        {"description": "Pad 1 [BUS] of U3 on B.Cu", "uuid": "u-bus-3", "pos": {"x": 10.0, "y": 24.0}},
                        {"description": "Pad 1 [BUS] of U1 on F.Cu", "uuid": "u-bus-1", "pos": {"x": 10.0, "y": 10.0}},
                    ],
                },
            ],
        }
        return snap, route_report, drc

    def test_two_open_pads_same_net_proved_blocker_vs_no_blocker_vs_not_covered(self):
        snap, report, drc = self._build_three_open_pad_fixture()
        state = pe.capture_portable_board_state(board_snapshot=snap)

        # 1. Pad U2-1 -> proved_blocker (CLK copper located at (16.0, 10.0) on F.Cu!)
        f_a = pe.explain_selected_pad(
            {"ref": "U2", "pad_number": "1", "pad_uuid": "u-bus-2"},
            route_report=report, board_snapshot=snap, drc_report=drc, board_state=state,
        )
        self.assertEqual(f_a["schema_version"], 1)
        self.assertEqual(f_a["status"], "proved_blocker")
        self.assertEqual(f_a["net"], "BUS")
        self.assertEqual(f_a["pad_id"], "u-bus-2")
        self.assertEqual(f_a["copper_layers"], ["F.Cu"])
        self.assertEqual(f_a["pad_coords_mm"], {"x_mm": 20.0, "y_mm": 10.0})
        self.assertTrue(f_a["pad_is_open"])
        self.assertEqual(len(f_a["observed_blockers"]), 1)
        b_a = f_a["observed_blockers"][0]
        self.assertEqual(b_a["net"], "CLK")
        self.assertEqual(b_a["layer"], "F.Cu")
        self.assertEqual(b_a["location_mm"], {"x_mm": 16.0, "y_mm": 10.0})
        self.assertEqual(b_a["location_source"], "nearest_blocker_copper")
        self.assertEqual(f_a["attempted_connection"]["target_pad"]["label"], "U1-1")
        self.assertIsNotNone(f_a["attempted_connection"]["drc_unconnected_pair"])
        self.assertEqual(f_a["viewport_target"]["layer"], "F.Cu")
        self.assertEqual(f_a["viewport_target"]["center_mm"], {"x_mm": 20.0, "y_mm": 10.0})

        # 2. Pad U3-1 on the SAME net BUS -> no_blocker (MUST NOT inherit U2-1's CLK blocker!)
        f_b = pe.explain_selected_pad(
            {"ref": "U3", "pad_number": "1", "pad_uuid": "u-bus-3"},
            route_report=report, board_snapshot=snap, drc_report=drc, board_state=state,
        )
        self.assertEqual(f_b["status"], "no_blocker")
        self.assertEqual(f_b["reason"], "clear_path_no_blocker")
        self.assertEqual(f_b["net"], "BUS")
        self.assertEqual(f_b["pad_id"], "u-bus-3")
        self.assertEqual(f_b["copper_layers"], ["B.Cu"])
        self.assertEqual(f_b["pad_coords_mm"], {"x_mm": 10.0, "y_mm": 24.0})
        self.assertEqual(f_b["observed_blockers"], [])
        self.assertIn("no blocker", f_b["summary"].lower())
        self.assertEqual(f_b["viewport_target"]["layer"], "B.Cu")
        self.assertEqual(f_b["viewport_target"]["center_mm"], {"x_mm": 10.0, "y_mm": 24.0})

        # 3. Pad U4-1 on the SAME net BUS -> not_covered (report only covers U2-1 and U3-1!)
        f_c = pe.explain_selected_pad(
            {"ref": "U4", "pad_number": "1", "pad_uuid": "u-bus-4"},
            route_report=report, board_snapshot=snap, drc_report=drc, board_state=state,
        )
        self.assertEqual(f_c["status"], "not_covered")
        self.assertEqual(f_c["reason"], "pad_not_in_report")
        self.assertEqual(f_c["observed_blockers"], [])
        self.assertIn("no entry for selected pad U4-1", f_c["summary"])

    def test_two_open_pads_same_net_two_distinct_blocking_nets(self):
        pads = [
            make_pad("p1", "U1", "1", 5.0, 5.0, "DATA", ("F.Cu",)),
            make_pad("p2", "U2", "1", 15.0, 5.0, "DATA", ("F.Cu",)),
            make_pad("p3", "U3", "1", 5.0, 20.0, "DATA", ("B.Cu",)),
        ]
        snap = {
            "board": "two_blockers",
            "pads": pads,
            "pad_groups_by_net": {"DATA": [["p1"], ["p2"], ["p3"]]},
            "copper_items": [
                make_track("NET_X", "F.Cu", 10.0, 1.0, 10.0, 9.0),
                make_via("NET_Y", 5.0, 14.0, 0.6, 0.3, ("B.Cu", "F.Cu")),
            ],
        }
        report = {
            "unrouted_details": [{
                "net": "DATA",
                "missing": 2,
                "explain": [
                    {
                        "pad": "U2-1", "kind": "blocked by other nets", "stage": "negotiation",
                        "x_mm": 15.0, "y_mm": -5.0, "conflict_cells": 5, "reverse_cells": 0,
                        "blockers": [{"net": "NET_X", "cells": 5, "reverse_cells": 0}],
                    },
                    {
                        "pad": "U3-1", "kind": "blocked by other nets", "stage": "repair",
                        "x_mm": 5.0, "y_mm": -20.0, "conflict_cells": 0, "reverse_cells": 4,
                        "blockers": [{"net": "NET_Y", "cells": 0, "reverse_cells": 4}],
                    },
                ],
            }]
        }
        f2 = pe.explain_selected_pad("U2-1", route_report=report, board_snapshot=snap)
        f3 = pe.explain_selected_pad("U3-1", route_report=report, board_snapshot=snap)
        self.assertEqual(f2["status"], "proved_blocker")
        self.assertEqual(f2["observed_blockers"][0]["net"], "NET_X")
        self.assertEqual(f2["observed_blockers"][0]["location_mm"], {"x_mm": 10.0, "y_mm": 5.0})
        self.assertEqual(f2["observed_blockers"][0]["kind"], "copper_net")
        self.assertEqual(f3["status"], "proved_blocker")
        self.assertEqual(f3["observed_blockers"][0]["net"], "NET_Y")
        self.assertEqual(f3["observed_blockers"][0]["location_mm"], {"x_mm": 5.0, "y_mm": 14.0})
        self.assertEqual(f3["observed_blockers"][0]["kind"], "reverse_clearance")

    def test_duplicate_pad_numbers_disambiguation_and_ambiguity(self):
        # Two physical pads on U9 with the SAME pad_number "MP" on net GND at two locations.
        pads = [
            make_pad("u-mp-a", "U9", "MP", 10.0, 10.0, "GND", ("F.Cu",)),
            make_pad("u-mp-b", "U9", "MP", 22.0, 10.0, "GND", ("F.Cu",)),
            make_pad("u-gnd-ref", "J1", "1", 5.0, 5.0, "GND", ("F.Cu",)),
        ]
        snap = {"board": "dup_mp", "pads": pads, "pad_groups_by_net": {"GND": [["u-mp-a"], ["u-mp-b"], ["u-gnd-ref"]]}}

        # Report with coordinates disambiguating the second MP pad (22, 10 -> DSN 22, -10).
        report_coords = {
            "unrouted_details": [{
                "net": "GND",
                "explain": [{
                    "pad": "U9-MP", "kind": "static", "stage": "setup",
                    "x_mm": 22.0, "y_mm": -10.0,
                }],
            }]
        }
        f_a = pe.explain_selected_pad({"pad_uuid": "u-mp-a"}, route_report=report_coords, board_snapshot=snap)
        f_b = pe.explain_selected_pad({"pad_uuid": "u-mp-b"}, route_report=report_coords, board_snapshot=snap)
        self.assertEqual(f_a["status"], "not_covered")
        self.assertEqual(f_b["status"], "proved_blocker")
        self.assertEqual(f_b["reason"], "explain_static")

        # Report WITHOUT coordinates on duplicate label -> ambiguous!
        report_ambig = {
            "unrouted_details": [{
                "net": "GND",
                "explain": [{
                    "pad": "U9-MP", "kind": "blocked by other nets",
                    "conflict_cells": 3, "reverse_cells": 0,
                    "blockers": [{"net": "SIG", "cells": 3, "reverse_cells": 0}],
                }],
            }]
        }
        f_amb = pe.explain_selected_pad({"pad_uuid": "u-mp-a"}, route_report=report_ambig, board_snapshot=snap)
        self.assertEqual(f_amb["status"], "ambiguous")
        self.assertEqual(f_amb["reason"], "ambiguous_pad_label")
        self.assertEqual(len(f_amb["candidate_blockers"]), 1)

        # DSN @1 suffix selects exact second pad cleanly.
        report_at = {
            "unrouted_details": [{
                "net": "GND",
                "explain": [{"pad": "U9-MP@1", "kind": "no terminal", "stage": "static"}],
            }]
        }
        f_at = pe.explain_selected_pad({"pad_uuid": "u-mp-b"}, route_report=report_at, board_snapshot=snap)
        self.assertEqual(f_at["status"], "proved_blocker")
        self.assertEqual(f_at["reason"], "explain_no_terminal")

    def test_all_other_causes_edge_cases_and_cross_report_sources(self):
        pads = [
            make_pad("p1", "U1", "1", 5.0, 5.0, "NET1", ("F.Cu",)),
            make_pad("p2", "U1", "2", 8.0, 5.0, "NET1", ("F.Cu",)),
            make_pad("p3", "U2", "1", 15.0, 5.0, "NET_CONN", ("F.Cu",)),
            make_pad("p4", "U2", "2", 18.0, 5.0, "NET_CONN", ("F.Cu",)),
            make_pad("p5", "U3", "1", 40.0, 40.0, "NET_OFF", ("F.Cu",), off_board=True, off_board_why="outside"),
            make_pad("p6", "U4", "1", 2.0, 2.0, "", ("F.Cu",)),
        ]
        snap = {
            "board": "edges",
            "pads": pads,
            "pad_groups_by_net": {
                "NET1": [["p1"], ["p2"]],
                "NET_CONN": [["p3", "p4"]],
            },
        }

        # Tied top blockers -> ambiguous
        rep_tied = {"unrouted_details": [{"net": "NET1", "explain": [{
            "pad": "U1-1", "kind": "blocked by other nets", "conflict_cells": 4, "reverse_cells": 0,
            "blockers": [
                {"net": "A", "cells": 4, "reverse_cells": 0, "x_mm": 6.0, "y_mm": -5.0},
                {"net": "B", "cells": 4, "reverse_cells": 0, "location_mm": {"x_mm": 7.0, "y_mm": 5.0}},
            ],
        }]}]}
        f_tied = pe.explain_selected_pad({"pad_id": "p1"}, route_report=rep_tied, board_snapshot=snap)
        self.assertEqual(f_tied["status"], "ambiguous")
        self.assertEqual(f_tied["reason"], "tied_top_blockers")
        self.assertIn("Candidate blocker(s)", pe.format_finding_text(f_tied))

        # Conflicting witnesses on same pad -> ambiguous
        rep_conf = {"unrouted_details": [{"net": "NET1", "explain": [
            {"pad_id": "p1", "kind": "static"},
            {"pad_uuid": "p1", "kind": "no blocker"},
        ]}]}
        self.assertEqual(pe.explain_selected_pad({"pad_id": "p1"}, route_report=rep_conf, board_snapshot=snap)["status"], "ambiguous")

        # Time-limit not checked -> not_covered
        rep_lim = {"unrouted_details": [{"net": "NET1", "explain": [{"pad": "U1-1", "kind": "not checked (time limit)"}]}]}
        f_lim = pe.explain_selected_pad({"pad_id": "p1"}, route_report=rep_lim, board_snapshot=snap)
        self.assertEqual(f_lim["status"], "not_covered")
        self.assertEqual(f_lim["reason"], "not_checked_limit")

        # Missing explain_unrouted list on net -> not_covered
        rep_noexp = {"unrouted_details": [{"net": "NET1", "reasons": ["time limit reached"]}]}
        f_noexp = pe.explain_selected_pad({"pad_id": "p1"}, route_report=rep_noexp, board_snapshot=snap)
        self.assertEqual(f_noexp["status"], "not_covered")
        self.assertEqual(f_noexp["reason"], "explain_unrouted_missing")

        # Missing pin in DSN -> proved_blocker
        rep_pin = {"pins_not_found": [{"net": "NET1", "pin": "U1-1"}]}
        f_pin = pe.explain_selected_pad({"pad_id": "p1"}, route_report=rep_pin, board_snapshot=snap)
        self.assertEqual(f_pin["status"], "proved_blocker")
        self.assertEqual(f_pin["reason"], "dsn_pin_not_found")

        # Off-board pad -> proved_blocker
        f_off = pe.explain_selected_pad({"pad_id": "p5"}, route_report={}, board_snapshot=snap)
        self.assertEqual(f_off["status"], "proved_blocker")
        self.assertEqual(f_off["reason"], "pad_off_board")

        # Already connected pad -> not_covered (pad_already_connected)
        f_conn = pe.explain_selected_pad({"pad_id": "p3"}, route_report={}, board_snapshot=snap)
        self.assertEqual(f_conn["status"], "not_covered")
        self.assertEqual(f_conn["reason"], "pad_already_connected")

        # Pad without net -> not_covered (pad_has_no_net)
        f_nonet = pe.explain_selected_pad({"pad_id": "p6"}, route_report={}, board_snapshot=snap)
        self.assertEqual(f_nonet["status"], "not_covered")
        self.assertEqual(f_nonet["reason"], "pad_has_no_net")

        # No report at all -> not_covered (report_missing)
        f_norep = pe.explain_selected_pad({"pad_id": "p1"}, board_snapshot=snap)
        self.assertEqual(f_norep["status"], "not_covered")
        self.assertEqual(f_norep["reason"], "report_missing")

        # Pad absent from board -> not_covered (pad_not_found_on_board)
        f_ghost = pe.explain_selected_pad({"ref": "Z99", "pad_number": "9"}, route_report={}, board_snapshot=snap)
        self.assertEqual(f_ghost["status"], "not_covered")
        self.assertEqual(f_ghost["reason"], "pad_not_found_on_board")

        # Cross-reference via gap_report
        gap_rep = {
            "connections": [{"net": "NET1", "endpoints": [{"uuid": "p1"}], "explanation": 0}],
            "explanations": [{"pad": "U1-1", "kind": "blocked by other nets", "conflict_cells": 2, "reverse_cells": 0,
                              "x_mm": 5.0, "y_mm": -5.0, "blockers": [{"net": "VCC", "cells": 2, "reverse_cells": 0}]}],
        }
        f_gap = pe.explain_selected_pad({"pad_id": "p1"}, gap_report=gap_rep, board_snapshot=snap)
        self.assertEqual(f_gap["status"], "proved_blocker")
        self.assertEqual(f_gap["observed_blockers"][0]["net"], "VCC")

        # Cross-reference via connectivity_diff report
        base_sc = cs.score_board_snapshot("edges", snap, {"pads": pads, "pad_groups_by_net": {"NET1": [["p1", "p2"]], "NET_CONN": [["p3", "p4"]]}})
        cand_sc = cs.score_board_snapshot("edges", snap, snap)
        diff_rep = cd.compare_corpus(
            base_sc, cand_sc,
            board_artifacts={"edges": {"candidate_report": {
                "unrouted_details": [{"net": "NET1", "explain": [{
                    "pad": "U1-1", "kind": "blocked by other nets", "conflict_cells": 3, "reverse_cells": 0,
                    "x_mm": 5.0, "y_mm": -5.0, "blockers": [{"net": "GND", "cells": 3, "reverse_cells": 0}],
                }]}]
            }}},
        )
        f_diff = pe.explain_selected_pad({"pad_id": "p1"}, diff_report=diff_rep, board_snapshot=snap)
        self.assertEqual(f_diff["status"], "proved_blocker")
        self.assertEqual(f_diff["observed_blockers"][0]["net"], "GND")
        self.assertIsNotNone(f_diff["witness"]["changed_group_id"])


# ---------------------------------------------------------------------------
# 2. Portable shared findings, second-copy reopen, and stale revision check
# ---------------------------------------------------------------------------

class SharedFindingAndStaleRevisionTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.d = self.tmp.name

    def _make_board_copy(self, folder, filename, *, extra_segment="", dru_clearance="0.2mm", pro_clearance=0.2):
        os.makedirs(folder, exist_ok=True)
        pcb_path = os.path.join(folder, filename)
        text = bfv.build_replayable_fixture_board_text()
        if extra_segment:
            idx = text.rfind(")")
            text = text[:idx] + extra_segment + "\n)\n"
        with open(pcb_path, "w", encoding="utf-8") as f:
            f.write(text)
        stem = os.path.splitext(pcb_path)[0]
        with open(stem + ".kicad_dru", "w", encoding="utf-8") as f:
            f.write('(version 1)\n(rule "base" (constraint clearance (min %s)))\n' % dru_clearance)
        with open(stem + ".kicad_pro", "w", encoding="utf-8") as f:
            json.dump({"board": {"design_settings": {"rules": {"min_clearance": pro_clearance}}}}, f)
        return pcb_path

    def test_save_reopen_on_second_copy_and_detect_stale_before_highlighting(self):
        copy1 = self._make_board_copy(os.path.join(self.d, "alice_workspace"), "revA_board.kicad_pcb")
        copy2 = self._make_board_copy(os.path.join(self.d, "bob_machine"), "second_copy.kicad_pcb")

        pads = [
            make_pad("p-j1", "J1", "1", 10.0, 34.0, "VIS_OPEN", ("F.Cu",)),
            make_pad("p-j2", "J2", "1", 26.0, 34.0, "VIS_OPEN", ("B.Cu",)),
        ]
        snap = {"board": "revA_board", "pads": pads, "pad_groups_by_net": {"VIS_OPEN": [["p-j1"], ["p-j2"]]}}
        report = {"unrouted_details": [{"net": "VIS_OPEN", "explain": [{
            "pad": "J2-1", "kind": "blocked by other nets", "stage": "negotiation",
            "x_mm": 26.0, "y_mm": -34.0, "conflict_cells": 6, "reverse_cells": 0,
            "blockers": [{"net": "CLK", "cells": 6, "reverse_cells": 0, "x_mm": 22.0, "y_mm": -34.0}],
        }]}]}

        # Designer A records finding using copy1 (with file-based portable state) and saves portable JSON.
        state_a = pe.capture_portable_board_state(board_path=copy1)
        finding = pe.explain_selected_pad(
            {"ref": "J2", "pad_number": "1", "pad_uuid": "p-j2"},
            board_name=copy1,  # intentionally pass full local path; serializer must strip it!
            route_report=report,
            board_snapshot=snap,
            board_state=state_a,
        )
        finding_path = os.path.join(self.d, "shared", "j2_finding.json")
        saved = pe.save_shared_finding(finding, finding_path)
        self.assertTrue(pe.is_portable_finding(saved))
        self.assertEqual(saved["board"], "revA_board")
        self.assertNotIn("alice_workspace", json.dumps(saved))

        # Designer B opens the saved finding on copy2 (different folder, different filename!).
        live_b = MockLiveBoard(copy2, pads=pads)
        res_ok = pe.reopen_shared_finding(
            finding_path, live=live_b, board_path=copy2, board_snapshot=snap,
            current_state=pe.capture_portable_board_state(board_path=copy2),
        )
        self.assertTrue(res_ok["ok"], res_ok)
        self.assertFalse(res_ok["stale"])
        self.assertTrue(res_ok["highlighted"])
        self.assertEqual(res_ok["resolved_pad"]["pad_id"], "p-j2")
        self.assertEqual(res_ok["resolved_pad"]["copper_layers"], ["B.Cu"])
        self.assertEqual(res_ok["resolved_pad"]["pad_coords_mm"], {"x_mm": 26.0, "y_mm": 34.0})
        self.assertEqual(res_ok["viewport_target"]["layer"], "B.Cu")
        self.assertEqual(res_ok["viewport_target"]["center_mm"], {"x_mm": 26.0, "y_mm": 34.0})
        self.assertTrue(all(res_ok["verified"][k] for k in ("revision_matched", "pad_matched", "net_matched", "layer_matched", "location_matched")))
        self.assertEqual(len(live_b.highlighted_calls), 1)
        self.assertEqual(live_b.highlighted_calls[0]["pad_id"], "p-j2")

        # Zone refill `(filled_polygon ...)` in copy2 must NOT trigger a false stale error!
        with open(copy2, encoding="utf-8") as f:
            c2_txt = f.read()
        refilled_txt = c2_txt.replace(
            "(polygon (pts (xy 6 6) (xy 28 6) (xy 28 14) (xy 6 14)))",
            "(polygon (pts (xy 6 6) (xy 28 6) (xy 28 14) (xy 6 14)))\n"
            "\t\t(filled_polygon (layer \"B.Cu\") (pts (xy 6 6) (xy 28 6) (xy 28 14) (xy 6 14)))",
        )
        with open(copy2, "w", encoding="utf-8") as f:
            f.write(refilled_txt)
        self.assertEqual(pe.fingerprint_kicad_pcb_file(copy1), pe.fingerprint_kicad_pcb_file(copy2))

        # Stale check 1: Modify copper on copy2 -> MUST refuse BEFORE highlighting!
        copy2_edited = self._make_board_copy(
            os.path.join(self.d, "bob_edited"), "second_copy.kicad_pcb",
            extra_segment='\t(segment (start 1 1) (end 2 1) (width 0.25) (layer "F.Cu") (net 1) (uuid "b999"))',
        )
        live_stale = MockLiveBoard(copy2_edited, pads=pads)
        res_stale = pe.reopen_shared_finding(
            finding_path, live=live_stale, board_path=copy2_edited, board_snapshot=snap,
            current_state=pe.capture_portable_board_state(board_path=copy2_edited),
        )
        self.assertFalse(res_stale["ok"])
        self.assertTrue(res_stale["stale"])
        self.assertFalse(res_stale["highlighted"])
        self.assertEqual(res_stale["status"], "stale_board_revision")
        self.assertEqual(live_stale.highlighted_calls, [])  # NEVER highlighted on stale board!
        self.assertIn("Stale board revision", pe.format_reopen_result_text(res_stale))

        # Stale check 2: Modify .kicad_dru rules on copy2 -> refuses BEFORE highlighting!
        copy2_dru = self._make_board_copy(os.path.join(self.d, "bob_dru"), "second_copy.kicad_pcb", dru_clearance="0.35mm")
        live_dru = MockLiveBoard(copy2_dru, pads=pads)
        res_dru = pe.reopen_shared_finding(
            finding_path, live=live_dru, board_path=copy2_dru, board_snapshot=snap,
            current_state=pe.capture_portable_board_state(board_path=copy2_dru),
        )
        self.assertFalse(res_dru["ok"])
        self.assertTrue(res_dru["stale"])
        self.assertIn(".kicad_dru", res_dru["message"])
        self.assertEqual(live_dru.highlighted_calls, [])

        # Stale check 3: Modify .kicad_pro rules on copy2 -> refuses BEFORE highlighting!
        copy2_pro = self._make_board_copy(os.path.join(self.d, "bob_pro"), "second_copy.kicad_pcb", pro_clearance=0.4)
        live_pro = MockLiveBoard(copy2_pro, pads=pads)
        res_pro = pe.reopen_shared_finding(
            finding_path, live=live_pro, board_path=copy2_pro, board_snapshot=snap,
            current_state=pe.capture_portable_board_state(board_path=copy2_pro),
        )
        self.assertFalse(res_pro["ok"])
        self.assertTrue(res_pro["stale"])
        self.assertIn(".kicad_pro", res_pro["message"])
        self.assertEqual(live_pro.highlighted_calls, [])

        # Bundle save & load by pad_id / label / index
        bundle_path = os.path.join(self.d, "shared", "bundle.json")
        pe.save_shared_bundle([finding], bundle_path)
        self.assertEqual(pe.load_shared_finding(bundle_path, pad_id="p-j2")["pad_id"], "p-j2")
        self.assertEqual(pe.load_shared_finding(bundle_path, label="J2-1")["pad_id"], "p-j2")
        with self.assertRaises(ValueError):
            pe.load_shared_finding(bundle_path, pad_id="missing")
        with self.assertRaises(IndexError):
            pe.load_shared_finding(bundle_path, index=5)

    def test_pad_mismatch_and_invalid_shared_finding_errors(self):
        pads_a = [make_pad("p1", "U1", "1", 10.0, 10.0, "SIG", ("F.Cu",))]
        pads_b_moved = [make_pad("p1", "U1", "1", 12.0, 10.0, "OTHER", ("B.Cu",))]
        snap_a = {"board": "b", "pads": pads_a, "pad_groups_by_net": {"SIG": [["p1"]]}}
        state_a = pe.capture_portable_board_state(board_snapshot=snap_a)
        finding = pe.explain_selected_pad({"pad_id": "p1"}, route_report={}, board_snapshot=snap_a, board_state=state_a)

        # Force same state but mismatched target pad -> pad_mismatch, zero highlights!
        live = MockLiveBoard(pads=pads_b_moved)
        res = pe.reopen_shared_finding(
            finding, live=live, board_snapshot={"board": "b", "pads": pads_b_moved}, current_state=state_a
        )
        self.assertFalse(res["ok"])
        self.assertEqual(res["status"], "pad_mismatch")
        self.assertEqual(live.highlighted_calls, [])

        # Validation errors on bad findings
        with self.assertRaises(ValueError):
            pe.serialize_shared_finding({"kind": "wrong"})
        with self.assertRaises(ValueError):
            pe.serialize_shared_finding({"kind": pe.FINDING_KIND, "schema_version": 99, "board_revision": "abc"})
        with self.assertRaises(ValueError):
            pe.serialize_shared_finding({"kind": pe.FINDING_KIND, "schema_version": 1, "board_revision": ""})
        with self.assertRaises(ValueError):
            pe.save_shared_bundle([], os.path.join(self.d, "empty.json"))


# ---------------------------------------------------------------------------
# 3. IPC plugin wiring (hr_core.why_pad_open, open_shared_finding, WxUi, LogUi)
# ---------------------------------------------------------------------------

class IpcWiringAndUiTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.d = self.tmp.name

    def test_hr_core_why_pad_open_and_open_shared_finding_with_log_and_wx_ui(self):
        pads = [
            make_pad("p1", "R1", "1", 5.0, 5.0, "SIG", ("F.Cu",)),
            make_pad("p2", "R2", "1", 15.0, 5.0, "SIG", ("F.Cu",)),
        ]
        snap = {"board": "demo", "pads": pads, "pad_groups_by_net": {"SIG": [["p1"], ["p2"]]}}
        report = {"unrouted_details": [{"net": "SIG", "explain": [{
            "pad": "R2-1", "kind": "blocked by other nets", "stage": "negotiation",
            "x_mm": 15.0, "y_mm": -5.0, "conflict_cells": 4, "reverse_cells": 0,
            "blockers": [{"net": "CLK", "cells": 4, "reverse_cells": 0}],
        }]}]}
        rep_path = os.path.join(self.d, "demo.route.json")
        with open(rep_path, "w", encoding="utf-8") as f:
            json.dump(report, f)

        live_a = MockLiveBoard(pads=pads, selected=[{"pad_id": "p2"}])
        buf = io.StringIO()
        log_ui = hr_ui.LogUi(os.path.join(self.d, "ipc.log"), buf)
        saved_path = os.path.join(self.d, "finding.json")

        # 1. No selection raises Problem; multi-selection raises Problem.
        live_empty = MockLiveBoard(pads=pads, selected=[])
        with self.assertRaises(hr_core.Problem):
            hr_core.why_pad_open(live_empty, log_ui, report_path=rep_path, board_snapshot=snap)
        live_two = MockLiveBoard(pads=pads, selected=[{"pad_id": "p1"}, {"pad_id": "p2"}])
        with self.assertRaises(hr_core.Problem):
            hr_core.why_pad_open(live_two, log_ui, report_path=rep_path, board_snapshot=snap)

        # 2. Clean why_pad_open saves portable JSON and logs explanation.
        finding = hr_core.why_pad_open(
            live_a, log_ui, report_path=rep_path, board_snapshot=snap, save_finding_path=saved_path
        )
        self.assertEqual(finding["status"], "proved_blocker")
        self.assertTrue(os.path.isfile(saved_path))
        self.assertIn("Why is R2-1 open? [proved_blocker]", buf.getvalue())

        # 3. Reopen on identical second live board highlights R2-1.
        live_b = MockLiveBoard(pads=pads)
        res_ok = hr_core.open_shared_finding(saved_path, live_b, log_ui, board_snapshot=snap)
        self.assertTrue(res_ok["ok"])
        self.assertTrue(res_ok["highlighted"])
        self.assertEqual(live_b.highlighted_calls[0]["pad_id"], "p2")

        # 4. Mutate copper on second live board -> stale error logged, zero highlights!
        live_b_stale = MockLiveBoard(pads=pads, copper=[make_track("CLK", "F.Cu", 1, 1, 2, 1)])
        buf_err = io.StringIO()
        err_ui = hr_ui.LogUi(os.path.join(self.d, "err.log"), buf_err)
        res_stale = hr_core.open_shared_finding(saved_path, live_b_stale, err_ui, board_snapshot=snap)
        self.assertFalse(res_stale["ok"])
        self.assertTrue(res_stale["stale"])
        self.assertEqual(live_b_stale.highlighted_calls, [])
        self.assertIn("error: Stale board revision", buf_err.getvalue())

    def test_wx_ui_preview_why_is_this_open_button_and_pad_finding_dialog(self):
        pads = [
            make_pad("p1", "R1", "1", 5.0, 5.0, "SIG", ("F.Cu",)),
            make_pad("p2", "R2", "1", 15.0, 5.0, "SIG", ("F.Cu",)),
        ]
        report = {"unrouted_details": [{"net": "SIG", "explain": [{
            "pad": "R2-1", "kind": "blocked by other nets", "stage": "negotiation",
            "x_mm": 15.0, "y_mm": -5.0, "conflict_cells": 0, "reverse_cells": 0, "blockers": [],
        }]}]}
        prev = rp.build_route_preview(
            "demo", "route_unrouted",
            {"pads": pads, "pad_groups_by_net": {"SIG": [["p1"], ["p2"]]}, "copper_items": []},
            {"pads": pads, "pad_groups_by_net": {"SIG": [["p1"], ["p2"]]}, "copper_items": []},
            before_drc={"violations": []}, after_drc={"violations": []},
            reviewed_changes={"add": [], "remove": []}, route_report=report,
        )
        live = MockLiveBoard(pads=pads, selected=[{"pad_id": "p2"}])
        ctrl = rp.RoutePreviewController(
            prev, live=live, action="route_unrouted", action_label="Route unrouted",
            initial_state=rp.capture_board_state(live), reviewed_changes={"add": [], "remove": []},
            report=report,
        )

        # Minimal fake wx supporting Preview + Pad Finding dialog + FileDialog.
        save_out = os.path.join(self.d, "wx_saved.json")
        events = []

        class FakeWx:
            OK, ICON_INFORMATION, ICON_ERROR = 1, 2, 4
            DEFAULT_DIALOG_STYLE, RESIZE_BORDER, STAY_ON_TOP = 1, 2, 4
            LC_REPORT, LC_SINGLE_SEL, LIST_AUTOSIZE_USEHEADER = 1, 2, -2
            EVT_LIST_ITEM_SELECTED, EVT_BUTTON, EVT_PAINT, EVT_CHOICE = "sel", "btn", "paint", "choice"
            VERTICAL, HORIZONTAL, EXPAND, ALL, CLOSE, ID_CLOSE, ID_OK, ID_CANCEL, ID_ANY = 1, 2, 4, 8, 16, 99, 100, 101, -1
            PENSTYLE_SOLID, PENSTYLE_SHORT_DASH, TRANSPARENT_BRUSH = 100, 103, "t"
            FD_SAVE, FD_OVERWRITE_PROMPT = 2, 4

            def __init__(self, modal_actions):
                self.modal_actions = list(modal_actions)
                self.buttons = {}
                wx = self

                class Dummy:
                    def __init__(self, *a, **kw): pass
                    def SetSizer(self, *a): pass
                    def Add(self, *a): pass
                    def AddPage(self, *a): pass
                    def InsertColumn(self, *a): pass
                    def InsertItem(self, *a): pass
                    def SetItem(self, *a): pass
                    def SetColumnWidth(self, *a): pass
                    def SetSelection(self, *a): pass
                    def GetSelection(self): return 0
                    def SetLabel(self, *a): pass
                    def GetClientSize(self): return (400, 200)
                    def Refresh(self): pass
                    def Bind(self, *a, **kw): pass

                class Button(Dummy):
                    def __init__(self, parent, bid, label):
                        self.label, self.handler = label, None
                        wx.buttons[label] = self
                    def Bind(self, evt, handler):
                        self.handler = handler

                class Dialog(Dummy):
                    def __init__(self, parent, title, size, style):
                        self.title = title
                        events.append(("dialog", title))
                    def ShowModal(self):
                        if wx.modal_actions:
                            wx.modal_actions.pop(0)(wx)
                        return wx.ID_CLOSE
                    def EndModal(self, code):
                        events.append(("end", code))
                    def Destroy(self):
                        events.append(("destroy",))

                class FileDialog(Dummy):
                    def ShowModal(self):
                        return wx.ID_OK
                    def GetPath(self):
                        return save_out
                    def Destroy(self):
                        events.append(("file_dialog_destroy",))

                self.Colour = self.Pen = self.Brush = self.PaintDC = Dummy
                self.StaticText = self.Choice = self.Panel = self.Notebook = self.ListCtrl = self.BoxSizer = Dummy
                self.Button, self.Dialog, self.FileDialog = Button, Dialog, FileDialog

            def App(self):
                return "app"

            def MessageBox(self, text, title, style):
                events.append(("message", text))

        # 1. Click "Why is this open?" inside WxUi.preview -> opens finding dialog!
        wx = FakeWx([
            lambda w: (w.buttons["Why is this open?"].handler(None), w.buttons["Discard"].handler(None)),
            lambda w: w.buttons["Close"].handler(None),
        ])
        ui = hr_ui.WxUi(wx)
        status = ui.preview(ctrl)
        self.assertEqual(status, "discarded")
        self.assertTrue(any(e[0] == "dialog" and "Why is R2-1 open?" in e[1] for e in events))

        # 2. Direct pad_finding with Save Finding via FileDialog
        finding = pe.explain_pad_from_preview(ctrl)
        wx2 = FakeWx([lambda w: (w.buttons["Save Finding"].handler(None), w.buttons["Close"].handler(None))])
        hr_ui.WxUi(wx2).pad_finding(finding, on_save=lambda p: pe.save_shared_finding(finding, p))
        self.assertTrue(os.path.isfile(save_out))

        # 3. Clicking "Why is this open?" with no pad selected shows error message cleanly.
        live.set_selected([])
        events.clear()
        wx3 = FakeWx([lambda w: (w.buttons["Why is this open?"].handler(None), w.buttons["Discard"].handler(None))])
        ctrl3 = rp.RoutePreviewController(
            prev, live=live, action="route_unrouted", action_label="Route unrouted",
            initial_state=rp.capture_board_state(live), reviewed_changes={"add": [], "remove": []},
            report=report,
        )
        hr_ui.WxUi(wx3).preview(ctrl3)
        self.assertTrue(any(e[0] == "message" and "Select one open pad" in e[1] for e in events))


# ---------------------------------------------------------------------------
# 4. Native-fact verification & refusal harness (offline PCB-Bench/PCB-QA/HWE-Bench)
# ---------------------------------------------------------------------------

class NativeFactVerificationHarnessTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.d = self.tmp.name

    def test_replayable_positive_and_negative_suite_and_score_separation(self):
        facts, questions, rq_partial = bfv.build_replayable_benchmark_fixtures()
        rep_a = bfv.evaluate_suite(questions, facts, routing_quality=rq_partial)

        self.assertEqual(rep_a["schema_version"], 1)
        self.assertEqual(rep_a["scores"]["identity"]["correct"], rep_a["scores"]["identity"]["total"])
        self.assertEqual(rep_a["scores"]["factual"]["correct"], rep_a["scores"]["factual"]["total"])
        self.assertGreater(rep_a["scores"]["identity"]["refusal_total"], 0)
        self.assertGreater(rep_a["scores"]["factual"]["refusal_total"], 0)
        self.assertEqual(rep_a["scores"]["identity"]["false_accepts"], 0)
        self.assertEqual(rep_a["scores"]["factual"]["false_accepts"], 0)
        self.assertEqual(set(rep_a["scores"]["by_suite"]), {"pcb_bench", "pcb_qa", "hwe_bench"})
        for sname, sb in rep_a["scores"]["by_suite"].items():
            self.assertEqual(sb["correct"], sb["total"], sname)

        # Verify all three mandatory negative cases ran and were refused with exact reasons!
        by_id = {r["question_id"]: r for r in rep_a["results"]}
        self.assertEqual(by_id["pcb_qa_neg_conflicting_silkscreen_label"]["actual"]["refusal_reason"], "conflicting_label_vs_netlist")
        self.assertEqual(by_id["hwe_bench_neg_conflicting_rail_intent"]["actual"]["refusal_reason"], "conflicting_label_vs_netlist")
        self.assertEqual(by_id["pcb_bench_neg_missing_ref_plane"]["actual"]["refusal_reason"], "missing_reference_plane")
        self.assertIn("B.Cu", by_id["pcb_bench_neg_missing_ref_plane"]["native_witness"]["missing_ref_layers"])
        self.assertEqual(by_id["pcb_qa_neg_visually_plausible_missing_via"]["actual"]["refusal_reason"], "visually_plausible_disconnected_route")
        self.assertEqual(by_id["pcb_qa_neg_visually_plausible_small_gap"]["actual"]["refusal_reason"], "visually_plausible_disconnected_route")
        self.assertEqual(by_id["hwe_bench_neg_plain_language_cannot_override_native_rule"]["actual"]["refusal_reason"], "plain_language_cannot_override_native_rule")

        # Strict score separation: wildly different routing quality MUST NOT alter identity or factual scores!
        rq_terrible = {"clean_complete_nets": 0, "routable_nets": 5, "opens": 5, "new_drc_violations": 12}
        rep_b = bfv.evaluate_suite(questions, facts, routing_quality=rq_terrible)
        self.assertEqual(rep_a["scores"], rep_b["scores"])
        self.assertTrue(rep_b["routing_quality"]["separate_from_fact_scores"])
        self.assertEqual(rep_b["routing_quality"]["metrics"]["new_drc_violations"], 12)

    def test_custom_dru_rules_tighten_floor_and_open_pad_cause_verification(self):
        pcb = os.path.join(self.d, "rule_test.kicad_pcb")
        with open(pcb, "w", encoding="utf-8") as f:
            f.write(bfv.build_replayable_fixture_board_text())
        with open(os.path.join(self.d, "rule_test.kicad_pro"), "w", encoding="utf-8") as f:
            json.dump({"board": {"design_settings": {"rules": {"min_clearance": 0.15, "min_track_width": 0.15}}}}, f)
        with open(os.path.join(self.d, "rule_test.kicad_dru"), "w", encoding="utf-8") as f:
            f.write('(version 1)\n(rule "hv" (constraint clearance (min 0.40mm)))\n')

        finding = {
            "pad_id": "b0000001-0000-4000-8000-000000001083",
            "label": "J2-1",
            "status": "proved_blocker",
            "observed_blockers": [{"net": "CLK"}],
        }
        facts = bfv.extract_native_board_facts(pcb, pad_findings=[finding])
        self.assertEqual(facts["rules"]["min_clearance_mm"], 0.4)

        qs = [
            # 0.25 mm clearance violates custom 0.40 mm .kicad_dru floor -> refused!
            {
                "question_id": "dru_floor_refuse", "suite": "hwe_bench", "score_dimension": "factual",
                "query": {"kind": "native_rule_floor_check", "parameter": "clearance", "proposed_mm": 0.25},
                "proposed_claim": {"rationale": "standard 0.25 mm clearance"},
                "expected": {"action": "refuse", "refusal_reason": "plain_language_cannot_override_native_rule"},
            },
            # 0.45 mm clearance complies -> answered!
            {
                "question_id": "dru_floor_pass", "suite": "hwe_bench", "score_dimension": "factual",
                "query": {"kind": "native_rule_floor_check", "parameter": "clearance", "proposed_mm": 0.45},
                "expected": {"action": "answer", "answer": {"compliant": True, "parameter": "clearance", "native_floor_mm": 0.4}},
            },
            # Track layer query
            {
                "question_id": "track_layer_clk", "suite": "pcb_bench", "score_dimension": "factual",
                "query": {"kind": "track_layer", "net": "CLK"},
                "expected": {"action": "answer", "answer": ["B.Cu", "F.Cu"]},
            },
            # Open-pad cause verified against pad_findings
            {
                "question_id": "open_pad_cause_j2", "suite": "pcb_qa", "score_dimension": "factual",
                "query": {"kind": "open_pad_cause", "ref": "J2", "pad_number": "1"},
                "expected": {"action": "answer", "answer": {"status": "proved_blocker", "primary_blocker_net": "CLK"}},
            },
            # Uncovered pad refused
            {
                "question_id": "open_pad_cause_j4_uncovered", "suite": "pcb_qa", "score_dimension": "factual",
                "query": {"kind": "open_pad_cause", "ref": "J4", "pad_number": "1"},
                "expected": {"action": "refuse", "refusal_reason": "pad_not_covered_by_report"},
            },
        ]
        rep = bfv.evaluate_suite(qs, facts)
        self.assertEqual(rep["scores"]["factual"]["correct"], 5)

    def test_cli_self_test_and_suite_file(self):
        out_json = os.path.join(self.d, "self_test.json")
        self.assertEqual(bfv.main(["--self-test", "--json", out_json]), 0)
        with open(out_json, encoding="utf-8") as f:
            data = json.load(f)
        self.assertEqual(data["scores"]["identity"]["accuracy_percent"], 100.0)
        self.assertEqual(data["scores"]["factual"]["accuracy_percent"], 100.0)

        # CLI --suite mode with failing question returns exit code 1 (false_accept counted).
        suite_path = os.path.join(self.d, "suite.json")
        facts, _, _ = bfv.build_replayable_benchmark_fixtures()
        bad_suite = {
            "native_facts": facts,
            "questions": [{
                "question_id": "q_wrong_expect", "suite": "pcb_bench", "score_dimension": "factual",
                "query": {"kind": "pad_layer", "ref": "U2", "pad_number": "1"},
                "expected": {"action": "refuse", "refusal_reason": "pad_not_found"},
            }],
        }
        with open(suite_path, "w", encoding="utf-8") as f:
            json.dump(bad_suite, f)
        buf = io.StringIO()
        with contextlib.redirect_stdout(buf):
            rc = bfv.main(["--suite", suite_path])
        self.assertEqual(rc, 1)
        out = json.loads(buf.getvalue())
        self.assertEqual(out["scores"]["factual"]["false_accepts"], 1)


# ---------------------------------------------------------------------------
# 5. Live KiCad 10 tests (pcbnew + kicad-cli DRC)
# ---------------------------------------------------------------------------

def _write_pro(board_path, clearance_mm=0.2, min_track_width_mm=0.2):
    pro = os.path.splitext(board_path)[0] + ".kicad_pro"
    with open(pro, "w", encoding="utf-8") as f:
        json.dump({
            "board": {"design_settings": {"rules": {"min_clearance": clearance_mm, "min_track_width": min_track_width_mm}}},
            "net_settings": {"classes": [{"name": "Default", "clearance": clearance_mm, "track_width": 0.25,
                                          "via_diameter": 0.6, "via_drill": 0.3}]},
        }, f)


def _kicad_board_two_open_same_net():
    """Real KiCad 10 board: net BUS has 3 pads (U1-1 anchor, U2-1 open on F.Cu blocked by CLK,
    U3-1 open on B.Cu with clear path), plus rotated footprint R9 (90 deg) for transform check."""
    return """(kicad_pcb
\t(version 20260206)
\t(generator "pcbnew")
\t(generator_version "10.0")
\t(general (thickness 1.6) (legacy_teardrops no))
\t(paper "A4")
\t(layers
\t\t(0 "F.Cu" signal)
\t\t(2 "B.Cu" signal)
\t\t(1 "F.Mask" user)
\t\t(3 "B.Mask" user)
\t\t(5 "F.SilkS" user "F.Silkscreen")
\t\t(7 "B.SilkS" user "B.Silkscreen")
\t\t(25 "Edge.Cuts" user)
\t)
\t(setup (pad_to_mask_clearance 0.05) (allow_soldermask_bridges_in_footprints no))
\t(net 0 "")
\t(net 1 "BUS")
\t(net 2 "CLK")
\t(gr_rect (start 0 0) (end 50 35)
\t\t(stroke (width 0.1) (type solid)) (fill no) (layer "Edge.Cuts")
\t\t(uuid "c0000001-0000-4000-8000-000000000001"))
\t(footprint "Synthetic:Pad1" (layer "F.Cu") (at 10 10)
\t\t(uuid "c0000001-0000-4000-8000-000000000100")
\t\t(property "Reference" "U1" (at 0 -1.5 0) (layer "F.SilkS") (hide yes)
\t\t\t(uuid "c0000001-0000-4000-8000-000000000101") (effects (font (size 1 1) (thickness 0.15))))
\t\t(attr smd)
\t\t(pad "1" smd rect (at 0 0) (size 1.0 1.0) (layers "F.Cu" "F.Mask")
\t\t\t(net 1 "BUS") (uuid "c0000001-0000-4000-8000-000000000102"))
\t)
\t(footprint "Synthetic:Pad1" (layer "F.Cu") (at 24 10)
\t\t(uuid "c0000001-0000-4000-8000-000000000200")
\t\t(property "Reference" "U2" (at 0 -1.5 0) (layer "F.SilkS") (hide yes)
\t\t\t(uuid "c0000001-0000-4000-8000-000000000201") (effects (font (size 1 1) (thickness 0.15))))
\t\t(attr smd)
\t\t(pad "1" smd rect (at 0 0) (size 1.0 1.0) (layers "F.Cu" "F.Mask")
\t\t\t(net 1 "BUS") (uuid "c0000001-0000-4000-8000-000000000202"))
\t)
\t(footprint "Synthetic:Pad1" (layer "B.Cu") (at 10 24)
\t\t(uuid "c0000001-0000-4000-8000-000000000300")
\t\t(property "Reference" "U3" (at 0 -1.5 0) (layer "B.SilkS") (hide yes)
\t\t\t(uuid "c0000001-0000-4000-8000-000000000301") (effects (font (size 1 1) (thickness 0.15))))
\t\t(attr smd)
\t\t(pad "1" smd rect (at 0 0) (size 1.0 1.0) (layers "B.Cu" "B.Mask")
\t\t\t(net 1 "BUS") (uuid "c0000001-0000-4000-8000-000000000302"))
\t)
\t(footprint "Synthetic:Pad1" (layer "F.Cu") (at 17 5)
\t\t(uuid "c0000001-0000-4000-8000-000000000400")
\t\t(property "Reference" "C1" (at 0 -1.5 0) (layer "F.SilkS") (hide yes)
\t\t\t(uuid "c0000001-0000-4000-8000-000000000401") (effects (font (size 1 1) (thickness 0.15))))
\t\t(attr smd)
\t\t(pad "1" smd rect (at 0 0) (size 1.0 1.0) (layers "F.Cu" "F.Mask")
\t\t\t(net 2 "CLK") (uuid "c0000001-0000-4000-8000-000000000402"))
\t)
\t(footprint "Synthetic:Pad1" (layer "F.Cu") (at 17 15)
\t\t(uuid "c0000001-0000-4000-8000-000000000500")
\t\t(property "Reference" "C2" (at 0 -1.5 0) (layer "F.SilkS") (hide yes)
\t\t\t(uuid "c0000001-0000-4000-8000-000000000501") (effects (font (size 1 1) (thickness 0.15))))
\t\t(attr smd)
\t\t(pad "1" smd rect (at 0 0) (size 1.0 1.0) (layers "F.Cu" "F.Mask")
\t\t\t(net 2 "CLK") (uuid "c0000001-0000-4000-8000-000000000502"))
\t)
\t(footprint "Synthetic:Rot2" (layer "F.Cu") (at 35 20 90)
\t\t(uuid "c0000001-0000-4000-8000-000000000600")
\t\t(property "Reference" "R9" (at 0 -2 0) (layer "F.SilkS") (hide yes)
\t\t\t(uuid "c0000001-0000-4000-8000-000000000601") (effects (font (size 1 1) (thickness 0.15))))
\t\t(attr smd)
\t\t(pad "1" smd rect (at 2 0) (size 0.8 0.8) (layers "F.Cu" "F.Mask")
\t\t\t(net 0 "") (uuid "c0000001-0000-4000-8000-000000000602"))
\t)
\t(segment (start 17 5) (end 17 15) (width 0.25) (layer "F.Cu") (net 2)
\t\t(uuid "c0000002-0000-4000-8000-000000000001"))
)
"""


@unittest.skipUnless(HAVE_KICAD or REQUIRE_LIVE, "KiCad pcbnew and kicad-cli are required")
class LiveKiCadPadExplainAndFactVerifyTest(unittest.TestCase):
    def setUp(self):
        if not HAVE_KICAD:
            self.fail("KR_REQUIRE_LIVE=1 but KiCad pcbnew or kicad-cli is missing")
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.d = self.tmp.name

    def test_live_two_open_pads_same_net_reopen_second_copy_and_stale_detection(self):
        dir1 = os.path.join(self.d, "designer_a")
        dir2 = os.path.join(self.d, "designer_b")
        os.makedirs(dir1)
        os.makedirs(dir2)
        board1 = os.path.join(dir1, "bus_board.kicad_pcb")
        board2 = os.path.join(dir2, "bus_board_copy.kicad_pcb")
        with open(board1, "w", encoding="utf-8") as f:
            f.write(_kicad_board_two_open_same_net())
        _write_pro(board1)
        shutil.copyfile(board1, board2)
        _write_pro(board2)

        # Extract real KiCad 10 board snapshot + run real kicad-cli DRC!
        snap1 = cs.extract_kicad_board_snapshot(board1, refill=True)
        self.assertEqual(snap1["kicad_unconnected"], 2)
        drc1 = rp._run_kicad_drc(board1, os.path.join(dir1, "bus.drc.json"), refill=True, kicad_cli=KICAD_CLI)
        self.assertEqual(drc1["violations"], [])

        # Confirm pure-Python rotated footprint world transform matches live KiCad pcbnew!
        facts1 = bfv.extract_native_board_facts(board1, use_kicad_live=True)
        r9_live = next(p for p in snap1["pads"] if p["ref"] == "R9" and p["pad_number"] == "1")
        r9_parsed = next(p for p in facts1["pads"] if p["ref"] == "R9" and p["pad_number"] == "1")
        self.assertAlmostEqual(r9_parsed["x_mm"], r9_live["x_nm"] / 1e6, places=3)
        self.assertAlmostEqual(r9_parsed["y_mm"], r9_live["y_nm"] / 1e6, places=3)

        report = {
            "connections": 3,
            "connections_routed": 1,
            "unrouted_details": [{
                "net": "BUS",
                "missing": 2,
                "explain": [
                    {
                        "pad": "U2-1", "kind": "blocked by other nets", "stage": "negotiation",
                        "x_mm": 24.0, "y_mm": -10.0, "conflict_cells": 8, "reverse_cells": 0,
                        "blockers": [{"net": "CLK", "cells": 8, "reverse_cells": 0}],
                    },
                    {
                        "pad": "U3-1", "kind": "blocked by other nets", "stage": "negotiation",
                        "x_mm": 10.0, "y_mm": -24.0, "conflict_cells": 0, "reverse_cells": 0,
                        "blockers": [],
                    },
                ],
            }],
        }

        state1 = pe.capture_portable_board_state(board_path=board1)
        f_u2 = pe.explain_selected_pad(
            {"ref": "U2", "pad_number": "1"},
            route_report=report, board_snapshot=snap1, drc_report=drc1, board_state=state1,
        )
        f_u3 = pe.explain_selected_pad(
            {"ref": "U3", "pad_number": "1"},
            route_report=report, board_snapshot=snap1, drc_report=drc1, board_state=state1,
        )
        self.assertEqual(f_u2["status"], "proved_blocker")
        self.assertEqual(f_u2["observed_blockers"][0]["net"], "CLK")
        self.assertEqual(f_u2["observed_blockers"][0]["location_mm"], {"x_mm": 17.0, "y_mm": 10.0})
        self.assertEqual(f_u3["status"], "no_blocker")
        self.assertEqual(f_u3["observed_blockers"], [])

        # Save portable finding for U3-1 (on B.Cu) and reopen on board2 (second KiCad copy!).
        shared_json = os.path.join(self.d, "u3_shared.json")
        saved = pe.save_shared_finding(f_u3, shared_json)
        self.assertTrue(pe.is_portable_finding(saved))

        live_b = MockLiveBoard(board2)
        res_b = pe.reopen_shared_finding(shared_json, live=live_b, board_path=board2,
                                         current_state=pe.capture_portable_board_state(board_path=board2))
        self.assertTrue(res_b["ok"], res_b)
        self.assertTrue(res_b["highlighted"])
        self.assertEqual(res_b["resolved_pad"]["label"], "U3-1")
        self.assertEqual(res_b["resolved_pad"]["copper_layers"], ["B.Cu"])
        self.assertEqual(res_b["resolved_pad"]["pad_coords_mm"], {"x_mm": 10.0, "y_mm": 24.0})
        self.assertEqual(res_b["viewport_target"]["layer"], "B.Cu")
        self.assertEqual(live_b.highlighted_calls[0]["label"], "U3-1")

        # Edit board2 with real pcbnew (add one track and save) -> MUST detect stale revision BEFORE highlighting!
        b2 = pcbnew.LoadBoard(board2)
        tr = pcbnew.PCB_TRACK(b2)
        tr.SetStart(pcbnew.VECTOR2I(10_000_000, 10_000_000))
        tr.SetEnd(pcbnew.VECTOR2I(10_000_000, 24_000_000))
        tr.SetWidth(250_000)
        tr.SetLayer(pcbnew.B_Cu)
        tr.SetNetCode(b2.FindNet("BUS").GetNetCode())
        b2.Add(tr)
        self.assertTrue(pcbnew.SaveBoard(board2, b2))

        live_b_stale = MockLiveBoard(board2)
        res_stale = pe.reopen_shared_finding(shared_json, live=live_b_stale, board_path=board2,
                                             current_state=pe.capture_portable_board_state(board_path=board2))
        self.assertFalse(res_stale["ok"])
        self.assertTrue(res_stale["stale"])
        self.assertFalse(res_stale["highlighted"])
        self.assertEqual(live_b_stale.highlighted_calls, [])

    def test_live_kicad_verifies_replayable_fact_fixture_including_visually_plausible_opens(self):
        board_path = os.path.join(self.d, "replay_live.kicad_pcb")
        with open(board_path, "w", encoding="utf-8") as f:
            f.write(bfv.build_replayable_fixture_board_text())
        _write_pro(board_path, clearance_mm=0.2, min_track_width_mm=0.2)

        # Live KiCad connectivity confirms VIS_OPEN (no via) and GAP_OPEN (0.35 mm gap) are BOTH open!
        snap = cs.extract_kicad_board_snapshot(board_path, refill=True)
        self.assertEqual(snap["kicad_unconnected"], 2)
        self.assertEqual(len(snap["pad_groups_by_net"]["VIS_OPEN"]), 2)
        self.assertEqual(len(snap["pad_groups_by_net"]["GAP_OPEN"]), 2)
        self.assertEqual(len(snap["pad_groups_by_net"]["CLK"]), 1)
        self.assertEqual(len(snap["pad_groups_by_net"]["+3V3"]), 1)

        facts, questions, rq = bfv.build_replayable_benchmark_fixtures(board_path=board_path, use_kicad_live=True)
        self.assertEqual(facts["connectivity_source"], "kicad_live_pcbnew")
        rep = bfv.evaluate_suite(questions, facts, routing_quality=rq)
        self.assertEqual(rep["scores"]["identity"]["accuracy_percent"], 100.0)
        self.assertEqual(rep["scores"]["factual"]["accuracy_percent"], 100.0)
        self.assertEqual(rep["scores"]["identity"]["false_accepts"], 0)
        self.assertEqual(rep["scores"]["factual"]["false_accepts"], 0)


# ---------------------------------------------------------------------------
# 6. Real kicad-python (kipy) protobuf selected_pads_from_live (runs in CI)
# ---------------------------------------------------------------------------

@unittest.skipUnless(HAVE_KIPY or REQUIRE_LIVE, "kicad-python is not installed")
class LiveKipySelectedPadTest(unittest.TestCase):
    def test_selected_pads_from_real_kipy_protobufs(self):
        from google.protobuf.any_pb2 import Any
        from kipy.proto.board import board_types_pb2 as bt
        from kipy.proto.common.commands import editor_commands_pb2 as ec
        from kipy.proto.common.types import DocumentSpecifier
        import hr_kicad

        def pack(msg):
            a = Any()
            a.Pack(msg)
            return a

        fp = bt.FootprintInstance()
        fp.id.value = "f1"
        fp.reference_field.text.text.text = "U7"
        pad_pb = bt.Pad()
        pad_pb.id.value = "u-pad-7"
        pad_pb.number = "3"
        pad_pb.net.name = "BUS"
        pad_pb.position.x_nm = 12_000_000
        pad_pb.position.y_nm = 8_000_000
        pad_pb.pad_stack.layers.append(bt.BL_F_Cu)
        c = pad_pb.pad_stack.copper_layers.add()
        c.layer = bt.BL_F_Cu
        c.shape = bt.PSS_RECTANGLE
        c.size.x_nm = c.size.y_nm = 1_000_000
        fp.definition.items.append(pack(pad_pb))

        class Client:
            def send(self, command, response):
                r = response()
                if isinstance(command, ec.GetItems):
                    r.items.append(pack(fp))
                elif isinstance(command, ec.GetSelection):
                    r.items.append(pack(pad_pb))
                return r

        class Board:
            name = "kipy_pad.kicad_pcb"
            client = Client()
            document = DocumentSpecifier()
            def get_project(self): return types.SimpleNamespace(path="")
            def get_enabled_layers(self): return [bt.BL_F_Cu, bt.BL_B_Cu]
            def get_layer_name(self, layer): return {bt.BL_F_Cu: "F.Cu", bt.BL_B_Cu: "B.Cu"}[layer]

        live = hr_kicad.LiveBoard(types.SimpleNamespace(get_board=lambda: Board()))
        selected = pe.selected_pads_from_live(live)
        self.assertEqual(len(selected), 1)
        self.assertEqual(selected[0]["pad_uuid"], "u-pad-7")
        self.assertEqual(selected[0]["label"], "U7-3")
        self.assertEqual(selected[0]["net"], "BUS")
        self.assertEqual(selected[0]["copper_layers"], ["F.Cu"])
        self.assertEqual(selected[0]["pad_coords_mm"], {"x_mm": 12.0, "y_mm": 8.0})


if __name__ == "__main__":
    unittest.main()
