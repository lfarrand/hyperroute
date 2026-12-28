// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstddef>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "kr/kicad_pcb.hpp"
#include "kr/test_access_audit.hpp"

namespace kr {

struct TestPointOptions {
    bool enabled = false;
    std::size_t budget = 1;  // Maximum number of new pads, one per net.
    std::size_t candidates_per_net = 128;  // Maximum number of positions to examine.
    unsigned threads = 1;  // Only independent geometry checks run in parallel.
    double max_stub_um = 4000;
    double width_um = 200;
    double clearance_um = 200;
    TestFixtureProfile profile = default_test_fixture_profile();
    HeightPlan heights;
    std::set<std::string> high_speed, high_voltage, do_not_probe;
    KiCadDesignRules rules;
    std::string raw_dru_text;
    // Reserve the full width of each planned track. These paths must close all
    // open connections on a temporary board. They never enter the output file.
    std::vector<KiCadSegment> open_paths;
    // Optional additional project check, e.g. KiCad DRC after a refill.
    // Return false to discard the whole trial. Arguments are the last good board and trial.
    std::function<bool(const KiCadPcb&, const KiCadPcb&)> accept_trial;
};

struct TestPointInsertion {
    std::string board_text;
    std::size_t access_before = 0, access_after = 0;  // Nets with a selected target.
    // Each stub runs from its copper anchor to the center of the proposed pad.
    std::map<std::string, std::vector<KiCadSegment>> candidates;
    std::map<std::string, ProbeTarget> added;
    std::map<std::string, std::string> skipped;
};

// Greedy selection by net name, then short stubs first. The input is immutable.
TestPointInsertion insert_test_points(const KiCadPcb& pcb, const TestPointOptions& options = {});

}  // namespace kr
