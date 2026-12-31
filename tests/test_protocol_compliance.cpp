// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/protocol_compliance.hpp"
#include "kr/xsignal.hpp"
#include "strict_json.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <limits>
#include <stdexcept>

namespace {
using namespace kr;
using Catch::Approx;

ProtocolCapture capture(const std::string& device, bool ca = false) {
    ProtocolCapture c;
    c.receiver = {{device + " fixture rev A", "Table 1"}, 20, 20, 100, {{1, 12, 8}, {2, 0, 0}}};
    c.reference = {ca ? "CK" : "DQS", 80, 15, 5};
    c.sample_ps = 50;
    c.reference_slew_mv_per_ps = 2;
    for (int bit = 0; bit < (ca ? 2 : 8); ++bit) {
        c.eyes.push_back({{(ca ? "CA" : "DQ") + std::to_string(bit), 70, 20, 10},
                          0, 100, 2, 100, 900, 500});
    }
    return c;
}

ProtocolComplianceKit memory(std::size_t index = 1) {
    auto kit = protocol_compliance_kits().at(index);
    DdrObservation row{"R0", "hot", "nominal", "60 ohm", capture("controller"), capture("memory"),
                       capture("memory", true), {"memory fixture rev A", "Table 2"}, -40, 40, 0, 2, 5};
    kit.lanes.push_back({"byte0", {"R0"}, {"hot"}, {{"nominal", "60 ohm", 500}}, {0}, {0}, {row}});
    return kit;
}

ChannelMeasurement channel(const ChannelMask& mask) {
    return {"P/N", mask.knots, -*mask.skew_ps, *mask.impedance_ohm + *mask.tolerance_ohm,
            mask.stub_mm, mask.crosstalk_db, mask.min_com_db, "TP3'"};
}

const ProtocolCheck& worst(const ProtocolWindow& w) {
    return w.checks.at(w.worst_timing.value());
}

void valid_json(const std::string& text) {
    detail::JsonValue json;
    std::string error;
    REQUIRE(detail::StrictJsonParser(text).parse(json, error));
    CHECK(json.obj_val.at("schema_version").int_val == 1);
    CHECK(json.obj_val.at("assessment").str_val == "engineering_screen");
}

TEST_CASE("Protocol DDR crossing budgets identify the limiting bit in each direction", "[protocol]") {
    for (std::size_t index = 0; index < 3; ++index) {
        auto kit = memory(index);
        CAPTURE(kit.protocol);
        auto& row = kit.lanes.front().observations.front();
        auto report = check_protocol_kit(kit);
        REQUIRE(report.status == "pass");
        REQUIRE(report.windows.size() == 3);
        for (const auto& w : report.windows) {
            CHECK(w.min_ps == -30);
            CHECK(w.max_ps == 30);
            CHECK(w.selected_ps == 0);
            CHECK(worst(w).margin == 30);
            CHECK(w.checks.at(*w.worst_voltage).margin == 300);
        }
        // Arrivals at 132.25 and 150 ps leave 17.75 ps setup. Close
        // DQ2 on reads 16 ps after the strobe. CA remains independent.
        row.write.eyes[6].data = {"DQ6", 80, 32.25, 20};
        row.read.eyes[2].close_ps = 66;
        report = check_protocol_kit(kit);
        REQUIRE(report.status == "fail");
        const auto& read = worst(report.windows[0]);
        const auto& write = worst(report.windows[1]);
        CHECK(read.signal == "DQ2");
        CHECK(read.constraint == "tDH");
        CHECK(read.margin == -4);
        CHECK(read.source.revision == "controller fixture rev A");
        CHECK(write.signal == "DQ6");
        CHECK(write.constraint == "tDS");
        CHECK(write.actual == 17.75);
        CHECK(write.margin == -2.25);
        CHECK(write.source.revision == "memory fixture rev A");
        CHECK(report.windows[2].status == "pass");
        std::swap(row.read, row.write);
        report = check_protocol_kit(kit);
        CHECK(worst(report.windows[0]).signal == "DQ6");
        CHECK(worst(report.windows[1]).signal == "DQ2");
    }
}

TEST_CASE("Slew bins derate command and data independently", "[protocol]") {
    auto kit = memory();
    auto& row = kit.lanes[0].observations[0];
    row.write.eyes[5].open_ps = 22;
    row.ca.eyes[1].close_ps = 75;
    CHECK(check_protocol_kit(kit).status == "pass");
    row.write.eyes[5].slew_mv_per_ps = 1;
    row.ca.reference_slew_mv_per_ps = 1.99;
    auto report = check_protocol_kit(kit);
    REQUIRE(report.status == "fail");
    CHECK(worst(report.windows[1]).margin == -4);
    CHECK(worst(report.windows[1]).limit == 32);
    CHECK(worst(report.windows[2]).constraint == "tIH");
    CHECK(worst(report.windows[2]).margin == -3);
    CHECK(report.windows[2].checks[0].constraint == "tIS");
    CHECK(report.windows[0].status == "pass");
    row.ca.reference_slew_mv_per_ps = 0.9;
    CHECK(check_protocol_kit(kit).windows[2].status == "unassessed");
}

TEST_CASE("Common tap intersection includes both endpoints over ranks and corners", "[protocol]") {
    for (std::size_t index : {0, 1}) {
        auto kit = memory(index);
        auto& lane = kit.lanes[0];
        lane.read_taps_ps = {10, -10, 0, 10, -30, 30};
        lane.write_taps_ps = {20, 10, 0, -10, -20};
        lane.ranks.push_back("R1");
        auto second = lane.observations[0];
        second.rank = "R1";
        // R0 permits write taps >= 10, R1 <= 10.
        lane.observations[0].write.eyes[3].open_ps = 40;
        second.write.eyes[7].close_ps = 80;
        lane.observations.push_back(second);
        auto report = check_protocol_kit(kit);
        REQUIRE(report.status == "pass");
        CHECK(report.windows[0].passing_taps_ps == std::vector<double>{-30, -10, 0, 10, 30});
        auto w = report.windows[1];
        CHECK(w.min_ps == 10);
        CHECK(w.max_ps == 10);
        CHECK(w.passing_taps_ps == std::vector<double>{10});
        CHECK(w.selected_ps == 10);
        CHECK(worst(w).margin == 0);
        lane.corners.push_back("cold");
        report = check_protocol_kit(kit);
        CHECK(report.status == "unassessed");
        CHECK_FALSE(report.windows[1].selected_ps);
        second.corner = "cold";
        second.write.eyes[7].close_ps = 79;
        lane.observations.push_back(second);
        second.rank = "R0";
        second.write = capture("memory");
        lane.observations.push_back(second);
        report = check_protocol_kit(kit);
        REQUIRE(report.status == "fail");
        w = report.windows[1];
        CHECK(w.passing_taps_ps.empty());
        CHECK(worst(w).rank == "R1");
        CHECK(worst(w).corner == "cold");
        CHECK(worst(w).signal == "DQ7");
        CHECK(worst(w).margin == -1);
        const auto json = format_protocol_report_json(report);
        std::reverse(lane.observations.begin(), lane.observations.end());
        CHECK(json == format_protocol_report_json(check_protocol_kit(kit)));
    }
}

TEST_CASE("Fly-by DQS versus CK constrains the shared write tap only", "[protocol]") {
    auto kit = memory();
    auto& lane = kit.lanes[0];
    auto& row = lane.observations[0];
    row.ca.reference.pcb_ps = 95;
    row.min_dqs_ck_ps = -10;
    row.max_dqs_ck_ps = -5;
    auto w = check_protocol_kit(kit).windows[1];
    CHECK(worst(w).constraint == "DQS-CK_min");
    CHECK(w.checks.at(w.worst_bit.value()).signal == "DQ0");
    CHECK(worst(w).margin == -5);
    lane.write_taps_ps = {15, 10, 5, 0};
    w = check_protocol_kit(kit).windows[1];
    CHECK(w.passing_taps_ps == std::vector<double>{5, 10});
    CHECK(w.selected_ps == 5);
    lane.write_taps_ps = {15};
    auto report = check_protocol_kit(kit);
    CHECK(report.windows[0].status == "pass");
    CHECK(report.windows[2].status == "pass");
    CHECK(worst(report.windows[1]).constraint == "DQS-CK_max");
    CHECK(worst(report.windows[1]).actual == 0);
    CHECK(worst(report.windows[1]).margin == -5);
}

TEST_CASE("ODT-specific eyes, VrefDQ sweep and SSN change timing and voltage margins", "[protocol]") {
    auto kit = memory(2);
    auto& lane = kit.lanes[0];
    lane.states.push_back({"weak", "120 ohm", 520});
    auto weak = lane.observations[0];
    weak.state = "weak";
    weak.measured_odt = "120 ohm";
    weak.write.eyes[4].open_ps = 15;
    weak.write.eyes[4].high_mv = 635;
    lane.observations.push_back(weak);
    auto report = check_protocol_kit(kit);
    REQUIRE(report.status == "pass");
    REQUIRE(report.windows.size() == 6);
    CHECK(worst(report.windows[1]).margin == 30);
    CHECK(worst(report.windows[4]).margin == 5);
    lane.observations.back().switching_outputs = 4;
    report = check_protocol_kit(kit);
    const auto& w = report.windows[4];
    CHECK(w.status == "fail");
    CHECK(worst(w).margin == -3);
    CHECK(w.checks.at(*w.worst_voltage).signal == "DQ4");
    CHECK(w.checks.at(*w.worst_voltage).margin == -5);
    CHECK(worst(report.windows[5]).margin == 22);
    lane.observations.back().measured_odt = "60 ohm";
    CHECK(check_protocol_kit(kit).status == "unassessed");
}

TEST_CASE("No timing verdict without a complete device model and evidence", "[protocol]") {
    auto kit = memory();
    auto& lane = kit.lanes[0];
    auto& row = lane.observations[0];
    SECTION("absent receiver") { row.read.receiver = {}; }
    SECTION("missing tDH") { row.write.receiver.hold_ps.reset(); }
    SECTION("missing training model") { lane.read_taps_ps.clear(); }
    SECTION("missing threshold") { lane.states[0].vref_dq_mv.reset(); }
    SECTION("missing slew") { row.read.eyes[3].slew_mv_per_ps.reset(); }
    SECTION("absent via") { row.write.reference.via_ps.reset(); }
    SECTION("absent pin") { row.ca.eyes[0].data.package_ps.reset(); }
    SECTION("missing SSN") { row.ssn_mv_per_output.reset(); }
    SECTION("partial byte") { row.read.eyes.pop_back(); }
    SECTION("duplicate bit") { row.read.eyes[4] = row.read.eyes[5]; }
    SECTION("CA omitted") { row.ca = {}; }
    SECTION("leveling not cited") { row.leveling_source.table.clear(); }
    SECTION("nonfinite") { row.write.eyes[2].high_mv = std::numeric_limits<double>::infinity(); }
    SECTION("invalid slew table") { row.write.receiver.derating[1].min_mv_per_ps = 1; }
    SECTION("unnamed rank") { lane.ranks[0] = ""; }
    SECTION("ambiguous observations") { lane.observations.push_back(row); }
    SECTION("overflow at selected tap") {
        lane.read_taps_ps = {std::numeric_limits<double>::max()};
        row.read.eyes[0].open_ps = -std::numeric_limits<double>::max();
        row.read.eyes[0].close_ps = std::numeric_limits<double>::max();
        for (auto& eye : row.read.eyes) eye.close_ps = std::numeric_limits<double>::max();
    }
    SECTION("duplicate lane") { kit.lanes.push_back(lane); }
    SECTION("unknown kit") { kit.protocol = "DDR"; }
    auto report = check_protocol_kit(kit);
    CHECK(report.status == "unassessed");
    valid_json(format_protocol_report_json(report));
    CHECK(format_protocol_report_html(report).find("unassessed") != std::string::npos);
}

TEST_CASE("Versioned channel masks enforce both dB conventions and each geometry limit", "[protocol]") {
    auto kits = protocol_compliance_kits();
    REQUIRE(kits.size() == 14);
    for (auto& kit : kits) {
        CAPTURE(kit.protocol);
        CHECK(check_protocol_kit(kit).status == "unassessed");
        if (kit.mask.knots.empty()) continue;
        kit.channels.push_back(channel(kit.mask));
        auto& link = kit.channels[0];
        auto report = check_protocol_kit(kit);
        if (kit.protocol == "MIPI C-PHY") {
            CHECK(report.status == "unassessed");
            CHECK_FALSE(report.issues.empty());
            continue;
        }
        REQUIRE(report.status == "pass");
        for (const auto& c : report.channel_checks) {
            CHECK(c.margin == 0);
            CHECK_FALSE(c.source.table.empty());
            CHECK_FALSE(c.source.revision.empty());
        }
        link.samples.clear();
        report = check_protocol_kit(kit);
        CHECK(report.status == "unassessed");
        CHECK(report.channel_checks.front().status == "pass");
        CHECK(report.channel_checks.back().status == "unassessed");
        link = channel(kit.mask);
        *link.signed_skew_ps -= 1;
        *link.impedance_ohm += 1;
        *link.stub_mm += 1;
        *link.crosstalk_db += 1;
        if (link.com_db) *link.com_db -= 1;
        for (auto& point : link.samples) {
            *point.insertion_db += 1;
            *point.return_db -= 1;
        }
        report = check_protocol_kit(kit);
        REQUIRE(report.status == "fail");
        for (const auto& c : report.channel_checks) {
            CHECK(c.status == "fail");
            CHECK(c.margin.value() == Approx(-1));
        }
        const auto text = format_protocol_kit_json(kit);
        CHECK(format_protocol_kit_json(parse_protocol_kit_json(text)) == text);
        valid_json(format_protocol_report_json(report));
        CHECK(format_protocol_report_html(report).find("return_loss") != std::string::npos);
    }
}

TEST_CASE("USB4 Gen3 checks receiver SDD11 only at the specified reference plane", "[protocol]") {
    auto kit = protocol_compliance_kits()[10];
    REQUIRE(kit.protocol == "USB4 Gen3");
    CHECK(kit.mask.knots.back().insertion_db == 7.5);
    kit.channels.push_back(channel(kit.mask));
    auto& link = kit.channels.front();
    link.samples.push_back({3, {}, 8.5});
    link.samples.push_back({12, {}, 3.5});
    link.samples.push_back({6, 5, 5.99});
    auto report = check_protocol_kit(kit);
    REQUIRE(report.status == "fail");
    const auto& checks = report.channel_checks;
    const auto failure = std::find_if(checks.begin(), checks.end(), [](const auto& c) { return c.status == "fail"; });
    REQUIRE(failure != checks.end());
    CHECK(failure->constraint == "return_loss");
    CHECK(failure->ghz == 6);
    CHECK(failure->limit.value() == Approx(5.998548964));
    CHECK(failure->source.table.find("Table 3-9") != std::string::npos);
    link.samples.back().return_db = 6;
    CHECK(check_protocol_kit(kit).status == "pass");
    link.return_plane = "TP2";
    CHECK(check_protocol_kit(kit).status == "unassessed");
}

TEST_CASE("Serial masks check interior resonances and never extrapolate missing data", "[protocol]") {
    auto kit = protocol_compliance_kits()[9];
    auto& mask = kit.mask;
    REQUIRE(kit.protocol == "100GBASE-KR4");
    mask.knots = {{4, 8, 16}, {8, 16, 12}};
    kit.channels.push_back(channel(mask));
    auto& link = kit.channels[0];
    link.samples.push_back({6, 12.5, 13});
    link.samples.push_back({9, 99, 0});
    const auto report = check_protocol_kit(kit);
    REQUIRE(report.status == "fail");
    int failures = 0;
    for (const auto& c : report.channel_checks) {
        if (c.status != "fail") continue;
        CHECK(c.ghz == 6);
        CHECK(c.margin == (c.constraint == "return_loss" ? -1.0 : -0.5));
        ++failures;
    }
    CHECK(failures == 2);
    link = channel(mask);
    SECTION("missing required COM limit") { mask.min_com_db.reset(); }
    SECTION("missing COM") { link.com_db.reset(); }
    SECTION("missing return loss") { link.samples[1].return_db.reset(); }
    SECTION("duplicate frequency") { link.samples.push_back(link.samples[0]); }
    SECTION("nonfinite") { link.impedance_ohm = std::numeric_limits<double>::quiet_NaN(); }
    SECTION("negative stub") { link.stub_mm = -1; }
    SECTION("missing sample at knot") { link.samples[0].ghz += 0.1; }
    SECTION("incomplete mask") { mask.knots[1].return_db.reset(); link.samples.push_back({6, 12, 16}); }
    SECTION("unknown curve") { mask.return_model = "unknown"; }
    SECTION("unordered mask") { std::reverse(mask.knots.begin(), mask.knots.end()); }
    SECTION("duplicate channel") { kit.channels.push_back(link); }
    SECTION("missing table") { mask.source.table.clear(); }
    SECTION("missing revision") { kit.standard_revision.clear(); }
    CHECK(check_protocol_kit(kit).status == "unassessed");
}

TEST_CASE("Protocol kit JSON is strict and reports round-trip deterministically", "[protocol]") {
    auto kit = memory();
    kit.lanes[0].name = "<&>\n\"\\";
    const auto text = format_protocol_kit_json(kit);
    const auto copy = parse_protocol_kit_json(text);
    REQUIRE(format_protocol_kit_json(copy) == text);
    const auto report = check_protocol_kit(copy);
    const auto json = format_protocol_report_json(report);
    valid_json(json);
    CHECK(json == format_protocol_report_json(check_protocol_kit(kit)));
    CHECK(json.find("lab_certified") == std::string::npos);
    const auto page = format_protocol_report_html(report);
    CHECK(page.find("&lt;&amp;&gt;") != std::string::npos);
    CHECK(page.find("<&>") == std::string::npos);
    CHECK(page == format_protocol_report_html(check_protocol_kit(kit)));
    for (const auto* bad : {"{}", "[]", "{", R"({"schema_version":2})",
                            R"({"schema_version":1,"lanes":{}})", R"({"schema_version":1,"protocol":8})",
                            R"({"schema_version":1,"extra":0})", R"({"schema_version":1,"schema_version":1})",
                            R"({"schema_version":1,"mask":{"skew_ps":"unknown"}})"})
        CHECK_THROWS_AS(parse_protocol_kit_json(bad), std::invalid_argument);
    auto absent = parse_protocol_kit_json(R"({"schema_version":1,"protocol":"DDR5"})");
    CHECK(check_protocol_kit(absent).status == "unassessed");
}

TEST_CASE("Native path and pair measurements preserve missing evidence", "[protocol]") {
    XSignalSpec spec;
    XSignalMeasurement measured;
    spec.name = measured.name = "DQ1";
    spec.start_pin = measured.start_pin = "U1-A1";
    spec.end_pin = measured.end_pin = "U2-A1";
    spec.start_package_delay_ps = 8;
    measured.connected = true;
    measured.status = "pass";
    measured.copper_delay_ps = 60;
    measured.series_delay_ps = 10;
    measured.via_barrel_delay_ps = 11;
    spec.series_components.push_back({"R1", "resistor", "1", "2", 10});
    measured.series_components.push_back({"R1", "resistor", "1", "2", "A", "B", 10, false});
    measured.start_package = {8, {}, "override"};
    CHECK_FALSE(protocol_path(spec, measured).pcb_ps);
    measured.series_components.front().delay_declared = true;
    CHECK_FALSE(protocol_path(spec, measured).package_ps);
    spec.end_package_delay_ps = 12;
    measured.end_package = {12, {}, "override"};
    measured.delays_declared = true;
    auto kit = memory();
    auto& data = kit.lanes[0].observations[0].write.eyes[1].data;
    data = protocol_path(spec, measured);
    CHECK(data.pcb_ps == 70);
    CHECK(data.package_ps == 20);
    CHECK(data.via_ps == 11);
    auto report = check_protocol_kit(kit);
    CHECK(worst(report.windows[1]).margin == 29);
    measured.ambiguous_branch = true;
    data = protocol_path(spec, measured);
    CHECK(check_protocol_kit(kit).status == "unassessed");

    auto serial = protocol_compliance_kits()[3];
    DiffPairInspectReport pair;
    pair.intent.name = "TX0";
    pair.end_to_end_delay_skew_ps = -4;
    pair.min_z_diff_ohm = 76;
    pair.max_z_diff_ohm = 91;
    CHECK_FALSE(protocol_channel(serial.mask, pair).signed_skew_ps);
    pair.geometry_complete = pair.polarity_preserved = true;
    pair.delay_available = pair.impedance_available = true;
    for (auto* pin : {&pair.intent.source_p, &pair.intent.load_p, &pair.intent.source_n})
        pin->emplace().package_delay_ps = 0;
    pair.intent.load_n.emplace().package_length_um = 100;
    CHECK_FALSE(protocol_channel(serial.mask, pair).signed_skew_ps);
    pair.intent.load_n->package_delay_ps = 1;
    CHECK_FALSE(protocol_channel(serial.mask, pair).signed_skew_ps);
    pair.delay_n.load_package_delay_ps = 1;
    serial.channels.push_back(protocol_channel(serial.mask, pair));
    CHECK(serial.channels[0].impedance_ohm == 76);
    CHECK(serial.channels[0].signed_skew_ps == -4);
    CHECK(check_protocol_kit(serial).status == "fail");
    pair.min_z_diff_ohm = 80;
    serial.channels[0] = protocol_channel(serial.mask, pair);
    CHECK(serial.channels[0].impedance_ohm == 91);
    CHECK(check_protocol_kit(serial).status == "unassessed");
}

TEST_CASE("Trained DDR windows agree with direct tap enumeration", "[protocol]") {
    for (std::size_t index : {0, 1}) {
        auto kit = memory(index);
        auto& lane = kit.lanes[0];
        lane.write_taps_ps.clear();
        for (int tap = -60; tap <= 60; tap += 3) lane.write_taps_ps.push_back(tap);
        auto& row = lane.observations[0];
        row.ca.reference.via_ps = 8;
        row.min_dqs_ck_ps = -16;
        row.max_dqs_ck_ps = 20;
        row.switching_outputs = 2;
        row.write.eyes[3].slew_mv_per_ps = 1.8;
        for (int extra = -30; extra <= 30; extra += 2) {
            row.write.eyes[3].data.pcb_ps = 70.5 + extra;
            std::vector<double> expected;
            for (double tap : lane.write_taps_ps) {
                const double sample = 150 + tap;
                const double open = 100.5 + extra;
                // DQ3 gets the slow bin (+12 setup, +8 hold). All lose 4 ps SSN.
                if (sample - open >= 36 && open + 100 - sample >= 32 &&
                    sample - 100 >= 24 && 200 - sample >= 24 &&
                    sample - 153 >= -16 && sample - 153 <= 20) expected.push_back(tap);
            }
            auto report = check_protocol_kit(kit);
            CAPTURE(index, extra);
            REQUIRE(report.windows[1].passing_taps_ps == expected);
            CHECK(report.status == (expected.empty() ? "fail" : "pass"));
        }
    }
}
}  // namespace
