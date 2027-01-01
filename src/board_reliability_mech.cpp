// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand

#include "kr/board_reliability_mech.hpp"
#include "kr/multiphysics_materials.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <utility>

namespace kr {
namespace {

using V = MechVector;
using M = MechMatrix;
using Verdict = MechVerdict;
constexpr double pi = std::numbers::pi;
constexpr double inch_mm = 25.4;

bool positive(double x) { return x > 0 && std::isfinite(x); }
bool valid(std::optional<double> x) { return x && std::isfinite(*x); }
double square(double x) { return x * x; }
Verdict check(bool ok) { return ok ? Verdict::PASS : Verdict::FAIL; }

Verdict combine(Verdict a, Verdict b) {
    if (a == Verdict::UNASSESSED || b == Verdict::UNASSESSED) return Verdict::UNASSESSED;
    return check(a == Verdict::PASS && b == Verdict::PASS);
}

V operator*(double s, V v) {
    for (double& x : v) x *= s;
    return v;
}

V operator+(V a, const V& b) {
    for (int i = 0; i < 3; ++i) a[i] += b[i];
    return a;
}

M operator*(double s, M a) {
    for (auto& row : a) row = s * row;
    return a;
}

M operator+(M a, const M& b) {
    for (int i = 0; i < 3; ++i) a[i] = a[i] + b[i];
    return a;
}

M transpose(const M& a) {
    M t{};
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) t[i][j] = a[j][i];
    return t;
}

V operator*(const M& a, const V& v) {
    V out{};
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) out[i] += a[i][j] * v[j];
    return out;
}

M operator*(const M& a, const M& b) {
    M out{};
    const M columns = transpose(b);
    for (int i = 0; i < 3; ++i) out[i] = a * columns[i];
    return transpose(out);
}

// Invert a positive definite stiffness through its lower triangular factor.
std::optional<M> inverse(const M& s) {
    M l{}, inv{};
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j <= i; ++j) {
            double x = s[i][j];
            for (int k = 0; k < j; ++k) x -= l[i][k] * l[j][k];
            if (i == j && !positive(x)) return {};
            l[i][j] = i == j ? std::sqrt(x) : x / l[j][j];
        }
        inv[i][i] = 1 / l[i][i];
        for (int j = 0; j < i; ++j) inv[i] = inv[i] + (-l[i][j] / l[i][i]) * inv[j];
    }
    return transpose(inv) * inv;
}

struct Ply {
    M q{};
    V thermal{}; // Q alpha in Pa/K
};

bool mix(Ply& ply, const MechMaterial& m, double fraction, double angle) {
    if (fraction == 0) return true;
    const bool ortho = m.ey_gpa || m.gxy_gpa || m.cte_y_ppm_k;
    if (!positive(m.e_gpa) || !valid(m.nu) || !valid(m.cte_ppm_k) ||
        (ortho && (!valid(m.ey_gpa) || !valid(m.gxy_gpa) || !valid(m.cte_y_ppm_k)))) return false;
    const double ex = m.e_gpa, ey = m.ey_gpa.value_or(ex), nu = *m.nu;
    const double denom = 1 - nu * nu * ey / ex;
    if (!positive(ey) || !positive(denom) || (!ortho && nu >= 0.5)) return false;
    const double g = ortho ? *m.gxy_gpa : ex / (2 * (1 + nu));
    if (!positive(g)) return false;
    const M q{{{ex / denom, nu * ey / denom, 0}, {nu * ey / denom, ey / denom, 0}, {0, 0, g}}};
    const V alpha{*m.cte_ppm_k, m.cte_y_ppm_k.value_or(*m.cte_ppm_k), 0};
    const double c = std::cos(angle), s = std::sin(angle);
    const M t{{{c*c, s*s, c*s}, {s*s, c*c, -c*s}, {-2*c*s, 2*c*s, c*c - s*s}}};
    const M weighted = (fraction * 1e9) * (transpose(t) * q);
    ply.q = ply.q + weighted * t;
    ply.thermal = ply.thermal + weighted * (1e-6 * alpha);
    return true;
}

MechWarpage laminate(const MechBoard& b) {
    MechWarpage w;
    if (b.layers.empty() || !std::isfinite(b.reference_c) ||
        (b.reflow_c ? !valid(b.reflow_c) || !b.interface_c.empty()
                    : b.interface_c.size() != b.layers.size() + 1) ||
        !std::isfinite(b.uncertainty_mm) || b.uncertainty_mm < 0 ||
        (b.clearance_mm && (!valid(b.clearance_mm) || *b.clearance_mm < 0))) return {};
    for (const auto& layer : b.layers) {
        if (!positive(layer.thickness_mm)) return {};
        w.thickness_mm += layer.thickness_mm;
    }
    const double h = w.thickness_mm * 1e-3;
    if (!positive(h)) return {};
    double z = -0.5 * h;
    V force{}, moment{}, unit_force{}, unit_moment{};
    for (std::size_t i = 0; i < b.layers.size(); ++i) {
        const auto& layer = b.layers[i];
        const double f = layer.copper_fill;
        const double low = b.reflow_c ? *b.reflow_c : b.interface_c[i];
        const double high = b.reflow_c ? *b.reflow_c : b.interface_c[i + 1];
        if (!std::isfinite(low) || !std::isfinite(high)) return {};
        auto matrix = layer.matrix;
        if (layer.matrix_record && f < 1) {
            // One isotropic constitutive matrix per ply. Check the entire
            // excursion, then evaluate the matrix at the ply midpoint.
            auto sample = [&](double celsius) {
                const auto& record = *layer.matrix_record;
                const double t = celsius + 273.15;
                return MechMaterial{record.require("E", "Pa", t) * 1e-9,
                                    record.require("nu", "1", t),
                                    record.require("CTE", "1/K", t) * 1e6, {}, {}, {}};
            };
            sample(b.reference_c);
            sample(low);
            sample(high);
            matrix = sample((low + high) / 2);
        }
        Ply ply;
        if (!(f >= 0 && f <= 1) || !std::isfinite(layer.angle_deg) ||
            !mix(ply, matrix, 1 - f, layer.angle_deg * (pi / 180)) ||
            !mix(ply, b.copper, f, 0)) return {};
        const double t = layer.thickness_mm * 1e-3;
        const double mid = z + t / 2;
        z += t;
        // Exact zeroth, first and second thickness moments about the geometric mid-plane.
        w.a_n_m = w.a_n_m + t * ply.q;
        w.b_n = w.b_n + (t * mid) * ply.q;
        w.d_nm = w.d_nm + (t * (mid * mid + t * t / 12)) * ply.q;
        const double dt = (high + low) / 2 - b.reference_c;
        force = force + (t * dt) * ply.thermal;
        moment = moment + (t * (mid * dt + t * (high - low) / 12)) * ply.thermal;
        unit_force = unit_force + t * ply.thermal;
        unit_moment = unit_moment + (t * mid) * ply.thermal;
    }
    // Remove integration roundoff in odd moments of a mirror stack.
    const double tol = 32 * std::numeric_limits<double>::epsilon() * h;
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j)
            if (std::abs(w.b_n[i][j]) <= tol * std::sqrt(w.a_n_m[i][i] * w.a_n_m[j][j]))
                w.b_n[i][j] = 0;
        if (std::abs(moment[i]) <= tol * std::abs(force[i])) moment[i] = 0;
        if (std::abs(unit_moment[i]) <= tol * std::abs(unit_force[i])) unit_moment[i] = 0;
    }
    const auto a_inv = inverse(w.a_n_m);
    if (!a_inv) return {};
    const M coupling = w.b_n * *a_inv;
    w.relaxed_d_nm = w.d_nm + (-1.0) * (coupling * w.b_n);
    const auto d_inv = inverse(w.relaxed_d_nm);
    if (!d_inv) return {};
    const auto solve = [&](const V& n, const V& m) {
        const V k = *d_inv * (m + (-1.0) * (coupling * n));
        return std::pair{*a_inv * (n + (-1.0) * (w.b_n * k)), k};
    };
    const auto [strain, k] = solve(force, moment);
    const auto [alpha, dk] = solve(unit_force, unit_moment);
    w.midplane_strain = strain;
    w.curvature_per_m = k;
    w.top_cte_ppm_k = 1e6 * (alpha + (h / 2) * dk);
    w.bottom_cte_ppm_k = 1e6 * (alpha + (-h / 2) * dk);
    for (int i = 0; i < 3; ++i)
        if (!std::isfinite(strain[i]) || !std::isfinite(w.top_cte_ppm_k[i]) ||
            !std::isfinite(w.bottom_cte_ppm_k[i])) return {};
    const double a = b.a_mm * 1e-3, y = b.b_mm * 1e-3;
    // IPC-TM-650 2.4.22 geometry. Engineering twist is twice the mixed derivative.
    w.bow_percent = 100 * std::max(std::abs(k[0]) * a, std::abs(k[1]) * y) / 8;
    const double corner_lift = std::abs(k[2]) * a * y / 2;
    w.twist_percent = 100 * corner_lift / (2 * std::hypot(a, y));
    w.limit_percent = b.smt ? 0.75 : 1.5;
    w.displacement_bound_mm = 1000 * (std::abs(k[0]) * a*a + std::abs(k[1]) * y*y
                                      + std::abs(k[2]) * a*y) / 8 + b.uncertainty_mm;
    if (!std::isfinite(w.displacement_bound_mm) || !std::isfinite(w.bow_percent) ||
        !std::isfinite(w.twist_percent)) return {};
    if (b.clearance_mm) w.clearance_margin_mm = *b.clearance_mm - w.displacement_bound_mm;
    w.verdict = check(w.bow_percent <= w.limit_percent && w.twist_percent <= w.limit_percent &&
                      w.clearance_margin_mm.value_or(0) >= 0);
    return w;
}

bool supported(const MechBoard& b) {
    if (!positive(b.a_mm) || !positive(b.b_mm)) return false;
    switch (b.mount) {
    case MechMount::simply_supported_4_edges:
    case MechMount::simply_supported_strip:
    case MechMount::clamped_corners: return true;
    case MechMount::standoff_grid: return b.bays_x && b.bays_y;
    default: return false;
    }
}

bool located(const MechBoard& b, const MechPart& p) {
    return valid(p.x_mm) && valid(p.y_mm) && *p.x_mm >= 0 && *p.x_mm <= b.a_mm &&
           *p.y_mm >= 0 && *p.y_mm <= b.b_mm;
}

bool dimensions(const MechPart& p) {
    return positive(p.length_mm) && positive(p.width_mm);
}

MechModes modes(const MechBoard& b, const MechMission& mission, const M& d) {
    MechModes m;
    if (!positive(b.bare_mass_g)) return {};
    m.total_mass_g = b.bare_mass_g;
    for (const auto& p : b.parts) {
        if (!valid(p.mass_g) || *p.mass_g < 0) return {};
        m.total_mass_g += *p.mass_g;
    }
    const bool grid = b.mount == MechMount::standoff_grid;
    m.span_x_mm = b.a_mm / (grid ? b.bays_x : 1);
    m.span_y_mm = b.b_mm / (grid ? b.bays_y : 1);
    const double rho = m.total_mass_g * 1000 / (b.a_mm * b.b_mm); // kg/m²
    const double x = square(pi * 1000 / m.span_x_mm), y = square(pi * 1000 / m.span_y_mm);
    const double dx = d[0][0] * x*x, dy = d[1][1] * y*y;
    const double cross = 2 * (d[0][1] + 2 * d[2][2]) * x*y;
    double first = dx + dy + cross;
    double second = std::min(16 * dx + dy, dx + 16 * dy) + 4 * cross;
    if (b.mount == MechMount::simply_supported_strip) {
        // Free transverse contraction, Euler-Bernoulli strip.
        const auto compliance = inverse(d);
        if (!compliance) return {};
        first = x*x / (*compliance)[0][0];
        second = 16 * first;
    } else if (b.mount == MechMount::clamped_corners || grid) {
        // Rayleigh-Ritz basis sin² u, sin² v. Both slopes vanish at posts.
        // K = diag(2dx, 2dy), mass diagonal 3/8 and off-diagonal 1/4.
        const double root = std::hypot(0.375 * (dx - dy), 0.5 * std::sqrt(dx * dy));
        first = 4 * dx * dy / (0.375 * (dx + dy) + root);
        const double ratio = 0.25 * first / (2 * std::max(dx, dy) - 0.375 * first);
        m.post_x_weight = (dx <= dy ? 1 : ratio) / (1 + ratio);
        // Antisymmetric trials cos u sin² v and its transpose.
        second = std::min(dx + 16 * dy / 3, dy + 16 * dx / 3) + 4 * cross / 3;
        if (grid && (b.bays_x > 1 || b.bays_y > 1)) second = first; // independent identical bays
    }
    if (!positive(first) || !positive(second) || !positive(rho) || second < first) return {};
    m.fundamental_hz = std::sqrt(first / rho) / (2 * pi);
    m.second_hz = std::sqrt(second / rho) / (2 * pi);
    if (!positive(m.fundamental_hz) || !positive(m.second_hz)) return {};
    m.q = mission.q.value_or(std::sqrt(m.fundamental_hz));
    if (!positive(m.q)) return {};
    // Keep the modal frequencies available when the excitation is missing.
    if (mission.asd_g2_hz.has_value() == mission.g_rms.has_value()) return m;
    double psd = mission.asd_g2_hz.value_or(0);
    if (mission.g_rms) {
        if (!valid(mission.g_rms) || *mission.g_rms < 0 || !(mission.band_low_hz >= 0) ||
            !positive(mission.band_high_hz - mission.band_low_hz) ||
            m.fundamental_hz < mission.band_low_hz || m.fundamental_hz > mission.band_high_hz)
            return m;
        psd = square(*mission.g_rms) / (mission.band_high_hz - mission.band_low_hz);
    }
    if (!std::isfinite(psd) || psd < 0) return m;
    // Miles single-mode RMS acceleration for a one-sided PSD. Convert g to mm/s².
    const double rms_g = std::sqrt(pi / 2 * m.fundamental_hz * m.q * psd);
    m.z_3sigma_mm = 3 * 9806.65 * rms_g / square(2 * pi * m.fundamental_hz);
    if (!std::isfinite(m.z_3sigma_mm)) return {};
    m.verdict = Verdict::PASS;
    return m;
}

double package_factor(MechPackage package) {
    // Fixture factors. Use the leadless ceramic surrogate for QFN and MLCC.
    switch (package) {
    case MechPackage::BGA: return 1.75;
    case MechPackage::QFN:
    case MechPackage::MLCC_0805:
    case MechPackage::MLCC_1206: return 2.25;
    case MechPackage::LQFP: return 1.26;
    case MechPackage::DIP: return 1;
    default: return 0;
    }
}

void vibration(MechPartResult& r, const MechPart& p, const MechBoard& b, const BoardMechReport& report) {
    const auto& m = report.modes;
    if (m.verdict == Verdict::UNASSESSED || !located(b, p)) return;
    const double x = *p.x_mm / m.span_x_mm;
    const double y = *p.y_mm / m.span_y_mm;
    const auto sine = [](double u) {
        if (std::abs(u - std::round(u)) <= 4 * std::numeric_limits<double>::epsilon() *
                                            std::max(1.0, u)) return 0.0;
        return std::sin(pi * u);
    };
    const double sx = sine(x), sy = sine(y);
    const double kx = pi / m.span_x_mm, ky = pi / m.span_y_mm;
    V bending{};
    if (b.mount == MechMount::simply_supported_4_edges) {
        r.position_factor = std::abs(sx * sy);
        bending = {kx*kx * sx*sy, ky*ky * sx*sy, -2*kx*ky * std::cos(pi*x) * std::cos(pi*y)};
    } else if (b.mount == MechMount::simply_supported_strip) {
        r.position_factor = std::abs(sx);
        bending = {kx*kx * sx, 0, 0};
    } else {
        const double wx = m.post_x_weight, wy = 1 - wx;
        r.position_factor = wx * sx*sx + wy * sy*sy;
        bending = {-2*wx * kx*kx * std::cos(2*pi*x), -2*wy * ky*ky * std::cos(2*pi*y), 0};
    }
    const double h = report.warpage.thickness_mm;
    r.peak_pad_strain = ((p.bottom ? -0.5 : 0.5) * h * m.z_3sigma_mm) * bending;
    if (r.position_factor == 0) {
        r.vibration = Verdict::PASS;
        return;
    }
    // Steinberg uses inches throughout. Take the shorter span for unknown orientation.
    const double span = b.mount == MechMount::simply_supported_strip ? m.span_x_mm :
                        std::min(m.span_x_mm, m.span_y_mm);
    const double length = std::max(p.length_mm, p.width_mm);
    const double limit = inch_mm * 0.00022 * span /
        (package_factor(p.package) * h * r.position_factor * std::sqrt(length / inch_mm));
    if (!positive(limit)) return;
    r.z_max_mm = limit;
    r.vibration = check(m.z_3sigma_mm <= limit);
}

void fatigue(MechPartResult& r, const MechPart& p, const MechWarpage& w, const MechMission& m) {
    if (!valid(p.cte_ppm_k) || !positive(p.solder_height_mm) || !positive(m.hot_c - m.cold_c) ||
        !positive(m.dwell_min) || !positive(m.target_cycles) || !positive(m.weibull_shape)) return;
    // Fixture ductility ranges (2 epsilon_f). The dwell correction is an
    // Engelmaier approximation, not a fitted SAC joint or qualification curve.
    double ductility = 0;
    switch (p.alloy) {
    case MechAlloy::SAC305: ductility = 0.48; break;
    case MechAlloy::SnPb: ductility = 0.65; break;
    default: return;
    }
    const double radius = std::hypot(p.length_mm, p.width_mm) / 2;
    const double dnp = p.dnp_mm.value_or(radius);
    if (!positive(dnp) || dnp > radius) return;
    const V& alpha = p.bottom ? w.bottom_cte_ppm_k : w.top_cte_ppm_k;
    // Worst in-plane principal mismatch with the isotropic package.
    const double mismatch = std::abs((alpha[0] + alpha[1]) / 2 - *p.cte_ppm_k) +
                            std::hypot(alpha[0] - alpha[1], alpha[2]) / 2;
    const double gamma = dnp / p.solder_height_mm * mismatch * 1e-6 * (m.hot_c - m.cold_c);
    const double c = -0.442 - 0.0006 * (m.hot_c + m.cold_c) / 2 +
                     0.0174 * std::log1p(360 / m.dwell_min);
    if (!std::isfinite(gamma) || !positive(-c)) return;
    r.dnp_mm = dnp;
    if (mismatch <= 32 * std::numeric_limits<double>::epsilon() * std::abs(*p.cte_ppm_k)) {
        r.fatigue = Verdict::PASS;
        return;
    }
    r.delta_cte_ppm_k = mismatch;
    r.delta_gamma = gamma;
    // Coffin-Manson gives median cycles. Convert the median to the Weibull
    // scale at 1-exp(-1), then evaluate the lower 1% quantile.
    if (!positive(gamma)) return;
    const double median = 0.5 * std::pow(gamma / ductility, 1 / c);
    const double scale = median / std::pow(std::numbers::ln2, 1 / m.weibull_shape);
    const double one = scale * std::pow(-std::log(0.99), 1 / m.weibull_shape);
    if (!positive(scale) || !positive(one)) return;
    r.n63 = scale;
    r.n1_percent = one;
    r.fatigue = check(one >= m.target_cycles);
}

} // namespace

BoardMechReport BoardMechReliabilityScreener::screen(const MechBoard& b, const MechMission& mission) {
    BoardMechReport report;
    if (supported(b)) report.warpage = laminate(b);
    if (report.warpage.verdict != Verdict::UNASSESSED)
        report.modes = modes(b, mission, report.warpage.relaxed_d_nm);
    report.verdict = combine(report.warpage.verdict, report.modes.verdict);
    for (const auto& p : b.parts) {
        auto& result = report.parts.emplace_back();
        result.reference = p.reference;
        if (report.warpage.verdict != Verdict::UNASSESSED && dimensions(p) && package_factor(p.package) > 0) {
            vibration(result, p, b, report);
            fatigue(result, p, report.warpage, mission);
            result.verdict = combine(result.vibration, result.fatigue);
        }
        report.verdict = combine(report.verdict, result.verdict);
    }
    return report;
}

std::optional<MechMesh> BoardMechReliabilityScreener::mesh(const MechBoard& b, unsigned divisions) {
    if (!supported(b) || !positive(b.bare_mass_g) || !divisions ||
        laminate(b).verdict == Verdict::UNASSESSED) return {};
    const bool grid = b.mount == MechMount::standoff_grid;
    const unsigned nx = grid ? b.bays_x : 1, ny = grid ? b.bays_y : 1;
    // Bound the Cartesian product before allocating. Keep supports and point
    // masses exactly on nodes, including during successive refinement.
    constexpr unsigned max_axis = 2048;
    if (nx > max_axis / divisions || ny > max_axis / divisions) return {};
    MechMesh mesh;
    const auto axis = [divisions](double span, unsigned bays) {
        std::vector<double> coords;
        for (unsigned i = 0; i <= bays * divisions; ++i)
            coords.push_back(span * (static_cast<double>(i) / (bays * divisions)));
        return coords;
    };
    mesh.x_mm = axis(b.a_mm, nx);
    mesh.y_mm = axis(b.b_mm, ny);
    for (const auto& p : b.parts) {
        if (!located(b, p) || !dimensions(p) || !valid(p.mass_g) || *p.mass_g < 0) return {};
        mesh.x_mm.push_back(*p.x_mm);
        mesh.y_mm.push_back(*p.y_mm);
    }
    for (auto* coords : {&mesh.x_mm, &mesh.y_mm}) {
        std::sort(coords->begin(), coords->end());
        coords->erase(std::unique(coords->begin(), coords->end()), coords->end());
        if (coords->size() > max_axis + 1) return {};
    }
    const auto post = [](double pos, double length, unsigned bays) {
        const double u = pos / length * bays;
        return std::abs(u - std::round(u)) <= 4 * std::numeric_limits<double>::epsilon() * bays;
    };
    for (double y : mesh.y_mm) {
        for (double x : mesh.x_mm) {
            const bool sx = post(x, b.a_mm, nx), sy = post(y, b.b_mm, ny);
            if (b.mount == MechMount::simply_supported_strip) mesh.supported.push_back(sx);
            else if (b.mount == MechMount::simply_supported_4_edges) mesh.supported.push_back(sx || sy);
            else mesh.supported.push_back(sx && sy);
        }
    }
    mesh.board = b;
    return mesh;
}

} // namespace kr
