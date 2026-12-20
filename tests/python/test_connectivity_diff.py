# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Unit and golden tests for tools/connectivity_diff.py (Plan item 52 / Step E3).

Pure-Python suite (no KiCad required) covering:
- Equal-total corpus and single-net comparisons recovering both gains and losses by net,
  layer, and KiCad (x_mm, y_mm) location with native witness handles.
- Linking changed pad groups to earliest observed differing pass, selected path, and blocker,
  strictly distinguishing `proved_blocker`, `ambiguous`, and `unobserved`.
- Golden cases for missing and ambiguous evidence (missing report/trace/explain/pads,
  non-ok arm execution, no-blocker, time-limit skip, tied top blockers, conflicting witnesses,
  duplicate pad labels, overlapping conflict boxes without blocker proof).
- Per-layer copper congestion and via transition extraction from Specctra .ses and copper items.
- Strict separation of `design_intent` and `accepted_floors` from `measured` output.
- Selected-pad lookup (`explain_pad`) and end-to-end CLI behavior.
"""
import contextlib
import io
import json
import os
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "tools"))

import connectivity_diff as cd  # noqa: E402
import connectivity_score as cs  # noqa: E402

try:
    import pcbnew  # noqa: F401
    HAVE_PCBNEW = True
except ImportError:
    HAVE_PCBNEW = False

REQUIRE_LIVE = os.environ.get("KR_REQUIRE_LIVE") == "1"


def make_pad(uuid, ref, pad_number, x_nm, y_nm, net, layers=("F.Cu",), off_board=False):
    return {
        "uuid": uuid,
        "ref": ref,
        "pad_number": pad_number,
        "x_nm": x_nm,
        "y_nm": y_nm,
        "layers": list(layers),
        "net": net,
        "off_board": off_board,
    }


def score_arm(board, pads, pad_groups_by_net, *, drc_violations=(), execution_status="ok", copper=None, include_pads=True):
    routed_snap = None if execution_status != "ok" else {
        "pads": pads,
        "pad_groups_by_net": pad_groups_by_net,
        "copper": copper or {"tracks": 0, "vias": 0, "track_mm": 0.0},
    }
    return cs.score_board_snapshot(
        board,
        {"pads": pads},
        routed_snap,
        baseline_drc={"violations": []},
        routed_drc={"violations": list(drc_violations)} if routed_snap is not None else None,
        execution_status=execution_status,
        include_pads=include_pads,
    )


def make_ses(wires_by_net, vias_by_net=None, padstacks=None):
    """Build a minimal valid Specctra .ses text (resolution um 10; Y up in DSN/SES)."""
    padstacks = padstacks or {
        "Via[0-1]_600:300_um": ["F.Cu", "B.Cu"],
        "Via[0-2]_600:300_um": ["F.Cu", "In1.Cu", "B.Cu"],
    }
    vias_by_net = vias_by_net or {}
    lines = [
        '(session "board.ses"',
        '  (base_design "board.dsn")',
        "  (routes",
        "    (resolution um 10)",
        "    (library_out",
    ]
    for ps_name, layers in padstacks.items():
        lines.append(f'      (padstack "{ps_name}"')
        for layer in layers:
            lines.append(f'        (shape (circle "{layer}" 6000 0 0))')
        lines.append("        (attach off)")
        lines.append("      )")
    lines.append("    )")
    lines.append("    (network_out")
    all_nets = sorted(set(wires_by_net) | set(vias_by_net))
    for net in all_nets:
        lines.append(f'      (net "{net}"')
        for layer, width_um, pts_um in wires_by_net.get(net, ()):
            # Session coords are 10x um, Y up (negate KiCad Y).
            coords = " ".join(f"{round(x * 10)} {round(-y * 10)}" for x, y in pts_um)
            lines.append(f'        (wire (path "{layer}" {round(width_um * 10)} {coords}))')
        for ps_name, x_um, y_um in vias_by_net.get(net, ()):
            lines.append(f'        (via "{ps_name}" {round(x_um * 10)} {round(-y_um * 10)})')
        lines.append("      )")
    lines.extend(["    )", "  )", ")"])
    return "\n".join(lines) + "\n"


def make_dsn(net_names):
    nets = "\n".join(f'    (net "{n}" (pins U1-1 U2-1))' for n in net_names)
    return f'(pcb "board.dsn"\n  (resolution um 10)\n  (network\n{nets}\n  )\n)\n'


class EqualTotalCorpusDiffTest(unittest.TestCase):
    def test_equal_total_corpus_recovers_both_gains_and_losses(self):
        # Board A: SPI_CLK gained (+1 joined); VCC unchanged.
        pads_a = [
            make_pad("a-clk-1", "U1", "1", 10_000_000, 20_000_000, "SPI_CLK", ("F.Cu",)),
            make_pad("a-clk-2", "U2", "1", 14_000_000, 20_000_000, "SPI_CLK", ("F.Cu", "B.Cu")),
            make_pad("a-vcc-1", "U1", "2", 10_000_000, 25_000_000, "VCC", ("F.Cu",)),
            make_pad("a-vcc-2", "U2", "2", 14_000_000, 25_000_000, "VCC", ("F.Cu",)),
        ]
        # Board B: I2C_SDA lost (-1 split); GND unchanged.
        pads_b = [
            make_pad("b-sda-1", "U3", "4", 30_000_000, 40_000_000, "I2C_SDA", ("B.Cu",)),
            make_pad("b-sda-2", "U4", "4", 36_000_000, 42_000_000, "I2C_SDA", ("B.Cu",)),
            make_pad("b-gnd-1", "U3", "5", 30_000_000, 45_000_000, "GND", ("B.Cu",)),
            make_pad("b-gnd-2", "U4", "5", 36_000_000, 45_000_000, "GND", ("B.Cu",)),
        ]

        base_suite = cs.summarize_scores([
            score_arm("board_alpha", pads_a, {"SPI_CLK": [["a-clk-1"], ["a-clk-2"]], "VCC": [["a-vcc-1", "a-vcc-2"]]}),
            score_arm("board_beta", pads_b, {"I2C_SDA": [["b-sda-1", "b-sda-2"]], "GND": [["b-gnd-1", "b-gnd-2"]]}),
        ])
        cand_suite = cs.summarize_scores([
            score_arm("board_alpha", pads_a, {"SPI_CLK": [["a-clk-1", "a-clk-2"]], "VCC": [["a-vcc-1", "a-vcc-2"]]}),
            score_arm("board_beta", pads_b, {"I2C_SDA": [["b-sda-1"], ["b-sda-2"]], "GND": [["b-gnd-1", "b-gnd-2"]]}),
        ])

        diff = cd.compare_corpus(base_suite, cand_suite, baseline_label="main", candidate_label="trial")
        self.assertEqual(diff["schema_version"], 1)
        self.assertEqual(diff["comparison"]["mode"], "corpus")
        self.assertEqual(diff["comparison"]["boards_compared"], 2)

        tot = diff["measured"]["totals"]
        # Equal totals across corpus (3 -> 3 connections, 2 -> 2 complete nets)!
        self.assertEqual(tot["baseline_clean_independent_connections"], 3)
        self.assertEqual(tot["candidate_clean_independent_connections"], 3)
        self.assertEqual(tot["delta_clean_independent_connections"], 0)
        self.assertEqual(tot["delta_raw_independent_connections"], 0)
        self.assertEqual(tot["delta_clean_complete_nets"], 0)
        # Yet BOTH gains and losses are recovered!
        self.assertTrue(tot["equal_total_with_offsetting_changes"])
        self.assertEqual(tot["joined_group_events"], 1)
        self.assertEqual(tot["split_group_events"], 1)
        self.assertEqual(tot["total_joined_connections"], 1)
        self.assertEqual(tot["total_split_connections"], 1)

        by_board = {b["board"]: b for b in diff["measured"]["boards"]}
        gain = by_board["board_alpha"]["changed_groups"][0]
        self.assertEqual(gain["net"], "SPI_CLK")
        self.assertEqual(gain["change_kind"], "joined")
        self.assertEqual(gain["magnitude"], 1)
        self.assertEqual(gain["layers"], ["B.Cu", "F.Cu"])
        self.assertEqual(gain["location_mm"]["centroid_mm"], {"x_mm": 12.0, "y_mm": 20.0})
        self.assertEqual(gain["witnesses"]["pad_uuids"], ["a-clk-1", "a-clk-2"])

        loss = by_board["board_beta"]["changed_groups"][0]
        self.assertEqual(loss["net"], "I2C_SDA")
        self.assertEqual(loss["change_kind"], "split")
        self.assertEqual(loss["magnitude"], 1)
        self.assertEqual(loss["layers"], ["B.Cu"])
        self.assertEqual(loss["location_mm"]["centroid_mm"], {"x_mm": 33.0, "y_mm": 41.0})
        self.assertEqual(loss["location_mm"]["bbox_mm"], {"x_min_mm": 30.0, "y_min_mm": 40.0, "x_max_mm": 36.0, "y_max_mm": 42.0})
        self.assertEqual(loss["witnesses"]["pad_uuids"], ["b-sda-1", "b-sda-2"])
        md = cd.format_markdown(diff)
        self.assertIn("Offsetting changes detected", md)
        self.assertIn("SPI_CLK", md)
        self.assertIn("I2C_SDA", md)

    def test_equal_total_within_single_multipad_net(self):
        # 4-pad net: [p1, p2] splits while [p3, p4] joins -> net delta 0, both events captured!
        pads = [
            make_pad("p1", "U1", "1", 1_000_000, 1_000_000, "BUS", ("F.Cu",)),
            make_pad("p2", "U1", "2", 2_000_000, 1_000_000, "BUS", ("F.Cu",)),
            make_pad("p3", "U2", "1", 10_000_000, 5_000_000, "BUS", ("B.Cu",)),
            make_pad("p4", "U2", "2", 11_000_000, 5_000_000, "BUS", ("B.Cu",)),
        ]
        base = score_arm("mixed_net", pads, {"BUS": [["p1", "p2"], ["p3"], ["p4"]]})
        cand = score_arm("mixed_net", pads, {"BUS": [["p1"], ["p2"], ["p3", "p4"]]})
        diff = cd.compare_corpus(base, cand)
        tot = diff["measured"]["totals"]
        self.assertEqual(tot["delta_raw_independent_connections"], 0)
        self.assertTrue(tot["equal_total_with_offsetting_changes"])
        self.assertEqual(tot["nets_with_mixed_changes"], 1)
        kinds = {g["change_kind"]: g for g in diff["measured"]["boards"][0]["changed_groups"]}
        self.assertEqual(set(kinds), {"joined", "split"})
        self.assertEqual(kinds["joined"]["pad_ids"], ["p3", "p4"])
        self.assertEqual(kinds["split"]["pad_ids"], ["p1", "p2"])


class ProvedVsUnobservedAndTraceLinkingTest(unittest.TestCase):
    def test_proved_blocker_with_earliest_differing_pass_selected_path_and_witnesses(self):
        pads = [
            make_pad("u1-1", "U1", "1", 10_000_000, 8_000_000, "/I2C_SDA", ("F.Cu",)),
            make_pad("u2-1", "U2", "1", 15_000_000, 8_000_000, "/I2C_SDA", ("B.Cu",)),
            make_pad("u1-2", "U1", "2", 10_000_000, 12_000_000, "UNOBS_NET", ("F.Cu",)),
            make_pad("u2-2", "U2", "2", 15_000_000, 12_000_000, "UNOBS_NET", ("F.Cu",)),
            make_pad("b1", "U3", "1", 12_500_000, 6_000_000, "BUS_D0", ("F.Cu",)),
            make_pad("b2", "U4", "1", 12_500_000, 14_000_000, "BUS_D0", ("F.Cu",)),
        ]
        base = score_arm("demo1", pads, {
            "/I2C_SDA": [["u1-1", "u2-1"]],
            "UNOBS_NET": [["u1-2", "u2-2"]],
            "BUS_D0": [["b1", "b2"]],
        })
        cand = score_arm("demo1", pads, {
            "/I2C_SDA": [["u1-1"], ["u2-1"]],
            "UNOBS_NET": [["u1-2"], ["u2-2"]],
            "BUS_D0": [["b1", "b2"]],
        })

        dsn = make_dsn(["{slash}I2C_SDA", "UNOBS_NET", "BUS_D0"])

        # Both arms identical on passes 1 and 2, diverge on pass 3 for /I2C_SDA (net index 0).
        base_report = {
            "grid_um": 100.0,
            "grid_nx": 200,
            "grid_ny": 200,
            "expansions": 50000,
            "phases": [
                {
                    "phase": "negotiate 1",
                    "conflict_nets": 2,
                    "net_columns": ["order", "net", "batch", "x0", "y0", "x1", "y1", "expansions", "solo_expansions", "solo", "inside", "complete", "read", "route_old", "route_new"],
                    "nets": [[0, 0, 0, 90, 70, 160, 90, 1000, 0, 0, 1, 1, [90, 70, 160, 90], [0, 0, -1, -1], [100, 80, 150, 80]]],
                    "conflict_columns": ["net", "name", "vertices", "x0", "y0", "x1", "y1", "cells_hash"],
                    "conflicts": [[0, "{slash}I2C_SDA", 4, 120, 78, 128, 82, "111"]],
                },
                {
                    "phase": "negotiate 2",
                    "conflict_nets": 2,
                    "nets": [[0, 0, 0, 90, 70, 160, 90, 1200, 0, 0, 1, 1, [90, 70, 160, 90], [100, 80, 150, 80], [100, 75, 150, 80]]],
                    "conflicts": [[0, "{slash}I2C_SDA", 2, 122, 76, 126, 78, "222"]],
                },
                {
                    "phase": "negotiate 3",
                    "conflict_nets": 0,
                    "nets": [[0, 0, 0, 90, 70, 160, 90, 1400, 0, 0, 1, 1, [90, 70, 160, 90], [100, 75, 150, 80], [100, 72, 150, 80]]],
                    "conflicts": [],
                },
            ],
            "unrouted_details": [],
        }
        cand_report = {
            "grid_um": 100.0,
            "grid_nx": 200,
            "grid_ny": 200,
            "expansions": 62000,
            "phases": [
                base_report["phases"][0],
                base_report["phases"][1],
                {
                    "phase": "negotiate 3",
                    "conflict_nets": 2,
                    "nets": [[0, 0, 0, 90, 70, 160, 90, 3100, 400, 1, 0, 0, [90, 70, 160, 90], [100, 75, 150, 80], [100, 79, 124, 80]]],
                    "conflicts": [[0, "{slash}I2C_SDA", 6, 124, 79, 126, 81, "999"]],
                },
            ],
            "unrouted_details": [
                {
                    "net": "{slash}I2C_SDA",
                    "missing": 1,
                    "reasons": ["no room left by other nets' routing: U2-1"],
                    "explain": [{
                        "pad": "U2-1",
                        "kind": "blocked by other nets",
                        "stage": "no room left by other nets' routing",
                        "x_mm": 12.5,
                        "y_mm": -8.0,  # DSN Y up -> KiCad Y +8.0
                        "conflict_cells": 8,
                        "reverse_cells": 2,
                        "path_mm": 6.4,
                        "path_vias": 1,
                        "max_history": 3.5,
                        "blockers": [
                            {"net": "BUS_D0", "cells": 8, "reverse_cells": 2},
                            {"net": "VCC", "cells": 1, "reverse_cells": 0},
                        ],
                    }],
                },
                {
                    # UNOBS_NET has no explain list at all!
                    "net": "UNOBS_NET",
                    "missing": 1,
                    "reasons": ["no room left by other nets' routing: U2-2"],
                },
            ],
        }

        base_ses = make_ses(
            {
                "{slash}I2C_SDA": [("F.Cu", 250, [(10000, 8000), (12500, 8000)]), ("B.Cu", 250, [(12500, 8000), (15000, 8000)])],
                "BUS_D0": [("F.Cu", 250, [(12500, 6000), (12500, 14000)])],
            },
            vias_by_net={"{slash}I2C_SDA": [("Via[0-1]_600:300_um", 12500, 8000)]},
        )
        cand_ses = make_ses(
            {"BUS_D0": [("F.Cu", 250, [(12500, 6000), (12500, 14000)])]},
            vias_by_net={},
        )
        cand_drc = {
            "violations": [],
            "unconnected_items": [
                {
                    "type": "unconnected_items",
                    "items": [
                        {"uuid": "u1-1", "description": "Pad 1 [/I2C_SDA] of U1"},
                        {"uuid": "u2-1", "description": "Pad 1 [/I2C_SDA] of U2"},
                    ],
                }
            ],
        }

        diff = cd.compare_corpus(
            base,
            cand,
            board_artifacts={
                "demo1": {
                    "baseline_report": base_report,
                    "candidate_report": cand_report,
                    "baseline_ses": base_ses,
                    "candidate_ses": cand_ses,
                    "candidate_drc": cand_drc,
                    "dsn_text": dsn,
                    "witnesses_meta": {
                        "board_revision": "rev-42",
                        "baseline_board_path": "base/demo1.routed.kicad_pcb",
                        "candidate_board_path": "cand/demo1.routed.kicad_pcb",
                    },
                }
            },
        )

        groups = {g["net"]: g for g in diff["measured"]["boards"][0]["changed_groups"]}
        self.assertEqual(diff["measured"]["evidence_counts"], {"proved_blocker": 1, "ambiguous": 0, "unobserved": 1})

        # 1. /I2C_SDA -> proved_blocker with exact pass 3 divergence, selected path, blocker, and witnesses
        sda = groups["/I2C_SDA"]
        ev = sda["evidence"]
        self.assertEqual(ev["status"], "proved_blocker")
        self.assertEqual(ev["reason"], "trace_and_explain_proved")
        self.assertEqual(ev["open_arm"], "candidate")
        self.assertEqual(ev["earliest_differing_pass"]["phase"], "negotiate 3")
        self.assertEqual(ev["earliest_differing_pass"]["pass_number"], 3)
        self.assertIn("complete", ev["earliest_differing_pass"]["diff_fields"])
        self.assertEqual(ev["blockers"][0]["net"], "BUS_D0")
        self.assertEqual(ev["blockers"][0]["cells"], 8)
        self.assertEqual(ev["blockers"][0]["reverse_cells"], 2)
        self.assertEqual(ev["explain_witnesses"][0]["location_kicad_mm"], [12.5, 8.0])
        self.assertEqual(ev["explain_witnesses"][0]["location_dsn_mm"], [12.5, -8.0])
        self.assertEqual(ev["selected_path"]["baseline_copper"]["vias"], 1)
        self.assertEqual(ev["selected_path"]["explain_paths"][0]["path_mm"], 6.4)
        self.assertEqual(sda["witnesses"]["board_revision"], "rev-42")
        self.assertEqual(len(sda["witnesses"]["drc_unconnected_entries"]["candidate"]), 1)

        # 2. UNOBS_NET -> unobserved (no explain list, not in trace)
        unobs = groups["UNOBS_NET"]
        self.assertEqual(unobs["evidence"]["status"], "unobserved")
        self.assertEqual(unobs["evidence"]["reason"], "explain_not_present")
        self.assertEqual(unobs["evidence"]["blockers"], [])

    def test_joined_gain_links_baseline_static_no_terminal_and_missing_pin_causes(self):
        pads = [
            make_pad("s1", "U1", "1", 1_000_000, 1_000_000, "STAT_N", ("F.Cu",)),
            make_pad("s2", "U2", "1", 2_000_000, 1_000_000, "STAT_N", ("F.Cu",)),
            make_pad("t1", "U1", "2", 1_000_000, 3_000_000, "TERM_N", ("F.Cu",)),
            make_pad("t2", "U2", "2", 2_000_000, 3_000_000, "TERM_N", ("F.Cu",)),
            make_pad("m1", "U1", "3", 1_000_000, 5_000_000, "PIN_N", ("F.Cu",)),
            make_pad("m2", "U2", "3", 2_000_000, 5_000_000, "PIN_N", ("F.Cu",)),
        ]
        base = score_arm("gains", pads, {
            "STAT_N": [["s1"], ["s2"]],
            "TERM_N": [["t1"], ["t2"]],
            "PIN_N": [["m1"], ["m2"]],
        })
        cand = score_arm("gains", pads, {
            "STAT_N": [["s1", "s2"]],
            "TERM_N": [["t1", "t2"]],
            "PIN_N": [["m1", "m2"]],
        })
        base_report = {
            "phases": [],
            "pins_not_found": [{"net": "PIN_N", "pin": "U2-3"}],
            "unrouted_details": [
                {"net": "STAT_N", "missing": 1, "explain": [{"pad": "U2-1", "kind": "static", "stage": "boxed in", "x_mm": 2.0, "y_mm": -1.0}]},
                {"net": "TERM_N", "missing": 1, "explain": [{"pad": "U2-2", "kind": "no terminal", "stage": "no grid terminal", "x_mm": 2.0, "y_mm": -3.0}]},
            ],
        }
        cand_report = {"phases": [], "unrouted_details": []}
        diff = cd.compare_board_scores(base, cand, baseline_report=base_report, candidate_report=cand_report)
        groups = {g["net"]: g for g in diff["changed_groups"]}
        self.assertEqual(groups["STAT_N"]["evidence"]["status"], "proved_blocker")
        self.assertEqual(groups["STAT_N"]["evidence"]["reason"], "explain_static")
        self.assertEqual(groups["STAT_N"]["evidence"]["open_arm"], "baseline")
        self.assertEqual(groups["TERM_N"]["evidence"]["status"], "proved_blocker")
        self.assertEqual(groups["TERM_N"]["evidence"]["reason"], "explain_no_terminal")
        self.assertEqual(groups["PIN_N"]["evidence"]["status"], "proved_blocker")
        self.assertEqual(groups["PIN_N"]["evidence"]["reason"], "dsn_pin_not_found")

    def test_explicit_trace_and_post_negotiation_phases(self):
        pads = [
            make_pad("p1", "U1", "1", 0, 0, "SIG", ("F.Cu",)),
            make_pad("p2", "U2", "1", 5_000_000, 0, "SIG", ("F.Cu",)),
        ]
        base = score_arm("trace_board", pads, {"SIG": [["p1", "p2"]]})
        cand = score_arm("trace_board", pads, {"SIG": [["p1"], ["p2"]]})

        base_trace = {
            "passes": [
                {"pass": 1, "phase": "negotiate 1", "net": "SIG", "pad_ids": ["p2"], "complete": True, "selected_path": {"layers": ["F.Cu"], "vias": 0}},
                {"phase": "repair", "pass": 1, "net": "SIG", "pad_ids": ["p2"], "outcome": "kept", "selected_path": {"layers": ["F.Cu"], "vias": 0}},
            ]
        }
        cand_trace = {
            "passes": [
                {"pass": 1, "phase": "negotiate 1", "net": "SIG", "pad_ids": ["p2"], "complete": True, "selected_path": {"layers": ["F.Cu"], "vias": 0}},
                {
                    "phase": "repair",
                    "pass": 1,
                    "net": "SIG",
                    "pad_ids": ["p2"],
                    "outcome": "failed",
                    "selected_path": {"layers": ["F.Cu", "B.Cu"], "vias": 2},
                    "blockers": [{"net": "CLK", "cells": 5, "reverse_cells": 0, "layer": "F.Cu", "x_mm": 2.5, "y_mm": 0.0}],
                },
            ]
        }
        diff = cd.compare_board_scores(base, cand, baseline_trace=base_trace, candidate_trace=cand_trace)
        ev = diff["changed_groups"][0]["evidence"]
        self.assertEqual(ev["status"], "proved_blocker")
        self.assertEqual(ev["reason"], "trace_blocker_proved")
        self.assertEqual(ev["earliest_differing_pass"]["phase"], "repair")
        self.assertEqual(ev["blockers"][0]["net"], "CLK")
        self.assertEqual(ev["selected_path"]["candidate_pass"]["selected_path"]["vias"], 2)

        # Also test post-negotiation native report sections (endgame_attempts, cleanup_choices, via_attempts, budget).
        base_rep = {
            "phases": [
                {"phase": "endgame", "endgame_attempts": [{"net": 0, "kept": "seeded", "seeded": {"expansions": 50}}]},
                {"phase": "cleanup", "cleanup_choices": [{"net": 0, "outcome": "accepted", "expansions": 20, "old_box": [0, 0, 1, 1], "proposed_box": [0, 0, 1, 1], "search_window": [0, 0, 2, 2]}]},
                {"phase": "via pair removal", "via_attempts": [{"net": "SIG", "mode": "return_pair", "outcome": "accepted", "old_vias": 2, "new_vias": 0, "expansions": 10}]},
                {"phase": "repair", "budget": {"units": [{"net": "SIG", "pass": 0, "state": "admitted", "spent": 100}]}},
            ]
        }
        cand_rep = {
            "phases": [
                {"phase": "endgame", "endgame_attempts": [{"net": 0, "kept": "removed", "seeded": {"expansions": 90}}]},
                {"phase": "cleanup", "cleanup_choices": [{"net": 0, "outcome": "rolled_back", "expansions": 20}]},
                {"phase": "via pair removal", "via_attempts": [{"net": "SIG", "mode": "return_pair", "outcome": "no_path", "old_vias": 2, "new_vias": 2, "expansions": 15}]},
                {"phase": "repair", "budget": {"units": [{"net": "SIG", "pass": 0, "state": "denied", "spent": 0}]}},
            ]
        }
        diff2 = cd.compare_board_scores(base, cand, baseline_report=base_rep, candidate_report=cand_rep, dsn_text=make_dsn(["SIG"]))
        ev2 = diff2["changed_groups"][0]["evidence"]
        self.assertEqual(ev2["earliest_differing_pass"]["phase"], "endgame")
        self.assertEqual(ev2["status"], "unobserved")
        self.assertEqual(ev2["reason"], "differing_pass_without_blocker")


class MissingAndAmbiguousEvidenceGoldenTest(unittest.TestCase):
    def setUp(self):
        self.pads = [
            make_pad("p1", "U1", "1", 1_000_000, 1_000_000, "NET_A", ("F.Cu",)),
            make_pad("p2", "U2", "1", 5_000_000, 1_000_000, "NET_A", ("F.Cu",)),
        ]
        self.base = score_arm("golden", self.pads, {"NET_A": [["p1", "p2"]]})
        self.cand = score_arm("golden", self.pads, {"NET_A": [["p1"], ["p2"]]})

    def test_missing_evidence_cases_are_unobserved(self):
        # Case 1: no reports at all
        d1 = cd.compare_board_scores(self.base, self.cand)
        self.assertEqual(d1["changed_groups"][0]["evidence"]["status"], "unobserved")
        self.assertEqual(d1["changed_groups"][0]["evidence"]["reason"], "missing_route_report")
        self.assertIn("candidate_route_report", d1["changed_groups"][0]["evidence"]["missing_evidence"])

        # Case 2: candidate timed out -> arm_execution_not_ok even if report provided
        cand_to = score_arm("golden", self.pads, {}, execution_status="timed_out")
        rep_with_blocker = {
            "phases": [],
            "unrouted_details": [{
                "net": "NET_A",
                "missing": 1,
                "explain": [{"pad": "U2-1", "kind": "blocked by other nets", "conflict_cells": 5, "reverse_cells": 0, "blockers": [{"net": "B", "cells": 5, "reverse_cells": 0}]}],
            }],
        }
        d2 = cd.compare_board_scores(self.base, cand_to, baseline_report={"phases": []}, candidate_report=rep_with_blocker)
        self.assertEqual(d2["changed_groups"][0]["evidence"]["status"], "unobserved")
        self.assertEqual(d2["changed_groups"][0]["evidence"]["reason"], "arm_execution_not_ok")

        # Case 3: explain covers a DIFFERENT pad on the same net (affected_pads_not_covered)
        pads3 = self.pads + [make_pad("p3", "U3", "1", 9_000_000, 1_000_000, "NET_A", ("F.Cu",))]
        base3 = score_arm("golden", pads3, {"NET_A": [["p1", "p2"], ["p3"]]})
        cand3 = score_arm("golden", pads3, {"NET_A": [["p1"], ["p2"], ["p3"]]})
        rep_other_pad = {
            "phases": [],
            "unrouted_details": [{
                "net": "NET_A",
                "missing": 2,
                "explain": [{"pad": "U3-1", "kind": "blocked by other nets", "conflict_cells": 4, "reverse_cells": 0, "blockers": [{"net": "B", "cells": 4, "reverse_cells": 0}]}],
            }],
        }
        d3 = cd.compare_board_scores(base3, cand3, baseline_report={"phases": []}, candidate_report=rep_other_pad)
        self.assertEqual(d3["changed_groups"][0]["evidence"]["status"], "unobserved")
        self.assertEqual(d3["changed_groups"][0]["evidence"]["reason"], "affected_pads_not_covered")

        # Case 4: not checked (time limit)
        rep_limit = {
            "phases": [],
            "unrouted_details": [{"net": "NET_A", "missing": 1, "explain": [{"pad": "U2-1", "kind": "not checked (time limit)"}]}],
        }
        d4 = cd.compare_board_scores(self.base, self.cand, baseline_report={"phases": []}, candidate_report=rep_limit)
        self.assertEqual(d4["changed_groups"][0]["evidence"]["status"], "unobserved")
        self.assertEqual(d4["changed_groups"][0]["evidence"]["reason"], "not_checked_limit")

        # Case 5: no-blocker (0 conflict cells, 0 reverse cells, empty blockers -> missed legal path)
        rep_noblk = {
            "phases": [],
            "unrouted_details": [{
                "net": "NET_A",
                "missing": 1,
                "explain": [{"pad": "U2-1", "kind": "blocked by other nets", "conflict_cells": 0, "reverse_cells": 0, "blockers": []}],
            }],
        }
        d5 = cd.compare_board_scores(self.base, self.cand, baseline_report={"phases": []}, candidate_report=rep_noblk)
        self.assertEqual(d5["changed_groups"][0]["evidence"]["status"], "unobserved")
        self.assertEqual(d5["changed_groups"][0]["evidence"]["reason"], "no_blocker_observed")

        # Case 6: malformed / incomplete explain fields
        rep_incomp = {
            "phases": [],
            "unrouted_details": [{
                "net": "NET_A",
                "missing": 1,
                "explain": [{"pad": "U2-1", "kind": "blocked by other nets"}],
            }],
        }
        d6 = cd.compare_board_scores(self.base, self.cand, baseline_report={"phases": []}, candidate_report=rep_incomp)
        self.assertEqual(d6["changed_groups"][0]["evidence"]["status"], "unobserved")
        self.assertEqual(d6["changed_groups"][0]["evidence"]["reason"], "incomplete_explain_fields")

        # Case 7: missing pad metadata (`include_pads=False`) does not crash
        base_nopads = score_arm("golden", self.pads, {"NET_A": [["p1", "p2"]]}, include_pads=False)
        cand_nopads = score_arm("golden", self.pads, {"NET_A": [["p1"], ["p2"]]}, include_pads=False)
        d7 = cd.compare_board_scores(base_nopads, cand_nopads)
        self.assertTrue(d7["changed_groups"][0]["affected_pads"][0]["metadata_missing"])
        self.assertIn("pad_metadata", d7["changed_groups"][0]["evidence"]["missing_evidence"])
        self.assertIsNone(d7["changed_groups"][0]["location_mm"]["centroid_mm"])

    def test_ambiguous_evidence_golden_cases(self):
        # Case 1: Tied top blockers in explain -> ambiguous, lists BOTH candidates
        rep_tied = {
            "phases": [],
            "unrouted_details": [{
                "net": "NET_A",
                "missing": 1,
                "explain": [{
                    "pad": "U2-1",
                    "kind": "blocked by other nets",
                    "conflict_cells": 10,
                    "reverse_cells": 0,
                    "blockers": [
                        {"net": "BLK_X", "cells": 5, "reverse_cells": 0},
                        {"net": "BLK_Y", "cells": 5, "reverse_cells": 0},
                    ],
                }],
            }],
        }
        d1 = cd.compare_board_scores(self.base, self.cand, baseline_report={"phases": []}, candidate_report=rep_tied)
        ev1 = d1["changed_groups"][0]["evidence"]
        self.assertEqual(ev1["status"], "ambiguous")
        self.assertEqual(ev1["reason"], "tied_top_blockers")
        self.assertEqual(ev1["blockers"], [])
        self.assertEqual([c["net"] for c in ev1["candidate_blockers"]], ["BLK_X", "BLK_Y"])

        # Case 2: Conflicting witnesses across two affected pads of the same split group
        rep_conflict_pads = {
            "phases": [],
            "unrouted_details": [{
                "net": "NET_A",
                "missing": 1,
                "explain": [
                    {"pad": "U1-1", "kind": "blocked by other nets", "conflict_cells": 4, "reverse_cells": 0, "blockers": [{"net": "BLK_X", "cells": 4, "reverse_cells": 0}]},
                    {"pad": "U2-1", "kind": "blocked by other nets", "conflict_cells": 7, "reverse_cells": 0, "blockers": [{"net": "BLK_Y", "cells": 7, "reverse_cells": 0}]},
                ],
            }],
        }
        d2 = cd.compare_board_scores(self.base, self.cand, baseline_report={"phases": []}, candidate_report=rep_conflict_pads)
        ev2 = d2["changed_groups"][0]["evidence"]
        self.assertEqual(ev2["status"], "ambiguous")
        self.assertEqual(ev2["reason"], "conflicting_witnesses")
        self.assertEqual({c["net"] for c in ev2["candidate_blockers"]}, {"BLK_X", "BLK_Y"})

        # Case 3: Conflicting cause kinds (static vs copper blocker) across affected pads
        rep_conflict_kind = {
            "phases": [],
            "unrouted_details": [{
                "net": "NET_A",
                "missing": 1,
                "explain": [
                    {"pad": "U1-1", "kind": "static"},
                    {"pad": "U2-1", "kind": "blocked by other nets", "conflict_cells": 3, "reverse_cells": 0, "blockers": [{"net": "BLK_Y", "cells": 3, "reverse_cells": 0}]},
                ],
            }],
        }
        d3 = cd.compare_board_scores(self.base, self.cand, baseline_report={"phases": []}, candidate_report=rep_conflict_kind)
        self.assertEqual(d3["changed_groups"][0]["evidence"]["status"], "ambiguous")
        self.assertEqual(d3["changed_groups"][0]["evidence"]["reason"], "conflicting_witnesses")

        # Case 4: Pass-trace blocker disagrees with final explain blocker
        rep_explain_x = {
            "phases": [],
            "unrouted_details": [{
                "net": "NET_A",
                "missing": 1,
                "explain": [{"pad": "U2-1", "kind": "blocked by other nets", "conflict_cells": 6, "reverse_cells": 0, "blockers": [{"net": "BLK_X", "cells": 6, "reverse_cells": 0}]}],
            }],
        }
        b_tr = {"passes": [{"pass": 1, "net": "NET_A", "complete": True}]}
        c_tr = {"passes": [{"pass": 1, "net": "NET_A", "complete": False, "blockers": [{"net": "BLK_Z", "cells": 4}]}]}
        d4 = cd.compare_board_scores(
            self.base, self.cand,
            baseline_report={"phases": []}, candidate_report=rep_explain_x,
            baseline_trace=b_tr, candidate_trace=c_tr,
        )
        self.assertEqual(d4["changed_groups"][0]["evidence"]["status"], "ambiguous")
        self.assertEqual(d4["changed_groups"][0]["evidence"]["reason"], "conflicting_witnesses")

        # Case 5: Overlapping conflict boxes in --profile-nets without --explain-unrouted
        b_prof = {"phases": [{"phase": "negotiate 1", "conflicts": []}]}
        c_prof = {
            "phases": [{
                "phase": "negotiate 1",
                "conflicts": [
                    [0, "NET_A", 5, 10, 10, 20, 20, "101"],
                    [1, "PEER_1", 3, 15, 15, 25, 25, "102"],
                    [2, "PEER_2", 3, 18, 12, 22, 18, "103"],
                ],
            }]
        }
        d5 = cd.compare_board_scores(self.base, self.cand, baseline_report=b_prof, candidate_report=c_prof)
        ev5 = d5["changed_groups"][0]["evidence"]
        self.assertEqual(ev5["status"], "ambiguous")
        self.assertEqual(ev5["reason"], "overlapping_conflict_boxes_without_blocker_proof")
        self.assertEqual([c["net"] for c in ev5["candidate_blockers"]], ["PEER_1", "PEER_2"])

        # Case 5b: Only candidate arm has --profile-nets conflicts (baseline missing trace):
        # earliest_differing_pass stays None, yet overlapping conflict boxes still surface as ambiguous.
        d5b = cd.compare_board_scores(self.base, self.cand, baseline_report=None, candidate_report=c_prof)
        ev5b = d5b["changed_groups"][0]["evidence"]
        self.assertIsNone(ev5b["earliest_differing_pass"])
        self.assertEqual(ev5b["status"], "ambiguous")
        self.assertEqual(ev5b["reason"], "overlapping_conflict_boxes_without_blocker_proof")
        self.assertIn("baseline_per_pass_trace", ev5b["missing_evidence"])

        # Case 6: Duplicate (ref, pad_number) label ambiguity vs exact coordinate disambiguation
        dup_pads = [
            make_pad("u1-1a", "U1", "1", 1_000_000, 1_000_000, "GND", ("F.Cu",)),
            make_pad("u1-1b", "U1", "1", 10_000_000, 1_000_000, "GND", ("F.Cu",)),
            make_pad("u2-1", "U2", "1", 5_000_000, 1_000_000, "GND", ("F.Cu",)),
        ]
        b_dup = score_arm("dup", dup_pads, {"GND": [["u1-1a", "u2-1"], ["u1-1b"]]})
        c_dup = score_arm("dup", dup_pads, {"GND": [["u1-1a"], ["u2-1"], ["u1-1b"]]})
        rep_far_xy = {
            "phases": [],
            "unrouted_details": [{
                "net": "GND",
                "missing": 2,
                "explain": [{"pad": "U1-1", "kind": "blocked by other nets", "x_mm": 5.0, "y_mm": -1.0, "conflict_cells": 4, "reverse_cells": 0, "blockers": [{"net": "SIG", "cells": 4, "reverse_cells": 0}]}],
            }],
        }
        d6a = cd.compare_board_scores(b_dup, c_dup, baseline_report={"phases": []}, candidate_report=rep_far_xy)
        self.assertEqual(d6a["changed_groups"][0]["evidence"]["status"], "ambiguous")
        self.assertEqual(d6a["changed_groups"][0]["evidence"]["reason"], "ambiguous_pad_label")

        # Positive control: coordinate at (1.0, -1.0) DSN == (1.0, 1.0) KiCad uniquely identifies u1-1a!
        rep_exact_xy = {
            "phases": [],
            "unrouted_details": [{
                "net": "GND",
                "missing": 2,
                "explain": [{"pad": "U1-1", "kind": "blocked by other nets", "x_mm": 1.0, "y_mm": -1.0, "conflict_cells": 4, "reverse_cells": 0, "blockers": [{"net": "SIG", "cells": 4, "reverse_cells": 0}]}],
            }],
        }
        d6b = cd.compare_board_scores(b_dup, c_dup, baseline_report={"phases": []}, candidate_report=rep_exact_xy)
        self.assertEqual(d6b["changed_groups"][0]["evidence"]["status"], "proved_blocker")
        self.assertEqual(d6b["changed_groups"][0]["evidence"]["explain_witnesses"][0]["matched_pad_ids"], ["u1-1a"])

        # Case 7: Trace explicitly marked ambiguous
        c_tr_amb = {"passes": [{"pass": 1, "net": "NET_A", "complete": False, "ambiguous": True, "blockers": ["BLK_1", "BLK_2"]}]}
        d7 = cd.compare_board_scores(self.base, self.cand, baseline_trace=b_tr, candidate_trace=c_tr_amb)
        self.assertEqual(d7["changed_groups"][0]["evidence"]["status"], "ambiguous")
        self.assertEqual(d7["changed_groups"][0]["evidence"]["reason"], "trace_marked_ambiguous")


class LayerCongestionAndViaTransitionsTest(unittest.TestCase):
    def test_ses_per_layer_congestion_and_via_transitions_including_t_junction_and_3layer(self):
        pads = [
            make_pad("p1", "U1", "1", 0, 0, "N1", ("F.Cu",)),
            make_pad("p2", "U2", "1", 10_000_000, 0, "N1", ("B.Cu",)),
            make_pad("q1", "U1", "2", 0, 5_000_000, "N2", ("F.Cu",)),
            make_pad("q2", "U2", "2", 10_000_000, 5_000_000, "N2", ("F.Cu",)),
        ]
        base = score_arm("layers_b", pads, {"N1": [["p1"], ["p2"]], "N2": [["q1", "q2"]]})
        cand = score_arm("layers_b", pads, {"N1": [["p1", "p2"]], "N2": [["q1", "q2"]]})

        base_ses = make_ses(
            {"N2": [("F.Cu", 200, [(0, 5000), (10000, 5000)])]},
            vias_by_net={},
        )
        cand_ses = make_ses(
            {
                "N1": [
                    # Straight track on F.Cu passing THROUGH (5000, 0) as T-junction and ending at (8000, 0).
                    # B.Cu runs vertically from (5000, 0) to (5000, -5000), In1.Cu to (5000, 2000),
                    # so (5000, 0) is a 3-layer hub and (8000, 0) touches F.Cu only (1-layer fanout via).
                    ("F.Cu", 250, [(0, 0), (8000, 0)]),
                    ("B.Cu", 250, [(5000, 0), (5000, -5000)]),
                    ("In1.Cu", 250, [(5000, 0), (5000, 2000)]),
                ],
                "N2": [
                    ("F.Cu", 200, [(0, 5000), (5000, 5000)]),
                    ("B.Cu", 200, [(5000, 5000), (10000, 5000)]),
                ],
            },
            vias_by_net={
                "N1": [
                    ("Via[0-2]_600:300_um", 5000, 0),     # 3-layer hub (B.Cu <-> F.Cu <-> In1.Cu)
                    ("Via[0-1]_600:300_um", 8000, 0),     # 1-layer wire -> pad/plane (B.Cu..F.Cu)
                    ("Via[0-1]_600:300_um", 10000, 1000),  # standalone padstack via
                ],
                "N2": [
                    ("Via[0-1]_600:300_um", 5000, 5000),  # 2-layer transition (B.Cu <-> F.Cu)
                ],
            },
        )

        rep = {"grid_um": 100.0, "grid_nx": 200, "grid_ny": 100, "phases": []}  # 20mm x 10mm = 200 mm^2
        diff = cd.compare_corpus(
            base,
            cand,
            board_artifacts={"layers_b": {"baseline_ses": base_ses, "candidate_ses": cand_ses, "baseline_report": rep, "candidate_report": rep}},
        )
        b = diff["measured"]["boards"][0]
        lc = b["layer_congestion"]
        vt = b["via_transitions"]

        self.assertEqual(lc["source"], "ses")
        self.assertEqual(lc["board_area_mm2"], 200.0)
        self.assertEqual(lc["layers"]["F.Cu"]["baseline"]["length_mm"], 10.0)
        self.assertEqual(lc["layers"]["F.Cu"]["candidate"]["length_mm"], 13.0)
        self.assertEqual(lc["layers"]["F.Cu"]["delta"]["length_mm"], 3.0)
        self.assertIsNotNone(lc["layers"]["F.Cu"]["candidate"]["density"])
        # Regression: B.Cu was absent in baseline (0.0 density), so delta density is computed (not None)!
        self.assertEqual(lc["layers"]["B.Cu"]["baseline"]["density"], 0.0)
        self.assertGreater(lc["layers"]["B.Cu"]["candidate"]["density"], 0.0)
        self.assertEqual(lc["layers"]["B.Cu"]["delta"]["density"], lc["layers"]["B.Cu"]["candidate"]["density"])
        self.assertEqual(lc["layers"]["B.Cu"]["candidate"]["length_mm"], 10.0)
        self.assertEqual(lc["layers"]["In1.Cu"]["candidate"]["length_mm"], 2.0)
        # Focus (changed) nets contains N1 only:
        self.assertEqual(lc["changed_nets_layers"]["F.Cu"]["candidate"]["length_mm"], 8.0)
        self.assertEqual(lc["changed_nets_layers"]["In1.Cu"]["candidate"]["length_mm"], 2.0)

        # Every via counted exactly once!
        self.assertEqual(vt["baseline_total"], 0)
        self.assertEqual(vt["candidate_total"], 4)
        self.assertEqual(vt["delta_total"], 4)
        self.assertEqual(sum(v["candidate"] for v in vt["by_layer_pair"].values()), 4)
        self.assertEqual(vt["by_layer_pair"]["B.Cu <-> F.Cu"]["candidate"], 1)
        self.assertEqual(vt["by_layer_pair"]["B.Cu <-> F.Cu <-> In1.Cu"]["candidate"], 1)
        self.assertEqual(vt["by_layer_pair"]["F.Cu <-> pad/plane (B.Cu..F.Cu)"]["candidate"], 1)
        self.assertEqual(vt["by_layer_pair"]["padstack:B.Cu..F.Cu"]["candidate"], 1)
        self.assertEqual(vt["changed_nets_candidate_total"], 3)

    def test_partial_copper_availability_reported_honestly(self):
        pads = [make_pad("p1", "U1", "1", 0, 0, "N1"), make_pad("p2", "U2", "1", 1_000_000, 0, "N1")]
        base = score_arm("one_arm_cu", pads, {"N1": [["p1", "p2"]]}, copper={"vias": 2, "tracks": 4, "track_mm": 5.0})
        cand = score_arm("one_arm_cu", pads, {"N1": [["p1", "p2"]]}, copper={"vias": 1, "tracks": 3, "track_mm": 4.0})
        diff = cd.compare_board_scores(
            base,
            cand,
            baseline_copper_items=[{"kind": "track", "net": "N1", "layer": "F.Cu", "width": 200_000, "start": [0, 0], "end": [1_000_000, 0]}],
        )
        self.assertIn("note", diff["layer_congestion"])
        self.assertEqual(diff["via_transitions"]["source"], "score_totals_only")
        self.assertEqual(diff["via_transitions"]["delta_total"], -1)


class PolicySeparationAndExplainPadTest(unittest.TestCase):
    def test_design_intent_and_accepted_floors_never_mutate_measured_output(self):
        pads = [
            make_pad("a1", "U1", "1", 0, 0, "GAIN_NET", ("F.Cu",)),
            make_pad("a2", "U2", "1", 2_000_000, 0, "GAIN_NET", ("F.Cu",)),
            make_pad("b1", "U1", "2", 0, 2_000_000, "TRADED_NET", ("B.Cu",)),
            make_pad("b2", "U2", "2", 2_000_000, 2_000_000, "TRADED_NET", ("B.Cu",)),
            make_pad("c1", "U1", "3", 0, 4_000_000, "PROTECTED_NET", ("F.Cu",)),
            make_pad("c2", "U2", "3", 2_000_000, 4_000_000, "PROTECTED_NET", ("F.Cu",)),
        ]
        base = score_arm("policy_board", pads, {
            "GAIN_NET": [["a1"], ["a2"]],
            "TRADED_NET": [["b1", "b2"]],
            "PROTECTED_NET": [["c1", "c2"]],
        }, copper={"vias": 2, "tracks": 4, "track_mm": 10.0})
        cand = score_arm("policy_board", pads, {
            "GAIN_NET": [["a1", "a2"]],
            "TRADED_NET": [["b1"], ["b2"]],
            "PROTECTED_NET": [["c1"], ["c2"]],
        }, copper={"vias": 8, "tracks": 4, "track_mm": 10.0})

        intent = {
            "description": "Close GAIN_NET while preserving PROTECTED_NET",
            "expected_joins": [
                {"board": "policy_board", "net": "GAIN_NET", "pad_ids": ["a1", "a2"]},
                {"board": "policy_board", "net": "MISSING_TARGET"},
            ],
            "protected_nets": ["PROTECTED_NET"],
            "allowed_split_nets": ["TRADED_NET"],
            "expected_complete_boards": ["policy_board"],
        }
        floors = {
            "min_clean_independent_connections_by_board": {"policy_board": 2},
            "min_clean_complete_nets_by_board": {"policy_board": 2},
            "max_new_drc_violations": 0,
            "max_via_delta_by_board": {"policy_board": 3},
            "accepted_trades": [
                {"board": "policy_board", "net": "TRADED_NET", "max_splits": 1, "reason": "accepted temporary trade", "approved_by": "Lee"},
            ],
            "floor_changes": [{"board": "policy_board", "from": 3, "to": 2, "reason": "recorded trade"}],
        }

        plain = cd.compare_corpus(base, cand)
        with_policy = cd.compare_corpus(base, cand, design_intent=intent, accepted_floors=floors)

        # CRITICAL invariant: measured output is 100% identical regardless of intent or accepted floors!
        self.assertEqual(plain["measured"], with_policy["measured"])
        self.assertFalse(plain["design_intent"]["provided"])
        self.assertFalse(plain["accepted_floors"]["provided"])

        # Design intent evaluation
        ev_di = with_policy["design_intent"]["evaluation"]
        self.assertEqual(len(ev_di["target_joins_met"]), 1)
        self.assertEqual(len(ev_di["target_joins_missed"]), 1)
        self.assertFalse(ev_di["protected_groups_intact"])
        self.assertEqual(ev_di["protected_nets_split"][0]["net"], "PROTECTED_NET")
        self.assertEqual([s["net"] for s in ev_di["unintended_splits"]], ["PROTECTED_NET"])
        self.assertFalse(ev_di["all_intent_met"])

        # Accepted floors evaluation
        ev_af = with_policy["accepted_floors"]["evaluation"]
        self.assertFalse(ev_af["all_floors_met"])
        self.assertEqual(len(ev_af["board_checks"][0]["failures"]), 3)  # conns, nets, via delta
        self.assertEqual([t["net"] for t in ev_af["accepted_trades_applied"]], ["TRADED_NET"])
        self.assertEqual([r["net"] for r in ev_af["unaccepted_regressions"]], ["PROTECTED_NET"])
        self.assertEqual(len(ev_af["floor_changes_recorded"]), 1)

        # Selected-pad lookup (Step P3 consumer helper)
        hit = cd.explain_pad(with_policy, "policy_board", pad_id="c1")
        self.assertTrue(hit["covered"])
        self.assertEqual(hit["matches"][0]["net"], "PROTECTED_NET")
        hit_uuid = cd.explain_pad(with_policy, "policy_board", uuid="a2", net="GAIN_NET")
        self.assertTrue(hit_uuid["covered"])
        hit_label = cd.explain_pad(with_policy, "policy_board", label="U2-2")
        self.assertTrue(hit_label["covered"])
        miss_pad = cd.explain_pad(with_policy, "policy_board", pad_id="nonexistent")
        self.assertFalse(miss_pad["covered"])
        self.assertEqual(miss_pad["status"], "pad_not_in_changed_groups")
        miss_board = cd.explain_pad(with_policy, "other_board", pad_id="c1")
        self.assertFalse(miss_board["covered"])
        self.assertEqual(miss_board["status"], "board_not_in_report")

    def test_pad_identity_drift_and_unmatched_corpus_boards(self):
        p_base = [make_pad("p1", "U1", "1", 0, 0, "N1"), make_pad("p2", "U2", "1", 2_000_000, 0, "N1")]
        p_moved = [make_pad("p1", "U1", "1", 500_000, 0, "N1"), make_pad("p2", "U2", "1", 2_000_000, 0, "N1")]
        b1 = score_arm("b_common", p_base, {"N1": [["p1", "p2"]]})
        c1 = score_arm("b_common", p_moved, {"N1": [["p1", "p2"]]})
        b_only = score_arm("only_base", p_base, {"N1": [["p1", "p2"]]})
        c_only = score_arm("only_cand", p_base, {"N1": [["p1", "p2"]]})

        diff = cd.compare_corpus([b1, b_only], [c1, c_only])
        self.assertEqual(diff["comparison"]["boards_only_in_baseline"], ["only_base"])
        self.assertEqual(diff["comparison"]["boards_only_in_candidate"], ["only_cand"])
        self.assertFalse(diff["measured"]["boards"][0]["pad_identities_match"])
        self.assertTrue(diff["measured"]["boards"][0]["pad_identity_issues"])
        md = cd.format_markdown(diff)
        self.assertIn("only_base", md)
        self.assertIn("only_cand", md)
        self.assertIn("No joined or split native pad groups observed.", md)

    def test_shared_uuid_drc_unconnected_does_not_cross_attribute_and_drc_floor_checked(self):
        # cap_chain-style copy-pasted pad UUIDs shared across DPA_P and DPA_N.
        raw_pads = [
            make_pad("shared-u", "C1", "1", 10_000_000, 15_000_000, "DPA_P", ("F.Cu",)),
            make_pad("p2", "J1", "1", 20_000_000, 15_000_000, "DPA_P", ("F.Cu",)),
            make_pad("shared-u", "C2", "1", 10_000_000, 17_000_000, "DPA_N", ("F.Cu",)),
            make_pad("n2", "J2", "1", 20_000_000, 17_000_000, "DPA_N", ("F.Cu",)),
        ]
        pads, _, _ = cs.assign_physical_pad_ids(raw_pads)
        pid_p1 = next(p["pad_id"] for p in pads if p["ref"] == "C1")
        pid_n1 = next(p["pad_id"] for p in pads if p["ref"] == "C2")
        base = score_arm("cap", pads, {"DPA_P": [[pid_p1, "p2"]], "DPA_N": [[pid_n1, "n2"]]})
        short_v = {"type": "shorting_items", "items": [{"uuid": "t1", "description": "Track [DPA_P]"}]}
        cand = score_arm("cap", pads, {"DPA_P": [[pid_p1], ["p2"]], "DPA_N": [[pid_n1, "n2"]]}, drc_violations=[short_v])
        cand_drc = {
            "violations": [short_v],
            "unconnected_items": [
                {"items": [{"uuid": "shared-u", "description": "Pad 1 [DPA_N] of C2"}, {"uuid": "n2", "description": "Pad 1 [DPA_N] of J2"}]},
                {"items": [{"uuid": "shared-u", "description": "Pad 1 [DPA_P] of C1"}, {"uuid": "p2", "description": "Pad 1 [DPA_P] of J1"}]},
            ],
        }
        diff = cd.compare_corpus(
            base,
            cand,
            board_artifacts={"cap": {"candidate_drc": cand_drc}},
            accepted_floors={"max_new_drc_violations": 0},
        )
        ch = diff["measured"]["boards"][0]["changed_groups"][0]
        self.assertEqual(ch["net"], "DPA_P")
        # Only the DPA_P unconnected item matches; DPA_N's shared-UUID item is filtered out!
        self.assertEqual(len(ch["witnesses"]["drc_unconnected_entries"]["candidate"]), 1)
        self.assertIn("[DPA_P]", ch["witnesses"]["drc_unconnected_entries"]["candidate"][0]["items"][0]["description"])
        self.assertEqual(len(ch["witnesses"]["drc_violation_entries"]["candidate"]), 1)
        self.assertFalse(diff["accepted_floors"]["evaluation"]["all_floors_met"])
        self.assertIn("new DRC violations", diff["accepted_floors"]["evaluation"]["board_checks"][0]["failures"][0])

        # Deterministic output across repeated invocations.
        diff_repeat = cd.compare_corpus(
            base,
            cand,
            board_artifacts={"cap": {"candidate_drc": cand_drc}},
            accepted_floors={"max_new_drc_violations": 0},
        )
        self.assertEqual(json.dumps(diff, sort_keys=True), json.dumps(diff_repeat, sort_keys=True))


class CliEndToEndTest(unittest.TestCase):
    def test_cli_json_md_artifacts_floor_exit_and_errors(self):
        pads = [
            make_pad("p1", "U1", "1", 1_000_000, 2_000_000, "SIG", ("F.Cu",)),
            make_pad("p2", "U2", "1", 6_000_000, 2_000_000, "SIG", ("B.Cu",)),
        ]
        base = score_arm("demo", pads, {"SIG": [["p1", "p2"]]})
        cand = score_arm("demo", pads, {"SIG": [["p1"], ["p2"]]})

        with tempfile.TemporaryDirectory() as tmp:
            base_path = os.path.join(tmp, "base.json")
            cand_path = os.path.join(tmp, "cand.json")
            base_art = os.path.join(tmp, "base_art")
            cand_art = os.path.join(tmp, "cand_art")
            os.makedirs(base_art)
            os.makedirs(cand_art)

            with open(base_path, "w", encoding="utf-8") as f:
                json.dump(base, f)
            with open(cand_path, "w", encoding="utf-8") as f:
                json.dump(cand, f)

            # Populate artifact directories for auto-discovery.
            with open(os.path.join(base_art, "demo.dsn"), "w", encoding="utf-8") as f:
                f.write(make_dsn(["SIG", "BLK"]))
            with open(os.path.join(base_art, "demo.ses"), "w", encoding="utf-8") as f:
                f.write(make_ses(
                    {"SIG": [("F.Cu", 250, [(1000, 2000), (3000, 2000)]), ("B.Cu", 250, [(3000, 2000), (6000, 2000)])]},
                    {"SIG": [("Via[0-1]_600:300_um", 3000, 2000)]},
                ))
            with open(os.path.join(cand_art, "demo.ses"), "w", encoding="utf-8") as f:
                f.write(make_ses({"BLK": [("F.Cu", 250, [(3000, 0), (3000, 5000)])]}))
            with open(os.path.join(base_art, "demo.route.json"), "w", encoding="utf-8") as f:
                json.dump({"phases": []}, f)
            with open(os.path.join(cand_art, "demo.route.json"), "w", encoding="utf-8") as f:
                json.dump({
                    "phases": [],
                    "unrouted_details": [{
                        "net": "SIG",
                        "missing": 1,
                        "explain": [{"pad": "U2-1", "kind": "blocked by other nets", "x_mm": 3.0, "y_mm": -2.0, "conflict_cells": 6, "reverse_cells": 0, "blockers": [{"net": "BLK", "cells": 6, "reverse_cells": 0}]}],
                    }],
                }, f)
            with open(os.path.join(cand_art, "demo.routed.drc.json"), "w", encoding="utf-8") as f:
                json.dump({"violations": [], "unconnected_items": [{"items": [{"uuid": "p1"}, {"uuid": "p2"}]}]}, f)
            with open(os.path.join(base_art, "demo.routed.kicad_pcb"), "w", encoding="utf-8") as f:
                f.write("(kicad_pcb)\n")
            with open(os.path.join(cand_art, "demo.routed.kicad_pcb"), "w", encoding="utf-8") as f:
                f.write("(kicad_pcb)\n")

            intent_path = os.path.join(tmp, "intent.json")
            with open(intent_path, "w", encoding="utf-8") as f:
                json.dump({"protected_nets": ["SIG"]}, f)
            floors_path = os.path.join(tmp, "floors.json")
            with open(floors_path, "w", encoding="utf-8") as f:
                json.dump({"min_clean_independent_connections_by_board": {"demo": 1}}, f)

            json_out = os.path.join(tmp, "diff.json")
            md_out = os.path.join(tmp, "diff.md")

            out_buf = io.StringIO()
            with contextlib.redirect_stdout(out_buf):
                rc = cd.main([
                    base_path, cand_path,
                    "--baseline-artifacts", base_art,
                    "--candidate-artifacts", cand_art,
                    "--board-revision", "git:abc123",
                    "--design-intent", intent_path,
                    "--accepted-floors", floors_path,
                    "--json", json_out,
                    "--md", md_out,
                    "--fail-on-floor-violation",
                ])
            self.assertEqual(rc, 1)  # floor failed (0 < 1)

            with open(json_out, encoding="utf-8") as f:
                parsed = json.load(f)
            self.assertEqual(parsed["schema_version"], 1)
            ch = parsed["measured"]["boards"][0]["changed_groups"][0]
            self.assertEqual(ch["evidence"]["status"], "proved_blocker")
            self.assertEqual(ch["evidence"]["blockers"][0]["net"], "BLK")
            self.assertEqual(ch["witnesses"]["board_revision"], "git:abc123")
            self.assertTrue(ch["witnesses"]["baseline_board_path"].endswith("demo.routed.kicad_pcb"))
            self.assertTrue(ch["witnesses"]["candidate_session_path"].endswith("demo.ses"))
            with open(md_out, encoding="utf-8") as f:
                md_text = f.read()
            self.assertIn("## Measured Output", md_text)
            self.assertIn("### Per-Layer Congestion", md_text)
            self.assertIn("### Via Transitions", md_text)
            self.assertIn("## Design Intent", md_text)
            self.assertIn("## Accepted Floors", md_text)
            self.assertIn("Floor failure on `demo`", md_text)

            # Default stdout markdown + JSON to stdout '-'
            out_md = io.StringIO()
            with contextlib.redirect_stdout(out_md):
                rc_ok = cd.main([base_path, cand_path])
            self.assertEqual(rc_ok, 0)
            self.assertIn("# Connectivity Diff:", out_md.getvalue())

            out_json = io.StringIO()
            with contextlib.redirect_stdout(out_json):
                rc_j = cd.main([base_path, cand_path, "--json", "-"])
            self.assertEqual(rc_j, 0)
            self.assertEqual(json.loads(out_json.getvalue())["schema_version"], 1)

            # Invalid input file returns exit code 2 cleanly.
            err_buf = io.StringIO()
            with contextlib.redirect_stderr(err_buf):
                rc_err = cd.main([os.path.join(tmp, "missing.json"), cand_path])
            self.assertEqual(rc_err, 2)
            self.assertIn("error:", err_buf.getvalue())

            # Invalid arm payload raises ValueError -> exit code 2.
            bad_path = os.path.join(tmp, "bad.json")
            with open(bad_path, "w", encoding="utf-8") as f:
                json.dump({"not": "a score"}, f)
            err_buf2 = io.StringIO()
            with contextlib.redirect_stderr(err_buf2):
                rc_err2 = cd.main([bad_path, cand_path])
            self.assertEqual(rc_err2, 2)

            # Regression: passing a single artifact file to a multi-board corpus fails loudly (exit 2).
            suite_a = cs.summarize_scores([base, score_arm("demo2", pads, {"SIG": [["p1", "p2"]]})])
            suite_b = cs.summarize_scores([cand, score_arm("demo2", pads, {"SIG": [["p1"], ["p2"]]})])
            sa_path = os.path.join(tmp, "suite_a.json")
            sb_path = os.path.join(tmp, "suite_b.json")
            with open(sa_path, "w", encoding="utf-8") as f:
                json.dump(suite_a, f)
            with open(sb_path, "w", encoding="utf-8") as f:
                json.dump(suite_b, f)
            err_buf3 = io.StringIO()
            with contextlib.redirect_stderr(err_buf3):
                rc_err3 = cd.main([sa_path, sb_path, "--candidate-report", os.path.join(cand_art, "demo.route.json")])
            self.assertEqual(rc_err3, 2)
            self.assertIn("multi-board corpus", err_buf3.getvalue())


class ReviewRegressionsAndEdgeBranchesTest(unittest.TestCase):
    def test_cumulative_max_splits_cap_and_empty_corpus_markdown(self):
        # 4-pad net with TWO separate split group events ([a1,a2] and [a3,a4] both split),
        # while accepted_trades caps max_splits at 1: only the first split is accepted!
        pads = [
            make_pad("a1", "U1", "1", 0, 0, "N|1", ("F.Cu",)),
            make_pad("a2", "U2", "1", 1_000_000, 0, "N|1", ("F.Cu",)),
            make_pad("a3", "U3", "1", 5_000_000, 0, "N|1", ("F.Cu",)),
            make_pad("a4", "U4", "1", 6_000_000, 0, "N|1", ("F.Cu",)),
        ]
        base = score_arm("b|1", pads, {"N|1": [["a1", "a2"], ["a3", "a4"]]})
        cand = score_arm("b|1", pads, {"N|1": [["a1"], ["a2"], ["a3"], ["a4"]]})
        diff = cd.compare_corpus(
            base,
            cand,
            design_intent={
                "protected_nets": [{"board": "b|1", "net": "N|1"}],
                "allowed_split_nets": [{"board": "b|1", "net": "OTHER"}],
            },
            accepted_floors={
                "accepted_trades": [{"board": "b|1", "net": "N|1", "max_splits": 1, "reason": "at most 1"}],
            },
        )
        ev_af = diff["accepted_floors"]["evaluation"]
        self.assertEqual(len(ev_af["accepted_trades_applied"]), 1)
        self.assertEqual(len(ev_af["unaccepted_regressions"]), 1)
        # Markdown escapes pipe characters in board and net cells.
        md = cd.format_markdown(diff)
        self.assertIn(r"b\|1", md)
        self.assertIn(r"N\|1", md)

        # Empty common-board corpus -> via totals are None, not 0!
        empty_diff = cd.compare_corpus([base], [score_arm("other", pads, {})])
        self.assertIsNone(empty_diff["measured"]["via_transitions_totals"]["baseline_total"])
        self.assertIn("Via transition totals unavailable.", cd.format_markdown(empty_diff))

    def test_trace_merge_fallback_and_additional_classifier_branches(self):
        pads = [
            make_pad("p1", "U1", "1", 0, 0, "SIG", ("F.Cu",)),
            make_pad("p2", "U2", "1", 2_000_000, 0, "SIG", ("F.Cu",)),
        ]
        base = score_arm("edge", pads, {"SIG": [["p1", "p2"]]})
        cand = score_arm("edge", pads, {"SIG": [["p1"], ["p2"]]})

        # 1. Merge profile_nets + explicit_trace on the same phase (`negotiate 1`),
        # with explain reporting no_blocker_observed while explicit_trace proves blocker CLK.
        b_rep = {"phases": [{"phase": "negotiate 1", "nets": [[0, 0, 0, 0, 0, 10, 10, 100, 0, 0, 1, 1, [0, 0, 10, 10], [0, 0, 10, 10], [0, 0, 10, 10]]]}]}
        c_rep = {
            "phases": [{"phase": "negotiate 1", "nets": [[0, 0, 0, 0, 0, 10, 10, 200, 0, 0, 1, 0, [0, 0, 10, 10], [0, 0, 10, 10], [0, 0, 5, 5]]]}],
            "unrouted_details": [{
                "net": "SIG",
                "missing": 1,
                "explain": [{"pad_id": "p2", "pad": "U2-1", "kind": "blocked by other nets", "conflict_cells": 0, "reverse_cells": 0, "blockers": []}],
            }],
        }
        b_tr = {"net_names": ["SIG"], "passes": [{"pass": 1, "phase": "negotiate 1", "net": 0, "complete": True}]}
        c_tr_unique = {
            "net_names": ["SIG"],
            "passes": [{"pass": 1, "phase": "negotiate 1", "net": 0, "complete": False, "blockers": [{"net": "CLK", "cells": 4, "reverse_cells": 0}]}],
        }
        d1 = cd.compare_board_scores(base, cand, baseline_report=b_rep, candidate_report=c_rep, baseline_trace=b_tr, candidate_trace=c_tr_unique)
        self.assertEqual(d1["changed_groups"][0]["evidence"]["status"], "proved_blocker")
        self.assertEqual(d1["changed_groups"][0]["evidence"]["reason"], "trace_blocker_proved")

        # 2. Same setup with tied trace blockers -> ambiguous
        c_tr_tied = {
            "net_names": ["SIG"],
            "passes": [{"pass": 1, "phase": "negotiate 1", "net": 0, "complete": False, "blockers": ["CLK_A", "CLK_B"]}],
        }
        d2 = cd.compare_board_scores(base, cand, baseline_report=b_rep, candidate_report=c_rep, baseline_trace=b_tr, candidate_trace=c_tr_tied)
        self.assertEqual(d2["changed_groups"][0]["evidence"]["status"], "ambiguous")
        self.assertEqual(d2["changed_groups"][0]["evidence"]["reason"], "tied_top_blockers")

        # 3. Static explain contradicting trace copper blocker -> ambiguous
        c_rep_static = {
            "phases": [],
            "unrouted_details": [{"net": "SIG", "missing": 1, "explain": [{"pad": "U2-1", "kind": "static"}]}],
        }
        d3 = cd.compare_board_scores(base, cand, baseline_report={"phases": []}, candidate_report=c_rep_static, baseline_trace=b_tr, candidate_trace=c_tr_unique)
        self.assertEqual(d3["changed_groups"][0]["evidence"]["status"], "ambiguous")
        self.assertEqual(d3["changed_groups"][0]["evidence"]["reason"], "conflicting_witnesses")

        # 4. Identical pass traces -> no_difference_observed_in_pass_trace in missing_evidence
        d4 = cd.compare_board_scores(base, cand, baseline_trace=b_tr, candidate_trace=b_tr)
        self.assertIn("no_difference_observed_in_pass_trace", d4["changed_groups"][0]["evidence"]["missing_evidence"])

        # 5. Direct trace tied blockers without explain -> ambiguous
        d5 = cd.compare_board_scores(base, cand, baseline_trace=b_tr, candidate_trace=c_tr_tied)
        self.assertEqual(d5["changed_groups"][0]["evidence"]["status"], "ambiguous")
        self.assertEqual(d5["changed_groups"][0]["evidence"]["reason"], "tied_top_blockers")

        # 6. Explain with unrecognized kind + zero-cell blocker list
        c_rep_unk = {"phases": [], "unrouted_details": [{"net": "SIG", "missing": 1, "explain": [{"pad": "U2-1", "kind": "custom_unknown"}]}]}
        d6 = cd.compare_board_scores(base, cand, baseline_report={"phases": []}, candidate_report=c_rep_unk)
        self.assertEqual(d6["changed_groups"][0]["evidence"]["status"], "unobserved")
        self.assertEqual(d6["changed_groups"][0]["evidence"]["reason"], "unrecognized_explain_kind")

        c_rep_zero = {
            "phases": [],
            "unrouted_details": [{"net": "SIG", "missing": 1, "explain": [{"pad": "U2-1", "kind": "blocked by other nets", "conflict_cells": 2, "reverse_cells": 0, "blockers": [{"net": "X", "cells": 0, "reverse_cells": 0}]}]}],
        }
        d7 = cd.compare_board_scores(base, cand, baseline_report={"phases": []}, candidate_report=c_rep_zero)
        self.assertEqual(d7["changed_groups"][0]["evidence"]["status"], "unobserved")
        self.assertEqual(d7["changed_groups"][0]["evidence"]["reason"], "no_blocker_observed")


@unittest.skipUnless(HAVE_PCBNEW or REQUIRE_LIVE, "pcbnew not available")
class LiveKiCadConnectivityDiffTest(unittest.TestCase):
    def setUp(self):
        if not HAVE_PCBNEW:
            self.fail("KR_REQUIRE_LIVE=1 but pcbnew could not be imported")

    def test_live_kicad_cap_chain_equal_total_with_duplicate_uuids_and_via_transitions(self):
        import pcbnew as pn

        src_path = os.path.join(ROOT, "bench", "corpus", "krt", "cap_chain.kicad_pcb")
        with tempfile.TemporaryDirectory() as tmp:
            stripped = os.path.join(tmp, "cap_chain.kicad_pcb")
            arm_a_path = os.path.join(tmp, "arm_a.kicad_pcb")
            arm_b_path = os.path.join(tmp, "arm_b.kicad_pcb")

            b0 = pn.LoadBoard(src_path)
            pn.SaveBoard(stripped, b0)

            def _add_track(b, net_code, layer, p0, p1):
                t = pn.PCB_TRACK(b)
                t.SetNetCode(net_code)
                t.SetLayer(layer)
                t.SetWidth(250_000)
                t.SetStart(p0)
                t.SetEnd(p1)
                b.Add(t)

            # Arm A: connects DPA_P on F.Cu (DPA_N open) -> 1/4 connected.
            ba = pn.LoadBoard(stripped)
            p_pads = [p for p in ba.GetPads() if p.GetNetname() == "DPA_P"]
            self.assertEqual(len(p_pads), 2)
            _add_track(ba, p_pads[0].GetNetCode(), pn.F_Cu, p_pads[0].GetPosition(), p_pads[1].GetPosition())
            pn.SaveBoard(arm_a_path, ba)

            # Arm B: connects DPA_N using F.Cu + via + B.Cu + via + F.Cu (DPA_P open) -> 1/4 connected (equal total!).
            bb = pn.LoadBoard(stripped)
            n_pads = [p for p in bb.GetPads() if p.GetNetname() == "DPA_N"]
            self.assertEqual(len(n_pads), 2)
            nc = n_pads[0].GetNetCode()
            q0, q1 = n_pads[0].GetPosition(), n_pads[1].GetPosition()
            mid1 = pn.VECTOR2I(int((2 * q0.x + q1.x) // 3), int((2 * q0.y + q1.y) // 3))
            mid2 = pn.VECTOR2I(int((q0.x + 2 * q1.x) // 3), int((q0.y + 2 * q1.y) // 3))
            _add_track(bb, nc, pn.F_Cu, q0, mid1)
            _add_track(bb, nc, pn.B_Cu, mid1, mid2)
            _add_track(bb, nc, pn.F_Cu, mid2, q1)
            for pos in (mid1, mid2):
                via = pn.PCB_VIA(bb)
                via.SetNetCode(nc)
                via.SetPosition(pos)
                via.SetWidth(600_000)
                via.SetDrill(300_000)
                via.SetLayerPair(pn.F_Cu, pn.B_Cu)
                bb.Add(via)
            pn.SaveBoard(arm_b_path, bb)

            base_snap = cs.extract_kicad_board_snapshot(stripped)
            snap_a = cs.extract_kicad_board_snapshot(arm_a_path)
            snap_b = cs.extract_kicad_board_snapshot(arm_b_path)
            score_a = cs.score_board_snapshot("cap_chain", base_snap, snap_a, baseline_drc={"violations": []}, routed_drc={"violations": []})
            score_b = cs.score_board_snapshot("cap_chain", base_snap, snap_b, baseline_drc={"violations": []}, routed_drc={"violations": []})

            diff = cd.compare_corpus(
                score_a,
                score_b,
                board_artifacts={
                    "cap_chain": {
                        "baseline_copper_items": snap_a["copper_items"],
                        "candidate_copper_items": snap_b["copper_items"],
                    }
                },
            )
            tot = diff["measured"]["totals"]
            self.assertEqual(tot["delta_clean_independent_connections"], 0)
            self.assertTrue(tot["equal_total_with_offsetting_changes"])
            by_net = {g["net"]: g for g in diff["measured"]["boards"][0]["changed_groups"]}
            self.assertEqual(set(by_net), {"DPA_N", "DPA_P"})
            self.assertEqual(by_net["DPA_N"]["change_kind"], "joined")
            self.assertEqual(by_net["DPA_N"]["layers"], ["B.Cu", "F.Cu"])
            self.assertEqual(by_net["DPA_N"]["evidence"]["selected_path"]["candidate_copper"]["layers"], ["B.Cu", "F.Cu"])
            self.assertEqual(by_net["DPA_P"]["change_kind"], "split")
            self.assertEqual(by_net["DPA_P"]["pad_layers"], ["B.Cu", "F.Cu"])  # J1-1 is through-hole
            self.assertEqual(by_net["DPA_P"]["evidence"]["selected_path"]["baseline_copper"]["layers"], ["F.Cu"])
            vt = diff["measured"]["boards"][0]["via_transitions"]
            self.assertEqual(vt["baseline_total"], 0)
            self.assertEqual(vt["candidate_total"], 2)
            self.assertEqual(vt["by_layer_pair"]["B.Cu <-> F.Cu"]["delta"], 2)

    def test_escape_lanes_phase_stage_order(self):
        self.assertLess(cd._phase_order_key("setup"), cd._phase_order_key("escape lanes"))
        self.assertLess(cd._phase_order_key("escape lanes"), cd._phase_order_key("static build"))
        self.assertLess(cd._phase_order_key("escape lanes"), cd._phase_order_key("cleanup"))
        self.assertEqual(cd._phase_order_key("escape lanes")[0], cd._phase_order_key("escape planning")[0])

    def test_post_via_recovery_precedes_export(self):
        self.assertLess(cd._phase_order_key("layer-change reroute"), cd._phase_order_key("post-via recovery"))
        self.assertLess(cd._phase_order_key("post-via recovery"), cd._phase_order_key("export"))


if __name__ == "__main__":
    unittest.main()
