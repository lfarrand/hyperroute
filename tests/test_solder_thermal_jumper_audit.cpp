// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/solder_thermal_jumper_audit.hpp"
#include "route_checks.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <numeric>

namespace {

using namespace kr;
using Catch::Approx;

constexpr double invalid = std::numeric_limits<double>::quiet_NaN();

PlatedJoint joint() {
    return {1.8, .8, .025, .8, 18, 4, 4, .25, .35, 15, 390, 3.45e6, 25, 217, 450, 2, true};
}

Board fixture() {
    Board b;
    b.layers = {{"F.Cu"}, {"B.Cu"}};
    b.boundaries = {{{0, 0}, {10000, 0}, {10000, 10000}, {0, 10000}}};
    b.nets = {{"VCC", {0, 5}, 200, 250, -1, ""}, {"GND", {1, 2, 3, 4}, 200, 300, -1, ""}};
    auto add = [&](Vec2 pos, int net) {
        b.pads.push_back({"U1", std::to_string(b.pads.size() + 1), net, pos,
                          {{0, Shape::circle(pos, 400)}}});
    };
    add({5000, 5000}, 0);
    add({5000, 7000}, 1);
    add({7000, 5000}, 1);
    add({5000, 3000}, 1);
    add({3000, 5000}, 1);
    add({5800, 5000}, 0);
    return b;
}

JumperPerimeter perimeter() {
    return {0, 1, 0, {{{1, 20}, {2, 20}, {3, 20}, {4, 20}}},
            {100, 5, .3, 100}, {48, 5, .5, 60}, 25, 2, 45.5, 12, 10};
}

}  // namespace

TEST_CASE("SAC305 contact limits bracket the nominal tip threshold", "[805]") {
    auto p = joint();
    p.tip_c = 425;
    for (unsigned planes : {2u, 4u}) {
        p.planes = planes;
        p.spokes = 0;
        auto solid = audit_sac305(p, "J1.1");
        p.spokes = 4;
        auto relief = audit_sac305(p, "J1.1");
        REQUIRE(solid);
        REQUIRE(relief);
        CHECK(solid->nominal.required_tip_c == Approx(planes == 4 ? 536 : 365).margin(planes == 4 ? 15 : 2));
        CHECK(relief->nominal.required_tip_c == Approx(planes == 4 ? 402 : 303).margin(planes == 4 ? 15 : 2));
        CHECK(relief->nominal_contact_k_w == 7);
        CHECK(relief->best.required_tip_c < relief->nominal.required_tip_c);
        CHECK(relief->worst.required_tip_c > relief->nominal.required_tip_c);
        CHECK(relief->best.far_side_c > relief->nominal.far_side_c);
        CHECK(relief->worst.far_side_c < relief->nominal.far_side_c);
        REQUIRE(relief->nominal.liquidus_s);
        CHECK(relief->nominal.limitations.find("latent heat") != std::string::npos);
        CHECK(relief->nominal.limitations.find("wetting") != std::string::npos);
        if (planes == 4) {
            REQUIRE(solid->finding);
            CHECK(solid->finding->code == "assembly.solid_pad_unsolderable");
            CHECK(solid->finding->measured == solid->worst.far_side_c);
            CHECK(solid->finding->limit == 217);
            CHECK_FALSE(solid->nominal.liquidus_s);
            REQUIRE(relief->finding);
            CHECK_FALSE(relief->worst.liquidus_s);
        }
    }
    p.contact_k_w = 4;
    auto best = audit_sac305(p, "J1.1");
    REQUIRE(best);
    CHECK(best->nominal.liquidus_s == best->best.liquidus_s);
    p.contact_k_w = 12;
    p.tip_c = 600;
    auto worst = audit_sac305(p, "J1.1");
    REQUIRE(worst);
    CHECK(worst->nominal.liquidus_s == worst->worst.liquidus_s);
    CHECK_FALSE(worst->finding);
}

TEST_CASE("The far side reaches liquidus at the reported time", "[805]") {
    auto p = joint();
    auto ref = audit_sac305(p, "J1.1");
    REQUIRE(ref);
    REQUIRE(ref->nominal.liquidus_s);
    const double crossing = *ref->nominal.liquidus_s;
    REQUIRE(crossing > 0);
    REQUIRE(crossing < p.dwell_s);
    for (int i = 0; i < 3; ++i) {
        p.dwell_s = crossing;
        auto at = audit_sac305(p, "J1.1");
        REQUIRE(at);
        CHECK(at->nominal.far_side_c == Approx(217).margin(1e-9));
        CHECK(at->nominal.liquidus_s == crossing);
        CHECK(at->nominal.required_tip_c == Approx(450));
        p.dwell_s *= .99;
        auto early = audit_sac305(p, "J1.1");
        REQUIRE(early);
        CHECK_FALSE(early->nominal.liquidus_s);
        CHECK(early->nominal.required_tip_c > p.tip_c);
    }
    p.dwell_s = 2;
    p.foil_um *= 2;
    auto heavy = audit_sac305(p, "J1.1");
    REQUIRE(heavy);
    CHECK(heavy->nominal.required_tip_c > ref->nominal.required_tip_c);
}

TEST_CASE("A short barrel approaches the analytic single mass response", "[805]") {
    auto p = joint();
    p.spokes = 0;
    p.board_mm = .001;
    p.barrel_plating_mm = .05;
    p.foil_um = 35;
    p.planes = 2;
    constexpr double pi = std::numbers::pi;
    const double c = 3.45e-3 * pi * ((.9 * .9 - .4 * .4) * 2 * .035 + .05 * .85 * .001);
    const double g = 1. / 7 + 2 * pi * 390 * 35e-6 * 2 / std::log(15 / .9);
    for (double t : {.0005, .001, .002}) {
        p.dwell_s = t;
        auto audit = audit_sac305(p, "J1.1");
        REQUIRE(audit);
        const double rise = 425 / (7 * g) * (1 - std::exp(-g * t / c));
        CHECK(audit->nominal.far_side_c - 25 == Approx(rise).epsilon(.02));
    }
}

TEST_CASE("Only the unsoldered via with relief incurs the via penalty", "[805]") {
    auto p = joint();
    p.soldered = false;
    p.foil_um = 35;
    p.spoke_width_mm = .4;
    p.planes = 2;
    auto via = audit_sac305(p, "V1");
    REQUIRE(via);
    REQUIRE(via->finding);
    CHECK(via->finding->code == "thermal.unnecessary_via_relief");
    CHECK(finding_group(via->finding->code) == FindingGroup::Unreliable);
    CHECK(finding_symptom(via->finding->code) == "more-drc-errors");
    CHECK(via->finding->units == "K/W");
    REQUIRE(via->finding->measured);
    CHECK(*via->finding->measured == Approx(6.1).margin(.1));
    CHECK_FALSE(via->nominal.liquidus_s);
    p.spokes = 0;
    auto solid = audit_sac305(p, "V1");
    REQUIRE(solid);
    CHECK_FALSE(solid->finding);
    CHECK(solid->nominal.relief_penalty_k_w == 0);
}

TEST_CASE("A bad joint cannot give a solderability result", "[805]") {
    CHECK_FALSE(audit_sac305(joint(), ""));
    for (auto field : {&PlatedJoint::contact_k_w, &PlatedJoint::dwell_s, &PlatedJoint::foil_um,
                       &PlatedJoint::tip_c, &PlatedJoint::ambient_c, &PlatedJoint::spoke_width_mm,
                       &PlatedJoint::heat_capacity_j_m3k, &PlatedJoint::conductivity_w_mk}) {
        auto p = joint();
        p.*field = invalid;
        CHECK_FALSE(audit_sac305(p, "J1"));
    }
    // Reject a temperature rise or a crossing time that the solver cannot resolve.
    for (double dwell : {1e-12, 1e20}) {
        auto p = joint();
        p.dwell_s = dwell;
        CHECK_FALSE(audit_sac305(p, "J1"));
    }
    for (double resistance : {3.99, 12.01}) {
        auto p = joint();
        p.contact_k_w = resistance;
        CHECK_FALSE(audit_sac305(p, "J1"));
    }
    auto p = joint();
    p.liquidus_c = 183;
    CHECK_FALSE(audit_sac305(p, "J1"));
    p = joint();
    p.barrel_plating_mm = .5;
    CHECK_FALSE(audit_sac305(p, "J1"));
    p = joint();
    p.planes = 0;
    CHECK_FALSE(audit_sac305(p, "J1"));
    p = joint();
    p.spokes = 100;
    CHECK_FALSE(audit_sac305(p, "J1"));
}

TEST_CASE("Four AlN jumpers cool the pad more than one wide jumper", "[805]") {
    auto b = fixture();
    auto m = perimeter();
    auto options = advise_aln_perimeter(b, m);
    REQUIRE(options.size() == 20);
    CHECK(options.front().layout.name == "0603NESW");
    CHECK(options.back().layout.name == "bare");
    for (const auto& o : options) {
        CAPTURE(o.layout.name, o.hot_c);
        const bool wide = o.layout.name.starts_with("0612");
        const auto count = o.layout.bridges.size();
        if (wide) CHECK(o.hot_c == Approx(85).margin(3));
        else if (count == 0) CHECK(o.hot_c == Approx(116).margin(3));
        else if (count == 1) CHECK(o.hot_c == Approx(94).margin(3));
        else if (count == 2) CHECK(o.hot_c == Approx(80).margin(3));
        else if (count == 4) CHECK(o.hot_c == Approx(69).margin(3));
        CHECK(o.total_pf == Approx(wide ? .5 : count * .3));
        REQUIRE(o.heat_w.size() == count);
        double q = std::accumulate(o.heat_w.begin(), o.heat_w.end(), 0.);
        CHECK(q + o.bare_heat_w == Approx(m.power_w).epsilon(1e-10));
        CHECK(o.hot_c - o.perimeter_c == Approx(q * m.common_k_w).margin(1e-10));
        for (std::size_t i = 0; i < count; ++i) {
            const auto& j = o.layout.bridges[i];
            CHECK(j.hot_net == "VCC");
            CHECK(j.cold_net == "GND");
            double r = j.body_k_w + 2 * j.interface_k_w + j.spread_k_w;
            CHECK(o.heat_w[i] == Approx((o.perimeter_c - m.sink_c) / r).epsilon(.01));
        }
    }
}

TEST_CASE("The advisor preserves copper connectivity and DRC clearances", "[805]") {
    auto b = fixture();
    RouteResult route;
    route.nets.resize(2);
    route.nets[0].wires.push_back({0, 200, {{5000, 5000}, {5800, 5000}}});
    route.nets[1].wires.push_back({0, 200, {{5000, 7000}, {7000, 7000}, {7000, 5000},
                                             {7000, 3000}, {5000, 3000}, {3000, 3000}, {3000, 5000}}});
    // This extra track violates the clearance at the north pad.
    auto probe = route;
    probe.nets[0].wires.push_back({0, 200, {{5000, 5000}, {5000, 6300}}});
    const auto before = verify_routes(b, probe, {});
    REQUIRE_FALSE(before.empty());
    auto check = [&] {
        REQUIRE(verify_routes(b, route, {}).empty());
        const auto after = verify_routes(b, probe, {});
        REQUIRE(after.size() == before.size());
        for (std::size_t i = 0; i < before.size(); ++i) {
            CHECK(after[i].what == before[i].what);
            CHECK(after[i].net_a == before[i].net_a);
            CHECK(after[i].net_b == before[i].net_b);
            REQUIRE(after[i].clearance);
            REQUIRE(before[i].clearance);
            CHECK(after[i].clearance->actual_um == before[i].clearance->actual_um);
        }
        CHECK(krtest::copper_connected(b, route, 0));
        CHECK(krtest::copper_connected(b, route, 1));
        CHECK(b.nets[0].pads == std::vector<int>{0, 5});
        CHECK(b.nets[1].pads == std::vector<int>{1, 2, 3, 4});
        CHECK(b.nets[0].clearance == 250);
        CHECK(b.nets[1].clearance == 300);
        CHECK(b.fixed_wires.empty());
        CHECK(b.fixed_vias.empty());
        for (int i = 1; i <= 4; ++i) {
            CHECK(b.pads[i].net != b.pads[0].net);
            CHECK(dist_shape_shape(b.pads[0].copper[0].shape, b.pads[i].copper[0].shape) == 1200);
        }
    };
    check();
    REQUIRE(advise_aln_perimeter(b, perimeter()).size() == 20);
    check();
}

TEST_CASE("Voltage and capacitance limits restrict the permitted layouts", "[805]") {
    auto m = perimeter();
    auto b = fixture();
    m.voltage_v = 100;
    auto options = advise_aln_perimeter(b, m);
    REQUIRE(options.size() == 16);
    m.voltage_v = 101;
    options = advise_aln_perimeter(b, m);
    REQUIRE(options.size() == 1);
    CHECK(options.front().layout.name == "bare");
    m.voltage_v = 60;
    m.max_capacitance_pf = .5;
    options = advise_aln_perimeter(b, m);
    REQUIRE(options.size() == 9);
    CHECK(options.front().layout.name == "0612N");
    m.max_capacitance_pf = .3;
    m.sites[3].spread_k_w = 1;
    m.common_k_w = 0;
    options = advise_aln_perimeter(b, m);
    REQUIRE(options.size() == 5);
    CHECK(options.front().layout.name == "0603W");
    std::reverse(m.sites.begin(), m.sites.end());
    auto repeat = advise_aln_perimeter(b, m);
    REQUIRE(repeat.size() == options.size());
    for (std::size_t i = 0; i < options.size(); ++i) {
        CHECK(repeat[i].layout.name == options[i].layout.name);
        CHECK(repeat[i].hot_c == options[i].hot_c);
        CHECK(repeat[i].heat_w == options[i].heat_w);
    }
}

TEST_CASE("A bad site or rating invalidates the full comparison", "[805]") {
    auto b = fixture();
    auto m = perimeter();
    auto reject = [&] {
        CHECK(advise_aln_perimeter(b, m).empty());
        b = fixture();
        m = perimeter();
    };
    m.hot_pad = 100;
    reject();
    m.ground_net = -1;
    reject();
    m.layer = 1;
    reject();
    b.pads[0].net = 1;
    reject();
    b.nets[0].clearance = invalid;
    reject();
    b.nets[1].clearance = 1201;
    reject();
    m.sites[1] = m.sites[0];
    reject();
    m.sites[0].sink_pad = 99;
    reject();
    b.pads[1].net = 0;
    reject();
    b.pads[1].pos = b.pads[0].pos;
    reject();
    m.sites[2].spread_k_w = -1;
    reject();
    m.wide_0612.isolation_v = 0;
    reject();
    m.small_0603.interface_k_w = -1;
    reject();
    m.small_0603.body_k_w = invalid;
    reject();
    m.wide_0612.capacitance_pf = -1;
    reject();
    m.max_capacitance_pf = invalid;
    reject();
    // The temperature rise is below the precision of the reported temperature.
    m.power_w = 1e-20;
    reject();
    m.bare_k_w = m.common_k_w = std::numeric_limits<double>::max();
    reject();
    m.power_w = 0;
    reject();
    m.common_k_w = -1;
    reject();
    m.bare_k_w = invalid;
    reject();
    m.sink_c = -274;
    reject();
    m.voltage_v = invalid;
    reject();
}
