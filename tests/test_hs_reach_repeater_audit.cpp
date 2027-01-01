// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/hs_reach_repeater_audit.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <limits>

namespace {
using namespace kr;
using Catch::Approx;

// The source net sorts after the receiver nets. Each span is one inch.
struct Lane {
    KiCadPcb pcb;
    XSignalSpec path;
    HsReachRules rules;
    std::string net = "Z";
    std::string layer = "F.Cu";
    double x = 0;

    Lane() {
        for (const auto* name : {"F.Cu", "B.Cu"}) {
            auto& foil = pcb.layers.emplace_back();
            foil.canonical_name = name;
            foil.is_copper = true;
            foil.copper_order = static_cast<int>(pcb.layers.size()) - 1;
        }
        path.name = "TX";
        path.start_pin = "CPU.1";
        path.end_pin = "J1:1";
        rules.usb4 = true;
        rules.rate_mbps = 20000;
        rules.launch_jitter_ps = 1;
        rules.port = {6, 6};
        rules.far_end = {9, 8};
        rules.cable = LossSpan{0, 0, 3, 2};
        rules.layers["F.Cu"] = {1, 1 / 25.4};
        rules.layers["B.Cu"] = {2, 2 / 25.4};
        pin("CPU", "1");
    }

    void pin(const std::string& ref, const std::string& number) {
        if (pcb.footprints.empty() || pcb.footprints.back().reference != ref)
            pcb.footprints.emplace_back().reference = ref;
        auto& pad = pcb.footprints.back().pads.emplace_back();
        pad.footprint_ref = ref;
        pad.pad_number = number;
        pad.net_name = net;
        pad.copper_layers = {layer};
        pad.position_um = {x, 0};
        pad.size_um = {200, 200};
        pad.pad_shape = "rect";
        pad.pad_type = "smd";
    }

    void trace(double mm = 25.4) {
        auto& track = pcb.segments.emplace_back();
        track.net_name = net;
        track.layer = layer;
        track.width_um = 100;
        track.start_um = {x, 0};
        x += 1000 * mm;
        track.end_um = {x, 0};
    }

    void part(const std::string& ref, const std::string& kind, const std::string& next, ChannelPart model) {
        path.series_components.push_back({ref, kind, "1", "2", 0});
        rules.series.push_back(std::move(model));
        pin(ref, "1");
        net = next;
        x += 1000;
        pin(ref, "2");
    }

    void repeat(const std::string& ref, const std::string& next, bool recover = true) {
        trace();
        part(ref, recover ? "retimer" : "redriver", next,
             Repeater{recover ? Repeater::Type::Retimer : Repeater::Type::Redriver,
                      {6, 6}, .5, 1, ref});
    }

    void port() {
        trace();
        pin("J1", "1");
    }

    HsReachReport run() const { return audit_hs_reach(pcb, path, rules); }
};

bool has(const HsReachReport& report, const char* code) {
    return std::ranges::find(report.channel.issues, code) != report.channel.issues.end();
}

void refused(const Lane& lane) {
    const auto report = lane.run();
    CHECK(report.channel.status == "unassessed");
    CHECK_FALSE(report.refusal.empty());
    CHECK(report.channel.eyes.empty());
}

TEST_CASE("USB4 reach follows the laminate and the receiver allocation", "[item801]") {
    for (auto [budget, fixed, slope, target] : {std::array{6., 2.1, 1.4, 70.}, std::array{14., 2.4, 1.4, 210.},
                                             std::array{26., 3., 1.4, 417.}, std::array{6., 2.1, 2.1, 45.},
                                             std::array{14., 2.1, 2.1, 145.}}) {
        const auto reach = passive_reach_mm(budget, fixed, slope).value();
        CHECK(reach == Approx(target).margin(3));
        for (double delta : {-0.1, 0.1}) {
            Lane lane;
            lane.rules.layers["F.Cu"] = {slope, 0};
            lane.rules.port.loss_db = budget;
            lane.rules.far_end.loss_db = budget + 3;
            lane.trace(reach + delta - 25.4);
            lane.part("C1", "capacitor", "A", LossSpan{0, 0, fixed, 0, false, "C1"});
            lane.port();
            const auto r = lane.run();
            CHECK(r.channel.status == (delta < 0 ? "pass" : "fail"));
            CHECK(has(r, "si.eye.port") == (delta > 0));
        }
    }
}

TEST_CASE("Each receiver checks its own clock segment", "[item801]") {
    Lane lane;
    lane.repeat("U1", "A", false);
    lane.repeat("U2", "B");
    lane.repeat("U3", "C");
    lane.port();
    const auto r = lane.run();
    REQUIRE(r.channel.status == "pass");
    REQUIRE(r.channel.eyes.size() == 5);
    CHECK(r.locations == std::vector<HsEyeLocation>{{"CPU.1", "U1"}, {"CPU.1", "U2"},
                                                   {"U2", "U3"}, {"U3", "J1:1"}, {"U3", "far_end"}});
    CHECK(r.channel.eyes[0].jitter_ps == Approx(2));
    CHECK(r.channel.eyes[1].jitter_ps == Approx(3.5));
    CHECK(r.channel.eyes[1].loss_db == Approx(1));
    CHECK(r.channel.eyes[2].jitter_ps == Approx(1.5));
    CHECK(r.channel.eyes[3].jitter_ps == Approx(1.5));
    CHECK(r.channel.eyes[4].jitter_ps == Approx(3.5));

    std::get<Repeater>(lane.rules.series[1]).input.jitter_ps = 3;
    const auto failed = lane.run();
    REQUIRE(failed.channel.status == "fail");
    REQUIRE(failed.channel.eyes.size() == 5);
    CHECK(has(failed, "si.eye.retimer_input"));
    CHECK(failed.channel.eyes[1].jitter_margin_ps == Approx(-.5));
    CHECK(failed.channel.eyes[2].jitter_ps == Approx(1.5));
    CHECK_FALSE(has(failed, "si.eye.port"));
    std::get<Repeater>(lane.rules.series[0]).input.loss_db = .5;
    CHECK(has(lane.run(), "si.eye.redriver_input"));
}

TEST_CASE("USB4 checks the last active device and the retimer count", "[item801]") {
    Lane lane;
    SECTION("A single redriver cannot drive the port") {
        lane.repeat("U1", "A", false);
        lane.port();
        CHECK(has(lane.run(), "si.usb4_redriver_last_before_port"));
    }
    SECTION("A passive device after a redriver cannot make it legal") {
        lane.repeat("U1", "A", false);
        lane.trace();
        lane.part("R1", "resistor", "B", LossSpan{0, 0, .1, 0, false, "R1"});
        lane.port();
        CHECK(has(lane.run(), "si.usb4_redriver_last_before_port"));
    }
    SECTION("A third recovered clock exceeds the USB4 limit") {
        lane.repeat("U1", "A");
        lane.repeat("U2", "B");
        lane.repeat("U3", "C");
        lane.port();
        CHECK(has(lane.run(), "si.usb4_retimer_limit"));
    }
    lane.rules.usb4 = false;
    CHECK(lane.run().channel.status == "pass");
}

TEST_CASE("The via and the layer change belong to the retimer input", "[item801]") {
    Lane lane;
    lane.trace(12.7);
    auto& via = lane.pcb.vias.emplace_back();
    via.position_um = {lane.x, 0};
    via.net_name = lane.net;
    via.span_layers = {"F.Cu", "B.Cu"};
    lane.layer = "B.Cu";
    lane.trace(12.7);
    lane.part("U1", "retimer", "A", Repeater{Repeater::Type::Retimer, {2, 3}, .1, 0, "U1"});
    lane.port();
    refused(lane);
    lane.rules.via_loss_db = .6;
    lane.rules.via_jitter_ps = .75;
    lane.rules.far_end.loss_db = 4;
    const auto r = lane.run();
    REQUIRE(r.channel.eyes.size() == 3);
    CHECK(r.channel.eyes[0].loss_db == Approx(2.1));
    CHECK(r.channel.eyes[0].jitter_ps == Approx(3.25));
    CHECK(r.channel.eyes[1].loss_db == Approx(2));
    CHECK(r.channel.eyes[1].jitter_ps == Approx(2.1));
    CHECK(has(r, "si.eye.retimer_input"));
    CHECK_FALSE(has(r, "si.eye.port"));
    CHECK(has(r, "si.eye.far_end"));
    lane.rules.layers.erase("B.Cu");
    refused(lane);
}

TEST_CASE("USB 2.0 needs junction capacitance at the operating voltage of each load", "[item801]") {
    Lane lane;
    lane.rules.usb4 = false;
    lane.rules.rate_mbps = 480;
    lane.trace();
    lane.pin("D1", "1");
    lane.port();
    refused(lane);
    auto& clamp = lane.rules.data_clamps["D1-1"];
    clamp = {1, .5, {}};
    refused(lane);
    clamp.cj_v_pf = {{0, .18}};
    refused(lane);
    clamp.cj_v_pf = {{1, 2364}}; // SMBJ5.0A
    CHECK(has(lane.run(), "si.esd_capacitance"));
    clamp.cj_v_pf = {{0, .20}, {2, .16}}; // TPD1E01B04
    const auto r = lane.run();
    REQUIRE(r.channel.status == "pass");
    REQUIRE(r.data_pins == std::vector<std::string>{"D1-1"});
    CHECK(r.channel.capacitances_pf.at(0) == Approx(.18));
    lane.pcb.footprints[1].dnp = true;
    refused(lane);
    lane.rules.data_clamps.clear();
    CHECK(lane.run().channel.status == "pass");
}

TEST_CASE("Snapback hold voltage must exceed the maximum VBUS voltage", "[item801]") {
    Lane lane;
    lane.port();
    for (double hold : {5., 5.25, 5.5}) {
        lane.rules.rail_clamps["TVS1"] = {5.25, hold};
        const auto r = lane.run();
        CHECK(has(r, "si.snapback_latch") == (hold <= 5.25));
        CHECK(r.channel.status == (hold > 5.25 ? "pass" : "fail"));
    }
    lane.rules.rail_clamps[""] = {5.25, 5.5};
    refused(lane);
}

TEST_CASE("The choke needs differential and mixed-mode data across the band", "[item801]") {
    Lane lane;
    lane.rules.usb4 = false;
    lane.rules.rate_mbps = 480;
    lane.trace();
    lane.part("FL1", "common_mode_choke", "A", DifferentialChoke{3, -30, {}, "FL1"});
    lane.port();
    auto& samples = std::get<DifferentialChoke>(lane.rules.series.front()).samples;
    refused(lane);
    samples = {{240, -.25, -42}, {719, -.5, -48}};
    refused(lane);
    samples.back() = {720, -4, std::numeric_limits<double>::quiet_NaN()};
    refused(lane);
    samples.back() = {720, -4, -40};
    const auto r = lane.run();
    REQUIRE(r.channel.status == "fail");
    CHECK(r.channel.third_mhz == 720);
    CHECK(r.channel.eyes.at(0).loss_db == Approx(2.25));
    CHECK(has(r, "si.cmc_third_harmonic"));
    CHECK_FALSE(has(r, "si.cmc_mode_conversion"));

    // The conversion ratio fails at an interior sample. Absolute S_cd21 passes.
    samples = {{100, -1, -42}, {500, -2, -31}, {800, -1, -44}};
    const auto ratio = lane.run();
    REQUIRE(ratio.channel.status == "fail");
    CHECK(has(ratio, "si.cmc_mode_conversion"));
    CHECK_FALSE(has(ratio, "si.cmc_third_harmonic"));
    const auto again = lane.run();
    CHECK(again.channel.issues == ratio.channel.issues);
    CHECK(again.channel.eyes.at(0).loss_db == ratio.channel.eyes.at(0).loss_db);
    samples[1].scd21_db = -32;
    CHECK(lane.run().channel.status == "pass");
    // A violation outside the band does not apply. Interpolate at the edge.
    samples = {{100, -2, -21}, {200, -2, -30}, {300, -2, -35}, {720, -1, -40}, {900, -1, -20}};
    CHECK(lane.run().channel.status == "pass");
    samples[1].scd21_db = -29;
    CHECK(has(lane.run(), "si.cmc_mode_conversion"));
    samples[1].scd21_db = -15;
    CHECK(lane.run().channel.issues == std::vector<std::string>{"si.cmc_mode_conversion"});
}

TEST_CASE("A stale series model cannot bypass an input check", "[item801]") {
    Lane lane;
    lane.repeat("U1", "A");
    lane.port();
    SECTION("No cable data") { lane.rules.cable.reset(); }
    SECTION("A via cannot replace a cable") { lane.rules.cable->via = true; }
    SECTION("Duplicate pin on a series part") {
        auto duplicate = lane.pcb.footprints[1];
        duplicate.pads.resize(1);
        duplicate.pads.front().position_um.y += 1000;
        lane.pcb.footprints.push_back(duplicate);
        CHECK(lane.run().refusal == "Duplicate data pin U1-1");
    }
    SECTION("Open path") { lane.pcb.segments.clear(); }
    SECTION("Unfitted repeater") { lane.pcb.footprints[1].dnp = true; }
    SECTION("Missing model") { lane.rules.series.clear(); }
    SECTION("Wrong reference") { std::get<Repeater>(lane.rules.series[0]).series_ref = "U2"; }
    SECTION("Wrong type") { std::get<Repeater>(lane.rules.series[0]).type = Repeater::Type::Redriver; }
    SECTION("Passive substitute") { lane.rules.series[0] = LossSpan{0, 0, 1, 0, false, "U1"}; }
    SECTION("No input budget") {
        std::get<Repeater>(lane.rules.series[0]).input.loss_db = std::numeric_limits<double>::quiet_NaN();
    }
    refused(lane);
}
} // namespace
