// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/diff_pair_concentric.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

#include "kr/diff_pair_inspector.hpp"
#include "kr/diff_pair_tuner.hpp"
#include "kr/place_route_loop.hpp"
#include "obstacles.hpp"

namespace kr {
namespace {

// Coordinates have 1 nm resolution. A three-point circle amplifies the
// coordinate error, especially on the 45 degree bends of the joint search.
constexpr double kPoint = 0.001;
constexpr double kFit = 0.02;

Vec2 unit(Vec2 v) { return v * (1 / norm(v)); }
Vec2 normal(Vec2 v) { return {-v.y, v.x}; }
Vec2 flip(Vec2 v) { return {v.x, -v.y}; }

struct Corner {
    std::size_t in, out;
    Vec2 vertex, u, v;
};

using Segments = std::vector<KiCadSegment>;

std::vector<Corner> corners(const Segments& tracks, const std::string& net) {
    std::vector<Corner> result;
    std::size_t prev = tracks.size();
    for (std::size_t i = 0; i < tracks.size(); ++i) {
        const auto& b = tracks[i];
        if (b.net_name != net) continue;
        if (prev != tracks.size()) {
            const auto& a = tracks[prev];
            if (a.layer == b.layer && a.width_um == b.width_um && norm(a.end_um - b.start_um) < kZeroGap) {
                const Vec2 u = unit(a.end_um - a.start_um), v = unit(b.end_um - b.start_um);
                if (std::abs(cross(u, v)) > 0.1) result.push_back({prev, i, a.end_um, u, v});
            }
        }
        prev = i;
    }
    return result;
}

struct Bend {
    Corner p, n;
    Vec2 center;
    double rp, rn;
};

// A miter has the same signed offset on both of its supporting lines.
// Match by geometry, since launch and via sections can differ in size.
std::optional<Bend> match(const Corner& p, const Corner& n, const Segments& tracks, double radius) {
    const auto& a = tracks[p.in];
    const auto& b = tracks[n.in];
    if (a.layer != b.layer || a.width_um != b.width_um || a.width_um <= 0 ||
        norm(p.u - n.u) > 1e-5 || norm(p.v - n.v) > 1e-5) return {};
    const Vec2 delta = p.vertex - n.vertex;
    const double side = cross(p.u, p.v) > 0 ? 1 : -1;
    const double pitch = side * cross(p.u, delta);
    if (std::abs(pitch) <= a.width_um || std::abs(side * cross(p.v, delta) - pitch) > 2 * kPoint) return {};
    const Vec2 vertex = (p.vertex + n.vertex) * 0.5;
    const Vec2 center = vertex + normal(p.u + p.v) * (side * radius / (1 + dot(p.u, p.v)));
    return Bend{p, n, center, radius - pitch / 2, radius + pitch / 2};
}

bool trim(KiCadEditSet& trial, const Corner& c, Vec2 center, double radius) {
    auto& a = trial.add_segments[c.in];
    auto& b = trial.add_segments[c.out];
    const double side = cross(c.u, c.v) > 0 ? 1 : -1;
    KiCadArc arc;
    arc.net_name = a.net_name;
    arc.layer = a.layer;
    arc.width_um = a.width_um;
    arc.start_um = center - normal(c.u) * (side * radius);
    arc.end_um = center - normal(c.v) * (side * radius);
    arc.mid_um = center - normal(unit(c.u + c.v)) * (side * radius);
    // A previous bend may already have consumed part of this straight.
    if (dot(arc.start_um - a.start_um, c.u) <= kPoint ||
        dot(b.end_um - arc.end_um, c.v) <= kPoint) return false;
    a.end_um = arc.start_um;
    b.start_um = arc.end_um;
    trial.add_arcs.push_back(arc);
    return true;
}

struct Circle {
    Vec2 center;
    double radius;
    double projection_radius;
};

std::optional<Circle> read_circle(const KiCadArc& arc, const Corner& c, const KiCadPcb& pcb,
                                  std::size_t first, Vec2 expected, double radius) {
    const auto& a = pcb.segments[first + c.in];
    const auto& b = pcb.segments[first + c.out];
    const Vec2 m = arc.mid_um - arc.start_um, e = arc.end_um - arc.start_um;
    const double d = 2 * cross(m, e);
    if (d * cross(c.u, c.v) <= 0 || norm(a.end_um - arc.start_um) > kZeroGap ||
        norm(b.start_um - arc.end_um) > kZeroGap) return {};
    const Vec2 center = arc.start_um + Vec2{dot(m, m) * e.y - dot(e, e) * m.y,
                                            dot(e, e) * m.x - dot(m, m) * e.x} * (1 / d);
    const double r = norm(arc.start_um - center);
    auto tangent = [&](const KiCadSegment& s, Vec2 point, Vec2 direction) {
        const Vec2 v = unit(s.end_um - s.start_um);
        return dot(v, direction) > 0 && std::abs(dot(v, point - center)) <= kFit;
    };
    if (norm(center - expected) > kFit || std::abs(r - radius) > kFit ||
        !tangent(a, arc.start_um, c.u) || !tangent(b, arc.end_um, c.v)) return {};
    // The clearance verifier permits same-net contact. A new shortcut to
    // another part of this leg would invalidate the measured path length.
    for (const auto* s : pcb.segments_on_net(arc.net_name)) {
        if (s == &a || s == &b || s->layer != arc.layer) continue;
        const auto shape = Shape::capsule(s->start_um, s->end_um, s->width_um / 2);
        if (arc.distance_to_shape_um(shape) <= arc.width_um / 2) return {};
    }
    for (const auto* other : pcb.arcs_on_net(arc.net_name))
        if (other != &arc && other->layer == arc.layer &&
            arc.arc_distance_um(*other) <= (arc.width_um + other->width_um) / 2) return {};
    for (const auto* via : pcb.vias_on_net(arc.net_name))
        if (via->spans_layer(arc.layer) &&
            arc.distance_um(via->position_um) <= (arc.width_um + via->size_um) / 2) return {};
    // Use the same center grids as the item 569 projection. Otherwise the
    // rounded midpoint alone can move a legal equality across the limit.
    double projection = r;
    for (double scale : {10., 100., 1000.}) {
        const Vec2 snap{std::round(center.x * scale) / scale, std::round(center.y * scale) / scale};
        const auto [lo, hi] = std::minmax({norm(arc.start_um - snap), norm(arc.mid_um - snap),
                                          norm(arc.end_um - snap)});
        if (hi - lo <= kPoint || scale == 1000.) {
            projection = norm(arc.start_um - snap);
            break;
        }
    }
    return Circle{center, r, projection};
}

bool valid_bend(const KiCadPcb& pcb, const Bend& bend, std::size_t first, std::size_t arc,
                const DiffPairIntent& intent, const KiCadDesignRules& rules) {
    const auto& p = pcb.arcs[arc];
    const auto& n = pcb.arcs[arc + 1];
    const auto a = read_circle(p, bend.p, pcb, first, bend.center, bend.rp);
    const auto b = read_circle(n, bend.n, pcb, first, bend.center, bend.rn);
    if (!a || !b) return false;
    // Center separation bounds the gap error over the entire turn, including
    // points between the three coordinates in the file.
    const double offset = norm(a->center - b->center);
    const double pitch = std::abs(a->radius - b->radius);
    const double gap = pitch - p.width_um;
    const auto limits = resolve_diff_pair_rules(pcb, intent, rules, p.layer);
    if (!limits.ok || offset + std::abs(pitch - std::abs(bend.rp - bend.rn)) > kFit ||
        std::abs(a->projection_radius - b->projection_radius) >
            std::max(a->projection_radius, b->projection_radius) / 2 + kZeroGap) return false;
    for (const auto* leg : {&limits.leg_p, &limits.leg_n}) {
        if (p.width_um < leg->width.floor_um - kZeroGap ||
            (leg->width.ceiling_um && p.width_um > *leg->width.ceiling_um + kZeroGap) ||
            gap - offset < leg->gap.floor_um - kZeroGap ||
            (leg->gap.ceiling_um && gap + offset > *leg->gap.ceiling_um + kZeroGap)) return false;
    }
    return true;
}

bool on_pair(const DiffPairIntent& intent, const std::string& name) {
    return name == intent.net_p || name == intent.net_n;
}

// Inspect the actual track ends. Pad connectivity alone can miss a stub
// whose other end meets the interior of a track.
bool contacts(const KiCadPcb& pcb, const DiffPairIntent& intent) {
    auto joined = [&](const KiCadSegment& track, Vec2 point) {
        auto touches = [&](const KiCadSegment& s) {
            return &track != &s && track.net_name == s.net_name && track.layer == s.layer &&
                   (norm(point - s.start_um) < kZeroGap || norm(point - s.end_um) < kZeroGap);
        };
        if (std::any_of(pcb.segments.begin(), pcb.segments.end(), touches) ||
            std::any_of(pcb.arcs.begin(), pcb.arcs.end(), touches)) return true;
        for (const auto* v : pcb.vias_on_net(track.net_name))
            if (v->spans_layer(track.layer) && norm(point - v->position_um) < kZeroGap) return true;
        for (const auto* pad : pcb.pads_on_net(track.net_name))
            if (pad->on_layer(track.layer) && point_in_shape(point, pad->copper_shape_world())) return true;
        return false;
    };
    auto complete = [&](const KiCadSegment& s) {
        return !on_pair(intent, s.net_name) || (joined(s, s.start_um) && joined(s, s.end_um));
    };
    return std::all_of(pcb.segments.begin(), pcb.segments.end(), complete) &&
           std::all_of(pcb.arcs.begin(), pcb.arcs.end(), complete);
}

// Project the readback into the CPU verifier's Y-up frame. Unrelated tracks
// are static obstacles. Enclose foreign arcs, but keep the trial arcs exact.
bool clear(const KiCadPcb& pcb, const DiffPairIntent& intent, const KiCadDesignRules& rules,
           const DiffPairRouteOptions& options) {
    const auto placement = extract_placement_board(pcb);
    if (!placement.has_outline()) return false;
    auto board = build_verifier_board_from_kicad_pcb(pcb, placement, &rules);
    RouterOptions opt = options.routing_options ? *options.routing_options : RouterOptions{};
    opt.clearance_margin_um = options.static_margin_um;
    opt.routed_margin_um = options.routed_margin_um;
    opt.edge_clearance_um = rules.board_rules.min_copper_edge_clearance_um.value_or(opt.edge_clearance_um);
    opt.hole_clearance_um = rules.board_rules.min_hole_clearance_um.value_or(opt.hole_clearance_um);
    detail::apply_native_pad_clearances(board, pcb, opt.hole_clearance_um, opt.min_clearance_um);
    if (options.routing_board) {
        for (const auto& ko : options.routing_board->keepouts)
            if (ko.allowed_net < 0) board.keepouts.push_back(ko);
    }
    RouteResult route;
    route.nets.resize(board.nets.size());
    auto wire = [&](const KiCadSegment& s) {
        const int ni = board.net_index(s.net_name), li = board.layer_index(s.layer);
        const std::vector<Vec2> points{flip(s.start_um), flip(s.end_um)};
        if (on_pair(intent, s.net_name))
            route.nets.at(ni).wires.push_back({li, s.width_um, points});
        else
            board.fixed_wires.push_back({ni, li, s.width_um, points});
    };
    for (const auto& s : pcb.segments) wire(s);
    for (const auto& a : pcb.arcs) {
        if (!on_pair(intent, a.net_name)) {
            for (const auto& chord : a.chords(true)) wire(chord);
            continue;
        }
        const int ni = board.net_index(a.net_name);
        const auto limits = resolve_diff_pair_rules(pcb, intent, rules, a.layer);
        auto& net = board.nets.at(ni);
        net.clearance = std::max(net.clearance, limits.effective_clearance_um);
        if (options.routing_board) {
            const int index = options.routing_board->net_index(a.net_name);
            if (index >= 0) net.clearance = std::max(net.clearance, options.routing_board->nets.at(index).clearance);
        }
        route.nets.at(ni).arcs.push_back({board.layer_index(a.layer), a.width_um,
                                         flip(a.start_um), flip(a.mid_um), flip(a.end_um)});
        for (const auto& zone : pcb.zones) {
            for (const auto& fill : zone.filled_polygons) {
                if (fill.layer == a.layer && a.distance_to_shape_um(Shape::polygon(fill.pts_um)) <
                    a.width_um / 2 + std::max(net.clearance, zone.clearance_um) + opt.clearance_margin_um)
                    return false;
            }
        }
    }
    for (const auto& v : pcb.vias) {
        ViaPadstack stack;
        stack.diameter = v.size_um;
        stack.drill = v.drill_um;
        stack.layer_from = board.layer_index(v.start_layer);
        stack.layer_to = board.layer_index(v.end_layer);
        const int index = static_cast<int>(board.vias.size());
        board.vias.push_back(stack);
        board.fixed_vias.push_back({board.net_index(v.net_name), index, flip(v.position_um)});
    }
    return verify_routes(board, route, opt).empty();
}

}  // namespace

ConcentricBendResult round_diff_pair_bends(const KiCadPcb& pcb, const DiffPairIntent& intent,
                                          const KiCadDesignRules& rules, KiCadEditSet& edits,
                                          double center_radius_um, const DiffPairRouteOptions& options) {
    if (!std::isfinite(center_radius_um) || center_radius_um <= 0 || intent.net_p == intent.net_n)
        return {0, 0, "Invalid radius or pair."};
    for (const auto& net : {intent.net_p, intent.net_n}) {
        if (!pcb.segments_on_net(net).empty() || !pcb.arcs_on_net(net).empty() ||
            !pcb.vias_on_net(net).empty() || pcb.pads_on_net(net).size() != 2)
            return {0, 0, "The pair must be new and point to point."};
    }
    for (const auto& span : read_tuned_spans_from_pcb(pcb))
        if (on_pair(intent, span.tuned_net)) return {0, 0, "The pair contains a tuned span."};
    // The native pair router emits anonymous segments. A UUID can be a
    // member of a KiCad tuning pattern. Never replace such a segment.
    for (const auto& s : edits.add_segments)
        if (on_pair(intent, s.net_name) && (s.locked || !s.uuid.empty() || s.length_um() < kPoint))
            return {0, 0, "Protected or degenerate track."};
    for (const auto& v : edits.add_vias)
        if (on_pair(intent, v.net_name) && v.locked) return {0, 0, "Locked via."};
    for (const auto& a : edits.add_arcs)
        if (on_pair(intent, a.net_name)) return {0, 0, "The pair already contains arcs."};

    const auto& tracks = edits.add_segments;
    const auto negative = corners(tracks, intent.net_n);
    KiCadEditSet trial = edits;
    std::vector<Bend> bends;
    std::size_t next = 0;
    for (const auto& p : corners(tracks, intent.net_p)) {
        for (std::size_t i = next; i < negative.size(); ++i) {
            const auto bend = match(p, negative[i], tracks, center_radius_um);
            if (!bend) continue;
            const double gap = std::abs(bend->rp - bend->rn) - tracks[p.in].width_um;
            const auto target = intent.trunk_limits.trunk_gap_um ? intent.trunk_limits.trunk_gap_um
                                                                 : intent.preferred_gap_um;
            if (target && std::abs(gap - *target) > options.gap_tolerance_um) continue;
            // KiCad excludes the projection when the radius difference is
            // greater than half the outer radius. Equality is legal.
            if (std::min(bend->rp, bend->rn) < std::abs(bend->rp - bend->rn) - kZeroGap ||
                !trim(trial, p, bend->center, bend->rp) ||
                !trim(trial, bend->n, bend->center, bend->rn))
                return {0, 0, "Insufficient radius or straight length."};
            bends.push_back(*bend);
            next = i + 1;
            break;
        }
    }
    if (bends.empty()) return {0, 0, "No matching constant-width bend."};
    const auto before = inspect_routed_diff_pair(read_kicad_pcb(pcb.write_with_edits(edits)), intent, &rules);
    if (!before.geometry_complete || before.leg_p.has_branches || before.leg_n.has_branches)
        return {0, 0, "Original contacts are incomplete or branched."};
    const auto after = read_kicad_pcb(pcb.write_with_edits(trial));
    if (after.segments.size() != pcb.segments.size() + tracks.size() ||
        after.arcs.size() != pcb.arcs.size() + trial.add_arcs.size())
        return {0, 0, "Unexpected track count after conversion."};
    for (std::size_t i = 0; i < bends.size(); ++i)
        if (!valid_bend(after, bends[i], pcb.segments.size(), pcb.arcs.size() + edits.add_arcs.size() + 2 * i,
                        intent, rules)) return {0, 0, "Invalid tangent, radius, contact or gap after conversion."};

    DiffPairInspectOptions inspect;
    inspect.gap_tolerance_um = options.gap_tolerance_um;
    inspect.angle_tolerance_deg = options.angle_tolerance_deg;
    const auto report = inspect_diff_pair(after, intent, &rules, inspect);
    if (!report.polarity_preserved || report.leg_p.has_branches || report.leg_n.has_branches ||
        !contacts(after, intent)) return {0, 0, "Invalid pair contacts or polarity."};
    if (report.check_length_skew.status == CheckStatus::Fail ||
        (report.skew_budget_ps && report.check_delay_skew.status != CheckStatus::Pass) ||
        report.check_trunk_and_breakout.status == CheckStatus::Fail ||
        report.check_uncoupled_length.status == CheckStatus::Fail)
        return {0, 0, "Pair skew, trunk or uncoupled run exceeds its limit."};
    for (const auto& total : report.uncoupled_totals)
        if (total.check.status != CheckStatus::Pass) return {0, 0, total.check.summary};
    if (!clear(after, intent, rules, options)) return {0, 0, "The pair fails the clearance check."};
    edits = std::move(trial);
    return {bends.size(), report.end_to_end_length_mismatch_um, {}};
}

}  // namespace kr
