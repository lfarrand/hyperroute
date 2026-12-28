// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <cmath>
#include <limits>
#include <sstream>
#include <string>
#include <vector>

#include "kr/current_sizing.hpp"
#include "kr/kicad_pcb.hpp"

using namespace kr;
using Catch::Approx;
using Catch::Matchers::ContainsSubstring;

namespace {

KiCadPcb make_mixed_weight_pcb(double f_cu_mm, double in1_mm, double in2_mm, double b_cu_mm,
                               bool include_stackup = true, bool include_in1_thickness = true) {
    std::ostringstream os;
    os << "(kicad_pcb\n"
       << "\t(version 20260206)\n"
       << "\t(generator \"pcbnew\")\n"
       << "\t(general (thickness 1.6))\n"
       << "\t(layers\n"
       << "\t\t(0 \"F.Cu\" signal)\n"
       << "\t\t(4 \"In1.Cu\" power \"GND\")\n"
       << "\t\t(6 \"In2.Cu\" power \"PWR\")\n"
       << "\t\t(2 \"B.Cu\" signal)\n"
       << "\t)\n"
       << "\t(setup\n";
    if (include_stackup) {
        os << "\t\t(stackup\n"
           << "\t\t\t(layer \"F.Cu\" (type \"copper\") (thickness " << f_cu_mm << "))\n"
           << "\t\t\t(layer \"dielectric 1\" (type \"prepreg\") (thickness 0.15) (epsilon_r 4.2))\n"
           << "\t\t\t(layer \"In1.Cu\" (type \"copper\")";
        if (include_in1_thickness) os << " (thickness " << in1_mm << ")";
        os << ")\n"
           << "\t\t\t(layer \"dielectric 2\" (type \"core\") (thickness 1.15) (epsilon_r 4.4))\n"
           << "\t\t\t(layer \"In2.Cu\" (type \"copper\") (thickness " << in2_mm << "))\n"
           << "\t\t\t(layer \"dielectric 3\" (type \"prepreg\") (thickness 0.15) (epsilon_r 4.2))\n"
           << "\t\t\t(layer \"B.Cu\" (type \"copper\") (thickness " << b_cu_mm << "))\n"
           << "\t\t)\n";
    }
    os << "\t)\n)\n";
    return read_kicad_pcb(os.str());
}

}  // namespace

TEST_CASE("current_sizing: enum names and copper resistivity", "[current_sizing]") {
    CHECK(std::string(thickness_source_name(ThicknessSource::Stackup)) == "stackup");
    CHECK(std::string(thickness_source_name(ThicknessSource::DefaultFallback)) == "default_fallback");
    CHECK(std::string(thickness_source_name(ThicknessSource::ExplicitOverride)) == "explicit_override");
    CHECK(std::string(sizing_model_name(SizingModel::Ipc2152Universal)) == "ipc2152_universal");
    CHECK(std::string(sizing_model_name(SizingModel::EmpiricalFitItem17)) == "empirical_fit_item17");

    const auto rho20 = copper_resistivity_ohm_m(20.0);
    REQUIRE(rho20.has_value());
    CHECK(*rho20 == Approx(1.7241e-8).epsilon(1e-12));

    const auto rho35 = copper_resistivity_ohm_m(35.0);
    REQUIRE(rho35.has_value());
    CHECK(*rho35 == Approx(1.7241e-8 * (1.0 + 0.00393 * 15.0)).epsilon(1e-12));
    CHECK(*rho35 > *rho20);

    CHECK_FALSE(copper_resistivity_ohm_m(-60.0).has_value());
    CHECK_FALSE(copper_resistivity_ohm_m(261.0).has_value());
    CHECK_FALSE(copper_resistivity_ohm_m(std::numeric_limits<double>::quiet_NaN()).has_value());
    CHECK_FALSE(copper_resistivity_ohm_m(std::numeric_limits<double>::infinity()).has_value());

    // Steady-state resistive loss I^2 * rho / (w * t) in SI W/m.
    const auto loss = compute_resistive_loss(2.0, 1000.0, 35.0, 25.0, 10.0);
    REQUIRE(loss.resolved);
    CHECK(loss.temp_c == Approx(35.0));
    const double expected_area = 1.0e-3 * 35.0e-6;
    const double expected_r = (*rho35) / expected_area;
    CHECK(loss.area_m2 == Approx(expected_area).epsilon(1e-12));
    CHECK(loss.resistance_ohm_per_m == Approx(expected_r).epsilon(1e-12));
    CHECK(loss.loss_w_per_m == Approx(4.0 * expected_r).epsilon(1e-12));
    CHECK(loss.voltage_drop_v_per_m == Approx(2.0 * expected_r).epsilon(1e-12));

    // Invalid resistive-loss inputs stay unresolved.
    CHECK_FALSE(compute_resistive_loss(-1.0, 1000.0, 35.0).resolved);
    CHECK_FALSE(compute_resistive_loss(1.0, 0.0, 35.0).resolved);
    CHECK_FALSE(compute_resistive_loss(1.0, 1000.0, -35.0).resolved);
    CHECK_FALSE(compute_resistive_loss(1.0, 1000.0, 35.0, 25.0, -5.0).resolved);
    CHECK_FALSE(compute_resistive_loss(1.0, 1000.0, 35.0, 200.0, 80.0).resolved);
}

TEST_CASE("current_sizing: KiCadStackup copper thickness resolution and fallback flagging", "[current_sizing]") {
    // Mixed-weight 4-layer stackup: 2 oz F.Cu, 0.5 oz In1.Cu, 2 oz In2.Cu, 1 oz B.Cu.
    const KiCadPcb pcb = make_mixed_weight_pcb(0.070, 0.0175, 0.070, 0.035);
    REQUIRE(pcb.stackup.has_stackup);

    const auto f_cu = resolve_layer_copper_thickness_um(pcb.stackup, "F.Cu", true);
    REQUIRE(f_cu.valid);
    CHECK(f_cu.source == ThicknessSource::Stackup);
    CHECK(f_cu.nominal_thickness_um == Approx(70.0));
    CHECK(f_cu.finished_thickness_um == Approx(70.0));

    const auto in1 = resolve_layer_copper_thickness_um(pcb.stackup, "In1.Cu", false);
    REQUIRE(in1.valid);
    CHECK(in1.source == ThicknessSource::Stackup);
    CHECK(in1.nominal_thickness_um == Approx(17.5));
    CHECK(in1.finished_thickness_um == Approx(17.5));

    const auto in2 = resolve_layer_copper_thickness_um(pcb.stackup, "In2.Cu", false, 0.90);
    REQUIRE(in2.valid);
    CHECK(in2.source == ThicknessSource::Stackup);
    CHECK(in2.nominal_thickness_um == Approx(70.0));
    CHECK(in2.finished_thickness_um == Approx(63.0));
    CHECK_THAT(in2.note, ContainsSubstring("etch_finish_factor"));

    const auto b_cu = resolve_layer_copper_thickness_um(pcb.stackup, "B.Cu", true);
    REQUIRE(b_cu.valid);
    CHECK(b_cu.source == ThicknessSource::Stackup);
    CHECK(b_cu.nominal_thickness_um == Approx(35.0));

    // Missing layer in stackup -> explicitly flagged DefaultFallback (never silent!).
    const auto missing_layer = resolve_layer_copper_thickness_um(pcb.stackup, "In3.Cu", false);
    REQUIRE(missing_layer.valid);
    CHECK(missing_layer.source == ThicknessSource::DefaultFallback);
    CHECK(missing_layer.nominal_thickness_um == Approx(17.5));
    CHECK_THAT(missing_layer.note, ContainsSubstring("not found"));

    // Layer present in stackup without thickness field -> flagged DefaultFallback.
    const KiCadPcb partial_pcb = make_mixed_weight_pcb(0.035, 0.0175, 0.035, 0.035, true, false);
    const auto missing_thick = resolve_layer_copper_thickness_um(partial_pcb.stackup, "In1.Cu", false, 0.95);
    REQUIRE(missing_thick.valid);
    CHECK(missing_thick.source == ThicknessSource::DefaultFallback);
    CHECK(missing_thick.nominal_thickness_um == Approx(17.5));
    CHECK(missing_thick.finished_thickness_um == Approx(17.5 * 0.95));
    CHECK_THAT(missing_thick.note, ContainsSubstring("thickness_um missing"));

    // Absent stackup -> flagged DefaultFallback (35.0 um outer, 17.5 um inner).
    const KiCadPcb no_stackup_pcb = make_mixed_weight_pcb(0.035, 0.0175, 0.035, 0.035, false);
    const auto fb_outer = resolve_layer_copper_thickness_um(no_stackup_pcb.stackup, "F.Cu", true);
    REQUIRE(fb_outer.valid);
    CHECK(fb_outer.source == ThicknessSource::DefaultFallback);
    CHECK(fb_outer.nominal_thickness_um == Approx(35.0));
    CHECK_THAT(fb_outer.note, ContainsSubstring("absent"));

    const auto fb_inner = resolve_layer_copper_thickness_um(no_stackup_pcb.stackup, "In1.Cu", false);
    REQUIRE(fb_inner.valid);
    CHECK(fb_inner.source == ThicknessSource::DefaultFallback);
    CHECK(fb_inner.nominal_thickness_um == Approx(17.5));

    // Corrupted non-positive stackup copper thickness -> invalid (never silently replaced).
    KiCadStackup bad_stackup = pcb.stackup;
    bad_stackup.copper_layers[0].thickness_um = -10.0;
    const auto bad_t = resolve_layer_copper_thickness_um(bad_stackup, "F.Cu", true);
    CHECK_FALSE(bad_t.valid);
    CHECK(bad_t.source == ThicknessSource::Stackup);

    // Invalid etch_finish_factor -> invalid.
    CHECK_FALSE(resolve_layer_copper_thickness_um(pcb.stackup, "F.Cu", true, 0.0).valid);
    CHECK_FALSE(resolve_layer_copper_thickness_um(pcb.stackup, "F.Cu", true, -0.5).valid);
    CHECK_FALSE(resolve_layer_copper_thickness_um(pcb.stackup, "F.Cu", true, 3.0).valid);
    CHECK_FALSE(resolve_layer_copper_thickness_um(pcb.stackup, "F.Cu", true,
                                                  std::numeric_limits<double>::quiet_NaN()).valid);
}

TEST_CASE("current_sizing: hard floors and SES tick ceiling rounding (POWER_CURRENT.md)", "[current_sizing]") {
    // Worked case from docs/POWER_CURRENT.md: nominal=150, hard_floor=250, lookup={200, 400, 600}.
    const auto u1 = apply_width_floors_and_ses_ceil(150.0, 250.0, 200.0, 10.0);
    REQUIRE(u1.resolved);
    CHECK(u1.required_um == Approx(250.0));
    CHECK(u1.ses_ticks == 2500);
    CHECK(u1.encoded_um == Approx(250.0));
    CHECK(u1.governing_source == "hard_floor");

    const auto u2 = apply_width_floors_and_ses_ceil(150.0, 250.0, 400.0, 10.0);
    REQUIRE(u2.resolved);
    CHECK(u2.required_um == Approx(400.0));
    CHECK(u2.ses_ticks == 4000);
    CHECK(u2.governing_source == "electrical");

    const auto nom = apply_width_floors_and_ses_ceil(300.0, 250.0, 200.0, 10.0);
    REQUIRE(nom.resolved);
    CHECK(nom.required_um == Approx(300.0));
    CHECK(nom.governing_source == "nominal");

    // Exact ceiling fixture from docs/POWER_CURRENT.md: 250.04 um at 0.1 um/tick (10 ticks/um)
    // must round UP to 2501 ticks (250.1 um), never down to 2500 ticks (250.0 um).
    const auto ceil_case = apply_width_floors_and_ses_ceil(150.0, 250.0, 250.04, 10.0);
    REQUIRE(ceil_case.resolved);
    CHECK(ceil_case.ses_ticks == 2501);
    CHECK(ceil_case.encoded_um == Approx(250.1));
    CHECK(ceil_case.encoded_um >= ceil_case.required_um);

    // Non-decimal resolution (3 ticks/um) still guarantees encoded_um >= required_um.
    const auto odd_res = apply_width_floors_and_ses_ceil(0.0, 0.0, 100.1, 3.0);
    REQUIRE(odd_res.resolved);
    CHECK(odd_res.ses_ticks == 301);
    CHECK(odd_res.encoded_um >= 100.1);

    // Invalid inputs stay unresolved.
    CHECK_FALSE(apply_width_floors_and_ses_ceil(-1.0, 250.0, 200.0, 10.0).resolved);
    CHECK_FALSE(apply_width_floors_and_ses_ceil(150.0, 250.0, 200.0, 0.0).resolved);
    CHECK_FALSE(apply_width_floors_and_ses_ceil(0.0, 0.0, 0.0, 10.0).resolved);
    CHECK_FALSE(apply_width_floors_and_ses_ceil(0.0, 0.0, kMaxLengthUm + 10.0, 10.0).resolved);
    CHECK_FALSE(apply_width_floors_and_ses_ceil(0.0, 0.0, 1000.0, 1e14).resolved);
}

TEST_CASE("current_sizing: IPC-2152 copper weight scaling (2 oz vs 1 oz vs 0.5 oz, outer vs inner)", "[current_sizing]") {
    CurrentSizingConfig cfg;
    cfg.model = SizingModel::Ipc2152Universal;
    cfg.delta_t_c = 10.0;
    cfg.ambient_temp_c = 25.0;

    // 2 oz outer (70 um) requires exactly half the width of 1 oz outer (35 um).
    const auto w_1oz_outer = required_width_um(2.0, 35.0, true, cfg);
    const auto w_2oz_outer = required_width_um(2.0, 70.0, true, cfg);
    const auto w_05oz_outer = required_width_um(2.0, 17.5, true, cfg);
    REQUIRE(w_1oz_outer.resolved);
    REQUIRE(w_2oz_outer.resolved);
    REQUIRE(w_05oz_outer.resolved);

    CHECK(w_2oz_outer.width_um == Approx(0.5 * w_1oz_outer.width_um).epsilon(1e-12));
    CHECK(w_05oz_outer.width_um == Approx(2.0 * w_1oz_outer.width_um).epsilon(1e-12));
    CHECK(w_2oz_outer.cross_section_mil2 == Approx(w_1oz_outer.cross_section_mil2).epsilon(1e-12));

    // Inner layers: 2 oz inner vs 1 oz inner vs 0.5 oz inner.
    const auto w_2oz_inner = required_width_um(2.0, 70.0, false, cfg);
    const auto w_1oz_inner = required_width_um(2.0, 35.0, false, cfg);
    const auto w_05oz_inner = required_width_um(2.0, 17.5, false, cfg);
    REQUIRE(w_2oz_inner.resolved);
    REQUIRE(w_1oz_inner.resolved);
    REQUIRE(w_05oz_inner.resolved);

    CHECK(w_2oz_inner.width_um == Approx(0.5 * w_1oz_inner.width_um).epsilon(1e-12));
    CHECK(w_05oz_inner.width_um == Approx(2.0 * w_1oz_inner.width_um).epsilon(1e-12));
    // Same copper weight: inner layer requires wider trace than outer layer (cooling factor 0.85 vs 1.0).
    CHECK(w_2oz_inner.width_um > w_2oz_outer.width_um);
    CHECK(w_1oz_inner.width_um > w_1oz_outer.width_um);
    // 2 oz inner is still narrower than 1 oz outer because doubling copper beats 15% cooling derating.
    CHECK(w_2oz_inner.width_um < w_1oz_outer.width_um);

    // Exact inverse round-trip: ampacity_a(required_width_um(I)) == I.
    const auto fwd = ampacity_a(w_1oz_outer.width_um, 35.0, true, cfg);
    REQUIRE(fwd.resolved);
    CHECK(fwd.current_a == Approx(2.0).epsilon(1e-12));
    CHECK(fwd.resistive_loss_w_per_m == Approx(w_1oz_outer.resistive_loss_w_per_m).epsilon(1e-12));

    // Narrow electrical width below typical fabricator floor gets an explicit advisory note.
    CurrentSizingConfig hot_cfg = cfg;
    hot_cfg.delta_t_c = 60.0;
    const auto narrow = required_width_um(0.5, 105.0, true, hot_cfg);
    REQUIRE(narrow.resolved);
    CHECK(narrow.width_um < hot_cfg.valid_range.min_width_um);
    REQUIRE_FALSE(narrow.assumptions.notes.empty());
    CHECK_THAT(narrow.assumptions.notes.back(), ContainsSubstring("apply_width_floors_and_ses_ceil"));
}

TEST_CASE("current_sizing: mixed-weight KiCadStackup wrappers", "[current_sizing]") {
    const KiCadPcb pcb = make_mixed_weight_pcb(0.070, 0.0175, 0.070, 0.035);
    CurrentSizingConfig cfg;
    cfg.delta_t_c = 10.0;

    const auto f_cu = required_width_for_layer_um(3.0, pcb.stackup, "F.Cu", true, cfg);
    const auto b_cu = required_width_for_layer_um(3.0, pcb.stackup, "B.Cu", true, cfg);
    const auto in1 = required_width_for_layer_um(3.0, pcb.stackup, "In1.Cu", false, cfg);
    const auto in2 = required_width_for_layer_um(3.0, pcb.stackup, "In2.Cu", false, cfg);
    REQUIRE(f_cu.resolved);
    REQUIRE(b_cu.resolved);
    REQUIRE(in1.resolved);
    REQUIRE(in2.resolved);

    CHECK(f_cu.assumptions.thickness_source == ThicknessSource::Stackup);
    CHECK(b_cu.assumptions.thickness_source == ThicknessSource::Stackup);
    CHECK(in1.assumptions.thickness_source == ThicknessSource::Stackup);
    CHECK(in2.assumptions.thickness_source == ThicknessSource::Stackup);
    CHECK(f_cu.width_um == Approx(0.5 * b_cu.width_um).epsilon(1e-12));
    CHECK(in2.width_um == Approx(0.25 * in1.width_um).epsilon(1e-12));

    // Forward wrapper matches inverse.
    const auto fwd = ampacity_for_layer_a(f_cu.width_um, pcb.stackup, "F.Cu", true, cfg);
    REQUIRE(fwd.resolved);
    CHECK(fwd.current_a == Approx(3.0).epsilon(1e-12));
    CHECK(fwd.assumptions.thickness_source == ThicknessSource::Stackup);

    // Fallback path propagates DefaultFallback into assumptions.
    const auto fb = required_width_for_layer_um(1.0, pcb.stackup, "In9.Cu", false, cfg);
    REQUIRE(fb.resolved);
    CHECK(fb.assumptions.thickness_source == ThicknessSource::DefaultFallback);
    CHECK(fb.assumptions.nominal_thickness_um == Approx(17.5));

    // Invalid stackup copper thickness causes layer wrappers to report unresolved.
    KiCadStackup bad_stackup = pcb.stackup;
    bad_stackup.copper_layers[0].thickness_um = 0.0;
    CHECK_FALSE(required_width_for_layer_um(1.0, bad_stackup, "F.Cu", true, cfg).resolved);
    CHECK_FALSE(ampacity_for_layer_a(500.0, bad_stackup, "F.Cu", true, cfg).resolved);
}

TEST_CASE("current_sizing: Plan Item 17 empirical fit arithmetic fixture (6.8 A -> 1.0 mm)", "[current_sizing]") {
    // Plan Item 17 fixture: K = 3.3, t = 0.070 mm, w = 1.0 mm, delta_t = 60 K -> ~6.8 A;
    // inverse recovers exact 1.0 mm from the unrounded current.
    const auto fwd = empirical_fit_ampacity_a(1.0, 0.070, 60.0, 3.3);
    REQUIRE(fwd.resolved);
    CHECK(fwd.assumptions.model_name == "empirical_fit_item17");
    const double expected_i = 3.3 * std::sqrt(0.070) * 1.0 * std::sqrt(60.0);
    CHECK(fwd.current_a == Approx(expected_i).epsilon(1e-12));
    CHECK(fwd.current_a == Approx(6.8).margin(0.05));  // 6.762988 A

    const auto inv = empirical_fit_required_width_mm(fwd.current_a, 0.070, 60.0, 3.3);
    REQUIRE(inv.resolved);
    CHECK(inv.width_um == Approx(1000.0).epsilon(1e-12));
    CHECK(inv.resistive_loss_w_per_m == Approx(fwd.resistive_loss_w_per_m).epsilon(1e-12));
}

TEST_CASE("current_sizing: via-barrel ampacity and required via count", "[current_sizing]") {
    const KiCadPcb pcb = make_mixed_weight_pcb(0.035, 0.0175, 0.0175, 0.035);

    // Exact span between F.Cu and B.Cu: 0.5*(35+35) + 150 + 17.5 + 1150 + 17.5 + 150 = 1520 um.
    const auto span_fb = resolve_via_barrel_span_um(pcb.stackup, "F.Cu", "B.Cu");
    REQUIRE(span_fb.has_value());
    CHECK(*span_fb == Approx(1520.0).epsilon(1e-12));

    // Partial span F.Cu -> In1.Cu: 0.5*(35+17.5) + 150 = 176.25 um.
    const auto span_f1 = resolve_via_barrel_span_um(pcb.stackup, "F.Cu", "In1.Cu");
    REQUIRE(span_f1.has_value());
    CHECK(*span_f1 == Approx(176.25).epsilon(1e-12));

    // Same-layer or missing stackup -> nullopt.
    CHECK_FALSE(resolve_via_barrel_span_um(pcb.stackup, "F.Cu", "F.Cu").has_value());
    CHECK_FALSE(resolve_via_barrel_span_um(KiCadStackup{}, "F.Cu", "B.Cu").has_value());

    // Build via specs from stackup vs fallback.
    const ViaBarrelSpec spec_16 = make_via_barrel_spec(pcb.stackup, "F.Cu", "B.Cu", 300.0, 20.0);
    CHECK(spec_16.span_source == ThicknessSource::Stackup);
    CHECK(spec_16.barrel_span_length_um == Approx(1520.0));

    KiCadStackup board_thick_only;
    board_thick_only.board_thickness_um = 2400.0;
    const ViaBarrelSpec spec_bt = make_via_barrel_spec(board_thick_only, "F.Cu", "B.Cu", 300.0, 20.0);
    CHECK(spec_bt.span_source == ThicknessSource::Stackup);
    CHECK(spec_bt.barrel_span_length_um == Approx(2400.0));

    const ViaBarrelSpec spec_fb = make_via_barrel_spec(KiCadStackup{}, "F.Cu", "B.Cu", 300.0, 20.0);
    CHECK(spec_fb.span_source == ThicknessSource::DefaultFallback);
    CHECK(spec_fb.barrel_span_length_um == Approx(1600.0));

    // Compare 1.52 mm vs 3.2 mm thick board length derating.
    const auto via_std = via_barrel_ampacity_a(spec_16);
    REQUIRE(via_std.resolved);
    CHECK(via_std.length_derating_factor == Approx(1.0));
    CHECK(via_std.ampacity_a > 0.5);
    CHECK(via_std.barrel_resistance_ohm > 0.0);
    CHECK(via_std.barrel_loss_w == Approx(via_std.ampacity_a * via_std.ampacity_a * via_std.barrel_resistance_ohm));

    ViaBarrelSpec spec_32 = spec_16;
    spec_32.barrel_span_length_um = 3200.0;
    const auto via_thick = via_barrel_ampacity_a(spec_32);
    REQUIRE(via_thick.resolved);
    CHECK(via_thick.length_derating_factor == Approx(std::sqrt(0.5)).epsilon(1e-12));
    CHECK(via_thick.ampacity_a == Approx(via_std.ampacity_a * std::sqrt(0.5)).epsilon(1e-12));

    // Fallback span records a note.
    const auto via_fb = via_barrel_ampacity_a(spec_fb);
    REQUIRE(via_fb.resolved);
    CHECK(via_fb.span_source == ThicknessSource::DefaultFallback);

    // Required via count scales monotonically and respects parallel sharing factor.
    const auto cnt_1 = required_via_count(0.5, spec_16);
    const auto cnt_5 = required_via_count(5.0, spec_16);
    const auto cnt_5_derated = required_via_count(5.0, spec_16, {}, 0.75);
    REQUIRE(cnt_1.resolved);
    REQUIRE(cnt_5.resolved);
    REQUIRE(cnt_5_derated.resolved);
    CHECK(cnt_1.required_vias == 1);
    CHECK(cnt_5.required_vias >= 4);
    CHECK(cnt_5.total_capacity_a >= 5.0);
    CHECK(cnt_5_derated.required_vias >= cnt_5.required_vias);
    CHECK(cnt_5_derated.total_capacity_a >= 5.0);

    // Invalid via specs / counts -> unresolved.
    ViaBarrelSpec bad_drill = spec_16;
    bad_drill.drill_um = 10.0;
    CHECK_FALSE(via_barrel_ampacity_a(bad_drill).resolved);
    CHECK_FALSE(required_via_count(2.0, bad_drill).resolved);

    ViaBarrelSpec bad_plate = spec_16;
    bad_plate.plating_thickness_um = 1.0;
    CHECK_FALSE(via_barrel_ampacity_a(bad_plate).resolved);

    ViaBarrelSpec bad_span = spec_16;
    bad_span.barrel_span_length_um = 0.0;
    CHECK_FALSE(via_barrel_ampacity_a(bad_span).resolved);

    CHECK_FALSE(required_via_count(0.0, spec_16).resolved);
    CHECK_FALSE(required_via_count(-2.0, spec_16).resolved);
    CHECK_FALSE(required_via_count(100.0, spec_16).resolved);
    CHECK_FALSE(required_via_count(2.0, spec_16, {}, 0.0).resolved);
    CHECK_FALSE(required_via_count(2.0, spec_16, {}, 1.2).resolved);
}

TEST_CASE("current_sizing: thermal spokes, pour necks, and plane preference heuristic", "[current_sizing]") {
    // 0 connected spokes -> isolated pad, 0 A capacity.
    const auto iso = spoke_group_capacity_a(0, 300.0, 35.0, true);
    REQUIRE(iso.resolved);
    CHECK(iso.connected_spoke_count == 0);
    CHECK(iso.conservative_capacity_a == Approx(0.0));
    CHECK(iso.sum_individual_upper_bound_a == Approx(0.0));

    // 4 uniform spokes vs asymmetric spokes: conservative <= aggregate <= upper bound.
    const auto four = spoke_group_capacity_a(4, 300.0, 35.0, true, {}, 0.75);
    REQUIRE(four.resolved);
    CHECK(four.connected_spoke_count == 4);
    CHECK(four.total_spoke_width_um == Approx(1200.0));
    CHECK(four.conservative_capacity_a == Approx(0.75 * four.aggregate_equivalent_capacity_a).epsilon(1e-12));
    CHECK(four.conservative_capacity_a < four.aggregate_equivalent_capacity_a);
    CHECK(four.aggregate_equivalent_capacity_a < four.sum_individual_upper_bound_a);

    const auto asym = spoke_group_capacity_a(std::vector<double>{400.0, 250.0, 250.0}, 70.0, false, {}, 0.8);
    REQUIRE(asym.resolved);
    CHECK(asym.connected_spoke_count == 3);
    CHECK(asym.total_spoke_width_um == Approx(900.0));
    CHECK(asym.total_cross_section_mm2 == Approx(0.063).epsilon(1e-12));

    // Invalid spoke inputs -> unresolved.
    CHECK_FALSE(spoke_group_capacity_a(-1, 300.0, 35.0, true).resolved);
    CHECK_FALSE(spoke_group_capacity_a(65, 300.0, 35.0, true).resolved);
    CHECK_FALSE(spoke_group_capacity_a(2, 0.0, 35.0, true).resolved);
    CHECK_FALSE(spoke_group_capacity_a(2, 300.0, 35.0, true, {}, 0.0).resolved);
    CHECK_FALSE(spoke_group_capacity_a(2, 300.0, 35.0, true, {}, 1.5).resolved);
    CHECK_FALSE(spoke_group_capacity_a(std::vector<double>{300.0, -50.0}, 35.0, true).resolved);

    // Pour neck: 500 um wide x 35 um thick = 0.0175 mm^2 (docs/POWER_CURRENT.md worked example).
    const auto neck = pour_neck_capacity_a(500.0, 35.0, true, {}, 2000.0);
    REQUIRE(neck.resolved);
    CHECK(neck.cross_section_mm2 == Approx(0.0175).epsilon(1e-12));
    CHECK(neck.capacity_a > 0.5);
    CHECK(neck.neck_resistance_ohm == Approx(neck.resistance_ohm_per_m * 0.002).epsilon(1e-12));
    CHECK_FALSE(pour_neck_capacity_a(500.0, 35.0, true, {}, -10.0).resolved);
    CHECK_FALSE(pour_neck_capacity_a(0.0, 35.0, true).resolved);

    // Plane preference heuristic:
    // 1. Low current + low fanout -> trace.
    const auto trace_net = should_prefer_plane({0.3, 250.0, 3, 3, 250.0});
    REQUIRE(trace_net.resolved);
    CHECK_FALSE(trace_net.prefer_plane);
    CHECK_FALSE(trace_net.triggered_by_current_width);
    CHECK_FALSE(trace_net.triggered_by_fanout);

    // 2. High current / wide trace -> plane.
    const auto power_net = should_prefer_plane({5.0, 3000.0, 3, 3, 250.0});
    REQUIRE(power_net.resolved);
    CHECK(power_net.prefer_plane);
    CHECK(power_net.triggered_by_current_width);
    CHECK_FALSE(power_net.triggered_by_fanout);

    // 3. Low current + high fanout (e.g. 12-pad rail) -> plane to save trace joins.
    const auto fanout_net = should_prefer_plane({0.2, 250.0, 12, 10, 250.0});
    REQUIRE(fanout_net.resolved);
    CHECK(fanout_net.prefer_plane);
    CHECK_FALSE(fanout_net.triggered_by_current_width);
    CHECK(fanout_net.triggered_by_fanout);
    CHECK(fanout_net.estimated_joins_saved == 9);

    // 4. Both triggers active.
    const auto both_net = should_prefer_plane({4.0, 2200.0, 10, -1, 250.0});
    REQUIRE(both_net.resolved);
    CHECK(both_net.prefer_plane);
    CHECK(both_net.triggered_by_current_width);
    CHECK(both_net.triggered_by_fanout);
    CHECK(both_net.estimated_joins_saved == 9);

    // Invalid plane preference inputs -> unresolved.
    CHECK_FALSE(should_prefer_plane({-1.0, 250.0, 4, 4, 250.0}).resolved);
    CHECK_FALSE(should_prefer_plane({1.0, 250.0, 1, 1, 250.0}).resolved);
    CHECK_FALSE(should_prefer_plane({1.0, 250.0, 4, 5, 250.0}).resolved);
    CHECK_FALSE(should_prefer_plane({1.0, 250.0, 4, 4, 0.0}).resolved);
    PlanePreferenceThresholds bad_th;
    bad_th.fanout_pad_threshold = 1;
    CHECK_FALSE(should_prefer_plane({1.0, 250.0, 4, 4, 250.0}, bad_th).resolved);
}

TEST_CASE("current_sizing: invalid, out-of-range, and NaN inputs are unresolved; output is deterministic", "[current_sizing]") {
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();

    // Non-positive, NaN, Inf, and out-of-range currents.
    CHECK_FALSE(required_width_um(0.0, 35.0, true).resolved);
    CHECK_FALSE(required_width_um(-2.0, 35.0, true).resolved);
    CHECK_FALSE(required_width_um(nan, 35.0, true).resolved);
    CHECK_FALSE(required_width_um(inf, 35.0, true).resolved);
    CHECK_FALSE(required_width_um(0.001, 35.0, true).resolved);
    CHECK_FALSE(required_width_um(100.0, 35.0, true).resolved);

    // Invalid / out-of-range thicknesses.
    CHECK_FALSE(required_width_um(1.0, 0.0, true).resolved);
    CHECK_FALSE(required_width_um(1.0, -35.0, true).resolved);
    CHECK_FALSE(required_width_um(1.0, nan, true).resolved);
    CHECK_FALSE(required_width_um(1.0, 5.0, true).resolved);
    CHECK_FALSE(required_width_um(1.0, 300.0, true).resolved);

    // Invalid / out-of-range thermal configuration.
    {
        CurrentSizingConfig bad;
        bad.delta_t_c = 0.0;
        CHECK_FALSE(required_width_um(1.0, 35.0, true, bad).resolved);
    }
    {
        CurrentSizingConfig bad;
        bad.delta_t_c = 120.0;
        CHECK_FALSE(required_width_um(1.0, 35.0, true, bad).resolved);
    }
    {
        CurrentSizingConfig bad;
        bad.ambient_temp_c = 130.0;
        CHECK_FALSE(required_width_um(1.0, 35.0, true, bad).resolved);
    }
    {
        CurrentSizingConfig bad;
        bad.ambient_temp_c = 100.0;
        bad.delta_t_c = 60.0;  // 160 C > 150 C max_copper_temp_c
        CHECK_FALSE(required_width_um(1.0, 35.0, true, bad).resolved);
    }
    {
        CurrentSizingConfig bad;
        bad.outer_cooling_factor = 0.0;
        CHECK_FALSE(required_width_um(1.0, 35.0, true, bad).resolved);
    }
    {
        CurrentSizingConfig bad;
        bad.model = SizingModel::EmpiricalFitItem17;
        bad.empirical_k = -1.0;
        CHECK_FALSE(required_width_um(1.0, 35.0, true, bad).resolved);
    }

    // Out-of-chart area (below 1 mil^2 and above 2000 mil^2).
    CHECK_FALSE(required_width_um(0.05, 35.0, true).resolved);
    CHECK_FALSE(required_width_um(25.0, 35.0, false).resolved);

    // Forward ampacity invalid / out-of-range widths and areas.
    CHECK_FALSE(ampacity_a(0.0, 35.0, true).resolved);
    CHECK_FALSE(ampacity_a(-100.0, 35.0, true).resolved);
    CHECK_FALSE(ampacity_a(nan, 35.0, true).resolved);
    CHECK_FALSE(ampacity_a(10.0, 35.0, true).resolved);
    CHECK_FALSE(ampacity_a(200000.0, 35.0, true).resolved);
    CHECK_FALSE(ampacity_a(30.0, 17.5, true).resolved);    // area < 1 mil^2
    CHECK_FALSE(ampacity_a(80000.0, 70.0, true).resolved); // area > 2000 mil^2

    // Deterministic reproducibility: bit-identical across repeated calls.
    const auto r1 = required_width_um(3.5, 70.0, false);
    const auto r2 = required_width_um(3.5, 70.0, false);
    REQUIRE(r1.resolved);
    REQUIRE(r2.resolved);
    CHECK(r1.width_um == r2.width_um);
    CHECK(r1.cross_section_mil2 == r2.cross_section_mil2);
    CHECK(r1.resistive_loss_w_per_m == r2.resistive_loss_w_per_m);
    CHECK(r1.resistance_ohm_per_m == r2.resistance_ohm_per_m);
}


// ---------------------------------------------------------------------------
// Plan Item 93: IPC-2152 adjacent-plane thermal coupling & per-layer stepping
// ---------------------------------------------------------------------------

TEST_CASE("current_sizing: IPC-2152 adjacent-plane thermal coupling via KiCadStackup::dielectrics_between",
          "[current_sizing][item93]") {
    KiCadStackup st;
    st.has_stackup = true;
    st.board_thickness_um = 1600.0;
    st.copper_layers = {
        StackupCopperLayer{0, 0, 0, "F.Cu", "copper", 35.0},
        StackupCopperLayer{4, 1, 2, "In1.Cu", "copper", 35.0},
        StackupCopperLayer{6, 2, 4, "In2.Cu", "copper", 17.5},
        StackupCopperLayer{2, 3, 6, "B.Cu", "copper", 35.0},
    };
    st.dielectrics = {
        StackupDielectricLayer{1, 0, "dielectric 1", "prepreg", "FR4", 100.0, 4.4, 0.02, "F.Cu", "In1.Cu"},
        StackupDielectricLayer{3, 0, "dielectric 2", "core", "FR4", 1200.0, 4.4, 0.02, "In1.Cu", "In2.Cu"},
        StackupDielectricLayer{5, 0, "dielectric 3", "prepreg", "FR4", 200.0, 4.4, 0.02, "In2.Cu", "B.Cu"},
    };

    // Default config keeps plane coupling OFF (strict no-plane baseline).
    const CurrentSizingConfig off_cfg;
    const TraceSizingResult base_f = required_width_for_layer_um(3.0, st, "F.Cu", true, off_cfg);
    REQUIRE(base_f.resolved);
    CHECK(base_f.assumptions.plane_coupling_factor == 1.0);

    // Enabling plane coupling resolves nearest continuous plane via dielectrics_between().
    const AdjacentPlaneCoupling cpl_f = resolve_adjacent_plane_coupling(st, "F.Cu");
    REQUIRE(cpl_f.resolved);
    CHECK(cpl_f.applied);
    CHECK(cpl_f.nearest_plane_layer == "In1.Cu");
    CHECK(std::abs(cpl_f.distance_um - 100.0) < 1e-6);
    CHECK(std::abs(cpl_f.plane_copper_um - 35.0) < 1e-6);
    CHECK(cpl_f.ampacity_multiplier > 1.20);
    CHECK(cpl_f.ampacity_multiplier < 1.40);

    const AdjacentPlaneCoupling cpl_b = resolve_adjacent_plane_coupling(st, "B.Cu");
    REQUIRE(cpl_b.resolved);
    CHECK(cpl_b.applied);
    CHECK(cpl_b.nearest_plane_layer == "In2.Cu");
    CHECK(std::abs(cpl_b.distance_um - 200.0) < 1e-6);
    CHECK(std::abs(cpl_b.plane_copper_um - 17.5) < 1e-6);
    CHECK(cpl_b.ampacity_multiplier > 1.05);
    CHECK(cpl_b.ampacity_multiplier < cpl_f.ampacity_multiplier);

    // Explicit reference plane list spanning an intermediate copper layer sums dielectrics + Cu.
    const AdjacentPlaneCoupling cpl_far = resolve_adjacent_plane_coupling(st, "F.Cu", {"In2.Cu"});
    REQUIRE(cpl_far.resolved);
    CHECK(cpl_far.nearest_plane_layer == "In2.Cu");
    CHECK(std::abs(cpl_far.distance_um - (100.0 + 35.0 + 1200.0)) < 1e-6);
    CHECK(cpl_far.ampacity_multiplier < cpl_b.ampacity_multiplier);

    // Monotonicity with distance and zero credit at >= 1600 um.
    double prev_mult = 10.0;
    for (double d : {50.0, 100.0, 200.0, 400.0, 800.0, 1600.0, 2400.0}) {
        const auto c = resolve_adjacent_plane_coupling(st, "F.Cu", {}, d, 35.0);
        REQUIRE(c.resolved);
        if (d < 1600.0) {
            CHECK(c.applied);
            CHECK(c.ampacity_multiplier < prev_mult);
        } else {
            CHECK_FALSE(c.applied);
            CHECK(c.ampacity_multiplier == 1.0);
        }
        prev_mult = c.ampacity_multiplier;
    }

    // Forward/inverse round-trip identity with plane coupling enabled.
    CurrentSizingConfig on_cfg;
    on_cfg.enable_plane_coupling = true;
    const TraceSizingResult coupled_w = required_width_for_layer_um(3.0, st, "F.Cu", true, on_cfg);
    REQUIRE(coupled_w.resolved);
    CHECK(coupled_w.width_um < base_f.width_um);
    CHECK(coupled_w.assumptions.plane_coupling_factor == cpl_f.ampacity_multiplier);
    CHECK(coupled_w.assumptions.adjacent_plane_layer == "In1.Cu");
    const TraceSizingResult coupled_i = ampacity_for_layer_a(coupled_w.width_um, st, "F.Cu", true, on_cfg);
    REQUIRE(coupled_i.resolved);
    CHECK(std::abs(coupled_i.current_a - 3.0) < 1e-6);

    // Graceful no-plane fallbacks (absent stackup, unknown layer, 2-layer without explicit plane).
    KiCadStackup empty_st;
    const auto c_empty = resolve_adjacent_plane_coupling(empty_st, "F.Cu");
    CHECK(c_empty.resolved);
    CHECK_FALSE(c_empty.applied);
    CHECK(c_empty.ampacity_multiplier == 1.0);

    const auto c_unk = resolve_adjacent_plane_coupling(st, "In9.Cu");
    CHECK(c_unk.resolved);
    CHECK_FALSE(c_unk.applied);

    const TraceSizingResult fallback_w = required_width_for_layer_um(3.0, empty_st, "F.Cu", true, on_cfg);
    REQUIRE(fallback_w.resolved);
    CHECK(fallback_w.assumptions.plane_coupling_factor == 1.0);
    const TraceSizingResult fallback_i = ampacity_for_layer_a(fallback_w.width_um, empty_st, "F.Cu", true, on_cfg);
    REQUIRE(fallback_i.resolved);
    CHECK(fallback_i.assumptions.plane_coupling_factor == 1.0);

    // Invalid explicit overrides fail closed (unresolved).
    CHECK_FALSE(resolve_adjacent_plane_coupling(st, "F.Cu", {}, -10.0, 35.0).resolved);
    CHECK_FALSE(resolve_adjacent_plane_coupling(st, "F.Cu", {}, 100.0, 0.0).resolved);
    CurrentSizingConfig bad_cfg = on_cfg;
    bad_cfg.adjacent_plane_distance_um = -5.0;
    CHECK_FALSE(required_width_um(2.0, 35.0, true, bad_cfg).resolved);
    CHECK_FALSE(ampacity_a(1000.0, 35.0, true, bad_cfg).resolved);
    CHECK_FALSE(required_width_for_layer_um(2.0, st, "F.Cu", true, bad_cfg).resolved);
    CHECK_FALSE(ampacity_for_layer_a(1000.0, st, "F.Cu", true, bad_cfg).resolved);
}

TEST_CASE("current_sizing: per-layer width stepping across mixed copper weights and plane coupling",
          "[current_sizing][item93]") {
    KiCadStackup st;
    st.has_stackup = true;
    st.copper_layers = {
        StackupCopperLayer{0, 0, 0, "F.Cu", "copper", 70.0},
        StackupCopperLayer{4, 1, 2, "In1.Cu", "copper", 17.5},
        StackupCopperLayer{6, 2, 4, "In2.Cu", "copper", 35.0},
        StackupCopperLayer{2, 3, 6, "B.Cu", "copper", 35.0},
    };
    st.dielectrics = {
        StackupDielectricLayer{1, 0, "d1", "prepreg", "FR4", 120.0, 4.4, 0.02, "F.Cu", "In1.Cu"},
        StackupDielectricLayer{3, 0, "d2", "core", "FR4", 1100.0, 4.4, 0.02, "In1.Cu", "In2.Cu"},
        StackupDielectricLayer{5, 0, "d3", "prepreg", "FR4", 120.0, 4.4, 0.02, "In2.Cu", "B.Cu"},
    };
    const std::vector<LayerSpecInput> layers = {
        {"F.Cu", true}, {"In1.Cu", false}, {"In2.Cu", false}, {"B.Cu", true},
    };

    CurrentSizingConfig cfg;
    cfg.enable_plane_coupling = true;
    const BranchWidthStep step =
        compute_layer_width_steps("+5V", 3.0, st, layers, 250.0, 150.0, cfg, 10.0, "U1-1", "U2-1", false);
    REQUIRE(step.resolved);
    REQUIRE(step.per_layer.size() == 4);
    CHECK(step.per_layer[0].required_width_um < step.per_layer[3].required_width_um);  // 2oz outer < 1oz outer
    CHECK(step.per_layer[3].required_width_um < step.per_layer[2].required_width_um);  // 1oz outer < 1oz inner
    CHECK(step.per_layer[2].required_width_um < step.per_layer[1].required_width_um);  // 1oz inner < 0.5oz inner
    CHECK(step.min_layer_width_um == step.per_layer[0].required_width_um);
    CHECK(step.max_layer_width_um == step.per_layer[1].required_width_um);
    for (const auto& ls : step.per_layer) {
        CHECK(ls.resolved);
        CHECK(ls.ampacity_a + 1e-6 >= 3.0);
        CHECK(ls.plane_coupling_factor > 1.0);
    }

    // Invalid inputs return unresolved cleanly.
    CHECK_FALSE(compute_layer_width_steps("+5V", 3.0, st, {}, 250.0, 150.0, cfg).resolved);
    CHECK_FALSE(compute_layer_width_steps("+5V", -1.0, st, layers, 250.0, 150.0, cfg).resolved);
    CHECK_FALSE(compute_layer_width_steps("+5V", 3.0, st, layers, 250.0, 150.0, cfg, 0.0).resolved);
}

TEST_CASE("current_sizing item93: edge cases for adjacent-plane stackup and width stepping",
          "[current_sizing][item93]") {
    KiCadStackup st;
    st.has_stackup = true;
    st.copper_layers = {
        StackupCopperLayer{0, 0, 0, "F.Cu", "copper", 35.0},
        StackupCopperLayer{4, 1, 2, "In1.Cu", "copper", std::nullopt},
        StackupCopperLayer{2, 2, 4, "B.Cu", "copper", 35.0},
    };
    st.dielectrics = {
        StackupDielectricLayer{1, 0, "d1", "prepreg", "FR4", 100.0, 4.4, 0.02, "F.Cu", "In1.Cu"},
        StackupDielectricLayer{3, 0, "d2", "core", "FR4", 200.0, 4.4, 0.02, "In1.Cu", "B.Cu"},
    };
    // Intermediate layer In1.Cu has missing thickness -> span to B.Cu is incomplete -> baseline 1.0.
    const AdjacentPlaneCoupling c_mid = resolve_adjacent_plane_coupling(st, "F.Cu", {"B.Cu"});
    CHECK(c_mid.resolved);
    CHECK_FALSE(c_mid.applied);
    CHECK(c_mid.ampacity_multiplier == 1.0);

    // Unknown trace layer falls back cleanly.
    const AdjacentPlaneCoupling c_unk = resolve_adjacent_plane_coupling(st, "In99.Cu", {"B.Cu"});
    CHECK(c_unk.resolved);
    CHECK_FALSE(c_unk.applied);

    // Invalid explicit plane copper fails closed.
    const AdjacentPlaneCoupling c_bad = resolve_adjacent_plane_coupling(st, "F.Cu", {}, 100.0, -5.0);
    CHECK_FALSE(c_bad.resolved);

    // compute_layer_width_steps error paths: empty layers and invalid current.
    CurrentSizingConfig cfg;
    const BranchWidthStep e1 = compute_layer_width_steps("PWR", 2.0, st, {}, 250.0, 0.0, cfg);
    CHECK_FALSE(e1.resolved);
    const BranchWidthStep e2 = compute_layer_width_steps("PWR", -1.0, st, {{"F.Cu", true}}, 250.0, 0.0, cfg);
    CHECK_FALSE(e2.resolved);
    const BranchWidthStep e3 = compute_layer_width_steps("PWR", 2.0, st, {{"F.Cu", true}}, -10.0, -10.0, cfg, -1.0);
    CHECK_FALSE(e3.resolved);
}

TEST_CASE("Only a declared adjacent plane can reduce the trace width", "[current_sizing][item533]") {
    auto st = make_mixed_weight_pcb(0.035, 0.035, 0.035, 0.035).stackup;
    CurrentSizingConfig cfg;
    auto size = [&] { return required_width_for_layer_um(3.0, st, "F.Cu", true, cfg); };
    const auto base = size();
    REQUIRE(base.resolved);
    cfg.use_current_planes({"In2.Cu"});
    CHECK(size().width_um == base.width_um);
    cfg.use_current_planes({"In1.Cu", "In2.Cu"});
    const auto cooled = size();
    REQUIRE(cooled.resolved);
    CHECK(cooled.width_um < base.width_um);
    CHECK(cooled.assumptions.adjacent_plane_distance_um == Approx(150));
    CHECK(cooled.assumptions.adjacent_plane_layer == "In1.Cu");
    bool warning = false;
    for (const auto& note : cooled.assumptions.notes)
        if (note.find("Estimate only") != std::string::npos) warning = true;
    CHECK(warning);
    CHECK(ampacity_for_layer_a(cooled.width_um, st, "F.Cu", true, cfg).current_a == Approx(3.0));
    st.copper_layers.at(1).thickness_um.reset();
    CHECK(size().width_um == base.width_um);
    st.copper_layers.at(1).thickness_um = 35;
    st.dielectrics.at(0).thickness_um.reset();
    CHECK(size().width_um == base.width_um);
}
