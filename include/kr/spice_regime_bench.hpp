// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstddef>
#include <filesystem>
#include <string>

namespace kr {

struct SpiceRegimeOptions {
    std::size_t threads = 1;
    std::size_t pdn_nodes = 0;  // Zero selects the CI suite. Full sizes include the ground row.
    bool ngspice = false, xyce = false, ticer = false;
    std::filesystem::path manifest;
};

struct SpiceRegimeReport {
    std::string json;         // Functional results only, independent of worker count.
    std::string diagnostics;  // Local measurements, never used to select a solver.
};

// Run the complete suite or throw on the first failed or missing check.
SpiceRegimeReport spice_regime_bench(const SpiceRegimeOptions& options = {});

}  // namespace kr
