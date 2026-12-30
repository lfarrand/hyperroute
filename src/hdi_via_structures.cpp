// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/hdi_via_structures.hpp"

#include <algorithm>
#include <cmath>
#include <set>
#include <stdexcept>

namespace kr {
namespace {
std::string copper(int index, int count) {
    if (index == 0) return "F.Cu";
    if (index == count - 1) return "B.Cu";
    return "In" + std::to_string(index) + ".Cu";
}

bool clashes(const ViaObstacle& a, const ViaObstacle& b) {
    if (a.span.from > b.span.to || b.span.from > a.span.to) return false;
    const auto distance = dist_segment_segment(a.a_um, a.b_um, b.a_um, b.b_um);
    return distance < a.radius_um + b.radius_um + std::max(a.clearance_um, b.clearance_um);
}
} // namespace

HdiLayerSwitcher::HdiLayerSwitcher(int layers, HdiBuild build, int presses, int gap, int width,
                                   std::vector<ViaObstacle> obstacles)
    : layers_(layers), gap_(gap), width_(width), obstacles_(std::move(obstacles)) {
    if ((layers != 8 && layers != 10 && layers != 12) || build < HdiBuild::OnePlusN ||
        build > HdiBuild::AnyLayer || gap <= 0 || width <= 0)
        throw std::invalid_argument("invalid HDI process");
    graph_ = HdiLaminationGraph::build(layers, build);
    if (graph_.steps.empty() || graph_.sequential_presses > presses)
        throw std::invalid_argument("unsupported sequential lamination");
    for (const auto& o : obstacles_) {
        if (!o.span.valid(layers) || !(o.radius_um >= 0 && o.clearance_um >= 0) ||
            !std::isfinite(norm(o.a_um) + norm(o.b_um) + o.radius_um + o.clearance_um))
            throw std::invalid_argument("invalid clearance envelope");
    }
}

std::optional<ViaStamp> HdiLayerSwitcher::candidate(const LayerSwitch& request, const ViaStructure& t) const {
    const bool pair = t.kind == ViaStructureKind::DifferentialWithReturnVias;
    if (t.kind < ViaStructureKind::StackedMicrovia || t.kind > ViaStructureKind::DifferentialWithReturnVias ||
        t.id.empty() || t.hops.empty() || (request.kind && request.kind != t.kind) ||
        pair != !request.mate.empty() || (pair && (t.returns.empty() || request.signal == request.mate)) ||
        (!t.returns.empty() &&
         (request.ground.empty() || request.ground == request.signal || request.ground == request.mate)))
        return {};

    const bool reverse = request.from == t.hops.back().end_layer;
    const auto& first = reverse ? t.hops.back() : t.hops.front();
    const auto& last = reverse ? t.hops.front() : t.hops.back();
    if ((reverse ? first.end_layer : first.start_layer) != request.from ||
        (reverse ? last.start_layer : last.end_layer) != request.to)
        return {};

    int layer = t.hops.front().start_layer;
    const bool ascending = layer < t.hops.back().end_layer;
    const ViaHop* previous = nullptr;
    for (const auto& hop : t.hops) {
        LayerSpan span{std::min(hop.start_layer, hop.end_layer), std::max(hop.start_layer, hop.end_layer)};
        if (layer != hop.start_layer || (hop.end_layer > layer) != ascending || !span.valid(layers_) ||
            hop.drill_nm <= 0 || hop.diameter_nm <= hop.drill_nm || hop.antipad_nm < 0 ||
            (hop.capped && !hop.filled))
            return {};
        const bool micro = hop.kind == ViaKind::Micro;
        if (!micro &&
            (hop.kind != ViaKind::Through && hop.kind != ViaKind::Buried && hop.kind != ViaKind::Blind))
            return {};
        const auto type = micro ? "micro" : hop.kind == ViaKind::Through ? "through" : "blind";
        if (!graph_.drill_step(span, type)) return {};
        const bool stacked = previous && previous->offset == hop.offset;
        if (stacked && (!previous->filled || !hop.filled)) return {};
        if (t.kind == ViaStructureKind::VIPPO && !(hop.filled && hop.capped)) return {};
        if (t.kind == ViaStructureKind::StackedMicrovia && (!micro || (previous && !stacked))) return {};
        if (t.kind == ViaStructureKind::StaggeredMicrovia && (!micro || stacked)) return {};
        previous = &hop;
        layer = hop.end_layer;
    }

    ViaStamp out;
    out.id = t.id;
    auto path = [&](ViaOffset delta, const std::string& net) {
        const auto begin = out.occupied.size();
        auto clear = [&](ViaObstacle shape) {
            auto hits = [&](const ViaObstacle& other) { return clashes(shape, other); };
            if (std::any_of(obstacles_.begin(), obstacles_.end(), hits)) return false;
            for (const auto& old : history_)
                if (std::any_of(old.occupied.begin(), old.occupied.end(), hits)) return false;
            for (std::size_t i = 0; i < begin; ++i)
                if (hits(out.occupied[i])) return false;
            out.occupied.push_back(shape);
            return true;
        };
        Vec2 prior;
        for (std::size_t i = 0; i < t.hops.size(); ++i) {
            const auto& hop = t.hops[reverse ? t.hops.size() - 1 - i : i];
            const int start = reverse ? hop.end_layer : hop.start_layer;
            const int end = reverse ? hop.start_layer : hop.end_layer;
            const LayerSpan span{std::min(start, end), std::max(start, end)};
            Vec2 pos{(double(request.cursor.x_nm) + delta.x_nm + hop.offset.x_nm - first.offset.x_nm) / 1000,
                     (double(request.cursor.y_nm) + delta.y_nm + hop.offset.y_nm - first.offset.y_nm) / 1000};
            const double gap = std::max(gap_, hop.antipad_nm) / 1000.0;
            if (std::abs(pos.x) > 2147483.647 || std::abs(pos.y) > 2147483.647 ||
                !clear({span, pos, pos, hop.diameter_nm / 2000.0, gap}))
                return false;
            if (i && norm(pos - prior) > 0) {
                const auto& prior_via = out.edits.add_vias.back();
                if (norm(pos - prior) < (prior_via.drill_um + hop.drill_nm / 1000.0) / 2 + gap_ / 1000.0 ||
                    !clear({{start, start}, prior, pos, width_ / 2000.0, gap}))
                    return false;
                auto& track = out.edits.add_segments.emplace_back();
                track.start_um = prior;
                track.end_um = pos;
                track.layer = copper(start, layers_);
                track.width_um = width_ / 1000.0;
                track.net_name = net;
            }
            auto& via = out.edits.add_vias.emplace_back();
            via.position_um = pos;
            via.drill_um = hop.drill_nm / 1000.0;
            via.size_um = hop.diameter_nm / 1000.0;
            via.net_name = net;
            via.via_type = hop.kind == ViaKind::Micro     ? "micro"
                           : hop.kind == ViaKind::Through ? "through"
                                                          : "blind";
            via.start_layer = copper(span.from, layers_);
            via.end_layer = copper(span.to, layers_);
            for (int j = span.from; j <= span.to; ++j)
                via.span_layers.push_back(copper(j, layers_));
            via.protection.filled = hop.filled ? ViaFeature::Yes : ViaFeature::No;
            via.protection.capped = hop.capped ? ViaFeature::Yes : ViaFeature::No;
            prior = pos;
        }
        if (net == request.signal) out.exit_um = prior;
        return true;
    };
    if (!path({}, request.signal) || (pair && !path(t.mate, request.mate))) return {};
    for (auto delta : t.returns)
        if (!path(delta, request.ground)) return {};
    return out;
}

std::optional<ViaStamp> HdiLayerSwitcher::preview(const LayerSwitch& request,
                                                  std::span<const ViaStructure> choices) const {
    if (request.signal.empty() || request.from == request.to) return {};
    std::optional<ViaStamp> best;
    std::set<std::string> ids;
    for (const auto& t : choices) {
        if (!ids.insert(t.id).second) throw std::invalid_argument("duplicate structure id");
        if (best && t.id >= best->id) continue;
        if (auto match = candidate(request, t)) best = std::move(match);
    }
    return best;
}

bool HdiLayerSwitcher::stamp(const LayerSwitch& request, std::span<const ViaStructure> choices) {
    auto result = preview(request, choices);
    if (!result) return false;
    history_.push_back(std::move(*result));
    return true;
}

bool HdiLayerSwitcher::undo() {
    if (history_.empty()) return false;
    history_.pop_back();
    return true;
}
} // namespace kr
