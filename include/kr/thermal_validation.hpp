// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Thermal solver validation against primary-source published measured boards
// and JEDEC package plausibility boards (Plan Item 155 / Decision 39).
//
// Rules enforced by this module:
//  * Every fixture carries explicit primary-source provenance (authors, year,
//    title, publication, pages, tables/figures, fitted inputs, and assumptions).
//  * Calibration-only cases (points to which any parameter was fitted) are
//    marked `calibration_only = true` and excluded from validation error scores.
//  * JEDEC datasheet theta_JA package boards are marked `plausibility_only = true`
//    and reported separately from hardware measurements.
//  * Failed or oscillating solver runs are disqualified and never qualify a score.
//  * Reports record signed simulation-minus-reference differences only; no
//    temperature is stated as a pass against a part limit (Decision 39).

#include <string>
#include <vector>

#include "kr/thermal_dc.hpp"

namespace kr {

inline constexpr const char* kThermalValidationNoPassNotice =
    "Published still-air board comparisons record signed differences (predicted minus reference) "
    "with package and natural-convection models enabled. No temperature is stated as a pass "
    "against a part limit.";

struct ThermalValidationProvenance {
    std::string authors;
    int year = 0;
    std::string title;
    std::string publication;
    std::string url_or_doc_id;
    std::string pages;
    std::string tables_and_figures;
    std::vector<std::string> fitted_parameters;
    std::vector<std::string> assumptions;

    bool complete(std::string& out_error) const;
};

struct ThermalValidationProbeSpec {
    std::string ref;
    std::string quantity;  // "junction_temp_c"
    double measured_c = 0.0;
    double uncertainty_c = 0.0;
};

struct ThermalValidationCaseSpec {
    std::string id;
    std::string title;
    std::string category;  // "measured_validation", "measured_calibration", "jedec_plausibility"
    bool calibration_only = false;
    bool plausibility_only = false;
    ThermalValidationProvenance provenance;
    ThermalDcBoard board;
    ThermalDcOptions options;
    std::vector<ThermalValidationProbeSpec> probes;
};

struct ThermalValidationProbeResult {
    std::string ref;
    std::string quantity;
    double measured_c = 0.0;
    double predicted_c = 0.0;
    double signed_error_c = 0.0;  // predicted_c - measured_c (K)
    double uncertainty_c = 0.0;
    double measured_rise_k = 0.0;
    double predicted_rise_k = 0.0;
};

struct ThermalValidationCaseResult {
    std::string id;
    std::string title;
    std::string category;
    bool calibration_only = false;
    bool plausibility_only = false;

    bool converged = false;
    bool failed = false;
    bool oscillating = false;
    std::string termination_reason;
    bool still_air_in_scope = true;
    std::vector<StillAirScopeExclusion> still_air_exclusions;

    double cell_size_um = 0.0;
    int nx = 0;
    int ny = 0;
    int num_layers = 0;
    int surface_rounds = 0;
    double surface_residual_c = 0.0;
    int pcg_iters = 0;
    double pcg_rel_residual = 0.0;
    double energy_balance_rel_err = 0.0;

    std::vector<ThermalValidationProbeResult> probes;
    std::string worst_probe_ref;
    double worst_abs_error_c = 0.0;
    double worst_signed_error_c = 0.0;
    double mae_c = 0.0;
    double rmse_c = 0.0;
    double mean_signed_error_c = 0.0;
};

struct ThermalValidationAggregate {
    int case_count = 0;
    int probe_count = 0;
    int excluded_calibration_cases = 0;
    int excluded_plausibility_cases = 0;
    int disqualified_runs = 0;
    std::string worst_case_id;
    std::string worst_probe_ref;
    double worst_abs_error_c = 0.0;
    double worst_signed_error_c = 0.0;
    double mae_c = 0.0;
    double rmse_c = 0.0;
    double mean_signed_error_c = 0.0;
};

struct ThermalValidationSuiteResult {
    std::string notice = kThermalValidationNoPassNotice;
    std::string forced_air_note;
    std::vector<ThermalValidationCaseResult> cases;
    std::vector<std::string> calibration_holdout_ids;
    ThermalValidationAggregate measured_validation;
    ThermalValidationAggregate jedec_plausibility;

    std::string to_json() const;
};

// Compact summary embedded in Item 45 thermal reports (Decision 39).
struct RecordedBoardComparison {
    std::string id;
    std::string source;
    int probe_count = 0;
    double mean_signed_error_c = 0.0;
    double mae_c = 0.0;
    double rmse_c = 0.0;
    double worst_signed_error_c = 0.0;
    std::string worst_probe;
};

struct RecordedPlausibilityComparison {
    std::string id;
    std::string source;
    double signed_error_c = 0.0;
};

struct ThermalValidationSummary {
    std::string notice = kThermalValidationNoPassNotice;
    std::vector<std::string> calibration_holdout_excluded;
    std::vector<RecordedBoardComparison> measured_boards;
    std::string jedec_plausibility_note;
    std::vector<RecordedPlausibilityComparison> jedec_plausibility_boards;
    std::string forced_air_note;

    std::string to_json() const;
};

// Load and validate the manifest and all board fixtures in `fixtures_dir`.
bool load_thermal_validation_suite(
    const std::string& fixtures_dir,
    std::vector<ThermalValidationCaseSpec>& out_cases,
    std::string& out_error);

// Execute one validation or plausibility case with both package nodes and
// natural convection/radiation active, disqualifying failed or oscillating runs.
ThermalValidationCaseResult run_thermal_validation_case(const ThermalValidationCaseSpec& spec);

// Aggregate a pre-computed list of case results, strictly enforcing calibration
// hold-out exclusion, plausibility separation, and failed/oscillating disqualification.
ThermalValidationSuiteResult summarize_thermal_validation_results(
    std::vector<ThermalValidationCaseResult> results);

// Run all loaded cases and build the full suite summary.
ThermalValidationSuiteResult run_thermal_validation_suite(
    const std::vector<ThermalValidationCaseSpec>& specs);

// Check that every converged probe's signed error stays within `max_drift_k`
// of the recorded baseline JSON, without asserting agreement with measurements.
bool check_thermal_validation_regression(
    const ThermalValidationSuiteResult& current,
    const std::string& baseline_json_path,
    double max_drift_k,
    std::string& out_diff);

// Return the recorded Item 155 validation comparison summary for Item 45 reports.
ThermalValidationSummary recorded_thermal_validation_summary();

}  // namespace kr
