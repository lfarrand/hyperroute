// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Checks on a routing result that the clearance verifier doesn't make. Every router test uses
// copper_connected() as well as verify_routes() (AGENTS.md).
#include <algorithm>
#include <cstddef>
#include <functional>
#include <vector>

#include "kr/board.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/router.hpp"
#include "kr/via_spans.hpp"

#include "kr/copper_connected.hpp"

namespace krtest {

using kr::copper_connected;

// The ends of the net's routed tracks that touch no other copper of the net, by the rule KiCad 10.0.9
// uses for "Track has unconnected end" (CONNECTIVITY_DATA::TestTrackEndpointDangling). Each straight
// segment is a track. An end is connected if its round cap overlaps another item. A track under both
// ends counts for one end only: the one nearer to an end of that track, and the second end if they
// are equal. A pad or via under both ends connects both. The board's
// existing copper counts as copper that a track can end on; its own ends are not checked.
inline std::vector<kr::Vec2> dangling_track_ends(const kr::Board& b, const kr::RouteResult& r, int ni) {
    struct Item {
        kr::LayerSpan span;
        kr::Shape shape;
        bool pad_or_via;
        bool routed;
        double width;
    };
    auto on = [](int layer) { return layer < 0 ? kr::LayerSpan{-1, -1} : kr::LayerSpan{layer, layer}; };
    std::vector<Item> items;
    for (int p : b.nets[ni].pads)
        for (const auto& cs : b.pads[p].copper) items.push_back({on(cs.layer), cs.shape, true, false, 0});
    for (const auto& w : r.nets[ni].wires)
        for (std::size_t k = 0; k + 1 < w.pts.size(); ++k)
            items.push_back({on(w.layer), kr::Shape::capsule(w.pts[k], w.pts[k + 1], w.width / 2), false, true, w.width});
    for (const auto& v : r.nets[ni].vias)
        items.push_back({kr::effective_via_span(b, b.vias[v.padstack]),
                         kr::Shape::circle(v.pos, b.vias[v.padstack].diameter / 2), true, false, 0});
    for (std::size_t i = 0; i < b.fixed_wires.size(); ++i) {
        const auto& w = b.fixed_wires[i];
        if (w.net != ni || (i < r.fixed_wire_removed.size() && r.fixed_wire_removed[i])) continue;
        for (std::size_t k = 0; k + 1 < w.pts.size(); ++k)
            items.push_back({on(w.layer), kr::Shape::capsule(w.pts[k], w.pts[k + 1], w.width / 2), false, false, 0});
    }
    for (std::size_t i = 0; i < b.fixed_vias.size(); ++i) {
        const auto& v = b.fixed_vias[i];
        if (v.net != ni || (i < r.fixed_via_removed.size() && r.fixed_via_removed[i])) continue;
        items.push_back({kr::effective_via_span(b, b.vias[v.padstack]),
                         kr::Shape::circle(v.pos, b.vias[v.padstack].diameter / 2), true, false, 0});
    }
    std::vector<kr::Vec2> out;
    for (std::size_t i = 0; i < items.size(); ++i) {
        const Item& t = items[i];
        if (!t.routed) continue;
        const kr::Vec2 s = t.shape.a, e = t.shape.b;
        bool at_s = false, at_e = false;
        for (std::size_t j = 0; j < items.size(); ++j) {
            if (j == i || !kr::spans_overlap(t.span, items[j].span)) continue;
            const double ds = kr::dist_point_shape(s, items[j].shape), de = kr::dist_point_shape(e, items[j].shape);
            const bool hs = ds < t.width / 2, he = de < t.width / 2;
            const kr::Shape& o = items[j].shape;
            if (hs && he && !items[j].pad_or_via)
                (std::min(kr::norm(s - o.a), kr::norm(s - o.b)) < std::min(kr::norm(e - o.a), kr::norm(e - o.b)) - 1e-6
                     ? at_s : at_e) = true;
            else {
                at_s = at_s || hs;
                at_e = at_e || he;
            }
        }
        if (!at_s) out.push_back(s);
        if (!at_e) out.push_back(e);
    }
    return out;
}

}  // namespace krtest
