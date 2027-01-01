// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/thermal_solder_specialty.hpp"
#include <algorithm>
#include <cmath>
#include <numbers>
#include <set>

namespace kr {
namespace {
constexpr double pi = std::numbers::pi;
bool pos(double x) { return std::isfinite(x) && x > 0; }
bool valid(double x) { return std::isfinite(x) && x >= 0; }
bool finite_values(std::initializer_list<double> values) {
    return std::all_of(values.begin(), values.end(), [](double x) { return std::isfinite(x); });
}
} // namespace

SolderReport solder_audit(const PlatedJoint& p) {
    if (!pos(p.outer_mm) || !pos(p.hole_mm) || p.outer_mm <= p.hole_mm || !pos(p.barrel_plating_mm) ||
        !pos(p.board_mm) || !pos(p.foil_um) || !p.planes || !pos(p.relief_mm) || !pos(p.plane_radius_mm) ||
        !pos(p.conductivity_w_mk) || !pos(p.heat_capacity_j_m3k) || !pos(p.dwell_s) || !pos(p.contact_k_w) ||
        !finite_values({p.ambient_c, p.liquidus_c, p.tip_c}) || p.liquidus_c <= p.ambient_c)
        return {};
    double radius = p.outer_mm / 2, edge = radius + p.relief_mm;
    if (edge >= p.plane_radius_mm ||
        (p.spokes && (!pos(p.spoke_width_mm) || p.spokes * p.spoke_width_mm > 2 * pi * radius)))
        return {};
    double kt = p.conductivity_w_mk * p.foil_um * 1e-6 * p.planes;
    double ring = std::log(edge / radius) / (2 * pi * kt);
    double bridge = p.spokes ? p.relief_mm / (p.spokes * p.spoke_width_mm * kt) : ring;
    double plane = bridge + std::log(p.plane_radius_mm / edge) / (2 * pi * kt);
    double barrel_area = pi * p.barrel_plating_mm * (p.hole_mm + p.barrel_plating_mm);
    double pad_area = pi * (radius * radius - p.hole_mm * p.hole_mm / 4);
    double capacity = p.heat_capacity_j_m3k * 1e-9 *
                      (pad_area * p.planes * p.foil_um * .001 + barrel_area * p.board_mm) / 2;
    // Two equal thermal masses linked through the plated barrel. Each has
    // half the plane conductance. The iron touches only the near mass.
    double g = 1 / p.contact_k_w, b = p.conductivity_w_mk * .001 * barrel_area / p.board_mm, h = .5 / plane;
    double trace = g + 2 * (h + b), det = g * (h + b) + h * (h + 2 * b);
    double fast = .5 * (trace + std::hypot(g, 2 * b)) / capacity, slow = det / (capacity * capacity * fast);
    auto response = [&](double t) {
        return g * b / det * (fast * (-std::expm1(-slow * t)) - slow * (-std::expm1(-fast * t))) /
               (fast - slow);
    };
    double gain = response(p.dwell_s);
    if (!pos(gain) || gain > 1) return {};
    SolderReport r;
    r.required_tip_c = p.ambient_c + (p.liquidus_c - p.ambient_c) / gain;
    r.far_side_c = p.ambient_c + (p.tip_c - p.ambient_c) * gain;
    r.relief_penalty_k_w = bridge - ring;
    if (!finite_values({r.required_tip_c, r.far_side_c, r.relief_penalty_k_w})) return {};
    if (p.soldered && r.far_side_c >= p.liquidus_c) {
        double lo = 0, hi = p.dwell_s;
        for (int i = 0; i < 64; ++i) {
            double t = (lo + hi) / 2;
            if (p.ambient_c + (p.tip_c - p.ambient_c) * response(t) >= p.liquidus_c)
                hi = t;
            else
                lo = t;
        }
        r.liquidus_s = hi;
    } else if (p.soldered)
        r.issues.emplace_back("assembly.solid_pad_unsolderable");
    else if (p.spokes)
        r.issues.emplace_back("thermal.unnecessary_via_relief");
    r.status = r.issues.empty() ? "pass" : "fail";
    return r;
}

CoolingReport advise_jumpers(double sink, double power, double bare, double voltage,
                             const std::vector<JumperLayout>& options) {
    if (!std::isfinite(sink) || !pos(power) || !pos(bare) || !valid(voltage) || options.empty()) return {};
    CoolingReport r;
    for (auto& option : options) {
        if (option.name.empty()) return {};
        std::set<std::string> sites;
        CoolingOption result{option.name, sink, 0, {}};
        double conductance = 1 / bare;
        bool isolated = true;
        for (auto& j : option.bridges) {
            if (j.hot_net.empty() || j.cold_net.empty() || j.hot_net == j.cold_net ||
                j.perimeter_site.empty() || !sites.insert(j.perimeter_site).second || !pos(j.body_k_w) ||
                !valid(j.interface_k_w) || !valid(j.spread_k_w) || !valid(j.capacitance_pf) ||
                !pos(j.isolation_v))
                return {};
            isolated &= j.isolation_v >= voltage;
            double g = 1 / (j.body_k_w + 2 * j.interface_k_w + j.spread_k_w);
            conductance += g;
            result.total_pf += j.capacitance_pf;
            result.heat_w.push_back(g);
        }
        if (!isolated) continue;
        double delta = power / conductance;
        result.hot_c += delta;
        if (!pos(delta) || !finite_values({result.hot_c, result.total_pf})) return {};
        for (double& heat : result.heat_w) heat *= delta;
        r.ranked.push_back(result);
    }
    std::stable_sort(r.ranked.begin(), r.ranked.end(), [](auto& a, auto& b) { return a.hot_c < b.hot_c; });
    r.status = r.ranked.empty() ? "fail" : "assessed";
    return r;
}
} // namespace kr
