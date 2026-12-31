// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Insulation requirements for each pair of voltage domains (plan items 246 and 247).
//
// The user supplies the domains and every value. The program supplies none.
// A missing input, a conflict or copper without a measured shape gives unknown, never pass.

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "kr/geometry.hpp"
#include "kr/insulation_3d_z.hpp"
#include "kr/insulation_construction.hpp"
#include "kr/isolation_slots.hpp"

namespace kr {

struct KiCadPcb;

// The user gives these values for one pair. An empty field is a missing input.
struct InsulationRecord {
    std::optional<double> working_voltage_v;
    std::optional<double> peak_voltage_v;
    std::optional<std::string> insulation_type;
    std::optional<int> pollution_degree;
    std::optional<std::string> material_group;
    std::optional<std::string> standard;
    std::optional<std::string> edition;
    std::optional<std::string> supplied_by;
    std::optional<double> min_clearance_mm;
    std::optional<double> min_creepage_mm;
    std::optional<double> min_slot_width_mm;  // Optional unless a slot or unplated hole affects creepage.
    std::optional<double> min_inner_clearance_mm;  // Optional. Separate inner-layer spacing requirement.
    std::optional<double> min_interlayer_clearance_mm;
    std::optional<double> max_dielectric_field_kv_per_mm;
    std::optional<double> reduced_clearance_mm;    // Optional. Applies only with a qualified coating construction.
    std::optional<double> reduced_creepage_mm;     // Optional. Applies only with a qualified coating construction.
    InsulationConstruction construction;           // Optional per-pair construction record override.
};

// One field of a record for the checks and the reports, in a fixed order.
struct InsulationField {
    const char* name;
    std::optional<std::string> value;
    bool is_text;
    bool required;
};
std::vector<InsulationField> insulation_fields(const InsulationRecord& record);

struct InsulationDomain {
    std::string name;
    std::vector<std::string> nets;  // Exact net names or patterns with * and ?.
};

struct InsulationPair {
    std::string a, b;  // Domain names with a < b.
    InsulationRecord record;
};

// The center is the footprint origin or the center of a mounting hole.
struct InsulationHardware {
    std::string name, reference, layer, potential;
    int hole = 0;  // The first mounting hole in pad order is 1. Zero selects the part.
    std::string outline;
    Vec2 size_mm;
    std::optional<double> position_tolerance_mm;
};

struct InsulationSpec {
    std::vector<InsulationDomain> domains;  // In name order.
    std::vector<InsulationPair> pairs;      // In file order. One pair can have more than one record.
    InsulationConstruction construction;    // Optional board-level default construction record.
    std::vector<InsulationHardware> hardware;

    bool empty() const { return domains.empty(); }
};

// Throw std::invalid_argument for invalid JSON, an unknown key or an impossible value.
InsulationSpec parse_insulation_json(std::string_view text);

enum class InsulationResult { Pass, Unknown, Fail };
const char* insulation_result_name(InsulationResult result);

enum class InsulationFindingKind {
    ClearanceLow,
    CreepageLow,
    InnerClearanceLow,
    InterlayerClearanceLow,
    DielectricFieldHigh,
    InputMissing,
    RecordConflict,
    NotMeasured,
    UnqualifiedCoating,
};
const char* insulation_finding_kind_name(InsulationFindingKind kind);

// One point along a measured air or surface path (plan item 247).
struct InsulationPathPoint {
    Vec2 pos_um;
    std::string layer;  // "F.Cu", "B.Cu" or "Edge.Cuts"
};

struct InsulationCheck {
    std::string requirement;                          // clearance, creepage, inner_clearance or coating_credit
    std::optional<double> required_mm;                // Applied distance (reduced only when qualified).
    std::optional<double> base_required_mm;           // Unreduced distance supplied by the user.
    std::optional<double> measured_mm;                // Measured air, surface or inner distance, when available.
    bool reduced_applied = false;                     // True only when a qualified coating reduced required_mm.
    std::optional<std::string> qualifying_document;   // Document that qualifies the reduced distance.
    InsulationResult result = InsulationResult::Unknown;
    std::optional<InsulationFindingKind> finding;
    std::vector<std::string> reasons;
    std::optional<InterlayerMeasurement> interlayer;
    std::vector<InsulationPathPoint> witness_path;  // Populated on failure (air or surface path).
};

struct InsulationPairResult {
    std::string a, b;
    std::vector<InsulationRecord> records;                         // Every record for the pair, in file order.
    InsulationConstruction construction;                           // Effective construction record when records agree.
    CoatingCreditDecision coating_credit;                          // Coating reduction decision for this pair.
    std::vector<std::string> missing;                              // Required fields that a record lacks.
    std::vector<std::string> conflicts;                            // Fields with different values.
    std::optional<double> air_distance_mm;                         // Straight distance on one outer face.
    std::vector<std::string> air_between;                          // The two objects at that distance.
    std::vector<InsulationPathPoint> air_path;                     // The two endpoints of the shortest air path.
    std::vector<InsulationLayerDistance> outer_surface_distances;  // Shortest distance per outer face.
    std::optional<double> surface_distance_mm;                     // Shortest path along the outer board surface.
    std::vector<std::string> surface_between;                      // The two objects at that distance.
    std::vector<InsulationPathPoint> surface_path;                 // Waypoints of the shortest surface path.
    std::vector<std::string> surface_uncovered;                    // Reasons when the surface model does not cover the board.
    std::optional<double> inner_layer_distance_mm;                 // Straight distance on one inner copper layer.
    std::string inner_layer_name;                                  // Inner layer of inner_layer_distance_mm.
    std::vector<std::string> inner_layer_between;                  // The two objects at inner_layer_distance_mm.
    std::vector<InsulationLayerDistance> inner_layer_distances;    // Shortest distance per inner copper layer.
    std::optional<double> lower_bound_mm;                          // No path between the domains is shorter than this.
    std::optional<double> inner_lower_bound_mm;                    // Plan-view lower bound across inner copper.
    std::vector<std::string> bound_through;                        // The other domains, nets and objects on that path.
    std::vector<InsulationCheck> checks;
    std::optional<IsolationSlotReport> isolation_slots;
    InsulationResult result = InsulationResult::Unknown;  // The worst result of the checks.
};

struct InsulationEnvelope {
    InsulationHardware hardware;
    Vec2 center_um;
    double rotation_deg = 0;

    std::string description() const;
};

struct InsulationDomainNets {
    std::string name;
    std::vector<std::string> nets;
};

struct InsulationReport {
    InsulationConstruction construction;    // Board-level construction record, if supplied.
    std::vector<InsulationDomainNets> domains;
    std::vector<InsulationPairResult> pairs;
    std::vector<InsulationEnvelope> envelopes;
    std::vector<std::string> hardware_unknown;

    bool empty() const { return pairs.empty(); }
    int count(InsulationResult result) const;
    int count_reduced_applied() const;
    int count_unqualified_coating() const;
};

// Check every pair of declared domains. A pair without a record is unknown.
InsulationReport audit_insulation(const KiCadPcb& pcb, const InsulationSpec& spec);
InsulationReport audit_insulation(const KiCadPcb& pcb, const InsulationSpec& spec, const IsolationSlotLimits& limits);
std::string format_insulation_json(const InsulationReport& report);

}  // namespace kr
