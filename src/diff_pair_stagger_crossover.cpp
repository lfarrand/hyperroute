// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/diff_pair_stagger_crossover.hpp"

#include <algorithm>
#include <cmath>

namespace kr {
namespace {
using exact::Point;
using Nm = std::int64_t;

// Keep construction, doubled coordinates and all radius sums in range. This
// also keeps integer lengths exact in double before the diagonal contribution.
constexpr Nm limit = 1'000'000'000'000;
bool valid(Point p) {
    return p.x >= -limit && p.x <= limit && p.y >= -limit && p.y <= limit;
}

bool inside(Point p, const std::vector<Point>& polygon) {
    bool odd = false;
    Point a = polygon.back();
    for (Point b : polygon) {
        if ((a.y > p.y) != (b.y > p.y) && exact::orientation(a, b, p) == (b.y > a.y ? 1 : -1))
            odd = !odd;
        a = b;
    }
    return odd;
}

struct Stroke {
    Point a, b;
    Nm diameter;
    int lo, hi;
    bool via;
};

// The minimum for disjoint segments occurs at an endpoint projection.
// Double coordinates to keep half-nm radii of odd widths exact.
bool conflict(const Stroke& s, Point c, Point d, Nm separation2) {
    auto twice = [](Point p) -> Point { return {2 * p.x, 2 * p.y}; };
    auto near = [&](Point x, Point y, Point z) {
        return exact::contact(twice(x), twice(y), twice(z), separation2) == exact::Contact::Inside;
    };
    return exact::crossing(s.a, s.b, c, d) != exact::Crossing::Apart ||
           near(s.a, s.b, c) || near(s.a, s.b, d) || near(c, d, s.a) || near(c, d, s.b);
}

bool hits(const Stroke& s, const std::vector<Point>& outline, Nm separation2) {
    Point a = outline.back();
    for (Point b : outline) {
        if (conflict(s, a, b, separation2)) return true;
        a = b;
    }
    return false;
}

bool clear(const StaggeredCrossoverRequest& r, const StaggeredCrossover& plan) {
    auto strokes = [&](const CrossoverLeg& leg) {
        std::vector<Stroke> out;
        auto add = [&](const std::vector<Point>& path, int layer) {
            for (std::size_t i = 1; i < path.size(); ++i)
                out.push_back({path[i-1], path[i], r.width_nm, layer, layer, false});
        };
        add(leg.before, r.from_layer);
        add(leg.after, r.to_layer);
        const auto [lo, hi] = std::minmax(r.from_layer, r.to_layer);
        out.push_back({leg.before.back(), leg.before.back(), r.via_diameter_nm, lo, hi, true});
        return out;
    };
    auto legal = [&](const Stroke& s) {
        if (!inside(s.a, r.board_outline) ||
            hits(s, r.board_outline, s.diameter + 2 * r.edge_clearance_nm)) return false;
        for (const auto& o : r.obstacles) {
            if (o.first_layer > s.hi || o.last_layer < s.lo) continue;
            const Nm floor = o.drill ? r.hole_copper_nm :
                             s.via && o.via ? r.via_via_nm :
                             s.via || o.via ? r.via_track_nm : 0;
            Nm need = s.diameter + 2 * std::max(o.clearance_nm, floor);
            if (s.via)
                need = std::max(need, r.drill_nm + 2 * (o.drill ? r.hole_hole_nm : r.hole_copper_nm));
            if (hits(s, o.outline, need + 2 * o.radius_nm) ||
                (o.outline.size() >= 3 && inside(s.a, o.outline))) return false;
        }
        return true;
    };
    const auto p = strokes(plan.p), n = strokes(plan.n);
    if (!std::all_of(p.begin(), p.end(), legal) || !std::all_of(n.begin(), n.end(), legal)) return false;
    for (const auto& a : p) {
        for (const auto& b : n) {
            if (a.lo > b.hi || b.lo > a.hi) continue;
            const bool both = a.via && b.via;
            Nm need = a.diameter + b.diameter +
                      2 * (both ? r.via_via_nm : a.via || b.via ? r.via_track_nm : r.gap_nm);
            if (a.via || b.via)
                need = std::max(need, r.drill_nm + (both ? r.via_diameter_nm : r.width_nm) +
                                      2 * r.hole_copper_nm);
            if (both) need = std::max(need, 2 * (r.drill_nm + r.hole_hole_nm));
            if (conflict(a, b.a, b.b, need)) return false;
        }
    }
    return true;
}
}  // namespace

std::optional<StaggeredCrossover> plan_staggered_crossover(const StaggeredCrossoverRequest& r) {
    auto dimension = [](Nm x) { return x >= 0 && x <= limit; };
    if (!r.enabled || r.net_p.empty() || r.net_n.empty() || r.net_p == r.net_n ||
        !valid(r.start_p) || r.direction < 0 || r.direction > 6 || r.direction % 2 ||
        (r.side_in != 0 && r.side_in != 1) || r.from_layer < 0 || r.to_layer < 0 ||
        r.from_layer == r.to_layer || r.width_nm <= 0 || r.gap_nm <= 0 ||
        r.drill_nm <= 0 || r.drill_nm >= r.via_diameter_nm || r.lead_nm <= 0 ||
        r.guard_nm <= 0 || r.board_outline.size() < 3 ||
        !std::all_of(r.board_outline.begin(), r.board_outline.end(), valid) ||
        std::find(r.permitted_spans.begin(), r.permitted_spans.end(),
                  std::pair{r.from_layer, r.to_layer}) == r.permitted_spans.end()) return {};
    for (Nm v : {r.width_nm, r.gap_nm, r.via_diameter_nm, r.via_track_nm, r.via_via_nm,
                 r.hole_copper_nm, r.hole_hole_nm, r.lead_nm, r.guard_nm, r.flare_p_nm,
                 r.flare_n_nm, r.edge_clearance_nm, r.via_cost_nm})
        if (!dimension(v)) return {};
    for (const auto& o : r.obstacles)
        if (o.outline.empty() || !std::all_of(o.outline.begin(), o.outline.end(), valid) ||
            o.first_layer > o.last_layer || !dimension(o.radius_nm) || !dimension(o.clearance_nm)) return {};
    Nm barrel = 0;
    if (!r.layer_z_nm.empty()) {
        if (static_cast<std::size_t>(std::max(r.from_layer, r.to_layer)) >= r.layer_z_nm.size()) return {};
        const Nm z0 = r.layer_z_nm[r.from_layer], z1 = r.layer_z_nm[r.to_layer];
        if (!valid({z0, z1}) || z0 == z1) return {};
        barrel = std::abs(z1 - z0);
    }
    constexpr Point axes[] = {{1,0}, {0,1}, {-1,0}, {0,-1}};
    const Point u = axes[r.direction / 2];
    const Nm pitch = r.width_nm + r.gap_nm;
    for (bool p_first : {true, false}) {
        const Nm early = p_first ? r.flare_p_nm : r.flare_n_nm;
        const Nm late = p_first ? r.flare_n_nm : r.flare_p_nm;
        const Nm cross = r.lead_nm + 2 * early + r.guard_nm;
        const Nm exit = cross + pitch + r.guard_nm;
        const Nm end = exit + 2 * late + r.lead_nm;
        // y=0 is the early leg's original lane. Both barrels sit on
        // that side. Only the middle diagonals overlap in projection.
        auto at = [&](Nm x, Nm y) -> Point {
            const Nm offset = (p_first ? y : pitch - y) * (r.side_in ? 1 : -1);
            return {r.start_p.x + x*u.x - offset*u.y, r.start_p.y + x*u.y + offset*u.x};
        };
        StaggeredCrossover t{};
        t.from_layer = r.from_layer;
        t.to_layer = r.to_layer;
        t.direction = r.direction;
        t.side_out = 1 - r.side_in;
        t.via_diameter_nm = r.via_diameter_nm;
        t.drill_nm = r.drill_nm;
        t.p.net = r.net_p;
        t.n.net = r.net_n;
        auto& a = p_first ? t.p : t.n;
        auto& b = p_first ? t.n : t.p;
        a.before = {at(0,0), at(r.lead_nm,0)};
        if (early) a.before.push_back(at(r.lead_nm + early, -early));
        a.after = {a.before.back()};
        if (early) a.after.push_back(at(r.lead_nm + 2*early,0));
        a.after.insert(a.after.end(), {at(cross,0), at(cross + pitch,pitch), at(end,pitch)});
        b.before = {at(0,pitch), at(cross,pitch), at(cross + pitch,0), at(exit,0)};
        if (late) b.before.push_back(at(exit + late,-late));
        b.after = {b.before.back()};
        if (late) b.after.push_back(at(exit + 2*late,0));
        b.after.push_back(at(end,0));
        t.via_p = t.p.before.back();
        t.via_n = t.n.before.back();
        auto charge = [&](CrossoverLeg& leg, Nm flare) {
            const Nm diagonal = pitch + 2 * flare;
            leg.uncoupled_nm = static_cast<double>(end - 2*r.lead_nm - diagonal + barrel) +
                               std::sqrt(2.0) * static_cast<double>(diagonal);
            leg.length_nm = leg.uncoupled_nm + static_cast<double>(2*r.lead_nm);
        };
        charge(a, early);
        charge(b, late);
        t.skew_nm = std::abs(static_cast<double>(r.prior_signed_skew_nm) + (t.p.length_nm - t.n.length_nm));
        t.uncoupled_nm = std::max(t.p.uncoupled_nm, t.n.uncoupled_nm);
        t.cost_nm = t.p.length_nm + t.n.length_nm + static_cast<double>(2*r.via_cost_nm);
        if ((r.max_skew_nm && t.skew_nm > static_cast<double>(*r.max_skew_nm)) ||
            (r.max_uncoupled_nm && t.uncoupled_nm > static_cast<double>(*r.max_uncoupled_nm))) return {};
        if (clear(r, t) && (!r.require_return || (r.return_supported && r.return_supported(t)))) return t;
    }
    return {};
}

}  // namespace kr
