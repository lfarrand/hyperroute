// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <random>
#include <sstream>

#include "test_environment.hpp"
#include "fixtures.hpp"
#include "obstacles.hpp"
#include "route_checks.hpp"
#include "router_internal.hpp"
#include "kr/cli.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/router.hpp"
#include "kr/routing_plan.hpp"
#include "kr/ses_writer.hpp"

using namespace kr;
using krtest::BoardSpec;
using krtest::make_dsn;
using krtest::copper_connected;

TEST_CASE("Disk offsets cover each reachable edge on a rectangular grid", "[grid]") {
    using grid_router::disk_offsets;
    using grid_router::Offset;
    std::vector<Offset> rectangle;
    for (int dy = -1; dy <= 1; ++dy)
        for (int dx = -3; dx <= 3; ++dx) rectangle.push_back({dx, dy});
    CHECK(disk_offsets(2147483.647, 1, 4, 2) == rectangle);
    const std::vector<Offset> cross = {{0, -1}, {-1, 0}, {0, 0}, {1, 0}, {0, 1}};
    CHECK(disk_offsets(1, 1, 4, 2) == cross);
}

namespace {
bool has_note(const RouteResult& r, const std::string& text) {
    return std::any_of(r.notes.begin(), r.notes.end(), [&](const std::string& n) { return n.find(text) != std::string::npos; });
}
RouterOptions opts() {
    RouterOptions o;
    o.edge_clearance_um = 300;
    return o;
}
// Two THT resistors with a net between facing pins.
BoardSpec two_resistors() {
    BoardSpec s;
    s.comps = {{"THT2", "R1", 5000, 5000}, {"THT2", "R2", 15000, 5000}};
    s.nets = {{"A", {"R1-2", "R2-1"}}, {"B", {"R1-1"}}};
    return s;
}
}  // namespace

TEST_CASE("router: two-pin net routes cleanly", "[router]") {
    Board b = read_dsn(make_dsn(two_resistors()));
    RouteResult r = route_board(b, opts());
    CHECK(r.nets_to_route == 1);
    CHECK(r.connections == 1);
    CHECK(r.connections_routed == 1);
    CHECK(r.nets_complete == 1);
    CHECK(r.nets[0].complete());
    CHECK_FALSE(r.nets[0].wires.empty());
    CHECK(r.nets[1].connections == 0);  // single-pad net
    CHECK(r.grid_um > 0);
    CHECK(verify_routes(b, r, opts()).empty());
    // route ends land inside the pads
    const auto& w = r.nets[0].wires.front();
    CHECK(w.width == 250);
}

TEST_CASE("a placed pad floor detours only foreign copper on its layer", "[router][pad-floor-route]") {
    BoardSpec s;
    s.comps = {{"SMD1", "A1", 2000, 5000}, {"SMD1", "A2", 18000, 5000}, {"SMD1", "J1", 10000, 6000}};
    s.nets = {{"signal", {"A1-1", "A2-1"}}, {"owner", {"J1-1"}}};
    s.with_via = false;
    auto plain = make_dsn(s);
    auto constrained = plain;
    constrained.insert(constrained.find("(host_cad"), R"DSN((constant HR_PAD_V1_J1 "(900 6f776e6572 (polygon 0 0 9600 5500 10400 5500 10400 6500 9600 6500))"))DSN");
    const auto original = read_dsn(plain), board = read_dsn(constrained);
    const auto control = route_board(original, opts());
    REQUIRE(copper_connected(original, control, 0));
    REQUIRE(verify_routes(original, control, opts()).empty());
    REQUIRE_FALSE(verify_routes(board, control, opts()).empty());
    const auto routed = route_board(board, opts());
    CHECK(routed.connections_routed == 1);
    CHECK(copper_connected(board, routed, 0));
    CHECK(verify_routes(board, routed, opts()).empty());
}

TEST_CASE("router: is deterministic", "[router]") {
    Board b = read_dsn(make_dsn(two_resistors()));
    RouteResult r1 = route_board(b, opts()), r2 = route_board(b, opts());
    REQUIRE(r1.nets[0].wires.size() == r2.nets[0].wires.size());
    for (std::size_t i = 0; i < r1.nets[0].wires.size(); ++i) {
        REQUIRE(r1.nets[0].wires[i].pts.size() == r2.nets[0].wires[i].pts.size());
        for (std::size_t k = 0; k < r1.nets[0].wires[i].pts.size(); ++k)
            CHECK(r1.nets[0].wires[i].pts[k].x == r2.nets[0].wires[i].pts[k].x);
    }
}

TEST_CASE("router: changes layer through vias around a single-layer wall", "[router]") {
    BoardSpec s;
    s.comps = {{"SMD1", "U1", 4000, 5000}, {"SMD1", "U2", 16000, 5000}};
    s.nets = {{"A", {"U1-1", "U2-1"}}};
    s.extra_structure = "    (keepout \"\" (polygon F.Cu 0  9500 -100 10500 -100 10500 10100 9500 10100))\n";
    Board b = read_dsn(make_dsn(s));
    RouteResult r = route_board(b, opts());
    for (const auto& n : r.notes) UNSCOPED_INFO(n);
    UNSCOPED_INFO("routed " << r.connections_routed << "/" << r.connections << ", PWR wires " << r.nets[0].wires.size());
    REQUIRE(r.nets[0].complete());
    CHECK(r.nets[0].vias.size() >= 2);
    bool on_bottom = std::any_of(r.nets[0].wires.begin(), r.nets[0].wires.end(), [](const RoutedWire& w) { return w.layer == 1; });
    CHECK(on_bottom);
    CHECK(verify_routes(b, r, opts()).empty());

    SECTION("without a via the wall cannot be crossed") {
        s.with_via = false;
        Board nv = read_dsn(make_dsn(s));
        RouteResult rn = route_board(nv, opts());
        CHECK_FALSE(rn.nets[0].complete());
        CHECK(rn.connections_routed == 0);
    }
}

TEST_CASE("router: wire keepouts block tracks but let through vias pass", "[router]") {
    BoardSpec s;
    s.layers = 3;
    s.comps = {{"SMD1", "U1", 4000, 5000}, {"SMD1", "U2", 16000, 5000}};
    s.nets = {{"A", {"U1-1", "U2-1"}}};
    // F.Cu wall forces a layer change; the whole inner layer is a wire keepout.
    s.extra_structure =
        "    (keepout \"\" (polygon F.Cu 0  9500 -100 10500 -100 10500 10100 9500 10100))\n"
        "    (wire_keepout \"\" (rect In1.Cu -100 -100 20100 10100))\n";
    Board b = read_dsn(make_dsn(s));
    RouteResult r = route_board(b, opts());
    for (const auto& n : r.notes) UNSCOPED_INFO(n);
    UNSCOPED_INFO("routed " << r.connections_routed << "/" << r.connections << ", PWR wires " << r.nets[0].wires.size());
    REQUIRE(r.nets[0].complete());
    CHECK(r.nets[0].vias.size() >= 2);
    for (const auto& w : r.nets[0].wires) CHECK(w.layer != 1);  // no track on the inner layer
    CHECK(verify_routes(b, r, opts()).empty());

    RouteResult bad;  // a track inside the wire keepout is still a violation
    bad.nets.resize(b.nets.size());
    bad.nets[0].wires.push_back({1, 250, {{2000, 2000}, {3000, 2000}}});
    CHECK_FALSE(verify_routes(b, bad, opts()).empty());
}

TEST_CASE("router: wide nets neck down to reach fine-pitch pads", "[router]") {
    BoardSpec s;
    s.width = 200;
    s.clearance = 150;
    s.extra_library =
        "    (image FP3 (pin Fine[T]Pad 1 -500 0) (pin Fine[T]Pad 2 0 0) (pin Fine[T]Pad 3 500 0))\n"
        "    (padstack Fine[T]Pad (shape (rect F.Cu -150 -500 150 500)) (attach off))\n";
    s.comps = {{"FP3", "U1", 6000, 5000}, {"THT2", "J1", 14000, 5000}, {"TP1", "T1", 6000, 1500}, {"TP1", "T3", 6000, 8500}};
    s.nets = {{"PWR", {"U1-2", "J1-1"}}, {"S1", {"U1-1", "T1-1"}}, {"S3", {"U1-3", "T3-1"}}};
    s.classes = "    (class power PWR (rule (width 600) (clearance 200)))\n";
    Board b = read_dsn(make_dsn(s));

    RouterOptions off = opts();
    off.neckdown_um = 0;
    RouteResult r0 = route_board(b, off);
    CHECK_FALSE(r0.nets[0].complete());  // a 0.6 mm track cannot reach a 0.3 mm pad at 0.5 mm pitch

    RouteResult r = route_board(b, opts());
    for (const auto& n : r.notes) UNSCOPED_INFO(n);
    UNSCOPED_INFO("routed " << r.connections_routed << "/" << r.connections << ", PWR wires " << r.nets[0].wires.size());
    REQUIRE(r.nets[0].complete());
    bool narrow = false, wide = false;
    for (const auto& w : r.nets[0].wires) {
        narrow |= w.width == 200;
        wide |= w.width == 600;
        CHECK((w.width == 200 || w.width == 600));
    }
    CHECK(narrow);
    CHECK(wide);  // full width away from the pad
    CHECK(r.connections_routed == r.connections);
    CHECK(verify_routes(b, r, opts()).empty());
}

TEST_CASE("router: skipped nets are not routed but still block others", "[router]") {
    BoardSpec s;
    s.comps = {{"TP1", "G1", 3000, 5000}, {"TP1", "G2", 17000, 5000}, {"TP1", "A1", 10000, 1500}, {"TP1", "A2", 10000, 8500}};
    s.nets = {{"GND", {"G1-1", "G2-1"}}, {"A", {"A1-1", "A2-1"}}};
    Board b = read_dsn(make_dsn(s));
    RouterOptions o = opts();
    o.skip_nets = {"GND", "NOT-A-NET"};
    RouteResult r = route_board(b, o);
    CHECK(r.nets_skipped == 1);
    CHECK(r.nets_to_route == 1);
    CHECK(r.nets[0].wires.empty());
    CHECK(r.nets[0].connections == 0);
    CHECK(r.nets[1].complete());
    CHECK(verify_routes(b, r, o).empty());
}

TEST_CASE("router: multi-pin net builds a tree", "[router]") {
    BoardSpec s;
    s.comps = {{"TP1", "T1", 3000, 3000}, {"TP1", "T2", 17000, 3000}, {"TP1", "T3", 3000, 7000}, {"TP1", "T4", 17000, 7000},
               {"TP1", "T5", 10000, 5000}};
    s.nets = {{"GND", {"T1-1", "T2-1", "T3-1", "T4-1", "T5-1"}}};
    Board b = read_dsn(make_dsn(s));
    RouteResult r = route_board(b, opts());
    CHECK(r.connections == 4);
    CHECK(r.connections_routed == 4);
    CHECK(verify_routes(b, r, opts()).empty());
}

TEST_CASE("router: crossing nets are negotiated onto separate layers", "[router]") {
    BoardSpec s;
    s.comps = {{"TP1", "A1", 3000, 3000}, {"TP1", "A2", 17000, 7000}, {"TP1", "B1", 3000, 7000}, {"TP1", "B2", 17000, 3000},
               {"TP1", "C1", 10000, 1500}, {"TP1", "C2", 10000, 8500}};
    s.nets = {{"A", {"A1-1", "A2-1"}}, {"B", {"B1-1", "B2-1"}}, {"C", {"C1-1", "C2-1"}}};
    Board b = read_dsn(make_dsn(s));
    RouteResult r = route_board(b, opts());
    CHECK(r.connections_routed == 3);
    CHECK(r.iterations >= 1);
    CHECK(verify_routes(b, r, opts()).empty());
}

TEST_CASE("router: impossible crossings on one layer are resolved by the endgame", "[router]") {
    BoardSpec s;
    s.layers = 1;
    s.with_via = false;
    s.comps = {{"TP1", "A1", 3000, 3000}, {"TP1", "A2", 17000, 7000}, {"TP1", "B1", 3000, 7000}, {"TP1", "B2", 17000, 3000}};
    s.nets = {{"A", {"A1-1", "A2-1"}}, {"B", {"B1-1", "B2-1"}}};
    s.extra_structure =
        "    (keepout \"\" (polygon F.Cu 0  -10 -10 20010 -10 20010 2000 -10 2000))\n"
        "    (keepout \"\" (polygon F.Cu 0  -10 8000 20010 8000 20010 10010 -10 10010))\n";
    Board b = read_dsn(make_dsn(s));
    RouterOptions o = opts();
    o.max_iterations = 4;
    RouteResult r = route_board(b, o);
    CHECK(r.connections_routed == 1);  // exactly one of the two fits
    CHECK(has_note(r, "rerouted without sharing"));
    CHECK(verify_routes(b, r, o).empty());

    SECTION("reroute_all and stall detection take the same path to a clean result") {
        o.reroute_all = true;
        o.stall_iterations = 1;
        RouteResult r2 = route_board(b, o);
        CHECK(r2.connections_routed == 1);
        CHECK(verify_routes(b, r2, o).empty());
    }
}

TEST_CASE("router: output does not depend on the thread count", "[router]") {
    BoardSpec s;
    // a grid of independent short nets plus a few long ones, so batches really run in parallel
    int k = 0;
    for (int row = 0; row < 3; ++row)
        for (int col = 0; col < 4; ++col) {
            std::string a = "A" + std::to_string(k), b = "B" + std::to_string(k);
            s.comps.push_back({"TP1", a, 1500.0 + col * 4500, 1500.0 + row * 3000});
            s.comps.push_back({"TP1", b, 3500.0 + col * 4500, 2500.0 + row * 3000});
            s.nets.push_back({"N" + std::to_string(k), {a + "-1", b + "-1"}});
            ++k;
        }
    s.nets.push_back({"LONG", {"A0-1", "B11-1"}});
    Board b = read_dsn(make_dsn(s));
    // Clear import facts: this legacy synthetic fixture reuses A0-1 and B11-1 in LONG.
    b.input.reset();
    auto run = [&](int threads, int batch) {
        RouterOptions o = opts();
        o.threads = threads;
        o.batch_size = batch;
        return route_board(b, o);
    };
    auto same = [](const RouteResult& x, const RouteResult& y) {
        if (x.connections_routed != y.connections_routed) return false;
        for (std::size_t i = 0; i < x.nets.size(); ++i) {
            if (x.nets[i].wires.size() != y.nets[i].wires.size() || x.nets[i].vias.size() != y.nets[i].vias.size()) return false;
            for (std::size_t w = 0; w < x.nets[i].wires.size(); ++w) {
                const auto& a = x.nets[i].wires[w];
                const auto& c = y.nets[i].wires[w];
                if (a.layer != c.layer || a.width != c.width || a.pts.size() != c.pts.size()) return false;
                for (std::size_t j = 0; j < a.pts.size(); ++j)
                    if (a.pts[j].x != c.pts[j].x || a.pts[j].y != c.pts[j].y) return false;
            }
            for (std::size_t v = 0; v < x.nets[i].vias.size(); ++v) {
                const auto& a = x.nets[i].vias[v];
                const auto& c = y.nets[i].vias[v];
                if (a.padstack != c.padstack || a.pos.x != c.pos.x || a.pos.y != c.pos.y) return false;
            }
            if (x.nets[i].connections_routed != y.nets[i].connections_routed) return false;
        }
        return true;
    };
    RouteResult one = run(1, 32), four = run(4, 32);
    CHECK(same(one, four));
    // The work counted is the same too: it is the regression gate's speed measure.
    CHECK(one.expansions > 0);
    CHECK(one.searches > 0);
    CHECK(one.expansions == four.expansions);
    CHECK(one.searches == four.searches);
    CHECK(run(4, 32).expansions == four.expansions);
    CHECK(verify_routes(b, four, opts()).empty());
    RouteResult seq = run(4, 1);  // batch of one = strictly sequential
    CHECK(verify_routes(b, seq, opts()).empty());
    CHECK(seq.connections_routed >= 11);
    CHECK(one.connections_routed >= 11);
}

TEST_CASE("router: unreachable pads are reported, not routed", "[router]") {
    BoardSpec s = two_resistors();
    s.comps.push_back({"TP1", "OFF", 30000, 5000});  // outside the outline
    s.nets = {{"A", {"R1-2", "R2-1", "OFF-1"}}, {"B", {"R1-1", "R2-2"}}};
    // Cover R2-2 with a keepout on each layer (by name: on "signal" it would be a cut-out).
    s.extra_structure = "    (keepout \"\" (circle F.Cu 2400 17540 5000))\n    (keepout \"\" (circle B.Cu 2400 17540 5000))\n";
    Board b = read_dsn(make_dsn(s));
    RouteResult r = route_board(b, opts());
    // Plan item 36: the pad off the board is said, and is no part of the net's count.
    CHECK(has_note(r, "pad OFF-1 (net A) is outside the board outline; not routed, not counted"));
    CHECK(has_note(r, "no legal grid terminal"));
    CHECK(r.nets[0].connections == 1);
    CHECK(r.nets[0].connections_off_board == 1);
    CHECK(r.nets[0].connections_routed == 1);
    CHECK(r.nets[0].complete());
    CHECK(r.nets[0].issues.empty());
    CHECK(r.connections == 2);
    CHECK(r.connections_off_board == 1);
    REQUIRE(r.off_board_pads.size() == 1);
    CHECK(b.pads[static_cast<std::size_t>(r.off_board_pads[0].pad)].ref == "OFF");
    CHECK(r.off_board_pads[0].net == 0);
    CHECK(r.off_board_pads[0].place == PadPlace::Outside);
    CHECK(r.nets[1].connections_routed == 0);
    CHECK(verify_routes(b, r, opts()).empty());
    // Each incomplete net says why, pad by pad.
    auto has_issue = [](const NetRoute& n, const std::string& text) {
        return std::any_of(n.issues.begin(), n.issues.end(), [&](const std::string& i) { return i.find(text) != std::string::npos; });
    };
    REQUIRE(r.nets[1].issues.size() == 1);
    CHECK(has_issue(r.nets[1], "R2-2"));
    CHECK(r.nets[1].issues[0].find("R1-1") == std::string::npos);  // R1-1 has a terminal; only R2-2 is the problem
}

TEST_CASE("router: a time limit is given as the reason", "[router]") {
    Board b = read_dsn(make_dsn(two_resistors()));
    RouterOptions o = opts();
    o.time_limit_s = 1e-9;  // expired before anything routes
    RouteResult r = route_board(b, o);
    REQUIRE_FALSE(r.nets[0].complete());
    REQUIRE_FALSE(r.nets[0].issues.empty());
    CHECK(r.nets[0].issues[0].find("time limit reached") != std::string::npos);
    CHECK(r.nets[1].issues.empty());  // a one-pad net has nothing to route
    CHECK(r.stopped_early);  // timing-dependent: not comparable by its work counts
    CHECK_FALSE(route_board(b, opts()).stopped_early);
}

TEST_CASE("router: options are honoured", "[router]") {
    Board b = read_dsn(make_dsn(two_resistors()));
    SECTION("explicit grid") {
        RouterOptions o = opts();
        o.grid_um = 127;
        o.via_cost = 3;
        RouteResult r = route_board(b, o);
        CHECK(r.grid_um == 127);
        CHECK(r.nets[0].complete());
    }
    SECTION("cell budget coarsens the grid and is a hard bound") {
        for (double cap : {2000.0, 9000.0, 20000.0, 47000.0}) {
            RouterOptions o = opts();
            o.max_cells = cap;
            RouteResult r = route_board(b, o);
            if (cap < 5000) CHECK(has_note(r, "grid coarsened"));
            CHECK(static_cast<double>(r.grid_nx) * r.grid_ny * 2 <= cap);
        }
    }
    SECTION("time limit stops negotiation") {
        RouterOptions o = opts();
        o.time_limit_s = 1e-9;
        RouteResult r = route_board(b, o);
        CHECK(has_note(r, "time limit"));
    }
    SECTION("verbose logging reaches the sink") {
        RouterOptions o = opts();
        std::vector<std::string> lines;
        o.verbose = true;
        o.log = [&](const std::string& l) { lines.push_back(l); };
        route_board(b, o);
        CHECK_FALSE(lines.empty());
    }
    SECTION("verifier can be disabled") {
        RouterOptions o = opts();
        o.verify = false;
        CHECK(route_board(b, o).nets[0].complete());
    }
}

TEST_CASE("router: wide-track classes and existing copper", "[router]") {
    BoardSpec s = two_resistors();
    s.comps.push_back({"TP1", "T1", 10000, 8000});
    s.comps.push_back({"TP1", "T2", 10000, 2000});
    s.nets = {{"PWR", {"R1-2", "R2-1"}}, {"SIG", {"T1-1", "T2-1"}}};
    s.classes = "    (class power PWR (rule (width 600) (clearance 300)))\n";
    s.wiring = "    (wire (path B.Cu 250 4000 7000 16000 7000) (net SIG))\n";
    Board b = read_dsn(make_dsn(s));
    RouteResult r = route_board(b, opts());
    CHECK(r.nets[0].complete());
    CHECK(r.nets[1].complete());
    for (const auto& w : r.nets[0].wires) CHECK(w.width == 600);
    CHECK(verify_routes(b, r, opts()).empty());
}

TEST_CASE("router: degenerate boards", "[router]") {
    Board empty;
    RouteResult r = route_board(empty, opts());
    CHECK(r.connections == 0);
    CHECK(has_note(r, "no copper layers"));

    Board nopads = read_dsn("(pcb x (structure (layer a)))");
    CHECK_THROWS_WITH(route_board(nopads, opts()), Catch::Matchers::ContainsSubstring("preflight.outline"));
    // Clear import facts to test the synthetic empty-net fallback in GridRouter.
    nopads.input.reset();
    RouteResult r2 = route_board(nopads, opts());
    CHECK(has_note(r2, "nothing to route"));

    // no outline: imported DSN refuses routing; a synthetic board derives area from pads
    Board b = read_dsn(
        "(pcb x (structure (layer F.Cu) (layer B.Cu) (via V) (rule (width 200) (clearance 200)))"
        " (placement (component I (place A 0 0) (place B 5000 0)))"
        " (library (image I (pin P 1 0 0)) (padstack P (shape (circle signal 1000)))"
        "   (padstack V (shape (circle F.Cu 500)) (shape (circle B.Cu 500))))"
        " (network (net N (pins A-1 B-1))))");
    CHECK_THROWS_WITH(route_board(b, opts()), Catch::Matchers::ContainsSubstring("preflight.outline"));
    b.input.reset();
    RouteResult r3 = route_board(b, opts());
    CHECK(r3.nets[0].complete());
    CHECK(verify_routes(b, r3, opts()).empty());
}

TEST_CASE("existing vias keep their drill: hole rules apply to new copper", "[router][verify]") {
    BoardSpec s = two_resistors();
    s.nets = {{"A", {"R1-2", "R2-1"}}, {"X", {}}};
    s.wiring = "    (via \"Via[0-1]_600:300_um\" 10000 5000 (net X))\n";
    Board b = read_dsn(make_dsn(s));
    RouterOptions o = opts();
    o.hole_clearance_um = 1500;  // much stricter than copper clearance
    RouteResult r = route_board(b, o);
    REQUIRE(r.nets[0].complete());
    CHECK(verify_routes(b, r, o).empty());
    for (const auto& w : r.nets[0].wires)
        for (std::size_t k = 0; k + 1 < w.pts.size(); ++k)
            CHECK(dist_point_segment({10000, 5000}, w.pts[k], w.pts[k + 1]) >= 150 + 1500 + 125 - 1e-6);

    RouteResult bad;
    bad.nets.resize(b.nets.size());
    bad.nets[0].vias.push_back({b.nets[0].via, {10000, 5500}});  // holes 200 um apart < 250 um rule
    o.hole_clearance_um = 0;
    auto v = verify_routes(b, bad, o);
    bool found = std::any_of(v.begin(), v.end(), [](const Violation& x) { return x.what.find("via holes too close") != std::string::npos; });
    CHECK(found);
}

TEST_CASE("verifier pins the same-net via hole-spacing boundary", "[router][verify]") {
    // Empty 2-layer board: outline, one net, one 600 um copper / 300 um drill through via,
    // no pads or wires. Same-net vias bypass copper clearance (at 700 um centre distance the
    // copper gap is 100 um, below the 200 um net clearance), but still obey hole-to-hole
    // spacing: (300 + 300) / 2 + 400 = 700 um centre-to-centre for a 400 um hole gap.
    const Vec2 origin{10000, 5000};
    auto make_empty_board = [](double clearance, const std::string& wiring) {
        BoardSpec s;
        s.layers = 2;
        s.clearance = clearance;
        s.nets = {{"A", {}}};
        s.wiring = wiring;
        Board b = read_dsn(make_dsn(s));
        REQUIRE(b.pads.empty());
        REQUIRE(b.fixed_wires.empty());
        REQUIRE(b.nets.size() == 1);
        const int via = b.nets[0].via;
        REQUIRE(via >= 0);
        REQUIRE(b.vias[via].diameter == 600);
        REQUIRE(b.vias[via].drill == 300);
        REQUIRE(b.vias[via].top == 0);
        REQUIRE(b.vias[via].bot == 1);
        return b;
    };
    auto make_pair_result = [&](const Board& b, Vec2 delta) {
        RouteResult r;
        r.nets.resize(b.nets.size());
        const int via = b.nets[0].via;
        if (b.fixed_vias.empty()) r.nets[0].vias.push_back({via, origin});
        r.nets[0].vias.push_back({via, origin + delta});
        return r;
    };
    auto has_only_hole_violation = [](const std::vector<Violation>& v) {
        return v.size() == 1 && v[0].what.find("via holes too close") != std::string::npos &&
               v[0].net_a == 0 && v[0].net_b == 0;
    };
    auto check_pair = [&](const Board& b, const RouterOptions& o, Vec2 delta, bool expect_reject) {
        const auto v = verify_routes(b, make_pair_result(b, delta), o);
        INFO("delta=(" << delta.x << ", " << delta.y << "), dist=" << norm(delta)
                       << ", fixed=" << !b.fixed_vias.empty()
                       << ", margin=" << o.clearance_margin_um
                       << ", violations=" << v.size() << (v.empty() ? "" : ": " + v[0].what));
        if (expect_reject) {
            CHECK(has_only_hole_violation(v));
        } else {
            CHECK(v.empty());
        }
    };

    const std::string fixed_via_wiring = "    (via \"Via[0-1]_600:300_um\" 10000 5000 (net A))\n";
    const Board routed_board = make_empty_board(200, "");
    const Board fixed_board = make_empty_board(200, fixed_via_wiring);
    REQUIRE(routed_board.fixed_vias.empty());
    REQUIRE(fixed_board.fixed_vias.size() == 1);
    REQUIRE(fixed_board.fixed_vias[0].net == 0);

    SECTION("exact 400 um hole gap (zero margin): 699 rejected, 700 and 701 accepted") {
        RouterOptions o = opts();
        o.hole_to_hole_um = 400;
        o.clearance_margin_um = 0;

        const double s2 = std::sqrt(2.0);
        const std::vector<std::pair<Vec2, bool>> cases = {
            // Axis-aligned +X and +Y
            {{699, 0}, true},
            {{700, 0}, false},
            {{701, 0}, false},
            {{0, 699}, true},
            {{0, 700}, false},
            {{0, 701}, false},
            // Diagonal 3-4-5 triangles with exact lengths 699, 700 and 701 um
            {{419.4, 559.2}, true},
            {{420.0, 560.0}, false},
            {{420.6, 560.8}, false},
            // 45-degree diagonals (exercises sqrt rounding near kTol)
            {{699.0 / s2, 699.0 / s2}, true},
            {{700.0 / s2, 700.0 / s2}, false},
            {{701.0 / s2, 701.0 / s2}, false},
        };
        for (const Board* b : {&routed_board, &fixed_board})
            for (const auto& [delta, reject] : cases) check_pair(*b, o, delta, reject);
    }

    SECTION("default 10 um safety margin shifts the hole-spacing boundary to 710 um") {
        RouterOptions o = opts();
        o.hole_to_hole_um = 400;
        REQUIRE(o.clearance_margin_um == 10);

        for (const Board* b : {&routed_board, &fixed_board}) {
            for (double d : {699.0, 700.0, 701.0, 709.0}) check_pair(*b, o, {d, 0}, true);
            for (double d : {710.0, 711.0}) check_pair(*b, o, {d, 0}, false);
        }
    }

    SECTION("small copper and edge clearances keep spatial index reach wide enough for 699 um") {
        // Without hole_to_hole_um in max_c, two 300 um-radius vias inflated by 50 + 1 um
        // would only search out to 651 um centre-to-centre and miss a 699 um violation.
        const Board routed_small = make_empty_board(50, "");
        const Board fixed_small = make_empty_board(50, fixed_via_wiring);
        RouterOptions o = opts();
        o.edge_clearance_um = 50;
        o.hole_clearance_um = 0;
        o.hole_to_hole_um = 400;
        o.clearance_margin_um = 0;

        for (const Board* b : {&routed_small, &fixed_small}) {
            check_pair(*b, o, {699, 0}, true);
            check_pair(*b, o, {700, 0}, false);
            check_pair(*b, o, {701, 0}, false);
        }
    }

    SECTION("verify_routes_raw and StaticChecker enforce the raw 400 um gap without re-adding margin") {
        RouterOptions o = opts();
        o.hole_to_hole_um = 400;
        REQUIRE(o.clearance_margin_um == 10);

        for (const Board* b : {&routed_board, &fixed_board}) {
            CHECK(has_only_hole_violation(detail::verify_routes_raw(*b, make_pair_result(*b, {699, 0}), o)));
            CHECK(detail::verify_routes_raw(*b, make_pair_result(*b, {700, 0}), o).empty());
            CHECK(detail::verify_routes_raw(*b, make_pair_result(*b, {701, 0}), o).empty());
        }
        const detail::StaticChecker checker(fixed_board, o);
        CHECK_FALSE(checker.clear(0, -1, true, Shape::circle(origin + Vec2{699, 0}, 300), 300));
        CHECK(checker.clear(0, -1, true, Shape::circle(origin + Vec2{700, 0}, 300), 300));
        CHECK(checker.clear(0, -1, true, Shape::circle(origin + Vec2{701, 0}, 300), 300));
    }
}

TEST_CASE("verifier rejects touching copper even at zero clearance", "[verify]") {
    BoardSpec s = two_resistors();
    s.clearance = 0;
    s.nets = {{"A", {"R1-2", "R2-1"}}, {"B", {"R1-1", "R2-2"}}};
    s.extra_structure = "    (keepout \"\" (rect F.Cu 9000 8000 11000 9000))\n";
    Board b = read_dsn(make_dsn(s));
    RouterOptions o = opts();
    o.edge_clearance_um = 0;
    auto has = [&](const RouteResult& r) { return !verify_routes(b, r, o).empty(); };
    RouteResult r;
    r.nets.resize(b.nets.size());
    r.nets[0].wires.push_back({0, 250, {{6000, 3000}, {6000, 7000}}});
    r.nets[1].wires.push_back({0, 250, {{5000, 6000}, {7000, 6000}}});
    for (bool span_aware : {false, true}) {
        Board crossing = b;
        crossing.via_span_rules.allow_stacked_microvias = !span_aware;
        const auto errors = verify_routes(crossing, r, o);
        REQUIRE(errors.size() == 1);
        REQUIRE(errors[0].clearance);
        CHECK(errors[0].clearance->actual_um == 0);
        CHECK(errors[0].clearance->layer == 0);
        REQUIRE(errors[0].clearance->other_where);
        CHECK(errors[0].where.x + errors[0].clearance->other_where->x == 11000);
    }
    {
        RouterOptions zero_margin = o;
        zero_margin.clearance_margin_um = 0;
        CHECK_FALSE(verify_routes(b, r, zero_margin).empty());  // Touching copper still fails at zero margin.
    }
    r.nets[1].wires.clear();
    CHECK_FALSE(has(r));
    r.nets[0].wires.push_back({0, 250, {{8000, 8500}, {12000, 8500}}});
    CHECK(has(r));  // through a keepout
    r.nets[0].wires.pop_back();
    r.nets[0].wires.push_back({0, 250, {{12000, 9000}, {12000, 9950}}});
    CHECK(has(r));  // copper overhanging the board edge
}

TEST_CASE("clearance margin absorbs arc-approximation error", "[verify]") {
    BoardSpec s = two_resistors();
    s.nets = {{"A", {"R1-2", "R2-1"}}, {"B", {"R1-1", "R2-2"}}};
    Board b = read_dsn(make_dsn(s));
    // net B track 5 um further than the 200 um clearance from net A's pad R1-2 (r = 800 at x = 7540)
    RouteResult r;
    r.nets.resize(b.nets.size());
    double x = 7540 + 800 + 200 + 125 + 5;
    r.nets[1].wires.push_back({0, 250, {{x, 3000}, {x, 7000}}});
    RouterOptions o = opts();
    o.clearance_margin_um = 0;
    CHECK(verify_routes(b, r, o).empty());
    o.clearance_margin_um = 10;  // default: needs 210 um
    const auto findings = verify_routes(b, r, o);
    REQUIRE(findings.size() == 1);
    REQUIRE(findings.front().clearance);
    CHECK(findings.front().clearance->actual_um == 205);
    REQUIRE(findings.front().clearance->other_where);
    CHECK(findings.front().clearance->other_where->x == 7540);
    CHECK(findings.front().clearance->layer == 0);
    Board rectangular = b;
    for (auto& pad : rectangular.pads)
        if (pad.ref == "R1" && pad.pin == "2")
            for (auto& copper : pad.copper) copper.shape = Shape::rect(6740, 4200, 8350, 5800);
    for (bool span_aware : {false, true}) {
        rectangular.via_span_rules.allow_stacked_microvias = !span_aware;
        const auto rect = verify_routes(rectangular, r, o);
        REQUIRE(rect.size() == 1);
        REQUIRE(rect.front().clearance);
        CHECK(rect.front().clearance->actual_um == 195);
        REQUIRE(rect.front().clearance->other_where);
        CHECK(rect.front().clearance->other_where->x == 7540);
    }
    // and the router keeps the margin
    RouteResult routed = route_board(b, o);
    o.clearance_margin_um = 9.999;
    CHECK(verify_routes(b, routed, o).empty());
}

TEST_CASE("verifier catches every class of violation", "[verify]") {
    BoardSpec s = two_resistors();
    s.nets = {{"A", {"R1-2", "R2-1"}}, {"B", {"R1-1", "R2-2"}}};
    s.extra_structure =
        "    (keepout \"\" (rect F.Cu 9000 8000 11000 9000))\n"
        "    (via_keepout \"\" (rect signal 9000 1000 11000 2000))\n";
    Board b = read_dsn(make_dsn(s));
    RouterOptions o = opts();
    auto check = [&](RouteResult r, const std::string& what) {
        auto v = verify_routes(b, r, o);
        bool found = std::any_of(v.begin(), v.end(), [&](const Violation& x) { return x.what.find(what) != std::string::npos; });
        INFO("expected: " << what << ", got " << v.size() << " violations" << (v.empty() ? "" : ": " + v.front().what));
        CHECK(found);
    };
    auto result = [&]() {
        RouteResult r;
        r.nets.resize(b.nets.size());
        return r;
    };
    int via = b.nets[0].via;
    RouteResult r = result();
    CHECK(verify_routes(b, r, o).empty());

    r = result();  // net A track through net B's pad R1-1 at (2460,5000)
    r.nets[0].wires.push_back({0, 250, {{2460, 3000}, {2460, 7000}}});
    check(r, "clearance");

    r = result();  // two nets' tracks crossing
    r.nets[0].wires.push_back({0, 250, {{6000, 3000}, {6000, 7000}}});
    r.nets[1].wires.push_back({0, 250, {{5000, 6000}, {7000, 6000}}});
    check(r, "clearance");

    r = result();
    r.nets[0].wires.push_back({0, 250, {{19000, 5000}, {21000, 5000}}});
    check(r, "outside board outline");

    r = result();  // edge clearance
    r.nets[0].wires.push_back({0, 250, {{3000, 100}, {8000, 100}}});
    check(r, "clearance");

    r = result();  // keepout
    r.nets[0].wires.push_back({0, 250, {{8000, 8500}, {12000, 8500}}});
    check(r, "clearance");

    r = result();  // via keepout
    r.nets[0].vias.push_back({via, {10000, 1500}});
    check(r, "clearance");

    r = result();  // via through own through-hole pad
    r.nets[0].vias.push_back({via, {7540, 5000}});
    check(r, "via drilled into a through-hole pad");

    r = result();  // same-net vias overlapping
    r.nets[0].vias.push_back({via, {10000, 5000}});
    r.nets[0].vias.push_back({via, {10000, 5400}});
    check(r, "via holes too close");

    r = result();
    o.hole_to_hole_um = 0;
    r.nets[0].vias.push_back({via, {10000, 5000}});
    r.nets[0].vias.push_back({via, {10000, 5400}});
    check(r, "overlapping vias");
    o.hole_to_hole_um = 250;

    r = result();  // hole clearance stricter than copper clearance
    o.hole_clearance_um = 2000;
    r.nets[0].vias.push_back({via, {10000, 5000}});
    r.nets[1].wires.push_back({0, 250, {{11500, 3000}, {11500, 7000}}});
    check(r, "via hole too close to copper");
    r = result();  // ...and against a pad of another net
    r.nets[1].vias.push_back({via, {6000, 5000}});
    check(r, "via hole too close to copper");
    o.hole_clearance_um = 250;

    r = result();  // single-point wire and unknown via padstack are tolerated
    r.nets[0].wires.push_back({0, 250, {{10000, 5000}}});
    r.nets[0].vias.push_back({-1, {12000, 8000}});
    CHECK(verify_routes(b, r, o).empty());
}

TEST_CASE("router: many threads on a tiny board", "[router]") {
    BoardSpec s;
    s.comps.push_back({"TP1", "A", 1500.0, 1500.0});
    s.comps.push_back({"TP1", "B", 6500.0, 2500.0});
    s.nets.push_back({"N", {"A-1", "B-1"}});
    Board b = read_dsn(make_dsn(s));
    RouterOptions o = opts();
    o.threads = 64;  // contexts are capped by the routable net count, so this stays cheap
    RouteResult r = route_board(b, o);
    CHECK(r.connections_routed == 1);
    CHECK(verify_routes(b, r, opts()).empty());
}

TEST_CASE("router: endgame keeps a net's clean connections", "[router]") {
    // Two four-pad nets cross each other twice; one pass of negotiation (no congestion
    // pricing) leaves them overlapping, so the endgame has to settle the crossings.
    BoardSpec s;
    for (int k = 0; k < 4; ++k) {
        s.comps.push_back({"TP1", "H" + std::to_string(k), 1500.0 + k * 3000, 5000.0});
        s.comps.push_back({"TP1", "V" + std::to_string(k), 6000.0, 1500.0 + k * 2500});
    }
    s.nets.push_back({"H", {"H0-1", "H1-1", "H2-1", "H3-1"}});
    s.nets.push_back({"V", {"V0-1", "V1-1", "V2-1", "V3-1"}});
    Board b = read_dsn(make_dsn(s));
    RouterOptions o = opts();
    o.max_iterations = 1;
    RouteResult r = route_board(b, o);
    bool partial = false;
    for (const auto& n : r.notes)
        if (n.find("kept their clean connections") != std::string::npos) partial = true;
    for (const auto& n : r.notes) INFO(n);
    CHECK(partial);
    for (const auto& phase : r.phases) CHECK_FALSE(phase.endgame_attempts.has_value());
    std::ostringstream baseline;
    write_ses(baseline, b, r, "s", "s.dsn");
    for (int threads : {1, 2, 8}) {
        o.threads = threads;
        o.profile_endgame = true;
        const RouteResult traced = route_board(b, o);
        std::ostringstream session;
        write_ses(session, b, traced, "s", "s.dsn");
        CHECK(session.str() == baseline.str());
        CHECK(traced.expansions == r.expansions);
        CHECK(traced.searches == r.searches);
        for (int n : {b.net_index("H"), b.net_index("V")}) CHECK(copper_connected(b, traced, n));
        auto phase = std::find_if(traced.phases.begin(), traced.phases.end(),
                                  [](const PhaseProfile& p) { return p.name == "endgame"; });
        REQUIRE(phase != traced.phases.end());
        REQUIRE(phase->endgame_attempts.has_value());
        long long work = 0;
        bool kept_seed = false;
        for (const EndgameChoice& choice : *phase->endgame_attempts) {
            if (choice.seeded) work += choice.seeded->expansions;
            if (choice.whole) work += choice.whole->expansions;
            if (choice.seeded && choice.whole) {
                REQUIRE(choice.seed_to_fallback_ns.has_value());
                CHECK(*choice.seed_to_fallback_ns >= choice.seeded->route_ns);
            } else {
                CHECK_FALSE(choice.seed_to_fallback_ns.has_value());
            }
            if (choice.kept == "seeded") {
                CHECK(choice.has_seed);
                REQUIRE(choice.seeded.has_value());
                CHECK_FALSE(choice.whole.has_value());
                kept_seed = true;
            }
        }
        CHECK(kept_seed);
        CHECK(work == phase->expansions);
    }
    CHECK(r.connections_routed == 6);
    CHECK(verify_routes(b, r, opts()).empty());
}

namespace {
// tests/fixtures/rejected-seed.dsn with W's class clearance (720 um there) set to `clearance_um`.
// T's first connection runs 1000 um centre to centre from W (750 um copper gap).
Board seed_board(int clearance_um) {
    std::string dsn = read_file(KR_REJECTED_SEED_DSN);
    const std::string old_rule = "(rule (width 250) (clearance 720)))";
    const auto at = dsn.find(old_rule);
    REQUIRE(at != std::string::npos);
    dsn.replace(at, old_rule.size(), "(rule (width 250) (clearance " + std::to_string(clearance_um) + ")))");
    return read_dsn(dsn);
}
RouteResult route_seed_board(const Board& board, const RouterOptions& o) {
    const RouteResult result = route_board(board, o);
    REQUIRE_FALSE(result.stopped_early);
    return result;
}
RouterOptions seed_opts() {
    RouterOptions o = opts();
    o.grid_um = 50;
    o.max_iterations = 1;
    o.repair_rounds = 0;
    o.threads = 1;
    o.profile_endgame = true;
    return o;
}
const PhaseProfile& endgame_phase(const RouteResult& result) {
    const auto phase = std::find_if(result.phases.begin(), result.phases.end(),
                                    [](const PhaseProfile& p) { return p.name == "endgame"; });
    REQUIRE(phase != result.phases.end());
    REQUIRE(phase->endgame_attempts.has_value());
    REQUIRE(phase->endgame_attempts->size() == 1);
    return *phase;
}
}  // namespace

// Plan item 40 made the search and the conflict check agree, so the endgame no longer refuses a
// seed the search found legal; the case these two tests replace ("a rejected seed launches the
// whole-net fallback") needed that disagreement. Evidence:
// bench/sweeps/2026-11-24_item40-check-agreement/merge-main-tests.md
TEST_CASE("router: a legal seed is kept", "[router][endgame]") {
    // W's clearance 740 um: T's first connection keeps a 750 um copper gap from W (measured on
    // the session), so it is legal. The endgame keeps it and routes only the third pad.
    const Board board = seed_board(740);
    const RouterOptions o = seed_opts();
    const RouteResult result = route_seed_board(board, o);
    const PhaseProfile& phase = endgame_phase(result);
    const auto& pair = phase.endgame_attempts->front();
    CHECK(pair.net == board.net_index("T"));
    CHECK(pair.has_seed);
    REQUIRE(pair.seeded.has_value());
    CHECK_FALSE(pair.whole.has_value());
    CHECK_FALSE(pair.seed_to_fallback_ns.has_value());
    CHECK(pair.kept == "seeded");
    CHECK(pair.seeded->expansions > 0);
    CHECK(pair.seeded->expansions == phase.expansions);
    CHECK(result.connections_routed == result.connections);
    CHECK(copper_connected(board, result, board.net_index("T")));
    CHECK(copper_connected(board, result, board.net_index("W")));
    CHECK(verify_routes(board, result, o).empty());
}

TEST_CASE("router: with no clean seed, the whole net is routed", "[router][endgame]") {
    // W's clearance 760 um, the first value above the 750 um gap: the same first connection
    // now breaks the rule, so T has no clean connection to keep and is routed as a whole net.
    const Board board = seed_board(760);
    const RouterOptions o = seed_opts();
    const RouteResult result = route_seed_board(board, o);
    const PhaseProfile& phase = endgame_phase(result);
    const auto& pair = phase.endgame_attempts->front();
    CHECK(pair.net == board.net_index("T"));
    CHECK_FALSE(pair.has_seed);
    CHECK_FALSE(pair.seeded.has_value());
    REQUIRE(pair.whole.has_value());
    CHECK_FALSE(pair.seed_to_fallback_ns.has_value());
    CHECK(pair.kept == "whole");
    CHECK(pair.whole->expansions > 0);
    CHECK(pair.whole->expansions == phase.expansions);
    CHECK(result.connections == 5);
    CHECK(result.connections_routed == 5);
    CHECK(copper_connected(board, result, board.net_index("T")));
    CHECK(copper_connected(board, result, board.net_index("W")));
    CHECK(verify_routes(board, result, o).empty());
}

TEST_CASE("router: a cancel in the endgame keeps only clean connections", "[router][endgame]") {
    // Plan item 4 moved the endgame into settle_conflicts; its third step (keep just the clean
    // connections, seed_state) had no test. With the run cancelled as the endgame starts, the
    // two reroutes are skipped, so each conflicting net with a clean part must be trimmed to it,
    // and the result must still be legal and connected as far as it goes.
    BoardSpec s;
    for (int k = 0; k < 4; ++k) {
        s.comps.push_back({"TP1", "H" + std::to_string(k), 1500.0 + k * 3000, 5000.0});
        s.comps.push_back({"TP1", "V" + std::to_string(k), 6000.0, 1500.0 + k * 2500});
    }
    s.nets.push_back({"H", {"H0-1", "H1-1", "H2-1", "H3-1"}});
    s.nets.push_back({"V", {"V0-1", "V1-1", "V2-1", "V3-1"}});
    Board b = read_dsn(make_dsn(s));
    RouterOptions o = opts();
    o.max_iterations = 1;
    std::atomic<bool> stop{false};  // cancel may be polled from a worker thread
    o.cancel = [&] { return stop.load(); };
    // Ask at every check: with the default 100 ms between polls the endgame's first check
    // would see the cancel only if the clock had moved on, and the test would depend on it.
    o.cancel_poll_ms = 0;
    o.progress = [&](const Progress& p) {
        if (p.phase == "endgame") stop.store(true);
    };
    o.profile_endgame = true;
    RouteResult r = route_board(b, o);
    auto phase = std::find_if(r.phases.begin(), r.phases.end(), [](const PhaseProfile& p) { return p.name == "endgame"; });
    REQUIRE(phase != r.phases.end());
    REQUIRE(phase->endgame_attempts.has_value());
    REQUIRE_FALSE(phase->endgame_attempts->empty());
    for (const EndgameChoice& choice : *phase->endgame_attempts) {
        CHECK_FALSE(choice.seeded.has_value());
        CHECK_FALSE(choice.whole.has_value());
        CHECK_FALSE(choice.seed_to_fallback_ns.has_value());
        CHECK((choice.kept == "trimmed" || choice.kept == "removed"));
    }
    for (const auto& n : r.notes) UNSCOPED_INFO(n);
    CHECK(has_note(r, "cancelled"));
    CHECK(has_note(r, "lost only their conflicting connections"));
    CHECK_FALSE(has_note(r, "kept their clean connections"));  // step 1 was skipped
    CHECK(r.connections_routed > 0);
    CHECK(r.connections_routed < 6);
    CHECK(verify_routes(b, r, opts()).empty());
    CHECK(r.nets_dropped_by_verifier == 0);
    for (int n : {b.net_index("H"), b.net_index("V")})
        if (r.nets[n].complete()) CHECK(copper_connected(b, r, n));
}

TEST_CASE("router: clean-up never makes the routing worse", "[router]") {
    BoardSpec s;
    for (int k = 0; k < 4; ++k) {
        s.comps.push_back({"TP1", "H" + std::to_string(k), 1500.0 + k * 3000, 5000.0});
        s.comps.push_back({"TP1", "V" + std::to_string(k), 6000.0, 1500.0 + k * 2500});
        s.comps.push_back({"TP1", "W" + std::to_string(k), 4000.0 + k * 1500, 1000.0});
        s.comps.push_back({"TP1", "X" + std::to_string(k), 9000.0 - k * 1500, 9000.0});
    }
    s.nets.push_back({"H", {"H0-1", "H1-1", "H2-1", "H3-1"}});
    s.nets.push_back({"V", {"V0-1", "V1-1", "V2-1", "V3-1"}});
    for (int k = 0; k < 4; ++k)
        s.nets.push_back({"D" + std::to_string(k), {"W" + std::to_string(k) + "-1", "X" + std::to_string(k) + "-1"}});
    Board b = read_dsn(make_dsn(s));
    auto vias = [](const RouteResult& r) {
        std::size_t v = 0;
        for (const auto& n : r.nets) v += n.vias.size();
        return v;
    };
    for (int iters : {1, 40}) {
        RouterOptions o = opts();
        o.wide_batch = false;
        o.max_iterations = iters;
        o.cleanup = false;
        RouteResult off = route_board(b, o);
        o.cleanup = true;
        RouteResult on = route_board(b, o);
        for (const auto& n : on.notes) INFO(n);
        CHECK(on.connections_routed >= off.connections_routed);
        CHECK(vias(on) <= vias(off));
        o.profile_residual = true;
        const auto traced = route_board(b, o);
        std::ostringstream baseline, measured;
        write_ses(baseline, b, on, "s", "s.dsn");
        write_ses(measured, b, traced, "s", "s.dsn");
        CHECK(measured.str() == baseline.str());
        CHECK(traced.expansions == on.expansions);
        CHECK(traced.work.stamps == on.work.stamps);
        CHECK(traced.work.conflict_checks == on.work.conflict_checks);
        const auto phase = std::find_if(traced.phases.begin(), traced.phases.end(),
                                        [](const auto& p) { return p.name == "cleanup"; });
        REQUIRE(phase != traced.phases.end());
        REQUIRE(phase->cleanup_choices.has_value());
        CHECK(phase->cleanup_choices->size() == static_cast<std::size_t>(traced.nets_to_route));
        int commits = 0;
        long long work = 0;
        for (const auto& c : *phase->cleanup_choices) {
            CHECK(c.revision == commits);
            if (c.outcome == "committed") {
                ++commits;
                CHECK(c.proposed_routed >= c.old_routed);
                CHECK(c.proposed_vias <= c.old_vias);
                CHECK(c.rollback_ns == 0);
            }
            work += c.expansions;
        }
        CHECK(work == phase->expansions);
        if (iters == 1) CHECK(commits > 0);
        for (std::size_t n = 0; n < traced.nets.size(); ++n)
            if (traced.nets[n].complete()) CHECK(copper_connected(b, traced, static_cast<int>(n)));
        if (iters == 1) CHECK(vias(on) < vias(off));  // one unpriced pass leaves a via it doesn't need
        CHECK(verify_routes(b, on, opts()).empty());
        UNSCOPED_INFO("iters " << iters << ": vias " << vias(off) << " -> " << vias(on) << ", routed " << off.connections_routed
                                << " -> " << on.connections_routed);
    }
}

TEST_CASE("router: a batched net that must leave its window is rerouted alone", "[router]") {
    // A wall on every layer between A and B leaves a gap far outside their window; C-D is an
    // independent net in the same batch. A-B can't route clipped, so it is deferred.
    BoardSpec s;
    s.w = 60000;
    s.h = 20000;
    s.comps = {{"TP1", "A", 5000, 2000}, {"TP1", "B", 15000, 2000}, {"TP1", "C", 40000, 2000}, {"TP1", "D", 50000, 2000}};
    s.nets = {{"AB", {"A-1", "B-1"}}, {"CD", {"C-1", "D-1"}}};
    s.extra_structure = "    (keepout \"\" (polygon signal 0  9500 -100 10500 -100 10500 16000 9500 16000))\n";
    Board b = read_dsn(make_dsn(s));
    RouterOptions o = opts();
    o.threads = 2;
    RouteResult two = route_board(b, o);
    CHECK(two.connections_routed == 2);
    CHECK(verify_routes(b, two, opts()).empty());
    o.threads = 1;
    RouteResult one = route_board(b, o);
    REQUIRE(one.nets.size() == two.nets.size());
    for (std::size_t i = 0; i < one.nets.size(); ++i) {
        REQUIRE(one.nets[i].wires.size() == two.nets[i].wires.size());
        for (std::size_t w = 0; w < one.nets[i].wires.size(); ++w) CHECK(one.nets[i].wires[w].pts.size() == two.nets[i].wires[w].pts.size());
    }
    o.batch_size = 1;  // sequential: nothing is clipped, same completion
    CHECK(route_board(b, o).connections_routed == 2);
}

TEST_CASE("router: no-sharing reroutes don't clash on dense random boards", "[router]") {
    // Dense random boards, some with a wider, higher-clearance class, and little negotiation:
    // the endgame has plenty to settle. A no-sharing reroute must be legal in exactly the
    // sense the conflict count checks, so none is rejected as a clash, and all stay clean.
    int rerouted = 0;
    for (int seed = 0; seed < 16; ++seed) {
        std::mt19937 rng(static_cast<unsigned>(seed));
        BoardSpec s;
        s.w = 16000;
        s.h = 12000;
        s.layers = 1 + seed % 2;
        int nnets = 4 + static_cast<int>(rng() % 4), k = 0;
        for (int n = 0; n < nnets; ++n) {
            int np = 2 + static_cast<int>(rng() % 4);
            krtest::NetDef nd{"N" + std::to_string(n), {}};
            for (int p = 0; p < np; ++p) {
                std::string ref = "P" + std::to_string(k++);
                double x = 1500 + static_cast<double>(rng() % 26) * 500, y = 1500 + static_cast<double>(rng() % 18) * 500;
                s.comps.push_back({"SMD1", ref, x, y});
                nd.pins.push_back(ref + "-1");
            }
            s.nets.push_back(nd);
        }
        if (seed % 3 != 0) s.classes = "    (class wide N0 N2 (rule (width 400) (clearance 300)))\n";
        Board b = read_dsn(make_dsn(s));
        for (int iters : {1, 2, 3}) {
            RouterOptions o = opts();
            o.max_iterations = iters;
            RouteResult r = route_board(b, o);
            INFO("seed " << seed << " iters " << iters);
            for (const auto& n : r.notes) INFO(n);
            CHECK(verify_routes(b, r, opts()).empty());
            CHECK(r.nets_dropped_by_verifier == 0);
            CHECK_FALSE(has_note(r, "lost only their conflicting connections"));
            CHECK_FALSE(has_note(r, "clashed and were removed"));
            rerouted += has_note(r, "rerouted without sharing") ? 1 : 0;
        }
    }
    CHECK(rerouted > 10);  // the endgame really ran
}

TEST_CASE("router: skipped pour nets get a via into their plane", "[router]") {
    // GND pours over B.Cu; its SMD pads on F.Cu need a stub and via, its THT pad doesn't.
    // A window in the pour next to U1 forces that via further away.
    BoardSpec s;
    s.comps = {{"SMD1", "U1", 5000, 5000}, {"SMD1", "U2", 12000, 3000}, {"TP1", "J1", 15000, 7000},
               {"SMD1", "S1", 9000, 5000}, {"SMD1", "S2", 9000, 8000}};
    s.nets = {{"GND", {"U1-1", "U2-1", "J1-1"}}, {"SIG", {"S1-1", "S2-1"}}};
    s.extra_structure =
        "    (plane GND (polygon B.Cu 0  100 100  19900 100  19900 9900  100 9900)"
        " (window (polygon B.Cu 0  3500 3500  6500 3500  6500 6500  3500 6500)))\n";
    Board b = read_dsn(make_dsn(s));
    const int gnd = b.net_index("GND");
    RouterOptions o = opts();
    o.skip_nets = {"GND"};
    RouteResult r = route_board(b, o);
    CHECK(r.nets[gnd].connections == 2);
    CHECK(r.nets[gnd].connections_routed == 2);
    REQUIRE(r.nets[gnd].vias.size() == 2);
    for (const auto& v : r.nets[gnd].vias) {
        CHECK(point_in_polygon(v.pos, b.planes[0].outline));
        CHECK_FALSE(point_in_polygon(v.pos, b.planes[0].windows[0]));
        // far enough inside the window's edge for the pour to reach the via
        double d = 1e300;
        const auto& w = b.planes[0].windows[0];
        for (std::size_t i = 0; i < w.size(); ++i) d = std::min(d, dist_point_shape(v.pos, Shape::capsule(w[i], w[(i + 1) % w.size()], 0)));
        CHECK(d >= 300 - 1e-6);
    }
    CHECK(r.nets[b.net_index("SIG")].complete());
    CHECK(verify_routes(b, r, opts()).empty());
    CHECK(r.nets_skipped == 1);

    o.plane_fanout_um = 0;  // off: the net is just skipped
    RouteResult off = route_board(b, o);
    CHECK(off.nets[gnd].wires.empty());
    CHECK(off.nets[gnd].vias.empty());
    CHECK(off.nets[gnd].connections == 0);

    o.plane_fanout_um = 3000;
    o.skip_nets.clear();  // not skipped: routed as a normal tree, planes ignored
    RouteResult normal = route_board(b, o);
    CHECK(normal.nets[gnd].connections == 2);
    CHECK(normal.nets[gnd].complete());
}

TEST_CASE("router: big grids search inside coarse corridors", "[router]") {
    // A 20 um grid on a 40 x 20 mm board is 2000 x 1000 cells per layer, big enough for
    // corridors. A wall on every layer forces a long detour through a gap near the top.
    BoardSpec s;
    s.w = 40000;
    s.h = 20000;
    s.comps = {{"TP1", "A", 5000, 3000}, {"TP1", "B", 35000, 3000}, {"TP1", "C", 5000, 17000}, {"TP1", "D", 9000, 17000}};
    s.nets = {{"AB", {"A-1", "B-1"}}, {"CD", {"C-1", "D-1"}}};
    s.extra_structure = "    (keepout \"\" (polygon signal 0  19500 -100 20500 -100 20500 15000 19500 15000))\n";
    Board b = read_dsn(make_dsn(s));
    RouterOptions o = opts();
    o.grid_um = 20;
    RouteResult r = route_board(b, o);
    for (const auto& n : r.notes) UNSCOPED_INFO(n);
    CHECK(r.connections_routed == 2);
    CHECK(has_note(r, "coarse-grid corridors"));
    CHECK(verify_routes(b, r, opts()).empty());
    // The coarse searches count in the work totals, which stay independent of the threads.
    o.threads = 1;
    RouteResult r1 = route_board(b, o);
    o.threads = 4;
    RouteResult r4 = route_board(b, o);
    CHECK(r1.expansions == r4.expansions);
    CHECK(r1.searches == r4.searches);
    o.threads = 0;

    // A pad boxed in on every layer: the corridor and the fine search both fail cleanly.
    s.extra_structure =
        "    (keepout \"\" (polygon signal 0  19500 -100 20500 -100 20500 15000 19500 15000))\n"
        "    (keepout \"\" (path signal 300  3000 1000 7000 1000 7000 5000 3000 5000 3000 1000))\n";
    Board boxed = read_dsn(make_dsn(s));
    RouteResult rb = route_board(boxed, o);
    CHECK_FALSE(rb.nets[boxed.net_index("AB")].complete());
    CHECK(rb.nets[boxed.net_index("CD")].complete());
    CHECK(verify_routes(boxed, rb, opts()).empty());
}

TEST_CASE("router: plane fan-out respects distance, single pads and the pour layer", "[router]") {
    BoardSpec s;
    s.comps = {{"SMD1", "U1", 5000, 5000}, {"SMD1", "S1", 12000, 5000}, {"SMD1", "S2", 12000, 8000}};
    s.nets = {{"GND", {"U1-1"}}, {"SIG", {"S1-1", "S2-1"}}};  // a single-pad pour net
    // The pour has a window around U1 reaching 1.5 mm from its centre.
    s.extra_structure =
        "    (plane GND (polygon B.Cu 0  100 100  19900 100  19900 9900  100 9900)"
        " (window (polygon B.Cu 0  3500 3500  6500 3500  6500 6500  3500 6500)))\n";
    Board b = read_dsn(make_dsn(s));
    const int gnd = b.net_index("GND");
    RouterOptions o = opts();
    o.skip_nets = {"GND"};
    RouteResult r = route_board(b, o);
    REQUIRE(r.nets[gnd].connections == 1);
    CHECK(r.nets[gnd].connections_routed == 1);
    REQUIRE(r.nets[gnd].vias.size() == 1);
    const Pad& u1 = b.pads[b.nets[gnd].pads[0]];
    double d = 1e300;
    for (const auto& cs : u1.copper) d = std::min(d, dist_point_shape(r.nets[gnd].vias[0].pos, cs.shape));
    CHECK(d <= o.plane_fanout_um);
    for (const auto& w : r.nets[gnd].wires) CHECK(w.layer != b.layer_index("B.Cu"));  // no tracks on the pour
    CHECK(verify_routes(b, r, opts()).empty());

    // Too short a reach: every legal site is outside the window, more than 0.8 mm away.
    o.plane_fanout_um = 800;
    RouteResult near = route_board(b, o);
    CHECK(near.nets[gnd].connections == 1);
    CHECK(near.nets[gnd].connections_routed == 0);
    CHECK(near.nets[gnd].vias.empty());
    REQUIRE(near.nets[gnd].issues.size() == 1);
    CHECK(near.nets[gnd].issues[0] == "no legal via site in the pour within --plane-fanout-um: U1-1");
}

TEST_CASE("router: connection-level and whole-net negotiation both stay clean", "[router]") {
    // Crossing four-pad nets need several passes; compare the two negotiation styles.
    BoardSpec s;
    for (int k = 0; k < 4; ++k) {
        s.comps.push_back({"TP1", "H" + std::to_string(k), 1500.0 + k * 3000, 5000.0});
        s.comps.push_back({"TP1", "V" + std::to_string(k), 6000.0, 1500.0 + k * 2500});
        s.comps.push_back({"TP1", "W" + std::to_string(k), 4000.0 + k * 1500, 1000.0});
        s.comps.push_back({"TP1", "X" + std::to_string(k), 9000.0 - k * 1500, 9000.0});
    }
    s.nets.push_back({"H", {"H0-1", "H1-1", "H2-1", "H3-1"}});
    s.nets.push_back({"V", {"V0-1", "V1-1", "V2-1", "V3-1"}});
    for (int k = 0; k < 4; ++k)
        s.nets.push_back({"D" + std::to_string(k), {"W" + std::to_string(k) + "-1", "X" + std::to_string(k) + "-1"}});
    Board b = read_dsn(make_dsn(s));
    for (bool partial : {true, false}) {
        RouterOptions o = opts();
        o.partial_negotiation = partial;
        RouteResult r = route_board(b, o);
        INFO("partial " << partial);
        CHECK(r.connections_routed >= 6);
        CHECK(verify_routes(b, r, opts()).empty());
    }
}

TEST_CASE("router: progress is reported and cancel stops early", "[router]") {
    Board b = read_dsn(make_dsn(two_resistors()));
    RouterOptions o = opts();
    std::vector<std::string> phases;
    o.progress = [&](const Progress& p) {
        if (phases.empty() || phases.back() != p.phase) phases.push_back(p.phase);
        CHECK(p.seconds >= 0);
    };
    RouteResult r = route_board(b, o);
    CHECK(r.nets[0].complete());
    REQUIRE(phases.size() >= 4);
    CHECK(phases.front() == "negotiate");
    CHECK(std::find(phases.begin(), phases.end(), "endgame") != phases.end());
    CHECK(std::find(phases.begin(), phases.end(), "verify") != phases.end());
    CHECK(phases.back() == "done");

    RouterOptions c = opts();
    int polls = 0;
    c.cancel = [&]() {
        ++polls;
        return true;
    };
    RouteResult rc = route_board(b, c);
    CHECK(polls >= 1);
    CHECK(has_note(rc, "cancelled"));
    CHECK(rc.stopped_early);
    CHECK_FALSE(r.stopped_early);
    CHECK_FALSE(has_note(rc, "time limit reached"));
    CHECK_FALSE(rc.nets[0].complete());
    CHECK(verify_routes(b, rc, opts()).empty());
}

TEST_CASE("router: cancel is asked no more often than cancel_poll_ms", "[router]") {
    // Counts calls, not time. A cancel that never says stop is asked at every check with an
    // interval of 0, and at most once in a run far shorter than a one-hour interval (not at all
    // when the machine's steady clock is still under an hour). Neither changes the routing.
    Board b = read_dsn(make_dsn(two_resistors()));
    auto polls_with = [&](int interval_ms, RouteResult& out) {
        RouterOptions o = opts();
        std::atomic<int> polls{0};
        o.cancel = [&] {
            ++polls;
            return false;
        };
        o.cancel_poll_ms = interval_ms;
        out = route_board(b, o);
        return polls.load();
    };
    RouteResult every, rare, never;
    const int n_every = polls_with(0, every);
    const int n_rare = polls_with(3600 * 1000, rare);
    CHECK(n_every > 1);
    CHECK(n_rare <= 1);
    CHECK(polls_with(-5, never) == n_every);  // below zero means the same as zero
    for (const RouteResult* r : {&every, &rare, &never}) {
        CHECK(r->nets[0].complete());
        CHECK_FALSE(r->stopped_early);
        CHECK(r->expansions == every.expansions);
        CHECK(verify_routes(b, *r, opts()).empty());
        CHECK(copper_connected(b, *r, 0));
    }
}

TEST_CASE("router: max_expansions stops a run at a count of work, the same each time", "[router]") {
    // Plan item 88. The limit is a count of A* expansions, so nothing here waits for a clock:
    // a run that reaches it stops at the same place each time, which is what fuzz/fuzz_dsn.cpp
    // needs of a limit. Crossing nets, so that the work is spread over several passes.
    BoardSpec s;
    for (int k = 0; k < 4; ++k) {
        s.comps.push_back({"TP1", "H" + std::to_string(k), 1500.0 + k * 3000, 5000.0});
        s.comps.push_back({"TP1", "V" + std::to_string(k), 6000.0, 1500.0 + k * 2500});
        s.comps.push_back({"TP1", "W" + std::to_string(k), 4000.0 + k * 1500, 1000.0});
        s.comps.push_back({"TP1", "X" + std::to_string(k), 9000.0 - k * 1500, 9000.0});
    }
    s.nets.push_back({"H", {"H0-1", "H1-1", "H2-1", "H3-1"}});
    s.nets.push_back({"V", {"V0-1", "V1-1", "V2-1", "V3-1"}});
    for (int k = 0; k < 4; ++k)
        s.nets.push_back({"D" + std::to_string(k), {"W" + std::to_string(k) + "-1", "X" + std::to_string(k) + "-1"}});
    Board b = read_dsn(make_dsn(s));
    auto limited = [&](long long limit) {
        RouterOptions o = opts();
        o.threads = 1;
        o.max_expansions = limit;
        return o;
    };
    auto session = [&](const RouteResult& r) {
        std::ostringstream out;
        write_ses(out, b, r, "s", "s.dsn");
        return out.str();
    };
    auto check_copper = [&](const RouteResult& r) {
        CHECK(verify_routes(b, r, opts()).empty());
        for (std::size_t i = 0; i < r.nets.size(); ++i)
            if (r.nets[i].complete()) CHECK(copper_connected(b, r, static_cast<int>(i)));
    };
    const RouteResult whole = route_board(b, limited(0));
    REQUIRE_FALSE(whole.stopped_early);
    REQUIRE(whole.expansions > 1000);
    check_copper(whole);
    // A limit the run does not reach changes nothing, and one below zero is no limit.
    for (long long limit : {1LL << 60, -1LL}) {
        const RouteResult r = route_board(b, limited(limit));
        INFO("limit " << limit);
        CHECK_FALSE(r.stopped_early);
        CHECK(r.expansions == whole.expansions);
        CHECK(session(r) == session(whole));
    }
    // The first search passes a limit of 1, and the run stops at the next check: it is
    // reported as a cancel, and what it kept is legal.
    const RouteResult first = route_board(b, limited(1));
    CHECK(first.stopped_early);
    CHECK(has_note(first, "cancelled"));
    CHECK_FALSE(has_note(first, "time limit reached"));
    CHECK(first.expansions >= 1);
    CHECK(first.expansions < whole.expansions);
    CHECK(first.connections_routed < whole.connections_routed);
    check_copper(first);
    // Part of the way: more work than that, less than the whole run, and the same run twice.
    const long long part = whole.expansions / 4;
    const RouteResult once = route_board(b, limited(part)), again = route_board(b, limited(part));
    CHECK(once.stopped_early);
    CHECK(again.stopped_early);
    CHECK(once.expansions >= part);
    CHECK(once.expansions > first.expansions);
    CHECK(once.expansions < whole.expansions);
    CHECK(once.expansions == again.expansions);
    CHECK(once.connections_routed == again.connections_routed);
    CHECK(session(once) == session(again));
    check_copper(once);
    // More than one routing thread is refused: where such a run stops would depend on timing.
    // Without a limit, the same options route.
    auto refused = [&](void (*set)(RouterOptions&)) {
        RouterOptions o = limited(part);
        set(o);
        CHECK_THROWS_AS(route_board(b, o), std::invalid_argument);
        o.max_expansions = 0;
        CHECK_NOTHROW(route_board(b, o));
    };
    refused([](RouterOptions& o) { o.threads = 2; });
    refused([](RouterOptions& o) { o.threads = 0; });
    refused([](RouterOptions& o) { o.portfolio = 2; });
    refused([](RouterOptions& o) { o.speculate = 2; });
}

TEST_CASE("router: a wider class passes between 0.1-inch pins where it exactly fits", "[router]") {
    // A column of 1.4 mm pins at 2.54 mm pitch (other nets) blocks the board apart from the
    // gaps between pins. A 0.5 mm track at 0.254 mm clearance needs 1.028 mm of the 1.14 mm
    // gap: it fits exactly, though not with the padded disk the grid uses for wider classes.
    BoardSpec s;
    s.width = 400;
    s.clearance = 254;
    s.extra_library =
        "    (image P14 (pin Round[A]Pad_1400_um 1 0 0))\n"
        "    (padstack Round[A]Pad_1400_um (shape (circle F.Cu 1400)) (shape (circle B.Cu 1400)) (attach off))\n";
    for (int k = 0; k < 4; ++k) s.comps.push_back({"P14", "W" + std::to_string(k), 10000, 1270.0 + 2540 * k});
    s.comps.push_back({"TP1", "A", 4000, 5080});
    s.comps.push_back({"TP1", "B", 16000, 5080});
    s.comps.push_back({"TP1", "C", 3000, 1500});
    s.comps.push_back({"TP1", "D", 6000, 1500});
    // SIG keeps the 0.4 mm default class routable, so PWR is the wider class.
    s.nets = {{"PWR", {"A-1", "B-1"}}, {"SIG", {"C-1", "D-1"}}};
    for (int k = 0; k < 4; ++k) s.nets.push_back({"W" + std::to_string(k), {"W" + std::to_string(k) + "-1"}});
    s.classes = "    (class power PWR (rule (width 500) (clearance 254)))\n";
    Board b = read_dsn(make_dsn(s));
    RouterOptions o = opts();
    o.neckdown_um = 0;  // full width all the way: no narrowing allowed
    RouteResult r = route_board(b, o);
    REQUIRE(r.nets[0].complete());
    for (const auto& w : r.nets[0].wires) CHECK(w.width == Catch::Approx(500));
    CHECK(verify_routes(b, r, opts()).empty());
}

TEST_CASE("router: exact checks see obstacles with a large clearance", "[router]") {
    // PWR is a wider class, so near obstacles its moves are checked exactly. The HV pad's net
    // demands 1.5 mm, more than the exact check's query used to reach: it has to be seen.
    BoardSpec s;
    s.width = 400;
    s.clearance = 254;
    s.comps = {{"TP1", "A", 3000, 5000}, {"TP1", "B", 17000, 5000}, {"TP1", "X", 10000, 6600},
               {"TP1", "C", 3000, 1200}, {"TP1", "D", 6000, 1200}};
    s.nets = {{"PWR", {"A-1", "B-1"}}, {"SIG", {"C-1", "D-1"}}, {"HV", {"X-1"}}};
    s.classes =
        "    (class power PWR (rule (width 500) (clearance 254)))\n"
        "    (class hv HV (rule (width 400) (clearance 1500)))\n";
    Board b = read_dsn(make_dsn(s));
    RouteResult r = route_board(b, opts());
    for (const auto& n : r.notes) UNSCOPED_INFO(n);
    CHECK(r.nets_dropped_by_verifier == 0);
    CHECK(r.nets[0].complete());
    CHECK(verify_routes(b, r, opts()).empty());
}

namespace {
const UnroutedExplain* find_explain(const NetRoute& n, const std::string& kind) {
    for (const auto& e : n.explain)
        if (e.kind == kind) return &e;
    return nullptr;
}
}  // namespace

TEST_CASE("router: explain-unrouted names the net in the way", "[router][explain]") {
    // One layer, no vias: two crossing nets, so exactly one routes and the other is blocked by it.
    BoardSpec s;
    s.layers = 1;
    s.with_via = false;
    s.comps = {{"TP1", "A1", 3000, 3000}, {"TP1", "A2", 17000, 7000}, {"TP1", "B1", 3000, 7000}, {"TP1", "B2", 17000, 3000}};
    s.nets = {{"A", {"A1-1", "A2-1"}}, {"B", {"B1-1", "B2-1"}}};
    s.extra_structure =
        "    (keepout \"\" (polygon F.Cu 0  -10 -10 20010 -10 20010 2000 -10 2000))\n"
        "    (keepout \"\" (polygon F.Cu 0  -10 8000 20010 8000 20010 10010 -10 10010))\n";
    Board b = read_dsn(make_dsn(s));
    RouterOptions o = opts();
    o.max_iterations = 4;
    RouteResult plain = route_board(b, o);
    o.explain_unrouted = true;
    RouteResult r = route_board(b, o);
    REQUIRE(r.connections_routed == 1);
    // Diagnostics never change the routing.
    CHECK(r.connections_routed == plain.connections_routed);
    for (std::size_t i = 0; i < r.nets.size(); ++i) {
        CHECK(r.nets[i].wires.size() == plain.nets[i].wires.size());
        CHECK(r.nets[i].issues == plain.nets[i].issues);
        CHECK(plain.nets[i].explain.empty());
    }
    const int lost = r.nets[0].complete() ? 1 : 0;
    const int won = 1 - lost;
    const NetRoute& n = r.nets[static_cast<std::size_t>(lost)];
    REQUIRE(n.explain.size() == 1);
    const UnroutedExplain& e = n.explain[0];
    CHECK(e.kind == "blocked by other nets");
    CHECK((e.pad == "A2-1" || e.pad == "A1-1" || e.pad == "B1-1" || e.pad == "B2-1"));
    CHECK(e.stage == n.issues[0].substr(0, e.stage.size()));
    CHECK(e.conflict_cells > 0);
    CHECK(e.path_mm > 10);
    CHECK(e.path_vias == 0);
    REQUIRE(e.blockers.size() == 1);
    CHECK(e.blockers[0].net == b.nets[static_cast<std::size_t>(won)].name);
    CHECK(e.blockers[0].cells > 0);
    CHECK(r.nets[static_cast<std::size_t>(won)].explain.empty());  // complete nets have none
    CHECK(verify_routes(b, r, o).empty());
}

TEST_CASE("router: explain-unrouted tells static walls and missing terminals apart", "[router][explain]") {
    BoardSpec s;
    s.layers = 1;
    s.with_via = false;
    // P1 sits inside a closed keepout ring; P3 is under a keepout; Q1-Q2 route freely.
    s.comps = {{"TP1", "P1", 10000, 5000}, {"TP1", "P2", 3000, 5000}, {"TP1", "P3", 17000, 3000},
               {"TP1", "Q1", 3000, 8500}, {"TP1", "Q2", 17000, 8500}};
    s.nets = {{"P", {"P2-1", "P1-1", "P3-1"}}, {"Q", {"Q1-1", "Q2-1"}}};
    s.extra_structure =
        "    (keepout \"\" (polygon F.Cu 0  7500 2500 12500 2500 12500 3000 7500 3000))\n"
        "    (keepout \"\" (polygon F.Cu 0  7500 7000 12500 7000 12500 7500 7500 7500))\n"
        "    (keepout \"\" (polygon F.Cu 0  7500 2500 8000 2500 8000 7500 7500 7500))\n"
        "    (keepout \"\" (polygon F.Cu 0  12000 2500 12500 2500 12500 7500 12000 7500))\n"
        "    (keepout \"\" (circle F.Cu 2400 17000 3000))\n";
    Board b = read_dsn(make_dsn(s));
    RouterOptions o = opts();
    o.explain_unrouted = true;
    RouteResult r = route_board(b, o);
    CHECK(r.nets[1].complete());
    const NetRoute& p = r.nets[0];
    REQUIRE(p.explain.size() == 2);
    const UnroutedExplain* wall = find_explain(p, "static");
    const UnroutedExplain* none = find_explain(p, "no terminal");
    REQUIRE(wall);
    REQUIRE(none);
    CHECK(wall->pad == "P1-1");
    CHECK(wall->blockers.empty());
    CHECK(wall->stage.find("boxed in") != std::string::npos);
    CHECK(wall->where.x == Catch::Approx(10000));
    CHECK(none->pad == "P3-1");
    CHECK(none->stage.find("no legal grid terminal") != std::string::npos);
    CHECK(verify_routes(b, r, o).empty());
}

TEST_CASE("router: explain-unrouted on plane fan-out pads", "[router][explain]") {
    BoardSpec s;
    s.comps = {{"SMD1", "U1", 10000, 5000}, {"SMD1", "U2", 4000, 5000}};
    s.nets = {{"GND", {"U1-1", "U2-1"}}};
    // A pour on B.Cu with a window around both pads: no legal via site within reach.
    s.extra_structure =
        "    (plane GND (polygon B.Cu 0  0 0 20000 0 20000 10000 0 10000)"
        " (window (polygon B.Cu 0  1000 1000 19000 1000 19000 9000 1000 9000)))\n";
    Board b = read_dsn(make_dsn(s));
    RouterOptions o = opts();
    o.skip_nets = {"GND"};
    o.plane_fanout_um = 1500;
    o.explain_unrouted = true;
    RouteResult r = route_board(b, o);
    REQUIRE(r.nets[0].connections > r.nets[0].connections_routed);
    REQUIRE(!r.nets[0].explain.empty());
    for (const auto& e : r.nets[0].explain) CHECK(e.kind == "plane fan-out");
}

TEST_CASE("router: a failed connection to a plane counts as an attempt", "[router][phase-telemetry]") {
    // No via is possible near U1, so the negotiation cannot connect it to the pour below. The second chance
    // tries it again. GND is the only net, so all counts come from the search for a plane.
    for (const bool planned : {false, true}) {
        BoardSpec s;
        s.comps = {{"SMD1", "U1", 6000, 5000}, {"SMD1", "U2", 16000, 5000}};
        s.nets = {{"GND", {"U1-1", "U2-1"}}};
        s.extra_structure = "    (via_keepout \"\" (rect signal 0 0 12000 10000))\n";
        if (!planned) s.extra_structure += "    (plane GND (polygon B.Cu 0  0 0 20000 0 20000 10000 0 10000))\n";
        const Board b = read_dsn(make_dsn(s));
        RouterOptions o = opts();
        if (planned) o.plane_specs = {"GND:B.Cu"};
        else o.skip_nets = {"GND"};
        const RouteResult r = route_board(b, o);
        INFO("planned plane: " << planned);
        const auto sc = std::find_if(r.phases.begin(), r.phases.end(), [](const auto& p) { return p.name == "second chance"; });
        REQUIRE(sc != r.phases.end());
        REQUIRE(sc->connection_attempts.has_value());
        CHECK_FALSE(sc->connection_attempts->empty());
    }
}

TEST_CASE("router: rip-up repair only ever adds connections and stays clean", "[router][repair]") {
    // Dense random boards with little negotiation leave incomplete nets behind; with repair
    // on, each board routes at least as much as without, some strictly more, all clean.
    int better = 0, repaired = 0;
    for (int seed = 0; seed < 24; ++seed) {
        std::mt19937 rng(static_cast<unsigned>(seed + 100));
        BoardSpec s;
        s.w = 14000;
        s.h = 10000;
        s.layers = 1 + seed % 2;
        int nnets = 6 + static_cast<int>(rng() % 5), k = 0;
        for (int n = 0; n < nnets; ++n) {
            int np = 2 + static_cast<int>(rng() % 3);
            krtest::NetDef nd{"N" + std::to_string(n), {}};
            for (int p = 0; p < np; ++p) {
                std::string ref = "P" + std::to_string(k++);
                double x = 1500 + static_cast<double>(rng() % 22) * 500, y = 1500 + static_cast<double>(rng() % 14) * 500;
                s.comps.push_back({"SMD1", ref, x, y});
                nd.pins.push_back(ref + "-1");
            }
            s.nets.push_back(nd);
        }
        Board b = read_dsn(make_dsn(s));
        RouterOptions o = opts();
        o.max_iterations = 2;
        o.repair_rounds = 0;
        RouteResult off = route_board(b, o);
        o.repair_rounds = 3;
        RouteResult on = route_board(b, o);
        INFO("seed " << seed);
        CHECK(on.connections_routed >= off.connections_routed);
        CHECK(verify_routes(b, on, opts()).empty());
        CHECK(on.nets_dropped_by_verifier == 0);
        better += on.connections_routed > off.connections_routed ? 1 : 0;
        repaired += has_note(on, "ripping up and rerouting") ? 1 : 0;
        CHECK(has_note(off, "ripping up and rerouting") == false);
    }
    CHECK(repaired > 0);
    CHECK(better > 0);
}

TEST_CASE("router: repair is deterministic and independent of the thread count", "[router][repair]") {
    std::mt19937 rng(7);
    BoardSpec s;
    s.w = 14000;
    s.h = 10000;
    s.layers = 2;
    int k = 0;
    for (int n = 0; n < 10; ++n) {
        krtest::NetDef nd{"N" + std::to_string(n), {}};
        for (int p = 0; p < 3; ++p) {
            std::string ref = "P" + std::to_string(k++);
            s.comps.push_back({"SMD1", ref, 1500 + static_cast<double>(rng() % 22) * 500, 1500 + static_cast<double>(rng() % 14) * 500});
            nd.pins.push_back(ref + "-1");
        }
        s.nets.push_back(nd);
    }
    Board b = read_dsn(make_dsn(s));
    RouterOptions o = opts();
    o.max_iterations = 2;
    o.threads = 1;
    RouteResult a = route_board(b, o);
    o.threads = 4;
    RouteResult c = route_board(b, o);
    REQUIRE(a.nets.size() == c.nets.size());
    CHECK(a.connections_routed == c.connections_routed);
    CHECK(a.expansions == c.expansions);  // repair's budget is in expansions: the same for any thread count
    for (std::size_t i = 0; i < a.nets.size(); ++i) {
        REQUIRE(a.nets[i].wires.size() == c.nets[i].wires.size());
        for (std::size_t w = 0; w < a.nets[i].wires.size(); ++w) CHECK(a.nets[i].wires[w].pts.size() == c.nets[i].wires[w].pts.size());
        CHECK(a.nets[i].vias.size() == c.nets[i].vias.size());
    }
}

TEST_CASE("routed copper keeps the routed margin from routed copper, the full margin from pads", "[verify][margin]") {
    BoardSpec s = two_resistors();
    s.nets = {{"A", {"R1-2", "R2-1"}}, {"B", {"R1-1", "R2-2"}}};
    Board b = read_dsn(make_dsn(s));
    RouterOptions o = opts();  // clearance 200, margin 10, routed margin 1
    REQUIRE(o.clearance_margin_um == 10);
    REQUIRE(o.routed_margin_um == 1);
    // Two parallel 250 um tracks of different nets, centre lines 250 + 200 + gap apart.
    auto tracks = [&](double gap) {
        RouteResult r;
        r.nets.resize(b.nets.size());
        r.nets[0].wires.push_back({0, 250, {{9000, 1000}, {11000, 1000}}});
        r.nets[1].wires.push_back({0, 250, {{9000, 1000 + 450 + gap}, {11000, 1000 + 450 + gap}}});
        return verify_routes(b, r, o).empty();
    };
    CHECK(tracks(1.5));        // 201.5 um: beyond the routed margin
    CHECK_FALSE(tracks(0.5));  // 200.5 um: inside it
    CHECK(tracks(0.9995));     // 0.5 nm below the limit is within the 1 nm tolerance.
    CHECK_FALSE(tracks(0.998));  // 2 nm below the limit is outside the tolerance.
    // A via against a track: the same routed rule (via 600 um diameter at the default padstack).
    {
        RouteResult r;
        r.nets.resize(b.nets.size());
        r.nets[0].wires.push_back({0, 250, {{9000, 1000}, {11000, 1000}}});
        r.nets[1].vias.push_back({0, {10000, 1000 + 125 + 200 + 300 + 1.5}});
        CHECK(verify_routes(b, r, o).empty());
        r.nets[1].vias[0].pos.y -= 1.0;
        CHECK_FALSE(verify_routes(b, r, o).empty());
    }
    // A track against a pad still needs the full 10 um (pad R1-2: r = 800 at x = 7540).
    auto pad = [&](double gap) {
        RouteResult r;
        r.nets.resize(b.nets.size());
        double x = 7540 + 800 + 200 + 125 + gap;
        r.nets[1].wires.push_back({0, 250, {{x, 3000}, {x, 7000}}});
        return verify_routes(b, r, o).empty();
    };
    CHECK_FALSE(pad(5));
    CHECK(pad(10.5));
    // routed_margin_um above clearance_margin_um is capped at it: the full margin everywhere.
    o.routed_margin_um = 50;
    CHECK_FALSE(tracks(5));
    CHECK(tracks(10.5));
    // A negative routed margin counts as 0.
    o.routed_margin_um = -3;
    CHECK(tracks(0.5));
}

TEST_CASE("the router honours both margins on dense boards", "[router][margin]") {
    // Routed with the defaults, the result must pass the verifier at those defaults (which
    // checks routed-to-routed at the routed margin and everything else at the full margin),
    // and the routed copper must clear pads by the full margin even though tracks pack closer.
    for (int seed = 0; seed < 6; ++seed) {
        std::mt19937 rng(static_cast<unsigned>(seed + 300));
        BoardSpec s;
        s.w = 14000;
        s.h = 10000;
        s.layers = 2;
        int k = 0;
        for (int n = 0; n < 8; ++n) {
            krtest::NetDef nd{"N" + std::to_string(n), {}};
            for (int p = 0; p < 3; ++p) {
                std::string ref = "P" + std::to_string(k++);
                s.comps.push_back({"SMD1", ref, 1500 + static_cast<double>(rng() % 22) * 500, 1500 + static_cast<double>(rng() % 14) * 500});
                nd.pins.push_back(ref + "-1");
            }
            s.nets.push_back(nd);
        }
        s.extra_structure = "    (keepout \"\" (rect F.Cu 6000 4000 8000 6000))\n";
        Board b = read_dsn(make_dsn(s));
        RouterOptions o = opts();
        RouteResult r = route_board(b, o);
        INFO("seed " << seed);
        CHECK(verify_routes(b, r, o).empty());
        CHECK(r.nets_dropped_by_verifier == 0);
        // With the routed margin as large as the full one, the result is still clean.
        RouterOptions full = o;
        full.routed_margin_um = full.clearance_margin_um;
        RouteResult rf = route_board(b, full);
        CHECK(verify_routes(b, rf, full).empty());
        CHECK(rf.nets_dropped_by_verifier == 0);
    }
}

TEST_CASE("router: explain-unrouted judges neck-down paths at the narrow width", "[router][explain]") {
    // One layer, no vias: a wide power net that necks down at a fine-pitch part has to cross a
    // signal net; whichever loses is blocked by the other, and the diagnosis measures the
    // power net's path at the width the search used near the part.
    BoardSpec s;
    s.layers = 1;
    s.with_via = false;
    s.width = 200;
    s.clearance = 150;
    s.extra_library =
        "    (image FP3 (pin Fine[T]Pad 1 -500 0) (pin Fine[T]Pad 2 0 0) (pin Fine[T]Pad 3 500 0))\n"
        "    (padstack Fine[T]Pad (shape (rect F.Cu -150 -500 150 500)) (attach off))\n";
    s.comps = {{"FP3", "U1", 6000, 5000}, {"TP1", "J1", 14000, 5000}, {"TP1", "X1", 10000, 2500}, {"TP1", "X2", 10000, 7500}};
    s.nets = {{"PWR", {"U1-2", "J1-1"}}, {"X", {"X1-1", "X2-1"}}};
    s.classes = "    (class power PWR (rule (width 600) (clearance 200)))\n";
    s.extra_structure =
        "    (keepout \"\" (polygon F.Cu 0  -10 -10 20010 -10 20010 2000 -10 2000))\n"
        "    (keepout \"\" (polygon F.Cu 0  -10 8000 20010 8000 20010 10010 -10 10010))\n"
        "    (keepout \"\" (polygon F.Cu 0  -10 -10 5000 -10 5000 10010 -10 10010))\n"
        "    (keepout \"\" (polygon F.Cu 0  15000 -10 20010 -10 20010 10010 15000 10010))\n";
    Board b = read_dsn(make_dsn(s));
    RouterOptions o = opts();
    o.edge_clearance_um = 100;
    o.explain_unrouted = true;
    RouteResult r = route_board(b, o);
    REQUIRE(r.connections_routed == 1);
    const std::size_t lost = r.nets[0].complete() ? 1 : 0;
    REQUIRE(r.nets[lost].explain.size() == 1);
    const UnroutedExplain& e = r.nets[lost].explain[0];
    CHECK(e.kind == "blocked by other nets");
    REQUIRE(e.blockers.size() == 1);
    CHECK(e.blockers[0].net == b.nets[1 - lost].name);
    CHECK(e.blockers[0].cells == e.conflict_cells);  // the only net in the way covers every conflict
    CHECK(verify_routes(b, r, o).empty());
}

TEST_CASE("router: explain-unrouted skips its searches once out of time", "[router][explain]") {
    BoardSpec s;
    s.layers = 1;
    s.with_via = false;
    s.comps = {{"TP1", "A1", 3000, 3000}, {"TP1", "A2", 17000, 7000}, {"TP1", "B1", 3000, 7000}, {"TP1", "B2", 17000, 3000}};
    s.nets = {{"A", {"A1-1", "A2-1"}}, {"B", {"B1-1", "B2-1"}}};
    Board b = read_dsn(make_dsn(s));
    RouterOptions o = opts();
    o.explain_unrouted = true;
    bool stop = false;
    o.cancel = [&] { return stop; };
    o.progress = [&](const Progress& p) {
        if (p.phase == "negotiate") stop = true;  // cancel after the first pass
    };
    RouteResult r = route_board(b, o);
    for (const auto& n : r.nets)
        for (const auto& e : n.explain) CHECK((e.kind == "not checked (time limit)" || e.kind == "no terminal"));
    CHECK(verify_routes(b, r, o).empty());
}

TEST_CASE("the routed margin covers the session's coordinate rounding", "[verify][margin]") {
    // A DSN in mil 10 is written back in 2.54 um steps: 1 um between tracks could round away,
    // so the margin kept is twice the unit, 5.08 um (still capped at the full margin).
    BoardSpec s = two_resistors();
    s.nets = {{"A", {"R1-2", "R2-1"}}, {"B", {"R1-1", "R2-2"}}};
    std::string dsn = make_dsn(s);
    const std::string um = "(resolution um 10)";
    dsn.replace(dsn.find(um), um.size(), "(resolution mil 10)");
    Board b = read_dsn(dsn);
    RouterOptions o = opts();
    auto tracks = [&](double gap) {
        RouteResult r;
        r.nets.resize(b.nets.size());
        r.nets[0].wires.push_back({0, 250, {{9000, 1000}, {11000, 1000}}});
        r.nets[1].wires.push_back({0, 250, {{9000, 1000 + 450 + gap}, {11000, 1000 + 450 + gap}}});
        return verify_routes(b, r, o).empty();
    };
    CHECK_FALSE(tracks(1.5));
    CHECK_FALSE(tracks(5.0));
    CHECK(tracks(5.2));
    o.clearance_margin_um = 3;  // capped at the full margin
    CHECK(tracks(3.1));
}

TEST_CASE("router: explain-unrouted attributes a vertex to every net its disk touches", "[router][explain]") {
    // One layer: a wide net W must cross a channel walled by two thin nets A and B. Its wide
    // conflict disk spans several cells per vertex; a net blocks a vertex when removing it
    // lowers the count of any of those cells, not only the maximum, so every conflicting
    // vertex is attributed to at least one net and both walls are named. Walls beside W's pads
    // close the way round them: with them open, A goes round W1 legally and W completes, clean
    // by the verifier and copper_connected() (plan item 40).
    BoardSpec s;
    s.layers = 1;
    s.with_via = false;
    s.comps = {{"SMD1", "A1", 9500, 2600}, {"SMD1", "A2", 9500, 7400}, {"SMD1", "B1", 10500, 2600},
               {"SMD1", "B2", 10500, 7400}, {"TP1", "W1", 3000, 5000}, {"TP1", "W2", 17000, 5000}};
    s.nets = {{"A", {"A1-1", "A2-1"}}, {"B", {"B1-1", "B2-1"}}, {"W", {"W1-1", "W2-1"}}};
    s.classes = "    (class wide W (rule (width 1000) (clearance 300)))\n";
    s.extra_structure =
        "    (keepout \"\" (polygon F.Cu 0  -10 -10 20010 -10 20010 2000 -10 2000))\n"
        "    (keepout \"\" (polygon F.Cu 0  -10 8000 20010 8000 20010 10010 -10 10010))\n"
        "    (keepout \"\" (polygon F.Cu 0  -10 -10 2000 -10 2000 10010 -10 10010))\n"
        "    (keepout \"\" (polygon F.Cu 0  18000 -10 20010 -10 20010 10010 18000 10010))\n";
    Board b = read_dsn(make_dsn(s));
    RouterOptions o = opts();
    o.explain_unrouted = true;
    RouteResult r = route_board(b, o);
    const int w = b.net_index("W");
    REQUIRE(r.nets[b.net_index("A")].complete());
    REQUIRE(r.nets[b.net_index("B")].complete());
    CHECK(copper_connected(b, r, b.net_index("A")));
    CHECK(copper_connected(b, r, b.net_index("B")));
    REQUIRE_FALSE(r.nets[w].complete());
    REQUIRE(r.nets[w].explain.size() == 1);
    const UnroutedExplain& e = r.nets[w].explain[0];
    CHECK(e.kind == "blocked by other nets");
    REQUIRE(e.blockers.size() == 2);
    int sum = 0;
    for (const auto& bl : e.blockers) {
        CHECK((bl.net == "A" || bl.net == "B"));
        sum += bl.cells;
    }
    CHECK(sum >= e.conflict_cells);  // no conflicting vertex goes unattributed
    CHECK(verify_routes(b, r, o).empty());
}

TEST_CASE("router: explain-unrouted finds blockers at the rim of a wide net's own disk", "[router][explain]") {
    // One layer: a very wide net W must run alongside a thin net A, never crossing it. A's
    // pads sit high, and a keepout notch forces its track down to y ~7 mm between them; W's
    // only corridor is at y ~4.8 mm. W's conflict disk reaches ~2.7 mm, so every conflicting
    // vertex of W's path lies ~2.2 mm from A's copper: further than A's own stamp reach. The
    // blocker search window has to allow for the diagnosed net's disk as well, or A is never
    // tested and W reports no blocker. A is the shorter net, so it keeps its route.
    BoardSpec s;
    s.w = 30000;
    s.h = 12000;
    s.layers = 1;
    s.with_via = false;
    s.comps = {{"SMD1", "A1", 8000, 9600}, {"SMD1", "A2", 22000, 9600}, {"SMD1", "W1", 3000, 4800},
               {"SMD1", "W2", 27000, 4800}};
    s.nets = {{"A", {"A1-1", "A2-1"}}, {"W", {"W1-1", "W2-1"}}};
    s.classes = "    (class huge W (rule (width 3000) (clearance 1500)))\n";
    s.extra_structure =
        "    (keepout \"\" (polygon F.Cu 0  -10 -10 30010 -10 30010 1000 -10 1000))\n"
        "    (keepout \"\" (polygon F.Cu 0  9000 7400 21000 7400 21000 12010 9000 12010))\n";
    Board b = read_dsn(make_dsn(s));
    RouterOptions o = opts();
    o.explain_unrouted = true;
    o.repair_rounds = 0;
    o.max_iterations = 2;  // W can't win anyway; keeps the test quick under coverage
    o.cleanup = false;
    RouteResult r = route_board(b, o);
    const int a = b.net_index("A"), w = b.net_index("W");
    REQUIRE(r.nets[a].complete());
    REQUIRE_FALSE(r.nets[w].complete());
    REQUIRE(r.nets[w].explain.size() == 1);
    const UnroutedExplain& e = r.nets[w].explain[0];
    CHECK(e.kind == "blocked by other nets");
    CHECK(e.conflict_cells > 0);
    REQUIRE(e.blockers.size() == 1);
    CHECK(e.blockers[0].net == "A");
    CHECK(e.blockers[0].cells == e.conflict_cells);
    CHECK(verify_routes(b, r, o).empty());
}

TEST_CASE("router: rule floors hold: high-voltage clearance and no neck-down below a width floor", "[router][floors]") {
    // HV net between two signal nets: a 2 mm clearance floor on its class keeps every other
    // net's copper 2 mm away, which the DSN's 0.2 mm class rule alone would not.
    BoardSpec s;
    // Pads 4 mm apart, so the floor leaves room to route all three. One layer, and a keepout
    // under A's middle pushes A up to ~2 mm from a straight HV track: without the floor that
    // is what is routed; with it HV has to bend away.
    s.comps = {{"TP1", "H1", 3000, 10000}, {"TP1", "H2", 17000, 10000}, {"TP1", "A1", 3000, 6000},
               {"TP1", "A2", 17000, 6000}, {"TP1", "B1", 3000, 14000}, {"TP1", "B2", 17000, 14000}};
    s.nets = {{"HV", {"H1-1", "H2-1"}}, {"A", {"A1-1", "A2-1"}}, {"B", {"B1-1", "B2-1"}}};
    s.classes = "    (class hv HV (rule (width 250) (clearance 200)))\n";
    s.h = 20000;
    s.layers = 1;
    s.with_via = false;
    s.extra_structure = "    (keepout \"\" (polygon F.Cu 0  8000 -10 12000 -10 12000 7500 8000 7500))\n";
    Board b = read_dsn(make_dsn(s));
    const std::vector<RuleFloor> floors = {{RuleFloor::Target::Class, "hv", 0, 2000}};
    REQUIRE(apply_rule_floors(b, floors).empty());
    RouterOptions o = opts();
    RouteResult r = route_board(b, o);
    CHECK(r.connections_routed == 3);
    CHECK(verify_routes(b, r, o).empty());
    // Closest approach of HV copper to any other net's copper, edge to edge.
    double closest = 1e300;
    const int hv = b.net_index("HV");
    for (const auto& w : r.nets[hv].wires)
        for (std::size_t n = 0; n < r.nets.size(); ++n) {
            if (static_cast<int>(n) == hv) continue;
            for (const auto& x : r.nets[n].wires)
                if (x.layer == w.layer)
                    for (std::size_t i = 0; i + 1 < w.pts.size(); ++i)
                        for (std::size_t j = 0; j + 1 < x.pts.size(); ++j)
                            closest = std::min(closest, dist_segment_segment(w.pts[i], w.pts[i + 1], x.pts[j], x.pts[j + 1]) -
                                                            w.width / 2 - x.width / 2);
        }
    CHECK(closest >= 2000);
    // Without the floor the same verifier passes copper that breaks the 2 mm rule: the floor
    // is what the verifier checks against.
    Board plain = read_dsn(make_dsn(s));
    RouteResult rp = route_board(plain, o);
    CHECK(verify_routes(plain, rp, o).empty());
    CHECK_FALSE(verify_routes(b, rp, o).empty());
}

TEST_CASE("router: a width floor stops neck-down", "[router][floors]") {
    BoardSpec s;
    s.width = 200;
    s.clearance = 150;
    s.extra_library =
        "    (image FP3 (pin Fine[T]Pad 1 -500 0) (pin Fine[T]Pad 2 0 0) (pin Fine[T]Pad 3 500 0))\n"
        "    (padstack Fine[T]Pad (shape (rect F.Cu -150 -500 150 500)) (attach off))\n";
    s.comps = {{"FP3", "U1", 6000, 5000}, {"THT2", "J1", 14000, 5000}, {"TP1", "T1", 6000, 1500}, {"TP1", "T3", 6000, 8500}};
    s.nets = {{"PWR", {"U1-2", "J1-1"}}, {"S1", {"U1-1", "T1-1"}}, {"S3", {"U1-3", "T3-1"}}};
    s.classes = "    (class power PWR (rule (width 600) (clearance 200)))\n";
    Board b = read_dsn(make_dsn(s));
    REQUIRE(route_board(b, opts()).nets[0].complete());  // necks down to 0.2 mm
    const std::vector<RuleFloor> floors = {{RuleFloor::Target::Net, "PWR", 600, 0}};
    REQUIRE(apply_rule_floors(b, floors).empty());
    RouteResult r = route_board(b, opts());
    CHECK_FALSE(r.nets[0].complete());
    for (const auto& n : r.nets)
        for (const auto& w : n.wires)
            if (&n == &r.nets[0]) CHECK(w.width >= 600);
    CHECK(verify_routes(b, r, opts()).empty());
}

namespace {
// A 16-pin quad part at 0.5 mm pitch (pads 0.3 x 1.2 mm: 0.2 mm gaps, too narrow for a track),
// centred at (cx, cy), each pin wired to its own test point `out` mm beyond its side.
BoardSpec quad_part(double cx, double cy, double out = 6000, bool bottom_targets = false) {
    BoardSpec s;
    s.w = 30000;
    s.h = 30000;
    s.extra_library =
        "    (padstack Rect[T]Pad_300x1200_um (shape (rect F.Cu -150 -600 150 600)) (attach off))\n"
        "    (padstack Rect[T]Pad_1200x300_um (shape (rect F.Cu -600 -150 600 150)) (attach off))\n";
    if (bottom_targets)
        s.extra_library += "    (image BOT1 (pin Rect[B]Pad_400_um 1 0 0))\n"
                           "    (padstack Rect[B]Pad_400_um (shape (rect B.Cu -200 -200 200 200)) (attach off))\n";
    std::ostringstream img;
    img << "    (image QUAD16";
    const double off[4] = {-750, -250, 250, 750};
    int pin = 1;
    for (int side = 0; side < 4; ++side)
        for (double o : off) {
            const bool vert = side < 2;  // top/bottom rows: pads stand vertically
            const double x = vert ? o : (side == 2 ? -2500 : 2500), y = vert ? (side == 0 ? 2500 : -2500) : o;
            img << " (pin " << (vert ? "Rect[T]Pad_300x1200_um " : "Rect[T]Pad_1200x300_um ") << pin++ << " " << x << " " << y << ")";
        }
    img << ")\n";
    s.extra_library += img.str();
    s.comps.push_back({"QUAD16", "U1", cx, cy});
    pin = 1;
    for (int side = 0; side < 4; ++side)
        for (double o : off) {
            const bool vert = side < 2;
            const double x = cx + (vert ? o * 3 : (side == 2 ? -2500 - out : 2500 + out));
            const double y = cy + (vert ? (side == 0 ? 2500 + out : -2500 - out) : o * 3);
            const std::string tp = "T" + std::to_string(pin);
            s.comps.push_back({bottom_targets ? "BOT1" : "SMD1", tp, x, y});
            s.nets.push_back({"N" + std::to_string(pin), {"U1-" + std::to_string(pin), tp + "-1"}});
            ++pin;
        }
    return s;
}
}  // namespace

TEST_CASE("router: board-covering rules on fine-pitch pins with and without escape planning", "[router][escape][large-rule]") {
    BoardSpec s = quad_part(15000, 15000);
    s.nets.resize(2);
    s.width = 100000;
    s.clearance = 100000;
    const Board b = read_dsn(make_dsn(s));
    for (bool planner : {false, true}) {
        RouterOptions o = opts();
        o.grid_um = 500;
        o.escape_planner = planner;
        const RouteResult r = route_board(b, o);
        REQUIRE(r.grid_um == o.grid_um);
        REQUIRE(r.grid_nx == 65);
        REQUIRE(r.grid_ny == 65);
        REQUIRE(r.connections == 2);
        CHECK(has_note(r, "0 of 2 fine-pitch pins given an escape via") == planner);
        CHECK(verify_routes(b, r, o).empty());
        for (std::size_t n = 0; n < r.nets.size(); ++n)
            if (r.nets[n].complete()) CHECK(copper_connected(b, r, static_cast<int>(n)));
    }
}

TEST_CASE("router: no escape is kept for pins existing copper already connects (review)", "[router][escape][incremental]") {
    BoardSpec s = quad_part(15000, 15000);
    // The test point first: the group's first pad is then not the pin with the escape, so it
    // holds a copy of the escape's terminals (what the review found).
    for (auto& n : s.nets) std::swap(n.pins[0], n.pins[1]);
    // Every pin already wired straight out to its test point.
    Board plain = read_dsn(make_dsn(s));
    std::ostringstream wiring;
    for (const auto& n : plain.nets) {
        const Pad& a = plain.pads[n.pads[0]];
        const Pad& t = plain.pads[n.pads[1]];
        wiring << "    (wire (path F.Cu 200 " << a.pos.x << " " << a.pos.y << " " << t.pos.x << " " << t.pos.y << ") (net "
               << n.name << "))\n";
    }
    s.wiring = wiring.str();
    s.width = 200;
    s.clearance = 150;
    Board b = read_dsn(make_dsn(s));
    RouterOptions on = opts();
    on.escape_planner = true;
    RouteResult r = route_board(b, on);
    for (const auto& n : r.notes) UNSCOPED_INFO(n);
    CHECK(r.connections_existing == 16);
    for (const auto& n : r.nets) {
        CHECK(n.wires.empty());
        CHECK(n.vias.empty());
    }
    // Escapes may be planned, but none is used: the pins are connected already.
    CHECK(has_note(r, "fine-pitch pins given an escape via"));
    CHECK(has_note(r, "escape planner: 0 escapes used"));
}

TEST_CASE("router: the escape planner gives fine-pitch pins a stub and via, kept where used", "[router][escape]") {
    Board b = read_dsn(make_dsn(quad_part(15000, 15000, 6000, /*bottom_targets=*/true)));
    CHECK(RouterOptions{}.escape_planner);
    RouterOptions off = opts();
    off.escape_planner = false;
    RouteResult r0 = route_board(b, off);
    CHECK_FALSE(has_note(r0, "escape planner"));
    RouterOptions on = opts();
    CHECK(on.escape_planner);
    on.threads = 1;
    RouteResult r1 = route_board(b, on);
    for (const auto& n : r1.notes) UNSCOPED_INFO(n);
    CHECK(has_note(r1, "fine-pitch pins given an escape via"));
    CHECK(has_note(r1, "escapes used"));
    CHECK(r1.connections_routed >= r0.connections_routed);
    // The planner's two steps are phases of their own in the profile.
    auto phase_named = [](const RouteResult& r, const std::string& name) {
        return std::any_of(r.phases.begin(), r.phases.end(), [&](const PhaseProfile& p) { return p.name == name; });
    };
    CHECK(phase_named(r1, "escape planning"));
    CHECK(phase_named(r1, "finish escapes"));
    CHECK_FALSE(phase_named(r0, "escape planning"));
    CHECK(verify_routes(b, r1, on).empty());
    // A used escape is routed copper of its net: a via a stub joins to the pin's pad.
    int vias = 0;
    for (const auto& n : r1.nets) vias += static_cast<int>(n.vias.size());
    CHECK(vias > 0);
    // The board passed in is left as it was: escapes live in the router's own copy.
    CHECK(b.fixed_wires.empty());
    CHECK(b.fixed_vias.empty());
    // Deterministic, and independent of the thread count.
    on.threads = 4;
    RouteResult r4 = route_board(b, on);
    CHECK(r4.connections_routed == r1.connections_routed);
    CHECK(r4.expansions == r1.expansions);
    for (std::size_t i = 0; i < r1.nets.size(); ++i) {
        REQUIRE(r4.nets[i].wires.size() == r1.nets[i].wires.size());
        CHECK(r4.nets[i].vias.size() == r1.nets[i].vias.size());
    }
}

TEST_CASE("router: escapes are skipped where they can't help", "[router][escape]") {
    RouterOptions on = opts();
    on.escape_planner = true;
    SECTION("one layer: no vias to escape to") {
        BoardSpec s = quad_part(15000, 15000);
        s.layers = 1;
        s.with_via = false;
        Board b = read_dsn(make_dsn(s));
        CHECK_FALSE(has_note(route_board(b, on), "escape planner"));
    }
    SECTION("parts with few pins and coarse pitch are left alone") {
        Board b = read_dsn(make_dsn(two_resistors()));
        CHECK_FALSE(has_note(route_board(b, on), "escape planner"));
    }
    SECTION("a part that is mostly boxed in keeps no escapes") {
        // Keepouts all round the part on both layers, except a narrow window: most pins find
        // no site, so the few that could are dropped too.
        BoardSpec s = quad_part(15000, 15000);
        s.extra_structure =
            "    (keepout \"\" (polygon F.Cu 0  11500 11500 18500 11500 18500 13600 11500 13600))\n"
            "    (keepout \"\" (polygon F.Cu 0  11500 16400 18500 16400 18500 18500 11500 18500))\n"
            "    (keepout \"\" (polygon F.Cu 0  11500 13600 13600 13600 13600 16400 11500 16400))\n"
            "    (keepout \"\" (polygon F.Cu 0  14200 14200 15800 14200 15800 15800 14200 15800))\n"
            "    (keepout \"\" (polygon B.Cu 0  11500 11500 18500 11500 18500 18500 11500 18500))\n";
        Board b = read_dsn(make_dsn(s));
        RouteResult r = route_board(b, on);
        CHECK(has_note(r, "escape planner: 0 of"));
        CHECK(verify_routes(b, r, on).empty());
    }
}

TEST_CASE("router: an escape starts on its pad's copper even when the pad is offset from its origin", "[router][escape]") {
    BoardSpec s = quad_part(15000, 15000);
    // Copper 0.35 mm off the pin origin along the pad's length: the origin is off the copper
    // for neither orientation's width, so shift across instead (origin outside the copper).
    const std::string from1 = "(rect F.Cu -150 -600 150 600)", to1 = "(rect F.Cu 160 -600 460 600)";
    const std::string from2 = "(rect F.Cu -600 -150 600 150)", to2 = "(rect F.Cu -600 160 600 460)";
    s.extra_library.replace(s.extra_library.find(from1), from1.size(), to1);
    s.extra_library.replace(s.extra_library.find(from2), from2.size(), to2);
    Board b = read_dsn(make_dsn(s));
    RouterOptions on = opts();
    on.escape_planner = true;
    RouteResult r = route_board(b, on);
    for (const auto& n : r.notes) UNSCOPED_INFO(n);
    REQUIRE(has_note(r, "escapes used"));
    CHECK_FALSE(has_note(r, "escape planner: 0 escapes used"));
    CHECK(verify_routes(b, r, on).empty());
    int starts = 0;
    for (std::size_t ni = 0; ni < r.nets.size(); ++ni)
        for (const auto& w : r.nets[ni].wires)
            for (int pi : b.nets[ni].pads) {
                const Pad& pad = b.pads[pi];
                if (pad.ref != "U1" || w.pts.empty() || norm(w.pts.front() - pad.pos) > 1e-6) continue;
                ++starts;  // a wire from the bare origin would be off the copper
            }
    CHECK(starts == 0);
}

TEST_CASE("router: an escape that is the only link to an overlapping pad is kept", "[router][escape]") {
    // Route once to learn where the escape vias land, then put each pin's partner on the
    // bottom layer right under its via: the pads' terminals then overlap through the escape,
    // so the connection needs no path, and the escape must be kept as its copper.
    RouterOptions on = opts();
    on.escape_planner = true;
    BoardSpec probe = quad_part(15000, 15000, 6000, /*bottom_targets=*/true);
    Board pb = read_dsn(make_dsn(probe));
    RouteResult pr = route_board(pb, on);
    BoardSpec s = quad_part(15000, 15000);
    s.extra_library += "    (image BOT1 (pin Rect[B]Pad_400_um 1 0 0))\n"
                       "    (padstack Rect[B]Pad_400_um (shape (rect B.Cu -200 -200 200 200)) (attach off))\n";
    int moved = 0;
    for (std::size_t ni = 0; ni < pb.nets.size(); ++ni) {
        if (pr.nets[ni].vias.size() != 1) continue;  // nets whose only via is their escape
        const Vec2 v = pr.nets[ni].vias[0].pos;
        const std::string tp = "T" + pb.nets[ni].name.substr(1);
        for (auto& c : s.comps)
            if (c.ref == tp) {
                c.image = "BOT1";
                c.x = v.x;
                c.y = v.y;
                ++moved;
            }
    }
    REQUIRE(moved > 0);
    Board b = read_dsn(make_dsn(s));
    RouteResult r = route_board(b, on);
    CHECK(verify_routes(b, r, on).empty());
    // Every complete net joins a top pad to a bottom pad: it can't be complete without a via.
    int checked = 0;
    for (std::size_t ni = 0; ni < b.nets.size(); ++ni) {
        bool bottom = false;
        for (int pi : b.nets[ni].pads) bottom |= b.pads[pi].ref[0] == 'T' && b.pads[pi].copper[0].layer == 1;
        if (!bottom || !r.nets[ni].complete()) continue;
        ++checked;
        CHECK(!r.nets[ni].vias.empty());
    }
    CHECK(checked > 0);
}

TEST_CASE("router: escape stubs keep the net's width when neck-down is off", "[router][escape]") {
    BoardSpec s = quad_part(15000, 15000);
    s.classes = "    (class wide N1 (rule (width 600) (clearance 200)))\n";
    Board b = read_dsn(make_dsn(s));
    RouterOptions on = opts();
    on.escape_planner = true;
    on.neckdown_um = 0;
    RouteResult r = route_board(b, on);
    for (const auto& w : r.nets[b.net_index("N1")].wires) CHECK(w.width >= 600);
    CHECK(verify_routes(b, r, on).empty());
}


TEST_CASE("router: escape copper joins what the router reports complete", "[router][escape]") {
    RouterOptions on = opts();
    on.escape_planner = true;
    SECTION("off-grid pins on a coarse grid: only cells on the stub are its terminals") {
        BoardSpec s = quad_part(15000, 15000);
        // 400 um wide pads at 500 um pitch leave a 100 um gap (<= 100 um default track width).
        const std::string f1 = "(rect F.Cu -150 -600 150 600)", t1 = "(rect F.Cu -200 -600 200 600)";
        const std::string f2 = "(rect F.Cu -600 -150 600 150)", t2 = "(rect F.Cu -600 -200 600 200)";
        s.extra_library.replace(s.extra_library.find(f1), f1.size(), t1);
        s.extra_library.replace(s.extra_library.find(f2), f2.size(), t2);
        s.width = 100;
        s.clearance = 50;
        Board b = read_dsn(make_dsn(s));
        on.grid_um = 500;
        RouteResult r = route_board(b, on);
        for (const auto& n : r.notes) UNSCOPED_INFO(n);
        REQUIRE(has_note(r, "escapes used"));
        CHECK(verify_routes(b, r, on).empty());
        int complete = 0;
        for (std::size_t ni = 0; ni < b.nets.size(); ++ni) {
            if (!r.nets[ni].complete()) continue;
            ++complete;
            INFO(b.nets[ni].name);
            CHECK(copper_connected(b, r, static_cast<int>(ni)));
        }
        CHECK(complete > 0);
    }
    SECTION("a path between two other pads that runs through the escape keeps it") {
        // N1 joins U1-1 to two bottom-layer pads either side of where its escape via lands,
        // and is rooted at them: the path between them crosses the via, which is all U1-1
        // needs, so no path ends on the escape.
        on.grid_um = 250;
        Board pb = read_dsn(make_dsn(quad_part(15000, 15000, 6000, /*bottom_targets=*/true)));
        RouteResult pr = route_board(pb, on);
        const int pn1 = pb.net_index("N1");
        REQUIRE(pr.nets[pn1].vias.size() == 1);
        const Vec2 v = pr.nets[pn1].vias[0].pos;
        BoardSpec s = quad_part(15000, 15000);
        s.extra_library += "    (image BOT1 (pin Rect[B]Pad_400_um 1 0 0))\n"
                           "    (padstack Rect[B]Pad_400_um (shape (rect B.Cu -200 -200 200 200)) (attach off))\n";
        for (auto it = s.comps.begin(); it != s.comps.end(); ++it)
            if (it->ref == "T1") {
                s.comps.erase(it);
                break;
            }
        s.comps.push_back({"BOT1", "TA", v.x - 600, v.y});
        s.comps.push_back({"BOT1", "TB", v.x + 600, v.y});
        for (auto& n : s.nets)
            if (n.name == "N1") n.pins = {"TA-1", "TB-1", "U1-1"};
        Board b = read_dsn(make_dsn(s));
        RouteResult r = route_board(b, on);
        CHECK(verify_routes(b, r, on).empty());
        const int n1 = b.net_index("N1");
        REQUIRE(r.nets[n1].complete());
        CHECK(copper_connected(b, r, n1));
    }
    SECTION("two pins on one net: their escape vias don't overlap") {
        // U1-1 and U1-2 on one net, so the planner's same-net shortcut applies to their vias;
        // with no hole-to-hole spacing, only their copper keeps them apart.
        BoardSpec s = quad_part(15000, 15000);
        for (auto& n : s.nets)
            if (n.name == "N1") n.pins = {"U1-1", "T1-1", "U1-2", "T2-1"};
        s.nets.erase(std::remove_if(s.nets.begin(), s.nets.end(), [](const auto& n) { return n.name == "N2"; }), s.nets.end());
        on.grid_um = 200;
        on.hole_to_hole_um = 0;
        Board b = read_dsn(make_dsn(s));
        RouteResult r = route_board(b, on);
        CHECK_FALSE(has_note(r, "overlapping vias"));
        CHECK(r.nets[b.net_index("N1")].complete());
        const auto& vias = r.nets[b.net_index("N1")].vias;
        for (std::size_t i = 0; i < vias.size(); ++i)
            for (std::size_t j = i + 1; j < vias.size(); ++j) CHECK(norm(vias[i].pos - vias[j].pos) >= 600 - 1e-6);
        CHECK(verify_routes(b, r, on).empty());
    }
}

TEST_CASE("router: a narrow escape stub stays inside the neck-down zone", "[router][escape]") {
    // N1 at 600 um can't leave its 0.3 mm pad between 0.2 mm gaps at full width, so any escape
    // it gets is a neck-down. A neck-down is only allowed within neckdown_um of the pad.
    BoardSpec s = quad_part(15000, 15000, 6000, /*bottom_targets=*/true);
    s.classes = "    (class wide N1 (rule (width 600) (clearance 200)))\n";
    Board b = read_dsn(make_dsn(s));
    const int n1 = b.net_index("N1");
    const Pad* u1 = nullptr;
    for (const auto& p : b.pads)
        if (p.ref == "U1" && p.pin == "1") u1 = &p;
    REQUIRE(u1 != nullptr);
    Box pad_box;
    for (const auto& c : u1->copper) pad_box.add(c.shape.bbox());
    // A narrow wire of N1 that ends at one of its vias near U1-1: an escape stub.
    auto narrow_stubs = [&](const RouteResult& r, double zone_um, int& outside) {
        int n = 0;
        outside = 0;
        const Box zone = pad_box.inflated(zone_um + 1e-6);
        for (const auto& w : r.nets[n1].wires) {
            if (w.width >= 600 - 1e-9 || w.pts.size() < 2) continue;
            bool to_via = false;
            for (const auto& v : r.nets[n1].vias) to_via |= norm(w.pts.back() - v.pos) < 1e-6 || norm(w.pts.front() - v.pos) < 1e-6;
            if (!to_via || norm(w.pts.front() - u1->pos) > 3000) continue;
            ++n;
            for (const auto& q : w.pts)
                if (q.x < zone.x0 || q.x > zone.x1 || q.y < zone.y0 || q.y > zone.y1) ++outside;
        }
        return n;
    };
    RouterOptions on = opts();
    on.escape_planner = true;
    SECTION("a 1 um zone: no narrow stub reaches past it") {
        on.neckdown_um = 1;
        RouteResult r = route_board(b, on);
        int outside = 0;
        narrow_stubs(r, on.neckdown_um, outside);
        CHECK(outside == 0);
        CHECK(verify_routes(b, r, on).empty());
    }
    SECTION("a zone wide enough for the stub: the narrow escape is placed") {
        on.neckdown_um = 3000;
        RouteResult r = route_board(b, on);
        int outside = 0;
        CHECK(narrow_stubs(r, on.neckdown_um, outside) == 1);
        CHECK(outside == 0);
        CHECK(verify_routes(b, r, on).empty());
    }
}

TEST_CASE("router: an escape on a concave pad starts on its copper", "[router][escape]") {
    // U1-1 becomes a U opening away from the body: its origin and its box centre both fall in
    // the gap between the arms, so the stub has to start on an arm.
    BoardSpec s = quad_part(15000, 15000, 6000, /*bottom_targets=*/true);
    s.extra_library += "    (padstack UPad (shape (polygon F.Cu 0  -150 -600 150 -600 150 -300 -150 -300)) "
                       "(shape (polygon F.Cu 0  -150 -600 -60 -600 -60 600 -150 600)) "
                       "(shape (polygon F.Cu 0  60 -600 150 -600 150 600 60 600)) (attach off))\n";
    const std::string first = "(pin Rect[T]Pad_300x1200_um 1 ";
    const std::size_t at = s.extra_library.find(first);
    REQUIRE(at != std::string::npos);
    s.extra_library.replace(at, first.size(), "(pin UPad 1 ");
    Board b = read_dsn(make_dsn(s));
    RouterOptions on = opts();
    on.escape_planner = true;
    RouteResult r = route_board(b, on);
    CHECK(verify_routes(b, r, on).empty());
    const Pad* u1 = nullptr;
    for (const auto& p : b.pads)
        if (p.ref == "U1" && p.pin == "1") u1 = &p;
    REQUIRE(u1 != nullptr);
    // The escape stub: a wire from the pad to one of the net's vias. Its pad end is on copper.
    const NetRoute& n1 = r.nets[b.net_index("N1")];
    int stubs = 0;
    for (const auto& w : n1.wires)
        for (const auto& v : n1.vias) {
            if (w.pts.size() < 2 || norm(w.pts.back() - v.pos) > 1e-6 || norm(w.pts.front() - u1->pos) > 1500) continue;
            ++stubs;
            bool on_pad = false;
            for (const auto& c : u1->copper) on_pad |= dist_point_shape(w.pts.front(), c.shape) <= 1e-6;
            CHECK(on_pad);
        }
    CHECK(stubs == 1);
}

TEST_CASE("router: same-layer escape omits dead-end via and trims dangling stub", "[router][escape]") {
    // Step C8: when a net stays on the SMD pad's own copper layer, finish_escapes() must omit
    // the dead-end escape via and trim any unused tail past the farthest same-layer hit.
    Board b = read_dsn(make_dsn(quad_part(15000, 15000, 6000, /*bottom_targets=*/false)));
    RouterOptions on = opts();
    on.escape_planner = true;
    on.threads = 1;
    const RouteResult r1 = route_board(b, on);
    for (const auto& n : r1.notes) UNSCOPED_INFO(n);
    CHECK(has_note(r1, "fine-pitch pins given an escape via"));
    CHECK(has_note(r1, "same-layer stubs"));
    CHECK(verify_routes(b, r1, on).empty());
    int vias = 0;
    for (std::size_t ni = 0; ni < r1.nets.size(); ++ni) {
        REQUIRE(r1.nets[ni].complete());
        CHECK(copper_connected(b, r1, static_cast<int>(ni)));
        vias += static_cast<int>(r1.nets[ni].vias.size());
    }
    CHECK(vias == 0);
    // Deterministic across thread counts.
    on.threads = 4;
    const RouteResult r4 = route_board(b, on);
    CHECK(r4.connections_routed == r1.connections_routed);
    CHECK(r4.expansions == r1.expansions);
    for (std::size_t ni = 0; ni < r1.nets.size(); ++ni) {
        CHECK(r4.nets[ni].wires.size() == r1.nets[ni].wires.size());
        CHECK(r4.nets[ni].vias.size() == r1.nets[ni].vias.size());
    }
}

TEST_CASE("router: escape planner skips non-hollow and non-4-sided packages", "[router][escape]") {
    // Step C8: BGAs, QFNs with a central exposed thermal pad, 2-row SOP/TSSOPs and 1-row
    // connectors do not benefit from blanket perimeter escape vias.
    RouterOptions on = opts();
    on.escape_planner = true;

    SECTION("BGA grid with interior pads is skipped") {
        BoardSpec s;
        s.w = 30000;
        s.h = 30000;
        s.extra_library = "    (padstack Round[T]Pad_300_um (shape (circle F.Cu 300)) (attach off))\n";
        std::ostringstream img;
        img << "    (image BGA16";
        int pin = 1;
        for (int iy = 0; iy < 4; ++iy)
            for (int ix = 0; ix < 4; ++ix)
                img << " (pin Round[T]Pad_300_um " << pin++ << " " << (-750 + ix * 500) << " " << (-750 + iy * 500) << ")";
        img << ")\n";
        s.extra_library += img.str();
        s.comps.push_back({"BGA16", "U1", 15000, 15000});
        for (int i = 1; i <= 16; ++i) {
            const std::string tp = "T" + std::to_string(i);
            s.comps.push_back({"SMD1", tp, 4000.0 + static_cast<double>(i) * 1200.0, 26000.0});
            s.nets.push_back({"N" + std::to_string(i), {"U1-" + std::to_string(i), tp + "-1"}});
        }
        const Board b = read_dsn(make_dsn(s));
        const RouteResult r = route_board(b, on);
        CHECK_FALSE(has_note(r, "fine-pitch pins given an escape via"));
        CHECK(verify_routes(b, r, on).empty());
        for (std::size_t ni = 0; ni < r.nets.size(); ++ni)
            if (r.nets[ni].complete()) CHECK(copper_connected(b, r, static_cast<int>(ni)));
    }

    SECTION("QFN with central thermal pad is skipped") {
        BoardSpec s = quad_part(15000, 15000, 6000, /*bottom_targets=*/true);
        s.extra_library += "    (padstack Rect[T]Pad_2600x2600_um (shape (rect F.Cu -1300 -1300 1300 1300)) (attach off))\n";
        const std::string needle = "(image QUAD16";
        const std::size_t at = s.extra_library.find(needle);
        REQUIRE(at != std::string::npos);
        s.extra_library.insert(at + needle.size(), " (pin Rect[T]Pad_2600x2600_um 17 0 0)");
        const Board b = read_dsn(make_dsn(s));
        const RouteResult r = route_board(b, on);
        CHECK_FALSE(has_note(r, "fine-pitch pins given an escape via"));
        CHECK(verify_routes(b, r, on).empty());
        for (std::size_t ni = 0; ni < r.nets.size(); ++ni)
            if (r.nets[ni].complete()) CHECK(copper_connected(b, r, static_cast<int>(ni)));
    }

    SECTION("2-row fine-pitch SOP is skipped") {
        BoardSpec s;
        s.w = 30000;
        s.h = 30000;
        s.extra_library = "    (padstack Rect[T]Pad_1200x300_um (shape (rect F.Cu -600 -150 600 150)) (attach off))\n";
        std::ostringstream img;
        img << "    (image SOP16";
        int pin = 1;
        for (int side : {-1, 1})
            for (int k = 0; k < 8; ++k)
                img << " (pin Rect[T]Pad_1200x300_um " << pin++ << " " << (side * 2500) << " " << (-1750 + k * 500) << ")";
        img << ")\n";
        s.extra_library += img.str();
        s.comps.push_back({"SOP16", "U1", 15000, 15000});
        for (int i = 1; i <= 16; ++i) {
            const std::string tp = "T" + std::to_string(i);
            const double x = i <= 8 ? 5000 : 25000;
            const double y = 6000 + ((i - 1) % 8) * 2400;
            s.comps.push_back({"SMD1", tp, x, y});
            s.nets.push_back({"N" + std::to_string(i), {"U1-" + std::to_string(i), tp + "-1"}});
        }
        const Board b = read_dsn(make_dsn(s));
        const RouteResult r = route_board(b, on);
        CHECK_FALSE(has_note(r, "fine-pitch pins given an escape via"));
        CHECK(verify_routes(b, r, on).empty());
        for (std::size_t ni = 0; ni < r.nets.size(); ++ni)
            if (r.nets[ni].complete()) CHECK(copper_connected(b, r, static_cast<int>(ni)));
    }

    SECTION("1-row fine-pitch connector is skipped") {
        BoardSpec s;
        s.w = 30000;
        s.h = 30000;
        s.extra_library = "    (padstack Rect[T]Pad_300x1200_um (shape (rect F.Cu -150 -600 150 600)) (attach off))\n";
        std::ostringstream img;
        img << "    (image CONN12";
        for (int k = 0; k < 12; ++k) img << " (pin Rect[T]Pad_300x1200_um " << (k + 1) << " " << (-2750 + k * 500) << " 0)";
        img << ")\n";
        s.extra_library += img.str();
        s.comps.push_back({"CONN12", "J1", 15000, 10000});
        for (int i = 1; i <= 12; ++i) {
            const std::string tp = "T" + std::to_string(i);
            s.comps.push_back({"SMD1", tp, 6000.0 + static_cast<double>(i) * 1400.0, 22000.0});
            s.nets.push_back({"N" + std::to_string(i), {"J1-" + std::to_string(i), tp + "-1"}});
        }
        const Board b = read_dsn(make_dsn(s));
        const RouteResult r = route_board(b, on);
        CHECK_FALSE(has_note(r, "fine-pitch pins given an escape via"));
        CHECK(verify_routes(b, r, on).empty());
        for (std::size_t ni = 0; ni < r.nets.size(); ++ni)
            if (r.nets[ni].complete()) CHECK(copper_connected(b, r, static_cast<int>(ni)));
    }

    SECTION("tiny 12-pin hollow LGA with only 2-pin top/bottom sides is skipped") {
        // Models watchy's LGA-12 (4 pins on left/right, 2 corner pins on top/bottom):
        // fewer than 3 pins in the middle of each side -> no blanket perimeter escapes.
        BoardSpec s;
        s.w = 30000;
        s.h = 30000;
        s.width = 200;
        s.clearance = 150;
        s.extra_library =
            "    (padstack Rect[T]Pad_300x500_um (shape (rect F.Cu -150 -250 150 250)) (attach off))\n"
            "    (padstack Rect[T]Pad_500x300_um (shape (rect F.Cu -250 -150 250 150)) (attach off))\n";
        std::ostringstream img;
        img << "    (image LGA12";
        int pin = 1;
        for (int side : {-1, 1})
            for (double y : {-750.0, -250.0, 250.0, 750.0})
                img << " (pin Rect[T]Pad_500x300_um " << pin++ << " " << (side * 850) << " " << y << ")";
        for (int side : {-1, 1})
            for (double x : {-250.0, 250.0})
                img << " (pin Rect[T]Pad_300x500_um " << pin++ << " " << x << " " << (side * 850) << ")";
        img << ")\n";
        s.extra_library += img.str();
        s.comps.push_back({"LGA12", "U6", 15000, 15000});
        for (int i = 1; i <= 12; ++i) {
            const std::string tp = "T" + std::to_string(i);
            s.comps.push_back({"SMD1", tp, 6000.0 + static_cast<double>(i) * 1400.0, 24000.0});
            s.nets.push_back({"N" + std::to_string(i), {"U6-" + std::to_string(i), tp + "-1"}});
        }
        const Board b = read_dsn(make_dsn(s));
        const RouteResult r = route_board(b, on);
        CHECK_FALSE(has_note(r, "fine-pitch pins given an escape via"));
        CHECK(verify_routes(b, r, on).empty());
        for (std::size_t ni = 0; ni < r.nets.size(); ++ni)
            if (r.nets[ni].complete()) CHECK(copper_connected(b, r, static_cast<int>(ni)));
    }
}

TEST_CASE("router: escape planner skips 0.65 mm QFP whose pad gap exceeds default track width", "[router][escape]") {
    // Step C8: a 0.65 mm pitch hollow QFP (400 um pads, 250 um gap) with 200 um tracks has
    // gap > w_def_, so the router accesses it cleanly without blanket frozen escape vias.
    BoardSpec s;
    s.w = 30000;
    s.h = 30000;
    s.width = 200;
    s.clearance = 200;
    s.extra_library =
        "    (padstack Rect[T]Pad_400x1600_um (shape (rect F.Cu -200 -800 200 800)) (attach off))\n"
        "    (padstack Rect[T]Pad_1600x400_um (shape (rect F.Cu -800 -200 800 200)) (attach off))\n"
        "    (image BOT1 (pin Rect[B]Pad_400_um 1 0 0))\n"
        "    (padstack Rect[B]Pad_400_um (shape (rect B.Cu -200 -200 200 200)) (attach off))\n";
    std::ostringstream img;
    img << "    (image PQFP16";
    const double off[4] = {-975, -325, 325, 975};
    int pin = 1;
    for (int side = 0; side < 4; ++side)
        for (double o : off) {
            const bool vert = side < 2;
            const double x = vert ? o : (side == 2 ? -3500 : 3500), y = vert ? (side == 0 ? 3500 : -3500) : o;
            img << " (pin " << (vert ? "Rect[T]Pad_400x1600_um " : "Rect[T]Pad_1600x400_um ") << pin++ << " " << x << " " << y << ")";
        }
    img << ")\n";
    s.extra_library += img.str();
    s.comps.push_back({"PQFP16", "U1", 15000, 15000});
    pin = 1;
    for (int side = 0; side < 4; ++side)
        for (double o : off) {
            const bool vert = side < 2;
            const double x = 15000 + (vert ? o * 2 : (side == 2 ? -9000 : 9000));
            const double y = 15000 + (vert ? (side == 0 ? 9000 : -9000) : o * 2);
            const std::string tp = "T" + std::to_string(pin);
            s.comps.push_back({"BOT1", tp, x, y});
            s.nets.push_back({"N" + std::to_string(pin), {"U1-" + std::to_string(pin), tp + "-1"}});
            ++pin;
        }
    const Board b = read_dsn(make_dsn(s));
    RouterOptions on = opts();
    on.escape_planner = true;
    SECTION("200 um tracks (gap 250 um > w_def_): no frozen escape vias") {
        on.grid_um = 90;
        const RouteResult r = route_board(b, on);
        CHECK_FALSE(has_note(r, "fine-pitch pins given an escape via"));
        CHECK(verify_routes(b, r, on).empty());
        for (std::size_t ni = 0; ni < r.nets.size(); ++ni) {
            REQUIRE(r.nets[ni].complete());
            CHECK(copper_connected(b, r, static_cast<int>(ni)));
        }
    }
    SECTION("250 um tracks (gap 250 um <= w_def_): escape planning activates") {
        BoardSpec tight = s;
        tight.width = 250;
        const Board bt = read_dsn(make_dsn(tight));
        on.grid_um = 125;
        const RouteResult r = route_board(bt, on);
        CHECK(has_note(r, "fine-pitch pins given an escape via"));
        CHECK(verify_routes(bt, r, on).empty());
        for (std::size_t ni = 0; ni < r.nets.size(); ++ni)
            if (r.nets[ni].complete()) CHECK(copper_connected(bt, r, static_cast<int>(ni)));
    }
}

TEST_CASE("router: escape planner handles KiCad 10.0.9 1nm RoundRect quantization on 0.50 mm QFP while skipping 0.65 mm PQFP",
          "[router][escape]") {
    // KiCad 10.0.9 exports 300 um RoundRect pads on 0.50 mm pitch QFPs with 0.001 um quantization
    // (-149.999..+150.000 -> 200.001 um pad-to-pad gap vs 200 um w_def_). The 1.0 um tolerance
    // plans escapes on those 0.50 mm QFPs while still excluding 0.65 mm PQFPs (250.001 um gap).
    auto make_qfp_board = [](double pitch, double half_w, double half_l) {
        BoardSpec s;
        s.w = 30000;
        s.h = 30000;
        s.width = 200;
        s.clearance = 200;
        std::ostringstream lib;
        lib << std::fixed;
        lib.precision(3);
        // Mirror KiCad 10.0.9's 0.001 um asymmetric polygon quantization (-half_w + 0.001 .. +half_w),
        // yielding facing pad edges separated by pitch - (2*half_w - 0.001) = (pitch - 2*half_w) + 0.001 um.
        const double neg_w = -half_w + 0.001;
        lib << "    (padstack QfpVert (shape (polygon F.Cu 0 " << neg_w << " " << -half_l << " " << half_w << " "
            << -half_l << " " << half_w << " " << half_l << " " << neg_w << " " << half_l << ")) (attach off))\n"
            << "    (padstack QfpHoriz (shape (polygon F.Cu 0 " << -half_l << " " << neg_w << " " << half_l << " "
            << neg_w << " " << half_l << " " << half_w << " " << -half_l << " " << half_w << ")) (attach off))\n"
            << "    (image BOT1 (pin Rect[B]Pad_400_um 1 0 0))\n"
            << "    (padstack Rect[B]Pad_400_um (shape (rect B.Cu -200 -200 200 200)) (attach off))\n"
            << "    (image QFP16";
        const double off[4] = {-1.5 * pitch, -0.5 * pitch, 0.5 * pitch, 1.5 * pitch};
        int pin = 1;
        for (int side = 0; side < 4; ++side)
            for (double o : off) {
                const bool vert = side < 2;
                const double x = vert ? o : (side == 2 ? -3500 : 3500);
                const double y = vert ? (side == 0 ? 3500 : -3500) : o;
                lib << " (pin " << (vert ? "QfpVert " : "QfpHoriz ") << pin++ << " " << x << " " << y << ")";
            }
        lib << ")\n";
        s.extra_library = lib.str();
        s.comps.push_back({"QFP16", "U1", 15000, 15000});
        pin = 1;
        for (int side = 0; side < 4; ++side)
            for (double o : off) {
                const bool vert = side < 2;
                const double x = 15000 + (vert ? o * 2 : (side == 2 ? -9000 : 9000));
                const double y = 15000 + (vert ? (side == 0 ? 9000 : -9000) : o * 2);
                const std::string tp = "T" + std::to_string(pin);
                s.comps.push_back({"BOT1", tp, x, y});
                s.nets.push_back({"N" + std::to_string(pin), {"U1-" + std::to_string(pin), tp + "-1"}});
                ++pin;
            }
        return read_dsn(make_dsn(s));
    };

    RouterOptions on = opts();
    REQUIRE(on.escape_planner);

    SECTION("0.50 mm QFP (300 um pads, 200.001 um quantized gap vs 200 um w_def_): escape planner activates") {
        const Board b = make_qfp_board(500.0, 150.0, 737.5);
        on.grid_um = 100;
        const RouteResult r = route_board(b, on);
        for (const auto& n : r.notes) UNSCOPED_INFO(n);
        CHECK(has_note(r, "fine-pitch pins given an escape via"));
        CHECK_FALSE(has_note(r, "escape planner: 0 of"));
        CHECK(verify_routes(b, r, on).empty());
        for (std::size_t ni = 0; ni < r.nets.size(); ++ni)
            if (r.nets[ni].complete()) CHECK(copper_connected(b, r, static_cast<int>(ni)));
    }

    SECTION("0.65 mm PQFP (400 um pads, 250.001 um quantized gap vs 200 um w_def_): escape planner skips") {
        const Board b = make_qfp_board(650.0, 200.0, 800.0);
        on.grid_um = 90;
        const RouteResult r = route_board(b, on);
        CHECK_FALSE(has_note(r, "fine-pitch pins given an escape via"));
        CHECK(verify_routes(b, r, on).empty());
        for (std::size_t ni = 0; ni < r.nets.size(); ++ni) {
            REQUIRE(r.nets[ni].complete());
            CHECK(copper_connected(b, r, static_cast<int>(ni)));
        }
    }
}

TEST_CASE("router: escape planner respects board edge clearance", "[router][escape]") {
    // Step C8: an escape stub or via near the board outline must never violate edge_clearance_um.
    BoardSpec s = quad_part(15000, 25000, 6000, /*bottom_targets=*/true);
    // Keep top targets inside the board outline so every net stays on-board.
    for (auto& c : s.comps)
        if (c.y > 27500) c.y = 14000;
    const Board b = read_dsn(make_dsn(s));
    RouterOptions on = opts();
    on.escape_planner = true;
    on.edge_clearance_um = 1800;
    const RouteResult r = route_board(b, on);
    CHECK(has_note(r, "fine-pitch pins given an escape via"));
    CHECK(verify_routes(b, r, on).empty());
    for (std::size_t ni = 0; ni < r.nets.size(); ++ni)
        if (r.nets[ni].complete()) CHECK(copper_connected(b, r, static_cast<int>(ni)));
}

TEST_CASE("router: a whole-board detour accepts a legal track beside a wider net without false reverse conflicts", "[router][reverse]") {
    // Plan item 40: on reverse_conflict_board, column 20 beside W (1000 um from W's centre-line,
    // 750 um edge-to-edge vs 721 um required) is physically legal. Before item 40, W's +2m padded
    // track disk falsely rejected column 20 and forced a bar-and-retry cycle; with exact rim
    // confirmation, both nets route cleanly with zero forward/reverse disagreement.
    for (double w_len : {4000.0, 6000.0}) {
        INFO("w_len = " << w_len);
        Board b = read_dsn(make_dsn(krtest::reverse_conflict_board(w_len)));
        RouterOptions o = opts();
        o.grid_um = 50;
        o.max_iterations = 3;
        o.repair_rounds = 0;
        o.self_check = true;
        o.explain_unrouted = true;
        RouteResult r = route_board(b, o);
        for (const auto& n : r.notes) UNSCOPED_INFO(n);
        const int t = b.net_index("T"), w = b.net_index("W");
        CHECK_FALSE(has_note(r, "re-searches after barring cells inside a wider net's clearance"));
        CHECK_FALSE(has_note(r, "still too close"));
        REQUIRE(r.nets[t].complete());
        REQUIRE(r.nets[w].complete());
        CHECK(copper_connected(b, r, t));
        CHECK(copper_connected(b, r, w));
        CHECK(verify_routes(b, r, o).empty());
        CHECK(r.work.self_check.forward_reverse == 0);
        CHECK(r.work.self_check.failures() == 0);
        // T went the long way, beside W.
        double max_x = 0;
        for (const auto& wire : r.nets[t].wires)
            for (const auto& p : wire.pts) max_x = std::max(max_x, p.x);
        CHECK(max_x > 36000);
    }
}

TEST_CASE("router: via beside a track agrees from both ends at the legal boundary and one cell inside", "[router][reverse][selfcheck]") {
    // Plan item 40: 600:300 um via beside a 200 um track at 150 um clearance (+1 um routed margin):
    // exact required centre distance is 300 + 100 + 151 = 551 um (11.02 cells at g = 50 um).
    // 12 cells (600 um) is legal and lies inside the old +2m via_disk pad (621.7 um); 11 cells
    // (550 um) is one grid cell inside and illegal.
    auto make_board = [](double dx, bool track_first) {
        BoardSpec s;
        s.w = 12000;
        s.h = 8000;
        s.layers = 2;
        s.width = 200;
        s.clearance = 150;
        s.extra_library =
            "    (image PT (pin Tiny 1 0 0))\n"
            "    (padstack Tiny (shape (circle F.Cu 60)) (attach off))\n";
        const double vx = 5000, vy = 4000, tx = vx + dx;
        if (!track_first) {
            // End 1: via net V has 2 connections (pins on F.Cu and B.Cu) and wins conflicts; T has 1.
            s.comps = {{"PT", "V1", 2500, 4000, "front"}, {"PT", "V2", 2500, 5000, "back"},
                       {"PT", "V3", 2500, 3000, "back"},  {"PT", "T1", tx, 2000, "front"},
                       {"PT", "T2", tx, 6000, "front"}};
            s.nets = {{"V", {"V1-1", "V2-1", "V3-1"}}, {"T", {"T1-1", "T2-1"}}};
        } else {
            // End 2: track net T has 2 connections along x = tx and wins conflicts; V has 1.
            s.comps = {{"PT", "V1", 2500, 4000, "front"}, {"PT", "V2", 2500, 5000, "back"},
                       {"PT", "T1", tx, 2000, "front"},   {"PT", "T2", tx, 4000, "front"},
                       {"PT", "T3", tx, 6000, "front"}};
            s.nets = {{"V", {"V1-1", "V2-1"}}, {"T", {"T1-1", "T2-1", "T3-1"}}};
        }
        // Pin V's only legal via site to (vx, vy) = (5000, 4000) via via_keepout (clearance 300+160+35.4=495.4),
        // and pin T to the single F.Cu column x = tx via wire_keepout (clearance 100+160=260).
        std::ostringstream ko;
        ko << "    (via_keepout \"\" (polygon signal 0  -10 -10  " << (vx - 498) << " -10  " << (vx - 498) << " 8010  -10 8010))\n";
        ko << "    (via_keepout \"\" (polygon signal 0  " << (vx + 498) << " -10  12010 -10  12010 8010  " << (vx + 498) << " 8010))\n";
        ko << "    (via_keepout \"\" (polygon signal 0  -10 -10  12010 -10  12010 " << (vy - 498) << "  -10 " << (vy - 498) << "))\n";
        ko << "    (via_keepout \"\" (polygon signal 0  -10 " << (vy + 498) << "  12010 " << (vy + 498) << "  12010 8010  -10 8010))\n";
        ko << "    (wire_keepout \"\" (polygon F.Cu 0  " << (tx - 280) << " -10  " << (tx - 265) << " -10  " << (tx - 265)
           << " 8010  " << (tx - 280) << " 8010))\n";
        ko << "    (wire_keepout \"\" (polygon F.Cu 0  " << (tx + 265) << " -10  12010 -10  12010 8010  " << (tx + 265) << " 8010))\n";
        s.extra_structure = ko.str();
        return s;
    };
    for (bool track_first : {false, true}) {
        SECTION(track_first ? "track first, via placed beside it" : "via first, track routed beside it") {
            // Positive: 600 um (12 cells) is legal.
            {
                Board b = read_dsn(make_dsn(make_board(600.0, track_first)));
                RouterOptions o = opts();
                o.grid_um = 50;
                o.self_check = true;
                o.explain_unrouted = true;
                RouteResult r = route_board(b, o);
                const int v = b.net_index("V"), t = b.net_index("T");
                REQUIRE(r.nets[v].complete());
                REQUIRE(r.nets[t].complete());
                REQUIRE(r.nets[v].vias.size() == 1);
                CHECK(copper_connected(b, r, v));
                CHECK(copper_connected(b, r, t));
                CHECK(verify_routes(b, r, o).empty());
                CHECK(r.work.self_check.forward_reverse == 0);
                CHECK(r.work.self_check.failures() == 0);
            }
            // Negative: 550 um (11 cells) is 1 um inside 551 um -> must be refused, with zero DRC.
            {
                Board b = read_dsn(make_dsn(make_board(550.0, track_first)));
                RouterOptions o = opts();
                o.grid_um = 50;
                o.self_check = true;
                o.explain_unrouted = true;
                RouteResult r = route_board(b, o);
                const int v = b.net_index("V"), t = b.net_index("T");
                CHECK(r.nets[v].complete() != r.nets[t].complete());
                if (r.nets[v].complete()) CHECK(copper_connected(b, r, v));
                if (r.nets[t].complete()) CHECK(copper_connected(b, r, t));
                const NetRoute& loser = r.nets[v].complete() ? r.nets[t] : r.nets[v];
                REQUIRE_FALSE(loser.explain.empty());
                CHECK(loser.explain[0].conflict_cells > 0);
                CHECK(verify_routes(b, r, o).empty());
                CHECK(r.work.self_check.forward_reverse == 0);
                CHECK(r.work.self_check.failures() == 0);
            }
        }
    }
}

TEST_CASE("router: two through vias fit only outside their clearance radius", "[router][reverse][selfcheck]") {
    for (int gap : {750, 800}) {
        BoardSpec s;
        s.w = 12000;
        s.h = 8000;
        s.layers = 2;
        s.width = 200;
        s.clearance = 150;
        s.extra_library = "    (image PT (pin Tiny 1 0 0))\n"
                          "    (padstack Tiny (shape (circle F.Cu 60)) (attach off))\n";
        const double left = 5000, right = left + gap;
        s.comps = {{"PT", "L1", left, 1500, "front"}, {"PT", "L2", left, 6500, "back"},
                   {"PT", "R1", right, 1500, "front"}, {"PT", "R2", right, 6500, "back"}};
        s.nets = {{"L", {"L1-1", "L2-1"}}, {"R", {"R1-1", "R2-1"}}};
        // All via centres must lie on one row between the two end columns.
        std::ostringstream ko;
        ko << "(via_keepout \"\" (rect signal -10 -10 " << left - 498 << " 8010))\n"
           << "(via_keepout \"\" (rect signal " << right + 498 << " -10 12010 8010))\n"
           << "(via_keepout \"\" (rect signal -10 -10 12010 3502))\n"
           << "(via_keepout \"\" (rect signal -10 4498 12010 8010))\n";
        s.extra_structure = ko.str();
        const Board b = read_dsn(make_dsn(s));
        RouterOptions o = opts();
        o.grid_um = 50;
        o.self_check = true;
        const RouteResult r = route_board(b, o);
        int complete = 0;
        for (const char* name : {"L", "R"}) {
            const int n = b.net_index(name);
            if (r.nets[n].complete()) {
                ++complete;
                CHECK(copper_connected(b, r, n));
                CHECK(r.nets[n].vias.size() == 1);
            }
        }
        INFO("centre spacing " << gap);
        CHECK(complete == (gap == 750 ? 1 : 2));  // 600 um diameter + 151 um separation
        CHECK(verify_routes(b, r, o).empty());
        CHECK(r.work.self_check.failures() == 0);
    }
}

TEST_CASE("router: wider class beside default class agrees from both ends at the legal boundary and one cell inside",
          "[router][reverse][selfcheck]") {
    // Plan item 40: wide class W (400 um width, 350 um clearance -> 351 um routed) beside default
    // class D (200 um width, 150 um clearance -> 151 um routed): required centre distance is
    // 200 + 100 + 351 = 651 um (13.02 cells at g = 50 um). 14 cells (700 um) is legal and inside
    // the old +2m track_disk pad (721.7 um); 13 cells (650 um) is one grid cell inside and illegal.
    auto make_board = [](double dx, bool default_first) {
        BoardSpec s;
        s.w = 12000;
        s.h = 8000;
        s.layers = 1;
        s.with_via = false;
        s.width = 200;
        s.clearance = 150;
        s.extra_library =
            "    (image PT (pin Tiny 1 0 0))\n"
            "    (padstack Tiny (shape (circle F.Cu 60)) (attach off))\n";
        const double wx = 4000, dx_pos = wx + dx;
        if (!default_first) {
            s.comps = {{"PT", "W1", wx, 1000}, {"PT", "W2", wx, 4000}, {"PT", "W3", wx, 7000},
                       {"PT", "D1", dx_pos, 1000}, {"PT", "D2", dx_pos, 7000}};
            s.nets = {{"W", {"W1-1", "W2-1", "W3-1"}}, {"D", {"D1-1", "D2-1"}}};
        } else {
            s.comps = {{"PT", "W1", wx, 1000}, {"PT", "W2", wx, 7000},
                       {"PT", "D1", dx_pos, 1000}, {"PT", "D2", dx_pos, 4000}, {"PT", "D3", dx_pos, 7000}};
            s.nets = {{"W", {"W1-1", "W2-1"}}, {"D", {"D1-1", "D2-1", "D3-1"}}};
        }
        s.classes = "    (class wide W (rule (width 400) (clearance 350)))\n";
        // Left keepout blocks W left of x = 4000 (200+360=560); right keepout blocks D right of x = dx_pos (100+160=260).
        std::ostringstream ko;
        ko << "    (keepout \"\" (polygon F.Cu 0  -10 -10  " << (wx - 565) << " -10  " << (wx - 565) << " 8010  -10 8010))\n";
        ko << "    (keepout \"\" (polygon F.Cu 0  " << (dx_pos + 265) << " -10  12010 -10  12010 8010  " << (dx_pos + 265)
           << " 8010))\n";
        s.extra_structure = ko.str();
        return s;
    };
    for (bool default_first : {false, true}) {
        SECTION(default_first ? "default first, wide routed beside it" : "wide first, default routed beside it") {
            // Positive: 700 um (14 cells) is legal.
            {
                Board b = read_dsn(make_dsn(make_board(700.0, default_first)));
                RouterOptions o = opts();
                o.grid_um = 50;
                o.neckdown_um = 0;
                o.self_check = true;
                o.explain_unrouted = true;
                RouteResult r = route_board(b, o);
                const int w = b.net_index("W"), d = b.net_index("D");
                REQUIRE(r.nets[w].complete());
                REQUIRE(r.nets[d].complete());
                CHECK(copper_connected(b, r, w));
                CHECK(copper_connected(b, r, d));
                CHECK(verify_routes(b, r, o).empty());
                CHECK(r.work.self_check.forward_reverse == 0);
                CHECK(r.work.self_check.failures() == 0);
            }
            // Negative: 650 um (13 cells) is 1 um inside 651 um -> must be refused, with zero DRC.
            {
                Board b = read_dsn(make_dsn(make_board(650.0, default_first)));
                RouterOptions o = opts();
                o.grid_um = 50;
                o.neckdown_um = 0;
                o.self_check = true;
                o.explain_unrouted = true;
                RouteResult r = route_board(b, o);
                const int w = b.net_index("W"), d = b.net_index("D");
                CHECK(r.nets[w].complete() != r.nets[d].complete());
                if (r.nets[w].complete()) CHECK(copper_connected(b, r, w));
                if (r.nets[d].complete()) CHECK(copper_connected(b, r, d));
                const NetRoute& loser = r.nets[w].complete() ? r.nets[d] : r.nets[w];
                REQUIRE_FALSE(loser.explain.empty());
                CHECK(loser.explain[0].conflict_cells > 0);
                CHECK(verify_routes(b, r, o).empty());
                CHECK(r.work.self_check.forward_reverse == 0);
                CHECK(r.work.self_check.failures() == 0);
            }
        }
    }
}

TEST_CASE("router: diagonal step midpoint clearance agrees between forward search and reverse check",
          "[router][reverse][selfcheck]") {
    // At g = 100 um, width = 200 um, clearance = 157 um (+1 um routed -> R = 358 um = 3.58*g):
    // a diagonal step (3,2) -> (2,3) past an obstacle vertex at (0,0) has both endpoints at
    // sqrt(13)*g = 360.56 um > 358 um while its midpoint is at 2.5*sqrt(2)*g = 353.55 um < 358 um.
    // The forward search must reject the step so self_check reports zero forward/reverse mismatches.
    BoardSpec s;
    s.w = 6000;
    s.h = 6000;
    s.layers = 1;
    s.with_via = false;
    s.width = 200;
    s.clearance = 157;
    s.extra_library =
        "    (image PT (pin Tiny 1 0 0))\n"
        "    (padstack Tiny (shape (circle F.Cu 60)) (attach off))\n";
    s.comps = {{"PT", "A1", 2000, 2000}, {"PT", "A2", 2000, 1500}, {"PT", "A3", 1500, 2000},
               {"PT", "B1", 2300, 2200}, {"PT", "B2", 2200, 2300}};
    s.nets = {{"A", {"A1-1", "A2-1", "A3-1"}}, {"B", {"B1-1", "B2-1"}}};
    Board b = read_dsn(make_dsn(s));
    RouterOptions o = opts();
    o.grid_um = 100;
    o.self_check = true;
    o.explain_unrouted = true;
    RouteResult r = route_board(b, o);
    CHECK(verify_routes(b, r, o).empty());
    CHECK(r.work.self_check.forward_reverse == 0);
    CHECK(r.work.self_check.failures() == 0);
    const int a = b.net_index("A"), bn = b.net_index("B");
    if (r.nets[a].complete()) CHECK(copper_connected(b, r, a));
    if (r.nets[bn].complete()) CHECK(copper_connected(b, r, bn));
}

TEST_CASE("copper_connected: a through-hole pad is one conductor on every layer", "[router][route_checks]") {
    // Regression (plan item 2): each layer's shape of a plated pad counted as a separate piece of
    // copper, so a net routed on B.Cu alone failed the check although it is connected.
    BoardSpec s;
    s.comps = {{"THT2", "R1", 10000, 5000}};
    s.nets = {{"N", {"R1-1", "R1-2"}}};
    Board b = read_dsn(make_dsn(s));
    const int n = b.net_index("N");
    RouteResult r;
    r.nets.resize(b.nets.size());
    RoutedWire w;
    w.layer = 1;  // B.Cu only
    w.width = 250;
    w.pts = {{7460, 5000}, {12540, 5000}};
    r.nets[static_cast<std::size_t>(n)].wires = {w};
    CHECK(copper_connected(b, r, n));
    // A track that stops short of the second pad leaves it unconnected.
    r.nets[static_cast<std::size_t>(n)].wires[0].pts = {{7460, 5000}, {10000, 5000}};
    CHECK_FALSE(copper_connected(b, r, n));
    // No copper at all.
    r.nets[static_cast<std::size_t>(n)].wires.clear();
    CHECK_FALSE(copper_connected(b, r, n));
}

TEST_CASE("SpatialIndex: returning false stops query early", "[router][spatial]") {
    kr::detail::SpatialIndex idx;
    std::vector<Box> boxes;
    for (int i = 0; i < 20; ++i) boxes.push_back({0.0 + i * 10.0, 0.0, 50.0 + i * 10.0, 50.0});
    idx.build(boxes, 100.0);
    int visited = 0;
    idx.query({0.0, 0.0, 500.0, 100.0}, [&](int i) -> bool {
        ++visited;
        CHECK(idx.box(i).x0 == Catch::Approx(i * 10.0));
        return visited < 3;
    });
    CHECK(visited == 3);
}

TEST_CASE("router: weighted A* with vias stays DRC-clean and connected under re-parenting", "[router]") {
    // Weighted A* (astar_weight > 1) can re-relax already-expanded nodes, exercising the
    // via_cache_valid invalidation path of the since_via guard alongside cost-first pruning.
    BoardSpec s;
    for (int k = 0; k < 4; ++k) {
        s.comps.push_back({"SMD1", "L" + std::to_string(k), 2500.0, 2000.0 + k * 2000.0});
        s.comps.push_back({"SMD1", "R" + std::to_string(k), 17500.0, 8000.0 - k * 2000.0});
        s.nets.push_back({"N" + std::to_string(k), {"L" + std::to_string(k) + "-1", "R" + std::to_string(k) + "-1"}});
    }
    Board b = read_dsn(make_dsn(s));
    RouterOptions o = opts();
    o.astar_weight = 1.5;
    RouteResult r = route_board(b, o);
    CHECK(r.connections_routed == 4);
    CHECK(verify_routes(b, r, o).empty());
    for (int i = 0; i < 4; ++i) CHECK(copper_connected(b, r, i));
}

TEST_CASE("SpatialIndex: CSR buckets deduplicate multi-bucket items and skip empty boxes", "[router][spatial]") {
    kr::detail::SpatialIndex idx;
    std::vector<Box> boxes{
        Box{},                           // empty box skipped
        {0.0, 0.0, 250.0, 250.0},        // spans multiple buckets
        {200.0, 200.0, 300.0, 300.0},    // overlaps bucket edge
        {500.0, 500.0, 520.0, 520.0},    // far bucket
    };
    idx.build(boxes, 100.0);
    std::vector<int> hits;
    idx.query({50.0, 50.0, 220.0, 220.0}, [&](int i) { hits.push_back(i); });
    std::sort(hits.begin(), hits.end());
    CHECK(hits == std::vector<int>{1, 2});
}

TEST_CASE("router: the self-check finds the kept conflict counts, via maps, boxes and stamps right", "[router][selfcheck]") {
    // Dense random boards with little negotiation, half of them with a wider, higher-clearance
    // class and half on two layers: the endgame settles conflicts, the second chance and repair
    // rip nets up and put them back, and clean-up moves them. With RouterOptions::self_check the
    // router counts every net's conflicts afresh wherever it relies on the counts it keeps,
    // answers "did this net introduce a conflict" over every net as well as over the nets near
    // it, and rebuilds the occupancy maps by distance, without the stamp tables. Nothing may
    // differ, and the routing may not depend on the option.
    long long runs = 0;
    int repaired = 0, settled = 0;
    for (int seed = 0; seed < 20; ++seed) {
        std::mt19937 rng(static_cast<unsigned>(seed + 100));
        BoardSpec s;
        s.w = 14000;
        s.h = 10000;
        s.layers = 1 + seed % 2;
        const int nnets = 6 + static_cast<int>(rng() % 5);
        int k = 0;
        for (int n = 0; n < nnets; ++n) {
            const int np = 2 + static_cast<int>(rng() % 3);
            krtest::NetDef nd{"N" + std::to_string(n), {}};
            for (int p = 0; p < np; ++p) {
                const std::string ref = "P" + std::to_string(k++);
                const double x = 1500 + static_cast<double>(rng() % 22) * 500, y = 1500 + static_cast<double>(rng() % 14) * 500;
                s.comps.push_back({"SMD1", ref, x, y});
                nd.pins.push_back(ref + "-1");
            }
            s.nets.push_back(nd);
        }
        if (seed % 3 != 0) s.classes = "    (class wide N0 N2 (rule (width 400) (clearance 300)))\n";
        const Board b = read_dsn(make_dsn(s));
        for (int iters : {1, 3}) {
            RouterOptions o = opts();
            o.max_iterations = iters;
            const RouteResult plain = route_board(b, o);
            o.self_check = true;
            const RouteResult checked = route_board(b, o);
            INFO("seed " << seed << " iters " << iters);
            const SelfCheck& c = checked.work.self_check;
            CHECK(c.conflict_counts == 0);
            CHECK(c.introduced == 0);
            CHECK(c.occupancy == 0);
            CHECK(c.site_maps == 0);
            CHECK(c.net_boxes == 0);
            CHECK(c.forward_reverse == 0);
            CHECK(c.failures() == 0);
            CHECK(c.runs >= 4);  // the maps, at least, at the end of each phase after negotiation
            runs += c.runs;
            // Off, it counts nothing; on, it changes no route.
            CHECK(plain.work.self_check.runs == 0);
            std::ostringstream a, d;
            write_ses(a, b, plain, "s", "s.dsn");
            write_ses(d, b, checked, "s", "s.dsn");
            CHECK(a.str() == d.str());
            CHECK(plain.expansions == checked.expansions);
            repaired += has_note(checked, "ripping up and rerouting the nets in their way") ? 1 : 0;
            settled += has_note(checked, "rerouted without sharing") ? 1 : 0;
        }
    }
    // The boards reach what the check is for: nets ripped up and compared many times over, and
    // both the endgame's reroutes and repair's.
    CHECK(runs > 400);
    CHECK(repaired > 0);
    CHECK(settled > 0);
}

TEST_CASE("router: a path step longer than one cell is stamped as its unit steps are", "[router][selfcheck]") {
    // The stamp tables hold the nine steps the search makes. A longer step falls back to the
    // distance rule the tables are built from; no path of the search has one, so the library's
    // probe stamps one by hand: runs of five, four and three cells along a row, a column and both
    // diagonals, against the same path in unit steps. Default class, a wider class with a padded
    // margin, one layer and two.
    for (int variant = 0; variant < 4; ++variant) {
        BoardSpec s;
        s.w = 16000;
        s.h = 12000;
        s.layers = 1 + variant % 2;
        s.comps.push_back({"SMD1", "A", 2000.0, 2000.0});
        s.comps.push_back({"SMD1", "B", 14000.0, 10000.0});
        s.nets.push_back({"N0", {"A-1", "B-1"}});
        s.comps.push_back({"SMD1", "C", 4000.0, 4000.0});
        s.comps.push_back({"SMD1", "D", 11000.0, 8000.0});
        s.nets.push_back({"N1", {"C-1", "D-1"}});
        if (variant >= 2) s.classes = "    (class wide N0 (rule (width 400) (clearance 300)))\n";
        const Board b = read_dsn(make_dsn(s));
        INFO("variant " << variant);
        const SelfCheck c = self_check_long_steps(b, opts());
        CHECK(c.runs == 3);  // the maps with each form stamped, and the comparison of the two
        CHECK(c.occupancy == 0);
        CHECK(c.site_maps == 0);
        CHECK(c.net_boxes == 0);
        CHECK(c.failures() == 0);
    }
    // A board with nothing to route gives no grid and so no probe.
    BoardSpec none;
    none.w = 16000;
    none.h = 12000;
    none.comps.push_back({"SMD1", "A", 2000.0, 2000.0});
    CHECK(self_check_long_steps(read_dsn(make_dsn(none)), opts()).runs == 0);
}

TEST_CASE("router: obstacle-aware heuristic exact failure test preserves outcomes and cuts work", "[router][heuristic]") {
    // One layer, no vias: two keepouts divide the board into left and right halves except for a
    // central gap. Wide net A (1 connection) runs vertically across the gap and seals it; net B
    // (2 connections) connects two left-side pads cleanly, while its third pad sits on the right
    // side and is sealed off in the endgame. With the heuristic forced on (heuristic_trigger = 0),
    // exact failure test on and off must produce identical routed counts and clean copper, with
    // substantially fewer expansions when the exact failure test is on.
    BoardSpec s;
    s.w = 24000;
    s.h = 14000;
    s.layers = 1;
    s.with_via = false;
    s.comps = {{"TP1", "A1", 12000, 2000}, {"TP1", "A2", 12000, 12000},
               {"TP1", "B1", 2000, 7000}, {"TP1", "B2", 4500, 7000}, {"TP1", "B3", 22000, 7000}};
    s.nets = {{"A", {"A1-1", "A2-1"}}, {"B", {"B1-1", "B2-1", "B3-1"}}};
    s.classes = "    (class wide A (rule (width 800) (clearance 300)))\n";
    s.extra_structure =
        "    (keepout \"\" (polygon F.Cu 0  -10 -10 24010 -10 24010 1500 -10 1500))\n"
        "    (keepout \"\" (polygon F.Cu 0  -10 12500 24010 12500 24010 14010 -10 14010))\n"
        "    (keepout \"\" (polygon F.Cu 0  -10 -10 1500 -10 1500 14010 -10 14010))\n"
        "    (keepout \"\" (polygon F.Cu 0  22500 -10 24010 -10 24010 14010 22500 14010))\n";
    const Board b = read_dsn(make_dsn(s));

    RouterOptions on = opts();
    on.max_iterations = 2;
    on.repair_rounds = 0;
    on.heuristic_trigger = 0;
    on.heuristic_fail_test = true;
    const RouteResult r_on = route_board(b, on);

    RouterOptions off = on;
    off.heuristic_fail_test = false;
    const RouteResult r_off = route_board(b, off);

    CHECK(r_on.connections_routed == 2);  // A (1) + B1-B2 (1); B3 is sealed behind A
    CHECK(r_on.connections_routed == r_off.connections_routed);
    CHECK(verify_routes(b, r_on, on).empty());
    CHECK(verify_routes(b, r_off, off).empty());
    for (std::size_t ni = 0; ni < r_on.nets.size(); ++ni)
        if (r_on.nets[ni].complete()) CHECK(copper_connected(b, r_on, static_cast<int>(ni)));
    CHECK(r_on.expansions < r_off.expansions);
}

TEST_CASE("router: heuristic cache invalidates as a net tree grows and Stage-2 escalation stays clean",
          "[router][heuristic]") {
    // Multi-pin net + wide crossing net on 2 layers with walls: forces negotiation conflicts,
    // endgame partial reroutes, tree growth across 4 pads (invalidating the per-tree heuristic
    // cache on each added connection), and Stage-2 fine backward escalation on both hard and
    // penalised searches.
    BoardSpec s;
    s.w = 24000;
    s.h = 16000;
    s.layers = 2;
    s.comps = {{"SMD1", "T1", 3000, 3000}, {"SMD1", "T2", 21000, 3000},
               {"SMD1", "T3", 21000, 13000}, {"SMD1", "T4", 3000, 13000},
               {"SMD1", "W1", 12000, 2000}, {"SMD1", "W2", 12000, 14000}};
    s.nets = {{"TREE", {"T1-1", "T2-1", "T3-1", "T4-1"}}, {"PWR", {"W1-1", "W2-1"}}};
    s.classes = "    (class pwr PWR (rule (width 500) (clearance 250)))\n";
    s.extra_structure =
        "    (keepout \"\" (polygon F.Cu 0  9000 5000 15000 5000 15000 11000 9000 11000))\n";
    const Board b = read_dsn(make_dsn(s));

    RouterOptions o = opts();
    o.max_iterations = 2;
    o.heuristic_trigger = 0;
    o.heuristic_stage2_trigger = 1;
    const RouteResult r = route_board(b, o);
    CHECK(r.connections_routed == r.connections);
    CHECK(verify_routes(b, r, o).empty());
    for (std::size_t ni = 0; ni < r.nets.size(); ++ni)
        if (r.nets[ni].complete()) CHECK(copper_connected(b, r, static_cast<int>(ni)));

    // Repeat with 2 threads to verify determinism with post-negotiation heuristic active.
    o.threads = 2;
    const RouteResult r2 = route_board(b, o);
    CHECK(r2.expansions == r.expansions);
    std::ostringstream s1, s2;
    write_ses(s1, b, r, "t", "t.dsn");
    write_ses(s2, b, r2, "t", "t.dsn");
    CHECK(s1.str() == s2.str());
}

TEST_CASE("router: astar_weight above 1 keeps the plain octile heuristic", "[router][heuristic]") {
    BoardSpec s;
    s.w = 20000;
    s.h = 12000;
    s.layers = 2;
    s.comps = {{"SMD1", "U1", 3000, 6000}, {"SMD1", "U2", 17000, 6000}};
    s.nets = {{"A", {"U1-1", "U2-1"}}};
    s.extra_structure = "    (keepout \"\" (polygon F.Cu 0  9500 2000 10500 2000 10500 10000 9500 10000))\n";
    const Board b = read_dsn(make_dsn(s));

    RouterOptions o = opts();
    o.astar_weight = 1.5;
    o.heuristic_trigger = 0;
    const RouteResult r = route_board(b, o);
    CHECK(r.connections_routed == 1);
    CHECK(verify_routes(b, r, o).empty());
    CHECK(copper_connected(b, r, 0));
    long long coarse_exp = 0;
    for (const auto& ph : r.phases) coarse_exp += ph.coarse_expansions;
    CHECK(coarse_exp == 0);
}

TEST_CASE("router: cached exhausted heuristic does not block a reachable sibling pad on the same net",
          "[router][heuristic]") {
    // Regression: net B has B1 on the left, B2 closer (8 mm) on the right sealed behind wide
    // net A (3 connections so endgame keeps A and reroutes B), and B3 farther (12 mm) on the left
    // in the open. In Prim order, B2 runs first, exhausts the coarse backward heuristic from B1's
    // tree without reaching B2, and caches the exhausted distance map. When B3 then queries the
    // same tree and window, the cache must check B3's own reachability rather than reusing B2's
    // failure.
    BoardSpec s;
    s.w = 14000;
    s.h = 20000;
    s.layers = 1;
    s.with_via = false;
    s.comps = {{"TP1", "A1", 7500, 2000}, {"TP1", "A2", 7500, 7500},
               {"TP1", "A3", 7500, 12500}, {"TP1", "A4", 7500, 18000},
               {"TP1", "B1", 3500, 4000}, {"TP1", "B2", 11500, 4000}, {"TP1", "B3", 3500, 16000}};
    s.nets = {{"A", {"A1-1", "A2-1", "A3-1", "A4-1"}}, {"B", {"B1-1", "B2-1", "B3-1"}}};
    s.classes = "    (class wide A (rule (width 800) (clearance 300)))\n";
    s.extra_structure =
        "    (keepout \"\" (polygon F.Cu 0  -10 -10 14010 -10 14010 1500 -10 1500))\n"
        "    (keepout \"\" (polygon F.Cu 0  -10 18500 14010 18500 14010 20010 -10 20010))\n"
        "    (keepout \"\" (polygon F.Cu 0  -10 -10 1500 -10 1500 20010 -10 20010))\n"
        "    (keepout \"\" (polygon F.Cu 0  12500 -10 14010 -10 14010 20010 12500 20010))\n";
    const Board b = read_dsn(make_dsn(s));

    RouterOptions o = opts();
    o.max_iterations = 2;
    o.repair_rounds = 0;
    o.heuristic_trigger = 0;
    o.heuristic_fail_test = true;
    const RouteResult r = route_board(b, o);
    const int na = b.net_index("A"), nb = b.net_index("B");
    REQUIRE(r.nets[na].complete());
    CHECK(copper_connected(b, r, na));
    CHECK(r.connections_routed == 4);  // A (3) + B1-B3 (1); B2 stays sealed behind A
    CHECK_FALSE(r.nets[nb].wires.empty());
    CHECK(verify_routes(b, r, o).empty());
}

TEST_CASE("router: a board from KR_SELF_CHECK_DSN routes with every self-check clean", "[.][selfcheck-board]") {
    // Plan item 40, by hand: run one exported board (a demo's DSN, as tools/bench.py writes it)
    // with RouterOptions::self_check, which the command line does not offer, and print what it
    // compared. Hidden ([.]): it takes as long as a self-checked run of that board.
    //   KR_SELF_CHECK_DSN=out/video.dsn kr_tests "[selfcheck-board]"
    // The rules are the KiCad demos' (tools/kicad_roundtrip.py project_rules: edge 10, minimum
    // clearance 100, hole clearance 0, hole to hole 250 um). KR_SELF_CHECK_THREADS sets threads.
    const auto path = krtest::environment("KR_SELF_CHECK_DSN");
    if (!path) SKIP("KR_SELF_CHECK_DSN is not set");
    std::ifstream f(*path, std::ios::binary);
    REQUIRE(f);
    std::stringstream text;
    text << f.rdbuf();
    Board b = read_dsn(text.str());
    RouterOptions o;
    o.edge_clearance_um = 10;
    o.min_clearance_um = 100;
    o.hole_clearance_um = 0;
    o.hole_to_hole_um = 250;
    o.explain_unrouted = true;
    o.self_check = true;
    if (const auto t = krtest::environment("KR_SELF_CHECK_THREADS")) o.threads = std::atoi(t->c_str());
    RouteResult r = route_board(b, o);
    const SelfCheck& s = r.work.self_check;
    int reverse_only = 0;
    for (const auto& n : r.nets)
        for (const auto& e : n.explain) reverse_only += e.conflict_cells == 0 && e.reverse_cells > 0;
    WARN("routed " << r.connections_routed << "/" << r.connections << ", expansions " << r.expansions << ", self-check runs "
                   << s.runs << ": conflict_counts " << s.conflict_counts << ", introduced " << s.introduced << ", occupancy "
                   << s.occupancy << ", site_maps " << s.site_maps << ", net_boxes " << s.net_boxes << ", class_tests "
                   << s.class_tests << " of " << s.class_compared << ", forward_reverse " << s.forward_reverse
                   << "; reverse-only explanations " << reverse_only);
    CHECK(s.failures() == 0);
    CHECK(reverse_only == 0);
    CHECK(verify_routes(b, r, o).empty());
    for (std::size_t ni = 0; ni < r.nets.size(); ++ni)
        if (r.nets[ni].complete()) {
            INFO("net " << b.nets[ni].name);
            CHECK(copper_connected(b, r, static_cast<int>(ni)));
        }
}

namespace {
// Plan item 40: a wide track (class W, 600 um) beside a default one (200 um), each held in its
// own column. The pads are tiny, one terminal each; a wall left of W and one right of T leave
// each net a single legal column, and the only way either can move is towards the other.
// Required centre distance: 300 + 100 + 150 clearance = 550 um, plus the routed margin.
// `wide_wins`: W has three pads (two connections), so the endgame reroutes T; else T has them.
BoardSpec wide_beside_default(double dx, bool wide_wins) {
    BoardSpec s;
    s.w = 8000;
    s.h = 8000;
    s.layers = 1;
    s.with_via = false;
    s.width = 200;
    s.clearance = 150;
    s.extra_library = "    (image PT (pin Tiny 1 0 0))\n    (padstack Tiny (shape (circle F.Cu 60)) (attach off))\n";
    s.classes = "    (class wide W (rule (width 600) (clearance 150)))\n";
    const double wx = 3000, tx = wx + dx;
    s.comps = {{"PT", "W1", wx, 2000}, {"PT", "W2", wx, 6000}, {"PT", "T1", tx, 2000}, {"PT", "T2", tx, 6000}};
    if (wide_wins) {
        s.comps.push_back({"PT", "W3", wx, 4000});
        s.nets = {{"W", {"W1-1", "W3-1", "W2-1"}}, {"T", {"T1-1", "T2-1"}}};
    } else {
        s.comps.push_back({"PT", "T3", tx, 4000});
        s.nets = {{"W", {"W1-1", "W2-1"}}, {"T", {"T1-1", "T3-1", "T2-1"}}};
    }
    std::ostringstream ko;
    ko << "    (keepout \"\" (polygon F.Cu 0  -10 -10  " << (wx - 465) << " -10  " << (wx - 465) << " 8010  -10 8010))\n";
    ko << "    (keepout \"\" (polygon F.Cu 0  " << (tx + 265) << " -10  8010 -10  8010 8010  " << (tx + 265) << " 8010))\n";
    s.extra_structure = ko.str();
    return s;
}
}  // namespace

TEST_CASE("router: a wider class beside a default track agrees from both ends at the legal boundary and one cell inside",
          "[router][reverse][selfcheck]") {
    // Plan item 40, the second cause the plan names (a wider class), beside the via case above.
    // 600 um (12 cells at 50 um) is legal and lay inside W's old padded disk (550 + 2m = 620.7
    // um), so before item 40 the reverse test refused it; 550 um (11 cells) is inside the rule.
    for (bool wide_wins : {false, true}) {
        CAPTURE(wide_wins);
        RouterOptions o = opts();
        o.grid_um = 50;
        o.self_check = true;
        o.explain_unrouted = true;
        {
            Board b = read_dsn(make_dsn(wide_beside_default(600.0, wide_wins)));
            RouteResult r = route_board(b, o);
            const int w = b.net_index("W"), t = b.net_index("T");
            REQUIRE(r.nets[w].complete());
            REQUIRE(r.nets[t].complete());
            CHECK(copper_connected(b, r, w));
            CHECK(copper_connected(b, r, t));
            CHECK(verify_routes(b, r, o).empty());
            CHECK(r.work.self_check.forward_reverse == 0);
            CHECK(r.work.self_check.failures() == 0);
        }
        {
            Board b = read_dsn(make_dsn(wide_beside_default(550.0, wide_wins)));
            RouteResult r = route_board(b, o);
            const int w = b.net_index("W"), t = b.net_index("T");
            CHECK(r.nets[w].complete() != r.nets[t].complete());
            if (r.nets[w].complete()) CHECK(copper_connected(b, r, w));
            if (r.nets[t].complete()) CHECK(copper_connected(b, r, t));
            const NetRoute& loser = r.nets[w].complete() ? r.nets[t] : r.nets[w];
            REQUIRE_FALSE(loser.explain.empty());
            CHECK(loser.explain[0].conflict_cells > 0);  // refused by the forward test, not only the reverse
            CHECK(verify_routes(b, r, o).empty());
            CHECK(r.work.self_check.forward_reverse == 0);
            CHECK(r.work.self_check.failures() == 0);
        }
    }
}

TEST_CASE("router: mask keepout uses mask clearance, preserves outer-corner pad access, and checks vias", "[router][keepout]") {
    // Pad U1-1 on B.Cu is 1400 x 1300 um centered at (5000, 5000) -> x in [4300, 5700], y in [4350, 5650].
    // A B.Mask keepout covers x in [4300, 5500], y in [4350, 5650] with mask clearance 50 um (+10 margin = 60 um).
    // With 200 um tracks (half-width 100 um), the remaining strip x in [5500, 5700] has 200 um width:
    // legal at x = 5660..5700 (distance >= 160 um from mask), whereas ordinary 200 um copper clearance
    // (need 310 um) would leave zero terminals on U1-1.
    BoardSpec s;
    s.w = 20000;
    s.h = 10000;
    s.layers = 2;
    s.width = 200;
    s.clearance = 200;
    s.extra_library =
        "    (image JPAD (pin Rect[T]Pad_1400x1300 1 0 0))\n"
        "    (padstack Rect[T]Pad_1400x1300 (shape (rect F.Cu -700 -650 700 650)) (attach off))\n";
    s.comps = {{"JPAD", "U1", 5000, 5000, "back", 0}, {"JPAD", "U2", 15000, 5000, "back", 0}};
    s.nets = {{"NET_A", {"U1-1", "U2-1"}}};
    s.extra_structure =
        "    (keepout \"kr_graphic|mask|U1|B.Mask\" (polygon B.Cu 0 4300 4350 5500 4350 5500 5650 4300 5650 4300 4350) (rule (clearance 50)))\n";
    Board b = read_dsn(make_dsn(s));
    RouterOptions o = opts();
    o.grid_um = 50;
    o.self_check = true;
    RouteResult r = route_board(b, o);
    REQUIRE(r.connections == 1);
    REQUIRE(r.connections_routed == 1);
    CHECK(verify_routes(b, r, o).empty());
    CHECK(copper_connected(b, r, 0));

    // Verifier catches both a track and a via encroaching on the mask keepout, while accepting a
    // via whose copper clears mask_clearance + margin (even if its hole is within hole_clearance).
    RouteResult bad_trk;
    bad_trk.nets.resize(1);
    bad_trk.nets[0].wires.push_back({1, 200, {{5620, 5000}, {8000, 5000}}});  // dist to mask = 20 um < 60 um
    CHECK_FALSE(verify_routes(b, bad_trk, o).empty());

    RouteResult bad_via;
    bad_via.nets.resize(1);
    bad_via.nets[0].vias.push_back({0, {5840, 5000}});  // via r=300 => copper dist = 40 um < 60 um
    CHECK_FALSE(verify_routes(b, bad_via, o).empty());

    RouteResult ok_via;
    ok_via.nets.resize(1);
    // via r=300, drill r=150: at x=5870 copper dist = 70 um >= 60 um (mask OK),
    // drill dist = 220 um < hole_clearance 260 um (not copper, so mask must not trigger hole clearance).
    ok_via.nets[0].vias.push_back({0, {5870, 5000}});
    CHECK(verify_routes(b, ok_via, o).empty());

    // Opening the via mask changes the required via clearance only.
    b.keepouts[0].via_clearance = 100;
    CHECK_FALSE(verify_routes(b, ok_via, o).empty());
    b.keepouts[0].allowed_net = 0;
    CHECK(verify_routes(b, ok_via, o).empty());
}

TEST_CASE("router: a graphic leaves a legal pad landing between grid lines", "[router][keepout]") {
    BoardSpec s;
    s.width = 200;
    s.clearance = 200;
    s.comps = {{"SMD1", "U1", 5000, 5000}, {"SMD1", "U2", 15000, 5000}};
    s.nets = {{"SIG", {"U1-1", "U2-1"}}};
    Board b = read_dsn(make_dsn(s));
    double left = 4320, right = 5680;
    bool can_route = true;
    SECTION("graphic overlaps the pad") {}
    SECTION("graphic ends 10 um before the pad") { left = 5500; }
    SECTION("disjoint graphic leaves insufficient space for the track") {
        left = 5500;
        right = 5645;
        can_route = false;
    }
    b.pads[0].copper[0].shape = Shape::rect(left, 4500, right, 5500);
    // The last grid point on the pad is x=5600. Only x>=5650 clears
    // the mask by the track radius, 50 um clearance and 10 um margin.
    b.keepouts.push_back({Keepout::Kind::Mask, 0, Shape::rect(4000, 3000, 5490, 7000), 50, -1, "U1 mask"});
    RouterOptions o = opts();
    o.grid_um = 100;
    const RouteResult r = route_board(b, o);
    REQUIRE(r.connections == 1);
    REQUIRE(r.connections_routed == (can_route ? 1 : 0));
    CHECK(has_note(r, "off-grid pad access stubs used: 1") == can_route);
    CHECK(copper_connected(b, r, 0) == can_route);
    CHECK(verify_routes(b, r, o).empty());
    CHECK(r.nets[0].vias.empty());
}

TEST_CASE("router: mask web uses the selected via diameter at its grid centre", "[router][keepout]") {
    BoardSpec s;
    s.w = 12000;
    s.h = 5200;
    s.comps = {{"SMD1", "F1", 3500, 2600}, {"SMD1", "B1", 8500, 2600, "back", 0}};
    s.nets = {{"A", {"F1-1", "B1-1"}}};
    Board b = read_dsn(make_dsn(s));
    // An unused library padstack must not close the 2400 um corridor to the 600 um via.
    b.vias.push_back({"unused", 6000, 300, 0, 1});
    for (const Shape& shape : {Shape::rect(0, 0, s.w, 1400), Shape::rect(0, 3800, s.w, s.h)})
        b.keepouts.push_back({Keepout::Kind::Mask, 0, shape, 50, -1, "front mask", 200});
    bool can_route = true;
    SECTION("the smaller via fits between the apertures") { REQUIRE(b.nets[0].via == 0); }
    SECTION("the larger web closes the corridor even to the smaller via") {
        for (auto& mask : b.keepouts) mask.via_clearance = 1000;
        can_route = false;
    }
    SECTION("the aperture owner may use its own web") {
        for (auto& mask : b.keepouts) {
            mask.via_clearance = 1000;
            mask.allowed_net = 0;
        }
    }
    SECTION("overlapping via webs with different owners close the site") {
        b.nets.emplace_back();
        b.nets.back().name = "B";
        b.keepouts[0].allowed_net = 0;
        b.keepouts[1].allowed_net = 1;
        for (auto& mask : b.keepouts) mask.via_clearance = s.h;
        can_route = false;
    }
    RouterOptions o = opts();
    o.grid_um = 100;
    o.self_check = true;
    const RouteResult r = route_board(b, o);
    REQUIRE(r.connections == 1);
    CHECK(r.connections_routed == (can_route ? 1 : 0));
    CHECK(copper_connected(b, r, 0) == can_route);
    CHECK(verify_routes(b, r, o).empty());
    CHECK(r.work.self_check.failures() == 0);
    if (can_route) {
        REQUIRE_FALSE(r.nets[0].vias.empty());
        for (const auto& via : r.nets[0].vias) CHECK(via.padstack == 0);
    }
}

TEST_CASE("router: single-net mask keepout preserves own-net access and blocks foreign wide/default nets", "[router][keepout]") {
    BoardSpec s;
    s.w = 20000;
    s.h = 12000;
    s.layers = 2;
    s.width = 200;
    s.clearance = 200;
    s.comps = {{"SMD1", "G1", 5000, 6000}, {"SMD1", "G2", 15000, 6000},
               {"SMD1", "F1", 10000, 2000}, {"SMD1", "F2", 10000, 10000}};
    s.nets = {{"GND", {"G1-1", "G2-1"}}, {"SIG", {"F1-1", "F2-1"}}};
    s.classes = "    (class wide SIG (rule (width 400) (clearance 250)))\n";
    // Single-net F.Mask opening covering G1-1 and spanning across x in [4000, 11000], y in [5200, 6800]:
    // UTF-8 hex of "GND" = 474e44. GND may enter freely; foreign wide net SIG must detour around it.
    s.extra_structure =
        "    (keepout \"kr_graphic|mask|G1|F.Mask|net=474e44\" (polygon F.Cu 0 4000 5200 11000 5200 11000 6800 4000 6800 4000 5200) (rule (clearance 50)))\n";
    Board b = read_dsn(make_dsn(s));
    RouterOptions o = opts();
    o.self_check = true;
    RouteResult r = route_board(b, o);
    REQUIRE(r.connections == 2);
    REQUIRE(r.connections_routed == 2);
    CHECK(verify_routes(b, r, o).empty());
    CHECK(copper_connected(b, r, 0));
    CHECK(copper_connected(b, r, 1));
    CHECK(r.work.self_check.runs > 0);
    CHECK(r.work.self_check.failures() == 0);

    // Foreign track or via inside GND's single-net mask opening is rejected by the verifier;
    // own-net GND track and via inside it are accepted.
    RouteResult foreign_hit;
    foreign_hit.nets.resize(2);
    foreign_hit.nets[1].wires.push_back({0, 400, {{8000, 6000}, {9000, 6000}}});
    CHECK_FALSE(verify_routes(b, foreign_hit, o).empty());

    RouteResult own_ok;
    own_ok.nets.resize(2);
    own_ok.nets[0].wires.push_back({0, 200, {{5000, 6000}, {10500, 6000}}});
    own_ok.nets[0].vias.push_back({0, {8000, 6000}});
    CHECK(verify_routes(b, own_ok, o).empty());
}

TEST_CASE("router: pad enclosed by <no net> copper graphic stays open with diagnostic or uses legal layer", "[router][keepout]") {
    // Part A: SMD pad wholly enclosed by a <no net> F.Cu copper graphic -> 0/1 routed, kept in
    // denominator, zero violations, and obstructing graphic is reported in notes, issues and explain.
    {
        BoardSpec s;
        s.w = 20000;
        s.h = 12000;
        s.layers = 2;
        s.comps = {{"SMD1", "AE1", 6000, 6000}, {"SMD1", "R1", 14000, 6000}};
        s.nets = {{"ANT", {"AE1-1", "R1-1"}}};
        s.extra_structure =
            "    (keepout \"kr_graphic|copper|AE1|F.Cu\" (polygon F.Cu 0 5000 5000 7000 5000 7000 7000 5000 7000 5000 5000))\n";
        Board b = read_dsn(make_dsn(s));
        RouterOptions o = opts();
        o.explain_unrouted = true;
        RouteResult r = route_board(b, o);
        CHECK(r.connections == 1);
        CHECK(r.connections_off_board == 0);
        CHECK(r.connections_routed == 0);
        CHECK(verify_routes(b, r, o).empty());
        CHECK(has_note(r, "obstructed by footprint AE1 F.Cu copper graphic"));
        REQUIRE_FALSE(r.nets[0].issues.empty());
        CHECK(r.nets[0].issues[0].find("obstructed by footprint AE1 F.Cu copper graphic") != std::string::npos);
        REQUIRE_FALSE(r.nets[0].explain.empty());
        CHECK(r.nets[0].explain[0].kind == "no terminal");
        CHECK(r.nets[0].explain[0].stage.find("obstructed by footprint AE1 F.Cu copper graphic") != std::string::npos);
    }

    // Part B: Through-hole pad whose F.Cu side is enclosed by a <no net> F.Cu copper graphic ->
    // B.Cu remains legal, so the router connects it cleanly on B.Cu with zero violations.
    {
        BoardSpec s;
        s.w = 20000;
        s.h = 12000;
        s.layers = 2;
        s.comps = {{"TP1", "TH1", 6000, 6000}, {"TP1", "R1", 14000, 6000}};
        s.nets = {{"NET_TH", {"TH1-1", "R1-1"}}};
        s.extra_structure =
            "    (keepout \"kr_graphic|copper|TH1|F.Cu\" (polygon F.Cu 0 4500 4500 7500 4500 7500 7500 4500 7500 4500 4500))\n";
        Board b = read_dsn(make_dsn(s));
        RouterOptions o = opts();
        RouteResult r = route_board(b, o);
        REQUIRE(r.connections == 1);
        REQUIRE(r.connections_routed == 1);
        CHECK(verify_routes(b, r, o).empty());
        CHECK(copper_connected(b, r, 0));
        REQUIRE_FALSE(r.nets[0].wires.empty());
        // Must have routed on B.Cu (layer 1), never on obstructed F.Cu (layer 0) at TH1-1.
        for (const auto& w : r.nets[0].wires) CHECK(w.layer == 1);
    }
}

namespace {
// A board crossed from x=9000 to 11000 by a solder-mask aperture on each face, over its whole
// height, so every route from the left pads to the right pads reaches it. With `back_keepout`
// the back face has an ordinary keepout there instead, so every route crosses the front one.
BoardSpec mask_wall(const std::string& suffix, std::vector<krtest::NetDef> nets, std::vector<krtest::Comp> comps,
                    bool back_keepout = false) {
    BoardSpec s;
    s.w = 20000;
    s.h = 6000;
    s.width = 200;
    s.clearance = 200;
    s.comps = std::move(comps);
    s.nets = std::move(nets);
    const std::string wall = " 0 9000 -500 11000 -500 11000 6500 9000 6500 9000 -500)";
    for (const char* face : {"F", "B"}) {
        if (back_keepout && face[0] == 'B') {
            s.extra_structure += "    (keepout \"\" (polygon B.Cu" + wall + ")\n";
            continue;
        }
        s.extra_structure += std::string("    (keepout \"kr_graphic|mask|LOGO1|") + face + ".Mask" + suffix +
                             "\" (polygon " + face + ".Cu" + wall + " (rule (clearance 0)))\n";
    }
    return s;
}
}  // namespace

TEST_CASE("router: a mask aperture that exposes no net is claimed by the one net that crosses it", "[router][keepout]") {
    const std::vector<krtest::Comp> comps = {{"SMD1", "U1", 3000, 3000}, {"SMD1", "U2", 17000, 3000}};
    RouterOptions o = opts();
    // Before: closed to every net, as PR 104 first exported StickHub's LOGO1-4 under U1.
    {
        Board b = read_dsn(make_dsn(mask_wall("", {{"SIG", {"U1-1", "U2-1"}}}, comps)));
        const RouteResult r = route_board(b, o);
        CHECK(r.connections_routed == 0);
    }
    // After: KiCad lets the first net claim it, so the route crosses it with no violation.
    Board b = read_dsn(make_dsn(mask_wall("|claim", {{"SIG", {"U1-1", "U2-1"}}}, comps)));
    REQUIRE(b.keepouts.size() == 2);
    REQUIRE(b.keepouts[0].claimable);
    const RouteResult r = route_board(b, o);
    REQUIRE(r.connections_routed == 1);
    CHECK(r.nets_dropped_by_verifier == 0);
    CHECK(copper_connected(b, r, 0));
    CHECK(verify_routes(b, r, o).empty());
}

TEST_CASE("router: a second net reaching a claimed mask aperture is rolled back by the verifier", "[router][keepout]") {
    const std::vector<krtest::Comp> comps = {{"SMD1", "U1", 3000, 2000}, {"SMD1", "U2", 17000, 2000},
                                     {"SMD1", "U3", 3000, 4000}, {"SMD1", "U4", 17000, 4000}};
    Board b = read_dsn(make_dsn(mask_wall("|claim", {{"A", {"U1-1", "U2-1"}}, {"B", {"U3-1", "U4-1"}}}, comps, true)));
    const int na = b.net_index("A"), nb = b.net_index("B");
    REQUIRE(na >= 0);
    REQUIRE(nb >= 0);
    RouterOptions o = opts();
    const RouteResult r = route_board(b, o);
    // Both nets must cross the front aperture: KiCad would report a bridge, so one is removed. Equal
    // connections: the lower net index keeps its claim, on every run.
    const int keep = std::min(na, nb), drop = std::max(na, nb);
    CHECK(r.connections_routed == 1);
    CHECK(r.nets_dropped_by_verifier == 1);
    CHECK_FALSE(r.nets[keep].wires.empty());
    CHECK(r.nets[drop].wires.empty());
    CHECK(r.nets[drop].vias.empty());
    CHECK(has_note(r, "already claimed by net " + b.nets[keep].name));
    // The second pass, with the aperture given to the net kept, cannot route the other net
    // either (the back is closed), so the first pass stands, and both passes' work is counted.
    CHECK(has_note(r, "mask claims: 1 aperture(s) reached by two nets; second pass with each given to one net "
                      "routed 1, first 1 (kept the first)"));
    long long phase_sum = 0;
    for (const auto& ph : r.phases) phase_sum += ph.expansions;
    CHECK(phase_sum == r.expansions);
    CHECK(std::any_of(r.phases.begin(), r.phases.end(),
                      [](const PhaseProfile& ph) { return ph.name.rfind("mask claims, discarded: ", 0) == 0; }));
    CHECK(copper_connected(b, r, keep));
    CHECK(verify_routes(b, r, o).empty());
    const RouteResult again = route_board(b, o);
    CHECK(again.nets[keep].wires.size() == r.nets[keep].wires.size());
    CHECK(again.nets[drop].wires.empty());
    CHECK(again.expansions == r.expansions);
}

TEST_CASE("router: when two nets reach one claimable aperture, a second pass gives it to one and reroutes the other", "[router][keepout]") {
    // The aperture spans the front from the bottom edge to y=4000; above it the front is free.
    // The back is closed. Both nets take the short way through the aperture in the first pass,
    // and the verifier keeps A. Given to A, the aperture sends B round its top in the second.
    BoardSpec s;
    s.w = 20000;
    s.h = 6000;
    s.width = 200;
    s.clearance = 200;
    s.comps = {{"SMD1", "U1", 3000, 2000}, {"SMD1", "U2", 17000, 2000},
               {"SMD1", "U3", 3000, 3000}, {"SMD1", "U4", 17000, 3000}};
    s.nets = {{"A", {"U1-1", "U2-1"}}, {"B", {"U3-1", "U4-1"}}};
    s.extra_structure =
        "    (keepout \"kr_graphic|mask|LOGO1|F.Mask|claim\" (polygon F.Cu 0 9000 -500 11000 -500 11000 4000 9000 4000 9000 -500)"
        " (rule (clearance 0)))\n"
        "    (keepout \"\" (polygon B.Cu 0 9000 -500 11000 -500 11000 6500 9000 6500 9000 -500))\n";
    Board b = read_dsn(make_dsn(s));
    REQUIRE(b.keepouts.size() == 2);
    REQUIRE(b.keepouts[0].claimable);
    RouterOptions o = opts();
    const RouteResult r = route_board(b, o);
    CHECK(r.connections_routed == 2);
    CHECK(r.nets_dropped_by_verifier == 0);
    CHECK(has_note(r, "(kept the second)"));
    CHECK(copper_connected(b, r, b.net_index("A")));
    CHECK(copper_connected(b, r, b.net_index("B")));
    CHECK(verify_routes(b, r, o).empty());
    long long phase_sum = 0;
    for (const auto& ph : r.phases) phase_sum += ph.expansions;
    CHECK(phase_sum == r.expansions);
}

TEST_CASE("verify: claimable mask apertures follow KiCad's one-net claim by face, via tenting and existing copper", "[verify][keepout]") {
    BoardSpec s;
    s.width = 200;
    s.clearance = 200;
    s.comps = {{"SMD1", "U1", 2000, 1500}, {"SMD1", "U2", 18000, 1500},
               {"SMD1", "U3", 2000, 8500}, {"SMD1", "U4", 18000, 8500}};
    s.nets = {{"A", {"U1-1", "U2-1"}}, {"B", {"U3-1", "U4-1"}}};
    // One aperture on F.Cu (layer 0), x 9000..11000, y 4000..6000, 50 um mask clearance.
    s.extra_structure =
        "    (keepout \"kr_graphic|mask|LOGO1|F.Mask|claim\" (polygon F.Cu 0 9000 4000 11000 4000 11000 6000 9000 6000 9000 4000)"
        " (rule (clearance 50)))\n";
    Board b = read_dsn(make_dsn(s));
    REQUIRE(b.keepouts.size() == 1);
    const int na = b.net_index("A"), nb = b.net_index("B");
    RouterOptions o = opts();
    auto result = [&]() {
        RouteResult r;
        r.nets.resize(b.nets.size());
        return r;
    };
    auto names = [&](const std::vector<Violation>& v, int net) {
        return std::count_if(v.begin(), v.end(), [&](const Violation& x) { return x.net_a == net; });
    };
    // One net, any amount of its copper: legal.
    RouteResult one = result();
    one.nets[na].wires.push_back({0, 200, {{9500, 4500}, {12000, 4500}}});
    one.nets[na].wires.push_back({0, 200, {{8000, 5500}, {12000, 5500}}});
    CHECK(verify_routes(b, one, o).empty());

    // A second net: the one with fewer routed connections is named, and only it.
    RouteResult two = result();
    two.nets[na].wires.push_back({0, 200, {{9500, 4500}, {12000, 4500}}});
    two.nets[nb].wires.push_back({0, 200, {{8000, 5500}, {12000, 5500}}});
    two.nets[na].connections_routed = 1;
    two.nets[nb].connections_routed = 2;
    auto v = verify_routes(b, two, o);
    CHECK(names(v, na) == 1);
    CHECK(names(v, nb) == 0);

    // The other face is not exposed by this aperture.
    RouteResult face = result();
    face.nets[na].wires.push_back({0, 200, {{9500, 4500}, {12000, 4500}}});
    face.nets[nb].wires.push_back({1, 200, {{8000, 5500}, {12000, 5500}}});
    CHECK(verify_routes(b, face, o).empty());

    // A track 5 um beyond the 50 um mask clearance (+10 um margin) does not claim it.
    RouteResult short_of = result();
    short_of.nets[na].wires.push_back({0, 200, {{9500, 4500}, {12000, 4500}}});
    short_of.nets[nb].wires.push_back({0, 200, {{8835, 3000}, {8835, 7000}}});  // copper edge 8935: 65 um away
    CHECK(verify_routes(b, short_of, o).empty());
    short_of.nets[nb].wires[0] = {0, 200, {{8845, 3000}, {8845, 7000}}};      // 55 um: inside 60
    CHECK(names(verify_routes(b, short_of, o), nb) == 1);

    // A tented via claims only by its copper; an untented one also by its own opening.
    RouteResult via = result();
    via.nets[na].wires.push_back({0, 200, {{9500, 4500}, {12000, 4500}}});
    via.nets[nb].vias.push_back({0, {8600, 5000}});  // r=300: copper edge 8900, 100 um away
    CHECK(verify_routes(b, via, o).empty());
    b.keepouts[0].via_clearance = 120;  // untented: the via's opening reaches 130 um
    CHECK(names(verify_routes(b, via, o), nb) == 1);
    b.keepouts[0].via_clearance = -1;

    // Existing copper claims first and cannot be rolled back, whatever the counts.
    b.fixed_wires.push_back({nb, 0, 200, {{8000, 5500}, {12000, 5500}}});
    RouteResult late = result();
    late.nets[na].wires.push_back({0, 200, {{9500, 4500}, {12000, 4500}}});
    late.nets[na].connections_routed = 5;
    v = verify_routes(b, late, o);
    CHECK(names(v, na) == 1);

    // A one-point fixed path is still copper. Put its dot inside the opening,
    // more than copper clearance away from A's routed track.
    b.fixed_wires.back().pts = {{10000, 5500}};
    CHECK(names(verify_routes(b, late, o), na) == 1);
    b.fixed_wires.clear();

    // Zero mask clearance and zero margin still count copper touching the aperture.
    b.keepouts[0].clearance = 0;
    o.clearance_margin_um = 0;
    CHECK(names(verify_routes(b, two, o), na) == 1);
    short_of.nets[nb].wires[0] = {0, 200, {{8895, 3000}, {8895, 7000}}};  // 5 um gap
    CHECK(verify_routes(b, short_of, o).empty());

    // Without the flag the same aperture is closed, as before.
    b.keepouts[0].claimable = false;
    CHECK_FALSE(verify_routes(b, one, o).empty());
}

TEST_CASE("router: step 09 glasgow_revC terminal-admission fixture distinguishes keepout window, dup pins, and genuine blocks",
          "[router][dsn][glasgow]") {
    // Representative 4-layer fixture modelled on bench/corpus/krt/glasgow_revC.kicad_pcb +
    // glasgow_revC.kicad_pro (width 200 um, clearance 200 um, edge 500 um, hole 250/250 um,
    // 100 um grid). Distinguishes:
    //   1. Import/mapping defect: (keepout "" (polygon L ...) (window (polygon L ...))) loses its
    //      interior window in read_keepout_shapes(), blocking all F.Cu/B.Cu SMD pads and all vias
    //      while allowing through-hole pads to route on In1.Cu/In2.Cu with 0 vias.
    //   2. Explicit @N duplicate-pin tokens (U_DUP-EP U_DUP-EP@1 U_DUP-EP@2, as KiCad 10.0.8
    //      writes them): at baseline 9557422, pads_of() expanded the bare token and re-added the
    //      explicit @N tokens (6 memberships / 2 U_DUP-EP@1 diagnostics for 4 physical pads);
    //      PR #98 fixes explicit @N binding to 4 unique memberships / 1 diagnostic per blocked SMD
    //      pad. Assertions below check the membership-to-diagnostic invariant across the #98
    //      transition while #98's own reader tests lock exact single-membership binding.
    //   3. Genuinely illegal access points: U_RIM-1 inside the border keepout rim (outside the
    //      window), and U_TIGHT-2 flanked by foreign-net GuardRect pads 400 um apart (200 um < 310 um).
    auto make_glasgow_fixture = [](const std::string& keepout_structure) {
        BoardSpec s;
        s.w = 30000;
        s.h = 20000;
        s.layers = 4;
        s.width = 200;
        s.clearance = 200;
        s.extra_structure = keepout_structure;
        s.extra_library =
            "    (image G_SMD1 (pin SmdRect 1 0 0))\n"
            "    (image G_TH1 (pin ThRound 1 0 0))\n"
            "    (image TIGHT3 (pin GuardRect 1 -500 0) (pin FineRect 2 0 0) (pin GuardRect 3 500 0))\n"
            "    (image DUP_EP (pin SmdRect EP 0 0) (pin SmdRect EP@1 1000 0) (pin ThRound EP@2 2000 0))\n"
            "    (padstack SmdRect (shape (rect F.Cu -300 -300 300 300)) (attach off))\n"
            "    (padstack GuardRect (shape (rect F.Cu -300 -250 300 250)) (attach off))\n"
            "    (padstack FineRect (shape (rect F.Cu -125 -250 125 250)) (attach off))\n"
            "    (padstack ThRound (shape (circle F.Cu 1200)) (shape (circle In1.Cu 1200))"
            " (shape (circle In2.Cu 1200)) (shape (circle B.Cu 1200)) (attach off))\n";
        s.comps = {
            {"G_SMD1", "U_F1", 8000, 10000, "front", 0},    {"G_SMD1", "U_F2", 12000, 10000, "front", 0},
            {"G_SMD1", "U_B1", 8000, 14000, "back", 0},     {"G_SMD1", "U_B2", 12000, 14000, "back", 0},
            {"G_SMD1", "U_RIM", 1000, 10000, "front", 0},   {"G_SMD1", "U_RIM2", 6000, 10000, "front", 0},
            {"G_SMD1", "U_PFAR", 25000, 10000, "front", 0}, {"G_TH1", "J_TH1", 8000, 6000, "front", 0},
            {"G_TH1", "J_TH2", 14000, 6000, "front", 0},    {"G_TH1", "J_DUP", 24000, 6000, "front", 0},
            {"TIGHT3", "U_TIGHT", 22000, 10000, "front", 0}, {"DUP_EP", "U_DUP", 18000, 6000, "front", 0},
        };
        s.nets = {
            {"N_SMD_FRONT", {"U_F1-1", "U_F2-1"}},
            {"N_SMD_BACK", {"U_B1-1", "U_B2-1"}},
            {"N_TH_INNER", {"J_TH1-1", "J_TH2-1"}},
            {"N_RIM_BLOCKED", {"U_RIM-1", "U_RIM2-1"}},
            {"N_PITCH_BLOCKED", {"U_TIGHT-2", "U_PFAR-1"}},
            {"N_PITCH_GUARD", {"U_TIGHT-1", "U_TIGHT-3"}},
            {"N_DUP_EXPLICIT", {"U_DUP-EP", "U_DUP-EP@1", "U_DUP-EP@2", "J_DUP-1"}},
        };
        return make_dsn(s);
    };
    auto glasgow_opts = []() {
        RouterOptions o = opts();
        o.edge_clearance_um = 500;
        o.hole_clearance_um = 250;
        o.hole_to_hole_um = 250;
        return o;
    };
    auto count_notes = [](const RouteResult& r, const std::string& sub) {
        int n = 0;
        for (const auto& s : r.notes)
            if (s.find(sub) != std::string::npos) ++n;
        return n;
    };

    SECTION("hollow keepout with (window ...) as exported by KiCad 10.0.8 restores interior access and preserves genuine blocks") {
        const std::string hollow_ko =
            "    (keepout \"\" (polygon F.Cu 0  0 0  30000 0  30000 20000  0 20000  0 0)"
            " (window (polygon F.Cu 0  2000 2000  28000 2000  28000 18000  2000 18000  2000 2000)))\n"
            "    (keepout \"\" (polygon B.Cu 0  0 0  30000 0  30000 20000  0 20000  0 0)"
            " (window (polygon B.Cu 0  2000 2000  28000 2000  28000 18000  2000 18000  2000 2000)))\n";
        const Board b = read_dsn(make_glasgow_fixture(hollow_ko));
        const RouterOptions o = glasgow_opts();
        const RouteResult r = route_board(b, o);

        CHECK(r.grid_um == Catch::Approx(100.0));
        // Step 16: keepout (window ...) is respected so all interior F.Cu/B.Cu SMD pads and TH pads
        // get legal terminals and route cleanly.
        for (const char* pad : {"U_F1-1", "U_F2-1", "U_B1-1", "U_B2-1", "U_DUP-EP", "U_DUP-EP@1"})
            CHECK(count_notes(r, std::string("pad ") + pad + " ") == 0);
        for (const char* name : {"N_SMD_FRONT", "N_SMD_BACK", "N_TH_INNER", "N_PITCH_GUARD", "N_DUP_EXPLICIT"}) {
            const int ni = b.net_index(name);
            REQUIRE(r.nets[ni].complete());
            CHECK(copper_connected(b, r, ni));
        }

        // Genuinely illegal pad inside the border keepout rim stays rejected; interior mate is legal.
        CHECK(count_notes(r, "pad U_RIM-1 (net N_RIM_BLOCKED) has no legal grid terminal") == 1);
        CHECK(count_notes(r, "pad U_RIM2-1 (net N_RIM_BLOCKED) has no legal grid terminal") == 0);
        CHECK(r.nets[b.net_index("N_RIM_BLOCKED")].connections_routed == 0);

        // Genuinely illegal fine-pitch pad (flanked 400 um apart, <= 200 um < 310 um) stays rejected.
        CHECK(count_notes(r, "pad U_TIGHT-2 (net N_PITCH_BLOCKED) has no legal grid terminal") == 1);
        CHECK(count_notes(r, "pad U_PFAR-1 (net N_PITCH_BLOCKED) has no legal grid terminal") == 0);
        CHECK(r.nets[b.net_index("N_PITCH_BLOCKED")].connections_routed == 0);

        // Explicit @N tokens: preserve #95's per-physical-pin binding invariant across the #98
        // transition (4 unique pads; 6 entries at 9557422 or 4 entries with #98) while asserting
        // zero interior no-terminal diagnostics and full routing under the repaired keepout window.
        const int dup_i = b.net_index("N_DUP_EXPLICIT");
        const auto& dup_pads = b.nets[dup_i].pads;
        std::vector<int> unique_dup = dup_pads;
        std::sort(unique_dup.begin(), unique_dup.end());
        unique_dup.erase(std::unique(unique_dup.begin(), unique_dup.end()), unique_dup.end());
        CHECK(unique_dup.size() == 4);
        auto pin_bindings = [&](const char* ref, const char* pin) {
            int n = 0;
            for (int pi : dup_pads)
                if (b.pads[static_cast<std::size_t>(pi)].ref == ref && b.pads[static_cast<std::size_t>(pi)].pin == pin) ++n;
            return n;
        };
        const int ep_n = pin_bindings("U_DUP", "EP");
        const int ep1_n = pin_bindings("U_DUP", "EP@1");
        const int ep2_n = pin_bindings("U_DUP", "EP@2");
        const int jdup_n = pin_bindings("J_DUP", "1");
        CHECK(ep_n == 1);
        CHECK((ep1_n == 1 || ep1_n == 2));
        CHECK(ep2_n == ep1_n);
        CHECK(jdup_n == 1);
        CHECK(count_notes(r, "(net N_DUP_EXPLICIT) has no legal grid terminal") == 0);
        CHECK(count_notes(r, "pad U_DUP-EP (net N_DUP_EXPLICIT) has no legal grid terminal") == 0);
        CHECK(count_notes(r, "pad U_DUP-EP@1 (net N_DUP_EXPLICIT) has no legal grid terminal") == 0);
        CHECK(count_notes(r, "pad U_DUP-EP@2 (net N_DUP_EXPLICIT) has no legal grid terminal") == 0);
        CHECK(count_notes(r, "pad J_DUP-1 (net N_DUP_EXPLICIT) has no legal grid terminal") == 0);
        CHECK(r.nets[dup_i].connections == static_cast<int>(dup_pads.size()) - 1);
        CHECK(r.nets[dup_i].connections_routed == r.nets[dup_i].connections);
        CHECK(verify_routes(b, r, o).empty());

        // Determinism across thread counts on the hollow keepout board.
        RouterOptions o2 = o;
        o2.threads = 2;
        const RouteResult r2 = route_board(b, o2);
        std::ostringstream s1, s2;
        write_ses(s1, b, r, "g.ses", "g.dsn");
        write_ses(s2, b, r2, "g.ses", "g.dsn");
        CHECK(s1.str() == s2.str());
        CHECK(r2.expansions == r.expansions);
    }

    SECTION("same border-frame keepout decomposed into 4 rim bars separates legal interior pads from genuine blocks") {
        // Geometrically equivalent border frame [0,30]x[0,20] \ [2,28]x[2,18] on F.Cu and B.Cu.
        auto frame_bars = [](const char* layer) {
            std::ostringstream ss;
            ss << "    (keepout \"\" (polygon " << layer << " 0  0 0  30000 0  30000 2000  0 2000  0 0))\n";
            ss << "    (keepout \"\" (polygon " << layer << " 0  0 18000  30000 18000  30000 20000  0 20000  0 18000))\n";
            ss << "    (keepout \"\" (polygon " << layer << " 0  0 2000  2000 2000  2000 18000  0 18000  0 2000))\n";
            ss << "    (keepout \"\" (polygon " << layer << " 0  28000 2000  30000 2000  30000 18000  28000 18000  28000 2000))\n";
            return ss.str();
        };
        const Board b = read_dsn(make_glasgow_fixture(frame_bars("F.Cu") + frame_bars("B.Cu")));
        const RouterOptions o = glasgow_opts();
        const RouteResult r = route_board(b, o);

        // Interior-window SMD nets, TH net, guard net, and explicit @N net all route cleanly once
        // the window is respected.
        for (const char* name : {"N_SMD_FRONT", "N_SMD_BACK", "N_TH_INNER", "N_PITCH_GUARD", "N_DUP_EXPLICIT"}) {
            const int ni = b.net_index(name);
            REQUIRE(r.nets[ni].complete());
            CHECK(copper_connected(b, r, ni));
        }
        CHECK(count_notes(r, "(net N_DUP_EXPLICIT) has no legal grid terminal") == 0);
        // Genuinely illegal pad inside the border keepout rim stays rejected.
        CHECK(count_notes(r, "pad U_RIM-1 (net N_RIM_BLOCKED) has no legal grid terminal") == 1);
        CHECK(count_notes(r, "pad U_RIM2-1 (net N_RIM_BLOCKED) has no legal grid terminal") == 0);
        CHECK(r.nets[b.net_index("N_RIM_BLOCKED")].connections_routed == 0);

        // Genuinely illegal fine-pitch pad (flanked 400 um apart, <= 200 um < 310 um) stays rejected.
        CHECK(count_notes(r, "pad U_TIGHT-2 (net N_PITCH_BLOCKED) has no legal grid terminal") == 1);
        CHECK(count_notes(r, "pad U_PFAR-1 (net N_PITCH_BLOCKED) has no legal grid terminal") == 0);
        CHECK(r.nets[b.net_index("N_PITCH_BLOCKED")].connections_routed == 0);

        CHECK(verify_routes(b, r, o).empty());
    }
}

TEST_CASE("router and verifier: keepout (window ...) preserves rim clearances, vias, notches and wide classes",
          "[router][verify][keepout][window]") {
    SECTION("vias route inside hollow keepout window and respect rim clearance margin") {
        BoardSpec s;
        s.w = 24000;
        s.h = 16000;
        s.layers = 2;
        s.width = 200;
        s.clearance = 200;
        // Perimeter keepout on both layers with an interior window [2000,22000]x[2000,14000],
        // plus an F.Cu barrier across x=11500..12500 forcing net N to drop vias inside the window.
        s.extra_structure =
            "    (keepout \"\" (polygon F.Cu 0  0 0  24000 0  24000 16000  0 16000  0 0)"
            " (window (polygon F.Cu 0  2000 2000  22000 2000  22000 14000  2000 14000  2000 2000)))\n"
            "    (keepout \"\" (polygon B.Cu 0  0 0  24000 0  24000 16000  0 16000  0 0)"
            " (window (polygon B.Cu 0  2000 2000  22000 2000  22000 14000  2000 14000  2000 2000)))\n"
            "    (keepout \"\" (rect F.Cu 11500 0 12500 16000))\n";
        s.comps = {{"SMD1", "U1", 6000, 8000}, {"SMD1", "U2", 18000, 8000}};
        s.nets = {{"N", {"U1-1", "U2-1"}}};
        const Board b = read_dsn(make_dsn(s));
        const RouterOptions o = opts();
        const RouteResult r = route_board(b, o);
        REQUIRE(r.nets[0].complete());
        CHECK(copper_connected(b, r, 0));
        CHECK(r.nets[0].vias.size() >= 2);
        CHECK(verify_routes(b, r, o).empty());

        // Exact verifier enforces the 10 um safety margin at the hole rim (y = 2000):
        // track half-width 100 + clearance 200 + margin 10 = 310 um -> y = 2315 ok, y = 2305 fails.
        RouteResult probe;
        probe.nets.resize(b.nets.size());
        probe.nets[0].wires.push_back({0, 200, {{5000, 2315}, {9000, 2315}}});
        CHECK(verify_routes(b, probe, o).empty());
        probe.nets[0].wires.back().pts = {{5000, 2305}, {9000, 2305}};
        CHECK_FALSE(verify_routes(b, probe, o).empty());

        // Via (diameter 600 -> r=300) + clearance 200 + margin 10 = 510 um from hole rim (y=2000):
        // y = 2515 ok, y = 2505 fails, y = 1000 (on solid rim) fails.
        probe.nets[0].wires.clear();
        const int via = b.nets[0].via;
        probe.nets[0].vias.push_back({via, {7000, 2515}});
        CHECK(verify_routes(b, probe, o).empty());
        probe.nets[0].vias.back().pos = {7000, 2505};
        CHECK_FALSE(verify_routes(b, probe, o).empty());
        probe.nets[0].vias.back().pos = {7000, 1000};
        CHECK_FALSE(verify_routes(b, probe, o).empty());
    }

    SECTION("via_keepout and wire_keepout honor (window ...) independently") {
        BoardSpec s;
        s.w = 24000;
        s.h = 16000;
        s.layers = 2;
        s.width = 200;
        s.clearance = 200;
        // Full-board via_keepout with one opening at [7000,11000]x[6000,10000]; F.Cu wall forces a via
        // from F.Cu to B.Cu strictly inside the via_keepout window.
        s.extra_structure =
            "    (via_keepout \"\" (rect signal 0 0 24000 16000) (window (rect signal 7000 6000 11000 10000)))\n"
            "    (wire_keepout \"\" (rect B.Cu 0 0 24000 16000) (window (rect B.Cu 6000 5000 20000 11000)))\n"
            "    (keepout \"\" (rect F.Cu 13000 0 14000 16000))\n";
        s.comps = {{"SMD1", "U1", 4000, 8000, "front", 0}, {"SMD1", "U2", 18000, 8000, "back", 0}};
        s.nets = {{"N", {"U1-1", "U2-1"}}};
        const Board b = read_dsn(make_dsn(s));
        const RouterOptions o = opts();
        const RouteResult r = route_board(b, o);
        REQUIRE(r.nets[0].complete());
        CHECK(copper_connected(b, r, 0));
        REQUIRE_FALSE(r.nets[0].vias.empty());
        for (const auto& v : r.nets[0].vias) {
            CHECK(v.pos.x > 7000);
            CHECK(v.pos.x < 11000);
            CHECK(v.pos.y > 6000);
            CHECK(v.pos.y < 10000);
        }
        CHECK(verify_routes(b, r, o).empty());
    }

    SECTION("non-convex notched window and wide net class with self_check route around notch cleanly") {
        BoardSpec s;
        s.w = 24000;
        s.h = 16000;
        s.layers = 2;
        s.width = 200;
        s.clearance = 200;
        // Notched window on F.Cu: solid peninsula sticks up at x=[10000,14000], y=[0,10000];
        // corridor stays open above it at y=[10000,14500].
        s.extra_structure =
            "    (keepout \"\" (polygon F.Cu 0  0 0  24000 0  24000 16000  0 16000  0 0)"
            " (window (polygon F.Cu 0  1500 1500  10000 1500  10000 10000  14000 10000"
            "  14000 1500  22500 1500  22500 14500  1500 14500  1500 1500)))\n"
            "    (keepout \"\" (rect B.Cu 0 0 24000 16000))\n";
        s.comps = {{"SMD1", "U1", 5000, 5000}, {"SMD1", "U2", 19000, 5000},
                   {"SMD1", "W1", 5000, 7500}, {"SMD1", "W2", 19000, 7500}};
        s.nets = {{"SIG", {"U1-1", "U2-1"}}, {"PWR", {"W1-1", "W2-1"}}};
        s.classes = "    (class power PWR (rule (width 500) (clearance 300)))\n";
        const Board b = read_dsn(make_dsn(s));
        RouterOptions o = opts();
        o.self_check = true;
        const RouteResult r = route_board(b, o);
        for (int ni : {0, 1}) {
            REQUIRE(r.nets[ni].complete());
            CHECK(copper_connected(b, r, ni));
        }
        CHECK(r.work.self_check.failures() == 0);
        CHECK(r.work.self_check.class_compared > 0);
        CHECK(verify_routes(b, r, o).empty());

        // Verifier rejects a straight track cutting across the solid notch.
        RouteResult cut;
        cut.nets.resize(b.nets.size());
        cut.nets[0].wires.push_back({0, 200, {{5000, 5000}, {19000, 5000}}});
        CHECK_FALSE(verify_routes(b, cut, o).empty());
    }

    SECTION("signal/power reserved window layers enforce layer-specific access and through-via legality") {
        auto make_mixed_3l = [](const std::string& keepout_block) {
            return std::string(
                "(pcb mixed_ko\n"
                "  (resolution um 10) (unit um)\n"
                "  (structure\n"
                "    (layer F.Cu (type signal))\n"
                "    (layer In1.Cu (type power))\n"
                "    (layer B.Cu (type signal))\n"
                "    (boundary (path pcb 0  0 0  20000 0  20000 12000  0 12000  0 0))\n") +
                keepout_block +
                "    (via \"Via[0-2]_600:300_um\")\n"
                "    (rule (width 200) (clearance 200))\n"
                "  )\n"
                "  (placement\n"
                "    (component SMD1 (place U1 5000 6000 front 0) (place U2 15000 6000 front 0)\n"
                "                    (place UV 5000 8000 front 0) (place UB 15000 8000 back 0))\n"
                "  )\n"
                "  (library\n"
                "    (image SMD1 (pin Smd 1 0 0))\n"
                "    (padstack Smd (shape (rect F.Cu -300 -300 300 300)) (attach off))\n"
                "    (padstack \"Via[0-2]_600:300_um\" (shape (circle F.Cu 600)) (shape (circle In1.Cu 600)) (shape (circle B.Cu 600)) (attach off))\n"
                "  )\n"
                "  (network\n"
                "    (net NF (pins U1-1 U2-1))\n"
                "    (net NV (pins UV-1 UB-1))\n"
                "    (class kicad_default NF NV (circuit (use_via \"Via[0-2]_600:300_um\")) (rule (width 200) (clearance 200)))\n"
                "  )\n"
                "  (wiring)\n"
                ")\n";
        };
        const RouterOptions o = opts();

        // F.Cu (signal) keepout with (window (rect power ...)): F.Cu stays solid -> blocks track and through-via.
        {
            const Board b = read_dsn(make_mixed_3l(
                "    (keepout \"\" (rect F.Cu 0 0 20000 12000) (window (rect power 2000 2000 18000 10000)))\n"));
            const RouteResult r = route_board(b, o);
            CHECK(r.connections_routed == 0);
            RouteResult probe;
            probe.nets.resize(b.nets.size());
            probe.nets[0].wires.push_back({0, 200, {{5000, 6000}, {15000, 6000}}});
            CHECK_FALSE(verify_routes(b, probe, o).empty());
            probe.nets[0].wires.clear();
            probe.nets[0].vias.push_back({b.nets[0].via, {10000, 6000}});
            CHECK_FALSE(verify_routes(b, probe, o).empty());
        }

        // pcb outer + signal window: F.Cu and B.Cu have the window, In1.Cu (power) stays solid ->
        // F.Cu track is legal inside the window, but In1.Cu track and through-via are rejected.
        {
            const Board b = read_dsn(make_mixed_3l(
                "    (keepout \"\" (rect pcb 0 0 20000 12000) (window (rect signal 2000 2000 18000 10000)))\n"));
            RouteResult probe;
            probe.nets.resize(b.nets.size());
            probe.nets[0].wires.push_back({0, 200, {{6000, 4000}, {14000, 4000}}});
            CHECK(verify_routes(b, probe, o).empty());  // legal on F.Cu
            probe.nets[0].wires[0].layer = 1;
            CHECK_FALSE(verify_routes(b, probe, o).empty());  // blocked on In1.Cu (power)
            probe.nets[0].wires.clear();
            probe.nets[0].vias.push_back({b.nets[0].via, {10000, 4000}});
            CHECK_FALSE(verify_routes(b, probe, o).empty());  // through-via blocked by solid In1.Cu
        }

        // signal outer + signal window: only F.Cu/B.Cu get the punctured keepout (In1.Cu unaffected) ->
        // front-to-back net routes cleanly with a through-via inside the window.
        {
            const std::string dsn =
                "(pcb mixed_ok (resolution um 10) (unit um)\n"
                "  (structure\n"
                "    (layer F.Cu (type signal)) (layer In1.Cu (type power)) (layer B.Cu (type signal))\n"
                "    (boundary (path pcb 0  0 0  20000 0  20000 12000  0 12000  0 0))\n"
                "    (keepout \"\" (rect signal 0 0 20000 12000) (window (rect signal 2000 2000 18000 10000)))\n"
                "    (via \"Via[0-2]_600:300_um\") (rule (width 200) (clearance 200)))\n"
                "  (placement (component SMD1 (place U1 5000 6000 front 0) (place UB 15000 6000 back 0)))\n"
                "  (library (image SMD1 (pin Smd 1 0 0))\n"
                "    (padstack Smd (shape (rect F.Cu -300 -300 300 300)) (attach off))\n"
                "    (padstack \"Via[0-2]_600:300_um\" (shape (circle F.Cu 600)) (shape (circle In1.Cu 600)) (shape (circle B.Cu 600)) (attach off)))\n"
                "  (network (net NV (pins U1-1 UB-1))\n"
                "    (class kicad_default NV (circuit (use_via \"Via[0-2]_600:300_um\")) (rule (width 200) (clearance 200))))\n"
                "  (wiring))\n";
            const Board b = read_dsn(dsn);
            const RouteResult r = route_board(b, o);
            REQUIRE(r.nets[0].complete());
            CHECK(copper_connected(b, r, 0));
            CHECK(r.nets[0].vias.size() >= 1);
            CHECK(verify_routes(b, r, o).empty());
        }
    }

    SECTION("overlapping rectangular windows and multi-segment path windows admit legal vias and tracks across seams") {
        // Overlapping windows [6000,10100]x[5000,7000] and [9900,14000]x[5000,7000] centered at (10000,6000):
        // union rim distance at (10000,6000) is 1000 um; a 600 um via clears by 700 um >= 210 um.
        BoardSpec s;
        s.w = 20000;
        s.h = 12000;
        s.layers = 2;
        s.width = 200;
        s.clearance = 200;
        s.extra_structure =
            "    (via_keepout \"\" (rect signal 0 0 20000 12000)"
            " (window (rect signal 8000 5000 10100 7000))"
            " (window (rect signal 9900 5000 12000 7000)))\n"
            "    (keepout \"\" (rect F.Cu 0 0 20000 12000)"
            " (window (path F.Cu 2000  3000 6000  10000 6000  17000 6000)))\n";
        s.comps = {{"SMD1", "U1", 4500, 6000, "front", 0}, {"SMD1", "U2", 15500, 6000, "back", 0}};
        s.nets = {{"N", {"U1-1", "U2-1"}}};
        const Board b = read_dsn(make_dsn(s));
        const RouterOptions o = opts();
        const RouteResult r = route_board(b, o);
        REQUIRE(r.nets[0].complete());
        CHECK(copper_connected(b, r, 0));
        CHECK(r.nets[0].vias.size() >= 1);
        CHECK(verify_routes(b, r, o).empty());

        // Exact verifier accepts a via centered on the overlapping-rect seam (10000,6000) and a
        // track spanning the multi-segment path seam (5000,6000)-(15000,6000), while rejecting
        // copper violating the exposed rim clearance.
        RouteResult probe;
        probe.nets.resize(b.nets.size());
        probe.nets[0].vias.push_back({b.nets[0].via, {10000, 6000}});
        probe.nets[0].wires.push_back({0, 200, {{5000, 6000}, {15000, 6000}}});
        CHECK(verify_routes(b, probe, o).empty());
        // Too close to exposed top rim (y = 7000): 600 um via needs 300 + 210 = 510 um -> y = 6500 fails.
        probe.nets[0].vias[0].pos = {10000, 6500};
        CHECK_FALSE(verify_routes(b, probe, o).empty());
    }
}

namespace {
// Two-layer boards on which repair often undoes a move because the moved net's new copper
// crosses a net already locked (seeds found by a scan of 400 such boards, 2026-11-29).
Board locked_repair_board(int seed) {
    std::mt19937 rng(static_cast<unsigned>(seed + 5000));
    BoardSpec s;
    s.w = 12000;
    s.h = 9000;
    s.layers = 2;
    int nnets = 8 + static_cast<int>(rng() % 6), k = 0;
    for (int n = 0; n < nnets; ++n) {
        int np = 2 + static_cast<int>(rng() % 2);
        krtest::NetDef nd{"N" + std::to_string(n), {}};
        for (int p = 0; p < np; ++p) {
            std::string ref = "P" + std::to_string(k++);
            double x = 1500 + static_cast<double>(rng() % 19) * 500, y = 1500 + static_cast<double>(rng() % 13) * 500;
            s.comps.push_back({"SMD1", ref, x, y});
            nd.pins.push_back(ref + "-1");
        }
        s.nets.push_back(nd);
    }
    return read_dsn(make_dsn(s));
}

// The first count of the repair note ("undid N moves whose new copper crossed a locked net"), 0 without it.
long long locked_undone(const RouteResult& r) {
    for (const auto& n : r.notes) {
        const auto at = n.find("rip-up repair undid ");
        if (at != std::string::npos) return std::stoll(n.substr(at + 20));
    }
    return 0;
}
}  // namespace

TEST_CASE("router: repair counts the moves it undoes for crossing a locked net", "[router][repair]") {
    // Seed 7: five moves undone on main before plan item 40, two with item 40's exact rim check,
    // three once boxed-in random SMD pads unlock exact via-in-pad sites (Step K2).
    Board b = locked_repair_board(7);
    RouterOptions o = opts();
    o.max_iterations = 2;
    const RouteResult r = route_board(b, o);
    CHECK(locked_undone(r) == 3);
    CHECK(has_note(r, "that met more than 4 blockers"));
    CHECK_FALSE(has_note(r, "searches went round locked nets"));  // off by default
}

TEST_CASE("router: repair_bar_locked goes round locked nets, cleanly and the same on any thread count", "[router][repair]") {
    long long undone_off = 0, undone_on = 0;
    int boards = 0;
    // Seeds 29 and 33 no longer trigger locked-net repair undos after plan item 40; seeds 44
    // and 60 from the same generator replace them so all seven boards exercise the bar.
    for (int seed : {0, 7, 44, 45, 57, 60, 78}) {
        INFO("seed " << seed);
        Board b = locked_repair_board(seed);
        RouterOptions o = opts();
        o.max_iterations = 2;
        const RouteResult off = route_board(b, o);
        o.repair_bar_locked = true;
        const RouteResult on = route_board(b, o);
        undone_off += locked_undone(off);
        undone_on += locked_undone(on);
        CHECK(has_note(on, "searches went round locked nets"));
        CHECK(verify_routes(b, on, opts()).empty());
        CHECK(on.nets_dropped_by_verifier == 0);
        for (std::size_t n = 0; n < on.nets.size(); ++n)
            if (on.nets[n].complete()) CHECK(copper_connected(b, on, static_cast<int>(n)));
        // The barred cells are per search context: the session does not depend on the threads.
        o.threads = 4;
        const RouteResult on4 = route_board(b, o);
        CHECK(on4.connections_routed == on.connections_routed);
        CHECK(on4.expansions == on.expansions);
        REQUIRE(on4.nets.size() == on.nets.size());
        for (std::size_t n = 0; n < on.nets.size(); ++n) {
            REQUIRE(on4.nets[n].wires.size() == on.nets[n].wires.size());
            for (std::size_t w = 0; w < on.nets[n].wires.size(); ++w) {
                const auto &p4 = on4.nets[n].wires[w].pts, &p1 = on.nets[n].wires[w].pts;
                REQUIRE(p4.size() == p1.size());
                for (std::size_t k = 0; k < p1.size(); ++k) CHECK((p4[k].x == p1[k].x && p4[k].y == p1[k].y));
            }
        }
        ++boards;
    }
    CHECK(boards == 7);
    // Fewer moves crossed a locked net. Not none: the bar covers what the counts the search
    // reads hold for a track of the default class, not a via's or a wider class's reach.
    CHECK(undone_on < undone_off);
    CHECK(undone_on > 0);
}

TEST_CASE("wide_batch routes congested multi-net boards cleanly and deterministically across thread counts", "[router][wide_batch]") {
    // 20 crossing two-pin nets on a 2-layer board: enough nets (>= 16) to exercise multi-wave
    // Jacobi negotiation, own-stamp subtraction, wave-0 co-scheduling, batched clean-up and
    // batched second chance while staying fast in unit tests.
    BoardSpec s;
    s.w = 28000;
    s.h = 28000;
    s.layers = 2;
    s.width = 200;
    s.clearance = 200;
    for (int i = 0; i < 20; ++i) {
        const double y = 2500 + i * 1200;
        const std::string lref = "L" + std::to_string(i);
        const std::string rref = "R" + std::to_string(i);
        s.comps.push_back({"SMD1", lref, 3000, y, "front", 0});
        s.comps.push_back({"SMD1", rref, 25000, y, (i % 2 == 0) ? "front" : "back", 0});
    }
    // Reversed pin pairings force dense crossing conflicts and vias during negotiation + cleanup.
    for (int i = 0; i < 20; ++i) {
        s.nets.push_back({"N" + std::to_string(i), {"L" + std::to_string(i) + "-1", "R" + std::to_string(19 - i) + "-1"}});
    }
    const Board b = read_dsn(make_dsn(s));

    RouterOptions o1 = opts();
    o1.wide_batch = true;
    o1.max_iterations = 14;
    o1.threads = 1;
    const RouteResult r1 = route_board(b, o1);

    RouterOptions o4 = o1;
    o4.threads = 4;
    const RouteResult r4 = route_board(b, o4);

    CHECK(r1.connections_routed >= 18);
    CHECK(r1.connections_routed == r4.connections_routed);
    CHECK(verify_routes(b, r1, o1).empty());
    CHECK(verify_routes(b, r4, o4).empty());
    for (std::size_t i = 0; i < b.nets.size(); ++i) {
        if (r1.nets[i].complete()) CHECK(copper_connected(b, r1, static_cast<int>(i)));
        REQUIRE(r1.nets[i].wires.size() == r4.nets[i].wires.size());
        REQUIRE(r1.nets[i].vias.size() == r4.nets[i].vias.size());
        for (std::size_t w = 0; w < r1.nets[i].wires.size(); ++w) {
            CHECK(r1.nets[i].wires[w].layer == r4.nets[i].wires[w].layer);
            CHECK(r1.nets[i].wires[w].pts.size() == r4.nets[i].wires[w].pts.size());
        }
    }
    std::ostringstream s1, s4;
    write_ses(s1, b, r1, "wb", "wb.dsn");
    write_ses(s4, b, r4, "wb", "wb.dsn");
    CHECK(s1.str() == s4.str());
}

TEST_CASE("wide_batch exercises second_chance, cleanup, and small-tail fallback cleanly", "[router][wide_batch]") {
    // Tight 2-layer board with wider power/signal classes + crossings to exercise wide_batch
    // negotiation, own_stamp via/margin checks, batched second_chance (including penalised pass),
    // and batched cleanup while staying deterministic across thread counts.
    BoardSpec s;
    s.w = 18000;
    s.h = 12000;
    s.layers = 2;
    s.width = 200;
    s.clearance = 200;
    for (int i = 0; i < 8; ++i) {
        const double y = 2000 + i * 1100;
        s.comps.push_back({"SMD1", "A" + std::to_string(i), 2500, y, "front", 0});
        s.comps.push_back({"SMD1", "B" + std::to_string(i), 15500, y, (i % 2 == 0) ? "back" : "front", 0});
    }
    for (int i = 0; i < 8; ++i) {
        s.nets.push_back({"W" + std::to_string(i), {"A" + std::to_string(i) + "-1", "B" + std::to_string(7 - i) + "-1"}});
    }
    const Board b = read_dsn(make_dsn(s));

    RouterOptions o = opts();
    o.wide_batch = true;
    o.max_iterations = 4;  // stop early to force endgame + batched second_chance + batched cleanup
    o.threads = 1;
    const RouteResult r1 = route_board(b, o);
    o.threads = 4;
    const RouteResult r4 = route_board(b, o);

    CHECK(r1.connections_routed >= 6);
    CHECK(r1.connections_routed == r4.connections_routed);
    CHECK(verify_routes(b, r1, o).empty());
    CHECK(verify_routes(b, r4, o).empty());
    for (std::size_t i = 0; i < b.nets.size(); ++i)
        if (r1.nets[i].complete()) CHECK(copper_connected(b, r1, static_cast<int>(i)));
    std::ostringstream s1, s4;
    write_ses(s1, b, r1, "wb2", "wb2.dsn");
    write_ses(s4, b, r4, "wb2", "wb2.dsn");
    CHECK(s1.str() == s4.str());
}

TEST_CASE("wide_batch with mixed classes agrees across thread counts and passes self_check", "[router][wide_batch][reverse][selfcheck]") {
    // Multi-wave Jacobi negotiation, batched second_chance (with penalised path_crosses) and
    // batched cleanup with wide/high-clearance nets beside default nets, stressing own-stamp
    // subtraction and concurrent read-only exact_items_ queries under item 40.
    BoardSpec s;
    s.w = 28000;
    s.h = 26000;
    s.layers = 2;
    s.width = 200;
    s.clearance = 150;
    std::string wide_nets;
    for (int i = 0; i < 18; ++i) {
        const double y = 2500 + i * 1200;
        const std::string lref = "L" + std::to_string(i);
        const std::string rref = "R" + std::to_string(i);
        s.comps.push_back({"SMD1", lref, 3000, y, "front", 0});
        s.comps.push_back({"SMD1", rref, 25000, y, (i % 2 == 0) ? "back" : "front", 0});
        const std::string name = "M" + std::to_string(i);
        s.nets.push_back({name, {lref + "-1", "R" + std::to_string(17 - i) + "-1"}});
        if (i % 3 == 0) wide_nets += " " + name;
    }
    s.classes = "    (class wide" + wide_nets + " (rule (width 400) (clearance 300)))\n";
    const Board b = read_dsn(make_dsn(s));

    RouterOptions o1 = opts();
    o1.wide_batch = true;
    o1.max_iterations = 4;
    o1.self_check = true;
    o1.threads = 1;
    const RouteResult r1 = route_board(b, o1);

    RouterOptions o4 = o1;
    o4.threads = 4;
    const RouteResult r4 = route_board(b, o4);

    CHECK(r1.connections_routed >= 14);
    CHECK(r1.connections_routed == r4.connections_routed);
    CHECK(r1.work.self_check.failures() == 0);
    CHECK(r4.work.self_check.failures() == 0);
    CHECK(verify_routes(b, r1, o1).empty());
    CHECK(verify_routes(b, r4, o4).empty());
    for (std::size_t i = 0; i < b.nets.size(); ++i)
        if (r1.nets[i].complete()) CHECK(copper_connected(b, r1, static_cast<int>(i)));
    std::ostringstream s1, s4;
    write_ses(s1, b, r1, "wbm", "wbm.dsn");
    write_ses(s4, b, r4, "wbm", "wbm.dsn");
    CHECK(s1.str() == s4.str());
}

TEST_CASE("exact copper spatial index spans 64-block bitmap word boundary and passes self_check",
          "[router][reverse][selfcheck][exact_index]") {
    // Grid width > 512 cells (> 64 8x8 blocks) so exact_bw_ >= 2 and queries cross the 64-bit
    // bitmap word boundary (w0 != w1) for both tracks and vias, with multi-pass rip-up/re-stamp.
    BoardSpec s;
    s.w = 30000;  // at g = 50 um -> ~600 cells -> 75 8x8 blocks (exact_bw_ = 2)
    s.h = 10000;
    s.layers = 2;
    s.width = 200;
    s.clearance = 150;
    const double mid = 512 * 50.0;  // x = 25600 um straddles block 63 -> 64
    std::string wide_nets;
    for (int i = 0; i < 8; ++i) {
        const double y = 1500 + i * 1000;
        const std::string lref = "A" + std::to_string(i);
        const std::string rref = "B" + std::to_string(i);
        s.comps.push_back({"SMD1", lref, mid - 2500, y, "front", 0});
        s.comps.push_back({"SMD1", rref, mid + 2500, 8500.0 - i * 1000.0, (i % 2 == 0) ? "back" : "front", 0});
        const std::string name = "X" + std::to_string(i);
        s.nets.push_back({name, {lref + "-1", rref + "-1"}});
        if (i % 3 == 0) wide_nets += " " + name;
    }
    s.classes = "    (class wide" + wide_nets + " (rule (width 400) (clearance 300)))\n";
    const Board b = read_dsn(make_dsn(s));

    RouterOptions o1 = opts();
    o1.grid_um = 50;
    o1.self_check = true;
    o1.explain_unrouted = true;
    o1.threads = 1;
    const RouteResult r1 = route_board(b, o1);

    RouterOptions o4 = o1;
    o4.threads = 4;
    const RouteResult r4 = route_board(b, o4);

    CHECK(r1.connections_routed >= 6);
    CHECK(r1.connections_routed == r4.connections_routed);
    CHECK(r1.expansions == r4.expansions);
    CHECK(r1.work.self_check.failures() == 0);
    CHECK(r4.work.self_check.failures() == 0);
    CHECK(verify_routes(b, r1, o1).empty());
    CHECK(verify_routes(b, r4, o4).empty());
    for (std::size_t i = 0; i < b.nets.size(); ++i)
        if (r1.nets[i].complete()) CHECK(copper_connected(b, r1, static_cast<int>(i)));
    std::ostringstream s1, s4;
    write_ses(s1, b, r1, "bw", "bw.dsn");
    write_ses(s4, b, r4, "bw", "bw.dsn");
    CHECK(s1.str() == s4.str());
}

TEST_CASE("exact copper index boundary band and hole clearance fallback stay exact",
          "[router][reverse][selfcheck][exact_index]") {
    // Exercise exact-threshold boundary fallbacks:
    // (1) track-vs-track at exact d == w + c (1e-9 band -> exact dist_point_segment / too_near),
    // (2) via-vs-via with hole_to_hole_um exceeding land+clearance,
    // (3) wide track (> via_dia) beside a via (point-track check at via vertex on it.l == l),
    // (4) zero-clearance kZeroGap guard.
    SECTION("exact boundary band on track-vs-track and via-vs-via with hole_to_hole_um") {
        BoardSpec s;
        s.w = 12000;
        s.h = 8000;
        s.layers = 2;
        s.width = 200;
        s.clearance = 149;  // +1 um routed margin => 150 um; w + c = 350 um = exact 7 * 50 um cells
        s.extra_library = "    (image PT (pin Tiny 1 0 0))\n"
                          "    (padstack Tiny (shape (circle F.Cu 60)) (attach off))\n";
        // Two vertical tracks forced to x = 5000 and x = 5350 (exact 350 um = 7.000 cells -> boundary band!).
        s.comps = {{"PT", "A1", 5000, 1500, "front"}, {"PT", "A2", 5000, 6500, "front"},
                   {"PT", "B1", 5350, 1500, "front"}, {"PT", "B2", 5350, 6500, "front"},
                   {"PT", "V1", 2000, 2000, "front"}, {"PT", "V2", 2000, 6000, "back"},
                   {"PT", "W1", 2800, 2000, "front"}, {"PT", "W2", 2800, 6000, "back"}};
        s.nets = {{"A", {"A1-1", "A2-1"}}, {"B", {"B1-1", "B2-1"}},
                  {"V", {"V1-1", "V2-1"}}, {"W", {"W1-1", "W2-1"}}};
        // Narrow vertical channel forcing A to x=5000 and B to x=5350 (exact boundary -> conflict!).
        s.extra_structure =
            "    (wire_keepout \"\" (rect F.Cu 4500 1000 4735 7000))\n"
            "    (wire_keepout \"\" (rect F.Cu 5615 1000 6500 7000))\n"
            "    (wire_keepout \"\" (rect B.Cu 4500 1000 6500 7000))\n";
        const Board b = read_dsn(make_dsn(s));
        RouterOptions o = opts();
        o.grid_um = 50;
        o.hole_clearance_um = 350;   // exceeds via land+clearance so hole_clearance branch is active
        o.hole_to_hole_um = 500;     // exceeds via land+clearance so hole_to_hole branch is active
        o.self_check = true;
        o.explain_unrouted = true;
        const RouteResult r = route_board(b, o);
        CHECK(r.work.self_check.failures() == 0);
        CHECK(verify_routes(b, r, o).empty());
        for (std::size_t i = 0; i < b.nets.size(); ++i)
            if (r.nets[i].complete()) CHECK(copper_connected(b, r, static_cast<int>(i)));
    }
    SECTION("diagonal step beside a via and post-pull-tight explain_unrouted") {
        BoardSpec s;
        s.w = 14000;
        s.h = 10000;
        s.layers = 2;
        s.width = 200;
        s.clearance = 150;
        s.extra_library = "    (image PT (pin Tiny 1 0 0))\n"
                          "    (padstack Tiny (shape (circle F.Cu 60)) (attach off))\n";
        // Diagonal tracks crossing through a narrow corridor beside through-vias and wide traces.
        s.comps = {{"PT", "V1", 4000, 3000, "front"}, {"PT", "V2", 4000, 7000, "back"},
                   {"PT", "D1", 2000, 2000, "front"}, {"PT", "D2", 9000, 8000, "front"},
                   {"PT", "E1", 2000, 8000, "front"}, {"PT", "E2", 9000, 2000, "front"},
                   {"PT", "W1", 7000, 1500, "front"}, {"PT", "W2", 7000, 8500, "back"}};
        s.nets = {{"V", {"V1-1", "V2-1"}}, {"D", {"D1-1", "D2-1"}},
                  {"E", {"E1-1", "E2-1"}}, {"W", {"W1-1", "W2-1"}}};
        // Wide track (700 um > 600 um via_dia) exercises it.l == l point-track check on via vertices.
        s.classes = "    (class thick W (rule (width 700) (clearance 200)))\n";
        const Board b = read_dsn(make_dsn(s));
        RouterOptions o = opts();
        o.grid_um = 50;
        o.cleanup = true;
        o.self_check = true;
        o.explain_unrouted = true;
        const RouteResult r = route_board(b, o);
        CHECK(r.connections_routed >= 3);
        CHECK(r.work.self_check.failures() == 0);
        CHECK(verify_routes(b, r, o).empty());
        for (std::size_t i = 0; i < b.nets.size(); ++i)
            if (r.nets[i].complete()) CHECK(copper_connected(b, r, static_cast<int>(i)));
    }
    SECTION("zero-clearance kZeroGap guard") {
        BoardSpec s;
        s.w = 8000;
        s.h = 6000;
        s.layers = 2;
        s.width = 200;
        s.clearance = 0;
        s.comps = {{"SMD1", "P1", 1500, 2000, "front"}, {"SMD1", "P2", 6500, 4000, "back"},
                   {"SMD1", "Q1", 1500, 4000, "front"}, {"SMD1", "Q2", 6500, 2000, "front"}};
        s.nets = {{"P", {"P1-1", "P2-1"}}, {"Q", {"Q1-1", "Q2-1"}}};
        const Board b = read_dsn(make_dsn(s));
        RouterOptions o = opts();
        o.clearance_margin_um = 0;
        o.grid_um = 50;
        o.self_check = true;
        const RouteResult r = route_board(b, o);
        CHECK(r.connections_routed == 2);
        CHECK(r.work.self_check.failures() == 0);
        CHECK(verify_routes(b, r, o).empty());
        for (std::size_t i = 0; i < b.nets.size(); ++i) CHECK(copper_connected(b, r, static_cast<int>(i)));
    }
}

TEST_CASE("router: sequential negotiation marginal-yield stop rule (Step S12)", "[router][yield_stop]") {
    SECTION("exact integer predicate boundary and overflow safety") {
        // Disabled / below threshold.
        CHECK_FALSE(detail::marginal_yield_exceeded(1000, 10, 10, 0));
        CHECK_FALSE(detail::marginal_yield_exceeded(1000, 10, 10, -5));
        CHECK_FALSE(detail::marginal_yield_exceeded(99, 10, 10, 100));

        // Zero cleared (denom = 1): exact boundary window_exp == M vs M + 1.
        CHECK_FALSE(detail::marginal_yield_exceeded(100, 10, 10, 100));
        CHECK(detail::marginal_yield_exceeded(101, 10, 10, 100));
        // Non-decreasing best (prev_best < cur_best) clamps cleared to 0 (denom = 1).
        CHECK_FALSE(detail::marginal_yield_exceeded(100, 5, 8, 100));
        CHECK(detail::marginal_yield_exceeded(101, 5, 8, 100));

        // Positive cleared (denom = 3): exact boundary window_exp == 3 * M vs 3 * M + 1.
        CHECK_FALSE(detail::marginal_yield_exceeded(300, 10, 7, 100));
        CHECK(detail::marginal_yield_exceeded(301, 10, 7, 100));

        // Overflow safety: M * denom exceeds LLONG_MAX and denom_u exceeds LLONG_MAX.
        constexpr long long kMaxLL = std::numeric_limits<long long>::max();
        CHECK_FALSE(detail::marginal_yield_exceeded(kMaxLL, 10, 8, (kMaxLL / 2) + 1));
        CHECK_FALSE(detail::marginal_yield_exceeded(kMaxLL, std::numeric_limits<std::size_t>::max(), 0, 10));
    }

    // Congested 1-layer board with an impossible crossing (A vs B) plus independent nets so
    // negotiation remains in conflict every pass and multi-thread batches exercise parallel workers.
    BoardSpec s;
    s.layers = 1;
    s.with_via = false;
    s.comps = {{"TP1", "A1", 3000, 3000}, {"TP1", "A2", 17000, 7000}, {"TP1", "B1", 3000, 7000},
               {"TP1", "B2", 17000, 3000}, {"TP1", "C1", 2500, 1200}, {"TP1", "C2", 7500, 1200},
               {"TP1", "D1", 12500, 1200}, {"TP1", "D2", 17500, 1200}};
    s.nets = {{"A", {"A1-1", "A2-1"}}, {"B", {"B1-1", "B2-1"}}, {"C", {"C1-1", "C2-1"}}, {"D", {"D1-1", "D2-1"}}};
    s.extra_structure =
        "    (keepout \"\" (polygon F.Cu 0  -10 2000 20010 2000 20010 2300 -10 2300))\n"
        "    (keepout \"\" (polygon F.Cu 0  -10 8000 20010 8000 20010 10010 -10 10010))\n";
    const Board b = read_dsn(make_dsn(s));

    auto make_opt = []() {
        RouterOptions o = opts();
        o.wide_batch = false;
        o.stall_iterations = 0;  // isolate the marginal-yield rule from stall_iterations
        o.max_iterations = 8;
        o.yield_stop_window = 2;
        o.yield_stop_min_pass = 4;
        return o;
    };

    SECTION("disabled when yield_stop_exp_per_cleared == 0 and triggers at P_min when exceeded") {
        RouterOptions off = make_opt();
        off.yield_stop_exp_per_cleared = 0;
        const RouteResult r_off = route_board(b, off);
        CHECK(r_off.iterations == 8);
        CHECK_FALSE(has_note(r_off, "on marginal yield"));
        CHECK(verify_routes(b, r_off, off).empty());
        for (std::size_t i = 0; i < b.nets.size(); ++i)
            if (r_off.nets[i].complete()) CHECK(copper_connected(b, r_off, static_cast<int>(i)));

        // Sum passes 3 and 4 (W = 2 window ending at pass P_min = 4).
        long long w_exp_p4 = 0;
        for (const auto& p : r_off.phases)
            if (p.name == "negotiate 3" || p.name == "negotiate 4") w_exp_p4 += p.expansions;
        REQUIRE(w_exp_p4 > 1);

        // Exact boundary inside GridRouter::negotiate: M == window_exp does NOT fire at pass 4,
        // while M == window_exp - 1 DOES fire at pass 4.
        RouterOptions eq_opt = make_opt();
        eq_opt.max_iterations = 4;
        eq_opt.yield_stop_exp_per_cleared = w_exp_p4;
        const RouteResult r_eq = route_board(b, eq_opt);
        CHECK(r_eq.iterations == 4);
        CHECK_FALSE(has_note(r_eq, "on marginal yield"));
        CHECK(verify_routes(b, r_eq, eq_opt).empty());

        RouterOptions trig_opt = make_opt();
        trig_opt.yield_stop_exp_per_cleared = w_exp_p4 - 1;
        const RouteResult r_trig = route_board(b, trig_opt);
        CHECK(r_trig.iterations == 4);
        CHECK_FALSE(r_trig.stopped_early);
        CHECK(has_note(r_trig, "negotiation stopped after 4 passes on marginal yield"));
        CHECK(verify_routes(b, r_trig, trig_opt).empty());
        for (std::size_t i = 0; i < b.nets.size(); ++i)
            if (r_trig.nets[i].complete()) CHECK(copper_connected(b, r_trig, static_cast<int>(i)));
    }

    SECTION("wide_batch never triggers the sequential marginal-yield stop rule") {
        RouterOptions wb = make_opt();
        wb.wide_batch = true;
        wb.max_iterations = 6;
        wb.yield_stop_exp_per_cleared = 1;
        const RouteResult r_wb = route_board(b, wb);
        CHECK(r_wb.iterations == 6);
        CHECK_FALSE(has_note(r_wb, "on marginal yield"));
        CHECK(verify_routes(b, r_wb, wb).empty());
        for (std::size_t i = 0; i < b.nets.size(); ++i)
            if (r_wb.nets[i].complete()) CHECK(copper_connected(b, r_wb, static_cast<int>(i)));
    }

    SECTION("deterministic 1t == 4t output when marginal-yield stop triggers") {
        RouterOptions o1 = make_opt();
        o1.yield_stop_exp_per_cleared = 1;
        o1.threads = 1;
        RouterOptions o4 = o1;
        o4.threads = 4;
        const RouteResult r1 = route_board(b, o1);
        const RouteResult r4 = route_board(b, o4);
        CHECK(r1.iterations == 4);
        CHECK(r4.iterations == 4);
        CHECK(has_note(r1, "negotiation stopped after 4 passes on marginal yield"));
        CHECK(r1.notes == r4.notes);
        CHECK(r1.expansions == r4.expansions);
        CHECK(r1.searches == r4.searches);
        CHECK(r1.connections_routed == r4.connections_routed);
        std::ostringstream ses1, ses4;
        write_ses(ses1, b, r1, "yield.ses", "yield.dsn");
        write_ses(ses4, b, r4, "yield.ses", "yield.dsn");
        CHECK(ses1.str() == ses4.str());
        CHECK(verify_routes(b, r4, o4).empty());
        for (std::size_t i = 0; i < b.nets.size(); ++i)
            if (r4.nets[i].complete()) CHECK(copper_connected(b, r4, static_cast<int>(i)));
    }
}

TEST_CASE("router: repeated DSN pad tokens keep settlement order and session bytes identical while distinct shared-number pads stay separate",
          "[router][endgame][item183]") {
    SECTION("repeated pad token in a conflicting net preserves endgame settlement order, connectivity, and 1t == 4t session bytes") {
        // Single-layer channel forcing nets A (2 pads, 1 connection) and B (3 pads, 2 connections)
        // to conflict in negotiation and enter settle_conflicts(). Before per-net pad deduplication,
        // repeating A's pad token inflated A's connection count past B and inverted victim order.
        auto make_conflict_spec = [](bool repeat_token) {
            krtest::BoardSpec s;
            s.layers = 1;
            s.w = 20000;
            s.h = 16000;
            s.width = 250;
            s.clearance = 200;
            s.with_via = false;
            s.comps = {
                {"SMD1", "A1", 2000, 8000},
                {"SMD1", "A2", 18000, 8000},
                {"SMD1", "B1", 10000, 2000},
                {"SMD1", "B2", 10000, 14000},
                {"SMD1", "B3", 14000, 14000},
            };
            // Narrow central aperture so A and B must cross on F.Cu.
            s.extra_structure =
                "    (keepout \"\" (rect F.Cu 0 0 8500 6500))\n"
                "    (keepout \"\" (rect F.Cu 11500 0 20000 6500))\n"
                "    (keepout \"\" (rect F.Cu 0 9500 8500 16000))\n"
                "    (keepout \"\" (rect F.Cu 11500 9500 20000 16000))\n";
            if (repeat_token) {
                s.nets = {
                    {"A", {"A1-1", "A1-1", "A1-1", "A2-1"}},
                    {"B", {"B1-1", "B2-1", "B3-1"}},
                };
            } else {
                s.nets = {
                    {"A", {"A1-1", "A2-1"}},
                    {"B", {"B1-1", "B2-1", "B3-1"}},
                };
            }
            return s;
        };

        const Board b_base = read_dsn(krtest::make_dsn(make_conflict_spec(false)));
        const Board b_rep = read_dsn(krtest::make_dsn(make_conflict_spec(true)));
        REQUIRE(b_base.nets.size() == 2);
        REQUIRE(b_rep.nets.size() == 2);
        CHECK(b_rep.nets[0].pads == b_base.nets[0].pads);
        CHECK(b_rep.nets[1].pads == b_base.nets[1].pads);

        auto run_opts = [](int threads) {
            RouterOptions o;
            o.grid_um = 200;
            o.max_iterations = 2;
            o.wide_batch = false;
            o.profile_endgame = true;
            o.threads = threads;
            return o;
        };
        auto endgame_order = [](const RouteResult& r) {
            std::vector<int> nets;
            for (const auto& p : r.phases) {
                if (p.endgame_attempts) {
                    for (const auto& a : *p.endgame_attempts) nets.push_back(a.net);
                }
            }
            return nets;
        };

        const RouterOptions o1 = run_opts(1);
        const RouterOptions o4 = run_opts(4);
        const RouteResult r_base_1 = route_board(b_base, o1);
        const RouteResult r_rep_1 = route_board(b_rep, o1);
        const RouteResult r_rep_4 = route_board(b_rep, o4);

        const auto ord_base = endgame_order(r_base_1);
        const auto ord_rep = endgame_order(r_rep_1);
        REQUIRE_FALSE(ord_base.empty());
        CHECK(ord_rep == ord_base);
        CHECK(ord_base.front() == b_base.net_index("A"));  // fewer physical connections settled first

        CHECK(r_rep_1.connections == r_base_1.connections);
        CHECK(r_rep_1.connections_routed == r_base_1.connections_routed);
        CHECK(r_rep_1.expansions == r_base_1.expansions);
        CHECK(r_rep_4.connections == r_rep_1.connections);
        CHECK(r_rep_4.connections_routed == r_rep_1.connections_routed);
        CHECK(r_rep_4.expansions == r_rep_1.expansions);

        std::ostringstream s_base, s_rep_1, s_rep_4;
        write_ses(s_base, b_base, r_base_1, "item183.ses", "item183.dsn");
        write_ses(s_rep_1, b_rep, r_rep_1, "item183.ses", "item183.dsn");
        write_ses(s_rep_4, b_rep, r_rep_4, "item183.ses", "item183.dsn");
        CHECK(s_rep_1.str() == s_base.str());
        CHECK(s_rep_4.str() == s_rep_1.str());

        CHECK(verify_routes(b_rep, r_rep_1, o1).empty());
        for (std::size_t i = 0; i < b_rep.nets.size(); ++i)
            if (r_rep_1.nets[i].complete()) CHECK(copper_connected(b_rep, r_rep_1, static_cast<int>(i)));
    }

    SECTION("distinct physical pads sharing a printed pin number remain separate and all connect in copper") {
        auto make_shared_spec = [](bool repeat_token) {
            krtest::BoardSpec s;
            s.layers = 2;
            s.w = 20000;
            s.h = 12000;
            s.extra_library =
                "    (image DUALSH (pin Rect[T]Pad_800x1000_um 1 0 0)"
                " (pin Rect[T]Pad_800x1000_um 1 4000 0))\n";
            s.comps = {{"DUALSH", "J1", 4000, 6000}, {"SMD1", "R1", 15000, 6000}};
            if (repeat_token) s.nets = {{"GND", {"J1-1", "J1-1", "R1-1"}}};
            else s.nets = {{"GND", {"J1-1", "R1-1"}}};
            return s;
        };

        const Board b_single = read_dsn(krtest::make_dsn(make_shared_spec(false)));
        const Board b_repeat = read_dsn(krtest::make_dsn(make_shared_spec(true)));
        REQUIRE(b_single.nets.size() == 1);
        REQUIRE(b_single.nets[0].pads.size() == 3);
        CHECK(b_repeat.nets[0].pads == b_single.nets[0].pads);

        RouterOptions o1;
        o1.grid_um = 200;
        o1.threads = 1;
        RouterOptions o4 = o1;
        o4.threads = 4;

        const RouteResult r_single = route_board(b_single, o1);
        const RouteResult r_repeat_1 = route_board(b_repeat, o1);
        const RouteResult r_repeat_4 = route_board(b_repeat, o4);

        CHECK(r_single.connections == 2);
        CHECK(r_single.connections_routed == 2);
        CHECK(r_repeat_1.connections == 2);
        CHECK(r_repeat_1.connections_routed == 2);
        CHECK(r_repeat_4.connections_routed == 2);
        CHECK(verify_routes(b_single, r_single, o1).empty());
        CHECK(verify_routes(b_repeat, r_repeat_1, o1).empty());
        CHECK(copper_connected(b_single, r_single, 0));
        CHECK(copper_connected(b_repeat, r_repeat_1, 0));

        std::ostringstream s1, s2, s4;
        write_ses(s1, b_single, r_single, "shared.ses", "shared.dsn");
        write_ses(s2, b_repeat, r_repeat_1, "shared.ses", "shared.dsn");
        write_ses(s4, b_repeat, r_repeat_4, "shared.ses", "shared.dsn");
        CHECK(s2.str() == s1.str());
        CHECK(s4.str() == s1.str());
    }
}

namespace kr::grid_router {

struct LocalBlockerRepairTest {
    enum class Mode { DetourAvailable, NoAlternatePath, LockedBlocker, StaticWall, TwoBlockers, OpenBranch };

    static std::string ses_text(const Board& b, const RouteResult& r) {
        std::ostringstream os;
        write_ses(os, b, r, "item236.ses", "item236.dsn");
        return os.str();
    }

    static bool equal_routes(const NetRoute& a, const NetRoute& b) {
        if (a.connections != b.connections || a.connections_routed != b.connections_routed ||
            a.wires.size() != b.wires.size() || a.vias.size() != b.vias.size())
            return false;
        for (std::size_t i = 0; i < a.wires.size(); ++i) {
            if (a.wires[i].layer != b.wires[i].layer || a.wires[i].width != b.wires[i].width ||
                a.wires[i].pts.size() != b.wires[i].pts.size())
                return false;
            for (std::size_t k = 0; k < a.wires[i].pts.size(); ++k) {
                if (a.wires[i].pts[k].x != b.wires[i].pts[k].x || a.wires[i].pts[k].y != b.wires[i].pts[k].y)
                    return false;
            }
        }
        for (std::size_t i = 0; i < a.vias.size(); ++i) {
            if (a.vias[i].padstack != b.vias[i].padstack || a.vias[i].pos.x != b.vias[i].pos.x ||
                a.vias[i].pos.y != b.vias[i].pos.y)
                return false;
        }
        return true;
    }

    static std::string run_seeded(Mode mode, int threads = 1) {
        // A track at y = 3600 blocks the only exit from pad A-1.
        krtest::BoardSpec s;
        s.w = 12000;
        s.h = 10000;
        s.with_via = mode == Mode::DetourAvailable || mode == Mode::TwoBlockers || mode == Mode::OpenBranch;
        s.layers = s.with_via ? 2 : 1;
        s.width = 100;
        s.clearance = 110;
        s.extra_library = "    (image P100 (pin Tiny 1 0 0)) (padstack Tiny (shape (circle F.Cu 160)))\n";
        s.comps = {
            {"P100", "A", 5000, 3200},
            {"P100", "B", 5000, 8200},
            {"P100", "C", 2000, 3600},
            {"P100", "D", 8000, 3600},
        };
        s.nets = {
            // A has index 1. B is outside both repair boxes.
            {"open", {"B-1", "A-1"}},
            {"blocker", {"C-1", "D-1"}},
        };
        if (mode == Mode::TwoBlockers) {
            s.comps.push_back({"P100", "E", 2000, 3900});
            s.comps.push_back({"P100", "F", 8000, 3900});
            s.nets.push_back({"blocker2", {"E-1", "F-1"}});
        }

        // Three keepouts restrict the exit to the area between x = 4700 and x = 5300.
        s.extra_structure =
            "    (keepout \"\" (polygon F.Cu 0  4000 2000 4650 2000 4650 3350 4000 3350))\n"
            "    (keepout \"\" (polygon F.Cu 0  5350 2000 6000 2000 6000 3350 5350 3350))\n"
            "    (keepout \"\" (polygon F.Cu 0  4000 2000 6000 2000 6000 2850 4000 2850))\n";
        if (mode == Mode::OpenBranch) {
            // C and D can connect again. Pad E cannot connect to either pad.
            s.comps.push_back({"P100", "E", 10000, 7000});
            s.nets[1].pins.push_back("E-1");
            s.extra_structure +=
                "    (keepout \"\" (polygon F.Cu 0  9600 6600 10400 6600 10400 7400 9600 7400))\n";
        } else if (mode == Mode::StaticWall) {
            // Close the exit from pad A-1.
            s.extra_structure +=
                "    (keepout \"\" (polygon F.Cu 0  4000 3350 6000 3350 6000 3550 4000 3550))\n";
        } else if (mode == Mode::NoAlternatePath) {
            // The two nets must cross on the same layer.
            s.extra_structure +=
                "    (keepout \"\" (polygon F.Cu 0  4000 3950 4650 3950 4650 9900 4000 9900))\n"
                "    (keepout \"\" (polygon F.Cu 0  5350 3950 6000 3950 6000 9900 5350 9900))\n"
                "    (keepout \"\" (polygon F.Cu 0  4000 100 6000 100 6000 2000 4000 2000))\n";
        }

        Board board = read_dsn(krtest::make_dsn(s));
        const int open_n = board.net_index("open");
        const int blk_n = board.net_index("blocker");
        REQUIRE(open_n >= 0);
        REQUIRE(board.pads.at(board.nets[open_n].pads.at(1)).ref == "A");
        const int blk2_n = mode == Mode::TwoBlockers ? board.net_index("blocker2") : -1;
        REQUIRE(blk_n >= 0);
        if (mode == Mode::TwoBlockers) REQUIRE(blk2_n >= 0);

        RouterOptions raw;
        CHECK(raw.local_blockers.empty());
        raw.local_blockers.emplace_back("A-1", "blocker");
        if (mode == Mode::TwoBlockers) raw.local_blockers.emplace_back("A-1", "blocker2");
        raw.grid_um = 100;
        raw.edge_clearance_um = 200;
        raw.threads = threads;
        raw.escape_planner = false;
        raw.self_check = true;
        if (mode == Mode::LockedBlocker) {
            raw.protected_nets = {"blocker"};
            board.fixed_wires.push_back({blk_n, 0, 100.0, {{2000.0, 3600.0}, {8000.0, 3600.0}}});
        }

        const auto opt = detail::with_margin(raw);
        GridRouter r(board, opt, raw);
        RouteResult result;
        REQUIRE(r.prepare(result));
        REQUIRE(result.grid_um == 100);

        auto seed_line = [&](int n, int y) {
            NetState& st = r.states_[static_cast<std::size_t>(n)];
            st.conns.emplace_back();
            for (int x = 2000; x <= 8000; x += 100) {
                st.conns.back().nodes.push_back(static_cast<int>(r.idx(0, r.to_cx(x), r.to_cy(y))));
                st.conns.back().narrow.push_back(0);
            }
            st.junctions = {st.conns.back().nodes.front(), st.conns.back().nodes.back()};
            st.routed = 1;
            r.stamp_net(n, +1);
        };
        if (mode != Mode::StaticWall && mode != Mode::LockedBlocker) seed_line(blk_n, 3600);
        if (mode == Mode::TwoBlockers) seed_line(blk2_n, 3900);
        r.export_result(result);

        REQUIRE(verify_routes(board, result, raw).empty());
        REQUIRE_FALSE(krtest::copper_connected(board, result, open_n, true));
        if (mode != Mode::StaticWall)
            REQUIRE(krtest::copper_connected(board, result, blk_n, true) == (mode != Mode::OpenBranch));
        if (mode == Mode::TwoBlockers) REQUIRE(krtest::copper_connected(board, result, blk2_n, true));

        const auto before_states = r.states_;
        const auto before_nets = result.nets;
        const std::string before_ses = ses_text(board, result);

        r.local_blocker_repair_pass(result);
        r.check_maps();
        CHECK(r.self_.runs > 0);
        CHECK(r.self_.failures() == 0);
        CHECK(verify_routes(board, result, raw).empty());
        const auto& stats = result.local_blocker_repair;
        REQUIRE(stats.pads.size() == 1);
        CHECK(stats.attempts == stats.rollbacks + stats.verified_recoveries);
        CHECK(stats.pads.front().expansions == stats.expansions);
        CHECK(stats.expansions <= 240'000);

        const bool expect_success = (mode == Mode::DetourAvailable || mode == Mode::TwoBlockers);
        if (expect_success) {
            REQUIRE(result.local_blocker_repair.pads.size() == 1);
            CHECK(result.local_blocker_repair.verified_recoveries == 1);
            CHECK(krtest::copper_connected(board, result, open_n));
            CHECK(krtest::copper_connected(board, result, blk_n));
            if (mode == Mode::TwoBlockers) CHECK(krtest::copper_connected(board, result, blk2_n));
            CHECK(result.nets[static_cast<std::size_t>(open_n)].complete());
            CHECK(result.nets[static_cast<std::size_t>(blk_n)].complete());
            if (mode == Mode::TwoBlockers) CHECK(result.nets[static_cast<std::size_t>(blk2_n)].complete());
            REQUIRE_FALSE(result.local_blocker_repair.pads.empty());
            CHECK(std::any_of(result.local_blocker_repair.pads.begin(), result.local_blocker_repair.pads.end(),
                              [](const LocalBlockerPadRecord& rec) { return rec.status == "connected"; }));
        } else {
            CHECK(result.local_blocker_repair.verified_recoveries == 0);
            // A failed trial must restore the copper and the grid state.
            CHECK(r.states_ == before_states);
            REQUIRE(result.nets.size() == before_nets.size());
            for (std::size_t i = 0; i < result.nets.size(); ++i) {
                CHECK(equal_routes(result.nets[i], before_nets[i]));
            }
            CHECK(ses_text(board, result) == before_ses);
            CHECK_FALSE(krtest::copper_connected(board, result, open_n, true));
            if (mode != Mode::StaticWall)
                CHECK(krtest::copper_connected(board, result, blk_n, true) == (mode != Mode::OpenBranch));
            if (mode == Mode::OpenBranch) {
                REQUIRE(result.local_blocker_repair.pads.size() == 1);
                CHECK(result.local_blocker_repair.pads[0].status == "blocker_reroute_failed");
                CHECK(result.local_blocker_repair.rollbacks >= 1);
            } else if (mode == Mode::NoAlternatePath) {
                REQUIRE(result.local_blocker_repair.pads.size() == 1);
                CHECK(result.local_blocker_repair.rollbacks >= 1);
            } else if (mode == Mode::StaticWall) {
                // Pocket pad A-1 has zero bare-board exits; B-1 has no local blocker.
                CHECK(std::any_of(result.local_blocker_repair.pads.begin(), result.local_blocker_repair.pads.end(),
                                  [](const LocalBlockerPadRecord& rec) {
                                      return rec.pad == "A-1" && rec.status == "no_movable_blocker";
                                  }));
            } else if (mode == Mode::LockedBlocker) {
                CHECK(result.local_blocker_repair.attempts == 0);
            }
        }
        return ses_text(board, result);
    }

    static void check_pad_order(bool clip, int first_pad) {
        // A is the base. B is nearer to A. Only C is outside the box.
        krtest::BoardSpec s;
        s.comps = {{"SMD1", "A", 2000, 2000}, {"SMD1", "B", 4000, 2000}, {"SMD1", "C", 2000, 8000}};
        s.nets = {{"target", {"A-1", "B-1", "C-1"}}};
        const Board board = read_dsn(krtest::make_dsn(s));
        const int net = board.net_index("target");
        REQUIRE(net >= 0);
        REQUIRE(board.pads.at(board.nets[net].pads.at(2)).ref == "C");
        RouterOptions raw;
        raw.grid_um = 100;
        raw.escape_planner = false;
        const auto opt = detail::with_margin(raw);
        GridRouter r(board, opt, raw);
        RouteResult result;
        REQUIRE(r.prepare(result));
        const int box[4] = {r.to_cx(1000), r.to_cy(1000), r.to_cx(5000), r.to_cy(3000)};
        const auto& state = r.states_[net];
        const auto before = r.pad_components(net, state);
        int merges = 0;
        const bool ok = r.reconnect_multi_tree(r.ctx_[0], net, {}, before, 0, true, 80000, false, true,
                                               box, merges, clip, first_pad);
        CHECK(ok == !clip);
        CHECK(merges == (clip ? (first_pad == 2 ? 0 : 1) : 2));
        REQUIRE(state.conns.size() == static_cast<std::size_t>(merges));
        if (merges > 0) {
            const auto& path = state.conns.front().nodes;
            const auto& terms = r.plans_[net].terms[2];
            const bool touches_c = std::any_of(path.begin(), path.end(), [&](int node) {
                return std::find(terms.begin(), terms.end(), node) != terms.end();
            });
            CHECK(touches_c == (first_pad == 2));
        }
        r.export_result(result);
        CHECK(verify_routes(board, result, raw).empty());
        CHECK(krtest::copper_connected(board, result, net) == !clip);
    }

    static void run_multipad_and_incremental() {
        // The target has four pads. One branch includes fixed copper.
        // The second target cannot reach its destination.
        krtest::BoardSpec s;
        s.w = 14000;
        s.h = 12000;
        s.layers = 2;
        s.with_via = true;
        s.width = 100;
        s.clearance = 110;
        s.extra_library =
            "    (image P100 (pin Tiny 1 0 0)) (padstack Tiny (shape (circle F.Cu 160)))\n"
            "    (image P360 (pin Big 1 0 0)) (padstack Big (shape (circle F.Cu 360)))\n";
        s.comps = {
            {"P360", "A", 5000, 3200},
            {"P100", "B", 5000, 8200},
            {"P100", "G", 7500, 8200},
            {"P100", "K", 9500, 8200},
            {"P100", "C", 2000, 3800},
            {"P100", "D", 8000, 3800},
            {"P100", "H", 11000, 3800},
            // Second sealed net `isolated`: I-1 in a pocket inside a sealed room (x=500..2500,
            // y=7500..10500) blocked by `iso_blk`, with J-1 outside the room.
            {"P100", "I", 1500, 8600},
            {"P100", "J", 12000, 9500},
            {"P100", "L", 900, 9200},
            {"P100", "M", 2100, 9200},
        };
        s.nets = {
            {"open", {"A-1", "B-1", "G-1", "K-1"}},
            {"blocker", {"C-1", "D-1", "H-1"}},
            {"isolated", {"I-1", "J-1"}},
            {"iso_blk", {"L-1", "M-1"}},
        };
        // Pocket around A-1 (F.Cu and B.Cu so A-1 must exit through the mouth on F.Cu),
        // and sealed outer room around I-1 + iso_blk on both layers so Step 2 terminates fast.
        s.extra_structure =
            "    (keepout \"\" (polygon F.Cu 0  4000 2000 4550 2000 4550 3550 4000 3550))\n"
            "    (keepout \"\" (polygon F.Cu 0  5450 2000 6000 2000 6000 3550 5450 3550))\n"
            "    (keepout \"\" (polygon F.Cu 0  4000 2000 6000 2000 6000 2750 4000 2750))\n"
            "    (keepout \"\" (polygon B.Cu 0  4000 2000 6000 2000 6000 3550 4000 3550))\n"
            "    (keepout \"\" (polygon F.Cu 0   900 7800 1250 7800 1250 8950  900 8950))\n"
            "    (keepout \"\" (polygon F.Cu 0  1750 7800 2100 7800 2100 8950 1750 8950))\n"
            "    (keepout \"\" (polygon F.Cu 0   900 7800 2100 7800 2100 8150  900 8150))\n"
            "    (keepout \"\" (polygon F.Cu 0   400 7400  650 7400  650 10500  400 10500))\n"
            "    (keepout \"\" (polygon F.Cu 0  2350 7400 2600 7400 2600 10500 2350 10500))\n"
            "    (keepout \"\" (polygon F.Cu 0   400 7400 2600 7400 2600  7650  400  7650))\n"
            "    (keepout \"\" (polygon F.Cu 0   400 10200 2600 10200 2600 10500  400 10500))\n"
            "    (keepout \"\" (polygon B.Cu 0   400 7400 2600 7400 2600 10500  400 10500))\n";

        Board board = read_dsn(krtest::make_dsn(s));
        const int open_n = board.net_index("open");
        const int blk_n = board.net_index("blocker");
        const int iso_n = board.net_index("isolated");
        const int iso_blk_n = board.net_index("iso_blk");
        REQUIRE(open_n >= 0);
        REQUIRE(blk_n >= 0);
        REQUIRE(iso_n >= 0);
        REQUIRE(iso_blk_n >= 0);

        // Pre-existing fixed wire + fixed via joining G-1 to K-1 on `open` (incremental mode).
        board.fixed_wires.push_back({open_n, 0, 100.0, {{7500.0, 8200.0}, {8500.0, 8200.0}}});
        board.fixed_vias.push_back({open_n, 0, {8500.0, 8200.0}});
        board.fixed_wires.push_back({open_n, 1, 100.0, {{8500.0, 8200.0}, {9500.0, 8200.0}}});
        board.fixed_vias.push_back({open_n, 0, {9500.0, 8200.0}});

        RouterOptions raw;
        raw.local_blockers = {{"A-1", "blocker"}, {"I-1", "iso_blk"}};
        raw.incremental = 1;
        raw.grid_um = 100;
        raw.edge_clearance_um = 200;
        raw.threads = 1;
        raw.escape_planner = false;
        raw.self_check = true;

        const auto opt = detail::with_margin(raw);
        GridRouter r(board, opt, raw);
        RouteResult result;
        REQUIRE(r.prepare(result));

        auto seed_seg = [&](int n, int layer, int x0, int x1, int y) {
            NetState& st = r.states_[static_cast<std::size_t>(n)];
            st.conns.emplace_back();
            for (int x = x0; x <= x1; x += 100) {
                st.conns.back().nodes.push_back(static_cast<int>(r.idx(layer, r.to_cx(x), r.to_cy(y))));
                st.conns.back().narrow.push_back(0);
            }
            st.junctions.push_back(st.conns.back().nodes.front());
            st.junctions.push_back(st.conns.back().nodes.back());
        };
        // Connect B-1 to G-1 on `open` (leaving A-1 open).
        seed_seg(open_n, 0, 5000, 7500, 8200);
        r.states_[static_cast<std::size_t>(open_n)].routed = 2;
        r.stamp_net(open_n, +1);

        // Connect C-1 -> D-1 (crossing A-1 pocket) AND untouched D-1 -> H-1 on `blocker`.
        seed_seg(blk_n, 0, 2000, 8000, 3800);
        seed_seg(blk_n, 0, 8000, 11000, 3800);
        r.states_[static_cast<std::size_t>(blk_n)].routed = 2;
        r.stamp_net(blk_n, +1);

        // Connect L-1 -> M-1 across I-1's pocket inside the sealed room.
        seed_seg(iso_blk_n, 0, 900, 2100, 9200);
        r.states_[static_cast<std::size_t>(iso_blk_n)].routed = 1;
        r.stamp_net(iso_blk_n, +1);

        r.export_result(result);
        REQUIRE(verify_routes(board, result, raw).empty());
        REQUIRE(krtest::copper_connected(board, result, blk_n, true));
        REQUIRE_FALSE(krtest::copper_connected(board, result, open_n, true));

        r.local_blocker_repair_pass(result);
        r.check_maps();
        CHECK(r.self_.failures() == 0);
        CHECK(verify_routes(board, result, raw).empty());
        CHECK(result.local_blocker_repair.verified_recoveries == 1);
        CHECK(krtest::copper_connected(board, result, open_n, true));
        CHECK(krtest::copper_connected(board, result, blk_n, true));
        CHECK_FALSE(krtest::copper_connected(board, result, iso_n, true));
        CHECK(std::any_of(result.local_blocker_repair.pads.begin(), result.local_blocker_repair.pads.end(),
                          [](const LocalBlockerPadRecord& rec) {
                              return rec.pad == "I-1" && rec.status == "open_pad_no_path";
                          }));
    }
};

}  // namespace kr::grid_router

TEST_CASE("item236: local-blocker removal connects blocked pad when blocker has another path and is 1t==4t deterministic",
          "[router][repair][item236]") {
    using Test = kr::grid_router::LocalBlockerRepairTest;
    const std::string ses_1t = Test::run_seeded(Test::Mode::DetourAvailable, 1);
    const std::string ses_4t = Test::run_seeded(Test::Mode::DetourAvailable, 4);
    CHECK(ses_1t == ses_4t);

    const std::string two_1t = Test::run_seeded(Test::Mode::TwoBlockers, 1);
    const std::string two_4t = Test::run_seeded(Test::Mode::TwoBlockers, 4);
    CHECK(two_1t == two_4t);
}

TEST_CASE("item236: failed local-blocker removal restores earlier copper exactly (segments, vias, session)",
          "[router][repair][item236]") {
    using Test = kr::grid_router::LocalBlockerRepairTest;
    const std::string no_alt_1t = Test::run_seeded(Test::Mode::NoAlternatePath, 1);
    const std::string no_alt_4t = Test::run_seeded(Test::Mode::NoAlternatePath, 4);
    CHECK(no_alt_1t == no_alt_4t);

    Test::run_seeded(Test::Mode::OpenBranch, 1);
    Test::run_seeded(Test::Mode::LockedBlocker, 1);
    Test::run_seeded(Test::Mode::StaticWall, 1);
}

TEST_CASE("item236: end-to-end route_board and CLI --local-blocker-repair deterministic with JSON report",
          "[router][repair][item236][cli]") {
    // With one layer, the blocker can go around pad B-1.
    BoardSpec s;
    s.w = 12000;
    s.h = 10000;
    s.layers = 1;
    s.with_via = false;
    s.width = 100;
    s.clearance = 110;
    s.extra_library = "    (image P100 (pin Tiny 1 0 0)) (padstack Tiny (shape (circle F.Cu 160)))\n";
    s.comps = {
        {"P100", "A", 5000, 3200},
        {"P100", "B", 5000, 7200},
        {"P100", "C", 2000, 3600},
        {"P100", "D", 8000, 3600},
    };
    // Put blocker first and make it shorter/simpler so it claims y=3600 first in pass 1.
    s.nets = {
        {"blocker", {"C-1", "D-1"}},
        {"open", {"A-1", "B-1"}},
    };
    s.extra_structure =
        "    (keepout \"\" (polygon F.Cu 0  4000 2000 4650 2000 4650 3350 4000 3350))\n"
        "    (keepout \"\" (polygon F.Cu 0  5350 2000 6000 2000 6000 3350 5350 3350))\n"
        "    (keepout \"\" (polygon F.Cu 0  4000 100 6000 100 6000 2850 4000 2850))\n"
        "    (keepout \"\" (polygon F.Cu 0  4000 3950 4650 3950 4650 7600 4000 7600))\n"
        "    (keepout \"\" (polygon F.Cu 0  5350 3950 6000 3950 6000 7600 5350 7600))\n";
    const std::string dsn_text = make_dsn(s);
    const Board board = read_dsn(dsn_text);

    RouterOptions base;
    base.grid_um = 100;
    base.edge_clearance_um = 200;
    base.max_iterations = 1;
    base.repair_rounds = 0;
    base.escape_planner = false;
    base.wide_batch = false;
    base.batch_size = 1;
    base.threads = 1;

    const RouteResult r_off = route_board(board, base);
    REQUIRE(verify_routes(board, r_off, base).empty());
    REQUIRE(r_off.connections == 2);
    REQUIRE(r_off.connections_routed == 1);
    CHECK(r_off.local_blocker_repair == LocalBlockerRepairStats{});

    RouterOptions on1 = base;
    on1.local_blockers = {{"unknown-1", "blocker"}, {"B-1", "unknown"}, {"A-1", "blocker"},
                          {"A-1", "blocker"}, {"C-1", "open"}};
    RouterOptions on4 = on1;
    on4.threads = 4;

    const RouteResult r1 = route_board(board, on1);
    const RouteResult r4 = route_board(board, on4);
    REQUIRE(verify_routes(board, r1, on1).empty());
    REQUIRE(verify_routes(board, r4, on4).empty());
    CHECK(r1.connections_routed == 2);
    CHECK(r4.connections_routed == 2);
    CHECK(copper_connected(board, r1, 0));
    CHECK(copper_connected(board, r1, 1));
    CHECK(copper_connected(board, r4, 0));
    CHECK(copper_connected(board, r4, 1));
    CHECK(r1.local_blocker_repair.verified_recoveries == 1);
    REQUIRE(r1.local_blocker_repair.pads.size() == 4);
    CHECK(r1.local_blocker_repair.pads[0].status == "unknown_pad");
    CHECK(r1.local_blocker_repair.pads[1].status == "unknown_blocker");
    CHECK(r1.local_blocker_repair.pads[2].blockers.size() == 1);
    CHECK(r1.local_blocker_repair.pads[3].status == "already_complete");
    CHECK(r1.local_blocker_repair == r4.local_blocker_repair);
    CHECK(kr::grid_router::LocalBlockerRepairTest::ses_text(board, r1) ==
          kr::grid_router::LocalBlockerRepairTest::ses_text(board, r4));

    // The first stage excludes the target. The second stage can move the blocker.
    s.comps.push_back({"P100", "E", 1000, 9000});
    s.comps.push_back({"P100", "F", 2000, 9000});
    s.nets.push_back({"aux", {"E-1", "F-1"}});
    const Board staged = read_dsn(make_dsn(s));
    RoutingPlanRunnerOptions opts;
    opts.base_options = base;
    opts.base_options.local_blockers.emplace_back("A-1", "blocker");
    opts.threads_override = 1;
    RoutingPlan plan;
    for (const std::string id : {"aux", "repair"}) {
        PlanStage stage;
        stage.id = id;
        auto& params = std::get<RouteStageParams>(stage.params);
        params.incremental = IncrementalMode::Off;
        params.max_iterations = 1;
        params.net_patterns = id == "aux" ? std::vector<std::string>{"aux"}
                                         : std::vector<std::string>{"blocker", "open"};
        plan.stages.push_back(std::move(stage));
    }
    const auto report = RoutingPlanRunner(opts).run(staged, plan);
    REQUIRE(report.validation_errors.empty());
    REQUIRE(report.stages_rolled_back == 0);
    CHECK(verify_routes(staged, report.result, opts.base_options).empty());
    for (int n = 0; n < static_cast<int>(staged.nets.size()); ++n)
        CHECK(copper_connected(staged, report.result, n, true));
    const auto& stats = report.result.local_blocker_repair;
    REQUIRE(stats.pads.size() == 2);
    CHECK(stats.pads.front().status == "protected_target");
    CHECK(stats.pads.back().status == "connected");
    CHECK(stats.verified_recoveries == 1);
    CHECK(stats.attempts == stats.verified_recoveries + stats.rollbacks);
    CHECK(stats.expansions > 0);

    // Check the command and its JSON report.
    const auto dir = std::filesystem::temp_directory_path() /
                     ("kr_item236_" + std::to_string(std::random_device{}()));
    REQUIRE(std::filesystem::create_directory(dir));
    const auto dsn_path = dir / "board.dsn";
    const auto ses_path = dir / "board.ses";
    const auto rep_path = dir / "report.json";
    {
        std::ofstream f(dsn_path, std::ios::binary);
        f << dsn_text;
    }
    std::ostringstream out, err;
    const std::vector<std::string> args = {
        "--input", dsn_path.string(),
        "--output", ses_path.string(),
        "--report", rep_path.string(),
        "--grid-um", "100",
        "--edge-clearance-um", "200",
        "--max-iterations", "1",
        "--repair-rounds", "0",
        "--no-escape-planner",
        "--no-wide-batch",
        "--batch-size", "1",
        "--threads", "1",
        "--local-blocker-repair", "A-1=blocker",
    };
    CHECK(run_cli({"--local-blocker-repair"}, out, err) != 0);
    CHECK(run_cli({"--local-blocker-repair", "=blocker"}, out, err) != 0);
    CHECK(run_cli({"--local-blocker-repair", "A-1="}, out, err) != 0);
    CHECK(err.str().find("PAD=NET") != std::string::npos);
    const int rc = run_cli(args, out, err);
    CHECK(rc == 0);
    std::ifstream rf(rep_path, std::ios::binary);
    std::ostringstream rbuf;
    rbuf << rf.rdbuf();
    const std::string rep_json = rbuf.str();
    CHECK(rep_json.find("\"local_blocker_repair\"") != std::string::npos);
    CHECK(rep_json.find("\"verified_recoveries\": 1") != std::string::npos);
    CHECK(rep_json.find("\"status\": \"connected\"") != std::string::npos);
    rf.close();
    auto combined = args;
    combined.insert(combined.end(), {"--core-grow", "--gpu-mis"});
    REQUIRE(run_cli(combined, out, err) == 0);
    std::ifstream combined_report(rep_path, std::ios::binary);
    std::ostringstream json;
    json << combined_report.rdbuf();
    for (const auto* key : {"local_blocker_repair", "gpu_mis", "core_grow"})
        CHECK(json.str().find(std::string("\"") + key + "\": {") != std::string::npos);
    combined_report.close();
    std::filesystem::remove_all(dir);
}

TEST_CASE("item236: multi-pad target, untouched blocker segment, incremental copper, and unreachable pad rollback",
          "[router][repair][item236]") {
    kr::grid_router::LocalBlockerRepairTest::run_multipad_and_incremental();
}

TEST_CASE("item236: pad priority and the search limit box are independent", "[router][repair][item236]") {
    using Test = kr::grid_router::LocalBlockerRepairTest;
    Test::check_pad_order(false, 2);
    Test::check_pad_order(false, -1);
    Test::check_pad_order(false, 3);  // An invalid index must not select a component.
    Test::check_pad_order(true, 2);
    Test::check_pad_order(true, -1);
}
