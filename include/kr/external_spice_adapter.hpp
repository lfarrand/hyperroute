// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/spice_sim.hpp"

#include <filesystem>
#include <functional>
#include <stop_token>

namespace kr::detail {

// The circuit compiler supplies generated element cards and numeric node IDs.
// Keep the external process interface separate from the user deck parser.
struct ExternalSpiceDeck {
    std::string elements, mode, source, sweep;
    double start{}, stop{}, step{};
    std::vector<std::size_t> nodes;
    std::vector<std::filesystem::path> roots;
};

struct ExternalSpiceReport {
    std::string version, metadata, convergence;
};

// Single isolated reference run. Preserve every accepted sample and
// leave comparison to the caller, including any threshold windows.
struct ExternalReference {
    SpiceResult wave;
    std::optional<TransientRecord> record;
    std::string version;
};
ExternalReference isolated_reference(std::string_view deck, const SpiceOptions& options);
void check_xyce_syntax(std::string_view input);
ExternalSpiceReport run_xyce(const ExternalSpiceDeck& deck, SpiceResult& result);
// The compiler owns the fresh output directory. Only numeric probe IDs enter the save list.
bool run_compiled_ngspice(const std::filesystem::path& directory, std::string_view cards,
                          bool sparse, const std::vector<std::size_t>& probes,
                          std::stop_token stop = {});
bool run_isolated_ngspice(const std::filesystem::path& directory);
std::string xyce_comparisons(const std::function<std::string(const std::string&)>& compare);
std::string sweep_deltas(const SpiceResult& reference, const SpiceResult& candidate);
std::string transient_deltas(const TransientRecord& reference, const TransientRecord& candidate);

}  // namespace kr::detail
