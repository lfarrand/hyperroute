// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <vector>

#include "insulation_surface.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/router.hpp"

namespace kr::detail {

// Additional copper is indexed by the resolved insulation domain.
using RoutedDomains = std::vector<std::vector<SurfaceCopper>>;
InsulationReport audit_routed_insulation(const KiCadPcb& pcb, const InsulationSpec& spec,
                                          const RoutedDomains& extra);

// Item 249. All distances here are in um.
class SurfaceRouting {
public:
    SurfaceRouting(const Board& board, const KiCadPcb& pcb, const InsulationSpec& spec,
                   const KiCadDesignRules& rules, std::string_view dru, RouterOptions& opt);

    void check_project(std::string_view project) const;
    bool accepts(int net, const NetRoute& candidate, const std::vector<NetRoute>& live);
    void check_output(const Board& board, const RouterOptions& opt, const RouteResult& result,
                      std::string_view session, const KiCadPcb& written);

    long long queries = 0;
    long long rejections = 0;

private:
    BoardSurfaceModel model_;
    KiCadPcb pcb_;
    std::vector<std::size_t> domains_;
    std::vector<std::string> layers_;
    std::vector<ViaPadstack> vias_;
    InsulationSpec spec_;
    double air_, slot_, edge_, min_width_;

    bool check_copper(const std::vector<NetRoute>& live, int net, const NetRoute* candidate);
    bool on_board(const Shape& shape) const;
    bool passes(const InsulationReport& report) const;
};

}  // namespace kr::detail
