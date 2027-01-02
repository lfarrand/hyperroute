// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// The escape planner (--escape-planner).
// Part of GridRouter: see router_internal.hpp.
#include <functional>
#include <limits>
#include <thread>
#include <unordered_set>

#include "kr/gpu_bga_escape.hpp"
#include "kr/via_spans.hpp"
#ifdef KR_GPU_ESCAPE_MACROS
#include "../experiments/gpu_bga/scores.hpp"
#endif
#include "router_internal.hpp"

namespace kr::detail {

bool LaneContact::touches(const Shape& other) const {
    // Keep conservative touch semantics here: trim_lane_copper() uses touches() to protect
    // copper and overlaps() (inset by kGraze) to prove an alternate connection exists.
    if (track.empty()) return dist_shape_shape(shape, other) <= 1e-6;
    for (std::size_t i = 0; i + 1 < track.size(); ++i)
        if (dist_shape_shape(Shape::capsule(track[i], track[i + 1], radius), other) <= 1e-6) return true;
    return false;
}

std::vector<Vec2> trim_lane_tail(const std::vector<Vec2>& pts, double width, const std::vector<LaneContact>& contacts) {
    constexpr double kTouch = 1e-6;
    struct Point {
        std::size_t seg;
        double t, dist;
        bool operator<(const Point& o) const { return seg != o.seg ? seg < o.seg : t < o.t; }
    };
    const std::size_t segs = pts.empty() ? 0 : pts.size() - 1;
    auto at = [&](const Point& p) { return pts[p.seg] + (pts[p.seg + 1] - pts[p.seg]) * p.t; };
    // The point of the lane with the smallest dist(). The function add() gives it the points to
    // compare. Copper along the lane is equally near at many points: the last one keeps all of it joined.
    auto nearest = [&](auto&& dist, auto&& more) {
        std::vector<Point> points;
        double least = std::numeric_limits<double>::infinity();
        for (std::size_t s = 0; s < segs; ++s) {
            auto add = [&](double t) {
                points.push_back({s, std::clamp(t, 0.0, 1.0), 0});
                points.back().dist = dist(at(points.back()));
                least = std::min(least, points.back().dist);
            };
            add(0.0);
            add(1.0);
            more(s, add);
        }
        Point best{0, 0, least};
        for (const Point& p : points)
            if (p.dist <= least + kTouch && best < p) best = {p.seg, p.t, least};
        return best;
    };
    // The smallest distance to a side occurs opposite an end of it or where the lane crosses it.
    auto side = [&](std::size_t s, auto& add, Vec2 u, Vec2 v) {
        const Vec2 a = pts[s], ab = pts[s + 1] - a;
        const double len2 = dot(ab, ab);
        if (len2 <= 0) return;
        add(dot(u - a, ab) / len2);
        add(dot(v - a, ab) / len2);
        const double den = cross(ab, v - u);
        if (den != 0.0 && segments_intersect(a, pts[s + 1], u, v)) add(cross(u - a, v - u) / den);
    };
    auto nearest_to_point = [&](Vec2 q) {
        return nearest([&](Vec2 p) { return norm(p - q); }, [&](std::size_t s, auto& add) { side(s, add, q, q); });
    };

    Point end{0, 0, 0};
    std::vector<Point> corners;
    for (const LaneContact& c : contacts) {
        bool on_lane = false;
        for (std::size_t s = 0; s < segs && !on_lane; ++s) on_lane = c.touches(Shape::capsule(pts[s], pts[s + 1], width / 2));
        if (!on_lane) continue;
        if (c.track.empty()) {
            // Measure a via from its centre, so that the lane goes to the middle of it.
            const bool via = c.shape.kind == Shape::Kind::Circle;
            end = std::max(end, nearest(
                [&](Vec2 p) { return via ? norm(p - c.shape.a) : dist_point_shape(p, c.shape); },
                [&](std::size_t s, auto& add) {
                    auto ring = [&](const std::vector<Vec2>& r) {
                        for (std::size_t i = 0; i < r.size(); ++i) side(s, add, r[i], r[(i + 1) % r.size()]);
                    };
                    if (c.shape.kind != Shape::Kind::Polygon) side(s, add, c.shape.a, via ? c.shape.a : c.shape.b);
                    ring(c.shape.pts);
                    for (const Shape& h : c.shape.holes) ring(h.pts);
                }));
            continue;
        }
        end = std::max(end, nearest(
            [&](Vec2 p) {
                double d = std::numeric_limits<double>::infinity();
                for (std::size_t i = 0; i + 1 < c.track.size(); ++i) d = std::min(d, dist_point_segment(p, c.track[i], c.track[i + 1]));
                return d;
            },
            [&](std::size_t s, auto& add) {
                for (std::size_t i = 0; i + 1 < c.track.size(); ++i) side(s, add, c.track[i], c.track[i + 1]);
            }));
        const double reach = c.radius + width / 2;
        const std::size_t last = c.track.size() - 1;
        for (const auto& [tip, next] : {std::pair{c.track[0], c.track[1]}, std::pair{c.track[last], c.track[last - 1]}}) {
            const Point p = nearest_to_point(tip);
            if (p.dist > reach + kTouch) continue;
            end = std::max(end, p);
            if (nearest_to_point(next).dist > reach + kTouch) continue;
            const Shape cap = Shape::circle(tip, c.radius);
            if (std::none_of(contacts.begin(), contacts.end(), [&](const LaneContact& o) { return &o != &c && o.touches(cap); }))
                corners.push_back(p);
        }
    }
    if (segs == 0) return {};
    std::sort(corners.begin(), corners.end());
    std::vector<Vec2> out = {pts[0]};
    auto go_to = [&](Vec2 p) {
        if (norm(p - out.back()) > kTouch) out.push_back(p);
    };
    std::size_t c = 0;
    for (std::size_t s = 0; s <= end.seg; ++s) {
        go_to(pts[s]);
        for (; c < corners.size() && corners[c].seg == s && corners[c] < end; ++c) go_to(at(corners[c]));
    }
    go_to(at(end));
    if (out.size() < 2) return {};
    return out;
}

}  // namespace kr::detail

namespace kr::grid_router {

namespace {

// Check whether connecting layers [conn_min, conn_max] on via padstack `ps` satisfies
// Board::via_span_rules max_stub_layers / max_stub_um limits.
bool via_stub_limits_ok(const Board& b, int net, int ps, int conn_min, int conn_max) {
    const int nl = static_cast<int>(b.layers.size());
    if (ps < 0 || static_cast<std::size_t>(ps) >= b.vias.size() || conn_min > conn_max) return false;
    const ViaSpanRules& rules = b.via_span_rules;
    if (!rules.enabled()) return true;
    const ViaPadstack& vp = b.vias[static_cast<std::size_t>(ps)];
    const LayerSpan raw = resolve_via_span(b, vp);
    const LayerSpan eff = effective_via_span(b, vp);
    if (!raw.valid(nl) || !eff.valid(nl)) return false;
    if (conn_min < eff.from || conn_max > eff.to) return false;
    const std::string nc =
        (net >= 0 && static_cast<std::size_t>(net) < b.nets.size()) ? b.nets[static_cast<std::size_t>(net)].class_name
                                                                    : std::string{};
    const DrillPairRule* matched = match_drill_pair(rules, vp.kind, raw, nc, nl);
    const int max_stub_layers =
        (matched && matched->max_stub_layers >= 0) ? matched->max_stub_layers : rules.max_stub_layers;
    const double max_stub_um =
        (matched && matched->max_stub_um >= 0.0) ? matched->max_stub_um : rules.max_stub_um;
    if (max_stub_layers < 0 && max_stub_um < 0.0) return true;
    const int stub_layers = std::max(std::max(0, conn_min - eff.from), std::max(0, eff.to - conn_max));
    if (max_stub_layers >= 0 && stub_layers > max_stub_layers) return false;
    if (max_stub_um >= 0.0 && rules.dielectric_thickness_um > 0.0 &&
        stub_layers * rules.dielectric_thickness_um > max_stub_um + 1e-3)
        return false;
    return true;
}

// The first pass uses paths that the CPU checked. Only the router can add copper.
template <class Guide>
void bga_guides(const Board& board, const RouterOptions& opt, const std::vector<uint8_t>& routable,
                BgaMacroReport& report, Guide guide) {
    report.enabled = true;
    auto arrays = detect_bga_arrays(board, opt);
    report.arrays = arrays.size();
    if (arrays.empty()) return;
    for (auto& array : arrays) {
        std::erase_if(array.balls, [&](const BgaBallSpec& ball) {
            return static_cast<std::size_t>(ball.net_index) >= routable.size() || !routable[ball.net_index];
        });
    }

    BgaEscapeOptions escape;
    LayerAssignOptions assign;
    // The router creates its worker pool after this step.
    escape.threads = assign.threads = opt.threads > 0 ? opt.threads :
        static_cast<int>(std::max(1u, std::thread::hardware_concurrency()));
    escape.advisory_scorer = opt.bga_escape_scorer;
    assign.advisory_scorer = opt.bga_layer_scorer;
    if (!escape.advisory_scorer && !assign.advisory_scorer) {
#ifdef KR_GPU_ESCAPE_MACROS
        try {
            gpu2::select_device(report);
        } catch (const std::runtime_error& e) {
            report.fallback = e.what();
        }
#else
        report.fallback = "HIP disabled at build time";
#endif
    }
    LayerAssignProblem problem;
#ifdef KR_GPU_ESCAPE_MACROS
    auto dispatch = [&](const auto& batch, auto weights, auto& out, auto& chunks) {
        if (!report.fallback.empty()) return;
        gpu2::Dispatches stats;
        try {
            gpu2::score(batch, weights, out, stats);
        } catch (const std::runtime_error& e) {
            out.clear();
            report.fallback = e.what();
        }
        chunks += stats.chunks;
    };
    if (report.selected_device) {
        escape.advisory_scorer = [&](const auto& batch, auto& out) {
            dispatch(batch, escape.weights, out, report.escape_chunks);
        };
        assign.advisory_scorer = [&](const auto& batch, auto& out) {
            dispatch(batch, problem.weights, out, report.layer_chunks);
        };
    }
#endif
    RouteResult trial;
    const auto exits = solve_bga_escapes_cpu_authoritative(board, arrays, opt, escape, trial);
    report.rejected_scores = exits.advisory_anomalies_rejected;
    if (!exits.ok) {
        report.error = exits.error.empty() ? "Escape copper failed the continuity check" : exits.error;
        return;
    }

    // Pair exits in ball order. Give a common layer to nets with two pads only.
    std::map<int, std::vector<const BgaEscapeCandidate*>> pairs;
    for (const auto& c : exits.chosen) {
        ++report.escapes;
        const auto& array = arrays[c.bga_idx];
        for (std::size_t i = 1; i < c.dogbone_pts.size(); ++i)
            guide(c.net_index, array.pad_layer, c.dogbone_pts[i - 1], c.dogbone_pts[i]);
        for (std::size_t i = 1; i < c.escape_pts.size(); ++i)
            guide(c.net_index, c.escape_layer, c.escape_pts[i - 1], c.escape_pts[i]);
        if (board.nets[c.net_index].pads.size() == 2) pairs[c.net_index].push_back(&c);
    }
    problem.board_bbox_um = board.outline_bbox();
    for (int l = 0; l < static_cast<int>(board.layers.size()); ++l) {
        LayerAssignLayerSpec layer;
        layer.layer_index = l;
        layer.is_plane = board.layers[l].power;
        layer.prefer_horizontal = (l % 2 == 0);
        problem.layers.push_back(layer);
    }
    for (const auto& [net, ends] : pairs) {
        if (ends.size() != 2) continue;
        LayerAssignNet n;
        n.net_index = net;
        n.source_layer = ends.front()->escape_layer;
        n.target_layer = ends.back()->escape_layer;
        n.bbox_um.add(ends.front()->exit_point);
        n.bbox_um.add(ends.back()->exit_point);
        n.wirelength_nm = std::llround(1000 * norm(ends.front()->exit_point - ends.back()->exit_point));
        problem.nets.push_back(n);
    }
    if (problem.nets.empty()) return;
    const auto layers = solve_layer_assignment_cpu_authoritative(problem, assign);
    report.rejected_scores += layers.advisory_anomalies_rejected;
    if (!layers.ok) {
        report.error = layers.error;
        return;
    }
    report.assigned_nets = layers.assigned_layer.size();
    for (std::size_t i = 0; i < problem.nets.size(); ++i) {
        const int net = problem.nets[i].net_index;
        const auto& ends = pairs.at(net);
        guide(net, layers.assigned_layer[i], ends.front()->exit_point, ends.back()->exit_point);
    }
}

}  // namespace

bool GridRouter::escape_clear(const Escape& c) const {
    auto segs_of = [](const std::vector<Vec2>& pts, double w) {
        std::vector<Shape> out;
        for (std::size_t i = 0; i + 1 < pts.size(); ++i) out.push_back(Shape::capsule(pts[i], pts[i + 1], w / 2));
        return out;
    };
    const std::vector<Shape> stub = segs_of(c.pts, c.width);
    const std::vector<Shape> clane = c.lane_layer >= 0 ? segs_of(c.lane_pts, c.width) : std::vector<Shape>{};
    const Shape via = c.dia > 0 ? Shape::circle(c.to, c.dia / 2) : Shape{};
    auto esc_via_spans = [&](const Escape& x) -> std::pair<LayerSpan, LayerSpan> {
        const int ps = (x.net >= 0 && static_cast<std::size_t>(x.net) < plans_.size())
                           ? plans_[static_cast<std::size_t>(x.net)].via
                           : -1;
        if (ps >= 0 && static_cast<std::size_t>(ps) < b_.vias.size()) {
            const ViaPadstack& vp = b_.vias[static_cast<std::size_t>(ps)];
            const LayerSpan raw = resolve_via_span(b_, vp);
            const LayerSpan eff = effective_via_span(b_, vp);
            const LayerSpan full{0, std::max(0, nl_ - 1)};
            return {raw.valid(nl_) ? raw : full, eff.valid(nl_) ? eff : full};
        }
        const LayerSpan full{0, std::max(0, nl_ - 1)};
        return {full, full};
    };
    const auto [c_raw, c_eff] = c.dia > 0 ? esc_via_spans(c) : std::pair<LayerSpan, LayerSpan>{{-1, -1}, {-1, -1}};
    for (const auto& e : escapes_) {
        const auto [e_raw, e_eff] = e.dia > 0 ? esc_via_spans(e) : std::pair<LayerSpan, LayerSpan>{{-1, -1}, {-1, -1}};
        // Unified copper (`eff_span`) and physical drill (`raw_span`) span model matching
        // `verify.cpp` and `LaneLedger::check_candidate()`.
        const bool via_drill_overlap = c.dia > 0 && e.dia > 0 && spans_overlap(c_raw, e_raw);
        const bool via_copper_overlap = c.dia > 0 && e.dia > 0 && spans_overlap(c_eff, e_eff);
        if (via_drill_overlap && norm(c.to - e.to) < (c.drill + e.drill) / 2 + opt_.hole_gap(c.net == e.net)) return false;
        // Same net: copper may touch, but two vias with overlapping spans may not overlap (the
        // verifier drops a net with overlapping vias, and with it every connection the net had).
        if (e.net == c.net) {
            if ((via_drill_overlap || via_copper_overlap) && norm(c.to - e.to) < (c.dia + e.dia) / 2) return false;
            continue;
        }
        if (c.lane_layer < 0 && e.lane_layer < 0 && c.dia > 0 && e.dia > 0 &&
            norm(c.to - e.to) > 10 * (c.dia + e.dia) + norm(c.from - c.to) + norm(e.from - e.to))
            continue;  // far apart
        const std::vector<Shape> es = segs_of(e.pts, e.width);
        const std::vector<Shape> elane = e.lane_layer >= 0 ? segs_of(e.lane_pts, e.width) : std::vector<Shape>{};
        const Shape ev = e.dia > 0 ? Shape::circle(e.to, e.dia / 2) : Shape{};
        const double need = std::max(detail::net_clearance(b_, c.net, opt_), detail::net_clearance(b_, e.net, opt_));
        const double hc = opt_.hole_clearance_um;
        auto too_close = [](double d, double req) { return d < req || d <= kZeroGap; };
        if (c.dia > 0 && e.dia > 0) {
            if (via_copper_overlap && too_close(dist_shape_shape(via, ev), need)) return false;
            if (c.drill > 0 && spans_overlap(c_raw, e_eff) && too_close(dist_point_shape(c.to, ev), c.drill / 2 + hc))
                return false;
            if (e.drill > 0 && spans_overlap(e_raw, c_eff) && too_close(dist_point_shape(e.to, via), e.drill / 2 + hc))
                return false;
        }
        auto segs_vs_via = [&](const std::vector<Shape>& ss, int seg_layer, const Shape& vs, Vec2 vp, double vd,
                               LayerSpan vraw, LayerSpan veff) {
            const bool hit_copper = via_touches_layer(veff, seg_layer);
            const bool hit_drill = via_touches_layer(vraw, seg_layer);
            if (!hit_copper && !hit_drill) return true;
            for (const auto& a : ss) {
                if (hit_copper && too_close(dist_shape_shape(a, vs), need)) return false;
                if (hit_drill && vd > 0 && too_close(dist_point_shape(vp, a), vd / 2 + hc)) return false;
            }
            return true;
        };
        auto segs_vs_segs = [&](const std::vector<Shape>& sa, const std::vector<Shape>& sb) {
            for (const auto& a : sa)
                for (const auto& b : sb)
                    if (too_close(dist_shape_shape(a, b), need)) return false;
            return true;
        };
        if (e.dia > 0) {
            if (!segs_vs_via(stub, c.layer, ev, e.to, e.drill, e_raw, e_eff)) return false;
            if (!clane.empty() && !segs_vs_via(clane, c.lane_layer, ev, e.to, e.drill, e_raw, e_eff)) return false;
        }
        if (c.dia > 0) {
            if (!segs_vs_via(es, e.layer, via, c.to, c.drill, c_raw, c_eff)) return false;
            if (!elane.empty() && !segs_vs_via(elane, e.lane_layer, via, c.to, c.drill, c_raw, c_eff)) return false;
        }
        if (e.layer == c.layer && !segs_vs_segs(stub, es)) return false;
        if (!elane.empty() && e.lane_layer == c.layer && !segs_vs_segs(stub, elane)) return false;
        if (!clane.empty() && e.layer == c.lane_layer && !segs_vs_segs(clane, es)) return false;
        if (!clane.empty() && !elane.empty() && e.lane_layer == c.lane_layer && !segs_vs_segs(clane, elane)) return false;
    }
    return true;
}

void GridRouter::plan_directional_escapes(RouteResult& res) {
    std::vector<uint8_t> routable_nets(b_.nets.size(), 0);
    for (std::size_t ni = 0; ni < b_.nets.size(); ++ni) {
        const NetPlan& np = plans_[ni];
        if (!np.routable || np.fanout) continue;
        // In incremental mode, skip nets whose on-board pads already share a single kept
        // existing-copper group: no new connection is needed and pre-frozen lanes would
        // only become unnecessary fixed obstacles for incomplete nets.
        if (inc_ && existing_.pad_group.size() == b_.pads.size()) {
            const Net& bn = b_.nets[ni];
            int shared_group = -2;
            bool already_joined = true;
            for (std::size_t k = 0; k < bn.pads.size(); ++k) {
                if (np.off(k)) continue;
                const int g = existing_.pad_group[static_cast<std::size_t>(bn.pads[k])];
                if (g < 0) {
                    already_joined = false;
                    break;
                }
                if (shared_group == -2) shared_group = g;
                else if (shared_group != g) {
                    already_joined = false;
                    break;
                }
            }
            if (already_joined && shared_group >= 0) continue;
        }
        routable_nets[ni] = 1;
    }

    EscapeGridSpec grid_spec;
    grid_spec.g = g_;
    grid_spec.origin = origin_;
    grid_spec.nx = nx_;
    grid_spec.ny = ny_;

    EscapeLaneConfig cfg;
    cfg.topology_first = opt_.escape_lanes_topology_first;

    EscapeLanePlan plan;
    if (opt_.escape_lanes)
        plan = detail::plan_directional_escape_lanes_raw(
            b_, opt_, grid_spec, cfg, &routable_nets, [this]() { return out_of_time(); });
    res.escape_lanes = std::move(plan.report);

    // A fixed lane can close the only exit of an adjacent ball. Give the first
    // pass a preferred path instead. Only the search can add copper or vias.
    std::set<std::string> soft_parts;
    for (const auto& region : res.escape_lanes.regions)
        if (region.negotiable) soft_parts.insert(region.ref);
    std::map<int, std::set<int>> paths;
    auto add_guide = [&](const PlannedEscapeLane& pl) {
        const int px = to_cx(pl.pad_anchor.x), py = to_cy(pl.pad_anchor.y);
        if (px < 0 || px >= nx_ || py < 0 || py >= ny_) return;
        auto& path = paths[pl.net];
        path.insert(static_cast<int>(idx(pl.pad_layer, px, py)));
        if (pl.has_via) {
            // The pad stub has only the via cell. Add the steps to that cell.
            const auto [vx, vy] = pl.stub_cells.back();
            int x = px, y = py;
            while (x != vx || y != vy) {
                x += (vx > x) - (vx < x);
                y += (vy > y) - (vy < y);
                path.insert(static_cast<int>(idx(pl.pad_layer, x, y)));
            }
            for (const auto& [xx, yy] : pl.lane_cells) path.insert(static_cast<int>(idx(pl.escape_layer, xx, yy)));
        } else {
            for (const auto& [x, y] : pl.stub_cells) path.insert(static_cast<int>(idx(pl.pad_layer, x, y)));
        }
    };
    // Contested exits can only guide the first pass. A conflict adds
    // history to the actual copper cells. The next pass can move the
    // track and its via without a fixed terminal at the proposed exit.
    for (const auto& guide : plan.contested_guides) add_guide(guide);
    for (auto& pl : plan.lanes) {
        if (soft_parts.count(pl.part_ref)) {
            add_guide(pl);
            continue;
        }
        Escape e;
        e.net = pl.net;
        e.k = pl.net_pad_k;
        e.layer = pl.pad_layer;
        e.from = pl.pad_anchor;
        e.to = pl.has_via ? pl.via_pos : pl.exit_pos;
        e.pts = std::move(pl.pad_stub);
        e.cells = std::move(pl.stub_cells);
        e.width = pl.width;
        e.dia = pl.has_via ? pl.via_dia : 0.0;
        e.drill = pl.has_via ? pl.via_drill : 0.0;
        e.px = to_cx(e.from.x);
        e.py = to_cy(e.from.y);
        e.is_lane = true;
        e.lane_part = std::move(pl.part_ref);
        if (pl.has_via && !pl.lane_pts.empty()) {
            e.lane_layer = pl.escape_layer;
            e.lane_pts = std::move(pl.lane_pts);
            e.lane_cells = std::move(pl.lane_cells);
        }

        work_.fixed_wires.push_back({e.net, e.layer, e.width, e.pts});
        if (e.dia > 0 && plans_[static_cast<std::size_t>(e.net)].via >= 0)
            work_.fixed_vias.push_back({e.net, plans_[static_cast<std::size_t>(e.net)].via, e.to});
        if (e.lane_layer >= 0 && e.lane_pts.size() >= 2)
            work_.fixed_wires.push_back({e.net, e.lane_layer, e.width, e.lane_pts});
        escapes_.push_back(std::move(e));
    }

    if (opt_.gpu_escape_macros && opt_.escape_planner && nl_ >= 2 && !out_of_time()) {
        bga_guides(b_, opt_, routable_nets, res.gpu_escape_macros,
                   [&](int net, int layer, Vec2 from, Vec2 to) {
            int x = to_cx(from.x), y = to_cy(from.y);
            const int tx = to_cx(to.x), ty = to_cy(to.y);
            if (x < 0 || x >= nx_ || y < 0 || y >= ny_ || tx < 0 || tx >= nx_ || ty < 0 || ty >= ny_) return;
            auto& path = paths[net];
            for (;;) {
                path.insert(static_cast<int>(idx(layer, x, y)));
                if (x == tx && y == ty) break;
                x += (tx > x) - (tx < x);
                y += (ty > y) - (ty < y);
            }
        });
    }

    // Merge all paths of a net before the cost calculation. A second lane of
    // the same net must not put a penalty on the first lane.
    if (!paths.empty()) escape_fringe_.resize(plans_.size());
    for (const auto& [net, path] : paths) {
        auto& fringe = escape_fringe_[static_cast<std::size_t>(net)];
        for (int node : path) {
            int layer, x, y;
            decode(node, layer, x, y);
            for (int d = 0; d < 8; ++d) {
                const int xx = x + kDx[d], yy = y + kDy[d];
                if (xx < 0 || xx >= nx_ || yy < 0 || yy >= ny_) continue;
                const int next = static_cast<int>(idx(layer, xx, yy));
                if (!path.count(next)) fringe.push_back(next);
            }
        }
        std::sort(fringe.begin(), fringe.end());
        fringe.erase(std::unique(fringe.begin(), fringe.end()), fringe.end());
    }
    const EscapeLaneReport& rep = res.escape_lanes;
    if (rep.regions_bga + rep.regions_connector + rep.regions_irregular_skipped > 0) {
        note(res, "escape lanes: " + std::to_string(rep.pads_escaped) + " pads escaped (" +
                      std::to_string(rep.escape_vias) + " vias) across " + std::to_string(rep.regions_bga) +
                      " BGA, " + std::to_string(rep.regions_connector) + " connector, " +
                      std::to_string(rep.regions_irregular_skipped) + " irregular skipped; bus inversions " +
                      std::to_string(rep.bus_inversions_before) + " -> " + std::to_string(rep.bus_inversions_after));
    }
}

void GridRouter::plan_pad_via_arrays(RouteResult& res) {
    pad_via_report_ = {};
    pad_via_vias_.clear();
    PadViaArrayConfig cfg = raw_opt_.pad_via_config;
    if (raw_opt_.pad_vias) cfg.enabled = true;
    if (!cfg.enabled) return;

    const PowerPlanePlanReport* planned_ptr = plane_plan_.enabled ? &plane_plan_ : nullptr;
    PadViaSynthesisOutput syn = synthesize_pad_via_arrays(work_, cfg, raw_opt_, planned_ptr);
    pad_via_report_ = std::move(syn.report);
    pad_via_vias_ = std::move(syn.vias);

    for (const SynthesizedPadVia& sv : pad_via_vias_) {
        FixedVia fv;
        fv.net = sv.net;
        fv.padstack = sv.padstack;
        fv.pos = sv.pos_dsn;
        fv.kind = sv.kind;
        fv.layer_from = sv.layer_from;
        fv.layer_to = sv.layer_to;
        fv.locked = true;
        work_.fixed_vias.push_back(std::move(fv));
    }

    // Mark exposed pads that received at least one plane-contacting pad via so fanout
    // routing does not add a redundant external stub+via for them.
    for (const PadViaArrayEntry& entry : pad_via_report_.arrays) {
        if (entry.placed_vias <= 0 || entry.contacted_plane_layers.empty()) continue;
        if (entry.net < 0 || static_cast<std::size_t>(entry.net) >= plans_.size()) continue;
        NetPlan& p = plans_[static_cast<std::size_t>(entry.net)];
        if (!p.fanout) continue;
        const Net& bn = work_.nets[static_cast<std::size_t>(entry.net)];
        if (p.fanout_pad_via.size() != bn.pads.size()) p.fanout_pad_via.assign(bn.pads.size(), 0);
        for (std::size_t k = 0; k < bn.pads.size(); ++k) {
            if (bn.pads[k] != entry.pad_index) continue;
            if (k < p.fanout_pad.size() && p.fanout_pad[k] &&
                !(k < p.fanout_existing.size() && p.fanout_existing[k]) && !p.fanout_pad_via[k]) {
                p.fanout_pad_via[k] = 1;
                ++p.pad_via_fanout_count;
            }
        }
    }

    for (const std::string& msg : pad_via_report_.refusals) note(res, "pad vias: " + msg);
    for (const std::string& msg : pad_via_report_.manufacturing_disclosures) note(res, msg);
    if (pad_via_report_.total_vias_placed > 0) {
        note(res, "pad vias: placed " + std::to_string(pad_via_report_.total_vias_placed) + " vias across " +
                      std::to_string(pad_via_report_.pads_with_arrays) + " exposed pad(s)");
    }
}

void GridRouter::finish_pad_via_arrays(RouteResult& res) {
    if (!pad_via_report_.enabled) return;
    res.pad_vias = pad_via_report_;
    for (const SynthesizedPadVia& sv : pad_via_vias_) {
        if (sv.net < 0 || static_cast<std::size_t>(sv.net) >= res.nets.size()) continue;
        auto& vias = res.nets[static_cast<std::size_t>(sv.net)].vias;
        const bool dup = std::any_of(vias.begin(), vias.end(), [&](const RoutedVia& rv) {
            return rv.padstack == sv.padstack && norm(rv.pos - sv.pos_dsn) <= 1e-3;
        });
        if (!dup) vias.push_back({sv.padstack, sv.pos_dsn});
    }
}

void GridRouter::plan_escapes(RouteResult& res) {
    base_wires_ = work_.fixed_wires.size();
    base_vias_ = work_.fixed_vias.size();
    if (deadline_expired()) return;
    if (raw_opt_.pad_vias || raw_opt_.pad_via_config.enabled) plan_pad_via_arrays(res);
    if (deadline_expired()) return;
    if (opt_.bga_power_reserve && nl_ >= 2 && !b_.planes.empty()) reserve_bga_power(res);
    if ((opt_.escape_lanes && nl_ >= 1) || (opt_.gpu_escape_macros && opt_.escape_planner && nl_ >= 2)) {
        if (!opt_.escape_planner) phase("escape lanes");
        plan_directional_escapes(res);
    }
    if (deadline_expired()) return;
    if (opt_.qfn_underpad_escape && nl_ >= 2) {
        if (!opt_.escape_planner && !opt_.escape_lanes) phase("qfn underpad escape");
        plan_qfn_underpad_escapes(res);
    }
    if (deadline_expired()) return;
    if (!opt_.escape_planner || nl_ < 2) return;
    const detail::StaticChecker checker(b_, opt_);
    std::map<std::string, std::vector<int>> parts;
    for (std::size_t i = 0; i < b_.pads.size(); ++i) parts[b_.pads[i].ref].push_back(static_cast<int>(i));
    const double pass = w_def_ + 2 * (c_def_ + sx_);  // a track between two pins needs this gap
    int fine = 0;
    struct Pending {
        std::size_t order = 0;
        std::string name, part;
        std::vector<Escape> options;  // clear of the board, most preferred first
    };
    std::vector<Pending> pending;
    for (const auto& [ref, pads] : parts) {
        if (deadline_expired()) return;
        if (pads.size() < kEscapeMinPads) continue;
        Vec2 mid{0, 0};
        Box part_bb;
        for (int pi : pads) {
            mid = mid + b_.pads[pi].pos;
            part_bb.add(b_.pads[pi].pos);
        }
        mid = mid * (1.0 / static_cast<double>(pads.size()));
        // Only plan perimeter escapes on 4-sided hollow packages (e.g. QFPs): BGAs and
        // QFNs with a central thermal pad have interior copper blocking inward fan-out,
        // and 1- or 2-row strips already have open faces without pre-frozen vias.
        const double pw = part_bb.x1 - part_bb.x0, ph = part_bb.y1 - part_bb.y0;
        if (pw <= 1e-6 || ph <= 1e-6) continue;
        const Box core{mid.x - 0.25 * pw, mid.y - 0.25 * ph, mid.x + 0.25 * pw, mid.y + 0.25 * ph};
        bool hollow = true;
        int side_mid[4] = {0, 0, 0, 0};  // +x, -x, +y, -y pads in the middle 70% of each edge
        for (int pi : pads) {
            const Pad& pad = b_.pads[pi];
            for (const auto& c : pad.copper) {
                const Box cb = c.shape.bbox();
                if (cb.x1 >= core.x0 && cb.x0 <= core.x1 && cb.y1 >= core.y0 && cb.y0 <= core.y1) {
                    hollow = false;
                    break;
                }
            }
            if (!hollow) break;
            const Vec2 v = pad.pos - mid;
            if (v.x > 0.25 * pw && std::abs(v.y) <= 0.35 * ph) ++side_mid[0];
            else if (v.x < -0.25 * pw && std::abs(v.y) <= 0.35 * ph) ++side_mid[1];
            else if (v.y > 0.25 * ph && std::abs(v.x) <= 0.35 * pw) ++side_mid[2];
            else if (v.y < -0.25 * ph && std::abs(v.x) <= 0.35 * pw) ++side_mid[3];
        }
        if (!hollow || side_mid[0] < 3 || side_mid[1] < 3 || side_mid[2] < 3 || side_mid[3] < 3) continue;
        struct Pin { int pi, layer, ux, uy; double key; };
        std::vector<Pin> pins;
        for (int pi : pads) {
            const Pad& pad = b_.pads[pi];
            int layer = -2;  // single-layer (SMD) pads only
            for (const auto& c : pad.copper) layer = (layer == -2 || layer == c.layer) ? c.layer : -3;
            if (layer < 0 || pad.net < 0) continue;
            if (pad_place_[static_cast<std::size_t>(pi)] != PadPlace::OnBoard) continue;  // plan item 36
            const NetPlan& np = plans_[pad.net];
            if (!np.routable || np.fanout || np.via < 0) continue;
            if (opt_.escape_lanes) {
                bool already_laned = false;
                const Net& bn_chk = b_.nets[pad.net];
                for (const auto& ex : escapes_)
                    if (ex.net == pad.net && ex.k >= 0 && static_cast<std::size_t>(ex.k) < bn_chk.pads.size() &&
                        bn_chk.pads[static_cast<std::size_t>(ex.k)] == pi) {
                        already_laned = true;
                        break;
                    }
                if (already_laned) continue;
            }
            double gap = 1e300;
            for (int qi : pads)
                if (qi != pi)
                    for (const auto& a : pad.copper)
                        for (const auto& c : b_.pads[qi].copper)
                            if (c.layer == -1 || c.layer == a.layer) gap = std::min(gap, dist_shape_shape(a.shape, c.shape));
            // Escape only when a track cannot pass between adjacent pads (gap < pass) and even
            // a bare default track width does not fit in the pad-to-pad gap (gap <= w_def_).
            // Allow 1.0 um tolerance for KiCad 10.0.9 DSN 0.001 um RoundRect polygon quantization
            // (200.001 um gap on 0.50 mm pitch / 300 um pad QFPs vs 200 um w_def_, while 0.65 mm
            // PQFPs remain excluded at 250 um).
            if (gap >= pass || gap > w_def_ + 1.0) continue;
            const Vec2 v = pad.pos - mid;
            Pin pin{pi, layer, 0, 0, 0};
            if (std::abs(v.x) >= std::abs(v.y)) {
                pin.ux = v.x >= 0 ? 1 : -1;
                pin.key = pad.pos.y;
            } else {
                pin.uy = v.y >= 0 ? 1 : -1;
                pin.key = pad.pos.x;
            }
            pins.push_back(pin);
        }
        // Order along each row so alternating inward/outward stagger stays regular.
        std::stable_sort(pins.begin(), pins.end(), [](const Pin& a, const Pin& b) {
            if (a.ux != b.ux) return a.ux < b.ux;
            if (a.uy != b.uy) return a.uy < b.uy;
            return a.key < b.key;
        });
        int rank = 0;  // position within the current row
        for (std::size_t i = 0; i < pins.size(); ++i) {
            if (deadline_expired()) return;
            const Pin& pin = pins[i];
            rank = (i > 0 && pins[i - 1].ux == pin.ux && pins[i - 1].uy == pin.uy) ? rank + 1 : 0;
            const bool odd = rank % 2 == 1;
            ++fine;
            const Pad& pad = b_.pads[pin.pi];
            const int net = pad.net;
            const NetPlan& np = plans_[net];
            const Net& bn = b_.nets[net];
            const ViaPadstack& vp = b_.vias[np.via];
            Box bb;
            for (const auto& c : pad.copper) bb.add(c.shape.bbox());
            Escape e;
            e.net = net;
            e.layer = pin.layer;
            // From the pin origin, or the copper's centre for a pad offset from its origin, so
            // the stub always starts on the pad.
            auto on_copper = [&](Vec2 q) {
                for (const auto& c : pad.copper)
                    if (point_in_shape(q, c.shape)) return true;
                return false;
            };
            e.from = pad.pos;
            if (!on_copper(e.from)) e.from = {(bb.x0 + bb.x1) / 2, (bb.y0 + bb.y1) / 2};
            if (!on_copper(e.from)) {
                // A concave pad (a custom shape): the point on its copper nearest the
                // middle of its box, from a 17 x 17 sample of the box.
                const Vec2 mid_bb = e.from;
                double best = 1e300;
                for (int iy = 0; iy <= 16; ++iy)
                    for (int ix = 0; ix <= 16; ++ix) {
                        const Vec2 q{bb.x0 + (bb.x1 - bb.x0) * ix / 16.0, bb.y0 + (bb.y1 - bb.y0) * iy / 16.0};
                        if (on_copper(q) && norm(q - mid_bb) < best) {
                            best = norm(q - mid_bb);
                            e.from = q;
                        }
                    }
                if (best > 1e299) continue;  // no copper found: leave this pin to the router
            }
            e.dia = vp.diameter;
            e.drill = vp.drill;
            e.px = to_cx(e.from.x);
            e.py = to_cy(e.from.y);
            for (std::size_t k = 0; k < bn.pads.size(); ++k)
                if (bn.pads[k] == pin.pi) e.k = static_cast<int>(k);
            std::vector<double> widths{np.w};
            if (opt_.neckdown_um > 0 && np.w > w_def_ + 1e-9 && bn.min_width <= w_def_ + 1e-9) widths.push_back(w_def_);
            // A narrow stub is a neck-down, so it must stay inside the same zone the router
            // allows one in (mark_neck_zone): the pad's copper on this layer, grown by
            // neckdown_um. The stub is straight segments, so its corners inside means all of it.
            Box neck_box;
            for (const auto& c : pad.copper)
                if (c.layer == -1 || c.layer == pin.layer) neck_box.add(c.shape.bbox());
            if (!neck_box.empty()) neck_box = neck_box.inflated(opt_.neckdown_um);
            auto in_neck_zone = [&](const Escape& c) {
                if (neck_box.empty()) return false;
                for (const auto& q : c.pts)
                    if (q.x < neck_box.x0 || q.x > neck_box.x1 || q.y < neck_box.y0 || q.y > neck_box.y1) return false;
                return true;
            };
            auto stub_clear = [&](const Escape& c) {
                for (std::size_t j = 0; j + 1 < c.pts.size(); ++j)
                    if (!checker.clear(net, c.layer, false, Shape::capsule(c.pts[j], c.pts[j + 1], c.width / 2), 0)) return false;
                return true;
            };
            // Alternating inward/outward escapes on dense 4-sided hollow QFP sides:
            // odd pins prefer inward (under body), even pins prefer outward, nearest first.
            Pending pend;
            pend.order = pending.size();
            const double clr = detail::net_clearance(b_, net, opt_);
            for (int jog = 0; jog <= kEscapeJog; ++jog)
                for (int side : {odd ? -1 : 1, odd ? 1 : -1}) {
                    const int dx = pin.ux * side, dy = pin.uy * side;
                    const double reach = dx > 0 ? bb.x1 - e.from.x : dx < 0 ? e.from.x - bb.x0 : dy > 0 ? bb.y1 - e.from.y : e.from.y - bb.y0;
                    const int steps0 = detail::ceil_to_cell((reach + vp.diameter / 2 + clr) / g_);
                    for (int extra = 0; extra <= kEscapeTries; ++extra)
                        for (int turn : {1, -1}) {
                            if (jog == 0 && turn == -1) break;
                            const int straight = steps0 + extra - jog;
                            if (straight < 1 || straight + jog >= (dx ? nx_ : ny_)) continue;
                            const int sx = -dy * turn, sy = dx * turn;  // sideways
                            e.cells.clear();
                            for (int t = 1; t <= straight; ++t) e.cells.push_back({e.px + dx * t, e.py + dy * t});
                            for (int t = 1; t <= jog; ++t) e.cells.push_back({e.px + dx * (straight + t) + sx * t, e.py + dy * (straight + t) + sy * t});
                            const auto [vx, vy] = e.cells.back();
                            if (vx < 0 || vy < 0 || vx >= nx_ || vy >= ny_) continue;
                            e.to = center(vx, vy);
                            e.pts = {e.from};
                            if (jog > 0) e.pts.push_back(center(e.px + dx * straight, e.py + dy * straight));
                            e.pts.push_back(e.to);
                            for (double w : widths) {
                                e.width = w;
                                if (w < np.w - 1e-9 && !in_neck_zone(e)) continue;
                                if (stub_clear(e) && checker.clear(net, -1, true, Shape::circle(e.to, e.dia / 2), e.drill)) {
                                    pend.options.push_back(e);
                                    break;
                                }
                            }
                        }
                }
            pend.name = pad.ref + "-" + pad.pin + " (" + bn.name + ")";
            pend.part = pad.ref;
            pending.push_back(std::move(pend));
        }
    }
    const std::size_t lane_count = escapes_.size();
    // Most constrained pins choose first (deterministic tie-break via stable_sort).
    std::stable_sort(pending.begin(), pending.end(), [](const Pending& a, const Pending& b) {
        return a.options.size() < b.options.size();
    });
    std::map<std::string, std::pair<int, int>> per_part;  // part -> (placed, fine pins)
    std::vector<std::string> part_of(lane_count);          // per escape (empty for pre-committed lanes)
    for (auto& pd : pending) {
        if (deadline_expired()) return;
        bool placed = false;
        ++per_part[pd.part].second;
        for (auto& c : pd.options) {
            if (!escape_clear(c)) continue;
            escapes_.push_back(std::move(c));
            part_of.push_back(pd.part);
            ++per_part[pd.part].first;
            placed = true;
            break;
        }
        if (!placed && opt_.verbose && opt_.log) opt_.log("escape planner: no escape for " + pd.name);
    }
    // A part where most pins found no escape is better left to the router: the few
    // escapes only fence its other pins in.
    std::vector<Escape> kept;
    for (std::size_t i = 0; i < escapes_.size(); ++i) {
        if (i < lane_count) {
            kept.push_back(std::move(escapes_[i]));
            continue;
        }
        const auto [placed_n, fine_n] = per_part[part_of[i]];
        if (2 * placed_n < fine_n) continue;
        const Escape& c = escapes_[i];
        work_.fixed_wires.push_back({c.net, c.layer, c.width, c.pts});
        work_.fixed_vias.push_back({c.net, plans_[c.net].via, c.to});
        kept.push_back(std::move(escapes_[i]));
    }
    escapes_ = std::move(kept);
    const std::size_t planner_placed = escapes_.size() - lane_count;
    if (fine > 0)
        note(res, "escape planner: " + std::to_string(planner_placed) + " of " + std::to_string(fine) +
                      " fine-pitch pins given an escape via");
}

void GridRouter::add_escape_terms(Ctx& cx, Escape& e, NetPlan& p, std::vector<int>& out) {
    if (e.layer < 0 || e.layer >= nl_) return;
    if (opt_.bga_power_reserve && p.fanout && e.dia > 0 && !e.nodes.empty()) {
        // A BGA power reservation supplies its exact plane contact.
        out.push_back(e.nodes.front());
        return;
    }
    const double w = p.neck_pad[static_cast<std::size_t>(e.k)] ? w_def_ : p.w;
    std::vector<int> add;
    if (!e.cells.empty()) {
        const auto [vx, vy] = e.cells.back();
        LayerSpan via_span{0, nl_ - 1};
        bool via_span_valid = true;
        if (e.dia > 0) {
            if (p.via >= 0 && static_cast<std::size_t>(p.via) < b_.vias.size()) {
                via_span = effective_via_span(b_, b_.vias[static_cast<std::size_t>(p.via)]);
                via_span_valid = via_span.valid(nl_);
            } else if (e.is_lane) {
                via_span_valid = false;
            }
        }
        for (int l = 0; l < nl_; ++l) {
            bool layer_ok = (e.dia > 0) ? (via_span_valid && via_touches_layer(via_span, l)) : (l == e.layer);
            // Filter non-pad-layer terminals by the transition's stub limits so routing cannot
            // tap an intermediate barrel layer that would violate max_stub_layers / max_stub_um.
            if (layer_ok && e.is_lane && e.dia > 0 && l != e.layer &&
                !via_stub_limits_ok(b_, e.net, p.via, std::min(e.layer, l), std::max(e.layer, l)))
                layer_ok = false;
            if (layer_ok && exact_ok(cx, e.net, l, e.to, e.to, w)) add.push_back(static_cast<int>(idx(l, vx, vy)));
        }
    }
    const Pad& pad = b_.pads[b_.nets[e.net].pads[static_cast<std::size_t>(e.k)]];
    // The cells follow the grid, the stub runs from the pad's (maybe off-grid) copper: a cell
    // is a terminal only if its centre is on the stub's copper, so a path ending there joins it.
    auto on_poly = [](Vec2 c, const std::vector<Vec2>& pts, double pw) {
        for (std::size_t j = 0; j + 1 < pts.size(); ++j)
            if (dist_point_shape(c, Shape::capsule(pts[j], pts[j + 1], pw / 2)) <= 1e-6) return true;
        return false;
    };
    for (std::size_t t = 0; t + 1 < e.cells.size(); ++t) {
        const auto [x, y] = e.cells[t];
        const Vec2 c = center(x, y);
        bool inside = false;
        for (const auto& cs : pad.copper)
            if ((cs.layer < 0 || cs.layer == e.layer) && point_in_shape(c, cs.shape)) inside = true;
        if (!inside && on_poly(c, e.pts, e.width) && exact_ok(cx, e.net, e.layer, c, c, w))
            add.push_back(static_cast<int>(idx(e.layer, x, y)));
    }
    std::vector<int> lane_add;
    if (e.is_lane && e.lane_layer >= 0 && e.lane_layer < nl_ && e.lane_pts.size() >= 2 && e.lane_cells.size() >= 2) {
        // Expose cells strictly past the via (index 1..end, ending at the ordered exit) on lane_layer.
        for (std::size_t t = 1; t < e.lane_cells.size(); ++t) {
            const auto [x, y] = e.lane_cells[t];
            const Vec2 c = center(x, y);
            if (on_poly(c, e.lane_pts, e.width) && exact_ok(cx, e.net, e.lane_layer, c, c, w)) {
                const int node = static_cast<int>(idx(e.lane_layer, x, y));
                add.push_back(node);
                lane_add.push_back(node);
            }
        }
    }
    if (e.is_lane || add.size() + out.size() > 32) {
        std::unordered_set<int> out_seen;
        out_seen.reserve(out.size() + add.size());
        out_seen.insert(out.begin(), out.end());
        for (int n : add)
            if (out_seen.insert(n).second) {
                out.push_back(n);
                e.nodes.push_back(n);
            }
        if (!lane_add.empty()) {
            std::unordered_set<int> lane_seen;
            lane_seen.reserve(e.lane_nodes.size() + lane_add.size());
            lane_seen.insert(e.lane_nodes.begin(), e.lane_nodes.end());
            for (int n : lane_add)
                if (lane_seen.insert(n).second) e.lane_nodes.push_back(n);
        }
    } else {
        for (int n : add)
            if (std::find(out.begin(), out.end(), n) == out.end()) {
                out.push_back(n);
                e.nodes.push_back(n);
            }
        for (int n : lane_add)
            if (std::find(e.lane_nodes.begin(), e.lane_nodes.end(), n) == e.lane_nodes.end()) e.lane_nodes.push_back(n);
    }
}

void GridRouter::collect_used_escapes(RouteResult& res, int* via_escapes_out, int* used_vias_out, int* used_stubs_out,
                                      int* pad_stubs_out, std::vector<uint8_t>* used_flags,
                                      std::vector<uint8_t>* lane_via_flags) const {
    int used_vias = 0, used_stubs = 0, via_escapes = 0, pad_stubs = 0;
    if (used_flags) used_flags->assign(escapes_.size(), 0);
    if (lane_via_flags) lane_via_flags->assign(escapes_.size(), 0);
    auto trim_polyline = [&](const std::vector<Vec2>& pts, double width,
                             const std::vector<Vec2>& hits) -> std::vector<Vec2> {
        if (pts.size() < 2 || hits.empty()) return pts;
        std::size_t max_seg = 0;
        double max_t = -1.0;
        Vec2 q_max = pts.back();
        for (const Vec2& hp : hits) {
            bool matched = false;
            for (std::size_t s = 0; s + 1 < pts.size(); ++s) {
                const Vec2 a = pts[s], b = pts[s + 1];
                if (dist_point_shape(hp, Shape::capsule(a, b, width / 2)) > 1e-6) continue;
                const Vec2 ab = b - a;
                const double len2 = ab.x * ab.x + ab.y * ab.y;
                const double t = len2 > 1e-12 ? std::clamp(((hp.x - a.x) * ab.x + (hp.y - a.y) * ab.y) / len2, 0.0, 1.0) : 1.0;
                if (s > max_seg || (s == max_seg && t > max_t)) {
                    max_seg = s;
                    max_t = t;
                    q_max = {a.x + ab.x * t, a.y + ab.y * t};
                }
                matched = true;
                break;
            }
            if (!matched) return pts;
        }
        std::vector<Vec2> trimmed;
        trimmed.reserve(max_seg + 2);
        for (std::size_t s = 0; s <= max_seg; ++s) trimmed.push_back(pts[s]);
        if (norm(q_max - trimmed.back()) > 1e-6) trimmed.push_back(q_max);
        if (trimmed.size() < 2) return pts;
        for (const Vec2& hp : hits) {
            bool covered = false;
            for (std::size_t s = 0; s + 1 < trimmed.size(); ++s)
                if (dist_point_shape(hp, Shape::capsule(trimmed[s], trimmed[s + 1], width / 2)) <= 1e-6) {
                    covered = true;
                    break;
                }
            if (!covered) return pts;
        }
        return trimmed;
    };
    // Snapshot exported (post-smoothing) wire/via counts per net so each escape inspects only
    // the smoothed routed copper, independent of earlier escapes appended to the same net.
    std::vector<std::size_t> exp_wires(res.nets.size(), 0), exp_vias(res.nets.size(), 0);
    for (std::size_t ni = 0; ni < res.nets.size(); ++ni) {
        exp_wires[ni] = res.nets[ni].wires.size();
        exp_vias[ni] = res.nets[ni].vias.size();
    }
    auto via_spans_layer = [&](int ps, int layer) -> bool {
        if (layer < 0 || layer >= nl_) return false;
        if (ps < 0 || static_cast<std::size_t>(ps) >= b_.vias.size()) return false;
        const LayerSpan span = effective_via_span(b_, b_.vias[static_cast<std::size_t>(ps)]);
        return span.valid(nl_) && via_touches_layer(span, layer);
    };
    // Does the final post-smoothing copper in `nr` (prior to emitting escapes) touch `poly` on `layer`?
    auto touches_final_copper = [&](const NetRoute& nr, std::size_t nw, std::size_t nv, int layer,
                                    const std::vector<Vec2>& poly, double poly_w) {
        for (std::size_t s = 0; s + 1 < poly.size(); ++s) {
            const Shape ps = Shape::capsule(poly[s], poly[s + 1], poly_w * 0.5);
            for (std::size_t wi = 0; wi < nw; ++wi) {
                const auto& w = nr.wires[wi];
                if (w.layer != layer) continue;
                for (std::size_t k = 0; k + 1 < w.pts.size(); ++k)
                    if (shapes_connect(ps, Shape::capsule(w.pts[k], w.pts[k + 1], w.width * 0.5))) return true;
            }
            for (std::size_t vi = 0; vi < nv; ++vi) {
                const auto& v = nr.vias[vi];
                if (via_spans_layer(v.padstack, layer) &&
                    shapes_connect(ps, Shape::circle(v.pos, b_.vias[static_cast<std::size_t>(v.padstack)].diameter * 0.5)))
                    return true;
            }
        }
        return false;
    };
    std::vector<detail::LaneCopper> lanes;
    for (std::size_t ei = 0; ei < escapes_.size(); ++ei) {
        const auto& e = escapes_[ei];
        if (!e.is_lane && e.dia > 0) ++via_escapes;
        if (e.nodes.empty() || states_[e.net].routed == 0) continue;
        bool used_same = false, used_other = false, used_lane = false;
        int other_min = nl_, other_max = -1;
        std::vector<Vec2> same_hits;
        std::unordered_set<int> node_set, lane_node_set;
        if (e.is_lane) {
            node_set.insert(e.nodes.begin(), e.nodes.end());
            lane_node_set.insert(e.lane_nodes.begin(), e.lane_nodes.end());
        }
        auto in_nodes = [&](int n) {
            return e.is_lane ? (node_set.find(n) != node_set.end())
                             : (std::find(e.nodes.begin(), e.nodes.end(), n) != e.nodes.end());
        };
        auto in_lane_nodes = [&](int n) {
            return e.is_lane && !lane_node_set.empty() && (lane_node_set.find(n) != lane_node_set.end());
        };
        auto mark_hit = [&](int n) {
            if (in_lane_nodes(n)) {
                used_lane = true;
            } else if (node_l(n) != e.layer) {
                used_other = true;
                other_min = std::min(other_min, node_l(n));
                other_max = std::max(other_max, node_l(n));
            } else {
                used_same = true;
                same_hits.push_back(center(node_x(n), node_y(n)));
            }
        };
        // Any node of a path, not only its ends: a path between two other pads that runs
        // through the escape's terminals is how the tree reached this pad.
        for (const auto& c : states_[e.net].conns) {
            for (int n : c.nodes)
                if (in_nodes(n)) mark_hit(n);
            if (!e.is_lane && used_other) break;
        }
        // A pad of the net whose terminals overlap the escape (say a bottom-layer pad
        // under its via) was joined to it without a path: the escape is that connection.
        const NetPlan& p = plans_[e.net];
        const auto& terms = p.terms;
        for (std::size_t j = 0; j < terms.size() && (e.is_lane || !used_other); ++j) {
            if (static_cast<int>(j) == e.k) continue;
            // A pad joined to this one by existing copper needs no escape between them, and a
            // group's first pad holds its mates' terminals, this pad's escape included.
            if (p.group.size() == terms.size() && p.group[j] >= 0 && p.rep[j] == p.rep[static_cast<std::size_t>(e.k)])
                continue;
            for (int n : terms[j])
                if (in_nodes(n)) mark_hit(n);
        }
        // For directional escape lanes that were actually used by the routed net, also incorporate
        // the final post-smoothing copper in `res.nets[e.net]` so pull-tight shifting a
        // contact along a lane never disconnects it (without spuriously marking unused escapes).
        const NetRoute& nr_now = res.nets[e.net];
        const std::size_t nw = exp_wires[static_cast<std::size_t>(e.net)];
        const std::size_t nv = exp_vias[static_cast<std::size_t>(e.net)];
        if (e.is_lane && (used_same || used_other || used_lane)) {
            if (e.lane_layer >= 0 && touches_final_copper(nr_now, nw, nv, e.lane_layer, e.lane_pts, e.width)) used_lane = true;
            if (touches_final_copper(nr_now, nw, nv, e.layer, e.pts, e.width)) used_same = true;
            if (e.dia > 0) {
                const Shape vs = Shape::circle(e.to, e.dia * 0.5);
                for (std::size_t wi = 0; wi < nw; ++wi) {
                    const auto& w = nr_now.wires[wi];
                    if (w.layer == e.layer || !via_spans_layer(plans_[e.net].via, w.layer)) continue;
                    for (std::size_t k = 0; k + 1 < w.pts.size(); ++k)
                        if (shapes_connect(vs, Shape::capsule(w.pts[k], w.pts[k + 1], w.width * 0.5))) {
                            used_other = true;
                            other_min = std::min(other_min, w.layer);
                            other_max = std::max(other_max, w.layer);
                        }
                }
            }
        }
        bool used = used_same || used_other || used_lane;
        if (!used) continue;
        if (e.is_lane) {
            // Emit whole pieces here. trim_lane_copper() cuts them when the copper of every escape
            // is there: two lanes of one net can touch each other.
            NetRoute& nr = res.nets[e.net];
            detail::LaneCopper lc;
            lc.escape = ei;
            lc.net = e.net;
            lc.pad = e.k;
            lc.layer = e.layer;
            const bool lane_piece = used_lane && e.lane_layer >= 0 && e.lane_pts.size() >= 2;
            bool via = false;
            if (e.dia > 0 && (lane_piece || used_other)) {
                // Never emit a via that violates the stub limits, for example when smoothing
                // touched an intermediate layer.
                const int lane_l = lane_piece ? e.lane_layer : e.layer;
                via = via_stub_limits_ok(b_, e.net, plans_[e.net].via, std::min({e.layer, lane_l, other_min}),
                                         std::max({e.layer, lane_l, other_max}));
                used = via || used_same;
            }
            if (used) {
                lc.stub = static_cast<int>(nr.wires.size());
                nr.wires.push_back({e.layer, e.width, e.pts});
                if (via) {
                    lc.via = static_cast<int>(nr.vias.size());
                    nr.vias.push_back({plans_[e.net].via, e.to});
                    if (lane_piece) {
                        lc.lane = static_cast<int>(nr.wires.size());
                        nr.wires.push_back({e.lane_layer, e.width, e.lane_pts});
                    }
                }
                lanes.push_back(lc);
            }
        } else {
            if (used_flags) (*used_flags)[ei] = 1;
            if (e.dia > 0 && used_other) {
                ++used_vias;
                res.nets[e.net].wires.push_back({e.layer, e.width, e.pts});
                res.nets[e.net].vias.push_back({plans_[e.net].via, e.to});
            } else if (e.dia > 0) {
                // Only the pad's own layer touched this escape: emit the (trimmed) copper stub
                // without a dead-end via.
                ++used_stubs;
                res.nets[e.net].wires.push_back({e.layer, e.width, trim_polyline(e.pts, e.width, same_hits)});
            } else {
                ++pad_stubs;
                res.nets[e.net].wires.push_back({e.layer, e.width, e.pts});
            }
        }
    }
    detail::trim_lane_copper(b_, base_wires_, base_vias_, res, lanes);
    for (const auto& lc : lanes) {
        if (used_flags) (*used_flags)[lc.escape] = lc.used ? 1 : 0;
        if (lane_via_flags) (*lane_via_flags)[lc.escape] = lc.via_used ? 1 : 0;
    }
    if (via_escapes_out) *via_escapes_out = via_escapes;
    if (used_vias_out) *used_vias_out = used_vias;
    if (used_stubs_out) *used_stubs_out = used_stubs;
    if (pad_stubs_out) *pad_stubs_out = pad_stubs;
}

void GridRouter::finish_escapes(RouteResult& res) {
    if (opt_.escape_lanes && !opt_.escape_planner) phase("finish escapes");
    int via_escapes = 0, used_vias = 0, used_stubs = 0, pad_stubs = 0;
    std::vector<uint8_t> used_flags, lane_via_flags;
    collect_used_escapes(res, &via_escapes, &used_vias, &used_stubs, &pad_stubs, &used_flags, &lane_via_flags);
    for (std::size_t i = 0; i < escapes_.size(); ++i) {
        escapes_[i].used = used_flags[i] != 0;
        escapes_[i].lane_used_via = lane_via_flags[i] != 0;
    }
    work_.fixed_wires.resize(base_wires_);
    work_.fixed_vias.resize(base_vias_);
    if (raw_opt_.pad_vias || raw_opt_.pad_via_config.enabled) finish_pad_via_arrays(res);
    if (via_escapes) {
        std::string msg = "escape planner: " + std::to_string(used_vias + used_stubs) + " escapes used";
        if (used_stubs > 0)
            msg += " (" + std::to_string(used_vias) + " vias, " + std::to_string(used_stubs) + " same-layer stubs)";
        note(res, msg);
    }
    if (pad_stubs) note(res, "off-grid pad access stubs used: " + std::to_string(pad_stubs));
}

void GridRouter::finalize_escape_lanes_report(RouteResult& res) {
    if (!res.escape_lanes.enabled) return;
    res.escape_lanes.pads_used = 0;
    res.escape_lanes.escape_vias_used = 0;
    for (auto& r : res.escape_lanes.regions) {
        r.pads_used = 0;
        r.escape_vias_used = 0;
    }
    for (const auto& e : escapes_) {
        if (!e.is_lane || !e.used) continue;
        // Verifier rollback clears all newly routed wires and vias for dropped nets; only count
        // lanes whose net still carries surviving routed copper.
        const NetRoute& nr = res.nets[static_cast<std::size_t>(e.net)];
        if (nr.wires.empty() && nr.vias.empty()) continue;
        ++res.escape_lanes.pads_used;
        if (e.lane_used_via) ++res.escape_lanes.escape_vias_used;
        for (auto& r : res.escape_lanes.regions) {
            if (r.ref == e.lane_part) {
                ++r.pads_used;
                if (e.lane_used_via) ++r.escape_vias_used;
                break;
            }
        }
    }
    if (res.escape_lanes.pads_escaped > 0) {
        note(res, "escape lanes: " + std::to_string(res.escape_lanes.pads_used) + " of " +
                      std::to_string(res.escape_lanes.pads_escaped) + " lanes used (" +
                      std::to_string(res.escape_lanes.escape_vias_used) + " vias)");
    }
}

void GridRouter::plan_qfn_underpad_escapes(RouteResult& res) {
    if (nl_ < 2 || out_of_time()) return;
    const detail::StaticChecker checker(b_, opt_);
    std::map<std::string, std::vector<int>> parts;
    for (std::size_t i = 0; i < b_.pads.size(); ++i) parts[b_.pads[i].ref].push_back(static_cast<int>(i));

    const double pass = w_def_ + 2.0 * (c_def_ + sx_);
    struct QfnPending {
        std::size_t order = 0;
        std::string part;
        std::string name;
        bool interior = false;
        std::vector<Escape> options;
    };
    std::vector<QfnPending> pending;
    int candidates_checked = 0;

    for (const auto& [ref, pads] : parts) {
        if (deadline_expired()) return;
        if (pads.size() < 6) continue;
        Box part_bb;
        Vec2 mid{0.0, 0.0};
        int smd_count = 0;
        for (int pi : pads) {
            const Pad& pad = b_.pads[static_cast<std::size_t>(pi)];
            part_bb.add(pad.pos);
            mid = mid + pad.pos;
            int layer = -2;
            for (const auto& c : pad.copper) layer = (layer == -2 || layer == c.layer) ? c.layer : -3;
            if (layer >= 0) ++smd_count;
        }
        if (smd_count < 6) continue;
        mid = mid * (1.0 / static_cast<double>(pads.size()));
        const double pw = part_bb.x1 - part_bb.x0;
        const double ph = part_bb.y1 - part_bb.y0;
        if (pw <= 1e-6 || ph <= 1e-6) continue;

        // Classify perimeter vs interior SMD pins on this package.
        struct QfnPin {
            int pi = -1;
            int layer = 0;
            int ux = 0, uy = 0;
            bool interior = false;
            double key = 0.0;
        };
        std::vector<QfnPin> pins;
        int side_counts[4] = {0, 0, 0, 0};
        int interior_routable = 0;
        for (int pi : pads) {
            const Pad& pad = b_.pads[static_cast<std::size_t>(pi)];
            int layer = -2;
            for (const auto& c : pad.copper) layer = (layer == -2 || layer == c.layer) ? c.layer : -3;
            if (layer < 0 || pad.net < 0) continue;
            if (pad_place_[static_cast<std::size_t>(pi)] != PadPlace::OnBoard) continue;
            const NetPlan& np = plans_[static_cast<std::size_t>(pad.net)];
            if (!np.routable || np.fanout || np.via < 0) continue;

            // Skip if already given an escape lane.
            bool already_escaped = false;
            const Net& bn_chk = b_.nets[static_cast<std::size_t>(pad.net)];
            for (const auto& ex : escapes_) {
                if (ex.net == pad.net && ex.k >= 0 && static_cast<std::size_t>(ex.k) < bn_chk.pads.size() &&
                    bn_chk.pads[static_cast<std::size_t>(ex.k)] == pi) {
                    already_escaped = true;
                    break;
                }
            }
            if (already_escaped) continue;

            // Distance from outer perimeter of package pad centers.
            const double dx_edge = std::min(pad.pos.x - part_bb.x0, part_bb.x1 - pad.pos.x);
            const double dy_edge = std::min(pad.pos.y - part_bb.y0, part_bb.y1 - pad.pos.y);
            const bool is_interior = (dx_edge > 0.15 * pw && dy_edge > 0.15 * ph);

            // Check nearest same-layer neighbor gap on this package.
            double gap = 1e300;
            for (int qi : pads) {
                if (qi == pi) continue;
                for (const auto& a : pad.copper) {
                    for (const auto& c : b_.pads[static_cast<std::size_t>(qi)].copper) {
                        if (c.layer == -1 || c.layer == a.layer) {
                            gap = std::min(gap, dist_shape_shape(a.shape, c.shape));
                        }
                    }
                }
            }
            // Escape interior pads unconditionally and perimeter pads when tight/paired.
            if (!is_interior && gap >= 1.5 * pass) continue;

            QfnPin qp;
            qp.pi = pi;
            qp.layer = layer;
            qp.interior = is_interior;
            const Vec2 v = pad.pos - mid;
            if (std::abs(v.x) >= std::abs(v.y)) {
                qp.ux = v.x >= 0.0 ? 1 : -1;
                qp.key = pad.pos.y;
                if (!is_interior) ++side_counts[qp.ux > 0 ? 0 : 1];
            } else {
                qp.uy = v.y >= 0.0 ? 1 : -1;
                qp.key = pad.pos.x;
                if (!is_interior) ++side_counts[qp.uy > 0 ? 2 : 3];
            }
            if (is_interior) ++interior_routable;
            pins.push_back(qp);
        }
        const int active_sides = (side_counts[0] >= 2) + (side_counts[1] >= 2) + (side_counts[2] >= 2) + (side_counts[3] >= 2);
        if (pins.empty() || (active_sides < 2 && interior_routable == 0)) continue;

        std::stable_sort(pins.begin(), pins.end(), [](const QfnPin& a, const QfnPin& b) {
            if (a.interior != b.interior) return a.interior > b.interior;  // interior pins first
            if (a.ux != b.ux) return a.ux < b.ux;
            if (a.uy != b.uy) return a.uy < b.uy;
            return a.key < b.key;
        });

        int rank = 0;
        for (std::size_t i = 0; i < pins.size(); ++i) {
            if (out_of_time()) break;
            const QfnPin& pin = pins[i];
            rank = (i > 0 && pins[i - 1].interior == pin.interior && pins[i - 1].ux == pin.ux &&
                    pins[i - 1].uy == pin.uy)
                       ? (rank + 1)
                       : 0;
            const bool odd = (rank % 2 == 1);
            ++candidates_checked;

            const Pad& pad = b_.pads[static_cast<std::size_t>(pin.pi)];
            const int net = pad.net;
            const NetPlan& np = plans_[static_cast<std::size_t>(net)];
            const Net& bn = b_.nets[static_cast<std::size_t>(net)];
            const ViaPadstack& vp = b_.vias[static_cast<std::size_t>(np.via)];
            // Respect ViaSpanRules drill-pair, span, and stub-span legality before planning an escape via.
            const LayerSpan raw_span = resolve_via_span(b_, vp);
            const LayerSpan eff_span = effective_via_span(b_, vp);
            if (!raw_span.valid(nl_) || raw_span.from == raw_span.to || !eff_span.valid(nl_) ||
                !via_touches_layer(eff_span, pin.layer))
                continue;
            if (b_.via_span_rules.enabled()) {
                const DrillPairRule* matched = match_drill_pair(b_.via_span_rules, vp.kind, raw_span, bn.class_name, nl_);
                if (b_.via_span_rules.enforce_drill_pairs && !matched) continue;
                bool any_other_layer_ok = false;
                for (int l = 0; l < nl_; ++l) {
                    if (l == pin.layer || !via_touches_layer(eff_span, l)) continue;
                    if (via_stub_limits_ok(b_, net, np.via, std::min(pin.layer, l), std::max(pin.layer, l))) {
                        any_other_layer_ok = true;
                        break;
                    }
                }
                if (!any_other_layer_ok) continue;
            }
            auto via_in_pad_ok = [&](Vec2 via_pos) -> bool {
                if (!b_.via_span_rules.via_in_pad.active()) return true;
                const double drill_r = vp.drill > 0.0 ? vp.drill * 0.5 : 0.0;
                const double via_r = vp.diameter * 0.5;
                constexpr double kTol = 1e-3;
                for (int spi : bn.pads) {
                    const Pad& sp = b_.pads[static_cast<std::size_t>(spi)];
                    int first_l = -2;
                    bool multi = false;
                    for (const auto& cs : sp.copper) {
                        if (cs.layer < 0 || (first_l != -2 && first_l != cs.layer)) {
                            multi = true;
                            break;
                        }
                        first_l = cs.layer;
                    }
                    bool hits = false;
                    for (const auto& cs : sp.copper) {
                        const LayerSpan pspan =
                            cs.layer < 0 ? LayerSpan{0, std::max(0, nl_ - 1)} : LayerSpan{cs.layer, cs.layer};
                        if (!spans_overlap(eff_span, pspan)) continue;
                        if (dist_point_shape(via_pos, cs.shape) < drill_r + kTol ||
                            (multi && dist_point_shape(via_pos, cs.shape) < via_r + kTol)) {
                            hits = true;
                            break;
                        }
                    }
                    if (!hits) continue;
                    const ViaInPadDecision dec =
                        evaluate_via_in_pad(b_, sp, net, multi, vp.plugged_or_capped, b_.via_span_rules.via_in_pad);
                    if (!dec.allowed) return false;
                }
                return true;
            };

            Box bb;
            for (const auto& c : pad.copper) bb.add(c.shape.bbox());
            auto on_copper = [&](Vec2 q) {
                for (const auto& c : pad.copper)
                    if (point_in_shape(q, c.shape)) return true;
                return false;
            };
            Escape base_e;
            base_e.net = net;
            base_e.layer = pin.layer;
            base_e.from = pad.pos;
            if (!on_copper(base_e.from)) base_e.from = {(bb.x0 + bb.x1) * 0.5, (bb.y0 + bb.y1) * 0.5};
            if (!on_copper(base_e.from)) continue;
            base_e.dia = vp.diameter;
            base_e.drill = vp.drill;
            base_e.px = to_cx(base_e.from.x);
            base_e.py = to_cy(base_e.from.y);
            for (std::size_t k = 0; k < bn.pads.size(); ++k) {
                if (bn.pads[k] == pin.pi) {
                    base_e.k = static_cast<int>(k);
                    break;
                }
            }
            if (base_e.k < 0) continue;

            std::vector<double> widths{np.w};
            if (opt_.neckdown_um > 0.0 && np.w > w_def_ + 1e-9 && bn.min_width <= w_def_ + 1e-9) {
                widths.push_back(w_def_);
            }
            Box neck_box;
            for (const auto& c : pad.copper) {
                if (c.layer == -1 || c.layer == pin.layer) neck_box.add(c.shape.bbox());
            }
            if (!neck_box.empty()) neck_box = neck_box.inflated(opt_.neckdown_um);
            auto in_neck_zone = [&](const Escape& c) {
                if (neck_box.empty()) return false;
                for (const auto& q : c.pts) {
                    if (q.x < neck_box.x0 || q.x > neck_box.x1 || q.y < neck_box.y0 || q.y > neck_box.y1) return false;
                }
                return true;
            };
            auto stub_clear = [&](const Escape& c) {
                for (std::size_t j = 0; j + 1 < c.pts.size(); ++j) {
                    if (!checker.clear(net, c.layer, false, Shape::capsule(c.pts[j], c.pts[j + 1], c.width * 0.5), 0))
                        return false;
                }
                return true;
            };

            QfnPending pend;
            pend.order = pending.size();
            pend.part = pad.ref;
            pend.name = pad.ref + "-" + pad.pin + " (" + bn.name + ")";
            pend.interior = pin.interior;
            const double clr = detail::net_clearance(b_, net, opt_);

            // Candidate escape directions:
            // - Perimeter pins: odd pins try inward (under-pad channel) first then outward;
            //   even pins try outward first then inward (paired-channel alternating fanout).
            // - Interior pins: try all 4 cardinal + 4 diagonal directions ordered toward nearest edge first.
            std::vector<std::pair<int, int>> dirs;
            if (pin.interior) {
                const int d0x = pin.ux != 0 ? pin.ux : (pad.pos.x >= mid.x ? 1 : -1);
                const int d0y = pin.uy != 0 ? pin.uy : (pad.pos.y >= mid.y ? 1 : -1);
                dirs = {{d0x, d0y}, {d0x, 0}, {0, d0y}, {-d0x, d0y}, {d0x, -d0y}, {-d0x, 0}, {0, -d0y}, {-d0x, -d0y}};
            } else {
                const int first_side = odd ? -1 : 1;
                const int second_side = -first_side;
                dirs = {{pin.ux * first_side, pin.uy * first_side}, {pin.ux * second_side, pin.uy * second_side}};
            }

            for (const auto& [dx, dy] : dirs) {
                if (dx == 0 && dy == 0) continue;
                const bool diag = (dx != 0 && dy != 0);
                const double step_um = diag ? (g_ * kSqrt2) : g_;
                const double reach = std::max(
                    (dx > 0 ? bb.x1 - base_e.from.x : (dx < 0 ? base_e.from.x - bb.x0 : 0.0)),
                    (dy > 0 ? bb.y1 - base_e.from.y : (dy < 0 ? base_e.from.y - bb.y0 : 0.0)));
                const int steps0 = std::max(1, detail::ceil_to_cell((reach + vp.diameter * 0.5 + clr) / step_um));
                const int max_jog = diag ? 0 : kEscapeJog;
                for (int jog = 0; jog <= max_jog; ++jog) {
                    for (int extra = 0; extra <= kEscapeTries + 4; ++extra) {
                        for (int turn : {1, -1}) {
                            if (jog == 0 && turn == -1) break;
                            const int straight = steps0 + extra - jog;
                            if (straight < 1) continue;
                            const int sx = -dy * turn;
                            const int sy = dx * turn;
                            Escape e = base_e;
                            e.cells.clear();
                            bool in_bounds = true;
                            for (int t = 1; t <= straight; ++t) {
                                const int cx = e.px + dx * t;
                                const int cy = e.py + dy * t;
                                if (cx < 0 || cy < 0 || cx >= nx_ || cy >= ny_) {
                                    in_bounds = false;
                                    break;
                                }
                                e.cells.push_back({cx, cy});
                            }
                            if (!in_bounds) continue;
                            for (int t = 1; t <= jog; ++t) {
                                const int cx = e.px + dx * (straight + t) + sx * t;
                                const int cy = e.py + dy * (straight + t) + sy * t;
                                if (cx < 0 || cy < 0 || cx >= nx_ || cy >= ny_) {
                                    in_bounds = false;
                                    break;
                                }
                                e.cells.push_back({cx, cy});
                            }
                            if (!in_bounds || e.cells.empty()) continue;
                            const auto [vx, vy] = e.cells.back();
                            e.to = center(vx, vy);
                            e.pts = {e.from};
                            if (jog > 0) e.pts.push_back(center(e.px + dx * straight, e.py + dy * straight));
                            e.pts.push_back(e.to);
                            for (double w : widths) {
                                e.width = w;
                                if (w < np.w - 1e-9 && !in_neck_zone(e)) continue;
                                if (stub_clear(e) && via_in_pad_ok(e.to) &&
                                    checker.clear(net, -1, true, Shape::circle(e.to, e.dia * 0.5), e.drill)) {
                                    pend.options.push_back(std::move(e));
                                    break;
                                }
                            }
                        }
                    }
                }
            }
            if (!pend.options.empty()) pending.push_back(std::move(pend));
        }
    }

    // Most constrained pins choose first (interior pins prioritized on ties).
    std::stable_sort(pending.begin(), pending.end(), [](const QfnPending& a, const QfnPending& b) {
        if (a.interior != b.interior) return a.interior > b.interior;
        if (a.options.size() != b.options.size()) return a.options.size() < b.options.size();
        return a.order < b.order;
    });

    int placed = 0;
    for (auto& pd : pending) {
        if (out_of_time()) break;
        for (auto& c : pd.options) {
            if (!escape_clear(c)) continue;
            work_.fixed_wires.push_back({c.net, c.layer, c.width, c.pts});
            work_.fixed_vias.push_back({c.net, plans_[static_cast<std::size_t>(c.net)].via, c.to});
            escapes_.push_back(std::move(c));
            ++placed;
            break;
        }
    }
    if (candidates_checked > 0) {
        note(res, "qfn underpad escape: " + std::to_string(placed) + " of " + std::to_string(candidates_checked) +
                      " pin(s) given an under-pad/paired escape via");
    }
}

}  // namespace kr::grid_router

namespace kr::detail {

void trim_lane_copper(const Board& b, std::size_t own_wires, std::size_t own_vias, RouteResult& res,
                      std::vector<LaneCopper>& lanes) {
    struct Contact {
        LayerSpan span;
        LaneContact copper;
    };
    auto on_layer = [](int layer) { return layer < 0 ? LayerSpan{-1, -1} : LayerSpan{layer, layer}; };
    auto on_track = [](const LaneContact& c, const std::vector<Vec2>& pts, double width) {
        for (std::size_t k = 0; k + 1 < pts.size(); ++k)
            if (c.touches(Shape::capsule(pts[k], pts[k + 1], width / 2))) return true;
        return false;
    };
    // A touch is enough to protect copper, but only an overlap proves it can be removed.
    constexpr double kGraze = 0.2;  // um, above the rounding of a session
    auto overlaps = [](const LaneContact& c, const Shape& s) {
        // Inset the round side of the contact. A zero gap between polygons does not
        // prove an overlap, so keep the copper when neither side can be inset.
        if (s.kind != Shape::Kind::Polygon && s.holes.empty()) {
            Shape inner = s;
            inner.r -= kGraze;
            return inner.r > 0 && c.touches(inner);
        }
        if (!c.track.empty()) {
            for (std::size_t i = 1; i < c.track.size(); ++i)
                if (segment_closer_than(c.track[i - 1], c.track[i], s, c.radius - kGraze)) return true;
            return false;
        }
        if (c.shape.kind == Shape::Kind::Polygon || !c.shape.holes.empty()) return false;
        Shape inner = c.shape;
        inner.r -= kGraze;
        return inner.r > 0 && dist_shape_shape(inner, s) <= 1e-6;
    };
    const int layers = static_cast<int>(b.layers.size());
    std::vector<std::pair<int, std::size_t>> no_vias;  // net and index of the vias to remove
    for (LaneCopper& lc : lanes) {
        NetRoute& nr = res.nets[static_cast<std::size_t>(lc.net)];
        // All the copper of the net but this escape and its own pad.
        std::vector<Contact> contacts;
        std::vector<Shape> own_pad;
        auto add_wire = [&](int layer, double width, const std::vector<Vec2>& pts) {
            if (pts.size() >= 2) contacts.push_back({on_layer(layer), {pts, width / 2, {}}});
        };
        const auto& net_pads = b.nets[static_cast<std::size_t>(lc.net)].pads;
        for (std::size_t k = 0; k < net_pads.size(); ++k)
            for (const auto& cs : b.pads[static_cast<std::size_t>(net_pads[k])].copper) {
                if (static_cast<int>(k) != lc.pad) contacts.push_back({on_layer(cs.layer), {{}, 0, cs.shape}});
                else if (cs.layer < 0 || cs.layer == lc.layer) own_pad.push_back(cs.shape);
            }
        for (std::size_t i = 0; i < nr.wires.size(); ++i)
            if (static_cast<int>(i) != lc.stub && static_cast<int>(i) != lc.lane)
                add_wire(nr.wires[i].layer, nr.wires[i].width, nr.wires[i].pts);
        for (std::size_t i = 0; i < nr.vias.size(); ++i) {
            if (static_cast<int>(i) == lc.via || std::count(no_vias.begin(), no_vias.end(), std::pair{lc.net, i})) continue;
            const ViaPadstack& vp = b.vias[static_cast<std::size_t>(nr.vias[i].padstack)];
            contacts.push_back({effective_via_span(b, vp), {{}, 0, Shape::circle(nr.vias[i].pos, vp.diameter / 2)}});
        }
        for (std::size_t i = 0; i < own_wires; ++i) {
            const FixedWire& w = b.fixed_wires[i];
            if (w.net == lc.net) add_wire(w.layer, w.width, w.pts);
        }
        for (std::size_t i = 0; i < own_vias; ++i) {
            const FixedVia& v = b.fixed_vias[i];
            if (v.net != lc.net) continue;
            const ViaPadstack& vp = b.vias[static_cast<std::size_t>(v.padstack)];
            contacts.push_back({effective_via_span(b, v),
                                {{}, 0, Shape::circle(v.pos, vp.diameter / 2)}});
        }
        for (const auto& pl : b.planes)
            if (pl.net == lc.net) contacts.push_back({on_layer(pl.layer), {{}, 0, Shape::polygon(pl.outline, pl.windows)}});

        // Copper that only meets the edge of the lane is a contact here, but KiCad needs an overlap: a lane
        // that ends there has an unconnected end. Such a contact needs no lane if it also reaches this
        // escape or its pad through other copper of the net.
        auto overlaps_escape = [&](const Contact& c) {
            for (int i : {lc.stub, lc.lane}) {
                if (i < 0) continue;
                const RoutedWire& w = nr.wires[static_cast<std::size_t>(i)];
                if (spans_overlap(c.span, on_layer(w.layer)) && on_track(c.copper, w.pts, w.width - 2 * kGraze)) return true;
            }
            if (lc.via >= 0) {
                const RoutedVia& v = nr.vias[static_cast<std::size_t>(lc.via)];
                const ViaPadstack& vp = b.vias[static_cast<std::size_t>(v.padstack)];
                if (spans_overlap(c.span, effective_via_span(b, vp)) && c.copper.touches(Shape::circle(v.pos, vp.diameter / 2 - kGraze)))
                    return true;
            }
            return spans_overlap(c.span, on_layer(lc.layer)) &&
                   std::any_of(own_pad.begin(), own_pad.end(), [&](const Shape& p) { return overlaps(c.copper, p); });
        };
        auto joined = [&](const Contact& x, const Contact& y) {
            if (!spans_overlap(x.span, y.span)) return false;
            if (y.copper.track.empty()) return overlaps(x.copper, y.copper.shape);
            return on_track(x.copper, y.copper.track, 2 * (y.copper.radius - kGraze));
        };
        auto has_other_way = [&](std::size_t from) {
            std::vector<uint8_t> seen(contacts.size(), 0);
            std::vector<std::size_t> open = {from};
            seen[from] = 1;
            while (!open.empty()) {
                const std::size_t i = open.back();
                open.pop_back();
                if (overlaps_escape(contacts[i])) return true;
                for (std::size_t j = 0; j < contacts.size(); ++j)
                    if (!seen[j] && joined(contacts[i], contacts[j])) {
                        seen[j] = 1;
                        open.push_back(j);
                    }
            }
            return false;
        };

        // Cut one piece. `root` is the copper at its start. False if the piece has no use.
        auto cut = [&](int wire, const std::vector<Shape>& root) {
            RoutedWire& w = nr.wires[static_cast<std::size_t>(wire)];
            std::vector<LaneContact> near;
            for (std::size_t i = 0; i < contacts.size(); ++i) {
                const Contact& c = contacts[i];
                if (!spans_overlap(c.span, on_layer(w.layer)) || !on_track(c.copper, w.pts, w.width)) continue;
                if (overlaps_escape(c) || !has_other_way(i)) near.push_back(c.copper);
            }
            std::vector<Vec2> kept = trim_lane_tail(w.pts, w.width, near);
            if (kept.size() >= 2) {
                w.pts = std::move(kept);
                return true;
            }
            // Nothing needs copper past the start. Remove the piece only if its start copper holds
            // each contact.
            for (const auto& c : near)
                if (std::none_of(root.begin(), root.end(), [&](const Shape& r) { return overlaps(c, r); }))
                    return true;
            return false;
        };

        bool need_via = false;
        if (lc.via >= 0) {
            const RoutedVia& via = nr.vias[static_cast<std::size_t>(lc.via)];
            const RoutedWire& stub = nr.wires[static_cast<std::size_t>(lc.stub)];
            const ViaPadstack& vp = b.vias[static_cast<std::size_t>(via.padstack)];
            const LayerSpan span = effective_via_span(b, vp);
            const Shape barrel = Shape::circle(via.pos, vp.diameter / 2);
            int lo = lc.layer, hi = lc.layer;  // the layers that the via joins without its lane
            for (const Contact& c : contacts) {
                if (!c.copper.touches(barrel)) continue;
                for (int l = 0; l < layers; ++l) {
                    if (!via_touches_layer(span, l) || !spans_overlap(c.span, on_layer(l))) continue;
                    // On the pad's layer, the stub usually holds the contact without the via.
                    need_via = need_via || l != lc.layer || !on_track(c.copper, stub.pts, stub.width - 2 * kGraze);
                    lo = std::min(lo, l);
                    hi = std::max(hi, l);
                }
            }
            if (lc.lane >= 0) {
                // Without its lane, the via can have a longer stub than the rules permit: keep the lane then.
                if (cut(lc.lane, {barrel}) || (need_via && !grid_router::via_stub_limits_ok(b, lc.net, via.padstack, lo, hi)))
                    need_via = true;
                else
                    nr.wires[static_cast<std::size_t>(lc.lane)].pts.clear();
            }
            if (!need_via) {
                no_vias.push_back({lc.net, static_cast<std::size_t>(lc.via)});
            }
        }
        lc.via_used = need_via;
        // The stub is the way to the via. Without the via it is a track like the lane.
        if (!need_via && !cut(lc.stub, own_pad)) {
            nr.wires[static_cast<std::size_t>(lc.stub)].pts.clear();
            lc.used = false;
        }
    }
    for (const LaneCopper& lc : lanes)
        std::erase_if(res.nets[static_cast<std::size_t>(lc.net)].wires,
                      [](const RoutedWire& w) { return w.pts.empty(); });
    std::sort(no_vias.begin(), no_vias.end(), std::greater<>());
    for (const auto& [net, i] : no_vias) {
        auto& vias = res.nets[static_cast<std::size_t>(net)].vias;
        vias.erase(vias.begin() + static_cast<std::ptrdiff_t>(i));
    }
}

}  // namespace kr::detail
