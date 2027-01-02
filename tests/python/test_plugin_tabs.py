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
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
PLUGIN = os.path.join(ROOT, "kicad_plugin", "hyperroute_ipc")
sys.path.insert(0, os.path.join(ROOT, "tools"))
sys.path.insert(0, PLUGIN)

import check_options as co  # noqa: E402
import check_release_zip as cz  # noqa: E402
import hr_ui  # noqa: E402
import plugin_tabs as pt  # noqa: E402
import route_preview as rp  # noqa: E402


def _cli_cpp_options():
    with open(os.path.join(ROOT, "src", "cli.cpp"), encoding="utf-8") as f:
        return co.parsed_options(f.read())


def _emitted_flags(argv):
    return {tok for tok in argv if tok.startswith("-")}


def _rich_settings():
    """Populate custom values across all 8 parity tabs for round-trip and plan tests."""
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


def _cli_supported_settings():
    """Populate every option currently supported by `src/cli.cpp` across tabs."""
    return pt.PluginTabSettings(
        auto=pt.AutoTabSettings(preset="high_completeness_portfolio"),
        route=pt.RouteTabSettings(
            wide_batch=True,
            parallel_astar=True,
            global_route=True,
            portfolio=4,
            threads=8,
            max_iterations=25,
            time_limit_s=180,
            incremental_scope="selected_nets",
            incremental=False,
            drop_dangling=True,
            only_nets=["CLK", "SDA"],
            only_parts=["U1", "U2"],
            reroute_nets=["BUS0"],
            skip_nets=["GND", "+3V3"],
        ),
        rules_advanced=pt.RulesAdvancedTabSettings(
            neckdown_um=500.0,
            clearance_margin_um=15.5,
        ),
        fanout=pt.FanoutTabSettings(escape_planner=True),
        planes=pt.PlanesTabSettings(
            auto_planes=True,
            planes=["GND:In1.Cu", "+3V3:In2.Cu"],
            plane_share_um=1500.0,
            plane_solid_nets=["GND", "PGND"],
        ),
        log_plan=pt.LogPlanTabSettings(
            report_path="/work/report.json",
            verbose=True,
        ),
    ).validate()


class MockLiveBoard:
    """Minimal read-only / single-undo mock LiveBoard for route_preview integration tests."""

    def __init__(self, board_path, copper=None, *, selection=(set(), set()), editor_pro_rules=None):
        self._path = board_path
        self.copper = list(copper or [])
        self._selection = selection
        self.editor_pro_rules = editor_pro_rules
        self.saved_copies = []
        self.commits = []
        self.undo_stack = []

    def path(self):
        return self._path

    def selection(self):
        return self._selection

    def fingerprint(self):
        return hashlib.sha256(json.dumps(self.copper, sort_keys=True).encode("utf-8")).hexdigest()

    def rules_fingerprint(self):
        return "rules-v1"

    def save_copy(self, path):
        self.saved_copies.append(path)
        os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
        with open(path, "w", encoding="utf-8") as f:
            f.write("(kicad_pcb)\n")
        if self.editor_pro_rules is not None:
            pro_path = os.path.splitext(path)[0] + ".kicad_pro"
            with open(pro_path, "w", encoding="utf-8") as f:
                json.dump(self.editor_pro_rules, f)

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

    def __init__(self, click_label="Preview Route", no_display=None):
        self.click_label = click_label
        self.no_display = no_display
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
        if self.no_display is not None:
            raise self.no_display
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

    def test_default_roundtrip_strict_sizes_and_unlimited_time_budget(self):
        s = pt.PluginTabSettings()
        self.assertTrue(s.rules_advanced.strict_sizes)
        self.assertEqual(s.auto.preset, "standard")
        # Review finding: default saved plans impose no wall-clock cutoff (0 = unlimited).
        self.assertEqual(s.route.time_limit_s, 0)
        d = s.to_dict()
        self.assertEqual(d["schema_version"], 1)
        self.assertEqual(pt.PluginTabSettings.from_dict(d), s)

    def test_custom_roundtrip_all_eight_tabs(self):
        s = _rich_settings()
        d = s.to_dict()
        self.assertEqual(list(d["rules_advanced"]["layer_cost_multipliers"].keys()), ["B.Cu", "In2.Cu"])
        self.assertEqual(pt.PluginTabSettings.from_dict(d), s)

    def test_presets_apply_deterministically_and_only_emit_real_cli_options(self):
        real_opts = _cli_cpp_options()
        base = pt.PluginTabSettings()
        for preset in pt.AUTO_PRESETS:
            configured = pt.apply_preset(base, preset)
            self.assertEqual(pt.unsupported_cli_features(configured), [])
            kw = {"pcb_in": "a.kicad_pcb", "pcb_out": "a.out.kicad_pcb"} if preset == "power_plane" else {}
            argv = pt.build_cli_args(configured, "a.dsn", "a.ses", **kw)
            self.assertTrue(_emitted_flags(argv) <= real_opts, (preset, argv))

        # Review finding: presets must be order-independent (switching from any preset A to B
        # produces the exact same settings as applying B to fresh defaults).
        for a in pt.AUTO_PRESETS:
            after_a = pt.apply_preset(base, a)
            for b in pt.AUTO_PRESETS:
                self.assertEqual(pt.apply_preset(after_a, b), pt.apply_preset(base, b), (a, b))

        fast = pt.apply_preset(base, "fast_wide_batch")
        self.assertFalse(base.route.wide_batch)
        self.assertTrue(fast.route.wide_batch)
        self.assertEqual(fast.route.max_iterations, 20)

        pwr = pt.apply_preset(base, "power_plane")
        self.assertTrue(pwr.planes.auto_planes)
        self.assertTrue(pwr.planes.verify_refill)

        hi = pt.apply_preset(base, "high_completeness_portfolio")
        self.assertEqual(hi.route.portfolio, 4)
        self.assertTrue(hi.route.parallel_astar)
        self.assertTrue(hi.route.global_route)
        self.assertTrue(hi.fanout.escape_planner)

        std = pt.apply_preset(hi, "standard")
        self.assertEqual(std.auto.preset, "standard")
        self.assertEqual(std.route.portfolio, 1)
        self.assertFalse(std.fanout.escape_planner)

        # Switching back to standard clears all preset-controlled fields across tabs.
        dirty = pt.apply_preset(base, "power_plane")
        dirty.planes.starved_thermal_recovery = True
        dirty.planes.stitch_spacing_mm = 5.0
        dirty.planes.verify_refill = False
        dirty.fanout.escape_planner = True
        dirty.fanout.escape_lanes = True
        dirty.auto.single_verdict = True
        dirty.auto.improvement_gate = True
        dirty.auto.rollback_on_regression = True
        reset = pt.apply_preset(dirty, "standard")
        self.assertFalse(reset.planes.auto_planes)
        self.assertFalse(reset.planes.starved_thermal_recovery)
        self.assertEqual(reset.planes.stitch_spacing_mm, 0.0)
        self.assertTrue(reset.planes.verify_refill)
        self.assertFalse(reset.fanout.escape_planner)
        self.assertFalse(reset.fanout.escape_lanes)
        self.assertFalse(reset.auto.single_verdict)
        self.assertFalse(reset.auto.improvement_gate)
        self.assertFalse(reset.auto.rollback_on_regression)
        self.assertEqual(pt.build_cli_args(reset, "a.dsn", "a.ses"), ["--input", "a.dsn", "--output", "a.ses"])
        reset_plan = pt.settings_to_routing_plan(reset)
        stage_by_id = {st["id"]: st["enabled"] for st in reset_plan["stages"]}
        self.assertFalse(stage_by_id["planes"])
        self.assertFalse(stage_by_id["fanout"])


class ProjectSettingsPersistenceTest(unittest.TestCase):
    def test_settings_saved_outside_kicad_pcb_and_loaded_atomically(self):
        with tempfile.TemporaryDirectory() as d:
            board = os.path.join(d, "demo.kicad_pcb")
            original_pcb = "(kicad_pcb (version 20260206))\n"
            with open(board, "w", encoding="utf-8") as f:
                f.write(original_pcb)

            self.assertEqual(pt.load_project_settings(board), pt.PluginTabSettings())

            rich = _rich_settings()
            saved = pt.save_project_settings(rich, board)
            self.assertEqual(saved, os.path.join(d, pt.SETTINGS_FILENAME))
            self.assertTrue(os.path.isfile(saved))
            with open(board, encoding="utf-8") as f:
                self.assertEqual(f.read(), original_pcb)

            self.assertEqual(pt.load_project_settings(board), rich)
            self.assertEqual(pt.load_project_settings(d), rich)
            self.assertEqual(pt.load_project_settings(saved), rich)

            with self.assertRaisesRegex(pt.ValidationError, "never be written into a .kicad_pcb"):
                pt.save_project_settings(rich, board, allow_board_redirect=False)

            # Symlink target resolving to .kicad_pcb is also refused.
            fake_json = os.path.join(d, "alias.json")
            with mock.patch("os.path.realpath", return_value=board):
                with self.assertRaisesRegex(pt.ValidationError, "never resolve to a .kicad_pcb"):
                    pt.save_project_settings(rich, fake_json)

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

            bad_top = pt.PluginTabSettings().to_dict()
            bad_top["mystery_tab"] = {}
            with open(p, "w", encoding="utf-8") as f:
                json.dump(bad_top, f)
            with self.assertRaisesRegex(pt.ValidationError, "unknown key\\(s\\): mystery_tab"):
                pt.load_project_settings(d)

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
    def test_supported_cli_options_subset_of_real_cli_cpp(self):
        real_opts = _cli_cpp_options()
        self.assertTrue(
            pt.SUPPORTED_CLI_OPTIONS <= real_opts,
            "Unsupported options in SUPPORTED_CLI_OPTIONS: %s" % sorted(pt.SUPPORTED_CLI_OPTIONS - real_opts),
        )

    def test_default_cli_args_only_emit_supported_flags_without_wall_clock_limit(self):
        real_opts = _cli_cpp_options()
        args = pt.build_cli_args(pt.PluginTabSettings(), "a.dsn", "a.ses")
        self.assertEqual(args, ["--input", "a.dsn", "--output", "a.ses"])
        self.assertTrue(_emitted_flags(args) <= real_opts)
        for forbidden in ("--single-verdict", "--improvement-gate", "--strict-sizes", "--time-limit-s"):
            self.assertNotIn(forbidden, args)

    def test_supported_settings_cli_synthesis_and_unsupported_rejection(self):
        real_opts = _cli_cpp_options()
        s = _cli_supported_settings()
        args = pt.build_cli_args(s, "in.dsn", "out.ses", pcb_in="in.kicad_pcb", pcb_out="out.kicad_pcb")
        self.assertTrue(_emitted_flags(args) <= real_opts, sorted(_emitted_flags(args) - real_opts))
        expected_pairs = [
            ("--input", "in.dsn"),
            ("--output", "out.ses"),
            ("--pcb-in", "in.kicad_pcb"),
            ("--pcb-out", "out.kicad_pcb"),
            ("--portfolio", "4"),
            ("--threads", "8"),
            ("--max-iterations", "25"),
            ("--time-limit-s", "180"),
            ("--only-nets", "CLK,SDA"),
            ("--only-parts", "U1,U2"),
            ("--reroute-nets", "BUS0"),
            ("--skip-net", "+3V3"),
            ("--skip-net", "GND"),
            ("--neckdown-um", "500"),
            ("--clearance-margin-um", "15.5"),
            ("--plane", "GND:In1.Cu"),
            ("--plane", "+3V3:In2.Cu"),
            ("--plane-share", "1500"),
            ("--plane-solid-nets", "GND,PGND"),
            ("--report", "/work/report.json"),
        ]
        for flag, val in expected_pairs:
            matches = [args[i + 1] for i, tok in enumerate(args[:-1]) if tok == flag]
            self.assertIn(val, matches, (flag, val, args))
        for single_flag in (
            "--wide-batch",
            "--parallel-astar",
            "--global-route",
            "--no-incremental",
            "--drop-dangling",
            "--escape-planner",
            "--auto-planes",
            "--verbose",
        ):
            self.assertIn(single_flag, args)

        # Unimplemented parity options raise ValidationError by default, and when
        # allow_unsupported=True is explicitly requested, still emit ONLY real cli.cpp flags.
        rich = _rich_settings()
        missing = pt.unsupported_cli_features(rich)
        self.assertIn("differential.enabled", missing)
        self.assertIn("rules_advanced.protect_nets", missing)
        self.assertIn("fanout.via_span", missing)
        self.assertIn("matching_audit.match_lengths", missing)
        # Newly wired options are no longer reported as unsupported!
        for now_wired in (
            "route.live",
            "route.live_port",
            "route.checkpoint",
            "route.watchdog_s",
            "route.initial_session",
            "rules_advanced.keep_away",
            "rules_advanced.layer_cost_multipliers",
            "rules_advanced.no_neckdown_classes",
            "fanout.escape_lanes",
            "planes.net_currents",
            "planes.temp_rise_c",
            "planes.stitch_spacing_mm",
            "matching_audit.impedance_audit",
            "matching_audit.add_teardrops",
            "matching_audit.max_drill_mm",
            "matching_audit.html_audit_report",
            "log_plan.plan_path",
            "log_plan.save_plan_path",
        ):
            self.assertNotIn(now_wired, missing)
        with self.assertRaisesRegex(pt.ValidationError, "not yet supported by hyperroute CLI"):
            pt.build_cli_args(rich, "in.dsn", "out.ses", pcb_in="in.kicad_pcb", pcb_out="out.kicad_pcb")
        subset = pt.build_cli_args(
            rich, "in.dsn", "out.ses", pcb_in="in.kicad_pcb", pcb_out="out.kicad_pcb", allow_unsupported=True
        )
        self.assertTrue(_emitted_flags(subset) <= real_opts)
        for expected_tok in (
            "--plan",
            "--save-plan",
            "--live-port",
            "--checkpoint",
            "--watchdog-s",
            "--initial-session",
            "--fab-tier",
            "--no-neckdown-classes",
            "--keep-away",
            "--layer-cost",
            "--obstacle-zones",
            "--escape-lanes",
            "--net-current",
            "--temp-rise-c",
            "--stitch-spacing-mm",
            "--audit-board",
            "--report-html",
            "--add-teardrops",
            "--max-drill-mm",
        ):
            self.assertIn(expected_tok, subset)
        # Normalized keep-away um -> mm and net-current NET=AMPS -> NET:AMPSA.
        self.assertIn("HV:LV:1.2", subset)
        self.assertIn("CLK:ANALOG:0.5", subset)
        self.assertIn("+5V:3.5A", subset)

        # Enabled orchestrator gates (single_verdict, improvement_gate, rollback_on_regression)
        # now emit --autoroute cleanly!
        for gate_field in ("single_verdict", "improvement_gate", "rollback_on_regression"):
            s_gate = pt.PluginTabSettings()
            setattr(s_gate.auto, gate_field, True)
            self.assertEqual(pt.unsupported_cli_features(s_gate), [])
            gate_args = pt.build_cli_args(s_gate, "a.dsn", "a.ses")
            self.assertIn("--autoroute", gate_args)
            self.assertTrue(_emitted_flags(gate_args) <= real_opts)

        # Review finding: disabled or omitted route stage is reported as unsupported so strict
        # CLI synthesis does not silently fall back to whole-board routing.
        s_noroute = pt.PluginTabSettings()
        s_noroute.log_plan.stage_enabled["route"] = False
        self.assertIn("route.disabled", pt.unsupported_cli_features(s_noroute))
        with self.assertRaisesRegex(pt.ValidationError, "route\\.disabled"):
            pt.build_cli_args(s_noroute, "a.dsn", "a.ses")

        s_omitted = pt.PluginTabSettings()
        s_omitted.log_plan.stage_order = ["rules", "fanout"]
        self.assertIn("route.disabled", pt.unsupported_cli_features(s_omitted))
        with self.assertRaisesRegex(pt.ValidationError, "route\\.disabled"):
            pt.build_cli_args(s_omitted, "a.dsn", "a.ses")

        # Review finding: plane generation requires both pcb_in and pcb_out so zones are not lost.
        s_planes = pt.apply_preset(pt.PluginTabSettings(), "power_plane")
        with self.assertRaisesRegex(pt.ValidationError, "requires both pcb_in and pcb_out"):
            pt.build_cli_args(s_planes, "a.dsn", "a.ses")
        with self.assertRaisesRegex(pt.ValidationError, "requires both pcb_in and pcb_out"):
            pt.build_cli_args(s_planes, "a.dsn", "a.ses", pcb_in="a.kicad_pcb")
        p_args = pt.build_cli_args(s_planes, "a.dsn", "a.ses", pcb_in="a.kicad_pcb", pcb_out="a.out.kicad_pcb")
        self.assertIn("--auto-planes", p_args)
        self.assertIn("--pcb-out", p_args)

    def test_wide_batch_with_default_40_iterations_emits_explicit_max_iterations(self):
        # Review finding: src/cli.cpp defaults --wide-batch to 20 passes when --max-iterations is omitted.
        s = pt.PluginTabSettings()
        s.route.wide_batch = True
        self.assertEqual(s.route.max_iterations, 40)
        args = pt.build_cli_args(s, "a.dsn", "a.ses")
        self.assertIn("--wide-batch", args)
        idx = args.index("--max-iterations")
        self.assertEqual(args[idx + 1], "40")

    def test_fmt_num_preserves_full_float_precision_in_cli(self):
        # Follow-up review #2: avoid 6-significant-digit %g truncation on CLI values.
        for val, want in ((1000.125, "1000.125"), (1234567.5, "1234567.5"), (15.5, "15.5"), (0.0, "0"), (500.0, "500")):
            formatted = pt._fmt_num(val)
            self.assertEqual(formatted, want)
            self.assertEqual(float(formatted), val)

        s = pt.PluginTabSettings()
        s.rules_advanced.neckdown_um = 1000.125
        s.planes.auto_planes = True
        s.planes.plane_share_um = 1234567.5
        args = pt.build_cli_args(s, "a.dsn", "a.ses", pcb_in="a.kicad_pcb", pcb_out="a.out.kicad_pcb")
        self.assertEqual(args[args.index("--neckdown-um") + 1], "1000.125")
        self.assertEqual(args[args.index("--plane-share") + 1], "1234567.5")

    def test_fanout_off_modes_emit_no_escape_planner_or_reject_partial_opt_out(self):
        # Follow-up review #4: bga/qfn "off" must not silently produce the same CLI as default "auto".
        real_opts = _cli_cpp_options()
        default_args = pt.build_cli_args(pt.PluginTabSettings(), "a.dsn", "a.ses")
        self.assertNotIn("--no-escape-planner", default_args)

        s_off = pt.PluginTabSettings()
        s_off.fanout.bga_escape_mode = "off"
        s_off.fanout.qfn_escape_mode = "off"
        self.assertEqual(pt.unsupported_cli_features(s_off), [])
        off_args = pt.build_cli_args(s_off, "a.dsn", "a.ses")
        self.assertIn("--no-escape-planner", off_args)
        self.assertTrue(_emitted_flags(off_args) <= real_opts)

        # Partial opt-out or escape_planner=True + bga="off" cannot be silently dropped.
        s_partial = pt.PluginTabSettings()
        s_partial.fanout.bga_escape_mode = "off"
        self.assertIn("fanout.bga_escape", pt.unsupported_cli_features(s_partial))
        with self.assertRaisesRegex(pt.ValidationError, "fanout.bga_escape"):
            pt.build_cli_args(s_partial, "a.dsn", "a.ses")

        s_conflict = pt.PluginTabSettings()
        s_conflict.fanout.escape_planner = True
        s_conflict.fanout.bga_escape_mode = "off"
        s_conflict.fanout.qfn_escape_mode = "off"
        self.assertIn("fanout.bga_escape", pt.unsupported_cli_features(s_conflict))
        with self.assertRaisesRegex(pt.ValidationError, "fanout.bga_escape"):
            pt.build_cli_args(s_conflict, "a.dsn", "a.ses")

    def test_selectors_with_commas_or_leading_at_use_selector_file_or_reject(self):
        # Review finding: comma-joined selectors split "A,B" and misread "@net" as a file path.
        for field_name, flag, bad_names in (
            ("only_nets", "--only-nets", ["A,B", "CLK"]),
            ("only_parts", "--only-parts", ["@U1", "R1"]),
            ("reroute_nets", "--reroute-nets", ["NET,1", "@NET2"]),
            ("plane_solid_nets", "--plane-solid-nets", ["GND,A", "@PGND"]),
        ):
            s = pt.PluginTabSettings()
            kw = {}
            if field_name == "plane_solid_nets":
                s.planes.auto_planes = True
                s.planes.plane_solid_nets = list(bad_names)
                kw = {"pcb_in": "a.kicad_pcb", "pcb_out": "a.out.kicad_pcb"}
            else:
                setattr(s.route, field_name, list(bad_names))

            with self.assertRaisesRegex(pt.ValidationError, "requires? selector_dir|selector_dir"):
                pt.build_cli_args(s, "a.dsn", "a.ses", **kw)

            with tempfile.TemporaryDirectory() as d:
                args = pt.build_cli_args(s, "a.dsn", "a.ses", selector_dir=d, **kw)
                idx = args.index(flag)
                token = args[idx + 1]
                self.assertTrue(token.startswith("@"), token)
                with open(token[1:], encoding="utf-8") as f:
                    self.assertEqual(f.read().splitlines(), sorted(bad_names))

        # Review finding: selector write uses atomic temp+replace so a pre-existing hardlink
        # in a reused workspace cannot truncate the linked live board file.
        with tempfile.TemporaryDirectory() as d:
            live_sentinel = os.path.join(d, "live.kicad_pcb")
            with open(live_sentinel, "w", encoding="utf-8") as f:
                f.write("LIVE_BOARD_SENTINEL\n")
            sel_dir = os.path.join(d, "stage")
            os.makedirs(sel_dir)
            preexisting = os.path.join(sel_dir, "only_nets.txt")
            os.link(live_sentinel, preexisting)
            s_hl = pt.PluginTabSettings()
            s_hl.route.only_nets = ["A,B", "CLK"]
            pt.build_cli_args(s_hl, "a.dsn", "a.ses", selector_dir=sel_dir)
            with open(live_sentinel, encoding="utf-8") as f:
                self.assertEqual(f.read(), "LIVE_BOARD_SENTINEL\n")
            with open(preexisting, encoding="utf-8") as f:
                self.assertEqual(f.read().splitlines(), ["A,B", "CLK"])

        # Newlines inside a selector name are rejected outright.
        s = pt.PluginTabSettings()
        s.route.only_nets = ["A\nB"]
        with self.assertRaisesRegex(pt.ValidationError, "newline"):
            s.validate()

    def test_format_replay_command_explicit_shell_quoting(self):
        s = pt.PluginTabSettings()
        s.route.threads = 1
        router = r"C:\Program Files\HyperRoute\hyperroute.exe"
        dsn = "my's board.dsn"
        ses = "my's board.ses"

        posix_cmd = pt.format_replay_command(s, dsn, ses, router=router, shell="posix")
        self.assertIn("--threads 1", posix_cmd)
        self.assertIn("'my'\"'\"'s board.dsn'", posix_cmd)

        cmd_cmd = pt.format_replay_command(s, dsn, ses, router=router, shell="cmd")
        self.assertTrue(cmd_cmd.startswith('"C:\\Program Files\\HyperRoute\\hyperroute.exe"'))
        self.assertIn('"my\'s board.dsn"', cmd_cmd)

        ps_cmd = pt.format_replay_command(s, dsn, ses, router=router, shell="powershell")
        self.assertTrue(ps_cmd.startswith("& 'C:\\Program Files\\HyperRoute\\hyperroute.exe' "))
        self.assertIn("'my''s board.dsn'", ps_cmd)

        # Review finding: cmd.exe rejects shell metacharacters (&, %, |, <, >, ^, !, (), ").
        for unsafe_dsn in ("A&B.dsn", "%TEMP%\\b.dsn", "a|b.dsn", "a^b.dsn"):
            with self.assertRaisesRegex(pt.ValidationError, "cmd.exe replay cannot safely encode"):
                pt.format_replay_command(s, unsafe_dsn, ses, shell="cmd")
            # PowerShell and POSIX quote those tokens safely.
            self.assertIn(unsafe_dsn, pt.format_replay_command(s, unsafe_dsn, ses, shell="powershell"))

        with self.assertRaisesRegex(pt.ValidationError, "shell"):
            pt.format_replay_command(s, dsn, ses, shell="fish")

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
            ("rules_advanced", "neckdown_um", "bad", "must be a number"),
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
            ("planes", "planes", ["A,B:In1.Cu"], "comma-containing --plane"),
            ("planes", "net_currents", ["+5V"], "NET=AMPS"),
            ("planes", "net_currents", ["=2.0"], "net name"),
            ("planes", "net_currents", ["+5V=abc"], "positive number"),
            ("planes", "net_currents", ["+5V=-1"], "> 0 A"),
            ("planes", "temp_rise_c", 0.0, "temp_rise_c"),
            ("matching_audit", "max_drill_mm", -0.2, "max_drill_mm"),
            ("log_plan", "max_log_lines", 5, "max_log_lines"),
            ("log_plan", "stage_order", [], "non-empty list"),
            ("log_plan", "stage_order", ["route", "route"], "duplicate stage"),
            ("route", "checkpoint", 123, "must be a string"),
            ("route", "only_nets", "NOT_A_LIST", "must be a list"),
            ("route", "only_nets", [""], "non-empty string"),
        ]
        for tab_key, field_name, bad_val, pattern in cases:
            s = pt.PluginTabSettings()
            setattr(getattr(s, tab_key), field_name, bad_val)
            with self.assertRaisesRegex(pt.ValidationError, pattern, msg=(tab_key, field_name, bad_val)):
                s.validate()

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
        with self.assertRaisesRegex(pt.ValidationError, "PluginTabSettings"):
            pt.unsupported_cli_features({})
        with self.assertRaisesRegex(pt.ValidationError, "pcb_in"):
            pt.build_cli_args(s, "a.dsn", "a.ses", pcb_in="  ")
        with self.assertRaisesRegex(pt.ValidationError, "pcb_out"):
            pt.build_cli_args(s, "a.dsn", "a.ses", pcb_in="in.kicad_pcb", pcb_out="  ")

        # report_path aliasing dsn_path or pcb_in rejected.
        s_rep = pt.PluginTabSettings()
        s_rep.log_plan.report_path = "a.dsn"
        with self.assertRaisesRegex(pt.ValidationError, "must differ from dsn_path"):
            pt.build_cli_args(s_rep, "a.dsn", "a.ses")
        s_rep.log_plan.report_path = "in.kicad_pcb"
        with self.assertRaisesRegex(pt.ValidationError, "must differ from pcb_in"):
            pt.build_cli_args(s_rep, "a.dsn", "a.ses", pcb_in="in.kicad_pcb")

        # Unconstrained selected_nets / selected_parts rejected directly in build_cli_args.
        s_sel = pt.PluginTabSettings()
        s_sel.route.incremental_scope = "selected_nets"
        with self.assertRaisesRegex(pt.ValidationError, "selected_nets scope requires non-empty only_nets"):
            pt.build_cli_args(s_sel, "a.dsn", "a.ses")
        s_sel.route.incremental_scope = "selected_parts"
        with self.assertRaisesRegex(pt.ValidationError, "selected_parts scope requires non-empty only_parts"):
            pt.build_cli_args(s_sel, "a.dsn", "a.ses")

    def test_parity_sync_emits_all_supported_cli_flags_and_helpers(self):
        real_opts = _cli_cpp_options()
        self.assertTrue(pt.SUPPORTED_CLI_OPTIONS <= real_opts)

        # Verify every newly wired routing/audit/plan/bus/fanout option emits real cli.cpp flags.
        s = pt.PluginTabSettings(
            auto=pt.AutoTabSettings(single_verdict=True, improvement_gate=True, rollback_on_regression=True),
            route=pt.RouteTabSettings(
                live=True,
                checkpoint="/tmp/ckpt",
                watchdog_s=45,
                initial_session="/tmp/seed.ses",
            ),
            rules_advanced=pt.RulesAdvancedTabSettings(
                strict_sizes=True,
                no_neckdown_classes=["RF*"],
                keep_away=["class:HV:class:LV:1.5", "net:SW:net:FB:0.8:2.5:15.0"],
                layer_cost_multipliers={"In1.Cu": 3.0},
                obstacle_zones=["Keepout"],
            ),
            fanout=pt.FanoutTabSettings(
                escape_lanes=True,
                qfn_escape_mode="under_pad",
                via_span="blind",
            ),
            planes=pt.PlanesTabSettings(
                auto_planes=True,
                net_currents=["+5V=2.5"],
                temp_rise_c=15.0,
                stitch_spacing_mm=5.0,
            ),
            matching_audit=pt.MatchingAuditTabSettings(
                impedance_audit=True,
                add_teardrops=True,
                max_drill_mm=6.0,
                html_audit_report="/tmp/audit.html",
            ),
            log_plan=pt.LogPlanTabSettings(
                save_plan_path="/tmp/saved.plan.json",
                report_path="/tmp/report.json",
                verbose=True,
            ),
        ).validate()
        self.assertEqual(pt.unsupported_cli_features(s), [])
        argv = pt.build_cli_args(
            s,
            "b.dsn",
            "b.ses",
            pcb_in="b.kicad_pcb",
            pcb_out="b.out.kicad_pcb",
            net_layers=["CLK*:F.Cu,B.Cu"],
            bus_corridors=True,
            guide_layers=["User.Drawings"],
            guide_mode="hard",
            audit_json="/tmp/audit.json",
            repair_hygiene=True,
            plan_report="/tmp/plan-report.json",
            strict_sizes_explicit=True,
        )
        self.assertTrue(_emitted_flags(argv) <= real_opts, sorted(_emitted_flags(argv) - real_opts))
        for tok in (
            "--autoroute",
            "--save-plan",
            "--plan-report",
            "--live",
            "--checkpoint",
            "--watchdog-s",
            "--initial-session",
            "--bus-corridors",
            "--guide-layer",
            "--guide-mode",
            "--strict-sizes",
            "--no-neckdown-classes",
            "--keep-away",
            "--layer-cost",
            "--net-layers",
            "--obstacle-zones",
            "--escape-lanes",
            "--qfn-escape",
            "--allow-partial-vias",
            "--auto-planes",
            "--net-current",
            "--temp-rise-c",
            "--stitch-spacing-mm",
            "--audit-board",
            "--audit-json",
            "--report-html",
            "--add-teardrops",
            "--repair-hygiene",
            "--max-drill-mm",
            "--report",
            "--verbose",
        ):
            self.assertIn(tok, argv)

        # Standalone placement helper (Item 49).
        place_argv = pt.build_place_cli_args(
            "b.kicad_pcb",
            mode="missing",
            pcb_out="b.placed.kicad_pcb",
            floorplan="fp.json",
            place_rounds=6,
            place_report="place.json",
            threads=4,
            auto_planes=True,
        )
        self.assertTrue(_emitted_flags(place_argv) <= real_opts)
        for tok in ("--pcb-in", "--place", "--floorplan", "--place-rounds", "--pcb-out", "--place-report"):
            self.assertIn(tok, place_argv)
        with self.assertRaisesRegex(pt.ValidationError, "mode='off'"):
            pt.build_place_cli_args("b.kicad_pcb", mode="off", floorplan="fp.json")
        with self.assertRaisesRegex(pt.ValidationError, "must differ from pcb_in"):
            pt.build_place_cli_args("b.kicad_pcb", pcb_out="b.kicad_pcb")

        # Standalone match-lengths helper (Item 69).
        ml_argv = pt.build_match_lengths_cli_args(
            "b.kicad_pcb",
            output="b.tuned.kicad_pcb",
            time_matching=True,
            length_groups=["auto"],
            length_report="len.json",
        )
        self.assertTrue(_emitted_flags(ml_argv) <= real_opts)
        for tok in ("--match-lengths", "--output", "--time-matching", "--length-group", "--length-report"):
            self.assertIn(tok, ml_argv)
        with self.assertRaisesRegex(pt.ValidationError, "must differ from pcb_in"):
            pt.build_match_lengths_cli_args("b.kicad_pcb", output="b.kicad_pcb")

        # Missing pcb_in/pcb_out guards for newly wired flags.
        with self.assertRaisesRegex(pt.ValidationError, "--guide-layer requires pcb_in"):
            pt.build_cli_args(pt.PluginTabSettings(), "a.dsn", "a.ses", guide_layers=["User.Drawings"])
        with self.assertRaisesRegex(pt.ValidationError, "--plan-report requires"):
            pt.build_cli_args(pt.PluginTabSettings(), "a.dsn", "a.ses", plan_report="pr.json")
        with self.assertRaisesRegex(pt.ValidationError, "--add-teardrops and --repair-hygiene"):
            pt.build_cli_args(pt.PluginTabSettings(), "a.dsn", "a.ses", repair_hygiene=True)
        with self.assertRaisesRegex(pt.ValidationError, "board audit"):
            pt.build_cli_args(pt.PluginTabSettings(), "a.dsn", "a.ses", audit_json="a.json")

        # Edge-case validation & alias guards for keep-away, unsupported ranges, and helpers.
        for bad_ka in ("HV:LV", "class::LV:1.0", "HV:LV:abc", "HV:LV:0", "HV:LV:0:0:0", "HV:LV:1:2:bad", "HV:LV:1:2:-1"):
            with self.assertRaises(pt.ValidationError, msg=bad_ka):
                pt._format_keep_away_cli(bad_ka, "keep_away")
        self.assertEqual(pt._format_keep_away_cli("HV:LV:1.5mm", "k"), "HV:LV:1.5")

        s_edge = pt.PluginTabSettings()
        s_edge.rules_advanced.strict_sizes = False
        s_edge.rules_advanced.fab_tier = "none"
        self.assertIn("rules_advanced.strict_sizes=False", pt.unsupported_cli_features(s_edge))
        s_edge.rules_advanced.fab_tier = "auto"
        self.assertIn("rules_advanced.fab_tier", pt.unsupported_cli_features(s_edge))
        s_edge.rules_advanced.strict_sizes = True
        s_edge.rules_advanced.fab_tier = "standard"
        self.assertIn("rules_advanced.fab_tier", pt.unsupported_cli_features(s_edge))
        s_edge = pt.PluginTabSettings()
        s_edge.planes.temp_rise_c = 150.0
        s_edge.planes.stitch_spacing_mm = 0.2
        u = pt.unsupported_cli_features(s_edge)
        self.assertIn("planes.temp_rise_c", u)
        self.assertIn("planes.stitch_spacing_mm", u)

        s_alias = pt.PluginTabSettings()
        s_alias.log_plan.save_plan_path = "a.dsn"
        with self.assertRaisesRegex(pt.ValidationError, "must differ from dsn_path"):
            pt.build_cli_args(s_alias, "a.dsn", "a.ses")
        s_alias.log_plan.save_plan_path = "in.kicad_pcb"
        with self.assertRaisesRegex(pt.ValidationError, "must differ from pcb_in"):
            pt.build_cli_args(s_alias, "a.dsn", "a.ses", pcb_in="in.kicad_pcb")
        s_alias.log_plan.plan_path = "p.json"
        s_alias.log_plan.save_plan_path = "p.json"
        with self.assertRaisesRegex(pt.ValidationError, "must differ from log_plan.plan_path"):
            pt.build_cli_args(s_alias, "a.dsn", "a.ses")
        with self.assertRaisesRegex(pt.ValidationError, "must differ from dsn_path"):
            pt.build_cli_args(pt.PluginTabSettings(), "a.dsn", "a.ses", pcb_in="in.kicad_pcb", audit_json="a.dsn")
        with self.assertRaisesRegex(pt.ValidationError, "must differ from pcb_in"):
            pt.build_cli_args(pt.PluginTabSettings(), "a.dsn", "a.ses", pcb_in="in.kicad_pcb", audit_json="in.kicad_pcb")

        with self.assertRaises(pt.ValidationError):
            pt.build_place_cli_args("")
        with self.assertRaises(pt.ValidationError):
            pt.build_place_cli_args("b.kicad_pcb", place_report="b.kicad_pcb")
        with self.assertRaises(pt.ValidationError):
            pt.build_place_cli_args("b.kicad_pcb", floorplan="fp.json", pcb_out="fp.json")
        with self.assertRaises(pt.ValidationError):
            pt.build_place_cli_args("b.kicad_pcb", floorplan="fp.json", place_report="fp.json")
        with self.assertRaises(pt.ValidationError):
            pt.build_place_cli_args("b.kicad_pcb", pcb_out="o.kicad_pcb", place_report="o.kicad_pcb")
        with self.assertRaises(pt.ValidationError):
            pt.build_match_lengths_cli_args("")
        with self.assertRaises(pt.ValidationError):
            pt.build_match_lengths_cli_args("b.kicad_pcb", length_report="b.kicad_pcb")
        with self.assertRaises(pt.ValidationError):
            pt.build_match_lengths_cli_args("b.kicad_pcb", output="o.kicad_pcb", length_report="o.kicad_pcb")


class DeclarativeRoutingPlanTest(unittest.TestCase):
    @unittest.skipUnless(os.environ.get("KR_ROUTER"), "set KR_ROUTER to run the native plan integration test")
    def test_native_plan_cli_delay(self):
        import subprocess
        from pathlib import Path

        # Synthetic 16 mm clock on a two-layer board. The physical stack
        # exceeds 100 ps, whereas the nominal length fallback would pass.
        dsn = """(pcb test.dsn (resolution um 10) (unit um)
(structure (layer F.Cu (type signal) (property (index 0))) (layer B.Cu (type signal) (property (index 1)))
(boundary (path pcb 0 0 0 20000 0 20000 10000 0 10000 0 0))
(via V) (rule (width 250) (clearance 200)))
(placement (component SMD1 (place S 2000 5000 front 0) (place A 18000 5000 front 0)))
(library (image SMD1 (pin P 1 0 0))
(padstack P (shape (rect F.Cu -400 -500 400 500)) (attach off))
(padstack V (shape (circle F.Cu 600)) (shape (circle B.Cu 600)) (attach off)))
(network (net CLK (pins S-1 A-1))) (wiring))"""
        pcb = '''(kicad_pcb (version 20240108) (generator test)
(layers (0 "F.Cu" signal) (31 "B.Cu" signal))
(setup (stackup (layer "F.Cu" (type "copper") (thickness 0.035))
(layer "dielectric 1" (type "core") (thickness 0.2) (epsilon_r 6))
(layer "B.Cu" (type "copper") (thickness 0.035)))))'''
        router = os.environ["KR_ROUTER"]
        with tempfile.TemporaryDirectory() as d, mock.patch.dict(os.environ, HYPERROUTE=router):
            board = Path(d, "path.kicad_pcb")
            board.write_text(pcb, encoding="utf-8")
            ctrl = pt.PluginTabsController(board_path=str(board))
            plan = {"schema_version": 1, "stages": [{"stage": "route"}, {"stage": "verify"}]}
            for name in ("native_plain", "native_limit"):
                if name == "native_limit":
                    plan["pin_constraints"] = [{"net": "CLK", "topology": "chain", "order": ["S", "A"],
                                                "delays": [{"from": "S", "to": "A", "min_ps": 0, "max_ps": 100}]}]
                src = Path(d, name + ".json")
                src.write_text(json.dumps(plan), encoding="utf-8")
                ctrl.load_routing_plan(str(src))
                stage = Path(d, name)
                req = ctrl.build_preview_request(workdir=str(stage))
                Path(req["dsn_path"]).write_text(dsn, encoding="utf-8")
                shutil.copyfile(board, req["copy_board_path"])
                replay = ctrl.replay_cli_args(req["dsn_path"], str(stage / "replay.ses"), selector_dir=str(stage))
                src.write_text('{"schema_version":1,"stages":[{"stage":"bad"}]}', encoding="utf-8")
                with self.assertRaisesRegex(pt.ValidationError, "unknown stage"):
                    ctrl.build_preview_request(workdir=str(stage))
                with self.assertRaisesRegex(pt.ValidationError, "unknown stage"):
                    ctrl.replay_cli_args(req["dsn_path"], str(stage / "bad.ses"), selector_dir=str(stage))
                for action, args in (("preview", req["cli_args"]), ("replay", replay)):
                    with self.subTest(name=name, action=action):
                        report = stage / (action + ".json")
                        run = subprocess.run([router, *args, "--plan-report", str(report)], capture_output=True)
                        self.assertEqual(run.returncode, 0 if name == "native_plain" else 2, run.stderr)
                        result = json.loads(report.read_text(encoding="utf-8"))
                        if name == "native_plain":
                            self.assertFalse(result.get("pin_audits"))
                        else:
                            audit, = result["pin_audits"]
                            self.assertEqual(audit["delay_model"], "physical_stackup")
                            self.assertAlmostEqual(audit["delays"][0]["ps"], 102.616718496, places=6)
                            self.assertIn("delay outside window", audit["violations"][0])
                            self.assertFalse(result["pin_delay_warnings"])

    def test_native_plan_validation_errors(self):
        import kicad_roundtrip as rt

        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, "input.json")
            with open(path, "w", encoding="utf-8") as f:
                f.write('{"schema_version":1,"stages":[{"stage":"route","stage":"verify"}]}')
            with self.assertRaisesRegex(pt.ValidationError, "duplicate key"):
                pt.load_routing_plan(path)
            with open(path, "w", encoding="utf-8") as f:
                f.write('{"schema_version":1,"stages":[{"stage":"verify"}]}')
            with mock.patch.object(rt, "find_router", return_value=None):
                with self.assertRaisesRegex(pt.ValidationError, "HYPERROUTE"):
                    pt.load_routing_plan(path)
            with mock.patch.object(rt, "find_router", return_value="hyperroute"), \
                    mock.patch.object(rt, "run_hidden", side_effect=OSError("cannot start router")):
                with self.assertRaisesRegex(pt.ValidationError, "cannot start router"):
                    pt.load_routing_plan(path)

    def test_native_plan_preview_replay_and_snapshot(self):
        import kicad_roundtrip as rt

        plain = {"schema_version": 1, "stages": [{"stage": "route"}, {"stage": "verify"}]}
        rule = {"net": "CLK", "topology": "chain", "order": ["S", "A"],
                "delays": [{"from": "S", "to": "A", "min_ps": 0, "max_ps": 100}]}
        limit = dict(plain, pin_constraints=[rule])
        options = dict(limit, kind="hyperroute_pipeline_plan", stages=[
            {"stage": "route", "id": "first", "params": {"threads": 3, "max_iterations": 11}},
            {"stage": "verify"}])

        with tempfile.TemporaryDirectory() as d, \
                mock.patch.object(rt, "find_router", return_value="hyperroute"), \
                mock.patch.object(rt, "run_hidden", return_value=mock.Mock(returncode=0)) as validate:
            board = os.path.join(d, "path.kicad_pcb")
            open(board, "w", encoding="utf-8").close()
            ctrl = pt.PluginTabsController(board_path=board)
            for name, doc in (("native_plain", plain), ("native_limit", limit), ("options", options)):
                with self.subTest(name=name):
                    path = os.path.join(d, name + ".json")
                    with open(path, "w", encoding="utf-8") as f:
                        json.dump(doc, f)
                    ctrl.settings.log_plan.plan_path = path
                    stage = os.path.join(d, name)
                    req = ctrl.build_preview_request(workdir=stage)
                    replay = ctrl.replay_cli_args("a.dsn", "a.ses", selector_dir=stage)
                    self.assertEqual(req["routing_plan"], doc)
                    self.assertEqual(json.loads(ctrl.preview_plan_json()), doc)
                    self.assertIn("verify", ctrl.format_summary())
                    self.assertEqual(ctrl.to_routing_plan(normalize_threads=True), doc)
                    self.assertIn(req["plan_sha256"], pt.format_replay_command(
                        ctrl.settings, "a.dsn", "a.ses", pcb_in=board, selector_dir=stage))
                    with mock.patch.object(tempfile, "tempdir", d):
                        default_replay = ctrl.replay_cli_args("a.dsn", "a.ses")
                    staged_file = default_replay[default_replay.index("--plan") + 1]
                    self.assertIn(req["plan_sha256"], staged_file)
                    with open(path, "w", encoding="utf-8") as f:
                        json.dump({"invalid": True}, f)
                    for args, pcb in ((req["cli_args"], req["copy_board_path"]), (replay, board)):
                        staged = args[args.index("--plan") + 1]
                        self.assertNotEqual(staged, path)
                        with open(staged, "rb") as f:
                            frozen = f.read()
                        self.assertEqual(json.loads(frozen), doc)
                        self.assertEqual(hashlib.sha256(frozen).hexdigest(), req["plan_sha256"])
                        if doc is plain:
                            self.assertNotIn("--pcb-in", args)
                        else:
                            self.assertEqual(args[args.index("--pcb-in") + 1], pcb)
            validate.assert_called()
            self.assertIn("--save-plan", validate.call_args.args[0])
            with open(path, "w", encoding="utf-8") as f:
                json.dump(limit, f)
            ctrl.settings.pin_constraints = [dict(rule, net="DATA")]
            with self.assertRaisesRegex(pt.ValidationError, "constraints differ"):
                ctrl.build_preview_request(workdir=stage)
            with self.assertRaisesRegex(pt.ValidationError, "constraints differ"):
                ctrl.replay_cli_args("a.dsn", "a.ses", selector_dir=stage)
            ctrl.settings.pin_constraints = []
            validate.return_value = mock.Mock(returncode=1, stderr="invalid native stage")
            with self.assertRaisesRegex(pt.ValidationError, "invalid native stage"):
                ctrl.build_preview_request(workdir=stage)
            with self.assertRaisesRegex(pt.ValidationError, "invalid native stage"):
                ctrl.replay_cli_args("a.dsn", "a.ses", selector_dir=stage)

    def test_loading_native_plan_after_plugin_plan_clears_pin_constraints_and_validates_atomically(self):
        import kicad_roundtrip as rt

        plugin_rule = {"net": "CLK", "topology": "chain", "order": ["S", "A"],
                       "delays": [{"from": "S", "to": "A", "min_ps": 0, "max_ps": 100}]}
        other_rule = {"net": "DATA", "topology": "chain", "order": ["S", "A"],
                      "delays": [{"from": "S", "to": "A", "min_ps": 0, "max_ps": 80}]}
        plugin_plan = pt.settings_to_routing_plan(pt.PluginTabSettings())
        plugin_plan["pin_constraints"] = [plugin_rule]
        native_plain = {"schema_version": 1, "stages": [{"stage": "route"}, {"stage": "verify"}]}
        native_other = dict(native_plain, pin_constraints=[other_rule])

        with tempfile.TemporaryDirectory() as d, \
                mock.patch.object(rt, "find_router", return_value="hyperroute"), \
                mock.patch.object(rt, "run_hidden", return_value=mock.Mock(returncode=0)):
            board = os.path.join(d, "path.kicad_pcb")
            open(board, "w", encoding="utf-8").close()
            plugin_path = pt.save_routing_plan(plugin_plan, os.path.join(d, "plugin.json"))
            native_plain_path = os.path.join(d, "native_plain.json")
            native_other_path = os.path.join(d, "native_other.json")
            for p, doc in ((native_plain_path, native_plain), (native_other_path, native_other)):
                with open(p, "w", encoding="utf-8") as f:
                    json.dump(doc, f)

            ctrl = pt.PluginTabsController(board_path=board)
            for name, path, doc, has_pins in (
                ("plain", native_plain_path, native_plain, False),
                ("other", native_other_path, native_other, True),
            ):
                with self.subTest(name=name):
                    ctrl.load_routing_plan(plugin_path)
                    self.assertEqual(ctrl.settings.pin_constraints, [plugin_rule])
                    ctrl.load_routing_plan(path)
                    self.assertEqual(ctrl.settings.pin_constraints, [])
                    self.assertEqual(ctrl.settings.log_plan.plan_path, os.path.abspath(path))
                    self.assertEqual(ctrl.to_routing_plan(), doc)
                    self.assertIn("verify", ctrl.format_summary())
                    stage = os.path.join(d, name)
                    req = ctrl.build_preview_request(workdir=stage)
                    replay = ctrl.replay_cli_args("a.dsn", "a.ses", selector_dir=stage)
                    self.assertEqual(req["routing_plan"], doc)
                    if has_pins:
                        self.assertEqual(req["cli_args"][req["cli_args"].index("--pcb-in") + 1], req["copy_board_path"])
                        self.assertEqual(replay[replay.index("--pcb-in") + 1], board)
                    else:
                        self.assertNotIn("--pcb-in", req["cli_args"])
                        self.assertNotIn("--pcb-in", replay)

            # Atomic rollback when native plan_path collides with save_plan_path.
            ctrl.load_routing_plan(plugin_path)
            ctrl.settings.log_plan.save_plan_path = native_plain_path
            before = ctrl.settings.to_dict()
            before_log = ctrl.log.lines()
            with self.assertRaisesRegex(pt.ValidationError, "must differ from log_plan.plan_path"):
                ctrl.load_routing_plan(native_plain_path)
            self.assertEqual(ctrl.settings.to_dict(), before)
            self.assertEqual(ctrl.settings.pin_constraints, [plugin_rule])
            self.assertEqual(ctrl.settings.log_plan.plan_path, "")
            self.assertEqual(ctrl.log.lines(), before_log)

    def test_preview_and_replay_use_the_selected_plan_and_its_pin_constraints(self):
        with tempfile.TemporaryDirectory() as d:
            board = os.path.join(d, "demo.kicad_pcb")
            open(board, "w", encoding="utf-8").close()
            rule = {"net": "CLK", "topology": "chain", "order": ["S", "A"],
                    "delays": [{"from": "S", "to": "A", "min_ps": 0, "max_ps": 100}]}
            selected = pt.settings_to_routing_plan(pt.PluginTabSettings())
            selected["pin_constraints"] = [rule]
            path = pt.save_routing_plan(selected, os.path.join(d, "selected.json"))
            plain = pt.settings_to_routing_plan(pt.PluginTabSettings())
            plain_path = pt.save_routing_plan(plain, os.path.join(d, "plain.json"))
            for source, filename, rules in (("file", path, []), ("settings", "", [rule]),
                                            ("both", path, [rule]), ("plain", plain_path, [])):
                with self.subTest(source=source):
                    ctrl = pt.PluginTabsController(board_path=board)
                    ctrl.settings.log_plan.plan_path = filename
                    ctrl.settings.pin_constraints = rules
                    stage = os.path.join(d, source)
                    request = ctrl.build_preview_request(workdir=stage)
                    expected = plain if source == "plain" else selected
                    self.assertEqual(request["pcb_in"], None if source == "plain" else request["copy_board_path"])
                    self.assertEqual(request["routing_plan"], expected)
                    self.assertEqual(request["plan_sha256"], pt.plan_sha256(expected))
                    self.assertEqual(ctrl.to_routing_plan(), expected)
                    replay = ctrl.replay_cli_args("a.dsn", "a.ses", selector_dir=stage)
                    for args, pcb in ((request["cli_args"], request["copy_board_path"]), (replay, board)):
                        self.assertEqual(pt.load_routing_plan(args[args.index("--plan") + 1]), expected)
                        if source == "plain":
                            self.assertNotIn("--pcb-in", args)
                        else:
                            self.assertEqual(args[args.index("--pcb-in") + 1], pcb)
                    self.assertEqual(ctrl.settings.pin_constraints, rules)
                    if filename:
                        staged = request["cli_args"][request["cli_args"].index("--plan") + 1]
                        self.assertNotEqual(staged, filename)
                        self.assertEqual(ctrl.to_routing_plan(normalize_threads=True),
                                         pt.settings_to_routing_plan(pt.routing_plan_to_settings(expected),
                                                                     normalize_threads=True))
                        self.assertEqual(pt.plan_sha256(pt.load_routing_plan(staged)), request["plan_sha256"])

            ctrl.settings.pin_constraints = [dict(rule, net="DIFFERENT")]
            for filename in (path, plain_path):
                ctrl.settings.log_plan.plan_path = filename
                with self.assertRaisesRegex(pt.ValidationError, "constraints differ"):
                    ctrl.build_preview_request(workdir=os.path.join(d, "conflict"))
                with self.assertRaisesRegex(pt.ValidationError, "constraints differ"):
                    ctrl.replay_cli_args("a.dsn", "a.ses")
            self.assertFalse(os.path.exists(os.path.join(d, "conflict")))

    def test_pin_constraints_survive_settings_save_and_cli_replay(self):
        plan = pt.settings_to_routing_plan(pt.PluginTabSettings())
        self.assertNotIn("pin_constraints", plan)
        plan["pin_constraints"] = [
            {"net": "CLK", "topology": "tee", "order": ["S", "A", "B"], "max_stub_mm": 0,
             "delays": [{"from": "S", "to": "A", "min_ps": 0, "max_ps": 15.5}]},
            {"class": "BUS", "topology": "star", "hub": "U1"},
        ]
        settings = pt.routing_plan_to_settings(plan)
        restored = pt.PluginTabSettings.from_dict(settings.to_dict())
        self.assertEqual(pt.settings_to_routing_plan(restored), plan)
        with tempfile.TemporaryDirectory() as d:
            args = pt.build_cli_args(restored, "a.dsn", "a.ses", selector_dir=d)
            saved = args[args.index("--plan") + 1]
            self.assertEqual(pt.load_routing_plan(saved), plan)
            with self.assertRaisesRegex(pt.ValidationError, "staged plan"):
                pt.build_cli_args(restored, saved, "a.ses", selector_dir=d)
            board = os.path.join(d, "demo.kicad_pcb")
            open(board, "w", encoding="utf-8").close()
            request = pt.build_preview_request(restored, board, workdir=os.path.join(d, "preview"))
            self.assertEqual(request["pcb_in"], request["copy_board_path"])
            self.assertIn("--pcb-in", request["cli_args"])
            restored.log_plan.plan_path = saved
            self.assertIn(saved, pt.build_cli_args(restored, "a.dsn", "a.ses"))
            restored.pin_constraints.pop()
            with self.assertRaisesRegex(pt.ValidationError, "constraints differ"):
                pt.build_cli_args(restored, "a.dsn", "a.ses")
            restored.log_plan.plan_path = ""
        with self.assertRaisesRegex(pt.ValidationError, "pin_constraints"):
            pt.build_cli_args(restored, "a.dsn", "a.ses")
        for patch in ({"class": "BUS"}, {"order": ["S", "A"]}, {"topology": "loop"},
                      {"max_stub_mm": False}, {"hub": "S"}, {"delays": [dict(
                          plan["pin_constraints"][0]["delays"][0], min_ps=16)]},
                      {"delays": [{"min_ns": 1}]}):
            bad = copy.deepcopy(plan)
            bad["pin_constraints"][0].update(patch)
            with self.assertRaises(pt.ValidationError):
                pt.routing_plan_to_settings(bad)

    def test_v1_optional_route_clearance_and_thread_limit(self):
        plan = pt.settings_to_routing_plan(pt.PluginTabSettings())
        opts = next(st["options"] for st in plan["stages"] if st["id"] == "route")
        self.assertNotIn("clearance_scale", opts)
        self.assertEqual(pt.routing_plan_to_settings(plan).route.clearance_scale, 1.0)
        opts.update(clearance_scale=1.25, threads=256, bus_corridors=True, guide_layers=["User.1"])
        settings = pt.routing_plan_to_settings(plan)
        self.assertEqual(pt.settings_to_routing_plan(settings), plan)
        self.assertIn("route.clearance_scale (requires --plan)", pt.unsupported_cli_features(settings))
        for key, bad in (("threads", 257), ("clearance_scale", 0.99), ("clearance_scale", None)):
            with self.subTest(key=key, value=bad), self.assertRaises(pt.ValidationError):
                old = opts[key]
                opts[key] = bad
                try:
                    pt.routing_plan_to_settings(plan)
                finally:
                    opts[key] = old

    @unittest.skipUnless(os.environ.get("KR_ROUTER"), "Set KR_ROUTER to the real router")
    def test_cpp_accepts_version_one_plugin_stages(self):
        plan = pt.settings_to_routing_plan(pt.PluginTabSettings())
        route = next(st["options"] for st in plan["stages"] if st["id"] == "route")
        options = dict(bus_corridors=True, guide_layers=["User.1"], guide_mode="hard",
                       place_mode="missing", place_rounds=7, floorplan="layout.json", clearance_scale=1.25)
        with tempfile.TemporaryDirectory() as root:
            src = os.path.join(root, "plugin.json")
            dst = os.path.join(root, "pipeline.json")
            for key in options:
                route.pop(key, None)
            for extra in ({}, options):
                route.update(extra)
                pt.save_routing_plan(plan, src)
                done = subprocess.run([os.environ["KR_ROUTER"], "--plan", src, "--save-plan", dst],
                                      capture_output=True, text=True)
                self.assertEqual(done.returncode, 0, done.stderr)
                with open(dst, encoding="utf-8") as f:
                    pipeline = json.load(f)
                self.assertEqual(pipeline["schema_version"], 1)
                params = next(st["params"] for st in pipeline["stages"] if st["id"] == "route")
                for key in options:
                    self.assertEqual(params.get(key), extra.get(key), key)

    def test_plan_roundtrip_canonical_bytes_and_1t_vs_nt_replay(self):
        s = _cli_supported_settings()
        plan1 = pt.settings_to_routing_plan(s)
        plan2 = pt.settings_to_routing_plan(s)
        self.assertEqual(plan1["schema_version"], 1)
        self.assertEqual(plan1["kind"], pt.ROUTING_PLAN_KIND)
        self.assertEqual([st["id"] for st in plan1["stages"]], list(pt.PLAN_STAGE_IDS))

        raw1 = pt.serialize_routing_plan(plan1)
        raw2 = pt.serialize_routing_plan(plan2)
        self.assertEqual(raw1.encode("utf-8"), raw2.encode("utf-8"))
        self.assertEqual(pt.plan_sha256(plan1), pt.plan_sha256(plan2))

        reconstructed = pt.routing_plan_to_settings(plan1)
        self.assertEqual(pt.serialize_routing_plan(pt.settings_to_routing_plan(reconstructed)), raw1)

        # 1t vs Nt replayable: normalized plan is byte-identical regardless of thread count.
        s_1t = pt.PluginTabSettings.from_dict(s.to_dict())
        s_1t.route.threads = 1
        s_16t = pt.PluginTabSettings.from_dict(s.to_dict())
        s_16t.route.threads = 16
        p_1t = pt.settings_to_routing_plan(s_1t, normalize_threads=True)
        p_16t = pt.settings_to_routing_plan(s_16t, normalize_threads=True)
        self.assertEqual(pt.serialize_routing_plan(p_1t), pt.serialize_routing_plan(p_16t))
        self.assertEqual(pt.plan_sha256(p_1t), pt.plan_sha256(p_16t))

        cli_1t = pt.build_cli_args(
            pt.routing_plan_to_settings(p_1t),
            "b.dsn",
            "b.ses",
            pcb_in="b.kicad_pcb",
            pcb_out="b.out.kicad_pcb",
            threads_override=1,
        )
        cli_16t = pt.build_cli_args(
            pt.routing_plan_to_settings(p_16t),
            "b.dsn",
            "b.ses",
            pcb_in="b.kicad_pcb",
            pcb_out="b.out.kicad_pcb",
            threads_override=16,
        )
        self.assertEqual(
            [x for i, x in enumerate(cli_1t) if x != "--threads" and (i == 0 or cli_1t[i - 1] != "--threads")],
            [x for i, x in enumerate(cli_16t) if x != "--threads" and (i == 0 or cli_16t[i - 1] != "--threads")],
        )

    def test_plan_import_preserves_disabled_stages_and_custom_stage_order(self):
        # Review finding: disabled planes stage with auto_planes=True must stay disabled,
        # and custom stage ordering must round-trip verbatim.
        s = pt.apply_preset(pt.PluginTabSettings(), "power_plane")
        s.fanout.escape_planner = True
        plan = pt.settings_to_routing_plan(s)

        # Disable planes stage while leaving auto_planes=True inside options.
        for st in plan["stages"]:
            if st["id"] == "planes":
                st["enabled"] = False
                self.assertTrue(st["options"]["auto_planes"])

        imported = pt.routing_plan_to_settings(plan)
        self.assertFalse(pt.effective_stage_enabled(imported, "planes"))
        self.assertTrue(imported.planes.auto_planes)
        # Re-exporting preserves planes.enabled=False.
        reexported = pt.settings_to_routing_plan(imported)
        planes_stage = [st for st in reexported["stages"] if st["id"] == "planes"][0]
        self.assertFalse(planes_stage["enabled"])
        self.assertTrue(planes_stage["options"]["auto_planes"])
        # CLI synthesis does NOT emit --auto-planes for a disabled planes stage!
        argv = pt.build_cli_args(imported, "a.dsn", "a.ses")
        self.assertNotIn("--auto-planes", argv)
        self.assertIn("--escape-planner", argv)

        # Custom stage ordering (fanout before planes, route before fanout) round-trips verbatim.
        reordered = copy.deepcopy(plan)
        by_id = {st["id"]: st for st in reordered["stages"]}
        by_id["planes"]["enabled"] = True
        custom_order = ["rules", "route", "fanout", "planes", "differential", "matching_audit"]
        reordered["stages"] = [by_id[sid] for sid in custom_order]

        imp_reordered = pt.routing_plan_to_settings(reordered)
        self.assertEqual(imp_reordered.log_plan.stage_order, custom_order)
        reexp_reordered = pt.settings_to_routing_plan(imp_reordered)
        self.assertEqual([st["id"] for st in reexp_reordered["stages"]], custom_order)
        # Single-invocation CLI rejects non-canonical active stage order instead of silently reordering!
        with self.assertRaisesRegex(pt.ValidationError, "log_plan.stage_order"):
            pt.build_cli_args(imp_reordered, "a.dsn", "a.ses", pcb_in="a.kicad_pcb", pcb_out="a.out.kicad_pcb")

        # Omitted stage stays disabled cleanly.
        two_stage = copy.deepcopy(plan)
        two_stage["stages"] = [by_id["rules"], by_id["route"]]
        imp_two = pt.routing_plan_to_settings(two_stage)
        self.assertFalse(pt.effective_stage_enabled(imp_two, "planes"))
        self.assertEqual([st["id"] for st in pt.settings_to_routing_plan(imp_two)["stages"]], ["rules", "route"])

        # Review finding: importing a default plan must NOT pin inactive stages to False,
        # so later edits or presets can enable planes/fanout and emit their CLI flags.
        default_plan = pt.settings_to_routing_plan(pt.PluginTabSettings())
        imp_default = pt.routing_plan_to_settings(default_plan)
        self.assertEqual(imp_default.log_plan.stage_enabled, {})
        imp_default.planes.auto_planes = True
        self.assertTrue(pt.effective_stage_enabled(imp_default, "planes"))
        self.assertIn(
            "--auto-planes",
            pt.build_cli_args(imp_default, "a.dsn", "a.ses", pcb_in="a.kicad_pcb", pcb_out="a.out.kicad_pcb"),
        )
        imp_default2 = pt.routing_plan_to_settings(default_plan)
        imp_default2.fanout.escape_planner = True
        self.assertTrue(pt.effective_stage_enabled(imp_default2, "fanout"))
        self.assertIn("--escape-planner", pt.build_cli_args(imp_default2, "a.dsn", "a.ses"))

    def test_plan_save_load_and_strict_unknown_key_rejection(self):
        with tempfile.TemporaryDirectory() as d:
            plan_file = os.path.join(d, "demo.plan.json")
            plan = pt.settings_to_routing_plan(_rich_settings())
            pt.save_routing_plan(plan, plan_file)
            loaded = pt.load_routing_plan(plan_file)
            self.assertEqual(pt.serialize_routing_plan(loaded), pt.serialize_routing_plan(plan))

            with self.assertRaisesRegex(pt.ValidationError, "never overwrite a .kicad_pcb"):
                pt.save_routing_plan(plan, os.path.join(d, "demo.kicad_pcb"))

            bad = copy.deepcopy(plan)
            bad["unexpected"] = 123
            with self.assertRaisesRegex(pt.ValidationError, "unknown key\\(s\\): unexpected"):
                pt.routing_plan_to_settings(bad)

            bad = copy.deepcopy(plan)
            bad["gates"]["skip_drc"] = True
            with self.assertRaisesRegex(pt.ValidationError, "unknown key\\(s\\): skip_drc"):
                pt.routing_plan_to_settings(bad)

            bad = copy.deepcopy(plan)
            bad["gates"]["zero_new_drc"] = False
            with self.assertRaisesRegex(pt.ValidationError, "zero_new_drc"):
                pt.routing_plan_to_settings(bad)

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

            bad_file = os.path.join(d, "broken.json")
            with open(bad_file, "w", encoding="utf-8") as f:
                f.write("[not an object")
            with self.assertRaisesRegex(pt.ValidationError, "could not read"):
                pt.load_routing_plan(bad_file)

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
                pt._derived_stage_enabled(pt.PluginTabSettings(), "unknown_stage")
            with self.assertRaisesRegex(pt.ValidationError, "non-empty string"):
                pt.project_settings_path("")
            with self.assertRaisesRegex(pt.ValidationError, "PluginTabSettings"):
                pt.save_project_settings({}, d)


class RoutePreviewIntegrationTest(unittest.TestCase):
    def _sample_preview(self, req, *, zones_refilled=True):
        pads = [
            {"uuid": "p1", "ref": "R1", "pad_number": "1", "x_nm": 0, "y_nm": 0, "layers": ["F.Cu"], "net": "N1"},
            {"uuid": "p2", "ref": "R2", "pad_number": "1", "x_nm": 10000000, "y_nm": 0, "layers": ["F.Cu"], "net": "N1"},
        ]
        t_new = {"kind": "track", "net": "N1", "layer": "F.Cu", "width": 250000, "start": [0, 0], "end": [10000000, 0]}
        before_snap = {"board": "demo", "pads": pads, "pad_groups_by_net": {"N1": [["p1"], ["p2"]]}, "kicad_unconnected": 1, "copper_items": []}
        after_snap = {"board": "demo", "pads": pads, "pad_groups_by_net": {"N1": [["p1", "p2"]]}, "kicad_unconnected": 0, "copper_items": [t_new]}
        changes = {"add": [t_new], "remove": [], "kept": 0, "skipped": []}
        rev = (req["initial_state"] or {}).get("board_revision", "rev0")
        clean_drc = {
            "kicad_version": "10.0.9",
            "coordinate_units": "mm",
            "included_severities": ["error", "warning"],
            "violations": [],
            "unconnected_items": [],
        }
        preview = rp.build_route_preview(
            "demo",
            req["action"],
            before_snap,
            after_snap,
            before_drc=clean_drc,
            after_drc=clean_drc,
            reviewed_changes=changes,
            board_revision=rev,
            zones_refilled=zones_refilled,
        )
        return preview, changes

    def test_preview_request_saves_staging_copy_tracks_editor_rules_and_single_undo_apply(self):
        with tempfile.TemporaryDirectory() as d:
            proj_dir = os.path.join(d, "proj")
            work_dir = os.path.join(d, "work")
            os.makedirs(proj_dir)
            board_path = os.path.join(proj_dir, "demo.kicad_pcb")
            with open(board_path, "w", encoding="utf-8") as f:
                f.write("(kicad_pcb)\n")
            with open(os.path.join(proj_dir, "demo.kicad_dru"), "w", encoding="utf-8") as f:
                f.write('(version 1)\n(rule "hv"\n  (constraint clearance (min 0.4mm)))\n')

            pro_v1 = {"board": {"design_settings": {"rules": {"min_clearance": 0.2}}}}
            live = MockLiveBoard(board_path, copper=[{"kind": "track", "net": "A"}], editor_pro_rules=pro_v1)
            s = pt.apply_preset(pt.PluginTabSettings(), "fast_wide_batch")
            req = pt.build_preview_request(s, board_path, workdir=work_dir, live=live)

            # Staging board & editor .kicad_pro saved before routing; editor rules digest populated!
            self.assertEqual(live.saved_copies, [req["copy_board_path"]])
            self.assertTrue(os.path.isfile(os.path.join(work_dir, "demo.kicad_dru")))
            self.assertIsNotNone(req["initial_state"]["rules"]["editor_pro_rules_sha256"])
            # Review finding: staged project rules (.kicad_pro + .kicad_dru) are extracted & merged!
            self.assertIn("--min-clearance-um", req["cli_args"])
            self.assertEqual(
                float(req["cli_args"][req["cli_args"].index("--min-clearance-um") + 1]),
                400.0,
            )
            self.assertTrue(_emitted_flags(req["cli_args"]) <= _cli_cpp_options())

            # Review finding: reusing an existing copy_path with `live` ALWAYS refreshes the copy!
            with open(req["copy_board_path"], "w", encoding="utf-8") as f:
                f.write("STALE_COPY_CONTENT\n")
            req_refreshed = pt.build_preview_request(
                s, board_path, workdir=work_dir, copy_path=req["copy_board_path"], live=live
            )
            self.assertEqual(len(live.saved_copies), 2)
            with open(req_refreshed["copy_board_path"], encoding="utf-8") as f:
                self.assertEqual(f.read(), "(kicad_pcb)\n")
            self.assertEqual(req["board_name"], "demo")
            self.assertEqual(req["action"], "route_unrouted")
            self.assertEqual(req["settings_path"], os.path.join(proj_dir, pt.SETTINGS_FILENAME))
            self.assertIsNone(req["pcb_out"])
            self.assertFalse(req["native_zone_changes_unsupported_by_live_apply"])
            self.assertTrue(req["preview_options"]["refill_zones"])
            self.assertEqual(live.commits, [])

            preview, changes = self._sample_preview(req, zones_refilled=True)
            late = pt.create_preview_controller(req, preview, live=live, reviewed_changes=changes)
            self.assertTrue(late.apply()["stale"])
            req = req_refreshed
            self.assertFalse(pt.create_preview_controller(
                req, preview, live=live, reviewed_changes=changes).apply()["applied"])
            preview, changes = self._sample_preview(req, zones_refilled=True)

            # Discard leaves live board untouched.
            ctrl_discard = pt.create_preview_controller(req, preview, live=live, reviewed_changes=changes)
            self.assertEqual(ctrl_discard.discard()["status"], "discarded")
            self.assertEqual(live.commits, [])

            # Clean Apply commits in one undo step and single Undo restores original copper.
            self.assertFalse(pt.create_preview_controller(
                req, preview, live=live, reviewed_changes=changes).apply()["applied"])
            req = pt.build_preview_request(s, board_path, workdir=work_dir, live=live)
            preview, changes = self._sample_preview(req, zones_refilled=True)
            ctrl_apply = pt.create_preview_controller(req, preview, live=live, reviewed_changes=changes)
            res = ctrl_apply.apply()
            self.assertTrue(res["applied"], res)
            self.assertEqual(len(live.commits), 1)
            self.assertEqual(len(live.copper), 2)
            live.undo()
            self.assertEqual(live.copper, [{"kind": "track", "net": "A"}])

            # Unsaved Board Setup change after preview creation invalidates Apply!
            req = pt.build_preview_request(s, board_path, workdir=work_dir, live=live)
            preview, changes = self._sample_preview(req, zones_refilled=True)
            live.editor_pro_rules = {"board": {"design_settings": {"rules": {"min_clearance": 0.35}}}}
            ctrl_stale = pt.create_preview_controller(req, preview, live=live, reviewed_changes=changes)
            stale_res = ctrl_stale.apply()
            self.assertFalse(stale_res["applied"])
            self.assertTrue(stale_res["stale"])

    def test_settings_and_session_input_changes_require_a_new_request(self):
        with tempfile.TemporaryDirectory() as d:
            board = os.path.join(d, "board.kicad_pcb")
            open(board, "w").close()
            session = os.path.join(d, "resume.ses")
            with open(session, "w") as f:
                f.write("first")
            live = MockLiveBoard(board)
            tabs = pt.PluginTabsController(board_path=board)
            tabs.update_field("route", "initial_session", session)
            for field in ("session", "preset", "saved settings"):
                with self.subTest(field=field):
                    req = tabs.build_preview_request(live=live, workdir=os.path.join(d, "work"))
                    preview, changes = self._sample_preview(req)
                    ctrl = pt.create_preview_controller(req, preview, live=live, reviewed_changes=changes)
                    self.assertTrue(ctrl.check_apply_readiness()["can_apply"])
                    if field == "session":
                        self.assertIn("--initial-session", req["cli_args"])
                        with open(session, "w") as f:
                            f.write("other")
                    elif field == "preset":
                        tabs.apply_preset("fast_wide_batch")
                    else:
                        tabs.save_settings()
                    self.assertTrue(ctrl.apply()["stale"])
                    self.assertEqual((live.copper, live.undo_stack), ([], []))

    def test_plan_input_and_staged_copy_must_both_match(self):
        with tempfile.TemporaryDirectory() as d:
            board = os.path.join(d, "board.kicad_pcb")
            open(board, "w").close()
            live = MockLiveBoard(board)
            settings = pt.PluginTabSettings()
            plan = pt.settings_to_routing_plan(settings)
            source = os.path.join(d, "plan.json")
            settings.log_plan.plan_path = source
            for staged in (False, True):
                with self.subTest(staged=staged):
                    pt.save_routing_plan(plan, source)
                    req = pt.build_preview_request(settings, board, workdir=os.path.join(d, "work"), live=live)
                    args = req["cli_args"]
                    frozen = args[args.index("--plan") + 1]
                    self.assertNotEqual(source, frozen)
                    preview, changes = self._sample_preview(req)
                    ctrl = pt.create_preview_controller(req, preview, live=live, reviewed_changes=changes)
                    self.assertTrue(ctrl.check_apply_readiness()["can_apply"])
                    os.remove(frozen if staged else source)
                    self.assertTrue(ctrl.apply()["stale"])
                    self.assertEqual((live.copper, live.undo_stack), ([], []))

    def test_unique_default_staging_directories_never_collide(self):
        # Review finding: two projects named demo.kicad_pcb or two concurrent previews get unique dirs.
        with tempfile.TemporaryDirectory() as d:
            b1 = os.path.join(d, "proj1", "demo.kicad_pcb")
            b2 = os.path.join(d, "proj2", "demo.kicad_pcb")
            for p in (b1, b2):
                os.makedirs(os.path.dirname(p))
                open(p, "w", encoding="utf-8").close()

            s = pt.PluginTabSettings()
            req1 = pt.build_preview_request(s, b1)
            req2 = pt.build_preview_request(s, b2)
            req3 = pt.build_preview_request(s, b1)
            try:
                dirs = {req1["workdir"], req2["workdir"], req3["workdir"]}
                self.assertEqual(len(dirs), 3)
                self.assertEqual(len({req1["dsn_path"], req2["dsn_path"], req3["dsn_path"]}), 3)
                self.assertEqual(len({req1["ses_path"], req2["ses_path"], req3["ses_path"]}), 3)
            finally:
                for r in (req1, req2, req3):
                    shutil.rmtree(r["workdir"], ignore_errors=True)

    def test_selected_scope_populates_from_live_selection_or_rejects_unconstrained(self):
        # Review finding: selected_nets / selected_parts must capture live.selection() or reject.
        with tempfile.TemporaryDirectory() as d:
            proj = os.path.join(d, "proj")
            os.makedirs(proj)
            board = os.path.join(proj, "demo.kicad_pcb")
            open(board, "w", encoding="utf-8").close()

            s_nets = pt.PluginTabSettings()
            s_nets.route.incremental_scope = "selected_nets"
            # Empty selection / no live -> rejected!
            with self.assertRaisesRegex(pt.ValidationError, "selected_nets scope requires"):
                pt.build_preview_request(s_nets, board, workdir=os.path.join(d, "w0"))
            empty_live = MockLiveBoard(board, selection=(set(), set()))
            with self.assertRaisesRegex(pt.ValidationError, "selected_nets scope requires"):
                pt.build_preview_request(s_nets, board, workdir=os.path.join(d, "w1"), live=empty_live)

            # Live selection including a comma net -> preserved via @FILE!
            live_nets = MockLiveBoard(board, selection=({"A,B", "CLK"}, set()))
            req_nets = pt.build_preview_request(s_nets, board, workdir=os.path.join(d, "w2"), live=live_nets)
            self.assertEqual(req_nets["action"], "route_selected_nets")
            idx = req_nets["cli_args"].index("--only-nets")
            self.assertTrue(req_nets["cli_args"][idx + 1].startswith("@"))
            with open(req_nets["cli_args"][idx + 1][1:], encoding="utf-8") as f:
                self.assertEqual(f.read().splitlines(), ["A,B", "CLK"])

            # Selected parts scope captures refs and enables --drop-dangling.
            s_parts = pt.PluginTabSettings()
            s_parts.route.incremental_scope = "selected_parts"
            with self.assertRaisesRegex(pt.ValidationError, "selected_parts scope requires"):
                pt.build_preview_request(s_parts, board, workdir=os.path.join(d, "w3"), live=empty_live)
            live_parts = MockLiveBoard(board, selection=(set(), {"U2", "R1"}))
            req_parts = pt.build_preview_request(s_parts, board, workdir=os.path.join(d, "w4"), live=live_parts)
            self.assertEqual(req_parts["action"], "reroute_selected_parts")
            self.assertIn("--drop-dangling", req_parts["cli_args"])
            self.assertEqual(req_parts["cli_args"][req_parts["cli_args"].index("--only-parts") + 1], "R1,U2")

            # Review finding: action override disagreeing with incremental_scope is rejected.
            with self.assertRaisesRegex(pt.ValidationError, "disagrees with route.incremental_scope"):
                pt.build_preview_request(
                    pt.PluginTabSettings(), board, workdir=os.path.join(d, "w5"), action="route_selected_nets"
                )
            with self.assertRaisesRegex(pt.ValidationError, "must be one of"):
                pt.build_preview_request(
                    pt.PluginTabSettings(), board, workdir=os.path.join(d, "w6"), action="unknown_action"
                )

    def test_canonical_path_and_file_identity_guards_protect_live_board_and_rules(self):
        # Review finding: reject EVERY writable destination aliasing live board or project rules.
        with tempfile.TemporaryDirectory() as d:
            proj = os.path.join(d, "proj")
            work = os.path.join(d, "work")
            os.makedirs(proj)
            os.makedirs(work)
            board = os.path.join(proj, "demo.kicad_pcb")
            pro = os.path.join(proj, "demo.kicad_pro")
            open(board, "w", encoding="utf-8").close()
            open(pro, "w", encoding="utf-8").close()

            s = pt.PluginTabSettings()
            with self.assertRaisesRegex(pt.ValidationError, "must differ from the board"):
                pt.build_preview_request(s, board, workdir=proj)
            with self.assertRaisesRegex(pt.ValidationError, "must not alias live board"):
                pt.build_preview_request(s, board, workdir=work, copy_path=board)
            with self.assertRaisesRegex(pt.ValidationError, "must not alias live board"):
                pt.build_preview_request(s, board, workdir=work, dsn_path=board)
            with self.assertRaisesRegex(pt.ValidationError, "must not alias live board"):
                pt.build_preview_request(s, board, workdir=work, ses_path=pro)

            s_rep = pt.PluginTabSettings()
            s_rep.log_plan.report_path = board
            with self.assertRaisesRegex(pt.ValidationError, "must not alias live board"):
                pt.build_preview_request(s_rep, board, workdir=work)

            # Follow-up review #1: reject every other writable tab target (save_plan_path,
            # checkpoint, html_audit_report) and collisions with staging_copy as well.
            for tab_key, field_name in (
                ("log_plan", "save_plan_path"),
                ("route", "checkpoint"),
                ("matching_audit", "html_audit_report"),
            ):
                s_out = pt.PluginTabSettings()
                setattr(getattr(s_out, tab_key), field_name, board)
                with self.assertRaisesRegex(pt.ValidationError, "must not alias live board"):
                    pt.build_preview_request(s_out, board, workdir=work, allow_unsupported=True)

            staging_copy = os.path.join(work, "demo.kicad_pcb")
            s_stage_alias = pt.PluginTabSettings()
            s_stage_alias.log_plan.report_path = staging_copy
            with self.assertRaisesRegex(pt.ValidationError, "must not alias live board"):
                pt.build_preview_request(s_stage_alias, board, workdir=work)

            # Review finding: staging copy's .kicad_dru / .kicad_pro sidecars are guarded
            # against aliasing live files BEFORE save_copy() or bring_rules() runs.
            dru = os.path.join(proj, "demo.kicad_dru")
            open(dru, "w", encoding="utf-8").close()
            staged_dru = os.path.join(work, "demo.kicad_dru")
            os.link(dru, staged_dru)
            live_guard = MockLiveBoard(board)
            with self.assertRaisesRegex(pt.ValidationError, "copy_path\\.kicad_dru"):
                pt.build_preview_request(s, board, workdir=work, live=live_guard)
            self.assertEqual(live_guard.saved_copies, [])
            os.remove(staged_dru)

            # Review finding (#discussion_r4935538630): guard RoutePreviewController.recheck_live_state()
            # destinations (<work>/_apply_recheck/recheck.{kicad_pcb,kicad_pro,kicad_dru}).
            recheck_dir = os.path.join(work, "_apply_recheck")
            os.makedirs(recheck_dir)
            live_in_recheck = os.path.join(recheck_dir, "recheck.kicad_pcb")
            live_in_recheck_dru = os.path.join(recheck_dir, "recheck.kicad_dru")
            with open(live_in_recheck, "w", encoding="utf-8") as f:
                f.write("(kicad_pcb LIVE_SENTINEL)\n")
            with open(live_in_recheck_dru, "w", encoding="utf-8") as f:
                f.write("(version 1)\n")
            live_recheck_board = MockLiveBoard(live_in_recheck)
            with self.assertRaisesRegex(pt.ValidationError, "recheck directory"):
                pt.build_preview_request(s, live_in_recheck, workdir=work, live=live_recheck_board)
            self.assertEqual(live_recheck_board.saved_copies, [])
            with open(live_in_recheck, encoding="utf-8") as f:
                self.assertEqual(f.read(), "(kicad_pcb LIVE_SENTINEL)\n")
            self.assertTrue(os.path.isfile(live_in_recheck_dru))
            os.remove(live_in_recheck)
            os.remove(live_in_recheck_dru)

            # Hardlink at <work>/_apply_recheck/recheck.kicad_dru -> live .kicad_dru in another folder
            # is also rejected before save_copy() or recheck_live_state() can delete it.
            linked_recheck_dru = os.path.join(recheck_dir, "recheck.kicad_dru")
            os.link(dru, linked_recheck_dru)
            with self.assertRaisesRegex(pt.ValidationError, "_apply_recheck\\.recheck\\.kicad_dru"):
                pt.build_preview_request(s, board, workdir=work, live=live_guard)
            self.assertEqual(live_guard.saved_copies, [])
            os.remove(linked_recheck_dru)

            # Symlinked / samefile workdir aliasing board_dir is caught via realpath/samefile.
            with mock.patch("os.path.samefile", return_value=True):
                with self.assertRaisesRegex(pt.ValidationError, "must differ from the board"):
                    pt.build_preview_request(s, board, workdir=work)

            # Invalid settings / board_path / workdir types.
            with self.assertRaisesRegex(pt.ValidationError, "PluginTabSettings"):
                pt.build_preview_request({}, board)
            with self.assertRaisesRegex(pt.ValidationError, "board_path"):
                pt.build_preview_request(s, "")
            with self.assertRaisesRegex(pt.ValidationError, "workdir"):
                pt.build_preview_request(s, board, workdir="  ")

    def test_unrefilled_preview_native_zones_and_missing_initial_state_blocked_from_apply(self):
        with tempfile.TemporaryDirectory() as d:
            proj = os.path.join(d, "proj")
            work = os.path.join(d, "work")
            os.makedirs(proj)
            board = os.path.join(proj, "demo.kicad_pcb")
            open(board, "w", encoding="utf-8").close()
            live = MockLiveBoard(board)

            # 1. Missing pre-routing initial_state raises ValidationError (never fabricated post-routing).
            s = pt.PluginTabSettings()
            req_no_live = pt.build_preview_request(s, board, workdir=work)
            self.assertIsNone(req_no_live["initial_state"])
            prev_ok, changes = self._sample_preview(req_no_live, zones_refilled=True)
            with self.assertRaisesRegex(pt.ValidationError, "captured before routing"):
                pt.create_preview_controller(req_no_live, prev_ok, live=live, reviewed_changes=changes)

            # 2. verify_refill=False STILL requires refill_zones=True on comparison copies,
            #    and unrefilled preview is blocked from Apply!
            s_no_refill = pt.PluginTabSettings()
            s_no_refill.planes.verify_refill = False
            req_live = pt.build_preview_request(s_no_refill, board, workdir=os.path.join(d, "w_refill"), live=live)
            self.assertTrue(req_live["preview_options"]["refill_zones"])
            prev_unrefilled, changes = self._sample_preview(req_live, zones_refilled=False)
            ctrl_unrefilled = pt.create_preview_controller(req_live, prev_unrefilled, live=live, reviewed_changes=changes)
            self.assertFalse(ctrl_unrefilled.check_apply_readiness()["can_apply"])
            apply_res = ctrl_unrefilled.apply()
            self.assertFalse(apply_res["applied"])
            self.assertTrue(any("not refilled" in r for r in apply_res["reasons"]))
            self.assertEqual(live.commits, [])

            # 3. Native planes preview (pcb_out) is blocked from LiveBoard.plan() Apply so zones
            #    are never silently dropped, while Discard still works cleanly!
            s_planes = pt.apply_preset(pt.PluginTabSettings(), "power_plane")
            req_planes = pt.build_preview_request(s_planes, board, workdir=os.path.join(d, "w_planes"), live=live)
            self.assertIsNotNone(req_planes["pcb_out"])
            self.assertTrue(req_planes["native_zone_changes_unsupported_by_live_apply"])
            prev_planes, changes = self._sample_preview(req_planes, zones_refilled=True)
            ctrl_planes = pt.create_preview_controller(req_planes, prev_planes, live=live, reviewed_changes=changes)
            self.assertFalse(ctrl_planes.check_apply_readiness()["can_apply"])
            planes_apply = ctrl_planes.apply()
            self.assertFalse(planes_apply["applied"])
            self.assertTrue(any("native generated zones" in r for r in planes_apply["reasons"]))
            self.assertEqual(ctrl_planes.discard()["status"], "discarded")
            self.assertEqual(live.commits, [])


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

            # Launching a separate studio must not dispatch a routing or settings action.
            studio_wx = FakeNotebookWx(click_label="Describe Your Board")
            with mock.patch("prompt_studio.launch_studio") as launch:
                self.assertEqual(pt.open_tabs_dialog(ctrl, wx=studio_wx), "cancelled")
                launch.assert_called_once_with()
                self.assertEqual(studio_wx.ended, [])

            fake_wx_close = FakeNotebookWx(click_label="Close")
            self.assertEqual(pt.open_tabs_dialog(ctrl, wx=fake_wx_close), "cancelled")

            # Review finding: open_tabs_dialog routes through hr_ui.make_ui(env) so
            # HYPERROUTE_UI=none and wx.App() SystemExit both fall back safely to LogUi.
            with mock.patch.object(hr_ui, "log_path", return_value=os.path.join(d, "none.log")), \
                    mock.patch("sys.stdout", io.StringIO()) as cap:
                self.assertEqual(pt.open_tabs_dialog(ctrl, env={"HYPERROUTE_UI": "none"}), "cancelled")
                self.assertIn("HyperRoute Plugin Settings", cap.getvalue())

            with mock.patch.object(hr_ui, "import_wx", return_value=FakeNotebookWx(no_display=SystemExit("no GTK"))), \
                    mock.patch.object(hr_ui, "log_path", return_value=os.path.join(d, "nogtk.log")), \
                    mock.patch("sys.stdout", io.StringIO()) as cap:
                self.assertEqual(pt.open_tabs_dialog(ctrl, env={}), "cancelled")
                self.assertIn("no window could be opened", cap.getvalue())

    def test_release_zip_packaging_and_ci_coverage_include_plugin_tabs(self):
        ipc = cz.ipc_sources(ROOT)
        self.assertIn("plugin_tabs.py", ipc)
        expected_win = cz.expected("plugin", "windows-x86_64", cz.plugin_sources(ROOT), ipc)
        self.assertIn("hyperroute_ipc/plugin_tabs.py", expected_win)
        self.assertEqual(
            cz.content_problems(expected_win, "plugin", "windows-x86_64", cz.plugin_sources(ROOT), ipc),
            [],
        )
        # Review finding: verify CI kicad-roundtrip coverage runner executes test_plugin_tabs.py.
        with open(os.path.join(ROOT, ".github", "workflows", "ci.yml"), encoding="utf-8") as f:
            ci_text = f.read()
        self.assertIn("tests/python/test_plugin_tabs.py", ci_text)


class FakeInteractiveTabsWx(FakeNotebookWx):
    """Fake wx supporting real interactive CheckBox, Choice, TextCtrl editors in WxUi.settings_tabs."""

    OK, ICON_ERROR, ICON_INFORMATION = 1, 4, 2
    ID_ANY = -1

    def __init__(self, click_label="Run Autoroute (--autoroute)", edits=None, display_size=(1920, 1080), dpi=1.5):
        super().__init__(click_label=click_label)
        self.edits = dict(edits or {})
        self.display_size = display_size
        self.dpi = dpi
        self.messages = []
        self.controls = []
        wx = self

        class CheckBox:
            def __init__(self, parent, label=""):
                self.label = label
                self._val = False
                wx.controls.append(("checkbox", label, self))

            def SetValue(self, val):
                self._val = bool(val)

            def GetValue(self):
                for key, override in wx.edits.items():
                    if key in self.label:
                        return bool(override)
                return self._val

        class Choice:
            def __init__(self, parent, choices=()):
                self.choices = list(choices)
                self._sel = 0
                wx.controls.append(("choice", tuple(self.choices), self))

            def SetSelection(self, idx):
                self._sel = int(idx)

            def GetSelection(self):
                for key, override in wx.edits.items():
                    if override in self.choices and key in ("choice:" + ",".join(self.choices), "choice:" + str(override)):
                        return self.choices.index(override)
                return self._sel

        class TextCtrl:
            def __init__(self, parent, value=""):
                self._val = str(value)
                self._idx = len(wx.controls)
                wx.controls.append(("text", value, self))

            def GetValue(self):
                if ("text_idx", self._idx) in wx.edits:
                    return str(wx.edits[("text_idx", self._idx)])
                if ("text_val", self._val) in wx.edits:
                    return str(wx.edits[("text_val", self._val)])
                return self._val

        self.CheckBox = CheckBox
        self.Choice = Choice
        self.TextCtrl = TextCtrl

    def GetDisplaySize(self):
        return self.display_size

    def GetDPIScaleFactor(self):
        return self.dpi

    def MessageBox(self, text, title, style):
        self.messages.append((text, title, style))


class Item92LockstepAndNativeZoneGuardTest(unittest.TestCase):
    def test_display_scale_uses_the_display_instance(self):
        wx = mock.Mock()
        wx.Display.return_value.GetScaleFactor.return_value = 2.0
        self.assertEqual(hr_ui._dpi_scale(wx), 2.0)
        wx.Display.assert_called_once_with(0)

    def test_numeric_and_checkbox_fields_are_typed(self):
        for name, kind, raw in (("cost", "float", "nan"), ("cost", "float", "-inf"),
                                ("enabled", "bool", "false"), ("enabled", "bool", 1),
                                ("stage_enabled", "map", "route=1"),
                                ("layer_cost_multipliers", "map", "F.Cu=true"),
                                ("layer_cost_multipliers", "map", "B.Cu=inf")):
            with self.subTest(raw=raw), self.assertRaises(ValueError):
                hr_ui.WxUi._parse_editor_value(pt.FieldSpec(name, "Test", kind), raw)

    def test_lockstep_bus_corridors_guide_layers_and_place_settings_roundtrip(self):
        s = pt.PluginTabSettings()
        s.route.bus_corridors = True
        s.route.guide_layers = ["User.Drawings", "User.1"]
        s.route.guide_mode = "hard"
        s.route.place_mode = "missing"
        s.route.place_rounds = 7
        s.route.floorplan = "floorplan.json"
        s.validate()

        plan = pt.settings_to_routing_plan(s)
        rt_settings = pt.routing_plan_to_settings(plan)
        self.assertTrue(rt_settings.route.bus_corridors)
        self.assertEqual(rt_settings.route.guide_layers, ["User.Drawings", "User.1"])
        self.assertEqual(rt_settings.route.guide_mode, "hard")
        self.assertEqual(rt_settings.route.place_mode, "missing")
        self.assertEqual(rt_settings.route.place_rounds, 7)
        self.assertEqual(rt_settings.route.floorplan, "floorplan.json")

        # Backward compatibility: legacy schema_version=1 plan omitting the new keys still imports cleanly.
        legacy = copy.deepcopy(plan)
        for st in legacy["stages"]:
            if st["id"] == "route":
                for k in ("bus_corridors", "guide_layers", "guide_mode", "place_mode", "place_rounds", "floorplan"):
                    st["options"].pop(k, None)
        legacy_s = pt.routing_plan_to_settings(legacy)
        self.assertFalse(legacy_s.route.bus_corridors)
        self.assertEqual(legacy_s.route.guide_layers, [])
        self.assertEqual(legacy_s.route.guide_mode, "soft")
        self.assertEqual(legacy_s.route.place_mode, "off")
        self.assertEqual(legacy_s.route.place_rounds, 4)
        self.assertEqual(legacy_s.route.floorplan, "")

        # CLI synthesis emits --bus-corridors, --guide-layer, --guide-mode from RouteTabSettings.
        argv = pt.build_cli_args(s, "in.dsn", "out.ses", pcb_in="board.kicad_pcb")
        self.assertIn("--bus-corridors", argv)
        self.assertIn("--guide-layer", argv)
        self.assertIn("User.Drawings", argv)
        self.assertIn("User.1", argv)
        self.assertIn("--guide-mode", argv)
        self.assertIn("hard", argv)
        self.assertTrue(_emitted_flags(argv) <= _cli_cpp_options())

        # Standalone placement CLI helper reads settings.route placement fields.
        place_argv = pt.build_place_cli_args_from_settings(s, "board.kicad_pcb", pcb_out="placed.kicad_pcb")
        self.assertEqual(place_argv[:4], ["--pcb-in", "board.kicad_pcb", "--place", "missing"])
        self.assertIn("--floorplan", place_argv)
        self.assertIn("--place-rounds", place_argv)
        self.assertIn("7", place_argv)
        self.assertTrue(_emitted_flags(place_argv) <= _cli_cpp_options())

        ctrl = pt.PluginTabsController(s, board_path="/tmp/demo.kicad_pcb")
        self.assertIn("--place", ctrl.place_cli_args(pcb_out="/tmp/placed.kicad_pcb"))

        # Validation rejects invalid User.* layer, place_rounds out of range, and floorplan with place_mode='off'.
        bad = pt.PluginTabSettings()
        bad.route.guide_layers = ["F.Cu"]
        with self.assertRaisesRegex(pt.ValidationError, "User"):
            bad.validate()
        bad = pt.PluginTabSettings()
        bad.route.floorplan = "fp.json"
        with self.assertRaisesRegex(pt.ValidationError, "floorplan"):
            bad.validate()
        with self.assertRaisesRegex(pt.ValidationError, "PluginTabSettings"):
            pt.build_place_cli_args_from_settings({}, "b.kicad_pcb")

    def test_native_zone_apply_guard_lifted_when_host_supports_zone_commit(self):
        class ZoneCapableLive(MockLiveBoard):
            def __init__(self, board_path, *, zone_support=True):
                super().__init__(board_path)
                self._zone_support = zone_support

            def supports_native_zone_commit(self):
                return self._zone_support

        with tempfile.TemporaryDirectory() as d:
            proj = os.path.join(d, "proj")
            os.makedirs(proj)
            board = os.path.join(proj, "demo.kicad_pcb")
            open(board, "w", encoding="utf-8").close()

            s_planes = pt.apply_preset(pt.PluginTabSettings(), "power_plane")
            s_planes.route.place_mode = "missing"
            live_ok = ZoneCapableLive(board, zone_support=True)
            req = pt.build_preview_request(s_planes, board, workdir=os.path.join(d, "w_ok"), live=live_ok)
            self.assertTrue(req["native_zone_commit_supported"])
            self.assertFalse(req["native_zone_changes_unsupported_by_live_apply"])
            self.assertIsNotNone(req["place_cli_args"])
            self.assertIn("--place", req["place_cli_args"])

            before_snap = {"board": "demo", "pads": [], "copper_items": []}
            after_snap = {"board": "demo", "pads": [], "copper_items": []}
            changes = {
                "add": [
                    {"kind": "zone", "net": "GND", "layers": ["In1.Cu"], "outline": [[0, 0], [1000000, 0], [1000000, 1000000]]},
                ],
                "remove": [],
                "skipped": [],
            }
            clean_drc = {
                "kicad_version": "10.0.9",
                "coordinate_units": "mm",
                "included_severities": ["error", "warning"],
                "violations": [],
                "unconnected_items": [],
            }
            prev = rp.build_route_preview(
                "demo", "route_unrouted", before_snap, after_snap,
                before_drc=clean_drc, after_drc=clean_drc,
                reviewed_changes=changes, board_revision=req["initial_state"]["board_revision"],
                zones_refilled=True,
            )
            ctrl = pt.create_preview_controller(req, prev, live=live_ok, reviewed_changes=changes)
            self.assertTrue(ctrl.check_apply_readiness()["can_apply"])
            res = ctrl.apply()
            self.assertTrue(res["applied"])
            self.assertEqual(len(live_ok.commits), 1)
            self.assertEqual(len(live_ok.copper), 1)
            live_ok.undo()
            self.assertEqual(live_ok.copper, [])

            # Older host without zone commit support still blocks Apply cleanly.
            live_old = ZoneCapableLive(board, zone_support=False)
            req_old = pt.build_preview_request(s_planes, board, workdir=os.path.join(d, "w_old"), live=live_old)
            self.assertFalse(req_old["native_zone_commit_supported"])
            self.assertTrue(req_old["native_zone_changes_unsupported_by_live_apply"])
            ctrl_old = pt.create_preview_controller(req_old, prev, live=live_old, reviewed_changes=changes)
            self.assertFalse(ctrl_old.check_apply_readiness()["can_apply"])
            self.assertFalse(ctrl_old.apply()["applied"])
            self.assertEqual(live_old.commits, [])

    def test_interactive_wx_settings_tabs_commit_edits_and_drive_autoroute_or_plan(self):
        with tempfile.TemporaryDirectory() as d:
            board = os.path.join(d, "b.kicad_pcb")
            open(board, "w", encoding="utf-8").close()
            ctrl = pt.PluginTabsController(board_path=board)

            wx_auto = FakeInteractiveTabsWx(
                click_label="Run Autoroute (--autoroute)",
                edits={
                    "Parallel bus corridors": True,
                    "choice:hard": "hard",
                    "choice:missing": "missing",
                },
            )
            act = pt.open_tabs_dialog(ctrl, wx=wx_auto)
            self.assertEqual(act, "autoroute")
            self.assertTrue(ctrl.settings.route.bus_corridors)
            self.assertEqual(ctrl.settings.route.guide_mode, "hard")
            self.assertEqual(ctrl.settings.route.place_mode, "missing")

            wx_plan = FakeInteractiveTabsWx(click_label="Run Plan (--plan)")
            self.assertEqual(pt.open_tabs_dialog(ctrl, wx=wx_plan), "plan")

            # Invalid integer input reports an error and keeps action cancelled.
            wx_bad = FakeInteractiveTabsWx(
                click_label="Preview Route",
                edits={("text_val", "40"): "not-an-int"},
            )
            self.assertEqual(pt.open_tabs_dialog(ctrl, wx=wx_bad), "cancelled")
            self.assertTrue(any("Invalid setting value" in m[0] for m in wx_bad.messages))
            self.assertTrue(any(tab.title + " / " + field.label in wx_bad.messages[0][0]
                                for tab in pt.TAB_SPECIFICATIONS for field in tab.fields))

            # Cover editor value formatting/parsing helpers directly.
            self.assertEqual(hr_ui.WxUi._format_editor_value("list", ["A", "B"]), "A, B")
            self.assertEqual(hr_ui.WxUi._format_editor_value("map", {"B.Cu": 2.0, "F.Cu": 1.0}), "B.Cu=2.0, F.Cu=1.0")
            self.assertEqual(
                hr_ui.WxUi._parse_editor_value(pt.FieldSpec("x", "X", "map"), "F.Cu=1.5, route=true"),
                {"F.Cu": 1.5, "route": True},
            )
            with self.assertRaises(ValueError):
                hr_ui.WxUi._parse_editor_value(pt.FieldSpec("x", "X", "map"), "bad_entry")


if __name__ == "__main__":
    unittest.main()
