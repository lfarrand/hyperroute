// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/copper_legalize.hpp"
#include "kr/geometry.hpp"
#include "kr/bypass_reserve.hpp"
#include "kr/copper_connected.hpp"
#include "kr/regional_stack_si.hpp"
#include "existing.hpp"
#include "obstacles.hpp"

#include <algorithm>
#include <limits>
#include <map>
#include <set>
#include <stdexcept>

namespace kr {
namespace {
using namespace cuts;
using exact::Point;
constexpr Nm limit = 1'000'000'000;
constexpr Index none = std::numeric_limits<Index>::max();
Vec2 xy(Point p) { return {double(p.x), double(p.y)}; }
struct Node {
    Point p;
    bool fixed;
};
struct Part {
    Index a, b, owner;
    Mask layers;
    int net;
    Nm width; // zero for outline segments
};
struct Pair {
    Part a, b;
    Nm required; // twice the required centreline distance
};

struct Mesh {
    std::vector<Node> nodes;
    std::vector<Part> parts;
    std::vector<Index> order;
    // Board trials index only the contacts within reach of a moving node.
    std::optional<std::vector<Pair>> contacts;
    explicit Mesh(const Layout& l) {
        // A via and all incident endpoints share one degree of freedom.
        // At fixed joints the entire group is anchored.
        std::map<std::pair<int, Point>, Index> ids;
        auto node = [&](Point p, int net, bool fixed) {
            Index id = nodes.size();
            if (net) id = ids.emplace(std::pair{net, p}, id).first->second;
            if (id == nodes.size()) nodes.push_back({p, fixed});
            nodes[id].fixed |= fixed;
            order.push_back(id);
            return id;
        };
        Index owner = 0;
        for (auto& f : l.features) {
            Index id = node(f.p, f.net, f.fixed || f.kind != Kind::Via);
            parts.push_back({id, id, owner++, f.layers, f.net, 2 * f.radius});
        }
        for (auto& w : l.wires) {
            Index prev = none;
            for (Point p : w.path) {
                Index id = node(p, w.net, w.fixed);
                if (prev != none) parts.push_back({prev, id, owner, w.layer, w.net, w.width});
                prev = id;
            }
            ++owner;
        }
        Index first = nodes.size();
        for (Point p : l.outline) nodes.push_back({p, true});
        for (Index i = first; i < nodes.size(); ++i)
            parts.push_back({i, i + 1 == nodes.size() ? first : i + 1, none, l.layers, 0, 0});
    }
    void save(Layout& l) const {
        Index i = 0;
        for (auto& f : l.features) f.p = nodes[order[i++]].p;
        for (auto& w : l.wires)
            for (auto& p : w.path) p = nodes[order[i++]].p;
    }
    std::vector<Pair> pairs(const Layout& l, Nm margin = 0) const {
        std::vector<Pair> result;
        if (contacts) {
            for (const auto& pair : *contacts) {
                auto [a, b, r] = pair;
                if (cuts::detail::too_close(nodes[a.a].p, nodes[a.b].p, nodes[b.a].p, nodes[b.b].p,
                                            r + 2 * margin))
                    result.push_back(pair);
            }
            return result;
        }
        for (Index i = 0; i < parts.size(); ++i) {
            auto a = parts[i];
            if (!a.width) break;
            Point p = nodes[a.a].p, q = nodes[a.b].p;
            for (Index j = i + 1; j < parts.size(); ++j) {
                auto b = parts[j];
                if (!(a.layers & b.layers) || (a.net && a.net == b.net)) continue;
                Nm gap = b.width ? l.gap(a.net, b.net) : l.edge_clearance;
                Nm r = a.width + b.width + 2 * gap;
                Point u = nodes[b.a].p, v = nodes[b.b].p;
                auto near = [&](Nm d) { return cuts::detail::too_close(p, q, u, v, d); };
                if (near(r + 2 * margin)) result.push_back({a, b, r});
            }
        }
        return result;
    }
    bool contained(const Layout& l) const {
        // The board verifier checks all rings and cutouts after the solve.
        if (contacts) return true;
        for (auto& p : parts)
            if (p.width && (!cuts::detail::inside(l.outline, nodes[p.a].p) ||
                            !cuts::detail::inside(l.outline, nodes[p.b].p)))
                return false;
        return true;
    }
};

// A closest-point constraint distributes its normal to the two endpoints
// of the supporting segment using the frozen barycentric weights.
struct Row {
    Index point, a, b;
    Vec2 n;
    double t, rhs, lambda = 0;
    template <class F> void terms(F apply) const {
        apply(point, n);
        apply(a, n * (t - 1));
        apply(b, n * (-t));
    }
};
std::vector<Row> linearize(const Mesh& m, const Pair& pair, Nm reach) {
    std::vector<Row> rows;
    auto project = [&](Index id, Part seg, double sign) {
        Vec2 p = xy(m.nodes[id].p), a = xy(m.nodes[seg.a].p), b = xy(m.nodes[seg.b].p);
        Vec2 d = b - a;
        double t = dot(d, d) ? std::clamp(dot(p - a, d) / dot(d, d), 0., 1.) : 0.;
        Vec2 offset = p - (a + d * t);
        double length = norm(offset);
        double deficit = double(pair.required) * 0.5 - length;
        if (deficit < -double(reach) - 0.00001) return;
        Vec2 normal = length    ? offset * (1 / length)
                      : norm(d) ? Vec2{-d.y, d.x} * (1 / norm(d))
                                : Vec2{sign, 0};
        // A small interior target protects the integer snap. The exact
        // predicates alone decide whether an iterate is accepted.
        rows.push_back({id, seg.a, seg.b, normal, t, deficit + 2});
    };
    project(pair.a.a, pair.b, 1);
    if (pair.a.a != pair.a.b) project(pair.a.b, pair.b, 1);
    if (pair.b.a != pair.b.b || pair.a.a != pair.a.b) {
        project(pair.b.a, pair.a, -1);
        if (pair.b.b != pair.b.a) project(pair.b.b, pair.a, -1);
    }
    return rows;
}

Point move_node(Point p, Vec2 delta, Nm trust) {
    auto add = [&](Nm x, double dx) {
        return std::clamp(x + static_cast<Nm>(std::llround(std::clamp(dx, -double(trust), double(trust)))),
                          -limit, limit);
    };
    return {add(p.x, delta.x), add(p.y, delta.y)};
}
void project_sweep(Mesh& m, const Layout& l, Nm trust, const std::vector<Node>& origin) {
    const auto& before = origin;
    for (auto& pair : m.pairs(l)) {
        for (const auto& row : linearize(m, pair, 0)) {
            double weight = 0, residual = double(pair.required) * 0.5 + 2;
            row.terms([&](Index i, Vec2 g) {
                if (!m.nodes[i].fixed) weight += dot(g, g);
                residual -= dot(g, xy(m.nodes[i].p));
            });
            // The row normal and barycentric weights were computed before
            // this pair's first projection. Re-evaluate the current gap.
            if (!weight || residual <= 0) continue;
            row.terms([&](Index i, Vec2 g) {
                if (m.nodes[i].fixed) return;
                Vec2 shift = xy(m.nodes[i].p) - xy(before[i].p) + g * (residual / weight);
                m.nodes[i].p = move_node(before[i].p, shift, trust);
            });
        }
    }
}

// Dual of min 1/2 ||d||^2 with A d >= b and a box. For a fixed lambda
// the primal minimizer is clip(A^T lambda). The coordinate gradient is
// b_i - A_i d and its Lipschitz bound is ||A_i||^2, even at a box face.
Mesh solve(const Mesh& m, const Layout& l, Nm trust, unsigned sweeps,
           const std::vector<Node>& origin, Nm radius) {
    std::vector<Row> rows;
    // Limit the solve to the active nodes and the next 12 contacts.
    // Rebuild the set after each step. The verifier checks the entire board.
    auto pairs = m.pairs(l, 3 * trust);
    std::vector<bool> active(m.nodes.size());
    auto mark = [&](const Pair& pair, std::vector<bool>& nodes) {
        for (Index i : {pair.a.a, pair.a.b, pair.b.a, pair.b.b})
            if (!m.nodes[i].fixed) nodes[i] = true;
    };
    for (auto& pair : m.pairs(l)) mark(pair, active);
    auto touches = [&](const Pair& pair) {
        return active[pair.a.a] || active[pair.a.b] || active[pair.b.a] || active[pair.b.b];
    };
    for (int hop = 0; hop < 12; ++hop) {
        auto next = active;
        for (auto& pair : pairs)
            if (touches(pair)) mark(pair, next);
        if (active == next) break;
        active.swap(next);
    }
    for (auto& pair : pairs) {
        if (!touches(pair)) continue;
        auto extra = linearize(m, pair, 3 * trust);
        rows.insert(rows.end(), extra.begin(), extra.end());
    }
    std::vector<Vec2> dual(m.nodes.size());
    auto primal = [&](Index i) {
        const Vec2 offset = xy(m.nodes[i].p) - xy(origin[i].p);
        auto clip = [&](double v, double d) {
            return std::clamp(v, std::max(-double(trust), -double(radius) - d),
                              std::min(double(trust), double(radius) - d));
        };
        return Vec2{clip(dual[i].x, offset.x), clip(dual[i].y, offset.y)};
    };
    for (unsigned it = 0; it < sweeps; ++it)
        for (auto& row : rows) {
            double residual = row.rhs, weight = 0;
            row.terms([&](Index i, Vec2 g) {
                if (m.nodes[i].fixed) return;
                residual -= dot(g, primal(i));
                weight += dot(g, g);
            });
            if (!weight) continue;
            double change = std::max(-row.lambda, residual / weight);
            row.lambda += change;
            row.terms([&](Index i, Vec2 g) {
                if (!m.nodes[i].fixed) dual[i] = dual[i] + g * change;
            });
        }
    Mesh trial = m;
    for (Index i = 0; i < m.nodes.size(); ++i) trial.nodes[i].p = move_node(m.nodes[i].p, primal(i), trust);
    return trial;
}

// Exact integer merit, in half-nanometres. Count alone cannot distinguish
// two intermediate iterates on a ladder where every contact is still active.
std::pair<Nm, Index> merit(const Mesh& m, const Layout& l) {
    auto pairs = m.pairs(l);
    Nm sum = 0;
    for (auto& [a, b, r] : pairs) {
        Nm lo = 0, hi = r;
        while (lo + 1 < hi) {
            Nm mid = (lo + hi) / 2;
            if (cuts::detail::too_close(m.nodes[a.a].p, m.nodes[a.b].p, m.nodes[b.a].p, m.nodes[b.b].p, mid))
                hi = mid;
            else
                lo = mid;
        }
        sum += r - lo;
    }
    return {sum, pairs.size()};
}

void subdivide(Layout& l, const Mesh& mesh, Nm step) {
    std::set<std::pair<Index, Index>> active;
    for (auto& pair : mesh.pairs(l))
        for (auto p : {pair.a, pair.b}) active.emplace(p.owner, p.a);
    Index part = l.features.size();
    for (auto& w : l.wires) {
        std::vector<Point> path{w.path.front()};
        for (Index i = 1; i < w.path.size(); ++i) {
            auto& seg = mesh.parts[part++];
            Point a = w.path[i - 1], b = w.path[i];
            if (!w.fixed && active.contains({seg.owner, seg.a})) {
                Nm count = std::min<Nm>(4096, static_cast<Nm>(std::ceil(norm(xy(a) - xy(b)) / double(step))));
                for (Nm k = 1; k < count; ++k)
                    path.push_back({a.x + (b.x - a.x) * k / count, a.y + (b.y - a.y) * k / count});
            }
            path.push_back(b);
        }
        w.path = std::move(path);
    }
}

void realize(Mesh& m, const Layout& l, const RelaxRescueOptions& opt, RelaxRescueTelemetry& stats) {
    const auto origin = m.nodes;
    for (unsigned i = 0; i < opt.pbd_sweeps && !m.pairs(l).empty(); ++i) {
        Mesh trial = m;
        project_sweep(trial, l, opt.trust_radius_nm, origin);
        if (!trial.contained(l) || merit(trial, l) >= merit(m, l)) break;
        m = std::move(trial);
    }
    auto score = merit(m, l);
    stats.pbd_residual_pairs = score.second;
    Nm radius = opt.trust_radius_nm;
    for (unsigned i = 0; i < opt.sqp_steps && score.second && radius; ++i) {
        Mesh trial = solve(m, l, radius, opt.dual_sweeps, origin, opt.trust_radius_nm);
        auto next = merit(trial, l);
        if (trial.contained(l) && next < score) {
            m = std::move(trial);
            score = next;
            radius = std::min(opt.trust_radius_nm, radius * 2);
        } else
            radius /= 2;
    }
    stats.sqp_residual_pairs = score.second;
}

bool valid_board(const Layout& l) {
    if (cuts::detail::validate(l) != Status::Ok || l.outline.empty()) return false;
    const auto& ring = l.outline;
    for (Index i = 0; i < ring.size(); ++i) {
        Index next = (i + 1) % ring.size();
        if (ring[i] == ring[next]) return false;
        for (Index j = i + 1; j < ring.size(); ++j) {
            auto hit = exact::crossing(ring[i], ring[next], ring[j], ring[(j + 1) % ring.size()]);
            bool adjacent = j == next || (j + 1) % ring.size() == i;
            if (hit != (adjacent ? exact::Crossing::Touch : exact::Crossing::Apart)) return false;
        }
    }
    return true;
}
bool anchored(const Feature& f) { return f.kind != Kind::Via || f.fixed; }
bool unchanged(const Layout& a, const Layout& b) {
    if (!valid_board(b) || a.outline != b.outline || a.layers != b.layers || a.clearance != b.clearance ||
        a.min_width != b.min_width || a.edge_clearance != b.edge_clearance || a.overrides != b.overrides)
        return false;
    auto fixed = [](Layout l) {
        std::erase_if(l.features, [](auto& f) { return !anchored(f); });
        std::erase_if(l.wires, [](auto& w) { return !w.fixed; });
        return l;
    };
    return fixed(a) == fixed(b);
}
bool preserved(const Layout& a, const Layout& b, bool all) {
    auto labels = [](const Layout& l, bool every) {
        auto comp = cuts::detail::components(l);
        std::vector<Index> ids;
        Index i = 0;
        for (auto& f : l.features) {
            if (every || anchored(f)) ids.push_back(comp[i]);
            ++i;
        }
        for (auto& w : l.wires) {
            if (every || w.fixed) ids.push_back(comp[i]);
            ++i;
        }
        return ids;
    };
    auto before = labels(a, all), after = labels(b, all);
    std::map<Index, Index> mapping;
    for (Index i = 0; i < before.size(); ++i)
        if (mapping.emplace(before[i], after[i]).first->second != after[i]) return false;
    return true;
}

auto cost(const Layout& l) {
    Index vias = 0;
    double length = 0;
    for (auto& f : l.features) vias += f.kind == Kind::Via;
    for (auto& w : l.wires)
        for (Index i = 1; i < w.path.size(); ++i) length += norm(xy(w.path[i]) - xy(w.path[i - 1]));
    return std::pair{vias, length};
}

void drop_conflicts(Layout& l, const Audit& audit) {
    std::set<Index> drop;
    Mesh mesh(l);
    for (auto& pair : mesh.pairs(l))
        for (auto& p : {pair.a, pair.b}) drop.insert(p.owner);
    for (auto& cut : audit.overfull) {
        for (Index i = 0; i < l.wires.size(); ++i) {
            auto& w = l.wires[i];
            if (w.layer == cut.layer && std::find(cut.nets.begin(), cut.nets.end(), w.net) != cut.nets.end())
                drop.insert(l.features.size() + i);
        }
    }
    for (Index i = l.wires.size(); i-- > 0;)
        if (!l.wires[i].fixed && drop.contains(l.features.size() + i))
            l.wires.erase(l.wires.begin() + static_cast<std::ptrdiff_t>(i));
    for (Index i = l.features.size(); i-- > 0;)
        if (!anchored(l.features[i]) && drop.contains(i)) {
            l.features.erase(l.features.begin() + static_cast<std::ptrdiff_t>(i));
            for (auto& f : l.features)
                for (auto& k : f.cell)
                    if (k > i) --k;
        }
}
} // namespace

std::size_t copper_violations(const Layout& l) {
    if (!valid_board(l)) return none;
    Mesh mesh(l);
    return mesh.pairs(l).size() + !mesh.contained(l);
}
std::size_t copper_connections(const Layout& l) {
    if (cuts::detail::validate(l) != Status::Ok) return 0;
    auto comp = cuts::detail::components(l);
    std::set<Index> seen;
    Index count = 0;
    for (Index i = 0; i < l.features.size(); ++i)
        if (l.features[i].kind == Kind::Pad && l.features[i].net && !seen.insert(comp[i]).second) ++count;
    return count;
}

CopperLegalization legalize_copper(const Layout& input, const RelaxRescueOptions& opt) {
    CopperLegalization result;
    auto& l = result.layout;
    l = input;
    auto& stats = result.telemetry;
    result.audit = audit_cuts(l, opt.cuts);
    if (result.audit.status != Status::Ok) return result;
    if (!valid_board(l) || opt.trust_radius_nm <= 0 || opt.trust_radius_nm > limit || opt.subdivide_um < 0 ||
        opt.subdivide_um > limit) {
        result.audit.status = Status::InvalidInput;
        return result;
    }
    stats.relaxed_routed = copper_connections(l);
    stats.cut_overfull_count = result.audit.overfull.size();
    Mesh m(l);
    stats.pbd_residual_pairs = stats.sqp_residual_pairs = m.pairs(l).size();
    // A crossing can move even when both pads are fixed.
    for (const auto& cut : result.audit.overfull)
        if (cut.immutable) return result;
    for (const auto& probe : result.audit.probes) {
        if (probe.room != Room::NoRoomVia) continue;
        // The probe held every blocker fixed. Repeat it without movable
        // wires. A second movable via makes the fixed-cell proof uncertain.
        if (std::any_of(l.features.begin(), l.features.end(), [&](const Feature& f) {
                return &f != &l.features[probe.via] && !anchored(f);
            })) continue;
        auto fixed = l;
        std::erase_if(fixed.wires, [](const Wire& w) { return !w.fixed; });
        if (via_room(fixed, probe.via, opt.cuts.probe_boxes).room == Room::NoRoomVia) return result;
    }
    if (opt.subdivide_um && stats.pbd_residual_pairs) {
        subdivide(l, m, 1000 * opt.subdivide_um);
        m = Mesh(l);
    }
    realize(m, l, opt, stats);
    m.save(l);
    result.certified = copper_violations(l) == 0 && preserved(input, l, true);
    if (result.certified) stats.legal_kept = stats.final_routed = copper_connections(l);
    return result;
}

bool run_relax_rescue_pipeline(Layout& live, const RelaxRoute& route, RelaxRescueTelemetry& stats,
                               const RelaxRescueOptions& opt) {
    stats = {};
    if (!route || copper_violations(live)) return false;
    Index base = copper_connections(live);
    stats.final_routed = base;
    Layout copy = live;
    for (unsigned pct : {60u, 80u}) {
        route(copy, pct);
        if (!unchanged(live, copy)) return false;
    }
    auto trial = legalize_copper(copy, opt);
    stats = trial.telemetry;
    stats.final_routed = base;
    if (trial.audit.status != Status::Ok) return false;
    if (!trial.certified) {
        drop_conflicts(trial.layout, trial.audit);
        if (copper_violations(trial.layout) || !preserved(live, trial.layout, false)) trial.layout = live;
        stats.legal_kept = copper_connections(trial.layout);
    }
    auto& candidate = trial.layout;
    route(candidate, 100);
    if (!unchanged(live, candidate) || copper_violations(candidate) || !preserved(live, candidate, false))
        return false;
    Index count = copper_connections(candidate);
    if (count < base || (count == base && cost(candidate) >= cost(live))) return false;
    live = std::move(candidate);
    stats.final_routed = count;
    return true;
}


namespace {
// Keep the mesh in nanometres. Reject coordinates outside the exact predicates.
Nm nm(double value) {
    if (!std::isfinite(value) || std::abs(value) > 1e6) throw std::out_of_range("Copper is outside the mesh.");
    return std::llround(value * 1000);
}
Point point(Vec2 p) { return {nm(p.x), nm(p.y)}; }
Mask layer_mask(int layer) {
    if (layer >= 64) throw std::out_of_range("The layer index exceeds 63.");
    return layer < 0 ? ~Mask{} : Mask{1} << layer;
}

struct BoardMesh {
    Layout layout;
    std::vector<Nm> drills;
    std::vector<bool> fixed_nets;
    std::vector<Nm> gaps;
    std::vector<kr::detail::StaticItem> obstacles;
    kr::detail::SpatialIndex index;
    RouterOptions rules;
    double reach = 0, extra = 0;
    std::set<std::pair<int, Point>> anchors;

    BoardMesh(const Board& b, const RouteResult& result, const RouterOptions& opt)
        : rules(kr::detail::with_margin(opt)) {
        extra = kr::detail::static_extra_margin(b, rules);
        auto& l = layout;
        for (Index i = 0; i < result.nets.size(); ++i) {
            const int net = static_cast<int>(i);
            const auto& route = result.nets[i];
            const auto& name = b.nets[i].name;
            const bool fixed = route.fanout ||
                std::find(opt.protected_nets.begin(), opt.protected_nets.end(), name) != opt.protected_nets.end();
            fixed_nets.push_back(fixed);
            const double gap = kr::detail::routed_clearance(b, net, rules);
            gaps.push_back(nm(gap));
            reach = std::max(reach, gap + rules.clearance_margin_um);
            for (auto& via : route.vias) {
                auto& v = b.vias.at(static_cast<Index>(via.padstack));
                auto span = effective_via_span(b, v);
                Mask mask = 0;
                for (int z = span.from; z <= span.to; ++z) mask |= layer_mask(z);
                l.features.push_back({point(via.pos), nm(v.diameter / 2), net + 1, mask, Kind::Via, fixed});
                drills.push_back(nm(v.drill));
            }
            for (auto& w : route.wires) {
                if (w.pts.size() < 2) throw std::out_of_range("A wire needs two points.");
                Wire wire{{}, nm(w.width), net + 1, layer_mask(w.layer), fixed};
                for (auto p : w.pts) wire.path.push_back(point(p));
                l.wires.push_back(std::move(wire));
            }
        }
        for (auto& pad : b.pads) anchors.emplace(pad.net + 1, point(pad.pos));
        obstacles = kr::detail::build_static_items(kr::detail::board_as_written(b, result), rules);
        std::vector<Box> boxes;
        for (auto& o : obstacles) {
            boxes.push_back(o.shape.bbox());
            reach = std::max({reach, o.clearance, o.mask_via_clearance});
        }
        reach = std::max({reach, rules.hole_clearance_um, rules.hole_gap(false)});
        index.build(boxes, 1000);
    }

    // Freeze the contact list for one trust box. Include neighbours on both
    // sides of a pinch so that the dual solve can move a ladder as a unit.
    Mesh build(Nm trust) const {
        Mesh m(layout);
        auto& pairs = m.contacts.emplace();
        std::vector<Box> boxes;
        for (auto& a : m.parts) {
            for (Index k : {a.a, a.b})
                if (anchors.contains({a.net, m.nodes[k].p})) m.nodes[k].fixed = true;
            Box box;
            box.add(xy(m.nodes[a.a].p) * 0.001);
            box.add(xy(m.nodes[a.b].p) * 0.001);
            boxes.push_back(box.inflated(double(a.width) * 0.0005));
        }
        kr::detail::SpatialIndex tracks;
        tracks.build(boxes, 1000);
        const Nm margin = 3 * trust;
        for (Index i = 0; i < m.parts.size(); ++i) {
            const Part a = m.parts[i];
            const Point p = m.nodes[a.a].p, q = m.nodes[a.b].p;
            const bool via = a.owner < drills.size();
            const Nm drill = via ? drills[a.owner] : 0;
            const Nm gap = gaps[a.net - 1];
            const Box area = boxes[i].inflated(reach + double(margin) * 0.001 + 0.01);
            tracks.query(area, [&](int j) {
                if (static_cast<Index>(j) <= i) return;
                auto b = m.parts[j];
                if (!(a.layers & b.layers)) return;
                const Nm other = b.owner < drills.size() ? drills[b.owner] : 0;
                Nm need = 0;
                if (a.net != b.net) {
                    need = a.width + b.width + 2 * std::max(gap, gaps[b.net - 1]);
                    Nm hole = 2 * nm(rules.hole_clearance_um);
                    if (drill) need = std::max(need, drill + b.width + hole);
                    if (other) need = std::max(need, other + a.width + hole);
                }
                if (drill && other)
                    need = std::max(need, drill + other + 2 * nm(rules.hole_gap(a.net == b.net)));
                if (need && cuts::detail::too_close(p, q, m.nodes[b.a].p, m.nodes[b.b].p, need + 2 * margin))
                    pairs.push_back({a, b, need});
            });
            index.query(area, [&](int j) {
                using K = kr::detail::StaticItem::Kind;
                const auto& o = obstacles[j];
                if (!(a.layers & layer_mask(o.layer)) || (via && o.kind == K::WireKeepout) ||
                    (!via && o.kind == K::ViaKeepout)) return;
                const bool own = o.net == a.net - 1;
                if (own && !o.drill) return;
                double space = std::max(double(gap) * 0.001 + extra,
                                        o.clearance);
                if (o.kind == K::Edge || o.rule_area || o.drill) space = o.clearance;
                if (o.kind == K::MaskKeepout) space = via ? o.mask_via_clearance : o.clearance;
                const Nm width = nm(2 * o.shape.r);
                Nm need = own ? 0 : a.width + width + 2 * nm(space);
                if (o.drill && drill)
                    need = std::max(need, drill + nm(o.drill) + 2 * nm(rules.hole_gap(own)));
                if (!need) return;
                auto edge = [&](Vec2 u, Vec2 v) {
                    Point x = point(u), y = point(v);
                    if (!cuts::detail::too_close(p, q, x, y, need + 2 * margin)) return;
                    Index k = m.nodes.size();
                    m.nodes.push_back({x, true});
                    if (x != y) m.nodes.push_back({y, true});
                    pairs.push_back({a, {k, m.nodes.size() - 1, none, a.layers, 0, width}, need});
                };
                const Shape& s = o.shape;
                if (s.kind == Shape::Kind::Polygon) {
                    for (Index k = 0; k < s.pts.size(); ++k) edge(s.pts[k], s.pts[(k + 1) % s.pts.size()]);
                } else {
                    edge(s.a, s.kind == Shape::Kind::Circle ? s.a : s.b);
                }
            });
        }
        return m;
    }

    void save(RouteResult& trial) const {
        Index vi = 0, wi = 0;
        for (auto& net : trial.nets) {
            for (auto& v : net.vias) {
                Point p = layout.features[vi++].p;
                if (point(v.pos) != p) v.pos = xy(p) * 0.001;
            }
            for (auto& w : net.wires) {
                auto& path = layout.wires[wi++].path;
                if (path.size() == w.pts.size() &&
                    std::equal(path.begin(), path.end(), w.pts.begin(), [](Point a, Vec2 b) { return a == point(b); }))
                    continue;
                w.pts.clear();
                for (auto p : path) w.pts.push_back(xy(p) * 0.001);
            }
        }
    }
};
} // namespace

bool legalize_copper(const Board& board, RouteResult& result, const RouterOptions& rules,
                     RelaxRescueTelemetry& stats, const RelaxRescueOptions& opt) {
    // A skipped or incomplete check must not inherit a count from another trial.
    stats.cut_overfull_count.reset();
    if (result.nets.size() != board.nets.size() || board.layers.size() > 64 || opt.trust_radius_nm <= 0 ||
        opt.trust_radius_nm > limit || opt.subdivide_um < 0 || opt.subdivide_um > limit) return false;
    try {
        const auto deadline = kr::detail::router_deadline(rules);
        bool cancelled = false;
        const auto stopped = [&] {
            cancelled = cancelled || (rules.cancel && rules.cancel()) ||
                        (deadline && kr::detail::router_clock_now(rules) > *deadline);
            return cancelled;
        };
        if (stopped()) return false;
        BoardMesh model(board, result, rules);
        // The mesh contains only routed wires and vias. Check the original
        // board and the trial together, before subdivision adds free nodes.
        auto audit = cuts::detail::board_precheck(board, result, rules, opt.cuts,
                                                  model.fixed_nets, opt.cut_work_limit, stopped);
        if (stopped()) return false;
        if (audit) {
            stats.cut_overfull_count = audit->overfull;
            const auto& candidates = audit->fixed_candidates;
            if (!candidates.empty()) {
                // Confirm the conflict under the original rules and the
                // verifier's tolerance. Only immutable copper can veto a trial.
                const auto fixed = [&](int net) {
                    if (net < 0) return true;
                    const auto& n = result.nets.at(net);
                    return model.fixed_nets.at(net) || (n.vias.empty() && n.wires.empty());
                };
                for (const auto& v : verify_routes(board, result, rules))
                    if (v.clearance && (candidates.contains(v.net_a) || candidates.contains(v.net_b)) &&
                        fixed(v.net_a) && fixed(v.net_b)) return false;
            }
        }
        auto mesh = model.build(opt.trust_radius_nm);
        if (opt.subdivide_um) {
            subdivide(model.layout, mesh, opt.subdivide_um * 1000);
            mesh = model.build(opt.trust_radius_nm);
        }
        if (stopped()) return false;
        RelaxRescueTelemetry pass;
        realize(mesh, model.layout, opt, pass);
        stats.pbd_residual_pairs += pass.pbd_residual_pairs;
        stats.sqp_residual_pairs += pass.sqp_residual_pairs;
        mesh.save(model.layout);
        RouteResult trial = result;
        model.save(trial);
        if (!verify_routes(board, trial, rules).empty()) return false;
        if (rules.regional_stacks && !audit_regional_stack(board, trial, *rules.regional_stacks).legal()) return false;
        auto before = kr::detail::joined_pad_groups(board, result);
        auto after = kr::detail::joined_pad_groups(board, trial);
        std::map<int, int> joined;
        for (Index i = 0; i < before.size(); ++i)
            if (before[i] >= 0 && joined.emplace(before[i], after[i]).first->second != after[i]) return false;
        for (Index i = 0; i < trial.nets.size(); ++i) {
            const auto& n = trial.nets[i];
            if (n.complete() && n.connections && !n.fanout && !n.connections_off_board &&
                !copper_connected(board, trial, static_cast<int>(i), true)) return false;
        }
        if (stopped()) return false;
        result = std::move(trial);
        return true;
    } catch (const std::out_of_range&) {
        return false;
    }
}

std::string RelaxRescueTelemetry::json() const {
    return "{\"relaxed_routed\":" + std::to_string(relaxed_routed) +
           ",\"pbd_residual_pairs\":" + std::to_string(pbd_residual_pairs) +
           ",\"sqp_residual_pairs\":" + std::to_string(sqp_residual_pairs) +
           ",\"cut_overfull_count\":" + (cut_overfull_count ? std::to_string(*cut_overfull_count) : "null") +
           ",\"legal_kept\":" + std::to_string(legal_kept) +
           ",\"final_routed\":" + std::to_string(final_routed) + "}";
}
} // namespace kr
