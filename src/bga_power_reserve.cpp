// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/bga_power_reserve.hpp"

#include "kr/gpu_bga_escape.hpp"
#include "router_internal.hpp"

namespace kr {
namespace {

bool inside(const Plane& plane, Vec2 pos, double inset) {
    auto near_edge = [&](const std::vector<Vec2>& ring) {
        for (std::size_t i = 0; i < ring.size(); ++i)
            if (dist_point_shape(pos, Shape::capsule(ring[i], ring[(i + 1) % ring.size()], 0)) < inset)
                return true;
        return false;
    };
    if (!point_in_polygon(pos, plane.outline) || near_edge(plane.outline)) return false;
    for (const auto& hole : plane.windows)
        if (point_in_polygon(pos, hole) || near_edge(hole)) return false;
    return true;
}

}  // namespace

std::vector<BgaPowerPad> bga_power_pads(const Board& board, const RouterOptions& opt) {
    std::vector<BgaPowerPad> pads;
    if (board.planes.empty() || board.layers.size() < 2) return pads;
    for (const auto& array : detect_bga_arrays(board, opt)) {
        // Same 850 um limit as the grid's fine-pitch pad access check.
        // A small hollow perimeter can also pass the detector's 50% fill test.
        if (array.pitch_nm > 850000 || array.balls.empty() || array.balls.back().ring == 0) continue;
        for (auto it = array.balls.rbegin(); it != array.balls.rend(); ++it) {
            if (it->net_index < 0 || static_cast<std::size_t>(it->net_index) >= board.nets.size()) continue;
            bool off_layer = false, connected = false;
            for (const auto& plane : board.planes) {
                if (plane.net != it->net_index || plane.layer < 0 ||
                    static_cast<std::size_t>(plane.layer) >= board.layers.size() || plane.outline.size() < 3)
                    continue;
                if (plane.layer != array.pad_layer) off_layer = true;
                else if (inside(plane, it->pos, 0)) connected = true;
            }
            if (off_layer && !connected) pads.push_back({it->pad_index, array.pad_layer, array.pitch_nm / 1000.0});
        }
    }
    return pads;
}

namespace grid_router {

void GridRouter::reserve_bga_power(RouteResult& res) {
    const auto pads = bga_power_pads(b_, opt_);
    if (pads.empty()) return;
    const detail::StaticChecker checker(b_, opt_, &policy_);
    // Reserve on the routing thread. The checker sees the original board,
    // escape_clear checks each candidate against all earlier reservations.
    for (const auto& target : pads) {
        if (deadline_expired()) return;
        const Pad& pad = b_.pads[target.pad];
        const int net = pad.net;
        const Net& n = b_.nets[net];
        NetPlan& p = plans_[net];
        if (p.not_selected || pad_place_[target.pad] != PadPlace::OnBoard || p.via < 0 ||
            static_cast<std::size_t>(p.via) >= b_.vias.size())
            continue;
        const auto it = std::find(n.pads.begin(), n.pads.end(), target.pad);
        if (it == n.pads.end()) continue;
        const int k = static_cast<int>(it - n.pads.begin());
        if (p.fanout && !p.fanout_pad[k]) continue;
        if (inc_) {
            const int group = existing_.pad_group[target.pad];
            if (group >= 0 && existing_.group_pour[group]) continue;
        }
        const ViaPadstack& via = b_.vias[p.via];
        const LayerSpan span = effective_via_span(b_, via);
        if (via.kind != ViaKind::Through || !span.valid(nl_) || !via_touches_layer(span, target.layer) ||
            via.diameter <= 0 || !std::any_of(pad.copper.begin(), pad.copper.end(), [&](const LayerShape& cs) {
                return cs.layer == target.layer && point_in_shape(pad.pos, cs.shape);
            }))
            continue;
        const double reach = p.planned_plane ? std::max(1500.0, opt_.plane_fanout_um) : opt_.plane_fanout_um;
        const double width = net_layer_width(net, target.layer, false);
        const double inset = via.diameter / 2 + p.c + sx_;
        auto landing = [&](const Plane& plane, Vec2 pos) {
            if (plane.net != net || plane.layer == target.layer || plane.outline.size() < 3 ||
                !via_touches_layer(span, plane.layer) || !policy_.is_layer_allowed(net, plane.layer) ||
                !inside(plane, pos, inset))
                return false;
            if (!policy_.dru_active) return true;
            const int layer = policy_.board_to_dru_layer[plane.layer];
            return layer < 0 || !policy_.dru->is_pour_blocked_at({pos.x, -pos.y}, inset, layer,
                                                                 policy_.board_to_dru_net[net]);
        };

        // Try the four interstices clockwise. Snap before all clearance checks
        // so the terminal, the fixed obstacle and the exported via coincide.
        const double h = target.pitch_um / 2;
        for (Vec2 offset : {Vec2{h, h}, Vec2{h, -h}, Vec2{-h, -h}, Vec2{-h, h}}) {
            const int x = to_cx(pad.pos.x + offset.x), y = to_cy(pad.pos.y + offset.y);
            if (x < 0 || y < 0 || x >= nx_ || y >= ny_) continue;
            const Vec2 pos = center(x, y);
            if (reach <= 0 || norm(pos - pad.pos) < via.diameter / 2 ||
                std::none_of(pad.copper.begin(), pad.copper.end(),
                             [&](const LayerShape& cs) { return dist_point_shape(pos, cs.shape) <= reach; }))
                continue;
            const auto plane = std::find_if(b_.planes.begin(), b_.planes.end(),
                                            [&](const Plane& pl) { return landing(pl, pos); });
            if (plane == b_.planes.end()) continue;
            if (!checker.clear(net, -1, true, Shape::circle(pos, via.diameter / 2), via.drill) ||
                !checker.clear(net, target.layer, false, Shape::capsule(pad.pos, pos, width / 2), 0))
                continue;
            Escape e;
            e.net = net;
            e.k = k;
            e.layer = target.layer;
            e.from = pad.pos;
            e.to = pos;
            e.pts = {pad.pos, pos};
            e.width = width;
            e.dia = via.diameter;
            e.drill = via.drill;
            e.px = to_cx(pad.pos.x);
            e.py = to_cy(pad.pos.y);
            if (!escape_clear(e)) continue;
            if (b_.via_span_rules.enabled() || policy_.active) {
                RouteResult trial;
                trial.nets.resize(b_.nets.size());
                trial.nets[net].wires.push_back({target.layer, width, e.pts});
                trial.nets[net].vias.push_back({p.via, pos});
                if (!detail::verify_routes_raw(b_, trial, opt_).empty()) continue;
            }
            // An input pour can also serve a net that was not explicitly
            // skipped. Leave its original tree alone if no site was legal.
            if (!p.fanout) {
                const bool was_routable = p.routable;
                p.planned_plane = true;
                p.off_board_conns = 0;
                plan_fanout(net, p);
                if (!was_routable && p.routable) init_net_disks(p);
            }
            // Only the plane contact is a new terminal. If a different path
            // wins, collect_used_escapes emits neither the stub nor the via.
            e.nodes.push_back(static_cast<int>(idx(plane->layer, x, y)));
            work_.fixed_wires.push_back({net, target.layer, width, e.pts});
            work_.fixed_vias.push_back({net, p.via, pos});
            escapes_.push_back(std::move(e));
            break;
        }
    }
    note(res, "BGA power: reserved " + std::to_string(escapes_.size()) + " of " + std::to_string(pads.size()) +
                  " pad sites");
}

}  // namespace grid_router
}  // namespace kr
