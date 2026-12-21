// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Laminar flat-plate forced-air surface convection, streamwise air warming,
// and asymmetric forced-air placement scoring (Plan Item 154).
//
// Conventions:
//  * Board coordinates use micrometres (um); heat-transfer equations use metres (m).
//  * Air speed is in m/s. Zero air speed disables forced air completely.
//  * Flow angle is in degrees: 0 deg = +X, 90 deg = +Y, 180 deg = -X, 270 deg = -Y.
//  * Every report records the scope limits ("laminar flow over a flat board",
//    "no wake behind a tall part") and the simulated-temperature disclaimer.

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "kr/geometry.hpp"

namespace kr {

// Air properties near 300 K (matching the still-air surface model in thermal_dc).
inline constexpr double kForcedAirThermalConductivityWPerMK = 0.02624;  // W/(m*K)
inline constexpr double kForcedAirKinematicViscosityM2PerS = 15.89e-6;  // m^2/s
inline constexpr double kForcedAirPrandtl = 0.707;
inline constexpr double kForcedAirDensityKgPerM3 = 1.177;               // kg/m^3
inline constexpr double kForcedAirSpecificHeatJPerKgK = 1005.0;         // J/(kg*K)
inline constexpr double kDefaultAirChannelHeightM = 0.010;              // 10 mm per face

inline constexpr const char* kForcedAirLimitLaminarFlatBoard =
    "laminar flow over a flat board";
inline constexpr const char* kForcedAirLimitNoWake =
    "no wake behind a tall part";
inline constexpr const char* kForcedAirDisclaimer =
    "simulation, not validated against a measurement";

enum class ForcedAirConvectionMode {
    MixedWithNatural,  // Combine forced and natural convection: (h_forced^3 + h_nat^3)^(1/3).
    PureForced,        // Use the laminar flat-plate forced-convection equation only.
};

struct ForcedAirReport {
    double air_speed_m_s = 0.0;
    double air_angle_deg = 0.0;
    double air_channel_height_m = kDefaultAirChannelHeightM;
    ForcedAirConvectionMode convection_mode = ForcedAirConvectionMode::MixedWithNatural;

    double flow_length_m = 0.0;
    double reynolds_l = 0.0;
    double nusselt_avg_closed_form = 0.0;
    double mean_forced_conv_w_m2k = 0.0;
    double top_mean_conv_w_m2k = 0.0;
    double bot_mean_conv_w_m2k = 0.0;
    double top_mean_rad_w_m2k = 0.0;
    double bot_mean_rad_w_m2k = 0.0;
    double top_mean_air_rise_c = 0.0;
    double bot_mean_air_rise_c = 0.0;
    double max_air_temp_c = 0.0;

    double q_air_top_w = 0.0;
    double q_air_bot_w = 0.0;
    double q_air_total_w = 0.0;
    double air_energy_balance_rel_err = 0.0;

    int rounds = 0;
    double residual_c = 0.0;
    std::vector<std::string> scope_limits = {
        kForcedAirLimitLaminarFlatBoard,
        kForcedAirLimitNoWake,
    };
    std::string disclaimer = kForcedAirDisclaimer;

    std::string to_json() const;
};

struct ForcedAirGridLayout {
    int nx = 0;
    int ny = 0;
    double dx_m = 0.0;
    double dy_m = 0.0;
    double air_speed_m_s = 0.0;
    double air_angle_deg = 0.0;
    double air_channel_height_m = kDefaultAirChannelHeightM;
    double flow_length_m = 0.0;
    double cross_span_m = 0.0;
    double strip_width_m = 0.0;
    double strip_capacity_w_per_k = 0.0;
    double mean_forced_conv_w_m2k = 0.0;
    // Size nx * ny. Zero for exterior cells.
    std::vector<double> h_forced_w_m2k;
    // Size nx * ny. Streamwise distance from windward leading edge (m).
    std::vector<double> s_center_m;
    // Lateral flow strips, each holding active 2D cell indices in upstream-to-downstream order.
    std::vector<std::vector<std::size_t>> strips;
};

struct ForcedAirFaceMarchResult {
    std::vector<double> theta_air_c;  // Size nx * ny: equivalent cell air rise above ambient (K).
    double q_air_exit_w = 0.0;        // Leaving-air enthalpy gain on this face (W).
    double mean_air_rise_c = 0.0;     // Mean air rise over free active cells (K).
    double max_air_rise_c = 0.0;      // Maximum air rise over free active cells (K).
};

// Validate forced-air parameters. Reject negative or non-finite values.
bool validate_forced_air_params(
    double air_speed_m_s,
    double air_angle_deg,
    double air_channel_height_m,
    ForcedAirConvectionMode mode,
    std::string& out_error);

// Compute deterministic streamwise (u) and cross-stream (v) unit vectors.
// Exact multiples of 90 deg snap to {0, +1, -1} with no rounding drift.
void forced_air_unit_vectors(
    double air_angle_deg,
    Vec2& out_streamwise,
    Vec2& out_cross_stream);

// Closed-form laminar flat-plate Reynolds number, mean Nusselt number, and mean film coefficient.
double forced_air_reynolds(double air_speed_m_s, double length_m);
double forced_air_plate_nusselt_avg(double air_speed_m_s, double length_m);
double forced_air_plate_film_avg(double air_speed_m_s, double length_m);

// Exact integral average of local laminar flat-plate h_x = 0.332 * k * (U/nu)^(1/2) * Pr^(1/3) * x^(-1/2)
// across the streamwise interval [s0_m, s1_m] from the leading edge (s0_m >= 0, s1_m > s0_m).
double forced_air_interval_film_avg(double air_speed_m_s, double s0_m, double s1_m);

// Combine forced and natural convection coefficients according to mode.
double forced_air_combine_convection(
    double h_forced_w_m2k,
    double h_nat_w_m2k,
    ForcedAirConvectionMode mode);

// Build rotated streamwise intervals, cell-averaged laminar h_forced, and lateral air strips.
ForcedAirGridLayout build_forced_air_grid_layout(
    int nx,
    int ny,
    double dx_m,
    double dy_m,
    const std::vector<std::uint8_t>& in_board,
    double air_speed_m_s,
    double air_angle_deg,
    double air_channel_height_m);

// March air temperature along each lateral strip on one board face using exact cell NTU balance.
// Sum of g_conv_face[i] * (theta[offset + i] - theta_air_c[i]) over free active cells equals
// q_air_exit_w to floating-point rounding precision.
ForcedAirFaceMarchResult march_forced_air_face(
    const ForcedAirGridLayout& layout,
    const std::vector<double>& theta,
    std::size_t face_offset,
    const std::vector<std::uint8_t>& dir_mask,
    const std::vector<double>& g_conv_face);

// Initialize a ForcedAirReport with NaN metrics and rounds = 0 (used on early rejection).
ForcedAirReport init_forced_air_report(
    double air_speed_m_s,
    double air_angle_deg,
    double air_channel_height_m,
    ForcedAirConvectionMode mode);

// Effective mean convective film coefficient for forced-air placement kernel construction.
double forced_air_placement_film_w_m2k(
    const Box& domain_um,
    double air_speed_m_s,
    double air_angle_deg,
    double still_film_w_m2k);

// Leading-edge local convection self-heating factor in [0.70, 1.30] for a part footprint.
double forced_air_placement_self_factor(
    const Box& domain_um,
    const Box& part_footprint_um,
    double air_speed_m_s,
    double air_angle_deg);

// Asymmetric upstream-to-downstream warmed-air coupling (K/W) from source part to observer part.
// Returns 0 when air_speed_m_s <= 0 or when observer is not downstream of source.
double forced_air_placement_advection_c_per_w(
    Vec2 source_pos_um,
    const Box& source_fp_um,
    bool same_side,
    Vec2 observer_pos_um,
    const Box& observer_fp_um,
    double air_speed_m_s,
    double air_angle_deg,
    double air_channel_height_m);

}  // namespace kr
