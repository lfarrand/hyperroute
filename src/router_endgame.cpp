// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// The endgame after negotiation: settling conflicts, and the second chance.
// Part of GridRouter: see router_internal.hpp.
#include "router_internal.hpp"

namespace kr::grid_router {

void GridRouter::settle_conflicts(Ctx& cx, const std::vector<int>& order, EndgameTally& t) {
    net_conflicts_.assign(states_.size(), 0);
    for (int n : order)
        if (!states_[n].conns.empty()) net_conflicts_[static_cast<std::size_t>(n)] = conflicts(n);
    for (int guard = 0; guard < 4 * static_cast<int>(order.size()) + 4; ++guard) {
        int worst = -1, wc = 0, wconn = 0;
        for (int n : order) {
            int c = net_conflicts_[static_cast<std::size_t>(n)];
            if (c == 0) continue;
            int conn = states_[n].connections;
            if (worst < 0 || conn < wconn || (conn == wconn && c > wc)) {
                wc = c;
                wconn = conn;
                worst = n;
            }
        }
        if (worst < 0) break;
        ++t.resolved;
        // The net's clean connections, and the largest group of pads they still join.
        std::vector<Conn> seed;
        std::vector<uint8_t> seed_pads;
        const bool has_seed = clean_seed(worst, seed, seed_pads);
        const NetState saved = states_[worst];
        int obx[4];
        const bool had_box = net_widen_box(worst, obx);
        stamp_net(worst, -1);
        net_conflicts_[static_cast<std::size_t>(worst)] = 0;
        if (had_box) refresh_conflicts_near(worst, obx, nullptr);
        // Try a state; keep it if it introduces no conflict, else rip it up again.
        auto attempt = [&](auto&& build) {
            build();
            stamp_net(worst, +1);
            if (!introduced_conflicts(worst, net_conflicts_)) return true;
            stamp_net(worst, -1);
            return false;
        };
        // 1. Keep the clean connections and reroute only the pads the conflicting ones
        //    joined; big nets (GND) then keep most of their routing.
        if (has_seed && !out_of_time() && attempt([&] { route_net_from(cx, worst, seed, seed_pads); })) {
            ++t.partial;
            continue;
        }
        // 2. Reroute the whole net.
        if (!out_of_time() && attempt([&] { route_net(cx, worst); })) continue;
        // 3. Keep just the clean connections; their other pads stay unrouted.
        if (has_seed && attempt([&] { seed_state(worst, saved, seed, seed_pads); })) {
            ++t.trimmed;
            states_[worst].fate = 1;
            continue;
        }
        // 4. Remove the net.
        ++t.clashes;
        states_[worst] = saved;
        states_[worst].conns.clear();
        states_[worst].junctions.clear();
        states_[worst].routed = routed_count(worst, {});  // what existing copper still joins
        states_[worst].fate = 2;
    }
}

void GridRouter::second_chance(Ctx& cx, const std::vector<int>& order, int first_pass, EndgameTally& t) {
    for (int n : order) {
        NetState& st = states_[n];
        if (st.routed >= st.connections) continue;
        std::vector<Conn> seed;
        std::vector<uint8_t> seed_pads;
        bool has_seed = clean_seed(n, seed, seed_pads, /*need_conflict=*/false);
        // Passes 0-1 search without sharing (margin map, bounded window). Passes 2-3 search
        // the whole board with sharing allowed but priced far above any detour, then keep
        // the result only if it crosses no other net: the margin map and window of the
        // no-sharing search can miss a long legal detour that exact accounting accepts.
        bool kept = false;  // an earlier pass changed the net: its clean part must be recomputed
        for (int pass = std::max(first_pass, has_seed ? 0 : 1); pass < 4 && st.routed < st.connections; ++pass) {
            if (out_of_time()) break;
            if (pass == 2 && kept) {
                seed.clear();
                seed_pads.clear();
                has_seed = clean_seed(n, seed, seed_pads, /*need_conflict=*/false);
            }
            if (pass == 2 && !has_seed) continue;
            if (pass >= 2 && !extra_left()) break;
            NetState saved = st;
            int obx[4];
            const bool had_box = net_widen_box(n, obx);
            stamp_net(n, -1);
            const int saved_self_c = net_conflicts_[static_cast<std::size_t>(n)];
            net_conflicts_[static_cast<std::size_t>(n)] = 0;
            std::vector<std::pair<int, int>> saved_c;
            if (had_box) refresh_conflicts_near(n, obx, &saved_c);
            const bool penalised = pass >= 2;
            if (penalised) {
                hard_ = false;
                pres_ = kPenalisedPres;
                penalised_ = true;
                want_clean_ = true;
                extra_begin();
            }
            auto search = [&] {
                if (pass == 0 || pass == 2) route_net_from(cx, n, seed, seed_pads);
                else route_net(cx, n);
                return st.routed > saved.routed;
            };
            if (!penalised) {
                search();
            } else {
                // A path whose own vertices are clean can still sit inside a wider net's
                // clearance (its disk reaches further than this net's): bar those cells
                // and search again.
                begin_forbid(cx);
                const detail::ForbidRun fr = detail::run_forbid_rounds(
                    detail::kForbidRounds, search,
                    [&] {
                        stamp_net(n, +1);
                        const int barred = bar_reverse_conflicts(cx, n, net_conflicts_);
                        stamp_net(n, -1);
                        return barred;
                    },
                    [&] { st = saved; });
                cx.forbid_on = false;
                t.forbid_retries += fr.barred_rounds;
                t.forbid_exhausted += fr.exhausted ? 1 : 0;
            }
            if (penalised) {
                hard_ = true;
                pres_ = 0;
                penalised_ = false;
                want_clean_ = false;
                extra_end();
            }
            stamp_net(n, +1);
            if (st.routed <= saved.routed || introduced_conflicts(n, net_conflicts_)) {
                stamp_net(n, -1);
                st = std::move(saved);
                stamp_net(n, +1);
                net_conflicts_[static_cast<std::size_t>(n)] = saved_self_c;
                for (const auto& [o, prev] : saved_c) net_conflicts_[static_cast<std::size_t>(o)] = prev;
            } else {
                kept = true;
                if (penalised) ++t.penalised_wins;
            }
        }
    }
}

bool GridRouter::clean_seed(int net, std::vector<Conn>& seed_conns, std::vector<uint8_t>& seed_pads, bool need_conflict) const {
    if (plans_[net].fanout) return false;  // independent stubs, not a tree
    const NetState& st = states_[net];
    const auto& terms = plans_[net].terms;
    const std::size_t np = terms.size(), nc = st.conns.size();
    std::vector<char> bad(nc, 0);
    std::size_t nbad = 0;
    for (std::size_t i = 0; i < nc; ++i)
        if (conn_conflicts(net, st.conns[i]) > 0) {
            bad[i] = 1;
            ++nbad;
        }
    if ((need_conflict && nbad == 0) || nbad == nc) return false;
    // Union-find over pads [0, np) and connections [np, np + nc): two elements join when
    // they share a grid node (a connection ends exactly on a pad terminal or on the tree).
    std::vector<int> parent(np + nc);
    for (std::size_t i = 0; i < parent.size(); ++i) parent[i] = static_cast<int>(i);
    auto find = [&](int a) {
        while (parent[a] != a) a = parent[a] = parent[parent[a]];
        return a;
    };
    auto unite = [&](int a, int b) {
        a = find(a);
        b = find(b);
        if (a != b) parent[std::max(a, b)] = std::min(a, b);
    };
    std::unordered_map<int, int> owner;
    auto touch = [&](int node, int elem) {
        auto [it, fresh] = owner.emplace(node, elem);
        if (!fresh) unite(it->second, elem);
    };
    for (std::size_t k = 0; k < np; ++k)
        for (int n : terms[k]) touch(n, static_cast<int>(k));
    for (std::size_t i = 0; i < nc; ++i)
        if (!bad[i])
            for (int n : st.conns[i].nodes) touch(n, static_cast<int>(np + i));
    std::vector<int> size(np + nc, 0);
    int root = -1;
    for (std::size_t k = 0; k < np; ++k) {
        if (terms[k].empty()) continue;
        int r = find(static_cast<int>(k));
        if (++size[r] > (root < 0 ? 0 : size[root])) root = r;
    }
    if (root < 0 || size[root] < 2) return false;
    seed_pads.assign(np, 0);
    for (std::size_t k = 0; k < np; ++k)
        if (!terms[k].empty() && find(static_cast<int>(k)) == root) seed_pads[k] = 1;
    seed_conns.clear();
    for (std::size_t i = 0; i < nc; ++i)
        if (!bad[i] && find(static_cast<int>(np + i)) == root) seed_conns.push_back(st.conns[i]);
    return true;
}

void GridRouter::seed_state(int net, const NetState& base, const std::vector<Conn>& seed, const std::vector<uint8_t>& pads) {
    NetState& st = states_[net];
    st = base;
    st.conns = seed;
    st.junctions.clear();
    for (const auto& c : seed) {
        st.junctions.push_back(c.nodes.front());
        st.junctions.push_back(c.nodes.back());
    }
    st.routed = routed_count(net, pads);
}

bool GridRouter::net_widen_box(int net, int bx[4]) const {
    if (states_[net].conns.empty()) return false;
    const auto& nb = net_box_[static_cast<std::size_t>(net)];
    bx[0] = nb[0];
    bx[1] = nb[1];
    bx[2] = nb[2];
    bx[3] = nb[3];
    return widen_box(bx);
}

void GridRouter::refresh_conflicts_near(int skip, const int bx[4], std::vector<std::pair<int, int>>* saved) {
    for (std::size_t o = 0; o < states_.size(); ++o) {
        if (static_cast<int>(o) == skip || net_conflicts_[o] == 0 || states_[o].conns.empty()) continue;
        if (!boxes_overlap(net_box_[o].data(), bx)) continue;
        const int prev = net_conflicts_[o];
        const int now = conflicts(static_cast<int>(o));
        if (now != prev) {
            if (saved) saved->emplace_back(static_cast<int>(o), prev);
            net_conflicts_[o] = now;
        }
    }
}

bool GridRouter::introduced_conflicts(int net, const std::vector<int>& before) const {
    if (states_[net].conns.empty()) return false;
    Timed timed(conflict_calls_, conflict_seconds_, conflict_depth_);
    if (conflicts(net) > 0) return true;
    int bx[4];
    if (!net_widen_box(net, bx)) return false;
    for (std::size_t o = 0; o < states_.size(); ++o) {
        if (static_cast<int>(o) == net || states_[o].conns.empty()) continue;
        if (!boxes_overlap(net_box_[o].data(), bx)) continue;
        const int now = before[o] == 0 ? conflicts_in(static_cast<int>(o), bx) : conflicts(static_cast<int>(o));
        if (now > before[o]) return true;
    }
    return false;
}

}  // namespace kr::grid_router
