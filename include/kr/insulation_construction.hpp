// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Board construction record, coating qualification rules and inner-layer distance
// reporting for the insulation audit (plan item 250).
//
// Ordinary solder mask and an unqualified coating receive zero distance credit.
// A reduced distance applies only when the record names a qualified coating
// construction with a qualifying document and the user supplied the reduced value.

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace kr {

struct InsulationReport;

// Construction record for a board or a domain pair.
struct InsulationConstruction {
    std::optional<std::string> outer_surface;        // uncoated, solder_mask, coated, potted, moulded
    std::optional<std::string> inner_layer;          // none, laminate, cemented, potted
    std::optional<std::string> coating_type;         // none, ordinary_solder_mask, unqualified_coating,
                                                     // qualified_type1, qualified_type2, qualified_coating
    std::optional<std::string> qualifying_document;  // Document that qualifies the coating construction.

    bool empty() const {
        return !outer_surface && !inner_layer && !coating_type && !qualifying_document;
    }
    bool operator==(const InsulationConstruction&) const = default;
};

struct InsulationConstructionField {
    const char* name;
    std::optional<std::string> value;
};

std::vector<InsulationConstructionField> construction_fields(const InsulationConstruction& construction);

// Return true only for a qualified coating type (never for solder mask or unqualified coating).
bool is_qualified_coating_type(std::string_view coating_type);

// Return true only when outer_surface, inner_layer, coating_type and qualifying_document
// all name a complete qualified coating construction.
bool is_qualified_construction(const InsulationConstruction& construction);

// Measured shortest distance between two domains on one copper layer.
struct InsulationLayerDistance {
    std::string layer;
    double distance_mm = 0.0;
    std::vector<std::string> between;
};

// Result of checking whether a pair can use a user-supplied reduced distance.
struct CoatingCreditDecision {
    bool requested = false;
    bool qualified = false;
    bool applied_clearance = false;
    bool applied_creepage = false;
    bool refused = false;
    std::optional<std::string> qualifying_document;
    std::vector<std::string> refusal_reasons;
};

CoatingCreditDecision evaluate_coating_credit(const InsulationConstruction& construction,
                                              bool requested_clearance,
                                              bool requested_creepage);

// Parse a standalone JSON construction object. Throw std::invalid_argument on any error.
InsulationConstruction parse_insulation_construction_json(std::string_view text);

// Format helpers for JSON and plain-text reports.
std::string format_insulation_construction_json(const InsulationConstruction& construction);
std::string format_insulation_layer_distances_json(const std::vector<InsulationLayerDistance>& distances);
std::string format_insulation_text(const InsulationReport& report);

}  // namespace kr
