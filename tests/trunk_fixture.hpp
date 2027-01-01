// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once

#include "kr/gui_interactive_router.hpp"

#include <sstream>

namespace krtest {
struct TrunkFixture {
    std::string text;
    std::vector<kr::RouteAnchor> starts;
    std::vector<kr::Vec2> stroke{{3000, 20000}, {17000, 20005}, {32500, 19990}, {63000, 20000}};

    explicit TrunkFixture(int count) {
        std::ostringstream out;
        out << R"((kicad_pcb (version 20260206) (generator "pcbnew")
          (general (thickness 1.6))
          (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
          (net 90 "LOCKED")
)";
        for (int i = 1; i <= count; ++i) {
            const auto name = "D" + std::to_string(i);
            out << "(net " << i << " \"" << name << "\")\n";
            starts.push_back({name, {3000, 20000 + 1000 * (i - (count + 1) * 0.5)}});
        }
        auto pad = [&](int id, std::string name, double x, double y) {
            out << "(pad \"" << id << "\" smd circle (at " << x << " " << y
                << ") (size 0.4 0.4) (layers \"F.Cu\") (net " << id << " \"" << name << "\"))\n";
        };
        // The notch pushes the bus towards a fixed track. The round
        // cutout reduces the space between the track and the edge.
        const double edge = count == 8 ? 18.6 : 17.0;
        const double fixed = 41.5 - edge;
        for (int j : {1, 2}) {
            out << "(footprint \"Header\" (layer \"F.Cu\") (at 0 0) (property \"Reference\" \"J" << j
                << "\" (at 0 0) (layer \"F.SilkS\") (hide yes))\n";
            for (int i = 1; i <= count; ++i)
                pad(i, starts[i - 1].net, j == 1 ? 3 : 63, 20 + (i - (count + 1) * 0.5) * (j == 1 ? 1 : 0.9));
            pad(90, "LOCKED", j == 1 ? 36 : 43, fixed);
            out << ")\n";
        }
        out << "(gr_poly (pts (xy 0 0) (xy 17 0) (xy 21 " << edge << ") (xy 28 " << edge
            << R"() (xy 32 0) (xy 68 0) (xy 68 40) (xy 0 40))
                (stroke (width 0.05) (type default)) (fill no) (layer "Edge.Cuts"))
          (gr_circle (center 39 )" << edge - 1.95 << ") (end 41 " << edge - 1.95
            << R"() (stroke (width 0.05) (type default)) (fill no) (layer "Edge.Cuts"))
          (segment (locked yes) (start 36 )" << fixed << ") (end 43 " << fixed
            << R"() (width 0.2) (layer "F.Cu") (net 90))))";
        text = out.str();
    }
};
}  // namespace krtest
