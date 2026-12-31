// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/dynamic_phase_hud.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <stdexcept>

namespace kr {
namespace {
void check(double x) {
    if (!std::isfinite(x) || x < 0) throw std::invalid_argument("invalid timing input");
}
int layer_index(const StackupDelayModel& model, std::string_view layer) {
    int i = model.layer_index(layer);
    if (i < 0) throw std::invalid_argument("unknown timing layer");
    return i;
}
PhaseTravel difference(PhaseTravel p, PhaseTravel n) {
    return {p.um - n.um, p.ps - n.ps};
}
struct Knot {
    long double x;
    PhaseTravel before, after;
};

// Queries on each side of the window are monotone. Interpolate only through
// continuous copper, never across a package or component delay jump.
Knot sample(const std::vector<Knot>& knots, std::size_t& i, long double x, long double shift) {
    while (i + 1 < knots.size() && knots[i + 1].x - shift <= x)
        ++i;
    const auto& a = knots[i];
    if (a.x - shift == x || i + 1 == knots.size()) return a;
    const auto& b = knots[i + 1];
    double f = static_cast<double>((x - (a.x - shift)) / (b.x - a.x));
    PhaseTravel v{std::lerp(a.after.um, b.before.um, f), std::lerp(a.after.ps, b.before.ps, f)};
    return {x, v, v};
}
TimingMeter meter(double used, double limit) {
    check(limit);
    return {used, limit,
            used > limit                      ? TimingColor::Red
            : used > 0 && used >= 0.8 * limit ? TimingColor::Yellow
                                              : TimingColor::Green};
}
TimingMeter worst(PhaseTravel used, PhaseTravel limit) {
    auto length = meter(std::abs(used.um), limit.um);
    length.unit = TimingUnit::Micrometres;
    auto delay = meter(std::abs(used.ps), limit.ps);
    if (length.color != delay.color) return length.color > delay.color ? length : delay;
    if (delay.limit == 0) return delay.used > 0 ? delay : length;
    if (length.limit == 0) return length.used > 0 ? length : delay;
    return length.used / length.limit > delay.used / delay.limit ? length : delay;
}
} // namespace

PhaseTravel phase_trace(const StackupDelayModel& model, std::string_view layer, double width, exact::Point a,
                        exact::Point b, std::optional<exact::Point> mid) {
    check(width);
    if (!width || a == b) throw std::invalid_argument("degenerate trace");
    long double x = static_cast<long double>(b.x) - a.x, y = static_cast<long double>(b.y) - a.y;
    long double length = std::hypot(x, y);
    if (mid) {
        if (!exact::orientation(a, *mid, b)) throw std::invalid_argument("degenerate arc");
        long double u = static_cast<long double>(mid->x) - a.x, v = static_cast<long double>(mid->y) - a.y;
        // Twice the inscribed angle subtending the arc through the middle point.
        long double cross = std::abs(u * y - v * x);
        long double angle = std::atan2(cross, u * (x - u) + v * (y - v));
        length *= std::hypot(u, v) * std::hypot(x - u, y - v) * angle / cross;
    }
    double um = static_cast<double>(length / 1000);
    double ps = um * model.track_ps_per_um(layer_index(model, layer), width);
    check(ps);
    return {um, ps};
}

PhaseTravel phase_via(const StackupDelayModel& model, std::string_view from, std::string_view to) {
    if (layer_index(model, from) == layer_index(model, to)) throw std::invalid_argument("empty via");
    auto [um, ps] = model.via_span_len_um_and_delay_ps(from, to);
    if (model.calibration) {
        for (const auto& v : model.calibration->vias)
            if ((v.from_layer == from && v.to_layer == to) || (v.from_layer == to && v.to_layer == from)) {
                ps = v.delay_ps;
                break;
            }
    }
    check(um);
    check(ps);
    return {um, ps};
}
PhaseTravel phase_lump(double package, double passive) {
    check(package);
    check(passive);
    check(package + passive);
    return {0, package + passive};
}

PhaseReport rolling_phase(std::span<const PhaseStep> route, double window) {
    check(window);
    if (window == 0) throw std::invalid_argument("zero phase window");
    PhaseReport out;
    std::vector<Knot> knots;
    knots.reserve(route.size() + 1);
    knots.push_back({0, {}, {}});
    for (const auto& [p, n, progress] : route) {
        for (double v : {p.um, p.ps, n.um, n.ps})
            check(v);
        double dx = progress.value_or((p.um + n.um) / 2);
        check(dx);
        if (dx == 0 && (p.um || n.um)) throw std::invalid_argument("zero copper advance");
        out.p.um += p.um;
        out.n.um += n.um;
        out.p.ps += p.ps;
        out.n.ps += n.ps;
        out.skew.um += p.um - n.um;
        out.skew.ps += p.ps - n.ps;
        auto station = knots.back().x + dx;
        if (dx == 0)
            knots.back().after = out.skew;
        else
            knots.push_back({station, out.skew, out.skew});
    }
    out.span_um = static_cast<double>(knots.back().x);
    for (double v : {out.p.um, out.n.um, out.p.ps, out.n.ps, out.span_um})
        check(v);
    long double w = std::min<long double>(window, knots.back().x);
    out.window_um = static_cast<double>(w);
    long double last = knots.back().x - w;
    auto observe = [&](double x, PhaseTravel delta) {
        if (std::abs(delta.um) > std::abs(out.length.signed_value)) out.length = {delta.um, x};
        if (std::abs(delta.ps) > std::abs(out.delay.signed_value)) out.delay = {delta.ps, x};
    };
    // D(x+w)-D(x) is affine until either edge hits a knot. Merge both
    // breakpoint streams in O(n), checking both one-sided limits at ties.
    std::size_t left = 0, right = 0, i = 0, j = 0;
    for (long double x = 0;;) {
        auto a = sample(knots, left, x, 0);
        auto b = sample(knots, right, x, w);
        if (x > 0) observe(static_cast<double>(x), difference(b.before, a.before));
        if (x == 0) observe(static_cast<double>(x), b.after);
        if (x > 0 || x < last) observe(static_cast<double>(x), difference(b.after, a.after));
        if (x == last) break;
        while (i < knots.size() && knots[i].x <= x)
            ++i;
        while (j < knots.size() && knots[j].x - w <= x)
            ++j;
        x = std::min({last, knots[i].x, knots[j].x - w});
    }
    return out;
}

TimingHud timing_hud(std::span<const PhaseStep> route, const TimingLimits& limits, double reference) {
    check(reference);
    check(limits.target_ps);
    auto phase = rolling_phase(route, limits.window_um);
    auto error = [&](double target) {
        return std::max(std::abs(phase.p.ps - target), std::abs(phase.n.ps - target));
    };
    return {phase, meter(error(limits.target_ps), limits.tolerance_ps),
            meter(error(reference), limits.relative_ps), worst(phase.skew, limits.static_limit),
            worst({phase.length.signed_value, phase.delay.signed_value}, limits.dynamic_limit)};
}
bool TimingHud::passes() const {
    return std::max({delay.color, relative.color, static_phase.color, dynamic_phase.color}) !=
           TimingColor::Red;
}
std::uint64_t TimingHud::hash() const {
    std::uint64_t h = 14695981039346656037ULL;
    auto mix = [&](double v) { h = (h ^ std::bit_cast<std::uint64_t>(v)) * 1099511628211ULL; };
    for (double v : {phase.p.um, phase.p.ps, phase.n.um, phase.n.ps, phase.skew.um, phase.skew.ps,
                     phase.length.signed_value, phase.length.start_um, phase.delay.signed_value,
                     phase.delay.start_um, phase.span_um, phase.window_um})
        mix(v);
    for (auto m : {delay, relative, static_phase, dynamic_phase}) {
        mix(m.used);
        mix(m.limit);
        mix(static_cast<double>(m.color));
        mix(static_cast<double>(m.unit));
    }
    return h;
}
} // namespace kr
