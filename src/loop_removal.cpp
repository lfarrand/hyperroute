// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/loop_removal.hpp"

#include "kr/copper_connected.hpp"

#include <map>
#include <ranges>

namespace kr {
namespace {
using Node = std::pair<double, double>;
Node node(Vec2 p) { return {p.x, p.y}; }

struct Edge {
    PnsId id;
    Vec2 a, b;
    double width;
    bool locked;
    std::optional<KiCadArc> arc;

    bool end(Vec2 p) const { return node(a) == node(p) || node(b) == node(p); }
    Shape line() const { return Shape::capsule(a, b, width / 2); }
    bool touches(const Shape& shape) const {
        return arc ? arc->distance_to_shape_um(shape) <= width / 2 + 1e-6 : shapes_connect(line(), shape);
    }
    bool touches(const Edge& other) const {
        if (!other.arc) return touches(other.line());
        if (!arc) return other.touches(line());
        return arc->arc_distance_um(*other.arc) <= (width + other.width) / 2 + 1e-6;
    }
};
}  // namespace

bool keep_loop(const Board& board, int net) {
    const auto& n = board.nets.at(net);
    std::string label = n.class_name + "," + n.name;
    for (char& c : label)
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    for (auto tag : {"KEEPLOOP", "KEEP_LOOP", "POWER", "PWR", "GND", "GROUND", "SHIELD", "RF", "VCC", "VDD", "VSS"})
        if (label.find(tag) != std::string::npos) return true;
    return std::ranges::any_of(board.planes, [net](const Plane& p) { return p.net == net; });
}

std::vector<PnsId> redundant_path(const PnsLayout& layout, int net, const NetRoute& added, bool keep) {
    const auto& b = layout.board;
    if (keep || added.wires.size() + added.arcs.size() != 1 || !added.vias.empty() ||
        std::size_t(net) >= b.nets.size() || keep_loop(b, net)) return {};
    Vec2 start, finish;
    int layer;
    if (added.wires.empty()) {
        const auto& arc = added.arcs.front();
        if (cross(arc.mid - arc.start, arc.end - arc.start) == 0) return {};
        start = arc.start;
        finish = arc.end;
        layer = arc.layer;
    } else {
        const auto& w = added.wires.front();
        if (w.pts.size() < 2) return {};
        start = w.pts.front();
        finish = w.pts.back();
        layer = w.layer;
    }
    if (node(start) == node(finish) || std::size_t(layer) >= b.layers.size() || b.layers[layer].power) return {};

    // Use exact end coordinates. Never join two close points by rounding.
    std::map<Node, std::vector<std::size_t>> graph;
    std::vector<Edge> edges;
    auto insert = [&](Edge edge) {
        graph[node(edge.a)].push_back(edges.size());
        graph[node(edge.b)].push_back(edges.size());
        edges.push_back(std::move(edge));
    };
    for (std::size_t i = 0; i < b.fixed_wires.size(); ++i) {
        const auto& w = b.fixed_wires[i];
        if (w.net != net || w.layer != layer) continue;
        if (w.pts.size() != 2) return {};
        insert({{PnsKind::Track, i}, w.pts.front(), w.pts.back(), w.width, w.locked, {}});
    }
    for (std::size_t i = 0; i < layout.arcs.size(); ++i) {
        const auto& [n, a, locked] = layout.arcs[i];
        if (n != net || a.layer != layer) continue;
        KiCadArc arc;
        arc.start_um = a.start;
        arc.mid_um = a.mid;
        arc.end_um = a.end;
        arc.width_um = a.width;
        insert({{PnsKind::Arc, i}, a.start, a.end, a.width, locked, arc});
    }

    // Stop at each junction. Two possible chains indicate an old ring.
    std::set<std::size_t> path;
    for (auto first : graph[node(start)]) {
        auto point = start;
        auto i = first;
        std::set<std::size_t> chain;
        while (chain.insert(i).second) {
            const auto& e = edges[i];
            point = node(e.a) == node(point) ? e.b : e.a;
            if (node(point) == node(finish)) {
                if (!path.empty()) return {};
                path = std::move(chain);
                break;
            }
            const auto& next = graph.at(node(point));
            if (next.size() != 2) break;
            i = next[0] == i ? next[1] : next[0];
        }
    }
    if (path.empty()) return {};

    RouteResult result;
    result.nets.resize(b.nets.size());
    result.nets[net] = added;
    result.fixed_wire_removed.resize(b.fixed_wires.size());
    std::vector<PnsId> removed;
    // An end graph cannot detect a side contact. Keep the path unless
    // each contact also has an anchor at one of the two new ends.
    for (auto i : path) {
        const auto& e = edges[i];
        if (e.locked) return {};
        auto anchored = [&](auto contains) {
            return (e.end(start) && contains(start)) || (e.end(finish) && contains(finish));
        };
        for (int pin : b.nets[net].pads)
            for (const auto& s : b.pads.at(pin).copper)
                if ((s.layer < 0 || s.layer == layer) && e.touches(s.shape) &&
                    !anchored([&](Vec2 p) { return point_in_shape(p, s.shape); })) return {};
        for (const auto& v : b.fixed_vias)
            if (v.net == net && e.touches(Shape::circle(v.pos, b.vias.at(v.padstack).diameter / 2)) &&
                !anchored([&](Vec2 p) { return node(p) == node(v.pos); })) return {};
        for (std::size_t j = 0; j < edges.size(); ++j)
            if (!path.contains(j) && e.touches(edges[j]) &&
                !anchored([&](Vec2 p) { return edges[j].end(p); })) return {};
        if (e.id.kind == PnsKind::Track) result.fixed_wire_removed[e.id.index] = 1;
        removed.push_back(e.id);
    }
    for (std::size_t i = 0; i < layout.arcs.size(); ++i) {
        const auto& a = layout.arcs[i];
        if (a.net == net && std::ranges::find(removed, PnsId{PnsKind::Arc, i}) == removed.end())
            result.nets[net].arcs.push_back(a.arc);
    }
    if (!copper_connected(b, result, net, true)) return {};
    return removed;
}
}  // namespace kr
