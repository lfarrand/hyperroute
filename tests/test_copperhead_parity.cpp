// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "kr/audit_report.hpp"
#include "kr/board_audit.hpp"
#include "kr/cli.hpp"
#include "kr/copperhead_parity.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/part_data.hpp"
#include "kr/placer.hpp"
#include "kr/power_planes.hpp"
#include "kr/region_infer.hpp"
#include "kr/router.hpp"
#include "kr/routing_plan.hpp"
#include "kr/ses_writer.hpp"
#include "route_checks.hpp"

using Catch::Approx;
using namespace kr;

namespace {

Board make_simple_two_layer_board(double wide_power_width_um = 250.0,
                                  double corridor_gap_um = 1400.0) {
    Board b;
    b.name = "parity_test_board";
    b.default_width = 200.0;
    b.default_clearance = 200.0;
    b.layers = {{"F.Cu", false}, {"B.Cu", false}};
    b.boundaries = {{{0, 0}, {30000, 0}, {30000, 20000}, {0, 20000}}};

    ViaPadstack vp;
    vp.name = "via_std";
    vp.diameter = 600.0;
    vp.drill = 300.0;
    vp.top = 0;
    vp.bot = 1;
    b.vias.push_back(vp);

    auto add_pad = [&](const std::string& ref, const std::string& pin, int net, Vec2 pos) -> int {
        Pad p;
        p.ref = ref;
        p.pin = pin;
        p.net = net;
        p.pos = pos;
        p.copper.push_back({0, Shape::circle(pos, 250.0)});
        const int idx = static_cast<int>(b.pads.size());
        b.pads.push_back(p);
        b.nets[static_cast<std::size_t>(net)].pads.push_back(idx);
        return idx;
    };

    Net pwr;
    pwr.name = "+5V";
    pwr.width = wide_power_width_um;
    pwr.clearance = 200.0;
    pwr.via = 0;
    b.nets.push_back(pwr);

    Net clk;
    clk.name = "CLK_MAIN";
    clk.width = 200.0;
    clk.clearance = 200.0;
    clk.via = 0;
    b.nets.push_back(clk);

    Net sig;
    sig.name = "SIG_LOW";
    sig.width = 200.0;
    sig.clearance = 200.0;
    sig.via = 0;
    b.nets.push_back(sig);

    add_pad("U1", "1", 0, {4000, 10000});
    add_pad("U2", "1", 0, {26000, 10000});
    add_pad("U1", "2", 1, {4000, 15000});
    add_pad("U2", "2", 1, {26000, 15000});
    add_pad("U1", "3", 2, {4000, 4000});
    add_pad("U2", "3", 2, {26000, 4000});

    const double half_gap = 0.5 * corridor_gap_um;
    auto add_wall = [&](double y0, double y1) {
        for (int ly = 0; ly < 2; ++ly) {
            Keepout ko;
            ko.kind = Keepout::Kind::All;
            ko.layer = ly;
            ko.shape = Shape::polygon({{14000, y0}, {16000, y0}, {16000, y1}, {14000, y1}});
            b.keepouts.push_back(ko);
        }
    };
    add_wall(6500.0, 10000.0 - half_gap);
    add_wall(10000.0 + half_gap, 13500.0);
    add_wall(5000.0, 6500.0);
    add_wall(13500.0, 14000.0);

    return b;
}

Board make_bottleneck_power_board(double wide_w_um) {
    Board b;
    b.name = "power_fallback_board";
    b.default_width = 200.0;
    b.default_clearance = 200.0;
    b.layers = {{"F.Cu", false}, {"B.Cu", false}};
    b.boundaries = {{{0, 0}, {24000, 0}, {24000, 16000}, {0, 16000}}};

    ViaPadstack vp;
    vp.name = "via_std";
    vp.diameter = 600.0;
    vp.drill = 300.0;
    vp.top = 0;
    vp.bot = 1;
    b.vias.push_back(vp);

    Net pwr;
    pwr.name = "+12V";
    pwr.width = wide_w_um;
    pwr.clearance = 200.0;
    pwr.via = 0;
    b.nets.push_back(pwr);

    auto add_pad = [&](const std::string& ref, const std::string& pin, Vec2 pos) {
        Pad p;
        p.ref = ref;
        p.pin = pin;
        p.net = 0;
        p.pos = pos;
        p.copper.push_back({0, Shape::circle(pos, 250.0)});
        const int idx = static_cast<int>(b.pads.size());
        b.pads.push_back(p);
        b.nets[0].pads.push_back(idx);
    };
    add_pad("U1", "1", {4000, 8000});
    add_pad("U2", "1", {20000, 8000});

    for (int ly = 0; ly < 2; ++ly) {
        Keepout bot;
        bot.kind = Keepout::Kind::All;
        bot.layer = ly;
        bot.shape = Shape::polygon({{11000, 0}, {13000, 0}, {13000, 7500}, {11000, 7500}});
        b.keepouts.push_back(bot);

        Keepout top;
        top.kind = Keepout::Kind::All;
        top.layer = ly;
        top.shape = Shape::polygon({{11000, 8500}, {13000, 8500}, {13000, 16000}, {11000, 16000}});
        b.keepouts.push_back(top);
    }

    return b;
}

std::string make_two_layer_kicad_pcb_text() {
    return R"((kicad_pcb
  (version 20241229)
  (generator "pcbnew")
  (generator_version "10.0")
  (general (thickness 1.6))
  (layers
    (0 "F.Cu" signal)
    (31 "B.Cu" signal)
    (44 "Edge.Cuts" user)
  )
  (net 0 "")
  (net 1 "GND")
  (net 2 "SIG_A")
  (net 3 "+3V3")
  (gr_rect (start 0 0) (end 40 30) (stroke (width 0.1) (type default)) (layer "Edge.Cuts") (uuid "11111111-1111-4111-8111-111111111111"))
  (footprint "Connector_PinHeader:PinHeader_1x02"
    (layer "F.Cu")
    (uuid "22222222-2222-4222-8222-222222222221")
    (at 5 15)
    (property "Reference" "J1" (at 0 -2 0) (layer "F.SilkS"))
    (property "Value" "Conn_01x02" (at 0 2 0) (layer "F.Fab"))
    (pad "1" thru_hole circle (at 0 0) (size 1.6 1.6) (drill 0.8) (layers "*.Cu" "*.Mask") (net 1 "GND"))
    (pad "2" thru_hole circle (at 0 2.54) (size 1.6 1.6) (drill 0.8) (layers "*.Cu" "*.Mask") (net 2 "SIG_A"))
  )
  (footprint "Connector_PinHeader:PinHeader_1x02"
    (layer "F.Cu")
    (uuid "22222222-2222-4222-8222-222222222222")
    (at 35 15)
    (property "Reference" "J2" (at 0 -2 0) (layer "F.SilkS"))
    (property "Value" "Conn_01x02" (at 0 2 0) (layer "F.Fab"))
    (pad "1" thru_hole circle (at 0 0) (size 1.6 1.6) (drill 0.8) (layers "*.Cu" "*.Mask") (net 1 "GND"))
    (pad "2" thru_hole circle (at 0 2.54) (size 1.6 1.6) (drill 0.8) (layers "*.Cu" "*.Mask") (net 2 "SIG_A"))
  )
  (segment (start 5 15) (end 35 15) (width 0.4) (layer "B.Cu") (net 1) (uuid "33333333-3333-4333-8333-333333333330"))
  (segment (start 5 17.54) (end 15 17.54) (width 0.25) (layer "F.Cu") (net 2) (uuid "33333333-3333-4333-8333-333333333331"))
  (segment (start 15 17.54) (end 35 17.54) (width 0.25) (layer "B.Cu") (net 2) (uuid "33333333-3333-4333-8333-333333333332"))
  (via (at 15 17.54) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net 2) (uuid "44444444-4444-4444-8444-444444444440"))
  (segment (start 5 10) (end 35 10) (width 0.5) (layer "B.Cu") (net 3) (uuid "33333333-3333-4333-8333-333333333333"))
  (via (at 7 15) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net 1) (uuid "44444444-4444-4444-8444-444444444441"))
  (via (at 8 15) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net 1) (uuid "44444444-4444-4444-8444-444444444442"))
)
)";
}

}  // namespace

TEST_CASE("Item 115-1: datasheet layout rules with page citations to structured constraints", "[copperhead_parity]") {
    std::vector<DatasheetLayoutRuleInput> rules = {
        {"C1", "Place input decoupling cap C1 within 2.5 mm of U1 pin VIN (p. 18)", "TPS54331.pdf", 0, "10.1"},
        {"R1", "Keep feedback divider R1 away from SW node by at least 6 mm", "TPS54331.pdf", 21, "10.2"},
        {"J1", "Place USB connector J1 on the south edge within 1.5 mm (page 9)", "USB.pdf", 0, "4.1"},
        {"C2", "Keep C2 on the same side as U1 (p. 19)", "TPS54331.pdf", 0, ""},
        {"Y1", "Place crystal Y1 close to U1 within 4000 um", "MCU.pdf", 14, ""},
        {"C3", "Uncited rule within 3 mm of U1 pin VCC", "NO_PAGE.pdf", 0, ""},
        {"R9", "Follow good engineering practice (p. 5)", "GEN.pdf", 5, ""},
    };

    const DatasheetRuleParseReport rep = parse_datasheet_layout_rules(rules, /*require_page_citation=*/true);
    REQUIRE(rep.constraints.size() == 5);
    REQUIRE(rep.uncited_rules.size() == 1);
    REQUIRE(rep.unrecognized_rules.size() == 1);

    CHECK(rep.constraints[0].type == DatasheetConstraintType::AttachToPin);
    CHECK(std::string(datasheet_constraint_label(rep.constraints[0].type)) == "attach_to_pin");
    CHECK(rep.constraints[0].target_ref == "C1");
    CHECK(rep.constraints[0].anchor_ref == "U1");
    CHECK(rep.constraints[0].anchor_pin == "VIN");
    CHECK(rep.constraints[0].distance_mm == Approx(2.5));
    CHECK(rep.constraints[0].page_number == 18);
    CHECK(rep.constraints[0].cited);

    CHECK(rep.constraints[1].type == DatasheetConstraintType::KeepAway);
    CHECK(rep.constraints[1].anchor_ref == "SW");
    CHECK(rep.constraints[1].distance_mm == Approx(6.0));
    CHECK(rep.constraints[1].page_number == 21);

    CHECK(rep.constraints[2].type == DatasheetConstraintType::BoardEdge);
    CHECK(rep.constraints[2].board_edge == "south");
    CHECK(rep.constraints[2].distance_mm == Approx(1.5));
    CHECK(rep.constraints[2].page_number == 9);

    CHECK(rep.constraints[3].type == DatasheetConstraintType::SameSide);
    CHECK(rep.constraints[3].anchor_ref == "U1");
    CHECK(rep.constraints[3].page_number == 19);

    CHECK(rep.constraints[4].type == DatasheetConstraintType::MaxDistance);
    CHECK(rep.constraints[4].distance_mm == Approx(4.0));
    CHECK(rep.constraints[4].page_number == 14);

    FloorplanSpec fp;
    apply_datasheet_constraints_to_floorplan(rep.constraints, fp);
    REQUIRE(fp.part_rules.size() == 3);
    REQUIRE(fp.keep_away.size() == 1);
    CHECK(fp.part_rules[0].attach_to_part == "U1");
    CHECK(fp.part_rules[0].attach_to_pin == "VIN");
    CHECK(fp.part_rules[0].source_page == 18);
    CHECK(fp.keep_away[0].min_distance_um == Approx(6000.0));

    // Verify PartThermalElectricalRecord layout_rules cache round-trip and extraction.
    PartThermalElectricalRecord rec;
    rec.key.mpn = "TPS54331DR";
    rec.key.manufacturer = "TI";
    rec.role = PartRole::SwitchingRegulator;
    rec.provenance.provider = "ti";
    rec.provenance.datasheet_ref = "SLVS839D";
    rec.provenance.read_method = "structured_field";
    rec.layout_rules.push_back({"Place C1 within 3 mm of U1.VIN", 18, "10.1"});

    const DatasheetRuleParseReport rec_rep = parse_part_record_layout_rules("C1", rec, true);
    REQUIRE(rec_rep.constraints.size() == 1);
    CHECK(rec_rep.constraints[0].anchor_pin == "VIN");
    CHECK(rec_rep.constraints[0].page_number == 18);

    const std::filesystem::path tmp_cache =
        std::filesystem::temp_directory_path() / "kr_item115_part_cache.json";
    PartDataCache cache;
    std::string err;
    REQUIRE(cache.put(rec, false, &err));
    REQUIRE(cache.save_to_file(tmp_cache.string(), &err));

    PartDataCache reloaded;
    REQUIRE(reloaded.load_from_file(tmp_cache.string(), &err));
    const auto found = reloaded.get(rec.key);
    REQUIRE(found.has_value());
    REQUIRE(found->layout_rules.size() == 1);
    CHECK(found->layout_rules[0].page_number == 18);
    CHECK(found->layout_rules[0].section_ref == "10.1");
    std::filesystem::remove(tmp_cache);
}

TEST_CASE("Item 115-2: utilization gate, per-part floorplan keys, and tiered candidate ranking", "[copperhead_parity]") {
    PlacerBoard board;
    board.name = "util_board";
    // 10 mm x 10 mm = 100 mm^2 board
    board.outline_um = {{0, 0}, {10000, 0}, {10000, 10000}, {0, 10000}};

    auto make_part = [](const std::string& ref, double w_mm, double h_mm, Vec2 pos_mm, PlacerSide side) {
        PlacerPart p;
        p.ref = ref;
        p.side = side;
        p.pos_um = {pos_mm.x * 1000.0, pos_mm.y * 1000.0};
        p.local_courtyard_um = {-500.0 * w_mm, -500.0 * h_mm, 500.0 * w_mm, 500.0 * h_mm};
        return p;
    };

    // 40 mm^2 on front -> 40% Ok
    board.parts.push_back(make_part("U1", 8.0, 5.0, {5.0, 5.0}, PlacerSide::Front));
    board.parts.back().pins.push_back({"VIN", "+5V", {1000.0, 0.0}, 200.0, false});
    {
        const BoardUtilizationGateReport r_ok = evaluate_board_utilization_gate(board);
        CHECK(r_ok.overall_status == BoardUtilizationStatus::Ok);
        CHECK(std::string(board_utilization_status_label(r_ok.overall_status)) == "ok");
        CHECK(!r_ok.refused);
        CHECK(r_ok.front.utilization_ratio == Approx(0.40));
    }

    // Add 25 mm^2 on front -> 65% Warn (>= 62%)
    board.parts.push_back(make_part("U2", 5.0, 5.0, {2.0, 2.0}, PlacerSide::Front));
    {
        const BoardUtilizationGateReport r_warn = evaluate_board_utilization_gate(board);
        CHECK(r_warn.overall_status == BoardUtilizationStatus::Warn);
        CHECK(!r_warn.refused);
        CHECK(r_warn.front.finding_code == "placement.utilization_warn");

        PlacerOptions popt;
        popt.enable_utilization_gate = true;
        FloorplanSpec empty_fp;
        const FloorplanFeasibilityResult feas = check_floorplan_feasibility(board, empty_fp, popt);
        CHECK(feas.ok);
        REQUIRE(!feas.diagnostics.empty());
        CHECK(feas.diagnostics.back().code == "placement.utilization_warn");
        CHECK(!feas.diagnostics.back().fatal);
    }

    // Add 32 mm^2 on front -> 97% Refuse (>= 95%)
    board.parts.push_back(make_part("U3", 8.0, 4.0, {8.0, 8.0}, PlacerSide::Front));
    {
        const BoardUtilizationGateReport r_ref = evaluate_board_utilization_gate(board);
        CHECK(r_ref.overall_status == BoardUtilizationStatus::Refuse);
        CHECK(r_ref.refused);
        CHECK(r_ref.front.finding_code == "placement.utilization_refuse");

        PlacerOptions popt;
        popt.enable_utilization_gate = true;
        FloorplanSpec empty_fp;
        const FloorplanFeasibilityResult feas = check_floorplan_feasibility(board, empty_fp, popt);
        CHECK(!feas.ok);
        REQUIRE(!feas.diagnostics.empty());
        CHECK(feas.diagnostics.back().code == "placement.utilization_refuse");
        CHECK(feas.diagnostics.back().fatal);
    }

    // Per-part floorplan keys JSON parsing + rule evaluation.
    const std::string fp_json = R"({
      "schema_version": 1,
      "part_rules": [
        {"ref": "U1", "fixed_point_mm": [5.0, 5.0]},
        {"ref": "J1", "board_edge": "west", "edge_margin_mm": 1.5},
        {"ref": "C1", "attach_to_pin": "U1.VIN", "max_distance_mm": 2.0}
      ]
    })";
    FloorplanSpec parsed_fp;
    std::string perr;
    REQUIRE(parse_floorplan_json(fp_json, parsed_fp, &perr));
    REQUIRE(parsed_fp.part_rules.size() == 3);
    CHECK(parsed_fp.part_rules[2].attach_to_part == "U1");
    CHECK(parsed_fp.part_rules[2].attach_to_pin == "VIN");

    PlacerBoard rule_board;
    rule_board.name = "part_rules_board";
    rule_board.outline_um = {{0, 0}, {30000, 0}, {30000, 20000}, {0, 20000}};
    rule_board.parts.push_back(make_part("U1", 2.0, 2.0, {5.0, 5.0}, PlacerSide::Front));
    rule_board.parts.back().pins.push_back({"VIN", "+5V", {1000.0, 0.0}, 200.0, false});
    rule_board.parts.push_back(make_part("J1", 2.0, 2.0, {1.2, 10.0}, PlacerSide::Front));
    rule_board.parts.push_back(make_part("C1", 1.0, 1.0, {7.2, 5.0}, PlacerSide::Front));

    const PartFloorplanCheckReport pass_chk = evaluate_part_floorplan_rules(rule_board, parsed_fp);
    CHECK(pass_chk.ok);
    CHECK(pass_chk.rules_checked == 3);
    CHECK(pass_chk.findings.empty());

    // The second pad is nearer. Its net also matches the pin selector.
    auto multi = rule_board;
    multi.parts[0].pins.insert(multi.parts[0].pins.begin(), {"1", "vin", {-1000.0, 0.0}, 200.0, false});
    const auto near_pad = evaluate_part_floorplan_rules(multi, parsed_fp);
    CHECK(near_pad.ok);
    REQUIRE_FALSE(near_pad.measurements.empty());
    CHECK(near_pad.measurements.back().measured_mm == Approx(1.2));
    multi.parts[2].pos_um.x = 9000;
    const auto too_far = evaluate_part_floorplan_rules(multi, parsed_fp);
    REQUIRE(too_far.findings.size() == 1);
    CHECK(too_far.findings.front().measured_mm == Approx(3.0));
    CHECK(too_far.measurements.back().measured_mm == too_far.findings.front().measured_mm);

    // Move C1 far away and J1 to center -> both should fail.
    rule_board.parts[1].pos_um = {15000.0, 10000.0};
    rule_board.parts[2].pos_um = {25000.0, 18000.0};
    const PartFloorplanCheckReport fail_chk = evaluate_part_floorplan_rules(rule_board, parsed_fp);
    CHECK(!fail_chk.ok);
    CHECK(fail_chk.findings.size() == 2);
    CHECK(fail_chk.findings[0].code == "placement.part_rule_violation");

    // Tiered candidate ranking with 10% loop-area band and 5% wirelength band.
    std::vector<PlacementCandidateMetrics> cands = {
        {"cand_infeasible", 2, 5.0, 80.0, 0.1, 10000.0},
        {"cand_tight_loop_bad_sec", 0, 10.0, 100.0, 9.0, 12000.0},
        {"cand_within_both_bands_best_sec", 0, 10.8, 104.0, 1.5, 11000.0},
        {"cand_within_loop_exceed_wl", 0, 10.5, 120.0, 0.5, 10500.0},
        {"cand_outside_loop", 0, 15.0, 95.0, 0.1, 10200.0},
    };
    const auto ranked = rank_placement_candidates_tiered(cands);
    REQUIRE(ranked.size() == 5);
    CHECK(ranked[0].candidate_id == "cand_within_both_bands_best_sec");
    CHECK(ranked[0].tier == 0);
    CHECK(ranked[0].within_loop_area_band);
    CHECK(ranked[0].within_wirelength_band);
    CHECK(!ranked[0].reasons.empty());
    CHECK(ranked[1].candidate_id == "cand_tight_loop_bad_sec");
    CHECK(ranked[2].candidate_id == "cand_within_loop_exceed_wl");
    CHECK(ranked[2].tier == 1);
    CHECK(ranked[3].candidate_id == "cand_outside_loop");
    CHECK(ranked[3].tier == 2);
    CHECK(ranked[4].candidate_id == "cand_infeasible");
    CHECK(ranked[4].tier == 3);
}

TEST_CASE("Item 115-3: compete partition sources (intent, sheet, nearest_anchor, louvain)", "[copperhead_parity]") {
    InferBoard b;
    b.board_name = "mixed_signal_compete";

    auto add_part = [&](const std::string& ref, const std::string& val, const std::string& sheet, int pads) {
        InferPart p;
        p.refdes = ref;
        p.value = val;
        p.sheet_name = sheet;
        p.pad_count = pads;
        b.parts.push_back(p);
    };

    // Two clean functional clusters (power cluster: U1, L1, R1; analog cluster: U2, R2, R3).
    // Give them BAD/scrambled sheet names so Sheet purity is low while NearestAnchor/Louvain are high!
    add_part("U1", "TPS54331 buck", "SheetA", 8);
    add_part("L1", "4.7uH", "SheetB", 2);
    add_part("R1", "10k", "SheetB", 2);
    add_part("U2", "OPA2333 opamp", "SheetA", 8);
    add_part("R2", "1k", "SheetB", 2);
    add_part("R3", "1k", "SheetA", 2);

    // Deliberately bad intent block putting all parts in one mixed bucket.
    InferFloorplanBlockHint bad_blk;
    bad_blk.block_name = "everything";
    bad_blk.domain_label = "mixed";
    bad_blk.member_refs = {"U1", "L1", "R1", "U2", "R2", "R3"};
    b.floorplan.blocks.push_back(bad_blk);

    auto add_net = [&](const std::string& name, std::vector<std::size_t> parts) {
        InferNet n;
        n.name = name;
        n.part_indices = std::move(parts);
        n.pad_count = static_cast<int>(n.part_indices.size());
        b.nets.push_back(n);
    };
    add_net("SW_NODE", {0, 1});
    add_net("FB_NODE", {0, 2});
    add_net("PWR_AUX", {1, 2});
    add_net("AIN_P", {3, 4});
    add_net("AIN_N", {3, 5});
    add_net("A_BIAS", {4, 5});

    RegionInferOptions opts;
    opts.compete_partition_sources = true;
    const PartitionCompetitionReport comp = compete_region_partitions(b, opts);
    REQUIRE(comp.candidates.size() == 4);
    CHECK(std::string(partition_source_label(comp.candidates[0].source)) == "intent");
    CHECK(std::string(partition_source_label(comp.candidates[1].source)) == "sheet");
    CHECK(std::string(partition_source_label(comp.candidates[2].source)) == "nearest_anchor");
    CHECK(std::string(partition_source_label(comp.candidates[3].source)) == "louvain");

    // Netlist-based variant (nearest_anchor or louvain) must beat scrambled sheet and 1-bucket intent!
    CHECK((comp.winning_source == PartitionSourceKind::NearestAnchor ||
           comp.winning_source == PartitionSourceKind::Louvain));
    CHECK(comp.winning_score > comp.candidates[0].composite_purity_score);
    CHECK(comp.winning_score > comp.candidates[1].composite_purity_score);

    const RegionInferReport rep = discover_functional_regions(b, opts);
    CHECK(!rep.winning_partition_source.empty());
    CHECK(rep.partition_competition.size() == 4);
    const std::string js = rep.to_json();
    CHECK(js.find("\"winning_partition_source\"") != std::string::npos);
    CHECK(js.find("\"partition_competition\"") != std::string::npos);
}

TEST_CASE("Item 115-4 & 115-6: PCBWorld score, dual DRC counts, provenance, and fab profile layer gate", "[copperhead_parity]") {
    // PCBWorld routability monotonicity.
    const PcbWorldScoreResult clean = compute_pcbworld_routability({10, 10, 0, 6, 100.0, 100.0});
    const PcbWorldScoreResult with_drc = compute_pcbworld_routability({10, 10, 1, 6, 100.0, 100.0});
    const PcbWorldScoreResult partial = compute_pcbworld_routability({10, 5, 0, 5, 100.0, 100.0});
    CHECK(clean.routability_score == Approx(100.0));
    CHECK(with_drc.routability_score == Approx(50.0));
    CHECK(partial.routability_score == Approx(50.0));
    CHECK(clean.routability_score > with_drc.routability_score);

    // Provenance completeness check.
    ReportProvenance prov;
    CHECK(!has_complete_provenance(prov));
    prov.benchmark_version = "hyperroute-bench-v1";
    prov.fab_profile = "jlcpcb_4l_standard";
    prov.checker_versions["hyperroute"] = "0.1.0";
    prov.budget = "expansions=150000";
    CHECK(has_complete_provenance(prov));

    // Fab profile selection from copper layer count and mismatch refusal.
    const FabProfileSelectionResult auto2 = select_fab_profile_for_layers(2);
    REQUIRE(auto2.ok);
    CHECK(auto2.profile.name == "jlcpcb_2l_standard");

    const FabProfileSelectionResult auto4 = select_fab_profile_for_layers(4);
    REQUIRE(auto4.ok);
    CHECK(auto4.profile.name == "jlcpcb_4l_standard");

    const FabProfileSelectionResult mismatch = select_fab_profile_for_layers(2, "jlcpcb_4l_standard");
    CHECK(!mismatch.ok);
    CHECK(mismatch.code == "dru.fab_profile_layer_mismatch");

    const FabProfileSelectionResult unknown = select_fab_profile_for_layers(2, "no_such_fab");
    CHECK(!unknown.ok);
    CHECK(unknown.code == "dru.fab_profile_unknown");

    const FabProfileSelectionResult unsupported = select_fab_profile_for_layers(3);
    CHECK(!unsupported.ok);
    CHECK(unsupported.code == "dru.fab_profile_unsupported_layers");

    // Critical vs advisory split + raw vs unique affected object DRC count modes.
    std::vector<DrcFindingRecord> findings = {
        {"clearance", "pad_A", "pad_B", "N1", "N2", "clearance hit 1"},
        {"clearance", "pad_B", "pad_A", "N2", "N1", "duplicate pair hit"},
        {"silk_over_copper", "silk_1", "pad_A", "", "N1", "advisory silk"},
        {"custom_unknown_drc_rule", "seg_1", "seg_2", "N3", "N4", "fail-closed critical"},
    };
    const DrcCountSummary dsum =
        classify_drc_findings_by_profile(auto2.profile, findings, DrcCountMode::UniqueAffectedObjects);
    CHECK(std::string(drc_count_mode_label(dsum.active_mode)) == "unique_affected_objects");
    CHECK(dsum.raw_total == 4);
    CHECK(dsum.unique_total == 3);
    CHECK(dsum.critical_raw == 3);
    CHECK(dsum.critical_unique == 2);
    CHECK(dsum.advisory_raw == 1);
    CHECK(dsum.advisory_unique == 1);
}

TEST_CASE("Item 115-5: fast critical-nets-only routing probe and compactness score", "[copperhead_parity]") {
    const CompactnessScoreResult comp = compute_compactness_score({50.0, 40.0, 1.6, 12, 4});
    CHECK(comp.bounding_volume_mm3 == Approx(3200.0));
    CHECK(comp.via_term == Approx(600.0));
    CHECK(comp.layer_term == Approx(20000.0));
    CHECK(comp.total_score == Approx(23800.0));

    const Board cand_a = make_simple_two_layer_board(250.0, 1400.0);
    Board cand_b = cand_a;
    cand_b.boundaries = {{{0, 0}, {50000, 0}, {50000, 40000}, {0, 40000}}};

    const auto auto_crit = select_critical_probe_nets(cand_a, 2);
    REQUIRE(auto_crit.size() == 2);
    CHECK(auto_crit[0] == "CLK_MAIN");

    CriticalNetProbeOptions popt;
    popt.critical_net_names = {"CLK_MAIN"};
    popt.max_iterations = 6;
    popt.max_expansions = 100000;

    const auto screened = screen_placement_candidates_with_probe({{"big", cand_b}, {"compact", cand_a}}, popt);
    REQUIRE(screened.size() == 2);
    CHECK(screened[0].passed_screen);
    CHECK(screened[0].drc_violations == 0);
    CHECK(screened[0].critical_routed == screened[0].critical_connections);
    CHECK(screened[0].candidate_id == "compact");
    CHECK(screened[0].compactness.total_score < screened[1].compactness.total_score);
}

TEST_CASE("Item 115-7: auto ground stitching pitch (2-5 mm) avoiding foreign pours", "[copperhead_parity]") {
    CHECK(compute_auto_stitch_pitch_mm(20.0, 20.0) == Approx(2.0));
    CHECK(compute_auto_stitch_pitch_mm(100.0, 60.0) == Approx(3.5));
    CHECK(compute_auto_stitch_pitch_mm(200.0, 100.0) == Approx(5.0));

    Board b;
    b.name = "stitch_foreign_pour_board";
    b.default_width = 200.0;
    b.default_clearance = 200.0;
    b.layers = {{"F.Cu", false}, {"In1.Cu", true}, {"In2.Cu", true}, {"B.Cu", false}};
    b.boundaries = {{{0, 0}, {20000, 0}, {20000, 20000}, {0, 20000}}};
    ViaPadstack vp;
    vp.name = "via_std";
    vp.diameter = 600.0;
    vp.drill = 300.0;
    vp.top = 0;
    vp.bot = 3;
    b.vias.push_back(vp);

    Net gnd;
    gnd.name = "GND";
    gnd.width = 200.0;
    gnd.clearance = 200.0;
    gnd.via = 0;
    b.nets.push_back(gnd);
    Net p3v3;
    p3v3.name = "+3V3";
    p3v3.width = 200.0;
    p3v3.clearance = 200.0;
    p3v3.via = 0;
    b.nets.push_back(p3v3);

    // Whole-board GND planes on In1.Cu and B.Cu.
    Plane g1;
    g1.net = 0;
    g1.layer = 1;
    g1.outline = {{500, 500}, {19500, 500}, {19500, 19500}, {500, 19500}};
    b.planes.push_back(g1);
    Plane g2 = g1;
    g2.layer = 3;
    b.planes.push_back(g2);

    // Foreign +3V3 pour covering the right half (x in [10000, 19000]) on In2.Cu.
    Plane foreign;
    foreign.net = 1;
    foreign.layer = 2;
    foreign.outline = {{10000, 1000}, {19000, 1000}, {19000, 19000}, {10000, 19000}};
    b.planes.push_back(foreign);

    const AutoStitchPlanReport plan = plan_auto_ground_stitch_vias(b, 0, nullptr, 200.0, 300.0);
    CHECK(plan.pitch_mm == Approx(2.0));
    CHECK(!plan.via_positions_um.empty());
    CHECK(plan.skipped_foreign_pour > 0);
    for (const Vec2& pt : plan.via_positions_um) {
        CHECK(!point_inside_foreign_pour(b, 0, pt, 500.0, nullptr));
        CHECK(pt.x < 10000.0 - 490.0);
    }
}

TEST_CASE("Item 115-8 & 115-9: 2-layer return-path metrics and board SHA-256 digests in verdicts", "[copperhead_parity]") {
    const std::string pcb_text = make_two_layer_kicad_pcb_text();
    const KiCadPcb pcb = read_kicad_pcb(pcb_text);

    // 2-layer return-path audit.
    const TwoLayerReturnPathMetrics tlrp = audit_two_layer_return_path(pcb);
    REQUIRE(tlrp.applicable);
    CHECK(tlrp.bottom_layer_signal_length_mm == Approx(20.0));
    CHECK(tlrp.total_signal_length_mm == Approx(30.0));
    CHECK(tlrp.bottom_signal_ratio == Approx(20.0 / 30.0));
    CHECK(tlrp.bottom_signal_segment_count == 1);
    CHECK(tlrp.total_connectors == 2);
    CHECK(tlrp.connectors_with_stitching == 1);
    CHECK(tlrp.connectors_missing_stitching == 1);
    REQUIRE(tlrp.connectors.size() == 2);
    CHECK(tlrp.connectors[0].ref == "J1");
    CHECK(tlrp.connectors[0].stitching_vias_within_radius == 2);
    CHECK(tlrp.connectors[0].meets_minimum);
    CHECK(tlrp.connectors[1].ref == "J2");
    CHECK(tlrp.connectors[1].stitching_vias_within_radius == 0);
    CHECK(!tlrp.connectors[1].meets_minimum);

    // Verify BoardAuditReport JSON includes two_layer_return_path.
    BoardAuditOptions ba_opt;
    const BoardAuditReport ba_rep = audit_board(pcb, nullptr, ba_opt);
    REQUIRE(ba_rep.si.two_layer_return_path.has_value());
    const std::string ba_json = format_board_audit_json(ba_rep);
    CHECK(ba_json.find("\"two_layer_return_path\"") != std::string::npos);

    // Verify UnifiedAuditResult includes input/output SHA-256, provenance, and DRC counts.
    UnifiedAuditOptions ua_opt;
    ua_opt.board_name = "two_layer_test";
    ua_opt.input_board_bytes = pcb_text;
    const UnifiedAuditResult ua_res = run_unified_board_audit(pcb, nullptr, ua_opt);
    CHECK(ua_res.input_board_sha256.size() == 64);
    CHECK(ua_res.output_board_sha256 == ua_res.input_board_sha256);
    CHECK(ua_res.fab_profile == "jlcpcb_2l_standard");
    const std::string ua_json = format_unified_audit_json(ua_res);
    CHECK(ua_json.find("\"input_board_sha256\": \"" + ua_res.input_board_sha256 + "\"") != std::string::npos);
    CHECK(ua_json.find("\"output_board_sha256\": \"" + ua_res.output_board_sha256 + "\"") != std::string::npos);
    CHECK(ua_json.find("\"report_meta\"") != std::string::npos);
    CHECK(ua_json.find("\"drc_counts\"") != std::string::npos);

    // Detect board modification via digest check.
    const BoardIntegrityCheckResult ok_chk = verify_board_digest_match(ua_res.output_board_sha256, pcb_text);
    CHECK(ok_chk.matches);
    const BoardIntegrityCheckResult mod_chk =
        verify_board_digest_match(ua_res.output_board_sha256, pcb_text + "\n; modified");
    CHECK(!mod_chk.matches);
    CHECK(mod_chk.code == "verdict.board_digest_mismatch");

    // Verify RoutingPlanRunner report includes input/output SHA-256 and provenance.
    const Board route_brd = make_simple_two_layer_board(250.0, 1400.0);
    RoutingPlan plan;
    plan.name = "parity_plan";
    PlanStage st;
    st.id = "route_all";
    st.kind = PlanStageKind::Route;
    plan.stages.push_back(st);

    RoutingPlanRunnerOptions rpopts;
    rpopts.input_board_bytes = "synthetic-dsn-bytes-v1";
    rpopts.fab_profile = "jlcpcb_2l_standard";
    const PlanExecutionReport prep = RoutingPlanRunner(rpopts).run(route_brd, plan);
    CHECK(prep.input_board_sha256 == compute_board_digest_sha256("synthetic-dsn-bytes-v1"));
    CHECK(prep.output_board_sha256.size() == 64);
    const std::string pjson = format_plan_report_json(prep, /*include_timing=*/false);
    CHECK(pjson.find("\"input_board_sha256\"") != std::string::npos);
    CHECK(pjson.find("\"output_board_sha256\"") != std::string::npos);
    CHECK(pjson.find("\"provenance\"") != std::string::npos);
    CHECK(prep.fab_profile == "jlcpcb_2l_standard");
    CHECK(pjson.find("\"fab_profile_version\": \"2026-12-26.1\"") != std::string::npos);
    rpopts.fab_profile.clear();
    CHECK(RoutingPlanRunner(rpopts).run(route_brd, plan).fab_profile == "jlcpcb_2l_standard");
    CHECK(default_fab_capability_profile(0).id == "jlcpcb_2l_standard");  // no layer list
    CHECK(default_fab_capability_profile(8).id == "2026-standard-multilayer");
    CHECK(default_fab_capability_profile(8).min_track_width_um == 90);
    CHECK(default_fab_capability_profile(8).min_copper_spacing_um == 90);
    CHECK(default_fab_capability_profile(10).id == "2026-standard-multilayer");
}

TEST_CASE("Item 115-10: wide power-net fallback retry, 1t == 4t determinism, and CLI fab-profile gate", "[copperhead_parity]") {
    // 1. Bottleneck board: 1200 um wide +12V loses connection; fallback to 200 um recovers 1/1 cleanly.
    const Board tight = make_bottleneck_power_board(1200.0);
    RouterOptions wide_only;
    wide_only.threads = 1;
    wide_only.power_width_fallback = false;
    const RouteResult wide_res = route_board(tight, wide_only);
    REQUIRE(wide_res.nets[0].connections == 1);
    CHECK(wide_res.nets[0].connections_routed == 0);

    RouterOptions fb_1t = wide_only;
    fb_1t.power_width_fallback = true;
    const RouteResult fb_res_1t = route_board(tight, fb_1t);
    CHECK(fb_res_1t.power_width_fallback.enabled);
    CHECK(fb_res_1t.power_width_fallback.nets_tried == 1);
    CHECK(fb_res_1t.power_width_fallback.nets_left_narrow == 1);
    CHECK(fb_res_1t.power_width_fallback.connections_recovered == 1);
    REQUIRE(fb_res_1t.power_width_fallback.narrow_nets.size() == 1);
    CHECK(fb_res_1t.power_width_fallback.narrow_nets[0] == "+12V");
    CHECK(fb_res_1t.nets[0].connections_routed == 1);
    CHECK(krtest::copper_connected(tight, fb_res_1t, 0));

    // Verify 1t == 4t exact determinism under --power-width-fallback!
    RouterOptions fb_4t = fb_1t;
    fb_4t.threads = 4;
    const RouteResult fb_res_4t = route_board(tight, fb_4t);
    std::ostringstream s1, s4;
    write_ses(s1, tight, fb_res_1t, "fb", "fb.dsn");
    write_ses(s4, tight, fb_res_4t, "fb", "fb.dsn");
    CHECK(s1.str() == s4.str());

    // 2. CLI check: --fab-profile mismatch on a 2-layer board must refuse cleanly.
    const std::filesystem::path tmp_pcb =
        std::filesystem::temp_directory_path() / "kr_item115_cli_2l.kicad_pcb";
    {
        std::ofstream ofs(tmp_pcb, std::ios::binary);
        ofs << make_two_layer_kicad_pcb_text();
    }
    {
        std::ostringstream out, err;
        const int rc = run_cli(
            {"--pcb-in", tmp_pcb.string(), "--audit-board", "--fab-profile", "jlcpcb_4l_standard"},
            out, err);
        CHECK(rc == kExitError);
        CHECK(err.str().find("4 copper layers") != std::string::npos);
    }
    {
        std::ostringstream out, err;
        const int rc = run_cli(
            {"--pcb-in", tmp_pcb.string(), "--audit-board", "--fab-profile", "jlcpcb_2l_standard"},
            out, err);
        CHECK(rc == kExitOk);
    }
    {
        std::ostringstream out, err;
        const int rc = run_cli(
            {"--pcb-in", tmp_pcb.string(), "--audit-board", "--fab-profile", "2026-standard-2layer"},
            out, err);
        CHECK(rc == kExitOk);
    }
    std::filesystem::remove(tmp_pcb);
}

TEST_CASE("Item 115 edge cases, error paths, and branch coverage", "[copperhead_parity]") {
    // 1. Datasheet label helpers, units (cm/mil), all edge directions, empty target_ref, inductor keep-away.
    CHECK(std::string(datasheet_constraint_label(DatasheetConstraintType::KeepAway)) == "keep_away");
    CHECK(std::string(datasheet_constraint_label(DatasheetConstraintType::BoardEdge)) == "board_edge");
    CHECK(std::string(datasheet_constraint_label(DatasheetConstraintType::MaxDistance)) == "max_distance");
    CHECK(std::string(datasheet_constraint_label(DatasheetConstraintType::SameSide)) == "same_side");
    CHECK(std::string(board_utilization_status_label(BoardUtilizationStatus::Warn)) == "warn");
    CHECK(std::string(board_utilization_status_label(BoardUtilizationStatus::Refuse)) == "refuse");
    CHECK(std::string(drc_count_mode_label(DrcCountMode::RawViolations)) == "raw_violations");

    std::vector<DatasheetLayoutRuleInput> edge_rules = {
        {"", "Place J1 on north edge within 0.2 cm (p. 3)", "DS.pdf", 0, ""},
        {"J2", "Place J2 on east edge within 50 mils (p. 4)", "DS.pdf", 0, ""},
        {"J3", "Place J3 on west edge (p. 5)", "DS.pdf", 0, ""},
        {"J4", "Place J4 at the board edge (p. 6)", "DS.pdf", 0, ""},
        {"R2", "Isolate R2 from inductor by 4 mm (p. 7)", "DS.pdf", 0, ""},
        {"R3", "Keep R3 away from U1 by 5 mm (p. 8)", "DS.pdf", 0, ""},
        {"", "Place C5 within 2 mm of U1.VDD (p. 9)", "DS.pdf", 0, ""},
    };
    const DatasheetRuleParseReport erep = parse_datasheet_layout_rules(edge_rules, true);
    REQUIRE(erep.constraints.size() == 7);
    CHECK(erep.constraints[0].board_edge == "north");
    CHECK(erep.constraints[0].distance_mm == Approx(2.0));
    CHECK(erep.constraints[1].board_edge == "east");
    CHECK(erep.constraints[1].distance_mm == Approx(1.27));
    CHECK(erep.constraints[2].board_edge == "west");
    CHECK(erep.constraints[3].board_edge == "any");
    CHECK(erep.constraints[4].anchor_ref == "INDUCTOR");
    CHECK(erep.constraints[5].anchor_ref == "U1");
    CHECK(erep.constraints[6].target_ref == "C5");

    // 2. Utilization gate with cutout and invalid zero-area outline.
    {
        PlacerBoard cut_brd;
        cut_brd.name = "cutout_board";
        cut_brd.outline_um = {{0, 0}, {10000, 0}, {10000, 10000}, {0, 10000}};
        cut_brd.cutouts_um.push_back({{0, 0}, {5000, 0}, {5000, 10000}, {0, 10000}});
        PlacerPart p;
        p.ref = "U1";
        p.side = PlacerSide::Back;
        p.local_courtyard_um = {-3000, -3000, 3000, 3000};  // 36 mm^2 on 50 mm^2 net area = 72%
        cut_brd.parts.push_back(p);
        const BoardUtilizationGateReport r_cut = evaluate_board_utilization_gate(cut_brd);
        CHECK(r_cut.back.status == BoardUtilizationStatus::Warn);
        CHECK(r_cut.overall_status == BoardUtilizationStatus::Warn);

        PlacerBoard empty_brd;
        empty_brd.name = "empty_outline";
        empty_brd.parts.push_back(p);
        const BoardUtilizationGateReport r_zero = evaluate_board_utilization_gate(empty_brd);
        CHECK(r_zero.refused);
        CHECK(r_zero.front.finding_code == "placement.utilization_refuse");
    }

    // 3. Part floorplan error paths: missing part, fixed_point mismatch, north/east/south edges, missing anchor/pin, pin distance.
    {
        PlacerBoard b;
        b.name = "rule_err_board";
        b.outline_um = {{0, 0}, {20000, 0}, {20000, 20000}, {0, 20000}};
        PlacerPart u1;
        u1.ref = "U1";
        u1.pos_um = {10000, 10000};
        u1.local_courtyard_um = {-1000, -1000, 1000, 1000};
        u1.pins.push_back({"1", "VIN", {500, 0}, 200, false});
        b.parts.push_back(u1);
        PlacerPart c1;
        c1.ref = "C1";
        c1.pos_um = {12000, 10000};
        c1.local_courtyard_um = {-500, -500, 500, 500};
        c1.pins.push_back({"1", "VIN", {-400, 0}, 150, false});
        b.parts.push_back(c1);

        FloorplanSpec sp;
        sp.part_rules.push_back({"MISSING", std::nullopt, "", 2.0, "", "", 0.0, 0, {}});
        sp.part_rules.push_back({"U1", Vec2{1000, 1000}, "east", 1.0, "", "", 0.0, 0, {}});
        sp.part_rules.push_back({"U1", std::nullopt, "north", 1.0, "", "", 0.0, 0, {}});
        sp.part_rules.push_back({"U1", std::nullopt, "south", 1.0, "", "", 0.0, 0, {}});
        sp.part_rules.push_back({"C1", std::nullopt, "", 2.0, "NO_PART", "1", 3.0, 0, {}});
        sp.part_rules.push_back({"C1", std::nullopt, "", 2.0, "U1", "NO_PIN", 3.0, 0, {}});
        sp.part_rules.push_back({"C1", std::nullopt, "", 2.0, "U1", "VIN", 2.0, 0, {}});

        const PartFloorplanCheckReport chk = evaluate_part_floorplan_rules(b, sp);
        CHECK(!chk.ok);
        CHECK(chk.findings.size() >= 6);
    }

    // 4. Tiered ranking tie-breakers: compactness_score, tier 1 wirelength, tier 2 loop area, tier 3 hard violations, ID tie-break.
    {
        std::vector<PlacementCandidateMetrics> tie_cands = {
            {"t0_b", 0, 10.0, 100.0, 1.0, 12000.0},
            {"t0_a", 0, 10.0, 100.0, 1.0, 11000.0},
            {"t1_b", 0, 10.2, 130.0, 1.0, std::nullopt},
            {"t1_a", 0, 10.2, 120.0, 1.0, std::nullopt},
            {"t2_b", 0, 20.0, 100.0, 1.0, std::nullopt},
            {"t2_a", 0, 16.0, 100.0, 1.0, std::nullopt},
            {"t3_b", 3, 5.0, 50.0, 1.0, std::nullopt},
            {"t3_a", 1, 5.0, 50.0, 1.0, std::nullopt},
        };
        const auto r = rank_placement_candidates_tiered(tie_cands);
        REQUIRE(r.size() == 8);
        CHECK(r[0].candidate_id == "t0_a");
        CHECK(r[1].candidate_id == "t0_b");
        CHECK(r[2].candidate_id == "t1_a");
        CHECK(r[3].candidate_id == "t1_b");
        CHECK(r[4].candidate_id == "t2_a");
        CHECK(r[5].candidate_id == "t2_b");
        CHECK(r[6].candidate_id == "t3_a");
        CHECK(r[7].candidate_id == "t3_b");
    }

    // 5. Partition competition with unavailable intent, sheet, and nearest_anchor (passive-only board).
    {
        InferBoard pb;
        pb.board_name = "passives_only";
        InferPart r1; r1.refdes = "R1"; r1.value = "10k"; r1.pad_count = 2; pb.parts.push_back(r1);
        InferPart r2; r2.refdes = "R2"; r2.value = "10k"; r2.pad_count = 2; pb.parts.push_back(r2);
        InferPart h1; h1.refdes = "MH1"; h1.value = "Hole"; h1.pad_count = 1; pb.parts.push_back(h1);
        InferNet n1; n1.name = "SIG1"; n1.part_indices = {0, 1}; n1.pad_count = 2; pb.nets.push_back(n1);
        const PartitionCompetitionReport comp = compete_region_partitions(pb);
        REQUIRE(comp.candidates.size() == 4);
        CHECK(!comp.candidates[0].available);
        CHECK(!comp.candidates[1].available);
        CHECK(!comp.candidates[2].available);
        CHECK(comp.candidates[3].available);
        CHECK(comp.winning_source == PartitionSourceKind::Louvain);
    }

    // 6. Auto-select the 6L profile, select the 8L HDI profile by name only, and verify dated Item 190 profiles.
    CHECK(select_fab_profile_for_layers(6).profile.name == "jlcpcb_6l_standard");
    CHECK(select_fab_profile_for_layers(8).code == "dru.fab_profile_unsupported_layers");
    CHECK(select_fab_profile_for_layers(8, "jlcpcb_8l_hdi").profile.name == "jlcpcb_8l_hdi");
    CHECK(select_fab_profile_for_layers(2, "2026-standard-2layer").ok);
    CHECK(select_fab_profile_for_layers(4, "2026-standard-2layer").code == "dru.fab_profile_layer_mismatch");
    CHECK(select_fab_profile_for_layers(4, "2026-standard-multilayer").ok);
    CHECK(select_fab_profile_for_layers(2, "2026-standard-multilayer").code == "dru.fab_profile_layer_mismatch");

    // 7. Foreign pour window cutout + PowerPlanePlanReport zone + board without explicit planes.
    {
        Board b;
        b.name = "stitch_window_board";
        b.boundaries = {{{0, 0}, {16000, 0}, {16000, 16000}, {0, 16000}}};
        Net gnd; gnd.name = "GND"; b.nets.push_back(gnd);
        Net vcc; vcc.name = "+5V"; b.nets.push_back(vcc);

        // Foreign pour with an interior cutout window where GND stitch via IS legal.
        Plane fp;
        fp.net = 1;
        fp.layer = 1;
        fp.outline = {{1000, 1000}, {15000, 1000}, {15000, 15000}, {1000, 15000}};
        fp.windows.push_back({{6000, 6000}, {10000, 6000}, {10000, 10000}, {6000, 10000}});
        b.planes.push_back(fp);

        PowerPlanePlanReport ppr;
        PlannedPlaneZone pz;
        pz.net = 1;
        pz.net_name = "+5V";
        pz.outline_dsn = {{1000, 1000}, {5000, 1000}, {5000, 5000}, {1000, 5000}};
        ppr.zones.push_back(pz);

        CHECK(!point_inside_foreign_pour(b, 0, {8000, 8000}, 200.0, &ppr));
        CHECK(point_inside_foreign_pour(b, 0, {2500, 2500}, 200.0, &ppr));

        const AutoStitchPlanReport plan_no_gnd_planes =
            plan_auto_ground_stitch_vias(b, 0, &ppr, 200.0, 300.0, 2.0);
        CHECK(!plan_no_gnd_planes.via_positions_um.empty());
        CHECK(plan_no_gnd_planes.skipped_foreign_pour > 0);
        CHECK(plan_auto_ground_stitch_vias(b, -1).via_positions_um.empty());
    }

    // 8. Two-layer return path: explicit ground_nets override and 4-layer inapplicable board.
    {
        const KiCadPcb pcb2 = read_kicad_pcb(make_two_layer_kicad_pcb_text());
        const TwoLayerReturnPathMetrics explicit_gnd = audit_two_layer_return_path(pcb2, {"GND"});
        CHECK(explicit_gnd.applicable);
        CHECK(explicit_gnd.connectors_with_stitching == 1);

        KiCadPcb pcb4 = pcb2;
        KiCadLayer in1 = pcb2.layers[0]; in1.id = 1;
        KiCadLayer in2 = pcb2.layers[0]; in2.id = 2;
        pcb4.layers.push_back(in1);
        pcb4.layers.push_back(in2);
        const TwoLayerReturnPathMetrics not_2l = audit_two_layer_return_path(pcb4);
        CHECK(!not_2l.applicable);
    }

    // 9. Power-width fallback when completely blocked (fallback gains 0 -> reverts cleanly to wide width).
    {
        Board blocked = make_bottleneck_power_board(1200.0);
        blocked.nets[0].min_width = 200.0;
        // Close the aperture completely on both layers so neither 1200 um nor 200 um can pass.
        for (int ly = 0; ly < 2; ++ly) {
            Keepout wall;
            wall.kind = Keepout::Kind::All;
            wall.layer = ly;
            wall.shape = Shape::polygon({{11000, 0}, {13000, 0}, {13000, 16000}, {11000, 16000}});
            blocked.keepouts.push_back(wall);
        }
        RouterOptions opt;
        opt.threads = 1;
        opt.power_width_fallback = true;
        NetCurrentSpec ncs;
        ncs.net = "+12V";
        ncs.current_a = 3.0;
        opt.net_currents.push_back(ncs);
        const RouteResult r = route_board(blocked, opt);
        CHECK(r.power_width_fallback.enabled);
        CHECK(r.power_width_fallback.nets_tried == 1);
        CHECK(r.power_width_fallback.nets_left_narrow == 0);
        CHECK(r.power_width_fallback.narrow_nets.empty());
    }
}
