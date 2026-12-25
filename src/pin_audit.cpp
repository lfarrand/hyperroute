// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "pin_audit.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <tuple>

#include "kr/length_match.hpp"
#include "kr/via_spans.hpp"

namespace kr::detail {
namespace {

std::string pin_name(const Pad& pad) { return pad.ref + "-" + pad.pin; }

}  // namespace

std::vector<BoundPins> bind_pins(const Board& board, const RoutingPlan& plan, RouterOptions& options,
                                 std::vector<PlanValidationError>& errors) {
    std::vector<BoundPins> bound;
    if (plan.pin_constraints.empty() || !errors.empty()) return bound;
    options.pin_trees.assign(board.nets.size(), {});
    for (std::size_t ci = 0; ci < plan.pin_constraints.size(); ++ci) {
        const auto& c = plan.pin_constraints[ci];
        const auto path = "pin_constraints[" + std::to_string(ci) + "]";
        bool found = false;
        for (std::size_t ni = 0; ni < board.nets.size(); ++ni) {
            const auto& net = board.nets[ni];
            if (c.net.empty() ? net.class_name != c.class_name : net.name != c.net) continue;
            found = true;
            auto reject = [&](const std::string& msg) { errors.push_back({path, net.name + ": " + msg}); };
            auto& tree = options.pin_trees[ni];
            if (!tree.order.empty()) {
                reject("more than one constraint applies");
                continue;
            }
            const auto n = net.pads.size();
            if (n < 2 || std::any_of(board.pins_not_found.begin(), board.pins_not_found.end(),
                                     [ni](const auto& pin) { return pin.net == static_cast<int>(ni); }) ||
                std::any_of(net.pads.begin(), net.pads.end(), [&](int pi) {
                    return pi < 0 || static_cast<std::size_t>(pi) >= board.pads.size() ||
                           board.pad_place(board.pads[pi]) != PadPlace::OnBoard;
                })) {
                reject("the net must have at least two pins and all pins must be on the board");
                continue;
            }
            // A reference alone lets a class use the same order on different bus bits.
            auto resolve = [&](const std::string& name) {
                std::size_t index = n;
                for (std::size_t i = 0; i < n; ++i) {
                    const auto& pad = board.pads[net.pads[i]];
                    if (name != pad.ref && name != pin_name(pad)) continue;
                    if (index != n) {
                        reject("ambiguous pin " + name);
                        return n;
                    }
                    index = i;
                }
                if (index == n) reject("unknown pin " + name);
                return index;
            };
            if (c.topology == "star") {
                tree.kind = PinTree::Kind::Star;
                tree.order.push_back(resolve(c.hub));
                for (std::size_t i = 0; i < n; ++i)
                    if (i != tree.order.front()) tree.order.push_back(i);
            } else {
                tree.kind = c.topology == "tee" ? PinTree::Kind::Tee : PinTree::Kind::Chain;
                for (const auto& pin : c.order) tree.order.push_back(resolve(pin));
                if (tree.order.size() != n || std::set<std::size_t>(tree.order.begin(), tree.order.end()).size() != n)
                    reject("the order must include each pin once");
            }
            BoundPins pins{ni, ci, {}};
            std::set<std::pair<std::size_t, std::size_t>> seen;
            for (const auto& d : c.delays) {
                const auto a = resolve(d.from), b = resolve(d.to);
                if (a == b || !seen.insert(std::minmax(a, b)).second) reject("repeated pin or pair in delays");
                pins.pairs.emplace_back(a, b);
            }
            bound.push_back(std::move(pins));
        }
        if (!found) errors.push_back({path, "no net matches " + (c.net.empty() ? c.class_name : c.net)});
    }
    return bound;
}

namespace {

struct Distance {
    double mm = 0;
    double ps = 0;
};

using Node = std::size_t;
using Graph = std::vector<std::vector<std::pair<Node, Distance>>>;

// A gap extends from one copper centre to the next. The track height
// excludes copper, while the barrel includes half of each bounding foil.
struct Gap {
    double height_um = 0;
    double er = 0;
    double barrel_mm = 0;
};

std::vector<Gap> physical_gaps(const Board& board, const KiCadStackup* stack) {
    if (!stack || !stack->has_stackup || board.layers.size() < 2 ||
        stack->copper_layers.size() != board.layers.size()) return {};
    const auto& cu = stack->copper_layers;
    std::vector<Gap> gaps;
    for (std::size_t i = 0; i < cu.size(); ++i) {
        const auto& c = cu[i];
        if (c.canonical_name != board.layers[i].name || c.stackup_index < 0 ||
            !c.thickness_um || !valid_length_um(*c.thickness_um) || *c.thickness_um == 0) return {};
        if (i == 0) continue;
        const auto& prev = cu[i - 1];
        if (c.stackup_index <= prev.stackup_index) return {};
        Gap gap;
        for (const auto* ply : stack->dielectrics_between(prev.canonical_name, c.canonical_name)) {
            if (!ply->thickness_um || !valid_length_um(*ply->thickness_um) || *ply->thickness_um == 0 ||
                !ply->epsilon_r || !std::isfinite(*ply->epsilon_r) || *ply->epsilon_r < 1) return {};
            gap.height_um += *ply->thickness_um;
            gap.er += *ply->thickness_um * *ply->epsilon_r;
        }
        if (gap.height_um == 0 || !std::isfinite(gap.er)) return {};
        gap.er /= gap.height_um;
        gap.barrel_mm = (gap.height_um + 0.5 * (*prev.thickness_um + *c.thickness_um)) / 1000.0;
        gaps.push_back(gap);
    }
    return gaps;
}

struct PinDelay {
    const KiCadStackup* stack;
    std::vector<Gap> gaps;
    int layers;

    double track_rate(int layer, double width_um) const {
        const bool outer = layer == 0 || layer == layers - 1;
        if (gaps.empty()) return estimated_fr4_ps_per_mm(outer);
        if (outer) {
            const auto& g = layer == 0 ? gaps.front() : gaps.back();
            return microstrip_ps_per_mm(width_um, g.height_um, *stack->copper_layers[layer].thickness_um, g.er);
        }
        // TEM stripline has er_eff = er (Steer, Transmission Lines, section 3.7).
        // For unlike materials use the length matcher's thickness-weighted estimate.
        const auto& a = gaps.at(layer - 1);
        const auto& b = gaps.at(layer);
        return dielectric_ps_per_mm((a.height_um * a.er + b.height_um * b.er) / (a.height_um + b.height_um));
    }
};

struct Segment {
    int layer;
    double width;
    Vec2 a, b;
};

// A pin is one equipotential node. Split the centrelines at branches, pad
// contacts, crossings and via centres before we measure the paths.
Graph copper_graph(const Board& board, const RouteResult& result, std::size_t ni, const PinDelay& delay) {
    const auto& net = board.nets[ni];
    const int layers = static_cast<int>(board.layers.size());
    Graph graph(net.pads.size());
    std::vector<Segment> segments;
    std::map<int, std::vector<Vec2>> points;
    auto wire = [&](const auto& w) {
        for (std::size_t i = 1; i < w.pts.size(); ++i) {
            const Vec2 a = w.pts[i - 1], b = w.pts[i];
            if (norm(a - b) <= kZeroGap) continue;
            segments.push_back({w.layer, w.width, a, b});
            points[w.layer].push_back(a);
            points[w.layer].push_back(b);
        }
    };
    for (const auto& w : board.fixed_wires)
        if (w.net == static_cast<int>(ni)) wire(w);
    if (ni < result.nets.size())
        for (const auto& w : result.nets[ni].wires) wire(w);

    std::map<int, std::vector<std::pair<Vec2, Node>>> nodes;
    auto node = [&](int layer, Vec2 pos) -> Node {
        for (std::size_t i = 0; i < net.pads.size(); ++i)
            for (const auto& c : board.pads[net.pads[i]].copper)
                if ((c.layer == layer || c.layer < 0) && dist_point_shape(pos, c.shape) <= kZeroGap) return i;
        for (const auto& [pt, id] : nodes[layer])
            if (norm(pt - pos) <= kZeroGap) return id;
        nodes[layer].emplace_back(pos, graph.size());
        graph.emplace_back();
        return graph.size() - 1;
    };
    auto connect = [&](Node a, Node b, double mm, double rate) {
        if (a == b) return;
        const Distance edge{mm, mm * rate};
        graph[a].emplace_back(b, edge);
        graph[b].emplace_back(a, edge);
    };
    auto via = [&](Vec2 pos, LayerSpan span) {
        if (!span.valid(layers) || layers < 2) return;
        for (int l = span.from; l <= span.to; ++l) {
            points[l].push_back(pos);
            if (l > span.from) {
                const auto prev = node(l - 1, pos);
                if (delay.gaps.empty()) {
                    const double step = estimated_board_thickness_um() / (1000.0 * (layers - 1));
                    connect(prev, node(l, pos), step, estimated_fr4_ps_per_mm(false));
                } else {
                    const auto& gap = delay.gaps[l - 1];
                    connect(prev, node(l, pos), gap.barrel_mm, dielectric_ps_per_mm(gap.er));
                }
            }
        }
    };
    for (const auto& v : board.fixed_vias) {
        if (v.net != static_cast<int>(ni) || v.padstack < 0 || v.padstack >= static_cast<int>(board.vias.size())) continue;
        const bool custom = v.layer_from >= 0 || v.layer_to >= 0 || v.kind != ViaKind::Through;
        via(v.pos, custom ? resolve_via_span(board, v) : effective_via_span(board, board.vias[v.padstack]));
    }
    if (ni < result.nets.size())
        for (const auto& v : result.nets[ni].vias)
            if (v.padstack >= 0 && v.padstack < static_cast<int>(board.vias.size()))
                via(v.pos, effective_via_span(board, board.vias[v.padstack]));

    for (std::size_t i = 0; i < segments.size(); ++i) {
        const auto& s = segments[i];
        const Vec2 d = s.b - s.a;
        for (int pi : net.pads) {
            const auto& pad = board.pads[pi];
            const double t = std::clamp(dot(pad.pos - s.a, d) / dot(d, d), 0.0, 1.0);
            const Vec2 foot = s.a + d * t;
            for (const auto& c : pad.copper)
                if ((c.layer == s.layer || c.layer < 0) && dist_point_shape(foot, c.shape) <= kZeroGap)
                    points[s.layer].push_back(foot);
        }
        for (std::size_t j = 0; j < i; ++j) {
            const auto& r = segments[j];
            if (r.layer != s.layer) continue;
            const Vec2 e = r.b - r.a;
            const double det = cross(d, e);
            if (det == 0) continue;  // Endpoints already split collinear overlaps.
            const double t = cross(r.a - s.a, e) / det;
            const double u = cross(r.a - s.a, d) / det;
            if (t > 0 && t < 1 && u > 0 && u < 1) points[s.layer].push_back(s.a + d * t);
        }
    }
    // Deduplicate physical edges before collapsing pad contacts. Two tracks
    // between the same pads can form a loop, even without any bends.
    std::map<int, std::vector<Node>> ids;
    for (auto& [layer, pts] : points) {
        std::sort(pts.begin(), pts.end(), [](Vec2 a, Vec2 b) { return std::tie(a.x, a.y) < std::tie(b.x, b.y); });
        pts.erase(std::unique(pts.begin(), pts.end(), [](Vec2 a, Vec2 b) { return a.x == b.x && a.y == b.y; }),
                  pts.end());
        for (Vec2 pt : pts) ids[layer].push_back(node(layer, pt));
    }
    // Collinear wires share a centreline. Each interval between cuts has the
    // widest copper covering it, regardless of which wire was retained.
    std::map<std::tuple<int, std::size_t, std::size_t>, double> widths;
    for (const auto& s : segments) {
        std::vector<std::pair<double, std::size_t>> cuts;
        const auto& pts = points.at(s.layer);
        for (std::size_t i = 0; i < pts.size(); ++i)
            if (dist_point_segment(pts[i], s.a, s.b) <= kZeroGap) cuts.emplace_back(norm(pts[i] - s.a), i);
        std::sort(cuts.begin(), cuts.end());
        for (std::size_t i = 1; i < cuts.size(); ++i) {
            const auto [a, b] = std::minmax(cuts[i - 1].second, cuts[i].second);
            auto& width = widths[{s.layer, a, b}];
            width = std::max(width, s.width);
        }
    }
    for (const auto& [interval, width] : widths) {
        const auto& [layer, a, b] = interval;
        const auto& pts = points.at(layer);
        const auto& nodes_on_layer = ids.at(layer);
        connect(nodes_on_layer[a], nodes_on_layer[b], norm(pts[b] - pts[a]) / 1000.0, delay.track_rate(layer, width));
    }
    return graph;
}

PinAudit audit_net(const Board& written, const RouteResult& result, const PinConstraint& rule,
                   const PinTree& tree, const BoundPins& pins, const PinDelay& delay) {
    PinAudit audit;
    const auto& net = written.nets[pins.net];
    audit.net = net.name;
    auto name = [&](Node n) { return pin_name(written.pads[net.pads[n]]); };
    const auto graph = copper_graph(written, result, pins.net, delay);
    const auto& order = tree.order;
    const Node root = order.front();
    // Each pin pair must have one path. A loop makes the delay ambiguous.
    std::vector<Node> parent(graph.size(), graph.size()), depth(graph.size());
    std::vector<Distance> to_parent(graph.size());
    std::vector<Node> queue{root};
    parent[root] = root;
    for (std::size_t i = 0; i < queue.size(); ++i) {
        const auto a = queue[i];
        for (const auto& [b, edge] : graph[a]) {
            if (b == parent[a]) continue;
            if (parent[b] != graph.size()) {
                audit.violations.push_back("ambiguous path: copper loop");
                return audit;
            }
            parent[b] = a;
            depth[b] = depth[a] + 1;
            to_parent[b] = edge;
            queue.push_back(b);
        }
    }
    for (Node pin : order)
        if (parent[pin] == graph.size()) audit.violations.push_back("no path to " + name(pin));
    if (!audit.violations.empty()) return audit;

    auto fork = [&](Node a, Node b) {
        while (depth[a] > depth[b]) a = parent[a];
        while (depth[b] > depth[a]) b = parent[b];
        while (a != b) {
            a = parent[a];
            b = parent[b];
        }
        return a;
    };
    // Sum only the requested path. Subtracting two distances from the
    // source can round a stub above its inclusive limit.
    auto measure_arm = [&](Node pin, Node tap) {
        Distance sum;
        for (Node n = pin; n != tap; n = parent[n]) {
            sum.mm += to_parent[n].mm;
            sum.ps += to_parent[n].ps;
        }
        return sum;
    };
    auto stub = [&](Node load, Node tap) {
        const double mm = measure_arm(load, tap).mm;
        audit.stubs_mm.emplace_back(name(load), mm);
        if (rule.max_stub_mm && mm > *rule.max_stub_mm)
            audit.violations.push_back("stub exceeds max_stub_mm at " + name(load));
    };
    if (tree.kind == PinTree::Kind::Chain) {
        Node previous = root;
        for (std::size_t i = 1; i < order.size(); ++i) {
            const Node tap = fork(order[i], order.back());
            if (depth[tap] <= depth[previous]) audit.violations.push_back("wrong pin order at " + name(order[i]));
            if (i + 1 < order.size()) stub(order[i], tap);
            previous = tap;
        }
    } else if (tree.kind == PinTree::Kind::Star) {
        std::set<Node> arms;
        for (std::size_t i = 1; i < order.size(); ++i) {
            Node arm = order[i];
            while (parent[arm] != root) arm = parent[arm];
            if (!arms.insert(arm).second) audit.violations.push_back("shared star arm at " + name(order[i]));
            stub(order[i], root);
        }
    } else {
        const Node tap = fork(order[1], order[2]);
        if (tap < net.pads.size()) audit.violations.push_back("tee junction must be between pins");
        stub(order[1], tap);
        stub(order[2], tap);
    }
    for (std::size_t j = 0; j < pins.pairs.size(); ++j) {
        const auto [a, b] = pins.pairs[j];
        const auto& window = rule.delays[j];
        const auto tap = fork(a, b);
        const double ps = measure_arm(a, tap).ps + measure_arm(b, tap).ps;
        audit.delays.push_back({name(a), name(b), ps});
        if (ps < window.min_ps || ps > window.max_ps)
            audit.violations.push_back("delay outside window from " + name(a) + " to " + name(b));
    }
    return audit;
}

}  // namespace

void audit_pins(const Board& written, const RoutingPlan& plan, const std::vector<BoundPins>& bound,
                const std::vector<PinTree>& trees, const KiCadStackup* stack, PlanExecutionReport& report) {
    const PinDelay delay{stack, physical_gaps(written, stack), static_cast<int>(written.layers.size())};
    const bool fallback = delay.gaps.empty();
    if (!fallback) report.pin_delay_model = "physical_stackup";
    else
        report.pin_delay_warnings.emplace_back(
            "Missing, incomplete or mismatched stackup. Using estimated FR4 and a 1.6 mm board with equal layer spacing.");
    for (int i = 0; i < delay.layers; ++i) {
        const bool outer = i == 0 || i == delay.layers - 1;
        const char* model = fallback ? (outer ? "estimated_fr4_microstrip" : "estimated_fr4_stripline")
                                     : (outer ? "hammerstad_jensen_microstrip" : "tem_stripline");
        report.pin_delay_layers.emplace_back(written.layers[i].name, model);
    }
    for (const auto& pins : bound)
        report.pin_audits.push_back(audit_net(written, report.result, plan.pin_constraints.at(pins.constraint),
                                              trees.at(pins.net), pins, delay));
}

}  // namespace kr::detail
