// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include "kr/assembly_view_3d.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace {
using namespace kr;
using G = AssemblyGroup;
using V = MechPoint;
using Controller = AssemblyView3dController;
const std::string revision(64, 'a');
const std::string lower = "stack/lower_pcb/J1", upper = "stack/upper_pcb/J1";
const std::map<std::string, V> motion{
    {"lower", {0, 0, -10}}, {"upper", {0, 0, 20}}, {"motor", {12, 0, 0}}, {"fixed", {}}};

MechBody box(V size, V center = {}) {
    MechBody body;
    const auto x = size.x / 2, y = size.y / 2, z = size.z / 2;
    body.vertices = {{-x, -y, -z}, {x, -y, -z}, {x, y, -z}, {-x, y, -z},
                     {-x, -y, z},  {x, -y, z},  {x, y, z},  {-x, y, z}};
    body.faces = {{0, 3, 2, 1}, {4, 5, 6, 7}, {0, 1, 5, 4}, {1, 2, 6, 5}, {2, 3, 7, 6}, {3, 0, 4, 7}};
    body.pose.translation = center;
    return body;
}

std::vector<AssemblyInstance> parts() {
    const auto board = box({10, 8, 1});
    const auto plug = box({2, 1, 4});
    return {
        {"stack/lower_pcb", G::InternalPcb, "lower", {{0, 0, 0.5}}, {board}},
        {"stack/upper_pcb", G::InternalPcb, "upper", {{0, 0, 9.5}}, {board}},
        {lower, G::Connector, "lower", {{0, 0, 3}}, {plug}},
        {upper, G::Connector, "upper", {{0, 0, 7}, {0, 1, 0}, {-1, 0, 0}, {0, 0, 1}}, {plug}},
        {"stack/motor", G::Actuator, "motor", {{5, 0, 5}}, {box({2, 2, 2})}},
        {"stack/case", G::Enclosure, "fixed", {}, {box({1, 8, 10}, {6, 0, 5}), box({1, 8, 10}, {-6, 0, 5})}},
        {"stack/pillar", G::Standoff, "fixed", {{3, 3, 5}}, {box({1, 1, 8})}},
        {"stack/jig", G::Fixture, "fixed", {{0, -6, 5}}, {box({2, 1, 4})}}};
}

Controller stack() {
    return {revision,
            parts(),
            motion,
            {{lower, upper, {0, 0, 2}, {0, 0, -2}}, {upper, "stack/motor", {0, 0, -2}, {-1, 0, 0}}}};
}

void check_point(V p, V expected) {
    CHECK(std::abs(p.x - expected.x) < 1e-9);
    CHECK(std::abs(p.y - expected.y) < 1e-9);
    CHECK(std::abs(p.z - expected.z) < 1e-9);
}

detail::JsonValue parse(const std::string& json) {
    detail::JsonValue value;
    std::string error;
    REQUIRE(detail::StrictJsonParser(json).parse(value, error));
    return value;
}

TEST_CASE("Spread moves rigid groups continuously and picking inverts the displayed frame",
          "[item728][assembly_view_3d]") {
    auto scene = stack();
    const auto original = scene.snapshot_obj();
    CHECK(scene.frame().guides.empty());
    for (int i = 0; i < 100; ++i) {
        scene.set_spread(100);
        CHECK(scene.display_transform(1).origin.z == 29.5);
        scene.set_spread(0);
        for (std::size_t j = 0; j < scene.instances().size(); ++j) {
            const auto& stored = scene.instances()[j].assembled;
            const auto display = scene.display_transform(j);
            REQUIRE(display.origin.x == stored.origin.x);
            REQUIRE(display.origin.y == stored.origin.y);
            REQUIRE(display.origin.z == stored.origin.z);
        }
    }
    CHECK(scene.snapshot_obj() == original);
    scene.set_spread(12.5);
    check_point(scene.display_transform(3).origin, {0, 0, 9.5});
    scene.set_spread(50);
    check_point(scene.display_transform(3).origin, {0, 0, 17});
    check_point(scene.display_transform(4).origin, {11, 0, 5});
    const auto frame = scene.frame();
    REQUIRE(frame.guides.size() == 2);
    check_point(frame.guides[0][0], {0, 0, 0});
    check_point(frame.guides[0][1], {0, 0, 15});
    check_point(frame.guides[1][1], {10, 0, 5});
    const auto hit = scene.pick({-4, 0.75, 17}, {2, 0, 0});
    REQUIRE(hit);
    CHECK(hit->instance_path == upper);
    check_point(hit->display_point, {-0.5, 0.75, 17});
    check_point(hit->local_point, {0.75, 0.5, 0});
    check_point(hit->assembled_point, {-0.5, 0.75, 7});
    const auto other = scene.pick({-4, 0, -2}, {1, 0, 0});
    REQUIRE(other);
    CHECK(other->instance_path == lower);
    CHECK_FALSE(scene.pick({99, 99, 99}, {0, 0, 1}));
    CHECK(scene.snapshot_obj().find("l -2 -1") != std::string::npos);
    CHECK(scene.snapshot_svg().find("stroke-dasharray") != std::string::npos);
    CHECK(parse(scene.scene_json()).obj_val.at("guides").arr_val.size() == 2);
}

TEST_CASE("Ghost pass follows opaque depth writes and sorts along the view direction",
          "[item728][assembly_view_3d]") {
    auto scene = stack();
    auto view = scene.view();
    view.camera_pose.azimuth_deg = 0;
    view.camera_pose.elevation_deg = 0;
    view.opacities[G::Fixture] = 0.45;
    scene.set_view(view);
    const auto frame = scene.frame();
    double previous = std::numeric_limits<double>::infinity();
    int solid = 0, transparent = 0, rims = 0;
    for (const auto& t : frame.triangles) {
        if (t.depth_write) {
            CHECK(transparent == 0);
            CHECK(t.opacity == 1);
            ++solid;
        } else {
            CHECK(t.depth_mm <= previous);
            previous = t.depth_mm;
            CHECK(t.opacity == (t.instance == 5 ? 0.25 : 0.45));
            if (t.rim > 0) {
                CHECK(t.instance == 5);
                ++rims;
            }
            ++transparent;
        }
    }
    CHECK(solid == 72);
    CHECK(transparent == 36);
    CHECK(rims == 16);
    CHECK(frame.triangles.back().vertices[0].x == 6.5);
    view.camera_pose.azimuth_deg = 180;
    scene.set_view(view);
    const auto reverse = scene.frame();
    CHECK(reverse.triangles.back().vertices[0].x == -6.5);
    view.opacities[G::Enclosure] = 0;
    view.visible_groups.erase(G::Fixture);
    scene.set_view(view);
    CHECK(scene.frame().triangles.size() == 72);
}

TEST_CASE("Clipping and exploding cannot erase or move an assembled penetration",
          "[item728][assembly_view_3d]") {
    auto scene = stack();
    REQUIRE(scene.witnesses().size() == 1);
    const auto w = scene.witnesses().front();
    CHECK(w.first == "stack/motor");
    CHECK(w.second == "stack/case");
    CHECK(w.gap_mm == -0.5);
    CHECK(w.assembled_point.x >= 5.5);
    CHECK(w.assembled_point.x <= 6);
    const auto verify = [&] {
        const auto f = scene.frame();
        REQUIRE(f.markers.size() == 1);
        const auto& marker = f.markers.front();
        CHECK(marker.first == w.first);
        CHECK(marker.second == w.second);
        CHECK(marker.first_face == w.first_face);
        CHECK(marker.second_face == w.second_face);
        CHECK(marker.gap_mm == w.gap_mm);
        check_point(marker.assembled_point, w.assembled_point);
        CHECK(scene.snapshot_obj().ends_with("p -1\n"));
        CHECK(scene.snapshot_svg().find("class=\"interference\"") != std::string::npos);
    };
    verify();
    auto view = scene.view();
    view.clip_plane = AssemblySection{{0, 0, 2}, 5};
    scene.set_view(view);
    verify();
    const auto frame = scene.frame();
    REQUIRE(frame.sections.size() == 3);
    int boards = 0;
    double area = 0;
    for (const auto& t : frame.triangles) {
        if (t.instance == 1) {
            ++boards;
            for (auto p : t.vertices) CHECK(p.z >= 9);
        }
        if (t.instance == 5 || t.instance == 7)
            for (auto p : t.vertices) CHECK(p.z <= 5);
        if (!t.cap) continue;
        const auto [a, b, c] = t.vertices;
        const auto twice = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
        CHECK(twice > 0);
        area += twice / 2;
    }
    CHECK(boards == 12);
    CHECK(std::abs(area - 18) < 1e-9);
    for (const auto& section : frame.sections) {
        CHECK(section.vertices.size() == 8);
        for (auto p : section.vertices) CHECK(p.z == 5);
    }
    const auto cap = scene.pick({6.25, 2, 12}, {0, 0, -1});
    REQUIRE(cap);
    CHECK(cap->instance_path == "stack/case");
    check_point(cap->display_point, {6.25, 2, 5});
    const auto json = scene.scene_json();
    CHECK(parse(json).obj_val.at("sections").arr_val.size() == 3);
    CHECK(json == scene.scene_json());
    CHECK(scene.snapshot_obj().find("_section") != std::string::npos);
    CHECK(scene.snapshot_svg().find("class=\"section\"") != std::string::npos);
    scene.set_spread(100);
    verify();
    view.clip_plane->offset_mm = -1;
    scene.set_view(view);
    CHECK(scene.frame().sections.empty());
    CHECK_FALSE(scene.pick({6.25, 2, 12}, {0, 0, -1}));
    verify();
    view.visible_groups.clear();
    scene.set_view(view);
    CHECK(scene.frame().triangles.empty());
    verify();
    scene.recall("2 Assembled", true);
    verify();
}

// Every directed mesh edge must have exactly one oppositely wound neighbour,
// including the diagonals that the clipping plane cuts in two.
void check_closed(const AssemblyFrame& frame) {
    using Point = std::array<double, 3>;
    std::map<std::pair<Point, Point>, int> edges;
    for (const auto& triangle : frame.triangles) {
        for (std::size_t i = 0; i < 3; ++i) {
            const auto a = triangle.vertices[i], b = triangle.vertices[(i + 1) % 3];
            ++edges[{{a.x, a.y, a.z}, {b.x, b.y, b.z}}];
        }
    }
    REQUIRE_FALSE(edges.empty());
    for (const auto& [edge, count] : edges) {
        CHECK(count == 1);
        REQUIRE(edges.contains({edge.second, edge.first}));
    }
}

TEST_CASE("Oblique and tangent sections preserve ports and on-plane edges", "[item728][assembly_view_3d]") {
    auto scene = stack();
    auto view = scene.view();
    view.visible_groups = {G::Enclosure};
    view.clip_plane = AssemblySection{{1, 0, 1}, 11 / std::sqrt(2.0)};
    scene.set_view(view);
    auto f = scene.frame();
    REQUIRE(f.sections.size() == 1);
    check_closed(f);
    for (auto p : f.sections.front().vertices) CHECK(std::abs(p.x + p.z - 11) < 1e-9);
    for (const auto& t : f.triangles)
        for (auto p : t.vertices) CHECK(p.x + p.z <= 11 + 1e-9);
    CHECK_FALSE(scene.pick({0, 0, 20}, {0, 0, -1}));
    view.clip_plane = AssemblySection{{1, 1, 0}, 9.5 / std::sqrt(2.0)};
    scene.set_view(view);
    f = scene.frame();
    REQUIRE(f.sections.size() == 1);
    check_closed(f);
    for (auto p : f.sections.front().vertices) CHECK(std::abs(p.x + p.y - 9.5) < 1e-9);
    view.clip_plane = AssemblySection{{1, 0, 0}, 6.5};
    scene.set_view(view);
    CHECK(scene.frame().sections.empty());
    CHECK(scene.frame().triangles.size() == 24);
    view.clip_plane->offset_mm = 5.5;
    scene.set_view(view);
    CHECK(scene.frame().triangles.size() == 12);
}

TEST_CASE("A clearance breach across a diagonal gap remains anchored through a cut",
          "[item728][assembly_view_3d]") {
    const auto body = box({2, 2, 2});
    Controller scene(revision,
                     {{"drive/shaft", G::Actuator, "motor", {}, {body}},
                      {"drive/cover", G::Enclosure, "fixed", {{2.3, 2.4, 0}}, {body}}},
                     motion, {}, 0.6);
    const auto before = scene.frame();
    REQUIRE(before.markers.size() == 1);
    CHECK(std::abs(before.markers.front().gap_mm - 0.5) < 1e-9);
    CHECK(before.markers.front().limit_mm == 0.6);
    scene.recall("C Housing Cutaway", true);
    scene.set_spread(90);
    const auto after = scene.frame();
    REQUIRE(after.markers.size() == 1);
    CHECK(after.markers.front().gap_mm == before.markers.front().gap_mm);
    check_point(after.markers.front().assembled_point, before.markers.front().assembled_point);
}

TEST_CASE("Named inspections round-trip full view state and reject stale identities",
          "[item728][assembly_view_3d]") {
    auto scene = stack();
    auto view = scene.view();
    view.selected_instance_path = upper;
    view.label_mask = 0xff00ff00;
    view.visible_groups.erase(G::Actuator);
    view.opacities[G::Enclosure] = 0.12345678901234567;
    view.clip_plane = AssemblySection{{1, 2, -3}, -2.125, {G::Fixture}};
    view.camera_pose = {{1, 2, 3}, 25, -30, 10};
    view.separation_mm.at("upper") = {1, 2, 3};
    view.spread_pct = 51.5;
    scene.set_view(view);
    const std::string name = "Check \"J1\" \\ socket";
    scene.save_preset(name);
    const auto json = scene.preset_json(name);
    auto restored = stack();
    REQUIRE(restored.load_preset(json).loaded());
    CHECK(restored.preset_json(name) == json);
    restored.recall(name, true);
    CHECK(restored.view().selected_instance_path == upper);
    CHECK(restored.view().label_mask == view.label_mask);
    CHECK(restored.view().opacities == view.opacities);
    CHECK(restored.view().visible_groups == view.visible_groups);
    check_point(restored.view().camera_pose.target, {1, 2, 3});
    check_point(restored.view().separation_mm.at("upper"), {1, 2, 3});
    CHECK(restored.view().clip_plane->clip_groups == std::set<G>{G::Fixture});
    CHECK(restored.snapshot_obj() == scene.snapshot_obj());
    CHECK(restored.snapshot_svg() == scene.snapshot_svg());
    CHECK(restored.load_preset(scene.preset_json("2 Assembled")).loaded());

    auto changed = parts();
    changed.erase(changed.begin() + 3);
    Controller missing(revision, changed, motion);
    const auto before = missing.scene_json();
    const auto report = missing.load_preset(json);
    CHECK_FALSE(report.loaded());
    CHECK(report.missing_instances == std::vector<std::string>{upper});
    CHECK_THROWS_AS(missing.recall(name), std::out_of_range);
    CHECK(missing.scene_json() == before);
    CHECK(missing.load_preset(scene.preset_json("2 Assembled")).missing_instances ==
          report.missing_instances);
    Controller later(std::string(64, 'b'), parts(), motion);
    CHECK(later.load_preset(json).revision_mismatch);
    CHECK_THROWS_AS(later.recall(name), std::out_of_range);
    CHECK_THROWS_AS(restored.load_preset(json + "!"), std::invalid_argument);
    auto malformed = json;
    malformed.replace(malformed.find("51.5"), 4, "101");
    CHECK_THROWS_AS(restored.load_preset(malformed), std::invalid_argument);
    CHECK_THROWS_AS(restored.load_preset("{}"), std::invalid_argument);
    CHECK(restored.preset_json(name) == json);
}

TEST_CASE("Preset motion starts at the displayed pose and can snap or be interrupted",
          "[item728][assembly_view_3d]") {
    auto scene = stack();
    scene.recall("1 Exploded");
    CHECK(scene.transitioning());
    scene.advance(0.5);
    CHECK(scene.view().spread_pct == 50);
    const auto distance = scene.view().camera_pose.distance_mm;
    scene.recall("4 Bottom I/O");
    CHECK(scene.view().camera_pose.distance_mm == distance);
    scene.advance(0.5);
    CHECK(scene.view().camera_pose.elevation_deg == -30);
    CHECK(scene.view().spread_pct == 25);
    scene.advance(0.6, true);
    CHECK_FALSE(scene.transitioning());
    CHECK(scene.view().camera_pose.elevation_deg == -90);
    CHECK(scene.view().spread_pct == 0);
    scene.recall("C Housing Cutaway", true);
    CHECK(scene.view().clip_plane.has_value());
    CHECK_FALSE(scene.transitioning());
    scene.recall("1 Exploded");
    scene.advance(1);
    CHECK(scene.view().spread_pct == 100);
    CHECK(scene.active_preset() == "1 Exploded");
    CHECK_FALSE(scene.view().clip_plane);
    scene.recall("2 Assembled");
    scene.advance(0.25);
    scene.set_spread(42);
    scene.advance(1);
    CHECK(scene.view().spread_pct == 42);
    CHECK(scene.active_preset().empty());
    CHECK_FALSE(scene.transitioning());
}

TEST_CASE("Animated sections sweep from the outer wall and reverse without jumping",
          "[item728][assembly_view_3d]") {
    auto scene = stack();
    scene.recall("C Housing Cutaway");
    CHECK_FALSE(scene.view().clip_plane);
    scene.advance(0.1);
    REQUIRE(scene.view().clip_plane);
    CHECK(std::abs(scene.view().clip_plane->offset_mm - 5.85) < 1e-9);
    CHECK(scene.frame().sections.size() == 1);
    const auto snapshot = scene.snapshot_obj();
    scene.recall("2 Assembled");
    CHECK(scene.snapshot_obj() == snapshot);
    scene.advance(0.5);
    CHECK(std::abs(scene.view().clip_plane->offset_mm - 6.175) < 1e-9);
    scene.recall("C Housing Cutaway");
    scene.advance(0.5);
    CHECK(std::abs(scene.view().clip_plane->offset_mm - 3.0875) < 1e-9);
    scene.advance(1);
    CHECK(scene.view().clip_plane->offset_mm == 0);
    scene.recall("2 Assembled", true);
    CHECK_FALSE(scene.view().clip_plane);
}

TEST_CASE("Invalid shapes, inputs and view edits cannot corrupt the last valid frame",
          "[item728][assembly_view_3d]") {
    auto items = parts();
    items[1].assembled.x.x = -1;
    CHECK_THROWS_AS(Controller(revision, items, motion), std::invalid_argument);
    items = parts();
    items[1].instance_path = lower;
    CHECK_THROWS_AS(Controller(revision, items, motion), std::invalid_argument);
    items = parts();
    items[1].pieces[0].faces.pop_back();
    CHECK_THROWS_AS(Controller(revision, items, motion), std::invalid_argument);
    CHECK_THROWS_AS(Controller("short", parts(), motion), std::invalid_argument);
    CHECK_THROWS_AS(Controller(revision, parts(), {}), std::invalid_argument);
    auto scene = stack();
    const auto initial = scene.scene_json();
    CHECK_THROWS_AS(scene.pick({}, {}), std::invalid_argument);
    CHECK_THROWS_AS(scene.set_spread(-0.1), std::invalid_argument);
    CHECK_THROWS_AS(scene.set_spread(std::numeric_limits<double>::quiet_NaN()), std::invalid_argument);
    CHECK_THROWS_AS(scene.advance(2), std::invalid_argument);
    CHECK_THROWS_AS(scene.save_preset("bad\nname"), std::invalid_argument);
    auto v = scene.view();
    v.opacities[G::Fixture] = 1.1;
    CHECK_THROWS_AS(scene.set_view(v), std::invalid_argument);
    v = scene.view();
    v.clip_plane = AssemblySection{{}, 0};
    CHECK_THROWS_AS(scene.set_view(v), std::invalid_argument);
    v = scene.view();
    v.selected_instance_path = "J1";
    CHECK_THROWS_AS(scene.set_view(v), std::invalid_argument);
    CHECK(scene.scene_json() == initial);
}
}  // namespace
