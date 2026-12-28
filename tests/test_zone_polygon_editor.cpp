// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/zone_polygon_editor.hpp"

#include <catch2/catch_test_macros.hpp>
#include <limits>
#include <stdexcept>

namespace {
using namespace kr;
using exact::Point;
using Ring = ZonePolygon::Ring;

const std::string blank = R"((kicad_pcb (version 20260206) (generator "pcbnew")
  (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
  (segment (start 10 1) (end 11 1) (width 0.2) (layer "F.Cu") (net "GND"))
  (segment (start 10 2) (end 11 2) (width 0.2) (layer "F.Cu") (net "VCC"))
))";

const Ring outline{{0, 0}, {8000000, 0}, {8000000, 3000000}, {4000000, 3000000},
                   {4000000, 6000000}, {0, 6000000}};
const Ring hole{{1000001, 1000001}, {1000001, 2000001}, {2000001, 2000001}, {2000001, 1000001}};

void draw(ZonePolygonEditor& editor) {
    auto& zone = editor.draft();
    zone.net = "GND";
    zone.layers = {"F.Cu", "B.Cu"};
    zone.priority = 7;
    zone.clearance = 210001;
    zone.thermal_gap = 310002;
    zone.thermal_bridge_width = 410003;
    zone.connect_pads = "thru_hole_only";
    for (Point p : outline) editor.add_vertex(p);
    editor.finish_ring();
    editor.start_cutout();
    for (Point p : hole) editor.add_vertex(p);
    editor.finish_ring();
}

TEST_CASE("zone editor: save the preview and undo both rings together", "[zone_polygon_editor]") {
    std::string bytes = blank;
    ZonePolygonEditor editor(read_kicad_pcb(bytes));
    draw(editor);
    const auto preview = editor.preview();
    REQUIRE(preview.outline == outline);
    REQUIRE(preview.cutouts == std::vector<Ring>{hole});
    CHECK(preview.fill_stale == true);
    const auto command = editor.commit();
    CHECK(command.fill_stale == true);
    CHECK(bytes == blank);
    CHECK_THROWS_AS(command.undo(bytes), std::invalid_argument);
    command.redo(bytes);
    const auto saved = bytes;
    CHECK_THROWS_AS(command.redo(bytes), std::invalid_argument);
    const auto pcb = read_kicad_pcb(bytes);
    REQUIRE(pcb.zones.size() == 1);
    const auto& zone = pcb.zones.front();
    CHECK(zone.net_name == "GND");
    CHECK(zone.layers == preview.layers);
    CHECK(zone.priority == 7);
    CHECK(zone.filled_polygons.empty());
    CHECK(bytes.find("(xy 1.000001 2.000001)") != std::string::npos);
    CHECK(ZonePolygonEditor(pcb, 0).preview() == preview);
    command.undo(bytes);
    CHECK(bytes == blank);
    CHECK(read_kicad_pcb(bytes).zones.empty());
    command.redo(bytes);
    CHECK(bytes == saved);
    ZonePolygonEditor second(pcb);
    draw(second);
    second.commit().redo(bytes);
    const auto two = read_kicad_pcb(bytes);
    REQUIRE(two.zones.size() == 2);
    CHECK(two.zones[0].uuid != two.zones[1].uuid);
}

TEST_CASE("zone editor: Shift changes the current edge and the closing edge", "[zone_polygon_editor]") {
    ZonePolygonEditor editor(read_kicad_pcb(blank));
    editor.add_vertex({0, 0});
    const Point cursor{1000, 320};
    CHECK(editor.preview(false, cursor).outline.back() == Point{1000, 0});
    CHECK(editor.preview(true, cursor).outline.back() == cursor);
    CHECK(editor.preview(false, cursor).outline.back() == Point{1000, 0});
    CHECK(editor.preview(false, Point{-800, 600}).outline.back() == Point{-700, 700});
    editor.add_vertex(cursor, true);
    const auto next = editor.preview(false, Point{1040, 2100});
    editor.add_vertex({1040, 2100});
    CHECK(editor.draft().outline.back() == Point{1000, 2100});
    CHECK(editor.preview(true).outline.size() == 3);
    CHECK(editor.preview() == next);
    REQUIRE(next.outline.size() == 4);
    CHECK(next.outline.back() == Point{0, 1100});
    CHECK(editor.preview(false, Point{1500, 2600}).outline.back() == Point{1500, 1500});
    editor.finish_ring();
    CHECK(editor.preview() == next);
    CHECK_THROWS_AS(editor.add_vertex(cursor), std::invalid_argument);
    CHECK_THROWS_AS(editor.finish_ring(), std::invalid_argument);
    editor.start_cutout();
    editor.add_vertex({100, 200});
    editor.add_vertex({100, 500});
    const auto cutout = editor.preview(true, Point{400, 420});
    editor.add_vertex({400, 420}, true);
    editor.finish_ring(true);
    CHECK(editor.preview() == cutout);
    editor.draft().net = "GND";
    editor.draft().layers = {"F.Cu"};
    const auto expected = editor.preview();
    auto bytes = blank;
    editor.commit().redo(bytes);
    CHECK(ZonePolygonEditor(read_kicad_pcb(bytes), 0).preview() == expected);
}

TEST_CASE("zone editor: do not convert a keepout or an arc into a straight copper edge", "[zone_polygon_editor]") {
    auto bytes = blank;
    SECTION("Keepout") {
        bytes.insert(bytes.size() - 1, R"((zone (layer "F.Cu") (keepout (tracks not_allowed))
            (polygon (pts (xy 0 0) (xy 1 0) (xy 1 1)))))");
    }
    SECTION("Arc") {
        bytes.insert(bytes.size() - 1, R"((zone (layer "F.Cu") (net "GND")
            (polygon (pts (arc (start 0 0) (mid 1 1) (end 2 0)) (xy 1 -1)))))");
    }
    const auto pcb = read_kicad_pcb(bytes);
    CHECK_THROWS_AS(ZonePolygonEditor(pcb, 0), std::invalid_argument);
    CHECK(pcb.serialize() == bytes);
}

TEST_CASE("zone editor: refuse bad rings and do not change the board on cancel", "[zone_polygon_editor]") {
    auto pcb = read_kicad_pcb(blank);
    ZonePolygonEditor editor(pcb);
    CHECK_THROWS_AS(editor.start_cutout(), std::invalid_argument);
    CHECK_THROWS_AS(editor.commit(), std::invalid_argument);
    CHECK_THROWS_AS(editor.add_vertex({std::numeric_limits<std::int64_t>::max(), 0}), std::invalid_argument);
    for (const Ring& ring : std::vector<Ring>{
             {{0, 0}, {1, 1}}, {{0, 0}, {1, 1}, {2, 2}},
             {{0, 0}, {4, 4}, {0, 4}, {4, 0}}, {{0, 0}, {4, 0}, {4, 0}, {0, 4}},
             {{0, 0}, {4, 0}, {4, 4}, {2, 0}, {0, 4}},
             {{0, 0}, {2, 0}, {4, 0}, {4, 4}, {0, 4}}}) {
        editor.draft().outline = ring;
        CHECK_THROWS_AS(editor.finish_ring(true), std::invalid_argument);
    }
    editor.draft().outline = outline;
    editor.finish_ring();
    editor.start_cutout();
    for (const Ring& ring : std::vector<Ring>{
             {{5000000, 4000000}, {6000000, 4000000}, {6000000, 5000000}},
             {{0, 1}, {1, 2}, {1, 1}}, {{-1, 1}, {1, 2}, {1, 1}},
             {{3000000, 5000000}, {3000000, 2000000}, {7000000, 2000000}}}) {
        editor.draft().cutouts.back() = ring;
        CHECK_THROWS_AS(editor.finish_ring(true), std::invalid_argument);
    }
    editor.draft().cutouts.back() = hole;
    editor.finish_ring();
    editor.start_cutout();
    for (const Ring& ring : std::vector<Ring>{
             {{1100000, 1100000}, {1200000, 1100000}, {1200000, 1200000}},
             {{1, 1}, {3000000, 1}, {3000000, 3000000}, {1, 3000000}},
             {{1500000, 1500000}, {2500000, 1500000}, {2500000, 2500000}}, hole}) {
        editor.draft().cutouts.back() = ring;
        CHECK_THROWS_AS(editor.finish_ring(true), std::invalid_argument);
    }
    editor.cancel();
    CHECK_THROWS_AS(editor.commit(), std::bad_optional_access);
    CHECK(pcb.serialize() == blank);
    CHECK(pcb.zones.empty());
}

TEST_CASE("zone editor: clear the fill on a rule or outline change", "[zone_polygon_editor]") {
    const std::string original = R"((kicad_pcb (version 20240108)
        (layers (0 "F.Cu" signal) (31 "B.Cu" signal))
        (net 1 "GND") (net 2 "VCC")
        (zone (net 1) (net_name "GND") (layer "F.Cu") (name "Plane")
          (uuid "50c67f20-7c5e-46ff-853e-222222222222")
          (hatch full 0.6) (min_thickness 0.15)
          (fill yes (thermal_gap 0.3) (island_removal_mode 1))
          (polygon (pts (xy 0 0) (xy 4 0) (xy 4 4) (xy 0 4)))
          (filled_polygon (layer "F.Cu") (pts (xy 1 1) (xy 2 1) (xy 2 2))))))";
    const auto board = read_kicad_pcb(original);
    REQUIRE(board.zones.at(0).filled_polygons.size() == 1);
    ZonePolygonEditor editor(board, 0);
    auto& zone = editor.draft();
    SECTION("Change only a point") { zone.outline[1].x += 1; }
    SECTION("Change only the net") { zone.net = "VCC"; }
    SECTION("Change only the layer") { zone.layers = {"B.Cu"}; }
    SECTION("Change only the priority") { ++zone.priority; }
    SECTION("Change only the clearance") { ++zone.clearance; }
    SECTION("Change only the thermal gap") { ++zone.thermal_gap; }
    SECTION("Change only the bridge width") { ++zone.thermal_bridge_width; }
    SECTION("Change only the connection mode") { zone.connect_pads = "yes"; }
    SECTION("Cancel the change") {
        zone.outline.clear();
        editor.cancel();
        CHECK_THROWS_AS(editor.commit(), std::bad_optional_access);
        CHECK(board.serialize() == original);
        return;
    }
    const auto preview = editor.preview();
    CHECK(preview.fill_stale == true);
    const auto command = editor.commit();
    CHECK(command.fill_stale == true);
    auto bytes = original;
    command.redo(bytes);
    const auto saved = read_kicad_pcb(bytes);
    REQUIRE(saved.zones.size() == 1);
    CHECK(saved.zones.front().uuid == board.zones.front().uuid);
    CHECK(saved.zones.front().name == "Plane");
    CHECK(saved.zones.front().filled_polygons.empty());
    CHECK(bytes.find("(fill yes") == std::string::npos);
    CHECK(bytes.find("(hatch full 0.6)") != std::string::npos);
    CHECK(bytes.find("(island_removal_mode 1)") != std::string::npos);
    CHECK(ZonePolygonEditor(saved, 0).preview() == preview);
    command.undo(bytes);
    CHECK(bytes == original);
}

TEST_CASE("zone editor: check the draft again before save", "[zone_polygon_editor]") {
    ZonePolygonEditor editor(read_kicad_pcb(blank));
    draw(editor);
    const auto good = editor.preview();
    auto& zone = editor.draft();
    SECTION("The net is absent") { zone.net = "unknown"; }
    SECTION("No layer") { zone.layers.clear(); }
    SECTION("Duplicate layer") { zone.layers.push_back("F.Cu"); }
    SECTION("No copper") { zone.layers = {"Edge.Cuts"}; }
    SECTION("Negative priority") { zone.priority = -1; }
    SECTION("Negative clearance") { zone.clearance = -1; }
    SECTION("Negative thermal gap") { zone.thermal_gap = -1; }
    SECTION("The writer would increase the bridge width") { zone.thermal_bridge_width = 9999; }
    SECTION("Unknown mode") { zone.connect_pads = "other"; }
    SECTION("Invalid outline") { zone.outline.clear(); }
    CHECK_THROWS_AS(editor.commit(), std::invalid_argument);
    editor.draft() = good;
    CHECK_NOTHROW(editor.commit());
}
}  // namespace
