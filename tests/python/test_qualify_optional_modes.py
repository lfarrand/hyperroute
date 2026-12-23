#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Unit tests for tools/qualify_optional_modes.py (zero-SWIG, Item 182)."""
import json
import os
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
TOOLS = os.path.join(ROOT, "tools")
if TOOLS not in sys.path:
    sys.path.insert(0, TOOLS)

import qualify_optional_modes as qm  # noqa: E402


SAMPLE_4L_PCB = """(kicad_pcb
  (version 20241229)
  (generator "pcbnew")
  (layers
    (0 "F.Cu" signal)
    (1 "In1.Cu" signal)
    (2 "In2.Cu" signal)
    (31 "B.Cu" signal)
    (40 "Dwgs.User" user "User.Drawings")
    (44 "Edge.Cuts" user)
  )
  (net 0 "")
  (net 1 "SIG_A")
  (net 2 "SIG_B")
  (footprint "Package_BGA:BGA-64" (layer "F.Cu") (at 10 10)
    (property "Reference" "U1" (at 0 0 0) (layer "F.SilkS"))
  )
  (footprint "Package_DFN_QFN:QFN-32" (layer "F.Cu") (at 20 10)
    (fp_text reference "U2" (at 0 0 0) (layer "F.SilkS"))
  )
  (gr_line (start 10 10) (end 20 10) (layer "Dwgs.User"))
  (gr_line (start 10 12) (end 20 12) (layer "User.1"))
  (zone (net 1) (net_name "SIG_A") (layer "In1.Cu"))
  (zone (net 0) (layer "F.Cu") (keepout (tracks not_allowed)))
  (segment (start 10 10) (end 20 10) (width 0.2) (layer "F.Cu") (net 1))
  (segment (start 10 12) (end 20 12) (width 0.2) (layer "F.Cu") (net "SIG_B"))
  (via (at 15 10) (size 0.5) (drill 0.25) (layers "F.Cu" "B.Cu") (net 1))
)
"""

SAMPLE_PRO = {
    "board": {
        "design_settings": {
            "rules": {
                "allow_blind_buried_vias": False,
                "allow_microvias": False,
            }
        }
    },
    "net_settings": {
        "classes": [{"name": "Default"}, {"name": "DDR3_Signal"}],
        "netclass_patterns": [{"pattern": "DQ*", "netclass": "DDR3_Signal"}],
    },
}


class QualifyOptionalModesTests(unittest.TestCase):
    def test_zero_swig_never_imports_pcbnew(self):
        # Use a new process: another test module can have loaded pcbnew in this one.
        script = "import sys; sys.path.insert(0, sys.argv[1]); import qualify_optional_modes; assert 'pcbnew' not in sys.modules"
        proc = qm.kr.run_hidden([sys.executable, "-c", script, TOOLS], capture_output=True, text=True)
        self.assertEqual(proc.returncode, 0, proc.stderr)
        src = Path(TOOLS, "qualify_optional_modes.py").read_text(encoding="utf-8")
        self.assertNotIn("import pcbnew", src)
        self.assertTrue(qm.kr.use_no_swig(qm.NO_SWIG))

    def test_canonical_user_layer_and_sha256(self):
        self.assertEqual(qm.canonical_user_layer("Dwgs.User"), "User.Drawings")
        self.assertEqual(qm.canonical_user_layer("User.Drawings"), "User.Drawings")
        self.assertEqual(qm.canonical_user_layer("Cmts.User"), "User.Comments")
        self.assertEqual(qm.canonical_user_layer("Eco1.User"), "User.Eco1")
        self.assertEqual(qm.canonical_user_layer("User.1"), "User.1")
        self.assertEqual(qm.canonical_user_layer("F.Cu"), "")
        self.assertIsNone(qm.sha256_file(""))
        with tempfile.TemporaryDirectory() as td:
            p = os.path.join(td, "a.bin")
            Path(p).write_bytes(b"abc")
            self.assertEqual(len(qm.sha256_file(p)), 64)

    def test_route_lock_acquires_releases_and_times_out(self):
        with tempfile.TemporaryDirectory() as td:
            lp = os.path.join(td, "sub", "route.lock")
            with qm.route_lock(lp, owner="test-worker") as acquired:
                self.assertEqual(acquired, lp)
                self.assertTrue(os.path.isfile(lp))
                with self.assertRaises(TimeoutError):
                    with qm.route_lock(lp, poll_seconds=0.01, timeout_seconds=0.03):
                        pass
            self.assertFalse(os.path.exists(lp))
            # Release even on exception
            with self.assertRaises(RuntimeError):
                with qm.route_lock(lp):
                    self.assertTrue(os.path.isfile(lp))
                    raise RuntimeError("boom")
            self.assertFalse(os.path.exists(lp))
            # Empty lock path is a no-op
            with qm.route_lock("") as empty:
                self.assertIsNone(empty)

    def test_inspect_capabilities_and_per_net_copper_diff(self):
        with tempfile.TemporaryDirectory() as td:
            pcb_path = os.path.join(td, "sample.kicad_pcb")
            pro_path = os.path.join(td, "sample.kicad_pro")
            Path(pcb_path).write_text(SAMPLE_4L_PCB, encoding="utf-8")
            Path(pro_path).write_text(json.dumps(SAMPLE_PRO), encoding="utf-8")

            caps = qm.inspect_board_capabilities(pcb_path, keep_pours=True)
            self.assertEqual(caps["layer_count"], 4)
            self.assertEqual(caps["copper_layers"], ["F.Cu", "In1.Cu", "In2.Cu", "B.Cu"])
            self.assertTrue(caps["has_pro"])
            self.assertFalse(caps["has_dru"])
            self.assertEqual(caps["net_classes"], 2)
            self.assertEqual(caps["netclass_patterns"], 1)
            self.assertFalse(caps["allow_blind_buried_vias"])
            self.assertEqual(caps["pour_zones"], 1)
            self.assertEqual(caps["bga_footprints"], ["U1"])
            self.assertEqual(caps["qfn_footprints"], ["U2"])
            self.assertEqual(caps["user_guide_layers"], ["User.1", "User.Drawings"])
            self.assertEqual(caps["declared_swap_groups"], [])

            copper = qm.extract_per_net_copper(pcb_path)
            self.assertEqual(copper["SIG_A"], {"segments": 1, "vias": 1})
            self.assertEqual(copper["SIG_B"], {"segments": 1, "vias": 0})

            trial = {"SIG_A": {"segments": 2, "vias": 1}, "SIG_C": {"segments": 1, "vias": 0}}
            delta = qm.diff_per_net_copper(copper, trial)
            self.assertEqual(delta, [
                {"net": "SIG_A", "delta_segments": 1, "delta_vias": 0},
                {"net": "SIG_B", "delta_segments": -1, "delta_vias": 0},
                {"net": "SIG_C", "delta_segments": 1, "delta_vias": 0},
            ])

            empty_pcb = os.path.join(td, "empty.kicad_pcb")
            Path(empty_pcb).write_text("   ", encoding="utf-8")
            with self.assertRaises(ValueError):
                qm.inspect_board_capabilities(empty_pcb)
            self.assertEqual(qm.extract_per_net_copper(empty_pcb), {})

    def test_item173_classification_and_verdict_reconciliation(self):
        self.assertEqual(qm.classify_item173_outcome(10, 10, 0, 0, False), "strict_clean")
        self.assertEqual(qm.classify_item173_outcome(9, 10, 0, 0, False), "strict_incomplete")
        self.assertEqual(qm.classify_item173_outcome(10, 10, 1, 0, False), "strict_drc_fail")
        self.assertEqual(qm.classify_item173_outcome(10, 10, 0, 1, True), "escalated_original_rule_fail")
        self.assertEqual(qm.classify_item173_outcome(10, 10, 0, 0, True, pending_drc=True), "escalated_pending_drc")
        self.assertEqual(qm.classify_item173_outcome(10, 10, 0, 0, True), "escalated_original_rule_clean")
        self.assertEqual(qm.classify_item173_outcome(8, 10, 0, 0, True), "escalated_incomplete")

        # Discrepancy detection when audit disagrees with KiCad DRC or connectivity.
        rec = qm.reconcile_verdict(
            {"connections_routed": 10, "connections": 10},
            {"verdict": {"verdict": "complete-clean"}},
            {"routed": 9, "total": 10},
            ["clearance|a|b"],
            [{"net": "DQ0"}],
            escalated=True,
        )
        self.assertEqual(rec["item173_outcome"], "escalated_original_rule_fail")
        self.assertEqual(len(rec["discrepancies"]), 3)

        rec_cons = qm.reconcile_verdict(
            {"connections_routed": 10, "connections": 10},
            {"verdict": "incomplete"},
            {"routed": 10, "total": 10},
            [],
            [],
            escalated=False,
        )
        self.assertEqual(len(rec_cons["discrepancies"]), 1)
        self.assertIn("audit_conservative_incomplete", rec_cons["discrepancies"][0])

    def test_promotion_decisions_and_markdown_rendering(self):
        row = {
            "suite": "krt",
            "board": "fb_t2q_fresh",
            "keep_pours": False,
            "capabilities": {
                "layer_count": 4,
                "qfn_footprints": ["U2"],
                "bga_footprints": ["U1"],
            },
            "strict_control": {
                "kicad_routed": 10,
                "kicad_total": 12,
                "off_board": 1,
                "vias": 4,
                "expansions": 1000,
                "new_drc_count": 0,
                "class_width_issues": 0,
                "audit_verdict": "incomplete",
                "item173_outcome": "strict_incomplete",
                "discrepancies": ["sample_disc"],
            },
            "modes": {
                "native_rules": {"net_classes": 3, "netclass_patterns": 59, "fired": True, "new_drc_count": 0, "class_width_issues": 0},
                "saved_plan_replay": {"applicability": "fired", "ses_identical_to_control": True, "fired": True, "new_drc_count": 0, "class_width_issues": 0, "discrepancies": []},
                "bus_corridors": {"applicability": "fired", "fired": True, "bus_clusters_planned": 2, "kicad_routed": 10, "kicad_total": 12, "new_drc_count": 0, "class_width_issues": 0, "discrepancies": []},
                "layer_guides": {"applicability": "inapplicable_no_user_layer_graphics", "fired": False, "discrepancies": []},
                "qfn_escape": {"applicability": "fired", "fired": True, "kicad_routed": 10, "kicad_total": 12, "vias": 5, "new_drc_count": 0, "qfn_notes": ["qfn underpad escape: 2 of 2"], "discrepancies": []},
                "partial_vias": {"applicability": "inapplicable_original_rules_forbid_partial_vias", "fired": False, "discrepancies": []},
                "audit_repairs": {"applicability": "checked_no_repair_needed", "fired": False, "new_drc_count": 0, "discrepancies": []},
                "permitted_swaps": {"applicability": "inapplicable_no_declared_swap_groups", "fired": False, "discrepancies": []},
            },
            "escalated_trials": {
                "explicit_via_spans": {
                    "fired": True,
                    "kicad_routed": 11,
                    "kicad_total": 12,
                    "partial_vias_placed": 2,
                    "microvias_placed": 1,
                    "new_drc_count": 2,
                    "class_width_issues": 0,
                    "item173_outcome": "escalated_original_rule_fail",
                    "discrepancies": [],
                },
                "fab_tier_standard": {
                    "fired": True,
                    "kicad_routed": 12,
                    "kicad_total": 12,
                    "new_drc_count": 5,
                    "class_width_issues": 1,
                    "item173_outcome": "escalated_original_rule_fail",
                    "discrepancies": [],
                },
            },
        }
        decs = qm.build_promotion_decisions([row])
        self.assertTrue(all(d["promoted_to_default"] is False for d in decs))
        fab_dec = [d for d in decs if d["mode"] == "fab_tier_standard"][0]
        self.assertEqual(fab_dec["original_rule_failures"], 1)

        payload = {
            "schema_version": 1,
            "item": 182,
            "provenance": {
                "date_utc": "2026-12-20T00:00:00Z",
                "commit": "abcdef0",
                "kicad_version": "10.0.9",
                "router_sha256": "0" * 64,
                "threads": 4,
                "page_mode": "ordinary",
                "pc_slot": "in use",
                "zero_swig": True,
            },
            "boards": [row],
            "controlled_checks": {"thread_equality_1t_vs_4t": {"passed": True}},
            "promotion_decisions": decs,
        }
        md = qm.render_markdown_report(payload)
        self.assertIn("fb_t2q_fresh", md)
        self.assertIn("Item 173 separation", md)
        self.assertIn("Promotion decisions", md)
        self.assertIn("sample_disc", md)

    def test_qualify_board_and_main_with_mocked_cli(self):
        with tempfile.TemporaryDirectory() as td:
            pcb_path = os.path.join(td, "b4.kicad_pcb")
            pro_path = os.path.join(td, "b4.kicad_pro")
            Path(pcb_path).write_text(SAMPLE_4L_PCB, encoding="utf-8")
            Path(pro_path).write_text(json.dumps(SAMPLE_PRO), encoding="utf-8")
            fake_router = os.path.join(td, "hyperroute")
            Path(fake_router).write_bytes(b"fake-bin")

            def fake_prepare(bp, outdir, keep_pours=False, reader=None):
                sp = os.path.join(outdir, "b4.kicad_pcb")
                dsn = os.path.join(outdir, "b4.dsn")
                Path(sp).write_text(SAMPLE_4L_PCB, encoding="utf-8")
                Path(dsn).write_text("(pcb b4.dsn)", encoding="utf-8")
                if keep_pours:
                    return sp, dsn, ["GND"]
                return sp, dsn

            def fake_run_cmd(cmd, timeout=None):
                def arg_after(flag):
                    return cmd[cmd.index(flag) + 1] if flag in cmd else None

                if "--via-span" in cmd and "NoSuchLayer" in " ".join(cmd):
                    return 64, "", "error: unknown layer", 0.01, False
                if "--save-plan" in cmd:
                    Path(arg_after("--save-plan")).write_text('{"schema_version": 1}', encoding="utf-8")
                    return 0, "", "", 0.01, False
                if "--preflight" in cmd:
                    Path(arg_after("--report")).write_text('{"ok": true}', encoding="utf-8")
                    return 0, "", "", 0.01, False
                if "--pin-swap" in cmd:
                    Path(arg_after("--output")).write_text(SAMPLE_4L_PCB, encoding="utf-8")
                    Path(arg_after("--report")).write_text(json.dumps({
                        "schema_version": 1,
                        "crossings_before": 1,
                        "crossings_after": 0,
                        "swaps": [{"group": "U1:1,2", "ref": "U1", "pad_a": "1", "pad_b": "2"}],
                    }), encoding="utf-8")
                    return 0, "", "", 0.01, False
                if "--repair-hygiene" in cmd:
                    Path(arg_after("--pcb-out")).write_text(SAMPLE_4L_PCB, encoding="utf-8")
                    Path(arg_after("--audit-json")).write_text(json.dumps({
                        "verdict": {"verdict": "incomplete"},
                        "board_audit": {"hygiene": {"counts": {"orphan_stubs": 0}}, "gate_history": []},
                    }), encoding="utf-8")
                    return 0, "", "", 0.01, False

                out_ses = arg_after("--output")
                rep = arg_after("--report")
                pcb_out = arg_after("--pcb-out")
                audit_json = arg_after("--audit-json")
                plan_rep = arg_after("--plan-report")
                is_bus = "--bus-corridors" in cmd
                is_guide = "--guide-layer" in cmd
                is_qfn = "--qfn-escape" in cmd
                is_pv = "--allow-partial-vias" in cmd
                is_ft = "--fab-tier" in cmd
                if out_ses:
                    tag = "ft" if is_ft else "pv" if is_pv else "bus" if is_bus else "base"
                    Path(out_ses).write_text(f"(session {tag} (routes (network_out (net {tag}))))", encoding="utf-8")
                if pcb_out:
                    Path(pcb_out).write_text(SAMPLE_4L_PCB, encoding="utf-8")
                if rep:
                    Path(rep).write_text(json.dumps({
                        "connections": 2,
                        "connections_routed": 2 if is_ft else 1,
                        "expansions": 100,
                        "bus_clusters_planned": 1 if is_bus else 0,
                        "bus_nets_guided": 3 if is_bus else 0,
                        "bus_stub_layer_swaps": 0,
                        "guide_polylines_applied": 1 if is_guide else 0,
                        "partial_vias_placed": 1 if is_pv else 0,
                        "microvias_placed": 1 if is_pv else 0,
                        "via_in_pad_placed": 0,
                        "used_fab_floor_escalation": is_ft,
                        "escalated_nets": ["SIG_A"] if is_ft else [],
                        "notes": ["qfn underpad escape: 1 of 1"] if is_qfn else [],
                    }), encoding="utf-8")
                if audit_json:
                    Path(audit_json).write_text(json.dumps({"verdict": {"verdict": "incomplete"}}), encoding="utf-8")
                if plan_rep:
                    Path(plan_rep).write_text(json.dumps({
                        "verdict": "incomplete", "stages_executed": 2, "stages_rolled_back": 0,
                    }), encoding="utf-8")
                return 2, "", "", 0.01, False

            def fake_score(bp, sp, rp, bdrc, kp, rrep, base_counts=None):
                return {
                    "drc": {"violations": []},
                    "new_violations": ["clearance|1|2"] if "fab_standard" in rp or "partial_via" in rp else [],
                    "score": {"routed": 1, "total": 2, "off_board": 0},
                    "off_board": {},
                    "class_width_issues": [],
                    "copper": {"vias": 1},
                    "per_net": {"SIG_A": {"segments": 1, "vias": 1}},
                }

            fake_boards = [{"suite": "krt", "board": "b4", "path": pcb_path, "keep_pours": False}]
            out_dir = os.path.join(td, "work")
            out_json = os.path.join(td, "out", "results.json")
            out_md = os.path.join(td, "out", "README.md")
            lock_path = os.path.join(td, "route.lock")

            with mock.patch.object(qm, "discover_all_29_boards", return_value=fake_boards), \
                 mock.patch.object(qm, "kicad_cli_version", return_value="10.0.9"), \
                 mock.patch.object(qm, "_run_cmd", side_effect=fake_run_cmd), \
                 mock.patch.object(qm, "_score_routed_pcb", side_effect=fake_score), \
                 mock.patch.object(qm.kr, "prepare", side_effect=fake_prepare), \
                 mock.patch.object(qm.kr, "drc", return_value={"violations": []}), \
                 mock.patch.object(qm.kr, "connection_counts", return_value={"unconnected": 2, "unconnected_all": 2, "off_board_pads": [], "unconnected_source": "kicad-cli"}), \
                 mock.patch.object(qm.kr, "project_rules", return_value=["--class-width-um", "DDR3_Signal=114"]), \
                 mock.patch.object(qm.kr, "import_ses", side_effect=lambda s, ses, o, reader=None: Path(o).write_text(SAMPLE_4L_PCB, encoding="utf-8")):
                rc = qm.main([
                    "--router", fake_router, "--out", out_dir, "--json", out_json,
                    "--markdown", out_md, "--boards", "b4", "--lock-file", lock_path, "--commit", "deadbee",
                ])
                self.assertEqual(rc, 0)
                self.assertFalse(os.path.exists(lock_path))
                data = json.loads(Path(out_json).read_text(encoding="utf-8"))
                self.assertEqual(len(data["boards"]), 1)
                row = data["boards"][0]
                self.assertTrue(row["modes"]["bus_corridors"]["fired"])
                self.assertTrue(row["modes"]["layer_guides"]["fired"])
                self.assertTrue(row["modes"]["qfn_escape"]["fired"])
                self.assertEqual(row["escalated_trials"]["explicit_via_spans"]["item173_outcome"], "escalated_original_rule_fail")
                self.assertEqual(row["escalated_trials"]["fab_tier_standard"]["item173_outcome"], "escalated_original_rule_fail")
                self.assertTrue(data["controlled_checks"]["permitted_pin_swap_eco"]["passed"])
                self.assertTrue(os.path.isfile(out_md))



    def test_discover_29_boards_and_helpers(self):
        boards = qm.discover_all_29_boards(ROOT)
        # 21 KRT boards are always in-repo; demos are present when KiCad is installed.
        krt_boards = [b for b in boards if b["suite"] == "krt"]
        self.assertEqual(len(krt_boards), 21)
        self.assertIsNone(qm.sha256_ses_copper(""))
        with tempfile.TemporaryDirectory() as td:
            s1 = os.path.join(td, "a.ses")
            s2 = os.path.join(td, "b.ses")
            Path(s1).write_text("(session a.ses\n  (routes (network_out))\n)", encoding="utf-8")
            Path(s2).write_text("(session b.ses\n  (routes (network_out))\n)", encoding="utf-8")
            self.assertEqual(qm.sha256_ses_copper(s1), qm.sha256_ses_copper(s2))
            self.assertIsNone(qm._read_json(os.path.join(td, "missing.json")))

        with mock.patch.object(qm.kr, "run_hidden", return_value=mock.Mock(returncode=0, stdout=b"10.0.9\n")):
            self.assertEqual(qm.kicad_cli_version(), "10.0.9")
        with mock.patch.object(qm.kr, "run_hidden", return_value=mock.Mock(returncode=1, stdout="")):
            with self.assertRaises(RuntimeError):
                qm.kicad_cli_version()

        with mock.patch.object(qm.kr, "run_tree", return_value=(0, "ok", "")):
            code, out, err, _, timed_out = qm._run_cmd(["echo", "ok"])
            self.assertEqual((code, out, err, timed_out), (0, "ok", "", False))

    def test_score_routed_pcb_and_two_layer_keep_pours_resume_paths(self):
        with tempfile.TemporaryDirectory() as td:
            pcb2 = (
                '(kicad_pcb (version 20241229) (layers (0 "F.Cu" signal) (31 "B.Cu" signal))\n'
                '  (net 0 "") (net 1 "N1")\n'
                '  (segment (start 0 0) (end 10 0) (width 0.2) (layer "F.Cu") (net 1)))\n'
            )
            bp = os.path.join(td, "two_l.kicad_pcb")
            Path(bp).write_text(pcb2, encoding="utf-8")
            fake_router = os.path.join(td, "hyperroute")
            Path(fake_router).write_bytes(b"bin")

            # Exercise _score_routed_pcb both with and without base_counts.
            with mock.patch.object(qm.kr, "copy_project_rules"),                  mock.patch.object(qm.kr, "drc", return_value={"violations": 0}),                  mock.patch.object(qm.kr, "new_violations", return_value=[]),                  mock.patch.object(qm.kr, "scored", return_value=({"connections": 2, "routed": 2, "off_board": 0}, {})),                  mock.patch.object(qm.kr, "connection_counts", return_value={"unconnected": 0, "unconnected_all": 0, "off_board_pads": [], "unconnected_source": "kicad-cli"}),                  mock.patch.object(qm.kr, "class_width_issues", return_value=[]),                  mock.patch.object(qm.kr, "copper_stats", return_value={"vias": 0}):
                s_no_cache = qm._score_routed_pcb(bp, bp, bp, {"violations": 0}, False, {"off_board_pads": []})
                self.assertEqual(s_no_cache["score"]["routed"], 2)
                bc = {"unconnected": 2, "unconnected_all": 2, "off_board_pads": [], "unconnected_source": "geometry"}
                s_cached = qm._score_routed_pcb(bp, bp, bp, {"violations": 0}, True, {"off_board_pads": []}, base_counts=bc)
                self.assertEqual(s_cached["score"]["routed"], 2)
                self.assertEqual(s_cached["score"]["count_method"], {"connections": "geometry", "unconnected": "kicad-cli"})

            # Exercise 2-layer board + keep_pours=True + controlled checks for pic_programmer and ecc83-pp + --resume.
            def fake_prepare(p, outdir, keep_pours=False, reader=None):
                sp = os.path.join(outdir, "b.kicad_pcb")
                dsn = os.path.join(outdir, "b.dsn")
                Path(sp).write_text(pcb2, encoding="utf-8")
                Path(dsn).write_text("(pcb b.dsn)", encoding="utf-8")
                return (sp, dsn, ["GND"]) if keep_pours else (sp, dsn)

            def fake_run_cmd(cmd, timeout=None):
                def arg_after(flag):
                    return cmd[cmd.index(flag) + 1] if flag in cmd else None
                if "--via-span" in cmd and "NoSuchLayer" in " ".join(cmd):
                    return 64, "", "error: unknown layer", 0.01, False
                if "--save-plan" in cmd:
                    Path(arg_after("--save-plan")).write_text("{}", encoding="utf-8")
                    return 0, "", "", 0.01, False
                if "--preflight" in cmd:
                    Path(arg_after("--report")).write_text("{}", encoding="utf-8")
                    return 0, "", "", 0.01, False
                if "--pin-swap" in cmd:
                    Path(arg_after("--output")).write_text(pcb2, encoding="utf-8")
                    Path(arg_after("--report")).write_text(json.dumps({
                        "crossings_before": 1, "crossings_after": 0,
                        "swaps": [{"group": "U1:1,2", "ref": "U1", "pad_a": "1", "pad_b": "2"}],
                    }), encoding="utf-8")
                    return 0, "", "", 0.01, False
                if "--repair-hygiene" in cmd:
                    Path(arg_after("--pcb-out")).write_text(pcb2 + "\n", encoding="utf-8")
                    Path(arg_after("--audit-json")).write_text(json.dumps({
                        "hygiene": {"counts": {"orphan_stubs": 1}},
                        "gate_history": [{"step_name": "hygiene", "accepted": True, "rolled_back": False}],
                    }), encoding="utf-8")
                    return 0, "", "", 0.01, False
                if arg_after("--output"):
                    Path(arg_after("--output")).write_text("(session x (routes (network_out)))", encoding="utf-8")
                if arg_after("--pcb-out"):
                    Path(arg_after("--pcb-out")).write_text(pcb2, encoding="utf-8")
                if arg_after("--report"):
                    Path(arg_after("--report")).write_text(json.dumps({
                        "connections": 1, "connections_routed": 1, "expansions": 42,
                        "partial_vias_placed": 0, "bus_clusters_planned": 0,
                    }), encoding="utf-8")
                if arg_after("--audit-json"):
                    Path(arg_after("--audit-json")).write_text(json.dumps({"verdict": {"verdict": "complete-clean"}}), encoding="utf-8")
                if arg_after("--plan-report"):
                    Path(arg_after("--plan-report")).write_text(json.dumps({"verdict": "complete-clean", "stages_executed": 2, "stages_rolled_back": 0}), encoding="utf-8")
                return 0, "", "", 0.01, False

            fake_boards = [
                {"suite": "demo", "board": "ecc83-pp", "path": bp, "keep_pours": True},
                {"suite": "demo", "board": "pic_programmer", "path": bp, "keep_pours": False},
            ]
            out_json = os.path.join(td, "res.json")
            out_md = os.path.join(td, "README.md")
            with mock.patch.object(qm, "discover_all_29_boards", return_value=fake_boards),                  mock.patch.object(qm, "kicad_cli_version", return_value="10.0.9"),                  mock.patch.object(qm, "_run_cmd", side_effect=fake_run_cmd),                  mock.patch.object(qm, "_score_routed_pcb", return_value={
                     "drc": {"violations": 0}, "new_violations": [], "score": {"connections": 1, "routed": 1, "off_board": 0},
                     "off_board": {}, "class_width_issues": [], "copper": {"vias": 0}, "per_net": {"N1": {"segments": 1, "vias": 0}},
                 }),                  mock.patch.object(qm.kr, "prepare", side_effect=fake_prepare),                  mock.patch.object(qm.kr, "drc", return_value={"violations": 0}),                  mock.patch.object(qm.kr, "connection_counts", return_value={"unconnected": 1, "unconnected_all": 1, "off_board_pads": [], "unconnected_source": "kicad-cli"}),                  mock.patch.object(qm.kr, "project_rules", return_value=[]),                  mock.patch.object(qm.kr, "import_ses", side_effect=lambda s, ses, o, reader=None: Path(o).write_text(pcb2, encoding="utf-8")):
                # A pcbnew that another tool loaded before this run is not an error of this tool.
                with mock.patch.dict(sys.modules, {"pcbnew": object()}):
                    rc = qm.main(["--router", fake_router, "--out", os.path.join(td, "w"), "--json", out_json, "--markdown", out_md, "--boards", "ecc83-pp"])
                self.assertEqual(rc, 0)
                data = json.loads(Path(out_json).read_text(encoding="utf-8"))
                self.assertTrue(data["controlled_checks"]["thread_equality_1t_vs_4t"]["passed"])
                self.assertTrue(data["controlled_checks"]["disabled_mode_byte_identity"]["passed"])
                self.assertEqual(data["boards"][0]["modes"]["partial_vias"]["applicability"], "inapplicable_two_layer_board")
                # Resume reuses cached ecc83-pp
                rc2 = qm.main(["--router", fake_router, "--out", os.path.join(td, "w"), "--json", out_json, "--markdown", out_md, "--boards", "ecc83-pp", "--resume"])
                self.assertEqual(rc2, 0)
                # Unmatched board filter exits cleanly
                with self.assertRaises(SystemExit):
                    qm.main(["--router", fake_router, "--out", os.path.join(td, "w"), "--json", out_json, "--markdown", out_md, "--boards", "does_not_exist"])



    def test_extract_dsn_layers_and_input_refusal(self):
        with tempfile.TemporaryDirectory() as td:
            dsn = os.path.join(td, "m4.dsn")
            Path(dsn).write_text(
                '(pcb m4.dsn (structure (layer Front (type signal)) (layer In1 (type signal)) '
                '(layer In2 (type signal)) (layer Back (type signal))))',
                encoding="utf-8",
            )
            self.assertEqual(qm.extract_dsn_layers(dsn), ["Front", "In1", "In2", "Back"])
            self.assertEqual(qm.extract_dsn_layers(""), [])

            pcb_path = os.path.join(td, "refused.kicad_pcb")
            Path(pcb_path).write_text(SAMPLE_4L_PCB, encoding="utf-8")
            fake_router = os.path.join(td, "hyperroute")
            Path(fake_router).write_bytes(b"bin")

            def fake_prepare(bp, outdir, keep_pours=False, reader=None):
                sp = os.path.join(outdir, "r.kicad_pcb")
                dp = os.path.join(outdir, "r.dsn")
                Path(sp).write_text(SAMPLE_4L_PCB, encoding="utf-8")
                Path(dp).write_text("(pcb r.dsn)", encoding="utf-8")
                return sp, dp

            def fake_run_cmd(cmd, timeout=None):
                rep = cmd[cmd.index("--report") + 1] if "--report" in cmd else None
                if "--preflight" in cmd:
                    Path(rep).write_text('{"ok": true}', encoding="utf-8")
                    return 0, "", "", 0.01, False
                if rep:
                    Path(rep).write_text(json.dumps({
                        "ok": False, "code": "input.nets", "object": "Ref*",
                        "message": "Duplicate component reference",
                    }), encoding="utf-8")
                return 1, "", "error: input.nets: Ref*", 0.01, False

            entry = {"suite": "krt", "board": "esp_prog", "path": pcb_path, "keep_pours": False}
            with mock.patch.object(qm, "_run_cmd", side_effect=fake_run_cmd),                  mock.patch.object(qm.kr, "prepare", side_effect=fake_prepare),                  mock.patch.object(qm.kr, "drc", return_value={"violations": 0}),                  mock.patch.object(qm.kr, "connection_counts", return_value={"unconnected": 46, "unconnected_all": 46, "off_board_pads": [], "unconnected_source": "kicad-cli"}),                  mock.patch.object(qm.kr, "project_rules", return_value=[]):
                row = qm.qualify_board(entry, fake_router, td, threads=1)
            self.assertEqual(row["strict_control"]["item173_outcome"], "strict_input_refused")
            self.assertEqual(row["strict_control"]["refusal_code"], "input.nets")
            self.assertEqual(row["modes"]["bus_corridors"]["applicability"], "inapplicable_input_refused:input.nets")


if __name__ == "__main__":
    unittest.main()
