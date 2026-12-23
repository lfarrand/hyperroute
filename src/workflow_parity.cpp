// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/workflow_parity.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <iomanip>
#include <limits>
#include <numeric>
#include <set>
#include <sstream>

namespace kr {
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kUmToMm = 1e-3;
constexpr double kUmToM = 1e-6;
constexpr double kDefaultEpoxyFillK = 0.25;  // Non-conductive epoxy fill W/(m*K)

std::string to_lower_str(std::string_view s) {
    std::string out(s.size(), '\0');
    for (std::size_t i = 0; i < s.size(); ++i) {
        out[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(s[i])));
    }
    return out;
}

std::string to_upper_str(std::string_view s) {
    std::string out(s.size(), '\0');
    for (std::size_t i = 0; i < s.size(); ++i) {
        out[i] = static_cast<char>(std::toupper(static_cast<unsigned char>(s[i])));
    }
    return out;
}

std::string format_fixed(double v, int digits) {
    if (!std::isfinite(v)) return "0";
    std::ostringstream os;
    os << std::fixed << std::setprecision(digits) << v;
    return os.str();
}

bool starts_with_ci(std::string_view s, std::string_view prefix) {
    if (prefix.size() > s.size()) return false;
    for (std::size_t i = 0; i < prefix.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(s[i])) !=
            std::tolower(static_cast<unsigned char>(prefix[i]))) {
            return false;
        }
    }
    return true;
}

bool glob_match_ci(std::string_view pattern, std::string_view text) {
    const std::string p = to_lower_str(pattern);
    const std::string t = to_lower_str(text);
    std::size_t pi = 0;
    std::size_t ti = 0;
    std::size_t star_p = std::string::npos;
    std::size_t star_t = 0;
    while (ti < t.size()) {
        if (pi < p.size() && (p[pi] == '?' || p[pi] == t[ti])) {
            ++pi;
            ++ti;
        } else if (pi < p.size() && p[pi] == '*') {
            star_p = pi++;
            star_t = ti;
        } else if (star_p != std::string::npos) {
            pi = star_p + 1;
            ti = ++star_t;
        } else {
            return false;
        }
    }
    while (pi < p.size() && p[pi] == '*') ++pi;
    return pi == p.size();
}

bool is_ground_net_name(std::string_view net_name) {
    const std::string u = to_upper_str(net_name);
    if (u.empty()) return false;
    return u == "GND" || u == "AGND" || u == "DGND" || u == "PGND" || u == "VSS" ||
           u == "GNDA" || u == "GNDD" || u == "GND_PWR" || u == "0V" ||
           u.find("GND") != std::string::npos || u.find("VSS") != std::string::npos;
}

bool is_power_or_ground_net_name(std::string_view net_name) {
    if (is_ground_net_name(net_name)) return true;
    const std::string u = to_upper_str(net_name);
    if (u.empty()) return false;
    static constexpr std::array<const char*, 12> kPrefixes = {
        "+", "VCC", "VDD", "VIN", "VBUS", "VBAT", "VSYS", "VOUT", "VREG", "PWR", "3V3", "5V",
    };
    for (const char* pref : kPrefixes) {
        if (starts_with_ci(u, pref)) return true;
    }
    return u.find("VCC") != std::string::npos || u.find("VDD") != std::string::npos ||
           u.find("VBAT") != std::string::npos || u.find("VBUS") != std::string::npos ||
           u.find("VIN") != std::string::npos || u.find("VSYS") != std::string::npos;
}

std::string classify_sensitive_part_role(const KiCadFootprint& fp) {
    const std::string ref = to_upper_str(fp.reference);
    const std::string val = to_upper_str(fp.value);
    const std::string lib = to_upper_str(fp.library_id);
    const std::string combined = ref + " " + val + " " + lib;

    static constexpr std::array<const char*, 9> kImuKeys = {
        "IMU", "MPU6", "MPU9", "BMI0", "BMI1", "BMI2", "ICM2", "ICM4", "LSM6",
    };
    for (const char* k : kImuKeys) {
        if (combined.find(k) != std::string::npos) return "imu";
    }
    if (combined.find("BNO0") != std::string::npos || combined.find("ADXL") != std::string::npos) {
        return "imu";
    }

    static constexpr std::array<const char*, 10> kMcuKeys = {
        "MCU", "STM32", "ESP32", "RP2040", "RP2350", "NRF52", "NRF53", "ATMEGA", "SAMD", "ATTINY",
    };
    for (const char* k : kMcuKeys) {
        if (combined.find(k) != std::string::npos) return "mcu";
    }

    const bool is_header_ref = starts_with_ci(ref, "J") || starts_with_ci(ref, "P") ||
                               starts_with_ci(ref, "H") || starts_with_ci(ref, "CN");
    if (is_header_ref) {
        if (combined.find("UART") != std::string::npos || combined.find("USART") != std::string::npos ||
            combined.find("SERIAL") != std::string::npos || combined.find("FTDI") != std::string::npos ||
            combined.find("CONSOLE") != std::string::npos) {
            return "uart_header";
        }
        bool has_tx = false;
        bool has_rx = false;
        for (const auto& pad : fp.pads) {
            const std::string pn = to_upper_str(pad.net_name);
            if (pn.find("TX") != std::string::npos || pn.find("TXD") != std::string::npos) has_tx = true;
            if (pn.find("RX") != std::string::npos || pn.find("RXD") != std::string::npos) has_rx = true;
        }
        if (has_tx && has_rx) return "uart_header";
    }
    return {};
}

bool is_buck_inductor_footprint(const KiCadFootprint& fp) {
    const std::string ref = to_upper_str(fp.reference);
    if (!starts_with_ci(ref, "L")) return false;
    // Exclude LEDs (LED1) and logos.
    if (starts_with_ci(ref, "LD") || starts_with_ci(ref, "LED")) return false;
    if (ref.size() >= 2 && std::isdigit(static_cast<unsigned char>(ref[1]))) {
        // Any numbered inductor connected to SW/LX/BUCK/IND/PH or power rail counts,
        // and any L<digits> with inductor library/value counts.
        const std::string combined = to_upper_str(fp.value) + " " + to_upper_str(fp.library_id);
        if (combined.find("IND") != std::string::npos || combined.find("BUCK") != std::string::npos ||
            combined.find("UH") != std::string::npos || combined.find("CHOKE") != std::string::npos) {
            return true;
        }
        for (const auto& pad : fp.pads) {
            const std::string pn = to_upper_str(pad.net_name);
            if (pn.find("SW") != std::string::npos || pn.find("LX") != std::string::npos ||
                pn.find("PH") != std::string::npos || pn.find("BUCK") != std::string::npos ||
                is_power_or_ground_net_name(pn)) {
                return true;
            }
        }
    }
    return false;
}

Box footprint_pad_bbox(const KiCadFootprint& fp) {
    Box bb;
    for (const auto& pad : fp.pads) {
        bb.add(pad.copper_shape_world().bbox());
    }
    if (bb.empty()) {
        bb.add(fp.position_um);
    }
    return bb;
}

double dist_point_to_polygon_boundary(Vec2 p, const std::vector<Vec2>& poly) {
    if (poly.size() < 2) return std::numeric_limits<double>::infinity();
    double best = std::numeric_limits<double>::infinity();
    for (std::size_t i = 0; i < poly.size(); ++i) {
        const Vec2 a = poly[i];
        const Vec2 b = poly[(i + 1) % poly.size()];
        best = std::min(best, dist_point_segment(p, a, b));
    }
    return best;
}

double dist_point_to_filled_polygon(Vec2 p, const std::vector<Vec2>& poly) {
    if (poly.size() < 3) return std::numeric_limits<double>::infinity();
    if (point_in_polygon(p, poly)) return 0.0;
    return dist_point_to_polygon_boundary(p, poly);
}

double dist_point_to_zone(Vec2 p, const KiCadZone& zone) {
    if (zone.cutouts_um.empty()) return dist_point_to_filled_polygon(p, zone.outline_um);
    return dist_point_shape(p, zone.area());
}

double dist_point_to_box(Vec2 p, const Box& b) {
    if (b.empty()) return std::numeric_limits<double>::infinity();
    const double dx = (p.x < b.x0) ? (b.x0 - p.x) : (p.x > b.x1 ? (p.x - b.x1) : 0.0);
    const double dy = (p.y < b.y0) ? (b.y0 - p.y) : (p.y > b.y1 ? (p.y - b.y1) : 0.0);
    return std::hypot(dx, dy);
}

double dist_box_to_box(const Box& a, const Box& b) {
    if (a.empty() || b.empty()) return std::numeric_limits<double>::infinity();
    const double dx = std::max(0.0, std::max(a.x0 - b.x1, b.x0 - a.x1));
    const double dy = std::max(0.0, std::max(a.y0 - b.y1, b.y0 - a.y1));
    return std::hypot(dx, dy);
}

bool pair_in_allow_list(std::string_view a, std::string_view b,
                        const std::vector<std::pair<std::string, std::string>>& allow_list) {
    for (const auto& entry : allow_list) {
        if ((glob_match_ci(entry.first, a) && glob_match_ci(entry.second, b)) ||
            (glob_match_ci(entry.first, b) && glob_match_ci(entry.second, a))) {
            return true;
        }
    }
    return false;
}

}  // namespace

// ---------------------------------------------------------------------------
// 1. Thermal/DC parity + FYTA thermal additions
// ---------------------------------------------------------------------------

ViaBarrelConductionBreakdown compute_via_barrel_conduction(
    std::string_view via_type,
    double drill_um,
    double explicit_plating_um,
    bool filled,
    double bore_fill_k_w_mk,
    double bore_fill_sigma_s_m,
    const ThermalDcMaterials& materials,
    const ViaKindPlatingProfile& profile) {
    ViaBarrelConductionBreakdown out;
    const std::string kind = to_lower_str(via_type.empty() ? std::string_view("through") : via_type);
    out.via_type = kind;
    out.drill_um = std::max(0.0, drill_um);

    if (explicit_plating_um > 0.0 && std::isfinite(explicit_plating_um)) {
        out.plating_um = explicit_plating_um;
    } else if (kind == "blind") {
        out.plating_um = profile.blind_um;
        out.used_nonstandard_fyta_assumption = true;
        out.assumption_note =
            "blind via plating assumed as " + format_fixed(profile.blind_um, 1) +
            " um (FYTA assumption, not an IPC standard)";
    } else if (kind == "buried") {
        out.plating_um = profile.buried_um;
        out.used_nonstandard_fyta_assumption = true;
        out.assumption_note =
            "buried via plating assumed as " + format_fixed(profile.buried_um, 1) +
            " um (FYTA assumption, not an IPC standard)";
    } else if (kind == "micro" || kind == "microvia") {
        out.plating_um = profile.micro_um;
        out.used_nonstandard_fyta_assumption = true;
        out.assumption_note =
            "microvia plating assumed as " + format_fixed(profile.micro_um, 1) +
            " um (FYTA assumption, not an IPC standard)";
    } else {
        out.plating_um = (profile.through_um > 0.0) ? profile.through_um : materials.via_plating_um;
    }

    if (!(out.drill_um > 0.0) || !(out.plating_um > 0.0)) return out;

    const double wall_mm2 = ThermalDcMaterials::via_barrel_area_mm2(out.drill_um, out.plating_um);
    const double inner_d_mm = std::max(0.0, (out.drill_um - 2.0 * out.plating_um) * kUmToMm);
    const double bore_mm2 = 0.25 * kPi * inner_d_mm * inner_d_mm;
    out.wall_area_mm2 = wall_mm2;
    out.bore_area_mm2 = bore_mm2;

    double fill_k = 0.0;
    if (bore_fill_k_w_mk > 0.0 && std::isfinite(bore_fill_k_w_mk)) {
        fill_k = bore_fill_k_w_mk;
    } else if (filled) {
        fill_k = kDefaultEpoxyFillK;
    }
    out.bore_fill_k_w_mk = fill_k;

    const double k_ratio = (materials.copper_k_w_mk > 0.0) ? (fill_k / materials.copper_k_w_mk) : 0.0;
    out.effective_thermal_area_mm2 = wall_mm2 + bore_mm2 * std::max(0.0, k_ratio);

    double fill_sigma = 0.0;
    if (bore_fill_sigma_s_m > 0.0 && std::isfinite(bore_fill_sigma_s_m)) {
        fill_sigma = bore_fill_sigma_s_m;
    }
    const double sigma_ratio =
        (materials.copper_sigma_20c_s_m > 0.0) ? (fill_sigma / materials.copper_sigma_20c_s_m) : 0.0;
    out.effective_electrical_area_mm2 = wall_mm2 + bore_mm2 * std::max(0.0, sigma_ratio);
    return out;
}

SolderedPthConductionResult compute_soldered_pth_conduction(
    double drill_um,
    double span_length_um,
    double plating_um,
    double soldered_lead_conductance_s,
    double solder_k_w_mk,
    double temp_c,
    const ThermalDcMaterials& materials) {
    SolderedPthConductionResult out;
    if (!(drill_um > 0.0) || !(span_length_um > 0.0) || !(plating_um > 0.0)) return out;
    out.wall_area_mm2 = ThermalDcMaterials::via_barrel_area_mm2(drill_um, plating_um);
    const double inner_d_mm = std::max(0.0, (drill_um - 2.0 * plating_um) * kUmToMm);
    out.bore_area_mm2 = 0.25 * kPi * inner_d_mm * inner_d_mm;
    const double len_m = span_length_um * kUmToM;
    const double sigma = materials.copper_sigma_at(temp_c);
    out.wall_electrical_s = sigma * (out.wall_area_mm2 * 1e-6) / len_m;
    out.lead_electrical_s = std::max(0.0, soldered_lead_conductance_s);
    out.total_electrical_s = out.wall_electrical_s + out.lead_electrical_s;

    out.wall_thermal_w_k = materials.copper_k_w_mk * (out.wall_area_mm2 * 1e-6) / len_m;
    out.solder_thermal_w_k = std::max(0.0, solder_k_w_mk) * (out.bore_area_mm2 * 1e-6) / len_m;
    out.total_thermal_w_k = out.wall_thermal_w_k + out.solder_thermal_w_k;
    return out;
}

std::string format_grid_pitch_disclosure(double dx_um, double dy_um) {
    const double dx_mm = dx_um * kUmToMm;
    const double dy_mm = dy_um * kUmToMm;
    return "Peak linear (A/mm) and area (A/mm^2) current densities depend on solver grid pitch (dx=" +
           format_fixed(dx_mm, 3) + " mm, dy=" + format_fixed(dy_mm, 3) +
           " mm; values shift between 0.2 mm and 0.1 mm grids).";
}

SensitivePartReturnCurrentReport analyze_return_current_under_sensitive_parts(
    const KiCadPcb& pcb,
    const ThermalDcBoard& dc_board,
    const std::vector<DcNetSolveResult>& dc_results,
    const SensitivePartReturnCurrentOptions& opt) {
    SensitivePartReturnCurrentReport rep;
    const PlacementBoard pb = extract_placement_board(pcb);

    std::set<std::string> explicit_refs(opt.explicit_part_refs.begin(), opt.explicit_part_refs.end());
    std::set<std::string> return_net_filter(opt.return_nets.begin(), opt.return_nets.end());

    struct TargetPart {
        std::string ref;
        std::string value;
        std::string role;
        Box bbox_um;
    };
    std::vector<TargetPart> targets;
    for (const auto& fp : pcb.footprints) {
        std::string role = classify_sensitive_part_role(fp);
        if (role.empty() && explicit_refs.count(fp.reference)) {
            role = "custom";
        }
        if (role.empty()) continue;
        Box bb;
        if (const PlacementPart* pp = pb.find_part(fp.reference)) {
            if (!pp->active_courtyard().bbox_um.empty()) {
                bb = pp->active_courtyard().bbox_um;
            }
        }
        if (bb.empty()) bb = footprint_pad_bbox(fp);
        if (bb.empty()) continue;
        targets.push_back({fp.reference, fp.value, role, bb});
    }
    std::sort(targets.begin(), targets.end(),
              [](const TargetPart& a, const TargetPart& b) { return a.ref < b.ref; });

    const int num_layers = dc_board.stackup.num_layers();
    for (const auto& res : dc_results) {
        if (!res.ok) continue;
        const bool selected = return_net_filter.empty()
                                  ? is_ground_net_name(res.net)
                                  : (return_net_filter.count(res.net) > 0);
        if (!selected) continue;

        const int nx = res.assumptions.nx;
        const int ny = res.assumptions.ny;
        const int L = res.assumptions.num_layers;
        if (nx <= 0 || ny <= 0 || L <= 0) continue;
        const std::size_t expected = static_cast<std::size_t>(L) * static_cast<std::size_t>(nx) *
                                     static_cast<std::size_t>(ny);
        if (res.cell_active.size() != expected || res.cell_voltage_v.size() != expected) continue;

        if (rep.grid_pitch_disclosure.empty()) {
            rep.grid_pitch_disclosure =
                format_grid_pitch_disclosure(res.assumptions.dx_um, res.assumptions.dy_um);
        }

        const double dx_um = res.assumptions.dx_um;
        const double dy_um = res.assumptions.dy_um;
        const double dx_m = dx_um * kUmToM;
        const double dy_m = dy_um * kUmToM;
        const double pitch_mm = 0.5 * (dx_um + dy_um) * kUmToMm;
        const Box dom = res.assumptions.domain_um;
        const double sigma = dc_board.materials.copper_sigma_at(dc_board.materials.ambient_c);

        auto idx3 = [&](int l, int ix, int iy) -> std::size_t {
            return (static_cast<std::size_t>(l) * static_cast<std::size_t>(ny) +
                    static_cast<std::size_t>(iy)) *
                       static_cast<std::size_t>(nx) +
                   static_cast<std::size_t>(ix);
        };

        for (const auto& target : targets) {
            for (int l = 0; l < L; ++l) {
                const double t_um =
                    (l < num_layers) ? dc_board.stackup.layer_thickness_um[static_cast<std::size_t>(l)]
                                     : 35.0;
                const double t_mm = t_um * kUmToMm;
                const double t_m = t_um * kUmToM;
                const std::string lname =
                    (l < static_cast<int>(res.assumptions.layer_names.size()))
                        ? res.assumptions.layer_names[static_cast<std::size_t>(l)]
                        : ("L" + std::to_string(l));

                double peak_lin = 0.0;
                double sum_lin = 0.0;
                double peak_area = 0.0;
                double sum_area = 0.0;
                int count = 0;

                for (int iy = 0; iy < ny; ++iy) {
                    const double cy = dom.y0 + (static_cast<double>(iy) + 0.5) * dy_um;
                    if (cy < target.bbox_um.y0 || cy > target.bbox_um.y1) continue;
                    for (int ix = 0; ix < nx; ++ix) {
                        const double cx = dom.x0 + (static_cast<double>(ix) + 0.5) * dx_um;
                        if (cx < target.bbox_um.x0 || cx > target.bbox_um.x1) continue;
                        const std::size_t g = idx3(l, ix, iy);
                        if (!res.cell_active[g]) continue;

                        double lin_a_mm = 0.0;
                        if (res.cell_linear_a_mm.size() == expected && res.cell_linear_a_mm[g] > 0.0) {
                            lin_a_mm = res.cell_linear_a_mm[g];
                        } else {
                            // Central/one-sided finite difference of cell_voltage_v -> E -> J = sigma * E.
                            double dvdx = 0.0;
                            double dvdy = 0.0;
                            const bool has_l = (ix > 0) && res.cell_active[idx3(l, ix - 1, iy)];
                            const bool has_r = (ix + 1 < nx) && res.cell_active[idx3(l, ix + 1, iy)];
                            if (has_l && has_r) {
                                dvdx = (res.cell_voltage_v[idx3(l, ix + 1, iy)] -
                                        res.cell_voltage_v[idx3(l, ix - 1, iy)]) /
                                       (2.0 * dx_m);
                            } else if (has_r) {
                                dvdx = (res.cell_voltage_v[idx3(l, ix + 1, iy)] - res.cell_voltage_v[g]) / dx_m;
                            } else if (has_l) {
                                dvdx = (res.cell_voltage_v[g] - res.cell_voltage_v[idx3(l, ix - 1, iy)]) / dx_m;
                            }
                            const bool has_d = (iy > 0) && res.cell_active[idx3(l, ix, iy - 1)];
                            const bool has_u = (iy + 1 < ny) && res.cell_active[idx3(l, ix, iy + 1)];
                            if (has_d && has_u) {
                                dvdy = (res.cell_voltage_v[idx3(l, ix, iy + 1)] -
                                        res.cell_voltage_v[idx3(l, ix, iy - 1)]) /
                                       (2.0 * dy_m);
                            } else if (has_u) {
                                dvdy = (res.cell_voltage_v[idx3(l, ix, iy + 1)] - res.cell_voltage_v[g]) / dy_m;
                            } else if (has_d) {
                                dvdy = (res.cell_voltage_v[g] - res.cell_voltage_v[idx3(l, ix, iy - 1)]) / dy_m;
                            }
                            const double e_mag = std::hypot(dvdx, dvdy);  // V/m
                            // Linear sheet current density K = sigma * t * E (A/m) -> * 1e-3 (A/mm)
                            lin_a_mm = sigma * t_m * e_mag * 1e-3;
                        }
                        const double area_a_mm2 = (t_mm > 0.0) ? (lin_a_mm / t_mm) : 0.0;
                        peak_lin = std::max(peak_lin, lin_a_mm);
                        peak_area = std::max(peak_area, area_a_mm2);
                        sum_lin += lin_a_mm;
                        sum_area += area_a_mm2;
                        ++count;
                    }
                }
                if (count == 0) continue;

                SensitivePartReturnCurrentEntry entry;
                entry.ref = target.ref;
                entry.value = target.value;
                entry.part_role = target.role;
                entry.return_net = res.net;
                entry.layer = l;
                entry.layer_name = lname;
                entry.peak_linear_a_mm = peak_lin;
                entry.avg_linear_a_mm = sum_lin / static_cast<double>(count);
                entry.peak_area_a_mm2 = peak_area;
                entry.avg_area_a_mm2 = sum_area / static_cast<double>(count);
                entry.grid_pitch_mm = pitch_mm;
                entry.exceeds_threshold =
                    (peak_lin > opt.warn_linear_a_mm) || (peak_area > opt.warn_area_a_mm2);
                entry.note = "Return current under " + target.role + " " + target.ref + " on " + lname +
                             " (" + res.net + "): peak " + format_fixed(peak_lin, 3) + " A/mm (" +
                             format_fixed(peak_area, 2) + " A/mm^2) at " + format_fixed(pitch_mm, 3) +
                             " mm grid pitch.";
                rep.entries.push_back(std::move(entry));
            }
        }
    }

    std::sort(rep.entries.begin(), rep.entries.end(),
              [](const SensitivePartReturnCurrentEntry& a, const SensitivePartReturnCurrentEntry& b) {
                  if (a.ref != b.ref) return a.ref < b.ref;
                  if (a.return_net != b.return_net) return a.return_net < b.return_net;
                  return a.layer < b.layer;
              });
    return rep;
}

// ---------------------------------------------------------------------------
// 2. Copper weight advisory (2 oz vs 1 oz for rails >= 10 A)
// ---------------------------------------------------------------------------

CopperWeightAdvisoryReport evaluate_copper_weight_advisory(
    const std::vector<NetCurrentSpec>& specs,
    const KiCadPcb* pcb,
    const CopperWeightAdvisoryOptions& opt) {
    CopperWeightAdvisoryReport rep;
    rep.threshold_a = opt.rail_current_threshold_a;

    // Aggregate peak declared current per net deterministically.
    std::map<std::string, NetCurrentSpec> by_net;
    for (const auto& s : specs) {
        if (s.net.empty() || !(s.current_a > 0.0)) continue;
        auto it = by_net.find(s.net);
        if (it == by_net.end() || s.current_a > it->second.current_a) {
            by_net[s.net] = s;
        }
    }

    ThermalDcMaterials mat;
    CurrentSizingConfig cfg;
    cfg.ambient_temp_c = opt.ambient_temp_c;
    cfg.delta_t_c = opt.temp_rise_c;

    for (const auto& [net_name, spec] : by_net) {
        double len_mm = opt.default_length_mm;
        double width_um = opt.default_width_um;
        if (pcb) {
            double total_len_um = 0.0;
            double weighted_w_um = 0.0;
            for (const auto& seg : pcb->segments) {
                if (seg.net_name != net_name) continue;
                const double sl = seg.length_um();
                total_len_um += sl;
                weighted_w_um += sl * seg.width_um;
            }
            if (total_len_um > 0.0) {
                len_mm = total_len_um * kUmToMm;
                width_um = weighted_w_um / total_len_um;
            }
        }
        const double temp_rise = (spec.temp_rise_c > 0.0) ? spec.temp_rise_c : opt.temp_rise_c;
        const double amb = (spec.ambient_temp_c > -100.0) ? spec.ambient_temp_c : opt.ambient_temp_c;
        const double rho = mat.copper_resistivity_at(amb + temp_rise);
        const double len_m = len_mm * 1e-3;
        const double w_m = std::max(1.0, width_um) * kUmToM;

        const double r_1oz = rho * len_m / (w_m * opt.one_oz_um * kUmToM);
        const double r_2oz = rho * len_m / (w_m * opt.two_oz_um * kUmToM);
        const double i_a = spec.current_a;

        CurrentSizingConfig local_cfg = cfg;
        local_cfg.ambient_temp_c = amb;
        local_cfg.delta_t_c = temp_rise;
        const auto w1 = required_width_um(i_a, opt.one_oz_um, opt.is_outer, local_cfg);
        const auto w2 = required_width_um(i_a, opt.two_oz_um, opt.is_outer, local_cfg);

        CopperWeightRailComparison row;
        row.net = net_name;
        row.current_a = i_a;
        row.length_mm = len_mm;
        row.width_um = width_um;
        row.r_1oz_ohm = r_1oz;
        row.vdrop_1oz_v = i_a * r_1oz;
        row.loss_1oz_w = i_a * i_a * r_1oz;
        row.required_width_1oz_um = w1.resolved ? w1.width_um : 0.0;
        row.r_2oz_ohm = r_2oz;
        row.vdrop_2oz_v = i_a * r_2oz;
        row.loss_2oz_w = i_a * i_a * r_2oz;
        row.required_width_2oz_um = w2.resolved ? w2.width_um : 0.0;
        row.vdrop_saved_v = row.vdrop_1oz_v - row.vdrop_2oz_v;
        row.loss_saved_w = row.loss_1oz_w - row.loss_2oz_w;
        row.advise_2oz = (i_a >= opt.rail_current_threshold_a);
        if (row.advise_2oz) {
            rep.advise_2oz_board = true;
            row.advisory = "Advise 2 oz copper for rail " + net_name + " (" + format_fixed(i_a, 2) +
                           " A >= " + format_fixed(opt.rail_current_threshold_a, 1) +
                           " A): 1 oz drop " + format_fixed(row.vdrop_1oz_v * 1e3, 1) + " mV / " +
                           format_fixed(row.loss_1oz_w, 3) + " W vs 2 oz drop " +
                           format_fixed(row.vdrop_2oz_v * 1e3, 1) + " mV / " +
                           format_fixed(row.loss_2oz_w, 3) + " W.";
        } else {
            row.advisory = "1 oz copper meets rail " + net_name + " (" + format_fixed(i_a, 2) + " A).";
        }
        rep.rails.push_back(std::move(row));
    }
    return rep;
}

// ---------------------------------------------------------------------------
// 3. Per-pad solid-connect upgrade, stitching clearances, foreign-pour via piercing
// ---------------------------------------------------------------------------

PadSpokeUpgradeReport evaluate_pad_spoke_ampacity_upgrades(
    const KiCadPcb& pcb,
    const std::string& net_name,
    const std::string& layer_name,
    double copper_thickness_um,
    double spoke_width_um,
    bool is_outer,
    const std::map<std::pair<std::string, std::string>, double>& pad_currents_a,
    const std::map<std::pair<std::string, std::string>, int>& valid_spokes_by_pad,
    const PadSpokeUpgradeOptions& opt) {
    PadSpokeUpgradeReport rep;
    CurrentSizingConfig cfg;
    cfg.ambient_temp_c = opt.ambient_temp_c;
    cfg.delta_t_c = opt.default_temp_rise_c;

    std::vector<const KiCadPad*> matching_pads;
    for (const auto& fp : pcb.footprints) {
        for (const auto& pad : fp.pads) {
            if (pad.net_name != net_name) continue;
            if (!layer_name.empty() && !pad.on_layer(layer_name)) continue;
            matching_pads.push_back(&pad);
        }
    }
    std::sort(matching_pads.begin(), matching_pads.end(), [](const KiCadPad* a, const KiCadPad* b) {
        if (a->footprint_ref != b->footprint_ref) return a->footprint_ref < b->footprint_ref;
        if (a->pad_number != b->pad_number) return a->pad_number < b->pad_number;
        if (a->position_um.x != b->position_um.x) return a->position_um.x < b->position_um.x;
        return a->position_um.y < b->position_um.y;
    });

    for (const KiCadPad* pad : matching_pads) {
        const std::pair<std::string, std::string> key{pad->footprint_ref, pad->pad_number};
        const auto cur_it = pad_currents_a.find(key);
        if (cur_it == pad_currents_a.end() || !(cur_it->second > 0.0)) continue;

        const auto sp_it = valid_spokes_by_pad.find(key);
        const int n_spokes =
            (sp_it != valid_spokes_by_pad.end()) ? std::max(0, sp_it->second) : opt.default_spoke_count;
        const std::vector<double> widths(static_cast<std::size_t>(n_spokes), spoke_width_um);
        const auto cap = spoke_group_capacity_a(widths, copper_thickness_um, is_outer, cfg,
                                                opt.spoke_sharing_factor);
        const double amp = cap.resolved ? cap.conservative_capacity_a : 0.0;

        PadSpokeUpgradeDecision dec;
        dec.ref = pad->footprint_ref;
        dec.pin = pad->pad_number;
        dec.net_name = net_name;
        dec.layer_name = layer_name;
        dec.declared_current_a = cur_it->second;
        dec.spoke_ampacity_a = amp;
        dec.valid_spokes = n_spokes;
        dec.pos_um = pad->position_um;
        dec.upgrade_to_solid = (cur_it->second > amp);
        if (dec.upgrade_to_solid) {
            dec.reason = "Declared pad current " + format_fixed(cur_it->second, 2) +
                         " A exceeds " + std::to_string(n_spokes) + "-spoke ampacity " +
                         format_fixed(amp, 2) + " A; upgrade pad to solid connect.";
            SolidConnectPadOverride ov;
            ov.ref = pad->footprint_ref;
            ov.pin = pad->pad_number;
            ov.net_name = net_name;
            ov.layer_name = layer_name;
            ov.valid_spokes = n_spokes;
            ov.pos_dsn = Vec2{pad->position_um.x, -pad->position_um.y};
            rep.solid_overrides.push_back(std::move(ov));
        } else {
            dec.reason = "Thermal-spoke ampacity " + format_fixed(amp, 2) +
                         " A meets declared pad current " + format_fixed(cur_it->second, 2) + " A.";
        }
        rep.decisions.push_back(std::move(dec));
    }
    return rep;
}

StitchingPlanResult plan_stitching_vias(
    const KiCadPcb& pcb,
    const std::string& net_name,
    const std::vector<Vec2>& island_seed_points_um,
    const StitchingClearanceConfig& cfg) {
    StitchingPlanResult out;
    out.net_name = net_name;
    if (net_name.empty() || !(cfg.pitch_um > 0.0)) return out;

    const PlacementBoard pb = extract_placement_board(pcb);
    const double via_r = 0.5 * cfg.via_size_um;
    const double min_via_spacing = std::max(cfg.via_size_um, cfg.min_via_pitch_factor * cfg.pitch_um);

    // Collect target-net zones and foreign non-keepout zones.
    std::vector<const KiCadZone*> own_zones;
    std::vector<const KiCadZone*> foreign_zones;
    Box search_bb;
    for (const auto& z : pcb.zones) {
        if (z.is_keepout || z.outline_um.size() < 3) continue;
        if (z.net_name == net_name) {
            own_zones.push_back(&z);
            for (const Vec2& p : z.outline_um) search_bb.add(p);
        } else {
            foreign_zones.push_back(&z);
        }
    }
    if (own_zones.empty()) return out;

    // Collect mounting holes (drill >= mounting_hole_min_drill_um).
    struct HoleCircle {
        Vec2 pos;
        double radius;
    };
    std::vector<HoleCircle> mounting_holes;
    for (const auto& fp : pcb.footprints) {
        for (const auto& pad : fp.pads) {
            if (pad.drill_um >= cfg.mounting_hole_min_drill_um) {
                mounting_holes.push_back({pad.position_um, 0.5 * pad.drill_um});
            }
        }
    }

    // Collect existing vias (same-net for pitch spacing, foreign-net for copper clearance).
    std::vector<Vec2> placed_same_net_vias;
    for (const auto& v : pcb.vias) {
        if (v.net_name == net_name) {
            placed_same_net_vias.push_back(v.position_um);
        }
    }

    auto inside_own_zone = [&](Vec2 p) -> bool {
        for (const KiCadZone* z : own_zones) {
            if (z->contains(p)) return true;
        }
        return false;
    };

    auto try_candidate = [&](Vec2 p, bool is_island) -> bool {
        if (!inside_own_zone(p)) {
            ++out.rejected_outside_zone;
            return false;
        }

        // 1. Board edge clearance (>= 1.0 mm default).
        if (!pb.outlines.empty()) {
            bool inside_board = false;
            double min_edge_d = std::numeric_limits<double>::infinity();
            for (const auto& poly : pb.outlines) {
                if (point_in_polygon(p, poly)) inside_board = true;
                min_edge_d = std::min(min_edge_d, dist_point_to_polygon_boundary(p, poly));
            }
            for (const auto& cut : pb.cutouts) {
                min_edge_d = std::min(min_edge_d, dist_point_shape(p, cut));
            }
            if (!inside_board || (min_edge_d - via_r) < cfg.board_edge_clearance_um - 1e-6) {
                ++out.rejected_board_edge;
                return false;
            }
        }

        // 2. Mounting hole clearance (>= 3.3 mm default).
        for (const auto& mh : mounting_holes) {
            const double edge_d = norm(p - mh.pos) - mh.radius - via_r;
            if (edge_d < cfg.mounting_hole_clearance_um - 1e-6) {
                ++out.rejected_mounting_hole;
                return false;
            }
        }

        // 3. Foreign zone clearance (>= 0.7 mm default).
        for (const KiCadZone* fz : foreign_zones) {
            const double d = dist_point_to_zone(p, *fz) - via_r;
            if (d < cfg.foreign_zone_clearance_um - 1e-6) {
                ++out.rejected_foreign_zone;
                return false;
            }
        }

        // 4. Minimum via-to-via spacing (>= 0.6x pitch default).
        for (const Vec2& existing : placed_same_net_vias) {
            if (norm(p - existing) < min_via_spacing - 1e-6) {
                ++out.rejected_via_pitch;
                return false;
            }
        }

        // 5. Foreign pads, segments, and vias clearance.
        const Shape via_disk = Shape::circle(p, via_r);
        for (const auto& fp : pcb.footprints) {
            for (const auto& pad : fp.pads) {
                if (pad.net_name == net_name || pad.pad_type == "np_thru_hole") continue;
                const double d = dist_shape_shape(via_disk, pad.copper_shape_world());
                if (d < cfg.foreign_copper_clearance_um - 1e-6) {
                    ++out.rejected_foreign_copper;
                    return false;
                }
            }
        }
        for (const auto& seg : pcb.segments) {
            if (seg.net_name == net_name) continue;
            const double d = dist_point_segment(p, seg.start_um, seg.end_um) - 0.5 * seg.width_um - via_r;
            if (d < cfg.foreign_copper_clearance_um - 1e-6) {
                ++out.rejected_foreign_copper;
                return false;
            }
        }
        for (const auto& v : pcb.vias) {
            if (v.net_name == net_name) continue;
            const double d = norm(p - v.position_um) - 0.5 * v.size_um - via_r;
            if (d < cfg.foreign_copper_clearance_um - 1e-6) {
                ++out.rejected_foreign_copper;
                return false;
            }
        }

        placed_same_net_vias.push_back(p);
        out.vias.push_back({p, cfg.via_size_um, cfg.via_drill_um, is_island});
        return true;
    };

    // Phase 1: try island seed points first when enabled.
    std::vector<Vec2> sorted_islands = island_seed_points_um;
    std::sort(sorted_islands.begin(), sorted_islands.end(), [](Vec2 a, Vec2 b) {
        if (a.x != b.x) return a.x < b.x;
        return a.y < b.y;
    });

    if (cfg.try_island_points_first) {
        for (const Vec2& pt : sorted_islands) {
            ++out.island_candidates_tried;
            if (try_candidate(pt, /*is_island=*/true)) ++out.island_vias_placed;
        }
    }

    // Phase 2: deterministic grid candidates over target zones.
    if (!search_bb.empty()) {
        const double step = cfg.pitch_um;
        const int nx = std::max(1, static_cast<int>(std::floor((search_bb.x1 - search_bb.x0) / step)) + 1);
        const int ny = std::max(1, static_cast<int>(std::floor((search_bb.y1 - search_bb.y0) / step)) + 1);
        for (int iy = 0; iy < ny; ++iy) {
            const double y = search_bb.y0 + (static_cast<double>(iy) + 0.5) * step;
            if (y > search_bb.y1) continue;
            for (int ix = 0; ix < nx; ++ix) {
                const double x = search_bb.x0 + (static_cast<double>(ix) + 0.5) * step;
                if (x > search_bb.x1) continue;
                ++out.grid_candidates_tried;
                if (try_candidate(Vec2{x, y}, /*is_island=*/false)) ++out.grid_vias_placed;
            }
        }
    }

    if (!cfg.try_island_points_first) {
        for (const Vec2& pt : sorted_islands) {
            ++out.island_candidates_tried;
            if (try_candidate(pt, /*is_island=*/true)) ++out.island_vias_placed;
        }
    }
    return out;
}

ForeignPourViaPierceReport audit_foreign_pour_via_piercing(
    const KiCadPcb& pcb,
    const ForeignPourViaPierceConfig& cfg) {
    ForeignPourViaPierceReport rep;
    std::set<std::size_t> piercing_vias;

    for (std::size_t vi = 0; vi < pcb.vias.size(); ++vi) {
        const auto& via = pcb.vias[vi];
        // Collect unique (layer, foreign_pour_net) pierced by this via.
        std::set<std::pair<std::string, std::string>> seen_layer_net;
        for (const auto& z : pcb.zones) {
            if (z.is_keepout || z.outline_um.size() < 3) continue;
            if (z.net_name == via.net_name) continue;
            if (!z.contains(via.position_um)) continue;
            for (const std::string& zl : z.layers) {
                if (!via.spans_layer(zl)) continue;
                if (!seen_layer_net.emplace(zl, z.net_name).second) continue;
                ForeignPourViaPierceEntry e;
                e.via_index = vi;
                e.via_net = via.net_name;
                e.pos_um = via.position_um;
                e.pierced_layer = zl;
                e.foreign_pour_net = z.net_name;
                e.cost = cfg.cost_per_pierced_layer;
                rep.entries.push_back(std::move(e));
                ++rep.pierce_count;
                rep.total_pierce_cost += cfg.cost_per_pierced_layer;
                ++rep.pierces_by_layer[zl];
                piercing_vias.insert(vi);
            }
        }
    }
    rep.unique_vias_piercing = static_cast<int>(piercing_vias.size());
    std::sort(rep.entries.begin(), rep.entries.end(),
              [](const ForeignPourViaPierceEntry& a, const ForeignPourViaPierceEntry& b) {
                  if (a.via_index != b.via_index) return a.via_index < b.via_index;
                  if (a.pierced_layer != b.pierced_layer) return a.pierced_layer < b.pierced_layer;
                  return a.foreign_pour_net < b.foreign_pour_net;
              });
    return rep;
}

double foreign_pour_via_pierce_cost(
    const Board& board,
    int net_idx,
    Vec2 pos_dsn_um,
    int layer_a,
    int layer_b,
    double cost_per_pierced_layer) {
    if (cost_per_pierced_layer <= 0.0) return 0.0;
    const int lo = std::min(layer_a, layer_b);
    const int hi = std::max(layer_a, layer_b);
    if (hi <= lo) return 0.0;

    std::set<int> pierced_layers;
    for (const auto& plane : board.planes) {
        if (plane.layer < lo || plane.layer > hi) continue;
        if (plane.net == net_idx) continue;
        if (plane.outline.size() < 3) continue;
        if (!point_in_polygon(pos_dsn_um, plane.outline)) continue;
        bool in_window = false;
        for (const auto& win : plane.windows) {
            if (win.size() >= 3 && point_in_polygon(pos_dsn_um, win)) {
                in_window = true;
                break;
            }
        }
        if (!in_window) pierced_layers.insert(plane.layer);
    }
    return static_cast<double>(pierced_layers.size()) * cost_per_pierced_layer;
}

// ---------------------------------------------------------------------------
// 4. Placement checks: decoupling cap orientation, IMU spacing, opposite-side PTH
// ---------------------------------------------------------------------------

DecouplingOrientationReport audit_decoupling_cap_orientation(
    const KiCadPcb& pcb,
    const DecouplingOrientationOptions& opt) {
    DecouplingOrientationReport rep;
    std::set<std::string> explicit_gnd(opt.ground_nets.begin(), opt.ground_nets.end());
    auto is_gnd = [&](const std::string& net) -> bool {
        if (!explicit_gnd.empty()) return explicit_gnd.count(net) > 0;
        return is_ground_net_name(net);
    };

    // Gather IC footprints (U*) and ground pour polygons.
    std::vector<const KiCadFootprint*> ics;
    for (const auto& fp : pcb.footprints) {
        const std::string ref = to_upper_str(fp.reference);
        if (starts_with_ci(ref, "U") && fp.pads.size() >= 3) {
            ics.push_back(&fp);
        }
    }

    std::vector<const KiCadFootprint*> caps;
    for (const auto& fp : pcb.footprints) {
        const std::string ref = to_upper_str(fp.reference);
        if (starts_with_ci(ref, "C") && ref.size() >= 2 &&
            std::isdigit(static_cast<unsigned char>(ref[1])) && fp.pads.size() == 2) {
            caps.push_back(&fp);
        }
    }
    std::sort(caps.begin(), caps.end(), [](const KiCadFootprint* a, const KiCadFootprint* b) {
        return a->reference < b->reference;
    });

    for (const KiCadFootprint* cap : caps) {
        const KiCadPad& p0 = cap->pads[0];
        const KiCadPad& p1 = cap->pads[1];
        const bool g0 = is_gnd(p0.net_name);
        const bool g1 = is_gnd(p1.net_name);
        if (g0 == g1) continue;  // Must have exactly one ground pad and one power pad.
        const KiCadPad& gnd_pad = g0 ? p0 : p1;
        const KiCadPad& pwr_pad = g0 ? p1 : p0;
        if (pwr_pad.net_name.empty()) continue;

        // Find nearest IC sharing the power net (and prefer one also having a ground pin).
        const KiCadFootprint* best_ic = nullptr;
        Vec2 best_gnd_target{};
        bool have_target = false;
        double best_ic_dist = opt.max_ic_distance_um;

        for (const KiCadFootprint* ic : ics) {
            double min_pwr_d = std::numeric_limits<double>::infinity();
            double min_gnd_d = std::numeric_limits<double>::infinity();
            Vec2 ic_gnd_pos{};
            for (const auto& ic_pad : ic->pads) {
                if (ic_pad.net_name == pwr_pad.net_name) {
                    min_pwr_d = std::min(min_pwr_d, norm(ic_pad.position_um - pwr_pad.position_um));
                }
                if (ic_pad.net_name == gnd_pad.net_name) {
                    const double d = norm(ic_pad.position_um - cap->position_um);
                    if (d < min_gnd_d) {
                        min_gnd_d = d;
                        ic_gnd_pos = ic_pad.position_um;
                    }
                }
            }
            if (min_pwr_d <= best_ic_dist && std::isfinite(min_gnd_d)) {
                best_ic_dist = min_pwr_d;
                best_ic = ic;
                best_gnd_target = ic_gnd_pos;
                have_target = true;
            }
        }

        // Fallback: nearest ground pour vertex/centroid if no IC ground pin was found.
        if (!have_target) {
            double best_zd = std::numeric_limits<double>::infinity();
            for (const auto& z : pcb.zones) {
                if (z.is_keepout || z.net_name != gnd_pad.net_name || z.outline_um.size() < 3) continue;
                Vec2 centroid{0.0, 0.0};
                for (const Vec2& pt : z.outline_um) centroid = centroid + pt;
                centroid = centroid * (1.0 / static_cast<double>(z.outline_um.size()));
                const double d = norm(centroid - cap->position_um);
                if (d < best_zd) {
                    best_zd = d;
                    best_gnd_target = centroid;
                    have_target = true;
                }
            }
        }
        if (!have_target) continue;

        ++rep.checked_caps;
        const double gnd_to_target = norm(gnd_pad.position_um - best_gnd_target);
        const double pwr_to_target = norm(pwr_pad.position_um - best_gnd_target);
        const bool inverted = (pwr_to_target + opt.min_asymmetry_um < gnd_to_target);

        DecouplingOrientationFinding f;
        f.cap_ref = cap->reference;
        f.ic_ref = best_ic ? best_ic->reference : std::string("GND_POUR");
        f.gnd_net = gnd_pad.net_name;
        f.power_net = pwr_pad.net_name;
        f.gnd_pad_pos_um = gnd_pad.position_um;
        f.power_pad_pos_um = pwr_pad.position_um;
        f.target_gnd_pos_um = best_gnd_target;
        f.gnd_to_target_um = gnd_to_target;
        f.power_to_target_um = pwr_to_target;
        f.oriented_ok = !inverted;
        if (inverted) {
            ++rep.inverted_caps;
            f.reason = "Decoupling capacitor " + cap->reference + " ground pad (" + gnd_pad.net_name +
                       ") faces away from " + f.ic_ref + " ground target (" +
                       format_fixed(gnd_to_target * kUmToMm, 2) + " mm vs power pad " +
                       format_fixed(pwr_to_target * kUmToMm, 2) + " mm).";
        } else {
            f.reason = "Decoupling capacitor " + cap->reference + " ground pad faces " + f.ic_ref +
                       " ground target.";
        }
        rep.findings.push_back(std::move(f));
    }
    return rep;
}

ImuSpacingReport audit_imu_spacing(
    const KiCadPcb& pcb,
    const std::vector<NetCurrentSpec>& current_specs,
    const ImuSpacingOptions& opt) {
    ImuSpacingReport rep;

    std::set<std::string> explicit_imus(opt.imu_refs.begin(), opt.imu_refs.end());
    std::set<std::string> explicit_inds(opt.inductor_refs.begin(), opt.inductor_refs.end());
    std::set<std::string> hi_nets(opt.high_current_nets.begin(), opt.high_current_nets.end());
    for (const auto& s : current_specs) {
        if (!s.net.empty() && s.current_a >= opt.high_current_threshold_a) {
            hi_nets.insert(s.net);
        }
    }

    std::vector<const KiCadFootprint*> imus;
    std::vector<const KiCadFootprint*> inductors;
    for (const auto& fp : pcb.footprints) {
        if (explicit_imus.count(fp.reference) || classify_sensitive_part_role(fp) == "imu") {
            imus.push_back(&fp);
        }
        if (explicit_inds.count(fp.reference) || is_buck_inductor_footprint(fp)) {
            inductors.push_back(&fp);
        }
    }
    std::sort(imus.begin(), imus.end(), [](const KiCadFootprint* a, const KiCadFootprint* b) {
        return a->reference < b->reference;
    });
    std::sort(inductors.begin(), inductors.end(), [](const KiCadFootprint* a, const KiCadFootprint* b) {
        return a->reference < b->reference;
    });

    rep.checked_imus = static_cast<int>(imus.size());
    rep.checked_inductors = static_cast<int>(inductors.size());
    rep.checked_high_current_nets = static_cast<int>(hi_nets.size());

    const double ind_check_limit =
        std::max(opt.min_inductor_distance_um, opt.recommended_inductor_distance_um);

    for (const KiCadFootprint* imu : imus) {
        const Box imu_bb = footprint_pad_bbox(*imu);
        // 1. Check buck inductors.
        for (const KiCadFootprint* ind : inductors) {
            if (ind->reference == imu->reference) continue;
            const Box ind_bb = footprint_pad_bbox(*ind);
            const double d = dist_box_to_box(imu_bb, ind_bb);
            if (d < ind_check_limit - 1e-6) {
                ImuSpacingFinding f;
                f.imu_ref = imu->reference;
                f.hazard_kind = "buck_inductor";
                f.hazard_ref = ind->reference;
                f.layer = ind->layer;
                f.imu_pos_um = imu->position_um;
                f.hazard_pos_um = ind->position_um;
                f.distance_um = d;
                f.min_required_um = opt.min_inductor_distance_um;
                f.recommended_um = opt.recommended_inductor_distance_um;
                f.severity = (d < opt.min_inductor_distance_um - 1e-6) ? "error" : "warning";
                f.reason = "IMU " + imu->reference + " is " + format_fixed(d * kUmToMm, 2) +
                           " mm from buck inductor " + ind->reference + " (minimum " +
                           format_fixed(opt.min_inductor_distance_um * kUmToMm, 1) +
                           " mm, recommended " +
                           format_fixed(opt.recommended_inductor_distance_um * kUmToMm, 1) + " mm).";
                rep.findings.push_back(std::move(f));
            }
        }

        // 2. Check high-current copper tracks and zones.
        for (const std::string& hnet : hi_nets) {
            double best_d = std::numeric_limits<double>::infinity();
            Vec2 best_pos{};
            std::string best_layer;
            for (const auto& seg : pcb.segments) {
                if (seg.net_name != hnet) continue;
                const Vec2 mid = (seg.start_um + seg.end_um) * 0.5;
                // Distance from IMU bbox center/corners to segment minus half width.
                const double d_center =
                    std::max(0.0, dist_point_segment(imu->position_um, seg.start_um, seg.end_um) -
                                      0.5 * seg.width_um);
                const double d_a = std::max(0.0, dist_point_to_box(seg.start_um, imu_bb) - 0.5 * seg.width_um);
                const double d_b = std::max(0.0, dist_point_to_box(seg.end_um, imu_bb) - 0.5 * seg.width_um);
                const double d_m = std::max(0.0, dist_point_to_box(mid, imu_bb) - 0.5 * seg.width_um);
                const double d = std::min({d_center, d_a, d_b, d_m});
                if (d < best_d) {
                    best_d = d;
                    best_pos = mid;
                    best_layer = seg.layer;
                }
            }
            for (const auto& z : pcb.zones) {
                if (z.is_keepout || z.net_name != hnet || z.outline_um.size() < 3) continue;
                const double d = dist_point_to_zone(imu->position_um, z);
                if (d < best_d) {
                    best_d = d;
                    best_pos = z.outline_um.front();
                    best_layer = z.layers.empty() ? std::string{} : z.layers.front();
                }
            }
            if (best_d < opt.min_high_current_distance_um - 1e-6) {
                ImuSpacingFinding f;
                f.imu_ref = imu->reference;
                f.hazard_kind = "high_current_copper";
                f.hazard_ref = hnet;
                f.layer = best_layer;
                f.imu_pos_um = imu->position_um;
                f.hazard_pos_um = best_pos;
                f.distance_um = best_d;
                f.min_required_um = opt.min_high_current_distance_um;
                f.recommended_um = opt.recommended_inductor_distance_um;
                f.severity = "error";
                f.reason = "IMU " + imu->reference + " is " + format_fixed(best_d * kUmToMm, 2) +
                           " mm from high-current copper on net " + hnet + " (minimum " +
                           format_fixed(opt.min_high_current_distance_um * kUmToMm, 1) + " mm).";
                rep.findings.push_back(std::move(f));
            }
        }
    }

    std::sort(rep.findings.begin(), rep.findings.end(),
              [](const ImuSpacingFinding& a, const ImuSpacingFinding& b) {
                  if (a.imu_ref != b.imu_ref) return a.imu_ref < b.imu_ref;
                  if (a.hazard_kind != b.hazard_kind) return a.hazard_kind < b.hazard_kind;
                  return a.hazard_ref < b.hazard_ref;
              });
    return rep;
}

OppositeSidePthReport audit_opposite_side_pth_overlaps(
    const KiCadPcb& pcb,
    const OppositeSidePthOptions& opt) {
    OppositeSidePthReport rep;
    const PlacementBoard pb = extract_placement_board(pcb);

    struct PartGeom {
        const PlacementPart* part = nullptr;
        Box bbox_um;
    };
    std::vector<PartGeom> parts;
    for (const auto& pp : pb.parts) {
        Box bb = pp.active_courtyard().bbox_um;
        if (bb.empty()) {
            for (const auto& pad : pp.pads) {
                for (const auto& sh : pad.copper_shapes_world) bb.add(sh.bbox());
            }
        }
        if (bb.empty()) bb.add(Vec2{pp.x_um, pp.y_um});
        parts.push_back({&pp, bb});
    }
    std::sort(parts.begin(), parts.end(), [](const PartGeom& a, const PartGeom& b) {
        return a.part->reference < b.part->reference;
    });

    for (const auto& pa : parts) {
        for (const auto& pad : pa.part->pads) {
            if (pad.pad_type != "thru_hole" && pad.pad_type != "np_thru_hole") continue;
            ++rep.checked_pth_pads;
            Box pad_bb;
            for (const auto& sh : pad.copper_shapes_world) pad_bb.add(sh.bbox());
            if (pad_bb.empty()) {
                const double hx = 0.5 * std::max(pad.size_um.x, pad.drill_um);
                const double hy = 0.5 * std::max(pad.size_um.y, pad.drill_um);
                pad_bb = Box{pad.position_um.x - hx, pad.position_um.y - hy,
                             pad.position_um.x + hx, pad.position_um.y + hy};
            }

            for (const auto& opp : parts) {
                if (opp.part->reference == pa.part->reference) continue;
                if (opp.part->side == pa.part->side) continue;
                const double d = dist_box_to_box(pad_bb, opp.bbox_um);
                if (d < opt.pth_margin_um - 1e-6) {
                    if (pair_in_allow_list(pa.part->reference, opp.part->reference, opt.allowed_overlaps)) {
                        ++rep.suppressed_by_allow_list;
                        continue;
                    }
                    OppositeSidePthFinding f;
                    f.pth_ref = pa.part->reference;
                    f.pth_pad = pad.pad_number;
                    f.opposite_ref = opp.part->reference;
                    f.pth_side = (pa.part->side == PlacementSide::Front) ? "front" : "back";
                    f.opposite_side = (opp.part->side == PlacementSide::Front) ? "front" : "back";
                    f.pth_pos_um = pad.position_um;
                    f.clearance_um = d;
                    f.required_margin_um = opt.pth_margin_um;
                    f.reason = "Opposite-side part " + opp.part->reference + " intrudes within " +
                               format_fixed(opt.pth_margin_um * kUmToMm, 2) + " mm of PTH pad " +
                               pa.part->reference + "." + pad.pad_number + " (clearance " +
                               format_fixed(d * kUmToMm, 3) + " mm).";
                    rep.findings.push_back(std::move(f));
                }
            }
        }
    }

    std::sort(rep.findings.begin(), rep.findings.end(),
              [](const OppositeSidePthFinding& a, const OppositeSidePthFinding& b) {
                  if (a.pth_ref != b.pth_ref) return a.pth_ref < b.pth_ref;
                  if (a.pth_pad != b.pth_pad) return a.pth_pad < b.pth_pad;
                  return a.opposite_ref < b.opposite_ref;
              });
    return rep;
}

// ---------------------------------------------------------------------------
// 5. DRC zone violation localization & joined power-net thin-run listing
// ---------------------------------------------------------------------------

std::vector<LocalizedZoneDrcViolation> localize_kicad_drc_zone_violations(
    const KiCadPcb& pcb,
    const std::vector<ZoneDrcViolationInput>& violations) {
    // Index zone UUID -> net_name for fallback net lookup.
    std::map<std::string, std::string> zone_net_by_uuid;
    for (const auto& z : pcb.zones) {
        if (!z.uuid.empty() && !z.net_name.empty()) {
            zone_net_by_uuid[z.uuid] = z.net_name;
        }
    }

    // Index copper pads by net name, sorted deterministically by (ref, pad_number).
    std::map<std::string, std::vector<const KiCadPad*>> pads_by_net;
    for (const auto& fp : pcb.footprints) {
        for (const auto& pad : fp.pads) {
            if (pad.net_name.empty() || pad.pad_type == "np_thru_hole") continue;
            pads_by_net[pad.net_name].push_back(&pad);
        }
    }
    for (auto& [net, vec] : pads_by_net) {
        std::sort(vec.begin(), vec.end(), [](const KiCadPad* a, const KiCadPad* b) {
            if (a->footprint_ref != b->footprint_ref) return a->footprint_ref < b->footprint_ref;
            if (a->pad_number != b->pad_number) return a->pad_number < b->pad_number;
            if (a->position_um.x != b->position_um.x) return a->position_um.x < b->position_um.x;
            return a->position_um.y < b->position_um.y;
        });
    }

    std::vector<LocalizedZoneDrcViolation> out;
    out.reserve(violations.size());
    for (const auto& v : violations) {
        LocalizedZoneDrcViolation loc;
        loc.type = v.type;
        loc.severity = v.severity;
        loc.description = v.description;
        loc.net_name = v.net_name;
        loc.layer = v.layer;
        loc.zone_uuid = v.zone_uuid;
        loc.original_pos_um = v.reported_pos_um;
        loc.localized_pos_um = v.reported_pos_um;

        if (loc.net_name.empty() && !loc.zone_uuid.empty()) {
            const auto zit = zone_net_by_uuid.find(loc.zone_uuid);
            if (zit != zone_net_by_uuid.end()) loc.net_name = zit->second;
        }

        const auto pit = pads_by_net.find(loc.net_name);
        if (pit != pads_by_net.end() && !pit->second.empty()) {
            const KiCadPad* best_same_layer = nullptr;
            double best_same_d = std::numeric_limits<double>::infinity();
            const KiCadPad* best_any = nullptr;
            double best_any_d = std::numeric_limits<double>::infinity();

            for (const KiCadPad* pad : pit->second) {
                const double d = norm(pad->position_um - v.reported_pos_um);
                if (!v.layer.empty() && pad->on_layer(v.layer)) {
                    if (d < best_same_d - 1e-9) {
                        best_same_d = d;
                        best_same_layer = pad;
                    }
                }
                if (d < best_any_d - 1e-9) {
                    best_any_d = d;
                    best_any = pad;
                }
            }
            const KiCadPad* chosen = best_same_layer ? best_same_layer : best_any;
            if (chosen) {
                loc.localized_pos_um = chosen->position_um;
                loc.nearest_pad_ref = chosen->footprint_ref;
                loc.nearest_pad_number = chosen->pad_number;
                loc.distance_from_reported_um = norm(chosen->position_um - v.reported_pos_um);
                loc.localized_to_pad = true;
            }
        }
        out.push_back(std::move(loc));
    }
    return out;
}

PowerThinRunReport list_power_net_thin_runs(
    const KiCadPcb& pcb,
    const PowerThinRunOptions& opt) {
    PowerThinRunReport rep;
    rep.threshold_um = opt.thin_width_threshold_um;

    std::set<std::string> target_nets(opt.power_nets.begin(), opt.power_nets.end());
    if (target_nets.empty()) {
        for (const auto& seg : pcb.segments) {
            if (is_power_or_ground_net_name(seg.net_name)) target_nets.insert(seg.net_name);
        }
        for (const auto& net : pcb.nets) {
            if (is_power_or_ground_net_name(net.name)) target_nets.insert(net.name);
        }
    }

    const double tol = std::max(1.0, opt.connect_tol_um);

    for (const std::string& net_name : target_nets) {
        // Gather all pads, segments, vias, and non-keepout zones of this net.
        std::vector<const KiCadPad*> pads;
        for (const auto& fp : pcb.footprints) {
            for (const auto& pad : fp.pads) {
                if (pad.net_name == net_name && pad.pad_type != "np_thru_hole") {
                    pads.push_back(&pad);
                }
            }
        }
        std::sort(pads.begin(), pads.end(), [](const KiCadPad* a, const KiCadPad* b) {
            if (a->footprint_ref != b->footprint_ref) return a->footprint_ref < b->footprint_ref;
            return a->pad_number < b->pad_number;
        });

        std::vector<std::size_t> net_seg_indices;
        for (std::size_t si = 0; si < pcb.segments.size(); ++si) {
            if (pcb.segments[si].net_name == net_name) net_seg_indices.push_back(si);
        }
        if (net_seg_indices.empty()) continue;

        std::vector<const KiCadVia*> vias;
        for (const auto& v : pcb.vias) {
            if (v.net_name == net_name) vias.push_back(&v);
        }
        std::vector<const KiCadZone*> zones;
        for (const auto& z : pcb.zones) {
            if (!z.is_keepout && z.net_name == net_name && z.outline_um.size() >= 3) {
                zones.push_back(&z);
            }
        }

        // Collect thin segments grouped by layer.
        std::map<std::string, std::vector<std::size_t>> thin_by_layer;
        for (std::size_t k = 0; k < net_seg_indices.size(); ++k) {
            const auto& seg = pcb.segments[net_seg_indices[k]];
            if (seg.width_um < opt.thin_width_threshold_um - 1e-6) {
                thin_by_layer[seg.layer].push_back(k);  // local index into net_seg_indices
            }
        }
        if (thin_by_layer.empty()) continue;

        // Connectivity helper: compute connected pad components with optional excluded set of local segments.
        auto pad_components = [&](const std::set<std::size_t>& excluded_local_segs) -> std::vector<int> {
            const std::size_t n_pads = pads.size();
            const std::size_t n_segs = net_seg_indices.size();
            const std::size_t n_vias = vias.size();
            const std::size_t n_zones = zones.size();
            const std::size_t total = n_pads + n_segs + n_vias + n_zones;
            std::vector<int> parent(total);
            std::iota(parent.begin(), parent.end(), 0);
            auto find_root = [&](int x) {
                while (parent[static_cast<std::size_t>(x)] != x) {
                    parent[static_cast<std::size_t>(x)] =
                        parent[static_cast<std::size_t>(parent[static_cast<std::size_t>(x)])];
                    x = parent[static_cast<std::size_t>(x)];
                }
                return x;
            };
            auto unite = [&](std::size_t a, std::size_t b) {
                const int ra = find_root(static_cast<int>(a));
                const int rb = find_root(static_cast<int>(b));
                if (ra != rb) parent[static_cast<std::size_t>(rb)] = ra;
            };

            const std::size_t seg_off = n_pads;
            const std::size_t via_off = seg_off + n_segs;
            const std::size_t zone_off = via_off + n_vias;

            // Seg-seg connections on same layer.
            for (std::size_t i = 0; i < n_segs; ++i) {
                if (excluded_local_segs.count(i)) continue;
                const auto& sa = pcb.segments[net_seg_indices[i]];
                for (std::size_t j = i + 1; j < n_segs; ++j) {
                    if (excluded_local_segs.count(j)) continue;
                    const auto& sb = pcb.segments[net_seg_indices[j]];
                    if (sa.layer != sb.layer) continue;
                    const double reach = 0.5 * (sa.width_um + sb.width_um) + tol;
                    if (dist_point_segment(sa.start_um, sb.start_um, sb.end_um) <= reach ||
                        dist_point_segment(sa.end_um, sb.start_um, sb.end_um) <= reach ||
                        dist_point_segment(sb.start_um, sa.start_um, sa.end_um) <= reach ||
                        dist_point_segment(sb.end_um, sa.start_um, sa.end_um) <= reach) {
                        unite(seg_off + i, seg_off + j);
                    }
                }
            }
            // Pad-seg connections.
            for (std::size_t pi = 0; pi < n_pads; ++pi) {
                const Shape psh = pads[pi]->copper_shape_world();
                for (std::size_t i = 0; i < n_segs; ++i) {
                    if (excluded_local_segs.count(i)) continue;
                    const auto& seg = pcb.segments[net_seg_indices[i]];
                    if (!pads[pi]->on_layer(seg.layer)) continue;
                    const Shape ssh = Shape::capsule(seg.start_um, seg.end_um, 0.5 * seg.width_um);
                    if (dist_shape_shape(psh, ssh) <= tol) unite(pi, seg_off + i);
                }
                for (std::size_t vi = 0; vi < n_vias; ++vi) {
                    const Shape vsh = Shape::circle(vias[vi]->position_um, 0.5 * vias[vi]->size_um);
                    if (dist_shape_shape(psh, vsh) <= tol) unite(pi, via_off + vi);
                }
                for (std::size_t zi = 0; zi < n_zones; ++zi) {
                    bool layer_match = false;
                    for (const auto& zl : zones[zi]->layers) {
                        if (pads[pi]->on_layer(zl)) {
                            layer_match = true;
                            break;
                        }
                    }
                    if (layer_match && zones[zi]->contains(pads[pi]->position_um)) {
                        unite(pi, zone_off + zi);
                    }
                }
            }
            // Via-seg and via-zone connections.
            for (std::size_t vi = 0; vi < n_vias; ++vi) {
                const double vr = 0.5 * vias[vi]->size_um;
                for (std::size_t i = 0; i < n_segs; ++i) {
                    if (excluded_local_segs.count(i)) continue;
                    const auto& seg = pcb.segments[net_seg_indices[i]];
                    if (!vias[vi]->spans_layer(seg.layer)) continue;
                    if (dist_point_segment(vias[vi]->position_um, seg.start_um, seg.end_um) <=
                        vr + 0.5 * seg.width_um + tol) {
                        unite(via_off + vi, seg_off + i);
                    }
                }
                for (std::size_t zi = 0; zi < n_zones; ++zi) {
                    bool layer_match = false;
                    for (const auto& zl : zones[zi]->layers) {
                        if (vias[vi]->spans_layer(zl)) {
                            layer_match = true;
                            break;
                        }
                    }
                    if (layer_match && zones[zi]->contains(vias[vi]->position_um)) {
                        unite(via_off + vi, zone_off + zi);
                    }
                }
            }
            // Seg-zone connections.
            for (std::size_t i = 0; i < n_segs; ++i) {
                if (excluded_local_segs.count(i)) continue;
                const auto& seg = pcb.segments[net_seg_indices[i]];
                for (std::size_t zi = 0; zi < n_zones; ++zi) {
                    if (std::find(zones[zi]->layers.begin(), zones[zi]->layers.end(), seg.layer) ==
                        zones[zi]->layers.end()) {
                        continue;
                    }
                    if (zones[zi]->contains(seg.start_um) || zones[zi]->contains(seg.end_um)) {
                        unite(seg_off + i, zone_off + zi);
                    }
                }
            }

            std::vector<int> comps(n_pads, 0);
            for (std::size_t pi = 0; pi < n_pads; ++pi) {
                comps[pi] = find_root(static_cast<int>(pi));
            }
            return comps;
        };

        const std::vector<int> base_comps = pad_components({});

        // Join contiguous thin segments per layer into runs.
        for (const auto& [layer, local_list] : thin_by_layer) {
            const std::size_t m = local_list.size();
            std::vector<bool> visited(m, false);
            for (std::size_t i = 0; i < m; ++i) {
                if (visited[i]) continue;
                std::vector<std::size_t> comp_local;
                std::vector<std::size_t> stack{i};
                visited[i] = true;
                while (!stack.empty()) {
                    const std::size_t cur = stack.back();
                    stack.pop_back();
                    comp_local.push_back(local_list[cur]);
                    const auto& sa = pcb.segments[net_seg_indices[local_list[cur]]];
                    for (std::size_t j = 0; j < m; ++j) {
                        if (visited[j]) continue;
                        const auto& sb = pcb.segments[net_seg_indices[local_list[j]]];
                        const double reach = 0.5 * (sa.width_um + sb.width_um) + tol;
                        if (dist_point_segment(sa.start_um, sb.start_um, sb.end_um) <= reach ||
                            dist_point_segment(sa.end_um, sb.start_um, sb.end_um) <= reach ||
                            dist_point_segment(sb.start_um, sa.start_um, sa.end_um) <= reach ||
                            dist_point_segment(sb.end_um, sa.start_um, sa.end_um) <= reach) {
                            visited[j] = true;
                            stack.push_back(j);
                        }
                    }
                }

                PowerThinRun run;
                run.net_name = net_name;
                run.layer = layer;
                run.narrowest_width_um = std::numeric_limits<double>::infinity();
                run.segment_count = static_cast<int>(comp_local.size());
                std::set<std::size_t> run_set(comp_local.begin(), comp_local.end());
                for (std::size_t lidx : comp_local) {
                    const auto& seg = pcb.segments[net_seg_indices[lidx]];
                    run.narrowest_width_um = std::min(run.narrowest_width_um, seg.width_um);
                    run.total_length_um += seg.length_um();
                    const double hw = 0.5 * seg.width_um;
                    run.bbox_um.add(Box{std::min(seg.start_um.x, seg.end_um.x) - hw,
                                        std::min(seg.start_um.y, seg.end_um.y) - hw,
                                        std::max(seg.start_um.x, seg.end_um.x) + hw,
                                        std::max(seg.start_um.y, seg.end_um.y) + hw});
                }

                // Sole-path bridge test: removing this joined thin run breaks pad connectivity.
                if (pads.size() >= 2) {
                    const std::vector<int> after_comps = pad_components(run_set);
                    std::set<int> base_groups(base_comps.begin(), base_comps.end());
                    std::set<int> after_groups(after_comps.begin(), after_comps.end());
                    if (after_groups.size() > base_groups.size()) {
                        run.sole_path_to_load = true;
                        // Record pads that separated from the largest component in each split base group.
                        std::map<int, std::map<int, std::vector<std::size_t>>> split_map;
                        for (std::size_t pi = 0; pi < pads.size(); ++pi) {
                            split_map[base_comps[pi]][after_comps[pi]].push_back(pi);
                        }
                        for (const auto& [bg, subgroups] : split_map) {
                            if (subgroups.size() <= 1) continue;
                            std::size_t max_sz = 0;
                            int main_ag = -1;
                            for (const auto& [ag, members] : subgroups) {
                                if (members.size() > max_sz) {
                                    max_sz = members.size();
                                    main_ag = ag;
                                }
                            }
                            for (const auto& [ag, members] : subgroups) {
                                if (ag == main_ag) continue;
                                for (std::size_t pi : members) {
                                    run.affected_load_pads.push_back(
                                        pads[pi]->footprint_ref + "." + pads[pi]->pad_number);
                                }
                            }
                        }
                        std::sort(run.affected_load_pads.begin(), run.affected_load_pads.end());
                    }
                }
                rep.runs.push_back(std::move(run));
            }
        }
    }

    std::sort(rep.runs.begin(), rep.runs.end(), [](const PowerThinRun& a, const PowerThinRun& b) {
        if (a.net_name != b.net_name) return a.net_name < b.net_name;
        if (a.layer != b.layer) return a.layer < b.layer;
        if (a.narrowest_width_um != b.narrowest_width_um) {
            return a.narrowest_width_um < b.narrowest_width_um;
        }
        return a.total_length_um > b.total_length_um;
    });
    return rep;
}

}  // namespace kr
