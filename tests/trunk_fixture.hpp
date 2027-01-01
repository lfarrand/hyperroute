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

// The two ball columns can align or have a stagger of 1 mm. The contacts on the
// connectors have a pitch of 0.9 mm. The two middle nets cross.
struct SketchFixture {
    std::string text;
    std::vector<kr::RouteAnchor> starts;
    std::vector<kr::CanvasTrunk> trunks;

    explicit SketchFixture(int count, bool aligned = false) {
        const int half = count / 2;
        const double offset = half * 205.0015;
        trunks = {{-1, "F.Cu", {{35000, 30000}, {70000, 30000}}, 22000000},
                  {0, "F.Cu", {{76000, 30000 - offset}, {98000, 30000 - offset}}, 12000000},
                  {0, "F.Cu", {{76000, 30000 + offset}, {98000, 30000 + offset}}, 12000000}};
        std::ostringstream out;
        out << R"((kicad_pcb (version 20260206) (generator "pcbnew")
          (general (thickness 1.6))
          (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
          (gr_rect (start 0 0) (end 135 60) (stroke (width 0.05) (type default)) (fill no) (layer "Edge.Cuts"))
          (gr_circle (center 53 30) (end 53.8 30) (stroke (width 0.05) (type default)) (fill no) (layer "Edge.Cuts"))
          (zone (net 0) (layer "F.Cu") (hatch edge 0.5)
            (keepout (tracks not_allowed) (vias not_allowed) (pads allowed) (copperpour allowed) (footprints allowed))
            (polygon (pts (xy 53 29.2) (xy 54 29.2) (xy 54 30.8) (xy 53 30.8))))
)";
        for (int side : {-1, 1}) {
            const int id = 90 + side;
            const double fence = 30 + side * (half * 0.41 + 3.5);
            out << "(net " << id << " \"FENCE" << id << "\")\n";
            for (auto layer : {"F.Cu", "B.Cu"})
                out << "(segment (start 51 " << fence << ") (end 55 " << fence
                    << ") (width 0.2) (layer \"" << layer << "\") (net " << id << "))\n";
            for (int j = -2; j <= 2; ++j)
                out << "(via (at " << 53 + j << " " << fence
                    << ") (size 0.6) (drill 0.3) (layers \"F.Cu\" \"B.Cu\") (net " << id << "))\n";
        }
        for (int i = 0; i < count; ++i) {
            const int row = i == half - 1 ? half : i == half ? half - 1 : i;
            const auto name = "D" + std::to_string(i + 1);
            out << "(net " << i + 1 << " \"" << name << "\")\n";
            const double y = aligned ? (2 * (row / 2) - half + 1.) : (row - half + 0.5);
            starts.push_back({name, {3000. + 1000 * (row % 2), 30000. + y * 1000}});
        }
        for (int bank = 0; bank < 3; ++bank) {
            out << "(footprint \"Bank\" (layer \"F.Cu\") (at 0 0) (property \"Reference\" \"J" << bank
                << "\" (at 0 0) (layer \"F.SilkS\") (hide yes))\n";
            for (int i = 0; i < count; ++i) {
                if (bank && bank != 1 + i / half) continue;
                const double y = 30 + (bank == 1 ? -1 : 1) * (half * 0.5 + 3) + (i % half - (half - 1) * 0.5) * 0.9;
                out << "(pad \"" << i + 1 << "\" smd circle (at " << (bank ? 130 : starts[i].point.x / 1000)
                    << " " << (bank ? y : starts[i].point.y / 1000)
                    << ") (size 0.4 0.4) (layers \"F.Cu\") (net " << i + 1 << " \"" << starts[i].net << "\"))\n";
            }
            out << ")\n";
        }
        text = out.str() + ")";
    }
};
}  // namespace krtest
