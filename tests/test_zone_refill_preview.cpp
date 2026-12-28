// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/zone_refill_preview.hpp"
#include "kr/zone_polygon_editor.hpp"
#include "strict_json.hpp"

#include <catch2/catch_test_macros.hpp>
#include <cstdlib>

namespace {
using namespace kr;

const std::string ground = "00000000-0000-4000-8000-000000000001";
const std::string power = "00000000-0000-4000-8000-000000000002";
const std::string left = R"((filled_polygon (layer "F.Cu")
 (pts (xy 1 1) (xy 6 1) (xy 6 7) (xy 1 7) (xy 1 3) (xy 3 3)
      (xy 3 4) (xy 4 4) (xy 4 3) (xy 3 3) (xy 1 3))))";
const std::string right = R"((filled_polygon (layer "F.Cu")
 (pts (xy 6.5 1) (xy 11 1) (xy 11 7) (xy 6.5 7))))";

std::string board(std::string low = left, std::string high = right) {
    return R"((kicad_pcb (version 20260206) (generator "pcbnew")
 (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
 (gr_rect (start 0 0) (end 12 8) (stroke (width 0.1) (type default)) (fill no) (layer "Edge.Cuts"))
 (zone (net "GND") (layer "F.Cu") (uuid ")" + ground + R"(") (hatch edge 0.5)
  (priority 1) (connect_pads (clearance 0.2)) (min_thickness 0.2)
  (fill yes (thermal_gap 0.3) (thermal_bridge_width 0.3))
  (polygon (pts (xy 1 1) (xy 8 1) (xy 8 7) (xy 1 7)))
  (polygon (pts (xy 3 3) (xy 3 4) (xy 4 4) (xy 4 3)))
  )" + low + R"()
 (zone (net "VCC") (layer "F.Cu") (uuid ")" + power + R"(") (hatch edge 0.5)
  (priority 2) (connect_pads (clearance 0.2)) (min_thickness 0.2)
  (fill (thermal_gap 0.3) (thermal_bridge_width 0.3))
  (polygon (pts (xy 6.5 1) (xy 11 1) (xy 11 7) (xy 6.5 7)))
  )" + high + "))";
}

std::string pads() {
    return R"(
 (footprint "Test:Pad" (layer "F.Cu") (uuid "00000000-0000-4000-8000-000000000005") (at 2 2)
  (property "Reference" "P1" (at 0 0) (layer "F.SilkS") (hide yes))
  (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net "GND")
   (uuid "00000000-0000-4000-8000-000000000003")))
 (footprint "Test:Pad" (layer "F.Cu") (uuid "00000000-0000-4000-8000-000000000006") (at 9 2)
  (property "Reference" "P2" (at 0 0) (layer "F.SilkS") (hide yes))
  (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net "VCC")
   (uuid "00000000-0000-4000-8000-000000000004"))))";
}

std::string with_pads(std::string text) {
    text.insert(text.size() - 1, pads());
    return text;
}

const std::string open = R"({"type":"unconnected_items","severity":"error","items":[
 {"description":"P1","pos":{"x":2,"y":2}},{"description":"P2","pos":{"x":9,"y":2}}]})";
const std::string violation = R"({"type":"clearance","severity":"warning","items":[]})";

std::string report(std::string opens = {}, std::string errors = {}, std::string ignored = {}) {
    return R"({"kicad_version":"10.0.9","coordinate_units":"mm","ignored_checks":[)" + ignored +
           R"(],"unconnected_items":[)" + opens + R"(],"violations":[)" + errors + "]}";
}

ZoneRefillRunner mock(std::string replacement = board(), std::string after = report(),
                      std::string before = report()) {
    return [=, first = true](ZoneRefillInput copy, ZoneCheck mode, std::stop_token) mutable {
        if (mode == ZoneCheck::Refill) copy.board = replacement;
        auto json = first ? before : after;
        first = false;
        return ZoneRefillOutput{copy.board, json};
    };
}

TEST_CASE("A zone edit stops all use of the saved copper until Apply", "[zone_refill_preview]") {
    const auto original = board("", right);
    ZoneRefillPreview preview({original, "project", "rules"});
    REQUIRE(preview.stale());
    REQUIRE_FALSE(preview.electrical_board());
    REQUIRE(preview.affected_zones() == std::vector<std::string>{ground, power});
    int calls = 0;
    auto result = preview.begin().run([&](ZoneRefillInput copy, ZoneCheck mode, std::stop_token) {
        CHECK(copy.project == "project");
        CHECK(copy.rules == "rules");
        CHECK(preview.saved_bytes() == original);
        if (mode == ZoneCheck::Refill) copy.board = board();
        ++calls;
        return ZoneRefillOutput{copy.board, report()};
    });
    INFO(result.reason());
    REQUIRE(calls == 3);
    REQUIRE(result.status() == ZoneRefillStatus::Verified);
    CHECK(result.changed_zones() == std::set<std::string>{ground});
    CHECK(result.saved().polygons.size() == 1);
    CHECK(result.refilled().polygons.size() == 2);
    CHECK_FALSE(preview.electrical_board());
    REQUIRE(preview.apply(result));
    CHECK_FALSE(preview.apply(result));
    REQUIRE(preview.affected_zones().empty());
    REQUIRE(preview.electrical_board());
    const auto& zones = preview.electrical_board()->zones;
    REQUIRE(zones[0].cutouts_um.size() == 1);
    CHECK_FALSE(point_in_polygon({3500, 3500}, zones[0].filled_polygons.front().pts_um));
    CHECK(zones[0].contains({7000, 2000}));
    CHECK_FALSE(point_in_polygon({7000, 2000}, zones[0].filled_polygons.front().pts_um));
    CHECK(point_in_polygon({7000, 2000}, zones[1].filled_polygons.front().pts_um));
    REQUIRE(preview.undo());
    CHECK(preview.saved_bytes() == original);
    CHECK(preview.stale());
    CHECK_FALSE(preview.electrical_board());
    CHECK(preview.affected_zones().size() == 2);
    CHECK_FALSE(preview.undo());
    CHECK_FALSE(preview.apply(result));
}

TEST_CASE("Keep the last checked copper if the next check fails", "[zone_refill_preview]") {
    ZoneRefillPreview preview({board(), {}, {}});
    REQUIRE(preview.apply(preview.begin().run(mock())));
    const auto good = preview.saved_bytes();
    auto runner = mock();
    SECTION("KiCad is absent") { runner = kicad_zone_runner("kr-no-such-kicad-cli-425"); }
    SECTION("No report") { runner = mock(board(), ""); }
    SECTION("Missing fields") { runner = mock(board(), "{}"); }
    SECTION("Wrong version") {
        auto json = report();
        json.replace(json.find("10.0.9"), 6, "10.0.8");
        runner = mock(board(), json);
    }
    SECTION("No connectivity check") { runner = mock(board(), report({}, {}, R"({"key":"unconnected_items"})")); }
    SECTION("An empty zone") { runner = mock(board("")); }
    SECTION("The runner changes the saved board") {
        runner = [](ZoneRefillInput, ZoneCheck, std::stop_token) { return ZoneRefillOutput{"", report()}; };
    }
    SECTION("A zone has the wrong layer") {
        auto wrong = left;
        wrong.replace(wrong.find("F.Cu"), 4, "B.Cu");
        runner = mock(board(wrong));
    }
    SECTION("An open has no endpoints") {
        runner = mock(board(), report(R"({"type":"unconnected_items","severity":"error","items":[]})"));
    }
    SECTION("A missing zone") { runner = mock("(kicad_pcb)"); }
    SECTION("A full list of warnings") {
        std::string list = violation;
        for (int i = 1; i < 199; ++i) list += "," + violation;
        runner = mock(board(), report({}, list));
    }
    SECTION("A full list of opens") {
        std::string list = open;
        for (int i = 1; i < 499; ++i) list += "," + open;
        runner = mock(board(), report(list));
    }
    SECTION("The final saved check differs") {
        runner = [n = 0](ZoneRefillInput copy, ZoneCheck, std::stop_token) mutable {
            return ZoneRefillOutput{copy.board, ++n == 3 ? report(open) : report()};
        };
    }
    const auto result = preview.begin().run(runner);
    CHECK(result.status() == ZoneRefillStatus::Incomplete);
    CHECK_FALSE(result.reason().empty());
    CHECK_FALSE(preview.apply(result));
    REQUIRE(preview.electrical_board());
    CHECK(preview.saved_bytes() == good);
    CHECK(preview.undo());
    CHECK(preview.saved_bytes() == board());
}

TEST_CASE("A divided plane and a lost thermal connection are faults", "[zone_refill_preview]") {
    const auto original = with_pads(board());
    ZoneRefillPreview preview({original, {}, {}});
    std::string split = R"((filled_polygon (layer "F.Cu") (island)
      (pts (xy 1 5) (xy 6 5) (xy 6 7) (xy 1 7)))
      (filled_polygon (layer "F.Cu") (pts (xy 4 1) (xy 6 1) (xy 6 4) (xy 4 4))))";
    auto result = preview.begin().run(mock(with_pads(board(split))));
    INFO(result.reason());
    REQUIRE(result.status() == ZoneRefillStatus::Fault);
    CHECK(result.saved().thermal_contacts.size() == 2);
    CHECK(result.refilled().thermal_contacts.size() == 1);
    CHECK(result.refilled().polygons.size() == 3);
    REQUIRE(result.faults().size() == 2);
    CHECK(result.faults().back().starts_with("Island " + ground));
    CHECK_FALSE(preview.apply(result));
    CHECK(preview.saved_bytes() == original);
}

TEST_CASE("Compare the DRC findings and the open endpoints", "[zone_refill_preview]") {
    ZoneRefillPreview preview({board(), {}, {}});
    CHECK(preview.begin().run(mock(board(), report(open))).status() == ZoneRefillStatus::Fault);
    CHECK(preview.begin().run(mock(board(), report({}, violation))).status() == ZoneRefillStatus::Fault);
    auto prior = report(open, violation);
    auto changed = open;
    changed.replace(changed.find("P2"), 2, "P3");
    auto result = preview.begin().run(mock(board(), report(changed, violation + "," + violation), prior));
    REQUIRE(result.status() == ZoneRefillStatus::Fault);
    REQUIRE(result.faults().size() == 2);
    CHECK(result.faults()[0].find("P3") != std::string::npos);
    CHECK(result.faults()[1] == "warning clearance");
    CHECK_FALSE(preview.apply(result));
    CHECK(preview.apply(preview.begin().run(mock(board(), prior, prior))));
    CHECK(preview.apply(preview.begin().run(mock())));
    REQUIRE(preview.undo());
    CHECK_FALSE(preview.stale());
    auto overlap = right;
    for (auto pos = overlap.find("6.5"); pos != std::string::npos; pos = overlap.find("6.5"))
        overlap.replace(pos, 3, "5.5");
    CHECK(preview.begin().run(mock(board(left, overlap))).status() == ZoneRefillStatus::Fault);
}

TEST_CASE("A late result cannot restore stale connections", "[zone_refill_preview]") {
    ZoneRefillPreview preview({board(), {}, {}});
    REQUIRE(preview.apply(preview.begin().run(mock())));
    auto late = preview.begin().run(mock());
    REQUIRE(late.status() == ZoneRefillStatus::Verified);
    auto edited = preview.saved_bytes();
    SECTION("A rule changes") { preview.edit({edited, "new rules", {}}); }
    SECTION("The outline changes") {
        ZonePolygonEditor editor(*preview.electrical_board(), 0);
        editor.draft().outline[1].x = 8100000;
        editor.draft().outline[2].x = 8100000;
        editor.commit().redo(edited);
        preview.edit({edited, {}, {}});
    }
    SECTION("Copper changes") {
        edited = with_pads(edited);
        preview.edit({edited, {}, {}});
    }
    REQUIRE_FALSE(preview.apply(late));
    CHECK_FALSE(preview.electrical_board());
    CHECK(preview.affected_zones().size() == 2);
    CHECK(preview.saved_bytes() == edited);
    CHECK_FALSE(preview.undo());
}

TEST_CASE("Cancel a refill before, during or after the check", "[zone_refill_preview]") {
    ZoneRefillPreview preview({board(), {}, {}});
    auto job = preview.begin();
    int calls = 0;
    SECTION("Before the first check") { preview.cancel(); }
    SECTION("During refill") {
        auto result = job.run([&](ZoneRefillInput copy, ZoneCheck mode, std::stop_token token) {
            ++calls;
            if (mode == ZoneCheck::Refill) {
                preview.cancel();
                CHECK(token.stop_requested());
            }
            return ZoneRefillOutput{copy.board, report()};
        });
        CHECK(calls == 2);
        CHECK(result.status() == ZoneRefillStatus::Cancelled);
        CHECK_FALSE(preview.apply(result));
    }
    SECTION("A newer job starts at the same revision") {
        auto result = job.run(mock());
        preview.begin();
        CHECK_FALSE(preview.apply(result));
    }
    SECTION("Another board has the same bytes") {
        ZoneRefillPreview other({board(), {}, {}});
        CHECK_FALSE(preview.apply(other.begin().run(mock())));
        preview.cancel();
    }
    CHECK(job.run(mock()).status() == ZoneRefillStatus::Cancelled);
    CHECK(preview.saved_bytes() == board());
}

TEST_CASE("KiCad 10.0.9 repeats the accepted fill and DRC", "[zone_refill_preview][zone_refill_live]") {
    if (!std::getenv("KR_TEST_ZONE_REFILL")) SKIP("Set KR_TEST_ZONE_REFILL to run KiCad 10.0.9.");
    const auto source = with_pads(board("", ""));
    ZoneRefillPreview preview({source, {}, {}});
    auto runner = kicad_zone_runner();
    const auto result = preview.begin().run(runner);
    INFO(result.reason());
    REQUIRE(result.status() == ZoneRefillStatus::Verified);
    REQUIRE(preview.apply(result));
    const auto independent = runner({preview.saved_bytes(), {}, {}}, ZoneCheck::Refill, {});
    const auto check = read_kicad_pcb(independent.board);
    auto polygons = [](const KiCadPcb& pcb) {
        std::multiset<std::string> data;
        for (const auto& zone : pcb.zones)
            for (const auto* poly : pcb.root.items.at(zone.top_level_index).find_all("filled_polygon"))
                data.insert(zone.uuid + pcb.raw_text.substr(poly->byte_start, poly->byte_end - poly->byte_start));
        return data;
    };
    REQUIRE(polygons(check).size() >= 2);
    CHECK(polygons(*preview.electrical_board()) == polygons(check));
    detail::JsonValue root;
    std::string error;
    REQUIRE(detail::StrictJsonParser(independent.drc_json).parse(root, error));
    CHECK(root.obj_val.at("kicad_version").str_val.starts_with("10.0.9"));
    CHECK(root.obj_val.at("unconnected_items").arr_val.empty());
    CHECK(result.refilled().opens.empty());
    std::multiset<std::string> independent_findings;
    for (const auto& v : root.obj_val.at("violations").arr_val)
        independent_findings.insert(v.obj_val.at("severity").str_val + " " + v.obj_val.at("type").str_val);
    std::multiset<std::string> accepted;
    for (const auto& finding : result.refilled().violations)
        accepted.insert(finding.substr(0, finding.find(" | ")));
    CHECK(independent_findings == accepted);
    CHECK(result.refilled().thermal_contacts.size() == 2);
    REQUIRE(preview.undo());
    CHECK(preview.saved_bytes() == source);
}

}  // namespace
