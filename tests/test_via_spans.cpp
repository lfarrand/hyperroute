// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Plan item 66 (PR 1 of 2): blind, buried, and micro-via spans, drill-pair rules,
// via-in-pad policy, backdrill/max-stub checks, span-aware verify_routes(), and
// span-aware copper_connected().
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <limits>
#include <sstream>
#include <string>
#include <tuple>
#include <vector>

#include "kr/board.hpp"
#include "kr/bus_router.hpp"
#include "kr/live_view.hpp"
#include "kr/native_board_model.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/router.hpp"
#include "kr/ses_writer.hpp"
#include "kr/via_spans.hpp"
#include "existing.hpp"
#include "native_plan.hpp"
#include "obstacles.hpp"
#include "region_oracle.hpp"
#include "route_checks.hpp"
#include "router_internal.hpp"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

using namespace kr;

namespace {

Board make_multilayer_board(int num_layers) {
    Board b;
    b.name = "synthetic_spans";
    b.resolution_unit = "um";
    b.resolution_value = 10;
    b.default_width = 200;
    b.default_clearance = 150;
    b.boundaries = {{{0, 0}, {20000, 0}, {20000, 12000}, {0, 12000}}};
    for (int l = 0; l < num_layers; ++l) {
        std::string name;
        if (l == 0) name = "F.Cu";
        else if (l == num_layers - 1) name = "B.Cu";
        else name = "In" + std::to_string(l) + ".Cu";
        b.layers.push_back({name, false});
    }
    return b;
}

int add_net(Board& b, const std::string& name, double width = 200, double clearance = 150,
            const std::string& cls = "Default") {
    Net n;
    n.name = name;
    n.width = width;
    n.clearance = clearance;
    n.class_name = cls;
    b.nets.push_back(std::move(n));
    return static_cast<int>(b.nets.size()) - 1;
}

int add_smd_pad(Board& b, int net, const std::string& ref, const std::string& pin, int layer,
                Vec2 pos, double half = 300) {
    Pad p;
    p.ref = ref;
    p.pin = pin;
    p.net = net;
    p.pos = pos;
    p.copper.push_back({layer, Shape::rect(pos.x - half, pos.y - half, pos.x + half, pos.y + half)});
    const int idx = static_cast<int>(b.pads.size());
    b.pads.push_back(std::move(p));
    if (net >= 0) b.nets[static_cast<std::size_t>(net)].pads.push_back(idx);
    return idx;
}

int add_th_pad(Board& b, int net, const std::string& ref, const std::string& pin, Vec2 pos,
               double radius = 400) {
    Pad p;
    p.ref = ref;
    p.pin = pin;
    p.net = net;
    p.pos = pos;
    p.copper.push_back({-1, Shape::circle(pos, radius)});
    const int idx = static_cast<int>(b.pads.size());
    b.pads.push_back(std::move(p));
    if (net >= 0) b.nets[static_cast<std::size_t>(net)].pads.push_back(idx);
    return idx;
}

int add_via_padstack(Board& b, const std::string& name, double dia, double drill, ViaKind kind,
                     int from, int to, bool plugged = false, int bd_from = -1, int bd_to = -1) {
    ViaPadstack vp;
    vp.name = name;
    vp.diameter = dia;
    vp.drill = drill;
    vp.top = from >= 0 ? from : 0;
    vp.bot = to >= 0 ? to : std::max(0, static_cast<int>(b.layers.size()) - 1);
    vp.kind = kind;
    vp.layer_from = from;
    vp.layer_to = to;
    vp.plugged_or_capped = plugged;
    vp.backdrill_from = bd_from;
    vp.backdrill_to = bd_to;
    if (bd_from >= 0 && bd_to >= 0) vp.backdrill_diameter = drill + 50;
    b.vias.push_back(std::move(vp));
    return static_cast<int>(b.vias.size()) - 1;
}

RouterOptions clean_opts() {
    RouterOptions o;
    o.edge_clearance_um = 250;
    o.hole_clearance_um = 200;
    o.hole_to_hole_um = 250;
    o.clearance_margin_um = 0;
    o.routed_margin_um = 0;
    return o;
}

bool has_violation(const std::vector<Violation>& vs, const std::string& needle) {
    return std::any_of(vs.begin(), vs.end(),
                       [&](const Violation& v) { return v.what.find(needle) != std::string::npos; });
}

bool has_issue_code(const std::vector<ViaSpanIssue>& issues, const std::string& code) {
    return std::any_of(issues.begin(), issues.end(), [&](const ViaSpanIssue& i) { return i.code == code; });
}

}  // namespace

static void check_glasgow_transition(bool save_sessions) {
    Board b = make_multilayer_board(4);
    const int net = add_net(b, "+3V3");
    add_smd_pad(b, net, "U1", "1", 3, {3000, 5000});
    add_smd_pad(b, net, "U2", "1", 0, {7000, 4000});
    const int through = add_via_padstack(b, "Via[0-3]_600:300_um", 600, 300, ViaKind::Through, 0, 3);
    const int blind = add_via_padstack(b, "Via[0-2]_600:300_um", 600, 300, ViaKind::Blind, 0, 2);
    const Vec2 bend{5000, 5000};
    RouteResult r;
    r.nets.resize(1);
    auto& route = r.nets[net];
    route.wires.push_back({3, 200, {{3000, 5000}, bend, {5900, 5900}}});
    route.wires.push_back({2, 200, {bend, {5000, 4000}}});
    route.vias.push_back({through, {5000, 4000}});
    route.wires.push_back({0, 200, {{5000, 4000}, {7000, 4000}}});

    auto check = [&](const char* name, bool joined) {
        CHECK(krtest::copper_connected(b, r, net) == joined);
        if (save_sessions) {
            REQUIRE_FALSE(std::filesystem::exists(name));
            std::ofstream out(name);
            write_ses(out, b, r, name, "bend.dsn");
            out.close();
            REQUIRE(out.good());
        }
    };
    check("missing.ses", false);
    route.vias.push_back({through, bend});
    check("through.ses", true);
    route.vias.back().padstack = blind;  // The via stops at In2.Cu.
    check("blind.ses", false);
}

TEST_CASE("Fixed vias use the same legacy span in the verifier and both writers", "[via_spans][item576]") {
    Board b = make_multilayer_board(4);
    const int net = add_net(b, "N");
    b.vias.push_back({"Legacy", 600, 300, 0, 0});
    b.fixed_vias.push_back({net, 0, {8000, 6000}});
    const auto& fv = b.fixed_vias.front();
    for (LayerSpan span : {LayerSpan{0, 3}, LayerSpan{0, 1}, LayerSpan{1, 2}}) {
        CAPTURE(span.from, span.to);
        if (!span.is_full_through(4)) {
            b.vias[0].top = span.from;
            b.vias[0].bot = span.to;
        }
        CHECK(resolve_via_span(b, b.vias[0]) == span);
        CHECK(effective_via_span(b, fv) == span);
        CHECK(is_through_only_board(b) == span.is_full_through(4));
        CHECK(validate_via_span_rules(b).empty());
        const auto via = make_kicad_via(b, net, 0, fv.pos, false);
        std::ostringstream ses;
        write_ses(ses, b, {}, "legacy.ses", "legacy.dsn");
        for (int l = 0; l < 4; ++l) {
            const auto& name = b.layers[static_cast<std::size_t>(l)].name;
            CHECK(via_touches_layer(b, fv, l) == span.contains(l));
            CHECK((ses.str().find("(shape (circle " + name + " ") != std::string::npos) == span.contains(l));
            CHECK((std::find(via.span_layers.begin(), via.span_layers.end(), name) != via.span_layers.end()) ==
                  span.contains(l));
        }
    }
    b.fixed_vias[0].layer_from = 1;
    std::ostringstream invalid;
    CHECK_THROWS_AS(write_ses(invalid, b, {}, "invalid.ses", "invalid.dsn"), std::invalid_argument);
}

TEST_CASE("Glasgow: the via must connect the In2.Cu endpoint to the B.Cu bend", "[via_spans][glasgow]") {
    check_glasgow_transition(false);
}

// The live KiCad test in test_gap_report.py uses a temporary directory.
TEST_CASE("Export the Glasgow sessions for KiCad", "[.glasgow_ses]") {
    check_glasgow_transition(true);
}

namespace kr::grid_router {

struct ViaReductionTest {
    static void blind_via_conflicts(GridRouter& router) {
        RouteResult result;
        REQUIRE(router.prepare_for_test(result));
        REQUIRE(router.g_ == 100);
        REQUIRE(router.partial_vias_active_);
        const int x = router.to_cx(9000), y = router.to_cy(5000);
        auto& state = router.states_[0];
        auto& via = state.conns.emplace_back();
        via.nodes = {static_cast<int>(router.idx(0, x, y)), static_cast<int>(router.idx(1, x, y))};
        via.narrow = {0, 0};
        via.via_padstacks = {1, -1};
        router.stamp_net(0, +1);
        // Both drills are 300 um. The hole gaps are 700 and 900 um. All three queries must agree.
        for (const int dx : {10, 12}) {
            CAPTURE(dx);
            for (const int other : {-1, 0}) {
                CAPTURE(other);
                CHECK(router.partial_exact_vias_vertex_conflict(1, 0, x + dx, y, 0, true, false, 0, other, nullptr)
                      == (dx == 10));
            }
            CHECK(router.partial_ov_vias_vertex_conflict(1, 0, x + dx, y, 0, true, false, 0, 0, state,
                                                       router.net_box_[0].data()) == (dx == 10));
        }
    }

    static void via_capacity(GridRouter& router) {
        RouteResult result;
        REQUIRE(router.prepare_for_test(result));
        router.run_global_route({0, 1});
        const auto& capacity = router.global_graph_.cap_v;
        REQUIRE_FALSE(capacity.empty());
        // A free 1 mm square has space for 1 / 0.8^2 small vias. A large via needs 1 / 0.8^2 times the area.
        CHECK(std::abs(*std::max_element(capacity.begin(), capacity.end()) - 1.5625) < 1e-5);
        REQUIRE(router.global_inputs_.size() == 2);
        for (const auto& net : router.global_inputs_) {
            CHECK(std::abs(net.via_demand - (net.net_id == 0 ? 1.0 : 1.5625)) < 1e-5);
        }
        // The exact search must see a fixed via even when both copper rings are outside copper clearance.
        CHECK(router.via_exact_reach(400, 200, 150) >= 900);
    }

    static RouteResult export_transition(GridRouter& router) {
        RouteResult result;
        REQUIRE(router.prepare_for_test(result));
        REQUIRE(router.plans_[0].via == 0);
        auto& state = router.states_[0];
        state.routed = 1;
        auto& path = state.conns.emplace_back();
        for (int layer : {3, 2}) {
            const int start = layer == 3 ? 3000 : 6000;
            for (int x = start; x <= start + 3000; x += 100) {
                path.nodes.push_back(static_cast<int>(router.idx(layer, router.to_cx(x), router.to_cy(5000))));
                path.narrow.push_back(0);
            }
        }
        router.stamp_net(0, +1);
        router.export_result(result);
        router.explain_unrouted_nets(result, nullptr, nullptr);
        return result;
    }

    static RouteResult replay(GridRouter& router, bool branch) {
        RouteResult result;
        REQUIRE(router.prepare_for_test(result));
        REQUIRE(router.g_ == 100);
        REQUIRE(router.plans_[0].via == 0);
        auto& state = router.states_[0];
        state.routed = branch ? 2 : 1;
        state.conns.resize(branch ? 3 : 2);
        auto append = [&](int ci, int layer, int x, int y = 5000) {
            auto& conn = state.conns[ci];
            conn.nodes.push_back(static_cast<int>(router.idx(layer, router.to_cx(x), router.to_cy(y))));
            conn.narrow.push_back(0);
        };
        // Two paths meet on In2.Cu. The first path extends one cell past the junction.
        for (int x = 3000; x <= 4500; x += 100) append(0, 3, x);
        for (int x = 4500; x <= 6100; x += 100) append(0, 2, x);
        for (int x = 9000; x >= 6000; x -= 100) append(1, 3, x);
        append(1, 2, 6000);
        if (branch) {
            // A third path makes the B.Cu bend a junction, as on Glasgow.
            // The router can remove its two vias independently.
            for (int y = 5000; y <= 5800; y += 100) append(2, 3, 6000, y);
            for (int y = 5800; y <= 7200; y += 100) append(2, 1, 6000, y);
            for (int y = 7200; y <= 8000; y += 100) append(2, 3, 6000, y);
        }
        router.stamp_net(0, +1);
        router.export_result(result);
        REQUIRE(krtest::copper_connected(router.b_, result, 0));
        router.hard_ = true;
        router.phase("layer-change reroute");
        bool hit_budget = false;
        router.reroute_layer_changes_parallel(result, {0}, 100000, hit_budget);
        REQUIRE_FALSE(hit_budget);
        router.export_result(result);
        return result;
    }
};

}  // namespace kr::grid_router

TEST_CASE("The via index and the repair overlay apply the same hole clearance", "[item358][via_spans]") {
    Board b = make_multilayer_board(4);
    for (const char* name : {"A", "B"}) {
        const int net = add_net(b, name);
        const double y = 5000 + 1000 * net;
        add_smd_pad(b, net, "J1", name, 0, {3000, y});
        add_smd_pad(b, net, "J2", name, 1, {16000, y});
        b.nets[net].via = 0;
    }
    auto opt = clean_opts();
    opt.grid_um = 100;
    opt.threads = 1;
    SECTION("Blind via against a through via") {
        add_via_padstack(b, "through", 600, 300, ViaKind::Through, 0, 3);
        add_via_padstack(b, "blind", 600, 300, ViaKind::Blind, 0, 1);
        opt.allow_partial_vias = true;
        opt.hole_to_hole_um = 600;
        opt.hole_to_hole_other_net_um = 800;
        grid_router::GridRouter router(b, opt, opt);
        grid_router::ViaReductionTest::blind_via_conflicts(router);
    }
    SECTION("Via capacity and demand use the pitch for different nets") {
        add_via_padstack(b, "small", 400, 200, ViaKind::Through, 0, 3);
        b.nets[1].via = add_via_padstack(b, "large", 600, 400, ViaKind::Through, 0, 3);
        b.fixed_vias.push_back({1, 1, {12000, 8000}});
        opt.global_route = true;
        opt.global_min_cells = 1;
        opt.hole_to_hole_other_net_um = 600;
        grid_router::GridRouter router(b, opt, opt);
        grid_router::ViaReductionTest::via_capacity(router);
    }
}

TEST_CASE("Glasgow: count a pad on a third layer only if the via reaches it", "[via_spans][glasgow]") {
    // The via center is at (6000, 5000). Its radius is 300 um.
    // At X = 6300 the pad touches only the ring. At X = 6500 the gap is 25 um.
    for (const auto& [through, x, connected] : {std::tuple{false, 5900., false}, {true, 5900., true},
                                              {true, 6300., true}, {true, 6500., false}}) {
        CAPTURE(through, x);
        Board b = make_multilayer_board(4);
        const int net = add_net(b, "+3V3");
        add_smd_pad(b, net, "U1", "1", 3, {3000, 5000});
        add_smd_pad(b, net, "U2", "1", 2, {9000, 5000});
        add_smd_pad(b, net, "U30", "C10", 0, {x, 5100}, 175);
        b.nets[net].via = add_via_padstack(b, "V", 600, 300, through ? ViaKind::Through : ViaKind::Blind,
                                          through ? 0 : 2, 3);
        auto opt = clean_opts();
        opt.grid_um = 100;
        opt.escape_planner = false;
        for (int threads : {1, 4, 8}) {
            CAPTURE(threads);
            opt.threads = threads;
            grid_router::GridRouter router(b, opt, opt);
            const auto r = grid_router::ViaReductionTest::export_transition(router);
            CHECK(verify_routes(b, r, opt).empty());
            CHECK(krtest::copper_connected(b, r, net) == connected);
            CHECK(r.nets[net].connections_routed == (connected ? 2 : 1));
            CHECK(krtest::copper_connections_routed(b, r, net) == (connected ? 2 : 1));
            CHECK(r.nets[net].issues.empty() == connected);
            CHECK(r.nets[net].explain.empty() == connected);
        }
    }
}

TEST_CASE("The region check counts only the layers that a via joins", "[via_spans][region]") {
    Board b = make_multilayer_board(4);
    const int net = add_net(b, "SIG");
    const Vec2 pos{6000, 5000};
    for (int layer : {0, 2, 3}) add_smd_pad(b, net, "U" + std::to_string(layer), "1", layer, pos);
    const int through = add_via_padstack(b, "V", 600, 300, ViaKind::Through, 0, 3);
    const int blind = add_via_padstack(b, "B", 600, 300, ViaKind::Blind, 2, 3);
    const int drilled = add_via_padstack(b, "D", 600, 300, ViaKind::Through, 0, 3, false, 0, 1);
    RouteResult r;
    r.nets.resize(1);
    auto check = [&](int count) {
        CHECK(krtest::copper_connections_routed(b, r, net) == count);
        CHECK(krtest::copper_connected(b, r, net, true) == (count == 2));
    };
    for (int via : {through, blind, drilled}) {
        CAPTURE(via);
        const int count = via == through ? 2 : 1;
        r.nets[net].vias = {{via, pos}};
        check(count);
        r.nets[net].vias.clear();
        b.fixed_vias = {{net, via, pos}};
        check(count);
        CHECK(krtest::copper_connections_routed(b, r, net, false) == 0);
        b.fixed_vias.clear();
    }
    b.fixed_vias = {{net, through, pos, ViaKind::Blind, 2, 3}};
    check(1);
    // The upper via first stops short. The two vias then share In1.Cu, which has no pad.
    const int upper = add_via_padstack(b, "U", 600, 300, ViaKind::Blind, 0, 1);
    r.nets[net].vias = {{upper, pos}};
    check(1);
    b.fixed_vias[0].layer_from = 1;
    check(2);
    r.nets[net].vias.clear();
    r.fixed_via_removed = {1};
    check(0);
    r.fixed_via_removed.clear();
    for (int bad : {-1, static_cast<int>(b.vias.size())}) {
        r.nets[net].vias = {{bad, pos}};
        b.fixed_vias = {{net, bad, pos}};
        CHECK(krtest::copper_connections_routed(b, r, net) == 0);
    }
    b.fixed_vias.clear();
    r.nets[net].vias = {{through, pos}};
    add_smd_pad(b, net, "OUT", "1", 3, {22000, 5000});
    r.nets[net].wires.push_back({3, 200, {pos, {22000, 5000}}});
    CHECK(krtest::copper_connections_routed(b, r, net) == 2);
}

static void check_glasgow_reduction(bool branch) {
    Board b = make_multilayer_board(4);
    const int net = add_net(b, "+3V3");
    add_smd_pad(b, net, "U1", "1", 3, {3000, 5000});
    add_smd_pad(b, net, "U2", "1", 3, {9000, 5000});
    if (branch) add_smd_pad(b, net, "U3", "1", 3, {6000, 8000});
    b.nets[net].via = add_via_padstack(b, "Via[0-3]_600:300_um", 600, 300, ViaKind::Through, 0, 3);
    auto opt = clean_opts();
    opt.grid_um = 100;
    opt.escape_planner = false;
    for (int threads : {1, 4}) {
        CAPTURE(branch, threads);
        opt.threads = threads;
        grid_router::GridRouter router(b, opt, opt);
        const auto r = grid_router::ViaReductionTest::replay(router, branch);
        CHECK(verify_routes(b, r, opt).empty());
        CHECK(krtest::copper_connected(b, r, net));
        CHECK(r.nets[net].vias.size() < 2);
        // A pad-only check cannot detect the isolated track in the original session.
        Board contacts = b;
        for (const auto& w : r.nets[net].wires) {
            REQUIRE_FALSE(w.pts.empty());
            add_smd_pad(contacts, net, "probe", "1", w.layer, w.pts.front(), 1);
        }
        CHECK(krtest::copper_connected(contacts, r, net));
    }
}

TEST_CASE("Glasgow: simultaneous via removal must keep the In2.Cu branch on the tree", "[glasgow][parallel_via_reduce]") {
    check_glasgow_reduction(false);
    check_glasgow_reduction(true);
}

TEST_CASE("Glasgow: via removal keeps a pad on a third layer", "[glasgow][parallel_via_reduce]") {
    for (int threads : {1, 4}) {
        CAPTURE(threads);
        Board b = make_multilayer_board(4);
        const int net = add_net(b, "+3V3");
        add_smd_pad(b, net, "U1", "1", 3, {3000, 5000});
        add_smd_pad(b, net, "U2", "1", 3, {9000, 5000});
        add_smd_pad(b, net, "U30", "C10", 0, {4500, 5000}, 175);
        b.nets[net].via = add_via_padstack(b, "Via[0-3]_600:300_um", 600, 300, ViaKind::Through, 0, 3);
        auto opt = clean_opts();
        opt.threads = threads;
        opt.grid_um = 100;
        opt.escape_planner = false;
        grid_router::GridRouter router(b, opt, opt);
        const auto r = grid_router::ViaReductionTest::replay(router, false);
        CHECK(verify_routes(b, r, opt).empty());
        CHECK(krtest::copper_connected(b, r, net));
        CHECK(r.nets[net].complete());
    }
}

TEST_CASE("via-span helpers, kinds, overlap and layer touch semantics", "[via_spans]") {
    CHECK(std::string(via_kind_name(ViaKind::Through)) == "through");
    CHECK(std::string(via_kind_name(ViaKind::Blind)) == "blind");
    CHECK(std::string(via_kind_name(ViaKind::Buried)) == "buried");
    CHECK(std::string(via_kind_name(ViaKind::Micro)) == "micro");

    ViaKind kind = ViaKind::Through;
    CHECK(parse_via_kind("through", kind));
    CHECK(kind == ViaKind::Through);
    CHECK(parse_via_kind(" BLIND ", kind));
    CHECK(kind == ViaKind::Blind);
    CHECK(parse_via_kind("Buried", kind));
    CHECK(kind == ViaKind::Buried);
    CHECK(parse_via_kind("micro", kind));
    CHECK(kind == ViaKind::Micro);
    CHECK(parse_via_kind("microvia", kind));
    CHECK(kind == ViaKind::Micro);
    CHECK(parse_via_kind("uVia", kind));
    CHECK(kind == ViaKind::Micro);
    CHECK_FALSE(parse_via_kind("laser", kind));
    CHECK_FALSE(parse_via_kind("", kind));

    CHECK(normalize_span(-1, -1) == LayerSpan{-1, -1});
    CHECK(normalize_span(3, 1) == LayerSpan{1, 3});
    CHECK(normalize_span(0, -1) == LayerSpan{0, -1});

    CHECK(spans_overlap(LayerSpan{0, 1}, LayerSpan{1, 2}));
    CHECK(spans_overlap(LayerSpan{0, 3}, LayerSpan{2, 2}));
    CHECK_FALSE(spans_overlap(LayerSpan{0, 1}, LayerSpan{2, 3}));
    CHECK(spans_overlap(LayerSpan{-1, -1}, LayerSpan{2, 3}));
    CHECK(spans_overlap(LayerSpan{0, 1}, LayerSpan{-1, -1}));
    CHECK(spans_overlap(LayerSpan{-1, -1}, LayerSpan{-1, -1}));
    CHECK_FALSE(spans_overlap(LayerSpan{-1, 2}, LayerSpan{0, 1}));
    CHECK_FALSE(spans_overlap(LayerSpan{0, 1}, LayerSpan{2, -1}));

    CHECK(spans_adjacent(LayerSpan{0, 1}, LayerSpan{1, 2}));
    CHECK(spans_adjacent(LayerSpan{2, 1}, LayerSpan{1, 0}));
    CHECK_FALSE(spans_adjacent(LayerSpan{0, 1}, LayerSpan{2, 3}));
    CHECK_FALSE(spans_adjacent(LayerSpan{0, 1}, LayerSpan{0, 1}));
    CHECK_FALSE(spans_adjacent(LayerSpan{1, 1}, LayerSpan{1, 2}));
    CHECK_FALSE(spans_adjacent(LayerSpan{-1, 1}, LayerSpan{1, 2}));

    CHECK(via_touches_layer(LayerSpan{-1, -1}, 2));
    CHECK(via_touches_layer(LayerSpan{0, 1}, -1));
    CHECK(via_touches_layer(LayerSpan{0, 1}, 0));
    CHECK(via_touches_layer(LayerSpan{0, 1}, 1));
    CHECK_FALSE(via_touches_layer(LayerSpan{0, 1}, 2));
    CHECK_FALSE(via_touches_layer(LayerSpan{0, -1}, 0));

    Board b = make_multilayer_board(4);
    const int th = add_via_padstack(b, "TH", 600, 300, ViaKind::Through, -1, -1);
    CHECK(is_through_only_board(b));
    CHECK(resolve_via_span(b, b.vias[static_cast<std::size_t>(th)]) == LayerSpan{0, 3});
    CHECK(via_touches_layer(b, b.vias[static_cast<std::size_t>(th)], 3));

    // Explicit full-stackup through via still counts as through-only when rules are inactive.
    b.vias[static_cast<std::size_t>(th)].layer_from = 0;
    b.vias[static_cast<std::size_t>(th)].layer_to = 3;
    CHECK(is_through_only_board(b));

    // Non-through padstack with top/bot fallback when layer_from/layer_to are left -1.
    ViaPadstack fallback_blind;
    fallback_blind.kind = ViaKind::Blind;
    fallback_blind.top = 0;
    fallback_blind.bot = 1;
    CHECK(resolve_via_span(fallback_blind, 4) == LayerSpan{0, 1});
    ViaPadstack unresolved_blind;
    unresolved_blind.kind = ViaKind::Blind;
    CHECK(resolve_via_span(unresolved_blind, 4) == LayerSpan{-1, -1});

    const int bl = add_via_padstack(b, "BL01", 350, 150, ViaKind::Blind, 0, 1);
    CHECK_FALSE(is_through_only_board(b));
    CHECK(via_touches_layer(b, b.vias[static_cast<std::size_t>(bl)], 0));
    CHECK(via_touches_layer(b, b.vias[static_cast<std::size_t>(bl)], 1));
    CHECK_FALSE(via_touches_layer(b, b.vias[static_cast<std::size_t>(bl)], 2));
    CHECK_FALSE(via_touches_layer(b, b.vias[static_cast<std::size_t>(bl)], 3));

    // FixedVia inherits padstack or uses per-instance override.
    FixedVia fv_inherit{0, bl, {5000, 5000}};
    CHECK(resolve_via_span(b, fv_inherit) == LayerSpan{0, 1});
    CHECK(resolve_via_kind(b, fv_inherit) == ViaKind::Blind);
    CHECK(via_touches_layer(b, fv_inherit, 1));
    CHECK_FALSE(via_touches_layer(b, fv_inherit, 3));

    FixedVia fv_override{0, th, {6000, 5000}, ViaKind::Buried, 1, 2};
    CHECK(resolve_via_span(b, fv_override) == LayerSpan{1, 2});
    CHECK(resolve_via_kind(b, fv_override) == ViaKind::Buried);
    FixedVia fv_half{0, th, {6000, 5000}, ViaKind::Blind, 0, -1};
    CHECK(resolve_via_span(b, fv_half) == LayerSpan{0, -1});
    FixedVia fv_unknown{0, -1, {6000, 5000}};
    CHECK(resolve_via_span(b, fv_unknown) == LayerSpan{0, 3});
    CHECK(resolve_via_kind(b, fv_unknown) == ViaKind::Through);
}

TEST_CASE("parse_via_span_spec parses valid specs and rejects malformed or illegal spans", "[via_spans]") {
    Board b = make_multilayer_board(4);

    SECTION("valid 3-field and 5-field specifications") {
        auto r1 = parse_via_span_spec(b, "F.Cu:In1.Cu:micro");
        REQUIRE(r1.ok);
        CHECK(r1.rule.kind == ViaKind::Micro);
        CHECK(r1.rule.layer_from == 0);
        CHECK(r1.rule.layer_to == 1);

        auto r2 = parse_via_span_spec(b, "In1.Cu:In2.Cu:buried");
        REQUIRE(r2.ok);
        CHECK(r2.rule.kind == ViaKind::Buried);
        CHECK(r2.rule.layer_from == 1);
        CHECK(r2.rule.layer_to == 2);

        auto r3 = parse_via_span_spec(b, "F.Cu:B.Cu:through");
        REQUIRE(r3.ok);
        CHECK(r3.rule.kind == ViaKind::Through);
        CHECK(r3.rule.layer_from == 0);
        CHECK(r3.rule.layer_to == 3);

        // Reversed layer order normalizes ascending.
        auto r4 = parse_via_span_spec(b, " B.Cu : In2.Cu : blind : 350 : 150 ");
        REQUIRE(r4.ok);
        CHECK(r4.rule.kind == ViaKind::Blind);
        CHECK(r4.rule.layer_from == 2);
        CHECK(r4.rule.layer_to == 3);
        CHECK(r4.rule.min_diameter_um == 350.0);
        CHECK(r4.rule.min_drill_um == 150.0);
    }

    SECTION("invalid specifications are rejected deterministically") {
        CHECK_FALSE(parse_via_span_spec(b, "").ok);
        CHECK_FALSE(parse_via_span_spec(b, "F.Cu:B.Cu").ok);
        CHECK_FALSE(parse_via_span_spec(b, "F.Cu:B.Cu:through:300").ok);
        CHECK_FALSE(parse_via_span_spec(b, "NoSuch.Cu:In1.Cu:blind").ok);
        CHECK_FALSE(parse_via_span_spec(b, "F.Cu:NoSuch.Cu:blind").ok);
        CHECK_FALSE(parse_via_span_spec(b, "F.Cu:In1.Cu:bogus").ok);
        CHECK_FALSE(parse_via_span_spec(b, "F.Cu:F.Cu:blind").ok);
        CHECK_FALSE(parse_via_span_spec(b, "F.Cu:In1.Cu:through").ok);    // not full stackup
        CHECK_FALSE(parse_via_span_spec(b, "F.Cu:B.Cu:blind").ok);       // full stackup cannot be blind
        CHECK_FALSE(parse_via_span_spec(b, "In1.Cu:In2.Cu:blind").ok);   // inner-only cannot be blind
        CHECK_FALSE(parse_via_span_spec(b, "F.Cu:In1.Cu:buried").ok);    // touches outer layer
        CHECK_FALSE(parse_via_span_spec(b, "F.Cu:In2.Cu:micro").ok);     // >1 dielectric step
        CHECK_FALSE(parse_via_span_spec(b, "F.Cu:In1.Cu:micro:abc:100").ok);
        CHECK_FALSE(parse_via_span_spec(b, "F.Cu:In1.Cu:micro:200:-5").ok);
        CHECK_FALSE(parse_via_span_spec(b, "F.Cu:In1.Cu:micro:150:200").ok);  // drill > diameter

        Board one_layer = make_multilayer_board(1);
        CHECK_FALSE(parse_via_span_spec(one_layer, "F.Cu:F.Cu:through").ok);
    }
}

TEST_CASE("4L, 6L and 10L boards route cleanly beneath blind/buried vias with exact copper_connected()",
          "[via_spans][verify]") {
    SECTION("4L: trace on L3 routes directly beneath L0-L1 blind via with zero violations and no short") {
        Board b = make_multilayer_board(4);
        const int nA = add_net(b, "A");
        const int nB = add_net(b, "B");
        add_smd_pad(b, nA, "U1", "1", 0, {4000, 5000});
        add_smd_pad(b, nA, "U2", "1", 1, {16000, 5000});
        add_smd_pad(b, nB, "U3", "1", 3, {10000, 2000});
        add_smd_pad(b, nB, "U4", "1", 3, {10000, 9000});
        const int bl01 = add_via_padstack(b, "Blind01", 400, 150, ViaKind::Blind, 0, 1);

        RouteResult r;
        r.nets.resize(2);
        // Net A: F.Cu -> blind via (L0-L1) at (10000, 5000) -> In1.Cu
        r.nets[0].wires.push_back({0, 200, {{4000, 5000}, {10000, 5000}}});
        r.nets[0].vias.push_back({bl01, {10000, 5000}});
        r.nets[0].wires.push_back({1, 200, {{10000, 5000}, {16000, 5000}}});
        // Net B: straight trace on B.Cu (L3) directly beneath the L0-L1 blind via at (10000, 5000)
        r.nets[1].wires.push_back({3, 200, {{10000, 2000}, {10000, 9000}}});

        const auto vs = verify_routes(b, r, clean_opts());
        CHECK(vs.empty());
        CHECK(krtest::copper_connected(b, r, nA));
        CHECK(krtest::copper_connected(b, r, nB));

        // Moving Net B's trace onto In1.Cu (L1, inside the blind via's span) MUST violate.
        RouteResult clash = r;
        clash.nets[1].wires[0].layer = 1;
        CHECK_FALSE(verify_routes(b, clash, clean_opts()).empty());

        // Negative copper_connected() proof: a single net attempting to bridge F.Cu -> B.Cu using
        // only an L0-L1 blind via at (10000, 5000) MUST NOT be reported connected!
        Board b_short = make_multilayer_board(4);
        const int nS = add_net(b_short, "S");
        add_smd_pad(b_short, nS, "U1", "1", 0, {4000, 5000});
        add_smd_pad(b_short, nS, "U2", "1", 3, {16000, 5000});
        const int s_bl01 = add_via_padstack(b_short, "Blind01", 400, 150, ViaKind::Blind, 0, 1);
        RouteResult rs;
        rs.nets.resize(1);
        rs.nets[0].wires.push_back({0, 200, {{4000, 5000}, {10000, 5000}}});
        rs.nets[0].vias.push_back({s_bl01, {10000, 5000}});
        rs.nets[0].wires.push_back({3, 200, {{10000, 5000}, {16000, 5000}}});
        CHECK_FALSE(krtest::copper_connected(b_short, rs, nS));
    }

    SECTION("6L: disjoint blind/buried/blind vias share XY and inner/outer traces pass cleanly") {
        Board b = make_multilayer_board(6);
        const int nA = add_net(b, "A");  // L0 -> L1 via blind 0..1
        const int nB = add_net(b, "B");  // L2 -> L3 via buried 2..3
        const int nC = add_net(b, "C");  // L4 -> L5 via blind 4..5
        add_smd_pad(b, nA, "U1", "1", 0, {4000, 5000});
        add_smd_pad(b, nA, "U2", "1", 1, {16000, 5000});
        add_smd_pad(b, nB, "U3", "1", 2, {10000, 2000});
        add_smd_pad(b, nB, "U4", "1", 3, {10000, 9000});
        add_smd_pad(b, nC, "U5", "1", 4, {4000, 8000});
        add_smd_pad(b, nC, "U6", "1", 5, {16000, 8000});

        const int bl01 = add_via_padstack(b, "BL01", 350, 150, ViaKind::Blind, 0, 1);
        const int bu23 = add_via_padstack(b, "BU23", 350, 150, ViaKind::Buried, 2, 3);
        const int bl45 = add_via_padstack(b, "BL45", 350, 150, ViaKind::Blind, 4, 5);

        RouteResult r;
        r.nets.resize(3);
        // All three nets place their disjoint-span vias at the exact same XY (10000, 5000)!
        r.nets[0].wires.push_back({0, 200, {{4000, 5000}, {10000, 5000}}});
        r.nets[0].vias.push_back({bl01, {10000, 5000}});
        r.nets[0].wires.push_back({1, 200, {{10000, 5000}, {16000, 5000}}});

        r.nets[1].wires.push_back({2, 200, {{10000, 2000}, {10000, 5000}}});
        r.nets[1].vias.push_back({bu23, {10000, 5000}});
        r.nets[1].wires.push_back({3, 200, {{10000, 5000}, {10000, 9000}}});

        r.nets[2].wires.push_back({4, 200, {{4000, 8000}, {10000, 5000}}});
        r.nets[2].vias.push_back({bl45, {10000, 5000}});
        r.nets[2].wires.push_back({5, 200, {{10000, 5000}, {16000, 8000}}});

        CHECK(verify_routes(b, r, clean_opts()).empty());
        CHECK(krtest::copper_connected(b, r, nA));
        CHECK(krtest::copper_connected(b, r, nB));
        CHECK(krtest::copper_connected(b, r, nC));
    }

    SECTION("10L: blind L0-L1 + buried L2-L4 + trace on L9 pass cleanly with exact connectivity") {
        Board b = make_multilayer_board(10);
        const int nA = add_net(b, "A");
        const int nB = add_net(b, "B");
        add_smd_pad(b, nA, "U1", "1", 0, {3000, 6000});
        add_smd_pad(b, nA, "U2", "1", 4, {17000, 6000});
        add_smd_pad(b, nB, "U3", "1", 9, {10000, 2000});
        add_smd_pad(b, nB, "U4", "1", 9, {10000, 10000});

        const int bl01 = add_via_padstack(b, "BL01", 300, 120, ViaKind::Blind, 0, 1);
        const int bu14 = add_via_padstack(b, "BU14", 350, 150, ViaKind::Buried, 1, 4);

        RouteResult r;
        r.nets.resize(2);
        // Net A steps L0 -> L1 at (9000, 6000), runs on L1 to (10000, 6000), drops L1 -> L4 via buried via.
        r.nets[0].wires.push_back({0, 200, {{3000, 6000}, {9000, 6000}}});
        r.nets[0].vias.push_back({bl01, {9000, 6000}});
        r.nets[0].wires.push_back({1, 200, {{9000, 6000}, {10000, 6000}}});
        r.nets[0].vias.push_back({bu14, {10000, 6000}});
        r.nets[0].wires.push_back({4, 200, {{10000, 6000}, {17000, 6000}}});
        // Net B routes on B.Cu (L9) right under both vias.
        r.nets[1].wires.push_back({9, 200, {{10000, 2000}, {10000, 10000}}});

        CHECK(verify_routes(b, r, clean_opts()).empty());
        CHECK(krtest::copper_connected(b, r, nA));
        CHECK(krtest::copper_connected(b, r, nB));
    }
}

TEST_CASE("overlapping-span vs disjoint-span drill clearance boundary (699/700/701 um, Step R5)",
          "[via_spans][verify]") {
    // Same exact geometry as Step R5: 600 um copper / 300 um drill, hole_to_hole_um = 400 -> 700 um boundary.
    const Vec2 origin{10000, 6000};
    RouterOptions o = clean_opts();
    o.hole_to_hole_um = 400;
    o.clearance_margin_um = 0;

    auto make_board_with_vias = [&](bool with_fixed, ViaKind k0, int f0, int t0, ViaKind k1, int f1, int t1) {
        Board b = make_multilayer_board(4);
        add_net(b, "A");
        const int v0 = add_via_padstack(b, "V0", 600, 300, k0, f0, t0);
        const int v1 = add_via_padstack(b, "V1", 600, 300, k1, f1, t1);
        if (with_fixed) b.fixed_vias.push_back({0, v0, origin});
        return std::tuple<Board, int, int>{std::move(b), v0, v1};
    };

    auto check_dist = [&](const Board& b, int v0, int v1, bool with_fixed, Vec2 delta, bool expect_reject) {
        RouteResult r;
        r.nets.resize(1);
        if (!with_fixed) r.nets[0].vias.push_back({v0, origin});
        r.nets[0].vias.push_back({v1, origin + delta});
        const auto vs = verify_routes(b, r, o);
        if (expect_reject) {
            CHECK(vs.size() == 1);
            CHECK(has_violation(vs, "via holes too close"));
        } else {
            CHECK(vs.empty());
        }
    };

    const double s2 = std::sqrt(2.0);
    const std::vector<std::pair<Vec2, bool>> boundary_cases = {
        {{699, 0}, true},  {{700, 0}, false},  {{701, 0}, false},
        {{0, 699}, true},  {{0, 700}, false},  {{0, 701}, false},
        {{699 / s2, 699 / s2}, true},
        {{700 / s2, 700 / s2}, false},
        {{701 / s2, 701 / s2}, false},
    };

    SECTION("through (L0-L3) vs blind (L0-L1): overlapping span enforces 699/700/701 um") {
        for (bool with_fixed : {false, true}) {
            auto [b, v0, v1] = make_board_with_vias(with_fixed, ViaKind::Through, 0, 3, ViaKind::Blind, 0, 1);
            for (const auto& [delta, reject] : boundary_cases) check_dist(b, v0, v1, with_fixed, delta, reject);
        }
    }

    SECTION("blind (L0-L1) vs buried (L1-L2): single shared layer L1 enforces 699/700/701 um") {
        for (bool with_fixed : {false, true}) {
            auto [b, v0, v1] = make_board_with_vias(with_fixed, ViaKind::Blind, 0, 1, ViaKind::Buried, 1, 2);
            for (const auto& [delta, reject] : boundary_cases) check_dist(b, v0, v1, with_fixed, delta, reject);
        }
    }

    SECTION("disjoint blind (L0-L1) vs blind (L2-L3): permitted at identical XY (0 um) and 699 um") {
        for (bool with_fixed : {false, true}) {
            auto [b, v0, v1] = make_board_with_vias(with_fixed, ViaKind::Blind, 0, 1, ViaKind::Blind, 2, 3);
            for (Vec2 delta : std::vector<Vec2>{{0, 0}, {100, 0}, {699, 0}, {700, 0}, {701, 0}})
                check_dist(b, v0, v1, with_fixed, delta, false);
        }
    }

    SECTION("pad-to-hole clearance enforced for blind via against through-board pad hole") {
        Board b = make_multilayer_board(4);
        add_net(b, "A");
        add_net(b, "B");
        const int bl = add_via_padstack(b, "BL", 400, 300, ViaKind::Blind, 0, 1);
        PadClearance pc;
        pc.uuid = "p1";
        pc.net = 1;
        pc.floor = 100;
        pc.holes.push_back(Shape::circle(origin, 150));  // radius 150 -> hole-to-hole boundary 150 + 150 + 400 = 700
        b.pad_clearances.push_back(pc);

        RouteResult r;
        r.nets.resize(2);
        r.nets[0].vias.push_back({bl, origin + Vec2{699, 0}});
        CHECK(has_violation(verify_routes(b, r, o), "via hole too close to pad hole"));
        r.nets[0].vias[0].pos = origin + Vec2{700, 0};
        CHECK(verify_routes(b, r, o).empty());
    }
}

TEST_CASE("stacked vs staggered micro-via enforcement and stack depth limits", "[via_spans][verify]") {
    Board b = make_multilayer_board(6);
    const int nA = add_net(b, "A");
    const int nB = add_net(b, "B");
    add_smd_pad(b, nA, "U1", "1", 0, {4000, 6000});
    add_smd_pad(b, nA, "U2", "1", 2, {16000, 6000});
    const int u01 = add_via_padstack(b, "U01", 220, 100, ViaKind::Micro, 0, 1);
    const int u12 = add_via_padstack(b, "U12", 220, 100, ViaKind::Micro, 1, 2);
    const int u23 = add_via_padstack(b, "U23", 220, 100, ViaKind::Micro, 2, 3);
    b.via_span_rules.allow_stacked_microvias = true;
    b.via_span_rules.max_stacked_microvias = 2;
    b.via_span_rules.min_stagger_um = 250.0;
    b.via_span_rules.stack_alignment_tol_um = 1.0;

    const Vec2 xy{10000, 6000};
    RouterOptions o = clean_opts();

    SECTION("L0-L1 + L1-L2 stacked micro-vias accepted when aligned and within max_stacked_microvias") {
        RouteResult r;
        r.nets.resize(2);
        r.nets[0].wires.push_back({0, 150, {{4000, 6000}, xy}});
        r.nets[0].vias.push_back({u01, xy});
        r.nets[0].vias.push_back({u12, xy});
        r.nets[0].wires.push_back({2, 150, {xy, {16000, 6000}}});

        CHECK(verify_routes(b, r, o).empty());
        CHECK(validate_via_span_rules(b, r).empty());
        CHECK(krtest::copper_connected(b, r, nA));

        // Slightly within alignment tolerance (0.5 um <= 1.0 um) is still accepted as stacked.
        r.nets[0].vias[1].pos = xy + Vec2{0.5, 0.0};
        CHECK(verify_routes(b, r, o).empty());
    }

    SECTION("off-center micro-via below min_stagger_um is rejected; >= min_stagger_um accepted") {
        // Keep hole_to_hole_um below min_stagger_um so min_stagger_um=250 is the binding tightening floor.
        o.hole_to_hole_um = 100.0;
        RouteResult r;
        r.nets.resize(2);
        r.nets[0].vias.push_back({u01, xy});
        r.nets[0].vias.push_back({u12, xy + Vec2{50, 0}});  // off-center and < 250 um
        CHECK(has_violation(verify_routes(b, r, o), "staggered micro-vias too close"));

        r.nets[0].vias[1].pos = xy + Vec2{249, 0};
        CHECK(has_violation(verify_routes(b, r, o), "staggered micro-vias too close"));

        r.nets[0].vias[1].pos = xy + Vec2{250, 0};
        CHECK(verify_routes(b, r, o).empty());

        r.nets[0].vias[1].pos = xy + Vec2{251, 0};
        CHECK(verify_routes(b, r, o).empty());
    }

    SECTION("3-deep stacked micro-via chain rejected at max_stacked=2, accepted at max_stacked=3") {
        RouteResult r;
        r.nets.resize(2);
        r.nets[0].vias.push_back({u01, xy});
        r.nets[0].vias.push_back({u12, xy});
        r.nets[0].vias.push_back({u23, xy});
        CHECK(has_violation(verify_routes(b, r, o), "exceeds max_stacked_microvias"));
        CHECK(has_issue_code(validate_via_span_rules(b, r), "microvia_stack_depth"));

        b.via_span_rules.max_stacked_microvias = 3;
        CHECK(verify_routes(b, r, o).empty());
    }

    SECTION("stacking forbidden rejects concentric L0-L1 + L1-L2 and enforces stagger against fixed micro-via") {
        o.hole_to_hole_um = 100.0;
        b.via_span_rules.allow_stacked_microvias = false;
        RouteResult r;
        r.nets.resize(2);
        r.nets[0].vias.push_back({u01, xy});
        r.nets[0].vias.push_back({u12, xy});
        CHECK(has_violation(verify_routes(b, r, o), "stacked micro-vias forbidden"));

        // Fixed micro-via L0-L1 + routed micro-via L1-L2:
        Board bf = b;
        bf.fixed_vias.push_back({nA, u01, xy});
        RouteResult rf;
        rf.nets.resize(2);
        rf.nets[0].vias.push_back({u12, xy});
        CHECK(has_violation(verify_routes(bf, rf, o), "stacked micro-vias forbidden"));
        rf.nets[0].vias[0].pos = xy + Vec2{200, 0};
        CHECK(has_violation(verify_routes(bf, rf, o), "staggered micro-vias too close"));
        rf.nets[0].vias[0].pos = xy + Vec2{250, 0};
        CHECK(verify_routes(bf, rf, o).empty());

        // Fixed micro-via with stacking enabled:
        bf.via_span_rules.allow_stacked_microvias = true;
        rf.nets[0].vias[0].pos = xy;
        CHECK(verify_routes(bf, rf, o).empty());
    }

    SECTION("different-net adjacent micro-vias still collide on shared landing layer L1") {
        RouteResult r;
        r.nets.resize(2);
        r.nets[nA].vias.push_back({u01, xy});
        r.nets[nB].vias.push_back({u12, xy});
        CHECK_FALSE(verify_routes(b, r, o).empty());
    }

    SECTION("same-net same-span micro-vias obey ordinary hole-to-hole spacing") {
        RouteResult r;
        r.nets.resize(2);
        r.nets[nA].vias.push_back({u01, xy});
        r.nets[nA].vias.push_back({u01, xy + Vec2{100, 0}});
        CHECK(has_violation(verify_routes(b, r, o), "via holes too close"));
    }
}

TEST_CASE("via-in-pad policy enforces global, per-footprint, per-pad, per-net-class and cap mode",
          "[via_spans][verify]") {
    Board b = make_multilayer_board(4);
    const int nHdi = add_net(b, "SIG_HDI", 150, 150, "HDI");
    const int nPwr = add_net(b, "PWR", 250, 200, "POWER");
    add_smd_pad(b, nHdi, "U1", "A1", 0, {5000, 5000}, 250);
    add_smd_pad(b, nHdi, "U1", "A2", 0, {8000, 5000}, 250);
    add_smd_pad(b, nHdi, "U2", "B1", 0, {11000, 5000}, 250);
    add_smd_pad(b, nPwr, "U3", "C1", 0, {14000, 5000}, 250);
    add_th_pad(b, nHdi, "J1", "1", {17000, 5000}, 350);

    const int u_capped = add_via_padstack(b, "U_CAP", 200, 100, ViaKind::Micro, 0, 1, /*plugged=*/true);
    const int u_bare = add_via_padstack(b, "U_BARE", 200, 100, ViaKind::Micro, 0, 1, /*plugged=*/false);
    const int bl_bot = add_via_padstack(b, "BL_BOT", 250, 120, ViaKind::Blind, 2, 3, /*plugged=*/false);
    RouterOptions o = clean_opts();

    auto test_via_at = [&](const Board& brd, int net, int ps, Vec2 pos) {
        RouteResult r;
        r.nets.resize(brd.nets.size());
        r.nets[static_cast<std::size_t>(net)].vias.push_back({ps, pos});
        return verify_routes(brd, r, o);
    };

    SECTION("default forbidden when policy enforced; opposite-side blind via under SMD pad allowed") {
        b.via_span_rules.via_in_pad.enforce = true;
        CHECK(has_violation(test_via_at(b, nHdi, u_capped, {5000, 5000}), "via-in-pad forbidden"));
        // Opposite-side blind via (L2-L3) beneath F.Cu SMD pad (L0) shares no layer -> legal!
        CHECK(test_via_at(b, nHdi, bl_bot, {5000, 5000}).empty());
    }

    SECTION("per-pad permission and plugged/capped vs bare pad constraint") {
        b.via_span_rules.via_in_pad.allowed_pads = {"U1-A1"};
        b.via_span_rules.via_in_pad.cap_mode = ViaInPadCapMode::RequirePluggedOrCapped;

        CHECK(test_via_at(b, nHdi, u_capped, {5000, 5000}).empty());
        CHECK(has_violation(test_via_at(b, nHdi, u_bare, {5000, 5000}), "bare via-in-pad forbidden"));
        CHECK(has_violation(test_via_at(b, nHdi, u_capped, {8000, 5000}), "via-in-pad forbidden"));

        // Allowing bare vias accepts u_bare on U1-A1.
        b.via_span_rules.via_in_pad.cap_mode = ViaInPadCapMode::Any;
        CHECK(test_via_at(b, nHdi, u_bare, {5000, 5000}).empty());
    }

    SECTION("per-footprint permission with per-pad forbid override") {
        b.via_span_rules.via_in_pad.allowed_footprints = {"U1"};
        b.via_span_rules.via_in_pad.forbidden_pads = {"U1-A2"};

        CHECK(test_via_at(b, nHdi, u_capped, {5000, 5000}).empty());
        CHECK(has_violation(test_via_at(b, nHdi, u_capped, {8000, 5000}), "via-in-pad forbidden"));
        CHECK(has_violation(test_via_at(b, nHdi, u_capped, {11000, 5000}), "via-in-pad forbidden"));
    }

    SECTION("per-net-class permission with per-footprint forbid override") {
        b.via_span_rules.via_in_pad.allowed_net_classes = {"HDI"};
        b.via_span_rules.via_in_pad.forbidden_footprints = {"U2"};

        CHECK(test_via_at(b, nHdi, u_capped, {5000, 5000}).empty());
        CHECK(has_violation(test_via_at(b, nHdi, u_capped, {11000, 5000}), "via-in-pad forbidden"));
        CHECK(has_violation(test_via_at(b, nPwr, u_capped, {14000, 5000}), "via-in-pad forbidden"));
    }

    SECTION("global permission with per-net-class forbid and through-hole pad guard") {
        b.via_span_rules.via_in_pad.allow_global = true;
        b.via_span_rules.via_in_pad.forbidden_net_classes = {"POWER"};

        CHECK(test_via_at(b, nHdi, u_capped, {5000, 5000}).empty());
        CHECK(has_violation(test_via_at(b, nPwr, u_capped, {14000, 5000}), "via-in-pad forbidden"));
        // Through-hole pad still forbidden by default even under global allow.
        CHECK(has_violation(test_via_at(b, nHdi, u_capped, {17000, 5000}), "through-hole pad"));

        b.via_span_rules.via_in_pad.allow_through_hole_pad = true;
        CHECK(test_via_at(b, nHdi, u_capped, {17000, 5000}).empty());
    }
}

TEST_CASE("backdrill, max stub-span, and drill-pair validation rules", "[via_spans][verify]") {
    SECTION("10L backdrill and max_stub_layers / max_stub_um enforcement") {
        Board b = make_multilayer_board(10);
        const int nSig = add_net(b, "HS_CLK", 150, 150, "HS");
        add_smd_pad(b, nSig, "U1", "1", 0, {4000, 6000});
        add_smd_pad(b, nSig, "U2", "1", 1, {16000, 6000});
        const int th = add_via_padstack(b, "TH", 500, 250, ViaKind::Through, 0, 9);
        const int th_bd = add_via_padstack(b, "TH_BD", 500, 250, ViaKind::Through, 0, 9, false, 3, 9);

        b.via_span_rules.max_stub_layers = 2;
        b.via_span_rules.backdrill_allowed = true;
        b.via_span_rules.dielectric_thickness_um = 150.0;
        b.via_span_rules.max_stub_um = 200.0;

        RouteResult r;
        r.nets.resize(1);
        r.nets[0].wires.push_back({0, 150, {{4000, 6000}, {10000, 6000}}});
        r.nets[0].vias.push_back({th, {10000, 6000}});  // stub = 9 - 1 = 8 layers > 2
        r.nets[0].wires.push_back({1, 150, {{10000, 6000}, {16000, 6000}}});

        auto vs = verify_routes(b, r, clean_opts());
        CHECK(has_violation(vs, "exceeds max_stub_layers"));
        CHECK(has_violation(vs, "exceeds max_stub_um"));

        // Backdrilled from layer 3..9 leaves effective barrel 0..2 -> stub = 1 layer (150 um <= 200 um).
        r.nets[0].vias[0].padstack = th_bd;
        CHECK(effective_via_span(b, b.vias[static_cast<std::size_t>(th_bd)]) == LayerSpan{0, 2});
        CHECK(verify_routes(b, r, clean_opts()).empty());
        CHECK(krtest::copper_connected(b, r, nSig));

        // Top-side backdrill effective span helper check too.
        ViaPadstack top_bd = b.vias[static_cast<std::size_t>(th)];
        top_bd.backdrill_from = 0;
        top_bd.backdrill_to = 5;
        CHECK(effective_via_span(top_bd, 10) == LayerSpan{6, 9});

        // Backdrill cutting active signal layer L1 must be rejected.
        b.vias[static_cast<std::size_t>(th_bd)].backdrill_from = 1;
        b.vias[static_cast<std::size_t>(th_bd)].backdrill_to = 9;
        CHECK(has_violation(verify_routes(b, r, clean_opts()), "backdrill removes a layer"));

        // Backdrill when forbidden must be rejected.
        b.via_span_rules.backdrill_allowed = false;
        b.vias[static_cast<std::size_t>(th_bd)].backdrill_from = 3;
        CHECK(has_issue_code(validate_via_span_rules(b), "backdrill_forbidden"));
    }

    SECTION("invalid drill-pair rules, forbidden layer jumps, and size floors") {
        Board b = make_multilayer_board(4);
        const int nA = add_net(b, "A", 150, 150, "HDI");
        const int ok_bl = add_via_padstack(b, "BL01", 350, 150, ViaKind::Blind, 0, 1);
        const int small_bl = add_via_padstack(b, "BL01_SMALL", 250, 100, ViaKind::Blind, 0, 1);
        const int unallowed_bu = add_via_padstack(b, "BU12", 350, 150, ViaKind::Buried, 1, 2);

        DrillPairRule rule_bl;
        rule_bl.kind = ViaKind::Blind;
        rule_bl.layer_from = 0;
        rule_bl.layer_to = 1;
        rule_bl.min_diameter_um = 300;
        rule_bl.min_drill_um = 120;
        rule_bl.net_class = "HDI";
        b.via_span_rules.drill_pairs = {rule_bl};
        b.via_span_rules.enforce_drill_pairs = true;

        RouteResult r;
        r.nets.resize(1);
        r.nets[nA].vias.push_back({ok_bl, {10000, 6000}});
        CHECK(verify_routes(b, r, clean_opts()).empty());

        r.nets[nA].vias[0].padstack = small_bl;
        auto vs_small = verify_routes(b, r, clean_opts());
        CHECK(has_violation(vs_small, "diameter"));
        CHECK(has_violation(vs_small, "drill"));

        r.nets[nA].vias[0].padstack = unallowed_bu;
        CHECK(has_violation(verify_routes(b, r, clean_opts()), "not in allowed drill-pair rules"));

        // Invalid DrillPairRule configurations and bad backdrill spans.
        Board bad = make_multilayer_board(4);
        DrillPairRule r_bad_micro;
        r_bad_micro.kind = ViaKind::Micro;
        r_bad_micro.layer_from = 0;
        r_bad_micro.layer_to = 2;
        r_bad_micro.max_microvia_span = 1;
        r_bad_micro.max_stacked_microvias = -1;
        r_bad_micro.min_stagger_um = -10.0;
        r_bad_micro.max_stub_layers = -2;
        r_bad_micro.max_stub_um = -5.0;
        r_bad_micro.min_diameter_um = 100;
        r_bad_micro.min_drill_um = 150;

        DrillPairRule r_zero_micro;
        r_zero_micro.kind = ViaKind::Micro;
        r_zero_micro.max_microvia_span = 0;

        DrillPairRule r_bad_len;
        r_bad_len.kind = ViaKind::Through;
        r_bad_len.min_diameter_um = -5.0;

        bad.via_span_rules.drill_pairs = {r_bad_micro, r_zero_micro, r_bad_len};
        bad.via_span_rules.backdrill_allowed = true;
        add_via_padstack(bad, "BD_HALF", 500, 250, ViaKind::Through, 0, 3, false, 2, -1);
        add_via_padstack(bad, "BD_MID", 500, 250, ViaKind::Through, 0, 3, false, 1, 2);
        add_via_padstack(bad, "BD_ALL", 500, 250, ViaKind::Through, 0, 3, false, 0, 3);
        add_via_padstack(bad, "BD_OOB", 500, 250, ViaKind::Blind, 0, 1, false, 2, 3);

        const auto issues = validate_via_span_rules(bad);
        CHECK(has_issue_code(issues, "forbidden_layer_jump"));
        CHECK(has_issue_code(issues, "invalid_rule"));
        CHECK(has_issue_code(issues, "invalid_backdrill"));
    }
}

TEST_CASE("The verifier checks each kept fixed via once", "[via_spans][verify][item574]") {
    Board b = make_multilayer_board(4);
    const int net = add_net(b, "SIG");
    const Vec2 xy{10000, 6000};
    const int u01 = add_via_padstack(b, "U01", 220, 100, ViaKind::Micro, 0, 1);
    const int u12 = add_via_padstack(b, "U12", 220, 100, ViaKind::Micro, 1, 2);
    const int u23 = add_via_padstack(b, "U23", 220, 100, ViaKind::Micro, 2, 3);
    b.fixed_vias = {{net, u23, {4000, 6000}}, {net, u01, xy}, {net, u12, xy}};
    RouteResult r;
    r.nets.resize(1);
    r.fixed_via_removed = {1, 0, 0};

    SECTION("The first kept via completes a three-via stack") {
        r.nets[net].vias.push_back({u23, xy});
        CHECK(has_issue_code(validate_via_span_rules(b, r), "microvia_stack_depth"));
        CHECK(has_violation(verify_routes(b, r, clean_opts()), "exceeds max_stacked_microvias"));
        r.fixed_via_removed[1] = 1;
        CHECK(validate_via_span_rules(b, r).empty());
        CHECK(verify_routes(b, r, clean_opts()).empty());
    }

    SECTION("Only the fixed via enters the pad") {
        add_smd_pad(b, net, "U1", "1", 0, xy);
        b.via_span_rules.via_in_pad.enforce = true;
        const auto issues = verify_routes(b, r, clean_opts());
        REQUIRE(issues.size() == 1);
        CHECK(has_violation(issues, "via-in-pad forbidden"));
        r.fixed_via_removed[1] = 1;
        r.nets[net].vias.push_back({u01, xy});
        CHECK(verify_routes(b, r, clean_opts()).size() == 1);
    }

    SECTION("All fixed and routed pairs use the same stack and hole limits") {
        for (int fixed = 2; fixed >= 0; --fixed) {
            CAPTURE(fixed);
            b.fixed_vias.resize(1);
            r.nets[net].vias.clear();
            auto place = [&](int count, int ps, Vec2 p) {
                if (count <= fixed) b.fixed_vias.push_back({net, ps, p});
                else r.nets[net].vias.push_back({ps, p});
            };
            b.via_span_rules.allow_stacked_microvias = false;
            place(1, u01, xy);
            place(2, u12, xy);
            const auto issues = verify_routes(b, r, clean_opts());
            REQUIRE(issues.size() == 1);
            CHECK(has_violation(issues, "stacked micro-vias forbidden"));
            auto& pos = fixed == 2 ? b.fixed_vias.back().pos : r.nets[net].vias.back().pos;
            pos.x += 349;
            CHECK(has_violation(verify_routes(b, r, clean_opts()), "staggered micro-vias too close"));
            pos.x += 1;
            CHECK(verify_routes(b, r, clean_opts()).empty());
        }
    }

    SECTION("A class limit reaches across spatial index cells") {
        DrillPairRule rule;
        rule.kind = ViaKind::Micro;
        rule.layer_from = 0;
        rule.layer_to = 1;
        rule.net_class = "Default";
        rule.min_stagger_um = 4200;
        b.via_span_rules.drill_pairs = {rule};
        b.fixed_vias.back().pos.x += 4199;
        CHECK(has_issue_code(validate_via_span_rules(b, r), "microvia_stagger"));
        b.fixed_vias.back().pos.x += 1;
        CHECK(validate_via_span_rules(b, r).empty());
    }

    SECTION("The two vias share the only contact on L1") {
        b.via_span_rules.max_stub_layers = 0;
        add_smd_pad(b, net, "U1", "1", 0, {4000, 6000});
        add_smd_pad(b, net, "U2", "1", 2, {16000, 6000});
        r.nets[net].wires = {{0, 200, {{4000, 6000}, xy}}, {2, 200, {xy, {16000, 6000}}}};
        CHECK(krtest::copper_connected(b, r, net, true));
        CHECK(verify_routes(b, r, clean_opts()).empty());
        r.fixed_via_removed.back() = 1;
        CHECK(has_issue_code(validate_via_span_rules(b, r), "stub_span"));
        r.nets[net].vias.push_back({u12, xy});
        CHECK(validate_via_span_rules(b, r).empty());
        CHECK(verify_routes(b, r, clean_opts()).empty());
        CHECK(krtest::copper_connected(b, r, net, true));
    }
}

TEST_CASE("Drill-pair limits apply to all classes of a net", "[via_spans][verify][item574]") {
    Board b = make_multilayer_board(4);
    const int net = add_net(b, "CLK", 150, 150, "HDI,HS");
    const int ps = add_via_padstack(b, "TH", 300, 100, ViaKind::Through, 0, 3);
    b.fixed_vias.push_back({net, ps, {10000, 6000}});
    DrillPairRule global, hdi, hs;
    global.min_diameter_um = 350;
    hdi.net_class = "HDI";
    hdi.min_diameter_um = 250;
    hs.net_class = "HS";
    hs.min_drill_um = 125;
    auto& rules = b.via_span_rules;
    rules.drill_pairs = {global, hdi, hs};
    for (int i = 0; i < 2; ++i) {
        const auto issues = validate_via_span_rules(b);
        CHECK(has_issue_code(issues, "via_diameter_too_small"));
        CHECK(has_issue_code(issues, "via_drill_too_small"));
        std::reverse(rules.drill_pairs.begin(), rules.drill_pairs.end());
    }
    b.vias[ps].diameter = 350;
    b.vias[ps].drill = 0;
    CHECK(has_issue_code(validate_via_span_rules(b), "via_drill_too_small"));
    CHECK(has_violation(verify_routes(b, {}, clean_opts()), "drill diameter is unknown"));
    b.vias[ps].drill = 125;
    CHECK(validate_via_span_rules(b).empty());

    SECTION("Both physical limits require a positive finite dielectric thickness") {
        for (bool pair : {false, true}) {
            rules.max_stub_um = pair ? -1 : 0;
            rules.drill_pairs.back().max_stub_um = pair ? 0 : -1;
            for (double t : {0.0, -1.0, std::numeric_limits<double>::infinity(),
                             std::numeric_limits<double>::quiet_NaN()}) {
                rules.dielectric_thickness_um = t;
                CHECK(has_issue_code(validate_via_span_rules(b), "invalid_rule"));
                CHECK(has_violation(verify_routes(b, {}, clean_opts()), "dielectric_thickness_um"));
            }
            rules.dielectric_thickness_um = 100;
            CHECK(validate_via_span_rules(b).empty());
        }
    }

    SECTION("A class cannot increase a global stub limit") {
        rules.drill_pairs.front().max_stub_layers = 1;
        rules.drill_pairs.back().max_stub_layers = 3;
        b.fixed_wires.push_back({net, 0, 150, {{10000, 6000}}});
        CHECK(has_issue_code(validate_via_span_rules(b), "stub_span"));
    }
}

TEST_CASE("A fixed via inherits the backdrill after a span override", "[via_spans][verify][item574]") {
    Board b = make_multilayer_board(6);
    const int net = add_net(b, "CLK", 150, 150, "HS");
    const int other = add_net(b, "OTHER");
    const Vec2 xy{10000, 6000};
    const int ps = add_via_padstack(b, "BD", 800, 200, ViaKind::Through, 0, 5, false, 2, 5);
    DrillPairRule rule;
    rule.net_class = "HS";
    rule.backdrill_allowed = true;
    b.via_span_rules.drill_pairs = {rule};
    b.fixed_vias.push_back({net, ps, xy});
    auto& v = b.fixed_vias.front();
    RouteResult r;
    r.nets.resize(2);
    CHECK_FALSE(via_touches_layer(b, v, 5));
    v.layer_from = 0;
    v.layer_to = 5;
    CHECK(resolve_via_span(b, v) == LayerSpan{0, 5});
    CHECK(effective_via_span(b, v) == LayerSpan{0, 1});
    CHECK(via_touches_layer(b, v, 1));
    CHECK_FALSE(via_touches_layer(b, v, 2));
    CHECK(validate_via_span_rules(b).empty());
    CHECK(validate_via_span_rules(b, r).empty());

    SECTION("Only a net in the specified class can use the backdrill") {
        v.net = other;
        CHECK(has_issue_code(validate_via_span_rules(b), "backdrill_forbidden"));
        CHECK(has_violation(verify_routes(b, r, clean_opts()), "backdrill declared"));
        v.kind = ViaKind::Blind;
        v.layer_to = 4;
        b.via_span_rules.backdrill_allowed = true;
        CHECK(has_issue_code(validate_via_span_rules(b, r), "invalid_backdrill"));
    }

    SECTION("Only kept wire parts can form a connection on a removed layer") {
        b.fixed_wires = {{net, 5, 150, {xy, {16000, 6000}}}, {net, 0, 150, {{4000, 6000}, xy}}};
        CHECK(has_issue_code(validate_via_span_rules(b, r), "backdrill_cuts_copper"));
        r.fixed_wire_removed = {1, 0};
        r.fixed_wire_kept_parts = {{0, {net, 5, 150, {{14000, 6000}, {16000, 6000}}}}};
        CHECK(validate_via_span_rules(b, r).empty());
        CHECK(verify_routes(b, r, clean_opts()).empty());
        r.fixed_wire_kept_parts.front().second.pts.front() = xy;
        CHECK(has_issue_code(validate_via_span_rules(b, r), "backdrill_cuts_copper"));
        CHECK(has_violation(verify_routes(b, r, clean_opts()), "backdrill removes a layer"));
    }

    SECTION("A removed layer has no annular copper and no mask claim") {
        b.keepouts.push_back({Keepout::Kind::Mask, 5, Shape::rect(9700, 5600, 10300, 6600),
                              50.0, -1, "bottom", 50.0, true});
        r.nets[other].wires.push_back({5, 100, {{9000, 6400}, {11000, 6400}}});
        CHECK(verify_routes(b, r, clean_opts()).empty());
        r.nets[other].wires.front().layer = 1;
        CHECK(has_violation(verify_routes(b, r, clean_opts()), "clearance"));
    }

    SECTION("A wire on a removed layer cannot connect to the fixed via") {
        add_smd_pad(b, net, "U1", "1", 0, {4000, 6000});
        add_smd_pad(b, net, "U2", "1", 5, {16000, 6000});
        b.fixed_wires = {{net, 5, 150, {{10001, 6000}, {16000, 6000}}}, {net, 0, 150, {{4000, 6000}, xy}}};
        CHECK_FALSE(krtest::copper_connected(b, r, net, true));
        detail::ExistingNormalizeOptions opt;
        opt.snap_tolerance_um = 2;
        detail::normalize_existing_copper(b, opt);
        CHECK(b.fixed_wires.front().pts.front().x == 10001);
    }
}

TEST_CASE("The hole diameter changes only on backdrilled layers", "[via_spans][verify][item574]") {
    Board b = make_multilayer_board(6);
    const int net = add_net(b, "SIG");
    const int other = add_net(b, "OTHER");
    const Vec2 xy{10000, 6000};
    const int bd = add_via_padstack(b, "BD", 350, 200, ViaKind::Through, 0, 5, false, 4, 5);
    const int top = add_via_padstack(b, "TOP", 300, 200, ViaKind::Blind, 0, 1);
    const int bot = add_via_padstack(b, "BOT", 300, 200, ViaKind::Blind, 4, 5);
    b.vias[bd].backdrill_diameter = 500;
    b.via_span_rules.backdrill_allowed = true;
    RouteResult r;
    r.nets.resize(2);
    r.nets[net].vias.push_back({bd, xy});

    SECTION("The hole pitch is 450 um at the top and 600 um at the bottom") {
        r.nets[net].vias.push_back({top, xy + Vec2{500, 0}});
        CHECK(verify_routes(b, r, clean_opts()).empty());
        r.nets[net].vias.back().padstack = bot;
        CHECK(has_violation(verify_routes(b, r, clean_opts()), "via holes too close"));
        r.nets[net].vias.back().pos.x += 100;
        CHECK(verify_routes(b, r, clean_opts()).empty());
        b.fixed_vias.push_back({net, bd, xy, ViaKind::Through, 0, 5});
        r.nets[net].vias.erase(r.nets[net].vias.begin());
        CHECK(verify_routes(b, r, clean_opts()).empty());
        r.nets[net].vias.front().pos.x -= 1;
        CHECK(has_violation(verify_routes(b, r, clean_opts()), "via holes too close"));
        r.nets[net].vias.front().padstack = top;
        CHECK(verify_routes(b, r, clean_opts()).empty());
    }

    SECTION("Two opposite backdrills share no enlarged layer") {
        const int opposite = add_via_padstack(b, "OPP", 350, 200, ViaKind::Through, 0, 5, false, 0, 1);
        b.vias[opposite].backdrill_diameter = 500;
        r.nets[net].vias.push_back({opposite, xy + Vec2{600, 0}});
        CHECK(verify_routes(b, r, clean_opts()).empty());
        r.nets[net].vias.back().padstack = bd;
        CHECK(has_violation(verify_routes(b, r, clean_opts()), "via holes too close"));
    }

    SECTION("The tool needs clearance from routed and fixed copper") {
        r.nets[other].wires.push_back({5, 100, {{9000, 6499}, {11000, 6499}}});
        CHECK(has_violation(verify_routes(b, r, clean_opts()), "via hole too close to copper"));
        r.nets[other].wires.clear();
        b.fixed_wires.push_back({other, 5, 100, {{9000, 6499}, {11000, 6499}}});
        CHECK(has_violation(verify_routes(b, r, clean_opts()), "via hole too close to copper"));
        b.fixed_wires.clear();
        r.nets[other].arcs.push_back({5, 100, {9000, 7499}, {10000, 6499}, {11000, 7499}});
        CHECK(has_violation(verify_routes(b, r, clean_opts()), "via hole too close to arc"));
    }

    SECTION("The backdrill needs a known diameter at least as large as the drill") {
        for (double diameter : {0.0, 199.0, std::numeric_limits<double>::infinity()}) {
            b.vias[bd].backdrill_diameter = diameter;
            CHECK(has_issue_code(validate_via_span_rules(b), "invalid_backdrill"));
            CHECK(has_violation(verify_routes(b, r, clean_opts()), "backdrill diameter"));
        }
    }
}

TEST_CASE("span-aware verifier respects keepouts, cutouts, mask claims, and through-via fast path",
          "[via_spans][verify]") {
    Board b = make_multilayer_board(4);
    const int nA = add_net(b, "A");
    const int nB = add_net(b, "B");
    const int bl01 = add_via_padstack(b, "BL01", 400, 150, ViaKind::Blind, 0, 1);
    const int bu12 = add_via_padstack(b, "BU12", 400, 150, ViaKind::Buried, 1, 2);

    // Keepouts on L3 (B.Cu) must not block an L0-L1 blind via, while L1 keepout must block it.
    b.keepouts.push_back({Keepout::Kind::All, 3, Shape::rect(9000, 5000, 11000, 7000), -1.0, -1, "bot_ko"});
    b.keepouts.push_back({Keepout::Kind::Via, 3, Shape::rect(9000, 5000, 11000, 7000), -1.0, -1, "bot_vko"});
    b.keepouts.push_back({Keepout::Kind::Wire, 0, Shape::rect(9000, 5000, 11000, 7000), -1.0, -1, "top_wko"});
    b.keepouts.push_back({Keepout::Kind::Mask, 0, Shape::rect(4000, 4000, 5000, 5000), 50.0, -1, "top_mask", 50.0, true});
    b.cutouts.push_back(Shape::rect(17000, 9000, 18500, 10500));

    RouteResult r;
    r.nets.resize(2);
    // Blind L0-L1 via at (10000, 6000): passes L3 All/Via keepouts and L0 WireKeepout cleanly!
    r.nets[nA].vias.push_back({bl01, {10000, 6000}});
    // Buried L1-L2 via at (4500, 4500) under F.Mask claimable aperture (L0): does NOT claim it!
    r.nets[nB].vias.push_back({bu12, {4500, 4500}});
    // Only the wire on L0 touches the mask aperture.
    r.nets[nA].wires.push_back({0, 200, {{4200, 4500}, {4800, 4500}}});
    CHECK(verify_routes(b, r, clean_opts()).empty());

    // Now if Net B uses a blind L0-L1 via touching the L0 mask aperture too, both nets contest it!
    r.nets[nB].vias[0] = {bl01, {4500, 4500}};
    CHECK(has_violation(verify_routes(b, r, clean_opts()), "solder-mask aperture"));

    // Wire in WireKeepout on L0 violates.
    RouteResult r_wko;
    r_wko.nets.resize(2);
    r_wko.nets[nA].wires.push_back({0, 200, {{9500, 6000}, {10500, 6000}}});
    CHECK_FALSE(verify_routes(b, r_wko, clean_opts()).empty());

    // Via outside board outline violates; invalid padstack index violates.
    RouteResult r_oob;
    r_oob.nets.resize(2);
    r_oob.nets[nA].vias.push_back({bl01, {25000, 6000}});
    r_oob.nets[nA].vias.push_back({99, {10000, 6000}});
    auto vs_oob = verify_routes(b, r_oob, clean_opts());
    CHECK(has_violation(vs_oob, "outside board outline"));
    CHECK(has_violation(vs_oob, "invalid via padstack"));

    // Through-via-only fast path check: board with only default through via stays fast-path clean.
    Board fast = make_multilayer_board(4);
    add_net(fast, "N1");
    const int th = add_via_padstack(fast, "TH", 600, 300, ViaKind::Through, -1, -1);
    CHECK(is_through_only_board(fast));
    RouteResult rf;
    rf.nets.resize(1);
    rf.nets[0].vias.push_back({th, {10000, 6000}});
    CHECK(verify_routes(fast, rf, clean_opts()).empty());
}

TEST_CASE("span-aware edge cases: DrillPairRule micro limits, static obstacles, fixed copper, and overlaps",
          "[via_spans][verify]") {
    Board b = make_multilayer_board(4);
    const int nA = add_net(b, "A");
    const int nB = add_net(b, "B");
    const int bl01 = add_via_padstack(b, "BL01", 400, 150, ViaKind::Blind, 0, 1);
    const int u01 = add_via_padstack(b, "U01", 200, 100, ViaKind::Micro, 0, 1);
    const int u12 = add_via_padstack(b, "U12", 200, 100, ViaKind::Micro, 1, 2);
    const int u23 = add_via_padstack(b, "U23", 200, 100, ViaKind::Micro, 2, 3);
    RouterOptions o = clean_opts();

    SECTION("DrillPairRule micro-via stack/stagger overrides and board-only FixedVia validation") {
        DrillPairRule d01, d12, d23;
        d01.kind = d12.kind = d23.kind = ViaKind::Micro;
        d01.layer_from = 0; d01.layer_to = 1;
        d12.layer_from = 1; d12.layer_to = 2;
        d23.layer_from = 2; d23.layer_to = 3;
        d01.max_stacked_microvias = d12.max_stacked_microvias = d23.max_stacked_microvias = 2;
        d01.min_stagger_um = d12.min_stagger_um = 260.0;
        b.via_span_rules.drill_pairs = {d01, d12, d23};
        b.via_span_rules.max_stacked_microvias = 3;  // rule tightens to 2

        // Board-only FixedVia validation catches 3-deep stack tightened by DrillPairRule.
        b.fixed_vias.push_back({nA, u01, {10000, 6000}});
        b.fixed_vias.push_back({nA, u12, {10000, 6000}});
        b.fixed_vias.push_back({nA, u23, {10000, 6000}});
        CHECK(has_issue_code(validate_via_span_rules(b), "microvia_stack_depth"));

        // Routed pair staggered below DrillPairRule's 260 um floor is rejected, >= 260 accepted.
        o.hole_to_hole_um = 100.0;
        b.fixed_vias.clear();
        RouteResult r;
        r.nets.resize(2);
        r.nets[nA].vias.push_back({u01, {10000, 6000}});
        r.nets[nA].vias.push_back({u12, {10255, 6000}});
        CHECK(has_violation(verify_routes(b, r, o), "staggered micro-vias too close"));
        r.nets[nA].vias[1].pos = {10260, 6000};
        CHECK(verify_routes(b, r, o).empty());
    }

    SECTION("static keepouts, mask keepouts, edge, fixed wires, pad_clearances, and hole-to-copper") {
        // Explicit multi-layer pad built from two distinct LayerShapes (L0 and L3).
        Pad two_layer_pad;
        two_layer_pad.ref = "P1";
        two_layer_pad.pin = "1";
        two_layer_pad.net = nA;
        two_layer_pad.pos = {5000, 6000};
        two_layer_pad.copper.push_back({0, Shape::circle({5000, 6000}, 300)});
        two_layer_pad.copper.push_back({3, Shape::circle({5000, 6000}, 300)});
        b.pads.push_back(two_layer_pad);
        b.nets[nA].pads.push_back(0);

        b.fixed_wires.push_back({nB, 3, 200, {{10000, 3000}, {10000, 9000}}});
        b.fixed_wires.push_back({nA, 1, 200, {{10000, 6000}}});  // single-point fixed wire
        b.keepouts.push_back({Keepout::Kind::All, 0, Shape::rect(2000, 2000, 3000, 3000), -1.0, -1, "all_ko"});
        b.keepouts.push_back({Keepout::Kind::Via, 1, Shape::rect(14000, 2000, 15000, 3000), -1.0, -1, "via_ko"});
        b.keepouts.push_back({Keepout::Kind::Mask, 0, Shape::rect(16000, 2000, 17000, 3000), 60.0, nB, "mask_ko", 80.0, false});
        b.keepouts.push_back({Keepout::Kind::All, 0, Shape::rect(12000, 8000, 13000, 9000), -1.0, nB, "net_ko"});

        PadClearance pc;
        pc.uuid = "pc1";
        pc.net = nB;
        pc.floor = 100;
        pc.copper.push_back({0, Shape::rect(7000, 8000, 8000, 9000)});
        b.pad_clearances.push_back(pc);

        // Blind L0-L1 via at (10000, 6000) clears L3 FixedWire; single-point routed wire on L0 also legal.
        RouteResult r;
        r.nets.resize(2);
        r.nets[nA].vias.push_back({bl01, {10000, 6000}});
        r.nets[nA].wires.push_back({0, 200, {{10000, 6000}}});
        CHECK(verify_routes(b, r, o).empty());

        // Trigger Edge, All-keepout, ViaKeepout, MaskKeepout, through-hole pad, and hole-to-copper violations.
        RouteResult bad;
        bad.nets.resize(2);
        bad.nets[nA].vias.push_back({bl01, {100, 6000}});     // too close to board edge
        bad.nets[nA].vias.push_back({bl01, {2500, 2500}});    // inside L0 All keepout
        bad.nets[nA].vias.push_back({bl01, {14500, 2500}});   // inside L1 ViaKeepout
        bad.nets[nA].vias.push_back({bl01, {16500, 2500}});   // inside L0 MaskKeepout owned by nB
        bad.nets[nA].vias.push_back({bl01, {5000, 6000}});    // drilled into same-net multilayer pad
        // Hole-to-copper violation: copper clears (annular r=200 + clearance=150 = 350 < 380),
        // but hole_clearance_um = 400 -> drill/2 + 400 = 475 > 380!
        RouterOptions o_hole = o;
        o_hole.hole_clearance_um = 400;
        bad.nets[nA].vias.push_back({bl01, {7500, 9380}});    // 380 um from pc1 top edge (y=9000)
        auto vs = verify_routes(b, bad, o_hole);
        CHECK(has_violation(vs, "clearance"));
        CHECK(has_violation(vs, "through-hole pad"));
        CHECK(has_violation(vs, "via hole too close to copper"));

        // Same-net overlapping vias (drill == 0 bypasses hole-to-hole and hits copper overlap):
        Board ov = make_multilayer_board(4);
        add_net(ov, "A");
        const int nd = add_via_padstack(ov, "ND", 400, 0, ViaKind::Blind, 0, 1);
        ov.fixed_vias.push_back({0, nd, {8000, 6000}});
        RouteResult rov;
        rov.nets.resize(1);
        rov.nets[0].vias.push_back({nd, {8100, 6000}});  // overlaps fixed via
        rov.nets[0].vias.push_back({nd, {12000, 6000}});
        rov.nets[0].vias.push_back({nd, {12100, 6000}});  // overlaps routed via
        auto vov = verify_routes(ov, rov, o);
        CHECK(vov.size() == 2);
        CHECK(has_violation(vov, "overlapping vias"));

        // Routed via with forbidden backdrill and out-of-range span reported via verify_routes.
        Board bd = make_multilayer_board(4);
        add_net(bd, "A");
        const int bad_bd = add_via_padstack(bd, "BAD_BD", 500, 250, ViaKind::Through, 0, 3, false, 2, 3);
        const int bad_sp = add_via_padstack(bd, "BAD_SP", 400, 150, ViaKind::Blind, 0, 9);
        RouteResult rbd;
        rbd.nets.resize(1);
        rbd.nets[0].vias.push_back({bad_bd, {6000, 6000}});
        rbd.nets[0].vias.push_back({bad_sp, {12000, 6000}});
        auto vbd = verify_routes(bd, rbd, o);
        CHECK(has_violation(vbd, "backdrilling is not allowed"));
        CHECK(has_violation(vbd, "out of range"));

        // Backdrill + stub check with pad & single-point fixed wire connected to a through via.
        Board st = make_multilayer_board(6);
        add_net(st, "A");
        add_th_pad(st, 0, "J1", "1", {6000, 6000}, 300);
        add_smd_pad(st, 0, "U1", "1", 0, {10000, 6000}, 300);
        st.fixed_wires.push_back({0, 1, 200, {{10000, 6000}}});
        const int th6 = add_via_padstack(st, "TH6", 500, 250, ViaKind::Through, 0, 5);
        st.via_span_rules.max_stub_layers = 1;
        RouteResult rst;
        rst.nets.resize(1);
        rst.nets[0].vias.push_back({th6, {10000, 6000}});  // connects L0 pad & L1 fixed wire -> stub 4 > 1
        CHECK(has_violation(verify_routes(st, rst, o), "exceeds max_stub_layers"));
    }
}

namespace {

int run_hidden_command(const std::string& cmd) {
#ifdef _WIN32
    STARTUPINFOA si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    std::string mutable_cmd = cmd;
    if (!CreateProcessA(nullptr, mutable_cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si,
                        &pi)) {
        return -1;
    }
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return static_cast<int>(code);
#else
    return std::system(cmd.c_str());
#endif
}

std::string find_kicad_cli() {
    namespace fs = std::filesystem;
    const char* cands[] = {
#ifdef _WIN32
        "C:/Program Files/KiCad/10.0/bin/kicad-cli.exe",
        "C:/Program Files/KiCad/bin/kicad-cli.exe",
#else
#ifdef __APPLE__
        "/Applications/KiCad/KiCad.app/Contents/MacOS/kicad-cli",
#endif
        "/usr/bin/kicad-cli",
        "/usr/local/bin/kicad-cli",
#endif
    };
    for (const char* p : cands) {
        std::error_code ec;
        if (fs::exists(p, ec)) return p;
    }
    return {};
}

bool require_live_kicad() {
#ifdef _WIN32
    char buf[16]{};
    const DWORD n = GetEnvironmentVariableA("KR_REQUIRE_LIVE", buf, static_cast<DWORD>(sizeof(buf)));
    return n > 0 && buf[0] == '1';
#else
    const char* v = std::getenv("KR_REQUIRE_LIVE");
    return v != nullptr && v[0] == '1';
#endif
}

Board make_blind_above_bottom_board(bool use_microvia) {
    Board b = make_multilayer_board(4);
    const int nSig = add_net(b, "SIG_TOP", 200, 150);
    const int nBot = add_net(b, "BOT_BLK", 200, 150);
    add_smd_pad(b, nSig, "U1", "1", 0, {3000, 6000}, 300);   // F.Cu
    add_smd_pad(b, nSig, "U2", "1", 1, {17000, 6000}, 300);  // In1.Cu

    // Foreign copper wall on F.Cu across the board middle, and full-board obstacle on B.Cu so
    // no through-via can be placed anywhere on the board.
    b.keepouts.push_back({Keepout::Kind::All, 0, Shape::rect(9500, 0, 10500, 12000)});
    b.fixed_wires.push_back({nBot, 3, 11000, {{0, 6000}, {20000, 6000}}});
    b.keepouts.push_back({Keepout::Kind::All, 3, Shape::rect(0, 0, 20000, 12000)});

    const int th = add_via_padstack(b, "TH_0_3", 500, 250, ViaKind::Through, 0, 3);
    add_via_padstack(b, use_microvia ? "UV_0_1" : "BL_0_1", use_microvia ? 250 : 400, use_microvia ? 100 : 180,
                     use_microvia ? ViaKind::Micro : ViaKind::Blind, 0, 1);
    b.nets[static_cast<std::size_t>(nSig)].via = th;
    b.nets[static_cast<std::size_t>(nBot)].via = th;
    return b;
}

}  // namespace

TEST_CASE("4-layer blind and micro-via routing succeeds above foreign B.Cu copper", "[via_spans][router]") {
    for (bool use_micro : {false, true}) {
        DYNAMIC_SECTION((use_micro ? "micro-via F.Cu-In1.Cu above B.Cu obstacle"
                                   : "blind via F.Cu-In1.Cu above B.Cu obstacle")) {
            Board b = make_blind_above_bottom_board(use_micro);
            RouterOptions opt = clean_opts();
            opt.grid_um = 250;
            opt.threads = 1;

            // Default (allow_partial_vias = false): through-via hits B.Cu obstacle -> fails.
            opt.allow_partial_vias = false;
            RouteResult r_off = route_board(b, opt);
            CHECK(r_off.connections_routed == 0);
            CHECK(r_off.partial_vias_placed == 0);
            CHECK(verify_routes(b, r_off, opt).empty());

            // Opt-in (allow_partial_vias = true): places legal F.Cu-In1.Cu via above B.Cu copper!
            opt.allow_partial_vias = true;
            RouteResult r_on = route_board(b, opt);
            REQUIRE(r_on.connections_routed == 1);
            CHECK(r_on.partial_vias_placed >= 1);
            if (use_micro) CHECK(r_on.microvias_placed >= 1);
            else CHECK(r_on.microvias_placed == 0);
            CHECK(verify_routes(b, r_on, opt).empty());
            CHECK(validate_via_span_rules(b, r_on).empty());
            CHECK(krtest::copper_connected(b, r_on, 0));
        }
    }
}

TEST_CASE("4-layer buried via (In1.Cu-In2.Cu) routes under F.Cu and above B.Cu obstacles", "[via_spans][router]") {
    Board b = make_multilayer_board(4);
    const int nBur = add_net(b, "BUR_NET", 200, 150);
    add_smd_pad(b, nBur, "U1", "1", 1, {3000, 6000}, 300);   // In1.Cu
    add_smd_pad(b, nBur, "U2", "1", 2, {17000, 6000}, 300);  // In2.Cu

    // Block both outer layers completely so neither through-vias nor blind vias can be placed.
    b.keepouts.push_back({Keepout::Kind::All, 0, Shape::rect(0, 0, 20000, 12000)});
    b.keepouts.push_back({Keepout::Kind::All, 3, Shape::rect(0, 0, 20000, 12000)});

    const int th = add_via_padstack(b, "TH_0_3", 500, 250, ViaKind::Through, 0, 3);
    add_via_padstack(b, "BL_0_1", 400, 180, ViaKind::Blind, 0, 1);
    const int bur = add_via_padstack(b, "BUR_1_2", 350, 150, ViaKind::Buried, 1, 2);
    b.nets[static_cast<std::size_t>(nBur)].via = th;

    RouterOptions opt = clean_opts();
    opt.grid_um = 250;
    opt.threads = 1;

    opt.allow_partial_vias = false;
    RouteResult r_off = route_board(b, opt);
    CHECK(r_off.connections_routed == 0);

    opt.allow_partial_vias = true;
    RouteResult r_on = route_board(b, opt);
    REQUIRE(r_on.connections_routed == 1);
    CHECK(r_on.partial_vias_placed >= 1);
    REQUIRE(!r_on.nets[0].vias.empty());
    for (const auto& v : r_on.nets[0].vias) CHECK(v.padstack == bur);
    CHECK(verify_routes(b, r_on, opt).empty());
    CHECK(validate_via_span_rules(b, r_on).empty());
    CHECK(krtest::copper_connected(b, r_on, nBur));
}

TEST_CASE("drill-pair rules forbid unlisted spans and undersized via padstacks during routing", "[via_spans][router]") {
    Board b = make_blind_above_bottom_board(/*use_microvia=*/false);
    add_via_padstack(b, "BUR_1_2", 350, 150, ViaKind::Buried, 1, 2);
    add_via_padstack(b, "BL_0_1_BIG", 450, 200, ViaKind::Blind, 0, 1);

    RouterOptions opt = clean_opts();
    opt.grid_um = 250;
    opt.threads = 1;
    opt.allow_partial_vias = true;

    SECTION("unlisted F.Cu-In1.Cu span is never placed when enforce_drill_pairs is true") {
        b.via_span_rules.enforce_drill_pairs = true;
        DrillPairRule only_buried;
        only_buried.kind = ViaKind::Buried;
        only_buried.layer_from = 1;
        only_buried.layer_to = 2;
        b.via_span_rules.drill_pairs = {only_buried};

        RouteResult r = route_board(b, opt);
        CHECK(r.connections_routed == 0);
        CHECK(r.nets[0].vias.empty());
        CHECK(r.partial_vias_placed == 0);
        CHECK(verify_routes(b, r, opt).empty());
    }

    SECTION("undersized blind padstack is rejected in favor of compliant larger padstack") {
        b.via_span_rules.enforce_drill_pairs = true;
        DrillPairRule blind_rule;
        blind_rule.kind = ViaKind::Blind;
        blind_rule.layer_from = 0;
        blind_rule.layer_to = 1;
        blind_rule.min_diameter_um = 440.0;
        blind_rule.min_drill_um = 190.0;
        b.via_span_rules.drill_pairs = {blind_rule};

        RouteResult r = route_board(b, opt);
        REQUIRE(r.connections_routed == 1);
        REQUIRE(!r.nets[0].vias.empty());
        for (const auto& v : r.nets[0].vias) {
            CHECK(b.vias[static_cast<std::size_t>(v.padstack)].name == "BL_0_1_BIG");
        }
        CHECK(verify_routes(b, r, opt).empty());
        // Every routed via passes all drill-pair & size rules (iss.net < 0 are unused library padstacks in b.vias).
        const auto span_issues = validate_via_span_rules(b, r);
        for (const auto& iss : span_issues) {
            CHECK(iss.net < 0);
        }
        CHECK(krtest::copper_connected(b, r, 0));
    }
}

TEST_CASE("via-in-pad policy enforces Forbidden, RequirePluggedOrCapped, and Any during routing",
          "[via_spans][router]") {
    auto make_vip_board = [&](bool include_capped) {
        Board b = make_multilayer_board(4);
        const int nVip = add_net(b, "VIP_NET", 150, 120);
        // Tight BGA/SMD pad at (5000, 6000) surrounded on F.Cu by a keepout box that leaves the
        // pad interior open for a small micro-via, but blocks every horizontal F.Cu escape track!
        add_smd_pad(b, nVip, "U1", "A1", 0, {5000, 6000}, 400);   // F.Cu pad [4600..5400] x [5600..6400]
        add_smd_pad(b, nVip, "U2", "1", 1, {14000, 6000}, 300);  // In1.Cu destination
        // Four F.Cu keepout walls enclosing the pad at 350 um outside pad center (distance 350 um
        // > microvia r=100 + clr=120 = 220 um, so via-in-pad at center (5000,6000) clears walls,
        // while any horizontal track trying to cross the wall on F.Cu is blocked!).
        b.keepouts.push_back({Keepout::Kind::All, 0, Shape::rect(4000, 5000, 4650, 7000)});
        b.keepouts.push_back({Keepout::Kind::All, 0, Shape::rect(5350, 5000, 6000, 7000)});
        b.keepouts.push_back({Keepout::Kind::All, 0, Shape::rect(4000, 5000, 6000, 5650)});
        b.keepouts.push_back({Keepout::Kind::All, 0, Shape::rect(4000, 6350, 6000, 7000)});

        const int u_bare = add_via_padstack(b, "U_BARE", 200, 100, ViaKind::Micro, 0, 1, /*plugged=*/false);
        if (include_capped) add_via_padstack(b, "U_CAP", 200, 100, ViaKind::Micro, 0, 1, /*plugged=*/true);
        b.nets[static_cast<std::size_t>(nVip)].via = u_bare;
        return b;
    };

    RouterOptions opt = clean_opts();
    opt.grid_um = 200;
    opt.threads = 1;
    opt.allow_partial_vias = true;

    SECTION("Forbidden policy refuses via-in-pad escape") {
        Board b = make_vip_board(/*include_capped=*/true);
        b.via_span_rules.via_in_pad.enforce = true;
        b.via_span_rules.via_in_pad.allow_global = false;

        RouteResult r = route_board(b, opt);
        CHECK(r.connections_routed == 0);
        CHECK(r.via_in_pad_placed == 0);
        CHECK(verify_routes(b, r, opt).empty());
    }

    SECTION("RequirePluggedOrCapped refuses bare padstack and accepts plugged/capped padstack") {
        Board b_bare = make_vip_board(/*include_capped=*/false);
        b_bare.via_span_rules.via_in_pad.enforce = true;
        b_bare.via_span_rules.via_in_pad.allow_global = true;
        b_bare.via_span_rules.via_in_pad.cap_mode = ViaInPadCapMode::RequirePluggedOrCapped;

        RouteResult r_bare = route_board(b_bare, opt);
        CHECK(r_bare.connections_routed == 0);
        CHECK(r_bare.via_in_pad_placed == 0);
        CHECK(verify_routes(b_bare, r_bare, opt).empty());

        Board b_cap = make_vip_board(/*include_capped=*/true);
        b_cap.via_span_rules.via_in_pad.enforce = true;
        b_cap.via_span_rules.via_in_pad.allow_global = true;
        b_cap.via_span_rules.via_in_pad.cap_mode = ViaInPadCapMode::RequirePluggedOrCapped;

        RouteResult r_cap = route_board(b_cap, opt);
        REQUIRE(r_cap.connections_routed == 1);
        CHECK(r_cap.via_in_pad_placed >= 1);
        CHECK(r_cap.microvias_placed >= 1);
        REQUIRE(!r_cap.nets[0].vias.empty());
        CHECK(b_cap.vias[static_cast<std::size_t>(r_cap.nets[0].vias[0].padstack)].plugged_or_capped);
        CHECK(verify_routes(b_cap, r_cap, opt).empty());
        CHECK(validate_via_span_rules(b_cap, r_cap).empty());
        CHECK(krtest::copper_connected(b_cap, r_cap, 0));
    }

    SECTION("AllowAll with ViaInPadCapMode::Any accepts bare via-in-pad escape") {
        Board b = make_vip_board(/*include_capped=*/false);
        b.via_span_rules.via_in_pad.enforce = true;
        b.via_span_rules.via_in_pad.allow_global = true;
        b.via_span_rules.via_in_pad.cap_mode = ViaInPadCapMode::Any;

        RouteResult r = route_board(b, opt);
        REQUIRE(r.connections_routed == 1);
        CHECK(r.via_in_pad_placed >= 1);
        CHECK(verify_routes(b, r, opt).empty());
        // Every routed via passes all drill-pair & size rules (iss.net < 0 are unused library padstacks in b.vias).
        const auto span_issues = validate_via_span_rules(b, r);
        for (const auto& iss : span_issues) {
            CHECK(iss.net < 0);
        }
        CHECK(krtest::copper_connected(b, r, 0));
    }
}

TEST_CASE("stacked and staggered sequential micro-vias route cleanly from F.Cu to In2.Cu", "[via_spans][router]") {
    Board b = make_multilayer_board(4);
    const int nSeq = add_net(b, "SEQ_UV", 180, 150);
    add_smd_pad(b, nSeq, "U1", "1", 0, {3000, 6000}, 300);   // F.Cu
    add_smd_pad(b, nSeq, "U2", "1", 2, {17000, 6000}, 300);  // In2.Cu
    b.keepouts.push_back({Keepout::Kind::All, 3, Shape::rect(0, 0, 20000, 12000)});

    const int u01 = add_via_padstack(b, "U01", 220, 100, ViaKind::Micro, 0, 1);
    add_via_padstack(b, "U12", 220, 100, ViaKind::Micro, 1, 2);
    b.nets[static_cast<std::size_t>(nSeq)].via = u01;

    RouterOptions opt = clean_opts();
    opt.grid_um = 250;
    opt.threads = 1;
    opt.allow_partial_vias = true;

    SECTION("stacked micro-vias allowed (max_stacked_microvias = 2)") {
        b.via_span_rules.allow_stacked_microvias = true;
        b.via_span_rules.max_stacked_microvias = 2;

        RouteResult r = route_board(b, opt);
        REQUIRE(r.connections_routed == 1);
        CHECK(r.microvias_placed >= 2);
        CHECK(verify_routes(b, r, opt).empty());
        CHECK(validate_via_span_rules(b, r).empty());
        CHECK(krtest::copper_connected(b, r, nSeq));
    }

    SECTION("stacked micro-vias forbidden enforces min_stagger_um spacing") {
        b.via_span_rules.allow_stacked_microvias = false;
        b.via_span_rules.min_stagger_um = 400.0;

        RouteResult r = route_board(b, opt);
        REQUIRE(r.connections_routed == 1);
        CHECK(r.microvias_placed >= 2);
        REQUIRE(r.nets[0].vias.size() >= 2);
        const double sep = norm(r.nets[0].vias[0].pos - r.nets[0].vias[1].pos);
        CHECK(sep >= 400.0 - 1e-3);
        CHECK(verify_routes(b, r, opt).empty());
        CHECK(validate_via_span_rules(b, r).empty());
        CHECK(krtest::copper_connected(b, r, nSeq));
    }
}

TEST_CASE("multi-net partial-via routing is 1t == 4t == 8t deterministic with zero DRC errors",
          "[via_spans][router]") {
    Board b = make_multilayer_board(4);
    const int th = add_via_padstack(b, "TH_0_3", 500, 250, ViaKind::Through, 0, 3);
    add_via_padstack(b, "UV_0_1", 240, 100, ViaKind::Micro, 0, 1);
    add_via_padstack(b, "BUR_1_2", 320, 140, ViaKind::Buried, 1, 2);
    add_via_padstack(b, "UV_2_3", 240, 100, ViaKind::Micro, 2, 3);

    // Six crossing nets spanning top blind/micro, inner buried, and bottom blind/micro pairs.
    for (int i = 0; i < 6; ++i) {
        const int ni = add_net(b, "NET_" + std::to_string(i), 180, 150);
        b.nets[static_cast<std::size_t>(ni)].via = th;
        const double y_a = 2000.0 + i * 1600.0;
        const double y_b = 10000.0 - i * 1600.0;
        const int l_src = (i % 3 == 0) ? 0 : ((i % 3 == 1) ? 1 : 2);
        const int l_dst = (i % 3 == 0) ? 1 : ((i % 3 == 1) ? 2 : 3);
        add_smd_pad(b, ni, "J1", std::to_string(i + 1), l_src, {2500.0, y_a}, 280);
        add_smd_pad(b, ni, "J2", std::to_string(i + 1), l_dst, {17500.0, y_b}, 280);
    }

    RouterOptions opt = clean_opts();
    opt.grid_um = 250;
    opt.allow_partial_vias = true;
    opt.buried_via_cost_mult = 0.9;
    opt.max_iterations = 20;

    auto ses_str = [&](const RouteResult& rr) {
        std::ostringstream oss;
        write_ses(oss, b, rr, "test.ses", "test.dsn");
        return oss.str();
    };

    opt.threads = 1;
    RouteResult r1 = route_board(b, opt);
    const std::string ses1 = ses_str(r1);

    opt.threads = 4;
    RouteResult r4 = route_board(b, opt);
    const std::string ses4 = ses_str(r4);

    opt.threads = 8;
    RouteResult r8 = route_board(b, opt);
    const std::string ses8 = ses_str(r8);

    REQUIRE(r1.connections_routed == 6);
    CHECK(r1.partial_vias_placed >= 6);
    CHECK(r1.microvias_placed >= 4);
    CHECK(verify_routes(b, r1, opt).empty());
    CHECK(validate_via_span_rules(b, r1).empty());
    for (int i = 0; i < 6; ++i) CHECK(krtest::copper_connected(b, r1, i));

    CHECK(ses1 == ses4);
    CHECK(ses1 == ses8);
    CHECK(r1.expansions == r4.expansions);
    CHECK(r1.expansions == r8.expansions);
    CHECK(r1.partial_vias_placed == r4.partial_vias_placed);
    CHECK(r1.partial_vias_placed == r8.partial_vias_placed);
    CHECK(r1.microvias_placed == r4.microvias_placed);
    CHECK(r1.microvias_placed == r8.microvias_placed);

    // Plan item 207: with a search contract, the heap order and the bound do not change the vias.
    opt.search_contract = SearchContract::Index;
    opt.threads = 1;
    const RouteResult c1 = route_board(b, opt);
    REQUIRE(c1.connections_routed == 6);
    CHECK(c1.partial_vias_placed >= 6);
    CHECK(verify_routes(b, c1, opt).empty());
    CHECK(validate_via_span_rules(b, c1).empty());
    for (int i = 0; i < 6; ++i) CHECK(krtest::copper_connected(b, c1, i));
    for (int t : {4, 16}) {
        opt.threads = t;
        opt.contract_reverse_heap = t == 4;
        opt.contract_no_bound = t == 16;
        opt.force_paged_scratch = t == 16;
        const RouteResult c = route_board(b, opt);
        CHECK(ses_str(c) == ses_str(c1));
        CHECK(c.expansions == c1.expansions);
    }
}

TEST_CASE("native KiCad (via blind/micro ...) write-back round-trips losslessly and passes live KiCad DRC",
          "[via_spans][kicad_pcb]") {
    const std::string base_pcb =
        "(kicad_pcb\n"
        "\t(version 20241229)\n"
        "\t(generator \"pcbnew\")\n"
        "\t(generator_version \"10.0\")\n"
        "\t(general\n"
        "\t\t(thickness 1.6)\n"
        "\t\t(legacy_teardrops no)\n"
        "\t)\n"
        "\t(paper \"A4\")\n"
        "\t(layers\n"
        "\t\t(0 \"F.Cu\" signal)\n"
        "\t\t(4 \"In1.Cu\" signal)\n"
        "\t\t(6 \"In2.Cu\" signal)\n"
        "\t\t(2 \"B.Cu\" signal)\n"
        "\t\t(25 \"Edge.Cuts\" user)\n"
        "\t)\n"
        "\t(setup\n"
        "\t\t(pad_to_mask_clearance 0)\n"
        "\t\t(allow_soldermask_bridges_in_footprints no)\n"
        "\t\t(tenting front back)\n"
        "\t\t(pcbplotparams\n"
        "\t\t\t(layerselection 0x00000000_00000000_00010fc0_ffffffff)\n"
        "\t\t)\n"
        "\t)\n"
        "\t(net 0 \"\")\n"
        "\t(net 1 \"SIG_TOP\")\n"
        "\t(net 2 \"SIG_BOT\")\n"
        "\t(gr_rect\n"
        "\t\t(start 0 0)\n"
        "\t\t(end 20 12)\n"
        "\t\t(stroke (width 0.1) (type solid))\n"
        "\t\t(fill no)\n"
        "\t\t(layer \"Edge.Cuts\")\n"
        "\t\t(uuid \"00000000-0000-0000-0000-000000000001\")\n"
        "\t)\n"
        "\t(footprint \"Test:SMD\"\n"
        "\t\t(layer \"F.Cu\")\n"
        "\t\t(uuid \"00000000-0000-0000-0000-000000000002\")\n"
        "\t\t(at 3 6)\n"
        "\t\t(property \"Reference\" \"U1\" (at 0 0 0) (layer \"F.SilkS\") (uuid \"00000000-0000-0000-0000-000000000021\"))\n"
        "\t\t(property \"Value\" \"SMD\" (at 0 0 0) (layer \"F.Fab\") (uuid \"00000000-0000-0000-0000-000000000022\"))\n"
        "\t\t(pad \"1\" smd rect (at 0 0) (size 0.6 0.6) (layers \"F.Cu\") (net 1 \"SIG_TOP\") (uuid \"00000000-0000-0000-0000-000000000023\"))\n"
        "\t)\n"
        "\t(footprint \"Test:SMD\"\n"
        "\t\t(layer \"F.Cu\")\n"
        "\t\t(uuid \"00000000-0000-0000-0000-000000000003\")\n"
        "\t\t(at 17 6)\n"
        "\t\t(property \"Reference\" \"U2\" (at 0 0 0) (layer \"F.SilkS\") (uuid \"00000000-0000-0000-0000-000000000031\"))\n"
        "\t\t(property \"Value\" \"SMD\" (at 0 0 0) (layer \"F.Fab\") (uuid \"00000000-0000-0000-0000-000000000032\"))\n"
        "\t\t(pad \"1\" smd rect (at 0 0) (size 0.6 0.6) (layers \"F.Cu\") (net 1 \"SIG_TOP\") (uuid \"00000000-0000-0000-0000-000000000033\"))\n"
        "\t)\n"
        "\t(footprint \"Test:SMD\"\n"
        "\t\t(layer \"B.Cu\")\n"
        "\t\t(uuid \"00000000-0000-0000-0000-000000000004\")\n"
        "\t\t(at 10 2)\n"
        "\t\t(property \"Reference\" \"J1\" (at 0 0 0) (layer \"B.SilkS\") (uuid \"00000000-0000-0000-0000-000000000041\"))\n"
        "\t\t(property \"Value\" \"BOT\" (at 0 0 0) (layer \"B.Fab\") (uuid \"00000000-0000-0000-0000-000000000042\"))\n"
        "\t\t(pad \"1\" smd rect (at 0 0) (size 0.6 0.6) (layers \"B.Cu\") (net 2 \"SIG_BOT\") (uuid \"00000000-0000-0000-0000-000000000043\"))\n"
        "\t)\n"
        "\t(footprint \"Test:SMD\"\n"
        "\t\t(layer \"B.Cu\")\n"
        "\t\t(uuid \"00000000-0000-0000-0000-000000000005\")\n"
        "\t\t(at 10 10)\n"
        "\t\t(property \"Reference\" \"J2\" (at 0 0 0) (layer \"B.SilkS\") (uuid \"00000000-0000-0000-0000-000000000051\"))\n"
        "\t\t(property \"Value\" \"BOT\" (at 0 0 0) (layer \"B.Fab\") (uuid \"00000000-0000-0000-0000-000000000052\"))\n"
        "\t\t(pad \"1\" smd rect (at 0 0) (size 0.6 0.6) (layers \"B.Cu\") (net 2 \"SIG_BOT\") (uuid \"00000000-0000-0000-0000-000000000053\"))\n"
        "\t)\n"
        "\t(segment (start 10 2) (end 10 10) (width 0.3) (layer \"B.Cu\") (net 2) (uuid \"00000000-0000-0000-0000-000000000061\"))\n"
        ")\n";

    const KiCadPcb pcb = read_kicad_pcb(base_pcb);

    // 1. Round-trip blind, buried (-> KiCad blind), micro, free, remove_unused_layers, keep_end_layers, and padstack.
    {
        Board b = make_multilayer_board(4);
        const int nTop = add_net(b, "SIG_TOP", 200, 150);
        const int ps_bl = add_via_padstack(b, "BL_0_1", 500, 250, ViaKind::Blind, 0, 1);
        const int ps_bur = add_via_padstack(b, "BUR_1_2", 450, 200, ViaKind::Buried, 1, 2);
        const int ps_uv = add_via_padstack(b, "UV_0_1", 300, 150, ViaKind::Micro, 0, 1);

        KiCadEditSet edits;
        KiCadVia v_bl = make_kicad_via(b, nTop, ps_bl, {6000, 6000}, /*flip_y=*/false);
        v_bl.free = true;
        v_bl.remove_unused_layers = true;
        v_bl.keep_end_layers = true;
        v_bl.padstack_raw = "(padstack (mode normal))";
        KiCadVia v_bur = make_kicad_via(b, nTop, ps_bur, {10000, 6000}, /*flip_y=*/false);
        KiCadVia v_uv = make_kicad_via(b, nTop, ps_uv, {14000, 6000}, /*flip_y=*/false);
        v_uv.free = true;
        edits.add_vias.push_back(v_bl);
        edits.add_vias.push_back(v_bur);
        edits.add_vias.push_back(v_uv);

        const std::string written = pcb.write_with_edits(edits);
        CHECK(written.find("(via blind") != std::string::npos);
        CHECK(written.find("(via micro") != std::string::npos);
        CHECK(written.find("(layers \"F.Cu\" \"In1.Cu\")") != std::string::npos);
        CHECK(written.find("(layers \"In1.Cu\" \"In2.Cu\")") != std::string::npos);
        CHECK(written.find("(free yes)") != std::string::npos);
        CHECK(written.find("(remove_unused_layers yes)") != std::string::npos);
        CHECK(written.find("(keep_end_layers yes)") != std::string::npos);
        CHECK(written.find("(padstack (mode normal))") != std::string::npos);

        const KiCadPcb rt = read_kicad_pcb(written);
        REQUIRE(rt.vias.size() == 3);
        CHECK(rt.vias[0].via_type == "blind");
        CHECK(rt.vias[0].start_layer == "F.Cu");
        CHECK(rt.vias[0].end_layer == "In1.Cu");
        CHECK(rt.vias[0].free);
        CHECK(rt.vias[0].remove_unused_layers);
        CHECK(rt.vias[0].keep_end_layers);
        CHECK(rt.vias[0].padstack_raw == "(padstack (mode normal))");

        CHECK(rt.vias[1].via_type == "blind");
        CHECK(rt.vias[1].start_layer == "In1.Cu");
        CHECK(rt.vias[1].end_layer == "In2.Cu");

        CHECK(rt.vias[2].via_type == "micro");
        CHECK(rt.vias[2].start_layer == "F.Cu");
        CHECK(rt.vias[2].end_layer == "In1.Cu");
        CHECK(rt.vias[2].free);
    }

    // 2. End-to-end route on a matching 4-layer board with B.Cu obstacle directly at x=10mm,
    // write back native (via blind ...) & (via micro ...) + segments, and run live KiCad DRC if installed!
    Board rb = make_multilayer_board(4);
    const int nTop = add_net(rb, "SIG_TOP", 250, 200);
    const int nBot = add_net(rb, "SIG_BOT", 300, 200);
    add_smd_pad(rb, nTop, "U1", "1", 0, {3000, 6000}, 300);
    add_smd_pad(rb, nTop, "U2", "1", 0, {17000, 6000}, 300);
    // Block F.Cu at x=10mm and put SIG_BOT copper on B.Cu at x=10mm; SIG_TOP must drop to In1.Cu
    // with blind/micro vias and return to F.Cu!
    rb.keepouts.push_back({Keepout::Kind::All, 0, Shape::rect(9500, 0, 10500, 12000)});
    rb.keepouts.push_back({Keepout::Kind::All, 3, Shape::rect(0, 0, 20000, 12000)});
    rb.fixed_wires.push_back({nBot, 3, 300, {{10000, 2000}, {10000, 10000}}});
    const int ps_th = add_via_padstack(rb, "TH_0_3", 600, 300, ViaKind::Through, 0, 3);
    add_via_padstack(rb, "BL_0_1", 500, 250, ViaKind::Blind, 0, 1);
    rb.nets[static_cast<std::size_t>(nTop)].via = ps_th;
    rb.nets[static_cast<std::size_t>(nBot)].via = ps_th;

    RouterOptions ropt = clean_opts();
    ropt.grid_um = 250;
    ropt.threads = 1;
    ropt.allow_partial_vias = true;
    RouteResult rr = route_board(rb, ropt);
    REQUIRE(rr.connections_routed == 1);
    REQUIRE(rr.partial_vias_placed >= 2);
    CHECK(verify_routes(rb, rr, ropt).empty());
    CHECK(krtest::copper_connected(rb, rr, nTop));

    KiCadEditSet live_edits;
    for (const auto& w : rr.nets[static_cast<std::size_t>(nTop)].wires) {
        const std::string& lname = rb.layers[static_cast<std::size_t>(w.layer)].name;
        for (std::size_t k = 0; k + 1 < w.pts.size(); ++k) {
            KiCadSegment seg;
            seg.start_um = w.pts[k];
            seg.end_um = w.pts[k + 1];
            seg.width_um = w.width;
            seg.layer = lname;
            seg.net_name = "SIG_TOP";
            live_edits.add_segments.push_back(seg);
        }
    }
    for (const auto& v : rr.nets[static_cast<std::size_t>(nTop)].vias) {
        live_edits.add_vias.push_back(make_kicad_via(rb, nTop, v.padstack, v.pos, /*flip_y=*/false));
    }
    const std::string live_pcb_text = pcb.write_with_edits(live_edits);
    const KiCadPcb live_rt = read_kicad_pcb(live_pcb_text);
    CHECK(live_rt.vias.size() == rr.nets[static_cast<std::size_t>(nTop)].vias.size());
    for (const auto& v : live_rt.vias) {
        CHECK(v.via_type == "blind");
        CHECK(v.start_layer == "F.Cu");
        CHECK(v.end_layer == "In1.Cu");
    }

    // 3. Through-via conversion and out-of-range padstack rejection in make_kicad_via() (R2 #1).
    {
        Board b = make_multilayer_board(4);
        const int n0 = add_net(b, "SIG_TOP", 200, 150);
        const int ps_th2 = add_via_padstack(b, "TH_FULL", 600, 300, ViaKind::Through, 0, 3);
        const KiCadVia v_th = make_kicad_via(b, n0, ps_th2, {1000, 2000}, /*flip_y=*/true);
        CHECK(v_th.via_type == "through");
        CHECK(v_th.start_layer == "F.Cu");
        CHECK(v_th.end_layer == "B.Cu");
        CHECK(v_th.position_um.y == -2000.0);

        CHECK_THROWS_AS(make_kicad_via(b, n0, -1, {500, 500}, /*flip_y=*/false), std::invalid_argument);
        CHECK_THROWS_AS(make_kicad_via(b, n0, 99, {500, 500}, /*flip_y=*/false), std::invalid_argument);
    }

    const std::string kicad_cli = find_kicad_cli();
    if (kicad_cli.empty()) {
        if (require_live_kicad()) {
            FAIL("KR_REQUIRE_LIVE=1 but kicad-cli was not found");
        } else {
            SKIP("kicad-cli not found; skipping live KiCad DRC check (set KR_REQUIRE_LIVE=1 to require)");
        }
    } else {
        namespace fs = std::filesystem;
        const fs::path tmp = fs::temp_directory_path() / "hr_test_via_spans_drc";
        std::error_code ec;
        fs::create_directories(tmp, ec);
        const fs::path pcb_file = tmp / "blind_drc.kicad_pcb";
        const fs::path pro_file = tmp / "blind_drc.kicad_pro";
        const fs::path rpt_file = tmp / "drc.json";
        {
            std::ofstream out(pcb_file, std::ios::binary);
            out << live_pcb_text;
        }
        {
            std::ofstream out(pro_file, std::ios::binary);
            out << "{\"board\":{\"design_settings\":{\"rules\":{"
                   "\"allow_blind_buried_vias\":true,"
                   "\"allow_microvias\":true,"
                   "\"min_via_diameter\":0.2,"
                   "\"min_via_annular_width\":0.05,"
                   "\"min_through_hole_diameter\":0.1,"
                   "\"min_microvia_diameter\":0.2,"
                   "\"min_microvia_drill\":0.1,"
                   "\"min_track_width\":0.15,"
                   "\"min_clearance\":0.15,"
                   "\"min_copper_edge_clearance\":0.2"
                   "}}}}\n";
        }
        const std::string cmd = "\"" + kicad_cli + "\" pcb drc --severity-error --format json --output \"" +
                                rpt_file.string() + "\" \"" + pcb_file.string() + "\"";
        const int rc = run_hidden_command(cmd);
        CHECK(rc == 0);
        std::ifstream in(rpt_file);
        std::ostringstream buf;
        buf << in.rdbuf();
        const std::string rpt = buf.str();
        INFO(rpt);
        CHECK(rpt.find("\"violations\": []") != std::string::npos);
        CHECK(rpt.find("\"unconnected_items\": []") != std::string::npos);
        fs::remove_all(tmp, ec);
    }
}

TEST_CASE("partial-via router handles congestion, wide tracks, fixed vias, keepouts, smoothing, fanout, and paged scratch",
          "[via_spans][router]") {
    Board b = make_multilayer_board(4);
    b.cutouts.push_back(Shape::rect(9600, 10200, 10400, 11400));

    // Wide-class net + default-class nets + 3-pad multi-connection net + plane fanout net.
    const int nWide = add_net(b, "WIDE_NET", 350, 220, "WIDE");
    const int nA = add_net(b, "NET_A", 180, 150, "HDI");
    const int nB = add_net(b, "NET_B", 180, 150, "HDI");
    const int nC = add_net(b, "NET_C", 180, 150, "HDI");
    const int nFan = add_net(b, "GND_FAN", 200, 150, "Default");

    // 3-pad net on F.Cu / In1.Cu / In2.Cu to exercise cx.own_partial_vias + micro-via DrillPairRule limits.
    add_smd_pad(b, nA, "U1", "1", 0, {2500, 5000}, 280);
    add_smd_pad(b, nA, "U2", "1", 1, {10000, 5000}, 280);
    add_smd_pad(b, nA, "U3", "1", 2, {17500, 5000}, 280);

    // Crossing wide-class net and tight neighbors to force negotiation, smoothing, and exact partial-via checks.
    add_smd_pad(b, nWide, "W1", "1", 0, {2500, 7000}, 320);
    add_smd_pad(b, nWide, "W2", "1", 1, {17500, 3500}, 320);
    add_smd_pad(b, nB, "B1", "1", 0, {2500, 3500}, 280);
    add_smd_pad(b, nB, "B2", "1", 1, {17500, 7000}, 280);
    add_smd_pad(b, nC, "C1", "1", 1, {3500, 2500}, 280);
    add_smd_pad(b, nC, "C2", "1", 2, {16500, 8000}, 280);

    // Through-hole pad on nC to exercise multilayer pad static avoidance and pad_clearances with holes.
    add_th_pad(b, nC, "TH1", "1", {6000, 9000}, 350);
    PadClearance pc;
    pc.net = nB;
    pc.floor = 200.0;
    pc.copper.push_back({0, Shape::circle({12000, 9000}, 300)});
    pc.holes.push_back(Shape::circle({12000, 9000}, 150));
    b.pad_clearances.push_back(pc);

    // Keepout::Via, Keepout::Mask, Keepout::All (with allowed_net) on specific layers.
    Keepout ko_via;
    ko_via.kind = Keepout::Kind::Via;
    ko_via.layer = 1;
    ko_via.shape = Shape::rect(8000, 2000, 9000, 3000);
    b.keepouts.push_back(ko_via);

    Keepout ko_wire;
    ko_wire.kind = Keepout::Kind::Wire;
    ko_wire.layer = 0;
    ko_wire.shape = Shape::rect(6200, 4700, 6800, 5300);
    b.keepouts.push_back(ko_wire);

    Keepout ko_mask;
    ko_mask.kind = Keepout::Kind::Mask;
    ko_mask.layer = 0;
    ko_mask.clearance = 150.0;
    ko_mask.via_clearance = 180.0;
    ko_mask.allowed_net = nB;
    ko_mask.shape = Shape::rect(13500, 2000, 14500, 3000);
    b.keepouts.push_back(ko_mask);

    Keepout ko_cu;
    ko_cu.kind = Keepout::Kind::All;
    ko_cu.layer = 0;
    ko_cu.allowed_net = nB;
    ko_cu.shape = Shape::rect(14800, 2000, 15400, 2600);
    b.keepouts.push_back(ko_cu);

    // Plane fanout net on F.Cu tapping down to In1.Cu pour.
    add_smd_pad(b, nFan, "G1", "1", 0, {4000, 9500}, 280);
    Plane gnd_plane;
    gnd_plane.net = nFan;
    gnd_plane.layer = 1;
    gnd_plane.outline = {{1000, 8200}, {8000, 8200}, {8000, 11000}, {1000, 11000}};
    b.planes.push_back(gnd_plane);

    // Padstacks: through, blind, buried, stacked micro-vias, and backdrilled through-via (valid + invalid).
    const int ps_th = add_via_padstack(b, "TH", 500, 250, ViaKind::Through, 0, 3);
    const int ps_u01 = add_via_padstack(b, "U01", 240, 100, ViaKind::Micro, 0, 1);
    add_via_padstack(b, "U12", 240, 100, ViaKind::Micro, 1, 2);
    add_via_padstack(b, "BUR12", 340, 140, ViaKind::Buried, 1, 2);
    add_via_padstack(b, "BD_OK", 500, 250, ViaKind::Through, 0, 3, false, 2, 3);
    add_via_padstack(b, "BD_BAD", 500, 250, ViaKind::Through, 0, 3, false, 1, 2);  // interior backdrill -> ignored
    add_via_padstack(b, "U_ZERO", 240, 0, ViaKind::Micro, 0, 1);                  // zero-drill micro-via

    for (auto& net : b.nets) net.via = ps_th;

    // Fixed vias: one adjacent micro-via of nA (exercises fixed micro-via stack/stagger check) + normal fixed via.
    b.fixed_vias.push_back({nA, ps_u01, {6500, 5000}});
    b.fixed_vias.push_back({nB, ps_th, {13000, 5000}});

    // Explicit micro-via DrillPairRule + backdrill allowed + stub limit.
    b.via_span_rules.backdrill_allowed = true;
    b.via_span_rules.max_stub_layers = 2;
    b.via_span_rules.max_stub_um = 400.0;
    b.via_span_rules.dielectric_thickness_um = 150.0;
    DrillPairRule mr01;
    mr01.kind = ViaKind::Micro;
    mr01.layer_from = 0;
    mr01.layer_to = 1;
    mr01.allow_stacked = true;
    mr01.max_stacked_microvias = 2;
    mr01.min_stagger_um = 280.0;
    DrillPairRule mr12 = mr01;
    mr12.layer_from = 1;
    mr12.layer_to = 2;
    b.via_span_rules.drill_pairs = {mr01, mr12};

    RouterOptions opt = clean_opts();
    opt.grid_um = 250;
    opt.threads = 1;
    opt.allow_partial_vias = true;
    opt.convergence.soft_margin = true;
    opt.cleanup = true;
    opt.repair_rounds = 2;
    opt.max_iterations = 15;
    opt.skip_nets = {"GND_FAN"};
    opt.plane_fanout_um = 1500.0;
    opt.buried_via_cost_mult = 0.85;

    RouteResult r_flat = route_board(b, opt);
    CHECK(verify_routes(b, r_flat, opt).empty());
    CHECK(r_flat.connections_routed >= 5);
    CHECK(r_flat.partial_vias_placed >= 1);

    // Paged scratch mode must produce bit-identical .ses and exact expansion equality with flat mode!
    RouterOptions opt_paged = opt;
    opt_paged.force_paged_scratch = true;
    RouteResult r_paged = route_board(b, opt_paged);
    CHECK(r_paged.scratch_tiles.scratch_mode == "paged");
    CHECK(verify_routes(b, r_paged, opt_paged).empty());
    CHECK(r_paged.expansions == r_flat.expansions);
    std::ostringstream sf, sp;
    write_ses(sf, b, r_flat, "flat.ses", "flat.dsn");
    write_ses(sp, b, r_paged, "flat.ses", "flat.dsn");
    CHECK(sf.str() == sp.str());
}

TEST_CASE("partial-via rip-up repair overlay resolves congested narrow channel with zero DRC violations",
          "[via_spans][router]") {
    Board b = make_multilayer_board(4);
    const int ps_th = add_via_padstack(b, "TH", 500, 250, ViaKind::Through, 0, 3);
    add_via_padstack(b, "UV01", 240, 100, ViaKind::Micro, 0, 1);
    add_via_padstack(b, "UV12", 240, 100, ViaKind::Micro, 1, 2);

    // Very narrow 900 um corridor on F.Cu and In1.Cu (In2.Cu and B.Cu completely blocked across middle)
    // so multiple nets fail endgame and enter parallel rip-up repair (RepairOverlay) with partial vias!
    b.keepouts.push_back({Keepout::Kind::All, 0, Shape::rect(7000, 0, 13000, 5500)});
    b.keepouts.push_back({Keepout::Kind::All, 0, Shape::rect(7000, 6500, 13000, 12000)});
    b.keepouts.push_back({Keepout::Kind::All, 1, Shape::rect(7000, 0, 13000, 5500)});
    b.keepouts.push_back({Keepout::Kind::All, 1, Shape::rect(7000, 6500, 13000, 12000)});
    b.keepouts.push_back({Keepout::Kind::All, 2, Shape::rect(0, 0, 20000, 12000)});
    b.keepouts.push_back({Keepout::Kind::All, 3, Shape::rect(0, 0, 20000, 12000)});

    for (int i = 0; i < 6; ++i) {
        const double w = (i == 0) ? 350.0 : 200.0;
        const double c = (i == 0) ? 220.0 : 150.0;
        const int ni = add_net(b, "CH_" + std::to_string(i), w, c);
        b.nets[static_cast<std::size_t>(ni)].via = ps_th;
        add_smd_pad(b, ni, "L", std::to_string(i + 1), i % 2, {3000.0, 2000.0 + i * 1600.0}, 280);
        add_smd_pad(b, ni, "R", std::to_string(i + 1), (i + 1) % 2, {17000.0, 10000.0 - i * 1600.0}, 280);
    }

    RouterOptions opt = clean_opts();
    opt.grid_um = 250;
    opt.threads = 4;
    opt.allow_partial_vias = true;
    opt.wide_batch = true;
    opt.max_iterations = 1;  // force multiple incomplete nets into parallel RepairOverlay
    opt.repair_rounds = 2;
    opt.convergence.soft_margin = true;

    RouteResult r = route_board(b, opt);
    CHECK(verify_routes(b, r, opt).empty());
    CHECK(r.connections_routed >= 2);
    CHECK(r.partial_vias_placed >= 1);
}

TEST_CASE("partial-via routing works with planned power-plane fanout and coarse corridor search",
          "[via_spans][router]") {
    // 60 mm x 30 mm 4-layer board at 250 um grid (240x120 > kCorridorFirstCells) to exercise
    // make_corridor() + planned power-plane fanout + fixed micro-via stack refusal.
    Board b = make_multilayer_board(4);
    b.boundaries = {{{0, 0}, {60000, 0}, {60000, 30000}, {0, 30000}}};
    const int nSig = add_net(b, "LONG_SIG", 200, 150);
    const int nGnd = add_net(b, "GND", 200, 150);
    add_smd_pad(b, nSig, "U1", "1", 0, {3000, 15000}, 300);
    add_smd_pad(b, nSig, "U2", "1", 1, {57000, 15000}, 300);
    add_smd_pad(b, nGnd, "U1", "2", 0, {8000, 10000}, 300);
    add_smd_pad(b, nGnd, "U2", "2", 0, {52000, 10000}, 300);

    b.keepouts.push_back({Keepout::Kind::All, 0, Shape::rect(29000, 0, 31000, 30000)});
    b.keepouts.push_back({Keepout::Kind::All, 3, Shape::rect(0, 0, 60000, 30000)});

    const int ps_th = add_via_padstack(b, "TH", 500, 250, ViaKind::Through, 0, 3);
    const int ps_u01 = add_via_padstack(b, "U01", 240, 100, ViaKind::Micro, 0, 1);
    add_via_padstack(b, "U12", 240, 100, ViaKind::Micro, 1, 2);
    b.nets[static_cast<std::size_t>(nSig)].via = ps_th;
    b.nets[static_cast<std::size_t>(nGnd)].via = ps_th;
    b.fixed_vias.push_back({nSig, ps_u01, {12000, 15000}});
    b.via_span_rules.allow_stacked_microvias = false;

    RouterOptions opt = clean_opts();
    opt.grid_um = 250;
    opt.threads = 1;
    opt.allow_partial_vias = true;
    opt.plane_specs = {"GND:In2.Cu"};

    RouteResult r = route_board(b, opt);
    CHECK(verify_routes(b, r, opt).empty());
    CHECK(krtest::copper_connected(b, r, nSig));
    CHECK(r.partial_vias_placed >= 1);
}

TEST_CASE("PR #246 review regressions: native KiCad via conversion and write_ses spans (#1-#5)",
          "[via_spans][kicad_pcb]") {
    const std::string alias_pcb_text =
        "(kicad_pcb\n"
        "\t(version 20241229)\n"
        "\t(generator \"pcbnew\")\n"
        "\t(layers\n"
        "\t\t(0 \"F.Cu\" signal \"Top_layer\")\n"
        "\t\t(4 \"In1.Cu\" signal \"Signal_1\")\n"
        "\t\t(6 \"In2.Cu\" signal \"Signal_2\")\n"
        "\t\t(2 \"B.Cu\" signal \"Bottom_layer\")\n"
        "\t\t(25 \"Edge.Cuts\" user)\n"
        "\t)\n"
        "\t(net 0 \"\")\n"
        "\t(net 1 \"SIG\")\n"
        "\t(gr_rect (start 0 0) (end 20 12) (stroke (width 0.1) (type solid)) (fill no) (layer \"Edge.Cuts\") (uuid \"00000000-0000-0000-0000-000000000001\"))\n"
        ")\n";
    const KiCadPcb alias_pcb = read_kicad_pcb(alias_pcb_text);

    Board b = make_multilayer_board(4);
    b.layers[0].name = "Top_layer";
    b.layers[1].name = "Signal_1";
    b.layers[2].name = "Signal_2";
    b.layers[3].name = "Bottom_layer";
    const int n0 = add_net(b, "SIG", 200, 150);

    // #1: plugged_or_capped -> (filling yes) + (capping yes), #4: DSN alias -> canonical KiCad layer names.
    const int ps_cap = add_via_padstack(b, "UV_CAP", 240, 100, ViaKind::Micro, 0, 1, /*plugged=*/true);
    // #2: drill == 0 fallback (both standard 600um -> 300um and fine 160um -> 120um < 160um) + zero-dia rejection.
    const int ps_nodrill_std = add_via_padstack(b, "TH_NODRILL", 600, 0, ViaKind::Through, 0, 3);
    const int ps_nodrill_fine = add_via_padstack(b, "UV_NODRILL", 160, 0, ViaKind::Micro, 0, 1);
    const int ps_zero_dia = add_via_padstack(b, "BAD_ZERO", 0, 0, ViaKind::Blind, 0, 1);
    // #3: backdrilled 0-3 padstack (backdrill 2-3) preserved as native (backdrill (layers "In2.Cu" "B.Cu")),
    // while invalid interior backdrill 1-2 throws std::invalid_argument.
    const int ps_bd_ok = add_via_padstack(b, "TH_BD", 500, 250, ViaKind::Through, 0, 3, false, 2, 3);
    b.vias[ps_bd_ok].backdrill_diameter = 350;
    const int ps_bd_bad = add_via_padstack(b, "TH_BD_BAD", 500, 250, ViaKind::Through, 0, 3, false, 1, 2);

    const KiCadVia v_cap = make_kicad_via(b, n0, ps_cap, {5000, 5000}, /*flip_y=*/false, &alias_pcb);
    CHECK(v_cap.via_type == "micro");
    CHECK(v_cap.protection.filled == ViaFeature::Yes);
    CHECK(v_cap.protection.capped == ViaFeature::Yes);
    CHECK(v_cap.start_layer == "F.Cu");
    CHECK(v_cap.end_layer == "In1.Cu");
    CHECK(v_cap.span_layers == std::vector<std::string>{"F.Cu", "In1.Cu"});

    const KiCadVia v_nd_std = make_kicad_via(b, n0, ps_nodrill_std, {8000, 5000}, /*flip_y=*/false, &alias_pcb);
    CHECK(v_nd_std.drill_um == 300.0);
    CHECK(v_nd_std.start_layer == "F.Cu");
    CHECK(v_nd_std.end_layer == "B.Cu");

    const KiCadVia v_nd_fine = make_kicad_via(b, n0, ps_nodrill_fine, {11000, 5000}, /*flip_y=*/false, &alias_pcb);
    CHECK(v_nd_fine.drill_um == 120.0);
    CHECK(v_nd_fine.drill_um < v_nd_fine.size_um);

    CHECK_THROWS_AS(make_kicad_via(b, n0, ps_zero_dia, {5000, 5000}, false, &alias_pcb), std::invalid_argument);
    CHECK_THROWS_AS(make_kicad_via(b, n0, ps_bd_bad, {5000, 5000}, false, &alias_pcb), std::invalid_argument);

    KiCadVia v_bd = make_kicad_via(b, n0, ps_bd_ok, {14000, 5000}, /*flip_y=*/false, &alias_pcb);
    CHECK(v_bd.via_type == "through");
    CHECK(v_bd.start_layer == "F.Cu");
    CHECK(v_bd.end_layer == "B.Cu");
    CHECK(v_bd.backdrill_start_layer == "In2.Cu");
    CHECK(v_bd.backdrill_end_layer == "B.Cu");
    CHECK(v_bd.backdrill_size_um == 350.0);

    KiCadEditSet edits;
    edits.add_vias = {v_cap, v_nd_std, v_bd};
    const std::string out_pcb = alias_pcb.write_with_edits(edits);
    CHECK(out_pcb.find("(filling yes)") != std::string::npos);
    CHECK(out_pcb.find("(capping yes)") != std::string::npos);
    CHECK(out_pcb.find("(backdrill (size 0.35) (layers \"In2.Cu\" \"B.Cu\"))") != std::string::npos);
    CHECK(out_pcb.find("\"Top_layer\"") != std::string::npos);  // untouched header alias
    // None of the emitted vias should carry the unmapped DSN alias.
    const KiCadPcb rt = read_kicad_pcb(out_pcb);
    REQUIRE(rt.vias.size() == 3);
    CHECK(rt.vias[0].protection.filled == ViaFeature::Yes);
    CHECK(rt.vias[0].protection.capped == ViaFeature::Yes);
    CHECK(rt.vias[0].start_layer == "F.Cu");
    CHECK(rt.vias[0].end_layer == "In1.Cu");
    CHECK(rt.vias[1].drill_um == 300.0);
    CHECK(rt.vias[2].backdrill_start_layer == "In2.Cu");
    CHECK(rt.vias[2].backdrill_end_layer == "B.Cu");
    CHECK(rt.vias[2].backdrill_size_um == 350.0);

    // #5: write_ses() honors explicit layer_from/layer_to even when legacy top == bot == 0.
    // R2 #12: write_ses() rejects backdrilled vias rather than silently downgrading them to blind vias.
    Board sb = make_multilayer_board(4);
    const int sn = add_net(sb, "SNET", 200, 150);
    ViaPadstack vp_explicit;
    vp_explicit.name = "BL_EXP_0_1";
    vp_explicit.diameter = 300;
    vp_explicit.drill = 120;
    vp_explicit.top = 0;
    vp_explicit.bot = 0;  // legacy defaults unset
    vp_explicit.kind = ViaKind::Blind;
    vp_explicit.layer_from = 0;
    vp_explicit.layer_to = 1;
    sb.vias.push_back(vp_explicit);

    RouteResult sr;
    sr.nets.resize(1);
    sr.nets[static_cast<std::size_t>(sn)].vias.push_back({0, {5000, 5000}});
    std::ostringstream ses_os;
    write_ses(ses_os, sb, sr, "exp.ses", "exp.dsn");
    const std::string ses_txt = ses_os.str();
    CHECK(ses_txt.find("(shape (circle F.Cu 3000 0 0))") != std::string::npos);
    CHECK(ses_txt.find("(shape (circle In1.Cu 3000 0 0))") != std::string::npos);
    CHECK(ses_txt.find("(shape (circle In2.Cu") == std::string::npos);

    const int ps_bd_ses = add_via_padstack(sb, "BD_SES_0_3", 500, 250, ViaKind::Through, 0, 3, false, 2, 3);
    RouteResult sr_bd;
    sr_bd.nets.resize(1);
    sr_bd.nets[static_cast<std::size_t>(sn)].vias.push_back({ps_bd_ses, {6000, 6000}});
    std::ostringstream ses_bd_os;
    CHECK_THROWS_AS(write_ses(ses_bd_os, sb, sr_bd, "bd.ses", "bd.dsn"), std::invalid_argument);

    // Live KiCad 10.0.8 syntax validation of (filling yes), (capping yes), and (backdrill ...) (R2 #15).
    const std::string kicad_cli = find_kicad_cli();
    if (kicad_cli.empty()) {
        if (require_live_kicad()) {
            FAIL("KR_REQUIRE_LIVE=1 but kicad-cli was not found");
        } else {
            SKIP("kicad-cli not found; skipping live KiCad native via-metadata check (set KR_REQUIRE_LIVE=1 to require)");
        }
    } else {
        namespace fs = std::filesystem;
        const fs::path tmp = fs::temp_directory_path() / "hr_test_via_spans_native_meta";
        std::error_code ec;
        fs::create_directories(tmp, ec);
        const fs::path pcb_file = tmp / "meta.kicad_pcb";
        const fs::path rpt_file = tmp / "drc.json";
        {
            std::ofstream out(pcb_file, std::ios::binary);
            out << out_pcb;
        }
        const std::string cmd = "\"" + kicad_cli + "\" pcb drc --severity-error --format json --output \"" +
                                rpt_file.string() + "\" \"" + pcb_file.string() + "\"";
        CHECK(run_hidden_command(cmd) == 0);
        fs::remove_all(tmp, ec);
    }
}

TEST_CASE("PR #246 review regressions: router_grid span, drill, stack, and class rules (#6-#10)",
          "[via_spans][router]") {
    SECTION("#6: unclassified legacy DSN partial-span padstack (top/bot < full, kind==Through) is excluded") {
        Board b = make_multilayer_board(4);
        const int n0 = add_net(b, "A", 200, 150);
        add_smd_pad(b, n0, "U1", "1", 0, {3000, 6000}, 300);
        add_smd_pad(b, n0, "U2", "1", 1, {17000, 6000}, 300);
        b.keepouts.push_back({Keepout::Kind::All, 3, Shape::rect(0, 0, 20000, 12000)});

        ViaPadstack legacy_partial;
        legacy_partial.name = "DSN_PARTIAL_0_1";
        legacy_partial.diameter = 400;
        legacy_partial.drill = 180;
        legacy_partial.top = 0;
        legacy_partial.bot = 1;
        legacy_partial.kind = ViaKind::Through;
        legacy_partial.layer_from = -1;
        legacy_partial.layer_to = -1;
        b.vias.push_back(legacy_partial);
        b.nets[0].via = -1;

        RouterOptions opt = clean_opts();
        opt.grid_um = 250;
        opt.threads = 1;
        opt.allow_partial_vias = true;
        RouteResult r = route_board(b, opt);
        CHECK(r.connections_routed == 0);
        CHECK(r.nets[0].vias.empty());
        CHECK(verify_routes(b, r, opt).empty());
    }

    SECTION("#7: backdrilled 0-3 via enforces raw drill span 0-3 against B.Cu obstacles") {
        Board b = make_multilayer_board(4);
        const int n0 = add_net(b, "BD_SIG", 200, 150);
        add_smd_pad(b, n0, "U1", "1", 0, {3000, 6000}, 300);
        add_smd_pad(b, n0, "U2", "1", 1, {17000, 6000}, 300);
        b.keepouts.push_back({Keepout::Kind::All, 3, Shape::rect(0, 0, 20000, 12000)});
        const int ps_bd = add_via_padstack(b, "TH_BD_2_3", 500, 250, ViaKind::Through, 0, 3, false, 2, 3);
        b.nets[0].via = ps_bd;
        b.via_span_rules.backdrill_allowed = true;

        RouterOptions opt = clean_opts();
        opt.grid_um = 250;
        opt.threads = 1;
        opt.allow_partial_vias = true;
        RouteResult r_blocked = route_board(b, opt);
        CHECK(r_blocked.connections_routed == 0);
        CHECK(r_blocked.nets_dropped_by_verifier == 0);
        CHECK(verify_routes(b, r_blocked, opt).empty());

        // Removing B.Cu obstacle lets the backdrilled 0-3 via connect F.Cu -> In1.Cu cleanly.
        b.keepouts.clear();
        RouteResult r_open = route_board(b, opt);
        REQUIRE(r_open.connections_routed == 1);
        CHECK(r_open.nets[0].vias.size() >= 1);
        CHECK(r_open.nets[0].vias[0].padstack == ps_bd);
        CHECK(r_open.nets_dropped_by_verifier == 0);
        CHECK(verify_routes(b, r_open, opt).empty());
        CHECK(krtest::copper_connected(b, r_open, 0));
    }

    SECTION("#8: plain full-span through-vias are restricted to each net's assigned p.via") {
        Board b = make_multilayer_board(4);
        const int nPwr = add_net(b, "PWR", 300, 150, "POWER");
        const int nSig = add_net(b, "SIG", 200, 150, "Default");
        add_smd_pad(b, nPwr, "P1", "1", 0, {3000, 4000}, 350);
        add_smd_pad(b, nPwr, "P2", "1", 3, {17000, 4000}, 350);
        add_smd_pad(b, nSig, "S1", "1", 0, {3000, 8000}, 300);
        add_smd_pad(b, nSig, "S2", "1", 3, {17000, 8000}, 300);

        const int th_small = add_via_padstack(b, "TH_SMALL", 400, 200, ViaKind::Through, 0, 3);
        const int th_large = add_via_padstack(b, "TH_LARGE", 700, 350, ViaKind::Through, 0, 3);
        b.nets[static_cast<std::size_t>(nPwr)].via = th_large;
        b.nets[static_cast<std::size_t>(nSig)].via = th_small;

        RouterOptions opt = clean_opts();
        opt.grid_um = 250;
        opt.threads = 1;
        opt.allow_partial_vias = true;
        RouteResult r = route_board(b, opt);
        REQUIRE(r.connections_routed == 2);
        REQUIRE(!r.nets[static_cast<std::size_t>(nPwr)].vias.empty());
        for (const auto& v : r.nets[static_cast<std::size_t>(nPwr)].vias) CHECK(v.padstack == th_large);
        for (const auto& v : r.nets[static_cast<std::size_t>(nSig)].vias) CHECK(v.padstack == th_small);
        CHECK(verify_routes(b, r, opt).empty());
    }

    SECTION("#9: hole_to_hole_um broad-phase separates foreign micro-vias by >= drill + hole_to_hole_um") {
        Board b = make_multilayer_board(4);
        const int nA = add_net(b, "A", 200, 150);
        const int nB = add_net(b, "B", 200, 150);
        // Two nets routed parallel through a narrow F.Cu/In1.Cu bridge; B.Cu blocked.
        add_smd_pad(b, nA, "U1", "1", 0, {3000, 5500}, 280);
        add_smd_pad(b, nA, "U2", "1", 1, {17000, 5500}, 280);
        add_smd_pad(b, nB, "U3", "1", 0, {3000, 6500}, 280);
        add_smd_pad(b, nB, "U4", "1", 1, {17000, 6500}, 280);
        b.keepouts.push_back({Keepout::Kind::All, 0, Shape::rect(10500, 0, 11500, 12000)});
        b.keepouts.push_back({Keepout::Kind::All, 3, Shape::rect(0, 0, 20000, 12000)});

        const int u01 = add_via_padstack(b, "UV_200_100", 200, 100, ViaKind::Micro, 0, 1);
        b.nets[0].via = u01;
        b.nets[1].via = u01;

        RouterOptions opt = clean_opts();
        opt.grid_um = 250;
        opt.threads = 1;
        opt.hole_to_hole_um = 1000.0;  // requires >= 1100 um center-to-center between 100 um drills!
        opt.allow_partial_vias = true;
        RouteResult r = route_board(b, opt);
        REQUIRE(r.connections_routed == 2);
        CHECK(r.nets_dropped_by_verifier == 0);
        CHECK(verify_routes(b, r, opt).empty());
        REQUIRE(!r.nets[0].vias.empty());
        REQUIRE(!r.nets[1].vias.empty());
        for (const auto& va : r.nets[0].vias)
            for (const auto& vb : r.nets[1].vias) CHECK(norm(va.pos - vb.pos) >= 1100.0 - 1e-3);
    }

    SECTION("#10: aligned fixed 0-1 + 1-2 micro-vias prevent stacking a 3rd 2-3 micro-via at max_stacked=2") {
        Board b = make_multilayer_board(4);
        const int n0 = add_net(b, "STACK_FIX", 180, 150);
        add_smd_pad(b, n0, "U1", "1", 2, {3000, 6000}, 300);
        add_smd_pad(b, n0, "U2", "1", 3, {17000, 6000}, 300);

        const int u01 = add_via_padstack(b, "U01", 220, 100, ViaKind::Micro, 0, 1);
        const int u12 = add_via_padstack(b, "U12", 220, 100, ViaKind::Micro, 1, 2);
        const int u23 = add_via_padstack(b, "U23", 220, 100, ViaKind::Micro, 2, 3);
        b.nets[0].via = u23;
        const Vec2 fixed_xy{10000, 6000};
        b.fixed_vias.push_back({n0, u01, fixed_xy});
        b.fixed_vias.push_back({n0, u12, fixed_xy});
        b.via_span_rules.allow_stacked_microvias = true;
        b.via_span_rules.max_stacked_microvias = 2;
        b.via_span_rules.min_stagger_um = 300.0;

        RouterOptions opt = clean_opts();
        opt.grid_um = 250;
        opt.threads = 1;
        opt.allow_partial_vias = true;
        RouteResult r = route_board(b, opt);
        REQUIRE(r.connections_routed == 1);
        CHECK(r.nets_dropped_by_verifier == 0);
        CHECK(verify_routes(b, r, opt).empty());
        CHECK(validate_via_span_rules(b, r).empty());
        CHECK(krtest::copper_connected(b, r, 0));
        for (const auto& v : r.nets[0].vias) CHECK(norm(v.pos - fixed_xy) >= 300.0 - 1e-3);
    }
}

TEST_CASE("PR #246 review regressions: cleanup, self_check, same-net copper overlap, and paged scratch (#11-#16)",
          "[via_spans][router]") {
    SECTION("#11, #12, #15, #16: allow_partial_vias + self_check + cleanup + paged scratch pass with 0 mismatches") {
        Board b = make_multilayer_board(4);
        const int th = add_via_padstack(b, "TH", 500, 250, ViaKind::Through, 0, 3);
        add_via_padstack(b, "U01", 240, 100, ViaKind::Micro, 0, 1);
        add_via_padstack(b, "U12", 240, 100, ViaKind::Micro, 1, 2);
        add_via_padstack(b, "U23", 240, 100, ViaKind::Micro, 2, 3);
        b.keepouts.push_back({Keepout::Kind::All, 3, Shape::rect(0, 0, 20000, 12000)});

        for (int i = 0; i < 4; ++i) {
            const int ni = add_net(b, "SC_" + std::to_string(i), 180, 150);
            b.nets[static_cast<std::size_t>(ni)].via = th;
            add_smd_pad(b, ni, "L", std::to_string(i + 1), 0, {3000.0, 2500.0 + i * 2200.0}, 280);
            add_smd_pad(b, ni, "R", std::to_string(i + 1), 2, {17000.0, 9100.0 - i * 2200.0}, 280);
        }

        RouterOptions opt = clean_opts();
        opt.grid_um = 250;
        opt.threads = 2;
        opt.allow_partial_vias = true;
        opt.cleanup = true;
        opt.self_check = true;
        opt.wide_batch = true;
        opt.repair_rounds = 2;

        RouteResult r_flat = route_board(b, opt);
        CHECK(r_flat.work.self_check.occupancy == 0);
        CHECK(r_flat.work.self_check.site_maps == 0);
        CHECK(r_flat.work.self_check.net_boxes == 0);
        CHECK(r_flat.nets_dropped_by_verifier == 0);
        CHECK(verify_routes(b, r_flat, opt).empty());
        CHECK(r_flat.connections_routed == 4);
        CHECK(r_flat.microvias_placed >= 4);

        RouterOptions opt_paged = opt;
        opt_paged.force_paged_scratch = true;
        RouteResult r_paged = route_board(b, opt_paged);
        CHECK(r_paged.scratch_tiles.scratch_mode == "paged");
        CHECK(r_paged.scratch_tiles.slab_bytes_total > 0);
        CHECK(r_paged.work.self_check.occupancy == 0);
        CHECK(r_paged.work.self_check.site_maps == 0);
        CHECK(r_paged.work.self_check.net_boxes == 0);
        CHECK(r_paged.expansions == r_flat.expansions);
        CHECK(verify_routes(b, r_paged, opt_paged).empty());
    }

    SECTION("#14: overlapping-span same-net ordinary vias enforce copper-annulus separation (800/200um vias)") {
        Board b = make_multilayer_board(4);
        const int n0 = add_net(b, "BIG_ANN", 200, 150);
        add_smd_pad(b, n0, "U1", "1", 0, {3000, 6000}, 300);
        add_smd_pad(b, n0, "U2", "1", 0, {17000, 6000}, 300);
        // Thin vertical F.Cu barrier (250 um wide) forces F.Cu -> In1.Cu -> F.Cu with two 800/200 um blind vias;
        // without copper-radius separation, hole_to_hole_um=250 would allow 500 um spacing < 800 um annulus!
        b.keepouts.push_back({Keepout::Kind::All, 0, Shape::rect(9900, 0, 10100, 12000)});
        b.keepouts.push_back({Keepout::Kind::All, 3, Shape::rect(0, 0, 20000, 12000)});

        const int bl_big = add_via_padstack(b, "BL_800_200", 800, 200, ViaKind::Blind, 0, 1);
        b.nets[0].via = bl_big;

        RouterOptions opt = clean_opts();
        opt.grid_um = 250;
        opt.threads = 1;
        opt.hole_to_hole_um = 250.0;
        opt.allow_partial_vias = true;
        RouteResult r = route_board(b, opt);
        REQUIRE(r.connections_routed == 1);
        CHECK(r.nets_dropped_by_verifier == 0);
        CHECK(verify_routes(b, r, opt).empty());
        CHECK(krtest::copper_connected(b, r, 0));
        REQUIRE(r.nets[0].vias.size() >= 2);
        for (std::size_t i = 0; i < r.nets[0].vias.size(); ++i)
            for (std::size_t j = i + 1; j < r.nets[0].vias.size(); ++j)
                CHECK(norm(r.nets[0].vias[i].pos - r.nets[0].vias[j].pos) >= 800.0 - 1e-3);
    }
}

TEST_CASE("PR #246 Round-2 review regressions: fixed spans, fanout, drills, hole-to-hole, stagger, backdrill (#2-#8)",
          "[via_spans][router]") {
    SECTION("R2 #2: foreign fixed F.Cu-In1.Cu via does not block B.Cu tracks or In2.Cu-B.Cu landings") {
        Board b = make_multilayer_board(4);
        const int nBot = add_net(b, "BOT_NET", 200, 150);
        const int nTop = add_net(b, "TOP_FIXED", 200, 150);
        add_smd_pad(b, nBot, "U1", "1", 2, {3000, 6000}, 300);   // In2.Cu
        add_smd_pad(b, nBot, "U2", "1", 3, {17000, 6000}, 300);  // B.Cu
        // Narrow horizontal corridor on In2.Cu & B.Cu around y=6000; place foreign fixed F.Cu-In1.Cu
        // blind via squarely on the corridor centerline (10000, 6000).
        b.keepouts.push_back({Keepout::Kind::All, 2, Shape::rect(0, 0, 20000, 5200)});
        b.keepouts.push_back({Keepout::Kind::All, 2, Shape::rect(0, 6800, 20000, 12000)});
        b.keepouts.push_back({Keepout::Kind::All, 3, Shape::rect(0, 0, 20000, 5200)});
        b.keepouts.push_back({Keepout::Kind::All, 3, Shape::rect(0, 6800, 20000, 12000)});

        const int bl_top = add_via_padstack(b, "BL_0_1", 500, 200, ViaKind::Blind, 0, 1);
        const int bl_bot = add_via_padstack(b, "BL_2_3", 300, 120, ViaKind::Blind, 2, 3);
        b.fixed_vias.push_back({nTop, bl_top, {10000, 6000}});
        b.nets[static_cast<std::size_t>(nBot)].via = -1;
        (void)bl_bot;

        RouterOptions opt = clean_opts();
        opt.grid_um = 250;
        opt.threads = 1;
        opt.allow_partial_vias = true;
        RouteResult r = route_board(b, opt);
        REQUIRE(r.connections_routed == 1);
        CHECK(r.nets_dropped_by_verifier == 0);
        CHECK(verify_routes(b, r, opt).empty());
        CHECK(krtest::copper_connected(b, r, nBot));
    }

    SECTION("R2 #3: plane-fanout net with net.via == -1 fans out using legal partial vias") {
        Board b = make_multilayer_board(4);
        const int nGnd = add_net(b, "GND", 200, 150);
        b.nets[static_cast<std::size_t>(nGnd)].via = -1;  // no assigned through via
        add_smd_pad(b, nGnd, "U1", "1", 0, {6000, 6000}, 300);
        add_smd_pad(b, nGnd, "U2", "1", 0, {14000, 6000}, 300);
        Plane pl;
        pl.net = nGnd;
        pl.layer = 1;  // In1.Cu plane
        pl.outline = {{1000, 1000}, {19000, 1000}, {19000, 11000}, {1000, 11000}};
        b.planes.push_back(pl);
        add_via_padstack(b, "UV_0_1", 260, 100, ViaKind::Micro, 0, 1);

        RouterOptions opt = clean_opts();
        opt.grid_um = 250;
        opt.threads = 1;
        opt.allow_partial_vias = true;
        opt.skip_nets = {"GND"};
        opt.plane_fanout_um = 2500.0;
        RouteResult r = route_board(b, opt);
        CHECK(r.connections_routed == 2);
        CHECK(r.nets_dropped_by_verifier == 0);
        CHECK(r.microvias_placed >= 2);
        CHECK(verify_routes(b, r, opt).empty());
    }

    SECTION("R2 #4: unknown-drill (drill == 0) via padstack is rejected in allow_partial_vias mode") {
        Board b = make_multilayer_board(4);
        const int n0 = add_net(b, "NO_DRILL_NET", 200, 150);
        add_smd_pad(b, n0, "U1", "1", 0, {3000, 6000}, 300);
        add_smd_pad(b, n0, "U2", "1", 1, {17000, 6000}, 300);
        add_via_padstack(b, "BL_ZERO_DRILL", 300, 0, ViaKind::Blind, 0, 1);
        b.nets[0].via = -1;

        RouterOptions opt = clean_opts();
        opt.grid_um = 250;
        opt.threads = 1;
        opt.allow_partial_vias = true;
        RouteResult r = route_board(b, opt);
        CHECK(r.connections_routed == 0);
        CHECK(r.nets[0].vias.empty());
    }

    SECTION("R2 #5: dimensioned through padstack with default unset top == bot == 0 remains usable") {
        Board b = make_multilayer_board(4);
        const int n0 = add_net(b, "UNSET_LEGACY_TH", 200, 150);
        add_smd_pad(b, n0, "U1", "1", 0, {3000, 6000}, 300);
        add_smd_pad(b, n0, "U2", "1", 3, {17000, 6000}, 300);
        ViaPadstack vp;
        vp.name = "TH_UNSET_BOUNDS";
        vp.diameter = 500;
        vp.drill = 250;
        vp.top = 0;
        vp.bot = 0;  // unset legacy bounds -> full-stack through copper
        vp.kind = ViaKind::Through;
        vp.layer_from = -1;
        vp.layer_to = -1;
        b.vias.push_back(vp);
        b.nets[0].via = 0;

        RouterOptions opt = clean_opts();
        opt.grid_um = 250;
        opt.threads = 1;
        opt.allow_partial_vias = true;
        RouteResult r = route_board(b, opt);
        REQUIRE(r.connections_routed == 1);
        CHECK(r.nets_dropped_by_verifier == 0);
        CHECK(verify_routes(b, r, opt).empty());
        CHECK(krtest::copper_connected(b, r, 0));
    }

    SECTION("R2 #6: large hole_to_hole_um does not falsely block legal nearby tracks while separating foreign vias") {
        Board b = make_multilayer_board(4);
        const int nVia = add_net(b, "VIA_A", 200, 150);
        const int nTrk = add_net(b, "TRK_PASS", 200, 150);
        const int nViaB = add_net(b, "VIA_B", 200, 150);
        // VIA_A must place its 200/100 um blind via near (10000, 6000).
        add_smd_pad(b, nVia, "A1", "1", 0, {9000, 6000}, 260);
        add_smd_pad(b, nVia, "A2", "1", 1, {11000, 6000}, 260);
        // TRK_PASS must run on F.Cu in a narrow channel at y=6500 (500 um from VIA_A -> clears 200um track + 100um via_r + 150um c = 350um,
        // and clears 100um track_r + 50um drill_r + 200um hole_c = 350um, but would be blocked if hole_to_hole_um=1000 inflated pv.stamp_r!).
        add_smd_pad(b, nTrk, "T1", "1", 0, {4000, 6500}, 260);
        add_smd_pad(b, nTrk, "T2", "1", 0, {16000, 6500}, 260);
        b.keepouts.push_back({Keepout::Kind::All, 0, Shape::rect(0, 6900, 20000, 12000)});
        // VIA_B also transitions F.Cu -> In1.Cu and must stay >= 100 + 1000 = 1100 um from VIA_A's via.
        add_smd_pad(b, nViaB, "B1", "1", 0, {9000, 4500}, 260);
        add_smd_pad(b, nViaB, "B2", "1", 1, {11000, 4500}, 260);
        b.keepouts.push_back({Keepout::Kind::All, 3, Shape::rect(0, 0, 20000, 12000)});

        const int bl = add_via_padstack(b, "BL_200_100", 200, 100, ViaKind::Blind, 0, 1);
        for (auto& net : b.nets) net.via = bl;

        RouterOptions opt = clean_opts();
        opt.grid_um = 250;
        opt.threads = 1;
        opt.hole_clearance_um = 200.0;
        opt.hole_to_hole_um = 1000.0;
        opt.allow_partial_vias = true;
        opt.self_check = true;
        RouteResult r = route_board(b, opt);
        CHECK(r.connections_routed == 3);
        CHECK(r.nets_dropped_by_verifier == 0);
        CHECK(r.work.self_check.occupancy == 0);
        CHECK(r.work.self_check.site_maps == 0);
        CHECK(r.work.self_check.net_boxes == 0);
        CHECK(verify_routes(b, r, opt).empty());
        for (const auto& va : r.nets[static_cast<std::size_t>(nVia)].vias)
            for (const auto& vb : r.nets[static_cast<std::size_t>(nViaB)].vias)
                CHECK(norm(va.pos - vb.pos) >= 1100.0 - 1e-3);
    }

    SECTION("R2 #7: unset min_stagger_um applies hole_to_hole_um fallback against fixed adjacent micro-via") {
        Board b = make_multilayer_board(4);
        const int n0 = add_net(b, "STAG_FIX", 180, 120);
        const int u01 = add_via_padstack(b, "U01", 200, 100, ViaKind::Micro, 0, 1);
        const int u12 = add_via_padstack(b, "U12", 200, 100, ViaKind::Micro, 1, 2);
        b.fixed_vias.push_back({n0, u01, {10000, 6000}});
        b.via_span_rules.allow_stacked_microvias = false;
        b.via_span_rules.min_stagger_um = 0.0;  // unset -> fallback max(200, 100 + 250) = 350 um

        RouterOptions opt = clean_opts();
        opt.hole_to_hole_um = 250.0;

        // Direct verifier check: 250 um spacing fails, 350 um passes.
        RouteResult r250;
        r250.nets.resize(1);
        r250.nets[0].vias.push_back({u12, {10250, 6000}});
        CHECK(!verify_routes(b, r250, opt).empty());

        RouteResult r350;
        r350.nets.resize(1);
        r350.nets[0].vias.push_back({u12, {10350, 6000}});
        CHECK(verify_routes(b, r350, opt).empty());

        // End-to-end router check: routed U12 stays >= 350 um from fixed U01.
        add_smd_pad(b, n0, "P1", "1", 1, {9500, 6000}, 240);
        add_smd_pad(b, n0, "P2", "1", 2, {12000, 6000}, 240);
        b.keepouts.push_back({Keepout::Kind::All, 3, Shape::rect(0, 0, 20000, 12000)});
        b.nets[0].via = -1;
        opt.grid_um = 250;
        opt.threads = 1;
        opt.allow_partial_vias = true;
        RouteResult rr = route_board(b, opt);
        REQUIRE(rr.connections_routed == 1);
        CHECK(rr.nets_dropped_by_verifier == 0);
        CHECK(verify_routes(b, rr, opt).empty());
        for (const auto& rv : rr.nets[0].vias) CHECK(norm(rv.pos - Vec2{10000, 6000}) >= 350.0 - 1e-3);
    }

    SECTION("R2 #8: backdrilled via avoids same-net fixed B.Cu copper and later same-net tracks avoid removed layers") {
        Board b = make_multilayer_board(4);
        const int n0 = add_net(b, "BD_NET", 200, 150);
        // Pad 0 on F.Cu, Pad 1 on In1.Cu; same-net fixed wire sits on B.Cu across x=[7000..11000], y=6000.
        add_smd_pad(b, n0, "U1", "1", 0, {5000, 6000}, 300);
        add_smd_pad(b, n0, "U2", "1", 1, {15000, 6000}, 300);
        b.fixed_wires.push_back({n0, 3, 400, {{7000, 6000}, {11000, 6000}}});
        // Add a 3rd pad on B.Cu at (16000, 8000) and a 4th pad on B.Cu at (4000, 8000) to force a
        // later same-net B.Cu connection that must route around any backdrilled via's removed B.Cu footprint.
        add_smd_pad(b, n0, "U3", "1", 3, {16000, 8000}, 300);
        add_smd_pad(b, n0, "U4", "1", 3, {4000, 8000}, 300);
        // Only a backdrilled 0-3 (backdrill 2-3, eff 0-1) via connects F.Cu to In1.Cu, plus a blind 1-3 for B.Cu.
        const int bd = add_via_padstack(b, "BD_03_23", 400, 200, ViaKind::Through, 0, 3, false, 2, 3);
        add_via_padstack(b, "BL_1_3", 400, 200, ViaKind::Blind, 1, 3);
        b.nets[0].via = bd;
        b.via_span_rules.backdrill_allowed = true;

        RouterOptions opt = clean_opts();
        opt.grid_um = 250;
        opt.threads = 1;
        opt.allow_partial_vias = true;
        RouteResult r = route_board(b, opt);
        CHECK(r.connections_routed == 3);
        CHECK(r.nets_dropped_by_verifier == 0);
        CHECK(verify_routes(b, r, opt).empty());
        CHECK(validate_via_span_rules(b, r).empty());
        CHECK(krtest::copper_connected(b, r, 0));
    }
}

TEST_CASE("PR #246 Round-2 review regressions: atomic micro-via stacks, barrel targets, spatial index, prev_via (#9-#14)",
          "[via_spans][router]") {
    SECTION("R2 #9: stacked micro-via (UV_0_1 + UV_1_2) crosses In1.Cu WireKeepout with zero intermediate track stamp") {
        Board b = make_multilayer_board(4);
        const int n0 = add_net(b, "STACK_WIREKO", 200, 150);
        add_smd_pad(b, n0, "U1", "1", 0, {3000, 6000}, 300);   // F.Cu
        add_smd_pad(b, n0, "U2", "1", 2, {17000, 6000}, 300);  // In2.Cu
        // Full-board WireKeepout on In1.Cu forbids ANY track on In1.Cu (only concentric micro-via
        // stacking is legal!), and full-board All keepout on B.Cu forbids through-vias.
        b.keepouts.push_back({Keepout::Kind::Wire, 1, Shape::rect(0, 0, 20000, 12000)});
        b.keepouts.push_back({Keepout::Kind::All, 3, Shape::rect(0, 0, 20000, 12000)});
        add_via_padstack(b, "UV_0_1", 240, 100, ViaKind::Micro, 0, 1);
        add_via_padstack(b, "UV_1_2", 240, 100, ViaKind::Micro, 1, 2);
        b.via_span_rules.allow_stacked_microvias = true;
        b.via_span_rules.max_stacked_microvias = 2;
        b.nets[0].via = -1;

        RouterOptions opt = clean_opts();
        opt.grid_um = 250;
        opt.threads = 1;
        opt.allow_partial_vias = true;
        opt.self_check = true;
        RouteResult r = route_board(b, opt);
        REQUIRE(r.connections_routed == 1);
        CHECK(r.nets_dropped_by_verifier == 0);
        CHECK(r.microvias_placed >= 2);
        CHECK(r.work.self_check.occupancy == 0);
        CHECK(r.work.self_check.site_maps == 0);
        CHECK(r.work.self_check.net_boxes == 0);
        CHECK(verify_routes(b, r, opt).empty());
        CHECK(validate_via_span_rules(b, r).empty());
        CHECK(krtest::copper_connected(b, r, 0));

        // Also test the ascending layer direction (source on F.Cu, target on In2.Cu -> l0 < l1).
        Board b_asc = make_multilayer_board(4);
        const int n_asc = add_net(b_asc, "STACK_ASC", 200, 150);
        add_smd_pad(b_asc, n_asc, "U2", "1", 2, {17000, 6000}, 300);  // pad 0 (tree root) on In2.Cu
        add_smd_pad(b_asc, n_asc, "U1", "1", 0, {3000, 6000}, 300);   // pad 1 (A* source) on F.Cu
        b_asc.keepouts.push_back({Keepout::Kind::Wire, 1, Shape::rect(0, 0, 20000, 12000)});
        b_asc.keepouts.push_back({Keepout::Kind::All, 3, Shape::rect(0, 0, 20000, 12000)});
        add_via_padstack(b_asc, "UV_0_1", 240, 100, ViaKind::Micro, 0, 1);
        add_via_padstack(b_asc, "UV_1_2", 240, 100, ViaKind::Micro, 1, 2);
        b_asc.via_span_rules.allow_stacked_microvias = true;
        b_asc.via_span_rules.max_stacked_microvias = 2;
        b_asc.nets[0].via = -1;
        RouterOptions opt_asc = opt;
        opt_asc.prune_unroutable = true;
        RouteResult r_asc = route_board(b_asc, opt_asc);
        REQUIRE(r_asc.connections_routed == 1);
        CHECK(r_asc.microvias_placed >= 2);
        CHECK(verify_routes(b_asc, r_asc, opt_asc).empty());
        CHECK(krtest::copper_connected(b_asc, r_asc, 0));
    }

    SECTION("R2 #10: cheaper non-stackable BL_0_1 never dominates and hides legal UV_0_1 + UV_1_2 stack") {
        Board b = make_multilayer_board(4);
        const int n0 = add_net(b, "NO_DOM_STACK", 200, 150);
        add_smd_pad(b, n0, "U1", "1", 0, {3000, 6000}, 300);   // F.Cu
        add_smd_pad(b, n0, "U2", "1", 2, {17000, 6000}, 300);  // In2.Cu
        // In1.Cu is completely blocked for planar tracks by a WireKeepout; B.Cu blocked for through-vias.
        // BL_0_1 is cheaper than UV_0_1, so without atomic stack transitions BL_0_1 would dominate In1.Cu!
        b.keepouts.push_back({Keepout::Kind::Wire, 1, Shape::rect(0, 0, 20000, 12000)});
        b.keepouts.push_back({Keepout::Kind::All, 3, Shape::rect(0, 0, 20000, 12000)});
        add_via_padstack(b, "BL_0_1", 320, 140, ViaKind::Blind, 0, 1);
        add_via_padstack(b, "UV_0_1", 240, 100, ViaKind::Micro, 0, 1);
        add_via_padstack(b, "UV_1_2", 240, 100, ViaKind::Micro, 1, 2);
        b.via_span_rules.allow_stacked_microvias = true;
        b.via_span_rules.max_stacked_microvias = 2;
        b.nets[0].via = -1;

        RouterOptions opt = clean_opts();
        opt.grid_um = 250;
        opt.threads = 1;
        opt.allow_partial_vias = true;
        opt.blind_via_cost_mult = 0.5;   // cheaper than micro-via!
        opt.microvia_cost_mult = 1.5;
        RouteResult r = route_board(b, opt);
        REQUIRE(r.connections_routed == 1);
        CHECK(r.nets_dropped_by_verifier == 0);
        CHECK(r.microvias_placed >= 2);
        CHECK(verify_routes(b, r, opt).empty());
        CHECK(validate_via_span_rules(b, r).empty());
        CHECK(krtest::copper_connected(b, r, 0));
    }

    SECTION("R2 #11: intermediate-layer pad joins existing committed via barrel directly") {
        Board b = make_multilayer_board(4);
        const int n0 = add_net(b, "BARREL_JOIN", 200, 150);
        // Pads 0 (F.Cu) and 1 (B.Cu) force a single through-via inside a tiny 1-cell keepout window
        // at (10000, 6000). Pad 2 on In1.Cu can ONLY reach the net by tapping that barrel on In1.Cu!
        add_smd_pad(b, n0, "P0", "1", 0, {4000, 6000}, 300);
        add_smd_pad(b, n0, "P1", "1", 3, {16000, 6000}, 300);
        add_smd_pad(b, n0, "P2", "1", 1, {10000, 9500}, 300);
        // ViaKeepout everywhere on the board except a small pocket around (10000, 6000) so only ONE via fits.
        b.keepouts.push_back({Keepout::Kind::Via, -1, Shape::rect(0, 0, 9500, 12000)});
        b.keepouts.push_back({Keepout::Kind::Via, -1, Shape::rect(10500, 0, 20000, 12000)});
        b.keepouts.push_back({Keepout::Kind::Via, -1, Shape::rect(9500, 0, 10500, 5500)});
        b.keepouts.push_back({Keepout::Kind::Via, -1, Shape::rect(9500, 6500, 10500, 12000)});

        const int th = add_via_padstack(b, "TH_0_3", 400, 200, ViaKind::Through, 0, 3);
        b.nets[0].via = th;

        RouterOptions opt = clean_opts();
        opt.grid_um = 250;
        opt.threads = 1;
        opt.allow_partial_vias = true;
        RouteResult r = route_board(b, opt);
        REQUIRE(r.connections_routed == 2);
        CHECK(r.nets_dropped_by_verifier == 0);
        CHECK(r.nets[0].vias.size() == 1);
        CHECK(verify_routes(b, r, opt).empty());
        CHECK(krtest::copper_connected(b, r, 0));
    }

    SECTION("R2 #13 & #14: spatial-block partial via index + O(vias) prev_via_node chain stay exact in flat and paged modes") {
        Board b = make_multilayer_board(4);
        const int uv01 = add_via_padstack(b, "UV01", 240, 100, ViaKind::Micro, 0, 1);
        const int uv12 = add_via_padstack(b, "UV12", 240, 100, ViaKind::Micro, 1, 2);
        const int uv23 = add_via_padstack(b, "UV23", 240, 100, ViaKind::Micro, 2, 3);
        (void)uv01;
        (void)uv12;
        (void)uv23;
        // Multi-net serpentine barriers forcing multiple layer hops along long paths.
        b.keepouts.push_back({Keepout::Kind::All, 0, Shape::rect(6000, 0, 6500, 12000)});
        b.keepouts.push_back({Keepout::Kind::All, 1, Shape::rect(10000, 0, 10500, 12000)});
        b.keepouts.push_back({Keepout::Kind::All, 2, Shape::rect(14000, 0, 14500, 12000)});
        for (int i = 0; i < 6; ++i) {
            const int ni = add_net(b, "SP_" + std::to_string(i), 180, 140);
            b.nets[static_cast<std::size_t>(ni)].via = -1;
            add_smd_pad(b, ni, "L", std::to_string(i + 1), 0, {2500.0, 2000.0 + i * 1600.0}, 260);
            add_smd_pad(b, ni, "R", std::to_string(i + 1), 3, {17500.0, 2000.0 + i * 1600.0}, 260);
        }

        RouterOptions opt = clean_opts();
        opt.grid_um = 250;
        opt.threads = 2;
        opt.allow_partial_vias = true;
        opt.self_check = true;
        RouteResult r_flat = route_board(b, opt);
        CHECK(r_flat.connections_routed == 6);
        CHECK(r_flat.nets_dropped_by_verifier == 0);
        CHECK(r_flat.work.self_check.occupancy == 0);
        CHECK(r_flat.work.self_check.site_maps == 0);
        CHECK(r_flat.work.self_check.net_boxes == 0);
        CHECK(verify_routes(b, r_flat, opt).empty());

        RouterOptions opt_paged = opt;
        opt_paged.force_paged_scratch = true;
        RouteResult r_paged = route_board(b, opt_paged);
        CHECK(r_paged.scratch_tiles.scratch_mode == "paged");
        CHECK(r_paged.expansions == r_flat.expansions);
        CHECK(r_paged.work.self_check.occupancy == 0);
        CHECK(r_paged.work.self_check.site_maps == 0);
        CHECK(r_paged.work.self_check.net_boxes == 0);
        CHECK(verify_routes(b, r_paged, opt_paged).empty());
    }
}

TEST_CASE("PR #246 Round-2b review regressions: incremental spans, backdrill span_layers, legacy top/bot, 32-bit index, stagger tightening (#16-#25)",
          "[via_spans][router][kicad_pcb]") {
    SECTION("R2b #1: incremental add_existing_terms uses resolved fixed-via span, never fake B.Cu target") {
        Board b = make_multilayer_board(4);
        const int n0 = add_net(b, "INC_PARTIAL", 200, 150);
        add_smd_pad(b, n0, "U1", "1", 0, {5000, 6000}, 300);   // F.Cu
        add_smd_pad(b, n0, "U2", "1", 3, {12000, 6000}, 300);  // B.Cu
        const int ps_th = add_via_padstack(b, "TH_0_3", 450, 200, ViaKind::Through, 0, 3);
        // Fixed via uses TH_0_3 padstack (top=0, bot=3) with per-instance span override 0-1 (F.Cu-In1.Cu).
        // Existing wire connects U1 on F.Cu to the fixed via at (8000, 6000).
        b.fixed_wires.push_back({n0, 0, 200, {{5000, 6000}, {8000, 6000}}});
        FixedVia fv;
        fv.net = n0;
        fv.padstack = ps_th;
        fv.pos = {8000, 6000};
        fv.kind = ViaKind::Blind;
        fv.layer_from = 0;
        fv.layer_to = 1;
        b.fixed_vias.push_back(fv);
        // Block ALL vias everywhere on the board: U2 (on B.Cu) CANNOT connect to the 0-1 fixed via!
        b.keepouts.push_back({Keepout::Kind::Via, -1, Shape::rect(0, 0, 20000, 12000)});
        b.nets[0].via = ps_th;

        RouterOptions opt = clean_opts();
        opt.grid_um = 250;
        opt.threads = 1;
        opt.incremental = 1;
        opt.allow_partial_vias = true;
        RouteResult r = route_board(b, opt);
        // Must NOT falsely report connected by terminating on a nonexistent B.Cu barrel at (8000, 6000)!
        CHECK(r.connections_routed == 0);
        CHECK(!krtest::copper_connected(b, r, 0, /*existing=*/true));

        // Also test padstack-level blind fixed via (no per-instance override) with a pad on In1.Cu:
        // incremental terms expose In1.Cu (electrical span 0-1) so U2_IN1 connects directly!
        Board b2 = make_multilayer_board(4);
        const int n2 = add_net(b2, "INC_BLIND_PS", 200, 150);
        add_smd_pad(b2, n2, "U1", "1", 0, {5000, 6000}, 300);
        add_smd_pad(b2, n2, "U2", "1", 1, {12000, 6000}, 300);
        const int ps_bl = add_via_padstack(b2, "BL_0_1", 450, 200, ViaKind::Blind, 0, 1);
        b2.fixed_wires.push_back({n2, 0, 200, {{5000, 6000}, {8000, 6000}}});
        b2.fixed_vias.push_back({n2, ps_bl, {8000, 6000}});
        b2.keepouts.push_back({Keepout::Kind::Via, -1, Shape::rect(0, 0, 20000, 12000)});
        b2.nets[0].via = -1;
        RouteResult r2 = route_board(b2, opt);
        CHECK(r2.connections_routed == 1);
        CHECK(verify_routes(b2, r2, opt).empty());
        CHECK(krtest::copper_connected(b2, r2, 0, /*existing=*/true));
    }

    SECTION("R2b #2 & #3: backdrill shortens KiCadVia::span_layers and make_kicad_via matches write_ses legacy top<bot") {
        Board b = make_multilayer_board(4);
        const int n0 = add_net(b, "SIG_META", 200, 150);
        const int ps_bd = add_via_padstack(b, "BD_03_23", 500, 250, ViaKind::Through, 0, 3, false, 2, 3);
        KiCadVia v_bd = make_kicad_via(b, n0, ps_bd, {5000, 6000}, /*flip_y=*/false);
        CHECK(v_bd.via_type == "through");
        CHECK(v_bd.start_layer == "F.Cu");
        CHECK(v_bd.end_layer == "B.Cu");
        CHECK(v_bd.backdrill_start_layer == "In2.Cu");
        CHECK(v_bd.backdrill_end_layer == "B.Cu");
        // Electrical copper span_layers must be shortened to F.Cu & In1.Cu only!
        REQUIRE(v_bd.span_layers.size() == 2);
        CHECK(v_bd.span_layers[0] == "F.Cu");
        CHECK(v_bd.span_layers[1] == "In1.Cu");

        // Round-trip through read_kicad_pcb() must ALSO shorten span_layers to F.Cu & In1.Cu!
        const std::string base_text =
            "(kicad_pcb (version 20260206) (generator \"pcbnew\")\n"
            "\t(layers\n"
            "\t\t(0 \"F.Cu\" signal)\n"
            "\t\t(1 \"In1.Cu\" signal)\n"
            "\t\t(2 \"In2.Cu\" signal)\n"
            "\t\t(31 \"B.Cu\" signal)\n"
            "\t)\n"
            "\t(net 0 \"\")\n"
            "\t(net 1 \"SIG_META\")\n"
            ")\n";
        KiCadPcb base = read_kicad_pcb(base_text);
        KiCadEditSet edits;
        edits.add_vias.push_back(v_bd);
        const KiCadPcb rt = read_kicad_pcb(base.write_with_edits(edits));
        REQUIRE(rt.vias.size() == 1);
        CHECK(rt.vias[0].start_layer == "F.Cu");
        CHECK(rt.vias[0].end_layer == "B.Cu");
        CHECK(rt.vias[0].backdrill_start_layer == "In2.Cu");
        CHECK(rt.vias[0].backdrill_end_layer == "B.Cu");
        REQUIRE(rt.vias[0].span_layers.size() == 2);
        CHECK(rt.vias[0].span_layers[0] == "F.Cu");
        CHECK(rt.vias[0].span_layers[1] == "In1.Cu");

        // R2b #3: legacy DSN partial-span padstack (kind=Through, layer_from/to=-1, top=0, bot=1)
        // matches write_ses() as a F.Cu-In1.Cu blind via, while default 0/0 remains full-stack through.
        ViaPadstack vp_leg;
        vp_leg.name = "DSN_LEG_0_1";
        vp_leg.diameter = 320;
        vp_leg.drill = 140;
        vp_leg.top = 0;
        vp_leg.bot = 1;
        vp_leg.kind = ViaKind::Through;
        vp_leg.layer_from = -1;
        vp_leg.layer_to = -1;
        b.vias.push_back(vp_leg);
        const int ps_leg = static_cast<int>(b.vias.size()) - 1;
        const KiCadVia v_leg = make_kicad_via(b, n0, ps_leg, {8000, 6000}, /*flip_y=*/false);
        CHECK(v_leg.via_type == "blind");
        CHECK(v_leg.start_layer == "F.Cu");
        CHECK(v_leg.end_layer == "In1.Cu");
        REQUIRE(v_leg.span_layers.size() == 2);

        ViaPadstack vp_def00;
        vp_def00.name = "DEF_0_0";
        vp_def00.diameter = 500;
        vp_def00.drill = 250;
        vp_def00.top = 0;
        vp_def00.bot = 0;
        b.vias.push_back(vp_def00);
        const int ps_def00 = static_cast<int>(b.vias.size()) - 1;
        const KiCadVia v_def00 = make_kicad_via(b, n0, ps_def00, {9000, 6000}, /*flip_y=*/false);
        CHECK(v_def00.via_type == "through");
        CHECK(v_def00.start_layer == "F.Cu");
        CHECK(v_def00.end_layer == "B.Cu");
        CHECK(v_def00.span_layers.size() == 4);
    }

    SECTION("R2b #4: allow_partial_vias + cleanup preserves validated padstacks") {
        Board b = make_multilayer_board(4);
        const int n0 = add_net(b, "CLN_UV", 200, 150);
        add_smd_pad(b, n0, "U1", "1", 0, {3000, 6000}, 300);
        add_smd_pad(b, n0, "U2", "1", 2, {17000, 6000}, 300);
        b.keepouts.push_back({Keepout::Kind::Wire, 1, Shape::rect(0, 0, 20000, 12000)});
        b.keepouts.push_back({Keepout::Kind::All, 3, Shape::rect(0, 0, 20000, 12000)});
        add_via_padstack(b, "UV_0_1", 240, 100, ViaKind::Micro, 0, 1);
        add_via_padstack(b, "UV_1_2", 240, 100, ViaKind::Micro, 1, 2);
        b.via_span_rules.allow_stacked_microvias = true;
        b.via_span_rules.max_stacked_microvias = 2;
        b.nets[0].via = -1;

        RouterOptions opt = clean_opts();
        opt.grid_um = 250;
        opt.threads = 1;
        opt.allow_partial_vias = true;
        opt.cleanup = true;
        opt.self_check = true;
        RouteResult r = route_board(b, opt);
        REQUIRE(r.connections_routed == 1);
        CHECK(r.nets_dropped_by_verifier == 0);
        CHECK(r.microvias_placed >= 2);
        CHECK(r.work.self_check.occupancy == 0);
        CHECK(r.work.self_check.site_maps == 0);
        CHECK(r.work.self_check.net_boxes == 0);
        CHECK(verify_routes(b, r, opt).empty());
        CHECK(validate_via_span_rules(b, r).empty());
        CHECK(krtest::copper_connected(b, r, 0));
    }

    SECTION("R2b #5: net assigned 700/300um through-via cannot borrow another class's 400/200um backdrilled through-via") {
        Board b = make_multilayer_board(4);
        const int nPwr = add_net(b, "PWR_BIG", 300, 150);
        add_smd_pad(b, nPwr, "P1", "1", 0, {3000, 6000}, 400);
        add_smd_pad(b, nPwr, "P2", "1", 1, {17000, 6000}, 400);
        const int th_big = add_via_padstack(b, "TH_700", 700, 300, ViaKind::Through, 0, 3);
        const int bd_small = add_via_padstack(b, "BD_400", 400, 200, ViaKind::Through, 0, 3, false, 2, 3);
        b.nets[static_cast<std::size_t>(nPwr)].via = th_big;
        b.via_span_rules.backdrill_allowed = true;

        RouterOptions opt = clean_opts();
        opt.grid_um = 250;
        opt.threads = 1;
        opt.allow_partial_vias = true;
        RouteResult r = route_board(b, opt);
        REQUIRE(r.connections_routed == 1);
        REQUIRE(!r.nets[0].vias.empty());
        for (const auto& rv : r.nets[0].vias) {
            CHECK(rv.padstack == th_big);
            CHECK(rv.padstack != bd_small);
        }
    }

    SECTION("R2b #6: 32-bit partial-via transition storage handles padstack indices >= 32768 without overflow") {
        Board b = make_multilayer_board(4);
        const int n0 = add_net(b, "HIGH_IDX", 200, 150);
        add_smd_pad(b, n0, "U1", "1", 0, {3000, 6000}, 300);
        add_smd_pad(b, n0, "U2", "1", 1, {17000, 6000}, 300);
        b.keepouts.push_back({Keepout::Kind::All, 3, Shape::rect(0, 0, 20000, 12000)});
        // Populate 32,800 dummy zero-diameter padstacks (filtered out) followed by a valid blind via at index 32800.
        b.vias.resize(32800);
        const int ps_hi = add_via_padstack(b, "BL_HI_32800", 300, 120, ViaKind::Blind, 0, 1);
        REQUIRE(ps_hi == 32800);
        b.nets[0].via = -1;

        RouterOptions opt = clean_opts();
        opt.grid_um = 250;
        opt.threads = 1;
        opt.allow_partial_vias = true;
        RouteResult r = route_board(b, opt);
        REQUIRE(r.connections_routed == 1);
        CHECK(r.nets_dropped_by_verifier == 0);
        REQUIRE(!r.nets[0].vias.empty());
        CHECK(r.nets[0].vias[0].padstack == 32800);
        CHECK(verify_routes(b, r, opt).empty());
        CHECK(krtest::copper_connected(b, r, 0));
    }

    SECTION("R2b #7: min_stagger_um tightens and never relaxes hole_to_hole_um in router and verifier") {
        Board b = make_multilayer_board(4);
        const int n0 = add_net(b, "STAG_TIGHT", 180, 120);
        const int u01 = add_via_padstack(b, "U01", 200, 100, ViaKind::Micro, 0, 1);
        const int u12 = add_via_padstack(b, "U12", 200, 100, ViaKind::Micro, 1, 2);
        b.via_span_rules.allow_stacked_microvias = false;
        b.via_span_rules.min_stagger_um = 200.0;  // smaller than hole-to-hole (100 + 250 = 350 um)!

        RouterOptions opt = clean_opts();
        opt.hole_to_hole_um = 250.0;

        // Verifier: routed vs routed at 250 um MUST fail (needs >= 350 um); 350 um passes.
        RouteResult rr_bad;
        rr_bad.nets.resize(1);
        rr_bad.nets[0].vias.push_back({u01, {10000, 6000}});
        rr_bad.nets[0].vias.push_back({u12, {10250, 6000}});
        CHECK(!verify_routes(b, rr_bad, opt).empty());

        RouteResult rr_ok;
        rr_ok.nets.resize(1);
        rr_ok.nets[0].vias.push_back({u01, {10000, 6000}});
        rr_ok.nets[0].vias.push_back({u12, {10350, 6000}});
        CHECK(verify_routes(b, rr_ok, opt).empty());

        // Router: staggered F.Cu -> In1.Cu -> In2.Cu must separate U01 and U12 by >= 350 um.
        add_smd_pad(b, n0, "P1", "1", 0, {3000, 6000}, 260);
        add_smd_pad(b, n0, "P2", "1", 2, {17000, 6000}, 260);
        b.keepouts.push_back({Keepout::Kind::All, 3, Shape::rect(0, 0, 20000, 12000)});
        b.nets[0].via = -1;
        opt.grid_um = 250;
        opt.threads = 1;
        opt.allow_partial_vias = true;
        RouteResult r = route_board(b, opt);
        REQUIRE(r.connections_routed == 1);
        CHECK(r.nets_dropped_by_verifier == 0);
        CHECK(verify_routes(b, r, opt).empty());
        REQUIRE(r.nets[0].vias.size() >= 2);
        CHECK(norm(r.nets[0].vias[0].pos - r.nets[0].vias[1].pos) >= 350.0 - 1e-3);
    }

    SECTION("R2b #8: weighted A* final-path stack-depth re-check blocks 3-deep stacks with fixed micro-vias") {
        Board b = make_multilayer_board(4);
        const int n0 = add_net(b, "WEIGHTED_STACK", 180, 140);
        const int u01 = add_via_padstack(b, "U01", 240, 100, ViaKind::Micro, 0, 1);
        const int u12 = add_via_padstack(b, "U12", 240, 100, ViaKind::Micro, 1, 2);
        const int u23 = add_via_padstack(b, "U23", 240, 100, ViaKind::Micro, 2, 3);
        (void)u12;
        (void)u23;
        add_smd_pad(b, n0, "P1", "1", 1, {3000, 6000}, 260);
        add_smd_pad(b, n0, "P2", "1", 3, {17000, 6000}, 260);
        add_smd_pad(b, n0, "P3", "1", 2, {10000, 9000}, 260);
        b.fixed_vias.push_back({n0, u01, {10000, 6000}});
        b.via_span_rules.allow_stacked_microvias = true;
        b.via_span_rules.max_stacked_microvias = 2;
        DrillPairRule mr;
        mr.kind = ViaKind::Micro;
        mr.layer_from = 0;
        mr.layer_to = 1;
        mr.allow_stacked = true;
        mr.max_stacked_microvias = 2;
        b.via_span_rules.drill_pairs = {mr};
        b.nets[0].via = -1;

        RouterOptions opt = clean_opts();
        opt.grid_um = 250;
        opt.threads = 1;
        opt.astar_weight = 2.0;  // weighted A* can re-open nodes
        opt.allow_partial_vias = true;
        RouteResult r = route_board(b, opt);
        REQUIRE(r.connections_routed == 2);
        CHECK(r.nets_dropped_by_verifier == 0);
        CHECK(verify_routes(b, r, opt).empty());
        CHECK(validate_via_span_rules(b, r).empty());
        CHECK(krtest::copper_connected(b, r, 0));
    }
}

namespace {
void check_drilled_board(const std::string& text, const std::string& name) {
    static const auto cli = find_kicad_cli();
    if (cli.empty()) {
        CHECK_FALSE(require_live_kicad());
        return;
    }
    const auto dir = std::filesystem::temp_directory_path() / ("hr_item1047_" + name);
    std::filesystem::create_directories(dir);
    const auto board_file = dir / "routed.kicad_pcb";
    const auto report = dir / "drc.json";
    std::ofstream file(board_file, std::ios::binary);
    file << text;
    file.close();
    REQUIRE(file.good());
    const auto command = "\"" + cli + "\" pcb drc --format json --output \"" + report.string() + "\" \"" +
                         board_file.string() + "\"";
    REQUIRE(run_hidden_command(command) == 0);
    std::ifstream stream(report);
    std::ostringstream json;
    json << stream.rdbuf();
    INFO(json.str());
    CHECK(json.str().find("\"violations\": []") != std::string::npos);
    CHECK(json.str().find("\"unconnected_items\": []") != std::string::npos);
    stream.close();
    std::filesystem::remove(report);
    std::filesystem::remove(board_file);
    std::filesystem::remove(dir / "routed.kicad_prl");
    std::error_code ec;
    std::filesystem::remove(dir, ec);
}
}  // namespace

TEST_CASE("Native routing keeps the two drill operations on the same via", "[item1047][via_spans]") {
    const auto pcb = read_kicad_pcb_file(KR_SOURCE_DIR "/tests/fixtures/two_face_backdrill.kicad_pcb");
    const auto model = make_native_board_for_routing(read_kicad_input(pcb.raw_text, "two_face.kicad_pcb"));
    const Board& b = model.board;
    REQUIRE(b.fixed_vias.size() == 1);
    const auto& via = b.fixed_vias.front();
    const int sig = b.net_index("SIG"), link = b.net_index("LINK");
    REQUIRE(sig >= 0);
    REQUIRE(link >= 0);
    const auto& stack = b.vias.at(via.padstack);
    CHECK(stack.backdrill_from == 0);
    CHECK(stack.backdrill_to == 1);
    CHECK(stack.backdrill_diameter == 700);
    CHECK(stack.tertiary_from == 5);
    CHECK(stack.tertiary_to == 4);
    CHECK(stack.tertiary_diameter == 800);
    CHECK(effective_via_span(b, via) == LayerSpan{2, 3});
    REQUIRE(validate_via_span_rules(b).empty());
    KiCadEditSet remove;
    remove.remove_top_level_indices.push_back(pcb.vias.front().top_level_index);
    for (const auto& segment : pcb.segments) remove.remove_top_level_indices.push_back(segment.top_level_index);
    const auto bare = read_kicad_pcb(pcb.write_with_edits(remove));
    const InputCopper existing(pcb);
    CHECK(existing.removed_by(remove, pcb) == "SIG");
    CHECK(existing.has(pcb.vias.front()));
    CHECK(existing.has(pcb.segments.front()));
    CHECK(existing.removed_by({}, pcb).empty());

    auto opt = model.options();
    opt.grid_um = 250;
    opt.allow_partial_vias = true;
    opt.incremental = 1;
    auto round_trip = [&](int threads) {
        opt.threads = threads;
        auto result = route_board(b, opt);
        REQUIRE_FALSE(result.nets.at(link).wires.empty());
        CHECK(verify_routes(b, result, opt).empty());
        CHECK(krtest::copper_connected(b, result, sig, true));
        CHECK(krtest::copper_connected(b, result, link, true));
        CHECK(compute_stage_metrics(b, result, opt).drc_violations == 0);

        // Rebuild SIG from the native records. The output starts with no tracks or vias.
        Board routed = b;
        routed.fixed_vias.clear();
        routed.fixed_wires.clear();
        PlanStageContext ctx{routed, opt, result};
        import_tracks(ctx, pcb, InputCopper(bare), {"SIG"}, true);
        REQUIRE(result.nets.at(sig).vias.size() == 1);
        CHECK(result.nets.at(sig).vias.front().padstack == via.padstack);
        CHECK(verify_routes(routed, result, opt).empty());
        CHECK(krtest::copper_connected(routed, result, sig));
        CHECK(krtest::copper_connected(routed, result, link));
        return write_routed_kicad_pcb(routed, result, bare, true);
    };
    LiveViewServer view;
    opt.live_view = &view;
    const auto text = round_trip(1);
    const auto state = view.state_json();
    CHECK(state.find(",600,2,3]") != std::string::npos);
    opt.live_view = nullptr;
    CHECK(text == round_trip(4));
    const auto output = read_kicad_pcb(text);
    REQUIRE(output.vias.size() == 1);
    CHECK(existing.has(output.vias.front()));
    CHECK(read_via_cuts(output, 0) == ViaCuts{1, 4, 0.7, 0.8});
    CHECK(output.vias.front().span_layers == std::vector<std::string>{"In2.Cu", "In3.Cu"});

    check_drilled_board(text, "routed");
}

TEST_CASE("Track import distinguishes drill slots and tools on otherwise identical vias", "[item1047][via_spans]") {
    const auto input = read_kicad_pcb_file(KR_SOURCE_DIR "/tests/fixtures/two_face_backdrill.kicad_pcb");
    auto body = input.raw_text.substr(0, input.raw_text.find("  (via"));
    const auto bare = read_kicad_pcb(body + ")");
    const std::string top = "(backdrill (size 0.7) (layers F.Cu In1.Cu))";
    const std::string bottom = "(backdrill (size 0.8) (layers B.Cu In4.Cu))";
    const std::vector<std::string> cuts{
        "", top, bottom, top + "(tertiary_drill (size 0.8) (layers B.Cu In4.Cu))",
        top + "(tertiary_drill (size 0.9) (layers B.Cu In4.Cu))",
        bottom + "(tertiary_drill (size 0.7) (layers In1.Cu F.Cu))",
        top + "(tertiary_drill (size 0.8) (layers B.Cu B.Cu))",
        "(backdrill (size 0.7) (layers In1.Cu F.Cu))(tertiary_drill (size 0.8) (layers B.Cu In4.Cu))"};
    int x = 4;
    for (const auto& cut : cuts) {
        body += "(via (at " + std::to_string(x) + " 7) (size 0.6) (drill 0.3) (layers F.Cu B.Cu) (net SIG)" + cut + ")";
        x += 2;
    }
    const auto model = make_native_board_for_routing(read_kicad_input(body + ")", "slots.kicad_pcb"));
    const auto& b = model.board;
    const auto& pcb = model.pcb;
    const int net = b.net_index("SIG");
    REQUIRE(net >= 0);
    REQUIRE(b.fixed_vias.size() == cuts.size());
    auto opt = model.options();
    RouteResult result;
    PlanStageContext ctx{b, opt, result};
    import_tracks(ctx, pcb, InputCopper(bare), {"SIG"}, true);
    const auto& vias = result.nets.at(net).vias;
    REQUIRE(vias.size() == cuts.size());
    std::set<int> distinct;
    for (std::size_t i = 0; i < cuts.size(); ++i) {
        CHECK(vias[i].padstack == b.fixed_vias[i].padstack);
        const auto& stack = b.vias.at(vias[i].padstack);
        CHECK(stack.has_tertiary() == (i >= 3));
        CHECK(effective_via_span(b, stack) == pcb.vias[i].drill_geometry(pcb.copper_layer_names()).second);
        distinct.insert(vias[i].padstack);
    }
    CHECK(distinct.size() == cuts.size());
    const auto written = read_kicad_pcb(write_routed_kicad_pcb(b, result, bare, true));
    REQUIRE(written.vias.size() == cuts.size());
    for (std::size_t i = 0; i < cuts.size(); ++i)
        CHECK(read_via_cuts(written, i) == read_via_cuts(pcb, i));

    auto changed = pcb;
    changed.vias[3].tertiary_drill_size_um = 850;
    CHECK_FALSE(InputCopper(pcb).has(changed.vias[3]));
    CHECK_THROWS_AS(import_tracks(ctx, changed, InputCopper(pcb), {"SIG"}, true), std::invalid_argument);
    REQUIRE(vias.size() == cuts.size());
    CHECK(vias[3].padstack == b.fixed_vias[3].padstack);
    import_tracks(ctx, changed, InputCopper(pcb), {"SIG"}, false);
    CHECK(vias.size() == cuts.size());
    changed = pcb;
    changed.vias[1].backdrill_size_um = 750;
    CHECK_THROWS_AS(import_tracks(ctx, changed, InputCopper(pcb), {"SIG"}, true), std::invalid_argument);
    body.replace(body.find("size 0.9"), 8, "size 0.1");
    CHECK_THROWS_AS(make_native_board_for_routing(read_kicad_input(body + ")", "bad")), std::invalid_argument);
}

TEST_CASE("Two backdrills leave one plated interval and two independent hole envelopes", "[item1047][via_spans]") {
    auto b = make_multilayer_board(6);
    const int sig = add_net(b, "SIG"), other = add_net(b, "OTHER");
    const int ps = add_via_padstack(b, "two", 400, 200, ViaKind::Through, 0, 5, false, 0, 1);
    auto& stack = b.vias.at(ps);
    stack.backdrill_diameter = 500;
    stack.tertiary_from = 5;
    stack.tertiary_to = 4;
    stack.tertiary_diameter = 900;
    b.via_span_rules.backdrill_allowed = true;
    b.nets[sig].via = ps;
    auto opt = clean_opts();
    opt.allow_partial_vias = true;
    opt.grid_um = 250;
    RouteResult result;
    result.nets.resize(2);
    const Vec2 pos{10000, 6000};
    result.nets[sig].vias.push_back({ps, pos});
    CHECK(stack.drill_on({0, 1}) == 500);
    CHECK(stack.drill_on({2, 3}) == 200);
    CHECK(stack.drill_on({4, 5}) == 900);
    CHECK(stack.drill_on({1, 4}) == 900);
    SECTION("Each face has a separate clearance boundary for fixed and routed holes") {
        for (int layer : {0, 1, 4, 5}) {
            CAPTURE(layer);
            const double limit = layer < 2 ? 500 : 700;
            for (bool fixed : {false, true}) {
                CAPTURE(fixed);
                b.fixed_vias.clear();
                result.nets[sig].vias.clear();
                if (fixed) b.fixed_vias.push_back({sig, ps, pos, ViaKind::Through, 0, 5});
                else result.nets[sig].vias.push_back({ps, pos});
                auto& wires = result.nets[other].wires;
                wires = {{layer, 100, {{9000, pos.y + limit}, {11000, pos.y + limit}}}};
                CHECK(verify_routes(b, result, opt).empty());
                for (auto& pt : wires.front().pts) pt.y -= 1;
                CHECK_FALSE(verify_routes(b, result, opt).empty());
            }
        }
    }
    SECTION("Only tools on a common layer contribute to the hole pitch") {
        auto reversed = stack;
        std::swap(reversed.backdrill_diameter, reversed.tertiary_diameter);
        CHECK(stack.hole_pitch({0, 5}, reversed, {0, 5}) == 700);
        b.vias.push_back(reversed);
        result.nets[other].vias.push_back({1, {10950, 6000}});
        CHECK(verify_routes(b, result, opt).empty());
        result.nets[other].vias.front().pos.x -= 1;
        CHECK(has_violation(verify_routes(b, result, opt), "via holes too close"));
    }
    SECTION("Count the residual stub on each side") {
        b.via_span_rules.max_stub_layers = 0;
        for (int layer : {2, 3}) {
            result.nets[sig].wires = {{layer, 100, {pos, {12000, 6000}}}};
            CHECK(has_issue_code(validate_via_span_rules(b, result), "stub_span"));
        }
        result.nets[sig].wires.push_back({2, 100, {pos, {8000, 6000}}});
        CHECK(validate_via_span_rules(b, result).empty());
        for (int layer : {0, 1, 4, 5}) {
            result.nets[sig].wires.front().layer = layer;
            CHECK(has_issue_code(validate_via_span_rules(b, result), "backdrill_cuts_copper"));
        }
    }
    SECTION("Route between the two surviving layers") {
        add_smd_pad(b, sig, "J1", "1", 2, {3000, 6000});
        add_smd_pad(b, sig, "J2", "1", 3, {17000, 6000});
        for (int threads : {1, 4}) {
            opt.threads = threads;
            const auto routed = route_board(b, opt);
            REQUIRE(routed.connections_routed == 1);
            REQUIRE_FALSE(routed.nets[sig].vias.empty());
            CHECK(routed.nets[sig].vias.front().padstack == ps);
            CHECK(verify_routes(b, routed, opt).empty());
            CHECK(krtest::copper_connected(b, routed, sig));
            for (int layer : {1, 4}) {
                auto disconnected = routed;
                disconnected.nets[sig].wires.front().layer = layer;
                CHECK_FALSE(krtest::copper_connected(b, disconnected, sig));
            }
        }
    }
    SECTION("Reject a missing end, a duplicate face, an internal cut, an overlap or a single surviving foil") {
        const auto valid = stack;
        auto reject = [&] {
            CHECK_FALSE(effective_via_span(b, stack).valid(6));
            CHECK_FALSE(via_touches_layer(b, stack, 2));
            CHECK_FALSE(spans_overlap(effective_via_span(b, stack), {2, 3}));
            CHECK(has_issue_code(validate_via_span_rules(b, result), "invalid_backdrill"));
            CHECK_THROWS_AS(make_kicad_via(b, sig, ps, pos), std::invalid_argument);
            stack = valid;
        };
        for (const auto cut : {LayerSpan{-1, 5}, {0, 1}, {2, 4}, {1, 5}, {2, 5}, {3, 5}, {4, 6}}) {
            stack.tertiary_from = cut.from;
            stack.tertiary_to = cut.to;
            reject();
        }
        for (double tool : {0., 199., 700.0001, std::numeric_limits<double>::infinity()}) {
            stack.tertiary_diameter = tool;
            reject();
        }
        stack.backdrill_from = -1;
        stack.backdrill_to = -1;
        reject();
        stack.kind = ViaKind::Blind;
        CHECK_FALSE(effective_via_span(b, stack).valid(6));
        stack = valid;
        b.via_span_rules.backdrill_allowed = false;
        CHECK(has_issue_code(validate_via_span_rules(b), "backdrill_forbidden"));
    }
}

TEST_CASE("Imported copper reaches only the inner layers that still have plating", "[item1047][native_plan][verify]") {
    const auto source = read_kicad_pcb_file(KR_SOURCE_DIR "/tests/fixtures/two_face_backdrill.kicad_pcb");
    const auto header = source.raw_text.substr(0, source.raw_text.find("  (via"));
    const auto bare = read_kicad_pcb(header + ")");
    const std::string top = R"((backdrill (size 0.7) (layers "F.Cu" "In1.Cu")))";
    const std::string bottom = R"((backdrill (size 0.8) (layers "B.Cu" "In4.Cu")))";
    const std::string both = top + R"((tertiary_drill (size 0.8) (layers "B.Cu" "In4.Cu")))";
    for (const auto& cut : {top, bottom, both}) {
        for (int layer = 1; layer <= 4; ++layer) {
            CAPTURE(cut, layer);
            const bool plated = (layer != 1 || cut == bottom) && (layer != 4 || cut == top);
            const std::string probe = "In" + std::to_string(layer) + ".Cu";
            const std::string reference = layer == 2 ? "In3.Cu" : "In2.Cu";
            const auto text = header +
                R"((via (at 12 10) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") )" + cut + R"( (net "SIG"))
                (segment (start 5 10) (end 12 10) (width 0.2) (layer ")" + probe + R"(") (net "SIG"))
                (segment (start 12 10) (end 20 10) (width 0.2) (layer ")" + reference + R"(") (net "SIG"))
                (segment (start 5 20) (end 20 20) (width 0.2) (layer "F.Cu") (net "LINK"))))";
            auto model = make_native_board_for_routing(read_kicad_input(text, "probe.kicad_pcb"));
            auto& board = model.board;
            const int sig = board.net_index("SIG");
            REQUIRE(sig >= 0);
            auto options = model.options();
            RouteResult copper;
            copper.nets.resize(board.nets.size());
            CHECK(copper_connected(board, copper, sig, true) == plated);
            board.fixed_vias.clear();
            board.fixed_wires.clear();
            PlanStageContext context{board, options, copper};
            import_tracks(context, model.pcb, InputCopper(bare), {"SIG", "LINK"}, true);
            REQUIRE(copper.nets.at(sig).vias.size() == 1);
            CHECK(copper_connected(board, copper, sig) == plated);
            CHECK(verify_routes(board, copper, options).empty() == plated);
            if (!plated) continue;
            const auto output = write_routed_kicad_pcb(board, copper, bare, true);
            CHECK(read_via_cuts(read_kicad_pcb(output), 0) == read_via_cuts(model.pcb, 0));
            const std::string face = cut == top ? "top" : cut == bottom ? "bottom" : "both";
            check_drilled_board(output, face + probe);
        }
    }
}
