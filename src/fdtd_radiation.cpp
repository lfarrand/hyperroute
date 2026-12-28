// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/fdtd_radiation.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <numeric>
#include <stdexcept>
#include <utility>

namespace kr {
namespace {

using Index = std::array<std::size_t, 3>;
using Vector = std::array<double, 3>;
using Phasor = std::array<std::complex<double>, 3>;
constexpr double pi = std::numbers::pi;
constexpr double c = 299792458;
constexpr double impedance = 1.25663706212e-6 * c;

void require(bool ok, const char* message) {
    if (!ok) throw std::invalid_argument(message);
}

bool inside(FdtdBox box, Index p) {
    for (int d = 0; d < 3; ++d)
        if (p[d] <= box.low[d] || p[d] >= box.high[d]) return false;
    return true;
}

// Use the same cell centres, cutouts and body precedence as Grid::materials.
// The free-space Green function also requires an empty exterior.
void check_air(const FieldMesh& m, FdtdBox box) {
    for (const auto& cell : m.copper)
        require(inside(box, {cell.x, cell.y, cell.z}) &&
                inside(box, {cell.x + 1, cell.y + 1, cell.z + cell.vertical}),
                "Huygens box must strictly enclose all PEC");
    if (m.layers.empty() && m.bodies.empty()) return;
    for (std::size_t x = 0; x + 1 < m.x.size(); ++x) {
        for (std::size_t y = 0; y + 1 < m.y.size(); ++y) {
            const Vec2 q{std::midpoint(m.x[x], m.x[x + 1]), std::midpoint(m.y[y], m.y[y + 1])};
            const bool board = (m.outlines.empty() || std::any_of(m.outlines.begin(), m.outlines.end(),
                [&](const auto& ring) { return point_in_polygon(q, ring); })) &&
                std::none_of(m.cutouts.begin(), m.cutouts.end(),
                    [&](const auto& hole) { return point_in_shape(q, hole); });
            for (std::size_t z = 0; z + 1 < m.z.size(); ++z) {
                if (inside(box, {x, y, z}) && inside(box, {x + 1, y + 1, z + 1})) continue;
                const double h = std::midpoint(m.z[z], m.z[z + 1]);
                bool air = true;
                for (const auto& layer : m.layers)
                    if (board && layer.epsilon_r && h >= layer.top && h < layer.bottom)
                        air = layer.epsilon_r == 1 && layer.loss_tangent == 0;
                for (const auto& body : m.bodies)
                    if (body.bounds.contains(q) && h >= body.top && h < body.bottom)
                        air = body.epsilon_r == 1;
                require(air, "Dielectric at or outside the Huygens surface");
            }
        }
    }
}

template<class T>
T project(const std::array<T, 3>& field, const Vector& u) {
    return field[0] * u[0] + field[1] * u[1] + field[2] * u[2];
}

void balance(FdtdRadiation& r) {
    const auto& p = r.power;
    const double budget = p.accepted_w - p.loss_w;
    r.flux_error_w = std::abs(r.radiated_w - r.flux_w);
    r.budget_error_w = std::abs(r.radiated_w - budget);
    if (p.accepted_w <= p.resolution_w) return;
    // Compare each residual with its independent reference, in watts.
    if (p.accepted_w > p.incident_w || budget < 0 || r.flux_w < 0 ||
        r.flux_error_w > 0.05 * r.flux_w || r.budget_error_w > 0.05 * budget) {
        r.gain = FdtdGain::imbalance;
        return;
    }
    r.gain = FdtdGain::valid;
    r.efficiency = r.radiated_w / p.accepted_w;
    for (auto& sample : r.pattern)
        sample.realised_gain = 4 * pi * sample.watts_per_sr / p.incident_w;
}

}  // namespace

FdtdHuygens::FdtdHuygens(const FieldMesh& mesh, const FdtdRequest& request, FdtdBox box,
                         std::string source, const std::vector<double>& frequencies)
    : source_(std::move(source)) {
    require(mesh.pass && !source_.empty() && !frequencies.empty(), "Specify mesh, source and frequencies");
    const std::array axes{&mesh.x, &mesh.y, &mesh.z};
    Vector origin{};
    for (int d = 0; d < 3; ++d) {
        const auto& axis = *axes[d];
        const auto lo = box.low[d], hi = box.high[d], depth = request.cpml[d];
        require(depth && !request.magnetic_symmetry[d] && depth < lo && lo < hi &&
                hi < axis.size() && axis.size() - 1 - hi > depth, "Box touches boundary or absorber");
        require(nodes_ <= std::numeric_limits<std::size_t>::max() / axis.size(), "Grid size overflow");
        stride_[d] = nodes_;
        nodes_ *= axis.size();
        for (std::size_t i = 1; i < axis.size(); ++i)
            require(axis[i] > axis[i - 1] && std::isfinite(axis[i] - axis[i - 1]), "Invalid mesh spacing");
        origin[d] = std::midpoint(axis[lo], axis[hi]);
    }
    for (const auto& seed : request.initial)
        require(inside(box, {seed.site.x, seed.site.y, seed.site.z}), "Source outside Huygens box");
    check_air(mesh, box);
    for (int d = 0; d < 3; ++d) {
        const int a = (d + 1) % 3, b = (d + 2) % 3;
        Index p{};
        for (auto face : {box.low[d], box.high[d]}) {
            p[d] = face;
            const auto& line = *axes[d];
            // H is on the two neighbouring half cells. Interpolate to the E plane.
            const double weight = (line[face] - line[face - 1]) / (line[face + 1] - line[face - 1]);
            for (p[a] = box.low[a]; p[a] < box.high[a]; ++p[a]) {
                for (p[b] = box.low[b]; p[b] < box.high[b]; ++p[b]) {
                    Vector centre{};
                    double area = 1;
                    for (int i = 0; i < 3; ++i) {
                        const auto& axis = *axes[i];
                        const double u = axis[p[i]], v = axis[p[i] + (i != d)];
                        centre[i] = (std::midpoint(u, v) - origin[i]) * 1e-6;
                        if (i != d) area *= (v - u) * 1e-6;
                    }
                    const auto n = p[0] + stride_[1] * p[1] + stride_[2] * p[2];
                    panels_.push_back({n, d, face == box.low[d] ? -1.0 : 1.0, area, weight, centre});
                }
            }
        }
    }
    for (double hz : frequencies) {
        require(std::isfinite(hz) && hz > (spectra_.empty() ? 0 : spectra_.back().hz),
                "Specify increasing positive frequencies");
        spectra_.push_back({hz, {}});
        spectra_.back().currents.resize(panels_.size());
    }
}

void FdtdHuygens::sample(const FdtdResult& frame) {
    require(frame.steps == steps_ + 1 && frame.fields.size() == nodes_ &&
            frame.dt > 0 && (!steps_ || dt_ == frame.dt) && frame.dt * spectra_.back().hz < 0.5,
            "Check frame, time step and Nyquist limit");
    dt_ = frame.dt;
    steps_ = frame.steps;
    const auto& f = frame.fields;
    for (auto& bin : spectra_) {
        const double phase = -2 * pi * bin.hz * dt_;
        const auto e = std::polar(1.0, phase * steps_);
        const auto h = std::polar(1.0, phase * (steps_ - 0.5));
        for (std::size_t i = 0; i < panels_.size(); ++i) {
            const auto& panel = panels_[i];
            const auto n = panel.node;
            const int d = panel.normal, a = (d + 1) % 3, b = (d + 2) % 3;
            const auto magnetic = [&](int t) {
                const auto mean = [&](std::size_t j) {
                    return std::midpoint(f[j][t + 3], f[j + stride_[t]][t + 3]);
                };
                return std::lerp(mean(n - stride_[d]), mean(n), panel.weight);
            };
            // J = n x H, M = -n x E. E edges straddle the other tangent.
            auto& current = bin.currents[i];
            current[0] -= panel.sign * magnetic(b) * h;
            current[1] += panel.sign * magnetic(a) * h;
            current[2] += panel.sign * std::midpoint(f[n][b], f[n + stride_[a]][b]) * e;
            current[3] -= panel.sign * std::midpoint(f[n][a], f[n + stride_[b]][a]) * e;
        }
    }
}

FdtdRadiation FdtdHuygens::pattern(std::size_t channel, FdtdPower power, unsigned nt, unsigned np) const {
    require(steps_ && channel < spectra_.size() && nt >= 2 && np >= 4 &&
            nt < std::numeric_limits<unsigned>::max(), "Invalid channel, frame count or angular grid");
    for (double w : {power.incident_w, power.accepted_w, power.loss_w, power.resolution_w})
        require(std::isfinite(w) && w >= 0, "Invalid source power, loss or resolution");
    const auto& bin = spectra_[channel];
    FdtdRadiation result;
    result.source = source_;
    result.hz = bin.hz;
    result.power = power;
    const double scale = 2.0 / steps_;
    const double k = 2 * pi * bin.hz / c;
    for (std::size_t i = 0; i < panels_.size(); ++i) {
        const auto& p = panels_[i];
        const auto& j = bin.currents[i];
        // Real part of E x H* dotted with the outward normal.
        result.flux_w += 0.5 * scale * scale * p.sign * p.area *
                         std::real(j[0] * std::conj(j[3]) - j[1] * std::conj(j[2]));
    }
    for (unsigned t = 0; t <= nt; ++t) {
        const double theta = pi * t / nt, st = std::sin(theta), ct = std::cos(theta);
        for (unsigned f = 0; f < np; ++f) {
            const double phi = 2 * pi * f / np, sp = std::sin(phi), cp = std::cos(phi);
            const Vector radial{st * cp, st * sp, ct}, polar{ct * cp, ct * sp, -st}, azimuth{-sp, cp, 0};
            Phasor j{}, m{};
            for (std::size_t i = 0; i < panels_.size(); ++i) {
                const auto& p = panels_[i];
                const auto phase = std::polar(p.area * scale, k * project(p.centre, radial));
                for (int u = 0; u < 2; ++u) {
                    const int d = (p.normal + 1 + u) % 3;
                    j[d] += phase * bin.currents[i][u];
                    m[d] += phase * bin.currents[i][u + 2];
                }
            }
            // exp(+jwt) convention. Omit the common -jk exp(-jkr)/(4 pi r).
            const auto et = impedance * project(j, polar) + project(m, azimuth);
            const auto ep = impedance * project(j, azimuth) - project(m, polar);
            const double intensity = k * k * (std::norm(et) + std::norm(ep)) / (32 * pi * pi * impedance);
            result.pattern.push_back({theta, phi, intensity, {}, {}});
            if (t && t < nt) result.radiated_w += intensity * st * (pi / nt) * (2 * pi / np);
        }
    }
    require(std::isfinite(result.radiated_w) && std::isfinite(result.flux_w), "Non-finite surface fields");
    if (result.radiated_w > 0)
        for (auto& sample : result.pattern)
            sample.directivity = 4 * pi * sample.watts_per_sr / result.radiated_w;
    balance(result);
    return result;
}

std::vector<FdtdRadiation> solve_fdtd_radiation(const FieldMesh& mesh, const FdtdRequest& request,
                                               const FdtdPort& port, const FdtdRadiationRequest& r) {
    const auto& frequencies = port.frequencies_hz;
    require(r.losses_w.size() == frequencies.size() && !frequencies.empty() &&
            (!r.channel || (!r.resonance && *r.channel < frequencies.size())), "Invalid spectrum selection");
    const bool x = port.direction == FdtdDirection::positive_x || port.direction == FdtdDirection::negative_x;
    for (auto node : port.strips)
        for (auto z : {port.signal.z, port.ground.z})
            require(inside(r.box, {x ? port.plane : node, x ? node : port.plane, z}),
                    "Port outside Huygens box");

    auto settings = request;
    settings.probes.clear();
    auto channel = r.channel;
    std::optional<FdtdReflection> first;
    if (r.resonance) {
        first = solve_fdtd_port(mesh, settings, port);
        for (std::size_t i = 0; i < frequencies.size(); ++i) {
            const auto s = first->bins[i].s11;
            require(s.has_value(), "Cannot locate a minimum on an incomplete S11 curve");
            if (!channel || std::abs(*s) < std::abs(*first->bins[*channel].s11)) channel = i;
        }
    }
    FdtdHuygens surface(mesh, settings, r.box, r.source,
                        channel ? std::vector<double>{frequencies[*channel]} : frequencies);
    settings.observe = [&](const FdtdResult& frame) {
        surface.sample(frame);
        if (request.observe) request.observe(frame);
    };
    const auto reflection = solve_fdtd_port(mesh, settings, port);
    if (first)
        for (std::size_t i = 0; i < frequencies.size(); ++i)
            require(first->bins[i].s11 == reflection.bins[i].s11, "S11 changed on resonance replay");

    std::vector<FdtdRadiation> results;
    for (std::size_t i = 0; i < frequencies.size(); ++i) {
        if (channel && *channel != i) continue;
        const auto& bin = reflection.bins[i];
        const bool valid = bin.state == FdtdBinState::valid && bin.accepted_w >= 0;
        auto pattern = surface.pattern(results.size(), {bin.incident_w, valid ? bin.accepted_w : 0,
                                                       r.losses_w[i], r.resolution_w});
        if (!valid) pattern.gain = FdtdGain::invalid_port;
        results.push_back(std::move(pattern));
    }
    return results;
}

}  // namespace kr
