// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/hs_channel_reach_cphy.hpp"
#include "kr/cascaded_tdr_correlator.hpp"
#include "kr/rf_feed_poc_audit.hpp"
#include "kr/thermal_solder_specialty.hpp"
#include "kr/xsignal.hpp"
#include "kr/stackup_dispersion.hpp"
#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <numeric>
#include <sstream>
#include <stdexcept>

namespace {
using namespace kr;
constexpr double missing = std::numeric_limits<double>::quiet_NaN();
bool has(const auto& r, const char* issue) {
    return std::find(r.issues.begin(), r.issues.end(), issue) != r.issues.end();
}
void within(double actual, double wanted, double tolerance = 1e-6) {
    CAPTURE(actual, wanted, tolerance);
    CHECK(std::abs(actual - wanted) <= tolerance);
}
TEST_CASE("801 USB4 budget and recovery boundaries") {
    // Port and input allocations after fixed connector/package losses.
    within(passive_reach_mm(6, 2.1, 1.4).value(), 70, 2);
    within(passive_reach_mm(14, 2.4, 1.4).value(), 210, 2);
    CHECK(passive_reach_mm(26, 3, 1.4).value() > 410);
    within(passive_reach_mm(6, 2.1, 2.1).value(), 45, 3);
    within(passive_reach_mm(14, 2.1, 2.1).value(), 145, 3);
    CHECK_FALSE(passive_reach_mm(1, 1, 0));
    CHECK_FALSE(passive_reach_mm(1e308, 0, 1));
    auto span = LossSpan{70, 1.4, 2.1, 1};
    Repeater linear{Repeater::Type::Redriver, {8, 5}, 1, 5, "U1"};
    Repeater recover{Repeater::Type::Retimer, {10, 5}, .2, 0, "U2"};
    const LossSpan cable{0, 0, 3, 1};
    ReachModel m{true, 20000, .1, {6, 2}, {9, 3}, cable, {span, linear, LossSpan{0, 0, 1, 0}}};
    auto r = audit_reach(m);
    CHECK(has(r, "si.usb4_redriver_last_before_port"));
    CHECK(has(r, "si.eye.port"));
    CHECK(has(r, "si.eye.far_end"));
    m.ordered_parts = {span, linear, recover, span};
    XSignalMeasurement path;
    CHECK(audit_reach(path, m).status == "unassessed");
    path.connected = true;
    path.copper_length_mm = 140;
    CHECK(audit_reach(path, m).status == "unassessed");
    for (auto ref : {"U1", "U2"}) path.series_components.emplace_back().ref = ref;
    r = audit_reach(path, m);
    REQUIRE(r.status == "pass");
    REQUIRE(r.eyes.size() == 4);
    within(r.eyes[1].jitter_ps, 2.1);
    within(r.eyes[2].jitter_ps, 1.2);
    path.vias.emplace_back().barrel_length_mm = 1;
    CHECK(audit_reach(path, m).status == "unassessed");
    m.ordered_parts.emplace_back(LossSpan{1, 0, .01, 0, true});
    CHECK(audit_reach(path, m).status == "pass");
    path.copper_length_mm = 139;
    CHECK(audit_reach(path, m).status == "unassessed");
    m.launch_jitter_ps = 6;
    CHECK(has(audit_reach(m), "si.eye.retimer_input"));
    m.ordered_parts = {recover, recover, recover};
    CHECK(has(audit_reach(m), "si.usb4_retimer_limit"));
    m.cable.fixed_db = missing;
    CHECK(audit_reach(m).status == "unassessed");
}

TEST_CASE("801 Cj curve, VBUS snapback and differential third harmonic") {
    DataClamp signal{1, .5, {{0, .20}, {2, .16}}};
    DifferentialChoke cmc{3, -30, {{240, -.1, -55}, {720, -4, -20}}};
    const LossSpan cable{0, 0, 1, .1};
    ReachModel m{false, 480, 0, {6, 2}, {9, 3}, cable, {signal}};
    auto r = audit_reach(m);
    REQUIRE(r.status == "pass");
    within(r.capacitances_pf.at(0), .18);
    cmc.series_ref = "L1";
    m.ordered_parts = {DataClamp{1, .5, {{1, 2364}}}, RailClamp{5.25, 5}, cmc};
    XSignalMeasurement path;
    path.connected = true;
    auto& part = path.series_components.emplace_back();
    part.kind = "common_mode_choke";
    part.ref = "L1";
    CHECK(audit_reach(path, m).status == "fail");
    part.ref = "L2";
    CHECK(audit_reach(path, m).status == "unassessed");
    r = audit_reach(m);
    within(r.third_mhz, 720);
    CHECK(has(r, "si.esd_capacitance"));
    CHECK(has(r, "si.snapback_latch"));
    CHECK(has(r, "si.cmc_third_harmonic"));
    CHECK(has(r, "si.cmc_mode_conversion"));
    for (ChannelPart bad : std::vector<ChannelPart>{
             DataClamp{0, 1, {}}, DataClamp{1, 1, {{0, 1}}}, DataClamp{1, 1, {{1, 0}}}, RailClamp{5, missing},
             DifferentialChoke{3, -30, {{240, 0, -40}}},
             DifferentialChoke{3, -30, {{240, 0, -40}, {720, 0, missing}}}, LossSpan{20, 0, 0, 0}}) {
        m.ordered_parts = {bad};
        CHECK(audit_reach(m).status == "unassessed");
    }
}

CphyTrio flex(bool tight) {
    CphyTrio t{};
    t.wires = {TrioWire{"A", 24, 0}, TrioWire{"B", 24, 0}, TrioWire{"C", 24, 0}};
    t.continuous_return = true;
    t.intra_gap_w = tight ? .5 : 2.5;
    t.inter_gap_w = 5;
    if (tight) {
        t.l_ph_mm = {{{300, 60, 18}, {60, 300, 60}, {18, 60, 300}}};
        t.c_pf_mm = {
            {{.125054, -.02449, -.002605}, {-.02449, .129796, -.02449}, {-.002605, -.02449, .125054}}};
    } else {
        t.l_ph_mm = {{{301.2, 6.3, .6}, {6.3, 301.2, 3.9}, {.6, 3.9, 301.2}}};
        t.c_pf_mm = {
            {{.119575, -.0024984, -.000206}, {-.0024984, .119594, -.001544}, {-.000206, -.001544, .119542}}};
    }
    return t;
}
TEST_CASE("806 six states and worst coupled impedance reach the protocol kit") {
    auto t = flex(false);
    auto kits = protocol_compliance_kits();
    auto kit = *std::find_if(kits.begin(), kits.end(), [](auto& k) { return k.protocol == "MIPI C-PHY"; });
    ChannelMeasurement evidence;
    evidence.stub_mm = .1;
    evidence.crosstalk_db = -40;
    evidence.samples = {{1.125, 1, 20}, {2.25, 2, 18}};
    auto r = extract_trio(t);
    REQUIRE(r.status == "pass");
    within(r.pair_ohm[0], 98.3, .02);
    within(r.pair_ohm[1], 99.1, .02);
    within(r.pair_ohm[2], 100.2, .02);
    CHECK(check_trio(t, kit, evidence).status == "pass");
    for (auto& state : r.crossings_ps)
        for (double ps : state) within(ps, 144, .01);
    auto tight = flex(true);
    r = extract_trio(tight);
    REQUIRE(r.status == "fail");
    within(r.pair_ohm[0], 80, .02);
    within(r.pair_ohm[1], 80, .02);
    within(r.pair_ohm[2], 94, .02);
    auto report = check_trio(tight, kit, evidence);
    CHECK(report.status == "fail");
    within(report.channel_checks.at(1).actual.value(), 20, .02);
    std::swap(t.wires[1], t.wires[2]);
    for (auto matrix : {&t.l_ph_mm, &t.c_pf_mm}) {
        std::swap((*matrix)[1], (*matrix)[2]);
        for (auto& row : *matrix) std::swap(row[1], row[2]);
    }
    within(extract_trio(t).channel.impedance_ohm.value(), 98.3, .02);
    t.c_pf_mm = {};
    t.l_ph_mm = {};
    for (int i = 0; i < 3; ++i) {
        t.l_ph_mm[i][i] = 300;
        t.c_pf_mm[i][i] = .12;
    }
    for (double z : extract_trio(t).pair_ohm) within(z, 100);
    t.wires[1].package_ps = 2.1;
    CHECK(has(extract_trio(t), "si.trio_skew"));
    CHECK(check_trio(t, kit, evidence).status == "fail");
    t.continuous_return = false;
    CHECK(has(extract_trio(t), "si.trio_return"));
    t.l_ph_mm[2][2] = 0;
    CHECK(extract_trio(t).status == "unassessed");
    t = flex(true);
    t.wires[2].name.clear();
    CHECK(check_trio(t, kit, evidence).status == "unassessed");
    t = flex(false);
    t.c_pf_mm[0][2] = 0;
    CHECK(extract_trio(t).status == "unassessed");
}
TEST_CASE("806 reject an isolated wire in each matrix position", "[cphy]") {
    for (int i = 0; i < 3; ++i) {
        CAPTURE(i);
        auto t = flex(false);
        for (auto* m : {&t.l_ph_mm, &t.c_pf_mm})
            for (int j = 0; j < 3; ++j)
                if (i != j) (*m)[i][j] = (*m)[j][i] = 0;
        CHECK(extract_trio(t).status == "unassessed");
        t = flex(false);
        t.wires[i].name = "  ";
        CHECK(extract_trio(t).status == "unassessed");
        t.wires[i] = t.wires[(i + 1) % 3];
        CHECK(extract_trio(t).status == "unassessed");
        t.wires[i] = {};
        CHECK(extract_trio(t).status == "unassessed");
    }
}

TEST_CASE("806 the crossing spread can equal the 2 ps limit", "[cphy]") {
    auto t = flex(false);
    // L C = 36 I. Each wire takes 6 ps/mm. Only A has a package delay.
    t.l_ph_mm = {{{400, 100, 100}, {100, 400, 100}, {100, 100, 400}}};
    t.c_pf_mm = {{{.1, -.02, -.02}, {-.02, .1, -.02}, {-.02, -.02, .1}}};
    t.wires[0].package_ps = 2;
    const auto r = extract_trio(t);
    REQUIRE(r.status == "pass");
    CHECK(r.channel.signed_skew_ps == 2);
    t.wires[0].package_ps = 2.000001;
    CHECK(has(extract_trio(t), "si.trio_skew"));
    const TrioMatrix expected{{{146, 144, 145}, {145, 144, 146}, {144, 144, 144}}};
    for (int state = 0; state < 6; ++state)
        for (int pair = 0; pair < 3; ++pair)
            within(r.crossings_ps[state][pair], expected[std::min(state, 5 - state)][pair]);
}

TEST_CASE("806 all wire orders preserve the physical pairs and crossing spread", "[cphy]") {
    auto t = flex(false);
    t.wires[0].package_ps = 1.25;
    t.wires[1].package_ps = .4;
    const auto ref = extract_trio(t);
    REQUIRE(ref.status == "pass");
    std::array<int, 3> order{0, 1, 2};
    do {
        CAPTURE(order);
        auto p = t;
        for (int i = 0; i < 3; ++i) {
            p.wires[i] = t.wires[order[i]];
            for (int j = 0; j < 3; ++j) {
                p.l_ph_mm[i][j] = t.l_ph_mm[order[i]][order[j]];
                p.c_pf_mm[i][j] = t.c_pf_mm[order[i]][order[j]];
            }
        }
        const auto r = extract_trio(p);
        REQUIRE(r.status == ref.status);
        for (int i = 0; i < 3; ++i) {
            // AB, BC and CA exclude C, A and B respectively.
            int excluded = order[(i + 2) % 3];
            within(r.pair_ohm[i], ref.pair_ohm[(excluded + 1) % 3]);
        }
        within(r.channel.signed_skew_ps.value(), ref.channel.signed_skew_ps.value());
        within(r.channel.impedance_ohm.value(), ref.channel.impedance_ohm.value());
        CHECK(r.crossings_ps == extract_trio(p).crossings_ps);
    } while (std::next_permutation(order.begin(), order.end()));
}

TEST_CASE("806 the kit recomputes each trio from the full model", "[cphy][protocol]") {
    auto kits = protocol_compliance_kits();
    auto profile = std::find_if(kits.begin(), kits.end(), [](auto& k) { return k.protocol == "MIPI C-PHY"; });
    REQUIRE(profile != kits.end());
    auto& kit = *profile;
    ChannelMeasurement link;
    link.name = "camera";
    link.samples = kit.mask.knots;
    link.crosstalk_db = -40;
    link.stub_mm = .1;
    link.impedance_ohm = 100;
    link.signed_skew_ps = 0;
    link.trio = flex(false);
    kit.channels.push_back(link);
    auto& t = *kit.channels.front().trio;
    const auto json = format_protocol_kit_json(kit);
    const auto parsed = parse_protocol_kit_json(json);
    CHECK(format_protocol_kit_json(parsed) == json);
    const auto report = check_protocol_kit(parsed);
    REQUIRE(report.status == "pass");
    CHECK(format_protocol_report_json(report) == format_protocol_report_json(check_protocol_kit(kit)));
    const auto& checks = report.channel_checks;
    REQUIRE(checks.size() >= 6);
    CHECK(checks[0].constraint == "intra_trio_skew");
    CHECK(checks[0].limit == 2);
    CHECK(checks[0].actual == extract_trio(t).channel.signed_skew_ps);
    CHECK(checks[2].constraint == "worst_pair_impedance");
    within(checks[2].actual.value(), 98.3, .02);
    CHECK(checks[2].comparison == "minimum");
    CHECK(checks[3].margin == 0);
    CHECK(checks[4].margin == 0);
    CHECK(checks[5].actual == 1);

    SECTION("scalar evidence cannot hide a tight trio") {
        t = flex(true);
        kit.mask.tolerance_ohm = 30;
        const auto bad = check_protocol_kit(kit);
        CHECK(bad.status == "fail");
        CHECK(bad.channel_checks.at(1).status == "fail");
        within(bad.channel_checks.at(2).actual.value(), 80, .02);
        CHECK(bad.channel_checks.at(3).status == "fail");
    }
    SECTION("the upper impedance bound also applies") {
        for (auto& row : t.l_ph_mm)
            for (double& v : row) v *= 1.44;
        const auto bad = check_protocol_kit(kit);
        CHECK(bad.status == "fail");
        CHECK(bad.channel_checks.at(2).comparison == "maximum");
        within(bad.channel_checks.at(2).actual.value(), 120.24, .03);
    }
    SECTION("the board limit still applies with a loose mask") {
        kit.mask.skew_ps = 5;
        t.wires[1].package_ps = 2.1;
        const auto bad = check_protocol_kit(kit);
        CHECK(bad.status == "fail");
        CHECK(bad.channel_checks.at(0).status == "fail");
        within(bad.channel_checks.at(0).actual.value(), 2.1, .01);
    }
    SECTION("a tighter kit and missing limits still apply") {
        kit.mask.tolerance_ohm = 1;
        CHECK(check_protocol_kit(kit).status == "fail");
        kit.mask.tolerance_ohm.reset();
        CHECK(check_protocol_kit(kit).status == "unassessed");
    }
    SECTION("spacing and return checks are independent") {
        t.intra_gap_w = 0;
        CHECK(check_protocol_kit(kit).channel_checks.at(3).status == "fail");
        t.intra_gap_w = 2.5;
        t.inter_gap_w = 4.99;
        CHECK(check_protocol_kit(kit).channel_checks.at(4).status == "fail");
        t.inter_gap_w = 5;
        t.continuous_return = false;
        const auto bad = check_protocol_kit(parse_protocol_kit_json(format_protocol_kit_json(kit)));
        CHECK(bad.status == "fail");
        CHECK(bad.channel_checks.at(5).status == "fail");
        t.continuous_return.reset();
        CHECK(check_protocol_kit(kit).status == "unassessed");
    }
    SECTION("each channel needs its own model") {
        link.name = "second";
        link.trio.reset();
        kit.channels.push_back(link);
        CHECK(check_protocol_kit(kit).status == "unassessed");
    }
    SECTION("an isolated third wire cannot qualify a pair") {
        for (auto* m : {&t.l_ph_mm, &t.c_pf_mm})
            for (int j : {0, 1}) (*m)[2][j] = (*m)[j][2] = 0;
        CHECK(check_protocol_kit(kit).status == "unassessed");
        for (auto* m : {&t.l_ph_mm, &t.c_pf_mm}) (*m)[0][1] = (*m)[1][0] = 0;
        CHECK(check_protocol_kit(kit).status == "unassessed");
    }
    SECTION("reject the wrong target or protocol") {
        kit.mask.impedance_ohm = 85;
        CHECK(check_protocol_kit(kit).status == "unassessed");
        kit.protocol = "MIPI D-PHY";
        CHECK(check_protocol_kit(kit).status == "unassessed");
    }
    SECTION("reject a short matrix row and a numeric return flag") {
        auto bad = json;
        const auto row = bad.find("[[");
        REQUIRE(row != std::string::npos);
        bad.replace(row + 1, bad.find(']', row) - row, "[1,2]");
        CHECK_THROWS_AS(parse_protocol_kit_json(bad), std::invalid_argument);
        bad = json;
        const auto flag = bad.find("true");
        REQUIRE(flag != std::string::npos);
        bad.replace(flag, 4, "1");
        CHECK_THROWS_AS(parse_protocol_kit_json(bad), std::invalid_argument);
    }
}

TEST_CASE("806 ordered combo-pin assignments") {
    std::vector<ComboPin> pins{{"D0+", "A0"}, {"D0-", "B0"}, {"GND", "C0"}, {"CK+", "A1"}, {"CK-", "B1"},
                               {"GND", "C1"}, {"D1+", "A2"}, {"D1-", "B2"}, {"GND", "C2"}};
    CHECK(validate_combo(pins, pins) == "pass");
    auto swapped = pins;
    std::swap(swapped[0].cphy, swapped[1].cphy);
    CHECK(validate_combo(pins, swapped) == "fail");
    auto incomplete = pins;
    incomplete[2].cphy = "NC";
    CHECK(validate_combo(incomplete, incomplete) == "unassessed");
    incomplete = pins;
    incomplete[0].dphy = "D0-";
    CHECK(validate_combo(incomplete, incomplete) == "unassessed");
    pins.push_back({"GND", "GND"});
    CHECK(validate_combo(pins, pins) == "pass");
    auto full = pins;
    full[2].dphy = "D2+";
    full[5].dphy = "D2-";
    full[8].dphy = "D3+";
    full[9] = {"D3-", "NC"};
    CHECK(validate_combo(full, full) == "pass");
    auto duplicate = pins;
    duplicate[1].cphy = duplicate[0].cphy;
    CHECK(validate_combo(duplicate, duplicate) == "unassessed");
    duplicate = pins;
    duplicate[1].dphy = "D2-";
    CHECK(validate_combo(duplicate, duplicate) == "unassessed");
    auto alt = pins;
    std::swap(alt[1], alt[2]);
    CHECK(validate_combo(pins, alt) == "fail");
    alt[0].dphy.clear();
    CHECK(validate_combo(pins, alt) == "unassessed");
    CHECK(validate_combo(pins, {}) == "unassessed");
}

constexpr TdrEdge edge{TdrEdge::Shape::Gaussian, TdrEdge::Levels::TenNinety, 15};
TdrRoute line() {
    StackupEstimate estimate;
    estimate.delay.ps_per_mm = 5;
    estimate.impedance_ohm = 90;
    return {{tdr_trace({0, 0, "F", "trace"}, 10, estimate), {{10, 0, "B", "via"}, 10, 6, 90}},
            {10, 10, "B", "load"},
            90,
            90,
            .05};
}
auto dip(const TdrProfile& p) {
    REQUIRE(p.status == "assessed");
    return *std::min_element(p.samples.begin(), p.samples.end(),
                             [](auto& a, auto& b) { return a.synthetic_ohm < b.synthetic_ohm; });
}
TEST_CASE("802 differential pin with low impedance contact and high impedance escape") {
    auto r = line();
    r.sections[1] = {{10, 0, "B", "pin"}, 1.95, 5, 64};
    r.sections.push_back({{10, 1.95, "B", "escape"}, 2, 5, 113});
    r.sections.push_back({{10, 3.95, "B", "trace2"}, 6.05, 5, 90});
    XSignalMeasurement x;
    x.connected = true;
    x.copper_length_mm = 20;
    for (auto [rise, z] : std::vector<std::pair<double, double>>{{15, 67}, {25, 73}, {50, 83}}) {
        auto e = edge;
        e.rise_ps = rise;
        const double pin = dip(profile_tdr(x, r, e)).synthetic_ohm;
        CAPTURE(rise, pin);
        within(pin, z, 1);
        CHECK((pin >= 75 && pin <= 105) == (rise == 50));
    }
    x.ambiguous_branch = true;
    CHECK(profile_tdr(x, r, edge).status == "unassessed");
    auto e = edge;
    e.levels = TdrEdge::Levels::TwentyEighty;
    auto p = profile_tdr(r, e);
    within(p.rise_10_90_ps, 22.8);
    e.shape = TdrEdge::Shape::RaisedCosine;
    CHECK(dip(profile_tdr(r, e)).synthetic_ohm < 80);
}
TEST_CASE("802 landmarks with different layer velocities, uncertainty and feature polarity") {
    auto r = line();
    within(dip(profile_tdr(r, edge)).synthetic_ohm, 90);
    r.sections[1].shunt_pf = .35;
    auto low = dip(profile_tdr(r, edge));
    CHECK(low.synthetic_ohm < 75);
    REQUIRE(low.location);
    within(low.location->distance_mm, 10, 1.5);
    CHECK(low.location->point.object_uuid == "via");
    auto p = locate_echo(r, 160, 15).value();
    within(p.point.y_mm, 5);
    within(p.distance_mm, 15);
    within(p.resolution_mm, 1.25);
    within(p.velocity_error_mm, .75);
    CHECK(p.point.layer == "B");
    CHECK(locate_echo(r, 98, 15)->point.object_uuid == "via");
    CHECK_FALSE(locate_echo(r, 260, 15));
    r.sections[1].shunt_pf = 0;
    r.sections[1].series_nh = .8;
    auto high = profile_tdr(r, edge);
    CHECK(
        std::any_of(high.samples.begin(), high.samples.end(), [](auto& s) { return s.synthetic_ohm > 100; }));
    r.sections[1].series_nh = 0;
    r.sections[1].open_stub_ps = 3;
    CHECK(dip(profile_tdr(r, edge)).synthetic_ohm < 90);
    r.velocity_uncertainty_fraction.reset();
    CHECK_FALSE(locate_echo(r, 100, 15));
    CHECK(profile_tdr(r, edge).status == "unassessed");
}

TEST_CASE("802 single-ended terminal reflection has the declared 10 to 90 rise") {
    TdrRoute r{{{{0, 0, "F", "trace"}, 20, 5, 50}}, {20, 0, "F", "pad"}, 50, 75, .03};
    for (auto shape : {TdrEdge::Shape::Gaussian, TdrEdge::Shape::RaisedCosine}) {
        auto p = profile_tdr(r, {shape, TdrEdge::Levels::TenNinety, 20});
        REQUIRE(p.status == "assessed");
        // Reflection coefficient is 0.2. The 20 ps edge straddles the
        // 200 ps round trip, with samples spaced one ps apart.
        for (int i : {190, 200, 210}) {
            auto z = p.samples.at(i).synthetic_ohm;
            within((z - 50) / (z + 50), .1 + .008 * (i - 200), .00015);
        }
    }
}

TEST_CASE("802 S11 plane offset moves the impedance step to the load") {
    TdrRoute r{{{{0, 0, "F", "trace"}, 20, 5, 50}}, {20, 0, "F", "pad"}, 50, 75, .03};
    // A matched line with 200 ps round trip and a 20 ps reference plane offset.
    std::ostringstream csv;
    csv << "ghz,s11_re,s11_im\n";
    for (int i = 0; i <= 8000; ++i) {
        const double ghz = i / 32.;
        const auto g = std::polar(.2, -2 * std::numbers::pi * ghz * .220);
        csv << ghz << ',' << g.real() << ',' << g.imag() << '\n';
    }
    const auto bytes = csv.str();
    auto p = profile_tdr(r, {TdrEdge::Shape::Gaussian, TdrEdge::Levels::TenNinety, 20},
                         TdrCapture{bytes, 20});
    REQUIRE(p.status == "assessed");
    for (int i : {190, 200, 210}) {
        const auto& sample = p.samples.at(i);
        within(sample.measured_ohm.value(), sample.synthetic_ohm, .02);
        CHECK(sample.location->point.object_uuid == "pad");
    }
}

TEST_CASE("802 calibrated captures and two- and four-port reference planes") {
    auto r = line();
    auto p = profile_tdr(r, edge, TdrCapture{"time_ps,z_ohm\r\n5,90\n104,70\n106,72\n", 5});
    REQUIRE(p.status == "assessed");
    within(p.samples.at(132).measured_ohm.value(), 70);
    CHECK(p.samples.at(133).location->point.object_uuid == "via");
    within(p.samples.at(133).measured_ohm.value(), 70.75);
    CHECK_FALSE(p.samples.back().measured_ohm);
    p = profile_tdr(r, edge, TdrCapture{"ghz,s11_re,s11_im\n0,0,0\n300,0,0", 0});
    REQUIRE(p.status == "assessed");
    within(p.samples.at(10).measured_ohm.value(), 90);
    for (auto bad :
         {"wrong", "time_ps,z_ohm\n0,90\n1,70x", "time_ps,z_ohm\n0,90\n0,90", "time_ps,z_ohm\nx,1",
          "time_ps,z_ohm\n-2,50\n-1,50", "ghz,s11_re,s11_im\n1,0,0", "ghz,s11_re,s11_im\n0,0,0\n1,0,0"})
        CHECK(profile_tdr(r, edge, TdrCapture{bad, 0}).status == "unassessed");
    auto& block = r.sections[1].fixture.emplace();
    CHECK(profile_tdr(r, edge).status == "unassessed");
    block = tdr_fixture("! matched\n# GHz S RI R 90\n0 0 0 1 0 1 0 0 0\n300 0 0 1 0 1 0 0 0", false, 90);
    REQUIRE(block.size() == 2);
    within(dip(profile_tdr(r, edge)).synthetic_ohm, 90);
    block[1].ghz = 20;
    CHECK(profile_tdr(r, edge).status == "unassessed");
    block = tdr_fixture("# GHz S RI R 45\n0 0 0 0 0 1 0 0 0  0 0 0 0 0 0 1 0 "
                        "1 0 0 0 0 0 0 0  0 0 1 0 0 0 0 0",
                        true, 90);
    REQUIRE(block.size() == 1);
    within(block[0].s21.real(), 1);
    for (auto bad : {"# GHz S RI R 90\n-1", "# GHz S RI R 90\n0 0", "# Hz S RI R 90", "# GHz S RI R 50"})
        CHECK(tdr_fixture(bad, false, 90).empty());
}

TEST_CASE("803 tee power split, quarter-wave notch and switched connector") {
    RfFeed f{3, RfSelector::None, 50, 50, {36.76, -25.85}, .95, 6, 4.92, .05, 5.5, 5.9, "1", "2"};
    auto r = audit_feed(f);
    CHECK(has(r, "rf.unswitched_antenna_tee"));
    CHECK(has(r, "rf.open_stub_band_notch"));
    within(r.antenna_power, .45, .01);
    within(r.external_power, .39, .01);
    within(r.reflected_power, .14, .01);
    within(r.notch_ghz, 5.63, .01);
    within(r.unplugged_power.at(0).second, .005, .001);
    f.selector = RfSelector::Switch;
    CHECK(has(audit_feed(f), "rf.switch_connector_reversed"));
    f.radio_pin = "2";
    CHECK(audit_feed(f).status == "pass");
    f.radio_pin.clear();
    CHECK(audit_feed(f).status == "unassessed");
    f.selector = RfSelector::DnpLink;
    CHECK(audit_feed(f).issues.empty());
    f.selector = RfSelector::None;
    f.effective_er = 0;
    CHECK(audit_feed(f).status == "unassessed");
}
TEST_CASE("803 stackup loss crossover and model bounds") {
    // Frequency, insertion loss in dB/cm and break-even cm for two stacks.
    for (auto row : std::vector<std::array<double, 3>>{{.915, .0541, 4.1},
                                                       {2.4, .114, 2.8},
                                                       {5.5, .223, 2},
                                                       {.915, .0299, 13.3},
                                                       {2.4, .074, 5.4},
                                                       {5.5, .1604, 3.1}}) {
        auto [f, loss, expected] = row;
        JumperComparison m{f, 15, loss, .15, .02, .9, 6, true, true, true};
        auto r = compare_jumper(m);
        within(r.crossover_cm.value(), expected, .05 * expected);
        CHECK(has(r, "rf.feedline_exceeds_coax_breakeven"));
        CHECK(r.issues.size() == 4);
        m.trace_db_cm = .02 * std::sqrt(f);
        CHECK_FALSE(compare_jumper(m).crossover_cm);
        m.trace_db_cm = .001;
        CHECK_FALSE(compare_jumper(m).crossover_cm);
        m.ghz = 7;
        CHECK(compare_jumper(m).status == "unassessed");
    }
}
ChokeStage stage(double l, double c, std::optional<double> damping = {}) {
    return {{{0, l * 1.1}, {1, l * .9}}, .2, c, 1, 1, 3000, damping};
}
PocLink poc() {
    PocEnd end{{stage(22, 1.71)}, 1, 50, false};
    return {end, end, 12, 10, .5, .6, 5, {{1, 3000}}, {{1, 0}, {3000, 0}}, 1000, 1, 12};
}
TEST_CASE("804 two-ended through, RLC and ngspice AC reference") {
    auto m = poc();
    // AC 2 V source, Rs=Rd=50, 1 nF series at each port, identical
    // (0.2 ohm + 22 uH) || 1.71 pF shunts, T Z0=50 TD=5ns.
    // ngspice 45.2: ac dec 1 1meg 1g, -db(V(out)), -db(V(in)-1).
    m.bands_mhz = {{1, 1}, {10, 10}, {100, 100}, {1000, 1000}, {3000, 3000}};
    auto r = audit_poc(m);
    REQUIRE(r.sweep.size() == 5);
    CHECK(has(r, "poc.insertion_loss"));
    CHECK(has(r, "poc.return_loss"));
    std::array<double, 4> il{1.624365, .3484016, .02909465, 1.111423},
        rl{5.171146, 11.13063, 21.75432, 6.462917};
    for (size_t i = 0; i < 4; ++i) {
        within(r.sweep[i].insertion_db, il[i], .001);
        within(r.sweep[i].return_db, rl[i], .001);
        within(r.sweep[i].reverse_return_db, rl[i], .001);
    }
    within(r.sweep.back().source_ohm, 31, .1);
    within(r.dc_v, 11.5);
    within(r.margin_a, .5);
    double resonance = 1000 / (2 * std::numbers::pi * std::sqrt(22 * 1.71));
    m.bands_mhz = {{resonance, resonance}};
    m.source.blocking_nf = m.camera.blocking_nf = 1e9;
    r = audit_poc(m);
    REQUIRE(r.status == "pass");
    within(r.sweep.at(0).source_ohm, 22e6 / 1.71 / .2, 2);
    within(r.sweep.at(0).insertion_db, 0, .0001);
    m.cable_mhz_db = {{1, 3}, {3000, 3}};
    within(audit_poc(m).sweep.at(0).insertion_db, 3, .0001);
}
TEST_CASE("804 isolation holes and refusal outside measured choke or bias coverage") {
    auto m = poc();
    m.source.coax_to_supply = {stage(.068, .15, 4550), stage(.68, .3, 4550), stage(6.8, .55, 4550),
                               stage(100, 1.71, 4550)};
    m.camera = m.source;
    auto r = audit_poc(m);
    REQUIRE(r.status == "fail");
    within(r.coverage, .863, .003);
    REQUIRE(r.holes.size() == 1);
    within(r.holes.front().source_ohm, 251, 1);
    CHECK(has(r, "poc.anti_resonance"));
    std::swap(m.source.coax_to_supply[0], m.source.coax_to_supply[1]);
    m.camera.block_shorted = true;
    m.required_v = 12;
    m.source.coax_to_supply[0].saturation_a = .4;
    r = audit_poc(m);
    for (auto issue : {"poc.reversed_choke", "poc.voltage_drop", "poc.saturation", "poc.block_short"})
        CHECK(has(r, issue));
    m.camera.coax_to_supply[1].max_mhz = 2999;
    CHECK(audit_poc(m).status == "unassessed");
    m = poc();
    m.current_a = 1.01;
    CHECK(audit_poc(m).status == "unassessed");
    m = poc();
    m.camera.coax_to_supply[0].bias_a_inductance_uh.clear();
    CHECK(audit_poc(m).status == "unassessed");
    m = poc();
    m.max_insertion_db = missing;
    CHECK(audit_poc(m).status == "unassessed");
    m = poc();
    m.cable_mhz_db.back().first = 2900;
    CHECK(audit_poc(m).status == "unassessed");
}

TEST_CASE("805 liquidus crossing follows plated geometry, dwell and iron contact") {
    PlatedJoint p{1.8, .8, .025, .8, 18, 4, 0, .25, .35, 15, 390, 3.45e6, 25, 217, 450, 2, true};
    auto solid = solder_audit(p);
    within(solid.required_tip_c, 536, 15);
    CHECK(has(solid, "assembly.solid_pad_unsolderable"));
    CHECK_FALSE(solid.liquidus_s);
    p.spokes = 4;
    auto relief = solder_audit(p);
    within(relief.required_tip_c, 402, 15);
    REQUIRE(relief.liquidus_s);
    p.dwell_s = *relief.liquidus_s;
    within(solder_audit(p).far_side_c, 217);
    p.dwell_s *= .5;
    CHECK_FALSE(solder_audit(p).liquidus_s);
    p.dwell_s = 2;
    p.planes = 2;
    within(solder_audit(p).required_tip_c, 303, 2);
    p.spokes = 0;
    within(solder_audit(p).required_tip_c, 365, 2);
    p.spokes = 4;
    p.soldered = false;
    p.foil_um = 35;
    p.spoke_width_mm = .4;
    auto via = solder_audit(p);
    CHECK(has(via, "thermal.unnecessary_via_relief"));
    within(via.relief_penalty_k_w, 6.1, .1);
    p.contact_k_w = 4;
    double low = solder_audit(p).required_tip_c;
    p.contact_k_w = 12;
    CHECK(solder_audit(p).required_tip_c > low);
    p.hole_mm = 0;
    CHECK(solder_audit(p).status == "unassessed");
}
TEST_CASE("805 high barrel conductance tends to the lumped RC solution") {
    PlatedJoint p{1.8, .8, .05, .001, 35, 2, 0, 0, .35, 15, 390, 3.45e6, 25, 217, 450, .001, true};
    double g = 1. / 7 + 2 * std::numbers::pi * 390 * 35e-6 * 2 / std::log(15 / .9);
    double capacity = 3.45e-3 * std::numbers::pi * ((.9 * .9 - .4 * .4) * 2 * .035 + .05 * .85 * .001);
    double rise = 425 / (7 * g) * (1 - std::exp(-g * .001 / capacity));
    within(solder_audit(p).far_side_c - 25, rise, .02 * rise);
}
TEST_CASE("805 perimeter options conserve heat with electrical isolation") {
    ThermalJumperElement j{"VCC", "GND", "N", 100, 5, 32, .3, 100};
    std::vector<JumperLayout> options{{"bare", {}}, {"one", {j}}};
    j.perimeter_site = "E";
    options.push_back({"two", {options[1].bridges[0], j}});
    auto group = options.back().bridges;
    j.perimeter_site = "S";
    group.push_back(j);
    j.perimeter_site = "W";
    group.push_back(j);
    for (auto& b : group) b.spread_k_w = 60;
    options.push_back({"four", group});
    j.body_k_w = 62;
    j.spread_k_w = 16;
    options.push_back({"wide", {j}});
    auto r = advise_jumpers(25, 2, 45.5, 12, options);
    REQUIRE(r.ranked.size() == 5);
    std::array<double, 5> expected{69, 80, 85, 94, 116};
    for (size_t i = 0; i < 5; ++i) {
        auto& o = r.ranked[i];
        within(o.hot_c, expected[i], 3);
        within(std::accumulate(o.heat_w.begin(), o.heat_w.end(), 0.) + (o.hot_c - 25) / 45.5, 2);
    }
    CHECK(r.ranked[0].name == "four");
    within(r.ranked[0].heat_w.at(0), (r.ranked[0].hot_c - 25) / 170);
    CHECK(options[1].bridges[0].hot_net == "VCC");
    CHECK(options[1].bridges[0].cold_net == "GND");
    CHECK(advise_jumpers(25, 2, 45, 101, {options[1]}).status == "fail");
    j.hot_net = j.cold_net;
    CHECK(advise_jumpers(25, 2, 45, 1, {{"bad", {j}}}).status == "unassessed");
}

TEST_CASE("809 first series cell cutoff, passive and active balancing and RC relaxation") {
    CellModel cell{"Li-ion", 1, 0, 0, 0, 10, 3, 4.25, 0, {{0, 3.5}, {.5, 3.875}, {1, 4.25}}};
    BatteryMission m{{cell, cell, cell}, {{4000, -.9, 20, {0, 0, 0}}}};
    m.cells[0].capacity_ah = .9;
    auto r = run_mission(m);
    REQUIRE(r.status == "cutoff");
    CHECK(r.cutoff_cell == 0);
    within(r.seconds, 3600);
    within(r.voltage_v[0], 4.25);
    within(r.pack_v, 12.60);
    within(r.charge_ah, -.9);
    within(r.energy_wh, -.9 * (10.5 + 12.6) / 2);
    m.events[0].seconds = 3600;
    m.events[0].balance_a[0] = .09;
    r = run_mission(m);
    CHECK(r.status == "pass");
    within(r.soc[0], .9);
    within(r.soc[1], .9);
    CHECK(r.balance_wh > 0);
    m.events[0].balance_a[1] = -.05;
    r = run_mission(m);
    REQUIRE(r.status == "pass");
    within(r.soc[1], .95);
    m.events[0].balance_a[1] = -.1;
    CHECK(run_mission(m).status == "unassessed");
    m.events[0].temperature_c = -1;
    CHECK(run_mission(m).reason == "cold_charge");
    cell.soc = .5;
    cell.polarization_ohm = .1;
    cell.ohmic_ohm = .02;
    m = {{cell}, {{10, .1, 20, {0}}, {10, 0, 20, {0}}}};
    // ngspice 45.2, 0.1 A for 10 s then open, 0.1 ohm || 100 F, tran 1m 20 uic.
    within(run_mission(m).sag_v.at(0), .002325442, 1e-8);
    within(run_mission(m).sag_v.at(0), .01 * (1 - std::exp(-1.)) * std::exp(-1.));
    m.events = {{4000, 1, 20, {0}}};
    CHECK(run_mission(m).reason == "discharge_cutoff");
    m.cells[0].soc = 1;
    m.cells[0].ohmic_ohm = 0;
    m.events = {{10, .01, 20, {0}}};
    CHECK(run_mission(m).status == "pass");
    m.cells[0].ocv.clear();
    CHECK(run_mission(m).status == "unassessed");
}
TEST_CASE("809 JSON mission integrates a BLE pulse and sleep") {
    auto model = parse_specialty(R"({"kind":"battery","cells":[{"chemistry":"Li-ion","capacity_ah":1,
      "soc":0.8,"ohmic_ohm":0.01,"polarization_ohm":0.2,"tau_s":1,"min_v":3,"max_v":4.25,
      "min_charge_c":0,"ocv":[[0,3.1],[1,4.2]]}],"events":[
      {"seconds":0.999,"current_a":0.00001,"temperature_c":25,"balance_a":[0]},
      {"seconds":0.001,"current_a":0.00531,"temperature_c":25,"balance_a":[0]}]})");
    REQUIRE(model);
    auto m = std::get<BatteryMission>(*model);
    auto r = run_mission(m);
    REQUIRE(r.status == "pass");
    within(r.average_a * 1e6, 15.3);
    within((.8 - r.soc[0]) * 3600 * 1e6, 15.3, .0001);
    m.cells[0].chemistry.clear();
    CHECK(run_mission(m).status == "unassessed");
    m.events[0].balance_a.clear();
    CHECK(run_mission(m).status == "unassessed");
}
TEST_CASE("809 explicit packet arbitration, cyclic gap and overloaded SIMO") {
    auto input = parse_specialty(R"({"kind":"simo","rails":[
        {"load_a":0.02,"capacitance_uf":10,"esr_ohm":0,"limit_mv":21},
        {"load_a":0.01,"capacitance_uf":10,"esr_ohm":0.1,"limit_mv":10}],
        "cycle":[{"rail":0,"duration_us":5,"charge_uc":0.31},
                 {"rail":1,"duration_us":10,"charge_uc":0.16}]})");
    REQUIRE(input);
    auto m = std::get<SimoSchedule>(*input);
    auto r = schedule_simo(m);
    REQUIRE(r.status == "pass");
    within(r.unattended_us[0], 10);
    // ngspice 45.2, Cout=10uF IC=1V, Iload=20mA, tran 10n 10u uic.
    within(1 - r.droop_mv[0] / 1000, .980000);
    within(r.droop_mv[0], 20);
    within(r.droop_mv[1], 6);
    m.rails[0].load_a = .1;
    r = schedule_simo(m);
    CHECK(r.status == "fail");
    CHECK(r.utilization > 1);
    CHECK(r.starved.at(0) == 0);
    m.cycle[1].rail = 0;
    CHECK(schedule_simo(m).starved.back() == 1);
    // Adequate total charge, but the second packet leaves a residual deficit.
    m.rails[0] = {.02, 10, 0, 30};
    m.cycle = {{0, 1, .44}, {1, 10, .2}, {0, 1, .02}, {1, 10, .2}};
    r = schedule_simo(m);
    REQUIRE(r.status == "fail");
    within(r.droop_mv[0], 40);
    m.cycle.clear();
    CHECK(schedule_simo(m).status == "unassessed");
}
TEST_CASE("809 reciprocal TEC, 50 percent PWM, matched generator and stack heat") {
    auto input = parse_specialty(R"({"kind":"tec","cold_k":290,"hot_k":300,"cold_to_hot":[
        {"alpha_v_k":0.05,"resistance_ohm":2,"conductance_w_k":0.5,"mean_a":2,"rms_a":2}]})");
    REQUIRE(input);
    auto m = std::get<TecStack>(*input);
    auto dc = solve_tec(m).stages.at(0);
    within(dc.qc_w, 20);
    within(dc.qh_w - dc.qc_w, dc.voltage_v * 2);
    m.cold_to_hot[0].rms_a = 4 * std::sqrt(.5);
    auto pwm = solve_tec(m).stages.at(0);
    within(pwm.joule_w, 2 * dc.joule_w);
    within(pwm.qc_w, dc.qc_w - 4);
    within(pwm.qh_w - pwm.qc_w, pwm.electrical_w);
    auto gen = matched_teg(290, 300, .05, 2, .5).stages.at(0);
    // ngspice 45.2, 0.5 V Seebeck source, 2 ohm internal and 2 ohm load.
    within(gen.voltage_v, .25);
    within(gen.electrical_w, -.5 * .5 / 8);
    CHECK(matched_teg(300, 290, .05, 2, .5).status == "unassessed");
    m.cold_to_hot.push_back({.05, 2, .5, 2, 2});
    m.cold_to_hot.push_back({.055, 2, .6, 2, 2});
    auto stack = solve_tec(m);
    REQUIRE(stack.stages.size() == 3);
    within(stack.stages[0].qh_w, stack.stages[1].qc_w);
    within(stack.stages[1].qh_w, stack.stages[2].qc_w);
    m.cold_to_hot[0].alpha_v_k = 0;
    CHECK(solve_tec(m).status == "unassessed");
}
TEST_CASE("809 RFID wake, write, installed losses and differential return") {
    auto input = parse_specialty(R"({"kind":"rfid","mhz":915,"distance_m":8,"eirp_w":4,
        "receive_gain_dbi":6,"tag_gain_dbi":0,"polarization_db":2,"detuning_db":0.95,
        "wake_uw":20,"write_uw":40,"reader_floor_w":1e-10,"state_a":[0.6,0.2],"state_b":[-0.6,0.2]})");
    REQUIRE(input);
    auto m = std::get<TagLink>(*input);
    auto a = audit_tag(m);
    REQUIRE(a.status == "assessed");
    within(a.forward_uw, 21.5, .1);
    CHECK(a.awake);
    CHECK_FALSE(a.writable);
    CHECK(a.readable);
    m.distance_m *= 2;
    auto b = audit_tag(m);
    within(10 * std::log10(b.forward_uw / a.forward_uw), -6.02, .01);
    within(10 * std::log10(b.echo_w / a.echo_w), -12.04, .01);
    within(a.wake_m, b.wake_m);
    within(a.write_m, b.write_m);
    within(a.return_m, b.return_m);
    m.distance_m = 8;
    m.state_b = m.state_a;
    auto no_echo = audit_tag(m);
    CHECK(no_echo.awake);
    CHECK_FALSE(no_echo.readable);
    within(no_echo.echo_w, 0);
    m.state_b.reset();
    CHECK(audit_tag(m).status == "unassessed");
}
TEST_CASE("809 refuse missing vendor data, wrong types and invalid JSON") {
    for (auto bad :
         {"{", "{}", R"({"kind":"simo","rails":[]})", R"({"kind":1})", R"({"kind":"other"})",
          R"({"kind":"tec","cold_k":290,"hot_k":300,"cold_to_hot":[{}]})",
          R"({"kind":"battery","cells":[{}],"events":[]})",
          R"({"kind":"simo","rails":[],"cycle":[{"rail":0}]})", R"({"kind":"rfid","state_a":[1]})"})
        CHECK_FALSE(parse_specialty(bad));
}
} // namespace
