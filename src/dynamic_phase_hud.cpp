// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/dynamic_phase_hud.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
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
void sweep(const std::vector<Knot>& knots, double window, PhaseReport& out, DynamicPhase* details) {
    long double w = std::min<long double>(window, knots.back().x);
    out.window_um = static_cast<double>(w);
    if (details) {
        details->worst_time.end_um = out.window_um;
        details->worst_length.end_um = out.window_um;
    }
    long double last = knots.back().x - w;
    auto observe = [&](double x, PhaseTravel delta, int side) {
        auto save = [&](PhaseWindow& hit) {
            hit.start_um = x;
            hit.end_um = x + out.window_um;
            hit.delta_ps = delta.ps;
            hit.delta_um = delta.um;
            hit.side = side;
        };
        if ((details && x == 0 && side == 0) || std::abs(delta.um) > std::abs(out.length.signed_value)) {
            out.length = {delta.um, x};
            if (details) save(details->worst_length);
        }
        if ((details && x == 0 && side == 0) || std::abs(delta.ps) > std::abs(out.delay.signed_value)) {
            out.delay = {delta.ps, x};
            if (details) save(details->worst_time);
        }
    };
    // D(x+w)-D(x) is affine until either edge hits a knot. Merge both
    // breakpoint streams in O(n), checking both one-sided limits at ties.
    std::size_t left = 0, right = 0, i = 0, j = 0;
    for (long double x = 0;;) {
        auto a = sample(knots, left, x, 0);
        auto b = sample(knots, right, x, w);
        const auto before = difference(b.before, a.before);
        const auto after = difference(b.after, a.after);
        if (x > 0 && (before.um != after.um || before.ps != after.ps))
            observe(static_cast<double>(x), before, -1);
        if (x == 0) observe(static_cast<double>(x), b.after, 0);
        if (x > 0 || x < last) observe(static_cast<double>(x), after, x == 0 ? 1 : 0);
        if (x == last) break;
        while (i < knots.size() && knots[i].x <= x)
            ++i;
        while (j < knots.size() && knots[j].x - w <= x)
            ++j;
        x = std::min({last, knots[i].x, knots[j].x - w});
    }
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
    const auto index = layer_index(model, layer);
    if (model.gaps.empty() && (!model.calibration ||
        std::ranges::none_of(model.calibration->layers, [&](const auto& c) {
            return c.layer == layer && c.ps_per_mm > 0;
        }))) throw std::invalid_argument("Missing layer velocity.");
    double ps = um * model.track_ps_per_um(index, width);
    check(ps);
    return {um, ps};
}

PhaseTravel phase_via(const StackupDelayModel& model, std::string_view from, std::string_view to) {
    if (layer_index(model, from) == layer_index(model, to)) throw std::invalid_argument("empty via");
    auto [um, ps] = model.via_span_len_um_and_delay_ps(from, to);
    if (model.gaps.empty()) ps = -1;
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
    sweep(knots, window, out, nullptr);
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
    return std::max({delay.color, relative.color, static_phase.color, dynamic_phase.color}) <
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

DynamicPhase check_dynamic_phase(std::span<const PhaseStation> path, const PhaseLimits& limits) {
    DynamicPhase result;
    if (path.size() < 2 || !std::isfinite(limits.window_um) || limits.window_um <= 0) {
        result.reason = "Supply a complete pair and a positive window length.";
        return result;
    }
    PhaseReport report;
    std::vector<Knot> knots;
    knots.reserve(path.size());
    auto advance = [](const PhaseLeg& leg, const PhaseLeg* prev, PhaseTravel& total) {
        const double um = leg.copper_um - (prev ? prev->copper_um : 0);
        const double ps = leg.copper_ps - (prev ? prev->copper_ps : 0);
        total.um += um;
        total.ps += ps;
        return !leg.layer.empty() && std::isfinite(leg.position_um.x) && std::isfinite(leg.position_um.y) &&
               um >= 0 && ps >= 0 && (um == 0) == (ps == 0) && leg.step_um >= 0 && leg.step_ps >= 0;
    };
    const PhaseStation* prev = nullptr;
    for (const auto& s : path) {
        if (!advance(s.p, prev ? &prev->p : nullptr, report.p) ||
            !advance(s.n, prev ? &prev->n : nullptr, report.n) ||
            (prev ? s.distance_um() <= prev->distance_um() : s.distance_um() != 0)) {
            result.reason = "Check the path order, layer velocity and point delays.";
            return result;
        }
        const auto before = difference(report.p, report.n);
        report.p.ps += s.p.step_ps;
        report.p.um += s.p.step_um;
        report.n.ps += s.n.step_ps;
        report.n.um += s.n.step_um;
        if (!std::isfinite(report.p.ps + report.n.ps + report.p.um + report.n.um)) {
            result.reason = "The total is outside the measurement range.";
            return result;
        }
        knots.push_back({s.distance_um(), before, difference(report.p, report.n)});
        prev = &s;
    }
    result.delay_p_ps = report.p.ps;
    result.delay_n_ps = report.n.ps;
    result.static_um = report.p.um - report.n.um;
    sweep(knots, limits.window_um, report, &result);
    auto locate = [&](double x, int side, Vec2& p, Vec2& n, std::string& lp, std::string& ln) {
        auto a = std::upper_bound(path.begin(), path.end(), x,
            [](double d, const PhaseStation& s) { return d < s.distance_um(); }) - 1;
        if (side < 0 && a != path.begin() && a->distance_um() == x) --a;
        lp = a->p.layer;
        ln = a->n.layer;
        p = a->p.position_um;
        n = a->n.position_um;
        if (a + 1 != path.end()) {
            const auto& b = *(a + 1);
            const double f = (x - a->distance_um()) / (b.distance_um() - a->distance_um());
            p = p + (b.p.entry_um.value_or(b.p.position_um) - p) * f;
            n = n + (b.n.entry_um.value_or(b.n.position_um) - n) * f;
        }
    };
    for (auto* w : {&result.worst_time, &result.worst_length}) {
        locate(w->start_um, w->side, w->start_p, w->start_n, w->start_layer_p, w->start_layer_n);
        locate(w->end_um, w->side, w->end_p, w->end_n, w->end_layer_p, w->end_layer_n);
    }
    auto valid = [](std::optional<double> v) { return !v || (*v >= 0 && std::isfinite(*v)); };
    if ((!limits.tolerance_ps && !limits.tolerance_um) || !valid(limits.tolerance_ps) || !valid(limits.tolerance_um)) {
        result.reason = "Supply a valid phase tolerance.";
    } else {
        const bool fail = (limits.tolerance_ps && std::abs(result.worst_time.delta_ps) > *limits.tolerance_ps) ||
                          (limits.tolerance_um && std::abs(result.worst_length.delta_um) > *limits.tolerance_um);
        result.status = fail ? CheckStatus::Fail : CheckStatus::Pass;
    }
    return result;
}

DynamicPhase inspect_xsignal_phase(const KiCadPcb& pcb, const XSignalSpec& p, const XSignalSpec& n,
                                  const PhaseLimits& limits) {
    XSignalAuditOptions audit;
    audit.read_board_properties = false;
    const auto signals = audit_xsignals(pcb, {p, n}, {}, audit);
    DynamicPhase missing;
    missing.reason = "Check the two paths and the declared package and series delays.";
    auto valid = [](const XSignalMeasurement& m, const XSignalSpec& spec) {
        return m.connected && !m.ambiguous_branch && !m.polarity_swapped &&
               m.net_names.size() == m.series_components.size() + 1 &&
               (!spec.require_declared_delays || m.delays_declared) &&
               m.start_package.source != "invalid" && m.end_package.source != "invalid" &&
               std::ranges::all_of(m.series_components, &XSignalSeriesBreakdown::delay_declared);
    };
    if (signals.xsignals.size() != 2) return missing;
    const auto& a = signals.xsignals[signals.xsignals.front().name == p.name ? 0 : 1];
    const auto& b = signals.xsignals[signals.xsignals.front().name == n.name ? 0 : 1];
    if (p.name == n.name || !valid(a, p) || !valid(b, n) || a.net_names.size() != b.net_names.size())
        return missing;

    DiffPairInspectOptions options;
    options.dynamic_phase = limits;
    // The sweep uses the exact stations. Omit intermediate display samples.
    options.sample_step_um = std::numeric_limits<double>::max();
    std::vector<PhaseStation> path;
    for (std::size_t i = 0; i < a.net_names.size(); ++i) {
        DiffPairIntent intent;
        intent.net_p = a.net_names[i];
        intent.net_n = b.net_names[i];
        if (!resolve_pair_endpoints(pcb, intent)) return missing;
        auto orient = [&](const XSignalMeasurement& m, auto& src, auto& dst) {
            const auto pin = i ? m.series_components[i - 1].ref + "-" + m.series_components[i - 1].out_pin
                               : m.start_pin;
            const auto& ref = src->footprint_ref;
            if (pin != ref + "-" + src->pad_number && pin != ref + ":" + src->pad_number &&
                pin != ref + "." + src->pad_number) std::swap(src, dst);
            if (i) {
                src->package_length_um = 0;
                src->package_delay_ps = 0;
            } else if (m.start_package.declared()) src->package_delay_ps = m.start_package.ps;
            if (i < m.series_components.size()) {
                dst->package_length_um = 0;
                dst->package_delay_ps = m.series_components[i].propagation_delay_ps;
            } else if (m.end_package.declared()) dst->package_delay_ps = m.end_package.ps;
        };
        orient(a, intent.source_p, intent.load_p);
        orient(b, intent.source_n, intent.load_n);
        auto hop = inspect_diff_pair(pcb, intent, nullptr, options);
        if (hop.phase_path.empty()) return *hop.dynamic_phase;
        if (path.empty()) {
            path = std::move(hop.phase_path);
            continue;
        }
        const auto offset = path.back();
        path.pop_back();
        auto join = [](PhaseLeg& leg, const PhaseLeg& base, bool first) {
            if (first) {
                leg.entry_um = base.position_um;
                leg.step_ps += base.step_ps;
                leg.step_um += base.step_um;
            }
            leg.copper_um += base.copper_um;
            leg.copper_ps += base.copper_ps;
        };
        for (auto& station : hop.phase_path) {
            join(station.p, offset.p, &station == &hop.phase_path.front());
            join(station.n, offset.n, &station == &hop.phase_path.front());
            path.push_back(std::move(station));
        }
    }
    return check_dynamic_phase(path, limits);
}

RouteTimingHud route_timing_hud(const DynamicPhase& phase, const RouteTimingLimits& limits) {
    RouteTimingHud hud;
    hud.phase = phase;
    if (phase.worst_time.end_um == 0) return hud;
    auto read = [](double value, std::optional<double> limit) {
        if (limit && std::isfinite(*limit) && *limit >= 0) return meter(std::abs(value), *limit);
        return TimingMeter{std::abs(value), 0, TimingColor::Unavailable};
    };
    auto skew = [&](double ps, double um, std::optional<double> time, std::optional<double> length) {
        if (time && length) {
            if (*time < 0 || *length < 0 || !std::isfinite(*time + *length)) return read(ps, {});
            return worst({um, ps}, {*length, *time});
        }
        if (!length) return read(ps, time);
        auto value = read(um, length);
        value.unit = TimingUnit::Micrometres;
        return value;
    };
    const double p = phase.delay_p_ps, n = phase.delay_n_ps;
    hud.delay = read(std::max(p, n), limits.max_ps);
    if (limits.target_ps) {
        const double target = *limits.target_ps;
        hud.relative = read(std::max(std::abs(p - target), std::abs(n - target)), limits.relative_ps);
    }
    hud.static_phase = skew(p - n, phase.static_um, limits.static_ps, limits.static_um);
    hud.dynamic_phase = skew(phase.worst_time.delta_ps, phase.worst_length.delta_um,
                             limits.dynamic.tolerance_ps, limits.dynamic.tolerance_um);
    return hud;
}
} // namespace kr
