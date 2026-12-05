// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Clean-up: rerouting nets shorter and with fewer vias.
// Part of GridRouter: see router_internal.hpp.
#include "router_internal.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>
#include <vector>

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

bool GridRouter::through_hole_only(int net) const {
    const NetPlan& p = plans_[net];
    if (!p.routable || p.fanout || p.via < 0) return false;
    const Net& bn = b_.nets[net];
    bool any = false;
    for (std::size_t k = 0; k < bn.pads.size(); ++k) {
        if (p.off(k)) continue;
        any = true;
        const Pad& pad = b_.pads[bn.pads[k]];
        for (int l = 0; l < nl_; ++l)
            if (!pad.on_layer(l)) return false;
    }
    return any;
}

namespace {

int uses_of(const std::vector<Conn>& conns, int node, int skip_ci) {
    int uses = 0;
    for (int c = 0; c < static_cast<int>(conns.size()); ++c) {
        if (c == skip_ci) continue;
        for (int n : conns[static_cast<std::size_t>(c)].nodes)
            if (n == node) ++uses;
    }
    return uses;
}

int uses_all(const std::vector<Conn>& conns, int node) {
    int uses = 0;
    for (const auto& c : conns)
        for (int n : c.nodes)
            if (n == node) ++uses;
    return uses;
}

}  // namespace

bool GridRouter::next_return_pair(int net, const std::vector<std::array<int, 3>>& skip, int& ci, std::size_t& i,
                                  std::size_t& j) const {
    const auto& conns = states_[net].conns;
    for (int cix = 0; cix < static_cast<int>(conns.size()); ++cix) {
        const auto& nodes = conns[static_cast<std::size_t>(cix)].nodes;
        for (std::size_t ii = 0; ii + 1 < nodes.size(); ++ii) {
            if (node_l(nodes[ii]) == node_l(nodes[ii + 1])) continue;
            const int layer_a = node_l(nodes[ii]);
            const int layer_b = node_l(nodes[ii + 1]);
            std::size_t jj = ii + 1;
            while (jj + 1 < nodes.size() && node_l(nodes[jj]) == layer_b && node_l(nodes[jj + 1]) == layer_b) ++jj;
            if (jj + 1 >= nodes.size()) continue;
            if (node_l(nodes[jj]) != layer_b || node_l(nodes[jj + 1]) != layer_a) continue;
            const int entry = nodes[ii];
            const int exit_n = nodes[jj + 1];
            bool skipped = false;
            for (const auto& s : skip)
                if (s[0] == cix && s[1] == entry && s[2] == exit_n) skipped = true;
            if (skipped) continue;
            // The B-run has to belong to this connection alone. A shared entry or exit is a
            // junction the sibling stamp would block, so the whole-net pass takes that pair.
            bool shared = uses_of(conns, entry, cix) > 0 || uses_of(conns, exit_n, cix) > 0;
            for (std::size_t k = ii + 1; k <= jj && !shared; ++k)
                if (uses_all(conns, nodes[k]) > 1) shared = true;
            if (shared) continue;
            ci = cix;
            i = ii;
            j = jj;
            return true;
        }
    }
    return false;
}

bool GridRouter::has_return_pair(int net) const {
    const auto& conns = states_[net].conns;
    for (const auto& c : conns) {
        const auto& nodes = c.nodes;
        for (std::size_t ii = 0; ii + 1 < nodes.size(); ++ii) {
            if (node_l(nodes[ii]) == node_l(nodes[ii + 1])) continue;
            const int layer_a = node_l(nodes[ii]);
            const int layer_b = node_l(nodes[ii + 1]);
            std::size_t jj = ii + 1;
            while (jj + 1 < nodes.size() && node_l(nodes[jj]) == layer_b && node_l(nodes[jj + 1]) == layer_b) ++jj;
            if (jj + 1 < nodes.size() && node_l(nodes[jj]) == layer_b && node_l(nodes[jj + 1]) == layer_a) return true;
        }
    }
    return false;
}

void GridRouter::restore_stamped(int net, NetState saved, const std::vector<std::pair<int, int>>& saved_c) {
    stamp_net(net, -1);
    states_[net] = std::move(saved);
    stamp_net(net, +1);
    for (const auto& [o, prev] : saved_c) net_conflicts_[static_cast<std::size_t>(o)] = prev;
}

void GridRouter::remove_return_pairs(RouteResult& res, const std::vector<int>& order) {
    Ctx& cx = ctx_[0];
    int improved = 0, vias_removed = 0;
    for (int n : order) {
        if (out_of_time()) break;
        const NetPlan& plan = plans_[n];
        if (!plan.routable || plan.fanout || plan.via < 0) continue;
        // no_track_layers is a 32-bit mask. A board with more copper layers is left to the
        // whole-net pass, which does not need the mask.
        if (nl_ > 32) continue;
        if (states_[n].conns.empty() || conflicts(n) > 0) continue;
        mark_net_terms(cx, n);
        const int budget0 = via_len(n).first;
        std::vector<std::array<int, 3>> failed;
        for (int budget = budget0; budget > 0; --budget) {
            int ci = 0;
            std::size_t i = 0, j = 0;
            if (!next_return_pair(n, failed, ci, i, j)) break;
            const Conn& src = states_[n].conns[static_cast<std::size_t>(ci)];
            if (src.narrow.size() != src.nodes.size() || j + 1 >= src.nodes.size()) break;
            const int entry = src.nodes[i];
            const int exit_n = src.nodes[j + 1];
            const int layer_a = node_l(entry);
            const auto joined = joined_pads(n);
            NetState saved = states_[n];
            int obx[4];
            const bool had_box = net_widen_box(n, obx);
            stamp_net(n, -1);
            std::vector<std::pair<int, int>> saved_c;
            if (had_box) refresh_conflicts_near(n, obx, &saved_c);
            check_conflicts_before(n);
            const bool isolated = states_[n].conns.size() > 1;
            Conn held = states_[n].conns[static_cast<std::size_t>(ci)];
            if (isolated) {
                states_[n].conns.erase(states_[n].conns.begin() + ci);
                stamp_net(n, +1);
            }
            clear_flag(cx, cx.marked_goals, kFlagGoal);
            set_flag(cx, cx.marked_goals, exit_n, kFlagGoal);
            cx.goal_hash = detail::set_term(0x676f616c, static_cast<uint64_t>(exit_n));
            cx.forbid_vias = true;
            cx.no_track_layers = 0;
            for (int l = 0; l < nl_ && l < 32; ++l)
                if (l != layer_a) cx.no_track_layers |= 1u << l;
            cx.hcache_valid = false;
            int x0 = nx_, y0 = ny_, x1 = -1, y1 = -1;
            for (std::size_t k = i; k <= j + 1; ++k) {
                const int x = node_x(held.nodes[k]), y = node_y(held.nodes[k]);
                x0 = std::min(x0, x);
                y0 = std::min(y0, y);
                x1 = std::max(x1, x);
                y1 = std::max(y1, y);
            }
            // A bow of this many cells is cheaper than the pair at the elevated via cost below.
            const int margin = std::max(8, static_cast<int>(std::ceil(via_cost_ * 25.0)));
            const int rx0 = std::max(0, x0 - margin), ry0 = std::max(0, y0 - margin);
            const int rx1 = std::min(nx_ - 1, x1 + margin), ry1 = std::min(ny_ - 1, y1 + margin);
            Box tbox;
            tbox.add(Vec2{static_cast<double>(node_x(entry)), static_cast<double>(node_y(entry))});
            tbox.add(Vec2{static_cast<double>(node_x(exit_n)), static_cast<double>(node_y(exit_n))});
            std::vector<int> path;
            const bool found = search(cx, n, std::vector<int>{entry}, tbox, rx0, ry0, rx1, ry1, path);
            cx.forbid_vias = false;
            cx.no_track_layers = 0;
            cx.hcache_valid = false;
            clear_flag(cx, cx.marked_goals, kFlagGoal);
            cx.goal_hash = 0;
            if (isolated) {
                stamp_net(n, -1);
                states_[n].conns.insert(states_[n].conns.begin() + ci, held);
            }
            bool one_layer = path.size() >= 2;
            if (one_layer) {
                const int pl = node_l(path.front());
                for (int node : path)
                    if (node_l(node) != pl) one_layer = false;
            }
            const bool path_ok = found && one_layer && path.front() == entry && path.back() == exit_n;
            if (!path_ok) {
                stamp_net(n, +1);
                for (const auto& [o, prev] : saved_c) net_conflicts_[static_cast<std::size_t>(o)] = prev;
                failed.push_back({ci, entry, exit_n});
                continue;
            }
            std::vector<uint8_t> narrow(path.size(), 0);
            if (plan.has_neck)
                for (std::size_t k = 0; k < path.size(); ++k) narrow[k] = in_neck(cx, path[k]) ? 1 : 0;
            Conn merged;
            merged.nodes.insert(merged.nodes.end(), held.nodes.begin(), held.nodes.begin() + static_cast<std::ptrdiff_t>(i));
            merged.narrow.insert(merged.narrow.end(), held.narrow.begin(), held.narrow.begin() + static_cast<std::ptrdiff_t>(i));
            merged.nodes.insert(merged.nodes.end(), path.begin(), path.end());
            merged.narrow.insert(merged.narrow.end(), narrow.begin(), narrow.end());
            merged.nodes.insert(merged.nodes.end(), held.nodes.begin() + static_cast<std::ptrdiff_t>(j + 2), held.nodes.end());
            merged.narrow.insert(merged.narrow.end(), held.narrow.begin() + static_cast<std::ptrdiff_t>(j + 2), held.narrow.end());
            const int before = via_len(n).first;
            states_[n].conns[static_cast<std::size_t>(ci)] = std::move(merged);
            states_[n].junctions.clear();
            for (const auto& c : states_[n].conns) {
                if (c.nodes.empty()) continue;
                states_[n].junctions.push_back(c.nodes.front());
                states_[n].junctions.push_back(c.nodes.back());
            }
            stamp_net(n, +1);
            const int after = via_len(n).first;
            if (states_[n].routed < saved.routed || after >= before || introduced_conflicts(n, net_conflicts_) ||
                !keeps_joined_pads(joined, joined_pads(n))) {
                restore_stamped(n, std::move(saved), saved_c);
                failed.push_back({ci, entry, exit_n});
                continue;
            }
            net_conflicts_[static_cast<std::size_t>(n)] = 0;
            ++improved;
            vias_removed += before - after;
        }
        clear_flag(cx, cx.marked_terms, kFlagTerm);
        clear_flag(cx, cx.marked_necks, kFlagNeck);
        clear_own_sites(cx);
        cx.forbid_vias = false;
        cx.no_track_layers = 0;
        cx.hcache_valid = false;
    }
    if (improved > 0)
        note(res, "via-pair removal rerouted " + std::to_string(improved) + " stretches, removing " +
                      std::to_string(vias_removed) + " vias");
}

int GridRouter::reroute_layer_changes(RouteResult& res, const std::vector<int>& order) {
    Ctx& cx = ctx_[0];
    const double saved_via_cost = via_cost_;
    // One via priced at 80 times track. On the KiCad demos a same-layer path around a part can
    // be longer than 25 via-lengths, and a via that is still required has no same-layer path,
    // so the search takes it anyway.
    via_cost_ = saved_via_cost * 80.0;
    int considered = 0, improved = 0, vias_removed = 0;
    for (int n : order) {
        if (out_of_time()) break;
        const NetPlan& plan = plans_[n];
        if (!plan.routable || plan.fanout || plan.via < 0) continue;
        NetState& st = states_[n];
        const int v0 = via_len(n).first;
        if (v0 == 0 || st.conns.empty() || conflicts(n) > 0) continue;
        // Through-hole nets and return pairs at any via count, plus other signal nets with a
        // handful of vias. Eight covers the 2-to-6 trunks from the item 24 study and VCC,
        // which that study left at 7. A power net with dozens of vias stays out.
        const bool few_vias = v0 >= 2 && v0 <= 8;
        if (!through_hole_only(n) && !has_return_pair(n) && !few_vias) continue;
        ++considered;
        const auto joined = joined_pads(n);
        NetState saved = st;
        int obx[4];
        const bool had_box = net_widen_box(n, obx);
        stamp_net(n, -1);
        std::vector<std::pair<int, int>> saved_c;
        if (had_box) refresh_conflicts_near(n, obx, &saved_c);
        check_conflicts_before(n);
        cx.wide_route = true;
        route_net(cx, n);
        cx.wide_route = false;
        stamp_net(n, +1);
        const int v1 = via_len(n).first;
        if (st.routed < saved.routed || v1 >= v0 || introduced_conflicts(n, net_conflicts_) ||
            !keeps_joined_pads(joined, joined_pads(n))) {
            restore_stamped(n, std::move(saved), saved_c);
            continue;
        }
        net_conflicts_[static_cast<std::size_t>(n)] = 0;
        ++improved;
        vias_removed += v0 - v1;
    }
    via_cost_ = saved_via_cost;
    cx.wide_route = false;
    if (considered > 0)
        note(res, "layer-change reroute considered " + std::to_string(considered) + " nets, removed " +
                      std::to_string(vias_removed) + " vias on " + std::to_string(improved) + " nets");
    return vias_removed;
}

void GridRouter::reduce_layer_changes(RouteResult& res, const std::vector<int>& order) {
    // After clean-up's second chance, so a detour that completes a net cannot put a via pair back.
    if (out_of_time()) return;
    remove_return_pairs(res, order);
    if (out_of_time()) return;
    reroute_layer_changes(res, order);
}

void GridRouter::cleanup(RouteResult& res, const std::vector<int>& order) {
    if (opt_.wide_batch) {
        const double saved_via_cost = via_cost_;
        via_cost_ = saved_via_cost * 3;
        int improved = 0, vias_removed = 0;
        std::vector<int> cand;
        std::vector<std::pair<int, double>> old_vl;
        for (int n : order) {
            const NetState& st = states_[n];
            if (st.conns.empty() || conflicts(n) > 0) continue;
            auto vl = via_len(n);
            if (vl.first == 0) continue;
            cand.push_back(n);
            old_vl.push_back(vl);
        }
        if (!cand.empty() && !out_of_time()) {
            ++phase_open_.batches;
            phase_open_.batched_nets += static_cast<int>(cand.size());
            std::vector<NetState> old_states(cand.size());
            for (std::size_t k = 0; k < cand.size(); ++k) old_states[k] = states_[cand[k]];
            std::vector<std::size_t> cdisp(cand.size());
            std::iota(cdisp.begin(), cdisp.end(), std::size_t{0});
            std::stable_sort(cdisp.begin(), cdisp.end(), [&](std::size_t a, std::size_t b) {
                return plans_[cand[a]].hpwl > plans_[cand[b]].hpwl;
            });
            const long long e0 = cand.size() > 1 ? work_now().expansions : 0;
            pool_->run(
                cand.size(),
                [&](std::size_t ti, std::size_t rk) {
                    const std::size_t k = cdisp[rk];
                    Ctx& wcx = worker_ctx(ti);
                    const int n = cand[k];
                    wcx.concurrent = cand.size() > 1;
                    wcx.clipped = false;
                    wcx.clip_failed = false;
                    mark_own_stamp(wcx, n, old_states[k]);
                    route_net(wcx, n);
                    clear_own_stamp(wcx);
                    wcx.concurrent = false;
                },
                [&] { return out_of_time(); },
                WorkerPool::Deal::Spread, 0);
            commit_search_tables();
            if (cand.size() > 1) phase_open_.parallel_expansions += work_now().expansions - e0;
            std::vector<NetState> cand_states(cand.size());
            for (std::size_t k = 0; k < cand.size(); ++k) {
                cand_states[k] = std::move(states_[cand[k]]);
                states_[cand[k]] = std::move(old_states[k]);
            }
            for (std::size_t k = 0; k < cand.size(); ++k) {
                const int n = cand[k];
                NetState& st = states_[n];
                if (cand_states[k].routed < st.routed) continue;
                NetState saved = st;
                int obx[4];
                const bool had_box = net_widen_box(n, obx);
                stamp_net(n, -1);
                std::vector<std::pair<int, int>> saved_c;
                if (had_box) refresh_conflicts_near(n, obx, &saved_c);
                st = std::move(cand_states[k]);
                stamp_net(n, +1);
                auto [v1, l1] = via_len(n);
                auto [v0, l0] = old_vl[k];
                const bool better = v1 < v0 || (v1 == v0 && l1 < l0 - 1e-9);
                if (!better || introduced_conflicts(n, net_conflicts_)) {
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
        }
        via_cost_ = saved_via_cost;
        if (improved > 0)
            note(res, "clean-up rerouted " + std::to_string(improved) + " nets, removing " + std::to_string(vias_removed) +
                          " vias");
        return;
    }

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
            restore_stamped(n, std::move(saved), saved_c);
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
