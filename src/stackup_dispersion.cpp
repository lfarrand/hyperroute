// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/stackup_dispersion.hpp"
#include "kr/multiphysics_materials.hpp"

#include "kr/board_audit.hpp"
#include "rule_json.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <iomanip>
#include <limits>
#include <locale>
#include <numbers>
#include <set>
#include <sstream>
#include <stdexcept>

namespace kr {
namespace {
constexpr double pi = std::numbers::pi;
constexpr double rho = 1.724e-8;  // annealed copper, ohm m at 20 C
constexpr double c = 299792458.0;

void require(bool ok, const std::string& message) {
    if (!ok) throw std::invalid_argument(message);
}

bool positive(double x) { return std::isfinite(x) && x > 0; }
bool nonnegative(double x) { return std::isfinite(x) && x >= 0; }

void check_name(std::string_view s) {
    require(s.find_first_not_of(' ') != s.npos &&
                std::none_of(s.begin(), s.end(), [](unsigned char ch) { return ch < 32; }),
            "empty name or control character");
}

double skin_um(double hz) {
    require(hz >= 1e6 && hz <= 1e11, "frequency outside 1 MHz to 100 GHz");
    return 1e6 * std::sqrt(rho / (4e-7 * pi * pi * hz));
}

// Integral of 1/(1+j f/p) over d(log p). A positive density of Debye poles
// gives a causal response with finite static and optical permittivities.
DielectricSample dispersion(const Laminate& m, double hz) {
    if (m.record) {
        require(hz >= m.min_hz && hz <= m.max_hz, "frequency outside declared laminate range");
        const double dk = m.record->require("Dk", "1", {}, hz);
        const double df = m.record->require("Df", "1", {}, hz);
        require(std::isfinite(dk * df), "invalid dielectric loss");
        return {{dk, -dk * df}};
    }
    require(positive(m.reference_hz) && m.dk >= 1 && nonnegative(m.df),
            "unverified Dk/Df or reference frequency, glass style alone is insufficient");
    require(m.min_hz >= 1e6 && m.max_hz <= 1e11 && m.min_hz <= m.reference_hz &&
                m.reference_hz <= m.max_hz && hz >= m.min_hz && hz <= m.max_hz,
            "frequency outside declared laminate range");
    require(positive(m.pole_low_hz) && m.pole_low_hz < m.pole_high_hz && positive(m.pole_high_hz),
            "invalid Debye pole interval");
    const auto band = [&](double f) {
        return std::log(std::complex<double>(m.pole_high_hz, f) /
                        std::complex<double>(m.pole_low_hz, f));
    };
    const auto ref = band(m.reference_hz);
    const double density = -m.dk * m.df / ref.imag();
    const double optical = m.dk - density * ref.real();
    require(std::isfinite(optical) && optical >= 1 && nonnegative(density),
            "nonphysical high-frequency permittivity");
    return {optical + density * band(hz)};
}

void validate_ply(const MaterialLibrary& lib, const StackupPly& p, bool coating) {
    require(lib.materials.contains(p.material), "unknown material " + p.material);
    require(coating ? p.kind == PlyKind::SolderMask || p.kind == PlyKind::Coverlay
                    : p.kind == PlyKind::Core || p.kind == PlyKind::Prepreg,
            "invalid ply location");
    require(p.count > 0 && p.count <= 1024 && nonnegative(p.tolerance_um) &&
                p.tolerance_um < p.pressed_um && positive(p.pressed_um * p.count),
            "invalid ply count, thickness or tolerance");
}

const StackupRegion& find_region(const StackupModel& model, std::string_view id) {
    const auto it = model.regions.find(id);
    require(it != model.regions.end(), "unknown stackup region");
    return it->second;
}
}  // namespace

void MaterialLibrary::validate() const {
    for (const auto& [id, m] : materials) {
        check_name(id);
        constexpr std::array styles{0, 106, 1080, 2116, 3313, 7628};
        require(std::find(styles.begin(), styles.end(), m.glass_style) != styles.end(),
                "unsupported glass style");
        require(nonnegative(m.resin_percent) && m.resin_percent <= 100 &&
                    nonnegative(m.dk) && nonnegative(m.df), "invalid laminate data");
        require(m.min_hz >= 1e6 && m.min_hz <= m.max_hz && m.max_hz <= 1e11 &&
                    positive(m.pole_low_hz) && positive(m.pole_high_hz) && m.pole_low_hz < m.pole_high_hz,
                "invalid laminate frequency parameters");
        if (m.reference_hz != 0) dispersion(m, m.reference_hz);
    }
}

DielectricSample MaterialLibrary::sample(std::string_view id, double hz) const {
    const auto it = materials.find(id);
    require(it != materials.end(), "unknown laminate");
    return dispersion(it->second, hz);
}

FoilRoughness FoilRoughness::cannonball(double radius) {
    return {FoilFinish::CannonballHuray, 0, radius, 13 * pi / 9};
}

double FoilRoughness::loss_factor(double hz) const {
    const double skin = skin_um(hz);
    require(nonnegative(rms_um) && nonnegative(radius_um) && nonnegative(area_ratio),
            "invalid foil roughness");
    switch (model) {
        case FoilFinish::Smooth: return 1;
        case FoilFinish::HammerstadBekkadal: {
            const double x = rms_um / skin;
            return 1 + 2 / pi * std::atan(1.4 * x * x);
        }
        case FoilFinish::CannonballHuray: {
            require(radius_um > 0 && area_ratio > 0, "missing sphere radius or area ratio");
            const double x = skin / radius_um;
            return 1 + 1.5 * area_ratio / (1 + x + 0.5 * x * x);
        }
    }
    throw std::invalid_argument("unknown roughness model");
}

double StackupRegion::thickness_um() const {
    double total = 0;
    for (const auto& foil : foils) {
        total += foil.thickness_um;
        for (const auto& p : foil.below) total += p.count * p.pressed_um;
    }
    return total;
}

void StackupModel::validate() const {
    library.validate();
    require(!regions.empty(), "missing stackup regions");
    for (const auto& [id, region] : regions) {
        check_name(id);
        require(region.foils.size() >= 2, "need at least two copper foils");
        std::set<std::string> seen;
        for (const auto& foil : region.foils) {
            check_name(foil.layer);
            require(seen.insert(foil.layer).second, "duplicate copper layer");
            require(positive(foil.thickness_um) && nonnegative(foil.weight_oz_ft2), "invalid copper foil");
            foil.top.loss_factor(1e9);
            foil.bottom.loss_factor(1e9);
            require(foil.below.empty() == (&foil == &region.foils.back()), "missing or excess dielectric gap");
            for (const auto& p : foil.below) validate_ply(library, p, false);
        }
        if (region.front) validate_ply(library, *region.front, true);
        if (region.back) validate_ply(library, *region.back, true);
        const double total = region.thickness_um();
        require(positive(total) && (region.board_um == 0 || std::abs(total - region.board_um) <= 0.001),
                "stackup thickness differs from declared board thickness by more than 1 nm");
    }
}

namespace {
// The field normal to stacked sheets sees their series (complex) capacitance.
struct Gap {
    double h = 0;
    DielectricSample dielectric{};
};

Gap gap_sample(const MaterialLibrary& lib, const std::vector<StackupPly>& plies, double hz,
               double dk_delta, int corner) {
    double h = 0;
    std::complex<double> series{};
    for (const auto& p : plies) {
        const auto m = lib.sample(p.material, hz);
        const double dk = m.dk() + dk_delta;
        require(dk >= 1, "Dk corner below unity");
        const double d = p.count * (p.pressed_um + corner * p.tolerance_um);
        h += d;
        series += d / std::complex<double>(dk, -dk * m.df());
    }
    return {h, {h / series}};
}

struct Mode {
    double z, er, df;
    std::string equation;
};

// Finite substrate unbacked coplanar line. K(k)/K'(k) by the AGM.
double elliptic_ratio(double k) {
    require(k > 0 && k < 1, "degenerate coplanar modulus");
    auto agm = [](double b) {
        double a = 1;
        for (int i = 0; i < 12; ++i) {
            const double next = (a + b) / 2;
            b = std::sqrt(a * b);
            a = next;
        }
        return a;
    };
    return agm(k) / agm(std::sqrt(1 - k * k));
}

Mode unbacked(double w, double t, double gap, double spacing, const Gap& substrate) {
    const double h = substrate.h;
    require(positive(gap) && t <= 0.5 * gap && t <= 0.25 * h && w >= 0.05 * h &&
                w <= 10 * h && gap <= 20 * h, "CPW outside conformal mapping bounds");
    const double delta = 1.25 * t / pi * (1 + std::log(4 * pi * w / t));
    require(delta < gap, "coplanar gap smaller than thickness correction");
    const double width = w + delta, slot = gap - delta;
    const bool pair = spacing > 0;
    double air = 0, dielectric = 0;
    if (pair) {
        // Odd symmetry gives an electric wall at the centre of the pair.
        // Map the inner edge, outer edge and adjacent ground to the half plane.
        require(spacing > delta && spacing <= 20 * h, "CPW pair gap outside mapping bounds");
        const double a = (spacing - delta) / 2, b = a + width, d = b + slot;
        auto modulus = [](double x, double y, double z) {
            return std::sqrt((1 - (x / y) * (x / y)) / (1 - (x / z) * (x / z)));
        };
        const double scale = pi / (2 * h);
        air = elliptic_ratio(modulus(a, b, d));
        dielectric = elliptic_ratio(modulus(std::sinh(scale * a), std::sinh(scale * b), std::sinh(scale * d)));
    } else {
        const double span = width + 2 * slot;
        air = elliptic_ratio(width / span);
        dielectric = elliptic_ratio(std::sinh(pi * width / (4 * h)) / std::sinh(pi * span / (4 * h)));
    }
    const double fill = dielectric / (2 * air);
    const double er = 1 + fill * (substrate.dielectric.dk() - 1);
    return {(pair ? 60 : 30) * pi / (air * std::sqrt(er)),
            er, fill * substrate.dielectric.dk() * substrate.dielectric.df() / er,
            pair ? "finite_substrate_cpw_odd" : "finite_substrate_cpw"};
}

// Broadside pair in a homogeneous medium between two planes. Mirror the
// trapezoid at the pair midplane with equal (even) or opposite (odd) charge.
// Collocate the parallel-plane Green function on edge-clustered panels.
struct Panel {
    Vec2 center, half;
};

double potential(Vec2 p, Panel panel, double b, bool self) {
    const double scale = pi / (2 * b);
    if (self) {
        // Panel average of -log(|x|) is 1 - log(half length).
        return (1 + std::log(std::sin(2 * scale * p.y) / (scale * norm(panel.half)))) / (2 * pi);
    }
    const auto kernel = [&](double u) {
        const Vec2 q = panel.center + panel.half * u;
        const double x = std::sinh(scale * (p.x - q.x));
        const double y = std::sin(scale * (p.y - q.y));
        return std::log1p(std::sin(2 * scale * p.y) * std::sin(2 * scale * q.y) / (x * x + y * y));
    };
    // Four-point Gauss-Legendre average.
    return (0.347854845137454 * (kernel(-0.861136311594053) + kernel(0.861136311594053)) +
            0.652145154862546 * (kernel(-0.339981043584856) + kernel(0.339981043584856))) / (8 * pi);
}

double broadside_z(double width, double etch, double t, double h, double gap, double er, bool differential) {
    require(positive(gap) && width <= 20 * std::min(h, gap) && width >= 0.02 * std::max(h, gap) &&
                t <= width && t >= 1e-6 * width, "broadside outside panel aspect ratio bounds");
    const double b = 2 * (h + t) + gap;
    constexpr int n = 48;
    std::array<Panel, n> panels{};
    int index = 0;
    auto edge = [&](Vec2 a, Vec2 end, int count) {
        Vec2 last = a;
        for (int i = 1; i <= count; ++i) {
            const Vec2 point = a + (end - a) * (0.5 - 0.5 * std::cos(pi * i / count));
            panels[index++] = {(last + point) * 0.5, (point - last) * 0.5};
            last = point;
        }
    };
    const double w = width / 2;
    edge({-w + etch, h}, {w - etch, h}, 18);
    edge({w - etch, h}, {w, h + t}, 6);
    edge({w, h + t}, {-w, h + t}, 18);
    edge({-w, h + t}, {-w + etch, h}, 6);
    auto modal_z = [&](double parity) {
        std::array<std::array<double, n + 1>, n> a{};
        for (int i = 0; i < n; ++i) {
            const auto p = panels[i].center;
            for (int j = 0; j < n; ++j) {
                Panel image = panels[j];
                image.center.y = b - image.center.y;
                image.half.y *= -1;
                a[i][j] = potential(p, panels[j], b, i == j) + parity * potential(p, image, b, false);
            }
            a[i][n] = 1;  // unit potential
        }
        for (int k = 0; k < n; ++k) {
            int pivot = k;
            for (int i = k + 1; i < n; ++i)
                if (std::abs(a[i][k]) > std::abs(a[pivot][k])) pivot = i;
            std::swap(a[k], a[pivot]);
            require(std::abs(a[k][k]) > 1e-14, "singular broadside capacitance matrix");
            for (int i = k + 1; i < n; ++i) {
                const double factor = a[i][k] / a[k][k];
                for (int j = k + 1; j <= n; ++j) a[i][j] -= factor * a[k][j];
            }
        }
        double charge = 0;
        for (int i = n - 1; i >= 0; --i) {
            for (int j = i + 1; j < n; ++j) a[i][n] -= a[i][j] * a[j][n];
            a[i][n] /= a[i][i];
            charge += a[i][n];
        }
        return 376.730313668 / (charge * std::sqrt(er));
    };
    const double odd = modal_z(-1);
    return differential ? odd : 0.5 * (odd + modal_z(1));
}

Mode planar_mode(const StackupTrace& trace, const Gap& first, const Gap& second,
                 double t, double width, double spacing, double side_gap) {
    ImpedanceLayerGeometry g;
    g.copper_thickness_um = t;
    g.dielectric_h1_um = first.h;
    g.dielectric_er1 = first.dielectric.dk();
    g.dielectric_h2_um = second.h;
    g.dielectric_er2 = second.dielectric.dk();
    switch (trace.geometry) {
        case LineGeometry::CPW:
            return unbacked(width, t, side_gap, trace.differential ? spacing : 0, first);
        case LineGeometry::CPWG:
            g.topology = ImpedanceTopology::CoplanarWaveguideGround;
            g.coplanar_gap_um = side_gap;
            break;
        case LineGeometry::Microstrip: g.topology = ImpedanceTopology::Microstrip; break;
        case LineGeometry::Stripline:
            require(std::abs(first.h - second.h) < 1e-6 &&
                        std::abs(g.dielectric_er1 - g.dielectric_er2) < 1e-6,
                    "unequal gaps or Dk, use asymmetric stripline");
            g.topology = ImpedanceTopology::SymmetricStripline;
            break;
        case LineGeometry::AsymmetricStripline: g.topology = ImpedanceTopology::AsymmetricStripline; break;
        default: throw std::invalid_argument("unsupported line geometry");
    }
    const auto result = solve_impedance(g, width, trace.differential ? std::optional(spacing) : std::nullopt);
    require(result.ok, result.refusal_reason);
    const double er = result.epsilon_eff;
    // Recover the dielectric participation from effective permittivity.
    const double er1 = g.dielectric_er1, er2 = second.h > 0 ? g.dielectric_er2 : 1;
    const double share = std::abs(er1 - er2) > 1e-9 ? std::clamp((er - er2) / (er1 - er2), 0.0, 1.0)
                                                   : (second.h > 0 ? second.h / (first.h + second.h) : 1);
    const double loss = share * er1 * first.dielectric.df() +
                        (second.h > 0 ? (1 - share) * er2 * second.dielectric.df() : 0);
    return {trace.differential ? result.z_odd_ohm.value() : result.z0_ohm, er, loss / er, result.equation_id};
}
}  // namespace

ImpedanceSynthesizer::ImpedanceSynthesizer(const StackupModel& model) : model_(model) {
    model_.validate();
}

StackupEstimate ImpedanceSynthesizer::solve(const StackupTrace& trace) const {
    return evaluate(trace, 0, 0, 0);
}

StackupEstimate ImpedanceSynthesizer::evaluate(const StackupTrace& q, double copper_delta,
                                               double dk_delta, int corner) const {
    const auto& region = find_region(model_, q.region);
    const auto& foils = region.foils;
    const auto it = std::find_if(foils.begin(), foils.end(), [&](const auto& f) { return f.layer == q.layer; });
    require(it != foils.end() && !it->reference_plane, "missing signal layer");
    const auto i = static_cast<std::size_t>(it - foils.begin());
    const bool outer = i == 0 || i + 1 == foils.size();
    const bool broadside = q.geometry == LineGeometry::Broadside;
    const bool strip = q.geometry == LineGeometry::Stripline || q.geometry == LineGeometry::AsymmetricStripline;
    const bool coplanar = q.geometry == LineGeometry::CPW || q.geometry == LineGeometry::CPWG;
    require(outer != (strip || broadside), "invalid signal layer for geometry");
    require(nonnegative(q.etch_um) && positive(q.width_um) && q.width_um > 2 * q.etch_um, "invalid trapezoid");
    require(!coplanar || positive(q.ground_gap_um), "missing coplanar ground gap");
    require(broadside ? nonnegative(q.spacing_um) : !q.differential || positive(q.spacing_um), "invalid spacing");
    const double t = it->thickness_um + copper_delta;
    require(positive(t), "invalid copper thickness corner");
    const double width = q.width_um - q.etch_um;  // area-equivalent rectangle
    const double spacing = q.spacing_um + q.etch_um;
    auto gap = [&](std::size_t k) {
        return gap_sample(model_.library, foils[k].below, q.frequency_hz, dk_delta, corner);
    };
    const std::size_t above = i == 0 ? 1 : i - 1;
    require(q.geometry == LineGeometry::CPW || foils[above].reference_plane, "missing reference plane");
    const Gap first = gap(std::min(i, above));
    Gap second;
    Mode mode{};
    StackupEstimate out;
    if (broadside) {
        require(i + 2 < foils.size() && !foils[i + 1].reference_plane && foils[i + 2].reference_plane,
                "missing broadside partner or reference plane");
        const Gap middle = gap(i);
        second = gap(i + 1);
        require(it->thickness_um == foils[i + 1].thickness_um && std::abs(first.h - second.h) < 1e-6 &&
                    std::abs(first.dielectric.epsilon - second.dielectric.epsilon) < 1e-8 &&
                    std::abs(first.dielectric.epsilon - middle.dielectric.epsilon) < 1e-8,
                "broadside requires mirrored homogeneous stack");
        const double separation = q.spacing_um > 0 ? q.spacing_um : middle.h;
        mode = {broadside_z(q.width_um, q.etch_um, t, first.h, separation, first.dielectric.dk(), q.differential),
                first.dielectric.dk(), first.dielectric.df(), "broadside_parallel_plane_mom"};
    } else {
        if (strip) {
            require(foils[i + 1].reference_plane, "missing lower reference plane");
            second = gap(i);
        }
        // The nominal symmetric stack can become offset at a press corner.
        auto section = q;
        if (corner != 0 && q.geometry == LineGeometry::Stripline)
            section.geometry = LineGeometry::AsymmetricStripline;
        mode = planar_mode(section, first, second, t, width, spacing, q.ground_gap_um + q.etch_um / 2);
        if (!coplanar) {
            auto& xs = out.pex.emplace();
            xs.topology = strip ? PexLineTopology::Stripline : PexLineTopology::Microstrip;
            xs.h1_um = strip ? second.h : first.h;
            xs.er1 = strip ? second.dielectric.dk() : first.dielectric.dk();
            xs.h2_um = strip ? first.h : 0;
            xs.er2 = strip ? first.dielectric.dk() : 1;
            xs.copper_thickness_um = t;
            xs.df = strip ? mode.df : first.dielectric.df();
            xs.conductors.push_back({0, width});
            if (q.differential) xs.conductors.push_back({width + spacing, width});
        }
    }
    const auto& coating = i == 0 ? region.front : region.back;
    if (outer && coating) {
        const auto mask = gap_sample(model_.library, {*coating}, q.frequency_hz, dk_delta, corner);
        const double er = apply_solder_mask_er_shift(mode.er, first.dielectric.dk(), first.h, mask.h,
                                                     mask.dielectric.dk());
        const double delta = er - mode.er;
        mode.z *= std::sqrt(mode.er / er);
        // The displaced air has unit Dk and no loss.
        const double fill = mask.dielectric.dk() > 1 ? delta / (mask.dielectric.dk() - 1) : 0;
        mode.df = (mode.df * mode.er + fill * mask.dielectric.dk() * mask.dielectric.df()) / er;
        mode.er = er;
        mode.equation += "_coated";
    }

    // First-order series impedance of the two wide faces. Weight by inverse
    // distance to the return planes and use equal shares on exposed traces.
    const double hz = q.frequency_hz;
    const double top = outer ? 0.5 : second.h / (first.h + second.h);
    const auto rough = [&](const StackupFoil& foil, double fraction) {
        return fraction * foil.top.loss_factor(hz) + (1 - fraction) * foil.bottom.loss_factor(hz);
    };
    double factor = rough(*it, top);
    if (broadside) factor = 0.5 * (factor + rough(foils[i + 1], 1 - top));
    const double resistance_dc = rho * 1e12 / (width * t);
    const double resistance_skin = rho * 1e12 / (2 * width * skin_um(hz));
    const double resistance = std::hypot(resistance_dc, factor * resistance_skin);
    // Surface reactance equals the skin resistance in the thick-foil limit.
    // Suppress that asymptote as current becomes uniform through thin foil.
    const double reactance = factor * resistance_skin * std::tanh(t / (2 * skin_um(hz)));
    const double beta = 2 * pi * hz * std::sqrt(mode.er) / c;
    const double neper_db = 20 / std::log(10.0);
    out.equation = mode.equation;
    out.impedance_ohm = mode.z * (q.differential ? 2 : 1);
    out.conductor_db_per_m = neper_db * resistance / (2 * mode.z);
    out.dielectric_db_per_m = neper_db * beta * mode.df / 2;
    const double delay = (beta + reactance / (2 * mode.z)) / (2 * pi * hz);
    out.delay = {q.layer, strip ? "stripline" : broadside ? "broadside" : coplanar ? "coplanar" : "microstrip",
                 mode.er, delay * 1e9, "estimated"};
    require(positive(out.impedance_ohm) && positive(out.delay.ps_per_mm) && positive(out.conductor_db_per_m) &&
                nonnegative(out.dielectric_db_per_m), "nonphysical line estimate");
    return out;
}

StackupTrace ImpedanceSynthesizer::synthesize(StackupTrace trace, SynthesisAxis axis, double target,
                                              double lo, double hi) const {
    require(positive(target) && positive(lo) && positive(hi) && lo < hi, "invalid synthesis bracket");
    auto residual = [&](double x) {
        switch (axis) {
            case SynthesisAxis::Width: trace.width_um = x; break;
            case SynthesisAxis::Spacing:
                require(trace.differential || trace.geometry == LineGeometry::Broadside, "no pair spacing");
                trace.spacing_um = x;
                break;
            case SynthesisAxis::GroundGap:
                require(trace.geometry == LineGeometry::CPWG || trace.geometry == LineGeometry::CPW,
                        "no side ground gap");
                trace.ground_gap_um = x;
                break;
            default: throw std::invalid_argument("unknown synthesis dimension");
        }
        return solve(trace).impedance_ohm - target;
    };
    const double left = residual(lo);
    if (left == 0) return trace;
    const double right = residual(hi);
    if (right == 0) return trace;
    require((left < 0) != (right < 0), "target impedance outside bracket");
    for (int step = 0; step < 60; ++step) {
        const double mid = lo + (hi - lo) / 2;
        const double error = residual(mid);
        if (std::abs(error) <= target * 1e-11) return trace;
        if ((error < 0) == (left < 0)) lo = mid;
        else hi = mid;
    }
    throw std::invalid_argument("no converged impedance solution");
}

StackupBand ImpedanceSynthesizer::sensitivity(const StackupTrace& trace, StackupTolerance tol) const {
    require(nonnegative(tol.width_um) && nonnegative(tol.copper_um) && nonnegative(tol.dk), "invalid tolerance");
    StackupBand band;
    band.nominal = solve(trace);
    band.min_ohm = band.max_ohm = band.nominal.impedance_ohm;
    band.min_db_per_m = band.max_db_per_m = band.nominal.conductor_db_per_m + band.nominal.dielectric_db_per_m;
    for (int bits = 0; bits < 16; ++bits) {
        StackupTrace q = trace;
        q.width_um += (bits & 1) ? tol.width_um : -tol.width_um;
        const auto point = evaluate(q, (bits & 2) ? tol.copper_um : -tol.copper_um,
                                    (bits & 4) ? tol.dk : -tol.dk, (bits & 8) ? 1 : -1);
        const double loss = point.conductor_db_per_m + point.dielectric_db_per_m;
        band.min_ohm = std::min(band.min_ohm, point.impedance_ohm);
        band.max_ohm = std::max(band.max_ohm, point.impedance_ohm);
        band.min_db_per_m = std::min(band.min_db_per_m, loss);
        band.max_db_per_m = std::max(band.max_db_per_m, loss);
    }
    return band;
}

namespace {
using rule_json::Value;
using rule_json::Kind;
using rule_json::fields;
using rule_json::get;
using rule_json::text;

double number(const Value& object, std::string_view key) {
    return get(object, key, Kind::Number).num_val;
}

int integer(const Value& object, std::string_view key) {
    const auto& n = get(object, key, Kind::Number);
    require(n.is_int && n.int_val >= 0 && n.int_val <= 10000, "invalid integer field");
    return static_cast<int>(n.int_val);
}

constexpr std::array<std::string_view, 4> ply_names{"core", "prepreg", "mask", "coverlay"};
constexpr std::array<std::string_view, 3> finish_names{"smooth", "hammerstad_bekkadal", "cannonball_huray"};

template<class Enum, std::size_t N>
Enum read_enum(const std::array<std::string_view, N>& names, std::string_view id) {
    const auto it = std::find(names.begin(), names.end(), id);
    require(it != names.end(), "unknown stackup model or ply kind");
    return static_cast<Enum>(it - names.begin());
}

StackupPly read_ply(const Value& v) {
    fields(v, {"material", "kind", "pressed_um", "tolerance_um", "count"});
    return {text(v, "material"), read_enum<PlyKind>(ply_names, text(v, "kind")), number(v, "pressed_um"),
            number(v, "tolerance_um"), integer(v, "count")};
}

FoilRoughness read_finish(const Value& v) {
    fields(v, {"model", "rms_um", "radius_um", "area_ratio"});
    return {read_enum<FoilFinish>(finish_names, text(v, "model")), number(v, "rms_um"),
            number(v, "radius_um"), number(v, "area_ratio")};
}

void write_ply(std::ostream& out, const StackupPly& p) {
    out << R"({"material":)" << std::quoted(p.material)
        << R"(,"kind":")" << ply_names[static_cast<int>(p.kind)]
        << R"(","pressed_um":)" << p.pressed_um << R"(,"tolerance_um":)" << p.tolerance_um
        << R"(,"count":)" << p.count << '}';
}

void write_finish(std::ostream& out, const FoilRoughness& r) {
    out << R"({"model":")" << finish_names[static_cast<int>(r.model)] << R"(","rms_um":)" << r.rms_um
        << R"(,"radius_um":)" << r.radius_um << R"(,"area_ratio":)" << r.area_ratio << '}';
}

std::ostringstream output_stream() {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(std::numeric_limits<double>::max_digits10) << std::boolalpha;
    return out;
}
}  // namespace

KiCadStackup StackupModel::sample_stackup(const KiCadPcb& board, std::string_view region, double hz) const {
    validate();
    const auto& r = find_region(*this, region);
    const auto names = board.copper_layer_names();
    require(names.size() == r.foils.size(), "board and region have different copper counts");
    KiCadStackup stack;
    stack.has_stackup = true;
    stack.copper_finish = board.stackup.copper_finish;
    stack.dielectric_constraints = board.stackup.dielectric_constraints;
    stack.board_thickness_um = r.thickness_um();
    int index = 0;
    auto coating = [&](const StackupPly& p, bool front) {
        const auto sample = library.sample(p.material, hz);
        stack.solder_masks.push_back({index++, front ? "F.Mask" : "B.Mask",
                                      front ? "Top Solder Mask" : "Bottom Solder Mask", p.material,
                                      p.count * p.pressed_um, sample.dk(), sample.df()});
    };
    if (r.front) coating(*r.front, true);
    for (std::size_t i = 0; i < names.size(); ++i) {
        const auto& f = r.foils[i];
        require(names[i] == f.layer, "board and region have different copper order");
        const auto* layer = board.find_layer(f.layer);
        stack.copper_layers.push_back({layer->id, layer->copper_order, index++, f.layer, "copper", f.thickness_um});
        int sub = 0;
        for (const auto& p : f.below) {
            const auto sample = library.sample(p.material, hz);
            stack.dielectrics.push_back({index, sub++, "dielectric " + std::to_string(i + 1),
                                         std::string(ply_names[static_cast<int>(p.kind)]), p.material,
                                         p.count * p.pressed_um, sample.dk(), sample.df(), names[i], names[i + 1]});
        }
        if (!f.below.empty()) ++index;
    }
    if (r.back) coating(*r.back, false);
    return stack;
}

StackupModel StackupModel::from_json(std::string_view json) {
    const auto root = rule_json::parse(json, {"schema_version", "materials", "regions"});
    StackupModel model;
    for (const auto& [id, v] : get(root, "materials", Kind::Object).obj_val) {
        fields(v, {"glass_style", "resin_percent", "dk", "df", "reference_hz", "min_hz", "max_hz",
                   "pole_low_hz", "pole_high_hz"});
        model.library.materials[id] = {integer(v, "glass_style"), number(v, "resin_percent"),
                                       number(v, "dk"), number(v, "df"), number(v, "reference_hz"),
                                       number(v, "min_hz"), number(v, "max_hz"),
                                       number(v, "pole_low_hz"), number(v, "pole_high_hz")};
    }
    for (const auto& [id, v] : get(root, "regions", Kind::Object).obj_val) {
        fields(v, {"board_um", "front", "back", "foils"});
        auto& r = model.regions[id];
        r.board_um = number(v, "board_um");
        if (v.obj_val.contains("front")) r.front = read_ply(v.obj_val.at("front"));
        if (v.obj_val.contains("back")) r.back = read_ply(v.obj_val.at("back"));
        for (const auto& f : get(v, "foils", Kind::Array).arr_val) {
            fields(f, {"layer", "thickness_um", "weight_oz_ft2", "reference_plane", "top", "bottom", "below"});
            auto& foil = r.foils.emplace_back();
            foil.layer = text(f, "layer");
            foil.thickness_um = number(f, "thickness_um");
            foil.weight_oz_ft2 = number(f, "weight_oz_ft2");
            foil.reference_plane = get(f, "reference_plane", Kind::Bool).bool_val;
            foil.top = read_finish(get(f, "top", Kind::Object));
            foil.bottom = read_finish(get(f, "bottom", Kind::Object));
            for (const auto& p : get(f, "below", Kind::Array).arr_val) foil.below.push_back(read_ply(p));
        }
    }
    model.validate();
    return model;
}

std::string StackupModel::to_json() const {
    validate();
    auto out = output_stream();
    out << R"({"schema_version":1,"materials":{)";
    for (const auto& [id, m] : library.materials) {
        require(!m.record, "Save selected records with materials_json before exporting a scalar stackup");
        if (id != library.materials.begin()->first) out << ',';
        out << std::quoted(id) << R"(:{"glass_style":)" << m.glass_style << R"(,"resin_percent":)" << m.resin_percent
            << R"(,"dk":)" << m.dk << R"(,"df":)" << m.df << R"(,"reference_hz":)" << m.reference_hz
            << R"(,"min_hz":)" << m.min_hz << R"(,"max_hz":)" << m.max_hz
            << R"(,"pole_low_hz":)" << m.pole_low_hz << R"(,"pole_high_hz":)" << m.pole_high_hz << '}';
    }
    out << R"(},"regions":{)";
    for (const auto& [id, r] : regions) {
        if (id != regions.begin()->first) out << ',';
        out << std::quoted(id) << R"(:{"board_um":)" << r.board_um;
        if (r.front) {
            out << R"(,"front":)";
            write_ply(out, *r.front);
        }
        if (r.back) {
            out << R"(,"back":)";
            write_ply(out, *r.back);
        }
        out << R"(,"foils":[)";
        for (const auto& f : r.foils) {
            if (&f != &r.foils.front()) out << ',';
            out << R"({"layer":)" << std::quoted(f.layer) << R"(,"thickness_um":)" << f.thickness_um
                << R"(,"weight_oz_ft2":)" << f.weight_oz_ft2 << R"(,"reference_plane":)" << f.reference_plane
                << R"(,"top":)";
            write_finish(out, f.top);
            out << R"(,"bottom":)";
            write_finish(out, f.bottom);
            out << R"(,"below":[)";
            for (const auto& p : f.below) {
                if (&p != &f.below.front()) out << ',';
                write_ply(out, p);
            }
            out << "]}";
        }
        out << "]}";
    }
    out << "}}";
    return out.str();
}

namespace {
// Preserve native scalar values as unverified data. Different plies may use
// the same material label for different resin loadings.
StackupModel native_projection(const KiCadStackup& stack) {
    require(stack.has_stackup, "board has no physical stackup");
    StackupModel result;
    auto& region = result.regions["board"];
    region.board_um = stack.board_thickness_um.value_or(0);
    auto ply = [&](const auto& layer, PlyKind kind) {
        const std::string name = layer.material.empty() ? layer.name : layer.material;
        std::string id = name;
        const double dk = layer.epsilon_r.value_or(0), df = layer.loss_tangent.value_or(0);
        for (int k = 2; result.library.materials.contains(id); ++k) {
            const auto& previous = result.library.materials.at(id);
            if (previous.dk == dk && previous.df == df) break;
            id = name + "#" + std::to_string(k);
        }
        result.library.materials[id] = {0, 0, dk, df};
        return StackupPly{id, kind, layer.thickness_um.value_or(0)};
    };
    std::size_t plies = 0;
    for (const auto& copper : stack.copper_layers) {
        auto& foil = region.foils.emplace_back();
        foil.layer = copper.canonical_name;
        foil.thickness_um = copper.thickness_um.value_or(0);
        for (const auto& d : stack.dielectrics) {
            if (d.upper_copper_layer != foil.layer) continue;
            foil.below.push_back(ply(d, d.type == "prepreg" ? PlyKind::Prepreg : PlyKind::Core));
            ++plies;
        }
    }
    require(plies == stack.dielectrics.size(), "dielectric outside copper stack");
    for (const auto& mask : stack.solder_masks) {
        require(mask.name == "F.Mask" || mask.name == "B.Mask", "unknown coating face");
        auto& face = mask.name == "F.Mask" ? region.front : region.back;
        require(!face, "duplicate coating");
        face = ply(mask, PlyKind::SolderMask);
    }
    result.validate();
    return result;
}
}  // namespace

std::string StackupModel::to_kicad_pcb(std::string_view id) const {
    const auto manifest = to_json();
    const auto& r = find_region(*this, id);
    const auto n = r.foils.size();
    require(n % 2 == 0 && n <= 32, "native board requires an even copper count up to 32");
    auto out = output_stream();
    // Board properties disappear on a native save. Reserve two numbered
    // comments on this new, stackup-only board so the manifest survives.
    out << "(kicad_pcb (version 20260206) (generator \"hyperroute\")\n  (general (thickness "
        << r.thickness_um() / 1000 << "))\n  (title_block (comment 8 "
        << quote_kicad_string("kr.stackup.region:" + std::string(id)) << ")\n    (comment 9 "
        << quote_kicad_string("kr.stackup.json:" + manifest) << "))\n  (layers";
    for (std::size_t i = 0; i < n; ++i) {
        const bool last = i + 1 == n;
        const std::string name = i == 0 ? "F.Cu" : last ? "B.Cu" : "In" + std::to_string(i) + ".Cu";
        require(r.foils[i].layer == name, "native board needs canonical copper layer names");
        out << " (" << (i == 0 ? 0 : last ? 2 : 2 * i + 2) << " " << quote_kicad_string(name) << " signal)";
    }
    out << " (1 \"F.Mask\" user) (3 \"B.Mask\" user))\n  (setup (stackup\n";
    auto dielectric = [&](const StackupPly& p) {
        const auto& m = library.materials.at(p.material);
        out << " (material " << quote_kicad_string(p.material) << ") (thickness "
            << p.pressed_um * p.count / 1000 << ")";
        if (m.dk > 0) out << " (epsilon_r " << m.dk << ") (loss_tangent " << m.df << ")";
    };
    if (r.front) {
        out << "    (layer \"F.Mask\" (type \"Top Solder Mask\")";
        dielectric(*r.front);
        out << ")\n";
    }
    for (std::size_t i = 0; i < n; ++i) {
        const auto& foil = r.foils[i];
        out << "    (layer " << quote_kicad_string(foil.layer) << " (type \"copper\") (thickness "
            << foil.thickness_um / 1000 << "))\n";
        if (foil.below.empty()) continue;
        out << "    (layer \"dielectric " << i + 1 << "\" (type \""
            << ply_names[static_cast<int>(foil.below.front().kind)] << "\")";
        for (const auto& p : foil.below) {
            if (&p != &foil.below.front()) out << " addsublayer";
            dielectric(p);
        }
        out << ")\n";
    }
    if (r.back) {
        out << "    (layer \"B.Mask\" (type \"Bottom Solder Mask\")";
        dielectric(*r.back);
        out << ")\n";
    }
    out << "  ))\n)\n";
    return out.str();
}

StackupModel StackupModel::from_kicad_pcb(std::string_view input) {
    const auto pcb = read_kicad_pcb(input, UnknownBoardToken::Preserve);
    auto physical = native_projection(pcb.stackup);
    std::optional<std::string> manifest, region;
    if (const auto* title = pcb.root.find("title_block")) {
        for (const auto* comment : title->find_all("comment")) {
            const std::string_view value = comment->atom_at(2);
            auto read = [&](std::string_view prefix, std::optional<std::string>& slot) {
                if (!value.starts_with(prefix)) return;
                require(!slot, "duplicate stackup metadata");
                slot = value.substr(prefix.size());
            };
            read("kr.stackup.json:", manifest);
            read("kr.stackup.region:", region);
        }
    }
    if (!manifest && !region) return physical;
    require(manifest && region, "incomplete stackup metadata");
    auto result = from_json(*manifest);
    const auto expected = read_kicad_pcb(result.to_kicad_pcb(*region));
    require(native_projection(expected.stackup).to_json() == physical.to_json(),
            "embedded manifest conflicts with native stackup");
    return result;
}

}  // namespace kr

namespace kr {

ProfileGeometry solve_routing_profile(const RoutingProfile& p) {
    check_name(p.name);
    check_name(p.net_class);
    require(p.geometry == LineGeometry::Microstrip || p.geometry == LineGeometry::Stripline ||
            p.geometry == LineGeometry::AsymmetricStripline, "unsupported routed cross section");
    require(positive(p.grid_um) && nonnegative(p.tolerance_ohm) && nonnegative(p.weave_bound_ps_per_mm) &&
            positive(p.z0_ohm) && positive(p.zdiff_ohm), "incomplete routing profile");
    const ImpedanceSynthesizer solver(p.stack);
    StackupTrace trace{p.region, p.layer, p.geometry, p.frequency_hz, 0, p.etch_um};
    auto round_grid = [&](double x, double lo, double hi) {
        const double value = std::round(x / p.grid_um) * p.grid_um;
        require(positive(value) && value >= lo && value <= hi && valid_length_um(value) &&
                std::abs(value * 1000 - std::round(value * 1000)) < 1e-6, "off process or board grid");
        return std::round(value * 1000) / 1000;
    };
    if (p.min_width_um == p.max_width_um) trace.width_um = p.min_width_um;
    else trace = solver.synthesize(trace, SynthesisAxis::Width, p.z0_ohm, p.min_width_um, p.max_width_um);
    trace.width_um = round_grid(trace.width_um, p.min_width_um, p.max_width_um);
    const auto single = solver.solve(trace);
    require(std::abs(single.impedance_ohm - p.z0_ohm) <= p.tolerance_ohm, "rounded width misses Z0");
    trace.differential = true;
    if (p.min_gap_um == p.max_gap_um) trace.spacing_um = p.min_gap_um;
    else trace = solver.synthesize(trace, SynthesisAxis::Spacing, p.zdiff_ohm, p.min_gap_um, p.max_gap_um);
    trace.spacing_um = round_grid(trace.spacing_um, p.min_gap_um, p.max_gap_um);
    const auto pair = solver.solve(trace);
    require(std::abs(pair.impedance_ohm - p.zdiff_ohm) <= p.tolerance_ohm, "rounded gap misses Zdiff");
    return {trace.width_um, trace.spacing_um, single, pair, p.weave_bound_ps_per_mm};
}

std::string RoutingProfile::to_json() const {
    auto o = output_stream();
    o << R"({"schema_version":1,"name":)" << std::quoted(name) << R"(,"class":)" << std::quoted(net_class)
      << R"(,"region":)" << std::quoted(region) << R"(,"layer":)" << std::quoted(layer)
      << R"(,"geometry":)" << static_cast<int>(geometry) << R"(,"frequency_hz":)" << frequency_hz
      << R"(,"etch_um":)" << etch_um << R"(,"z0_ohm":)" << z0_ohm << R"(,"zdiff_ohm":)" << zdiff_ohm
      << R"(,"tolerance_ohm":)" << tolerance_ohm << R"(,"grid_um":)" << grid_um
      << R"(,"min_width_um":)" << min_width_um << R"(,"max_width_um":)" << max_width_um
      << R"(,"min_gap_um":)" << min_gap_um << R"(,"max_gap_um":)" << max_gap_um
      << R"(,"weave_bound_ps_per_mm":)" << weave_bound_ps_per_mm << R"(,"stack":)" << std::quoted(stack.to_json()) << '}';
    return o.str();
}

RoutingProfile RoutingProfile::from_json(std::string_view json) {
    const auto root = rule_json::parse(json, {"schema_version", "name", "class", "region", "layer", "geometry",
        "frequency_hz", "etch_um", "z0_ohm", "zdiff_ohm", "tolerance_ohm", "grid_um", "min_width_um",
        "max_width_um", "min_gap_um", "max_gap_um", "weave_bound_ps_per_mm", "stack"});
    return {text(root, "name"), text(root, "class"), text(root, "region"), text(root, "layer"),
            static_cast<LineGeometry>(integer(root, "geometry")), number(root, "frequency_hz"), number(root, "etch_um"),
            number(root, "z0_ohm"), number(root, "zdiff_ohm"), number(root, "tolerance_ohm"), number(root, "grid_um"),
            number(root, "min_width_um"), number(root, "max_width_um"), number(root, "min_gap_um"),
            number(root, "max_gap_um"), number(root, "weave_bound_ps_per_mm"), StackupModel::from_json(text(root, "stack"))};
}

}  // namespace kr
