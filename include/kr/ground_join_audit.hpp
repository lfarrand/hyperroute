// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Check where separate ground nets join (plan item 344).
//
// Reuses the physical copper contact graph and Dijkstra path search of item 203
// (src/copper_graph.hpp, src/protection_audit.cpp). A join is a net tie, a fitted
// part below a stated impedance (such as a 0 ohm resistor or ferrite bead), a
// mounting hole that connects a shield, or a direct copper short.
//
// Conventions:
//  * Read-only: never modifies the input KiCadPcb.
//  * Deterministic: results do not depend on record order or thread count.
//  * Without a plan specification, lists detected joins and signal distances
//    with no pass/fail verdict (status = Informational or NotApplicable).
//  * With a plan specification, checks each assembly variant (base plus every
//    board variant) for missing joins, extra or unpermitted joins, and
//    unassessed conditions.

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

#include "kr/geometry.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/protection_audit.hpp"

namespace kr {

inline constexpr double kDefaultMaxGroundJoinImpedanceOhm = 1.0;

struct GroundJoinPermittedSpec {
    std::string net_a;
    std::string net_b;
    int expected_count = 1;                  // >= 0; 0 means these two ground nets must not join
    std::vector<std::string> allowed_parts;  // Empty: any valid join part is permitted.
    std::vector<std::string> allowed_kinds;  // Empty: any join kind is permitted.

    bool operator==(const GroundJoinPermittedSpec&) const = default;
};

struct GroundJoinPartSpec {
    std::string ref;
    // "resistor", "ferrite", "net_tie", "mounting_hole", "jumper", "capacitor", "isolated"
    std::string kind;
    std::optional<double> impedance_ohm;
    std::vector<ProtectionPadPair> pairs;
    std::string shield;  // Optional shared shield/chassis name for mounting holes.
    std::string source;

    bool operator==(const GroundJoinPartSpec&) const = default;
};

struct GroundJoinSpec {
    std::vector<std::string> ground_nets;
    double max_join_impedance_ohm = kDefaultMaxGroundJoinImpedanceOhm;
    std::vector<GroundJoinPermittedSpec> permitted_joins;
    std::vector<GroundJoinPartSpec> parts;

    bool operator==(const GroundJoinSpec&) const = default;
};

enum class GroundJoinType {
    NetTie,
    LowImpedancePart,
    MountingHole,
    CopperShort,
};

const char* ground_join_type_text(GroundJoinType type);

enum class GroundJoinStatus {
    NotApplicable,
    Informational,
    Pass,
    Fail,
    Unassessed,
};

const char* ground_join_status_text(GroundJoinStatus status);

enum class GroundJoinFindingKind {
    MissingJoin,
    ExtraJoin,
    Unassessed,
};

const char* ground_join_finding_kind_name(GroundJoinFindingKind kind);

struct DetectedGroundJoin {
    std::string net_a;
    std::string net_b;
    GroundJoinType type = GroundJoinType::LowImpedancePart;
    std::string part_kind;  // Specific kind: "net_tie", "resistor", "ferrite", "jumper", "mounting_hole", "copper_short"
    std::string ref;
    std::string value;
    std::optional<double> impedance_ohm;
    std::string layer;
    Vec2 position_um{};
    bool certain = true;
    bool permitted = true;
    std::vector<ProtectionPathStep> path;
    std::string path_text;
};

struct GroundJoinFinding {
    GroundJoinFindingKind kind = GroundJoinFindingKind::MissingJoin;
    std::string variant;  // Empty for the base assembly.
    std::string net_a;
    std::string net_b;
    std::string ref;
    std::optional<Vec2> position_um;
    std::string layer;
    int expected_count = 0;
    int actual_count = 0;
    std::string reason;
    std::string path_text;
};

struct GroundCrossingSignal {
    std::string net;
    std::string net_a;
    std::string net_b;
    std::string evidence;  // "plane_crossing", "component_domain", or "plane_crossing+component_domain"
    Vec2 crossing_pos_um{};
    std::optional<double> nearest_join_distance_mm;
    std::string nearest_join_ref;
    std::optional<Vec2> nearest_join_pos_um;
};

struct GroundJoinVariantReport {
    std::string variant;  // Empty for the base assembly.
    GroundJoinStatus status = GroundJoinStatus::NotApplicable;
    std::vector<DetectedGroundJoin> joins;
    std::vector<GroundJoinFinding> findings;
    std::vector<GroundCrossingSignal> signals;
    std::vector<std::string> notes;
};

struct GroundJoinAuditReport {
    bool has_plan = false;
    double max_join_impedance_ohm = kDefaultMaxGroundJoinImpedanceOhm;
    GroundJoinStatus status = GroundJoinStatus::NotApplicable;
    std::vector<std::string> ground_nets;
    std::vector<GroundJoinVariantReport> variants;

    bool active() const { return has_plan || ground_nets.size() >= 2; }
};

// Read-only. The result does not depend on the order of the board records or the plan entries.
GroundJoinAuditReport audit_ground_joins(const KiCadPcb& pcb,
                                         const std::optional<GroundJoinSpec>& spec = std::nullopt);

std::size_t count_ground_join_findings(const GroundJoinAuditReport& report, GroundJoinFindingKind kind);

std::string format_ground_joins_json(const GroundJoinAuditReport& report);
std::string render_ground_joins_html(const GroundJoinAuditReport& report);

}  // namespace kr
