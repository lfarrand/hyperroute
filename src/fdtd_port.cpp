// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/fdtd_port.hpp"
#include "kr/fdtd_materials.hpp"
#include "kr/fdtd_checkpoint.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <numbers>
#include <numeric>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace kr {
namespace {

using Complex = std::complex<double>;
constexpr double turn = 2 * std::numbers::pi;
constexpr double tolerance = 1e-6;

void check(bool valid, const char* message) {
    if (!valid) throw std::invalid_argument(message);
}

void check_band(FdtdBand b, double hz) {
    check(b.low_hz > 0 && b.low_hz < b.high_hz && std::isfinite(b.high_hz) &&
          hz >= b.low_hz && hz <= b.high_hz &&
          (b.model == FdtdLoss::conductivity || b.model == FdtdLoss::debye ||
           (b.model == FdtdLoss::djordjevic_sarkar && b.poles >= 4 && b.poles <= 8 &&
            (!b.reference_hz || (b.reference_hz >= b.low_hz && b.reference_hz <= b.high_hz)))),
          "Invalid frequency or loss band");
}

void check_material(const FieldLayer& l, FdtdLoss model) {
    check(std::isfinite(l.loss_tangent) && l.loss_tangent >= 0 &&
          std::isfinite(l.epsilon_r) && l.epsilon_r >= 1 &&
          (model != FdtdLoss::debye || l.epsilon_r * (1 - l.loss_tangent) >= 1),
          "Invalid dielectric or high-frequency permittivity");
}

double centre(FdtdBand b) {
    return std::midpoint(b.low_hz, b.high_hz);
}

// C is the capacitance at the band centre. D is C times the loss tangent.
// For a Debye pole, C(infinity) = C - D and the pole adds 2D at DC.
struct Edge {
    double& field;
    double length, capacitance, loss;
    double old = 0, pole = 0, mid = 0, impedance = 0;

    void predict(double dt, double relax, double omega) {
        const double charge = capacitance * (field * length - old);
        const double high = capacitance - (relax ? loss : 0);
        const double conductance = loss * (relax ? 2 * relax / dt : omega);
        impedance = 1 / (2 * high / dt + conductance);
        mid = old + impedance * (charge / dt + conductance * (pole - old));
    }

    double finish(double relax) {
        old = 2 * mid - old;
        field = old / length;
        pole += relax * (mid - pole);
        // Replace the centre-frequency energy in the CPU sum.
        return relax ? loss * (pole * pole - 0.5 * old * old) : 0;
    }
};

struct Path {
    std::vector<std::size_t> edges;
    double weight = 0, voltage = 0, inductor = 0;
};

struct Drive final : detail::FdtdCoupling {
    detail::FieldKernel* kernel = nullptr;
    std::vector<detail::Phasors> terms;
    const FdtdPort& port;
    FdtdReflection result;
    std::map<std::size_t, Path> paths;
    std::vector<Edge> edges;
    bool along_x;
    double omega, width, relax = 0;
    double peak = 0;
    std::size_t last_signal = 0;

    Drive(const FieldMesh& mesh, const FdtdPort& p)
        : port(p), result{p.z0, p.band, {}, {}},
          along_x(p.direction == FdtdDirection::positive_x || p.direction == FdtdDirection::negative_x),
          omega(turn * centre(p.band)) {
        if (p.band.model == FdtdLoss::djordjevic_sarkar) dispersion = &p.band;
        const auto& load = p.load;
        check(p.z0 > 0 && std::isfinite(p.z0) && load.henry >= 0 && std::isfinite(load.henry) &&
              load.farad >= 0 && std::isfinite(load.farad) &&
              (!load.ohms || (*load.ohms >= 0 && std::isfinite(*load.ohms))), "Invalid port or load");
        check(!p.frequencies_hz.empty(), "Specify at least one frequency");
        for (double hz : p.frequencies_hz) {
            check_band(p.band, hz);
            check(result.bins.empty() || hz > result.bins.back().hz, "Frequencies must increase");
            result.bins.push_back({hz, FdtdBinState::truncated, {}});
        }
        for (const auto& layer : mesh.layers)
            if (layer.epsilon_r) check_material(layer, p.band.model);
        const double sigma = p.pulse_sigma_hz ? p.pulse_sigma_hz : (p.band.high_hz - p.band.low_hz) / 2;
        width = 1 / (turn * sigma);
        check(width > 0 && std::isfinite(width), "Invalid pulse width");

        const bool forward = p.direction == FdtdDirection::positive_x || p.direction == FdtdDirection::positive_y;
        const auto size = along_x ? mesh.x.size() : mesh.y.size();
        check((along_x || p.direction == FdtdDirection::positive_y || p.direction == FdtdDirection::negative_y) &&
              p.plane < size && (forward ? p.plane + 1 < size : p.plane > 0), "Invalid reference plane");
        check(p.signal.conductor < mesh.conductors.size() && p.ground.conductor < mesh.conductors.size() &&
              p.signal.conductor != p.ground.conductor && p.signal.z < p.ground.z &&
              p.ground.z < mesh.z.size(), "Invalid terminals");
        for (auto node : p.strips) {
            check(node < (along_x ? mesh.y.size() : mesh.x.size()) && paths.try_emplace(node).second,
                  "Invalid or duplicate strip");
        }
        // A cell touches four nodes. Reject a gap with an intervening sheet
        // or with more than one conductor at either end.
        std::map<std::size_t, unsigned> contacts;
        for (const auto& cell : mesh.copper) {
            const auto x = along_x ? cell.x : cell.y;
            const auto y = along_x ? cell.y : cell.x;
            if (x > p.plane || p.plane - x > 1 || cell.z < p.signal.z || cell.z > p.ground.z) continue;
            const unsigned flag = cell.z == p.signal.z && cell.conductor == p.signal.conductor ? 1 :
                                  cell.z == p.ground.z && cell.conductor == p.ground.conductor ? 2 : 4;
            for (auto node : {y, y + 1})
                if (paths.contains(node)) contacts[node] |= flag;
        }
        for (auto it = paths.begin(); it != paths.end();) {
            if (contacts[it->first] != 3) {
                result.blocked.push_back(it->first);
                it = paths.erase(it);
            } else ++it;
        }
    }

    void edge(FdtdSite s, double& field, double length, double area, double c, double loss) override {
        if (dispersion) loss = 0; // The material kernel owns the stackup poles.
        if (s.component == FdtdSite::Ez && (along_x ? s.x : s.y) == port.plane &&
            s.z >= port.signal.z && s.z < port.ground.z) {
            auto it = paths.find(along_x ? s.y : s.x);
            if (it != paths.end()) {
                it->second.edges.push_back(edges.size());
                it->second.weight = area;
                edges.push_back({field, length, c, loss});
                return;
            }
        }
        if (loss) edges.push_back({field, length, c, loss});
    }

    void prepare(double dt) override {
        result.dt = dt;
        check(std::max(port.band.high_hz, centre(port.band) + 8 / (turn * width)) * dt < 0.5,
              "Pulse or band exceeds the sampling limit");
        if (port.band.model == FdtdLoss::debye) relax = dt / (1 / omega + dt / 2);
        double total = 0;
        for (auto it = paths.begin(); it != paths.end();) {
            if (it->second.edges.size() != port.ground.z - port.signal.z) {
                result.blocked.push_back(it->first);
                it = paths.erase(it);
                continue;
            }
            total += it->second.weight;
            ++it;
        }
        check(total > 0 && std::isfinite(total), "No live strip connects the terminals");
        for (auto& [node, path] : paths) {
            for (auto i : path.edges) gap_capacitances.emplace(&edges[i].field, &edges[i].capacitance);
            path.weight /= total;
            for (auto& bin : result.bins) bin.strips.push_back({node, {}, {}, 0});
        }
    }

    double after_curl(std::size_t step) override {
        const double dt = result.dt, time = (step + 0.5) * dt;
        const double t = time - 8 * width, u = t / width;
        const double source = u > 8 ? 0 : std::exp(-0.5 * u * u) * std::cos(omega * t);
        for (auto& e : edges) e.predict(dt, relax, omega);
        double energy = 0, signal = 0;
        const auto& load = port.load;
        const double cap = 2 * load.farad / dt;
        const double coil = load.henry ? dt / (2 * load.henry) : 0;
        std::size_t i = 0;
        terms.clear();
        for (auto& [node, path] : paths) {
            double free = 0, z = 0;
            for (auto j : path.edges) {
                free += edges[j].mid;
                z += edges[j].impedance;
            }
            // Solve the series gap and the parallel circuit at the same half step.
            const double w = path.weight;
            const bool shorted = load.ohms && !*load.ohms;
            const double g = load.ohms && !shorted ? 1 / *load.ohms : 0;
            const double drive = w * (source / port.z0 + cap * path.voltage) - path.inductor;
            const double admittance = w * (1 / port.z0 + g + cap + coil);
            const double current = shorted ? -free / z : (drive - admittance * free) / (1 + z * admittance);
            const double v = shorted ? 0 : free + z * current;
            const double amps = w * (source - v) / port.z0;
            for (auto j : path.edges) edges[j].mid += edges[j].impedance * current;
            path.voltage = 2 * v - path.voltage;
            path.inductor += 2 * w * coil * v;
            energy += 0.5 * (w * load.farad * path.voltage * path.voltage +
                             load.henry * path.inductor * path.inductor / w);
            signal = std::max({signal, std::abs(v), std::abs(source - v)});
            for (auto& bin : result.bins) {
                const auto phase = std::polar(1.0, -turn * bin.hz * time);
                if (kernel) {
                    terms.push_back({v * phase.real(), v * phase.imag(), amps * phase.real(), amps * phase.imag()});
                } else {
                    bin.strips[i].voltage += v * phase;
                    bin.strips[i].current += amps * phase;
                }
            }
            ++i;
        }
        if (kernel) {
            kernel->accumulate(terms);
            std::size_t j = 0;
            for (std::size_t strip = 0; strip < i; ++strip)
                for (auto& bin : result.bins) {
                    const auto& term = terms[j++];
                    bin.strips[strip].voltage = {term[0], term[1]};
                    bin.strips[strip].current = {term[2], term[3]};
                }
        }
        peak = std::max(peak, signal);
        if (signal > peak * 1e-8) last_signal = step + 1;
        for (auto& e : edges) energy += e.finish(relax);
        return energy;
    }

    void history(detail::FdtdArchive& archive) {
        archive.value(peak);
        archive.index(last_signal);
        for (auto& e : edges) {
            archive.value(e.old);
            archive.value(e.pole);
            // predict() overwrites mid and impedance before their next use.
        }
        for (auto& [node, path] : paths) {
            archive.value(path.voltage);
            archive.value(path.inductor);
        }
        for (auto& bin : result.bins)
            for (auto& strip : bin.strips) {
                archive.complex(strip.voltage);
                archive.complex(strip.current);
            }
    }

    void evaluate(const FdtdResult& run) {
        const double duration = run.steps * run.dt;
        const double tail = 3 / port.band.low_hz;
        for (const auto& sample : run.energy) {
            result.peak_j = std::max(result.peak_j, sample.joules);
            if (sample.step * run.dt >= duration - tail)
                result.residual_j = std::max(result.residual_j, sample.joules);
        }
        // An ideal short can keep all the fields at zero.
        result.converged = run.complete && duration >= 16 * width + tail &&
                           (run.steps - last_signal) * run.dt >= tail &&
                           result.residual_j <= result.peak_j * 1e-12;
        for (auto& bin : result.bins) {
            double reflected = 0;
            bool passive = true;
            for (auto& strip : bin.strips) {
                const double w = paths.at(strip.node).weight;
                strip.voltage *= 2.0 / run.steps;
                strip.current *= 2.0 / run.steps;
                strip.accepted_w = 0.5 * std::real(strip.voltage * std::conj(strip.current));
                bin.accepted_w += strip.accepted_w;
                bin.voltage += w * strip.voltage;
                bin.current += strip.current;
                const auto zi = (port.z0 / w) * strip.current;
                const double incoming = w * std::norm(strip.voltage + zi) / (8 * port.z0);
                const double outgoing = w * std::norm(strip.voltage - zi) / (8 * port.z0);
                passive = passive && outgoing <= 1.01 * incoming;
                reflected += outgoing;
            }
            if (!result.converged) continue;
            const auto incident = bin.voltage + port.z0 * bin.current;
            bin.incident_w = std::norm(incident) / (8 * port.z0);
            if (!(std::abs(incident) * duration > 1e-6 * width && bin.incident_w > 0)) {
                bin.state = FdtdBinState::weak;
                continue;
            }
            const auto s = (bin.voltage - port.z0 * bin.current) / incident;
            if (!(passive && std::abs(s) <= 1 + tolerance && reflected <= (1 + tolerance) * bin.incident_w &&
                  std::abs(bin.incident_w - reflected - bin.accepted_w) <= tolerance * bin.incident_w)) {
                bin.state = FdtdBinState::power_excess;
                continue;
            }
            bin.s11 = s;
            bin.state = FdtdBinState::valid;
        }
    }
};

std::string export_text(const FdtdReflection& r, bool json) {
    check(r.converged && r.z0 > 0 && std::isfinite(r.z0) && !r.bins.empty(), "Incomplete port calculation");
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(std::numeric_limits<double>::max_digits10);
    if (json) {
        out << "{\"z0_ohm\":" << r.z0 << ",\"band_hz\":[" << r.band.low_hz << ',' << r.band.high_hz
            << "],\"model\":\"";
        if (r.band.model == FdtdLoss::djordjevic_sarkar)
            out << "djordjevic_sarkar\",\"reference_hz\":" << (r.band.reference_hz ? r.band.reference_hz : centre(r.band))
                << ",\"poles\":" << r.band.poles;
        else out << (r.band.model == FdtdLoss::debye ? "debye\"" : "conductivity\"");
        if (r.impedance_sheet) out << ",\"conductor\":\"SIBC\",\"omitted\":[";
        else out << ",\"conductor\":\"PEC\",\"omitted\":[\"skin effect\",\"roughness\",";
        out << "\"body loss\",\"layers without a loss tangent\"],\"s11_hz_ri\":[";
    }
    else
        out << "# Hz S RI R " << r.z0 << '\n';
    double previous = 0;
    for (const auto& b : r.bins) {
        check_band(r.band, b.hz);
        check(b.hz > previous && b.state == FdtdBinState::valid && b.s11 &&
              std::abs(*b.s11) <= 1 + tolerance && b.incident_w > 0 && std::isfinite(b.incident_w) &&
              b.accepted_w >= -tolerance * b.incident_w && b.accepted_w <= (1 + tolerance) * b.incident_w,
              "Invalid reflection sample");
        if (json) {
            if (previous) out << ',';
            out << '[' << b.hz << ',' << b.s11->real() << ',' << b.s11->imag() << ']';
        } else {
            out << b.hz << ' ' << b.s11->real() << ' ' << b.s11->imag() << '\n';
        }
        previous = b.hz;
    }
    if (json) out << "]}";
    return out.str();
}

}  // namespace

Complex fdtd_permittivity(const FieldLayer& l, FdtdBand b, double hz) {
    check_band(b, hz);
    check_material(l, b.model);
    const double ratio = hz / centre(b);
    const double loss = l.epsilon_r * l.loss_tangent;
    if (b.model == FdtdLoss::djordjevic_sarkar)
        return fit_djordjevic_sarkar(l.epsilon_r, l.loss_tangent, b.reference_hz ? b.reference_hz : centre(b),
                                     b.low_hz, b.high_hz, b.poles).at(hz);
    if (b.model == FdtdLoss::conductivity) return {l.epsilon_r, -loss / ratio};
    return l.epsilon_r - loss + 2 * loss / Complex(1, ratio);
}

namespace {
FdtdReflection run_port_impl(const FieldMesh& mesh, const FdtdRequest& request, const FdtdPort& port,
                             detail::FieldKernel* kernel, detail::FdtdObserver* observer, FdtdResult& run) {
    check(request.initial.empty() && request.decay_fraction == 0, "Start with zero fields and use port decay");
    const bool x = port.direction == FdtdDirection::positive_x || port.direction == FdtdDirection::negative_x;
    const auto outside = [&](std::size_t i, int axis, std::size_t size) {
        return i >= request.cpml[axis] && i < size && size - i > request.cpml[axis];
    };
    check(outside(port.plane, x ? 0 : 1, x ? mesh.x.size() : mesh.y.size()) &&
          outside(port.signal.z, 2, mesh.z.size()) && outside(port.ground.z, 2, mesh.z.size()),
          "Reference plane or terminal outside the physical domain");
    for (auto node : port.strips)
        check(outside(node, x ? 1 : 0, x ? mesh.y.size() : mesh.x.size()), "Strip outside the physical domain");
    auto settings = request;
    settings.check_every = 1;
    Drive drive(mesh, port);
    drive.kernel = kernel;
    if (observer) {
        observer->drive = [&](detail::FdtdArchive& archive) { drive.history(archive); };
        run = detail::observe_cpu(mesh, settings, &drive, observer);
    } else {
        run = detail::solve_kernel(mesh, settings, &drive, kernel, port.strips.size() * port.frequencies_hz.size());
    }
    drive.evaluate(run);
    drive.result.impedance_sheet = kernel && kernel->impedance_sheet();
    return std::move(drive.result);
}
}  // namespace

FdtdReflection solve_fdtd_port(const FieldMesh& mesh, const FdtdRequest& request, const FdtdPort& port) {
    if (detail::magnetic_mesh(mesh) || port.band.model == FdtdLoss::djordjevic_sarkar)
        return solve_fdtd_material_port(mesh, request, port, {});
    FdtdResult run;
    return run_port_impl(mesh, request, port, nullptr, nullptr, run);
}

FdtdReflection detail::port_kernel(const FieldMesh& mesh, const FdtdRequest& request, const FdtdPort& port,
                                   FieldKernel* kernel) {
    FdtdResult run;
    return run_port_impl(mesh, request, port, kernel, nullptr, run);
}

FdtdReflection detail::observe_port(const FieldMesh& mesh, const FdtdRequest& request, const FdtdPort& port,
                                    FdtdObserver* observer, FdtdResult& run) {
    return run_port_impl(mesh, request, port, nullptr, observer, run);
}

std::string FdtdReflection::json() const {
    return export_text(*this, true);
}

void FdtdReflection::write_s1p(const std::filesystem::path& path) const {
    const auto text = export_text(*this, false);
    std::ofstream out;
    out.exceptions(std::ios::badbit | std::ios::failbit);
    out.open(path);
    out << text;
    out.close();
}

}  // namespace kr
