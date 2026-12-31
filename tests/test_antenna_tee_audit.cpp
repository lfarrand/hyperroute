// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/antenna_tee_audit.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>

#include "kr/finding_order.hpp"

namespace {
using namespace kr;
using Catch::Approx;

bool has(const auto& result, const std::string& code) {
    return std::find(result.issues.begin(), result.issues.end(), code) != result.issues.end();
}

KiCadSegment track(std::string id, Vec2 a, Vec2 b) {
    KiCadSegment s;
    s.uuid = id;
    s.layer = "F.Cu";
    s.net_name = "RF";
    s.start_um = a;
    s.end_um = b;
    s.width_um = 373;
    return s;
}

void pad(KiCadPcb& pcb, std::string ref, std::string pin, Vec2 p, std::string net = "RF") {
    if (pcb.footprints.empty() || pcb.footprints.back().reference != ref)
        pcb.footprints.emplace_back().reference = ref;
    auto& contact = pcb.footprints.back().pads.emplace_back();
    contact.footprint_ref = ref;
    contact.pad_number = pin;
    contact.uuid = ref + "-" + pin;
    contact.position_um = p;
    contact.copper_layers = {"F.Cu"};
    contact.net_name = net;
}

KiCadPcb board() {
    KiCadPcb pcb;
    pcb.segments = {track("main", {-5500, 0}, {7500, 0}), track("stub", {0, 0}, {0, 4000}),
                    track("end", {0, 6000}, {0, 4000})};
    pad(pcb, "J1", "1", {0, 6000});
    return pcb;
}

TEST_CASE("Note 32 measures the branch from the tee to the external pad", "[antenna_tee]") {
    auto pcb = board();
    // Model the pad as a 0.26 pF shunt at 2.45 GHz. Use the input impedance
    // through 6 mm of line and a 1.4 mm open end correction from Note 32.
    AntennaLoad load{"J1-1", 3.23, 1400, .05, 5.5, 5.8, 50, 50, {41.39, -2.96}, .973};
    auto tees = audit_antenna_tees(pcb, "RF", {load});
    REQUIRE(tees.size() == 1);
    CHECK(tees.front().degree == 3);
    CHECK(tees.front().stub_um == 6000);
    const auto& r = tees.front().feed;
    REQUIRE(r.status == "fail");
    CHECK(has(r, "rf.unswitched_antenna_tee"));
    CHECK(has(r, "rf.open_stub_band_notch"));
    CHECK(r.external_power == Approx(.456).margin(.003));
    CHECK(r.antenna_power == Approx(.39).margin(.003));
    CHECK(r.reflected_power == Approx(.141).margin(.003));
    CHECK(r.reflected_power == Approx(std::norm(r.gamma)));
    CHECK(r.notch_ghz == Approx(5.63).margin(.01));
    REQUIRE_FALSE(r.unplugged_power.empty());
    CHECK(r.unplugged_power.front().second == Approx(.005).margin(.001));
    CHECK(std::any_of(r.unplugged_power.begin(), r.unplugged_power.end(), [&](auto point) {
        return point.first == r.notch_ghz && point.second < .001;
    }));
    std::reverse(pcb.segments.begin(), pcb.segments.end());
    for (auto& s : pcb.segments) std::swap(s.start_um, s.end_um);
    auto repeat = audit_antenna_tees(pcb, "RF", {load}).at(0).feed;
    CHECK(repeat.gamma == r.gamma);
    CHECK(repeat.unplugged_power == r.unplugged_power);
    load.high_ghz = 2.5;
    load.low_ghz = 2.4;
    load.connected_ohm = 50;
    load.connected_efficiency = 1;
    auto ideal = audit_antenna_tees(pcb, "RF", {load}).at(0).feed;
    CHECK_FALSE(has(ideal, "rf.open_stub_band_notch"));
    CHECK(ideal.gamma.real() == Approx(-1. / 3));
    CHECK(ideal.external_power == Approx(4. / 9));
    CHECK(ideal.antenna_power == Approx(4. / 9));
    load.effective_er = 0;
    auto unknown = audit_antenna_tees(pcb, "RF", {load}).at(0).feed;
    CHECK(unknown.status == "unassessed");
    CHECK(has(unknown, "rf.unswitched_antenna_tee"));
    CHECK_THROWS_AS(audit_antenna_tees(pcb, "RF", {load, load}), std::invalid_argument);
}

TEST_CASE("Only a selector at this junction excludes the tee", "[antenna_tee]") {
    auto pcb = board();
    pcb.segments.push_back(track("second", {3000, 0}, {3000, -2000}));
    pcb.segments.push_back(pcb.segments[1]);
    pad(pcb, "R1", "1", {0, 0});
    auto& part = pcb.footprints.back();
    part.value = "0R";
    CHECK(audit_antenna_tees(pcb, "OTHER").empty());
    CHECK(audit_antenna_tees(pcb, "RF", {}, {{"R1-1", RfSelector::DnpLink}}).size() == 2);
    part.dnp = true;
    part.value = "47R";
    CHECK(audit_antenna_tees(pcb, "RF", {}, {{"R1-1", RfSelector::DnpLink}}).size() == 2);
    CHECK(audit_antenna_tees(pcb, "RF", {}, {{"R1-1", RfSelector::Switch}}).size() == 2);
    part.value = "0R";
    for (auto kind : {RfSelector::DnpLink, RfSelector::Switch, RfSelector::Diplexer}) {
        part.dnp = kind == RfSelector::DnpLink;
        const auto tees = audit_antenna_tees(pcb, "RF", {{"J1-1", 3.23, 1400, .05, 5, 6}}, {{"R1-1", kind}});
        REQUIRE(tees.size() == 1);
        CHECK(tees[0].position_um.x == 3000);
        CHECK(tees[0].degree == 3);
    }
    CHECK_THROWS_AS(audit_antenna_tees(pcb, ""), std::invalid_argument);
    CHECK_THROWS_AS(audit_antenna_tees(pcb, "RF", {}, {{"missing", RfSelector::Switch}}), std::invalid_argument);
    CHECK_THROWS_AS(audit_antenna_tees(pcb, "RF", {{"R1-1", 3, 0, 0, 1, 2}}), std::invalid_argument);
    part.pads[0].position_um.x = 100;
    CHECK_THROWS_AS(audit_antenna_tees(pcb, "RF", {}, {{"R1-1", RfSelector::Switch}}), std::invalid_argument);
}

TEST_CASE("A crossing joins the tracks only on the same layer or at a via", "[antenna_tee]") {
    auto pcb = board();
    pcb.segments.resize(2);
    pcb.segments[1].start_um.y = -4000;
    CHECK(audit_antenna_tees(pcb, "RF").at(0).degree == 4);
    pcb.segments[1].layer = "B.Cu";
    CHECK(audit_antenna_tees(pcb, "RF").empty());
    auto& via = pcb.vias.emplace_back();
    via.start_layer = "F.Cu";
    via.span_layers = {"F.Cu", "B.Cu"};
    via.net_name = "OTHER";
    CHECK(audit_antenna_tees(pcb, "RF").empty());
    via.net_name = "RF";
    CHECK(audit_antenna_tees(pcb, "RF").at(0).degree == 4);
    via.span_layers = {"F.Cu", "In1.Cu"};
    auto& lower = pcb.vias.emplace_back();
    lower.net_name = "RF";
    lower.start_layer = "In1.Cu";
    lower.span_layers = {"In1.Cu", "B.Cu"};
    auto stacked = audit_antenna_tees(pcb, "RF");
    REQUIRE(stacked.size() == 1);
    CHECK(stacked[0].degree == 4);
    std::reverse(pcb.vias.begin(), pcb.vias.end());
    CHECK(audit_antenna_tees(pcb, "RF").at(0).layer == stacked[0].layer);
    pcb.segments.resize(1);
    auto& arc = pcb.arcs.emplace_back();
    static_cast<KiCadSegment&>(arc) = track("bend", {0, 0}, {1000, 1000});
    arc.mid_um = {300, 700};
    CHECK(audit_antenna_tees(pcb, "RF").at(0).degree == 3);
    arc.net_name = "OTHER";
    CHECK(audit_antenna_tees(pcb, "RF").empty());
}

TEST_CASE("The MHF-SW23 spring must stay on the radio net", "[antenna_tee]") {
    auto pcb = read_kicad_pcb(R"(
(kicad_pcb (version 20240108) (generator "antenna")
 (layers (0 "F.Cu" signal) (31 "B.Cu" signal))
 (net 0 "") (net 1 "RF") (net 2 "ANT")
 (footprint "Test:MHF-SW23" (layer "F.Cu") (at 4 5) (property "Reference" "J2")
   (pad "COM" smd rect (at 0 0) (size 0.4 0.4) (layers "F.Cu") (net 1 "RF"))
   (pad "NC" smd rect (at 2 0) (size 0.4 0.4) (layers "F.Cu") (net 2 "ANT"))))
)");
    const CoaxSwitch sw{"J2", "COM", "NC", "RF", "ANT"};
    CHECK(audit_coax_switch(pcb, sw).status == "pass");
    auto& pads = pcb.footprints[0].pads;
    std::swap(pads[0].net_name, pads[1].net_name);
    CHECK(has(audit_coax_switch(pcb, sw), "rf.switch_connector_reversed"));
    pads[1].net_name = "GND";
    CHECK(audit_coax_switch(pcb, sw).status == "unassessed");
    pads.pop_back();
    CHECK(audit_coax_switch(pcb, sw).status == "unassessed");
}

TEST_CASE("Note 25 compares six stackup loss samples with the U.FL fit", "[antenna_tee]") {
    // Use the published total loss in dB/cm. The last band extends the
    // fit for this calculation only. Check the 3 GHz limit separately.
    for (auto [ghz, alpha, cm] : std::vector<std::array<double, 3>>{
             {.915, .054, 4.1}, {2.45, .116, 2.8}, {5.5, .223, 2.0},
             {.915, .030, 13.3}, {2.45, .075, 5.4}, {5.5, .161, 3.1}}) {
        CAPTURE(ghz, alpha);
        JumperComparison input{ghz, 15, alpha, .153, .0195, .9, 5.5, false, false, false};
        auto r = compare_jumper(input);
        REQUIRE(r.crossover_cm);
        CHECK(*r.crossover_cm == Approx(cm).epsilon(.05));
        CHECK(has(r, "rf.feedline_exceeds_coax_breakeven"));
        input.trace_db_cm = .0195 * std::sqrt(ghz);
        CHECK_FALSE(compare_jumper(input).crossover_cm);
        input.trace_db_cm *= .5;
        CHECK_FALSE(compare_jumper(input).crossover_cm);
    }
}

TEST_CASE("Feed loss uses each track width and the actual stackup", "[antenna_tee]") {
    StackupModel model;
    model.library.materials["FR4"] = {7628, 55, 4.4, .018, 1e9};
    auto& foils = model.regions["rigid"].foils;
    foils.resize(2);
    foils[0].layer = "F.Cu";
    foils[0].below.push_back({"FR4", PlyKind::Core, 210.4});
    foils[1].layer = "B.Cu";
    foils[1].reference_plane = true;
    for (auto& f : foils) f.thickness_um = 35;
    const ImpedanceSynthesizer solver(model);
    StackupTrace section{"rigid", "F.Cu", LineGeometry::Microstrip, 2.45e9, 373};
    CoaxJumper cable{.153, .0195, 0, 3};
    KiCadPcb pcb;
    pcb.segments = {track("a", {0, 0}, {100000, 0}), track("b", {100000, 50000}, {100000, 0})};
    pcb.segments[1].width_um = 500;
    std::vector<RfNoiseArea> noise{{RfNoiseSource::Ddr, {50000, 180, 51000, 200}},
                                   {RfNoiseSource::Usb3, {99900, 2000, 100100, 3000}},
                                   {RfNoiseSource::Inductor, {99000, 15000, 101000, 16000}},
                                   {RfNoiseSource::Ddr, {50000, 190, 51000, 200}}};
    const std::vector<std::string> ids{"a", "b"};
    auto run = [&] { return audit_rf_feedline(pcb, ids, solver, section, cable, noise); };
    auto r = run();
    REQUIRE(r.crossover_cm);
    auto loss = [&](double width) {
        section.width_um = width;
        auto result = solver.solve(section);
        return result.conductor_db_per_m + result.dielectric_db_per_m;
    };
    double alpha = (2 * loss(373) + loss(500)) / 300;
    CHECK(*r.crossover_cm == Approx(.153 * std::sqrt(2.45) / (alpha - .0195 * std::sqrt(2.45))));
    CHECK(has(r, "rf.feedline_exceeds_coax_breakeven"));
    CHECK(has(r, "rf.near_ddr"));
    CHECK(has(r, "rf.near_usb3"));
    CHECK(has(r, "rf.near_inductor"));
    CHECK(run().crossover_cm == r.crossover_cm);
    CHECK(run().issues == r.issues);
    for (const auto& code : r.issues) CHECK(finding_group(code) == FindingGroup::Unreliable);
    section.frequency_hz = 5.5e9;
    auto outside = run();
    CHECK(outside.status == "unassessed");
    CHECK_FALSE(outside.crossover_cm);
    CHECK(has(outside, "rf.unqualified_cable_model"));
    CHECK(outside.issues.size() == 4);
    section.frequency_hz = 101e9;
    CHECK(has(run(), "rf.unqualified_cable_model"));
    cable.min_ghz = 1;
    section.frequency_hz = .915e9;
    CHECK(has(run(), "rf.unqualified_cable_model"));
    section.frequency_hz = 3e9;
    CHECK(run().crossover_cm);
    noise.erase(noise.begin(), noise.end() - 1);
    cable.cable_db_cm_sqrt_ghz = 1;
    CHECK_FALSE(run().crossover_cm);
    CHECK(run().issues.empty());
    noise.front().area_um = {};
    CHECK_THROWS_AS(run(), std::invalid_argument);
    noise.clear();
    CHECK_THROWS_AS(audit_rf_feedline(pcb, {}, solver, section, cable), std::invalid_argument);
    CHECK_THROWS_AS(audit_rf_feedline(pcb, {"a", "a"}, solver, section, cable), std::invalid_argument);
    pcb.segments[1].end_um.x = 90;
    CHECK_THROWS_AS(run(), std::invalid_argument);
    pcb.segments[1].layer = "B.Cu";
    CHECK_THROWS_AS(run(), std::invalid_argument);
}
}  // namespace
