// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "obstacles.hpp"

#include <cmath>

namespace kr::detail {

double net_clearance(const Board& b, int net, const RouterOptions& opt) {
    double c = (net >= 0 && net < static_cast<int>(b.nets.size())) ? b.nets[net].clearance : b.default_clearance;
    return std::max(c, opt.min_clearance_um) + opt.clearance_margin_um;
}

double routed_margin(const Board& b, const RouterOptions& opt) {
    const double upu = b.units_per_um();
    const double unit_um = upu > 0 ? 1.0 / upu : 0.0;
    const double m = std::max(std::max(0.0, opt.routed_margin_um), 2.0 * unit_um);
    return std::min(m, std::max(0.0, opt.clearance_margin_um));
}

double static_extra_margin(const Board& b, const RouterOptions& opt) {
    return std::max(0.0, opt.clearance_margin_um - routed_margin(b, opt));
}

double routed_clearance(const Board& b, int net, const RouterOptions& opt) {
    return net_clearance(b, net, opt) - static_extra_margin(b, opt);
}

RouterOptions with_margin(const RouterOptions& opt) {
    RouterOptions o = opt;
    o.edge_clearance_um += opt.clearance_margin_um;
    o.hole_clearance_um += opt.clearance_margin_um;
    o.hole_to_hole_um += opt.clearance_margin_um;
    return o;
}

std::vector<StaticItem> build_static_items(const Board& b, const RouterOptions& opt, bool claimable_masks) {
    std::vector<StaticItem> items;
    int nl = static_cast<int>(b.layers.size());
    for (const auto& pad : b.pads) {
        std::vector<bool> on(nl, false);
        for (const auto& c : pad.copper) {
            if (c.layer == -1)
                std::fill(on.begin(), on.end(), true);
            else if (c.layer < nl)
                on[c.layer] = true;
        }
        int count = 0;
        for (bool v : on) count += v ? 1 : 0;
        for (const auto& c : pad.copper) {
            StaticItem it;
            it.kind = StaticItem::Kind::Pad;
            it.layer = c.layer;
            it.net = pad.net;
            it.clearance = net_clearance(b, pad.net, opt);
            it.multilayer = count > 1;
            it.shape = c.shape;
            items.push_back(std::move(it));
        }
    }
    for (const auto& pad : b.pad_clearances) {
        StaticItem it;
        it.net = pad.net;
        it.pad_floor = pad.floor + opt.clearance_margin_um;
        it.clearance = std::max(it.pad_floor, net_clearance(b, pad.net, opt));
        for (const auto& copper : pad.copper) {
            it.layer = copper.layer;
            it.shape = copper.shape;
            items.push_back(it);
        }
        it.layer = -1;
        it.multilayer = it.pad_hole = true;
        it.clearance = std::max(it.clearance, opt.hole_clearance_um);
        for (const auto& hole : pad.holes) {
            it.shape = hole;
            items.push_back(it);
        }
    }
    for (const auto& ko : b.keepouts) {
        if (ko.kind == Keepout::Kind::Mask && ko.claimable && !claimable_masks) continue;
        StaticItem it;
        it.kind = ko.kind == Keepout::Kind::Via    ? StaticItem::Kind::ViaKeepout
                  : ko.kind == Keepout::Kind::Wire ? StaticItem::Kind::WireKeepout
                  : ko.kind == Keepout::Kind::Mask ? StaticItem::Kind::MaskKeepout
                  : ko.allowed_net >= 0 ? StaticItem::Kind::FixedCopper
                                                   : StaticItem::Kind::Keepout;
        it.layer = ko.layer;
        it.net = ko.allowed_net;
        if (ko.kind == Keepout::Kind::Mask) {
            it.mask_via_clearance = std::max(ko.via_clearance, ko.clearance) + opt.clearance_margin_um;
            it.clearance = std::max(0.0, ko.clearance) + opt.clearance_margin_um;
        } else if (it.net >= 0)
            it.clearance = net_clearance(b, it.net, opt);
        it.shape = ko.shape;
        it.name = ko.name;
        items.push_back(std::move(it));
    }
    for (const auto& w : b.fixed_wires) {
        for (std::size_t i = 0; i < w.pts.size(); ++i) {
            if (i + 1 == w.pts.size() && w.pts.size() > 1) break;
            Vec2 a = w.pts[i], c = w.pts.size() > 1 ? w.pts[i + 1] : w.pts[i];
            StaticItem it;
            it.kind = StaticItem::Kind::FixedCopper;
            it.layer = w.layer;
            it.net = w.net;
            it.clearance = net_clearance(b, w.net, opt);
            it.shape = Shape::capsule(a, c, w.width / 2);
            items.push_back(std::move(it));
        }
    }
    for (const auto& v : b.fixed_vias) {
        StaticItem it;
        it.kind = StaticItem::Kind::FixedCopper;
        it.layer = -1;
        it.net = v.net;
        it.clearance = net_clearance(b, v.net, opt);
        it.multilayer = true;
        it.shape = Shape::circle(v.pos, b.vias[v.padstack].diameter / 2);
        items.push_back(it);
        // Its hole, with hole clearance: keeps other nets' copper (and new vias' holes)
        // away from the drill as well as from the annular ring.
        double drill = b.vias[v.padstack].drill;
        if (drill > 0) {
            it.shape = Shape::circle(v.pos, drill / 2);
            it.clearance = opt.hole_clearance_um;
            it.drill = drill;
            items.push_back(it);
        }
    }
    for (const auto& poly : b.boundaries)
        for (std::size_t i = 0; i < poly.size(); ++i) {
            StaticItem it;
            it.kind = StaticItem::Kind::Edge;
            it.layer = -1;
            it.net = -1;
            it.clearance = opt.edge_clearance_um;
            it.shape = Shape::capsule(poly[i], poly[(i + 1) % poly.size()], 0);
            items.push_back(std::move(it));
        }
    // Board cut-outs (holes in Edge.Cuts, exported by KiCad as solid signal keepouts) are real
    // board edges and must enforce copper-to-edge clearance, not only ordinary keepout clearance.
    for (const auto& cutout : b.cutouts) {
        StaticItem it;
        it.kind = StaticItem::Kind::Edge;
        it.layer = -1;
        it.net = -1;
        it.clearance = opt.edge_clearance_um;
        it.shape = cutout;
        items.push_back(std::move(it));
    }
    return items;
}

double bucket_grid(const Box& area, double bucket, int& nx, int& ny) {
    if (!(bucket > 0) || !std::isfinite(bucket)) bucket = 1000;
    const double w = area.x1 - area.x0, h = area.y1 - area.y0;
    nx = ny = 1;
    if (!std::isfinite(w) || !std::isfinite(h) || w < 0 || h < 0) return bucket;
    // Counted in doubles: an extent of many kilometres must not overflow an int on the way.
    auto count = [&](double extent) { return std::ceil(extent / bucket) + 1; };
    while (count(w) * count(h) > kMaxBuckets) bucket *= 2;
    nx = static_cast<int>(count(w));
    ny = static_cast<int>(count(h));
    return bucket;
}

void SpatialIndex::build(const std::vector<Box>& boxes, double bucket) {
    boxes_ = boxes;
    area_ = Box{};
    for (const auto& b : boxes_) area_.add(b);
    if (area_.empty()) area_ = Box{0, 0, 1, 1};
    bucket_ = bucket_grid(area_, bucket, nx_, ny_);  // bounded for huge sparse layouts
    const std::size_t ncells = static_cast<std::size_t>(nx_) * ny_;
    cell_off_.assign(ncells + 1, 0u);
    own_ = QueryScratch{};
    for (std::size_t i = 0; i < boxes_.size(); ++i) {
        const Box& b = boxes_[i];
        if (b.empty()) continue;
        const int x0 = cx(b.x0), x1 = cx(b.x1), y0 = cy(b.y0), y1 = cy(b.y1);
        for (int y = y0; y <= y1; ++y) {
            const std::size_t row = static_cast<std::size_t>(y) * nx_;
            for (int x = x0; x <= x1; ++x) ++cell_off_[row + static_cast<std::size_t>(x) + 1];
        }
    }
    for (std::size_t c = 0; c < ncells; ++c) cell_off_[c + 1] += cell_off_[c];
    cell_items_.resize(cell_off_[ncells]);
    std::vector<uint32_t> cur = cell_off_;
    for (std::size_t i = 0; i < boxes_.size(); ++i) {
        const Box& b = boxes_[i];
        if (b.empty()) continue;
        const int x0 = cx(b.x0), x1 = cx(b.x1), y0 = cy(b.y0), y1 = cy(b.y1);
        for (int y = y0; y <= y1; ++y) {
            const std::size_t row = static_cast<std::size_t>(y) * nx_;
            for (int x = x0; x <= x1; ++x)
                cell_items_[cur[row + static_cast<std::size_t>(x)]++] = static_cast<int>(i);
        }
    }
}

int SpatialIndex::cx(double x) const {
    int v = floor_to_cell((x - area_.x0) / bucket_);
    return std::clamp(v, 0, nx_ - 1);
}

int SpatialIndex::cy(double y) const {
    int v = floor_to_cell((y - area_.y0) / bucket_);
    return std::clamp(v, 0, ny_ - 1);
}

}  // namespace kr::detail
