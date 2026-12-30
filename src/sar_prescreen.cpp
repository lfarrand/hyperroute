// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/sar_prescreen.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <limits>
#include <locale>
#include <sstream>
#include <stdexcept>

namespace kr {
namespace {

void require(bool ok, const char* reason) {
    if (!ok) throw std::invalid_argument(reason);
}

double finite(double x) {
    require(std::isfinite(x), "Non-finite SAR input or calculation");
    return x;
}

void check_frequency(double mhz) {
    require(mhz >= 300 && mhz <= 6000, "SAR screen supports 300 to 6000 MHz only");
}

struct Target { double mhz, epsilon, sigma; };

// IEC/IEEE 62209-1528:2020 Table 2, common tissue-equivalent medium.
constexpr Target common[] = {
    {300,45.3,.87}, {450,43.5,.87}, {750,41.9,.89}, {835,41.5,.90}, {900,41.5,.97},
    {1450,40.5,1.20}, {1800,40,1.40}, {2000,40,1.40}, {2100,39.8,1.49},
    {2450,39.2,1.80}, {2600,39,1.96}, {3000,38.5,2.40}, {3500,37.9,2.91},
    {4000,37.4,3.43}, {4500,36.8,3.94}, {5000,36.2,4.45}, {5200,36,4.66},
    {5400,35.8,4.86}, {5600,35.5,5.07}, {5800,35.3,5.27}, {6000,35.1,5.48}
};

// KDB 865664 D01 body targets. Do not extrapolate the older liquid.
constexpr Target legacy[] = {
    {300,58.2,.92}, {450,56.7,.94}, {835,55.2,.97}, {900,55,1.05}, {915,55,1.06},
    {1450,54,1.30}, {1610,53.8,1.40}, {1800,53.3,1.52}, {2000,53.3,1.52},
    {2450,52.7,1.95}, {3000,52,2.73}, {5000,49.3,5.07}, {5100,49.1,5.18},
    {5200,49,5.30}, {5300,48.9,5.42}, {5400,48.7,5.53}, {5500,48.6,5.65},
    {5600,48.5,5.77}, {5700,48.3,5.88}, {5800,48.2,6.00}
};

// RSS-102 issue 6, section 6.3 Table 11. Use the smaller distance
// between columns. The final column applies strictly above 50 mm.
double rss_limit(double mhz, double mm) {
    struct Row { double mhz; double mw[10]; };
    constexpr Row table[] = {
        {300, {45,116,139,163,189,216,246,280,319,362}},
        {450, {32,71,87,104,124,147,175,208,248,296}},
        {835, {21,32,41,54,72,96,129,172,228,298}},
        {1900,{6,10,18,33,57,92,138,194,257,323}},
        {2450,{3,7,16,32,56,89,128,170,209,245}},
        {3500,{2,6,15,29,50,72,94,114,134,158}},
        {5800,{1,5,13,23,32,41,54,74,102,128}}
    };
    const int column = mm > 50 ? 9 : std::clamp(static_cast<int>(mm / 5) - 1, 0, 8);
    const Row* hi = table + 1;
    while (mhz > hi->mhz) ++hi;
    const Row& lo = hi[-1];
    return std::lerp(lo.mw[column], hi->mw[column], (mhz - lo.mhz) / (hi->mhz - lo.mhz));
}

SarChannel standalone(const SarTransmitter& tx, bool limb) {
    check_frequency(tx.frequency_mhz);
    require(tx.separation_mm && *tx.separation_mm >= 0 && *tx.separation_mm <= 200,
            "Portable separation in [0,200] mm required");
    require(tx.tune_up_tolerance_db && *tx.tune_up_tolerance_db >= 0,
            "Nonnegative upper tune-up tolerance required");
    require(tx.duty_cycle > 0 && tx.duty_cycle <= 1, "Invalid duty cycle");
    SarChannel c;
    c.average_mw = finite(std::pow(10., (finite(tx.conducted_peak_dbm) +
                                       finite(*tx.tune_up_tolerance_db)) / 10) * tx.duty_cycle);
    require(c.average_mw > 0, "Power underflow");
    const double ghz = tx.frequency_mhz / 1000;
    const double mm = *tx.separation_mm;
    const double d = std::max(5., std::round(mm));
    const double p = std::round(c.average_mw);
    const double factor = limb ? 7.5 : 3.;
    // KDB 447498 D01 v06 4.3.1. Keep the continuous threshold as
    // well as the procedure's rounded standalone comparison.
    c.d01_threshold_mw = factor * std::min(d, 50.) / std::sqrt(ghz)
                       + std::max(0., d - 50) * std::min(10., tx.frequency_mhz / 150);
    c.d01_excluded = mm <= 50 ? std::round(p / d * std::sqrt(ghz) * 10) <= 10 * factor
                              : p <= std::round(c.d01_threshold_mw);

    // D04, 47 CFR 1.1307(b)(3)(i)(A,B). Never clamp into the Pth domain.
    if (c.average_mw <= 1) c.d04_excluded = true;
    if (mm >= 5) {
        const double erp20 = std::min(3060., 2040 * ghz);
        const double x = std::log10(erp20 * std::sqrt(ghz) / 60);
        c.d04_threshold_mw = erp20 * std::pow(mm / 200, x);
    }
    if (tx.frequency_mhz <= 5800)
        c.rss102_threshold_mw = rss_limit(tx.frequency_mhz, mm) * (limb ? 2.5 : 1.);
    if (tx.gain_dbi) {
        const double eirp = finite(c.average_mw * std::pow(10., finite(*tx.gain_dbi) / 10));
        if (c.d04_threshold_mw) {
            const double erp = eirp / std::pow(10., 2.15 / 10);
            c.d04_ratio = std::max(c.average_mw, erp) / *c.d04_threshold_mw;
            c.d04_excluded = c.average_mw <= 1 || *c.d04_ratio <= 1;
        }
        if (c.rss102_threshold_mw) {
            c.rss102_ratio = std::max(c.average_mw, eirp) / *c.rss102_threshold_mw;
            c.rss102_excluded = *c.rss102_ratio <= 1;
        }
    }
    return c;
}

void simultaneous(SarReport& r, std::span<const SarTransmitter> tx, bool limb) {
    std::vector<double> sar;
    double sum = 0, total_mw = 0;
    bool spaced_low_power = true;
    r.d04_ratio_sum = 0;
    for (std::size_t i = 0; i < tx.size(); ++i) {
        const auto& t = tx[i];
        const auto& c = r.channels[i];
        if (t.nearest_radiator_mm)
            require(finite(*t.nearest_radiator_mm) >= 0, "Negative radiating structure gap");
        spaced_low_power &= c.average_mw <= 1 && t.nearest_radiator_mm && *t.nearest_radiator_mm >= 20;
        total_mw = finite(total_mw + c.average_mw);
        r.d01_power_ratio_sum += c.average_mw / c.d01_threshold_mw;
        if (r.d04_ratio_sum && c.d04_ratio)
            *r.d04_ratio_sum = finite(*r.d04_ratio_sum + *c.d04_ratio);
        else r.d04_ratio_sum.reset();
        if (t.peak_mm) for (double x : *t.peak_mm) finite(x);
        if (t.reported_sar_w_kg) {
            require(finite(*t.reported_sar_w_kg) >= 0, "Negative reported SAR");
            sar.push_back(*t.reported_sar_w_kg);
        } else if (c.d01_excluded) {
            // D01 4.3.2(b) estimates are only for simultaneous transmission.
            const double d = std::max(5., *t.separation_mm);
            sar.push_back(d > 50 ? (limb ? 1. : .4)
                                 : c.average_mw / d * std::sqrt(t.frequency_mhz / 1000)
                                   / (limb ? 18.75 : 7.5));
        } else continue;
        sum = finite(sum + sar.back());
    }
    if (tx.size() == 1) {
        r.d04_excluded = r.channels.front().d04_excluded;
        return;
    }
    // Do not mix the 1 mW route with Pth fractions.
    if (total_mw < 1 || spaced_low_power) r.d04_excluded = true;
    else if (r.d04_ratio_sum) r.d04_excluded = *r.d04_ratio_sum <= 1;
    if (sar.size() != tx.size()) return;
    const double limit = limb ? 4. : 1.6;
    r.d01_sar_ratio_sum = sum / limit;
    r.simultaneous_excluded = sum <= limit;
    if (*r.simultaneous_excluded) return;

    // D01 4.3.2(c,d). Missing or coincident peaks cannot rescue a failed sum.
    double worst = 0;
    for (std::size_t i = 0; i < tx.size(); ++i) {
        if (!tx[i].peak_mm || sar[i] > limit) return;
        for (std::size_t j = 0; j < i; ++j) {
            auto a = *tx[i].peak_mm, b = *tx[j].peak_mm;
            const bool measured = tx[i].reported_sar_w_kg && tx[j].reported_sar_w_kg;
            const double mm = finite(std::hypot(a[0]-b[0], a[1]-b[1], measured ? a[2]-b[2] : 0.));
            if (mm == 0) return;
            worst = std::max(worst, finite(std::round(100 * std::pow(sar[i]+sar[j], 1.5) / mm) / 100));
        }
    }
    r.worst_splsr = worst;
    r.simultaneous_excluded = worst <= (limb ? .10 : .04);
}

// A box integral of piecewise constant samples is multilinear between
// successive face/voxel crossings. Its maximum therefore occurs with at
// least one face on a grid plane on each axis. Try both orientations for
// fractional widths. Negative samples mark air and invalidate a whole box.
using Volume = std::vector<double>;

void average_axis(const Volume& in, Volume& out, std::size_t stride, std::size_t n,
                  double width, bool reverse) {
    const auto whole = static_cast<std::size_t>(width);
    const double part = width - static_cast<double>(whole);
    const auto count = whole + (part > 0);
    Volume prefix(n + 1);
    for (std::size_t base = 0; base < in.size(); base += n * stride) {
        for (std::size_t offset = 0; offset < stride; ++offset) {
            auto index = [&](std::size_t i) {
                return base + offset + stride * (reverse ? n-1-i : i);
            };
            std::size_t begin = 0;
            for (std::size_t i = 0; i < n; ++i) {
                const double v = in[index(i)];
                if (v < 0) begin = i + 1;
                prefix[i+1] = prefix[i] + std::max(0., v);
                if (i+1 < count) continue;
                const auto first = i+1-count;
                const auto low = reverse ? n-1-i : first;
                out[base + offset + low * stride] = first < begin ? -1. :
                    (prefix[first+whole] - prefix[first] + part * v) / width;
            }
        }
    }
}

std::optional<SarPeak> peak(const SarFieldGrid& g, const Volume& local, double side,
                            bool& truncated) {
    const auto [nx, ny, nz] = g.cells;
    const std::array<std::size_t, 3> stride{1, nx, nx*ny};
    SarPoint widths{};
    std::array<std::size_t, 3> starts{};
    const auto hotspot = static_cast<std::size_t>(std::max_element(local.begin(), local.end()) - local.begin());
    SarPoint hot{};
    for (int axis = 0; axis < 3; ++axis) {
        const double n = static_cast<double>(g.cells[axis]);
        double w = side / g.pitch_mm[axis];
        if (std::abs(w - std::round(w)) < 1e-12) w = std::round(w);
        if (w > n || w < 2) {
            truncated = true;
            return {};
        }
        widths[axis] = w;
        starts[axis] = g.cells[axis] + 1 - static_cast<std::size_t>(std::ceil(w));
        hot[axis] = static_cast<double>(hotspot / stride[axis] % g.cells[axis]) + .5;
        if (hot[axis] < w/2 || hot[axis] > n-w/2) truncated = true;
    }

    SarPeak best;
    best.w_kg = -1;
    bool covered = false;
    Volume work[3] = {Volume(local.size()), Volume(local.size()), Volume(local.size())};
    SarPoint shift{};
    auto scan = [&](auto&& self, int axis) -> void {
        const double w = widths[axis];
        for (int reverse = 0; reverse <= (w != std::floor(w) ? 1 : 0); ++reverse) {
            shift[axis] = reverse ? std::ceil(w) - w : 0.;
            average_axis(axis ? work[axis-1] : local, work[axis], stride[axis],
                         g.cells[axis], w, reverse != 0);
            if (axis < 2) {
                self(self, axis + 1);
                continue;
            }
            for (std::size_t z = 0; z < starts[2]; ++z)
            for (std::size_t y = 0; y < starts[1]; ++y)
            for (std::size_t x = 0; x < starts[0]; ++x) {
                const double value = work[2][x + nx*(y + ny*z)];
                if (value < 0) {
                    truncated = true;
                    continue;
                }
                if (covered && value <= best.w_kg) continue;
                const std::size_t cell[] = {x,y,z};
                SarPoint centre{};
                bool contains = true;
                for (int a = 0; a < 3; ++a) {
                    const double low = static_cast<double>(cell[a]) + shift[a];
                    contains &= low <= hot[a] && hot[a] <= low + widths[a];
                    centre[a] = g.origin_mm[a] + low * g.pitch_mm[a] + side/2;
                }
                covered |= contains;
                if (value > best.w_kg) best = SarPeak{{}, value, centre};
            }
        }
    };
    scan(scan, 0);
    if (!covered) return {};
    return best;
}

// Independent closed-form check for each mass. The strongest layer is at
// the high face after a layer of air. A reversed fractional box is required.
double reference_error(double side) {
    SarFieldGrid g;
    g.cells = {24,24,24};
    g.pitch_mm = {1,1,1};
    Volume samples(24*24*24);
    for (std::size_t i = 0; i < samples.size(); ++i) {
        const auto z = i / (24*24);
        samples[i] = z == 0 ? -1. : std::exp((static_cast<double>(z) - 23.5) / 10);
    }
    bool truncated = false;
    const auto result = peak(g, samples, side, truncated);
    const double exact = -10 * std::expm1(-side/10) / side;
    require(result && truncated && std::abs(result->centre_mm[2] - (24 - side/2)) < 1e-9,
            "SAR reference search failed");
    return std::abs(result->w_kg / exact - 1);
}

void check_id(const std::string& id) {
    require(id.find("CERTIFIED") == std::string::npos, "Certification claim in SAR evidence ID");
    require(!id.empty() && std::all_of(id.begin(), id.end(), [](char c) {
        return c >= '!' && c <= '~';
    }), "Printable geometry/pose and field validation identifiers required");
}

SarAbsorption integrate(const SarFieldGrid& g, double mhz, double mw) {
    check_id(g.geometry_pose_id);
    check_id(g.field_validation_id);
    require(g.frequency_mhz == mhz && g.density_kg_m3 == 1000 &&
            finite(g.reference_conducted_mw) > 0, "Inconsistent frequency, density or field drive");
    require(g.phasor == SarPhasor::peak || g.phasor == SarPhasor::rms, "Specify peak or RMS fields");
    const auto size = g.electric_v_m.size();
    std::size_t product = 1;
    double kg = g.density_kg_m3;
    for (int a = 0; a < 3; ++a) {
        require(g.cells[a] >= 2 && g.cells[a] <= size / product && g.pitch_mm[a] > 0,
                "Invalid 3D field dimensions");
        product *= g.cells[a];
        kg *= g.pitch_mm[a] / 1000;
        finite(finite(g.origin_mm[a]) + finite(g.pitch_mm[a] * static_cast<double>(g.cells[a])));
    }
    require(product == size && (g.conductivity_s_m.empty() || g.conductivity_s_m.size() == size)
            && finite(kg) > 0, "Invalid field or material grid");
    SarAbsorption a;
    a.phantom = SarPreScreener::phantom(mhz, g.liquid);
    const double scale = finite(mw / g.reference_conducted_mw / g.density_kg_m3
                                / (g.phasor == SarPhasor::peak ? 2 : 1));
    require(scale > 0, "Invalid field normalization");
    Volume local(size, -1.);
    double sum = 0;
    bool tissue = false;
    for (std::size_t i = 0; i < size; ++i) {
        const double sigma = g.conductivity_s_m.empty() ? a.phantom.sigma_s_m : g.conductivity_s_m[i];
        require(finite(sigma) >= 0, "Negative conductivity");
        if (sigma == 0) continue;
        tissue = true;
        const auto& e = g.electric_v_m[i];
        local[i] = finite(sigma * (std::norm(e[0]) + std::norm(e[1]) + std::norm(e[2])) * scale);
        a.max_local_w_kg = std::max(a.max_local_w_kg, local[i]);
        sum += local[i];
    }
    require(tissue, "No tissue in field grid");
    a.absorbed_power_w = finite(finite(sum) * kg);
    require(a.absorbed_power_w <= mw / 1000 * (1 + 1e-9), "Absorption exceeds conducted power");

    constexpr double side10 = 21.54434690031884; // cube root of 10000 mm^3
    static const double error1 = reference_error(10);
    static const double error10 = reference_error(side10);
    a.reference_relative_error_1g = error1;
    a.reference_relative_error_10g = error10;
    if (error1 < .005) a.peak_1g = peak(g, local, 10, a.boundary_truncated_1g);
    if (error10 < .005) a.peak_10g = peak(g, local, side10, a.boundary_truncated_10g);
    if (a.peak_1g) a.fcc_1g_margin_w_kg = 1.6 - a.peak_1g->w_kg;
    if (a.peak_10g) {
        a.icnirp_10g_margin_w_kg = 2. - a.peak_10g->w_kg;
        a.extremity_10g_margin_w_kg = 4. - a.peak_10g->w_kg;
    }
    return a;
}

void banner(std::ostream& out) {
    out << R"("unvalidated_prescreen_only":true,"certification_status":")"
        << SarNotice::certification_status << R"(","disclaimer":")" << SarNotice::disclaimer << '"';
}

template<class T>
void optional(std::ostream& out, const std::optional<T>& value) {
    if (value) out << *value;
    else out << "null";
}

template<class T>
void point(std::ostream& out, const std::array<T, 3>& p) {
    out << '[' << p[0] << ',' << p[1] << ',' << p[2] << ']';
}

void write_peak(std::ostream& out, const std::optional<SarPeak>& p) {
    if (!p) {
        out << "null";
        return;
    }
    out << '{';
    banner(out);
    out << R"(,"w_kg":)" << p->w_kg << R"(,"centre_mm":)";
    point(out, p->centre_mm);
    out << '}';
}

void write_absorption(std::ostream& out, const SarAbsorption& a, const SarFieldGrid& g) {
    out << '{';
    banner(out);
    out << R"(,"geometry_pose_id":)" << std::quoted(g.geometry_pose_id)
        << R"(,"field_validation_id":)" << std::quoted(g.field_validation_id)
        << R"(,"reference_conducted_mw":)" << g.reference_conducted_mw
        << R"(,"phasor":")" << (g.phasor == SarPhasor::peak ? "peak" : "rms")
        << R"(","cells":)";
    point(out, g.cells);
    out << R"(,"pitch_mm":)";
    point(out, g.pitch_mm);
    out << R"(,"origin_mm":)";
    point(out, g.origin_mm);
    out << R"(,"phantom":{)";
    banner(out);
    out << R"(,"source":")" << a.phantom.source
        << R"(","interpolation":"linear_in_log_frequency","epsilon_r":)" << a.phantom.epsilon_r
        << R"(,"sigma_s_m":)" << a.phantom.sigma_s_m
        << R"(,"density_kg_m3":)" << a.phantom.density_kg_m3
        << R"(,"cell_conductivity_supplied":)" << !g.conductivity_s_m.empty()
        << R"(},"max_local_w_kg":)" << a.max_local_w_kg
        << R"(,"absorbed_power_w":)" << a.absorbed_power_w
        << R"(,"averaging":"full tissue cubes, piecewise constant voxels")"
        << R"(,"reference":"exponential surface, 1 mm grid")"
        << R"(,"reference_relative_error_1g":)" << a.reference_relative_error_1g
        << R"(,"reference_relative_error_10g":)" << a.reference_relative_error_10g
        << R"(,"boundary_truncated_1g":)" << a.boundary_truncated_1g
        << R"(,"boundary_truncated_10g":)" << a.boundary_truncated_10g
        << R"(,"pssar_1g":)";
    write_peak(out, a.peak_1g);
    out << R"(,"pssar_10g":)";
    write_peak(out, a.peak_10g);
    out << R"(,"fcc_1g_margin_w_kg":)";
    optional(out, a.fcc_1g_margin_w_kg);
    out << R"(,"icnirp_10g_margin_w_kg":)";
    optional(out, a.icnirp_10g_margin_w_kg);
    out << R"(,"extremity_10g_margin_w_kg":)";
    optional(out, a.extremity_10g_margin_w_kg);
    out << '}';
}

std::string serialize(const SarReport& r, std::span<const SarTransmitter> tx, bool limb) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::boolalpha << std::setprecision(std::numeric_limits<double>::max_digits10) << '{';
    banner(out);
    out << R"(,"exposure":")" << (limb ? "extremity_10g" : "head_body_1g")
        << R"(","procedures":"KDB 447498 D01 v06 and D04, RSS-102 issue 6 table 11")"
        << R"(,"d01_power_ratio_sum":)" << r.d01_power_ratio_sum
        << R"(,"d01_sar_ratio_sum":)";
    optional(out, r.d01_sar_ratio_sum);
    out << R"(,"worst_splsr":)";
    optional(out, r.worst_splsr);
    out << R"(,"d01_simultaneous_excluded":)";
    optional(out, r.simultaneous_excluded);
    out << R"(,"d04_ratio_sum":)";
    optional(out, r.d04_ratio_sum);
    out << R"(,"d04_excluded":)";
    optional(out, r.d04_excluded);
    out << R"(,"channels":[)";
    for (std::size_t i = 0; i < tx.size(); ++i) {
        const auto& c = r.channels[i];
        const auto& t = tx[i];
        if (i) out << ',';
        out << '{';
        banner(out);
        out << R"(,"frequency_mhz":)" << t.frequency_mhz
            << R"(,"conducted_peak_dbm":)" << t.conducted_peak_dbm
            << R"(,"tune_up_tolerance_db":)" << *t.tune_up_tolerance_db
            << R"(,"duty_cycle":)" << t.duty_cycle
            << R"(,"separation_mm":)" << *t.separation_mm << R"(,"gain_dbi":)";
        optional(out, t.gain_dbi);
        out << R"(,"nearest_radiator_mm":)";
        optional(out, t.nearest_radiator_mm);
        out << R"(,"reported_sar_w_kg":)";
        optional(out, t.reported_sar_w_kg);
        out << R"(,"peak_mm":)";
        if (t.peak_mm) point(out, *t.peak_mm);
        else out << "null";
        out << R"(,"average_mw":)" << c.average_mw
            << R"(,"d01_threshold_mw":)" << c.d01_threshold_mw
            << R"(,"d01_excluded":)" << c.d01_excluded << R"(,"d04_threshold_mw":)";
        optional(out, c.d04_threshold_mw);
        out << R"(,"d04_ratio":)";
        optional(out, c.d04_ratio);
        out << R"(,"d04_excluded":)";
        optional(out, c.d04_excluded);
        out << R"(,"rss102_threshold_mw":)";
        optional(out, c.rss102_threshold_mw);
        out << R"(,"rss102_ratio":)";
        optional(out, c.rss102_ratio);
        out << R"(,"rss102_excluded":)";
        optional(out, c.rss102_excluded);
        out << R"(,"field_provenance":")" << c.field_provenance << R"(","absorption":)";
        if (c.absorption) write_absorption(out, *c.absorption, *t.field);
        else out << "null";
        out << '}';
    }
    out << "]}";
    return out.str();
}

} // namespace

SarPhantom SarPreScreener::phantom(double mhz, SarLiquid liquid) {
    check_frequency(mhz);
    const Target* hi = common + 1;
    SarPhantom p;
    if (liquid == SarLiquid::legacy_body) {
        require(mhz <= 5800, "Legacy body target ends at 5800 MHz");
        hi = legacy + 1;
        p.source = "FCC KDB 865664 D01 legacy body";
    } else {
        require(liquid == SarLiquid::head || liquid == SarLiquid::body, "Unknown liquid");
        p.source = liquid == SarLiquid::head ? "IEC/IEEE 62209-1528:2020 Table 2 head"
                                            : "IEC/IEEE 62209-1528:2020 Table 2 body";
    }
    while (mhz > hi->mhz) ++hi;
    const Target& lo = hi[-1];
    const double fraction = std::log(mhz / lo.mhz) / std::log(hi->mhz / lo.mhz);
    p.epsilon_r = std::lerp(lo.epsilon, hi->epsilon, fraction);
    p.sigma_s_m = std::lerp(lo.sigma, hi->sigma, fraction);
    return p;
}

SarReport SarPreScreener::screen(std::span<const SarTransmitter> tx, SarExposure exposure) {
    const bool limb = exposure == SarExposure::extremity_10g;
    require(!tx.empty() && (limb || exposure == SarExposure::head_body_1g),
            "Supply a portable transmitter configuration and exposure");
    SarReport r;
    for (const auto& t : tx) {
        auto c = standalone(t, limb);
        if (t.field) {
            c.absorption = integrate(*t.field, t.frequency_mhz, c.average_mw);
            c.field_provenance = "imported_fullwave_e_field";
        }
        r.channels.push_back(c);
    }
    simultaneous(r, tx, limb);
    r.json = serialize(r, tx, limb);
    r.summary = "unvalidated_prescreen_only: true, certification_status: ";
    r.summary += SarNotice::certification_status;
    r.summary += ". ";
    r.summary += SarNotice::disclaimer;
    r.summary += " KDB 447498 D01 standalone screens:";
    for (const auto& c : r.channels)
        r.summary += c.d01_excluded ? " exclusion candidate." : " SAR testing required.";
    if (tx.size() > 1) {
        r.summary += " D01 simultaneous screen";
        if (!r.simultaneous_excluded) r.summary += " lacks standalone evidence.";
        else r.summary += *r.simultaneous_excluded ? " indicates an exclusion candidate."
                                                   : " requires further testing.";
    }
    return r;
}

} // namespace kr
