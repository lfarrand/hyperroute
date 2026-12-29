// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/sar_prescreen.hpp"
#include "strict_json.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <limits>
#include <stdexcept>

namespace {
using namespace kr;
using Catch::Approx;
constexpr auto limb = SarExposure::extremity_10g;
constexpr double side10 = 21.54434690031884;

SarTransmitter radio(double dbm = 0, double mm = 5, double mhz = 2450) {
    SarTransmitter t;
    t.frequency_mhz = mhz;
    t.conducted_peak_dbm = dbm;
    t.separation_mm = mm;
    t.tune_up_tolerance_db = 0;
    t.gain_dbi = 0;
    return t;
}

SarReport one(const SarTransmitter& t, SarExposure exposure = SarExposure::head_body_1g) {
    return SarPreScreener::screen(std::span(&t, 1), exposure);
}

SarFieldGrid uniform(std::size_t n = 24, double pitch = 1) {
    SarFieldGrid g;
    g.cells = {n,n,n};
    g.pitch_mm = {pitch,pitch,pitch};
    g.frequency_mhz = 2450;
    g.reference_conducted_mw = 1000;
    g.density_kg_m3 = 1000;
    g.phasor = SarPhasor::peak;
    g.geometry_pose_id = "flat-01";
    g.field_validation_id = "analytic-01";
    g.electric_v_m.resize(n*n*n);
    for (auto& e : g.electric_v_m) e[0] = 20;
    return g;
}

SarReport fields(const SarFieldGrid& g, double dbm = 30) {
    auto t = radio(dbm);
    t.field = &g;
    return one(t);
}

void check_banners(const detail::JsonValue& v) {
    if (v.kind == detail::JsonValue::Kind::Object) {
        REQUIRE(v.obj_val.at("unvalidated_prescreen_only").bool_val);
        REQUIRE(v.obj_val.at("certification_status").str_val ==
                "UNVALIDATED_PRESCREEN_NOT_FOR_REGULATORY_SUBMISSION");
        REQUIRE(v.obj_val.at("disclaimer").str_val.starts_with(
            "Accredited lab SAR testing is mandatory for compliance"));
        for (const auto& [key, value] : v.obj_val) check_banners(value);
    }
    for (const auto& value : v.arr_val) check_banners(value);
}

void check_json(const SarReport& r) {
    STATIC_REQUIRE(SarReport::unvalidated_prescreen_only);
    REQUIRE(r.summary.find("unvalidated_prescreen_only: true") != std::string::npos);
    REQUIRE(r.summary.find(SarNotice::certification_status) != std::string::npos);
    REQUIRE(r.summary.find(SarNotice::disclaimer) != std::string::npos);
    detail::JsonValue v;
    std::string error;
    REQUIRE(detail::StrictJsonParser(r.json).parse(v, error));
    check_banners(v);
}
} // namespace

TEST_CASE("SAR screen distinguishes analytical bounds from internal fields", "[sar]") {
    auto ble = radio();
    const auto r = one(ble);
    check_json(r);
    REQUIRE(r.json == one(ble).json);
    const auto& c = r.channels.at(0);
    CHECK(c.d01_excluded);
    CHECK(c.d04_excluded == true);
    CHECK(c.rss102_excluded == true);
    CHECK(c.field_provenance == "analytical_bound_only");
    CHECK_FALSE(c.absorption);
    CHECK(r.json.find("pssar") == std::string::npos);
    auto lte = radio(23, 5, 1900);
    const auto high = one(lte);
    CHECK_FALSE(high.channels.front().d01_excluded);
    CHECK(high.d04_excluded == false);
    CHECK(high.channels.front().rss102_excluded == false);
    CHECK(high.summary.find("SAR testing required") != std::string::npos);
    lte.duty_cycle = .01;
    lte.tune_up_tolerance_db = 2;
    CHECK(one(lte).channels.front().average_mw == Approx(std::sqrt(10.)));
    CHECK(one(lte).channels.front().d01_excluded);
}

TEST_CASE("SAR D01 clamp, rounding, distance slopes and exposure mass", "[sar]") {
    auto t = radio(10 * std::log10(15.49), 0, 1000);
    CHECK(one(t).channels[0].d01_threshold_mw == 15);
    CHECK(one(t).channels[0].d01_excluded);
    t.conducted_peak_dbm = 10 * std::log10(15.51);
    CHECK_FALSE(one(t).channels[0].d01_excluded);
    CHECK(one(t, limb).channels[0].d01_excluded);
    CHECK(one(t, limb).channels[0].d01_threshold_mw == 37.5);
    t.conducted_peak_dbm = 10 * std::log10(38.);
    CHECK_FALSE(one(t, limb).channels[0].d01_excluded);
    CHECK(one(radio(20,50,1000)).channels[0].d01_threshold_mw == 150);
    CHECK(one(radio(20,60,900)).channels[0].d01_threshold_mw == Approx(150/std::sqrt(.9)+60));
    CHECK(one(radio(23,60,4000)).channels[0].d01_excluded == false);
    CHECK(one(radio(23,60,4000), limb).channels[0].d01_threshold_mw == Approx(287.5));
}

TEST_CASE("SAR D04 and RSS-102 use distinct power and distance rules", "[sar]") {
    auto t = radio(3, 7);
    CHECK(one(t).channels[0].rss102_threshold_mw == 3);
    CHECK(one(t, limb).channels[0].rss102_threshold_mw == 7.5);
    t.gain_dbi = 10;
    auto c = one(t).channels[0];
    CHECK(c.rss102_excluded == false);
    CHECK(*c.d04_ratio == Approx(std::pow(10., 1.085) / *c.d04_threshold_mw));
    t.gain_dbi.reset();
    c = one(t).channels[0];
    CHECK_FALSE(c.rss102_excluded.has_value());
    CHECK_FALSE(c.d04_excluded.has_value());
    CHECK_FALSE(one(radio(6, 4)).channels[0].d04_threshold_mw);
    CHECK(one(radio(0, 0)).d04_excluded == true);
    CHECK(one(radio(10, 200, 1000)).channels[0].d04_threshold_mw == 2040);
    CHECK(*one(radio(0, 20, 4000)).channels[0].d04_threshold_mw == Approx(30));
    CHECK(one(radio(0, 10, 2175)).channels[0].rss102_threshold_mw == 8.5);
    CHECK(one(radio(0, 60, 5800)).channels[0].rss102_threshold_mw == 128);
    CHECK_FALSE(one(radio(0, 10, 6000)).channels[0].rss102_threshold_mw);
}

TEST_CASE("SAR simultaneous screening separates Pth, SAR sums and all SPLSR pairs", "[sar]") {
    std::array tx{radio(3), radio(3)};
    const auto r = SarPreScreener::screen(tx);
    check_json(r);
    REQUIRE(r.channels[0].d04_excluded == true);
    CHECK(SarPreScreener::screen(std::array{radio(8),radio(8)}).d01_power_ratio_sum > 1);
    CHECK(*r.d04_ratio_sum > 1);
    CHECK(r.d04_excluded == false);
    CHECK(r.simultaneous_excluded == true);
    tx[0] = radio(23);
    CHECK_FALSE(SarPreScreener::screen(tx).simultaneous_excluded.has_value());
    tx[0].reported_sar_w_kg = 1.2;
    tx[1].reported_sar_w_kg = .8;
    auto failed = SarPreScreener::screen(tx);
    CHECK(*failed.d01_sar_ratio_sum == Approx(1.25));
    CHECK(failed.simultaneous_excluded == false);
    tx[0].peak_mm = SarPoint{};
    tx[1].peak_mm = SarPoint{};
    CHECK_FALSE(SarPreScreener::screen(tx).worst_splsr);
    tx[1].peak_mm = SarPoint{0,0,20};
    failed = SarPreScreener::screen(tx);
    CHECK(failed.worst_splsr == .14);
    CHECK(failed.simultaneous_excluded == false);
    tx[1].peak_mm = SarPoint{0,0,70};
    CHECK(SarPreScreener::screen(tx).simultaneous_excluded == true);
    tx[0].reported_sar_w_kg = 3;
    tx[1].reported_sar_w_kg = 2;
    tx[1].peak_mm = SarPoint{120,0,0};
    CHECK(SarPreScreener::screen(tx, limb).simultaneous_excluded == true);
    std::array three{tx[0], tx[1], tx[1]};
    CHECK(SarPreScreener::screen(three, limb).simultaneous_excluded == false);
    tx = {radio(-5,1),radio(-5,1)};
    CHECK(SarPreScreener::screen(tx).d04_excluded == true);
    tx = {radio(0,1),radio(0,1)};
    CHECK_FALSE(SarPreScreener::screen(tx).d04_excluded.has_value());
    tx[0].nearest_radiator_mm = tx[1].nearest_radiator_mm = 20;
    CHECK(SarPreScreener::screen(tx).d04_excluded == true);
    tx[0].nearest_radiator_mm = 19;
    CHECK_FALSE(SarPreScreener::screen(tx).d04_excluded.has_value());
    tx = {radio(0,55),radio(0,55)};
    CHECK(SarPreScreener::screen(tx, limb).d01_sar_ratio_sum == .5);
    CHECK(SarPreScreener::screen(tx).d01_sar_ratio_sum == .5);
}

TEST_CASE("SAR dielectric anchors and interpolation stay inside the table", "[sar]") {
    using S = SarPreScreener;
    CHECK(S::phantom(300, SarLiquid::head).epsilon_r == 45.3);
    CHECK(S::phantom(6000, SarLiquid::body).sigma_s_m == 5.48);
    CHECK(S::phantom(2450, SarLiquid::legacy_body).sigma_s_m == 1.95);
    const auto p = S::phantom(std::sqrt(2450.*2600), SarLiquid::head);
    CHECK(p.sigma_s_m == Approx(1.88));
    CHECK(p.epsilon_r == Approx(39.1));
    CHECK(p.density_kg_m3 == 1000);
    CHECK_THROWS_AS(S::phantom(5900, SarLiquid::legacy_body), std::invalid_argument);
    CHECK_THROWS_AS(one(radio(0,5,299)), std::invalid_argument);
    CHECK_THROWS_AS(one(radio(0,5,6001)), std::invalid_argument);
}

TEST_CASE("SAR vector peak and RMS phasors conserve absorbed power at either drive", "[sar]") {
    auto g = uniform();
    for (auto& e : g.electric_v_m) {
        e[0] = {20,10};
        e[1] = {10,0};
        e[2] = {0,20};
    }
    g.field_validation_id = "analytic-\"01\"";
    const auto r = fields(g);
    REQUIRE(r.channels.front().field_provenance == "imported_fullwave_e_field");
    check_json(r);
    CHECK(r.json == fields(g).json);
    const auto& a = *r.channels[0].absorption;
    REQUIRE(a.peak_1g);
    REQUIRE(a.peak_10g);
    CHECK(a.reference_relative_error_1g < .005);
    CHECK(a.reference_relative_error_10g < .005);
    CHECK(a.max_local_w_kg == Approx(.9));
    CHECK(a.absorbed_power_w == Approx(.9 * .024 * .024 * .024 * 1000));
    CHECK(a.peak_1g->w_kg == Approx(.9));
    CHECK(a.peak_10g->w_kg == Approx(.9));
    CHECK(*a.fcc_1g_margin_w_kg == Approx(.7));
    CHECK(*a.icnirp_10g_margin_w_kg == Approx(1.1));
    CHECK(*a.extremity_10g_margin_w_kg == Approx(3.1));
    g.phasor = SarPhasor::rms;
    for (auto& e : g.electric_v_m) for (auto& v : e) v /= std::sqrt(2.);
    CHECK(fields(g).channels.front().absorption->max_local_w_kg == Approx(.9));
    const auto twice = *fields(g,30+10*std::log10(2.)).channels.front().absorption;
    CHECK(twice.absorbed_power_w == Approx(2*a.absorbed_power_w));
    CHECK(twice.peak_10g->w_kg == Approx(1.8));
    auto t = radio(30);
    t.duty_cycle = .5;
    t.field = &g;
    CHECK(one(t).channels[0].absorption->peak_1g->w_kg == Approx(.45));
}

TEST_CASE("SAR exponential volume resolves both cubes at a shifted air interface", "[sar]") {
    auto g = uniform(28);
    g.origin_mm = {-10,5,10};
    g.pitch_mm = {1.1,1.2,1};
    g.conductivity_s_m.resize(g.electric_v_m.size());
    for (std::size_t i = 0; i < g.electric_v_m.size(); ++i) {
        const auto z = i / (28*28);
        g.conductivity_s_m[i] = z < 3 ? 0 : 1.8;
        g.electric_v_m[i][0] = 20 * std::exp(-(static_cast<double>(z)-2.5) / 20);
    }
    const auto a = *fields(g).channels[0].absorption;
    REQUIRE(a.peak_1g);
    REQUIRE(a.peak_10g);
    auto mean = [](double side) { return .36 * 10 / side * (1-std::exp(-side/10)); };
    CHECK(a.peak_1g->w_kg == Approx(mean(10)).epsilon(.005));
    CHECK(a.peak_10g->w_kg == Approx(mean(side10)).epsilon(.005));
    CHECK(a.absorbed_power_w == Approx(mean(25) * 28*28*25*1.1*1.2*1e-6).epsilon(.005));
    CHECK(a.peak_1g->centre_mm[2] == Approx(18));
    CHECK(a.peak_10g->centre_mm[2] == Approx(13 + side10/2));
    CHECK(a.boundary_truncated_1g);
    CHECK(a.boundary_truncated_10g);
}

TEST_CASE("SAR heterogeneous corner hotspot survives refinement and reversed box alignment", "[sar]") {
    for (std::size_t n : {24,48}) {
        const double h = 24./static_cast<double>(n);
        auto g = uniform(n,h);
        g.conductivity_s_m.resize(n*n*n);
        for (std::size_t i = 0; i < n*n*n; ++i) {
            const bool corner = i % n >= n/2 && (i/n)%n < n/2 && i/(n*n) >= n/2;
            g.conductivity_s_m[i] = corner ? 10. : 1.;
        }
        const auto a = *fields(g).channels[0].absorption;
        REQUIRE(a.peak_10g);
        CHECK(a.peak_1g->w_kg == Approx(2));
        CHECK(*a.fcc_1g_margin_w_kg == Approx(-.4));
        CHECK(a.peak_10g->w_kg == Approx(.2 + 1.8*1728/10000));
        CHECK(a.peak_10g->centre_mm[0] == Approx(24-side10/2));
        CHECK(a.peak_10g->centre_mm[1] == Approx(side10/2));
        CHECK(a.peak_10g->centre_mm[2] == Approx(24-side10/2));
    }
}

TEST_CASE("SAR never substitutes smaller masses or misses an isolated maximum", "[sar]") {
    auto g = uniform(12);
    const auto r = fields(g);
    check_json(r);
    auto a = *r.channels.front().absorption;
    CHECK(a.peak_1g);
    CHECK_FALSE(a.peak_10g);
    CHECK_FALSE(a.icnirp_10g_margin_w_kg);
    CHECK(a.boundary_truncated_10g);
    g.conductivity_s_m.assign(12*12*12,1.);
    g.conductivity_s_m[0] = 10;
    g.conductivity_s_m[1] = 0;
    a = *fields(g).channels.front().absorption;
    CHECK_FALSE(a.peak_1g);
    CHECK(a.boundary_truncated_1g);
}

TEST_CASE("SAR rejects missing evidence and invalid numerical inputs", "[sar]") {
    CHECK_THROWS_AS(SarPreScreener::screen({}), std::invalid_argument);
    auto t = radio();
    t.separation_mm.reset();
    CHECK_THROWS_AS(one(t), std::invalid_argument);
    t.separation_mm = 5;
    t.tune_up_tolerance_db.reset();
    CHECK_THROWS_AS(one(t), std::invalid_argument);
    t.tune_up_tolerance_db = 0;
    t.duty_cycle = 1.1;
    CHECK_THROWS_AS(one(t), std::invalid_argument);
    CHECK_THROWS_AS(one(radio(-5000)), std::invalid_argument);
    CHECK_THROWS_AS(one(radio(0,201)), std::invalid_argument);
    auto g = uniform(3);
    SECTION("missing density") { g.density_kg_m3 = 0; }
    SECTION("different frequency") { g.frequency_mhz = 900; }
    SECTION("no phasor convention") { g.phasor.reset(); }
    SECTION("misleading identifier") { g.geometry_pose_id = "CERTIFIED"; }
    SECTION("no evidence") { g.field_validation_id.clear(); }
    SECTION("invalid reference") { g.reference_conducted_mw = 0; }
    SECTION("overflows dimensions") { g.cells[2] = std::numeric_limits<std::size_t>::max(); }
    SECTION("non-finite tissue field") { g.electric_v_m[0][1] = std::nan(""); }
    SECTION("truncated field") { g.electric_v_m.clear(); }
    SECTION("invalid conductivity shape") { g.conductivity_s_m = {1}; }
    SECTION("no tissue") { g.conductivity_s_m.resize(27); }
    SECTION("negative loss") { g.conductivity_s_m.assign(27,-1); }
    SECTION("impossible absorption") { g.electric_v_m[0][0] = 1e6; }
    CHECK_THROWS_AS(fields(g), std::invalid_argument);
}
