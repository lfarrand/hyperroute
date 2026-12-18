// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "kr/kicad_pcb.hpp"
#include "obstacles.hpp"

using namespace kr;
using Catch::Approx;

namespace {
Board two_nets() {
    Board b;
    b.layers = {{"F.Cu", true}, {"In1.Cu", true}, {"B.Cu", true}};
    b.nets.resize(2);
    b.nets[0].name = "A";
    b.nets[1].name = "B";
    b.nets[0].clearance = 100;
    b.nets[1].clearance = 200;
    return b;
}

RouteResult single_track() {
    RouteResult r;
    r.nets.resize(2);
    r.nets[0].wires.push_back({0, 200, {{0, 0}, {1000, 0}}});
    return r;
}

void check_metrics(const Board& b, const RouteResult& r, double ratio, double share, const RouterOptions& opt = {}) {
    const auto m = detail::clearance_metrics(b, r, opt);
    REQUIRE(m.clearance_min_ratio.has_value());
    REQUIRE(m.tight_segment_share.has_value());
    CHECK(*m.clearance_min_ratio == Approx(ratio));
    CHECK(*m.tight_segment_share == Approx(share));
}
}  // namespace

TEST_CASE("clearance_min_ratio uses copper edges and the largest applicable floor", "[clearance_metrics]") {
    auto b = two_nets();
    auto r = single_track();
    // The nearest copper lies 300 um from the round end of the track.
    b.fixed_wires.push_back({1, 0, 200, {{1300, 400}, {2000, 400}}});
    check_metrics(b, r, 1.5, 0);
    RouterOptions opt;
    opt.min_clearance_um = 300;
    opt.clearance_margin_um = 40;
    opt.routed_margin_um = 30;
    check_metrics(b, r, 1, 1, opt);
    opt.keep_away_rules = {{"separation", {KeepAwaySelector::Kind::Net, "A"},
                           {KeepAwaySelector::Kind::Net, "B"}, 400, 0, 0}};
    check_metrics(b, r, 0.75, 1, opt);
    // A different pad has a larger gap but a smaller ratio. Ignore its hole.
    b.pad_clearances.push_back({"pad", 1, 800, {{0, Shape::rect(0, 600, 800, 700)}},
                                {Shape::circle({500, 0}, 100)}});
    check_metrics(b, r, 0.625, 1);
}

TEST_CASE("tight_segment_share counts each applicable segment once at the inclusive limit", "[clearance_metrics]") {
    auto b = two_nets();
    auto r = single_track();
    r.nets[1].wires.push_back({0, 400, {{0, 520}, {1000, 520}}});
    r.nets[0].wires.push_back({0, 200, {{0, 2000}, {0, 2000}, {1000, 2000}}});
    r.nets[0].wires.push_back({1, 200, {{0, 520}, {1000, 520}}});
    check_metrics(b, r, 1.1, 2.0 / 3);
    for (auto& pt : r.nets[1].wires[0].pts) pt.y += 0.001;
    check_metrics(b, r, 1.100005, 0);
    for (auto& pt : r.nets[1].wires[0].pts) pt.y = 0;
    check_metrics(b, r, 0, 2.0 / 3);
    b.fixed_wires.push_back({1, 0, 100, {{0, 200}, {500, 200}}});
    check_metrics(b, r, 0, 2.0 / 3);
}

TEST_CASE("clearance excludes removed copper and respects via spans", "[clearance_metrics]") {
    auto b = two_nets();
    auto r = single_track();
    b.fixed_wires.push_back({1, 0, 200, {{0, 0}, {5000, 0}}});
    r.fixed_wire_removed = {1};
    r.fixed_wire_kept_parts.push_back({0, {1, 0, 200, {{2000, 0}, {5000, 0}}}});
    auto& via = b.vias.emplace_back();
    via.diameter = 600;
    via.drill = 300;
    via.kind = ViaKind::Blind;
    via.layer_from = 1;
    via.layer_to = 2;
    r.nets[1].vias.push_back({0, {500, 610}});
    check_metrics(b, r, 4, 0);
    via.layer_from = 0;
    via.layer_to = 1;
    check_metrics(b, r, 1.05, 1);
    // A pad without a net applies on every layer. Its clearance is the board default.
    b.default_clearance = 300;
    b.pads.push_back({"J1", "1", -1, {500, -500}, {{-1, Shape::circle({500, -500}, 100)}}});
    check_metrics(b, r, 1, 1);
}

TEST_CASE("clearance measures a fixed copper zone at its window", "[clearance_metrics]") {
    auto b = two_nets();
    auto r = single_track();
    b.planes.push_back({1, 0, {{-1000, -1000}, {2000, -1000}, {2000, 1000}, {-1000, 1000}},
                        {{{-500, -300}, {1500, -300}, {1500, 300}, {-500, 300}}}});
    RouterOptions opt;
    CHECK_FALSE(detail::clearance_metrics(b, r, opt).clearance_min_ratio);
    opt.obstacle_zones = true;
    check_metrics(b, r, 1, 1, opt);
    // The zone permits vias if it contains a through-hole pad on another net.
    b.pads.push_back({"J1", "1", 0, {-700, 0}, {{-1, Shape::circle({-700, 0}, 50)}}});
    check_metrics(b, r, 1, 1, opt);
    b.planes[0].net = 0;
    CHECK_FALSE(detail::clearance_metrics(b, r, opt).tight_segment_share);
}

TEST_CASE("clearance includes a remote pair with a custom clearance rule", "[clearance_metrics]") {
    const auto pcb = read_kicad_pcb(R"PCB((kicad_pcb (version 20241229) (generator "pcbnew")
        (layers (0 "F.Cu" signal) (31 "B.Cu" signal))
        (net 0 "") (net 1 "A") (net 2 "B")))PCB");
    DruEngineConfig cfg;
    cfg.raw_dru_text = R"DRU((version 1)
        (rule "AB" (condition "A.NetName == 'A' && B.NetName == 'B'") (constraint clearance (min 2mm))))DRU";
    auto engine = DruRuleEngine::compile(pcb, {}, cfg);
    REQUIRE(engine.ok());
    auto b = two_nets();
    auto r = single_track();
    b.fixed_wires.push_back({1, 0, 200, {{0, 3200}, {1000, 3200}}});
    r.nets[0].wires.push_back({0, 200, {{0, 900}, {1000, 900}}});
    RouterOptions opt;
    opt.dru_engine = &engine;
    check_metrics(b, r, 1.05, 0.5, opt);
}

TEST_CASE("clearance has no value without a positive rule and foreign copper", "[clearance_metrics]") {
    auto b = two_nets();
    auto r = single_track();
    auto absent = [&] {
        const auto m = detail::clearance_metrics(b, r, {});
        CHECK_FALSE(m.clearance_min_ratio);
        CHECK_FALSE(m.tight_segment_share);
    };
    absent();
    b.fixed_wires.push_back({0, 0, 100, {{0, 0}, {1000, 0}}});
    b.fixed_wires.push_back({1, 1, 100, {{0, 0}, {1000, 0}}});
    absent();
    b.nets[0].clearance = 0;
    b.nets[1].clearance = 0;
    b.fixed_wires.push_back({1, 0, 200, {{0, 500}, {1000, 500}}});
    absent();
    b.nets[1].clearance = 100;
    check_metrics(b, r, 3, 0);
    r.nets[0].wires.clear();
    absent();
    r.nets.clear();
    absent();
}
