// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Unit tests for congestion-aware global routing (plan items 11 and 31).
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <sstream>
#include <string>
#include <vector>

#include "fixtures.hpp"
#include "global_router.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/router.hpp"
#include "kr/ses_writer.hpp"
#include "route_checks.hpp"

using namespace kr;
using kr::detail::GlobalGraph;
using kr::detail::GlobalNetInput;
using kr::detail::GlobalNetRoute;
using kr::detail::GlobalRouter;
using krtest::BoardSpec;
using krtest::make_dsn;

namespace {

GlobalGraph make_open_graph(int nl, int nx, int ny, float cap_edge, float cap_via) {
    GlobalGraph g;
    g.nl = nl;
    g.nx = nx;
    g.ny = ny;
    g.cell_step_x = 4;
    g.cell_step_y = 4;
    g.child_nx = nx * 4;
    g.child_ny = ny * 4;
    g.cell_um = 1000.0;
    g.via_cost = 2.0f;
    g.layer_h_cost.assign(static_cast<std::size_t>(nl), 1.0f);
    g.layer_v_cost.assign(static_cast<std::size_t>(nl), 1.0f);
    g.cap_x.assign(g.node_count(), -1.0f);
    g.cap_y.assign(g.node_count(), -1.0f);
    g.cap_v.assign(g.plane_cells(), cap_via);
    for (int l = 0; l < nl; ++l)
        for (int y = 0; y < ny; ++y)
            for (int x = 0; x < nx; ++x) {
                if (x + 1 < nx) g.cap_x[g.nidx(l, x, y)] = cap_edge;
                if (y + 1 < ny) g.cap_y[g.nidx(l, x, y)] = cap_edge;
            }
    return g;
}

std::string render_ses(const Board& b, const RouteResult& r) {
    std::ostringstream o;
    write_ses(o, b, r, "out.ses", "in.dsn");
    return o.str();
}

}  // namespace

TEST_CASE("global router: negotiates detours around a capacity bottleneck and replans on real load", "[global]") {
    GlobalGraph g = make_open_graph(1, 8, 5, 2.0f, 0.0f);
    // Vertical wall at x = 3->4: solid on rows 1 and 3, 1-track slot on row 2, 2-track bypass on rows 0 and 4.
    g.cap_x[g.nidx(0, 3, 1)] = -1.0f;
    g.cap_x[g.nidx(0, 3, 3)] = -1.0f;
    g.cap_x[g.nidx(0, 3, 2)] = 1.0f;

    GlobalRouter gr;
    gr.init(g);
    REQUIRE(gr.ready());

    auto make_net = [&](int id) {
        GlobalNetInput in;
        in.net_id = id;
        in.track_demand = 1.0f;
        in.allow_via = false;
        in.pad_cells = {{static_cast<int>(g.nidx(0, 0, 2))}, {static_cast<int>(g.nidx(0, 7, 2))}};
        in.pad_pos = {{0.0, 2000.0}, {7000.0, 2000.0}};
        return in;
    };
    std::vector<GlobalNetInput> nets = {make_net(0), make_net(1)};
    std::vector<int> order = {0, 1};
    const long long exp = gr.route_all(nets, order, 12);
    CHECK(exp > 0);
    CHECK(gr.total_overflow() == 0.0);

    const GlobalNetRoute* r0 = gr.route_of(0);
    const GlobalNetRoute* r1 = gr.route_of(1);
    REQUIRE(r0 != nullptr);
    REQUIRE(r1 != nullptr);
    REQUIRE(r0->pad_paths.size() == 2);
    REQUIRE(r1->pad_paths.size() == 2);
    CHECK_FALSE(r0->pad_paths[1].empty());
    CHECK_FALSE(r1->pad_paths[1].empty());
    // One net uses the middle slot (y=2), the other detours to row 0 or row 4.
    auto crosses_row = [&](const GlobalNetRoute& r, int row) {
        const int u = static_cast<int>(g.nidx(0, 3, row));
        const int v = static_cast<int>(g.nidx(0, 4, row));
        const auto& p = r.pad_paths[1];
        for (std::size_t k = 0; k + 1 < p.size(); ++k)
            if ((p[k] == u && p[k + 1] == v) || (p[k] == v && p[k + 1] == u)) return true;
        return false;
    };
    CHECK((crosses_row(*r0, 2) ^ crosses_row(*r1, 2)));
    CHECK((crosses_row(*r0, 0) || crosses_row(*r0, 4) || crosses_row(*r1, 0) || crosses_row(*r1, 4)));

    // Replan net 1 when fixed real-occupancy load fills both the middle slot and the top bypass:
    // net 1 must move to the bottom bypass (row 4) with zero overflow.
    std::vector<float> bx(g.node_count(), 0.0f), by(g.node_count(), 0.0f), bv(g.plane_cells(), 0.0f);
    bx[g.nidx(0, 3, 2)] = 1.0f;
    bx[g.nidx(0, 3, 0)] = 2.0f;
    const long long rexp = gr.replan(nets, {1}, bx, by, bv, 8);
    CHECK(rexp > 0);
    CHECK(gr.total_overflow() == 0.0);
    CHECK(crosses_row(*gr.route_of(1), 4));
}

TEST_CASE("global router: GlobalGraph::coarsen composes multi-level graphs and hands down lower cells", "[global]") {
    GlobalGraph g1 = make_open_graph(2, 8, 8, 1.5f, 2.0f);
    // Solid wall across y=0..1 at x=1->2 on layer 0; tight zero-cap across y=2..3 at x=1->2 on layer 0.
    g1.cap_x[g1.nidx(0, 1, 0)] = -1.0f;
    g1.cap_x[g1.nidx(0, 1, 1)] = -1.0f;
    g1.cap_x[g1.nidx(0, 1, 2)] = 0.0f;
    g1.cap_x[g1.nidx(0, 1, 3)] = 0.0f;

    GlobalGraph g2 = GlobalGraph::coarsen(g1, 2, 2);
    REQUIRE(g2.nl == 2);
    REQUIRE(g2.nx == 4);
    REQUIRE(g2.ny == 4);
    CHECK(g2.cell_step_x == 2);
    CHECK(g2.cell_step_y == 2);
    CHECK(g2.child_nx == 8);
    CHECK(g2.child_ny == 8);
    // Merged solid wall stays negative; merged zero-cap stays 0; open merged boundary sums 1.5 + 1.5 = 3.0.
    CHECK(g2.cap_x[g2.nidx(0, 0, 0)] < 0.0f);
    CHECK(g2.cap_x[g2.nidx(0, 0, 1)] == 0.0f);
    CHECK(g2.cap_x[g2.nidx(0, 0, 2)] == 3.0f);
    CHECK(g2.cap_y[g2.nidx(0, 0, 0)] == 3.0f);
    CHECK(g2.cap_v[g2.cidx(0, 0)] == 8.0f);

    // Run GlobalRouter directly on the coarsened graph and hand down lower-level cells to g1.
    GlobalRouter gr;
    gr.init(g2);
    GlobalNetInput in;
    in.net_id = 0;
    in.track_demand = 1.0f;
    in.via_demand = 1.0f;
    in.allow_via = true;
    in.pad_cells = {{static_cast<int>(g2.nidx(0, 0, 0))}, {static_cast<int>(g2.nidx(0, 3, 0))}};
    in.pad_pos = {{0.0, 0.0}, {6000.0, 0.0}};
    const long long exp = gr.route_all({in}, {0}, 4);
    CHECK(exp > 0);
    const GlobalNetRoute* r = gr.route_of(0);
    REQUIRE(r != nullptr);
    REQUIRE_FALSE(r->pad_paths[1].empty());

    std::vector<int> lower = GlobalRouter::lower_cells(g2, r->pad_paths[1], 1);
    REQUIRE_FALSE(lower.empty());
    CHECK(std::is_sorted(lower.begin(), lower.end()));
    CHECK(std::adjacent_find(lower.begin(), lower.end()) == lower.end());
    CHECK(lower.front() >= 0);
    CHECK(lower.back() < g1.nx * g1.ny);
    // Start (0,0) and end (6,0) lower-level cells are inside the handed-down corridor.
    CHECK(std::binary_search(lower.begin(), lower.end(), 0));
    CHECK(std::binary_search(lower.begin(), lower.end(), 6));
}

TEST_CASE("global router: congested_cells and adaptive corridor widening with corner smoothing", "[global]") {
    GlobalGraph g = make_open_graph(2, 6, 6, 1.0f, 1.0f);
    // Force overflow across x=2->3 on row 2 by routing two nets through a 1-track slot.
    for (int y = 0; y < 6; ++y) {
        if (y != 2) {
            g.cap_x[g.nidx(0, 2, y)] = -1.0f;
            g.cap_x[g.nidx(1, 2, y)] = -1.0f;
        }
    }
    g.cap_x[g.nidx(1, 2, 2)] = -1.0f;

    GlobalRouter gr;
    gr.init(g);
    auto make_net = [&](int id) {
        GlobalNetInput in;
        in.net_id = id;
        in.track_demand = 1.0f;
        in.via_demand = 1.0f;
        in.allow_via = true;
        in.pad_cells = {{static_cast<int>(g.nidx(0, 0, 2))}, {static_cast<int>(g.nidx(0, 5, 2))}};
        in.pad_pos = {{0.0, 2000.0}, {5000.0, 2000.0}};
        return in;
    };
    gr.route_all({make_net(0), make_net(1)}, {0, 1}, 4);
    CHECK(gr.total_overflow() >= 1.0 - 1e-4);

    const std::vector<uint8_t> hot = gr.congested_cells();
    REQUIRE(hot.size() == g.plane_cells());
    // Both sides of the overflowed boundary (2,2)-(3,2) must be marked congested; far cell (0,0) is cold.
    CHECK(hot[g.cidx(2, 2)] == 1);
    CHECK(hot[g.cidx(3, 2)] == 1);
    CHECK(hot[g.cidx(0, 0)] == 0);

    // L-shaped path on layer 0 through uncongested cells: (0,0) -> (1,0) -> (2,0) -> (2,1) -> (2,2) -> (2,3).
    // With all-zero congestion mask, interior trunk (1,0) stays radius 0, while 90-degree bend (2,0)
    // includes its inner corner cell (1,1), and endpoints widen by radius 1.
    const std::vector<uint8_t> cold(g.plane_cells(), 0);
    const std::vector<int> lpath = {
        static_cast<int>(g.nidx(0, 0, 0)), static_cast<int>(g.nidx(0, 1, 0)), static_cast<int>(g.nidx(0, 2, 0)),
        static_cast<int>(g.nidx(0, 2, 1)), static_cast<int>(g.nidx(0, 2, 2)), static_cast<int>(g.nidx(0, 2, 3)),
    };
    std::vector<uint32_t> mark(g.plane_cells(), 0);
    std::vector<uint64_t> lpref(g.plane_cells(), 0);
    uint64_t ch = 0, lh = 0;
    int win[4];
    const int n_adaptive = GlobalRouter::expand_corridor(g, lpath, 1, mark, 1, ch, lpref, lh, win, &cold);
    CHECK(n_adaptive > 0);
    CHECK(ch != 0);
    CHECK(lh != 0);
    // Inner 90-degree corner (1,1) is smoothed in, whereas outer flank (3,1) is left unmarked.
    CHECK(mark[g.cidx(1, 1)] == 1);
    CHECK(mark[g.cidx(3, 1)] == 0);
    // Marking (2,1) as congested widens it to include (3,1).
    std::vector<uint8_t> hot_mid = cold;
    hot_mid[g.cidx(2, 1)] = 1;
    uint64_t ch2 = 0, lh2 = 0;
    int win2[4];
    const int n_hot = GlobalRouter::expand_corridor(g, lpath, 1, mark, 2, ch2, lpref, lh2, win2, &hot_mid);
    CHECK(n_hot > n_adaptive);
    CHECK(mark[g.cidx(3, 1)] == 2);
}

TEST_CASE("global router: end-to-end routing is DRC-clean, connected, deterministic and reports stats", "[global]") {
    BoardSpec s;
    s.w = 24000;
    s.h = 14000;
    s.layers = 2;
    // Four parallel nets crossing a keepout wall with a narrow slot and a bypass above, forcing
    // congestion negotiation, layer separation, and replanning.
    for (int i = 0; i < 4; ++i) {
        const double y = 4500.0 + i * 1600.0;
        const std::string a = "L" + std::to_string(i);
        const std::string b = "R" + std::to_string(i);
        s.comps.push_back({"TP1", a, 3000.0, y});
        s.comps.push_back({"TP1", b, 21000.0, y});
        s.nets.push_back({"N" + std::to_string(i), {a + "-1", b + "-1"}});
    }
    // Keepout barrier on F.Cu across the middle, leaving a small gap and a top bypass.
    s.extra_structure =
        "    (keepout \"\" (polygon F.Cu 0 11500 500 12500 500 12500 5500 11500 5500))\n"
        "    (keepout \"\" (polygon F.Cu 0 11500 6600 12500 6600 12500 11500 11500 11500))\n";
    Board b = read_dsn(make_dsn(s));

    RouterOptions o;
    o.edge_clearance_um = 300;
    o.grid_um = 200;
    o.global_route = true;
    o.global_min_cells = 100;
    o.threads = 1;
    RouteResult r1 = route_board(b, o);

    CHECK(r1.connections == 4);
    CHECK(r1.connections_routed == 4);
    CHECK(r1.nets_dropped_by_verifier == 0);
    CHECK(verify_routes(b, r1, o).empty());
    for (std::size_t i = 0; i < b.nets.size(); ++i) CHECK(krtest::copper_connected(b, r1, static_cast<int>(i)));
    CHECK(r1.work.global_nodes > 0);
    CHECK(r1.work.global_expansions > 0);
    CHECK(r1.work.global_seconds >= 0.0);

    bool saw_global_phase = false;
    long long sum_exp = 0, sum_searches = 0;
    for (const auto& p : r1.phases) {
        if (p.name == "global route") saw_global_phase = true;
        sum_exp += p.expansions;
        sum_searches += p.searches;
    }
    CHECK(saw_global_phase);
    CHECK(sum_exp == r1.expansions);
    CHECK(sum_searches == r1.searches);

    // Determinism across thread counts: 1 vs 4 threads must produce identical session and work counts.
    o.threads = 4;
    RouteResult r4 = route_board(b, o);
    CHECK(render_ses(b, r1) == render_ses(b, r4));
    CHECK(r1.expansions == r4.expansions);
    CHECK(r1.work.global_nodes == r4.work.global_nodes);
    CHECK(r1.work.global_expansions == r4.work.global_expansions);

    // Small-board default threshold (global_min_cells = 0) skips global routing on tiny grids.
    RouterOptions o_def = o;
    o_def.global_min_cells = 0;
    RouteResult r_skip = route_board(b, o_def);
    CHECK(r_skip.work.global_nodes == 0);
    CHECK(r_skip.work.global_expansions == 0);

    o_def.global_route = false;
    o_def.global_min_cells = 100;
    const RouteResult plain = route_board(b, o_def);
    CHECK(render_ses(b, plain) == render_ses(b, r_skip));
    CHECK(plain.expansions == r_skip.expansions);
    CHECK(plain.work.global_nodes == 0);
}

TEST_CASE("global router: detailed fallback succeeds when a narrow corridor is blocked on the fine grid", "[global]") {
    // 1-layer board with a thin keepout fence that leaves only a far detour at the top; even if
    // the coarse route tries a tight boundary, detailed fallback must still complete the net.
    BoardSpec s;
    s.w = 24000;
    s.h = 14000;
    s.layers = 1;
    s.with_via = false;
    s.comps = {{"TP1", "A", 3000, 3000}, {"TP1", "B", 21000, 3000}};
    s.nets = {{"N0", {"A-1", "B-1"}}};
    s.extra_structure = "    (keepout \"\" (polygon F.Cu 0 11800 0 12200 0 12200 10500 11800 10500))\n";
    Board b = read_dsn(make_dsn(s));

    RouterOptions o;
    o.edge_clearance_um = 300;
    o.grid_um = 200;
    o.global_route = true;
    o.global_min_cells = 100;
    RouteResult r = route_board(b, o);
    CHECK(r.connections_routed == 1);
    CHECK(verify_routes(b, r, o).empty());
    CHECK(krtest::copper_connected(b, r, 0));
    CHECK(r.work.global_nodes > 0);
}

TEST_CASE("global router: honors cancellation predicate in route_all, replan and route_board (review)", "[global]") {
    GlobalGraph g = make_open_graph(1, 8, 5, 1.0f, 0.0f);
    GlobalRouter gr;
    gr.init(g);
    GlobalNetInput n0;
    n0.net_id = 0;
    n0.pad_cells = {{static_cast<int>(g.nidx(0, 0, 2))}, {static_cast<int>(g.nidx(0, 7, 2))}};
    n0.pad_pos = {{0.0, 2000.0}, {7000.0, 2000.0}};
    GlobalNetInput n1 = n0;
    n1.net_id = 1;
    std::vector<GlobalNetInput> nets = {n0, n1};
    // Immediate stop skips all coarse searches.
    CHECK(gr.route_all(nets, {0, 1}, 6, []() { return true; }) == 0);
    std::vector<float> bx(g.node_count(), 0.0f), by(g.node_count(), 0.0f), bv(g.plane_cells(), 0.0f);
    CHECK(gr.replan(nets, {1}, bx, by, bv, 4, []() { return true; }) == 0);
    // Stop right after the first net finishes: net 0 routes, net 1 is interrupted mid-pass.
    const long long partial_exp =
        gr.route_all(nets, {0, 1}, 6, [&]() { return gr.route_of(0) != nullptr && !gr.route_of(0)->all_cells.empty(); });
    CHECK(partial_exp > 0);
    REQUIRE(gr.route_of(0) != nullptr);
    CHECK_FALSE(gr.route_of(0)->all_cells.empty());
    REQUIRE(gr.route_of(1) != nullptr);
    CHECK(gr.route_of(1)->all_cells.empty());

    // End-to-end: an already-cancelled route_board performs zero global expansions.
    BoardSpec s;
    s.w = 24000;
    s.h = 14000;
    s.layers = 2;
    s.comps = {{"TP1", "A", 3000, 3000}, {"TP1", "B", 21000, 3000}};
    s.nets = {{"N0", {"A-1", "B-1"}}};
    Board b = read_dsn(make_dsn(s));
    RouterOptions o;
    o.edge_clearance_um = 300;
    o.grid_um = 200;
    o.global_route = true;
    o.global_min_cells = 100;
    o.cancel = []() { return true; };
    RouteResult r = route_board(b, o);
    CHECK(r.stopped_early);
    CHECK(r.work.global_expansions == 0);
    CHECK(r.expansions == 0);
}
