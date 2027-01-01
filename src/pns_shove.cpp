// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/pns_shove.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <set>
#include <stdexcept>
#include <utility>

#include "kr/copper_connected.hpp"
#include "obstacles.hpp"

namespace kr {
namespace {

using Nm = std::int64_t;
using Kind = PnsKind;
using Reason = PnsReason;
using Static = detail::StaticItem;
constexpr Nm limit = std::numeric_limits<std::int32_t>::max();

bool valid(Vec2 p) { return valid_length_um(std::abs(p.x)) && valid_length_um(std::abs(p.y)); }
Vec2 snap(Vec2 p) { return {std::round(p.x * 1000) / 1000, std::round(p.y * 1000) / 1000}; }
bool same(Vec2 a, Vec2 b) { return a.x == b.x && a.y == b.y; }
bool copper(PnsId id) { return id.kind <= Kind::Via; }

Nm reserve(double gap) {
    // Absorb sub-picometre roundoff at an exact integer-nm boundary.
    return static_cast<Nm>(std::floor(std::clamp(gap, -1e10, 1e10) * 1000 + 1e-6));
}

struct Piece {
    int net;
    LayerSpan span;
    Shape shape;
    double drill = 0;
    std::optional<KiCadArc> arc{};
    const Static* obstacle = nullptr;
};

using Parts = std::vector<Piece>;
using Scene = std::map<PnsId, Parts>;

Parts pieces(const PnsLayout& layout, PnsId id) {
    const auto& b = layout.board;
    if (id.kind == Kind::Track) {
        const auto& w = b.fixed_wires[id.index];
        Parts out;
        for (std::size_t k = 1; k < w.pts.size(); ++k)
            out.push_back({w.net, {w.layer, w.layer}, Shape::capsule(w.pts[k - 1], w.pts[k], w.width / 2)});
        return out;
    }
    if (id.kind == Kind::Via) {
        const auto& v = b.fixed_vias[id.index];
        const auto& pad = b.vias[v.padstack];
        return {{v.net, effective_via_span(b, v), Shape::circle(v.pos, pad.diameter / 2), pad.drill}};
    }
    const auto& [net, a, locked] = layout.arcs[id.index];
    KiCadArc arc;
    arc.start_um = a.start;
    arc.mid_um = a.mid;
    arc.end_um = a.end;
    arc.width_um = a.width;
    return {{net, {a.layer, a.layer}, Shape::capsule(a.start, a.end, a.width / 2), 0, arc}};
}

bool valid_layout(const PnsLayout& l, const PnsRules& rules, const RouterOptions& options) {
    for (const double length : {options.edge_clearance_um, options.min_clearance_um,
                                options.hole_clearance_um, options.hole_to_hole_um,
                                options.hole_to_hole_other_net_um, options.clearance_margin_um,
                                options.routed_margin_um})
        if (!valid_length_um(length)) return false;

    const auto& b = l.board;
    auto net = [&](int n) { return n >= 0 && n < int(b.nets.size()); };
    auto layer = [&](int i) { return i >= 0 && i < int(b.layers.size()); };
    auto width = [](double w) { return w > 0 && valid_length_um(w); };
    for (const auto& n : b.nets) {
        if (!valid_length_um(n.clearance)) return false;
        for (int p : n.pads)
            if (p < 0 || p >= int(b.pads.size())) return false;
    }
    for (const auto& p : b.pads) {
        if (p.net != -1 && !net(p.net)) return false;
        for (const auto& s : p.copper)
            if (s.layer != -1 && !layer(s.layer)) return false;
    }
    for (const auto& w : b.fixed_wires)
        if (!net(w.net) || !layer(w.layer) || !width(w.width) || w.pts.size() < 2 ||
            !std::ranges::all_of(w.pts, valid) || std::ranges::adjacent_find(w.pts, same) != w.pts.end())
            return false;
    for (const auto& v : b.fixed_vias)
        if (!net(v.net) || !valid(v.pos) || std::size_t(v.padstack) >= b.vias.size() ||
            !width(b.vias[v.padstack].diameter) || !valid_length_um(b.vias[v.padstack].drill) ||
            !resolve_via_span(b, v).valid(int(b.layers.size()))) return false;
    for (const auto& [n, a, locked] : l.arcs)
        if (!net(n) || !layer(a.layer) || !width(a.width) || !valid(a.start) || !valid(a.mid) ||
            !valid(a.end) || cross(a.mid - a.start, a.end - a.start) == 0) return false;
    std::set<int> paired;
    for (const auto& pair : rules.pairs) {
        if (pair.gap_nm < 0 || pair.gap_nm > limit || pair.max_skew_nm < 0 ||
            pair.fixed_skew_nm < -limit || pair.fixed_skew_nm > limit) return false;
        for (auto i : {pair.p, pair.n})
            if (i >= b.fixed_wires.size() || !paired.insert(b.fixed_wires[i].net).second) return false;
    }
    return true;
}

Vec2 project(Vec2 p, Vec2 a, Vec2 b) {
    const auto d = b - a;
    return same(a, b) ? a : a + d * std::clamp(dot(p - a, d) / dot(d, d), 0.0, 1.0);
}

// A stable witness on the blocking centreline. In a parallel overlap choose
// the projection of the moving piece's midpoint.
Vec2 witness(const Piece& a, const Piece& b) {
    const auto& s = b.shape;
    if (s.kind == Shape::Kind::Circle) return s.a;
    const auto u = a.shape.a, v = a.shape.b;
    if (b.arc) {
        Vec2 p = b.arc->mid_um;
        std::vector<double> fractions;
        b.arc->edge_intersections(u, v, fractions, &p);
        return p;
    }
    if (s.kind == Shape::Kind::Polygon) {
        Vec2 closest = u;
        double best = std::numeric_limits<double>::infinity();
        auto rim = [&](const Shape& poly) {
            for (std::size_t i = 0; i < poly.pts.size(); ++i) {
                const auto start = poly.pts[i], end = poly.pts[(i + 1) % poly.pts.size()];
                const auto edge = Shape::capsule(start, end, 0);
                const double distance = a.arc ? a.arc->distance_to_shape_um(edge)
                                              : dist_segment_segment(u, v, start, end);
                if (distance < best) {
                    best = distance;
                    closest = witness(a, {b.net, b.span, edge});
                }
            }
        };
        rim(s);
        for (const auto& hole : s.holes) rim(hole);
        return closest;
    }
    if (a.arc) {
        Vec2 p = a.arc->mid_um;
        std::vector<double> fractions;
        a.arc->edge_intersections(s.a, s.b, fractions, &p);
        return project(p, s.a, s.b);
    }
    const auto den = cross(v - u, s.b - s.a);
    if (den != 0 && segments_intersect(u, v, s.a, s.b))
        return u + (v - u) * (cross(s.a - u, s.b - s.a) / den);
    Vec2 p = project((u + v) * 0.5, s.a, s.b);
    for (auto q : {project(u, s.a, s.b), project(v, s.a, s.b), s.a, s.b})
        if (dist_point_segment(q, u, v) < dist_point_segment(p, u, v)) p = q;
    return p;
}

// Retain penetration depth as well as positive separation. A zero-clamped
// shape distance cannot tell a shove how far to move overlapping tracks.
double gap(const Piece& a, const Piece& b) {
    if (!a.arc && b.arc) return gap(b, a);
    const auto& s = a.shape;
    const auto& t = b.shape;
    if (a.arc && b.arc) return a.arc->arc_distance_um(*b.arc) - s.r - t.r;
    if (a.arc) {
        if (t.kind == Shape::Kind::Polygon) return a.arc->distance_to_shape_um(t) - s.r;
        const auto line = Shape::capsule(t.a, t.kind == Shape::Kind::Circle ? t.a : t.b, 0);
        return a.arc->distance_to_shape_um(line) - s.r - t.r;
    }
    const Vec2 z = s.kind == Shape::Kind::Circle ? s.a : s.b;
    if (t.kind == Shape::Kind::Polygon) return dist_segment_shape(s.a, z, t) - s.r;
    return dist_segment_segment(s.a, z, t.a, t.kind == Shape::Kind::Circle ? t.a : t.b) - s.r - t.r;
}

bool touches(const Parts& a, const Parts& b) {
    for (const auto& x : a)
        for (const auto& y : b)
            if (spans_overlap(x.span, y.span) &&
                (x.arc || y.arc ? gap(x, y) < -kZeroGap : shapes_connect(x.shape, y.shape))) return true;
    return false;
}

std::optional<Reason> guard(const PnsLayout& l, PnsId id, const Parts& parts,
                            const ProtectedIntent& intent, bool paired) {
    const auto& b = l.board;
    if ((id.kind == Kind::Track && b.fixed_wires[id.index].locked) ||
        (id.kind == Kind::Via && b.fixed_vias[id.index].locked) ||
        (id.kind == Kind::Arc && l.arcs[id.index].locked)) return Reason::Locked;
    int net = parts.front().net;
    const auto& name = b.nets[net].name;
    if (intent.locked_nets.contains(net) || intent.locked_net_names.contains(name)) return Reason::Locked;
    if (intent.tuned_nets.contains(net) || intent.tuned_net_names.contains(name) ||
        (!paired && (intent.diff_pair_nets.contains(net) || intent.diff_pair_net_names.contains(name))))
        return Reason::Protected;
    for (const auto& p : parts) {
        auto matches = [&](const auto& rule) {
            return (rule.net < 0 || rule.net == net) && (rule.layer < 0 || p.span.contains(rule.layer));
        };
        auto segment = [&](const ProtectedSegment& s) {
            return matches(s) && gap(p, {net, p.span, Shape::capsule(s.a, s.b, 0)}) <= std::max(0.0, s.tol_um);
        };
        auto joint = [&](const ProtectedJunction& j) {
            return matches(j) && gap(p, {net, p.span, Shape::circle(j.pos, 0)}) <= std::max(0.0, j.radius_um);
        };
        if (std::ranges::any_of(intent.locked_segments, segment) ||
            std::ranges::any_of(intent.locked_junctions, joint)) return Reason::Locked;
        if (std::ranges::any_of(intent.tuned_segments, segment) ||
            std::ranges::any_of(intent.teardrop_junctions, joint) ||
            (!paired && std::ranges::any_of(intent.coupled_pair_segments, segment))) return Reason::Protected;
    }
    return {};
}

double clearance(const Board& b, const RouterOptions& opt, const detail::PolicyContext& policy,
                 const Piece& a, const Piece& other) {
    if (a.net == other.net) {
        if (a.drill > 0 && other.drill > 0)
            return std::max(0.0, opt.hole_gap(true) + (a.drill + other.drill) / 2 - a.shape.r - other.shape.r);
        if (a.drill > 0 && other.obstacle && other.obstacle->multilayer) return 0.001;
        return -1;
    }
    double need = detail::net_clearance(b, a.net, opt);
    if (const auto* s = other.obstacle) {
        using K = Static::Kind;
        if ((s->kind == K::ViaKeepout && a.shape.kind != Shape::Kind::Circle) ||
            (s->kind == K::WireKeepout && a.shape.kind == Shape::Kind::Circle)) return -1;
        if (s->kind == K::Edge || s->rule_area) return s->clearance;
        if (s->kind == K::MaskKeepout)
            return a.shape.kind == Shape::Kind::Circle ? std::max(s->clearance, s->mask_via_clearance) : s->clearance;
        need = std::max(need, s->clearance);
    } else {
        need = std::max(need, detail::net_clearance(b, other.net, opt));
    }
    if (policy.active && other.net >= 0) {
        const auto common = other.span.is_default() ? a.span : other.span;
        auto type = [](const Piece& p) {
            if (const auto* s = p.obstacle)
                return detail::static_item_dru_type(s->kind, s->multilayer, false, 0, s->pad_hole);
            return p.shape.kind == Shape::Kind::Circle ? DruItemType::Via : DruItemType::Track;
        };
        need = policy.effective_pair_clearance_span(a.net, other.net, std::max(a.span.from, common.from),
                                                   std::min(a.span.to, common.to), a.shape, other.shape, need,
                                                   opt.clearance_margin_um, type(a), type(other));
    }
    // Express drill rules as additional required copper-to-copper separation.
    if (a.drill > 0) need = std::max(need, opt.hole_clearance_um + a.drill / 2 - a.shape.r);
    if (other.drill > 0) need = std::max(need, opt.hole_clearance_um + other.drill / 2 - other.shape.r);
    if (a.drill > 0 && other.drill > 0)
        need = std::max(need, opt.hole_gap(false) + (a.drill + other.drill) / 2 - a.shape.r - other.shape.r);
    return need;
}

PnsId static_id(const Static& s, std::size_t& edge) {
    if (s.pad_index >= 0) return {Kind::Pad, std::size_t(s.pad_index)};
    if (s.pad_clearance_index >= 0) return {Kind::PadClearance, std::size_t(s.pad_clearance_index)};
    if (s.keepout_index >= 0) return {Kind::Keepout, std::size_t(s.keepout_index)};
    return {Kind::Edge, edge++};
}

void add_planes(Board& b) {
    for (const auto& plane : b.planes) {
        auto& zone = b.keepouts.emplace_back();
        zone.layer = plane.layer;
        zone.allowed_net = plane.net;
        zone.shape = Shape::polygon(plane.outline, plane.windows);
    }
}

struct WorkLimit {};

struct Gesture {
    const PnsLayout& base;
    const PnsRules& rules;
    const RouterOptions& options;
    RouterOptions opt;
    detail::PolicyContext policy;
    PnsId root;
    bool flipped;
    std::vector<Static> walls;
    Scene original;
    std::map<int, PnsId> mates;
    std::map<PnsId, Reason> blocked;
    std::map<PnsId, PnsId> owner;
    std::map<PnsId, std::set<PnsId>> groups;
    std::size_t steps = 0, exact_queries = 0, pushed_segments = 0;

    double spacing(const Piece& a, const Piece& b) {
        if (exact_queries == rules.max_queries) throw WorkLimit{};
        ++exact_queries;
        return gap(a, b);
    }

    Gesture(const PnsLayout& l, const PnsRules& r, const RouterOptions& o, PnsId id, bool flip)
        : base(l), rules(r), options(o), opt(detail::with_margin(o)),
          policy(detail::PolicyContext::build(l.board, opt)), root(id), flipped(flip) {
        const auto& b = base.board;
        Board fixed = b;
        fixed.fixed_wires.clear();
        fixed.fixed_vias.clear();
        add_planes(fixed);
        if (!o.protected_areas.empty()) apply_protected_areas(fixed, o.protected_areas);
        walls = detail::build_static_items(fixed, opt);
        std::size_t edge = 0;
        for (const auto& s : walls)
            original[static_id(s, edge)].push_back({s.net, {s.layer, s.layer}, s.shape, 0, {}, &s});
        for (const auto& pair : r.pairs) {
            mates[b.fixed_wires[pair.p].net] = {Kind::Track, pair.n};
            mates[b.fixed_wires[pair.n].net] = {Kind::Track, pair.p};
        }
        auto intent = rules.intent;
        intent.auto_protect_existing_copper = false;
        intent = collect_protected_intent(b, {}, options, intent);
        KiCadPcb names;
        for (const auto& net : b.nets) names.nets.push_back({int(names.nets.size()) + 1, net.name});
        for (const auto& pair : discover_diff_pairs_by_name(names)) {
            intent.diff_pair_net_names.insert(pair.net_p);
            intent.diff_pair_net_names.insert(pair.net_n);
        }
        auto add = [&](Kind kind, std::size_t count) {
            for (std::size_t i = 0; i < count; ++i) {
                PnsId key{kind, i};
                auto& parts = original[key];
                parts = pieces(l, key);
                if (auto reason = guard(l, key, parts, intent, mates.contains(parts.front().net)))
                    blocked.emplace(key, *reason);
            }
        };
        add(Kind::Track, b.fixed_wires.size());
        add(Kind::Arc, l.arcs.size());
        add(Kind::Via, b.fixed_vias.size());
    }

    // Follow actual copper contacts, including vias in the middle of a wire
    // and branches that have no pad. Never infer connectivity from net alone.
    const std::set<PnsId>& group(PnsId seed) {
        if (owner.contains(seed)) return groups.at(owner.at(seed));
        auto& ids = groups[seed];
        ids.insert(seed);
        std::vector<PnsId> queue{seed};
        auto join = [&](PnsId id) {
            if (ids.insert(id).second) queue.push_back(id);
        };
        for (std::size_t i = 0; i < queue.size(); ++i) {
            owner[queue[i]] = seed;
            const auto& parts = original.at(queue[i]);
            const auto net = parts.front().net;
            if (mates.contains(net)) join(mates.at(net));
            for (const auto& [id, other] : original)
                if (copper(id) && !ids.contains(id) && other.front().net == net && touches(parts, other))
                    join(id);
        }
        return ids;
    }
};

bool pinned(const Board& b, const FixedWire& w, Vec2 p) {
    for (const auto& pad : b.pads) {
        if (pad.net != w.net) continue;
        for (const auto& s : pad.copper)
            if ((s.layer < 0 || s.layer == w.layer) && dist_point_shape(p, s.shape) < w.width / 2) return true;
    }
    return false;
}

// Move the span rigidly except at pad landings. Set successive 45-degree
// bends back by pitch * tan(22.5 degrees) to keep the diagonal gap as well
// as the straight gap. Flipping exchanges the long and short approach.
void bend(const Gesture& g, FixedWire& w, Vec2 delta) {
    auto& pts = w.pts;
    const auto a = pts.front(), z = pts.back();
    const bool left = pinned(g.base.board, w, a), right = pinned(g.base.board, w, z);
    for (auto& p : pts) p = snap(p + delta);
    if (!left && !right) return;
    if (pts.size() != 2 || norm(z - a) <= 3 * norm(delta)) {
        if (left) pts.insert(pts.begin(), a);
        if (right) pts.push_back(z);
        return;
    }
    const double length = norm(z - a);
    const auto axis = (z - a) * (1 / length);
    const auto normal = delta * (1 / norm(delta));
    const auto origin = g.original.at(g.root).front().shape.a;
    const double pitch = dot(a - origin, normal);
    auto inset = [](double distance) {
        return std::ceil(distance * (std::sqrt(2.0) - 1) * 1000) / 1000;
    };
    double setback = inset(pitch);
    if (g.mates.contains(w.net)) {
        const auto& mate = g.base.board.fixed_wires[g.mates.at(w.net).index];
        const double other = dot(mate.pts.front() - origin, normal);
        // Round the spacing between the legs outwards, independently of
        // the distance from the initiating track.
        if (pitch > other) setback = inset(other) + inset(pitch - other);
    }
    // Opposite point orders describe the same physical pair.
    const bool mirror = g.flipped != (axis.x < 0 || (axis.x == 0 && axis.y < 0));
    auto run = [&](bool start) {
        return std::clamp(length * (start == mirror ? 0.30 : 0.20) - setback, 0.0, length * 0.32);
    };
    const double rise = std::abs(cross(axis, delta));
    const auto u = snap(a + axis * run(true)), v = snap(z - axis * run(false));
    pts.clear();
    if (left) {
        pts.push_back(a);
        pts.push_back(u);
        pts.push_back(snap(u + axis * rise + delta));
    } else pts.push_back(snap(a + delta));
    if (right) {
        pts.push_back(snap(v - axis * rise + delta));
        pts.push_back(v);
        pts.push_back(z);
    } else pts.push_back(snap(z + delta));
    pts.erase(std::unique(pts.begin(), pts.end(), same), pts.end());
}

void place(const Gesture& g, PnsLayout& out, PnsId id, Vec2 delta) {
    if (id.kind == Kind::Track) {
        auto& w = out.board.fixed_wires[id.index];
        w = g.base.board.fixed_wires[id.index];
        bend(g, w, delta);
    } else if (id.kind == Kind::Via) {
        out.board.fixed_vias[id.index].pos = snap(g.base.board.fixed_vias[id.index].pos + delta);
    } else {
        auto& a = out.arcs[id.index].arc;
        a = g.base.arcs[id.index].arc;
        a.start = snap(a.start + delta);
        a.mid = snap(a.mid + delta);
        a.end = snap(a.end + delta);
    }
}

// Detour a straight run around the support box of a local obstacle.
// Project the four corners into the run frame so either posture works
// for vertical and free-angle runs as well.
bool walk(FixedWire& wire, const Piece& obstacle, double need, bool flipped) {
    auto box = obstacle.shape.bbox();
    if (obstacle.arc) {
        for (const auto& chord : obstacle.arc->chords(true))
            box.add(Shape::capsule(chord.start_um, chord.end_um, chord.width_um / 2).bbox());
    }
    for (std::size_t i = 1; i < wire.pts.size(); ++i) {
        const auto a = wire.pts[i - 1], b = wire.pts[i];
        const Piece run{wire.net, {wire.layer, wire.layer}, Shape::capsule(a, b, wire.width / 2)};
        if (gap(run, obstacle) >= need) continue;
        const double length = norm(b - a);
        const auto axis = (b - a) * (1 / length);
        const Vec2 normal = Vec2{-axis.y, axis.x} * (flipped ? -1 : 1);
        Box frame;
        for (double x : {box.x0, box.x1})
            for (double y : {box.y0, box.y1}) {
                const auto p = Vec2{x, y} - a;
                frame.add(Vec2{dot(p, axis), dot(p, normal)});
            }
        frame = frame.inflated(need + wire.width / 2 + 0.002);
        const double h = frame.y1;
        if (frame.x0 <= h || frame.x1 + h >= length) return false;
        auto point = [&](double x, double y) { return snap(a + axis * x + normal * y); };
        wire.pts.insert(wire.pts.begin() + i, {point(frame.x0 - h, 0), point(frame.x0, h),
                                                point(frame.x1, h), point(frame.x1 + h, 0)});
        return true;
    }
    return false;
}

std::optional<PnsBlocker> check_pair(Gesture& g, const PnsPair& pair, const Scene& scene) {
    const PnsId p{Kind::Track, pair.p}, n{Kind::Track, pair.n};
    const auto& a = scene.at(p);
    const auto& b = scene.at(n);
    const int pn = a.front().net, nn = b.front().net;
    PnsBlocker failure{n, nn, Reason::PairGap, 0, b.front().shape.a};
    if (a.size() != b.size() || a.front().span != b.front().span) return failure;
    const bool reverse = dot(a.front().shape.b - a.front().shape.a, b.front().shape.b - b.front().shape.a) < 0;
    for (std::size_t k = 0; k < a.size(); ++k) {
        const auto& x = a[k];
        const auto& y = b[reverse ? b.size() - 1 - k : k];
        const auto axis = x.shape.b - x.shape.a;
        const double pitch = (x.shape.r + y.shape.r) + double(pair.gap_nm) / 1000;
        for (auto point : {y.shape.a, y.shape.b}) {
            const double error = std::abs(std::abs(cross(axis, point - x.shape.a)) / norm(axis) - pitch);
            // Rounding offset bend vertices to the nm lattice can widen a
            // diagonal by up to one nm. Never round a shortfall away.
            if (error > 0.001 + kZeroGap) {
                failure.location = point;
                failure.deficit_nm = -reserve(-error);
                return failure;
            }
        }
        for (const auto& other : b) {
            const auto slack = reserve(g.spacing(x, other)) - pair.gap_nm;
            if (slack < 0) {
                failure.location = snap(witness(x, other));
                failure.deficit_nm = -slack;
                return failure;
            }
        }
    }
    double skew = double(pair.fixed_skew_nm) / 1000;
    for (const auto& [id, parts] : scene) {
        if (!copper(id)) continue;
        for (const auto& part : parts) {
            if (part.net != pn && part.net != nn) continue;
            const double length = part.arc ? part.arc->length_um() : norm(part.shape.b - part.shape.a);
            skew += part.net == pn ? length : -length;
        }
    }
    const Nm magnitude = -reserve(-std::abs(skew));
    if (magnitude > pair.max_skew_nm) {
        failure.kind = Reason::Skew;
        failure.deficit_nm = magnitude - pair.max_skew_nm;
        return failure;
    }
    return {};
}

// Rebuild the verifier input independently from the layout. Native arcs
// stay arcs. A moved via must inherit the instance's actual drill span.
std::optional<PnsBlocker> certify(const Gesture& g, const PnsLayout& next, const Scene& scene,
                                  const std::vector<PnsId>& moved) {
    const auto& b = g.base.board;
    Board fixed = b;
    add_planes(fixed);
    RouteResult before, after;
    before.nets.resize(b.nets.size());
    after.nets.resize(b.nets.size());
    after.fixed_wire_removed.resize(b.fixed_wires.size());
    after.fixed_via_removed.resize(b.fixed_vias.size());
    for (const auto& a : g.base.arcs) before.nets[a.net].arcs.push_back(a.arc);
    for (const auto& a : next.arcs) after.nets[a.net].arcs.push_back(a.arc);
    std::map<int, PnsId> affected;
    for (auto id : moved) {
        const int net = scene.at(id).front().net;
        affected.try_emplace(net, id);
        // A whole-net check alone misses a detached branch, isolated via
        // or loss of one of two separate same-net pours.
        for (const auto& [other, old] : g.original) {
            if (other == id || old.front().net != net) continue;
            if (touches(g.original.at(id), old) && !touches(scene.at(id), scene.at(other)))
                return PnsBlocker{other, net, Reason::Connectivity, 0, old.front().shape.a};
        }
        if (id.kind == Kind::Track) {
            const auto& w = next.board.fixed_wires[id.index];
            after.fixed_wire_removed[id.index] = 1;
            after.nets[net].wires.push_back({w.layer, w.width, w.pts});
        } else if (id.kind == Kind::Via) {
            const auto& v = next.board.fixed_vias[id.index];
            after.fixed_via_removed[id.index] = 1;
            int pad = v.padstack;
            if (v.layer_from >= 0 || v.layer_to >= 0 || v.kind != ViaKind::Through) {
                auto stack = b.vias[pad];
                stack.layer_from = v.layer_from;
                stack.layer_to = v.layer_to;
                stack.kind = v.kind;
                pad = int(fixed.vias.size());
                fixed.vias.push_back(stack);
            }
            after.nets[net].vias.push_back({pad, v.pos});
        }
    }
    auto strict = g.options;
    // Cancel the verifier's 1 nm file tolerance, leaving only the same
    // sub-picometre roundoff allowance used by reserve().
    strict.clearance_margin_um += 0.001 - 1e-9;
    strict.routed_margin_um += 0.001 - 1e-9;
    const auto violations = verify_routes(fixed, after, strict);
    if (!violations.empty()) {
        const auto& v = violations.front();
        const int net = v.net_b >= 0 ? v.net_b : v.net_a;
        for (const auto& [id, parts] : scene)
            if (parts.front().net == net && copper(id))
                return PnsBlocker{id, net, Reason::Verification, 0, v.where};
        return PnsBlocker{g.root, net, Reason::Verification, 0, v.where};
    }
    for (const auto& [net, id] : affected)
        if (copper_connected(b, before, net, true) && !copper_connected(fixed, after, net, true))
            return PnsBlocker{id, net, Reason::Connectivity, 0, scene.at(id).front().shape.a};
    return {};
}

struct Collision {
    PnsBlocker blocker;
    PnsId source;
    const Piece* obstacle;
    double need;
};

// Resolve the tightest constraint first. Stable source and blocker IDs
// break ties, including ties between the bends of a multi-segment wire.
std::optional<Collision> scan(Gesture& g, const Scene& scene, const std::map<PnsId, std::size_t>& depth,
                              std::optional<Nm>& margin) {
    margin.reset();
    std::optional<Collision> hit;
    for (const auto& [id, level] : depth) {
        for (const auto& [other, parts] : scene) {
            if (depth.contains(other) && std::pair{depth.at(other), other} <= std::pair{level, id}) continue;
            for (const auto& x : scene.at(id)) {
                for (const auto& y : parts) {
                    if (!spans_overlap(x.span, y.span)) continue;
                    const double need = clearance(g.base.board, g.opt, g.policy, x, y);
                    if (need < 0) continue;
                    const double distance = g.spacing(x, y);
                    const Nm room = need == 0 && distance <= kZeroGap ? std::min<Nm>(-1, reserve(distance))
                                                                     : reserve(distance - need);
                    if (!margin || room < *margin) margin = room;
                    if (room < 0 && (!hit || -room > hit->blocker.deficit_nm)) {
                        PnsBlocker detail{other, y.net, Reason::Clearance, -room, snap(witness(x, y))};
                        hit = Collision{detail, id, &y, need};
                    }
                }
            }
        }
    }
    return hit;
}

struct Trial {
    PnsLayout layout;
    PnsPreview result;
};

Trial attempt(Gesture& g, Vec2 delta, PnsMode mode, bool insert = false) {
    Trial trial{g.base, {}};
    auto& [next, result] = trial;
    Scene scene = g.original;
    std::map<PnsId, std::size_t> depth;
    std::map<PnsId, Nm> offsets;
    const auto direction = delta * (1 / norm(delta));
    PnsId seed = g.root;
    std::size_t level = 0;
    const Nm goal = std::llround(norm(delta) * 1000);
    Nm progress = 0;
    Nm travel = 0;
    PnsBlocker why{seed, scene.at(seed).front().net, Reason::Invalid, 0, scene.at(seed).front().shape.a};
    auto reject = [&](Reason reason) {
        why.kind = reason;
        result.blocker = why;
        result.moved.clear();
        return std::move(trial);
    };
    // A long cursor jump must not transport free copper straight through
    // the next track. Advance at most to the nearest foreign centreline,
    // resolving the whole ripple before advancing the cursor again.
    auto advance = [&] {
        Nm stride = goal - progress;
        const auto& selected = g.group(g.root);
        for (auto id : selected) {
            for (const auto& [other, parts] : scene) {
                if (selected.contains(other)) continue;
                for (const auto& x : scene.at(id))
                    for (const auto& y : parts) {
                        if (!spans_overlap(x.span, y.span)) continue;
                        if (clearance(g.base.board, g.opt, g.policy, x, y) < 0) continue;
                        const Nm distance = reserve(g.spacing(x, y) + x.shape.r + y.shape.r);
                        stride = std::min(stride, std::max<Nm>(1, distance));
                    }
            }
        }
        progress += stride;
        travel = progress;
        seed = g.root;
        level = 0;
    };
    // A new run already has its final ends. Start with a collision scan.
    // Use the normal for victim motion. Do not move the new run's net.
    if (insert) {
        progress = goal;
        depth[seed] = 0;
    } else if (mode == PnsMode::Walkaround) progress = travel = goal;
    else advance();
    bool detour = insert;
    for (;;) {
        if (g.steps >= g.rules.max_steps) return reject(Reason::Steps);
        ++g.steps;
        if (!detour) {
            for (auto id : g.group(seed)) {
                if (g.blocked.contains(id)) {
                    if (id != seed) why = {id, scene.at(id).front().net, Reason::Locked, 0, scene.at(id).front().shape.a};
                    return reject(g.blocked.at(id));
                }
                if (level && id.kind == Kind::Track) {
                    const auto count = g.original.at(id).size();
                    if (count > g.rules.max_pushed_segments - g.pushed_segments) throw WorkLimit{};
                    g.pushed_segments += count;
                }
                depth[id] = level;
                offsets[id] = travel;
                place(g, next, id, level == 0 && progress == goal ? delta : snap(direction * (double(travel) / 1000)));
                scene[id] = pieces(next, id);
                for (const auto& p : scene[id])
                    if (!valid(p.shape.a) || !valid(p.shape.b) || (p.arc && !valid(p.arc->mid_um)) ||
                        (id.kind == Kind::Track && same(p.shape.a, p.shape.b))) return reject(Reason::Invalid);
            }
        }
        for (const auto& pair : g.rules.pairs) {
            if (!depth.contains({Kind::Track, pair.p})) continue;
            if (auto failure = check_pair(g, pair, scene)) {
                why = *failure;
                return reject(why.kind);
            }
        }
        const auto hit = scan(g, scene, depth, result.margin_nm);
        if (!hit) {
            if (progress == goal) break;
            advance();
            continue;
        }
        why = hit->blocker;
        seed = why.blocker_id;
        if (mode == PnsMode::Walkaround) {
            if (hit->source.kind != Kind::Track ||
                !walk(next.board.fixed_wires[hit->source.index], *hit->obstacle, hit->need, g.flipped))
                return reject(why.kind);
            scene[hit->source] = pieces(next, hit->source);
            detour = true;
            continue;
        }
        detour = false;
        if (!copper(seed) || (insert && scene.at(seed).front().net == scene.at(g.root).front().net))
            return reject(why.kind);
        if (g.blocked.contains(seed)) return reject(g.blocked.at(seed));
        level = depth.contains(seed) ? depth.at(seed) : depth.at(hit->source) + 1;
        if (level == 0 || g.group(seed).contains(hit->source)) return reject(why.kind);
        if (level > g.rules.max_depth) return reject(Reason::Depth);
        // Positions are always rebuilt from mouse-down. Integer offsets
        // only increase, even when two neighbours constrain the same run.
        travel = offsets[seed] + why.deficit_nm;
        if (travel > limit) return reject(Reason::Invalid);
    }
    for (const auto& [id, d] : depth) result.moved.push_back(id);
    if (auto failure = certify(g, next, scene, result.moved)) {
        why = *failure;
        return reject(why.kind);
    }
    if (!insert) result.applied_um = delta;
    return trial;
}

}  // namespace

PnsShoveEngine::PnsShoveEngine(PnsLayout layout, PnsRules rules, RouterOptions options)
    : current_(std::move(layout)), rules_(std::move(rules)), options_(std::move(options)) {}

PnsPreview PnsShoveEngine::preview(PnsId selected, Vec2 delta, PnsMode mode) try {
    cancel();
    PnsPreview invalid;
    invalid.blocker = PnsBlocker{selected, -1, Reason::Invalid, 0, {}};
    if (!valid(delta) || same(snap(delta), {}) || !copper(selected) || !valid_layout(current_, rules_, options_))
        return invalid;
    Gesture g(current_, rules_, options_, selected, flipped_);
    if (!g.original.contains(selected) || !g.policy.errors.empty()) return invalid;
    delta = snap(delta);
    Trial best;
    try {
        best = attempt(g, delta, mode);
        if (mode == PnsMode::HugAndPush && !best.result.legal() && !g.blocked.contains(selected)) {
            // Find the last legal position before the wall. Every sample gets
            // its own cascade and independent certificate, sharing one budget.
            Nm lo = 0, hi = std::llround(std::max(std::abs(delta.x), std::abs(delta.y)) * 1000);
            const double extent = double(hi);
            while (lo + 1 < hi && g.steps < rules_.max_steps) {
                const Nm mid = (lo + hi) / 2;
                auto sample = attempt(g, snap(delta * (double(mid) / extent)), mode);
                if (sample.result.legal()) {
                    best = std::move(sample);
                    lo = mid;
                } else hi = mid;
            }
            best.result.search_truncated = lo + 1 < hi;
        }
        if (best.result.legal()) draft_ = std::move(best.layout);
    } catch (const WorkLimit&) {
        // An earlier legal hug sample cannot authorize a truncated search.
        best.result = {};
        best.result.blocker = PnsBlocker{selected, -1, Reason::WorkLimit, 0, {}};
    }
    best.result.steps = g.steps;
    best.result.exact_queries = g.exact_queries;
    best.result.pushed_segments = g.pushed_segments;
    return best.result;
} catch (const std::invalid_argument&) {
    // Invalid named protection area or malformed geometry from an importer.
    PnsPreview invalid;
    invalid.blocker = PnsBlocker{selected, -1, Reason::Invalid, 0, {}};
    return invalid;
}

PnsPreview PnsShoveEngine::preview_insert(const FixedWire& wire, PnsMode mode) {
    cancel();
    const PnsId id{Kind::Track, current_.board.fixed_wires.size()};
    PnsPreview invalid;
    invalid.blocker = PnsBlocker{id, wire.net, Reason::Invalid, 0, {}};
    auto base = current_;
    base.board.fixed_wires.push_back(wire);
    if (wire.locked || !valid_layout(base, rules_, options_)) return invalid;
    const auto axis = wire.pts.back() - wire.pts.front();
    if (same(axis, {})) return invalid;
    const Vec2 normal = Vec2{-axis.y, axis.x} * (flipped_ ? -1 : 1);
    Gesture g(base, rules_, options_, id, flipped_);
    if (!g.policy.errors.empty()) return invalid;
    try {
        // With fixed ends, hug the obstacle first. Push if the detour cannot fit.
        auto trial = attempt(g, normal, mode == PnsMode::HugAndPush ? PnsMode::Walkaround : mode, true);
        if (mode == PnsMode::HugAndPush && !trial.result.legal())
            trial = attempt(g, normal, PnsMode::PushAndShove, true);
        if (trial.result.legal()) draft_ = std::move(trial.layout);
        trial.result.steps = g.steps;
        trial.result.exact_queries = g.exact_queries;
        trial.result.pushed_segments = g.pushed_segments;
        return trial.result;
    } catch (const WorkLimit&) {
        invalid.blocker->kind = Reason::WorkLimit;
        return invalid;
    }
}

void PnsShoveEngine::cancel() { draft_.reset(); }

void PnsShoveEngine::flip_posture() {
    cancel();
    flipped_ = !flipped_;
}

bool PnsShoveEngine::commit() {
    if (!draft_) return false;
    history_.push_back(std::move(current_));
    current_ = std::move(*draft_);
    cancel();
    return true;
}

bool PnsShoveEngine::undo() {
    cancel();
    if (history_.empty()) return false;
    current_ = std::move(history_.back());
    history_.pop_back();
    return true;
}

}  // namespace kr
