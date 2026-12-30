// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/harness_3d_router.hpp"
#include "strict_json.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <stdexcept>

namespace {
using H = kr::Harness3dRouter;
using Signal = H::Signal;
using Hazard = H::Hazard;
using Cover = H::Cover;
using Catch::Matchers::WithinAbs;

H::Enclosure fixture() {
    H::Enclosure e;
    e.interior = {{0, 0, 0}, {240, 140, 120}};
    e.nodes = {{"a", {20, 40, 40}}, {"b", {220, 40, 40}}};
    e.packing = {{1, 1}, {2, 0.5}};
    e.branches["trunk"] = {{"a"}, {"b"}, {{2}}};
    return e;
}

bool failed(const H::Result& r, const std::string& code, const std::string& branch = "trunk") {
    REQUIRE_FALSE(r.ok());
    REQUIRE(r.runs.empty());
    const auto& errors = r.audit.violations.at(branch);
    return std::find(errors.begin(), errors.end(), code) != errors.end();
}

kr::detail::JsonValue parsed(const H::Result& result) {
    kr::detail::JsonValue root;
    std::string error;
    REQUIRE(kr::detail::StrictJsonParser(result.json()).parse(root, error));
    return root;
}

H::Splice joint(std::string id, double at) {
    return {std::move(id), H::Joint::ultrasonic_weld, {{0, 2}, {at, 2}, {180, 2}}};
}

H::Enclosure elbow() {
    auto e = fixture();
    e.nodes["b"] = {120, 58, 40};
    auto& b = e.branches.at("trunk");
    b.from = {"a", {2, 0, 0}, 12};
    b.to = {"b", {0, -1, 0}, 8};
    return e;
}

TEST_CASE("One packed trunk serves two branches through one measured clip", "[harness3d]") {
    auto e = fixture();
    e.nodes["b"] = {120, 40, 40};
    e.nodes["c"] = {120, 100, 40};
    e.nodes["d"] = {120, 40, 90};
    auto& b = e.branches.at("trunk");
    b.wires.push_back({2});
    b.guides = {{{60, 40, 40}, {70, 40, 40}, 4.5}};
    e.branches["left"] = {{"b"}, {"c"}, {{2}}};
    e.branches["up"] = {{"b"}, {"d"}, {{2}}};
    const auto r = H::route(e);
    REQUIRE(r.ok());
    REQUIRE(r.runs.size() == 3);
    CHECK(r.runs.at("trunk").bare_od == 4);
    CHECK(r.runs.at("trunk").length == 100);
    CHECK(r.runs.at("left").length == 60);
    CHECK(r.runs.at("up").length == 50);
    CHECK(r.audit.bore_margin == 0.5);
    CHECK(parsed(r).obj_val.at("branches").arr_val.size() == 3);
    b.sleeve = Cover::braided_pet_sleeve;
    const auto blocked = H::route(e);
    CHECK(failed(blocked, "bore_diameter"));
    CHECK_THAT(*blocked.audit.bore_margin, WithinAbs(-0.3, 1e-8));
    e.stock.at(Cover::braided_pet_sleeve) = {0.2, 8};
    const auto fitted = H::route(e);
    REQUIRE(fitted.ok());
    CHECK_THAT(*fitted.audit.bore_margin, WithinAbs(0.1, 1e-8));
    CHECK(fitted.runs.at("trunk").path.at(1).covering.at(0).grams == 0.08);
    e.packing.erase(2);
    CHECK(failed(H::route(e), "unknown_packing"));
    e.packing[2] = 1.1;
    CHECK(failed(H::route(e), "unknown_packing"));
    e.packing[2] = 1e-30;
    CHECK(failed(H::route(e), "invalid_diameter"));
}

TEST_CASE("Circular elbow reproduces tangent lengths and connector relief", "[harness3d]") {
    auto e = elbow();
    for (const auto& [signal, radius] : {std::pair{Signal::standard, 10.}, {Signal::shielded, 16.},
                                       {Signal::hv_power, 20.}}) {
        e.nodes["b"].y = 48 + radius;
        e.branches.at("trunk").wires[0].signal = signal;
        const auto r = H::route(e);
        REQUIRE(r.ok());
        const auto& run = r.runs.at("trunk");
        CHECK_THAT(run.length, WithinAbs(108 - radius + std::numbers::pi * radius / 2, 1e-6));
        REQUIRE(run.path.size() == 4);
        const auto& arc = run.path[2];
        CHECK(arc.bend_radius == radius);
        CHECK_THAT(arc.start.x, WithinAbs(120 - radius, 1e-6));
        CHECK_THAT(arc.end.y, WithinAbs(40 + radius, 1e-6));
        CHECK_THAT(arc.center.y, WithinAbs(40 + radius, 1e-6));
        CHECK(run.path.front().length == 12);
        CHECK(run.path.front().covering.at(0).material == Cover::heat_shrink);
        CHECK(run.path.back().length == 8);
        CHECK(r.audit.bend_margin == 0);
        CHECK(parsed(r).obj_val.at("audit").obj_val.at("ok").bool_val);
    }
    e.nodes["b"] = {38, 62, 40};
    CHECK(failed(H::route(e), "bend_radius"));
}

TEST_CASE("Waypoint search climbs a full width barrier and certifies the covered sweep", "[harness3d]") {
    auto e = fixture();
    e.obstacles = {{{{90, 0, 0}, {145, 140, 65}}}};
    auto& b = e.branches.at("trunk");
    b.sleeve = Cover::spiral_wrap;
    b.from.normal = {1, 0, 0};
    b.to.normal = {-1, 0, 0};
    const auto r = H::route(e);
    REQUIRE(r.ok());
    CHECK(r.json() == H::route(e).json());
    CHECK(*r.audit.clearance >= e.clearance - 1e-7);
    const auto& path = r.runs.at("trunk").path;
    bool high = false, bent = false;
    for (const auto& segment : path) {
        high |= segment.end.z > 66.8;
        if (segment.bend_radius) {
            CHECK(segment.bend_radius >= 5 * 2 * segment.outer_radius);
            bent = true;
        }
    }
    CHECK(high);
    CHECK(bent);
    e.transition_limit = 1;
    CHECK(failed(H::route(e), "search_limit"));
    e.transition_limit = 50000;
    e.obstacles[0].bounds.high.z = 120;
    const auto blocked = H::route(e);
    CHECK(failed(blocked, "obstacle"));
    CHECK(failed(blocked, "inaccessible"));
    CHECK(parsed(blocked).obj_val.at("branches").arr_val.empty());
}

TEST_CASE("Cylinders and thin obstacles are tested between waypoints", "[harness3d]") {
    auto e = fixture();
    e.obstacles = {{{{120, 40, 0}, {120, 40, 120}}, Hazard::solid, 20, 12}};
    e.waypoints = {{120, 70, 40}};
    auto r = H::route(e);
    REQUIRE(r.ok());
    CHECK(r.runs.at("trunk").length > 200);
    CHECK(*r.audit.clearance >= e.clearance - 1e-7);
    e.obstacles[0].bounds = {{20, 40, 0}, {20, 40, 120}};
    CHECK(failed(H::route(e), "obstacle"));
    e = elbow();
    e.branches.at("trunk").from.strain_relief = 90;
    e.obstacles = {{{{117.05, 42.9, 39.9}, {117.1, 43, 40.1}}}};
    CHECK(failed(H::route(e), "obstacle"));
}

TEST_CASE("Covered EMI clearance is measured in three dimensions", "[harness3d]") {
    auto e = fixture();
    auto& b = e.branches.at("trunk");
    b.wires = {{1, Signal::hv_power}, {1, Signal::can}};
    CHECK(failed(H::route(e), "emi"));
    b.wires.resize(1);
    e.nodes["c"] = {120, 10, 62};
    e.nodes["d"] = {120, 100, 62};
    e.branches["analog"] = {{"c"}, {"d"}, {{2, Signal::sensitive_analog}}};
    auto r = H::route(e);
    REQUIRE(r.ok());
    CHECK_THAT(*r.audit.emi, WithinAbs(20.5, 1e-6));
    e.branches.at("analog").sleeve = Cover::spiral_wrap;
    CHECK(failed(H::route(e), "emi"));
    e.waypoints = {{120, 40, 12}};
    r = H::route(e);
    REQUIRE(r.ok());
    CHECK(*r.audit.emi >= e.emi_clearance);
    e.waypoints.clear();
    e.branches.at("analog").wires.front().signal = Signal::rf;
    std::swap(e.branches["analog"], e.branches["trunk"]);
    CHECK(failed(H::route(e), "emi"));
}

TEST_CASE("Lowest insulation rating controls thermal keepout", "[harness3d]") {
    auto e = fixture();
    e.obstacles = {{{{0, 0, 0}, {240, 140, 34}}, Hazard::hot, 110}};
    auto& w = e.branches.at("trunk").wires;
    CHECK(failed(H::route(e), "thermal"));
    w.front().insulation_max_c = 125;
    auto r = H::route(e);
    REQUIRE(r.ok());
    CHECK(r.runs.at("trunk").path[0].covering.at(0).material == Cover::high_temp_fiberglass);
    e.obstacles[0].temperature_c = 180;
    w[0].insulation_max_c = 200;
    CHECK(H::route(e).ok());
    w.push_back({1, Signal::standard, 80});
    CHECK(failed(H::route(e), "thermal"));
    e.obstacles[0].bounds.high.z = 20;
    r = H::route(e);
    REQUIRE(r.ok());
    CHECK(*r.audit.thermal > e.thermal_clearance);
}

TEST_CASE("Protection stock, mass and bore diameter follow the local hazard", "[harness3d]") {
    auto e = fixture();
    e.obstacles = {{{{80, 43, 0}, {135, 44, 120}}, Hazard::sharp_edge}};
    auto r = H::route(e);
    REQUIRE(r.ok());
    const auto& s = r.runs.at("trunk").path.at(0);
    REQUIRE(s.covering.size() == 1);
    const auto& cut = s.covering.front();
    CHECK(cut.material == Cover::corrugated_conduit);
    CHECK(cut.added_od == 2.4);
    CHECK(cut.length == 200);
    CHECK(cut.g_per_m == 42);
    CHECK(cut.grams == 8.4);
    CHECK(s.outer_radius == 2.2);
    CHECK(r.json().find("corrugated_conduit") != std::string::npos);
    e.obstacles[0].hazard = Hazard::abrasion;
    CHECK(H::route(e).runs.at("trunk").path.at(0).covering.at(0).material == Cover::braided_pet_sleeve);
    e.obstacles[0].bounds = {{0, 42, 0}, {240, 50, 120}};
    e.obstacles[0].hazard = Hazard::sharp_edge;
    CHECK(failed(H::route(e), "obstacle"));
    e.obstacles.clear();
    e.branches.at("trunk").guides = {{{50, 40, 40}, {60, 40, 40}, 3, H::Support::p_clamp},
                                     {{80, 40, 40}, {90, 40, 40}, 5, H::Support::grommet}};
    r = H::route(e);
    REQUIRE(r.ok());
    CHECK(r.runs.at("trunk").path.at(1).covering.at(0).material == Cover::braided_pet_sleeve);
    CHECK(r.runs.at("trunk").path.at(3).covering.at(0).material == Cover::edge_grommet);
    CHECK(parsed(r).obj_val.at("branches").arr_val.size() == 1);
    e.nodes.at("a").z = 0;
    e.branches.at("trunk").guides.clear();
    CHECK(failed(H::route(e), "enclosure"));
}

TEST_CASE("Splice optimizer staggers whole bodies and respects fixed downstream work", "[harness3d]") {
    auto e = fixture();
    auto& joints = e.branches.at("trunk").splices;
    joints = {joint("s1", 89), joint("s2", 90), joint("s3", 110)};
    joints[1].kind = H::Joint::crimp_butt;
    joints[1].fixed_station = 90;
    joints[2].kind = H::Joint::solder_sleeve;
    const auto r = H::route(e);
    REQUIRE(r.ok());
    const auto& placements = r.runs.at("trunk").splices;
    REQUIRE(placements.size() == 3);
    CHECK(r.audit.stagger_margin == 0);
    CHECK(placements[0].station == 75);
    CHECK(placements[0].position.x == 95);
    CHECK(placements[0].copper_length == 194);
    CHECK_THAT(placements[0].copper_grams, WithinAbs(0.388, 1e-8));
    CHECK(placements[1].station == 90);
    CHECK(placements[2].station == 110);
    CHECK(parsed(r).obj_val.at("branches").arr_val.front().obj_val.at("splices").arr_val.size() == 3);
    joints[0].fixed_station = 80;
    CHECK(failed(H::route(e), "splice_stagger"));
    e.stagger = 1;
    joints[0].body_length = 18;
    CHECK(failed(H::route(e), "splice_stagger"));
    joints = {joint("tie", 20)};
    joints[0].leads = {{10, 1}, {100, 2}};
    CHECK(H::route(e).runs.at("trunk").splices.at(0).station == 100);
    joints[0].leads[1].station = 201;
    CHECK(failed(H::route(e), "splice_lead"));
    joints[0] = joint("tiny", 50);
    e.splice_pitch = 0.00001;
    CHECK(failed(H::route(e), "splice_grid_limit"));
}

TEST_CASE("Splice bodies avoid relief, curves, grommets and moving zones", "[harness3d]") {
    auto e = elbow();
    auto& joints = e.branches.at("trunk").splices;
    joints = {joint("s", 95)};
    joints.front().leads.back().station = 110;
    for (double station : {5., 84., 95., 110.}) {
        joints.front().fixed_station = station;
        CHECK(failed(H::route(e), "splice_exclusion"));
    }
    joints.front().fixed_station = 83;
    CHECK(H::route(e).ok());
    joints.front().fixed_station.reset();
    CHECK(H::route(e).runs.at("trunk").splices.at(0).station == 83);

    auto straight = fixture();
    auto& b = straight.branches.at("trunk");
    b.guides = {{{90, 40, 40}, {110, 40, 40}, 10, H::Support::grommet}};
    b.splices = {joint("sp", 80)};
    b.splices.front().fixed_station = 80;
    CHECK(failed(H::route(straight), "splice_exclusion"));
    b.splices.front().fixed_station = 69;
    CHECK(failed(H::route(straight), "splice_exclusion"));
    straight.obstacles = {{{{40, 30, 30}, {80, 50, 50}}, Hazard::flex}};
    b.splices.front().fixed_station = 50;
    CHECK(failed(H::route(straight), "splice_exclusion"));
    b.splices.front().fixed_station.reset();
    const auto r = H::route(straight);
    REQUIRE(r.ok());
    CHECK(r.runs.at("trunk").splices.at(0).station == 68);
    CHECK(r.runs.at("trunk").path.front().covering.at(0).material == Cover::spiral_wrap);
}

TEST_CASE("Added wrap increases bend radius and guide transitions stay tangent", "[harness3d]") {
    auto e = elbow();
    e.nodes["b"].y = 66;
    e.obstacles = {{{{0, 0, 0}, {240, 140, 120}}, Hazard::flex}};
    const auto r = H::route(e);
    REQUIRE(r.ok());
    bool found = false;
    for (const auto& s : r.runs.at("trunk").path) {
        if (!s.bend_radius) continue;
        CHECK(s.bend_radius >= 18);
        CHECK(s.outer_radius == 1.8);
        found = true;
    }
    CHECK(found);
    e = fixture();
    auto& b = e.branches.at("trunk");
    b.guides = {{{20, 40, 40}, {30, 40, 40}, 5}, {{30, 40, 40}, {40, 40, 40}, 5}};
    CHECK(H::route(e).ok());
    b.guides.back().exit = {30, 50, 40};
    CHECK(failed(H::route(e), "inaccessible"));
}

TEST_CASE("Degenerate geometry and invalid electrical inputs fail closed", "[harness3d]") {
    auto e = fixture();
    auto& b = e.branches.at("trunk");
    const double nan = std::numeric_limits<double>::quiet_NaN();
    SECTION("box") { e.interior.low.z = 500; }
    SECTION("rules") { e.emi_clearance = nan; }
    SECTION("missing stock") { e.stock.erase(Cover::heat_shrink); }
    SECTION("invalid stock") { e.stock.at(Cover::spiral_wrap).wall = nan; }
    SECTION("node") { e.nodes.at("a").x = nan; }
    SECTION("waypoint") { e.waypoints.push_back({0, nan, 0}); }
    SECTION("hazard") { e.obstacles.push_back({{}, Hazard::hot, nan}); }
    SECTION("empty branch") { b.wires.clear(); }
    SECTION("port") { b.from.node = "absent"; }
    SECTION("missing direction") { b.from.strain_relief = 1; }
    SECTION("wire") { b.wires.front().od = 0; }
    SECTION("guide") { b.guides.push_back({{}, {}, 5}); }
    SECTION("splice") { b.splices = {joint("s", 10), joint("s", 20)}; }
    SECTION("lead") { b.splices = {joint("s", nan)}; }
    REQUIRE_THROWS_AS(H::route(e), std::invalid_argument);
}

}  // namespace
