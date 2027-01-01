// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace kr::hrproof {

using Nm = std::int64_t;

struct Rect {
    Nm x0, y0, x1, y1;
};

struct Copper {
    std::size_t net;
    Rect area;
    Nm z; // Use 0 or the board thickness.
};

struct Component {
    std::string reference;
    std::size_t a, b;
    bool closed; // True for a conductive link in the normal state.
};

struct Barrier {
    std::size_t a, b;
    Nm clearance, creepage;
};

struct Tolerances {
    Nm etch, registration, mask, milling; // Maximum error on each edge in X and Y.
};

struct Layout {
    Nm width, height, thickness, min_slot_width;
    Tolerances tolerance;
    std::vector<std::string> nets;
    std::vector<Rect> slots; // Rectangular through slots without plating.
    std::vector<Copper> copper;
    std::vector<Component> components;
    std::vector<Barrier> barriers;
};

// Supply all conductors, fault links and safety limits. Use integer nanometers.
// The result is the complete file. Write the bytes in binary mode.
// A bad input or a failed barrier causes std::invalid_argument.
std::string compile(const Layout& layout, unsigned threads = 1);

} // namespace kr::hrproof
