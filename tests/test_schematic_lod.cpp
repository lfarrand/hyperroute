// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/schematic_lod.hpp"
#include "strict_json.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <limits>
#include <random>
#include <stdexcept>
#include <utility>

namespace {

using Lod = kr::SchematicOverviewLod;
using Kind = Lod::Kind;
using Tier = Lod::Tier;
using Label = Lod::Label;

Label label(std::string id, Kind kind, int x = 0, int y = 0) {
    return {std::move(id), "CLK", kind, x, y, 20, 10};
}

void check_boxes(const Lod::Layout& layout) {
    const auto& visible = layout.visible_labels;
    for (std::size_t i = 0; i < visible.size(); ++i) {
        const auto& a = visible[i].box;
        REQUIRE(a.left < a.right);
        REQUIRE(a.top < a.bottom);
        for (std::size_t j = 0; j < i; ++j) {
            const auto& b = visible[j].box;
            REQUIRE((a.left >= b.right || a.right <= b.left || a.top >= b.bottom || a.bottom <= b.top));
        }
    }
    CHECK(layout.readability_metrics.overlap_count == 0);
}

TEST_CASE("Schematic tiers recover fields at exact effective scales", "[schematic_lod]") {
    Lod::Options options;
    options.scale_factor = 2;
    options.symbol_count = 40;
    const std::vector labels{label("r", Kind::RefDes), label("v", Kind::Value, 100),
                             label("n", Kind::PinName, 200), label("p", Kind::PinNumber, 300),
                             label("m", Kind::MPN, 400), label("f", Kind::Footprint, 500)};
    const auto check = [&](double zoom, Tier tier, std::string expected) {
        options.px_per_mm = zoom;
        const auto result = Lod::layout(labels, options);
        REQUIRE(result.tier == tier);
        std::string ids;
        for (const auto& p : result.visible_labels) ids += p.label.object_id;
        CHECK(ids == expected);
        CHECK(result.culled_labels.size() + ids.size() == labels.size());
        for (const auto& c : result.culled_labels) CHECK_FALSE(c.occluded_by_id);
    };
    check(5.999, Tier::Overview, "r");
    check(6, Tier::SheetMid, "rv");
    check(11.999, Tier::SheetMid, "rv");
    check(12, Tier::Detail, "rvnp");
    check(23.999, Tier::Detail, "rvnp");
    check(24, Tier::CloseUp, "rfmvnp");
    check(2, Tier::Overview, "r");
    options.symbol_count = 39;
    check(2, Tier::CloseUp, "rfmvnp");
}

TEST_CASE("Schematic collisions reserve the anchor then four adjacent slots", "[schematic_lod]") {
    Lod::Options options;
    options.px_per_mm = 12;
    options.pad_px = 2;
    std::vector labels{label("a", Kind::PinNumber), label("b", Kind::PinName), label("c", Kind::Value),
                       label("d", Kind::RefDes), label("e", Kind::LocalNetLabel), label("f", Kind::DiffNet),
                       label("g", Kind::HierarchicalSheetPin), label("h", Kind::GlobalLabel),
                       label("i", Kind::PinNumber)};
    labels.back().net_id = "sense";
    options.focused_nets.insert("sense");
    const auto out = Lod::layout(labels, options);
    check_boxes(out);
    const auto& v = out.visible_labels;
    REQUIRE(v.size() == 5);
    REQUIRE(out.culled_labels.size() == 4);
    std::string ids;
    for (const auto& p : v) {
        ids += p.label.object_id;
        CHECK_FALSE(p.extended_leader);
        CHECK(p.label.x_px == 0);
        CHECK(p.label.y_px == 0);
    }
    CHECK(ids == "ihgfe");
    CHECK(v[0].box.left == -12);
    CHECK(v[0].box.top == -7);
    CHECK(v[1].box.bottom == v[0].box.top);
    CHECK(v[2].box.top == v[0].box.bottom);
    CHECK(v[3].box.left == v[0].box.right);
    CHECK(v[4].box.right == v[0].box.left);
    ids.clear();
    for (const auto& c : out.culled_labels) {
        ids += c.placement.label.object_id;
        CHECK(c.occluded_by_id == "i");
    }
    CHECK(ids == "dcba");
    CHECK(out.readability_metrics.label_density == 5.0 / 9);
    CHECK(out.json().find("\"occluded_by_id\":\"i\"") != std::string::npos);
    CHECK(out.svg().find("<path stroke=\"#92a5b4\"") != std::string::npos);
}

TEST_CASE("Selected component promotes net labels and connected pins across instances", "[schematic_lod]") {
    Lod::Options options;
    options.focused_components.insert("/a/U1");
    const std::vector<Label> labels{
        {"/a/ref", "U1", Kind::RefDes, 0, 0, 12, 6, "", "/a/U1"},
        {"/a/pin", "1", Kind::PinNumber, 0, 0, 6, 6, "/a/N", "/a/U1"},
        {"/a/net", "N", Kind::LocalNetLabel, 0, 0, 6, 6, "/a/N"},
        {"/a/peer", "OUT", Kind::PinName, 0, 0, 18, 6, "/a/N", "/a/U2"},
        {"/b/pin", "1", Kind::PinNumber, 0, 0, 6, 6, "/b/N", "/b/U1"},
        label("/b/global", Kind::Power, 200)};
    const auto out = Lod::layout(labels, options);
    REQUIRE(out.visible_labels.size() == 5);
    REQUIRE(out.culled_labels.size() == 1);
    CHECK(out.culled_labels[0].placement.label.object_id == "/b/pin");
    for (const auto& p : out.visible_labels) {
        CHECK(p.focused == p.label.object_id.starts_with("/a/"));
        CHECK(p.dimmed == !p.focused);
        CHECK(p.font_px == 10);
    }
    CHECK(out.readability_metrics.selected_net_preserved_pct == 100);
    check_boxes(out);
}

TEST_CASE("200 dense annotations keep focus and global labels through shuffles", "[schematic_lod]") {
    Lod::Options options;
    options.focused_nets.insert("clk");
    options.symbol_count = 50;
    options.min_font_px = 12;
    std::vector<Label> labels;
    for (int i = 0; i < 200; ++i) {
        const bool focus = i < 16;
        const Kind kind = i == 0 ? Kind::CriticalClock : (i % 2 ? Kind::PinName : Kind::PinNumber);
        auto l = label("/sheet/" + std::to_string(i), kind, focus ? -75 : (i % 10) * 6, focus ? -10 : i / 10 * 4);
        if (focus) l.net_id = "clk";
        l.vertical = i % 5 == 0;
        l.width_px += i % 7;
        labels.push_back(l);
    }
    labels.back() = label("global", Kind::GlobalLabel, 20, 24);
    for (double zoom : {1.0, 15.0}) {
        options.px_per_mm = zoom;
        const auto out = Lod::layout(labels, options);
        REQUIRE(out.visible_labels.size() + out.culled_labels.size() == 200);
        REQUIRE(out.visible_labels.size() >= 17);
        REQUIRE_FALSE(out.culled_labels.empty());
        CHECK(out.visible_labels[16].label.object_id == "global");
        CHECK(std::any_of(out.visible_labels.begin(), out.visible_labels.end(),
                          [](const auto& p) { return p.extended_leader && p.focused; }));
        CHECK(out.readability_metrics.selected_net_preserved_pct == 100);
        CHECK(out.readability_metrics.label_density > 0);
        CHECK(out.readability_metrics.label_density <= 1);
        for (const auto& p : out.visible_labels) CHECK(p.font_px >= 12);
        for (int i = 0; i < 16; ++i) CHECK(out.visible_labels[i].label.net_id == "clk");
        for (const auto& c : out.culled_labels) {
            REQUIRE_FALSE(c.placement.focused);
            CHECK(c.occluded_by_id.has_value() == (zoom == 15));
        }
        check_boxes(out);
        std::mt19937 random(704);
        for (int i = 0; i < 5; ++i) {
            std::shuffle(labels.begin(), labels.end(), random);
            const auto shuffled = Lod::layout(labels, options);
            CHECK(shuffled.json() == out.json());
            CHECK(shuffled.svg() == out.svg());
        }
    }
}

TEST_CASE("Canonical ties use ID then y and x, even across grid cells", "[schematic_lod]") {
    std::vector labels{label("b", Kind::GlobalLabel, -150, -50), label("a", Kind::Power, 100, -10),
                       label("a", Kind::GlobalLabel, -100, -10), label("a", Kind::Power, -150, 25)};
    const auto out = Lod::layout(labels, {});
    REQUIRE(out.visible_labels.size() == 4);
    CHECK(out.visible_labels[0].label.x_px == -100);
    CHECK(out.visible_labels[1].label.x_px == 100);
    CHECK(out.visible_labels[2].label.y_px == 25);
    CHECK(out.visible_labels[3].label.object_id == "b");
    std::reverse(labels.begin(), labels.end());
    CHECK(out.json() == Lod::layout(labels, {}).json());
}

TEST_CASE("Vertical measured bounds, escaping and empty overlays", "[schematic_lod]") {
    Lod::Options options;
    options.pad_px = 0;
    options.min_font_px = 1;
    const std::vector<Label> labels{{"id\"\\", "<OUT>&\t", Kind::RefDes, -100, 10, 101, 5, "", "", true},
                                    label("hidden", Kind::PinName)};
    const auto out = Lod::layout(labels, options);
    REQUIRE(out.visible_labels.size() == 1);
    const auto& p = out.visible_labels.front();
    CHECK(p.font_px == 9);
    CHECK(p.box.right - p.box.left == 9);
    CHECK(p.box.bottom - p.box.top == 182);
    CHECK(out.svg().find("rotate(-90)") != std::string::npos);
    CHECK(out.svg().find("&lt;OUT&gt;&amp; ") != std::string::npos);
    const auto json = out.json();
    kr::detail::JsonValue parsed;
    std::string error;
    REQUIRE(kr::detail::StrictJsonParser(json).parse(parsed, error));
    const auto& visible = parsed.obj_val.at("visible_labels").arr_val.at(0).obj_val;
    CHECK(visible.at("object_id").str_val == labels[0].object_id);
    CHECK(visible.at("text").str_val == labels[0].text);
    CHECK(parsed.obj_val.at("culled_labels").arr_val.at(0).obj_val.at("reason").str_val == "lod");
    const auto empty = Lod::layout({}, options);
    CHECK(empty.readability_metrics.label_density == 0);
    CHECK(empty.svg().find("viewBox=\"0 0 240 64\"") != std::string::npos);
}

TEST_CASE("Schematic overlay rejects invalid zoom and geometry", "[schematic_lod]") {
    Lod::Options options;
    for (double scale : {0., -1., std::numeric_limits<double>::infinity(), std::numeric_limits<double>::quiet_NaN()}) {
        options.px_per_mm = scale;
        CHECK_THROWS_AS(Lod::classify(options), std::invalid_argument);
    }
    options.px_per_mm = 1;
    options.scale_factor = 0;
    CHECK_THROWS_AS(Lod::classify(options), std::invalid_argument);
    options.scale_factor = 1;
    options.pad_px = -1;
    CHECK_THROWS_AS(Lod::layout({}, options), std::invalid_argument);
    std::vector labels{label("", Kind::Power)};
    CHECK_THROWS_AS(Lod::layout(labels, {}), std::invalid_argument);
    labels[0] = label("pin", Kind::PinName);
    labels[0].text.clear();
    CHECK_THROWS_AS(Lod::layout(labels, {}), std::invalid_argument);
    labels[0] = label("pin", static_cast<Kind>(99));
    CHECK_THROWS_AS(Lod::layout(labels, {}), std::invalid_argument);
    labels[0] = label("pin", Kind::PinNumber);
    labels[0].font_px = 0;
    CHECK_THROWS_AS(Lod::layout(labels, {}), std::invalid_argument);
    labels[0].font_px = 1;
    labels[0].width_px = 0;
    CHECK_THROWS_AS(Lod::layout(labels, {}), std::invalid_argument);
    labels[0].width_px = std::numeric_limits<int>::max();
    CHECK_THROWS_AS(Lod::layout(labels, {}), std::invalid_argument);
}

}  // namespace
