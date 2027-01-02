// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/pour_island_bridge.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <tuple>

#include "existing.hpp"
#include "kr/power_planes.hpp"
#include "obstacles.hpp"

namespace kr {
namespace {

struct Contact {
    LayerSpan span;
    Shape shape;
    int node;
};

int fill_layer(const Board& board, const KiCadPcb& pcb, const KiCadFilledPolygon& fill) {
    const auto* layer = pcb.find_layer(fill.layer);
    const int index = layer ? layer->copper_order : board.layer_index(fill.layer);
    if (index < 0 || index >= static_cast<int>(board.layers.size()) || fill.pts_um.size() < 3)
        throw std::invalid_argument("Invalid refill polygon on " + fill.layer);
    return index;
}

Shape fill_shape(const KiCadFilledPolygon& fill) {
    auto points = fill.pts_um;
    for (auto& p : points) p.y = -p.y;
    return Shape::polygon(std::move(points));
}

std::vector<PourIsland> components(const Board& board, const NetRoute& route, int net,
                                   const KiCadPcb& pcb) {
    std::vector<int> parent;
    auto node = [&] {
        int id = static_cast<int>(parent.size());
        parent.push_back(id);
        return id;
    };
    auto root = [&](int i) {
        while (i != parent[i]) {
            parent[i] = parent[parent[i]];
            i = parent[i];
        }
        return i;
    };
    auto join = [&](int a, int b) { parent[root(a)] = root(b); };

    std::vector<Contact> copper;
    std::map<int, int> pads;
    const Net& rail = board.nets[net];
    for (int pi : rail.pads) {
        const Pad& pad = board.pads.at(pi);
        if (board.pad_place(pad) != PadPlace::OnBoard) continue;
        pads[pi] = node();
        for (const auto& c : pad.copper) copper.push_back({{c.layer, c.layer}, c.shape, pads[pi]});
    }
    auto wire = [&](const auto& w) {
        const int id = node();
        if (w.pts.size() == 1)
            copper.push_back({{w.layer, w.layer}, Shape::circle(w.pts.front(), w.width / 2), id});
        for (std::size_t i = 1; i < w.pts.size(); ++i)
            copper.push_back({{w.layer, w.layer}, Shape::capsule(w.pts[i - 1], w.pts[i], w.width / 2), id});
    };
    for (const auto& w : board.fixed_wires)
        if (w.net == net) wire(w);
    for (const auto& w : route.wires) wire(w);
    for (const auto& v : board.fixed_vias) {
        if (v.net != net) continue;
        const auto& ps = board.vias.at(v.padstack);
        const bool custom = v.layer_from >= 0 || v.layer_to >= 0 || v.kind != ViaKind::Through;
        copper.push_back({custom ? resolve_via_span(board, v) : effective_via_span(board, ps),
                          Shape::circle(v.pos, ps.diameter / 2), node()});
    }
    for (const auto& v : route.vias) {
        const auto& ps = board.vias.at(v.padstack);
        copper.push_back({effective_via_span(board, ps), Shape::circle(v.pos, ps.diameter / 2), node()});
    }
    const auto first_fill = copper.size();
    for (const auto& zone : pcb.zones) {
        if (zone.is_keepout || zone.net_name != rail.name) continue;
        for (const auto& fill : zone.filled_polygons) {
            const int layer = fill_layer(board, pcb, fill);
            copper.push_back({{layer, layer}, fill_shape(fill), node()});
        }
    }

    std::vector<Box> boxes;
    for (const auto& c : copper) boxes.push_back(c.shape.bbox());
    detail::SpatialIndex index;
    index.build(boxes, 2000);
    for (int i = 0; i < static_cast<int>(copper.size()); ++i) {
        const auto& a = copper[i];
        index.query(boxes[i].inflated(kZeroGap), [&](int j) {
            const auto& b = copper[j];
            if (j < i && root(a.node) != root(b.node) && spans_overlap(a.span, b.span) &&
                shapes_connect(a.shape, b.shape))
                join(a.node, b.node);
        });
    }
    // Do not replace an arc with the chord between its ends.
    std::vector<std::pair<int, KiCadArc>> arcs;
    for (const auto& a : route.arcs) {
        KiCadArc arc;
        arc.start_um = a.start;
        arc.mid_um = a.mid;
        arc.end_um = a.end;
        arc.width_um = a.width;
        const int id = node();
        for (const auto& c : copper)
            if (spans_overlap(c.span, {a.layer, a.layer}) && arc.distance_to_shape_um(c.shape) < a.width / 2 - kZeroGap)
                join(id, c.node);
        for (std::size_t i = 0; i < arcs.size(); ++i)
            if (route.arcs[i].layer == a.layer &&
                arc.arc_distance_um(arcs[i].second) < (a.width + route.arcs[i].width) / 2 - kZeroGap)
                join(id, arcs[i].first);
        arcs.emplace_back(id, arc);
    }

    // Visit pads in board order, independent of union roots and polygon order.
    std::vector<PourIsland> out;
    std::map<int, std::size_t> group;
    auto island = [&](int id) -> PourIsland& {
        const auto [it, fresh] = group.emplace(root(id), out.size());
        if (fresh) out.emplace_back();
        return out[it->second];
    };
    for (auto [pi, id] : pads) island(id).pads.push_back(pi);
    for (auto i = first_fill; i < copper.size(); ++i) {
        auto& c = copper[i];
        island(c.node).fills.push_back({c.span.from, std::move(c.shape)});
    }
    return out;
}

struct Sizing {
    std::vector<double> widths;
    int count = 0;  // Number of parallel barrels at each end. Zero disables transfers.
    std::string cause;
};

Sizing size_bridge(const Board& board, const RouterOptions& opt, int net) {
    const Net& rail = board.nets[net];
    const auto plan = plan_net_width_steps(board, net, opt);
    if (!plan.unresolved_reasons.empty()) return {{}, 0, plan.unresolved_reasons.front()};
    const auto floor = apply_width_floors_and_ses_ceil(
        rail.width > 0 ? rail.width : board.default_width, rail.min_width, 0, board.units_per_um());
    if (!floor.resolved) return {{}, 0, floor.unresolved_reason};
    Sizing sizes;
    sizes.widths.assign(board.layers.size(), floor.encoded_um);
    for (const auto& branch : plan.branches) {
        for (std::size_t i = 0; i < sizes.widths.size(); ++i) {
            const auto& step = branch.per_layer.at(i);
            if (!step.resolved) {
                sizes.widths[i] = 0;
                sizes.cause = step.unresolved_reason;
            } else if (sizes.widths[i] > 0) {
                sizes.widths[i] = std::max(sizes.widths[i], step.required_width_um);
            }
        }
    }
    if (std::none_of(sizes.widths.begin(), sizes.widths.end(), [](double w) { return w > 0; }))
        return sizes;
    if (rail.via < 0 || rail.via >= static_cast<int>(board.vias.size()))
        return {sizes.widths, 0, "The net has no via padstack."};
    const auto& via = board.vias[rail.via];
    if (via.kind != ViaKind::Through || via.drill <= 0 || via.diameter <= via.drill ||
        !effective_via_span(board, via).is_full_through(static_cast<int>(board.layers.size())))
        return {sizes.widths, 0, "The net has no usable through via."};
    const auto spec = make_via_barrel_spec(build_effective_stackup(board, opt), board.layers.front().name,
                                           board.layers.back().name, via.drill);
    sizes.count = 1;
    for (const auto& branch : plan.branches) {
        CurrentSizingConfig cfg;
        cfg.delta_t_c = branch.temp_rise_c;
        cfg.ambient_temp_c = branch.ambient_temp_c;
        const auto count = required_via_count(branch.current_a, spec, cfg, 0.85);
        if (!count.resolved) return {sizes.widths, 0, count.unresolved_reason};
        sizes.count = std::max(sizes.count, count.required_vias);
    }
    return sizes;
}

struct Site {
    int layer;
    Vec2 pos;
    const Shape* fill;
};

Vec2 snap(Vec2 p, double ticks) {
    return {std::round(p.x * ticks) / ticks, std::round(p.y * ticks) / ticks};
}

std::vector<Site> sites(const Board& b, const PourIsland& island) {
    std::vector<Site> out;
    for (int pi : island.pads) {
        const auto& pad = b.pads[pi];
        for (int l = 0; l < static_cast<int>(b.layers.size()); ++l)
            if (pad.on_layer(l)) out.push_back({l, snap(pad.pos, b.units_per_um()), nullptr});
    }
    // Interior points permit a transfer away from the SMD pads. Test the
    // actual polygon, including the slits around holes, after SES rounding.
    for (const auto& f : island.fills) {
        const Box box = f.shape.bbox();
        for (double x : {0.25, 0.5, 0.75})
            for (double y : {0.25, 0.5, 0.75}) {
                const Vec2 p = snap({box.x0 + x * (box.x1 - box.x0), box.y0 + y * (box.y1 - box.y0)},
                                    b.units_per_um());
                if (point_in_shape(p, f.shape)) out.push_back({f.layer, p, &f.shape});
            }
    }
    auto key = [](const Site& s) { return std::tuple{s.fill != nullptr, s.layer, s.pos.x, s.pos.y}; };
    std::sort(out.begin(), out.end(), [&](const Site& a, const Site& c) { return key(a) < key(c); });
    return out;
}

double box_point_dist2(const Box& box, Vec2 p) {
    const double dx = p.x < box.x0 ? (box.x0 - p.x) : (p.x > box.x1 ? (p.x - box.x1) : 0.0);
    const double dy = p.y < box.y0 ? (box.y0 - p.y) : (p.y > box.y1 ? (p.y - box.y1) : 0.0);
    return dx * dx + dy * dy;
}

// Deterministic gap-proximate sites: existing vias already touching the island plus
// board-aligned interior fill samples facing the target island's pads/fills.
std::vector<Site> local_gap_sites(const Board& written, const RouteResult& current, int net,
                                  const PourIsland& island, const PourIsland& other) {
    std::vector<Box> other_boxes;
    for (int pi : other.pads)
        for (const auto& c : written.pads[pi].copper) other_boxes.push_back(c.shape.bbox());
    for (const auto& f : other.fills) other_boxes.push_back(f.shape.bbox());
    if (other_boxes.empty()) return {};

    auto dist2_to_other = [&](Vec2 p) {
        double best = 1e30;
        for (const auto& bx : other_boxes) best = std::min(best, box_point_dist2(bx, p));
        return best;
    };

    std::vector<Site> out;
    for (int pi : island.pads) {
        const auto& pad = written.pads[pi];
        for (int l = 0; l < static_cast<int>(written.layers.size()); ++l)
            if (pad.on_layer(l)) out.push_back({l, snap(pad.pos, written.units_per_um()), nullptr});
    }
    auto add_via_if_in_island = [&](const LayerSpan& span, Vec2 pos, double radius) {
        const Shape disc = Shape::circle(pos, radius);
        bool touches = false;
        for (const auto& f : island.fills) {
            if (spans_overlap(span, {f.layer, f.layer}) && shapes_connect(disc, f.shape)) {
                touches = true;
                break;
            }
        }
        if (!touches) return;
        const Vec2 sp = snap(pos, written.units_per_um());
        for (int l = span.from; l <= span.to && l < static_cast<int>(written.layers.size()); ++l)
            if (l >= 0) out.push_back({l, sp, nullptr});
    };
    for (const auto& v : written.fixed_vias) {
        if (v.net != net) continue;
        const auto& ps = written.vias.at(v.padstack);
        const bool custom = v.layer_from >= 0 || v.layer_to >= 0 || v.kind != ViaKind::Through;
        add_via_if_in_island(custom ? resolve_via_span(written, v) : effective_via_span(written, ps), v.pos,
                             ps.diameter / 2);
    }
    for (const auto& v : current.nets[net].vias) {
        const auto& ps = written.vias.at(v.padstack);
        add_via_if_in_island(effective_via_span(written, ps), v.pos, ps.diameter / 2);
    }

    constexpr double kPitchUm = 500.0;
    constexpr double kReachUm = 5000.0;
    struct RankedFillSite {
        long long d2_key;
        Site site;
    };
    std::vector<RankedFillSite> fill_sites;
    for (const auto& f : island.fills) {
        const Box fb = f.shape.bbox();
        for (const auto& ob : other_boxes) {
            const double x0 = std::max(fb.x0, ob.x0 - kReachUm);
            const double x1 = std::min(fb.x1, ob.x1 + kReachUm);
            const double y0 = std::max(fb.y0, ob.y0 - kReachUm);
            const double y1 = std::min(fb.y1, ob.y1 + kReachUm);
            if (x0 > x1 || y0 > y1) continue;
            const long long gx0 = static_cast<long long>(std::ceil(x0 / kPitchUm));
            const long long gx1 = static_cast<long long>(std::floor(x1 / kPitchUm));
            const long long gy0 = static_cast<long long>(std::ceil(y0 / kPitchUm));
            const long long gy1 = static_cast<long long>(std::floor(y1 / kPitchUm));
            for (long long gx = gx0; gx <= gx1; ++gx) {
                for (long long gy = gy0; gy <= gy1; ++gy) {
                    const Vec2 p = snap({gx * kPitchUm, gy * kPitchUm}, written.units_per_um());
                    if (point_in_shape(p, f.shape)) {
                        const long long d2 = static_cast<long long>(std::llround(dist2_to_other(p)));
                        fill_sites.push_back({d2, {f.layer, p, &f.shape}});
                    }
                }
            }
        }
    }
    auto rkey = [](const RankedFillSite& r) {
        return std::tuple{r.d2_key, r.site.layer, r.site.pos.x, r.site.pos.y};
    };
    std::sort(fill_sites.begin(), fill_sites.end(), [&](const auto& a, const auto& c) { return rkey(a) < rkey(c); });
    std::set<std::tuple<int, long long, long long>> seen;
    for (const auto& s : out)
        seen.emplace(s.layer, static_cast<long long>(std::llround(s.pos.x * written.units_per_um())),
                     static_cast<long long>(std::llround(s.pos.y * written.units_per_um())));
    std::vector<Vec2> chosen_fill_pts;
    int added = 0;
    constexpr double kMinFillSiteSpacingUm = 1000.0;
    for (const auto& r : fill_sites) {
        const auto k = std::tuple{r.site.layer,
                                  static_cast<long long>(std::llround(r.site.pos.x * written.units_per_um())),
                                  static_cast<long long>(std::llround(r.site.pos.y * written.units_per_um()))};
        if (!seen.count(k)) {
            const bool too_close = std::any_of(chosen_fill_pts.begin(), chosen_fill_pts.end(), [&](Vec2 prev) {
                return norm(prev - r.site.pos) < kMinFillSiteSpacingUm;
            });
            if (too_close) continue;
            seen.insert(k);
            chosen_fill_pts.push_back(r.site.pos);
            out.push_back(r.site);
            if (++added >= 48) break;
        }
    }
    auto skey = [](const Site& s) { return std::tuple{s.fill != nullptr, s.layer, s.pos.x, s.pos.y}; };
    std::sort(out.begin(), out.end(), [&](const Site& a, const Site& c) { return skey(a) < skey(c); });
    out.erase(std::unique(out.begin(), out.end(),
                          [](const Site& a, const Site& c) {
                              return a.fill == c.fill && a.layer == c.layer && a.pos.x == c.pos.x && a.pos.y == c.pos.y;
                          }),
              out.end());
    return out;
}

// Each transfer row starts at the end of the track and follows its centreline.
// Every barrel must reach the same island. Never reduce the count to make a fit.
bool transfer(const Board& b, const RouterOptions& opt, int count, const Site& site, Vec2 other,
              PourBridge& bridge) {
    if (site.layer == bridge.wire.layer) return true;
    if (!site.fill || !count) return false;
    const int ps = b.nets[bridge.net].via;
    const auto& via = b.vias[ps];
    const double pitch = std::max(via.diameter, via.drill + opt.hole_gap(true)) + opt.clearance_margin_um +
                         2 / b.units_per_um();
    const double length = norm(other - site.pos);
    if (length <= (count - 1) * pitch) return false;
    const Vec2 step = (other - site.pos) * (pitch / length);
    for (int i = 0; i < count; ++i) {
        const Vec2 p = snap(site.pos + step * i, b.units_per_um());
        if (!point_in_shape(p, *site.fill)) return false;
        bridge.vias.push_back({ps, p});
    }
    return true;
}

using Groups = std::map<int, int>;
Groups pad_groups(const std::vector<PourIsland>& islands) {
    Groups groups;
    for (const auto& island : islands)
        for (int pad : island.pads) groups[pad] = island.pads.front();
    return groups;
}

// A lower total alone could hide the loss of an old connection.
bool improves(const PourIslands& before, const PourIslands& after, const PourBridge& bridge) {
    for (const auto& [net, islands] : before) {
        const auto groups = pad_groups(after.at(net));
        if (net == bridge.net && groups.at(bridge.from_pad) != groups.at(bridge.to_pad)) return false;
        for (const auto& island : islands)
            for (int pad : island.pads)
                if (groups.at(pad) != groups.at(island.pads.front())) return false;
    }
    return true;
}

bool wire_clear_of_foreign_fills(const Board& b, const RouterOptions& opt, const PourBridge& bridge,
                                   const KiCadPcb& pcb) {
    const auto& w = bridge.wire;
    auto base_clr = [&](int net) {
        const double c = (net >= 0 && net < static_cast<int>(b.nets.size())) ? b.nets[net].clearance : b.default_clearance;
        return std::max(c, opt.min_clearance_um);
    };
    constexpr double kChordTolUm = 2.0;
    for (const auto& z : pcb.zones) {
        if (z.is_keepout || z.net_name == b.nets[bridge.net].name) continue;
        const double gap = std::max({base_clr(bridge.net), base_clr(b.net_index(z.net_name)), z.clearance_um});
        const double need_wire = std::max(0.0, w.width / 2 + gap - kChordTolUm);
        for (const auto& f : z.filled_polygons) {
            if (fill_layer(b, pcb, f) == w.layer &&
                dist_segment_shape(w.pts.front(), w.pts.back(), fill_shape(f)) < need_wire)
                return false;
        }
    }
    return true;
}

// The route verifier checks fixed and routed objects. Only the new refill
// tells us where the copper of a neighbouring zone actually ends.
bool clear_of_fills(const Board& b, const RouterOptions& opt, const PourBridge& bridge, const KiCadPcb& pcb) {
    if (!wire_clear_of_foreign_fills(b, opt, bridge, pcb)) return false;
    auto base_clr = [&](int net) {
        const double c = (net >= 0 && net < static_cast<int>(b.nets.size())) ? b.nets[net].clearance : b.default_clearance;
        return std::max(c, opt.min_clearance_um);
    };
    // KiCad refills foreign zones to the exact rule clearance (using polygonal
    // chord approximations around circular via antipads), not the router's extra margin.
    constexpr double kChordTolUm = 2.0;
    for (const auto& z : pcb.zones) {
        if (z.is_keepout || z.net_name == b.nets[bridge.net].name) continue;
        const double gap = std::max({base_clr(bridge.net), base_clr(b.net_index(z.net_name)), z.clearance_um});
        for (const auto& f : z.filled_polygons) {
            const auto shape = fill_shape(f);
            for (const auto& v : bridge.vias) {
                const auto& ps = b.vias[v.padstack];
                const double need_via =
                    std::max(0.0, std::max(ps.diameter / 2 + gap, ps.drill / 2 + opt.hole_clearance_um) - kChordTolUm);
                if (dist_point_shape(v.pos, shape) < need_via)
                    return false;
            }
        }
    }
    return true;
}

// One barrel can keep the net connected even if the refill removes the
// other parallel contacts. Require all barrels on their original layers.
bool rows_intact(const PourBridge& bridge, const std::vector<PourIsland>& islands) {
    if (bridge.vias.empty()) return true;
    const auto& wire = bridge.wire;
    const auto rows = (bridge.from_layer != wire.layer) + (bridge.to_layer != wire.layer);
    for (const auto& island : islands) {
        if (!std::binary_search(island.pads.begin(), island.pads.end(), bridge.from_pad)) continue;
        for (std::size_t i = 0; i < bridge.vias.size(); ++i) {
            const bool from = bridge.from_layer != wire.layer && i < bridge.vias.size() / rows;
            const int layer = from ? bridge.from_layer : bridge.to_layer;
            if (std::none_of(island.fills.begin(), island.fills.end(), [&](const LayerShape& fill) {
                    return fill.layer == layer && point_in_shape(bridge.vias[i].pos, fill.shape);
                })) return false;
        }
        return true;
    }
    return false;
}

void append(RouteResult& route, const PourBridge& bridge) {
    auto& nr = route.nets[bridge.net];
    nr.wires.push_back(bridge.wire);
    nr.vias.insert(nr.vias.end(), bridge.vias.begin(), bridge.vias.end());
}

}  // namespace

PourBridgePlan plan_pour_island_bridges(const Board& board, const RouterOptions& options,
                                       const RouteResult& route, const std::set<int>& nets,
                                       const std::function<KiCadPcb(const RouteResult&)>& refill) {
    PourBridgePlan plan;
    if (nets.empty()) return plan;
    const auto written = detail::board_as_written(board, route);
    RouteResult current = route;
    current.nets.resize(board.nets.size());
    for (int net : nets)
        if (net < 0 || net >= static_cast<int>(board.nets.size()))
            throw std::invalid_argument("Invalid pour net index.");
    const auto initial = refill(current);
    auto sizing_options = options;
    if (!sizing_options.stackup) sizing_options.stackup = initial.stackup;
    std::map<int, Sizing> sizing;
    for (int net : nets) sizing.emplace(net, size_bridge(board, sizing_options, net));
    // Protect existing pad groups on other poured nets too.
    auto watched = nets;
    for (const auto& zone : initial.zones) {
        const int net = board.net_index(zone.net_name);
        if (!zone.is_keepout && net >= 0) watched.insert(net);
    }
    auto measure = [&](const RouteResult& r, const KiCadPcb& pcb) {
        PourIslands result;
        for (int net : watched) result[net] = components(written, r.nets[net], net, pcb);
        return result;
    };
    auto state = measure(current, initial);
    KiCadPcb current_pcb = initial;
    for (int net : nets) plan.before[net] = state.at(net);

    const auto margin = detail::with_margin(options);
    const detail::StaticChecker checker(written, margin);
    auto attempt = [&](const PourBridge& bridge, std::string& reason) {
        const auto& wire = bridge.wire;
        if (!wire_clear_of_foreign_fills(board, options, bridge, current_pcb)) {
            if (reason.empty())
                reason = "The bridge wire would cut a foreign copper pour on " + board.layers[wire.layer].name + ".";
            return false;
        }
        std::vector<Violation> violations;
        checker.check(bridge.net, wire.layer, false, Shape::capsule(wire.pts.front(), wire.pts.back(), wire.width / 2),
                      0, violations);
        if (!violations.empty()) {
            if (reason.empty()) reason = violations.front().what;
            return false;
        }
        RouteResult trial = current;
        append(trial, bridge);
        violations = verify_routes(board, trial, options);
        if (!violations.empty()) {
            if (reason.empty()) reason = violations.front().what;
            return false;
        }
        auto pcb = refill(trial);
        auto next = measure(trial, pcb);
        if (!improves(state, next, bridge)) {
            reason = "The refill failed to join the pads or caused a split in an existing pad group.";
            return false;
        }
        auto safe = [&](const PourBridge& step) {
            if (!clear_of_fills(board, options, step, pcb)) {
                reason = "The bridge violates the clearance of another fill.";
                return false;
            }
            if (!rows_intact(step, next.at(step.net))) {
                reason = "The refill removed a required via contact.";
                return false;
            }
            return true;
        };
        if (!safe(bridge) || !std::all_of(plan.bridges.begin(), plan.bridges.end(), safe)) return false;
        current = std::move(trial);
        state = std::move(next);
        current_pcb = std::move(pcb);
        plan.bridges.push_back(bridge);
        return true;
    };

    auto try_pair = [&](int net, const PourIsland& a, const PourIsland& b, std::string& reason) {
        const auto& sizes = sizing.at(net);
        const auto left = sites(board, a);
        const auto right = sites(board, b);
        // Prefer a direct trace, then a single transfer, then a pair.
        for (int changes = 0; changes <= (sizes.count ? 2 : 0); ++changes) {
            for (int l = 0; l < static_cast<int>(sizes.widths.size()); ++l) {
                if (sizes.widths[l] <= 0) continue;
                for (const auto& p : left) {
                    for (const auto& q : right) {
                        if ((p.layer != l) + (q.layer != l) != changes || norm(p.pos - q.pos) <= kZeroGap) continue;
                        PourBridge bridge{net, a.pads.front(), b.pads.front(), p.layer, q.layer,
                                          {l, sizes.widths[l], {p.pos, q.pos}}, {}};
                        if (transfer(board, options, sizes.count, p, q.pos, bridge) &&
                            transfer(board, options, sizes.count, q, p.pos, bridge) && attempt(bridge, reason))
                            return true;
                    }
                }
            }
        }
        // Fallback: try gap-proximate interior fill sites and existing island vias, shortest bridges first.
        const auto gap_left = local_gap_sites(written, current, net, a, b);
        const auto gap_right = local_gap_sites(written, current, net, b, a);
        struct Candidate {
            int changes;
            long long dist_um;
            int wire_layer;
            std::size_t li;
            std::size_t ri;
        };
        std::vector<Candidate> cands;
        for (int changes = 0; changes <= (sizes.count ? 2 : 0); ++changes) {
            for (int l = 0; l < static_cast<int>(sizes.widths.size()); ++l) {
                if (sizes.widths[l] <= 0) continue;
                for (std::size_t li = 0; li < gap_left.size(); ++li) {
                    for (std::size_t ri = 0; ri < gap_right.size(); ++ri) {
                        const auto& p = gap_left[li];
                        const auto& q = gap_right[ri];
                        const double d = norm(p.pos - q.pos);
                        if ((p.layer != l) + (q.layer != l) != changes || d <= kZeroGap || d > 15000.0) continue;
                        cands.push_back({changes, static_cast<long long>(std::llround(d)), l, li, ri});
                    }
                }
            }
        }
        auto ckey = [&](const Candidate& c) {
            const auto& p = gap_left[c.li];
            const auto& q = gap_right[c.ri];
            return std::tuple{c.changes, c.dist_um, c.wire_layer, p.layer, q.layer, p.pos.x, p.pos.y, q.pos.x, q.pos.y};
        };
        std::sort(cands.begin(), cands.end(), [&](const auto& x, const auto& y) { return ckey(x) < ckey(y); });
        for (const auto& c : cands) {
            const auto& p = gap_left[c.li];
            const auto& q = gap_right[c.ri];
            PourBridge bridge{net, a.pads.front(), b.pads.front(), p.layer, q.layer,
                              {c.wire_layer, sizes.widths[c.wire_layer], {p.pos, q.pos}}, {}};
            if (transfer(board, options, sizes.count, p, q.pos, bridge) &&
                transfer(board, options, sizes.count, q, p.pos, bridge) && attempt(bridge, reason))
                return true;
        }
        return false;
    };

    // Restart after each accepted bridge. Each step strictly reduces the number
    // of pad groups and cannot split one, so no time or iteration limit is needed.
    for (;;) {
        bool progress = false;
        for (int net : nets) {
            auto& groups = state.at(net);
            for (std::size_t j = 1; j < groups.size() && !groups[j].pads.empty(); ++j) {
                std::string reason;
                for (std::size_t i = 0; i < j; ++i) {
                    if (try_pair(net, groups[i], groups[j], reason)) {
                        progress = true;
                        break;
                    }
                }
                if (progress) break;
                const auto& sizes = sizing.at(net);
                std::string cause = "No legal bridge at the tested sites.";
                if (!reason.empty()) cause += " " + reason;
                if (!sizes.cause.empty()) cause += " " + sizes.cause;
                groups[j].cause = std::move(cause);
            }
            if (progress) break;
        }
        if (!progress) break;
    }
    for (int net : nets) plan.after.emplace(net, std::move(state.at(net)));
    return plan;
}

}  // namespace kr
