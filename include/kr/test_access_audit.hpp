// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstddef>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "kr/part_heights.hpp"

namespace kr {

struct ProbeFace {
    std::string type;
    double tip_radius_um = 0;
    double slope = 0;  // Radial increase per unit of height.
    double shaft_radius_um = 0;
    double grid_um = 0;  // Zero permits any position.
    Vec2 origin_um{};
    std::vector<Box> keepouts_um;
};

struct TestFixtureProfile {
    std::string name;
    std::string source;
    std::string date;
    double min_diameter_um = 0;
    double min_pitch_um = 0;
    // Height in mm -> minimum distance from probe center to body outline in um.
    // Key 0 gives the base rule. Each higher key applies strictly above that height.
    std::map<double, double> body_clearance_um;
    std::string side;  // F.Cu, B.Cu or Both
    std::map<std::string, ProbeFace> probes{};  // One per enabled side for a 3D fixture.
};

TestFixtureProfile default_test_fixture_profile();

struct TestAccessOptions {
    TestFixtureProfile profile = default_test_fixture_profile();
    std::set<std::string> do_not_probe;
    HeightPlan heights;
};

// An empty object selects the default profile. Reject incomplete custom profiles.
TestAccessOptions parse_test_access_options(std::string_view text);

enum class ProbeKind { TestPad, ThroughHolePin, Via };

struct ProbeTarget {
    ProbeKind kind;
    std::string id;  // reference.pad or via UUID (board index if absent)
    Vec2 position_um;  // KiCad board coordinates, Y down
    std::string side;
    double diameter_um;  // smaller of copper land and mask opening, outer diameter for drilled lands
};

struct NetTestAccess {
    bool do_not_probe = false;
    std::vector<ProbeTarget> targets;  // Selected together across the whole fixture.
    std::vector<ProbeTarget> unknown_mask;  // Unverified faces never count.
    std::vector<ProbeTarget> pitch_conflicts;
    std::vector<ProbeTarget> off_grid, in_keepout, shadowed;
};

struct TestAccessReport {
    static constexpr std::string_view metric = "physical access only";
    TestFixtureProfile profile;
    std::map<std::string, NetTestAccess> nets;
    std::vector<std::string> no_access;  // Excludes do_not_probe nets.
    std::vector<std::string> unknown_height;  // Use the largest clearance in the table.
    std::vector<std::string> missing_body_outline;  // No fabrication outline or courtyard to check.

    std::size_t nets_with_access() const;
};

// Deterministic fixture selection, not an optimum. Try the nets with the fewest choices
// first, then add spare targets. Both sides share one minimum pitch. Invalid profiles throw.
TestAccessReport audit_test_access(const KiCadPcb& pcb,
                                   const TestFixtureProfile& profile = default_test_fixture_profile(),
                                   const std::set<std::string>& do_not_probe = {},
                                   const HeightPlan& heights = {});

std::string format_test_access_json(const TestAccessReport& report);

}  // namespace kr
