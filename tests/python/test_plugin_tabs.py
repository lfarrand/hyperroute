# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Unit tests for Plan Item 72 (PR 2): KiCad IPC plugin 8-tab headless state,
per-project settings persistence, declarative JSON routing plan builder,
route_preview Preview/Apply/Discard integration, thin wx binding, and release packaging.

Runs completely headless with Python stdlib only (no KiCad, no wxPython, no display).
"""
import copy
import hashlib
import io
import json
import os
import sys
import tempfile
import unittest
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
PLUGIN = os.path.join(ROOT, "kicad_plugin", "hyperroute_ipc")
sys.path.insert(0, os.path.join(ROOT, "tools"))
sys.path.insert(0, PLUGIN)

import check_release_zip as cz  # noqa: E402
import hr_ui  # noqa: E402
import plugin_tabs as pt  # noqa: E402
import route_preview as rp  # noqa: E402


def _rich_settings():
    """Populate custom values across all 8 parity tabs for round-trip and CLI tests."""
    return pt.PluginTabSettings(
        auto=pt.AutoTabSettings(
            preset="high_completeness_portfolio",
            single_verdict=True,
            improvement_gate=True,
            rollback_on_regression=False,
        ),
        route=pt.RouteTabSettings(
            wide_batch=True,
            parallel_astar=True,
            global_route=True,
            portfolio=4,
            threads=8,
            max_iterations=25,
            time_limit_s=180,
            live=True,
            live_port=8765,
            checkpoint="/work/ckpt.bin",
            watchdog_s=60,
            initial_session="/work/seed.ses",
            incremental_scope="selected_nets",
            incremental=False,
            drop_dangling=True,
            only_nets=["CLK", "SDA"],
            only_parts=["U1", "U2"],
            reroute_nets=["BUS0"],
            skip_nets=["GND", "+3V3"],
        ),
        rules_advanced=pt.RulesAdvancedTabSettings(
            strict_sizes=False,
            no_neckdown_classes=["Power", "RF"],
            keep_away=["HV:LV:1200um", "CLK:ANALOG:500um"],
            layer_cost_multipliers={"In2.Cu": 2.5, "B.Cu": 1.25},
            protect_nets=["USB_D+", "USB_D-"],
            obstacle_zones=["Keepout_RF", "Ant_Zone"],
            fab_tier="advanced",
            fab_escalation="disclosed_stepdown",
            neckdown_um=500.0,
            clearance_margin_um=15.5,
        ),
        differential=pt.DifferentialTabSettings(
            enabled=True,
            routing_mode="lead_and_follow",
            target_impedance_ohm=100.0,
            impedance_tolerance_pct=7.5,
            max_skew_ps=2.5,
            max_skew_mm=0.2,
            return_via_check=False,
            pairs=["LVDS_CLK", "USB_D"],
        ),
        fanout=pt.FanoutTabSettings(
            escape_planner=True,
            escape_lanes=True,
            bga_escape_mode="dogbone",
            qfn_escape_mode="fan45",
            bga_refs=["U10", "U1"],
            qfn_refs=["U3"],
            via_span="custom",
            via_span_layers="F.Cu:In1.Cu",
        ),
        planes=pt.PlanesTabSettings(
            auto_planes=True,
            planes=["GND:In1.Cu", "+3V3:In2.Cu"],
            plane_share_um=1500.0,
            plane_solid_nets=["GND", "PGND"],
            net_currents=["+5V=3.5", "+3V3=1.25"],
            temp_rise_c=15.0,
            stitch_spacing_mm=4.5,
            verify_refill=True,
            starved_thermal_recovery=True,
        ),
        matching_audit=pt.MatchingAuditTabSettings(
            match_lengths=True,
            time_matching=True,
            length_groups=["auto", "DDR_DQ:DQ[0-7]:0.5mm"],
            impedance_audit=True,
            si_audit=True,
            hygiene_audit=True,
            add_teardrops=True,
            max_drill_mm=0.45,
            html_audit_report="/work/audit.html",
            html_selective_color=True,
        ),
        log_plan=pt.LogPlanTabSettings(
            plan_path="/work/in.plan.json",
            save_plan_path="/work/out.plan.json",
            report_path="/work/report.json",
            verbose=True,
            max_log_lines=1000,
        ),
    ).validate()


class MockLiveBoard:
    """Minimal read-only / single-undo mock LiveBoard for route_preview integration tests."""

    def __init__(self, board_path, copper=None):
        self._path = board_path
        self.copper = list(copper or [])
        self.commits = []
        self.undo_stack = []

    def path(self):
        return self._path

    def fingerprint(self):
        return hashlib.sha256(json.dumps(self.copper, sort_keys=True).encode("utf-8")).hexdigest()

    def rules_fingerprint(self):
        return "rules-v1"

    def save_copy(self, path):
        os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
        with open(path, "w", encoding="utf-8") as f:
            f.write("(kicad_pcb)\n")

    def plan(self, changes):
        return copy.deepcopy(changes.get("add") or []), copy.deepcopy(changes.get("remove") or []), []

    def apply(self, create, remove, message):
        self.undo_stack.append(copy.deepcopy(self.copper))
        self.commits.append((message, len(create), len(remove)))
        for rem in remove:
            if rem in self.copper:
                self.copper.remove(rem)
        self.copper.extend(copy.deepcopy(create))
        return len(create), len(remove)

    def undo(self):
        self.copper = self.undo_stack.pop()


class FakeNotebookWx:
    """Minimal FakeWx covering WxUi.settings_tabs (wx.Dialog + wx.Notebook + ListCtrl + Buttons)."""

    DEFAULT_DIALOG_STYLE, RESIZE_BORDER, STAY_ON_TOP = 1, 2, 4
    LC_REPORT, LC_SINGLE_SEL, LIST_AUTOSIZE_USEHEADER = 1, 2, -2
    VERTICAL, HORIZONTAL, EXPAND, ALL = 1, 2, 4, 8
    ID_OK, ID_CANCEL = 5100, 5101
    EVT_BUTTON = "evt-button"

    def __init__(self, click_label="Preview Route"):
        self.click_label = click_label
        self.pages = []
        self.buttons = {}
        self.ended = []
        self.destroyed = 0
        wx = self

        class BoxSizer:
            def __init__(self, orient):
                self.items = []

            def Add(self, *args):
                self.items.append(args)

        class Panel:
            def __init__(self, parent):
                self.parent = parent
                self.sizer = None

            def SetSizer(self, sizer):
                self.sizer = sizer

        class StaticText:
            def __init__(self, parent, label=""):
                self.label = label

        class ListCtrl:
            def __init__(self, parent, style=0):
                self.columns = []
                self.rows = {}

            def InsertColumn(self, idx, name):
                self.columns.append(name)

            def InsertItem(self, row, text):
                self.rows[row] = [text]

            def SetItem(self, row, col, text):
                self.rows[row].append(text)

            def SetColumnWidth(self, idx, width):
                pass

        class Notebook:
            def __init__(self, parent):
                self.parent = parent

            def AddPage(self, page, title):
                wx.pages.append((title, page))

        class Button:
            def __init__(self, parent, btn_id, label):
                self.btn_id = btn_id
                self.label = label
                self.handler = None
                wx.buttons[label] = self

            def Bind(self, evt, handler):
                self.handler = handler

        class Dialog:
            def __init__(self, parent, title="", size=None, style=0):
                self.title = title

            def SetSizer(self, sizer):
                self.sizer = sizer

            def ShowModal(self):
                btn = wx.buttons.get(wx.click_label)
                if btn and btn.handler:
                    btn.handler(None)

            def EndModal(self, code):
                wx.ended.append(code)

            def Destroy(self):
                wx.destroyed += 1

        self.BoxSizer = BoxSizer
        self.Panel = Panel
        self.StaticText = StaticText
        self.ListCtrl = ListCtrl
        self.Notebook = Notebook
        self.Button = Button
        self.Dialog = Dialog

    def App(self):
        return "fake-app"


class TabSpecsAndDefaultsTest(unittest.TestCase):
    def test_eight_tab_specifications_match_dataclasses(self):
        self.assertEqual(len(pt.TAB_SPECIFICATIONS), 8)
        self.assertEqual(
            [s.title for s in pt.TAB_SPECIFICATIONS],
            ["Auto", "Route", "Rules/Advanced", "Differential", "Fanout", "Planes", "Matching/Audit", "Log/Plan"],
        )
        defaults = pt.PluginTabSettings()
        for spec in pt.TAB_SPECIFICATIONS:
            tab_obj = getattr(defaults, spec.key)
            spec_fields = [f.name for f in spec.fields]
            dc_fields = list(tab_obj.__dataclass_fields__.keys())
            self.assertEqual(spec_fields, dc_fields, spec.key)

    def test_default_roundtrip_and_strict_sizes_default(self):
        s = pt.PluginTabSettings()
        self.assertTrue(s.rules_advanced.strict_sizes)
        self.assertEqual(s.auto.preset, "standard")
        d = s.to_dict()
        self.assertEqual(d["schema_version"], 1)
        self.assertEqual(pt.PluginTabSettings.from_dict(d), s)

    def test_custom_roundtrip_all_eight_tabs(self):
        s = _rich_settings()
        d = s.to_dict()
        self.assertEqual(list(d["rules_advanced"]["layer_cost_multipliers"].keys()), ["B.Cu", "In2.Cu"])
        self.assertEqual(pt.PluginTabSettings.from_dict(d), s)

    def test_presets_apply_deterministically_without_mutating_input(self):
        base = pt.PluginTabSettings()
        fast = pt.apply_preset(base, "fast_wide_batch")
        self.assertFalse(base.route.wide_batch)
        self.assertTrue(fast.route.wide_batch)
        self.assertEqual(fast.route.max_iterations, 20)

        pwr = pt.apply_preset(base, "power_plane")
        self.assertTrue(pwr.planes.auto_planes)
        self.assertTrue(pwr.planes.verify_refill)
        self.assertTrue(pwr.planes.starved_thermal_recovery)
        self.assertEqual(pwr.planes.stitch_spacing_mm, 5.0)

        hi = pt.apply_preset(base, "high_completeness_portfolio")
        self.assertEqual(hi.route.portfolio, 4)
        self.assertTrue(hi.route.parallel_astar)
        self.assertTrue(hi.route.global_route)
        self.assertTrue(hi.fanout.escape_planner)
        self.assertTrue(hi.fanout.escape_lanes)

        std = pt.apply_preset(hi, "standard")
        self.assertEqual(std.auto.preset, "standard")
        self.assertEqual(std.route.portfolio, 1)
        self.assertFalse(std.fanout.escape_planner)


class ProjectSettingsPersistenceTest(unittest.TestCase):
    def test_settings_saved_outside_kicad_pcb_and_loaded_atomically(self):
        with tempfile.TemporaryDirectory() as d:
            board = os.path.join(d, "demo.kicad_pcb")
            original_pcb = "(kicad_pcb (version 20260206))\n"
            with open(board, "w", encoding="utf-8") as f:
                f.write(original_pcb)

            # Missing settings file falls back cleanly to defaults.
            self.assertEqual(pt.load_project_settings(board), pt.PluginTabSettings())

            rich = _rich_settings()
            saved = pt.save_project_settings(rich, board)
            self.assertEqual(saved, os.path.join(d, pt.SETTINGS_FILENAME))
            self.assertTrue(os.path.isfile(saved))
            # .kicad_pcb is untouched byte for byte.
            with open(board, encoding="utf-8") as f:
                self.assertEqual(f.read(), original_pcb)

            # Round-trip load via board path, directory path, and explicit JSON path.
            self.assertEqual(pt.load_project_settings(board), rich)
            self.assertEqual(pt.load_project_settings(d), rich)
            self.assertEqual(pt.load_project_settings(saved), rich)

            # Direct write into .kicad_pcb is explicitly refused when redirect is disabled.
            with self.assertRaisesRegex(pt.ValidationError, "never be written into a .kicad_pcb"):
                pt.save_project_settings(rich, board, allow_board_redirect=False)

    def test_corrupt_json_wrong_schema_and_unknown_keys_rejected(self):
        with tempfile.TemporaryDirectory() as d:
            p = os.path.join(d, pt.SETTINGS_FILENAME)
            with open(p, "w", encoding="utf-8") as f:
                f.write("{corrupt json")
            with self.assertRaisesRegex(pt.ValidationError, "could not read"):
                pt.load_project_settings(d)

            with open(p, "w", encoding="utf-8") as f:
                json.dump({"schema_version": 2}, f)
            with self.assertRaisesRegex(pt.ValidationError, "expected schema_version=1"):
                pt.load_project_settings(d)

            # Unknown top-level key rejected.
            bad_top = pt.PluginTabSettings().to_dict()
            bad_top["mystery_tab"] = {}
            with open(p, "w", encoding="utf-8") as f:
                json.dump(bad_top, f)
            with self.assertRaisesRegex(pt.ValidationError, "unknown key\\(s\\): mystery_tab"):
                pt.load_project_settings(d)

            # Unknown nested tab key rejected.
            bad_nested = pt.PluginTabSettings().to_dict()
            bad_nested["route"]["bogus_option"] = True
            with open(p, "w", encoding="utf-8") as f:
                json.dump(bad_nested, f)
            with self.assertRaisesRegex(pt.ValidationError, "unknown key\\(s\\): bogus_option"):
                pt.load_project_settings(d)

    def test_atomic_write_cleans_up_temp_file_on_replace_failure(self):
        with tempfile.TemporaryDirectory() as d:
            target = os.path.join(d, pt.SETTINGS_FILENAME)
            with mock.patch("os.replace", side_effect=OSError("disk full")):
                with self.assertRaises(OSError):
                    pt.save_project_settings(pt.PluginTabSettings(), target)
            self.assertEqual(os.listdir(d), [])


class CliSynthesisAndValidationTest(unittest.TestCase):
    def test_default_cli_args(self):
        args = pt.build_cli_args(pt.PluginTabSettings(), "a.dsn", "a.ses")
        self.assertEqual(
            args,
            [
                "--input", "a.dsn",
                "--output", "a.ses",
                "--single-verdict",
                "--improvement-gate",
                "--time-limit-s", "300",
                "--strict-sizes",
            ],
        )

    def test_all_eight_tabs_cli_flag_synthesis(self):
        s = _rich_settings()
        args = pt.build_cli_args(s, "in.dsn", "out.ses", pcb_in="in.kicad_pcb", pcb_out="out.kicad_pcb")
        expected_pairs = [
            ("--input", "in.dsn"),
            ("--output", "out.ses"),
            ("--pcb-in", "in.kicad_pcb"),
            ("--pcb-out", "out.kicad_pcb"),
            ("--preset", "high_completeness_portfolio"),
            ("--portfolio", "4"),
            ("--threads", "8"),
            ("--max-iterations", "25"),
            ("--time-limit-s", "180"),
            ("--live-port", "8765"),
            ("--checkpoint", "/work/ckpt.bin"),
            ("--watchdog-s", "60"),
            ("--initial-session", "/work/seed.ses"),
            ("--incremental-scope", "selected_nets"),
            ("--only-nets", "CLK,SDA"),
            ("--only-parts", "U1,U2"),
            ("--reroute-nets", "BUS0"),
            ("--skip-net", "+3V3"),
            ("--skip-net", "GND"),
            ("--no-neckdown-classes", "Power,RF"),
            ("--keep-away", "HV:LV:1200um"),
            ("--layer-cost", "B.Cu=1.25"),
            ("--layer-cost", "In2.Cu=2.5"),
            ("--protect-nets", "USB_D+,USB_D-"),
            ("--obstacle-zones", "Ant_Zone,Keepout_RF"),
            ("--fab-tier", "advanced"),
            ("--fab-escalation", "disclosed_stepdown"),
            ("--neckdown-um", "500"),
            ("--clearance-margin-um", "15.5"),
            ("--diff-mode", "lead-and-follow"),
            ("--diff-impedance-ohm", "100"),
            ("--diff-impedance-tol-pct", "7.5"),
            ("--diff-max-skew-ps", "2.5"),
            ("--diff-max-skew-mm", "0.2"),
            ("--diff-pair", "LVDS_CLK"),
            ("--diff-pair", "USB_D"),
            ("--bga-escape", "dogbone"),
            ("--bga-refs", "U1,U10"),
            ("--qfn-escape", "fan45"),
            ("--qfn-refs", "U3"),
            ("--via-span", "F.Cu:In1.Cu"),
            ("--plane", "GND:In1.Cu"),
            ("--plane", "+3V3:In2.Cu"),
            ("--plane-share", "1500"),
            ("--plane-solid-nets", "GND,PGND"),
            ("--net-current", "+5V=3.5"),
            ("--net-current", "+3V3=1.25"),
            ("--temp-rise-c", "15"),
            ("--stitch-spacing-mm", "4.5"),
            ("--length-group", "auto"),
            ("--length-group", "DDR_DQ:DQ[0-7]:0.5mm"),
            ("--max-drill-mm", "0.45"),
            ("--audit-html", "/work/audit.html"),
            ("--plan", "/work/in.plan.json"),
            ("--save-plan", "/work/out.plan.json"),
            ("--report", "/work/report.json"),
        ]
        for flag, val in expected_pairs:
            matches = [args[i + 1] for i, tok in enumerate(args[:-1]) if tok == flag]
            self.assertIn(val, matches, (flag, val, args))

        for single_flag in (
            "--single-verdict",
            "--improvement-gate",
            "--no-rollback-on-regression",
            "--wide-batch",
            "--parallel-astar",
            "--global-route",
            "--live",
            "--no-incremental",
            "--drop-dangling",
            "--no-diff-return-via-check",
            "--escape-planner",
            "--escape-lanes",
            "--auto-planes",
            "--verify-refill",
            "--recover-starved-thermals",
            "--match-lengths",
            "--time-matching",
            "--audit-impedance",
            "--audit-si",
            "--audit-hygiene",
            "--add-teardrops",
            "--audit-html-selective-color",
            "--verbose",
        ):
            self.assertIn(single_flag, args)
        self.assertNotIn("--strict-sizes", args)

        # False toggles for Auto + return-via-check True branch.
        s2 = pt.PluginTabSettings()
        s2.auto.single_verdict = False
        s2.auto.improvement_gate = False
        s2.differential.enabled = True
        s2.differential.return_via_check = True
        args2 = pt.build_cli_args(s2, "a.dsn", "a.ses")
        self.assertIn("--no-single-verdict", args2)
        self.assertIn("--no-improvement-gate", args2)
        self.assertIn("--diff-return-via-check", args2)

        # Replay command string quoting.
        cmd_str = pt.format_replay_command(s2, "my board.dsn", "my board.ses", threads_override=1)
        self.assertIn("--threads 1", cmd_str)
        self.assertIn("my board.dsn", cmd_str)

    def test_validation_rejects_invalid_inputs(self):
        cases = [
            ("route", "live_port", -1, "live_port"),
            ("route", "live_port", 70000, "live_port"),
            ("route", "live_port", True, "must be an integer"),
            ("route", "portfolio", 0, "portfolio"),
            ("route", "portfolio", 17, "portfolio"),
            ("route", "max_iterations", 0, "max_iterations"),
            ("route", "incremental_scope", "everywhere", "incremental_scope"),
            ("auto", "preset", "turbo", "preset"),
            ("auto", "single_verdict", 1, "must be a boolean"),
            ("rules_advanced", "neckdown_um", -10.0, "neckdown_um"),
            ("rules_advanced", "neckdown_um", float("nan"), "finite"),
            ("rules_advanced", "keep_away", ["MISSING_COLON"], "GROUP_A:GROUP_B"),
            ("rules_advanced", "layer_cost_multipliers", {"F.Cu": 0.0}, "F.Cu"),
            ("rules_advanced", "layer_cost_multipliers", {"": 1.0}, "layer name"),
            ("rules_advanced", "fab_escalation", "disclosed_stepdown", "strict_sizes=False"),
            ("differential", "target_impedance_ohm", -50.0, "target_impedance_ohm"),
            ("differential", "impedance_tolerance_pct", 60.0, "impedance_tolerance_pct"),
            ("fanout", "via_span", "custom", "required when via_span is 'custom'"),
            ("fanout", "via_span_layers", "F.Cu", "TOP_LAYER:BOT_LAYER"),
            ("planes", "plane_share_um", -5.0, "plane_share_um"),
            ("planes", "planes", ["GND_NO_LAYER"], "NET:LAYER"),
            ("planes", "planes", ["GND:"], "non-empty"),
            ("planes", "net_currents", ["+5V"], "NET=AMPS"),
            ("planes", "net_currents", ["=2.0"], "net name"),
            ("planes", "net_currents", ["+5V=abc"], "positive number"),
            ("planes", "net_currents", ["+5V=-1"], "> 0 A"),
            ("planes", "temp_rise_c", 0.0, "temp_rise_c"),
            ("matching_audit", "max_drill_mm", -0.2, "max_drill_mm"),
            ("log_plan", "max_log_lines", 5, "max_log_lines"),
            ("rules_advanced", "neckdown_um", "bad", "must be a number"),
            ("route", "checkpoint", 123, "must be a string"),
            ("route", "only_nets", "NOT_A_LIST", "must be a list"),
            ("route", "only_nets", [""], "non-empty string"),
        ]
        for tab_key, field_name, bad_val, pattern in cases:
            s = pt.PluginTabSettings()
            setattr(getattr(s, tab_key), field_name, bad_val)
            with self.assertRaisesRegex(pt.ValidationError, pattern, msg=(tab_key, field_name, bad_val)):
                s.validate()

        # Path validation in build_cli_args.
        s = pt.PluginTabSettings()
        with self.assertRaisesRegex(pt.ValidationError, "dsn_path"):
            pt.build_cli_args(s, "", "a.ses")
        with self.assertRaisesRegex(pt.ValidationError, "ses_path"):
            pt.build_cli_args(s, "a.dsn", "")
        with self.assertRaisesRegex(pt.ValidationError, "must differ from dsn_path"):
            pt.build_cli_args(s, "same.dsn", "same.dsn")
        with self.assertRaisesRegex(pt.ValidationError, "requires pcb_in"):
            pt.build_cli_args(s, "a.dsn", "a.ses", pcb_out="out.kicad_pcb")
        with self.assertRaisesRegex(pt.ValidationError, "must differ from pcb_in"):
            pt.build_cli_args(s, "a.dsn", "a.ses", pcb_in="b.kicad_pcb", pcb_out="b.kicad_pcb")
        with self.assertRaisesRegex(pt.ValidationError, "PluginTabSettings"):
            pt.build_cli_args({}, "a.dsn", "a.ses")
        with self.assertRaisesRegex(pt.ValidationError, "pcb_in"):
            pt.build_cli_args(s, "a.dsn", "a.ses", pcb_in="  ")
        with self.assertRaisesRegex(pt.ValidationError, "pcb_out"):
            pt.build_cli_args(s, "a.dsn", "a.ses", pcb_in="in.kicad_pcb", pcb_out="  ")


class DeclarativeRoutingPlanTest(unittest.TestCase):
    def test_plan_roundtrip_canonical_bytes_and_1t_vs_nt_replay(self):
        s = _rich_settings()
        plan1 = pt.settings_to_routing_plan(s)
        plan2 = pt.settings_to_routing_plan(s)
        self.assertEqual(plan1["schema_version"], 1)
        self.assertEqual(plan1["kind"], pt.ROUTING_PLAN_KIND)
        self.assertEqual([st["id"] for st in plan1["stages"]], list(pt.PLAN_STAGE_IDS))
        self.assertTrue(all(st["enabled"] for st in plan1["stages"]))

        # Byte-identical across repeated serializations.
        raw1 = pt.serialize_routing_plan(plan1)
        raw2 = pt.serialize_routing_plan(plan2)
        self.assertEqual(raw1.encode("utf-8"), raw2.encode("utf-8"))
        self.assertEqual(pt.plan_sha256(plan1), pt.plan_sha256(plan2))

        # Lossless round-trip back to settings.
        reconstructed = pt.routing_plan_to_settings(plan1)
        self.assertEqual(reconstructed, s)

        # 1t vs Nt replayable: normalized plan is byte-identical regardless of thread count,
        # and CLI synthesis differs only in --threads.
        s_1t = pt.PluginTabSettings.from_dict(s.to_dict())
        s_1t.route.threads = 1
        s_16t = pt.PluginTabSettings.from_dict(s.to_dict())
        s_16t.route.threads = 16
        p_1t = pt.settings_to_routing_plan(s_1t, normalize_threads=True)
        p_16t = pt.settings_to_routing_plan(s_16t, normalize_threads=True)
        self.assertEqual(pt.serialize_routing_plan(p_1t), pt.serialize_routing_plan(p_16t))
        self.assertEqual(pt.plan_sha256(p_1t), pt.plan_sha256(p_16t))

        cli_1t = pt.build_cli_args(pt.routing_plan_to_settings(p_1t), "b.dsn", "b.ses", threads_override=1)
        cli_16t = pt.build_cli_args(pt.routing_plan_to_settings(p_16t), "b.dsn", "b.ses", threads_override=16)
        self.assertEqual([x for i, x in enumerate(cli_1t) if x != "--threads" and (i == 0 or cli_1t[i - 1] != "--threads")],
                         [x for i, x in enumerate(cli_16t) if x != "--threads" and (i == 0 or cli_16t[i - 1] != "--threads")])

    def test_plan_save_load_and_strict_unknown_key_rejection(self):
        with tempfile.TemporaryDirectory() as d:
            plan_file = os.path.join(d, "demo.plan.json")
            plan = pt.settings_to_routing_plan(_rich_settings())
            pt.save_routing_plan(plan, plan_file)
            loaded = pt.load_routing_plan(plan_file)
            self.assertEqual(pt.serialize_routing_plan(loaded), pt.serialize_routing_plan(plan))

            # Refuse overwriting a .kicad_pcb file.
            with self.assertRaisesRegex(pt.ValidationError, "never overwrite a .kicad_pcb"):
                pt.save_routing_plan(plan, os.path.join(d, "demo.kicad_pcb"))

            # Unknown top-level key rejected.
            bad = copy.deepcopy(plan)
            bad["unexpected"] = 123
            with self.assertRaisesRegex(pt.ValidationError, "unknown key\\(s\\): unexpected"):
                pt.routing_plan_to_settings(bad)

            # Unknown gate key rejected.
            bad = copy.deepcopy(plan)
            bad["gates"]["skip_drc"] = True
            with self.assertRaisesRegex(pt.ValidationError, "unknown key\\(s\\): skip_drc"):
                pt.routing_plan_to_settings(bad)

            # Turning off zero_new_drc gate is rejected.
            bad = copy.deepcopy(plan)
            bad["gates"]["zero_new_drc"] = False
            with self.assertRaisesRegex(pt.ValidationError, "zero_new_drc"):
                pt.routing_plan_to_settings(bad)

            # Unknown stage ID / duplicate stage ID / unknown stage option rejected.
            bad = copy.deepcopy(plan)
            bad["stages"].append({"id": "placement", "enabled": True, "options": {}})
            with self.assertRaisesRegex(pt.ValidationError, "must be one of"):
                pt.routing_plan_to_settings(bad)

            bad = copy.deepcopy(plan)
            bad["stages"].append(copy.deepcopy(bad["stages"][0]))
            with self.assertRaisesRegex(pt.ValidationError, "duplicate stage"):
                pt.routing_plan_to_settings(bad)

            bad = copy.deepcopy(plan)
            bad["stages"][0]["options"]["mystery_rule"] = 1
            with self.assertRaisesRegex(pt.ValidationError, "unknown key\\(s\\): mystery_rule"):
                pt.routing_plan_to_settings(bad)

            # Corrupt plan file rejected.
            bad_file = os.path.join(d, "broken.json")
            with open(bad_file, "w", encoding="utf-8") as f:
                f.write("[not an object")
            with self.assertRaisesRegex(pt.ValidationError, "could not read"):
                pt.load_routing_plan(bad_file)

            # Wrong schema_version, kind, non-dict, non-list stages, bad save path, bad settings type.
            with self.assertRaisesRegex(pt.ValidationError, "must be a JSON object"):
                pt.routing_plan_to_settings([])
            with self.assertRaisesRegex(pt.ValidationError, "plan.schema_version"):
                pt.routing_plan_to_settings(dict(plan, schema_version=99))
            with self.assertRaisesRegex(pt.ValidationError, "plan.kind"):
                pt.routing_plan_to_settings(dict(plan, kind="other"))
            with self.assertRaisesRegex(pt.ValidationError, "plan.stages"):
                pt.routing_plan_to_settings(dict(plan, stages="bad"))
            with self.assertRaisesRegex(pt.ValidationError, "PluginTabSettings"):
                pt.settings_to_routing_plan({})
            with self.assertRaisesRegex(pt.ValidationError, "plan path"):
                pt.save_routing_plan(plan, "   ")
            with self.assertRaisesRegex(pt.ValidationError, "unknown stage"):
                pt._stage_enabled(pt.PluginTabSettings(), "unknown_stage")
            with self.assertRaisesRegex(pt.ValidationError, "non-empty string"):
                pt.project_settings_path("")
            with self.assertRaisesRegex(pt.ValidationError, "PluginTabSettings"):
                pt.save_project_settings({}, d)


class RoutePreviewIntegrationTest(unittest.TestCase):
    def test_preview_request_and_single_undo_apply_discard_contract(self):
        with tempfile.TemporaryDirectory() as d:
            proj_dir = os.path.join(d, "proj")
            work_dir = os.path.join(d, "work")
            os.makedirs(proj_dir)
            board_path = os.path.join(proj_dir, "demo.kicad_pcb")
            with open(board_path, "w", encoding="utf-8") as f:
                f.write("(kicad_pcb)\n")

            live = MockLiveBoard(board_path, copper=[{"kind": "track", "net": "A"}])
            s = pt.apply_preset(pt.PluginTabSettings(), "power_plane")
            req = pt.build_preview_request(s, board_path, workdir=work_dir, live=live)

            self.assertEqual(req["board_name"], "demo")
            self.assertEqual(req["action"], "route_unrouted")
            self.assertEqual(req["settings_path"], os.path.join(proj_dir, pt.SETTINGS_FILENAME))
            self.assertIsNotNone(req["pcb_in"])
            self.assertIsNotNone(req["pcb_out"])
            self.assertIn("--auto-planes", req["cli_args"])
            self.assertTrue(req["safety_contract"]["copy_based"])
            self.assertTrue(req["safety_contract"]["single_undo_apply"])
            self.assertFalse(req["preview_options"]["mutate_live_before_apply"])
            self.assertEqual(live.commits, [])  # live board untouched by preview request!

            # Reject workdir == board_dir, bad copy_path, bad settings, empty board_path, default workdir.
            with self.assertRaisesRegex(pt.ValidationError, "must differ from the board"):
                pt.build_preview_request(s, board_path, workdir=proj_dir)
            with self.assertRaisesRegex(pt.ValidationError, "never overwrite the live board"):
                pt.build_preview_request(s, board_path, workdir=work_dir, copy_path=board_path)
            with self.assertRaisesRegex(pt.ValidationError, "PluginTabSettings"):
                pt.build_preview_request({}, board_path)
            with self.assertRaisesRegex(pt.ValidationError, "board_path"):
                pt.build_preview_request(s, "")
            with self.assertRaisesRegex(pt.ValidationError, "workdir"):
                pt.build_preview_request(s, board_path, workdir="  ")
            req_default_dir = pt.build_preview_request(s, board_path)
            self.assertIsNone(req_default_dir["initial_state"])
            self.assertIn("hyperroute-preview-demo", req_default_dir["workdir"])

            # Build real route_preview model + controller and verify Discard leaves board untouched
            # and clean Apply commits in one undo step.
            pads = [
                {"uuid": "p1", "ref": "R1", "pad_number": "1", "x_nm": 0, "y_nm": 0, "layers": ["F.Cu"], "net": "N1"},
                {"uuid": "p2", "ref": "R2", "pad_number": "1", "x_nm": 10000000, "y_nm": 0, "layers": ["F.Cu"], "net": "N1"},
            ]
            t_new = {"kind": "track", "net": "N1", "layer": "F.Cu", "width": 250000, "start": [0, 0], "end": [10000000, 0]}
            before_snap = {"board": "demo", "pads": pads, "pad_groups_by_net": {"N1": [["p1"], ["p2"]]}, "kicad_unconnected": 1, "copper_items": []}
            after_snap = {"board": "demo", "pads": pads, "pad_groups_by_net": {"N1": [["p1", "p2"]]}, "kicad_unconnected": 0, "copper_items": [t_new]}
            changes = {"add": [t_new], "remove": [], "kept": 0, "skipped": []}
            preview = rp.build_route_preview(
                "demo",
                req["action"],
                before_snap,
                after_snap,
                before_drc={"violations": [], "unconnected_items": []},
                after_drc={"violations": [], "unconnected_items": []},
                reviewed_changes=changes,
                board_revision=req["initial_state"]["board_revision"],
            )

            # Discard path leaves live untouched (also tests initial_state=None fallback capture).
            req_no_init = dict(req, initial_state=None)
            ctrl_discard = pt.create_preview_controller(req_no_init, preview, live=live, reviewed_changes=changes)
            self.assertEqual(ctrl_discard.discard()["status"], "discarded")
            self.assertEqual(live.commits, [])

            # Apply path commits once and single undo restores original copper.
            ctrl_apply = pt.create_preview_controller(req, preview, live=live, reviewed_changes=changes)
            res = ctrl_apply.apply()
            self.assertTrue(res["applied"])
            self.assertEqual(len(live.commits), 1)
            self.assertEqual(len(live.copper), 2)
            live.undo()
            self.assertEqual(live.copper, [{"kind": "track", "net": "A"}])


class ControllerLogUiAndPackagingTest(unittest.TestCase):
    def test_rolling_log_buffer(self):
        buf = pt.RollingLogBuffer(max_lines=10)
        for i in range(15):
            buf.append("line-%d" % i)
        self.assertEqual(len(buf.lines()), 10)
        self.assertEqual(buf.lines()[0], "line-5")
        self.assertEqual(buf.dropped_lines, 5)
        self.assertEqual(buf.total_appended, 15)
        self.assertIn("line-14", buf.text())
        buf.resize(12)
        self.assertEqual(buf.max_lines, 12)
        buf.clear()
        self.assertEqual(buf.lines(), [])
        self.assertEqual(buf.dropped_lines, 0)

    def test_controller_operations_and_thin_ui_bindings(self):
        with tempfile.TemporaryDirectory() as d:
            board = os.path.join(d, "b.kicad_pcb")
            open(board, "w", encoding="utf-8").close()
            ctrl = pt.PluginTabsController(board_path=board)
            self.assertEqual(ctrl.select_tab("planes").title, "Planes")
            ctrl.apply_preset("fast_wide_batch")
            self.assertTrue(ctrl.settings.route.wide_batch)
            ctrl.update_field("log_plan", "max_log_lines", 20)
            self.assertEqual(ctrl.log.max_lines, 20)
            with self.assertRaises(pt.ValidationError):
                ctrl.update_field("route", "not_a_field", 1)

            saved_settings = ctrl.save_settings()
            self.assertTrue(os.path.isfile(saved_settings))
            ctrl.load_settings()

            plan_path = os.path.join(d, "p.plan.json")
            ctrl.save_routing_plan(plan_path)
            self.assertIn('"schema_version": 1', ctrl.preview_plan_json())
            ctrl.load_routing_plan(plan_path)
            self.assertIn("--wide-batch", ctrl.replay_cli_args("x.dsn", "x.ses"))
            req = ctrl.build_preview_request(workdir=os.path.join(d, "stage"))
            self.assertEqual(req["board_name"], "b")
            self.assertIn("HyperRoute Plugin Settings", ctrl.format_summary())

            # Headless LogUi binding.
            out = io.StringIO()
            log_ui = hr_ui.LogUi(os.path.join(d, "ui.log"), out)
            self.assertEqual(log_ui.settings_tabs(ctrl), "cancelled")
            self.assertIn("HyperRoute Plugin Settings", out.getvalue())

            # Thin WxUi.settings_tabs binding (Preview + Close paths).
            fake_wx = FakeNotebookWx(click_label="Preview Route")
            self.assertEqual(pt.open_tabs_dialog(ctrl, wx=fake_wx), "preview")
            self.assertEqual(len(fake_wx.pages), 8)
            self.assertEqual(fake_wx.destroyed, 1)

            fake_wx_close = FakeNotebookWx(click_label="Close")
            self.assertEqual(pt.open_tabs_dialog(ctrl, wx=fake_wx_close), "cancelled")

            # Fallback to LogUi when wx cannot be imported.
            with mock.patch.object(hr_ui, "import_wx", return_value=None), \
                    mock.patch.object(hr_ui, "log_path", return_value=os.path.join(d, "fb.log")), \
                    mock.patch("sys.stdout", io.StringIO()):
                self.assertEqual(pt.open_tabs_dialog(ctrl), "cancelled")

    def test_release_zip_packaging_includes_plugin_tabs(self):
        ipc = cz.ipc_sources(ROOT)
        self.assertIn("plugin_tabs.py", ipc)
        expected_win = cz.expected("plugin", "windows-x86_64", cz.plugin_sources(ROOT), ipc)
        self.assertIn("hyperroute_ipc/plugin_tabs.py", expected_win)
        self.assertEqual(
            cz.content_problems(expected_win, "plugin", "windows-x86_64", cz.plugin_sources(ROOT), ipc),
            [],
        )


if __name__ == "__main__":
    unittest.main()
