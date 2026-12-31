// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/tsv_rc_extract.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>

namespace kr::package {
namespace {

constexpr double epsilon0 = 8.8541878128e-12;

bool positive(double x) { return std::isfinite(x) && x > 0; }

TsvRc refuse(std::string reason) {
    TsvRc rc;
    rc.diagnostic = std::move(reason);
    return rc;
}

// Integrate the uniform axial field over concentric conducting annuli in
// parallel. In the insulator the same flux crosses each cylindrical face:
// add potential drops per unit charge in series, using midpoint face areas.
struct Mesh {
    double conductance = 0, inverse_c = 0;
    int cells = 0;
};

Mesh solve(const TsvGeometry& via, double step) {
    constexpr double tau = 2 * std::numbers::pi;
    const double length = via.length_um * 1e-6;
    Mesh result;
    double inner = 0;
    auto integrate = [&](double outer, double sigma) {
        const double width = outer - inner;
        const int count = static_cast<int>(std::ceil(width / step));
        const double dr = width / count;
        for (int i = 0; i < count; ++i) {
            const double radius = inner + (i + 0.5) * dr;
            if (sigma > 0)
                result.conductance += sigma * tau * radius * dr * 1e-12 / length;
            else
                result.inverse_c += dr / (tau * radius * epsilon0 * via.liner_er * length);
        }
        inner = outer;
        return count;
    };
    for (const auto& layer : via.conductors) integrate(layer.outer_um, layer.sigma_s_m);
    result.cells = integrate(via.liner_outer_um, 0);
    return result;
}

}  // namespace

TsvRc extract_tsv_rc(const TsvGeometry& via) {
    if (!positive(via.length_um) || via.conductors.empty() ||
        !positive(via.liner_er) || !positive(via.liner_outer_um))
        return refuse("missing_stack_geometry");
    double inner = 0;
    double sigma_area = 0;
    for (const auto& layer : via.conductors) {
        if (!positive(layer.sigma_s_m) || !positive(layer.outer_um) || layer.outer_um <= inner)
            return refuse("invalid_conductor");
        sigma_area += layer.sigma_s_m * (layer.outer_um - inner) * (layer.outer_um + inner);
        inner = layer.outer_um;
    }
    if (via.liner_inner_um != inner || via.liner_outer_um <= inner)
        return refuse("invalid_liner");
    if (!via.grounded_substrate || !via.substrate_sigma_s_m || !positive(*via.substrate_sigma_s_m))
        return refuse("missing_grounded_substrate");
    if (via.ends != TsvEnds::neglect_fringing) return refuse("unspecified_ends");
    const double step = via.radial_step_um;
    const double width = via.liner_outer_um - inner;
    if (!positive(step) || 4 * step > width + 1e-12 * width)
        return refuse("under_resolved_liner");
    if (via.liner_outer_um / step > 1e6 || via.conductors.size() > 100000)
        return refuse("mesh_limit");

    const auto coarse = solve(via, step);
    const auto fine = solve(via, step / 2);
    TsvRc rc;
    rc.liner_cells = fine.cells;
    rc.r_ohm = 1 / fine.conductance;
    rc.c_f = 1 / fine.inverse_c;
    rc.r_refinement = std::abs(fine.conductance / coarse.conductance - 1);
    rc.c_refinement = std::abs(fine.inverse_c / coarse.inverse_c - 1);
    const double exact_r = via.length_um * 1e6 / (std::numbers::pi * sigma_area);
    const double exact_c = 2 * std::numbers::pi * epsilon0 * via.liner_er *
                           via.length_um * 1e-6 / std::log1p(width / inner);
    if (!positive(rc.r_ohm) || !positive(rc.c_f) || !(rc.r_refinement <= 0.01) ||
        !(rc.c_refinement <= 0.01) || !(std::abs(rc.r_ohm / exact_r - 1) <= 0.01) ||
        !(std::abs(rc.c_f / exact_c - 1) <= 0.01))
        return refuse("refinement_failed");
    rc.status = "verified";
    return rc;
}

TsvRc attach_tsv_rc(Section& section, const TsvGeometry& via) {
    if (section.r_ohm != 0 || section.c_f != 0) return refuse("duplicate_parasitics");
    auto rc = extract_tsv_rc(via);
    if (rc.status == "verified") {
        section.r_ohm = rc.r_ohm;
        section.c_f = rc.c_f;
    }
    return rc;
}

}  // namespace kr::package
