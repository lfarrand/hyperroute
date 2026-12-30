// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Read-only parallel-run and backward-coupling audit on native KiCad boards (plan item 338).
//
// Conventions:
//  * All internal lengths and coordinates are in micrometres (um) in KiCad's native
//    board frame (+X right, +Y down); serialized JSON uses explicit units (mm, um, ratio).
//  * Measures total parallel-run length per canonical net pair (net_a < net_b) across
//    same-layer runs and adjacent-layer overlapping runs, including diagonal tracks and arcs.
//  * Subdivision-invariant: splitting any straight segment or arc into pieces produces the
//    same total length, gap statistics, and rule evaluations.
//  * Backward coupling Kb = 0.25 * (kC + kL) is estimated from a 2D quasi-TEM electrostatic
//    Method-of-Moments model (image-series microstrip / parallel-plate stripline and broadside
//    Green's function) only when a complete stackup and reference plane exist. Without a
//    stackup, coupling limits are marked unassessed and never given a pass.
//  * Without user limits, the audit reports the measured list with status "list_only" and
//    emits no findings and no verdict change.

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "kr/geometry.hpp"
#include "kr/kicad_pcb.hpp"

namespace kr {

inline constexpr std::size_t kMaxParallelGapPairs = 4;

enum class ParallelRunFindingKind {
    LengthExceeded,
    CouplingExceeded,
    Unassessed,
};

const char* parallel_run_finding_kind_name(ParallelRunFindingKind kind);

// One (gap, max_length) tier in an Allegro-style Max Parallel rule for a net class.
struct ParallelGapLimit {
    double max_gap_um = 0.0;     // Applies to unshielded parallel runs with gap <= max_gap_um.
    double max_length_um = 0.0;  // Maximum permitted cumulative parallel length at this gap.

    bool operator==(const ParallelGapLimit&) const = default;
};

struct NetClassParallelRule {
    std::string net_class;                  // Net class name or "*" for all classes.
    std::vector<ParallelGapLimit> limits;   // Up to kMaxParallelGapPairs (4) pairs.

    bool operator==(const NetClassParallelRule&) const = default;
};

struct ParallelRunGroupSpec {
    std::string name;
    std::vector<std::string> net_patterns;  // Exact net names or globs (*, ?).

    bool operator==(const ParallelRunGroupSpec&) const = default;
};

// Declarative parallel-run specification (used in RoutingPlan and BoardAuditOptions,
// and shared with item 339 for aggressor/victim routing cost).
struct ParallelRunSpec {
    std::vector<std::string> aggressors;                // Net names or globs (*, ?).
    std::vector<std::string> victims;                   // Net names or globs (*, ?).
    std::vector<ParallelRunGroupSpec> permitted_groups; // Groups whose members may run together.
    std::vector<NetClassParallelRule> class_rules;      // Up to 4 (gap, max_length) pairs per class.
    std::optional<double> max_length_mm;                // Optional plan parallel-length limit (mm).
    std::optional<double> max_gap_mm;                   // Optional gap ceiling for max_length_mm (mm).
    std::optional<double> max_backward_coupling;        // Optional saturated NEXT Kb limit in (0, 0.5].
    bool exempt_diff_pairs = true;                      // Exempt P/N sides of differential pairs by default.
    bool exempt_length_groups = true;                   // Exempt nets in the same length group by default.

    bool empty() const {
        return aggressors.empty() && victims.empty() && permitted_groups.empty() &&
               class_rules.empty() && !max_length_mm.has_value() && !max_gap_mm.has_value() &&
               !max_backward_coupling.has_value() && exempt_diff_pairs && exempt_length_groups;
    }

    bool has_limits() const {
        return !class_rules.empty() || max_length_mm.has_value() || max_backward_coupling.has_value();
    }

    bool operator==(const ParallelRunSpec&) const = default;
};

struct ParallelRunAuditOptions {
    ParallelRunSpec spec;
    std::vector<ParallelRunGroupSpec> length_groups;
    std::vector<std::pair<std::string, std::string>> explicit_diff_pairs;
    std::vector<std::string> reference_nets;  // Empty => auto-detect GND/power zone nets.

    double angle_tolerance_deg = 5.0;
    std::optional<double> same_layer_max_gap_um;  // Default auto: max(1500 um, max declared rule gap).
    double adjacent_layer_max_xy_gap_um = 0.0;    // 0 => broadside XY copper overlap only.
    double min_reported_length_um = 100.0;        // Minimum pair length to list (lowered if a rule is smaller).
    bool include_shielded_adjacent = true;        // Record adjacent overlaps separated by a plane as shielded.
    bool geometry_only = false;  // Skip field extraction for live SI screens.
};

struct BackwardCouplingEstimate {
    bool available = false;
    double kb = 0.0;       // Saturated backward crosstalk coefficient Kb = 0.25 * (kC + kL).
    double kc = 0.0;       // Capacitive coupling coefficient kC = -C12 / sqrt(C11 * C22).
    double kl = 0.0;       // Inductive coupling coefficient kL = L12 / sqrt(L11 * L22).
    std::string topology;  // "microstrip", "stripline", "broadside_stripline", "broadside_microstrip".
    std::string unavailable_reason;
};

struct ParallelRunLayerBreakdown {
    std::string layer_a;
    std::string layer_b;
    bool same_layer = true;
    bool reference_plane_between = false;
    std::string intervening_plane_layer;
    double length_um = 0.0;
    double min_gap_um = 0.0;
    double weighted_avg_gap_um = 0.0;
    double min_xy_gap_um = 0.0;
    std::optional<double> vertical_gap_um;
    std::optional<double> height_above_ref_um;
    std::optional<double> upper_ref_height_um;
    std::string topology = "unknown";
    double representative_width_a_um = 0.0;
    double representative_width_b_um = 0.0;
    std::optional<double> backward_coupling_kb;
    std::string coupling_unavailable_reason;
    Vec2 witness_pos_um;
    Vec2 witness_end_um;
};

struct ParallelRunPairReport {
    std::string net_a;
    std::string net_b;
    std::vector<std::string> classes_a;
    std::vector<std::string> classes_b;
    double total_same_layer_length_um = 0.0;
    double total_adjacent_unshielded_length_um = 0.0;
    double total_adjacent_shielded_length_um = 0.0;
    double total_unshielded_length_um = 0.0;
    double min_gap_um = 0.0;
    std::optional<double> height_above_ref_um;
    std::optional<double> max_backward_coupling_kb;
    std::string coupling_unavailable_reason;
    bool exempt = false;
    std::string exemption_reason;
    bool matches_aggressor_victim = false;
    std::vector<ParallelRunLayerBreakdown> by_layer;
};

struct ParallelRunFinding {
    ParallelRunFindingKind kind = ParallelRunFindingKind::LengthExceeded;
    std::string severity = "error";
    std::string net_a;
    std::string net_b;
    std::string layer_a;
    std::string layer_b;
    bool same_layer = true;
    std::string rule_source;
    double measured_value = 0.0;
    double limit_value = 0.0;
    std::string units;
    std::optional<double> gap_um;
    std::optional<double> height_above_ref_um;
    Vec2 pos_um;
    Vec2 end_um;
    std::string message;
};

struct ParallelRunReport {
    bool has_limits = false;
    std::string status = "list_only";  // "list_only", "pass", "fail", or "unassessed"
    bool stackup_available = false;
    std::string coupling_formula;
    std::vector<std::string> coupling_limits;
    int pairs_measured = 0;
    int pairs_exempt = 0;
    std::vector<ParallelRunPairReport> pairs;
    std::vector<ParallelRunFinding> findings;
};

// Parse `--max-parallel CLASS:GAP1=LEN1[,GAP2=LEN2[,GAP3=LEN3[,GAP4=LEN4]]]` (mm).
bool parse_max_parallel_spec(std::string_view spec, NetClassParallelRule& out, std::string& error);

// Compute 2D quasi-TEM saturated backward coupling Kb = 0.25 * (kC + kL) for a cross section.
// Supported topologies: "microstrip", "stripline", "broadside_stripline", "broadside_microstrip".
BackwardCouplingEstimate estimate_backward_coupling(
    std::string_view topology,
    double width_a_um,
    double width_b_um,
    double gap_um,
    double copper_thickness_um,
    double h1_um,
    double er1,
    double h2_um = 0.0,
    double er2 = 0.0,
    double h_sep_um = 0.0,
    double er_sep = 0.0);

// Audit parallel runs on a native KiCad PCB (read-only).
ParallelRunReport audit_parallel_runs(const KiCadPcb& pcb,
                                      const KiCadDesignRules* rules = nullptr,
                                      const ParallelRunAuditOptions& options = {});

// Deterministic JSON and self-contained HTML formatters.
std::string format_parallel_runs_json(const ParallelRunReport& report);
std::string render_parallel_runs_html(const ParallelRunReport& report);

}  // namespace kr
