// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/plug_cable_transit.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <limits>
#include <numbers>

namespace {
using namespace kr;
using Catch::Approx;

MechBody box(std::string name, MechPoint origin, MechPoint size = {1,1,1}) {
    const auto [x,y,z] = size;
    MechBody b;
    b.name = std::move(name);
    b.group = MechGroup::Enclosure;
    b.pose.translation = origin;
    b.vertices = {{0,0,0},{x,0,0},{x,y,0},{0,y,0},{0,0,z},{x,0,z},{x,y,z},{0,y,z}};
    b.faces = {{0,3,2,1},{4,5,6,7},{0,1,5,4},{1,2,6,5},{2,3,7,6},{3,0,4,7}};
    return b;
}

struct Fixture {
    MechAssembly a;
    PlugCableTransit s;
    Fixture() {
        a.bodies = {box("plug",{10,0,0}),box("wall",{0,20,0},{20,1,10})};
        a.bodies[0].group = MechGroup::Connectors;
        s.case_datum_known = true;
        s.mounts = {{{{1,2,0},{0,0,1}},{{1,2,7},{0,0,-2}},0.1}};
        s.plug_body = 0;
        s.insertion = {{0,0,0},{10,0,0}};
        s.cable_start = MechPoint{0,5,0};
        s.cable = {{{10,5,0},{}}};
        s.cable_radius_mm = 0.5;
        s.min_bend_mm = 5;
    }
    TransitReport run() const { return audit_plug_cable(a,s); }
};

TEST_CASE_METHOD(Fixture,"A clear assembly gives a repeatable pass", "[item456]") {
    for (int i = 0; i < 2; ++i) {
        const auto r = run();
        CHECK(r.status == MechStatus::Pass);
        CHECK(r.mounts.at(0).parallel);
        CHECK(r.mounts[0].radial_mm == 0);
        CHECK(r.plug_hits.empty());
        CHECK(r.cable_hits.empty());
        CHECK_FALSE(r.tightest);
        CHECK_FALSE(r.section);
    }
}

TEST_CASE_METHOD(Fixture,"Mount axes use the board, case and assembly frames", "[item456]") {
    a.board = {{0,0,90},{3,1,2}};
    a.enclosure.translation = {3,4,5};
    a.orientation = {{90,0,0},{11,3,2}};
    const auto shifted = run();
    REQUIRE(shifted.status == MechStatus::Fail);
    CHECK(shifted.mounts.at(0).radial_mm == Approx(5));
    CHECK(shifted.mounts[0].parallel);
    CHECK(shifted.alignment == MechStatus::Fail);
    s.mounts[0].tolerance_mm = 5;
    CHECK(run().alignment == MechStatus::Pass);
    s.mounts[0].boss.direction = {1,0,0};
    CHECK_FALSE(run().mounts.at(0).parallel);
    CHECK(run().alignment == MechStatus::Fail);
}

TEST_CASE_METHOD(Fixture,"A clear seat cannot hide a lip or a later obstruction", "[item456]") {
    a.bodies.push_back(box("second",{8,0,0}));
    a.bodies.push_back(box("lip",{4,0,0},{0.001,1,1}));
    a.bodies.back().visible = false;
    a.visible.back() = false;
    s.insertion = {{0,0,0},{2,0,0},{10,0,0}};
    const auto seated = audit_mech(a,{0,0.0001,90,{0,0,1},{}});
    REQUIRE(seated.closest);
    CHECK(seated.closest->measured == Approx(1));
    const auto r = run();
    REQUIRE(r.status == MechStatus::Fail);
    REQUIRE(r.plug_hits.size() == 2);
    const auto& hit = r.plug_hits.front();
    CHECK(hit.at.span == 1);
    CHECK(hit.at.t == Approx(0.3));
    CHECK(hit.at.distance_mm == Approx(3));
    CHECK(hit.at.point.x == Approx(3));
    CHECK(hit.witness.x == Approx(4));
    REQUIRE(hit.plug);
    CHECK(hit.plug->body == 0);
    CHECK(hit.plug->face == 3);
    CHECK(hit.obstacle.body == 3);
    CHECK(hit.obstacle.face == 5);
    CHECK(r.plug_hits[1].at.t == Approx(0.7));
    REQUIRE(r.section);
    CHECK(r.section->at.t == hit.at.t);
    CHECK(r.section->marker[0] == Approx(1));
    CHECK(r.section->plug.size() == 4);
    CHECK(r.section->obstacle.size() == 4);
}

TEST_CASE_METHOD(Fixture,"Contact includes path endpoints and rotated solids", "[item456]") {
    SECTION("Start inside the plug") {
        a.bodies.push_back(box("pin",{0.25,0.25,0.25},{0.2,0.2,0.2}));
        CHECK(run().plug_hits.at(0).at.t == 0);
    }
    SECTION("Seat") {
        a.bodies.push_back(box("stop",{11,0,0}));
        CHECK(run().plug_hits.at(0).at.t == 1);
    }
    SECTION("Oblique lip and global rotation") {
        a.bodies.push_back(box("lip",{5,0,0}));
        a.bodies.back().pose.degrees.z = 45;
        a.orientation = {{0,90,0},{3,4,5}};
        const auto r = run();
        REQUIRE(r.plug_hits.size() == 1);
        CHECK(r.plug_hits[0].at.point.z == Approx(1+std::sqrt(0.5)));
        CHECK(r.plug_hits[0].at.point.x == Approx(3));
    }
    SECTION("The projected boxes overlap but the solids do not") {
        a.bodies.push_back(box("lip",{5,1.2,0}));
        a.bodies.back().pose.degrees.z = 45;
        s.insertion = {{0,0,0},{3.4,0,0}};
        a.bodies.back().pose.translation.y = 0.9;
        CHECK(run().status == MechStatus::Pass);
    }
}

TEST_CASE_METHOD(Fixture,"Cable contact resolves faces, round edges and corners", "[item456]") {
    a.bodies.push_back(box("fastener",{5,5.3,-0.5}));
    SECTION("The centerline misses the edge") {
        const auto r = run();
        CHECK(r.status == MechStatus::Fail);
        CHECK(r.insertion == MechStatus::Pass);
        CHECK(r.clearance == MechStatus::Fail);
        REQUIRE(r.cable_hits.size() == 1);
        const auto& hit = r.cable_hits.front();
        CHECK(hit.at.t == Approx(0.46));
        CHECK(hit.at.point.x == Approx(4.6));
        CHECK(hit.witness.y == Approx(5.3));
        CHECK(hit.obstacle.body == 2);
        CHECK_FALSE(hit.plug);
        REQUIRE(r.section);
        CHECK(r.section->marker[0] == Approx(0.4));
        CHECK(r.section->marker[1] == Approx(0.3));
        CHECK(r.section->cable_radius_mm == 0.5);
        CHECK(r.section->obstacle.size() == 4);
    }
    SECTION("A face blocks the centerline") {
        a.bodies.back().pose.translation.y = 4.5;
        auto r = run();
        CHECK(r.cable_hits.at(0).at.t == Approx(0.45));
        CHECK(r.cable_hits[0].obstacle.face == 5);
    }
    SECTION("The start is inside a fastener") {
        a.bodies.back().pose.translation = {-0.5,4.5,-0.5};
        CHECK(run().cable_hits.at(0).at.t == 0);
    }
    SECTION("Distance to a corner exceeds the cable radius") {
        a.bodies.back().pose.translation.z = 0.41;
        CHECK(run().status == MechStatus::Pass);
    }
    SECTION("Tangency at a corner") {
        a.bodies.back().pose.translation.z = 0.4;
        CHECK(run().cable_hits.at(0).at.t == Approx(0.5));
    }
}

TEST_CASE_METHOD(Fixture,"Measure exact 3D arc radii and preserve the section at the tightest bend", "[item456]") {
    s.cable = {{{4,5,0},{}},{{9,5,5},MechPoint{4,5,5}},{{9,5,8},{}}};
    const auto pass = run();
    CHECK(pass.status == MechStatus::Pass);
    REQUIRE(pass.radii.size() == 1);
    CHECK(pass.radii[0].radius_mm == Approx(5));
    s.cable.push_back({{13,5,12},MechPoint{13,5,8}});
    const auto r = run();
    CHECK(r.status == MechStatus::Fail);
    REQUIRE(r.radii.size() == 2);
    CHECK(r.radii[0].status == MechStatus::Pass);
    CHECK(r.radii[1].status == MechStatus::Fail);
    REQUIRE(r.tightest);
    CHECK(r.tightest->radius_mm == Approx(4));
    CHECK(r.tightest->at.span == 3);
    CHECK(r.tightest->at.distance_mm == Approx(7+2.5*std::numbers::pi));
    REQUIRE(r.section);
    CHECK(r.section->at.point.x == Approx(9));
    CHECK(r.section->at.point.y == Approx(5));
    CHECK(r.section->at.point.z == Approx(8));
    CHECK(r.section->horizontal.z == Approx(1));
    CHECK(r.section->vertical.x == Approx(1));
    CHECK(r.section->marker[0] == Approx(0));
    CHECK(r.section->marker[1] == Approx(4));
    REQUIRE(r.section->bend_end);
    CHECK(r.section->bend_end->at(0) == Approx(4));
    CHECK(r.section->bend_end->at(1) == Approx(4));
    CHECK(run().section->marker == r.section->marker);
}

TEST_CASE_METHOD(Fixture,"A rigid pose preserves the bend limit and the section", "[item456]") {
    a.orientation = {{31,21,57},{123,234,345}};
    s.cable = {{{5,5,5},MechPoint{0,5,5}}};
    const auto r = run();
    REQUIRE(r.status == MechStatus::Pass);
    REQUIRE(r.tightest);
    CHECK(r.tightest->radius_mm == 5);
    REQUIRE(r.section);
    CHECK(r.section->marker[1] == Approx(5));
    s.min_bend_mm = std::nextafter(5.,6.);
    CHECK(run().bends == MechStatus::Fail);
}

TEST_CASE_METHOD(Fixture,"A curved cable strikes a fastener away from the chord", "[item456]") {
    s.cable = {{{5,5,5},MechPoint{0,5,5}}};
    a.bodies.push_back(box("pin",{3.5,4.5,0},{1,1,2}));
    const auto r = run();
    REQUIRE(r.cable_hits.size() == 1);
    const auto& at = r.cable_hits[0].at;
    CHECK(at.point.x == Approx(3));
    CHECK(at.point.z == Approx(1));
    CHECK(at.t == Approx(2*std::asin(0.6)/std::numbers::pi));
    CHECK(r.section->at.t == at.t);
    CHECK(r.bends == MechStatus::Pass);
    a.bodies.back().pose.translation = {3.3,5.4,0};
    CHECK(run().cable_hits.at(0).at.point.x == Approx(3));
    a.bodies.back().pose.translation = {3.3,5.4,1.01};
    CHECK(run().cable_hits.at(0).at.point.x > 3);
}

TEST_CASE_METHOD(Fixture,"A kink has zero bend radius", "[item456]") {
    s.cable.push_back({{10,5,1},{}});
    auto r = run();
    CHECK(r.bends == MechStatus::Fail);
    REQUIRE(r.tightest);
    CHECK(r.tightest->radius_mm == 0);
    CHECK(r.tightest->at.distance_mm == 10);
    REQUIRE(r.section);
    CHECK(r.section->vertical.x == Approx(-1));
    CHECK_FALSE(r.section->bend_end);
}

TEST_CASE_METHOD(Fixture,"Missing or invalid data identifies each incomplete check", "[item456]") {
    SECTION("Unknown case datum") {
        s.case_datum_known = false;
        const auto r = run();
        CHECK(r.alignment == MechStatus::Unknown);
        CHECK(r.insertion == MechStatus::Unknown);
        CHECK(r.clearance == MechStatus::Unknown);
    }
    SECTION("Missing insertion path") { s.insertion.clear(); CHECK(run().insertion == MechStatus::Unknown); }
    SECTION("Stationary plug") { s.insertion[1] = s.insertion[0]; }
    SECTION("No plug") { s.plug_body.reset(); }
    SECTION("Invalid plug index") { s.plug_body = 7; }
    SECTION("Missing cable start") { s.cable_start.reset(); }
    SECTION("Missing cable path") { s.cable.clear(); CHECK(run().bends == MechStatus::Unknown); }
    SECTION("Missing section") { s.cable_radius_mm = 0; CHECK(run().clearance == MechStatus::Unknown); }
    SECTION("No minimum") { s.min_bend_mm.reset(); CHECK(run().bends == MechStatus::Unknown); }
    SECTION("Discontinuous radius") { s.cable[0].center = MechPoint{2,4,1}; }
    SECTION("Ambiguous half circle") { s.cable[0].center = MechPoint{5,5,0}; }
    SECTION("Missing axis") { s.mounts[0].hole.direction = {}; }
    SECTION("Missing mounts") { s.mounts.clear(); }
    SECTION("No wall") { a.bodies.pop_back(); }
    SECTION("Invalid coordinate") { s.cable_start->x = std::numeric_limits<double>::quiet_NaN(); }
    SECTION("Broken hidden shell") {
        a.bodies.push_back(box("broken",{4,0,0}));
        a.bodies.back().faces.pop_back();
        a.bodies.back().visible = false;
        const auto r = run();
        CHECK(r.unknown_bodies == std::vector<std::size_t>{2});
        CHECK(r.clearance == MechStatus::Unknown);
        CHECK(r.insertion == MechStatus::Unknown);
    }
    CHECK(run().status == MechStatus::Unknown);
}

}  // namespace
