// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Item 208. CPU reference tables for a frozen wave and for one connection.
#include "router_internal.hpp"

#include <queue>

namespace kr::grid_router {

void GridRouter::build_wave_classes(const std::vector<int>& nets) {
    const auto start = profile_now();
    wave_classes_.clear();
    wave_class_of_.assign(plans_.size(), {});
    // A disk alone does not determine the exact clearance test at the rim.
    // Pair-specific rules cannot be shared between nets.
    using Member = std::pair<int, bool>;
    std::map<std::tuple<int, double, double, int>, std::vector<Member>> groups;
    for (int net : nets) {
        const auto& p = plans_[net];
        for (int i = 0; i <= static_cast<int>(p.has_neck); ++i) {
            const int disk = i ? p.neck_disk : p.track_disk;
            if (disk_single(disk)) continue;
            const int owner = policy_.active || partial_vias_active_ ? net : -1;
            groups[{disk, i ? w_def_ : p.w, p.c, owner}].emplace_back(net, i != 0);
        }
    }
    wave_classes_.reserve(groups.size());
    const auto cells = count_.size();
    for (const auto& [key, members] : groups) {
        const auto& disk = disk_of(std::get<0>(key));
        auto& table = wave_classes_.emplace_back();
        table.occupancy.resize(cells);
        table.blocker.resize(cells);
        const auto [net, neck] = members.front();
        Member other = members.front();
        for (auto [n, narrow] : members) {
            wave_class_of_[n][narrow] = &table;
            if (n != net) other = {n, narrow};
        }
        for (int l = 0; l < nl_; ++l)
            for (int y = 0; y < ny_; ++y)
                for (int x = 0; x < nx_; ++x) {
                    const auto j = idx(l, x, y);
                    table.blocker[j] = disk_blocker(l, x, y, disk);
                    int value = track_occupancy(net, l, x, y, neck, false, nullptr);
                    // The rim test excludes the querying net. The union of two
                    // different exclusions sees every stamped item. Both read
                    // the same uncorrected disk maximum.
                    if (!value && other.first != net && net_stamped_[net])
                        value = track_occupancy(other.first, l, x, y, other.second, false, nullptr);
                    table.occupancy[j] = static_cast<uint16_t>(value);
                }
    }
    auto& b = phase_open_.bounds;
    b.wave_tables += static_cast<long long>(groups.size());
    const std::uint64_t bytes = groups.size() * cells * (sizeof(uint16_t) + sizeof(int32_t));
    b.wave_peak_bytes = std::max(b.wave_peak_bytes, bytes);
    b.wave_build_seconds += std::chrono::duration<double>(profile_now() - start).count();
}

void GridRouter::finish_bounds() {
    distance_bound_active_ = false;
    wave_class_of_.clear();
    wave_classes_.clear();
    auto& b = phase_open_.bounds;
    for (auto& cx : ctx_) {
        b.wave_lookups += cx.bounds.wave_lookups;
        b.own_corrections += cx.bounds.own_corrections;
        b.distance_tables += cx.bounds.distance_tables;
        b.distance_bytes += cx.bounds.distance_bytes;
        b.distance_worker_seconds += cx.bounds.distance_worker_seconds;
        cx.bounds = {};
    }
}

// Reverse Dijkstra on the full static cell graph. Test a predecessor u -> v
// in FORWARD order: terminal exemptions, disk width and via landings belong
// to v. Direction costs include the layer scale. Bends, recent vias, history,
// occupancy and corridor restrictions are not properties of a static cell.
std::vector<double> GridRouter::static_distances(Ctx& cx, int net) {
    const auto start = std::chrono::steady_clock::now();
    const auto& p = plans_[net];
    const float via = static_cast<float>(cur_via_cost(cx));
    const bool policy_exact = policy_.dru_active || policy_.net_has_hard_keep_away(net);
    const bool fast = disk_single(p.track_disk) && !p.has_neck && !opt_.count_cost_first && !policy_.active &&
                      !(pass_index_ == 0 && !escape_fringe_.empty() && !escape_fringe_[net].empty());
    using Label = std::pair<double, int>;
    std::priority_queue<Label, std::vector<Label>, std::greater<>> queue;
    std::vector<double> dist(count_.size(), std::numeric_limits<double>::infinity());
    auto offer = [&](int u, double cost) {
        if (cost < dist[u]) {
            dist[u] = cost;
            queue.emplace(cost, u);
        }
    };
    for (int goal : cx.marked_goals) offer(goal, 0);
    while (!queue.empty()) {
        const auto [cost, v] = queue.top();
        queue.pop();
        if (cost != dist[v]) continue;
        int l, x, y;
        decode(v, l, x, y);
        if (policy_.net_layers_active && !policy_.is_layer_allowed(net, l)) continue;
        const auto flags = cx.nodes.get_idx(v).flags;
        const bool term = flags & kFlagTerm;
        const bool neck = p.has_neck && (flags & kFlagNeck);
        const auto& disk = disk_of(neck ? p.neck_disk : p.track_disk);
        const auto sc = static_cell_[v];
        const bool land = term || (disk.single ? cell_track_ok(sc, static_cast<uint32_t>(net))
                                               : static_and_wire_ok(net, l, x, y, disk));
        if (l >= 32 || !(cx.no_track_layers & (1u << l))) {
            for (int d = 0; d < 8; ++d) {
                const int xx = x - kDx[d], yy = y - kDy[d];
                if (xx < 0 || xx >= nx_ || yy < 0 || yy >= ny_) continue;
                const int u = v - kDx[d] - nx_ * kDy[d];
                const double next = cost + dir_step_[l][d];
                if (next >= dist[u]) continue;
                const bool narrow = neck || (p.has_neck && in_neck(cx, u));
                const auto both = sc | static_cell_[u];
                const bool zone = !disk.single && (has_wide_ ? (both & kStaticNearWide) : (narrow && (both & kStaticNear)));
                const bool precise = zone && (near_gap_.empty() || near_gap_[u] < p.near_thr || near_gap_[v] < p.near_thr);
                if (policy_exact) {
                    if (!exact_ok(cx, net, l, center(xx, yy), center(x, y), net_layer_width(net, l, narrow))) continue;
                } else {
                    if (!land && !precise) continue;
                    if (term || is_term(cx, u) || precise) {
                        if (!class_edge_ok(cx, net, u, d, narrow)) continue;
                    } else if ((fast || (narrow ? p.neck_exact_edges : p.exact_edges)) && (both & kStaticNear)) {
                        const auto blocker = edge_blocker(cx, u, d);
                        if (blocker != kFree && blocker != net) continue;
                    }
                }
                offer(u, next);
            }
        }
        if (cx.forbid_vias || nl_ == 1 || (!land && !(p.fanout && (flags & kFlagGoal)))) continue;
        if (partial_vias_active_ ? p.partial_transitions.empty() : (p.via < 0 || !via_static_ok(net, x, y))) continue;
        for (int from = 0; from < nl_; ++from) {
            if (from == l) continue;
            const int u = v + (from - l) * static_cast<int>(layer_cells_);
            if (!partial_vias_active_) {
                offer(u, cost + via);
                continue;
            }
            for (int i : p.partial_pair_cands[partial_pair_index(from, l)]) {
                const auto& tr = p.partial_transitions[i];
                if (std::all_of(tr.hops.begin(), tr.hops.end(), [&](int hop) {
                        return partial_via_static_ok(cx.qs, net, p.partial_vias[hop], center(x, y));
                    }))
                    offer(u, cost + via * tr.cost_mult);
            }
        }
    }
    ++cx.bounds.distance_tables;
    cx.bounds.distance_bytes += dist.size() * sizeof(double);
    cx.bounds.distance_worker_seconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    return dist;
}

}  // namespace kr::grid_router
