// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand

#include "kr/object_electrical_class.hpp"

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <utility>

namespace {
using namespace kr;
using namespace kr::electrical;

Setting load_setting(double amps) {
    return {"supply", Power{{amps, "A"}, {35, "um"}}, {}, {}, true};
}

Setting clock_setting() {
    return {"clock", Signal{{32, "kHz"}, {0.2, "ns"}}, {}, {}, true};
}

struct Rail {
    KiCadPcb pcb;
    Object pin;
    Object first;
    Object second;
    Tags tags;

    Rail() {
        auto& layer = pcb.layers.emplace_back();
        layer.canonical_name = "F.Cu";
        layer.is_copper = true;
        auto& pad = pcb.footprints.emplace_back().pads.emplace_back();
        pad.uuid = "p";
        pad.footprint_ref = "U1";
        pad.pad_number = "2";
        pad.net_name = "VCC";
        pad.copper_layers = {"F.Cu"};
        pin = identify(pad, "F.Cu");
        for (auto id : {"a", "b"}) {
            auto& t = pcb.segments.emplace_back();
            t.uuid = id;
            t.net_name = "VCC";
            t.layer = "F.Cu";
            t.width_um = 500;
            t.end_um = {1000, t.uuid == "a" ? 0.0 : 1000.0};
        }
        first = identify(pcb.segments[0]);
        second = identify(pcb.segments[1]);
        tags.emplace(first.key, Tag{first, load_setting(1)});
        tags.emplace(second.key, Tag{second, load_setting(2)});
    }

    Setting& setting() { return tags.at(first.key).setting; }
    Report check(Floors floors = {}) const { return evaluate(pcb, first, tags, {}, floors); }
    void refused(Issue reason, Floors floors = {}) const {
        const auto r = check(floors);
        CHECK(r.issues == std::vector{reason});
        CHECK(r.rules.empty());
    }
};

TEST_CASE_METHOD(Rail, "Separate loads on one rail override only their own default", "[object_electrical]") {
    const Defaults defaults{{"VCC", load_setting(0.25)}};
    auto branch = [&](const Object& o) { return evaluate(pcb, o, tags, defaults); };
    const auto before = branch(second);
    REQUIRE(before.sizing);
    CHECK(before.sizing->current_a == 2);
    auto& power = std::get<Power>(setting().values);
    power.load = {500, "mA"};
    power.copper = {1, "oz/ft2"};
    const auto after = branch(first);
    REQUIRE(after.sizing);
    CHECK(after.sizing->current_a == 0.5);
    CHECK(after.required_width_um == required_width_um(0.5, 35, true).width_um);
    REQUIRE(after.capacity_a);
    CHECK(*after.capacity_a == ampacity_a(500, 35, true).current_a);
    REQUIRE(after.rules.size() == 2);
    for (const auto& rule : after.rules) {
        CHECK(rule.object == first);
        CHECK(rule.origin == Origin::ObjectTag);
        CHECK(rule.status == Status::Applied);
    }
    CHECK(branch(second).required_width_um == before.required_width_um);
    CHECK(branch(second).capacity_a == before.capacity_a);
    const auto from_net = branch(pin);
    REQUIRE(from_net.sizing);
    CHECK(from_net.sizing->current_a == 0.25);
    REQUIRE(from_net.rules.size() == 2);
    CHECK(from_net.rules[0].origin == Origin::NetDefault);
    CHECK(from_net.rules[0].object == pin);
    CHECK(from_net.rules[1].status == Status::Unsupported);
    CHECK(evaluate(pcb, pin, tags).rules.empty());
    tags.emplace(pin.key, Tag{pin, load_setting(3)});
    REQUIRE(branch(pin).sizing);
    CHECK(branch(pin).sizing->current_a == 3);
    CHECK(branch(second).sizing->current_a == 2);
    pcb.segments.front().width_um = 10;
    const auto outside_model = branch(first);
    REQUIRE(outside_model.rules.size() == 2);
    CHECK(outside_model.rules[1].status == Status::Unsupported);
    pcb.segments.front().width_um = 50;
    const auto narrow = branch(first);
    REQUIRE(narrow.rules.size() == 2);
    CHECK(narrow.rules[0].status == Status::Failed);
    CHECK(narrow.rules[1].status == Status::Failed);
}

TEST_CASE_METHOD(Rail, "A slow clock can have a fast edge on one segment", "[object_electrical]") {
    setting() = clock_setting();
    const auto missing = check();
    REQUIRE(missing.rules.size() == 4);
    for (const auto& row : missing.rules) CHECK(row.status == Status::Unsupported);
    std::vector<Object> selected;
    const SignalHandlers handlers{
        {Rule::Length, [&](const SignalTarget& target) {
            selected.push_back(target.object);
            CHECK(target.class_name == "clock");
            CHECK(target.frequency_hz == 32000);
            CHECK(target.edge_ps == 200);
            return target.knee_hz > 1e9 ? Status::Applied : Status::Failed;
        }},
        {Rule::BendAngle, [](const SignalTarget&) { return Status::Unsupported; }},
        {Rule::ReturnPath, [](const SignalTarget& t) {
            CHECK(t.knee_hz == 2.5e9);
            return Status::Applied;
        }}
    };
    const auto result = evaluate(pcb, first, tags, {}, {}, handlers);
    CHECK(selected == std::vector{first});
    REQUIRE(result.rules.size() == 4);
    CHECK(result.rules[0].rule == Rule::Length);
    CHECK(result.rules[0].status == Status::Applied);
    CHECK(result.rules[1].rule == Rule::BendAngle);
    CHECK(result.rules[1].status == Status::Unsupported);
    CHECK(result.rules[2].rule == Rule::Impedance);
    CHECK(result.rules[2].status == Status::Unsupported);
    CHECK(result.rules[3].rule == Rule::ReturnPath);
    CHECK(result.rules[3].status == Status::Applied);
    for (const auto& row : result.rules) CHECK(row.object == first);
    CHECK(evaluate(pcb, second, tags).sizing.has_value());
}

TEST_CASE_METHOD(Rail, "Units, known copper and thermal limits fail closed", "[object_electrical]") {
    auto& power = std::get<Power>(setting().values);
    for (auto q : {Quantity{1, "mAh"}, Quantity{-1, "A"}, Quantity{0, "A"},
                   Quantity{std::numeric_limits<double>::infinity(), "mA"}}) {
        power.load = q;
        refused(Issue::InvalidQuantity);
    }
    power.load = {1000, "A"};
    refused(Issue::SizingUnresolved);
    power.load = {1, "A"};
    power.copper = {};
    refused(Issue::MissingCopper);
    power.copper = {1, "oz"};
    refused(Issue::InvalidQuantity);
    power.copper = {35, "um"};
    auto& layer = pcb.stackup.copper_layers.emplace_back();
    layer.canonical_name = "F.Cu";
    layer.thickness_um = 17.5;
    refused(Issue::CopperConflict);
    layer.thickness_um = 35;
    refused(Issue::CurrentFloor, {0, 2});
    refused(Issue::ThermalFloor, {0, 0, 0, 5});
    refused(Issue::InvalidFloors, {-1});
    setting().clearance_um = 90;
    refused(Issue::ClearanceFloor, {100});
    setting().clearance_um.reset();
    const auto r = check({100, 1, 750});
    CHECK(r.clearance_um == 100);
    CHECK(r.required_width_um == 750);
    REQUIRE_FALSE(r.rules.empty());
    CHECK(r.rules.front().status == Status::Failed);
    setting() = clock_setting();
    refused(Issue::CurrentFloor, {0, 1});
    auto& signal = std::get<Signal>(setting().values);
    signal.edge = {1, "MHz"};
    refused(Issue::InvalidQuantity);
    signal.edge = {200, "ps"};
    signal.frequency = {2, "ms"};
    refused(Issue::InvalidQuantity);
    setting().name.clear();
    refused(Issue::InvalidClass);
}

TEST_CASE_METHOD(Rail, "Confirmation never promotes an absolute maximum", "[object_electrical]") {
    auto& s = setting();
    s.propose({"local.pdf", "Table 2", "3.3 V, 25 C", Rating::Operating});
    CHECK_FALSE(s.confirmed);
    refused(Issue::Unconfirmed);
    const auto fallback = evaluate(pcb, first, tags, {{"VCC", load_setting(0.75)}});
    REQUIRE(fallback.sizing);
    CHECK(fallback.sizing->current_a == 0.75);
    REQUIRE_FALSE(fallback.rules.empty());
    CHECK(fallback.rules.front().origin == Origin::NetDefault);
    s.confirmed = true;
    REQUIRE(check().sizing);
    CHECK(check().sizing->current_a == 1);
    s.propose({"local.pdf", "Maximum ratings", "25 C", Rating::AbsoluteMaximum});
    refused(Issue::AbsoluteMaximum);
    s.confirmed = true;
    refused(Issue::AbsoluteMaximum);
    CHECK_FALSE(check().sizing);
    s.datasheet->rating = Rating::Unknown;
    refused(Issue::InvalidSource);
    s.datasheet->rating = Rating::Operating;
    s.datasheet->conditions.clear();
    refused(Issue::InvalidSource);
}

TEST_CASE_METHOD(Rail, "Binding survives reversal but a split or reassignment requires review", "[object_electrical]") {
    auto& t = pcb.segments.front();
    std::swap(t.start_um, t.end_um);
    CHECK(identify(t) == first);
    CHECK(check().issues.empty());
    t.net_name = "VDD";
    refused(Issue::NetChanged);
    CHECK(evaluate(pcb, identify(t), tags).issues == std::vector{Issue::NetChanged});
    t.net_name = "VCC";
    auto fragment = t;
    fragment.uuid = "c";
    fragment.start_um = t.end_um = {500, 0};
    pcb.segments.push_back(fragment);
    refused(Issue::BindingChanged);
    CHECK(evaluate(pcb, identify(fragment), tags).rules.empty());
    CHECK(evaluate(pcb, second, tags).sizing->current_a == 2);
    pcb.segments.front().uuid = "d";
    refused(Issue::MissingOrDuplicate);
    pcb.segments.front().uuid = pcb.segments.back().uuid = "a";
    refused(Issue::MissingOrDuplicate);
    tags.emplace(pin.key, Tag{pin, load_setting(1)});
    pcb.footprints.front().pads.front().pad_number = "3";
    CHECK(evaluate(pcb, pin, tags).issues == std::vector{Issue::BindingChanged});
}

struct Sidecar {
    std::filesystem::path dir = std::filesystem::temp_directory_path() /
        ("kr-tag-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::path file = dir / "tags.json";
    Sidecar() { REQUIRE(std::filesystem::create_directory(dir)); }
    ~Sidecar() {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
};

TEST_CASE_METHOD(Rail, "Local tags preserve identity, proposals and signal units", "[object_electrical]") {
    Sidecar tmp;
    CHECK_THROWS_AS(load(tmp.file), std::runtime_error);
    setting().clearance_um = 120.25;
    setting().confirmed = false;
    setting().datasheet = Datasheet{"IC \"A\".pdf", "p. 7\\3", "25 C", Rating::Operating};
    tags.emplace(pin.key, Tag{pin, clock_setting()});
    save(tmp.file, tags);
    const auto copy = load(tmp.file);
    REQUIRE(copy.size() == 3);
    const auto& tag = copy.at(first.key);
    CHECK(tag.object == first);
    CHECK(tag.setting.clearance_um == 120.25);
    CHECK_FALSE(tag.setting.confirmed);
    REQUIRE(tag.setting.datasheet);
    CHECK(tag.setting.datasheet->source == "IC \"A\".pdf");
    CHECK(tag.setting.datasheet->citation == "p. 7\\3");
    CHECK(tag.setting.datasheet->conditions == "25 C");
    CHECK(evaluate(pcb, first, copy).rules.empty());
    CHECK(evaluate(pcb, second, copy).sizing->current_a == 2);
    CHECK(std::get<Signal>(copy.at(pin.key).setting.values).edge.unit == "ns");
    pcb.segments.front().end_um.x = 500;
    CHECK(evaluate(pcb, first, copy).issues == std::vector{Issue::BindingChanged});
    setting().datasheet->rating = Rating::AbsoluteMaximum;
    CHECK_THROWS_AS(save(tmp.file, tags), std::invalid_argument);
    CHECK(load(tmp.file).size() == 3);
    save(tmp.file, {});
    CHECK(load(tmp.file).empty());
    for (auto text : {"{", "{\"version\":1,\"objects\":{},\"objects\":{}}",
                      "{\"version\":2,\"objects\":{}}", "{\"version\":1,\"objects\":{\"pin:p\":{}}}"}) {
        std::ofstream(tmp.file) << text;
        CHECK_THROWS_AS(load(tmp.file), std::invalid_argument);
    }
}
}  // namespace
