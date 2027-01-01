// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/topological_sketch_router.hpp"

#include <algorithm>
#include <cmath>
#include <future>
#include <limits>
#include <stdexcept>
#include <utility>

#include "kr/copper_connected.hpp"
#include "kr/exact_geometry.hpp"
#include "kr/route_tidy.hpp"
#include "obstacles.hpp"

namespace kr {
namespace {
using Nm = std::int64_t;
using Path = std::vector<Vec2>;
using Kind = detail::StaticItem::Kind;

Nm nm(double um) {
    return std::llround(um * 1000);
}
Vec2 snap(Vec2 a) {
    return {nm(a.x) / 1000., nm(a.y) / 1000.};
}
Vec2 normal(Vec2 v) {
    return Vec2{-v.y, v.x} * (1 / norm(v));
}

}  // namespace

// Iterative Douglas-Peucker, breaking equal deviations in input order.
Path simplify_trunk(const Path& points, double tolerance) {
    if (points.size() < 2) return {};
    std::vector<std::pair<std::size_t, std::size_t>> pending{{0, points.size() - 1}};
    Path out{points.front()};
    while (!pending.empty()) {
        const auto [a, b] = pending.back();
        pending.pop_back();
        double worst = tolerance;
        auto split = a;
        for (auto i = a + 1; i < b; ++i) {
            double d = dist_point_segment(points[i], points[a], points[b]);
            if (d > worst) {
                worst = d;
                split = i;
            }
        }
        if (split == a)
            out.push_back(points[b]);
        else {
            pending.emplace_back(split, b);
            pending.emplace_back(a, split);
        }
    }
    return out;
}

namespace {
// Work in half nanometres to retain the radii of odd-width tracks. The
// minimum of two disjoint line segments is attained at an endpoint.
bool below(Vec2 a, Vec2 b, Vec2 c, Vec2 d, double radius) {
    auto point = [](Vec2 p) { return exact::Point{nm(2 * p.x), nm(2 * p.y)}; };
    const auto p = point(a), q = point(b), r = point(c), s = point(d);
    const Nm limit = nm(2 * radius);
    auto hit = [&](auto x, auto y, auto z) { return exact::contact(x, y, z, limit) == exact::Contact::Inside; };
    return exact::crossing(p, q, r, s) != exact::Crossing::Apart || hit(p, q, r) || hit(p, q, s) || hit(r, s, p) ||
           hit(r, s, q);
}

bool too_close(Vec2 a, Vec2 b, const Shape& shape, double limit) {
    if (shape.kind != Shape::Kind::Polygon && shape.holes.empty())
        return below(a, b, shape.a, shape.kind == Shape::Kind::Circle ? shape.a : shape.b, limit + shape.r);
    const double d = dist_segment_shape(a, b, shape);
    if (d == 0 || !shape.holes.empty()) return d < limit;
    for (std::size_t i = 0; i < shape.pts.size(); ++i)
        if (below(a, b, shape.pts[i], shape.pts[(i + 1) % shape.pts.size()], limit)) return true;
    return false;
}

struct Obstacle {
    int net, layer;
    Kind kind;
    Shape shape;
    double gap;
    Box box;
    std::optional<KiCadArc> arc;
};

// Use the same static item decomposition as verify_routes, including
// cutouts, pad-specific floors, drill shadows and partial via spans.
struct Scene {
    const Board& board;
    double spacing, width;
    std::vector<Obstacle> items;

    Scene(const Board& b, const RouterOptions& opt, double w) : board(b), spacing(opt.min_clearance_um), width(w) {
        for (auto& item : detail::build_static_items(board, opt)) {
            double gap = item.kind == Kind::Edge ? item.clearance : std::max(item.clearance, spacing);
            items.push_back(
                {item.net, item.layer, item.kind, item.shape, gap, item.shape.bbox().inflated(gap), {}});
        }
    }

    void add(int net, const NetRoute& r) {
        auto put = [&](int layer, Shape shape) {
            items.push_back({net, layer, Kind::FixedCopper, shape, spacing, shape.bbox().inflated(spacing), {}});
        };
        for (const auto& w : r.wires)
            for (std::size_t i = 1; i < w.pts.size(); ++i)
                put(w.layer, Shape::capsule(w.pts[i - 1], w.pts[i], w.width / 2));
        for (const auto& v : r.vias) {
            const auto& stack = board.vias[v.padstack];
            for (int l = 0; l < static_cast<int>(board.layers.size()); ++l)
                if (via_touches_layer(effective_via_span(board, stack), l))
                    put(l, Shape::circle(v.pos, stack.diameter / 2));
        }
        for (const auto& a : r.arcs) {
            KiCadArc arc;
            arc.start_um = a.start;
            arc.mid_um = a.mid;
            arc.end_um = a.end;
            arc.width_um = a.width;
            items.push_back({net, a.layer, Kind::FixedCopper, {}, spacing, {}, arc});
        }
    }

    bool clear(int net, int layer, Vec2 a, Vec2 b, double radius, bool via = false) const {
        if (!board.boundaries.empty() && (!board.inside_outline(a) || !board.inside_outline(b))) return false;
        Box area;
        area.add(a);
        area.add(b);
        area = area.inflated(radius);
        for (const auto& o : items) {
            if ((o.layer != -1 && o.layer != layer) || (o.net == net && !(via && o.kind == Kind::Pad)) ||
                (via ? o.kind == Kind::WireKeepout : o.kind == Kind::ViaKeepout))
                continue;
            if (o.arc) {
                if (o.arc->distance_to_shape_um(Shape::capsule(a, b, radius)) < o.gap + o.arc->width_um / 2)
                    return false;
            } else if (area.x1 >= o.box.x0 && area.x0 <= o.box.x1 && area.y1 >= o.box.y0 && area.y0 <= o.box.y1 &&
                       too_close(a, b, o.shape, radius + o.gap))
                return false;
        }
        return true;
    }

    bool drill(int net, int from, int to, Vec2 p) const {
        int id = board.nets[net].via;
        if (id < 0 || static_cast<std::size_t>(id) >= board.vias.size()) return false;
        const auto& v = board.vias[id];
        auto span = effective_via_span(board, v);
        if (!valid_length_um(v.diameter) || !valid_length_um(v.drill) || v.drill <= 0 || v.drill >= v.diameter ||
            !via_touches_layer(span, from) || !via_touches_layer(span, to))
            return false;
        for (int l = 0; l < static_cast<int>(board.layers.size()); ++l)
            if (via_touches_layer(span, l) && !clear(net, l, p, p, v.diameter / 2, true)) return false;
        return true;
    }
};

struct Section {
    Path guide;
    int from, to;
    double offset;
    // Null on the open spans between fixed trunk anchors.
    const SketchTrunk* trunk;

    double reach(std::size_t leg, double pitch) const {
        if (!trunk) return 8 * pitch;
        const auto& widths = trunk->widths_nm;
        return (widths[widths.size() == 1 ? 0 : leg] / 1000. - pitch) / 2;
    }
};
using Lane = std::vector<Section>;

Path offset_path(const Path& guide, double offset) {
    Path path;
    for (std::size_t i = 0; i < guide.size(); ++i) {
        Vec2 left = normal(i ? guide[i] - guide[i - 1] : guide[1] - guide[0]);
        Vec2 right = i + 1 < guide.size() ? normal(guide[i + 1] - guide[i]) : left;
        const auto scale = 1 + dot(left, right);
        if (scale < 1e-6) return {};
        path.push_back(snap(guide[i] + (left + right) * (offset / scale)));
        if (i && dot(path[i] - path[i - 1], guide[i] - guide[i - 1]) <= 0) return {};
    }
    return path;
}

struct Packing {
    double step, bias;
};

// Keep the outside lanes inside the outline before inner lanes can
// occupy the only free strip. Search in half-pitch steps, then refine
// the nearest feasible translation to one nm. On a second attempt,
// reserve both outside lanes against all fixed obstacles.
Packing contour(const Board& board, const SketchTrunk& t, std::size_t count, const TrunkRules& rules,
                const Scene* obstacles, double via_pitch) {
    const double pitch = (rules.width_nm + rules.spacing_nm) / 1000.;
    const double width = *std::min_element(t.widths_nm.begin(), t.widths_nm.end()) / 1000.;
    const double step = std::min(std::max(pitch, via_pitch) + 0.003, width / count);
    const double outer = (count - 1) * step / 2;
    const double edge = (rules.edge_nm + rules.width_nm / 2.) / 1000.;
    auto fits = [&](Nm bias) {
        for (double side : {-outer, outer}) {
            auto path = offset_path(t.guide, side + bias / 1000.);
            if (path.empty()) return false;
            for (std::size_t i = 1; i < path.size(); ++i) {
                if (obstacles) {
                    // Use an unused net index so no copper is exempt.
                    if (!obstacles->clear(static_cast<int>(board.nets.size()), t.layer, path[i - 1], path[i],
                                          rules.width_nm / 2000.)) return false;
                    continue;
                }
                if (!board.inside_outline(path[i - 1]) || !board.inside_outline(path[i])) return false;
                for (const auto& ring : board.boundaries)
                    for (std::size_t j = 0; j < ring.size(); ++j)
                        if (below(path[i - 1], path[i], ring[j], ring[(j + 1) % ring.size()], edge)) return false;
            }
        }
        return true;
    };
    if (!board.boundaries.empty() && !fits(0)) {
        const auto room = static_cast<Nm>(std::floor(1000 * ((width - pitch) / 2 - outer)));
        Nm low = 0;
        for (int i = 1; i <= 20 && low < room; ++i) {
            Nm high = std::min(room, nm(i * pitch / 2));
            for (int sign : {-1, 1})
                if (fits(sign * high)) {
                    while (high - low > 1) {
                        auto mid = (high + low) / 2;
                        if (fits(sign * mid))
                            high = mid;
                        else
                            low = mid;
                    }
                    return {step, sign * high / 1000.};
                }
            low = high;
        }
    }
    return {step, 0};
}

// A ball behind another ball must leave the row before the front pad.
// Use the destination order to select the open side. Keep the front
// contact on its centre line. Check the escape like any other segment.
Vec2 unpack_ball(const Board& board, const SketchPlan& plan, const std::vector<int>& order,
                 const TrunkPin& pin) {
    const auto& root = plan.trunks.front();
    const auto side = normal(root.guide[1] - root.guide[0]);
    const Vec2 forward{side.y, -side.x};
    const TrunkPin* front = nullptr;
    double depth = dot(root.guide.front() - pin.source, forward);
    for (const auto& other : plan.pins) {
        const auto& q = other.pin;
        const auto v = q.source - pin.source;
        const double d = dot(v, forward);
        if (q.source_layer != pin.source_layer || nm(dot(v, side)) != 0 || d <= 0 || d > depth) continue;
        if (!front || d < depth || q.net < front->net) {
            front = &q;
            depth = d;
        }
    }
    if (!front) return snap(pin.source);
    const auto rank = [&](int net) { return std::find(order.begin(), order.end(), net); };
    const double sign = rank(pin.net) < rank(front->net) ? -1 : 1;
    double radius = 0;
    for (int id : board.nets[front->net].pads) {
        const auto& pad = board.pads.at(id);
        if (norm(pad.pos - front->source) > kZeroGap) continue;
        for (const auto& copper : pad.copper) {
            if (copper.layer >= 0 && copper.layer != pin.source_layer) continue;
            const auto box = copper.shape.bbox();
            radius = std::max(radius, (std::abs(side.x) * (box.x1 - box.x0) +
                                       std::abs(side.y) * (box.y1 - box.y0)) / 2);
        }
    }
    const double shift = radius + (plan.rules.width_nm / 2. + plan.rules.spacing_nm + 1) / 1000.;
    return snap(pin.source + side * (sign * shift) + forward * std::min(depth / 2, shift));
}

Lane make_lane(const Board& board, const SketchPin& p, const SketchPlan& plan, const TrunkPreview& out, double pitch,
               const std::vector<Packing>& packing) {
    std::vector<int> ancestors;
    for (int i = static_cast<int>(p.destination); i >= 0; i = plan.trunks[i].parent) ancestors.push_back(i);
    Vec2 last = snap(p.pin.source);
    int layer = p.pin.source_layer;
    Lane lane;
    auto connect = [&](Vec2 end, int to) {
        if (norm(end - last) > 0 || layer != to) lane.push_back({{last, end}, layer, to, 0, nullptr});
    };
    // Stagger the 45-degree landings. A direct diagonal into every
    // packed lane would shorten the normal distance at the gather line.
    auto fan = [&](Vec2 anchor, Vec2 neighbor, Vec2 pad, double lead) {
        Vec2 dir = (anchor - neighbor) * (1 / norm(anchor - neighbor));
        Vec2 side = normal(dir);
        double delta = dot(pad - anchor, side);
        Path path{anchor};
        if (std::abs(delta) > 0.002 && dot(pad - anchor, dir) > lead + std::abs(delta) + pitch) {
            path.push_back(snap(anchor + dir * lead));
            path.push_back(snap(anchor + dir * (lead + std::abs(delta)) + side * delta));
        }
        path.push_back(pad);
        return path;
    };
    double exit_lead = 0;
    for (auto i = ancestors.rbegin(); i != ancestors.rend(); ++i) {
        const auto& trunk = plan.trunks[*i];
        const auto& order = out.lane_order[*i];
        double rank = static_cast<double>(std::find(order.begin(), order.end(), p.pin.net) - order.begin());
        const auto [step, bias] = packing[*i];
        double offset = (rank - (order.size() - 1) * 0.5) * step + bias;
        auto path = offset_path(trunk.guide, offset);
        if (path.empty()) return {};
        // Start with the outer lane on the side of the target. A bank
        // can lie entirely to one side of the branch centre line.
        const auto axis = path.back() - path[path.size() - 2];
        const bool positive = cross(axis, p.pin.sink - path.back()) > 0;
        exit_lead = pitch * (1 + (positive ? order.size() - 1 - rank : rank));
        const double lead = pitch * (1 + std::min(rank, order.size() - 1 - rank)) * (out.inversions ? 3 : 1);
        if (i == ancestors.rbegin() && norm(last - path.front()) > 0 && layer == trunk.layer) {
            const auto escape = unpack_ball(board, plan, order, p.pin);
            Path entry = fan(path.front(), path[1], escape, lead);
            if (norm(escape - last) > 0) entry.push_back(last);
            std::reverse(entry.begin(), entry.end());
            lane.push_back({std::move(entry), layer, layer, 0, nullptr});
        } else if (!lane.empty() && layer == trunk.layer && norm(last - path.front()) > 0) {
            const auto& tail = lane.back().guide;
            const auto neighbor = tail[tail.size() - 2];
            const bool left = cross(last - neighbor, path.front() - last) > 0;
            const double delay = 0.5 * pitch * (1 + (left ? order.size() - 1 - rank : rank));
            lane.push_back({fan(last, neighbor, path.front(), delay), layer, layer, 0, nullptr});
        } else
            connect(path.front(), trunk.layer);
        last = path.back();
        layer = trunk.layer;
        lane.push_back({std::move(path), layer, layer, offset, &trunk});
    }
    Vec2 sink = snap(p.pin.sink);
    const auto& tail = lane.back().guide;
    if (norm(sink - last) > 0 && p.pin.sink_layer == layer)
        lane.push_back({fan(last, tail[tail.size() - 2], sink, exit_lead), layer, layer, 0, nullptr});
    else
        connect(sink, p.pin.sink_layer);
    return lane;
}

struct State {
    Vec2 p;
    int layer;
    double shift;
    Nm cost = std::numeric_limits<Nm>::max();
    std::size_t previous = 0;
};
using Row = std::vector<State>;

void append(NetRoute& r, int layer, double width, Vec2 a, Vec2 b) {
    if (norm(b - a) == 0) return;
    if (r.wires.empty() || r.wires.back().layer != layer || norm(r.wires.back().pts.back() - a) > 0)
        r.wires.push_back({layer, width, {a}});
    auto& path = r.wires.back().pts;
    if (path.size() > 1) {
        Vec2 v = a - path[path.size() - 2];
        if (cross(v, b - a) == 0 && dot(v, b - a) > 0) path.pop_back();
    }
    path.push_back(b);
}

// Acyclic shortest path through successive cross sections. The cost of
// leaving the nominal lane is paid at every station, so separated lanes
// gather again as soon as the obstacle ends. Limit transitions to adjacent
// samples and check the entire swept segment, including between stations.
bool weave(const Scene& scene, int net, const Section& s, int other, NetRoute& route, bool hug = false) {
    const double pitch = scene.width + scene.spacing;
    std::vector<Row> rows{{{s.guide.front(), s.from, 0, 0, 0}}};
    for (std::size_t i = 1; i < s.guide.size(); ++i) {
        Vec2 start = s.guide[i - 1], delta = s.guide[i] - start;
        double length = norm(delta);
        if (length == 0) {
            if (!scene.drill(net, s.from, s.to, start)) return false;
            route.vias.push_back({scene.board.nets[net].via, start});
            return true;
        }
        Vec2 axis = normal(delta);
        // A narrow opening can fall between two half-pitch samples.
        // On retry, add the two tangents of each round obstacle. Keep
        // them for one pitch beyond the obstacle so the lane can turn.
        struct Tangent {
            double along, across, radius;
        };
        std::vector<Tangent> tangents;
        if (hug) {
            for (const auto& o : scene.items) {
                if (o.arc || o.shape.kind != Shape::Kind::Circle || o.kind == Kind::ViaKeepout ||
                    (o.layer >= 0 && o.layer != s.from) || o.net == net) continue;
                const double radius = o.shape.r + o.gap + scene.width / 2;
                const auto v = o.shape.a - start;
                const double along = dot(v, delta) / length, across = dot(v, axis);
                if (along >= -radius && along <= length + radius && std::abs(across) <= 10 * pitch + radius)
                    tangents.push_back({along, across, radius});
            }
        }
        int count = static_cast<int>(std::clamp(std::ceil(length / pitch), 4., 512.));
        std::vector<double> shifts;
        shifts.reserve(41);
        for (int k = 1; k <= count; ++k) {
            const bool last = k == count && i + 1 == s.guide.size();
            double reach = s.reach(i - 1, pitch);
            if (k == count && i + 1 < s.guide.size()) reach = std::min(reach, s.reach(i, pitch));
            Row next;
            const auto& prev = rows.back();
            shifts.clear();
            for (int step = -20; step <= 20; ++step) shifts.push_back(step);
            if (hug && !last) {
                for (const auto& t : tangents)
                    if (std::abs(length * k / count - t.along) <= t.radius + pitch)
                        for (double side : {-1., 1.})
                            shifts.push_back((t.across + side * t.radius) * 2 / pitch);
                std::sort(shifts.begin(), shifts.end());
                shifts.erase(std::unique(shifts.begin(), shifts.end()), shifts.end());
            }
            for (double shift : shifts) {
                const double displacement = shift * pitch / 2;
                if ((last && shift != 0) || std::abs(shift) > 20 || std::abs(s.offset + displacement) > reach + 1e-8)
                    continue;
                Vec2 p = snap(start + delta * (double(k) / count) + axis * displacement);
                for (int layer : {s.from, other}) {
                    if (layer < 0 || (last && layer != s.to)) continue;
                    State best{p, layer, shift};
                    for (std::size_t j = 0; j < prev.size(); ++j) {
                        const State& a = prev[j];
                        if (std::abs(shift - a.shift) > 3 ||
                            (!s.trunk && dot(p - a.p, s.guide.back() - s.guide.front()) < 0))
                            continue;
                        bool change = layer != a.layer;
                        if (change && rows.size() == 1) continue;
                        Nm cost = a.cost + nm(norm(p - a.p) + std::abs(displacement) * 0.25 +
                                              (change ? pitch * 12 : 0) + std::abs(shift - a.shift) * pitch * 0.2);
                        if (cost >= best.cost || (change && !scene.drill(net, a.layer, layer, a.p))) continue;
                        if (scene.clear(net, layer, a.p, p, scene.width / 2)) {
                            best.cost = cost;
                            best.previous = j;
                        }
                    }
                    if (best.cost < std::numeric_limits<Nm>::max()) next.push_back(best);
                }
            }
            if (next.empty()) return false;
            rows.push_back(std::move(next));
        }
    }
    std::vector<State> path(rows.size());
    std::size_t index = 0;
    for (std::size_t i = rows.size(); i-- > 0;) {
        path[i] = rows[i][index];
        index = path[i].previous;
    }
    for (std::size_t i = 1; i < path.size(); ++i) {
        const auto& a = path[i - 1];
        const auto& b = path[i];
        if (a.layer != b.layer) route.vias.push_back({scene.board.nets[net].via, a.p});
        append(route, b.layer, scene.width, a.p, b.p);
    }
    return true;
}

bool follow(const Scene& scene, int net, const Section& s, int bridge, NetRoute& r) {
    if (s.from != s.to) return weave(scene, net, s, s.to, r);
    for (std::size_t i = 1; i < s.guide.size(); ++i) {
        if (!scene.clear(net, s.from, s.guide[i - 1], s.guide[i], scene.width / 2)) {
            if (weave(scene, net, s, -1, r)) return true;
            if (s.trunk && weave(scene, net, s, -1, r, true)) return true;
            return !s.trunk && bridge >= 0 && bridge != s.from && weave(scene, net, s, bridge, r);
        }
    }
    for (std::size_t i = 1; i < s.guide.size(); ++i) append(r, s.from, scene.width, s.guide[i - 1], s.guide[i]);
    return true;
}

double distance(const Obstacle& a, const Obstacle& b) {
    if (a.arc && b.arc) return a.arc->arc_distance_um(*b.arc) - (a.arc->width_um + b.arc->width_um) / 2;
    if (a.arc) return a.arc->distance_to_shape_um(b.shape) - a.arc->width_um / 2;
    if (b.arc) return b.arc->distance_to_shape_um(a.shape) - b.arc->width_um / 2;
    return dist_shape_shape(a.shape, b.shape);
}

// Resolve apparent integer tangencies with the same half-nm predicate
// used for routing, so rounding cannot promote a sub-nm shortfall.
Nm floor_gap(const Obstacle& a, const Obstacle& b, double gap) {
    const auto rounded = nm(gap);
    if (!a.arc && !b.arc && std::abs(gap * 1000 - rounded) < 1e-6 && rounded > 0) {
        Vec2 end = a.shape.kind == Shape::Kind::Circle ? a.shape.a : a.shape.b;
        return rounded - too_close(a.shape.a, end, b.shape, a.shape.r + rounded / 1000.);
    }
    return static_cast<Nm>(std::floor(gap * 1000));
}

void measure(Scene& scene, const RouteResult& result, TrunkPreview& out) {
    const auto fixed = scene.items.size();
    out.length_nm.resize(result.nets.size());
    for (std::size_t n = 0; n < result.nets.size(); ++n) {
        const auto& r = result.nets[n];
        double length = 0;
        for (const auto& w : r.wires)
            for (std::size_t j = 1; j < w.pts.size(); ++j) length += norm(w.pts[j] - w.pts[j - 1]);
        auto first = scene.items.size();
        scene.add(static_cast<int>(n), r);
        for (std::size_t i = first; i < scene.items.size(); ++i) {
            const auto& a = scene.items[i];
            if (a.arc) length += a.arc->length_um();
            for (std::size_t j = 0; j < first; ++j) {
                const auto& b = scene.items[j];
                if (b.net == a.net || (b.layer >= 0 && a.layer != b.layer) ||
                    (a.shape.kind == Shape::Kind::Circle && !a.arc ? b.kind == Kind::WireKeepout
                                                                   : b.kind == Kind::ViaKeepout))
                    continue;
                double gap = distance(a, b);
                if (std::isfinite(gap)) {
                    const Nm floor = floor_gap(a, b, gap);
                    auto& category = j < fixed ? out.min_obstacle_gap_nm : out.min_lane_gap_nm;
                    if (!category || floor < *category) category = floor;
                    if (!out.min_gap_nm || floor < *out.min_gap_nm) out.min_gap_nm = floor;
                }
            }
        }
        out.length_nm[n] = nm(length);
    }
}

void route_lanes(const Board& board, const RouteResult& current, const SketchPlan& plan,
                 TrunkPreview& out, bool reserve_edges) {
    const auto& rules = plan.rules;
    RouterOptions opt;
    opt.min_clearance_um = rules.spacing_nm / 1000.;
    opt.edge_clearance_um = rules.edge_nm / 1000.;
    opt.clearance_margin_um = 0;
    const double width = rules.width_nm / 1000.;
    const auto& order = out.lane_order.front();
    std::vector<const SketchPin*> pins(board.nets.size());
    for (const auto& p : plan.pins) pins[p.pin.net] = &p;

    // Independent geometry construction may run in parallel. Reservation
    // is deterministic, centre out, to leave free space for both halves.
    Scene scene(board, opt, width);
    const auto fixed = scene.items.size();
    for (std::size_t i = 0; i < current.nets.size(); ++i) scene.add(static_cast<int>(i), current.nets[i]);
    // At a common waypoint, reserve room for the lands on both layers.
    // Across an open junction the search can stagger the drills instead.
    std::vector<double> via_pitch(plan.trunks.size());
    for (std::size_t i = 1; i < plan.trunks.size(); ++i) {
        const auto& child = plan.trunks[i];
        const auto& parent = plan.trunks[child.parent];
        if (child.layer == parent.layer || norm(child.guide.front() - parent.guide.back()) > kZeroGap) continue;
        for (int net : out.lane_order[i]) {
            const int id = board.nets[net].via;
            if (id < 0 || static_cast<std::size_t>(id) >= board.vias.size()) continue;
            if (!valid_length_um(board.vias[id].diameter)) {
                out.error = "invalid via diameter";
                return;
            }
            const double step = board.vias[id].diameter + opt.min_clearance_um;
            via_pitch[i] = std::max(via_pitch[i], step);
            via_pitch[child.parent] = std::max(via_pitch[child.parent], step);
        }
    }
    std::vector<Packing> packing;
    for (std::size_t i = 0; i < plan.trunks.size(); ++i)
        packing.push_back(contour(board, plan.trunks[i], out.lane_order[i].size(), rules,
                                  reserve_edges ? &scene : nullptr, via_pitch[i]));
    std::vector<Lane> lanes(order.size());
    auto workers = std::min<std::size_t>({rules.threads, lanes.size(), 32});
    auto build = [&](std::size_t start) {
        for (auto i = start; i < lanes.size(); i += workers)
            lanes[i] = make_lane(board, *pins[order[i]], plan, out, width + opt.min_clearance_um, packing);
    };
    std::vector<std::future<void>> jobs;
    for (std::size_t i = 1; i < workers; ++i) jobs.push_back(std::async(std::launch::async, build, i));
    build(0);
    for (auto& job : jobs) job.get();

    RouteResult result = current;
    for (std::size_t k = 0; k < order.size(); ++k) {
        auto index = k % 2 ? (order.size() - 1) / 2 + (k + 1) / 2 : (order.size() - 1) / 2 - k / 2;
        int net = order[index];
        auto& route = result.nets[net];
        if (lanes[index].empty()) {
            out.error = "guide folds back on an offset lane";
            return;
        }
        for (const auto& section : lanes[index]) {
            if (!follow(scene, net, section, rules.bridge_layer, route)) {
                out.error = "blocked " + std::string(section.trunk ? "trunk" : "escape") + " on " +
                            board.nets[net].name + " from " + std::to_string(nm(section.guide.front().x)) + "," +
                            std::to_string(nm(section.guide.front().y)) + " nm";
                return;
            }
        }
        scene.add(net, route);
        route.connections = route.connections_routed = 1;
        ++result.connections;
        ++result.connections_routed;
        ++result.nets_to_route;
        ++result.nets_complete;
    }

    if (rules.fillets) {
        ProtectedIntent intent;
        for (std::size_t i = 0; i < pins.size(); ++i)
            if (!pins[i]) intent.locked_nets.insert(static_cast<int>(i));
        apply_arc_fillets(board, result, opt, intent);
    }
    if (!validate_via_span_rules(board, result).empty()) {
        out.error = "illegal via span or drill pair";
        return;
    }
    auto violations = verify_routes(board, result, opt);
    if (!violations.empty()) {
        out.error = violations.front().what;
        return;
    }
    for (int net : order)
        if (!copper_connected(board, result, net, true)) {
            out.error = "disconnected " + board.nets[net].name;
            return;
        }
    scene.items.resize(fixed);
    measure(scene, result, out);
    out.routes = std::move(result);
}

}  // namespace

void detail::route_sketch(const Board& board, const RouteResult& current, const SketchPlan& plan,
                          TrunkPreview& out) {
    route_lanes(board, current, plan, out, false);
    // An inner lane can block a detour at a cutout. Retry the complete
    // trunk before we reject it. Keep the order and all clearance rules.
    if (!out.legal() && plan.pins.size() > 1) {
        out.error.clear();
        route_lanes(board, current, plan, out, true);
    }
}

void set_trunk_rules(ScribbleStroke& stroke, const Board& board, const RouterOptions& options) {
    double width = 0, gap = options.min_clearance_um;
    for (const auto& pin : stroke.pins) {
        const auto& net = board.nets.at(pin.net);
        width = std::max({width, net.width, net.min_width});
        gap = std::max(gap, net.clearance);
    }
    auto floor_nm = [](double um) -> Nm {
        if (!valid_length_um(um)) throw std::invalid_argument("Invalid trunk rule.");
        return static_cast<Nm>(std::ceil(um * 1000));
    };
    stroke.rules = {};
    stroke.rules.width_nm = floor_nm(width);
    stroke.rules.spacing_nm = floor_nm(gap + options.clearance_margin_um);
    stroke.rules.edge_nm = floor_nm(options.edge_clearance_um + options.clearance_margin_um);
    stroke.rules.threads = static_cast<unsigned>(std::max(1, options.threads));
}

ScribbleTrunkRouter::ScribbleTrunkRouter(Board board) : board_(std::move(board)) {
    current_.nets.resize(board_.nets.size());
}

TrunkPreview ScribbleTrunkRouter::preview(const ScribbleStroke& s) {
    cancel();
    SketchPlan plan;
    plan.rules = s.rules;
    for (const auto& pin : s.pins) plan.pins.push_back({pin, 0});
    if (!valid_length_um(s.simplify_um) || std::any_of(s.guide.begin(), s.guide.end(), [](Vec2 p) {
            return !valid_length_um(std::abs(p.x)) || !valid_length_um(std::abs(p.y));
        }))
        return preview(plan);
    auto width = s.corridor_nm;
    if (!width) width = std::numeric_limits<std::int32_t>::max();
    Path guide = simplify_trunk(s.guide, s.simplify_um);
    // If the cursor started on the pads there is no separate gather
    // line. Make room inside the terminal legs, keeping the first bend.
    if (guide.size() >= 2 && s.pins.size() > 1) {
        const double pitch = s.rules.width_nm / 1000. + s.rules.spacing_nm / 1000.;
        for (bool start : {true, false}) {
            Vec2& end = start ? guide.front() : guide.back();
            Vec2 leg = (start ? guide[1] : guide[guide.size() - 2]) - end;
            if (norm(leg) < 0.001) continue;
            Vec2 dir = leg * (1 / norm(leg));
            double room = kMaxLengthUm, spread = 0;
            for (auto& pin : s.pins) {
                Vec2 delta = end - (start ? pin.source : pin.sink);
                room = std::min(room, dot(delta, dir));
                spread = std::max(spread, std::abs(cross(delta, dir)));
            }
            if (room < pitch) end = end + dir * std::min(norm(leg) * 0.4, spread + 2 * pitch - room);
        }
    }
    plan.trunks.push_back({-1, s.layer, std::move(guide), {width}});
    return preview(plan);
}

bool ScribbleTrunkRouter::commit() {
    if (!draft_) return false;
    undo_.push_back(std::move(current_));
    current_ = std::move(*draft_);
    cancel();
    redo_.clear();
    return true;
}
bool ScribbleTrunkRouter::undo() {
    cancel();
    if (undo_.empty()) return false;
    redo_.push_back(std::move(current_));
    current_ = std::move(undo_.back());
    undo_.pop_back();
    return true;
}
bool ScribbleTrunkRouter::redo() {
    cancel();
    if (redo_.empty()) return false;
    undo_.push_back(std::move(current_));
    current_ = std::move(redo_.back());
    redo_.pop_back();
    return true;
}
}  // namespace kr
