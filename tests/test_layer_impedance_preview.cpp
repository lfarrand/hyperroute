// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/layer_impedance_preview.hpp"

#include "kr/board_audit.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <limits>

namespace {
using namespace kr;
using namespace kr::impedance;

struct Fixture {
    KiCadPcb pcb;
    KiCadDesignRules project;
    DruEngineConfig config;
    DruRuleEngine dru;
    electrical::Defaults classes;
    electrical::Floors safety;
    Selection group{"Fast", {"D+", "D-"}};
    impedance::Layer top{"F.Cu", "GND", {50, 2, Unit::Percent, {}}, 5, {0, 0}, {4000, 0}};
    impedance::Layer bottom{"B.Cu", "GND", {50, 1, Unit::Ohms, {}}, 5, {0, 0}, {4000, 0}};

    Fixture() {
        pcb.nets = {{1, "D+"}, {2, "D-"}, {3, "Spare"}, {4, "GND"}, {5, "Other"}};
        for (const auto& net : pcb.nets) {
            auto& setting = classes[net.name];
            setting.name = net.name == "Other" ? "Slow" : "Fast";
            setting.values = electrical::Signal{{100, "MHz"}, {1, "ns"}};
            setting.confirmed = true;
        }
        auto& stack = pcb.stackup;
        stack.has_stackup = true;
        for (const auto* name : {"F.Cu", "In1.Cu", "In2.Cu", "B.Cu"}) {
            const int i = static_cast<int>(pcb.layers.size());
            const int id = i == 0 ? 0 : (i == 3 ? 2 : 2 * i + 2);
            pcb.layers.push_back({id, name, {}, "signal", KiCadLayerKind::Signal, true, i});
            stack.copper_layers.push_back({id, i, 2 * i, name, "copper", 35});
            if (i > 0) {
                StackupDielectricLayer d;
                d.stackup_index = 2 * i - 1;
                d.thickness_um = i == 3 ? 300 : 200;
                d.epsilon_r = 4.4;
                stack.dielectrics.push_back(d);
            }
        }
        plane("In1.Cu");
        plane("In2.Cu");
        project.board_rules.min_track_width_um = 80;
        project.board_rules.min_clearance_um = 80;
    }

    void plane(const std::string& layer) {
        auto& z = pcb.zones.emplace_back();
        z.net_name = "GND";
        z.layers = {layer};
        auto& fill = z.filled_polygons.emplace_back();
        fill.layer = layer;
        fill.net_name = z.net_name;
        fill.pts_um = {{-1000, -1000}, {5000, -1000}, {5000, 5000}, {-1000, 5000}};
    }

    Context context() {
        dru = DruRuleEngine::compile(pcb, project, config);
        REQUIRE(dru.ok());
        return {pcb, project, dru, classes, true, safety};
    }

    void pair() { top.target = {90, 1, Unit::Ohms, 150}; }

    void trace(std::string uuid, std::string net, double width, double y) {
        auto& seg = pcb.segments.emplace_back();
        seg.uuid = uuid;
        seg.net_name = net;
        seg.layer = "F.Cu";
        seg.width_um = width;
        seg.start_um = {0, y};
        seg.end_um = {4000, y};
    }

    Reading read() { return preview(context(), group, top).cursor; }
};

TEST_CASE_METHOD(Fixture, "Rounded widths meet the target on two dielectric heights", "[layer_impedance]") {
    const auto a = read();
    const auto b = preview(context(), group, bottom).cursor;
    REQUIRE(a.status == Status::Pass);
    REQUIRE(b.status == Status::Pass);
    CHECK(a.width_um < b.width_um);
    CHECK_FALSE(a.gap_um);
    for (const auto& r : {a, b}) {
        REQUIRE(r.ohms);
        CHECK(std::abs(*r.ohms - 50) <= 1);
        CHECK(std::fmod(r.width_um, 5) == 0);
    }
    top.target.tolerance = 0;
    CHECK(read().status == Status::OutsideTolerance);
    top.target.ohms = 1000;
    CHECK(read().status == Status::Unsolvable);
    top.step_um = 0;
    CHECK(read().status == Status::InvalidInput);
    top.step_um = 5;
    top.target.tolerance = std::numeric_limits<double>::quiet_NaN();
    CHECK(read().status == Status::InvalidInput);
}

TEST_CASE_METHOD(Fixture, "The pair keeps its fixed gap through the forward check", "[layer_impedance]") {
    pair();
    const auto r = read();
    REQUIRE(r.status == Status::Pass);
    REQUIRE(r.gap_um == 150);
    REQUIRE(r.ohms);
    ImpedanceLayerGeometry g;
    std::vector<std::string> missing;
    std::string reason;
    REQUIRE(extract_layer_impedance_geometry(pcb.stackup, top.name, g, missing, reason));
    CHECK(solve_impedance(g, r.width_um, 150).z_diff_ohm == r.ohms);
    CHECK(std::abs(*r.ohms - 90) <= 1);
    top.target.gap_um = 151;
    CHECK(read().status == Status::OffGrid);
    top.target.gap_um = 0;
    CHECK(read().status == Status::InvalidInput);
    pair();
    group.nets.erase("D-");
    CHECK(read().status == Status::InvalidInput);
}

TEST_CASE_METHOD(Fixture, "Only confirmed geometry with continuous reference copper passes", "[layer_impedance]") {
    auto c = context();
    c.stackup_confirmed = false;
    CHECK(preview(c, group, top).cursor.status == Status::UnconfirmedStackup);
    SECTION("Incomplete dielectric") {
        pcb.stackup.dielectrics[0].epsilon_r.reset();
        CHECK(read().status == Status::IncompleteStackup);
    }
    SECTION("No reference net") {
        top.reference_net.clear();
        CHECK(read().status == Status::MissingReference);
    }
    SECTION("No copper thickness on the reference plane") {
        pcb.stackup.copper_layers[1].thickness_um.reset();
        CHECK(read().status == Status::MissingReference);
    }
    SECTION("An outline or an island is insufficient") {
        auto& zone = pcb.zones.front();
        zone.outline_um = zone.filled_polygons.front().pts_um;
        zone.filled_polygons.front().is_island = true;
        CHECK(read().status == Status::MissingReference);
        zone.filled_polygons.clear();
        CHECK(read().status == Status::MissingReference);
    }
    SECTION("A stripline needs both planes") {
        top.name = "In1.Cu";
        CHECK(read().status == Status::MissingReference);
        plane("F.Cu");
        CHECK(read().status == Status::Pass);
    }
    SECTION("A narrow slot between the endpoints interrupts the plane") {
        auto& ring = pcb.zones[0].filled_polygons[0].pts_um;
        ring.insert(ring.begin() + 1, {{1831, -1000}, {1831, 200}, {1832, 200}, {1832, -1000}});
        CHECK(read().status == Status::PlaneGap);
        top.start_um.y = top.end_um.y = 2000;
        CHECK(read().status == Status::Pass);
    }
}

TEST_CASE_METHOD(Fixture, "The preview cannot override width or clearance floors", "[layer_impedance]") {
    SECTION("Fabrication width") { config.escalation.overrides.min_track_width_um = 900; }
    SECTION("Safety width") { safety.min_width_um = 900; }
    SECTION("Board width") { project.board_rules.min_track_width_um = 900; }
    SECTION("Safety clearance") { pair(); safety.min_clearance_um = 160; }
    SECTION("Electrical class clearance") { pair(); classes["D-"].clearance_um = 160; }
    SECTION("Fab clearance") { pair(); config.escalation.overrides.min_clearance_um = 160; }
    SECTION("Board clearance") { pair(); project.board_rules.min_clearance_um = 160; }
    SECTION("Explicit clearance below the board minimum") { classes["D+"].clearance_um = 50; }
    SECTION("Local width limit on only one side of the pair") {
        pair();
        auto& area = config.extra_rule_areas.emplace_back();
        area.name = "side";
        area.layers = {"F.Cu"};
        area.outline_um = {{-100, 50}, {4100, 50}, {4100, 500}, {-100, 500}};
        config.raw_dru_text = R"dru((version 1)
            (rule "side width" (condition "A.insideArea('side')")
                (constraint track_width (min 0.9mm))))dru";
    }
    SECTION("Invalid floor") { safety.min_width_um = std::numeric_limits<double>::quiet_NaN(); }
    SECTION("Layer gap") {
        pair();
        auto& limit = project.layer_constraints.emplace_back();
        limit.layer_pattern = "F.Cu";
        limit.net_pattern = "D-";
        limit.min_gap_um = 160;
    }
    SECTION("Custom width") {
        auto& rule = project.custom_rules.emplace_back();
        rule.name = "minimum width";
        auto& bound = rule.constraints.emplace_back();
        bound.kind = "track_width";
        bound.min_um = 900;
    }
    CHECK(read().status == Status::RuleConflict);
    Rules rules;
    CHECK_FALSE(rules.apply(context(), group, {top}));
    CHECK(rules.entries().empty());
}

TEST_CASE_METHOD(Fixture, "Old copper uses its own geometry and reference span", "[layer_impedance]") {
    const auto r = read();
    REQUIRE(r.status == Status::Pass);
    trace("good", "D+", r.width_um, 0);
    trace("narrow", "D-", 175, 1000);
    trace("ignored", "Spare", 175, 1000);
    trace("slot", "D+", r.width_um, 2500);
    auto& ring = pcb.zones[0].filled_polygons[0].pts_um;
    ring.insert(ring.end() - 1, {{2111, 5000}, {2111, 2000}, {2110, 2000}, {2110, 5000}});
    auto& arc = pcb.arcs.emplace_back();
    static_cast<KiCadSegment&>(arc) = pcb.segments.front();
    arc.uuid = "arc";
    arc.mid_um = {2000, 300};
    const auto p = preview(context(), group, top);
    REQUIRE(p.cursor.status == Status::Pass);
    REQUIRE(p.deviations.size() == 2);
    CHECK(p.deviations[0].uuid == "narrow");
    CHECK(p.deviations[0].measured.status == Status::OutsideTolerance);
    CHECK(p.deviations[0].measured.ohms > 51);
    CHECK(p.deviations[1].uuid == "slot");
    CHECK(p.deviations[1].measured.status == Status::PlaneGap);
    CHECK_FALSE(p.deviations[1].measured.ohms);
}

TEST_CASE_METHOD(Fixture, "A stricter member does not mark another net's existing trace", "[layer_impedance]") {
    const auto r = read();
    REQUIRE(r.status == Status::Pass);
    trace("good", "D+", r.width_um, 0);
    trace("too-thin", "D-", r.width_um, 1000);
    auto& limit = project.layer_constraints.emplace_back();
    limit.layer_pattern = "F.Cu";
    limit.net_pattern = "D-";
    limit.min_width_um = 900;
    const auto p = preview(context(), group, top);
    CHECK(p.cursor.status == Status::RuleConflict);
    REQUIRE(p.deviations.size() == 1);
    CHECK(p.deviations[0].uuid == "too-thin");
}

TEST_CASE_METHOD(Fixture, "A slot late in an arc or under an isolated pair leg takes priority", "[layer_impedance]") {
    pair();
    trace("isolated", "D+", 200, 0);
    auto& arc = pcb.arcs.emplace_back();
    static_cast<KiCadSegment&>(arc) = pcb.segments.front();
    arc.uuid = "bend";
    arc.mid_um = {2000, 300};
    auto& ring = pcb.zones[0].filled_polygons[0].pts_um;
    ring.insert(ring.begin() + 1, {{3500, -1000}, {3500, 500}, {3510, 500}, {3510, -1000}});
    const auto p = preview(context(), group, top);
    REQUIRE(p.deviations.size() == 2);
    CHECK(p.deviations[0].measured.status == Status::PlaneGap);
    CHECK(p.deviations[1].measured.status == Status::PlaneGap);
}

TEST_CASE_METHOD(Fixture, "Old pairs use the measured gap and require a mate", "[layer_impedance]") {
    pair();
    const auto r = read();
    REQUIRE(r.status == Status::Pass);
    trace("positive", "D+", r.width_um, 0);
    auto p = preview(context(), group, top);
    REQUIRE(p.deviations.size() == 1);
    CHECK(p.deviations[0].measured.status == Status::UnknownCoupling);
    trace("negative", "D-", r.width_um, r.width_um + 150);
    CHECK(preview(context(), group, top).deviations.empty());
    auto& mate = pcb.segments.back();
    mate.start_um.y = mate.end_um.y = r.width_um + 600;
    p = preview(context(), group, top);
    REQUIRE(p.deviations.size() == 2);
    CHECK(p.deviations[0].measured.gap_um == 600);
    CHECK(p.deviations[0].measured.status == Status::OutsideTolerance);
}

TEST_CASE_METHOD(Fixture, "One edit and Undo affect only approved nets and layers", "[layer_impedance]") {
    Rules rules;
    CHECK_FALSE(rules.undo());
    REQUIRE(rules.apply(context(), {"Slow", {"Other"}}, {top}));
    REQUIRE(rules.apply(context(), {"Fast", {"Spare", "D+"}}, {top}));
    const auto before = rules.entries();
    pair();
    const auto c = context();
    REQUIRE(rules.apply(c, group, {top, bottom}));
    const auto after = rules.entries();
    REQUIRE(after.size() == 6);
    CHECK(after.at({"Other", "F.Cu"}) == before.at({"Other", "F.Cu"}));
    CHECK(after.at({"Spare", "F.Cu"}) == before.at({"Spare", "F.Cu"}));
    CHECK(after.at({"D+", "F.Cu"}).target == top.target);
    CHECK(after.at({"D-", "B.Cu"}).target == bottom.target);
    CHECK_FALSE(rules.apply(c, group, {top, top}));
    CHECK_FALSE(rules.apply(c, group, {}));
    CHECK_FALSE(rules.apply(c, {"Fast", {"Other"}}, {bottom}));
    bottom.target.ohms = 55;
    pcb.zones.front().filled_polygons.clear();
    CHECK_FALSE(rules.apply(c, group, {bottom, top}));
    CHECK(rules.entries() == after);
    REQUIRE(rules.undo());
    CHECK(rules.entries() == before);
    CHECK_FALSE(rules.undo());
}
}  // namespace
