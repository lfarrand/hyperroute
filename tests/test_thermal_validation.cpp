// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <vector>

#include "test_environment.hpp"
#include "kr/place_route_loop.hpp"
#include "kr/thermal_dc.hpp"
#include "kr/thermal_validation.hpp"

using Catch::Approx;
using Catch::Matchers::ContainsSubstring;

namespace {

std::string fixtures_root() {
    return std::string(KR_SOURCE_DIR) + "/tests/fixtures/thermal_validation";
}

std::string baseline_results_path() {
    return std::string(KR_SOURCE_DIR) +
           "/bench/sweeps/2026-12-20_item155-thermal-validation/results.json";
}

struct TempDir {
    std::filesystem::path path;
    explicit TempDir(const std::string& tag) {
        path = std::filesystem::temp_directory_path() / ("kr_item155_" + tag);
        std::filesystem::remove_all(path);
        std::filesystem::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

void write_text(const std::filesystem::path& p, const std::string& s) {
    std::filesystem::create_directories(p.parent_path());
    std::ofstream ofs(p, std::ios::binary);
    REQUIRE(ofs.good());
    ofs << s;
}

}  // namespace

TEST_CASE("ThermalValidation: merged package nodes and natural surface loss conserve heat",
          "[thermal_validation][item155]") {
    kr::ThermalDcBoard b;
    b.domain_um = {0.0, 0.0, 60000.0, 60000.0};
    b.stackup = kr::ThermalDcStackup::make_uniform(2, 35.0, 1500.0);
    b.materials.ambient_c = 25.0;

    kr::CopperPad pad;
    pad.ref = "U1";
    pad.pin = "EP";
    pad.net = "GND";
    pad.layer = 0;
    pad.center_um = {30000.0, 30000.0};
    pad.shape_um = kr::Shape::polygon({
        {28000.0, 28000.0},
        {32000.0, 28000.0},
        {32000.0, 32000.0},
        {28000.0, 32000.0},
    });
    pad.exposed = true;
    b.pads.push_back(pad);

    kr::PartHeatSource hs;
    hs.ref = "U1";
    hs.layer = 0;
    hs.footprint_um = {26000.0, 26000.0, 34000.0, 34000.0};
    hs.power_w = 2.0;
    hs.package.theta_jb_c_per_w = 10.0;
    hs.package.theta_jc_c_per_w = 5.0;
    hs.package.t_j_max_c = 125.0;
    hs.package.exposed_pins = {"EP"};
    b.heat_sources.push_back(hs);

    kr::ThermalDcOptions opt;
    opt.cell_size_um = 1500.0;
    opt.geometric_multigrid = true;
    opt.surface_loss = kr::NaturalSurfaceLoss{kr::BoardOrientation::Vertical, 0.9, 15.0};

    const kr::ThermalSolveResult res = kr::solve_thermal_steady(b, opt);
    REQUIRE(res.ok);
    REQUIRE(res.assumptions.surface_loss.has_value());
    CHECK(res.assumptions.surface_loss->rounds > 0);
    CHECK(res.assumptions.surface_loss->residual_c <= 1e-6);
    CHECK(res.multigrid_levels >= 1);
    REQUIRE(res.packages.size() == 1);
    REQUIRE(res.packages[0].junction_rise_c.has_value());
    REQUIRE(res.packages[0].case_rise_c.has_value());
    CHECK(res.packages[0].to_air_w > 0.0);
    CHECK(res.packages[0].to_board_w > 0.0);
    CHECK(res.packages[0].to_board_w + res.packages[0].to_air_w == Approx(2.0).margin(1e-5));
    CHECK(res.energy_balance_rel_err < 1e-6);

    // Variable case film must update to the converged natural-convection + radiation film.
    const double expected_case_film =
        res.assumptions.surface_loss->top.total_w_m2k() * (8e-3 * 8e-3);
    CHECK(res.packages[0].to_air_w ==
          Approx(expected_case_film * *res.packages[0].case_rise_c).margin(1e-6));

    // Coupled Item 45 JSON report carries validation_comparison and Decision 39 notice.
    const kr::ThermalDcReport rep = kr::solve_coupled_thermal_dc(b, opt);
    REQUIRE(rep.ok);
    const std::string json = rep.to_json();
    CHECK_THAT(json, ContainsSubstring("\"validation_comparison\":"));
    CHECK_THAT(json, ContainsSubstring("eveloy_so8_jesd51_3_1s0p"));
    CHECK_THAT(json, ContainsSubstring("eveloy_so8_jesd51_7_2s2p"));
    CHECK_THAT(json, ContainsSubstring("eveloy_stage1_pqfp160_h"));
    CHECK_THAT(json, ContainsSubstring("eveloy_stage3_15pqfp_array"));
    CHECK_THAT(json, ContainsSubstring("eveloy_semi_g42_88_pqfp160_cal"));
    CHECK_THAT(json, ContainsSubstring("No temperature is stated as a pass against a part limit"));
    CHECK(json.find("\"pass\":") == std::string::npos);
    CHECK(json.find("\"verdict\":\"pass\"") == std::string::npos);
}

TEST_CASE("ThermalValidation: primary-source fixtures load with complete provenance and pass regression band",
          "[thermal_validation][item155]") {
    std::vector<kr::ThermalValidationCaseSpec> specs;
    std::string err;
    REQUIRE(kr::load_thermal_validation_suite(fixtures_root(), specs, err));
    REQUIRE(err.empty());
    REQUIRE(specs.size() == 11);

    int measured_val = 0;
    int measured_cal = 0;
    int jedec_plaus = 0;
    for (const auto& s : specs) {
        std::string perr;
        CHECK(s.provenance.complete(perr));
        CHECK(s.options.surface_loss.has_value());
        CHECK(!s.board.heat_sources.empty());
        for (const auto& hs : s.board.heat_sources) {
            CHECK(hs.package.theta_jb_c_per_w.has_value());
            CHECK(hs.package.theta_jc_c_per_w.has_value());
        }
        if (s.calibration_only) {
            ++measured_cal;
            CHECK(!s.provenance.fitted_parameters.empty());
        } else if (s.plausibility_only) {
            ++jedec_plaus;
            CHECK(s.provenance.fitted_parameters.empty());
        } else {
            ++measured_val;
            CHECK(s.provenance.fitted_parameters.empty());
        }
    }
    CHECK(measured_val == 4);
    CHECK(measured_cal == 1);
    CHECK(jedec_plaus == 6);

    const kr::ThermalValidationSuiteResult suite = kr::run_thermal_validation_suite(specs);
    if (const auto dump_path = krtest::environment("KR_DUMP_THERMAL_VALIDATION_JSON");
        dump_path && !dump_path->empty()) {
        write_text(*dump_path, suite.to_json());
    }

    // Every case must converge cleanly with zero failed or oscillating runs.
    for (const auto& c : suite.cases) {
        INFO("case=" << c.id << " termination=" << c.termination_reason);
        REQUIRE(c.converged);
        CHECK_FALSE(c.failed);
        CHECK_FALSE(c.oscillating);
        CHECK(c.termination_reason == "converged");
        CHECK(c.nx > 0);
        CHECK(c.ny > 0);
        CHECK(c.surface_rounds > 0);
        CHECK(c.surface_residual_c <= 1e-6);
        CHECK(c.energy_balance_rel_err < 1e-9);
        CHECK(!c.probes.empty());
    }

    // Calibration hold-out is excluded and JEDEC plausibility is strictly separate.
    REQUIRE(suite.calibration_holdout_ids.size() == 1);
    CHECK(suite.calibration_holdout_ids[0] == "eveloy_semi_g42_88_pqfp160_cal");
    CHECK(suite.measured_validation.case_count == 4);
    CHECK(suite.measured_validation.probe_count == 18);
    CHECK(suite.measured_validation.excluded_calibration_cases == 1);
    CHECK(suite.measured_validation.excluded_plausibility_cases == 6);
    CHECK(suite.measured_validation.disqualified_runs == 0);
    CHECK(suite.jedec_plausibility.case_count == 6);
    CHECK(suite.jedec_plausibility.probe_count == 6);
    CHECK(suite.jedec_plausibility.disqualified_runs == 0);

    // Deterministic output on a representative board and no pass/fail temperature claims.
    const std::string json1 = suite.to_json();
    const auto repeat_case = kr::run_thermal_validation_case(specs.front());
    CHECK(repeat_case.probes.front().predicted_c == suite.cases.front().probes.front().predicted_c);
    CHECK(repeat_case.surface_rounds == suite.cases.front().surface_rounds);
    CHECK(repeat_case.pcg_iters == suite.cases.front().pcg_iters);
    CHECK_THAT(json1, ContainsSubstring("No temperature is stated as a pass against a part limit"));
    CHECK(json1.find("\"pass\":") == std::string::npos);

    // Regression band check against recorded baseline (does not assert physical agreement).
    std::string diff;
    const bool within_band = kr::check_thermal_validation_regression(
        suite, baseline_results_path(), 0.25, diff);
    INFO(diff);
    REQUIRE(within_band);

    // Embedded Item 45 summary matches the live suite outputs on every board.
    const kr::ThermalValidationSummary summary = kr::recorded_thermal_validation_summary();
    std::map<std::string, const kr::ThermalValidationCaseResult*> by_id;
    for (const auto& c : suite.cases) by_id[c.id] = &c;
    REQUIRE(summary.measured_boards.size() == 4);
    for (const auto& mb : summary.measured_boards) {
        const auto it = by_id.find(mb.id);
        REQUIRE(it != by_id.end());
        CHECK(mb.probe_count == static_cast<int>(it->second->probes.size()));
        CHECK(mb.mean_signed_error_c == Approx(it->second->mean_signed_error_c).margin(0.02));
        CHECK(mb.mae_c == Approx(it->second->mae_c).margin(0.02));
        CHECK(mb.rmse_c == Approx(it->second->rmse_c).margin(0.02));
        CHECK(mb.worst_signed_error_c == Approx(it->second->worst_signed_error_c).margin(0.02));
        CHECK(mb.worst_probe == it->second->worst_probe_ref);
    }
    REQUIRE(summary.jedec_plausibility_boards.size() == 6);
    for (const auto& jb : summary.jedec_plausibility_boards) {
        const auto it = by_id.find(jb.id);
        REQUIRE(it != by_id.end());
        CHECK(jb.signed_error_c == Approx(it->second->mean_signed_error_c).margin(0.02));
    }
}

TEST_CASE("ThermalValidation: hold-out exclusion, disqualification, drift detection, and loader checks",
          "[thermal_validation][item155]") {
    // 1. Calibration cases and failed/oscillating runs never enter measured_validation scores.
    kr::ThermalValidationCaseResult good_val;
    good_val.id = "val_board";
    good_val.category = "measured_validation";
    good_val.converged = true;
    good_val.termination_reason = "converged";
    good_val.probes.push_back({"U1", "junction_temp_c", 80.0, 84.0, 4.0, 0.5, 60.0, 64.0});

    kr::ThermalValidationCaseResult cal_case;
    cal_case.id = "cal_board";
    cal_case.category = "measured_calibration";
    cal_case.calibration_only = true;
    cal_case.converged = true;
    cal_case.termination_reason = "converged";
    cal_case.probes.push_back({"U1", "junction_temp_c", 80.0, 80.0, 0.0, 0.5, 60.0, 60.0});

    kr::ThermalValidationCaseResult osc_case;
    osc_case.id = "osc_board";
    osc_case.category = "measured_validation";
    osc_case.converged = false;
    osc_case.oscillating = true;
    osc_case.termination_reason = "oscillating: surface loss did not converge in 64 rounds";
    osc_case.probes.push_back({"U1", "junction_temp_c", 80.0, 80.01, 0.01, 0.5, 60.0, 60.01});

    kr::ThermalValidationCaseResult fail_case;
    fail_case.id = "fail_board";
    fail_case.category = "jedec_plausibility";
    fail_case.plausibility_only = true;
    fail_case.converged = false;
    fail_case.failed = true;
    fail_case.termination_reason = "failed: solver canceled";

    const kr::ThermalValidationSuiteResult agg =
        kr::summarize_thermal_validation_results({good_val, cal_case, osc_case, fail_case});
    CHECK(agg.measured_validation.case_count == 1);
    CHECK(agg.measured_validation.probe_count == 1);
    CHECK(agg.measured_validation.excluded_calibration_cases == 1);
    CHECK(agg.measured_validation.disqualified_runs == 1);
    CHECK(agg.measured_validation.mae_c == Approx(4.0));
    CHECK(agg.measured_validation.rmse_c == Approx(4.0));
    CHECK(agg.jedec_plausibility.case_count == 0);
    CHECK(agg.jedec_plausibility.disqualified_runs == 1);

    // 2. Regression drift check catches drift > max_drift_k, missing probe/case, and bad files.
    TempDir tmp("drift");
    const auto base_path = tmp.path / "base.json";
    write_text(base_path, R"({
      "cases": [
        { "id": "val_board", "probes": [ { "ref": "U1", "signed_error_c": 3.5 } ] }
      ]
    })");
    std::string diff;
    CHECK_FALSE(kr::check_thermal_validation_regression(agg, base_path.string(), 0.25, diff));
    CHECK_THAT(diff, ContainsSubstring("drifted by"));
    CHECK_THAT(diff, ContainsSubstring("did not converge"));

    CHECK_FALSE(kr::check_thermal_validation_regression(agg, base_path.string(), -1.0, diff));
    CHECK_FALSE(kr::check_thermal_validation_regression(agg, (tmp.path / "missing.json").string(), 0.25, diff));

    const auto bad_json = tmp.path / "bad.json";
    write_text(bad_json, "{not valid json");
    CHECK_FALSE(kr::check_thermal_validation_regression(agg, bad_json.string(), 0.25, diff));

    const auto no_cases = tmp.path / "nocases.json";
    write_text(no_cases, "{}");
    CHECK_FALSE(kr::check_thermal_validation_regression(agg, no_cases.string(), 0.25, diff));

    // 3. Direct runner disqualifies disabled surface_loss, canceled solve, and missing probe ref.
    kr::ThermalValidationCaseSpec bad_spec;
    bad_spec.id = "no_sl";
    bad_spec.title = "Disabled surface loss";
    bad_spec.category = "measured_validation";
    const auto no_sl_res = kr::run_thermal_validation_case(bad_spec);
    CHECK(no_sl_res.failed);
    CHECK_FALSE(no_sl_res.converged);

    bad_spec.board.domain_um = {0.0, 0.0, 20000.0, 20000.0};
    bad_spec.board.stackup = kr::ThermalDcStackup::make_uniform(2, 35.0, 1600.0);
    bad_spec.options.cell_size_um = 2000.0;
    bad_spec.options.surface_loss = kr::NaturalSurfaceLoss{kr::BoardOrientation::TopDown, 0.9, 5.0};
    bad_spec.options.cancelled = []() { return true; };
    const auto cancel_res = kr::run_thermal_validation_case(bad_spec);
    CHECK(cancel_res.failed);
    CHECK_THAT(cancel_res.termination_reason, ContainsSubstring("canceled"));

    bad_spec.options.cancelled = {};
    bad_spec.probes.push_back({"MISSING_U", "junction_temp_c", 40.0, 1.0});
    const auto miss_probe = kr::run_thermal_validation_case(bad_spec);
    CHECK(miss_probe.failed);
    CHECK_THAT(miss_probe.termination_reason, ContainsSubstring("missing package junction node"));

    // 4. Provenance completeness and loader validation errors.
    kr::ThermalValidationProvenance prov;
    std::string perr;
    CHECK_FALSE(prov.complete(perr));
    prov.authors = "A. Author";
    CHECK_FALSE(prov.complete(perr));
    prov.year = 2003;
    CHECK_FALSE(prov.complete(perr));
    prov.title = "Title";
    prov.publication = "Pub";
    prov.url_or_doc_id = "id";
    CHECK_FALSE(prov.complete(perr));
    prov.pages = "p. 1";
    prov.tables_and_figures = "Table 1";
    CHECK_FALSE(prov.complete(perr));
    prov.assumptions = {"still air"};
    CHECK(prov.complete(perr));

    std::vector<kr::ThermalValidationCaseSpec> dummy;
    std::string lerr;
    CHECK_FALSE(kr::load_thermal_validation_suite((tmp.path / "nope").string(), dummy, lerr));

    const auto bad_dir = tmp.path / "bad_manifest";
    write_text(bad_dir / "PROVENANCE.json", R"({
      "cases": [
        {
          "id": "x", "title": "t", "category": "measured_calibration",
          "calibration_only": true, "plausibility_only": false,
          "board_file": "../escape.json",
          "primary_source": {
            "authors": "A", "year": 2003, "title": "T", "publication": "P",
            "url_or_doc_id": "U", "pages": "1", "tables_and_figures": "Tab 1"
          },
          "fitted_parameters": ["theta_jb"],
          "assumptions": ["a"]
        }
      ]
    })");
    CHECK_FALSE(kr::load_thermal_validation_suite(bad_dir.string(), dummy, lerr));
    CHECK_THAT(lerr, ContainsSubstring("unsafe board_file"));

    write_text(bad_dir / "PROVENANCE.json", R"({
      "cases": [
        {
          "id": "x", "title": "t", "category": "measured_calibration",
          "calibration_only": false, "plausibility_only": false,
          "board_file": "b.json",
          "primary_source": {
            "authors": "A", "year": 2003, "title": "T", "publication": "P",
            "url_or_doc_id": "U", "pages": "1", "tables_and_figures": "Tab 1"
          },
          "fitted_parameters": ["theta_jb"],
          "assumptions": ["a"]
        }
      ]
    })");
    CHECK_FALSE(kr::load_thermal_validation_suite(bad_dir.string(), dummy, lerr));
    CHECK_THAT(lerr, ContainsSubstring("inconsistent measured_calibration"));

    write_text(bad_dir / "PROVENANCE.json", R"({
      "cases": [
        {
          "id": "x", "title": "t", "category": "measured_calibration",
          "calibration_only": true, "plausibility_only": false,
          "board_file": "b.json",
          "primary_source": {
            "authors": "A", "year": 2003, "title": "T", "publication": "P",
            "url_or_doc_id": "U", "pages": "1", "tables_and_figures": "Tab 1"
          },
          "fitted_parameters": [],
          "assumptions": ["a"]
        }
      ]
    })");
    CHECK_FALSE(kr::load_thermal_validation_suite(bad_dir.string(), dummy, lerr));
    CHECK_THAT(lerr, ContainsSubstring("fitted_parameters"));
}

TEST_CASE("ThermalValidation: 1t equals 4t byte-identical loop output with package and surface loss",
          "[thermal_validation][item155]") {
    const std::string pcb_text =
        "(kicad_pcb\n"
        "\t(version 20241229)\n"
        "\t(generator \"pcbnew\")\n"
        "\t(layers (0 \"F.Cu\" signal) (31 \"B.Cu\" signal) (44 \"Edge.Cuts\" user))\n"
        "\t(setup (stackup\n"
        "\t\t(layer \"F.Cu\" (type \"copper\") (thickness 0.035))\n"
        "\t\t(layer \"dielectric 1\" (type \"core\") (thickness 1.53) (material \"FR4\"))\n"
        "\t\t(layer \"B.Cu\" (type \"copper\") (thickness 0.035))\n"
        "\t))\n"
        "\t(net 0 \"\") (net 1 \"+5V\") (net 2 \"GND\")\n"
        "\t(gr_rect (start 0 0) (end 40 28) (layer \"Edge.Cuts\"))\n"
        "\t(footprint \"R_1206\"\n"
        "\t\t(layer \"F.Cu\") (at 12 14)\n"
        "\t\t(property \"Reference\" \"R1\")\n"
        "\t\t(property \"Value\" \"10\")\n"
        "\t\t(pad \"1\" smd rect (at -1.5 0) (size 1.2 1.6) (layers \"F.Cu\") (net 1 \"+5V\"))\n"
        "\t\t(pad \"2\" smd rect (at 1.5 0) (size 1.2 1.6) (layers \"F.Cu\") (net 2 \"GND\"))\n"
        "\t)\n"
        "\t(footprint \"R_1206\"\n"
        "\t\t(layer \"F.Cu\") (at 28 14)\n"
        "\t\t(property \"Reference\" \"R2\")\n"
        "\t\t(property \"Value\" \"10\")\n"
        "\t\t(pad \"1\" smd rect (at -1.5 0) (size 1.2 1.6) (layers \"F.Cu\") (net 1 \"+5V\"))\n"
        "\t\t(pad \"2\" smd rect (at 1.5 0) (size 1.2 1.6) (layers \"F.Cu\") (net 2 \"GND\"))\n"
        "\t)\n"
        ")\n";

    kr::PlaceRouteLoopOptions opt;
    opt.placement_mode = kr::PlacementMode::Missing;
    // The second route can still have a GND bottleneck. Permit one more width correction.
    opt.max_rounds = 3;
    opt.net_currents.push_back({"+5V", 0.5, 10.0, 25.0, "", ""});
    kr::ThermalPartSpec r1;
    r1.ref = "R1";
    r1.power_w = 0.5;
    r1.ambient_temp_c = 25.0;
    r1.package.theta_jb_c_per_w = 20.0;
    r1.package.theta_jc_c_per_w = 30.0;
    r1.package.t_j_max_c = 125.0;
    opt.part_thermal_specs = {r1};
    opt.thermal_dc_options.cell_size_um = 1000.0;
    opt.thermal_dc_options.geometric_multigrid = true;
    opt.thermal_dc_options.surface_loss = kr::NaturalSurfaceLoss{kr::BoardOrientation::TopUp, 0.9, 10.0};
    opt.threads = 1;

    const kr::PlaceRouteLoopResult res1 = kr::run_place_route_verify_loop_from_text(pcb_text, opt);
    REQUIRE(res1.verdict == kr::LoopVerdict::Converged);

    REQUIRE_FALSE(res1.rounds.empty());
    CHECK(res1.rounds.back().copper_checks.all_passed);
    CHECK(res1.final_thermal_dc.assumptions.total_thermal_sheets == 5);

    kr::PlaceRouteLoopOptions opt4 = opt;
    opt4.threads = 4;
    const kr::PlaceRouteLoopResult res4 = kr::run_place_route_verify_loop_from_text(pcb_text, opt4);
    REQUIRE(res4.verdict == kr::LoopVerdict::Converged);

    const std::string j1 = kr::format_place_route_loop_json(res1);
    const std::string j4 = kr::format_place_route_loop_json(res4);
    CHECK(j1 == j4);
    CHECK(res1.final_pcb_text == res4.final_pcb_text);
    CHECK_THAT(j1, ContainsSubstring("\"validation_comparison\":"));
}

TEST_CASE("ThermalValidation: case and probe IDs must match the baseline exactly once",
          "[thermal_validation][item155]") {
    TempDir tmp("ids");
    const auto path = tmp.path / "baseline.json";
    kr::ThermalValidationCaseResult board;
    board.id = "first";
    board.converged = true;
    board.probes.resize(2);
    board.probes[0].ref = "U1";
    board.probes[1].ref = "U2";
    kr::ThermalValidationSuiteResult baseline;
    baseline.cases = {board, board};
    baseline.cases[1].id = "second";
    write_text(path, baseline.to_json());

    std::string diff;
    auto current = baseline;
    REQUIRE(kr::check_thermal_validation_regression(current, path.string(), 0.25, diff));
    SECTION("A case is missing") {
        current.cases.pop_back();
        CHECK_FALSE(kr::check_thermal_validation_regression(current, path.string(), 0.25, diff));
        CHECK_THAT(diff, ContainsSubstring("case second missing from current"));
    }
    SECTION("A probe is missing from one case") {
        current.cases[0].probes.pop_back();
        CHECK_FALSE(kr::check_thermal_validation_regression(current, path.string(), 0.25, diff));
        CHECK_THAT(diff, ContainsSubstring("probe first:U2 missing from current"));
    }
    SECTION("Duplicate case IDs") {
        current.cases.push_back(board);
        CHECK_FALSE(kr::check_thermal_validation_regression(current, path.string(), 0.25, diff));
        CHECK_THAT(diff, ContainsSubstring("duplicate current case first"));
        write_text(path, current.to_json());
        CHECK_FALSE(kr::check_thermal_validation_regression(baseline, path.string(), 0.25, diff));
        CHECK_THAT(diff, ContainsSubstring("duplicate baseline case first"));
    }
    SECTION("Duplicate probe IDs in one case") {
        current.cases[0].probes.push_back(board.probes[0]);
        CHECK_FALSE(kr::check_thermal_validation_regression(current, path.string(), 0.25, diff));
        CHECK_THAT(diff, ContainsSubstring("duplicate current probe first:U1"));
        write_text(path, current.to_json());
        CHECK_FALSE(kr::check_thermal_validation_regression(baseline, path.string(), 0.25, diff));
        CHECK_THAT(diff, ContainsSubstring("duplicate baseline probe first:U1"));
    }
}

TEST_CASE("ThermalValidation: parser error paths, escaping, and regression edge cases",
          "[thermal_validation][item155]") {
    TempDir tmp("errors");
    std::vector<kr::ThermalValidationCaseSpec> out;
    std::string err;

    auto write_manifest_and_board = [&](const std::string& manifest_json,
                                        const std::string& board_json) {
        const auto dir = tmp.path / "case_dir";
        std::filesystem::remove_all(dir);
        write_text(dir / "PROVENANCE.json", manifest_json);
        if (!board_json.empty()) write_text(dir / "b.json", board_json);
        return dir.string();
    };

    const std::string good_manifest = R"({
      "cases": [{
        "id": "c1", "title": "T", "category": "measured_validation",
        "calibration_only": false, "plausibility_only": false,
        "board_file": "b.json",
        "primary_source": {
          "authors": "A", "year": 2003, "title": "T", "publication": "P",
          "url_or_doc_id": "U", "pages": "1", "tables_and_figures": "Tab 1"
        },
        "fitted_parameters": [],
        "assumptions": ["still air"]
      }]
    })";

    const std::string good_board = R"({
      "id": "c1",
      "domain_mm": {"width": 20.0, "height": 20.0},
      "stackup": {"layer_names": ["F.Cu", "B.Cu"], "layer_thickness_um": [35.0, 35.0], "dielectric_um": [1600.0]},
      "materials": {"copper_k_w_mk": 385.0, "fr4_k_through_w_mk": 0.29, "fr4_k_inplane_w_mk": 0.81, "via_plating_um": 25.0, "ambient_c": 25.0},
      "surface_loss": {"orientation": "top_down", "emissivity": 0.9, "initial_rise_c": 10.0},
      "solver": {"cell_size_um": 2000.0, "geometric_multigrid": true},
      "pours": [{"layer": 1, "net": "GND", "x0_mm": 0.0, "y0_mm": 0.0, "x1_mm": 20.0, "y1_mm": 20.0}],
      "tracks": [{"layer": 0, "net": "N1", "x0_mm": 5.0, "y0_mm": 10.0, "x1_mm": 15.0, "y1_mm": 10.0, "width_mm": 0.5}],
      "vias": [{"net": "GND", "x_mm": 10.0, "y_mm": 10.0, "drill_mm": 0.3, "diameter_mm": 0.6, "top_layer": 0, "bot_layer": 1}],
      "components": [{
        "ref": "U1", "layer": 0, "x_mm": 10.0, "y_mm": 10.0, "body_w_mm": 4.0, "body_h_mm": 4.0,
        "power_w": 0.5, "theta_jb_c_per_w": 15.0, "theta_jc_c_per_w": 20.0,
        "pads": [{"pin": "1", "net": "N1", "dx_mm": 0.0, "dy_mm": 0.0, "w_mm": 2.0, "h_mm": 2.0, "exposed": false}]
      }],
      "probes": [{"ref": "U1", "quantity": "junction_temp_c", "measured_c": 50.0, "uncertainty_c": 1.0}]
    })";

    // TopDown orientation loads cleanly.
    REQUIRE(kr::load_thermal_validation_suite(write_manifest_and_board(good_manifest, good_board), out, err));
    REQUIRE(out.size() == 1);
    const kr::ThermalValidationCaseSpec valid_spec = out[0];
    CHECK(valid_spec.options.surface_loss->orientation == kr::BoardOrientation::TopDown);

    // Manifest error paths.
    const std::vector<std::string> bad_manifests = {
        "{bad json",
        R"({"cases": []})",
        R"({"cases": [{"id": 123}]})",
        R"({"cases": [{"id":"c","title":"t","category":"measured_validation","calibration_only":true,"plausibility_only":false,"board_file":"b.json"}]})",
        R"({"cases": [{"id":"c","title":"t","category":"jedec_plausibility","calibration_only":false,"plausibility_only":false,"board_file":"b.json"}]})",
        R"({"cases": [{"id":"c","title":"t","category":"unknown_cat","calibration_only":false,"plausibility_only":false,"board_file":"b.json"}]})",
        R"({"cases": [{"id":"c","title":"t","category":"measured_validation","calibration_only":false,"plausibility_only":false,"board_file":"b.json"}]})",
        R"({"cases": [{"id":"c","title":"t","category":"measured_validation","calibration_only":false,"plausibility_only":false,"board_file":"b.json","primary_source":{"authors":"A","year":"bad"},"fitted_parameters":[],"assumptions":["a"]}]})",
        R"({"cases": [{"id":"c","title":"t","category":"measured_validation","calibration_only":false,"plausibility_only":false,"board_file":"b.json","primary_source":{"authors":"A","year":2003,"title":"T","publication":"P","url_or_doc_id":"U","pages":"1","tables_and_figures":"T1"},"fitted_parameters":[1],"assumptions":["a"]}]})",
        R"({"cases": [{"id":"c","title":"t","category":"measured_validation","calibration_only":false,"plausibility_only":false,"board_file":"b.json","primary_source":{"authors":"","year":2003,"title":"T","publication":"P","url_or_doc_id":"U","pages":"1","tables_and_figures":"T1"},"fitted_parameters":[],"assumptions":["a"]}]})",
    };
    for (const auto& m : bad_manifests) {
        CHECK_FALSE(kr::load_thermal_validation_suite(write_manifest_and_board(m, good_board), out, err));
        CHECK(!err.empty());
    }

    for (const auto* path : {"", "/abs.json", R"(\\abs.json)", "C:rel.json", R"(C:\\abs.json)",
                             "b.json:stream", R"(sub\\..\\b.json)", R"(b.json\u0000.txt)"}) {
        CAPTURE(path);
        auto manifest = good_manifest;
        manifest.replace(manifest.find("b.json"), 6, path);
        CHECK_FALSE(kr::load_thermal_validation_suite(write_manifest_and_board(manifest, good_board), out, err));
        CHECK_THAT(err, ContainsSubstring("unsafe board_file"));
    }

    for (const auto* year : {"1e30", "2003.5", "1949", "2101"}) {
        CAPTURE(year);
        auto manifest = good_manifest;
        manifest.replace(manifest.find("2003"), 4, year);
        CHECK_FALSE(kr::load_thermal_validation_suite(write_manifest_and_board(manifest, good_board), out, err));
        CHECK_THAT(err, ContainsSubstring("year"));
    }

    for (const auto* field : {R"("pours": [{"layer": )", R"("tracks": [{"layer": )",
                              R"("top_layer": )", R"("bot_layer": )", R"("ref": "U1", "layer": )"}) {
        const std::string prefix = field;
        const auto pos = good_board.find(prefix);
        REQUIRE(pos != std::string::npos);
        for (const auto* layer : {"-1", "1.5", "1e20", "2"}) {
            CAPTURE(prefix, layer);
            auto board = good_board;
            board.replace(pos + prefix.size(), 1, layer);
            CHECK_FALSE(kr::load_thermal_validation_suite(write_manifest_and_board(good_manifest, board), out, err));
            CHECK_THAT(err, ContainsSubstring("layer"));
        }
    }

    // Board fixture error paths.
    const std::vector<std::string> bad_boards = {
        "{bad json",
        "[]",
        R"({"id": "wrong"})",
        R"({"id": "c1", "domain_mm": {"width": -1.0, "height": 10.0}})",
        R"({"id": "c1", "domain_mm": {"width": 10.0, "height": 10.0}})",
        R"({"id": "c1", "domain_mm": {"width": 10.0, "height": 10.0}, "stackup": {"layer_names": ["F.Cu"], "layer_thickness_um": ["x"], "dielectric_um": []}})",
        R"({"id": "c1", "domain_mm": {"width": 10.0, "height": 10.0}, "stackup": {"layer_names": ["F.Cu"], "layer_thickness_um": [35.0], "dielectric_um": [1600.0]}})",
        R"({"id": "c1", "domain_mm": {"width": 10.0, "height": 10.0}, "stackup": {"layer_names": ["F.Cu"], "layer_thickness_um": [35.0], "dielectric_um": []}})",
        R"({"id": "c1", "domain_mm": {"width": 10.0, "height": 10.0}, "stackup": {"layer_names": ["F.Cu"], "layer_thickness_um": [35.0], "dielectric_um": []}, "materials": {"copper_k_w_mk": "bad"}})",
        R"({"id": "c1", "domain_mm": {"width": 10.0, "height": 10.0}, "stackup": {"layer_names": ["F.Cu"], "layer_thickness_um": [35.0], "dielectric_um": []}, "materials": {"copper_k_w_mk": 385.0, "fr4_k_through_w_mk": 0.29, "fr4_k_inplane_w_mk": 0.81, "via_plating_um": 25.0, "ambient_c": 25.0}})",
        R"({"id": "c1", "domain_mm": {"width": 10.0, "height": 10.0}, "stackup": {"layer_names": ["F.Cu"], "layer_thickness_um": [35.0], "dielectric_um": []}, "materials": {"copper_k_w_mk": 385.0, "fr4_k_through_w_mk": 0.29, "fr4_k_inplane_w_mk": 0.81, "via_plating_um": 25.0, "ambient_c": 25.0}, "surface_loss": {"orientation": "sideways", "emissivity": 0.9, "initial_rise_c": 10.0}})",
        R"({"id": "c1", "domain_mm": {"width": 10.0, "height": 10.0}, "stackup": {"layer_names": ["F.Cu"], "layer_thickness_um": [35.0], "dielectric_um": []}, "materials": {"copper_k_w_mk": 385.0, "fr4_k_through_w_mk": 0.29, "fr4_k_inplane_w_mk": 0.81, "via_plating_um": 25.0, "ambient_c": 25.0}, "surface_loss": {"orientation": "vertical", "emissivity": 0.9, "initial_rise_c": 10.0}})",
        R"({"id": "c1", "domain_mm": {"width": 10.0, "height": 10.0}, "stackup": {"layer_names": ["F.Cu"], "layer_thickness_um": [35.0], "dielectric_um": []}, "materials": {"copper_k_w_mk": 385.0, "fr4_k_through_w_mk": 0.29, "fr4_k_inplane_w_mk": 0.81, "via_plating_um": 25.0, "ambient_c": 25.0}, "surface_loss": {"orientation": "vertical", "emissivity": 0.9, "initial_rise_c": 10.0}, "solver": {"cell_size_um": 1000.0, "geometric_multigrid": "yes"}})",
        R"({"id": "c1", "domain_mm": {"width": 10.0, "height": 10.0}, "stackup": {"layer_names": ["F.Cu"], "layer_thickness_um": [35.0], "dielectric_um": []}, "materials": {"copper_k_w_mk": 385.0, "fr4_k_through_w_mk": 0.29, "fr4_k_inplane_w_mk": 0.81, "via_plating_um": 25.0, "ambient_c": 25.0}, "surface_loss": {"orientation": "vertical", "emissivity": 0.9, "initial_rise_c": 10.0}, "solver": {"cell_size_um": 1000.0, "geometric_multigrid": true}, "pours": {}})",
        R"({"id": "c1", "domain_mm": {"width": 10.0, "height": 10.0}, "stackup": {"layer_names": ["F.Cu"], "layer_thickness_um": [35.0], "dielectric_um": []}, "materials": {"copper_k_w_mk": 385.0, "fr4_k_through_w_mk": 0.29, "fr4_k_inplane_w_mk": 0.81, "via_plating_um": 25.0, "ambient_c": 25.0}, "surface_loss": {"orientation": "vertical", "emissivity": 0.9, "initial_rise_c": 10.0}, "solver": {"cell_size_um": 1000.0, "geometric_multigrid": true}, "pours": [{}]})",
        R"({"id": "c1", "domain_mm": {"width": 10.0, "height": 10.0}, "stackup": {"layer_names": ["F.Cu"], "layer_thickness_um": [35.0], "dielectric_um": []}, "materials": {"copper_k_w_mk": 385.0, "fr4_k_through_w_mk": 0.29, "fr4_k_inplane_w_mk": 0.81, "via_plating_um": 25.0, "ambient_c": 25.0}, "surface_loss": {"orientation": "vertical", "emissivity": 0.9, "initial_rise_c": 10.0}, "solver": {"cell_size_um": 1000.0, "geometric_multigrid": true}, "tracks": {}})",
        R"({"id": "c1", "domain_mm": {"width": 10.0, "height": 10.0}, "stackup": {"layer_names": ["F.Cu"], "layer_thickness_um": [35.0], "dielectric_um": []}, "materials": {"copper_k_w_mk": 385.0, "fr4_k_through_w_mk": 0.29, "fr4_k_inplane_w_mk": 0.81, "via_plating_um": 25.0, "ambient_c": 25.0}, "surface_loss": {"orientation": "vertical", "emissivity": 0.9, "initial_rise_c": 10.0}, "solver": {"cell_size_um": 1000.0, "geometric_multigrid": true}, "tracks": [{}]})",
        R"({"id": "c1", "domain_mm": {"width": 10.0, "height": 10.0}, "stackup": {"layer_names": ["F.Cu"], "layer_thickness_um": [35.0], "dielectric_um": []}, "materials": {"copper_k_w_mk": 385.0, "fr4_k_through_w_mk": 0.29, "fr4_k_inplane_w_mk": 0.81, "via_plating_um": 25.0, "ambient_c": 25.0}, "surface_loss": {"orientation": "vertical", "emissivity": 0.9, "initial_rise_c": 10.0}, "solver": {"cell_size_um": 1000.0, "geometric_multigrid": true}, "vias": {}})",
        R"({"id": "c1", "domain_mm": {"width": 10.0, "height": 10.0}, "stackup": {"layer_names": ["F.Cu"], "layer_thickness_um": [35.0], "dielectric_um": []}, "materials": {"copper_k_w_mk": 385.0, "fr4_k_through_w_mk": 0.29, "fr4_k_inplane_w_mk": 0.81, "via_plating_um": 25.0, "ambient_c": 25.0}, "surface_loss": {"orientation": "vertical", "emissivity": 0.9, "initial_rise_c": 10.0}, "solver": {"cell_size_um": 1000.0, "geometric_multigrid": true}, "vias": [{}]})",
        R"({"id": "c1", "domain_mm": {"width": 10.0, "height": 10.0}, "stackup": {"layer_names": ["F.Cu"], "layer_thickness_um": [35.0], "dielectric_um": []}, "materials": {"copper_k_w_mk": 385.0, "fr4_k_through_w_mk": 0.29, "fr4_k_inplane_w_mk": 0.81, "via_plating_um": 25.0, "ambient_c": 25.0}, "surface_loss": {"orientation": "vertical", "emissivity": 0.9, "initial_rise_c": 10.0}, "solver": {"cell_size_um": 1000.0, "geometric_multigrid": true}, "components": []})",
        R"({"id": "c1", "domain_mm": {"width": 10.0, "height": 10.0}, "stackup": {"layer_names": ["F.Cu"], "layer_thickness_um": [35.0], "dielectric_um": []}, "materials": {"copper_k_w_mk": 385.0, "fr4_k_through_w_mk": 0.29, "fr4_k_inplane_w_mk": 0.81, "via_plating_um": 25.0, "ambient_c": 25.0}, "surface_loss": {"orientation": "vertical", "emissivity": 0.9, "initial_rise_c": 10.0}, "solver": {"cell_size_um": 1000.0, "geometric_multigrid": true}, "components": [{}]})",
        R"({"id": "c1", "domain_mm": {"width": 10.0, "height": 10.0}, "stackup": {"layer_names": ["F.Cu"], "layer_thickness_um": [35.0], "dielectric_um": []}, "materials": {"copper_k_w_mk": 385.0, "fr4_k_through_w_mk": 0.29, "fr4_k_inplane_w_mk": 0.81, "via_plating_um": 25.0, "ambient_c": 25.0}, "surface_loss": {"orientation": "vertical", "emissivity": 0.9, "initial_rise_c": 10.0}, "solver": {"cell_size_um": 1000.0, "geometric_multigrid": true}, "components": [{"ref":"U1","layer":0,"x_mm":5,"y_mm":5,"body_w_mm":2,"body_h_mm":2,"power_w":1,"theta_jb_c_per_w":-1,"theta_jc_c_per_w":5,"pads":[]}]})",
        R"({"id": "c1", "domain_mm": {"width": 10.0, "height": 10.0}, "stackup": {"layer_names": ["F.Cu"], "layer_thickness_um": [35.0], "dielectric_um": []}, "materials": {"copper_k_w_mk": 385.0, "fr4_k_through_w_mk": 0.29, "fr4_k_inplane_w_mk": 0.81, "via_plating_um": 25.0, "ambient_c": 25.0}, "surface_loss": {"orientation": "vertical", "emissivity": 0.9, "initial_rise_c": 10.0}, "solver": {"cell_size_um": 1000.0, "geometric_multigrid": true}, "components": [{"ref":"U1","layer":0,"x_mm":5,"y_mm":5,"body_w_mm":2,"body_h_mm":2,"power_w":1,"theta_jb_c_per_w":10,"theta_jc_c_per_w":5,"pads":[]}]})",
        R"({"id": "c1", "domain_mm": {"width": 10.0, "height": 10.0}, "stackup": {"layer_names": ["F.Cu"], "layer_thickness_um": [35.0], "dielectric_um": []}, "materials": {"copper_k_w_mk": 385.0, "fr4_k_through_w_mk": 0.29, "fr4_k_inplane_w_mk": 0.81, "via_plating_um": 25.0, "ambient_c": 25.0}, "surface_loss": {"orientation": "vertical", "emissivity": 0.9, "initial_rise_c": 10.0}, "solver": {"cell_size_um": 1000.0, "geometric_multigrid": true}, "components": [{"ref":"U1","layer":0,"x_mm":5,"y_mm":5,"body_w_mm":2,"body_h_mm":2,"power_w":1,"theta_jb_c_per_w":10,"theta_jc_c_per_w":5,"pads":[{}]}]})",
        R"({"id": "c1", "domain_mm": {"width": 10.0, "height": 10.0}, "stackup": {"layer_names": ["F.Cu"], "layer_thickness_um": [35.0], "dielectric_um": []}, "materials": {"copper_k_w_mk": 385.0, "fr4_k_through_w_mk": 0.29, "fr4_k_inplane_w_mk": 0.81, "via_plating_um": 25.0, "ambient_c": 25.0}, "surface_loss": {"orientation": "vertical", "emissivity": 0.9, "initial_rise_c": 10.0}, "solver": {"cell_size_um": 1000.0, "geometric_multigrid": true}, "components": [{"ref":"U1","layer":0,"x_mm":5,"y_mm":5,"body_w_mm":2,"body_h_mm":2,"power_w":1,"theta_jb_c_per_w":10,"theta_jc_c_per_w":5,"pads":[{"pin":"1","net":"N1","dx_mm":0,"dy_mm":0,"w_mm":1,"h_mm":1,"exposed":false}]}], "probes": []})",
        R"({"id": "c1", "domain_mm": {"width": 10.0, "height": 10.0}, "stackup": {"layer_names": ["F.Cu"], "layer_thickness_um": [35.0], "dielectric_um": []}, "materials": {"copper_k_w_mk": 385.0, "fr4_k_through_w_mk": 0.29, "fr4_k_inplane_w_mk": 0.81, "via_plating_um": 25.0, "ambient_c": 25.0}, "surface_loss": {"orientation": "vertical", "emissivity": 0.9, "initial_rise_c": 10.0}, "solver": {"cell_size_um": 1000.0, "geometric_multigrid": true}, "components": [{"ref":"U1","layer":0,"x_mm":5,"y_mm":5,"body_w_mm":2,"body_h_mm":2,"power_w":1,"theta_jb_c_per_w":10,"theta_jc_c_per_w":5,"pads":[{"pin":"1","net":"N1","dx_mm":0,"dy_mm":0,"w_mm":1,"h_mm":1,"exposed":false}]}], "probes": [{}]})",
        R"({"id": "c1", "domain_mm": {"width": 10.0, "height": 10.0}, "stackup": {"layer_names": ["F.Cu"], "layer_thickness_um": [35.0], "dielectric_um": []}, "materials": {"copper_k_w_mk": 385.0, "fr4_k_through_w_mk": 0.29, "fr4_k_inplane_w_mk": 0.81, "via_plating_um": 25.0, "ambient_c": 25.0}, "surface_loss": {"orientation": "vertical", "emissivity": 0.9, "initial_rise_c": 10.0}, "solver": {"cell_size_um": 1000.0, "geometric_multigrid": true}, "components": [{"ref":"U1","layer":0,"x_mm":5,"y_mm":5,"body_w_mm":2,"body_h_mm":2,"power_w":1,"theta_jb_c_per_w":10,"theta_jc_c_per_w":5,"pads":[{"pin":"1","net":"N1","dx_mm":0,"dy_mm":0,"w_mm":1,"h_mm":1,"exposed":false}]}], "probes": [{"ref":"U1","quantity":"board_temp_c","measured_c":50,"uncertainty_c":1}]})",
    };
    for (const auto& b : bad_boards) {
        CHECK_FALSE(kr::load_thermal_validation_suite(write_manifest_and_board(good_manifest, b), out, err));
        CHECK(!err.empty());
    }

    // JSON escaping for special characters and control bytes + regression edge cases.
    kr::ThermalValidationSuiteResult empty_suite;
    empty_suite.notice = std::string("a\"b\\c\nd\re\tf") + std::string(1, '\x01');
    const std::string escaped = empty_suite.to_json();
    CHECK_THAT(escaped, ContainsSubstring("\\\""));
    CHECK_THAT(escaped, ContainsSubstring("\\\\"));
    CHECK_THAT(escaped, ContainsSubstring("\\u0001"));

    const auto base_ok = tmp.path / "base_ok.json";
    write_text(base_ok, R"({"cases":[{"id":"c1","probes":[{"ref":"U1","signed_error_c":1.0}]}]})");
    std::string diff;
    CHECK_FALSE(kr::check_thermal_validation_regression(empty_suite, base_ok.string(), 0.25, diff));
    CHECK_THAT(diff, ContainsSubstring("no cases"));

    kr::ThermalValidationCaseResult c_missing;
    c_missing.id = "c1";
    c_missing.converged = true;
    c_missing.probes.push_back({"U2", "junction_temp_c", 50.0, 51.0, 1.0, 0.5, 25.0, 26.0});
    const auto s_missing = kr::summarize_thermal_validation_results({c_missing});
    CHECK_FALSE(kr::check_thermal_validation_regression(s_missing, base_ok.string(), 0.25, diff));
    CHECK_THAT(diff, ContainsSubstring("missing from baseline"));

    const auto base_noprobes = tmp.path / "base_noprobes.json";
    write_text(base_noprobes, R"({"cases":[{"id":"c1"}]})");
    CHECK_FALSE(kr::check_thermal_validation_regression(s_missing, base_noprobes.string(), 0.25, diff));

    const auto base_badprobe = tmp.path / "base_badprobe.json";
    write_text(base_badprobe, R"({"cases":[{"id":"c1","probes":[{"ref":"U1"}]}]})");
    CHECK_FALSE(kr::check_thermal_validation_regression(s_missing, base_badprobe.string(), 0.25, diff));

    // Extreme radiative power triggers 64-round non-convergence ("oscillating") disqualification.
    kr::ThermalValidationCaseSpec osc_spec = valid_spec;
    osc_spec.board.heat_sources[0].power_w = 5000.0;
    osc_spec.options.surface_loss = kr::NaturalSurfaceLoss{kr::BoardOrientation::Vertical, 1.0, 0.0};
    const auto osc_res = kr::run_thermal_validation_case(osc_spec);
    CHECK_FALSE(osc_res.converged);
    CHECK((osc_res.oscillating || osc_res.failed));
}

TEST_CASE("ThermalValidation: check each measured junction against 10% of its rise",
          "[thermal_validation][item303]") {
    std::vector<kr::ThermalValidationCaseSpec> specs;
    std::string error;
    REQUIRE(kr::load_thermal_validation_suite(fixtures_root(), specs, error));
    std::map<std::string, std::vector<std::string>> outside;
    int count = 0;
    for (const auto& spec : specs) {
        if (spec.category != "measured_validation") continue;
        const auto result = kr::run_thermal_validation_case(spec);
        INFO(spec.id << " " << result.termination_reason);
        REQUIRE(result.converged);
        REQUIRE(result.energy_balance_rel_err < 1e-9);
        auto& misses = outside[spec.id];
        for (const auto& probe : result.probes) {
            ++count;
            REQUIRE(probe.measured_rise_k > 0.0);
            REQUIRE(std::isfinite(probe.signed_error_c));
            if (std::abs(probe.signed_error_c) > 0.10 * probe.measured_rise_k) {
                misses.push_back(probe.ref);
            }
        }
    }
    // Item 303 is open. Track each miss separately from the 0.25 K drift check.
    // Review changes in either direction against the measured temperatures.
    const std::map<std::string, std::vector<std::string>> known_misses{
        {"eveloy_so8_jesd51_3_1s0p", {"U1"}},
        {"eveloy_so8_jesd51_7_2s2p", {"U1"}},
        {"eveloy_stage1_pqfp160_h", {}},
        {"eveloy_stage3_15pqfp_array", {"L", "M", "N", "O"}},
    };
    CHECK(count == 18);
    CHECK(outside == known_misses);
}
