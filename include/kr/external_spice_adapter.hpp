// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/spice_sim.hpp"

#include <filesystem>
#include <functional>

namespace kr::detail {

// The circuit compiler supplies generated element cards and numeric node IDs.
// Keep the external process interface separate from the user deck parser.
struct ExternalSpiceDeck {
    std::string elements, mode, source, sweep;
    double start{}, stop{}, step{};
    std::vector<std::size_t> nodes;
};

struct ExternalSpiceReport {
    std::string version, metadata, convergence;
};

void check_xyce_syntax(std::string_view input);
ExternalSpiceReport run_xyce(const ExternalSpiceDeck& deck, SpiceResult& result);
bool run_isolated_ngspice(const std::filesystem::path& directory);
std::string xyce_comparisons(const std::function<std::string(const std::string&)>& compare);
std::string sweep_deltas(const SpiceResult& reference, const SpiceResult& candidate);
std::string transient_deltas(const TransientRecord& reference, const TransientRecord& candidate);

}  // namespace kr::detail
