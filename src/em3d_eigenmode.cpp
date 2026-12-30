// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/em3d_eigenmode.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <numbers>
#include <stdexcept>

namespace kr::eigenmode {
namespace {
void require(bool valid) {
    if (!valid) throw std::invalid_argument("em.eigenmode.invalid");
}
bool positive(double x) { return std::isfinite(x) && x > 0; }

void normalize(std::vector<Sample>& slice) {
    if (slice.empty()) return;
    double e = 0, h = 0;
    std::complex<double> pivot{};
    auto magnitude = [](const Vector& v) {
        return std::hypot(std::abs(v[0]), std::abs(v[1]), std::abs(v[2]));
    };
    for (const auto& p : slice) {
        for (double x : p.xyz_mm) require(std::isfinite(x));
        for (auto x : p.e) {
            require(std::isfinite(std::abs(x)));
            if (std::abs(x) > std::abs(pivot)) pivot = x;
        }
        for (auto x : p.h) require(std::isfinite(std::abs(x)));
        e = std::max(e, magnitude(p.e));
        h = std::max(h, magnitude(p.h));
    }
    require(positive(e) && positive(h));
    const auto phase = std::conj(pivot) / std::abs(pivot);
    for (auto& p : slice) {
        for (auto& x : p.e) x = (x / e) * phase;
        for (auto& x : p.h) x = (x / h) * phase;
    }
}
}  // namespace

double Pole::unloaded_q() const {
    require(positive(frequency_hz) && positive(gamma_hz));
    const double q = .5 * frequency_hz / gamma_hz;
    require(positive(q));
    return q;
}

Pole rectangular(std::array<double, 3> length, std::array<int, 3> n, Family family, double dk,
                 double sigma, double loss_tan) {
    constexpr double pi = std::numbers::pi;
    constexpr double mu = 4e-7 * pi;
    require(positive(dk) && positive(sigma) && std::isfinite(loss_tan) && loss_tan >= 0);
    std::array<double, 3> k{};
    for (int i = 0; i < 3; ++i) {
        require(positive(length[i]) && n[i] >= 0);
        k[i] = n[i] / length[i];
    }
    const auto [x, y, z] = k;
    const double f = 149896229.0 * std::hypot(x, y, z) / std::sqrt(dk);
    // H_i has a sine along i and cosines along the other two coordinates.
    std::array<double, 3> h{};
    if (family == Family::TE) {
        require(z > 0 && (x > 0 || y > 0));
        h = {-x * z, -y * z, x * x + y * y};
    } else {
        require(x > 0 && y > 0);
        h = {y, -x, 0};
    }
    double volume = 0, wall = 0;
    for (int i = 0; i < 3; ++i) {
        if (!n[i]) continue;
        double energy = h[i] * h[i];
        double surface_ratio = 0;
        for (int j = 0; j < 3; ++j) {
            const double integral = length[j] / (n[j] ? 2 : 1);
            energy *= integral;
            if (j != i) surface_ratio += 2 / integral;
        }
        volume += energy;
        wall += energy * surface_ratio;
    }
    const double rs = std::sqrt(pi * f * mu / sigma);
    const double inverse_q = rs * wall / (2 * pi * f * mu * volume) + loss_tan;
    require(positive(f) && positive(.5 * f * inverse_q));
    return {f, .5 * f * inverse_q};
}

Report evaluate(std::span<const Mode> coarse, std::span<const Mode> fine,
                std::span<const Band> bands, double f_tol, double q_tol, double dc_hz) {
    for (double x : {f_tol, q_tol, dc_hz}) require(std::isfinite(x) && x >= 0);
    for (const auto& b : bands)
        require(!b.name.empty() && positive(b.low_hz) && b.low_hz <= b.high_hz && b.harmonics &&
                b.harmonics <= 10000 && positive(b.high_hz * b.harmonics));
    Report report;
    auto collect = [&](std::span<const Mode> modes, bool final) {
        std::map<unsigned, const Mode*> result;
        for (const auto& m : modes) {
            require(std::isfinite(m.pole.frequency_hz));
            if (std::abs(m.pole.frequency_hz) <= dc_hz) {
                if (final) ++report.rejected_dc;
                continue;
            }
            m.pole.unloaded_q();
            require(m.index && result.emplace(m.index, &m).second);
            double total = 0;
            for (auto parts : {&m.dielectric_fraction, &m.conductor_fraction})
                for (double p : *parts) {
                    require(p >= 0 && p <= 1);
                    total += p;
                }
            require(total <= 1.000001);
        }
        return result;
    };
    const auto old = collect(coarse, false);
    const auto current = collect(fine, true);
    report.resolved = !current.empty() && current.size() == old.size();
    for (auto [id, mode] : current) {
        Record r{};
        r.mode = *mode;
        normalize(r.mode.slice);
        const auto& p = mode->pole;
        if (auto it = old.find(id); it != old.end()) {
            const auto& prev = it->second->pole;
            r.relative_f = std::abs(prev.frequency_hz - p.frequency_hz) / p.frequency_hz;
            r.relative_q = std::abs(prev.unloaded_q() - p.unloaded_q()) / p.unloaded_q();
            r.converged = *r.relative_f <= f_tol && *r.relative_q <= q_tol;
        }
        for (const auto& b : bands)
            for (unsigned i = 1; i <= b.harmonics; ++i)
                if (p.frequency_hz >= b.low_hz * i && p.frequency_hz <= b.high_hz * i)
                    r.alerts.push_back({b.name, i});
        report.resolved &= r.converged;
        report.modes.push_back(std::move(r));
    }
    return report;
}
}  // namespace kr::eigenmode
