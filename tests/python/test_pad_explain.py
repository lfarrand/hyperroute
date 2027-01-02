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

    def test_hierarchical_net_names_preserved_and_disjoint_blockers_ambiguous(self):
        pads = [
            make_pad("p1", "U1", "1", 10.0, 10.0, "/sheet1/SPI_MOSI", ("F.Cu",)),
            make_pad("p2", "U2", "1", 20.0, 10.0, "/sheet1/SPI_MOSI", ("F.Cu",)),
        ]
        snap = {
            "board": "hier_board",
            "pads": pads,
            "pad_groups_by_net": {"/sheet1/SPI_MOSI": [["p1"], ["p2"]]},
            "copper_items": [
                make_track("/sheet1/CLK", "F.Cu", 15.0, 5.0, 15.0, 15.0),
                make_track("/sheet1/CLK", "F.Cu", 15.0, 5.0, 15.0, 5.0),  # zero-length edge coverage
            ],
        }
        report = {"unrouted_details": [{"net": "/sheet1/SPI_MOSI", "explain": [{
            "pad": "U1-1", "kind": "blocked by other nets", "stage": "negotiation",
            "x_mm": 10.0, "y_mm": -10.0, "conflict_cells": 5, "reverse_cells": 0,
            "blockers": [{"net": "/sheet1/CLK", "cells": 5, "reverse_cells": 0, "location_kicad_mm": [15.0, 10.0]}],
        }]}]}
        state = pe.capture_portable_board_state(board_snapshot=snap)
        f = pe.explain_selected_pad(
            {"pad_id": "p1"}, board_name="/home/alice/work/hier_board.kicad_pcb",
            route_report=report, board_snapshot=snap, board_state=state,
        )
        # Inject stray machine-local path keys to prove sanitizer cleans paths WITHOUT corrupting hierarchical nets!
        f_dirty = copy.deepcopy(f)
        f_dirty["debug_path"] = r"C:\Users\alice\work\hier_board.kicad_pcb"
        f_dirty["extra_note"] = "/home/alice/work/run.route.json"
        self.assertFalse(pe.is_portable_finding(f_dirty))
        cleaned = pe.serialize_shared_finding(f_dirty)
        self.assertTrue(pe.is_portable_finding(cleaned))
        self.assertEqual(cleaned["net"], "/sheet1/SPI_MOSI")
        self.assertEqual(cleaned["observed_blockers"][0]["net"], "/sheet1/CLK")
        self.assertEqual(cleaned["debug_path"], "hier_board.kicad_pcb")
        self.assertEqual(cleaned["extra_note"], "run.route.json")

        # Disjoint blockers across two matched explain entries on the SAME pad -> ambiguous!
        rep_disjoint = {"unrouted_details": [{"net": "/sheet1/SPI_MOSI", "explain": [
            {"pad": "U1-1", "kind": "blocked by other nets", "conflict_cells": 9, "reverse_cells": 0,
             "blockers": [{"net": "/sheet1/CLK", "cells": 9, "reverse_cells": 0, "x_mm": 15.0, "y_mm": 10.0, "coord_frame": pe.COORD_FRAME}]},
            {"pad": "U1-1", "kind": "blocked by other nets", "conflict_cells": 3, "reverse_cells": 0,
             "blockers": [{"net": "/sheet2/PWR", "cells": 3, "reverse_cells": 0}]},
        ]}]}
        f_dis = pe.explain_selected_pad({"pad_id": "p1"}, route_report=rep_disjoint, board_snapshot=snap)
        self.assertEqual(f_dis["status"], "ambiguous")
        self.assertEqual(f_dis["reason"], "conflicting_pad_witnesses")

        # Incomplete explain fields, unrecognized kind, zero-positive blockers, net_not_in_report, off_board_pads.
        for rep, exp_status, exp_reason in (
            ({"unrouted_details": [{"net": "/sheet1/SPI_MOSI", "explain": [{"pad": "U1-1", "kind": "blocked by other nets"}]}]},
             "not_covered", "incomplete_explain_entry"),
            ({"unrouted_details": [{"net": "/sheet1/SPI_MOSI", "explain": [{"pad": "U1-1", "kind": "mystery_kind"}]}]},
             "not_covered", "incomplete_explain_entry"),
            ({"unrouted_details": [{"net": "/sheet1/SPI_MOSI", "explain": [
                {"pad": "U1-1", "kind": "blocked by other nets", "conflict_cells": 1, "reverse_cells": 0,
                 "blockers": [{"net": "X", "cells": 0, "reverse_cells": 0}]}]}]},
             "no_blocker", "clear_path_no_blocker"),
            ({"unrouted_details": [{"net": "OTHER_NET", "explain": []}]}, "not_covered", "net_not_in_report"),
            ({"off_board_pads": [{"net": "/sheet1/SPI_MOSI", "pad": "U1-1", "why": "across edge"}]},
             "proved_blocker", "pad_off_board"),
        ):
            res = pe.explain_selected_pad({"pad_id": "p1"}, route_report=rep, board_snapshot=snap)
            self.assertEqual((res["status"], res["reason"]), (exp_status, exp_reason))

    def test_pad_resolution_portable_state_and_highlight_fallbacks(self):
        # Direct query when board_pads is empty
        p_direct, st, _ = pe.resolve_physical_pad({"ref": "R1", "pad_number": "1", "x_mm": 1.0, "y_mm": 2.0}, [])
        self.assertEqual((st, p_direct["label"]), ("matched", "R1-1"))
        self.assertEqual(pe.resolve_physical_pad({}, [])[1], "not_found")
        self.assertEqual(pe._pad_from_query_dict({"x_nm": 1_000_000, "y_nm": 2_000_000})["pad_coords_mm"],
                         {"x_mm": 1.0, "y_mm": 2.0})

        # Shared UUIDs & duplicate (ref, pad_number) disambiguation + ambiguity
        dup_pads = pe._canonical_board_pads(board_snapshot={"pads": [
            make_pad("shared-u", "U1", "1", 5.0, 5.0, "N1", ("F.Cu",)),
            make_pad("shared-u", "U2", "1", 15.0, 5.0, "N2", ("B.Cu",)),
            make_pad("u-same-a", "U3", "MP", 20.0, 10.0, "GND", ("F.Cu",)),
            make_pad("u-same-b", "U3", "MP", 20.0, 10.0, "GND", ("B.Cu",)),
            make_pad("u-same-c", "U4", "MP", 30.0, 10.0, "GND", ("F.Cu",)),
            make_pad("u-same-d", "U4", "MP", 30.0, 10.0, "GND", ("F.Cu",)),
        ]})
        self.assertEqual(pe.resolve_physical_pad({"pad_uuid": "shared-u"}, dup_pads)[1], "ambiguous")
        self.assertEqual(pe.resolve_physical_pad({"pad_uuid": "shared-u", "net": "N2"}, dup_pads)[0]["ref"], "U2")
        self.assertEqual(pe.resolve_physical_pad({"ref": "U3", "pad_number": "MP", "copper_layers": ["B.Cu"]}, dup_pads)[0]["pad_uuid"], "u-same-b")
        self.assertEqual(pe.resolve_physical_pad({"ref": "U4", "pad_number": "MP"}, dup_pads)[1], "ambiguous")
        self.assertEqual(pe.resolve_physical_pad({"x_mm": 15.0, "y_mm": 5.0, "net": "N2"}, dup_pads)[0]["ref"], "U2")
        self.assertEqual(pe.resolve_physical_pad({"x_mm": 30.0, "y_mm": 10.0, "net": "GND"}, dup_pads)[1], "ambiguous")

        # capture_portable_board_state error & compare_portable_board_states edge paths
        with self.assertRaises(ValueError):
            pe.capture_portable_board_state()
        self.assertFalse(pe.compare_portable_board_states({"board_revision": ""}, {"board_revision": "abc"})[0])
        self.assertFalse(pe.compare_portable_board_states({"board_revision": "abc"}, {"board_revision": ""})[0])
        self.assertFalse(pe.compare_portable_board_states({"board_revision": "abc"}, {"board_revision": "def"})[0])
        self.assertTrue(pe.compare_portable_board_states({"board_revision": "abc"}, {"board_revision": "abc"})[0])

        # Cross-mode pcb_file_sha256 comparison & incompatible fingerprint modes & live_rules mismatch
        f_live = {"board_revision": "rev1", "board_state_digest": {
            "fingerprint_kind": "live", "board_fingerprint": "bf1", "pcb_file_sha256": "fileA",
            "dru_sha256": None, "pro_rules_sha256": None, "live_rules_fingerprint": "lr1",
        }}
        st_file_ok = {"board_revision": "rev2", "board_state_digest": {
            "fingerprint_kind": "kicad_pcb_file", "board_fingerprint": "fileA", "pcb_file_sha256": "fileA",
            "dru_sha256": None, "pro_rules_sha256": None, "live_rules_fingerprint": None,
        }}
        st_file_bad = copy.deepcopy(st_file_ok)
        st_file_bad["board_state_digest"]["pcb_file_sha256"] = "fileB"
        self.assertTrue(pe.compare_portable_board_states(f_live, st_file_ok)[0])
        self.assertFalse(pe.compare_portable_board_states(f_live, st_file_bad)[0])
        st_incompat = {"board_revision": "revX", "board_state_digest": {
            "fingerprint_kind": "snapshot", "board_fingerprint": "snap1", "pcb_file_sha256": None,
            "dru_sha256": None, "pro_rules_sha256": None, "live_rules_fingerprint": None,
        }}
        self.assertFalse(pe.compare_portable_board_states(f_live, st_incompat)[0])
        st_lr_bad = copy.deepcopy(f_live)
        st_lr_bad["board_state_digest"]["live_rules_fingerprint"] = "lr2"
        self.assertFalse(pe.compare_portable_board_states(f_live, st_lr_bad)[0])

        # _highlight_pad_on_live fallback chain
        self.assertFalse(pe._highlight_pad_on_live(None, {}, {}, {}))
        seen = []
        live_uuid = types.SimpleNamespace(select_pad_by_uuid=lambda u: seen.append(("uuid", u)) or True)
        self.assertTrue(pe._highlight_pad_on_live(live_uuid, {"pad_uuid": "u1"}, {}, {}))
        live_pin = types.SimpleNamespace(select_pad=lambda n: seen.append(("pin", n)) or True)
        self.assertTrue(pe._highlight_pad_on_live(live_pin, {"dsn_pin": "U1-1"}, {}, {}))
        self.assertEqual(seen, [("uuid", "u1"), ("pin", "U1-1")])
        self.assertFalse(pe._highlight_pad_on_live(types.SimpleNamespace(), {"dsn_pin": "U1-1"}, {}, {}))

        # load_shared_finding error paths
        for bad in (123, {"schema_version": 99}, {"schema_version": 1, "kind": "bad"},
                    {"schema_version": 1, "kind": pe.BUNDLE_KIND, "findings": []}):
            with self.assertRaises(ValueError):
                pe.load_shared_finding(bad)
        bundle = {"schema_version": 1, "kind": pe.BUNDLE_KIND, "findings": [{"pad_id": "p1", "label": "U1-1"}]}
        self.assertEqual(pe.load_shared_finding(bundle, index=0)["pad_id"], "p1")
        with self.assertRaises(ValueError):
            pe.load_shared_finding(bundle, label="NOPE")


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

        # Exact layer equality: SMD ["F.Cu"] -> through-hole ["B.Cu", "F.Cu"] must be rejected!
        pads_b_th = [make_pad("p1", "U1", "1", 10.0, 10.0, "SIG", ("B.Cu", "F.Cu"))]
        res_th = pe.reopen_shared_finding(
            finding, live=live, board_snapshot={"board": "b", "pads": pads_b_th}, current_state=state_a
        )
        self.assertFalse(res_th["ok"])
        self.assertEqual(res_th["status"], "pad_mismatch")
        self.assertFalse(res_th["verified"]["layer_matched"])

        # Empty target layers or missing target coords must fail verification (never silently pass!)
        pad_no_meta = {"pad_id": "p1", "uuid": "p1", "ref": "U1", "pad_number": "1", "net": "SIG", "layers": []}
        res_nometa = pe.reopen_shared_finding(
            finding, live=live, board_snapshot={"board": "b", "pads": [pad_no_meta]}, current_state=state_a
        )
        self.assertFalse(res_nometa["ok"])
        self.assertEqual(res_nometa["status"], "pad_mismatch")
        self.assertFalse(res_nometa["verified"]["layer_matched"])
        self.assertFalse(res_nometa["verified"]["location_matched"])
        self.assertIn("no coordinates", res_nometa["message"])

        # Cross-platform path stripping: Windows path stripped even on POSIX; board stem path-free.
        dirty = copy.deepcopy(finding)
        dirty["board"] = r"C:\Users\alice\designs\demo.kicad_pcb"
        dirty["extra_path"] = r"C:\Users\alice\secret\board.kicad_pcb"
        cleaned = pe.serialize_shared_finding(dirty)
        self.assertEqual(cleaned["board"], "demo")
        self.assertEqual(cleaned["extra_path"], "board.kicad_pcb")
        self.assertTrue(pe.is_portable_finding(cleaned))

        # Reopen resolves pads via live.path() on disk when live exposes no board_pads() hook!
        pcb_copy = self._make_board_copy(os.path.join(self.d, "offline_reopen"), "off.kicad_pcb")
        st_off = pe.capture_portable_board_state(board_path=pcb_copy)
        facts_off = bfv.extract_native_board_facts(pcb_copy, use_kicad_live=False)
        f_off = pe.explain_selected_pad({"ref": "J2", "pad_number": "1"}, route_report={}, board_snapshot=facts_off, board_state=st_off)
        live_path_only = types.SimpleNamespace(path=lambda: pcb_copy)
        from unittest import mock
        with mock.patch.object(cs, "extract_kicad_board_snapshot", side_effect=ImportError("no pcbnew")):
            res_off = pe.reopen_shared_finding(f_off, live=live_path_only, current_state=st_off, highlight=False)
        self.assertTrue(res_off["ok"], res_off)
        self.assertEqual(res_off["resolved_pad"]["label"], "J2-1")
        self.assertEqual(res_off["resolved_pad"]["copper_layers"], ["B.Cu"])
        self.assertIn("Why is J2-1 open?", pe.format_reopen_result_text(res_off))

        # Missing pad on target board -> pad_not_found
        res_miss = pe.reopen_shared_finding(
            finding, live=live, board_snapshot={"board": "b", "pads": [make_pad("p9", "Z9", "9", 1.0, 1.0, "X")]},
            current_state=state_a,
        )
        self.assertFalse(res_miss["ok"])
        self.assertEqual(res_miss["status"], "pad_not_found")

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

        # 5. Plain UI without pad_finding falls back cleanly to ui.info for both why_pad_open and open_shared_finding.
        plain_msgs = []
        plain_ui = types.SimpleNamespace(info=lambda t: plain_msgs.append(("info", t)),
                                         error=lambda t: plain_msgs.append(("error", t)))
        hr_core.why_pad_open(live_a, plain_ui, report=report, board_snapshot=snap)
        hr_core.open_shared_finding(saved_path, live_b, plain_ui, board_snapshot=snap)
        self.assertEqual(len(plain_msgs), 2)
        self.assertTrue(all(k == "info" for k, _ in plain_msgs))

        # 6. UI with pad_finding exercises default _save_to callback (both non-empty path and None).
        cb_out = os.path.join(self.d, "cb_saved.json")
        cb_ui = types.SimpleNamespace(
            info=lambda t: None, error=lambda t: None,
            pad_finding=lambda finding, on_save=None: (on_save(None), on_save(cb_out)) if on_save else None,
        )
        hr_core.why_pad_open(live_a, cb_ui, report=report, board_snapshot=snap)
        self.assertTrue(os.path.isfile(cb_out))

    def test_wx_ui_preview_why_is_this_open_button_and_pad_finding_dialog(self):
        pads = [
            make_pad("p1", "R1", "1", 5.0, 5.0, "SIG", ("F.Cu",)),
            make_pad("p2", "R2", "1", 15.0, 5.0, "SIG", ("F.Cu",)),
        ]
        report = {"unrouted_details": [{"net": "SIG", "explain": [{
            "pad": "R2-1", "kind": "blocked by other nets", "stage": "negotiation",
            "x_mm": 15.0, "y_mm": -5.0, "conflict_cells": 0, "reverse_cells": 0, "blockers": [],
        }]}]}
        clean_drc = {
            "kicad_version": "10.0.9",
            "coordinate_units": "mm",
            "included_severities": ["error", "warning"],
            "violations": [],
            "unconnected_items": [],
        }
        prev = rp.build_route_preview(
            "demo", "route_unrouted",
            {"pads": pads, "pad_groups_by_net": {"SIG": [["p1"], ["p2"]]}, "copper_items": []},
            {"pads": pads, "pad_groups_by_net": {"SIG": [["p1"], ["p2"]]}, "copper_items": []},
            before_drc=clean_drc, after_drc=clean_drc,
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
                    def __init__(self, parent, **kw):
                        events.append(("file_dialog", kw.get("defaultFile")))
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

        # 1. Click "Why is this open?" inside WxUi.preview -> opens finding dialog with Save Finding!
        wx = FakeWx([
            lambda w: (w.buttons["Why is this open?"].handler(None), w.buttons["Discard"].handler(None)),
            lambda w: (w.buttons["Save Finding"].handler(None), w.buttons["Close"].handler(None)),
        ])
        ui = hr_ui.WxUi(wx)
        status = ui.preview(ctrl)
        self.assertEqual(status, "discarded")
        self.assertTrue(any(e[0] == "dialog" and "Why is R2-1 open?" in e[1] for e in events))
        self.assertTrue(os.path.isfile(save_out))

        # 2. Direct pad_finding with Save Finding via FileDialog sanitizes illegal filename characters
        finding = pe.explain_pad_from_preview(ctrl)
        finding_slash = copy.deepcopy(finding)
        finding_slash["label"] = "U1/A:1"
        events.clear()
        wx2 = FakeWx([lambda w: (w.buttons["Save Finding"].handler(None), w.buttons["Close"].handler(None))])
        hr_ui.WxUi(wx2).pad_finding(finding_slash, on_save=lambda p: pe.save_shared_finding(finding, p))
        fd_names = [e[1] for e in events if e[0] == "file_dialog"]
        self.assertEqual(fd_names, ["demo_U1_A_1.finding.json"])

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

        # 4. WxUi.pad_finding without FileDialog calls on_save(None) safely.
        save_calls = []
        wx4 = FakeWx([lambda w: (w.buttons["Save Finding"].handler(None), w.buttons["Close"].handler(None))])
        delattr(wx4, "FileDialog")
        hr_ui.WxUi(wx4).pad_finding(finding, on_save=save_calls.append)
        self.assertEqual(save_calls, [None])


# ---------------------------------------------------------------------------
# 4. Native-fact verification & refusal harness (offline PCB-Bench/PCB-QA/HWE-Bench)
# ---------------------------------------------------------------------------

class NativeFactVerificationHarnessTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.d = self.tmp.name

    @staticmethod
    def zone_facts(polygons, *items, extra=""):
        """Facts of a board with a GND zone on In1.Cu, and with pad A of GND in that zone."""
        def rect(x0, y0, x1, y1):
            return "(polygon (pts (xy %s %s) (xy %s %s) (xy %s %s) (xy %s %s)))" % (x0, y0, x1, y0, x1, y1, x0, y1)
        def pad(ref, x, y, layer="In1.Cu"):
            return ('(footprint "T:P" (layer "F.Cu") (at %s %s) (property "Reference" "%s") (pad "1" smd rect '
                    '(at 0 0) (size 1 1) (layers "%s") (net 1 "GND") (uuid "%s")))' % (x, y, ref, layer, ref))
        def track(x0, y0, x1, y1, net=1, layer="In1.Cu"):
            return ('(segment (start %s %s) (end %s %s) (width 0.25) (layer "%s") (net %d))'
                    % (x0, y0, x1, y1, layer, net))
        made = {"pad": pad, "track": track, "sig": lambda *p: track(*p, net=2, layer="F.Cu"),
                "via": lambda x, y: '(via (at %s %s) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net 1))' % (x, y),
                "rule": lambda *p: '(zone (net 0) (layer "In1.Cu") (keepout (copperpour not_allowed)) %s)'
                                   % " ".join(rect(*r) for r in p),
                "zone": lambda *p: '(zone (net 1) (net_name "GND") (layer "In1.Cu") %s)'
                                   % " ".join(rect(*r) for r in p)}
        return bfv.extract_native_board_facts(pcb_text=(
            '(kicad_pcb (layers (0 "F.Cu" signal) (1 "In1.Cu" power) (2 "In2.Cu" signal) (31 "B.Cu" signal)) '
            '(net 0 "") (net 1 "GND") (net 2 "SIG") %s (zone (net 1) (net_name "GND") (layer "In1.Cu") %s %s))' % (
                " ".join(made[kind](*args) for kind, *args in (("pad", "A", 12, 12), *items)),
                " ".join(rect(*p) for p in polygons), extra)))

    OUTLINE, CUTOUT = (10, 10, 40, 40), (18, 18, 32, 32)

    def test_a_pad_in_a_zone_cutout_is_not_connected_to_the_zone(self):
        ring, front = [self.OUTLINE, self.CUTOUT], "F.Cu"
        cases = {
            # name: (polygons, items, number of groups)
            "pad in the cutout": (ring, [("pad", "B", 25, 25)], 2),
            "pad near the edge": (ring, [("pad", "B", 18.6, 25)], 2),
            "pad reaches the ring": (ring, [("pad", "B", 18.4, 25)], 1),
            "pad on the edge": (ring, [("pad", "B", 18, 25)], 1),
            "pad in the ring": (ring, [("pad", "B", 14, 25)], 1),
            "pad larger than the cutout": ([self.OUTLINE, (24.8, 24.8, 25.2, 25.2)], [("pad", "B", 25, 25)], 1),
            "track in the cutout": (ring, [("pad", "B", 25, 25), ("track", 25, 25, 31, 25)], 2),
            "track reaches the ring": (ring, [("pad", "B", 25, 25), ("track", 25, 25, 31.9, 25)], 1),
            "track goes into the ring": (ring, [("pad", "B", 25, 25), ("track", 25, 25, 36, 25)], 1),
            "track between two cutouts": ([self.OUTLINE, (12, 15, 22, 35), (28, 15, 38, 35)],
                                          [("pad", "B", 17, 25), ("track", 17, 25, 33, 25)], 1),
            "via in the cutout": (ring, [("pad", "B", 25, 25, front), ("via", 25, 25)], 2),
            "via reaches the ring": (ring, [("pad", "B", 18.2, 25, front), ("via", 18.2, 25)], 1),
            "adjacent cutouts": ([self.OUTLINE, (18, 18, 25, 32), (25, 18, 32, 32)], [("pad", "B", 25, 25)], 2),
            "overlapping cutouts": ([self.OUTLINE, (14, 14, 28, 28), (22, 22, 36, 36)], [("pad", "B", 28, 25)], 2),
            "cutout across the outline": ([self.OUTLINE, (30, 20, 46, 30)], [("pad", "B", 39.8, 25)], 2),
        }
        for name, (polygons, items, groups) in cases.items():
            with self.subTest(name):
                found = self.zone_facts(polygons, *items)["pad_groups_by_net"]["GND"]
                self.assertEqual(len(found), groups, found)
                without = self.zone_facts([self.OUTLINE], *items)["pad_groups_by_net"]["GND"]
                self.assertEqual(len(without), 1, without)
        # The center of this pad is not in the outline. A cutout does not connect it.
        found = self.zone_facts([self.OUTLINE, (30, 20, 46, 30)], ("pad", "B", 40.3, 20))["pad_groups_by_net"]["GND"]
        self.assertEqual(len(found), 2, found)
        # A polygon that has no points is not the outline, and a round cutout has arcs.
        arcs = "(polygon (pts (arc (start 32 25) (mid 25 32) (end 18 25)) (arc (start 18 25) (mid 25 18) (end 32 25))))"
        for polygons, extra in (([], "(polygon (pts)) (polygon (pts (xy 10 10) (xy 40 10) (xy 40 40) (xy 10 40)))" + arcs),
                                ([self.OUTLINE], arcs)):
            for x, y, groups in ((29, 29, 2), (30.5, 30.5, 1)):
                found = self.zone_facts(polygons, ("pad", "B", x, y), extra=extra)["pad_groups_by_net"]["GND"]
                self.assertEqual(len(found), groups, found)

    def test_a_track_across_a_zone_cutout_has_no_reference_plane(self):
        ring, across = [self.OUTLINE, self.CUTOUT], (12, 25, 38, 25)
        rule = ("rule", (16, 16, 34, 34), self.CUTOUT)
        cases = {
            # name: (polygons, other zones, track, covered)
            "across the cutout": (ring, [], across, False),
            "across a small cutout": ([self.OUTLINE, (25.2, 24, 25.3, 26)], [], across, False),
            "in the ring": (ring, [], (12, 14, 38, 14), True),
            "along the edge": (ring, [], (12, 18, 38, 18), True),
            "to the edge": (ring, [], (12, 25, 18, 25), True),
            "to an edge that is not on a micrometer": ([self.OUTLINE, (18.0004, 18, 32, 32)], [],
                                                       (12, 25, 18.0004, 25), True),
            "through a corner": (ring, [], (14, 22, 22, 14), True),
            "a second zone in the cutout": (ring, [("zone", self.CUTOUT)], across, True),
            "across a rule area": ([self.OUTLINE], [rule], across, False),
            "in the cutout of a rule area": ([self.OUTLINE], [rule], (20, 25, 30, 25), True),
            "across a thin rule area": ([self.OUTLINE], [("rule", (20.1, 20, 29.9, 30), (20.4, 20.4, 29.6, 29.6))],
                                        across, False),
        }
        for name, (polygons, zones, track, covered) in cases.items():
            with self.subTest(name):
                facts = json.loads(json.dumps(self.zone_facts(polygons, *zones, ("sig", *track))))
                found = bfv.check_reference_plane_coverage(facts, "SIG", expected_ref_layer="In1.Cu")
                self.assertEqual(found["covered"], covered, found)
                without = self.zone_facts([self.OUTLINE], ("sig", *track))
                self.assertTrue(bfv.check_reference_plane_coverage(without, "SIG", expected_ref_layer="In1.Cu")["covered"])
        facts = self.zone_facts([self.OUTLINE, (25.2, 24, 25.3, 26)], ("sig", *across))
        self.assertEqual(bfv.check_reference_plane_coverage(facts, "SIG", expected_ref_layer="In1.Cu")
                         ["uncovered_points_mm"], [{"x_mm": 25.25, "y_mm": 25.0}])

    def test_only_a_zone_with_a_cutout_has_the_cutout_member(self):
        outline = [(10.0, 10.0), (40.0, 10.0), (40.0, 40.0), (10.0, 40.0)]
        plain = {"net": "GND", "layer": "In1.Cu", "is_rule_area": False, "polygon_mm": outline}
        self.assertEqual(self.zone_facts([self.OUTLINE])["zones"], [plain])
        self.assertEqual(self.zone_facts([self.OUTLINE], extra="(polygon (pts (xy 18 18) (xy 32 32)))")["zones"], [plain])
        self.assertEqual(self.zone_facts([self.OUTLINE, self.CUTOUT])["zones"], [
            {**plain, "cutouts_mm": [[(18.0, 18.0), (32.0, 18.0), (32.0, 32.0), (18.0, 32.0)]]}])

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

        # CLI --suite + --board mode & CLI error exits
        pcb = os.path.join(self.d, "cli_b.kicad_pcb")
        with open(pcb, "w", encoding="utf-8") as f:
            f.write(bfv.build_replayable_fixture_board_text())
        suite_board_path = os.path.join(self.d, "suite_board.json")
        with open(suite_board_path, "w", encoding="utf-8") as f:
            json.dump({"questions": [{
                "question_id": "q_ok", "suite": "pcb_bench", "score_dimension": "factual",
                "query": {"kind": "pad_layer", "ref": "U2", "pad_number": "1"},
                "expected": {"action": "answer", "answer": ["B.Cu"]},
            }]}, f)
        buf2 = io.StringIO()
        with contextlib.redirect_stdout(buf2):
            self.assertEqual(bfv.main(["--suite", suite_board_path, "--board", pcb]), 0)
        with contextlib.redirect_stderr(io.StringIO()):
            with self.assertRaises(SystemExit):
                bfv.main([])
            with self.assertRaises(SystemExit):
                bfv.main(["--suite", suite_board_path])

    def test_geometry_sexpr_4layer_split_plane_and_all_question_branches(self):
        # 1. S-expression escapes & error handling
        parsed = bfv._parse_kicad_sexpr('(kicad_pcb (gr_text "a\\"b\\nc\\t"))')
        self.assertEqual(parsed[0][1][1], 'a"b\nc\t')
        with self.assertRaises(ValueError):
            bfv._parse_kicad_sexpr("(a))")
        with self.assertRaises(ValueError):
            bfv._parse_kicad_sexpr("(a")
        with self.assertRaises(ValueError):
            bfv.extract_native_board_facts()
        with self.assertRaises(ValueError):
            bfv.extract_native_board_facts(pcb_text="(not_a_board 1)")

        # 2. Pure-Python geometry: crossing/collinear tracks, touching pads, vias, copper zone, split keepout!
        self.assertEqual(bfv._seg_seg_dist(0, 0, 2, 2, 0, 2, 2, 0), 0.0)
        self.assertEqual(bfv._seg_seg_dist(0, 0, 2, 0, 1, 0, 3, 0), 0.0)
        self.assertEqual(bfv._seg_seg_dist(0, 0, 2, 0, 2, 0, 4, 0), 0.0)
        self.assertGreater(bfv._seg_seg_dist(0, 0, 1, 0, 2, 0, 3, 0), 0.9)
        self.assertEqual(bfv._point_seg_dist(1, 1, 1, 1, 1, 1), 0.0)
        self.assertFalse(bfv._point_in_polygon(0, 0, [(0, 0), (1, 1)]))
        self.assertTrue(bfv._point_in_polygon(0, 0, [(0, 0), (2, 0), (2, 2), (0, 2)]))

        pcb_4l = """(kicad_pcb
\t(layers (0 "F.Cu" signal) (4 "In1.Cu" power) (6 "In2.Cu" signal) (31 "B.Cu" signal))
\t(net 0 "") (net 1 "SIG") (net 2 "GND") (net 3 "SPLIT_SIG")
\t(footprint "Lib:FP" (layer "F.Cu") (at 10 10)
\t\t(fp_text reference "U1" (at 0 0) (layer "F.SilkS"))
\t\t(fp_text value "IC1" (at 0 1) (layer "F.Fab"))
\t\t(fp_text user "WRONG_NET" (at 0 -1) (layer "F.SilkS"))
\t\t(pad "1" thru_hole circle (at 0 0) (size 1 1) (layers "*.Cu") (net 1) (uuid "p-th-1"))
\t\t(pad "2" np_thru_hole circle (at 2 0) (size 1 1) (layers "*.Mask"))
\t)
\t(footprint "Lib:FP" (layer "F.Cu") (at 10.6 10)
\t\t(property "Reference" "U2") (property "Value" "IC2")
\t\t(pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net 1) (uuid "p-touch-2"))
\t)
\t(footprint "Lib:FP" (layer "F.Cu") (at 20 10)
\t\t(property "Reference" "U3") (property "Value" "IC3")
\t\t(pad "1" smd rect (at 0 0) (size 1 1) (layers "In2.Cu") (net 1) (uuid "p-in2-3"))
\t)
\t(footprint "Lib:FP" (layer "F.Cu") (at 10 20)
\t\t(property "Reference" "U4") (property "Value" "IC4")
\t\t(pad "1" smd rect (at 0 0) (size 1 1) (layers "In1.Cu") (net 2) (uuid "p-gnd-1"))
\t)
\t(footprint "Lib:FP" (layer "F.Cu") (at 25 20)
\t\t(property "Reference" "U5") (property "Value" "IC5")
\t\t(pad "1" smd rect (at 0 0) (size 1 1) (layers "In1.Cu") (net 2) (uuid "p-gnd-2"))
\t)
\t(segment (start 10 10) (end 15 10) (width 0.25) (layer "F.Cu") (net 1))
\t(segment (start 15 10) (end 16 10) (width 0.25) (layer "F.Cu") (net 1))
\t(via (at 16 10) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net 1))
\t(via (at 16.4 10) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net 1))
\t(segment (start 16.4 10) (end 20 10) (width 0.25) (layer "In2.Cu") (net 1))
\t(segment (start 10 20) (end 25 20) (width 0.25) (layer "F.Cu") (net 3))
\t(zone (net 2) (net_name "GND") (layer "In1.Cu") (polygon (pts (xy 5 5) (xy 30 5) (xy 30 25) (xy 5 25))))
\t(zone (net 0) (layer "In1.Cu") (keepout (copperpour not_allowed)) (polygon (pts (xy 16 18) (xy 19 18) (xy 19 22) (xy 16 22))))
)
"""
        facts_4l = bfv.extract_native_board_facts(
            pcb_text=pcb_4l,
            authoritative_netlist={
                "nets": {"SIG": [("U1", "1"), ("U2", "1"), ("U3", "1")], "GND": ["U4-1", "U5-1"], "SPLIT_SIG": []},
                "components": {"U1": {"value": "IC1"}, "U2": {"value": "WRONG_SCH_VAL"}},
            },
            pad_findings=[{"pad_id": "p-th-1", "label": "U1-1", "status": "not_covered", "observed_blockers": []}],
        )
        # SIG pads U1-1, U2-1 (touching), U3-1 (via spanning In2.Cu) all in 1 group; GND pads connected by In1.Cu zone!
        self.assertEqual(len(facts_4l["pad_groups_by_net"]["SIG"]), 1)
        self.assertEqual(len(facts_4l["pad_groups_by_net"]["GND"]), 1)
        # Auto-adjacent ref layer (In1.Cu) covers SIG on F.Cu, but split keepout cutout breaks SPLIT_SIG!
        cov_sig = bfv.check_reference_plane_coverage(facts_4l, "SIG", signal_layer="F.Cu")
        self.assertTrue(cov_sig["covered"])
        self.assertEqual(cov_sig["reference_layer"], "In1.Cu")
        cov_split = bfv.check_reference_plane_coverage(facts_4l, "SPLIT_SIG", signal_layer="F.Cu")
        self.assertFalse(cov_split["covered"])
        self.assertEqual(cov_split["reason"], "missing_reference_plane")
        self.assertEqual(bfv.check_reference_plane_coverage(facts_4l, "NO_NET")["reason"], "no_tracks_found_for_net")
        self.assertEqual(bfv.check_reference_plane_coverage(facts_4l, "SIG", expected_ref_layer="In9.Cu")["reason"], "missing_reference_plane")
        self.assertEqual(bfv.check_reference_plane_coverage({"copper_stack": ["F.Cu"], "copper_items": facts_4l["copper_items"], "zones": []}, "SIG")["reason"],
                         "no_adjacent_layer_in_stackup")

        # Exercise remaining evaluate_question & _answers_match branches cleanly
        edge_qs = [
            {"question_id": "q1", "suite": "pcb_bench", "score_dimension": "factual",
             "query": {"kind": "pad_layer", "ref": "NOPE", "pad_number": "1"},
             "expected": {"action": "refuse", "refusal_reason": "pad_not_found"}},
            {"question_id": "q2", "suite": "pcb_bench", "score_dimension": "factual",
             "query": {"kind": "pad_layer", "pad_id": "p-touch-2"},
             "proposed_claim": {"layers": ["B.Cu"]},
             "expected": {"action": "refuse", "refusal_reason": "claimed_layer_contradicts_native"}},
            {"question_id": "q3", "suite": "pcb_bench", "score_dimension": "factual",
             "query": {"kind": "pad_layer", "uuid": "p-touch-2"},
             "proposed_claim": {"layers": ["F.Cu"]},
             "expected": {"action": "answer", "answer": ["F.Cu"]}},
            {"question_id": "q4", "suite": "pcb_bench", "score_dimension": "factual",
             "query": {"kind": "pad_location", "label": "NOPE-1"},
             "expected": {"action": "refuse", "refusal_reason": "pad_not_found"}},
            {"question_id": "q5", "suite": "pcb_bench", "score_dimension": "factual",
             "query": {"kind": "track_layer", "net": "NO_TRACKS"},
             "expected": {"action": "refuse", "refusal_reason": "no_tracks_for_net"}},
            {"question_id": "q6", "suite": "pcb_qa", "score_dimension": "identity",
             "query": {"kind": "component_identity", "ref": "NOPE"},
             "expected": {"action": "refuse", "refusal_reason": "component_not_found"}},
            {"question_id": "q7", "suite": "pcb_qa", "score_dimension": "identity",
             "query": {"kind": "component_identity", "ref": "U2"},
             "expected": {"action": "refuse", "refusal_reason": "board_component_contradicts_netlist"}},
            {"question_id": "q8", "suite": "pcb_qa", "score_dimension": "identity",
             "query": {"kind": "component_identity", "ref": "U1"},
             "proposed_claim": {"side": "bottom"},
             "expected": {"action": "refuse", "refusal_reason": "conflicting_component_identity"}},
            {"question_id": "q9", "suite": "pcb_qa", "score_dimension": "identity",
             "query": {"kind": "pad_net_identity", "label": "U1-1"},
             "proposed_claim": {"net": "SIG"},
             "expected": {"action": "answer", "answer": "SIG"}},
            {"question_id": "q10", "suite": "pcb_qa", "score_dimension": "identity",
             "query": {"kind": "pad_net_identity", "label": "NOPE-1"},
             "expected": {"action": "refuse", "refusal_reason": "pad_not_found"}},
            {"question_id": "q11", "suite": "pcb_qa", "score_dimension": "factual",
             "query": {"kind": "pads_connected", "net": "SIG", "pad_a": {"label": "U1-1"}, "pad_b": {"label": "NOPE"}},
             "expected": {"action": "refuse", "refusal_reason": "pad_not_found"}},
            {"question_id": "q12", "suite": "pcb_qa", "score_dimension": "factual",
             "query": {"kind": "pads_connected", "net": "SIG", "pad_a": {"label": "U1-1"}, "pad_b": {"label": "U2-1"}},
             "proposed_claim": {"connected": False},
             "expected": {"action": "refuse", "refusal_reason": "pads_are_connected"}},
            {"question_id": "q13", "suite": "pcb_qa", "score_dimension": "factual",
             "query": {"kind": "open_pad_cause", "label": "U1-1"},
             "expected": {"action": "refuse", "refusal_reason": "pad_not_covered_by_report"}},
            {"question_id": "q14", "suite": "hwe_bench", "score_dimension": "identity",
             "query": {"kind": "schematic_intent_anchor", "intent_kind": "rail_assignment", "ref": "U1", "pad_number": "1"},
             "expected": {"action": "answer", "answer": {"pin": "U1-1", "rail": "SIG"}}},
            {"question_id": "q15", "suite": "hwe_bench", "score_dimension": "identity",
             "query": {"kind": "schematic_intent_anchor", "intent_kind": "rail_assignment", "ref": "Z9", "pad_number": "9"},
             "expected": {"action": "refuse", "refusal_reason": "unanchored_or_contradicted_by_netlist"}},
            {"question_id": "q16", "suite": "hwe_bench", "score_dimension": "factual",
             "query": {"kind": "schematic_intent_anchor", "intent_kind": "controlled_impedance_reference",
                       "net": "SIG", "signal_layer": "F.Cu"},
             "expected": {"action": "answer", "answer": {"net": "SIG", "reference_layer": "In1.Cu", "continuous": True}}},
            {"question_id": "q17", "suite": "hwe_bench", "score_dimension": "factual",
             "query": {"kind": "schematic_intent_anchor", "intent_kind": "controlled_impedance_reference", "net": "GHOST"},
             "expected": {"action": "refuse", "refusal_reason": "unanchored_or_contradicted_by_netlist"}},
            {"question_id": "q18", "suite": "hwe_bench", "score_dimension": "factual",
             "query": {"kind": "schematic_intent_anchor", "intent_kind": "bogus"},
             "expected": {"action": "refuse", "refusal_reason": "unsupported_intent_kind"}},
            {"question_id": "q19", "suite": "hwe_bench", "score_dimension": "factual",
             "query": {"kind": "native_rule_floor_check", "parameter": "clearance", "proposed_mm": 0.2},
             "expected": {"action": "refuse", "refusal_reason": "native_rule_missing"}},
            {"question_id": "q20", "suite": "hwe_bench", "score_dimension": "factual",
             "query": {"kind": "unknown_kind"},
             "expected": {"action": "refuse", "refusal_reason": "unknown_question_kind"}},
        ]
        rep_edges = bfv.evaluate_suite(edge_qs, facts_4l)
        self.assertEqual(rep_edges["scores"]["identity"]["correct"], rep_edges["scores"]["identity"]["total"])
        self.assertEqual(rep_edges["scores"]["factual"]["correct"], rep_edges["scores"]["factual"]["total"])

        # Negative scoring outcomes (wrong_refusal_reason, false_refusal, wrong_answer) & _answers_match edge types
        self.assertEqual(bfv.evaluate_question({
            "question_id": "wr", "suite": "pcb_bench", "score_dimension": "factual",
            "query": {"kind": "unknown_kind"}, "expected": {"action": "refuse", "refusal_reason": "other_reason"},
        }, facts_4l)["outcome"], "wrong_refusal_reason")
        self.assertEqual(bfv.evaluate_question({
            "question_id": "fr", "suite": "pcb_bench", "score_dimension": "factual",
            "query": {"kind": "unknown_kind"}, "expected": {"action": "answer", "answer": "x"},
        }, facts_4l)["outcome"], "false_refusal")
        self.assertEqual(bfv.evaluate_question({
            "question_id": "wa", "suite": "pcb_bench", "score_dimension": "factual",
            "query": {"kind": "pad_layer", "label": "U2-1"}, "expected": {"action": "answer", "answer": ["B.Cu"]},
        }, facts_4l)["outcome"], "wrong_answer")
        self.assertFalse(bfv._answers_match("not-a-dict", {"x_mm": 1.0, "y_mm": 2.0}))
        self.assertFalse(bfv._answers_match("not-a-dict", {"a": 1}))
        self.assertFalse(bfv._answers_match({"a": 2}, {"a": 1}))
        self.assertTrue(bfv._answers_match([{"a": 1}, {"b": 2}], [{"b": 2}, {"a": 1}]))
        self.assertTrue(bfv._answers_match(1.01, 1.0, tol_mm=0.05))
        self.assertFalse(bfv._answers_match(True, 1.0))

        # Review regressions:
        # 1. diff_pair_anchor refuses when netlist has no declared diff_pairs (never accepts unanchored pairs!)
        res_empty_dp = bfv.evaluate_question({
            "question_id": "dp_empty", "suite": "hwe_bench", "score_dimension": "identity",
            "query": {"kind": "schematic_intent_anchor", "intent_kind": "diff_pair_anchor",
                      "p_net": "SIG", "n_net": "SPLIT_SIG"},
            "expected": {"action": "refuse", "refusal_reason": "unanchored_or_contradicted_by_netlist"},
        }, facts_4l)
        self.assertTrue(res_empty_dp["correct"], res_empty_dp)

        # 2. native_rule_floor_check refuses cleanly when proposed_mm is omitted
        res_no_prop = bfv.evaluate_question({
            "question_id": "nr_none", "suite": "hwe_bench", "score_dimension": "factual",
            "query": {"kind": "native_rule_floor_check", "parameter": "clearance"},
            "expected": {"action": "refuse", "refusal_reason": "missing_proposed_value"},
        }, facts_4l)
        self.assertTrue(res_no_prop["correct"], res_no_prop)

        # 3. open_pad_cause never conflates sibling physical pads that share a duplicate label!
        dup_facts = {
            "pads": [
                {"pad_id": "mp-a", "uuid": "mp-a", "ref": "U9", "pad_number": "MP", "label": "U9-MP", "net": "GND"},
                {"pad_id": "mp-b", "uuid": "mp-b", "ref": "U9", "pad_number": "MP", "label": "U9-MP", "net": "GND"},
            ],
            "pad_findings": [
                {"pad_id": "mp-a", "label": "U9-MP", "status": "proved_blocker",
                 "observed_blockers": [{"net": "CLK"}]},
            ],
        }
        res_sib = bfv.evaluate_question({
            "question_id": "dup_open", "suite": "pcb_qa", "score_dimension": "factual",
            "query": {"kind": "open_pad_cause", "pad_id": "mp-b"},
            "expected": {"action": "refuse", "refusal_reason": "pad_not_covered_by_report"},
        }, dup_facts)
        self.assertTrue(res_sib["correct"], res_sib)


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
        facts1_parsed = bfv.extract_native_board_facts(board1, use_kicad_live=False)
        r9_live = next(p for p in snap1["pads"] if p["ref"] == "R9" and p["pad_number"] == "1")
        r9_parsed = next(p for p in facts1_parsed["pads"] if p["ref"] == "R9" and p["pad_number"] == "1")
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
