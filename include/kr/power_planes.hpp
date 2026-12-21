// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Deterministic automatic power-plane planning (whole-board planes, inner multi-net
// split planes, and local power pours) and native KiCad zone emission.
//
// Coordinates inside PlannedPlaneZone::outline_dsn use the Board/DSN frame (um, y up).
// planned_zone_to_kicad() converts them into KiCad's native frame (um, y down).

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "kr/board.hpp"
#include "kr/current_sizing.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/power_stage_pours.hpp"

namespace kr {

struct RouterOptions;

enum class PowerRailKind {
    None = 0,
    Ground = 1,
    Power = 2,
};

enum class PlaneTopology {
    Whole = 0,
    Split = 1,
    Local = 2,
};

const char* plane_topology_name(PlaneTopology topo);

struct PlaneSpec {
    std::string net_name;
    std::string layer_name;
};

// Parse one "NET:LAYER" spec (split at the last ':'). Returns false and fills `error` if malformed.
bool parse_plane_spec(std::string_view spec, PlaneSpec& out, std::string& error);

// Parse a comma-separated list of "NET:LAYER" specs. Returns false and fills `error` if malformed.
bool parse_plane_specs_list(std::string_view list, std::vector<PlaneSpec>& out, std::string& error);

// Deterministic classification of a net as Ground, Power, or None based on canonical net name,
// netclass, width, and on-board pad count.
PowerRailKind classify_power_rail(const Board& board, int net_idx, int on_board_pads = -1);

struct PlannedPlaneZone {
    int net = -1;
    std::string net_name;
    int layer = -1;
    std::string layer_name;
    PlaneTopology topology = PlaneTopology::Whole;
    int priority = 0;
    double clearance_um = 200.0;
    double min_thickness_um = 200.0;
    double thermal_gap_um = 250.0;
    double thermal_bridge_width_um = 300.0;
    std::string connect_pads_mode = "thermal";        // "thermal", "yes", or "thru_hole_only"
    double copper_thickness_um = 35.0;
    std::string copper_thickness_source = "default";  // "stackup" or "default"
    // Simple non-self-intersecting zone outline polygon in DSN coordinates (um, y up).
    std::vector<Vec2> outline_dsn;
    double area_mm2 = 0.0;
    // Pad and via accounting (updated after routing & verification).
    int total_pads = 0;
    int direct_pads = 0;
    int served_pads = 0;
    int via_tap_count = 0;
    int shared_via_count = 0;
    int outside_pads = 0;
    // Current-aware sizing fields (Step W3).
    double declared_current_a = 0.0;
    int required_vias = 0;
    int parallel_vias_added = 0;
    // Post-route pour-island connectivity & starved-thermal verification (PR 3).
    bool auto_outer_pour = false;
    double surviving_coverage = 1.0;
    int islands_detected = 0;
    int islands_stitched = 0;
    int islands_remaining = 0;
    int starved_thermals_detected = 0;
    int starved_thermals_relaxed = 0;
    int starved_thermals_upgraded = 0;
    // Terminal-aware power-stage bridge & multilayer zone family metadata (Item 192).
    std::string zone_name;
    std::string family_id;
    std::vector<int> layers;
    std::vector<std::string> layer_names;
    std::vector<std::string> required_pads;
    std::optional<int> max_load_vias;
    double min_neck_um = 0.0;
};

struct SolidConnectPadOverride {
    std::string ref;
    std::string pin;
    std::string net_name;
    std::string layer_name;
    int valid_spokes = 0;
    Vec2 pos_dsn{};  // DSN world coords (Y up) for physical-pad disambiguation
};

// Bounded outer-layer starved-thermal local clearance relaxation applied before
// falling back to solid connect (`(zone_connect 2)`).
struct ThermalReliefPadOverride {
    std::string ref;
    std::string pin;
    std::string net_name;
    std::string layer_name;
    double thermal_gap_um = 150.0;
    double thermal_bridge_width_um = 150.0;
    int valid_spokes_before = 0;
    int valid_spokes_after = 0;
    Vec2 pos_dsn{};  // DSN world coords (Y up) for physical-pad disambiguation
};

// Split-plane bridge channel linking disconnected split-zone components or an outside
// pad to its rail's nearest split zone across a sibling rail boundary.
struct SplitBridgeChannel {
    std::string net_name;
    std::string layer_name;
    Vec2 from_dsn{};
    Vec2 to_dsn{};
    double distance_um = 0.0;
};

struct PowerPlanePlanReport {
    bool enabled = false;
    int stitching_vias_placed = 0;
    int return_vias_placed = 0;
    int islands_detected = 0;
    int islands_stitched = 0;
    int islands_remaining = 0;
    int bridge_vias_placed = 0;
    int bridge_wires_placed = 0;
    int bridge_channels_detected = 0;
    int starved_thermals_detected = 0;
    int starved_thermals_relaxed = 0;
    int starved_thermals_upgraded = 0;
    bool auto_outer_rollback = false;
    std::vector<SolidConnectPadOverride> solid_pad_overrides;
    std::vector<ThermalReliefPadOverride> thermal_pad_overrides;
    std::vector<SplitBridgeChannel> split_bridge_channels;
    std::vector<PlannedPlaneZone> zones;
    std::vector<PowerStageTransferCluster> transfer_clusters;
    std::vector<ZoneFamilySpec> resolved_zone_families;
    std::vector<std::string> notes;
};

// Build an effective KiCadStackup combining opt.stackup (when supplied) and
// opt.layer_copper_thickness_um overrides/aliases so kr::resolve_layer_copper_thickness_um()
// always resolves per-layer copper weight uniformly.
KiCadStackup build_effective_stackup(const Board& board, const RouterOptions& opt);

struct RouteResult;

// Plan power planes deterministically for `board` under `opt`.
// When !opt.auto_planes && opt.plane_specs.empty(), returns an empty disabled plan with zero overhead.
PowerPlanePlanReport plan_power_planes(const Board& board, const RouterOptions& opt);

// Optional router context passed into `verify_and_stitch_power_planes()` for net-selection
// filtering (Thread #10), cancellation/time-limit polling (Thread #17), and A* work accounting (Thread #16).
struct PowerPlaneVerifyContext {
    std::vector<std::uint8_t> net_selected;  // empty = all nets selected; else 1 = selected
    std::function<bool()> should_stop;       // optional stop/cancel predicate (e.g. GridRouter::out_of_time)
};

struct PowerPlaneVerifyStats {
    long long expansions = 0;
    long long searches = 0;
    bool stopped_early = false;
};

// Post-route pour-island flood-fill verification, starved-thermal PTH pad detection/upgrade (P1-4),
// automatic clearance-verified island-bridging stitching vias & opposite-layer jumper tracks (P0-1),
// and safe 2-layer auto outer-pour coverage/rollback evaluation (P2-7).
// `opt_with_margin` is the router's margin-inflated options; `raw_opt` is the un-inflated user options.
PowerPlaneVerifyStats verify_and_stitch_power_planes(const Board& board, const RouterOptions& opt_with_margin,
                                                     const RouterOptions& raw_opt, RouteResult& res,
                                                     PowerPlanePlanReport& report,
                                                     const PowerPlaneVerifyContext& ctx = {});

// Convert a planned plane zone (DSN y-up frame) to a KiCadZone (KiCad y-down frame) with
// deterministic UUIDv5 derived from (net_name, layer_name, index).
KiCadZone planned_zone_to_kicad(const PlannedPlaneZone& pz, std::size_t index = 0);

// Extract per-layer copper thicknesses (um) from a parsed KiCadStackup for RouterOptions.
std::vector<std::pair<std::string, double>> extract_stackup_copper_thickness_um(const KiCadStackup& stackup);

// Match a pin identifier ("REF-PIN", "REF.PIN", or "REF:PIN") against the pads of `net_idx`.
// Returns the pad index into `board.pads`, or -1 if not found on that net.
int match_pad_on_net(const Board& board, int net_idx, std::string_view pin_id);

struct EffectiveThermalDemand {
    double current_a = 0.0;
    double temp_rise_c = 10.0;
    double ambient_temp_c = 25.0;
    std::string from_pin;
    std::string to_pin;
    bool is_aggregate = false;
};

struct ReconciledNetDemands {
    // All valid individual + shared-terminal aggregate demands to evaluate under their own thermal conditions.
    std::vector<EffectiveThermalDemand> demands;
    // Unresolved endpoint or concurrency diagnostics for this net.
    std::vector<std::string> unresolved_reasons;
    // True when >= 2 valid connection specs have no single shared terminal and no explicit net-level aggregate.
    bool has_disjoint_multi_conn = false;
    // Per-pad (index into board.pads) applicable thermal demands (net-level + incident connection sums).
    std::vector<std::pair<int, std::vector<EffectiveThermalDemand>>> pad_demands;
};

// Reconcile all NetCurrentSpec declarations targeting `net_idx`: validates connection endpoints,
// preserves every distinct thermal condition (e.g. 3 A @ 100 C vs 2 A @ 1 C), aggregates
// simultaneous connection loads sharing a terminal/trunk, and flags disjoint unmodeled multi-connections.
ReconciledNetDemands reconcile_net_current_demands(const Board& board, int net_idx, const RouterOptions& opt);

struct NetWidthStepPlan {
    std::string net_name;
    std::vector<BranchWidthStep> branches;
    std::vector<LayerWidthStep> governing_per_layer;
    std::vector<std::string> unresolved_reasons;
    bool has_disjoint_multi_conn = false;
};

// Compute deterministic per-branch and per-layer stepped trace widths for `net_idx`
// from its reconciled current demands and effective board stackup.
NetWidthStepPlan plan_net_width_steps(
    const Board& board,
    int net_idx,
    const RouterOptions& opt,
    const CurrentSizingConfig& base_cfg = {});

}  // namespace kr
