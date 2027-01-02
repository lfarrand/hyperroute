// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// The router's driver: run() and its phases, the profile, export and --explain-unrouted.
// Part of GridRouter: see router_internal.hpp.
#include "router_internal.hpp"
#include "kr/topological_cdt_router.hpp"
#include "kr/power_layer_route_guard.hpp"
#include "kr/route_tidy.hpp"
#include "kr/rigid_flex_audit.hpp"
#include "existing.hpp"
#include "pour_cost.hpp"
#include "clear_path_recovery.hpp"
#include "kr/board_input.hpp"
#include "kr/checkpoint.hpp"
#include "kr/live_view.hpp"
#include "kr/ses_reader.hpp"
#include "kr/via_spans.hpp"
#include "kr/layout_checks.hpp"

#include <tuple>
#include <unordered_set>
#include <utility>
#ifdef KR_NATIVE_GPU
#include <iostream>
#endif

namespace kr {
namespace {

// Publish the same component order on every host.
void order_airlines(LiveSnapshot& snap) {
    const auto key = [](const LiveAirline& a) {
        return std::tie(a.net, a.x0, a.y0, a.x1, a.y1);
    };
    std::sort(snap.airlines.begin(), snap.airlines.end(),
              [&](const auto& a, const auto& b) { return key(a) < key(b); });
}

// Use one routing clock for the soft limit, the final limit and any later attempts.
// Only the publishing thread pauses it. Other workers can still read it during a snapshot.
struct LiveClock {
    using Clock = std::chrono::steady_clock;
    struct State {
        std::mutex mutex;
        Clock::duration excluded{};
        std::optional<Clock::time_point> paused;
    };
    std::function<Clock::time_point()> source;
    std::shared_ptr<State> state = std::make_shared<State>();

    Clock::time_point now() const { return source ? source() : Clock::now(); }
    Clock::time_point operator()() const {
        std::lock_guard lock(state->mutex);
        return (state->paused ? *state->paused : now()) - state->excluded;
    }
    void pause() const {
        std::lock_guard lock(state->mutex);
        state->paused = now();
    }
    void resume() const {
        std::lock_guard lock(state->mutex);
        state->excluded += now() - *state->paused;
        state->paused.reset();
    }
};

// Group each pad once. A balanced k-d tree finds the nearest pad in the first island.
// The slot breaks equal distances in the same order as the original board scan.
template <typename Root>
void island_airlines(const Board& board, std::size_t ni, const std::vector<std::size_t>& on_pads,
                     Root root_of, LiveSnapshot& snap) {
    const auto& pins = board.nets[ni].pads;
    auto pos = [&](std::size_t i) { return board.pads[pins[on_pads[i]]].pos; };
    const int root = root_of(0);
    std::vector<std::size_t> tree;
    std::unordered_set<int> seen;
    std::vector<Vec2> islands;
    for (std::size_t i = 0; i < on_pads.size(); ++i) {
        const int r = root_of(i);
        if (r == root) tree.push_back(i);
        else if (seen.insert(r).second) islands.push_back(pos(i));
    }
    if (islands.empty()) return;
    auto build = [&](auto& self, std::size_t lo, std::size_t hi, bool x) -> void {
        if (hi <= lo + 1) return;
        const auto mid = (lo + hi) / 2;
        std::nth_element(tree.begin() + lo, tree.begin() + mid, tree.begin() + hi, [&](auto i, auto j) {
            const Vec2 a = pos(i), b = pos(j);
            return x ? std::tie(a.x, a.y, i) < std::tie(b.x, b.y, j)
                     : std::tie(a.y, a.x, i) < std::tie(b.y, b.x, j);
        });
        self(self, lo, mid, !x);
        self(self, mid + 1, hi, !x);
    };
    build(build, 0, tree.size(), true);
    for (Vec2 a : islands) {
        std::size_t best = 0;
        double distance = std::numeric_limits<double>::infinity();
        auto visit = [&](auto& self, std::size_t lo, std::size_t hi, bool x) -> void {
            if (lo >= hi) return;
            const auto mid = (lo + hi) / 2;
            const auto slot = tree[mid];
            const Vec2 delta = a - pos(slot);
            const double d2 = delta.x * delta.x + delta.y * delta.y;
            if (d2 < distance || (d2 == distance && slot < best)) {
                distance = d2;
                best = slot;
            }
            const double gap = x ? delta.x : delta.y;
            const bool left = gap < 0;
            self(self, left ? lo : mid + 1, left ? mid : hi, !x);
            if (gap * gap <= distance) self(self, left ? mid + 1 : lo, left ? hi : mid, !x);
        };
        visit(visit, 0, tree.size(), true);
        const Vec2 q = pos(best);
        snap.airlines.push_back({static_cast<int>(ni), a.x, a.y, q.x, q.y});
    }
}

// FNV-1a on fixed-width words, low byte first. Do not hash padding, clocks or native sizes.
struct StageDigest {
    std::uint64_t value = 14695981039346656037ULL;

    void add(std::uint64_t word) {
        for (int i = 0; i < 8; ++i) {
            value ^= word & 255;
            value *= 1099511628211ULL;
            word >>= 8;
        }
    }

    void coordinate(double v) { add(std::bit_cast<std::uint64_t>(v == 0 ? 0.0 : v)); }
};

RouteStageHash snapshot_hash(const LiveSnapshot& snap, StageDigest copper = {}) {
    copper.add(snap.connections_total);
    copper.add(snap.connections_routed);
    copper.add(snap.segments.size());
    for (const auto& s : snap.segments) {
        copper.add(s.net);
        copper.add(s.layer);
        copper.coordinate(s.width_um);
        copper.coordinate(s.x0);
        copper.coordinate(s.y0);
        copper.coordinate(s.x1);
        copper.coordinate(s.y1);
    }
    copper.add(snap.vias_list.size());
    for (const auto& v : snap.vias_list) {
        copper.add(v.net);
        copper.add(v.layer_from);
        copper.add(v.layer_to);
        copper.coordinate(v.diameter_um);
        copper.coordinate(v.x);
        copper.coordinate(v.y);
    }
    StageDigest lines;
    lines.add(snap.airlines.size());
    for (const auto& a : snap.airlines) {
        lines.add(a.net);
        lines.coordinate(a.x0);
        lines.coordinate(a.y0);
        lines.coordinate(a.x1);
        lines.coordinate(a.y1);
    }
    return {snap.phase == "setup" ? "escape" : snap.phase, snap.pass, copper.value, lines.value};
}

LayerSpan live_layer_span(int layer) {
    return layer < 0 ? LayerSpan{-1, -1} : LayerSpan{layer, layer};
}

Shape make_plane_shape(const std::vector<Vec2>& outline, const std::vector<std::vector<Vec2>>& windows) {
    Shape s = Shape::polygon(outline);
    for (const auto& win : windows) {
        if (win.size() >= 3) s.holes.push_back(Shape::polygon(win));
    }
    return s;
}

Vec2 closest_point_on_segment(Vec2 p, Vec2 a, Vec2 b) {
    const Vec2 d = b - a;
    const double len2 = dot(d, d);
    if (len2 <= 0.0) return a;
    const double t = std::clamp(dot(p - a, d) / len2, 0.0, 1.0);
    return a + d * t;
}

bool nearest_point_on_planes(const std::vector<Shape>& planes, Vec2 p, Vec2& out) {
    if (planes.empty()) return false;
    for (const auto& s : planes) {
        if (point_in_shape(p, s)) {
            out = p;
            return true;
        }
    }
    double best_d2 = std::numeric_limits<double>::infinity();
    Vec2 best = p;
    bool found = false;
    auto consider_poly = [&](const Shape& s, const std::vector<Vec2>& poly) {
        const std::size_t n = poly.size();
        for (std::size_t i = 0; i < n; ++i) {
            const Vec2 q = closest_point_on_segment(p, poly[i], poly[(i + 1) % n]);
            if (dist_point_shape(q, s) > 1e-3) continue;
            const double dx = p.x - q.x, dy = p.y - q.y;
            const double d2 = dx * dx + dy * dy;
            if (d2 < best_d2) {
                best_d2 = d2;
                best = q;
                found = true;
            }
        }
    };
    for (const auto& s : planes) {
        if (s.pts.size() < 3) continue;
        consider_poly(s, s.pts);
        for (const auto& h : s.holes) {
            if (h.pts.size() >= 3) consider_poly(s, h.pts);
        }
    }
    if (!found) {
        for (const auto& s : planes) {
            if (!s.pts.empty()) {
                best = s.pts[0];
                found = true;
                break;
            }
        }
    }
    if (found) out = best;
    return found;
}

void append_fixed_wire_segments(const FixedWire& fw, LiveSnapshot& snap) {
    if (fw.pts.size() < 2) return;
    for (std::size_t k = 0; k + 1 < fw.pts.size(); ++k) {
        snap.segments.push_back(
            {fw.net, fw.layer, fw.width, fw.pts[k].x, fw.pts[k].y, fw.pts[k + 1].x, fw.pts[k + 1].y});
    }
}

LayerSpan resolved_fixed_via_span(const Board& board, const FixedVia& fv) {
    const bool valid_ps = fv.padstack >= 0 && static_cast<std::size_t>(fv.padstack) < board.vias.size();
    const bool has_override = fv.layer_from >= 0 || fv.layer_to >= 0 || fv.kind != ViaKind::Through;
    if (valid_ps) return effective_via_span(board, fv);
    return has_override ? resolve_via_span(board, fv) : LayerSpan{-1, -1};
}

LayerSpan resolved_padstack_via_span(const Board& board, int padstack) {
    if (padstack >= 0 && static_cast<std::size_t>(padstack) < board.vias.size()) {
        return effective_via_span(board, board.vias[static_cast<std::size_t>(padstack)]);
    }
    return LayerSpan{-1, -1};
}

void append_fixed_via_item(const Board& board, const FixedVia& fv, LiveSnapshot& snap) {
    const double dia = (fv.padstack >= 0 && static_cast<std::size_t>(fv.padstack) < board.vias.size())
                           ? board.vias[static_cast<std::size_t>(fv.padstack)].diameter
                           : 600.0;
    const LayerSpan vspan = resolved_fixed_via_span(board, fv);
    snap.vias_list.push_back({fv.net, fv.pos.x, fv.pos.y, dia, vspan.from, vspan.to});
}

// A junction costs no track. Split each centreline at its contacts so a
// branch pays only for the part of the track that it uses.
struct DetourGraph {
    struct Contact {
        int node;
        LayerSpan span;
        Shape shape;
        Vec2 pos;
    };
    struct Segment {
        int layer;
        Vec2 a, b;
        double radius;
        std::vector<std::pair<double, int>> cuts;

        double project(Vec2 point) const {
            return norm(closest_point_on_segment(point, a, b) - a);
        }
    };
    std::vector<Contact> contacts;
    std::vector<Segment> segments;
    std::vector<std::vector<std::pair<int, double>>> edges;
    std::vector<bool> via;

    int vertex(bool is_via = false) {
        edges.emplace_back();
        via.push_back(is_via);
        return static_cast<int>(edges.size()) - 1;
    }

    void join(int i, int j, double length = 0) {
        edges[i].emplace_back(j, length);
        edges[j].emplace_back(i, length);
    }

    void wire(int layer, double width, const std::vector<Vec2>& pts) {
        for (std::size_t k = 1; k < pts.size(); ++k)
            segments.push_back({layer, pts[k - 1], pts[k], width / 2, {}});
    }

    void junction(Segment& s, Segment& t) {
        if (s.layer != t.layer) return;
        const double reach = s.radius + t.radius;
        if (std::max(s.a.x, s.b.x) + reach < std::min(t.a.x, t.b.x) ||
            std::max(t.a.x, t.b.x) + reach < std::min(s.a.x, s.b.x) ||
            std::max(s.a.y, s.b.y) + reach < std::min(t.a.y, t.b.y) ||
            std::max(t.a.y, t.b.y) + reach < std::min(s.a.y, s.b.y)) return;
        if (!shapes_connect(Shape::capsule(s.a, s.b, s.radius), Shape::capsule(t.a, t.b, t.radius))) return;
        const auto cut = [&](Vec2 a, Vec2 b) {
            const int v = vertex();
            s.cuts.emplace_back(s.project(a), v);
            t.cuts.emplace_back(t.project(b), v);
        };
        const Vec2 u = s.b - s.a, v = t.b - t.a;
        const double det = cross(u, v);
        if (det != 0) {
            const double a = cross(t.a - s.a, v) / det;
            const double b = cross(t.a - s.a, u) / det;
            if (a >= 0 && a <= 1 && b >= 0 && b <= 1) {
                cut(s.a + u * a, t.a + v * b);
                return;
            }
        }
        // For parallel overlap keep both ends. Otherwise use the nearest contact.
        double best = std::numeric_limits<double>::infinity();
        Vec2 x, y;
        const auto consider = [&](Vec2 a, Vec2 b) {
            const double d = norm(a - b);
            if (det == 0 && d <= reach) cut(a, b);
            if (d < best) {
                best = d;
                x = a;
                y = b;
            }
        };
        for (auto a : {s.a, s.b}) consider(a, closest_point_on_segment(a, t.a, t.b));
        for (auto b : {t.a, t.b}) consider(closest_point_on_segment(b, s.a, s.b), b);
        if (det != 0) cut(x, y);
    }

    void connect() {
        for (std::size_t i = 0; i < contacts.size(); ++i) {
            const auto& c = contacts[i];
            for (std::size_t j = 0; j < i; ++j) {
                const auto& d = contacts[j];
                if (c.node != d.node && c.span.from <= d.span.to && d.span.from <= c.span.to &&
                    shapes_connect(c.shape, d.shape))
                    join(c.node, d.node);
            }
            for (auto& s : segments) {
                if (c.span.contains(s.layer) && shapes_connect(Shape::capsule(s.a, s.b, s.radius), c.shape)) {
                    const int at = vertex();
                    join(c.node, at);
                    s.cuts.emplace_back(s.project(c.pos), at);
                }
            }
        }
        for (std::size_t i = 0; i < segments.size(); ++i) {
            for (std::size_t j = i + 1; j < segments.size(); ++j) junction(segments[i], segments[j]);
            auto& cuts = segments[i].cuts;
            std::sort(cuts.begin(), cuts.end());
            for (std::size_t k = 1; k < cuts.size(); ++k)
                join(cuts[k - 1].second, cuts[k].second, cuts[k].first - cuts[k - 1].first);
        }
    }

    void measure(ConnectionDetour& row, const RouterOptions& opt) const {
        using Cost = std::pair<double, int>;
        using Entry = std::pair<Cost, int>;
        std::priority_queue<Entry, std::vector<Entry>, std::greater<>> queue;
        std::vector<Cost> best(edges.size(), {std::numeric_limits<double>::infinity(), 0});
        best[row.from] = {0, 0};
        queue.emplace(best[row.from], row.from);
        while (!queue.empty()) {
            auto [cost, u] = queue.top();
            queue.pop();
            if (cost != best[u]) continue;
            if (u == row.to) {
                row.routed_mm = cost.first / 1000;
                row.vias = cost.second;
                if (row.airline_mm > 0) row.ratio = *row.routed_mm / row.airline_mm;
                row.flagged = (row.ratio && *row.ratio > opt.detour_ratio) || *row.vias > opt.detour_vias;
                return;
            }
            for (auto [v, length] : edges[u]) {
                Cost next{cost.first + length, cost.second + via[v]};
                if (next < best[v]) {
                    best[v] = next;
                    queue.emplace(next, v);
                }
            }
        }
    }
};

}  // namespace

std::vector<ConnectionDetour> connection_detours(const Board& board, const RouteResult& result,
                                               int net, const RouterOptions& opt) {
    const auto& pads = board.nets.at(net).pads;
    const auto& route = result.nets.at(net);
    if (pads.size() < 2 || route.fanout) return {};
    DetourGraph graph;
    std::set<int> rest;
    const auto pad = [&](int i) -> const Pad& { return board.pads.at(pads[i]); };
    for (std::size_t i = 0; i < pads.size(); ++i) {
        const int node = graph.vertex();
        const auto& pin = pad(node);
        if (board.pad_place(pin) != PadPlace::OnBoard) continue;
        rest.insert(node);
        for (const auto& c : pin.copper) {
            LayerSpan span = c.layer < 0 ? LayerSpan{0, static_cast<int>(board.layers.size()) - 1}
                                         : LayerSpan{c.layer, c.layer};
            graph.contacts.push_back({node, span, c.shape, pin.pos});
        }
    }
    if (rest.size() < 2) return {};
    const auto add_via = [&](int ps, Vec2 pos, LayerSpan span) {
        if (!span.well_formed() || ps < 0 || static_cast<std::size_t>(ps) >= board.vias.size()) return;
        graph.contacts.push_back({graph.vertex(true), span, Shape::circle(pos, board.vias[ps].diameter / 2), pos});
    };
    for (const auto& w : route.wires) graph.wire(w.layer, w.width, w.pts);
    for (const auto& v : route.vias) add_via(v.padstack, v.pos, resolved_padstack_via_span(board, v.padstack));
    for (std::size_t k = 0; k < board.fixed_wires.size(); ++k) {
        const auto& w = board.fixed_wires[k];
        if (w.net == net && !(k < result.fixed_wire_removed.size() && result.fixed_wire_removed[k]))
            graph.wire(w.layer, w.width, w.pts);
    }
    for (const auto& part : result.fixed_wire_kept_parts) {
        const auto& w = part.second;
        if (w.net == net) graph.wire(w.layer, w.width, w.pts);
    }
    for (std::size_t k = 0; k < board.fixed_vias.size(); ++k) {
        const auto& v = board.fixed_vias[k];
        if (v.net == net && !(k < result.fixed_via_removed.size() && result.fixed_via_removed[k]))
            add_via(v.padstack, v.pos, resolved_fixed_via_span(board, v));
    }
    graph.connect();

    // Prim on pad centres. Copper and search order cannot change the chosen pairs.
    std::vector<ConnectionDetour> rows;
    using Edge = std::tuple<double, int, int>;
    std::vector<Edge> best(pads.size());
    int i = *rest.begin();
    rest.erase(i);
    while (!rest.empty()) {
        for (int j : rest) {
            Edge candidate{norm(pad(i).pos - pad(j).pos), i, j};
            if (rows.empty() || candidate < best[j]) best[j] = candidate;
        }
        Edge edge = best[*rest.begin()];
        for (int j : rest) edge = std::min(edge, best[j]);
        auto& row = rows.emplace_back();
        row.from = std::get<1>(edge);
        row.to = std::get<2>(edge);
        row.airline_mm = std::get<0>(edge) / 1000;
        graph.measure(row, opt);
        i = row.to;
        rest.erase(i);
    }
    return rows;
}
}  // namespace kr

namespace kr::grid_router {

namespace {

struct RunMonitor {
    const GridRouter* owner = nullptr;
    std::unique_ptr<ProgressWatchdog> watchdog;
    std::function<void(const std::string&, int)> emit_snapshot;
    std::vector<int> net_routed;
    int committed_routed = 0;
    int total_conns = 0;
    bool prepared = false;
    bool emit_all_checkpoints = false;
    bool emit_settled_checkpoints = false;
};

thread_local RunMonitor* g_active_monitor = nullptr;

struct ScopedMonitor {
    RunMonitor* prev = nullptr;
    explicit ScopedMonitor(RunMonitor* cur) : prev(g_active_monitor) { g_active_monitor = cur; }
    ~ScopedMonitor() { g_active_monitor = prev; }
    ScopedMonitor(const ScopedMonitor&) = delete;
    ScopedMonitor& operator=(const ScopedMonitor&) = delete;
};

int parse_negotiate_pass(const std::string& phase_name) {
    static constexpr std::string_view kPrefix = "negotiate ";
    if (phase_name.size() <= kPrefix.size() || phase_name.compare(0, kPrefix.size(), kPrefix) != 0) return 0;
    int pass = 0;
    for (std::size_t i = kPrefix.size(); i < phase_name.size(); ++i) {
        const char c = phase_name[i];
        if (c < '0' || c > '9') return 0;
        pass = pass * 10 + (c - '0');
    }
    return pass;
}

bool is_settled_checkpoint_phase(const std::string& name) {
    return name == "endgame" || name == "second chance" || name == "repair" || name == "cleanup" ||
           name == "cleanup second chance" || name == "via pair removal" || name == "layer-change reroute" ||
           name == "post-via recovery";
}

bool is_checkpoint_phase(const std::string& name) {
    return parse_negotiate_pass(name) > 0 || is_settled_checkpoint_phase(name);
}

// A pad-to-pad reroute can leave a small, deliberately connected pour floating.
// For a fully replaced single-layer route, reconnect an old landing to the nearest
// routed vertex. Never copy back an unchecked track or infer a new pour target.
void reconnect_pour(const Board& board, const detail::ExistingCopper& old, const Plane& plane,
                    RouteResult& result, const RouterOptions& opt) {
    const int net = plane.net;
    auto& route = result.nets[net];
    if (!route.complete() || route.fanout || route.wires.empty() || !route.vias.empty() ||
        !route.arcs.empty() || route.connections_off_board) return;
    const auto same_net = [net](const auto& item) { return item.net == net; };
    if (std::any_of(board.fixed_wires.begin(), board.fixed_wires.end(), same_net) ||
        std::any_of(board.fixed_vias.begin(), board.fixed_vias.end(), same_net)) return;

    const Shape pour = make_plane_shape(plane.outline, plane.windows);
    for (int pi : board.nets[net].pads)
        for (const auto& c : board.pads[pi].copper)
            if ((c.layer < 0 || c.layer == plane.layer) && shapes_connect(c.shape, pour)) return;
    const double width = route.wires.front().width;
    for (const auto& wire : route.wires) {
        if (wire.layer != plane.layer || wire.width != width) return;
        for (std::size_t k = 1; k < wire.pts.size(); ++k)
            if (shapes_connect(Shape::capsule(wire.pts[k - 1], wire.pts[k], width / 2), pour)) return;
    }

    Vec2 start, end;
    double best = std::numeric_limits<double>::infinity();
    double removed = 0;
    for (std::size_t i = 0; i < old.segs.size(); ++i) {
        const auto& seg = old.segs[i];
        if (seg.net != net || seg.layer != plane.layer || old.seg_removed[i] != detail::Removal::Rerouted) continue;
        removed += norm(seg.b - seg.a);
        for (Vec2 pt : {seg.a, seg.b}) {
            if (!point_in_shape(pt, pour)) continue;
            for (const auto& wire : route.wires) {
                for (Vec2 v : wire.pts) {
                    const Vec2 d = v - pt;
                    const double length = std::max(std::abs(d.x), std::abs(d.y)) +
                                          (std::sqrt(2.0) - 1) * std::min(std::abs(d.x), std::abs(d.y));
                    if (length >= best) continue;
                    best = length;
                    start = v;
                    end = pt;
                }
            }
        }
    }
    if (!std::isfinite(best)) return;
    if (best <= removed) {
        const Vec2 d = end - start;
        const double step = std::min(std::abs(d.x), std::abs(d.y));
        const Vec2 diag{std::copysign(step, d.x), std::copysign(step, d.y)};
        for (Vec2 bend : {start + diag, end - diag}) {
            RoutedWire link{plane.layer, width, {start}};
            if (norm(bend - start) > kZeroGap && norm(end - bend) > kZeroGap) link.pts.push_back(bend);
            link.pts.push_back(end);
            route.wires.push_back(std::move(link));
            if (detail::verify_routes_raw(board, result, opt).empty()) {
                result.notes.push_back("reconnected existing pour on " + board.nets[net].name);
                return;
            }
            route.wires.pop_back();
        }
    }
    result.notes.push_back("could not reconnect existing pour on " + board.nets[net].name + ", check after refill");
}

}  // namespace

bool GridRouter::prepare(RouteResult& res) {
    prepare_stopped_early_ = false;
    res.nets.resize(b_.nets.size());
    auto finish_setup_counts = [&]() {
        plan_nets();
        for (const auto& msg : policy_.errors) note(res, "policy error: " + msg);
        for (const auto& msg : policy_.warnings) note(res, "policy warning: " + msg);
        // Plan item 36: said even when nothing can be routed.
        res.off_board_pads = off_board_pads_;
        res.connections_off_board = 0;
        for (const auto& p : plans_) res.connections_off_board += p.off_board_conns;
        plan_existing(res);
        report_existing(res);
        res.nets_skipped = skipped_;
        if (skipped_ > 0) note(res, std::to_string(skipped_) + " nets skipped as requested (left to copper pours)");
    };
    auto abort_prepare = [&]() -> bool {
        if (!escapes_.empty() || !pad_via_vias_.empty()) {
            if (work_.fixed_wires.size() > base_wires_) work_.fixed_wires.resize(base_wires_);
            if (work_.fixed_vias.size() > base_vias_) work_.fixed_vias.resize(base_vias_);
            escapes_.clear();
            escape_fringe_.clear();
            pad_via_vias_.clear();
            pad_via_report_ = {};
        }
        prepare_stopped_early_ = true;
        return false;
    };
    if (opt_.auto_planes || !opt_.plane_specs.empty() || opt_.power_stage_pours || !opt_.zone_families.empty()) {
        phase("power planes");
        if (deadline_expired()) {
            finish_setup_counts();
            return abort_prepare();
        }
        apply_power_planes(res);
        if (deadline_expired()) {
            finish_setup_counts();
            return abort_prepare();
        }
    }
    phase("setup");
    finish_setup_counts();
    if (deadline_expired()) return abort_prepare();
    choose_grid(res);
    if (nl_ == 0 || nx_ == 0) return false;
    if (deadline_expired()) return abort_prepare();
    if (opt_.escape_planner) phase("escape planning");
    plan_escapes(res);
    if (deadline_expired()) return abort_prepare();
    phase("static build");
    build_static();
    if (deadline_expired()) return abort_prepare();
    build_coarse();
    if (deadline_expired()) return abort_prepare();
    build_heuristic();
    if (deadline_expired()) return abort_prepare();
    build_dir_steps();
    allocate_edge_cache();
    if (deadline_expired()) return abort_prepare();
    build_via_classes();
    if (deadline_expired()) return abort_prepare();
    build_global_graph();
    if (deadline_expired()) return abort_prepare();
    build_stamp_tables();
    allocate();
    if (deadline_expired()) return abort_prepare();
    if (pool_) pool_->configure_domains(detail::detect_l3_domains());
    build_terminals(res);
    if (deadline_expired()) return abort_prepare();
    build_class_tests();
    if (deadline_expired()) return abort_prepare();
    compute_reach();
    build_corridor_pad_disks();
    if (deadline_expired()) return abort_prepare();
    return true;
}

void GridRouter::export_unprepared_result(RouteResult& res) {
    res.nets.resize(b_.nets.size());
    res.connections = 0;
    res.nets_to_route = 0;
    const bool timed_out = deadline_expired();
    const std::string reason = timed_out ? "time limit reached" : "cancelled before routing";
    for (std::size_t ni = 0; ni < b_.nets.size() && ni < plans_.size(); ++ni) {
        const NetPlan& p = plans_[ni];
        NetRoute& out = res.nets[ni];
        out = NetRoute{};
        out.connections_off_board = p.off_board_conns;
        if (!p.routable) continue;
        ++res.nets_to_route;
        const Net& bn = b_.nets[ni];
        out.connections = p.fanout ? p.fanout_count : std::max(0, p.on_board - 1);
        int existing_conns = p.existing;
        std::vector<uint8_t> fanout_ex = p.fanout_existing;
        if (inc_ && existing_conns == 0 && existing_.pad_group.size() == b_.pads.size()) {
            if (p.fanout) {
                fanout_ex.assign(bn.pads.size(), 0);
                for (std::size_t k = 0; k < bn.pads.size() && k < p.fanout_pad.size(); ++k) {
                    if (p.off(k) || !p.fanout_pad[k]) continue;
                    const int g = existing_.pad_group[static_cast<std::size_t>(bn.pads[k])];
                    if (g >= 0 && static_cast<std::size_t>(g) < existing_.group_pour.size() &&
                        existing_.group_pour[static_cast<std::size_t>(g)]) {
                        fanout_ex[k] = 1;
                        ++existing_conns;
                    }
                }
            } else {
                std::map<int, int> group_sizes;
                for (std::size_t k = 0; k < bn.pads.size(); ++k) {
                    if (p.off(k)) continue;
                    const int g = existing_.pad_group[static_cast<std::size_t>(bn.pads[k])];
                    if (g >= 0) ++group_sizes[g];
                }
                for (const auto& [g, sz] : group_sizes) {
                    (void)g;
                    if (sz > 1) existing_conns += sz - 1;
                }
            }
        }
        out.connections_existing = existing_conns;
        out.connections_routed = existing_conns;
        out.fanout = p.fanout;
        if (p.fanout) out.fanout_pads = p.fanout_pad;
        res.connections += out.connections;
        if (out.connections_routed < out.connections) {
            std::string pads_list;
            bool skipped_root = false;
            std::set<int> root_groups;
            for (std::size_t k = 0; k < bn.pads.size(); ++k) {
                if (p.off(k)) continue;
                if (p.fanout && (k >= p.fanout_pad.size() || !p.fanout_pad[k])) continue;
                if (p.fanout && k < fanout_ex.size() && fanout_ex[k]) continue;
                if (!p.fanout) {
                    const int g = (inc_ && existing_.pad_group.size() == b_.pads.size())
                                      ? existing_.pad_group[static_cast<std::size_t>(bn.pads[k])]
                                      : -1;
                    if (!skipped_root) {
                        skipped_root = true;
                        if (g >= 0) root_groups.insert(g);
                        continue;
                    }
                    if (g >= 0 && root_groups.count(g)) continue;
                }
                const Pad& pad = b_.pads[static_cast<std::size_t>(bn.pads[k])];
                const std::string pname = pad.ref + "-" + pad.pin;
                if (!pads_list.empty()) pads_list += " ";
                pads_list += pname;
                if (opt_.explain_unrouted) {
                    UnroutedExplain e;
                    e.pad = pname;
                    e.stage = reason;
                    e.kind = "not checked (time limit)";
                    e.where = pad.pos;
                    const WindowBoxUm pad_window{pad.pos.x, pad.pos.y, pad.pos.x, pad.pos.y, true};
                    e.scoped_core = make_scoped_no_core_explanation("time_limit_reached", pad_window);
                    out.explain.push_back(std::move(e));
                }
            }
            if (!pads_list.empty()) out.issues.push_back(reason + ": " + pads_list);
        }
    }
    res.nets_complete = 0;
    res.connections_routed = 0;
    res.connections_existing = 0;
    for (const auto& n : res.nets) {
        res.connections_routed += n.connections_routed;
        res.connections_existing += n.connections_existing;
        if (n.connections > 0 && n.complete()) res.nets_complete++;
    }
}

SelfCheck GridRouter::probe_long_steps() {
    RouteResult res;
    SelfCheck out;
    if (!prepare(res)) return out;
    int net = -1;
    for (std::size_t n = 0; n < plans_.size() && net < 0; ++n)
        if (plans_[n].routable) net = static_cast<int>(n);
    if (net < 0 || nx_ < 24 || ny_ < 24) return out;
    // One path twice: as the search would give it (a neighbour at each step), and with its
    // straight runs given by their ends only (steps of five, four and three cells, along a row,
    // a column and both diagonals). The cells in reach of a run are those in reach of its unit
    // steps, so the two must leave the same occupancy maps.
    const int x0 = nx_ / 2 - 8, y0 = ny_ / 2 - 6;
    const int corner[5][2] = {{x0, y0}, {x0 + 5, y0}, {x0 + 9, y0 + 4}, {x0 + 9, y0 + 7}, {x0 + 6, y0 + 10}};
    Conn unit, sparse;
    for (int k = 0; k < 5; ++k) {
        sparse.nodes.push_back(static_cast<int>(idx(0, corner[k][0], corner[k][1])));
        if (k == 0) {
            unit.nodes.push_back(sparse.nodes.back());
            continue;
        }
        int x = corner[k - 1][0], y = corner[k - 1][1];
        while (x != corner[k][0] || y != corner[k][1]) {
            x += (corner[k][0] > x) - (corner[k][0] < x);
            y += (corner[k][1] > y) - (corner[k][1] < y);
            unit.nodes.push_back(static_cast<int>(idx(0, x, y)));
        }
    }
    unit.narrow.assign(unit.nodes.size(), 0);
    sparse.narrow.assign(sparse.nodes.size(), 0);
    NetState& st = states_[static_cast<std::size_t>(net)];
    auto stamped = [&](const Conn& c, std::vector<uint16_t>& exact, std::vector<uint16_t>& margin) {
        st.conns.assign(1, c);
        stamp_net(net, +1);
        exact.assign(count_.begin(), count_.end());
        margin.assign(count_m_.begin(), count_m_.end());
        check_maps();  // the 2D via maps, the block counts and the net's box, with it stamped
        stamp_net(net, -1);
        st.conns.clear();
        for (std::size_t i = 0; i < count_.size(); ++i) self_.occupancy += (count_[i] != 0) + (count_m_[i] != 0);
    };
    std::vector<uint16_t> ue, um, se, sm;
    stamped(unit, ue, um);
    stamped(sparse, se, sm);
    ++self_.runs;
    long long cells = 0;
    for (std::size_t i = 0; i < ue.size(); ++i) {
        self_.occupancy += (ue[i] != se[i]) + (um[i] != sm[i]);
        cells += ue[i] != 0;
    }
    if (cells == 0) ++self_.occupancy;  // the path stamped nothing: the probe proved nothing
    // Query the middle of a sparse segment with both starts outside the search radius.
    const int other = net == 0 ? 1 : 0;
    if (static_cast<std::size_t>(other) < plans_.size() && plans_[other].routable) {
        Conn across;
        const int x = nx_ / 2, y = ny_ / 2;
        across.nodes = {static_cast<int>(idx(0, 1, y)), static_cast<int>(idx(0, nx_ - 2, y))};
        across.narrow.assign(2, 0);
        st.conns.assign(1, across);
        stamp_net(net, +1);
        const double w = plans_[other].w;
        self_.occupancy += !net_exact_conflict(other, 0, x, y, w, false, true, 0, net);
        self_.occupancy += !segment_exact_conflict_with(other, 0, x, 1, x, ny_ - 2, w, net);
        stamp_net(net, -1);
        st.conns.clear();
    }
    return self_;
}

RouteResult GridRouter::run(long long test_budget) {
    // Plan item 209: only the first run of a call records. A replay sets up that one.
    if (opt_.wave_capture && std::exchange(opt_.wave_capture->started, true)) opt_.wave_capture = nullptr;
    const auto t0 = profile_now();
    t_start_ = t0;
    init_deadline(t0);
    RouteResult res;
    RunMonitor monitor;
    monitor.owner = this;
    monitor.emit_all_checkpoints = !spec_master_ && opt_.checkpoint && static_cast<bool>(opt_.on_checkpoint);
    monitor.emit_settled_checkpoints = !spec_master_ && !opt_.checkpoint && static_cast<bool>(opt_.on_checkpoint);
    // Require an explicitly provided thread-safe watchdog_log sink; never fall back to opt_.log
    // because the background timer thread runs concurrently with routing-thread logging.
    if (!spec_master_ && opt_.watchdog_s > 0.0 && opt_.watchdog_log) {
        monitor.watchdog = std::make_unique<ProgressWatchdog>(opt_.watchdog_s, opt_.watchdog_log);
    }
    if (monitor.emit_all_checkpoints || monitor.emit_settled_checkpoints) {
        monitor.emit_snapshot = [this, &res](const std::string& stage, int pass) {
            RouteResult snap;
            snap.nets.resize(b_.nets.size());
            snap.grid_um = res.grid_um;
            snap.grid_nx = res.grid_nx;
            snap.grid_ny = res.grid_ny;
            snap.nets_to_route = res.nets_to_route;
            snap.iterations = pass;
            snap.fixed_wire_removed = res.fixed_wire_removed;
            snap.fixed_via_removed = res.fixed_via_removed;
            snap.fixed_wire_kept_parts = res.fixed_wire_kept_parts;
            export_result(snap);
            // Share finish_escapes()'s const escape exporter so mid-run checkpoints emit only
            // used escapes with identical same-layer stub trimming (never dangling unused escapes).
            if (!escapes_.empty() && work_.fixed_wires.size() > base_wires_) collect_used_escapes(snap);
            snap.nets_complete = 0;
            snap.connections_routed = 0;
            snap.connections_existing = 0;
            for (const auto& n : snap.nets) {
                snap.connections_routed += n.connections_routed;
                snap.connections_existing += n.connections_existing;
                if (n.connections > 0 && n.complete()) snap.nets_complete++;
            }
            opt_.on_checkpoint(snap, stage, pass);
        };
    }
    ScopedMonitor mon_guard(&monitor);
    if (!prepare(res)) {
        if (prepare_stopped_early_) {
            export_unprepared_result(res);
            phase("verify");
            progress("verify");
            res.audit = detail::audit_copper(b_, res, raw_opt_);
            for (const auto& msg : obstacle_zone_notes_) res.notes.push_back(msg);
            if (deadline_expired()) {
                std::string tphase;
                {
                    std::lock_guard<std::mutex> lk(time_limit_phase_mu_);
                    tphase = time_limit_phase_;
                }
                note(res, "time limit reached during " + (tphase.empty() ? std::string("setup") : tphase));
            } else if (cancelled() || live_stop_requested()) {
                note(res, "cancelled: routing stopped early; the result is what was routed by then");
            }
            finish_profile(res);
            const WorkSnap total = work_now();
            res.expansions = total.expansions;
            res.searches = total.searches;
            stopped_early_.store(true, std::memory_order_relaxed);
            res.stopped_early = true;
            res.seconds = std::chrono::duration<double>(profile_now() - t0).count();
            if (monitor.watchdog) monitor.watchdog->stop();
            progress("done");
            return res;
        }
        if (monitor.watchdog) monitor.watchdog->stop();
        finish_profile(res);
        res.seconds = std::chrono::duration<double>(profile_now() - t0).count();
        return res;
    }
    monitor.prepared = true;
    monitor.net_routed.resize(states_.size(), 0);
    int existing_routed = 0;
    for (std::size_t ni = 0; ni < plans_.size(); ++ni) {
        monitor.net_routed[ni] = states_[ni].routed;
        if (!plans_[ni].routable) continue;
        monitor.total_conns += plans_[ni].fanout ? plans_[ni].fanout_count : std::max(0, plans_[ni].on_board - 1);
        existing_routed += states_[ni].routed;
    }
    monitor.committed_routed = existing_routed;
    if (monitor.watchdog) monitor.watchdog->record_commit("", existing_routed, monitor.total_conns);
    if (monitor.emit_all_checkpoints)
        maybe_checkpoint(opt_.escape_planner || !escapes_.empty() ? "escape" : "prepare", 0);
    live_publish(res, "setup");
    negotiate(res, test_budget);
    phase("export");
    export_result(res);
    if (opt_.conflict_repair && !out_of_time() && !live_stop_requested()) {
        phase("conflict repair");
        progress("conflict repair");
        conflict_repair_pass(res);
        check_maps();
    }
    if (opt_.core_grow && !out_of_time() && !live_stop_requested()) {
        phase("core grow");
        progress("core grow");
        core_grow_pass(res);
        check_maps();
    }
    if (!opt_.local_blockers.empty() && !out_of_time() && !live_stop_requested()) {
        phase("local blocker repair");
        progress("local blocker repair");
        local_blocker_repair_pass(res);
        check_maps();
    }
    // Snapshot exported wire polylines only when --explain-unrouted needs to sync smoothed
    // copper after pull-tight (zero cost on default runs).
    std::vector<std::vector<std::vector<Vec2>>> pre_smooth;
    if (opt_.explain_unrouted && opt_.cleanup) {
        pre_smooth.resize(b_.nets.size());
        for (std::size_t ni = 0; ni < b_.nets.size(); ++ni) {
            pre_smooth[ni].reserve(res.nets[ni].wires.size());
            for (const auto& w : res.nets[ni].wires) pre_smooth[ni].push_back(w.pts);
        }
    }
    int smoothed = 0;
    std::vector<std::size_t> smoothed_wire_counts;
    // Smooth while the escapes are still fixed copper of the board: pull-tight then can't
    // straighten an escape's dog-leg away from a path that ends part-way along its stub.
    if (opt_.cleanup && !deadline_expired() && !live_stop_requested()) {
        phase("smoothing");
        std::vector<uint8_t> skip_smooth;
        if (!net_guide_.empty()) {
            bool any_guided = false;
            skip_smooth.assign(b_.nets.size(), 0);
            for (std::size_t ni = 0; ni < b_.nets.size() && ni < net_guide_.size(); ++ni) {
                if (net_guide_[ni] != nullptr) {
                    skip_smooth[ni] = 1;
                    any_guided = true;
                }
            }
            if (!any_guided) skip_smooth.clear();
        }
        std::function<bool()> smooth_stop;
        if (has_deadline_ || opt_.live_view || opt_.live_stop_source) {
            smooth_stop = [this]() { return deadline_expired() || live_stop_requested(); };
        }
        smoothed = detail::pull_tight(b_, res, opt_, skip_smooth.empty() ? nullptr : &skip_smooth, smooth_stop);
        if (smoothed > 0) note(res, "pull-tight straightened " + std::to_string(smoothed) + " wires");
        if (opt_.explain_unrouted) {
            smoothed_wire_counts.resize(b_.nets.size(), 0);
            for (std::size_t ni = 0; ni < b_.nets.size(); ++ni) smoothed_wire_counts[ni] = res.nets[ni].wires.size();
        }
    }
    if (opt_.escape_planner) phase("finish escapes");
    finish_escapes(res);
    if ((opt_.poured_inner_layers != 0 || (opt_.c10_pad_recovery && opt_.cleanup)) &&
        !out_of_time() && !live_stop_requested()) {
        phase("narrow-gap recovery");
        std::function<bool()> rec_stop;
        if (has_deadline_ || opt_.cancel || opt_.live_view || opt_.live_stop_source) {
            rec_stop = [this]() { return out_of_time() || live_stop_requested(); };
        }
        const int recovered = detail::recover_narrow_gaps(b_, res, opt_, rec_stop);
        if (recovered > 0) note(res, "narrow-gap recovery connected " + std::to_string(recovered) + " open connections");
    }
    if (opt_.post_smooth_recovery && !out_of_time() && !live_stop_requested()) {
        phase("post-smooth recovery");
        const int recovered =
            detail::post_smooth_clear_path_recovery(b_, res, opt_, detail::RecoveryCopper::AsWritten,
                [this] { return out_of_time() || live_stop_requested(); });
        if (recovered > 0)
            note(res, "post-smooth recovery connected " + std::to_string(recovered) + " open connections");
    }
    if (opt_.gnd_conegotiate && !out_of_time() && !live_stop_requested()) {
        phase("gnd co-negotiate");
        const int recovered =
            detail::gnd_conegotiate_bcu(b_, res, opt_, detail::RecoveryCopper::AsWritten,
                [this] { return out_of_time() || live_stop_requested(); });
        if (recovered > 0)
            note(res, "gnd co-negotiation connected " + std::to_string(recovered) + " open connections");
    }
    if (opt_.explain_unrouted) {
        phase("explain");
        explain_unrouted_nets(res, smoothed > 0 ? &pre_smooth : nullptr,
                              smoothed > 0 ? &smoothed_wire_counts : nullptr);
    } else if (opt_.conflict_repair) {
        attach_conflict_repair_explanations(res);
    }

    phase("verify");
    progress("verify");
    // Before the rollback below removes them: the apertures two nets reached, for route_board().
    for (const auto& c : detail::contested_mask_claims(b_, res, opt_))
        res.contested_mask_apertures.push_back({static_cast<int>(c.keepout), c.keep});
    // Safety net: exact verification, dropping offenders until clean.
    RouterOptions verify_opt = opt_;
    if (!escalated_floors_.empty()) {
        res.used_fab_floor_escalation = true;
        res.escalated_nets.clear();
        for (const auto& [nm, fl] : escalated_floors_) {
            (void)fl;
            res.escalated_nets.push_back(nm);
        }
        std::sort(res.escalated_nets.begin(), res.escalated_nets.end());
        verify_opt.escalation.mode = EscalationMode::Disclosed;
    }
    int guard = opt_.verify ? static_cast<int>(b_.nets.size()) + 1 : 0;
    while (guard-- > 0) {
        auto v = detail::verify_routes_raw(b_, res, verify_opt);  // verify_opt already includes the margin
        if (v.empty()) break;
        std::map<int, int> hits;
        auto has_routed = [&](int ni) {
            return ni >= 0 && static_cast<std::size_t>(ni) < res.nets.size() &&
                   (!res.nets[static_cast<std::size_t>(ni)].wires.empty() ||
                    !res.nets[static_cast<std::size_t>(ni)].vias.empty());
        };
        for (const auto& x : v) {
            if (has_routed(x.net_a)) hits[x.net_a]++;
            if (x.net_b != x.net_a && has_routed(x.net_b)) hits[x.net_b]++;
        }
        if (hits.empty()) break;
        // Prefer dropping a regular routed net over wiping out an entire --skip-net plane-fanout
        // net (which may hold dozens of independent power/ground fanout vias).
        bool any_non_fanout = false;
        for (const auto& [ni, cnt] : hits) {
            (void)cnt;
            if (!res.nets[static_cast<std::size_t>(ni)].fanout) {
                any_non_fanout = true;
                break;
            }
        }
        int worst = -1;
        int worst_hits = -1;
        for (const auto& [ni, cnt] : hits) {
            if (any_non_fanout && res.nets[static_cast<std::size_t>(ni)].fanout) continue;
            if (cnt > worst_hits) {
                worst_hits = cnt;
                worst = ni;
            }
        }
        if (worst < 0) break;
        std::string why = v.front().what;
        for (const auto& x : v)
            if (x.net_a == worst || x.net_b == worst) {
                why = x.what;
                break;
            }
        std::ostringstream ss;
        ss << "verifier: removed net '" << b_.nets[worst].name << "' (" << why << ")";
        res.notes.push_back(ss.str());
        res.nets[worst].wires.clear();
        res.nets[worst].vias.clear();
        res.nets[worst].connections_routed = res.nets[worst].connections_existing;  // its existing copper stays
        res.nets[worst].issues = {"removed by the exact clearance verifier (" + why + ")"};
        if (opt_.explain_unrouted || opt_.conflict_repair) {
            UnroutedExplain e;
            e.pad = "*";
            e.stage = res.nets[worst].issues.front();
            e.kind = "verifier";
            e.where = v.front().where;
            for (const auto& x : v)
                if (x.net_a == worst || x.net_b == worst) {
                    e.where = x.where;
                    const int o = x.net_a == worst ? x.net_b : x.net_a;
                    if (o >= 0) e.blockers.push_back({b_.nets[o].name, 1});
                    break;
                }
            e.scoped_core = make_scoped_no_core_explanation(
                "verifier_dropped", WindowBoxUm{e.where.x, e.where.y, e.where.x, e.where.y, true});
            res.nets[worst].explain = {e};
        }
        res.nets_dropped_by_verifier++;
    }
    if (opt_.detour_retry && opt_.verify && !policy_.kelvin_active && !opt_.escape_lanes &&
        !opt_.bus_corridors && !opt_.qfn_underpad_escape && !plane_plan_.enabled) {
        for (std::size_t ni = 0; ni < res.nets.size(); ++ni) {
            if (out_of_time() || live_stop_requested()) break;
            if (ni < net_guide_.size() && net_guide_[ni]) continue;
            if (std::any_of(escapes_.begin(), escapes_.end(), [ni](const auto& e) {
                    return e.used && e.net == static_cast<int>(ni);
                })) continue;
            if (retry_detour(b_, res, static_cast<int>(ni), verify_opt))
                note(res, "detour retry improved " + b_.nets[ni].name);
        }
    }
    if ((opt_.taut_corridor || opt_.tangent_paths) && !out_of_time() && !live_stop_requested()) {
        phase("taut corridor");
        progress("taut corridor");
        RouterOptions taut_opt = raw_opt_;
        taut_opt.escalation.mode = verify_opt.escalation.mode;
        ProtectedIntent taut_intent;
        if (!net_guide_.empty()) {
            for (std::size_t ni = 0; ni < b_.nets.size() && ni < net_guide_.size(); ++ni) {
                if (net_guide_[ni] != nullptr) taut_intent.locked_nets.insert(static_cast<int>(ni));
            }
        }
        // The masks refer to the input board. plan_existing already applied them to b_.
        auto removed_wires = std::exchange(res.fixed_wire_removed, {});
        auto removed_vias = std::exchange(res.fixed_via_removed, {});
        auto kept_parts = std::exchange(res.fixed_wire_kept_parts, {});
        const TautCorridorStats taut_stats = taut_corridor_shorten(b_, res, taut_opt, taut_intent);
        res.fixed_wire_removed = std::move(removed_wires);
        res.fixed_via_removed = std::move(removed_vias);
        res.fixed_wire_kept_parts = std::move(kept_parts);
        res.taut_corridor_report_json = taut_corridor_report_json(taut_stats);
        if (taut_stats.wires_shortened > 0) {
            note(res, "taut-corridor shortened " + std::to_string(taut_stats.wires_shortened) +
                          " wires on " + std::to_string(taut_stats.nets_shortened) + " nets");
        }
    }
    if (opt_.route_tidy && !out_of_time() && !live_stop_requested()) {
        phase("route tidy");
        progress("route tidy");
        RouterOptions tidy_opt = raw_opt_;
        tidy_opt.escalation.mode = verify_opt.escalation.mode;
        RouteTidyOptions tidy_cfg;
        if (has_deadline_ || opt_.cancel || opt_.live_view || opt_.live_stop_source) {
            tidy_cfg.should_stop = [this]() { return out_of_time() || live_stop_requested(); };
        }
        // The masks refer to the input board. plan_existing already applied them to b_.
        auto removed_wires = std::exchange(res.fixed_wire_removed, {});
        auto removed_vias = std::exchange(res.fixed_via_removed, {});
        auto kept_parts = std::exchange(res.fixed_wire_kept_parts, {});
        const RouteTidyReport tidy_rep = run_route_tidy(b_, res, tidy_opt, tidy_cfg);
        res.fixed_wire_removed = std::move(removed_wires);
        res.fixed_via_removed = std::move(removed_vias);
        res.fixed_wire_kept_parts = std::move(kept_parts);
        res.route_tidy_report_json = route_tidy_report_json(tidy_rep);
        if (tidy_rep.total_edits_committed > 0) {
            note(res, "route-tidy committed " + std::to_string(tidy_rep.total_edits_committed) +
                          " edits (jogs " + std::to_string(tidy_rep.before.jogs) + "->" +
                          std::to_string(tidy_rep.after.jogs) + ", vias " +
                          std::to_string(tidy_rep.before.vias) + "->" +
                          std::to_string(tidy_rep.after.vias) + ", non-straight pad entries " +
                          std::to_string(tidy_rep.before.pad_entry.non_straight_entries) + "->" +
                          std::to_string(tidy_rep.after.pad_entry.non_straight_entries) + ")");
        }
    }
    if (!raw_opt_.widen_kept.empty() && !out_of_time() && !live_stop_requested()) {
        phase("widen kept");
        widen_kept_pass(res);
    }
    if (opt_.topological_cdt && opt_.verify && !out_of_time() && !live_stop_requested() &&
        !policy_.kelvin_active && !plane_plan_.enabled && !opt_.bus_corridors && !opt_.escape_lanes &&
        !opt_.qfn_underpad_escape && !opt_.reroute_box && opt_.sense_taps.empty()) {
        std::vector<int> eligible;
        for (std::size_t i = 0; i < plans_.size(); ++i)
            if (plans_[i].routable && (i >= net_guide_.size() || !net_guide_[i]))
                eligible.push_back(static_cast<int>(i));
        RouterOptions input = raw_opt_;
        input.escalation.mode = verify_opt.escalation.mode;
        const auto stats = route_topological_cdt(b_, res, input, eligible);
        note(res, "topological-cdt accepted " + std::to_string(stats.accepted) + " nets, " +
                      std::to_string(stats.arcs) + " arcs, " + std::to_string(stats.full_cuts) + " full cuts");
    }
    if ((opt_.arc_fillets || opt_.tangent_paths) && !out_of_time() && !live_stop_requested()) {
        phase("arc fillets");
        progress("arc fillets");
        RouterOptions fillet_opt = raw_opt_;
        fillet_opt.escalation.mode = verify_opt.escalation.mode;
        ProtectedIntent fillet_intent;
        if (!net_guide_.empty()) {
            for (std::size_t ni = 0; ni < b_.nets.size() && ni < net_guide_.size(); ++ni) {
                if (net_guide_[ni] != nullptr) fillet_intent.locked_nets.insert(static_cast<int>(ni));
            }
        }
        // The masks refer to the input board. plan_existing already applied them to b_.
        auto removed_wires = std::exchange(res.fixed_wire_removed, {});
        auto removed_vias = std::exchange(res.fixed_via_removed, {});
        auto kept_parts = std::exchange(res.fixed_wire_kept_parts, {});
        const ArcFilletStats fillet_stats = apply_arc_fillets(b_, res, fillet_opt, fillet_intent);
        res.fixed_wire_removed = std::move(removed_wires);
        res.fixed_via_removed = std::move(removed_vias);
        res.fixed_wire_kept_parts = std::move(kept_parts);
        res.arc_fillets_report_json = arc_fillets_report_json(fillet_stats);
        if (fillet_stats.tangent_paths > 0) {
            note(res, "tangent-paths accepted " + std::to_string(fillet_stats.tangent_paths) +
                          (fillet_stats.tangent_paths == 1 ? " path" : " paths") +
                          " (total arcs " + std::to_string(fillet_stats.arcs_created) +
                          ", corner fillets " + std::to_string(fillet_stats.corners_filleted) + ")");
        } else if (fillet_stats.arcs_created > 0) {
            note(res, "arc-fillets replaced " + std::to_string(fillet_stats.corners_filleted) +
                          " corners with " + std::to_string(fillet_stats.arcs_created) +
                          " arcs on " + std::to_string(fillet_stats.nets_filleted) + " nets");
        }
    }
    if (opt_.verify && !opt_.reroute_nets.empty() && !opt_.reroute_box && !policy_.kelvin_active &&
        !plane_plan_.enabled && !opt_.bus_corridors && !opt_.escape_lanes && !opt_.qfn_underpad_escape) {
        for (const auto& plane : b_.planes) {
            if (out_of_time() || live_stop_requested()) break;
            if (plane.net < 0 || plane.layer < 0 || plane.outline.size() < 3) continue;
            const auto ni = static_cast<std::size_t>(plane.net);
            if (ni >= res.nets.size() || (ni < net_guide_.size() && net_guide_[ni])) continue;
            reconnect_pour(b_, existing_, plane, res, verify_opt);
        }
    }
    res.audit = detail::audit_copper(b_, res, raw_opt_);
    if (policy_.kelvin_active) res.kelvin_violations = detail::audit_kelvin_routes(b_, res, policy_, nullptr);
    if (!opt_.sense_taps.empty()) {
        const SenseTapBoardAuditReport st_rep = detail::audit_sense_taps_written(b_, res, opt_.sense_taps);
        res.sense_tap_violations = st_rep.total_tap_violations();
        res.quiet_zone_violations = st_rep.total_quiet_violations();
    }
    if (plane_plan_.enabled) finalize_power_plane_report(res);
    if (opt_.allow_partial_vias) tally_partial_vias(res);
    if (opt_.escape_lanes) finalize_escape_lanes_report(res);
    for (const auto& note : obstacle_zone_notes_) res.notes.push_back(note);
    reconcile_copper_connectivity(res);
    res.nets_complete = 0;
    res.connections_routed = 0;
    res.connections_existing = 0;
    for (const auto& n : res.nets) {
        res.connections_routed += n.connections_routed;
        res.connections_existing += n.connections_existing;
        if (n.connections > 0 && n.complete()) res.nets_complete++;
    }
    // All the A* work, the coarse corridor searches included (the repair budget,
    // total_expansions(), counts the fine searches only).
    finish_profile(res);
    const WorkSnap total = work_now();
    res.expansions = total.expansions;
    res.searches = total.searches;
    if (live_stop_requested()) stopped_early_.store(true, std::memory_order_relaxed);
    res.stopped_early = stopped_early_.load();
    res.seconds = std::chrono::duration<double>(profile_now() - t0).count();
    if ((monitor.emit_all_checkpoints || monitor.emit_settled_checkpoints) && !res.power_planes.auto_outer_rollback)
        opt_.on_checkpoint(res, "verify", res.iterations);
    if (monitor.watchdog) monitor.watchdog->stop();
    live_publish(res, "verify", res.iterations, 0, &res);
    progress("done");
    if (live_stop_requested()) {
        stopped_early_.store(true, std::memory_order_relaxed);
        res.stopped_early = true;
    }
    return res;
}

void GridRouter::notify_watchdog_commit(int net) const {
    if (!g_active_monitor || g_active_monitor->owner != this || !g_active_monitor->prepared ||
        !g_active_monitor->watchdog)
        return;
    if (net < 0 || static_cast<std::size_t>(net) >= b_.nets.size()) return;
    const std::size_t idx = static_cast<std::size_t>(net);
    if (idx < states_.size() && idx < g_active_monitor->net_routed.size()) {
        const int cur = states_[idx].routed;
        g_active_monitor->committed_routed += (cur - g_active_monitor->net_routed[idx]);
        g_active_monitor->net_routed[idx] = cur;
    }
    g_active_monitor->watchdog->record_commit(b_.nets[idx].name, g_active_monitor->committed_routed,
                                              g_active_monitor->total_conns);
}

void GridRouter::maybe_checkpoint(const std::string& stage, int pass) {
    if (!g_active_monitor || g_active_monitor->owner != this || !g_active_monitor->prepared ||
        !g_active_monitor->emit_snapshot)
        return;
    const auto t_before = profile_now();
    g_active_monitor->emit_snapshot(stage, pass);
    if (phase_is_open_) {
        const auto elapsed = profile_now() - t_before;
        if (elapsed.count() > 0) phase_t0_ += elapsed;
    }
}

void GridRouter::live_log(const std::string& s) const {
    if (opt_.live_view && !spec_master_) opt_.live_view->append_log(s);
}

bool GridRouter::live_stop_requested() const {
    if (spec_master_) return false;
    const LiveViewServer* src = opt_.live_stop_source ? opt_.live_stop_source : opt_.live_view;
    return src && src->stop_requested();
}

void GridRouter::live_publish(RouteResult& result, const std::string& phase_name, int pass, int conflicts_n,
                              const RouteResult* exported) const {
    if ((!opt_.live_view && !opt_.stage_hashes) || spec_master_) return;
    const auto* clock = opt_.live_view ? opt_.profile_clock.target<LiveClock>() : nullptr;
    if (clock) clock->pause();
    LiveSnapshot snap;
    if (opt_.live_view && preexisting_plane_count_ < b_.planes.size())
        snap.generated_planes.assign(b_.planes.begin() + preexisting_plane_count_, b_.planes.end());
    snap.phase = phase_name;
    snap.pass = pass;
    snap.nets_in_conflict = conflicts_n;
    const WorkSnap w = work_now();
    snap.expansions = w.expansions;
    snap.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t_start_).count();

    // Draw retained existing copper (matching write_ses(): skip 0/1-point fixed wires and temporary escape stubs).
    const std::size_t fixed_w_end = std::min(base_wires_, b_.fixed_wires.size());
    for (std::size_t fi = 0; fi < fixed_w_end; ++fi) {
        const FixedWire& fw = b_.fixed_wires[fi];
        if (fw.net < 0 || static_cast<std::size_t>(fw.net) >= b_.nets.size()) continue;
        append_fixed_wire_segments(fw, snap);
    }
    const std::size_t fixed_v_end = std::min(base_vias_, b_.fixed_vias.size());
    for (std::size_t fi = 0; fi < fixed_v_end; ++fi) {
        const FixedVia& fv = b_.fixed_vias[fi];
        if (fv.net < 0 || static_cast<std::size_t>(fv.net) >= b_.nets.size()) continue;
        append_fixed_via_item(b_, fv, snap);
    }

    auto emit_airlines_for_net = [&](std::size_t ni, bool has_new_copper) {
        const NetPlan& p = plans_[ni];
        const Net& bn = b_.nets[ni];
        if (!p.routable) return;

        struct NetPlane {
            int layer;
            Shape shape;
        };
        std::vector<NetPlane> net_planes;
        std::vector<Shape> plane_shapes;
        for (const auto& pl : b_.planes) {
            if (pl.net != static_cast<int>(ni) || pl.outline.size() < 3) continue;
            Shape sh = make_plane_shape(pl.outline, pl.windows);
            plane_shapes.push_back(sh);
            net_planes.push_back({pl.layer, std::move(sh)});
        }

        if (p.fanout) {
            const NetState& st = states_[ni];
            for (std::size_t k = 0; k < bn.pads.size(); ++k) {
                if (p.off(k) || k >= p.fanout_pad.size() || !p.fanout_pad[k]) continue;
                if (k < p.fanout_existing.size() && p.fanout_existing[k]) continue;
                if (k < p.fanout_pad_via.size() && p.fanout_pad_via[k]) continue;
                bool fanned = false;
                if (has_new_copper && k < p.terms.size()) {
                    for (const auto& c : st.conns) {
                        if (!c.nodes.empty() &&
                            std::find(p.terms[k].begin(), p.terms[k].end(), c.nodes.front()) != p.terms[k].end()) {
                            fanned = true;
                            break;
                        }
                    }
                }
                if (fanned) continue;
                const Vec2 a = b_.pads[static_cast<std::size_t>(bn.pads[k])].pos;
                Vec2 target = a;
                nearest_point_on_planes(plane_shapes, a, target);
                snap.airlines.push_back({static_cast<int>(ni), a.x, a.y, target.x, target.y});
            }
            return;
        }

        std::vector<std::size_t> on_pads;
        on_pads.reserve(bn.pads.size());
        for (std::size_t k = 0; k < bn.pads.size(); ++k)
            if (!p.off(k)) on_pads.push_back(k);
        if (on_pads.size() < 2) return;

        const std::size_t num_pads = on_pads.size();
        const std::size_t num_planes = net_planes.size();
        std::vector<int> parent(num_pads + num_planes);
        for (std::size_t i = 0; i < parent.size(); ++i) parent[i] = static_cast<int>(i);
        auto uf_find = [&](int x) {
            while (parent[static_cast<std::size_t>(x)] != x) {
                parent[static_cast<std::size_t>(x)] = parent[static_cast<std::size_t>(parent[static_cast<std::size_t>(x)])];
                x = parent[static_cast<std::size_t>(x)];
            }
            return x;
        };
        auto uf_unite = [&](int a, int b) {
            a = uf_find(a);
            b = uf_find(b);
            if (a != b) parent[static_cast<std::size_t>(b)] = a;
        };

        // Incremental existing copper groups join their pads (and pours they reach).
        if (p.group.size() == bn.pads.size()) {
            grid_router::RouteMap<int, int> grp_first;
            for (std::size_t i = 0; i < num_pads; ++i) {
                const int g = p.group[on_pads[i]];
                if (g < 0) continue;
                auto [it, ins] = grp_first.emplace(g, static_cast<int>(i));
                if (!ins) uf_unite(it->second, static_cast<int>(i));
                if (num_planes == 1 && static_cast<std::size_t>(g) < existing_.group_pour.size() &&
                    existing_.group_pour[static_cast<std::size_t>(g)]) {
                    uf_unite(static_cast<int>(i), static_cast<int>(num_pads));
                }
            }
        }

        // Direct pad copper contact with conductive planes of this net.
        if (num_planes > 0) {
            for (std::size_t i = 0; i < num_pads; ++i) {
                const Pad& pad = b_.pads[static_cast<std::size_t>(bn.pads[on_pads[i]])];
                for (std::size_t pi = 0; pi < num_planes; ++pi) {
                    const LayerSpan pspan = live_layer_span(net_planes[pi].layer);
                    for (const auto& cs : pad.copper) {
                        if (!spans_overlap(live_layer_span(cs.layer), pspan)) continue;
                        if (shapes_connect(cs.shape, net_planes[pi].shape)) {
                            uf_unite(static_cast<int>(i), static_cast<int>(num_pads + pi));
                            break;
                        }
                    }
                }
            }
        }

        if (has_new_copper && !states_[ni].conns.empty()) {
            grid_router::RouteMap<int, int> node_owner;
            for (std::size_t i = 0; i < num_pads; ++i) {
                const std::size_t k = on_pads[i];
                if (k < p.terms.size()) {
                    for (int nd : p.terms[k]) {
                        auto [it, ins] = node_owner.emplace(nd, static_cast<int>(i));
                        if (!ins) uf_unite(it->second, static_cast<int>(i));
                    }
                }
            }
            for (const auto& c : states_[ni].conns) {
                int comp = -1;
                for (int nd : c.nodes) {
                    auto it = node_owner.find(nd);
                    if (it != node_owner.end()) {
                        if (comp < 0) comp = it->second;
                        else uf_unite(comp, it->second);
                    }
                }
                if (comp >= 0) {
                    for (int nd : c.nodes) node_owner.emplace(nd, comp);
                    if (num_planes > 0) {
                        for (int nd : c.nodes) {
                            const int nl_nd = node_l(nd);
                            const Vec2 pt = center(node_x(nd), node_y(nd));
                            for (std::size_t pi = 0; pi < num_planes; ++pi) {
                                if (net_planes[pi].layer >= 0 && net_planes[pi].layer != nl_nd) continue;
                                if (shapes_connect(Shape::circle(pt, p.w * 0.5), net_planes[pi].shape)) {
                                    uf_unite(comp, static_cast<int>(num_pads + pi));
                                }
                            }
                        }
                    }
                }
            }
        }

        island_airlines(b_, ni, on_pads, [&](std::size_t i) { return uf_find(static_cast<int>(i)); }, snap);
    };

    if (exported) {
        snap.connections_total = exported->connections;
        snap.connections_routed = exported->connections_routed;
        for (std::size_t ni = 0; ni < b_.nets.size(); ++ni) {
            const NetRoute& nr = exported->nets[ni];
            for (const auto& wire : nr.wires) {
                for (std::size_t k = 0; k + 1 < wire.pts.size(); ++k) {
                    snap.segments.push_back({static_cast<int>(ni), wire.layer, wire.width,
                                             wire.pts[k].x, wire.pts[k].y, wire.pts[k + 1].x, wire.pts[k + 1].y});
                }
            }
            for (const auto& v : nr.vias) {
                const double dia = (v.padstack >= 0 && static_cast<std::size_t>(v.padstack) < b_.vias.size())
                                       ? b_.vias[static_cast<std::size_t>(v.padstack)].diameter
                                       : 600.0;
                const LayerSpan vspan = resolved_padstack_via_span(b_, v.padstack);
                snap.vias_list.push_back({static_cast<int>(ni), v.pos.x, v.pos.y, dia, vspan.from, vspan.to});
            }
            if (nr.connections > nr.connections_routed) {
                const bool kept_copper = !nr.wires.empty() || !nr.vias.empty();
                emit_airlines_for_net(ni, kept_copper);
            }
        }
        snap.vias = static_cast<int>(snap.vias_list.size());
    } else {
        for (std::size_t ni = 0; ni < b_.nets.size(); ++ni) {
            const NetPlan& p = plans_[ni];
            if (!p.routable) continue;
            const int net_conns = p.fanout ? p.fanout_count : std::max(0, p.on_board - 1);
            const NetState& st = states_[ni];
            snap.connections_total += net_conns;
            snap.connections_routed += st.routed;
            const double via_dia = p.via_dia > 0.0 ? p.via_dia : 600.0;
            const LayerSpan net_via_span = resolved_padstack_via_span(b_, p.via);
            for (const auto& c : st.conns) {
                const std::size_t sz = c.nodes.size();
                if (sz < 2) continue;
                std::size_t seg_start = 0;
                int prev_dx = 0, prev_dy = 0;
                bool prev_narrow = false;
                bool has_dir = false;
                auto flush_seg = [&](std::size_t end_idx) {
                    if (!has_dir || end_idx <= seg_start) return;
                    const int n0 = c.nodes[seg_start], n1 = c.nodes[end_idx];
                    const Vec2 p0 = center(node_x(n0), node_y(n0));
                    const Vec2 p1 = center(node_x(n1), node_y(n1));
                    const double width = prev_narrow ? w_def_ : p.w;
                    snap.segments.push_back({static_cast<int>(ni), node_l(n0), width, p0.x, p0.y, p1.x, p1.y});
                };
                for (std::size_t k = 1; k < sz; ++k) {
                    const int a = c.nodes[k - 1], b = c.nodes[k];
                    const int la = node_l(a), lb = node_l(b);
                    if (la != lb) {
                        flush_seg(k - 1);
                        const Vec2 vp = center(node_x(b), node_y(b));
                        snap.vias_list.push_back(
                            {static_cast<int>(ni), vp.x, vp.y, via_dia, net_via_span.from, net_via_span.to});
                        seg_start = k;
                        has_dir = false;
                        continue;
                    }
                    const int dx = node_x(b) - node_x(a);
                    const int dy = node_y(b) - node_y(a);
                    // Match emit_wires(): a segment is narrow when either endpoint is in a neck-down zone.
                    const bool step_narrow = (c.narrow[k - 1] != 0) || (c.narrow[k] != 0);
                    if (has_dir && (dx != prev_dx || dy != prev_dy || step_narrow != prev_narrow)) {
                        flush_seg(k - 1);
                        seg_start = k - 1;
                    }
                    prev_dx = dx;
                    prev_dy = dy;
                    prev_narrow = step_narrow;
                    has_dir = true;
                }
                flush_seg(sz - 1);
            }
            if (st.routed < net_conns) emit_airlines_for_net(ni, true);
        }
        snap.vias = static_cast<int>(snap.vias_list.size());
    }
    order_airlines(snap);
    if (opt_.stage_hashes) {
        StageDigest copper;
        // The viewer omits temporary escape stubs. Include their plan at the first boundary.
        if (phase_name == "setup") {
            copper.add(escapes_.size());
            for (const auto& e : escapes_) {
                copper.add(e.net);
                copper.add(e.k);
                copper.add(e.layer);
                copper.add(e.lane_layer);
                copper.coordinate(e.width);
                copper.coordinate(e.dia);
                copper.coordinate(e.drill);
                for (const auto* path : {&e.pts, &e.lane_pts}) {
                    copper.add(path->size());
                    for (const auto& pt : *path) {
                        copper.coordinate(pt.x);
                        copper.coordinate(pt.y);
                    }
                }
            }
        }
        result.stage_hashes.push_back(snapshot_hash(snap, copper));
    }
    if (opt_.live_view) opt_.live_view->publish(snap);
    if (clock) clock->resume();
}

void GridRouter::close_phase_profile() {
    auto& m = phase_open_.memory;
    m.peak_working_set_bytes = detail::process_peak_working_set_bytes();
    // Read capacities after the workers stop. Do not visit individual grid cells.
    const auto bytes = [](const auto&... arrays) { return ((arrays.capacity() * sizeof(arrays[0])) + ...); };
    m.grid_bytes = bytes(static_cell_, cfree_, edge_slot_, edge_val_, class_slot_, near_gap_, no_via_,
                         count_, count_m_, site_occ_, site_m_nz_, blk_nz_, blk_nz_m_, blk_nz_h_,
                         stamp_mark_, stamp_touched_, hist_, boxed_via_cells_, fine_pitch_via_cells_);
    for (const auto& c : exact_classes_) m.grid_bytes += bytes(c.val);
    for (const auto& c : disk_classes_) m.grid_bytes += bytes(c.val);
    m.heuristic_bytes = bytes(h_stat_kind_, h_stat_via_);
    for (auto& cx : ctx_) {
        auto& e = phase_open_.search_efficiency;
        e.crowded_source_reversals += cx.crowded_source_reversals;
        e.reachability_checks += cx.reachability_checks;
        e.reachability_aborts += cx.reachability_aborts;
        e.search_mem_caps += cx.search_mem_caps;
        e.search_mem_windows += cx.search_mem_windows;
        e.search_mem_refusals += cx.search_mem_refusals;
        e.failed_strict_expansions += cx.failed_strict_expansions;
        e.search_peak_bytes = std::max(e.search_peak_bytes, cx.search_peak_bytes);
        static_cast<SearchEfficiency&>(cx) = {};
        m.heuristic_bytes += cx.heur.table_bytes() + cx.cheur.table_bytes() + cx.fheur.table_bytes() + bytes(cx.hterm_sq);
        m.scratch_bytes += cx.nodes.storage_bytes() + cx.sites.storage_bytes() + cx.via_meta.storage_bytes() +
                            cx.forbid.storage_bytes() + cx.occ_memo[0].storage_bytes() + cx.occ_memo[1].storage_bytes() +
                            bytes(cx.cgcost, cx.cparent, cx.cseen, cx.cgoal, cx.corr, cx.layer_pref,
                                  cx.tflood_seen, cx.tflood_q, cx.marked_terms, cx.marked_goals, cx.marked_necks,
                                  cx.marked_targets, cx.marked_own_sites, cx.marked_own_nodes, cx.marked_own_stamp_sites,
                                  cx.rc_dist, cx.rc_near, cx.rekey_buf, cx.last_path_vias, cx.own_partial_vias,
                                  cx.own_backdrills, cx.bad_partial_sites, cx.quiet_via_obstacles);
        if (cx.repair_ov) {
            const auto& ov = *cx.repair_ov;
            m.overlay_bytes += bytes(ov.slot, ov.nets, ov.undo, ov.touched_nodes, ov.touched_sites,
                                     ov.blk_dirty, ov.touched_blks, ov.stamp_tab);
        }
        // The same connection can move to another worker in a later wave.
        if (&cx != &ctx_.front() && !cx.attempts.counts.empty()) {
            ctx_.front().attempts.merge(cx.attempts);
            cx.attempts.counts.clear();
        }
    }
    if (!ctx_.empty()) ctx_.front().attempts.finish(phase_open_);
}

void GridRouter::phase(const std::string& next) {
    const auto close_now = profile_now();
    const WorkSnap w = work_now();
    std::string closed_name;
    int closed_conflicts = -1;
    if (phase_is_open_) {
        closed_name = phase_open_.name;
        closed_conflicts = phase_open_.conflict_nets;
#ifdef KR_NATIVE_GPU_PROFILE
        gpu_prices_.report_phase(phase_open_.name);
#endif
        if (phase_open_.budget_limit >= 0) phase_open_.budget_used_after = extra_used_;
        phase_open_.seconds = std::chrono::duration<double>(close_now - phase_t0_).count();
        phase_open_.expansions = w.expansions - phase_w0_.expansions;
        phase_open_.searches = w.searches - phase_w0_.searches;
        phase_open_.coarse_expansions = w.coarse - phase_w0_.coarse;
        phase_open_.repeats = w.rep;
        phase_open_.repeats -= phase_w0_.rep;
        spec_close_phase();
        if (pool_) {
            phase_open_.pool_tasks = pool_->tasks_run() - phase_pool_tasks0_;
            phase_open_.pool_stolen = pool_->tasks_stolen() - phase_pool_stolen0_;
            std::size_t used = 0;
            for (std::size_t t = 0; t < pool_->workers(); ++t)
                if (pool_->busy_seconds(t) > phase_pool_busy0_[t]) used = t + 1;
            for (std::size_t t = 0; t < used; ++t)
                phase_open_.worker_busy_seconds.push_back(pool_->busy_seconds(t) - phase_pool_busy0_[t]);
        }
        close_phase_profile();
        phases_.push_back(std::move(phase_open_));
        if (g_active_monitor && g_active_monitor->owner == this && g_active_monitor->prepared) {
            if (g_active_monitor->watchdog && g_active_monitor->net_routed.size() == states_.size()) {
                int sum = 0;
                for (std::size_t ni = 0; ni < states_.size(); ++ni) {
                    g_active_monitor->net_routed[ni] = states_[ni].routed;
                    sum += states_[ni].routed;
                }
                g_active_monitor->committed_routed = sum;
            }
            const bool want_all = g_active_monitor->emit_all_checkpoints && is_checkpoint_phase(closed_name);
            const bool want_settled =
                g_active_monitor->emit_settled_checkpoints &&
                (is_settled_checkpoint_phase(closed_name) ||
                 (parse_negotiate_pass(closed_name) > 0 && closed_conflicts == 0));
            if (want_all || want_settled)
                g_active_monitor->emit_snapshot(closed_name, parse_negotiate_pass(closed_name));
        }
    }
    if (pool_) {
        phase_pool_tasks0_ = pool_->tasks_run();
        phase_pool_stolen0_ = pool_->tasks_stolen();
        for (std::size_t t = 0; t < pool_->workers(); ++t) phase_pool_busy0_[t] = pool_->busy_seconds(t);
    }
    phase_open_ = PhaseProfile{};
    phase_is_open_ = !next.empty();
    phase_open_.name = next;
    {
        std::lock_guard<std::mutex> lk(time_limit_phase_mu_);
        current_phase_name_ = next;
    }
    const bool count_attempts = next == "endgame" || next == "second chance" || next == "repair" ||
                                next == "cleanup second chance" || next == "post-via recovery" ||
                                next == "conflict repair" || next == "core grow" || next == "local blocker repair";
    if (count_attempts) phase_open_.connection_attempts.emplace();
    for (auto& cx : ctx_) cx.count_attempts = count_attempts;
    if (g_active_monitor && g_active_monitor->owner == this && g_active_monitor->watchdog && !next.empty())
        g_active_monitor->watchdog->enter_stage(next, parse_negotiate_pass(next));
    if (!spec_master_ && opt_.profile_budget && (next == "second chance" || next == "repair" ||
                                                 next == "cleanup second chance")) {
        phase_open_.budget_limit = extra_budget_;
        phase_open_.budget_used_before = extra_used_;
    }
    phase_w0_ = w;
    // Start the next phase timer after checkpoint work finishes so checkpoint I/O and
    // verification are not charged to the next routing phase's duration.
    phase_t0_ = profile_now();
    phase_index_ = static_cast<int>(phases_.size());
}

void GridRouter::finish_profile(RouteResult& res) {
#ifdef KR_NATIVE_GPU
    std::cerr << "native GPU prices " << gpu_prices_.submitted << " batches, "
              << gpu_prices_.consumed << " consumed\n";
    res.gpu = gpu_prices_.report();
#endif
    phase("");
    res.phases = phases_;
    res.workers = threads_;
    {
        std::lock_guard<std::mutex> lk(time_limit_phase_mu_);
        res.time_limit_phase = time_limit_phase_;
    }
    {
        PageStats ps = pages_.stats();
        res.large_pages.setup_error = std::move(ps.setup_error);
        res.large_pages.first_refusal = std::move(ps.first_refusal);
        res.large_pages.events = std::move(ps.events);
        res.large_pages.requested = ps.requested;
        res.large_pages.page_bytes = static_cast<long long>(ps.page_bytes);
        res.large_pages.status = ps.status;
        res.large_pages.bytes = static_cast<long long>(ps.bytes);
        res.large_pages.large_bytes = static_cast<long long>(ps.large_bytes);
        for (const auto& a : ps.arrays)
            res.large_pages.arrays.push_back({a.name, static_cast<long long>(a.blocks), static_cast<long long>(a.bytes),
                                              static_cast<long long>(a.large_blocks), static_cast<long long>(a.large_bytes),
                                              static_cast<long long>(a.refused)});
    }
    {
        ScratchTilesReport st;
        st.scratch_mode = use_paged_scratch_ ? "paged" : "flat";
        if (!ctx_.empty()) {
            st.tiles_3d_total = static_cast<long long>(ctx_[0].nodes.total_tiles());
            st.tiles_2d_total = static_cast<long long>(ctx_[0].sites.total_tiles());
        }
        for (const auto& c : ctx_) {
            if (!c.ready) continue;
            ++st.contexts_ready;
            const long long np = static_cast<long long>(c.nodes.peak_tiles());
            st.node_tiles_peak_sum += np;
            if (np > st.node_tiles_peak_max) st.node_tiles_peak_max = np;
            st.site_tiles_peak_sum += static_cast<long long>(c.sites.peak_tiles());
            st.slab_bytes_total += static_cast<long long>(c.nodes.slab_bytes() + c.sites.slab_bytes());
            st.dir_bytes_total += static_cast<long long>(c.nodes.dir_bytes() + c.sites.dir_bytes());
            st.recycles += static_cast<long long>(c.nodes.recycle_count() + c.sites.recycle_count());
            st.slab_frees += static_cast<long long>(c.nodes.slab_frees() + c.sites.slab_frees());
            st.warm_reuses += static_cast<long long>(c.nodes.warm_reuses() + c.sites.warm_reuses());
            for (const auto& memo : c.occ_memo) {
                st.occ_tiles_peak_sum += static_cast<long long>(memo.peak_tiles());
                st.slab_bytes_total += static_cast<long long>(memo.slab_bytes());
                st.dir_bytes_total += static_cast<long long>(memo.dir_bytes());
                st.recycles += static_cast<long long>(memo.recycle_count());
                st.slab_frees += static_cast<long long>(memo.slab_frees());
                st.warm_reuses += static_cast<long long>(memo.warm_reuses());
            }
            st.slab_bytes_total += static_cast<long long>(c.forbid.slab_bytes());
            st.dir_bytes_total += static_cast<long long>(c.forbid.dir_bytes());
            st.recycles += static_cast<long long>(c.forbid.recycle_count());
            st.slab_frees += static_cast<long long>(c.forbid.slab_frees());
            st.warm_reuses += static_cast<long long>(c.forbid.warm_reuses());
            if (!c.via_meta.empty()) {
                st.slab_bytes_total += static_cast<long long>(c.via_meta.slab_bytes());
                st.dir_bytes_total += static_cast<long long>(c.via_meta.dir_bytes());
                st.recycles += static_cast<long long>(c.via_meta.recycle_count());
                st.slab_frees += static_cast<long long>(c.via_meta.slab_frees());
                st.warm_reuses += static_cast<long long>(c.via_meta.warm_reuses());
            }
        }
        res.scratch_tiles = st;
    }
    res.work.stamps = stamps_;
    res.work.stamp_seconds = stamp_seconds_;
    res.work.conflict_checks = conflict_calls_;
    res.work.conflict_seconds = conflict_seconds_;
    res.work.self_check = self_;
    for (const auto& c : ctx_) {
        res.work.self_check.class_compared += c.self_class_compared;
        res.work.self_check.class_tests += c.self_class_bad;
    }
    spec_report(res);
    if (res.work.crew_profile) res.work.crew_profile->process_peak_private_bytes = detail::process_peak_private_bytes();
    std::vector<SearchRec> top;
    for (const auto& c : ctx_) {
        res.work.exact_edge_checks += c.exact_checks;
        res.work.edge_cache_lookups += c.edge_lookups;
        res.work.edge_cache_misses += c.edge_misses;
        res.work.class_edge_misses += c.class_edge_misses;
        res.work.class_disk_lookups += c.disk_lookups;
        res.work.class_disk_misses += c.disk_misses;
        res.work.class_occupancy_lookups += c.occ_lookups;
        res.work.class_occupancy_misses += c.occ_misses;
        res.work.class_zone_skips += c.zone_skips;
        res.work.class_free_skips += c.free_skips;
        res.work.via_checks += c.via_checks;
        res.work.contract_nodes += c.search_nodes;
        res.work.potential += c;
        res.work.legality += c.legality;
        res.work.target_failures += c.target_failures;
        top.insert(top.end(), c.top.begin(), c.top.end());
    }
    res.work.search_table_capacity = static_cast<long long>(seen_exact_.capacity());
    res.work.search_table_inserts = seen_exact_.inserts();
    res.work.search_table_drops = seen_exact_.drops();
    res.work.search_table_content_drops = seen_content_.drops();
    res.work.global_nodes = global_nodes_;
    res.work.global_expansions = global_expansions_;
    res.work.global_seconds = global_seconds_;
    std::sort(top.begin(), top.end(), costlier);
    if (top.size() > static_cast<std::size_t>(std::max(0, opt_.profile_searches)))
        top.resize(static_cast<std::size_t>(std::max(0, opt_.profile_searches)));
    res.top_searches.clear();
    for (const auto& r : top) {
        SearchProfile sp;
        sp.net = b_.nets[r.net].name;
        sp.phase = r.phase < static_cast<int>(phases_.size()) ? phases_[r.phase].name : std::string();
        sp.expansions = r.expansions;
        sp.window_cells = r.window;
        sp.path_cells = r.path;
        sp.found = r.found;
        sp.corridor = r.corridor;
        res.top_searches.push_back(std::move(sp));
    }
}

void GridRouter::export_result(RouteResult& res) {
    res.connections = 0;
    for (std::size_t ni = 0; ni < b_.nets.size(); ++ni) {
        const NetPlan& p = plans_[ni];
        NetRoute& out = res.nets[ni];
        out = NetRoute{};
        out.connections_off_board = p.off_board_conns;
        if (!p.routable) continue;
        const NetState& st = states_[ni];
        out.connections = p.fanout ? p.fanout_count : std::max(0, p.on_board - 1);
        out.connections_routed = st.routed;
        out.connections_existing = p.existing;
        out.fanout = p.fanout;
        if (p.fanout) out.fanout_pads = p.fanout_pad;
        if (st.routed < out.connections) {
            const int net = static_cast<int>(ni);
            const auto joined = joined_pads(net);
            if (!p.fanout) out.connections_routed = std::max(st.routed, routed_count(net, joined));
            if (out.connections_routed < out.connections) out.issues = unrouted_reasons(net, joined);
        }
        res.connections += out.connections;
        export_copper(ni, st, out);
    }
}

void GridRouter::reconcile_copper_connectivity(RouteResult& res) const {
    auto layer_span = [](int layer) {
        return layer < 0 ? LayerSpan{-1, -1} : LayerSpan{layer, layer};
    };
    struct ConnItem {
        LayerSpan span;
        Box bbox;
        Shape shape;
        int pad_slot;
        bool is_plane;
        bool is_arc = false;
        KiCadArc arc;
    };
    for (std::size_t ni = 0; ni < b_.nets.size() && ni < res.nets.size(); ++ni) {
        const NetPlan& p = plans_[ni];
        NetRoute& nr = res.nets[ni];
        if (!p.routable || nr.connections_routed <= 0) continue;
        const Net& bn = b_.nets[ni];
        std::vector<std::size_t> on_pads;
        on_pads.reserve(bn.pads.size());
        for (std::size_t k = 0; k < bn.pads.size(); ++k)
            if (!p.off(k)) on_pads.push_back(k);
        if (!nr.fanout && on_pads.size() < 2) continue;

        std::vector<ConnItem> items;
        auto add_item = [&](LayerSpan sp, Shape sh, int pad_slot, bool is_plane) {
            const Box bb = sh.bbox();
            if (bb.empty()) return false;
            items.push_back({sp, bb, std::move(sh), pad_slot, is_plane, false, {}});
            return true;
        };
        for (std::size_t i = 0; i < on_pads.size(); ++i) {
            const Pad& pad = b_.pads[static_cast<std::size_t>(bn.pads[on_pads[i]])];
            bool added = false;
            for (const auto& cs : pad.copper) {
                if (add_item(layer_span(cs.layer), cs.shape, static_cast<int>(i), false)) added = true;
            }
            if (!added) add_item({-1, -1}, Shape::circle(pad.pos, 1.0), static_cast<int>(i), false);
        }
        for (const auto& w : nr.wires) {
            for (std::size_t k = 0; k + 1 < w.pts.size(); ++k)
                add_item(layer_span(w.layer), Shape::capsule(w.pts[k], w.pts[k + 1], w.width * 0.5), -1, false);
        }
        for (const auto& a : nr.arcs) {
            KiCadArc ka;
            ka.start_um = a.start;
            ka.mid_um = a.mid;
            ka.end_um = a.end;
            ka.width_um = a.width;
            Box bb;
            for (const auto& c : ka.chords(true)) {
                bb.add(Shape::capsule(c.start_um, c.end_um, c.width_um * 0.5).bbox());
            }
            if (!bb.empty()) {
                ConnItem ci{layer_span(a.layer), bb, Shape::capsule(a.start, a.end, a.width * 0.5), -1, false, true, ka};
                items.push_back(std::move(ci));
            }
        }
        for (const auto& v : nr.vias) {
            const bool valid_ps = v.padstack >= 0 && static_cast<std::size_t>(v.padstack) < b_.vias.size();
            const double rad = valid_ps ? b_.vias[static_cast<std::size_t>(v.padstack)].diameter * 0.5 : 300.0;
            add_item(resolved_padstack_via_span(b_, v.padstack), Shape::circle(v.pos, rad), -1, false);
        }
        if (inc_) {
            const std::size_t kept_w = std::min(base_wires_, work_.fixed_wires.size());
            for (std::size_t fi = 0; fi < kept_w; ++fi) {
                const auto& fw = work_.fixed_wires[fi];
                if (fw.net != static_cast<int>(ni)) continue;
                for (std::size_t k = 0; k + 1 < fw.pts.size(); ++k)
                    add_item(layer_span(fw.layer), Shape::capsule(fw.pts[k], fw.pts[k + 1], fw.width * 0.5), -1, false);
            }
            const std::size_t kept_v = std::min(base_vias_, work_.fixed_vias.size());
            for (std::size_t fi = 0; fi < kept_v; ++fi) {
                const auto& fv = work_.fixed_vias[fi];
                if (fv.net != static_cast<int>(ni)) continue;
                const bool valid_ps = fv.padstack >= 0 && static_cast<std::size_t>(fv.padstack) < b_.vias.size();
                const double rad = valid_ps ? b_.vias[static_cast<std::size_t>(fv.padstack)].diameter * 0.5 : 300.0;
                add_item(resolved_fixed_via_span(b_, fv), Shape::circle(fv.pos, rad), -1, false);
            }
        }
        bool has_plane = false;
        for (const auto& pl : b_.planes) {
            if (pl.net != static_cast<int>(ni) || pl.outline.size() < 3) continue;
            Shape sh = Shape::polygon(pl.outline);
            for (const auto& hole : pl.windows)
                if (hole.size() >= 3) sh.holes.push_back(Shape::polygon(hole));
            if (add_item(layer_span(pl.layer), std::move(sh), -1, true)) has_plane = true;
        }
        if (nr.fanout && !has_plane) continue;

        std::vector<int> up(items.size());
        for (std::size_t i = 0; i < up.size(); ++i) up[i] = static_cast<int>(i);
        auto find_root = [&](int x) {
            while (up[static_cast<std::size_t>(x)] != x) {
                up[static_cast<std::size_t>(x)] = up[static_cast<std::size_t>(up[static_cast<std::size_t>(x)])];
                x = up[static_cast<std::size_t>(x)];
            }
            return x;
        };
        auto unite = [&](int a_idx, int b_idx) {
            a_idx = find_root(a_idx);
            b_idx = find_root(b_idx);
            if (a_idx != b_idx) up[static_cast<std::size_t>(b_idx)] = a_idx;
        };
        std::vector<int> first_pad_item(on_pads.size(), -1);
        for (std::size_t i = 0; i < items.size(); ++i) {
            if (items[i].pad_slot < 0) continue;
            const std::size_t slot = static_cast<std::size_t>(items[i].pad_slot);
            if (first_pad_item[slot] < 0) first_pad_item[slot] = static_cast<int>(i);
            else unite(first_pad_item[slot], static_cast<int>(i));
        }

        for (std::size_t i = 0; i < items.size(); ++i) {
            const ConnItem& item_a = items[i];
            for (std::size_t j = i + 1; j < items.size(); ++j) {
                const ConnItem& item_b = items[j];
                if (item_a.bbox.x1 + kZeroGap < item_b.bbox.x0 || item_b.bbox.x1 + kZeroGap < item_a.bbox.x0 ||
                    item_a.bbox.y1 + kZeroGap < item_b.bbox.y0 || item_b.bbox.y1 + kZeroGap < item_a.bbox.y0)
                    continue;
                if (find_root(static_cast<int>(i)) == find_root(static_cast<int>(j))) continue;
                if (!spans_overlap(item_a.span, item_b.span)) continue;
                bool connected = false;
                if (item_a.is_arc && item_b.is_arc) {
                    connected = std::max(0.0, item_a.arc.arc_distance_um(item_b.arc) -
                                                  0.5 * (item_a.arc.width_um + item_b.arc.width_um)) <= 1e-6;
                } else if (item_a.is_arc) {
                    connected = std::max(0.0, item_a.arc.distance_to_shape_um(item_b.shape) -
                                                  item_a.arc.width_um * 0.5) <= 1e-6;
                } else if (item_b.is_arc) {
                    connected = std::max(0.0, item_b.arc.distance_to_shape_um(item_a.shape) -
                                                  item_b.arc.width_um * 0.5) <= 1e-6;
                } else {
                    connected = shapes_connect(item_a.shape, item_b.shape);
                }
                if (connected) unite(static_cast<int>(i), static_cast<int>(j));
            }
        }

        int actual_routed = 0;
        if (nr.fanout) {
            std::unordered_set<int> plane_roots;
            for (std::size_t i = 0; i < items.size(); ++i)
                if (items[i].is_plane) plane_roots.insert(find_root(static_cast<int>(i)));
            for (std::size_t i = 0; i < on_pads.size(); ++i) {
                const std::size_t k = on_pads[i];
                if (k < p.fanout_pad.size() && p.fanout_pad[k] && first_pad_item[i] >= 0 &&
                    plane_roots.count(find_root(first_pad_item[i])))
                    ++actual_routed;
            }
        } else {
            std::unordered_set<int> roots;
            for (std::size_t i = 0; i < on_pads.size(); ++i)
                if (first_pad_item[i] >= 0) roots.insert(find_root(first_pad_item[i]));
            actual_routed = std::max(0, static_cast<int>(on_pads.size()) - static_cast<int>(roots.size()));
        }
        if (actual_routed < nr.connections_routed) {
            nr.connections_routed = actual_routed;
            const std::string msg = "copper edges touch without overlap; connection is open in KiCad";
            if (std::find(nr.issues.begin(), nr.issues.end(), msg) == nr.issues.end()) nr.issues.push_back(msg);
        }
    }
}

// A connection ends on a pad or on the tree of its net. clean_seed() can keep a connection and
// drop the one that it ended on. That leaves a free end, which KiCad reports as an open track end
// (plan item 231). Cut each free end back to the last node that a pad or another connection
// holds. No pad loses its connection.
bool GridRouter::trim_free_ends(int net, const std::vector<Conn>& conns, std::vector<Conn>& out) const {
    const NetPlan& p = plans_[net];
    // The far end of a fan-out stub is in the pour. A pour of the net can also hold a track.
    if (conns.empty() || p.fanout ||
        std::any_of(b_.planes.begin(), b_.planes.end(), [&](const Plane& pl) { return pl.net == net; }))
        return false;
    std::unordered_set<int> pad_nodes;
    for (const auto& t : p.terms) pad_nodes.insert(t.begin(), t.end());
    // A connection of one node makes no copper, so it holds nothing and cannot have a free end.
    if (std::all_of(conns.begin(), conns.end(), [&](const Conn& c) {
            return c.nodes.size() < 2 || (pad_nodes.contains(c.nodes.front()) && pad_nodes.contains(c.nodes.back()));
        }))
        return false;

    auto is_via = [&](const Conn& c, std::size_t k) { return node_l(c.nodes[k]) != node_l(c.nodes[k + 1]); };
    auto via_of = [&](const Conn& c, std::size_t k) -> const ViaPadstack* {
        const int ps = resolve_conn_via_padstack(net, c, k, node_l(c.nodes[k]), node_l(c.nodes[k + 1]));
        return ps >= 0 && static_cast<std::size_t>(ps) < b_.vias.size() ? &b_.vias[static_cast<std::size_t>(ps)] : nullptr;
    };
    // How many connections have copper at each node. A via also has copper between its two nodes
    // and, for a through via, on the layers past them.
    std::unordered_map<int, int> uses;
    auto count_via = [&](const Conn& c, std::size_t k, int delta) {
        const ViaPadstack* via = is_via(c, k) ? via_of(c, k) : nullptr;
        if (!via) return;
        const LayerSpan span = effective_via_span(b_, *via);
        const int n = c.nodes[k];
        for (int l = 0; l < nl_; ++l)
            if (l != node_l(n) && l != node_l(c.nodes[k + 1]) && via_touches_layer(span, l))
                uses[static_cast<int>(idx(l, node_x(n), node_y(n)))] += delta;
    };
    struct Range {
        std::size_t lo = 0, hi = 0;  // the first and last node that stay
    };
    std::vector<Range> keep(conns.size());
    for (std::size_t i = 0; i < conns.size(); ++i) {
        const Conn& c = conns[i];
        if (c.nodes.size() < 2) continue;
        keep[i].hi = c.nodes.size() - 1;
        for (std::size_t k = 0; k < c.nodes.size(); ++k) {
            ++uses[c.nodes[k]];
            if (k + 1 < c.nodes.size()) count_via(c, k, +1);
        }
    }
    // KiCad also reports an end that only touches the edge of a pad, so the end must be in the pad.
    auto in_pad = [&](Vec2 pos, auto&& on_layer) {
        const auto& pads = b_.nets[static_cast<std::size_t>(net)].pads;
        for (std::size_t k = 0; k < pads.size(); ++k) {
            if (p.off(k)) continue;
            for (const auto& cs : b_.pads[static_cast<std::size_t>(pads[k])].copper)
                if (on_layer(cs.layer) && point_in_shape(pos, cs.shape)) return true;
        }
        return false;
    };
    // `next` is the node beside the end, and `step` the first node of the transition between them.
    auto held = [&](const Conn& c, std::size_t end, std::size_t next, std::size_t step) {
        const int n = c.nodes[end], l = node_l(n);
        if (pad_nodes.contains(n) || uses[n] > 1) return true;
        const Vec2 pos = center(node_x(n), node_y(n));
        if (!is_via(c, step)) return in_pad(pos, [&](int pl) { return pl == -1 || pl == l; });
        const ViaPadstack* via = via_of(c, step);
        if (!via) return true;
        // The via must join its track to copper on another layer.
        const int from = node_l(c.nodes[next]);
        const LayerSpan span = effective_via_span(b_, *via);
        for (int vl = 0; vl < nl_; ++vl) {
            const int m = static_cast<int>(idx(vl, node_x(n), node_y(n)));
            if (vl != from && via_touches_layer(span, vl) && (pad_nodes.contains(m) || uses[m] > 1)) return true;
        }
        return in_pad(pos, [&](int pl) { return pl != from && via_touches_layer(span, pl); });
    };
    bool cut = false;
    for (bool again = true; again;) {
        again = false;
        for (std::size_t i = 0; i < conns.size(); ++i) {
            const Conn& c = conns[i];
            Range& r = keep[i];
            while (r.lo < r.hi) {
                const bool front = !held(c, r.lo, r.lo + 1, r.lo);
                if (!front && held(c, r.hi, r.hi - 1, r.hi - 1)) break;
                const std::size_t step = front ? r.lo : r.hi - 1;
                --uses[c.nodes[front ? r.lo : r.hi]];
                count_via(c, step, -1);
                if (front) ++r.lo;
                else --r.hi;
                if (r.lo == r.hi) --uses[c.nodes[r.lo]];
                cut = again = true;
            }
        }
    }
    if (!cut) return false;
    out.clear();
    for (std::size_t i = 0; i < conns.size(); ++i) {
        const Conn& c = conns[i];
        const auto lo = static_cast<std::ptrdiff_t>(keep[i].lo), hi = static_cast<std::ptrdiff_t>(keep[i].hi);
        if (c.nodes.size() >= 2 && lo == hi) continue;
        Conn t;
        t.nodes.assign(c.nodes.begin() + lo, c.nodes.begin() + hi + 1);
        t.narrow.assign(c.narrow.begin() + lo, c.narrow.begin() + hi + 1);
        if (c.via_padstacks.size() == c.nodes.size()) {
            t.via_padstacks.assign(c.via_padstacks.begin() + lo, c.via_padstacks.begin() + hi + 1);
            t.via_padstacks.back() = -1;
        }
        out.push_back(std::move(t));
    }
    return true;
}

// Candidate routes and the final session must use the same neck-downs, via spans and junctions.
void GridRouter::export_copper(std::size_t ni, const NetState& st, NetRoute& out, bool trim) const {
    const NetPlan& p = plans_[ni];
    std::set<int> keep(st.junctions.begin(), st.junctions.end());
    std::vector<Conn> trimmed;
    const bool cut = trim && trim_free_ends(static_cast<int>(ni), st.conns, trimmed);
    for (const auto& c : cut ? trimmed : st.conns) {
        std::vector<int> run;
        std::vector<uint8_t> nar;
        auto flush = [&]() {
            if (run.size() >= 2) {
                const int run_layer = node_l(run.front());
                const double lw = net_layer_width(static_cast<int>(ni), run_layer, false);
                const double nw = policy_.is_neckdown_forbidden(static_cast<int>(ni)) ? lw : w_def_;
                emit_wires(run, nar, lw, nw, keep, out.wires);
            }
            run.clear();
            nar.clear();
        };
        for (std::size_t k = 0; k < c.nodes.size(); ++k) {
            int n = c.nodes[k];
            if (!run.empty() && node_l(run.back()) != node_l(n)) {
                const int l_from = node_l(run.back());
                flush();
                const int via_ps =
                    partial_vias_active_ ? resolve_conn_via_padstack(static_cast<int>(ni), c, k - 1, l_from, node_l(n))
                                         : p.via;
                out.vias.push_back({via_ps, center(node_x(n), node_y(n))});
            }
            run.push_back(n);
            nar.push_back(c.narrow[k]);
        }
        flush();
    }
}

std::vector<std::pair<std::size_t, std::string>> GridRouter::pad_reasons(int net, const std::vector<uint8_t>& joined) const {
    const NetPlan& p = plans_[net];
    const NetState& st = states_[net];
    const std::size_t np = p.terms.size();
    const bool timed_out = deadline_expired();
    std::vector<std::pair<std::size_t, std::string>> out;
    for (std::size_t k = 0; k < np; ++k) {
        if (joined[k] || p.off(k)) continue;  // a pad off the board is not unrouted (plan item 36)
        std::string why;
        if (p.terms[k].empty()) {
            if (k < p.term_blocker.size() && !p.term_blocker[k].empty())
                why = "no legal grid terminal: obstructed by " + p.term_blocker[k];
            else
                why = "no legal grid terminal (try a finer --grid-um)";
        }
        else if (k < st.unreachable.size() && st.unreachable[k])
            why = p.fanout ? "no legal via site in the pour within --plane-fanout-um"
                           : "boxed in: no path even ignoring other nets' routing";
        else if (st.fate == 2)
            why = "net removed in the endgame: every reroute clashed with other nets";
        else if (st.fate == 1)
            why = "connection dropped in the endgame: it conflicted with other nets";
        else if (timed_out)
            why = "time limit reached";
        else
            why = "no room left by other nets' routing";
        out.push_back({k, why});
    }
    return out;
}

// A pad can touch the ring without a terminal at the center of the via.
// Check only connections on the tree. A track on another layer can use the same coordinates.
void GridRouter::add_via_contacts(int net, const Conn& c, std::vector<uint8_t>& joined) const {
    const auto& pads = b_.nets[net].pads;
    for (std::size_t i = 1; i < c.nodes.size(); ++i) {
        const int n = c.nodes[i];
        const int from = node_l(c.nodes[i - 1]), to = node_l(n);
        if (from == to) continue;
        const int ps = resolve_conn_via_padstack(net, c, i - 1, from, to);
        if (ps < 0 || static_cast<std::size_t>(ps) >= b_.vias.size()) continue;
        const auto& via = b_.vias[ps];
        const auto span = effective_via_span(b_, via);
        const auto pos = center(node_x(n), node_y(n));
        for (std::size_t k = 0; k < joined.size(); ++k) {
            if (joined[k] || plans_[net].off(k)) continue;
            for (const auto& cs : b_.pads[pads[k]].copper) {
                if (via_touches_layer(span, cs.layer) &&
                    shapes_connect(Shape::circle(pos, via.diameter * 0.5), cs.shape)) {
                    joined[k] = 1;
                    break;
                }
            }
        }
    }
}

std::vector<uint8_t> GridRouter::joined_pads(int net) const {
    const NetPlan& p = plans_[net];
    const NetState& st = states_[net];
    const std::size_t np = p.terms.size();
    std::vector<uint8_t> joined(np, 0);
    if (p.fanout) {
        for (std::size_t k = 0; k < np; ++k) {
            if (!p.fanout_pad[k] || (k < p.fanout_existing.size() && p.fanout_existing[k]) ||
                (k < p.fanout_pad_via.size() && p.fanout_pad_via[k])) {
                joined[k] = 1;
                continue;
            }
            for (const auto& c : st.conns)
                if (std::find(p.terms[k].begin(), p.terms[k].end(), c.nodes.front()) != p.terms[k].end()) joined[k] = 1;
        }
    } else {
        std::vector<Conn> seed;
        if (!clean_seed(net, seed, joined, /*need_conflict=*/false)) {
            // No tree: the pad routing starts from (the first with terminals) is its root.
            joined.assign(np, 0);
            for (std::size_t k = 0; k < np; ++k)
                if (!p.terms[k].empty()) {
                    joined[k] = 1;
                    break;
                }
        }
        if (std::find(joined.begin(), joined.end(), 0) != joined.end())
            for (const auto& c : seed) add_via_contacts(net, c, joined);
        // Existing copper joins a group's pads whatever the routed paths do (incremental
        // routing): a pad joined to the tree by it is not unrouted.
        if (p.group.size() == np) {
            std::vector<uint8_t> reached(np, 0);
            for (std::size_t k = 0; k < np; ++k)
                if (joined[k] && p.group[k] >= 0) reached[static_cast<std::size_t>(p.rep[k])] = 1;
            for (std::size_t k = 0; k < np; ++k)
                if (p.group[k] >= 0 && reached[static_cast<std::size_t>(p.rep[k])]) joined[k] = 1;
        }
    }
    return joined;
}

std::vector<std::string> GridRouter::unrouted_reasons(int net, const std::vector<uint8_t>& joined) const {
    const Net& bn = b_.nets[net];
    std::vector<std::pair<std::string, std::string>> by_reason;  // reason, pads
    for (const auto& [k, why] : pad_reasons(net, joined)) {
        const Pad& pad = b_.pads[bn.pads[k]];
        std::string name = pad.ref + "-" + pad.pin;
        auto it = std::find_if(by_reason.begin(), by_reason.end(), [&](const auto& e) { return e.first == why; });
        if (it == by_reason.end()) by_reason.push_back({why, name});
        else it->second += " " + name;
    }
    std::vector<std::string> out;
    for (const auto& [why, pads] : by_reason) out.push_back(why + ": " + pads);
    return out;
}

void GridRouter::sync_smoothed_copper(const RouteResult& res,
                                      const std::vector<std::vector<std::vector<Vec2>>>& pre_smooth,
                                      const std::vector<std::size_t>* smoothed_wire_counts) {
    auto same_pts = [](const std::vector<Vec2>& a, const std::vector<Vec2>& b) {
        if (a.size() != b.size()) return false;
        for (std::size_t i = 0; i < a.size(); ++i)
            if (a[i].x != b[i].x || a[i].y != b[i].y) return false;
        return true;
    };
    for (std::size_t ni = 0; ni < b_.nets.size(); ++ni) {
        if (!plans_[ni].routable || ni >= pre_smooth.size()) continue;
        const std::size_t cur_wires = (smoothed_wire_counts && ni < smoothed_wire_counts->size())
                                          ? std::min((*smoothed_wire_counts)[ni], res.nets[ni].wires.size())
                                          : std::min(pre_smooth[ni].size(), res.nets[ni].wires.size());
        bool changed = cur_wires != pre_smooth[ni].size();
        for (std::size_t wi = 0; !changed && wi < cur_wires; ++wi)
            if (!same_pts(res.nets[ni].wires[wi].pts, pre_smooth[ni][wi])) {
                changed = true;
                break;
            }
        if (!changed) continue;
        const std::size_t nwires = cur_wires;
        const int net = static_cast<int>(ni);
        const NetPlan& p = plans_[ni];
        std::vector<Conn> rebuilt;
        rebuilt.reserve(nwires + res.nets[ni].vias.size());
        // Preserve every via transition (with its exact layer pair and narrow flags) and any
        // single-node connection that emitted no wire.
        for (const auto& c : states_[ni].conns) {
            if (c.nodes.size() == 1) rebuilt.push_back(c);
            for (std::size_t k = 0; k + 1 < c.nodes.size(); ++k)
                if (node_l(c.nodes[k]) != node_l(c.nodes[k + 1])) {
                    Conn vc;
                    vc.nodes = {c.nodes[k], c.nodes[k + 1]};
                    vc.narrow = {c.narrow[k], c.narrow[k + 1]};
                    if (c.via_padstacks.size() == c.nodes.size()) vc.via_padstacks = {c.via_padstacks[k], -1};
                    rebuilt.push_back(std::move(vc));
                }
        }
        // Rasterise every exported wire (0 .. nwires, excluding escape stubs appended later)
        // back into unit-step octilinear grid connections with its smoothed geometry.
        for (std::size_t wi = 0; wi < nwires; ++wi) {
            const RoutedWire& w = res.nets[ni].wires[wi];
            if (w.pts.size() < 2) continue;
            const int l = std::clamp(w.layer, 0, nl_ - 1);
            const uint8_t nar = (p.has_neck && w.width < p.w - 1e-6) ? 1 : 0;
            Conn wc;
            int px = std::clamp(to_cx(w.pts[0].x), 0, nx_ - 1);
            int py = std::clamp(to_cy(w.pts[0].y), 0, ny_ - 1);
            wc.nodes.push_back(static_cast<int>(idx(l, px, py)));
            for (std::size_t k = 1; k < w.pts.size(); ++k) {
                const int x = std::clamp(to_cx(w.pts[k].x), 0, nx_ - 1);
                const int y = std::clamp(to_cy(w.pts[k].y), 0, ny_ - 1);
                const int sx = (x > px) - (x < px), sy = (y > py) - (y < py);
                while (px != x || py != y) {
                    if (px != x) px += sx;
                    if (py != y) py += sy;
                    wc.nodes.push_back(static_cast<int>(idx(l, px, py)));
                }
            }
            if (wc.nodes.size() >= 2) {
                wc.narrow.assign(wc.nodes.size(), nar);
                rebuilt.push_back(std::move(wc));
            }
        }
        stamp_net(net, -1);
        states_[ni].conns = std::move(rebuilt);
        stamp_net(net, +1);
    }
}

void GridRouter::explain_net(Ctx& cx, ExplainJob& job) {
    const int net = job.net;
    const NetPlan& p = plans_[net];
    const Net& bn = b_.nets[net];
    auto& out = job.explanations;
    auto& tree = job.tree;
    clear_flag(cx, cx.marked_targets, kFlagTarget);
    // Refresh the coarse heuristic's terminal squares as well as the fine marks.
    mark_net_terms(cx, net);
    auto add = [&](int n) {
        NodeRec& nr = cx.nodes.mut_idx(static_cast<std::size_t>(n));
        if (nr.flags & kFlagTarget) return;
        nr.flags |= kFlagTarget;
        cx.marked_targets.push_back(n);
        tree.push_back(n);
    };
    for (std::size_t k = 0; k < p.terms.size(); ++k)
        if (job.joined[k])
            for (int n : p.terms[k]) add(n);
    // Walk the net's (post-pull-tight) copper connected to `joined` pads into the target tree.
    if (!p.fanout) {
        const auto& conns = states_[static_cast<std::size_t>(net)].conns;
        std::vector<uint8_t> used(conns.size(), 0);
        bool added = true;
        while (added) {
            added = false;
            for (std::size_t ci = 0; ci < conns.size(); ++ci) {
                if (used[ci]) continue;
                bool touches = false;
                for (int n : conns[ci].nodes)
                    if (cx.nodes.get_idx(static_cast<std::size_t>(n)).flags & kFlagTarget) {
                        touches = true;
                        break;
                    }
                if (!touches) continue;
                used[ci] = 1;
                added = true;
                mark_own_vias(cx, net, conns[ci].nodes);
                for (int n : conns[ci].nodes) add(n);
            }
        }
    }
    auto restore_explain_marks = [&]() {
        clear_flag(cx, cx.marked_targets, kFlagTarget);
        mark_net_terms(cx, net);
        for (int n : tree) set_flag(cx, cx.marked_targets, n, kFlagTarget);
        if (!p.fanout) {
            const auto& conns = states_[static_cast<std::size_t>(net)].conns;
            for (const auto& c : conns) {
                bool in_tree = false;
                for (int n : c.nodes) {
                    if (cx.nodes.get_idx(static_cast<std::size_t>(n)).flags & kFlagTarget) {
                        in_tree = true;
                        break;
                    }
                }
                if (in_tree) mark_own_vias(cx, net, c.nodes);
            }
        }
    };
    const WindowBoxUm board_window{center(0, 0).x, center(0, 0).y, center(nx_ - 1, ny_ - 1).x,
                                   center(nx_ - 1, ny_ - 1).y, nx_ > 0 && ny_ > 0};
    for (const auto& [k, why] : job.reasons) {
        const Pad& pad = b_.pads[bn.pads[k]];
        const WindowBoxUm pad_window{pad.pos.x, pad.pos.y, pad.pos.x, pad.pos.y, true};
        UnroutedExplain e;
        e.pad = pad.ref + "-" + pad.pin;
        e.stage = why;
        e.where = pad.pos;
        if (p.terms[k].empty()) {
            e.kind = "no terminal";
            e.scoped_core = make_scoped_no_core_explanation("no_terminal_pad_access", pad_window);
            out.push_back(std::move(e));
            continue;
        }
        if (p.fanout) {
            e.kind = "plane fan-out";
            e.scoped_core = make_scoped_no_core_explanation("plane_fanout_only", pad_window);
            out.push_back(std::move(e));
            continue;
        }
        if (out_of_time()) {  // past the time limit or cancelled: don't hold up the output
            e.kind = "not checked (time limit)";
            e.scoped_core = make_scoped_no_core_explanation("time_limit_reached", pad_window);
            sanitize_unproven_stage_wording(e, /*path_found=*/false, /*target_tree_empty=*/false, /*time_limited=*/true);
            out.push_back(std::move(e));
            continue;
        }
        cx.limit_hit = false;
        std::vector<int> path;
        const bool found = p.fanout ? false : (!tree.empty() && route_connection(cx, net, p.terms[k], tree, path));
        if (!found) {
            if (p.fanout) {
                e.kind = "plane fan-out";
                e.scoped_core = make_scoped_no_core_explanation("plane_fanout_only", pad_window);
            } else {
                e.kind = "static";
                if (tree.empty()) {
                    e.scoped_core = make_scoped_no_core_explanation("no_terminal_pad_access", pad_window);
                    sanitize_unproven_stage_wording(e, false, true, false);
                } else if (out_of_time() || cx.limit_hit) {
                    e.scoped_core = make_scoped_no_core_explanation("time_limit_reached", board_window);
                    sanitize_unproven_stage_wording(e, false, false, true);
                } else {
                    // The bare-board obstacle index is lazy. Build it on the routing thread.
                    if (cx.concurrent) job.witnesses.push_back({k, out.size(), {}, {}});
                    else finish_explain_witness(job, {k, out.size(), {}, {}}, e);
                }
            }
            out.push_back(std::move(e));
            continue;
        }
        e.kind = "blocked by other nets";
        sanitize_unproven_stage_wording(e, /*path_found=*/true, /*target_tree_empty=*/false, /*time_limited=*/false);
        std::vector<uint8_t> narrow(path.size(), 0);
        if (p.has_neck)
            for (std::size_t i = 0; i < path.size(); ++i) narrow[i] = in_neck(cx, path[i]) ? 1 : 0;
        std::vector<ContendedResource> grid_cells;
        explain_path(cx, net, path, narrow, e, &grid_cells);
        ExplainWitness witness{k, out.size(), {std::move(path), std::move(narrow)}, std::move(grid_cells)};
        if (partial_vias_active_) witness.path.via_padstacks = cx.last_path_vias;
        if (cx.concurrent) job.witnesses.push_back(std::move(witness));
        else finish_explain_witness(job, witness, e);
        restore_explain_marks();
        out.push_back(std::move(e));
    }
}

void GridRouter::explain_path(const Ctx& cx, int net, const std::vector<int>& path, const std::vector<uint8_t>& narrow,
                              UnroutedExplain& e, std::vector<ContendedResource>* grid_cells) {
    std::vector<int> bad;  // path indices of conflicting vertices
    // Occupancy as the search saw it: exact on padded-disk rim hits and diagonal steps.
    auto occ_at = [&](std::size_t k) {
        const int n = path[k];
        const int l = node_l(n), x = node_x(n), y = node_y(n);
        int occ = track_occupancy(net, l, x, y, narrow[k] != 0, /*exact_only=*/true, &cx);
        if (k + 1 < path.size() && node_l(path[k + 1]) != l)
            occ = std::max(occ, via_exact_occ(net, x, y, &cx));
        if (occ == 0 && k > 0) {
            const int a = path[k - 1];
            const int al = node_l(a), ax = node_x(a), ay = node_y(a);
            const bool check_seg =
                al == l && ((ax != x && ay != y) || policy_.dru_active || policy_.net_has_hard_keep_away(net));
            if (check_seg &&
                segment_exact_conflict(net, l, ax, ay, x, y, net_layer_width(net, l, narrow[k - 1] || narrow[k]), &cx))
                occ = 1;
        }
        return occ;
    };
    for (std::size_t k = 0; k < path.size(); ++k) {
        const int n = path[k];
        if (k > 0) {
            const int a = path[k - 1];
            if (node_l(a) != node_l(n)) ++e.path_vias;
            else e.path_mm += len2(node_x(n) - node_x(a), node_y(n) - node_y(a)) * g_ / 1000.0;
        }
        e.max_history = std::max(e.max_history, static_cast<double>(hist_[n]));
        if (occ_at(k) > 0) bad.push_back(static_cast<int>(k));
    }
    e.conflict_cells = static_cast<int>(bad.size());
    if (bad.empty()) return;
    e.where = center(node_x(path[bad.front()]), node_y(path[bad.front()]));
    // Candidate blockers: stamped nets with copper within pairwise exact reach of a conflicting vertex.
    int bx0 = nx_, by0 = ny_, bx1 = -1, by1 = -1;
    for (int k : bad) {
        bx0 = std::min(bx0, node_x(path[k]));
        bx1 = std::max(bx1, node_x(path[k]));
        by0 = std::min(by0, node_y(path[k]));
        by1 = std::max(by1, node_y(path[k]));
    }
    std::map<int, int> cells;  // net -> conflicting vertices it physically blocks
    auto scan_blockers = [&](double extra_margin) {
        for (std::size_t other = 0; other < plans_.size(); ++other) {
            if (static_cast<int>(other) == net || !net_stamped_[other] || !net_has_exact_items(other)) continue;
            const int r = pair_exact_reach_cells(net, static_cast<int>(other)) + kExplainReach;
            const int qbx[4] = {bx0 - r, by0 - r, bx1 + r, by1 + r};
            if (!boxes_overlap(net_box_[other].data(), qbx)) continue;
            int covered = 0;
            for (int k : bad) {
                const std::size_t ks = static_cast<std::size_t>(k);
                const int n = path[ks];
                const int l = node_l(n), x = node_x(n), y = node_y(n);
                const bool is_via = (ks + 1 < path.size() && node_l(path[ks + 1]) != l) ||
                                    (ks > 0 && node_l(path[ks - 1]) != l);
                const double w_k = net_layer_width(net, l, narrow[ks] != 0);
                bool hit = net_exact_conflict(net, l, x, y, w_k, is_via, /*check_track=*/true, extra_margin,
                                              static_cast<int>(other));
                if (!hit && ks > 0) {
                    const int a = path[ks - 1];
                    const int al = node_l(a), ax = node_x(a), ay = node_y(a);
                    const bool check_seg =
                        al == l && ((ax != x && ay != y) || policy_.dru_active || policy_.net_has_hard_keep_away(net));
                    if (check_seg)
                        hit = segment_exact_conflict_with(
                            net, l, ax, ay, x, y, net_layer_width(net, l, narrow[ks - 1] || narrow[ks]),
                            static_cast<int>(other));
                }
                if (hit) {
                    ++covered;
                    if (grid_cells != nullptr) {
                        const Vec2 cpos = center(x, y);
                        ContendedResource cr;
                        cr.kind = is_via ? "via" : "cell";
                        cr.layer = l;
                        if (l >= 0 && l < static_cast<int>(b_.layers.size()))
                            cr.layer_name = b_.layers[static_cast<std::size_t>(l)].name;
                        cr.x_um = cpos.x;
                        cr.y_um = cpos.y;
                        cr.x2_um = cpos.x;
                        cr.y2_um = cpos.y;
                        cr.nets = {b_.nets[static_cast<std::size_t>(net)].name, b_.nets[other].name};
                        grid_cells->push_back(std::move(cr));
                    }
                }
            }
            if (covered > 0) cells[static_cast<int>(other)] = covered;
        }
    };
    scan_blockers(0.0);
    if (cells.empty()) scan_blockers(m_);
    for (const auto& [n, c] : cells) e.blockers.push_back({b_.nets[n].name, c, 0});
    std::stable_sort(e.blockers.begin(), e.blockers.end(), [](const auto& a, const auto& b) { return a.cells > b.cells; });
}

void GridRouter::explain_reverse(int net, const std::vector<int>& path, const std::vector<uint8_t>& narrow, UnroutedExplain& e) {
    if (path.empty()) return;
    // The path's stamp changes counts only this far from its cells, and another net's
    // vertex can change only if its own disk reaches a changed cell: count each net's
    // conflicts inside that box, not over the whole board (one count per unrouted pad).
    const NetPlan& p = plans_[net];
    const int own = detail::ceil_to_cell(std::max(p.stamp_r, p.via_stamp_r) / g_) + 1;
    int px0 = nx_, py0 = ny_, px1 = -1, py1 = -1;
    for (int n : path) {
        px0 = std::min(px0, node_x(n));
        px1 = std::max(px1, node_x(n));
        py0 = std::min(py0, node_y(n));
        py1 = std::max(py1, node_y(n));
    }
    std::vector<std::array<int, 4>> box(states_.size());
    std::vector<int> before(states_.size(), 0);
    for (std::size_t o = 0; o < states_.size(); ++o) {
        if (static_cast<int>(o) == net || states_[o].conns.empty()) continue;
        const NetPlan& q = plans_[o];
        const int r = own + std::max({disk_reach(q.track_disk), disk_reach(q.via_disk), disk_reach(q.neck_disk)});
        box[o] = {px0 - r, py0 - r, px1 + r, py1 + r};
        before[o] = conflicts_in(static_cast<int>(o), box[o].data());
    }
    std::vector<Conn> kept;
    kept.swap(states_[net].conns);
    states_[net].conns.push_back({path, narrow});
    stamp_net(net, +1);
    std::vector<std::pair<int, int>> hit;  // net, vertices newly in conflict
    for (std::size_t o = 0; o < states_.size(); ++o) {
        if (static_cast<int>(o) == net || states_[o].conns.empty()) continue;
        const int now = conflicts_in(static_cast<int>(o), box[o].data());
        if (now > before[o]) hit.emplace_back(static_cast<int>(o), now - before[o]);
    }
    stamp_net(net, -1);
    states_[net].conns.swap(kept);
    // stamp_net(+1) left the trial path's box; the scoped conflict tests reject by this box.
    net_box_[static_cast<std::size_t>(net)] = box_of(net);
    for (const auto& [o, k] : hit) {
        e.reverse_cells += k;
        auto it = std::find_if(e.blockers.begin(), e.blockers.end(), [&](const auto& b) { return b.net == b_.nets[o].name; });
        if (it != e.blockers.end()) it->reverse_cells = k;
        else e.blockers.push_back({b_.nets[o].name, 0, k});
    }
    std::stable_sort(e.blockers.begin(), e.blockers.end(), [](const auto& a, const auto& b) {
        return a.cells != b.cells ? a.cells > b.cells : a.reverse_cells > b.reverse_cells;
    });
}

void GridRouter::emit_wires(const std::vector<int>& run, const std::vector<uint8_t>& nar, double wide, double narrow_w,
                            const std::set<int>& keep, std::vector<RoutedWire>& out) const {
    std::size_t start = 0;
    auto seg_narrow = [&](std::size_t k) { return nar[k] || nar[k + 1]; };
    for (std::size_t k = 1; k + 1 < run.size() + 1; ++k) {
        bool end = k + 1 == run.size() || seg_narrow(k) != seg_narrow(k - 1);
        if (!end) continue;
        std::vector<int> part(run.begin() + static_cast<std::ptrdiff_t>(start), run.begin() + static_cast<std::ptrdiff_t>(k) + 1);
        out.push_back(make_wire(part, seg_narrow(k - 1) ? narrow_w : wide, keep));
        start = k;
    }
}

RoutedWire GridRouter::make_wire(const std::vector<int>& run, double width, const std::set<int>& keep) const {
    RoutedWire w;
    w.layer = node_l(run.front());
    w.width = width;
    // keep endpoints, junctions and direction changes
    for (std::size_t k = 0; k < run.size(); ++k) {
        bool vertex = k == 0 || k + 1 == run.size() || keep.count(run[k]);
        if (!vertex) {
            int dx1 = node_x(run[k]) - node_x(run[k - 1]), dy1 = node_y(run[k]) - node_y(run[k - 1]);
            int dx2 = node_x(run[k + 1]) - node_x(run[k]), dy2 = node_y(run[k + 1]) - node_y(run[k]);
            vertex = dx1 != dx2 || dy1 != dy2;
        }
        if (vertex) w.pts.push_back(center(node_x(run[k]), node_y(run[k])));
    }
    return w;
}

}  // namespace kr::grid_router

namespace kr {

namespace {
RouteResult route_once(const Board& board, const RouterOptions& opt,
                       const detail::EscalatedNetFloorMap* escalated_floors = nullptr) {
    grid_router::GridRouter r(board, detail::with_margin(opt), opt, escalated_floors);
    return r.run();
}

void maybe_apply_disclosed_escalation(const Board& board, const RouterOptions& opt, RouteResult& best) {
    if (opt.escalation.mode != EscalationMode::Disclosed || best.stopped_early ||
        best.connections_routed >= best.connections) {
        return;
    }

    // Collect incomplete nets in deterministic board order.
    std::vector<int> incomplete;
    for (std::size_t ni = 0; ni < best.nets.size() && ni < board.nets.size(); ++ni) {
        if (best.nets[ni].connections > 0 && !best.nets[ni].complete()) {
            incomplete.push_back(static_cast<int>(ni));
        }
    }
    if (incomplete.empty()) return;

    const detail::PolicyContext base_pol = detail::PolicyContext::build(board, opt);
    const FabTier effective_tier =
        (opt.dru_engine && opt.dru_engine->escalation_policy().fab_tier != FabTier::None)
            ? opt.dru_engine->escalation_policy().fab_tier
            : opt.escalation.fab_tier;
    FabFloorSpec floor =
        (opt.dru_engine && opt.dru_engine->escalation_policy().fab_tier != FabTier::None)
            ? opt.dru_engine->active_fab_floor()
            : fab_tier_preset(opt.escalation.fab_tier);
    if (opt.escalation.overrides.min_track_width_um)
        floor.min_track_width_um = *opt.escalation.overrides.min_track_width_um;
    if (opt.escalation.overrides.min_clearance_um) floor.min_clearance_um = *opt.escalation.overrides.min_clearance_um;
    if (opt.escalation.overrides.min_via_diameter_um)
        floor.min_via_diameter_um = *opt.escalation.overrides.min_via_diameter_um;
    if (opt.escalation.overrides.min_via_drill_um) floor.min_via_drill_um = *opt.escalation.overrides.min_via_drill_um;

    const EscalationStep effective_max_step =
        (opt.escalation.max_step != EscalationStep::None)
            ? opt.escalation.max_step
            : (effective_tier != FabTier::None ? EscalationStep::FabFloorStepDown : EscalationStep::None);

    std::vector<EscalationDisclosureEntry> entries;
    detail::EscalatedNetFloorMap accepted_floors;
    Board esc_board = board;
    double min_esc_clr = opt.min_clearance_um;

    // Preserve strict board-wide min_clearance_um on non-escalated nets before lowering esc_opt.min_clearance_um.
    for (auto& bn : esc_board.nets) {
        bn.clearance = std::max(bn.clearance > 0.0 ? bn.clearance : esc_board.default_clearance, opt.min_clearance_um);
    }

    for (int ni : incomplete) {
        const Net& bn = board.nets[static_cast<std::size_t>(ni)];
        const double orig_w = bn.width > 0.0 ? bn.width : board.default_width;
        const double orig_c = std::max(bn.clearance > 0.0 ? bn.clearance : board.default_clearance, opt.min_clearance_um);
        const bool has_via = bn.via >= 0 && static_cast<std::size_t>(bn.via) < board.vias.size();
        const double orig_vd = has_via ? board.vias[static_cast<std::size_t>(bn.via)].diameter : 0.0;
        const double orig_vdr = has_via ? board.vias[static_cast<std::size_t>(bn.via)].drill : 0.0;
        const bool no_neck = base_pol.is_neckdown_forbidden(ni);

        const double target_w = (!no_neck && floor.min_track_width_um > 0.0 && floor.min_track_width_um < orig_w)
                                    ? floor.min_track_width_um
                                    : orig_w;
        const double target_c = (floor.min_clearance_um > 0.0 && floor.min_clearance_um < orig_c)
                                    ? floor.min_clearance_um
                                    : orig_c;
        const double target_vd =
            (has_via && floor.min_via_diameter_um > 0.0 && floor.min_via_diameter_um < orig_vd)
                ? floor.min_via_diameter_um
                : orig_vd;
        const double target_vdr = (has_via && floor.min_via_drill_um > 0.0 && floor.min_via_drill_um < orig_vdr)
                                      ? floor.min_via_drill_um
                                      : orig_vdr;

        EscalationDisclosureEntry entry;
        if (opt.dru_engine && opt.dru_engine->escalation_policy().mode == EscalationMode::Disclosed) {
            EscalationRequest req;
            req.net_name = bn.name;
            req.layer_idx = -1;
            if (!no_neck && target_w < orig_w - 1e-6) req.requested_width_um = target_w;
            if (target_c < orig_c - 1e-6) req.requested_clearance_um = target_c;
            if (has_via && target_vd < orig_vd - 1e-6) req.requested_via_diameter_um = target_vd;
            if (has_via && target_vdr < orig_vdr - 1e-6) req.requested_via_drill_um = target_vdr;
            req.needs_neckdown = (!no_neck && target_w < orig_w - 1e-6);
            entry = opt.dru_engine->evaluate_escalation(req);
            if (!entry.accepted && (req.requested_via_diameter_um || req.requested_via_drill_um) &&
                (req.requested_width_um || req.requested_clearance_um)) {
                // Retry planar width/clearance escalation without shrinking vias if the fab-tier
                // via preset was rejected by a board annular-ring or drill floor.
                EscalationRequest planar_req = req;
                planar_req.requested_via_diameter_um.reset();
                planar_req.requested_via_drill_um.reset();
                const EscalationDisclosureEntry planar_entry = opt.dru_engine->evaluate_escalation(planar_req);
                if (planar_entry.accepted) entry = planar_entry;
            }
            if (no_neck && entry.effective_width_um + 1e-3 < orig_w) {
                entry.neckdown_protected = true;
                entry.effective_width_um = orig_w;
                if (entry.effective_clearance_um >= orig_c - 1e-3 &&
                    (!has_via || entry.effective_via_diameter_um >= orig_vd - 1e-3)) {
                    entry.accepted = false;
                    entry.reason = "refused: track width narrowing forbidden by --no-neckdown-classes";
                }
            }
        } else {
            entry.net_name = bn.name;
            entry.net_classes = bn.class_name.empty() ? std::vector<std::string>{"Default"}
                                                      : std::vector<std::string>{bn.class_name};
            entry.neckdown_protected = no_neck;
            entry.original_width_um = orig_w;
            entry.effective_width_um = orig_w;
            entry.original_clearance_um = orig_c;
            entry.effective_clearance_um = orig_c;
            entry.original_via_diameter_um = orig_vd;
            entry.effective_via_diameter_um = orig_vd;
            entry.original_via_drill_um = orig_vdr;
            entry.effective_via_drill_um = orig_vdr;

            if (effective_max_step == EscalationStep::None || effective_tier == FabTier::None) {
                entry.accepted = false;
                entry.reason = "refused: no disclosed fab tier configured";
            } else if (no_neck && target_c >= orig_c - 1e-6 && target_vd >= orig_vd - 1e-6) {
                entry.accepted = false;
                entry.reason = "refused: track narrowing forbidden by --no-neckdown-classes";
            } else if (target_w >= orig_w - 1e-6 && target_c >= orig_c - 1e-6 && target_vd >= orig_vd - 1e-6) {
                entry.accepted = false;
                entry.reason = "refused: net already at or below active fab floor";
            } else {
                entry.accepted = true;
                entry.step_applied = effective_max_step;
                entry.effective_width_um = no_neck ? orig_w : target_w;
                entry.effective_clearance_um = target_c;
                entry.effective_via_diameter_um = target_vd;
                entry.effective_via_drill_um = target_vdr;
                entry.reason = std::string("accepted disclosed fab-tier ") + fab_tier_name(effective_tier) +
                               (no_neck ? " (width preserved by --no-neckdown-classes)" : "");
            }
        }

        const bool planar_change =
            (entry.effective_width_um < orig_w - 1e-6) || (entry.effective_clearance_um < orig_c - 1e-6);
        int chosen_via = -1;
        if (entry.accepted && has_via && entry.effective_via_diameter_um > 0.0 &&
            entry.effective_via_diameter_um < orig_vd - 1e-6) {
            // Never invent a padstack index >= board.vias.size(): select an existing compatible
            // smaller padstack from board.vias (same kind & effective span, deterministic tie-break).
            const ViaPadstack& orig_vp = board.vias[static_cast<std::size_t>(bn.via)];
            const LayerSpan orig_sp = effective_via_span(board, orig_vp);
            const double min_dia = entry.effective_via_diameter_um - 1e-6;
            const double min_drill = entry.effective_via_drill_um > 0.0 ? entry.effective_via_drill_um - 1e-6 : 0.0;
            for (std::size_t vi = 0; vi < board.vias.size(); ++vi) {
                const ViaPadstack& cand = board.vias[vi];
                if (cand.kind != orig_vp.kind) continue;
                if (effective_via_span(board, cand) != orig_sp) continue;
                if (!(cand.diameter > 0.0) || !(cand.diameter < orig_vd - 1e-6)) continue;
                if (cand.diameter < min_dia) continue;
                if (min_drill > 0.0 && cand.drill > 0.0 && cand.drill < min_drill) continue;
                if (chosen_via < 0) {
                    chosen_via = static_cast<int>(vi);
                } else {
                    const ViaPadstack& prev = board.vias[static_cast<std::size_t>(chosen_via)];
                    if (cand.diameter < prev.diameter - 1e-6 ||
                        (std::fabs(cand.diameter - prev.diameter) <= 1e-6 && cand.drill < prev.drill - 1e-6)) {
                        chosen_via = static_cast<int>(vi);
                    }
                }
            }
            if (chosen_via >= 0) {
                entry.effective_via_diameter_um = board.vias[static_cast<std::size_t>(chosen_via)].diameter;
                entry.effective_via_drill_um = board.vias[static_cast<std::size_t>(chosen_via)].drill;
            } else {
                entry.effective_via_diameter_um = orig_vd;
                entry.effective_via_drill_um = orig_vdr;
                if (!planar_change) {
                    entry.accepted = false;
                    entry.reason =
                        "refused: no compatible smaller via padstack in board.vias and no planar width/clearance step-down";
                }
            }
        }

        const bool any_change = planar_change || (chosen_via >= 0);
        if (entry.accepted && any_change) {
            Net& en = esc_board.nets[static_cast<std::size_t>(ni)];
            en.width = entry.effective_width_um > 0.0 ? entry.effective_width_um : orig_w;
            en.min_width = std::min(en.min_width > 0.0 ? en.min_width : en.width, en.width);
            en.clearance = entry.effective_clearance_um > 0.0 ? entry.effective_clearance_um : orig_c;
            min_esc_clr = std::min(min_esc_clr, en.clearance);
            if (chosen_via >= 0) en.via = chosen_via;
            accepted_floors[bn.name] = detail::EscalatedNetFloor{en.width, en.clearance};
        } else {
            entry.accepted = false;
        }
        entries.push_back(std::move(entry));
    }

    auto build_report_json = [&]() -> std::string {
        EscalationReport rep;
        rep.mode = opt.escalation.mode;
        rep.fab_tier = effective_tier;
        rep.active_fab_floor = floor;
        rep.entries = entries;
        return rep.to_json();
    };

    if (accepted_floors.empty()) {
        best.escalation_report_json = build_report_json();
        return;
    }
    if (detail::router_time_expired(opt)) {
        best.stopped_early = true;
        if (best.time_limit_phase.empty()) best.time_limit_phase = "fab-tier escalation";
        best.escalation_report_json = build_report_json();
        return;
    }

    RouterOptions esc_opt = opt;
    esc_opt.min_clearance_um = min_esc_clr;
    esc_opt.escalation.mode = EscalationMode::StrictSizes;  // prevent recursion
    RouteResult esc = route_once(esc_board, esc_opt, &accepted_floors);
    const bool take_esc =
        esc.connections_routed > best.connections_routed && esc.kelvin_violations <= best.kelvin_violations;

    std::vector<PhaseProfile> phases;
    phases.reserve(best.phases.size() + esc.phases.size());
    for (const RouteResult* pass : {&best, &esc}) {
        for (PhaseProfile ph : pass->phases) {
            if ((pass == &esc) != take_esc) ph.name = "fab-tier escalation, discarded: " + ph.name;
            phases.push_back(std::move(ph));
        }
    }

    if (take_esc) {
        const long long prev_exp = best.expansions;
        const long long prev_srch = best.searches;
        const double prev_sec = best.seconds;
        const bool prev_stop = best.stopped_early;
        const std::string prev_tl_phase = best.time_limit_phase;
        best = std::move(esc);
        best.expansions += prev_exp;
        best.searches += prev_srch;
        best.seconds += prev_sec;
        best.stopped_early = best.stopped_early || prev_stop;
        if (best.time_limit_phase.empty()) best.time_limit_phase = prev_tl_phase;
        best.phases = std::move(phases);

        std::vector<std::string> used_names;
        for (const auto& [nm, fl] : accepted_floors) {
            (void)fl;
            const int ni = board.net_index(nm);
            if (ni >= 0 && static_cast<std::size_t>(ni) < best.nets.size() &&
                (!best.nets[static_cast<std::size_t>(ni)].wires.empty() ||
                 !best.nets[static_cast<std::size_t>(ni)].vias.empty())) {
                used_names.push_back(nm);
            }
        }
        std::sort(used_names.begin(), used_names.end());
        best.used_fab_floor_escalation = !used_names.empty();
        best.escalated_nets = std::move(used_names);
        best.escalation_report_json = build_report_json();
        std::ostringstream ss;
        ss << "disclosed fab-tier escalation (" << fab_tier_name(effective_tier) << "): escalated "
           << best.escalated_nets.size() << " net(s) to route " << best.connections_routed << "/" << best.connections
           << " connections";
        best.notes.push_back(ss.str());
    } else {
        best.expansions += esc.expansions;
        best.searches += esc.searches;
        best.seconds += esc.seconds;
        best.stopped_early = best.stopped_early || esc.stopped_early;
        if (best.time_limit_phase.empty()) best.time_limit_phase = esc.time_limit_phase;
        best.phases = std::move(phases);
        best.used_fab_floor_escalation = false;
        best.escalated_nets.clear();
        best.escalation_report_json = build_report_json();
    }
}
}  // namespace

namespace detail {
RouteResult route_board_single(const Board& board, const RouterOptions& opt);
RouteResult route_board_portfolio(const Board& board, const RouterOptions& opt);
RouteResult route_board_bus_lane_orders(const Board& board, const RouterOptions& opt);
}  // namespace detail


RouteResult route_board_with_gate_loops(const Board& board, const RouterOptions& opt) {
    // A reroute adds a net to an explicit selection. Do this once, before
    // partitioning the nets, so a probe cannot reroute a different net.
    auto selected = opt.only_nets;
    const bool filtered = !selected.empty() || !opt.only_parts.empty();
    if (filtered) {
        selected.insert(selected.end(), opt.reroute_nets.begin(), opt.reroute_nets.end());
        for (const Pad& pad : board.pads) {
            if (pad.net >= 0 && std::find(opt.only_parts.begin(), opt.only_parts.end(), pad.ref) != opt.only_parts.end())
                selected.push_back(board.nets[static_cast<std::size_t>(pad.net)].name);
        }
    }
    auto named = [](const auto& names, const auto& name) {
        return std::find(names.begin(), names.end(), name) != names.end();
    };
    auto gl_plan = plan_gate_loop_routing(board, opt.gate_loops, selected, opt.only_parts);
    std::erase_if(gl_plan.targets, [&](const auto& tgt) {
        return named(opt.protected_nets, board.nets[static_cast<std::size_t>(tgt.drive_net_index)].name);
    });
    RouterOptions phase = opt;
    phase.gate_loops.clear();
    if (!gl_plan.active()) return detail::route_board_single(board, phase);

    // Remove original copper once. The indices in the session and in a
    // checkpoint must always refer to the input board, even after a split.
    std::vector<uint8_t> reroute(board.nets.size()), prune(board.nets.size());
    std::vector<std::string> phase1_nets;
    int not_selected = 0;
    for (std::size_t ni = 0; ni < board.nets.size(); ++ni) {
        const Net& net = board.nets[ni];
        if ((filtered && !named(selected, net.name)) || named(opt.protected_nets, net.name)) {
            if (net.pads.size() >= 2) ++not_selected;
            continue;
        }
        reroute[ni] = named(opt.reroute_nets, net.name);
        prune[ni] = opt.drop_dangling;
        if (!named(gl_plan.drive_net_indices, static_cast<int>(ni))) phase1_nets.push_back(net.name);
    }
    Board prepared = board;
    RouteResult removals;
    if ((!opt.reroute_nets.empty() || opt.drop_dangling) &&
        (!board.fixed_wires.empty() || !board.fixed_vias.empty())) {
        const auto existing = detail::analyse_existing(board, reroute, prune);
        detail::apply_removals(board, existing, prepared.fixed_wires, prepared.fixed_vias, removals);
    }
    phase.reroute_nets.clear();
    phase.drop_dangling = false;
    phase.only_parts.clear();
    phase.on_checkpoint = nullptr;
    phase.checkpoint = false;
    phase.only_nets = phase1_nets;
    const auto policy = detail::PolicyContext::build(board, opt);

    // Prefer a common signal layer for a return with accessible pads.
    // Do not turn a net name with glob characters into a selection rule.
    RouterOptions guided = phase;
    std::set<int> guided_returns;
    for (const auto& tgt : gl_plan.targets) {
        if (!opt.gate_loops[static_cast<std::size_t>(tgt.spec_index)].same_layer_only ||
            tgt.return_net_index < 0 || guided_returns.contains(tgt.return_net_index)) continue;
        const auto& ret = board.nets[static_cast<std::size_t>(tgt.return_net_index)];
        if (!named(phase1_nets, ret.name) || ret.name.find_first_of("*?") != std::string::npos) continue;
        for (int l = 0; l < static_cast<int>(board.layers.size()); ++l) {
            const auto& layer = board.layers[static_cast<std::size_t>(l)];
            auto accessible = [&](int ni) {
                const auto& pads = board.nets[static_cast<std::size_t>(ni)].pads;
                return policy.is_layer_allowed(ni, l) && std::all_of(pads.begin(), pads.end(), [&](int pi) {
                    return board.pads[static_cast<std::size_t>(pi)].on_layer(l);
                });
            };
            if (layer.power || !accessible(tgt.drive_net_index) || !accessible(tgt.return_net_index)) continue;
            guided.net_layer_restrictions.push_back({NetLayerRestriction::Target::Net, ret.name, {layer.name}});
            guided_returns.insert(tgt.return_net_index);
            break;
        }
    }

    RouteResult combined;
    auto exhausted = [&] {
        return combined.stopped_early || detail::router_time_expired(opt) ||
               (opt.max_expansions > 0 && combined.expansions >= opt.max_expansions);
    };
    auto add_work = [](RouteResult& total, const RouteResult& pass) {
        total.expansions += pass.expansions;
        total.searches += pass.searches;
        total.seconds += pass.seconds;
        total.stopped_early |= pass.stopped_early;
        if (total.time_limit_phase.empty()) total.time_limit_phase = pass.time_limit_phase;
        total.phases.insert(total.phases.end(), pass.phases.begin(), pass.phases.end());
    };
    if (!phase1_nets.empty()) {
        combined = detail::route_board_single(prepared, guided);
        if (!exhausted() && std::any_of(guided_returns.begin(), guided_returns.end(), [&](int ni) {
                return !combined.nets[static_cast<std::size_t>(ni)].complete();
            })) {
            if (opt.max_expansions > 0) phase.max_expansions = opt.max_expansions - combined.expansions;
            auto retry = detail::route_board_single(prepared, phase);
            if (retry.connections_routed > combined.connections_routed) std::swap(combined, retry);
            add_work(combined, retry);
        }
    } else {
        combined.nets.resize(board.nets.size());
        combined.power_planes = plan_power_planes(prepared, phase);
    }
    combined.fixed_wire_removed = std::move(removals.fixed_wire_removed);
    combined.fixed_via_removed = std::move(removals.fixed_via_removed);
    combined.fixed_wire_kept_parts = std::move(removals.fixed_wire_kept_parts);
    combined.removed_copper = std::move(removals.removed_copper);
    // The selection count from phase 1 includes the postponed drives.
    std::erase_if(combined.notes, [](const auto& note) {
        return note.ends_with(" nets not selected (--only-nets, --only-parts): left as they are");
    });
    combined.nets_not_selected = not_selected;
    if (not_selected > 0)
        combined.notes.push_back(std::to_string(not_selected) +
                                 " nets not selected (--only-nets, --only-parts): left as they are");

    // Keep unattempted drives in the denominator if a budget stops the run.
    for (const auto& tgt : gl_plan.targets) {
        const auto ni = static_cast<std::size_t>(tgt.drive_net_index);
        const auto& pads = board.nets[ni].pads;
        const auto count = std::count_if(pads.begin(), pads.end(), [&](int pi) {
            return board.pad_place(board.pads[static_cast<std::size_t>(pi)]) == PadPlace::OnBoard;
        });
        combined.nets[ni].connections = std::max(0, static_cast<int>(count) - 1);
    }

    Board work = detail::board_as_written(board, combined);
    for (const auto& zone : combined.power_planes.zones) {
        const auto layers = zone.layers.empty() ? std::vector<int>{zone.layer} : zone.layers;
        for (int layer : layers) {
            Plane plane{zone.net, layer, zone.outline_dsn, {}, true};
            for (const auto& other : combined.power_planes.zones) {
                if (zone.family_id.empty() || other.net == zone.net || other.priority <= zone.priority) continue;
                if (other.layers.empty() ? other.layer == layer : named(other.layers, layer))
                    plane.windows.push_back(other.outline_dsn);
            }
            work.planes.push_back(std::move(plane));
        }
    }
    auto commit_net_copper = [&](int ni, const NetRoute& nr) {
        for (const RoutedWire& w : nr.wires) {
            if (w.pts.size() < 2) continue;
            FixedWire fw;
            fw.net = ni;
            fw.layer = w.layer;
            fw.width = w.width;
            fw.pts = w.pts;
            work.fixed_wires.push_back(std::move(fw));
        }
        for (const RoutedVia& v : nr.vias) {
            FixedVia fv;
            fv.net = ni;
            fv.padstack = v.padstack;
            fv.pos = v.pos;
            work.fixed_vias.push_back(fv);
        }
    };
    for (std::size_t ni = 0; ni < combined.nets.size() && ni < board.nets.size(); ++ni) {
        commit_net_copper(static_cast<int>(ni), combined.nets[ni]);
    }

    // Phase 2 uses the selected planes and the fixed result of phase 1.
    phase.auto_planes = false;
    phase.plane_specs.clear();
    phase.power_stage_pours = false;
    phase.zone_families.clear();
    for (const GateLoopNetTarget& tgt : gl_plan.targets) {
        if (exhausted()) {
            combined.stopped_early = true;
            if (detail::router_time_expired(opt) && combined.time_limit_phase.empty())
                combined.time_limit_phase = "gate-loop";
            break;
        }
        const auto dni = static_cast<std::size_t>(tgt.drive_net_index);
        const GateLoopSpec& spec = opt.gate_loops[static_cast<std::size_t>(tgt.spec_index)];
        const auto corridor = build_gate_loop_drive_corridor(
            work, spec, tgt.drive_net_index, tgt.return_net_index, opt.clearance_margin_um);

        auto run_corridor_attempt = [&](const std::vector<Keepout>& keepouts) {
            Board drive_board = work;
            drive_board.keepouts.insert(drive_board.keepouts.end(), keepouts.begin(), keepouts.end());
            RouterOptions d_opt = phase;
            if (opt.max_expansions > 0) d_opt.max_expansions = opt.max_expansions - combined.expansions;
            d_opt.only_nets = {board.nets[dni].name};
            if (corridor.guide.pts_um.size() >= 2) {
                d_opt.guide_polylines.push_back(corridor.guide);
                d_opt.guide_options.mode = GuideCorridorMode::Soft;
                d_opt.guide_options.half_width_um = std::max(250.0, 0.5 * spec.max_separation_um);
                d_opt.guide_options.hard_limit_um = std::max(500.0, spec.max_separation_um);
            }
            auto pass = detail::route_board_single(drive_board, d_opt);
            for (auto& ph : pass.phases) ph.name = "gate-loop[" + board.nets[dni].name + "]: " + ph.name;
            add_work(combined, pass);
            return pass;
        };

        auto best_drive = run_corridor_attempt(corridor.hard_keepouts);
        auto retry = [&](const std::vector<Keepout>& keepouts) {
            if (best_drive.nets[dni].complete() || exhausted()) return;
            auto candidate = run_corridor_attempt(keepouts);
            if (candidate.nets[dni].connections_routed > best_drive.nets[dni].connections_routed)
                best_drive = std::move(candidate);
        };
        if (corridor.hard_keepouts.size() > corridor.layer_keepouts.size()) retry(corridor.layer_keepouts);
        if (!corridor.layer_keepouts.empty()) retry({});

        if (combined.grid_um <= 0.0 && best_drive.grid_um > 0.0) {
            combined.grid_um = best_drive.grid_um;
            combined.grid_nx = best_drive.grid_nx;
            combined.grid_ny = best_drive.grid_ny;
            combined.workers = best_drive.workers;
        }
        combined.nets[dni] = std::move(best_drive.nets[dni]);
        commit_net_copper(tgt.drive_net_index, combined.nets[dni]);
        ++combined.gate_loops_guided;
    }

    // Recompute aggregate counts and enforce the exact clearance verifier safety net.
    if (opt.verify) {
        const RouterOptions verify_opt = detail::with_margin(opt);
        int guard = static_cast<int>(board.nets.size()) + 1;
        while (guard-- > 0) {
            auto viols = detail::verify_routes_raw(prepared, combined, verify_opt);
            if (viols.empty()) break;
            std::map<int, int> hits;
            for (const auto& v : viols) {
                if (v.net_a >= 0 && !combined.nets[static_cast<std::size_t>(v.net_a)].wires.empty())
                    hits[v.net_a]++;
                if (v.net_b >= 0 && !combined.nets[static_cast<std::size_t>(v.net_b)].wires.empty())
                    hits[v.net_b]++;
            }
            if (hits.empty()) break;
            const int worst = std::max_element(hits.begin(), hits.end(),
                                               [](const auto& a, const auto& b) {
                                                   return a.second < b.second;
                                               })
                                  ->first;
            combined.nets[static_cast<std::size_t>(worst)].wires.clear();
            combined.nets[static_cast<std::size_t>(worst)].vias.clear();
            combined.nets[static_cast<std::size_t>(worst)].connections_routed =
                combined.nets[static_cast<std::size_t>(worst)].connections_existing;
            combined.nets_dropped_by_verifier++;
        }
    }

    combined.connections = 0;
    combined.connections_routed = 0;
    combined.connections_existing = 0;
    combined.nets_to_route = 0;
    combined.nets_complete = 0;
    for (const NetRoute& nr : combined.nets) {
        if (nr.connections > 0) {
            combined.nets_to_route++;
            combined.connections += nr.connections;
            combined.connections_routed += nr.connections_routed;
            combined.connections_existing += nr.connections_existing;
            if (nr.complete()) combined.nets_complete++;
        }
    }
    if (opt.on_checkpoint && !combined.stopped_early) opt.on_checkpoint(combined, "final", combined.iterations);
    return combined;
}

bool bus_lane_order_better(const BusLaneOrderAttemptReport& a, const BusLaneOrderAttemptReport& b) {
    if (a.violations != b.violations) return a.violations < b.violations;
    if (a.routed != b.routed) return a.routed > b.routed;
    if (a.vias != b.vias) return a.vias < b.vias;
    auto quant_um = [](double mm) -> long long {
        if (!std::isfinite(mm)) return std::numeric_limits<long long>::max();
        return std::llround(mm * 1000.0);
    };
    const long long a_um = quant_um(a.track_mm);
    const long long b_um = quant_um(b.track_mm);
    if (a_um != b_um) return a_um < b_um;
    return a.index < b.index;
}

long long grid_router::bus_lane_order_budget(const RouteResult& base, long long width, long long layers) {
    constexpr long long floor = 2'000'000;
    constexpr long long per_net_layer = 100'000;
    const long long previous = std::max(floor, base.expansions);
    // The smallest board in the item 293 sweep had 162 active bus nets and eight layers.
    // Check the upper bound before the multiplication to prevent overflow.
    if (width < 162 || layers < 8 || width > previous / layers / per_net_layer) return previous;

    // The pass counter excludes coarse searches. Count only the route that the router kept.
    long long negotiation = 0;
    for (const auto& phase : base.phases)
        if (phase.name.starts_with("negotiate ")) negotiation += phase.expansions - phase.coarse_expansions;
    return std::max(negotiation, width * layers * per_net_layer);
}

RouteResult detail::route_board_bus_lane_orders(const Board& board, const RouterOptions& opt) {
    const auto t0 = std::chrono::steady_clock::now();
    RouterOptions base_opt = opt;
    base_opt.bus_lane_orders = false;
    base_opt.bus_lane_order_override_active = false;
    base_opt.bus_serial_pass0 = false;
    base_opt.pass_expansions_budget = 0;

    // Count bus clusters with at least two routable nets (at least two on-board pads).
    const BusPlan detected = cluster_buses(board, opt.bus_options);
    int active_clusters = 0;
    long long active_width = 0;
    for (const auto& cl : detected.clusters) {
        int routable = 0;
        for (const auto& mem : cl.members) {
            if (mem.net_id < 0 || static_cast<std::size_t>(mem.net_id) >= board.nets.size()) continue;
            const Net& bn = board.nets[static_cast<std::size_t>(mem.net_id)];
            int on_board = 0;
            for (int pi : bn.pads) {
                if (pi >= 0 && static_cast<std::size_t>(pi) < board.pads.size() &&
                    board.pad_place(board.pads[static_cast<std::size_t>(pi)]) == PadPlace::OnBoard) {
                    ++on_board;
                }
            }
            if (on_board >= 2) ++routable;
        }
        if (routable >= 2) {
            ++active_clusters;
            active_width += routable;
        }
    }

    if (active_clusters == 0) {
        RouteResult res = detail::route_board_single(board, base_opt);
        res.bus_lane_orders.enabled = true;
        res.bus_lane_orders.clusters = 0;
        res.bus_lane_orders.winner_index = 0;
        res.bus_lane_orders.winner_label = "default";
        return res;
    }

    auto make_attempt_report = [&](int idx, const std::string& label, const RouteResult& r) {
        const std::vector<Violation> viols = verify_routes(board, r, opt);
        BusLaneOrderAttemptReport rep;
        rep.index = idx;
        rep.label = label;
        rep.routed = r.connections_routed;
        rep.connections = r.connections;
        rep.violations = static_cast<int>(viols.size());
        rep.vias = r.audit.vias;
        rep.track_mm = r.audit.track_mm;
        rep.expansions = r.expansions;
        rep.budget_stopped = r.pass_budget_stopped;
        return rep;
    };

    // Attempt 0 is always the unmodified baseline configuration.
    const LiveViewServer* stop_src = opt.live_stop_source ? opt.live_stop_source : opt.live_view;
    auto is_cancelled = [&]() -> bool {
        if (detail::router_time_expired(opt)) return true;
        if (stop_src && stop_src->stop_requested()) return true;
        if (opt.cancel && opt.cancel()) return true;
        return false;
    };

    RouteResult r0 = detail::route_board_single(board, base_opt);
    BusLaneOrderAttemptReport rep0 = make_attempt_report(0, "default", r0);
    if ((rep0.routed >= rep0.connections && rep0.violations == 0) || r0.stopped_early || is_cancelled()) {
        r0.bus_lane_orders.enabled = true;
        r0.bus_lane_orders.clusters = active_clusters;
        r0.bus_lane_orders.winner_index = 0;
        r0.bus_lane_orders.winner_label = rep0.label;
        r0.bus_lane_orders.budget_per_order = 0;
        r0.bus_lane_orders.attempts.push_back(std::move(rep0));
        return r0;
    }

    // Deterministic expansion limit per alternative (counted in A* expansions, never seconds).
    const long long budget =
        grid_router::bus_lane_order_budget(r0, active_width, static_cast<long long>(board.layers.size()));

    static constexpr BusLaneOrder kOrders[] = {
        BusLaneOrder::Default,
        BusLaneOrder::Reversed,
        BusLaneOrder::OutsideIn,
        BusLaneOrder::PadRowPosition,
    };

    std::vector<BusLaneOrderAttemptReport> attempts;
    attempts.reserve(1 + sizeof(kOrders) / sizeof(kOrders[0]));
    attempts.push_back(rep0);

    RouteResult winner = std::move(r0);
    BusLaneOrderAttemptReport win_rep = rep0;
    bool any_stopped_early = false;

    for (std::size_t k = 0; k < sizeof(kOrders) / sizeof(kOrders[0]); ++k) {
        if (is_cancelled()) {
            any_stopped_early = true;
            if (detail::router_time_expired(opt) && winner.time_limit_phase.empty())
                winner.time_limit_phase = "bus lane orders";
            break;
        }
        const BusLaneOrder order = kOrders[k];
        RouterOptions cand_opt = base_opt;
        cand_opt.bus_lane_order_override_active = true;
        cand_opt.bus_lane_order = order;
        cand_opt.bus_serial_pass0 = true;
        cand_opt.pass_expansions_budget = budget;
        // Silence intermediate per-candidate progress/checkpoints; only the winning result returns.
        cand_opt.verbose = false;
        cand_opt.log = nullptr;
        cand_opt.progress = nullptr;
        cand_opt.checkpoint = false;
        cand_opt.on_checkpoint = nullptr;
        cand_opt.live = false;
        cand_opt.live_view = nullptr;
        if (stop_src) cand_opt.live_stop_source = stop_src;

        RouteResult cand_res = detail::route_board_single(board, cand_opt);
        const bool cand_stopped = cand_res.stopped_early;
        const int idx = static_cast<int>(k) + 1;
        BusLaneOrderAttemptReport rep = make_attempt_report(idx, bus_lane_order_name(order), cand_res);
        attempts.push_back(rep);
        if (bus_lane_order_better(rep, win_rep)) {
            winner = std::move(cand_res);
            win_rep = rep;
        }
        if (cand_stopped) {
            any_stopped_early = true;
            if (winner.time_limit_phase.empty() && !cand_res.time_limit_phase.empty())
                winner.time_limit_phase = cand_res.time_limit_phase;
            break;
        }
    }

    winner.stopped_early = winner.stopped_early || any_stopped_early;

    winner.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    winner.bus_lane_orders.enabled = true;
    winner.bus_lane_orders.clusters = active_clusters;
    winner.bus_lane_orders.winner_index = win_rep.index;
    winner.bus_lane_orders.winner_label = win_rep.label;
    winner.bus_lane_orders.budget_per_order = budget;
    winner.bus_lane_orders.attempts = std::move(attempts);

    std::ostringstream msg;
    msg.imbue(std::locale::classic());
    msg << std::fixed << std::setprecision(2)
        << "bus lane orders: selected #" << win_rep.index << " (" << win_rep.label << ") of "
        << winner.bus_lane_orders.attempts.size() << ": "
        << win_rep.routed << "/" << win_rep.connections << " routed, "
        << win_rep.violations << " violations, " << win_rep.vias << " vias, "
        << win_rep.track_mm << " mm (default: " << rep0.routed << "/" << rep0.connections << ")";
    winner.notes.push_back(msg.str());
    return winner;
}

RouteResult detail::route_board_single(const Board& board, const RouterOptions& opt) {
    if (!opt.gate_loops.empty()) return route_board_with_gate_loops(board, opt);
    RouteResult first = route_once(board, opt);
    // P2-7: Safe 2-layer --auto-planes rollback: if automatic outer B.Cu GND pour had
    // insufficient surviving coverage or unstitchable disconnected islands, cleanly fall back
    // to normal routing so 2-layer --auto-planes never leaves silent opens.
    if (opt.auto_planes && board.layers.size() == 2 && first.power_planes.auto_outer_rollback) {
        // Invalidate any checkpoints captured during the rejected 2-layer auto-outer-pour attempt
        // so neither early stop nor fallback completion can restore the unsafe pour.
        if (opt.on_checkpoint) opt.on_checkpoint(RouteResult{}, "invalidate", 0);
        if (first.stopped_early || detail::router_time_expired(opt)) {
            if (!first.stopped_early) {
                first.stopped_early = true;
                if (first.time_limit_phase.empty()) first.time_limit_phase = "power planes";
            }
            // Fail closed on cancellation/deadline: strip unsafe automatic outer pours without
            // starting another full route pass.
            auto& zones = first.power_planes.zones;
            zones.erase(std::remove_if(zones.begin(), zones.end(),
                                       [](const PlannedPlaneZone& pz) { return pz.auto_outer_pour; }),
                        zones.end());
            for (const auto& msg : first.power_planes.notes) first.notes.push_back(msg);
            return first;
        }
        RouterOptions fb_opt = opt;
        fb_opt.auto_planes = false;
        // Run through the full single-board driver so contested mask-aperture retry still applies.
        RouteResult fallback = detail::route_board_single(board, fb_opt);
        // Preserve discarded first attempt's work, timing, and phases (matching mask-claim retry).
        std::vector<PhaseProfile> phases;
        phases.reserve(first.phases.size() + fallback.phases.size());
        for (PhaseProfile ph : first.phases) {
            ph.name = "auto-planes rollback, discarded: " + ph.name;
            phases.push_back(std::move(ph));
        }
        for (PhaseProfile& ph : fallback.phases) phases.push_back(std::move(ph));
        fallback.phases = std::move(phases);
        fallback.expansions += first.expansions;
        fallback.searches += first.searches;
        fallback.seconds += first.seconds;
        fallback.stopped_early = fallback.stopped_early || first.stopped_early;
        if (fallback.time_limit_phase.empty()) fallback.time_limit_phase = first.time_limit_phase;
        fallback.power_planes.enabled = true;
        fallback.power_planes.auto_outer_rollback = true;
        for (const auto& msg : first.power_planes.notes) {
            fallback.power_planes.notes.push_back(msg);
            fallback.notes.push_back(msg);
        }
        return fallback;
    }
    if (first.contested_mask_apertures.empty() || first.stopped_early || detail::router_time_expired(opt)) {
        if (!first.contested_mask_apertures.empty() && !first.stopped_early && detail::router_time_expired(opt)) {
            first.stopped_early = true;
            if (first.time_limit_phase.empty()) first.time_limit_phase = "mask claims";
        }
        maybe_apply_disclosed_escalation(board, opt, first);
        if (opt.on_checkpoint && !first.stopped_early) opt.on_checkpoint(first, "final", first.iterations);
        return first;
    }
    // KiCad lets one net claim a solder-mask aperture that exposes no net. Two nets reached
    // some, and the verifier rolled back every net but the one kept. Route again with each
    // such aperture given to that net, closed to the others, and keep the pass that routes
    // more connections (ties: the first). Both passes are deterministic, so the choice is too.
    Board owned = board;
    for (const auto& [k, keep] : first.contested_mask_apertures) {
        owned.keepouts[static_cast<std::size_t>(k)].claimable = false;
        owned.keepouts[static_cast<std::size_t>(k)].allowed_net = keep;
    }
    RouteResult second = route_once(owned, opt);
    const std::size_t contested = first.contested_mask_apertures.size();
    const int routed_first = first.connections_routed, routed_second = second.connections_routed;
    const bool take_second = second.connections_routed > first.connections_routed;
    // Both passes' work counts, and both passes' phases in run order (the one not kept named
    // "mask claims, discarded: ..."), so the phase sums still equal the totals.
    std::vector<PhaseProfile> phases;
    for (const RouteResult* pass : {&first, &second})
        for (PhaseProfile ph : pass->phases) {
            if ((pass == &second) != take_second) ph.name = "mask claims, discarded: " + ph.name;
            phases.push_back(std::move(ph));
        }
    RouteResult best = take_second ? std::move(second) : std::move(first);
    const RouteResult& other = take_second ? first : second;
    std::ostringstream ss;
    ss << "mask claims: " << contested << " aperture(s) reached by two nets; second pass with each given to"
       << " one net routed " << routed_second << ", first " << routed_first << " (kept the "
       << (take_second ? "second" : "first") << ")";
    best.notes.push_back(ss.str());
    best.expansions += other.expansions;
    best.searches += other.searches;
    best.seconds += other.seconds;
    best.stopped_early = best.stopped_early || other.stopped_early;
    if (best.time_limit_phase.empty()) best.time_limit_phase = other.time_limit_phase;
    best.phases = std::move(phases);
    maybe_apply_disclosed_escalation(board, opt, best);
    if (opt.on_checkpoint && !best.stopped_early) opt.on_checkpoint(best, "final", best.iterations);
    return best;
}

namespace {
void publish_final_live_snapshot(const Board& board, RouteResult& res, const RouterOptions& opt) {
    const auto* clock = opt.live_view ? opt.profile_clock.target<LiveClock>() : nullptr;
    if (clock) clock->pause();
    const bool include_existing = opt.incremental != 0;
    LiveSnapshot snap;
    snap.phase = "done";
    snap.pass = res.iterations;
    snap.connections_total = res.connections;
    snap.connections_routed = res.connections_routed;
    snap.nets_in_conflict = 0;
    snap.expansions = res.expansions;
    snap.seconds = res.seconds;
    snap.done = true;

    const std::size_t n_nets = board.nets.size();
    auto wire_kept = [&](std::size_t fi) {
        return fi >= res.fixed_wire_removed.size() || !res.fixed_wire_removed[fi];
    };
    auto via_kept = [&](std::size_t fi) {
        return fi >= res.fixed_via_removed.size() || !res.fixed_via_removed[fi];
    };

    // Pre-index retained existing copper and conductive planes per net so both rendering and
    // airline connectivity stay linear in total board geometry.
    std::unordered_map<int, std::vector<const FixedWire*>> fragments;
    for (const auto& [src, part] : res.fixed_wire_kept_parts) fragments[src].push_back(&part);
    std::vector<std::vector<const FixedWire*>> kept_wires_by_net(n_nets);
    std::vector<std::vector<const FixedVia*>> kept_vias_by_net(n_nets);
    for (std::size_t fi = 0; fi < board.fixed_wires.size(); ++fi) {
        const FixedWire& fw = board.fixed_wires[fi];
        if (fw.net < 0 || static_cast<std::size_t>(fw.net) >= n_nets) continue;
        if (wire_kept(fi)) {
            if (fw.pts.size() >= 2) {
                append_fixed_wire_segments(fw, snap);
                kept_wires_by_net[static_cast<std::size_t>(fw.net)].push_back(&fw);
            }
        } else if (auto it = fragments.find(static_cast<int>(fi)); it != fragments.end()) {
            for (const auto* part : it->second) {
                if (part->net < 0 || static_cast<std::size_t>(part->net) >= n_nets || part->pts.size() < 2) continue;
                append_fixed_wire_segments(*part, snap);
                kept_wires_by_net[static_cast<std::size_t>(part->net)].push_back(part);
            }
        }
    }
    for (std::size_t fi = 0; fi < board.fixed_vias.size(); ++fi) {
        const FixedVia& fv = board.fixed_vias[fi];
        if (fv.net < 0 || static_cast<std::size_t>(fv.net) >= n_nets || !via_kept(fi)) continue;
        append_fixed_via_item(board, fv, snap);
        kept_vias_by_net[static_cast<std::size_t>(fv.net)].push_back(&fv);
    }

    struct NetPlaneRef {
        int layer;
        Shape shape;
    };
    std::vector<std::vector<NetPlaneRef>> planes_by_net(n_nets);
    for (const auto& pl : board.planes) {
        if (pl.net < 0 || static_cast<std::size_t>(pl.net) >= n_nets || pl.outline.size() < 3) continue;
        planes_by_net[static_cast<std::size_t>(pl.net)].push_back(
            {pl.layer, make_plane_shape(pl.outline, pl.windows)});
    }
    for (const auto& pz : res.power_planes.zones) {
        if (pz.net < 0 || static_cast<std::size_t>(pz.net) >= n_nets || pz.outline_dsn.size() < 3) continue;
        for (int layer : pz.layers.empty() ? std::vector<int>{pz.layer} : pz.layers) {
            Plane plane{pz.net, layer, pz.outline_dsn, {}};
            if (!pz.family_id.empty()) {
                for (const auto& other : res.power_planes.zones) {
                    if (other.net == pz.net || other.priority <= pz.priority) continue;
                    if (other.layers.empty() ? other.layer == layer :
                        std::find(other.layers.begin(), other.layers.end(), layer) != other.layers.end())
                        plane.windows.push_back(other.outline_dsn);
                }
            }
            planes_by_net[static_cast<std::size_t>(pz.net)].push_back(
                {layer, make_plane_shape(plane.outline, plane.windows)});
            snap.generated_planes.push_back(std::move(plane));
        }
    }

    for (std::size_t ni = 0; ni < n_nets && ni < res.nets.size(); ++ni) {
        const NetRoute& nr = res.nets[ni];
        for (const auto& wire : nr.wires) {
            for (std::size_t k = 0; k + 1 < wire.pts.size(); ++k) {
                snap.segments.push_back({static_cast<int>(ni), wire.layer, wire.width,
                                         wire.pts[k].x, wire.pts[k].y, wire.pts[k + 1].x, wire.pts[k + 1].y});
            }
        }
        for (const auto& v : nr.vias) {
            const double dia = (v.padstack >= 0 && static_cast<std::size_t>(v.padstack) < board.vias.size())
                                   ? board.vias[static_cast<std::size_t>(v.padstack)].diameter
                                   : 600.0;
            const LayerSpan vspan = resolved_padstack_via_span(board, v.padstack);
            snap.vias_list.push_back({static_cast<int>(ni), v.pos.x, v.pos.y, dia, vspan.from, vspan.to});
        }
        if (nr.connections > nr.connections_routed) {
            const Net& bn = board.nets[ni];
            std::vector<std::size_t> on_pads;
            for (std::size_t k = 0; k < bn.pads.size(); ++k) {
                const Pad& pad = board.pads[static_cast<std::size_t>(bn.pads[k])];
                if (board.pad_place(pad) == PadPlace::OnBoard) on_pads.push_back(k);
            }
            const bool need_airlines = nr.fanout ? !on_pads.empty() : (on_pads.size() >= 2);
            if (need_airlines) {
                struct Item {
                    LayerSpan span;
                    Box bbox;
                    Shape shape;
                    int pad_slot;
                    bool is_plane;
                };
                std::vector<Item> items;
                auto add_item = [&](LayerSpan span, Shape shape, int pad_slot, bool is_plane) {
                    const Box bb = shape.bbox();
                    if (bb.empty()) return false;
                    items.push_back({span, bb, std::move(shape), pad_slot, is_plane});
                    return true;
                };
                for (std::size_t i = 0; i < on_pads.size(); ++i) {
                    const Pad& pad = board.pads[static_cast<std::size_t>(bn.pads[on_pads[i]])];
                    bool added = false;
                    for (const auto& cs : pad.copper) {
                        if (add_item(live_layer_span(cs.layer), cs.shape, static_cast<int>(i), false)) added = true;
                    }
                    if (!added) add_item({-1, -1}, Shape::circle(pad.pos, 1.0), static_cast<int>(i), false);
                }
                for (const auto& w : nr.wires) {
                    for (std::size_t k = 0; k + 1 < w.pts.size(); ++k) {
                        add_item(live_layer_span(w.layer), Shape::capsule(w.pts[k], w.pts[k + 1], w.width * 0.5), -1,
                                 false);
                    }
                }
                for (const auto& v : nr.vias) {
                    const bool valid_ps = v.padstack >= 0 && static_cast<std::size_t>(v.padstack) < board.vias.size();
                    const double rad = valid_ps ? board.vias[static_cast<std::size_t>(v.padstack)].diameter * 0.5 : 300.0;
                    add_item(resolved_padstack_via_span(board, v.padstack), Shape::circle(v.pos, rad), -1, false);
                }
                if (include_existing) {
                    for (const FixedWire* fw : kept_wires_by_net[ni]) {
                        for (std::size_t k = 0; k + 1 < fw->pts.size(); ++k) {
                            add_item(live_layer_span(fw->layer),
                                     Shape::capsule(fw->pts[k], fw->pts[k + 1], fw->width * 0.5), -1, false);
                        }
                    }
                    for (const FixedVia* fv : kept_vias_by_net[ni]) {
                        const bool valid_ps =
                            fv->padstack >= 0 && static_cast<std::size_t>(fv->padstack) < board.vias.size();
                        const double rad =
                            valid_ps ? board.vias[static_cast<std::size_t>(fv->padstack)].diameter * 0.5 : 300.0;
                        add_item(resolved_fixed_via_span(board, *fv), Shape::circle(fv->pos, rad), -1, false);
                    }
                }
                std::vector<Shape> plane_shapes;
                for (const auto& pl : planes_by_net[ni]) {
                    plane_shapes.push_back(pl.shape);
                    add_item(live_layer_span(pl.layer), pl.shape, -1, true);
                }

                std::vector<int> up(items.size());
                for (std::size_t i = 0; i < up.size(); ++i) up[i] = static_cast<int>(i);
                auto find_root = [&](int x) {
                    while (up[static_cast<std::size_t>(x)] != x) {
                        up[static_cast<std::size_t>(x)] = up[static_cast<std::size_t>(up[static_cast<std::size_t>(x)])];
                        x = up[static_cast<std::size_t>(x)];
                    }
                    return x;
                };
                auto unite = [&](int a, int b) {
                    a = find_root(a);
                    b = find_root(b);
                    if (a != b) up[static_cast<std::size_t>(b)] = a;
                };
                std::vector<int> first_pad_item(on_pads.size(), -1);
                for (std::size_t i = 0; i < items.size(); ++i) {
                    if (items[i].pad_slot < 0) continue;
                    const std::size_t ps = static_cast<std::size_t>(items[i].pad_slot);
                    if (first_pad_item[ps] < 0) first_pad_item[ps] = static_cast<int>(i);
                    else unite(first_pad_item[ps], static_cast<int>(i));
                }

                // 2D anisotropic spatial hash grid using kTouchTol and effective LayerSpan overlap so
                // both horizontal chains and vertically stacked segments sharing an X range run in O(N).
                double sum_dx = 0.0, sum_dy = 0.0;
                std::size_t small_cnt = 0;
                for (const auto& it : items) {
                    if (it.is_plane) continue;
                    sum_dx += std::max(0.0, it.bbox.x1 - it.bbox.x0);
                    sum_dy += std::max(0.0, it.bbox.y1 - it.bbox.y0);
                    ++small_cnt;
                }
                const double cell_x =
                    small_cnt ? std::clamp((sum_dx / static_cast<double>(small_cnt)) * 2.0, 250.0, 20000.0) : 1000.0;
                const double cell_y =
                    small_cnt ? std::clamp((sum_dy / static_cast<double>(small_cnt)) * 2.0, 250.0, 20000.0) : 1000.0;
                const double inv_cx = 1.0 / cell_x;
                const double inv_cy = 1.0 / cell_y;

                auto try_unite = [&](std::size_t i, std::size_t j) {
                    if (i == j) return;
                    const Item& a = items[i];
                    const Item& b = items[j];
                    if (a.bbox.x1 + kZeroGap < b.bbox.x0 || b.bbox.x1 + kZeroGap < a.bbox.x0 ||
                        a.bbox.y1 + kZeroGap < b.bbox.y0 || b.bbox.y1 + kZeroGap < a.bbox.y0)
                        return;
                    if (find_root(static_cast<int>(i)) == find_root(static_cast<int>(j))) return;
                    if (!spans_overlap(a.span, b.span)) return;
                    if (shapes_connect(a.shape, b.shape))
                        unite(static_cast<int>(i), static_cast<int>(j));
                };

                auto pack_cell = [](std::int64_t gx, std::int64_t gy) -> std::uint64_t {
                    const std::uint64_t ux = static_cast<std::uint32_t>(static_cast<std::int32_t>(gx));
                    const std::uint64_t uy = static_cast<std::uint32_t>(static_cast<std::int32_t>(gy));
                    return (ux << 32) | uy;
                };

                constexpr std::int64_t kMaxCellsPerItem = 64;
                grid_router::RouteMap<std::uint64_t, std::vector<std::size_t>> grid;
                grid.reserve(items.size() * 2);
                std::vector<std::size_t> large_items;
                for (std::size_t i = 0; i < items.size(); ++i) {
                    const Item& it = items[i];
                    if (it.is_plane) {
                        large_items.push_back(i);
                        continue;
                    }
                    const double fx0 = std::floor((it.bbox.x0 - detail::kTouchTol) * inv_cx);
                    const double fy0 = std::floor((it.bbox.y0 - detail::kTouchTol) * inv_cy);
                    const double fx1 = std::floor((it.bbox.x1 + detail::kTouchTol) * inv_cx);
                    const double fy1 = std::floor((it.bbox.y1 + detail::kTouchTol) * inv_cy);
                    const double span_cells = (fx1 - fx0 + 1.0) * (fy1 - fy0 + 1.0);
                    if (!std::isfinite(span_cells) || span_cells > static_cast<double>(kMaxCellsPerItem) ||
                        fx0 < -2e9 || fx1 > 2e9 || fy0 < -2e9 || fy1 > 2e9) {
                        large_items.push_back(i);
                        continue;
                    }
                    const auto gx0 = static_cast<std::int64_t>(fx0);
                    const auto gy0 = static_cast<std::int64_t>(fy0);
                    const auto gx1 = static_cast<std::int64_t>(fx1);
                    const auto gy1 = static_cast<std::int64_t>(fy1);
                    for (std::int64_t gx = gx0; gx <= gx1; ++gx) {
                        for (std::int64_t gy = gy0; gy <= gy1; ++gy) {
                            auto& bucket = grid[pack_cell(gx, gy)];
                            for (std::size_t prev : bucket) try_unite(prev, i);
                            bucket.push_back(i);
                        }
                    }
                }
                for (std::size_t li : large_items) {
                    for (std::size_t j = 0; j < items.size(); ++j) try_unite(li, j);
                }

                if (nr.fanout) {
                    std::unordered_set<int> plane_roots;
                    for (std::size_t i = 0; i < items.size(); ++i) {
                        if (items[i].is_plane) plane_roots.insert(find_root(static_cast<int>(i)));
                    }
                    for (std::size_t i = 0; i < on_pads.size(); ++i) {
                        const std::size_t k = on_pads[i];
                        if (!nr.fanout_pads.empty() &&
                            (k >= nr.fanout_pads.size() || nr.fanout_pads[k] == 0))
                            continue;
                        if (first_pad_item[i] < 0) continue;
                        if (plane_roots.count(find_root(first_pad_item[i]))) continue;
                        const Vec2 a = board.pads[static_cast<std::size_t>(bn.pads[k])].pos;
                        Vec2 target = a;
                        nearest_point_on_planes(plane_shapes, a, target);
                        snap.airlines.push_back({static_cast<int>(ni), a.x, a.y, target.x, target.y});
                    }
                } else {
                    island_airlines(board, ni, on_pads,
                                    [&](std::size_t i) { return find_root(first_pad_item[i]); }, snap);
                }
            }
        }
    }
    snap.vias = static_cast<int>(snap.vias_list.size());
    order_airlines(snap);
    if (opt.stage_hashes) res.stage_hashes.push_back(snapshot_hash(snap));
    if (opt.live_view) opt.live_view->publish(snap);
    if (clock) clock->resume();
}
}  // namespace

// Replace the fanout counts only after the router selects the final copper.
void RouteResult::set_net_counts(int net, int total, int routed, int existing) {
    auto& route = nets.at(static_cast<std::size_t>(net));
    connections += total - route.connections;
    connections_routed += routed - route.connections_routed;
    connections_existing += existing - route.connections_existing;
    nets_to_route += (total > 0) - (route.connections > 0);
    nets_complete += (total > 0 && total == routed) - (route.connections > 0 && route.complete());
    route.connections = total;
    route.connections_routed = routed;
    route.connections_existing = existing;
}

void detail::configure_live_clock(RouterOptions& opt) {
    if ((opt.live || opt.live_view) && opt.time_limit_s > 0.0 && !opt.profile_clock.target<LiveClock>())
        opt.profile_clock = LiveClock{opt.profile_clock};
}

RouteResult route_board(const Board& board, const RouterOptions& opt) {
    require_routing_input(board);
    if (opt.time_limit_s > 0.0 && (!opt.time_limit_start ||
        ((opt.live || opt.live_view) && !opt.profile_clock.target<LiveClock>()))) {
        RouterOptions timed_opt = opt;
        if (!timed_opt.time_limit_start) timed_opt.time_limit_start = detail::router_clock_now(opt);
        detail::configure_live_clock(timed_opt);
        return route_board(board, timed_opt);
    }
    if (!opt.protected_areas.empty()) {
        Board protected_board = board;
        apply_protected_areas(protected_board, opt.protected_areas);
        RouterOptions clean = opt;
        clean.protected_areas.clear();
        return route_board(protected_board, clean);
    }
    if (opt.live_events && (opt.portfolio > 1 || opt.parallel_astar || opt.time_limit_s > 0))
        throw std::invalid_argument("live events need one untimed route without parallel A*");
    if (opt.wave_capture) grid_router::check_wave_options(opt);
    if (!opt.initial_session.empty()) {
        throw std::invalid_argument(
            "RouterOptions::initial_session cannot be used with const Board route_board(): apply it to Board via "
            "apply_initial_session() or call route_board_with_session(Board&, const RouterOptions&) so resumed copper "
            "is preserved");
    }
    if (opt.max_expansions > 0 && (opt.threads != 1 || opt.portfolio > 1 || opt.speculate > 1)) {
        throw std::invalid_argument(
            "RouterOptions::max_expansions needs one routing thread (threads == 1, portfolio and speculate at 1): "
            "with more, where the run stops depends on timing");
    }
    if (opt.live && !opt.live_view) {
        const auto* clock = opt.profile_clock.target<LiveClock>();
        if (clock) clock->pause();
        LiveViewServer server;
        std::string err;
        if (!server.start(board, opt.live_port, &err))
            throw std::runtime_error("live viewer failed to start on 127.0.0.1:" + std::to_string(opt.live_port) + ": " + err);
        if (clock) clock->resume();
        if (opt.log) opt.log("Live viewer: " + server.url());
        RouterOptions live_opt = opt;
        live_opt.live = false;
        live_opt.live_view = &server;
        RouteResult res = route_board(board, live_opt);
        server.wait_for_final_delivery(600);
        return res;
    }
    if (opt.power_width_fallback) {
        RouteResult fb_res = route_with_power_width_fallback(board, opt);
        PowerLayerRouteGuard::check_output(board, opt, fb_res);
        if (opt.live_view || opt.stage_hashes) publish_final_live_snapshot(board, fb_res, opt);
        return fb_res;
    }
    RouteResult res = opt.portfolio > 1
                          ? detail::route_board_portfolio(board, opt)
                          : (opt.bus_lane_orders ? detail::route_board_bus_lane_orders(board, opt)
                                                 : detail::route_board_single(board, opt));
    if (opt.regional_stacks) detail::finish_regional_route(board, res, opt);
    PowerLayerRouteGuard::check_output(board, opt, res);
    if (opt.live_view || opt.stage_hashes) publish_final_live_snapshot(board, res, opt);
    return res;
}

RouteResult route_board_with_session(Board& board, const RouterOptions& opt, InitialSessionStats* stats_out) {
    require_routing_input(board);
    RouterOptions next = opt;
    if (next.time_limit_s > 0.0 && !next.time_limit_start) {
        next.time_limit_start = detail::router_clock_now(next);
    }
    std::vector<std::string> session_warnings;
    if (!opt.initial_session.empty()) {
        const SesData ses = read_ses_file(opt.initial_session);
        const InitialSessionStats st = apply_initial_session(board, ses, opt);
        for (const auto& w : st.warnings) {
            board.warnings.push_back("initial session: " + w);
            session_warnings.push_back("initial session: " + w);
            if (opt.log) opt.log("warning: initial session: " + w);
        }
        if (stats_out) *stats_out = st;
        next.initial_session.clear();
    } else if (stats_out) {
        *stats_out = InitialSessionStats{};
    }
    RouteResult res = route_board(board, next);
    for (auto& w : session_warnings) res.notes.push_back(std::move(w));
    return res;
}

SelfCheck self_check_long_steps(const Board& board, const RouterOptions& opt) {
    RouterOptions checked = opt;
    checked.self_check = true;
    grid_router::GridRouter r(board, detail::with_margin(checked), checked);
    return r.probe_long_steps();
}

}  // namespace kr

namespace kr {

#define KR_REPEATS_FIELDS(X)                                                                                  \
    X(failed) X(failed_expansions) X(repeat_failed) X(repeat_failed_expansions) X(repeat_found)                 \
    X(repeat_found_expansions) X(content_repeat_failed) X(content_repeat_failed_expansions)                     \
    X(content_repeat_found) X(content_repeat_found_expansions) X(corridor_failed) X(corridor_failed_expansions) \
    X(window_failed) X(window_failed_expansions) X(fallback_failed) X(fallback_failed_expansions)               \
    X(interior_failed) X(interior_fallback_found) X(interior_fallback_expansions) X(skipped_same) X(skipped_interior) \
    X(skipped_backward)

SearchRepeats& SearchRepeats::operator+=(const SearchRepeats& o) {
#define KR_ADD(f) f += o.f;
    KR_REPEATS_FIELDS(KR_ADD)
#undef KR_ADD
    return *this;
}

SearchRepeats& SearchRepeats::operator-=(const SearchRepeats& o) {
#define KR_SUB(f) f -= o.f;
    KR_REPEATS_FIELDS(KR_SUB)
#undef KR_SUB
    return *this;
}

bool SearchRepeats::operator==(const SearchRepeats& o) const {
    bool same = true;
#define KR_EQ(f) same = same && f == o.f;
    KR_REPEATS_FIELDS(KR_EQ)
#undef KR_EQ
    return same;
}

#undef KR_REPEATS_FIELDS

}  // namespace kr
