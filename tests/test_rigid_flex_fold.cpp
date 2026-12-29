// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/rigid_flex_fold.hpp"

#include "kr/rigid_flex_folds.hpp"
#include "strict_json.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <numbers>
#include <sstream>
#include <stdexcept>

namespace {

using namespace kr;
using std::numbers::pi;

std::vector<Vec2> rect(double x0, double x1, double y0 = 0, double y1 = 4) {
    return {{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}};
}

FoldBoard board() {
    FoldBoard b;
    b.root = "R1";
    b.islands = {{"R1", rect(-9, -2), .2, 4}, {"R2", rect(4, 10), .2, 4}};
    b.bridges = {{"F1", rect(-2, 4), .1, 2}};
    return b;
}

FoldBend bend(double angle = -180) { return {"F1", "R1", "R2", {0, 0}, {0, 2}, 1, angle}; }

void near(MechPoint p, double x, double y, double z) {
    CHECK(std::abs(p.x - x) < 1e-9);
    CHECK(std::abs(p.y - y) < 1e-9);
    CHECK(std::abs(p.z - z) < 1e-9);
}

TEST_CASE("Neutral arc, offset skins and rigid exit tangent preserve the flat design", "[item673]") {
    auto b = board();
    b.traces.push_back({"T", {{-5, 1}, {pi/4, 1}, {6, 1}}, 0, .1, .03});
    auto h = bend(180);
    h.fold_fraction = 0;
    h.neutral_axis_offset_mm = .03;
    RigidFlexFoldEngine engine(b, {h});
    for (const auto& r : b.islands)
        for (auto p : r.outline) near(engine.map(r.id, {p.x, p.y, .1}), p.x, p.y, .1);
    near(engine.map("F1", {1, 1, .03}), 1, 1, .03);
    auto flat = engine.preview();
    CHECK(flat.violations.empty());
    for (const auto& p : flat.meshes.back().vertices) near(p, p.x, 1, .03);
    h.fold_fraction = .5;
    engine.edit({h});
    near(engine.map("F1", {-1, 2, 0}), -1, 2, 0);
    near(engine.map("F1", {pi/2, 2, .03}), 1, 2, -.97);
    near(engine.map("F1", {pi/2, 2, .05}), 1.02, 2, -.97);
    near(engine.map("R2", {6, 2, .03}), 1, 2, -.97 - (6 - pi/2));
    const auto partial = engine.preview();
    REQUIRE(partial.meshes.back().vertices.size() >= 19);
    near(partial.meshes.back().vertices.back(), 1, 1, -.97 - (6 - pi/2));
    h.fold_fraction = 1;
    engine.edit({h});
    for (int i = 0; i <= 32; ++i) {
        const double s = pi * i / 32;
        const auto p = engine.map("F1", {s, 2, .03});
        CHECK(std::abs(std::atan2(p.x, p.z + .97) - s) < 1e-9);
        CHECK(std::abs(std::hypot(p.x, p.z + .97) - 1) < 1e-9);
    }
    near(engine.map("R2", {7, 2, 0}), pi - 7, 2, -1.94);
    CHECK(engine.board().islands[1].outline.front().x == 4);
    CHECK(engine.board().traces[0].path[1].x == pi/4);
    h.bend_radius_mm = 2;
    h.bend_angle_deg = -90;
    engine.edit({h});
    near(engine.map("F1", {pi, 3, .03}), 2, 3, 2.03);
}

TEST_CASE("A U-fold reports signed capacitor and enclosure clearances", "[item673]") {
    auto b = board();
    b.components.push_back({"C1", "R1", {-5, 1, .1}, {-4, 2, 2.2}});
    RigidFlexFoldEngine engine(b, {bend()});
    auto poses = engine.sequence();
    REQUIRE(poses.size() == 2);
    CHECK(poses.front().violations.empty());
    REQUIRE(poses.back().violations.size() == 1);
    const auto& hit = poses.back().violations.front();
    CHECK(hit.first == "R2");
    CHECK(hit.second == "C1");
    CHECK(hit.gap_mm < 0);
    b.components.front().high.z = 1.6;
    RigidFlexFoldEngine short_cap(b, {bend()});
    auto safe = short_cap.preview(.29);
    REQUIRE(safe.closest);
    CHECK(std::abs(safe.closest->gap_mm - .3) < 1e-9);
    CHECK(safe.violations.empty());
    CHECK(short_cap.preview(.31).violations.size() == 1);
    b.enclosure.push_back({"lid", {0, 0, 2}, 2.06});
    const auto lid = RigidFlexFoldEngine(b, {bend()}).preview();
    REQUIRE(lid.closest);
    CHECK(lid.closest->second == "lid");
    CHECK(std::abs(lid.closest->gap_mm + .04) < 1e-9);
    CHECK(lid.closest->witness.z > 2.09);
    b.components.push_back({"U2", "R2", {7.2, 1, .1}, {8, 2, .8}});
    const auto clash = RigidFlexFoldEngine(b, {bend()}).preview();
    CHECK(std::any_of(clash.violations.begin(), clash.violations.end(), [](const auto& gap) {
        return gap.first == "C1" && gap.second == "U2";
    }));
}

TEST_CASE("Preview and the ordered batch checker agree on a fold contact", "[item673]") {
    auto b = board();
    b.components.push_back({"C1", "R1", {-5, 1, .1}, {-4, 2, 2.2}});
    auto poses = RigidFlexFoldEngine(b, {bend()}).sequence();
    MechAssembly flat;
    for (const auto& mesh : poses.front().meshes) {
        if (mesh.kind == FoldMeshKind::Flex) continue;
        auto& body = flat.bodies.emplace_back();
        body.name = mesh.id;
        body.vertices = mesh.vertices;
        if (mesh.id == "C1") body.group = MechGroup::Connectors;
        for (const auto& f : mesh.triangles) body.faces.emplace_back(f.begin(), f.end());
    }
    const auto report = audit_rigid_flex_folds(flat, R"({
        "schema_version":2,"stiffeners":[],"coverlay_openings":[],
        "stackup_zones":[
          {"kind":"rigid","polygon_nm":[[-9000000,0],[-2000000,0],[-2000000,4000000],[-9000000,4000000]],
           "copper_layers":["F.Cu","B.Cu"]},
          {"kind":"rigid","polygon_nm":[[4000000,0],[10000000,0],[10000000,4000000],[4000000,4000000]],
           "copper_layers":["F.Cu","B.Cu"]}],
        "bend_zones":[{"polygon_nm":[[0,0],[3200000,0],[3200000,4000000],[0,4000000]],
           "axis_nm":[[0,0],[0,4000000]],"min_radius_nm":500000,"angle_deg":-180}],
        "fold_sequence":{"root_region":0,"steps":[
           {"bend":0,"parent":0,"child":1,"radius_nm":1000000,"neutral_z_nm":0}],
           "bodies":{"R1":0,"R2":1,"C1":0}}})");
    REQUIRE(report.status == FoldStatus::Fail);
    REQUIRE(report.poses.size() == poses.size());
    for (std::size_t i = 0; i < poses.size(); ++i)
        CHECK(report.poses[i].has_value() == !poses[i].violations.empty());
    REQUIRE(report.poses.back());
    CHECK(std::abs(report.poses.back()->gap_mm - poses.back().violations.at(0).gap_mm) < 1e-9);
}

TEST_CASE("Drag the second hinge as a transaction, reload, reverse order and branch history", "[item673]") {
    auto b = board();
    b.islands.push_back({"R3", rect(16, 23), .2, 2});
    b.bridges.push_back({"F2", rect(10, 16), .1, 1});
    b.components.push_back({"plug", "R2", {4.6, 1, .1}, {5, 2, 2.2}});
    auto first = bend(90);
    FoldBend second{"F2", "R2", "R3", {12.8, 0}, {0, 1}, 1, -180};
    RigidFlexFoldEngine e(b, {first, second});
    const auto original = e.save();
    CHECK_FALSE(e.undo());
    CHECK(e.preview().violations.empty());
    second.line_origin.x = 12.012345678901234;
    second.bend_class = BendClass::DynamicFlex;
    e.edit({first, second});
    const auto moved = e.save();
    const auto hit = e.preview();
    REQUIRE_FALSE(hit.violations.empty());
    CHECK(hit.violations.front().second == "plug");
    const double x = second.line_origin.x * 2 + pi - 23;
    near(e.map("R3", {23, 2, 0}), 3, 2, -1 - x + pi/2);
    CHECK(e.undo());
    CHECK(e.save() == original);
    CHECK(e.redo());
    CHECK_FALSE(e.redo());
    CHECK(e.save() == moved);
    e.reload(original);
    CHECK(e.save() == original);
    e.reload(moved);
    CHECK(e.save() == moved);
    const auto forward = e.sequence();
    CHECK(e.undo());
    e.edit({second, first});
    CHECK_FALSE(e.redo());
    const auto reverse = e.sequence();
    CHECK(forward[1].violations.empty());
    CHECK_FALSE(reverse[1].violations.empty());
    CHECK(forward.back().json() == reverse.back().json());
    CHECK(e.preview().json() == hit.json());
    CHECK_THROWS_AS(e.reload("fold-v1 R1\nF1"), std::invalid_argument);
    CHECK_THROWS_AS(e.reload(original + "extra"), std::invalid_argument);
    CHECK_THROWS_AS(e.reload("wrong"), std::invalid_argument);
    CHECK(e.preview().json() == hit.json());
}

TEST_CASE("Design radii depend on layer count and bend duty, independent of preview fraction", "[item673]") {
    auto b = board();
    auto h = bend();
    h.fold_fraction = 0;
    CHECK(RigidFlexFoldEngine(b, {h}).audit().empty());
    h.bend_radius_mm = .8;
    for (const auto layers : {1u, 2u, 4u}) {
        b.bridges[0].copper_layers = layers;
        for (auto duty : {BendClass::StaticInstall, BendClass::DynamicFlex}) {
            h.bend_class = duty;
            const auto issues = RigidFlexFoldEngine(b, {h}).audit();
            REQUIRE(issues.size() == 1);
            CHECK(issues[0].rule == BendRule::Radius);
            CHECK(issues[0].measured_mm == .8);
            CHECK(issues[0].required_mm == (duty == BendClass::DynamicFlex ? 10 : layers == 4 ? 2 : 1));
        }
    }
}

TEST_CASE("Audit clips pad, via, part and trace copper to the designed arc", "[item673]") {
    auto b = board();
    b.features = {{"via", FoldFeatureKind::Via, Shape::circle({-.05, 1}, .1)},
                  {"pad", FoldFeatureKind::SmdPad, Shape::rect(2, 1, 3, 2)},
                  {"outside", FoldFeatureKind::Via, Shape::circle({1, 4.3}, .1)}};
    b.components.push_back({"J1", "R2", {3, 2, .1}, {5, 3, 1}});
    b.traces = {{"top", {{-1, 1}, {3.5, 1}}, 0, .1, .04},
                {"bottom", {{3.9, 1.03}, {-1, 1.03}}, 1, .1, -.04},
                {"elbow", {{-1, 2}, {1, 2}, {1, 3}}, 0, .1, .04},
                {"away", {{3.2, 1}, {3.8, 1}}, 1, .05, -.04}};
    auto h = bend();
    h.fold_fraction = 0;
    const auto issues = RigidFlexFoldEngine(b, {h}).audit();
    REQUIRE(issues.size() == 6);
    CHECK(issues[0].rule == BendRule::Via);
    CHECK(issues[0].feature == "via");
    CHECK(issues[1].rule == BendRule::SmdPad);
    CHECK(issues[2].rule == BendRule::Component);
    CHECK(issues[3].rule == BendRule::StackedCopper);
    CHECK(issues[3].feature == "top");
    CHECK(issues[3].related == "bottom");
    CHECK(issues[4].rule == BendRule::Direction);
    CHECK(issues[5].rule == BendRule::SharpCorner);
    h.bend_angle_deg = 0;
    CHECK(RigidFlexFoldEngine(b, {h}).audit().empty());
    b.features.clear();
    b.components.clear();
    b.traces[1].path = {{3.9, 1.2}, {-1, 1.2}};
    b.traces[2].path = {{0, 2}, {3, 2 + 3 * std::tan(pi / 12)}};
    CHECK(RigidFlexFoldEngine(b, {bend()}).audit().empty());
    b.traces[2].path.back().y += .01;
    CHECK(RigidFlexFoldEngine(b, {bend()}).audit().size() == 1);
}

TEST_CASE("Stiffeners span transitions, closed meshes and copper export deterministically", "[item673]") {
    auto b = board();
    b.stiffeners = {{"S1", "F1", "R1", rect(-3, -1.6, 0, 1), .1, .2, StiffenerMaterial::PI},
                    {"S2", "F1", "R2", rect(3.5, 5, 0, 1), .1, .2, StiffenerMaterial::FR4},
                    {"S3", "F1", "R1", rect(-3, -1, 2, 3), .1, .2, StiffenerMaterial::SS304}};
    b.components.push_back({"C1", "R1", {-5, 1, .1}, {-4, 2, .4}});
    b.traces.push_back({"T", {{-5, 1}, {6, 1}}, 0, .1, .04});
    const auto issues = RigidFlexFoldEngine(b, {bend()}).audit();
    REQUIRE(issues.size() == 1);
    CHECK(issues[0].rule == BendRule::StiffenerOverlap);
    CHECK(std::abs(issues[0].measured_mm - .4) < 1e-9);
    CHECK(issues[0].required_mm == .5);
    b.stiffeners[0].outline = rect(-3, -1.5, 0, 1);
    RigidFlexFoldEngine e(b, {bend()});
    CHECK(e.audit().empty());
    const auto scene = e.preview();
    const auto json = scene.json();
    CHECK(json == e.preview().json());
    kr::detail::JsonValue doc;
    std::string error;
    REQUIRE(kr::detail::StrictJsonParser(json).parse(doc, error));
    const auto& items = doc.obj_val.at("meshes").arr_val;
    REQUIRE(items.size() == 8);
    std::size_t vertices = 0, faces = 0;
    for (std::size_t i = 0; i < items.size(); ++i) {
        const auto& mesh = scene.meshes[i];
        const auto& item = items[i].obj_val;
        CHECK(item.at("id").str_val == mesh.id);
        CHECK(item.at("rgb").arr_val.size() == 3);
        CHECK(item.at("vertices").arr_val.size() == mesh.vertices.size());
        CHECK(item.at("triangles").arr_val.size() == mesh.triangles.size());
        vertices += mesh.vertices.size();
        faces += mesh.triangles.size();
        std::map<std::pair<std::size_t, std::size_t>, int> edges;
        for (const auto& t : mesh.triangles)
            for (int j = 0; j < 3; ++j) ++edges[{t[j], t[(j+1)%3]}];
        for (const auto& [edge, count] : edges) {
            REQUIRE(count == 1);
            REQUIRE(edges.contains({edge.second, edge.first}));
        }
    }
    const auto obj = scene.obj();
    CHECK(obj == e.preview().obj());
    std::istringstream input(obj);
    std::size_t nv = 0, nf = 0;
    for (std::string line; std::getline(input, line);) {
        if (line.starts_with("v ")) ++nv;
        if (line.starts_with("f ") || line.starts_with("l ")) {
            std::istringstream row(line.substr(2));
            int count = 0;
            for (std::size_t index; row >> index; ++count) REQUIRE((index >= 1 && index <= nv));
            if (line[0] == 'f') {
                CHECK(count == 3);
                ++nf;
            } else CHECK(count > 36);
        }
    }
    CHECK(nv == vertices);
    CHECK(nf == faces);
    b.stiffeners[0].outline = rect(-3, .5);
    CHECK_THROWS_AS(RigidFlexFoldEngine(b, {bend()}).preview(), std::invalid_argument);
}

TEST_CASE("Invalid folds and missing membership withhold previews without corrupting history", "[item673]") {
    auto b = board();
    RigidFlexFoldEngine e(b, {bend()});
    const auto before = e.save();
    auto h = bend();
    h.line_dir = {};
    CHECK_THROWS_AS(e.edit({h}), std::invalid_argument);
    h = bend();
    h.fold_fraction = 1.1;
    CHECK_THROWS_AS(e.edit({h}), std::invalid_argument);
    h = bend(181);
    CHECK_THROWS_AS(e.edit({h}), std::invalid_argument);
    h = bend();
    h.bend_radius_mm = 2;
    CHECK_THROWS_AS(e.edit({h}), std::invalid_argument);
    h.bend_radius_mm = std::numeric_limits<double>::quiet_NaN();
    CHECK_THROWS_AS(e.edit({h}), std::invalid_argument);
    CHECK_THROWS_AS(e.map("missing", {}), std::invalid_argument);
    CHECK_THROWS_AS(e.preview(-.1), std::invalid_argument);
    CHECK(e.save() == before);
    CHECK_FALSE(e.undo());
    h = bend();
    h.child = b.root;
    CHECK_THROWS_AS(e.edit({h}), std::invalid_argument);
    CHECK_THROWS_AS(e.edit({}), std::invalid_argument);
    b.traces.push_back({"T", {{0, 0}, {20, 0}}, 0, .1, .04});
    CHECK_THROWS_AS(RigidFlexFoldEngine(b, {bend()}).preview(), std::invalid_argument);
    b = board();
    b.components.push_back({"C1", "unknown", {}, {1, 1, 1}});
    CHECK_THROWS_AS(RigidFlexFoldEngine(b, {bend()}), std::invalid_argument);
    b = board();
    b.bridges[0].outline[2] = {0, 1};
    CHECK_THROWS_AS(RigidFlexFoldEngine(b, {bend()}), std::invalid_argument);
    b = board();
    b.islands[0].id = "bad\nid";
    CHECK_THROWS_AS(RigidFlexFoldEngine(b, {bend()}), std::invalid_argument);
}

TEST_CASE("Rotated regions and traces use the same axis, and islands have volume", "[item673]") {
    auto b = board();
    const auto turn = [](Vec2 p) { return rotate(p, 37) + Vec2{30, 17}; };
    for (auto* regions : {&b.islands, &b.bridges})
        for (auto& r : *regions)
            for (auto& p : r.outline) p = turn(p);
    std::reverse(b.bridges[0].outline.begin(), b.bridges[0].outline.end());
    auto h = bend();
    h.line_origin = turn({0, 0});
    h.line_dir = rotate({0, 7}, 37);
    b.traces.push_back({"oblique", {turn({-8, 2}), turn({7, 2})}, 0, .1, 0});
    RigidFlexFoldEngine e(b, {h});
    CHECK(e.audit().empty());
    const auto scene = e.preview();
    CHECK(scene.violations.empty());
    const auto exit = turn({pi - 7, 2});
    near(scene.meshes.back().vertices.back(), exit.x, exit.y, 2);
    for (auto& r : b.islands) r.thickness_mm = 2.1;
    const auto clash = RigidFlexFoldEngine(b, {h}).preview();
    REQUIRE(clash.violations.size() == 1);
    CHECK(std::abs(clash.violations.front().gap_mm + .1) < 1e-9);
}

TEST_CASE("A transition requires actual adjoining material and stiffener coverage", "[item673]") {
    auto b = board();
    b.bridges.front().outline = rect(-1.9, 4);
    CHECK_THROWS_AS(RigidFlexFoldEngine(b, {bend()}), std::invalid_argument);
    b.bridges.front().outline = rect(-2.1, 4);
    CHECK_THROWS_AS(RigidFlexFoldEngine(b, {bend()}), std::invalid_argument);
    b = board();
    b.stiffeners = {{"S", "F1", "R1", rect(-3, -1, 5, 6), .1, .2, StiffenerMaterial::PI}};
    const auto issues = RigidFlexFoldEngine(b, {bend()}).audit();
    REQUIRE(issues.size() == 1);
    CHECK(issues.front().measured_mm == 0);
    b.stiffeners.clear();
    b.features.push_back({"pad", FoldFeatureKind::SmdPad, Shape::polygon({})});
    CHECK_THROWS_AS(RigidFlexFoldEngine(b, {bend()}), std::invalid_argument);
}

TEST_CASE("A plane grazes the curved skin between preview triangles", "[item673]") {
    auto b = board();
    const double tilt = pi / 72;
    const double support = 1.05 + std::sin(tilt);
    b.enclosure.push_back({"wall", {std::cos(tilt), 0, std::sin(tilt)}, support - .0001});
    const auto pose = RigidFlexFoldEngine(b, {bend()}).preview();
    REQUIRE(pose.violations.size() == 1);
    CHECK(pose.violations[0].first == "F1");
    CHECK(std::abs(pose.violations[0].gap_mm + .0001) < 1e-9);
    auto h = bend();
    h.bend_radius_mm = .04;
    RigidFlexFoldEngine collapsed(b, {h});
    CHECK(collapsed.audit().at(0).required_mm == 1);
    CHECK_THROWS_AS(collapsed.preview(), std::invalid_argument);
}

}  // namespace
