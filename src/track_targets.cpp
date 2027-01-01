// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/track_targets.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <sstream>
#include <stdexcept>

#include "existing.hpp"
#include "kr/route_tidy.hpp"
#include "obstacles.hpp"

namespace kr::detail {
namespace {
using Targets = std::vector<TrackTarget>;

void require_floor(const TrackTarget& t, double floor) {
    if (t.nominal_um >= floor) return;
    std::ostringstream message;
    message.imbue(std::locale::classic());
    message << t.name << " nominal value is below the minimum of "
            << std::setprecision(std::numeric_limits<double>::max_digits10) << floor << " um";
    throw TrackTargetError(message.str());
}

double session_width(const Board& b, double width) {
    const auto floor = apply_width_floors_and_ses_ceil(width, 0, 0, b.units_per_um());
    if (!floor.resolved) throw TrackTargetError(floor.unresolved_reason);
    return floor.encoded_um;
}

double design_width(const Board& b, int n) {
    const auto& net = b.nets[n];
    return std::max(net.min_width, net.width > 0 ? net.width : b.default_width);
}

struct Rules {
    const Board& board;
    const Targets& targets;
    PolicyContext policy;
    std::map<std::string, std::vector<uint8_t>> members;

    Rules(const Board& b, const Targets& ts, PolicyContext context)
        : board(b), targets(ts), policy(std::move(context)) {
        for (const auto& t : targets)
            for (const auto* pattern : {&t.net_class, &t.other_class})
                if (!pattern->empty() && !members.contains(*pattern))
                    members.emplace(*pattern, policy.class_members(board, *pattern));
    }

    bool matches(int n, const std::string& pattern) const {
        return n >= 0 && members.at(pattern)[n];
    }

    bool pair(const TrackTarget& t, int a, int b) const {
        return a != b && ((matches(a, t.net_class) && matches(b, t.other_class)) ||
                          (matches(b, t.net_class) && matches(a, t.other_class)));
    }

    // Resolve all rules for the actual objects, irrespective of selector order.
    double pair_floor(int a, int b) const {
        double floor = policy.pair_hard_clearance(a, b);
        for (const auto& t : targets)
            if (t.kind == "pair" && pair(t, a, b)) floor = std::max(floor, t.minimum_um);
        return floor;
    }

    // A native pad floor can refer to an offset pad without a pin number.
    double pad_floor(const Pad& pad, int layer) const {
        double floor = 0;
        for (const auto& t : targets)
            if (t.kind == "part" && glob_match(t.part, pad.ref)) floor = std::max(floor, t.minimum_um);
        for (const auto& extra : board.pad_clearances) {
            if (extra.net != pad.net || extra.floor <= floor) continue;
            for (const auto& c : extra.copper) {
                if (layer >= 0 && c.layer >= 0 && c.layer != layer) continue;
                for (const auto& p : pad.copper) {
                    if (layer >= 0 && p.layer >= 0 && p.layer != layer) continue;
                    if (p.layer >= 0 && c.layer >= 0 && p.layer != c.layer) continue;
                    if (dist_shape_shape(c.shape, p.shape) <= kZeroGap) floor = extra.floor;
                }
            }
        }
        return floor;
    }

    bool on_layer(const TrackTarget& t, int l) const {
        if (!t.layer.empty() && t.layer != board.layers[l].name) return false;
        return t.area.empty() || (policy.dru_active && policy.board_to_dru_layer[l] >= 0 &&
                                   policy.dru->has_rule_area(t.area, policy.board_to_dru_layer[l]));
    }

    double width_floor(const TrackTarget& t, int n) const {
        return policy.is_neckdown_forbidden(n) ? t.nominal_um : t.minimum_um;
    }

    // A track-to-track query misses native rules that name a pad or a footprint.
    double native_pad_floor(int n, const Pad& pad, int layer, const Shape* track = nullptr) const {
        if (!policy.dru_active) return 0;
        ClearanceQuery q;
        q.net_a = policy.board_to_dru_net[n];
        q.net_b = pad.net < 0 ? -1 : policy.board_to_dru_net[pad.net];
        q.footprint_ref_b = pad.ref;
        q.point_b_um = PolicyContext::to_kicad(pad.pos);
        if (track) q.segment_um = std::pair{PolicyContext::to_kicad(track->a), PolicyContext::to_kicad(track->b)};
        int layers = 0;
        for (int l = 0; l < policy.nl; ++l) layers += pad.on_layer(l);
        q.type_b = layers > 1 || board.forbid_via_in_pad ? DruItemType::PTH : DruItemType::Pad;
        double floor = 0;
        for (int l = 0; l < policy.nl; ++l) {
            if ((layer >= 0 && l != layer) || !pad.on_layer(l)) continue;
            q.layer_idx = policy.board_to_dru_layer[l];
            if (q.layer_idx >= 0) floor = std::max(floor, policy.dru->query_clearance(q).effective_um);
        }
        return floor;
    }

    void validate(const RouterOptions& opt) const {
        if (opt.power_width_fallback || opt.escalation.mode != EscalationMode::StrictSizes)
            throw TrackTargetError("Track targets require strict sizes without power width fallback");
        if (opt.topological_cdt || opt.arc_fillets || opt.tangent_paths)
            throw TrackTargetError("Track targets require straight track segments");
        const int count = static_cast<int>(board.nets.size());
        auto raw = opt;
        raw.clearance_margin_um = 0;
        auto clearance = [&](int n) { return net_clearance(board, n, raw); };
        double edge = opt.edge_clearance_um;
        for (const auto& t : targets)
            if (t.kind == "edge") edge = std::max(edge, t.minimum_um);
        // A pair target covers every pad on both nets. A part target only
        // affects tracks beside that part, never the gap between two tracks.
        std::vector<std::vector<const Pad*>> pads(count);
        for (const auto& pad : board.pads)
            if (pad.net >= 0) pads[pad.net].push_back(&pad);
        auto check_pad = [&](const TrackTarget& t, int n, const Pad& pad) {
            require_floor(t, std::max({clearance(n), clearance(pad.net), pair_floor(n, pad.net),
                                       pad_floor(pad, -1), native_pad_floor(n, pad, -1)}));
        };
        for (const auto& t : targets) {
            bool found = false;
            if (t.kind == "edge") {
                require_floor(t, edge);
                found = !board.boundaries.empty();
            } else if (t.kind == "part") {
                for (const auto& pad : board.pads) {
                    if (!glob_match(t.part, pad.ref)) continue;
                    found = true;
                    require_floor(t, std::max(clearance(pad.net), pad_floor(pad, -1)));
                    for (int n = 0; n < count; ++n)
                        if (n != pad.net) check_pad(t, n, pad);
                }
            } else if (t.kind == "pair") {
                for (int a = 0; a < count; ++a) {
                    if (!matches(a, t.net_class)) continue;
                    for (int b = 0; b < count; ++b) {
                        if (a == b || !matches(b, t.other_class)) continue;
                        found = true;
                        require_floor(t, std::max({clearance(a), clearance(b), pair_floor(a, b)}));
                        for (const auto* pad : pads[b]) check_pad(t, a, *pad);
                        for (const auto* pad : pads[a]) check_pad(t, b, *pad);
                        if (!policy.dru_active) continue;
                        for (int layer : policy.board_to_dru_layer) {
                            if (layer < 0) continue;
                            ClearanceQuery q;
                            q.net_a = policy.board_to_dru_net[a];
                            q.net_b = policy.board_to_dru_net[b];
                            q.layer_idx = layer;
                            if (q.net_a < 0 || q.net_b < 0) continue;
                            require_floor(t, policy.dru->query_clearance(q).effective_um);
                            std::swap(q.net_a, q.net_b);
                            require_floor(t, policy.dru->query_clearance(q).effective_um);
                        }
                    }
                }
            } else {
                for (int n = 0; n < count; ++n) {
                    if (!matches(n, t.net_class)) continue;
                    for (int l = 0; l < static_cast<int>(board.layers.size()); ++l) {
                        if (!on_layer(t, l)) continue;
                        found = true;
                        double floor = design_width(board, n);
                        for (const auto& other : targets) {
                            if (other.kind != "width" || !matches(n, other.net_class) || !on_layer(other, l)) continue;
                            if (!t.area.empty() && !other.area.empty() && &t != &other &&
                                !policy.dru->rule_areas_overlap(t.area, other.area, policy.board_to_dru_layer[l])) continue;
                            floor = std::max(floor, width_floor(other, n));
                        }
                        require_floor(t, floor);
                        if (policy.dru_active && policy.board_to_dru_net[n] >= 0 && policy.board_to_dru_layer[l] >= 0) {
                            const auto rule = policy.dru->query_track_width({policy.board_to_dru_net[n],
                                policy.board_to_dru_layer[l], DruItemType::Track, {}, {}});
                            require_floor(t, rule.min_um.value_or(0));
                            if (rule.conflict || (rule.max_um && session_width(board, t.nominal_um) > *rule.max_um))
                                throw TrackTargetError(t.name + " conflicts with " + rule.source_name);
                        }
                    }
                }
            }
            if (!found) throw TrackTargetError(t.name + " does not match the board");
        }
    }

    // The router negotiates both sides of each pair together. Only the stage copy
    // gets the extra floors. Local width rules apply to the actual layer and area.
    void apply(Board& b, RouterOptions& opt, bool wide, bool spacious) const {
        for (const auto& t : targets) {
            const double gap = spacious ? t.nominal_um : t.minimum_um;
            if (t.kind == "pair") {
                opt.keep_away_rules.push_back({t.name, {KeepAwaySelector::Kind::Class, t.net_class},
                                              {KeepAwaySelector::Kind::Class, t.other_class}, gap, 0, 0});
            } else if (t.kind == "part") {
                for (const auto& pad : b.pads)
                    if (glob_match(t.part, pad.ref)) b.pad_clearances.push_back({{}, pad.net, gap, pad.copper, {}});
            } else if (t.kind == "edge") {
                opt.edge_clearance_um = std::max(opt.edge_clearance_um, gap);
            } else {
                for (int n = 0; n < static_cast<int>(b.nets.size()); ++n) {
                    if (!matches(n, t.net_class)) continue;
                    auto& net = b.nets[n];
                    double floor = design_width(board, n);
                    if (t.area.empty() && (t.layer.empty() || b.layers.size() == 1))
                        floor = std::max(floor, wide ? t.nominal_um : width_floor(t, n));
                    net.min_width = std::max(net.min_width, session_width(b, floor));
                    net.width = std::max(net.width, net.min_width);
                }
            }
        }
    }

    struct Width {
        const TrackTarget* target = nullptr;
        double minimum = 0;
    };

    Width width(int n, int layer, Vec2 a, Vec2 b, double current_floor) const {
        Width w{nullptr, std::max(design_width(board, n), current_floor)};
        const TrackTarget* lowest = nullptr;
        const auto ka = PolicyContext::to_kicad(a), kb = PolicyContext::to_kicad(b);
        for (const auto& t : targets) {
            if (t.kind != "width" || !matches(n, t.net_class)) continue;
            if (!t.layer.empty() && t.layer != board.layers[layer].name) continue;
            if (!t.area.empty() && (policy.board_to_dru_layer[layer] < 0 ||
                !policy.dru->segment_intersects_rule_area(ka, kb, t.area, policy.board_to_dru_layer[layer]))) continue;
            w.minimum = std::max(w.minimum, width_floor(t, n));
            if (!lowest || t.nominal_um < lowest->nominal_um) lowest = &t;
            if (!w.target || t.nominal_um > w.target->nominal_um) w.target = &t;
        }
        if (!w.target) return w;
        if (policy.dru_active && policy.board_to_dru_net[n] >= 0 && policy.board_to_dru_layer[layer] >= 0) {
            const auto rule = policy.dru->query_track_width({policy.board_to_dru_net[n], policy.board_to_dru_layer[layer],
                                                            DruItemType::Track, {}, std::pair{ka, kb}});
            require_floor(*lowest, rule.min_um.value_or(0));
            w.minimum = std::max(w.minimum, rule.min_um.value_or(0));
            if (rule.conflict || (rule.max_um && session_width(board, w.target->nominal_um) > *rule.max_um))
                throw TrackTargetError(w.target->name + " conflicts with " + rule.source_name);
        }
        if (w.minimum > session_width(board, w.target->nominal_um))
            require_floor(*w.target, w.minimum);
        return w;
    }
};

Board copper_board(const Board& b, const RouteResult& r, const RouterOptions& opt) {
    Board copper = board_as_written(b, r);
    if (opt.obstacle_zones) {
        const auto first = copper.keepouts.size();
        build_obstacle_zone_keepouts(b, b.planes.size(), copper.keepouts);
        for (auto i = first; i < copper.keepouts.size(); ++i)
            if (copper.keepouts[i].allowed_net >= 0) copper.keepouts[i].kind = Keepout::Kind::All;
    }
    for (int n = 0; n < static_cast<int>(r.nets.size()); ++n) {
        for (const auto& via : r.nets[n].vias) copper.fixed_vias.push_back({n, via.padstack, via.pos});
        for (const auto& w : r.nets[n].wires) copper.fixed_wires.push_back({n, w.layer, w.width, w.pts});
    }
    return copper;
}

// Check whole runs first. At a constriction, split only on session ticks.
// No centerline moves. A round end cap must fit at each width transition.
void restore_widths(const Rules& rules, const Board& b, const RouterOptions& opt, RouteResult& r,
                    std::vector<TrackShortfall>& rows) {
    const auto intent = collect_protected_intent(b, r, opt);
    const double upu = b.units_per_um();
    const auto before = r;
    for (int n = 0; n < static_cast<int>(r.nets.size()); ++n) {
        auto& nr = r.nets[n];
        const auto& name = b.nets[n].name;
        if (std::none_of(rules.targets.begin(), rules.targets.end(), [&](const auto& t) {
            return t.kind == "width" && rules.matches(n, t.net_class);
        })) continue;
        double electrical = 0;
        for (const auto& e : r.current_sizing.entries) {
            if (e.net != name || !e.has_declared_current || e.routing_choice != "trace") continue;
            // required_width_um includes the trial's nominal width. Use the
            // governing layer's current demand alone to check overlapping targets.
            const int layer = b.layer_index(e.governing_layer);
            if (layer < 0 || e.required_width_um <= 0) throw TrackTargetError(name + " has no electrical width");
            CurrentSizingConfig cfg;
            cfg.delta_t_c = e.temp_rise_c;
            cfg.ambient_temp_c = e.ambient_temp_c;
            const bool outer = layer == 0 || layer + 1 == static_cast<int>(b.layers.size());
            const auto demand = required_width_um(e.declared_current_a, e.copper_thickness_um, outer, cfg);
            if (!demand.resolved) throw TrackTargetError(name + ": " + demand.unresolved_reason);
            electrical = std::max(electrical, session_width(b, demand.width_um));
            for (const auto& t : rules.targets)
                if (t.kind == "width" && rules.matches(n, t.net_class) &&
                    t.nominal_um < electrical)
                    throw TrackTargetError(t.name + " is below the electrical width of " + name);
        }
        if (nr.wires.empty()) continue;
        const auto touches = [n](const auto& items) {
            return std::any_of(items.begin(), items.end(), [n](const auto& s) { return s.net == n || s.net < 0; });
        };
        const bool guarded = intent.locked_net_names.contains(name) || intent.locked_nets.contains(n) ||
                             intent.diff_pair_nets.contains(n) || touches(intent.coupled_pair_segments) ||
                             touches(intent.locked_segments) || touches(intent.locked_junctions) ||
                             rules.policy.is_sense_tap_net(n);
        std::optional<Board> copper;
        std::optional<StaticChecker> checker;
        std::vector<RoutedWire> wires;
        bool changed = false;
        for (const auto& w : nr.wires) {
            if (w.pts.empty()) {
                wires.push_back(w);
                continue;
            }
            if (w.pts.size() == 1) {
                const auto value = rules.width(n, w.layer, w.pts[0], w.pts[0], electrical);
                if (value.target && w.width < value.target->nominal_um)
                    throw TrackTargetError(value.target->name + " has no straight segment on " + name);
                wires.push_back(w);
                continue;
            }
            const auto first = wires.size();
            const auto first_row = rows.size();
            for (std::size_t i = 1; i < w.pts.size(); ++i) {
                const Vec2 a = w.pts[i - 1], z = w.pts[i];
                const double length = norm(z - a);
                if (length <= kZeroGap) continue;
                // A straight run across a named area can have a different floor
                // on either side. Inspect every grid interval touched by the area.
                const bool local = std::any_of(rules.targets.begin(), rules.targets.end(), [&](const auto& t) {
                    return !t.area.empty() && rules.matches(n, t.net_class);
                });
                const auto whole = local ? Rules::Width{} : rules.width(n, w.layer, a, z, electrical);
                const bool split = local || (whole.target && w.width < whole.target->nominal_um);
                const double step = std::max(1.0 / upu, r.grid_um);
                const int count = split && !guarded ? static_cast<int>(std::clamp(std::ceil(length / step), 1., 100000.)) : 1;
                Vec2 start = a;
                bool first_piece = true;
                for (int j = 1; j <= count; ++j) {
                    Vec2 end = z;
                    if (j < count) {
                        end = a + (z - a) * (static_cast<double>(j) / count);
                        end = {std::round(end.x * upu) / upu, std::round(end.y * upu) / upu};
                    }
                    if (norm(end - start) <= kZeroGap) continue;
                    const auto value = count == 1 && !local ? whole : rules.width(n, w.layer, start, end, electrical);
                    double width = w.width;
                    if (value.target) {
                        const auto& t = *value.target;
                        if (!guarded && width < t.nominal_um) {
                            if (!checker) {
                                copper.emplace(copper_board(b, r, opt));
                                checker.emplace(*copper, with_margin(opt));
                            }
                            const double nominal = session_width(b, t.nominal_um);
                            if (checker->clear(n, w.layer, false, Shape::capsule(start, end, nominal / 2), 0))
                                width = nominal;
                            else if (width < value.minimum)
                                width = session_width(b, value.minimum);
                        }
                        if (width < value.minimum)
                            throw TrackTargetError(t.name + " cannot meet the width minimum on " + name);
                        if (width < t.nominal_um) {
                            if (rows.size() > first_row && rows.back().rule == t.name && rows.back().actual_um == width &&
                                rows.back().minimum_um == value.minimum && norm(rows.back().end - start) <= kZeroGap &&
                                std::abs(cross(rows.back().end - rows.back().start, end - start)) <= kZeroGap)
                                rows.back().end = end;
                            else
                                rows.push_back({t.name, t.kind, name, {}, b.layers[w.layer].name, start, end,
                                                value.minimum, t.nominal_um, width});
                        }
                    }
                    changed |= width != w.width;
                    if (wires.size() == first || wires.back().width != width)
                        wires.push_back({w.layer, width, {start, end}});
                    else if (first_piece)
                        wires.back().pts.push_back(end);
                    else
                        wires.back().pts.back() = end;
                    first_piece = false;
                    start = end;
                }
            }
        }
        if (changed) {
            nr.wires = std::move(wires);
            if (!route_tidy_connectivity_preserved(b, before, r, n))
                throw TrackTargetError("Track width change disconnects " + name);
        }
    }
}

// Split the centerline at the offset boundary of the obstacle. A polygon
// contributes one capsule per edge. A window also contributes its inner rim.
void gap_cuts(Vec2 a, Vec2 b, const Shape& s, double radius, std::vector<double>& cuts) {
    if (s.kind == Shape::Kind::Polygon) {
        for (std::size_t i = 0; i < s.pts.size(); ++i)
            split_round_boundary(a, b, Shape::capsule(s.pts[i], s.pts[(i + 1) % s.pts.size()], radius), cuts);
    } else {
        Shape expanded = s;
        expanded.r += radius;
        split_round_boundary(a, b, expanded, cuts);
    }
    for (const auto& hole : s.holes) gap_cuts(a, b, hole, radius, cuts);
}

void measure_gaps(const Rules& rules, const Board& b, const RouterOptions& opt, const RouteResult& r,
                  std::vector<TrackShortfall>& rows) {
    double reach = 0;
    for (const auto& t : rules.targets)
        if (t.kind != "width") reach = std::max(reach, t.nominal_um);
    if (!reach) return;
    auto raw = opt;
    raw.clearance_margin_um = 0;
    const auto copper = copper_board(b, r, opt);
    const auto obstacles = build_static_items(copper, raw);
    std::vector<Box> boxes;
    for (const auto& item : obstacles) boxes.push_back(item.shape.bbox());
    SpatialIndex index;
    index.build(boxes, 2000);
    for (int n = 0; n < static_cast<int>(r.nets.size()); ++n) {
        for (const auto& w : r.nets[n].wires) {
            for (std::size_t k = 1; k < w.pts.size(); ++k) {
                const Vec2 a = w.pts[k - 1], z = w.pts[k];
                if (norm(z - a) <= kZeroGap) continue;
                const auto track = Shape::capsule(a, z, w.width / 2);
                index.query(track.bbox().inflated(reach + opt.clearance_margin_um), [&](int j) {
                    const auto& item = obstacles[j];
                    if (item.net == n || (item.layer >= 0 && item.layer != w.layer) ||
                        item.pad_hole || item.drill > 0 || item.pad_clearance_index >= 0) return;
                    const bool edge = item.kind == StaticItem::Kind::Edge;
                    if (!edge && item.kind != StaticItem::Kind::Pad && item.kind != StaticItem::Kind::FixedCopper) return;
                    const auto& s = item.shape;
                    const Pad* pad = item.pad_index < 0 ? nullptr : &b.pads[item.pad_index];
                    for (const auto& t : rules.targets) {
                        if (t.kind == "width") continue;
                        if (t.kind == "edge" && !edge) continue;
                        if (t.kind == "pair" && !rules.pair(t, n, item.net)) continue;
                        if (t.kind == "part" && (!pad || !glob_match(t.part, pad->ref))) continue;
                        double floor = std::max(t.minimum_um, item.clearance);
                        if (pad) floor = std::max({floor, rules.pad_floor(*pad, w.layer),
                                                  rules.native_pad_floor(n, *pad, w.layer, &track)});
                        if (!edge) {
                            const auto type = static_item_dru_type(item.kind, item.multilayer, item.is_fixed_via, 0, false);
                            floor = std::max({floor, rules.pair_floor(n, item.net), net_clearance(b, n, raw),
                                rules.policy.effective_pair_clearance_span(
                                n, item.net, w.layer, w.layer, track, s, net_clearance(b, n, raw), 0,
                                DruItemType::Track, type)});
                        }
                        require_floor(t, floor);
                        const double radius = t.nominal_um + track.r;
                        const double distance = dist_segment_shape(a, z, s);
                        if (pad && distance + kZeroGap < floor + track.r + opt.clearance_margin_um)
                            throw TrackTargetError(t.name + " violates the clearance margin at " + pad->ref);
                        if (distance >= radius - kZeroGap) continue;
                        const std::string other = pad ? pad->ref + "-" + pad->pin :
                                                  edge ? "Edge.Cuts" : b.nets[item.net].name;
                        std::vector<double> cuts{0, 1};
                        gap_cuts(a, z, s, radius, cuts);
                        std::sort(cuts.begin(), cuts.end());
                        const auto first_row = rows.size();
                        for (std::size_t i = 1; i < cuts.size(); ++i) {
                            const Vec2 from = a + (z - a) * cuts[i - 1], to = a + (z - a) * cuts[i];
                            if (norm(to - from) <= kZeroGap ||
                                dist_point_shape((from + to) * 0.5, s) >= radius - kZeroGap) continue;
                            const double gap = dist_segment_shape(from, to, s) - track.r;
                            if (gap + kZeroGap < floor)
                                throw TrackTargetError(t.name + " violates the minimum clearance to " + other);
                            if (rows.size() > first_row && norm(rows.back().end - from) <= kZeroGap) {
                                rows.back().end = to;
                                rows.back().actual_um = std::min(rows.back().actual_um, gap);
                            } else {
                                rows.push_back({t.name, t.kind, b.nets[n].name, other, b.layers[w.layer].name,
                                                from, to, floor, t.nominal_um, gap});
                            }
                        }
                    }
                });
            }
        }
    }
}
}  // namespace

RouteResult route_with_targets(const Board& board, const RouterOptions& options, const Targets& targets,
                               std::vector<TrackShortfall>& shortfalls) {
    const Rules rules{board, targets, PolicyContext::build(board, with_margin(options))};
    rules.validate(options);
    Board minimum = board;
    RouterOptions strict = options;
    if (strict.time_limit_s > 0 && !strict.time_limit_start) strict.time_limit_start = router_clock_now(strict);
    rules.apply(minimum, strict, false, false);
    const bool widths = std::any_of(targets.begin(), targets.end(), [](const auto& t) { return t.kind == "width"; });
    const bool gaps = std::any_of(targets.begin(), targets.end(), [](const auto& t) { return t.kind != "width"; });
    RouteResult best;
    long long expansions = 0, searches = 0;
    // Keep the first complete route. On a tie keep the stronger joint trial.
    for (int pass = 0; pass < 4; ++pass) {
        if ((!widths && (pass & 1)) || (!gaps && (pass & 2))) continue;
        Board stage = board;
        auto opt = options;
        opt.time_limit_start = strict.time_limit_start;
        rules.apply(stage, opt, !(pass & 1), !(pass & 2));
        auto trial = route_board(stage, opt);
        expansions += trial.expansions;
        searches += trial.searches;
        const bool stopped = trial.stopped_early;
        const auto phase = trial.time_limit_phase;
        if (!pass || trial.connections_routed > best.connections_routed) best = std::move(trial);
        if (stopped) {
            best.stopped_early = true;
            best.time_limit_phase = phase;
            break;
        }
        if (best.connections_routed == best.connections) break;
    }
    best.expansions = expansions;
    best.searches = searches;
    if (widths) restore_widths(rules, minimum, strict, best, shortfalls);
    if (const auto errors = verify_routes(minimum, best, strict); !errors.empty())
        throw TrackTargetError("Track targets failed verification. " + errors.front().what);
    measure_gaps(rules, minimum, strict, best, shortfalls);
    return best;
}
}  // namespace kr::detail
