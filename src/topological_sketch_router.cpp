// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/topological_sketch_router.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <tuple>

namespace kr {
namespace {
bool valid(Vec2 p) {
    return valid_length_um(std::abs(p.x)) && valid_length_um(std::abs(p.y));
}

// Build the terminal permutation bottom-up. Siblings occupy contiguous
// blocks in geometric branch order. Within each block, never exchange two
// neighbours between trunks. For two fronts each reversed pair must cross
// at least once; preserving the entire destination order attains that bound.
std::string unpack(const Board& b, const RouteResult& current, const SketchPlan& plan, TrunkPreview& out) {
    const auto& rules = plan.rules;
    auto layer = [&](int l) { return l >= 0 && l < static_cast<int>(b.layers.size()) && !b.layers[l].power; };
    constexpr auto limit = std::numeric_limits<std::int32_t>::max();
    if (plan.trunks.empty() || plan.pins.empty() || !rules.threads || rules.width_nm <= 0 ||
        rules.width_nm > limit || rules.spacing_nm <= 0 || rules.spacing_nm > limit || rules.edge_nm < 0 ||
        rules.edge_nm > limit || (rules.bridge_layer != -1 && !layer(rules.bridge_layer)))
        return "invalid bundle or rules";

    using Block = std::tuple<double, double, int, std::vector<int>>;
    std::vector<std::vector<Block>> blocks(plan.trunks.size());
    auto project = [&](std::size_t i, Vec2 p) {
        const auto& g = plan.trunks[i].guide;
        return cross(g.back() - g[g.size() - 2], p - g.back());
    };
    for (std::size_t i = 0; i < plan.trunks.size(); ++i) {
        const auto& t = plan.trunks[i];
        if ((i == 0 ? t.parent != -1 : t.parent < 0 || static_cast<std::size_t>(t.parent) >= i) ||
            !layer(t.layer) || t.guide.size() < 2 ||
            (t.widths_nm.size() != 1 && t.widths_nm.size() != t.guide.size() - 1))
            return "invalid trunk, layer or cut count";
        for (std::size_t j = 0; j < t.guide.size(); ++j) {
            if (!valid(t.guide[j]) || (j && norm(t.guide[j] - t.guide[j - 1]) < 0.001)) return "invalid guide";
        }
    }
    std::map<int, Vec2> sources;
    for (const auto& [p, d] : plan.pins) {
        if (d >= blocks.size() || p.net < 0 || static_cast<std::size_t>(p.net) >= b.nets.size() ||
            !sources.emplace(p.net, p.source).second || !valid(p.source) || !valid(p.sink) ||
            !layer(p.source_layer) || !layer(p.sink_layer) || b.nets[p.net].min_width > rules.width_nm / 1000.0 ||
            b.nets[p.net].clearance > rules.spacing_nm / 1000.0 || current.nets[p.net].connections)
            return "invalid or already routed pin, or incompatible net rules";
        // Equal target projections impose no order. Keep the source
        // order for a single trunk. The net index breaks the last tie.
        const auto& guide = plan.trunks.front().guide;
        const double source = plan.trunks.size() == 1 ? cross(guide[1] - guide[0], p.source - guide[0]) : 0;
        blocks[d].emplace_back(project(d, p.sink), source, p.net, std::vector<int>{p.net});
    }
    out.lane_order.resize(blocks.size());
    for (std::size_t i = blocks.size(); i-- > 0;) {
        if (blocks[i].empty()) return "unused trunk";
        std::sort(blocks[i].begin(), blocks[i].end());
        auto& order = out.lane_order[i];
        for (const auto& block : blocks[i]) {
            const auto& nets = std::get<3>(block);
            order.insert(order.end(), nets.begin(), nets.end());
        }
        const auto& t = plan.trunks[i];
        if (i) blocks[t.parent].emplace_back(project(t.parent, t.guide.front()), 0, order.front(), order);
    }
    const auto& root = plan.trunks.front().guide;
    const auto& order = out.lane_order.front();
    for (std::size_t i = 0; i < order.size(); ++i)
        for (std::size_t j = 0; j < i; ++j)
            out.inversions += cross(root[1] - root[0], sources.at(order[i]) - sources.at(order[j])) < 0;

    bool shortfall = false;
    for (std::size_t i = 0; i < plan.trunks.size(); ++i) {
        const auto& t = plan.trunks[i];
        const auto n = out.lane_order[i].size();
        const auto need = static_cast<std::int64_t>(n) * (rules.width_nm + rules.spacing_nm);
        for (std::size_t j = 0; j + 1 < t.guide.size(); ++j) {
            const auto width = t.widths_nm[t.widths_nm.size() == 1 ? 0 : j];
            if (width < 0 || width > limit) return "invalid cut width";
            const auto deficit = std::max<std::int64_t>(0, need - width);
            out.cuts.push_back({i, j, n, width, need, deficit});
            shortfall |= deficit > 0;
        }
    }
    return shortfall ? "insufficient planar cut capacity" : "";
}
}  // namespace

TrunkPreview ScribbleTrunkRouter::preview(const SketchPlan& plan) {
    cancel();
    TrunkPreview out;
    out.error = unpack(board_, current_, plan, out);
    if (out.error.empty()) detail::route_sketch(board_, current_, plan, out);
    if (out.legal()) draft_ = out.routes;
    return out;
}
}  // namespace kr
