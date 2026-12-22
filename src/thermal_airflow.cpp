// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/thermal_airflow.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <limits>
#include <locale>
#include <sstream>

namespace kr {

namespace {

constexpr double kPi = 3.141592653589793238462643383279502884;
constexpr double kUmToM = 1e-6;
constexpr double kMinLengthM = 1e-12;

bool is_finite_pos(double v) {
    return std::isfinite(v) && v > 0.0;
}

bool is_finite_nonneg(double v) {
    return std::isfinite(v) && v >= 0.0;
}

std::string json_escape(const std::string& s) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << '"';
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') {
            o << '\\' << static_cast<char>(c);
        } else if (c == '\n') {
            o << "\\n";
        } else if (c == '\r') {
            o << "\\r";
        } else if (c == '\t') {
            o << "\\t";
        } else if (c < 0x20u) {
            o << "\\u" << std::hex << std::setw(4) << std::setfill('0')
              << static_cast<int>(c) << std::dec;
        } else {
            o << static_cast<char>(c);
        }
    }
    o << '"';
    return o.str();
}

std::string json_num(double v, int prec = 9) {
    if (!std::isfinite(v)) return "null";
    if (std::abs(v) < 1e-15) v = 0.0;
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << std::setprecision(prec) << v;
    std::string s = o.str();
    if (s == "-0") s = "0";
    return s;
}

// Leading coefficient C_lam = 0.332 * k * sqrt(U / nu) * Pr^(1/3) so h_x = C_lam * x^(-1/2).
double laminar_plate_coeff(double air_speed_m_s) {
    if (!is_finite_pos(air_speed_m_s)) return 0.0;
    const double pr_cbrt = std::cbrt(kForcedAirPrandtl);
    return 0.332 * kForcedAirThermalConductivityWPerMK *
           std::sqrt(air_speed_m_s / kForcedAirKinematicViscosityM2PerS) * pr_cbrt;
}

void project_box_interval(const Box& box_um, Vec2 dir, double& out_min_m, double& out_max_m) {
    const double xs[2] = {box_um.x0 * kUmToM, box_um.x1 * kUmToM};
    const double ys[2] = {box_um.y0 * kUmToM, box_um.y1 * kUmToM};
    double lo = std::numeric_limits<double>::infinity();
    double hi = -std::numeric_limits<double>::infinity();
    for (int ix = 0; ix < 2; ++ix) {
        for (int iy = 0; iy < 2; ++iy) {
            const double p = xs[ix] * dir.x + ys[iy] * dir.y;
            if (p < lo) lo = p;
            if (p > hi) hi = p;
        }
    }
    out_min_m = lo;
    out_max_m = hi;
}

}  // namespace

bool validate_forced_air_params(
    double air_speed_m_s,
    double air_angle_deg,
    double air_channel_height_m,
    ForcedAirConvectionMode mode,
    std::string& out_error) {
    if (!is_finite_nonneg(air_speed_m_s)) {
        out_error = "air_speed_m_s must be finite and non-negative";
        return false;
    }
    if (!std::isfinite(air_angle_deg)) {
        out_error = "air_angle_deg must be finite";
        return false;
    }
    if (!is_finite_pos(air_channel_height_m)) {
        out_error = "air_channel_height_m must be finite and positive";
        return false;
    }
    if (mode != ForcedAirConvectionMode::MixedWithNatural &&
        mode != ForcedAirConvectionMode::PureForced) {
        out_error = "invalid forced-air convection mode";
        return false;
    }
    return true;
}

void forced_air_unit_vectors(
    double air_angle_deg,
    Vec2& out_streamwise,
    Vec2& out_cross_stream) {
    if (!std::isfinite(air_angle_deg)) {
        out_streamwise = {1.0, 0.0};
        out_cross_stream = {0.0, 1.0};
        return;
    }
    double norm_deg = std::fmod(air_angle_deg, 360.0);
    if (norm_deg < 0.0) norm_deg += 360.0;
    if (norm_deg >= 360.0) norm_deg = 0.0;

    // Snap exact cardinal angles to avoid trigonometric rounding drift in symmetry checks.
    constexpr double kSnapTol = 1e-12;
    if (std::abs(norm_deg - 0.0) <= kSnapTol || std::abs(norm_deg - 360.0) <= kSnapTol) {
        out_streamwise = {1.0, 0.0};
        out_cross_stream = {0.0, 1.0};
        return;
    }
    if (std::abs(norm_deg - 90.0) <= kSnapTol) {
        out_streamwise = {0.0, 1.0};
        out_cross_stream = {-1.0, 0.0};
        return;
    }
    if (std::abs(norm_deg - 180.0) <= kSnapTol) {
        out_streamwise = {-1.0, 0.0};
        out_cross_stream = {0.0, -1.0};
        return;
    }
    if (std::abs(norm_deg - 270.0) <= kSnapTol) {
        out_streamwise = {0.0, -1.0};
        out_cross_stream = {1.0, 0.0};
        return;
    }
    const double rad = norm_deg * (kPi / 180.0);
    const double c = std::cos(rad);
    const double s = std::sin(rad);
    out_streamwise = {c, s};
    out_cross_stream = {-s, c};
}

double forced_air_reynolds(double air_speed_m_s, double length_m) {
    if (!is_finite_pos(air_speed_m_s) || !is_finite_pos(length_m)) return 0.0;
    return air_speed_m_s * length_m / kForcedAirKinematicViscosityM2PerS;
}

double forced_air_plate_nusselt_avg(double air_speed_m_s, double length_m) {
    const double re = forced_air_reynolds(air_speed_m_s, length_m);
    if (!(re > 0.0)) return 0.0;
    return 0.664 * std::sqrt(re) * std::cbrt(kForcedAirPrandtl);
}

double forced_air_plate_film_avg(double air_speed_m_s, double length_m) {
    if (!is_finite_pos(air_speed_m_s) || !is_finite_pos(length_m)) return 0.0;
    return kForcedAirThermalConductivityWPerMK *
           forced_air_plate_nusselt_avg(air_speed_m_s, length_m) / length_m;
}

double forced_air_interval_film_avg(double air_speed_m_s, double s0_m, double s1_m) {
    if (!is_finite_pos(air_speed_m_s) || !std::isfinite(s0_m) || !std::isfinite(s1_m)) {
        return 0.0;
    }
    const double a = std::max(0.0, s0_m);
    const double b = std::max(a + kMinLengthM, s1_m);
    const double c_lam = laminar_plate_coeff(air_speed_m_s);
    // Exact integral of C_lam * x^(-1/2) on [a, b] divided by (b - a):
    // 2 * C_lam * (sqrt(b) - sqrt(a)) / (b - a) = 2 * C_lam / (sqrt(b) + sqrt(a)).
    return (2.0 * c_lam) / (std::sqrt(b) + std::sqrt(a));
}

double forced_air_combine_convection(
    double h_forced_w_m2k,
    double h_nat_w_m2k,
    ForcedAirConvectionMode mode) {
    const double hf = is_finite_pos(h_forced_w_m2k) ? h_forced_w_m2k : 0.0;
    if (mode == ForcedAirConvectionMode::PureForced) return hf;
    const double hn = is_finite_pos(h_nat_w_m2k) ? h_nat_w_m2k : 0.0;
    return std::cbrt(hf * hf * hf + hn * hn * hn);
}

ForcedAirGridLayout build_forced_air_grid_layout(
    int nx,
    int ny,
    double dx_m,
    double dy_m,
    const std::vector<std::uint8_t>& in_board,
    double air_speed_m_s,
    double air_angle_deg,
    double air_channel_height_m) {
    ForcedAirGridLayout layout;
    layout.nx = nx;
    layout.ny = ny;
    layout.dx_m = dx_m;
    layout.dy_m = dy_m;
    layout.air_speed_m_s = air_speed_m_s;
    layout.air_angle_deg = air_angle_deg;
    layout.air_channel_height_m = air_channel_height_m;

    if (nx <= 0 || ny <= 0 || !is_finite_pos(dx_m) || !is_finite_pos(dy_m) ||
        !is_finite_pos(air_speed_m_s) || !is_finite_pos(air_channel_height_m)) {
        return layout;
    }

    const std::size_t plane = static_cast<std::size_t>(nx) * static_cast<std::size_t>(ny);
    layout.h_forced_w_m2k.assign(plane, 0.0);
    layout.s_center_m.assign(plane, 0.0);

    Vec2 u{};
    Vec2 v{};
    forced_air_unit_vectors(air_angle_deg, u, v);

    const bool has_mask = (in_board.size() == plane);
    std::vector<double> cell_s_min(plane, 0.0);
    std::vector<double> cell_s_max(plane, 0.0);
    std::vector<double> cell_t_center(plane, 0.0);

    double s_lead = std::numeric_limits<double>::infinity();
    double s_trail = -std::numeric_limits<double>::infinity();
    double t_min = std::numeric_limits<double>::infinity();
    double t_max = -std::numeric_limits<double>::infinity();
    std::size_t active_count = 0;

    for (int iy = 0; iy < ny; ++iy) {
        const double y0 = static_cast<double>(iy) * dy_m;
        const double y1 = static_cast<double>(iy + 1) * dy_m;
        for (int ix = 0; ix < nx; ++ix) {
            const std::size_t idx =
                static_cast<std::size_t>(iy) * static_cast<std::size_t>(nx) +
                static_cast<std::size_t>(ix);
            if (has_mask && in_board[idx] == 0u) continue;
            ++active_count;
            const double x0 = static_cast<double>(ix) * dx_m;
            const double x1 = static_cast<double>(ix + 1) * dx_m;
            const double xs[2] = {x0, x1};
            const double ys[2] = {y0, y1};
            double cs_lo = std::numeric_limits<double>::infinity();
            double cs_hi = -std::numeric_limits<double>::infinity();
            double ct_lo = std::numeric_limits<double>::infinity();
            double ct_hi = -std::numeric_limits<double>::infinity();
            for (int a = 0; a < 2; ++a) {
                for (int b = 0; b < 2; ++b) {
                    const double s = xs[a] * u.x + ys[b] * u.y;
                    const double t = xs[a] * v.x + ys[b] * v.y;
                    if (s < cs_lo) cs_lo = s;
                    if (s > cs_hi) cs_hi = s;
                    if (t < ct_lo) ct_lo = t;
                    if (t > ct_hi) ct_hi = t;
                }
            }
            cell_s_min[idx] = cs_lo;
            cell_s_max[idx] = cs_hi;
            cell_t_center[idx] = 0.5 * (ct_lo + ct_hi);
            if (cs_lo < s_lead) s_lead = cs_lo;
            if (cs_hi > s_trail) s_trail = cs_hi;
            if (ct_lo < t_min) t_min = ct_lo;
            if (ct_hi > t_max) t_max = ct_hi;
        }
    }

    if (active_count == 0 || !(s_trail > s_lead) || !(t_max > t_min)) {
        return layout;
    }

    layout.flow_length_m = s_trail - s_lead;
    layout.cross_span_m = t_max - t_min;

    const double dw_nom = std::max(kMinLengthM, dx_m * std::abs(u.y) + dy_m * std::abs(u.x));
    const int n_strips = std::max(1, static_cast<int>(std::llround(layout.cross_span_m / dw_nom)));
    layout.strip_width_m = layout.cross_span_m / static_cast<double>(n_strips);
    layout.strip_capacity_w_per_k =
        kForcedAirDensityKgPerM3 * kForcedAirSpecificHeatJPerKgK *
        air_speed_m_s * air_channel_height_m * layout.strip_width_m;
    layout.strips.assign(static_cast<std::size_t>(n_strips), {});

    double h_sum = 0.0;
    for (std::size_t idx = 0; idx < plane; ++idx) {
        if (has_mask && in_board[idx] == 0u) continue;
        const double s0 = std::max(0.0, cell_s_min[idx] - s_lead);
        const double s1 = std::max(s0 + kMinLengthM, cell_s_max[idx] - s_lead);
        const double h_cell = forced_air_interval_film_avg(air_speed_m_s, s0, s1);
        layout.h_forced_w_m2k[idx] = h_cell;
        layout.s_center_m[idx] = 0.5 * (s0 + s1);
        h_sum += h_cell;

        const double rel_t = (cell_t_center[idx] - t_min) / layout.strip_width_m;
        const int strip_idx = std::clamp(static_cast<int>(std::floor(rel_t)), 0, n_strips - 1);
        layout.strips[static_cast<std::size_t>(strip_idx)].push_back(idx);
    }
    layout.mean_forced_conv_w_m2k = h_sum / static_cast<double>(active_count);

    // Order each strip strictly upstream to downstream with deterministic index tie-break.
    for (auto& strip : layout.strips) {
        std::sort(strip.begin(), strip.end(), [&](std::size_t a, std::size_t b) {
            const double sa = layout.s_center_m[a];
            const double sb = layout.s_center_m[b];
            if (sa != sb) return sa < sb;
            return a < b;
        });
    }

    return layout;
}

ForcedAirFaceMarchResult march_forced_air_face(
    const ForcedAirGridLayout& layout,
    const std::vector<double>& theta,
    std::size_t face_offset,
    const std::vector<std::uint8_t>& dir_mask,
    const std::vector<double>& g_conv_face) {
    ForcedAirFaceMarchResult out;
    const std::size_t plane =
        static_cast<std::size_t>(layout.nx) * static_cast<std::size_t>(layout.ny);
    out.theta_air_c.assign(plane, 0.0);
    if (plane == 0 || g_conv_face.size() != plane ||
        face_offset + plane > theta.size() || face_offset + plane > dir_mask.size()) {
        return out;
    }

    const double c_strip = layout.strip_capacity_w_per_k;
    double air_sum = 0.0;
    double air_max = -std::numeric_limits<double>::infinity();
    std::size_t free_count = 0;

    for (const auto& strip : layout.strips) {
        double theta_in = 0.0;
        for (const std::size_t cell_2d : strip) {
            const std::size_t idx = face_offset + cell_2d;
            if (dir_mask[idx] != 0u) {
                out.theta_air_c[cell_2d] = theta_in;
                continue;
            }
            const double g = g_conv_face[cell_2d];
            const double th_surf = theta[idx];
            double theta_air = theta_in;
            if (g > 0.0 && c_strip > 0.0) {
                const double ntu = g / c_strip;
                const double eps = -std::expm1(-ntu);
                const double ratio = (ntu > 1e-12) ? (eps / ntu) : (1.0 - 0.5 * ntu);
                const double theta_out = theta_in + eps * (th_surf - theta_in);
                theta_air = th_surf - ratio * (th_surf - theta_in);
                theta_in = theta_out;
            }
            out.theta_air_c[cell_2d] = theta_air;
            air_sum += theta_air;
            if (theta_air > air_max) air_max = theta_air;
            ++free_count;
        }
        out.q_air_exit_w += c_strip * theta_in;
    }

    if (free_count > 0) {
        out.mean_air_rise_c = air_sum / static_cast<double>(free_count);
        out.max_air_rise_c = air_max;
    }
    return out;
}

ForcedAirReport init_forced_air_report(
    double air_speed_m_s,
    double air_angle_deg,
    double air_channel_height_m,
    ForcedAirConvectionMode mode) {
    constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
    ForcedAirReport rep;
    rep.air_speed_m_s = air_speed_m_s;
    rep.air_angle_deg = air_angle_deg;
    rep.air_channel_height_m = air_channel_height_m;
    rep.convection_mode = mode;
    rep.flow_length_m = kNaN;
    rep.reynolds_l = kNaN;
    rep.nusselt_avg_closed_form = kNaN;
    rep.mean_forced_conv_w_m2k = kNaN;
    rep.top_mean_conv_w_m2k = kNaN;
    rep.bot_mean_conv_w_m2k = kNaN;
    rep.top_mean_rad_w_m2k = kNaN;
    rep.bot_mean_rad_w_m2k = kNaN;
    rep.top_mean_air_rise_c = kNaN;
    rep.bot_mean_air_rise_c = kNaN;
    rep.max_air_temp_c = kNaN;
    rep.q_air_top_w = kNaN;
    rep.q_air_bot_w = kNaN;
    rep.q_air_total_w = kNaN;
    rep.air_energy_balance_rel_err = kNaN;
    rep.rounds = 0;
    rep.residual_c = kNaN;
    rep.scope_limits = {kForcedAirLimitLaminarFlatBoard, kForcedAirLimitNoWake};
    rep.disclaimer = kForcedAirDisclaimer;
    return rep;
}

std::string ForcedAirReport::to_json() const {
    const std::string mode_str =
        convection_mode == ForcedAirConvectionMode::PureForced ? "\"pure_forced\"" :
        convection_mode == ForcedAirConvectionMode::MixedWithNatural ? "\"mixed_with_natural\"" :
        "null";
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << "{\"model\":\"laminar_flat_plate_forced_air\""
      << ",\"disclaimer\":" << json_escape(disclaimer)
      << ",\"scope_limits\":[";
    for (std::size_t i = 0; i < scope_limits.size(); ++i) {
        if (i > 0) o << ",";
        o << json_escape(scope_limits[i]);
    }
    o << "]"
      << ",\"air_speed_m_s\":" << json_num(air_speed_m_s)
      << ",\"air_angle_deg\":" << json_num(air_angle_deg)
      << ",\"air_channel_height_m\":" << json_num(air_channel_height_m)
      << ",\"convection_mode\":" << mode_str
      << ",\"flow_length_m\":" << json_num(flow_length_m)
      << ",\"reynolds_l\":" << json_num(reynolds_l)
      << ",\"nusselt_avg_closed_form\":" << json_num(nusselt_avg_closed_form)
      << ",\"mean_forced_conv_w_m2k\":" << json_num(mean_forced_conv_w_m2k)
      << ",\"rounds\":" << rounds
      << ",\"residual_c\":" << json_num(residual_c);
    if (rounds > 0) {
        o << ",\"top_mean_conv_w_m2k\":" << json_num(top_mean_conv_w_m2k)
          << ",\"bot_mean_conv_w_m2k\":" << json_num(bot_mean_conv_w_m2k)
          << ",\"top_mean_rad_w_m2k\":" << json_num(top_mean_rad_w_m2k)
          << ",\"bot_mean_rad_w_m2k\":" << json_num(bot_mean_rad_w_m2k)
          << ",\"top_mean_air_rise_c\":" << json_num(top_mean_air_rise_c)
          << ",\"bot_mean_air_rise_c\":" << json_num(bot_mean_air_rise_c)
          << ",\"max_air_temp_c\":" << json_num(max_air_temp_c)
          << ",\"q_air_top_w\":" << json_num(q_air_top_w)
          << ",\"q_air_bot_w\":" << json_num(q_air_bot_w)
          << ",\"q_air_total_w\":" << json_num(q_air_total_w)
          << ",\"air_energy_balance_rel_err\":" << json_num(air_energy_balance_rel_err);
    } else {
        o << ",\"top_mean_conv_w_m2k\":null"
          << ",\"bot_mean_conv_w_m2k\":null"
          << ",\"top_mean_rad_w_m2k\":null"
          << ",\"bot_mean_rad_w_m2k\":null"
          << ",\"top_mean_air_rise_c\":null"
          << ",\"bot_mean_air_rise_c\":null"
          << ",\"max_air_temp_c\":null"
          << ",\"q_air_top_w\":null"
          << ",\"q_air_bot_w\":null"
          << ",\"q_air_total_w\":null"
          << ",\"air_energy_balance_rel_err\":null";
    }
    o << "}";
    return o.str();
}

double forced_air_placement_film_w_m2k(
    const Box& domain_um,
    double air_speed_m_s,
    double air_angle_deg,
    double still_film_w_m2k) {
    if (!is_finite_pos(air_speed_m_s) || domain_um.empty()) {
        return still_film_w_m2k;
    }
    Vec2 u{};
    Vec2 v{};
    forced_air_unit_vectors(air_angle_deg, u, v);
    double s_lo = 0.0;
    double s_hi = 0.0;
    project_box_interval(domain_um, u, s_lo, s_hi);
    const double length_m = std::max(kMinLengthM, s_hi - s_lo);
    const double h_forced = forced_air_plate_film_avg(air_speed_m_s, length_m);
    return forced_air_combine_convection(
        h_forced, still_film_w_m2k, ForcedAirConvectionMode::MixedWithNatural);
}

double forced_air_placement_self_factor(
    const Box& domain_um,
    const Box& part_footprint_um,
    double air_speed_m_s,
    double air_angle_deg) {
    if (!is_finite_pos(air_speed_m_s) || domain_um.empty() || part_footprint_um.empty()) {
        return 1.0;
    }
    Vec2 u{};
    Vec2 v{};
    forced_air_unit_vectors(air_angle_deg, u, v);
    double board_lo = 0.0;
    double board_hi = 0.0;
    project_box_interval(domain_um, u, board_lo, board_hi);
    const double length_m = board_hi - board_lo;
    if (!(length_m > kMinLengthM)) return 1.0;

    double part_lo = 0.0;
    double part_hi = 0.0;
    project_box_interval(part_footprint_um, u, part_lo, part_hi);
    const double s0 = std::clamp(part_lo - board_lo, 0.0, length_m);
    const double s1 = std::clamp(part_hi - board_lo, s0 + kMinLengthM, length_m + kMinLengthM);

    const double h_plate = forced_air_plate_film_avg(air_speed_m_s, length_m);
    const double h_local = forced_air_interval_film_avg(air_speed_m_s, s0, s1);
    if (!(h_plate > 0.0) || !(h_local > 0.0)) return 1.0;
    return std::clamp(std::sqrt(h_plate / h_local), 0.70, 1.30);
}

double forced_air_placement_advection_c_per_w(
    Vec2 source_pos_um,
    const Box& source_fp_um,
    bool same_side,
    Vec2 observer_pos_um,
    const Box& observer_fp_um,
    double air_speed_m_s,
    double air_angle_deg,
    double air_channel_height_m) {
    if (!is_finite_pos(air_speed_m_s) || !is_finite_pos(air_channel_height_m)) {
        return 0.0;
    }
    Vec2 u{};
    Vec2 v{};
    forced_air_unit_vectors(air_angle_deg, u, v);

    const double dx_m = (observer_pos_um.x - source_pos_um.x) * kUmToM;
    const double dy_m = (observer_pos_um.y - source_pos_um.y) * kUmToM;
    const double ds_m = dx_m * u.x + dy_m * u.y;
    if (!(ds_m > 0.0)) return 0.0;

    const double dt_m = std::abs(dx_m * v.x + dy_m * v.y);

    const double src_sx_m = std::max(0.0, (source_fp_um.x1 - source_fp_um.x0) * kUmToM);
    const double src_sy_m = std::max(0.0, (source_fp_um.y1 - source_fp_um.y0) * kUmToM);
    const double obs_sx_m = std::max(0.0, (observer_fp_um.x1 - observer_fp_um.x0) * kUmToM);
    const double obs_sy_m = std::max(0.0, (observer_fp_um.y1 - observer_fp_um.y0) * kUmToM);

    const double w_src_m = src_sx_m * std::abs(v.x) + src_sy_m * std::abs(v.y);
    const double w_obs_m = obs_sx_m * std::abs(v.x) + obs_sy_m * std::abs(v.y);
    const double l_src_m = std::max(1e-4, src_sx_m * std::abs(u.x) + src_sy_m * std::abs(u.y));

    const double alpha_air =
        kForcedAirThermalConductivityWPerMK /
        (kForcedAirDensityKgPerM3 * kForcedAirSpecificHeatJPerKgK);
    const double sigma_sq =
        w_src_m * w_src_m + w_obs_m * w_obs_m +
        16.0 * alpha_air * ds_m / air_speed_m_s;
    const double sigma_t = 0.5 * std::sqrt(std::max(sigma_sq, 1e-8));

    const double ramp_den = std::sqrt(ds_m * ds_m + 0.0625 * l_src_m * l_src_m);
    const double ramp = ds_m / ramp_den;
    const double f_side = same_side ? 0.65 : 0.35;
    const double cap_per_m =
        kForcedAirDensityKgPerM3 * kForcedAirSpecificHeatJPerKgK *
        air_speed_m_s * air_channel_height_m;
    const double z = dt_m / sigma_t;
    const double gauss = std::exp(-0.5 * z * z) / (std::sqrt(2.0 * kPi) * sigma_t);
    return (f_side * ramp / cap_per_m) * gauss;
}

}  // namespace kr
