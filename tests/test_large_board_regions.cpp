// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Plan item 231: small copies of the four large-board regions that KiCad rejected. The DSN files
// come from tests/python/large_board_regions.py.
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <sstream>
#include <string>
#include <tuple>
#include <vector>

#include "kr/board.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/router.hpp"
#include "kr/ses_writer.hpp"
#include "region_oracle.hpp"
#include "route_checks.hpp"
#include "router_internal.hpp"

using namespace kr;

namespace {

Board region(const std::string& name) {
    return read_dsn(read_file(std::string(KR_SOURCE_DIR) + "/tests/fixtures/large_board_regions/" + name + ".dsn"));
}

RouterOptions region_options(double hole_clearance, double hole_to_hole, double edge, int threads) {
    RouterOptions opt;
    opt.hole_clearance_um = hole_clearance;
    opt.hole_to_hole_um = hole_to_hole;
    opt.edge_clearance_um = edge;
    opt.grid_um = 50;
    opt.threads = threads;
    return opt;
}

std::string session(const Board& b, const RouteResult& r) {
    std::ostringstream os;
    write_ses(os, b, r, "region.ses", "region.dsn");
    return os.str();
}

// Smallest gap from the new copper of every net but `own` to a shape on `layer` (-1 = all layers).
double gap(const Board& b, const RouteResult& r, const Shape& shape, int layer, int own) {
    double best = std::numeric_limits<double>::infinity();
    for (std::size_t ni = 0; ni < r.nets.size(); ++ni) {
        if (static_cast<int>(ni) == own) continue;
        for (const auto& w : r.nets[ni].wires)
            for (std::size_t k = 0; k + 1 < w.pts.size(); ++k)
                if (layer < 0 || w.layer == layer)
                    best = std::min(best, dist_shape_shape(Shape::capsule(w.pts[k], w.pts[k + 1], w.width / 2), shape));
        for (const auto& v : r.nets[ni].vias)
            best = std::min(best, dist_shape_shape(Shape::circle(v.pos, b.vias[static_cast<std::size_t>(v.padstack)].diameter / 2),
                                                   shape));
    }
    return best;
}

// Route at one and four threads. The sessions must be equal, and each complete net one piece of copper.
RouteResult route_region(const Board& b, RouterOptions opt) {
    opt.threads = 1;
    RouteResult r = route_board(b, opt);
    CHECK(verify_routes(b, r, opt).empty());
    for (std::size_t ni = 0; ni < b.nets.size(); ++ni)
        if (r.nets[ni].connections > 0 && r.nets[ni].complete()) {
            CAPTURE(b.nets[ni].name);
            CHECK(krtest::copper_connected(b, r, static_cast<int>(ni)));
        }
    opt.threads = 4;
    CHECK(session(b, route_board(b, opt)) == session(b, r));
    return r;
}

// Wire ends that touch no pad, no via and no other wire of their net.
int free_ends(const Board& b, const NetRoute& route, int net) {
    int count = 0;
    for (std::size_t wi = 0; wi < route.wires.size(); ++wi) {
        const RoutedWire& w = route.wires[wi];
        for (const Vec2 end : {w.pts.front(), w.pts.back()}) {
            const Shape tip = Shape::circle(end, w.width / 2);
            bool held = false;
            for (int pi : b.nets[static_cast<std::size_t>(net)].pads)
                for (const auto& cs : b.pads[static_cast<std::size_t>(pi)].copper)
                    held |= (cs.layer < 0 || cs.layer == w.layer) && dist_shape_shape(tip, cs.shape) <= 1e-6;
            for (const auto& v : route.vias)
                held |= norm(v.pos - end) <= b.vias[static_cast<std::size_t>(v.padstack)].diameter / 2;
            for (std::size_t oi = 0; oi < route.wires.size(); ++oi) {
                const RoutedWire& o = route.wires[oi];
                for (std::size_t k = 0; oi != wi && o.layer == w.layer && k + 1 < o.pts.size(); ++k)
                    held |= dist_shape_shape(tip, Shape::capsule(o.pts[k], o.pts[k + 1], o.width / 2)) <= 1e-6;
            }
            count += held ? 0 : 1;
        }
    }
    return count;
}

}  // namespace

TEST_CASE("Large-board regions: a track keeps the hole clearance of a pad with a thin land", "[large_regions][hole]") {
    // Jetson J2 has a 3.05 mm land on a 3 mm hole. The land of LPDDR4 J1 is as large as its hole.
    for (const auto& [name, net, hole, edge] : {std::tuple{"jetson-j2", "Net-(D65-C)", 220., 400.},
                                               {"lpddr4-j1", "Net-(J1-SHIELD)", 250., 50.}}) {
        CAPTURE(name);
        Board b = region(name);
        REQUIRE(b.pad_clearances.size() == 2);
        const auto holes = b.pad_clearances;
        for (const auto& pad : holes) {
            CHECK(pad.floor == hole);
            CHECK(pad.copper.empty());
            REQUIRE(pad.holes.size() == 1);
        }
        const RouterOptions opt = region_options(hole, 250, edge, 1);
        auto nearest = [&](const RouteResult& r) {
            return std::min(gap(b, r, holes[0].holes[0], -1, -1), gap(b, r, holes[1].holes[0], -1, -1));
        };
        const RouteResult r = route_region(b, opt);
        CHECK(r.nets[static_cast<std::size_t>(b.net_index(net))].complete());
        CHECK(nearest(r) >= hole - 0.1);

        // Without the hole the shortest path is legal for the router and too close for KiCad.
        b.pad_clearances.clear();
        const RouteResult old = route_board(b, opt);
        CHECK(verify_routes(b, old, opt).empty());
        CHECK(nearest(old) < hole - 0.1);
        b.pad_clearances = holes;
        CHECK_FALSE(verify_routes(b, old, opt).empty());
    }
}

TEST_CASE("Large-board regions: copper of another net stays out of a pad's mask opening", "[large_regions][mask]") {
    // PolarFire Y5 has a 0.102 mm mask expansion. The copper clearance is 0.09 mm.
    Board b = region("polarfire-y5");
    const auto openings = b.keepouts;
    REQUIRE(openings.size() == 4);
    for (const auto& ko : openings) {
        CHECK(ko.kind == Keepout::Kind::Mask);
        CHECK(ko.clearance == 102);
        CHECK(ko.allowed_net >= 0);
        CHECK_FALSE(ko.claimable);
    }
    const RouterOptions opt = region_options(190, 254, 300, 1);
    auto nearest = [&](const RouteResult& r) {
        double best = std::numeric_limits<double>::infinity();
        for (const auto& ko : openings) best = std::min(best, gap(b, r, ko.shape, ko.layer, ko.allowed_net));
        return best;
    };
    const int net = b.net_index("/Bottom Connector/PCIE.TXD0_P");
    REQUIRE(net >= 0);
    const RouteResult r = route_region(b, opt);
    CHECK(r.nets[static_cast<std::size_t>(net)].complete());
    CHECK(nearest(r) >= 102 - 0.1);

    // The via that KiCad rejected: 0.09 mm of copper clearance is there, but the opening shows it.
    RouteResult old;
    old.nets.resize(b.nets.size());
    old.nets[static_cast<std::size_t>(net)].vias = {{b.nets[static_cast<std::size_t>(net)].via, {199445.3, -144117.9}}};
    CHECK(nearest(old) < 102);
    CHECK_FALSE(verify_routes(b, old, opt).empty());
    b.keepouts.clear();
    CHECK(verify_routes(b, old, opt).empty());
}

namespace kr::grid_router {

struct FreeEndTest {
    struct Stop {
        int layer;
        double x, y;
    };
    // A path of unit steps through the stops. A change of layer is a via.
    static Conn path(const GridRouter& router, const std::vector<Stop>& stops) {
        Conn c;
        int l = stops[0].layer, x = router.to_cx(stops[0].x), y = router.to_cy(stops[0].y);
        auto add = [&] {
            c.nodes.push_back(static_cast<int>(router.idx(l, x, y)));
            c.narrow.push_back(0);
        };
        add();
        for (const auto& s : stops) {
            const int tx = router.to_cx(s.x), ty = router.to_cy(s.y);
            while (x != tx || y != ty) {
                x += (tx > x) - (tx < x);
                y += (ty > y) - (ty < y);
                add();
            }
            if (l != s.layer) {
                l = s.layer;
                add();
            }
        }
        return c;
    }
    static bool trim(const GridRouter& router, int net, const std::vector<Conn>& conns, std::vector<Conn>& out) {
        return router.trim_free_ends(net, conns, out);
    }
    static void prepare(GridRouter& router) {
        RouteResult result;
        REQUIRE(router.prepare_for_test(result));
    }
    // The last choice of the endgame before it removes a net: keep only its clean connections.
    static RouteResult keep_clean(GridRouter& router, int net, const std::vector<Conn>& conns, int other,
                                  const std::vector<Conn>& blocker) {
        RouteResult result;
        REQUIRE(router.prepare_for_test(result));
        router.states_[static_cast<std::size_t>(net)].conns = conns;
        router.states_[static_cast<std::size_t>(other)].conns = blocker;
        router.stamp_net(net, +1);
        router.stamp_net(other, +1);
        std::vector<Conn> seed;
        std::vector<uint8_t> pads;
        REQUIRE(router.clean_seed(net, seed, pads));
        CHECK(seed.size() + 1 == conns.size());
        const NetState saved = router.states_[static_cast<std::size_t>(net)];
        router.stamp_net(net, -1);
        router.seed_state(net, saved, seed, pads);
        router.stamp_net(net, +1);
        router.export_result(result);
        return result;
    }
};

}  // namespace kr::grid_router

using grid_router::Conn;
using grid_router::FreeEndTest;
using grid_router::GridRouter;

TEST_CASE("Large-board regions: a net that keeps its clean connections has no open track end", "[large_regions][free_end]") {
    // Kintex VDC: C314 joined a track of U44, and the endgame removed that track. The wire
    // (185.65, 182.3) (186.05, 182.7) (186.05, 182.75) stayed on B.Cu.
    Board b = region("kintex-vdc");
    const int vdc = b.net_index("VDC"), gnd = b.net_index("GND");
    REQUIRE(vdc >= 0);
    REQUIRE(gnd >= 0);
    const int back = static_cast<int>(b.layers.size()) - 1;
    std::string first;
    for (int threads : {1, 4}) {
        CAPTURE(threads);
        const RouterOptions opt = region_options(200, 250, 400, threads);
        GridRouter router(b, detail::with_margin(opt), opt);
        FreeEndTest::prepare(router);
        const std::vector<Conn> conns{
            FreeEndTest::path(router, {{0, 186000, -180500}, {back, 185950, -181100}, {back, 185650, -181400}}),
            FreeEndTest::path(router, {{back, 185650, -182300}, {back, 186050, -182700}, {back, 186050, -182750}}),
            FreeEndTest::path(router, {{back, 185600, -183000}, {back, 185850, -182750}, {back, 187250, -182750},
                                       {back, 187500, -183000}})};
        const std::vector<Conn> blocker{FreeEndTest::path(router, {{back, 186700, -182300}, {back, 186700, -183000}})};
        GridRouter fresh(b, detail::with_margin(opt), opt);
        const RouteResult r = FreeEndTest::keep_clean(fresh, vdc, conns, gnd, blocker);
        const NetRoute& route = r.nets[static_cast<std::size_t>(vdc)];
        CHECK(verify_routes(b, r, opt).empty());
        CHECK(free_ends(b, route, vdc) == 0);
        CHECK(route.wires.size() == 2);
        CHECK(route.vias.size() == 1);
        CHECK(route.connections_routed == 1);
        CHECK(krtest::copper_connections_routed(b, r, vdc) == 1);
        if (first.empty()) first = session(b, r);
        CHECK(session(b, r) == first);
    }
}

TEST_CASE("Large-board regions: only a free end is cut", "[large_regions][free_end]") {
    Board b = region("kintex-vdc");
    const int vdc = b.net_index("VDC"), back = static_cast<int>(b.layers.size()) - 1;
    const RouterOptions opt = region_options(200, 250, 400, 1);
    GridRouter router(b, detail::with_margin(opt), opt);
    FreeEndTest::prepare(router);
    auto path = [&](const std::vector<FreeEndTest::Stop>& stops) { return FreeEndTest::path(router, stops); };
    const Conn tree = path({{back, 185650, -182200}, {back, 185650, -183200}});  // C314-1 to U44-1
    std::vector<Conn> out;
    auto cut = [&](const std::vector<Conn>& conns) { return FreeEndTest::trim(router, vdc, conns, out); };

    CHECK_FALSE(cut({}));
    CHECK_FALSE(cut({tree}));
    // An end on another connection stays, also when a via of that connection holds it.
    CHECK_FALSE(cut({tree, path({{back, 187500, -183000}, {back, 187100, -182600}, {back, 185650, -182600}})}));
    const Conn down = path({{back, 187500, -183000}, {0, 187500, -182000}, {0, 187500, -180000}, {0, 186500, -180000}});
    CHECK_FALSE(cut({tree, down, path({{4, 187500, -182000}, {4, 185650, -182000}, {back, 185650, -182000}})}));

    // A tail past a junction goes back to the junction, from either end of the path.
    const Conn branch = path({{back, 187500, -183000}, {back, 187100, -182600}, {back, 186000, -182600}});
    for (const bool reverse : {false, true}) {
        CAPTURE(reverse);
        Conn tail = path({{back, 185600, -183000}, {back, 186000, -182600}, {back, 186000, -182400}});
        const int end = tail.nodes.back();
        if (reverse) std::reverse(tail.nodes.begin(), tail.nodes.end());
        REQUIRE(cut({tree, tail, branch}));
        REQUIRE(out.size() == 3);
        CHECK(out[0] == tree);
        CHECK(out[2] == branch);
        CHECK(out[1].nodes.size() + 4 == tail.nodes.size());
        CHECK(out[1].narrow.size() == out[1].nodes.size());
        CHECK(std::find(out[1].nodes.begin(), out[1].nodes.end(), end) == out[1].nodes.end());
    }
    // A free via goes too, and its padstack list stays parallel to the nodes.
    Conn via = path({{back, 185600, -183000}, {0, 186000, -182600}, {0, 186000, -181600}});
    via.via_padstacks.assign(via.nodes.size(), -1);
    REQUIRE(cut({tree, via, branch}));
    REQUIRE(out.size() == 3);
    CHECK(out[1].via_padstacks == std::vector<int>(out[1].nodes.size(), -1));
    CHECK(out[1].nodes.back() == branch.nodes.back());
    // Two connections that hold only each other go in turn.
    const Conn lone = path({{back, 183000, -186000}, {back, 183500, -186000}});
    REQUIRE(cut({tree, lone, path({{back, 183250, -186000}, {back, 183250, -186500}})}));
    CHECK(out == std::vector<Conn>{tree});
    // KiCad reports an end that only touches the edge of a pad. C314-1 ends at x = 185700.
    const Conn graze = path({{back, 185600, -183000}, {back, 185900, -182700}, {back, 185900, -182000}, {back, 185750, -181850}});
    REQUIRE(cut({graze}));
    REQUIRE(out.size() == 1);
    CHECK(out[0].nodes.size() + 14 < graze.nodes.size());
    // It also reports a via that has copper on one layer only, when its land touches the pad of its track.
    const Conn land = path({{back, 185500, -181850}, {back, 185750, -181850}, {0, 185750, -181850}});
    REQUIRE(cut({land}));
    REQUIRE(out.size() == 1);
    CHECK(out[0].nodes.size() + 2 <= land.nodes.size());
    CHECK(std::equal(out[0].nodes.begin(), out[0].nodes.end(), land.nodes.begin()));
    // A connection of one node makes no copper. It stays as it is.
    const Conn dot = path({{back, 185650, -182200}});
    REQUIRE(cut({tree, dot, lone}));
    CHECK(out == std::vector<Conn>{tree, dot});

    // A pour of the net can hold a track end that no pad and no track holds.
    b.planes.push_back({vdc, back, {{181000, -188000}, {184000, -188000}, {184000, -185000}, {181000, -185000}}, {}});
    GridRouter poured(b, detail::with_margin(opt), opt);
    FreeEndTest::prepare(poured);
    CHECK_FALSE(FreeEndTest::trim(poured, vdc, {tree, lone}, out));
}
