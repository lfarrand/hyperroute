// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/cli.hpp"
#include "kr/fab_price_tier.hpp"
#include "kr/fab_profile_audit.hpp"
#include "kr/gui_options.hpp"
#include "strict_json.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <sstream>
#include <stdexcept>

namespace {

using namespace kr;

KiCadPcb board_with_stack(int n = 2) {
    KiCadPcb board;
    for (int i = 0; i < n; ++i) {
        KiCadLayer layer;
        layer.is_copper = true;
        layer.copper_order = i;
        layer.canonical_name = i == 0 ? "F.Cu" : i == n - 1 ? "B.Cu" : "In" + std::to_string(i) + ".Cu";
        board.layers.push_back(layer);
        StackupCopperLayer cu;
        cu.canonical_name = layer.canonical_name;
        cu.thickness_um = 35;
        board.stackup.copper_layers.push_back(cu);
    }
    return board;
}

KiCadSegment trace(double y, std::string net, double width = 100) {
    KiCadSegment t;
    t.layer = "F.Cu";
    t.net_name = net;
    t.uuid = "track-" + net;
    t.start_um = {0, y};
    t.end_um = {1000, y};
    t.width_um = width;
    return t;
}

const FabTierCrossing& crossing(const FabPriceTierReport& r, std::string_view name) {
    auto it = std::find_if(r.crossings.begin(), r.crossings.end(),
                           [&](const auto& c) { return c.limit.name == name; });
    REQUIRE(it != r.crossings.end());
    return *it;
}

TEST_CASE("One small drill identifies the single via to change", "[fab_price_tier]") {
    const auto pcb = read_kicad_pcb(R"((kicad_pcb (version 20241229) (generator pcbnew)
        (layers (0 "F.Cu" signal) (31 "B.Cu" signal))
        (net 1 "CLK")
        (via (at 1 2) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net 1) (uuid normal1))
        (via (at 3 4) (size 0.4) (drill 0.15) (layers "F.Cu" "B.Cu") (net 1) (uuid small))
        (via (at 5 6) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net 1) (uuid normal2))))");
    const auto r = audit_fab_price_tier(pcb, "precision_standard");
    REQUIRE(r.crossings.size() == 1);
    const auto& c = crossing(r, "plated_drill");
    REQUIRE(c.count == 1);
    REQUIRE(c.features_to_change_count == 1);
    REQUIRE(c.features.size() == 1);
    CHECK(c.limit.value == 200);
    CHECK(c.limit.unit == "um");
    CHECK(c.limit.source == "https://precisionpcbs.com/pcb-capabilities");
    CHECK(c.limit.date == "2026-12-27");
    const auto& v = c.features.front();
    CHECK(v.subject.id == "small");
    CHECK(v.subject.net == "CLK");
    CHECK(v.subject.layer == "F.Cu-B.Cu");
    REQUIRE(v.subject.position_um);
    CHECK(v.subject.position_um->x == 3000);
    CHECK(v.subject.position_um->y == 4000);
    CHECK(v.measured == 150);
    const auto json = fab_price_tier_json(r);
    detail::JsonValue value;
    std::string error;
    REQUIRE(detail::StrictJsonParser(json).parse(value, error));
    const auto& row = value.obj_val.at("crossings").arr_val.at(0).obj_val;
    CHECK(row.at("count").int_val == 1);
    CHECK(row.at("features_to_change_count").int_val == 1);
    const auto& feature = row.at("features").arr_val.at(0).obj_val;
    CHECK(feature.at("measured").num_val == 150);
    CHECK(feature.at("subject").obj_val.at("id").str_val == "small");
    CHECK(value.obj_val.at("version").str_val == r.version);
    const auto& limits = value.obj_val.at("limits").obj_val;
    REQUIRE(limits.size() == 8);
    for (const auto& [name, limit] : limits) {
        CAPTURE(name);
        CHECK(limit.obj_val.at("page").str_val == c.limit.source);
        CHECK(limit.obj_val.at("read_on").str_val == c.limit.date);
        CHECK_FALSE(limit.obj_val.at("conditions").str_val.empty());
    }
    for (const auto& s : {fab_price_tier_json(r), fab_price_tier_text(r)}) {
        for (const auto* bad : {"normal1", "normal2", "$", "USD", "GBP", "EUR", "price", "cost"})
            CHECK(s.find(bad) == std::string::npos);
        for (const auto& field : {c.limit.source, c.limit.date, std::string("small")})
            CHECK(s.find(field) != std::string::npos);
    }
}

TEST_CASE("Tier limits include equality and detect a one nm step", "[fab_price_tier]") {
    auto b = board_with_stack(14);
    b.vias.resize(2);
    for (auto& v : b.vias) v.drill_um = 200;
    b.segments = {trace(0, "a"), trace(200, "b"), trace(400, "c")};
    b.stackup.copper_layers.front().thickness_um = 140;
    const auto clean = audit_fab_price_tier(b, "precision_standard");
    CHECK(clean.crossings.empty());
    CHECK(clean.unchecked.empty());
    b.vias[0].drill_um -= 0.001;
    b.vias[1].drill_um -= 0.001;
    b.segments[0].width_um -= 0.001;
    b.segments[2] = trace(399.999, "c");
    b.layers.push_back(b.layers.back());
    b.layers.back().canonical_name = "extra";
    b.stackup.copper_layers.front().thickness_um = 140.001;
    const auto r = audit_fab_price_tier(b, "precision_standard");
    REQUIRE(r.crossings.size() == 5);
    CHECK(crossing(r, "plated_drill").count == 2);
    CHECK(crossing(r, "layer_count").features.front().measured == 15);
    CHECK(crossing(r, "trace_width").features.front().subject.id == "track-a");
    CHECK(crossing(r, "copper_weight").features.front().subject.layer == "F.Cu");
    const auto& gap = crossing(r, "trace_spacing");
    REQUIRE(gap.count == 1);
    CHECK(gap.features.front().subject.id == "track-b");
    REQUIRE(gap.features.front().other);
    CHECK(gap.features.front().other->id == "track-c");
    for (const auto& c : r.crossings) {
        CHECK(c.features_to_change_count == c.features.size());
        CHECK(c.count == c.features.size());
        CHECK_FALSE(c.limit.source.empty());
        CHECK_FALSE(c.limit.date.empty());
    }
    CHECK(r.unchecked.size() == 1);
    const auto json = fab_price_tier_json(r);
    CHECK(json == fab_price_tier_json(audit_fab_price_tier(b, "precision_standard")));
    detail::JsonValue value;
    std::string error;
    REQUIRE(detail::StrictJsonParser(json).parse(value, error));
    CHECK(value.obj_val.at("crossings").arr_val.size() == 5);
    CHECK(fab_price_tier_text(r).find(" and segment") != std::string::npos);
}

TEST_CASE("Pool limits distinguish plating, layer foil and slots", "[fab_price_tier]") {
    auto b = board_with_stack(10);
    b.stackup.copper_layers[1].thickness_um = 70;
    auto& fp = b.footprints.emplace_back();
    fp.reference = "J1";
    KiCadPad pad;
    pad.pad_number = "1";
    pad.pad_type = "thru_hole";
    pad.drill_um = 150;
    fp.pads.push_back(pad);
    pad.pad_type = "np_thru_hole";
    fp.pads.push_back(pad);
    pad.drill_is_oval = true;
    fp.pads.push_back(pad);
    const auto r = audit_fab_price_tier(b, "eurocircuits_pool");
    REQUIRE(r.crossings.size() == 3);
    CHECK(crossing(r, "unplated_drill").features.front().subject.id == "J1.1/#2");
    CHECK(crossing(r, "inner_foil").limit.value == 35);
    CHECK(crossing(r, "layer_count").limit.value == 8);
    CHECK(r.unchecked.size() == 3);
    auto two = board_with_stack();
    two.stackup.copper_layers.front().thickness_um = 105;
    const auto outer = audit_fab_price_tier(two, "eurocircuits_pool");
    CHECK(crossing(outer, "outer_foil").limit.value == 70);
}

TEST_CASE("Spacing counts physical gaps once, including curved traces", "[fab_price_tier]") {
    auto b = board_with_stack();
    b.segments = {trace(0, "A"), trace(0, "A"), trace(1, "B"), trace(1000, "C")};
    b.segments[2].layer = "B.Cu";
    CHECK(audit_fab_price_tier(b, "precision_standard").crossings.empty());
    b.segments.resize(1);
    b.segments.front() = trace(700, "A");
    for (const auto radius : {400., 230.}) {
        auto& a = b.arcs.emplace_back();
        a.start_um = {500 - radius, 150};
        a.mid_um = {500, 150 + radius};
        a.end_um = {500 + radius, 150};
        a.width_um = 90;
        a.net_name = "a\"b\\c\n";
        a.layer = "F.Cu";
    }
    auto r = audit_fab_price_tier(b, "precision_standard");
    CHECK(crossing(r, "trace_width").count == 2);
    const auto& gaps = crossing(r, "trace_spacing");
    REQUIRE(gaps.count == 2);
    CHECK(std::min(gaps.features[0].measured, gaps.features[1].measured) == 55);
    CHECK(std::max(gaps.features[0].measured, gaps.features[1].measured) == 80);
    CHECK(fab_price_tier_json(r).find("a\\\"b\\\\c\\u000a") != std::string::npos);
    b.segments.front().start_um.x = 100;
    CHECK(crossing(audit_fab_price_tier(b, "precision_standard"), "trace_spacing").count == 2);
}

TEST_CASE("Missing data is explicit and unregistered profiles are refused", "[fab_price_tier]") {
    KiCadPcb b;
    b.vias.emplace_back();
    REQUIRE_THROWS_AS(audit_fab_price_tier(b, ""), std::invalid_argument);
    REQUIRE_THROWS_AS(audit_fab_price_tier(b, "unknown"), std::invalid_argument);
    CHECK(audit_fab_price_tier(b, "precision_standard").unchecked.size() == 2);
    b = board_with_stack(4);
    auto& v = b.vias.emplace_back();
    v.via_type = "blind";
    v.drill_um = 300;
    v.start_layer = "F.Cu";
    v.end_layer = "In1.Cu";
    CHECK(crossing(audit_fab_price_tier(b, "precision_standard"), "blind_via").count == 1);
    v.start_layer = "In2.Cu";
    CHECK(audit_fab_price_tier(b, "precision_standard").crossings.empty());
}

TEST_CASE("An intervening piece of copper is not a gap between traces", "[fab_price_tier]") {
    auto b = board_with_stack();
    auto left = trace(0, "A");
    auto right = trace(0, "A");
    right.start_um.x = 1150;
    right.end_um.x = 2150;
    b.segments = {left, right};
    CHECK(crossing(audit_fab_price_tier(b, "precision_standard"), "trace_spacing").count == 1);
    SECTION("short segment between the ends") {
        auto join = trace(0, "A");
        join.start_um = left.end_um;
        join.end_um = right.start_um;
        b.segments.push_back(join);
    }
    SECTION("via land on this layer") {
        auto& v = b.vias.emplace_back();
        v.position_um = {1075, 0};
        v.net_name = "A";
        v.size_um = 500;
        v.drill_um = 200;
        v.span_layers = {"B.Cu"};
        CHECK_FALSE(audit_fab_price_tier(b, "precision_standard").crossings.empty());
        v.span_layers.push_back("F.Cu");
    }
    SECTION("pad") {
        auto& pad = b.footprints.emplace_back().pads.emplace_back();
        pad.position_um = {1075, 0};
        pad.pad_shape = "circle";
        pad.size_um = {400, 400};
        pad.net_name = "A";
        pad.copper_layers = {"F.Cu"};
    }
    SECTION("filled zone") {
        auto& zone = b.zones.emplace_back();
        zone.net_name = "A";
        auto& fill = zone.filled_polygons.emplace_back();
        fill.net_name = "A";
        fill.layer = "F.Cu";
        fill.pts_um = {{1000, -50}, {1150, -50}, {1150, 50}, {1000, 50}};
        for (const auto& p : fill.pts_um) fill.bbox_um.add(p);
    }
    CHECK(audit_fab_price_tier(b, "precision_standard").crossings.empty());
}

TEST_CASE("A join at one end leaves a narrow gap between the arms", "[fab_price_tier]") {
    auto b = board_with_stack();
    b.segments = {trace(0, "A"), trace(150, "A"), trace(0, "A")};
    b.segments.back().end_um = {0, 150};
    const auto r = audit_fab_price_tier(b, "precision_standard");
    REQUIRE(crossing(r, "trace_spacing").count == 1);
    CHECK(r.crossings.front().features.front().measured == 50);
    b.segments.back().start_um = {500, 0};
    b.segments.back().end_um = {500, 150};
    CHECK(crossing(audit_fab_price_tier(b, "precision_standard"), "trace_spacing").count == 1);
    // A board made by a library caller may have only numeric net IDs.
    for (auto& t : b.segments) {
        t.net_name.clear();
        t.net_id = 1;
    }
    b.segments.back() = trace(75, "");
    b.segments.back().net_id = 2;
    CHECK(crossing(audit_fab_price_tier(b, "precision_standard"), "trace_spacing").count == 3);
    b.segments.back().net_id = 1;
    CHECK(audit_fab_price_tier(b, "precision_standard").crossings.empty());
}

TEST_CASE("A class boundary and the legacy via estimates differ", "[fab_price_tier]") {
    auto b = board_with_stack();
    auto& v = b.vias.emplace_back();
    v.drill_um = 220;
    v.size_um = 400;
    v.span_layers = {"F.Cu", "B.Cu"};
    b.segments = {trace(2000, "A", 90)};
    const auto legacy = audit_board_fab_profile(b);
    REQUIRE(legacy.surcharge_findings.size() == 1);
    CHECK(legacy.surcharge_findings.front().code == "small_via_surcharge");
    const auto report = audit_fab_price_tier(b, "precision_standard");
    REQUIRE(report.crossings.size() == 1);
    CHECK(report.crossings.front().limit.name == "trace_width");
}

TEST_CASE("CLI and GUI request a standalone class report with no routing options", "[fab_price_tier][gui_model][cli]") {
    const std::string path = KR_SOURCE_DIR "/tests/fixtures/native-front.kicad_pcb";
    GuiOptionState state;
    state.set_string("fab_price_class", "precision_standard");
    CHECK(gui_has_validation_errors(gui_validate_state(state)));
    state.set_string("pcb_in", path);
    CHECK(gui_validate_state(state).empty());
    auto args = gui_build_cli_args(state);
    REQUIRE(args == std::vector<std::string>{"--pcb-in", path, "--fab-price-class", "precision_standard"});
    auto run = [&](const std::vector<std::string>& cmd, int code) {
        std::ostringstream out, err;
        const auto rc = run_cli(cmd, out, err);
        CAPTURE(cmd, err.str());
        CHECK(rc == code);
        CHECK(err.str().empty() == (code == kExitOk));
        return out.str();
    };
    const auto pcb = read_kicad_pcb_file(path);
    for (const auto* name : {"precision_standard", "eurocircuits_pool"}) {
        args.back() = name;
        const auto expected = fab_price_tier_json(audit_fab_price_tier(pcb, name));
        CHECK(run(args, kExitOk) == expected);
        CHECK(run({"--fab-price-class", name, "--pcb-in", path}, kExitOk) == expected);
        CHECK(expected.find("\"limits\":{\"plated_drill\"") != std::string::npos);
    }
    state.set_bool("audit_board", true);
    CHECK(gui_has_validation_errors(gui_validate_state(state)));
    CHECK(run(gui_build_cli_args(state), kExitUsage).empty());
    CHECK(run({"--fab-price-class"}, kExitUsage).empty());
    CHECK(run({"--pcb-in", path, "--fab-price-class", "unknown"}, kExitUsage).empty());
    CHECK(run({"--pcb-in", path + ".missing", "--fab-price-class", "precision_standard"}, kExitError).empty());
}

}  // namespace
