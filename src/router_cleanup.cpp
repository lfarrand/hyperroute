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
    for (int n : order) {
        if (out_of_time()) break;
        NetState& st = states_[n];
        auto [v0, l0] = via_len(n);
        if (v0 == 0 || st.conns.empty() || conflicts(n) > 0) continue;
        NetState saved = st;
        int obx[4];
        const bool had_box = net_widen_box(n, obx);
        stamp_net(n, -1);
        std::vector<std::pair<int, int>> saved_c;
        if (had_box) refresh_conflicts_near(n, obx, &saved_c);
        check_conflicts_before(n);
        route_net(cx, n);
        stamp_net(n, +1);
        auto [v1, l1] = via_len(n);
        bool better = v1 < v0 || (v1 == v0 && l1 < l0 - 1e-9);
        if (st.routed < saved.routed || !better || introduced_conflicts(n, net_conflicts_)) {
            stamp_net(n, -1);
            st = std::move(saved);
            stamp_net(n, +1);
            for (const auto& [o, prev] : saved_c) net_conflicts_[static_cast<std::size_t>(o)] = prev;
            continue;
        }
        net_conflicts_[static_cast<std::size_t>(n)] = 0;
        ++improved;
        vias_removed += v0 - v1;
    }
    via_cost_ = saved_via_cost;
    if (improved > 0)
        note(res, "clean-up rerouted " + std::to_string(improved) + " nets, removing " + std::to_string(vias_removed) +
                      " vias");
}

}  // namespace kr::grid_router
