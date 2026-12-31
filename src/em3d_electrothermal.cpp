// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/em3d_electrothermal.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace kr {
namespace {
void check(bool ok, const char* message) {
    if (!ok) throw std::invalid_argument(message);
}
bool positive(double x) {
    return x > 0 && std::isfinite(x);
}

std::vector<RfHotCell> update(const RfHeatProblem& p, const std::vector<double>& temperatures) {
    check(temperatures.size() == p.cells.size(), "em.heat: thermal grid mismatch");
    std::vector<RfHotCell> hot;
    for (std::size_t i = 0; i < p.cells.size(); ++i) {
        auto& c = p.cells[i];
        double dt = temperatures[i] - p.ambient_c;
        double resistance = 1 + c.resistivity_per_k * dt;
        double stretch = 1 + c.cte_per_k.value_or(0) * dt;
        RfHotCell cell{c.position_m, temperatures[i], c.sigma_s_m / resistance,
                       c.dk * (1 + c.tcdk_per_k.value_or(0) * dt), c.df * (1 + c.df_per_k * dt)};
        check(positive(temperatures[i] + 273.15) && positive(resistance) && positive(stretch) &&
                  positive(cell.dk) && cell.sigma_s_m >= 0 && std::isfinite(cell.sigma_s_m) &&
                  cell.df >= 0 && std::isfinite(cell.df),
              "em.heat: invalid material or temperature");
        for (int j = 0; j < 3; ++j) {
            cell.position_m[j] += (stretch - 1) * (cell.position_m[j] - p.anchor_m[j]);
            check(std::isfinite(cell.position_m[j]), "em.heat: invalid displacement");
        }
        hot.push_back(cell);
    }
    return hot;
}

std::vector<double> integrate(const RfSolution& s, double power, RfHeatResult& out) {
    check(s.dissipated_w >= 0 && s.dissipated_w <= power && positive(s.resonance_hz) &&
              s.s21_magnitude >= 0 && s.s21_magnitude <= 1,
          "em.heat: invalid passive RF solution");
    std::vector<double> watts(out.hot.size());
    double total = 0;
    for (auto map : {&s.conductor, &s.dielectric})
        for (auto [cell, measure, density] : *map) {
            check(cell < watts.size() && positive(measure) && density >= 0 && std::isfinite(density),
                  "em.heat: invalid loss sample");
            double q = measure * density;
            watts[cell] += q;
            total += q;
        }
    double error = std::abs(total - s.dissipated_w);
    check(error <= .02 * s.dissipated_w + 4 * std::numeric_limits<double>::epsilon() * s.dissipated_w,
          "em.heat: loss map differs by more than 2 percent");
    if (s.dissipated_w > 0)
        out.worst_power_error = std::max(out.worst_power_error, error / s.dissipated_w);
    return watts;
}

RfHeatResult iterate(const RfHeatProblem& p, double power) {
    RfHeatResult out;
    bool known =
        std::all_of(p.cells.begin(), p.cells.end(), [](auto& c) { return c.tcdk_per_k && c.cte_per_k; });
    std::vector<double> t(p.cells.size(), p.ambient_c);
    out.hot = update(p, t);
    auto em = p.em(out.hot, power);
    auto q = integrate(em, power, out);
    const double cold_f = em.resonance_hz, cold_s = em.s21_magnitude;
    while (out.iterations < p.max_iterations) {
        ++out.iterations;
        auto next = p.thermal(q);
        out.hot = update(p, next);
        out.max_temperature_c = *std::max_element(next.begin(), next.end());
        double change = 0;
        for (std::size_t i = 0; i < t.size(); ++i)
            change = std::max(change, std::abs(t[i] - next[i]));
        t = std::move(next);
        double last_f = em.resonance_hz;
        em = p.em(out.hot, power);
        q = integrate(em, power, out);
        if (!p.two_way || (change <= p.temperature_tolerance_k &&
                           std::abs(em.resonance_hz - last_f) <= p.frequency_tolerance_hz)) {
            if (!known)
                out.status = RfHeatStatus::Unassessed;
            else {
                out.status = p.two_way ? RfHeatStatus::Converged : RfHeatStatus::OneWay;
                out.delta_f_hz = em.resonance_hz - cold_f;
                out.delta_s21_magnitude = em.s21_magnitude - cold_s;
            }
            return out;
        }
    }
    return out;
}
}  // namespace

RfHeatResult solve_rf_heat(const RfHeatProblem& p, double incident_w) {
    check(!p.cells.empty() && p.em && p.thermal && positive(incident_w) &&
              positive(p.temperature_tolerance_k) && positive(p.frequency_tolerance_hz) &&
              p.max_iterations > 0 && p.max_iterations <= 10000 && positive(p.limit_c - p.ambient_c) &&
              (!p.ceiling_search_upper_w || positive(*p.ceiling_search_upper_w)),
          "em.heat: invalid problem");
    auto result = iterate(p, incident_w);
    if (p.ceiling_search_upper_w && result.status == RfHeatStatus::Converged) {
        // Re-solve at every power. A one-point linear extrapolation can miss
        // feedback. Do not certify a ceiling on an unbracketed or failed solve.
        double lo = 0, hi = *p.ceiling_search_upper_w;
        auto upper = iterate(p, hi);
        if (upper.status != RfHeatStatus::Converged || upper.max_temperature_c < p.limit_c) return result;
        for (int step = 0; step < 36; ++step) {
            double mid = lo + (hi - lo) / 2;
            auto trial = iterate(p, mid);
            if (trial.status != RfHeatStatus::Converged) return result;
            if (trial.max_temperature_c < p.limit_c - p.temperature_tolerance_k)
                lo = mid;
            else
                hi = mid;
        }
        if (lo > 0) result.safe_cw_w = lo;
    }
    return result;
}
}  // namespace kr
