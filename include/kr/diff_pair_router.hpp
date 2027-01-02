// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Coupled differential-pair and paired-via routing on native KiCad .kicad_pcb
// boards (plan item 57 / Step D2).
//
// Conventions:
//  * All lengths and coordinates are in micrometres (um) in KiCad's native
//    board frame (+X right, +Y down, matching include/kr/kicad_pcb.hpp).
//  * Output edits are lossless KiCadEditSet additions applied onto the source
//    KiCadPcb without touching unrelated board bytes.
//  * Both strategies (Joint coupled search and LeadAndFollow) are 100%
//    deterministic: budgets are counted in A* expansions, never wall-clock
//    time, and no unordered hash iteration affects routing decisions.
//  * Atomic pair invariant: routing rollback and rip-up repair always lift
//    or commit both legs (P and N) together — never leaving an orphan leg.

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "kr/geometry.hpp"
#include "kr/kicad_pcb.hpp"

namespace kr {

enum class DiffPairStrategy {
    Joint,
    LeadAndFollow,
};

const char* diff_pair_strategy_name(DiffPairStrategy strategy);

struct Board;
struct RouterOptions;

struct DiffPairRouteOptions {
    DiffPairStrategy strategy = DiffPairStrategy::Joint;

    // Standing safety margins (AGENTS.md): 10 um vs static copper/edge/holes,
    // 1 um between our own routed copper.
    double static_margin_um = 10.0;
    double routed_margin_um = 1.0;

    // Hole distance of different nets. It has no effect if the board minimum is larger.
    double hole_to_hole_other_net_um = 0.0;

    // Routing grid step (um). 0 = auto-derived deterministically from pair width and gap.
    double grid_pitch_um = 0.0;

    // Coupled-geometry evaluation tolerances (matching Waffle comparison protocol:
    // 0.05 mm gap tolerance, 5 deg angle tolerance, 0.05 mm sample spacing).
    double gap_tolerance_um = 50.0;
    double angle_tolerance_deg = 5.0;
    double sample_step_um = 50.0;

    // Return-path check distance (um) for nearby reference-net stitching vias when
    // changing reference planes.
    double return_via_max_dist_um = 2500.0;

    // Deterministic search cost weights.
    double via_cost_factor = 12.0;
    double bend_cost_factor = 0.25;
    double uncoupled_penalty = 3.0;
    double ref_gap_penalty = 4.0;

    // Deterministic expansion and retry budgets (never wall-clock time).
    int max_expansions = 250000;
    int max_lead_follow_retries = 4;
    int max_repair_attempts = 4;

    bool allow_vias = true;
    // Apply KiCad 10 built-in board defaults when .kicad_pro omits a board floor.
    bool use_kicad_default_floors = true;

    // Optional explicit via geometry override (subject to board/class floors).
    std::optional<double> via_diameter_um;
    std::optional<double> via_drill_um;

    // Connect each intermediate footprint between the explicit source and load.
    bool route_fly_by = false;

    // A plan can supply extra DSN keepouts. Both inputs live through route_diff_pairs().
    const Board* routing_board = nullptr;
    const RouterOptions* routing_options = nullptr;

    // Joint search only. Exchange the sides of a mirrored pair across a layer change.
    bool staggered_crossover = false;

    // Plan item 1106: opt-in deterministic escape-trap detection, guard-halo pair
    // re-routing, and save/reload length-invariance verification. Default OFF so
    // default-off pair routes remain byte-identical.
    bool escape_guard = false;
    int escape_guard_max_passes = 3;
    // Configurable standoff radius around trapped non-pair pads (um).
    // 0 = auto-derived deterministically from design rules.
    double escape_guard_radius_um = 0.0;
    // Bounded local reachability probe window radius (um). 0 = auto-derived.
    double escape_guard_probe_radius_um = 0.0;
    // Deterministic per-pad expansion cap for the escape-trap probe (never wall-clock time).
    int escape_guard_probe_max_expansions = 4000;
    // Optional minimum combined parallel coupling fraction preserved during guard passes (0 = off).
    double escape_guard_min_coupling_fraction = 0.0;

    // Verify pad-center-to-pad-center + via-barrel length invariance across write-back/reload.
    bool verify_reload_length_invariance = false;
    double reload_length_tolerance_um = 1.0;
};

struct PairedViaRecord {
    Vec2 pos_p_um;
    Vec2 pos_n_um;
    double size_um = 0.0;
    double drill_um = 0.0;
    std::string via_type = "through";
    std::string from_layer;
    std::string to_layer;
    double center_spacing_um = 0.0;
    bool polarity_preserved = true;
    bool transition_permitted = true;
    bool return_path_checked = false;
    bool return_path_ok = true;
    std::string return_path_note;
    bool staggered_crossover = false;
};

struct CoupledPairMetrics {
    std::string pair_name;
    std::string net_p;
    std::string net_n;

    bool endpoints_connected = false;
    bool polarity_preserved = false;

    double target_width_um = 0.0;
    double target_gap_um = 0.0;
    double gap_tolerance_um = 50.0;

    double leg_p_length_um = 0.0;
    double leg_n_length_um = 0.0;
    double signed_skew_um = 0.0;  // leg_p_length_um - leg_n_length_um
    double abs_skew_um = 0.0;

    std::optional<double> signed_delay_skew_ps;
    std::string delay_unavailable_reason;

    double leg_p_parallel_length_um = 0.0;
    double leg_n_parallel_length_um = 0.0;
    double leg_p_parallel_fraction = 0.0;
    double leg_n_parallel_fraction = 0.0;
    double combined_parallel_fraction = 0.0;

    double leg_p_longest_uncoupled_um = 0.0;
    double leg_n_longest_uncoupled_um = 0.0;
    double max_longest_uncoupled_um = 0.0;

    double leg_p_narrow_length_um = 0.0;
    double leg_n_narrow_length_um = 0.0;
    double leg_p_narrow_share = 0.0;
    double leg_n_narrow_share = 0.0;
    double combined_narrow_share = 0.0;
    double max_breakout_distance_um = 0.0;
    double max_narrow_leg_length_um = 0.0;
    std::vector<PairWidthLayerLength> length_by_width_layer;

    std::optional<double> min_edge_gap_um;
    std::optional<double> mean_coupled_edge_gap_um;

    int leg_p_via_count = 0;
    int leg_n_via_count = 0;
    int paired_via_transitions = 0;
    int unpaired_via_count = 0;
    bool all_via_transitions_permitted = true;

    int return_path_gap_count = 0;
    std::vector<std::string> violations;
};

struct RoutedDiffPairResult {
    std::string pair_name;
    std::string net_p;
    std::string net_n;
    DiffPairStrategy strategy = DiffPairStrategy::Joint;

    bool routed = false;
    bool refused_hard_limit = false;
    bool locked = false;

    ResolvedPairRules resolved_rules;
    double effective_via_diameter_um = 0.0;
    double effective_via_drill_um = 0.0;
    double effective_via_pitch_um = 0.0;

    std::vector<KiCadSegment> segments_p;
    std::vector<KiCadSegment> segments_n;
    std::vector<KiCadVia> vias_p;
    std::vector<KiCadVia> vias_n;
    std::vector<PairedViaRecord> paired_vias;

    int expansions = 0;
    int attempts = 0;
    int ripup_count = 0;

    CoupledPairMetrics metrics;
    std::vector<std::string> refusal_reasons;
    std::vector<std::string> notes;
};

struct DiffEscapeGuardReport {
    bool enabled = false;
    int guard_passes_run = 0;
    int trapped_pads_before = 0;
    int trapped_pads_after = 0;
    std::vector<std::string> trapped_pad_ids_before;
    std::vector<std::string> trapped_pad_ids_after;
    std::vector<std::string> guard_pad_ids;
    double guard_radius_um = 0.0;
    int probe_expansions = 0;
    int rerouted_pairs = 0;
    int rollbacks = 0;
    bool improved = false;
    bool modified = false;
    std::vector<std::string> notes;
};

struct DiffPairReloadLengthPair {
    std::string pair_name;
    std::string net_p;
    std::string net_n;
    bool ok = false;
    bool endpoints_connected_before = false;
    bool endpoints_connected_after = false;
    double in_memory_leg_p_um = 0.0;
    double reloaded_leg_p_um = 0.0;
    double delta_leg_p_um = 0.0;
    double in_memory_leg_n_um = 0.0;
    double reloaded_leg_n_um = 0.0;
    double delta_leg_n_um = 0.0;
    double in_memory_via_barrel_p_um = 0.0;
    double reloaded_via_barrel_p_um = 0.0;
    double in_memory_via_barrel_n_um = 0.0;
    double reloaded_via_barrel_n_um = 0.0;
    double in_memory_skew_um = 0.0;
    double reloaded_skew_um = 0.0;
    double delta_skew_um = 0.0;
    double max_delta_um = 0.0;
    std::string error;
};

struct DiffPairReloadLengthReport {
    bool checked = false;
    bool ok = true;
    double tolerance_um = 1.0;
    double max_delta_um = 0.0;
    std::vector<DiffPairReloadLengthPair> pairs;
    std::vector<std::string> notes;
};

struct DiffPairBoardRouteResult {
    DiffPairStrategy strategy = DiffPairStrategy::Joint;
    bool all_routed = false;
    int pairs_requested = 0;
    int pairs_routed = 0;
    int pairs_refused = 0;
    int total_expansions = 0;
    int total_atomic_ripups = 0;
    int total_rollbacks = 0;

    std::vector<RoutedDiffPairResult> pairs;
    KiCadEditSet edits;
    std::string routed_pcb_text;
    std::vector<std::string> notes;
    DiffEscapeGuardReport escape_guard;
    DiffPairReloadLengthReport reload_length_check;
};

// True for a zone whose fill stays in its position: KiCad does not fill a zone with fewer than three
// corners again, and a teardrop is a part of its pad, via or track. The fill of each other zone moves away
// from a new track when KiCad fills the zones again, so that a pair can cross it.
bool zone_fill_is_fixed(const KiCadPcb& pcb, const KiCadZone& zone);

// Route one or more declared differential pairs onto `pcb` using the chosen strategy.
// Respects hard rule floors before proposing any copper, preserves coupled geometry
// across repairs, and enforces atomic pair rip-up and rollback.
DiffPairBoardRouteResult route_diff_pairs(const KiCadPcb& pcb,
                                          const std::vector<DiffPairIntent>& intents,
                                          const KiCadDesignRules& rules,
                                          const DiffPairRouteOptions& options = {});

// Convenience wrapper for routing a single declared pair.
RoutedDiffPairResult route_diff_pair(const KiCadPcb& pcb, const DiffPairIntent& intent,
                                     const KiCadDesignRules& rules,
                                     const DiffPairRouteOptions& options = {},
                                     std::string* routed_pcb_text_out = nullptr);

// Atomic pair rip-up: if `net_name` belongs to an unlocked routed pair in `state`,
// removes BOTH legs (P and N segments and vias) and rebuilds `state.edits` and
// `state.routed_pcb_text`. Returns true if a pair was ripped up, false if not found
// or locked (in which case neither leg is modified).
bool atomic_rip_up_pair_by_net(DiffPairBoardRouteResult& state, const KiCadPcb& original_pcb,
                               std::string_view net_name);

// Verify on a native KiCadPcb that every declared pair satisfies the atomic invariant:
// either both legs carry copper or neither leg carries copper (no orphan single leg).
bool check_pair_atomicity_invariant(const KiCadPcb& pcb, const std::vector<DiffPairIntent>& intents,
                                    std::vector<std::string>* violations = nullptr);

// Measure coupled differential-pair geometry metrics on final native copper in `pcb`:
// parallel fraction within gap tolerance, longest uncoupled run, signed skew (and delay
// skew when stackup supplies dielectric inputs), paired vs unpaired via transitions,
// polarity preservation, and reference-plane gaps.
CoupledPairMetrics measure_coupled_pair_metrics(const KiCadPcb& pcb, const DiffPairIntent& intent,
                                                double target_gap_um,
                                                const KiCadDesignRules* rules = nullptr,
                                                const DiffPairRouteOptions& options = {});

// Verify that pad-center-to-pad-center + via-barrel lengths computed in memory before
// write-back match the lengths re-measured after reloading the written `.kicad_pcb`
// within `< tolerance_um` (default 1.0 um) across coupled runs, meanders, and paired vias.
DiffPairReloadLengthReport check_diff_pair_reload_length_invariance(
    const KiCadPcb& original_pcb, const std::vector<DiffPairIntent>& intents,
    const DiffPairBoardRouteResult& routed, const KiCadDesignRules* rules = nullptr,
    double tolerance_um = 1.0);

DiffPairReloadLengthReport check_diff_pair_reload_length_invariance(
    const KiCadPcb& pre_save_pcb, const std::string& saved_pcb_text,
    const std::vector<DiffPairIntent>& intents, const KiCadDesignRules* rules = nullptr,
    double tolerance_um = 1.0);

}  // namespace kr
