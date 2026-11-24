// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Clean-up: rerouting nets shorter and with fewer vias.
// Part of GridRouter: see router_internal.hpp.
#include "router_internal.hpp"

namespace kr::grid_router {

std::pair<int, double> GridRouter::via_len(int net) const {
    int vias = 0;
    double len = 0;
    for (const auto& c : states_[net].conns)
        for (std::size_t k = 0; k + 1 < c.nodes.size(); ++k) {
            int a = c.nodes[k], b = c.nodes[k + 1];
            if (node_l(a) != node_l(b)) ++vias;
            else len += len2(node_x(a) - node_x(b), node_y(a) - node_y(b));
        }
    return {vias, len};
}

void GridRouter::cleanup(RouteResult& res, const std::vector<int>& order) {
    Ctx& cx = ctx_[0];
    const double saved_via_cost = via_cost_;
    via_cost_ = saved_via_cost * 3;
    int improved = 0, vias_removed = 0;
    if (opt_.profile_residual) phase_open_.cleanup_choices.emplace();
    for (int n : order) {
        if (out_of_time()) break;
        NetState& st = states_[n];
        auto [v0, l0] = via_len(n);
        CleanupChoice* choice = nullptr;
        if (phase_open_.cleanup_choices) {
            choice = &phase_open_.cleanup_choices->emplace_back();
            choice->net = n;
            choice->revision = improved;
            choice->old_vias = v0;
            choice->old_length = l0;
            choice->old_routed = st.routed;
        }
        if (v0 == 0 || st.conns.empty() || conflicts(n) > 0) {
            if (choice) choice->outcome = st.conns.empty() ? "empty" : (v0 == 0 ? "no_vias" : "conflicted");
            continue;
        }
        NetState saved = st;
        int obx[4];
        const bool had_box = net_widen_box(n, obx);
        stamp_net(n, -1);
        std::vector<std::pair<int, int>> saved_c;
        if (had_box) refresh_conflicts_near(n, obx, &saved_c);
        check_conflicts_before(n);
        if (choice) {
            if (had_box) std::copy_n(obx, 4, choice->old_box.begin());
            std::copy(choice->search_window.begin(), choice->search_window.end(), cx.read_box);
            const auto before = cx.expansions + cx.coarse_expansions;
            const auto start = std::chrono::steady_clock::now();
            route_net(cx, n);
            choice->route_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start).count();
            choice->expansions = cx.expansions + cx.coarse_expansions - before;
            std::copy_n(cx.read_box, 4, choice->search_window.begin());
        } else {
            route_net(cx, n);
        }
        stamp_net(n, +1);
        auto [v1, l1] = via_len(n);
        bool better = v1 < v0 || (v1 == v0 && l1 < l0 - 1e-9);
        if (choice) {
            choice->refreshed_conflicts = static_cast<int>(saved_c.size());
            choice->proposed_vias = v1;
            choice->proposed_length = l1;
            choice->proposed_routed = st.routed;
            net_widen_box(n, choice->proposed_box.data());
        }
        if (st.routed < saved.routed || !better || introduced_conflicts(n, net_conflicts_)) {
            std::chrono::steady_clock::time_point rollback;
            if (choice) {
                choice->outcome = st.routed < saved.routed ? "lost_connections" : (!better ? "no_improvement" : "new_conflict");
                rollback = std::chrono::steady_clock::now();
            }
            stamp_net(n, -1);
            st = std::move(saved);
            stamp_net(n, +1);
            for (const auto& [o, prev] : saved_c) net_conflicts_[static_cast<std::size_t>(o)] = prev;
            if (choice) choice->rollback_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - rollback).count();
            continue;
        }
        net_conflicts_[static_cast<std::size_t>(n)] = 0;
        if (choice) choice->outcome = "committed";
        ++improved;
        vias_removed += v0 - v1;
    }
    via_cost_ = saved_via_cost;
    if (improved > 0)
        note(res, "clean-up rerouted " + std::to_string(improved) + " nets, removing " + std::to_string(vias_removed) +
                      " vias");
}

}  // namespace kr::grid_router
