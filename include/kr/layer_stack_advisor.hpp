// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/kicad_pcb.hpp"

#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace kr {

struct AirwireDensity {
    std::uint64_t crossings = 0, connections = 0;
    double airwire_crossings_per_connection = 0;
};

// Placement pressure before routing. Count each proper inter-net crossing
// of the Euclidean pad-centre spanning trees once. No sampling or shared ends.
AirwireDensity airwire_density(const KiCadPcb &pcb);

struct LayerTrial {
    int copper_layers = 0;
    std::optional<int> cost, cost_delta; // Cents above the lowest approved quote.
    std::string stack_sha256, rules_sha256;
    long long expansions = 0;
    std::string reason;
    int connections = 0, routed = 0, vias = 0;
    int opens = -1, drc_violations = -1, internal_violations = -1; // unknown until KiCad has verified this trial
    std::string kicad_version;
};

struct LayerAdvice {
    AirwireDensity density;
    std::string input_sha256, project_sha256;
    std::vector<LayerTrial> trials;
    std::string verdict = "no_verified_trial";
    std::optional<std::size_t> selected;
    std::string routed_bytes;
};

struct LayerWork {
    int iterations = 20;
    int threads = 1;
    std::string kicad_cli = "kicad-cli";
};

// Sort by price and then by count. Without prices use the count. The same pass budget applies to each.
// Read only the input and its companions. Never write back a trial.
LayerAdvice advise_layer_stack(const std::string &path, const std::vector<ApprovedStack> &approved,
                               const LayerConstraints &constraints = {}, const LayerWork &work = {});

struct LayerCommandResult {
    std::string input, output, bytes;
    bool complete = false;
};

// Only an explicit edit can have an output path.
LayerCommandResult run_layer_command(const std::vector<std::string> &args);

// Standalone command adapter. Build with KR_LAYER_STACK_ADVISOR_MAIN for a main.
// BOARD --copper-layers N N.stackup    -> board bytes on stdout
// BOARD --try-layers N,M,... N.stackup M.stackup ...    -> trial report on stdout
std::string layer_stack_command(const std::vector<std::string> &args);

} // namespace kr
