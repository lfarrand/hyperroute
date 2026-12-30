// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/escape_recovery_engine.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <queue>
#include <stdexcept>
#include <tuple>
#include "kr/copper_connected.hpp"
#include "kr/kicad_pcb.hpp"
#include "obstacles.hpp"

namespace kr::escape {
namespace {
using exact::Point;
using I = std::int64_t;
constexpr I limit = 1LL << 40;
bool coordinate(I v) { return v >= -limit && v <= limit; }

void validate(const RoundRect& p) {
    if (!coordinate(p.centre.x) || !coordinate(p.centre.y) || p.radius < 0 || p.half_x < p.radius ||
        p.half_y < p.radius || p.half_x > limit || p.half_y > limit)
        throw std::invalid_argument("invalid escape pad");
}
} // namespace

double RoundRect::signed_distance_nm(Point p) const {
    validate(*this);
    const double x = std::abs(double(p.x) - centre.x) - (half_x - radius);
    const double y = std::abs(double(p.y) - centre.y) - (half_y - radius);
    return norm({std::max(0., x), std::max(0., y)}) + std::min(0., std::max(x, y)) - radius;
}

bool RoundRect::stub_clear(Point a, Point b, I track_radius, I clearance) const {
    validate(*this);
    if (track_radius <= 0 || track_radius > limit || clearance < 0 || clearance > limit)
        throw std::invalid_argument("invalid escape spacing");
    // Minkowski sum of a smaller rectangle and a disk. The closest
    // points of two disjoint segments include an endpoint of either.
    const I x = half_x - radius, y = half_y - radius;
    const I left = centre.x - x, right = centre.x + x, low = centre.y - y, high = centre.y + y;
    if (a.x >= left && a.x <= right && a.y >= low && a.y <= high) return false;
    const Point ring[] = {{left, low}, {right, low}, {right, high}, {left, high}, {left, low}};
    const I reach = radius + track_radius + clearance;
    for (int i = 0; i < 4; ++i) {
        const Point u = ring[i], v = ring[i + 1];
        if (exact::crossing(a, b, u, v) != exact::Crossing::Apart ||
            exact::contact(a, b, u, reach) == exact::Contact::Inside ||
            exact::contact(u, v, a, reach) == exact::Contact::Inside ||
            exact::contact(u, v, b, reach) == exact::Contact::Inside)
            return false;
    }
    return true;
}

namespace {
bool excluded(const RouterOptions& opt, const Net& net, const NetRoute& route) {
    return route.fanout || std::ranges::find(opt.skip_nets, net.name) != opt.skip_nets.end() ||
           std::ranges::find(opt.protected_nets, net.name) != opt.protected_nets.end();
}

struct Cut {
    int net = -1, via = -1;
    auto operator<=>(const Cut&) const = default;
};
struct State {
    int cell;
    Cut cut;
    auto operator<=>(const State&) const = default;
};
struct Visit {
    I cost;
    State parent;
};

bool extend(const Board& b, const RouteResult& r, const RouterOptions& opt, const detail::StaticChecker& checker, int n,
            int layer, const Shape& segment, bool allow_shift, Cut& cut) {
    if (!checker.clear(n, layer, false, segment, 0)) return false;
    for (int k = 0; k < int(r.nets.size()); ++k) {
        if (k == n) continue;
        const auto& other = r.nets[k];
        const double gap = std::max(detail::routed_clearance(b, n, opt), detail::routed_clearance(b, k, opt));
        for (const auto& arc : other.arcs) {
            if (arc.layer != layer) continue;
            KiCadArc curve;
            curve.start_um = arc.start;
            curve.mid_um = arc.mid;
            curve.end_um = arc.end;
            if (curve.distance_to_shape_um(segment) < gap + arc.width / 2) return false;
        }
        for (int j = 0; j < int(other.vias.size()); ++j) {
            const auto& v = other.vias[j];
            const auto& ps = b.vias[v.padstack];
            if (!via_touches_layer(b, ps, layer)) continue;
            const double need = std::max(ps.diameter / 2 + gap, ps.drill / 2 + opt.hole_clearance_um);
            if (dist_point_shape(v.pos, segment) >= need) continue;
            if (!allow_shift || (cut.net >= 0 && cut != Cut{k, j}) || b.nets[k].name == "GND" || !other.complete() ||
                other.connections == 0 || excluded(opt, b.nets[k], other))
                return false;
            cut = {k, j};
        }
        for (const auto& w : other.wires) {
            if (w.layer != layer) continue;
            for (std::size_t i = 1; i < w.pts.size(); ++i) {
                if (dist_segment_shape(w.pts[i - 1], w.pts[i], segment) >= gap + w.width / 2) continue;
                // Only a lead sharing the selected via endpoint can move.
                // The trial must still clear the entire displaced segment.
                if (cut.net != k) return false;
                const auto pos = other.vias[cut.via].pos;
                if ((i != 1 || norm(w.pts.front() - pos) > kZeroGap) &&
                    (i + 1 != w.pts.size() || norm(w.pts.back() - pos) > kZeroGap))
                    return false;
            }
        }
    }
    return true;
}

bool move_via(const Board& b, RouteResult& trial, Cut cut, Vec2 delta) {
    auto& route = trial.nets[cut.net];
    auto& v = route.vias[cut.via];
    const auto span = effective_via_span(b, b.vias[v.padstack]);
    int first = -1;
    bool bridge = false;
    for (auto& w : route.wires) {
        if (!span.contains(w.layer) || w.pts.size() < 2) continue;
        for (auto end : {&w.pts.front(), &w.pts.back()}) {
            if (norm(*end - v.pos) > kZeroGap) continue;
            *end = v.pos + delta;
            if (first < 0) first = w.layer;
            bridge |= first != w.layer;
        }
    }
    v.pos = v.pos + delta;
    return bridge && copper_connected(b, trial, cut.net, true);
}

bool solve(const Board& b, RouteResult& r, const RouterOptions& opt, const Gap& g, const RecoveryLimits& lim,
           RecoveryStats& stats) {
    if (g.from < 0 || g.to < 0 || g.from >= int(b.pads.size()) || g.to >= int(b.pads.size()) || g.from == g.to)
        return false;
    const auto& a = b.pads.at(g.from);
    const auto& z = b.pads.at(g.to);
    const int n = a.net;
    if (n < 0 || n >= int(b.nets.size()) || n != z.net || g.layer < 0 || g.layer >= int(b.layers.size()) ||
        !a.on_layer(g.layer) || !z.on_layer(g.layer))
        return false;
    const auto& net = b.nets[n];
    const auto& route = r.nets[n];
    if (route.complete() || excluded(opt, net, route) || copper_connected(b, r, n, true)) return false;
    const auto& layer = b.layers[g.layer].name;
    const bool shift = opt.gnd_conegotiate && net.name == "GND" && (layer == "B.Cu" || layer == "bottom_copper") &&
                       stats.shifts < lim.shifts && stats.trials < lim.shift_trials;
    if (!opt.post_smooth_recovery && !shift) return false;
    const double width = std::max(net.min_width, net.width > 0 ? net.width : b.default_width);
    const double step = lim.step_nm * .001;
    const auto nm = [](Vec2 p) -> Point { return {std::llround(p.x * 1000), std::llround(p.y * 1000)}; };
    const Point from = nm(a.pos), to = nm(z.pos);
    const Point origin{std::min(from.x, to.x), std::min(from.y, to.y)};
    const Point distance{to.x - from.x, to.y - from.y};
    // Sparse labels bound memory by the expansion cap. Include a final
    // short edge when a pad is off-grid, preserving both pad origins.
    auto steps = [&](I d) { return (std::abs(d) + lim.step_nm - 1) / lim.step_nm; };
    const I cols = steps(distance.x), rows = steps(distance.y);
    const int h = lim.halo;
    if (cols + 1 + 2 * h > 1000000000 / (rows + 1 + 2 * h)) return false;
    const int nx = int(cols) + 1 + 2 * h, ny = int(rows) + 1 + 2 * h;
    auto axis = [&](int i, int last, I length) {
        return i < last ? i * lim.step_nm : std::abs(length) + (i - last) * lim.step_nm;
    };
    auto point = [&](int id) {
        return Vec2{(origin.x + axis(id % nx - h, int(cols), distance.x)) * .001,
                    (origin.y + axis(id / nx - h, int(rows), distance.y)) * .001};
    };
    const State start{(h + (distance.y < 0 ? int(rows) : 0)) * nx + h + (distance.x < 0 ? int(cols) : 0), {}};
    const int goal = nx * ny - 1 - start.cell;
    // Lexicographic minimum distinct via cut (zero, then one), then
    // path length, node index and blocker identity. One label per cut.
    using Entry = std::tuple<bool, I, State>;
    std::priority_queue<Entry, std::vector<Entry>, std::greater<>> queue;
    std::map<State, Visit> seen;
    queue.emplace(false, 0, start);
    seen[start] = {0, start};
    const auto rules = detail::with_margin(opt);
    const detail::StaticChecker checker(b, rules);
    while (!queue.empty() && stats.expansions < lim.expansions) {
        auto [blocked, cost, s] = queue.top();
        queue.pop();
        if (cost != seen.at(s).cost) continue;
        ++stats.expansions;
        if (s.cell == goal) {
            if (!blocked && !opt.post_smooth_recovery) return false;
            RoutedWire path{g.layer, width, {}};
            for (State p = s;; p = seen.at(p).parent) {
                path.pts.push_back(point(p.cell));
                if (p == start) break;
            }
            std::reverse(path.pts.begin(), path.pts.end());
            // Trial copies keep failed shifts, including both ends of every
            // lead and all counters, out of the caller's route.
            constexpr Vec2 dirs[] = {{0, -1}, {-1, 0}, {1, 0}, {0, 1}};
            const int count = blocked ? lim.shift_trials - stats.trials : 1;
            for (int i = 0; i < count; ++i) {
                RouteResult trial = r;
                if (blocked) {
                    ++stats.trials;
                    if (!move_via(b, trial, s.cut, dirs[i % 4] * (step * (1 + i / 4)))) continue;
                }
                auto& out = trial.nets[n];
                out.wires.push_back(path);
                if (copper_connected(b, trial, n, true) && verify_routes(b, trial, opt).empty()) {
                    trial.set_net_counts(n, out.connections, out.connections, out.connections_existing);
                    out.issues.clear();
                    out.explain.clear();
                    stats.shifts += blocked;
                    r = std::move(trial);
                    return true;
                }
            }
            return false;
        }
        for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx) {
                int x = s.cell % nx + dx, y = s.cell / nx + dy;
                if ((!dx && !dy) || x < 0 || y < 0 || x >= nx || y >= ny) continue;
                State next{y * nx + x, s.cut};
                const Vec2 u = point(s.cell), v = point(next.cell);
                if (!extend(b, r, rules, checker, n, g.layer, Shape::capsule(u, v, width / 2), shift, next.cut))
                    continue;
                const I d = cost + std::llround(1000 * norm(v - u));
                if (seen.contains(next) && seen.at(next).cost <= d) continue;
                seen[next] = {d, s};
                queue.emplace(next.cut.net >= 0, d, next);
            }
    }
    return false;
}
} // namespace

RecoveryStats recover(const Board& b, RouteResult& r, const RouterOptions& opt, std::span<const Gap> gaps,
                      RecoveryLimits lim) {
    RecoveryStats stats;
    if (!lim.after_pull_tight || (!opt.post_smooth_recovery && !opt.gnd_conegotiate) || lim.step_nm <= 0 ||
        lim.step_nm > 1000000000 || lim.halo < 0 || lim.halo > 10000 || r.nets.size() != b.nets.size())
        return stats;
    for (const auto& g : gaps) {
        if (stats.expansions >= lim.expansions) break;
        if (solve(b, r, opt, g, lim, stats)) ++stats.closed;
    }
    return stats;
}
} // namespace kr::escape
