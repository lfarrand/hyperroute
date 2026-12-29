// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/schematic_editor.hpp"

#include <functional>

namespace kr {

// Use exact extracted net names, including the leading slash for local labels.
// Pin limits and part selections come from the host, never from a model.
using CopilotPin = std::pair<std::string, std::string>;  // reference, pin number
enum class I2cSpeed { standard, fast, fast_plus };
struct PullUpIntent {
    std::string rail;
    double voltage_v = 3.3, capacitance_pf = 100;
    I2cSpeed speed = I2cSpeed::fast;
    double sink_ma = 3, low_v = 0.4;
};

struct FeedbackIntent {
    std::string output;
    double reference_v;
    enum class Series { e24, e96 } series = Series::e96;
};

struct PinIntent {
    double driver_v = 0, max_input_v = 0;  // Zero means unknown. Use the actual tolerant limit.
    bool external = false, open_drain = false, gate = false, led = false;
    std::string tvs_value = {};  // Approved unidirectional clamp, cathode on the line.
};

struct CopilotContact {
    double x_mm, y_mm;
};

struct SchematicIntent {
    std::string root;
    // Project the given root sheet bytes, including hidden pins. The host must
    // resolve the trial text as well as the live text, without using cached geometry.
    using Contacts = std::map<CopilotPin, CopilotContact>;
    std::function<Contacts(std::string_view)> contacts;
    std::string ground = "GND";
    std::map<std::string, PullUpIntent> buses;
    std::map<CopilotPin, FeedbackIntent> feedback;
    std::map<CopilotPin, PinIntent> pins;
    double decoupling_radius_mm = 10;
};

struct CopilotCitation {
    std::string ref, pin, net;
    bool operator==(const CopilotCitation&) const = default;
};

// A worker selects evidence. Only the host renders electrical claims.
using SchematicQuery = std::function<std::vector<CopilotCitation>(
    std::string_view, const std::vector<CopilotCitation>&)>;

struct SchematicPatchProposal {
    struct Operation {
        enum class Kind { add_symbol, add_wire, update_value, add_net_label };
        Kind kind;
        std::string ref, value;
        double x_mm = 0, y_mm = 0, end_x_mm = 0, end_y_mm = 0;
        bool operator==(const Operation&) const = default;
    };
    std::uint64_t revision;
    std::string sheet_sha256, rationale;
    std::vector<Operation> operations;
    // Sorted audit identities on the original and re-extracted trial sheet.
    std::vector<std::string> before, after;
    bool operator==(const SchematicPatchProposal&) const = default;
};

struct CopilotFinding {
    std::string code;
    CopilotCitation where;
    std::string reason;
    std::optional<SchematicPatchProposal> patch;
};

struct SchematicAdvice {
    std::vector<CopilotFinding> findings;
    std::vector<CopilotCitation> citations;
    std::string answer;
    std::string to_json() const;
};

SchematicAdvice audit_schematic(const SchematicEditor& editor, const SchematicIntent& intent,
                                std::string_view question = {}, const SchematicQuery& query = {});
// Regenerate the proof against the live sheet. Commit exactly one gesture on success.
bool apply_schematic_patch(SchematicEditor& editor, const SchematicIntent& intent,
                           const SchematicPatchProposal& patch);

}  // namespace kr
