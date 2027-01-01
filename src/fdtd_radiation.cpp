// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/fdtd_radiation.hpp"
#include "kr/fdtd_materials.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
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
template<class AddLoss>
void check_air(const FieldMesh& m, FdtdBox box, AddLoss add_loss) {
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
                const double h = std::midpoint(m.z[z], m.z[z + 1]);
                bool magnetic = false;
                double er = 1, loss = 0;
                for (const auto& layer : m.layers)
                    if (board && layer.epsilon_r && h >= layer.top && h < layer.bottom) {
                        magnetic = layer.magnetic.active();
                        er = layer.epsilon_r;
                        loss = er * layer.loss_tangent;
                    }
                for (const auto& body : m.bodies)
                    if (body.bounds.contains(q) && h >= body.top && h < body.bottom) {
                        magnetic = body.magnetic.active();
                        er = body.epsilon_r;
                        loss = 0;
                    }
                if (er == 1 && !loss && !magnetic) continue;
                require(inside(box, {x, y, z}) && inside(box, {x + 1, y + 1, z + 1}),
                        "Dielectric at or outside the Huygens surface");
                if (loss) {
                    const double volume = (m.x[x + 1] - m.x[x]) * (m.y[y + 1] - m.y[y]) *
                                          (m.z[z + 1] - m.z[z]) * 1e-18;
                    add_loss(x, y, z, loss * volume);
                }
            }
        }
    }
}

template<class T>
T project(const std::array<T, 3>& field, const Vector& u) {
    return field[0] * u[0] + field[1] * u[1] + field[2] * u[2];
}

void balance(FdtdRadiation& r, bool have_budget = true) {
    const auto& p = r.power;
    for (double w : {p.incident_w, p.accepted_w, p.loss_w, p.resolution_w})
        require(std::isfinite(w) && w >= 0, "Invalid source power, loss or resolution");
    const double budget = p.accepted_w - p.loss_w;
    r.flux_error_w = std::abs(r.radiated_w - r.flux_w);
    if (!have_budget) return;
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

std::optional<FdtdPowerDrift> fdtd_power_drift(FdtdPowerSnapshot prefix, FdtdPowerSnapshot end,
                                              double resolution_w, double limit) {
    require(std::isfinite(limit) && limit >= 0 && std::isfinite(resolution_w) && resolution_w >= 0,
            "Invalid drift limit or power resolution");
    if (!prefix.loss_w || !end.loss_w || *prefix.loss_w < 0 || *end.loss_w < 0 ||
        !(end.accepted_w > resolution_w)) return {};
    const double accepted = (end.accepted_w - prefix.accepted_w) / end.accepted_w;
    const double flux = (end.flux_w - prefix.flux_w) / end.accepted_w;
    const double loss = (*end.loss_w - *prefix.loss_w) / end.accepted_w;
    if (!std::isfinite(accepted) || !std::isfinite(flux) || !std::isfinite(loss)) return {};
    const double drift = std::max({std::abs(accepted), std::abs(flux), std::abs(loss)});
    return FdtdPowerDrift{accepted, flux, loss, drift, drift > limit};
}

FdtdHuygens::FdtdHuygens(const FieldMesh& mesh, const FdtdRequest& request, FdtdBox box,
                         std::string source, const std::vector<double>& frequencies, const FdtdPort* port)
    : source_(std::move(source)), duration_(request.steps), boundary_(duration_ - duration_ / 3) {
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
    if (port) {
        band_ = port->band;
        z0_ = port->z0;
        const double sigma = port->pulse_sigma_hz ? port->pulse_sigma_hz : (band_->high_hz - band_->low_hz) / 2;
        pulse_width_ = 1 / (2 * pi * sigma);
        if (port->load.ohms && *port->load.ohms > 0) load_conductance_ = 1 / *port->load.ohms;
        const bool x = port->direction == FdtdDirection::positive_x || port->direction == FdtdDirection::negative_x;
        const auto& axis = x ? mesh.y : mesh.x;
        require(!port->strips.empty() && port->signal.z < port->ground.z, "Invalid gap");
        for (auto node : port->strips) {
            const auto u = x ? port->plane : node, v = x ? node : port->plane;
            for (auto z : {port->signal.z, port->ground.z})
                require(inside(box, {u, v, z}), "Port outside Huygens box");
            gaps_.push_back({node, u + stride_[1] * v + stride_[2] * port->signal.z,
                             axis[node + 1] - axis[node - 1]});
        }
        for (auto z = port->signal.z; z < port->ground.z; ++z)
            lengths_.push_back((mesh.z[z + 1] - mesh.z[z]) * 1e-6);
    }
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
    // Each cell contributes a quarter of its volume to each parallel Yee
    // edge. Coalesce shared edges. Bound even a solid lossy box by the same
    // phasor budget as the four surface currents, or withhold the comparison.
    std::map<std::pair<std::size_t, int>, double> volumes;
    check_air(mesh, box, [&](std::size_t x, std::size_t y, std::size_t z, double volume) {
        if (!port || !loss_available_) return;
        const auto n = x + stride_[1] * y + stride_[2] * z;
        for (int d = 0; d < 3; ++d) {
            const auto a = stride_[(d + 1) % 3], b = stride_[(d + 2) % 3];
            for (auto edge : {n, n + a, n + b, n + a + b})
                volumes[{edge, d}] += volume / 4;
        }
        if (volumes.size() > 4 * panels_.size()) {
            loss_available_ = false;
            volumes.clear();
        }
    });
    for (const auto& [edge, volume] : volumes)
        edges_.push_back({edge.first, edge.second, volume});
    for (double hz : frequencies) {
        require(std::isfinite(hz) && hz > (spectra_.empty() ? 0 : spectra_.back().hz),
                "Specify increasing positive frequencies");
        auto& bin = spectra_.emplace_back();
        bin.hz = hz;
        bin.currents.resize(panels_.size());
        bin.electric.resize(edges_.size());
        bin.strips.resize(gaps_.size());
    }
}

// Use the same half-step Gaussian and midpoint voltage as the gap circuit.
// Save powers per unit strip weight: only the final port result tells us
// which strips made contact and therefore share the source and load.
void FdtdHuygens::sample_gap(const FdtdResult& frame) {
    const double time = (steps_ - 0.5) * dt_, t = time - 8 * pulse_width_, u = t / pulse_width_;
    const double omega = 2 * pi * std::midpoint(band_->low_hz, band_->high_hz);
    const double source = u > 8 ? 0 : std::exp(-0.5 * u * u) * std::cos(omega * t);
    for (auto& gap : gaps_) {
        double voltage = 0;
        for (std::size_t j = 0; j < lengths_.size(); ++j)
            voltage += frame.fields[gap.base + j * stride_[2]][2] * lengths_[j];
        gap.mid = std::midpoint(gap.previous, voltage);
        gap.previous = voltage;
    }
    for (auto& bin : spectra_) {
        const auto phase = std::polar(1.0, -2 * pi * bin.hz * time);
        bin.drive += source * phase;
        for (std::size_t i = 0; i < gaps_.size(); ++i) {
            auto& strip = bin.strips[i];
            strip.voltage += gaps_[i].mid * phase;
            if (steps_ == boundary_) {
                const double scale = 2.0 / duration_;
                const auto v = strip.voltage * scale;
                const auto current = (bin.drive * scale - v) / z0_;
                strip.accepted = 0.5 * std::real(v * std::conj(current));
                strip.load = 0.5 * load_conductance_ * std::norm(v);
            }
        }
    }
}

void FdtdHuygens::sample(const FdtdResult& frame) {
    require(frame.steps == steps_ + 1 && frame.fields.size() == nodes_ &&
            frame.dt > 0 && (!steps_ || dt_ == frame.dt) && frame.dt * spectra_.back().hz < 0.5,
            "Check frame, time step and Nyquist limit");
    dt_ = frame.dt;
    steps_ = frame.steps;
    const auto& f = frame.fields;
    if (band_ && steps_ <= boundary_) sample_gap(frame);
    for (auto& bin : spectra_) {
        const double phase = -2 * pi * bin.hz * dt_;
        const auto e = std::polar(1.0, phase * steps_);
        const auto h = std::polar(1.0, phase * (steps_ - 0.5));
        for (std::size_t i = 0; i < edges_.size(); ++i) {
            const auto& edge = edges_[i];
            bin.electric[i] += f[edge.node][edge.axis] * e;
        }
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
        if (band_ && steps_ == boundary_) {
            const double scale = 2.0 / duration_;
            bin.prefix_flux = flux(bin, scale);
            bin.prefix_loss = dielectric_loss(bin, scale);
        }
    }
}

std::optional<double> FdtdHuygens::dielectric_loss(const Spectrum& bin, double scale) const {
    if (!band_ || !loss_available_ || band_->model == FdtdLoss::djordjevic_sarkar) return {};
    // 1/2 integral sigma(f) |E|^2 dV. The volume weights include er * tan(delta).
    constexpr double eps = 1 / (1.25663706212e-6 * c * c);
    const auto& band = *band_;
    const double centre = std::midpoint(band.low_hz, band.high_hz);
    const double ratio = bin.hz / centre;
    const double factor = band.model == FdtdLoss::conductivity ? centre : bin.hz * 2 * ratio / (1 + ratio * ratio);
    double sum = 0;
    for (std::size_t i = 0; i < edges_.size(); ++i)
        sum += edges_[i].weighted_volume * std::norm(bin.electric[i]);
    return pi * eps * factor * scale * scale * sum;
}

double FdtdHuygens::flux(const Spectrum& bin, double scale) const {
    double watts = 0;
    for (std::size_t i = 0; i < panels_.size(); ++i) {
        const auto& p = panels_[i];
        const auto& j = bin.currents[i];
        // Real part of E x H* dotted with the outward normal.
        watts += 0.5 * scale * scale * p.sign * p.area *
                 std::real(j[0] * std::conj(j[3]) - j[1] * std::conj(j[2]));
    }
    return watts;
}

FdtdRadiation FdtdHuygens::far_field(std::size_t channel, unsigned nt, unsigned np) const {
    require(steps_ && channel < spectra_.size() && nt >= 2 && np >= 4 &&
            nt < std::numeric_limits<unsigned>::max(), "Invalid channel, frame count or angular grid");
    const auto& bin = spectra_[channel];
    FdtdRadiation result;
    result.source = source_;
    result.hz = bin.hz;
    const double scale = 2.0 / steps_;
    const double k = 2 * pi * bin.hz / c;
    result.flux_w = flux(bin, scale);
    result.dielectric_loss_w = dielectric_loss(bin, scale);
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
    return result;
}

FdtdRadiation FdtdHuygens::pattern(std::size_t channel, FdtdPower power, unsigned nt, unsigned np) const {
    auto result = far_field(channel, nt, np);
    result.power = power;
    balance(result);
    return result;
}

FdtdRadiation FdtdHuygens::port_pattern(std::size_t channel, const FdtdBin& end, double resolution_w,
                                         std::optional<double> loss_w, double limit,
                                         const FdtdMaterialBudget* materials) const {
    require(band_ && steps_ && channel < spectra_.size() && end.hz == spectra_[channel].hz,
            "Missing port or mismatched frequency");
    const auto& bin = spectra_[channel];
    require(std::isfinite(limit) && limit >= 0, "Invalid power drift limit");
    const bool valid = steps_ == duration_ && end.state == FdtdBinState::valid && end.accepted_w >= 0;
    // The common transverse dimension cancels in the live strips' area ratios.
    double width = 0, accepted = 0, load = 0, prefix_load = 0;
    for (const auto& strip : end.strips) {
        const auto gap = std::find_if(gaps_.begin(), gaps_.end(), [&](const Gap& g) { return g.node == strip.node; });
        require(gap != gaps_.end(), "Unknown port strip");
        const auto& prefix = bin.strips[gap - gaps_.begin()];
        width += gap->width;
        accepted += gap->width * prefix.accepted;
        prefix_load += gap->width * prefix.load;
        load += gap->width * 0.5 * load_conductance_ * std::norm(strip.voltage);
    }
    require(width > 0, "No live port strips");
    auto result = far_field(channel, 36, 72);
    auto prefix_loss = bin.prefix_loss;
    if (materials && !materials->spectrum.empty()) {
        auto channel_loss = [&](const auto& spectrum) -> const FdtdMaterialPower& {
            auto it = std::find_if(spectrum.begin(), spectrum.end(), [&](auto& p) { return p.hz == end.hz; });
            require(it != spectrum.end(), "Missing material power channel");
            return *it;
        };
        const auto& power = channel_loss(materials->spectrum);
        result.conductor_loss_w = power.conductor_w;
        result.magnetic_loss_w = power.magnetic_w;
        // The ADE budget replaces the conventional loss monitor for a
        // broadband stack. Otherwise it adds only explicit region losses.
        if (band_->model == FdtdLoss::djordjevic_sarkar) {
            result.dielectric_loss_w = 0;
            prefix_loss = 0;
        }
        if (result.dielectric_loss_w) *result.dielectric_loss_w += power.dielectric_w;
        if (prefix_loss && valid && boundary_ != duration_) {
            const auto& prefix = channel_loss(materials->prefix);
            *prefix_loss += prefix.conductor_w + prefix.magnetic_w + prefix.dielectric_w;
        }
    }
    const auto dielectric = result.dielectric_loss_w;
    const double measured = dielectric.value_or(0) + load / width + result.conductor_loss_w + result.magnetic_loss_w;
    result.power = {end.incident_w, valid ? end.accepted_w : 0, loss_w.value_or(measured), resolution_w};
    balance(result, dielectric || loss_w);
    if (!valid) result.gain = FdtdGain::invalid_port;
    if (!valid || boundary_ == duration_ || !prefix_loss || !dielectric ||
        (loss_w && *loss_w != measured)) return result;

    result.power_drift = fdtd_power_drift({accepted / width, bin.prefix_flux, *prefix_loss + prefix_load / width},
                                          {end.accepted_w, result.flux_w, measured}, resolution_w, limit);
    if (result.gain == FdtdGain::valid && result.power_drift && result.power_drift->provisional)
        result.gain = FdtdGain::provisional;
    return result;
}

std::vector<FdtdRadiation> solve_fdtd_radiation(const FieldMesh& mesh, const FdtdRequest& request,
                                               const FdtdPort& port, const FdtdRadiationRequest& r) {
    const auto& frequencies = port.frequencies_hz;
    require(std::isfinite(r.power_drift_limit) && r.power_drift_limit >= 0, "Invalid power drift limit");
    require((r.losses_w.empty() || r.losses_w.size() == frequencies.size()) && !frequencies.empty() &&
            (!r.channel || (!r.resonance && *r.channel < frequencies.size())), "Invalid spectrum selection");
    auto settings = request;
    settings.probes.clear();
    auto channel = r.channel;
    std::optional<FdtdReflection> first;
    const FdtdMaterials empty;
    const auto& materials = r.materials ? *r.materials : empty;
    for (const auto& region : materials.regions)
        require(inside(r.box, region.first) && inside(r.box, region.end), "Material outside Huygens box");
    if (r.resonance) {
        first = solve_fdtd_material_port(mesh, settings, port, materials);
        for (std::size_t i = 0; i < frequencies.size(); ++i) {
            const auto s = first->bins[i].s11;
            require(s.has_value(), "Cannot locate a minimum on an incomplete S11 curve");
            if (!channel || std::abs(*s) < std::abs(*first->bins[*channel].s11)) channel = i;
        }
    }
    FdtdHuygens surface(mesh, settings, r.box, r.source,
                        channel ? std::vector<double>{frequencies[*channel]} : frequencies, &port);
    settings.observe = [&](const FdtdResult& frame) {
        surface.sample(frame);
        if (request.observe) request.observe(frame);
    };
    FdtdMaterialBudget budget;
    const auto reflection = solve_fdtd_material_port(mesh, settings, port, materials, &budget);
    if (first)
        for (std::size_t i = 0; i < frequencies.size(); ++i)
            require(first->bins[i].s11 == reflection.bins[i].s11, "S11 changed on resonance replay");

    std::vector<FdtdRadiation> results;
    for (std::size_t i = 0; i < frequencies.size(); ++i) {
        if (channel && *channel != i) continue;
        std::optional<double> loss;
        if (!r.losses_w.empty()) loss = r.losses_w[i];
        results.push_back(surface.port_pattern(results.size(), reflection.bins[i], r.resolution_w,
                                               loss, r.power_drift_limit, &budget));
    }
    return results;
}

}  // namespace kr
