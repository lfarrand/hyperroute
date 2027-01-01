// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/patch_array_synth.hpp"

#include "kr/length_match.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <locale>
#include <numbers>
#include <sstream>
#include <stdexcept>

namespace kr {
namespace {
using Nm = std::int64_t;
constexpr double pi = std::numbers::pi;
constexpr double rad = pi / 180;
constexpr double c_nm = 299792458e9;

void require(bool valid, const char* message) {
    if (!valid) throw std::invalid_argument(message);
}

struct Cavity {
    double er, fringe;
};

Cavity cavity(double width, double h, double er) {
    const double u = width / h;
    const double e = (er + 1) / 2 + (er - 1) / (2 * std::sqrt(1 + 12 / u));
    return {e, 0.412 * h * (e + 0.3) * (u + 0.264) / ((e - 0.258) * (u + 0.8))};
}

struct Strip {
    Nm width, quarter, half;
};

// Invert the same quasi-static impedance used by the RF primitives.
Strip strip(const PatchSubstrate& s, double lambda, double impedance) {
    auto effective = [&](double w) {
        return microstrip_effective_er(w / 1000, s.height_nm / 1000., s.copper_nm / 1000., s.er);
    };
    double lo = 0.01 * s.height_nm, hi = 20. * s.height_nm;
    for (int i = 0; i < 60; ++i) {
        const double w = (lo + hi) / 2, u = w / s.height_nm;
        const double f = 6 + (2 * pi - 6) * std::exp(-std::pow(30.666 / u, 0.7528));
        const double z = 60 / std::sqrt(effective(w)) * std::log(f / u + std::sqrt(1 + 4 / (u * u)));
        if (z > impedance) lo = w;
        else hi = w;
    }
    const Nm w = std::llround(hi);
    const double guided = lambda / std::sqrt(effective(static_cast<double>(w)));
    return {w, std::llround(guided / 4), std::llround(guided / 2)};
}

// Sample T_(N-1)(x0 cos(psi/2)) at N harmonics. The half-integer centre for
// even N is essential to recover the symmetric real voltage coefficients.
std::vector<double> weights(PatchTaper taper, double sidelobe_db, int n) {
    std::vector<double> a(n, 1);
    if (taper == PatchTaper::Uniform) return a;
    require(taper == PatchTaper::DolphChebyshev && sidelobe_db >= -60 && sidelobe_db < 0,
            "Invalid amplitude taper");
    const double x0 = std::cosh(std::acosh(std::pow(10., -sidelobe_db / 20)) / (n - 1));
    std::fill(a.begin(), a.end(), 0.);
    for (int k = 0; k < n; ++k) {
        const double x = x0 * std::cos(pi * k / n);
        double p = 1, t = x;
        for (int j = 2; j < n; ++j) {
            const double next = 2 * x * t - p;
            p = t;
            t = next;
        }
        for (int j = 0; j < n; ++j)
            a[j] += t * std::cos(pi * k * (2 * j - n + 1) / n);
    }
    const double peak = *std::max_element(a.begin(), a.end());
    for (int j = 0; j <= (n - 1) / 2; ++j)
        a[n - 1 - j] = a[j] = a[j] / peak;
    return a;
}

// Ideal equal-impedance hybrid with matched terminations. Even and odd
// symmetry in each axis diagonalizes the four-port nodal admittance. Equal
// orthogonal modes preserve the output ratio, so solve the circular-component
// ratio for the 3 dB edge. Modal mismatch can narrow this interval substantially.
double hybrid_ar_bandwidth() {
    double low = 0, high = 0.5;
    for (int i = 0; i < 48; ++i) {
        const double offset = (low + high) / 2, angle = pi / 2 * (1 + offset);
        std::complex<double> x{}, y{};
        for (double a : {-1., 1.}) {
            for (double b : {-1., 1.}) {
                const double value = (std::sqrt(2.) * a + b - (std::sqrt(2.) + 1) * std::cos(angle))
                                     / std::sin(angle);
                const std::complex<double> admittance{0, value};
                const auto mode = (1. - admittance) / (1. + admittance);
                x += a * mode;
                y += a * b * mode;
            }
        }
        const std::complex<double> jy{-y.imag(), y.real()};
        const double rh = std::abs(x + jy), lh = std::abs(x - jy);
        if (rh + lh <= std::pow(10., 3. / 20) * (rh - lh)) low = offset;
        else high = offset;
    }
    return 2 * low;
}

struct Point { Nm x, y; };
using Polygon = std::vector<Point>;

struct Copper {
    std::vector<Polygon> polygons;
    std::vector<Point> ports;

    void rect(Nm x, Nm y, Nm w, Nm h) {
        polygons.push_back({{x, y}, {x + w, y}, {x + w, y + h}, {x, y + h}});
    }

    // Overlap adjoining rectangles at the corners. No diagonal endpoint rounding.
    void line(Point a, Point b, Nm w) {
        rect(std::min(a.x, b.x) - w / 2, std::min(a.y, b.y) - w / 2,
             std::abs(a.x - b.x) + w, std::abs(a.y - b.y) + w);
    }

    // Butt the wider 50 ohm section against a transformer at its calculated
    // end plane. A square cap here would shorten every quarter-wave section.
    void after_transformer(Point a, Point b, Nm w) {
        if (a.x == b.x) {
            const Nm end = b.y + (b.y > a.y ? w - w / 2 : -w / 2);
            rect(a.x - w / 2, std::min(a.y, end), w, std::abs(end - a.y));
        } else {
            const Nm end = b.x + (b.x > a.x ? w - w / 2 : -w / 2);
            rect(std::min(a.x, end), a.y - w / 2, std::abs(end - a.x), w);
        }
    }

    void inset(const PatchElement& e, Nm depth, Nm trace, Nm gap, int direction) {
        const Nm left = e.x_nm - e.width_nm / 2, top = e.y_nm - e.length_nm / 2;
        const Nm right = left + e.width_nm, bottom = top + e.length_nm;
        const Nm a = e.x_nm - trace / 2 - gap, b = a + trace + 2 * gap;
        require(a > left && b < right && depth < e.length_nm / 2, "Inset does not fit");
        const Nm edge = direction > 0 ? bottom : top, end = edge - direction * depth;
        polygons.push_back({{left, edge}, {a, edge}, {a, end}, {b, end}, {b, edge},
                            {right, edge}, {right, top + bottom - edge}, {left, top + bottom - edge}});
        rect(a + gap, std::min(edge, end) - 1, trace, depth + 2);
    }
};

// A branch-line hybrid with 35.36 ohm series arms and 50 ohm shunts.
// The lower output lags the upper by 90 degrees. The upper path adds a
// half-shunt dogleg to equalize both lengths to the orthogonal patch edges.
void gnss(Copper& cu, const PatchArrayDesign& d, Strip feed, Strip arm) {
    const Nm side = d.elements.front().width_nm, half = side / 2;
    const Nm l = -half, r = l + side, cut = d.truncation_nm;
    const Nm w = feed.width;
    if (cut) {
        require(cut + w < half, "Corner cut reaches feed");
        cu.polygons.push_back({{l + cut, l}, {r, l}, {r, r - cut}, {r - cut, r}, {l, r}, {l, l + cut}});
        cu.ports.push_back({l - feed.quarter, 0});
        cu.line(cu.ports.front(), {l, 0}, w);
        return;
    }
    cu.rect(l, l, side, side);
    const Nm x = l - feed.quarter, y = r + feed.quarter;
    const Nm left = x - arm.quarter, bottom = y + feed.quarter, jog = x - feed.quarter / 2;
    require(arm.width * 2 < feed.quarter && w * 2 < arm.quarter, "Hybrid arms do not fit");
    for (Nm row : {y, bottom}) {
        cu.line({left, row}, {x, row}, arm.width);
        cu.ports.push_back({left - feed.quarter, row});
        cu.line(cu.ports.back(), {left, row}, w);
    }
    for (Nm col : {left, x}) cu.line({col, y}, {col, bottom}, w);
    cu.line({x, y}, {x, r}, w);
    cu.line({x, r}, {jog, r}, w);
    cu.line({jog, r}, {jog, 0}, w);
    cu.line({jog, 0}, {l, 0}, w);
    cu.line({x, bottom}, {0, bottom}, w);
    cu.line({0, bottom}, {0, r}, w);
}

// Each T transforms two 50 ohm loads to parallel 100 ohm branches. In each
// pair the lower patch is fed from the opposite edge. Add lambda_g/2 of
// 50 ohm line to compensate the reversed polarity of the fundamental mode.
void corporate(Copper& cu, const PatchArrayDesign& d, int n, Strip feed, Strip arm, Nm gap) {
    const Nm p = d.pitch_nm, mid = p / 2, w = feed.width, q = arm.quarter;
    const Nm reach = mid - (d.elements.front().length_nm + 1) / 2;
    const Nm offset = (reach + w / 2) / 2;
    const Nm turn = q - feed.quarter;
    require(reach > w * 3 / 2 && reach >= q && mid > feed.quarter + w &&
            feed.quarter > w && turn >= 0 && turn < offset && q > arm.width &&
            p > d.elements.front().width_nm + w, "Pitch cannot fit corporate feed");
    auto split = [&](Point a, int dx, int dy, Nm distance) {
        Point b{a.x + dx * q, a.y + dy * q};
        Point end{a.x + dx * distance, a.y + dy * distance};
        cu.line(a, b, arm.width);
        cu.after_transformer(b, end, w);
        return end;
    };
    const Point root{(n - 1) * p / 2, (n - 1) * p / 2};
    cu.ports.push_back(root);
    for (int col = 0; col < n; col += 2) {
        const auto bus = n == 2 ? root : split(root, col ? 1 : -1, 0, p);
        for (int row = 0; row < n; row += 2) {
            const auto pair = n == 2 ? bus : split(bus, 0, row ? 1 : -1, p);
            for (int i = 0; i < 2; ++i) {
                const int sign = i ? 1 : -1;
                const auto& upper = d.elements[row * n + col + i];
                const auto& lower = d.elements[(row + 1) * n + col + i];
                const auto leaf = split(pair, sign, 0, mid + i * (p % 2));
                cu.inset(upper, d.inset_nm, w, gap, 1);
                cu.inset(lower, d.inset_nm, w, gap, -1);
                split(leaf, 0, -1, reach);
                const Point step{leaf.x + sign * feed.quarter, leaf.y};
                cu.line(leaf, step, arm.width);
                cu.line(step, {step.x, step.y + turn}, arm.width);
                cu.after_transformer({step.x, step.y + turn}, {step.x, step.y + offset}, w);
                cu.line({step.x, step.y + offset}, {leaf.x, leaf.y + offset}, w);
                cu.line({leaf.x, leaf.y + offset}, {leaf.x, leaf.y + reach}, w);
            }
        }
    }
}

PatchGeometry serialize(const Copper& cu, const PatchSubstrate& s, Nm margin, Nm air, Nm trace) {
    Nm x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    for (const auto& poly : cu.polygons) {
        for (auto [x, y] : poly) {
            x0 = std::min(x0, x - margin);
            x1 = std::max(x1, x + margin);
            y0 = std::min(y0, y - margin);
            y1 = std::max(y1, y + margin);
        }
    }
    // Make the ground pad centre representable on the integer grid.
    x1 += (x1 - x0) % 2;
    y1 += (y1 - y0) % 2;
    const auto anchor = cu.ports.front();
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::fixed << std::setprecision(6);
    auto xy = [&](Nm x, Nm y) { out << x / 1e6 << ' ' << y / 1e6; };
    auto footprint = [&](bool library) {
        out << "(footprint \"PatchArray\"";
        if (library) out << " (version 20260206) (generator \"hyperroute\")";
        out << " (layer \"F.Cu\")";
        if (!library) out << " (at 0 0)";
        out << "\n (descr \"" << PatchArrayDesign::qualification << "\")"
            << "\n (property \"Reference\" \"" << (library ? "REF**" : "AE1")
            << "\" (at 0 0) (layer \"F.SilkS\") (hide yes))"
            << "\n (attr smd board_only exclude_from_pos_files exclude_from_bom)"
            << "\n (pad \"1\" smd custom (at ";
        xy(anchor.x, anchor.y);
        out << ") (size ";
        xy(trace / 4, trace / 4);
        out << ") (layers \"F.Cu\")";
        if (!library) out << " (net 1 \"RF\")";
        out << " (options (clearance outline) (anchor circle)) (primitives";
        for (const auto& poly : cu.polygons) {
            out << "\n  (gr_poly (pts";
            for (auto [x, y] : poly) {
                out << " (xy ";
                xy(x - anchor.x, y - anchor.y);
                out << ')';
            }
            out << ") (width 0) (fill yes))";
        }
        out << "))\n (pad \"2\" smd rect (at ";
        xy((x0 + x1) / 2, (y0 + y1) / 2);
        out << ") (size ";
        xy(x1 - x0, y1 - y0);
        out << ") (layers \"B.Cu\")";
        if (!library) out << " (net 2 \"GND\")";
        out << "))\n";
    };
    PatchGeometry g;
    footprint(true);
    g.kicad_mod = out.str();
    out.str("");
    out << "(kicad_pcb (version 20260206) (generator \"hyperroute\")"
        << "\n (general (thickness " << (2 * s.copper_nm + s.height_nm) / 1e6 << "))"
        << "\n (layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal) (25 \"Edge.Cuts\" user))"
        << "\n (setup (stackup (layer \"F.Cu\" (type \"copper\") (thickness " << s.copper_nm / 1e6 << "))"
        << "\n (layer \"dielectric 1\" (type \"core\") (thickness " << s.height_nm / 1e6 << ") (epsilon_r " << std::setprecision(12) << s.er
        << ") (loss_tangent " << s.loss_tangent << "))" << std::setprecision(6)
        << "\n (layer \"B.Cu\" (type \"copper\") (thickness " << s.copper_nm / 1e6 << "))))"
        << "\n (net 1 \"RF\") (net 2 \"GND\")\n";
    footprint(false);
    out << "(gr_rect (start ";
    xy(x0 - 1000000, y0 - 1000000);
    out << ") (end ";
    xy(x1 + 1000000, y1 + 1000000);
    out << ") (stroke (width 0.05) (type default)) (fill no) (layer \"Edge.Cuts\")))\n";
    g.kicad_pcb = out.str();
    g.cutout.pads = {{"AE1", ""}};
    g.cutout.margin_um = 1000;
    g.cutout.boundary_padding_um = air / 1000.;
    for (auto [x, y] : cu.ports) {
        const Vec2 p{x / 1000., y / 1000.};
        g.cutout.ports.push_back({g.cutout.ports.empty() ? "input" : "isolation_50ohm",
            {{"AE1", "1"}, "F.Cu", "RF", p}, {{"AE1", "2"}, "B.Cu", "GND", p}});
    }
    return g;
}

}  // namespace

PatchArrayDesign PatchArraySynthesizer::synthesize(const PatchArraySpec& s) {
    return build(s, 0);
}

PatchGeometry PatchArraySynthesizer::geometry(const PatchArraySpec& s, std::size_t corner) {
    return build(s, corner).nominal;
}

PatchArrayDesign PatchArraySynthesizer::build(const PatchArraySpec& s, std::size_t corner) {
    const bool gnss_band = s.feed == PatchFeed::Truncated || s.feed == PatchFeed::Quadrature;
    const bool series = s.feed == PatchFeed::Series, tree = s.feed == PatchFeed::Corporate;
    const auto f = s.frequency_hz;
    require(gnss_band ? (f == s.l1 || f == s.l2 || f == s.l5) :
            ((series || tree || s.feed == PatchFeed::Inset) &&
             (f == 24000000000 || f == 60000000000 || (f >= 77000000000 && f <= 81000000000))),
            "Unsupported frequency or feed");
    auto sub = s.substrate;
    const double h = static_cast<double>(sub.height_nm);
    require(h >= 10000 && h <= 10000000 && sub.copper_nm > 0 && sub.copper_nm < h &&
            sub.dk_tolerance >= 0 && sub.er - sub.dk_tolerance > 1 && sub.er + sub.dk_tolerance <= 25 &&
            sub.loss_tangent >= 0 && sub.loss_tangent < 1 && sub.roughness_rms_um >= 0 &&
            std::isfinite(sub.roughness_rms_um), "Invalid substrate");
    require(!gnss_band || (s.loaded_q >= 5 && s.loaded_q <= 10000), "Invalid modal Q");
    require(s.max_scan_deg >= 0 && s.max_scan_deg <= 90 && s.pitch_nm >= 0 &&
            (s.upper_hz == 0 || s.upper_hz >= f), "Invalid scan range");
    require((!tree || s.count == 2 || s.count == 4) && (!series || (s.count >= 2 && s.count <= 32)),
            "Invalid array size");
    PatchArrayDesign d;
    const double lambda = d.wavelength_nm = c_nm / f;
    d.max_scan_deg = s.max_scan_deg;
    const Nm minimum = static_cast<Nm>(std::ceil(lambda / 4));
    d.ground_margin_nm = s.ground_margin_nm.value_or(minimum);
    require(d.ground_margin_nm >= 0 && d.ground_margin_nm <= 500000000, "Invalid ground margin");
    if (d.ground_margin_nm < minimum || !s.ground_unbroken)
        d.warnings.emplace_back("Installed ground requires a solid plane with at least lambda/4 margin.");
    const double skin_um = 1e6 / std::sqrt(pi * f * 4e-7 * pi * 5.8e7);
    const double rough = sub.roughness_rms_um / skin_um;
    d.roughness_loss_factor += 2 / pi * std::atan(1.4 * rough * rough);
    if (!gnss_band && (sub.fr4 || sub.loss_tangent >= 0.01 || rough >= 1))
        d.warnings.emplace_back("High risk at mmWave. Check FR4, dielectric loss and copper roughness.");
    if (h * std::sqrt(sub.er - 1) > lambda * 0.05)
        d.warnings.emplace_back("Electrically thick substrate. Check surface waves.");

    double width = lambda / 2 * std::sqrt(2 / (sub.er + 1));
    // A square's width enters its own fringing correction.
    for (int i = 0; gnss_band && i < 32; ++i) {
        auto [e, dl] = cavity(width, h, sub.er);
        width = lambda / (2 * std::sqrt(e)) - 2 * dl;
        require(width > 0, "Substrate too thick for square patch");
    }
    const Nm W = std::llround(width);
    const auto [er, dl] = cavity(width, h, sub.er);
    d.effective_er = er;
    d.fringe_nm = dl;
    const Nm L = gnss_band ? W : std::llround(lambda / (2 * std::sqrt(er)) - 2 * dl);
    auto feed = strip(sub, lambda, 50);
    auto arm = strip(sub, lambda, tree ? 50 * std::sqrt(2.) : 50 / std::sqrt(2.));
    require(L > 50000 && W > feed.width && feed.width > (gnss_band ? 1000 : 26000), "Patch or feed too small");
    if (gnss_band) {
        // Equal-amplitude, split-mode resonators, 3 dB AR fractional bandwidth ~0.348/Q.
        // For a hybrid, intersect the ideal AR band with the patch's VSWR 2 band.
        const double fractional = s.feed == PatchFeed::Truncated ? 0.348 / s.loaded_q :
            std::min(hybrid_ar_bandwidth(), 1 / (std::sqrt(2.) * s.loaded_q));
        d.axial_ratio_bandwidth_mhz = f / 1e6 * fractional;
        if (s.feed == PatchFeed::Truncated) d.truncation_nm = std::llround(W / std::sqrt(2 * s.loaded_q));
        else d.warnings.emplace_back("Fit a 50 ohm termination at the hybrid isolation port.");
    } else if (!series) {
        require(s.edge_ohm > 50 && std::isfinite(s.edge_ohm), "Unreachable 50 ohm inset match");
        d.inset_nm = std::llround(L / pi * std::acos(std::sqrt(50 / s.edge_ohm)));
        require(d.inset_nm > 0, "Inset below grid resolution");
    }
    if (tree || s.feed == PatchFeed::Quadrature) {
        d.transformer_width_nm = arm.width;
        d.quarter_wave_nm = arm.quarter;
    }
    if (tree || series) {
        d.spacing_limit_nm = c_nm / (s.upper_hz ? s.upper_hz : f) / (1 + std::sin(rad * s.max_scan_deg));
        if (series) d.series_link_nm = feed.half;
        d.pitch_nm = s.pitch_nm ? s.pitch_nm : (series ? L + d.series_link_nm : std::llround(0.64 * lambda));
        require(d.pitch_nm < d.spacing_limit_nm, "Grating lobe at requested pitch and scan");
        require(!series || d.pitch_nm == L + d.series_link_nm, "Series link must be half a guided wave");
    }
    const int n = tree || series ? s.count : 1;
    require(series || s.taper == PatchTaper::Uniform, "Only a series feed can taper the copper");
    const auto taper = weights(s.taper, s.sidelobe_db, n);
    for (int row = 0; row < n; ++row)
        for (int col = 0; col < (tree ? n : 1); ++col)
            d.elements.push_back({col * d.pitch_nm, row * d.pitch_nm,
                                  std::llround(W * taper[row]), L, taper[row]});

    // Keep the nominal metal geometry when changing Dk. Use the same
    // continuous width as the seed and report drift relative to rounded L.
    auto add_corner = [&](Nm bias, double dk) {
        const auto [e, extension] = cavity(width, h, dk);
        const double mhz = c_nm / (2e6 * std::sqrt(e) * (L + bias + 2 * extension));
        const double reference = d.corners.empty() ? mhz : d.corners.front().resonance_mhz;
        d.corners.push_back({bias, L + bias, feed.width + bias, dk, mhz, mhz - reference});
    };
    add_corner(0, sub.er);
    if (!gnss_band) {
        for (Nm bias : {-25000, -15000, 15000, 25000}) add_corner(bias, sub.er);
        if (sub.dk_tolerance > 0) {
            add_corner(0, sub.er - sub.dk_tolerance);
            add_corner(0, sub.er + sub.dk_tolerance);
        }
    }
    require(corner < d.corners.size(), "Unknown fabrication corner");
    const auto& process = d.corners[corner];
    feed.width = process.trace_nm;
    arm.width += process.bias_nm;
    sub.er = process.er;
    Copper cu;
    const Nm gap = std::max<Nm>(50000, sub.height_nm / 2);
    for (auto& e : d.elements) e.length_nm = process.length_nm;
    if (gnss_band) {
        gnss(cu, d, feed, arm);
    } else if (tree) {
        require(arm.width > 0, "Etch removes transformer");
        corporate(cu, d, n, feed, arm, gap);
    } else {
        const auto& first = d.elements.front();
        const Nm bottom = first.length_nm - first.length_nm / 2;
        if (series) {
            for (const auto& e : d.elements) {
                require(e.width_nm > feed.width, "Taper narrower than feed");
                cu.rect(-e.width_nm / 2, e.y_nm - e.length_nm / 2, e.width_nm, e.length_nm);
                if (e.y_nm) cu.line({0, e.y_nm - d.pitch_nm + bottom}, {0, e.y_nm - e.length_nm / 2}, feed.width);
            }
        } else cu.inset(first, d.inset_nm, feed.width, gap, 1);
        const Nm edge = series ? -first.length_nm / 2 : bottom;
        cu.ports.push_back({0, edge + (series ? -feed.quarter : feed.quarter)});
        cu.line(cu.ports.front(), {0, edge}, feed.width);
    }
    d.nominal = serialize(cu, sub, d.ground_margin_nm, minimum, feed.width);
    return d;
}

FiniteArray PatchArraySynthesizer::finite_array(const PatchArrayDesign& design, std::size_t rows,
        std::size_t columns, std::size_t observations, std::size_t memory_cap_bytes) {
    finite_array_bytes(rows, columns, observations, memory_cap_bytes);
    require(observations && design.elements.size() == rows * columns, "Invalid patch array dimensions");
    FiniteArray array;
    array.rows = rows;
    array.columns = columns;
    array.memory_cap_bytes = memory_cap_bytes;
    for (const auto& e : design.elements) {
        // KiCad Y increases down the board. The scan azimuth increases towards -Y.
        array.positions_m.push_back({1e-9 * e.x_nm, -1e-9 * e.y_nm, 0});
        array.taper.push_back(e.weight);
    }
    return array;
}

FiniteArray PatchArraySynthesizer::finite_array(const PatchGrid& grid, std::size_t observations,
        std::size_t memory_cap_bytes) {
    finite_array_bytes(grid.rows, grid.columns, observations, memory_cap_bytes);
    require(observations && grid.pitch_x_nm > 0 && grid.pitch_y_nm > 0, "Invalid patch grid");
    const auto x = weights(grid.taper, grid.sidelobe_db, static_cast<int>(grid.columns));
    const auto y = weights(grid.taper, grid.sidelobe_db, static_cast<int>(grid.rows));
    FiniteArray array;
    array.rows = grid.rows;
    array.columns = grid.columns;
    array.memory_cap_bytes = memory_cap_bytes;
    for (std::size_t row = 0; row < grid.rows; ++row) {
        for (std::size_t col = 0; col < grid.columns; ++col) {
            array.positions_m.push_back({1e-9 * grid.pitch_x_nm * col, -1e-9 * grid.pitch_y_nm * row, 0});
            array.taper.push_back(x[col] * y[row]);
        }
    }
    return array;
}

std::complex<double> PatchArraySynthesizer::array_factor(const PatchArrayDesign& d, double theta,
        double phi, double scan, double azimuth, const std::vector<std::complex<double>>& drive) {
    require(d.wavelength_nm > 0 && std::abs(theta) <= 90 && std::abs(scan) <= d.max_scan_deg &&
            std::isfinite(phi) && std::isfinite(azimuth) &&
            (drive.empty() || drive.size() == d.elements.size()), "Invalid scan or excitation");
    const double obs = std::sin(rad * theta), steer = std::sin(rad * scan);
    const double u = obs * std::cos(rad * phi) - steer * std::cos(rad * azimuth);
    const double v = obs * std::sin(rad * phi) - steer * std::sin(rad * azimuth);
    std::complex<double> sum{};
    double normalization = 0;
    for (std::size_t i = 0; i < d.elements.size(); ++i) {
        const auto& e = d.elements[i];
        const auto a = e.weight * (drive.empty() ? std::complex<double>(1) : drive[i]);
        const double phase = 2 * pi * (e.x_nm * u - e.y_nm * v) / d.wavelength_nm;
        sum += a * std::polar(1., phase);
        normalization += std::abs(a);
    }
    require(normalization > 0 && std::isfinite(normalization), "No finite incident wave");
    return sum / normalization;
}

PatchBeam PatchArraySynthesizer::beam(const PatchArrayDesign& d, double scan, double phi) {
    auto power = [&](double theta) { return std::norm(array_factor(d, theta, phi, scan, phi)); };
    PatchBeam result;
    double peak = 0;
    // Walk out from the exact steering direction. Interpolate both half-power
    // crossings and count only local peaks beyond the first minimum on each side.
    auto half = [&](int sign) -> std::optional<double> {
        double previous = power(scan), before = previous;
        bool beyond = false;
        std::optional<double> crossing;
        constexpr double step = 0.05;
        for (int i = 1; i <= 3600; ++i) {
            const double angle = scan + sign * i * step;
            if (std::abs(angle) > 90) break;
            const double value = power(angle);
            if (!crossing && previous > 0.5 && value <= 0.5)
                crossing = angle - sign * step * (0.5 - value) / (previous - value);
            if (crossing && previous < before && previous <= value) beyond = true;
            if (beyond && previous > before && previous >= value) peak = std::max(peak, previous);
            before = previous;
            previous = value;
        }
        return crossing;
    };
    const auto left = half(-1);
    const auto right = half(1);
    if (left && right) result.hpbw_deg = *right - *left;
    if (peak > 0) result.sll_db = 10 * std::log10(peak);
    return result;
}

}  // namespace kr
