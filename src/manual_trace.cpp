// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/manual_trace.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

#include "existing.hpp"
#include "obstacles.hpp"

namespace kr {
namespace {

bool same_point(Vec2 a, Vec2 b) { return a.x == b.x && a.y == b.y; }

bool valid_point(Vec2 p) {
    return valid_length_um(std::abs(p.x)) && valid_length_um(std::abs(p.y));
}

bool valid_pad(const Board& b, int index, int layer) {
    if (index < 0 || index >= int(b.pads.size()) || layer < 0 || layer >= int(b.layers.size())) return false;
    const Pad& p = b.pads[index];
    if (p.net < 0 || p.net >= int(b.nets.size()) || !valid_point(p.pos)) return false;
    const Net& n = b.nets[p.net];
    if (n.name.find_first_not_of(" \t\r\n") == std::string::npos ||
        std::find(n.pads.begin(), n.pads.end(), index) == n.pads.end()) return false;
    return std::any_of(p.copper.begin(), p.copper.end(), [&](const LayerShape& c) {
        return (c.layer == -1 || c.layer == layer) && dist_point_shape(p.pos, c.shape) <= 0;
    });
}

bool valid_transition(const Board& b, int net, int layer, TraceTransition step, Vec2 at,
                      const detail::PolicyContext& policy) {
    if (step.padstack < 0 || step.padstack >= int(b.vias.size()) || step.to_layer == layer) return false;
    const auto& v = b.vias[step.padstack];
    const int count = int(b.layers.size());
    const LayerSpan span = resolve_via_span(v, count);
    const LayerSpan copper = effective_via_span(v, count);
    if (!span.valid(count) || !copper.contains(layer) || !copper.contains(step.to_layer) ||
        !valid_length_um(v.diameter) || !(v.drill > 0 && v.drill < v.diameter)) return false;
    const auto* pair = match_drill_pair(b.via_span_rules, v.kind, span, b.nets[net].class_name, count);
    if (!pair && b.via_span_rules.enforce_drill_pairs) return false;
    if (pair && (v.diameter < pair->min_diameter_um || v.drill < pair->min_drill_um)) return false;
    if (!policy.dru_active) return true;
    const int from = policy.board_to_dru_layer[span.from], to = policy.board_to_dru_layer[span.to];
    if (from < 0 || to < 0 || policy.board_to_dru_net[net] < 0) return false;
    const auto rules = policy.dru->query_via_rules(policy.board_to_dru_net[net], from, to, policy.to_kicad(at));
    auto fits = [](double value, const ResolvedScalarRule& rule) {
        return !rule.conflict && (!rule.min_um || value >= *rule.min_um) && (!rule.max_um || value <= *rule.max_um);
    };
    return fits(v.diameter, rules.diameter) && fits(v.drill, rules.drill) &&
           fits((v.diameter - v.drill) / 2, rules.annular_width);
}

void resolve_rules(const Board& b, const RouterOptions& opt, Vec2 from, Vec2 to,
                   const detail::PolicyContext& policy, TracePreview& out) {
    const Net& n = b.nets[out.net];
    out.width_um = std::max(n.min_width, n.width > 0 ? n.width : b.default_width);
    out.clearance_um = detail::net_clearance(b, out.net, opt);
    out.width_rule = out.clearance_rule = n.class_name.empty() ? n.name : n.class_name;
    if (opt.min_clearance_um > n.clearance) out.clearance_rule = "Board minimum";
    for (const auto& error : policy.errors) out.obstacles.push_back({error, out.net, -1, to});
    if (!opt.dru_engine) return;
    const int net = policy.board_to_dru_net[out.net];
    const int layer = policy.board_to_dru_layer[out.layer];
    if (opt.dru_engine->has_fatal_errors() || net < 0 || layer < 0) {
        out.obstacles.push_back({"Cannot resolve the net and layer rules.", out.net, -1, to});
        return;
    }
    WidthQuery width;
    width.net_idx = net;
    width.layer_idx = layer;
    if (same_point(from, to)) width.point_um = policy.to_kicad(to);
    else width.segment_um = std::make_pair(policy.to_kicad(from), policy.to_kicad(to));
    const auto w = opt.dru_engine->query_track_width(width);
    out.width_um = std::max(n.min_width, policy.layer_width(out.net, out.layer, out.width_um));
    if (w.source_kind == RuleSourceKind::CustomDruRule) {
        out.width_um = std::max(out.width_um, w.effective_um);
        out.width_rule = w.source_name;
    }
    if (w.min_um) out.width_um = std::max(out.width_um, *w.min_um);
    if (w.conflict || (w.max_um && out.width_um > *w.max_um))
        out.obstacles.push_back({"The width rule has a conflict.", out.net, -1, to});

    ClearanceQuery clearance;
    clearance.net_a = net;
    clearance.layer_idx = layer;
    clearance.single_net = true;
    clearance.point_um = width.point_um;
    clearance.segment_um = width.segment_um;
    const auto c = opt.dru_engine->query_clearance(clearance);
    const double need = c.effective_um + opt.clearance_margin_um;
    if ((c.source_kind == RuleSourceKind::CustomDruRule && c.effective_um > 0) || need > out.clearance_um) {
        out.clearance_um = need;
        out.clearance_rule = c.source_name;
    }
    if (c.conflict) out.obstacles.push_back({c.conflict_reason, out.net, -1, to});
}

// Report the limiting copper rule when the cursor reaches its boundary.
void show_limit(const Board& b, const RouterOptions& opt, const detail::PolicyContext& policy,
                Vec2 from, Vec2 to, TracePreview& out) {
    const auto track = Shape::capsule(from, to, out.width_um / 2);
    const double base = detail::net_clearance(b, out.net, opt);
    const auto base_rule = out.clearance_rule;
    const double own = out.clearance_um;
    double least_room = kZeroGap;
    for (const auto& item : detail::build_static_items(b, detail::with_margin(opt))) {
        using Kind = detail::StaticItem::Kind;
        if ((item.kind != Kind::Pad && item.kind != Kind::FixedCopper) || item.net == out.net ||
            (item.layer >= 0 && item.layer != out.layer)) continue;
        const auto type = detail::static_item_dru_type(item.kind, item.multilayer, item.is_fixed_via,
                                                       item.drill, item.pad_hole);
        const double need = policy.effective_pair_clearance_span(
            out.net, item.net, out.layer, out.layer, track, item.shape, std::max(base, item.clearance),
            opt.clearance_margin_um, DruItemType::Track, type);
        const double room = dist_shape_shape(track, item.shape) - need;
        if (room > least_room) continue;
        least_room = room;
        out.clearance_um = need;
        if (need == own) out.clearance_rule = base_rule;
        else if (item.pad_floor == need) out.clearance_rule = "Pad minimum";
        else if (item.net >= 0 && item.net < int(b.nets.size())) {
            const auto& other = b.nets[item.net];
            out.clearance_rule = other.class_name.empty() ? other.name : other.class_name;
        } else out.clearance_rule = "Unassigned copper";
        if (policy.dru_active) {
            ClearanceQuery q;
            q.net_a = policy.board_to_dru_net[out.net];
            q.net_b = item.net >= 0 && item.net < policy.nn ? policy.board_to_dru_net[item.net] : -1;
            q.layer_idx = policy.board_to_dru_layer[out.layer];
            q.type_b = type;
            q.segment_um = std::make_pair(policy.to_kicad(from), policy.to_kicad(to));
            const auto rule = policy.dru->query_clearance(q);
            if (rule.effective_um + opt.clearance_margin_um == need) out.clearance_rule = rule.source_name;
        }
    }
}

// A manual trace must clear all foreign pours, including those the router can refill.
void add_zones(Board& b, int net) {
    for (const Plane& plane : b.planes) {
        if (plane.net == net) continue;
        Keepout zone;
        zone.allowed_net = plane.net;
        zone.layer = plane.layer;
        zone.shape = Shape::polygon(plane.outline, plane.windows);
        b.keepouts.push_back(std::move(zone));
    }
}

}  // namespace

ManualTrace::ManualTrace(Board& board, int start_pad, int layer, const RouterOptions& options)
    : board_(board), options_(options), start_(start_pad), start_layer_(layer), layer_(layer) {
    if (!valid_pad(board, start_, layer_)) return;
    net_ = board.pads[start_].net;
    name_ = board.nets[net_].name;
    origin_ = cursor_ = board.pads[start_].pos;
    wires_ = board.fixed_wires;
    vias_ = board.fixed_vias;
    state_ = State::Drawing;
}

bool ManualTrace::copper_unchanged() const {
    return std::equal(wires_.begin(), wires_.end(), board_.fixed_wires.begin(), board_.fixed_wires.end(),
                      [](const FixedWire& a, const FixedWire& b) {
                          return a.net == b.net && a.layer == b.layer && a.width == b.width && a.locked == b.locked &&
                                 std::equal(a.pts.begin(), a.pts.end(), b.pts.begin(), b.pts.end(), same_point);
                      }) &&
           std::equal(vias_.begin(), vias_.end(), board_.fixed_vias.begin(), board_.fixed_vias.end(),
                      [](const FixedVia& a, const FixedVia& b) {
                          return a.net == b.net && a.padstack == b.padstack && same_point(a.pos, b.pos) &&
                                 a.kind == b.kind && a.layer_from == b.layer_from && a.layer_to == b.layer_to &&
                                 a.locked == b.locked;
                      });
}

TracePreview ManualTrace::evaluate(Vec2 cursor, std::optional<TraceTransition> via, RouteResult& path) const {
    TracePreview out;
    out.net = net_;
    out.layer = layer_;
    if (!active() || !valid_point(cursor) || !valid_pad(board_, start_, start_layer_) ||
        layer_ >= int(board_.layers.size()) ||
        board_.pads[start_].net != net_ || board_.nets[net_].name != name_ ||
        !same_point(board_.pads[start_].pos, origin_) || !copper_unchanged()) {
        out.obstacles.push_back({"The gesture is invalid or the board changed.", net_, -1, cursor});
        return out;
    }
    const auto policy = detail::PolicyContext::build(board_, options_);
    resolve_rules(board_, options_, cursor_, cursor, policy, out);
    if (!valid_length_um(out.width_um) || out.width_um == 0 || !valid_length_um(out.clearance_um))
        out.obstacles.push_back({"Invalid trace dimensions.", net_, -1, cursor});
    if (via && !valid_transition(board_, net_, layer_, *via, cursor, policy))
        out.obstacles.push_back({"Invalid via span or drill.", net_, -1, cursor});
    if (!out.legal()) return out;

    path.nets.resize(board_.nets.size());
    NetRoute& route = path.nets[net_];
    route = draft_;
    if (!same_point(cursor_, cursor)) route.wires.push_back({layer_, out.width_um, {cursor_, cursor}});
    if (via) route.vias.push_back({via->padstack, cursor});

    // The CPU check subtracts 1 nm for file conversion. Restore that distance
    // for cursor input. Leave only 1e-9 um for floating-point roundoff.
    RouterOptions strict = options_;
    strict.clearance_margin_um += 0.001 - 1e-9;
    std::optional<Board> zones;
    if (!board_.planes.empty()) {
        zones = board_;
        add_zones(*zones, net_);
    }
    const Board& check = zones ? *zones : board_;
    show_limit(check, options_, policy, cursor_, cursor, out);
    out.obstacles = verify_routes(check, path, strict);
    return out;
}

TracePreview ManualTrace::preview(Vec2 cursor, std::optional<TraceTransition> via) const {
    RouteResult path;
    return evaluate(cursor, via, path);
}

TracePreview ManualTrace::append(Vec2 cursor, std::optional<TraceTransition> via) {
    RouteResult path;
    auto out = evaluate(cursor, via, path);
    if (!out.legal()) {
        cancel();
        return out;
    }
    draft_ = std::move(path.nets[net_]);
    cursor_ = cursor;
    if (via) layer_ = via->to_layer;
    return out;
}

TracePreview ManualTrace::finish(int destination) {
    if (!active() || destination == start_ || !valid_pad(board_, destination, layer_) ||
        board_.pads[destination].net != net_) {
        cancel();
        TracePreview out;
        out.obstacles.push_back({"Select a different pad on the same net.", net_, -1, cursor_});
        return out;
    }
    RouteResult path;
    auto out = evaluate(board_.pads[destination].pos, {}, path);
    cancel();
    if (!out.legal()) return out;

    NetRoute& route = path.nets[net_];
    Board next = board_;
    for (const auto& w : route.wires) next.fixed_wires.push_back({net_, w.layer, w.width, w.pts});
    for (const auto& v : route.vias) next.fixed_vias.push_back({net_, v.padstack, v.pos});
    const auto groups = detail::analyse_existing(next, {}, {});
    const int group = groups.pad_group[start_];
    if (route.wires.empty() || group < 0 || group != groups.pad_group[destination]) {
        out.obstacles.push_back({"The trace does not connect the two pads.", net_, -1, cursor_});
        return out;
    }

    // An existing connection to either end can stay. Do not join a third group.
    if (board_.nets[net_].pads.size() > 2) {
        const auto before = detail::analyse_existing(board_, {}, {});
        for (int pad = 0; pad < int(board_.pads.size()); ++pad) {
            if (board_.pads[pad].net != net_ || pad == start_ || pad == destination ||
                groups.pad_group[pad] != group) continue;
            const int old = before.pad_group[pad];
            if (old < 0 || (old != before.pad_group[start_] && old != before.pad_group[destination])) {
                out.obstacles.push_back({"The trace connects another pad.", net_, net_, board_.pads[pad].pos});
                return out;
            }
        }
    }

    // Complete all allocation before the two swaps. Keep the exact result for undo.
    wires_ = next.fixed_wires;
    vias_ = next.fixed_vias;
    draft_ = std::move(route);
    board_.fixed_wires.swap(next.fixed_wires);
    board_.fixed_vias.swap(next.fixed_vias);
    state_ = State::Applied;
    return out;
}

void ManualTrace::cancel() {
    if (active()) {
        draft_ = {};
        state_ = State::Closed;
    }
}

bool ManualTrace::undo() {
    if (state_ != State::Applied || !copper_unchanged()) return false;
    board_.fixed_wires.resize(wires_.size() - draft_.wires.size());
    board_.fixed_vias.resize(vias_.size() - draft_.vias.size());
    state_ = State::Closed;
    return true;
}

}  // namespace kr
