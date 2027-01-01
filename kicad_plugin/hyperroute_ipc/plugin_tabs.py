# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Headless 8-tab KiCad IPC plugin state, per-project settings persistence,
declarative JSON routing plan conversion, and route-preview integration (Plan item 72, PR 2).

All business logic lives here with Python stdlib only and zero GUI dependency so it can be
verified headlessly without KiCad or a display. Optional wxPython dialog binding lives in
`hr_ui.WxUi.settings_tabs` (routed through `hr_ui.make_ui()` so `HYPERROUTE_UI=none` and
headless display failures fall back safely to `LogUi`).

The eight KRT-parity tabs are:
  1. auto            Whole-board preset selector, single-verdict & improvement-gate toggles.
  2. route           Wide-batch, parallel A*, global route, portfolio, threads, iterations,
                     live viewer, checkpoints, watchdog, initial session, incremental scope.
  3. rules_advanced  Strict sizes (default), no-neckdown classes, keep-away, per-layer cost
                     multipliers, protected nets, obstacle zones, disclosed fab escalation.
  4. differential    Joint vs lead-and-follow mode, target impedance/skew, return-via check.
  5. fanout          Escape planner/lanes, BGA/QFN escape controls, partial-span via spec.
  6. planes          Auto planes, explicit NET:LAYER planes, via sharing, solid nets,
                     per-net currents, temp rise, stitching, refill verification & recovery.
  7. matching_audit  Length/time matching, groups, impedance/SI/hygiene audits, teardrops,
                     max drill limit, selective-color HTML audit report export.
  8. log_plan        Declarative schema_version=1 JSON plan preview/load/save (strict
                     unknown-key rejection), replayable CLI command, rolling log viewer.
"""
from collections import deque
import copy
from dataclasses import asdict, dataclass, field
import hashlib
import json
import math
import os
import shlex
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.realpath(__file__))
for _cand in (HERE, os.path.join(HERE, "..", "..", "tools")):
    if os.path.exists(os.path.join(_cand, "kicad_roundtrip.py")):
        _abs = os.path.abspath(_cand)
        if _abs not in sys.path:
            sys.path.insert(0, _abs)
        break
if HERE not in sys.path:
    sys.path.insert(0, HERE)

SCHEMA_VERSION = 1
SETTINGS_FILENAME = ".hyperroute-settings.json"
ROUTING_PLAN_KIND = "hyperroute_routing_plan"

AUTO_PRESETS = (
    "standard",
    "fast_wide_batch",
    "power_plane",
    "high_completeness_portfolio",
)
INCREMENTAL_SCOPES = (
    "all",
    "selected_nets",
    "selected_parts",
    "unrouted_only",
)
FAB_TIERS = ("none", "standard", "advanced", "auto")
FAB_ESCALATIONS = ("none", "disclosed_stepdown", "disclosed_with_pro_writeback")
DIFF_ROUTING_MODES = ("joint", "lead_and_follow")
BGA_ESCAPE_MODES = ("off", "auto", "dogbone", "channel", "via_in_pad")
QFN_ESCAPE_MODES = ("off", "auto", "straight", "fan45", "under_pad")
VIA_SPANS = ("through", "blind", "buried", "micro", "custom")
REPLAY_SHELLS = ("posix", "cmd", "powershell")
PREVIEW_ACTIONS = ("route_unrouted", "route_selected_nets", "reroute_selected_parts")
GUIDE_MODES = ("soft", "hard")
PLACE_MODES = ("off", "missing", "all")
USER_GUIDE_LAYERS = frozenset({
    "Dwgs.User",
    "User.Drawings",
    "Cmts.User",
    "User.Comments",
    "Eco1.User",
    "User.Eco1",
    "Eco2.User",
    "User.Eco2",
    "User.1",
    "User.2",
    "User.3",
    "User.4",
    "User.5",
    "User.6",
    "User.7",
    "User.8",
    "User.9",
})
# Shell metacharacters that cmd.exe interprets even inside list2cmdline output (see tools/hidden.py).
_CMD_UNSAFE_CHARS = frozenset('"%!^&|<>()\r\n')

TAB_KEYS = (
    "auto",
    "route",
    "rules_advanced",
    "differential",
    "fanout",
    "planes",
    "matching_audit",
    "log_plan",
)
PLAN_STAGE_IDS = (
    "rules",
    "planes",
    "fanout",
    "differential",
    "route",
    "matching_audit",
)

# Exact subset of `src/cli.cpp` options emitted by `build_cli_args()` and standalone
# mode builders (cross-checked in `tests/python/test_plugin_tabs.py` against
# `tools/check_options.py`).
SUPPORTED_CLI_OPTIONS = frozenset({
    "--add-teardrops",
    "--teardrop-options",
    "--allow-partial-vias",
    "--audit-board",
    "--audit-json",
    "--auto-planes",
    "--autoroute",
    "--bus-corridors",
    "--checkpoint",
    "--clearance-margin-um",
    "--drop-dangling",
    "--escape-lanes",
    "--escape-planner",
    "--fab-tier",
    "--floorplan",
    "--global-route",
    "--guide-layer",
    "--guide-mode",
    "--initial-session",
    "--input",
    "--keep-away",
    "--layer-cost",
    "--length-group",
    "--length-report",
    "--live",
    "--live-port",
    "--match-lengths",
    "--max-drill-mm",
    "--max-iterations",
    "--neckdown-um",
    "--net-current",
    "--net-layers",
    "--no-escape-planner",
    "--no-incremental",
    "--no-neckdown-classes",
    "--no-wide-batch",
    "--obstacle-zones",
    "--only-nets",
    "--only-parts",
    "--output",
    "--parallel-astar",
    "--pcb-in",
    "--pcb-out",
    "--place",
    "--place-report",
    "--place-rounds",
    "--plan",
    "--plan-report",
    "--plane",
    "--plane-share",
    "--plane-solid-nets",
    "--portfolio",
    "--qfn-escape",
    "--repair-hygiene",
    "--report",
    "--report-html",
    "--reroute-nets",
    "--save-plan",
    "--skip-net",
    "--stitch-spacing-mm",
    "--strict-sizes",
    "--temp-rise-c",
    "--threads",
    "--time-limit-s",
    "--time-matching",
    "--verbose",
    "--watchdog-s",
    "--wide-batch",
})


class ValidationError(ValueError):
    """Structured validation error with field path and human-readable reason."""

    def __init__(self, field_path, reason):
        self.field = str(field_path)
        self.reason = str(reason)
        msg = "%s: %s" % (self.field, self.reason) if self.field else self.reason
        super().__init__(msg)


# ---------------------------------------------------------------------------
# Strict primitive & path validators
# ---------------------------------------------------------------------------

def _check_dict(value, path):
    if not isinstance(value, dict):
        raise ValidationError(path, "must be a JSON object")
    return value


def _check_unknown_keys(mapping, allowed, path):
    _check_dict(mapping, path)
    extra = sorted(set(mapping.keys()) - set(allowed))
    if extra:
        raise ValidationError(path, "unknown key(s): %s" % ", ".join(extra))


def _check_bool(value, path):
    if not isinstance(value, bool):
        raise ValidationError(path, "must be a boolean")
    return value


def _check_int(value, path, *, minimum=None, maximum=None):
    if isinstance(value, bool) or not isinstance(value, int):
        raise ValidationError(path, "must be an integer")
    if minimum is not None and value < minimum:
        raise ValidationError(path, "must be >= %d, got %d" % (minimum, value))
    if maximum is not None and value > maximum:
        raise ValidationError(path, "must be <= %d, got %d" % (maximum, value))
    return value


def _check_float(value, path, *, minimum=None, maximum=None, exclusive_min=None):
    if isinstance(value, bool) or not isinstance(value, (int, float)):
        raise ValidationError(path, "must be a number")
    f = float(value)
    if not math.isfinite(f):
        raise ValidationError(path, "must be a finite number")
    if exclusive_min is not None and f <= exclusive_min:
        raise ValidationError(path, "must be > %s, got %s" % (_fmt_num(exclusive_min), _fmt_num(f)))
    if minimum is not None and f < minimum:
        raise ValidationError(path, "must be >= %s, got %s" % (_fmt_num(minimum), _fmt_num(f)))
    if maximum is not None and f > maximum:
        raise ValidationError(path, "must be <= %s, got %s" % (_fmt_num(maximum), _fmt_num(f)))
    return f


def _check_str(value, path):
    if not isinstance(value, str):
        raise ValidationError(path, "must be a string")
    return value


def _check_choice(value, path, choices):
    _check_str(value, path)
    if value not in choices:
        raise ValidationError(path, "must be one of %s, got %r" % (", ".join(choices), value))
    return value


def _check_str_list(value, path):
    if not isinstance(value, list):
        raise ValidationError(path, "must be a list of strings")
    out = []
    for idx, item in enumerate(value):
        if not isinstance(item, str) or not item.strip():
            raise ValidationError("%s[%d]" % (path, idx), "must be a non-empty string")
        if "\n" in item or "\r" in item:
            raise ValidationError("%s[%d]" % (path, idx), "must not contain newline characters")
        out.append(item.strip())
    return out


def _check_user_guide_layers(value, path):
    layers = _check_str_list(value, path)
    for idx, layer in enumerate(layers):
        if layer not in USER_GUIDE_LAYERS:
            raise ValidationError(
                "%s[%d]" % (path, idx),
                "must be a KiCad User.* layer (e.g. User.Drawings, User.1), got %r" % (layer,),
            )
    return layers


def _check_layer_costs(value, path):
    _check_dict(value, path)
    out = {}
    for k in sorted(value.keys()):
        if not isinstance(k, str) or not k.strip():
            raise ValidationError(path, "layer name must be a non-empty string")
        out[k.strip()] = _check_float(value[k], "%s.%s" % (path, k.strip()), exclusive_min=0.0)
    return out


def _check_stage_order(value, path):
    if not isinstance(value, list) or not value:
        raise ValidationError(path, "must be a non-empty list of stage IDs")
    seen = set()
    out = []
    for idx, item in enumerate(value):
        sid = _check_choice(item, "%s[%d]" % (path, idx), PLAN_STAGE_IDS)
        if sid in seen:
            raise ValidationError("%s[%d]" % (path, idx), "duplicate stage %r" % (sid,))
        seen.add(sid)
        out.append(sid)
    return out


def _check_stage_enabled_map(value, path):
    _check_dict(value, path)
    out = {}
    for k in sorted(value.keys()):
        sid = _check_choice(k, path, PLAN_STAGE_IDS)
        out[sid] = _check_bool(value[k], "%s.%s" % (path, sid))
    return out


def _fmt_num(val):
    f = float(val)
    if f == 0.0:
        return "0"
    if f.is_integer():
        return str(int(f))
    return repr(f)


def _check_colon_spec(spec, path, left_label, right_label):
    if ":" not in spec:
        raise ValidationError(path, "must use %s:%s format, got %r" % (left_label, right_label, spec))
    left, right = spec.split(":", 1)
    if not left.strip() or not right.strip():
        raise ValidationError(path, "must have non-empty %s and %s in %r" % (left_label, right_label, spec))


def _check_net_current_spec(spec, path):
    if "=" not in spec:
        raise ValidationError(path, "must use NET=AMPS format, got %r" % (spec,))
    net, amps_s = spec.split("=", 1)
    if not net.strip():
        raise ValidationError(path, "net name must be non-empty in %r" % (spec,))
    try:
        amps = float(amps_s.strip())
    except ValueError as exc:
        raise ValidationError(path, "current must be a positive number in %r" % (spec,)) from exc
    if not math.isfinite(amps) or amps <= 0.0:
        raise ValidationError(path, "current must be > 0 A in %r" % (spec,))


def _canonical_path(path):
    return os.path.normcase(os.path.realpath(os.path.abspath(path)))


def _same_path_or_file(path_a, path_b):
    """True if two paths resolve to the same canonical path or existing filesystem inode."""
    if _canonical_path(path_a) == _canonical_path(path_b):
        return True
    if os.path.exists(path_a) and os.path.exists(path_b):
        try:
            return os.path.samefile(path_a, path_b)
        except OSError:
            return False
    return False


# ---------------------------------------------------------------------------
# Eight Parity Tab Dataclasses
# ---------------------------------------------------------------------------

@dataclass
class AutoTabSettings:
    preset: str = "standard"
    # Multi-stage orchestrator gates (opt-in; single-invocation CLI does not enforce them).
    single_verdict: bool = False
    improvement_gate: bool = False
    rollback_on_regression: bool = False

    def validate(self):
        _check_choice(self.preset, "auto.preset", AUTO_PRESETS)
        _check_bool(self.single_verdict, "auto.single_verdict")
        _check_bool(self.improvement_gate, "auto.improvement_gate")
        _check_bool(self.rollback_on_regression, "auto.rollback_on_regression")


@dataclass
class RouteTabSettings:
    wide_batch: bool = False
    parallel_astar: bool = False
    global_route: bool = False
    bus_corridors: bool = False
    guide_layers: list = field(default_factory=list)
    guide_mode: str = "soft"
    place_mode: str = "off"
    place_rounds: int = 4
    floorplan: str = ""
    portfolio: int = 1
    threads: int = 0
    max_iterations: int = 40
    clearance_scale: float = 1.0  # Optional route-stage parameter in a version 1 plan.
    # Default 0 = unlimited wall-clock budget for deterministic replay across machines/threads.
    time_limit_s: int = 0
    live: bool = False
    live_port: int = 0
    checkpoint: str = ""
    watchdog_s: int = 0
    initial_session: str = ""
    incremental_scope: str = "all"
    incremental: bool = True
    drop_dangling: bool = False
    only_nets: list = field(default_factory=list)
    only_parts: list = field(default_factory=list)
    reroute_nets: list = field(default_factory=list)
    skip_nets: list = field(default_factory=list)

    def validate(self):
        _check_bool(self.wide_batch, "route.wide_batch")
        _check_bool(self.parallel_astar, "route.parallel_astar")
        _check_bool(self.global_route, "route.global_route")
        _check_bool(self.bus_corridors, "route.bus_corridors")
        self.guide_layers = _check_user_guide_layers(self.guide_layers, "route.guide_layers")
        _check_choice(self.guide_mode, "route.guide_mode", GUIDE_MODES)
        _check_choice(self.place_mode, "route.place_mode", PLACE_MODES)
        _check_int(self.place_rounds, "route.place_rounds", minimum=1, maximum=20)
        _check_str(self.floorplan, "route.floorplan")
        if self.floorplan.strip() and self.place_mode == "off":
            raise ValidationError("route.floorplan", "cannot combine floorplan with place_mode='off'")
        _check_int(self.portfolio, "route.portfolio", minimum=1, maximum=16)
        _check_int(self.threads, "route.threads", minimum=0, maximum=256)
        self.clearance_scale = _check_float(self.clearance_scale, "route.clearance_scale", minimum=1.0)
        _check_int(self.max_iterations, "route.max_iterations", minimum=1, maximum=10000)
        _check_int(self.time_limit_s, "route.time_limit_s", minimum=0)
        _check_bool(self.live, "route.live")
        _check_int(self.live_port, "route.live_port", minimum=0, maximum=65535)
        _check_str(self.checkpoint, "route.checkpoint")
        _check_int(self.watchdog_s, "route.watchdog_s", minimum=0)
        _check_str(self.initial_session, "route.initial_session")
        _check_choice(self.incremental_scope, "route.incremental_scope", INCREMENTAL_SCOPES)
        _check_bool(self.incremental, "route.incremental")
        _check_bool(self.drop_dangling, "route.drop_dangling")
        self.only_nets = _check_str_list(self.only_nets, "route.only_nets")
        self.only_parts = _check_str_list(self.only_parts, "route.only_parts")
        self.reroute_nets = _check_str_list(self.reroute_nets, "route.reroute_nets")
        self.skip_nets = _check_str_list(self.skip_nets, "route.skip_nets")


@dataclass
class RulesAdvancedTabSettings:
    strict_sizes: bool = True
    no_neckdown_classes: list = field(default_factory=list)
    keep_away: list = field(default_factory=list)
    layer_cost_multipliers: dict = field(default_factory=dict)
    protect_nets: list = field(default_factory=list)
    obstacle_zones: list = field(default_factory=list)
    fab_tier: str = "none"
    fab_escalation: str = "none"
    neckdown_um: float = 1000.0
    clearance_margin_um: float = 10.0

    def validate(self):
        _check_bool(self.strict_sizes, "rules_advanced.strict_sizes")
        self.no_neckdown_classes = _check_str_list(
            self.no_neckdown_classes, "rules_advanced.no_neckdown_classes"
        )
        self.keep_away = _check_str_list(self.keep_away, "rules_advanced.keep_away")
        for idx, spec in enumerate(self.keep_away):
            _check_colon_spec(spec, "rules_advanced.keep_away[%d]" % idx, "GROUP_A", "GROUP_B")
        self.layer_cost_multipliers = _check_layer_costs(
            self.layer_cost_multipliers, "rules_advanced.layer_cost_multipliers"
        )
        self.protect_nets = _check_str_list(self.protect_nets, "rules_advanced.protect_nets")
        self.obstacle_zones = _check_str_list(self.obstacle_zones, "rules_advanced.obstacle_zones")
        _check_choice(self.fab_tier, "rules_advanced.fab_tier", FAB_TIERS)
        _check_choice(self.fab_escalation, "rules_advanced.fab_escalation", FAB_ESCALATIONS)
        if self.strict_sizes and self.fab_escalation != "none":
            raise ValidationError(
                "rules_advanced.fab_escalation",
                "disclosed fab-tier escalation requires strict_sizes=False",
            )
        self.neckdown_um = _check_float(self.neckdown_um, "rules_advanced.neckdown_um", minimum=0.0)
        self.clearance_margin_um = _check_float(
            self.clearance_margin_um, "rules_advanced.clearance_margin_um", minimum=0.0
        )


@dataclass
class DifferentialTabSettings:
    enabled: bool = False
    routing_mode: str = "joint"
    target_impedance_ohm: float = 90.0
    impedance_tolerance_pct: float = 10.0
    max_skew_ps: float = 5.0
    max_skew_mm: float = 0.5
    return_via_check: bool = True
    pairs: list = field(default_factory=list)

    def validate(self):
        _check_bool(self.enabled, "differential.enabled")
        _check_choice(self.routing_mode, "differential.routing_mode", DIFF_ROUTING_MODES)
        self.target_impedance_ohm = _check_float(
            self.target_impedance_ohm, "differential.target_impedance_ohm", exclusive_min=0.0
        )
        self.impedance_tolerance_pct = _check_float(
            self.impedance_tolerance_pct,
            "differential.impedance_tolerance_pct",
            minimum=0.0,
            maximum=50.0,
        )
        self.max_skew_ps = _check_float(self.max_skew_ps, "differential.max_skew_ps", minimum=0.0)
        self.max_skew_mm = _check_float(self.max_skew_mm, "differential.max_skew_mm", minimum=0.0)
        _check_bool(self.return_via_check, "differential.return_via_check")
        self.pairs = _check_str_list(self.pairs, "differential.pairs")


@dataclass
class FanoutTabSettings:
    escape_planner: bool = False
    escape_lanes: bool = False
    bga_escape_mode: str = "auto"
    qfn_escape_mode: str = "auto"
    bga_refs: list = field(default_factory=list)
    qfn_refs: list = field(default_factory=list)
    via_span: str = "through"
    via_span_layers: str = ""

    def validate(self):
        _check_bool(self.escape_planner, "fanout.escape_planner")
        _check_bool(self.escape_lanes, "fanout.escape_lanes")
        _check_choice(self.bga_escape_mode, "fanout.bga_escape_mode", BGA_ESCAPE_MODES)
        _check_choice(self.qfn_escape_mode, "fanout.qfn_escape_mode", QFN_ESCAPE_MODES)
        self.bga_refs = _check_str_list(self.bga_refs, "fanout.bga_refs")
        self.qfn_refs = _check_str_list(self.qfn_refs, "fanout.qfn_refs")
        _check_choice(self.via_span, "fanout.via_span", VIA_SPANS)
        _check_str(self.via_span_layers, "fanout.via_span_layers")
        if self.via_span == "custom" and not self.via_span_layers.strip():
            raise ValidationError("fanout.via_span_layers", "required when via_span is 'custom'")
        if self.via_span_layers.strip():
            _check_colon_spec(self.via_span_layers.strip(), "fanout.via_span_layers", "TOP_LAYER", "BOT_LAYER")


@dataclass
class PlanesTabSettings:
    auto_planes: bool = False
    planes: list = field(default_factory=list)
    plane_share_um: float = 0.0
    plane_solid_nets: list = field(default_factory=list)
    net_currents: list = field(default_factory=list)
    temp_rise_c: float = 10.0
    stitch_spacing_mm: float = 0.0
    verify_refill: bool = True
    starved_thermal_recovery: bool = False

    def validate(self):
        _check_bool(self.auto_planes, "planes.auto_planes")
        self.planes = _check_str_list(self.planes, "planes.planes")
        for idx, spec in enumerate(self.planes):
            _check_colon_spec(spec, "planes.planes[%d]" % idx, "NET", "LAYER")
            if "," in spec:
                raise ValidationError(
                    "planes.planes[%d]" % idx,
                    "comma-containing --plane spec %r is ambiguous because hyperroute splits --plane on commas"
                    % (spec,),
                )
        self.plane_share_um = _check_float(self.plane_share_um, "planes.plane_share_um", minimum=0.0)
        self.plane_solid_nets = _check_str_list(self.plane_solid_nets, "planes.plane_solid_nets")
        self.net_currents = _check_str_list(self.net_currents, "planes.net_currents")
        for idx, spec in enumerate(self.net_currents):
            _check_net_current_spec(spec, "planes.net_currents[%d]" % idx)
        self.temp_rise_c = _check_float(self.temp_rise_c, "planes.temp_rise_c", exclusive_min=0.0)
        self.stitch_spacing_mm = _check_float(
            self.stitch_spacing_mm, "planes.stitch_spacing_mm", minimum=0.0
        )
        _check_bool(self.verify_refill, "planes.verify_refill")
        _check_bool(self.starved_thermal_recovery, "planes.starved_thermal_recovery")


@dataclass
class MatchingAuditTabSettings:
    match_lengths: bool = False
    time_matching: bool = False
    length_groups: list = field(default_factory=list)
    impedance_audit: bool = False
    si_audit: bool = False
    hygiene_audit: bool = False
    add_teardrops: bool = False
    teardrop_options: str = ""
    max_drill_mm: float = 0.0
    html_audit_report: str = ""
    html_selective_color: bool = True

    def validate(self):
        _check_bool(self.match_lengths, "matching_audit.match_lengths")
        _check_bool(self.time_matching, "matching_audit.time_matching")
        self.length_groups = _check_str_list(self.length_groups, "matching_audit.length_groups")
        _check_bool(self.impedance_audit, "matching_audit.impedance_audit")
        _check_bool(self.si_audit, "matching_audit.si_audit")
        _check_bool(self.hygiene_audit, "matching_audit.hygiene_audit")
        _check_bool(self.add_teardrops, "matching_audit.add_teardrops")
        _check_str(self.teardrop_options, "matching_audit.teardrop_options")
        self.max_drill_mm = _check_float(self.max_drill_mm, "matching_audit.max_drill_mm", minimum=0.0)
        _check_str(self.html_audit_report, "matching_audit.html_audit_report")
        _check_bool(self.html_selective_color, "matching_audit.html_selective_color")


@dataclass
class LogPlanTabSettings:
    plan_path: str = ""
    save_plan_path: str = ""
    report_path: str = ""
    verbose: bool = False
    max_log_lines: int = 500
    stage_order: list = field(default_factory=lambda: list(PLAN_STAGE_IDS))
    stage_enabled: dict = field(default_factory=dict)

    def validate(self):
        _check_str(self.plan_path, "log_plan.plan_path")
        _check_str(self.save_plan_path, "log_plan.save_plan_path")
        _check_str(self.report_path, "log_plan.report_path")
        if self.plan_path and self.save_plan_path and _same_path_or_file(self.save_plan_path, self.plan_path):
            raise ValidationError("log_plan.save_plan_path", "must differ from log_plan.plan_path")
        _check_bool(self.verbose, "log_plan.verbose")
        _check_int(self.max_log_lines, "log_plan.max_log_lines", minimum=10, maximum=50000)
        self.stage_order = _check_stage_order(self.stage_order, "log_plan.stage_order")
        self.stage_enabled = _check_stage_enabled_map(self.stage_enabled, "log_plan.stage_enabled")


_TAB_CLASSES = {
    "auto": AutoTabSettings,
    "route": RouteTabSettings,
    "rules_advanced": RulesAdvancedTabSettings,
    "differential": DifferentialTabSettings,
    "fanout": FanoutTabSettings,
    "planes": PlanesTabSettings,
    "matching_audit": MatchingAuditTabSettings,
    "log_plan": LogPlanTabSettings,
}


def _check_pin_constraints(rules):
    if not isinstance(rules, list):
        raise ValidationError("pin_constraints", "expected a list")
    targets = set()
    for i, rule in enumerate(rules):
        path = "pin_constraints[%d]" % i
        _check_unknown_keys(rule, ("net", "class", "topology", "order", "hub", "max_stub_mm", "delays"), path)
        if ("net" in rule) == ("class" in rule):
            raise ValidationError(path, "specify one net or class")
        key = "net" if "net" in rule else "class"
        target = (key, _check_str(rule[key], path + "." + key))
        if not target[1].strip() or target in targets:
            raise ValidationError(path, "empty or duplicate target")
        targets.add(target)
        topology = _check_choice(rule.get("topology"), path + ".topology", ("chain", "star", "tee"))
        order = rule.get("order", [])
        _check_str_list(order, path + ".order")
        if topology == "star":
            if order or not _check_str(rule.get("hub"), path + ".hub").strip():
                raise ValidationError(path, "a star requires a hub and no order")
        elif "hub" in rule or len(order) < 2 or len(set(order)) != len(order) or (topology == "tee" and len(order) != 3):
            raise ValidationError(path, "specify distinct pins in order and no hub, exactly three pins for a tee")
        if "max_stub_mm" in rule:
            _check_float(rule["max_stub_mm"], path + ".max_stub_mm", minimum=0)
        delays = rule.get("delays", [])
        if not isinstance(delays, list):
            raise ValidationError(path + ".delays", "expected a list")
        pairs = set()
        for j, delay in enumerate(delays):
            dp = "%s.delays[%d]" % (path, j)
            _check_unknown_keys(delay, ("from", "to", "min_ps", "max_ps"), dp)
            pair = frozenset(_check_str(delay.get(k), dp + "." + k) for k in ("from", "to"))
            if (len(pair) != 2 or pair in pairs or any(not pin.strip() for pin in pair)
                    or (order and not pair.issubset(order))):
                raise ValidationError(dp, "invalid or duplicate pin pair")
            pairs.add(pair)
            low = _check_float(delay.get("min_ps"), dp + ".min_ps", minimum=0)
            _check_float(delay.get("max_ps"), dp + ".max_ps", minimum=low)


@dataclass
class PluginTabSettings:
    """Complete state of all 8 KiCad IPC plugin parity tabs."""

    auto: AutoTabSettings = field(default_factory=AutoTabSettings)
    route: RouteTabSettings = field(default_factory=RouteTabSettings)
    rules_advanced: RulesAdvancedTabSettings = field(default_factory=RulesAdvancedTabSettings)
    differential: DifferentialTabSettings = field(default_factory=DifferentialTabSettings)
    fanout: FanoutTabSettings = field(default_factory=FanoutTabSettings)
    planes: PlanesTabSettings = field(default_factory=PlanesTabSettings)
    matching_audit: MatchingAuditTabSettings = field(default_factory=MatchingAuditTabSettings)
    log_plan: LogPlanTabSettings = field(default_factory=LogPlanTabSettings)
    pin_constraints: list = field(default_factory=list)

    def validate(self):
        _check_pin_constraints(self.pin_constraints)
        for key in TAB_KEYS:
            getattr(self, key).validate()
        return self

    def to_dict(self):
        self.validate()
        payload = {"schema_version": SCHEMA_VERSION}
        if self.pin_constraints:
            payload["pin_constraints"] = copy.deepcopy(self.pin_constraints)
        for key in TAB_KEYS:
            tab_data = asdict(getattr(self, key))
            if key == "rules_advanced":
                tab_data["layer_cost_multipliers"] = {
                    k: tab_data["layer_cost_multipliers"][k]
                    for k in sorted(tab_data["layer_cost_multipliers"])
                }
            elif key == "log_plan":
                tab_data["stage_enabled"] = {
                    k: tab_data["stage_enabled"][k]
                    for k in sorted(tab_data["stage_enabled"])
                }
            payload[key] = tab_data
        return payload

    @classmethod
    def from_dict(cls, data):
        _check_unknown_keys(data, ("schema_version", "pin_constraints") + TAB_KEYS, "settings")
        ver = data.get("schema_version")
        if isinstance(ver, bool) or ver != SCHEMA_VERSION:
            raise ValidationError(
                "settings.schema_version",
                "expected schema_version=%d, got %r" % (SCHEMA_VERSION, ver),
            )
        kwargs = {"pin_constraints": copy.deepcopy(data.get("pin_constraints", []))}
        for key in TAB_KEYS:
            tab_cls = _TAB_CLASSES[key]
            raw_tab = data.get(key, {})
            allowed = tuple(tab_cls.__dataclass_fields__.keys())
            _check_unknown_keys(raw_tab, allowed, key)
            kwargs[key] = tab_cls(**raw_tab)
        return cls(**kwargs).validate()


# ---------------------------------------------------------------------------
# Headless Tab Specifications (UI Descriptor Table)
# ---------------------------------------------------------------------------

@dataclass(frozen=True)
class FieldSpec:
    name: str
    label: str
    kind: str  # "bool", "int", "float", "str", "choice", "list", "map"
    choices: tuple = ()
    unit: str = ""
    help_text: str = ""


@dataclass(frozen=True)
class TabSpec:
    key: str
    title: str
    description: str
    fields: tuple


TAB_SPECIFICATIONS = (
    TabSpec(
        key="auto",
        title="Auto",
        description="Whole-board preset selector and grading/verdict gates.",
        fields=(
            FieldSpec("preset", "Whole-board preset", "choice", AUTO_PRESETS),
            FieldSpec("single_verdict", "Emit single designer verdict", "bool"),
            FieldSpec("improvement_gate", "Enable stage improvement gate", "bool"),
            FieldSpec("rollback_on_regression", "Rollback stage on regression", "bool"),
        ),
    ),
    TabSpec(
        key="route",
        title="Route",
        description="Core routing engine, parallelism, checkpoints, live viewer, and incremental scope.",
        fields=(
            FieldSpec("wide_batch", "Wide-batch Jacobi routing (--wide-batch)", "bool"),
            FieldSpec("parallel_astar", "Parallel A* (--parallel-astar)", "bool"),
            FieldSpec("global_route", "Coarse global router (--global-route)", "bool"),
            FieldSpec("bus_corridors", "Parallel bus corridors (--bus-corridors)", "bool"),
            FieldSpec("guide_layers", "User.* guide layers (--guide-layer)", "list"),
            FieldSpec("guide_mode", "Guide corridor mode (--guide-mode)", "choice", GUIDE_MODES),
            FieldSpec("place_mode", "Closed-loop placement mode (--place)", "choice", PLACE_MODES),
            FieldSpec("place_rounds", "Placement correction rounds (--place-rounds)", "int"),
            FieldSpec("floorplan", "Floorplan JSON path (--floorplan)", "str"),
            FieldSpec("portfolio", "Deterministic portfolio size (--portfolio)", "int"),
            FieldSpec("threads", "Worker threads (0 = auto, --threads)", "int"),
            FieldSpec("max_iterations", "Max negotiation iterations (--max-iterations)", "int"),
            FieldSpec("clearance_scale", "Clearance factor for the route stage (--plan)", "float"),
            FieldSpec("time_limit_s", "Optional wall-clock limit (0 = unlimited)", "int", unit="s"),
            FieldSpec("live", "Enable live browser viewer (--live)", "bool"),
            FieldSpec("live_port", "Live viewer port (0 = auto, --live-port)", "int"),
            FieldSpec("checkpoint", "Checkpoint path (--checkpoint)", "str"),
            FieldSpec("watchdog_s", "Watchdog timeout (0 = off, --watchdog-s)", "int", unit="s"),
            FieldSpec("initial_session", "Initial session path (--initial-session)", "str"),
            FieldSpec("incremental_scope", "Incremental scope", "choice", INCREMENTAL_SCOPES),
            FieldSpec("incremental", "Keep existing copper (--incremental)", "bool"),
            FieldSpec("drop_dangling", "Drop dangling copper (--drop-dangling)", "bool"),
            FieldSpec("only_nets", "Only nets (--only-nets)", "list"),
            FieldSpec("only_parts", "Only parts (--only-parts)", "list"),
            FieldSpec("reroute_nets", "Reroute nets (--reroute-nets)", "list"),
            FieldSpec("skip_nets", "Skip nets (--skip-net)", "list"),
        ),
    ),
    TabSpec(
        key="rules_advanced",
        title="Rules/Advanced",
        description="Design rules, neckdown control, keep-away, layer costs, and disclosed fab escalation.",
        fields=(
            FieldSpec("strict_sizes", "Strict sizes (default on)", "bool"),
            FieldSpec("no_neckdown_classes", "No-neckdown classes", "list"),
            FieldSpec("keep_away", "Keep-away rules", "list"),
            FieldSpec("layer_cost_multipliers", "Per-layer cost multipliers", "map"),
            FieldSpec("protect_nets", "Protected nets", "list"),
            FieldSpec("obstacle_zones", "Obstacle zones", "list"),
            FieldSpec("fab_tier", "Fab capability tier", "choice", FAB_TIERS),
            FieldSpec("fab_escalation", "Disclosed fab-tier escalation", "choice", FAB_ESCALATIONS),
            FieldSpec("neckdown_um", "Neckdown zone radius (--neckdown-um)", "float", unit="um"),
            FieldSpec("clearance_margin_um", "Clearance safety margin (--clearance-margin-um)", "float", unit="um"),
        ),
    ),
    TabSpec(
        key="differential",
        title="Differential",
        description="Coupled differential pair routing, impedance/skew targets, and return-via checks.",
        fields=(
            FieldSpec("enabled", "Enable differential pair routing", "bool"),
            FieldSpec("routing_mode", "Pair routing mode", "choice", DIFF_ROUTING_MODES),
            FieldSpec("target_impedance_ohm", "Target differential impedance", "float", unit="ohm"),
            FieldSpec("impedance_tolerance_pct", "Impedance tolerance", "float", unit="%"),
            FieldSpec("max_skew_ps", "Max intra-pair skew (delay)", "float", unit="ps"),
            FieldSpec("max_skew_mm", "Max intra-pair skew (length)", "float", unit="mm"),
            FieldSpec("return_via_check", "Check ground return vias", "bool"),
            FieldSpec("pairs", "Explicit differential pairs", "list"),
        ),
    ),
    TabSpec(
        key="fanout",
        title="Fanout",
        description="BGA/QFN package escapes, directional escape lanes, and partial-span vias.",
        fields=(
            FieldSpec("escape_planner", "Fine-pitch escape planner (--escape-planner)", "bool"),
            FieldSpec("escape_lanes", "Directional escape lanes", "bool"),
            FieldSpec("bga_escape_mode", "BGA escape mode", "choice", BGA_ESCAPE_MODES),
            FieldSpec("qfn_escape_mode", "QFN escape mode", "choice", QFN_ESCAPE_MODES),
            FieldSpec("bga_refs", "BGA footprint references", "list"),
            FieldSpec("qfn_refs", "QFN footprint references", "list"),
            FieldSpec("via_span", "Partial-span via type", "choice", VIA_SPANS),
            FieldSpec("via_span_layers", "Via span layer pair (TOP:BOT)", "str"),
        ),
    ),
    TabSpec(
        key="planes",
        title="Planes",
        description="Automatic/explicit power planes, via sharing, current sizing, stitching, and refill checks.",
        fields=(
            FieldSpec("auto_planes", "Auto-detect power/GND planes (--auto-planes)", "bool"),
            FieldSpec("planes", "Explicit NET:LAYER planes (--plane)", "list"),
            FieldSpec("plane_share_um", "Plane via sharing radius (--plane-share)", "float", unit="um"),
            FieldSpec("plane_solid_nets", "Solid-connect plane nets (--plane-solid-nets)", "list"),
            FieldSpec("net_currents", "Per-net current specs NET=AMPS", "list"),
            FieldSpec("temp_rise_c", "Allowed temperature rise", "float", unit="C"),
            FieldSpec("stitch_spacing_mm", "Plane stitching via pitch", "float", unit="mm"),
            FieldSpec("verify_refill", "Verify KiCad zone refill", "bool"),
            FieldSpec("starved_thermal_recovery", "Recover starved thermal pads", "bool"),
        ),
    ),
    TabSpec(
        key="matching_audit",
        title="Matching/Audit",
        description="Length/delay matching, electrical & hygiene audits, teardrops, drill limits, and HTML report.",
        fields=(
            FieldSpec("match_lengths", "Enable length matching", "bool"),
            FieldSpec("time_matching", "Delay/time matching", "bool"),
            FieldSpec("length_groups", "Length matching groups", "list"),
            FieldSpec("impedance_audit", "Run stackup impedance audit", "bool"),
            FieldSpec("si_audit", "Run signal-integrity reference/return audit", "bool"),
            FieldSpec("hygiene_audit", "Run copper/mask/silk hygiene audit", "bool"),
            FieldSpec("add_teardrops", "Add teardrops", "bool"),
            FieldSpec("teardrop_options", "Teardrop settings (key=value,key=value)", "str"),
            FieldSpec("max_drill_mm", "Max drill diameter (0 = off)", "float", unit="mm"),
            FieldSpec("html_audit_report", "Selective-color HTML audit report path", "str"),
            FieldSpec("html_selective_color", "Selective-color highlighting in HTML audit", "bool"),
        ),
    ),
    TabSpec(
        key="log_plan",
        title="Log/Plan",
        description="Declarative JSON routing plan preview/load/save, replayable CLI command, and rolling log.",
        fields=(
            FieldSpec("plan_path", "Input routing plan JSON", "str"),
            FieldSpec("save_plan_path", "Save routing plan JSON", "str"),
            FieldSpec("report_path", "JSON route report path (--report)", "str"),
            FieldSpec("verbose", "Verbose router output (--verbose)", "bool"),
            FieldSpec("max_log_lines", "Rolling log viewer capacity", "int"),
            FieldSpec("stage_order", "Pipeline stage execution order", "list"),
            FieldSpec("stage_enabled", "Explicit per-stage enablement overrides", "map"),
        ),
    ),
)

TAB_SPEC_BY_KEY = {spec.key: spec for spec in TAB_SPECIFICATIONS}


# ---------------------------------------------------------------------------
# Whole-Board Presets
# ---------------------------------------------------------------------------

def apply_preset(settings, preset_name):
    """Return a new validated PluginTabSettings configured for `preset_name`.

    Always resets all shared preset-managed options before applying the chosen preset's
    changes so preset results never depend on the previously selected preset. Every preset
    toggles only options accepted by `src/cli.cpp` today.
    """
    _check_choice(preset_name, "auto.preset", AUTO_PRESETS)
    out = PluginTabSettings.from_dict(settings.to_dict())

    # Reset all shared preset-managed fields before applying the chosen preset.
    out.auto.preset = preset_name
    out.auto.single_verdict = False
    out.auto.improvement_gate = False
    out.auto.rollback_on_regression = False
    out.route.wide_batch = False
    out.route.parallel_astar = False
    out.route.global_route = False
    out.route.portfolio = 1
    out.route.max_iterations = 40
    out.planes.auto_planes = False
    out.planes.verify_refill = True
    out.planes.starved_thermal_recovery = False
    out.planes.stitch_spacing_mm = 0.0
    out.fanout.escape_planner = False
    out.fanout.escape_lanes = False
    for sid in ("route", "planes", "fanout"):
        out.log_plan.stage_enabled.pop(sid, None)

    if preset_name == "fast_wide_batch":
        out.route.wide_batch = True
        out.route.max_iterations = 20
    elif preset_name == "power_plane":
        out.planes.auto_planes = True
        out.planes.verify_refill = True
    elif preset_name == "high_completeness_portfolio":
        out.route.portfolio = 4
        out.route.parallel_astar = True
        out.route.global_route = True
        out.fanout.escape_planner = True
    return out.validate()


# ---------------------------------------------------------------------------
# Per-Project Settings Persistence (NEVER inside .kicad_pcb)
# ---------------------------------------------------------------------------

def _atomic_write_text(path, text, *, prefix=".hyperroute-tmp-", suffix=".tmp"):
    """Write `text` to a fresh temporary file and atomically replace `path` (never following
    an existing symlink or truncating an existing hardlink target)."""
    parent = os.path.dirname(os.path.abspath(path))
    os.makedirs(parent, exist_ok=True)
    fd, tmp_path = tempfile.mkstemp(prefix=prefix, suffix=suffix, dir=parent)
    try:
        with os.fdopen(fd, "w", encoding="utf-8", newline="\n") as f:
            f.write(text)
            f.flush()
            os.fsync(f.fileno())
        os.replace(tmp_path, path)
    except Exception:
        if os.path.exists(tmp_path):
            try:
                os.remove(tmp_path)
            except OSError:
                pass
        raise
    return path


def _atomic_write_json(path, payload):
    text = json.dumps(payload, indent=2, sort_keys=True, ensure_ascii=True) + "\n"
    return _atomic_write_text(path, text, prefix=".hyperroute-tmp-", suffix=".json")


def project_settings_path(board_or_dir_path):
    """Resolve `<project_dir>/.hyperroute-settings.json` outside any `.kicad_pcb` file.

    - If `board_or_dir_path` ends with `.kicad_pcb`, returns `<dirname>/.hyperroute-settings.json`.
    - If it ends with `.json` (explicit settings file path), returns it directly.
    - Otherwise treats it as a project directory and returns `<dir>/.hyperroute-settings.json`.
    """
    if not isinstance(board_or_dir_path, str) or not board_or_dir_path.strip():
        raise ValidationError("path", "board or project directory path must be a non-empty string")
    norm = os.path.abspath(board_or_dir_path)
    lower = norm.lower()
    if lower.endswith(".kicad_pcb"):
        return os.path.join(os.path.dirname(norm), SETTINGS_FILENAME)
    if lower.endswith(".json"):
        return norm
    return os.path.join(norm, SETTINGS_FILENAME)


def save_project_settings(settings, path_or_board, *, allow_board_redirect=True):
    """Atomically write per-project settings to `.hyperroute-settings.json` (never `.kicad_pcb`)."""
    if not isinstance(settings, PluginTabSettings):
        raise ValidationError("settings", "must be a PluginTabSettings instance")
    if not allow_board_redirect and isinstance(path_or_board, str) and (
        path_or_board.lower().endswith(".kicad_pcb")
        or os.path.realpath(os.path.abspath(path_or_board)).lower().endswith(".kicad_pcb")
    ):
        raise ValidationError("path", "settings must never be written into a .kicad_pcb file")
    target = project_settings_path(path_or_board)
    if os.path.realpath(os.path.abspath(target)).lower().endswith(".kicad_pcb"):
        raise ValidationError("path", "settings path must never resolve to a .kicad_pcb file")
    payload = settings.to_dict()
    return _atomic_write_json(target, payload)


def load_project_settings(path_or_board):
    """Load per-project settings with strict schema/unknown-key validation; defaults if absent."""
    target = project_settings_path(path_or_board)
    if not os.path.exists(target):
        return PluginTabSettings()
    try:
        with open(target, encoding="utf-8") as f:
            raw = json.load(f)
    except (OSError, ValueError) as exc:
        raise ValidationError("settings", "could not read %s: %s" % (target, exc)) from exc
    return PluginTabSettings.from_dict(raw)


# ---------------------------------------------------------------------------
# Stage Enablement & CLI Support Accounting
# ---------------------------------------------------------------------------

def _derived_stage_enabled(settings, stage_id):
    if stage_id in ("rules", "route"):
        return True
    if stage_id == "planes":
        p = settings.planes
        return bool(p.auto_planes or p.planes or p.net_currents or p.stitch_spacing_mm > 0.0 or p.starved_thermal_recovery)
    if stage_id == "fanout":
        f = settings.fanout
        return bool(
            f.escape_planner
            or f.escape_lanes
            or f.bga_escape_mode != "auto"
            or f.qfn_escape_mode != "auto"
            or f.bga_refs
            or f.qfn_refs
            or f.via_span != "through"
        )
    if stage_id == "differential":
        return bool(settings.differential.enabled)
    if stage_id == "matching_audit":
        m = settings.matching_audit
        return bool(
            m.match_lengths
            or m.time_matching
            or m.length_groups
            or m.impedance_audit
            or m.si_audit
            or m.hygiene_audit
            or m.add_teardrops
            or m.max_drill_mm > 0.0
            or m.html_audit_report
        )
    raise ValidationError("stage.id", "unknown stage %r" % (stage_id,))


def effective_stage_enabled(settings, stage_id):
    """Return whether `stage_id` is active in `settings`, honoring explicit plan overrides."""
    if stage_id not in settings.log_plan.stage_order:
        return False
    overrides = settings.log_plan.stage_enabled
    if stage_id in overrides:
        return bool(overrides[stage_id])
    return _derived_stage_enabled(settings, stage_id)


def _has_noncanonical_active_stage_order(settings):
    active = [sid for sid in settings.log_plan.stage_order if effective_stage_enabled(settings, sid)]
    canonical_order = [sid for sid in PLAN_STAGE_IDS if sid in active]
    return active != canonical_order


def _is_explicit_no_escape_planner(fanout):
    """True when both BGA and QFN escapes are explicitly turned off (maps to --no-escape-planner)."""
    return (
        not fanout.escape_planner
        and fanout.bga_escape_mode == "off"
        and fanout.qfn_escape_mode == "off"
        and not fanout.bga_refs
        and not fanout.qfn_refs
    )


def _parse_distance_mm_token(tok, path):
    s = tok.strip()
    low = s.lower()
    scale = 1.0
    if low.endswith("um"):
        s = s[:-2].strip()
        scale = 0.001
    elif low.endswith("mm"):
        s = s[:-2].strip()
    try:
        val = float(s) * scale
    except ValueError as exc:
        raise ValidationError(path, "invalid distance token %r" % (tok,)) from exc
    if not math.isfinite(val) or val < 0.0:
        raise ValidationError(path, "distance must be finite >= 0 in %r" % (tok,))
    return val


def _format_keep_away_cli(spec, path):
    """Normalize a keep-away rule spec to `src/cli.cpp` GROUPA:GROUPB:MM[:SOFT_MM:PENALTY]."""
    parts = [p.strip() for p in spec.split(":")]
    idx = 0

    def _consume_group():
        nonlocal idx
        if idx >= len(parts) or not parts[idx]:
            raise ValidationError(path, "invalid keep-away group in %r" % (spec,))
        if parts[idx].lower() in ("class", "net"):
            if idx + 1 >= len(parts) or not parts[idx + 1]:
                raise ValidationError(path, "incomplete keep-away selector in %r" % (spec,))
            sel = parts[idx].lower() + ":" + parts[idx + 1]
            idx += 2
            return sel
        sel = parts[idx]
        idx += 1
        return sel

    grp_a = _consume_group()
    grp_b = _consume_group()
    rem = parts[idx:]
    if len(rem) not in (1, 3):
        raise ValidationError(path, "keep-away must end with MM or MM:SOFT_MM:PENALTY in %r" % (spec,))
    hard_mm = _parse_distance_mm_token(rem[0], path)
    if len(rem) == 1:
        if hard_mm <= 0.0:
            raise ValidationError(path, "keep-away distance must be > 0 in %r" % (spec,))
        return "%s:%s:%s" % (grp_a, grp_b, _fmt_num(hard_mm))
    soft_mm = _parse_distance_mm_token(rem[1], path)
    try:
        penalty = float(rem[2])
    except ValueError as exc:
        raise ValidationError(path, "invalid keep-away penalty %r" % (rem[2],)) from exc
    if not math.isfinite(penalty) or penalty < 0.0:
        raise ValidationError(path, "keep-away penalty must be finite >= 0 in %r" % (spec,))
    if hard_mm <= 0.0 and (soft_mm <= 0.0 or penalty <= 0.0):
        raise ValidationError(path, "keep-away needs positive MM or positive SOFT_MM and PENALTY in %r" % (spec,))
    return "%s:%s:%s:%s:%s" % (grp_a, grp_b, _fmt_num(hard_mm), _fmt_num(soft_mm), _fmt_num(penalty))


def _format_net_current_cli(spec):
    net, amps_s = spec.split("=", 1)
    return "%s:%sA" % (net.strip(), _fmt_num(float(amps_s.strip())))


def unsupported_cli_features(settings):
    """Return a sorted list of active parity-tab settings that `src/cli.cpp` does not yet parse."""
    if not isinstance(settings, PluginTabSettings):
        raise ValidationError("settings", "must be a PluginTabSettings instance")
    settings.validate()
    unsupported = []

    if settings.route.clearance_scale != 1.0 and not settings.log_plan.plan_path:
        unsupported.append("route.clearance_scale (requires --plan)")
    if _has_noncanonical_active_stage_order(settings):
        unsupported.append("log_plan.stage_order")

    if not effective_stage_enabled(settings, "route"):
        unsupported.append("route.disabled")

    if effective_stage_enabled(settings, "rules"):
        rules = settings.rules_advanced
        if rules.protect_nets:
            unsupported.append("rules_advanced.protect_nets")
        if rules.fab_escalation == "disclosed_with_pro_writeback":
            unsupported.append("rules_advanced.fab_escalation")
        if rules.fab_tier == "auto":
            unsupported.append("rules_advanced.fab_tier")
        elif rules.strict_sizes and rules.fab_tier != "none":
            unsupported.append("rules_advanced.fab_tier")
        elif not rules.strict_sizes and rules.fab_tier == "none":
            unsupported.append("rules_advanced.strict_sizes=False")

    if effective_stage_enabled(settings, "differential") and settings.differential.enabled:
        unsupported.append("differential.enabled")

    if effective_stage_enabled(settings, "fanout"):
        fanout = settings.fanout
        if not _is_explicit_no_escape_planner(fanout):
            if fanout.bga_escape_mode != "auto" or fanout.bga_refs:
                unsupported.append("fanout.bga_escape")
            if fanout.qfn_escape_mode not in ("auto", "under_pad") or fanout.qfn_refs:
                unsupported.append("fanout.qfn_escape")
        if fanout.via_span == "custom":
            unsupported.append("fanout.via_span")

    if effective_stage_enabled(settings, "planes"):
        planes = settings.planes
        if planes.temp_rise_c != 10.0 and not (1.0 <= planes.temp_rise_c <= 100.0):
            unsupported.append("planes.temp_rise_c")
        if planes.stitch_spacing_mm > 0.0 and not (0.5 <= planes.stitch_spacing_mm <= 1000.0):
            unsupported.append("planes.stitch_spacing_mm")
        if planes.starved_thermal_recovery:
            unsupported.append("planes.starved_thermal_recovery")

    if effective_stage_enabled(settings, "matching_audit"):
        ma = settings.matching_audit
        if ma.match_lengths:
            unsupported.append("matching_audit.match_lengths")
        if ma.time_matching:
            unsupported.append("matching_audit.time_matching")
        if ma.length_groups:
            unsupported.append("matching_audit.length_groups")

    return sorted(unsupported)


# ---------------------------------------------------------------------------
# CLI Command Synthesis (STRICTLY options parsed by src/cli.cpp)
# ---------------------------------------------------------------------------

def _encode_name_list_arg(flag, names, field_path, filename, selector_dir):
    """Encode a `name_list` CLI selector safely without splitting `,` or misinterpreting `@`.

    Matches `src/cli.cpp::name_list()` and `hr_core.router_args()`: names without `,` or a
    leading `@` can be comma-joined; names with `,` or leading `@` are written one-per-line
    to `@<selector_dir>/<filename>` (or rejected when no `selector_dir` is given).
    """
    ordered = sorted(names)
    needs_file = any(("," in n or n.startswith("@")) for n in ordered)
    if not needs_file:
        return [flag, ",".join(ordered)]
    if not selector_dir or not isinstance(selector_dir, str) or not selector_dir.strip():
        raise ValidationError(
            field_path,
            "selector names containing ',' or leading '@' require selector_dir to write an @FILE safely",
        )
    list_path = os.path.join(os.path.abspath(selector_dir), filename)
    _atomic_write_text(
        list_path,
        "".join(n + "\n" for n in ordered),
        prefix=".hyperroute-sel-",
        suffix=".tmp",
    )
    return [flag, "@" + list_path]


def build_cli_args(
    settings,
    dsn_path,
    ses_path,
    pcb_in=None,
    pcb_out=None,
    *,
    threads_override=None,
    selector_dir=None,
    allow_unsupported=False,
    net_layers=None,
    bus_corridors=False,
    guide_layers=None,
    guide_mode=None,
    audit_json=None,
    repair_hygiene=False,
    plan_report=None,
    strict_sizes_explicit=False,
    _preview_plan=None,
):
    """Synthesize a deterministic HyperRoute CLI argument vector using ONLY options accepted
    by `src/cli.cpp`.

    Raises `ValidationError` if any requested active option is not yet parsed by `src/cli.cpp`
    unless `allow_unsupported=True` (in which case only supported flags are emitted).
    """
    if not isinstance(settings, PluginTabSettings):
        raise ValidationError("settings", "must be a PluginTabSettings instance")
    settings.validate()

    if not isinstance(dsn_path, str) or not dsn_path.strip():
        raise ValidationError("dsn_path", "must be a non-empty path")
    if not isinstance(ses_path, str) or not ses_path.strip():
        raise ValidationError("ses_path", "must be a non-empty path")
    if _same_path_or_file(dsn_path, ses_path):
        raise ValidationError("ses_path", "must differ from dsn_path")

    if pcb_in is not None and (not isinstance(pcb_in, str) or not pcb_in.strip()):
        raise ValidationError("pcb_in", "must be a non-empty path when provided")
    if pcb_out is not None:
        if not isinstance(pcb_out, str) or not pcb_out.strip():
            raise ValidationError("pcb_out", "must be a non-empty path when provided")
        if not pcb_in:
            raise ValidationError("pcb_out", "requires pcb_in")
        if _same_path_or_file(pcb_in, pcb_out):
            raise ValidationError("pcb_out", "must differ from pcb_in")

    if threads_override is not None:
        _check_int(threads_override, "threads_override", minimum=0, maximum=1024)

    lp = settings.log_plan
    if lp.report_path:
        if _same_path_or_file(lp.report_path, dsn_path):
            raise ValidationError("log_plan.report_path", "must differ from dsn_path")
        if pcb_in and _same_path_or_file(lp.report_path, pcb_in):
            raise ValidationError("log_plan.report_path", "must differ from pcb_in")
    if lp.save_plan_path:
        if _same_path_or_file(lp.save_plan_path, dsn_path):
            raise ValidationError("log_plan.save_plan_path", "must differ from dsn_path")
        if pcb_in and _same_path_or_file(lp.save_plan_path, pcb_in):
            raise ValidationError("log_plan.save_plan_path", "must differ from pcb_in")
        if lp.plan_path and _same_path_or_file(lp.save_plan_path, lp.plan_path):
            raise ValidationError("log_plan.save_plan_path", "must differ from log_plan.plan_path")

    route_active = effective_stage_enabled(settings, "route")
    if route_active:
        if settings.route.incremental_scope == "selected_nets" and not settings.route.only_nets:
            raise ValidationError("route.only_nets", "selected_nets scope requires non-empty only_nets")
        if settings.route.incremental_scope == "selected_parts" and not settings.route.only_parts:
            raise ValidationError("route.only_parts", "selected_parts scope requires non-empty only_parts")

    planes_active = effective_stage_enabled(settings, "planes")
    if planes_active and (settings.planes.auto_planes or settings.planes.planes):
        if not pcb_in or not pcb_out:
            raise ValidationError(
                "pcb_out",
                "automatic or explicit plane generation requires both pcb_in and pcb_out so generated zones are not lost",
            )

    matching_active = effective_stage_enabled(settings, "matching_audit")
    ma = settings.matching_audit
    needs_audit = bool(
        (matching_active and (ma.impedance_audit or ma.si_audit or ma.hygiene_audit or ma.html_audit_report))
        or audit_json
    )
    needs_pcb_mutate = bool((matching_active and ma.add_teardrops) or repair_hygiene)
    if needs_pcb_mutate and (not pcb_in or not pcb_out):
        raise ValidationError("pcb_out", "--add-teardrops and --repair-hygiene require both pcb_in and pcb_out")
    if needs_audit and not pcb_in:
        raise ValidationError("pcb_in", "board audit and HTML/JSON audit reports require pcb_in")
    eff_bus_corridors = bool(bus_corridors or (route_active and settings.route.bus_corridors))
    eff_guide_layers = (
        list(guide_layers)
        if guide_layers is not None
        else (list(settings.route.guide_layers) if route_active else [])
    )
    if eff_guide_layers:
        eff_guide_layers = _check_user_guide_layers(eff_guide_layers, "guide_layers")
        if not pcb_in:
            raise ValidationError("pcb_in", "--guide-layer requires pcb_in")
    eff_guide_mode = guide_mode
    if eff_guide_mode is not None:
        _check_choice(eff_guide_mode, "guide_mode", GUIDE_MODES)
    elif route_active and settings.route.guide_mode != "soft":
        eff_guide_mode = settings.route.guide_mode
    if net_layers:
        net_layers = _check_str_list(list(net_layers), "net_layers")
    for out_path_val, out_field in (
        (ma.html_audit_report if matching_active else "", "matching_audit.html_audit_report"),
        (audit_json or "", "audit_json"),
        (plan_report or "", "plan_report"),
    ):
        if out_path_val:
            if _same_path_or_file(out_path_val, dsn_path):
                raise ValidationError(out_field, "must differ from dsn_path")
            if pcb_in and _same_path_or_file(out_path_val, pcb_in):
                raise ValidationError(out_field, "must differ from pcb_in")

    auto_orchestrate = bool(
        settings.auto.single_verdict or settings.auto.improvement_gate or settings.auto.rollback_on_regression
    )
    if plan_report and not (auto_orchestrate or lp.plan_path or settings.pin_constraints):
        raise ValidationError("plan_report", "--plan-report requires --autoroute or log_plan.plan_path")

    if not allow_unsupported:
        missing = unsupported_cli_features(settings)
        if missing:
            raise ValidationError(
                "cli",
                "setting(s) not yet supported by hyperroute CLI: %s" % ", ".join(missing),
            )

    args = ["--input", dsn_path, "--output", ses_path]
    if pcb_in:
        args += ["--pcb-in", pcb_in]
    if pcb_out:
        args += ["--pcb-out", pcb_out]

    # Multi-stage orchestrator / declarative plan flags (Item 72)
    if lp.plan_path and selector_dir and _preview_plan is None:
        _preview_plan = _selected_plan(settings)
    if lp.plan_path and _preview_plan is None:
        if settings.pin_constraints:
            _selected_plan(settings)
        args += ["--plan", lp.plan_path]
    elif settings.pin_constraints or _preview_plan is not None:
        # Freeze the plan whose digest the preview shows. A later edit to the
        # selected file must not change the job or remove a delay window.
        if not selector_dir:
            if _preview_plan is None:
                raise ValidationError("pin_constraints", "replay requires selector_dir or a saved input plan")
            selector_dir = tempfile.mkdtemp(prefix="hyperroute-replay-")
        plan = _preview_plan if _preview_plan is not None else settings_to_routing_plan(settings)
        if _preview_plan is None:
            _check_plan_options(plan)
        prefix = "selected-" if lp.plan_path else "pins-"
        plan_file = os.path.join(selector_dir, prefix + _document_sha256(plan) + ".json")
        for path in (dsn_path, ses_path, pcb_in, pcb_out, lp.plan_path, lp.report_path, lp.save_plan_path, plan_report):
            if path and _same_path_or_file(path, plan_file):
                raise ValidationError("pin_constraints", "staged plan must differ from inputs and outputs")
        args += ["--plan", _atomic_write_text(os.path.abspath(plan_file), _document_json(plan))]
    elif auto_orchestrate:
        args.append("--autoroute")
    if lp.save_plan_path:
        args += ["--save-plan", lp.save_plan_path]
    if plan_report:
        args += ["--plan-report", plan_report]

    # Route stage (only src/cli.cpp flags)
    if route_active:
        route = settings.route
        if route.wide_batch:
            args.append("--wide-batch")
        if route.parallel_astar:
            args.append("--parallel-astar")
        if route.global_route:
            args.append("--global-route")
        if route.portfolio > 1:
            args += ["--portfolio", str(route.portfolio)]
        eff_threads = route.threads if threads_override is None else threads_override
        if eff_threads > 0:
            args += ["--threads", str(eff_threads)]
        # src/cli.cpp defaults --wide-batch to 20 passes when --max-iterations is omitted,
        # so emit --max-iterations explicitly whenever wide_batch is enabled.
        if route.wide_batch or route.max_iterations != 40:
            args += ["--max-iterations", str(route.max_iterations)]
        if route.time_limit_s > 0:
            args += ["--time-limit-s", str(route.time_limit_s)]
        if route.live_port > 0:
            args += ["--live-port", str(route.live_port)]
        elif route.live:
            args.append("--live")
        if route.checkpoint:
            args.append("--checkpoint")
        if route.watchdog_s > 0:
            args += ["--watchdog-s", str(route.watchdog_s)]
        if route.initial_session:
            args += ["--initial-session", route.initial_session]
        if eff_bus_corridors:
            args.append("--bus-corridors")
        for gl in eff_guide_layers:
            args += ["--guide-layer", gl]
        if eff_guide_mode is not None:
            args += ["--guide-mode", eff_guide_mode]
        if not route.incremental:
            args.append("--no-incremental")
        if route.drop_dangling or route.incremental_scope == "selected_parts":
            args.append("--drop-dangling")
        if route.only_nets:
            args += _encode_name_list_arg(
                "--only-nets", route.only_nets, "route.only_nets", "only_nets.txt", selector_dir
            )
        if route.only_parts:
            args += _encode_name_list_arg(
                "--only-parts", route.only_parts, "route.only_parts", "only_parts.txt", selector_dir
            )
        if route.reroute_nets:
            args += _encode_name_list_arg(
                "--reroute-nets", route.reroute_nets, "route.reroute_nets", "reroute_nets.txt", selector_dir
            )
        for net in sorted(route.skip_nets):
            args += ["--skip-net", net]

    # Rules stage (only src/cli.cpp flags)
    if effective_stage_enabled(settings, "rules"):
        rules = settings.rules_advanced
        if rules.strict_sizes:
            if strict_sizes_explicit:
                args.append("--strict-sizes")
        elif rules.fab_tier in ("standard", "advanced") and rules.fab_escalation != "disclosed_with_pro_writeback":
            args += ["--fab-tier", rules.fab_tier]
        if rules.no_neckdown_classes:
            args += ["--no-neckdown-classes", ",".join(sorted(rules.no_neckdown_classes))]
        for idx, spec in enumerate(rules.keep_away):
            args += ["--keep-away", _format_keep_away_cli(spec, "rules_advanced.keep_away[%d]" % idx)]
        for layer_name in sorted(rules.layer_cost_multipliers):
            args += ["--layer-cost", "%s:%s" % (layer_name, _fmt_num(rules.layer_cost_multipliers[layer_name]))]
        for nl_spec in (net_layers or ()):
            args += ["--net-layers", nl_spec]
        if rules.obstacle_zones:
            args.append("--obstacle-zones")
        if rules.neckdown_um != 1000.0:
            args += ["--neckdown-um", _fmt_num(rules.neckdown_um)]
        if rules.clearance_margin_um != 10.0:
            args += ["--clearance-margin-um", _fmt_num(rules.clearance_margin_um)]

    # Fanout stage (only src/cli.cpp flags)
    if effective_stage_enabled(settings, "fanout"):
        fanout = settings.fanout
        if fanout.escape_planner:
            args.append("--escape-planner")
        elif _is_explicit_no_escape_planner(fanout):
            args.append("--no-escape-planner")
        if fanout.escape_lanes:
            args.append("--escape-lanes")
        if fanout.qfn_escape_mode == "under_pad" and not fanout.qfn_refs:
            args.append("--qfn-escape")
        if fanout.via_span in ("blind", "buried", "micro"):
            args.append("--allow-partial-vias")

    # Planes stage (only src/cli.cpp flags)
    if effective_stage_enabled(settings, "planes"):
        planes = settings.planes
        if planes.auto_planes:
            args.append("--auto-planes")
        for spec in planes.planes:
            args += ["--plane", spec]
        if planes.plane_share_um > 0.0:
            args += ["--plane-share", _fmt_num(planes.plane_share_um)]
        if planes.plane_solid_nets:
            args += _encode_name_list_arg(
                "--plane-solid-nets",
                planes.plane_solid_nets,
                "planes.plane_solid_nets",
                "plane_solid_nets.txt",
                selector_dir,
            )
        for nc_spec in planes.net_currents:
            args += ["--net-current", _format_net_current_cli(nc_spec)]
        if planes.temp_rise_c != 10.0 and 1.0 <= planes.temp_rise_c <= 100.0:
            args += ["--temp-rise-c", _fmt_num(planes.temp_rise_c)]
        if 0.5 <= planes.stitch_spacing_mm <= 1000.0:
            args += ["--stitch-spacing-mm", _fmt_num(planes.stitch_spacing_mm)]

    # Matching / Audit stage (only src/cli.cpp flags)
    if matching_active or audit_json or repair_hygiene:
        if matching_active and (ma.impedance_audit or ma.si_audit or ma.hygiene_audit):
            args.append("--audit-board")
        if audit_json:
            args += ["--audit-json", audit_json]
        if matching_active and ma.html_audit_report:
            args += ["--report-html", ma.html_audit_report]
        if matching_active and ma.add_teardrops:
            args.append("--add-teardrops")
            if ma.teardrop_options:
                args += ["--teardrop-options", ma.teardrop_options]
        if repair_hygiene:
            args.append("--repair-hygiene")
        if matching_active and ma.max_drill_mm > 0.0:
            args += ["--max-drill-mm", _fmt_num(ma.max_drill_mm)]

    # Log/Plan execution flags (only src/cli.cpp flags)
    if lp.report_path:
        args += ["--report", lp.report_path]
    if lp.verbose:
        args.append("--verbose")

    return args


def build_place_cli_args(
    pcb_in,
    *,
    mode="missing",
    pcb_out=None,
    floorplan=None,
    place_rounds=None,
    place_report=None,
    threads=None,
    auto_planes=False,
):
    """Build CLI args for standalone closed-loop placement (--place / --floorplan)."""
    if not isinstance(pcb_in, str) or not pcb_in.strip():
        raise ValidationError("pcb_in", "must be a non-empty .kicad_pcb path")
    _check_choice(mode, "mode", ("off", "missing", "all"))
    if mode == "off" and floorplan:
        raise ValidationError("floorplan", "cannot combine floorplan with mode='off'")
    args = ["--pcb-in", pcb_in, "--place", mode]
    if floorplan:
        args += ["--floorplan", floorplan]
    if place_rounds is not None:
        _check_int(place_rounds, "place_rounds", minimum=1, maximum=20)
        args += ["--place-rounds", str(place_rounds)]
    if pcb_out:
        if _same_path_or_file(pcb_in, pcb_out):
            raise ValidationError("pcb_out", "must differ from pcb_in")
        if floorplan and _same_path_or_file(floorplan, pcb_out):
            raise ValidationError("pcb_out", "must differ from floorplan")
        args += ["--pcb-out", pcb_out]
    if place_report:
        if _same_path_or_file(pcb_in, place_report):
            raise ValidationError("place_report", "must differ from pcb_in")
        if floorplan and _same_path_or_file(floorplan, place_report):
            raise ValidationError("place_report", "must differ from floorplan")
        if pcb_out and _same_path_or_file(pcb_out, place_report):
            raise ValidationError("place_report", "must differ from pcb_out")
        args += ["--place-report", place_report]
    if threads is not None and threads > 0:
        _check_int(threads, "threads", minimum=1, maximum=1024)
        args += ["--threads", str(threads)]
    if auto_planes:
        args.append("--auto-planes")
    return args


def build_place_cli_args_from_settings(
    settings,
    pcb_in,
    *,
    pcb_out=None,
    place_report=None,
    threads_override=None,
):
    """Build standalone placement CLI args from PluginTabSettings.route placement fields."""
    if not isinstance(settings, PluginTabSettings):
        raise ValidationError("settings", "must be a PluginTabSettings instance")
    settings.validate()
    eff_threads = settings.route.threads if threads_override is None else threads_override
    if eff_threads is not None:
        _check_int(eff_threads, "threads_override", minimum=0, maximum=1024)
    return build_place_cli_args(
        pcb_in,
        mode=settings.route.place_mode,
        pcb_out=pcb_out,
        floorplan=settings.route.floorplan or None,
        place_rounds=settings.route.place_rounds,
        place_report=place_report,
        threads=eff_threads if eff_threads else None,
        auto_planes=bool(effective_stage_enabled(settings, "planes") and settings.planes.auto_planes),
    )


def build_match_lengths_cli_args(
    pcb_in,
    *,
    output=None,
    time_matching=False,
    length_groups=None,
    length_report=None,
):
    """Build CLI args for standalone native .kicad_pcb length/delay matching."""
    if not isinstance(pcb_in, str) or not pcb_in.strip():
        raise ValidationError("pcb_in", "must be a non-empty .kicad_pcb path")
    args = ["--match-lengths", pcb_in]
    if output:
        if _same_path_or_file(pcb_in, output):
            raise ValidationError("output", "must differ from pcb_in")
        args += ["--output", output]
    if time_matching:
        args.append("--time-matching")
    for grp in _check_str_list(list(length_groups or ()), "length_groups"):
        args += ["--length-group", grp]
    if length_report:
        if _same_path_or_file(pcb_in, length_report):
            raise ValidationError("length_report", "must differ from pcb_in")
        if output and _same_path_or_file(output, length_report):
            raise ValidationError("length_report", "must differ from output")
        args += ["--length-report", length_report]
    return args


def _quote_powershell(token):
    return "'" + str(token).replace("'", "''") + "'"


def format_replay_command(
    settings,
    dsn_path,
    ses_path,
    *,
    router="hyperroute",
    pcb_in=None,
    pcb_out=None,
    threads_override=None,
    selector_dir=None,
    allow_unsupported=False,
    shell="posix",
):
    """Format a replayable CLI command string using explicit target-shell quoting rules.

    Supported `shell` targets:
      - `"posix"`:      POSIX `shlex.quote()` syntax (sh / bash / zsh).
      - `"cmd"`:        Windows Command Prompt (`subprocess.list2cmdline()`).
      - `"powershell"`: PowerShell `& 'exe' 'arg1' ...` single-quoted call syntax.
    """
    _check_choice(shell, "shell", REPLAY_SHELLS)
    argv = [router] + build_cli_args(
        settings,
        dsn_path,
        ses_path,
        pcb_in=pcb_in,
        pcb_out=pcb_out,
        threads_override=threads_override,
        selector_dir=selector_dir,
        allow_unsupported=allow_unsupported,
        _preview_plan=_selected_plan(settings),
    )
    if shell == "posix":
        return " ".join(shlex.quote(tok) for tok in argv)
    if shell == "cmd":
        for tok in argv:
            if any(ch in _CMD_UNSAFE_CHARS for ch in str(tok)):
                raise ValidationError(
                    "shell",
                    "cmd.exe replay cannot safely encode shell metacharacters in %r; use shell='powershell' or 'posix'"
                    % (tok,),
                )
        return subprocess.list2cmdline(argv)
    return "& " + " ".join(_quote_powershell(tok) for tok in argv)


# ---------------------------------------------------------------------------
# Declarative schema_version=1 JSON Routing Plan Conversion
# ---------------------------------------------------------------------------

_STAGE_TO_TAB = {
    "rules": "rules_advanced",
    "planes": "planes",
    "fanout": "fanout",
    "differential": "differential",
    "route": "route",
    "matching_audit": "matching_audit",
}
_PLAN_EXECUTION_KEYS = ("plan_path", "save_plan_path", "report_path", "verbose", "max_log_lines")


def settings_to_routing_plan(settings, *, normalize_threads=False):
    """Convert PluginTabSettings to a canonical schema_version=1 declarative JSON routing plan.

    Preserves custom stage ordering (`log_plan.stage_order`) and explicit per-stage
    enablement (`log_plan.stage_enabled`). When `normalize_threads=True`, sets `route.threads`
    to 0 in the plan so 1t and Nt runs can be compared for byte-identical routing intent.
    """
    if not isinstance(settings, PluginTabSettings):
        raise ValidationError("settings", "must be a PluginTabSettings instance")
    data = settings.to_dict()
    stages = []
    for stage_id in settings.log_plan.stage_order:
        tab_key = _STAGE_TO_TAB[stage_id]
        opts = dict(data[tab_key])
        if stage_id == "route":
            if opts["clearance_scale"] == 1.0:
                del opts["clearance_scale"]
            if normalize_threads:
                opts["threads"] = 0
        stages.append({
            "id": stage_id,
            "enabled": effective_stage_enabled(settings, stage_id),
            "options": opts,
        })
    execution = {k: data["log_plan"][k] for k in _PLAN_EXECUTION_KEYS}
    return {
        "schema_version": SCHEMA_VERSION,
        "kind": ROUTING_PLAN_KIND,
        **({"pin_constraints": data["pin_constraints"]} if "pin_constraints" in data else {}),
        "preset": data["auto"]["preset"],
        "gates": {
            "single_verdict": data["auto"]["single_verdict"],
            "improvement_gate": data["auto"]["improvement_gate"],
            "rollback_on_regression": data["auto"]["rollback_on_regression"],
            "zero_new_drc": True,
        },
        "stages": stages,
        "execution": execution,
    }


def routing_plan_to_settings(plan):
    """Validate a declarative schema_version=1 JSON routing plan (strict unknown-key rejection)
    and reconstruct the equivalent PluginTabSettings preserving stage order and enablement."""
    _check_unknown_keys(
        plan,
        ("schema_version", "kind", "preset", "gates", "stages", "execution", "pin_constraints"),
        "plan",
    )
    ver = plan.get("schema_version")
    if isinstance(ver, bool) or ver != SCHEMA_VERSION:
        raise ValidationError("plan.schema_version", "expected %d, got %r" % (SCHEMA_VERSION, ver))
    if plan.get("kind") != ROUTING_PLAN_KIND:
        raise ValidationError("plan.kind", "expected %r, got %r" % (ROUTING_PLAN_KIND, plan.get("kind")))

    preset = _check_choice(plan.get("preset", "standard"), "plan.preset", AUTO_PRESETS)

    gates = plan.get("gates")
    _check_unknown_keys(
        gates,
        ("single_verdict", "improvement_gate", "rollback_on_regression", "zero_new_drc"),
        "plan.gates",
    )
    if gates.get("zero_new_drc", True) is not True:
        raise ValidationError("plan.gates.zero_new_drc", "zero_new_drc gate must be true")

    raw_stages = plan.get("stages")
    if not isinstance(raw_stages, list) or not raw_stages:
        raise ValidationError("plan.stages", "must be a non-empty list of stage objects")

    seen_ids = set()
    stage_order = []
    stage_enabled = {}
    tab_dicts = {}
    for idx, st in enumerate(raw_stages):
        st_path = "plan.stages[%d]" % idx
        _check_unknown_keys(st, ("id", "enabled", "options"), st_path)
        sid = _check_choice(st.get("id"), st_path + ".id", PLAN_STAGE_IDS)
        if sid in seen_ids:
            raise ValidationError(st_path + ".id", "duplicate stage %r" % (sid,))
        seen_ids.add(sid)
        stage_order.append(sid)
        stage_enabled[sid] = _check_bool(st.get("enabled"), st_path + ".enabled")
        opts = _check_dict(st.get("options"), st_path + ".options")
        tab_key = _STAGE_TO_TAB[sid]
        tab_dicts[tab_key] = dict(opts)

    execution = plan.get("execution", {})
    _check_unknown_keys(execution, _PLAN_EXECUTION_KEYS, "plan.execution")
    log_plan_dict = dict(execution)
    log_plan_dict["stage_order"] = stage_order
    log_plan_dict["stage_enabled"] = {}

    settings_dict = {
        "schema_version": SCHEMA_VERSION,
        "auto": {
            "preset": preset,
            "single_verdict": gates.get("single_verdict", False),
            "improvement_gate": gates.get("improvement_gate", False),
            "rollback_on_regression": gates.get("rollback_on_regression", False),
        },
        "log_plan": log_plan_dict,
        "pin_constraints": plan.get("pin_constraints", []),
    }
    for tab_key in ("route", "rules_advanced", "differential", "fanout", "planes", "matching_audit"):
        settings_dict[tab_key] = tab_dicts.get(tab_key, {})

    settings = PluginTabSettings.from_dict(settings_dict)
    # Keep only overrides that differ from the imported options so default inactive stages
    # are not pinned to False when later presets or edits enable them.
    settings.log_plan.stage_enabled = {
        sid: explicit_enabled
        for sid, explicit_enabled in stage_enabled.items()
        if explicit_enabled != _derived_stage_enabled(settings, sid)
    }
    return settings.validate()


def _validate_document(plan):
    _check_dict(plan, "plan")
    if plan.get("kind", "hyperroute_pipeline_plan") != "hyperroute_pipeline_plan":
        routing_plan_to_settings(plan)
        return

    # Native stages have their own schema. Ask the same CLI that the plugin
    # runs to check the snapshot, without a board or a routing operation.
    # Its re-serialized output contains defaults. Keep the input document.
    import kicad_roundtrip as rt
    router = rt.find_router(HERE)
    if not router:
        raise ValidationError("plan", "native plan validation requires the HyperRoute executable (HYPERROUTE)")
    try:
        with tempfile.TemporaryDirectory(prefix="hyperroute-plan-") as folder:
            source = os.path.join(folder, "input.json")
            with open(source, "w", encoding="utf-8", newline="\n") as f:
                f.write(_document_json(plan))
            result = rt.run_hidden(
                [router, "--plan", source, "--save-plan", os.path.join(folder, "validated.json")],
                capture_output=True, encoding="utf-8", errors="replace",
            )
    except (OSError, ValueError) as exc:
        raise ValidationError("plan", "could not validate native plan: %s" % exc) from exc
    if result.returncode:
        raise ValidationError("plan", result.stderr.strip() or "native validation exited %d" % result.returncode)


def _document_json(plan):
    return json.dumps(plan, indent=2, sort_keys=True, ensure_ascii=True, allow_nan=False) + "\n"


def serialize_routing_plan(plan):
    """Canonical JSON for a validated native or plugin routing plan."""
    _validate_document(plan)
    return _document_json(plan)


def _document_sha256(plan):
    return hashlib.sha256(_document_json(plan).encode("utf-8")).hexdigest()


def plan_sha256(plan):
    """SHA-256 of the canonical serialized routing plan."""
    _validate_document(plan)
    return _document_sha256(plan)


def save_routing_plan(plan, path):
    """Atomically write a validated declarative JSON routing plan to `path`."""
    if not isinstance(path, str) or not path.strip():
        raise ValidationError("path", "plan path must be a non-empty string")
    abs_path = os.path.abspath(path)
    if abs_path.lower().endswith(".kicad_pcb") or os.path.realpath(abs_path).lower().endswith(".kicad_pcb"):
        raise ValidationError("path", "routing plan must never overwrite a .kicad_pcb file")
    _validate_document(plan)
    return _atomic_write_json(abs_path, plan)


def _check_plan_options(plan):
    """Reject requests that the plan runner cannot enforce. Keep saved tabs editable."""
    if plan.get("kind") != ROUTING_PLAN_KIND:
        return
    defaults = PluginTabSettings()
    unsupported = {
        "rules": ("keep_away", "obstacle_zones", "layer_cost_multipliers", "neckdown_um", "clearance_margin_um"),
        "planes": ("net_currents", "temp_rise_c", "stitch_spacing_mm", "starved_thermal_recovery"),
        "fanout": ("bga_escape_mode", "qfn_escape_mode", "via_span", "via_span_layers"),
        "differential": ("target_impedance_ohm", "impedance_tolerance_pct", "return_via_check"),
        "route": ("only_parts", "reroute_nets", "skip_nets", "time_limit_s", "watchdog_s", "live_port",
                  "live", "checkpoint", "initial_session", "incremental_scope"),
        "matching_audit": ("impedance_audit", "si_audit", "hygiene_audit", "max_drill_mm",
                           "html_audit_report", "html_selective_color"),
    }
    route_enabled = any(st["id"] == "route" and st["enabled"] for st in plan["stages"])
    for index, stage in enumerate(plan["stages"]):
        if not stage["enabled"]:
            continue
        if stage["id"] == "rules" and stage["options"].get("protect_nets") and not route_enabled:
            raise ValidationError("stages[%d].options.protect_nets" % index,
                                  "Net protection requires an enabled route stage.")
        tab = getattr(defaults, _STAGE_TO_TAB[stage["id"]])
        for key in unsupported[stage["id"]]:
            default = False if key == "return_via_check" else getattr(tab, key)
            if key in ("target_impedance_ohm", "impedance_tolerance_pct"):
                default = None
            if stage["options"].get(key, default) != default:
                raise ValidationError("stages[%d].options.%s" % (index, key),
                                      "The routing plan cannot enforce this option.")


def _selected_plan(settings):
    """Read the plan chosen in the input field without following paths inside it."""
    if not settings.log_plan.plan_path:
        return None
    plan = load_routing_plan(settings.log_plan.plan_path)
    _check_plan_options(plan)
    if settings.pin_constraints and plan.get("pin_constraints", []) != settings.pin_constraints:
        raise ValidationError("pin_constraints", "constraints differ from the selected plan")
    return plan


def load_routing_plan(path):
    """Load a plugin or native plan. Do not silently collapse duplicate keys."""
    def distinct_keys(pairs):
        obj = {}
        for key, value in pairs:
            if key in obj:
                raise ValueError("duplicate key %r" % key)
            obj[key] = value
        return obj

    try:
        with open(path, encoding="utf-8") as f:
            raw = json.load(f, object_pairs_hook=distinct_keys)
    except (OSError, ValueError) as exc:
        raise ValidationError("plan", "could not read %s: %s" % (path, exc)) from exc
    _validate_document(raw)
    return raw


# ---------------------------------------------------------------------------
# Rolling Log Viewer State (Log/Plan Tab)
# ---------------------------------------------------------------------------

class RollingLogBuffer:
    """Bounded deterministic FIFO log buffer for the Log/Plan tab."""

    def __init__(self, max_lines=500):
        _check_int(max_lines, "max_log_lines", minimum=10, maximum=50000)
        self._max_lines = max_lines
        self._lines = deque(maxlen=max_lines)
        self._total_appended = 0

    @property
    def max_lines(self):
        return self._max_lines

    @property
    def total_appended(self):
        return self._total_appended

    @property
    def dropped_lines(self):
        return max(0, self._total_appended - len(self._lines))

    def append(self, text):
        for line in str(text).splitlines() or [""]:
            self._lines.append(line)
            self._total_appended += 1

    def lines(self):
        return list(self._lines)

    def text(self):
        return "\n".join(self._lines)

    def clear(self):
        self._lines.clear()
        self._total_appended = 0

    def resize(self, new_max_lines):
        _check_int(new_max_lines, "max_log_lines", minimum=10, maximum=50000)
        kept = list(self._lines)[-new_max_lines:]
        self._max_lines = new_max_lines
        self._lines = deque(kept, maxlen=new_max_lines)


# ---------------------------------------------------------------------------
# Route Preview Safety Contract Integration (Item 63: Preview / Apply / Discard)
# ---------------------------------------------------------------------------

_SCOPE_TO_ACTION = {
    "all": "route_unrouted",
    "unrouted_only": "route_unrouted",
    "selected_nets": "route_selected_nets",
    "selected_parts": "reroute_selected_parts",
}


def _protected_live_files(board_path):
    stem = os.path.splitext(board_path)[0]
    return (
        board_path,
        stem + ".kicad_pro",
        stem + ".kicad_dru",
    )


def _reject_live_alias(dest_path, field_name, protected_files):
    if not dest_path:
        return
    for live_file in protected_files:
        if _same_path_or_file(dest_path, live_file):
            raise ValidationError(
                field_name,
                "writable destination %r must not alias live board or project rule file %r"
                % (dest_path, live_file),
            )


def _guard_recheck_destinations(stage_dir, board_path):
    """Guard RoutePreviewController.recheck_live_state() paths (<stage_dir>/_apply_recheck/recheck.*)
    against aliasing the live board directory or live board/project rule files."""
    if not stage_dir or not board_path:
        return
    abs_board = os.path.abspath(board_path)
    board_dir = os.path.dirname(abs_board)
    protected = _protected_live_files(abs_board)
    recheck_dir = os.path.join(os.path.abspath(stage_dir), "_apply_recheck")
    if _same_path_or_file(recheck_dir, board_dir):
        raise ValidationError(
            "workdir",
            "recheck directory %r must not alias the live board's own directory" % (recheck_dir,),
        )
    for ext in (".kicad_pcb", ".kicad_pro", ".kicad_dru"):
        _reject_live_alias(
            os.path.join(recheck_dir, "recheck" + ext),
            "workdir._apply_recheck.recheck" + ext,
            protected,
        )


def build_preview_request(
    settings,
    board_path,
    *,
    workdir=None,
    action=None,
    dsn_path=None,
    ses_path=None,
    live=None,
    copy_path=None,
    threads_override=None,
    allow_unsupported=False,
    current_settings=None,
):
    """Build a copy-based Preview/Apply/Discard request compatible with `route_preview.py`.

    Safety invariants enforced here:
    - Allocates a unique per-preview staging directory (`tempfile.mkdtemp`) when `workdir` is
      omitted so concurrent or same-named projects never collide.
    - Rejects any writable destination (board copy, DSN, SES, native PCB output, report,
      saved plan, checkpoint, HTML audit report) that aliases the live board or its project
      rule files by canonical `realpath` or existing-file identity (`os.path.samefile`).
    - Populates `only_nets` / `only_parts` from `live.selection()` for selected scopes (or
      rejects unconstrained selected-scope previews).
    - Read the editor rules before the copy of the saved project rules.
      This sequence keeps unsaved Board Setup changes separate from the project file.
    - Always requires `refill_zones=True` on comparison copies regardless of `verify_refill`.
    """
    if not isinstance(settings, PluginTabSettings):
        raise ValidationError("settings", "must be a PluginTabSettings instance")
    effective = PluginTabSettings.from_dict(settings.to_dict())
    selected = _selected_plan(effective)

    if not isinstance(board_path, str) or not board_path.strip():
        raise ValidationError("board_path", "must be a non-empty path")

    abs_board = os.path.abspath(board_path)
    board_dir = os.path.dirname(abs_board)
    board_name = os.path.splitext(os.path.basename(abs_board))[0] or "board"
    safe_prefix = "".join(ch if (ch.isalnum() or ch in "._-") else "_" for ch in board_name) or "board"
    protected = _protected_live_files(abs_board)

    if workdir is None:
        stage_dir = tempfile.mkdtemp(prefix="hyperroute-preview-%s-" % safe_prefix)
    else:
        if not isinstance(workdir, str) or not workdir.strip():
            raise ValidationError("workdir", "must be a non-empty directory path")
        stage_dir = os.path.abspath(workdir)
        if _same_path_or_file(stage_dir, board_dir):
            raise ValidationError("workdir", "must differ from the board's own directory")

    # Validate action override against configured scope BEFORE selection handling.
    scope = effective.route.incremental_scope
    scope_action = _SCOPE_TO_ACTION[scope]
    if action is not None:
        _check_choice(action, "action", PREVIEW_ACTIONS)
        if action != scope_action:
            raise ValidationError(
                "action",
                "action %r disagrees with route.incremental_scope=%r (expected %r)"
                % (action, scope, scope_action),
            )
    resolved_action = scope_action

    # Populate selected targets from live KiCad selection before CLI synthesis.
    if scope == "selected_nets" and not effective.route.only_nets:
        if live is not None and callable(getattr(live, "selection", None)):
            sel_nets, _ = live.selection()
            effective.route.only_nets = sorted({str(n).strip() for n in sel_nets if str(n).strip()})
        if not effective.route.only_nets:
            raise ValidationError(
                "route.only_nets",
                "selected_nets scope requires selected nets in KiCad or explicit route.only_nets",
            )
    elif scope == "selected_parts":
        if not effective.route.only_parts:
            if live is not None and callable(getattr(live, "selection", None)):
                _, sel_refs = live.selection()
                effective.route.only_parts = sorted({str(r).strip() for r in sel_refs if str(r).strip()})
            if not effective.route.only_parts:
                raise ValidationError(
                    "route.only_parts",
                    "selected_parts scope requires selected parts in KiCad or explicit route.only_parts",
                )
        effective.route.drop_dangling = True

    staging_copy = os.path.abspath(copy_path) if copy_path else os.path.join(stage_dir, board_name + ".kicad_pcb")
    staging_stem = os.path.splitext(staging_copy)[0]
    staging_pro = staging_stem + ".kicad_pro"
    staging_dru = staging_stem + ".kicad_dru"
    staging_dsn = os.path.abspath(dsn_path) if dsn_path else os.path.join(stage_dir, board_name + ".dsn")
    staging_ses = os.path.abspath(ses_path) if ses_path else os.path.join(stage_dir, board_name + ".ses")

    plan = selected if selected is not None else settings_to_routing_plan(effective)
    planes_active = effective_stage_enabled(effective, "planes")
    matching_active = effective_stage_enabled(effective, "matching_audit")
    stages = [stage for stage in plan["stages"] if stage.get("enabled", True)]
    needs_native_out = bool(
        any(stage.get("stage") in ("diff_pairs", "length_match")
            or stage.get("params", {}).get("teardrops") for stage in stages)
        or any(stage.get("id") == "planes" and any(stage.get("options", {}).get(key)
               for key in ("auto_planes", "planes", "verify_refill")) for stage in stages)
        or (planes_active and (effective.planes.auto_planes or effective.planes.planes))
        or (matching_active and effective.matching_audit.add_teardrops)
    )
    needs_native_in = bool(
        needs_native_out
        or (effective_stage_enabled(effective, "route") and bool(effective.route.guide_layers))
        or (effective_stage_enabled(effective, "route") and effective.route.place_mode != "off")
        or plan.get("pin_constraints")
        or any(stage.get("options", stage.get("params", {})).get("guide_layers") for stage in stages)
        or (
            matching_active
            and (
                effective.matching_audit.impedance_audit
                or effective.matching_audit.si_audit
                or effective.matching_audit.hygiene_audit
                or effective.matching_audit.html_audit_report
            )
        )
    )
    staging_pcb_out = os.path.join(stage_dir, board_name + ".routed.kicad_pcb") if needs_native_out else None
    staging_placed_out = (
        os.path.join(stage_dir, board_name + ".placed.kicad_pcb")
        if (effective_stage_enabled(effective, "route") and effective.route.place_mode != "off")
        else None
    )

    # Guard EVERY writable destination — including staging_copy's .kicad_pro/.kicad_dru
    # sidecars and RoutePreviewController.recheck_live_state() targets — against aliasing
    # the live board, live rule files, or staging files.
    _guard_recheck_destinations(stage_dir, abs_board)
    for staged_path, fname in (
        (staging_copy, "copy_path"),
        (staging_pro, "copy_path.kicad_pro"),
        (staging_dru, "copy_path.kicad_dru"),
    ):
        _reject_live_alias(staged_path, fname, protected)
    protected_with_staging = protected + (staging_copy, staging_pro, staging_dru)
    for dest_path, fname in (
        (staging_dsn, "dsn_path"),
        (staging_ses, "ses_path"),
        (staging_pcb_out, "pcb_out"),
        (staging_placed_out, "placed_pcb_out"),
        (effective.log_plan.report_path, "log_plan.report_path"),
        (effective.log_plan.save_plan_path, "log_plan.save_plan_path"),
        (effective.route.checkpoint, "route.checkpoint"),
        (effective.matching_audit.html_audit_report, "matching_audit.html_audit_report"),
    ):
        _reject_live_alias(dest_path, fname, protected_with_staging)

    # Validate CLI args before writing staging files so invalid requests never touch disk.
    base_cli_args = build_cli_args(
        effective,
        staging_dsn,
        staging_ses,
        pcb_in=staging_copy if needs_native_in else None,
        pcb_out=staging_pcb_out,
        threads_override=threads_override,
        selector_dir=stage_dir,
        allow_unsupported=allow_unsupported,
        _preview_plan=selected,
    )
    place_cli_args = (
        build_place_cli_args_from_settings(
            effective,
            staging_copy,
            pcb_out=staging_placed_out,
            threads_override=threads_override,
        )
        if staging_placed_out is not None
        else None
    )
    digest = _document_sha256(plan)

    import kicad_roundtrip as rt
    initial_state = None
    rule_notes = []
    if live is not None:
        import hr_core
        import route_preview as rp
        generation = rp.edit_generation(live)
        before_fp = live.fingerprint()
        os.makedirs(os.path.dirname(staging_copy), exist_ok=True)
        # Always refresh the staging copy and rule sidecars when `live` is provided so
        # a reused copy_path can never carry stale copper or stale Board Setup rules.
        for sidecar in (staging_pro, staging_dru):
            if os.path.lexists(sidecar):
                os.remove(sidecar)
        live.save_copy(staging_copy)

        # Save the editor state before we copy any missing files from disk.

        def inputs():
            current = settings if current_settings is None else current_settings()
            # Check the selected plan and the copy that the router reads.
            args = base_cli_args
            if current.log_plan.plan_path:
                args = args + ["--plan", current.log_plan.plan_path]
            return rp.routing_inputs(args, current.to_dict(), project_settings_path(abs_board))

        initial_state = rp.begin_preview(
            live, inputs=inputs,
            original_path=abs_board,
            copy_path=staging_copy,
            board_fingerprint=before_fp, initial_generation=generation,
        )
        hr_core.bring_rules(abs_board, staging_copy)
        project_rule_args = rt.project_rules(staging_copy, rule_notes)
    else:
        project_rule_args = rt.project_rules(abs_board, rule_notes)

    cli_args = rt.merge_board_options(base_cli_args + project_rule_args)
    host_supports_zones = bool(
        live is not None
        and callable(getattr(live, "supports_native_zone_commit", None))
        and live.supports_native_zone_commit()
    )

    return {
        "schema_version": SCHEMA_VERSION,
        "board_path": abs_board,
        "board_name": board_name,
        "settings_path": project_settings_path(abs_board),
        "action": resolved_action,
        "workdir": stage_dir,
        "copy_board_path": staging_copy,
        "dsn_path": staging_dsn,
        "ses_path": staging_ses,
        "pcb_in": staging_copy if needs_native_in else None,
        "pcb_out": staging_pcb_out,
        "placed_pcb_out": staging_placed_out,
        "place_cli_args": place_cli_args,
        "native_zone_commit_supported": host_supports_zones,
        "native_zone_changes_unsupported_by_live_apply": bool(needs_native_out and not host_supports_zones),
        "cli_args": cli_args,
        "project_rule_args": project_rule_args,
        "rule_notes": rule_notes,
        "routing_plan": plan,
        "plan_sha256": digest,
        "preview_options": {
            "refill_zones": True,
            "verify_plane_refill": bool(effective.planes.verify_refill),
            "single_undo_commit": True,
            "require_zero_new_drc": True,
            "mutate_live_before_apply": False,
        },
        "safety_contract": {
            "copy_based": True,
            "single_undo_apply": True,
            "discard_leaves_board_unchanged": True,
            "settings_outside_pcb": True,
            "zero_new_drc_gate": True,
            "requires_refilled_comparison_copies": True,
        },
        "initial_state": initial_state,
    }


def create_preview_controller(preview_request, preview, *, live, reviewed_changes, report=None):
    """Instantiate a `route_preview.RoutePreviewController` from a pre-routing preview request.

    Enforces three safety invariants:
    1. `preview_request["initial_state"]` MUST have been captured before routing (never
       manufactured post-routing, which would accept mid-route edits as fresh).
    2. Comparison copies MUST be zone-refilled (`preview["comparison_copies"]["zones_refilled"]`
       true); unrefilled previews are blocked from Apply.
    3. Native generated zones (`pcb_out` / `native_zone_changes_unsupported_by_live_apply`)
       are blocked from live `LiveBoard.plan()` Apply until native zone commit is supported,
       preventing Apply from silently dropping checked zones.
    """
    import route_preview as rp

    initial_state = preview_request.get("initial_state")
    if initial_state is None:
        raise ValidationError(
            "preview_request.initial_state",
            "baseline board state must be captured before routing (pass live to build_preview_request)",
        )
    _guard_recheck_destinations(preview_request.get("workdir"), preview_request.get("board_path"))

    checked_preview = copy.deepcopy(preview)
    ver = checked_preview.setdefault("verification", {"ok": True, "errors": []})
    errors = list(ver.get("errors") or ())

    comp = checked_preview.get("comparison_copies") or {}
    if not comp.get("zones_refilled", False):
        errors.append(
            "comparison copies were not refilled with current project rules; refilled copies are required to Apply"
        )

    needs_native_zones = bool(
        preview_request.get("native_zone_changes_unsupported_by_live_apply")
        or preview_request.get("pcb_out")
    )
    host_supports_zones = bool(
        live is not None
        and callable(getattr(live, "supports_native_zone_commit", None))
        and live.supports_native_zone_commit()
    )
    if needs_native_zones and not host_supports_zones:
        errors.append(
            "preview includes native generated zones (pcb_out) that this KiCad IPC host cannot commit in one undo step"
        )

    if errors != list(ver.get("errors") or ()):
        ver["errors"] = errors
        ver["ok"] = False
        checked_preview["can_apply_static"] = False

    return rp.RoutePreviewController(
        checked_preview,
        live=live,
        action=preview_request["action"],
        initial_state=initial_state,
        reviewed_changes=reviewed_changes,
        original_path=preview_request["board_path"],
        workdir=preview_request["workdir"],
        report=report,
    )


# ---------------------------------------------------------------------------
# Headless Multi-Tab Controller & Thin Optional GUI Entry Point
# ---------------------------------------------------------------------------

class PluginTabsController:
    """Headless stateful controller for the 8-tab KiCad IPC plugin dialog."""

    def __init__(self, settings=None, *, board_path=None):
        self.settings = PluginTabSettings() if settings is None else settings.validate()
        self.board_path = os.path.abspath(board_path) if board_path else None
        self.active_tab = TAB_KEYS[0]
        self.log = RollingLogBuffer(max_lines=self.settings.log_plan.max_log_lines)

    def select_tab(self, tab_key):
        _check_choice(tab_key, "active_tab", TAB_KEYS)
        self.active_tab = tab_key
        return TAB_SPEC_BY_KEY[tab_key]

    def apply_preset(self, preset_name):
        self.settings = apply_preset(self.settings, preset_name)
        self.log.append("Applied preset: %s" % preset_name)
        return self.settings

    def update_field(self, tab_key, field_name, value):
        _check_choice(tab_key, "tab_key", TAB_KEYS)
        tab_obj = getattr(self.settings, tab_key)
        if field_name not in tab_obj.__dataclass_fields__:
            raise ValidationError(tab_key, "unknown field %r" % (field_name,))
        candidate = PluginTabSettings.from_dict(self.settings.to_dict())
        setattr(getattr(candidate, tab_key), field_name, value)
        candidate.validate()
        self.settings = candidate
        if tab_key == "log_plan" and field_name == "max_log_lines":
            self.log.resize(value)
        return self.settings

    def save_settings(self, path=None):
        target = path if path is not None else self.board_path
        written = save_project_settings(self.settings, target)
        self.log.append("Saved project settings: %s" % written)
        return written

    def load_settings(self, path=None):
        target = path if path is not None else self.board_path
        self.settings = load_project_settings(target)
        self.log.resize(self.settings.log_plan.max_log_lines)
        self.log.append("Loaded project settings: %s" % project_settings_path(target))
        return self.settings

    def to_routing_plan(self, *, normalize_threads=False):
        selected = _selected_plan(self.settings)
        if selected is None:
            return settings_to_routing_plan(self.settings, normalize_threads=normalize_threads)
        if normalize_threads and selected.get("kind") == ROUTING_PLAN_KIND:
            for stage in selected["stages"]:
                if stage["id"] == "route":
                    stage.setdefault("options", {})["threads"] = 0
        return selected

    def preview_plan_json(self, *, normalize_threads=False):
        return _document_json(self.to_routing_plan(normalize_threads=normalize_threads))

    def save_routing_plan(self, path):
        written = save_routing_plan(self.to_routing_plan(), path)
        self.log.append("Saved routing plan: %s" % written)
        return written

    def load_routing_plan(self, plan_or_path):
        plan = load_routing_plan(plan_or_path) if isinstance(plan_or_path, str) else plan_or_path
        if isinstance(plan_or_path, str) and plan.get("kind") != ROUTING_PLAN_KIND:
            candidate = PluginTabSettings.from_dict(self.settings.to_dict())
            candidate.log_plan.plan_path = os.path.abspath(plan_or_path)
            candidate.pin_constraints = []
            candidate.validate()
            self.settings = candidate
            self.log.append("Selected native routing plan: %s" % plan_or_path)
            return self.settings
        self.settings = routing_plan_to_settings(plan)
        self.log.resize(self.settings.log_plan.max_log_lines)
        self.log.append("Loaded routing plan (preset=%s)" % self.settings.auto.preset)
        return self.settings

    def replay_cli_args(
        self,
        dsn_path,
        ses_path,
        *,
        pcb_in=None,
        pcb_out=None,
        threads_override=None,
        selector_dir=None,
        allow_unsupported=False,
    ):
        selected = _selected_plan(self.settings)
        pins = selected.get("pin_constraints") if selected is not None else self.settings.pin_constraints
        if pcb_in is None and self.board_path and pins:
            pcb_in = self.board_path
        return build_cli_args(
            self.settings,
            dsn_path,
            ses_path,
            pcb_in=pcb_in,
            pcb_out=pcb_out,
            threads_override=threads_override,
            selector_dir=selector_dir,
            allow_unsupported=allow_unsupported,
            _preview_plan=selected,
        )

    def place_cli_args(self, pcb_in=None, *, pcb_out=None, place_report=None, threads_override=None):
        target = pcb_in if pcb_in is not None else self.board_path
        return build_place_cli_args_from_settings(
            self.settings,
            target,
            pcb_out=pcb_out,
            place_report=place_report,
            threads_override=threads_override,
        )

    def build_preview_request(self, board_path=None, **kwargs):
        target = board_path if board_path is not None else self.board_path
        return build_preview_request(self.settings, target, current_settings=lambda: self.settings, **kwargs)

    def format_summary(self):
        plan = self.to_routing_plan()
        enabled_stages = [s.get("id") or s.get("stage") for s in plan["stages"] if s.get("enabled", True)]
        lines = [
            "HyperRoute Plugin Settings (schema v%d)" % SCHEMA_VERSION,
            "Preset: %s | Active tab: %s" % (plan.get("preset", "native pipeline"), TAB_SPEC_BY_KEY[self.active_tab].title),
            "Enabled stages: %s" % ", ".join(enabled_stages),
            "Plan SHA-256: %s" % _document_sha256(plan)[:16],
        ]
        return "\n".join(lines)


def open_tabs_dialog(controller, *, wx=None, env=None):
    """Thin optional dialog launcher; uses `hr_ui.make_ui(env)` when `wx` is not injected
    so `HYPERROUTE_UI=none` and headless `wx.App()` failures fall back safely to `LogUi`."""
    import hr_ui
    if wx is not None:
        return hr_ui.WxUi(wx).settings_tabs(controller)
    return hr_ui.make_ui(env).settings_tabs(controller)
