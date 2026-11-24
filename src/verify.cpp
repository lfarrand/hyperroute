// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Exact clearance verifier for routed copper. Independent of the grid model so it
// can catch router bugs; KiCad's DRC remains the final authority.
#include <algorithm>
#include <cmath>
#include <map>
#include <sstream>

#include "kr/router.hpp"
#include "existing.hpp"
#include "obstacles.hpp"

namespace kr {

using detail::SpatialIndex;
using detail::StaticItem;

namespace {
struct RItem {
    int net;
    int layer;  // -1 = all (via)
    bool via;
    Shape shape;
    double drill = 0;  // via drill if known
};

// Shape distances are clamped at 0, so a zero requirement would accept overlap; touching or
// overlapping copper (or copper touching a keepout or the board edge) always violates, and a gap
// within kZeroGap is touching: an exact tangency may compute as either.
bool too_close(double d, double need, double tol) { return d < need - tol || d <= kZeroGap; }

std::string describe(const Board& b, const std::string& what, int na, int nb) {
    std::ostringstream ss;
    ss << what << " between " << (na >= 0 ? b.nets[na].name : std::string("<none>")) << " and "
       << (nb >= 0 ? b.nets[nb].name : std::string("<obstacle>"));
    return ss.str();
}
}  // namespace

std::vector<Violation> verify_routes(const Board& b, const RouteResult& r, const RouterOptions& opt) {
    // Existing copper the result removed (incremental routing) is not on the board any more.
    if (!r.fixed_wire_removed.empty() || !r.fixed_via_removed.empty())
        return detail::verify_routes_raw(detail::board_as_written(b, r), r, detail::with_margin(opt));
    return detail::verify_routes_raw(b, r, detail::with_margin(opt));
}

detail::StaticChecker::StaticChecker(const Board& b, const RouterOptions& opt)
    : b_(b), opt_(opt), statics_(build_static_items(b, opt)), sidx_(new SpatialIndex) {
    std::vector<Box> boxes;
    for (const auto& s : statics_) boxes.push_back(s.shape.bbox());
    sidx_->build(boxes, 2000);
    max_c_ = opt.edge_clearance_um;
    for (std::size_t i = 0; i < b.nets.size(); ++i) max_c_ = std::max(max_c_, net_clearance(b, int(i), opt));
    for (const auto& s : statics_) max_c_ = std::max({max_c_, s.clearance, s.mask_via_clearance});
    max_c_ = std::max(max_c_, b.default_clearance);
    // Hole rules can reach further than copper clearances.
    double max_drill = 0;
    for (const auto& v : b.vias) max_drill = std::max(max_drill, v.drill);
    max_c_ = std::max({max_c_, opt.hole_clearance_um + max_drill / 2, opt.hole_to_hole_um + max_drill});
    for (const auto& s : statics_)
        if (s.pad_floor > 0) max_c_ = std::max(max_c_, s.clearance + max_drill / 2);
}

detail::StaticChecker::~StaticChecker() { delete sidx_; }

void detail::StaticChecker::check(int net, int layer, bool via, const Shape& shape, double drill,
                                  std::vector<Violation>& out) const {
    constexpr double kTol = 1e-3;  // 1 nm
    const Board& b = b_;
    const RouterOptions& opt = opt_;
    double c = net_clearance(b, net, opt);
    Box q = shape.bbox().inflated(max_c_ + 1);
    // outline containment
    if (!b.boundaries.empty()) {
        Vec2 probe = shape.a;
        if (!b.inside_outline(probe) || (shape.kind == Shape::Kind::Capsule && !b.inside_outline(shape.b)))
            out.push_back({describe(b, "copper outside board outline", net, -1), net, -1, probe});
    }
    sidx_->query(q, [&](int si) {
        const StaticItem& s = statics_[si];
        if (layer >= 0 && s.layer >= 0 && s.layer != layer) return;
        double need = 0;
        switch (s.kind) {
            case StaticItem::Kind::Edge:
                need = opt.edge_clearance_um;
                break;
            case StaticItem::Kind::Keepout:
                need = c;
                break;
            case StaticItem::Kind::WireKeepout:
                if (via) return;  // vias may pass through a wire keepout
                need = c;
                break;
            case StaticItem::Kind::ViaKeepout:
                if (!via) return;
                need = c;
                break;
            case StaticItem::Kind::MaskKeepout:
                if (s.net == net && s.net >= 0) return;
                need = via ? std::max(s.clearance, s.mask_via_clearance) : s.clearance;
                break;
            case StaticItem::Kind::Pad:
            case StaticItem::Kind::FixedCopper:
                // new via hole vs an existing via hole: hole-to-hole applies to any nets
                if (via && drill > 0 && s.drill > 0 && norm(shape.a - s.shape.a) < (drill + s.drill) / 2 + opt.hole_to_hole_um - kTol) {
                    out.push_back({describe(b, "via holes too close", net, s.net), net, s.net, shape.a});
                    return;
                }
                if (s.pad_hole && via && drill > 0 &&
                    dist_point_shape(shape.a, s.shape) < drill / 2 + opt.hole_to_hole_um - kTol) {
                    out.push_back({describe(b, "via hole too close to pad hole", net, s.net), net, s.net, shape.a});
                    return;
                }
                if (s.net == net && s.net >= 0) {
                    // same net: only forbid drilling a via through a multi-layer pad/via
                    if (via && s.multilayer && dist_shape_shape(shape, s.shape) < kTol)
                        out.push_back({describe(b, "via drilled into a through-hole pad", net, s.net), net, s.net, shape.a});
                    return;
                }
                need = std::max(c, s.clearance);
                break;
        }
        double d = dist_shape_shape(shape, s.shape);
        if (too_close(d, need, kTol)) {
            std::ostringstream ss;
            ss << "clearance " << d << " um < " << need << " um";
            out.push_back({describe(b, ss.str(), net, s.net), net, s.net, shape.a});
        } else if (via && drill > 0 && s.kind != StaticItem::Kind::Edge && s.kind != StaticItem::Kind::ViaKeepout &&
                   s.kind != StaticItem::Kind::WireKeepout && s.kind != StaticItem::Kind::MaskKeepout &&
                   dist_point_shape(shape.a, s.shape) < drill / 2 + std::max(opt.hole_clearance_um, s.pad_floor) - kTol) {
            out.push_back({describe(b, "via hole too close to copper", net, s.net), net, s.net, shape.a});
        }
    });
}

std::vector<Violation> detail::verify_routes_raw(const Board& b, const RouteResult& r, const RouterOptions& opt) {
    constexpr double kTol = 1e-3;  // 1 nm
    std::vector<Violation> out;
    std::vector<RItem> items;
    for (std::size_t ni = 0; ni < r.nets.size() && ni < b.nets.size(); ++ni) {
        const NetRoute& nr = r.nets[ni];
        for (const auto& w : nr.wires) {
            if (w.pts.size() == 1) items.push_back({int(ni), w.layer, false, Shape::capsule(w.pts[0], w.pts[0], w.width / 2)});
            for (std::size_t k = 0; k + 1 < w.pts.size(); ++k)
                items.push_back({int(ni), w.layer, false, Shape::capsule(w.pts[k], w.pts[k + 1], w.width / 2)});
        }
        for (const auto& v : nr.vias) {
            bool known = v.padstack >= 0 && v.padstack < int(b.vias.size());
            double d = known ? b.vias[v.padstack].diameter : 0;
            double dr = known ? b.vias[v.padstack].drill : 0;
            items.push_back({int(ni), -1, true, Shape::circle(v.pos, d / 2), dr});
        }
    }
    if (items.empty()) return out;

    const StaticChecker statics(b, opt);
    for (const auto& it : items) statics.check(it.net, it.layer, it.via, it.shape, it.drill, out);
    double max_c = opt.edge_clearance_um;
    for (std::size_t i = 0; i < b.nets.size(); ++i) max_c = std::max(max_c, detail::net_clearance(b, int(i), opt));
    max_c = std::max(max_c, b.default_clearance);
    double max_drill = 0;
    for (const auto& v : b.vias) max_drill = std::max(max_drill, v.drill);
    max_c = std::max({max_c, opt.hole_clearance_um + max_drill / 2, opt.hole_to_hole_um + max_drill});

    // routed vs routed
    SpatialIndex ridx;
    {
        std::vector<Box> boxes;
        for (const auto& it : items) boxes.push_back(it.shape.bbox());
        ridx.build(boxes, 2000);
    }
    for (std::size_t i = 0; i < items.size(); ++i) {
        const RItem& a = items[i];
        double ca = detail::routed_clearance(b, a.net, opt);
        ridx.query(a.shape.bbox().inflated(max_c + 1), [&](int j) {
            if (j <= static_cast<int>(i)) return;
            const RItem& o = items[j];
            if (a.layer >= 0 && o.layer >= 0 && a.layer != o.layer) return;
            if (a.via && o.via && a.drill > 0 && o.drill > 0 &&
                norm(a.shape.a - o.shape.a) < (a.drill + o.drill) / 2 + opt.hole_to_hole_um - kTol) {
                out.push_back({describe(b, "via holes too close", a.net, o.net), a.net, o.net, a.shape.a});
                return;
            }
            if (a.net == o.net) {
                if (a.via && o.via && norm(a.shape.a - o.shape.a) < a.shape.r + o.shape.r - kTol)
                    out.push_back({describe(b, "overlapping vias", a.net, o.net), a.net, o.net, a.shape.a});
                return;
            }
            auto hole_hit = [&](const RItem& v, const RItem& other) {
                return v.via && v.drill > 0 && dist_point_shape(v.shape.a, other.shape) < v.drill / 2 + opt.hole_clearance_um - kTol;
            };
            if (hole_hit(a, o) || hole_hit(o, a)) {
                out.push_back({describe(b, "via hole too close to copper", a.net, o.net), a.net, o.net, a.shape.a});
                return;
            }
            double need = std::max(ca, detail::routed_clearance(b, o.net, opt));
            double d = dist_shape_shape(a.shape, o.shape);
            if (too_close(d, need, kTol)) {
                std::ostringstream ss;
                ss << "clearance " << d << " um < " << need << " um";
                out.push_back({describe(b, ss.str(), a.net, o.net), a.net, o.net, a.shape.a});
            }
        });
    }
    check_mask_claims(b, r, opt, out);
    return out;
}

std::vector<detail::MaskClaim> detail::contested_mask_claims(const Board& b, const RouteResult& r, const RouterOptions& opt) {
    constexpr double kTol = 1e-3;  // 1 nm
    std::vector<MaskClaim> claims;
    for (std::size_t ki = 0; ki < b.keepouts.size(); ++ki) {
        const Keepout& ko = b.keepouts[ki];
        if (ko.kind != Keepout::Kind::Mask || !ko.claimable) continue;
        // Copper on the aperture's face within the mask-to-copper reach touches it. A via has
        // copper on every layer; an untented one also has its own opening, which reaches as
        // far as the mask web (Keepout::via_clearance).
        const double reach = std::max(0.0, ko.clearance) + opt.clearance_margin_um;
        const double via_reach = std::max(reach, ko.via_clearance + opt.clearance_margin_um);
        const Box box = ko.shape.bbox().inflated(via_reach + 1);
        auto touches = [&](int layer, const Shape& s, bool via) {
            if (!via && layer >= 0 && ko.layer >= 0 && layer != ko.layer) return false;
            const Box sb = s.bbox();
            if (sb.x1 < box.x0 || sb.x0 > box.x1 || sb.y1 < box.y0 || sb.y0 > box.y1) return false;
            return dist_shape_shape(s, ko.shape) < (via ? via_reach : reach) - kTol;
        };
        auto via_radius = [&](int padstack) {
            return padstack >= 0 && padstack < static_cast<int>(b.vias.size()) ? b.vias[padstack].diameter / 2 : 0.0;
        };
        // Existing copper claims first: it cannot be rolled back.
        std::map<int, bool> existing;
        for (const auto& w : b.fixed_wires)
            for (std::size_t k = 0; k + 1 < w.pts.size() && w.net >= 0; ++k)
                if (touches(w.layer, Shape::capsule(w.pts[k], w.pts[k + 1], w.width / 2), false)) existing[w.net] = true;
        for (const auto& v : b.fixed_vias)
            if (v.net >= 0 && touches(-1, Shape::circle(v.pos, via_radius(v.padstack)), true)) existing[v.net] = true;
        std::map<int, Vec2> routed;  // net -> where it first touches
        for (std::size_t ni = 0; ni < r.nets.size() && ni < b.nets.size(); ++ni) {
            const NetRoute& nr = r.nets[ni];
            bool hit = false;
            Vec2 at;
            for (const auto& w : nr.wires) {
                // A one-point wire is a dot; otherwise each segment.
                const std::size_t segs = w.pts.size() == 1 ? 1 : (w.pts.empty() ? 0 : w.pts.size() - 1);
                for (std::size_t k = 0; !hit && k < segs; ++k) {
                    const Vec2 a = w.pts[k], e = w.pts.size() == 1 ? a : w.pts[k + 1];
                    if (touches(w.layer, Shape::capsule(a, e, w.width / 2), false)) {
                        hit = true;
                        at = a;
                    }
                }
                if (hit) break;
            }
            for (std::size_t k = 0; !hit && k < nr.vias.size(); ++k)
                if (touches(-1, Shape::circle(nr.vias[k].pos, via_radius(nr.vias[k].padstack)), true)) {
                    hit = true;
                    at = nr.vias[k].pos;
                }
            if (hit) routed.emplace(static_cast<int>(ni), at);
        }
        if (routed.size() + existing.size() < 2) continue;
        // The claimant kept: existing copper's net, else the routed net with the most routed
        // connections (ties: the lower index). Both orders are fixed, so the outcome is too.
        int keep = -1;
        if (!existing.empty()) {
            keep = existing.begin()->first;
        } else {
            for (const auto& entry : routed) {
                const int net = entry.first;
                if (keep < 0 || r.nets[net].connections_routed > r.nets[keep].connections_routed) keep = net;
            }
        }
        MaskClaim c{ki, keep, {}};
        for (const auto& [net, at] : routed)
            if (net != keep) c.extra.push_back({net, at});
        if (!c.extra.empty()) claims.push_back(std::move(c));
    }
    return claims;
}

void detail::check_mask_claims(const Board& b, const RouteResult& r, const RouterOptions& opt, std::vector<Violation>& out) {
    for (const MaskClaim& c : contested_mask_claims(b, r, opt)) {
        const Keepout& ko = b.keepouts[c.keepout];
        for (const auto& [net, at] : c.extra) {
            std::ostringstream ss;
            ss << "solder-mask aperture " << (ko.name.empty() ? std::string("<unnamed>") : ko.name)
               << " already claimed by net " << b.nets[c.keep].name;
            out.push_back({describe(b, ss.str(), net, -1), net, -1, at});
        }
    }
}

}  // namespace kr
