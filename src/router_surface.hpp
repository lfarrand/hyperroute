// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <array>

#include "insulation_surface.hpp"
#include "kr/router.hpp"

namespace kr::detail {

// Item 249. Two potentials, one front-face net each. All distances here are in um.
class SurfaceRouting {
public:
    SurfaceRouting(const Board& board, const KiCadPcb& pcb, const InsulationSpec& spec,
                   const KiCadDesignRules& rules, std::string_view dru, RouterOptions& opt);

    void check_project(std::string_view project) const;
    bool accepts(int net, const NetRoute& candidate, const NetRoute& other);
    void check_output(const Board& board, const RouterOptions& opt, const RouteResult& result,
                      std::string_view session, const KiCadPcb& written);

    long long queries = 0;
    long long rejections = 0;

private:
    BoardSurfaceModel model_;
    std::array<std::vector<SurfaceCopper>, 2> pads_;
    InsulationSpec spec_;
    double air_, surface_, slot_, edge_, min_width_;

    bool on_board(const Shape& shape) const;
    void check_board(const KiCadPcb& pcb) const;
};

}  // namespace kr::detail
