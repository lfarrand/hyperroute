// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include "kr/switching_stress.hpp"
#include "strict_json.hpp"

#include <array>
#include <cstdlib>
#include <limits>
#include <locale>
#include <numbers>
#include <stdexcept>

namespace {
using namespace kr;

// Reconstructed 48 V, 10 A half bridge. These are synthetic data, not a
// vendor model or a measurement on the board in Near Field Notes.
constexpr std::string_view pcb = R"((kicad_pcb (version 20260206)
  (layers (0 "F.Cu" signal) (2 "B.Cu" power))
  (setup (stackup
    (layer "F.Cu" (type "copper") (thickness 0.035))
    (layer "dielectric 1" (type "core") (material "FR4")
      (thickness 0.2) (epsilon_r 4.1) (loss_tangent 0.018))
    (layer "B.Cu" (type "copper") (thickness 0.035))))
  (footprint "Fixture" (layer "F.Cu") (at 1 1)
    (property "Reference" "J1")
    (pad "1" smd rect (at 0 0) (size 0.4 0.2) (layers "F.Cu") (net "BUS"))
    (pad "2" smd rect (at 1 0) (size 0.4 0.2) (layers "F.Cu") (net "D"))
    (pad "3" smd rect (at 2 0) (size 0.4 0.2) (layers "F.Cu") (net "DRV"))
    (pad "4" smd rect (at 3 0) (size 0.4 0.2) (layers "F.Cu") (net "G"))
    (pad "5" smd rect (at 4 0) (size 0.4 0.2) (layers "F.Cu") (net "LDRV"))
    (pad "6" smd rect (at 5 0) (size 0.4 0.2) (layers "F.Cu") (net "LG")))))";

struct Bridge {
    Em3dCutout cutout;
    Em3dModelRequest field;
    SwitchingSweep s;

    Bridge() {
        cutout.pads.push_back({"J1", ""});
        cutout.ports = {{"loop", {{"J1", "1"}, "F.Cu", "BUS"}, {{"J1", "2"}, "F.Cu", "D"}},
                        {"gate", {{"J1", "3"}, "F.Cu", "DRV"}, {{"J1", "4"}, "F.Cu", "G"}}};
        field.ports = {{{"loop", 50}, "J1.1", "J1.2"}, {{"gate", 50}, "J1.3", "J1.4"}};
        field.reference_ohm = 50;
        field.field_source = "fixture";
        field.device_source = "synthetic VDMOS";
        field.field_includes_package = field.device_includes_package = false;
        field.parameters = Em3dParameters::impedance;
        field.pin_hz = 150e6;
        const double omega = 2*std::numbers::pi * *field.pin_hz;
        field.samples = {{*field.pin_hz, {{{0.01, omega*2e-9}, 0.}, {0., {0.1, omega*1e-9}}}}};
        s.mosfet = ".model Q VDMOS(VTO=3 KP=30 CGS=1n cgdmax=12p cgdmin=12p cjo=5p "
                   "rd=.01 rs=.002 bv=150 ibv=1m)";
        s.driver = ".subckt drv in out ref\nEbuf out ref in ref 10\n.ends drv";
        s.v_ds_max = 80;
        s.f_sw_hz = 100000;
        s.load_a = 10;
        s.coss_f = 200e-12;
        s.damping_ohm = {0.3, 3};
        s.bus_v = {48, 48};
        s.settings = {{4, 4}};
    }

    SwitchingReport run() const { return sweep_switching_stress(pcb, cutout, field, s); }
};

bool live() {
#ifdef _WIN32
    std::size_t n = 0;
    return getenv_s(&n, nullptr, 0, "KR_TEST_NGSPICE") == 0 && n > 1;
#else
    return std::getenv("KR_TEST_NGSPICE") != nullptr;
#endif
}

TEST_CASE("A mixed band or a clamp always needs a bench check", "[switching_stress]") {
    CHECK(switching_stress_verdict({}) == "unresolved");
    std::array<StressCorner, 2> corners{};
    for (auto& c : corners) {
        c.dead_time_margin_s = 10e-9;
        c.margin_v = 2;
    }
    CHECK(switching_stress_verdict(corners) == "pass");
    corners[1].clamped = true;
    CHECK(switching_stress_verdict(corners) == "unresolved");
    corners[1].clamped = false;
    corners[0].margin_v = 0;
    CHECK(switching_stress_verdict(corners) == "unresolved");
    corners[0].margin_v = -1;
    CHECK(switching_stress_verdict(corners) == "unresolved");
    corners[1].margin_v = -2;
    CHECK(switching_stress_verdict(corners) == "fail");
    corners[0].clamped = true;
    CHECK(switching_stress_verdict(corners) == "unresolved");
}

TEST_CASE("Switching stress refuses missing or malformed device data", "[switching_stress]") {
    Bridge b;
    for (const auto* model : {"", ".model X NMOS(vto=3)", ".model Q vdmos()",
                              ".model Q vdmos(vto=3 kp=30 cgs=1n bv=-1)",
                              ".model Q vdmos(vto=3 vto=4 kp=30 cgs=1n)",
                              ".model Q vdmos(vto=3 kp=30 cgs=1foo)",
                              ".model Q vdmos(vto=3 kp=30 cgs=nan)",
                              ".model Q vdmos(vto=3 kp=30 cgs=1n)\n.control"}) {
        b.s.mosfet = model;
        CHECK_THROWS_AS(b.run(), std::invalid_argument);
    }
    b = Bridge{};
    for (const auto* driver : {"", ".include secret", ".subckt D a b c\nR1 a b 10\n.ends",
                               ".subckt D a b c\nE1 a b b c 10\n.ends other",
                               ".subckt D a b c\nE1 a b b c 10\n.ends\n.end",
                               ".subckt D a b c\nE1 a b b c bad\n.ends",
                               ".subckt D a b c\nE1 a b b c 10\n.control\n.ends"}) {
        b.s.driver = driver;
        CHECK_THROWS_AS(b.run(), std::invalid_argument);
    }
}

TEST_CASE("Switching stress rejects unsafe bounds and field ports", "[switching_stress]") {
    Bridge b;
    SECTION("empty sweep") { b.s.settings.clear(); }
    SECTION("missing snubber capacitor") { b.s.settings[0].snubber_ohm = 4; }
    SECTION("unknown voltage") { b.s.bus_v.high = std::numeric_limits<double>::quiet_NaN(); }
    SECTION("unbounded step count") { b.s.step_s = 1e-18; }
    SECTION("no rating") { b.s.v_ds_max = 0; }
    SECTION("negative inductance") { b.s.package_h.low = -1; }
    SECTION("reversed bounds") { b.s.damping_ohm = {3, 0.3}; }
    SECTION("duplicate package") { b.s.package_h.high = 1e-9; b.field.device_includes_package = true; }
    SECTION("no gate") { b.field.ports.pop_back(); }
    SECTION("shared return") { b.field.ports[1].return_node = "J1.2"; }
    SECTION("field refusal") { b.field.samples.clear(); }
    CHECK_THROWS_AS(b.run(), std::invalid_argument);
}

TEST_CASE("Half bridge damping corners straddle the rating and require a bench check", "[switching_stress]") {
    if (!live()) SKIP("Set KR_TEST_NGSPICE=1 to run the local simulator");
    Bridge b;
    const auto report = b.run();
    INFO(report.json);
    REQUIRE(report.points.size() == 1);
    const auto& p = report.points.front();
    REQUIRE(p.corners.size() == 2);
    const auto& fast = p.corners[0];
    CHECK(fast.damping_ohm == 0.3);
    CHECK(fast.v_ds_peak > 85);
    CHECK(fast.margin_v == 80-fast.v_ds_peak);
    CHECK(fast.dead_time_margin_s > 30e-9);
    REQUIRE(fast.ringing_hz.has_value());
    CHECK(*fast.ringing_hz > 100e6);
    CHECK(*fast.ringing_hz < 400e6);
    CHECK(p.corners[1].damping_ohm == 3);
    CHECK(p.corners[1].v_ds_peak < 70);
    CHECK(p.peak_v.low == p.corners[1].v_ds_peak);
    CHECK(p.peak_v.high == fast.v_ds_peak);
    CHECK(p.verdict == "unresolved");
    detail::JsonValue root;
    std::string why;
    REQUIRE(detail::StrictJsonParser(report.json).parse(root, why));
    const auto& point = root.obj_val.at("points").arr_val.at(0).obj_val;
    CHECK(point.at("verdict").str_val == "unresolved");
    CHECK(point.at("bench_required").bool_val);
    CHECK_FALSE(point.at("clamped").bool_val);
    CHECK(report.html.find("<svg") != std::string::npos);
    CHECK(report.html.find("unresolved") != std::string::npos);
    for (const auto* bad : {"<script", "http://", "https://"})
        CHECK(report.html.find(bad) == std::string::npos);

    struct Comma : std::numpunct<char> {
        char do_decimal_point() const override { return ','; }
    };
    struct Restore {
        std::locale old;
        ~Restore() { std::locale::global(old); }
    } restore;
    std::locale::global(std::locale(std::locale::classic(), new Comma));
    b.s.package_h.low = -0.;
    b.s.settings[0].snubber_f = -0.;
    const auto again = b.run();
    CHECK(report.json == again.json);
    CHECK(report.html == again.html);
}

TEST_CASE("Gate resistance trades lower overshoot for higher switching loss", "[switching_stress]") {
    if (!live()) SKIP("Set KR_TEST_NGSPICE=1 to run the local simulator");
    Bridge b;
    b.s.settings = {{4, 4}, {8, 8}, {16, 16}};
    b.s.damping_ohm.high = 0.3;
    const auto r = b.run();
    INFO(r.json);
    REQUIRE(r.points.size() == 3);
    for (std::size_t i = 0; i < r.points.size(); ++i) {
        const auto& p = r.points[i];
        REQUIRE(p.corners.size() == 1);
        CHECK(p.pareto);
        CHECK(p.loss_w.high > 0);
        CHECK(p.corners.front().dead_time_margin_s > 0);
        if (i) {
            CHECK(p.peak_v.high < r.points[i-1].peak_v.high);
            CHECK(p.loss_w.low > r.points[i-1].loss_w.low);
        }
    }
    b.s.f_sw_hz *= 2;
    b.s.settings = {{4, 4}};
    const auto twice = b.run();
    CHECK(twice.points[0].loss_w.high == 2*r.points[0].loss_w.high);
}

TEST_CASE("Breakdown below the rating cannot earn a pass", "[switching_stress]") {
    if (!live()) SKIP("Set KR_TEST_NGSPICE=1 to run the local simulator");
    Bridge b;
    b.s.mosfet.replace(b.s.mosfet.find("bv=150"), 6, "bv=74");
    const auto r = b.run();
    INFO(r.json);
    const auto& p = r.points.at(0);
    CHECK(p.peak_v.high >= 74);
    CHECK(p.peak_v.high < 75);
    CHECK(p.corners.at(0).clamped);
    CHECK_FALSE(p.corners.at(1).clamped);
    CHECK(p.verdict == "unresolved");
    CHECK_FALSE(p.pareto);
    CHECK(r.json.find("\"clamped\":true") != std::string::npos);
    b.s.v_ds_max = 50;
    CHECK(b.run().points.at(0).verdict == "unresolved");
}

TEST_CASE("All eight half bridge corners must agree for a binary verdict", "[switching_stress]") {
    if (!live()) SKIP("Set KR_TEST_NGSPICE=1 to run the local simulator");
    Bridge b;
    b.s.bus_v = {47, 49};
    b.s.package_h = {0, 0.5e-9};
    b.s.settings = {{4, 6, 2, 100e-12}};
    b.s.driver = ".subckt drv in out ref\nE1 a ref in ref 10\nR1 a out 0.1\nC1 out ref 1p\n.ends";
    b.s.v_ds_max = 110;
    const auto r = b.run();
    INFO(r.json);
    const auto& p = r.points.at(0);
    REQUIRE(p.corners.size() == 8);
    CHECK(p.verdict == "pass");
    CHECK(p.corners[0].v_ds_peak != p.corners[2].v_ds_peak);
    CHECK(p.corners[0].v_ds_peak < p.corners[1].v_ds_peak);
    b.s.v_ds_max = 50;
    CHECK(b.run().points.at(0).verdict == "fail");
}

TEST_CASE("Overlapping gates block a pass even below the voltage rating", "[switching_stress]") {
    if (!live()) SKIP("Set KR_TEST_NGSPICE=1 to run the local simulator");
    Bridge b;
    b.s.dead_time_s = 0;
    b.s.damping_ohm.low = 3;
    b.s.v_ds_max = 200;
    b.s.mosfet.erase(b.s.mosfet.find(" bv="));
    b.s.mosfet += ')';
    const auto r = b.run();
    INFO(r.json);
    const auto& p = r.points.at(0);
    CHECK(p.peak_v.high < b.s.v_ds_max);
    CHECK(p.corners.at(0).dead_time_margin_s < 0);
    CHECK_FALSE(p.corners.at(0).clamped);
    CHECK(p.verdict == "unresolved");
    CHECK(r.json.find("\"breakdown_v\":null") != std::string::npos);
}

TEST_CASE("Field inductance changes measured stress at the same gate setting", "[switching_stress]") {
    if (!live()) SKIP("Set KR_TEST_NGSPICE=1 to run the local simulator");
    Bridge b;
    b.s.damping_ohm.high = 0.3;
    const auto original = b.run();
    b.field.samples.front().s[0][0].imag(2*std::numbers::pi * *b.field.pin_hz * 5e-9);
    const auto larger = b.run();
    const auto& a = original.points.at(0).corners.at(0);
    const auto& c = larger.points.at(0).corners.at(0);
    REQUIRE(a.ringing_hz);
    REQUIRE(c.ringing_hz);
    CHECK(*c.ringing_hz < *a.ringing_hz);
    CHECK(c.v_ds_peak > a.v_ds_peak);
}

TEST_CASE("The low gate uses the third port of a coupled field model", "[switching_stress]") {
    if (!live()) SKIP("Set KR_TEST_NGSPICE=1 to run the local simulator");
    Bridge b;
    b.s.damping_ohm.high = 0.3;
    const auto direct = b.run();
    b.cutout.ports.push_back({"low", {{"J1", "5"}, "F.Cu", "LDRV"}, {{"J1", "6"}, "F.Cu", "LG"}});
    b.field.ports.push_back({{"low", 50}, "J1.5", "J1.6"});
    const double omega = 2*std::numbers::pi * *b.field.pin_hz;
    const std::complex<double> mutual(0, omega*0.1e-9);
    b.field.samples.front().s = {{{0.01, omega*2e-9}, 0., mutual},
                                 {0., {0.1, omega*1e-9}, 0.},
                                 {mutual, 0., {1., omega*1e-9}}};
    const auto coupled = b.run();
    const auto& before = direct.points.at(0).corners.at(0);
    const auto& after = coupled.points.at(0).corners.at(0);
    CHECK(after.dead_time_margin_s < before.dead_time_margin_s);
    CHECK(after.v_ds_peak != before.v_ds_peak);
}

TEST_CASE("A broken driver or unknown model parameter gives no verdict", "[switching_stress]") {
    if (!live()) SKIP("Set KR_TEST_NGSPICE=1 to run the local simulator");
    Bridge b;
    SECTION("no drive") { b.s.driver = ".subckt drv in out ref\nE1 out ref in ref 1\n.ends"; }
    SECTION("misspelled parameter") { b.s.mosfet.insert(b.s.mosfet.size()-1, " bvv=75"); }
    CHECK_THROWS(b.run());
}
}  // namespace
