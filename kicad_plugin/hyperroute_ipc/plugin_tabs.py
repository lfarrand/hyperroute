# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Headless 8-tab KiCad IPC plugin state, per-project settings persistence,
declarative JSON routing plan conversion, and route-preview integration (Plan item 72, PR 2).

All business logic lives here with Python stdlib only and zero GUI dependency so it can be
verified headlessly without KiCad or a display. Optional wxPython dialog binding lives in
`hr_ui.WxUi.settings_tabs` (lazy import only when invoked interactively).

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
from dataclasses import asdict, dataclass, field
import hashlib
import json
import math
import os
import shlex
import sys
import tempfile

HERE = os.path.dirname(os.path.realpath(__file__))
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


class ValidationError(ValueError):
    """Structured validation error with field path and human-readable reason."""

    def __init__(self, field_path, reason):
        self.field = str(field_path)
        self.reason = str(reason)
        msg = "%s: %s" % (self.field, self.reason) if self.field else self.reason
        super().__init__(msg)


# ---------------------------------------------------------------------------
# Strict primitive validators (reject bools where ints/floats are expected)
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
        out.append(item.strip())
    return out


def _check_layer_costs(value, path):
    _check_dict(value, path)
    out = {}
    for k in sorted(value.keys()):
        if not isinstance(k, str) or not k.strip():
            raise ValidationError(path, "layer name must be a non-empty string")
        out[k.strip()] = _check_float(value[k], "%s.%s" % (path, k.strip()), exclusive_min=0.0)
    return out


def _fmt_num(val):
    f = float(val)
    if f == 0.0:
        return "0"
    if f.is_integer():
        return str(int(f))
    return "%g" % round(f, 6)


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


# ---------------------------------------------------------------------------
# Eight Parity Tab Dataclasses
# ---------------------------------------------------------------------------

@dataclass
class AutoTabSettings:
    preset: str = "standard"
    single_verdict: bool = True
    improvement_gate: bool = True
    rollback_on_regression: bool = True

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
    portfolio: int = 1
    threads: int = 0
    max_iterations: int = 40
    time_limit_s: int = 300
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
        _check_int(self.portfolio, "route.portfolio", minimum=1, maximum=16)
        _check_int(self.threads, "route.threads", minimum=0, maximum=1024)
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

    def validate(self):
        _check_str(self.plan_path, "log_plan.plan_path")
        _check_str(self.save_plan_path, "log_plan.save_plan_path")
        _check_str(self.report_path, "log_plan.report_path")
        _check_bool(self.verbose, "log_plan.verbose")
        _check_int(self.max_log_lines, "log_plan.max_log_lines", minimum=10, maximum=50000)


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

    def validate(self):
        for key in TAB_KEYS:
            getattr(self, key).validate()
        return self

    def to_dict(self):
        self.validate()
        payload = {"schema_version": SCHEMA_VERSION}
        for key in TAB_KEYS:
            tab_data = asdict(getattr(self, key))
            if key == "rules_advanced":
                tab_data["layer_cost_multipliers"] = {
                    k: tab_data["layer_cost_multipliers"][k]
                    for k in sorted(tab_data["layer_cost_multipliers"])
                }
            payload[key] = tab_data
        return payload

    @classmethod
    def from_dict(cls, data):
        _check_unknown_keys(data, ("schema_version",) + TAB_KEYS, "settings")
        ver = data.get("schema_version")
        if isinstance(ver, bool) or ver != SCHEMA_VERSION:
            raise ValidationError(
                "settings.schema_version",
                "expected schema_version=%d, got %r" % (SCHEMA_VERSION, ver),
            )
        kwargs = {}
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
            FieldSpec("portfolio", "Deterministic portfolio size (--portfolio)", "int"),
            FieldSpec("threads", "Worker threads (0 = auto, --threads)", "int"),
            FieldSpec("max_iterations", "Max negotiation iterations (--max-iterations)", "int"),
            FieldSpec("time_limit_s", "Time limit (0 = unlimited)", "int", unit="s"),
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
            FieldSpec("strict_sizes", "Strict sizes (default on, --strict-sizes)", "bool"),
            FieldSpec("no_neckdown_classes", "No-neckdown classes (--no-neckdown-classes)", "list"),
            FieldSpec("keep_away", "Keep-away rules (--keep-away)", "list"),
            FieldSpec("layer_cost_multipliers", "Per-layer cost multipliers", "map"),
            FieldSpec("protect_nets", "Protected nets (--protect-nets)", "list"),
            FieldSpec("obstacle_zones", "Obstacle zones (--obstacle-zones)", "list"),
            FieldSpec("fab_tier", "Fab capability tier", "choice", FAB_TIERS),
            FieldSpec("fab_escalation", "Disclosed fab-tier escalation", "choice", FAB_ESCALATIONS),
            FieldSpec("neckdown_um", "Neckdown zone radius", "float", unit="um"),
            FieldSpec("clearance_margin_um", "Clearance safety margin", "float", unit="um"),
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
            FieldSpec("escape_lanes", "Directional escape lanes (--escape-lanes)", "bool"),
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
            FieldSpec("net_currents", "Per-net current specs NET=AMPS (--net-current)", "list"),
            FieldSpec("temp_rise_c", "Allowed temperature rise (--temp-rise-c)", "float", unit="C"),
            FieldSpec("stitch_spacing_mm", "Plane stitching via pitch (--stitch-spacing-mm)", "float", unit="mm"),
            FieldSpec("verify_refill", "Verify KiCad zone refill (--verify-refill)", "bool"),
            FieldSpec("starved_thermal_recovery", "Recover starved thermal pads", "bool"),
        ),
    ),
    TabSpec(
        key="matching_audit",
        title="Matching/Audit",
        description="Length/delay matching, electrical & hygiene audits, teardrops, drill limits, and HTML report.",
        fields=(
            FieldSpec("match_lengths", "Enable length matching (--match-lengths)", "bool"),
            FieldSpec("time_matching", "Delay/time matching (--time-matching)", "bool"),
            FieldSpec("length_groups", "Length matching groups (--length-group)", "list"),
            FieldSpec("impedance_audit", "Run stackup impedance audit", "bool"),
            FieldSpec("si_audit", "Run signal-integrity reference/return audit", "bool"),
            FieldSpec("hygiene_audit", "Run copper/mask/silk hygiene audit", "bool"),
            FieldSpec("add_teardrops", "Add teardrops (--add-teardrops)", "bool"),
            FieldSpec("max_drill_mm", "Max drill diameter (0 = off, --max-drill-mm)", "float", unit="mm"),
            FieldSpec("html_audit_report", "Selective-color HTML audit report path", "str"),
            FieldSpec("html_selective_color", "Selective-color highlighting in HTML audit", "bool"),
        ),
    ),
    TabSpec(
        key="log_plan",
        title="Log/Plan",
        description="Declarative JSON routing plan preview/load/save, replayable CLI command, and rolling log.",
        fields=(
            FieldSpec("plan_path", "Input routing plan JSON (--plan)", "str"),
            FieldSpec("save_plan_path", "Save routing plan JSON (--save-plan)", "str"),
            FieldSpec("report_path", "JSON route report path (--report)", "str"),
            FieldSpec("verbose", "Verbose router output (--verbose)", "bool"),
            FieldSpec("max_log_lines", "Rolling log viewer capacity", "int"),
        ),
    ),
)

TAB_SPEC_BY_KEY = {spec.key: spec for spec in TAB_SPECIFICATIONS}


# ---------------------------------------------------------------------------
# Whole-Board Presets
# ---------------------------------------------------------------------------

def apply_preset(settings, preset_name):
    """Return a new validated PluginTabSettings configured for `preset_name`."""
    _check_choice(preset_name, "auto.preset", AUTO_PRESETS)
    out = PluginTabSettings.from_dict(settings.to_dict())
    out.auto.preset = preset_name
    if preset_name == "standard":
        out.route.wide_batch = False
        out.route.parallel_astar = False
        out.route.global_route = False
        out.route.portfolio = 1
        out.route.max_iterations = 40
        out.planes.auto_planes = False
        out.fanout.escape_planner = False
        out.fanout.escape_lanes = False
    elif preset_name == "fast_wide_batch":
        out.route.wide_batch = True
        out.route.parallel_astar = False
        out.route.global_route = False
        out.route.portfolio = 1
        out.route.max_iterations = 20
    elif preset_name == "power_plane":
        out.planes.auto_planes = True
        out.planes.verify_refill = True
        out.planes.starved_thermal_recovery = True
        if out.planes.stitch_spacing_mm == 0.0:
            out.planes.stitch_spacing_mm = 5.0
    elif preset_name == "high_completeness_portfolio":
        out.route.portfolio = 4
        out.route.parallel_astar = True
        out.route.global_route = True
        out.fanout.escape_planner = True
        out.fanout.escape_lanes = True
    return out.validate()


# ---------------------------------------------------------------------------
# Per-Project Settings Persistence (NEVER inside .kicad_pcb)
# ---------------------------------------------------------------------------

def _atomic_write_json(path, payload):
    parent = os.path.dirname(os.path.abspath(path))
    os.makedirs(parent, exist_ok=True)
    text = json.dumps(payload, indent=2, sort_keys=True, ensure_ascii=True) + "\n"
    fd, tmp_path = tempfile.mkstemp(
        prefix=".hyperroute-tmp-",
        suffix=".json",
        dir=parent,
    )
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
    if not allow_board_redirect and isinstance(path_or_board, str) and path_or_board.lower().endswith(".kicad_pcb"):
        raise ValidationError("path", "settings must never be written into a .kicad_pcb file")
    target = project_settings_path(path_or_board)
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
# CLI Command Synthesis
# ---------------------------------------------------------------------------

def build_cli_args(
    settings,
    dsn_path,
    ses_path,
    pcb_in=None,
    pcb_out=None,
    *,
    threads_override=None,
):
    """Synthesize a deterministic HyperRoute CLI argument vector across all 8 parity tabs."""
    if not isinstance(settings, PluginTabSettings):
        raise ValidationError("settings", "must be a PluginTabSettings instance")
    settings.validate()

    if not isinstance(dsn_path, str) or not dsn_path.strip():
        raise ValidationError("dsn_path", "must be a non-empty path")
    if not isinstance(ses_path, str) or not ses_path.strip():
        raise ValidationError("ses_path", "must be a non-empty path")
    if os.path.normcase(os.path.abspath(dsn_path)) == os.path.normcase(os.path.abspath(ses_path)):
        raise ValidationError("ses_path", "must differ from dsn_path")

    if pcb_in is not None and (not isinstance(pcb_in, str) or not pcb_in.strip()):
        raise ValidationError("pcb_in", "must be a non-empty path when provided")
    if pcb_out is not None:
        if not isinstance(pcb_out, str) or not pcb_out.strip():
            raise ValidationError("pcb_out", "must be a non-empty path when provided")
        if not pcb_in:
            raise ValidationError("pcb_out", "requires pcb_in")
        if os.path.normcase(os.path.abspath(pcb_in)) == os.path.normcase(os.path.abspath(pcb_out)):
            raise ValidationError("pcb_out", "must differ from pcb_in")

    if threads_override is not None:
        _check_int(threads_override, "threads_override", minimum=0, maximum=1024)

    args = ["--input", dsn_path, "--output", ses_path]
    if pcb_in:
        args += ["--pcb-in", pcb_in]
    if pcb_out:
        args += ["--pcb-out", pcb_out]

    # 1. Auto tab
    auto = settings.auto
    if auto.preset != "standard":
        args += ["--preset", auto.preset]
    if auto.single_verdict:
        args.append("--single-verdict")
    else:
        args.append("--no-single-verdict")
    if auto.improvement_gate:
        args.append("--improvement-gate")
    else:
        args.append("--no-improvement-gate")
    if not auto.rollback_on_regression:
        args.append("--no-rollback-on-regression")

    # 2. Route tab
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
    if route.max_iterations != 40:
        args += ["--max-iterations", str(route.max_iterations)]
    if route.time_limit_s > 0:
        args += ["--time-limit-s", str(route.time_limit_s)]
    if route.live:
        args.append("--live")
    if route.live_port > 0:
        args += ["--live-port", str(route.live_port)]
    if route.checkpoint:
        args += ["--checkpoint", route.checkpoint]
    if route.watchdog_s > 0:
        args += ["--watchdog-s", str(route.watchdog_s)]
    if route.initial_session:
        args += ["--initial-session", route.initial_session]
    if not route.incremental:
        args.append("--no-incremental")
    if route.incremental_scope != "all":
        args += ["--incremental-scope", route.incremental_scope]
    if route.drop_dangling:
        args.append("--drop-dangling")
    if route.only_nets:
        args += ["--only-nets", ",".join(sorted(route.only_nets))]
    if route.only_parts:
        args += ["--only-parts", ",".join(sorted(route.only_parts))]
    if route.reroute_nets:
        args += ["--reroute-nets", ",".join(sorted(route.reroute_nets))]
    for net in sorted(route.skip_nets):
        args += ["--skip-net", net]

    # 3. Rules/Advanced tab
    rules = settings.rules_advanced
    if rules.strict_sizes:
        args.append("--strict-sizes")
    if rules.no_neckdown_classes:
        args += ["--no-neckdown-classes", ",".join(sorted(rules.no_neckdown_classes))]
    for spec in rules.keep_away:
        args += ["--keep-away", spec]
    for layer in sorted(rules.layer_cost_multipliers):
        args += ["--layer-cost", "%s=%s" % (layer, _fmt_num(rules.layer_cost_multipliers[layer]))]
    if rules.protect_nets:
        args += ["--protect-nets", ",".join(sorted(rules.protect_nets))]
    if rules.obstacle_zones:
        args += ["--obstacle-zones", ",".join(sorted(rules.obstacle_zones))]
    if rules.fab_tier != "none":
        args += ["--fab-tier", rules.fab_tier]
    if rules.fab_escalation != "none":
        args += ["--fab-escalation", rules.fab_escalation]
    if rules.neckdown_um != 1000.0:
        args += ["--neckdown-um", _fmt_num(rules.neckdown_um)]
    if rules.clearance_margin_um != 10.0:
        args += ["--clearance-margin-um", _fmt_num(rules.clearance_margin_um)]

    # 4. Differential tab
    diff = settings.differential
    if diff.enabled:
        args += [
            "--diff-mode", diff.routing_mode.replace("_", "-"),
            "--diff-impedance-ohm", _fmt_num(diff.target_impedance_ohm),
            "--diff-impedance-tol-pct", _fmt_num(diff.impedance_tolerance_pct),
            "--diff-max-skew-ps", _fmt_num(diff.max_skew_ps),
            "--diff-max-skew-mm", _fmt_num(diff.max_skew_mm),
        ]
        args.append("--diff-return-via-check" if diff.return_via_check else "--no-diff-return-via-check")
        for pair in sorted(diff.pairs):
            args += ["--diff-pair", pair]

    # 5. Fanout tab
    fanout = settings.fanout
    if fanout.escape_planner:
        args.append("--escape-planner")
    if fanout.escape_lanes:
        args.append("--escape-lanes")
    if fanout.bga_escape_mode != "off" and (fanout.bga_escape_mode != "auto" or fanout.bga_refs):
        args += ["--bga-escape", fanout.bga_escape_mode]
        if fanout.bga_refs:
            args += ["--bga-refs", ",".join(sorted(fanout.bga_refs))]
    if fanout.qfn_escape_mode != "off" and (fanout.qfn_escape_mode != "auto" or fanout.qfn_refs):
        args += ["--qfn-escape", fanout.qfn_escape_mode]
        if fanout.qfn_refs:
            args += ["--qfn-refs", ",".join(sorted(fanout.qfn_refs))]
    if fanout.via_span != "through":
        span_spec = fanout.via_span_layers.strip() or fanout.via_span
        args += ["--via-span", span_spec]

    # 6. Planes tab
    planes = settings.planes
    if planes.auto_planes:
        args.append("--auto-planes")
    for spec in planes.planes:
        args += ["--plane", spec]
    if planes.plane_share_um > 0.0:
        args += ["--plane-share", _fmt_num(planes.plane_share_um)]
    if planes.plane_solid_nets:
        args += ["--plane-solid-nets", ",".join(sorted(planes.plane_solid_nets))]
    for spec in planes.net_currents:
        args += ["--net-current", spec]
    if planes.net_currents or planes.temp_rise_c != 10.0:
        args += ["--temp-rise-c", _fmt_num(planes.temp_rise_c)]
    if planes.stitch_spacing_mm > 0.0:
        args += ["--stitch-spacing-mm", _fmt_num(planes.stitch_spacing_mm)]
    planes_active = bool(
        planes.auto_planes or planes.planes or planes.stitch_spacing_mm > 0.0 or planes.starved_thermal_recovery
    )
    if planes.verify_refill and planes_active:
        args.append("--verify-refill")
    if planes.starved_thermal_recovery:
        args.append("--recover-starved-thermals")

    # 7. Matching/Audit tab
    ma = settings.matching_audit
    if ma.match_lengths:
        args.append("--match-lengths")
    if ma.time_matching:
        args.append("--time-matching")
    for grp in ma.length_groups:
        args += ["--length-group", grp]
    if ma.impedance_audit:
        args.append("--audit-impedance")
    if ma.si_audit:
        args.append("--audit-si")
    if ma.hygiene_audit:
        args.append("--audit-hygiene")
    if ma.add_teardrops:
        args.append("--add-teardrops")
    if ma.max_drill_mm > 0.0:
        args += ["--max-drill-mm", _fmt_num(ma.max_drill_mm)]
    if ma.html_audit_report:
        args += ["--audit-html", ma.html_audit_report]
        if ma.html_selective_color:
            args.append("--audit-html-selective-color")

    # 8. Log/Plan tab
    lp = settings.log_plan
    if lp.plan_path:
        args += ["--plan", lp.plan_path]
    if lp.save_plan_path:
        args += ["--save-plan", lp.save_plan_path]
    if lp.report_path:
        args += ["--report", lp.report_path]
    if lp.verbose:
        args.append("--verbose")

    return args


def format_replay_command(
    settings,
    dsn_path,
    ses_path,
    *,
    router="hyperroute",
    pcb_in=None,
    pcb_out=None,
    threads_override=None,
):
    """Format a shell-safe replayable CLI command string for the Log/Plan tab."""
    argv = [router] + build_cli_args(
        settings, dsn_path, ses_path, pcb_in=pcb_in, pcb_out=pcb_out, threads_override=threads_override
    )
    return " ".join(shlex.quote(tok) for tok in argv)


# ---------------------------------------------------------------------------
# Declarative schema_version=1 JSON Routing Plan Conversion
# ---------------------------------------------------------------------------

def _stage_enabled(settings, stage_id):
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


_STAGE_TO_TAB = {
    "rules": "rules_advanced",
    "planes": "planes",
    "fanout": "fanout",
    "differential": "differential",
    "route": "route",
    "matching_audit": "matching_audit",
}


def settings_to_routing_plan(settings, *, normalize_threads=False):
    """Convert PluginTabSettings to a canonical schema_version=1 declarative JSON routing plan.

    When `normalize_threads=True`, sets `route.threads` to 0 in the plan so 1t and Nt runs
    can be compared for byte-identical routing intent.
    """
    if not isinstance(settings, PluginTabSettings):
        raise ValidationError("settings", "must be a PluginTabSettings instance")
    data = settings.to_dict()
    stages = []
    for stage_id in PLAN_STAGE_IDS:
        tab_key = _STAGE_TO_TAB[stage_id]
        opts = dict(data[tab_key])
        if stage_id == "route" and normalize_threads:
            opts["threads"] = 0
        stages.append({
            "id": stage_id,
            "enabled": _stage_enabled(settings, stage_id),
            "options": opts,
        })
    return {
        "schema_version": SCHEMA_VERSION,
        "kind": ROUTING_PLAN_KIND,
        "preset": data["auto"]["preset"],
        "gates": {
            "single_verdict": data["auto"]["single_verdict"],
            "improvement_gate": data["auto"]["improvement_gate"],
            "rollback_on_regression": data["auto"]["rollback_on_regression"],
            "zero_new_drc": True,
        },
        "stages": stages,
        "execution": dict(data["log_plan"]),
    }


def routing_plan_to_settings(plan):
    """Validate a declarative schema_version=1 JSON routing plan (strict unknown-key rejection)
    and reconstruct the equivalent PluginTabSettings."""
    _check_unknown_keys(
        plan,
        ("schema_version", "kind", "preset", "gates", "stages", "execution"),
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
    if not isinstance(raw_stages, list):
        raise ValidationError("plan.stages", "must be a list of stage objects")

    seen_ids = set()
    tab_dicts = {}
    for idx, st in enumerate(raw_stages):
        st_path = "plan.stages[%d]" % idx
        _check_unknown_keys(st, ("id", "enabled", "options"), st_path)
        sid = _check_choice(st.get("id"), st_path + ".id", PLAN_STAGE_IDS)
        if sid in seen_ids:
            raise ValidationError(st_path + ".id", "duplicate stage %r" % (sid,))
        seen_ids.add(sid)
        _check_bool(st.get("enabled"), st_path + ".enabled")
        opts = _check_dict(st.get("options"), st_path + ".options")
        tab_key = _STAGE_TO_TAB[sid]
        tab_dicts[tab_key] = dict(opts)

    execution = plan.get("execution", {})
    _check_dict(execution, "plan.execution")

    settings_dict = {
        "schema_version": SCHEMA_VERSION,
        "auto": {
            "preset": preset,
            "single_verdict": gates.get("single_verdict", True),
            "improvement_gate": gates.get("improvement_gate", True),
            "rollback_on_regression": gates.get("rollback_on_regression", True),
        },
        "log_plan": dict(execution),
    }
    for tab_key in ("route", "rules_advanced", "differential", "fanout", "planes", "matching_audit"):
        settings_dict[tab_key] = tab_dicts.get(tab_key, {})

    return PluginTabSettings.from_dict(settings_dict)


def serialize_routing_plan(plan):
    """Canonical deterministic JSON string (byte-identical across repeated serializations)."""
    # Validate round-trip before serializing so invalid/unknown-key plans cannot be serialized.
    routing_plan_to_settings(plan)
    return json.dumps(plan, indent=2, sort_keys=True, ensure_ascii=True) + "\n"


def plan_sha256(plan):
    """SHA-256 hex digest of the canonical serialized routing plan."""
    return hashlib.sha256(serialize_routing_plan(plan).encode("utf-8")).hexdigest()


def save_routing_plan(plan, path):
    """Atomically write a validated declarative JSON routing plan to `path`."""
    if not isinstance(path, str) or not path.strip():
        raise ValidationError("path", "plan path must be a non-empty string")
    if path.lower().endswith(".kicad_pcb"):
        raise ValidationError("path", "routing plan must never overwrite a .kicad_pcb file")
    routing_plan_to_settings(plan)
    return _atomic_write_json(os.path.abspath(path), plan)


def load_routing_plan(path):
    """Load and strictly validate a declarative JSON routing plan from disk."""
    try:
        with open(path, encoding="utf-8") as f:
            raw = json.load(f)
    except (OSError, ValueError) as exc:
        raise ValidationError("plan", "could not read %s: %s" % (path, exc)) from exc
    routing_plan_to_settings(raw)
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
):
    """Build a copy-based Preview/Apply/Discard request compatible with `route_preview.py`.

    Never mutates `board_path` or `live`: all routing runs on staging copies inside `workdir`,
    and live KiCad copper is only touched if the user explicitly clicks Apply after zero-new-DRC
    and stale-revision verification in `route_preview.RoutePreviewController`.
    """
    if not isinstance(settings, PluginTabSettings):
        raise ValidationError("settings", "must be a PluginTabSettings instance")
    settings.validate()
    if not isinstance(board_path, str) or not board_path.strip():
        raise ValidationError("board_path", "must be a non-empty path")

    abs_board = os.path.abspath(board_path)
    board_dir = os.path.dirname(abs_board)
    board_name = os.path.splitext(os.path.basename(abs_board))[0] or "board"

    if workdir is None:
        stage_dir = os.path.join(tempfile.gettempdir(), "hyperroute-preview-" + board_name)
    else:
        if not isinstance(workdir, str) or not workdir.strip():
            raise ValidationError("workdir", "must be a non-empty directory path")
        stage_dir = os.path.abspath(workdir)
        if os.path.normcase(stage_dir) == os.path.normcase(board_dir):
            raise ValidationError("workdir", "must differ from the board's own directory")

    resolved_action = action or _SCOPE_TO_ACTION[settings.route.incremental_scope]
    staging_copy = os.path.abspath(copy_path) if copy_path else os.path.join(stage_dir, board_name + ".kicad_pcb")
    if os.path.normcase(staging_copy) == os.path.normcase(abs_board):
        raise ValidationError("copy_path", "staging copy must never overwrite the live board file")
    staging_dsn = os.path.abspath(dsn_path) if dsn_path else os.path.join(stage_dir, board_name + ".dsn")
    staging_ses = os.path.abspath(ses_path) if ses_path else os.path.join(stage_dir, board_name + ".ses")

    needs_native_out = bool(
        settings.planes.auto_planes
        or settings.planes.planes
        or settings.matching_audit.add_teardrops
    )
    staging_pcb_out = os.path.join(stage_dir, board_name + ".routed.kicad_pcb") if needs_native_out else None

    cli_args = build_cli_args(
        settings,
        staging_dsn,
        staging_ses,
        pcb_in=staging_copy if needs_native_out else None,
        pcb_out=staging_pcb_out,
        threads_override=threads_override,
    )
    plan = settings_to_routing_plan(settings)
    digest = plan_sha256(plan)

    initial_state = None
    if live is not None:
        import route_preview as rp
        initial_state = rp.capture_board_state(live, original_path=abs_board, copy_path=copy_path)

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
        "pcb_in": staging_copy if needs_native_out else None,
        "pcb_out": staging_pcb_out,
        "cli_args": cli_args,
        "routing_plan": plan,
        "plan_sha256": digest,
        "preview_options": {
            "refill_zones": bool(settings.planes.verify_refill),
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
        },
        "initial_state": initial_state,
    }


def create_preview_controller(preview_request, preview, *, live, reviewed_changes, report=None):
    """Instantiate a `route_preview.RoutePreviewController` from a preview request."""
    import route_preview as rp
    initial_state = preview_request.get("initial_state")
    if initial_state is None:
        initial_state = rp.capture_board_state(live, original_path=preview_request["board_path"])
    return rp.RoutePreviewController(
        preview,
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
        return settings_to_routing_plan(self.settings, normalize_threads=normalize_threads)

    def preview_plan_json(self, *, normalize_threads=False):
        return serialize_routing_plan(self.to_routing_plan(normalize_threads=normalize_threads))

    def save_routing_plan(self, path):
        written = save_routing_plan(self.to_routing_plan(), path)
        self.log.append("Saved routing plan: %s" % written)
        return written

    def load_routing_plan(self, plan_or_path):
        plan = load_routing_plan(plan_or_path) if isinstance(plan_or_path, str) else plan_or_path
        self.settings = routing_plan_to_settings(plan)
        self.log.resize(self.settings.log_plan.max_log_lines)
        self.log.append("Loaded routing plan (preset=%s)" % self.settings.auto.preset)
        return self.settings

    def replay_cli_args(self, dsn_path, ses_path, *, pcb_in=None, pcb_out=None, threads_override=None):
        return build_cli_args(
            self.settings,
            dsn_path,
            ses_path,
            pcb_in=pcb_in,
            pcb_out=pcb_out,
            threads_override=threads_override,
        )

    def build_preview_request(self, board_path=None, **kwargs):
        target = board_path if board_path is not None else self.board_path
        return build_preview_request(self.settings, target, **kwargs)

    def format_summary(self):
        plan = self.to_routing_plan()
        enabled_stages = [s["id"] for s in plan["stages"] if s["enabled"]]
        lines = [
            "HyperRoute Plugin Settings (schema v%d)" % SCHEMA_VERSION,
            "Preset: %s | Active tab: %s" % (self.settings.auto.preset, TAB_SPEC_BY_KEY[self.active_tab].title),
            "Enabled stages: %s" % ", ".join(enabled_stages),
            "Plan SHA-256: %s" % plan_sha256(plan)[:16],
        ]
        return "\n".join(lines)


def open_tabs_dialog(controller, *, wx=None):
    """Thin optional wx dialog launcher; imports wx lazily only when called interactively."""
    import hr_ui
    if wx is None:
        wx = hr_ui.import_wx()
    if wx is None:
        ui = hr_ui.LogUi()
        return ui.settings_tabs(controller)
    return hr_ui.WxUi(wx).settings_tabs(controller)
