// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Check for paths around a series protection switch (plan item 203).
//
// The graph uses the copper on the board and the internal part paths in the plan. Net names
// do not join copper, so a short, a net tie or a bridged jumper is a path like any other.
// Each contact or internal path is certain or possible:
//  * A normal connection passes on a certain path. It fails if there is no possible path.
//  * Isolation fails on a certain path that stays closed after the switch paths open.
//    It passes only if there is no possible path and the normal connections passed.
//  * All other results are unassessed.
// The verdict covers connectivity only. It gives no trip time, voltage limit or damage result.

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "kr/geometry.hpp"
#include "kr/kicad_pcb.hpp"

namespace kr {

// Two pad names on one part, such as {"1", "15"}.
using ProtectionPadPair = std::pair<std::string, std::string>;

struct ProtectionPartSpec {
    std::string ref;
    // "series": the pairs are closed if the part is fitted (resistor, ferrite, jumper).
    // "shunt": a clamp to a rail or ground. It is not a series path. Optional pairs give the
    // flow-through pads that the package joins.
    // "isolated": the part has no internal path between its pads.
    std::string kind;
    std::vector<ProtectionPadPair> pairs;
    std::string source;

    bool operator==(const ProtectionPartSpec&) const = default;
};

struct ProtectionSwitchSpec {
    std::string ref;
    std::vector<ProtectionPadPair> pairs;  // Closed in normal operation, open during the fault.
    std::string source;

    bool operator==(const ProtectionSwitchSpec&) const = default;
};

struct ProtectionStateSpec {
    std::string state;                      // For example "plug_a".
    std::vector<std::string> exposed;       // Pin references such as "J1.A6".
    std::vector<std::string> protected_pins;
    std::vector<std::pair<std::string, std::string>> required;  // Connections in normal operation.
    std::vector<ProtectionSwitchSpec> switches;

    bool operator==(const ProtectionStateSpec&) const = default;
};

struct ProtectionCheckSpec {
    std::string name;
    std::string source;  // The document that gives the pin roles.
    std::vector<ProtectionPartSpec> parts;
    std::vector<ProtectionStateSpec> states;

    bool operator==(const ProtectionCheckSpec&) const = default;
};

// Read "REF.PIN", "REF:PIN" or "REF-PIN". Return false if a part of the reference is missing.
bool split_protection_pin(std::string_view text, std::string& ref, std::string& pin);

enum class ProtectionStatus { Pass, Fail, Unassessed };
const char* protection_status_text(ProtectionStatus status);

enum class ProtectionFindingKind { BypassPath, OpenNormalPath, Unassessed };
const char* protection_finding_kind_name(ProtectionFindingKind kind);

struct ProtectionPathStep {
    std::string object;  // "pad", "track", "arc", "via", "zone" or "graphic"
    std::string pin;     // "U1.24" for a pad with a name.
    std::string net;
    std::string layers;
    Vec2 pos_um;
    std::string part;    // The part with the internal path to this step. Empty for a copper contact.
    bool certain = true;
};

struct ProtectionResult {
    ProtectionStatus status = ProtectionStatus::Unassessed;
    std::optional<ProtectionFindingKind> finding;  // Empty for a pass.
    std::string from;
    std::string to;
    std::string reason;
    std::vector<ProtectionPathStep> path;
};

struct ProtectionStateReport {
    std::string state;
    ProtectionStatus status = ProtectionStatus::Unassessed;
    std::vector<std::string> exposed;
    std::vector<std::string> protected_pins;
    std::vector<ProtectionSwitchSpec> switches;
    std::vector<std::string> shunts;  // Declared clamps on the copper of an exposed pin.
    std::vector<std::string> notes;
    std::vector<ProtectionResult> connections;  // Normal operation.
    std::vector<ProtectionResult> isolation;    // All declared switch paths open.
};

struct ProtectionCheckReport {
    std::string name;
    std::string source;
    ProtectionStatus status = ProtectionStatus::Unassessed;
    std::vector<ProtectionPartSpec> parts;
    std::vector<ProtectionStateReport> states;
};

// Read-only. The result does not depend on the order of the board records or the plan entries.
std::vector<ProtectionCheckReport> audit_protection_checks(const KiCadPcb& pcb,
                                                           const std::vector<ProtectionCheckSpec>& specs);

std::size_t count_protection_results(const std::vector<ProtectionCheckReport>& reports, ProtectionStatus status);

// One line, such as "J1.B6 > [USB_B] > JP1.1 > JP1.2 > [USB_DP] > U1.24".
// " ?> " shows a possible link.
std::string format_protection_path(const std::vector<ProtectionPathStep>& path);
std::string format_protection_checks_json(const std::vector<ProtectionCheckReport>& reports);
std::string render_protection_checks_html(const std::vector<ProtectionCheckReport>& reports);

}  // namespace kr
