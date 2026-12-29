// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/fiber_weave.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numbers>
#include <stdexcept>
#include <utility>

#include "kr/pex_extract.hpp"

namespace kr {

WeaveFabric nominal_weave(GlassStyle style, double warp_width_um, double weft_width_um) {
    auto fabric = [&](double ends, double picks) {
        return WeaveFabric{style, {25400.0 / ends, warp_width_um}, {25400.0 / picks, weft_width_um}};
    };
    switch (style) {
        case GlassStyle::S106:  return fabric(56, 56);
        case GlassStyle::S1080: return fabric(60, 48);
        case GlassStyle::S2116: return fabric(60, 58);
        case GlassStyle::S3313: return fabric(61, 62);
        case GlassStyle::S7628: return fabric(44, 33);
    }
    throw std::invalid_argument("Unknown weave style");
}

namespace {

constexpr double light_um_per_ps = 299.792458;

bool positive(double v) { return std::isfinite(v) && v > 0.0; }
bool nonnegative(double v) { return std::isfinite(v) && v >= 0.0; }
bool finite_point(Vec2 v) { return std::isfinite(v.x) && std::isfinite(v.y); }

bool valid_yarn(WeaveYarn yarn) {
    return positive(yarn.pitch_um) && positive(yarn.width_um) && yarn.width_um <= yarn.pitch_um;
}

Vec2 local(Vec2 p, const WeavePly& ply) {
    const Vec2 result = rotate(p - ply.origin_um, -ply.warp_angle_deg);
    if (!finite_point(result)) throw std::invalid_argument("Non-finite weave coordinate");
    return result;
}

// Each yarn occupies [0,width) modulo pitch, including for negative coordinates.
bool in_yarn(double u, WeaveYarn yarn) {
    double r = std::fmod(u, yarn.pitch_um);
    if (r < 0.0) r += yarn.pitch_um;
    return r < yarn.width_um;
}

double mix(double resin, double glass, int yarns) {
    return resin + (glass - resin) * (0.5 * yarns);
}

struct Span {
    double end;  // Fraction along the segment.
    int yarn;
};

// Split at both sides of each bundle. The X and Y partitions can each be
// reused across every phase of the other axis. No spatial sampling step.
std::vector<Span> partition(double a, double b, WeaveYarn yarn) {
    if (yarn.width_um == yarn.pitch_um) return {{1.0, 1}};
    const double d = b - a;
    if (d == 0.0) return {{1.0, in_yarn(a, yarn)}};
    const double periods = std::abs(d) / yarn.pitch_um;
    if (!(periods <= 1e6)) throw std::invalid_argument("Too many yarn crossings on one span");
    std::vector<Span> spans;
    double start = 0.0;
    auto append = [&](double end) {
        if (end > start) {
            spans.push_back({end, in_yarn(a + d * (0.5 * (start + end)), yarn)});
            start = end;
        }
    };
    // Index relative to the starting period, avoiding a loop whose induction
    // variable stalls when a large absolute coordinate rounds back to itself.
    const double base = std::floor(a / yarn.pitch_um) * yarn.pitch_um;
    const int count = static_cast<int>(periods) + 1;
    for (int i = 0; i <= count; ++i) {
        const double edge = base + (d > 0.0 ? i : -i) * yarn.pitch_um;
        const double lo = (edge - a) / d, hi = (edge + yarn.width_um - a) / d;
        append(std::min(1.0, std::min(lo, hi)));
        append(std::min(1.0, std::max(lo, hi)));
    }
    append(1.0);
    return spans;
}

// A uniform sweep alone can miss an entire narrow window on an aligned
// pair. Also sample inside every interval where the two yarn states are
// fixed. Keep these extra probes out of the uniformly weighted quantile.
std::vector<double> offsets(int count, WeaveYarn yarn, const WeavePair& pair,
                            const WeavePly& ply, double Vec2::*axis) {
    std::vector<double> samples;
    for (int i = 0; i < count; ++i) samples.push_back((i + 0.5) / count * yarn.pitch_um);
    std::vector<double> cuts{0.0, yarn.pitch_um};
    for (const auto* path : {&pair.p, &pair.n}) {
        if (path->empty()) return samples;
        const double start = local(path->front(), ply).*axis;
        for (Vec2 point : *path)
            if (std::abs(local(point, ply).*axis - start) > kZeroGap) return samples;
        for (double edge : {0.0, yarn.width_um}) {
            double phase = std::fmod(edge - start, yarn.pitch_um);
            if (phase < 0.0) phase += yarn.pitch_um;
            cuts.push_back(phase);
        }
    }
    std::sort(cuts.begin(), cuts.end());
    for (std::size_t i = 1; i < cuts.size(); ++i)
        if (cuts[i] - cuts[i - 1] > kZeroGap)
            samples.push_back(0.5 * (cuts[i - 1] + cuts[i]));
    return samples;
}

struct DelayModel {
    std::array<double, 3> ps_per_um{};
    std::optional<WeaveImpedance> impedance;
};

DelayModel delay_model(const WeavePly& ply, const WeaveSweep& sweep) {
    DelayModel model;
    for (int k = 0; k <= 2; ++k) {
        double er = mix(ply.dk_resin, ply.dk_glass, k);
        if (sweep.stack) {
            const auto& s = *sweep.stack;
            if (!positive(s.trace_width_um) || !positive(s.spacing_um) || s.spacing_um <= s.trace_width_um ||
                !positive(s.copper_um) || !positive(s.lower_plane_um) ||
                (s.upper_plane_um && !positive(*s.upper_plane_um)))
                throw std::invalid_argument("Invalid weave stack geometry");
            PexLineCrossSection xs;
            xs.topology = s.upper_plane_um ? PexLineTopology::Stripline : PexLineTopology::Microstrip;
            xs.h1_um = s.lower_plane_um;
            xs.h2_um = s.upper_plane_um.value_or(0.0);
            xs.copper_thickness_um = s.copper_um;
            xs.conductors = {{0.0, s.trace_width_um}, {s.spacing_um, s.trace_width_um}};
            xs.er1 = xs.er2 = er;
            xs.df = mix(ply.df_resin, ply.df_glass, k);
            const auto line = solve_pex_line_2d_mom(xs, sweep.frequency_hz);
            if (!line.valid || !positive(line.z_diff_ohm) || !positive(line.er_eff.front()))
                throw std::runtime_error("Weave cross-section solve failed: " + line.error);
            er = line.er_eff.front();
            const double z = line.z_diff_ohm;
            if (!model.impedance) model.impedance = WeaveImpedance{z, z};
            model.impedance->min_ohm = std::min(model.impedance->min_ohm, z);
            model.impedance->max_ohm = std::max(model.impedance->max_ohm, z);
        }
        model.ps_per_um[k] = std::sqrt(er) / light_um_per_ps;
    }
    return model;
}

struct Leg {
    double length = 0.0;
    Vec2 projected;
    std::vector<double> delay;
};

Leg integrate(const std::vector<Vec2>& path, const WeavePly& ply, const DelayModel& model,
              const std::vector<double>& xs, const std::vector<double>& ys) {
    if (path.size() < 2) throw std::invalid_argument("A weave leg needs at least two points");
    Leg leg;
    leg.delay.resize(xs.size() * ys.size());
    Vec2 a = local(path.front(), ply);
    for (std::size_t i = 1; i < path.size(); ++i) {
        const Vec2 b = local(path[i], ply);
        const double length = norm(path[i] - path[i - 1]);
        leg.length += length;
        leg.projected.x += std::abs(b.x - a.x);
        leg.projected.y += std::abs(b.y - a.y);
        if (ply.fabric && length > 0.0) {
            const auto& f = *ply.fabric;
            std::vector<std::vector<Span>> columns;
            for (double dx : xs)
                columns.push_back(partition(a.x + dx, b.x + dx, f.weft));
            std::size_t index = 0;
            for (double dy : ys) {
                const auto row = partition(a.y + dy, b.y + dy, f.warp);
                for (const auto& column : columns) {
                    auto col = column.begin();
                    auto r = row.begin();
                    double start = 0.0, delay = 0.0;
                    while (start < 1.0) {
                        const double end = std::min(col->end, r->end);
                        delay += (end - start) * model.ps_per_um[col->yarn + r->yarn];
                        if (col->end == end) ++col;
                        if (r->end == end) ++r;
                        start = end;
                    }
                    leg.delay[index++] += length * delay;
                }
            }
        }
        a = b;
    }
    if (!positive(leg.length)) throw std::invalid_argument("Invalid weave leg length");
    return leg;
}

}  // namespace

FiberWeaveAnalyzer::FiberWeaveAnalyzer(WeavePly ply) : ply_(std::move(ply)) {
    if (!positive(ply_.dk_glass) || !positive(ply_.dk_resin) || !nonnegative(ply_.dk_uncertainty) ||
        std::min(ply_.dk_glass, ply_.dk_resin) - ply_.dk_uncertainty < 1.0 ||
        !nonnegative(ply_.df_glass) || !nonnegative(ply_.df_resin) ||
        !finite_point(ply_.origin_um) || !std::isfinite(ply_.warp_angle_deg) ||
        (ply_.fabric && (!valid_yarn(ply_.fabric->warp) || !valid_yarn(ply_.fabric->weft))))
        throw std::invalid_argument("Invalid weave material, alignment or bundle dimensions");
}

std::optional<double> FiberWeaveAnalyzer::dk_at(Vec2 board_um, Vec2 phase_um) const {
    if (!ply_.fabric) return std::nullopt;
    const Vec2 p = local(board_um, ply_) + phase_um;
    if (!finite_point(p)) throw std::invalid_argument("Invalid weave phase");
    const auto& f = *ply_.fabric;
    return mix(ply_.dk_resin, ply_.dk_glass, in_yarn(p.x, f.weft) + in_yarn(p.y, f.warp));
}

WeaveReport FiberWeaveAnalyzer::analyze(const WeavePair& pair, const WeaveSweep& sweep) const {
    const int count = sweep.phases_per_axis;
    if (count < 2 || count > 256 || !positive(sweep.frequency_hz))
        throw std::invalid_argument("Expected 2..256 phases per axis and positive frequency");
    const auto model = ply_.fabric ? delay_model(ply_, sweep) : DelayModel{};
    std::vector<double> xs, ys;
    if (ply_.fabric) {
        xs = offsets(count, ply_.fabric->weft, pair, ply_, &Vec2::x);
        ys = offsets(count, ply_.fabric->warp, pair, ply_, &Vec2::y);
    }
    const auto p = integrate(pair.p, ply_, model, xs, ys);
    const auto n = integrate(pair.n, ply_, model, xs, ys);
    const double low = sweep.stack && !sweep.stack->upper_plane_um ? 1.0 :
                       std::min(ply_.dk_glass, ply_.dk_resin) - ply_.dk_uncertainty;
    const double high = std::max(ply_.dk_glass, ply_.dk_resin) + ply_.dk_uncertainty;
    const double bound = (std::max(p.length, n.length) * std::sqrt(high) -
                          std::min(p.length, n.length) * std::sqrt(low)) / light_um_per_ps;
    WeaveReport report{p.length, n.length, p.length - n.length, p.projected, n.projected, bound, {}};
    if (!ply_.fabric) return report;

    WeaveEstimate estimate{};
    estimate.differential = model.impedance;
    estimate.min_skew_ps = estimate.max_skew_ps = p.delay.front() - n.delay.front();
    std::vector<double> magnitudes;
    const auto uniform = static_cast<std::size_t>(count);
    for (std::size_t i = 0; i < p.delay.size(); ++i) {
        const auto x = i % xs.size(), y = i / xs.size();
        const double skew = p.delay[i] - n.delay[i];
        if (x < uniform && y < uniform) magnitudes.push_back(std::abs(skew));
        estimate.min_skew_ps = std::min(estimate.min_skew_ps, skew);
        estimate.max_skew_ps = std::max(estimate.max_skew_ps, skew);
        if (i == 0 || std::abs(skew) > estimate.worst_skew_ps) {
            estimate.worst_skew_ps = std::abs(skew);
            estimate.worst_phase_um = {xs[x], ys[y]};
        }
        // |(exp(-j*w*tp) - exp(-j*w*tn))/2| for two matched lossless legs.
        const double scd = std::abs(std::sin(std::numbers::pi * sweep.frequency_hz * 1e-12 * skew));
        estimate.max_scd21 = std::max(estimate.max_scd21, scd);
    }
    std::sort(magnitudes.begin(), magnitudes.end());
    estimate.p95_skew_ps = magnitudes[(95 * magnitudes.size() - 1) / 100];
    report.estimate = estimate;
    return report;
}

std::vector<WeaveReport> FiberWeaveAnalyzer::panel_sweep(const WeavePair& pair,
        const std::vector<double>& angles_deg, const WeaveSweep& sweep) const {
    std::vector<WeaveReport> reports;
    for (double angle : angles_deg) {
        auto ply = ply_;
        ply.warp_angle_deg -= angle;
        reports.push_back(FiberWeaveAnalyzer(ply).analyze(pair, sweep));
    }
    return reports;
}

namespace {

bool valid_obstacle(const Shape& shape) {
    if (shape.kind == Shape::Kind::Polygon) {
        if (shape.pts.size() < 3 || !std::all_of(shape.pts.begin(), shape.pts.end(), finite_point))
            return false;
    } else if (!finite_point(shape.a) || !finite_point(shape.b) || !nonnegative(shape.r)) {
        return false;
    }
    return std::all_of(shape.holes.begin(), shape.holes.end(), valid_obstacle);
}

WeavePair zigzag(const WeavePair& runs, Vec2 unit, int cycles, double quarter, double amplitude) {
    const Vec2 normal{-unit.y, unit.x};
    WeavePair pair{{runs.p.front()}, {runs.n.front()}};
    for (int i = 0; i < 2 * cycles; ++i) {
        const Vec2 step = unit * ((2 * i + 1) * quarter) + normal * (i % 2 == 0 ? amplitude : -amplitude);
        pair.p.push_back(runs.p.front() + step);
        pair.n.push_back(runs.n.front() + step);
    }
    pair.p.push_back(runs.p.back());
    pair.n.push_back(runs.n.back());
    return pair;
}

std::optional<double> checked_gap(const WeavePair& pair, const std::vector<Shape>& obstacles,
                                  const WeaveZigzag& options) {
    // Static copper gets the router's 10 um margin, new tracks 1 um.
    const double limit = options.trace_width_um * 0.5 + options.clearance_um + 10.0;
    double gap = std::numeric_limits<double>::infinity();
    for (std::size_t i = 1; i < pair.p.size(); ++i) {
        for (const auto& shape : obstacles) {
            if (segment_closer_than(pair.p[i - 1], pair.p[i], shape, limit) ||
                segment_closer_than(pair.n[i - 1], pair.n[i], shape, limit)) return std::nullopt;
        }
        for (std::size_t j = 1; j < pair.n.size(); ++j) {
            const double distance = dist_segment_segment(pair.p[i - 1], pair.p[i], pair.n[j - 1], pair.n[j]);
            gap = std::min(gap, distance - options.trace_width_um);
            if (gap < options.min_gap_um + 1.0) return std::nullopt;
        }
    }
    return gap;
}

}  // namespace

WeavePreview WeaveMitigator::preview(const FiberWeaveAnalyzer& analyzer, const WeavePair& runs,
        const std::vector<Shape>& obstacles, const WeaveZigzag& options, const WeaveSweep& sweep) {
    if (!positive(options.trace_width_um) || !nonnegative(options.min_gap_um) ||
        !nonnegative(options.clearance_um) || !positive(options.pitch_um) ||
        !positive(options.angle_deg) || options.angle_deg >= 90.0 ||
        !positive(options.min_amplitude_um) || !positive(options.max_amplitude_um) ||
        options.min_amplitude_um > options.max_amplitude_um ||
        (options.skew_limit_ps && !nonnegative(*options.skew_limit_ps)) ||
        (options.allowed_impedance && (!positive(options.allowed_impedance->min_ohm) ||
         !positive(options.allowed_impedance->max_ohm) ||
         options.allowed_impedance->max_ohm < options.allowed_impedance->min_ohm)) ||
        !std::all_of(obstacles.begin(), obstacles.end(), valid_obstacle))
        throw std::invalid_argument("Invalid weave corridor, budget or obstacle");

    WeavePreview result{};
    result.before = analyzer.analyze(runs, sweep);
    if (!result.before.estimate) {
        result.refusal = "Bundle dimensions unavailable";
        return result;
    }
    const Vec2 unit = (runs.p.back() - runs.p.front()) * (1.0 / result.before.length_p_um);
    const Vec2 offset = runs.n.front() - runs.p.front();
    if (runs.p.size() != 2 || runs.n.size() != 2 || std::abs(dot(unit, offset)) > kZeroGap ||
        norm(runs.n.back() - runs.p.back() - offset) > kZeroGap) {
        result.refusal = "Expected parallel straight runs with aligned ends";
        return result;
    }
    if (sweep.stack && (std::abs(sweep.stack->trace_width_um - options.trace_width_um) > kZeroGap ||
                        std::abs(sweep.stack->spacing_um - norm(offset)) > kZeroGap))
        throw std::invalid_argument("Weave stack does not match the supplied runs");
    if (options.allowed_impedance && !sweep.stack) {
        result.refusal = "Impedance budget requires a cross-section";
        return result;
    }

    const double periods = std::max(1.0, std::round(result.before.length_p_um / options.pitch_um));
    if (periods > 1024) throw std::invalid_argument("Too many zig-zag cycles");
    const double quarter = result.before.length_p_um / (4.0 * periods);
    const double peak = quarter * std::tan(options.angle_deg * std::numbers::pi / 180.0);
    double amplitude = std::min(peak, options.max_amplitude_um);
    result.refusal = "Deflection falls below the minimum amplitude";
    while (amplitude >= options.min_amplitude_um) {
        auto pair = zigzag(runs, unit, static_cast<int>(periods), quarter, amplitude);
        const auto gap = checked_gap(pair, obstacles, options);
        result.refusal = "Obstacle clearance or pair gap";
        if (gap) {
            auto candidate_sweep = sweep;
            if (candidate_sweep.stack) candidate_sweep.stack->spacing_um = *gap + options.trace_width_um;
            auto after = analyzer.analyze(pair, candidate_sweep);
            auto& estimate = *after.estimate;
            // Include both the closest parallel sections and the original spacing at the ends.
            if (estimate.differential) {
                const auto& original = *result.before.estimate->differential;
                auto& z = *estimate.differential;
                z.min_ohm = std::min(z.min_ohm, original.min_ohm);
                z.max_ohm = std::max(z.max_ohm, original.max_ohm);
            }
            if (options.allowed_impedance &&
                (estimate.differential->min_ohm < options.allowed_impedance->min_ohm ||
                 estimate.differential->max_ohm > options.allowed_impedance->max_ohm)) {
                result.refusal = "Differential impedance outside budget";
            } else if (std::abs(after.length_delta_um) > kZeroGap ||
                       (options.skew_limit_ps && estimate.worst_skew_ps > *options.skew_limit_ps) ||
                       estimate.worst_skew_ps + 1e-9 >= result.before.estimate->worst_skew_ps) {
                result.refusal = "Length, skew budget or worst-case improvement check failed";
            } else {
                result.candidate = std::move(pair);
                result.after = after;
                result.amplitude_um = amplitude;
                result.min_gap_um = *gap;
                result.refusal.clear();
                return result;
            }
        }
        if (amplitude == options.min_amplitude_um) break;
        amplitude = std::max(options.min_amplitude_um, 0.5 * amplitude);
    }
    return result;
}

}  // namespace kr
