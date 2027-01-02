// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Plan item 1101: 2-layer/THT via minimization, via-in-SMD-pad elimination,
// free same-net THT pad-barrel layer transitions, and connected-trunk layer-flip cleanup.
#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "fixtures.hpp"
#include "route_checks.hpp"
#include "router_internal.hpp"
#include "kr/cli.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/router.hpp"
#include "kr/ses_writer.hpp"

using namespace kr;
using krtest::BoardSpec;
using krtest::copper_connected;
using krtest::make_dsn;

namespace {

std::string session_text(const Board& b, const RouteResult& r) {
    std::ostringstream os;
    write_ses(os, b, r, "item1101", "item1101.dsn");
    return os.str();
}

int total_vias(const RouteResult& r) {
    int v = 0;
    for (const auto& nr : r.nets) v += static_cast<int>(nr.vias.size());
    return v;
}

void expect_clean_and_connected(const Board& b, const RouteResult& r, const RouterOptions& o) {
    for (const auto& n : r.notes) UNSCOPED_INFO(n);
    CHECK(r.nets_dropped_by_verifier == 0);
    CHECK(r.connections_routed == r.connections);
    CHECK(verify_routes(b, r, o).empty());
    for (std::size_t i = 0; i < r.nets.size(); ++i) {
        if (r.nets[i].connections > 0 && r.nets[i].complete()) {
            INFO("net " << b.nets[i].name);
            CHECK(copper_connected(b, r, static_cast<int>(i)));
        }
    }
}

// Synthetic 2-layer reversible diode footprint board (models Redox Rev 1's dual SMD+PTH pads
// with overlapping F.Cu/B.Cu SMD pads bridged to an adjacent same-net PTH pad).
BoardSpec hybrid_smd_pth_board() {
    BoardSpec s;
    s.w = 32000;
    s.h = 20000;
    s.extra_library =
        "    (image HYBRID1\n"
        "      (pin SMDF 1 2300 0)\n"
        "      (pin SMDB 2 2300 0)\n"
        "      (pin BRF  3 1150 0)\n"
        "      (pin BRB  4 1150 0)\n"
        "      (pin Round[A]Pad_1600_um 5 0 0)\n"
        "    )\n"
        "    (padstack SMDF (shape (rect F.Cu -600 -600 600 600)) (attach off))\n"
        "    (padstack SMDB (shape (rect B.Cu -600 -600 600 600)) (attach off))\n"
        "    (padstack BRF  (shape (rect F.Cu -1250 -250 1250 250)) (attach off))\n"
        "    (padstack BRB  (shape (rect B.Cu -1250 -250 1250 250)) (attach off))\n";
    s.comps = {
        {"HYBRID1", "D1", 6000, 10000},
        {"TP1", "K1", 24000, 10000},
        {"TP1", "G1", 15000, 16000},
    };
    s.nets = {
        {"ROW0", {"D1-1", "D1-2", "D1-3", "D1-4", "D1-5", "K1-1"}},
        {"GND", {"G1-1"}},
    };
    return s;
}

}  // namespace

TEST_CASE("item1101: hybrid overlapping SMD+PTH pads produce zero vias_in_smd_pads and 1t==4t determinism",
          "[via][item1101]") {
    Board b = read_dsn(make_dsn(hybrid_smd_pth_board()));
    // Add GND copper pours on both F.Cu and B.Cu (like Redox Rev 1 with --keep-pours).
    const int gnd = b.net_index("GND");
    REQUIRE(gnd >= 0);
    for (int l = 0; l < 2; ++l) {
        Plane pl;
        pl.net = gnd;
        pl.layer = l;
        pl.outline = {{500, 500}, {31500, 500}, {31500, 19500}, {500, 19500}};
        b.planes.push_back(std::move(pl));
    }

    RouterOptions o1;
    o1.edge_clearance_um = 300;
    o1.skip_nets = {"GND"};
    o1.threads = 1;
    RouteResult r1 = route_board(b, o1);
    expect_clean_and_connected(b, r1, o1);
    CHECK(r1.audit.vias_in_smd_pads == 0);
    CHECK(total_vias(r1) == 0);

    RouterOptions o4 = o1;
    o4.threads = 4;
    RouteResult r4 = route_board(b, o4);
    expect_clean_and_connected(b, r4, o4);
    CHECK(r4.audit.vias_in_smd_pads == 0);
    CHECK(total_vias(r4) == 0);
    CHECK(session_text(b, r1) == session_text(b, r4));
}

TEST_CASE("item1101: --minimize-vias forbids via-in-SMD-pad on SMD-only boards unless --allow-partial-vias is set",
          "[via][item1101]") {
    BoardSpec s;
    s.w = 22000;
    s.h = 14000;
    s.extra_library =
        "    (image BIGSMD (pin BIGF 1 0 0))\n"
        "    (image BIGSMDB (pin BIGB 1 0 0))\n"
        "    (padstack BIGF (shape (rect F.Cu -1200 -1200 1200 1200)) (attach off))\n"
        "    (padstack BIGB (shape (rect B.Cu -1200 -1200 1200 1200)) (attach off))\n";
    // Same-net F.Cu and B.Cu big SMD pads separated laterally; without SMD-via guard a via can
    // land inside BIGF or BIGB.
    s.comps = {
        {"BIGSMD", "U1", 6000, 7000},
        {"BIGSMDB", "U2", 16000, 7000},
    };
    s.nets = {{"SIG", {"U1-1", "U2-1"}}};
    Board b = read_dsn(make_dsn(s));

    RouterOptions o;
    o.edge_clearance_um = 300;
    o.minimize_vias = true;
    o.threads = 2;
    RouteResult r = route_board(b, o);
    expect_clean_and_connected(b, r, o);
    CHECK(r.audit.vias_in_smd_pads == 0);
    CHECK(total_vias(r) == 1);
}

TEST_CASE("item1101: free same-net THT pad-barrel layer transition routes SMD(F.Cu) to SMD(B.Cu) with zero vias",
          "[via][item1101]") {
    BoardSpec s;
    s.w = 26000;
    s.h = 16000;
    s.extra_library =
        "    (image SMDB1 (pin SMDB 1 0 0))\n"
        "    (padstack SMDB (shape (rect B.Cu -500 -350 500 350)) (attach off))\n";
    // Net SIG connects:
    //   U1-1 (F.Cu SMD at x=5000, y=8000)
    //   T1-1 (PTH at x=13000, y=8000)
    //   U2-1 (B.Cu SMD at x=21000, y=8000)
    // Keepout walls force U1->T1 on F.Cu and T1->U2 on B.Cu. With PinOrder::Farthest, U1->U2 is
    // routed BEFORE T1 joins the tree, so A* must transition F.Cu -> B.Cu for free through T1!
    s.comps = {
        {"SMD1", "U1", 5000, 8000},
        {"TP1", "T1", 13000, 8000},
        {"SMDB1", "U2", 21000, 8000},
    };
    s.nets = {{"SIG", {"U1-1", "T1-1", "U2-1"}}};
    s.extra_structure =
        "    (keepout \"\" (polygon B.Cu 0  8000 500 9500 500 9500 15500 8000 15500))\n"
        "    (keepout \"\" (polygon F.Cu 0 16500 500 18000 500 18000 15500 16500 15500))\n";

    Board b = read_dsn(make_dsn(s));
    RouterOptions o;
    o.edge_clearance_um = 300;
    o.minimize_vias = true;
    o.pin_order = PinOrder::Farthest;
    o.threads = 1;
    RouteResult r = route_board(b, o);
    expect_clean_and_connected(b, r, o);
    CHECK(total_vias(r) == 0);
    CHECK(r.audit.vias_in_smd_pads == 0);
}

namespace kr::grid_router {
struct ViaMinimizationTest {
    static bool prepare(GridRouter& gr, RouteResult& res) { return gr.prepare(res); }
    static int to_cx(const GridRouter& gr, double x) { return gr.to_cx(x); }
    static int to_cy(const GridRouter& gr, double y) { return gr.to_cy(y); }
    static int idx(const GridRouter& gr, int l, int x, int y) { return static_cast<int>(gr.idx(l, x, y)); }
    static void set_conn(GridRouter& gr, int net, Conn c) {
        auto& st = gr.states_[static_cast<std::size_t>(net)];
        st.junctions = {c.nodes.front(), c.nodes.back()};
        st.conns = {std::move(c)};
        st.connections = 1;
        st.routed = 1;
    }
    static const std::vector<Conn>& conns_of(const GridRouter& gr, int net) {
        return gr.states_[static_cast<std::size_t>(net)].conns;
    }
    static void stamp(GridRouter& gr, int net) { gr.stamp_net(net, +1); }
    static void clear_conflicts(GridRouter& gr, std::size_t n) { gr.net_conflicts_.assign(n, 0); }
    static void protect_net(GridRouter& gr, const std::string& name) { gr.opt_.protected_nets.push_back(name); }
    static int vias_of(const GridRouter& gr, int net) { return gr.via_len(net).first; }
    static int flip(GridRouter& gr, RouteResult& res, const std::vector<int>& order, long long lim) {
        return gr.flip_connected_trunks(res, order, lim);
    }
    static void export_res(GridRouter& gr, RouteResult& res) {
        gr.export_result(res);
        res.connections_routed = 0;
        for (const auto& nr : res.nets) res.connections_routed += nr.connections_routed;
    }
};
}  // namespace kr::grid_router

TEST_CASE("item1101: connected-trunk layer-flip eliminates paired vias, swaps crossing blockers, and respects guards",
          "[via][item1101]") {
    using kr::grid_router::Conn;
    using kr::grid_router::GridRouter;
    using T = kr::grid_router::ViaMinimizationTest;

    SECTION("unobstructed paired-via B.Cu trunk flips to F.Cu eliminating both endpoint vias") {
        BoardSpec s;
        s.w = 24000;
        s.h = 14000;
        s.comps = {{"SMD1", "A1", 4000, 7000}, {"SMD1", "A2", 20000, 7000}};
        s.nets = {{"A", {"A1-1", "A2-1"}}};
        Board b = read_dsn(make_dsn(s));
        RouterOptions o;
        o.edge_clearance_um = 300;
        o.grid_um = 250;
        o.minimize_vias = true;
        o.threads = 1;

        GridRouter gr(b, detail::with_margin(o), o);
        RouteResult res;
        REQUIRE(T::prepare(gr, res));
        const int a = b.net_index("A");
        REQUIRE(a >= 0);

        // Manually construct a legal 2-via path: F.Cu -> VIA1 -> B.Cu trunk -> VIA2 -> F.Cu.
        const int x0 = T::to_cx(gr, 4000), x1 = T::to_cx(gr, 8000), x2 = T::to_cx(gr, 16000), x3 = T::to_cx(gr, 20000);
        const int y = T::to_cy(gr, 7000);
        Conn c;
        for (int x = x0; x <= x1; ++x) c.nodes.push_back(T::idx(gr, 0, x, y));
        for (int x = x1; x <= x2; ++x) c.nodes.push_back(T::idx(gr, 1, x, y));
        for (int x = x2; x <= x3; ++x) c.nodes.push_back(T::idx(gr, 0, x, y));
        c.narrow.assign(c.nodes.size(), 0);
        T::set_conn(gr, a, std::move(c));
        T::stamp(gr, a);
        T::clear_conflicts(gr, b.nets.size());
        REQUIRE(T::vias_of(gr, a) == 2);

        const int removed = T::flip(gr, res, {a}, 100000);
        CHECK(removed == 2);
        CHECK(T::vias_of(gr, a) == 0);
        T::export_res(gr, res);
        res.connections_routed = res.nets[static_cast<std::size_t>(a)].connections_routed;
        expect_clean_and_connected(b, res, o);
    }

    SECTION("crossing PTH blocker swaps layer to eliminate via, and protected_nets blocks the flip") {
        BoardSpec s;
        s.w = 24000;
        s.h = 24000;
        // A1 is F.Cu SMD so A's left F.Cu trunk cannot flip; ONLY A's right B.Cu trunk (axm..ax1)
        // can flip to F.Cu, forcing Case 2a to flip crossing PTH blocker B from F.Cu to B.Cu.
        s.comps = {
            {"SMD1", "A1", 4000, 12000}, {"TP1", "A2", 20000, 12000},
            {"TP1", "B1", 12000, 4000}, {"TP1", "B2", 12000, 20000},
        };
        s.nets = {
            {"A", {"A1-1", "A2-1"}},
            {"B", {"B1-1", "B2-1"}},
        };
        Board b = read_dsn(make_dsn(s));

        auto build_crossing_state = [&](GridRouter& gr, RouteResult& res) {
            REQUIRE(T::prepare(gr, res));
            const int a = b.net_index("A");
            const int bn = b.net_index("B");
            REQUIRE(a >= 0);
            REQUIRE(bn >= 0);
            const int ax0 = T::to_cx(gr, 4000), axm = T::to_cx(gr, 8000), ax1 = T::to_cx(gr, 20000), ay = T::to_cy(gr, 12000);
            const int bx = T::to_cx(gr, 12000), by0 = T::to_cy(gr, 4000), by1 = T::to_cy(gr, 20000);
            // Net A: F.Cu (4000..8000) -> VIA -> B.Cu (8000..20000).
            Conn ca;
            for (int x = ax0; x <= axm; ++x) ca.nodes.push_back(T::idx(gr, 0, x, ay));
            for (int x = axm; x <= ax1; ++x) ca.nodes.push_back(T::idx(gr, 1, x, ay));
            ca.narrow.assign(ca.nodes.size(), 0);
            T::set_conn(gr, a, std::move(ca));
            // Net B: straight F.Cu vertical line crossing A's B.Cu stretch at (12000, 12000).
            Conn cb;
            for (int y = by0; y <= by1; ++y) cb.nodes.push_back(T::idx(gr, 0, bx, y));
            cb.narrow.assign(cb.nodes.size(), 0);
            T::set_conn(gr, bn, std::move(cb));
            T::stamp(gr, a);
            T::stamp(gr, bn);
            T::clear_conflicts(gr, b.nets.size());
            REQUIRE(T::vias_of(gr, a) == 1);
            REQUIRE(T::vias_of(gr, bn) == 0);
        };

        // Unprotected: flipping A's B.Cu trunk to F.Cu triggers B's F.Cu -> B.Cu layer swap (1 -> 0 vias).
        {
            RouterOptions o;
            o.edge_clearance_um = 300;
            o.grid_um = 250;
            o.minimize_vias = true;
            o.threads = 1;
            GridRouter gr(b, detail::with_margin(o), o);
            RouteResult res;
            build_crossing_state(gr, res);
            const int a = b.net_index("A"), bn = b.net_index("B");
            const int removed = T::flip(gr, res, {a, bn}, 100000);
            CHECK(removed == 1);
            CHECK(T::vias_of(gr, a) + T::vias_of(gr, bn) == 0);
            T::export_res(gr, res);
            expect_clean_and_connected(b, res, o);
        }

        // Protected blocker B: flip must refuse to disturb protected net B.
        {
            RouterOptions o;
            o.edge_clearance_um = 300;
            o.grid_um = 250;
            o.minimize_vias = true;
            o.threads = 1;
            GridRouter gr(b, detail::with_margin(o), o);
            RouteResult res;
            build_crossing_state(gr, res);
            T::protect_net(gr, "B");
            const int a = b.net_index("A"), bn = b.net_index("B");
            const auto b_before = T::conns_of(gr, bn);
            const int removed = T::flip(gr, res, {a, bn}, 100000);
            CHECK(T::conns_of(gr, bn) == b_before);
            CHECK(removed == 0);
            T::export_res(gr, res);
            expect_clean_and_connected(b, res, o);
        }
    }

    SECTION("crossing SMD blocker is rerouted around flipped trunk when in-place flip is impossible") {
        BoardSpec s;
        s.w = 24000;
        s.h = 24000;
        // A1 and A2 are F.Cu SMD pads so ONLY A's middle B.Cu bridge can flip to F.Cu,
        // forcing Case 2b bounded A* reroute of crossing F.Cu-only SMD blocker B.
        s.comps = {
            {"SMD1", "A1", 6000, 12000}, {"SMD1", "A2", 18000, 12000},
            {"SMD1", "B1", 12000, 6000}, {"SMD1", "B2", 12000, 18000},
        };
        s.nets = {
            {"A", {"A1-1", "A2-1"}},
            {"B", {"B1-1", "B2-1"}},
        };
        Board b = read_dsn(make_dsn(s));
        RouterOptions o;
        o.edge_clearance_um = 300;
        o.grid_um = 250;
        o.minimize_vias = true;
        o.threads = 1;

        GridRouter gr(b, detail::with_margin(o), o);
        RouteResult res;
        REQUIRE(T::prepare(gr, res));
        const int a = b.net_index("A"), bn = b.net_index("B");
        const int ax0 = T::to_cx(gr, 6000), ax1 = T::to_cx(gr, 10000), ax2 = T::to_cx(gr, 14000), ax3 = T::to_cx(gr, 18000);
        const int ay = T::to_cy(gr, 12000);
        const int bx = T::to_cx(gr, 12000), by0 = T::to_cy(gr, 6000), by1 = T::to_cy(gr, 18000);
        // Net A: 2-via bridge F.Cu -> VIA -> B.Cu -> VIA -> F.Cu crossing under B on B.Cu.
        Conn ca;
        for (int x = ax0; x <= ax1; ++x) ca.nodes.push_back(T::idx(gr, 0, x, ay));
        for (int x = ax1; x <= ax2; ++x) ca.nodes.push_back(T::idx(gr, 1, x, ay));
        for (int x = ax2; x <= ax3; ++x) ca.nodes.push_back(T::idx(gr, 0, x, ay));
        ca.narrow.assign(ca.nodes.size(), 0);
        T::set_conn(gr, a, std::move(ca));
        // Net B (SMD on F.Cu only): crosses A's B.Cu bridge at (12000, 12000) on F.Cu.
        Conn cb;
        for (int y = by0; y <= by1; ++y) cb.nodes.push_back(T::idx(gr, 0, bx, y));
        cb.narrow.assign(cb.nodes.size(), 0);
        T::set_conn(gr, bn, std::move(cb));
        T::stamp(gr, a);
        T::stamp(gr, bn);
        T::clear_conflicts(gr, b.nets.size());
        REQUIRE(T::vias_of(gr, a) == 2);

        const int removed = T::flip(gr, res, {a, bn}, 200000);
        CHECK(removed == 2);
        CHECK(T::vias_of(gr, a) + T::vias_of(gr, bn) == 0);
        T::export_res(gr, res);
        expect_clean_and_connected(b, res, o);
    }

    SECTION("SMD-anchored trunk refuses to flip to opposite layer") {
        BoardSpec s;
        s.w = 22000;
        s.h = 14000;
        s.comps = {{"SMD1", "U1", 4000, 7000}, {"TP1", "P1", 18000, 7000}};
        s.nets = {{"S", {"U1-1", "P1-1"}}};
        Board b = read_dsn(make_dsn(s));
        RouterOptions o;
        o.edge_clearance_um = 300;
        o.grid_um = 250;
        o.minimize_vias = true;
        o.threads = 1;

        GridRouter gr(b, detail::with_margin(o), o);
        RouteResult res;
        REQUIRE(T::prepare(gr, res));
        const int sn = b.net_index("S");
        const int x0 = T::to_cx(gr, 4000), xm = T::to_cx(gr, 11000), x1 = T::to_cx(gr, 18000), y = T::to_cy(gr, 7000);
        Conn c;
        for (int x = x0; x <= xm; ++x) c.nodes.push_back(T::idx(gr, 0, x, y));
        for (int x = xm; x <= x1; ++x) c.nodes.push_back(T::idx(gr, 1, x, y));
        c.narrow.assign(c.nodes.size(), 0);
        T::set_conn(gr, sn, std::move(c));
        T::stamp(gr, sn);
        T::clear_conflicts(gr, b.nets.size());

        // The B.Cu trunk (xm..x1) is PTH-anchored on P1, so IT flips to F.Cu (1 -> 0 vias),
        // while the F.Cu trunk (x0..xm) anchored on SMD U1 stays on F.Cu!
        const int removed = T::flip(gr, res, {sn}, 100000);
        CHECK(removed == 1);
        CHECK(T::vias_of(gr, sn) == 0);
        T::export_res(gr, res);
        expect_clean_and_connected(b, res, o);
    }

    SECTION("target-layer keepout and unresolvable crossing blocker roll back cleanly") {
        BoardSpec s;
        s.w = 24000;
        s.h = 20000;
        s.comps = {
            {"SMD1", "A1", 4000, 10000}, {"SMD1", "A2", 20000, 10000},
            {"SMD1", "B1", 12000, 4000}, {"SMD1", "B2", 12000, 16000},
        };
        s.nets = {
            {"A", {"A1-1", "A2-1"}},
            {"B", {"B1-1", "B2-1"}},
        };
        // Wall on F.Cu at x=2000..3500 and x=20500..22000 AND full-width B.Cu keepout around B1/B2
        // leaves B with no 0-via F.Cu detour around A when A's middle bridge flips to F.Cu.
        s.extra_structure =
            "    (keepout \"\" (polygon F.Cu 0 0 9000 3000 9000 3000 11000 0 11000))\n"
            "    (keepout \"\" (polygon F.Cu 0 21000 9000 24000 9000 24000 11000 21000 11000))\n";
        Board b = read_dsn(make_dsn(s));
        // Add a foreign GND plane on both layers to verify all-layers pour check in flip_connected_trunks.
        for (int l = 0; l < 2; ++l) {
            Plane pl;
            pl.net = -1;
            pl.layer = l;
            pl.outline = {{500, 500}, {23500, 500}, {23500, 19500}, {500, 19500}};
            b.planes.push_back(std::move(pl));
        }
        RouterOptions o;
        o.edge_clearance_um = 300;
        o.grid_um = 250;
        o.minimize_vias = true;
        o.threads = 1;

        GridRouter gr(b, detail::with_margin(o), o);
        RouteResult res;
        REQUIRE(T::prepare(gr, res));
        const int a = b.net_index("A"), bn = b.net_index("B");
        const int ax0 = T::to_cx(gr, 4000), ax1 = T::to_cx(gr, 9000), ax2 = T::to_cx(gr, 15000), ax3 = T::to_cx(gr, 20000);
        const int ay = T::to_cy(gr, 10000);
        const int bx = T::to_cx(gr, 12000), by0 = T::to_cy(gr, 4000), by1 = T::to_cy(gr, 16000);
        Conn ca;
        for (int x = ax0; x <= ax1; ++x) ca.nodes.push_back(T::idx(gr, 0, x, ay));
        for (int x = ax1; x <= ax2; ++x) ca.nodes.push_back(T::idx(gr, 1, x, ay));
        for (int x = ax2; x <= ax3; ++x) ca.nodes.push_back(T::idx(gr, 0, x, ay));
        ca.narrow.assign(ca.nodes.size(), 0);
        T::set_conn(gr, a, std::move(ca));
        Conn cb;
        for (int y = by0; y <= by1; ++y) cb.nodes.push_back(T::idx(gr, 0, bx, y));
        cb.narrow.assign(cb.nodes.size(), 0);
        T::set_conn(gr, bn, std::move(cb));
        T::stamp(gr, a);
        T::stamp(gr, bn);
        T::clear_conflicts(gr, b.nets.size());

        const int removed = T::flip(gr, res, {a, bn}, 200000);
        CHECK(removed == 0);
        CHECK(T::vias_of(gr, a) == 2);
        CHECK(T::vias_of(gr, bn) == 0);
        T::export_res(gr, res);
        expect_clean_and_connected(b, res, o);
    }
}

TEST_CASE("item1101: 2-layer zero-via-first prefers unobstructed single-layer detour and CLI parses --minimize-vias",
          "[via][item1101]") {
    BoardSpec s;
    s.w = 34000;
    s.h = 20000;
    s.comps = {{"TP1", "P1", 5000, 10000}, {"TP1", "P2", 29000, 10000}};
    s.nets = {{"N1", {"P1-1", "P2-1"}}};
    // Wall blocking F.Cu directly, while B.Cu is wide open.
    s.extra_structure = "    (keepout \"\" (polygon F.Cu 0  15000 3000 19000 3000 19000 17000 15000 17000))\n";
    Board b = read_dsn(make_dsn(s));

    RouterOptions o;
    o.edge_clearance_um = 300;
    o.minimize_vias = true;
    o.threads = 1;
    RouteResult r1 = route_board(b, o);
    expect_clean_and_connected(b, r1, o);
    CHECK(total_vias(r1) == 0);
    CHECK(r1.audit.vias_in_smd_pads == 0);

    o.threads = 4;
    RouteResult r4 = route_board(b, o);
    expect_clean_and_connected(b, r4, o);
    CHECK(session_text(b, r1) == session_text(b, r4));

    // Verify CLI parses --minimize-vias cleanly (help & real route execution).
    {
        std::ostringstream out, err;
        const int rc = run_cli({"--help"}, out, err);
        CHECK(rc == 0);
        CHECK(out.str().find("--minimize-vias") != std::string::npos);
    }
    {
        const auto dir = std::filesystem::temp_directory_path() / "kr_item1101_cli";
        std::filesystem::create_directories(dir);
        const auto dsn_path = dir / "mini.dsn";
        const auto ses_path = dir / "mini.ses";
        {
            std::ofstream f(dsn_path);
            f << make_dsn(s);
        }
        std::ostringstream out, err;
        const int rc = run_cli({"--input", dsn_path.string(), "--output", ses_path.string(), "--minimize-vias",
                                "--threads", "1", "--edge-clearance-um", "300"},
                               out, err);
        CHECK(rc == 0);
        CHECK(std::filesystem::exists(ses_path));
        std::filesystem::remove_all(dir);
    }
}

TEST_CASE("item1101: sequential cleanup, zero-via-first hard pass, all-layers pours, and explain with THT bridge",
          "[via][item1101]") {
    // Multi-pin 2-layer board with GND pours on both layers and crossing nets so cleanup
    // (sequential --no-wide-batch), try_zero_via (both forward and backward), and
    // all-layers foreign_pour_mask unlocking all execute cleanly.
    BoardSpec s;
    s.w = 34000;
    s.h = 24000;
    s.extra_library =
        "    (image SMDB1 (pin SMDB 1 0 0))\n"
        "    (padstack SMDB (shape (rect B.Cu -500 -350 500 350)) (attach off))\n";
    s.comps = {
        {"SMD1", "A1", 4000, 12000},  {"TP1", "A2", 14000, 12000}, {"SMDB1", "A3", 28000, 12000},
        {"SMD1", "B1", 9000, 4000},   {"SMD1", "B2", 9000, 20000},
        {"TP1", "C1", 21000, 4000},   {"TP1", "C2", 21000, 20000},
        {"TP1", "G1", 30000, 20000},
    };
    s.nets = {
        {"A", {"A1-1", "A2-1", "A3-1"}},
        {"B", {"B1-1", "B2-1"}},
        {"C", {"C1-1", "C2-1"}},
        {"GND", {"G1-1"}},
    };
    Board b = read_dsn(make_dsn(s));
    const int gnd = b.net_index("GND");
    REQUIRE(gnd >= 0);
    for (int l = 0; l < 2; ++l) {
        Plane pl;
        pl.net = gnd;
        pl.layer = l;
        pl.outline = {{500, 500}, {33500, 500}, {33500, 23500}, {500, 23500}};
        b.planes.push_back(std::move(pl));
    }

    RouterOptions o;
    o.edge_clearance_um = 300;
    o.skip_nets = {"GND"};
    o.minimize_vias = true;
    o.wide_batch = false;
    o.pin_order = PinOrder::Farthest;
    o.threads = 1;
    RouteResult r = route_board(b, o);
    expect_clean_and_connected(b, r, o);
    CHECK(r.audit.vias_in_smd_pads == 0);
    CHECK(total_vias(r) == 0);

    // Also test explain_unrouted when a net with a free THT bridge is blocked by another net's
    // copper so explain_unrouted's sharing search builds a diagnostic path through the THT bridge.
    BoardSpec u;
    u.w = 24000;
    u.h = 14000;
    u.extra_library =
        "    (image SMDB1 (pin SMDB 1 0 0))\n"
        "    (padstack SMDB (shape (rect B.Cu -500 -350 500 350)) (attach off))\n";
    u.comps = {
        {"SMD1", "U1", 4000, 7000},
        {"TP1", "T1", 10000, 7000},
        {"SMDB1", "U2", 18000, 7000},
    };
    u.nets = {{"SIG", {"U1-1", "T1-1", "U2-1"}}, {"BLK", {}}};
    Board bu = read_dsn(make_dsn(u));
    const int blk_idx = bu.net_index("BLK");
    REQUIRE(blk_idx >= 0);
    // Fixed wires of net BLK on both F.Cu and B.Cu forming a vertical barrier at x=14000:
    // legal routing cannot cross BLK, but explain_unrouted's sharing search can.
    for (int l = 0; l < 2; ++l) {
        FixedWire fw;
        fw.net = blk_idx;
        fw.layer = l;
        fw.width = 400;
        fw.pts = {{14000, 500}, {14000, 13500}};
        bu.fixed_wires.push_back(std::move(fw));
    }
    RouterOptions ou;
    ou.edge_clearance_um = 300;
    ou.minimize_vias = true;
    ou.explain_unrouted = true;
    ou.threads = 1;
    RouteResult ru = route_board(bu, ou);
    CHECK(ru.connections_routed < ru.connections);
    const int sig_idx = bu.net_index("SIG");
    REQUIRE(sig_idx >= 0);
    CHECK(!ru.nets[static_cast<std::size_t>(sig_idx)].explain.empty());
    CHECK(verify_routes(bu, ru, ou).empty());
}
