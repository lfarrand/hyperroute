// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <sstream>

#include "kr/bga_power_reserve.hpp"
#include "kr/router.hpp"
#include "kr/ses_writer.hpp"
#include "route_checks.hpp"

namespace {
using namespace kr;

Board array_board(double pitch = 800, int extra_nets = 0) {
    Board b;
    b.name = "array";
    b.layers = {{"F.Cu"}, {"In1.Cu", true}, {"In2.Cu"}, {"B.Cu"}};
    b.boundaries = {{{0, 0}, {12000, 0}, {12000, 12000}, {0, 12000}}};
    b.default_width = 100;
    b.default_clearance = 100;
    b.vias.push_back({"V", 300, 150, 0, 3});
    b.planes.push_back({0, 1, b.boundaries.front(), {}});
    auto net = [&](const std::string& name) {
        Net n;
        n.name = name;
        n.via = 0;
        b.nets.push_back(n);
        return static_cast<int>(b.nets.size()) - 1;
    };
    auto pad = [&](int ni, Vec2 pos, const std::string& ref, const std::string& pin) {
        b.nets[ni].pads.push_back(static_cast<int>(b.pads.size()));
        b.pads.push_back({ref, pin, ni, pos, {{0, Shape::circle(pos, 175)}}});
    };
    net("GND");
    for (int y = 0; y < 4; ++y) {
        for (int x = 0; x < 4; ++x) {
            const std::string pin = std::to_string(y * 4 + x + 1);
            const Vec2 pos{6000 + (x - 1.5) * pitch, 6000 + (y - 1.5) * pitch};
            const bool signal = x == 0 || x == 3 || y == 0 || y == 3;
            const int ni = signal ? net("S" + pin) : 0;
            pad(ni, pos, "U1", pin);
            if (signal) {
                Vec2 end = pos;
                if (x == 0 || x == 3) end.x = x ? 10000 : 2000;
                else end.y = y ? 10000 : 2000;
                pad(ni, end, "J" + pin, "1");
            }
        }
    }
    // The four ground pads share one net. Add independent links outside the
    // array when we need more workers than its thirteen nets can use.
    for (int i = 0; i < extra_nets; ++i) {
        const auto pin = std::to_string(i + 1);
        const int ni = net("AUX" + pin);
        const double x = 2000.0 + 1000.0 * i;
        pad(ni, {x, 800}, "J20", pin);
        pad(ni, {x, 1600}, "J21", pin);
    }
    return b;
}

RouterOptions options() {
    RouterOptions opt;
    opt.grid_um = 50;
    opt.threads = 1;
    opt.escape_lanes = true;
    opt.bga_power_reserve = true;
    return opt;
}

std::string session(const Board& b, const RouteResult& r) {
    std::ostringstream os;
    write_ses(os, b, r, "out.ses", "in.dsn");
    return os.str();
}

bool reserved(const RouteResult& r, int count) {
    const std::string msg = "BGA power: reserved " + std::to_string(count) + " of 4 pad sites";
    return std::find(r.notes.begin(), r.notes.end(), msg) != r.notes.end();
}

void check_ground(const Board& b, const RouteResult& r, const RouterOptions& opt) {
    REQUIRE(verify_routes(b, r, opt).empty());
    REQUIRE(r.nets[0].connections == 4);
    REQUIRE(r.nets[0].connections_routed == 4);
    // Model the continuous plane as copper for the independent connectivity check.
    Board filled = b;
    filled.fixed_wires.push_back({0, 1, 4000, {{4000, 6000}, {8000, 6000}}});
    CHECK(krtest::copper_connected(filled, r, 0, true));
}

TEST_CASE("BGA power selects only fine surface arrays with another-layer copper", "[bga_power_reserve]") {
    auto b = array_board();
    const auto opt = options();
    b.nets[0].name = "LOCAL_RAIL";
    const auto pads = bga_power_pads(b, opt);
    REQUIRE(pads.size() == 4);
    CHECK(pads.front().pad == b.nets[0].pads.back());
    CHECK(pads.front().pitch_um == 800);
    CHECK(pads.front().layer == 0);
    CHECK(bga_power_pads(array_board(1000), opt).empty());
    b.planes.push_back({0, 0, b.boundaries.front(), {}});
    CHECK(bga_power_pads(b, opt).empty());
    b.planes.pop_back();
    b.planes[0].layer = 0;
    CHECK(bga_power_pads(b, opt).empty());
    b.planes.clear();
    CHECK(bga_power_pads(b, opt).empty());
}

TEST_CASE("0.8 mm BGA reserves four plane contacts before the twelve signal escapes", "[bga_power_reserve]") {
    const Board b = array_board();
    auto opt = options();
    opt.skip_nets = {"GND"};
    opt.bga_power_reserve = false;
    const auto base = route_board(b, opt);
    REQUIRE(base.escape_lanes.pads_escaped == 12);
    opt.bga_power_reserve = true;
    const auto r = route_board(b, opt);
    for (const auto& note : r.notes) UNSCOPED_INFO(note);
    REQUIRE(reserved(r, 4));
    check_ground(b, r, opt);
    REQUIRE(r.nets[0].vias.size() == 4);
    REQUIRE(r.nets[0].wires.size() == 4);
    CHECK(r.escape_lanes.pads_escaped == base.escape_lanes.pads_escaped);
    for (int ni = 1; ni <= 12; ++ni) {
        CHECK(r.nets[ni].connections_routed == 1);
        CHECK(krtest::copper_connected(b, r, ni));
    }
    for (int threads : {4, 16}) {
        CAPTURE(threads);
        opt.threads = threads;
        const auto parallel = route_board(b, opt);
        REQUIRE(reserved(parallel, 4));
        check_ground(b, parallel, opt);
        CHECK(parallel.escape_lanes.pads_escaped == base.escape_lanes.pads_escaped);
        CHECK(session(b, parallel) == session(b, r));
        CHECK(parallel.connections_routed == r.connections_routed);
        CHECK(parallel.expansions == r.expansions);
    }
}

TEST_CASE("BGA power keeps the same session with sixteen active workers", "[bga_power_reserve]") {
    const Board b = array_board(800, 3);
    auto opt = options();
    opt.skip_nets = {"GND"};
    const auto serial = route_board(b, opt);
    REQUIRE(serial.workers == 1);
    REQUIRE(serial.connections_routed == 19);
    for (int threads : {4, 16}) {
        CAPTURE(threads);
        opt.threads = threads;
        const auto parallel = route_board(b, opt);
        REQUIRE(parallel.workers == threads);
        REQUIRE(reserved(parallel, 4));
        check_ground(b, parallel, opt);
        CHECK(parallel.escape_lanes.pads_escaped == 12);
        CHECK(session(b, parallel) == session(b, serial));
        CHECK(parallel.expansions == serial.expansions);
    }
}

TEST_CASE("BGA power releases the site when another connection reaches the pour", "[bga_power_reserve]") {
    Board b = array_board();
    auto opt = options();
    const auto first = route_board(b, opt);
    REQUIRE(reserved(first, 4));
    check_ground(b, first, opt);
    const Vec2 pos = b.pads[b.nets[0].pads.back()].pos;
    const Vec2 alternate{6000, 6000};
    b.fixed_wires.push_back({0, 0, 100, {pos, alternate}});
    b.fixed_vias.push_back({0, 0, alternate});
    const auto next = route_board(b, opt);
    REQUIRE(reserved(next, 3));
    check_ground(b, next, opt);
    CHECK(next.nets[0].connections_existing == 1);
    CHECK(next.nets[0].vias.size() == 3);
    CHECK(next.nets[0].wires.size() == 3);
    for (const auto& v : next.nets[0].vias) CHECK(norm(v.pos - Vec2{6800, 6800}) > 1);
}

TEST_CASE("A single supply pad and ground pads cannot claim the same via", "[bga_power_reserve]") {
    Board b = array_board();
    const int pi = b.nets[0].pads.back();
    b.nets[0].pads.pop_back();
    const int rail = static_cast<int>(b.nets.size());
    b.pads[pi].net = rail;
    Net supply;
    supply.name = "VCC";
    supply.pads = {pi};
    supply.via = 0;
    b.nets.push_back(supply);
    b.planes.push_back({rail, 2, b.boundaries.front(), {}});
    // Force VCC south-east onto the first choice of the next ground pad.
    b.keepouts.push_back({Keepout::Kind::Via, -1, Shape::circle({6800, 6800}, 50)});
    const auto opt = options();
    const auto r = route_board(b, opt);
    REQUIRE(reserved(r, 4));
    REQUIRE(verify_routes(b, r, opt).empty());
    REQUIRE(r.nets[rail].vias.size() == 1);
    CHECK(norm(r.nets[rail].vias.front().pos - Vec2{6800, 6000}) < 1);
    CHECK(r.nets[rail].connections_routed == 1);
    CHECK(r.nets[0].connections_routed == 3);
    REQUIRE(r.nets[0].vias.size() == 3);
    for (const auto& v : r.nets[0].vias) CHECK(norm(v.pos - Vec2{6800, 6000}) > 500);
}

TEST_CASE("A same-face pour can displace a BGA reservation during fanout", "[bga_power_reserve]") {
    Board b = array_board();
    auto opt = options();
    // The local pour misses the pad centre, but a terminal on its land
    // reaches the pour. Its layer-0 goal wins the tie with the reserved via.
    Pad& pad = b.pads[b.nets[0].pads.back()];
    pad.copper[0].shape = Shape::circle(pad.pos, 315);
    b.planes.push_back({0, 0, {{6420, 6000}, {7000, 6000}, {7000, 6800}, {6420, 6800}}, {}});
    const auto r = route_board(b, opt);
    REQUIRE(reserved(r, 4));
    REQUIRE(verify_routes(b, r, opt).empty());
    CHECK(r.nets[0].connections_routed == 4);
    CHECK(r.nets[0].connections_existing == 0);
    CHECK(r.nets[0].vias.size() == 3);
    CHECK(r.nets[0].wires.size() == 3);
    for (const auto& v : r.nets[0].vias) CHECK(norm(v.pos - Vec2{6800, 6800}) > 1);
}

TEST_CASE("BGA power checks the stub, via, pour windows and routing selection", "[bga_power_reserve]") {
    Board b = array_board();
    auto opt = options();
    opt.escape_lanes = false;
    opt.escape_planner = false;
    bool use_alternate = false;
    SECTION("a permitted through drill pair still needs a landing clear of the pour window") {
        b.via_span_rules.enforce_drill_pairs = true;
        DrillPairRule rule;
        rule.kind = ViaKind::Through;
        rule.layer_from = 0;
        rule.layer_to = 3;
        b.via_span_rules.drill_pairs.push_back(rule);
        // The first via centre is outside the cutout, but its annulus crosses the edge.
        b.planes[0].windows.push_back({{6900, 6700}, {7100, 6700}, {7100, 6900}, {6900, 6900}});
        use_alternate = true;
    }
    SECTION("a blocked first choice uses another clear site") {
        b.keepouts.push_back({Keepout::Kind::Via, -1, Shape::circle({6800, 6800}, 50)});
        use_alternate = true;
    }
    SECTION("no via sites") {
        b.keepouts.push_back({Keepout::Kind::Via, -1, Shape::circle({6000, 6000}, 2000)});
    }
    SECTION("no legal stubs") {
        b.keepouts.push_back({Keepout::Kind::Wire, 0, Shape::circle({6000, 6000}, 1600)});
    }
    SECTION("a pour cutout covers the array") {
        b.planes[0].windows.push_back({{5000, 5000}, {7000, 5000}, {7000, 7000}, {5000, 7000}});
    }
    SECTION("protected net") { opt.protected_nets = {"GND"}; }
    SECTION("missing padstack") { b.nets[0].via = -1; }
    SECTION("fanout disabled") { opt.plane_fanout_um = 0; }
    SECTION("forbidden drill pair") { b.via_span_rules.enforce_drill_pairs = true; }
    const auto r = route_board(b, opt);
    if (use_alternate) {
        REQUIRE(reserved(r, 4));
        check_ground(b, r, opt);
        REQUIRE(r.nets[0].vias.size() == 4);
        for (const auto& v : r.nets[0].vias) CHECK(norm(v.pos - Vec2{6800, 6800}) > 250);
    } else {
        CHECK(reserved(r, 0));
        CHECK_FALSE(r.nets[0].fanout);
    }
}

TEST_CASE("BGA power is off by default and also supports generated planes", "[bga_power_reserve]") {
    Board b = array_board();
    b.planes.clear();
    RouterOptions opt;
    CHECK_FALSE(opt.bga_power_reserve);
    opt.threads = 1;
    opt.grid_um = 50;
    opt.plane_specs = {"GND:In1.Cu"};
    const auto base = route_board(b, opt);
    opt.bga_power_reserve = false;
    CHECK(session(b, base) == session(b, route_board(b, opt)));
    CHECK_FALSE(reserved(base, 4));
    opt.bga_power_reserve = true;
    const auto r = route_board(b, opt);
    REQUIRE(reserved(r, 4));
    check_ground(b, r, opt);
}

}  // namespace
