// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Thermal-aware placement term: superposed unit-heat impulse-response kernel,
// periodic full-3D solver correction, hard-constraint-preserving thermal refinement,
// thermal-weight trade-off sweep, and 20-candidate ranking benchmark (plan item 48 / Step T7).
//
// Conventions:
//  * All spatial coordinates and lengths are in micrometres (double), Y axis up.
//  * Powers are in Watts (W), temperatures and rises in degrees Celsius (C),
//    film coefficients in W/(m^2*K).
//  * Ranking-only (decision 39): every predicted temperature is explicitly flagged
//    `simulated = true` and carries `kThermalDcDisclaimer`
//    ("simulation, not validated against a measurement"). Nothing is reported as a
//    measured temperature.
//  * Strict cross-platform and thread-count determinism (1t == 4t == 8t bit-identical):
//    canonical ascending refdes ordering, sequential 0..N-1 summation per target part
//    (no parallel floating-point reduction), explicit SplitMix64 PRNG and FNV-1a/mix64
//    hashing, -ffp-contract=off safe arithmetic, and std::locale::classic() JSON output.
//  * Exact zero-power invariance: when every part has power_w == 0 (or thermal_weight == 0),
//    place_board_with_thermals() delegates directly to item 46's place_board() and returns
//    a byte-for-byte identical placement.

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "kr/geometry.hpp"
#include "kr/placer.hpp"
#include "kr/thermal_dc.hpp"

namespace kr {

inline constexpr int kThermalPlacementReportSchemaVersion = 1;

// Pessimistic still-air natural-convection film coefficient for ranking-only placement
// (plan item 48 / decision 39 / Incropera & DeWitt lower bound: 5.0 W/(m^2*K)).
inline constexpr double kThermalPlacementPessimisticFilmWPerM2K = 5.0;

// ---------------------------------------------------------------------------
// Input specifications
// ---------------------------------------------------------------------------

struct ThermalPartSpec {
    std::string ref;
    double power_w = 0.0;
    // Ambient temperature override (C); when unset, uses ThermalPlacementOptions::ambient_temp_c.
    std::optional<double> ambient_temp_c;
    // Explicit temperature limit (C) from part data / derating. Never guessed from refdes or kind.
    std::optional<double> temp_limit_c;
    // Safety margin below temp_limit_c (C, >= 0). Penalty activates sharply above (limit - margin).
    double margin_c = 5.0;
    // Optional package heat footprint area (mm^2, > 0). When unset, uses the part's world courtyard.
    std::optional<double> package_area_mm2;
    // Optional package junction-to-ambient thermal resistance (C/W, >= 0).
    std::optional<double> theta_ja_c_per_w;
    bool power_specified = false;  // Keep a zero-watt probe when a load was specified.
    PackageThermalData package{};
    std::string uuid{};  // Optional footprint UUID (or fallback key) when resolved from a board.
};

struct ThermalPlacementCopperModel {
    ThermalDcStackup stackup = ThermalDcStackup::make_uniform(2, 35.0, 1600.0);
    // Stated assumed copper fill fraction in [0, 1] per layer when that layer has no explicit
    // copper geometry below. Empty defaults to 0.5 on every layer.
    std::vector<double> layer_copper_fill_fraction;
    // Optional existing board copper (planes/pours, tracks, pads, vias, fixed-temp boundaries).
    // Layers that carry explicit pours, tracks, or pads use their real copper geometry verbatim.
    std::vector<CopperPour> pours;
    std::vector<CopperTrack> tracks;
    std::vector<CopperPad> pads;
    std::vector<CopperVia> vias;
    std::vector<FixedTempBoundary> fixed_temps;
    // Part poses in the board frame at the time of the copper snapshot.
    std::map<std::string, Transform> pad_poses{};
};

struct ThermalPlacementOptions {
    // Ranking-only pessimistic natural-convection film coefficient (W/(m^2*K)) and ambient (C).
    double film_coeff_w_m2k = kThermalPlacementPessimisticFilmWPerM2K;
    double ambient_temp_c = 25.0;

    // Combined objective minimized during legal thermal refinement:
    //   wirelength_weight * (HPWL_um / 1000.0) + thermal_weight * thermal_penalty.
    double wirelength_weight = 1.0;
    double thermal_weight = 1.0;
    // Mutual heat-spreading weight applied to powered parts (drives hot sources apart).
    double spreading_weight = 0.5;
    // Penalty scale for approaching/exceeding (temp_limit_c - margin_c).
    double limit_violation_weight = 1.0;
    // Soft pre-margin approach ramp width below (temp_limit_c - margin_c) in C.
    double limit_approach_band_c = 5.0;

    // Periodic full-solver correction schedule and refinement pass limits.
    int full_solve_every_k_steps = 4;
    int max_thermal_passes = 12;
    int max_swap_candidates_per_part = 16;

    // Item 45 3D thermal solver grid settings used for kernel construction & periodic full solves.
    double thermal_cell_size_um = 2000.0;
    int max_cells_per_layer = 4000;
    bool auto_coarsen = true;
    int max_pcg_iters = 5000;
    double pcg_rtol = 1e-8;
    // Dielectric sub-layer override for thick laminate (-1 inherits ThermalDcOptions default).
    int max_dielectric_sublayers = -1;
    double dielectric_sublayer_threshold_um = 400.0;

    // Deterministic worker thread count (1t == 4t == 8t bit-identical).
    int threads = 1;

    // Use the board outline, cutouts and fixed temperatures for the response samples.
    bool empirical_green = false;

    // Optional forced-air cooling for ranking-only placement (Plan Item 154).
    // Zero air speed reproduces still-air placement bit for bit.
    double air_speed_m_s = 0.0;
    double air_angle_deg = 0.0;
    double air_channel_height_m = kDefaultAirChannelHeightM;

    // Leave this empty to omit heatsink and chassis contacts (Plan Item 169).
    std::optional<ThermalContactsConfig> thermal_contacts;
};

// ---------------------------------------------------------------------------
// Superposed unit-heat thermal kernel & periodic full-solver correction
// ---------------------------------------------------------------------------

struct ThermalPlacementKernel {
    bool ok = false;
    bool simulated = true;
    std::string error;
    std::string disclaimer = kThermalDcDisclaimer;

    Box domain_um;
    int nx = 0;
    int ny = 0;
    int num_layers = 0;
    double dx_um = 0.0;
    double dy_um = 0.0;
    int center_ix = 0;
    int center_iy = 0;
    Vec2 center_um{0.0, 0.0};

    double film_coeff_w_m2k = kThermalPlacementPessimisticFilmWPerM2K;
    double ambient_temp_c = 25.0;
    double decay_length_um = 25000.0;
    double board_avg_rise_c_per_w = 0.0;
    double peak_self_rise_c_per_w = 0.0;
    std::vector<double> layer_fill_used;
    std::vector<bool> layer_used_explicit_copper;

    // Optional normalized local lateral sheet conductance map K_sheet(x,y) / K_avg on the
    // board grid (populated when any layer has explicit uneven copper pours/tracks).
    int cond_nx = 0;
    int cond_ny = 0;
    bool has_uneven_copper = false;
    std::vector<double> local_k_norm;

    // Unit-heat (1 W) impulse response fields (C/W) on the solver grid (iy * nx + ix).
    std::vector<double> front_to_front;
    std::vector<double> front_to_back;
    std::vector<double> back_to_front;
    std::vector<double> back_to_back;

    struct GreenSample {
        Vec2 source_um;
        int layer;
        ThermalSolveResult response;
    };
    ThermalSolveResult zero_load;
    std::vector<GreenSample> green_samples;

    // Deterministic bilinear lookup with smooth healing-length far-field decay (C/W).
    double sample_rise_c_per_w(PlacerSide source_side, PlacerSide observer_side,
                               Vec2 delta_um) const;
    // Normalized local lateral sheet conductance factor at board coordinate pos_um (1.0 if uniform).
    double sample_local_k_norm(Vec2 pos_um) const;
};

struct FullSolveCorrection {
    bool valid = false;
    bool simulated = true;
    int full_solve_count = 0;
    int step_at_last_solve = 0;

    // Parallel vectors indexed in canonical ascending refdes order (0..N-1).
    std::vector<std::string> canonical_refs;
    std::vector<std::string> canonical_keys{};
    std::vector<double> kernel_rise_c;
    std::vector<double> full_rise_c;
    std::vector<PackageThermalResult> packages;
    std::vector<double> residual_c;  // full_rise_c[i] - kernel_rise_c[i]
    std::optional<ThermalContactsReport> contacts_report;

    double max_abs_error_c = 0.0;
    double rms_error_c = 0.0;
};

// ---------------------------------------------------------------------------
// Evaluation, placement report, trade-off sweep, and ranking correlation
// ---------------------------------------------------------------------------

struct ThermalPartEval {
    std::string ref;
    PlacerSide side = PlacerSide::Front;
    Vec2 pos_um{0.0, 0.0};
    double power_w = 0.0;
    double ambient_temp_c = 25.0;
    bool simulated = true;

    double self_rise_c = 0.0;
    double neighbor_rise_c = 0.0;
    double kernel_rise_c = 0.0;
    double residual_offset_c = 0.0;
    double predicted_rise_c = 0.0;
    double predicted_temp_c = 25.0;
    double full_solver_rise_c = 0.0;
    double full_solver_temp_c = 25.0;
    std::optional<PackageThermalResult> package;

    std::optional<double> limit_c;
    double margin_c = 0.0;
    double margin_violation_c = 0.0;  // max(0, predicted_temp_c - (limit_c - margin_c))
    double limit_violation_c = 0.0;   // max(0, predicted_temp_c - limit_c)
    std::string uuid{};
};

struct ThermalSuperpositionResult {
    bool ok = false;
    bool simulated = true;
    std::string error;
    std::string disclaimer = kThermalDcDisclaimer;

    // Ordered in canonical ascending refdes order (0..N-1).
    std::vector<ThermalPartEval> parts;
    double peak_rise_c = 0.0;
    double peak_limited_rise_c = 0.0;
    double max_margin_violation_c = 0.0;
    double thermal_penalty = 0.0;
    std::uint64_t deterministic_hash = 0;
};

struct ThermalPlacementReport {
    int schema_version = kThermalPlacementReportSchemaVersion;
    bool ok = false;
    bool simulated = true;
    bool used_zero_power_fast_path = false;
    std::string error;
    std::string disclaimer = kThermalDcDisclaimer;

    double film_coeff_w_m2k = kThermalPlacementPessimisticFilmWPerM2K;
    double ambient_temp_c = 25.0;
    double wirelength_weight = 1.0;
    double thermal_weight = 1.0;
    int threads = 1;

    double initial_hpwl_um = 0.0;
    double hpwl_um = 0.0;
    double initial_peak_rise_c = 0.0;
    double final_peak_rise_c = 0.0;
    double initial_peak_limited_rise_c = 0.0;
    double final_peak_limited_rise_c = 0.0;
    double initial_thermal_penalty = 0.0;
    double final_thermal_penalty = 0.0;

    double kernel_vs_full_max_err_c = 0.0;
    double kernel_vs_full_rms_err_c = 0.0;
    int full_solves_run = 0;
    int thermal_passes_run = 0;
    int moves_accepted = 0;
    int swaps_accepted = 0;
    int rotations_accepted = 0;

    std::uint64_t deterministic_hash = 0;
    PlacerReport placer_report;
    PlacerLegalityReport legality;
    std::vector<ThermalPartEval> parts;
    std::optional<ThermalContactsReport> contacts_report;

    // Locale-independent deterministic JSON report (std::locale::classic()).
    std::string to_json() const;
};

struct ThermalPlacementResult {
    bool ok = false;
    PlacerBoard board;
    ThermalPlacementReport report;
    ThermalPlacementKernel kernel;
    FullSolveCorrection final_correction;
};

struct ThermalTradeoffPoint {
    double thermal_weight = 0.0;
    bool ok = false;
    bool legal = false;
    bool simulated = true;
    double hpwl_um = 0.0;
    double peak_all_rise_c = 0.0;
    double peak_limited_rise_c = 0.0;
    double max_margin_violation_c = 0.0;
    double kernel_vs_full_max_err_c = 0.0;
    std::uint64_t deterministic_hash = 0;
};

struct ThermalTradeoffSweepResult {
    bool ok = false;
    bool simulated = true;
    std::string error;
    std::string disclaimer = kThermalDcDisclaimer;
    std::vector<ThermalTradeoffPoint> points;

    // Locale-independent deterministic JSON report (std::locale::classic()).
    std::string to_json() const;
};

struct ThermalRankingCandidate {
    int candidate_index = 0;
    bool legal = false;
    double hpwl_um = 0.0;
    double kernel_score_c = 0.0;
    double full_solver_score_c = 0.0;
    double max_part_abs_err_c = 0.0;
    double rms_part_err_c = 0.0;
};

struct ThermalRankingCorrelationResult {
    bool ok = false;
    bool simulated = true;
    std::string error;
    std::string disclaimer = kThermalDcDisclaimer;

    int num_candidates = 0;
    double spearman_rho = 0.0;
    double max_temp_error_c = 0.0;
    double rms_temp_error_c = 0.0;
    double max_score_error_c = 0.0;
    std::vector<ThermalRankingCandidate> candidates;

    // Locale-independent deterministic JSON report (std::locale::classic()).
    std::string to_json() const;
};

// ---------------------------------------------------------------------------
// Public entry points
// ---------------------------------------------------------------------------

// Build a unit-heat (1 W) impulse-response thermal kernel directly from item 45's
// solve_thermal_steady() using the board's outline domain, stackup, copper model
// (explicit pours/copper if present, otherwise stated per-layer fill fraction),
// and pessimistic still-air film coefficient.
ThermalPlacementKernel build_thermal_placement_kernel(
    const PlacerBoard& board,
    const ThermalPlacementCopperModel& copper = {},
    const ThermalPlacementOptions& options = {});

// Evaluate every part's predicted temperature rise and thermal penalty by deterministic
// 2D superposition over canonical part order (0..N-1), optionally applying a
// FullSolveCorrection residual offset. Bit-identical across threads >= 1 and platforms.
ThermalSuperpositionResult evaluate_thermal_superposition(
    const PlacerBoard& board,
    const std::vector<ThermalPartSpec>& part_specs,
    const ThermalPlacementKernel& kernel,
    const ThermalPlacementOptions& options = {},
    const FullSolveCorrection* correction = nullptr);

// Run item 45's full 3D steady-state thermal solver on a placed board and part power specs.
ThermalSolveResult solve_placement_thermal_full(
    const PlacerBoard& board,
    const std::vector<ThermalPartSpec>& part_specs,
    const ThermalPlacementCopperModel& copper = {},
    const ThermalPlacementOptions& options = {});

// Compute exact-minus-kernel residual correction delta_T_i = T_full_i - T_kernel_i
// using item 45's full 3D solver to remove edge and uneven-copper discrepancies.
FullSolveCorrection compute_full_solver_correction(
    const PlacerBoard& board,
    const std::vector<ThermalPartSpec>& part_specs,
    const ThermalPlacementKernel& kernel,
    const ThermalPlacementCopperModel& copper = {},
    const ThermalPlacementOptions& options = {},
    int step_index = 0,
    int prior_solve_count = 0);

// Full thermal-aware placement pipeline.
// When every part has power_w == 0 (or thermal_weight == 0), delegates directly to item 46's
// place_board() and returns a byte-for-byte identical placement.
ThermalPlacementResult place_board_with_thermals(
    const PlacerBoard& board,
    const std::vector<ThermalPartSpec>& part_specs,
    const FloorplanSpec& floorplan = {},
    const PlacerOptions& placer_options = {},
    const ThermalPlacementCopperModel& copper = {},
    const ThermalPlacementOptions& thermal_options = {});

// Exact Spearman rank correlation coefficient with fractional mid-ranks for ties.
double spearman_rank_correlation(
    const std::vector<double>& a,
    const std::vector<double>& b);

// Sweep thermal weights and record wirelength vs full-solver peak temperature rise at each point.
ThermalTradeoffSweepResult sweep_thermal_weight_tradeoff(
    const PlacerBoard& board,
    const std::vector<ThermalPartSpec>& part_specs,
    const std::vector<double>& thermal_weights,
    const FloorplanSpec& floorplan = {},
    const PlacerOptions& placer_options = {},
    const ThermalPlacementCopperModel& copper = {},
    const ThermalPlacementOptions& base_thermal_options = {});

// Generate `num_candidates` deterministic legal candidate placements, score each with both
// the bare superposed kernel and item 45's full 3D solver, and return exact Spearman rho
// plus max/RMS temperature error.
ThermalRankingCorrelationResult evaluate_kernel_ranking_correlation(
    const PlacerBoard& board,
    const std::vector<ThermalPartSpec>& part_specs,
    const FloorplanSpec& floorplan = {},
    const PlacerOptions& placer_options = {},
    const ThermalPlacementCopperModel& copper = {},
    const ThermalPlacementOptions& thermal_options = {},
    int num_candidates = 20,
    std::uint64_t seed = 1);

}  // namespace kr
