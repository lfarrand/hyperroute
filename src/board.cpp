// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/board.hpp"

namespace kr {

bool Pad::on_layer(int layer) const {
    for (const auto& c : copper)
        if (c.layer == -1 || c.layer == layer) return true;
    return false;
}

int Board::layer_index(const std::string& n) const {
    for (std::size_t i = 0; i < layers.size(); ++i)
        if (layers[i].name == n) return static_cast<int>(i);
    return -1;
}

int Board::net_index(const std::string& n) const {
    for (std::size_t i = 0; i < nets.size(); ++i)
        if (nets[i].name == n) return static_cast<int>(i);
    return -1;
}

Box Board::outline_bbox() const {
    Box b;
    for (const auto& poly : boundaries)
        for (auto p : poly) b.add(p);
    return b;
}

bool Board::inside_outline(Vec2 p) const {
    bool inside = false;
    for (const auto& poly : boundaries)
        if (poly.size() >= 3 && point_in_polygon(p, poly)) inside = !inside;
    return inside;
}

double Board::dist_to_outline(Vec2 p) const {
    double best = 1e300;
    for (const auto& poly : boundaries)
        if (!poly.empty()) best = std::min(best, dist_point_polyline_closed(p, poly));
    return best;
}

double Board::units_per_um() const {
    double um = unit_to_um(resolution_unit);
    return um > 0 ? resolution_value / um : resolution_value;
}

double unit_to_um(const std::string& unit) {
    if (unit == "um") return 1.0;
    if (unit == "mm") return 1000.0;
    if (unit == "cm") return 10000.0;
    if (unit == "mil") return 25.4;
    if (unit == "inch") return 25400.0;
    return 0.0;
}

}  // namespace kr
