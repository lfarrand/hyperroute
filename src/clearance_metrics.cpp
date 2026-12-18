// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "obstacles.hpp"

#include <limits>
#include <set>

#include "existing.hpp"

namespace kr::detail {

ClearanceMetrics clearance_metrics(const Board& board, const RouteResult& result, const RouterOptions& opt) {
    const auto count = std::min(board.nets.size(), result.nets.size());
    if (!count) return {};

    // Reuse the static copper geometry for pads, pours, retained tracks and via spans.
    Board written = board_as_written(board, result);
    if (opt.obstacle_zones) {
        const auto first_zone = written.keepouts.size();
        build_obstacle_zone_keepouts(board, board.planes.size(), written.keepouts);
        // A zone that permits vias still acts as fixed copper for tracks.
        for (auto i = first_zone; i < written.keepouts.size(); ++i)
            if (written.keepouts[i].allowed_net >= 0) written.keepouts[i].kind = Keepout::Kind::All;
    }
    for (std::size_t n = 0; n < count; ++n)
        for (const auto& via : result.nets[n].vias)
            written.fixed_vias.push_back({static_cast<int>(n), via.padstack, via.pos});
    RouterOptions rules = opt;
    rules.clearance_margin_um = 0;
    auto copper = build_static_items(written, rules);
    std::erase_if(copper, [](const StaticItem& item) {
        return item.pad_hole || item.drill > 0 ||
               (item.kind != StaticItem::Kind::Pad && item.kind != StaticItem::Kind::FixedCopper);
    });

    // Only the new track segments contribute to the denominator.
    const auto first_segment = copper.size();
    for (std::size_t n = 0; n < count; ++n) {
        for (const auto& wire : result.nets[n].wires) {
            if (wire.layer < 0 || static_cast<std::size_t>(wire.layer) >= board.layers.size()) continue;
            for (std::size_t k = 1; k < wire.pts.size(); ++k) {
                const Vec2 a = wire.pts[k - 1], b = wire.pts[k];
                if (norm(b - a) <= 1e-9) continue;
                auto& item = copper.emplace_back();
                item.kind = StaticItem::Kind::FixedCopper;
                item.net = static_cast<int>(n);
                item.layer = wire.layer;
                item.clearance = net_clearance(board, item.net, rules);
                item.shape = Shape::capsule(a, b, wire.width / 2);
            }
        }
    }
    if (first_segment == copper.size()) return {};

    const auto policy = PolicyContext::build(board, rules);
    double bound = policy.global_max_hard_ka;
    if (policy.dru_active) bound = std::max(bound, policy.dru->pair_clearance_bound_um());
    std::vector<std::set<int>> owners(board.layers.size());
    std::vector<Box> boxes;
    boxes.reserve(copper.size());
    Box area;
    for (const auto& item : copper) {
        bound = std::max(bound, item.clearance);
        boxes.push_back(item.shape.bbox());
        area.add(boxes.back());
        if (item.layer < 0) {
            for (auto& layer : owners) layer.insert(item.net);
        } else if (static_cast<std::size_t>(item.layer) < owners.size()) {
            owners[item.layer].insert(item.net);
        }
    }
    if (bound <= 0) return {};
    SpatialIndex index;
    index.build(boxes, 2000);

    constexpr double tight_limit = 1.1 + 1e-12;  // Allow for roundoff at 110 percent.
    double minimum = std::numeric_limits<double>::infinity();
    std::size_t applicable = 0, tight = 0;
    for (std::size_t i = first_segment; i < copper.size(); ++i) {
        const auto& segment = copper[i];
        if (owners[segment.layer].size() < 2) continue;
        // The first pair sets an upper bound for the minimum. A more distant
        // pair cannot reduce that minimum or make this segment tight.
        // A zero rule needs a full search for a positive rule on the other net.
        bool applies = segment.clearance > 0;
        bool is_tight = false;
        const Box query = applies && std::isfinite(minimum)
                              ? boxes[i].inflated(bound * std::max(tight_limit, minimum) + kZeroGap)
                              : area;
        index.query(query, [&](int j) {
            const auto& other = copper[j];
            if (other.net == segment.net || (other.layer >= 0 && other.layer != segment.layer)) return;
            const double base = std::max(segment.clearance, other.clearance);
            const double rule = std::max(base, policy.effective_pair_clearance_span(
                segment.net, other.net, segment.layer, segment.layer, segment.shape, other.shape, base, 0));
            if (rule <= 0) return;
            applies = true;
            const double ratio = dist_shape_shape(segment.shape, other.shape) / rule;
            minimum = std::min(minimum, ratio);
            if (ratio <= tight_limit) is_tight = true;
        });
        if (applies) ++applicable;
        if (is_tight) ++tight;
    }
    if (!applicable || !std::isfinite(minimum)) return {};
    return {minimum, static_cast<double>(tight) / static_cast<double>(applicable)};
}

}  // namespace kr::detail
