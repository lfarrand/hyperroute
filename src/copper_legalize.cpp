// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/copper_legalize.hpp"
#include "kr/geometry.hpp"

#include <algorithm>
#include <limits>
#include <map>
#include <set>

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
void project_sweep(Mesh& m, const Layout& l, Nm trust) {
    auto before = m.nodes;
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
Mesh solve(const Mesh& m, const Layout& l, Nm trust, unsigned sweeps) {
    std::vector<Row> rows;
    for (auto& pair : m.pairs(l, 3 * trust)) {
        auto extra = linearize(m, pair, 3 * trust);
        rows.insert(rows.end(), extra.begin(), extra.end());
    }
    std::vector<Vec2> dual(m.nodes.size());
    auto primal = [&](Index i) {
        auto clip = [&](double v) { return std::clamp(v, -double(trust), double(trust)); };
        return Vec2{clip(dual[i].x), clip(dual[i].y)};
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
    // A movable endpoint can widen a channel. Only immutable pinches
    // and proven empty via cells veto the current topology.
    for (auto& cut : result.audit.overfull)
        if (anchored(l.features[cut.a]) && anchored(l.features[cut.b])) return result;
    for (auto& p : result.audit.probes)
        if (p.room == Room::NoRoomVia) return result;
    if (opt.subdivide_um && stats.pbd_residual_pairs) {
        subdivide(l, m, 1000 * opt.subdivide_um);
        m = Mesh(l);
    }
    for (unsigned i = 0; i < opt.pbd_sweeps && !m.pairs(l).empty(); ++i) {
        Mesh trial = m;
        project_sweep(trial, l, opt.trust_radius_nm);
        if (!trial.contained(l) || merit(trial, l) >= merit(m, l)) break;
        m = std::move(trial);
    }
    auto score = merit(m, l);
    stats.pbd_residual_pairs = score.second;
    Nm radius = opt.trust_radius_nm;
    for (unsigned i = 0; i < opt.sqp_steps && score.second && radius; ++i) {
        Mesh trial = solve(m, l, radius, opt.dual_sweeps);
        auto next = merit(trial, l);
        if (trial.contained(l) && next < score) {
            m = std::move(trial);
            score = next;
            radius = std::min(opt.trust_radius_nm, radius * 2);
        } else
            radius /= 2;
    }
    stats.sqp_residual_pairs = score.second;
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

std::string RelaxRescueTelemetry::json() const {
    return "{\"relaxed_routed\":" + std::to_string(relaxed_routed) +
           ",\"pbd_residual_pairs\":" + std::to_string(pbd_residual_pairs) +
           ",\"sqp_residual_pairs\":" + std::to_string(sqp_residual_pairs) +
           ",\"cut_overfull_count\":" + std::to_string(cut_overfull_count) +
           ",\"legal_kept\":" + std::to_string(legal_kept) +
           ",\"final_routed\":" + std::to_string(final_routed) + "}";
}
} // namespace kr
