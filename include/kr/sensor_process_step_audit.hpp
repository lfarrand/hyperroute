// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/assembly_variant.hpp"

#include <compare>
#include <cstddef>
#include <map>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace kr {

struct SensorPackage {
    std::string part_family, part_number, package, package_revision;
    auto operator<=>(const SensorPackage&) const = default;
};

struct SensorQualification {
    std::string part_family, package_revision;
};

enum class SensorProcess {
    PresolderBake, AqueousWash, SolventWash, NoCleanRinse, BlowOff, UltrasonicCleaning,
    Acrylic, Silicone, Urethane, Parylene, SolventCarrier
};

enum class SensorDecision { Incomplete, Allowed, Conditional, Forbidden, Advisory };
enum class SensorSealKind { FactoryTape, CoatingCover, ManualSeal };
enum class SensorSealRating { Unproved, CoatingOnly, WashProof };

struct SensorClause {
    std::string document_id, clause;
    SensorDecision decision = SensorDecision::Incomplete;
    std::optional<SensorSealRating> required{};  // Only for conditional permission.
    auto operator<=>(const SensorClause&) const = default;
};

using SensorProcessRules = std::map<SensorPackage, std::map<SensorProcess, std::vector<SensorClause>>>;

struct SensorSeal {
    SensorSealRating rating = SensorSealRating::Unproved;
    std::string proof_id;
    bool operator==(const SensorSeal&) const = default;
};

struct SensorSealChange {
    std::string reference;
    SensorSealKind kind;
    std::optional<SensorSeal> apply;  // An empty value removes this seal only.
    bool operator==(const SensorSealChange&) const = default;
};

struct SensorExposure {
    // Include each process in the step. Include a solvent carrier separately.
    std::vector<SensorProcess> processes;
    bool msl_bake_requested = false;  // A request adds a presolder bake to the checks.
    bool operator==(const SensorExposure&) const = default;
};

struct SensorProcessStep {
    std::string id;
    std::variant<SensorExposure, SensorSealChange> action;
    bool operator==(const SensorProcessStep&) const = default;
};

struct SensorProcessCheck {
    std::string step_id, reference;
    SensorPackage part;
    std::map<SensorSealKind, SensorSeal> seals;
    std::optional<SensorProcess> process;  // Empty for a seal change.
    SensorDecision decision = SensorDecision::Incomplete;
    std::vector<SensorClause> clauses;
    bool operator==(const SensorProcessCheck&) const = default;
};

struct SensorProcessReport {
    std::string board_sha256, variant, revision;
    std::vector<std::string> unfitted;
    std::vector<SensorProcessCheck> checks;  // Traveller order, then reference and exposure order.
    // Each index selects the first check that stops release for this reference.
    std::map<std::string, std::size_t> first_conflict;
    std::vector<SensorProcessStep> allowed_steps;
    bool operator==(const SensorProcessReport&) const = default;
};

// Supply one qualification per fitted reference. A missing entry gives Incomplete.
// Ambiguous references, step IDs and invalid seal transitions throw std::invalid_argument.
SensorProcessReport audit_sensor_process_steps(
    const AssemblyVariantReport& assembly,
    const std::map<std::string, SensorQualification>& qualifications,
    const SensorProcessRules& rules,
    const std::vector<SensorProcessStep>& traveller);

}  // namespace kr
