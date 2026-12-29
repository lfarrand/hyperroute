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
}  // namespace
