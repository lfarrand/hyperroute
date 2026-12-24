// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/kicad_pcb.hpp"

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace kr {

// The saved zone fills that move away from new copper when KiCad fills the zones again (plan item 386).
// Such a fill is no obstacle for a tuned track, but a new shape must not cut it into two parts.
// The fill of a locked zone and each fill of zone_fill_is_fixed() stay obstacles, and are not in here.
class MovableFills {
public:
    explicit MovableFills(const KiCadPcb& pcb);

    static bool moves(const KiCadPcb& pcb, const KiCadZone& zone);

    // Copper that the saved fills do not know, for example the shape of an earlier net.
    void add_copper(std::string_view layer, Vec2 a, Vec2 b, double half_w, std::string_view net, double clearance_um);

    // The nets of the foreign fills that the path enters, sorted. These zones need a new fill.
    std::vector<std::string> entered(std::string_view layer, const std::vector<Vec2>& path, double half_w,
                                     std::string_view net, double clearance_um) const;

    // The note of a report for such a net.
    static std::string refill_note(std::string_view net);

    // The net of the first foreign fill that the path cuts into two parts, or an empty text. A pocket of
    // the fill between the fingers of the path is no part, unless a pad or a via of the fill is in it.
    std::string cut_by(std::string_view layer, const std::vector<Vec2>& path, double half_w, std::string_view net,
                       double clearance_um) const;

private:
    struct Fill {
        std::string layer, net;
        std::vector<Vec2> pts;
        Box bbox;
        double clearance = 0.0, min_width = 0.0;
        std::vector<Shape> joined;  // pads and vias of the fill's own net on its layer
    };
    struct Copper {
        std::string layer, net;
        Vec2 a, b;
        double half_w = 0.0, clearance = 0.0;
    };
    // Square cells over a box. A cell is 1 if the fill can be there with its minimum width, and 2 if it is
    // also in a pad or via of the fill.
    struct Grid {
        Box box;
        double step = 0.0;
        int nx = 0, ny = 0;
        std::vector<std::uint8_t> cells;
        Vec2 centre(int x, int y) const { return {box.x0 + (x + 0.5) * step, box.y0 + (y + 0.5) * step}; }
        int at(Vec2 p) const;
    };

    Grid make_grid(const Fill& fill, const Box& box, double min_step) const;
    static void block(Grid& grid, Vec2 a, Vec2 b, double radius);
    bool cuts(std::size_t index, const std::vector<Vec2>& path, double half_w, double clearance_um) const;

    // A copy of this object shares the fills and the grids. add_copper() makes its own grid first.
    std::shared_ptr<const std::vector<Fill>> fills_;
    std::vector<Copper> copper_;
    mutable std::map<std::size_t, std::shared_ptr<const Grid>> whole_;  // grids of full fills, made at first use
};

}  // namespace kr
