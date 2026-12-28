// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/fdtd_multiport_tdr.hpp"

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
#include <tuple>
#include <utility>

namespace kr {
namespace {
using Complex = std::complex<double>;
constexpr double turn = 2 * std::numbers::pi;

void require(bool ok, const char* reason) {
    if (!ok) throw std::invalid_argument(reason);
}

bool positive(double x) { return x > 0 && std::isfinite(x); }

bool along_x(FdtdDirection d) {
    return d == FdtdDirection::positive_x || d == FdtdDirection::negative_x;
}

void validate(const std::vector<FdtdNetworkPort>& ports) {
    require(!ports.empty(), "No ports");
    const auto& first = ports.front().gap;
    for (const auto& terminal : ports) {
        const auto& p = terminal.gap;
        require((terminal.polarity == 1 || terminal.polarity == -1) && positive(p.z0) &&
                !p.load.ohms && !p.load.henry && !p.load.farad, "Invalid reference, polarity or extra load");
        require((along_x(p.direction) || p.direction == FdtdDirection::positive_y ||
                 p.direction == FdtdDirection::negative_y) && !p.strips.empty() &&
                p.signal.conductor != p.ground.conductor && p.signal.z < p.ground.z, "Invalid gap");
        require(p.band.model == first.band.model && p.band.low_hz == first.band.low_hz &&
                p.band.high_hz == first.band.high_hz && p.frequencies_hz == first.frequencies_hz &&
                !p.frequencies_hz.empty(), "Ports must share a sweep");
    }
    double last = 0;
    for (double hz : first.frequencies_hz) {
        require(hz > last, "Frequencies must increase");
        fdtd_permittivity(FieldLayer{"", "", 0, 0, 1, 0}, first.band, hz);
        last = hz;
    }
}

// Each active gap edge and each lossy edge is advanced exactly once, even
// when it is both. The half-step voltage is affine in the terminal current.
struct Edge {
    double& field;
    double length, c, loss;
    double old = 0, pole = 0, mid = 0, resistance = 0;
};

struct Strip {
    std::size_t port, depth;
    std::vector<std::size_t> edges;
    double area = 0;
};

using Node = std::tuple<std::size_t, std::size_t, std::size_t>;

struct Experiment final : detail::FdtdCoupling {
    const std::vector<FdtdNetworkPort>& ports;
    std::size_t drive;
    double omega, width, dt = 0, relax = 0, peak = 0, tail_peak = 0;
    std::size_t steps;
    std::size_t last_signal = 0;
    std::vector<Edge> edges;
    std::vector<Strip> strips;
    std::map<Node, std::size_t> locations;
    std::vector<double> areas, voltage;
    std::vector<Complex> incident;
    FdtdMatrix outgoing;

    Experiment(const FieldMesh& mesh, const FdtdRequest& request,
               const std::vector<FdtdNetworkPort>& terminals, std::size_t active)
        : ports(terminals), drive(active), steps(request.steps), areas(ports.size()), voltage(ports.size()),
          incident(ports[drive].gap.frequencies_hz.size()), outgoing(ports.size(), incident) {
        const auto& source = ports[drive].gap;
        const auto band = source.band;
        const double centre = std::midpoint(band.low_hz, band.high_hz);
        omega = turn * centre;
        width = 1 / (turn * (source.pulse_sigma_hz ? source.pulse_sigma_hz : (band.high_hz - band.low_hz) / 2));
        require(positive(width), "Invalid pulse width");
        for (const auto& layer : mesh.layers)
            if (layer.epsilon_r) fdtd_permittivity(layer, band, centre);

        const auto inside = [&](std::size_t i, int axis, std::size_t size) {
            return i >= request.cpml[axis] && i < size && size - i > request.cpml[axis];
        };
        for (std::size_t i = 0; i < ports.size(); ++i) {
            const auto& p = ports[i].gap;
            const bool x = along_x(p.direction);
            const bool forward = p.direction == FdtdDirection::positive_x || p.direction == FdtdDirection::positive_y;
            const auto size = x ? mesh.x.size() : mesh.y.size();
            require(inside(p.plane, x ? 0 : 1, size) && (forward ? p.plane + 1 < size : p.plane > 0) &&
                    inside(p.signal.z, 2, mesh.z.size()) && inside(p.ground.z, 2, mesh.z.size()) &&
                    p.signal.conductor < mesh.conductors.size() && p.ground.conductor < mesh.conductors.size(),
                    "Invalid reference plane or terminals");
            for (auto node : p.strips) {
                require(inside(node, x ? 1 : 0, x ? mesh.y.size() : mesh.x.size()), "Strip outside domain");
                const auto a = x ? p.plane : node, b = x ? node : p.plane;
                unsigned contacts = 0;
                for (const auto& cell : mesh.copper) {
                    if (cell.x > a || a - cell.x > 1 || cell.y > b || b - cell.y > 1 ||
                        cell.z < p.signal.z || cell.z > p.ground.z) continue;
                    contacts |= cell.z == p.signal.z && cell.conductor == p.signal.conductor ? 1 :
                                cell.z == p.ground.z && cell.conductor == p.ground.conductor ? 2 : 4;
                }
                require(contacts == 3, "Missing or blocked terminal contact");
                for (auto z = p.signal.z; z < p.ground.z; ++z)
                    require(locations.emplace(Node{a, b, z}, strips.size()).second, "Overlapping port strips");
                strips.push_back({i, p.ground.z - p.signal.z, {}});
            }
        }
    }

    void edge(FdtdSite site, double& field, double length, double area, double c, double loss) override {
        auto it = site.component == FdtdSite::Ez ? locations.find({site.x, site.y, site.z}) : locations.end();
        if (it != locations.end()) {
            auto& strip = strips[it->second];
            strip.edges.push_back(edges.size());
            strip.area = area;
        } else if (!loss) return;
        edges.push_back({field, length, c, loss});
    }

    void prepare(double interval) override {
        dt = interval;
        const auto band = ports[drive].gap.band;
        require(std::max(turn * band.high_hz, omega + 8 / width) * dt < std::numbers::pi,
                "Pulse or band exceeds the sampling limit");
        if (band.model == FdtdLoss::debye) relax = dt / (1 / omega + dt / 2);
        for (const auto& strip : strips) {
            require(strip.edges.size() == strip.depth && positive(strip.area), "Interrupted gap");
            areas[strip.port] += strip.area;
        }
        for (auto& e : edges) {
            const double high = e.c - (relax ? e.loss : 0);
            e.resistance = 1 / (2 * high / dt + e.loss * (relax ? 2 * relax / dt : omega));
        }
    }

    double after_curl(std::size_t step) override {
        const double time = (step + 0.5) * dt, t = time - 8 * width, u = t / width;
        const double source = u > 8 ? 0 : std::exp(-0.5 * u * u) * std::cos(omega * t);
        for (auto& e : edges) {
            const double displacement = e.c * (e.field * e.length - e.old) / dt;
            const double g = e.loss * (relax ? 2 * relax / dt : omega);
            e.mid = e.old + e.resistance * (displacement + g * (e.pole - e.old));
        }
        std::fill(voltage.begin(), voltage.end(), 0);
        double signal = std::abs(source);
        for (const auto& strip : strips) {
            const auto i = strip.port;
            const double weight = strip.area / areas[i];
            double free = 0, series = 0;
            for (auto j : strip.edges) {
                free += edges[j].mid;
                series += edges[j].resistance;
            }
            // A zero Thevenin voltage leaves the reference resistance connected.
            const double current = ((i == drive ? source : 0) - free) / (ports[i].gap.z0 / weight + series);
            for (auto j : strip.edges) edges[j].mid += edges[j].resistance * current;
            const double v = free + series * current;
            voltage[i] += weight * v;
            signal = std::max(signal, std::abs(v));
        }
        peak = std::max(peak, signal);
        if (signal > peak * 1e-8) last_signal = step + 1;
        const auto& p = ports[drive].gap;
        if (time >= steps * dt - 3 / p.band.low_hz) tail_peak = std::max(tail_peak, signal);
        for (std::size_t k = 0; k < incident.size(); ++k) {
            const auto phase = std::polar(1.0, -turn * p.frequencies_hz[k] * time);
            incident[k] += source * phase;
            for (std::size_t i = 0; i < ports.size(); ++i)
                outgoing[i][k] += (2 * voltage[i] - (i == drive ? source : 0)) * phase;
        }
        double energy = 0;
        for (auto& e : edges) {
            e.old = 2 * e.mid - e.old;
            e.field = e.old / e.length;
            e.pole += relax * (e.mid - e.pole);
            if (relax) energy += e.loss * (e.pole * e.pole - 0.5 * e.old * e.old);
        }
        return energy;
    }

    void collect(const FdtdResult& run, std::vector<FdtdScattering>& bins) const {
        const auto& p = ports[drive].gap;
        const double tail = 3 / p.band.low_hz;
        double maximum = 0, residual = 0;
        for (const auto& sample : run.energy) {
            maximum = std::max(maximum, sample.joules);
            if ((run.steps - sample.step) * dt <= tail) residual = std::max(residual, sample.joules);
        }
        require(run.complete && run.steps * dt >= 16 * width + tail &&
                (run.steps - last_signal) * dt >= tail && residual <= maximum * 1e-12,
                "Fields or ports did not settle");
        for (std::size_t k = 0; k < bins.size(); ++k) {
            const double amplitude = std::abs(incident[k]);
            require(amplitude * dt > 1e-6 * width, "Weak incident spectrum");
            for (std::size_t i = 0; i < ports.size(); ++i) {
                const double scale = std::sqrt(p.z0 / ports[i].gap.z0);
                bins[k].s[i][drive] = ports[i].polarity * ports[drive].polarity * scale *
                                      outgoing[i][k] / incident[k];
                bins[k].isolation_floor = std::max(bins[k].isolation_floor,
                                                    2 * tail_peak * scale * tail / (dt * amplitude));
            }
        }
    }
};

// One-sided complex Jacobi. Rotate every pair of columns, so that a
// dominant mode orthogonal to a chosen starting vector cannot escape a test.
std::pair<double, double> singular_range(FdtdMatrix a) {
    const auto n = a.size();
    for (int sweep = 0; sweep < 64; ++sweep) {
        bool rotated = false;
        for (std::size_t i = 0; i < n; ++i) {
            for (std::size_t j = i + 1; j < n; ++j) {
                double x = 0, y = 0;
                Complex dot{};
                for (const auto& row : a) {
                    x += std::norm(row[i]);
                    y += std::norm(row[j]);
                    dot += std::conj(row[i]) * row[j];
                }
                const double r = std::abs(dot);
                if (r <= 1e-14 * std::sqrt(x) * std::sqrt(y)) continue;
                const double tau = (y - x) / (2 * r);
                const double t = std::copysign(1.0, tau) / (std::abs(tau) + std::hypot(1.0, tau));
                const double c = 1 / std::hypot(1.0, t);
                const auto s = (c * t) * (dot / r);
                for (auto& row : a) {
                    const auto old = row[i];
                    row[i] = c * old - std::conj(s) * row[j];
                    row[j] = s * old + c * row[j];
                }
                rotated = true;
            }
        }
        if (rotated) continue;
        double low = std::numeric_limits<double>::infinity(), high = 0;
        for (std::size_t i = 0; i < n; ++i) {
            double norm = 0;
            for (const auto& row : a) norm += std::norm(row[i]);
            low = std::min(low, std::sqrt(norm));
            high = std::max(high, std::sqrt(norm));
        }
        return {low, high};
    }
    throw std::invalid_argument("Singular values did not converge");
}

FdtdMatrix inverse(FdtdMatrix a) {
    const auto n = a.size();
    FdtdMatrix result(n, std::vector<Complex>(n));
    for (std::size_t i = 0; i < n; ++i) result[i][i] = 1;
    for (std::size_t i = 0; i < n; ++i) {
        auto pivot = i;
        for (auto j = i + 1; j < n; ++j)
            if (std::abs(a[j][i]) > std::abs(a[pivot][i])) pivot = j;
        std::swap(a[i], a[pivot]);
        std::swap(result[i], result[pivot]);
        const auto divisor = a[i][i];
        require(std::abs(divisor) > 0, "Singular I-S");
        for (std::size_t j = 0; j < n; ++j) {
            a[i][j] /= divisor;
            result[i][j] /= divisor;
        }
        for (std::size_t j = 0; j < n; ++j) {
            if (j == i) continue;
            const auto factor = a[j][i];
            for (std::size_t k = 0; k < n; ++k) {
                a[j][k] -= factor * a[i][k];
                result[j][k] -= factor * result[i][k];
            }
        }
    }
    return result;
}
}  // namespace

FdtdQuality check_fdtd_scattering(const FdtdScattering& bin) {
    const auto& s = bin.s;
    require(positive(bin.hz) && positive(bin.isolation_floor) && bin.isolation_floor < 1 &&
            !s.empty(), "Invalid frequency, matrix or isolation floor");
    for (const auto& row : s) require(row.size() == s.size(), "Expected a square S matrix");
    double error = 0;
    for (std::size_t i = 0; i < s.size(); ++i) {
        for (std::size_t j = 0; j < s.size(); ++j) {
            require(std::abs(s[i][j]) <= 1.01, "Invalid or active S parameter");
            error = std::max(error, std::abs(s[i][j] - s[j][i]));
        }
    }
    require(error <= 0.02, "Reciprocity error exceeds 0.02");
    const double sigma = singular_range(s).second;
    require(sigma <= 1.01, "Largest singular value exceeds 1.01");
    return {error, sigma};
}

FdtdNetwork solve_fdtd_multiport(const FieldMesh& mesh, const FdtdRequest& request,
                                 const std::vector<FdtdNetworkPort>& ports, double floor) {
    validate(ports);
    require(request.initial.empty() && !request.decay_fraction && positive(floor) && floor < 1,
            "Specify zero initial fields, port settling and a linear isolation floor");
    const auto n = ports.size();
    FdtdNetwork result{ports, {}};
    for (double hz : ports.front().gap.frequencies_hz)
        result.bins.push_back({hz, FdtdMatrix(n, std::vector<Complex>(n)), floor});
    auto settings = request;
    settings.check_every = 1;
    for (std::size_t i = 0; i < n; ++i) {
        Experiment experiment(mesh, settings, ports, i);
        experiment.collect(detail::solve_coupled(mesh, settings, &experiment), result.bins);
    }
    for (const auto& bin : result.bins) check_fdtd_scattering(bin);
    return result;
}

FdtdScattering fdtd_mixed_mode(const FdtdScattering& bin, FdtdPairOrder order) {
    check_fdtd_scattering(bin);
    require(bin.s.size() == 4 && (order == FdtdPairOrder::adjacent || order == FdtdPairOrder::interleaved),
            "Specify four ports and a pair convention");
    FdtdScattering result{bin.hz, FdtdMatrix(4, std::vector<Complex>(4)), 2 * bin.isolation_floor};
    const std::size_t gap = order == FdtdPairOrder::adjacent ? 1 : 2;
    for (std::size_t i = 0; i < 4; ++i) {
        for (std::size_t j = 0; j < 4; ++j) {
            const auto a = (i % 2) * (3 - gap), b = (j % 2) * (3 - gap);
            const double x = i < 2 ? -1 : 1, y = j < 2 ? -1 : 1;
            result.s[i][j] = 0.5 * (bin.s[a][b] + x * bin.s[a + gap][b] +
                                     y * bin.s[a][b + gap] + x * y * bin.s[a + gap][b + gap]);
        }
    }
    check_fdtd_scattering(result);
    return result;
}

FdtdImpedance fdtd_to_z(const FdtdScattering& bin, const std::vector<double>& z0) {
    check_fdtd_scattering(bin);
    const auto n = bin.s.size();
    require(z0.size() == n && std::all_of(z0.begin(), z0.end(), positive), "Invalid impedance references");
    auto a = bin.s;
    for (std::size_t i = 0; i < n; ++i) {
        for (auto& x : a[i]) x = -x;
        a[i][i] += 1;
    }
    const auto [low, high] = singular_range(a);
    const double noise = n * std::max(bin.isolation_floor, std::numeric_limits<double>::epsilon());
    require(low > high * 1e-8 && low > noise, "Singular, ill-conditioned or unresolved I-S");
    const auto inv = inverse(a);
    // Z = sqrt(R) [2(I-S)^-1 - I] sqrt(R). Bound the inverse perturbation
    // in spectral norm, including all higher powers of the input error.
    const double uncertainty = 2 * noise / (low * (low - noise));
    FdtdImpedance result{bin.hz, high / low, {}};
    for (std::size_t i = 0; i < n; ++i) {
        auto& row = result.ohms.emplace_back(n);
        for (std::size_t j = 0; j < n; ++j) {
            const auto value = 2.0 * inv[i][j] - (i == j ? 1.0 : 0);
            const auto z = value * std::sqrt(z0[i]) * std::sqrt(z0[j]);
            if (std::abs(value) > uncertainty && std::isfinite(std::abs(z))) row[j] = z;
        }
    }
    return result;
}

FdtdTdr fdtd_tdr(const std::vector<FdtdScattering>& bins, std::size_t port, double z0,
                 double dc, FdtdWindow window, std::optional<double> speed) {
    require(bins.size() >= 4 && positive(z0) && std::abs(dc) <= 1 &&
            (window == FdtdWindow::rectangular || window == FdtdWindow::hann) &&
            (!speed || positive(*speed)), "Invalid TDR settings or insufficient bandwidth");
    const double df = bins.front().hz;
    double noise = 0;
    std::vector<double> weights;
    for (const auto& bin : bins) {
        check_fdtd_scattering(bin);
        const auto k = weights.size() + 1;
        require(bin.s.size() == bins.front().s.size() && port < bin.s.size() &&
                std::abs(bin.hz / df - k) <= 1e-8, "Missing or nonuniform TDR bin or port");
        weights.push_back(window == FdtdWindow::hann ?
                          0.5 + 0.5 * std::cos(std::numbers::pi * k / bins.size()) : 1);
        noise += weights.back() * bin.isolation_floor;
    }
    // Zero-pad for interpolation. Integrate the real, Hermitian inverse DFT
    // from -T/2 so the pre-ringing of a launch at zero is included. Apply the
    // same transform to a unit reflector to measure the actual 10-90% rise.
    const std::size_t half = 4 * bins.size(), count = 2 * half + 1;
    const double period = 1 / df, dt = period / count;
    require(positive(dt) && positive(period), "Unrepresentable time grid");
    FdtdTdr result{dc, 0, period, period / 2, window, speed, {}, {}};
    double step = 0, unit = 0, t10 = 0, t90 = 0;
    // The integrated geometric sum at harmonic k has magnitude at most
    // 1/sin(pi*k/count). Bound its effect before converting reflection to Z.
    double bound = 0;
    for (std::size_t k = 0; k < bins.size(); ++k)
        bound += 2 * weights[k] * bins[k].isolation_floor /
                 (count * std::sin(std::numbers::pi * (k + 1) / count));
    for (std::size_t j = 0; j < count; ++j) {
        const double time = (static_cast<double>(j) - half) * dt;
        double impulse = dc, kernel = 1;
        for (std::size_t k = 0; k < bins.size(); ++k) {
            const auto phase = std::polar(2 * weights[k], turn * (k + 1) * (time / period));
            impulse += std::real(phase * bins[k].s[port][port]);
            kernel += phase.real();
        }
        const double previous = unit;
        unit += kernel / count;
        const auto crossing = [&](double level) {
            return time + dt * ((level - previous) / (unit - previous) - 0.5);
        };
        if (previous < 0.1 && unit >= 0.1) t10 = crossing(0.1);
        if (previous < 0.9 && unit >= 0.9) t90 = crossing(0.9);
        step += impulse / count;
        if (j < half) continue;
        // Centre the sampled step on the time of the impulse.
        const double rho = step - 0.5 * impulse / count;
        FdtdStep sample{time, rho, {}, {}};
        if (speed) sample.distance_m = time * *speed / 2;
        if (std::abs(rho) + bound + noise / count < 1) {
            const double z = z0 * (1 + rho) / (1 - rho);
            if (positive(z)) sample.ohms = z;
        }
        result.samples.push_back(sample);
    }
    result.rise_s = t90 - t10;
    require(positive(result.rise_s), "Unresolved rise time");
    if (speed) {
        result.resolution_m = *speed * result.rise_s / 2;
        require(positive(*result.resolution_m) && std::isfinite(*result.samples.back().distance_m),
                "Unrepresentable distance");
    }
    return result;
}

std::string FdtdNetwork::json() const {
    validate(ports);
    const auto& hz = ports.front().gap.frequencies_hz;
    require(hz.size() == bins.size(), "Incomplete network sweep");
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(std::numeric_limits<double>::max_digits10);
    out << R"({"ports":[)";
    for (std::size_t i = 0; i < ports.size(); ++i) {
        const auto& p = ports[i].gap;
        if (i) out << ',';
        out << R"({"port":)" << i + 1 << R"(,"polarity":)" << ports[i].polarity
            << R"(,"z0_ohm":)" << p.z0 << R"(,"plane_node":)" << p.plane
            << R"(,"direction":")" << (p.direction == FdtdDirection::positive_x ? "+x" :
                                        p.direction == FdtdDirection::negative_x ? "-x" :
                                        p.direction == FdtdDirection::positive_y ? "+y" : "-y")
            << R"(","signal":[)" << p.signal.conductor << ',' << p.signal.z
            << R"(],"ground":[)" << p.ground.conductor << ',' << p.ground.z << R"(],"strips":[)";
        for (std::size_t j = 0; j < p.strips.size(); ++j) out << (j ? "," : "") << p.strips[j];
        out << "]}";
    }
    out << R"(],"bins":[)";
    for (std::size_t k = 0; k < bins.size(); ++k) {
        const auto& bin = bins[k];
        require(bin.hz == hz[k] && bin.s.size() == ports.size(), "Mismatched network sweep");
        const auto quality = check_fdtd_scattering(bin);
        if (k) out << ',';
        out << R"({"hz":)" << bin.hz << R"(,"isolation_floor":)" << bin.isolation_floor
            << R"(,"sigma_max":)" << quality.sigma_max
            << R"(,"reciprocity_error":)" << quality.reciprocity_error << '}';
    }
    out << "]}";
    return out.str();
}

void FdtdNetwork::write_snp(const std::filesystem::path& path) const {
    const auto record = json();
    const auto n = ports.size();
    require(path.extension() == ".s" + std::to_string(n) + "p", "Wrong Touchstone extension");
    const double z = ports.front().gap.z0;
    const bool unequal = std::any_of(ports.begin(), ports.end(), [z](const auto& p) { return p.gap.z0 != z; });
    std::ofstream out;
    out.exceptions(std::ios::failbit | std::ios::badbit);
    out.imbue(std::locale::classic());
    out.open(path, std::ios::binary);
    out << std::setprecision(std::numeric_limits<double>::max_digits10);
    if (unequal) out << "[Version] 2.0\n";
    out << "# Hz S RI R " << z << '\n';
    if (unequal) {
        out << "[Number of Ports] " << n << '\n';
        if (n == 2) out << "[Two-Port Data Order] 21_12\n";
        out << "[Number of Frequencies] " << bins.size() << "\n[Reference]";
        for (const auto& port : ports) out << ' ' << port.gap.z0;
        out << "\n[Network Data]\n";
    }
    for (const auto& bin : bins) {
        out << "! isolation_floor " << bin.isolation_floor << '\n' << bin.hz;
        for (std::size_t i = 0; i < n; ++i) {
            if (i && n > 2) out << '\n';
            for (std::size_t j = 0; j < n; ++j) {
                if (j && j % 4 == 0) out << '\n';
                const auto v = n == 2 ? bin.s[j][i] : bin.s[i][j];
                out << ' ' << v.real() << ' ' << v.imag();
            }
        }
        out << '\n';
    }
    if (unequal) out << "[End]\n";
    out.close();
    auto companion = path;
    out.open(companion.replace_extension(".json"), std::ios::binary);
    out << record << '\n';
    out.close();
}

}  // namespace kr
// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "strict_json.hpp"


namespace kr {
namespace {
using Complex = std::complex<double>;
constexpr double turn = 2 * std::numbers::pi;

void require(bool ok, const char* reason) {
    if (!ok) throw std::invalid_argument(reason);
}

bool positive(double x) { return x > 0 && std::isfinite(x); }

bool along_x(FdtdDirection d) {
    return d == FdtdDirection::positive_x || d == FdtdDirection::negative_x;
}

void validate(const std::vector<FdtdNetworkPort>& ports) {
    require(!ports.empty(), "No ports");
    const auto& first = ports.front().gap;
    for (const auto& terminal : ports) {
        const auto& p = terminal.gap;
        require((terminal.polarity == 1 || terminal.polarity == -1) && positive(p.z0) &&
                !p.load.ohms && !p.load.henry && !p.load.farad, "Invalid reference, polarity or extra load");
        require((along_x(p.direction) || p.direction == FdtdDirection::positive_y ||
                 p.direction == FdtdDirection::negative_y) && !p.strips.empty() &&
                p.signal.conductor != p.ground.conductor && p.signal.z < p.ground.z, "Invalid gap");
        require(p.band.model == first.band.model && p.band.low_hz == first.band.low_hz &&
                p.band.high_hz == first.band.high_hz && p.frequencies_hz == first.frequencies_hz &&
                !p.frequencies_hz.empty(), "Ports must share a sweep");
    }
    double last = 0;
    for (double hz : first.frequencies_hz) {
        require(hz > last, "Frequencies must increase");
        fdtd_permittivity(FieldLayer{"", "", 0, 0, 1, 0}, first.band, hz);
        last = hz;
    }
}

// Each active gap edge and each lossy edge is advanced exactly once, even
// when it is both. The half-step voltage is affine in the terminal current.
struct Edge {
    double& field;
    double length, c, loss;
    double old = 0, pole = 0, mid = 0, resistance = 0;
};

struct Strip {
    std::size_t port, depth;
    std::vector<std::size_t> edges;
    double area = 0;
};

using Node = std::tuple<std::size_t, std::size_t, std::size_t>;

struct Experiment final : detail::FdtdCoupling {
    const std::vector<FdtdNetworkPort>& ports;
    std::size_t drive;
    double omega, width, dt = 0, relax = 0, peak = 0, tail_peak = 0;
    std::size_t steps;
    std::size_t last_signal = 0;
    std::vector<Edge> edges;
    std::vector<Strip> strips;
    std::map<Node, std::size_t> locations;
    std::vector<double> areas, voltage;
    std::vector<Complex> incident;
    FdtdMatrix outgoing;

    Experiment(const FieldMesh& mesh, const FdtdRequest& request,
               const std::vector<FdtdNetworkPort>& terminals, std::size_t active)
        : ports(terminals), drive(active), steps(request.steps), areas(ports.size()), voltage(ports.size()),
          incident(ports[drive].gap.frequencies_hz.size()), outgoing(ports.size(), incident) {
        const auto& source = ports[drive].gap;
        const auto band = source.band;
        const double centre = std::midpoint(band.low_hz, band.high_hz);
        omega = turn * centre;
        width = 1 / (turn * (source.pulse_sigma_hz ? source.pulse_sigma_hz : (band.high_hz - band.low_hz) / 2));
        require(positive(width), "Invalid pulse width");
        for (const auto& layer : mesh.layers)
            if (layer.epsilon_r) fdtd_permittivity(layer, band, centre);

        const auto inside = [&](std::size_t i, int axis, std::size_t size) {
            return i >= request.cpml[axis] && i < size && size - i > request.cpml[axis];
        };
        for (std::size_t i = 0; i < ports.size(); ++i) {
            const auto& p = ports[i].gap;
            const bool x = along_x(p.direction);
            const bool forward = p.direction == FdtdDirection::positive_x || p.direction == FdtdDirection::positive_y;
            const auto size = x ? mesh.x.size() : mesh.y.size();
            require(inside(p.plane, x ? 0 : 1, size) && (forward ? p.plane + 1 < size : p.plane > 0) &&
                    inside(p.signal.z, 2, mesh.z.size()) && inside(p.ground.z, 2, mesh.z.size()) &&
                    p.signal.conductor < mesh.conductors.size() && p.ground.conductor < mesh.conductors.size(),
                    "Invalid reference plane or terminals");
            for (auto node : p.strips) {
                require(inside(node, x ? 1 : 0, x ? mesh.y.size() : mesh.x.size()), "Strip outside domain");
                const auto a = x ? p.plane : node, b = x ? node : p.plane;
                unsigned contacts = 0;
                for (const auto& cell : mesh.copper) {
                    if (cell.x > a || a - cell.x > 1 || cell.y > b || b - cell.y > 1 ||
                        cell.z < p.signal.z || cell.z > p.ground.z) continue;
                    contacts |= cell.z == p.signal.z && cell.conductor == p.signal.conductor ? 1 :
                                cell.z == p.ground.z && cell.conductor == p.ground.conductor ? 2 : 4;
                }
                require(contacts == 3, "Missing or blocked terminal contact");
                for (auto z = p.signal.z; z < p.ground.z; ++z)
                    require(locations.emplace(Node{a, b, z}, strips.size()).second, "Overlapping port strips");
                strips.push_back({i, p.ground.z - p.signal.z, {}});
            }
        }
    }

    void edge(FdtdSite site, double& field, double length, double area, double c, double loss) override {
        auto it = site.component == FdtdSite::Ez ? locations.find({site.x, site.y, site.z}) : locations.end();
        if (it != locations.end()) {
            auto& strip = strips[it->second];
            strip.edges.push_back(edges.size());
            strip.area = area;
        } else if (!loss) return;
        edges.push_back({field, length, c, loss});
    }

    void prepare(double interval) override {
        dt = interval;
        const auto band = ports[drive].gap.band;
        require(std::max(turn * band.high_hz, omega + 8 / width) * dt < std::numbers::pi,
                "Pulse or band exceeds the sampling limit");
        if (band.model == FdtdLoss::debye) relax = dt / (1 / omega + dt / 2);
        for (const auto& strip : strips) {
            require(strip.edges.size() == strip.depth && positive(strip.area), "Interrupted gap");
            areas[strip.port] += strip.area;
        }
        for (auto& e : edges) {
            const double high = e.c - (relax ? e.loss : 0);
            e.resistance = 1 / (2 * high / dt + e.loss * (relax ? 2 * relax / dt : omega));
        }
    }

    double after_curl(std::size_t step) override {
        const double time = (step + 0.5) * dt, t = time - 8 * width, u = t / width;
        const double source = u > 8 ? 0 : std::exp(-0.5 * u * u) * std::cos(omega * t);
        for (auto& e : edges) {
            const double displacement = e.c * (e.field * e.length - e.old) / dt;
            const double g = e.loss * (relax ? 2 * relax / dt : omega);
            e.mid = e.old + e.resistance * (displacement + g * (e.pole - e.old));
        }
        std::fill(voltage.begin(), voltage.end(), 0);
        double signal = std::abs(source);
        for (const auto& strip : strips) {
            const auto i = strip.port;
            const double weight = strip.area / areas[i];
            double free = 0, series = 0;
            for (auto j : strip.edges) {
                free += edges[j].mid;
                series += edges[j].resistance;
            }
            // A zero Thevenin voltage leaves the reference resistance connected.
            const double current = ((i == drive ? source : 0) - free) / (ports[i].gap.z0 / weight + series);
            for (auto j : strip.edges) edges[j].mid += edges[j].resistance * current;
            const double v = free + series * current;
            voltage[i] += weight * v;
            signal = std::max(signal, std::abs(v));
        }
        peak = std::max(peak, signal);
        if (signal > peak * 1e-8) last_signal = step + 1;
        const auto& p = ports[drive].gap;
        if (time >= steps * dt - 3 / p.band.low_hz) tail_peak = std::max(tail_peak, signal);
        for (std::size_t k = 0; k < incident.size(); ++k) {
            const auto phase = std::polar(1.0, -turn * p.frequencies_hz[k] * time);
            incident[k] += source * phase;
            for (std::size_t i = 0; i < ports.size(); ++i)
                outgoing[i][k] += (2 * voltage[i] - (i == drive ? source : 0)) * phase;
        }
        double energy = 0;
        for (auto& e : edges) {
            e.old = 2 * e.mid - e.old;
            e.field = e.old / e.length;
            e.pole += relax * (e.mid - e.pole);
            if (relax) energy += e.loss * (e.pole * e.pole - 0.5 * e.old * e.old);
        }
        return energy;
    }

    void collect(const FdtdResult& run, std::vector<FdtdScattering>& bins) const {
        const auto& p = ports[drive].gap;
        const double tail = 3 / p.band.low_hz;
        double maximum = 0, residual = 0;
        for (const auto& sample : run.energy) {
            maximum = std::max(maximum, sample.joules);
            if ((run.steps - sample.step) * dt <= tail) residual = std::max(residual, sample.joules);
        }
        require(run.complete && run.steps * dt >= 16 * width + tail &&
                (run.steps - last_signal) * dt >= tail && residual <= maximum * 1e-12,
                "Fields or ports did not settle");
        for (std::size_t k = 0; k < bins.size(); ++k) {
            const double amplitude = std::abs(incident[k]);
            require(amplitude * dt > 1e-6 * width, "Weak incident spectrum");
            for (std::size_t i = 0; i < ports.size(); ++i) {
                const double scale = std::sqrt(p.z0 / ports[i].gap.z0);
                bins[k].s[i][drive] = ports[i].polarity * ports[drive].polarity * scale *
                                      outgoing[i][k] / incident[k];
                bins[k].isolation_floor = std::max(bins[k].isolation_floor,
                                                    2 * tail_peak * scale * tail / (dt * amplitude));
            }
        }
    }
};

// One-sided complex Jacobi. Rotate every pair of columns, so that a
// dominant mode orthogonal to a chosen starting vector cannot escape a test.
std::pair<double, double> singular_range(FdtdMatrix a) {
    const auto n = a.size();
    for (int sweep = 0; sweep < 64; ++sweep) {
        bool rotated = false;
        for (std::size_t i = 0; i < n; ++i) {
            for (std::size_t j = i + 1; j < n; ++j) {
                double x = 0, y = 0;
                Complex dot{};
                for (const auto& row : a) {
                    x += std::norm(row[i]);
                    y += std::norm(row[j]);
                    dot += std::conj(row[i]) * row[j];
                }
                const double r = std::abs(dot);
                if (r <= 1e-14 * std::sqrt(x) * std::sqrt(y)) continue;
                const double tau = (y - x) / (2 * r);
                const double t = std::copysign(1.0, tau) / (std::abs(tau) + std::hypot(1.0, tau));
                const double c = 1 / std::hypot(1.0, t);
                const auto s = (c * t) * (dot / r);
                for (auto& row : a) {
                    const auto old = row[i];
                    row[i] = c * old - std::conj(s) * row[j];
                    row[j] = s * old + c * row[j];
                }
                rotated = true;
            }
        }
        if (rotated) continue;
        double low = std::numeric_limits<double>::infinity(), high = 0;
        for (std::size_t i = 0; i < n; ++i) {
            double norm = 0;
            for (const auto& row : a) norm += std::norm(row[i]);
            low = std::min(low, std::sqrt(norm));
            high = std::max(high, std::sqrt(norm));
        }
        return {low, high};
    }
    throw std::invalid_argument("Singular values did not converge");
}

FdtdMatrix inverse(FdtdMatrix a) {
    const auto n = a.size();
    FdtdMatrix result(n, std::vector<Complex>(n));
    for (std::size_t i = 0; i < n; ++i) result[i][i] = 1;
    for (std::size_t i = 0; i < n; ++i) {
        auto pivot = i;
        for (auto j = i + 1; j < n; ++j)
            if (std::abs(a[j][i]) > std::abs(a[pivot][i])) pivot = j;
        std::swap(a[i], a[pivot]);
        std::swap(result[i], result[pivot]);
        const auto divisor = a[i][i];
        require(std::abs(divisor) > 0, "Singular I-S");
        for (std::size_t j = 0; j < n; ++j) {
            a[i][j] /= divisor;
            result[i][j] /= divisor;
        }
        for (std::size_t j = 0; j < n; ++j) {
            if (j == i) continue;
            const auto factor = a[j][i];
            for (std::size_t k = 0; k < n; ++k) {
                a[j][k] -= factor * a[i][k];
                result[j][k] -= factor * result[i][k];
            }
        }
    }
    return result;
}
}  // namespace

FdtdQuality check_fdtd_scattering(const FdtdScattering& bin) {
    const auto& s = bin.s;
    require(positive(bin.hz) && positive(bin.isolation_floor) && bin.isolation_floor < 1 &&
            !s.empty(), "Invalid frequency, matrix or isolation floor");
    for (const auto& row : s) require(row.size() == s.size(), "Expected a square S matrix");
    double error = 0;
    for (std::size_t i = 0; i < s.size(); ++i) {
        for (std::size_t j = 0; j < s.size(); ++j) {
            require(std::abs(s[i][j]) <= 1.01, "Invalid or active S parameter");
            error = std::max(error, std::abs(s[i][j] - s[j][i]));
        }
    }
    require(error <= 0.02, "Reciprocity error exceeds 0.02");
    const double sigma = singular_range(s).second;
    require(sigma <= 1.01, "Largest singular value exceeds 1.01");
    return {error, sigma};
}

FdtdNetwork solve_fdtd_multiport(const FieldMesh& mesh, const FdtdRequest& request,
                                 const std::vector<FdtdNetworkPort>& ports, double floor) {
    FdtdProfile profile;
    return solve_fdtd_multiport(mesh, request, ports, floor, {}, profile);
}

FdtdNetwork solve_fdtd_multiport(const FieldMesh& mesh, const FdtdRequest& request,
                                 const std::vector<FdtdNetworkPort>& ports, double floor,
                                 const FdtdOptions& options, FdtdProfile& profile) {
    validate(ports);
    require(request.initial.empty() && !request.decay_fraction && positive(floor) && floor < 1,
            "Specify zero initial fields, port settling and a linear isolation floor");
    const auto n = ports.size();
    FdtdNetwork result{ports, {}};
    for (double hz : ports.front().gap.frequencies_hz)
        result.bins.push_back({hz, FdtdMatrix(n, std::vector<Complex>(n)), floor});
    auto settings = request;
    settings.check_every = 1;
    for (std::size_t i = 0; i < n; ++i) {
        Experiment experiment(mesh, settings, ports, i);
        auto run = detail::run_coupled(mesh, settings, &experiment, options, profile);
        if (!run) throw std::runtime_error(profile.refusals.back());
        experiment.collect(*run, result.bins);
    }
    for (const auto& bin : result.bins) check_fdtd_scattering(bin);
    return result;
}

FdtdScattering fdtd_mixed_mode(const FdtdScattering& bin, FdtdPairOrder order) {
    check_fdtd_scattering(bin);
    require(bin.s.size() == 4 && (order == FdtdPairOrder::adjacent || order == FdtdPairOrder::interleaved),
            "Specify four ports and a pair convention");
    FdtdScattering result{bin.hz, FdtdMatrix(4, std::vector<Complex>(4)), 2 * bin.isolation_floor};
    const std::size_t gap = order == FdtdPairOrder::adjacent ? 1 : 2;
    for (std::size_t i = 0; i < 4; ++i) {
        for (std::size_t j = 0; j < 4; ++j) {
            const auto a = (i % 2) * (3 - gap), b = (j % 2) * (3 - gap);
            const double x = i < 2 ? -1 : 1, y = j < 2 ? -1 : 1;
            result.s[i][j] = 0.5 * (bin.s[a][b] + x * bin.s[a + gap][b] +
                                     y * bin.s[a][b + gap] + x * y * bin.s[a + gap][b + gap]);
        }
    }
    check_fdtd_scattering(result);
    return result;
}

FdtdImpedance fdtd_to_z(const FdtdScattering& bin, const std::vector<double>& z0) {
    check_fdtd_scattering(bin);
    const auto n = bin.s.size();
    require(z0.size() == n && std::all_of(z0.begin(), z0.end(), positive), "Invalid impedance references");
    auto a = bin.s;
    for (std::size_t i = 0; i < n; ++i) {
        for (auto& x : a[i]) x = -x;
        a[i][i] += 1;
    }
    const auto [low, high] = singular_range(a);
    const double noise = n * std::max(bin.isolation_floor, std::numeric_limits<double>::epsilon());
    require(low > high * 1e-8 && low > noise, "Singular, ill-conditioned or unresolved I-S");
    const auto inv = inverse(a);
    // Z = sqrt(R) [2(I-S)^-1 - I] sqrt(R). Bound the inverse perturbation
    // in spectral norm, including all higher powers of the input error.
    const double uncertainty = 2 * noise / (low * (low - noise));
    FdtdImpedance result{bin.hz, high / low, {}};
    for (std::size_t i = 0; i < n; ++i) {
        auto& row = result.ohms.emplace_back(n);
        for (std::size_t j = 0; j < n; ++j) {
            const auto value = 2.0 * inv[i][j] - (i == j ? 1.0 : 0);
            const auto z = value * std::sqrt(z0[i]) * std::sqrt(z0[j]);
            if (std::abs(value) > uncertainty && std::isfinite(std::abs(z))) row[j] = z;
        }
    }
    return result;
}

FdtdTdr fdtd_tdr(const std::vector<FdtdScattering>& bins, std::size_t port, double z0,
                 double dc, FdtdWindow window, std::optional<double> speed) {
    require(bins.size() >= 4 && positive(z0) && std::abs(dc) <= 1 &&
            (window == FdtdWindow::rectangular || window == FdtdWindow::hann) &&
            (!speed || positive(*speed)), "Invalid TDR settings or insufficient bandwidth");
    const double df = bins.front().hz;
    double noise = 0;
    std::vector<double> weights;
    for (const auto& bin : bins) {
        check_fdtd_scattering(bin);
        const auto k = weights.size() + 1;
        require(bin.s.size() == bins.front().s.size() && port < bin.s.size() &&
                std::abs(bin.hz / df - k) <= 1e-8, "Missing or nonuniform TDR bin or port");
        weights.push_back(window == FdtdWindow::hann ?
                          0.5 + 0.5 * std::cos(std::numbers::pi * k / bins.size()) : 1);
        noise += weights.back() * bin.isolation_floor;
    }
    // Zero-pad for interpolation. Integrate the real, Hermitian inverse DFT
    // from -T/2 so the pre-ringing of a launch at zero is included. Apply the
    // same transform to a unit reflector to measure the actual 10-90% rise.
    const std::size_t half = 4 * bins.size(), count = 2 * half + 1;
    const double period = 1 / df, dt = period / count;
    require(positive(dt) && positive(period), "Unrepresentable time grid");
    FdtdTdr result{dc, 0, period, period / 2, window, speed, {}, {}};
    double step = 0, unit = 0, t10 = 0, t90 = 0;
    // The integrated geometric sum at harmonic k has magnitude at most
    // 1/sin(pi*k/count). Bound its effect before converting reflection to Z.
    double bound = 0;
    for (std::size_t k = 0; k < bins.size(); ++k)
        bound += 2 * weights[k] * bins[k].isolation_floor /
                 (count * std::sin(std::numbers::pi * (k + 1) / count));
    for (std::size_t j = 0; j < count; ++j) {
        const double time = (static_cast<double>(j) - half) * dt;
        double impulse = dc, kernel = 1;
        for (std::size_t k = 0; k < bins.size(); ++k) {
            const auto phase = std::polar(2 * weights[k], turn * (k + 1) * (time / period));
            impulse += std::real(phase * bins[k].s[port][port]);
            kernel += phase.real();
        }
        const double previous = unit;
        unit += kernel / count;
        const auto crossing = [&](double level) {
            return time + dt * ((level - previous) / (unit - previous) - 0.5);
        };
        if (previous < 0.1 && unit >= 0.1) t10 = crossing(0.1);
        if (previous < 0.9 && unit >= 0.9) t90 = crossing(0.9);
        step += impulse / count;
        if (j < half) continue;
        // Centre the sampled step on the time of the impulse.
        const double rho = step - 0.5 * impulse / count;
        FdtdStep sample{time, rho, {}, {}};
        if (speed) sample.distance_m = time * *speed / 2;
        if (std::abs(rho) + bound + noise / count < 1) {
            const double z = z0 * (1 + rho) / (1 - rho);
            if (positive(z)) sample.ohms = z;
        }
        result.samples.push_back(sample);
    }
    result.rise_s = t90 - t10;
    require(positive(result.rise_s), "Unresolved rise time");
    if (speed) {
        result.resolution_m = *speed * result.rise_s / 2;
        require(positive(*result.resolution_m) && std::isfinite(*result.samples.back().distance_m),
                "Unrepresentable distance");
    }
    return result;
}

std::string FdtdNetwork::json() const {
    validate(ports);
    const auto& hz = ports.front().gap.frequencies_hz;
    require(hz.size() == bins.size(), "Incomplete network sweep");
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(std::numeric_limits<double>::max_digits10);
    out << R"({"ports":[)";
    for (std::size_t i = 0; i < ports.size(); ++i) {
        const auto& p = ports[i].gap;
        if (i) out << ',';
        out << R"({"port":)" << i + 1 << R"(,"polarity":)" << ports[i].polarity
            << R"(,"z0_ohm":)" << p.z0 << R"(,"plane_node":)" << p.plane
            << R"(,"direction":")" << (p.direction == FdtdDirection::positive_x ? "+x" :
                                        p.direction == FdtdDirection::negative_x ? "-x" :
                                        p.direction == FdtdDirection::positive_y ? "+y" : "-y")
            << R"(","signal":[)" << p.signal.conductor << ',' << p.signal.z
            << R"(],"ground":[)" << p.ground.conductor << ',' << p.ground.z << R"(],"strips":[)";
        for (std::size_t j = 0; j < p.strips.size(); ++j) out << (j ? "," : "") << p.strips[j];
        out << "]}";
    }
    out << R"(],"bins":[)";
    for (std::size_t k = 0; k < bins.size(); ++k) {
        const auto& bin = bins[k];
        require(bin.hz == hz[k] && bin.s.size() == ports.size(), "Mismatched network sweep");
        const auto quality = check_fdtd_scattering(bin);
        if (k) out << ',';
        out << R"({"hz":)" << bin.hz << R"(,"isolation_floor":)" << bin.isolation_floor
            << R"(,"sigma_max":)" << quality.sigma_max
            << R"(,"reciprocity_error":)" << quality.reciprocity_error << '}';
    }
    out << "]}";
    return out.str();
}

void FdtdNetwork::write_snp(const std::filesystem::path& path, std::string_view provenance) const {
    auto record = json();
    if (!provenance.empty()) {
        detail::JsonValue value;
        std::string error;
        require(detail::StrictJsonParser(provenance).parse(value, error) &&
                value.kind == detail::JsonValue::Kind::Object, "Invalid provenance object");
        record.pop_back();
        record += R"(,"provenance":)";
        record += provenance;
        record += '}';
    }
    const auto n = ports.size();
    require(path.extension() == ".s" + std::to_string(n) + "p", "Wrong Touchstone extension");
    const double z = ports.front().gap.z0;
    const bool unequal = std::any_of(ports.begin(), ports.end(), [z](const auto& p) { return p.gap.z0 != z; });
    std::ofstream out;
    out.exceptions(std::ios::failbit | std::ios::badbit);
    out.imbue(std::locale::classic());
    out.open(path, std::ios::binary);
    out << std::setprecision(std::numeric_limits<double>::max_digits10);
    if (unequal) out << "[Version] 2.0\n";
    out << "# Hz S RI R " << z << '\n';
    if (unequal) {
        out << "[Number of Ports] " << n << '\n';
        if (n == 2) out << "[Two-Port Data Order] 21_12\n";
        out << "[Number of Frequencies] " << bins.size() << "\n[Reference]";
        for (const auto& port : ports) out << ' ' << port.gap.z0;
        out << "\n[Network Data]\n";
    }
    for (const auto& bin : bins) {
        out << "! isolation_floor " << bin.isolation_floor << '\n' << bin.hz;
        for (std::size_t i = 0; i < n; ++i) {
            if (i && n > 2) out << '\n';
            for (std::size_t j = 0; j < n; ++j) {
                if (j && j % 4 == 0) out << '\n';
                const auto v = n == 2 ? bin.s[j][i] : bin.s[i][j];
                out << ' ' << v.real() << ' ' << v.imag();
            }
        }
        out << '\n';
    }
    if (unequal) out << "[End]\n";
    out.close();
    auto companion = path;
    out.open(companion.replace_extension(".json"), std::ios::binary);
    out << record << '\n';
    out.close();
}

}  // namespace kr
