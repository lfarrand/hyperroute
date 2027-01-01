// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/placement_lower_bound.hpp"

#include <algorithm>
#include <iterator>
#include <limits>
#include <queue>
#include <set>
#include <stdexcept>
#include <utility>

namespace kr {
namespace {
using I = PlacementNm;
using Point = PlacementPoint;
using Polygon = PlacementPolygon;
using Part = PlacementFootprint;
using Board = PlacementSnapshot;
using Skip = std::set<std::string>;

I add(I a, I b) {
    if ((b > 0 && a > std::numeric_limits<I>::max() - b) || (b < 0 && a < std::numeric_limits<I>::min() - b))
        throw std::overflow_error("placement sum");
    return a + b;
}
I neg(I a) {
    if (a == std::numeric_limits<I>::min()) throw std::overflow_error("placement negation");
    return -a;
}
I product(I a, I b) {
    if (b < 0) return product(neg(a), neg(b));
    if (b && (a > std::numeric_limits<I>::max() / b || a < std::numeric_limits<I>::min() / b))
        throw std::overflow_error("placement product");
    return a * b;
}
I span(I a, I b) { return add(std::max(a, b), neg(std::min(a, b))); }

template <class F> void orientations(const Part& p, Point origin, F visit) {
    for (unsigned i = 0; i < 4; ++i) {
        if (!(p.rotations & (1u << i))) continue;
        visit(PlacementPose{origin, i, p.pose.back});
        if (p.allow_flip) visit(PlacementPose{origin, i, !p.pose.back});
    }
}

struct Extent {
    Point low, high;
    void include(Point p) {
        low = {std::min(low.x, p.x), std::min(low.y, p.y)};
        high = {std::max(high.x, p.x), std::max(high.y, p.y)};
    }
};
struct Net {
    I weight = 1;
    std::vector<std::pair<const Part*, Point>> pins;
};
using Nets = std::map<std::string, Net>;
Nets collect(const Board& board, const Skip& skip) {
    Nets nets;
    for (const auto& [name, w] : board.weights) {
        if (w < 0) throw std::invalid_argument("negative HPWL weight");
        nets[name].weight = w;
    }
    for (const auto& [ref, p] : board.parts) {
        if (skip.contains(ref)) continue;
        for (const auto& [id, pin] : p.pins)
            if (!pin.net.empty()) nets[pin.net].pins.emplace_back(&p, pin.local);
    }
    return nets;
}
I hpwl(const Nets& nets) {
    I cost = 0;
    for (const auto& [name, n] : nets) {
        if (!n.weight || n.pins.size() < 2) continue;
        const auto& [part, offset] = n.pins.front();
        Point first = placement_world(part->pose, offset);
        Extent e{first, first};
        for (const auto& [p, q] : n.pins) e.include(placement_world(p->pose, q));
        cost = add(cost, product(n.weight, add(span(e.high.x, e.low.x), span(e.high.y, e.low.y))));
    }
    return cost;
}

// For one axis, a pin offset in [a,b] requires H >= X+a and
// X >= L-b. H >= L prevents a negative span when envelopes intersect.
// Each inequality v >= u + k gives a dual arc u -> v of cost -k.
// Minimizing sum w(H-L) supplies w units at L and demands w at H.
// Conservation at X eliminates the free translation. All fixed pins use
// one common origin (the entire potential system may translate freely).
class Dual {
    struct Arc {
        std::size_t to, reverse;
        I capacity, cost;
    };
    std::vector<std::vector<Arc>> graph{3};  // source, sink, fixed origin
    std::vector<std::pair<std::size_t, std::size_t>> forward;
    I supply = 0;
    std::size_t node() {
        graph.emplace_back();
        return graph.size() - 1;
    }
    void arc(std::size_t u, std::size_t v, I capacity, I cost) {
        forward.emplace_back(u, graph[u].size());
        graph[u].push_back({v, graph[v].size(), capacity, cost});
        graph[v].push_back({u, graph[u].size() - 1, 0, neg(cost)});
    }
    // Successive shortest augmenting paths. Label correction handles signed
    // costs including residual arcs. The initial graph is acyclic and a
    // shortest augmentation preserves absence of negative residual cycles.
public:
    I solve(std::vector<I>& flow) {
        I remaining = supply;
        I value = 0;
        const auto count = graph.size();
        std::vector<std::pair<std::size_t, std::size_t>> parent(count);
        while (remaining) {
            std::vector<std::optional<I>> distance(count);
            std::vector<bool> queued(count);
            std::queue<std::size_t> q;
            distance[0] = 0;
            q.push(0);
            while (!q.empty()) {
                const auto u = q.front();
                q.pop();
                queued[u] = false;
                for (std::size_t i = 0; i < graph[u].size(); ++i) {
                    const Arc& e = graph[u][i];
                    if (!e.capacity) continue;
                    I d = add(*distance[u], e.cost);
                    if (distance[e.to] && *distance[e.to] <= d) continue;
                    distance[e.to] = d;
                    parent[e.to] = {u, i};
                    if (!queued[e.to]) q.push(e.to);
                    queued[e.to] = true;
                }
            }
            I amount = remaining;
            for (std::size_t v = 1; v; v = parent[v].first) {
                auto [u, i] = parent[v];
                amount = std::min(amount, graph[u][i].capacity);
            }
            for (std::size_t v = 1; v; v = parent[v].first) {
                auto [u, i] = parent[v];
                Arc& e = graph[u][i];
                e.capacity -= amount;
                graph[v][e.reverse].capacity += amount;
            }
            value = add(value, product(neg(distance[1].value()), amount));
            remaining -= amount;
        }
        for (const auto& [u, i] : forward) {
            const auto& e = graph[u][i];
            flow.push_back(graph[e.to][e.reverse].capacity);
        }
        return value;
    }

    bool verify(const std::vector<I>& flow, I claimed) const {
        if (flow.size() != forward.size() || claimed < 0) return false;
        std::vector<I> balance(graph.size());
        balance[0] = supply;
        balance[1] = neg(supply);
        I cost = 0;
        for (std::size_t k = 0; k < flow.size(); ++k) {
            auto [u, i] = forward[k];
            const auto& e = graph[u][i];
            const I f = flow[k];
            if (f < 0 || f > e.capacity) return false;
            balance[u] = add(balance[u], neg(f));
            balance[e.to] = add(balance[e.to], f);
            cost = add(cost, product(f, e.cost));
        }
        return cost == neg(claimed) && std::all_of(balance.begin(), balance.end(), [](I v) { return !v; });
    }

    Dual(const Nets& nets, RotationModel model, I Point::* coord) {
        if (model != RotationModel::Fixed && model != RotationModel::Any)
            throw std::invalid_argument("invalid rotation model");
        std::map<const Part*, std::size_t> nodes;
        for (const auto& [name, n] : nets) {
            if (!n.weight || n.pins.size() < 2) continue;
            const auto l = node(), h = node();
            supply = add(supply, n.weight);
            arc(0, l, n.weight, 0);
            arc(h, 1, n.weight, 0);
            arc(l, h, n.weight, 0);
            for (const auto& [p, offset] : n.pins) {
                auto pose = p->pose;
                std::size_t x = 2;
                if (!p->locked) {
                    pose.origin = {};
                    auto [it, inserted] = nodes.try_emplace(p);
                    if (inserted) it->second = node();
                    x = it->second;
                }
                Point current = placement_world(pose, offset);
                Extent e{current, current};
                if (!p->locked && model == RotationModel::Any) {
                    if (!(p->rotations & (1u << pose.turns)))
                        throw std::invalid_argument("current rotation outside domain");
                    orientations(*p, {}, [&](PlacementPose r) { e.include(placement_world(r, offset)); });
                }
                // No arc incident to a net endpoint can carry more than w.
                arc(l, x, n.weight, e.high.*coord);
                arc(x, h, n.weight, neg(e.low.*coord));
            }
        }
    }
};

}  // namespace

PlacementPoint placement_world(PlacementPose pose, Point p) {
    if (pose.turns > 3) throw std::invalid_argument("invalid quarter turn");
    if (pose.back) p.x = neg(p.x);
    for (unsigned i = 0; i < pose.turns; ++i) p = {neg(p.y), p.x};
    return {add(pose.origin.x, p.x), add(pose.origin.y, p.y)};
}
PlacementNm placement_distance(Point a, Point b) { return add(span(a.x, b.x), span(a.y, b.y)); }

PlacementNm placement_hpwl(const Board& board) { return hpwl(collect(board, {})); }

namespace {
PlacementBound describe(const Nets& nets) {
    PlacementBound result;
    for (const auto& [name, n] : nets) {
        if (!n.weight)
            result.zero_weight.push_back(name);
        else if (n.pins.size() < 2)
            result.omitted.push_back(name);
        else
            result.weights_used[name] = n.weight;
    }
    result.unconstrained = result.weights_used.empty();
    result.achieved_hpwl = hpwl(nets);
    return result;
}
}  // namespace

bool verify_placement_bound(const Board& board, RotationModel model, const PlacementBound& r) {
    try {
        const auto nets = collect(board, {});
        const auto expected = describe(nets);
        if (r.weights_used != expected.weights_used || r.omitted != expected.omitted ||
            r.zero_weight != expected.zero_weight || r.unconstrained != expected.unconstrained ||
            r.achieved_hpwl != expected.achieved_hpwl || r.lower_bound != add(r.x, r.y) ||
            r.lower_bound < 0 || r.lower_bound > r.achieved_hpwl)
            return false;
        if (r.gap.has_value() != (r.lower_bound != 0) ||
            (r.gap && (r.gap->numerator != r.achieved_hpwl - r.lower_bound ||
                       r.gap->denominator != r.lower_bound)))
            return false;
        return Dual(nets, model, &Point::x).verify(r.flow_x, r.x) &&
               Dual(nets, model, &Point::y).verify(r.flow_y, r.y);
    } catch (const std::overflow_error&) {
        return false;
    } catch (const std::invalid_argument&) {
        return false;
    }
}

PlacementBound placement_lower_bound(const Board& board, RotationModel model) {
    const auto nets = collect(board, {});
    auto result = describe(nets);
    result.x = Dual(nets, model, &Point::x).solve(result.flow_x);
    result.y = Dual(nets, model, &Point::y).solve(result.flow_y);
    result.lower_bound = add(result.x, result.y);
    if (result.lower_bound > 0)
        result.gap = PlacementBound::Ratio{result.achieved_hpwl - result.lower_bound, result.lower_bound};
    if (!verify_placement_bound(board, model, result))
        throw std::logic_error("invalid placement dual certificate");
    return result;
}

namespace {
std::string topology(const Board& b) {
    std::string key;
    auto field = [&](const std::string& s) { key += std::to_string(s.size()) + ":" + s; };
    for (const auto& [ref, p] : b.parts) {
        field(ref);
        field(std::to_string(p.pins.size()));
        for (const auto& [id, pin] : p.pins) {
            field(id);
            field(pin.identity);
            field(std::to_string(pin.local.x));
            field(std::to_string(pin.local.y));
            field(pin.net);
            field(std::to_string(static_cast<int>(pin.function)));
        }
    }
    return key;
}
Point position(const Board& b, const PlacementPinId& id) {
    const auto& p = b.parts.at(id.ref);
    return placement_world(p.pose, p.pins.at(id.pin).local);
}
I role_cost(const Board& b, const PlacementBindings& targets) {
    I sum = 0;
    for (const auto& [from, to] : targets)
        sum = add(sum, placement_distance(position(b, from), position(b, to)));
    return sum;
}
PlacementBindings infer(const Board& b, const PlacementRoleRules& rules) {
    using F = PinFunction;
    const std::map<F, F> parent{
        {F::Bypass, F::Regulator}, {F::Load, F::Crystal}, {F::Protection, F::Connector}};
    std::map<std::pair<std::string, F>, std::vector<PlacementPinId>> pins;
    for (const auto& [ref, p] : b.parts)
        for (const auto& [id, pin] : p.pins)
            if (!pin.net.empty()) {
                // Bypass capacitors may serve either a regulator output or
                // a supply input on the same rail.
                F role = pin.function == F::Supply ? F::Regulator : pin.function;
                pins[{pin.net, role}].push_back({ref, id});
            }
    PlacementBindings result;
    for (const auto& [key, children] : pins) {
        if (!parent.contains(key.second)) continue;
        auto it = pins.find({key.first, parent.at(key.second)});
        if (it == pins.end()) continue;
        for (const auto& child : children) {
            const auto forced = rules.overrides.find(child);
            std::optional<std::pair<I, PlacementPinId>> best;
            for (const auto& target : it->second) {
                if (child.ref == target.ref || (forced != rules.overrides.end() && forced->second != target))
                    continue;
                auto choice = std::pair{placement_distance(position(b, child), position(b, target)), target};
                if (!best || choice < *best) best = choice;
            }
            if (best) result[child] = best->second;
        }
    }
    for (const auto& [id, target] : rules.overrides)
        if (!result.contains(id)) throw std::invalid_argument("incompatible placement role override");
    return result;
}
}  // namespace

FrozenRoleMap freeze_placement_roles(const Board& b, const PlacementRoleRules& rules) {
    auto targets = infer(b, rules);
    return {rules, topology(b), targets, role_cost(b, targets)};
}
PlacementComparison compare_placement_roles(const FrozenRoleMap& frozen, const Board& b,
                                            const PlacementRoleRules& rules) {
    if (rules != frozen.rules || topology(b) != frozen.topology) return {};
    auto fresh = infer(b, rules);
    if (frozen.reference_cost < 0 || frozen.targets.size() != fresh.size()) return {};
    for (const auto& [id, target] : rules.overrides)
        if (!frozen.targets.contains(id) || frozen.targets.at(id) != target) return {};
    // A saved assignment must still bind compatible pins on the same net.
    try {
        infer(b, {rules.revision, frozen.targets});
    } catch (const std::invalid_argument&) {
        return {};
    }
    return {RoleMapStatus::Ok, frozen.targets.size(), role_cost(b, frozen.targets) - frozen.reference_cost,
            role_cost(b, fresh) - frozen.reference_cost, std::move(fresh)};
}

namespace {
Polygon transform(const Part& p, Polygon vertices) {
    for (auto& v : vertices) v = placement_world(p.pose, v);
    return vertices;
}

// Cross-product sign without subtracting two potentially large products.
int side(Point a, Point b, Point c) {
    I l = product(add(b.x, neg(a.x)), add(c.y, neg(a.y)));
    I r = product(add(b.y, neg(a.y)), add(c.x, neg(a.x)));
    return (l > r) - (l < r);
}
bool between(I a, I b, I x) { return std::min(a, b) <= x && x <= std::max(a, b); }
bool on(Point a, Point b, Point p) { return between(a.x, b.x, p.x) && between(a.y, b.y, p.y); }
bool intersect(Point a, Point b, Point c, Point d) {
    int u = side(a, b, c), v = side(a, b, d), s = side(c, d, a), t = side(c, d, b);
    return (!u && on(a, b, c)) || (!v && on(a, b, d)) || (!s && on(c, d, a)) || (!t && on(c, d, b)) ||
           (u * v < 0 && s * t < 0);
}
bool inside(const Polygon& ring, Point p) {
    bool odd = false;
    Point a = ring.back();
    for (Point b : ring) {
        if ((a.y > p.y) != (b.y > p.y) && (side(a, b, p) > 0) == (b.y > a.y)) odd = !odd;
        a = b;
    }
    return odd;
}
bool edges(const Polygon& p, const Polygon& q) {
    if (p.size() < 3 || q.size() < 3) throw std::invalid_argument("missing placement polygon");
    Point a = p.back();
    for (Point b : p) {
        Point c = q.back();
        for (Point d : q) {
            if (intersect(a, b, c, d)) return true;
            c = d;
        }
        a = b;
    }
    return false;
}
bool collide(const Polygon& p, const Polygon& q) {
    return edges(p, q) || inside(p, q.front()) || inside(q, p.front());
}
bool fits(const Board& board, const Polygon& p) {
    return !edges(board.outline, p) && inside(board.outline, p.front());
}
bool blocks(const std::vector<PlacementZone>& zones, bool back, const Polygon& p) {
    for (const auto& zone : zones)
        if (zone.back.value_or(back) == back && collide(p, zone.vertices)) return true;
    return false;
}
bool contains_point(const Polygon& ring, Point point, bool include_edge) {
    Point a = ring.back();
    for (Point b : ring) {
        if (on(a, b, point) && !side(a, b, point)) return include_edge;
        a = b;
    }
    return inside(ring, point);
}
struct PlacedShape {
    bool back;
    Extent box;
    Polygon body;
    std::vector<Polygon> keepouts, copper;
    std::vector<Point> terminals;
};
bool legal(const Board& board, const Skip& skip) {
    std::vector<PlacedShape> placed;
    for (const auto& [ref, p] : board.parts) {
        if (skip.contains(ref)) continue;
        const auto [a, b] = p.courtyard;
        if (a.x >= b.x || a.y >= b.y || p.pose.turns > 3 ||
            (!p.locked && !(p.rotations & (1u << p.pose.turns))))
            return false;
        const bool back = p.pose.back;
        auto body = transform(p, {a, {a.x, b.y}, b, {b.x, a.y}});
        if (!fits(board, body) || blocks(board.keepouts, back, body)) return false;
        Extent box{body[0], body[0]};
        box.include(body[2]);
        PlacedShape current{back, box, std::move(body), {}, {}, {}};
        for (const auto& [id, pin] : p.pins) {
            Point point = placement_world(p.pose, pin.local);
            if (!contains_point(board.outline, point, false)) return false;
            for (const auto& zone : board.keepouts)
                if (zone.back.value_or(back) == back && contains_point(zone.vertices, point, true))
                    return false;
            current.terminals.push_back(point);
        }
        for (const auto& poly : p.local_copper) {
            auto copper = transform(p, poly);
            if (!fits(board, copper) || blocks(board.keepouts, back, copper)) return false;
            current.copper.push_back(std::move(copper));
        }
        for (std::size_t i = 0; i < p.local_keepouts.size(); ++i) {
            auto zone = placement_keepout(p, i);
            if (!fits(board, zone.vertices) || blocks(board.copper, back, zone.vertices)) return false;
            current.keepouts.push_back(std::move(zone.vertices));
        }
        placed.push_back(std::move(current));
    }
    for (const auto& a : placed) {
        for (const auto& b : placed) {
            if (&a == &b || a.back != b.back) continue;
            if (a.box.low.x < b.box.high.x && b.box.low.x < a.box.high.x && a.box.low.y < b.box.high.y &&
                b.box.low.y < a.box.high.y)
                return false;
            for (const auto& zone : a.keepouts) {
                if (collide(zone, b.body)) return false;
                for (Point pin : b.terminals)
                    if (contains_point(zone, pin, true)) return false;
                for (const auto& copper : b.copper)
                    if (collide(zone, copper)) return false;
            }
        }
    }
    return true;
}
}  // namespace

PlacementZone placement_keepout(const Part& owner, std::size_t index) {
    return {transform(owner, owner.local_keepouts.at(index)), owner.pose.back};
}
bool placement_legal(const Board& board) { return legal(board, {}); }

PlacementCertificate certify_placement_group(const Board& board, const PlacementGrid& grid,
                                             std::uint64_t max_leaves) {
    if (grid.size() < 2 || grid.size() > 6) throw std::invalid_argument("expected 2..6 movable parts");
    Board work = board;
    Skip remaining;
    std::map<std::string, std::set<PlacementPose>> domains;
    for (const auto& [ref, points] : grid) {
        const auto& p = board.parts.at(ref);
        if (p.locked) throw std::invalid_argument("locked group member");
        remaining.insert(ref);
        auto& poses = domains[ref];
        poses.insert(p.pose);
        for (Point point : points) orientations(p, point, [&](PlacementPose pose) { poses.insert(pose); });
    }
    PlacementCertificate result;
    auto consider = [&](I value) {
        if (result.hpwl && value >= *result.hpwl) return;
        result.hpwl = value;
        for (const auto& [ref, poses] : domains) result.poses[ref] = work.parts.at(ref).pose;
    };
    if (placement_legal(board)) consider(placement_hpwl(board));
    // Unassigned parts impose no obstacles. Adding their pins can only
    // expand each bounding box, so both tests are admissible.
    auto visit = [&](auto&& self, auto it) -> void {
        if (result.explored_leaves == max_leaves) return;
        if (it == domains.end()) {
            ++result.explored_leaves;
            if (placement_legal(work)) consider(placement_hpwl(work));
            return;
        }
        if (!legal(work, remaining) || (result.hpwl && hpwl(collect(work, remaining)) >= *result.hpwl)) {
            ++result.pruned_branches;
            return;
        }
        remaining.erase(it->first);
        for (const auto& pose : it->second) {
            work.parts.at(it->first).pose = pose;
            self(self, std::next(it));
            if (result.explored_leaves == max_leaves) break;
        }
        remaining.insert(it->first);
    };
    visit(visit, domains.begin());
    result.search_complete = result.explored_leaves < max_leaves;
    return result;
}

}  // namespace kr
