// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstdlib>
#include <numbers>
#include <stdexcept>
#include <string>

#include "kr/zone_refill_preview.hpp"
#include "kr/zone_signature.hpp"
#include "kr/zone_void_audit.hpp"

namespace {

using namespace kr;
const std::string zone = "00000000-0000-4000-8000-000000000001";
const std::string first = "00000000-0000-4000-8000-000000000002";
const std::string second = "00000000-0000-4000-8000-000000000003";
const std::string track = "00000000-0000-4000-8000-000000000004";
const std::string pad = "00000000-0000-4000-8000-000000000005";

std::string fill(const std::string& layer, bool swap) {
    // The path to each square hole retraces the connecting edge.
    const std::string left = swap
        ? "(xy 3 3)(xy 2 3)(xy 2 5)(xy 4 5)(xy 4 3)(xy 3 3)"
        : "(xy 3 3.5)(xy 2.5 3.5)(xy 2.5 4.5)(xy 3.5 4.5)(xy 3.5 3.5)(xy 3 3.5)";
    const std::string right = swap
        ? "(xy 9 3.5)(xy 8.5 3.5)(xy 8.5 4.5)(xy 9.5 4.5)(xy 9.5 3.5)(xy 9 3.5)"
        : "(xy 9 3)(xy 8 3)(xy 8 5)(xy 10 5)(xy 10 3)(xy 9 3)";
    return "(filled_polygon (layer \"" + layer + "\") (pts (xy 1 1)(xy 3 1)" + left +
           "(xy 3 1)(xy 9 1)" + right + "(xy 9 1)(xy 11 1)(xy 11 7)(xy 1 7)))";
}

std::string board(bool swap = false, const std::string& extra = {}, const std::string& cutout = {}) {
    return R"((kicad_pcb (version 20260206) (generator "pcbnew")
 (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
 (gr_rect (start 0 0) (end 12 8) (stroke (width 0.1) (type default)) (fill no) (layer "Edge.Cuts"))
 (via (at 3 4) (size 0.4) (drill 0.2) (layers "F.Cu" "B.Cu") (net "D") (uuid ")" + first + R"("))
 (via (at 9 4) (size 0.4) (drill 0.2) (layers "F.Cu" "B.Cu") (net "D") (uuid ")" + second + R"("))
 )" + extra + R"(
 (zone (net "GND") (layers "F.Cu" "B.Cu") (uuid ")" + zone + R"(") (hatch edge 0.5)
  (connect_pads (clearance 0.2)) (min_thickness 0.2)
  (fill yes (thermal_gap 0.3) (thermal_bridge_width 0.3) (island_removal_mode 1))
  (polygon (pts (xy 1 1)(xy 11 1)(xy 11 7)(xy 1 7)))
  )" + cutout + fill("F.Cu", swap) + fill("B.Cu", false) + "))";
}

void verify(ZoneRefillPreview& preview) {
    const auto result = preview.begin().run([](ZoneRefillInput copy, ZoneCheck, std::stop_token) {
        return ZoneRefillOutput{copy.board, R"({"kicad_version":"10.0.9","coordinate_units":"mm",
            "ignored_checks":[],"unconnected_items":[],"violations":[]})"};
    });
    INFO(result.reason());
    REQUIRE(preview.apply(result));
}

const std::string small = R"({"name":"small","min_um":300,"max_um":510})";
const std::string large = R"({"name":"large","min_um":800,"max_um":1220})";

std::string object(const std::string& id, const std::string& exception = {}) {
    auto entry = "{\"uuid\":\"" + id + "\"";
    if (!exception.empty()) entry += ",\"exception\":" + exception;
    return entry + "}";
}

std::string region(const std::string& layer, const std::string& objects, const std::string& base = small,
                   const std::string& id = zone) {
    return "{\"layer\":\"" + layer + "\",\"zone_uuid\":\"" + id + "\",\"default\":" + base +
           ",\"objects\":[" + objects + "]}";
}

std::string spec(const std::string& regions) {
    return "{\"schema_version\":1,\"regions\":[" + regions + "]}";
}

TEST_CASE("Swapping unequal voids preserves totals and locates both faults", "[zone_void]") {
    ZoneRefillPreview before({board(), {}, {}}), after({board(true), {}, {}});
    verify(before);
    verify(after);
    const auto& original = *before.electrical_board();
    const auto& swapped = *after.electrical_board();
    ZoneComparisonOptions options;
    options.check_filled_parity = true;
    CHECK(compare_pcb_zones(original, swapped, options).passed);
    const auto a = compute_board_zone_signature(original);
    const auto b = compute_board_zone_signature(swapped);
    REQUIRE(a.zones.at(0).layer_fills.at(0).filled_area_um2 == 55000000);
    CHECK(b.zones.at(0).layer_fills.at(0).filled_area_um2 == 55000000);

    const auto targets = object(second, large) + "," + object(first);
    const auto limits = spec(region("F.Cu", targets) + "," + region("B.Cu", targets));
    const auto prior = audit_zone_voids(before, limits);
    REQUIRE(prior.size() == 4);
    for (const auto& check : prior) CHECK(check.status == "pass");
    const auto bytes = after.saved_bytes();
    const auto rows = audit_zone_voids(after, limits);
    REQUIRE(rows.size() == 4);
    CHECK(rows[0].status == "pass");
    CHECK(rows[1].status == "pass");
    const auto& left = rows[2];
    REQUIRE(left.status == "fail");
    CHECK(left.layer == "F.Cu");
    CHECK(left.zone_uuid == zone);
    CHECK(left.object_uuid == first);
    CHECK(left.location_um.value().x == 3000);
    CHECK(left.rule().name == "small");
    CHECK_FALSE(left.exception);
    CHECK(left.missing_um2 == 0);
    CHECK(std::abs(left.excess_um2.value() - (4000000 - std::numbers::pi * 710 * 710)) < 1e-5);
    const auto& right = rows[3];
    REQUIRE(right.status == "fail");
    CHECK(right.object_uuid == second);
    CHECK(right.location_um.value().x == 9000);
    CHECK(right.default_limit.name == "small");
    CHECK(right.rule().name == "large");
    CHECK(right.excess_um2 == 0);
    CHECK(std::abs(right.missing_um2.value() - (std::numbers::pi * 1000000 - 1000000)) < 1e-5);
    CHECK(after.saved_bytes() == bytes);

    const auto reversed = object(first) + "," + object(second, large);
    const auto repeat = audit_zone_voids(after, spec(region("B.Cu", reversed) + "," + region("F.Cu", reversed)));
    for (std::size_t i = 0; i < rows.size(); ++i) {
        CHECK(repeat.at(i).rule() == rows[i].rule());
        CHECK(repeat[i].missing_um2 == rows[i].missing_um2);
        CHECK(repeat[i].excess_um2 == rows[i].excess_um2);
    }
}

TEST_CASE("A second reference layer has an independent limit and no implicit maximum", "[zone_void]") {
    ZoneRefillPreview preview({board(), {}, {}});
    verify(preview);
    const auto front = region("F.Cu", object(first));
    const auto both = audit_zone_voids(preview, spec(front + "," + region("B.Cu", object(first))));
    const auto back = region("B.Cu", object(first) + "," + object(second), R"({"name":"back","min_um":301})");
    const auto changed = audit_zone_voids(preview, spec(front + "," + back));
    REQUIRE(changed.size() == 3);
    CHECK(both.at(0).status == "pass");
    CHECK(changed[0].status == "fail");
    CHECK(changed[0].missing_um2.value() > 0);
    CHECK_FALSE(changed[0].excess_um2);
    CHECK(changed[1].status == "pass");
    CHECK_FALSE(changed[1].excess_um2);
    CHECK(changed[2].status == "pass");
    CHECK(changed[2].effective_min_um == both.at(1).effective_min_um);
}

TEST_CASE("Void exceptions cannot relax zone, project or custom clearance", "[zone_void]") {
    std::string project, rules;
    double floor = 200;
    SECTION("Zone") {}
    SECTION("Board") {
        project = R"({"board":{"design_settings":{"rules":{"min_clearance":0.4}}}})";
        floor = 400;
    }
    SECTION("Full via span") {
        rules = R"dru((version 1)(rule "back via" (condition "A.Type == 'Via' && A.existsOnLayer('B.Cu')")
                   (constraint clearance (min 0.41mm))))dru";
        floor = 410;
    }
    SECTION("Custom") {
        rules = R"((version 1)(rule "via floor" (condition "A.Type == 'Via' && B.Type == 'Zone'")
                   (constraint clearance (min 0.45mm))))";
        floor = 450;
    }
    ZoneRefillPreview preview({board(), project, rules});
    verify(preview);
    const auto checks = audit_zone_voids(preview, spec(region("F.Cu",
        object(first, R"({"name":"weak","min_um":0,"max_um":100})"))));
    const auto& row = checks.at(0);
    CHECK(row.native_min_um == floor);
    CHECK(row.effective_min_um == floor);
    CHECK_FALSE(row.native_rule.empty());
    CHECK(row.status == "fail");
    CHECK_FALSE(row.reason.empty());
    CHECK((row.missing_um2.value() > 0) == (floor > 300));
}

TEST_CASE("An unverified or obsolete fill has no void measurements", "[zone_void]") {
    ZoneRefillPreview preview({board(), {}, {}});
    const auto limits = spec(region("F.Cu", object(first)));
    CHECK(audit_zone_voids(preview, limits).at(0).status == "unknown");
    verify(preview);
    CHECK(audit_zone_voids(preview, limits).at(0).status == "pass");
    preview.edit({preview.saved_bytes(), "{}", "(version 1)"});
    const auto rows = audit_zone_voids(preview, limits);
    CHECK(rows.at(0).status == "unknown");
    CHECK_FALSE(rows[0].missing_um2);
    CHECK_FALSE(rows[0].excess_um2);
    CHECK_FALSE(rows[0].reason.empty());
}

TEST_CASE("A fill outside the selected zone cannot prove any void limit", "[zone_void]") {
    auto text = board();
    const auto front = fill("F.Cu", false);
    text.replace(text.find(front), front.size(),
                 "(filled_polygon (layer F.Cu) (pts (xy 0 0)(xy 1 0)(xy 1 1)(xy 0 1)))");
    ZoneRefillPreview preview({text, {}, {}});
    verify(preview);
    const auto target = object(first);
    const auto rows = audit_zone_voids(preview, spec(region("F.Cu", target) + "," + region("B.Cu", target)));
    REQUIRE(rows.size() == 2);
    CHECK(rows[0].status == "pass");
    CHECK(rows[1].status == "unknown");
    CHECK_FALSE(rows[1].excess_um2);
}

TEST_CASE("Void checks preserve each unresolved scope", "[zone_void]") {
    std::string extra, project, rules;
    std::string id = first, layer = "F.Cu", region_id = zone;
    SECTION("No layer") { layer = "In2.Cu"; }
    SECTION("No zone") { region_id = "missing"; }
    SECTION("No object") { id = "missing"; }
    SECTION("Duplicate object UUID") {
        extra = R"((segment (start 3 4) (end 3.1 4) (width 0.1) (layer "F.Cu") (net "D")
                    (uuid ")" + first + R"(")))";
    }
    SECTION("Outside the zone") {
        id = track;
        extra = R"((segment (start 0 0) (end 0.5 0) (width 0.1) (layer "B.Cu") (net "D")
                    (uuid ")" + track + R"(")))";
    }
    SECTION("Invalid project") { project = "{"; }
    SECTION("Conflicting native bounds") {
        project = R"({"board":{"design_settings":{"rules":{"min_clearance":0.4}}}})";
        rules = R"((version 1)(rule "conflict" (constraint clearance (min 0.1mm) (max 0.2mm))))";
    }
    SECTION("Unsupported native rule") {
        rules = R"((version 1)(rule "bad" (condition "A.UnknownField == 2") (constraint clearance (min 1mm))))";
    }
    ZoneRefillPreview preview({board(false, extra), project, rules});
    verify(preview);
    const auto rows = audit_zone_voids(preview, spec(region(layer, object(id), small, region_id)));
    REQUIRE(rows.size() == 1);
    CHECK(rows[0].status == "unknown");
    CHECK_FALSE(rows[0].reason.empty());
    CHECK_FALSE(rows[0].missing_um2);
    CHECK_FALSE(rows[0].excess_um2);
    CHECK(rows[0].object_uuid == id);
}

TEST_CASE("Void checks use track ends and pad edges and exclude zone cutouts", "[zone_void]") {
    const auto extra = R"((segment (start 2.9 4) (end 3.1 4) (width 0.2) (layer "B.Cu") (net "D")
                         (uuid ")" + track + R"("))
      (footprint "Test:Pad" (layer "F.Cu") (at 9 4) (property "Reference" "P1")
        (pad "1" smd rect (at 0 0) (size 0.4 0.4) (layers "F.Cu") (net "D") (clearance 0.35)
         (uuid ")" + pad + R"("))))";
    const std::string hole = "(polygon (pts (xy 8 3)(xy 8.2 3)(xy 8.2 3.2)(xy 8 3.2)))";
    ZoneRefillPreview preview({board(false, extra, hole), {}, {}});
    verify(preview);
    const auto checks = audit_zone_voids(preview, spec(region("F.Cu",
        object(track, R"({"name":"trace","min_um":200,"max_um":280})") + "," +
        object(pad, R"({"name":"pad","min_um":0,"max_um":400})"))));
    REQUIRE(checks.size() == 2);
    const auto& trace = checks[0];
    CHECK(trace.missing_um2 == 0);
    const double trace_area = std::numbers::pi * 380 * 380 + 2 * 200 * 380;
    CHECK(std::abs(trace.excess_um2.value() - (1000000 - trace_area)) < 1e-5);
    const auto& land = checks[1];
    CHECK(land.effective_min_um == 350);
    CHECK(land.missing_um2 == 0);
    const double pad_area = 400 * 400 + 4 * 400 * 400 + std::numbers::pi * 400 * 400;
    CHECK(std::abs(land.excess_um2.value() - (4000000 - 40000 - pad_area)) < 1e-5);
}

TEST_CASE("A projected track uses only its specified reference region", "[zone_void]") {
    // A track on the back is under continuous front copper in the second
    // region. Two overlapping triangles cover the centre of that region.
    const std::string other = "00000000-0000-4000-8000-000000000006";
    const auto extra = R"((segment (start 5.9 4) (end 6.1 4) (width 0.2) (layer "B.Cu") (net "D")
                   (uuid ")" + track + R"("))
      (zone (net "GND") (layer "F.Cu") (uuid ")" + other + R"(")
        (connect_pads (clearance 0.2)) (fill yes)
        (polygon (pts (xy 5 3)(xy 7 3)(xy 7 5)(xy 5 5)))
        (filled_polygon (layer "F.Cu") (pts (xy 5 3)(xy 7 3)(xy 6 5)))
        (filled_polygon (layer "F.Cu") (pts (xy 5 5)(xy 7 5)(xy 6 3)))))";
    // A retraced edge inside the empty area must not split the back void.
    auto text = board(false, extra);
    text.replace(text.find(fill("B.Cu", false)), fill("B.Cu", false).size(),
                 "(filled_polygon (layer B.Cu) (pts (xy 1 1)(xy 11 1)(xy 11 2)"
                 "(xy 7 2)(xy 7 7)(xy 7 2)(xy 1 2)))");
    ZoneRefillPreview preview({text, {}, {}});
    verify(preview);
    const auto target = object(track);
    const auto checks = audit_zone_voids(preview, spec(region("F.Cu", target, small, other) + "," +
                                                      region("B.Cu", target, small)));
    REQUIRE(checks.size() == 2);
    CHECK(checks[0].missing_um2 == 0);
    const double allowed = std::numbers::pi * 610 * 610 + 2 * 200 * 610;
    CHECK(std::abs(checks[0].excess_um2.value() - (50000000 - allowed)) < 1e-5);
    CHECK(checks[1].zone_uuid == other);
    CHECK(checks[1].status == "fail");
    CHECK(checks[1].excess_um2 == 0);
    const double expected = std::numbers::pi * 400 * 400 + 2 * 200 * 400;
    CHECK(std::abs(checks[1].missing_um2.value() - expected) < 1e-5);
}

TEST_CASE("A curved signal uses its circular sweep and both end caps", "[zone_void]") {
    std::string points;
    double length = 0;
    SECTION("Half circle") {
        points = "(start 4.5 4)(mid 6 2.5)(end 7.5 4)";
        length = 1500 * std::numbers::pi;
    }
    SECTION("Major arc in reverse") {
        points = "(start 6 5.5)(mid 6 2.5)(end 4.5 4)";
        length = 2250 * std::numbers::pi;
    }
    SECTION("Straight chord") {
        points = "(start 4.5 4)(mid 6 4)(end 7.5 4)";
        length = 3000;
    }
    const auto arc = "(arc " + points + R"((width 0.2) (layer "B.Cu") (net "D") (uuid ")" + track + R"(")))";
    auto text = board(false, arc);
    text.replace(text.find(fill("B.Cu", false)), fill("B.Cu", false).size(),
                 "(filled_polygon (layer B.Cu) (pts (xy 1 1)(xy 11 1)(xy 11 2)(xy 1 2)))");
    ZoneRefillPreview preview({text, {}, {}});
    verify(preview);
    const std::string limit = R"({"name":"curve","min_um":200,"max_um":200})";
    const auto checks = audit_zone_voids(preview, spec(region("F.Cu", object(track), limit) + "," +
                                                      region("B.Cu", object(track), limit)));
    REQUIRE(checks.size() == 2);
    const double expected = 2 * 300 * length + std::numbers::pi * 300 * 300;
    CHECK(checks[0].missing_um2 == 0);
    CHECK(std::abs(checks[0].excess_um2.value() - (50000000 - expected)) < 1e-5);
    CHECK(checks[1].excess_um2 == 0);
    CHECK(std::abs(checks[1].missing_um2.value() - expected) < 1e-5);
}

TEST_CASE("Invalid or ambiguous void limits are rejected", "[zone_void]") {
    ZoneRefillPreview preview({board(), {}, {}});
    const auto item = object(first);
    const auto front = region("F.Cu", item);
    for (const auto& json : {std::string("{"), std::string(R"({"schema_version":2,"regions":[]})"),
                             spec(""), spec(front + "," + front), spec(region("F.Cu", item + "," + item)),
                             spec(region("F.Cu", object(""))), spec(region("F.Cu", R"({"uuid":"a","min":3})")),
                             spec(region("F.Cu", item, R"({"name":"bad","min_um":-1})")),
                             spec(region("F.Cu", item, R"({"name":"bad","min_um":1,"max_um":0})")),
                             spec(region("F.Cu", item, R"({"name":"bad","min_um":0,"max_um":null})"))}) {
        INFO(json);
        CHECK_THROWS_AS(audit_zone_voids(preview, json), std::invalid_argument);
    }
}

TEST_CASE("KiCad 10.0.9 verifies the via void on each layer", "[zone_void][zone_refill_live]") {
    if (!std::getenv("KR_TEST_ZONE_REFILL")) SKIP("Set KR_TEST_ZONE_REFILL to run KiCad 10.0.9.");
    ZoneRefillPreview preview({board(), {}, {}});
    const auto result = preview.begin().run(kicad_zone_runner());
    INFO(result.reason());
    REQUIRE(preview.apply(result));
    const auto targets = object(first) + "," + object(second);
    const auto limits = spec(region("F.Cu", targets, large) + "," + region("B.Cu", targets, large));
    const auto rows = audit_zone_voids(preview, limits);
    REQUIRE(rows.size() == 4);
    for (const auto& row : rows) {
        CHECK(row.status == "fail");
        CHECK(row.missing_um2.value() > 0);
        CHECK(row.excess_um2 == 0);
    }
}

}  // namespace
