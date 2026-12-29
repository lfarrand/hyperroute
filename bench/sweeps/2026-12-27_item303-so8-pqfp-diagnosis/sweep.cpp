// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Run controlled one-input ablations for Plan Item 303 on SO-8, PQFP-160, and JEDEC controls.
#include "kr/thermal_dc.hpp"
#include "kr/thermal_validation.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <iostream>
#include <set>
#include <string>
#include <vector>

namespace {

using Case = kr::ThermalValidationCaseSpec;

void emit_case(const std::string& trial, const Case& original, const Case& modified) {
    const kr::StillAirScopeCheck scope =
        kr::check_still_air_model_scope(modified.board, modified.options);
    kr::ThermalDcOptions diag_opt = modified.options;
    diag_opt.allow_out_of_scope_still_air = true;
    const kr::ThermalSolveResult sol = kr::solve_thermal_steady(modified.board, diag_opt);
    if (!sol.ok || !(sol.energy_balance_rel_err < 1e-9) || modified.probes.empty()) {
        std::cerr << "Solve failed: " << trial << ' ' << original.id << ' ' << sol.error << '\n';
        std::exit(1);
    }

    for (const auto& p : modified.probes) {
        std::size_t si = 0;
        for (std::size_t k = 0; k < modified.board.heat_sources.size(); ++k) {
            if (modified.board.heat_sources[k].ref == p.ref) {
                si = k;
                break;
            }
        }
        const auto& pkg = sol.packages[si];
        const auto& hs = modified.board.heat_sources[si];
        if (!pkg.junction_rise_c.has_value()) {
            std::cerr << "Missing junction rise: " << trial << ' ' << original.id << ' ' << p.ref << '\n';
            std::exit(1);
        }
        const double measured_rise_k = p.measured_c - modified.board.materials.ambient_c;
        const double predicted_rise_k = *pkg.junction_rise_c;
        const double signed_error_c = predicted_rise_k - measured_rise_k;
        const double dT_jb = pkg.to_board_w * hs.package.theta_jb_c_per_w.value_or(0.0);
        const double dT_pad = predicted_rise_k - dT_jb;
        const double r_board = (pkg.to_board_w > 0.0) ? (dT_pad / pkg.to_board_w) : 0.0;
        const double err_pct = 100.0 * signed_error_c / measured_rise_k;
        std::cout << trial << ',' << original.id << ',' << p.ref << ','
                  << (scope.in_scope ? "true" : "false") << ','
                  << sol.assumptions.nx << 'x' << sol.assumptions.ny << ','
                  << measured_rise_k << ',' << predicted_rise_k << ','
                  << signed_error_c << ',' << err_pct << ','
                  << pkg.to_board_w << ',' << pkg.to_air_w << ','
                  << dT_jb << ',' << dT_pad << ',' << r_board << ','
                  << sol.energy_balance_rel_err << '\n';
    }
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2 || argc > 3) {
        std::cerr << "Supply the fixture directory and optional --profile flag.\n";
        return 1;
    }
    const bool print_profile = (argc == 3 && std::string(argv[2]) == "--profile");
    if (argc == 3 && !print_profile) {
        std::cerr << "Unknown option: " << argv[2] << '\n';
        return 1;
    }
    std::vector<Case> cases;
    std::string err;
    if (!kr::load_thermal_validation_suite(argv[1], cases, err)) {
        std::cerr << err << '\n';
        return 1;
    }

    if (print_profile) {
        std::cout << std::fixed << std::setprecision(4);
        for (const auto& orig : cases) {
            if (orig.id != "eveloy_so8_jesd51_3_1s0p" && orig.id != "eveloy_so8_jesd51_7_2s2p") {
                continue;
            }
            kr::ThermalDcOptions diag_opt = orig.options;
            diag_opt.allow_out_of_scope_still_air = true;
            const kr::ThermalSolveResult sol = kr::solve_thermal_steady(orig.board, diag_opt);
            if (!sol.ok) {
                std::cerr << "Profile solve failed: " << orig.id << ' ' << sol.error << '\n';
                return 1;
            }
            const auto& a = sol.assumptions;
            const auto& sl = *a.surface_loss;
            const auto& box = orig.board.heat_sources[0].footprint_um;
            const double cx = 0.5 * (box.x0 + box.x1);
            const double cy = 0.5 * (box.y0 + box.y1);
            const double h_top = sl.top.total_w_m2k();
            double q_under = 0.0;
            for (int iy = 0; iy < a.ny; ++iy) {
                for (int ix = 0; ix < a.nx; ++ix) {
                    const double x0 = a.domain_um.x0 + ix * a.dx_um;
                    const double y0 = a.domain_um.y0 + iy * a.dy_um;
                    const double ox = std::max(0.0, std::min(x0 + a.dx_um, box.x1) - std::max(x0, box.x0));
                    const double oy = std::max(0.0, std::min(y0 + a.dy_um, box.y1) - std::max(y0, box.y0));
                    if (ox > 0.0 && oy > 0.0) {
                        const double dt = sol.temp_at(0, ix, iy) - orig.board.materials.ambient_c;
                        q_under += (ox * oy * 1e-12) * h_top * dt;
                    }
                }
            }
            std::cout << orig.id
                      << " h_conv_top=" << sl.top.convection_w_m2k
                      << " h_conv_bot=" << sl.bottom.convection_w_m2k
                      << " h_rad_top=" << sl.top.radiation_w_m2k
                      << " mean_rise_top=" << (sl.top.temperature_c - orig.board.materials.ambient_c)
                      << " mean_rise_bot=" << (sl.bottom.temperature_c - orig.board.materials.ambient_c)
                      << " q_under_w=" << q_under << '\n';
            for (double dx_mm : {2.7, 5.0, 7.5, 10.0, 15.0}) {
                const int ix = std::clamp(
                    static_cast<int>((cx + dx_mm * 1000.0 - a.domain_um.x0) / a.dx_um), 0, a.nx - 1);
                const int iy = std::clamp(
                    static_cast<int>((cy - a.domain_um.y0) / a.dy_um), 0, a.ny - 1);
                std::cout << "  x=" << dx_mm << "mm T=" << sol.temp_at(0, ix, iy) << " C\n";
            }
        }
        return 0;
    }

    std::cout << "trial,board,probe,still_air_in_scope,grid,measured_rise_k,predicted_rise_k,"
                 "error_k,error_percent,to_board_w,to_air_w,dt_jb_k,dt_pad_k,r_board_k_per_w,"
                 "energy_balance_rel_err\n"
              << std::setprecision(8);

    // 1. Reference baseline across all 11 fixtures.
    for (const auto& orig : cases) {
        emit_case("reference", orig, orig);
    }

    // 2. Controlled one-input-at-a-time ablations on SO-8, PQFP-160, and non-exposed TI controls.
    for (const auto& orig : cases) {
        const bool is_so8 = orig.id.find("so8") != std::string::npos;
        const bool is_pqfp = orig.id.find("pqfp") != std::string::npos;
        const bool is_ti_leaded =
            orig.id == "jedec_jesd51_7_drv8833_pw16" ||
            orig.id == "jedec_jesd51_7_opa170_d8" ||
            orig.id == "jedec_jesd51_7_opa170_dbv5";
        if (!is_so8 && !is_pqfp && !is_ti_leaded) continue;

        if (is_so8 || is_ti_leaded) {
            for (double cell : {500.0, 250.0}) {
                Case c = orig;
                c.options.cell_size_um = cell;
                c.options.max_cells_per_layer = 2000000;
                emit_case("cell_" + std::to_string(static_cast<int>(cell)) + "um", orig, c);
            }
        }
        if (is_ti_leaded || orig.id == "eveloy_so8_jesd51_7_2s2p") {
            Case c = orig;
            c.options.cell_size_um = 500.0;
            c.options.dielectric_sublayer_threshold_um = 100.0;
            c.options.max_dielectric_sublayers = 3;
            emit_case("cell_500um_sub3", orig, c);
        }
        if (is_so8 || orig.id == "eveloy_stage1_pqfp160_h" ||
            orig.id == "eveloy_stage3_15pqfp_array" ||
            orig.id == "jedec_jesd51_7_opa170_d8" ||
            orig.id == "jedec_jesd51_7_opa170_dbv5") {
            {
                Case c = orig;
                c.board.tracks.clear();
                emit_case("no_tracks", orig, c);
            }
            {
                Case c = orig;
                c.board.materials.fr4_k_inplane_w_mk = c.board.materials.fr4_k_through_w_mk;
                emit_case("fr4_iso_029", orig, c);
            }
            {
                Case c = orig;
                c.options.max_dielectric_sublayers = 0;
                emit_case("sublayers_0", orig, c);
            }
            {
                Case c = orig;
                c.options.surface_loss->emissivity = 0.0;
                emit_case("emissivity_0", orig, c);
            }
        }
        if (is_so8) {
            {
                Case c = orig;
                c.board.stackup.layer_thickness_um[0] = 71.0;
                emit_case("cu_71um", orig, c);
            }
            {
                Case c = orig;
                c.board.stackup.layer_thickness_um[0] = 35.0;
                emit_case("cu_35um", orig, c);
            }
            {
                Case c = orig;
                for (auto& t : c.board.tracks) t.end_um.y = t.start_um.y;
                emit_case("axis_tracks_1000um", orig, c);
            }
            {
                Case c = orig;
                const double dx = -32000.0;
                c.board.heat_sources[0].footprint_um.x0 += dx;
                c.board.heat_sources[0].footprint_um.x1 += dx;
                for (auto& p : c.board.pads) {
                    p.center_um.x += dx;
                    for (auto& v : p.shape_um.pts) v.x += dx;
                }
                for (auto& t : c.board.tracks) {
                    t.start_um.x += dx;
                    t.end_um.x += dx;
                }
                emit_case("offcenter_25mm", orig, c);
            }
            {
                Case c = orig;
                const double scale =
                    std::sqrt((4.9 * 3.9 + 2.0 * (4.9 + 3.9) * 1.45) / (4.9 * 3.9));
                auto& b = c.board.heat_sources[0].footprint_um;
                const double cx = 0.5 * (b.x0 + b.x1);
                const double cy = 0.5 * (b.y0 + b.y1);
                const double hw = 0.5 * (b.x1 - b.x0) * scale;
                const double hh = 0.5 * (b.y1 - b.y0) * scale;
                b = {cx - hw, cy - hh, cx + hw, cy + hh};
                emit_case("case_top_plus_sides", orig, c);
            }
            {
                Case c = orig;
                for (auto& t : c.board.tracks) {
                    if (std::abs(t.width_um - 250.0) < 1.0) t.width_um = 254.0;
                }
                emit_case("trace_0254mm", orig, c);
            }
            if (orig.id == "eveloy_so8_jesd51_3_1s0p") {
                for (double h_fixed : {12.0, 15.0}) {
                    Case c = orig;
                    c.options.surface_loss.reset();
                    c.board.materials.film_coeff_w_m2k = h_fixed;
                    emit_case("fixed_h_" + std::to_string(static_cast<int>(h_fixed)), orig, c);
                }
            }
            {
                Case c = orig;
                c.board.heat_sources[0].package.theta_jb_c_per_w = 101.87;
                emit_case("theta_jb_101_87", orig, c);
            }
        }
        if (orig.id == "eveloy_semi_g42_88_pqfp160_cal") {
            // Eveloy Table 3.13 (p. 53): Design III measures 74.4 C (57.4 K rise above 17.0 C).
            Case c = orig;
            c.board.heat_sources[0].package.theta_jb_c_per_w = 1.70;
            c.probes[0].measured_c = 74.4;
            emit_case("design3_semi_jb_1_70", orig, c);
        }
        if (orig.id == "eveloy_stage1_pqfp160_h") {
            {
                Case c = orig;
                c.options.cell_size_um = 750.0;
                c.options.max_cells_per_layer = 2000000;
                emit_case("cell_750um", orig, c);
            }
            {
                Case c = orig;
                c.board.heat_sources[0].package.theta_jc_c_per_w = 2.0;
                emit_case("theta_jc_2_0", orig, c);
            }
        }
        if (orig.id == "eveloy_stage3_15pqfp_array") {
            Case c = orig;
            const std::set<std::string> d3{"B", "C", "D", "E", "L", "M", "N", "O"};
            for (auto& hs : c.board.heat_sources) {
                if (d3.count(hs.ref)) hs.package.theta_jb_c_per_w = 1.70;
            }
            emit_case("design3_semi_jb_1_70", orig, c);
        }
    }
    return 0;
}
