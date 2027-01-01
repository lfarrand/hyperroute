// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/exact_geometry.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace kr::rdl {

using exact::Point;
using Nm = std::int64_t;
using Id = std::uint32_t;

struct Box {
    Point lo, hi;
};

// The three nominal marks are O, O + (span, 0) and O + (0, span).
// Supply a measured error bound on each axis for the full triangle.
// Include metrology error, residual rotation at the pad and local distortion.
// Die marks use absolute panel coordinates. Include all uncertainty in the die bound.
struct Frame {
    Point origin;
    Nm span = 0;
    std::optional<Nm> residual;
};

struct Die {
    Id id = 0;  // Zero identifies the panel.
    Frame frame;
};

struct Mark {
    Id site = 0;
    unsigned slot = 0;  // 0 = O, 1 = X, 2 = Y.
    Id observed_id = 0;  // Read this ID independently at the site.
    Point measured;
};

// Each net has one rigid square pad and one fixed square land. The movable via
// connects to the fixed anchor along X, then Y. The last straight
// section from the anchor to the land stays fixed. Use half widths.
struct Escape {
    Id net = 0, die = 0;
    Point pad, anchor, land;
    Box window;
    Nm pad_half = 0, via_half = 0, trace_half = 0, land_half = 0;
};

struct Panel {
    std::string units;  // "nm". Use X right and Y up for both sets of marks.
    Nm pitch = 0, clearance = 0;
    Nm max_translation = 0, max_tan_ppm = 0, max_warp = 0, max_residual = 0;
    Frame panel;
    std::vector<Die> dies;
    std::vector<Mark> marks;
    std::vector<Escape> nets;  // Supply the complete copper set for this layer.
};

struct Site {
    Id net;
    Nm nominal, global, adaptive;  // Lower bounds on the capture margin in nm.
    bool recovered;  // The panel fit cannot give full capture at any permitted pose.
};

struct Report {
    static constexpr bool exposure_enabled = false;
    std::string refusal;  // Empty only for a verified diff.
    // Replace the three shapes for each listed net. Each row has the net ID,
    // then the via, X trace and Y trace as flat [x0, y0, x1, y1] grid boxes.
    std::string artwork_diff;
    std::vector<Site> sites;
    std::string json() const;
};

// Compile an offline correction. No machine interface is available.
Report compile(Panel input, unsigned threads = 1);

}  // namespace kr::rdl
