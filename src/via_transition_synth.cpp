// SPDX-License-Identifier: AGPL-3.0-or-later
#include "kr/via_transition_synth.hpp"

#include <algorithm>
#include <cmath>
#include <complex>
#include <iomanip>
#include <locale>
#include <numbers>
#include <sstream>
#include <stdexcept>
#include <tuple>
#include <utility>

namespace kr {
namespace {

constexpr double c_um_ghz = 299792.458;
constexpr double pi = std::numbers::pi;
constexpr int max_um = 100000;

bool valid_stack(const ViaTransitionStack& s) {
    return s.exit_layer >= 2 && s.exit_layer <= 4 && s.copper_um > 0 && s.copper_um <= max_um &&
           s.plating_um > 0 && s.plating_um <= max_um && s.er_eff >= 1 && s.er_eff <= 100 &&
           s.loss_tangent >= 0 && s.loss_tangent < 1 &&
           std::all_of(s.dielectric_um.begin(), s.dielectric_um.end(), [](int h) { return h > 0 && h <= max_um; });
}

struct Span {
    double active, stub;
};

// The drill point is referenced to the bottom surface, the signal to the copper centre.
Span span(const ViaTransitionStack& s, double scale) {
    Span lengths{0, s.copper_um * 0.5};
    for (int i = 0; i < 5; ++i) {
        const double height = s.dielectric_um[i] * scale + s.copper_um;
        (i < s.exit_layer ? lengths.active : lengths.stub) += height;
    }
    return lengths;
}

int deepest(const ViaTransitionSpec& s) {
    const auto& f = s.fab;
    const double contact = span(s.stack, 1 - f.thickness_fraction).stub - s.stack.copper_um * 0.5;
    return static_cast<int>(std::floor(contact - f.contact_guard_um - f.depth_tolerance_um));
}

bool safe_tool(const ViaTransitionSpec& s) {
    return s.fab.backdrill_oversize_um >= 2 * (s.stack.plating_um + s.fab.registration_um);
}

void validate(const ViaTransitionSpec& s) {
    const auto& f = s.fab;
    if (!valid_stack(s.stack) || !(s.data_rate_gbps >= 0.001 && s.data_rate_gbps <= 10000) ||
        !(s.target_ohm >= 1 && s.target_ohm <= 1000) ||
        !(f.thickness_fraction >= 0 && f.thickness_fraction < 1))
        throw std::invalid_argument("transition.stack_or_band");
    for (int v : {s.pitch_um, s.drill_um, s.pad_um, s.entry_width_um, f.annular_ring_um, f.hole_gap_um,
                  f.pad_gap_um, f.antipad_gap_um, f.contact_guard_um})
        if (v <= 0 || v > max_um) throw std::invalid_argument("transition.dimension");
    for (int v : {s.taper_um, f.registration_um, f.depth_tolerance_um, f.backdrill_oversize_um, f.point_height_um})
        if (v < 0 || v > max_um) throw std::invalid_argument("transition.tolerance");
    if (s.entry_width_um > s.pad_um || s.pad_um - s.drill_um < 2 * (f.annular_ring_um + f.registration_um) ||
        s.drill_um + 2 * s.stack.plating_um >= s.pad_um || s.pitch_um < s.pad_um + f.pad_gap_um)
        throw std::invalid_argument("transition.pad");
    if (s.backdrill_um && (!safe_tool(s) || *s.backdrill_um > deepest(s) ||
                           *s.backdrill_um <= f.point_height_um + f.depth_tolerance_um))
        throw std::invalid_argument("transition.unsafe_depth");
}

std::vector<Vec2> ring(const ViaTransitionSpec& s, ViaTransitionLayout g) {
    if (g.return_count != 2 && g.return_count != 4 && g.return_count != 6) return {};
    if (g.return_radius_um <= 0 || g.return_radius_um > max_um || g.return_shift_um < -max_um ||
        g.return_shift_um > max_um || g.antipad_radius_um <= 0 || g.antipad_radius_um > max_um) return {};
    const auto& f = s.fab;
    const int tool = s.drill_um + (s.backdrill_um ? f.backdrill_oversize_um : 0);
    if (s.pitch_um < tool + f.hole_gap_um ||
        g.antipad_radius_um < 0.5 * std::max(tool, s.pad_um) + f.antipad_gap_um + f.registration_um) return {};

    const double half = s.pitch_um * 0.5;
    const int r = g.return_radius_um;
    std::vector<Vec2> points;
    for (int side : {-1, 1}) {
        if (g.return_count != 4) points.push_back({side * (half + r) + g.return_shift_um, 0});
        if (g.return_count != 2) {
            // Rational points on the circle keep mirrored pairs on the nanometre grid.
            const double x = side * (half + 0.6 * r) + g.return_shift_um;
            for (int sign : {-1, 1}) points.push_back({x, sign * 0.8 * r});
        }
    }
    for (std::size_t i = 0; i < points.size(); ++i) {
        const auto p = points[i];
        const double dx = std::abs(p.x) - half;
        // The entire straight entry and taper lie in a pad-wide strip.
        if (dx < s.pad_um + f.pad_gap_um && p.y != 0) return {};
        if (dx < 0) return {};
        const double distance = norm({dx, p.y});
        if (distance < g.antipad_radius_um + 0.5 * s.pad_um + f.antipad_gap_um ||
            distance < 0.5 * (s.drill_um + tool) + f.hole_gap_um) return {};
        for (std::size_t j = 0; j < i; ++j)
            if (norm(p - points[j]) < std::max(s.pad_um + f.pad_gap_um, s.drill_um + f.hole_gap_um)) return {};
    }
    return points;
}

void bound(ViaTransitionResponse& a, const ViaTransitionResponse& b) {
    a.sdd11 = std::max(a.sdd11, b.sdd11);
    a.sdd21 = std::min(a.sdd21, b.sdd21);
    a.scd21 = std::max(a.scd21, b.scd21);
}

struct Leg {
    double nh, pf;
    double ohm() const { return std::sqrt(1000 * nh / pf); }
};

// Odd-mode two-wire potential coefficient with a ground image correction.
// Approximate the return fence by a plane at the inverse-square parallel
// distance. Each crossed reference adds a short coaxial pad fringe section.
// This is a quasi-TEM ranking model, with no extracted port calibration.
Leg leg(const ViaTransitionResult& result, int side, double length, int offset) {
    const auto& s = result.spec;
    const double x = side * s.pitch_um * 0.5;
    double inverse_square = 0;
    for (auto p : result.returns_um) {
        const Vec2 d = p - Vec2{x, 0};
        inverse_square += 1 / dot(d, d);
    }
    const double barrel = s.drill_um + 2.0 * s.stack.plating_um;
    const double potential = std::acosh(s.pitch_um / barrel) - 0.5 * std::log1p(x * x * inverse_square);
    if (!(potential > 0)) throw std::invalid_argument("transition.outside_model");
    const double radius = result.layout.antipad_radius_um - side * offset;
    const double fringe = (s.stack.exit_layer - 1) * s.stack.copper_um / std::log(2 * radius / s.pad_um);
    // mu0/(2 pi) in nH/um and 2 pi epsilon0 in pF/um.
    return {0.0002 * length * potential, 5.56325e-5 * s.stack.er_eff * (length / potential + fringe)};
}

using Complex = std::complex<double>;
struct Waves { Complex reflection, transmission; };

// Normalized ABCD of a line followed by the shunt admittance of an open stub.
// Multiply through by cosh(gamma * stub) so the lossless quarter-wave pole
// is a transmission zero, without ever evaluating tan(pi/2).
Waves waves(const ViaTransitionSpec& s, Leg l, Span lengths, double ghz) {
    const double z = 2 * l.ohm() / s.target_ohm;
    const Complex propagation{s.stack.loss_tangent * 0.5, 1};
    const Complex line = propagation * (2 * pi * ghz * std::sqrt(l.nh * l.pf * 0.001));
    const Complex stub = propagation * (2 * pi * ghz * lengths.stub * std::sqrt(s.stack.er_eff) / c_um_ghz);
    // Scale both matrices by exp(-gamma*l) to keep high-loss inputs finite.
    const auto e = std::exp(-line), t = std::exp(-2.0 * stub);
    const auto h = (1.0 + t) * 0.5, k = (1.0 - t) * 0.5;
    const auto u = (1.0 + e * e) * 0.5, v = (1.0 - e * e) * 0.5;
    const auto a = u * h + v * k, b = z * v * h, c = (v * h + u * k) / z, d = u * h;
    const auto denominator = a + b + c + d;
    return {(a + b - c - d) / denominator, 2.0 * e * h / denominator};
}

ViaTransitionCorner corner(const ViaTransitionResult& result, int reg, int depth, double scale) {
    const auto& s = result.spec;
    auto lengths = span(s.stack, scale);
    if (s.backdrill_um) lengths.stub -= *s.backdrill_um + depth - s.fab.point_height_um;
    const auto p = leg(result, -1, lengths.active, reg);
    const auto n = leg(result, 1, lengths.active, reg);
    const double z = p.ohm() + n.ohm();
    ViaTransitionCorner out{reg, depth, scale, lengths.stub,
        ViaTransitionSynthesizer::quarter_wave_ghz(lengths.stub, s.stack.er_eff),
        p.nh + n.nh, p.pf * n.pf / (p.pf + n.pf), z, (z - s.target_ohm) / (z + s.target_ohm), {}};
    auto sample = [&](double ghz) {
        const auto a = waves(s, p, lengths, ghz);
        const auto b = waves(s, n, lengths, ghz);
        bound(out.worst, {0.5 * std::abs(a.reflection + b.reflection),
                          0.5 * std::abs(a.transmission + b.transmission),
                          0.5 * std::abs(a.transmission - b.transmission)});
    };
    for (double ghz : result.harmonics_ghz) sample(ghz);
    if (out.resonance_ghz && *out.resonance_ghz <= result.harmonics_ghz.back()) sample(*out.resonance_ghz);
    return out;
}

ViaTransitionResult characterize(const ViaTransitionSpec& s, ViaTransitionLayout g, std::vector<Vec2> points) {
    ViaTransitionResult result{};
    result.spec = s;
    result.layout = g;
    result.returns_um = std::move(points);
    result.asymmetric_returns = g.return_shift_um != 0;
    result.harmonics_ghz = {0.5 * s.data_rate_gbps, 1.5 * s.data_rate_gbps, 2.5 * s.data_rate_gbps};
    auto include = [&](const ViaTransitionCorner& c) {
        bound(result.worst, c.worst);
        result.score = std::max(result.score, std::abs(c.tdr_reflection));
        for (std::size_t i = 0; i < result.harmonics_ghz.size(); ++i)
            if (c.resonance_ghz && *c.resonance_ghz <= result.harmonics_ghz[i]) result.resonance_in_band[i] = true;
    };
    result.nominal = corner(result, 0, 0, 1);
    include(result.nominal);
    const auto& f = s.fab;
    const int depth = s.backdrill_um ? f.depth_tolerance_um : 0;
    for (int a : {-1, 1}) {
        if (a == 1 && !f.registration_um) continue;
        for (int b : {-1, 1}) {
            if (b == 1 && !depth) continue;
            for (int d : {-1, 1}) {
                if (d == 1 && f.thickness_fraction == 0) continue;
                result.corners.push_back(corner(result, a * f.registration_um, b * depth, 1 + d * f.thickness_fraction));
                include(result.corners.back());
            }
        }
    }
    // Rank worst impedance reflection first in weight, with a penalty for
    // conversion and for each reflected or missing transmitted amplitude.
    result.score += result.worst.scd21 + 0.25 * (result.worst.sdd11 + 1 - result.worst.sdd21);
    if (result.resonance_in_band.back() && safe_tool(s)) {
        const int point = deepest(s);
        const double worst = span(s.stack, 1 + f.thickness_fraction).stub - point +
                             f.depth_tolerance_um + f.point_height_um;
        if (point > f.depth_tolerance_um + f.point_height_um &&
            c_um_ghz > 4 * worst * std::sqrt(s.stack.er_eff) * result.harmonics_ghz.back()) {
            auto proposed = s;
            proposed.backdrill_um = point;
            if (!ring(proposed, g).empty()) result.proposed_backdrill_um = point;
        }
    }
    return result;
}

}  // namespace

std::optional<double> ViaTransitionSynthesizer::quarter_wave_ghz(double residual_um, double er_eff) {
    if (!std::isfinite(residual_um) || residual_um < 0 || !std::isfinite(er_eff) || er_eff < 1)
        throw std::invalid_argument("transition.resonance");
    if (residual_um == 0) return std::nullopt;
    return c_um_ghz / (4 * residual_um * std::sqrt(er_eff));
}

ViaTransitionResult ViaTransitionSynthesizer::evaluate(const ViaTransitionSpec& s, ViaTransitionLayout g) {
    validate(s);
    auto points = ring(s, g);
    if (points.empty()) throw std::invalid_argument("transition.illegal_layout");
    return characterize(s, g, std::move(points));
}

ViaTransitionResult ViaTransitionSynthesizer::optimize(const ViaTransitionSpec& s,
        const std::vector<int>& apertures, const std::vector<int>& radii) {
    validate(s);
    std::optional<ViaTransitionResult> best;
    auto key = [](const ViaTransitionResult& r) {
        return std::tuple{std::llround(r.score * 1e12), r.layout.return_count,
                          r.layout.antipad_radius_um, r.layout.return_radius_um};
    };
    for (int aperture : apertures)
        for (int radius : radii)
            for (int count : {2, 4, 6}) {
                const ViaTransitionLayout layout{aperture, radius, count};
                auto points = ring(s, layout);
                if (points.empty()) continue;
                auto candidate = characterize(s, layout, std::move(points));
                if (!best || key(candidate) < key(*best)) best = std::move(candidate);
            }
    if (!best) throw std::invalid_argument("transition.no_legal_layout");
    return *best;
}

bool ViaTransitionResult::compatible(const ViaTransitionStack& actual) const {
    const auto& s = spec.stack;
    if (!valid_stack(actual) || actual.copper_um != s.copper_um || actual.plating_um != s.plating_um ||
        actual.exit_layer != s.exit_layer || actual.er_eff != s.er_eff || actual.loss_tangent != s.loss_tangent)
        return false;
    // The sweep scales all plies together. Independent changes need another sweep.
    const double scale = double(actual.dielectric_um[0]) / s.dielectric_um[0];
    if (scale < 1 - spec.fab.thickness_fraction || scale > 1 + spec.fab.thickness_fraction) return false;
    for (std::size_t i = 1; i < s.dielectric_um.size(); ++i)
        if (std::abs(actual.dielectric_um[i] - scale * s.dielectric_um[i]) > 1e-8) return false;
    return true;
}

ViaTransitionFixture ViaTransitionSynthesizer::fixture(const ViaTransitionResult& result,
                                                       const ViaTransitionStack& actual) {
    if (!result.compatible(actual)) throw std::invalid_argument("transition.stack_mismatch");
    const auto& s = result.spec;
    const auto& g = result.layout;
    const double half = s.pitch_um * 0.5;
    const double radius = g.antipad_radius_um;
    const double reach = radius + s.taper_um + 1000;
    const double centre = std::ceil(std::max(reach, half + g.return_radius_um + std::abs(g.return_shift_um)
                                              + s.pad_um) + 2000);
    ViaTransitionFixture out{};
    out.bottom_point_depth_um = s.backdrill_um;
    out.point_height_um = s.fab.point_height_um;
    out.tool_diameter_um = s.drill_um + s.fab.backdrill_oversize_um;
    out.request.box_um = Box{0, 0, centre * 2, centre * 2};
    out.request.boundary_padding_um = 2000;
    out.request.plating_um = actual.plating_um;
    const std::array<std::string, 6> layer{"F.Cu", "In1.Cu", "In2.Cu", "In3.Cu", "In4.Cu", "B.Cu"};
    std::ostringstream pcb;
    pcb.imbue(std::locale::classic());
    pcb << std::fixed << std::setprecision(6);
    auto xy = [&](Vec2 p) { pcb << (centre + p.x) / 1000 << ' ' << (centre + p.y) / 1000; };
    pcb << "(kicad_pcb (version 20260206) (generator \"pcbnew\")\n(layers";
    for (int i = 0; i < 6; ++i)
        pcb << " (" << (i == 0 ? 0 : i == 5 ? 2 : 2 * i + 2) << " \"" << layer[i] << "\" signal)";
    pcb << " (25 \"Edge.Cuts\" user))\n(setup (stackup\n";
    for (int i = 0; i < 6; ++i) {
        pcb << "(layer \"" << layer[i] << "\" (type \"copper\") (thickness " << actual.copper_um / 1000.0 << "))\n";
        if (i < 5)
            pcb << "(layer \"dielectric " << i + 1 << "\" (type \"core\") (material \"Laminate\") (thickness "
                << actual.dielectric_um[i] / 1000.0 << ") (epsilon_r " << std::setprecision(17) << actual.er_eff
                << ") (loss_tangent " << actual.loss_tangent << std::setprecision(6) << "))\n";
    }
    pcb << "))\n(gr_rect (start 0 0) (end ";
    xy({centre, centre});
    pcb << ") (stroke (width 0.05) (type default)) (fill no) (layer \"Edge.Cuts\"))\n";
    auto via = [&](Vec2 p, const char* net) {
        pcb << "(via (at ";
        xy(p);
        pcb << ") (size " << s.pad_um / 1000.0 << ") (drill " << s.drill_um / 1000.0
            << ") (layers \"F.Cu\" \"B.Cu\") (net \"" << net << "\"))\n";
    };
    auto polygon = [&](const std::vector<Vec2>& points) {
        pcb << " (pts";
        for (auto p : points) {
            pcb << " (xy ";
            xy(p);
            pcb << ')';
        }
        pcb << "))";
    };
    auto zone = [&](int i, const char* net, const std::vector<Vec2>& outer, const std::vector<Vec2>& hole) {
        pcb << "(zone (net \"" << net << "\") (layer \"" << layer[i] << "\") (hatch edge 0.5)"
            << " (connect_pads yes (clearance " << s.fab.pad_gap_um / 1000.0 << ")) (min_thickness "
            << std::min(0.1, s.entry_width_um / 2000.0)
            << ") (fill yes (thermal_gap 0.3) (thermal_bridge_width 0.3)) (polygon";
        polygon(outer);
        auto fill = outer;
        if (!hole.empty()) {
            pcb << " (polygon";
            polygon(hole);
            // Join the hole to the top edge by a doubled zero-width seam.
            fill = {outer.front()};
            fill.insert(fill.end(), hole.begin(), hole.end());
            fill.push_back(hole.front());
            fill.insert(fill.end(), outer.begin(), outer.end());
        }
        pcb << " (filled_polygon (layer \"" << layer[i] << "\")";
        polygon(fill);
        pcb << ")\n";
    };
    for (auto p : result.returns_um) via(p, "GND");
    // Circumscribe the shared stadium. Tangent intersections keep the
    // polygon out of the specified opening, even at the ends of the pair.
    std::vector<Vec2> hole;
    constexpr int facets = 64;
    const double outer_radius = radius / std::cos(pi / (2 * facets));
    for (int side : {-1, 1})
        for (int j = 0; j < facets; ++j) {
            const double angle = pi * ((j + 0.5) / facets - 0.5);
            hole.push_back({side * (half + outer_radius * std::cos(angle)), -side * outer_radius * std::sin(angle)});
        }
    const double edge = centre - 750;
    const std::vector<Vec2> plane{{hole.front().x, -edge}, {edge, -edge}, {edge, edge}, {-edge, edge}, {-edge, -edge}};
    for (int i = 1; i < 6; ++i)
        if (i != actual.exit_layer) zone(i, "GND", plane, hole);
    for (int side : {-1, 1}) via({side * half, 0}, side < 0 ? "P" : "N");
    // Give each net a physical terminal inside the existing fill so a zone
    // refill can trace the via network back to a pad on the coupon.
    auto pad = [&](const char* ref, const char* net, const char* face, Vec2 p) {
        pcb << "(footprint \"Terminal\" (layer \"" << face << "\") (at ";
        xy(p);
        pcb << ") (property \"Reference\" \"" << ref << "\" (at 0 0) (layer \"F.SilkS\") (hide yes))"
            << " (pad \"1\" smd rect (at 0 0) (size " << s.entry_width_um / 1000.0
            << " 0.2) (layers \"" << face << "\") (net \"" << net << "\")))\n";
    };
    pad("J1", "P", "F.Cu", {-half, 250 - reach});
    pad("J2", "N", "F.Cu", {half, 250 - reach});
    pad("J3", "GND", "B.Cu", {0, 250 - reach});
    for (int i : {0, actual.exit_layer}) {
        const double sign = i == 0 ? -1.0 : 1.0;
        for (int side : {-1, 1}) {
            const char* net = side < 0 ? "P" : "N";
            const double x = side * half, w = s.entry_width_um * 0.5;
            const double start = s.taper_um ? s.pad_um * 0.5 : w;
            std::vector<Vec2> trace{{x - start, 0}, {x + start, 0}};
            if (s.taper_um) trace.push_back({x + w, sign * s.taper_um});
            trace.push_back({x + w, sign * reach});
            trace.push_back({x - w, sign * reach});
            if (s.taper_um) trace.push_back({x - w, sign * s.taper_um});
            zone(i, net, trace, {});
            const Vec2 terminal{centre + x, centre + sign * (reach - 250)};
            out.request.ports.push_back({std::string(i == 0 ? "in_" : "out_") + net,
                                         {{}, layer[i], net, terminal}, {{}, layer[i + 1], "GND", terminal}});
        }
    }
    pcb << ")\n";
    out.kicad_pcb = pcb.str();
    return out;
}

std::string ViaTransitionResult::json() const {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::boolalpha << std::setprecision(12);
    auto optional = [&](auto value) {
        if (value) out << *value;
        else out << "null";
    };
    auto array = [&](const auto& values, auto write) {
        out << '[';
        bool first = true;
        for (const auto& value : values) {
            if (!first) out << ',';
            write(value);
            first = false;
        }
        out << ']';
    };
    auto number = [&](auto value) { out << value; };
    auto response = [&](const ViaTransitionResponse& r) {
        out << "{\"sdd11_max\":" << r.sdd11 << ",\"sdd21_min\":" << r.sdd21 << ",\"scd21_max\":" << r.scd21 << '}';
    };
    auto point = [&](const ViaTransitionCorner& v) {
        out << "{\"registration_um\":" << v.registration_um << ",\"depth_error_um\":" << v.depth_error_um
            << ",\"thickness_scale\":" << v.thickness_scale << ",\"residual_um\":" << v.residual_um
            << ",\"resonance_ghz\":";
        optional(v.resonance_ghz);
        out << ",\"inductance_nh\":" << v.inductance_nh << ",\"capacitance_pf\":" << v.capacitance_pf
            << ",\"z_diff_ohm\":" << v.z_diff_ohm << ",\"tdr_reflection\":" << v.tdr_reflection << ",\"worst\":";
        response(v.worst);
        out << '}';
    };
    const auto& s = spec.stack;
    const auto& f = spec.fab;
    out << "{\"schema\":\"kr.via_transition.v1\",\"model\":\"analytical\",\"compliance\":\"indeterminate\","
        << "\"full_wave_extracted\":false,\"s_units\":\"linear_magnitude\",\"target_ohm\":" << spec.target_ohm
        << ",\"data_rate_gbps\":" << spec.data_rate_gbps << ",\"stack\":{\"dielectric_um\":";
    array(s.dielectric_um, number);
    out << ",\"copper_um\":" << s.copper_um << ",\"plating_um\":" << s.plating_um << ",\"exit_layer\":" << s.exit_layer
        << ",\"er_eff\":" << s.er_eff << ",\"loss_tangent\":" << s.loss_tangent
        << ",\"correlated_thickness_fraction\":" << f.thickness_fraction << "},\"fab\":{\"registration_um\":"
        << f.registration_um << ",\"depth_tolerance_um\":" << f.depth_tolerance_um << ",\"hole_gap_um\":" << f.hole_gap_um
        << ",\"annular_ring_um\":" << f.annular_ring_um << ",\"pad_gap_um\":" << f.pad_gap_um
        << ",\"antipad_gap_um\":" << f.antipad_gap_um << ",\"backdrill_oversize_um\":" << f.backdrill_oversize_um
        << ",\"point_height_um\":" << f.point_height_um << ",\"contact_guard_um\":" << f.contact_guard_um
        << "},\"geometry\":{\"pitch_um\":" << spec.pitch_um << ",\"drill_um\":" << spec.drill_um
        << ",\"pad_um\":" << spec.pad_um << ",\"entry_width_um\":" << spec.entry_width_um
        << ",\"taper_um\":" << spec.taper_um << ",\"stadium_radius_um\":" << layout.antipad_radius_um
        << ",\"return_radius_um\":" << layout.return_radius_um << ",\"return_shift_um\":" << layout.return_shift_um
        << ",\"return_count\":" << layout.return_count << ",\"returns_um\":";
    array(returns_um, [&](Vec2 p) { out << '[' << p.x << ',' << p.y << ']'; });
    out << ",\"bottom_point_depth_um\":";
    optional(spec.backdrill_um);
    out << "},\"asymmetric_returns\":" << asymmetric_returns << ",\"harmonics_ghz\":";
    array(harmonics_ghz, number);
    out << ",\"resonance_in_band\":";
    array(resonance_in_band, number);
    out << ",\"proposed_backdrill_um\":";
    optional(proposed_backdrill_um);
    out << ",\"nominal\":";
    point(nominal);
    out << ",\"corners\":";
    array(corners, point);
    out << ",\"worst\":";
    response(worst);
    out << ",\"score\":" << score << '}';
    return out.str();
}

}  // namespace kr
