// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <map>
#include <string>
#include <string_view>

#include "kr/place_route_loop.hpp"
#include "kr/placement_reuse.hpp"

using namespace kr;
using Catch::Matchers::ContainsSubstring;

namespace {

KiCadPcb reference() {
    return read_kicad_pcb_file(KR_SOURCE_DIR "/tests/fixtures/reuse-reference.kicad_pcb");
}

KiCadPcb target() {
    return read_kicad_pcb_file(KR_SOURCE_DIR "/tests/fixtures/reuse-target.kicad_pcb");
}

std::string change(std::string text, const std::string& from, const std::string& to) {
    const auto pos = text.find(from);
    REQUIRE(pos != std::string::npos);
    text.replace(pos, from.size(), to);
    return text;
}

const PlacementPart& part(const PlacementBoard& board, std::string_view ref) {
    const auto* p = board.find_part(ref);
    REQUIRE(p);
    return *p;
}

PlacementBoard legal(const LayoutReuseResult& result) {
    INFO(result.to_json());
    REQUIRE(result.ok());
    auto board = extract_placement_board_from_text(result.pcb_text);
    REQUIRE(check_placement_legality(board).legal);
    return board;
}

}  // namespace

TEST_CASE("Reuse rejects an unsupported floorplan version even with empty lists", "[reuse]") {
    FloorplanSpec floorplan;
    floorplan.schema_version = 99;
    REQUIRE_FALSE(validate_floorplan(floorplan));
    for (auto variant : {ReuseVariant::Keep, ReuseVariant::Pull, ReuseVariant::Ignore}) {
        const auto result = reuse_layout(reference(), target(), variant, floorplan);
        INFO(result.to_json());
        CHECK_FALSE(result.ok());
        CHECK_THAT(result.error, ContainsSubstring("schema_version"));
        CHECK(result.pcb_text.empty());
    }
}

TEST_CASE("Reuse does not apply the connector rules for --place", "[reuse][connector]") {
    FloorplanSpec fp;
    fp.connectors.push_back({"J1", "left", std::nullopt, {}});
    const auto result = reuse_layout(reference(), target(), ReuseVariant::Keep, fp);
    CHECK_FALSE(result.ok());
    CHECK_THAT(result.error, ContainsSubstring("--place"));
    CHECK(result.pcb_text.empty());
}

TEST_CASE("Reuse keeps a legal interior connector pose without an edge rule", "[reuse][connector]") {
    const auto old = change(reference().raw_text, "(at 5 5)", "(at 12 5)");
    const auto current = change(target().raw_text, "(locked yes)", "");
    const auto result = reuse_layout(read_kicad_pcb(old), read_kicad_pcb(current), ReuseVariant::Keep);
    const auto board = legal(result);
    // The single anchor translates the reference by (45, 25) mm.
    CHECK(part(board, "J1").x_um == 57000);
    CHECK(part(board, "J1").y_um == 30000);
    CHECK_FALSE(part(board, "J1").locked);
}

TEST_CASE("Revision boards keep KiCad 10 net names on the pads", "[reuse]") {
    using Nets = std::map<std::string, std::string>;
    auto check = [](const KiCadPcb& pcb, const Nets& expected) {
        CHECK(pcb.root.find("net") == nullptr);
        Nets actual;
        for (const auto& fp : pcb.footprints) {
            REQUIRE(fp.pads.size() == 1);
            CHECK(fp.pads.front().pad_number == "1");
            CHECK(actual.emplace(fp.reference, fp.pads.front().net_name).second);
        }
        CHECK(actual == expected);
    };
    const auto old = reference();
    const auto current = target();
    check(old, {{"J1", "GND"}, {"J2", "GND"}, {"C1", "GND"}, {"R1", "BIAS"}, {"D1", "BIAS"}});
    const Nets nets{{"J1", "GND"}, {"J2", "GND"}, {"C1", "GND"}, {"R5", "VCC"}, {"TP1", "VCC"}};
    check(current, nets);
    for (auto variant : {ReuseVariant::Keep, ReuseVariant::Pull, ReuseVariant::Ignore}) {
        const auto result = reuse_layout(old, current, variant);
        REQUIRE(result.ok());
        check(read_kicad_pcb(result.pcb_text), nets);
    }
}

TEST_CASE("Reuse fits both locked anchors and keeps the off-grid relative pose", "[reuse]") {
    const auto result = reuse_layout(reference(), target(), ReuseVariant::Keep);
    const auto board = legal(result);
    CHECK(result.rotation_deg == 90);
    CHECK(result.translation_um.x == 50000);
    CHECK(result.translation_um.y == 60000);
    CHECK(result.kept == std::vector<std::string>{"R5", "C1"});
    CHECK(part(board, "J1").locked);
    CHECK(part(board, "J1").x_um == 55000);
    CHECK(part(board, "J2").y_um == 25000);
    CHECK(part(board, "J2").angle_deg == 90);
    CHECK(part(board, "R5").x_um == 62375);
    CHECK(part(board, "R5").y_um == 49875);
    CHECK(part(board, "R5").angle_deg == 180);
    CHECK_FALSE(part(board, "R5").locked);
    CHECK(part(board, "C1").x_um == 70000);
    CHECK(part(board, "C1").y_um == 40000);
    CHECK(part(board, "C1").angle_deg == 90);
    CHECK(part(board, "TP1").x_um < 80000);

    const auto delta = result.to_json();
    CHECK_THAT(delta, ContainsSubstring(R"("added":["TP1"],"removed":["D1"])"));
    CHECK_THAT(delta, ContainsSubstring(R"("changed_footprints":["R5"],"changed_nets":["BIAS","VCC"])"));
    CHECK_THAT(delta, ContainsSubstring(R"("reference":"R1","target":"R5","tier":1)"));
    CHECK_THAT(delta, ContainsSubstring(R"("reference":"C1","target":"C1","tier":2)"));
    CHECK_THAT(delta, ContainsSubstring(R"("rotation_deg":90,"translation_um":[50000,60000])"));
}

TEST_CASE("Reuse applies each match tier to the remaining parts only", "[reuse]") {
    auto text = target().raw_text;
    text = change(text, "Test:Header", "Test:USB");
    text = change(text, "\"C1\"", "\"C9\"");
    text = change(text, "\"TP1\"", "\"D9\"");
    text = change(text, "Test:TestPoint", "Test:LED");
    text = change(text, "\"TestPoint\"", "\"LED\"");
    const auto matched = reuse_layout(reference(), read_kicad_pcb(text), ReuseVariant::Keep);
    legal(matched);
    const auto delta = matched.to_json();
    CHECK_THAT(delta, ContainsSubstring(R"("reference":"J1","target":"J1","tier":3)"));
    CHECK_THAT(delta, ContainsSubstring(R"("reference":"C1","target":"C9","tier":4)"));
    CHECK_THAT(delta, ContainsSubstring(R"("reference":"D1","target":"D9","tier":5)"));
    CHECK_THAT(delta, ContainsSubstring(R"("changed_nets":["BIAS","VCC"])"));

    const auto family = change(target().raw_text, "(path \"/00000000-0000-4000-8000-000000000003\")", "");
    const auto result = reuse_layout(reference(), read_kicad_pcb(family), ReuseVariant::Keep);
    legal(result);
    CHECK_THAT(result.to_json(), ContainsSubstring(R"("reference":"R1","target":"R5","tier":6)"));

    // R1 on the target competes with R5 for the old R1. The symbol path wins.
    const auto competing = change(target().raw_text, "\"TP1\"", "\"R1\"");
    const auto strong = reuse_layout(reference(), read_kicad_pcb(competing), ReuseVariant::Keep);
    CHECK(strong.added == std::vector<std::string>{"R1"});
    CHECK(strong.matches.at(0).target == "R5");
}

TEST_CASE("Repeated signatures give no arbitrary match and one anchor uses outline centers", "[reuse]") {
    auto text = change(target().raw_text, "\"J1\"", "\"J8\"");
    text = change(text, "\"J2\"", "\"J9\"");
    auto result = reuse_layout(reference(), read_kicad_pcb(text), ReuseVariant::Keep);
    legal(result);
    CHECK(result.ambiguous == std::vector<std::string>{"J8", "J9"});
    CHECK(result.added == std::vector<std::string>{"J8", "J9", "TP1"});
    CHECK(result.removed == std::vector<std::string>{"D1", "J1", "J2"});
    CHECK(result.anchors.empty());
    const auto first = text.find("(footprint ");
    const auto second = text.find("(footprint ", first + 1);
    const auto third = text.find("(footprint ", second + 1);
    std::rotate(text.begin() + first, text.begin() + second, text.begin() + third);
    const auto reversed = reuse_layout(reference(), read_kicad_pcb(text), ReuseVariant::Keep);
    CHECK(result.to_json() == reversed.to_json());

    text = change(target().raw_text, "(locked yes)", "");
    result = reuse_layout(reference(), read_kicad_pcb(text), ReuseVariant::Keep);
    const auto board = legal(result);
    CHECK(result.anchors == std::vector<std::string>{"J2"});
    CHECK(result.rotation_deg == 0);
    CHECK(result.translation_um.x == 45000);
    CHECK(result.translation_um.y == 25000);
    CHECK(part(board, "R5").x_um == 55125);
    CHECK(part(board, "R5").y_um == 37375);
    CHECK(part(board, "J2").locked);
}

TEST_CASE("Reuse honors hard fences, group locks and conflicting poses", "[reuse]") {
    FloorplanSpec fp;
    FloorplanBlock block;
    block.name = "cap";
    block.refs = {"C1"};
    block.hard_fence_um = FloorplanBox{58000, -37000, 64000, -30000};
    fp.blocks.push_back(block);
    for (auto variant : {ReuseVariant::Keep, ReuseVariant::Pull, ReuseVariant::Ignore}) {
        const auto result = reuse_layout(reference(), target(), variant, fp);
        const auto board = legal(result);
        const auto& c = part(board, "C1");
        CHECK(c.x_um > 58000);
        CHECK(c.x_um < 64000);
        CHECK(c.y_um > 30000);
        CHECK(c.y_um < 37000);
        if (variant == ReuseVariant::Keep) CHECK(result.kept == std::vector<std::string>{"R5"});
    }

    auto text = change(target().raw_text, "(at 90 30)", "(at 65 35)");
    text.insert(text.rfind(')'), R"((group "fixed" (locked yes) (uuid "group")
        (members "00000000-0000-4000-8000-000000000023")))");
    const auto grouped = reuse_layout(reference(), read_kicad_pcb(text), ReuseVariant::Keep);
    const auto board = legal(grouped);
    CHECK(part(board, "C1").x_um == 65000);
    CHECK(part(board, "C1").y_um == 35000);
    CHECK(grouped.anchors.size() == 3);

    const auto overlap = change(reference().raw_text, "(at 20 20)", "(at 10.125 12.375)");
    const auto resolved = reuse_layout(read_kicad_pcb(overlap), target(), ReuseVariant::Keep);
    legal(resolved);
    CHECK(resolved.kept == std::vector<std::string>{"R5"});
}

TEST_CASE("A new rule can invalidate a transferred pose", "[reuse]") {
    KiCadDesignRules rules;
    rules.board_rules.min_clearance_um = 8500;
    const auto adjusted = reuse_layout(reference(), target(), ReuseVariant::Keep, {}, &rules);
    const auto board = legal(adjusted);
    CHECK(adjusted.kept == std::vector<std::string>{"C1"});
    const auto& r = part(board, "R5");
    const auto& j = part(board, "J1");
    CHECK(norm({r.x_um - j.x_um, r.y_um - j.y_um}) >= 9500);

    auto text = target().raw_text;
    text.insert(text.rfind(')'), R"((zone (net "") (layer "F.Cu") (name "mechanical")
        (keepout (footprints not_allowed))
        (polygon (pts (xy 68 38) (xy 72 38) (xy 72 42) (xy 68 42)))))");
    const auto moved = reuse_layout(reference(), read_kicad_pcb(text), ReuseVariant::Keep);
    legal(moved);
    CHECK(moved.kept == std::vector<std::string>{"R5"});
}

TEST_CASE("An impossible new footprint has a name and produces no output board", "[reuse]") {
    auto text = target().raw_text;
    const std::string courtyard = "(start -1 -0.75) (end 1 0.75)";
    text.replace(text.rfind(courtyard), courtyard.size(), "(start -50 -50) (end 50 50)");
    for (auto variant : {ReuseVariant::Keep, ReuseVariant::Pull, ReuseVariant::Ignore}) {
        const auto result = reuse_layout(reference(), read_kicad_pcb(text), variant);
        CHECK_FALSE(result.ok());
        CHECK(result.pcb_text.empty());
        CHECK(result.unplaced == std::vector<std::string>{"TP1"});
        CHECK_THAT(result.to_json(), ContainsSubstring(R"("unplaced":["TP1"])"));
    }
    const auto duplicate = change(reference().raw_text, "\"J1\"", "\"J2\"");
    CHECK_FALSE(reuse_layout(read_kicad_pcb(duplicate), target(), ReuseVariant::Keep).ok());
    CHECK_FALSE(reuse_layout(target(), read_kicad_pcb(duplicate), ReuseVariant::Keep).ok());
    auto no_outline = change(reference().raw_text, "\"Edge.Cuts\"))", "\"F.Fab\"))");
    const auto unlocked = change(target().raw_text, "(locked yes)", "");
    const auto missing = reuse_layout(read_kicad_pcb(no_outline), read_kicad_pcb(unlocked), ReuseVariant::Keep);
    CHECK_FALSE(missing.ok());
    CHECK_THAT(missing.to_json(), ContainsSubstring(R"("transform":null)"));
    const auto failed = reuse_layout(target(), read_kicad_pcb(no_outline), ReuseVariant::Keep);
    CHECK_FALSE(failed.ok());
    CHECK(failed.added == std::vector<std::string>{"D1"});
    FloorplanSpec invalid;
    invalid.blocks.emplace_back().name = "empty";
    invalid.blocks.front().refs = {"unknown"};
    CHECK_FALSE(reuse_layout(reference(), target(), ReuseVariant::Pull, invalid).ok());
}

TEST_CASE("Ignore uses only the reference-free placement and pull responds to the reference", "[reuse]") {
    const auto pcb = target();
    const auto current = extract_placement_board(pcb);
    auto staged = build_placer_board_from_placement(current, pcb);
    withhold_movable_coordinates(staged);
    const auto baseline = place_board(staged);
    REQUIRE(baseline.ok);
    const auto original = apply_placement_moves_to_pcb_text(pcb.raw_text,
        extract_placement_moves(current, baseline.board));
    REQUIRE(original.ok);
    const auto shifted = read_kicad_pcb(change(reference().raw_text, "(at 20 20)", "(at 28 8)"));
    const auto a = reuse_layout(reference(), pcb, ReuseVariant::Ignore);
    const auto b = reuse_layout(shifted, pcb, ReuseVariant::Ignore);
    CHECK(a.pcb_text == original.pcb_text);
    CHECK(a.pcb_text == b.pcb_text);
    CHECK(a.to_json() == b.to_json());
    CHECK_THAT(a.to_json(), ContainsSubstring(R"("transform":null)"));

    const auto p1 = legal(reuse_layout(reference(), pcb, ReuseVariant::Pull));
    const auto p2 = legal(reuse_layout(shifted, pcb, ReuseVariant::Pull));
    CHECK(part(p1, "C1").x_um > part(p2, "C1").x_um);
    CHECK(part(p1, "C1").y_um > part(p2, "C1").y_um);
    const auto again = place_board(staged);
    CHECK(again.report.to_json() == baseline.report.to_json());
    CHECK(apply_placement_moves_to_pcb_text(pcb.raw_text,
        extract_placement_moves(current, again.board)).pcb_text == original.pcb_text);
}
