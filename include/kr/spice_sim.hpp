// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <complex>
#include <map>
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
};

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
};

// Use one analysis per deck. An invalid model or a solver failure throws
// std::runtime_error. A limit failure returns both reports with passed = false.
SpiceResult simulate_spice(std::string_view deck, const SpiceOptions& options = {});

}  // namespace kr
