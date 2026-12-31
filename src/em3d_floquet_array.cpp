// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/em3d_floquet_array.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <numbers>
#include <set>
#include <sstream>
#include <stdexcept>
#include <tuple>

namespace kr {
namespace {
constexpr double pi = std::numbers::pi, rad = pi / 180;
using Wave = FloquetWave;
using Pol = FloquetPolarization;
using Point = FloquetPoint;
void check(bool ok, const char* message) {
    if (!ok) throw std::invalid_argument(message);
}
bool finite(Wave z) {
    return std::isfinite(z.real()) && std::isfinite(z.imag());
}
double wave_number(FloquetScan s) {
    double k = 2 * pi * s.frequency_hz / 299792458.;
    check(k > 0 && std::isfinite(k * k) && std::abs(s.theta_deg) < 90 && std::isfinite(s.phi_deg),
          "em.floquet: invalid scan");
    return k;
}
Point vector_k(FloquetScan s) {
    double k = wave_number(s), kt = k * std::sin(rad * s.theta_deg);
    return {kt * std::cos(rad * s.phi_deg), kt * std::sin(rad * s.phi_deg),
            k * std::cos(rad * s.theta_deg)};
}
double dot(Point a, Point b) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}
Point difference(Point a, Point b) {
    return {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
}

void validate_pair(const PeriodicPair& pair, Point translation) {
    auto& a = pair.donor;
    auto& b = pair.receiver;
    check(!a.triangles.empty() && a.vertices_m.size() == b.vertices_m.size() &&
              a.triangles.size() == b.triangles.size(),
          "em.floquet: different periodic mesh sizes");
    // Node correspondence is explicit by index. Permit reversal of outward
    // face winding and permutation of facets, but never interpolate a mesh.
    for (std::size_t i = 0; i < a.vertices_m.size(); ++i) {
        auto delta = difference(difference(b.vertices_m[i], a.vertices_m[i]), translation);
        check(dot(delta, delta) <= 1e-24 * dot(translation, translation),
              "em.floquet: unmatched periodic nodes");
    }
    auto facets = [](const PeriodicMesh& mesh) {
        auto list = mesh.triangles;
        for (auto& t : list) {
            std::sort(t.begin(), t.end());
            check(t[2] < mesh.vertices_m.size(), "em.floquet: invalid facet");
            auto u = difference(mesh.vertices_m[t[1]], mesh.vertices_m[t[0]]);
            auto v = difference(mesh.vertices_m[t[2]], mesh.vertices_m[t[0]]);
            check(dot(u, u) * dot(v, v) > dot(u, v) * dot(u, v), "em.floquet: degenerate facet");
        }
        std::sort(list.begin(), list.end());
        check(std::adjacent_find(list.begin(), list.end()) == list.end(), "em.floquet: duplicate facet");
        return list;
    };
    check(facets(a) == facets(b), "em.floquet: mismatched triangulation");
}

FloquetRequest request(const FloquetCell& c, FloquetScan s, const std::array<Point, 2>& shifts) {
    FloquetRequest req{s, {}, {}};
    auto k = vector_k(s);
    double k0 = wave_number(s);
    std::ostringstream json;
    json.imbue(std::locale::classic());
    json << std::setprecision(17) << R"({"Boundaries":{"Periodic":[)";
    for (int i = 0; i < 2; ++i) {
        auto& pair = c.sides[i];
        auto d = shifts[i];
        if (i) json << ',';
        json << R"({"Donor":[)" << pair.donor.attribute << R"(],"Receiver":[)" << pair.receiver.attribute
             << R"(],"Translation":[)" << d[0] << ',' << d[1] << R"(,0],"Phase":)" << -dot(k, d) << '}';
    }
    json << R"(],"FloquetPort":[)";
    constexpr const char* names[] = {"TE", "TM", "RHCP", "LHCP"};
    std::set<std::tuple<int, int, Pol>> seen;
    std::map<std::pair<int, int>, bool> circular;
    for (auto order : c.orders) {
        auto [m, n, p] = order;
        check(p >= Pol::TE && p <= Pol::LHCP && seen.emplace(m, n, p).second,
              "em.floquet: invalid or repeated order");
        // Linear and circular bases span the same two power channels.
        bool cp = p == Pol::RHCP || p == Pol::LHCP;
        auto entry = circular.emplace(std::pair{m, n}, cp);
        check(entry.first->second == cp, "em.floquet: overlapping polarization bases");
        double gx = 2 * pi * m / c.pitch_x_m;
        double x = k[0] + gx, y = k[1] + (2 * pi * n - gx * c.offset_x_m) / c.pitch_y_m;
        double z2 = k0 * k0 - x * x - y * y;
        check(std::isfinite(z2), "em.floquet: invalid diffraction order");
        bool propagating = z2 > 1e-12 * k0 * k0;
        Wave z = propagating ? Wave(std::sqrt(z2)) : Wave(0, -std::sqrt(std::max(0., -z2)));
        req.channels.push_back({order, x, y, z, propagating});
        for (int attr : {c.top_attribute, c.bottom_attribute}) {
            if (req.channels.size() > 1 || attr == c.bottom_attribute) json << ',';
            json << R"({"Attributes":[)" << attr << R"(],"Order":[)" << m << ',' << n
                 << R"(],"Polarization":")" << names[static_cast<int>(p)] << R"("})";
        }
    }
    json << "]}}";
    req.palace_json = json.str();
    return req;
}

// A truncated port list must not conceal an open diffraction channel.
// For each possible m, the closest n minimizes transverse wavenumber.
bool has_grating_lobe(const FloquetCell& c, FloquetScan scan) {
    auto k = vector_k(scan);
    double k0 = wave_number(scan);
    double limit = (k0 + std::abs(k[0])) * c.pitch_x_m / (2 * pi);
    check(limit <= 100000, "em.floquet: excessive diffraction order count");
    int bound = static_cast<int>(limit);
    for (int m = -bound; m <= bound; ++m) {
        double gx = 2 * pi * m / c.pitch_x_m;
        double center = (gx * c.offset_x_m - k[1] * c.pitch_y_m) / (2 * pi);
        double n = std::round(center);
        if (m == 0 && n == 0) n = std::copysign(1., center);
        double y = 2 * pi * (n - center) / c.pitch_y_m;
        if (std::hypot(k[0] + gx, y) < k0 * std::sqrt(1 - 1e-12)) return true;
    }
    return false;
}

// Grounded dielectric TM dispersion: q tan(q h) = er * decay in air.
// Use the sine/cosine residual to avoid mistaking a tangent pole for a root.
bool surface_match(const FloquetCell& c, const FloquetChannel& channel, double k) {
    double beta = std::hypot(channel.kx, channel.ky);
    if (c.substrate_height_m == 0 || beta <= k || beta >= k * std::sqrt(c.substrate_dk)) return false;
    double q = std::sqrt(k * k * c.substrate_dk - beta * beta);
    double a = c.substrate_dk * std::sqrt(beta * beta - k * k);
    return std::abs(std::sin(q * c.substrate_height_m) - a / q * std::cos(q * c.substrate_height_m)) <
           .02;
}
}  // namespace

std::vector<FloquetResult> sweep_floquet(const FloquetCell& c, const std::vector<FloquetScan>& scans,
                                         const FloquetSolver& solve) {
    check(c.pitch_x_m > 0 && c.pitch_y_m > 0 && c.reference_spacing_m >= 0 && c.substrate_dk >= 1 &&
              c.substrate_height_m >= 0 &&
              std::isfinite(c.pitch_x_m + c.pitch_y_m + c.reference_spacing_m + c.substrate_dk +
                            c.substrate_height_m) &&
              std::isfinite(c.offset_x_m) && !scans.empty() && solve && !c.orders.empty() &&
              !c.orders[0].m && !c.orders[0].n,
          "em.floquet: invalid cell or missing fundamental");
    std::array<Point, 2> shifts = {Point{c.pitch_x_m, 0, 0}, Point{c.offset_x_m, c.pitch_y_m, 0}};
    std::set<int> attributes = {c.top_attribute, c.bottom_attribute};
    for (int i = 0; i < 2; ++i) {
        validate_pair(c.sides[i], shifts[i]);
        attributes.insert(c.sides[i].donor.attribute);
        attributes.insert(c.sides[i].receiver.attribute);
    }
    check(attributes.size() == 6 && *attributes.begin() > 0, "em.floquet: invalid boundary labels");
    std::vector<FloquetResult> result;
    for (auto scan : scans) {
        auto req = request(c, scan, shifts);
        auto waves = solve(req);
        check(waves.size() == c.orders.size() && req.channels.front().propagating,
              "em.floquet: incomplete solve or grazing excitation");
        FloquetResult r{};
        r.scan = scan;
        r.grating_lobe = has_grating_lobe(c, scan);
        for (std::size_t i = 0; i < waves.size(); ++i) {
            auto& channel = req.channels[i];
            if (!channel.propagating) {
                r.surface_wave_match |= surface_match(c, channel, wave_number(scan));
                continue;  // No real power or power-wave normalization at cutoff.
            }
            auto [a, b] = waves[i];
            check(finite(a) && finite(b), "em.floquet: nonfinite propagating mode");
            r.outgoing_power += std::norm(a) + std::norm(b);
        }
        check(r.outgoing_power <= 1 + 1e-8, "em.floquet: nonpassive port data");
        r.gamma_active = waves.front().reflection;
        r.s21 = waves.front().transmission;
        if (std::abs(r.s21) > 0)
            r.ipd_deg =
                std::remainder(-std::arg(r.s21) - req.channels.front().kz.real() * c.reference_spacing_m,
                               2 * pi) /
                rad;
        r.scan_blind = r.surface_wave_match && std::abs(r.gamma_active) >= .95;
        result.push_back(r);
    }
    return result;
}

FloquetS floquet_slab(FloquetScan s, Pol pol, double dk, double thickness) {
    check(
        (pol == Pol::TE || pol == Pol::TM) && dk >= 1 && thickness >= 0 && std::isfinite(dk + thickness),
        "em.floquet: invalid slab");
    double k = wave_number(s), ct = std::cos(s.theta_deg * rad), q = std::sqrt(dk - 1 + ct * ct);
    double y = pol == Pol::TE ? q / ct : dk * ct / q;
    double d = k * q * thickness;
    check(std::isfinite(d), "em.floquet: invalid slab phase");
    Wave b(0, std::sin(d));
    Wave denom = 2 * std::cos(d) + b * (y + 1 / y);
    return {b * (1 / y - y) / denom, 2. / denom};
}

ActiveArray synthesize_active_array(const FiniteArray& a, FloquetScan steering) {
    check(a.rows >= 2 && a.rows <= 8 && a.columns >= 2 && a.columns <= 8,
          "em.array: use a 2x2 to 8x8 array or unit-cell Floquet mode");
    auto n = a.rows * a.columns;
    check(a.positions_m.size() == n && a.taper.size() == n && a.scattering.size() == n * n &&
              !a.embedded.empty() && a.phase_bits <= 24 &&
              (a.sidelobe_region.empty() || a.sidelobe_region.size() == a.embedded.size()),
          "em.array: missing full S or embedded patterns");
    auto k = vector_k(steering);
    ActiveArray out;
    double input = 0, output = 0;
    bool coupled = false;
    for (std::size_t i = 0; i < n; ++i) {
        double phase = -dot(k, a.positions_m[i]);
        check(std::isfinite(phase) && std::isfinite(a.taper[i]) && a.taper[i] >= 0,
              "em.array: invalid excitation");
        if (a.phase_bits) {
            double step = 2 * pi / (1u << a.phase_bits);
            phase = step * std::round(phase / step);
        }
        out.incident.push_back(std::polar(a.taper[i], phase));
        input += std::norm(out.incident.back());
    }
    check(input > 0 && std::isfinite(input), "em.array: all ports off or invalid power");
    out.active_s.resize(n);
    out.vswr.resize(n);
    for (std::size_t i = 0; i < n; ++i) {
        Wave b{};
        for (std::size_t j = 0; j < n; ++j) {
            auto s = a.scattering[i * n + j];
            coupled |= i != j && std::abs(s) > 0;
            b += s * out.incident[j];
        }
        out.reflected.push_back(b);
        output += std::norm(b);
        if (a.taper[i] == 0) continue;
        out.active_s[i] = b / out.incident[i];
        double g = std::abs(*out.active_s[i]);
        out.vswr[i] = g >= 1 ? std::numeric_limits<double>::infinity() : (1 + g) / (1 - g);
    }
    check(coupled && output <= input * (1 + 1e-8), "em.array: uncoupled or nonpassive response");
    double main = 0, side = 0;
    for (std::size_t i = 0; i < a.embedded.size(); ++i) {
        auto& pattern = a.embedded[i];
        check(pattern.size() == n, "em.array: incomplete embedded pattern");
        Wave field{};
        for (std::size_t j = 0; j < n; ++j)
            field += pattern[j] * out.incident[j];
        check(finite(field), "em.array: nonfinite field");
        out.field.push_back(field);
        if (!a.sidelobe_region.empty()) {
            auto& peak = a.sidelobe_region[i] ? side : main;
            peak = std::max(peak, std::abs(field));
        }
    }
    if (main > 0 && side > 0) out.sidelobe_db = 20 * std::log10(side / main);
    return out;
}
}  // namespace kr
