// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/rigid_flex_folds.hpp"

#include "kr/package_3d.hpp"
#include "kr/rigid_flex_audit.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <stdexcept>

namespace {

using namespace kr;

MechBody block(std::string name, MechGroup group, MechPoint p, double x, double y, double z) {
    MechBody body;
    body.name = std::move(name);
    body.group = group;
    body.pose.translation = p;
    body.vertices = {{0,0,0},{x,0,0},{x,y,0},{0,y,0},{0,0,z},{x,0,z},{x,y,z},{0,y,z}};
    body.faces = {{0,3,2,1},{4,5,6,7},{0,1,5,4},{1,2,6,5},{2,3,7,6},{3,0,4,7}};
    return body;
}

std::string replace(std::string s, const std::string& key, const std::string& value) {
    return s.replace(s.find(key),key.size(),value);
}

const std::string base = R"({
    "schema_version":2, "stiffeners":[], "coverlay_openings":[],
    "stackup_zones":[
        {"kind":"rigid","polygon_nm":[[-9000000,0],[-2000000,0],[-2000000,2000000],[-9000000,2000000]],
         "copper_layers":["F.Cu","B.Cu"]},
        {"kind":"flex","polygon_nm":[[-2000000,0],[4000000,0],[4000000,2000000],[-2000000,2000000]],
         "dielectric_nm":50000,"copper_layers":["F.Cu","B.Cu"]},
        {"kind":"rigid","polygon_nm":[[4000000,0],[8000000,0],[8000000,2000000],[4000000,2000000]],
         "copper_layers":["F.Cu","B.Cu"]}],
    "bend_zones":[
        {"polygon_nm":[[0,0],[3200000,0],[3200000,2000000],[0,2000000]],
         "axis_nm":[[0,0],[0,2000000]],"min_radius_nm":500000,"angle_deg":180}],
    "fold_sequence":{"root_region":0,"steps":[
        {"bend":0,"parent":0,"child":2,"radius_nm":1000000,"neutral_z_nm":0}],
        "bodies":{"base":0,"wing":2}}
})";

MechAssembly tail() {
    MechAssembly a;
    a.bodies = {block("base",MechGroup::PCB,{-9,0,-.1},7,2,.2),
                block("wing",MechGroup::PCB,{4,0,-.1},4,2,.2)};
    return a;
}

const std::string first = R"({"bend":0,"parent":0,"child":2,"radius_nm":1000000,"neutral_z_nm":0})";
const std::string second = R"({"bend":1,"parent":2,"child":3,"radius_nm":1000000,"neutral_z_nm":0})";

std::string wings(bool reverse) {
    auto s = replace(base, R"("angle_deg":180})", R"("angle_deg":90},
        {"polygon_nm":[[8000000,0],[9600000,0],[9600000,2000000],[8000000,2000000]],
         "axis_nm":[[8000000,0],[8000000,2000000]],"min_radius_nm":500000,"angle_deg":90})");
    s = replace(s, R"(}],
    "bend_zones")", R"(},
        {"kind":"rigid","polygon_nm":[[10000000,0],[12000000,0],[12000000,2000000],[10000000,2000000]],
         "copper_layers":["F.Cu","B.Cu"]}],
    "bend_zones")");
    s = replace(s, first, reverse ? second+","+first : first+","+second);
    return replace(s, R"("wing":2)", R"("wing":2,"tip":3,"post":null)");
}

MechAssembly fixture() {
    auto a = tail();
    a.bodies.push_back(block("tip",MechGroup::PCB,{10,0,-.1},2,2,.2));
    a.bodies.push_back(block("post",MechGroup::Enclosure,{7.8,.5,-7.6},.2,1,.2));
    a.bodies.back().visible = false;
    return a;
}

TEST_CASE("Fold order changes the swept path between clear poses", "[item612]") {
    const auto a = fixture();
    const FoldLimits limits{0,90./8192};
    const auto hit = audit_rigid_flex_folds(a,wings(false),limits);
    REQUIRE(hit.status == FoldStatus::Fail);
    REQUIRE(hit.poses.size() == 3);
    for (const auto& pose : hit.poses) CHECK_FALSE(pose);
    REQUIRE(hit.first);
    CHECK(hit.first->step == 0);
    // At first contact the far top edge of the post is on the lower face
    // of the tip. 8 sin(t) - 6.4 cos(t) = 0.9 gives 43.6996095 degrees.
    CHECK(hit.first->from_deg == 3977*limits.resolution_deg);
    CHECK(hit.first->to_deg == 3978*limits.resolution_deg);
    REQUIRE(hit.first->contact);
    const auto& c = *hit.first->contact;
    CHECK(c.angle_deg == hit.first->to_deg);
    CHECK(c.first.body == 2);
    CHECK(c.second.body == 3);
    CHECK(c.gap_mm < 0);
    CHECK(c.witness_mm.x >= 7.99);
    CHECK(c.witness_mm.x <= 8.000001);
    CHECK(c.witness_mm.y >= .5);
    CHECK(c.witness_mm.y <= 1.5);
    CHECK(c.witness_mm.z <= -7.399999);
    CHECK(c.witness_mm.z >= -7.41);
    const auto repeat = audit_rigid_flex_folds(a,wings(false),limits);
    REQUIRE(repeat.first);
    REQUIRE(repeat.first->contact);
    CHECK(repeat.subdivisions == hit.subdivisions);
    CHECK(repeat.first->from_deg == hit.first->from_deg);
    CHECK(repeat.first->to_deg == hit.first->to_deg);
    CHECK(repeat.first->contact->witness_mm.x == c.witness_mm.x);
    CHECK(repeat.first->contact->witness_mm.y == c.witness_mm.y);
    CHECK(repeat.first->contact->witness_mm.z == c.witness_mm.z);
    const auto clean = audit_rigid_flex_folds(a,wings(true),limits);
    CHECK(clean.status == FoldStatus::Pass);
    CHECK_FALSE(clean.first);
    CHECK(clean.poses.size() == 3);
    CHECK(a.bodies[2].pose.translation.x == 10);
}

TEST_CASE("A child bend follows its parent in either order", "[item612]") {
    auto a = fixture();
    // After two quarter turns the tip spans x = pi/2 - [2,4], z = pi/2 - 10 +/- .1.
    a.bodies.back().pose.translation = {-1.5,.5,-8.5};
    a.orientation = {{20,-30,40},{10,20,30}};
    a.board = a.enclosure = {{-10,23,70},{1,2,3}};
    for (bool reverse : {true,false}) {
        const auto r = audit_rigid_flex_folds(a,wings(reverse));
        REQUIRE(r.status == FoldStatus::Fail);
        REQUIRE(r.first);
        CHECK(r.first->step == 1);
        REQUIRE(r.poses.size() == 3);
        CHECK_FALSE(r.poses[1]);
        REQUIRE(r.poses[2]);
        CHECK(r.poses[2]->first.body == 2);
        CHECK(r.poses[2]->second.body == 3);
        CHECK(std::abs(r.poses[2]->gap_mm + .170796326795) < 1e-9);
    }
}

TEST_CASE("Perpendicular hinges carry a planar flex tail through opposite turns", "[item612]") {
    auto a = fixture();
    a.bodies[2].pose.translation = {4,4,-.1};
    a.bodies[3] = block("post",MechGroup::Enclosure,{3.3,2.95,-4.5},.2,.1,.2);
    for (bool reverse : {true,false}) {
        auto s = replace(wings(reverse),
            R"("axis_nm":[[8000000,0],[8000000,2000000]],"min_radius_nm":500000,"angle_deg":90)",
            R"("axis_nm":[[6000000,2000000],[4000000,2000000]],"min_radius_nm":500000,"angle_deg":-90)");
        s = replace(s,"[8000000,0],[9600000,0],[9600000,2000000],[8000000,2000000]",
                      "[4000000,2000000],[6000000,2000000],[6000000,3600000],[4000000,3600000]");
        s = replace(s,R"("rigid","polygon_nm":[[10000000,0],[12000000,0],[12000000,2000000],[10000000,2000000]])",
                      R"("flex","dielectric_nm":50000,"polygon_nm":[[4000000,4000000],[6000000,4000000],[6000000,6000000],[4000000,6000000]])");
        const auto r = audit_rigid_flex_folds(a,s);
        REQUIRE(r.status == FoldStatus::Fail);
        REQUIRE(r.first);
        CHECK(r.first->step == 1);
        REQUIRE(r.poses.back());
        CHECK(r.poses.back()->first.body == 2);
        CHECK(r.poses.back()->second.body == 3);
        CHECK(std::abs(r.poses.back()->gap_mm + .15) < 1e-9);
    }
}

TEST_CASE("A half turn carries mounted solids and respects the neutral surface", "[item612]") {
    auto a = tail();
    const auto sidecar = replace(base,R"("wing":2)",R"("wing":2,"socket":0,"plug":2)");
    a.bodies.push_back(block("socket",MechGroup::Connectors,{-3.9,.5,-1.1},1,1,1));
    a.bodies.push_back(block("plug",MechGroup::Connectors,{6,.5,-1.2},1,1,1.1));
    const auto r = audit_rigid_flex_folds(a,sidecar);
    REQUIRE(r.status == FoldStatus::Fail);
    REQUIRE(r.poses.size() == 2);
    CHECK_FALSE(r.poses.front());
    REQUIRE(r.poses.back());
    const auto& c = *r.poses.back();
    CHECK(c.angle_deg == 180);
    CHECK(c.first.body == 2);
    CHECK(c.second.body == 3);
    CHECK(std::abs(c.gap_mm + .3) < 1e-9);
    CHECK(c.witness_mm.z >= -1.100001);
    CHECK(c.witness_mm.z <= -.799999);
    CHECK(audit_rigid_flex_folds(a,replace(sidecar,"z_nm\":0","z_nm\":-300000")).status == FoldStatus::Pass);
    CHECK(audit_rigid_flex_folds(a,replace(sidecar,"radius_nm\":1000000","radius_nm\":1200000")).status ==
          FoldStatus::Pass);
    a.bodies[2].pose.translation.x = -8;
    CHECK(audit_rigid_flex_folds(a,sidecar).status == FoldStatus::Pass);
}

TEST_CASE("Negative half turn checks board self intersection and clearance", "[item612]") {
    auto a = tail();
    const auto negative = replace(base,":180",":-180");
    a.bodies[0].pose.translation.z = 1.6;
    CHECK(audit_rigid_flex_folds(a,negative,{.05}).status == FoldStatus::Pass);
    const auto gap = audit_rigid_flex_folds(a,negative,{.15});
    REQUIRE(gap.status == FoldStatus::Fail);
    REQUIRE(gap.poses.back());
    CHECK(std::abs(gap.poses.back()->gap_mm-.1) < 1e-9);
    CHECK(std::abs(gap.poses.back()->witness_mm.z-1.8) < 1e-9);
    REQUIRE(gap.first);
    CHECK(gap.first->from_deg > gap.first->to_deg);
    CHECK(gap.first->to_deg >= -180);
    a.bodies[0].pose.translation.z = 1.9;
    const auto overlap = audit_rigid_flex_folds(a,negative);
    REQUIRE(overlap.status == FoldStatus::Fail);
    REQUIRE(overlap.poses.back());
    CHECK(overlap.poses.back()->gap_mm < -.19);
    CHECK(audit_rigid_flex_folds(a,base).status == FoldStatus::Pass);
}

TEST_CASE("Fold sweep distinguishes a near miss from contact and a budget limit", "[item612]") {
    auto a = fixture();
    a.bodies.back().pose.translation.y = 2.05;
    CHECK(audit_rigid_flex_folds(a,wings(false),{.04}).status == FoldStatus::Pass);
    const auto r = audit_rigid_flex_folds(a,wings(false),{.06});
    REQUIRE(r.status == FoldStatus::Fail);
    REQUIRE(r.first);
    REQUIRE(r.first->contact);
    CHECK(r.first->contact->gap_mm > 0);
    CHECK(r.first->contact->gap_mm <= .060000001);
    for (const auto& pose : r.poses) CHECK_FALSE(pose);
    const auto limited = audit_rigid_flex_folds(a,wings(false),{.04,.001,1});
    CHECK(limited.status == FoldStatus::Unresolved);
    CHECK(limited.subdivisions == 1);
    REQUIRE(limited.first);
    CHECK_FALSE(limited.first->contact);
    CHECK(limited.first->step == 0);
    CHECK(limited.first->from_deg == 0);
    CHECK(limited.first->to_deg == 45);
    CHECK(limited.poses.size() == 3);
}

TEST_CASE("The flat pose includes fixed enclosure contact and containment", "[item612]") {
    auto a = fixture();
    a.bodies.back().pose.translation = {-5,.5,.1};
    auto r = audit_rigid_flex_folds(a,wings(false));
    REQUIRE(r.status == FoldStatus::Fail);
    REQUIRE(r.first);
    CHECK(r.first->from_deg == 0);
    CHECK(r.first->to_deg == 0);
    CHECK(r.subdivisions == 0);
    a.bodies.back() = block("post",MechGroup::Enclosure,{-5,.5,-.05},.2,1,.1);
    r = audit_rigid_flex_folds(a,wings(false));
    REQUIRE(r.poses.front());
    CHECK(std::abs(r.poses.front()->gap_mm + .15) < 1e-9);
    CHECK(r.poses.front()->witness_mm.x == -5);
}

TEST_CASE("Local STEP solids participate in the fold even when hidden", "[item612]") {
    FootprintSpec part;
    REQUIRE(lookup_footprint_preset("0603",part));
    const auto step = generate_package_3d(generate_footprint(part)).step;
    auto a = tail();
    std::string bodies;
    for (auto group : {MechGroup::Enclosure, MechGroup::Connectors}) {
        const bool fixed = group == MechGroup::Enclosure;
        auto pieces = load_mech_step(step,fixed ? "case" : "U1",group);
        REQUIRE(pieces.size() > 1);
        for (auto& body : pieces) {
            body.visible = false;
            body.pose.translation = {6,1,.2};
            bodies += ",\"" + body.name + "\":" + (fixed ? "null" : "2");
            a.bodies.push_back(std::move(body));
        }
    }
    const auto s = replace(base,R"("wing":2)",R"("wing":2)"+bodies);
    a.enclosure.translation.z = 5;
    CHECK(audit_rigid_flex_folds(a,s).status == FoldStatus::Pass);
    // Place a copy of the STEP model at the exact final pose of U1.
    a.enclosure = {{0,180,0},{std::numbers::pi,0,-2}};
    const auto folded = audit_rigid_flex_folds(a,s);
    REQUIRE(folded.status == FoldStatus::Fail);
    REQUIRE(folded.poses.back());
    CHECK(folded.poses.back()->gap_mm < 0);
    CHECK(folded.poses.back()->first.body >= 2);
    CHECK(folded.poses.back()->second.body >= 2);
}

TEST_CASE("Missing or ambiguous fold geometry cannot pass", "[item612]") {
    auto a = fixture();
    auto s = wings(false);
    FoldLimits limits;
    SECTION("missing named enclosure") { a.bodies.pop_back(); }
    SECTION("unsupported STEP") {
        a.bodies.back() = load_mech_step("invalid","post",MechGroup::Enclosure).front();
    }
    SECTION("missing board solid") { a.bodies[2].group = MechGroup::Connectors; }
    SECTION("broken shell") { a.bodies[2].faces.pop_back(); }
    SECTION("unassigned component") { a.bodies[2].name = "extra"; }
    SECTION("duplicate body") { a.bodies[2].name = "base"; }
    SECTION("moving enclosure") { s = replace(s,"null","2"); }
    SECTION("negative limit") { limits.clearance_mm = -.1; }
    SECTION("invalid resolution") { limits.resolution_deg = std::numeric_limits<double>::infinity(); }
    SECTION("version one lacks folds") {
        s = replace(base.substr(0,base.find(",\n    \"fold_sequence\""))+"}", "version\":2", "version\":1");
        REQUIRE_FALSE(parse_rigid_flex(s).fold_sequence);
    }
    const auto r = audit_rigid_flex_folds(a,s,limits);
    CHECK(r.status == FoldStatus::Unknown);
    CHECK_FALSE(r.unknown.empty());
    CHECK(r.poses.empty());
    CHECK_FALSE(r.first);
}

TEST_CASE("Fold reader requires a complete rooted tree and valid cylindrical bends", "[item612]") {
    const auto s = wings(false);
    const auto extra = replace(replace(s,"flex","rigid"),R"("dielectric_nm":50000,)","");
    for (const auto& bad : {extra,
             replace(s,"version\":2","version\":1"),replace(s,"bend\":1","bend\":2"),
             replace(s,"bend\":1","bend\":0"),replace(s,","+second,""),
             replace(s,"child\":3","child\":2"),replace(s,"child\":3","child\":0"),
             replace(s,"parent\":0","parent\":3"),replace(s,"root_region\":0","root_region\":1"),
             replace(s,"child\":2","child\":99"),replace(s,"wing\":2","wing\":1"),
             replace(s,"radius_nm\":1000000","radius_nm\":499999"),replace(s,"neutral_z_nm","z"),
             replace(s,"angle_deg\":90","angle_deg\":0"),replace(s,"angle_deg\":90","angle_deg\":-181"),
             replace(s,"post",""),replace(s,"dielectric_nm\":50000,","")}) {
        CAPTURE(bad);
        CHECK_THROWS_AS(parse_rigid_flex(bad),std::invalid_argument);
    }
}

}  // namespace
