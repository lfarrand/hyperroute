// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/dense_hit_picker.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace {
using namespace kr;
using Kind = GuiPcbKind;
using Hits = DenseHitPicker::Hits;
using Direction = DenseHitPicker::Direction;

const std::vector<std::string> stack{"F.Cu", "In1.Cu", "B.Cu"};

DensePickView make_view() {
    CanvasView canvas;
    for (const auto& layer : stack) canvas.layers[layer] = true;
    canvas.active = stack.front();
    return {{{1024, 768}, {}, 1}, CanvasFocus(canvas), {}, {}};
}

DensePrimitive primitive(std::string key, Kind kind, Shape shape,
                         std::vector<std::size_t> layers = {0}, bool locked = false) {
    return {std::move(key), {kind, 0, 0, std::move(shape), std::move(layers)}, locked};
}

std::vector<DensePrimitive> board() {
    auto zone = Shape::rect(-10000, -10000, 10000, 10000);
    zone.holes.push_back(Shape::rect(100, 100, 200, 200));
    const auto pad = Shape::circle({}, 10);
    return {
        primitive("zone", Kind::Zone, zone),
        primitive("trace", Kind::Segment, Shape::capsule({-80, 0}, {80, 0}, 2)),
        primitive("pad-B", Kind::Pad, pad),
        primitive("pad-A", Kind::Pad, pad),
        primitive("pad-A", Kind::Pad, Shape::rect(-10, -10, 10, 10)),
        primitive("via", Kind::Via, Shape::circle({}, 4), {0, 1, 2}),
        primitive("inner", Kind::Arc, Shape::capsule({0, -5}, {0, 5}, 1), {1}),
        primitive("back", Kind::Pad, Shape::circle({}, 1), {2}, true),
        primitive("part", Kind::Part, Shape::rect(-40, -20, 40, 20)),
        primitive("outside", Kind::Part, Shape::rect(20000, -200, 20300, 200), {2})
    };
}

const Hits front{"via", "pad-A", "pad-B", "trace", "part", "inner", "back", "zone"};

TEST_CASE("907 Dense picking and ruler use the same inverse as the grid", "[907][dense452]") {
    DenseHitPicker picker;
    auto view = make_view();
    picker.load(1, stack, board());
    picker.build_after_frame();
    auto& cam = view.camera;
    cam.center = {11, 13};
    cam.scale = 2.5;
    for (double angle : {15., 37.5, 90., 180., 243.}) {
        cam.theta_deg = angle;
        const double radians = angle * std::acos(-1.) / 180;
        const Vec2 pixel{512 + 2.5 * (49 * std::cos(radians) + 13 * std::sin(radians)),
                         384 + 2.5 * (49 * std::sin(radians) - 13 * std::cos(radians))};
        REQUIRE(norm(cam.world(pixel) - Vec2{60, 0}) < 1e-10);
        CHECK(norm(cam.screen({60, 0}) - pixel) < 1e-10);
        CHECK(picker.hits(view, pixel) == Hits{"trace", "zone"});
        CHECK(picker.scan(view, pixel) == picker.hits(view, pixel));
        CHECK(std::abs(cam.measure(pixel, cam.screen({63, 4})) - 5) < 1e-10);
        CHECK(picker.cycle(view, cam.screen(cam.center)) == "part");
        CHECK(picker.cycle(view, cam.screen(cam.center)) == "zone");
        const auto lines = cam.grid(10);
        REQUIRE_FALSE(lines.empty());
        for (const auto& line : lines) {
            const auto a = cam.world(line.a), b = cam.world(line.b);
            const double axis = std::abs(a.x - b.x) < 1e-9 ? a.x : a.y;
            CHECK(std::min(std::abs(a.x - b.x), std::abs(a.y - b.y)) < 1e-9);
            CHECK(std::abs(std::remainder(axis, 10.)) < 1e-9);
        }
    }
    cam.reset_rotation();
    CHECK(cam.theta_deg == 0);
    CHECK(cam.grid(0).empty());
    CHECK(cam.grid(0.001).size() <= 402);
}

TEST_CASE("Dense picking matches the scan at two scales and after layer changes", "[dense452]") {
    DenseHitPicker picker;
    auto view = make_view();
    picker.load(7, stack, board());
    const auto compare = [&] {
        for (double scale : {0.015625, 8.0}) {
            view.camera.scale = scale;
            for (Vec2 point : std::vector<Vec2>{{}, {9, 9}, {80, 2}, {82, 2}, {150, 150},
                     {100.125, 110}, {100, 110}, {-10000, -10000}, {10000, 1}, {20001, 0},
                     {20300, 200}, {20301, 200}}) {
                CAPTURE(scale, point.x, point.y);
                view.camera.center = point - Vec2{1, 2};
                const auto pixel = view.focus.screen(view.camera, point);
                CHECK(picker.hits(view, pixel) == picker.scan(view, pixel));
            }
        }
        view.camera.center = {};
    };
    const Vec2 center{512, 384};
    REQUIRE_FALSE(picker.ready());
    CHECK(picker.hits(view, center) == front);
    compare();
    picker.build_after_frame();
    REQUIRE(picker.ready());
    compare();
    CHECK(picker.hits(view, center) == front);
    view.focus.show("F.Cu", false);
    compare();
    CHECK(picker.hits(view, center) == Hits{"inner", "via", "back"});
    view.focus.activate("B.Cu");
    compare();
    CHECK(picker.hits(view, center) == Hits{"back", "via", "inner"});
    view.focus.show("F.Cu", true);
    view.focus.flip();
    compare();
    CHECK(picker.hits(view, center) == Hits{"back", "via", "inner", "pad-A", "pad-B",
                                          "trace", "part", "zone"});
    picker.invalidate();
    REQUIRE_FALSE(picker.ready());
    compare();
}

TEST_CASE("Only copper, courtyards and actual stroke widths accept a point", "[dense452]") {
    DenseHitPicker picker;
    auto view = make_view();
    auto objects = board();
    for (auto& p : objects)
        if (p.object.kind == Kind::Via) p.object.shape.holes.push_back(Shape::circle({}, 2));
    picker.load(1, stack, std::move(objects));
    picker.build_after_frame();
    const auto at = [&](Vec2 p) {
        view.camera.center = p;
        return picker.hits(view, {512, 384});
    };
    CHECK(at({150, 150}).empty());
    CHECK(at({100.001, 150}).empty());
    CHECK(at({100, 150}) == Hits{"zone"});
    CHECK(at({80, 2}) == Hits{"trace", "zone"});
    CHECK(at({82, 2}) == Hits{"zone"});
    CHECK(at({11, 16}) == Hits{"part", "zone"});
    CHECK(at({-9, -9}) == Hits{"pad-A", "part", "zone"});
    CHECK(at({}) == Hits{"pad-A", "pad-B", "trace", "part", "inner", "back", "zone"});
    CHECK(at({20001, 0}) == Hits{"outside"});
    CHECK(at({20300, 200}) == Hits{"outside"});
    CHECK(at({20301, 200}).empty());
}

TEST_CASE("Dense picks respect object, lock, category and inactive layer masks", "[dense452]") {
    DenseHitPicker picker;
    auto view = make_view();
    auto objects = board();
    objects.push_back(primitive("unknown", Kind::Edge, Shape::circle({}, 5), {3, 99}));
    picker.load(1, {"F.Cu", "In1.Cu", "B.Cu", "absent"}, std::move(objects));
    picker.build_after_frame();
    const auto hits = [&] { return picker.hits(view, {512, 384}); };
    view.hidden.insert("pad-A");
    view.filter.set(PcbFilter::LockedItems, false);
    view.filter.set(PcbFilter::Tracks, false);
    CHECK(hits() == Hits{"via", "pad-B", "part", "zone"});
    view.filter.none_pcb();
    CHECK(hits().empty());
    view.filter.all_pcb();
    view.focus.inactive(InactiveLayers::Hide);
    CHECK(hits() == Hits{"via", "pad-B", "trace", "part", "zone"});
    view.focus.show("F.Cu", false);
    CHECK(hits().empty());
    view.focus.inactive(InactiveLayers::Dim);
    CHECK(hits() == Hits{"inner", "via", "back"});
}

TEST_CASE("Each visible document key occurs once per cycle in either direction", "[dense452]") {
    DenseHitPicker picker;
    auto view = make_view();
    auto objects = board();
    std::reverse(objects.begin(), objects.end());
    picker.load(3, stack, std::move(objects));
    picker.build_after_frame();
    const Vec2 point{512, 384};
    for (const auto& key : front) REQUIRE(picker.cycle(view, point) == key);
    CHECK(picker.cycle(view, point) == front.front());
    for (auto it = front.rbegin(); it != front.rend(); ++it)
        REQUIRE(picker.cycle(view, point, Direction::Backward) == *it);
    CHECK_FALSE(picker.cycle(view, {20000, 20000}));
    CHECK(picker.cycle(view, point, Direction::Backward) == front.back());
}

TEST_CASE("The cycle resets even if a view change keeps the same ordered keys", "[dense452]") {
    DenseHitPicker picker;
    auto view = make_view();
    const auto pads = [] {
        return std::vector{primitive("a", Kind::Pad, Shape::circle({}, 80)),
                           primitive("b", Kind::Pad, Shape::circle({}, 80))};
    };
    picker.load(7, stack, pads());
    picker.build_after_frame();
    const Vec2 p{512, 384};
    REQUIRE(picker.cycle(view, p) == "a");
    SECTION("zoom") { view.camera.scale = 2; }
    SECTION("pan") { view.camera.center.x = 1; }
    SECTION("layer mask") { view.focus.show("B.Cu", false); }
    SECTION("active layer") { view.focus.activate("B.Cu"); }
    SECTION("board revision") {
        picker.load(8, stack, pads());
        CHECK_FALSE(picker.ready());
    }
    SECTION("movement from the original point") {
        CHECK(picker.cycle(view, {514, 384}) == "b");
        CHECK(picker.cycle(view, {513, 384}) == "a");
        CHECK(picker.cycle(view, {515, 384}) == "a");
        return;
    }
    SECTION("hidden key") {
        view.hidden.insert("a");
        CHECK(picker.cycle(view, p) == "b");
        view.hidden.clear();
    }
    CHECK(picker.cycle(view, p) == "a");
    CHECK(picker.cycle(view, p) == "b");
}

TEST_CASE("The grid handles a degenerate extent and refuses missing identities", "[dense452]") {
    DenseHitPicker picker;
    auto view = make_view();
    picker.build_after_frame();
    CHECK_FALSE(picker.ready());
    auto obj = primitive("point", Kind::Edge, Shape::circle({}, 0));
    picker.load(1, stack, {obj});
    picker.build_after_frame();
    REQUIRE(picker.ready());
    CHECK(picker.hits(view, {512, 384}) == Hits{"point"});
    obj.key.clear();
    CHECK_THROWS_AS(picker.load(2, stack, {obj}), std::invalid_argument);
}

TEST_CASE("A tight index budget never truncates a cell or drops a hit", "[dense452]") {
    DenseHitPicker picker;
    auto view = make_view();
    picker.load(1, stack, board());
    picker.build_after_frame(1);
    CHECK_FALSE(picker.ready());
    CHECK(picker.hits(view, {512, 384}) == front);
    picker.build_after_frame(board().size());
    REQUIRE(picker.ready());
    CHECK(picker.hits(view, {512, 384}) == front);
}

TEST_CASE("A rounded distance cannot extend a pad past its bounding box", "[dense452]") {
    DenseHitPicker picker;
    auto view = make_view();
    picker.load(1, stack, {primitive("pad", Kind::Pad, Shape::circle({-10, 0}, 10))});
    picker.build_after_frame();
    REQUIRE(picker.ready());
    for (double x : {-1e-16, 0.0, 1e-16}) {
        view.camera.center.x = x;
        const auto expected = x > 0 ? Hits{} : Hits{"pad"};
        CHECK(picker.scan(view, {512, 384}) == expected);
        CHECK(picker.hits(view, {512, 384}) == expected);
    }
}

}  // namespace
