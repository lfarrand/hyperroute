// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/test_program_gen.hpp"

#include "kr/kicad_pcb.hpp"
#include "strict_json.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <stdexcept>

namespace {
using namespace kr;
using Generator = ElectricalTestProgramGenerator;
using Catch::Matchers::WithinRel;

KiCadPcb coupon(const std::string& items, int count = 4) {
    std::string text = R"((kicad_pcb (version 20260206) (generator "test")
        (layers (0 "F.Cu" signal) (2 "B.Cu" signal)) (net 0 "")
        (gr_rect (start 0 0) (end 100 60) (layer "Edge.Cuts") (width 0.1)))";
    const std::string names[] = {"A", "B", "C", "D", "VDD", "GND"};
    for (int i = 0; i < count; ++i) text += "(net " + std::to_string(i + 1) + " " + names[i] + ")";
    return read_kicad_pcb(text + items + ")");
}

std::string point(int id, int net, double x, std::string face = "B", double size = 1) {
    return "(footprint Test (layer " + face + ".Cu) (at " + std::to_string(x) +
           " 5) (property Reference TP" + std::to_string(id) + ") (pad 1 smd circle (at 0 0) (size " +
           std::to_string(size) + " " + std::to_string(size) + ") (layers " + face + ".Cu " + face +
           ".Mask) (net " + std::to_string(net) + ")))";
}

std::string part(const std::string& ref, const std::string& value, int a, int b, std::string extra = {}) {
    return "(footprint Passive (layer F.Cu) (at 10 20) (property Reference " + ref + ") (property Value \"" +
           value + "\") " + extra + " (pad 1 smd rect (at 0 0) (size 1 1) (layers F.Cu F.Mask) (net " +
           std::to_string(a) + ")) (pad 2 smd rect (at 3 0) (size 1 1) (layers F.Cu F.Mask) (net " +
           std::to_string(b) + ")))";
}

std::string points(int count) {
    std::string text;
    for (int i = 1; i <= count; ++i) text += point(i, i, i * 5);
    return text;
}

const ElectricalTestStep& step(const ElectricalTestProgram& plan, const std::string& op,
                               const std::string& ref = {}) {
    const auto it = std::find_if(plan.steps.begin(), plan.steps.end(), [&](const auto& s) {
        return s.operation == op && (ref.empty() || s.references.at(0) == ref);
    });
    REQUIRE(it != plan.steps.end());
    return *it;
}

const TestContact& site(const ElectricalTestProgram& plan, const std::string& id, std::string side = "B.Cu") {
    const auto it = std::find_if(plan.contacts.begin(), plan.contacts.end(), [&](const auto& t) {
        return t.site == id && t.side == side;
    });
    REQUIRE(it != plan.contacts.end());
    return *it;
}

TEST_CASE("Fixed pins maximise net access before adding spare pins", "[test_program_gen]") {
    const auto board = coupon(point(1, 1, 5) + point(2, 2, 6) + point(3, 1, 7.27) +
                              point(4, 3, 9.18) + point(5, 4, 16) + point(6, 1, 20, "F"));
    const auto plan = Generator::generate(board);
    CHECK_FALSE(plan.dual_sided);
    CHECK(site(plan, "TP1.1").rejection == "pitch_or_duplicate");
    CHECK(site(plan, "TP3.1").pin > 0);
    CHECK(site(plan, "TP6.1", "F.Cu").rejection == "other_face");
    CHECK(plan.fixture_pins == 4);
    CHECK(plan.pins_50_mil == 2);
    CHECK(plan.pins_75_mil == 1);
    CHECK(plan.pins_100_mil == 1);
    CHECK(plan.nodal_pct == 100);
    TestProgramProfile wide;
    wide.pitch_um = 1910;
    CHECK(Generator::generate(board, wide).dual_sided);
    const auto top = Generator::generate(coupon(point(1, 1, 4, "F"), 1));
    CHECK_FALSE(top.dual_sided);
    CHECK(top.fixture_pins == 1);
}

TEST_CASE("Access uses effective masks, face, pullback, tip and cone", "[test_program_gen]") {
    const auto pcb = coupon(point(1, 1, 0.99) + point(2, 2, 4, "B", 0.4) + point(3, 3, 8, "F") +
        point(4, 4, 11.5, "F") + point(5, 2, 30) + R"(
        (footprint IC (at 10 5) (layer F.Cu) (property Reference U1) (property MPN chip)
          (fp_rect (start -1 -1) (end 1 1) (layer F.Fab)))
        (footprint J (at 20 10) (layer F.Cu) (property Reference J1)
          (pad 1 thru_hole circle (at 0 0) (size 1 1) (drill 0.5) (layers *.Cu B.Mask) (net 1))
          (pad 2 smd rect (at 3 0) (size 1 1) (layers B.Cu B.Mask) (net 2))
          (pad 3 smd rect (at 6 0) (size 1 1) (layers B.Cu B.Mask) (solder_mask_margin -0.2) (net 2)))
        (via (at 40 10) (size 1) (drill 0.4) (layers F.Cu B.Cu) (net 3) (tenting (front yes) (back no)))
        (via (at 45 10) (size 1) (drill 0.4) (layers F.Cu B.Cu) (net 3)))");
    TestProgramProfile p;
    p.keepouts_um["B.Cu"].push_back({29000, 4000, 31000, 6000});
    auto plan = Generator::generate(pcb, p);
    CHECK(site(plan, "TP1.1").rejection == "edge");
    CHECK(site(plan, "TP2.1").rejection == "diameter");
    CHECK(site(plan, "TP4.1", "F.Cu").rejection == "shadow");
    CHECK(site(plan, "TP5.1").rejection == "keepout");
    CHECK(site(plan, "J1.1").kind == ContactKind::ThroughHole);
    CHECK(site(plan, "J1.1", "F.Cu").rejection == "masked");
    CHECK(site(plan, "J1.2").rejection == "smd_disabled");
    CHECK(site(plan, "via#0").kind == ContactKind::Via);
    CHECK(site(plan, "via#0").pin > 0);
    CHECK(site(plan, "via#1").rejection == "covered");
    CHECK(plan.nodal_pct == 50);
    p.allow_smd = true;
    p.heights.parts_mm["chip"] = 1;
    plan = Generator::generate(pcb, p);
    CHECK(site(plan, "J1.2").pin > 0);
    CHECK(site(plan, "J1.3").rejection == "diameter");
    CHECK(site(plan, "TP4.1", "F.Cu").pin > 0);
    CHECK(plan.dual_sided);
    const auto flying = Generator::generate(pcb, TestProgramProfile::flying_probe());
    CHECK(site(flying, "TP2.1").rejection.empty());
}

TEST_CASE("Guard cuts cover each shunt and use distinct heads", "[test_program_gen]") {
    const auto triangle = points(4) + part("R1", "4k7 1%", 1, 2) + part("R2", "10k", 1, 3) +
                          part("R3", "22k", 3, 2);
    auto p = TestProgramProfile::flying_probe();
    const auto three = Generator::generate(coupon(triangle), p);
    const auto& r = step(three, "resistance", "R1");
    CHECK(r.guard_nets == std::vector<std::string>{"C"});
    REQUIRE(r.connections.size() == 3);
    CHECK(r.nominal == 4700);
    CHECK(r.minimum == 4653);
    CHECK(r.maximum == 4747);
    const auto bridge = coupon(triangle + part("R4", "12k", 1, 4) + part("R5", "220", 4, 2));
    const auto four = Generator::generate(bridge, p);
    const auto& guarded = step(four, "resistance", "R1");
    CHECK(guarded.guard_nets == std::vector<std::string>{"C", "D"});
    REQUIRE(guarded.connections.size() == 4);
    for (const auto& s : four.steps) {
        std::set<std::size_t> channels;
        for (const auto& a : s.connections) {
            CHECK(channels.insert(a.channel).second);
            for (const auto& b : s.connections)
                if (a.channel != b.channel)
                    CHECK(norm(four.contacts.at(a.contact).position_um - four.contacts.at(b.contact).position_um)
                          >= p.pitch_um);
        }
    }
    p.channels = 3;
    const auto short_one = Generator::generate(bridge, p);
    CHECK(step(short_one, "resistance", "R1").reason == "unguardable_shunt");
    p.do_not_probe.insert("C");
    const auto missing = Generator::generate(coupon(triangle), p);
    CHECK(step(missing, "resistance", "R1").connections.empty());
    CHECK(missing.component_status.at("R2") == "untestable_no_access");
}

TEST_CASE("Lumped limits and coverage count individual fitted references", "[test_program_gen]") {
    const auto pcb = coupon(points(6) + part("C2", "220nF", 6, 5) +
         part("C1", "100nF", 5, 6, "(property Tolerance \"5%\")") + part("L1", "2.2uH", 1, 2) +
         part("D1", "signal", 3, 4) + part("R1", "0", 1, 2, "(dnp yes)"), 6);
    TestProgramProfile p;
    p.rails.push_back({"VDD", "GND", 50, 3.3, 5});
    p.energized_nodes.insert("VDD");
    p.diode_drop_v["D1"] = 0.55;
    p.tolerance_pct["D1"] = 20;
    const auto plan = Generator::generate(pcb, p);
    CHECK(plan.component_status.size() == 4);
    CHECK(plan.component_status.at("C2") == "lumped_parallel");
    CHECK(plan.component_status.at("D1") == "full");
    CHECK(plan.component_pct == 50);
    const auto& caps = step(plan, "capacitance");
    CHECK_THAT(caps.nominal.value(), WithinRel(320e-9, 1e-12));
    CHECK_THAT(caps.minimum.value(), WithinRel(293e-9, 1e-12));
    CHECK_THAT(caps.maximum.value(), WithinRel(347e-9, 1e-12));
    CHECK_THAT(step(plan, "inductance").nominal.value(), WithinRel(2.2e-6, 1e-12));
    CHECK(step(plan, "diode_forward").from == "D");
    CHECK(step(plan, "diode_reverse").from == "C");
    CHECK(step(plan, "diode_forward").nominal == 0.55);
    CHECK(step(plan, "pre_power").minimum == 50);
    CHECK(plan.steps.back().operation == "voltage");
    CHECK_THAT(plan.steps.back().minimum.value(), WithinRel(3.135, 1e-12));
    CHECK(Generator::generate(pcb, p).json() == plan.json());
    CHECK(Generator::generate(pcb, p).csv() == plan.csv());
    detail::JsonValue root;
    std::string error;
    const auto json = plan.json();
    REQUIRE(detail::StrictJsonParser(json).parse(root, error));
    CHECK(root.obj_val.at("steps").arr_val.size() == plan.steps.size());
    CHECK(plan.csv().find("capacitance") != std::string::npos);
    p.do_not_probe.insert("GND");
    const auto blocked = Generator::generate(pcb, p);
    CHECK(blocked.steps.back().reason == "pre_power_incomplete");
    CHECK(Generator::replay(blocked, {}).power_blocked);
    p.energized_nodes.insert("A");
    CHECK_THROWS_AS(Generator::generate(pcb, p), std::invalid_argument);
}

TEST_CASE("Passive coupon replay and a removed pin retain unscheduled pairs", "[test_program_gen]") {
    const auto pcb = coupon(points(6) + point(7, 1, 34) + point(8, 1, 38) + part("R1", "1k", 1, 2), 6);
    TestProgramProfile p;
    p.continuity_pairs.emplace_back("TP7.1", "TP8.1");
    p.isolation_pairs.emplace_back("A", "B");
    p.rails.push_back({"VDD", "GND", 20, 5, 5});
    const auto plan = Generator::generate(pcb, p);
    const auto clean = Generator::replay(plan, {});
    CHECK(clean.opens.empty());
    CHECK(clean.shorts.empty());
    CHECK_FALSE(clean.power_blocked);
    CHECK(clean.unscheduled.empty());
    const auto replay = Generator::replay(plan, {{"TP7.1"}, {{"B", "A"}}});
    REQUIRE(replay.opens.size() == 2);
    REQUIRE(replay.shorts.size() == 1);
    CHECK(plan.steps[replay.shorts.front()].operation == "isolation");
    CHECK(replay.power_blocked);
    REQUIRE(replay.unscheduled.size() == 1);
    CHECK(plan.steps[replay.unscheduled.front()].operation == "voltage");
    const auto lifted = Generator::replay(plan, {{"TP5.1"}, {}});
    CHECK(lifted.power_blocked);
    CHECK(lifted.unscheduled.size() == 2);
    p.unavailable_sites.insert("TP7.1");
    const auto changed = Generator::generate(pcb, p);
    CHECK(changed.fixture_pins + 1 == plan.fixture_pins);
    const auto missing = Generator::replay(changed, {});
    REQUIRE(missing.unscheduled.size() == 2);
    CHECK(missing.power_blocked);
    const auto& s = changed.steps[missing.unscheduled.front()];
    CHECK(s.from_site == "TP7.1");
    CHECK(s.to_site == "TP8.1");
    CHECK(s.reason == "fixture_change");
    CHECK(s.connections.empty());
    CHECK(changed.csv().find("fixture_change") != std::string::npos);
}

TEST_CASE("Flying heads can move between pairs but cannot collide", "[test_program_gen]") {
    auto p = TestProgramProfile::flying_probe();
    const auto close = coupon(point(1, 1, 5, "B", 0.4) + point(2, 2, 5.55, "B", 0.4), 2);
    const auto fail = Generator::generate(close, p);
    CHECK(fail.nodal_pct == 100);
    CHECK(fail.fixture_pins == 0);
    CHECK(step(fail, "isolation").reason == "fixture_change");
    const auto spare = coupon(point(1, 1, 5, "B", 0.4) + point(2, 2, 5.55, "B", 0.4) +
                              point(3, 1, 9), 2);
    const auto plan = Generator::generate(spare, p);
    const auto& s = step(plan, "isolation");
    REQUIRE(s.connections.size() == 2);
    CHECK(plan.contacts.at(s.connections[0].contact).site == "TP3.1");
    p.channels = 1;
    const auto limited = Generator::generate(spare, p);
    CHECK(step(limited, "isolation").reason == "insufficient_channels");
}

TEST_CASE("Same-layer copper adjacency includes routed spans and excludes distant nets", "[test_program_gen]") {
    auto pcb = coupon(points(6) + R"(
        (segment (start 10 30) (end 30 30) (width 0.2) (layer F.Cu) (net 1))
        (segment (start 10 30.7) (end 30 30.7) (width 0.2) (layer F.Cu) (net 2))
        (segment (start 10 30) (end 30 30) (width 0.2) (layer B.Cu) (net 3))
        (arc (start 40 30) (mid 41 31) (end 42 30) (width 0.2) (layer F.Cu) (net 4)))", 6);
    auto& fill = pcb.zones.emplace_back().filled_polygons.emplace_back();
    fill.net_name = "C";
    fill.layer = "F.Cu";
    fill.pts_um = {{40000, 31300}, {42000, 31300}, {41000, 32600}};
    const auto plan = Generator::generate(pcb);
    std::set<TestNetPair> pairs;
    for (const auto& s : plan.steps)
        if (s.operation == "isolation") pairs.emplace(s.from, s.to);
    CHECK(pairs.contains({"A", "B"}));
    CHECK(pairs.contains({"C", "D"}));
    CHECK(pairs.contains({"GND", "VDD"}));
    CHECK(pairs == std::set<TestNetPair>{{"A", "B"}, {"C", "D"}, {"GND", "VDD"}});
}

TEST_CASE("Guard paths can route around a missing intermediate contact", "[test_program_gen]") {
    const auto pcb = coupon(points(4) + part("R1", "100", 1, 2) + part("R2", "300", 2, 1) +
                            part("R3", "1k", 1, 3) + part("R4", "1k", 3, 4) + part("R5", "1k", 4, 2));
    TestProgramProfile p;
    p.do_not_probe.insert("C");
    const auto plan = Generator::generate(pcb, p);
    const auto& s = step(plan, "resistance", "R1");
    CHECK(s.guard_nets == std::vector<std::string>{"D"});
    CHECK_THAT(s.nominal.value(), WithinRel(75.0, 1e-12));
    CHECK_THAT(s.minimum.value(), WithinRel(71.25, 1e-12));
    CHECK_THAT(s.maximum.value(), WithinRel(78.75, 1e-12));
    const auto mixed = Generator::generate(coupon(points(4) + part("C1", "1uF", 1, 2) +
         part("R1", "1k", 1, 2) + part("L1", "unknown", 3, 4)));
    CHECK(mixed.component_status.at("R1") == "unguardable_parallel");
    CHECK(mixed.component_status.at("L1") == "unknown_value");
    CHECK(mixed.component_pct == 0);
}

TEST_CASE("Invalid profile and unknown power or contact names fail closed", "[test_program_gen]") {
    const auto board = coupon(points(2), 2);
    TestProgramProfile p;
    p.rails.push_back({"Unknown", "B", 100, 1, 5});
    CHECK_THROWS_AS(Generator::generate(board, p), std::invalid_argument);
    p = {};
    p.pitch_um = 0;
    CHECK_THROWS_AS(Generator::generate(board, p), std::invalid_argument);
    p = {};
    p.cone_half_angle_deg = 90;
    CHECK_THROWS_AS(Generator::generate(board, p), std::invalid_argument);
    p = {};
    p.keepouts_um["bad"].push_back({0, 0, 1, 1});
    CHECK_THROWS_AS(Generator::generate(board, p), std::invalid_argument);
    p = {};
    p.isolation_pairs.emplace_back("A", "missing");
    CHECK_THROWS_AS(Generator::generate(board, p), std::invalid_argument);
    p = {};
    p.continuity_pairs.emplace_back("TP1.1", "TP2.1");
    CHECK_THROWS_AS(Generator::generate(board, p), std::invalid_argument);
    p = {};
    p.tolerance_pct["R1"] = -1;
    CHECK_THROWS_AS(Generator::generate(board, p), std::invalid_argument);
    p = {};
    p.diode_drop_v["D1"] = 0;
    CHECK_THROWS_AS(Generator::generate(board, p), std::invalid_argument);
    CHECK_THROWS_AS(Generator::generate(coupon(part("R1", "1k 100%", 1, 2))), std::invalid_argument);
}

TEST_CASE("Diode polarity needs a known pin convention", "[test_program_gen]") {
    auto pcb = coupon(points(2) + part("D1", "signal", 1, 2), 2);
    auto& pads = pcb.footprints.back().pads;
    pads[0].pin_function = "A";
    pads[1].pin_function = "K";
    const auto known = Generator::generate(pcb);
    CHECK(step(known, "diode_forward").from == "A");
    CHECK(step(known, "diode_forward").nominal == 0.7);
    pads[1].pin_function = "A";
    const auto ambiguous = Generator::generate(pcb);
    CHECK(step(ambiguous, "diode_forward").reason == "unknown_polarity");
    CHECK(ambiguous.component_pct == 0);
}

TEST_CASE("Native board program is reproducible on both fixture types", "[test_program_gen]") {
    const auto pcb = read_kicad_pcb_file(std::string(KR_SOURCE_DIR) + "/bench/corpus/krt/cap_chain.kicad_pcb");
    for (auto p : {TestProgramProfile{}, TestProgramProfile::flying_probe()}) {
        p.isolation_pairs.emplace_back("DPA_P", "DPA_N");
        const auto program = Generator::generate(pcb, p);
        CHECK(program.nets == 4);
        CHECK(program.nodal_pct == 100);
        CHECK(step(program, "isolation").connections.size() == 2);
        CHECK(program.json() == Generator::generate(pcb, p).json());
        CHECK(program.csv() == Generator::generate(pcb, p).csv());
    }
}

}  // namespace
