// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <complex>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace kr {

struct ExtractedSchematicNetlist;

struct SpiceOptions {
    std::string engine = "native";
    const ExtractedSchematicNetlist* schematic = nullptr;
    std::string pex;
    std::vector<std::string> sheet_hashes;
    std::string ibis;  // Local file bytes. The deck supplies the pin map.
};

// Single-pulse analysis for the PDN audit. The deck step is an upper
// bound. Reject a response that does not converge on finer grids.
struct SpicePulse {
    double minimum, maximum, max_step_s, error_v, guard_s;
    std::optional<double> settling_s;
    std::string reason;
};
SpicePulse simulate_spice_pulse(std::string_view deck, double v_min, double v_max);

struct SpiceProbe {
    std::string node;
    std::vector<std::complex<double>> samples;
    std::map<std::string, double> metrics;
};

struct SpiceResult {
    bool passed = true;
    std::vector<double> axis;
    std::vector<SpiceProbe> probes;
    std::string json;
    std::string html;
    std::string diagnostic;  // Unavailable or failed optional ngspice analysis.
};

// Use one analysis per deck. Invalid input and linear solver failures throw.
// A failed limit or optional analysis returns both reports with passed = false.
SpiceResult simulate_spice(std::string_view deck, const SpiceOptions& options = {});

}  // namespace kr
