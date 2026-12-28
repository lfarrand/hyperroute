// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/layer_impedance_preview.hpp"

#include "kr/board_audit.hpp"

#include <algorithm>
#include <cmath>

namespace kr::impedance {
namespace {

bool nonnegative(double x) { return std::isfinite(x) && x >= 0; }
bool positive(double x) { return std::isfinite(x) && x > 0; }
bool finite_point(Vec2 p) { return std::isfinite(p.x) && std::isfinite(p.y); }

// Require one filled conductor across the entire swept trace (or pair envelope).
// An outline, a floating island or two samples on opposite sides of a slot cannot prove this.
bool covers(const KiCadFilledPolygon& fill, Vec2 a, Vec2 b, double radius) {
    const auto& ring = fill.pts_um;
    if (ring.size() < 3 || !std::ranges::all_of(ring, finite_point) ||
        !point_in_polygon(a, ring)) return false;
    Vec2 last = ring.back();
    for (Vec2 p : ring) {
        if (!(dist_segment_segment(a, b, last, p) > radius)) return false;
        last = p;
    }
    return true;
}

Status reference(const KiCadPcb& pcb, const ImpedanceLayerGeometry& geometry,
                 const std::string& net, Vec2 a, Vec2 b, double radius) {
    for (const auto& layer : geometry.reference_layers) {
        const auto* copper = pcb.stackup.find_copper(layer);
        if (!copper || !positive(copper->thickness_um.value_or(0)) || layer == geometry.signal_layer)
            return Status::MissingReference;
        bool found = false;
        bool continuous = false;
        for (const auto& zone : pcb.zones) {
            if (zone.is_keepout || zone.net_name != net || !zone.on_layer(layer)) continue;
            for (const auto& fill : zone.filled_polygons) {
                if (fill.layer != layer || fill.net_name != net || fill.is_island) continue;
                found = true;
                if (covers(fill, a, b, radius)) {
                    continuous = true;
                    break;
                }
            }
            if (continuous) break;
        }
        if (!found) return Status::MissingReference;
        if (!continuous) return Status::PlaneGap;
    }
    return Status::Pass;
}

bool valid_selection(const Context& c, const Selection& s, const Layer& layer) {
    const auto& t = layer.target;
    if (s.class_name.empty() || s.nets.empty() || !positive(t.ohms) || !nonnegative(t.tolerance) ||
        !positive(layer.step_um) || !finite_point(layer.start_um) || !finite_point(layer.end_um) ||
        (t.gap_um && (s.nets.size() != 2 || !positive(*t.gap_um)))) return false;
    for (const auto& net : s.nets) {
        const auto it = c.classes.find(net);
        if (net.empty() || it == c.classes.end() || it->second.name != s.class_name ||
            !it->second.confirmed || !std::holds_alternative<electrical::Signal>(it->second.values) ||
            c.dru.net_index(net) < 0) return false;
    }
    return true;
}

bool legal(const Context& c, const Selection& s, const Layer& layer, const Reading& r,
           Vec2 a, Vec2 b, const std::string& existing_net) {
    const auto fab = c.dru.active_fab_floor();
    const auto& safety = c.safety;
    const auto& board = c.project.board_rules;
    if (!c.dru.ok() || !nonnegative(safety.min_width_um) || !nonnegative(safety.min_clearance_um) ||
        safety.min_current_a != 0 || !positive(safety.max_rise_c) ||
        !nonnegative(board.min_track_width_um.value_or(0)) || !nonnegative(board.min_clearance_um.value_or(0)) ||
        !nonnegative(fab.min_track_width_um) || !nonnegative(fab.min_clearance_um) ||
        r.width_um < std::max({safety.min_width_um, fab.min_track_width_um,
                               board.min_track_width_um.value_or(0)})) return false;

    const int li = c.dru.layer_index(layer.name);
    const double floor = std::max({safety.min_clearance_um, fab.min_clearance_um,
                                   board.min_clearance_um.value_or(0)});
    Vec2 offset{};
    if (r.gap_um && norm(b - a) > 0)
        offset = Vec2{a.y - b.y, b.x - a.x} * ((r.width_um + *r.gap_um) / (2 * norm(b - a)));
    for (const auto& net : s.nets) {
        if (!existing_net.empty() && existing_net != net) continue;
        const int ni = c.dru.net_index(net);
        // The preview does not fix polarity. Either net can occupy either side.
        auto legal_width = [&](Vec2 shift) {
            const auto width = c.dru.query_track_width(
                {ni, li, DruItemType::Track, {}, std::pair{a + shift, b + shift}});
            return !width.conflict && r.width_um >= width.min_um.value_or(0) &&
                   (!width.max_um || r.width_um <= *width.max_um);
        };
        if (!legal_width(offset) || (r.gap_um && !legal_width(offset * -1))) return false;
        const auto clearance = c.classes.at(net).clearance_um;
        if (clearance && (!nonnegative(*clearance) || *clearance < floor)) return false;
        if (r.gap_um && *r.gap_um < clearance.value_or(floor)) return false;
    }
    if (!r.gap_um) return true;

    // Include both legs' layer-specific gap constraints and custom DRU minima.
    DiffPairIntent intent;
    intent.net_p = *s.nets.begin();
    intent.net_n = *s.nets.rbegin();
    intent.preferred_width_um = r.width_um;
    intent.preferred_gap_um = r.gap_um;
    intent.strict_preference = true;
    const auto pair = resolve_diff_pair_rules(c.pcb, intent, c.project, layer.name);
    return pair.ok && r.width_um >= pair.effective_width_um &&
           *r.gap_um >= std::max({pair.effective_gap_um, pair.effective_clearance_um,
                                 c.dru.pair_clearance_upper_bound_um(c.dru.net_index(intent.net_p),
                                                                     c.dru.net_index(intent.net_n))});
}

struct Check {
    const Context& c;
    const Selection& selection;
    const Layer& layer;
    ImpedanceLayerGeometry geometry;
    double tolerance_ohm;

    Reading measure(double width, std::optional<double> gap, Vec2 a, Vec2 b,
                    const std::string& existing_net = {}) const {
        Reading r{Status::Unsolvable, width, gap, {}};
        if (!positive(width) || (gap && !positive(*gap)) || !finite_point(a) || !finite_point(b)) return r;
        const double radius = gap ? width + *gap / 2 : width / 2;
        r.status = reference(c.pcb, geometry, layer.reference_net, a, b, radius);
        if (r.status != Status::Pass) return r;
        const auto solved = solve_impedance(geometry, width, gap);
        r.ohms = gap ? solved.z_diff_ohm : std::optional<double>{solved.z0_ohm};
        if (!solved.ok || !positive(r.ohms.value_or(0))) {
            r.status = Status::Unsolvable;
            r.ohms.reset();
        } else if (!legal(c, selection, layer, r, a, b, existing_net)) {
            r.status = Status::RuleConflict;
        } else if (std::abs(*r.ohms - layer.target.ohms) > tolerance_ohm) {
            r.status = Status::OutsideTolerance;
        }
        return r;
    }

    Reading cursor() const {
        const auto& t = layer.target;
        const auto inverse = t.gap_um ? solve_width_for_zdiff(geometry, t.ohms, t.gap_um)
                                      : solve_width_for_z0(geometry, t.ohms);
        if (!inverse.ok) return {Status::Unsolvable, 0, t.gap_um, {}};
        const auto round_step = [&](double x) { return std::round(x / layer.step_um) * layer.step_um; };
        const double width = round_step(inverse.solved_width_um);
        if (t.gap_um && std::abs(round_step(*t.gap_um) - *t.gap_um) > kZeroGap)
            return {Status::OffGrid, width, t.gap_um, {}};
        return measure(width, t.gap_um, layer.start_um, layer.end_um);
    }

    // Use the measured gap only where a unique parallel mate covers the whole span.
    Reading existing(const KiCadSegment& trace) const {
        const Vec2 a = trace.start_um, b = trace.end_um;
        const double w = trace.width_um;
        if (!layer.target.gap_um) return measure(w, {}, a, b, trace.net_name);
        Reading unknown{Status::UnknownCoupling, w, {}, {}};
        if (!positive(trace.length_um())) return unknown;
        const auto ref = reference(c.pcb, geometry, layer.reference_net, a, b, w / 2);
        if (ref != Status::Pass) return {ref, w, {}, {}};
        const Vec2 u = (b - a) * (1 / trace.length_um());
        const Vec2 normal{-u.y, u.x};
        std::optional<double> offset;
        for (const auto& mate : c.pcb.segments) {
            if (mate.layer != layer.name || mate.net_name == trace.net_name ||
                !selection.nets.contains(mate.net_name)) continue;
            const double x = dot(mate.start_um - a, u), y = dot(mate.end_um - a, u);
            if (std::min(x, y) > kZeroGap || std::max(x, y) < trace.length_um() - kZeroGap ||
                std::abs(dot(mate.end_um - mate.start_um, normal)) > kZeroGap) continue;
            if (offset || mate.width_um != w) return unknown;
            offset = dot(mate.start_um - a, normal);
        }
        if (!offset) return unknown;
        const Vec2 shift = normal * (*offset / 2);
        return measure(w, std::abs(*offset) - w, a + shift, b + shift);
    }
};

}  // namespace

Preview preview(const Context& c, const Selection& s, const Layer& layer) {
    Preview out{layer.name, {}, {}};
    auto& status = out.cursor.status;
    if (!c.stackup_confirmed) {
        status = Status::UnconfirmedStackup;
        return out;
    }
    const auto& t = layer.target;
    const double tolerance = t.unit == Unit::Percent ? t.ohms * (t.tolerance / 100) : t.tolerance;
    if (!valid_selection(c, s, layer) || !nonnegative(tolerance)) return out;
    const auto* signal = c.pcb.find_layer(layer.name);
    Check check{c, s, layer, {}, tolerance};
    std::vector<std::string> missing;
    std::string reason;
    if (!signal || !signal->is_copper || signal->kind != KiCadLayerKind::Signal ||
        c.dru.layer_index(layer.name) < 0 ||
        !extract_layer_impedance_geometry(c.pcb.stackup, layer.name, check.geometry, missing, reason)) {
        status = Status::IncompleteStackup;
        return out;
    }
    if (layer.reference_net.empty() || s.nets.contains(layer.reference_net) ||
        c.dru.net_index(layer.reference_net) < 0) {
        status = Status::MissingReference;
        return out;
    }
    out.cursor = check.cursor();
    for (const auto& trace : c.pcb.segments) {
        if (trace.layer != layer.name || !s.nets.contains(trace.net_name)) continue;
        const auto r = check.existing(trace);
        if (r.status != Status::Pass) out.deviations.push_back({trace.net_name, trace.uuid, r});
    }
    for (const auto& arc : c.pcb.arcs) {
        if (arc.layer != layer.name || !s.nets.contains(arc.net_name)) continue;
        Reading r{Status::UnknownCoupling, arc.width_um, {}, {}};
        for (const auto& chord : arc.chords(true)) {
            const auto ref = reference(c.pcb, check.geometry, layer.reference_net,
                                       chord.start_um, chord.end_um, chord.width_um / 2);
            if (ref != Status::Pass) {
                r = {ref, arc.width_um, {}, {}};
                break;
            }
            if (!t.gap_um && (r.status == Status::UnknownCoupling || r.status == Status::Pass))
                r = check.measure(arc.width_um, {}, chord.start_um, chord.end_um, arc.net_name);
        }
        if (r.status != Status::Pass) out.deviations.push_back({arc.net_name, arc.uuid, r});
    }
    return out;
}

bool Rules::apply(const Context& c, const Selection& s, const std::vector<Layer>& approved) {
    Table next = rules_;
    std::set<std::string> seen;
    for (const auto& layer : approved) {
        if (!seen.insert(layer.name).second) return false;
        const auto r = preview(c, s, layer).cursor;
        if (r.status != Status::Pass) return false;
        for (const auto& net : s.nets)
            next[{net, layer.name}] = {s.class_name, layer.reference_net, layer.target, r.width_um};
    }
    if (next == rules_) return false;
    previous_ = std::move(rules_);
    rules_ = std::move(next);
    return true;
}

bool Rules::undo() {
    if (!previous_) return false;
    rules_ = std::move(*previous_);
    previous_.reset();
    return true;
}

}  // namespace kr::impedance
