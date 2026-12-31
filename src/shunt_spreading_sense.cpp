// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/shunt_spreading_sense.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>

namespace kr {
namespace conduction_detail {
bool valid(Box b) {
    return b.x1 >= b.x0 && b.y1 >= b.y0 && std::isfinite(b.x1 - b.x0) && std::isfinite(b.y1 - b.y0);
}
bool contains(Box b, Vec2 p) {
    return p.x >= b.x0 && p.x <= b.x1 && p.y >= b.y0 && p.y <= b.y1;
}
Axis mesh(Axis cuts, double pitch, int refinement) {
    // Bisect every coarse interval, including spans smaller than one pitch.
    if (cuts.empty()) return {};
    std::sort(cuts.begin(), cuts.end());
    cuts.erase(std::unique(cuts.begin(), cuts.end()), cuts.end());
    Axis axis;
    for (std::size_t i = 1; i < cuts.size(); ++i) {
        const double n = refinement * std::ceil((cuts[i] - cuts[i - 1]) / pitch);
        if (!(n >= 1 && n <= 4096) || axis.size() + n > 1000000) return {};
        for (int j = 0; j < n; ++j) axis.push_back(std::lerp(cuts[i - 1], cuts[i], j / n));
    }
    axis.push_back(cuts.back());
    return axis;
}
Grid::Grid(std::size_t nx, std::size_t ny, std::size_t nz) : stride{1, nx, nx * ny} {
    if (nx >= 2 && ny >= 2 && nz && nx <= 1000000 / ny / nz) edges.resize(nx * ny * nz);
}

double Grid::flux(std::size_t i, const Axis &v) const {
    double sum = 0;
    for (int d = 0; d < 3; ++d) {
        const auto s = stride[d];
        if (edges[i][d]) sum += edges[i][d] * (v[i] - v[i + s]);
        if (i >= s) sum += edges[i - s][d] * (v[i] - v[i - s]);
    }
    return sum;
}

bool Grid::solve(Axis &v) const {
    // Preconditioned conjugate gradients on the free nodes. Incomplete
    // LDL^T needs no fill terms between predecessors on this Cartesian grid.
    const auto n = v.size();
    Axis inv(n), r(n), p(n), z(n), ap(n);
    for (std::size_t i = 0; i < n; ++i) {
        if (!std::isnan(v[i])) continue;
        v[i] = 0;
        double pivot = 0;
        for (int d = 0; d < 3; ++d) {
            pivot += edges[i][d];
            auto s = stride[d];
            if (i >= s) {
                double g = edges[i - s][d];
                pivot += g - g * g * inv[i - s];
            }
        }
        if (pivot < 0 || !std::isfinite(pivot)) return false;
        if (pivot > 0) inv[i] = 1 / pivot;
    }
    for (std::size_t i = 0; i < n; ++i)
        if (inv[i]) r[i] = -flux(i, v);
    auto dot = [](const Axis &a, const Axis &b) { return std::inner_product(a.begin(), a.end(), b.begin(), 0.0); };
    const double tolerance = dot(r, r) * 1e-24;
    double previous = 0;
    for (int iter = 0; iter < 5000; ++iter) {
        if (dot(r, r) <= tolerance) return std::isfinite(tolerance);
        for (std::size_t i = 0; i < n; ++i) {
            double t = r[i];
            for (int d = 0; d < 3; ++d) {
                auto s = stride[d];
                if (i >= s) t += edges[i - s][d] * z[i - s];
            }
            z[i] = t * inv[i];
        }
        for (std::size_t i = n; i-- > 0;) {
            for (int d = 0; d < 3; ++d)
                if (edges[i][d]) z[i] += inv[i] * edges[i][d] * z[i + stride[d]];
        }
        double rz = dot(r, z);
        if (!(rz > 0)) return false;
        double beta = iter ? rz / previous : 0;
        previous = rz;
        for (std::size_t i = 0; i < n; ++i) p[i] = z[i] + beta * p[i];
        for (std::size_t i = 0; i < n; ++i)
            if (inv[i]) ap[i] = flux(i, p);
        double alpha = rz / dot(p, ap);
        if (!std::isfinite(alpha)) return false;
        for (std::size_t i = 0; i < n; ++i) {
            v[i] += alpha * p[i];
            r[i] -= alpha * ap[i];
        }
    }
    return false;
}
} // namespace conduction_detail

namespace {
using namespace conduction_detail;
bool positive(double x) {
    return x > 0 && std::isfinite(x);
}
bool limit(std::optional<double> x) {
    return x && *x >= 0 && std::isfinite(*x);
}

Axis solve_side(const ShuntSide &side, double pitch, double temp, int refinement) {
    if (!positive(side.copper_oz.value_or(0)) || !positive(35 * *side.copper_oz) || side.pads.empty() ||
        side.pours.empty() || !std::isfinite(side.alloy_z))
        return {};
    const double foil = 35 * *side.copper_oz;
    const double copper_rho = 1.724e-8 * (1 + 0.00393 * (temp - 20));
    if (!positive(copper_rho)) return {};
    Axis xs, ys, zs{-foil, 0, side.alloy_z};
    auto cut = [&](Box b) {
        if (!valid(b)) return false;
        xs.insert(xs.end(), {b.x0, b.x1});
        ys.insert(ys.end(), {b.y0, b.y1});
        return true;
    };
    if (!cut(side.feed) || !cut(side.alloy)) return {};
    for (auto &tap : side.taps) {
        if (!std::isfinite(tap.xy.x) || !std::isfinite(tap.xy.y) || !std::isfinite(tap.z)) return {};
        xs.push_back(tap.xy.x);
        ys.push_back(tap.xy.y);
        zs.push_back(tap.z);
    }
    for (auto &list : {&side.pads, &side.pours})
        for (auto b : *list)
            if (!cut(b) || b.x0 == b.x1 || b.y0 == b.y1) return {};
    for (auto &m : side.solids) {
        if (!cut(m.area) || m.area.x0 == m.area.x1 || m.area.y0 == m.area.y1 || !positive(m.top - m.bottom) ||
            !positive(m.rho20_ohm_m) || !std::isfinite(m.tcr_per_c))
            return {};
        zs.insert(zs.end(), {m.bottom, m.top});
    }
    auto x = mesh(xs, pitch, refinement), y = mesh(ys, pitch, refinement);
    // A bare foil with all contacts on the same face admits a 2D sheet solve.
    const bool planar = side.solids.empty() && side.alloy_z == 0 &&
                        std::all_of(side.taps.begin(), side.taps.end(), [](auto tap) { return tap.z == 0; });
    auto z = planar ? Axis{0} : mesh(zs, pitch, refinement);
    const auto nx = x.size(), ny = y.size(), nz = z.size();
    Grid g(nx, ny, nz);
    if (g.edges.empty() || (!planar && nz < 2)) return {};
    auto on = [&](const std::vector<Box> &boxes, Vec2 p) {
        return std::any_of(boxes.begin(), boxes.end(), [&](Box b) { return contains(b, p); });
    };
    // Integrate sigma*A/L on the four parallel edges of each brick.
    // An absent brick is insulating. Shared faces add in parallel.
    for (std::size_t k = planar ? 0 : 1; k < nz; ++k)
        for (std::size_t j = 1; j < ny; ++j)
            for (std::size_t i = 1; i < nx; ++i) {
                Vec2 p{std::midpoint(x[i - 1], x[i]), std::midpoint(y[j - 1], y[j])};
                double h = planar ? 0 : std::midpoint(z[k - 1], z[k]);
                double rho = 0;
                if (h >= -foil && h <= 0 && (on(side.pads, p) || on(side.pours, p))) rho = copper_rho;
                for (auto &m : side.solids)
                    if (h >= m.bottom && h <= m.top && contains(m.area, p)) {
                        if (rho) return {};
                        rho = m.rho20_ohm_m * (1 + m.tcr_per_c * (temp - 20));
                        if (!positive(rho)) return {};
                    }
                if (!rho) continue;
                const double len[] = {x[i] - x[i - 1], y[j] - y[j - 1], planar ? foil : z[k] - z[k - 1]};
                const auto origin = i - 1 + nx * (j - 1 + ny * (planar ? 0 : k - 1));
                if (planar) {
                    double sheet = 1e-6 * foil / rho;
                    for (int d = 0; d < 2; ++d) {
                        double value = 0.5 * sheet * len[1 - d] / len[d];
                        g.edges[origin][d] += value;
                        g.edges[origin + g.stride[1 - d]][d] += value;
                    }
                    continue;
                }
                for (int d = 0; d < 3; ++d) {
                    const int a = (d + 1) % 3, b = (d + 2) % 3;
                    double value = 1e-6 * len[a] * len[b] / (4 * rho * len[d]);
                    for (auto offset : {std::size_t{0}, g.stride[a], g.stride[b], g.stride[a] + g.stride[b]})
                        g.edges[origin + offset][d] += value;
                }
            }
    Axis v(g.edges.size(), std::numeric_limits<double>::quiet_NaN());
    std::vector<std::size_t> feed, alloy;
    for (std::size_t i = 0; i < v.size(); ++i) {
        Vec2 p{x[i % nx], y[i / nx % ny]};
        double h = z[i / (nx * ny)];
        if (h == side.alloy_z && contains(side.alloy, p)) {
            v[i] = 0;
            alloy.push_back(i);
        }
        if (h == 0 && contains(side.feed, p)) {
            if (v[i] == 0) return {};
            v[i] = 1;
            feed.push_back(i);
        }
    }
    if (feed.empty() || alloy.empty() || !g.solve(v)) return {};
    double current = 0;
    for (auto i : feed) current += g.flux(i, v);
    double returned = 0;
    for (auto i : alloy) returned -= g.flux(i, v);
    if (!positive(current) || !(std::abs(current - returned) <= current * 1e-7)) return {};
    // Require physical connectivity to the feed even for a zero-volt tap.
    std::vector<bool> seen(v.size());

    auto visit = [&](std::size_t i) {
        if (!seen[i]) {
            seen[i] = true;
            feed.push_back(i);
        }
    };
    // Only mark feed nodes reached over a conducting edge.
    for (std::size_t a = 0; a < feed.size(); ++a) {
        auto i = feed[a];
        for (int d = 0; d < 3; ++d) {
            auto s = g.stride[d];
            if (g.edges[i][d]) visit(i + s);
            if (i >= s && g.edges[i - s][d]) visit(i - s);
        }
    }
    if (!std::all_of(alloy.begin(), alloy.end(), [&](auto i) { return seen[i]; })) return {};
    auto index = [](const Axis &axis, double value) {
        return std::lower_bound(axis.begin(), axis.end(), value) - axis.begin();
    };
    Axis result;
    for (auto tap : side.taps) {
        auto i = index(x, tap.xy.x) + nx * (index(y, tap.xy.y) + ny * index(z, tap.z));
        if (!seen[i] || !std::isfinite(v[i])) return {};
        result.push_back(v[i] / current);
    }
    return result;
}
} // namespace

ShuntReport solve_shunt_spreading(const ShuntFixture &f) {
    auto n = f.positive.taps.size();
    if (!n || f.negative.taps.size() != n || !positive(f.nominal_ohm) || f.nominal_ohm > 0.01 ||
        !positive(f.pitch_um) || !positive(f.current_a) || !std::isfinite(f.ambient_c) ||
        !std::isfinite(f.hot_c) || f.hot_c < f.ambient_c || (f.terminals != 2 && f.terminals != 4))
        return {};
    ShuntReport report;
    auto run = [&](double temp, std::vector<ShuntReading> &readings) {
        Axis coarse(n, f.nominal_ohm), fine = coarse;
        for (auto side : {&f.positive, &f.negative}) {
            auto a = solve_side(*side, f.pitch_um, temp, 1), b = solve_side(*side, f.pitch_um, temp, 2);
            if (a.empty() || b.empty()) return false;
            for (std::size_t i = 0; i < n; ++i) {
                coarse[i] += a[i];
                fine[i] += b[i];
            }
        }
        for (std::size_t i = 0; i < n; ++i) {
            double delta = std::abs(coarse[i] - fine[i]) / fine[i];
            double indicated = f.current_a * (fine[i] / f.nominal_ohm);
            if (!positive(indicated) || !(delta <= 0.005)) return false;
            bool misplaced = false;
            for (auto side : {&f.positive, &f.negative}) {
                auto tap = side->taps[i];
                if (f.terminals == 4 && (tap.z != side->alloy_z || !contains(side->alloy, tap.xy)))
                    misplaced = true;
            }
            readings.push_back({fine[i], indicated, delta,
                                misplaced || std::abs(fine[i] - f.nominal_ohm) > 0.01 * f.nominal_ohm});
        }
        return true;
    };
    if (!run(f.ambient_c, report.ambient) || !run(f.hot_c, report.hot)) return {};
    report.unassessed = false;
    return report;
}

SenseBudget sense_budget(const SenseChain &c, double r, double amps, double dt, double spread, double drift) {
    if (!positive(r) || r > 0.01 || !std::isfinite(amps) || !std::isfinite(dt) || !limit(spread) ||
        !std::isfinite(drift) || !limit(c.offset_v) || !limit(c.offset_drift_v_per_c) ||
        !limit(c.shunt_tcr_per_c) || !limit(c.adc_offset_v) || !limit(c.adc_inl_v) || !limit(c.zero_residual_v) ||
        !limit(c.gain_residual_fraction) || !limit(c.source_ohm) || !positive(c.max_source_ohm.value_or(0)) ||
        !limit(c.trip_error_limit_a))
        return {};
    SenseBudget b;
    auto add = [](ErrorBudget &e, double value) {
        e.rss = std::hypot(e.rss, value);
        e.worst += value;
    };
    for (auto gain : c.gain_fraction) {
        if (!limit(gain)) return {};
        add(b.gain_fraction, *gain);
    }
    amps = std::abs(amps);
    dt = std::abs(dt);
    // Startup zero removes fixed offsets only. One-point span calibration
    // removes static spreading and gain, leaving drift and converter INL.
    ErrorBudget common;
    add(common, *c.offset_drift_v_per_c * dt / r);
    add(common, *c.shunt_tcr_per_c * dt * amps);
    add(common, std::abs(drift) * amps / r);
    add(common, *c.adc_inl_v / r);
    b.calibrated_a = common;
    add(b.calibrated_a, *c.zero_residual_v / r);
    add(b.calibrated_a, *c.gain_residual_fraction * amps);
    add(common, spread * amps / r);
    for (auto gain : c.gain_fraction) add(common, *gain * amps);
    b.zeroed_a = b.raw_a = common;
    add(b.zeroed_a, *c.zero_residual_v / r);
    add(b.raw_a, *c.offset_v / r);
    add(b.raw_a, *c.adc_offset_v / r);
    if (!std::isfinite(b.raw_a.worst + b.zeroed_a.worst + b.calibrated_a.worst + b.gain_fraction.worst)) return {};
    b.unassessed = false;
    b.adc_settled = *c.source_ohm <= *c.max_source_ohm;
    b.raw_trip_ok = b.adc_settled && b.raw_a.worst <= *c.trip_error_limit_a;
    b.zeroed_trip_ok = b.adc_settled && b.zeroed_a.worst <= *c.trip_error_limit_a;
    b.calibrated_trip_ok = b.adc_settled && b.calibrated_a.worst <= *c.trip_error_limit_a;
    return b;
}

PwmWindow low_side_window(const LowSidePwm &p) {
    if (!positive(p.frequency_hz) || !positive(p.bus_v) || !(p.duty >= 0 && p.duty <= 1) || !limit(p.blank_s) ||
        !limit(p.settle_s) || !limit(p.acquisition_s))
        return {};
    // Centre-aligned acquisition needs quiet time on both sides.
    double required = 2 * (*p.blank_s + *p.settle_s) + *p.acquisition_s;
    double available = (1 - p.duty) / p.frequency_hz;
    if (!positive(required) || !std::isfinite(available)) return {};
    double cap = std::max(0., 1 - required * p.frequency_hz);
    return {false, p.duty > cap || required * p.frequency_hz > 1, required, available, cap, cap * p.bus_v};
}
} // namespace kr
