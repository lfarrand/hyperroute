// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/bus_opto_capture_audit.hpp"
#include "kr/shunt_spreading_audit.hpp"
#include "kr/shunt_spreading_sense.hpp"
#include "kr/surface_flux_leakage_2d.hpp"
#include "kr/vmin_signoff.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/reliability_preflight_audit.hpp"
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <limits>
#include <numeric>
#include <sstream>

namespace {
using namespace kr;
using Verdict = SupportVerdict;
constexpr double nan_value = std::numeric_limits<double>::quiet_NaN();

// Note 5. Mirror the two end regions of the 2512 about the alloy.
// Unspecified dimensions for this coupon: 7.5 mm wide pour, 200 um
// terminal, 250 um alloy overlap. Via readings are at the entry to the foil.
ShuntFixture shunt(double oz = 2) {
    ShuntSide s;
    s.copper_oz = oz;
    s.pads = {{0, -1675, 1230, 1675}};
    s.pours = {{0, -3750, 5000, 3750}};
    s.feed = {5000, -3750, 5000, 3750};
    s.solids = {{{0, -1525, 1230, 1525}, 0, 75, 1.3e-7, .0039},
                {{0, -1525, 1230, 1525}, 75, 275, 1.724e-8, .00393}};
    s.alloy = {0, -1525, 250, 1525};
    s.alloy_z = 275;
    s.taps = {{{0, 0}}, {{0, 1675}}, {{1230, 0}}, {{3230, 0}}};
    return {s, s, .0005, 10, 20, 80, 120, 2};
}

TEST_CASE("2512 tap positions, foil weight and hot copper converge independently", "[cn][793]") {
    for (double oz : {2., 1.}) {
        auto a = solve_shunt_spreading(shunt(oz));
        REQUIRE_FALSE(a.unassessed);
        REQUIRE(a.ambient.size() == 4);
        REQUIRE(a.hot.size() == 4);
        for (auto &readings : {a.ambient, a.hot})
            for (auto r : readings) CHECK(r.refinement_fraction <= .005);
        if (oz == 2) {
            CHECK(std::abs(a.ambient[0].indicated_a - 10.1) < .10);
            CHECK(std::abs(a.ambient[1].indicated_a - 10.7) < .10);
            CHECK(std::abs(a.ambient[2].indicated_a - 10.9) < .10);
            CHECK(std::abs(a.ambient[3].indicated_a - 14.1) < .10);
            CHECK(std::abs(a.hot[3].indicated_a - 15.1) < .10);
            CHECK(a.ambient[1].non_equipotential);
            CHECK(a.ambient[3].non_equipotential);
        } else
            CHECK(std::abs(a.ambient[3].indicated_a - 17.6) < .10);
    }
}

TEST_CASE("A 2512 span calibration cannot remove hot copper drift at the remote vias", "[cn][793]") {
    const SenseChain chain{0., 0., 0., {0., 0., 0., 0.}, 0., 0., 0., 0., 10., 22., .5};
    const LowSidePwm pwm{30000, .8, 48, 0., 1.5e-6, 0.};
    const auto audit = audit_shunt_spreading(shunt(), chain, pwm);
    REQUIRE_FALSE(audit.unassessed());
    REQUIRE(audit.taps.size() == 4);
    CHECK(audit.taps.front().calibrated_trip_ok);
    const auto& remote = audit.taps.back();
    CHECK(remote.non_equipotential);
    CHECK(remote.ambient_budget.calibrated_trip_ok);
    CHECK_FALSE(remote.hot_budget.calibrated_trip_ok);
    CHECK_FALSE(remote.calibrated_trip_ok);
    CHECK(std::abs(remote.ambient_budget.raw_a.worst - 4.1) < .10);
    CHECK(std::abs(remote.hot_budget.raw_a.worst - 5.1) < .10);
    CHECK(std::abs(remote.hot_budget.calibrated_a.worst - 1.) < .10);
}

TEST_CASE("Separate Kelvin contacts exclude the power path and a loaded tap does not", "[cn][793]") {
    auto f = shunt();
    f.terminals = 4;
    f.pitch_um = 500;
    for (auto s : {&f.positive, &f.negative}) {
        s->taps = {{{0, 0}, 275}};
    }
    auto a = solve_shunt_spreading(f);
    REQUIRE_FALSE(a.unassessed);
    CHECK(a.ambient[0].indicated_a == 10);
    CHECK(a.hot[0].indicated_a == 10);
    CHECK_FALSE(a.hot[0].non_equipotential);

    ShuntSide s;
    s.copper_oz = 1;
    s.pads = {{0, 0, 200, 1000}};
    s.pours = {{0, 0, 1000, 1000}};
    s.feed = {1000, 0, 1000, 1000};
    s.alloy = {0, 0, 0, 1000};
    s.taps = {{{500, 500}}};
    f = {s, s, .001, 1, 20, 80, 100, 4};
    auto sheet = solve_shunt_spreading(f);
    REQUIRE_FALSE(sheet.unassessed);
    CHECK(sheet.ambient[0].non_equipotential);
    CHECK(std::abs(sheet.ambient[0].effective_ohm - .001 - 1.724e-8 / 35e-6) < 1e-12);
    f.positive.taps[0].xy.x = 1100;
    CHECK(solve_shunt_spreading(f).unassessed);
}

TEST_CASE("A sense via samples the potential through its plated barrel", "[cn][793]") {
    auto f = shunt();
    f.pitch_um = 160;
    for (auto side : {&f.positive, &f.negative}) {
        // Square approximation to a 200 um bore 2 mm beyond the pad.
        // Remove its interior from the foil and extend 25 um walls below it.
        side->pours = {
            {0, -3750, 3130, 3750}, {3330, -3750, 5000, 3750}, {3130, 100, 3330, 3750}, {3130, -3750, 3330, -100}};
        side->taps = {{{3130, 0}, -270}, {{3130, 0}, 0}};
        const Box walls[] = {
            {3105, -125, 3130, 125}, {3330, -125, 3355, 125}, {3130, 100, 3330, 125}, {3130, -125, 3330, -100}};
        for (Box wall : walls) side->solids.push_back({wall, -270, -70, 1.724e-8, .00393});
    }
    auto a = solve_shunt_spreading(f);
    REQUIRE_FALSE(a.unassessed);
    CHECK(std::abs(a.ambient[0].indicated_a - 14.1) < .10);
    CHECK(std::abs(a.hot[0].indicated_a - 15.1) < .10);
    CHECK(a.ambient[0].indicated_a > a.ambient[1].indicated_a);
    CHECK(a.hot[0].refinement_fraction <= .005);
}

TEST_CASE("Shunt geometry, metadata and refinement refusals", "[cn][793]") {
    auto f = shunt();
    f.pitch_um = 1200;
    CHECK(solve_shunt_spreading(f).unassessed);
    f = shunt();
    f.positive.copper_oz.reset();
    CHECK(solve_shunt_spreading(f).unassessed);
    f = shunt();
    f.positive.pours.clear();
    CHECK(solve_shunt_spreading(f).unassessed);
    f = shunt();
    f.positive.solids[0].rho20_ohm_m = nan_value;
    CHECK(solve_shunt_spreading(f).unassessed);
    f = shunt();
    f.positive.taps[0].z = nan_value;
    CHECK(solve_shunt_spreading(f).unassessed);
    f = shunt();
    f.positive.alloy = {};
    CHECK(solve_shunt_spreading(f).unassessed);
    f = shunt();
    f.nominal_ohm = .011;
    CHECK(solve_shunt_spreading(f).unassessed);
    f = shunt();
    f.pitch_um = 1e-12;
    CHECK(solve_shunt_spreading(f).unassessed);
}

TEST_CASE("Low-side quiet window limits duty and motor voltage", "[cn][793]") {
    LowSidePwm p{30000, .91, 48, 0., 1.5e-6, 0.};
    auto a = low_side_window(p);
    REQUIRE_FALSE(a.unassessed);
    CHECK_FALSE(a.clipped);
    CHECK(std::abs(a.required_s - 3e-6) < 1e-14);
    CHECK(std::abs(a.duty_cap - .91) < 1e-12);
    CHECK(std::abs(a.voltage_cap_v - 43.68) < 1e-10);
    p.blank_s = 1e-7;
    p.acquisition_s = 1e-7;
    CHECK(low_side_window(p).clipped);
    p.duty = .65;
    CHECK_FALSE(low_side_window(p).clipped);
    p.settle_s.reset();
    CHECK(low_side_window(p).unassessed);
    p.settle_s = 0;
    p.blank_s = p.acquisition_s = 0;
    CHECK(low_side_window(p).unassessed);
}

TEST_CASE("Input-referred error budget retains drift and gates trips on the straight sum", "[cn][793]") {
    double lsb = 3.3 / 4096 / 20;
    SenseChain s{.004, 10e-6, 75e-6, {.03, .02, .01, 6.6 / 4096}, 4 * lsb, 3.4 * lsb, 0, 0, 22, 22, .5};
    auto audit = [&]() { return sense_budget(s, .002, 10, 50, 0, 0); };
    auto b = audit();
    REQUIRE_FALSE(b.unassessed);
    CHECK(std::abs(b.gain_fraction.rss - .03745) < .00001);
    CHECK(std::abs(b.gain_fraction.worst - .0616) < .00002);
    CHECK(std::abs(b.raw_a.rss - 2.05) < .01);
    CHECK(std::abs(b.zeroed_a.rss - .46) < .01);
    CHECK(std::abs(b.zeroed_a.worst - .97) < .01);
    CHECK(std::abs(b.calibrated_a.rss - .26) < .01);
    CHECK(std::abs(b.calibrated_a.worst - .36) < .01);
    CHECK_FALSE(b.raw_trip_ok);
    CHECK_FALSE(b.zeroed_trip_ok);
    CHECK(b.calibrated_trip_ok);
    auto shifted = sense_budget(s, .002, -10, 50, 1e-4, 1e-5);
    CHECK(std::abs(shifted.raw_a.worst - b.raw_a.worst - .55) < 1e-12);
    CHECK(std::abs(shifted.calibrated_a.worst - b.calibrated_a.worst - .05) < 1e-12);
    s.source_ohm = 23;
    CHECK_FALSE(audit().adc_settled);
    CHECK_FALSE(audit().calibrated_trip_ok);
    s.gain_fraction[2].reset();
    CHECK(audit().unassessed);
    s.offset_v.reset();
    CHECK(audit().unassessed);
}

// Note 34 land patterns. Locate the electrode boundary at the first
// 10 um raster cell centre (5 um inset). Isolated footprints have a
// 1.5 mm film margin. Paired divider coupons use 1 mm and a 500 um gap.
struct LandPattern {
    double length, width, gap;
};
constexpr LandPattern patterns[] = {
    {460, 400, 180}, {540, 640, 480}, {800, 950, 850}, {1025, 1400, 800}, {1125, 1750, 1800}};
SurfaceLayout coupon(int index, bool paired, bool point = false, bool slots = false) {
    auto [length, w, gap] = patterns[index];
    double margin = paired ? 1000 : 1500;
    double edge = paired ? 250 + 2 * length + gap : length + gap / 2;
    SurfaceLayout l{{-edge - margin, -w / 2 - margin, edge + margin, w / 2 + margin}, 50, {}, {}};
    l.lands.reserve(5);
    l.slots.reserve(2);
    auto land = [&](std::size_t n, Box b) {
        l.lands.push_back({n, b, Box{b.x0 + 5, b.y0 + 5, b.x1 - 5, b.y1 - 5}});
    };
    auto pad = [&](std::size_t n, double x) { land(n, {x, -w / 2, x + length, w / 2}); };
    pad(0, -edge);
    pad(paired ? 2 : 1, edge - length);
    if (paired) {
        pad(1, -250 - length);
        pad(1, 250);
    }
    if (point) land(0, {-300, w / 2 + 300, 300, w / 2 + 900});
    if (slots)
        for (double sign : {-1., 1.}) {
            double mid = sign * (250 + length + gap / 2);
            l.slots.push_back({mid - gap / 2 + 200, -w / 2 - 300, mid + gap / 2 - 200, w / 2 + 300});
        }
    return l;
}
const FilmCorner humid{99, 939e6};
const SurfaceCircuit divider{{3., std::nullopt, 0.}, {{0, 1, 9e6}, {1, 2, 1e6}}};

TEST_CASE("Isolated chip lands include paths around the ends", "[cn][796]") {
    const double expected[] = {4.16, 2.92, 2.48, 3.16, 1.94};
    double previous = 0;
    for (int i = 0; i < 5; ++i) {
        auto layout = coupon(i, false);
        layout.pitch_um = 25;
        auto r = solve_surface_flux(layout, {{1., 0.}, {}}, humid);
        REQUIRE_FALSE(r.unassessed);
        double squares = -r.squares[0][1];
        CHECK(std::abs(squares - expected[i]) < .005);
        CHECK(r.refinement_fraction <= .02);
        if (i == 3) CHECK(squares > previous);
        previous = squares;
    }
}

TEST_CASE("Flux shifts the ADC midpoint, exposed test point increases error, slots reduce it", "[cn][796]") {
    auto reading = [](SurfaceLayout l) {
        auto a = solve_surface_flux(l, divider, humid);
        REQUIRE_FALSE(a.unassessed);
        double balance = 0;
        for (std::size_t i = 0; i < a.nodes.size(); ++i) {
            balance += a.nodes[i].leakage_into_node_a;
            for (std::size_t j = 0; j < a.nodes.size(); ++j) CHECK(a.squares[i][j] == a.squares[j][i]);
            CHECK(std::abs(std::accumulate(a.squares[i].begin(), a.squares[i].end(), 0.)) < 1e-12);
        }
        CHECK(std::abs(balance) < 1e-18);
        auto mid = a.nodes[1];
        CHECK(mid.high_impedance);
        CHECK(std::abs(mid.thevenin_ohm - 900000) < 1e-6);
        CHECK(std::abs(mid.dry_v - .3) < 1e-12);
        CHECK(std::abs(mid.error_v - mid.leakage_into_node_a * mid.thevenin_ohm) < 1e-12);
        return mid.wet_v * 10;
    };
    double plain = reading(coupon(1, true));
    CHECK(std::abs(plain - 3.063) < .002);
    CHECK(std::abs((plain / 3 - 1) * 100 - 2.09) < .01);
    CHECK(std::abs((reading(coupon(1, true, true)) / 3 - 1) * 100 - 4.86) < .03);
    auto before = reading(coupon(2, true));
    auto after = reading(coupon(2, true, false, true));
    CHECK(std::abs((before - 3) / (after - 3) - 2.6) < .06);
}

SurfaceLayout strip() {
    Box a{0, 0, 100, 500}, b{1100, 0, 1200, 500};
    return {{0, 0, 1200, 500}, 100, {{0, a, a}, {1, b, b}}, {}};
}
TEST_CASE("Analytical film, masked copper, driven guard ring and interrupted sheet", "[cn][796]") {
    auto l = strip();
    const SurfaceCircuit bridge{{3., std::nullopt, 0., std::nullopt},
                                {{0, 1, 500000}, {1, 2, 500000}, {0, 3, 1e5}, {3, 2, 1e5}}};
    l.lands.push_back({2, {200, 0, 300, 500}, std::nullopt});
    auto a = solve_surface_flux(l, bridge, humid);
    REQUIRE_FALSE(a.unassessed);
    CHECK(a.nodes[1].high_impedance);
    CHECK_FALSE(a.nodes[3].high_impedance);
    CHECK(std::abs(a.nodes[3].wet_v - 1.5) < 1e-12);
    CHECK(std::abs(-*humid.sheet_ohm / a.squares[0][1] - 939e6 * 1000 / 500) < 1.);
    auto refined = l;
    refined.pitch_um /= 2;
    const auto fine = solve_surface_flux(refined, bridge, humid);
    REQUIRE_FALSE(fine.unassessed);
    CHECK(std::abs(fine.squares[0][1] - a.squares[0][1]) < 1e-10);
    CHECK(fine.refinement_fraction <= .02);
    auto drier = solve_surface_flux(l, bridge, {60, 939e9});
    REQUIRE_FALSE(drier.unassessed);
    CHECK(drier.nodes[1].error_v < a.nodes[1].error_v / 999);
    l.slots.push_back({500, 0, 600, 500});
    auto cut = solve_surface_flux(l, bridge, humid);
    REQUIRE_FALSE(cut.unassessed);
    CHECK(std::abs(cut.nodes[1].error_v) < 1e-10);
    l.slots.clear();
    l.roi = {0, -200, 1500, 700};
    l.pitch_um = 20;
    for (Box b : std::vector<Box>{
             {900, -100, 1000, 600}, {1300, -100, 1400, 600}, {900, -200, 1400, -100}, {900, 600, 1400, 700}})
        l.lands.push_back({4, b, b});
    auto guarded = bridge;
    guarded.fixed_v.push_back(1.5);
    auto g = solve_surface_flux(l, guarded, humid);
    REQUIRE_FALSE(g.unassessed);
    CHECK(std::abs(g.nodes[1].error_v) < 1e-10);
    CHECK(std::abs(g.nodes[4].leakage_into_node_a) > 1e-12);
}

TEST_CASE("No inferred RH conversion, shorted contacts, unconverged mesh or floating circuit", "[cn][796]") {
    auto l = strip();
    CHECK(solve_surface_flux(l, divider, {99, {}}).unassessed);
    CHECK(solve_surface_flux(l, divider, {101, 939e6}).unassessed);
    CHECK(solve_surface_flux(l, {{0., std::nullopt}, {}}, humid).unassessed);
    CHECK(solve_surface_flux(l, {{0., 1.}, {{0, 2, 1.}}}, humid).unassessed);
    CHECK(solve_surface_flux(l, {{0., nan_value}, {}}, humid).unassessed);
    l.lands[0].opening = Box{};
    CHECK(solve_surface_flux(l, divider, humid).unassessed);
    l = strip();
    l.lands[1].copper = l.lands[0].copper;
    l.lands[1].opening = l.lands[0].opening;
    CHECK(solve_surface_flux(l, divider, humid).unassessed);
    l = strip();
    l.slots.push_back({0, 0, 2000, 10});
    CHECK(solve_surface_flux(l, divider, humid).unassessed);
    l = coupon(0, false);
    l.pitch_um = 500;
    CHECK(solve_surface_flux(l, divider, humid).unassessed);
}

// Use the same contacts as Note 34. Set the 5 um inset in the mask record.
// The slot edges and the mask apertures must come from the KiCad reader.
KiCadPcb coupon_board(const SurfaceLayout &l, const std::string &extra = {}) {
    std::ostringstream s;
    s.imbue(std::locale::classic());
    s << R"((kicad_pcb (version 20260206) (generator "pcbnew")
      (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
      (setup (pad_to_mask_clearance -0.005))
      (net 1 "CELL") (net 2 "ADC") (net 3 "GND") (net 4 "OTHER") (net 5 "GUARD")
      (gr_rect (start -10 -10) (end 10 10) (layer "Edge.Cuts"))
      (footprint "Test:Coupon" (layer "F.Cu") (at 0 0) (property "Reference" "J1")
        (pad "M" smd rect (at 0 0) (size 0.1 0.1) (layers "F.Cu") (net 4 "OTHER"))
        (pad "B" smd rect (at 0 0) (size 0.1 0.1) (layers "B.Cu" "B.Mask") (net 4 "OTHER"))
        (pad "F" smd rect (at 8 8) (size 0.1 0.1) (layers "F.Cu" "F.Mask") (net 4 "OTHER")))";
    const char *names[] = {"CELL", "ADC", "GND", "OTHER", "GUARD"};
    int number = 0;
    for (const auto &land : l.lands) {
        const auto b = land.copper;
        s << "(pad \"" << ++number << "\" smd rect (at " << (b.x0 + b.x1) / 2000 << " " << (b.y0 + b.y1) / 2000
          << ") (size " << (b.x1 - b.x0) / 1000 << " " << (b.y1 - b.y0) / 1000
          << ") (layers \"F.Cu\" \"F.Mask\") (net " << land.node + 1 << " \"" << names[land.node] << "\"))";
    }
    s << ")";
    for (Box b : l.slots)
        s << "(gr_rect (start " << b.x0 / 1000 << " " << b.y0 / 1000 << ") (end " << b.x1 / 1000 << " "
          << b.y1 / 1000 << ") (layer \"Edge.Cuts\"))";
    return read_kicad_pcb(s.str() + extra + ")");
}

TEST_CASE("KiCad pads, a test point and milled slots set the ADC error", "[cn][796]") {
    auto solve = [](const SurfaceLayout &l) {
        const auto pcb = coupon_board(l);
        const SurfaceRegion region{l.roi, l.pitch_um, "F.Cu", {"CELL", "ADC", "GND"}};
        const auto r = solve_surface_flux(pcb, region, divider, humid);
        REQUIRE_FALSE(r.unassessed);
        CHECK(r.refinement_fraction <= 0.02);
        const auto reference = solve_surface_flux(l, divider, humid);
        REQUIRE_FALSE(reference.unassessed);
        CHECK(std::abs(r.nodes[1].wet_v - reference.nodes[1].wet_v) < 1e-10);
        return r;
    };
    const auto plain = solve(coupon(1, true));
    const auto repeat = solve(coupon(1, true));
    CHECK(plain.squares == repeat.squares);
    CHECK(plain.nodes[1].wet_v == repeat.nodes[1].wet_v);
    CHECK(std::abs(10 * plain.nodes[1].wet_v - 3.063) < .002);
    CHECK(std::abs(plain.nodes[1].error_v / .003 - 2.09) < .01);
    const auto point = solve(coupon(1, true, true));
    CHECK(std::abs(point.nodes[1].error_v / .003 - 4.86) < .03);
    const auto before = solve(coupon(2, true));
    const auto after = solve(coupon(2, true, false, true));
    CHECK(before.nodes[1].leakage_into_node_a >= 2.6 * after.nodes[1].leakage_into_node_a);
}

TEST_CASE("A board audit checks the sensitive nodes and the film declaration", "[cn][796][reliability]") {
    namespace rp = kr::reliability_preflight;
    auto l = strip();
    l.pitch_um = 20;
    auto pcb = coupon_board(l);
    rp::SurfaceCheck check{pcb, {l.roi, l.pitch_um, "F.Cu", {"CELL", "ADC", "GND"}}, divider, humid};
    rp::Input input;
    input.surfaces.push_back(check);
    const auto report = rp::audit(input);
    REQUIRE(report.findings.size() == 1);
    const auto &f = report.findings.front();
    CHECK(f.subject == "ADC");
    CHECK(f.verdict == rp::Verdict::Warn);
    CHECK(f.details.at("basis") == "thevenin");
    CHECK(f.measurements.at("wet_v") > .3);
    CHECK(rp::to_json(report).find("surface_leakage") != std::string::npos);
    check.film.rh_percent = 10;
    const auto same_film = rp::audit_surface_leakage(check);
    CHECK(same_film.front().measurements.at("wet_v") == f.measurements.at("wet_v"));
    check.film.sheet_ohm.reset();
    CHECK(rp::audit_surface_leakage(check).front().verdict == rp::Verdict::Unassessed);
    for (double bad : {0., -1., nan_value, std::numeric_limits<double>::infinity()}) {
        check.film.sheet_ohm = bad;
        CHECK(solve_surface_flux(pcb, check.region, divider, check.film).unassessed);
    }
    check.film = humid;
    check.circuit.branches[1].ohm = 1e5;
    CHECK(rp::audit_surface_leakage(check).front().verdict == rp::Verdict::Pass);
    check.region.layer = "B.Cu";
    CHECK(rp::audit_surface_leakage(check).front().verdict == rp::Verdict::Unassessed);
    check.region.layer = "In1.Cu";
    CHECK(solve_surface_flux(pcb, check.region, divider, humid).unassessed);
    check.region.layer = "F.Cu";
    check.region.nets[2] = "ADC";
    CHECK(solve_surface_flux(pcb, check.region, divider, humid).unassessed);
    check.region.nets[2] = "GND";
    const auto invalid = coupon_board(l, R"((footprint "Test:Probe" (layer "F.Cu") (at 0.6 0.25)
        (property "Reference" "TP1") (solder_mask_margin unknown)
        (pad "1" smd rect (at 0 0) (size 0.2 0.2) (layers "F.Cu" "F.Mask") (net 2 "ADC"))))");
    CHECK(solve_surface_flux(invalid, check.region, divider, humid).unassessed);
    pcb = coupon_board(l, R"((footprint "Crystal:Watch" (layer "F.Cu") (at 0.85 0.25)
        (property "Reference" "Y1") (property "Value" "32.768 kHz")
        (pad "1" smd circle (at 0 0) (size 0.3 0.3) (layers "F.Cu" "*.Mask") (net 2 "ADC"))))");
    check.region.pitch_um = 10;
    auto crystal = rp::audit_surface_leakage(check);
    REQUIRE(crystal.front().verdict == rp::Verdict::Warn);
    CHECK(crystal.front().details.at("basis") == "watch_crystal");
}

TEST_CASE("A curved aperture exposes less copper than its box", "[cn][796]") {
    const auto l = strip();
    const SurfaceRegion region{l.roi, 10, "F.Cu", {"CELL", "ADC", "GND"}};
    auto solve = [&](const std::string &shape) {
        const auto pcb = coupon_board(l, R"((footprint "Test:Probe" (layer "F.Cu") (at 0.6 0.25)
            (property "Reference" "TP1") (solder_mask_margin -0.02)
            (pad "1" smd )" + shape + R"( (at 0 0 90) (size 0.4 0.4) (roundrect_rratio 0.25)
            (layers "F.Cu" "F.Mask") (net 2 "ADC"))))");
        const auto result = solve_surface_flux(pcb, region, divider, humid);
        REQUIRE_FALSE(result.unassessed);
        return -result.squares[0][1];
    };
    const auto rectangle = solve("rect");
    const auto rounded = solve("roundrect");
    CHECK(solve("circle") < rounded);
    CHECK(rounded < rectangle);
}

TEST_CASE("A driven ring intercepts current on the board", "[cn][796]") {
    auto l = strip();
    l.roi = {0, -250, 1500, 750};
    const SurfaceRegion region{l.roi, 20, "F.Cu", {"CELL", "ADC", "GND", "GUARD"}};
    auto guarded = divider;
    guarded.fixed_v.push_back(.3);
    const auto pcb = coupon_board(l, R"((footprint "Test:Ring" (layer "F.Cu") (at 0 0)
        (property "Reference" "J2") (solder_mask_margin 0)
        (pad "1" smd rect (at 0.95 0.25) (size 0.1 0.7) (layers "F.Cu" "F.Mask") (net 5 "GUARD"))
        (pad "2" smd rect (at 1.35 0.25) (size 0.1 0.7) (layers "F.Cu" "F.Mask") (net 5 "GUARD"))
        (pad "3" smd rect (at 1.15 -0.15) (size 0.5 0.1) (layers "F.Cu" "F.Mask") (net 5 "GUARD"))
        (pad "4" smd rect (at 1.15 0.65) (size 0.5 0.1) (layers "F.Cu" "F.Mask") (net 5 "GUARD"))))");
    const auto result = solve_surface_flux(pcb, region, guarded, humid);
    REQUIRE_FALSE(result.unassessed);
    CHECK(std::abs(result.nodes[1].error_v) < 1e-10);
    CHECK(std::abs(result.nodes[3].leakage_into_node_a) > 1e-12);
}

TEST_CASE("Open-drain rise, sink limits and mixed drive handoff", "[cn][808]") {
    BusPhase b{400e3, 3.3, 50e-12, 4700, .4, .003, false, false, {}, {}, {}};
    auto a = audit_bus(b);
    CHECK(a.verdict == Verdict::pass);
    CHECK(std::abs(a.max_ohm - 7080) < 2);
    CHECK(std::abs(a.min_ohm - 966.67) < .01);
    CHECK(std::abs(a.rise_s - 199.1155e-9) < 1e-13);
    b.od_hz = 1e6;
    CHECK(std::abs(audit_bus(b).max_ohm - 2830) < 3);
    CHECK(audit_bus(b).verdict == Verdict::fail);
    b.pullup_ohm = 500;
    CHECK(audit_bus(b).verdict == Verdict::fail);
    b.pullup_ohm = 2200;
    b.mixed = b.legacy_present = true;
    CHECK(audit_bus(b).verdict == Verdict::unassessed);
    b.high_pulse_s = 40e-9;
    b.od_released_before_push_pull = true;
    CHECK(audit_bus(b).verdict == Verdict::unassessed);
    b.legacy_spike_filter_s = 50e-9;
    CHECK(audit_bus(b).verdict == Verdict::pass);
    b.legacy_spike_filter_s = 30e-9;
    CHECK(audit_bus(b).legacy_conflict);
    b.legacy_spike_filter_s = 50e-9;
    b.high_pulse_s = 50e-9;
    CHECK(audit_bus(b).legacy_conflict);
    b.high_pulse_s = 40e-9;
    b.od_released_before_push_pull = false;
    CHECK(audit_bus(b).contention);
    CHECK(audit_bus(b).verdict == Verdict::fail);
    b.sink_a.reset();
    CHECK(audit_bus(b).verdict == Verdict::unassessed);
}

TEST_CASE("Optical saturation at minimum CTR competes with collector rise time", "[cn][808]") {
    OptoSpec o{5, .005, 1000, .2, .5, 0, 20e-12, 1e-6};
    CHECK(audit_opto(o).verdict == Verdict::fail);
    CHECK(std::abs(audit_opto(o).saturation_margin_a + .0023) < 1e-12);
    o.pullup_ohm = 10000;
    CHECK(audit_opto(o).verdict == Verdict::pass);
    o.aging_loss_fraction = .5;
    CHECK(audit_opto(o).verdict == Verdict::pass);
    CHECK(std::abs(audit_opto(o).saturation_margin_a - .00077) < 1e-12);
    o.pullup_ohm = 3300;
    CHECK(audit_opto(o).verdict == Verdict::fail);
    o.pullup_ohm = 100000;
    CHECK(audit_opto(o).verdict == Verdict::fail);
    o.aging_loss_fraction.reset();
    CHECK(audit_opto(o).verdict == Verdict::unassessed);
    o.aging_loss_fraction = .5;
    o.min_ctr_at_temperature.reset();
    CHECK(audit_opto(o).verdict == Verdict::unassessed);
}

TEST_CASE("A rated zero-ohm jumper contributes series drop and package heat", "[cn][808]") {
    JumperSpec j{.05, 2, .1};
    auto a = audit_jumper(j, 2);
    CHECK(a.verdict == Verdict::pass);
    CHECK(a.drop_v == .1);
    CHECK(a.power_w == .2);
    auto overload = audit_jumper(j, -2.5);
    CHECK(overload.excess_drop);
    CHECK(overload.overcurrent);
    CHECK(overload.verdict == Verdict::fail);
    PinVminResult pin;
    pin.current_a = 2;
    pin.v_pin_v = 3.3;
    pin.v_min_v = 3.25;
    PartHeatSource heat;
    CHECK(apply_series_jumper(j, pin, heat).verdict == Verdict::pass);
    CHECK(heat.power_w == .2);
    CHECK(pin.dv_supply_v == .1);
    CHECK_FALSE(pin.vmin_passed);
    REQUIRE(pin.margin_v);
    CHECK(std::abs(*pin.margin_v + .05) < 1e-12);
    j.max_ohm = 0;
    CHECK(apply_series_jumper(j, pin, heat).verdict == Verdict::unassessed);
    CHECK_FALSE(pin.vmin_checked);
    CHECK_FALSE(pin.vmin_passed);
    CHECK(heat.power_w == .2);
    j.max_ohm = .02;
    j.rated_a.reset();
    CHECK(audit_jumper(j, 0).verdict == Verdict::unassessed);
}

TEST_CASE("Run length wrap is lossless and corrected trigger aligns co-simulation", "[cn][808]") {
    using Logic = MixedSignalCoSimulator::Logic;
    std::vector<CaptureWord> w{{0, 65535}, {0, 15}, {1, 0}, {1, 4}};
    CaptureTiming t{5, 2, 16};
    auto a = import_logic_capture(w, t);
    REQUIRE(a.comparable);
    REQUIRE(a.runs.size() == 2);
    CHECK(a.runs.front().begin_fs == -65536 * 5);
    CHECK(a.runs.front().end_fs == 80);
    CHECK(a.runs.back().begin_fs == 80);
    CHECK(a.runs.back().end_fs == 110);
    std::vector<MixedSignalCoSimulator::Change> e{
        {-65536 * 5, 0, "D", Logic::zero}, {0, 0, "CLK", Logic::one}, {79, 0, "D", Logic::one}};
    CHECK(compare_capture(w, t, 0, {}, "D") == Verdict::unassessed);
    auto compare = [&]() { return compare_capture(w, t, 0, e, "D"); };
    CHECK(compare() == Verdict::pass);
    e.back().time = 81;
    CHECK(compare() == Verdict::fail);
    e.back().value = Logic::X;
    CHECK(compare() == Verdict::unassessed);
    e.back().value = Logic::one;
    e.back().time = -65536 * 5;
    CHECK(compare() == Verdict::unassessed);
    e.back().time = 80;
    e.back().value = Logic::one;
    w[1].unknown = true;
    CHECK(compare() == Verdict::unassessed);
    auto gap = import_logic_capture(w, t);
    REQUIRE(gap.runs.size() == 3);
    CHECK_FALSE(gap.runs[1].levels);
    w[1].unknown = false;
    w[1].loss_marker = true;
    CHECK(import_logic_capture(w, t).overflow);
    CHECK(compare() == Verdict::unassessed);
    t.trigger_latency_samples.reset();
    CHECK_FALSE(import_logic_capture(w, t).comparable);
    t.trigger_latency_samples = 100000;
    CHECK_FALSE(import_logic_capture(w, t).comparable);
    t = {std::numeric_limits<std::int64_t>::max(), 0, 0};
    CHECK_FALSE(import_logic_capture(w, t).comparable);
}

TEST_CASE("8192 FIFO words fit, the next undrained word invalidates comparison", "[cn][808]") {
    std::vector<CaptureWord> w(8192, CaptureWord{1, 0});
    CaptureTiming t{1, 0, 0};
    REQUIRE(import_logic_capture(w, t).comparable);
    w.push_back({0, 0});
    auto a = import_logic_capture(w, t);
    CHECK(a.overflow);
    CHECK_FALSE(a.comparable);
    REQUIRE(a.runs.size() == 2);
    CHECK_FALSE(a.runs.back().levels);
    CHECK(a.runs.back().begin_fs == 8192);
    std::vector<MixedSignalCoSimulator::Change> e{{0, 0, "D", MixedSignalCoSimulator::Logic::one},
                                                  {8192, 0, "D", MixedSignalCoSimulator::Logic::zero}};
    CHECK(compare_capture(w, t, 0, e, "D") == Verdict::unassessed);
    w.back().drained_before = 1;
    CHECK(compare_capture(w, t, 0, e, "D") == Verdict::pass);
    w.front().drained_before = 1;
    CHECK_FALSE(import_logic_capture(w, t).comparable);
}
} // namespace
