// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/geometry.hpp"
#include "kr/stackup_dispersion.hpp"

#include <array>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace kr::reuse {

// Point-to-point links. A pair is declared once, with the positive leg first.
struct Net {
    std::string name, source, sink;
};
struct Link {
    Net primary;
    std::optional<Net> mate;
    double single_ohm = 50, differential_ohm = 90, tolerance_ohm = 2;
    double max_delay_ps = 500, max_skew_ps = 5;
};
struct Block {
    std::vector<Link> links;
    double clearance_um = 100, edge_um = 250, frequency_hz = 1e9;
};

struct Pad {
    std::string pin, ref, number, footprint;
    double diameter_um = 0;
};
struct Route {
    std::string net;
    std::array<Pad, 2> pads;
    std::vector<Vec2> path; // Round lands centred on the first and last vertices.
};
struct Layout {
    std::string name;
    StackupModel stackup;
    std::string region, layer;
    LineGeometry geometry = LineGeometry::Microstrip;
    std::vector<Vec2> outline;
    std::vector<std::vector<Vec2>> cutouts, keepouts;
    std::map<std::string, Route> routes; // logical net -> physical route
    double min_width_um = 75, max_width_um = 750, max_gap_um = 1500;
    // Explicit opt-in to move the entire secondary leg, including both lands.
    // Fixed layouts are checked at their actual pitch. Coupled runs must be parallel.
    bool movable_mates = false;
};

struct Measurement {
    Route adapted;
    double width_um = 0, gap_um = 0, single_delta_ohm = 0, pair_delta_ohm = 0;
    double delay_ps = 0, delay_margin_ps = 0, skew_margin_ps = 0;
};
struct Qualification {
    std::size_t layers = 0;
    std::map<std::string, Measurement> nets;
    std::vector<std::string> failures;
    bool pass() const { return failures.empty(); }
};
using Matrix = std::map<std::string, Qualification>;

// Invalid contracts or ambiguous names throw. Each bad layout gets its own
// failed row. Only consume adapted geometry from passing rows.
Matrix qualify(const Block& block, const std::vector<Layout>& layouts, unsigned workers = 1);
// Tab-separated report with round-trip precision, sorted by layout and logical net.
std::string format_matrix(const Matrix& matrix);

} // namespace kr::reuse
