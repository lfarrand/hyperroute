// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Parallel-plate copper overlap capacitance estimate at switching nodes and
// across isolation barriers (plan item 252).
//
// Conventions:
//  * The user marks nets as switching, quiet, or driven_shield and sets
//    per-pair capacitance limits in picofarads (pF).
//  * Parallel-plate capacitance between distinct copper layers is estimated
//    from unshielded overlap area, physical stackup dielectric thickness, and
//    relative permittivity (epsilon_r):
//      C_est = eps_0 * A / sum_k(d_k / eps_r,k)
//    where eps_0 = 8.8541878128e-12 F/m (8.8541878128e-3 pF/mm).
//  * This figure is a parallel-plate estimate only: it excludes fringing
//    fields, same-layer edge coupling, and via-barrel capacitance.
//  * Missing stackup data (thickness or epsilon_r) or unmeasured copper
//    (such as an unfilled zone or an unknown net) gives unknown, never a pass
//    and never a silent dielectric guess.

#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "kr/geometry.hpp"

namespace kr {

struct KiCadPcb;

// Vacuum permittivity eps_0 in pF/mm (8.8541878128e-12 F/m).
inline constexpr double kVacuumPermittivityPfPerMm = 8.8541878128e-3;

enum class CopperOverlapRole {
    Switching,
    Quiet,
    DrivenShield,
};

const char* copper_overlap_role_name(CopperOverlapRole role);
std::optional<CopperOverlapRole> parse_copper_overlap_role(std::string_view name);

struct CopperOverlapPairSpec {
    std::string net_a;
    std::string net_b;
    double max_capacitance_pf = 0.0;

    bool operator==(const CopperOverlapPairSpec&) const = default;
};

struct CopperOverlapSpec {
    std::map<std::string, CopperOverlapRole> nets;
    std::vector<CopperOverlapPairSpec> pairs;

    bool empty() const { return nets.empty() && pairs.empty(); }
    bool operator==(const CopperOverlapSpec&) const = default;
};

// Strictly parse a standalone JSON file (schema_version = 1, nets, pairs).
// Throws std::invalid_argument on invalid JSON, unknown keys, bad roles,
// duplicate pairs, or non-positive capacitance limits.
CopperOverlapSpec parse_copper_overlap_json(std::string_view text);

enum class CopperOverlapStatus { Pass, Unknown, Fail };
const char* copper_overlap_status_name(CopperOverlapStatus status);

enum class CopperOverlapFindingKind {
    CapacitanceExceeded,
    StackupMissing,
    NotMeasured,
};
const char* copper_overlap_finding_kind_name(CopperOverlapFindingKind kind);

struct CopperOverlapLayerPair {
    std::string layer_a;  // Copper layer of net_a.
    std::string layer_b;  // Copper layer of net_b (distinct from layer_a).
    double overlap_area_mm2 = 0.0;   // Unshielded vertical overlap area.
    double shielded_area_mm2 = 0.0;  // Overlap area blocked by intermediate-layer copper.
    std::optional<double> dielectric_thickness_mm;
    std::optional<double> effective_epsilon_r;
    std::optional<double> estimated_capacitance_pf;  // Parallel-plate estimate; nullopt if stackup missing.
    std::vector<std::string> shield_nets;            // Intermediate-layer nets shielding part of this overlap.
    std::optional<Vec2> center_um;
};

struct CopperOverlapPairResult {
    std::string net_a;
    std::string net_b;
    std::optional<CopperOverlapRole> role_a;
    std::optional<CopperOverlapRole> role_b;
    double max_capacitance_pf = 0.0;
    double overlap_area_mm2 = 0.0;
    double shielded_area_mm2 = 0.0;
    std::optional<double> estimated_capacitance_pf;  // Sum of parallel-plate estimates; nullopt when unknown.
    CopperOverlapStatus result = CopperOverlapStatus::Unknown;
    std::optional<CopperOverlapFindingKind> finding;
    std::optional<Vec2> overlap_center_um;
    std::vector<CopperOverlapLayerPair> layer_pairs;
    std::vector<std::string> reasons;
};

struct CopperOverlapReport {
    std::map<std::string, CopperOverlapRole> nets;
    std::vector<CopperOverlapPairResult> pairs;

    bool empty() const { return nets.empty() && pairs.empty(); }
    int count(CopperOverlapStatus status) const;
};

// Return nets that must not be penalized for lacking a ground/power reference
// plane underneath them (all switching nets and any net paired in a capacitance
// limit). This ensures adding ground copper never improves the audit score.
std::set<std::string> copper_overlap_reference_exempt_nets(const CopperOverlapSpec& spec);

// Read-only parallel-plate capacitance audit over tracks, arcs, pads, vias,
// and filled zones across distinct copper layers.
CopperOverlapReport audit_copper_overlap(const KiCadPcb& pcb, const CopperOverlapSpec& spec);

// Deterministic JSON and HTML renderers (both explicitly state that every
// capacitance value is a parallel-plate estimate).
std::string format_copper_overlap_json(const CopperOverlapReport& report);
std::string render_copper_overlap_html(const CopperOverlapReport& report);

}  // namespace kr
