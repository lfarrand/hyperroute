// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <optional>
#include <string>
#include <vector>

#include "kr/kicad_pcb.hpp"

namespace kr {

struct PowerField {
    std::string name;
    std::string text;
    std::string unit;
    double watts = 0.0;
};

struct FootprintPower {
    bool dnp = false;
    std::vector<PowerField> fields;  // In file order. All entries must agree.
};

// Read all occurrences before the placement reader builds its field map.
FootprintPower read_footprint_power(const KiCadPcb& pcb, const KiCadFootprint& fp);

struct PowerInputs {
    std::optional<double> case_w;
    std::optional<double> caller_w;
    FootprintPower footprint;
    std::optional<double> rating_w;
    std::optional<double> inferred_max_w;
};

struct OperatingPower {
    std::string ref;
    PowerInputs inputs;
    std::optional<double> watts;
    std::string source;
};

// A missing value permits a fallback. A specified zero stops the search.
OperatingPower resolve_operating_power(std::string ref, PowerInputs inputs);
std::string operating_power_json(const OperatingPower& power);

}  // namespace kr
