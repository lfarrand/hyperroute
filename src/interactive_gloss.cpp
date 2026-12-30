// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/interactive_gloss.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <optional>
#include <stdexcept>
#include <tuple>
#include <utility>

#include "kr/dru_rules.hpp"
#include "kr/length_match.hpp"
#include "kr/ses_writer.hpp"

namespace kr {
namespace {

using Points = std::vector<Vec2>;

bool same(Vec2 a, Vec2 b) { return a.x == b.x && a.y == b.y; }

bool equal_wire(const RoutedWire& a, const RoutedWire& b) {
    return a.width == b.width && std::equal(a.pts.begin(), a.pts.end(), b.pts.begin(), b.pts.end(), same);
}

double snap(double x, double scale) { return std::round(x * scale) / scale; }

std::vector<GlossSegment> segments(const RoutedWire& w) {
    std::vector<GlossSegment> out;
    for (std::size_t i = 1; i < w.pts.size(); ++i)
        out.push_back({w.layer, w.pts[i - 1], w.pts[i], w.width});
    return out;
}

void measure(GlossPreview& report, const RoutedWire& w, int sign) {
    for (std::size_t i = 1; i < w.pts.size(); ++i) {
        const Vec2 d = w.pts[i] - w.pts[i - 1];
        report.length_delta_um += sign * norm(d);
        if (i > 1) {
            const Vec2 prev = w.pts[i - 1] - w.pts[i - 2];
            if (std::abs(cross(prev, d)) > kZeroGap || dot(prev, d) < 0) report.bend_delta += sign;
        }
    }
}

bool protected_net(const ProtectedIntent& p, int net, const std::string& name) {
    return p.locked_nets.contains(net) || p.locked_net_names.contains(name) ||
           p.tuned_nets.contains(net) || p.tuned_net_names.contains(name);
}

bool protected_run(const ProtectedIntent& p, int net, int layer, Vec2 a, Vec2 b, bool paired) {
    const auto matches = [&](const auto& item) {
        return (item.net < 0 || item.net == net) && (layer < 0 || item.layer < 0 || item.layer == layer);
    };
    const auto touches = [&](const ProtectedSegment& s) {
        return matches(s) && dist_segment_segment(a, b, s.a, s.b) <= s.tol_um + kZeroGap;
    };
    const auto junction = [&](const ProtectedJunction& j) {
        return matches(j) && dist_point_segment(j.pos, a, b) <= j.radius_um + kZeroGap;
    };
    return std::ranges::any_of(p.tuned_segments, touches) || std::ranges::any_of(p.locked_segments, touches) ||
           (!paired && std::ranges::any_of(p.coupled_pair_segments, touches)) ||
           std::ranges::any_of(p.locked_junctions, junction) || std::ranges::any_of(p.teardrop_junctions, junction);
}

// Find the shortest octilinear path between the anchors. Prefer an axial
// approach at the pad and preserve the incoming direction on a tie.
Points smooth(const Board& board, int net, const RoutedWire& w) {
    Vec2 a = w.pts.front(), b = w.pts.back();
    const double scale = board.units_per_um();
    for (const int pad : board.nets[net].pads) {
        const Pad& terminal = board.pads[pad];
        for (const auto& copper : terminal.copper) {
            if (copper.layer >= 0 && copper.layer != w.layer) continue;
            for (Vec2* end : {&a, &b}) {
                if (dist_point_shape(*end, copper.shape) <= kZeroGap &&
                    dist_point_shape(terminal.pos, copper.shape) <= kZeroGap)
                    *end = terminal.pos;
            }
        }
    }
    const Vec2 d = b - a;
    if (norm(d) < kZeroGap) return w.pts;
    // A straight free-angle trace is already taut.
    if (w.pts.size() == 2 && same(a, w.pts.front()) && same(b, w.pts.back())) return w.pts;
    const double diag = std::min(std::abs(d.x), std::abs(d.y));
    if (diag < kZeroGap || std::abs(std::abs(d.x) - std::abs(d.y)) < kZeroGap) return {a, b};
    const Vec2 slant{std::copysign(diag, d.x), std::copysign(diag, d.y)};
    const Vec2 straight = d - slant;
    const Vec2 incoming = w.pts[1] - w.pts.front();
    Vec2 elbow = a + (dot(incoming, straight) > 0 ? straight : slant);
    elbow = {snap(elbow.x, scale), snap(elbow.y, scale)};
    if (same(elbow, a) || same(elbow, b)) return {a, b};
    return {a, elbow, b};
}

// Bounds on the centre coordinate of a horizontal or vertical run. Project
// obstacles conservatively. Only the continuous verifier can approve a move.
struct Corridor {
    double low = -std::numeric_limits<double>::infinity();
    double high = std::numeric_limits<double>::infinity();

    double target(double current, bool center) const {
        if (low > high) return current;
        if (center && std::isfinite(low) && std::isfinite(high)) return (low + high) * 0.5;
        return std::clamp(current, low, high);
    }
};

bool axial(const RoutedWire& w) {
    return w.pts.size() == 2 && (w.pts[0].x == w.pts[1].x || w.pts[0].y == w.pts[1].y) &&
           !same(w.pts[0], w.pts[1]);
}

bool horizontal(const RoutedWire& w) { return w.pts[0].y == w.pts[1].y; }

double offset(const RoutedWire& w) { return horizontal(w) ? w.pts[0].y : w.pts[0].x; }

Corridor corridor(const Board& board, const RouteResult& routes, const RouterOptions& options,
                  const RoutedWire& wire, int net, int mate = -1) {
    const bool along_x = horizontal(wire);
    const double y = offset(wire);
    Box span;
    span.add(wire.pts.front());
    span.add(wire.pts.back());
    const auto clearance = [&](int id) {
        const double c = id >= 0 ? board.nets[id].clearance : 0;
        return std::max(options.min_clearance_um, c > 0 ? c : board.default_clearance);
    };
    Corridor bounds;
    const auto add = [&](int other, int layer, const Box& box, double margin) {
        if (other == net || (mate >= 0 && other == mate) || (layer >= 0 && layer != wire.layer)) return;
        if (along_x ? (box.x1 < span.x0 || box.x0 > span.x1) : (box.y1 < span.y0 || box.y0 > span.y1)) return;
        const double lo = along_x ? box.y0 : box.x0;
        const double hi = along_x ? box.y1 : box.x1;
        const double space = wire.width * 0.5 + std::max(clearance(net), clearance(other)) + margin;
        if (hi <= y) bounds.low = std::max(bounds.low, hi + space);
        if (lo >= y) bounds.high = std::min(bounds.high, lo - space);
    };
    const double fixed = options.clearance_margin_um;
    const auto track = [&](int other, const auto& w, double margin) {
        for (std::size_t i = 1; i < w.pts.size(); ++i)
            add(other, w.layer, Shape::capsule(w.pts[i - 1], w.pts[i], w.width * 0.5).bbox(), margin);
    };
    const auto via = [&](int other, const auto& v, double margin) {
        if (v.padstack < 0 || v.padstack >= static_cast<int>(board.vias.size())) return;
        const auto& stack = board.vias[v.padstack];
        if (via_touches_layer(board, stack, wire.layer))
            add(other, -1, Shape::circle(v.pos, stack.diameter * 0.5).bbox(), margin);
    };
    for (const auto& pad : board.pads)
        for (const auto& c : pad.copper) add(pad.net, c.layer, c.shape.bbox(), fixed);
    for (const auto& k : board.keepouts)
        if (k.kind != Keepout::Kind::Via && k.allowed_net != net) add(-1, k.layer, k.shape.bbox(), fixed);
    for (std::size_t i = 0; i < board.fixed_wires.size(); ++i)
        if (i >= routes.fixed_wire_removed.size() || !routes.fixed_wire_removed[i])
            track(board.fixed_wires[i].net, board.fixed_wires[i], fixed);
    for (const auto& part : routes.fixed_wire_kept_parts) track(part.second.net, part.second, fixed);
    for (std::size_t i = 0; i < board.fixed_vias.size(); ++i)
        if (i >= routes.fixed_via_removed.size() || !routes.fixed_via_removed[i])
            via(board.fixed_vias[i].net, board.fixed_vias[i], fixed);
    for (std::size_t i = 0; i < routes.nets.size(); ++i) {
        const double margin = std::min(fixed, std::max(options.routed_margin_um, 2 / board.units_per_um()));
        for (const auto& w : routes.nets[i].wires) track(static_cast<int>(i), w, margin);
        for (const auto& v : routes.nets[i].vias) via(static_cast<int>(i), v, margin);
    }
    return bounds;
}

// Keep a short 45-degree lead at an anchored endpoint if sliding it would
// leave its pad, an open end or a junction behind.
bool shift(const Board& board, int net, RoutedWire& wire, double target) {
    const double delta = snap(target, board.units_per_um()) - offset(wire);
    if (std::abs(delta) <= kZeroGap) return true;
    const Vec2 a = wire.pts[0], b = wire.pts[1];
    const Vec2 move = horizontal(wire) ? Vec2{0, delta} : Vec2{delta, 0};
    const auto slides = [&](Vec2 p) {
        for (const int pi : board.nets[net].pads)
            for (const auto& c : board.pads[pi].copper)
                if ((c.layer < 0 || c.layer == wire.layer) && dist_point_shape(p, c.shape) <= kZeroGap &&
                    dist_point_shape(p + move, c.shape) <= kZeroGap) return true;
        return false;
    };
    const bool pin_a = !slides(a), pin_b = !slides(b);
    const double length = norm(b - a);
    if ((int(pin_a) + int(pin_b)) * std::abs(delta) >= length) return false;
    const Vec2 lead = horizontal(wire) ? Vec2{std::copysign(delta, b.x - a.x), 0}
                                       : Vec2{0, std::copysign(delta, b.y - a.y)};
    wire.pts.clear();
    if (pin_a) wire.pts.push_back(a);
    wire.pts.push_back(a + move + (pin_a ? lead : Vec2{}));
    wire.pts.push_back(b + move - (pin_b ? lead : Vec2{}));
    if (pin_b) wire.pts.push_back(b);
    return true;
}

struct Edit {
    RoutedWire before, after;
};

// Imported tracks often arrive one segment per wire. Walk only selected
// degree-two joins of equal width. A branch or a closed loop is not a chain.
void join_chains(std::map<GlossItem, Edit>& edits, GlossPreview& report) {
    using Node = std::tuple<int, int, double, double>;
    std::map<Node, std::vector<GlossItem>> ends;
    const auto node = [&](GlossItem id, Vec2 p) {
        return Node{id.net, edits.at(id).before.layer, p.x, p.y};
    };
    for (const auto& [id, edit] : edits) {
        ends[node(id, edit.before.pts.front())].push_back(id);
        ends[node(id, edit.before.pts.back())].push_back(id);
    }
    const auto mate = [&](GlossItem id, Vec2 end) -> std::optional<GlossItem> {
        const auto& ids = ends.at(node(id, end));
        if (ids.size() != 2) return std::nullopt;
        const auto other = ids[0] == id ? ids[1] : ids[0];
        if (edits.at(id).before.width != edits.at(other).before.width) return std::nullopt;
        return other;
    };
    for (auto& [id, edit] : edits) {
        auto& path = edit.after.pts;
        if (path.empty()) continue;
        const bool front = mate(id, path.front()).has_value();
        if (front == mate(id, path.back()).has_value()) continue;
        if (front) std::reverse(path.begin(), path.end());
        auto current = id;
        while (const auto next = mate(current, path.back())) {
            auto& tail = edits.at(*next).after.pts;
            if (tail.empty()) break;
            if (!same(tail.front(), path.back())) std::reverse(tail.begin(), tail.end());
            const Vec2 a = path.back() - path[path.size() - 2], b = tail[1] - tail[0];
            if (std::abs(cross(a, b)) > kZeroGap || dot(a, b) < 0) --report.bend_delta;
            path.insert(path.end(), tail.begin() + 1, tail.end());
            tail.clear();
            current = *next;
        }
    }
}

bool adjust_pair(const Board& board, const RouteResult& routes, const RouterOptions& options,
                 const ResolvedPairRules& rule, int p, int n, RoutedWire& a, RoutedWire& b) {
    if (!axial(a) || !axial(b) || horizontal(a) != horizontal(b) || a.layer != b.layer ||
        (!rule.layer.empty() && board.layer_index(rule.layer) != a.layer)) return false;
    const auto along = [&](Vec2 v) { return horizontal(a) ? v.x : v.y; };
    const auto extent = [&](const RoutedWire& w) {
        return std::minmax({along(w.pts[0]), along(w.pts[1])});
    };
    const auto ea = extent(a), eb = extent(b);
    if (ea != eb || offset(a) == offset(b)) return false;

    // Solve both leg constraints in the coordinate of the pair midpoint.
    const double pitch = rule.effective_gap_um + (a.width + b.width) * 0.5;
    const double half = std::copysign(pitch * 0.5, offset(b) - offset(a));
    const auto ca = corridor(board, routes, options, a, p, n);
    const auto cb = corridor(board, routes, options, b, n, p);
    const Corridor center{std::max(ca.low + half, cb.low - half), std::min(ca.high + half, cb.high - half)};
    const double mid = center.target((offset(a) + offset(b)) * 0.5, false);
    const double first = snap(mid - half, board.units_per_um());
    const double second = snap(first + 2 * half, board.units_per_um());
    if (std::abs(std::abs(second - first) - pitch) > kZeroGap) return false;
    return shift(board, p, a, first) && shift(board, n, b, second);
}

bool set_width(const Board& board, const RouterOptions& options, int net, RoutedWire& wire,
               const ResolvedPairRules* pair) {
    const auto& spec = board.nets[net];
    double target = spec.width > 0 ? spec.width : board.default_width;
    if (pair && pair->effective_width_um > 0) target = pair->effective_width_um;
    double floor = spec.min_width, ceiling = kMaxLengthUm;
    if (options.dru_engine) {
        std::optional<double> preferred;
        for (std::size_t i = 1; i < wire.pts.size(); ++i) {
            WidthQuery query;
            query.net_idx = net;
            query.layer_idx = wire.layer;
            query.segment_um = {wire.pts[i - 1], wire.pts[i]};
            const auto rule = options.dru_engine->query_track_width(query);
            if (rule.conflict) return false;
            if (!pair && rule.opt_um) {
                if (preferred && *preferred != rule.effective_um) return false;
                preferred = rule.effective_um;
            }
            floor = std::max(floor, rule.min_um.value_or(0));
            ceiling = std::min(ceiling, rule.max_um.value_or(kMaxLengthUm));
        }
        if (preferred) target = *preferred;
    }
    if (floor > ceiling || !valid_length_um(target) || target <= 0) return false;
    wire.width = std::clamp(target, floor, ceiling);
    if (pair && wire.width != target) return false;
    return wire.width > 0 && std::abs(snap(wire.width, board.units_per_um()) - wire.width) <= kZeroGap;
}

bool present(const std::vector<std::uint8_t>& removed, std::size_t i) {
    return i >= removed.size() || !removed[i];
}

}  // namespace

std::size_t GlossPreview::adjustments() const {
    return tracks.size() + vias.size();
}

InteractiveGlossEngine::InteractiveGlossEngine(Board board, RouteResult routes, RouterOptions options,
                                               ProtectedIntent intent, const KiCadPcb* pcb,
                                               std::vector<ResolvedPairRules> pairs)
    : board_(std::move(board)), routes_(std::move(routes)), options_(std::move(options)), pairs_(std::move(pairs)) {
    if (routes_.nets.empty()) routes_.nets.resize(board_.nets.size());
    if (routes_.nets.size() != board_.nets.size()) throw std::invalid_argument("Board and route net counts differ");
    // An explicit edit can replace unlocked existing copper. Import actual
    // locks separately, including the unlocked leads owned by Item 600.
    intent.auto_protect_existing_copper = false;
    for (const auto& w : board_.fixed_wires)
        if (w.locked)
            for (std::size_t i = 1; i < w.pts.size(); ++i)
                intent.locked_segments.push_back({w.net, w.layer, w.pts[i - 1], w.pts[i]});
    for (const auto& v : board_.fixed_vias)
        if (v.locked) intent.locked_junctions.push_back({v.net, -1, v.pos, 1, false, true});
    if (pcb) {
        for (const auto& pattern : read_length_patterns(*pcb)) intent.tuned_net_names.insert(pattern.net_name);
    }
    for (const auto& pair : pairs_) {
        intent.diff_pair_net_names.insert(pair.leg_p.net_name);
        intent.diff_pair_net_names.insert(pair.leg_n.net_name);
    }
    intent_ = collect_protected_intent(board_, routes_, options_, intent, pcb);
}

GlossPreview InteractiveGlossEngine::stage(const GlossSelection& selection, bool retrace, RouteResult& trial) const {
    GlossPreview report;
    const auto refuse = [&](std::string why) {
        report.notes.push_back(std::move(why));
        return report;
    };
    const auto valid = [&](int net) { return net >= 0 && net < static_cast<int>(board_.nets.size()); };
    auto tracks = selection.tracks;
    auto vias = selection.vias;
    for (int net : selection.nets) {
        if (!valid(net)) return refuse("Unknown net in selection");
        const auto& route = routes_.nets[net];
        for (std::size_t i = 0; i < route.wires.size(); ++i) tracks.insert({net, i});
        for (std::size_t i = 0; i < route.vias.size(); ++i) vias.insert({net, i});
        if (!route.arcs.empty()) report.notes.push_back(board_.nets[net].name + ": unsupported arcs preserved");
    }
    for (std::size_t i = 0; i < board_.fixed_wires.size(); ++i) {
        const int net = board_.fixed_wires[i].net;
        if (selection.nets.contains(net) && present(routes_.fixed_wire_removed, i)) tracks.insert({net, i, true});
    }
    for (std::size_t i = 0; i < board_.fixed_vias.size(); ++i) {
        const int net = board_.fixed_vias[i].net;
        if (selection.nets.contains(net) && present(routes_.fixed_via_removed, i)) vias.insert({net, i, true});
    }
    for (const auto& part : routes_.fixed_wire_kept_parts)
        if (selection.nets.contains(part.second.net)) report.notes.push_back("Unsupported partial fixed wire preserved");

    std::map<int, const ResolvedPairRules*> paired;
    if (retrace) {
        for (const auto& pair : pairs_) {
            const int p = board_.net_index(pair.leg_p.net_name), n = board_.net_index(pair.leg_n.net_name);
            if (!std::ranges::any_of(tracks, [&](GlossItem t) { return t.net == p || t.net == n; })) continue;
            if (!pair.ok || !valid(p) || !valid(n) || p == n || paired.contains(p) || paired.contains(n) ||
                !valid_length_um(pair.effective_width_um) || !valid_length_um(pair.effective_clearance_um) ||
                !valid_length_um(pair.effective_gap_um) || pair.effective_gap_um <= 0 ||
                pair.effective_gap_um < pair.effective_clearance_um)
                return refuse("Invalid, conflicting or ambiguous differential pair rules");
            paired[p] = paired[n] = &pair;
        }
    }
    const auto guarded = [&](int net) {
        const auto& name = board_.nets[net].name;
        return protected_net(intent_, net, name) || (!paired.contains(net) &&
               (intent_.diff_pair_nets.contains(net) || intent_.diff_pair_net_names.contains(name)));
    };
    std::map<GlossItem, Edit> edits;
    for (const auto& id : tracks) {
        if (!valid(id.net)) return refuse("Unknown track net");
        const auto& name = board_.nets[id.net].name;
        const auto& route = routes_.nets[id.net];
        RoutedWire wire;
        bool locked = false;
        if (id.fixed) {
            if (id.index >= board_.fixed_wires.size() || !present(routes_.fixed_wire_removed, id.index))
                return refuse("Unknown or removed existing track");
            const auto& fw = board_.fixed_wires[id.index];
            if (fw.net != id.net) return refuse("Wrong net for existing track");
            locked = fw.locked;
            wire = {fw.layer, fw.width, fw.pts};
        } else {
            if (id.index >= route.wires.size()) return refuse("Unknown routed track");
            wire = route.wires[id.index];
        }
        if (wire.pts.size() < 2 || wire.layer < 0 || wire.layer >= static_cast<int>(board_.layers.size()) ||
            same(wire.pts.front(), wire.pts.back())) {
            report.notes.push_back(name + ": unsupported track preserved");
            continue;
        }
        const bool is_pair = paired.contains(id.net);
        for (std::size_t i = 1; i < wire.pts.size(); ++i)
            locked |= protected_run(intent_, id.net, wire.layer, wire.pts[i - 1], wire.pts[i], is_pair);
        if (locked || guarded(id.net)) {
            report.notes.push_back(name + ": protected track preserved");
            continue;
        }
        edits.emplace(id, Edit{wire, wire});
    }
    if (!retrace) join_chains(edits, report);
    for (auto& [id, edit] : edits) {
        auto& wire = edit.after;
        if (wire.pts.empty()) continue;
        const auto& name = board_.nets[id.net].name;
        const bool is_pair = paired.contains(id.net);
        if (retrace) {
            if (!set_width(board_, options_, id.net, wire, is_pair ? paired.at(id.net) : nullptr))
                return refuse(name + ": incompatible or unrepresentable width rule");
        } else {
            wire.pts = smooth(board_, id.net, wire);
        }
        if (!is_pair && axial(wire)) {
            const auto bounds = corridor(board_, routes_, options_, wire, id.net);
            const double target = bounds.target(offset(wire), !retrace);
            if (!shift(board_, id.net, wire, target)) report.notes.push_back(name + ": no room for entry leads");
        }
    }

    for (const auto& [net, rule] : paired) {
        const int p = board_.net_index(rule->leg_p.net_name), n = board_.net_index(rule->leg_n.net_name);
        if (net != p) continue;
        RoutedWire *a = nullptr, *b = nullptr;
        for (auto& [id, edit] : edits) {
            if (id.net != p && id.net != n) continue;
            auto& leg = id.net == p ? a : b;
            if (leg) return refuse("Unsupported pair with multiple selected tracks on one leg");
            leg = &edit.after;
        }
        if (!a || !b) return refuse("Both differential pair legs must be selected and editable");
        if (!adjust_pair(board_, routes_, options_, *rule, p, n, *a, *b))
            return refuse("Unsupported pair geometry or unrepresentable gap");
        // Anchored leads may be closer than the trunk even when the ordinary
        // net clearance passes. Check every segment including both fanouts.
        for (const auto& x : segments(*a)) {
            for (const auto& y : segments(*b)) {
                const double actual = dist_segment_segment(x.a, x.b, y.a, y.b) - (x.width_um + y.width_um) * 0.5;
                if (actual + kZeroGap < rule->effective_gap_um)
                    report.blockers.push_back({"Differential pair gap below target", p, n, x.a,
                                               ClearanceMeasurement{actual, y.a, x.layer}});
            }
        }
    }

    trial = routes_;
    std::set<int> touched;
    for (const auto& [id, edit] : edits) {
        if (equal_wire(edit.before, edit.after)) continue;
        auto& wires = trial.nets[id.net].wires;
        if (id.fixed) {
            trial.fixed_wire_removed.resize(board_.fixed_wires.size());
            trial.fixed_wire_removed[id.index] = 1;
            if (!edit.after.pts.empty()) wires.push_back(edit.after);
        } else {
            wires[id.index] = edit.after;
        }
        touched.insert(id.net);
        report.tracks.push_back({id, segments(edit.before), segments(edit.after)});
        measure(report, edit.before, -1);
        measure(report, edit.after, 1);
    }
    // Remove consumed routed pieces after all original indices have been used.
    for (auto it = edits.rbegin(); it != edits.rend(); ++it) {
        const auto& id = it->first;
        if (!id.fixed && it->second.after.pts.empty()) {
            auto& wires = trial.nets[id.net].wires;
            wires.erase(wires.begin() + static_cast<std::ptrdiff_t>(id.index));
        }
    }
    if (retrace) {
        for (const auto& id : vias) {
            if (!valid(id.net)) return refuse("Unknown via net");
            const auto& net = board_.nets[id.net];
            RoutedVia via;
            bool locked = false;
            if (id.fixed) {
                if (id.index >= board_.fixed_vias.size() || !present(routes_.fixed_via_removed, id.index))
                    return refuse("Unknown or removed existing via");
                const auto& fv = board_.fixed_vias[id.index];
                if (fv.net != id.net) return refuse("Wrong net for existing via");
                locked = fv.locked;
                via = {fv.padstack, fv.pos};
                if (fv.kind != ViaKind::Through || fv.layer_from >= 0 || fv.layer_to >= 0)
                    return refuse(net.name + ": unsupported via span override");
            } else {
                if (id.index >= routes_.nets[id.net].vias.size()) return refuse("Unknown routed via");
                via = routes_.nets[id.net].vias[id.index];
            }
            if (locked || guarded(id.net) || protected_run(intent_, id.net, -1, via.pos, via.pos, paired.contains(id.net))) {
                report.notes.push_back(net.name + ": protected via preserved");
                continue;
            }
            if (net.via < 0 || via.padstack == net.via) continue;
            const int count = static_cast<int>(board_.vias.size());
            if (net.via >= count || via.padstack < 0 || via.padstack >= count)
                return refuse(net.name + ": missing via padstack");
            const auto& old = board_.vias[via.padstack];
            const auto& next = board_.vias[net.via];
            if (old.kind != next.kind || resolve_via_span(board_, old) != resolve_via_span(board_, next) ||
                effective_via_span(board_, old) != effective_via_span(board_, next) ||
                !valid_length_um(next.diameter) || !valid_length_um(next.drill) ||
                next.drill <= 0 || next.drill >= next.diameter)
                return refuse(net.name + ": invalid via dimensions or changed span");
            const RoutedVia replacement{net.via, via.pos};
            if (id.fixed) {
                trial.fixed_via_removed.resize(board_.fixed_vias.size());
                trial.fixed_via_removed[id.index] = 1;
                trial.nets[id.net].vias.push_back(replacement);
            } else {
                trial.nets[id.net].vias[id.index] = replacement;
            }
            report.vias.push_back({id, via, replacement});
            touched.insert(id.net);
        }
    }
    if (touched.empty() && edits.empty()) return refuse("No eligible changes");
    const auto violations = verify_routes(board_, trial, options_);
    report.blockers.insert(report.blockers.end(), violations.begin(), violations.end());
    if (touched.empty()) return refuse("No geometry change");
    for (int net : touched) {
        if (!route_tidy_connectivity_preserved(board_, routes_, trial, net))
            report.blockers.push_back({"Lost connectivity or introduced open end", net, -1, {}});
    }
    if (report.blockers.empty()) {
        const auto session = check_ses_clearance_preservation(board_, trial);
        if (!session.ok) return refuse(session.reason);
    }
    report.accepted = report.blockers.empty();
    return report;
}

GlossPreview InteractiveGlossEngine::preview_gloss(const GlossSelection& selection) const {
    RouteResult trial;
    return stage(selection, false, trial);
}

GlossPreview InteractiveGlossEngine::preview_retrace(const GlossSelection& selection) const {
    RouteResult trial;
    return stage(selection, true, trial);
}

GlossPreview InteractiveGlossEngine::apply(const GlossSelection& selection, bool retrace) {
    RouteResult trial;
    auto report = stage(selection, retrace, trial);
    if (report.accepted) {
        undo_.push_back(std::move(routes_));
        routes_ = std::move(trial);
        redo_.clear();
    }
    return report;
}

GlossPreview InteractiveGlossEngine::apply_gloss(const GlossSelection& selection) { return apply(selection, false); }
GlossPreview InteractiveGlossEngine::apply_retrace(const GlossSelection& selection) { return apply(selection, true); }

bool InteractiveGlossEngine::undo() {
    if (undo_.empty()) return false;
    redo_.push_back(std::move(routes_));
    routes_ = std::move(undo_.back());
    undo_.pop_back();
    return true;
}

bool InteractiveGlossEngine::redo() {
    if (redo_.empty()) return false;
    undo_.push_back(std::move(routes_));
    routes_ = std::move(redo_.back());
    redo_.pop_back();
    return true;
}

}  // namespace kr
