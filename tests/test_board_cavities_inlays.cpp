// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "kr/board_cavities_inlays.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <limits>
#include <numbers>
#include <stdexcept>

namespace {
using namespace kr;
using Engine = BoardCavityInlayEngine;
using Catch::Approx;

ThermalDcBoard board() {
    ThermalDcBoard b;
    b.domain_um = {0, 0, 12000, 12000};
    b.stackup = ThermalDcStackup::make_uniform(4, 35, 500);
    return b;
}

bool has(const Engine::Result& r, std::string_view rule) {
    return std::any_of(r.violations.begin(), r.violations.end(),
                       [&](const auto& v) { return v.rule == rule; });
}

Engine::Cavity recess() {
    return {"RF1", Engine::Entry::Top, 0.2, 0.15, 0.5, 0.1,
            {{{1000, 1000, 8000, 8000}, 0.535, 1, 0.5, 0.4},
             {{3000, 3000, 6000, 6000}, 1.070, 2, 0.25, 0.9}}};
}

TEST_CASE("Recess checks each milled layer, leaving the ledge and exposed floor intact", "[item668]") {
    auto b = board();
    Engine::Design d;
    d.cavities.push_back(recess());
    b.tracks.push_back({"RF", 0, {8200, 2000}, {8200, 5000}, 100, "exact"});
    b.tracks.push_back({"RF", 1, {7000, 2000}, {7000, 5000}, 100, "ledge"});
    b.tracks.push_back({"RF", 2, {5000, 2000}, {5000, 5000}, 100, "floor"});
    REQUIRE(Engine::audit(b, d).ok());
    b.tracks[0].start_um.x -= 1;
    b.tracks.push_back({"RF", 1, {6190, 3800}, {6190, 5200}, 100, "inner"});
    auto r = Engine::audit(b, d);
    REQUIRE_FALSE(r.ok());
    REQUIRE(r.results.size() == 2);
    REQUIRE(r.results[0].violations.size() == 1);
    REQUIRE(r.results[1].violations.size() == 1);
    CHECK(r.results[0].violations.front().layer == 0);
    const auto& hit = r.results[1].violations.front();
    CHECK(hit.rule == "wall_pullback_mm");
    CHECK(hit.layer == 1);
    CHECK(hit.copper_id == "inner");
    CHECK(hit.actual == Approx(0.14));
    CHECK(r.fabrication_notes().find("HOLD RF1 TOP recess to L2") != std::string::npos);
    d.cavities[0].steps[1].depth_mm += 0.05;
    const auto cut = Engine::audit(b, d).results[1];
    CHECK(has(cut, "floor_depth_mm"));
    CHECK(has(cut, "floor_dielectric_mm"));
    CHECK(cut.values.at("floor_dielectric_mm") == Approx(0.485));
    CHECK(cut.violations.back().copper_id == "floor");
}

TEST_CASE("Bottom-entry pocket checks round corners, Z fit and tooling", "[item668]") {
    auto b = board();
    Engine::Design d;
    auto& c = d.cavities.emplace_back(recess());
    c.steps.resize(1);
    c.entry = Engine::Entry::Bottom;
    auto& step = c.steps[0];
    step.floor_layer = 2;
    step.corner_radius_mm = 3.5;
    b.tracks.push_back({"GND", 3, {1050, 1050}, {1400, 1400}, 150, "corner"});
    CHECK(Engine::audit(b, d).ok());
    c.min_z_clearance_mm = 0.2;
    step.body_height_mm = 0.335;
    CHECK(Engine::audit(b, d).ok());
    c.min_router_bit_radius_mm = 4;
    step.body_height_mm = 0.6;
    b.tracks.push_back({"GND", 3, {4500, 4500}, {4600, 4500}, 10, "base"});
    const auto r = Engine::audit(b, d).results.front();
    CHECK(has(r, "body_clearance_mm"));
    CHECK(has(r, "tool_radius_mm"));
    CHECK(has(r, "wall_pullback_mm"));
    CHECK(r.callout.starts_with("BOTTOM"));
    c = recess();
    c.steps[1].opening_um = c.steps[0].opening_um;
    CHECK_THROWS_AS(Engine::audit(b, d), std::invalid_argument);
    c.steps[1].depth_mm = 0.1;
    CHECK_THROWS_AS(Engine::audit(b, d), std::invalid_argument);
}

TEST_CASE("Embedded films check trim direction, power and lamination before sealing", "[item668]") {
    Engine::Design d;
    d.resistors.push_back({{"R1", 1, 1, 2}, 50, 2, 0.5, 0.1, 220, 0.25, 0.25});
    d.capacitors.push_back({{"C1", 2, 0, 1}, 100, 4, {0.02, 20000, 48, 300}});
    auto good = Engine::audit(board(), d);
    REQUIRE(good.ok());
    CHECK(good.results[0].values.at("resistance_ohm") == Approx(200));
    CHECK(good.results[0].values.at("power_w_per_mm2") == Approx(0.25));
    CHECK(good.results[1].values.at("capacitance_f") == Approx(177.083756256e-12));
    CHECK(good.results[1].values.at("margin_v") == Approx(100));
    d.resistors[0].target_ohm = 199;
    d.resistors[0].power_w = 0.26;
    d.capacitors[0].site.operation_cycle = 1;
    d.capacitors[0].film.working_v = 410;
    const auto bad = Engine::audit(board(), d);
    CHECK(has(bad.results[0], "trim_lower_ohm"));
    CHECK(has(bad.results[0], "power_w_per_mm2"));
    CHECK(has(bad.results[1], "lamination_lead_cycles"));
    CHECK(has(bad.results[1], "breakdown_v"));
    d.resistors[0].target_ohm = 221;
    CHECK(has(Engine::audit(board(), d).results[0], "trim_upper_margin_ohm"));
    d.capacitors[0].site.layer = 3;
    CHECK_THROWS_AS(Engine::audit(board(), d), std::invalid_argument);
}

TEST_CASE("Embedded die requires pocket, resin, both covers and registered microvia", "[item668]") {
    Engine::Design d;
    d.components.push_back({{"U1", 1, 1, 2}, 12, 0.5, 10, 0.4, 2, 0.3, 0.1, 0.05, 0.1, 0.1, 0.1});
    const auto good = Engine::audit(board(), d);
    REQUIRE(good.ok());
    CHECK(good.results[0].values.at("resin_required_mm3") == Approx(2));
    auto& part = d.components[0];
    part.registration_mm = 0.1;  // Exactly tangent after registration.
    CHECK(Engine::audit(board(), d).ok());
    part.registration_mm = 0.11;
    part.available_resin_mm3 = 1.99;
    part.top_cover_mm = part.bottom_cover_mm = 0.09;
    const auto r = Engine::audit(board(), d).results.front();
    CHECK(has(r, "resin_mm3"));
    CHECK(has(r, "landing_margin_mm"));
    CHECK(has(r, "top_cover_mm"));
    CHECK(has(r, "bottom_cover_mm"));
    part.pocket_height_mm = 0.3;
    part.pocket_area_mm2 = 9;
    const auto small = Engine::audit(board(), d).results.front();
    CHECK(has(small, "pocket_height_mm"));
    CHECK(has(small, "pocket_area_mm2"));
}

Engine::Hatch grid() {
    return {"Flex", 1, 0.1, 0.5, 45, 0, 0, 0.12, 0.1, 3.5};
}

TEST_CASE("Unit-cell return length tracks fill, orientation, phase and absolute pitch", "[item668]") {
    Engine::Design d;
    auto& h = d.hatches.emplace_back(grid());
    auto estimate = [&] { return Engine::audit(board(), d).results[0].values; };
    const auto diamond = estimate();
    CHECK(diamond.at("f_cu") == Approx(0.36));
    CHECK(diamond.at("delta_l_nh_per_mm") > 0);
    CHECK(diamond.at("ripple_risk") == 1);
    CHECK(diamond.at("return_offset_range_mm") > 0);
    h.angle_deg = 0;
    const auto aligned = estimate();
    CHECK(aligned.at("delta_z0_ohm") < diamond.at("delta_z0_ohm"));
    h.phase_v_mm = 0.25;
    const auto aperture = estimate();
    CHECK(aperture.at("z0_ohm") > aligned.at("z0_ohm"));
    h.phase_v_mm += h.pitch_mm;
    CHECK(estimate().at("z0_ohm") == Approx(aperture.at("z0_ohm")));
    h = grid();
    h.pitch_mm *= 2;
    h.line_width_mm *= 2;
    CHECK(estimate().at("delta_z0_ohm") > diamond.at("delta_z0_ohm"));
    h = grid();
    double last = 1e6;
    for (double width : {0.05, 0.1, 0.2, 0.3, 0.4, 0.5}) {
        h.line_width_mm = width;
        const auto m = estimate();
        CHECK(m.at("delta_z0_ohm") < last);
        last = m.at("delta_z0_ohm");
    }
    const auto solid = estimate();
    CHECK(solid.at("f_cu") == 1);
    CHECK(solid.at("z0_ohm") == solid.at("solid_z0_ohm"));
    CHECK(solid.at("delta_l_nh_per_mm") == 0);
    CHECK(solid.at("ripple_risk") == 0);
    h.line_width_mm = 0.51;
    CHECK_THROWS_AS(estimate(), std::invalid_argument);
    h = grid();
    h.height_mm = 0.001;
    CHECK_THROWS_AS(estimate(), std::invalid_argument);
}

Engine::Coin slug() {
    Engine::Coin c;
    c.id = "Q1";
    c.stem_um = {4000, 4000, 8000, 8000};
    c.bottom_mm = 1.64;
    c.clearance_mm = 0.2;
    c.vias.count = 16;
    c.boundary = Engine::Boundary{12, 25, 0.4, 0.1, 1, 4};
    return c;
}

TEST_CASE("A 12 W device has an explicit coin and via-array heat balance", "[item668]") {
    auto b = board();
    Engine::Design d;
    auto& c = d.coins.emplace_back(slug());
    const auto report = Engine::audit(b, d);
    REQUIRE(report.ok());
    const auto& v = report.results[0].values;
    const double axial = 1640 / (398.0 * 16);
    const double via = 1640 / (398 * 16 * std::numbers::pi * 0.275 * 0.025);
    const double spread_length = 2 / std::sqrt(std::numbers::pi);
    const double spreading = 1000 / 398.0 * (spread_length / 8 + (1.64 - spread_length) / 16);
    CHECK(v.at("axial_k_w") == Approx(axial));
    CHECK(v.at("spreading_k_w") == Approx(spreading));
    CHECK(v.at("via_array_k_w") == Approx(via));
    CHECK(v.at("spreading_k_w") < via);
    CHECK(v.at("delta_t_reduction_k") == Approx((via - spreading) * 12));
    CHECK(v.at("junction_c") == Approx(25 + 12 * (1.5 + spreading)));
    CHECK(v.at("via_junction_c") - v.at("junction_c") == Approx(v.at("delta_t_reduction_k")));

    // No film or other sinks. Every watt must cross the exported contact.
    b.materials.film_coeff_w_m2k = 0;
    b.heat_sources.push_back({"Q1", 0, c.stem_um, 12});
    ThermalDcOptions opts;
    opts.cell_size_um = 1000;
    opts.thermal_contacts = report.contacts;
    opts.thermal_contacts->compare_without_sink = false;
    const auto solved = solve_thermal_steady(b, opts);
    INFO(solved.error);
    REQUIRE(solved.ok);
    CHECK(solved.q_sink_w == Approx(12).margin(1e-5));
    REQUIRE(solved.contacts_report);
    CHECK(solved.contacts_report->contacts.at(0).interface_r_k_per_w == Approx(spreading + 0.1));

    c.round = true;
    c.stem_um = {10.1, 10.2, 4010.1, 4010.2};
    c.boundary->source_area_mm2 = 4 * std::numbers::pi;
    const auto disk = Engine::audit(b, d).results.front();
    CHECK(disk.values.at("spreading_k_w") == Approx(1640 / (398 * 4 * std::numbers::pi)));
    c.boundary.reset();
    const auto unknown = Engine::audit(b, d);
    CHECK_FALSE(unknown.ok());
    CHECK(unknown.contacts.contacts.empty());
    CHECK(has(unknown.results.front(), "missing_boundary"));
    CHECK_FALSE(unknown.results.front().values.contains("junction_c"));
}

TEST_CASE("Coin shoulder, buried span and plane windows govern inner clearances", "[item668]") {
    auto b = board();
    Engine::Design d;
    auto& c = d.coins.emplace_back(slug());
    b.pours.push_back({"GND", 1, {{0, 0}, {12000, 0}, {12000, 12000}, {0, 12000}},
                       {{{3500, 3500}, {8500, 3500}, {8500, 8500}, {3500, 8500}}}, "plane"});
    b.tracks.push_back({"S", 2, {9100, 4000}, {9100, 6000}, 100, "below_head"});
    b.tracks.push_back({"S", 0, {4100, 4000}, {4100, 6000}, 100, "surface"});
    REQUIRE(Engine::audit(b, d).ok());
    c.kind = Engine::CoinKind::Flanged;
    c.flange_um = {3000, 3000, 9000, 9000};
    c.flange_thickness_mm = 0.6;
    const auto head = Engine::audit(b, d);
    REQUIRE(head.results[0].violations.size() == 1);
    CHECK(head.results[0].violations[0].copper_id == "plane");
    CHECK(head.contacts.sinks.empty());
    c = slug();
    c.kind = Engine::CoinKind::Buried;
    c.top_mm = 0.6;
    c.bottom_mm = 1.3;
    b.pours[0].holes_um.clear();
    CHECK(Engine::audit(b, d).ok());
    CopperPad pad;
    pad.id = "signal";
    pad.layer = 2;
    pad.shape_um = Shape::circle({8250, 6000}, 100);
    b.pads.push_back(pad);
    CopperVia via;
    via.id = "via";
    via.pos_um = {6000, 6000};
    via.bot_layer = 3;
    b.vias.push_back(via);
    const auto hit = Engine::audit(b, d).results.front();
    REQUIRE(hit.violations.size() == 2);
    CHECK(has(hit, "coin_clearance_mm"));
    CHECK(hit.violations[0].actual == Approx(0.15));
    CHECK(hit.violations[1].copper_id == "via");
    c.vias.count = 0;
    CHECK_THROWS_AS(Engine::audit(b, d), std::invalid_argument);
}

TEST_CASE("IMS dielectric withstand covers both working and hi-pot voltage", "[item668]") {
    Engine::Design d;
    d.substrates.push_back({"LED", {0, 0, 10000, 10000}, Engine::Metal::Al5052, 1.5, 2,
                            {0.1, 20000, 400, 1500}, Engine::Boundary{5, 20, 0.5, 0, 1, 100}});
    const auto good = Engine::audit(board(), d);
    REQUIRE(good.ok());
    CHECK(good.results[0].values.at("margin_v") == Approx(500));
    CHECK(good.results[0].values.at("spreading_k_w") == Approx(0.5 + 15.0 / 138));
    auto& m = d.substrates.front();
    m.metal = Engine::Metal::Al6061;
    CHECK(Engine::audit(board(), d).results[0].values.at("core_k_w_mk") == 167);
    m.metal = Engine::Metal::C11000;
    m.dielectric.test_v = 2000;
    const auto bad = Engine::audit(board(), d);
    CHECK(has(bad.results[0], "breakdown_v"));
    CHECK(bad.contacts.contacts.empty());
    m.dielectric.test_v = 500;
    m.dielectric.working_v = 2100;
    CHECK_FALSE(Engine::audit(board(), d).ok());
    m.boundary.reset();
    CHECK(has(Engine::audit(board(), d).results[0], "missing_boundary"));
}

TEST_CASE("Construction report is strict deterministic JSON with layer callouts", "[item668]") {
    Engine::Design d;
    d.cavities.push_back(recess());
    d.hatches.push_back(grid());
    d.coins.push_back(slug());
    d.hatches[0].id = "a\"b\\c";
    auto b = board();
    b.tracks.push_back({"SIG", 0, {4500, 3000}, {4500, 3300}, 50, "A\nB"});
    const auto r = Engine::audit(b, d);
    const auto json = r.json();
    CHECK(json == Engine::audit(b, d).json());
    detail::JsonValue root;
    std::string error;
    REQUIRE(detail::StrictJsonParser(json).parse(root, error));
    const auto& rows = root.obj_val.at("results").arr_val;
    REQUIRE(rows.size() == 4);
    CHECK(rows[0].obj_val.at("violations").arr_val.at(0).obj_val.at("copper_id").str_val == "A\nB");
    CHECK(rows[2].obj_val.at("id").str_val == d.hatches[0].id);
    CHECK(root.obj_val.at("disclaimer").str_val == kThermalDcDisclaimer);
    CHECK(r.fabrication_notes().find("analytical unit-cell estimate") != std::string::npos);
    d.coins.front().id = d.hatches.front().id;
    CHECK_THROWS_AS(Engine::audit(b, d), std::invalid_argument);
    d.coins.front().id = "new\nline";
    CHECK_THROWS_AS(Engine::audit(b, d), std::invalid_argument);
    d.coins.front().id = "Q1";
    d.coins.front().boundary->power_w = std::numeric_limits<double>::quiet_NaN();
    CHECK_THROWS_AS(Engine::audit(b, d), std::invalid_argument);
    d.coins.front().boundary->power_w = std::numeric_limits<double>::max();
    CHECK_THROWS_AS(Engine::audit(b, d), std::invalid_argument);
    b.stackup.dielectric_um.clear();
    CHECK_THROWS_AS(Engine::audit(b, d), std::invalid_argument);
}

TEST_CASE("Two-port EM coupon preserves the stack, phase and repeated reference", "[item668]") {
    auto h = grid();
    h.phase_u_mm = 0.1;
    h.phase_v_mm = 0.05;
    const auto stack = board().stackup;
    const auto json = Engine::hatch_cutout(stack, h);
    CHECK(json == Engine::hatch_cutout(stack, h));
    detail::JsonValue root;
    std::string error;
    REQUIRE(detail::StrictJsonParser(json).parse(root, error));
    const auto& fields = root.obj_val;
    CHECK(fields.at("schema").str_val == "kr.em3d.cutout");
    CHECK(fields.at("stackup").arr_val.at(1).obj_val.at("height_nm").int_val == 100000);
    CHECK(fields.at("stackup").arr_val.at(2).obj_val.at("thickness_nm").int_val == 35000);
    CHECK(fields.at("request").obj_val.at("ports").arr_val.size() == 2);
    CHECK(fields.at("excluded").arr_val.empty());
    const auto& shapes = fields.at("geometry").arr_val;
    REQUIRE(shapes.size() == 23);
    const auto& sig = shapes.front().obj_val;
    CHECK(sig.at("start").arr_val.at(0).int_val == 100000);
    CHECK(sig.at("start").arr_val.at(1).int_val == -50000);
    CHECK(sig.at("end").arr_val.at(0).int_val == 1100000);
    CHECK(sig.at("end").arr_val.at(1).int_val == 950000);
    CHECK(shapes[1].obj_val.at("width_nm").int_val == 100000);
    h.line_width_mm = h.pitch_mm;
    CHECK(json != Engine::hatch_cutout(stack, h));
    h.reference_layer = -1;
    CHECK_THROWS_AS(Engine::hatch_cutout(stack, h), std::invalid_argument);
}

}  // namespace
