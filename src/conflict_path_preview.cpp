// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/conflict_path_preview.hpp"

#include "existing.hpp"
#include "obstacles.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <queue>
#include <set>
#include <stdexcept>
#include <string_view>
#include <tuple>

namespace kr {
namespace {

using Kind = PreviewConflict;
using Item = detail::StaticItem;

// Locate the closest point on the preview, not the segment origin reported
// by Violation. For a polygon (including holes), retain a half that attains
// the minimum. This also works for disjoint intersections with a concave rim.
Vec2 witness(const Shape& probe, const Shape& obstacle) {
    if (probe.kind == Shape::Kind::Circle) return probe.a;
    Vec2 a = probe.a, b = probe.b;
    const Vec2 d = b - a;
    if (obstacle.kind == Shape::Kind::Circle && obstacle.holes.empty())
        return a + d * std::clamp(dot(obstacle.a - a, d) / dot(d, d), 0.0, 1.0);
    if (obstacle.kind == Shape::Kind::Capsule && obstacle.holes.empty()) {
        const Vec2 e = obstacle.b - obstacle.a;
        if (cross(d, e) != 0 && dist_segment_segment(a, b, obstacle.a, obstacle.b) == 0)
            return a + d * (cross(obstacle.a - a, e) / cross(d, e));
    }
    for (int i = 0; i < 60; ++i) {
        const Vec2 mid = (a + b) * 0.5;
        if (dist_segment_shape(a, mid, obstacle) <= dist_segment_shape(mid, b, obstacle)) b = mid;
        else a = mid;
    }
    return a;
}

std::string identity(const Board& b, const Item& item) {
    if (item.pad_index >= 0) {
        const Pad& p = b.pads.at(item.pad_index);
        return p.ref + "-" + p.pin;
    }
    if (item.pad_clearance_index >= 0) {
        const auto& uuid = b.pad_clearances.at(item.pad_clearance_index).uuid;
        return uuid.empty() ? "pad clearance " + std::to_string(item.pad_clearance_index) : uuid;
    }
    if (!item.name.empty()) return item.name;
    if (item.keepout_index >= 0) return "keepout " + std::to_string(item.keepout_index);
    if (item.cutout_index >= 0) return "cutout " + std::to_string(item.cutout_index);
    const auto& s = item.shape;
    const std::string net = item.net >= 0 ? b.nets.at(item.net).name + " " : "";
    return net + detail::obstacle_kind(item) + " at " + std::to_string(s.a.x) + "," + std::to_string(s.a.y)
           + " to " + std::to_string(s.b.x) + "," + std::to_string(s.b.y);
}

Kind static_kind(const detail::ClearanceHit& hit) {
    if (!hit.item || hit.item->kind == Item::Kind::Edge) return Kind::Edge;
    const Item& item = *hit.item;
    if (item.is_hole || item.pad_hole || item.drill > 0 || std::string_view(hit.reason).starts_with("hole")
        || std::string_view(hit.reason) == "drill_overlap") return Kind::Hole;
    if (item.kind != Item::Kind::Pad && item.kind != Item::Kind::FixedCopper) return Kind::Keepout;
    return hit.distance <= kZeroGap ? Kind::Short : Kind::Clearance;
}

struct Piece {
    Shape shape;
    int net, layer;  // -1 layer for through vias
    double drill;
    std::string name;
};

class Checks {
public:
    Checks(const Board& b, const RouteResult& r, int net, const RouterOptions& options)
        : board(b), opt(detail::with_margin(options)), policy(detail::PolicyContext::build(board, opt)),
          checker(board, opt, &policy), signal(net) {
        if (!is_through_only_board(b) || policy.dru_active || policy.keep_away_hard_active ||
            policy.kelvin_active || !opt.sense_taps.empty() || r.used_fab_floor_escalation ||
            std::any_of(b.keepouts.begin(), b.keepouts.end(), [](const Keepout& k) { return k.claimable; }))
            throw std::invalid_argument("Conflict preview requires independent through-via clearance rules");
        const Net& n = board.nets[net];
        width = n.width > 0 ? n.width : board.default_width;
        via = n.via;
        if (width <= 0 || !std::isfinite(width) || via < -1 || via >= int(board.vias.size()))
            throw std::invalid_argument("Invalid conflict preview width or via");
        if (via >= 0) {
            const auto& v = board.vias[via];
            if (v.diameter <= 0 || !std::isfinite(v.diameter) || v.drill < 0 || !std::isfinite(v.drill) ||
                (v.top != v.bot && !normalize_span(v.top, v.bot).is_full_through(int(board.layers.size()))))
                throw std::invalid_argument("Conflict preview needs a full through via");
        }
        std::vector<Box> boxes;
        for (int ni = 0; ni < int(board.nets.size()); ++ni) {
            reach = std::max(reach, detail::routed_clearance(board, ni, opt));
            if (ni >= int(r.nets.size())) continue;
            const auto& nr = r.nets[ni];
            if (!nr.arcs.empty()) throw std::invalid_argument("Conflict preview requires straight routed tracks");
            const std::string prefix = b.nets[ni].name + " ";
            for (std::size_t wi = 0; wi < nr.wires.size(); ++wi) {
                const auto& w = nr.wires[wi];
                for (std::size_t k = 0; k < w.pts.size() && (k == 0 || k + 1 < w.pts.size()); ++k) {
                    const Vec2 end = w.pts[std::min(k + 1, w.pts.size() - 1)];
                    pieces.push_back({Shape::capsule(w.pts[k], end, w.width / 2), ni, w.layer, 0,
                                      prefix + "track " + std::to_string(wi) + "/" + std::to_string(k)});
                }
            }
            for (std::size_t vi = 0; vi < nr.vias.size(); ++vi) {
                const auto& v = nr.vias[vi];
                const auto& pad = b.vias.at(v.padstack);
                pieces.push_back({Shape::circle(v.pos, pad.diameter / 2), ni, -1, pad.drill,
                                  prefix + "via " + std::to_string(vi)});
            }
        }
        for (const auto& v : b.vias)
            reach = std::max({reach, opt.hole_gap(false) + v.drill, opt.hole_clearance_um + v.drill / 2});
        for (const auto& piece : pieces) boxes.push_back(piece.shape.bbox());
        index.build(boxes, 2000);
    }

    bool usable(int layer) const {
        return !board.layers[layer].power && policy.is_layer_allowed(signal, layer);
    }

    bool via_pair(Vec2 a, Vec2 b) const {
        const auto& v = board.vias[via];
        return norm(a - b) < std::max(v.diameter, v.drill > 0 ? v.drill + opt.hole_gap(true) : 0.0) - tol;
    }

    // One finding per pair, with the same drill precedence and 1 nm tolerance
    // as verify_routes_through_impl. Only the winning path needs witnesses.
    std::size_t count(PreviewVertex a, PreviewVertex b, std::vector<ConflictMarker>* out = nullptr) const {
        const bool drill = a.layer != b.layer;
        const int layer = drill ? -1 : a.layer;
        const Shape shape = drill ? Shape::circle(a.position, board.vias[via].diameter / 2)
                                  : Shape::capsule(a.position, b.position, width / 2);
        const double hole = drill ? board.vias[via].drill : 0;
        std::vector<Violation> errors;
        std::vector<detail::ClearanceHit> hits;
        checker.check(signal, layer, drill, shape, hole, errors, out ? &hits : nullptr);
        for (const auto& h : hits) {
            const auto* s = h.item;
            const Vec2 p = s ? witness(shape, s->shape)
                             : board.inside_outline(a.position) ? b.position : a.position;
            const std::string name = s ? identity(board, *s) : "board outline";
            std::string id = name;
            if (s && s->pad_index >= 0) id = "pad/" + std::to_string(s->pad_index);
            if (s && s->keepout_index >= 0) id = "keepout/" + std::to_string(s->keepout_index);
            out->push_back({p, drill && s && s->layer >= 0 ? s->layer : a.layer, static_kind(h),
                            name, s ? s->net : -1, id});
        }
        std::size_t total = errors.size();
        index.query(shape.bbox().inflated(reach + 1), [&](int i) {
            const Piece& p = pieces[i];
            if (layer >= 0 && p.layer >= 0 && layer != p.layer) return;
            const bool same = p.net == signal;
            const double d = dist_shape_shape(shape, p.shape);
            const bool holes = hole > 0 && p.drill > 0 &&
                norm(shape.a - p.shape.a) < (hole + p.drill) / 2 + opt.hole_gap(same) - tol;
            const bool overlap = same && drill && p.layer < 0 && norm(shape.a - p.shape.a) < shape.r + p.shape.r - tol;
            const bool bore = !same &&
                ((hole > 0 && dist_point_shape(shape.a, p.shape) < hole / 2 + opt.hole_clearance_um - tol) ||
                 (p.drill > 0 && dist_point_shape(p.shape.a, shape) < p.drill / 2 + opt.hole_clearance_um - tol));
            Kind kind = Kind::Hole;
            if (!holes && !overlap && !bore) {
                if (same) return;
                const double need = std::max(detail::routed_clearance(board, signal, opt),
                                             detail::routed_clearance(board, p.net, opt));
                if (d > kZeroGap && d >= need - tol) return;
                kind = d <= kZeroGap ? Kind::Short : Kind::Clearance;
            }
            ++total;
            if (out) out->push_back({witness(shape, p.shape), drill && p.layer >= 0 ? p.layer : a.layer,
                                     kind, p.name, p.net, p.name});
        });
        return total;
    }

    double width;
    int via;

private:
    static constexpr double tol = 1e-3;
    const Board& board;
    RouterOptions opt;
    detail::PolicyContext policy;
    detail::StaticChecker checker;
    int signal;
    std::vector<Piece> pieces;
    detail::SpatialIndex index;
    double reach = 0;
};

std::vector<double> axis(std::vector<double> values, double a, double b) {
    values.push_back(a);
    values.push_back(b);
    for (double v : values)
        if (!std::isfinite(v)) throw std::invalid_argument("Nonfinite preview coordinate");
    std::sort(values.begin(), values.end());
    values.erase(std::unique(values.begin(), values.end()), values.end());
    return values;
}

using Index = std::size_t;
using Cost = std::tuple<Index, double, Index>;  // added findings, length, steps
using State = std::pair<Index, std::set<Index>>;  // node, relevant earlier via sites

struct Window {
    std::vector<double> x, y;
    std::vector<int> layers;
    const Checks& checks;

    Index area() const { return x.size() * y.size(); }
    PreviewVertex vertex(Index node) const {
        return {{x[node % x.size()], y[node / x.size() % y.size()]}, layers[node / area()]};
    }

    // Full runs, not unit hops: a long track that crosses a single obstacle
    // once must cost one finding even if it crosses many grid cells.
    std::vector<Index> search(const Pad& from, const Pad& to, const std::set<Index>& tracked) const {
        using Entry = std::pair<Cost, State>;
        std::priority_queue<Entry, std::vector<Entry>, std::greater<>> queue;
        std::map<State, Entry> best;
        const auto ix = std::lower_bound(x.begin(), x.end(), from.pos.x) - x.begin();
        const auto iy = std::lower_bound(y.begin(), y.end(), from.pos.y) - y.begin();
        for (Index l = 0; l < layers.size(); ++l) {
            if (!from.on_layer(layers[l])) continue;
            State start{l * area() + iy * x.size() + ix, {}};
            best[start] = {Cost{}, start};
            queue.emplace(Cost{}, start);
        }
        while (!queue.empty()) {
            const auto [cost, state] = queue.top();
            queue.pop();
            if (best.at(state).first != cost) continue;
            const Index node = state.first;
            const auto a = vertex(node);
            if (a.position.x == to.pos.x && a.position.y == to.pos.y && to.on_layer(a.layer)) {
                std::vector<Index> path;
                for (State s = state; ; s = best.at(s).second) {
                    path.push_back(s.first);
                    if (best.at(s).second == s) break;
                }
                std::reverse(path.begin(), path.end());
                return path;
            }
            const Index site = node % area(), base = node - site;
            auto visit = [&](Index next) {
                if (next == node) return;
                const auto b = vertex(next);
                State dest{next, state.second};
                auto [count, length, steps] = cost;
                if (a.layer != b.layer && tracked.contains(site)) {
                    for (Index other : state.second)
                        count += checks.via_pair(a.position, vertex(other).position);
                    dest.second.insert(site);
                }
                Cost candidate{count, length + norm(b.position - a.position), steps + 1};
                const auto old = best.find(dest);
                if (old != best.end() && old->second.first <= candidate) return;
                std::get<0>(candidate) += checks.count(a, b);
                if (old != best.end() && old->second.first <= candidate) return;
                best[dest] = {candidate, state};
                queue.emplace(candidate, dest);
            };
            for (Index i = 0; i < x.size(); ++i) {
                visit(node - node % x.size() + i);
                if (i == node % x.size()) continue;
                for (double sign : {-1.0, 1.0}) {
                    const double row = a.position.y + sign * (x[i] - a.position.x);
                    const auto j = std::lower_bound(y.begin(), y.end(), row);
                    if (j != y.end() && *j == row) visit(base + (j - y.begin()) * x.size() + i);
                }
            }
            for (Index j = 0; j < y.size(); ++j) visit(base + j * x.size() + node % x.size());
            if (checks.via >= 0)
                for (Index l = 0; l < layers.size(); ++l) visit(l * area() + site);
        }
        return {};
    }
};

}  // namespace

ConflictPathPreview preview_conflict_path(const Board& board, const RouteResult& routed,
                                          const ConflictPathGrid& grid, const RouterOptions& options) {
    if (grid.source_pad < 0 || grid.target_pad < 0 || grid.source_pad >= int(board.pads.size()) ||
        grid.target_pad >= int(board.pads.size()) || grid.source_pad == grid.target_pad)
        throw std::invalid_argument("Select two distinct preview pads");
    const Pad& from = board.pads[grid.source_pad];
    const Pad& to = board.pads[grid.target_pad];
    const int net = from.net;
    if (net < 0 || net != to.net || net >= int(board.nets.size()) || routed.nets.size() > board.nets.size())
        throw std::invalid_argument("Preview pads must belong to one board net");

    Board remaining = detail::board_as_written(board, routed);
    if (!options.protected_areas.empty()) apply_protected_areas(remaining, options.protected_areas);
    const Checks checks(remaining, routed, net, options);
    Window window{axis(grid.x_um, from.pos.x, to.pos.x), axis(grid.y_um, from.pos.y, to.pos.y), {}, checks};
    for (int l = 0; l < int(board.layers.size()); ++l)
        if (checks.usable(l)) window.layers.push_back(l);

    // The only non-additive cost is a pair of proposed vias. Initially
    // ignore these pairs (a lower bound). If a winner has an unpriced pair,
    // remember both sites in the search state and solve again. Once tight,
    // the lower bound proves optimality without enumerating all via subsets.
    std::set<Index> tracked;
    for (;;) {
        const auto path = window.search(from, to, tracked);
        if (path.empty()) return {};
        ConflictPathPreview result;
        RouteResult trial = routed;
        trial.nets.resize(board.nets.size());
        auto& copper = trial.nets[net];
        std::vector<Index> vias;
        const auto known = tracked.size();
        for (Index node : path) {
            const auto b = window.vertex(node);
            if (!result.path.empty()) {
                const auto a = result.path.back();
                checks.count(a, b, &result.markers);
                if (a.layer == b.layer) {
                    copper.wires.push_back({a.layer, checks.width, {a.position, b.position}});
                } else {
                    for (Index other : vias) {
                        if (!checks.via_pair(a.position, window.vertex(other).position)) continue;
                        tracked.insert(other);
                        tracked.insert(node % window.area());
                        const std::string name = "preview via at site " + std::to_string(other);
                        result.markers.push_back({a.position, a.layer, Kind::Hole, name, net, name});
                    }
                    vias.push_back(node % window.area());
                    copper.vias.push_back({checks.via, a.position});
                }
            }
            result.path.push_back(b);
        }
        if (known != tracked.size()) continue;
        // A missing marker on one blocking net cannot cancel an extra one on another.
        std::map<std::pair<int, int>, int> delta;
        for (const auto& v : verify_routes(board, trial, options)) ++delta[std::minmax(v.net_a, v.net_b)];
        for (const auto& v : verify_routes(board, routed, options)) --delta[std::minmax(v.net_a, v.net_b)];
        for (const auto& m : result.markers) --delta[std::minmax(net, m.net)];
        for (const auto& entry : delta)
            if (entry.second != 0) throw std::logic_error("Preview markers disagree with the exact verifier");
        return result;
    }
}

}  // namespace kr
