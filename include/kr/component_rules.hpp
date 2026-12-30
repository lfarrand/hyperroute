// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <compare>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace kr {
struct KiCadPcb;
enum class ComponentAction { PlacementPull, KeepoutZone, RoutingConstraint, AdvisoryCheck };
enum class ComponentTopology { Direct, ShuntCap, Protection, Series, Differential, Fuse };
enum class EnforcementStatus {
    Applied,
    SatisfiedByBoard,
    AdvisoryOnly,
    AbstainedLowConfidence,
    AbstainedMissingStackup,
    AbstainedUnsupportedEnforcer,
    AbstainedDisabled,
    AbstainedProjectFloorStricter
};
enum class ComponentVerdict { Unknown, Pass, Fail };

// Reference prefix, case-insensitive value substring, exact pin function (or
// pad number) and net. A second pin requires distinct nets on the same part.
// Empty value/pin/net criteria are wildcards. Confidence is integer percent.
// Complete exact or asserted roles score 100, value substrings 90 and
// unresolved detections 50. Unresolved bindings never authorize installation.
struct ComponentPredicates {
    std::string refdes, value, pin, net, second_pin;
    ComponentTopology topology = ComponentTopology::Direct;
};
struct ComponentRule {
    std::string rule_id, category, role, citation, metric;
    ComponentPredicates predicates;
    ComponentAction action = ComponentAction::AdvisoryCheck;
    std::int64_t limit_nm = 0;
    bool minimum = false, advisory_only = false, requires_stackup = false;
    int version = 1, precedence = 0, confidence_threshold_suggest = 50, confidence_threshold_apply = 90;
};
using ComponentRulePack = std::vector<ComponentRule>;
ComponentRulePack builtin_component_rules();
// JSON {schema_version:1,rules:[...]} uses the field and enum names above.
// Loaders reject invalid or conflicting documents with std::invalid_argument.
ComponentRulePack load_component_rules(std::string_view json);

using ComponentLimits = std::map<std::string, std::int64_t>; // per rule, same direction as minimum
struct ComponentOverrides {
    std::map<std::string, std::string> asserted;
    std::set<std::pair<std::string, std::string>> denied;
    std::set<std::string> disabled;
    ComponentLimits limits;
    std::map<std::pair<std::string, std::string>, std::string> cap_pin_bind;
};
// schema_version 1. Optional arrays assert/deny [{refdes,role}], disable [rule_id],
// set [{rule_id,limit_nm}], cap_pin_bind [{cap,ic,pin}] (physical pin number).
ComponentOverrides load_component_overrides(std::string_view json, const ComponentRulePack&,
                                            const ComponentLimits& project_limits = {});

struct ComponentObject {
    std::string refdes, pin, net;
    auto operator<=>(const ComponentObject&) const = default;
};
struct ComponentConstraint {
    std::string rule_id, refdes, metric;
    int version = 1;
    ComponentAction requested_action = ComponentAction::AdvisoryCheck;
    std::vector<ComponentObject> bound_objects;
    std::int64_t limit_nm = 0;
    bool minimum = false;
    bool operator==(const ComponentConstraint&) const = default;
};
// The engine must return its *stored* constraint by handle. A successful
// install call alone is insufficient evidence of enforcement.
struct ComponentEnforcer {
    virtual ~ComponentEnforcer() = default;
    virtual std::string install(const ComponentConstraint&) = 0;
    virtual std::optional<ComponentConstraint> lookup(std::string_view handle) const = 0;
};
struct ComponentMeasurement {
    std::optional<std::int64_t> measured_nm;
    ComponentVerdict verdict = ComponentVerdict::Unknown;
};
struct ComponentLedgerRow : ComponentConstraint {
    std::string category, role, citation;
    std::vector<std::string> detection_evidence;
    int confidence = 0;
    bool override_applied = false, suggested = false;
    EnforcementStatus enforcement_status = EnforcementStatus::AbstainedLowConfidence;
    std::string installed_constraint_id;
    ComponentMeasurement independent_measurement;
};
using ComponentLedger = std::vector<ComponentLedgerRow>;
struct ComponentRuleOptions {
    bool report_only = true;
    ComponentLimits project_limits;
    ComponentOverrides overrides;
    ComponentEnforcer* engine = nullptr;
    // Optional independent board analysis for metrics needing a field solver,
    // creepage path, routed loop, etc. Return nullopt for insufficient data.
    std::function<std::optional<std::int64_t>(const KiCadPcb&, const ComponentConstraint&)> measure;
};
ComponentLedger evaluate_component_rules(const KiCadPcb&, const ComponentRulePack&,
                                         const ComponentRuleOptions& = {});
std::string component_intent_json(const ComponentLedger&);
} // namespace kr
