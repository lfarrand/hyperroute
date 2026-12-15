// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Checks on a routing result that the clearance verifier doesn't make. Every router test uses
// copper_connected() as well as verify_routes() (AGENTS.md).
#include <cstddef>
#include <functional>
#include <vector>

#include "kr/board.hpp"
#include "kr/router.hpp"
#include "kr/via_spans.hpp"

namespace krtest {

// True if every pad of net `ni` is joined by its routed copper: pads, wire segments and vias,
// touching on a shared layer. A pad's shapes are one conductor (a through-hole pad's layers are
// joined by its plating), so a track reaching it on any layer reaches all of it. Partial-span
// vias join copper only across their effective spanned layers [layer_from, layer_to] (never
// bridging a track passing on an unspanned layer). The verifier only checks clearance, so this
// is the check that a net reported complete is really one piece of copper. With `existing`, the
// board's existing copper that the session keeps counts too (incremental routing:
// RouteResult::fixed_wire_removed and its kept parts).
inline bool copper_connected(const kr::Board& b, const kr::RouteResult& r, int ni, bool existing = false) {
    struct Item {
        kr::LayerSpan span;  // {-1, -1}: every layer
        kr::Shape shape;
        int pad;  // pad index into b.nets[ni].pads, or -1
    };
    auto layer_span = [](int layer) {
        return layer < 0 ? kr::LayerSpan{-1, -1} : kr::LayerSpan{layer, layer};
    };
    std::vector<Item> items;
    const kr::Net& net = b.nets[ni];
    for (std::size_t k = 0; k < net.pads.size(); ++k)
        for (const auto& cs : b.pads[net.pads[k]].copper)
            items.push_back({layer_span(cs.layer), cs.shape, static_cast<int>(k)});
    for (const auto& w : r.nets[ni].wires)
        for (std::size_t k = 0; k + 1 < w.pts.size(); ++k)
            items.push_back({layer_span(w.layer), kr::Shape::capsule(w.pts[k], w.pts[k + 1], w.width / 2), -1});
    for (const auto& v : r.nets[ni].vias) {
        const kr::ViaPadstack& vp = b.vias[v.padstack];
        items.push_back({kr::effective_via_span(b, vp), kr::Shape::circle(v.pos, vp.diameter / 2), -1});
    }
    if (existing) {
        auto wire = [&](const kr::FixedWire& w) {
            if (w.net != ni) return;
            for (std::size_t k = 0; k == 0 || k + 1 < w.pts.size(); ++k) {
                if (w.pts.empty()) break;
                const kr::Vec2 c = w.pts.size() > 1 ? w.pts[k + 1] : w.pts[k];
                items.push_back({layer_span(w.layer), kr::Shape::capsule(w.pts[k], c, w.width / 2), -1});
            }
        };
        for (std::size_t i = 0; i < b.fixed_wires.size(); ++i)
            if (i >= r.fixed_wire_removed.size() || !r.fixed_wire_removed[i]) wire(b.fixed_wires[i]);
        for (const auto& part : r.fixed_wire_kept_parts) wire(part.second);
        for (std::size_t i = 0; i < b.fixed_vias.size(); ++i) {
            const kr::FixedVia& v = b.fixed_vias[i];
            if (v.net == ni && (i >= r.fixed_via_removed.size() || !r.fixed_via_removed[i])) {
                const bool has_override = v.layer_from >= 0 || v.layer_to >= 0 || v.kind != kr::ViaKind::Through;
                const kr::LayerSpan vspan =
                    has_override ? kr::resolve_via_span(b, v) : kr::effective_via_span(b, b.vias[v.padstack]);
                items.push_back({vspan, kr::Shape::circle(v.pos, b.vias[v.padstack].diameter / 2), -1});
            }
        }
    }
    std::vector<int> up(items.size());
    for (std::size_t i = 0; i < up.size(); ++i) up[i] = static_cast<int>(i);
    std::function<int(int)> find = [&](int i) { return up[i] == i ? i : up[i] = find(up[i]); };
    // One pad's shapes, on whatever layers, are one piece of copper.
    std::vector<int> first_shape(net.pads.size(), -1);
    for (std::size_t i = 0; i < items.size(); ++i) {
        const int pad = items[i].pad;
        if (pad < 0) continue;
        if (first_shape[static_cast<std::size_t>(pad)] < 0) first_shape[static_cast<std::size_t>(pad)] = static_cast<int>(i);
        else up[find(static_cast<int>(i))] = find(first_shape[static_cast<std::size_t>(pad)]);
    }
    for (std::size_t i = 0; i < items.size(); ++i)
        for (std::size_t j = i + 1; j < items.size(); ++j) {
            const auto &a = items[i], &c = items[j];
            if (!kr::spans_overlap(a.span, c.span)) continue;
            if (kr::dist_shape_shape(a.shape, c.shape) <= 1e-6) up[find(static_cast<int>(i))] = find(static_cast<int>(j));
        }
    int root = -1;
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (items[i].pad < 0) continue;
        const int f = find(static_cast<int>(i));
        if (root < 0) root = f;
        if (f != root) return false;
    }
    return true;
}

}  // namespace krtest
