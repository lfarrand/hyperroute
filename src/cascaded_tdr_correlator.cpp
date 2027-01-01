// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/cascaded_tdr_correlator.hpp"
#include "kr/stackup_dispersion.hpp"
#include "kr/xsignal.hpp"
#include <algorithm>
#include <cmath>
#include <locale>
#include <numbers>
#include <sstream>

namespace kr {
namespace {
using C = std::complex<double>;
constexpr double pi = std::numbers::pi;
bool pos(double v) { return std::isfinite(v) && v > 0; }
bool nonnegative(double v) { return std::isfinite(v) && v >= 0; }
bool point_ok(const TdrPoint& p) {
    return std::isfinite(p.x_mm) && std::isfinite(p.y_mm) && !p.layer.empty() && !p.object_uuid.empty();
}
bool valid(const TdrRoute& route) {
    if (route.sections.empty() || !point_ok(route.end) || !route.velocity_uncertainty_fraction ||
        !nonnegative(*route.velocity_uncertainty_fraction) || *route.velocity_uncertainty_fraction >= 1 ||
        !pos(route.reference_ohm) || !pos(route.load_ohm))
        return false;
    for (auto& s : route.sections) {
        if (!point_ok(s.start) || !nonnegative(s.length_mm) || !pos(s.ps_mm) || !pos(s.z_ohm) ||
            !nonnegative(s.shunt_pf) || !nonnegative(s.series_nh) || !nonnegative(s.open_stub_ps) ||
            !nonnegative(s.attenuation_db) || !nonnegative(s.component_ps) ||
            (s.trace_end && !point_ok(*s.trace_end)))
            return false;
        if (!s.fixture) continue;
        if (s.fixture->empty()) return false;
        double last = -1;
        for (auto& p : *s.fixture) {
            if (!nonnegative(p.ghz) || p.ghz <= last) return false;
            for (C v : {p.s11, p.s12, p.s21, p.s22})
                if (!(std::abs(v) <= 1.000001)) return false;
            last = p.ghz;
        }
    }
    return true;
}
std::optional<TdrLocation> locate(const TdrRoute& route, double time, double rise) {
    double distance = 0;
    for (size_t i = 0; i < route.sections.size(); ++i) {
        auto& s = route.sections[i];
        const double duration = 2 * (s.length_mm * s.ps_mm + s.component_ps);
        if ((duration == 0 && time == 0) || time < duration ||
            (i + 1 == route.sections.size() && time <= duration + rise / 2)) {
            auto p = s.start;
            auto& end = i + 1 == route.sections.size() ? route.end : route.sections[i + 1].start;
            double u = duration > 0 ? std::clamp(time / duration, 0., 1.) : 0;
            double measured = distance + u * s.length_mm;
            if (duration - time <= rise / 2 && time > duration / 2) {
                p = end;
            } else if (time <= rise / 2 && i && route.sections[i - 1].length_mm == 0 &&
                       route.sections[i - 1].component_ps == 0) {
                p = route.sections[i - 1].start;
            } else if (time > rise / 2 && s.length_mm > 0) {
                const auto& tip = s.trace_end ? *s.trace_end : end;
                p.x_mm = std::lerp(p.x_mm, tip.x_mm, u);
                p.y_mm = std::lerp(p.y_mm, tip.y_mm, u);
            }
            return TdrLocation{p, measured, rise / (2 * s.ps_mm),
                               measured * *route.velocity_uncertainty_fraction};
        }
        time -= duration;
        distance += s.length_mm;
    }
    return {};
}
TdrNetworkPoint interpolate(const std::vector<TdrNetworkPoint>& rows, double f) {
    auto it = std::lower_bound(rows.begin(), rows.end(), f, [](auto& p, double x) { return p.ghz < x; });
    if (it == rows.begin() || it == rows.end()) return it == rows.end() ? rows.back() : *it;
    auto& a = it[-1];
    double t = (f - a.ghz) / (it->ghz - a.ghz);
    return {f, a.s11 + t * (it->s11 - a.s11), a.s21 + t * (it->s21 - a.s21), a.s12 + t * (it->s12 - a.s12),
            a.s22 + t * (it->s22 - a.s22)};
}

// Terminate each block in the complete downstream impedance. This retains
// multiple reflections between sections, including reverse fixture isolation.
C reflection(const TdrRoute& route, double ghz) {
    C z = route.load_ohm;
    double w = 2 * pi * ghz / 1000, ref = route.reference_ohm;
    for (auto it = route.sections.rbegin(); it != route.sections.rend(); ++it) {
        auto& s = *it;
        C rho = (z - s.z_ohm) / (z + s.z_ohm);
        rho *= std::polar(std::pow(10., -s.attenuation_db / 10), -2 * w * (s.length_mm * s.ps_mm + s.component_ps));
        z = s.z_ohm * (1. + rho) / (1. - rho);
        z = 1. / (1. / z + C(0, w * s.shunt_pf + std::tan(w * s.open_stub_ps) / s.z_ohm));
        z += C(0, w * 1000 * s.series_nh);
        if (s.fixture) {
            auto p = interpolate(*s.fixture, ghz);
            C load = (z - ref) / (z + ref);
            C g = p.s11 + p.s12 * p.s21 * load / (1. - p.s22 * load);
            z = ref * (1. + g) / (1. - g);
        }
    }
    return (z - ref) / (z + ref);
}

double filter(TdrEdge::Shape shape, double w, double rise) {
    if (shape == TdrEdge::Shape::Gaussian) {
        double x = w * rise / 2.563103131089201;
        return std::exp(-.5 * x * x);
    }
    // Raised cosine step, whose derivative is a half cosine pulse.
    double x = w * rise * pi / (4 * std::asin(.8));
    if (std::abs(x - pi / 2) < 1e-9) return pi / 4;
    return std::cos(x) / (1 - 4 * x * x / (pi * pi));
}

// Unnormalised inverse transform. Positive frequencies below are already
// scaled by df/(j*omega); integrate the zero bin separately as a ramp.
void inverse_fft(std::vector<C>& a) {
    size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; ++i) {
        size_t b = n / 2;
        for (; j & b; b /= 2) j ^= b;
        j ^= b;
        if (i < j) std::swap(a[i], a[j]);
    }
    for (size_t k = 2; k <= n; k *= 2)
        for (size_t j = 0; j < k / 2; ++j) {
            auto phase = std::polar(1., 2 * pi * j / k);
            for (size_t i = j; i < n; i += k) {
                C v = a[i + k / 2] * phase;
                a[i + k / 2] = a[i] - v;
                a[i] += v;
            }
        }
}

struct CaptureData {
    std::vector<std::pair<double, double>> time;
    std::vector<TdrNetworkPoint> frequency;
};
bool read_capture(TdrCapture cap, CaptureData& data) {
    std::istringstream input{std::string(cap.csv)};
    std::string header, line;
    std::getline(input, header);
    if (header.ends_with('\r')) header.pop_back();
    bool freq = header == "ghz,s11_re,s11_im";
    if ((!freq && header != "time_ps,z_ohm") || !std::isfinite(cap.plane_offset_ps)) return false;
    while (std::getline(input, line)) {
        std::istringstream row(line);
        row.imbue(std::locale::classic());
        char sep;
        double x, y, z;
        if (!(row >> x >> sep >> y) || sep != ',') return false;
        if (freq) {
            if (!(row >> sep >> z) || sep != ',' || std::hypot(y, z) > 1 ||
                (data.frequency.empty() ? x != 0 || z != 0 : x <= data.frequency.back().ghz))
                return false;
            data.frequency.push_back({x, {y, z}, {}, {}, {}});
        } else {
            if (x < 0) return false;
            x -= cap.plane_offset_ps;
            if (!pos(y) || !std::isfinite(x) || (!data.time.empty() && x <= data.time.back().first))
                return false;
            data.time.emplace_back(x, y);
        }
        if (row >> sep) return false;
    }
    return data.time.size() + data.frequency.size() >= 2;
}
} // namespace

TdrSection tdr_trace(TdrPoint p, double length, const StackupEstimate& e) {
    TdrSection s{p, length, e.delay.ps_per_mm, e.impedance_ohm};
    s.attenuation_db = length * (e.conductor_db_per_m + e.dielectric_db_per_m) / 1000;
    return s;
}

std::vector<TdrNetworkPoint> tdr_fixture(std::string_view bytes, bool diff, double ref) {
    std::istringstream file{std::string(bytes)};
    std::string line;
    std::stringstream data;
    data.imbue(std::locale::classic());
    while (std::getline(file, line)) data << line.substr(0, line.find('!')) << ' ';
    std::string token;
    double r, f;
    for (auto word : {"#", "GHz", "S", "RI", "R"})
        if (!(data >> token) || token != word) return {};
    if (!(data >> r) || !pos(r) || r * (diff ? 2 : 1) != ref) return {};
    std::vector<TdrNetworkPoint> out;
    while (!(data >> std::ws).eof()) {
        if (!(data >> f) || !nonnegative(f) || (!out.empty() && f <= out.back().ghz)) return {};
        C s[16]{};
        for (int i = 0; i < (diff ? 16 : 4); ++i) {
            double a, b;
            if (!(data >> a >> b)) return {};
            s[i] = {a, b};
        }
        auto mode = [&](int i) { return (s[i] - s[i + 1] - s[i + 4] + s[i + 5]) * .5; };
        if (diff)
            out.push_back({f, mode(0), mode(8), mode(2), mode(10)});
        else
            out.push_back({f, s[0], s[1], s[2], s[3]});
    }
    return out;
}

std::optional<TdrLocation> locate_echo(const TdrRoute& route, double time, double rise) {
    if (!valid(route) || !nonnegative(time) || !pos(rise)) return {};
    return locate(route, time, rise);
}

TdrProfile profile_tdr(const TdrRoute& route, TdrEdge edge, std::optional<TdrCapture> capture) {
    TdrProfile r;
    CaptureData data;
    if (!valid(route) || !pos(edge.rise_ps) || (capture && !read_capture(*capture, data))) return {};
    r.edge = edge;
    double rise = r.rise_10_90_ps = edge.rise_ps * (edge.levels == TdrEdge::Levels::TwentyEighty ? 1.52 : 1.);
    double dt = rise / 20, duration = 0;
    for (auto& s : route.sections) duration += 2 * (s.length_mm * s.ps_mm + s.component_ps + s.open_stub_ps);
    size_t n = 512;
    while (n < 65536 && n * dt < 4 * duration + 32 * rise) n *= 2;
    if (!pos(n * dt) || n * dt < 4 * duration + 32 * rise) return {};
    const double df = 1000 / (n * dt);
    // Restrict inversion to the declared measurement bandwidth.
    size_t bins = edge.shape == TdrEdge::Shape::Gaussian ? n / 5 : n / 2 - 1;
    auto covered = [&](auto& rows) {
        return rows.empty() || (rows.front().ghz == 0 && rows.back().ghz >= bins * df);
    };
    for (auto& s : route.sections)
        if (s.fixture && !covered(*s.fixture)) return {};
    if (!covered(data.frequency)) return {};
    bool overlap = false;
    for (int pass = 0; pass <= (data.frequency.empty() ? 0 : 1); ++pass) {
        std::vector<C> spectrum(n);
        double dc = 0;
        for (size_t k = 0; k <= bins; ++k) {
            double f = k * df, w = 2 * pi * f / 1000;
            C g = pass ? interpolate(data.frequency, f).s11 * std::polar(1., w * capture->plane_offset_ps)
                       : reflection(route, f);
            if (!(std::abs(g) <= 1.00001)) return {};
            if (!k) {
                dc = g.real();
                continue;
            }
            spectrum[k] = g * filter(edge.shape, w, rise) / C(0, 2 * pi * k);
            spectrum[n - k] = std::conj(spectrum[k]);
        }
        inverse_fft(spectrum);
        for (size_t i = 0; i <= n / 2; ++i) {
            double t = i * dt;
            double rho = spectrum[i].real() - spectrum[3 * n / 4].real() + dc * (.25 + double(i) / n);
            double z = route.reference_ohm * (1 + rho) / (1 - rho);
            if (!pos(z)) return {};
            if (pass) {
                r.samples[i].measured_ohm = z;
                continue;
            }
            TdrSample sample{t, z, {}, locate(route, t, edge.rise_ps)};
            auto it = std::lower_bound(data.time.begin(), data.time.end(), t,
                                       [](auto p, double x) { return p.first < x; });
            if (it != data.time.end() && it->first == t)
                sample.measured_ohm = it->second;
            else if (it != data.time.end() && it != data.time.begin()) {
                auto [x, y] = it[-1];
                sample.measured_ohm = std::lerp(y, it->second, (t - x) / (it->first - x));
            }
            overlap |= sample.measured_ohm.has_value() && sample.location.has_value();
            r.samples.push_back(sample);
        }
    }
    if (!data.time.empty() && !overlap) return {};
    r.status = "assessed";
    return r;
}

TdrProfile profile_tdr(const XSignalMeasurement& signal, const TdrRoute& route, TdrEdge edge,
                       std::optional<TdrCapture> capture) {
    double length = 0;
    for (auto& s : route.sections) length += s.length_mm;
    if (!signal.connected || signal.ambiguous_branch || signal.polarity_swapped ||
        !nonnegative(signal.copper_length_mm) || !nonnegative(signal.via_barrel_length_mm) ||
        std::abs(length - signal.copper_length_mm - signal.via_barrel_length_mm) > 1e-6)
        return {};
    return profile_tdr(route, edge, capture);
}
} // namespace kr
