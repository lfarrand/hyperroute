// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/dense_hit_picker.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <stdexcept>
#include <tuple>
#include <utility>

namespace kr {
namespace {

PcbFilter category(GuiPcbKind kind) {
    switch (kind) {
    case GuiPcbKind::Part: return PcbFilter::Footprints;
    case GuiPcbKind::Pad: return PcbFilter::Pads;
    case GuiPcbKind::Segment:
    case GuiPcbKind::Arc: return PcbFilter::Tracks;
    case GuiPcbKind::Via: return PcbFilter::Vias;
    case GuiPcbKind::Zone: return PcbFilter::Zones;
    case GuiPcbKind::Edge: return PcbFilter::Graphics;
    }
    throw std::invalid_argument("Unknown PCB primitive");
}

double area(const Shape& shape) {
    double result = 0;
    if (shape.kind == Shape::Kind::Polygon) {
        const auto& p = shape.pts;
        for (std::size_t i = 2; i < p.size(); ++i)
            result += cross(p[i - 1] - p[0], p[i] - p[0]);
        result = std::abs(result) * 0.5;
    } else {
        result = std::numbers::pi * shape.r * shape.r;
        if (shape.kind == Shape::Kind::Capsule)
            result += 2 * shape.r * norm(shape.b - shape.a);
    }
    for (const auto& hole : shape.holes) result -= area(hole);
    return std::max(0.0, result);
}

bool same_camera(const GuiCamera& a, const GuiCamera& b) {
    return a.theta_deg == b.theta_deg && a.scale == b.scale && a.size.x == b.size.x && a.size.y == b.size.y &&
           a.center.x == b.center.x && a.center.y == b.center.y;
}

}  // namespace

void DenseHitPicker::load(std::uint64_t revision, std::vector<std::string> layers,
                          std::vector<DensePrimitive> primitives) {
    for (const auto& p : primitives)
        if (p.key.empty()) throw std::invalid_argument("Missing PCB object key");
    invalidate();
    revision_ = revision;
    layers_ = std::move(layers);
    primitives_ = std::move(primitives);
}

void DenseHitPicker::invalidate() {
    cells_.clear();
    cycle_.reset();
}

std::size_t DenseHitPicker::cell(Vec2 p) const {
    const auto axis = [](double v, double lo, double hi) -> std::size_t {
        if (hi == lo) return 0;
        const double scaled = (v - lo) / (hi - lo) * side;
        return static_cast<std::size_t>(std::clamp(scaled, 0.0, double(side - 1)));
    };
    return axis(p.x, bounds_.x0, bounds_.x1) + side * axis(p.y, bounds_.y0, bounds_.y1);
}

void DenseHitPicker::build_after_frame(std::size_t entry_budget) {
    entry_budget = std::min(entry_budget, max_entries);
    if (ready() || primitives_.size() > entry_budget) return;
    bounds_ = {};
    for (const auto& p : primitives_) bounds_.add(p.object.shape.bbox());
    if (bounds_.empty() || !std::isfinite(bounds_.x1 - bounds_.x0) ||
        !std::isfinite(bounds_.y1 - bounds_.y0)) return;

    // Publish only a complete grid. A large zone gets one entry in a list
    // shared by all cells. Reserve one entry for each remaining primitive.
    std::vector<std::vector<std::size_t>> grid(spill + 1);
    std::size_t extra = entry_budget - primitives_.size();
    for (std::size_t i = 0; i < primitives_.size(); ++i) {
        const auto box = primitives_[i].object.shape.bbox();
        if (box.empty()) continue;
        const auto first = cell({box.x0, box.y0}), last = cell({box.x1, box.y1});
        const auto count = (last % side - first % side + 1) * (last / side - first / side + 1);
        if (count > side || count - 1 > extra) {
            grid[spill].push_back(i);
            continue;
        }
        extra -= count - 1;
        for (auto y = first / side; y <= last / side; ++y)
            for (auto x = first % side; x <= last % side; ++x)
                grid[y * side + x].push_back(i);
    }
    cells_ = std::move(grid);
}

DenseHitPicker::Hits DenseHitPicker::scan(const DensePickView& view, Vec2 pixel) const {
    return query(view, pixel, false);
}

DenseHitPicker::Hits DenseHitPicker::hits(const DensePickView& view, Vec2 pixel) const {
    return query(view, pixel, ready());
}

DenseHitPicker::Hits DenseHitPicker::query(const DensePickView& view, Vec2 pixel, bool indexed) const {
    const auto point = view.focus.world(view.camera, pixel);
    if (!std::isfinite(point.x) || !std::isfinite(point.y)) return {};
    const auto& canvas = view.focus.view();
    // A multi-shape pad or an arc can hit several times. Keep its best rank.
    using Hit = std::tuple<bool, std::size_t, double, std::string_view>;
    std::vector<Hit> ranked;
    const auto visit = [&](std::size_t i) {
        const auto& p = primitives_[i];
        const auto& obj = p.object;
        if (view.hidden.contains(p.key) || !view.filter.selects(category(obj.kind), p.locked)) return;
        auto layer = layers_.size() + 1;
        for (auto id : obj.layers) {
            if (id >= layers_.size() || view.focus.presentation(layers_[id]) == InactiveLayers::Hide)
                continue;
            const auto order = canvas.flipped ? layers_.size() - id : id + 1;
            layer = std::min(layer, layers_[id] == canvas.active ? 0 : order);
        }
        // A distance subtraction can round to zero just beyond an extremum.
        // Apply the same closed bounds as the grid before the shape test.
        if (layer > layers_.size() || !obj.shape.bbox().contains(point) ||
            !point_in_shape(point, obj.shape)) return;
        ranked.emplace_back(obj.kind == GuiPcbKind::Zone, layer, area(obj.shape), p.key);
    };
    if (indexed) {
        if (!bounds_.contains(point)) return {};
        for (auto i : cells_[cell(point)]) visit(i);
        for (auto i : cells_[spill]) visit(i);
    } else {
        for (std::size_t i = 0; i < primitives_.size(); ++i) visit(i);
    }
    std::sort(ranked.begin(), ranked.end());
    std::set<std::string_view> seen;
    Hits result;
    for (const auto& hit : ranked) {
        const auto key = std::get<3>(hit);
        if (seen.insert(key).second) result.emplace_back(key);
    }
    return result;
}

std::optional<std::string> DenseHitPicker::cycle(const DensePickView& view, Vec2 pixel,
                                                 Direction direction, double tolerance_px) {
    auto keys = hits(view, pixel);
    if (keys.empty()) {
        cycle_.reset();
        return std::nullopt;
    }
    const bool back = direction == Direction::Backward;
    const auto n = keys.size();
    if (!cycle_ || cycle_->revision != revision_ || !same_camera(cycle_->camera, view.camera) ||
        cycle_->view != view.focus.view() || norm(pixel - cycle_->anchor) > tolerance_px ||
        cycle_->keys != keys) {
        cycle_ = Cycle{revision_, view.camera, view.focus.view(), pixel, std::move(keys), back ? n - 1 : 0};
    } else {
        auto& pos = cycle_->position;
        pos = (pos + (back ? n - 1 : 1)) % n;
    }
    return cycle_->keys[cycle_->position];
}

}  // namespace kr
