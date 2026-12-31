// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/interactive_loop_router.hpp"

#include "kr/copper_connected.hpp"
#include "kr/exact_geometry.hpp"
#include "kr/interactive_gloss.hpp"

#include <numbers>
#include <numeric>
#include <stdexcept>

namespace kr {
namespace {

using Point = exact::Point;
struct Node {
    int layer;
    Point p;
    auto operator<=>(const Node&) const = default;
};

double grid(double x) {
    return std::round(x * 1000) / 1000;
}
Point nm(Vec2 p) {
    if (!(std::abs(p.x) < 1e9 && std::abs(p.y) < 1e9)) throw std::invalid_argument("Invalid route coordinate");
    return {std::llround(p.x * 1000), std::llround(p.y * 1000)};
}
Vec2 um(Point p) {
    return {p.x / 1000., p.y / 1000.};
}

KiCadArc curve(const RoutedArc& a) {
    KiCadArc arc;
    arc.start_um = a.start;
    arc.mid_um = a.mid;
    arc.end_um = a.end;
    arc.width_um = a.width;
    return arc;
}

struct Edge {
    Node a, b;
    PnsId id;
    double width;
    bool locked;
    std::optional<KiCadArc> arc = {};
    bool on(Node n) const {
        if (n.layer != a.layer) return false;
        if (arc) return arc->distance_um(um(n.p)) <= kZeroGap;
        return exact::contact(a.p, b.p, n.p, 0) != exact::Contact::Apart;
    }
    Shape shape() const { return Shape::capsule(um(a.p), um(b.p), width / 2); }
    bool hits(const Shape& s) const {
        return arc ? arc->distance_to_shape_um(s) <= width / 2 + kZeroGap : shapes_connect(shape(), s);
    }
    bool touches(const Edge& other) const {
        if (a.layer != other.a.layer) return false;
        if (!other.arc) return hits(other.shape());
        if (!arc) return other.hits(shape());
        return arc->arc_distance_um(*other.arc) <= (width + other.width) / 2 + kZeroGap;
    }
};

void lines(std::vector<Edge>& out, const auto& wire, std::size_t index, bool locked) {
    for (std::size_t i = 1; i < wire.pts.size(); ++i) {
        Vec2 p = wire.pts[i - 1], q = wire.pts[i];
        Node a{wire.layer, nm(p)}, b{wire.layer, nm(q)};
        if (a == b || norm(um(a.p) - p) > kZeroGap || norm(um(b.p) - q) > kZeroGap)
            throw std::invalid_argument("Degenerate or off-grid route");
        out.push_back({a, b, {PnsKind::Track, index}, wire.width, locked});
    }
}

Edge bend(const RoutedArc& arc, std::size_t index, bool locked) {
    if (!std::isfinite(cross(arc.mid - arc.start, arc.end - arc.start)) ||
        !cross(arc.mid - arc.start, arc.end - arc.start) || norm(um(nm(arc.start)) - arc.start) > kZeroGap ||
        norm(um(nm(arc.end)) - arc.end) > kZeroGap)
        throw std::invalid_argument("Invalid arc");
    return {{arc.layer, nm(arc.start)},
            {arc.layer, nm(arc.end)},
            {PnsKind::Arc, index},
            arc.width,
            locked,
            curve(arc)};
}

struct Groups {
    std::vector<std::size_t> parent;
    explicit Groups(std::size_t n) : parent(n) { std::iota(parent.begin(), parent.end(), 0); }
    std::size_t root(std::size_t i) {
        while (parent[i] != i) i = parent[i] = parent[parent[i]];
        return i;
    }
    bool join(std::size_t a, std::size_t b) {
        a = root(a);
        b = root(b);
        parent[a] = b;
        return a != b;
    }
};

// Snap only after certifying the candidate on BOTH integer centre lines.
// Non-integral crossings are contacts, never cutting points.
void split(const Edge& old, const std::vector<Edge>& fresh, std::vector<Edge>& pieces) {
    if (old.locked) {
        pieces.push_back(old);
        return;
    }
    std::set<Node> cuts{old.a, old.b};
    for (const auto& f : fresh) {
        if (old.a.layer != f.a.layer) continue;
        for (auto n : {f.a, f.b})
            if (old.on(n)) cuts.insert(n);
        Vec2 p = um(old.a.p), d = um(old.b.p) - p, q = um(f.a.p), v = um(f.b.p) - q;
        auto cut = [&](Vec2 x) {
            Node n{old.a.layer, nm(x)};
            if (old.on(n) && f.on(n)) cuts.insert(n);
        };
        if (old.arc) {
            if (!f.arc) {
                std::vector<double> ts;
                old.arc->edge_intersections(q, q + v, ts);
                for (double t : ts) cut(old.arc->point_at(t));
            }
        } else if (f.arc) {
            std::vector<double> ts;
            f.arc->edge_intersections(p, p + d, ts);
            for (double t : ts) cut(f.arc->point_at(t));
        } else if (exact::crossing(old.a.p, old.b.p, f.a.p, f.b.p) == exact::Crossing::Cross)
            cut(p + d * (cross(q - p, v) / cross(d, v)));
    }
    if (old.arc) {
        if (cuts.size() == 2) {
            pieces.push_back(old);
            return;
        }
        // Parameterise around the original circle. A subarc's defining
        // midpoint stays on that circle even for a major sweep.
        const auto& arc = *old.arc;
        Vec2 u = arc.mid_um - arc.start_um, v = arc.end_um - arc.start_um;
        const double d = 2 * cross(u, v);
        Vec2 c{(dot(u, u) * v.y - dot(v, v) * u.y) / d, (dot(v, v) * u.x - dot(u, u) * v.x) / d};
        const double sweep = 2 * std::atan2(cross(u, v), dot(u, v - u));
        std::map<double, Node> ordered{{0, old.a}, {1, old.b}};
        for (auto n : cuts)
            if (n != old.a && n != old.b) {
                auto a = um(n.p) - arc.start_um;
                auto angle = std::atan2(cross(a, c), dot(c, c - a));
                if (angle * sweep < 0) angle += std::copysign(2 * std::numbers::pi, sweep);
                ordered.emplace(angle / sweep, n);
            }
        for (auto it = std::next(ordered.begin()); it != ordered.end(); ++it) {
            auto prev = std::prev(it);
            auto part = old;
            part.a = prev->second;
            part.b = it->second;
            part.arc->start_um = um(part.a.p);
            part.arc->end_um = um(part.b.p);
            part.arc->mid_um = arc.point_at((it->first + prev->first) / 2);
            pieces.push_back(std::move(part));
        }
        return;
    }
    std::vector<Node> nodes(cuts.begin(), cuts.end());
    if (old.b < old.a) std::reverse(nodes.begin(), nodes.end());
    for (std::size_t i = 1; i < nodes.size(); ++i)
        pieces.push_back({nodes[i - 1], nodes[i], old.id, old.width, false});
}

// Compare component partitions, not just a single "net complete" flag.
// Each pad owns one vertex across all its shapes. Surviving branch
// segments and every barrel are also terminals, even on unfinished nets.
// Deletion can only split components, so each old root must map to one
// surviving root. Contacts use the same shape tests as copper_connected.
bool preserved(const Board& b, int net, const NetRoute& stroke, const std::vector<Edge>& edges,
               const std::vector<Edge>& fresh, const std::set<std::size_t>& removed) {
    struct Terminal {
        std::size_t id;
        LayerSpan span;
        Shape shape;
    };
    std::vector<Terminal> terminals;
    const auto traces = edges.size() + fresh.size();
    auto count = traces;
    for (int i : b.nets.at(net).pads) {
        for (const auto& cs : b.pads.at(i).copper) terminals.push_back({count, {cs.layer, cs.layer}, cs.shape});
        ++count;
    }
    auto barrel = [&](const auto& v, LayerSpan span) {
        terminals.push_back({count++, span, Shape::circle(v.pos, b.vias.at(v.padstack).diameter / 2)});
    };
    for (const auto& v : b.fixed_vias)
        if (v.net == net) barrel(v, effective_via_span(b, v));
    for (const auto& v : stroke.vias) barrel(v, effective_via_span(b, b.vias.at(v.padstack)));
    Groups before(count), after(count);
    auto connect = [&](std::size_t i, std::size_t j) {
        before.join(i, j);
        if (!removed.contains(i) && !removed.contains(j)) after.join(i, j);
    };
    auto edge = [&](std::size_t i) -> const Edge& {
        return i < edges.size() ? edges[i] : fresh[i - edges.size()];
    };
    for (std::size_t i = 0; i < traces; ++i) {
        const auto& e = edge(i);
        for (std::size_t j = 0; j < i; ++j)
            if (e.touches(edge(j))) connect(i, j);
        for (const auto& t : terminals)
            if ((t.span.is_default() || t.span.contains(e.a.layer)) && e.hits(t.shape)) connect(i, t.id);
    }
    for (const auto& a : terminals)
        for (const auto& z : terminals)
            if (a.id < z.id && spans_overlap(a.span, z.span) && shapes_connect(a.shape, z.shape))
                connect(a.id, z.id);
    std::map<std::size_t, std::size_t> roots;
    for (std::size_t i = 0; i < count; ++i)
        if (!removed.contains(i)) {
            auto [it, inserted] = roots.emplace(before.root(i), after.root(i));
            if (!inserted && it->second != after.root(i)) return false;
        }
    return true;
}

bool guarded(const LoopPolicy& policy, int n, const Net& net) {
    if (auto it = policy.nets.find(n); it != policy.nets.end() && it->second.protected_ring()) return true;
    for (const auto& [name, attr] : policy.classes)
        if (attr.protected_ring() && class_matches(name, net.class_name)) return true;
    for (auto name : {"keep_loop", "is_power_or_gnd_ring", "is_rf_shield_ring"})
        if (class_matches(name, net.class_name)) return true;
    return false;
}

RouteResult copper(const PnsLayout& layout) {
    RouteResult r;
    r.nets.resize(layout.board.nets.size());
    for (const auto& a : layout.arcs) r.nets.at(a.net).arcs.push_back(a.arc);
    return r;
}
} // namespace

std::size_t remove_redundant_loops(PnsLayout& layout, int net, const NetRoute& stroke, const LoopPolicy& policy,
                                   CopperRevisions* revisions) {
    const auto& b = layout.board;
    const auto& spec = b.nets.at(net);
    if (guarded(policy, net, spec)) return 0;
    std::vector<Edge> fresh, old, edges;
    for (const auto& w : stroke.wires) lines(fresh, w, 0, false);
    for (const auto& a : stroke.arcs) fresh.push_back(bend(a, 0, false));
    if (fresh.empty()) return 0;
    // Require a connected replacement without relying on any removable edge.
    Groups path(fresh.size());
    for (std::size_t i = 0; i < fresh.size(); ++i)
        for (std::size_t j = 0; j < i; ++j)
            if (fresh[i].touches(fresh[j])) path.join(i, j);
    std::set<Node> barrels;
    auto bridge = [&](Vec2 pos, LayerSpan span) {
        if (!span.valid(int(b.layers.size()))) throw std::invalid_argument("Invalid barrel span");
        std::optional<std::size_t> first;
        for (std::size_t i = 0; i < fresh.size(); ++i) {
            const int l = fresh[i].a.layer;
            if (span.contains(l) && fresh[i].on({l, nm(pos)})) {
                if (first) path.join(*first, i);
                first = i;
            }
        }
        if (first)
            for (int l = span.from; l <= span.to; ++l) barrels.insert({l, nm(pos)});
    };
    for (int index : spec.pads) {
        const auto& pad = b.pads.at(index);
        if (std::ranges::any_of(pad.copper, [&](const auto& cs) {
                return cs.layer < 0 && dist_point_shape(pad.pos, cs.shape) <= kZeroGap;
            }))
            bridge(pad.pos, {0, int(b.layers.size()) - 1});
    }
    for (const auto& v : stroke.vias) bridge(v.pos, effective_via_span(b, b.vias.at(v.padstack)));
    for (const auto& v : b.fixed_vias)
        if (v.net == net) bridge(v.pos, effective_via_span(b, v));
    for (std::size_t i = 1; i < fresh.size(); ++i)
        if (path.root(i) != path.root(0)) return 0;
    for (std::size_t i = 0; i < b.fixed_wires.size(); ++i) {
        const auto& w = b.fixed_wires[i];
        if (w.net == net) {
            if (w.pts.size() < 2) return 0;
            lines(old, w, i, w.locked);
        }
    }
    for (std::size_t i = 0; i < layout.arcs.size(); ++i) {
        const auto& a = layout.arcs[i];
        if (a.net == net) old.push_back(bend(a.arc, i, a.locked));
    }
    auto age = [&](PnsId id) {
        return revisions && revisions->contains(id) ? revisions->at(id) : std::uint64_t{};
    };
    std::stable_sort(old.begin(), old.end(), [&](const Edge& a, const Edge& b) {
        return std::pair{age(a.id), a.id} < std::pair{age(b.id), b.id};
    });
    for (const auto& e : old) split(e, fresh, edges);
    std::map<Node, std::vector<std::size_t>> incident;
    for (std::size_t i = 0; i < edges.size(); ++i)
        for (Node n : {edges[i].a, edges[i].b}) incident[n].push_back(i);
    std::map<Node, std::size_t> junction;
    for (const auto& [n, ids] : incident)
        if (barrels.contains(n) || std::ranges::any_of(fresh, [&](const Edge& e) { return e.on(n); }))
            junction.emplace(n, junction.size());
    Groups bypass(junction.size());
    std::set<std::size_t> removed;
    std::set<PnsId> changed;
    // Only degree-two chains strictly between replacement junctions.
    // Every external contact must survive at the same end of the chain.
    auto safe = [&](const std::set<std::size_t>& chain, Node start, Node end) {
        for (auto i : chain) {
            const Edge& e = edges[i];
            auto retained = [&](const Shape& s) {
                for (Node n : {start, end})
                    if ((e.a == n || e.b == n) && dist_point_shape(um(n.p), s) <= kZeroGap) return true;
                return false;
            };
            for (const auto& plane : b.planes)
                if (plane.net == net && (plane.layer < 0 || plane.layer == e.a.layer) &&
                    e.hits(Shape::polygon(plane.outline, plane.windows)))
                    return false;
            for (int pad : spec.pads)
                for (const auto& cs : b.pads.at(pad).copper)
                    if ((cs.layer < 0 || cs.layer == e.a.layer) && e.hits(cs.shape) && !retained(cs.shape))
                        return false;
            for (const auto& v : b.fixed_vias) {
                if (v.net != net || !via_touches_layer(b, v, e.a.layer)) continue;
                auto s = Shape::circle(v.pos, b.vias.at(v.padstack).diameter / 2);
                if (e.hits(s) && (!retained(s) || !std::ranges::any_of(fresh, [&](const Edge& f) {
                        return f.a.layer == e.a.layer && f.hits(s);
                    })))
                    return false;
            }
            for (std::size_t j = 0; j < edges.size(); ++j) {
                if (chain.contains(j) || removed.contains(j)) continue;
                const Edge& other = edges[j];
                if (!e.touches(other)) continue;
                if (!((e.on(start) && other.on(start)) || (e.on(end) && other.on(end)))) return false;
                // Do not strand a short branch whose far cap used to land on the chain.
                for (auto n : {other.a, other.b})
                    if (n != start && n != end && e.hits(Shape::circle(um(n.p), other.width / 2)) &&
                        !std::ranges::any_of(fresh, [&](const Edge& f) { return f.on(n); }))
                        return false;
            }
        }
        return true;
    };
    for (const auto& [start, id] : junction)
        for (auto first : incident.at(start)) {
            std::set<std::size_t> chain;
            auto n = start;
            auto i = first;
            while (!removed.contains(i) && !edges[i].locked && chain.insert(i).second) {
                const auto& e = edges[i];
                n = n == e.a ? e.b : e.a;
                if (junction.contains(n)) {
                    if (n != start && safe(chain, start, n) && bypass.join(id, junction.at(n))) {
                        removed.insert(chain.begin(), chain.end());
                        for (auto k : chain) changed.insert(edges[k].id);
                    }
                    break;
                }
                const auto& next = incident.at(n);
                if (next.size() != 2) break;
                i = next[0] == i ? next[1] : next[0];
            }
        }
    if (removed.empty() || !preserved(b, net, stroke, edges, fresh, removed)) return 0;
    auto next = layout;
    CopperRevisions kept;
    auto inherit = [&](PnsId id, std::size_t index) {
        if (age(id)) kept[{id.kind, index}] = age(id);
    };
    auto& wires = next.board.fixed_wires;
    wires.clear();
    for (std::size_t i = 0; i < b.fixed_wires.size(); ++i) {
        const PnsId id{PnsKind::Track, i};
        if (!changed.contains(id)) {
            inherit(id, wires.size());
            wires.push_back(b.fixed_wires[i]);
        } else
            for (std::size_t k = 0; k < edges.size(); ++k) {
                const auto& e = edges[k];
                if (e.id == id && !removed.contains(k)) {
                    inherit(id, wires.size());
                    wires.push_back({net, e.a.layer, e.width, {um(e.a.p), um(e.b.p)}});
                }
            }
    }
    next.arcs.clear();
    for (std::size_t i = 0; i < layout.arcs.size(); ++i) {
        const PnsId id{PnsKind::Arc, i};
        if (!changed.contains(id)) {
            inherit(id, next.arcs.size());
            next.arcs.push_back(layout.arcs[i]);
        } else
            for (std::size_t k = 0; k < edges.size(); ++k) {
                const auto& e = edges[k];
                if (e.id != id || removed.contains(k)) continue;
                inherit(id, next.arcs.size());
                next.arcs.push_back({net, {e.a.layer, e.width, um(e.a.p), e.arc->mid_um, um(e.b.p)}});
            }
    }
    for (std::size_t i = 0; i < b.fixed_vias.size(); ++i) inherit({PnsKind::Via, i}, i);
    auto connected = [&](const PnsLayout& state) {
        auto r = copper(state);
        auto& a = r.nets.at(net).arcs;
        a.insert(a.end(), stroke.arcs.begin(), stroke.arcs.end());
        r.nets[net].wires = stroke.wires;
        r.nets[net].vias = stroke.vias;
        return copper_connected(state.board, r, net, true);
    };
    if (connected(layout) != connected(next)) return 0;
    if (revisions) *revisions = std::move(kept);
    layout = std::move(next);
    return removed.size();
}

InteractiveLoopRouter::InteractiveLoopRouter(PnsLayout initial, const StackupModel& model,
                                             ImpedanceBinding binding, LoopPolicy policy, RouterOptions options)
    : solver_(model), binding_(std::move(binding)), policy_(std::move(policy)), options_(options) {
    history_.push_back({std::move(initial), {}});
}

BoundDimensions InteractiveLoopRouter::dimensions(int layer) const {
    const auto& layers = committed().board.layers;
    const auto& cfg = binding_;
    if (!(cfg.min_gap_um > 0 && cfg.gap_ratio >= 0 && std::isfinite(cfg.gap_ratio)))
        throw std::invalid_argument("Invalid pair gap");
    StackupTrace t;
    t.region = cfg.region;
    t.frequency_hz = cfg.frequency_hz;
    t.layer = layers.at(layer).name;
    if (layer != 0 && std::size_t(layer + 1) != layers.size()) t.geometry = LineGeometry::AsymmetricStripline;
    auto width = [&](double target) {
        return grid(
            solver_.synthesize(t, SynthesisAxis::Width, target, cfg.min_width_um, cfg.max_width_um).width_um);
    };
    const double single = width(cfg.z0);
    t.differential = true;
    t.spacing_um = std::ceil(std::max(cfg.min_gap_um, cfg.gap_ratio * single) * 1000) / 1000;
    return {single, width(cfg.zdiff), t.spacing_um};
}

bool InteractiveLoopRouter::preview(const InteractiveStroke& s) {
    cancel();
    if (s.runs.empty() || s.net < 0 || s.net == s.mate) return false;
    auto state = history_[cursor_];
    auto& next = state.layout;
    if (s.shove) {
        PnsShoveEngine engine(next, {}, options_);
        if (!engine.preview(*s.shove, s.delta_um, s.mode).legal()) return false;
        next = engine.shown();
    }
    auto& b = next.board;
    RouteResult added;
    added.nets.resize(b.nets.size());
    const bool pair = s.mate >= 0;
    for (int n : {s.net, s.mate}) {
        if (n < 0 && n == s.mate) continue;
        const auto& spec = b.nets.at(n);
        auto& route = added.nets.at(n);
        int previous = -1;
        Vec2 last{};
        const int via = s.via < 0 ? spec.via : s.via;
        for (std::size_t i = 0; i < s.runs.size(); ++i) {
            const auto& run = s.runs[i];
            auto pts = run.points;
            if (pts.size() < 2 || (run.mid && pts.size() != 2) || (pair && (run.mid || pts.size() != 2)))
                return false;
            for (auto p : pts)
                if (norm(um(nm(p)) - p) > kZeroGap) return false;
            if (run.mid && norm(um(nm(*run.mid)) - *run.mid) > kZeroGap) return false;
            const auto d = dimensions(run.layer);
            const double width = pair ? d.pair_width_um : d.width_um;
            if (width < spec.min_width) return false;
            const bool enter = i && previous != run.layer;
            const bool leave = i + 1 < s.runs.size() && s.runs[i + 1].layer != run.layer;
            if (enter || leave) {
                if (via < 0 || std::size_t(via) >= b.vias.size()) return false;
                const auto& stack = b.vias[via];
                if (!(stack.drill > 0 && stack.diameter > stack.drill &&
                      via_touches_layer(b, stack, run.layer)))
                    return false;
            }
            if (pair) {
                // Symmetric fan-out to a common drill pitch on either side of
                // the transition. Keep the uniform section at the solved pitch.
                const Vec2 v = pts.back() - pts.front();
                if (norm(v) == 0) return false;
                auto along = v * (1 / norm(v));
                Vec2 normal = {-along.y, along.x};
                if (n == s.mate) normal = normal * (-1);
                auto shift = [&](Vec2 p, double pitch) {
                    auto q = p + normal * (pitch / 2);
                    return um(nm(q));
                };
                const double pitch = width + d.gap_um;
                double drill = pitch;
                if (enter || leave)
                    drill = b.vias[via].diameter +
                            std::max({b.default_clearance, spec.clearance,
                                      b.nets.at(n == s.net ? s.mate : s.net).clearance}) +
                            1;
                double fan = std::abs(pitch - drill) / 2;
                if (norm(v) <= fan * (enter + leave)) return false;
                const auto a = pts.front(), z = pts.back();
                pts.clear();
                if (enter && fan > 0) pts.push_back(shift(a, drill));
                pts.push_back(shift(a + along * (enter ? fan : 0), pitch));
                pts.push_back(shift(z - along * (leave ? fan : 0), pitch));
                if (leave && fan > 0) pts.push_back(shift(z, drill));
            }
            if (i && norm(last - pts.front()) > kZeroGap) return false;
            if (enter) route.vias.push_back({via, last});
            if (run.mid)
                route.arcs.push_back({run.layer, width, pts.front(), *run.mid, pts.back()});
            else
                route.wires.push_back({run.layer, width, pts});
            previous = run.layer;
            last = pts.back();
        }
    }
    if (s.gloss && !pair && next.arcs.empty()) {
        InteractiveGlossEngine gloss(b, added, options_);
        GlossSelection selection;
        for (std::size_t i = 0; i < added.nets[s.net].wires.size(); ++i)
            selection.tracks.insert({s.net, i, false});
        if (gloss.apply_gloss(selection).accepted) added = gloss.routes();
    }
    for (int n : {s.net, s.mate})
        if (n >= 0) remove_redundant_loops(next, n, added.nets[n], policy_, &state.revisions);
    auto check = added;
    for (const auto& a : next.arcs) check.nets.at(a.net).arcs.push_back(a.arc);
    Board obstacles = b;
    for (const auto& plane : b.planes) {
        auto& zone = obstacles.keepouts.emplace_back();
        zone.layer = plane.layer;
        zone.allowed_net = plane.net;
        zone.shape = Shape::polygon(plane.outline, plane.windows);
    }
    if (!validate_via_span_rules(b, check).empty() || !verify_routes(obstacles, check, options_).empty())
        return false;
    const auto nw = b.fixed_wires.size(), na = next.arcs.size(), nv = b.fixed_vias.size();
    for (int n : {s.net, s.mate})
        if (n >= 0) {
            const auto& route = added.nets[n];
            for (const auto& w : route.wires) b.fixed_wires.push_back({n, w.layer, w.width, w.pts});
            for (const auto& a : route.arcs) next.arcs.push_back({n, a});
            for (const auto& v : route.vias) b.fixed_vias.push_back({n, v.padstack, v.pos});
        }
    auto stamp = [&](PnsKind kind, std::size_t begin, std::size_t end) {
        for (auto i = begin; i < end; ++i) state.revisions[{kind, i}] = revision_ + 1;
    };
    stamp(PnsKind::Track, nw, b.fixed_wires.size());
    stamp(PnsKind::Arc, na, next.arcs.size());
    stamp(PnsKind::Via, nv, b.fixed_vias.size());
    draft_ = std::move(state);
    return true;
}

bool InteractiveLoopRouter::commit() {
    if (!draft_) return false;
    history_.resize(cursor_ + 1);
    history_.push_back(std::move(*draft_));
    ++cursor_;
    ++revision_;
    cancel();
    return true;
}
bool InteractiveLoopRouter::undo() {
    cancel();
    if (!cursor_) return false;
    --cursor_;
    return true;
}
bool InteractiveLoopRouter::redo() {
    cancel();
    if (cursor_ + 1 == history_.size()) return false;
    ++cursor_;
    return true;
}

} // namespace kr
