// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/fab_price_tier.hpp"
#include "strict_json.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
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

}  // namespace
