// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/copper_fault_overlay.hpp"

#include "kr/router.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <fstream>
#include <iterator>
#include <limits>

namespace {
using namespace kr;
constexpr auto checks = CopperSource::checks;
constexpr auto live = CopperSource::preview;

ReviewMarker marker(const std::string& key) {
    return {ReviewView::board, "board.kicad_pcb", key, {}, "Check the copper."};
}

ReviewResult result() {
    return {7, "revision-7", {ReviewState::failed, {marker("track"), marker("pad")}, {}}};
}

CopperFault straight(std::string layer = "F.Cu", double gap = 3) {
    CopperFault f;
    f.marker = marker("track");
    f.layer = layer;
    f.rule = "HV to signal";
    f.actual_um = gap;
    f.limit_um = 10;
    f.sides[0] = {{"track", "HV", layer, Shape::capsule({0, 0}, {100, 0}, 2)}};
    f.sides[1] = {{"pad", "S", layer, Shape::circle({50, 5 + gap}, 3)}};
    return f;
}

CopperFault bridge() {
    auto f = straight();
    f.kind = CopperFaultKind::short_circuit;
    f.nets = {"HV", "S"};
    f.rule = "Short";
    f.actual_um.reset();
    f.limit_um.reset();
    f.sides[1][0].shape = Shape::rect(45, 1, 55, 9);
    f.sides[1].push_back({"via", "S", "F.Cu", Shape::circle({55, 2}, 3)});
    return f;
}

void position(Vec2 actual, Vec2 expected) {
    CHECK(norm(actual - expected) < 1e-9);
}

TEST_CASE("Each error at one point has its own rule and view", "[copper-fault]") {
    CopperFaultOverlay model(7);
    auto a = straight();
    auto b = straight("B.Cu", 4.25);
    a.point = b.point = Vec2{50, 2};
    b.rule = "Pad floor";
    b.limit_um = 8;
    b.marker = marker("pad");
    model.check("DRC", result(), {a, b});
    auto local = model.lists(checks, {}, CopperHit{{50, 2}, 0}).clearance_errors;
    REQUIRE(local.visible_count() == 2);
    CHECK(local.source_count == 2);
    for (std::size_t i = 0; i < 2; ++i) {
        const auto& row = local.rows[i];
        const auto& fault = i == 0 ? a : b;
        CHECK(row.scope == "DRC");
        CHECK(row.layer == fault.layer);
        CHECK(row.rule == fault.rule);
        CHECK(row.actual_um == fault.actual_um);
        CHECK(row.limit_um == fault.limit_um);
        CHECK(std::string(row.units) == "um");
        REQUIRE(row.gap);
        position(row.gap->edge_a, {50, 2});
        position(row.gap->edge_b, {50, 2 + *fault.actual_um});
        auto view = model.select(row.id);
        REQUIRE(view.viewport);
        CHECK(view.viewport->contains(row.gap->edge_a));
        CHECK(view.viewport->contains(row.gap->edge_b));
        CHECK(view.viewport->x0 < 50);
        CHECK(view.viewport->x1 > 50);
        CHECK(view.viewport->x1 - view.viewport->x0 < 10);
        REQUIRE(view.labels.size() == 2);
        position(view.labels[0].position, row.gap->edge_a);
        position(view.labels[1].position, row.gap->edge_b);
        CHECK(view.labels[0].text == (i == 0 ? "Actual 3 um" : "Actual 4.25 um"));
        CHECK(view.labels[1].text == (i == 0 ? "Limit 10 um" : "Limit 8 um"));
    }
    auto at_edge = model.lists(checks, {}, CopperHit{{50, 6.25}, 0.1}).clearance_errors;
    REQUIRE(at_edge.visible_count() == 1);
    CHECK(at_edge.rows[0].id == local.rows[1].id);
    CHECK(at_edge.source_count == 2);
}

TEST_CASE("A cursor move changes the nearest edge at a bend and preserves both checks", "[copper-fault]") {
    CopperFaultOverlay model(7);
    model.check("local", result(), {straight()});
    const auto saved = model.lists(checks).clearance_errors.rows.at(0);
    const std::vector<std::string> layers{"F.Cu"};
    const double d = std::sqrt(0.5);
    CopperPiece obstacle{"pad", "S", "F.Cu", Shape::circle({15 - 6*d, 5 + 6*d}, 2)};
    auto trace = straight().sides[0];
    trace.front().shape = Shape::capsule({0, 0}, {10, 0}, 1);
    Violation report{"Clearance", 0, 1, {0, 0}, ClearanceMeasurement{norm(obstacle.shape.a - Vec2{10, 0}) - 3, {}, 0}};
    model.preview(7, {trace_clearance(report, layers, "Class A", 10, trace, obstacle)});
    auto first = model.lists(live).clearance_errors.rows.at(0);
    REQUIRE(first.gap);
    position(first.gap->edge_a, Vec2{10, 0} + (obstacle.shape.a - Vec2{10, 0}) * (1 / (*first.actual_um + 3)));
    model.check("remote", result(), {bridge()});
    CHECK(model.lists(live).clearance_errors.rows.at(0).id == first.id);
    trace.push_back({"bend", "HV", "F.Cu", Shape::capsule({10, 0}, {20, 10}, 1)});
    report.clearance->actual_um = 3;
    model.preview(7, {trace_clearance(report, layers, "Class A", 10, trace, obstacle)});
    const auto second = model.lists(live).clearance_errors.rows.at(0);
    REQUIRE(second.gap);
    position(second.gap->edge_a, {15 - d, 5 + d});
    position(second.gap->edge_b, {15 - 4*d, 5 + 4*d});
    CHECK(second.rule == "Class A");
    CHECK_FALSE(model.select(first.id).reason.empty());
    CHECK(model.lists(checks).clearance_errors.rows.at(0).id == saved.id);
    CHECK(model.lists(checks).connectivity_errors.visible_count() == 1);
    model.preview(7, {});
    CHECK(model.lists(live).clearance_errors.source_count == 0);
    CHECK(model.select(saved.id).viewport.has_value());
    report.clearance.reset();
    model.preview(7, {trace_clearance(report, layers, "Class A", 10, trace, obstacle)});
    CHECK_FALSE(model.lists(live).clearance_errors.rows.at(0).reason.empty());
}

TEST_CASE("A filter keeps source counts and a short marks only the reported copper", "[copper-fault]") {
    CopperFaultOverlay model(7);
    CopperFault open;
    open.kind = CopperFaultKind::open;
    open.layer = "B.Cu";
    open.point = Vec2{22, 11};
    open.marker = marker("pad");
    auto unrelated = straight();
    unrelated.sides[0][0].object = "another HV track";
    model.check("DRC", result(), {bridge(), open, unrelated, straight("B.Cu")});
    auto front = model.lists(checks, "F.Cu");
    CHECK(front.clearance_errors.source_count == 2);
    CHECK(front.connectivity_errors.source_count == 2);
    CHECK(front.clearance_errors.visible_count() == 1);
    REQUIRE(front.connectivity_errors.visible_count() == 1);
    auto view = model.select(front.connectivity_errors.rows[0].id);
    REQUIRE(view.labels.size() == 2);
    CHECK(view.labels[0].text == "HV");
    CHECK(view.labels[1].text == "S");
    position(view.labels[0].position, {0, 0});
    position(view.labels[1].position, {45, 1});
    REQUIRE(view.marks.size() == 3);
    CHECK(view.marks[0].object == "track");
    CHECK(view.marks[1].object == "pad");
    CHECK(view.marks[2].object == "via");
    CHECK(model.lists(checks, {}, CopperHit{{55, 2}, 0}).connectivity_errors.visible_count() == 1);
    auto back = model.lists(checks, "B.Cu").connectivity_errors;
    REQUIRE(back.visible_count() == 1);
    auto other = model.select(back.rows[0].id);
    REQUIRE(other.viewport);
    CHECK(other.viewport->contains(*open.point));
    CHECK(other.marks.empty());
    CHECK(other.labels.empty());
    model.check("DRC", result(), {});
    CHECK(model.lists(checks).connectivity_errors.source_count == 0);
}

TEST_CASE("Stale and missing locations cannot supply a copper mark", "[copper-fault]") {
    CopperFaultOverlay model(7);
    auto report = result();
    const auto original = report.outcome.markers;
    model.check("DRC", report, {straight(), bridge()});
    model.preview(7, {straight()});
    auto before = model.lists(checks);
    model.changed(7);
    CHECK(model.lists(live).clearance_errors.visible_count() == 1);
    model.changed(8);
    model.preview(7, {straight()});
    CHECK(model.lists(live).clearance_errors.source_count == 0);
    for (auto id : {before.clearance_errors.rows.at(0).id, before.connectivity_errors.rows.at(0).id}) {
        auto view = model.select(id);
        CHECK_FALSE(view.reason.empty());
        CHECK_FALSE(view.viewport);
        CHECK(view.labels.empty());
        CHECK(view.marks.empty());
    }
    CHECK_FALSE(model.lists(checks).clearance_errors.rows.at(0).gap);
    CHECK(model.lists(checks, {}, CopperHit{{50, 2}, 100}).connectivity_errors.visible_count() == 0);
    model.check("late", report, {straight()});
    model.check("DRC", report, {});
    CHECK(model.lists(checks).clearance_errors.source_count == 2);
    CHECK_FALSE(model.lists(checks).clearance_errors.rows.at(1).reason.empty());
    CHECK(report.outcome.markers == original);
}

TEST_CASE("Invalid evidence gives a reason without a partial highlight", "[copper-fault]") {
    CopperFaultOverlay model(7);
    auto f = bridge();
    SECTION("Wrong net on the last via") { f.sides[1].back().net = "OTHER"; }
    SECTION("Same net twice") { f.nets[1] = f.nets[0]; }
    SECTION("Wrong layer") { f.sides[0].front().layer = "B.Cu"; }
    SECTION("Missing copper identity") { f.sides[1].clear(); }
    SECTION("Unknown marker") { f.marker = marker("missing"); }
    SECTION("No coordinates") { f.kind = CopperFaultKind::open; f.sides = {}; }
    SECTION("Invalid point") { f.point = Vec2{std::numeric_limits<double>::infinity(), 0}; }
    SECTION("Invalid radius") { f.sides[0][0].shape.r = -1; }
    model.check("DRC", result(), {f});
    const auto row = model.lists(checks).connectivity_errors.rows.at(0);
    CHECK_FALSE(row.reason.empty());
    CHECK_FALSE(row.point);
    auto view = model.select(row.id);
    CHECK(view.reason == row.reason);
    CHECK(view.labels.empty());
    CHECK(view.marks.empty());
    CHECK_FALSE(view.viewport);
}

TEST_CASE("A polygon edge gives the measured gap and a bad report cannot move it", "[copper-fault]") {
    CopperFaultOverlay model(7);
    auto f = straight();
    f.sides[1][0].shape = Shape::rect(30, 5, 40, 20);
    f.actual_um.reset();
    model.preview(7, {f});
    const auto row = model.lists(live).clearance_errors.rows.at(0);
    REQUIRE(row.gap);
    CHECK(row.actual_um == 3);
    CHECK(row.gap->edge_a.y == 2);
    CHECK(row.gap->edge_b.y == 5);
    CHECK(row.gap->edge_a.x == row.gap->edge_b.x);
    SECTION("Different measurement") { f.actual_um = 2; }
    SECTION("Missing limit") { f.limit_um.reset(); }
    SECTION("Overlap") { f.sides[1][0].shape = Shape::circle({50, 0}, 1); }
    model.preview(7, {f});
    const auto refused = model.lists(live).clearance_errors.rows.at(0);
    CHECK_FALSE(refused.reason.empty());
    CHECK_FALSE(refused.gap);
}

TEST_CASE("A drilled pad can touch the trace or have a positive gap", "[copper-fault]") {
    CopperFaultOverlay model(7);
    for (double gap : {0.0, 3.0}) {
        auto f = straight("F.Cu", gap);
        auto& pad = f.sides[1][0].shape;
        pad.holes.push_back(Shape::circle(pad.a, 1));
        model.preview(7, {f});
        auto row = model.lists(live).clearance_errors.rows.at(0);
        REQUIRE(row.gap);
        position(row.gap->edge_a, {50, 2});
        position(row.gap->edge_b, {50, 2 + gap});
        const auto view = model.select(row.id);
        REQUIRE(view.viewport);
        CHECK(view.viewport->x1 > view.viewport->x0);
        CHECK(view.viewport->y1 > view.viewport->y0);
    }
}

TEST_CASE("The selection uses the saved marker and leaves the board bytes unchanged", "[copper-fault]") {
    auto report = result();
    auto& board = report.outcome.markers[0].file;
    board = std::filesystem::path(KR_SOURCE_DIR) / "tests/fixtures/arc-pair.kicad_pcb";
    auto bytes = [&]() {
        std::ifstream file(board, std::ios::binary);
        REQUIRE(file.good());
        return std::string(std::istreambuf_iterator<char>(file), {});
    };
    const auto before = bytes();
    REQUIRE_FALSE(before.empty());
    auto f = straight();
    f.marker = report.outcome.markers[0];
    CopperFaultOverlay model(7);
    model.check("DRC", report, {f});
    const auto row = model.lists(checks).clearance_errors.rows.at(0);
    REQUIRE(model.select(row.id).viewport);
    model.changed(8);
    CHECK_FALSE(model.select(row.id).viewport);
    CHECK(bytes() == before);
}
}  // namespace
