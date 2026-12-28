// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
//
// Forced-air cooling comparison against primary-source wind-tunnel measurements
// from Eveloy (2003), DCU DORAS record 17432 (CC BY-NC-ND 3.0), for Plan Item 304.

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <locale>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "test_environment.hpp"
#include "kr/thermal_airflow.hpp"
#include "kr/thermal_dc.hpp"
#include "kr/thermal_validation.hpp"

using Catch::Approx;
using Catch::Matchers::ContainsSubstring;

namespace {

constexpr double kValidationRiseLimitPct = 15.0;
constexpr double kRegressionDriftLimitK = 0.25;

std::string forced_air_fixtures_root() {
    return std::string(KR_SOURCE_DIR) + "/tests/fixtures/thermal_forced_air";
}

std::string forced_air_baseline_path() {
    return std::string(KR_SOURCE_DIR) +
           "/bench/sweeps/2026-12-25_item304-forced-air/results.json";
}

std::string read_text(const std::string& path) {
    std::ifstream ifs(path, std::ios::binary);
    REQUIRE(ifs.good());
    std::ostringstream ss;
    ss << ifs.rdbuf();
    return ss.str();
}

void write_text(const std::filesystem::path& path, const std::string& content) {
    if (!path.parent_path().empty()) {
        std::filesystem::create_directories(path.parent_path());
    }
    std::ofstream ofs(path, std::ios::binary);
    REQUIRE(ofs.good());
    ofs << content;
}

struct ForcedAirProbeMeasurement {
    std::string ref;
    double measured_c = 0.0;
    double uncertainty_c = 0.0;
};

struct ForcedAirRunSpec {
    std::string id;
    std::string title;
    std::string board_id;
    std::string source_table;
    double air_speed_m_s = 0.0;
    double air_angle_deg = 0.0;
    double air_channel_height_m = 0.010;
    double ambient_c = 20.0;
    std::string single_powered_ref;  // If non-empty, only this ref has 3.0 W; others set to 0 W.
    std::vector<ForcedAirProbeMeasurement> probes;
};

struct ForcedAirProbeEval {
    std::string ref;
    double measured_c = 0.0;
    double predicted_c = 0.0;
    double measured_rise_k = 0.0;
    double predicted_rise_k = 0.0;
    double signed_error_c = 0.0;
    double pct_of_rise = 0.0;
    double uncertainty_c = 0.0;
};

struct ForcedAirRunResult {
    std::string id;
    std::string title;
    std::string source_table;
    double air_speed_m_s = 0.0;
    double air_angle_deg = 0.0;
    double air_channel_height_m = 0.0;
    double ambient_c = 0.0;
    bool converged = false;
    int rounds = 0;
    double surface_residual_c = 0.0;
    double energy_balance_rel_err = 0.0;
    double air_energy_balance_rel_err = 0.0;
    double max_abs_pct_of_rise = 0.0;
    double mean_abs_pct_of_rise = 0.0;
    bool within_15_pct = false;
    std::vector<ForcedAirProbeEval> probes;
};

std::map<std::string, kr::ThermalValidationCaseSpec> load_board_map() {
    std::vector<kr::ThermalValidationCaseSpec> specs;
    std::string err;
    REQUIRE(kr::load_thermal_validation_suite(forced_air_fixtures_root(), specs, err));
    REQUIRE(err.empty());
    std::map<std::string, kr::ThermalValidationCaseSpec> by_id;
    for (auto& s : specs) {
        by_id.emplace(s.id, std::move(s));
    }
    return by_id;
}

ForcedAirRunResult run_forced_air_case(
    const std::map<std::string, kr::ThermalValidationCaseSpec>& boards,
    const ForcedAirRunSpec& run) {
    const auto bit = boards.find(run.board_id);
    REQUIRE(bit != boards.end());

    kr::ThermalValidationCaseSpec spec = bit->second;
    spec.board.materials.ambient_c = run.ambient_c;
    if (!run.single_powered_ref.empty()) {
        for (auto& hs : spec.board.heat_sources) {
            hs.power_w = (hs.ref == run.single_powered_ref) ? 3.0 : 0.0;
        }
    }
    REQUIRE(spec.options.surface_loss.has_value());
    spec.options.surface_loss->air_speed_m_s = run.air_speed_m_s;
    spec.options.surface_loss->air_angle_deg = run.air_angle_deg;
    spec.options.surface_loss->air_channel_height_m = run.air_channel_height_m;
    spec.options.surface_loss->convection_mode = kr::ForcedAirConvectionMode::MixedWithNatural;

    const kr::ThermalSolveResult sol = kr::solve_thermal_steady(spec.board, spec.options);
    REQUIRE(sol.ok);
    REQUIRE(sol.assumptions.surface_loss.has_value());
    REQUIRE(sol.assumptions.forced_air.has_value());

    const auto& fa = *sol.assumptions.forced_air;
    CHECK(fa.rounds > 0);
    CHECK(fa.residual_c <= 1e-6);
    CHECK(sol.energy_balance_rel_err < 1e-5);
    CHECK(fa.air_energy_balance_rel_err < 1e-5);
    CHECK(fa.disclaimer == kr::kForcedAirDisclaimer);
    REQUIRE(fa.scope_limits.size() == 2);
    CHECK(fa.scope_limits[0] == kr::kForcedAirLimitLaminarFlatBoard);
    CHECK(fa.scope_limits[1] == kr::kForcedAirLimitNoWake);

    std::map<std::string, std::size_t> idx_by_ref;
    for (std::size_t i = 0; i < spec.board.heat_sources.size(); ++i) {
        idx_by_ref[spec.board.heat_sources[i].ref] = i;
    }

    ForcedAirRunResult out;
    out.id = run.id;
    out.title = run.title;
    out.source_table = run.source_table;
    out.air_speed_m_s = run.air_speed_m_s;
    out.air_angle_deg = run.air_angle_deg;
    out.air_channel_height_m = run.air_channel_height_m;
    out.ambient_c = run.ambient_c;
    out.converged = sol.ok;
    out.rounds = fa.rounds;
    out.surface_residual_c = fa.residual_c;
    out.energy_balance_rel_err = sol.energy_balance_rel_err;
    out.air_energy_balance_rel_err = fa.air_energy_balance_rel_err;

    double sum_abs_pct = 0.0;
    for (const auto& p : run.probes) {
        const auto pit = idx_by_ref.find(p.ref);
        REQUIRE(pit != idx_by_ref.end());
        REQUIRE(pit->second < sol.packages.size());
        REQUIRE(sol.packages[pit->second].junction_rise_c.has_value());

        const double pred_rise = *sol.packages[pit->second].junction_rise_c;
        const double pred_c = run.ambient_c + pred_rise;
        const double meas_rise = p.measured_c - run.ambient_c;
        REQUIRE(meas_rise > 0.0);
        const double err_c = pred_c - p.measured_c;
        const double pct = 100.0 * err_c / meas_rise;

        ForcedAirProbeEval ev;
        ev.ref = p.ref;
        ev.measured_c = p.measured_c;
        ev.predicted_c = pred_c;
        ev.measured_rise_k = meas_rise;
        ev.predicted_rise_k = pred_rise;
        ev.signed_error_c = err_c;
        ev.pct_of_rise = pct;
        ev.uncertainty_c = p.uncertainty_c;

        out.max_abs_pct_of_rise = std::max(out.max_abs_pct_of_rise, std::abs(pct));
        sum_abs_pct += std::abs(pct);
        out.probes.push_back(std::move(ev));
    }
    REQUIRE_FALSE(out.probes.empty());
    out.mean_abs_pct_of_rise = sum_abs_pct / static_cast<double>(out.probes.size());
    out.within_15_pct = (out.max_abs_pct_of_rise <= kValidationRiseLimitPct);
    return out;
}

std::string format_forced_air_results_json(const std::vector<ForcedAirRunResult>& results) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << std::fixed;
    o << "{\n";
    o << "  \"item\": 304,\n";
    o << "  \"validation_status\": \"not_validated\",\n";
    o << "  \"rise_limit_pct\": 15.0,\n";
    o << "  \"primary_source\": \"Valerie C. Eveloy (2003), Ph.D. Thesis, Dublin City University, DORAS record 17432\",\n";
    o << "  \"licence\": \"CC BY-NC-ND 3.0\",\n";
    o << "  \"cases\": [\n";
    for (std::size_t i = 0; i < results.size(); ++i) {
        const auto& r = results[i];
        o << "    {\n";
        o << "      \"id\": \"" << r.id << "\",\n";
        o << "      \"title\": \"" << r.title << "\",\n";
        o << "      \"source_table\": \"" << r.source_table << "\",\n";
        o << "      \"air_speed_m_s\": " << std::setprecision(1) << r.air_speed_m_s << ",\n";
        o << "      \"air_angle_deg\": " << std::setprecision(1) << r.air_angle_deg << ",\n";
        o << "      \"air_channel_height_m\": " << std::setprecision(3) << r.air_channel_height_m << ",\n";
        o << "      \"ambient_c\": " << std::setprecision(1) << r.ambient_c << ",\n";
        o << "      \"converged\": " << (r.converged ? "true" : "false") << ",\n";
        o << "      \"rounds\": " << r.rounds << ",\n";
        o << "      \"surface_residual_c\": " << std::setprecision(9) << r.surface_residual_c << ",\n";
        o << "      \"energy_balance_rel_err\": " << std::setprecision(9) << r.energy_balance_rel_err << ",\n";
        o << "      \"air_energy_balance_rel_err\": " << std::setprecision(9) << r.air_energy_balance_rel_err << ",\n";
        o << "      \"max_abs_pct_of_rise\": " << std::setprecision(4) << r.max_abs_pct_of_rise << ",\n";
        o << "      \"mean_abs_pct_of_rise\": " << std::setprecision(4) << r.mean_abs_pct_of_rise << ",\n";
        o << "      \"within_15_pct\": " << (r.within_15_pct ? "true" : "false") << ",\n";
        o << "      \"probes\": [\n";
        for (std::size_t pi = 0; pi < r.probes.size(); ++pi) {
            const auto& p = r.probes[pi];
            o << "        {\"ref\": \"" << p.ref
              << "\", \"measured_c\": " << std::setprecision(2) << p.measured_c
              << ", \"predicted_c\": " << std::setprecision(4) << p.predicted_c
              << ", \"measured_rise_k\": " << std::setprecision(2) << p.measured_rise_k
              << ", \"predicted_rise_k\": " << std::setprecision(4) << p.predicted_rise_k
              << ", \"signed_error_c\": " << std::setprecision(4) << p.signed_error_c
              << ", \"pct_of_rise\": " << std::setprecision(4) << p.pct_of_rise
              << ", \"uncertainty_c\": " << std::setprecision(2) << p.uncertainty_c
              << "}" << (pi + 1 < r.probes.size() ? ",\n" : "\n");
        }
        o << "      ]\n";
        o << "    }" << (i + 1 < results.size() ? ",\n" : "\n");
    }
    o << "  ]\n";
    o << "}\n";
    return o.str();
}

kr::ThermalValidationSuiteResult to_validation_suite_result(
    const std::vector<ForcedAirRunResult>& results) {
    kr::ThermalValidationSuiteResult suite;
    for (const auto& r : results) {
        kr::ThermalValidationCaseResult c;
        c.id = r.id;
        c.title = r.title;
        c.category = "measured_validation";
        c.converged = r.converged;
        c.termination_reason = r.converged ? "converged" : "failed";
        for (const auto& p : r.probes) {
            kr::ThermalValidationProbeResult pr;
            pr.ref = p.ref;
            pr.quantity = "junction_temp_c";
            pr.measured_c = p.measured_c;
            pr.predicted_c = p.predicted_c;
            pr.signed_error_c = p.signed_error_c;
            pr.uncertainty_c = p.uncertainty_c;
            pr.measured_rise_k = p.measured_rise_k;
            pr.predicted_rise_k = p.predicted_rise_k;
            c.probes.push_back(std::move(pr));
        }
        suite.cases.push_back(std::move(c));
    }
    return suite;
}

std::vector<ForcedAirRunSpec> all_forced_air_specs() {
    return {
        // Control cases that sit within 15% of measured rise:
        {"semi_pqfp160_1ms", "SEMI G42-88 PQFP-160 Design II at 1.0 m/s",
         "eveloy_semi_g42_88_pqfp160_forced", "Eveloy (2003) Table 3.13, p. 53",
         1.0, 90.0, 0.062, 17.0, "", {{"U1", 67.3, 0.6}}},
        {"semi_pqfp160_2ms", "SEMI G42-88 PQFP-160 Design II at 2.0 m/s",
         "eveloy_semi_g42_88_pqfp160_forced", "Eveloy (2003) Table 3.13, p. 53",
         2.0, 90.0, 0.062, 17.0, "", {{"U1", 58.8, 0.6}}},
        {"so8_1s0p_2ms", "SO-8 on EIA/JESD51-3 (1s0p) at 2.0 m/s",
         "eveloy_so8_jesd51_3_1s0p_forced", "Eveloy (2003) Table 3.19, p. 86",
         2.0, 90.0, 0.150, 20.0, "", {{"U1", 100.2, 0.8}}},
        {"so8_1s0p_5ms", "SO-8 on EIA/JESD51-3 (1s0p) at 5.0 m/s",
         "eveloy_so8_jesd51_3_1s0p_forced", "Eveloy (2003) Table 3.19, p. 86",
         5.0, 90.0, 0.150, 20.0, "", {{"U1", 88.6, 0.7}}},
        {"so8_2s2p_2ms", "SO-8 on EIA/JESD51-7 (2s2p) at 2.0 m/s",
         "eveloy_so8_jesd51_7_2s2p_forced", "Eveloy (2003) Table 3.19, p. 86",
         2.0, 90.0, 0.150, 20.0, "", {{"U1", 77.2, 0.6}}},
        {"so8_2s2p_5ms", "SO-8 on EIA/JESD51-7 (2s2p) at 5.0 m/s",
         "eveloy_so8_jesd51_7_2s2p_forced", "Eveloy (2003) Table 3.19, p. 86",
         5.0, 90.0, 0.150, 20.0, "", {{"U1", 74.3, 0.5}}},

        // Cases exceeding the 15% temperature-rise limit:
        {"semi_pqfp160_4ms", "SEMI G42-88 PQFP-160 Design II at 4.0 m/s",
         "eveloy_semi_g42_88_pqfp160_forced", "Eveloy (2003) Table 3.13, p. 53",
         4.0, 90.0, 0.062, 17.0, "", {{"U1", 48.2, 0.6}}},
        {"stage1_pqfp160_h_2ms", "Stage 1 single PQFP-160 H on 233 x 178 mm board at 2.0 m/s",
         "eveloy_stage1_pqfp160_h_forced", "Eveloy (2003) Table 3.5, p. 48",
         2.0, 0.0, 0.245, 19.6, "", {{"H", 65.6, 0.4}}},
        {"stage1_pqfp160_h_4ms", "Stage 1 single PQFP-160 H on 233 x 178 mm board at 4.0 m/s",
         "eveloy_stage1_pqfp160_h_forced", "Eveloy (2003) Table 3.5, p. 48",
         4.0, 0.0, 0.245, 19.6, "", {{"H", 58.2, 0.4}}},
        {"stage2_pqfp160_h_wake_2ms", "Stage 2 PQFP-160 H with unpowered upstream parts at 2.0 m/s",
         "eveloy_stage1_pqfp160_h_forced", "Eveloy (2003) Table 3.5, p. 48",
         2.0, 0.0, 0.245, 19.6, "", {{"H", 62.6, 0.4}}},
        {"stage2_pqfp160_h_wake_4ms", "Stage 2 PQFP-160 H with unpowered upstream parts at 4.0 m/s",
         "eveloy_stage1_pqfp160_h_forced", "Eveloy (2003) Table 3.5, p. 48",
         4.0, 0.0, 0.245, 19.6, "", {{"H", 54.2, 0.4}}},
        {"stage3_indiv_f_2ms", "Stage 3 individually powered leading-edge F at 2.0 m/s",
         "eveloy_stage3_15pqfp_array_forced", "Eveloy (2003) Table 3.6, p. 49",
         2.0, 0.0, 0.245, 15.8, "F", {{"F", 57.0, 0.4}}},
        {"stage3_indiv_h_2ms", "Stage 3 individually powered centre H at 2.0 m/s",
         "eveloy_stage3_15pqfp_array_forced", "Eveloy (2003) Table 3.6, p. 49",
         2.0, 0.0, 0.245, 15.8, "H", {{"H", 60.2, 0.4}}},
        {"stage3_indiv_j_2ms", "Stage 3 individually powered trailing-edge J at 2.0 m/s",
         "eveloy_stage3_15pqfp_array_forced", "Eveloy (2003) Table 3.6, p. 49",
         2.0, 0.0, 0.245, 15.8, "J", {{"J", 60.7, 0.4}}},
        {"stage3_indiv_f_4ms", "Stage 3 individually powered leading-edge F at 4.0 m/s",
         "eveloy_stage3_15pqfp_array_forced", "Eveloy (2003) Table 3.7, p. 49",
         4.0, 0.0, 0.245, 15.8, "F", {{"F", 48.7, 0.4}}},
        {"stage3_indiv_h_4ms", "Stage 3 individually powered centre H at 4.0 m/s",
         "eveloy_stage3_15pqfp_array_forced", "Eveloy (2003) Table 3.7, p. 49",
         4.0, 0.0, 0.245, 15.8, "H", {{"H", 52.4, 0.4}}},
        {"stage3_indiv_j_4ms", "Stage 3 individually powered trailing-edge J at 4.0 m/s",
         "eveloy_stage3_15pqfp_array_forced", "Eveloy (2003) Table 3.7, p. 49",
         4.0, 0.0, 0.245, 15.8, "J", {{"J", 51.9, 0.4}}},
        {"stage3_simult_15pqfp_4ms", "Stage 3 fifteen PQFP-160 simultaneously powered at 4.0 m/s",
         "eveloy_stage3_15pqfp_array_forced", "Eveloy (2003) Table 3.8, p. 50",
         4.0, 0.0, 0.245, 13.2, "",
         {{"A", 47.6, 0.4}, {"B", 44.8, 0.4}, {"C", 48.6, 0.4}, {"D", 50.3, 0.4},
          {"E", 51.0, 0.4}, {"F", 48.4, 0.4}, {"G", 53.2, 0.4}, {"H", 57.4, 0.4},
          {"I", 57.8, 0.4}, {"J", 59.0, 0.4}, {"K", 47.5, 0.4}, {"L", 45.1, 0.4},
          {"N", 48.4, 0.4}, {"O", 50.3, 0.4}}},
    };
}

}  // namespace

TEST_CASE("ForcedAirValidation: Eveloy 2003 forced-air fixtures load with provenance and licence",
          "[thermal_forced_air][thermal_airflow][item304]") {
    const std::string prov_text = read_text(forced_air_fixtures_root() + "/PROVENANCE.json");
    CHECK_THAT(prov_text, ContainsSubstring("CC BY-NC-ND 3.0"));
    CHECK_THAT(prov_text, ContainsSubstring("https://doras.dcu.ie/17432/"));
    CHECK_THAT(prov_text, ContainsSubstring("not validated"));

    std::vector<kr::ThermalValidationCaseSpec> specs;
    std::string err;
    REQUIRE(kr::load_thermal_validation_suite(forced_air_fixtures_root(), specs, err));
    REQUIRE(err.empty());
    REQUIRE(specs.size() == 5);
    for (const auto& s : specs) {
        std::string perr;
        CHECK(s.provenance.complete(perr));
        CHECK_FALSE(s.calibration_only);
        CHECK_FALSE(s.plausibility_only);
        CHECK(s.options.surface_loss.has_value());
    }
}

TEST_CASE("ForcedAirValidation: within-15-percent control cases at 1, 2 and 5 m/s",
          "[thermal_forced_air][thermal_airflow][item304]") {
    const auto boards = load_board_map();
    const auto all_specs = all_forced_air_specs();

    // First six cases are SEMI 1/2 m/s and SO-8 1s0p/2s2p at 2/5 m/s.
    for (std::size_t i = 0; i < 6; ++i) {
        const ForcedAirRunResult res = run_forced_air_case(boards, all_specs[i]);
        INFO("case=" << res.id << " max_abs_pct=" << res.max_abs_pct_of_rise);
        CHECK(res.converged);
        CHECK(res.within_15_pct);
        CHECK(res.max_abs_pct_of_rise < kValidationRiseLimitPct);
    }

    // Deterministic repeatability on SEMI 1.0 m/s.
    const ForcedAirRunResult r1 = run_forced_air_case(boards, all_specs[0]);
    const ForcedAirRunResult r2 = run_forced_air_case(boards, all_specs[0]);
    CHECK(r1.probes[0].predicted_c == r2.probes[0].predicted_c);
    CHECK(r1.rounds == r2.rounds);
}

TEST_CASE("ForcedAirValidation: 4 m/s and 233 mm boards exceed 15 percent rise limit",
          "[thermal_forced_air][thermal_airflow][item304]") {
    const auto boards = load_board_map();
    const auto all_specs = all_forced_air_specs();

    std::vector<ForcedAirRunResult> results;
    results.reserve(all_specs.size());
    for (const auto& s : all_specs) {
        results.push_back(run_forced_air_case(boards, s));
    }

    if (const auto dump_path = krtest::environment("KR_DUMP_THERMAL_FORCED_AIR_JSON");
        dump_path && !dump_path->empty()) {
        write_text(*dump_path, format_forced_air_results_json(results));
    }

    std::map<std::string, const ForcedAirRunResult*> by_id;
    for (const auto& r : results) by_id[r.id] = &r;

    // 4.0 m/s fails the 15% temperature-rise limit on every PQFP-160 board, including
    // single-part boards with no upstream wake.
    CHECK_FALSE(by_id["semi_pqfp160_4ms"]->within_15_pct);
    CHECK(by_id["semi_pqfp160_4ms"]->max_abs_pct_of_rise > 20.0);
    CHECK_FALSE(by_id["stage1_pqfp160_h_2ms"]->within_15_pct);
    CHECK_FALSE(by_id["stage1_pqfp160_h_4ms"]->within_15_pct);
    CHECK_FALSE(by_id["stage3_indiv_j_2ms"]->within_15_pct);
    CHECK_FALSE(by_id["stage3_indiv_f_4ms"]->within_15_pct);
    CHECK_FALSE(by_id["stage3_indiv_h_4ms"]->within_15_pct);
    CHECK_FALSE(by_id["stage3_indiv_j_4ms"]->within_15_pct);
    CHECK_FALSE(by_id["stage3_simult_15pqfp_4ms"]->within_15_pct);
    CHECK(by_id["stage3_simult_15pqfp_4ms"]->max_abs_pct_of_rise > 60.0);

    // Stage 2 vs Stage 1 wake evidence: unpowered upstream parts cooled H by 3.0 K (2 m/s)
    // and 4.0 K (4 m/s) in measurement, whereas the flat-plate model predicts identical
    // temperatures and overpredicts both Stage 1 and Stage 2.
    const auto* st1_2 = by_id["stage1_pqfp160_h_2ms"];
    const auto* st2_2 = by_id["stage2_pqfp160_h_wake_2ms"];
    const auto* st1_4 = by_id["stage1_pqfp160_h_4ms"];
    const auto* st2_4 = by_id["stage2_pqfp160_h_wake_4ms"];
    CHECK(st2_2->probes[0].measured_c == Approx(st1_2->probes[0].measured_c - 3.0));
    CHECK(st2_4->probes[0].measured_c == Approx(st1_4->probes[0].measured_c - 4.0));
    CHECK(st2_2->probes[0].predicted_c == st1_2->probes[0].predicted_c);
    CHECK(st2_4->probes[0].predicted_c == st1_4->probes[0].predicted_c);
    CHECK(st2_2->probes[0].signed_error_c > st1_2->probes[0].signed_error_c + 2.5);
    CHECK(st2_4->probes[0].signed_error_c > st1_4->probes[0].signed_error_c + 3.5);

    // Regression band against the recorded Item 304 baseline JSON.
    const auto suite = to_validation_suite_result(results);
    std::string diff;
    const bool within_band = kr::check_thermal_validation_regression(
        suite, forced_air_baseline_path(), kRegressionDriftLimitK, diff);
    INFO(diff);
    REQUIRE(within_band);
}

TEST_CASE("ForcedAirValidation: coupled forced-air JSON report states unvalidated simulation",
          "[thermal_forced_air][thermal_airflow][item304]") {
    const auto boards = load_board_map();
    kr::ThermalValidationCaseSpec spec = boards.at("eveloy_semi_g42_88_pqfp160_forced");
    spec.options.surface_loss->air_speed_m_s = 2.0;
    spec.options.surface_loss->air_angle_deg = 90.0;
    spec.options.surface_loss->air_channel_height_m = 0.062;
    spec.options.surface_loss->convection_mode = kr::ForcedAirConvectionMode::MixedWithNatural;

    const kr::ThermalDcReport rep = kr::solve_coupled_thermal_dc(spec.board, spec.options);
    REQUIRE(rep.ok);
    REQUIRE(rep.assumptions.forced_air.has_value());
    const std::string json = rep.to_json();
    CHECK_THAT(json, ContainsSubstring("\"forced_air\":"));
    CHECK_THAT(json, ContainsSubstring(kr::kForcedAirDisclaimer));
    CHECK_THAT(json, ContainsSubstring(kr::kForcedAirLimitLaminarFlatBoard));
    CHECK_THAT(json, ContainsSubstring(kr::kForcedAirLimitNoWake));
    CHECK(json.find("\"pass\":") == std::string::npos);
}
