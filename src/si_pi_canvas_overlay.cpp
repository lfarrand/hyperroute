// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/si_pi_canvas_overlay.hpp"
#include "kr/kicad_pcb.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace kr::si_canvas {
namespace {
Vec2 um(const TdrPoint& p) { return {1000 * p.x_mm, 1000 * p.y_mm}; }

Point nm(Vec2 p) {
    return {std::llround(1000 * p.x), std::llround(1000 * p.y), 0};
}

// Cut at every edge before testing support. KiCad can join the rings of a
// filled polygon by a doubled edge. Even-odd containment preserves those holes.
void cut(Vec2 a, Vec2 d, const std::vector<Vec2>& ring, std::vector<double>& cuts) {
    if (ring.empty()) return;
    auto p = ring.back();
    for (auto q : ring) {
        const auto e = q - p;
        const double det = cross(d, e);
        if (det != 0) {
            const double u = cross(p - a, d) / det, t = cross(p - a, e) / det;
            if (u >= 0 && u <= 1 && t > 0 && t < 1) cuts.push_back(t);
        }
        p = q;
    }
}

void plane_gaps(Span& span, const KiCadPcb& pcb, const TdrTrace& trace,
                const std::string& plane, const std::string& net) {
    const Vec2 a = um(trace.from), d = um(trace.to) - a;
    std::vector<double> cuts{0, 1};
    std::vector<const KiCadZone*> zones;
    for (const auto& z : pcb.zones) {
        if (z.is_keepout || z.net_name != net || !z.on_layer(plane)) continue;
        zones.push_back(&z);
        cut(a, d, z.outline_um, cuts);
        for (const auto& hole : z.cutouts_um) cut(a, d, hole, cuts);
        for (const auto& f : z.filled_polygons)
            if (f.layer == plane && !f.is_island) cut(a, d, f.pts_um, cuts);
    }
    auto covered = [&](Vec2 p) {
        for (const auto* z : zones) {
            if (!z->contains(p)) continue;
            for (const auto& f : z->filled_polygons)
                if (f.layer == plane && !f.is_island && point_in_polygon(p, f.pts_um)) return true;
        }
        return false;
    };
    std::sort(cuts.begin(), cuts.end());
    double start = 0;
    for (std::size_t i = 1; i < cuts.size(); ++i) {
        if (cuts[i] == cuts[i - 1]) continue;
        const bool solid = covered(a + d * ((cuts[i - 1] + cuts[i]) / 2));
        const double end = solid ? cuts[i - 1] : cuts[i];
        if ((solid || end == 1) && end > start) {
            // Screening proxy for return detour: half the unsupported distance.
            span.gaps.push_back({start, end, span.height_um + (end - start) * norm(d) / 2});
        }
        if (solid) start = cuts[i];
    }
}

Span victim(const KiCadPcb& pcb, const TdrTrace& t, const Excitation& settings) {
    const auto& stack = pcb.stackup;
    const auto& layer = t.from.layer;
    const auto* foil = stack.find_copper(layer);
    if (!foil || !foil->thickness_um || settings.reference_net.empty())
        throw std::invalid_argument("Check the signal foil and the return net.");
    const auto [above, below] = stack.adjacent_copper_layers(layer);
    Span span{nm(um(t.from)), nm(um(t.to))};
    span.width_um = t.width_um;
    span.copper_um = *foil->thickness_um;
    span.current_a = settings.current_a;
    span.gap_um = t.pair_gap_um > 0 ? t.pair_gap_um : settings.pair_gap_um;
    span.stripline = !above.empty() && !below.empty();
    double h = 0, dielectric = 0;
    for (const auto& ref : {above, below}) {
        if (ref.empty()) continue;
        const auto plies = stack.dielectrics_between(layer, ref);
        if (plies.empty()) throw std::invalid_argument("No dielectric between signal and reference.");
        for (const auto* ply : plies) {
            const auto thickness = ply->thickness_um.value_or(0);
            if (thickness <= 0 || !ply->epsilon_r) throw std::invalid_argument("Check the dielectric data.");
            h += thickness;
            dielectric += thickness * *ply->epsilon_r;
        }
    }
    if (!(h > 0)) throw std::invalid_argument("No reference spacing.");
    span.height_um = span.stripline ? h / 2 : h;
    span.er = dielectric / h;
    for (const auto& ref : {above, below})
        if (!ref.empty()) plane_gaps(span, pcb, t, ref, settings.reference_net);
    if (t.slot) {
        const auto [lo, hi] = *t.slot;
        span.gaps.push_back({lo, hi, span.height_um + (hi - lo) * norm(um(t.to) - um(t.from)) / 2});
    }
    return span;
}

std::string_view unit(Field field) {
    switch (field) {
    case Field::Z0Deviation:
    case Field::ZdiffDeviation: return "ohm";
    case Field::NextDb:
    case Field::FextDb: return "dB";
    case Field::ReturnPath: return "ratio";
    default: return "mV";
    }
}
} // namespace

bool Overlay::refresh(Revision stamp, const KiCadPcb& pcb, const TdrInspector& view,
                      const Excitation& settings, unsigned threads) {
    if (revision_ == stamp) return false;
    *this = {}; // Even a rejected revision must retire the old geometry.
    Overlay next;
    next.traces_ = view.traces;
    Options options;
    if (view.differential) options.target_diff_ohm = view.reference_ohm;
    else options.target_ohm = view.reference_ohm;
    double drop = 0;
    for (std::size_t i = 0; i < view.traces.size(); ++i) {
        const auto& t = view.traces[i];
        if (!(t.begin_ps >= 0 && t.end_ps > t.begin_ps && std::isfinite(t.end_ps)) ||
            (i && t.begin_ps < view.traces[i - 1].end_ps))
            throw std::invalid_argument("Invalid route timing.");
        auto span = victim(pcb, t, settings);
        std::vector<Aggressor> sources;
        for (const auto& s : pcb.segments) {
            if (s.layer != t.from.layer || s.uuid == t.from.object_uuid ||
                std::find(view.signal_nets.begin(), view.signal_nets.end(), s.net_name) != view.signal_nets.end())
                continue;
            const auto d = um(t.to) - um(t.from);
            const auto run_axis = s.end_um - s.start_um;
            if (std::abs(cross(d, run_axis)) > 1e-12 * norm(d) * norm(run_axis)) continue;
            const auto u = dot(d, s.start_um - um(t.from)), v = dot(d, s.end_um - um(t.from));
            if (std::max(u, v) <= 0 || std::min(u, v) >= dot(d, d)) continue;
            Span run{nm(s.start_um), nm(s.end_um)};
            run.width_um = s.width_um;
            sources.push_back({run, view.profile.rise_10_90_ps, settings.swing_mv});
        }
        Heatmap map({span}, {}, sources, options, threads);
        const auto& pieces = map.segments();
        auto attribute = [&](const Vertex& v) {
            const double f = v.cursor.mm / pieces.back().end.cursor.mm;
            auto values = v.values;
            values.drop_mv += drop;
            return Attribute{um(t.from) + (um(t.to) - um(t.from)) * f,
                             std::lerp(t.begin_ps, t.end_ps, f), values, {}};
        };
        for (const auto& s : pieces)
            next.strokes_.push_back({attribute(s.begin), attribute(s.end), i});
        drop = next.strokes_.back().end.values.drop_mv;
    }
    if (next.strokes_.empty()) throw std::invalid_argument("No routed TDR traces.");
    next.recolor(Field::Z0Deviation, Palette::Viridis);
    next.revision_ = stamp;
    *this = std::move(next);
    return true;
}

void Overlay::recolor(Field field, Palette palette) {
    double lo = strokes_.at(0).begin.values.get(field), hi = lo;
    for (const auto& s : strokes_) {
        lo = std::min({lo, s.begin.values.get(field), s.end.values.get(field)});
        hi = std::max({hi, s.begin.values.get(field), s.end.values.get(field)});
    }
    auto color = [&](double value) {
        return ramp_color(palette, hi == lo ? .5 : (value - lo) / (hi - lo));
    };
    legend_ = {field, palette, unit(field), {}};
    for (std::size_t i = 0; i < legend_.ticks.size(); ++i) {
        double value = std::lerp(lo, hi, i / 4.);
        legend_.ticks[i] = {value, color(value)};
    }
    for (auto& s : strokes_)
        for (auto* v : {&s.begin, &s.end}) {
            const auto rgb = color(v->values.get(field));
            v->rgba = {rgb[0], rgb[1], rgb[2], 255};
        }
}

Probe Overlay::probe(std::size_t i, double f, double time) const {
    const auto& s = strokes_[i];
    const Vec2 p = s.begin.um + (s.end.um - s.begin.um) * f;
    auto point = traces_[s.trace].from;
    point.x_mm = p.x / 1000;
    point.y_mm = p.y / 1000;
    Em3dCutout region;
    const double x = std::round(p.x * 1000) / 1000, y = std::round(p.y * 1000) / 1000;
    region.box_um = Box{x - 1000, y - 1000, x + 1000, y + 1000};
    return {i, std::move(point), time, std::move(region)};
}

Probe Overlay::pick(std::size_t i, Vec2 um) const {
    const auto& s = strokes_.at(i);
    const auto d = s.end.um - s.begin.um;
    const auto f = std::clamp(dot(um - s.begin.um, d) / dot(d, d), 0., 1.);
    double time = std::lerp(s.begin.echo_ps, s.end.echo_ps, f);
    // At a shared endpoint, time alone must identify the selected side.
    // Move by one representable instant only when the other side owns the tie.
    if (time == s.begin.echo_ps && i && strokes_[i - 1].end.echo_ps == time && strokes_[i - 1].gap())
        time = std::nextafter(time, s.end.echo_ps);
    if (time == s.end.echo_ps && !s.gap() && i + 1 < strokes_.size() && strokes_[i + 1].begin.echo_ps == time)
        time = std::nextafter(time, s.begin.echo_ps);
    return probe(i, f, time);
}

std::optional<Probe> Overlay::at_echo(double time) const {
    auto it = std::lower_bound(strokes_.begin(), strokes_.end(), time,
                               [](const Stroke& s, double t) { return s.end.echo_ps < t; });
    if (it == strokes_.end() || !(time >= it->begin.echo_ps)) return {};
    if (it->end.echo_ps == time && it + 1 != strokes_.end() && (it + 1)->begin.echo_ps == time &&
        !it->gap()) ++it;
    const double f = (time - it->begin.echo_ps) / (it->end.echo_ps - it->begin.echo_ps);
    return probe(static_cast<std::size_t>(it - strokes_.begin()), f, time);
}
} // namespace kr::si_canvas
