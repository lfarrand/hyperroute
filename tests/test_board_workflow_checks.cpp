// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Plan Item 126: targeted unit and regression tests for board workflow checks
// and thermal/DC via-plating additions.

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "kr/audit_report.hpp"
#include "kr/board_audit.hpp"
#include "kr/cli.hpp"
#include "kr/current_sizing.hpp"
#include "kr/dru_rules.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/placer.hpp"
#include "kr/power_planes.hpp"
#include "kr/router.hpp"
#include "kr/ses_writer.hpp"
#include "kr/thermal_dc.hpp"
#include "kr/board_workflow_checks.hpp"
#include "pour_cost.hpp"
#include "preflight.hpp"
#include "route_checks.hpp"

using Catch::Approx;
using Catch::Matchers::ContainsSubstring;

namespace {

std::string make_minimal_2layer_pcb(const std::string& extra_body) {
    std::ostringstream os;
    os << "(kicad_pcb (version 20241229) (generator \"hyperroute_test\")\n"
       << "  (general (thickness 1.6))\n"
       << "  (layers\n"
       << "    (0 \"F.Cu\" signal)\n"
       << "    (31 \"B.Cu\" signal)\n"
       << "    (36 \"B.SilkS\" user \"B.Silkscreen\")\n"
       << "    (37 \"F.SilkS\" user \"F.Silkscreen\")\n"
       << "    (44 \"Edge.Cuts\" user)\n"
       << "    (46 \"B.CrtYd\" user \"B.Courtyard\")\n"
       << "    (47 \"F.CrtYd\" user \"F.Courtyard\")\n"
       << "    (48 \"B.Fab\" user)\n"
       << "    (49 \"F.Fab\" user)\n"
       << "  )\n"
       << "  (setup\n"
       << "    (stackup\n"
       << "      (layer \"F.Cu\" (type \"copper\") (thickness 0.035))\n"
       << "      (layer \"dielectric 1\" (type \"core\") (thickness 1.53) (epsilon_r 4.5))\n"
       << "      (layer \"B.Cu\" (type \"copper\") (thickness 0.035))\n"
       << "    )\n"
       << "  )\n"
       << "  (net 0 \"\")\n"
       << "  (net 1 \"GND\")\n"
       << "  (net 2 \"+5V\")\n"
       << "  (net 3 \"+3V3\")\n"
       << "  (net 4 \"SW\")\n"
       << "  (net 5 \"TXD\")\n"
       << "  (net 6 \"RXD\")\n"
       << "  (gr_rect (start 0 0) (end 50 40) (stroke (width 0.1)) (fill none) (layer \"Edge.Cuts\"))\n"
       << extra_body
       << ")\n";
    return os.str();
}

kr::ThermalDcBoard make_pth_dc_board(bool soldered_lead) {
    kr::ThermalDcBoard b;
    b.stackup = kr::ThermalDcStackup::make_uniform(2, 35.0, 1600.0);
    b.domain_um = kr::Box{0.0, 0.0, 10000.0, 4000.0};

    // Track on F.Cu from source pad at (2000, 2000) to PTH pad at (5000, 2000),
    // and track on B.Cu from PTH pad at (5000, 2000) to sink pad at (8000, 2000).
    b.tracks.push_back({"PWR", 0, {2000.0, 2000.0}, {5000.0, 2000.0}, 1000.0, "t1"});
    b.tracks.push_back({"PWR", 1, {5000.0, 2000.0}, {8000.0, 2000.0}, 1000.0, "t2"});

    kr::CopperPad src;
    src.net = "PWR";
    src.ref = "J1";
    src.pin = "1";
    src.layer = 0;
    src.center_um = {2000.0, 2000.0};
    src.shape_um = kr::Shape::circle(src.center_um, 500.0);
    b.pads.push_back(src);

    kr::CopperPad pth;
    pth.net = "PWR";
    pth.ref = "J2";
    pth.pin = "1";
    pth.layer = 0;
    pth.top_layer = 0;
    pth.bot_layer = 1;
    pth.center_um = {5000.0, 2000.0};
    pth.shape_um = kr::Shape::circle(pth.center_um, 600.0);
    pth.drill_um = 800.0;
    pth.soldered_lead = soldered_lead;
    b.pads.push_back(pth);

    kr::CopperPad snk;
    snk.net = "PWR";
    snk.ref = "J3";
    snk.pin = "1";
    snk.layer = 1;
    snk.center_um = {8000.0, 2000.0};
    snk.shape_um = kr::Shape::circle(snk.center_um, 500.0);
    b.pads.push_back(snk);

    b.pad_currents.push_back({"PWR", "J1", "1", 5.0, std::nullopt});
    b.pad_currents.push_back({"PWR", "J3", "1", -5.0, 0.0});
    return b;
}

}  // namespace

// ---------------------------------------------------------------------------
// 1. Thermal/DC workflow checks and via-plating additions
// ---------------------------------------------------------------------------

TEST_CASE("Item 126: soldered-lead PTH conductance lowers resistance and uses 25 um plating",
          "[board_workflow_checks][item126][thermal]") {
    const auto res_calc = kr::compute_soldered_pth_conduction(800.0, 1600.0, 25.0, 50.0, 50.0, 25.0);
    CHECK(res_calc.wall_area_mm2 == Approx(kr::ThermalDcMaterials::via_barrel_area_mm2(800.0, 25.0)));
    CHECK(res_calc.lead_electrical_s == Approx(50.0));
    CHECK(res_calc.total_electrical_s == Approx(res_calc.wall_electrical_s + 50.0));
    CHECK(res_calc.total_thermal_w_k > res_calc.wall_thermal_w_k);

    const kr::ThermalDcBoard b_plain = make_pth_dc_board(false);
    const kr::ThermalDcBoard b_solder = make_pth_dc_board(true);
    kr::ThermalDcOptions opt;
    opt.cell_size_um = 250.0;

    const auto dc_plain = kr::solve_dc_net(b_plain, "PWR", opt);
    const auto dc_solder = kr::solve_dc_net(b_solder, "PWR", opt);
    REQUIRE(dc_plain.ok);
    REQUIRE(dc_solder.ok);
    CHECK(dc_solder.effective_resistance_ohm < dc_plain.effective_resistance_ohm);
    CHECK(dc_solder.delta_v_v < dc_plain.delta_v_v);

    // Also verify board-wide opt.model_soldered_pth_leads toggle matches per-pad soldered_lead.
    kr::ThermalDcOptions opt_global = opt;
    opt_global.model_soldered_pth_leads = true;
    const auto dc_global = kr::solve_dc_net(b_plain, "PWR", opt_global);
    REQUIRE(dc_global.ok);
    CHECK(dc_global.effective_resistance_ohm == Approx(dc_solder.effective_resistance_ohm).margin(1e-12));
}

TEST_CASE("Item 126: via barrel conduction by via kind and bore fill discloses assumptions",
          "[board_workflow_checks][item126][thermal]") {
    kr::ThermalDcMaterials mat;
    const auto thru = kr::compute_via_barrel_conduction("through", 300.0, -1.0, false, 0.0, 0.0, mat);
    CHECK(thru.plating_um == Approx(25.0));
    CHECK_FALSE(thru.used_nonstandard_plating_assumption);

    const auto blind = kr::compute_via_barrel_conduction("blind", 200.0, -1.0, false, 0.0, 0.0, mat);
    CHECK(blind.plating_um == Approx(25.0));
    CHECK(blind.used_nonstandard_plating_assumption);
    CHECK_THAT(blind.assumption_note, ContainsSubstring("non-IPC plating assumption"));

    const auto buried = kr::compute_via_barrel_conduction("buried", 200.0, -1.0, false, 0.0, 0.0, mat);
    CHECK(buried.plating_um == Approx(15.0));
    CHECK(buried.used_nonstandard_plating_assumption);

    const auto micro = kr::compute_via_barrel_conduction("micro", 100.0, -1.0, true, 50.0, 0.0, mat);
    CHECK(micro.plating_um == Approx(12.0));
    CHECK(micro.used_nonstandard_plating_assumption);
    const double expected_area = micro.wall_area_mm2 + micro.bore_area_mm2 * (50.0 / mat.copper_k_w_mk);
    CHECK(micro.effective_thermal_area_mm2 == Approx(expected_area).margin(1e-12));
    CHECK(micro.effective_thermal_area_mm2 > micro.wall_area_mm2);

    // Coupled thermal solve with filled microvia vs unfilled reports lower peak temperature and discloses assumption.
    kr::ThermalDcBoard b_unfilled;
    b_unfilled.stackup = kr::ThermalDcStackup::make_uniform(2, 35.0, 1600.0);
    b_unfilled.domain_um = {0.0, 0.0, 10000.0, 10000.0};
    b_unfilled.heat_sources.push_back({"U1", 0, {4000.0, 4000.0, 6000.0, 6000.0}, 1.0});
    b_unfilled.fixed_temps.push_back({1, {0.0, 0.0, 10000.0, 10000.0}, 25.0});

    kr::CopperVia v;
    v.net = "GND";
    v.pos_um = {5000.0, 5000.0};
    v.drill_um = 200.0;
    v.diameter_um = 450.0;
    v.top_layer = 0;
    v.bot_layer = 1;
    v.via_type = "micro";
    v.filled = false;
    b_unfilled.vias.push_back(v);

    kr::ThermalDcBoard b_filled = b_unfilled;
    b_filled.vias[0].filled = true;
    b_filled.vias[0].bore_fill_k_w_mk = 398.0;  // Solid copper fill

    kr::ThermalDcOptions opt;
    opt.cell_size_um = 500.0;
    opt.model_via_kind_and_fill = true;

    const auto th_unfilled = kr::solve_thermal_steady(b_unfilled, opt);
    const auto th_filled = kr::solve_thermal_steady(b_filled, opt);
    REQUIRE(th_unfilled.ok);
    REQUIRE(th_filled.ok);
    CHECK(th_filled.max_temp_c < th_unfilled.max_temp_c);
    REQUIRE_FALSE(th_filled.assumptions.nonstandard_assumptions.empty());
    CHECK_THAT(th_filled.assumptions.nonstandard_assumptions[0], ContainsSubstring("microvia"));
}

TEST_CASE("Item 126: opt-in second runtime solve one grid level finer reports max per-part delta",
          "[board_workflow_checks][item126][thermal]") {
    kr::ThermalDcBoard b;
    b.stackup = kr::ThermalDcStackup::make_uniform(2, 35.0, 1600.0);
    b.domain_um = {0.0, 0.0, 10000.0, 10000.0};
    b.heat_sources.push_back({"U1", 0, {4000.0, 4000.0, 6000.0, 6000.0}, 0.8});
    b.heat_sources.push_back({"R1", 0, {1000.0, 1000.0, 2000.0, 2000.0}, 0.1});

    kr::ThermalDcOptions opt;
    opt.cell_size_um = 1000.0;
    opt.check_grid_refinement = true;
    opt.grid_refinement_threshold_c = 1.0;

    const auto rep = kr::solve_coupled_thermal_dc(b, opt);
    REQUIRE(rep.ok);
    REQUIRE(rep.grid_refinement.has_value());
    CHECK(rep.grid_refinement->performed);
    CHECK(rep.grid_refinement->coarse_cell_um == Approx(1000.0));
    CHECK(rep.grid_refinement->fine_cell_um == Approx(500.0));
    CHECK(rep.grid_refinement->parts.size() == 2u);
    CHECK_FALSE(rep.grid_refinement->worst_part_ref.empty());
    CHECK_THAT(rep.assumptions.grid_pitch_disclosure, ContainsSubstring("0.2 mm"));
    const std::string json = rep.to_json();
    CHECK_THAT(json, ContainsSubstring("\"grid_refinement\""));
    CHECK_THAT(json, ContainsSubstring("\"grid_pitch_disclosure\""));
}

TEST_CASE("Item 126: grid-pitch disclosure and return-current density beneath sensitive parts",
          "[board_workflow_checks][item126][thermal]") {
    const std::string pcb_text = make_minimal_2layer_pcb(
        "  (footprint \"Package_QFP:LQFP-48\" (layer \"F.Cu\") (at 10 10)\n"
        "    (property \"Reference\" \"U1\" (at 0 -4) (layer \"F.SilkS\") (hide yes))\n"
        "    (property \"Value\" \"STM32F405\" (at 0 4) (layer \"F.Fab\"))\n"
        "    (fp_rect (start -3 -3) (end 3 3) (layer \"F.CrtYd\"))\n"
        "    (pad \"1\" smd rect (at -2 0) (size 0.8 0.8) (layers \"F.Cu\") (net 1 \"GND\"))\n"
        "    (pad \"2\" smd rect (at 2 0) (size 0.8 0.8) (layers \"F.Cu\") (net 3 \"+3V3\"))\n"
        "  )\n"
        "  (footprint \"Sensor:IMU_ICM42688\" (layer \"F.Cu\") (at 25 10)\n"
        "    (property \"Reference\" \"U2\" (at 0 -3) (layer \"F.SilkS\") (hide yes))\n"
        "    (property \"Value\" \"ICM42688P\" (at 0 3) (layer \"F.Fab\"))\n"
        "    (fp_rect (start -2 -2) (end 2 2) (layer \"F.CrtYd\"))\n"
        "    (pad \"1\" smd rect (at 0 0) (size 0.6 0.6) (layers \"F.Cu\") (net 1 \"GND\"))\n"
        "  )\n"
        "  (footprint \"Connector:PinHeader_1x03\" (layer \"F.Cu\") (at 40 10)\n"
        "    (property \"Reference\" \"J1\" (at 0 -3) (layer \"F.SilkS\") (hide yes))\n"
        "    (property \"Value\" \"UART_DEBUG\" (at 0 3) (layer \"F.Fab\"))\n"
        "    (fp_rect (start -2 -2) (end 2 2) (layer \"F.CrtYd\"))\n"
        "    (pad \"1\" thru_hole circle (at -1 0) (size 1.2 1.2) (drill 0.6) (layers \"*.Cu\") (net 5 \"TXD\"))\n"
        "    (pad \"2\" thru_hole circle (at 0 0) (size 1.2 1.2) (drill 0.6) (layers \"*.Cu\") (net 6 \"RXD\"))\n"
        "    (pad \"3\" thru_hole circle (at 1 0) (size 1.2 1.2) (drill 0.6) (layers \"*.Cu\") (net 1 \"GND\"))\n"
        "  )\n"
        "  (segment (start 5 10) (end 45 10) (width 2.0) (layer \"B.Cu\") (net 1))\n");
    const kr::KiCadPcb pcb = kr::read_kicad_pcb(pcb_text);

    kr::ThermalDcBoard dc_board;
    dc_board.stackup = kr::ThermalDcStackup::make_uniform(2, 35.0, 1530.0);
    dc_board.domain_um = {0.0, 0.0, 50000.0, 20000.0};
    dc_board.tracks.push_back({"GND", 1, {5000.0, 10000.0}, {45000.0, 10000.0}, 2000.0, "ret"});
    kr::CopperPad p_src;
    p_src.net = "GND";
    p_src.ref = "SRC";
    p_src.pin = "1";
    p_src.layer = 1;
    p_src.shape_um = kr::Shape::circle({5000.0, 10000.0}, 600.0);
    p_src.center_um = {5000.0, 10000.0};
    p_src.id = "src";
    kr::CopperPad p_snk;
    p_snk.net = "GND";
    p_snk.ref = "SNK";
    p_snk.pin = "1";
    p_snk.layer = 1;
    p_snk.shape_um = kr::Shape::circle({45000.0, 10000.0}, 600.0);
    p_snk.center_um = {45000.0, 10000.0};
    p_snk.id = "snk";
    dc_board.pads.push_back(p_src);
    dc_board.pads.push_back(p_snk);
    dc_board.pad_currents.push_back({"GND", "SRC", "1", 4.0, std::nullopt});
    dc_board.pad_currents.push_back({"GND", "SNK", "1", -4.0, 0.0});

    kr::ThermalDcOptions dc_opt;
    dc_opt.cell_size_um = 500.0;
    const auto dc_res = kr::solve_dc_net(dc_board, "GND", dc_opt);
    REQUIRE(dc_res.ok);
    CHECK(dc_res.max_linear_current_density_a_mm > 0.5);
    CHECK_THAT(dc_res.assumptions.grid_pitch_disclosure, ContainsSubstring("0.1 mm"));

    const auto sens = kr::analyze_return_current_under_sensitive_parts(pcb, dc_board, {dc_res});
    CHECK_FALSE(sens.grid_pitch_disclosure.empty());
    REQUIRE(sens.entries.size() == 3u);
    CHECK(sens.entries[0].ref == "J1");
    CHECK(sens.entries[0].part_role == "uart_header");
    CHECK(sens.entries[1].ref == "U1");
    CHECK(sens.entries[1].part_role == "mcu");
    CHECK(sens.entries[2].ref == "U2");
    CHECK(sens.entries[2].part_role == "imu");
    for (const auto& e : sens.entries) {
        CHECK(e.peak_linear_a_mm > 1.0);
        CHECK(e.peak_area_a_mm2 > 20.0);
        CHECK(e.exceeds_threshold);
    }
}

// ---------------------------------------------------------------------------
// 2. Copper weight advisory, .kicad_dru min_resolved_spokes & fab floors
// ---------------------------------------------------------------------------

TEST_CASE("Item 126: 2 oz copper advisory for >= 10 A rails with 1 oz drop/loss comparison",
          "[board_workflow_checks][item126][copper_weight]") {
    const kr::KiCadPcb pcb = kr::read_kicad_pcb(make_minimal_2layer_pcb(
        "  (segment (start 5 10) (end 45 10) (width 3.0) (layer \"F.Cu\") (net 2))\n"));
    std::vector<kr::NetCurrentSpec> specs;
    specs.push_back({"+5V", 12.0, 10.0, 25.0, "", ""});
    specs.push_back({"+3V3", 2.0, 10.0, 25.0, "", ""});

    const auto adv = kr::evaluate_copper_weight_advisory(specs, &pcb);
    CHECK(adv.advise_2oz_board);
    REQUIRE(adv.rails.size() == 2u);
    CHECK(adv.rails[0].net == "+3V3");
    CHECK_FALSE(adv.rails[0].advise_2oz);
    CHECK(adv.rails[1].net == "+5V");
    CHECK(adv.rails[1].advise_2oz);
    CHECK(adv.rails[1].length_mm == Approx(40.0));
    CHECK(adv.rails[1].width_um == Approx(3000.0));
    CHECK(adv.rails[1].vdrop_2oz_v == Approx(0.5 * adv.rails[1].vdrop_1oz_v));
    CHECK(adv.rails[1].loss_2oz_w == Approx(0.5 * adv.rails[1].loss_1oz_w));
    CHECK(adv.rails[1].loss_saved_w > 0.0);
    CHECK_THAT(adv.rails[1].advisory, ContainsSubstring("2 oz"));
}

TEST_CASE("Item 126: .kicad_dru min_resolved_spokes with memberOfFootprint() regression fixture",
          "[board_workflow_checks][item126][dru]") {
    const std::string dru_text =
        "(version 1)\n"
        "(rule \"regulator_spokes\"\n"
        "  (priority 10)\n"
        "  (condition \"A.memberOfFootprint('U1')\")\n"
        "  (constraint min_resolved_spokes (min 4))\n"
        ")\n"
        "(rule \"default_spokes\"\n"
        "  (priority 1)\n"
        "  (condition \"A.NetName == 'GND'\")\n"
        "  (constraint min_resolved_spokes (min 2))\n"
        ")\n";

    std::vector<std::string> warnings;
    std::vector<std::string> errors;
    const auto parsed = kr::parse_dru_rules(dru_text, &warnings, &errors);
    CHECK(errors.empty());
    REQUIRE(parsed.size() == 2u);
    REQUIRE(parsed[0].constraints.size() == 1u);
    CHECK(parsed[0].constraints[0].kind == "min_resolved_spokes");
    REQUIRE(parsed[0].constraints[0].min_count.has_value());
    CHECK(*parsed[0].constraints[0].min_count == 4);

    const kr::KiCadPcb pcb = kr::read_kicad_pcb(make_minimal_2layer_pcb(
        "  (footprint \"Test:Reg\" (layer \"F.Cu\") (at 10 10)\n"
        "    (property \"Reference\" \"U1\" (at 0 -2) (layer \"F.SilkS\") (hide yes))\n"
        "    (pad \"1\" smd rect (at 0 0) (size 1 1) (layers \"F.Cu\") (net 1 \"GND\"))\n"
        "  )\n"));
    kr::KiCadDesignRules kdr;
    kr::DruEngineConfig cfg;
    cfg.raw_dru_text = dru_text;
    const kr::DruRuleEngine eng = kr::DruRuleEngine::compile(pcb, kdr, cfg);
    REQUIRE(eng.ok());

    const int gnd = eng.net_index("GND");
    const int fcu = eng.layer_index("F.Cu");
    const auto u1_spokes = eng.query_min_resolved_spokes(gnd, fcu, "U1");
    CHECK(u1_spokes.has_rule);
    CHECK(u1_spokes.min_spokes == 4);
    CHECK(u1_spokes.source_name == "regulator_spokes");

    const auto u2_spokes = eng.query_min_resolved_spokes(gnd, fcu, "U2");
    CHECK(u2_spokes.has_rule);
    CHECK(u2_spokes.min_spokes == 2);
    CHECK(u2_spokes.source_name == "default_spokes");

    // Regression: A.Parent.Reference did not match in KiCad 10.0.8 and must be rejected as unrecognized.
    kr::DruEngineConfig bad_cfg;
    bad_cfg.raw_dru_text =
        "(version 1)\n"
        "(rule \"broken_parent_ref\"\n"
        "  (condition \"A.Parent.Reference == 'U1'\")\n"
        "  (constraint min_resolved_spokes (min 4))\n"
        ")\n";
    const kr::DruRuleEngine bad_eng = kr::DruRuleEngine::compile(pcb, kdr, bad_cfg);
    CHECK_FALSE(bad_eng.ok());
}

TEST_CASE("Item 126: copper-weight-derived fab floor raises min track and clearance to 0.2 mm at 2 oz",
          "[board_workflow_checks][item126][dru]") {
    CHECK(kr::copper_weight_oz_from_thickness_um(35.0) == Approx(1.0));
    CHECK(kr::copper_weight_oz_from_thickness_um(70.0) == Approx(2.0));

    const auto f1 = kr::fab_tier_preset_for_copper_weight(kr::FabTier::Standard, 1.0);
    CHECK(f1.min_track_width_um == Approx(127.0));
    CHECK(f1.min_clearance_um == Approx(127.0));

    const auto f2 = kr::fab_tier_preset_for_copper_weight(kr::FabTier::Standard, 2.0);
    CHECK(f2.min_track_width_um == Approx(200.0));
    CHECK(f2.min_clearance_um == Approx(200.0));

    const auto f3 = kr::fab_tier_preset_for_copper_weight(kr::FabTier::Advanced, 3.0);
    CHECK(f3.min_track_width_um == Approx(254.0));
    CHECK(f3.min_clearance_um == Approx(254.0));

    const kr::KiCadPcb pcb = kr::read_kicad_pcb(make_minimal_2layer_pcb(""));
    kr::KiCadDesignRules kdr;
    kr::DruEngineConfig cfg;
    cfg.escalation.fab_tier = kr::FabTier::Standard;
    cfg.escalation.copper_weight_oz = 2.0;
    const kr::DruRuleEngine eng = kr::DruRuleEngine::compile(pcb, kdr, cfg);
    REQUIRE(eng.ok());
    CHECK(eng.active_fab_floor().min_track_width_um == Approx(200.0));
    CHECK(eng.active_fab_floor().min_clearance_um == Approx(200.0));
}

// ---------------------------------------------------------------------------
// 3. Zones, thru_hole_only, spoke ampacity solid upgrade, stitching & via piercing
// ---------------------------------------------------------------------------

TEST_CASE("Item 126: thru_hole_only zone connect mode round-trips cleanly through KiCad zone writer",
          "[board_workflow_checks][item126][zones]") {
    kr::PlannedPlaneZone pz;
    pz.net_name = "GND";
    pz.layer_name = "F.Cu";
    pz.connect_pads_mode = "thru_hole_only";
    pz.outline_dsn = {{0.0, 0.0}, {20000.0, 0.0}, {20000.0, -20000.0}, {0.0, -20000.0}};

    const kr::KiCadZone kz = kr::planned_zone_to_kicad(pz);
    CHECK(kz.connect_pads_mode == "thru_hole_only");
    const std::string sexpr = kr::format_kicad_zone(kz, 0, false, 1);
    CHECK_THAT(sexpr, ContainsSubstring("(connect_pads thru_hole_only"));

    const kr::KiCadPcb pcb = kr::read_kicad_pcb(make_minimal_2layer_pcb(sexpr));
    REQUIRE(pcb.zones.size() == 1u);
    CHECK(pcb.zones[0].connect_pads_mode == "thru_hole_only");
}

TEST_CASE("Item 126: per-pad solid-connect upgrade when declared pad current exceeds spoke ampacity",
          "[board_workflow_checks][item126][zones]") {
    const kr::KiCadPcb pcb = kr::read_kicad_pcb(make_minimal_2layer_pcb(
        "  (footprint \"Test:FET\" (layer \"F.Cu\") (at 10 10)\n"
        "    (property \"Reference\" \"Q1\" (at 0 -2) (layer \"F.SilkS\") (hide yes))\n"
        "    (pad \"1\" smd rect (at 0 0) (size 2 2) (layers \"F.Cu\") (net 1 \"GND\"))\n"
        "    (pad \"2\" smd rect (at 3 0) (size 1 1) (layers \"F.Cu\") (net 1 \"GND\"))\n"
        "  )\n"));
    std::map<std::pair<std::string, std::string>, double> currents = {
        {{"Q1", "1"}, 8.0},   // Exceeds 4 x 0.25 mm 1 oz thermal spokes
        {{"Q1", "2"}, 0.2},   // Within spoke ampacity
    };
    const auto rep = kr::evaluate_pad_spoke_ampacity_upgrades(
        pcb, "GND", "F.Cu", 35.0, 250.0, true, currents);
    REQUIRE(rep.decisions.size() == 2u);
    CHECK(rep.decisions[0].ref == "Q1");
    CHECK(rep.decisions[0].pin == "1");
    CHECK(rep.decisions[0].upgrade_to_solid);
    CHECK(rep.decisions[1].pin == "2");
    CHECK_FALSE(rep.decisions[1].upgrade_to_solid);
    REQUIRE(rep.solid_overrides.size() == 1u);
    CHECK(rep.solid_overrides[0].ref == "Q1");
    CHECK(rep.solid_overrides[0].pin == "1");
}

TEST_CASE("Item 126: stitching clearances enforce mounting hole, edge, foreign zone, pitch, and islands first",
          "[board_workflow_checks][item126][zones]") {
    const kr::KiCadPcb pcb = kr::read_kicad_pcb(make_minimal_2layer_pcb(
        "  (footprint \"MountingHole:M3\" (layer \"F.Cu\") (at 10 10)\n"
        "    (property \"Reference\" \"H1\" (at 0 -3) (layer \"F.SilkS\") (hide yes))\n"
        "    (pad \"1\" np_thru_hole circle (at 0 0) (size 3.2 3.2) (drill 3.2) (layers \"*.Cu\" \"*.Mask\"))\n"
        "  )\n"
        "  (zone (net 1) (net_name \"GND\") (layer \"F.Cu\") (uuid \"z-gnd\")\n"
        "    (connect_pads (clearance 0.2))\n"
        "    (min_thickness 0.2)\n"
        "    (polygon (pts (xy 0.5 0.5) (xy 49.5 0.5) (xy 49.5 39.5) (xy 0.5 39.5)))\n"
        "  )\n"
        "  (zone (net 2) (net_name \"+5V\") (layer \"B.Cu\") (uuid \"z-5v\")\n"
        "    (connect_pads (clearance 0.2))\n"
        "    (min_thickness 0.2)\n"
        "    (polygon (pts (xy 20 20) (xy 30 20) (xy 30 30) (xy 20 30)))\n"
        "  )\n"));

    kr::StitchingClearanceConfig cfg;
    cfg.mounting_hole_clearance_um = 3300.0;
    cfg.board_edge_clearance_um = 1000.0;
    cfg.foreign_zone_clearance_um = 700.0;
    cfg.pitch_um = 4000.0;
    cfg.min_via_pitch_factor = 0.6;
    cfg.try_island_points_first = true;

    const std::vector<kr::Vec2> islands = {
        {35000.0, 15000.0},  // Valid island seed point
        {10500.0, 10000.0},  // Rejected: inside 3.3 mm mounting-hole keepout
        {500.0, 20000.0},    // Rejected: inside 1.0 mm board edge clearance
        {25000.0, 25000.0},  // Rejected: inside +5V foreign zone
        {35500.0, 15000.0},  // Rejected: closer than 0.6 * 4.0 mm = 2.4 mm to first island via
    };

    const auto plan = kr::plan_stitching_vias(pcb, "GND", islands, cfg);
    CHECK(plan.island_candidates_tried == 5);
    CHECK(plan.island_vias_placed == 1);
    CHECK(plan.rejected_mounting_hole >= 1);
    CHECK(plan.rejected_board_edge >= 1);
    CHECK(plan.rejected_foreign_zone >= 1);
    CHECK(plan.rejected_via_pitch >= 1);
    REQUIRE_FALSE(plan.vias.empty());
    CHECK(plan.vias[0].from_island);
    CHECK(plan.vias[0].pos_um.x == Approx(35000.0));
    CHECK(plan.vias[0].pos_um.y == Approx(15000.0));

    // Every placed via obeys all four geometric clearances.
    for (std::size_t i = 0; i < plan.vias.size(); ++i) {
        const auto p = plan.vias[i].pos_um;
        CHECK(kr::norm(p - kr::Vec2{10000.0, 10000.0}) - 1600.0 - 300.0 >= 3300.0 - 1e-3);
        CHECK(p.x - 300.0 >= 1000.0 - 1e-3);
        CHECK(50000.0 - p.x - 300.0 >= 1000.0 - 1e-3);
        for (std::size_t j = i + 1; j < plan.vias.size(); ++j) {
            CHECK(kr::norm(p - plan.vias[j].pos_um) >= 2400.0 - 1e-3);
        }
    }
}

TEST_CASE("Item 126: foreign-pour via-piercing count and cost in KiCad audit and Board helper",
          "[board_workflow_checks][item126][zones]") {
    const kr::KiCadPcb pcb = kr::read_kicad_pcb(make_minimal_2layer_pcb(
        "  (zone (net 1) (net_name \"GND\") (layer \"B.Cu\") (uuid \"z-gnd\")\n"
        "    (polygon (pts (xy 5 5) (xy 45 5) (xy 45 35) (xy 5 35)))\n"
        "  )\n"
        "  (via (at 20 20) (size 0.6) (drill 0.3) (layers \"F.Cu\" \"B.Cu\") (net 2))\n"
        "  (via (at 25 20) (size 0.6) (drill 0.3) (layers \"F.Cu\" \"B.Cu\") (net 1))\n"));

    kr::ForeignPourViaPierceConfig cfg;
    cfg.cost_per_pierced_layer = 2.5;
    const auto rep = kr::audit_foreign_pour_via_piercing(pcb, cfg);
    CHECK(rep.pierce_count == 1);
    CHECK(rep.unique_vias_piercing == 1);
    CHECK(rep.total_pierce_cost == Approx(2.5));
    REQUIRE(rep.entries.size() == 1u);
    CHECK(rep.entries[0].via_net == "+5V");
    CHECK(rep.entries[0].foreign_pour_net == "GND");
    CHECK(rep.entries[0].pierced_layer == "B.Cu");

    kr::Board board;
    board.layers = {{"F.Cu", false}, {"In1.Cu", false}, {"B.Cu", false}};
    kr::Plane pl;
    pl.net = 0;
    pl.layer = 1;
    pl.outline = {{0.0, 0.0}, {40000.0, 0.0}, {40000.0, 40000.0}, {0.0, 40000.0}};
    board.planes.push_back(pl);
    CHECK(kr::detail::pour_via_pierce_cost(board, 1, {10000.0, 10000.0}, 0, 2, 3.0) == Approx(3.0));
    CHECK(kr::detail::pour_via_pierce_cost(board, 0, {10000.0, 10000.0}, 0, 2, 3.0) == Approx(0.0));
}

// ---------------------------------------------------------------------------
// 4. Placement & pre-flight checks
// ---------------------------------------------------------------------------

TEST_CASE("Item 126: decoupling capacitor orientation check flags inverted cap",
          "[board_workflow_checks][item126][placement]") {
    const kr::KiCadPcb pcb = kr::read_kicad_pcb(make_minimal_2layer_pcb(
        "  (footprint \"Test:IC\" (layer \"F.Cu\") (at 20 20)\n"
        "    (property \"Reference\" \"U1\" (at 0 -3) (layer \"F.SilkS\") (hide yes))\n"
        "    (pad \"1\" smd rect (at -1 0) (size 0.6 0.6) (layers \"F.Cu\") (net 1 \"GND\"))\n"
        "    (pad \"2\" smd rect (at 1 0) (size 0.6 0.6) (layers \"F.Cu\") (net 3 \"+3V3\"))\n"
        "    (pad \"3\" smd rect (at 0 1) (size 0.6 0.6) (layers \"F.Cu\") (net 5 \"TXD\"))\n"
        "  )\n"
        "  (footprint \"Test:C0402\" (layer \"F.Cu\") (at 16 20)\n"
        "    (property \"Reference\" \"C1\" (at 0 -1.5) (layer \"F.SilkS\") (hide yes))\n"
        "    (pad \"1\" smd rect (at 1 0) (size 0.5 0.5) (layers \"F.Cu\") (net 1 \"GND\"))\n"
        "    (pad \"2\" smd rect (at -1 0) (size 0.5 0.5) (layers \"F.Cu\") (net 3 \"+3V3\"))\n"
        "  )\n"
        "  (footprint \"Test:C0402\" (layer \"F.Cu\") (at 16 23)\n"
        "    (property \"Reference\" \"C2\" (at 0 -1.5) (layer \"F.SilkS\") (hide yes))\n"
        "    (pad \"1\" smd rect (at -1 0) (size 0.5 0.5) (layers \"F.Cu\") (net 1 \"GND\"))\n"
        "    (pad \"2\" smd rect (at 1 0) (size 0.5 0.5) (layers \"F.Cu\") (net 3 \"+3V3\"))\n"
        "  )\n"));

    const auto rep = kr::audit_decoupling_cap_orientation(pcb);
    CHECK(rep.checked_caps == 2);
    CHECK(rep.inverted_caps == 1);
    REQUIRE(rep.findings.size() == 2u);
    CHECK(rep.findings[0].cap_ref == "C1");
    CHECK(rep.findings[0].oriented_ok);
    CHECK(rep.findings[1].cap_ref == "C2");
    CHECK_FALSE(rep.findings[1].oriented_ok);
}

TEST_CASE("Item 126: IMU distance to buck inductors and high-current copper (15-20 mm configurable)",
          "[board_workflow_checks][item126][placement]") {
    const kr::KiCadPcb pcb = kr::read_kicad_pcb(make_minimal_2layer_pcb(
        "  (footprint \"Sensor:ICM42688P\" (layer \"F.Cu\") (at 10 10)\n"
        "    (property \"Reference\" \"U1\" (at 0 -2) (layer \"F.SilkS\") (hide yes))\n"
        "    (property \"Value\" \"ICM42688P\" (at 0 2) (layer \"F.Fab\"))\n"
        "    (pad \"1\" smd rect (at 0 0) (size 1 1) (layers \"F.Cu\") (net 1 \"GND\"))\n"
        "  )\n"
        "  (footprint \"Inductor_SMD:L_6x6\" (layer \"F.Cu\") (at 20 10)\n"
        "    (property \"Reference\" \"L1\" (at 0 -4) (layer \"F.SilkS\") (hide yes))\n"
        "    (property \"Value\" \"4.7uH\" (at 0 4) (layer \"F.Fab\"))\n"
        "    (pad \"1\" smd rect (at -1 0) (size 1 1) (layers \"F.Cu\") (net 4 \"SW\"))\n"
        "    (pad \"2\" smd rect (at 1 0) (size 1 1) (layers \"F.Cu\") (net 2 \"+5V\"))\n"
        "  )\n"
        "  (segment (start 10 18) (end 30 18) (width 2.0) (layer \"F.Cu\") (net 2))\n"));

    std::vector<kr::NetCurrentSpec> specs = {{"+5V", 5.0, 10.0, 25.0, "", ""}};
    kr::ImuSpacingOptions opt;
    opt.min_inductor_distance_um = 15000.0;
    opt.recommended_inductor_distance_um = 20000.0;
    opt.min_high_current_distance_um = 15000.0;

    const auto rep = kr::audit_imu_spacing(pcb, specs, opt);
    CHECK(rep.checked_imus == 1);
    CHECK(rep.checked_inductors == 1);
    CHECK(rep.checked_high_current_nets == 1);
    REQUIRE(rep.findings.size() == 2u);
    CHECK(rep.findings[0].hazard_kind == "buck_inductor");
    CHECK(rep.findings[0].severity == "error");
    CHECK(rep.findings[1].hazard_kind == "high_current_copper");
    CHECK(rep.findings[1].severity == "error");
}

TEST_CASE("Item 126: opposite-side PTH pad (+0.4 mm) overlap check with intended-overlap allow-list",
          "[board_workflow_checks][item126][placement]") {
    const kr::KiCadPcb pcb = kr::read_kicad_pcb(make_minimal_2layer_pcb(
        "  (footprint \"Connector:PinHeader_1x01\" (layer \"F.Cu\") (at 20 20)\n"
        "    (property \"Reference\" \"J1\" (at 0 -3) (layer \"F.SilkS\") (hide yes))\n"
        "    (fp_rect (start -1.5 -1.5) (end 1.5 1.5) (layer \"F.CrtYd\"))\n"
        "    (pad \"1\" thru_hole circle (at 0 0) (size 1.6 1.6) (drill 1.0) (layers \"*.Cu\") (net 1 \"GND\"))\n"
        "  )\n"
        "  (footprint \"Resistor_SMD:R_0603\" (layer \"B.Cu\") (at 21.8 20)\n"
        "    (property \"Reference\" \"R1\" (at 0 -2) (layer \"B.SilkS\") (hide yes))\n"
        "    (fp_rect (start -0.8 -0.6) (end 0.8 0.6) (layer \"B.CrtYd\"))\n"
        "    (pad \"1\" smd rect (at -0.5 0) (size 0.5 0.5) (layers \"B.Cu\") (net 1 \"GND\"))\n"
        "    (pad \"2\" smd rect (at 0.5 0) (size 0.5 0.5) (layers \"B.Cu\") (net 2 \"+5V\"))\n"
        "  )\n"));
    // Gap between J1 pad right edge (20.8 mm) and R1 courtyard left edge (21.0 mm) is 0.2 mm < 0.4 mm.
    const auto rep = kr::audit_opposite_side_pth_overlaps(pcb);
    CHECK(rep.checked_pth_pads == 1);
    REQUIRE(rep.findings.size() == 1u);
    CHECK(rep.findings[0].pth_ref == "J1");
    CHECK(rep.findings[0].opposite_ref == "R1");
    CHECK(rep.findings[0].clearance_um == Approx(200.0).margin(1.0));

    // Allow-list suppresses the intended overlap.
    kr::OppositeSidePthOptions allow_opt;
    allow_opt.allowed_overlaps.emplace_back("J1", "R1");
    const auto rep_allowed = kr::audit_opposite_side_pth_overlaps(pcb, allow_opt);
    CHECK(rep_allowed.findings.empty());
    CHECK(rep_allowed.suppressed_by_allow_list == 1);

    // Also verify Placer validate_placement opposite-side PTH overlap hook.
    kr::PlacerBoard pb;
    pb.outline_um = {{0.0, 0.0}, {50000.0, 0.0}, {50000.0, 40000.0}, {0.0, 40000.0}};
    kr::PlacerPart j1;
    j1.ref = "J1";
    j1.pos_um = {20000.0, 20000.0};
    j1.side = kr::PlacerSide::Front;
    j1.local_courtyard_um = {-1500.0, -1500.0, 1500.0, 1500.0};
    j1.pins.push_back({"1", "GND", {0.0, 0.0}, 800.0, true});
    kr::PlacerPart r1;
    r1.ref = "R1";
    r1.pos_um = {21800.0, 20000.0};
    r1.side = kr::PlacerSide::Back;
    r1.local_courtyard_um = {-800.0, -600.0, 800.0, 600.0};
    pb.parts = {j1, r1};

    kr::PlacerOptions popt;
    popt.check_opposite_side_pth_overlap = true;
    popt.opposite_side_pth_margin_um = 400.0;
    const auto leg_fail = kr::verify_placement_legality(pb, {}, popt);
    CHECK(leg_fail.courtyard_overlap_count == 1);

    popt.allowed_opposite_side_overlaps.emplace_back("J1", "R1");
    const auto leg_ok = kr::verify_placement_legality(pb, {}, popt);
    CHECK(leg_ok.courtyard_overlap_count == 0);
}

TEST_CASE("Item 126: preflight.editor-lock refuses preflight and native writes when .lck exists",
          "[board_workflow_checks][item126][preflight]") {
    namespace fs = std::filesystem;
    const fs::path tmp_dir = fs::temp_directory_path() / "kr_item126_editor_lock_test";
    fs::remove_all(tmp_dir);
    fs::create_directories(tmp_dir);

    const fs::path in_pcb = tmp_dir / "board.kicad_pcb";
    const fs::path out_pcb = tmp_dir / "board_out.kicad_pcb";
    const fs::path in_lock = kr::detail::kicad_editor_lock_path(in_pcb);
    const fs::path out_lock = kr::detail::kicad_editor_lock_path(out_pcb);
    CHECK(in_lock.filename().string() == "~board.kicad_pcb.lck");

    const std::string pcb_bytes = make_minimal_2layer_pcb(
        "  (footprint \"Test:R\" (layer \"F.Cu\") (at 10 10)\n"
        "    (property \"Reference\" \"R1\" (at 0 -2) (layer \"F.SilkS\") (hide yes))\n"
        "    (fp_rect (start -1 -1) (end 1 1) (layer \"F.CrtYd\"))\n"
        "    (pad \"1\" smd rect (at 0 0) (size 0.8 0.8) (layers \"F.Cu\") (net 1 \"GND\"))\n"
        "  )\n");
    {
        std::ofstream f(in_pcb, std::ios::binary);
        f << pcb_bytes;
    }
    const kr::KiCadPcb pcb = kr::read_kicad_pcb(pcb_bytes);
    // Without lock file: no editor-lock fault.
    const auto clean_faults = kr::detail::preflight(pcb, in_pcb.string());
    for (const auto& f : clean_faults) CHECK(f.code != "preflight.editor-lock");

    // With ~board.kicad_pcb.lck present: preflight reports preflight.editor-lock.
    {
        std::ofstream lf(in_lock, std::ios::binary);
        lf << "pid=1234\n";
    }
    const auto locked_faults = kr::detail::preflight(pcb, in_pcb.string());
    REQUIRE_FALSE(locked_faults.empty());
    CHECK(locked_faults[0].code == "preflight.editor-lock");
    fs::remove(in_lock);

    // Native CLI write refuses when ~board_out.kicad_pcb.lck exists.
    {
        std::ofstream lf(out_lock, std::ios::binary);
        lf << "pid=5678\n";
    }
    std::ostringstream cli_out;
    std::ostringstream cli_err;
    const int rc = kr::run_cli(
        {"--pcb-in", in_pcb.string(), "--pcb-out", out_pcb.string(), "--audit-board"},
        cli_out, cli_err);
    CHECK(rc != 0);
    CHECK_THAT(cli_err.str(), ContainsSubstring("preflight.editor-lock"));
    CHECK_FALSE(fs::exists(out_pcb));

    fs::remove_all(tmp_dir);
}

// ---------------------------------------------------------------------------
// 5. DRC zone localization, power thin-run listing, checks_not_run & SilkscreenHazard
// ---------------------------------------------------------------------------

TEST_CASE("Item 126: KiCad DRC zone violations localize to nearest pad of net instead of first zone corner",
          "[board_workflow_checks][item126][audit]") {
    const kr::KiCadPcb pcb = kr::read_kicad_pcb(make_minimal_2layer_pcb(
        "  (footprint \"Test:U1\" (layer \"F.Cu\") (at 12 15)\n"
        "    (property \"Reference\" \"U1\" (at 0 -2) (layer \"F.SilkS\") (hide yes))\n"
        "    (pad \"3\" smd rect (at 0 0) (size 1 1) (layers \"F.Cu\") (net 1 \"GND\"))\n"
        "  )\n"
        "  (footprint \"Test:U2\" (layer \"F.Cu\") (at 42 35)\n"
        "    (property \"Reference\" \"U2\" (at 0 -2) (layer \"F.SilkS\") (hide yes))\n"
        "    (pad \"7\" smd rect (at 0 0) (size 1 1) (layers \"F.Cu\") (net 1 \"GND\"))\n"
        "  )\n"
        "  (zone (net 1) (net_name \"GND\") (layer \"F.Cu\") (uuid \"zone-gnd-1\")\n"
        "    (polygon (pts (xy 1 1) (xy 49 1) (xy 49 39) (xy 1 39)))\n"
        "  )\n"));

    // Zone violation reported at first zone corner (1 mm, 1 mm) with only zone_uuid (no net_name).
    kr::ZoneDrcViolationInput vin;
    vin.type = "copper_sliver";
    vin.severity = "warning";
    vin.description = "Zone sliver";
    vin.layer = "F.Cu";
    vin.zone_uuid = "zone-gnd-1";
    vin.reported_pos_um = {1000.0, 1000.0};

    const auto locs = kr::localize_kicad_drc_zone_violations(pcb, {vin});
    REQUIRE(locs.size() == 1u);
    CHECK(locs[0].localized_to_pad);
    CHECK(locs[0].net_name == "GND");
    CHECK(locs[0].nearest_pad_ref == "U1");
    CHECK(locs[0].nearest_pad_number == "3");
    CHECK(locs[0].localized_pos_um.x == Approx(12000.0));
    CHECK(locs[0].localized_pos_um.y == Approx(15000.0));
}

TEST_CASE("Item 126: joined power-net thin-run listing detects narrowest width, bbox, and sole-path flag",
          "[board_workflow_checks][item126][audit]") {
    const kr::KiCadPcb pcb = kr::read_kicad_pcb(make_minimal_2layer_pcb(
        "  (footprint \"Test:Src\" (layer \"F.Cu\") (at 5 10)\n"
        "    (property \"Reference\" \"J1\" (at 0 -2) (layer \"F.SilkS\") (hide yes))\n"
        "    (pad \"1\" smd rect (at 0 0) (size 1 1) (layers \"F.Cu\") (net 2 \"+5V\"))\n"
        "  )\n"
        "  (footprint \"Test:Load1\" (layer \"F.Cu\") (at 25 10)\n"
        "    (property \"Reference\" \"U1\" (at 0 -2) (layer \"F.SilkS\") (hide yes))\n"
        "    (pad \"1\" smd rect (at 0 0) (size 1 1) (layers \"F.Cu\") (net 2 \"+5V\"))\n"
        "  )\n"
        "  (footprint \"Test:Load2\" (layer \"F.Cu\") (at 25 25)\n"
        "    (property \"Reference\" \"U2\" (at 0 -2) (layer \"F.SilkS\") (hide yes))\n"
        "    (pad \"1\" smd rect (at 0 0) (size 1 1) (layers \"F.Cu\") (net 2 \"+5V\"))\n"
        "  )\n"
        "  (segment (start 5 10) (end 15 10) (width 0.30) (layer \"F.Cu\") (net 2))\n"
        "  (segment (start 15 10) (end 25 10) (width 0.20) (layer \"F.Cu\") (net 2))\n"
        "  (segment (start 5 10) (end 5 25) (width 1.00) (layer \"F.Cu\") (net 2))\n"
        "  (segment (start 5 25) (end 25 25) (width 1.00) (layer \"F.Cu\") (net 2))\n"
        "  (segment (start 5 25) (end 15 28) (width 0.25) (layer \"F.Cu\") (net 2))\n"
        "  (segment (start 15 28) (end 25 25) (width 0.25) (layer \"F.Cu\") (net 2))\n"));

    kr::PowerThinRunOptions opt;
    opt.thin_width_threshold_um = 500.0;
    const auto rep = kr::list_power_net_thin_runs(pcb, opt);
    REQUIRE(rep.runs.size() == 2u);

    // Narrowest run (200 um) is the joined 20 mm sole path to U1.1.
    CHECK(rep.runs[0].net_name == "+5V");
    CHECK(rep.runs[0].layer == "F.Cu");
    CHECK(rep.runs[0].narrowest_width_um == Approx(200.0));
    CHECK(rep.runs[0].total_length_um == Approx(20000.0));
    CHECK(rep.runs[0].segment_count == 2);
    CHECK(rep.runs[0].sole_path_to_load);
    CHECK_FALSE(rep.runs[0].affected_load_pads.empty());
    CHECK(rep.runs[0].bbox_um.x0 < 5000.0);
    CHECK(rep.runs[0].bbox_um.x1 > 25000.0);

    // Parallel thin branch (250 um) has a 1.0 mm redundant path in parallel -> NOT sole path.
    CHECK(rep.runs[1].narrowest_width_um == Approx(250.0));
    CHECK_FALSE(rep.runs[1].sole_path_to_load);
}

TEST_CASE("Item 126: checks_not_run in verdict JSON and SilkscreenHazard under-body / < 0.8 mm text",
          "[board_workflow_checks][item126][audit]") {
    const kr::KiCadPcb pcb = kr::read_kicad_pcb(make_minimal_2layer_pcb(
        "  (footprint \"Test:U1\" (layer \"F.Cu\") (at 20 20)\n"
        "    (property \"Reference\" \"U1\" (at 0 0) (layer \"F.SilkS\")\n"
        "      (effects (font (size 0.6 0.6) (thickness 0.12))))\n"
        "    (fp_rect (start -3 -3) (end 3 3) (layer \"F.Fab\"))\n"
        "    (pad \"1\" smd rect (at -2 0) (size 0.6 0.6) (layers \"F.Cu\") (net 1 \"GND\"))\n"
        "  )\n"
        "  (gr_text \"TINY\" (at 40 35) (layer \"F.SilkS\")\n"
        "    (effects (font (size 0.5 0.5) (thickness 0.1))))\n"
        "  (gr_text \"GOOD\" (at 40 30) (layer \"F.SilkS\")\n"
        "    (effects (font (size 1.0 1.0) (thickness 0.15))))\n"));

    kr::HygieneAuditOptions hopt;
    const auto hrep = kr::audit_board_hygiene(pcb, nullptr, hopt);
    bool found_tiny_gr = false;
    bool found_tiny_ref = false;
    bool found_under_body = false;
    for (const auto& f : hrep.findings) {
        if (f.kind != kr::HygieneKind::SilkscreenHazard) continue;
        if (f.reason.find("gr_text:TINY") != std::string::npos && f.reason.find("height") != std::string::npos) {
            found_tiny_gr = true;
        }
        if (f.reason.find("U1:Reference") != std::string::npos && f.reason.find("height") != std::string::npos) {
            found_tiny_ref = true;
        }
        if (f.reason.find("lies under part body U1") != std::string::npos) {
            found_under_body = true;
        }
    }
    CHECK(found_tiny_gr);
    CHECK(found_tiny_ref);
    CHECK(found_under_body);

    // Verdict JSON includes checks_not_run both in BoardAuditReport and UnifiedAuditResult.
    kr::BoardAuditOptions ba_opt;
    kr::BoardVerdictInput vi;
    vi.total_connections = 1;
    vi.routed_connections = 1;
    vi.checks_not_run = {"thermal_dc", "kicad_drc", "thermal_dc"};
    ba_opt.verdict_input = vi;

    const auto ba_rep = kr::audit_board(pcb, nullptr, ba_opt);
    REQUIRE(ba_rep.verdict.has_value());
    REQUIRE(ba_rep.verdict->checks_not_run.size() == 2u);
    CHECK(ba_rep.verdict->checks_not_run[0] == "kicad_drc");
    CHECK(ba_rep.verdict->checks_not_run[1] == "thermal_dc");
    const std::string ba_json = kr::format_board_audit_json(ba_rep);
    CHECK_THAT(ba_json, ContainsSubstring("\"checks_not_run\":[\"kicad_drc\",\"thermal_dc\"]"));

    kr::UnifiedAuditOptions uopt;
    uopt.board_audit = ba_opt;
    const auto urep = kr::run_unified_board_audit(pcb, nullptr, uopt);
    const std::string ujson = kr::format_unified_audit_json(urep);
    CHECK_THAT(ujson, ContainsSubstring("\"checks_not_run\""));
    CHECK_THAT(ujson, ContainsSubstring("kicad_drc"));
}

TEST_CASE("Item 126: 1t == 4t routing determinism holds unchanged",
          "[board_workflow_checks][item126][determinism]") {
    kr::Board board;
    board.name = "item126_det";
    board.layers = {{"F.Cu", false}, {"B.Cu", false}};
    board.boundaries = {{{0.0, 0.0}, {20000.0, 0.0}, {20000.0, 15000.0}, {0.0, 15000.0}}};
    board.default_width = 250.0;
    board.default_clearance = 200.0;
    kr::ViaPadstack vp;
    vp.name = "Via[0-1]_600:300_um";
    vp.diameter = 600.0;
    vp.drill = 300.0;
    vp.top = 0;
    vp.bot = 1;
    board.vias.push_back(std::move(vp));
    kr::Net net1;
    net1.name = "N1";
    kr::Net net2;
    net2.name = "N2";
    board.nets = {std::move(net1), std::move(net2)};

    auto add_pad = [&](const char* ref, const char* pin, int net, kr::Vec2 pos) {
        kr::Pad p;
        p.ref = ref;
        p.pin = pin;
        p.net = net;
        p.pos = pos;
        p.copper.push_back({0, kr::Shape::circle(pos, 400.0)});
        const int idx = static_cast<int>(board.pads.size());
        board.pads.push_back(std::move(p));
        board.nets[static_cast<std::size_t>(net)].pads.push_back(idx);
    };
    add_pad("U1", "1", 0, {3000.0, 4000.0});
    add_pad("U2", "1", 0, {17000.0, 11000.0});
    add_pad("U1", "2", 1, {3000.0, 11000.0});
    add_pad("U2", "2", 1, {17000.0, 4000.0});

    kr::RouterOptions opt1;
    opt1.threads = 1;
    kr::RouterOptions opt4;
    opt4.threads = 4;

    const auto res1 = kr::route_board(board, opt1);
    const auto res4 = kr::route_board(board, opt4);

    REQUIRE(res1.connections_routed == 2);
    REQUIRE(res4.connections_routed == 2);
    CHECK(res1.expansions == res4.expansions);
    CHECK(kr::verify_routes(board, res1, opt1).empty());
    CHECK(kr::verify_routes(board, res4, opt4).empty());
    CHECK(krtest::copper_connected(board, res1, 0));
    CHECK(krtest::copper_connected(board, res1, 1));
    std::ostringstream ses1;
    std::ostringstream ses4;
    kr::write_ses(ses1, board, res1, "det", "det.dsn");
    kr::write_ses(ses4, board, res4, "det", "det.dsn");
    CHECK(ses1.str() == ses4.str());
}

TEST_CASE("Item 126: thru_hole_only routing and verify_and_stitch_power_planes treat SMD solid and PTH thermal",
          "[board_workflow_checks][item126][zones]") {
    kr::Board board;
    board.name = "item126_tho";
    board.layers = {{"F.Cu", false}, {"B.Cu", false}};
    board.boundaries = {{{0.0, 0.0}, {24000.0, 0.0}, {24000.0, 18000.0}, {0.0, 18000.0}}};
    board.default_width = 250.0;
    board.default_clearance = 200.0;
    kr::ViaPadstack vp;
    vp.name = "Via[0-1]_600:300_um";
    vp.diameter = 600.0;
    vp.drill = 300.0;
    vp.top = 0;
    vp.bot = 1;
    board.vias.push_back(std::move(vp));

    kr::Net ngnd;
    ngnd.name = "GND";
    kr::Net nsig;
    nsig.name = "SIG";
    board.nets = {std::move(ngnd), std::move(nsig)};

    auto add_smd = [&](const char* ref, const char* pin, int net, int layer, kr::Vec2 pos) {
        kr::Pad p;
        p.ref = ref;
        p.pin = pin;
        p.net = net;
        p.pos = pos;
        p.copper.push_back({layer, kr::Shape::circle(pos, 500.0)});
        const int idx = static_cast<int>(board.pads.size());
        board.pads.push_back(std::move(p));
        board.nets[static_cast<std::size_t>(net)].pads.push_back(idx);
    };
    auto add_pth = [&](const char* ref, const char* pin, int net, kr::Vec2 pos) {
        kr::Pad p;
        p.ref = ref;
        p.pin = pin;
        p.net = net;
        p.pos = pos;
        p.copper.push_back({-1, kr::Shape::circle(pos, 600.0)});
        const int idx = static_cast<int>(board.pads.size());
        board.pads.push_back(std::move(p));
        board.nets[static_cast<std::size_t>(net)].pads.push_back(idx);
    };
    add_smd("U1", "1", 0, 0, {6000.0, 9000.0});
    add_pth("J1", "1", 0, {18000.0, 9000.0});
    add_smd("U2", "1", 1, 0, {6000.0, 14000.0});
    add_smd("U3", "1", 1, 0, {18000.0, 14000.0});

    kr::PlannedPlaneZone pz;
    pz.net = 0;
    pz.net_name = "GND";
    pz.layer = 0;
    pz.layer_name = "F.Cu";
    pz.topology = kr::PlaneTopology::Local;
    pz.connect_pads_mode = "thru_hole_only";
    pz.clearance_um = 200.0;
    pz.min_thickness_um = 200.0;
    pz.thermal_gap_um = 250.0;
    pz.thermal_bridge_width_um = 300.0;
    pz.outline_dsn = {{2000.0, 2000.0}, {22000.0, 2000.0}, {22000.0, 16000.0}, {2000.0, 16000.0}};

    kr::PowerPlanePlanReport plan;
    plan.enabled = true;
    plan.zones.push_back(pz);

    kr::RouterOptions ropt;
    ropt.threads = 1;
    ropt.plane_specs.push_back("GND:F.Cu");
    ropt.plane_thru_hole_only = true;
    kr::RouteResult rr = kr::route_board(board, ropt);
    CHECK(kr::verify_routes(board, rr, ropt).empty());
    REQUIRE_FALSE(rr.power_planes.zones.empty());
    CHECK(rr.power_planes.zones[0].connect_pads_mode == "thru_hole_only");

    kr::PowerPlaneVerifyStats stats = kr::verify_and_stitch_power_planes(board, ropt, ropt, rr, plan);
    CHECK_FALSE(stats.stopped_early);
    CHECK(plan.zones[0].surviving_coverage > 0.0);
}

TEST_CASE("Item 126: additional branch coverage for thermal, DRU, stitching, placement, and thin runs",
          "[board_workflow_checks][item126][coverage]") {
    // 1. Thermal: conductive bore fill in DC, default epoxy fill, explicit plating, and soldered PTH thermal.
    kr::ThermalDcMaterials mat;
    const auto explicit_v = kr::compute_via_barrel_conduction("micro", 200.0, 18.0, true, 0.0, 1.0e7, mat);
    CHECK(explicit_v.plating_um == Approx(18.0));
    CHECK_FALSE(explicit_v.used_nonstandard_plating_assumption);
    CHECK(explicit_v.bore_fill_k_w_mk == Approx(0.25));
    CHECK(explicit_v.effective_electrical_area_mm2 > explicit_v.wall_area_mm2);

    kr::ThermalDcBoard b_via;
    b_via.stackup = kr::ThermalDcStackup::make_uniform(2, 35.0, 1600.0);
    b_via.domain_um = {0.0, 0.0, 10000.0, 6000.0};
    b_via.tracks.push_back({"PWR", 0, {2000.0, 3000.0}, {5000.0, 3000.0}, 1000.0, "t1"});
    b_via.tracks.push_back({"PWR", 1, {5000.0, 3000.0}, {8000.0, 3000.0}, 1000.0, "t2"});
    kr::CopperPad pa;
    pa.net = "PWR"; pa.ref = "J1"; pa.pin = "1"; pa.layer = 0;
    pa.center_um = {2000.0, 3000.0}; pa.shape_um = kr::Shape::circle(pa.center_um, 500.0);
    kr::CopperPad pb;
    pb.net = "PWR"; pb.ref = "J2"; pb.pin = "1"; pb.layer = 1;
    pb.center_um = {8000.0, 3000.0}; pb.shape_um = kr::Shape::circle(pb.center_um, 500.0);
    kr::CopperPad pth;
    pth.net = "PWR"; pth.ref = "J3"; pth.pin = "1"; pth.layer = 0;
    pth.top_layer = 0; pth.bot_layer = 1; pth.drill_um = 800.0;
    pth.center_um = {3000.0, 3000.0}; pth.shape_um = kr::Shape::circle(pth.center_um, 500.0);
    b_via.pads = {pa, pb, pth};
    kr::CopperVia cv;
    cv.net = "PWR"; cv.pos_um = {5000.0, 3000.0}; cv.drill_um = 300.0; cv.diameter_um = 600.0;
    cv.top_layer = 0; cv.bot_layer = 1; cv.via_type = "buried"; cv.filled = true;
    cv.bore_fill_k_w_mk = 50.0; cv.bore_fill_sigma_s_m = 5.0e6;
    b_via.vias.push_back(cv);
    b_via.pad_currents.push_back({"PWR", "J1", "1", 2.0, std::nullopt});
    b_via.pad_currents.push_back({"PWR", "J2", "1", -2.0, 0.0});
    b_via.heat_sources.push_back({"J1", 0, {1500.0, 2500.0, 2500.0, 3500.0}, 0.2});

    kr::ThermalDcOptions th_opt;
    th_opt.cell_size_um = 500.0;
    th_opt.model_via_kind_and_fill = true;
    th_opt.model_soldered_pth_leads = true;
    th_opt.compute_bottlenecks = false;
    const auto coupled = kr::solve_coupled_thermal_dc(b_via, th_opt);
    REQUIRE(coupled.ok);
    CHECK_FALSE(coupled.assumptions.nonstandard_assumptions.empty());
    CHECK_THAT(coupled.to_json(), ContainsSubstring("buried via plating assumed"));

    // 2. DRU copper weights (1.25 oz, 1.5 oz, 4.0 oz) and min_resolved_spokes edge/error cases.
    CHECK(kr::fab_tier_preset_for_copper_weight(kr::FabTier::Standard, 1.25).min_track_width_um > 127.0);
    CHECK(kr::fab_tier_preset_for_copper_weight(kr::FabTier::Standard, 1.5).min_track_width_um == Approx(150.0));
    CHECK(kr::fab_tier_preset_for_copper_weight(kr::FabTier::Standard, 4.0).min_track_width_um == Approx(300.0));

    std::vector<std::string> dwarn;
    std::vector<std::string> derr;
    const auto dru_edge = kr::parse_dru_rules(
        "(version 1)\n"
        "(rule \"ok_opt\" (constraint min_resolved_spokes (opt 3) (max 4)))\n"
        "(rule \"bad_val\" (constraint min_resolved_spokes (min -1)))\n"
        "(rule \"bad_bound\" (constraint min_resolved_spokes (bogus 2)))\n"
        "(rule \"fraction\" (constraint min_resolved_spokes 2.5))\n"
        "(rule \"bare\" (constraint min_resolved_spokes 2))\n",
        &dwarn, &derr);
    REQUIRE(dru_edge.size() == 5u);
    REQUIRE(dru_edge[4].constraints.size() == 1u);
    CHECK(dru_edge[4].constraints[0].min_count == 2);
    CHECK(derr.size() == 3u);
    REQUIRE(dru_edge[0].constraints.size() == 1u);
    CHECK(dru_edge[0].constraints[0].opt_count == 3);
    CHECK(dru_edge[0].constraints[0].max_count == 4);

    // 3. Foreign pour via piercing with window cutout + multiple vias.
    kr::Board board;
    board.layers = {{"F.Cu", false}, {"In1.Cu", false}, {"B.Cu", false}};
    kr::Plane pl;
    pl.net = 0;
    pl.layer = 1;
    pl.outline = {{0.0, 0.0}, {40000.0, 0.0}, {40000.0, 40000.0}, {0.0, 40000.0}};
    pl.windows.push_back({{8000.0, 8000.0}, {12000.0, 8000.0}, {12000.0, 12000.0}, {8000.0, 12000.0}});
    board.planes.push_back(pl);
    CHECK(kr::foreign_pour_via_pierce_cost(board, 1, {10000.0, 10000.0}, 0, 2, 2.0) == Approx(0.0));

    // 4. Stitching: foreign copper pad/seg/via rejection, existing same-net via, try_island_points_first=false,
    //    plus decoupling pour fallback, IMU warning band + zone, wildcard allow-list, thin run with via + zone.
    const kr::KiCadPcb rich_pcb = kr::read_kicad_pcb(make_minimal_2layer_pcb(
        "  (footprint \"Sensor:BNO055\" (layer \"F.Cu\") (at 5 5)\n"
        "    (property \"Reference\" \"U10\" (at 0 -2) (layer \"F.SilkS\") (hide yes))\n"
        "    (property \"Value\" \"BNO055\" (at 0 2) (layer \"F.Fab\"))\n"
        "    (pad \"1\" smd rect (at 0 0) (size 1 1) (layers \"F.Cu\") (net 1 \"GND\"))\n"
        "  )\n"
        "  (footprint \"Ind:L_SM\" (layer \"F.Cu\") (at 23 5)\n"
        "    (property \"Reference\" \"L2\" (at 0 -2) (layer \"F.SilkS\") (hide yes))\n"
        "    (property \"Value\" \"PART\" (at 0 2) (layer \"F.Fab\"))\n"
        "    (pad \"1\" smd rect (at 0 0) (size 1 1) (layers \"F.Cu\") (net 4 \"SW\"))\n"
        "  )\n"
        "  (footprint \"Connector:H1x2\" (layer \"F.Cu\") (at 35 5)\n"
        "    (property \"Reference\" \"J9\" (at 0 -2) (layer \"F.SilkS\") (hide yes))\n"
        "    (property \"Value\" \"DBG\" (at 0 2) (layer \"F.Fab\"))\n"
        "    (pad \"1\" thru_hole circle (at -1 0) (size 1.4 1.4) (drill 0.8) (layers \"*.Cu\") (net 5 \"TXD\"))\n"
        "    (pad \"2\" thru_hole circle (at 1 0) (size 1.4 1.4) (drill 0.8) (layers \"*.Cu\") (net 6 \"RXD\"))\n"
        "  )\n"
        "  (footprint \"Test:Cap\" (layer \"F.Cu\") (at 10 30)\n"
        "    (property \"Reference\" \"C9\" (at 0 -2) (layer \"F.SilkS\") (hide yes))\n"
        "    (pad \"1\" smd rect (at -1 0) (size 0.5 0.5) (layers \"F.Cu\") (net 1 \"GND\"))\n"
        "    (pad \"2\" smd rect (at 1 0) (size 0.5 0.5) (layers \"F.Cu\") (net 3 \"+3V3\"))\n"
        "  )\n"
        "  (footprint \"Test:BackR\" (layer \"B.Cu\") (at 35 5)\n"
        "    (property \"Reference\" \"R9\" (at 0 -2) (layer \"B.SilkS\") (hide yes))\n"
        "    (pad \"1\" smd rect (at 0 0) (size 0.8 0.8) (layers \"B.Cu\") (net 1 \"GND\"))\n"
        "  )\n"
        "  (zone (net 1) (net_name \"GND\") (layer \"F.Cu\") (uuid \"zg\")\n"
        "    (polygon (pts (xy 2 15) (xy 48 15) (xy 48 38) (xy 2 38)))\n"
        "  )\n"
        "  (zone (net 2) (net_name \"+5V\") (layer \"B.Cu\") (uuid \"z5\")\n"
        "    (polygon (pts (xy 4 10) (xy 15 10) (xy 15 14) (xy 4 14)))\n"
        "  )\n"
        "  (via (at 20 25) (size 0.6) (drill 0.3) (layers \"F.Cu\" \"B.Cu\") (net 1))\n"
        "  (via (at 25 25) (size 0.6) (drill 0.3) (layers \"F.Cu\" \"B.Cu\") (net 2))\n"
        "  (via (at 28 25) (size 0.6) (drill 0.3) (layers \"F.Cu\" \"B.Cu\") (net 3))\n"
        "  (segment (start 30 25) (end 40 25) (width 0.3) (layer \"F.Cu\") (net 2))\n"
        "  (segment (start 10 12) (end 25 25) (width 0.25) (layer \"B.Cu\") (net 2))\n"));

    kr::StitchingClearanceConfig scfg;
    scfg.pitch_um = 6000.0;
    scfg.try_island_points_first = false;
    const auto splan = kr::plan_stitching_vias(
        rich_pcb, "GND",
        {{1000.0, 5000.0}, {25000.0, 25000.0}, {35000.0, 25000.0}, {42000.0, 30000.0}},
        scfg);
    CHECK(splan.rejected_outside_zone >= 1);
    CHECK(splan.rejected_foreign_copper >= 1);

    const auto pierce2 = kr::audit_foreign_pour_via_piercing(rich_pcb);
    CHECK(pierce2.pierce_count >= 2);

    const auto dec_pour = kr::audit_decoupling_cap_orientation(rich_pcb);
    CHECK(dec_pour.checked_caps == 1);
    CHECK(dec_pour.findings[0].ic_ref == "GND_POUR");

    kr::ImuSpacingOptions imu_opt;
    imu_opt.min_inductor_distance_um = 15000.0;
    imu_opt.recommended_inductor_distance_um = 20000.0;
    imu_opt.high_current_nets = {"+5V"};
    const auto imu_rep = kr::audit_imu_spacing(rich_pcb, {}, imu_opt);
    CHECK(imu_rep.findings.size() == 2u);
    CHECK(imu_rep.findings[0].severity == "warning");  // 17 mm between 15 and 20 mm

    kr::OppositeSidePthOptions pth_opt;
    pth_opt.allowed_overlaps.emplace_back("J*", "R*");
    const auto pth_rep = kr::audit_opposite_side_pth_overlaps(rich_pcb, pth_opt);
    CHECK(pth_rep.findings.empty());
    CHECK(pth_rep.suppressed_by_allow_list >= 1);

    const auto thin2 = kr::list_power_net_thin_runs(rich_pcb);
    CHECK_FALSE(thin2.runs.empty());

    kr::SensitivePartReturnCurrentOptions sopt;
    sopt.explicit_part_refs = {"R9"};
    kr::ThermalDcBoard rdc;
    rdc.stackup = kr::ThermalDcStackup::make_uniform(2, 35.0, 1530.0);
    rdc.domain_um = {0.0, 0.0, 50000.0, 40000.0};
    rdc.tracks.push_back({"GND", 0, {2000.0, 5000.0}, {45000.0, 5000.0}, 2000.0, "g"});
    kr::CopperPad gp0; gp0.net = "GND"; gp0.ref = "A"; gp0.pin = "1"; gp0.layer = 0;
    gp0.center_um = {2000.0, 5000.0}; gp0.shape_um = kr::Shape::circle(gp0.center_um, 600.0);
    kr::CopperPad gp1; gp1.net = "GND"; gp1.ref = "B"; gp1.pin = "1"; gp1.layer = 0;
    gp1.center_um = {45000.0, 5000.0}; gp1.shape_um = kr::Shape::circle(gp1.center_um, 600.0);
    rdc.pads = {gp0, gp1};
    rdc.pad_currents = {{"GND", "A", "1", 2.0, std::nullopt}, {"GND", "B", "1", -2.0, 0.0}};
    kr::ThermalDcOptions nopt;
    nopt.cell_size_um = 500.0;
    nopt.named_dc_case = true;
    const auto ndc = kr::solve_dc_net(rdc, "GND", nopt);
    REQUIRE(ndc.ok);
    const auto srep = kr::analyze_return_current_under_sensitive_parts(rich_pcb, rdc, {ndc}, sopt);
    CHECK(srep.entries.size() >= 3u);
}
