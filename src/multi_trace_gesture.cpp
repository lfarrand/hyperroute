// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/multi_trace_gesture.hpp"

#include <algorithm>
#include <cmath>
#include <set>
#include <tuple>
#include <utility>

namespace kr {
namespace {

bool valid_point(Vec2 p) {
    return valid_length_um(std::abs(p.x)) && valid_length_um(std::abs(p.y));
}

Vec2 left(Vec2 direction) { return {-direction.y, direction.x}; }

struct Lane {
    TraceEnds ends;
    double offset, finish_offset;
};

std::string directions(const Board& board, Vec2 start, std::span<const GestureLeg> legs,
                       std::vector<Vec2>& dirs) {
    for (const auto& leg : legs) {
        if (!valid_point(leg.end) || leg.layer < 0 || leg.layer >= static_cast<int>(board.layers.size()) ||
            board.layers[leg.layer].power)
            return "Invalid point or signal layer.";
        const Vec2 delta = leg.end - start;
        if (norm(delta) <= kZeroGap ||
            (delta.x != 0 && delta.y != 0 && std::abs(std::abs(delta.x) - std::abs(delta.y)) > kZeroGap))
            return "Use a nonzero horizontal, vertical or diagonal leg.";
        const Vec2 dir = delta * (1 / norm(delta));
        if (!dirs.empty()) {
            const auto& prev = legs[dirs.size() - 1];
            if (dot(dirs.back(), dir) < -kZeroGap)
                return "The bend exceeds 90 degrees.";
            if (prev.layer != leg.layer &&
                (norm(dirs.back() - dir) > kZeroGap || !valid_length_um(prev.stagger_um) ||
                 prev.stagger_um <= kZeroGap))
                return "A layer change needs a straight run and a positive stagger.";
        }
        dirs.push_back(dir);
        start = leg.end;
    }
    return {};
}

std::string order_lanes(const Board& board, std::span<const TraceEnds> ends, Vec2 origin, Vec2 finish,
                        const std::vector<Vec2>& dirs, std::vector<Lane>& lanes) {
    std::set<int> selected;
    for (const auto& pair : ends) {
        if (pair.net < 0 || pair.net >= static_cast<int>(board.nets.size()) ||
            !selected.insert(pair.net).second || !valid_point(pair.start) || !valid_point(pair.finish))
            return "Select two valid ends for each distinct net.";
        lanes.push_back({pair, cross(dirs.front(), pair.start - origin),
                         cross(dirs.back(), pair.finish - finish)});
    }
    std::sort(lanes.begin(), lanes.end(), [](const Lane& a, const Lane& b) {
        return std::tie(a.offset, a.ends.net) < std::tie(b.offset, b.ends.net);
    });
    for (std::size_t i = 1; i < lanes.size(); ++i) {
        const auto& a = lanes[i - 1];
        const auto& b = lanes[i];
        const auto& first = board.nets[a.ends.net].name;
        const auto& second = board.nets[b.ends.net].name;
        if (b.offset - a.offset <= kZeroGap || std::abs(b.finish_offset - a.finish_offset) <= kZeroGap)
            return "Coincident lanes for " + first + " and " + second + ".";
        if (a.finish_offset > b.finish_offset)
            return "Crossover required: " + first + " precedes " + second + " at the start but follows it at the finish.";
    }
    return {};
}

std::string add_via(const Board& board, int net, Vec2 point, int from, int to, double drill,
                    double ring, TraceGroup& group) {
    const auto& n = board.nets[net];
    if (n.via < 0 || n.via >= static_cast<int>(board.vias.size()))
        return n.name + ": no via padstack.";
    const auto& via = board.vias[n.via];
    const auto span = resolve_via_span(board, via);
    const auto copper = effective_via_span(board, via);
    if (!span.valid(static_cast<int>(board.layers.size())) || !copper.contains(from) || !copper.contains(to))
        return n.name + ": via span does not connect both layers.";
    if (!valid_length_um(via.drill) || via.drill <= 0 || via.drill < drill)
        return n.name + ": invalid or undersized drill.";
    if (!valid_length_um(via.diameter) || via.diameter <= via.drill || (via.diameter - via.drill) / 2 < ring)
        return n.name + ": insufficient annular ring.";
    group.vias.push_back({net, n.via, point, via.kind, span.from, span.to});
    return {};
}

std::string build_group(const Board& board, const std::vector<Lane>& lanes, std::span<const GestureLeg> legs,
                        const std::vector<Vec2>& dirs, double drill, double ring, TraceGroup& group) {
    for (std::size_t row = 0; row < lanes.size(); ++row) {
        const auto& [ends, offset, finish_offset] = lanes[row];
        const auto& net = board.nets[ends.net];
        if (std::abs(finish_offset - offset) > kZeroGap)
            return net.name + ": the finish is off the parallel path.";
        const double width = net.width == 0 ? board.default_width : net.width;
        if (!valid_length_um(width) || width <= 0 || width < net.min_width)
            return net.name + ": invalid track width.";
        Vec2 start = ends.start;
        for (std::size_t i = 0; i < legs.size(); ++i) {
            const auto& leg = legs[i];
            Vec2 end = ends.finish;
            if (i + 1 < legs.size()) {
                // Intersect the two offset lines. The bisector projects to
                // exactly offset on both normals, including a 45 degree turn.
                const Vec2 next = dirs[i + 1];
                end = leg.end + left(dirs[i] + next) * (offset / (1 + dot(dirs[i], next)));
                if (leg.layer != legs[i + 1].layer) {
                    end = end + dirs[i] * ((row % 2 ? 0.5 : -0.5) * leg.stagger_um);
                    auto error = add_via(board, ends.net, end, leg.layer, legs[i + 1].layer, drill, ring, group);
                    if (!error.empty()) return error;
                }
            }
            if (!valid_point(end) || dot(end - start, dirs[i]) <= kZeroGap)
                return net.name + ": no room for leg " + std::to_string(i + 1) + " at the bend or via.";
            // A loop may cross even when both endpoint rows have the same order.
            // Test the projection too, so a layer change cannot hide a swap.
            for (const auto& wire : group.wires) {
                if (wire.net == ends.net && &wire == &group.wires.back()) continue;
                if (segments_intersect(start, end, wire.pts.front(), wire.pts.back()))
                    return "Crossover between " + net.name + " and " + board.nets[wire.net].name + ".";
            }
            group.wires.push_back({ends.net, leg.layer, width, {start, end}});
            start = end;
        }
    }
    return {};
}

}  // namespace

MultiTraceGesture::MultiTraceGesture(Board board, RouterOptions options)
    : board_(std::move(board)), options_(std::move(options)) {}

bool MultiTraceGesture::prepare(std::span<const TraceEnds> ends, Vec2 origin, std::span<const GestureLeg> legs,
                                double min_drill_um, double min_ring_um) {
    pending_.reset();
    if (ends.size() < 2 || legs.empty() || !valid_point(origin) ||
        !valid_length_um(min_drill_um) || !valid_length_um(min_ring_um)) {
        reason_ = "Select at least two traces and supply a valid path and via limits.";
        return false;
    }
    std::vector<Vec2> dirs;
    reason_ = directions(board_, origin, legs, dirs);
    if (!reason_.empty()) return false;
    std::vector<Lane> lanes;
    reason_ = order_lanes(board_, ends, origin, legs.back().end, dirs, lanes);
    if (!reason_.empty()) return false;
    TraceGroup group;
    reason_ = build_group(board_, lanes, legs, dirs, min_drill_um, min_ring_um, group);
    if (!reason_.empty()) return false;

    // Check the whole group as routed copper against itself and the unchanged
    // board. In particular, include the intermediate layers of every barrel.
    RouteResult trial;
    trial.nets.resize(board_.nets.size());
    for (const auto& w : group.wires) trial.nets[w.net].wires.push_back({w.layer, w.width, w.pts});
    for (const auto& v : group.vias) trial.nets[v.net].vias.push_back({v.padstack, v.pos});
    const auto errors = verify_routes(board_, trial, options_);
    if (!errors.empty()) {
        reason_ = errors.front().what;
        return false;
    }
    pending_ = std::move(group);
    return true;
}

bool MultiTraceGesture::commit() {
    if (!pending_) return false;
    // Finish both allocations before the first swap. Retain the actual old
    // vectors for Undo, including any pre-existing locked copper.
    TraceGroup next{board_.fixed_wires, board_.fixed_vias};
    next.wires.insert(next.wires.end(), pending_->wires.begin(), pending_->wires.end());
    next.vias.insert(next.vias.end(), pending_->vias.begin(), pending_->vias.end());
    board_.fixed_wires.swap(next.wires);
    board_.fixed_vias.swap(next.vias);
    previous_ = std::move(next);
    pending_.reset();
    return true;
}

bool MultiTraceGesture::undo() {
    if (!previous_) return false;
    board_.fixed_wires.swap(previous_->wires);
    board_.fixed_vias.swap(previous_->vias);
    previous_.reset();
    pending_.reset();
    reason_.clear();
    return true;
}

}  // namespace kr
