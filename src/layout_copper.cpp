// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/layout_copper.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <iomanip>
#include <locale>
#include <map>
#include <sstream>
#include <utility>

#include "kr/routing_plan.hpp"
#include "name_hint.hpp"
#include "obstacles.hpp"

namespace kr {
namespace {

constexpr std::size_t kMaxVias = 64;  // for one rule

struct Addition {
    BypassCopper copper;
    std::vector<Plane> planes;
    std::vector<Keepout> keepouts;
    std::vector<PlannedPlaneZone> zones;

    bool empty() const { return copper.wires.empty() && copper.vias.empty() && planes.empty() && keepouts.empty(); }
    void append(const Addition& o) {
        const auto add = [](auto& to, const auto& from) { to.insert(to.end(), from.begin(), from.end()); };
        add(copper.wires, o.copper.wires);
        add(copper.vias, o.copper.vias);
        add(planes, o.planes);
        add(keepouts, o.keepouts);
        add(zones, o.zones);
    }
};

Board with_areas(const Board& board, const Addition& a) {
    Board out = board;
    out.planes.insert(out.planes.end(), a.planes.begin(), a.planes.end());
    out.keepouts.insert(out.keepouts.end(), a.keepouts.begin(), a.keepouts.end());
    return out;
}

std::string mm_text(double um) {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << std::round(um * 10.0) / 10000.0 << " mm";
    return os.str();
}

// One matched IC with its pads on the routed board.
class Group {
public:
    Group(const Board& board, const RouterOptions& opt, const LayoutIcMatch& match, const PlacerPart& ic)
        : board_(board), opt_(opt), match_(match), ic_(ic) {}

    int net(const std::string& node) const {
        const auto it = match_.nets.find(node);
        return it == match_.nets.end() ? -1 : board_.net_index(it->second);
    }

    // The on-board pads of one part on one net.
    std::vector<int> pads(const std::string& ref, int net) const {
        std::vector<int> out;
        for (std::size_t i = 0; i < board_.pads.size(); ++i) {
            const Pad& p = board_.pads[i];
            if (p.ref == ref && p.net == net && !p.copper.empty() && board_.pad_place(p) == PadPlace::OnBoard) {
                out.push_back(static_cast<int>(i));
            }
        }
        return out;
    }

    const Pad& pad(int i) const { return board_.pads[static_cast<std::size_t>(i)]; }

    // The matched parts that have this node, in the order of the template.
    std::vector<std::pair<std::string, const LayoutTemplatePart*>> members(const std::string& node) const {
        std::vector<std::pair<std::string, const LayoutTemplatePart*>> out;
        for (std::size_t i = 0; i < match_.parts.size(); ++i) {
            const LayoutTemplatePart& row = match_.source->parts[i];
            const bool has = std::any_of(row.terminals.begin(), row.terminals.end(),
                                         [&](const LayoutTerminal& t) { return t.node == node; });
            if (has && !match_.parts[i].ref.empty()) out.emplace_back(match_.parts[i].ref, &row);
        }
        return out;
    }

    int nearest(int from, const std::vector<int>& to) const {
        int best = -1;
        for (const int i : to) {
            if (i != from && (best < 0 || norm(pad(i).pos - pad(from).pos) < norm(pad(best).pos - pad(from).pos))) best = i;
        }
        return best;
    }

    // The pad pairs that a path rule joins.
    std::vector<std::pair<int, int>> pairs(const LayoutCopperRule& rule, int net) const {
        std::vector<std::pair<int, int>> out;
        const std::vector<int> ic = pads(ic_.ref, net);
        const auto rows = members(rule.node);
        if (rule.style == "kelvin") {
            // Join the sense point to the capacitor of the node with a path of its own.
            int cap = -1;
            std::vector<int> sense = ic;
            for (const auto& [ref, row] : rows) {
                const auto own = pads(ref, net);
                if (own.empty()) continue;
                if (row->kind == "capacitor" && (cap < 0 || row->role == "output_capacitor")) cap = own.front();
                if (row->kind == "resistor" && sense.empty()) sense = own;
            }
            if (cap >= 0 && !sense.empty()) out.emplace_back(nearest(cap, sense), cap);
            return out;
        }
        std::vector<int> joined = ic;
        for (const auto& [ref, row] : rows) {
            const auto own = pads(ref, net);
            if (own.empty()) continue;
            if (!joined.empty()) {
                // Use the two nearest pads.
                std::pair<int, int> best{own.front(), nearest(own.front(), joined)};
                for (const int p : own) {
                    const int q = nearest(p, joined);
                    if (norm(pad(p).pos - pad(q).pos) < norm(pad(best.first).pos - pad(best.second).pos)) best = {p, q};
                }
                out.push_back(best);
            }
            if (ic.empty()) joined.insert(joined.end(), own.begin(), own.end());
        }
        return out;
    }

    Vec2 world(Vec2 mm) const {
        PlacerPin point;
        point.local_pos_um = match_.frame->apply(mm * 1000.0);
        return placer_part_pin_world(ic_, point);
    }

    std::vector<Vec2> world(const std::vector<Vec2>& mm) const {
        std::vector<Vec2> out;
        for (const Vec2 p : mm) out.push_back(world(p));
        return out;
    }

    int ic_layer() const { return ic_.side == PlacerSide::Back ? static_cast<int>(board_.layers.size()) - 1 : 0; }
    double width(int net) const {
        const double w = board_.nets[static_cast<std::size_t>(net)].width;
        return w > 0.0 ? w : board_.default_width;
    }
    double clearance(int net) const {
        const double c = board_.nets[static_cast<std::size_t>(net)].clearance;
        return c > 0.0 ? c : board_.default_clearance;
    }

    const Board& board_;
    const RouterOptions& opt_;
    const LayoutIcMatch& match_;
    const PlacerPart& ic_;
};

// Reserve the paths of one rule. `held` is the copper that is already kept or planned.
void make_paths(const Group& g, const LayoutCopperRule& rule, int net, const Addition& held, LayoutCopperRow& row, Addition& out) {
    const auto pairs = g.pairs(rule, net);
    if (pairs.empty()) {
        row.reason = "no two pads of the matched parts are on this net";
        return;
    }
    const double width = rule.width_mm ? *rule.width_mm * 1000.0 : g.width(net);
    row.width_mm = width / 1000.0;
    if (!rule.width_mm) row.chosen.push_back("width " + mm_text(width) + " from the net class");
    Addition work = held;
    for (const auto& [a, b] : pairs) {
        Board pair_board = detail::board_with_held(with_areas(g.board_, work), work.copper);
        Net& n = pair_board.nets[static_cast<std::size_t>(net)];
        n.pads = {std::min(a, b), std::max(a, b)};
        if (rule.width_mm) {
            n.width = width;
            n.min_width = std::max(n.min_width, width);
        }
        std::erase_if(pair_board.planes, [&](const Plane& p) { return p.net == net; });
        const RouteResult routed = route_board(pair_board, detail::reserve_options(g.opt_, {n.name}));
        const NetRoute& nr = routed.nets[static_cast<std::size_t>(net)];
        if (nr.connections != 1 || nr.connections_routed != 1) {
            row.reason = "no path from " + g.pad(a).ref + "-" + g.pad(a).pin + " to " + g.pad(b).ref + "-" + g.pad(b).pin;
            continue;
        }
        Addition path;
        for (const auto& w : nr.wires) {
            path.copper.wires.push_back({net, w.layer, w.width, w.pts, true});
            for (std::size_t k = 0; k + 1 < w.pts.size(); ++k) row.length_mm += norm(w.pts[k + 1] - w.pts[k]) / 1000.0;
        }
        for (const auto& v : nr.vias) {
            FixedVia via;
            via.net = net;
            via.padstack = v.padstack;
            via.pos = v.pos;
            via.locked = true;
            path.copper.vias.push_back(via);
        }
        ++row.paths;
        work.append(path);
        out.append(path);
    }
}

// The positions of the vias of one rule, the best first, with the pad that each one belongs to.
std::vector<std::pair<Vec2, int>> via_positions(const Group& g, const LayoutCopperRule& rule, int net, double size, double pitch) {
    std::vector<std::pair<Vec2, int>> out;
    if (rule.where == "positions") {
        for (const Vec2 p : g.world(rule.positions_mm)) out.emplace_back(p, -1);
        return out;
    }
    std::vector<int> pads;
    if (rule.where == "at_parts") {
        for (const auto& [ref, row] : g.members(rule.node)) {
            for (const int p : g.pads(ref, net)) pads.push_back(p);
        }
    } else {
        pads = g.pads(g.ic_.ref, net);
        // The largest pad is the thermal pad.
        const auto area = [&](int p) {
            const Box b = g.pad(p).copper.front().shape.bbox();
            return (b.x1 - b.x0) * (b.y1 - b.y0);
        };
        std::stable_sort(pads.begin(), pads.end(), [&](int a, int b) { return area(a) > area(b); });
        if (pads.size() > 1) pads.resize(1);
    }
    for (const int p : pads) {
        const Shape& shape = g.pad(p).copper.front().shape;
        const Box b = shape.bbox();
        const Vec2 mid{0.5 * (b.x0 + b.x1), 0.5 * (b.y0 + b.y1)};
        if (rule.where == "under_pad") {
            const int nx = static_cast<int>(std::floor(std::max(0.0, b.x1 - b.x0 - size) / pitch));
            const int ny = static_cast<int>(std::floor(std::max(0.0, b.y1 - b.y0 - size) / pitch));
            for (int iy = 0; iy <= ny; ++iy) {
                for (int ix = 0; ix <= nx; ++ix) {
                    const Vec2 at{mid.x + (ix - 0.5 * nx) * pitch, mid.y + (iy - 0.5 * ny) * pitch};
                    if (point_in_shape(at, shape)) out.emplace_back(at, p);
                }
            }
            continue;
        }
        // Beside the pad: a ring that clears the copper of the pad, so that no via is in the pad.
        const double gap = 0.5 * size + 100.0;
        const double hx = 0.5 * (b.x1 - b.x0) + gap, hy = 0.5 * (b.y1 - b.y0) + gap;
        const int nx = static_cast<int>(std::floor(hx / pitch)), ny = static_cast<int>(std::floor(hy / pitch));
        for (int i = -nx; i <= nx; ++i) {
            for (const double y : {-hy, hy}) out.emplace_back(mid + Vec2{i * pitch, y}, p);
        }
        for (int i = -ny; i <= ny; ++i) {
            for (const double x : {-hx, hx}) out.emplace_back(mid + Vec2{x, i * pitch}, p);
        }
    }
    return out;
}

void make_vias(const Group& g, const LayoutCopperRule& rule, int net, const std::vector<Plane>& pours,
               const Addition& held, LayoutCopperRow& row, Addition& out) {
    int stack = g.board_.nets[static_cast<std::size_t>(net)].via;
    if (stack < 0 && !g.board_.vias.empty()) stack = 0;
    const int nl = static_cast<int>(g.board_.layers.size());
    const auto through = [&](const ViaPadstack& v) {
        return v.kind == ViaKind::Through && effective_via_span(v, nl).is_full_through(nl);
    };
    if (rule.drill_mm) {
        const double drill = *rule.drill_mm * 1000.0;
        int same = -1;
        for (std::size_t i = 0; i < g.board_.vias.size(); ++i) {
            if (through(g.board_.vias[i]) && std::abs(g.board_.vias[i].drill - drill) < 1.0) same = static_cast<int>(i);
        }
        if (same < 0) {
            row.reason = "the board has no via with a drill of " + mm_text(drill);
            return;
        }
        stack = same;
    }
    if (stack < 0 || !through(g.board_.vias[static_cast<std::size_t>(stack)])) {
        row.reason = "the net has no through via";
        return;
    }
    const ViaPadstack& via = g.board_.vias[static_cast<std::size_t>(stack)];
    const double pitch = rule.pitch_mm ? *rule.pitch_mm * 1000.0
                                       : std::max(via.diameter + g.clearance(net), via.drill + g.opt_.hole_to_hole_um + 1.0);
    if (!rule.drill_mm) row.chosen.push_back("drill " + mm_text(via.drill) + " from the net class");
    if (!rule.pitch_mm && rule.where != "positions") row.chosen.push_back("pitch " + mm_text(pitch) + " from the clearance rules");

    // A via to nothing is a finding in KiCad. It needs a pour of its net on a different layer.
    const Board base = with_areas(g.board_, held);
    const auto reaches_plane = [&](Vec2 at, int layer) {
        const auto covers = [&](const Plane& p) {
            return p.net == net && p.layer != layer && point_in_polygon(at, p.outline, p.windows);
        };
        return std::any_of(base.planes.begin(), base.planes.end(), covers) || std::any_of(pours.begin(), pours.end(), covers);
    };
    RouteResult work;
    work.nets.resize(base.nets.size());
    const auto put = [&](const BypassCopper& c) {
        for (const auto& w : c.wires) work.nets[static_cast<std::size_t>(w.net)].wires.push_back({w.layer, w.width, w.pts});
        for (const auto& v : c.vias) work.nets[static_cast<std::size_t>(v.net)].vias.push_back({v.padstack, v.pos});
    };
    put(held.copper);
    std::vector<Violation> before = verify_routes(base, work, g.opt_);
    std::map<int, int> per_pad;
    std::vector<Vec2> used;
    std::size_t tries = 0;
    bool plane = false;
    const auto positions = via_positions(g, rule, net, via.diameter, pitch);
    const int most = rule.count ? *rule.count : (rule.where == "around" ? 4 : static_cast<int>(kMaxVias));
    std::string first_failure;
    for (std::size_t i = 0; i < positions.size(); ++i) {
        const auto& [at, pad] = positions[i];
        const auto omit = [&](const std::string& why) {
            if (first_failure.empty()) first_failure = why;
            if (!row.omitted_vias.empty()) row.omitted_vias[i].reason = why;
        };
        if (row.vias >= most || tries >= 4 * kMaxVias) {
            omit(tries >= 4 * kMaxVias ? "the via search limit was reached"
                 : rule.count ? "the requested count was reached" : "the via limit was reached");
            if (row.omitted_vias.empty()) break;
            continue;
        }
        if (rule.where == "at_parts" && per_pad[pad] > 0) continue;  // one via for each pad
        const int layer = pad < 0 ? g.ic_layer() : g.pad(pad).copper.front().layer;
        if (!reaches_plane(at, layer)) {
            omit("no pour on a different layer");
            continue;
        }
        plane = true;
        if (std::any_of(used.begin(), used.end(), [&](Vec2 u) { return norm(u - at) < pitch - 1.0; })) {
            omit("less than the via pitch");
            continue;
        }
        ++tries;
        Addition one;
        FixedVia v;
        v.net = net;
        v.padstack = stack;
        v.pos = at;
        v.locked = true;
        one.copper.vias.push_back(v);
        if (pad >= 0 && rule.where != "under_pad") {
            const Box b = g.pad(pad).copper.front().shape.bbox();
            const double narrow = std::min(b.x1 - b.x0, b.y1 - b.y0);
            one.copper.wires.push_back({net, layer, std::min(g.width(net), narrow), {g.pad(pad).pos, at}, true});
        }
        // Copper that only overlaps a pad of the net is not a connection in KiCad.
        const auto loose = [&](const Pad& p, const Shape& shape, const std::vector<Vec2>& ends) {
            return std::any_of(p.copper.begin(), p.copper.end(), [&](const LayerShape& c) {
                return dist_shape_shape(c.shape, shape) <= 0.0 && !point_in_shape(p.pos, shape) &&
                       std::none_of(ends.begin(), ends.end(), [&](Vec2 e) { return point_in_shape(e, c.shape); });
            });
        };
        const bool overlaps = std::any_of(base.pads.begin(), base.pads.end(), [&](const Pad& p) {
            if (p.net != net) return false;
            if (loose(p, Shape::circle(at, 0.5 * via.diameter), {at})) return true;
            return std::any_of(one.copper.wires.begin(), one.copper.wires.end(), [&](const FixedWire& w) {
                return p.on_layer(w.layer) && loose(p, Shape::capsule(w.pts[0], w.pts[1], 0.5 * w.width), w.pts);
            });
        });
        if (overlaps) {
            omit("the copper overlaps a pad without a connection");
            continue;
        }
        const RouteResult saved = work;
        put(one.copper);
        std::vector<Violation> now = verify_routes(base, work, g.opt_);
        if (const auto added = detail::new_violations(before, now); !added.empty()) {
            work = saved;
            omit("routing violation, " + added.front().what);
            continue;
        }
        before = std::move(now);
        used.push_back(at);
        ++per_pad[pad];
        ++row.vias;
        out.append(one);
    }
    if (row.vias > 0) {
        if (!rule.count && rule.where != "positions") row.chosen.push_back("count " + std::to_string(row.vias));
        if (row.requested_vias && row.vias < *row.requested_vias) {
            row.reason = first_failure.empty() ? "too few positions fit the requested array" : first_failure;
        } else if (!row.omitted_vias.empty() && !first_failure.empty()) {
            row.reason = first_failure;
        }
        return;
    }
    if (positions.empty()) row.reason = "no pad of the matched parts is on this net";
    else row.reason = plane ? "no via position is legal" : "the net has no pour on a different layer at the via positions";
}

void make_pour(const Group& g, const LayoutCopperRule& rule, int net, LayoutCopperRow& row, Addition& out) {
    if (rule.polygon_mm.empty() || rule.layer.empty()) {
        row.outcome = LayoutCopperOutcome::NotGiven;
        row.reason = rule.polygon_mm.empty() ? "the source gives no outline" : "the source gives no layer";
        return;
    }
    const int last = static_cast<int>(g.board_.layers.size()) - 1;
    if (rule.layer == "inner" && last != 2) {
        row.reason = last < 2 ? "the board has no inner layer" : "the source does not say which inner layer";
        return;
    }
    Plane plane;
    plane.net = net;
    plane.layer = rule.layer == "inner" ? 1 : rule.layer == "same" ? g.ic_layer() : last - g.ic_layer();
    plane.outline = g.world(rule.polygon_mm);
    PlannedPlaneZone zone;
    zone.net = net;
    zone.net_name = g.board_.nets[static_cast<std::size_t>(net)].name;
    zone.layer = plane.layer;
    zone.layer_name = g.board_.layers[static_cast<std::size_t>(plane.layer)].name;
    zone.topology = PlaneTopology::Local;
    zone.zone_name = "hyperroute_layout_" + g.ic_.ref + "_" + zone.net_name;
    zone.priority = 100;  // above a plane of the complete board
    zone.clearance_um = g.clearance(net);
    zone.connect_pads_mode = "yes";
    zone.outline_dsn = plane.outline;
    out.planes.push_back(std::move(plane));
    out.zones.push_back(std::move(zone));
}

void make_keepout(const Group& g, const LayoutCopperRule& rule, const PlacerBoard& placed, LayoutCopperRow& row, Addition& out) {
    if (rule.polygon_mm.empty()) {
        row.outcome = LayoutCopperOutcome::NotGiven;
        row.reason = "the source gives no outline";
        return;
    }
    const auto area = g.world(rule.polygon_mm);
    for (const std::string& block : rule.blocks) {
        if (block == "parts") {
            for (const PlacerPart& p : placed.parts) {
                if (p.ref == g.ic_.ref || p.side != g.ic_.side) continue;
                const Box b = placer_part_courtyard_world(p);
                if (dist_shape_shape(Shape::polygon(area), Shape::rect(b.x0, b.y0, b.x1, b.y1)) > 0.0) continue;
                row.reason += (row.reason.empty() ? "parts in the area: " : ", ") + p.ref;
            }
            continue;
        }
        Keepout ko;
        ko.kind = block == "vias" ? Keepout::Kind::Via : Keepout::Kind::Wire;
        ko.shape = Shape::polygon(area);
        ko.name = "layout keepout of " + g.ic_.ref;
        out.keepouts.push_back(std::move(ko));
    }
    if (out.keepouts.empty()) row.outcome = LayoutCopperOutcome::Measured;
    else row.chosen.push_back("all copper layers");
}

// Call `visit(top, bottom, shape, anchors)` for each track piece and via of a net on the finished board.
template <class Visit>
void each_track_shape(const Board& board, const RouteResult& result, int net, Visit visit) {
    const auto wire = [&](int layer, double width, const std::vector<Vec2>& pts) {
        for (std::size_t k = 0; k + 1 < pts.size(); ++k) {
            visit(layer, layer, Shape::capsule(pts[k], pts[k + 1], 0.5 * width), std::vector<Vec2>{pts[k], pts[k + 1]});
        }
    };
    const auto via = [&](int stack, Vec2 at, const FixedVia* fixed = nullptr) {
        if (stack < 0) return;
        const ViaPadstack& v = board.vias[static_cast<std::size_t>(stack)];
        const auto span = fixed ? effective_via_span(board, *fixed) : effective_via_span(board, v);
        visit(span.from, span.to, Shape::circle(at, 0.5 * v.diameter), std::vector<Vec2>{at});
    };
    for (const auto& w : result.nets[static_cast<std::size_t>(net)].wires) wire(w.layer, w.width, w.pts);
    for (const auto& v : result.nets[static_cast<std::size_t>(net)].vias) via(v.padstack, v.pos);
    for (std::size_t i = 0; i < board.fixed_wires.size(); ++i) {
        const FixedWire& w = board.fixed_wires[i];
        const bool removed = i < result.fixed_wire_removed.size() && result.fixed_wire_removed[i];
        if (w.net == net && !removed) wire(w.layer, w.width, w.pts);
    }
    for (std::size_t i = 0; i < board.fixed_vias.size(); ++i) {
        const bool removed = i < result.fixed_via_removed.size() && result.fixed_via_removed[i];
        const auto& fv = board.fixed_vias[i];
        if (fv.net == net && !removed) via(fv.padstack, fv.pos, &fv);
    }
}

// The group of each on-board pad by the rule of KiCad: two items join only if the end of a track, or the
// center of a via or a pad, is on the other item. The router also joins copper that only overlaps.
// This function does not use the pours.
std::vector<int> kicad_pad_groups(const Board& board, const RouteResult& result) {
    struct Item {
        int top, bot;
        Shape shape;
        std::vector<Vec2> anchors;
        int pad;
    };
    std::vector<int> groups(board.pads.size(), -1);
    int base = 0;
    for (std::size_t n = 0; n < board.nets.size() && n < result.nets.size(); ++n) {
        std::vector<Item> items;
        for (const int p : board.nets[n].pads) {
            const Pad& pad = board.pads[static_cast<std::size_t>(p)];
            if (board.pad_place(pad) != PadPlace::OnBoard) continue;
            for (const LayerShape& c : pad.copper) {
                const int last = static_cast<int>(board.layers.size()) - 1;
                items.push_back({c.layer < 0 ? 0 : c.layer, c.layer < 0 ? last : c.layer, c.shape, {pad.pos}, p});
            }
        }
        if (items.size() < 2) continue;
        each_track_shape(board, result, static_cast<int>(n), [&](int top, int bot, Shape shape, std::vector<Vec2> anchors) {
            items.push_back({top, bot, std::move(shape), std::move(anchors), -1});
        });
        std::vector<int> parent(items.size());
        for (std::size_t i = 0; i < items.size(); ++i) parent[i] = static_cast<int>(i);
        const auto find = [&](std::size_t i) {
            int r = static_cast<int>(i);
            while (parent[static_cast<std::size_t>(r)] != r) r = parent[static_cast<std::size_t>(r)];
            return r;
        };
        const auto on = [](const Item& a, const Item& b) {
            return std::any_of(a.anchors.begin(), a.anchors.end(), [&](Vec2 p) { return point_in_shape(p, b.shape); });
        };
        for (std::size_t i = 0; i < items.size(); ++i) {
            for (std::size_t j = i + 1; j < items.size(); ++j) {
                const Item &a = items[i], &b = items[j];
                const bool same_pad = a.pad >= 0 && a.pad == b.pad;
                if (!same_pad && (a.bot < b.top || b.bot < a.top || (!on(a, b) && !on(b, a)))) continue;
                parent[static_cast<std::size_t>(find(i))] = find(j);
            }
        }
        for (std::size_t i = 0; i < items.size(); ++i) {
            if (items[i].pad >= 0) groups[static_cast<std::size_t>(items[i].pad)] = base + find(i);
        }
        base += static_cast<int>(items.size());
    }
    return groups;
}

// Name the first two pads that are no longer joined.
std::string lost_pads(const Board& board, const std::vector<int>& before, const std::vector<int>& after) {
    std::map<int, std::size_t> first;
    for (std::size_t p = 0; p < before.size(); ++p) {
        if (before[p] < 0) continue;
        const auto [it, added] = first.emplace(before[p], p);
        if (added || after[p] == after[it->second]) continue;
        const Pad &a = board.pads[it->second], &b = board.pads[p];
        return a.ref + "-" + a.pin + " and " + b.ref + "-" + b.pin;
    }
    return {};
}

// The smallest distance between the tracks and vias of two nets on one layer.
std::optional<double> net_distance_um(const Board& board, const RouteResult& result, int a, int b) {
    const auto shapes = [&](int net) {
        std::vector<LayerShape> out;
        each_track_shape(board, result, net, [&](int top, int bot, const Shape& shape, const std::vector<Vec2>&) {
            for (int l = top; l <= bot; ++l) out.push_back({l, shape});
        });
        return out;
    };
    std::optional<double> best;
    const auto right = shapes(b);
    for (const LayerShape& s : shapes(a)) {
        for (const LayerShape& t : right) {
            if (s.layer != t.layer) continue;
            const double d = dist_shape_shape(s.shape, t.shape);
            if (!best || d < *best) best = d;
        }
    }
    return best;
}

void put_text(std::ostringstream& os, const std::string& s) {
    os << '"';
    for (const char c : s) {
        const auto u = static_cast<unsigned char>(c);
        if (c == '"' || c == '\\') os << '\\' << c;
        else if (u < 0x20) os << "\\u00" << "01"[u >> 4] << "0123456789abcdef"[u & 0xF];
        else os << c;
    }
    os << '"';
}

}  // namespace

const char* layout_copper_outcome_name(LayoutCopperOutcome outcome) {
    switch (outcome) {
        case LayoutCopperOutcome::Kept: return "kept";
        case LayoutCopperOutcome::Rejected: return "rejected";
        case LayoutCopperOutcome::NotPossible: return "not_possible";
        case LayoutCopperOutcome::NotGiven: return "not_given";
        case LayoutCopperOutcome::Measured: break;
    }
    return "measured";
}

std::vector<Plane> zone_pours(const KiCadPcb& pcb, const Board& board) {
    std::vector<Plane> out;
    for (const KiCadZone& zone : pcb.zones) {
        const int net = zone.is_keepout ? -1 : board.net_index(zone.net_name);
        if (net < 0) continue;
        Plane plane;
        plane.net = net;
        for (const Vec2 p : zone.outline_um) plane.outline.push_back({p.x, -p.y});
        for (const auto& cutout : zone.cutouts_um) {
            auto& window = plane.windows.emplace_back();
            for (const Vec2 p : cutout) window.push_back({p.x, -p.y});
        }
        for (const std::string& layer : zone.layers) {
            plane.layer = board.layer_index(layer);
            if (plane.layer >= 0) out.push_back(plane);
        }
    }
    return out;
}

LayoutCopperReport run_layout_copper(Board& board, const RouterOptions& opt, const LayoutPlan& plan,
                                     const PlacerBoard& placed, const std::vector<Plane>& pours, RouteResult& best,
                                     const LayoutCopperHooks& hooks, std::vector<PlannedPlaneZone>& zones) {
    LayoutCopperReport report;
    const Board input = board;
    Addition kept;
    // Route with the additions. Return the cause if the result is not as good as `best`.
    const auto attempt = [&](const Addition& more) -> std::string {
        if (best.stopped_early) return "the control stopped early";
        Addition next = kept;
        next.append(more);
        const Board trial_board = with_areas(input, next);
        RouteResult trial;
        if (auto cause = hooks.route(trial_board, next.copper, trial); !cause.empty()) return cause;
        std::vector<Violation> violations;
        compute_stage_metrics(board, best, opt, &violations);
        const auto groups = detail::joined_pad_groups(board, best);
        if (auto cause = detail::trial_fault(input, trial_board, opt, best, trial, violations, groups); !cause.empty()) return cause;
        if (const auto pads = lost_pads(input, kicad_pad_groups(input, best), kicad_pad_groups(input, trial)); !pads.empty()) {
            return "KiCad does not join " + pads + ", because copper only overlaps there without a track end";
        }
        for (std::size_t n = 0; n < trial.nets.size() && n < best.nets.size(); ++n) {
            trial.nets[n].connections_existing = best.nets[n].connections_existing;
        }
        trial.connections_existing = best.connections_existing;
        trial.audit = detail::audit_copper(trial_board, trial, opt);
        best = std::move(trial);
        kept = std::move(next);
        board = trial_board;
        if (hooks.keep) hooks.keep();
        return {};
    };

    for (const LayoutIcMatch& match : plan.matches) {
        if (!match.source) continue;
        const auto ic = std::find_if(placed.parts.begin(), placed.parts.end(),
                                     [&](const PlacerPart& p) { return p.ref == match.ic_ref; });
        if (ic == placed.parts.end()) continue;
        const Group group(input, opt, match, *ic);
        const auto first = report.rows.size();
        std::vector<Addition> additions;
        for (std::size_t i = 0; i < match.source->copper.size(); ++i) {
            const LayoutCopperRule& rule = match.source->copper[i];
            LayoutCopperRow row;
            row.ic_ref = match.ic_ref;
            row.rule = static_cast<int>(i);
            row.type = rule.type;
            row.node = rule.node;
            row.citations = rule.citations;
            if (rule.type == "thermal_vias") {
                row.requested_vias = rule.count;
                if (!rule.positions_mm.empty()) {
                    if (!rule.count) row.requested_vias = static_cast<int>(rule.positions_mm.size());
                    for (const Vec2 p : rule.positions_mm) row.omitted_vias.push_back({p, {}});
                }
            }
            Addition held = kept;
            for (const Addition& a : additions) held.append(a);
            Addition add;
            const int net = group.net(rule.node);
            if (net >= 0) row.net = input.nets[static_cast<std::size_t>(net)].name;
            const bool framed = match.frame.has_value() || (rule.polygon_mm.empty() && rule.positions_mm.empty());
            if (!framed) row.reason = "the pin positions of the source do not agree with the footprint";
            else if (rule.type == "keepout") make_keepout(group, rule, placed, row, add);
            else if (rule.type == "pour" && (rule.node.empty() || rule.polygon_mm.empty())) {
                row.outcome = LayoutCopperOutcome::NotGiven;
                row.reason = rule.polygon_mm.empty() ? "the source gives no outline" : "the source gives no net";
            } else if (net < 0) row.reason = "the net of " + rule.node + " is not known";
            else if (rule.type == "path") make_paths(group, rule, net, held, row, add);
            else if (rule.type == "thermal_vias") make_vias(group, rule, net, pours, held, row, add);
            else if (rule.type == "pour") make_pour(group, rule, net, row, add);
            else row.outcome = LayoutCopperOutcome::Measured;  // separation
            additions.push_back(std::move(add));
            report.rows.push_back(std::move(row));
        }

        Addition all;
        std::size_t used = 0;
        for (const Addition& a : additions) {
            all.append(a);
            used += a.empty() ? 0U : 1U;
        }
        if (used == 0) continue;
        const std::string cause = attempt(all);
        for (std::size_t i = 0; i < additions.size(); ++i) {
            if (additions[i].empty()) continue;
            LayoutCopperRow& row = report.rows[first + i];
            std::string alone = cause;
            if (!cause.empty() && used > 1) alone = attempt(additions[i]);
            row.outcome = alone.empty() ? LayoutCopperOutcome::Kept : LayoutCopperOutcome::Rejected;
            if (!alone.empty()) {
                row.reason = alone;
                row.vias = 0;
            }
        }
    }

    // Report the omissions and measure the separations on the final copper.
    for (LayoutCopperRow& row : report.rows) {
        // A blank reason marks a proposed position. It survives only in a kept trial.
        if (row.outcome == LayoutCopperOutcome::Kept) {
            std::erase_if(row.omitted_vias, [](const OmittedVia& v) { return v.reason.empty(); });
        } else {
            for (auto& v : row.omitted_vias) {
                if (v.reason.empty()) v.reason = row.reason;
            }
        }
        if (row.type != "separation" || row.outcome != LayoutCopperOutcome::Measured) continue;
        const auto match = std::find_if(plan.matches.begin(), plan.matches.end(),
                                        [&](const LayoutIcMatch& m) { return m.ic_ref == row.ic_ref; });
        const LayoutCopperRule& rule = match->source->copper[static_cast<std::size_t>(row.rule)];
        const auto from = match->nets.find(rule.from_node);
        const int other = from == match->nets.end() ? -1 : input.net_index(from->second);
        if (other < 0) {
            row.outcome = LayoutCopperOutcome::NotPossible;
            row.reason = "the net of " + rule.from_node + " is not known";
            continue;
        }
        if (const auto d = net_distance_um(board, best, input.net_index(row.net), other)) row.measured_mm = *d / 1000.0;
        else row.reason = "the two nets have no tracks on the same layer";
        row.limit_mm = rule.min_mm;
        if (!rule.min_mm) row.reason += std::string(row.reason.empty() ? "" : ". ") + "the source gives no distance";
        else if (row.measured_mm && *row.measured_mm < *rule.min_mm) row.reason = "the distance is less than the source asks";
    }
    zones = kept.zones;
    return report;
}

std::string LayoutCopperReport::to_json() const {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << std::setprecision(10) << '[';
    const auto number = [&](const char* key, const std::optional<double>& v) {
        os << ",\"" << key << "\":";
        if (v) os << std::round(*v * 1e4) / 1e4;
        else os << "null";
    };
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const LayoutCopperRow& r = rows[i];
        os << (i ? "," : "") << "{\"ic\":";
        put_text(os, r.ic_ref);
        os << ",\"rule\":" << r.rule << ",\"type\":";
        put_text(os, r.type);
        os << ",\"node\":";
        put_text(os, r.node);
        os << ",\"net\":";
        put_text(os, r.net);
        os << ",\"outcome\":\"" << layout_copper_outcome_name(r.outcome) << "\",\"reason\":";
        put_text(os, r.reason);
        os << ",\"chosen_by_hyperroute\":[";
        for (std::size_t k = 0; k < r.chosen.size(); ++k) {
            os << (k ? "," : "");
            put_text(os, r.chosen[k]);
        }
        os << "],\"paths\":" << r.paths << ",\"vias\":" << r.vias;
        if (r.type == "thermal_vias") {
            os << ",\"requested_vias\":";
            if (r.requested_vias) os << *r.requested_vias;
            else os << "null";
            os << ",\"omitted_vias\":[";
            for (std::size_t k = 0; k < r.omitted_vias.size(); ++k) {
                const auto& v = r.omitted_vias[k];
                os << (k ? "," : "") << "{\"position_mm\":[" << v.position_mm.x << ',' << v.position_mm.y << "],\"reason\":";
                put_text(os, v.reason);
                os << '}';
            }
            os << ']';
        }
        number("length_mm", r.length_mm);
        number("width_mm", r.width_mm);
        number("measured_mm", r.measured_mm);
        number("limit_mm", r.limit_mm);
        os << ",\"citations\":[";
        for (std::size_t k = 0; k < r.citations.size(); ++k) {
            os << (k ? "," : "") << "{\"page\":" << r.citations[k].page << ",\"figure\":";
            put_text(os, r.citations[k].figure);
            os << ",\"text\":";
            put_text(os, r.citations[k].text);
            os << '}';
        }
        os << "]}";
    }
    os << ']';
    return os.str();
}

std::string layout_copper_messages(const LayoutCopperReport& report) {
    std::string out;
    for (const LayoutCopperRow& r : report.rows) {
        out += "datasheet copper " + detail::single_line(r.ic_ref) + ": " + r.type;
        if (!r.node.empty()) out += " " + detail::single_line(r.node);
        out += std::string(": ") + layout_copper_outcome_name(r.outcome);
        if (r.type == "thermal_vias") {
            out += ". " + std::to_string(r.vias);
            if (r.requested_vias) out += " of " + std::to_string(*r.requested_vias);
            out += " vias";
        }
        if (!r.reason.empty()) out += ". " + detail::single_line(r.reason);
        for (const auto& v : r.omitted_vias) {
            std::ostringstream point;
            point.imbue(std::locale::classic());
            point << std::setprecision(10) << ". Omitted (" << v.position_mm.x << ", " << v.position_mm.y << ") mm, ";
            out += point.str() + detail::single_line(v.reason);
        }
        out += "\n";
    }
    return out;
}

}  // namespace kr
