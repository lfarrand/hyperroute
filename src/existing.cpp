// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Existing copper for incremental routing: what it connects, and what is removed. See existing.hpp.
#include "existing.hpp"

#include <algorithm>
#include <map>
#include <numeric>
#include <utility>

namespace kr::detail {

namespace {

bool pad_on_layer(const LayerShape& c, int layer) { return c.layer == -1 || c.layer == layer; }

bool via_spans(const Board& b, const FixedVia& v, int layer) {
    const ViaPadstack& ps = b.vias[static_cast<std::size_t>(v.padstack)];
    return layer >= std::min(ps.top, ps.bot) && layer <= std::max(ps.top, ps.bot);
}

double via_r(const Board& b, const FixedVia& v) { return b.vias[static_cast<std::size_t>(v.padstack)].diameter / 2; }

bool touch_seg_seg(const ExistingSeg& s, const ExistingSeg& t) {
    return s.layer == t.layer && dist_segment_segment(s.a, s.b, t.a, t.b) <= (s.width + t.width) / 2 + kTouchTol;
}

bool touch_seg_pad(const ExistingSeg& s, const Pad& p) {
    for (const auto& c : p.copper)
        if (pad_on_layer(c, s.layer) && dist_segment_shape(s.a, s.b, c.shape) <= s.width / 2 + kTouchTol) return true;
    return false;
}

bool touch_seg_via(const Board& b, const ExistingSeg& s, const FixedVia& v) {
    return via_spans(b, v, s.layer) && dist_point_segment(v.pos, s.a, s.b) <= s.width / 2 + via_r(b, v) + kTouchTol;
}

bool touch_via_pad(const Board& b, const FixedVia& v, const Pad& p) {
    for (const auto& c : p.copper) {
        bool spans = c.layer == -1 || via_spans(b, v, c.layer);
        if (spans && dist_point_shape(v.pos, c.shape) <= via_r(b, v) + kTouchTol) return true;
    }
    return false;
}

bool touch_via_via(const Board& b, const FixedVia& v, const FixedVia& w) {
    const ViaPadstack& p = b.vias[static_cast<std::size_t>(v.padstack)];
    const ViaPadstack& q = b.vias[static_cast<std::size_t>(w.padstack)];
    const bool share = std::max(std::min(p.top, p.bot), std::min(q.top, q.bot)) <=
                       std::min(std::max(p.top, p.bot), std::max(q.top, q.bot));
    return share && norm(v.pos - w.pos) <= via_r(b, v) + via_r(b, w) + kTouchTol;
}

bool touch_pad_pad(const Pad& p, const Pad& q) {
    for (const auto& c : p.copper)
        for (const auto& d : q.copper) {
            const bool share = c.layer == -1 || d.layer == -1 || c.layer == d.layer;
            if (share && dist_shape_shape(c.shape, d.shape) <= kTouchTol) return true;
        }
    return false;
}

// Inside a pour of the net on that layer (the outline less its windows).
bool in_plane(const Board& b, int net, int layer, Vec2 p) {
    for (const auto& pl : b.planes) {
        if (pl.net != net || pl.layer != layer || !point_in_polygon(p, pl.outline)) continue;
        bool hole = false;
        for (const auto& w : pl.windows) hole |= point_in_polygon(p, w);
        if (!hole) return true;
    }
    return false;
}

struct UnionFind {
    std::vector<int> parent;
    explicit UnionFind(std::size_t n) : parent(n) { std::iota(parent.begin(), parent.end(), 0); }
    int find(int a) {
        while (parent[a] != a) a = parent[a] = parent[parent[a]];
        return a;
    }
    void unite(int a, int b) {
        a = find(a);
        b = find(b);
        if (a != b) parent[std::max(a, b)] = std::min(a, b);
    }
};

}  // namespace

ExistingCopper analyse_existing(const Board& b, const std::vector<uint8_t>& reroute, const std::vector<uint8_t>& prune) {
    ExistingCopper ec;
    // A wire of fewer than two points has no pieces: the session can't write it (write_ses
    // leaves it out), so it can't count as connecting anything.
    for (std::size_t i = 0; i < b.fixed_wires.size(); ++i) {
        const FixedWire& w = b.fixed_wires[i];
        for (std::size_t k = 0; k + 1 < w.pts.size(); ++k) {
            ExistingSeg s;
            s.wire = static_cast<int>(i);
            s.k = static_cast<int>(k);
            s.net = w.net;
            s.layer = w.layer;
            s.a = w.pts[k];
            s.b = w.pts[k + 1];
            s.width = w.width;
            ec.segs.push_back(s);
        }
    }
    const std::size_t P = b.pads.size(), S = ec.segs.size(), V = b.fixed_vias.size();
    ec.seg_removed.assign(S, Removal::Kept);
    ec.via_removed.assign(V, Removal::Kept);
    auto flagged = [](const std::vector<uint8_t>& f, int net) {
        return net >= 0 && static_cast<std::size_t>(net) < f.size() && f[static_cast<std::size_t>(net)];
    };
    for (std::size_t s = 0; s < S; ++s)
        if (flagged(reroute, ec.segs[s].net)) ec.seg_removed[s] = Removal::Rerouted;
    for (std::size_t v = 0; v < V; ++v)
        if (flagged(reroute, b.fixed_vias[v].net)) ec.via_removed[v] = Removal::Rerouted;

    // Elements: pads [0, P), pieces [P, P + S), vias [P + S, P + S + V). Touches are only
    // between elements of the same net; bounding boxes (copper extent plus the tolerance)
    // filter the exact tests.
    const std::size_t E = P + S + V;
    std::vector<int> net_of(E, -1);
    std::vector<Box> box(E);
    for (std::size_t i = 0; i < P; ++i) {
        net_of[i] = b.pads[i].net;
        for (const auto& c : b.pads[i].copper) box[i].add(c.shape.bbox());
    }
    for (std::size_t s = 0; s < S; ++s) {
        const ExistingSeg& g = ec.segs[s];
        net_of[P + s] = g.net;
        box[P + s].add(g.a);
        box[P + s].add(g.b);
        box[P + s] = box[P + s].inflated(g.width / 2);
    }
    for (std::size_t v = 0; v < V; ++v) {
        const FixedVia& fv = b.fixed_vias[v];
        net_of[P + S + v] = fv.net;
        box[P + S + v].add(fv.pos);
        box[P + S + v] = box[P + S + v].inflated(via_r(b, fv));
    }
    auto touches = [&](std::size_t i, std::size_t j) {
        if (i > j) std::swap(i, j);
        const Box bi = box[i].inflated(kTouchTol);
        const Box& bj = box[j];
        if (bi.empty() || bj.empty() || bi.x1 < bj.x0 || bj.x1 < bi.x0 || bi.y1 < bj.y0 || bj.y1 < bi.y0) return false;
        if (j < P) return touch_pad_pad(b.pads[i], b.pads[j]);
        if (i < P && j < P + S) return touch_seg_pad(ec.segs[j - P], b.pads[i]);
        if (i < P) return touch_via_pad(b, b.fixed_vias[j - P - S], b.pads[i]);
        if (j < P + S) return touch_seg_seg(ec.segs[i - P], ec.segs[j - P]);
        if (i < P + S) return touch_seg_via(b, ec.segs[i - P], b.fixed_vias[j - P - S]);
        return touch_via_via(b, b.fixed_vias[i - P - S], b.fixed_vias[j - P - S]);
    };
    auto removed = [&](std::size_t e) {
        if (e < P) return false;
        if (e < P + S) return ec.seg_removed[e - P] != Removal::Kept;
        return ec.via_removed[e - P - S] != Removal::Kept;
    };
    auto remove = [&](std::size_t e, Removal why) {
        if (e < P + S) ec.seg_removed[e - P] = why;
        else ec.via_removed[e - P - S] = why;
    };

    // Same-net element lists, and every touching pair among the kept ones.
    std::map<int, std::vector<std::size_t>> by_net;
    for (std::size_t e = 0; e < E; ++e)
        if (net_of[e] >= 0 && !removed(e)) by_net[net_of[e]].push_back(e);
    std::vector<std::vector<std::size_t>> adj(E);
    for (const auto& [net, els] : by_net)
        for (std::size_t x = 0; x < els.size(); ++x)
            for (std::size_t y = x + 1; y < els.size(); ++y)
                if (touches(els[x], els[y])) {
                    adj[els[x]].push_back(els[y]);
                    adj[els[y]].push_back(els[x]);
                }
    // Pours the copper reaches: they connect it as a pad would (a via into a ground plane).
    std::vector<int> pours(E, 0);
    for (std::size_t s = 0; s < S; ++s) {
        const ExistingSeg& g = ec.segs[s];
        if (g.net < 0) continue;
        pours[P + s] = (in_plane(b, g.net, g.layer, g.a) || in_plane(b, g.net, g.layer, g.b)) ? 1 : 0;
    }
    for (std::size_t v = 0; v < V; ++v) {
        const FixedVia& fv = b.fixed_vias[v];
        if (fv.net < 0) continue;
        for (int l = 0; l < static_cast<int>(b.layers.size()); ++l)
            if (via_spans(b, fv, l) && in_plane(b, fv.net, l, fv.pos)) ++pours[P + S + v];
    }

    // Dangling copper. A loose end is an element touching at most one other kept element (a
    // pour counts as one), or a piece of wire with a free end whose every neighbour touches its
    // other end: a stub hanging off a junction. A piece whose middle joins others is kept.
    // Removing a loose end may make its neighbour one, so this walks back to the first junction.
    auto prunable = [&](std::size_t e) { return e >= P && !removed(e) && flagged(prune, net_of[e]); };
    // Does element o touch the end of piece s at point p?
    auto at_end = [&](const ExistingSeg& s, Vec2 p, std::size_t o) {
        const double r = s.width / 2 + kTouchTol;
        if (o < P) {
            for (const auto& c : b.pads[o].copper)
                if (pad_on_layer(c, s.layer) && dist_point_shape(p, c.shape) <= r) return true;
            return false;
        }
        if (o < P + S) {
            const ExistingSeg& t = ec.segs[o - P];
            return t.layer == s.layer && dist_point_segment(p, t.a, t.b) <= r + t.width / 2;
        }
        const FixedVia& v = b.fixed_vias[o - P - S];
        return via_spans(b, v, s.layer) && norm(p - v.pos) <= r + via_r(b, v);
    };
    auto loose = [&](std::size_t e) {
        std::vector<std::size_t> live;
        for (std::size_t o : adj[e])
            if (!removed(o)) live.push_back(o);
        if (live.size() + static_cast<std::size_t>(pours[e]) <= 1) return true;
        if (pours[e] > 0 || e >= P + S) return false;
        const ExistingSeg& s = ec.segs[e - P];
        bool stub = false;
        for (const auto& [end, other] : {std::pair{s.a, s.b}, std::pair{s.b, s.a}}) {
            bool free = true, all_other = true;
            for (std::size_t o : live) {
                free &= !at_end(s, end, o);
                all_other &= at_end(s, other, o);
            }
            stub |= free && all_other;
        }
        if (!stub) return false;
        // A stub off a junction goes only if the junction holds without it: its neighbours
        // must touch one another directly. Otherwise its end may be their only bridge (two
        // pads joined by a track's end cap), and it is kept.
        std::vector<int> part(live.size());
        for (std::size_t i = 0; i < live.size(); ++i) part[i] = static_cast<int>(i);
        auto root = [&](int i) {
            while (part[static_cast<std::size_t>(i)] != i) i = part[static_cast<std::size_t>(i)];
            return i;
        };
        for (std::size_t i = 0; i < live.size(); ++i)
            for (std::size_t j = i + 1; j < live.size(); ++j)
                if (std::find(adj[live[i]].begin(), adj[live[i]].end(), live[j]) != adj[live[i]].end())
                    part[static_cast<std::size_t>(root(static_cast<int>(j)))] = root(static_cast<int>(i));
        for (std::size_t i = 1; i < live.size(); ++i)
            if (root(static_cast<int>(i)) != root(0)) return false;
        return true;
    };
    std::vector<std::size_t> todo;
    for (std::size_t e = P; e < E; ++e)
        if (prunable(e) && loose(e)) todo.push_back(e);
    while (!todo.empty()) {
        const std::size_t e = todo.back();
        todo.pop_back();
        if (!prunable(e) || !loose(e)) continue;
        remove(e, Removal::Dangling);
        for (std::size_t o : adj[e])
            if (prunable(o) && loose(o)) todo.push_back(o);
    }

    // Connected groups of what is left.
    UnionFind uf(E);
    for (std::size_t e = 0; e < E; ++e)
        if (!removed(e))
            for (std::size_t o : adj[e])
                if (!removed(o)) uf.unite(static_cast<int>(e), static_cast<int>(o));
    // Islands: kept copper of a pruned net whose group has no pad and no pour.
    std::vector<char> anchored(E, 0);
    for (std::size_t e = 0; e < E; ++e)
        if (!removed(e) && (e < P || pours[e] > 0)) anchored[static_cast<std::size_t>(uf.find(static_cast<int>(e)))] = 1;
    for (std::size_t e = P; e < E; ++e)
        if (prunable(e) && !anchored[static_cast<std::size_t>(uf.find(static_cast<int>(e)))]) remove(e, Removal::Dangling);

    std::vector<int> members(E, 0);
    for (std::size_t e = 0; e < E; ++e)
        if (!removed(e) && net_of[e] >= 0) ++members[static_cast<std::size_t>(uf.find(static_cast<int>(e)))];
    std::vector<int> id(E, -1);
    auto group_of = [&](std::size_t e) {
        if (removed(e) || net_of[e] < 0) return -1;
        const auto r = static_cast<std::size_t>(uf.find(static_cast<int>(e)));
        if (members[r] < 2) return -1;
        if (id[r] < 0) id[r] = ec.groups++;
        return id[r];
    };
    ec.pad_group.resize(P);
    ec.seg_group.resize(S);
    ec.via_group.resize(V);
    for (std::size_t i = 0; i < P; ++i) ec.pad_group[i] = group_of(i);
    for (std::size_t s = 0; s < S; ++s) ec.seg_group[s] = group_of(P + s);
    for (std::size_t v = 0; v < V; ++v) ec.via_group[v] = group_of(P + S + v);
    ec.group_pour.assign(static_cast<std::size_t>(ec.groups), 0);
    for (std::size_t e = P; e < E; ++e)
        if (pours[e] > 0) {
            const int g = group_of(e);
            if (g >= 0) ec.group_pour[static_cast<std::size_t>(g)] = 1;
        }
    return ec;
}

Board board_as_written(const Board& b, const RouteResult& r) {
    if (r.fixed_wire_removed.empty() && r.fixed_via_removed.empty()) return b;
    Board out = b;
    out.fixed_wires.clear();
    for (std::size_t i = 0; i < b.fixed_wires.size(); ++i) {
        if (i >= r.fixed_wire_removed.size() || !r.fixed_wire_removed[i]) {
            out.fixed_wires.push_back(b.fixed_wires[i]);
            continue;
        }
        for (const auto& [src, part] : r.fixed_wire_kept_parts)
            if (src == static_cast<int>(i)) out.fixed_wires.push_back(part);
    }
    out.fixed_vias.clear();
    for (std::size_t i = 0; i < b.fixed_vias.size(); ++i)
        if (i >= r.fixed_via_removed.size() || !r.fixed_via_removed[i]) out.fixed_vias.push_back(b.fixed_vias[i]);
    return out;
}

void apply_removals(const Board& b, const ExistingCopper& ec, std::vector<FixedWire>& wires, std::vector<FixedVia>& vias,
                    RouteResult& res) {
    const bool any = std::any_of(ec.seg_removed.begin(), ec.seg_removed.end(), [](Removal r) { return r != Removal::Kept; }) ||
                     std::any_of(ec.via_removed.begin(), ec.via_removed.end(), [](Removal r) { return r != Removal::Kept; });
    wires = b.fixed_wires;
    vias = b.fixed_vias;
    res.fixed_wire_removed.clear();
    res.fixed_via_removed.clear();
    res.fixed_wire_kept_parts.clear();
    res.removed_copper.clear();
    if (!any) return;
    res.fixed_wire_removed.assign(b.fixed_wires.size(), 0);
    res.fixed_via_removed.assign(b.fixed_vias.size(), 0);
    std::map<std::pair<int, int>, RemovedCopper> tally;  // (net, reason)
    auto entry = [&](int net, Removal why) -> RemovedCopper& {
        RemovedCopper& r = tally[{net, static_cast<int>(why)}];
        r.net = net;
        r.why = why == Removal::Rerouted ? "rerouted" : "dangling";
        return r;
    };
    wires.clear();
    std::size_t s = 0;
    for (std::size_t i = 0; i < b.fixed_wires.size(); ++i) {
        const FixedWire& w = b.fixed_wires[i];
        std::size_t s0 = s;
        while (s < ec.segs.size() && ec.segs[s].wire == static_cast<int>(i)) ++s;
        bool some = false, all = s > s0;
        for (std::size_t t = s0; t < s; ++t) {
            const bool gone = ec.seg_removed[t] != Removal::Kept;
            some |= gone;
            all &= gone;
            if (gone) {
                RemovedCopper& r = entry(w.net, ec.seg_removed[t]);
                ++r.segments;
                r.length_um += norm(ec.segs[t].b - ec.segs[t].a);
            }
        }
        if (!some) {
            wires.push_back(w);
            continue;
        }
        res.fixed_wire_removed[i] = 1;
        if (all) continue;
        // The runs of consecutive kept pieces become wires of their own.
        FixedWire part{w.net, w.layer, w.width, {}};
        auto flush = [&]() {
            if (part.pts.size() >= 2) {
                wires.push_back(part);
                res.fixed_wire_kept_parts.push_back({static_cast<int>(i), part});
            }
            part.pts.clear();
        };
        for (std::size_t t = s0; t < s; ++t) {
            if (ec.seg_removed[t] != Removal::Kept) {
                flush();
                continue;
            }
            if (part.pts.empty()) part.pts.push_back(ec.segs[t].a);
            part.pts.push_back(ec.segs[t].b);
        }
        flush();
    }
    vias.clear();
    for (std::size_t v = 0; v < b.fixed_vias.size(); ++v) {
        if (ec.via_removed[v] == Removal::Kept) {
            vias.push_back(b.fixed_vias[v]);
            continue;
        }
        res.fixed_via_removed[v] = 1;
        ++entry(b.fixed_vias[v].net, ec.via_removed[v]).vias;
    }
    for (const auto& [key, r] : tally) res.removed_copper.push_back(r);
}

}  // namespace kr::detail
