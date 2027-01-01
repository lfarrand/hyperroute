// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/caf_surface_migration.hpp"
#include "kr/multiphysics_materials.hpp"
#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <cmath>
#include <sstream>

namespace {
using namespace kr::migration;

kr::fem::Sorption resin() {
    kr::MultiphysicsMaterial a{"cured", "Synthetic interface", "AGPL-3.0-or-later", {}};
    a.properties["D_m"] = {"m^2/s", {358.15}, {}, {1e-6}};
    a.properties["C_sat"] = {"kg/m^3", {}, {}, {2}};
    a.properties["beta_m"] = {"m^3/kg", {}, {}, {.001}};
    kr::fem::Sorption data;
    data.record = kr::select_material(a, {});
    return data;
}

Study fixture() {
    Study s;
    s.laminate = "L1";
    s.construction = "P1";
    s.weave = {0, {1, .2}, {1, .2}, {}};
    s.a = {0, 0, .1};
    s.b = {2, 0, .1};
    s.mission.assign(4, Period{1, 85, .85, 12});
    s.dwell_s = 1;
    s.minimum_w = .7;
    s.minimum_tension_mpa = 5;
    auto& m = s.moisture;
    m.mesh.points = {{{0, 0, 0}}, {{1, 0, 0}}, {{1, 1, 0}}, {{0, 1, 0}}};
    m.mesh.cells = {{{0, 1, 2}, 0}, {{0, 2, 3}, 1}};
    m.initial.assign(4, .85);
    m.materials = {resin(), resin()};
    s.interface_nodes = {0, 2};
    m.schedule.assign(4, kr::fem::Climate{85,
                                          1,
                                          1,
                                          {{{0, 1}, kr::fem::Exposure::saturation, .85},
                                           {{2, 3}, kr::fem::Exposure::saturation, .85}}});
    kr::fem::Model model;
    model.mesh = m.mesh;
    model.materials.resize(2);
    for (auto& material : model.materials)
        material.stiffness = kr::fem::isotropic(1000, 0);
    kr::fem::Stage stage;
    stage.activation_c = stage.temperature_c = 85;
    for (size_t i = 0; i < 4; ++i) {
        stage.fixed.push_back({i, 0, .01 * m.mesh.points[i][0]});
        stage.fixed.push_back({i, 1, 0});
    }
    model.stages.assign(4, stage);
    s.mechanics = kr::fem::solve(model);
    const std::vector<bool> wet(4, true);
    s.surface = {Feature::pad,
                 Feature::via,
                 {{0, 2, Barrier::none, Residue::ionic, wet}, {1, 2, Barrier::none, Residue::ionic, wet}}};
    return s;
}

TEST_CASE("1003 follows fibres across the hole walls and stops at a resin gap", "[migration1003]") {
    auto s = fixture();
    const auto warp = trace(s.weave, s.a, s.b);
    REQUIRE(warp.legs.size() == 1);
    CHECK(warp.legs[0].direction == Direction::warp);
    CHECK(std::abs(warp.length_mm - 1.8) < 1e-12);
    s.weave.angle_deg = 90;
    const auto fill = trace(s.weave, s.a, s.b);
    REQUIRE(fill.legs.size() == 1);
    CHECK(fill.legs[0].direction == Direction::fill);
    CHECK(fill.length_mm == warp.length_mm);
    CHECK(trace(s.weave, {0, .2, .1}, {2, .2, .1}).legs.empty());
    s.weave.angle_deg = 45;
    CHECK(trace(s.weave, s.a, s.b).legs.empty());
    CHECK_FALSE(assess(s).first_caf);
    s.weave.angle_deg = 0;
    CHECK(trace(s.weave, {0, .5, .1}, {2, .5, .1}).legs.empty());
    const auto edge = trace(s.weave, {0, .18, .1}, {2, .18, .1});
    REQUIRE(edge.legs.size() == 1);
    CHECK(edge.legs.front().offset_mm == .1);
    CHECK(std::abs(edge.length_mm - 1.88) < 1e-12);
    const Hole staggered{2, 1, .1};
    const auto open = compare(s.weave, s.a, s.b, staggered, -12);
    CHECK_FALSE(open.gain_mm);
    CHECK(std::abs(open.field_change_v_mm + 12 / 1.8) < 1e-12);
    s.weave.bridges = {{0, 2}};
    const auto turn = compare(s.weave, s.a, s.b, staggered, 12);
    REQUIRE(turn.gain_mm);
    REQUIRE(turn.alternative.legs.size() == 2);
    CHECK(std::abs(*turn.gain_mm - 1) < 1e-12);
    CHECK(std::abs(turn.field_change_v_mm - (12 / 2.8 - 12 / 1.8)) < 1e-12);
    const auto reverse = trace(s.weave, staggered, s.a);
    REQUIRE(reverse.legs.size() == 2);
    CHECK(reverse.legs[0].direction == Direction::fill);
    CHECK(reverse.legs[0].bundle == 2);
    CHECK(reverse.length_mm == turn.alternative.length_mm);
    CAPTURE(warp.length_mm, fill.length_mm, turn.alternative.length_mm, turn.field_change_v_mm);
    CHECK(std::abs(reverse.length_mm - 2.8) < 1e-12);
    s.weave.angle_deg = 45;
    s.weave.warp.pitch = s.weave.fill.pitch = std::sqrt(2.);
    s.weave.bridges = {{0, 1}};
    const auto rotated = trace(s.weave, s.a, s.b);
    CHECK(std::abs(rotated.length_mm - (2 * std::sqrt(2.) - .2)) < 1e-12);
    CHECK_THROWS_AS(trace(s.weave, s.a, s.a), std::invalid_argument);
    s.weave.fill.width = 2;
    CHECK_THROWS_AS(trace(s.weave, s.a, s.b), std::invalid_argument);
}

TEST_CASE("1003 uses local moisture and stress at each step", "[migration1003]") {
    auto s = fixture();
    INFO(s.mechanics.unassessed);
    auto r = assess(s);
    INFO(r.caf_unassessed);
    REQUIRE(r.first_caf == 0);
    CHECK(r.first_ecm == 0);
    CHECK(std::abs(r.history[0].tension_mpa - 10) < 1e-10);
    CHECK(std::abs(r.history[0].wetness - .85) < 1e-12);
    s.minimum_tension_mpa = 11;
    CHECK_FALSE(assess(s).first_caf);
    s.minimum_tension_mpa = 5;
    s.moisture.initial.clear();
    CHECK(assess(s).first_caf == 1);
    s.dwell_s = 2;
    s.moisture.schedule[0].surfaces[1].ambient = .3;
    s.mechanics.history[1].samples[0].stress[0] = -2;
    r = assess(s);
    CHECK(r.first_caf == 3);
    CHECK(r.first_ecm == 1);
    CHECK(r.history[0].wetness == .3);
    CHECK(r.history[2].field_v_mm == 0);
    CHECK(std::abs(r.history[3].field_v_mm - 12 / 1.8) < 1e-12);
}

TEST_CASE("1003 requires a continuous ionic film between exposed electrodes", "[migration1003]") {
    auto s = fixture();
    auto& span = s.surface.spans[1];
    for (auto barrier : {Barrier::slot, Barrier::mask_dam, Barrier::hydrophobic}) {
        span.barrier = barrier;
        const auto r = assess(s);
        CHECK_FALSE(r.first_ecm);
        CHECK(r.first_caf == 0);
    }
    span.barrier = Barrier::none;
    for (auto residue : {Residue::clean, Residue::nonionic}) {
        span.residue = residue;
        CHECK_FALSE(assess(s).first_ecm);
    }
    span.residue = Residue::ionic;
    s.surface.a = Feature::masked;
    CHECK_FALSE(assess(s).first_ecm);
    s.surface.a = Feature::bare_copper;
    span.wet = {false, true, false, true};
    s.surface.spans[0].wet = {true, false, true, false};
    CHECK_FALSE(assess(s).first_ecm);
    s.surface.spans[0].wet.assign(4, true);
    s.dwell_s = 2;
    CHECK_FALSE(assess(s).first_ecm);
    span.wet[2] = true;
    CHECK(assess(s).first_ecm == 2);
    span.barrier = Barrier::slot;
    const std::vector<bool> wet(4, true);
    s.surface.spans.push_back({2, 3, Barrier::none, Residue::ionic, wet});
    s.surface.spans.push_back({3, 1, Barrier::none, Residue::ionic, wet});
    const auto bypass = assess(s);
    REQUIRE(bypass.first_ecm == 1);
    CHECK(bypass.history[1].surface_nodes == std::vector<size_t>{0, 2, 3, 1});
}

TEST_CASE("1003 starts a new exposure after a bias reversal or loss of DC", "[migration1003]") {
    auto s = fixture();
    s.mission[2].dc_v = s.mission[3].dc_v = -12;
    s.dwell_s = 2;
    const auto r = assess(s);
    REQUIRE(r.history.size() == 4);
    CHECK(r.history[1].anode == 0);
    CHECK(r.history[1].surface_nodes == std::vector<size_t>{0, 2, 1});
    CHECK(r.history[2].surface_nodes.empty());
    CHECK(r.history[2].field_v_mm == 0);
    CHECK(r.history[3].anode == 1);
    CHECK(r.history[3].surface_nodes == std::vector<size_t>{1, 2, 0});
    for (auto& p : s.mission)
        p.dc_v = 0;
    const auto off = assess(s);
    CHECK_FALSE(off.first_caf);
    CHECK_FALSE(off.first_ecm);
    CHECK_FALSE(off.history[0].anode);
}

// The two hazards are (t/1000)^2 and (t/1200)^3. The shared variance is 2.
// Use equal probability bins. Divide events by their local hazard rates.
std::vector<Coupon> lot(const std::string& name, int count) {
    std::vector<Coupon> rows;
    double carry = .5;
    for (int i = 0; i < count; ++i) {
        const double p = (i + .5) / count;
        const double end = std::min(.7, p);
        double lo = 0, hi = 2000;
        for (int k = 0; k < 60; ++k) {
            const double t = .5 * (lo + hi);
            const double h = t * t / 1e6 + t * t * t / 1.728e9;
            if (1 - 1 / std::sqrt(1 + 2 * h) < end)
                lo = t;
            else
                hi = t;
        }
        if (p > .7)
            rows.push_back({name, hi, true, {}});
        else {
            carry += 1 / (1 + 1.5 * hi / 1728);
            const bool caf = carry >= 1;
            carry -= caf;
            rows.push_back({name, hi, false, caf ? Cause::caf : Cause::ecm});
        }
    }
    return rows;
}

Study calibrated() {
    auto s = fixture();
    s.calibration = {s.laminate, s.construction, s.mission, lot("A", 4000), 2, "Synthetic gamma factor"};
    return s;
}

TEST_CASE("1003 fits first failures and checks a separate lot", "[migration1003]") {
    const auto s = calibrated();
    const auto r = assess(s);
    INFO(r.unassessed);
    REQUIRE(r.life);
    const auto& [caf, ecm, b1, b10] = *r.life;
    CAPTURE(caf.beta, caf.eta_hours, ecm.beta, ecm.eta_hours);
    CHECK(std::abs(caf.beta - 2) < .01);
    CHECK(std::abs(ecm.beta - 3) < .01);
    CHECK(std::abs(caf.eta_hours - 1000) < 2);
    CHECK(std::abs(ecm.eta_hours - 1200) < 2);
    // These limits use central differences of the log likelihood in log
    // shape and log scale. The step for each parameter is 0.0001.
    CHECK(std::abs(b1.lower - 90.523132) < .001);
    CHECK(std::abs(b1.upper - 106.111460) < .001);
    CHECK(std::abs(b10.lower - 302.083475) < .001);
    CHECK(std::abs(b10.upper - 328.423970) < .001);
    const auto held = lot("B", 1000);
    auto verify = [&](Interval q, double reference, int expected) {
        const auto events = std::count_if(held.begin(), held.end(),
                                          [&](const Coupon& c) { return c.failure && c.hours <= q.hours; });
        CAPTURE(q.lower, q.hours, q.upper, events);
        CHECK(q.lower < reference);
        CHECK(q.upper > reference);
        CHECK(std::abs(q.hours - reference) < .5);
        CHECK(std::abs(events - expected) <= 1);
    };
    verify(b1, 98.01576931, 10);
    verify(b10, 314.96392464, 100);
    // The marginal product would give more than 10.2 percent at B10.
    const double a = std::pow(b10.hours / caf.eta_hours, caf.beta);
    const double b = std::pow(b10.hours / ecm.eta_hours, ecm.beta);
    CHECK(std::abs(1 / std::sqrt(1 + 2 * (a + b)) - .9) < 1e-12);
    CHECK(1 / std::sqrt((1 + 2 * a) * (1 + 2 * b)) < .898);
}

TEST_CASE("1003 fits decreasing hazards with the same censor flags", "[migration1003]") {
    auto s = calibrated();
    // This time transformation divides each shape by four.
    for (auto& row : s.calibration.coupons)
        row.hours = 1000 * std::pow(row.hours / 1000, 4);
    const auto r = assess(s);
    INFO(r.unassessed);
    REQUIRE(r.life);
    CHECK(std::abs(r.life->caf.beta - .5) < .003);
    CHECK(std::abs(r.life->ecm.beta - .75) < .003);
    CHECK(std::abs(r.life->b10.hours - 1000 * std::pow(.3149784983, 4)) < .001);
}

TEST_CASE("1003 withholds life when evidence is missing or inconsistent", "[migration1003]") {
    auto s = calibrated();
    auto reject = [&](auto edit) {
        auto copy = s;
        edit(copy);
        const auto r = assess(copy);
        CHECK_FALSE(r.life);
        CHECK(r.unassessed.starts_with("MissingCalibration"));
    };
    reject([](Study& t) { t.laminate.clear(); });
    reject([](Study& t) { t.calibration.laminate = "L2"; });
    reject([](Study& t) { t.calibration.construction.clear(); });
    reject([](Study& t) { t.calibration.coupons.clear(); });
    reject([](Study& t) { t.calibration.coupons.front().lot.clear(); });
    reject([](Study& t) { t.calibration.coupons.front().right_censored.reset(); });
    reject([](Study& t) { t.calibration.coupons.back().failure = Cause::caf; });
    reject([](Study& t) { t.calibration.coupons.back().hours = 0; });
    reject([](Study& t) { t.calibration.mission[0].dc_v = -12; });
    reject([](Study& t) { t.mission.clear(); });
    reject([](Study& t) { t.mission.back().rh = -1; });
    reject([](Study& t) { t.moisture.schedule[1].surfaces[1].ambient = .9; });
    reject([](Study& t) { t.mission[1].dc_v = Period{}.dc_v; });
    reject([](Study& t) { t.calibration.frailty_variance = 0; });
    reject([](Study& t) { t.calibration.frailty_variance.reset(); });
    reject([](Study& t) { t.calibration.dependence_source.clear(); });
    reject([](Study& t) { t.surface.spans.back().wet.clear(); });
    auto partial = s;
    partial.surface.spans[0].wet.clear();
    const auto paths = assess(partial);
    CHECK_FALSE(paths.ecm_unassessed.empty());
    CHECK(paths.first_caf == 0);
    reject([](Study& t) { t.moisture.schedule.clear(); });
    reject([](Study& t) { t.moisture.schedule.back().temperature_c = 90; });
    reject([](Study& t) { t.moisture.materials[0].record.reset(); });
    reject([](Study& t) { t.interface_nodes = {1}; });
    reject([](Study& t) { t.mechanics.history.clear(); });
    reject([](Study& t) { t.mechanics.history.back().samples.clear(); });
    reject([](Study& t) {
        for (auto& row : t.calibration.coupons)
            row.hours = 10;
    });
    for (auto key : {"C_sat", "D_m", "beta_m"}) {
        auto material = resin().record->material;
        material.properties.erase(key);
        s.moisture.materials[1].record = kr::select_material(material, {});
        const auto r = assess(s);
        CHECK_FALSE(r.life);
        CHECK(r.caf_unassessed.find(key) != std::string::npos);
        CHECK(r.first_ecm == 0);
    }
}

// Hexadecimal output keeps every bit of each floating point value.
std::string bytes(const Report& r) {
    std::ostringstream out;
    out << std::hexfloat << r.unassessed << '/' << r.caf_unassessed << '/' << r.ecm_unassessed << '/'
        << r.fibre.length_mm;
    for (auto leg : r.fibre.legs)
        out << '/' << int(leg.direction) << '/' << leg.bundle << '/' << leg.offset_mm << '/'
            << leg.length_mm;
    out << '/' << r.first_caf.value() << '/' << r.first_ecm.value();
    for (const auto& o : r.history) {
        out << '/' << o.seconds << '/' << o.anode.value_or(2) << '/' << o.wetness << '/' << o.tension_mpa
            << '/' << o.field_v_mm;
        for (auto node : o.surface_nodes)
            out << ',' << node;
    }
    const auto& life = r.life.value();
    for (auto fit : {life.caf, life.ecm})
        out << '/' << fit.beta << '/' << fit.eta_hours;
    for (auto q : {life.b1, life.b10})
        out << '/' << q.lower << '/' << q.hours << '/' << q.upper;
    return out.str();
}
TEST_CASE("1003 gives identical bytes on three runs with one and four workers", "[migration1003]") {
    const auto s = calibrated();
    const auto reference = bytes(assess(s));
    for (int run = 0; run < 3; ++run)
        for (unsigned workers : {1u, 4u})
            CHECK(bytes(assess(s, workers)) == reference);
}
} // namespace
