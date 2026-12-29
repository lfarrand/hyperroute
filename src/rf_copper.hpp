// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "kr/rf_copper.hpp"
#include "copper_graph.hpp"

#include <stdexcept>

namespace kr::rf {

inline void require(bool ok, const std::string& why) {
    if (!ok) throw std::invalid_argument("RF copper: " + why);
}

inline Vec2 snap(Vec2 p) {
    require(std::abs(p.x) < 2147483 && std::abs(p.y) < 2147483, "Invalid coordinate.");
    return {std::round(p.x * 1000) / 1000, std::round(p.y * 1000) / 1000};
}

inline Vec2 normal(Vec2 d) { return {-d.y, d.x}; }

KiCadPcb refill(const ZoneRefillInput& input, std::string board, const ZoneRefillRunner& runner);

class Copper {
public:
    explicit Copper(const KiCadPcb& pcb);
    detail::CopperLayerMask mask(const std::string& layer) const;
    bool clear(const Shape& shape, detail::CopperLayerMask layers, const std::string& net,
               double gap, double edge, double drill = 0, double hole_gap = 0) const;
    bool grounded(const KiCadVia& via) const;

private:
    const KiCadPcb& board;
    detail::CopperGraph graph;
    std::vector<std::vector<Vec2>> contours;
    std::vector<bool> anchored;
};

}  // namespace kr::rf
