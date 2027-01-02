// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Clean-up: rerouting nets shorter and with fewer vias.
// Part of GridRouter: see router_internal.hpp.
#include "router_internal.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <unordered_map>
#include <utility>
#include <vector>

namespace kr::grid_router {

namespace {

// Weighted A* and deterministic per-search caps for the post-route via-reduction passes.
// Via reduction only keeps a path with strictly fewer vias and zero conflicts, so a
// weighted search avoids flooding an entire 2D ellipse when searching for a same-layer
// detour, and the fixed expansion cap prevents blocked searches from blowing past the
// post-route work budget.
constexpr double kViaReduceWeight = 1.5;
constexpr double kViaSwapWeight = 2.5;
constexpr long long kViaFastExpLimit = 500;  // strictly < 512 active_trigger: 0 B=4 coarse exp
constexpr long long kViaPairExpLimit = 4000;
constexpr long long kViaConnExpLimit = 4000;
constexpr long long kViaSwapExpLimit = 2500;
constexpr long long kViaSwap1ExpLimit = 1500;
constexpr long long kViaSwapBlockerExpLimit = 2500;
// Present-congestion cost during via_swap's penalised search (with negotiation history cleared):
// prefers ~15-cell free detours over crossing a track while crossing 1-3 blockers cleanly.
constexpr float kViaSwapPres = 6.0f;
// Disjoint-layer elevated multiplier: when source and goal layers are disjoint, layer_via_lb
// cancels the first via's cost while heavily penalising any second via.
constexpr double kViaDisjointMult = 20.0;
// Moderate multiplier when at least 2 vias may be needed (e.g. same-layer >= 4-via connections),
// so A* can cross layers within its expansion cap.
constexpr double kViaMultiMult = 6.0;
constexpr std::size_t kWholeNetMaxConns = 4;
constexpr std::size_t kViaSwapMaxBlockerConns = 8;
// Deterministic expansion budget for post-route via reduction (item 16: "Budget in expansions").
// Bounded as a share of the run's expansions prior to via reduction so no board exceeds the
// 5% regression work ceiling over pc/0015, with a floor for small synthetic boards.
constexpr long long kViaReduceWorkFloor = 100'000;
constexpr long long kViaPairWorkFloor = 15'000;
constexpr long long kViaReduceWorkCap = 12'000'000;
constexpr double kViaReduceWorkShare = 0.055;

int path_vias(const std::vector<int>& nodes, int layer_stride) {
    int v = 0;
    for (std::size_t k = 0; k + 1 < nodes.size(); ++k)
        if (nodes[k] / layer_stride != nodes[k + 1] / layer_stride) ++v;
    return v;
}

}  // namespace

std::pair<int, double> GridRouter::via_len(int net, const Ctx* cx) const {
    int vias = 0;
    double len = 0;
    for (const auto& c : state_of(cx, net).conns)
        for (std::size_t k = 0; k + 1 < c.nodes.size(); ++k) {
            int a = c.nodes[k], b = c.nodes[k + 1];
            if (node_l(a) != node_l(b)) {
                if (!is_pad_layer_bridge(net, a, b)) ++vias;
            } else {
                len += len2(node_x(a) - node_x(b), node_y(a) - node_y(b));
            }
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

bool GridRouter::next_return_pair(int net, const std::vector<std::array<int, 3>>& skip, int& ci, std::size_t& i,
                                  std::size_t& j, const Ctx* cx) const {
    const auto& conns = state_of(cx, net).conns;
    // Build O(N) occurrence counts lazily only if a candidate pair is actually encountered.
    bool built_counts = false;
    RouteMap<int, int> total_uses;
    RouteMap<int, int> conn_owner;  // cix if unique to cix, -1 if seen in >=2 conns
    auto ensure_counts = [&]() {
        if (built_counts) return;
        built_counts = true;
        for (int c = 0; c < static_cast<int>(conns.size()); ++c) {
            for (int nd : conns[static_cast<std::size_t>(c)].nodes) {
                ++total_uses[nd];
                auto [it, fresh] = conn_owner.emplace(nd, c);
                if (!fresh && it->second != c) it->second = -1;
            }
        }
    };
    auto used_other = [&](int nd, int cix) {
        auto it = conn_owner.find(nd);
        return it != conn_owner.end() && it->second != cix;
    };
    for (int cix = 0; cix < static_cast<int>(conns.size()); ++cix) {
        const auto& nodes = conns[static_cast<std::size_t>(cix)].nodes;
        for (std::size_t ii = 0; ii + 1 < nodes.size(); ++ii) {
            if (!is_real_via_step(net, nodes[ii], nodes[ii + 1])) continue;
            const int layer_a = node_l(nodes[ii]);
            const int layer_b = node_l(nodes[ii + 1]);
            std::size_t jj = ii + 1;
            while (jj + 1 < nodes.size() && node_l(nodes[jj]) == layer_b && node_l(nodes[jj + 1]) == layer_b) ++jj;
            if (jj + 1 >= nodes.size()) continue;
            if (node_l(nodes[jj]) != layer_b || node_l(nodes[jj + 1]) != layer_a ||
                !is_real_via_step(net, nodes[jj], nodes[jj + 1]))
                continue;
            const int entry = nodes[ii];
            const int exit_n = nodes[jj + 1];
            bool skipped = false;
            for (const auto& s : skip)
                if (s[0] == cix && s[1] == entry && s[2] == exit_n) skipped = true;
            if (skipped) continue;
            ensure_counts();
            // The B-run has to belong to this connection alone. A shared entry or exit is a
            // junction the sibling stamp would block, so the whole-net pass takes that pair.
            bool shared = used_other(entry, cix) || used_other(exit_n, cix);
            for (std::size_t k = ii + 1; k <= jj && !shared; ++k) {
                auto it = total_uses.find(nodes[k]);
                if (it != total_uses.end() && it->second > 1) shared = true;
            }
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
            if (!is_real_via_step(net, nodes[ii], nodes[ii + 1])) continue;
            const int layer_a = node_l(nodes[ii]);
            const int layer_b = node_l(nodes[ii + 1]);
            std::size_t jj = ii + 1;
            while (jj + 1 < nodes.size() && node_l(nodes[jj]) == layer_b && node_l(nodes[jj + 1]) == layer_b) ++jj;
            if (jj + 1 < nodes.size() && node_l(nodes[jj]) == layer_b && node_l(nodes[jj + 1]) == layer_a &&
                is_real_via_step(net, nodes[jj], nodes[jj + 1]))
                return true;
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

int GridRouter::remove_return_pairs(RouteResult& res, const std::vector<int>& order, long long limit_exp) {
    Ctx& cx = ctx_[0];
    int improved = 0, vias_removed = 0;
    bool hit_budget = false;
    auto record = [&](int net, const char* outcome, int old_v, int new_v, long long e0, long long c0, long long s0) {
        const long long exp = cx.expansions + cx.coarse_expansions - e0;
        const long long coarse = cx.coarse_expansions - c0;
        const long long srch = cx.searches - s0;
        phase_open_.via_attempts.push_back({b_.nets[net].name, "return_pair", outcome, old_v, new_v, exp, coarse, srch});
        log("via-pair " + b_.nets[net].name + " outcome=" + outcome + " vias=" + std::to_string(old_v) + "->" +
            std::to_string(new_v) + " exp=" + std::to_string(exp) + " coarse=" + std::to_string(coarse) +
            " searches=" + std::to_string(srch));
    };
    for (int n : order) {
        if (out_of_time()) break;
        if (total_expansions() >= limit_exp) {
            hit_budget = true;
            break;
        }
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
            if (out_of_time()) break;
            if (total_expansions() >= limit_exp) {
                hit_budget = true;
                break;
            }
            int ci = 0;
            std::size_t i = 0, j = 0;
            if (!next_return_pair(n, failed, ci, i, j)) break;
            const Conn& src = states_[n].conns[static_cast<std::size_t>(ci)];
            if (src.narrow.size() != src.nodes.size() || j + 1 >= src.nodes.size()) break;
            const int entry = src.nodes[i];
            const int exit_n = src.nodes[j + 1];
            const int layer_a = node_l(entry);
            uint32_t pour_mask = 0;
            for (const auto& pl : b_.planes)
                if (pl.net != n && pl.layer >= 0 && pl.layer < 32) pour_mask |= 1u << pl.layer;
            const uint32_t all_layers_mask = nl_ >= 32 ? ~0u : ((1u << nl_) - 1u);
            if ((board_2l_via_min_ || board_has_hybrid_pad_cluster_) &&
                (pour_mask & all_layers_mask) == all_layers_mask)
                pour_mask = 0u;
            const bool on_foreign_pour = layer_a >= 0 && layer_a < 32 && (pour_mask & (1u << layer_a)) != 0u;
            if (on_foreign_pour) {
                failed.push_back({ci, entry, exit_n});
                continue;
            }
            const int before = via_len(n).first;
            const long long e0 = cx.expansions + cx.coarse_expansions;
            const long long c0 = cx.coarse_expansions;
            const long long s0 = cx.searches;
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
            cx.search_weight = kViaReduceWeight;
            cx.exp_limit = kViaPairExpLimit;
            cx.heur_cap = 0;
            cx.hcache_valid = false;
            int x0 = nx_, y0 = ny_, x1 = -1, y1 = -1;
            for (std::size_t k = i; k <= j + 1; ++k) {
                const int x = node_x(held.nodes[k]), y = node_y(held.nodes[k]);
                x0 = std::min(x0, x);
                y0 = std::min(y0, y);
                x1 = std::max(x1, x);
                y1 = std::max(y1, y);
            }
            // Cap the search margin to the return pair's own span so short bridges stay local
            // without flooding the entire board in coarse-heuristic searches.
            const int span = std::max(x1 - x0, y1 - y0);
            const int margin = std::clamp(span / 2 + 48, 48, 180);
            const int rx0 = std::max(0, x0 - margin), ry0 = std::max(0, y0 - margin);
            const int rx1 = std::min(nx_ - 1, x1 + margin), ry1 = std::min(ny_ - 1, y1 + margin);
            Box tbox;
            tbox.add(Vec2{static_cast<double>(node_x(entry)), static_cast<double>(node_y(entry))});
            tbox.add(Vec2{static_cast<double>(node_x(exit_n)), static_cast<double>(node_y(exit_n))});
            std::vector<int> path;
            const bool found = search(cx, n, std::vector<int>{entry}, tbox, rx0, ry0, rx1, ry1, path);
            const bool capped = !found && cx.limit_hit;
            cx.forbid_vias = false;
            cx.no_heur = false;
            cx.no_track_layers = 0;
            cx.search_weight = 0.0;
            cx.exp_limit = 0;
            cx.heur_cap = 0;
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
                record(n, found ? "bad_path" : (capped ? "cap_hit" : "no_path"), before, before, e0, c0, s0);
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
                const char* why = states_[n].routed < saved.routed             ? "lost_connections"
                                  : after >= before                            ? "no_via_drop"
                                  : !keeps_joined_pads(joined, joined_pads(n)) ? "lost_pad"
                                                                               : "new_conflict";
                record(n, why, before, after, e0, c0, s0);
                restore_stamped(n, std::move(saved), saved_c);
                failed.push_back({ci, entry, exit_n});
                continue;
            }
            net_conflicts_[static_cast<std::size_t>(n)] = 0;
            ++improved;
            vias_removed += before - after;
            record(n, "accepted", before, after, e0, c0, s0);
        }
        clear_flag(cx, cx.marked_terms, kFlagTerm);
        clear_flag(cx, cx.marked_necks, kFlagNeck);
        clear_own_sites(cx);
        cx.forbid_vias = false;
        cx.no_heur = false;
        cx.no_track_layers = 0;
        cx.search_weight = 0.0;
        cx.exp_limit = 0;
        cx.hcache_valid = false;
        if (hit_budget) break;
    }
    if (improved > 0)
        note(res, "via-pair removal rerouted " + std::to_string(improved) + " stretches, removing " +
                      std::to_string(vias_removed) + " vias");
    return vias_removed;
}

bool GridRouter::split_without_conn(int net, int skip_ci, std::vector<int>& comp_a, std::vector<int>& comp_b,
                                    const Ctx* cx) const {
    const NetPlan& p = plans_[net];
    const NetState& st = state_of(cx, net);
    const std::size_t np = p.terms.size();
    const std::size_t nc = st.conns.size();
    if (skip_ci < 0 || static_cast<std::size_t>(skip_ci) >= nc) return false;
    const auto& skipped = st.conns[static_cast<std::size_t>(skip_ci)].nodes;
    if (skipped.size() < 2) return false;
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
    if (p.group.size() == np) {
        for (std::size_t k = 0; k < np; ++k)
            if (p.group[k] >= 0) unite(static_cast<int>(k), p.rep[k]);
    }
    RouteMap<int, int> owner;
    auto touch = [&](int node, int elem) {
        auto [it, fresh] = owner.emplace(node, elem);
        if (!fresh) unite(it->second, elem);
    };
    for (std::size_t k = 0; k < np; ++k)
        for (int n : p.terms[k]) touch(n, static_cast<int>(k));
    for (std::size_t i = 0; i < nc; ++i) {
        if (static_cast<int>(i) == skip_ci) continue;
        for (int n : st.conns[i].nodes) touch(n, static_cast<int>(np + i));
    }
    auto it_a = owner.find(skipped.front());
    auto it_b = owner.find(skipped.back());
    if (it_a == owner.end() || it_b == owner.end()) return false;
    const int ra = find(it_a->second);
    const int rb = find(it_b->second);
    if (ra == rb) return false;
    // Refuse to replace a connection that serves as a junction for a third component (e.g. a
    // pad or sibling branch touching an interior node of `skipped`): reconnecting only `ra`
    // and `rb` would orphan that third component.
    for (int node : skipped) {
        auto it = owner.find(node);
        if (it == owner.end()) continue;
        const int r = find(it->second);
        if (r != ra && r != rb) return false;
    }
    comp_a.clear();
    comp_b.clear();
    for (std::size_t k = 0; k < np; ++k) {
        const int rk = find(static_cast<int>(k));
        if (rk == ra) comp_a.insert(comp_a.end(), p.terms[k].begin(), p.terms[k].end());
        else if (rk == rb) comp_b.insert(comp_b.end(), p.terms[k].begin(), p.terms[k].end());
    }
    for (std::size_t i = 0; i < nc; ++i) {
        if (static_cast<int>(i) == skip_ci) continue;
        const int ri = find(static_cast<int>(np + i));
        if (ri == ra) comp_a.insert(comp_a.end(), st.conns[i].nodes.begin(), st.conns[i].nodes.end());
        else if (ri == rb) comp_b.insert(comp_b.end(), st.conns[i].nodes.begin(), st.conns[i].nodes.end());
    }
    std::sort(comp_a.begin(), comp_a.end());
    comp_a.erase(std::unique(comp_a.begin(), comp_a.end()), comp_a.end());
    std::sort(comp_b.begin(), comp_b.end());
    comp_b.erase(std::unique(comp_b.begin(), comp_b.end()), comp_b.end());
    return !comp_a.empty() && !comp_b.empty();
}

int GridRouter::reroute_layer_changes(RouteResult& res, const std::vector<int>& order, long long limit_exp, bool& hit_budget) {
    if (opt_.wide_batch && !spec_master_ && pool_)
        return reroute_layer_changes_parallel(res, order, limit_exp, hit_budget);
    Ctx& cx = ctx_[0];
    const double saved_via_cost = via_cost_;
    const int layer_stride = nx_ * ny_;
    int considered = 0, vias_removed = 0;
    auto foreign_pour_mask = [&](int net) -> uint32_t {
        uint32_t m = 0;
        for (const auto& pl : b_.planes)
            if (pl.net != net && pl.layer >= 0 && pl.layer < 32) m |= 1u << pl.layer;
        const uint32_t all_layers_mask = nl_ >= 32 ? ~0u : ((1u << nl_) - 1u);
        // When every copper layer carries a foreign pour on a 2-layer THT/hybrid or --minimize-vias
        // board (e.g. Redox Rev 1 with GND pours on both F.Cu and B.Cu), signals already route on
        // poured layers; masking all layers would paralyze via reduction.
        if ((board_2l_via_min_ || board_has_hybrid_pad_cluster_) && (m & all_layers_mask) == all_layers_mask)
            return 0u;
        return m;
    };
    std::vector<uint8_t> net_seen(states_.size(), 0);
    std::vector<uint8_t> net_improved_flag(states_.size(), 0);

    auto record = [&](int net, const char* mode, const char* outcome, int old_v, int new_v, long long e0, long long c0,
                      long long s0) {
        const long long srch = cx.searches - s0;
        if (srch <= 0) return;
        const long long exp = cx.expansions + cx.coarse_expansions - e0;
        const long long coarse = cx.coarse_expansions - c0;
        phase_open_.via_attempts.push_back({b_.nets[net].name, mode, outcome, old_v, new_v, exp, coarse, srch});
        log(std::string("layer-reroute ") + b_.nets[net].name + " mode=" + mode + " outcome=" + outcome +
            " vias=" + std::to_string(old_v) + "->" + std::to_string(new_v) + " exp=" + std::to_string(exp) +
            " coarse=" + std::to_string(coarse) + " searches=" + std::to_string(srch));
    };

    auto rebuild_junctions = [](NetState& st) {
        st.junctions.clear();
        for (const auto& c : st.conns) {
            if (c.nodes.empty()) continue;
            st.junctions.push_back(c.nodes.front());
            st.junctions.push_back(c.nodes.back());
        }
    };

    auto make_narrow = [&](const NetPlan& plan, const std::vector<int>& path) {
        std::vector<uint8_t> narrow(path.size(), 0);
        if (plan.has_neck)
            for (std::size_t k = 0; k < path.size(); ++k) narrow[k] = in_neck(cx, path[k]) ? 1 : 0;
        return narrow;
    };

    auto reset_search = [&]() {
        via_cost_ = saved_via_cost;
        hard_ = true;
        pres_ = 0;
        penalised_ = false;
        cx.forbid_vias = false;
        cx.wide_route = false;
        cx.no_heur = false;
        cx.heur_cap = 0;
        cx.no_track_layers = 0;
        cx.search_weight = 0.0;
        cx.exp_limit = 0;
        cx.via_budget = -1;
        cx.must_join = nullptr;
        cx.hcache_valid = false;
        clear_flag(cx, cx.marked_goals, kFlagGoal);
        cx.goal_hash = 0;
    };

    // Split net `net` around sub-stretch [cut_a .. cut_b] of connection `ci`. When the full
    // connection is requested, delegates directly to split_without_conn. When a connection has an
    // interior 3-way T-junction, sub-stretches between junction vertices can still be replaced
    // safely while keeping the prefix/suffix intact in their respective components.
    auto split_stretch = [&](int net, int ci, std::size_t cut_a, std::size_t cut_b, std::vector<int>& comp_a,
                             std::vector<int>& comp_b) -> bool {
        const NetState& st = states_[net];
        if (ci < 0 || static_cast<std::size_t>(ci) >= st.conns.size()) return false;
        const auto& nodes = st.conns[static_cast<std::size_t>(ci)].nodes;
        const std::size_t sz = nodes.size();
        if (cut_a >= cut_b || cut_b >= sz) return false;
        if (cut_a == 0 && cut_b + 1 == sz) return split_without_conn(net, ci, comp_a, comp_b);

        const NetPlan& p = plans_[net];
        const std::size_t np = p.terms.size();
        const std::size_t nc = st.conns.size();
        const std::size_t pref_id = np + nc;
        const std::size_t suff_id = np + nc + 1;
        std::vector<int> parent(np + nc + 2);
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
        if (p.group.size() == np) {
            for (std::size_t k = 0; k < np; ++k)
                if (p.group[k] >= 0) unite(static_cast<int>(k), p.rep[k]);
        }
        RouteMap<int, int> owner;
        auto touch = [&](int node, int elem) {
            auto [it, fresh] = owner.emplace(node, elem);
            if (!fresh) unite(it->second, elem);
        };
        for (std::size_t k = 0; k < np; ++k)
            for (int nd : p.terms[k]) touch(nd, static_cast<int>(k));
        for (std::size_t i = 0; i < nc; ++i) {
            if (static_cast<int>(i) == ci) continue;
            for (int nd : st.conns[i].nodes) touch(nd, static_cast<int>(np + i));
        }
        if (cut_a > 0)
            for (std::size_t k = 0; k <= cut_a; ++k) touch(nodes[k], static_cast<int>(pref_id));
        if (cut_b + 1 < sz)
            for (std::size_t k = cut_b; k < sz; ++k) touch(nodes[k], static_cast<int>(suff_id));

        auto it_a = owner.find(nodes[cut_a]);
        auto it_b = owner.find(nodes[cut_b]);
        if (it_a == owner.end() || it_b == owner.end()) return false;
        const int ra = find(it_a->second);
        const int rb = find(it_b->second);
        if (ra == rb) return false;
        for (std::size_t k = cut_a + 1; k < cut_b; ++k) {
            auto it = owner.find(nodes[k]);
            if (it == owner.end()) continue;
            const int r = find(it->second);
            if (r != ra && r != rb) return false;
        }
        comp_a.clear();
        comp_b.clear();
        for (std::size_t k = 0; k < np; ++k) {
            const int rk = find(static_cast<int>(k));
            if (rk == ra) comp_a.insert(comp_a.end(), p.terms[k].begin(), p.terms[k].end());
            else if (rk == rb) comp_b.insert(comp_b.end(), p.terms[k].begin(), p.terms[k].end());
        }
        for (std::size_t i = 0; i < nc; ++i) {
            if (static_cast<int>(i) == ci) continue;
            const int ri = find(static_cast<int>(np + i));
            if (ri == ra) comp_a.insert(comp_a.end(), st.conns[i].nodes.begin(), st.conns[i].nodes.end());
            else if (ri == rb) comp_b.insert(comp_b.end(), st.conns[i].nodes.begin(), st.conns[i].nodes.end());
        }
        if (cut_a > 0) {
            const int rp = find(static_cast<int>(pref_id));
            if (rp == ra) comp_a.insert(comp_a.end(), nodes.begin(), nodes.begin() + static_cast<std::ptrdiff_t>(cut_a + 1));
            else if (rp == rb)
                comp_b.insert(comp_b.end(), nodes.begin(), nodes.begin() + static_cast<std::ptrdiff_t>(cut_a + 1));
        }
        if (cut_b + 1 < sz) {
            const int rs = find(static_cast<int>(suff_id));
            if (rs == ra) comp_a.insert(comp_a.end(), nodes.begin() + static_cast<std::ptrdiff_t>(cut_b), nodes.end());
            else if (rs == rb) comp_b.insert(comp_b.end(), nodes.begin() + static_cast<std::ptrdiff_t>(cut_b), nodes.end());
        }
        std::sort(comp_a.begin(), comp_a.end());
        comp_a.erase(std::unique(comp_a.begin(), comp_a.end()), comp_a.end());
        std::sort(comp_b.begin(), comp_b.end());
        comp_b.erase(std::unique(comp_b.begin(), comp_b.end()), comp_b.end());
        return !comp_a.empty() && !comp_b.empty();
    };

    // Collect via-bearing stretches of connection `ci`: whole connection if it has no interior
    // 3-way junction, otherwise junction-delimited sub-stretches that contain at least one via.
    auto via_stretches = [&](int net, int ci) -> std::vector<std::pair<std::size_t, std::size_t>> {
        std::vector<std::pair<std::size_t, std::size_t>> out;
        const NetState& st = states_[net];
        if (ci < 0 || static_cast<std::size_t>(ci) >= st.conns.size()) return out;
        const auto& nodes = st.conns[static_cast<std::size_t>(ci)].nodes;
        const std::size_t sz = nodes.size();
        if (sz < 2 || path_vias(nodes, layer_stride) == 0) return out;
        if (st.conns.size() == 1 && plans_[net].terms.size() <= 2) {
            out.push_back({0, sz - 1});
            return out;
        }
        // Build O(N) sibling-node & pad tables to locate interior junction cuts without O(N^2) scans.
        RouteMap<int, uint8_t> sibling;
        for (int c = 0; c < static_cast<int>(st.conns.size()); ++c) {
            if (c == ci) continue;
            for (int nd : st.conns[static_cast<std::size_t>(c)].nodes) sibling[nd] = 1;
        }
        const NetPlan& p = plans_[net];
        RouteMap<int, int> pad_at;
        for (std::size_t k = 0; k < p.terms.size(); ++k)
            for (int nd : p.terms[k]) pad_at.emplace(nd, static_cast<int>(k));
        std::vector<std::size_t> cuts{0};
        int prev_pad = -1;
        if (auto it = pad_at.find(nodes[0]); it != pad_at.end()) prev_pad = it->second;
        for (std::size_t k = 1; k + 1 < sz; ++k) {
            bool is_cut = sibling.count(nodes[k]) > 0;
            if (!is_cut) {
                if (auto it = pad_at.find(nodes[k]); it != pad_at.end() && it->second != prev_pad) {
                    is_cut = true;
                    prev_pad = it->second;
                }
            }
            if (is_cut) cuts.push_back(k);
        }
        cuts.push_back(sz - 1);
        for (std::size_t s = 0; s + 1 < cuts.size(); ++s) {
            int v = 0;
            for (std::size_t k = cuts[s]; k < cuts[s + 1]; ++k)
                if (nodes[k] / layer_stride != nodes[k + 1] / layer_stride) ++v;
            if (v > 0) out.push_back({cuts[s], cuts[s + 1]});
        }
        return out;
    };

    // Single-window search between two node sets `set_a` and `set_b`, orienting the smaller
    // bounding box as goals so the octile heuristic stays tight even on sprawling power trees
    // (same-layer power daisy-chaining) and avoiding duplicate window+fallback coarse builds.
    auto search_between = [&](int net, const std::vector<int>& set_a, const std::vector<int>& set_b, bool forbid_vias,
                              uint32_t allow_mask, double via_mult, double search_wt, long long exp_limit,
                              std::vector<int>& path, bool& capped) -> bool {
        capped = false;
        if (set_a.empty() || set_b.empty()) return false;
        auto bbox_of = [&](const std::vector<int>& v) {
            Box b;
            for (int u : v) b.add(Vec2{static_cast<double>(node_x(u)), static_cast<double>(node_y(u))});
            return b;
        };
        const Box ba = bbox_of(set_a), bb = bbox_of(set_b);
        const double area_a = (ba.x1 - ba.x0 + 1.0) * (ba.y1 - ba.y0 + 1.0);
        const double area_b = (bb.x1 - bb.x0 + 1.0) * (bb.y1 - bb.y0 + 1.0);
        const bool a_is_goal = area_a < area_b || (area_a == area_b && set_a.size() <= set_b.size());
        const std::vector<int>& goals = a_is_goal ? set_a : set_b;
        const std::vector<int>& all_src = a_is_goal ? set_b : set_a;
        const Box& gbox = a_is_goal ? ba : bb;
        const Box& sbox_all = a_is_goal ? bb : ba;

        auto dist_to_gbox = [&](int u) {
            const double x = static_cast<double>(node_x(u)), y = static_cast<double>(node_y(u));
            const double dx = std::max(0.0, std::max(gbox.x0 - x, x - gbox.x1));
            const double dy = std::max(0.0, std::max(gbox.y0 - y, y - gbox.y1));
            return std::max(dx, dy) + (kSqrt2 - 1.0) * std::min(dx, dy);
        };

        std::vector<int> near_src;
        const std::vector<int>* srcs = &all_src;
        Box win = gbox;
        bool local_sprawl = false;
        if (all_src.size() > 64) {
            double dmin = 1e300;
            for (int u : all_src) dmin = std::min(dmin, dist_to_gbox(u));
            const double cut = std::max(dmin * 2.0 + 48.0, 120.0);
            for (int u : all_src)
                if (dist_to_gbox(u) <= cut) {
                    near_src.push_back(u);
                    win.add(Vec2{static_cast<double>(node_x(u)), static_cast<double>(node_y(u))});
                }
            if (!near_src.empty() && near_src.size() < all_src.size()) {
                srcs = &near_src;
                local_sprawl = true;
            }
        }
        int rx0, ry0, rx1, ry1;
        if (local_sprawl) {
            double dmin = 1e300;
            for (int u : *srcs) dmin = std::min(dmin, dist_to_gbox(u));
            const int mg = std::clamp(static_cast<int>(std::ceil(dmin + 48.0)), 48, 180);
            rx0 = std::max(0, static_cast<int>(win.x0) - mg);
            ry0 = std::max(0, static_cast<int>(win.y0) - mg);
            rx1 = std::min(nx_ - 1, static_cast<int>(win.x1) + mg);
            ry1 = std::min(ny_ - 1, static_cast<int>(win.y1) + mg);
        } else {
            win.add(sbox_all);
            const double span = std::max(win.x1 - win.x0, win.y1 - win.y0);
            const int mg = std::clamp(static_cast<int>(std::ceil(span + 128.0)), 128, 512);
            rx0 = std::max(0, static_cast<int>(win.x0) - mg);
            ry0 = std::max(0, static_cast<int>(win.y0) - mg);
            rx1 = std::min(nx_ - 1, static_cast<int>(win.x1) + mg);
            ry1 = std::min(ny_ - 1, static_cast<int>(win.y1) + mg);
        }

        clear_flag(cx, cx.marked_goals, kFlagGoal);
        cx.goal_hash = 0;
        for (int g : goals) {
            NodeRec& gr = cx.nodes.mut_idx(static_cast<std::size_t>(g));
            if (!(gr.flags & kFlagGoal)) {
                gr.flags |= kFlagGoal;
                cx.marked_goals.push_back(g);
                cx.goal_hash += detail::set_term(0x676f616c, static_cast<uint64_t>(g));
            }
        }
        via_cost_ = saved_via_cost * via_mult;
        cx.forbid_vias = forbid_vias;
        cx.wide_route = true;
        cx.no_heur = penalised_;
        cx.no_track_layers = 0;
        if (allow_mask != 0 && nl_ <= 32) {
            for (int l = 0; l < nl_; ++l)
                if (!(allow_mask & (1u << l))) cx.no_track_layers |= 1u << l;
        }
        cx.search_weight = search_wt;
        cx.exp_limit = exp_limit;
        cx.hcache_valid = false;

        bool found = false;
        const int max_tries = forbid_vias ? 1 : 8;
        for (int attempt = 0; attempt < max_tries; ++attempt) {
            path.clear();
            found = search(cx, net, *srcs, gbox, rx0, ry0, rx1, ry1, path);
            if (!found) {
                capped = cx.limit_hit;
                break;
            }
            if (forbid_vias) break;
            const int bad = bad_via_in_path(net, path);
            if (bad < 0) break;
            mark_own_site(cx, static_cast<std::size_t>(node_y(bad)) * nx_ + node_x(bad));
            found = false;
        }

        via_cost_ = saved_via_cost;
        cx.forbid_vias = false;
        cx.wide_route = false;
        cx.no_heur = false;
        cx.heur_cap = 0;
        cx.no_track_layers = 0;
        cx.search_weight = 0.0;
        cx.exp_limit = 0;
        cx.hcache_valid = false;
        clear_flag(cx, cx.marked_goals, kFlagGoal);
        cx.goal_hash = 0;
        return found && path.size() >= 2;
    };

    auto apply_stretch = [&](NetState& st, const NetPlan& plan, int ci, std::size_t cut_a, std::size_t cut_b,
                             std::vector<int> path) {
        std::vector<uint8_t> nar = make_narrow(plan, path);
        const Conn orig = st.conns[static_cast<std::size_t>(ci)];
        if (cut_a == 0 && cut_b + 1 == orig.nodes.size()) {
            st.conns[static_cast<std::size_t>(ci)] = {std::move(path), std::move(nar)};
        } else {
            std::vector<Conn> repl;
            if (cut_a > 0) {
                Conn pre;
                pre.nodes.assign(orig.nodes.begin(), orig.nodes.begin() + static_cast<std::ptrdiff_t>(cut_a + 1));
                pre.narrow.assign(orig.narrow.begin(), orig.narrow.begin() + static_cast<std::ptrdiff_t>(cut_a + 1));
                repl.push_back(std::move(pre));
            }
            repl.push_back({std::move(path), std::move(nar)});
            if (cut_b + 1 < orig.nodes.size()) {
                Conn suf;
                suf.nodes.assign(orig.nodes.begin() + static_cast<std::ptrdiff_t>(cut_b), orig.nodes.end());
                suf.narrow.assign(orig.narrow.begin() + static_cast<std::ptrdiff_t>(cut_b), orig.narrow.end());
                repl.push_back(std::move(suf));
            }
            st.conns[static_cast<std::size_t>(ci)] = std::move(repl[0]);
            for (std::size_t r = 1; r < repl.size(); ++r) st.conns.push_back(std::move(repl[r]));
        }
        rebuild_junctions(st);
    };

    // Single-net stage runner: runs per-connection / sub-stretch 0-via and disjoint 1-via reroutes
    // (plus optional whole-net 0-via for small TH nets) up to `stage_limit`.
    auto run_single_net_stage = [&](const std::vector<int>& net_order, long long conn_lim, long long elev_lim,
                                    bool try_whole_th, long long stage_limit, int max_passes) {
        bool capped_budget = false;
        for (int pass = 0; pass < max_passes && !capped_budget && !out_of_time(); ++pass) {
            int pass_saved = 0;
            for (int n : net_order) {
                if (out_of_time()) break;
                if (total_expansions() >= stage_limit) {
                    capped_budget = true;
                    break;
                }
                const NetPlan& plan = plans_[n];
                if (!plan.routable || plan.fanout || plan.via < 0) continue;
                NetState& st = states_[n];
                const int v0 = via_len(n).first;
                if (v0 == 0 || st.conns.empty() || conflicts(n) > 0) continue;
                const bool is_th = through_hole_only(n);

                const int nc0 = static_cast<int>(st.conns.size());
                for (int ci = 0; ci < nc0; ++ci) {
                    if (out_of_time()) break;
                    if (total_expansions() >= stage_limit) {
                        capped_budget = true;
                        break;
                    }
                    if (static_cast<std::size_t>(ci) >= st.conns.size()) break;
                    const auto stretches = via_stretches(n, ci);
                    for (const auto& [cut_a, cut_b] : stretches) {
                        if (out_of_time()) break;
                        if (total_expansions() >= stage_limit) {
                            capped_budget = true;
                            break;
                        }
                        if (static_cast<std::size_t>(ci) >= st.conns.size() ||
                            cut_b >= st.conns[static_cast<std::size_t>(ci)].nodes.size())
                            break;
                        int v_st = 0;
                        {
                            const auto& nds = st.conns[static_cast<std::size_t>(ci)].nodes;
                            for (std::size_t k = cut_a; k < cut_b; ++k)
                                if (nds[k] / layer_stride != nds[k + 1] / layer_stride) ++v_st;
                        }
                        if (v_st == 0) continue;
                        std::vector<int> comp_a, comp_b;
                        if (!split_stretch(n, ci, cut_a, cut_b, comp_a, comp_b)) continue;
                        if (!net_seen[static_cast<std::size_t>(n)]) {
                            net_seen[static_cast<std::size_t>(n)] = 1;
                            ++considered;
                        }

                        const auto joined = joined_pads(n);
                        const int before = via_len(n).first;
                        NetState saved = st;
                        int obx[4];
                        const bool had_box = net_widen_box(n, obx);
                        stamp_net(n, -1);
                        std::vector<std::pair<int, int>> saved_c;
                        if (had_box) refresh_conflicts_near(n, obx, &saved_c);
                        check_conflicts_before(n);

                        mark_net_terms(cx, n);
                        for (int k = 0; k < static_cast<int>(st.conns.size()); ++k) {
                            if (k != ci) {
                                mark_own_vias(cx, n, st.conns[static_cast<std::size_t>(k)].nodes);
                            } else {
                                const auto& nds = st.conns[static_cast<std::size_t>(ci)].nodes;
                                if (cut_a > 0) {
                                    std::vector<int> pre(nds.begin(), nds.begin() + static_cast<std::ptrdiff_t>(cut_a + 1));
                                    mark_own_vias(cx, n, pre);
                                }
                                if (cut_b + 1 < nds.size()) {
                                    std::vector<int> suf(nds.begin() + static_cast<std::ptrdiff_t>(cut_b), nds.end());
                                    mark_own_vias(cx, n, suf);
                                }
                            }
                        }

                        uint32_t mask_a = 0, mask_b = 0;
                        if (nl_ <= 32) {
                            for (int u : comp_a) mask_a |= 1u << node_l(u);
                            for (int u : comp_b) mask_b |= 1u << node_l(u);
                        }
                        const uint32_t common = (mask_a & mask_b) & ~foreign_pour_mask(n);
                        const std::vector<int>& small_c = comp_a.size() <= comp_b.size() ? comp_a : comp_b;
                        const std::vector<int>& large_c = comp_a.size() <= comp_b.size() ? comp_b : comp_a;
                        const uint32_t mask_s = comp_a.size() <= comp_b.size() ? mask_a : mask_b;
                        const uint32_t mask_l = comp_a.size() <= comp_b.size() ? mask_b : mask_a;

                        std::vector<int> path;
                        bool found = false;
                        const char* mode_used = "conn_0via";
                        long long e0 = cx.expansions + cx.coarse_expansions;
                        long long c0 = cx.coarse_expansions;
                        long long s0 = cx.searches;
                        if (common != 0 && nl_ <= 32) {
                            std::vector<int> src_l, dst_l;
                            for (int u : small_c)
                                if (common & (1u << node_l(u))) src_l.push_back(u);
                            for (int u : large_c)
                                if (common & (1u << node_l(u))) dst_l.push_back(u);
                            if (!src_l.empty() && !dst_l.empty()) {
                                bool capped = false;
                                found = search_between(n, src_l, dst_l, true, common, 1.0, kViaReduceWeight, conn_lim,
                                                       path, capped);
                                if (!found || path_vias(path, layer_stride) >= v_st) {
                                    const int nv = found ? before - v_st + path_vias(path, layer_stride) : before;
                                    record(n, "conn_0via", !found ? (capped ? "cap_hit" : "no_path") : "no_via_drop", before, nv,
                                           e0, c0, s0);
                                    found = false;
                                }
                            }
                        }

                        if (!found && elev_lim > 0 && v_st >= 2 && nl_ <= 32 && !out_of_time()) {
                            if (total_expansions() >= stage_limit) {
                                capped_budget = true;
                            } else {
                                mode_used = "conn_elev";
                                e0 = cx.expansions + cx.coarse_expansions;
                                c0 = cx.coarse_expansions;
                                s0 = cx.searches;
                                std::vector<int> try_layers;
                                for (int l1 = 0; l1 < nl_; ++l1) {
                                    if ((mask_s & (1u << l1)) && (mask_l & ~(1u << l1))) try_layers.push_back(l1);
                                }
                                if (try_layers.size() > 2) {
                                    try_layers = {try_layers.front(), try_layers.back()};
                                }
                                std::vector<int> best_path;
                                int best_v = v_st;
                                bool any_cap = false;
                                for (int l1 : try_layers) {
                                    if (total_expansions() >= stage_limit) {
                                        capped_budget = true;
                                        break;
                                    }
                                    std::vector<int> src_1, dst_1;
                                    for (int u : small_c)
                                        if (node_l(u) == l1) src_1.push_back(u);
                                    for (int u : large_c)
                                        if (node_l(u) != l1) dst_1.push_back(u);
                                    std::vector<int> cand;
                                    bool capped = false;
                                    if (search_between(n, src_1, dst_1, false, 0u, kViaDisjointMult, kViaReduceWeight, elev_lim,
                                                       cand, capped)) {
                                        const int vc = path_vias(cand, layer_stride);
                                        if (vc < best_v) {
                                            best_v = vc;
                                            best_path = std::move(cand);
                                            if (best_v == 1) break;
                                        }
                                    } else if (capped) {
                                        any_cap = true;
                                    }
                                }
                                if (best_v >= v_st && v_st >= 4 && !capped_budget && !out_of_time() &&
                                    total_expansions() < stage_limit) {
                                    std::vector<int> cand;
                                    bool capped = false;
                                    if (search_between(n, small_c, large_c, false, 0u, kViaMultiMult, kViaReduceWeight, elev_lim,
                                                       cand, capped)) {
                                        const int vc = path_vias(cand, layer_stride);
                                        if (vc < best_v) {
                                            best_v = vc;
                                            best_path = std::move(cand);
                                        }
                                    } else if (capped) {
                                        any_cap = true;
                                    }
                                }
                                if (best_v < v_st && !best_path.empty()) {
                                    path = std::move(best_path);
                                    found = true;
                                } else {
                                    record(n, "conn_elev", any_cap ? "cap_hit" : "no_via_drop", before, before, e0, c0, s0);
                                }
                            }
                        }

                        if (!found) {
                            clear_flag(cx, cx.marked_terms, kFlagTerm);
                            clear_flag(cx, cx.marked_necks, kFlagNeck);
                            clear_own_sites(cx);
                            stamp_net(n, +1);
                            for (const auto& [o, prev] : saved_c) net_conflicts_[static_cast<std::size_t>(o)] = prev;
                            if (capped_budget) break;
                            continue;
                        }

                        // Compute narrow flags via apply_stretch BEFORE clearing kFlagNeck!
                        apply_stretch(st, plan, ci, cut_a, cut_b, std::move(path));
                        clear_flag(cx, cx.marked_terms, kFlagTerm);
                        clear_flag(cx, cx.marked_necks, kFlagNeck);
                        clear_own_sites(cx);
                        stamp_net(n, +1);
                        const int after = via_len(n).first;
                        if (st.routed < saved.routed || after >= before || introduced_conflicts(n, net_conflicts_) ||
                            !keeps_joined_pads(joined, joined_pads(n))) {
                            const char* why = st.routed < saved.routed                     ? "lost_connections"
                                              : after >= before                            ? "no_via_drop"
                                              : !keeps_joined_pads(joined, joined_pads(n)) ? "lost_pad"
                                                                                           : "new_conflict";
                            record(n, mode_used, why, before, after, e0, c0, s0);
                            restore_stamped(n, std::move(saved), saved_c);
                            continue;
                        }
                        net_conflicts_[static_cast<std::size_t>(n)] = 0;
                        net_improved_flag[static_cast<std::size_t>(n)] = 1;
                        vias_removed += before - after;
                        pass_saved += before - after;
                        record(n, mode_used, "accepted", before, after, e0, c0, s0);
                        if (cut_a > 0 || cut_b + 1 < saved.conns[static_cast<std::size_t>(ci)].nodes.size()) break;
                    }
                    if (capped_budget) break;
                }

                const int v_after_conn = via_len(n).first;
                if (try_whole_th && pass == 0 && !capped_budget && !out_of_time() && is_th && v_after_conn > 0 &&
                    st.conns.size() >= 2 && st.conns.size() <= kWholeNetMaxConns) {
                    if (!net_seen[static_cast<std::size_t>(n)]) {
                        net_seen[static_cast<std::size_t>(n)] = 1;
                        ++considered;
                    }
                    auto try_whole = [&](int root_pad) -> bool {
                        if (total_expansions() >= stage_limit) {
                            capped_budget = true;
                            return false;
                        }
                        const long long e0 = cx.expansions + cx.coarse_expansions;
                        const long long c0 = cx.coarse_expansions;
                        const long long s0 = cx.searches;
                        const auto joined = joined_pads(n);
                        const int cur_v = via_len(n).first;
                        NetState saved = st;
                        int obx[4];
                        const bool had_box = net_widen_box(n, obx);
                        stamp_net(n, -1);
                        std::vector<std::pair<int, int>> saved_c;
                        if (had_box) refresh_conflicts_near(n, obx, &saved_c);
                        check_conflicts_before(n);
                        via_cost_ = saved_via_cost;
                        cx.forbid_vias = true;
                        cx.wide_route = true;
                        cx.no_track_layers = foreign_pour_mask(n);
                        cx.search_weight = kViaReduceWeight;
                        cx.exp_limit = kViaConnExpLimit;
                        cx.heur_cap = 0;
                        cx.via_budget = 0;
                        cx.must_join = &joined;
                        cx.hcache_valid = false;
                        if (root_pad >= 0 && static_cast<std::size_t>(root_pad) < plan.terms.size()) {
                            std::vector<uint8_t> seed_pads(plan.terms.size(), 0);
                            seed_pads[static_cast<std::size_t>(root_pad)] = 1;
                            route_net_from(cx, n, {}, seed_pads);
                        } else {
                            route_net(cx, n);
                        }
                        reset_search();
                        stamp_net(n, +1);
                        const int v1 = via_len(n).first;
                        if (st.routed < saved.routed || v1 >= cur_v || introduced_conflicts(n, net_conflicts_) ||
                            !keeps_joined_pads(joined, joined_pads(n))) {
                            const char* why = st.routed < saved.routed                     ? "lost_connections"
                                              : v1 >= cur_v                                ? "no_via_drop"
                                              : !keeps_joined_pads(joined, joined_pads(n)) ? "lost_pad"
                                                                                           : "new_conflict";
                            record(n, "whole_0via", why, cur_v, v1, e0, c0, s0);
                            restore_stamped(n, std::move(saved), saved_c);
                            return false;
                        }
                        net_conflicts_[static_cast<std::size_t>(n)] = 0;
                        net_improved_flag[static_cast<std::size_t>(n)] = 1;
                        vias_removed += cur_v - v1;
                        pass_saved += cur_v - v1;
                        record(n, "whole_0via", "accepted", cur_v, v1, e0, c0, s0);
                        return true;
                    };
                    bool ok = try_whole(-1);
                    if (!ok && !capped_budget) {
                        int tried = 0;
                        bool skipped_first = false;
                        for (std::size_t pk = 0; pk < plan.terms.size() && !ok && !capped_budget && tried < 2; ++pk) {
                            if (plan.terms[pk].empty()) continue;
                            if (!skipped_first) {
                                skipped_first = true;
                                continue;
                            }
                            ++tried;
                            ok = try_whole(static_cast<int>(pk));
                        }
                    }
                }
                if (capped_budget) break;
            }
            if (pass_saved == 0) break;
        }
    };

    std::vector<uint8_t> swap_dirty(states_.size(), 1);
    auto mark_dirty_near = [&](std::size_t mark) {
        int dbx[4];
        if (!change_box(cx, mark, dbx)) return;
        dbx[0] = std::max(0, dbx[0] - 48);
        dbx[1] = std::max(0, dbx[1] - 48);
        dbx[2] = std::min(nx_ - 1, dbx[2] + 48);
        dbx[3] = std::min(ny_ - 1, dbx[3] + 48);
        for (std::size_t o = 0; o < states_.size(); ++o)
            if (!states_[o].conns.empty() && touches(cx, static_cast<int>(o), dbx)) swap_dirty[o] = 1;
    };

    // Resolve blockers hit by a penalised via-reducing candidate already stamped on net `n`
    // (with `undo_` marked at `mark`). Supports single-connection blocker rerouting so power
    // nets with many connections can be shifted cleanly without whole-net rip-up.
    auto resolve_blockers = [&](int n, const char* mode, const std::vector<uint8_t>& joined_n, int vn0, int vn1,
                                std::size_t mark, long long blk_exp_lim, long long e0, long long c0, long long s0,
                                int& swap_saved) -> bool {
        const int v_drop = vn0 - vn1;
        int bx[4];
        change_box(cx, mark, bx);
        std::vector<int> blockers;
        for (std::size_t o = 0; o < states_.size(); ++o) {
            if (static_cast<int>(o) == n || states_[o].conns.empty()) continue;
            if (touches(cx, static_cast<int>(o), bx) && conflicts_in(static_cast<int>(o), bx) > 0)
                blockers.push_back(static_cast<int>(o));
        }
        if (blockers.empty()) {
            if (clean_since(cx, mark) && keeps_joined_pads(joined_n, joined_pads(n))) {
                mark_dirty_near(mark);
                undo_.resize(mark);
                net_conflicts_[static_cast<std::size_t>(n)] = 0;
                net_improved_flag[static_cast<std::size_t>(n)] = 1;
                vias_removed += v_drop;
                swap_saved += v_drop;
                record(n, mode, "accepted", vn0, vn1, e0, c0, s0);
                return true;
            }
            undo_to(cx, mark);
            record(n, mode, "new_conflict", vn0, vn0, e0, c0, s0);
            return false;
        }
        const std::size_t max_blk = v_drop >= 3 ? 4 : (v_drop >= 2 ? 3 : 2);
        if (blockers.size() > max_blk) {
            undo_to(cx, mark);
            record(n, mode, "too_many_blockers", vn0, vn0, e0, c0, s0);
            return false;
        }

        struct BlkPlan {
            int net = -1;
            bool single_conn = false;
            int bad_ci = -1;
            std::vector<int> comp_a, comp_b;
            std::vector<uint8_t> joined;
            int routed0 = 0;
            int vb0 = 0;
            int rep_v0 = 0;
        };
        std::vector<BlkPlan> bplans;
        bplans.reserve(blockers.size());
        int vias_before = vn0;
        int total_rep_v0 = 0;
        for (int b : blockers) {
            const NetPlan& bp = plans_[b];
            if (!bp.routable || bp.fanout || net_conflicts_[static_cast<std::size_t>(b)] > 0) {
                undo_to(cx, mark);
                record(n, mode, "blocker_ineligible", vn0, vn0, e0, c0, s0);
                return false;
            }
            BlkPlan pl;
            pl.net = b;
            pl.routed0 = states_[b].routed;
            pl.vb0 = via_len(b).first;
            // Find which connections of `b` actually conflict in `bx`.
            std::vector<int> bad_conns;
            for (int bci = 0; bci < static_cast<int>(states_[b].conns.size()); ++bci) {
                const auto& c = states_[b].conns[static_cast<std::size_t>(bci)];
                bool hit = false;
                for (std::size_t k = 0; k < c.nodes.size(); ++k) {
                    const int x = node_x(c.nodes[k]), y = node_y(c.nodes[k]);
                    if (x >= bx[0] && x <= bx[2] && y >= bx[1] && y <= bx[3] && vertex_conflict(b, c, k)) {
                        hit = true;
                        break;
                    }
                }
                if (hit) bad_conns.push_back(bci);
            }
            if (bad_conns.size() == 1 && states_[b].conns.size() > 1) {
                if (split_without_conn(b, bad_conns[0], pl.comp_a, pl.comp_b)) {
                    pl.single_conn = true;
                    pl.bad_ci = bad_conns[0];
                    pl.rep_v0 = path_vias(states_[b].conns[static_cast<std::size_t>(pl.bad_ci)].nodes, layer_stride);
                }
            }
            if (!pl.single_conn) {
                if (states_[b].conns.size() > kViaSwapMaxBlockerConns) {
                    undo_to(cx, mark);
                    record(n, mode, "blocker_ineligible", vn0, vn0, e0, c0, s0);
                    return false;
                }
                pl.rep_v0 = pl.vb0;
            }
            vias_before += pl.vb0;
            total_rep_v0 += pl.rep_v0;
            bplans.push_back(std::move(pl));
        }

        int rem_rep_budget = (v_drop - 1) + total_rep_v0;
        if (rem_rep_budget < 0) {
            undo_to(cx, mark);
            record(n, mode, "no_via_drop", vn0, vn0, e0, c0, s0);
            return false;
        }
        // Order simpler/single-connection blockers first so multi-connection blockers see them placed.
        std::stable_sort(bplans.begin(), bplans.end(), [&](const BlkPlan& a, const BlkPlan& b) {
            if (a.single_conn != b.single_conn) return a.single_conn > b.single_conn;
            if (a.rep_v0 != b.rep_v0) return a.rep_v0 < b.rep_v0;
            return a.net < b.net;
        });

        // Temporarily unstamp `n` so `joined_pads(b)` (which uses clean_seed) sees every pad of `b`
        // before `n` conflicted with it.
        stamp_net(n, -1);
        for (auto& pl : bplans) {
            const int b = pl.net;
            pl.joined = joined_pads(b);
            change_begin(cx, b);
            if (pl.single_conn) {
                states_[b].conns.erase(states_[b].conns.begin() + pl.bad_ci);
                rebuild_junctions(states_[b]);
                stamp_net(b, +1);  // keep `b`'s non-conflicting connections stamped
            } else {
                states_[b].conns.clear();  // unstamped & empty: safe for undo_to
            }
        }
        stamp_net(n, +1);

        bool all_ok = true;
        int vias_after = vn1;
        for (auto& pl : bplans) {
            if (out_of_time() || total_expansions() >= limit_exp) {
                if (total_expansions() >= limit_exp) hit_budget = true;
                all_ok = false;
                break;
            }
            const int b = pl.net;
            const NetPlan& bp = plans_[b];
            bool placed = false;
            if (pl.single_conn) {
                const int kept_vias = pl.vb0 - pl.rep_v0;
                stamp_net(b, -1);
                mark_net_terms(cx, b);
                for (const auto& c : states_[b].conns) mark_own_vias(cx, b, c.nodes);
                uint32_t ma = 0, mb = 0;
                for (int u : pl.comp_a) ma |= 1u << node_l(u);
                for (int u : pl.comp_b) mb |= 1u << node_l(u);
                const uint32_t cm = (ma & mb) & ~foreign_pour_mask(b);
                std::vector<int> bpath;
                bool bcap = false;
                bool bfound = false;
                if (cm != 0) {
                    std::vector<int> sl, dl;
                    for (int u : pl.comp_a)
                        if (cm & (1u << node_l(u))) sl.push_back(u);
                    for (int u : pl.comp_b)
                        if (cm & (1u << node_l(u))) dl.push_back(u);
                    cx.heur_cap = 3500;
                    bfound = search_between(b, sl, dl, true, cm, 1.0, kViaReduceWeight, blk_exp_lim, bpath, bcap);
                    if (bfound && path_vias(bpath, layer_stride) > 0) bfound = false;
                    if (!bfound && bcap && nl_ == 2 && cm == 3u && !out_of_time() && total_expansions() < limit_exp) {
                        for (uint32_t lm : {1u, 2u}) {
                            if (bfound || total_expansions() >= limit_exp) break;
                            std::vector<int> s1, d1;
                            for (int u : pl.comp_a)
                                if (lm & (1u << node_l(u))) s1.push_back(u);
                            for (int u : pl.comp_b)
                                if (lm & (1u << node_l(u))) d1.push_back(u);
                            bool c2 = false;
                            cx.heur_cap = 3500;
                            if (!s1.empty() && !d1.empty() &&
                                search_between(b, s1, d1, true, lm, 1.0, kViaReduceWeight, blk_exp_lim, bpath, c2) &&
                                path_vias(bpath, layer_stride) == 0)
                                bfound = true;
                        }
                    }
                }
                if (!bfound && rem_rep_budget > 0 && !out_of_time() && total_expansions() < limit_exp) {
                    cx.heur_cap = 3500;
                    bfound = search_between(b, pl.comp_a, pl.comp_b, false, 0u, 3.0, kViaReduceWeight, blk_exp_lim, bpath,
                                            bcap);
                    if (bfound && path_vias(bpath, layer_stride) > rem_rep_budget) bfound = false;
                }
                if (bfound) {
                    const int v_used = path_vias(bpath, layer_stride);
                    std::vector<uint8_t> bnar = make_narrow(bp, bpath);
                    clear_flag(cx, cx.marked_terms, kFlagTerm);
                    clear_flag(cx, cx.marked_necks, kFlagNeck);
                    clear_own_sites(cx);
                    states_[b].conns.push_back({std::move(bpath), std::move(bnar)});
                    rebuild_junctions(states_[b]);
                    stamp_net(b, +1);
                    if (conflicts(b) == 0 && keeps_joined_pads(pl.joined, joined_pads(b))) {
                        placed = true;
                        rem_rep_budget -= v_used;
                        vias_after += kept_vias + v_used;
                    } else {
                        stamp_net(b, -1);
                        states_[b].conns.clear();
                    }
                } else {
                    clear_flag(cx, cx.marked_terms, kFlagTerm);
                    clear_flag(cx, cx.marked_necks, kFlagNeck);
                    clear_own_sites(cx);
                    states_[b].conns.clear();
                }
            } else {
                // Fast direct 2-pad blocker search avoids route_net's window+fallback duplicate.
                std::vector<int> jpads;
                for (std::size_t pk = 0; pk < pl.joined.size(); ++pk)
                    if (pl.joined[pk] && !bp.terms[pk].empty()) jpads.push_back(static_cast<int>(pk));
                const bool direct_two = (pl.routed0 == 1 && jpads.size() == 2 && bp.group.empty());
                if (direct_two) {
                    const auto& ta = bp.terms[static_cast<std::size_t>(jpads[0])];
                    const auto& tb = bp.terms[static_cast<std::size_t>(jpads[1])];
                    uint32_t ma = 0, mb = 0;
                    for (int u : ta) ma |= 1u << node_l(u);
                    for (int u : tb) mb |= 1u << node_l(u);
                    const uint32_t cm = (ma & mb) & ~foreign_pour_mask(b);
                    mark_net_terms(cx, b);
                    std::vector<int> bpath;
                    bool bcap = false;
                    bool bfound = false;
                    if (cm != 0) {
                        std::vector<int> sl, dl;
                        for (int u : ta)
                            if (cm & (1u << node_l(u))) sl.push_back(u);
                        for (int u : tb)
                            if (cm & (1u << node_l(u))) dl.push_back(u);
                        cx.heur_cap = 3500;
                        bfound = search_between(b, sl, dl, true, cm, 1.0, kViaReduceWeight, blk_exp_lim, bpath, bcap);
                        if (bfound && path_vias(bpath, layer_stride) > 0) bfound = false;
                        if (!bfound && bcap && nl_ == 2 && cm == 3u && !out_of_time() && total_expansions() < limit_exp) {
                            for (uint32_t lm : {1u, 2u}) {
                                if (bfound || total_expansions() >= limit_exp) break;
                                std::vector<int> s1, d1;
                                for (int u : ta)
                                    if (lm & (1u << node_l(u))) s1.push_back(u);
                                for (int u : tb)
                                    if (lm & (1u << node_l(u))) d1.push_back(u);
                                bool c2 = false;
                                cx.heur_cap = 3500;
                                if (!s1.empty() && !d1.empty() &&
                                    search_between(b, s1, d1, true, lm, 1.0, kViaReduceWeight, blk_exp_lim, bpath, c2) &&
                                    path_vias(bpath, layer_stride) == 0)
                                    bfound = true;
                            }
                        }
                    }
                    if (!bfound && rem_rep_budget > 0 && !out_of_time() && total_expansions() < limit_exp) {
                        cx.heur_cap = 3500;
                        bfound = search_between(b, ta, tb, false, 0u, 3.0, kViaReduceWeight, blk_exp_lim, bpath, bcap);
                        if (bfound && path_vias(bpath, layer_stride) > rem_rep_budget) bfound = false;
                    }
                    if (bfound) {
                        const int v_used = path_vias(bpath, layer_stride);
                        std::vector<uint8_t> bnar = make_narrow(bp, bpath);
                        clear_flag(cx, cx.marked_terms, kFlagTerm);
                        clear_flag(cx, cx.marked_necks, kFlagNeck);
                        clear_own_sites(cx);
                        states_[b].conns = {{std::move(bpath), std::move(bnar)}};
                        states_[b].routed = 1;
                        rebuild_junctions(states_[b]);
                        stamp_net(b, +1);
                        if (conflicts(b) == 0 && keeps_joined_pads(pl.joined, joined_pads(b))) {
                            placed = true;
                            rem_rep_budget -= v_used;
                            vias_after += v_used;
                        } else {
                            stamp_net(b, -1);
                            states_[b].conns.clear();
                        }
                    } else {
                        clear_flag(cx, cx.marked_terms, kFlagTerm);
                        clear_flag(cx, cx.marked_necks, kFlagNeck);
                        clear_own_sites(cx);
                        states_[b].conns.clear();
                    }
                } else {
                    if (pl.vb0 == 0 || rem_rep_budget == 0 || through_hole_only(b)) {
                        cx.forbid_vias = true;
                        cx.wide_route = true;
                        cx.no_track_layers = foreign_pour_mask(b);
                        cx.heur_cap = 2000;
                        cx.search_weight = kViaReduceWeight;
                        cx.exp_limit = blk_exp_lim;
                        cx.via_budget = 0;
                        cx.must_join = &pl.joined;
                        cx.hcache_valid = false;
                        route_net(cx, b);
                        reset_search();
                        if (states_[b].routed >= pl.routed0 && via_len(b).first == 0) {
                            stamp_net(b, +1);
                            if (conflicts(b) == 0 && keeps_joined_pads(pl.joined, joined_pads(b))) {
                                placed = true;
                            } else {
                                stamp_net(b, -1);
                                states_[b].conns.clear();
                            }
                        } else {
                            states_[b].conns.clear();
                        }
                    }
                    if (!placed && rem_rep_budget > 0 && !out_of_time() && total_expansions() < limit_exp) {
                        via_cost_ = saved_via_cost * 3.0;
                        cx.forbid_vias = false;
                        cx.wide_route = true;
                        cx.heur_cap = 2000;
                        cx.search_weight = kViaReduceWeight;
                        cx.exp_limit = blk_exp_lim;
                        cx.via_budget = rem_rep_budget;
                        cx.must_join = &pl.joined;
                        cx.hcache_valid = false;
                        route_net(cx, b);
                        reset_search();
                        const int vb1 = via_len(b).first;
                        if (states_[b].routed >= pl.routed0 && vb1 <= rem_rep_budget) {
                            stamp_net(b, +1);
                            if (conflicts(b) == 0 && keeps_joined_pads(pl.joined, joined_pads(b))) {
                                placed = true;
                                rem_rep_budget -= vb1;
                                vias_after += vb1;
                            } else {
                                stamp_net(b, -1);
                                states_[b].conns.clear();
                            }
                        } else {
                            states_[b].conns.clear();
                        }
                    }
                }
            }
            if (!placed) {
                all_ok = false;
                break;
            }
        }

        if (all_ok && vias_after < vias_before && clean_since(cx, mark) && keeps_joined_pads(joined_n, joined_pads(n))) {
            mark_dirty_near(mark);
            undo_.resize(mark);
            net_conflicts_[static_cast<std::size_t>(n)] = 0;
            net_improved_flag[static_cast<std::size_t>(n)] = 1;
            for (const auto& pl : bplans) net_conflicts_[static_cast<std::size_t>(pl.net)] = 0;
            vias_removed += vias_before - vias_after;
            swap_saved += vias_before - vias_after;
            record(n, mode, "accepted", vias_before, vias_after, e0, c0, s0);
            return true;
        }
        undo_to(cx, mark);
        record(n, mode, "blocker_failed", vias_before, vias_before, e0, c0, s0);
        return false;
    };

    // Multi-net via-swap runner: tries local return-pair push-aside (`swap_pair`), local pad-tail
    // single-via push-aside (`swap_tail`), and optionally full-stretch 0-via / disjoint 1-via swaps.
    auto run_swap_stage = [&](long long swap_lim, long long blk_lim, bool do_full_0via, bool allow_1via, int max_passes) {
        std::fill(swap_dirty.begin(), swap_dirty.end(), uint8_t{1});
        for (int spass = 0; spass < max_passes && !hit_budget && !out_of_time() && nl_ <= 32; ++spass) {
            std::vector<int> cands;
            for (int n : order) {
                if (!swap_dirty[static_cast<std::size_t>(n)]) continue;
                const NetPlan& plan = plans_[n];
                if (!plan.routable || plan.fanout || plan.via < 0) continue;
                if (states_[n].conns.empty() || conflicts(n) > 0) continue;
                if (via_len(n).first > 0) cands.push_back(n);
            }
            if (cands.empty()) break;
            for (int n : cands) swap_dirty[static_cast<std::size_t>(n)] = 0;
            // Easiest nets first (through-hole-only, fewest vias, shortest wire) so freeing small
            // bridges and single-layer TH nets clears bus lanes for harder multi-via nets.
            std::stable_sort(cands.begin(), cands.end(), [&](int a, int b) {
                const int ta = through_hole_only(a) ? 0 : 1, tb = through_hole_only(b) ? 0 : 1;
                if (ta != tb) return ta < tb;
                const auto [va, la] = via_len(a);
                const auto [vb, lb] = via_len(b);
                if (va != vb) return va < vb;
                if (std::abs(la - lb) > 1e-6) return la < lb;
                return a < b;
            });
            int swap_saved = 0;

            // Sub-pass 1: local return-pair push-aside (short bridges over 1-3 blockers, drops 2+ vias).
            for (int n : cands) {
                if (out_of_time()) break;
                if (total_expansions() >= limit_exp) {
                    hit_budget = true;
                    break;
                }
                if (states_[n].conns.empty() || conflicts(n) > 0 || via_len(n).first < 2) continue;
                const NetPlan& plan = plans_[n];
                std::vector<std::array<int, 3>> failed_pairs;
                const int max_p = via_len(n).first;
                for (int it = 0; it < max_p && !hit_budget && !out_of_time(); ++it) {
                    if (total_expansions() >= limit_exp) {
                        hit_budget = true;
                        break;
                    }
                    int ci = 0;
                    std::size_t i = 0, j = 0;
                    if (!next_return_pair(n, failed_pairs, ci, i, j)) break;
                    const Conn& src = states_[n].conns[static_cast<std::size_t>(ci)];
                    if (src.narrow.size() != src.nodes.size() || j + 1 >= src.nodes.size()) break;
                    const int entry = src.nodes[i];
                    const int exit_n = src.nodes[j + 1];
                    const int layer_a = node_l(entry);
                    if (foreign_pour_mask(n) & (1u << layer_a)) {
                        failed_pairs.push_back({ci, entry, exit_n});
                        continue;
                    }
                    if (!net_seen[static_cast<std::size_t>(n)]) {
                        net_seen[static_cast<std::size_t>(n)] = 1;
                        ++considered;
                    }
                    const long long e0 = cx.expansions + cx.coarse_expansions;
                    const long long c0 = cx.coarse_expansions;
                    const long long s0 = cx.searches;
                    const auto joined_n = joined_pads(n);
                    const int saved_routed_n = states_[n].routed;
                    const int vn0 = via_len(n).first;

                    const std::size_t mark = undo_.size();
                    change_begin(cx, n);
                    const NetState orig_n = undo_[mark].st;
                    states_[n].conns.clear();

                    mark_net_terms(cx, n);
                    const Conn& held = orig_n.conns[static_cast<std::size_t>(ci)];
                    int x0 = nx_, y0 = ny_, x1 = -1, y1 = -1;
                    for (std::size_t k = i; k <= j + 1; ++k) {
                        const int x = node_x(held.nodes[k]), y = node_y(held.nodes[k]);
                        x0 = std::min(x0, x);
                        y0 = std::min(y0, y);
                        x1 = std::max(x1, x);
                        y1 = std::max(y1, y);
                    }
                    const int span = std::max(x1 - x0, y1 - y0);
                    const int mg = std::clamp(span / 2 + 48, 48, 160);
                    const int rx0 = std::max(0, x0 - mg), ry0 = std::max(0, y0 - mg);
                    const int rx1 = std::min(nx_ - 1, x1 + mg), ry1 = std::min(ny_ - 1, y1 + mg);
                    clear_flag(cx, cx.marked_goals, kFlagGoal);
                    set_flag(cx, cx.marked_goals, exit_n, kFlagGoal);
                    cx.goal_hash = detail::set_term(0x676f616c, static_cast<uint64_t>(exit_n));
                    hard_ = false;
                    pres_ = kViaSwapPres;
                    penalised_ = true;
                    cx.forbid_vias = true;
                    cx.no_heur = true;
                    cx.no_track_layers = 0;
                    for (int l = 0; l < nl_; ++l)
                        if (l != layer_a) cx.no_track_layers |= 1u << l;
                    cx.search_weight = kViaSwapWeight;
                    cx.exp_limit = swap_lim;
                    cx.hcache_valid = false;
                    Box tbox;
                    tbox.add(Vec2{static_cast<double>(node_x(entry)), static_cast<double>(node_y(entry))});
                    tbox.add(Vec2{static_cast<double>(node_x(exit_n)), static_cast<double>(node_y(exit_n))});
                    std::vector<int> cand_path;
                    const bool found = search(cx, n, std::vector<int>{entry}, tbox, rx0, ry0, rx1, ry1, cand_path);
                    const bool capped = !found && cx.limit_hit;
                    reset_search();

                    bool one_layer = cand_path.size() >= 2 && cand_path.front() == entry && cand_path.back() == exit_n;
                    if (one_layer) {
                        for (int nd : cand_path)
                            if (node_l(nd) != layer_a) one_layer = false;
                    }
                    if (!found || !one_layer) {
                        clear_flag(cx, cx.marked_terms, kFlagTerm);
                        clear_flag(cx, cx.marked_necks, kFlagNeck);
                        clear_own_sites(cx);
                        undo_to(cx, mark);
                        record(n, "swap_pair", capped ? "cap_hit" : "no_path", vn0, vn0, e0, c0, s0);
                        failed_pairs.push_back({ci, entry, exit_n});
                        continue;
                    }
                    std::vector<uint8_t> narrow = make_narrow(plan, cand_path);
                    clear_flag(cx, cx.marked_terms, kFlagTerm);
                    clear_flag(cx, cx.marked_necks, kFlagNeck);
                    clear_own_sites(cx);
                    Conn merged;
                    merged.nodes.insert(merged.nodes.end(), held.nodes.begin(), held.nodes.begin() + static_cast<std::ptrdiff_t>(i));
                    merged.narrow.insert(merged.narrow.end(), held.narrow.begin(),
                                         held.narrow.begin() + static_cast<std::ptrdiff_t>(i));
                    merged.nodes.insert(merged.nodes.end(), cand_path.begin(), cand_path.end());
                    merged.narrow.insert(merged.narrow.end(), narrow.begin(), narrow.end());
                    merged.nodes.insert(merged.nodes.end(), held.nodes.begin() + static_cast<std::ptrdiff_t>(j + 2),
                                        held.nodes.end());
                    merged.narrow.insert(merged.narrow.end(), held.narrow.begin() + static_cast<std::ptrdiff_t>(j + 2),
                                         held.narrow.end());
                    states_[n] = orig_n;
                    states_[n].conns[static_cast<std::size_t>(ci)] = std::move(merged);
                    rebuild_junctions(states_[n]);
                    stamp_net(n, +1);
                    const int vn1 = via_len(n).first;
                    if (vn1 >= vn0 || states_[n].routed < saved_routed_n) {
                        undo_to(cx, mark);
                        record(n, "swap_pair", "no_via_drop", vn0, vn1, e0, c0, s0);
                        failed_pairs.push_back({ci, entry, exit_n});
                        continue;
                    }
                    if (!resolve_blockers(n, "swap_pair", joined_n, vn0, vn1, mark, blk_lim, e0, c0, s0, swap_saved))
                        failed_pairs.push_back({ci, entry, exit_n});
                }
            }

            // Sub-pass 1b: local pad-tail single-via push-aside (`swap_tail`): keeps the long
            // clean run of a connection intact and moves ONLY the short run between a through-hole
            // pad and the first/last via onto the main run's layer (shorter tail tried first).
            for (int n : cands) {
                if (out_of_time()) break;
                if (total_expansions() >= limit_exp) {
                    hit_budget = true;
                    break;
                }
                if (states_[n].conns.empty() || conflicts(n) > 0 || via_len(n).first == 0) continue;
                const NetPlan& plan = plans_[n];
                RouteMap<int, int> pad_at;
                for (std::size_t pk = 0; pk < plan.terms.size(); ++pk)
                    for (int nd : plan.terms[pk]) pad_at.emplace(nd, static_cast<int>(pk));
                RouteMap<int, int> tail_owner;
                auto rebuild_tail_owner = [&]() {
                    tail_owner.clear();
                    const auto& cs = states_[n].conns;
                    for (int c = 0; c < static_cast<int>(cs.size()); ++c)
                        for (int nd : cs[static_cast<std::size_t>(c)].nodes) {
                            auto [it, fresh] = tail_owner.emplace(nd, c);
                            if (!fresh && it->second != c) it->second = -1;
                        }
                };
                rebuild_tail_owner();
                auto tail_used_other = [&](int nd, int cix) {
                    auto it = tail_owner.find(nd);
                    return it != tail_owner.end() && it->second != cix;
                };

                const int nc0 = static_cast<int>(states_[n].conns.size());
                for (int ci = 0; ci < nc0 && !hit_budget && !out_of_time(); ++ci) {
                    if (total_expansions() >= limit_exp) {
                        hit_budget = true;
                        break;
                    }
                    if (static_cast<std::size_t>(ci) >= states_[n].conns.size()) break;
                    // Repeat while we keep knocking vias off this connection's ends.
                    for (int rep = 0; rep < 4 && !hit_budget && !out_of_time(); ++rep) {
                        const Conn& cur = states_[n].conns[static_cast<std::size_t>(ci)];
                        const std::size_t sz = cur.nodes.size();
                        if (sz < 2 || cur.narrow.size() != sz) break;
                        std::size_t first_v = sz, last_v = sz;
                        for (std::size_t k = 0; k + 1 < sz; ++k) {
                            if (node_l(cur.nodes[k]) != node_l(cur.nodes[k + 1])) {
                                if (first_v == sz) first_v = k;
                                last_v = k;
                            }
                        }
                        if (first_v == sz) break;

                        struct TailSpec {
                            bool is_start = true;
                            std::size_t v_idx = 0;
                            int layer_a = 0;
                            int anchor = -1;
                            int pad_k = -1;
                            std::size_t seg_len = 0;
                        };
                        std::vector<TailSpec> tails;
                        // Start tail: nodes[0 .. first_v + 1], moving onto layer(nodes[first_v + 1]).
                        {
                            const int la = node_l(cur.nodes[first_v + 1]);
                            auto pit = (foreign_pour_mask(n) & (1u << la)) ? pad_at.end() : pad_at.find(cur.nodes[0]);
                            if (pit != pad_at.end()) {
                                const int pk = pit->second;
                                bool has_la = false;
                                for (int nd : plan.terms[static_cast<std::size_t>(pk)])
                                    if (node_l(nd) == la) {
                                        has_la = true;
                                        break;
                                    }
                                bool interior_ok = has_la;
                                for (std::size_t k = 1; k <= first_v && interior_ok; ++k) {
                                    if (tail_used_other(cur.nodes[k], ci)) interior_ok = false;
                                    auto it2 = pad_at.find(cur.nodes[k]);
                                    if (it2 != pad_at.end() && it2->second != pk) interior_ok = false;
                                }
                                if (interior_ok)
                                    tails.push_back({true, first_v, la, cur.nodes[first_v + 1], pk, first_v + 1});
                            }
                        }
                        // End tail: nodes[last_v .. sz - 1], moving onto layer(nodes[last_v]).
                        {
                            const int la = node_l(cur.nodes[last_v]);
                            auto pit = (foreign_pour_mask(n) & (1u << la)) ? pad_at.end() : pad_at.find(cur.nodes[sz - 1]);
                            if (pit != pad_at.end()) {
                                const int pk = pit->second;
                                bool has_la = false;
                                for (int nd : plan.terms[static_cast<std::size_t>(pk)])
                                    if (node_l(nd) == la) {
                                        has_la = true;
                                        break;
                                    }
                                bool interior_ok = has_la;
                                for (std::size_t k = last_v + 1; k + 1 < sz && interior_ok; ++k) {
                                    if (tail_used_other(cur.nodes[k], ci)) interior_ok = false;
                                    auto it2 = pad_at.find(cur.nodes[k]);
                                    if (it2 != pad_at.end() && it2->second != pk) interior_ok = false;
                                }
                                if (interior_ok)
                                    tails.push_back({false, last_v, la, cur.nodes[last_v], pk, sz - 1 - last_v});
                            }
                        }
                        if (tails.empty()) break;
                        std::stable_sort(tails.begin(), tails.end(),
                                         [](const TailSpec& a, const TailSpec& b) { return a.seg_len < b.seg_len; });

                        bool improved_tail = false;
                        for (const auto& ts : tails) {
                            if (out_of_time() || total_expansions() >= limit_exp) {
                                if (total_expansions() >= limit_exp) hit_budget = true;
                                break;
                            }
                            if (!net_seen[static_cast<std::size_t>(n)]) {
                                net_seen[static_cast<std::size_t>(n)] = 1;
                                ++considered;
                            }
                            std::vector<int> pad_terms;
                            for (int nd : plan.terms[static_cast<std::size_t>(ts.pad_k)])
                                if (node_l(nd) == ts.layer_a) pad_terms.push_back(nd);
                            if (pad_terms.empty()) continue;

                            const long long e0 = cx.expansions + cx.coarse_expansions;
                            const long long c0 = cx.coarse_expansions;
                            const long long s0 = cx.searches;
                            const auto joined_n = joined_pads(n);
                            const int saved_routed_n = states_[n].routed;
                            const int vn0 = via_len(n).first;

                            const std::size_t mark = undo_.size();
                            change_begin(cx, n);
                            const NetState orig_n = undo_[mark].st;
                            states_[n].conns.clear();
                            mark_net_terms(cx, n);

                            const Conn& held = orig_n.conns[static_cast<std::size_t>(ci)];
                            const std::size_t lo = ts.is_start ? 0 : ts.v_idx;
                            const std::size_t hi = ts.is_start ? (ts.v_idx + 1) : (held.nodes.size() - 1);
                            int x0 = nx_, y0 = ny_, x1 = -1, y1 = -1;
                            for (std::size_t k = lo; k <= hi; ++k) {
                                const int x = node_x(held.nodes[k]), y = node_y(held.nodes[k]);
                                x0 = std::min(x0, x);
                                y0 = std::min(y0, y);
                                x1 = std::max(x1, x);
                                y1 = std::max(y1, y);
                            }
                            for (int nd : pad_terms) {
                                const int x = node_x(nd), y = node_y(nd);
                                x0 = std::min(x0, x);
                                y0 = std::min(y0, y);
                                x1 = std::max(x1, x);
                                y1 = std::max(y1, y);
                            }
                            const int span = std::max(x1 - x0, y1 - y0);
                            const int mg = std::clamp(span / 2 + 48, 48, 160);
                            const int rx0 = std::max(0, x0 - mg), ry0 = std::max(0, y0 - mg);
                            const int rx1 = std::min(nx_ - 1, x1 + mg), ry1 = std::min(ny_ - 1, y1 + mg);

                            clear_flag(cx, cx.marked_goals, kFlagGoal);
                            cx.goal_hash = 0;
                            Box tbox;
                            std::vector<int> srcs;
                            if (ts.is_start) {
                                srcs = pad_terms;
                                set_flag(cx, cx.marked_goals, ts.anchor, kFlagGoal);
                                cx.goal_hash = detail::set_term(0x676f616c, static_cast<uint64_t>(ts.anchor));
                                tbox.add(Vec2{static_cast<double>(node_x(ts.anchor)), static_cast<double>(node_y(ts.anchor))});
                            } else {
                                srcs = {ts.anchor};
                                for (int g : pad_terms) {
                                    NodeRec& gr = cx.nodes.mut_idx(static_cast<std::size_t>(g));
                                    if (!(gr.flags & kFlagGoal)) {
                                        gr.flags |= kFlagGoal;
                                        cx.marked_goals.push_back(g);
                                        cx.goal_hash += detail::set_term(0x676f616c, static_cast<uint64_t>(g));
                                    }
                                    tbox.add(Vec2{static_cast<double>(node_x(g)), static_cast<double>(node_y(g))});
                                }
                            }
                            hard_ = false;
                            pres_ = kViaSwapPres;
                            penalised_ = true;
                            cx.forbid_vias = true;
                            cx.no_heur = true;
                            cx.no_track_layers = 0;
                            for (int l = 0; l < nl_; ++l)
                                if (l != ts.layer_a) cx.no_track_layers |= 1u << l;
                            cx.search_weight = kViaSwapWeight;
                            cx.exp_limit = swap_lim;
                            cx.hcache_valid = false;
                            std::vector<int> cand_path;
                            const bool found = search(cx, n, srcs, tbox, rx0, ry0, rx1, ry1, cand_path);
                            const bool capped = !found && cx.limit_hit;
                            reset_search();

                            bool path_ok = found && cand_path.size() >= 2;
                            if (path_ok) {
                                for (int nd : cand_path)
                                    if (node_l(nd) != ts.layer_a) path_ok = false;
                                if (ts.is_start && cand_path.back() != ts.anchor) path_ok = false;
                                if (!ts.is_start && cand_path.front() != ts.anchor) path_ok = false;
                            }
                            if (!path_ok) {
                                clear_flag(cx, cx.marked_terms, kFlagTerm);
                                clear_flag(cx, cx.marked_necks, kFlagNeck);
                                clear_own_sites(cx);
                                undo_to(cx, mark);
                                record(n, "swap_tail", capped ? "cap_hit" : "no_path", vn0, vn0, e0, c0, s0);
                                continue;
                            }

                            std::vector<uint8_t> narrow = make_narrow(plan, cand_path);
                            clear_flag(cx, cx.marked_terms, kFlagTerm);
                            clear_flag(cx, cx.marked_necks, kFlagNeck);
                            clear_own_sites(cx);
                            Conn merged;
                            if (ts.is_start) {
                                merged.nodes.insert(merged.nodes.end(), cand_path.begin(), cand_path.end());
                                merged.narrow.insert(merged.narrow.end(), narrow.begin(), narrow.end());
                                merged.nodes.insert(merged.nodes.end(),
                                                    held.nodes.begin() + static_cast<std::ptrdiff_t>(ts.v_idx + 2),
                                                    held.nodes.end());
                                merged.narrow.insert(merged.narrow.end(),
                                                     held.narrow.begin() + static_cast<std::ptrdiff_t>(ts.v_idx + 2),
                                                     held.narrow.end());
                            } else {
                                merged.nodes.insert(merged.nodes.end(), held.nodes.begin(),
                                                    held.nodes.begin() + static_cast<std::ptrdiff_t>(ts.v_idx));
                                merged.narrow.insert(merged.narrow.end(), held.narrow.begin(),
                                                     held.narrow.begin() + static_cast<std::ptrdiff_t>(ts.v_idx));
                                merged.nodes.insert(merged.nodes.end(), cand_path.begin(), cand_path.end());
                                merged.narrow.insert(merged.narrow.end(), narrow.begin(), narrow.end());
                            }
                            states_[n] = orig_n;
                            states_[n].conns[static_cast<std::size_t>(ci)] = std::move(merged);
                            rebuild_junctions(states_[n]);
                            stamp_net(n, +1);
                            const int vn1 = via_len(n).first;
                            if (vn1 >= vn0 || states_[n].routed < saved_routed_n) {
                                undo_to(cx, mark);
                                record(n, "swap_tail", "no_via_drop", vn0, vn1, e0, c0, s0);
                                continue;
                            }
                            if (resolve_blockers(n, "swap_tail", joined_n, vn0, vn1, mark, blk_lim, e0, c0, s0, swap_saved)) {
                                improved_tail = true;
                                rebuild_tail_owner();
                                break;
                            }
                        }
                        if (!improved_tail) break;
                    }
                }
            }

            // Sub-pass 2: full-stretch 0-via (and optional disjoint 1-via) swaps.
            for (int n : cands) {
                if (!do_full_0via && !allow_1via) break;
                if (out_of_time()) break;
                if (total_expansions() >= limit_exp) {
                    hit_budget = true;
                    break;
                }
                if (states_[n].conns.empty() || conflicts(n) > 0 || via_len(n).first == 0) continue;
                const NetPlan& plan = plans_[n];
                const int nc0 = static_cast<int>(states_[n].conns.size());
                for (int ci = 0; ci < nc0; ++ci) {
                    if (out_of_time()) break;
                    if (total_expansions() >= limit_exp) {
                        hit_budget = true;
                        break;
                    }
                    if (static_cast<std::size_t>(ci) >= states_[n].conns.size()) break;
                    const auto stretches = via_stretches(n, ci);
                    for (const auto& [cut_a, cut_b] : stretches) {
                        if (out_of_time()) break;
                        if (total_expansions() >= limit_exp) {
                            hit_budget = true;
                            break;
                        }
                        if (static_cast<std::size_t>(ci) >= states_[n].conns.size() ||
                            cut_b >= states_[n].conns[static_cast<std::size_t>(ci)].nodes.size())
                            break;
                        int v_st = 0;
                        {
                            const auto& nds = states_[n].conns[static_cast<std::size_t>(ci)].nodes;
                            for (std::size_t k = cut_a; k < cut_b; ++k)
                                if (nds[k] / layer_stride != nds[k + 1] / layer_stride) ++v_st;
                        }
                        if (v_st == 0) continue;
                        std::vector<int> comp_a, comp_b;
                        if (!split_stretch(n, ci, cut_a, cut_b, comp_a, comp_b)) continue;

                        uint32_t mask_a = 0, mask_b = 0;
                        for (int u : comp_a) mask_a |= 1u << node_l(u);
                        for (int u : comp_b) mask_b |= 1u << node_l(u);
                        const uint32_t common = (mask_a & mask_b) & ~foreign_pour_mask(n);
                        const std::vector<int>& small_c = comp_a.size() <= comp_b.size() ? comp_a : comp_b;
                        const std::vector<int>& large_c = comp_a.size() <= comp_b.size() ? comp_b : comp_a;
                        const uint32_t mask_s = comp_a.size() <= comp_b.size() ? mask_a : mask_b;
                        const uint32_t mask_l = comp_a.size() <= comp_b.size() ? mask_b : mask_a;

                        auto run_swap = [&](bool mode_zero, uint32_t layer_override) -> bool {
                            if (total_expansions() >= limit_exp) {
                                hit_budget = true;
                                return false;
                            }
                            if (!net_seen[static_cast<std::size_t>(n)]) {
                                net_seen[static_cast<std::size_t>(n)] = 1;
                                ++considered;
                            }
                            const char* mode = mode_zero ? "swap_0via" : "swap_1via";
                            const long long e0 = cx.expansions + cx.coarse_expansions;
                            const long long c0 = cx.coarse_expansions;
                            const long long s0 = cx.searches;
                            const auto joined_n = joined_pads(n);
                            const int saved_routed_n = states_[n].routed;
                            const int vn0 = via_len(n).first;

                            const std::size_t mark = undo_.size();
                            change_begin(cx, n);
                            const NetState orig_n = undo_[mark].st;
                            states_[n].conns.clear();

                            mark_net_terms(cx, n);
                            for (int k = 0; k < static_cast<int>(orig_n.conns.size()); ++k) {
                                if (k != ci) {
                                    mark_own_vias(cx, n, orig_n.conns[static_cast<std::size_t>(k)].nodes);
                                } else {
                                    const auto& nds = orig_n.conns[static_cast<std::size_t>(ci)].nodes;
                                    if (cut_a > 0) {
                                        std::vector<int> pre(nds.begin(), nds.begin() + static_cast<std::ptrdiff_t>(cut_a + 1));
                                        mark_own_vias(cx, n, pre);
                                    }
                                    if (cut_b + 1 < nds.size()) {
                                        std::vector<int> suf(nds.begin() + static_cast<std::ptrdiff_t>(cut_b), nds.end());
                                        mark_own_vias(cx, n, suf);
                                    }
                                }
                            }

                            std::vector<int> cand_path;
                            bool found = false;
                            bool capped = false;
                            hard_ = false;
                            pres_ = kViaSwapPres;
                            penalised_ = true;
                            if (mode_zero) {
                                const uint32_t am = layer_override ? layer_override : common;
                                std::vector<int> src_l, dst_l;
                                for (int u : small_c)
                                    if (am & (1u << node_l(u))) src_l.push_back(u);
                                for (int u : large_c)
                                    if (am & (1u << node_l(u))) dst_l.push_back(u);
                                found = search_between(n, src_l, dst_l, true, am, 1.0, kViaSwapWeight, swap_lim, cand_path,
                                                       capped);
                                if (found && path_vias(cand_path, layer_stride) >= v_st) found = false;
                            } else {
                                std::vector<int> try_layers;
                                for (int l1 = 0; l1 < nl_; ++l1)
                                    if ((mask_s & (1u << l1)) && (mask_l & ~(1u << l1))) try_layers.push_back(l1);
                                if (try_layers.size() > 2) try_layers = {try_layers.front(), try_layers.back()};
                                int best_v = v_st;
                                const long long lim1 = std::min(swap_lim, kViaSwap1ExpLimit);
                                for (int l1 : try_layers) {
                                    if (total_expansions() >= limit_exp) {
                                        hit_budget = true;
                                        break;
                                    }
                                    std::vector<int> src_1, dst_1;
                                    for (int u : small_c)
                                        if (node_l(u) == l1) src_1.push_back(u);
                                    for (int u : large_c)
                                        if (node_l(u) != l1) dst_1.push_back(u);
                                    std::vector<int> p;
                                    bool c2 = false;
                                    if (search_between(n, src_1, dst_1, false, 0u, kViaDisjointMult, kViaSwapWeight, lim1, p,
                                                       c2)) {
                                        const int vc = path_vias(p, layer_stride);
                                        if (vc < best_v) {
                                            best_v = vc;
                                            cand_path = std::move(p);
                                            found = true;
                                            if (best_v == 1) break;
                                        }
                                    } else if (c2) {
                                        capped = true;
                                    }
                                }
                            }
                            reset_search();

                            if (!found) {
                                clear_flag(cx, cx.marked_terms, kFlagTerm);
                                clear_flag(cx, cx.marked_necks, kFlagNeck);
                                clear_own_sites(cx);
                                undo_to(cx, mark);
                                record(n, mode, capped ? "cap_hit" : "no_path", vn0, vn0, e0, c0, s0);
                                return false;
                            }

                            // Build narrow flags BEFORE clearing kFlagNeck!
                            states_[n] = orig_n;
                            apply_stretch(states_[n], plan, ci, cut_a, cut_b, std::move(cand_path));
                            clear_flag(cx, cx.marked_terms, kFlagTerm);
                            clear_flag(cx, cx.marked_necks, kFlagNeck);
                            clear_own_sites(cx);
                            stamp_net(n, +1);
                            const int vn1 = via_len(n).first;
                            if (vn1 >= vn0 || states_[n].routed < saved_routed_n) {
                                undo_to(cx, mark);
                                record(n, mode, "no_via_drop", vn0, vn1, e0, c0, s0);
                                return false;
                            }
                            return resolve_blockers(n, mode, joined_n, vn0, vn1, mark, blk_lim, e0, c0, s0, swap_saved);
                        };

                        bool won = false;
                        if (do_full_0via) {
                            if (nl_ == 2 && common == 3u) {
                                won = run_swap(true, 1u);
                                if (!won && !hit_budget && !out_of_time()) won = run_swap(true, 2u);
                            } else if (common != 0) {
                                won = run_swap(true, 0u);
                            }
                        }
                        if (!won && allow_1via && v_st >= 2 && !hit_budget && !out_of_time()) {
                            bool has_disjoint = false;
                            for (int l1 = 0; l1 < nl_; ++l1)
                                if ((mask_s & (1u << l1)) && (mask_l & ~(1u << l1))) has_disjoint = true;
                            if (has_disjoint) won = run_swap(false, 0u);
                        }
                        if (won) break;
                        if (hit_budget) break;
                    }
                    if (hit_budget) break;
                }
                if (hit_budget) break;
            }

            // Sub-pass 2b: whole-net single-layer swap for multi-connection through-hole nets
            // (`swap_whole_th`). Moving all connections of a 2..6-connection TH net to one layer
            // at once yields v_drop >= 2..6, giving `resolve_blockers` room to flip/detour blockers.
            for (int n : cands) {
                if (!do_full_0via || hit_budget || out_of_time()) break;
                if (total_expansions() >= limit_exp) {
                    hit_budget = true;
                    break;
                }
                if (!through_hole_only(n) || states_[n].conns.size() < 2 || states_[n].conns.size() > 6) continue;
                if (conflicts(n) > 0) continue;
                const int vn0 = via_len(n).first;
                if (vn0 < 2) continue;
                if (!net_seen[static_cast<std::size_t>(n)]) {
                    net_seen[static_cast<std::size_t>(n)] = 1;
                    ++considered;
                }
                const auto joined_n = joined_pads(n);
                const int saved_routed_n = states_[n].routed;
                bool won_whole = false;
                for (int l = 0; l < nl_ && !won_whole && !hit_budget && !out_of_time(); ++l) {
                    if (foreign_pour_mask(n) & (1u << l)) continue;
                    if (total_expansions() >= limit_exp) {
                        hit_budget = true;
                        break;
                    }
                    const long long e0 = cx.expansions + cx.coarse_expansions;
                    const long long c0 = cx.coarse_expansions;
                    const long long s0 = cx.searches;
                    const std::size_t mark = undo_.size();
                    change_begin(cx, n);
                    hard_ = false;
                    pres_ = kViaSwapPres;
                    penalised_ = true;
                    via_cost_ = saved_via_cost;
                    cx.forbid_vias = true;
                    cx.wide_route = true;
                    cx.no_heur = true;
                    cx.no_track_layers = 0;
                    for (int ol = 0; ol < nl_; ++ol)
                        if (ol != l) cx.no_track_layers |= 1u << ol;
                    cx.search_weight = kViaSwapWeight;
                    cx.exp_limit = swap_lim;
                    cx.via_budget = 0;
                    cx.must_join = &joined_n;
                    cx.hcache_valid = false;
                    route_net(cx, n);
                    reset_search();
                    stamp_net(n, +1);
                    const int vn1 = via_len(n).first;
                    if (states_[n].routed < saved_routed_n || vn1 >= vn0) {
                        undo_to(cx, mark);
                        record(n, "swap_whole", states_[n].routed < saved_routed_n ? "cap_hit" : "no_via_drop", vn0, vn1, e0,
                               c0, s0);
                        continue;
                    }
                    won_whole = resolve_blockers(n, "swap_whole", joined_n, vn0, vn1, mark, blk_lim, e0, c0, s0, swap_saved);
                }
            }
            if (swap_saved == 0) break;
        }
    };

    // Tier 1 (fast zero-coarse sweep, exp_limit = 500 < 512 active_trigger): visits every
    // via-bearing net at negligible cost before any B=4 coarse heuristic search can spend budget.
    const long long lcr_start = total_expansions();
    const long long lcr_budget = std::max(0LL, limit_exp - lcr_start);
    const long long fast_a_limit = lcr_start + std::max(kViaPairWorkFloor, (lcr_budget * 10) / 100);
    run_single_net_stage(order, kViaFastExpLimit, 0, /*try_whole_th=*/true, std::min(limit_exp, fast_a_limit), 1);

    // Tier 1b (same-layer power daisy-chaining): multi-pad power/bus nets (>= 8 pads), sorted
    // most-vias-first (GND, +5V, +3.3V first), get full single-layer reroute before swaps.
    if (!out_of_time() && total_expansions() < limit_exp) {
        std::vector<int> power_order;
        for (int n : order) {
            const NetPlan& plan = plans_[n];
            if (!plan.routable || plan.fanout || plan.via < 0 || plan.terms.size() < 8) continue;
            if (!states_[n].conns.empty() && conflicts(n) == 0 && via_len(n).first > 0) power_order.push_back(n);
        }
        std::stable_sort(power_order.begin(), power_order.end(), [&](int a, int b) {
            const int va = via_len(a).first, vb = via_len(b).first;
            if (va != vb) return va > vb;
            return a < b;
        });
        if (!power_order.empty()) {
            const long long p_start = total_expansions();
            const long long p_rem = std::max(0LL, limit_exp - p_start);
            const long long p_limit = p_start + std::max(kViaPairWorkFloor, (p_rem * 30) / 100);
            run_single_net_stage(power_order, kViaConnExpLimit, 0, /*try_whole_th=*/false, std::min(limit_exp, p_limit), 1);
        }
    }

    // Tier 2: unified dirty-tracked multi-net swaps (`swap_pair`, `swap_tail`, `swap_0via`,
    // `swap_whole_th`), repeating only on nets whose neighborhood changed.
    if (!out_of_time() && total_expansions() < limit_exp) {
        run_swap_stage(kViaSwapExpLimit, kViaSwapBlockerExpLimit, /*do_full_0via=*/true, /*allow_1via=*/false, 4);
    }
    // Tier 3: deep single-net 0-via + elevated sweep and disjoint 1-via swaps on remaining budget.
    if (!out_of_time() && total_expansions() < limit_exp) {
        run_single_net_stage(order, kViaConnExpLimit, kViaConnExpLimit, /*try_whole_th=*/false, limit_exp, 1);
    }
    if (!out_of_time() && total_expansions() < limit_exp) {
        run_swap_stage(kViaSwap1ExpLimit, kViaSwapBlockerExpLimit, /*do_full_0via=*/false, /*allow_1via=*/true, 1);
    }
    if (total_expansions() >= limit_exp) hit_budget = true;

    reset_search();
    int improved = 0;
    for (uint8_t f : net_improved_flag) improved += f;
    if (considered > 0)
        note(res, "layer-change reroute considered " + std::to_string(considered) + " nets, removed " +
                      std::to_string(vias_removed) + " vias on " + std::to_string(improved) + " nets");
    return vias_removed;
}

int GridRouter::conflicts_of(const Ctx& cx, int net) const {
    if (!cx.ov) return conflicts(net);
    ++cx.ov->conflict_calls;
    int bad = 0;
    for (const auto& c : state_of(cx, net).conns) bad += conn_conflicts(net, c, nullptr, &cx);
    return bad;
}

int GridRouter::reroute_layer_changes_parallel(RouteResult& res, const std::vector<int>& order, long long limit_exp,
                                               bool& hit_budget) {
    // Plan item 74 (Step MC2): parallel wave evaluation of layer-change reroute under --wide-batch
    // using per-worker own-stamp subtraction + RepairOverlay and deterministic canonical-order commit.
    // Fixed wave sizes independent of thread count so 1t == 2t == 4t == 8t == 16t == 32t produce
    // byte-identical sessions, expansion counts, via_attempts, and work metrics.
    constexpr std::size_t kSingleWave = 48;
    constexpr std::size_t kSwapWave = 64;
    Ctx& main_cx = ctx_[0];
    const double saved_via_cost = via_cost_;
    const int layer_stride = nx_ * ny_;
    int considered = 0, vias_removed = 0;

    auto foreign_pour_mask = [&](int net) -> uint32_t {
        uint32_t m = 0;
        for (const auto& pl : b_.planes)
            if (pl.net != net && pl.layer >= 0 && pl.layer < 32) m |= 1u << pl.layer;
        const uint32_t all_layers_mask = nl_ >= 32 ? ~0u : ((1u << nl_) - 1u);
        // When every copper layer carries a foreign pour on a 2-layer THT/hybrid or --minimize-vias
        // board (e.g. Redox Rev 1 with GND pours on both F.Cu and B.Cu), signals already route on
        // poured layers; masking all layers would paralyze via reduction.
        if ((board_2l_via_min_ || board_has_hybrid_pad_cluster_) && (m & all_layers_mask) == all_layers_mask)
            return 0u;
        return m;
    };
    std::vector<uint8_t> net_seen(states_.size(), 0);
    std::vector<uint8_t> net_improved_flag(states_.size(), 0);

    auto rebuild_junctions = [](NetState& st) {
        st.junctions.clear();
        for (const auto& c : st.conns) {
            if (c.nodes.empty()) continue;
            st.junctions.push_back(c.nodes.front());
            st.junctions.push_back(c.nodes.back());
        }
    };

    auto make_narrow = [&](const Ctx& cx, const NetPlan& plan, const std::vector<int>& path) {
        std::vector<uint8_t> narrow(path.size(), 0);
        if (plan.has_neck)
            for (std::size_t k = 0; k < path.size(); ++k) narrow[k] = in_neck(cx, path[k]) ? 1 : 0;
        return narrow;
    };

    auto apply_stretch_nar = [&](NetState& st, int ci, std::size_t cut_a, std::size_t cut_b, std::vector<int> path,
                                 std::vector<uint8_t> nar) {
        const Conn orig = st.conns[static_cast<std::size_t>(ci)];
        if (cut_a == 0 && cut_b + 1 == orig.nodes.size()) {
            st.conns[static_cast<std::size_t>(ci)] = {std::move(path), std::move(nar)};
        } else {
            std::vector<Conn> repl;
            if (cut_a > 0) {
                Conn pre;
                pre.nodes.assign(orig.nodes.begin(), orig.nodes.begin() + static_cast<std::ptrdiff_t>(cut_a + 1));
                pre.narrow.assign(orig.narrow.begin(), orig.narrow.begin() + static_cast<std::ptrdiff_t>(cut_a + 1));
                repl.push_back(std::move(pre));
            }
            repl.push_back({std::move(path), std::move(nar)});
            if (cut_b + 1 < orig.nodes.size()) {
                Conn suf;
                suf.nodes.assign(orig.nodes.begin() + static_cast<std::ptrdiff_t>(cut_b), orig.nodes.end());
                suf.narrow.assign(orig.narrow.begin() + static_cast<std::ptrdiff_t>(cut_b), orig.narrow.end());
                repl.push_back(std::move(suf));
            }
            st.conns[static_cast<std::size_t>(ci)] = std::move(repl[0]);
            for (std::size_t r = 1; r < repl.size(); ++r) st.conns.push_back(std::move(repl[r]));
        }
        rebuild_junctions(st);
    };

    auto reset_worker_search = [&](Ctx& cx) {
        cx.ov->via_cost = saved_via_cost;
        cx.ov->hard = true;
        cx.ov->pres = 0.0f;
        cx.ov->penalised = false;
        cx.forbid_vias = false;
        cx.wide_route = false;
        cx.no_heur = false;
        cx.heur_cap = 0;
        cx.no_track_layers = 0;
        cx.search_weight = 0.0;
        cx.exp_limit = 0;
        cx.via_budget = -1;
        cx.must_join = nullptr;
        cx.hcache_valid = false;
        clear_flag(cx, cx.marked_goals, kFlagGoal);
        cx.goal_hash = 0;
    };

    auto ov_spent = [](const Ctx& cx) -> long long {
        return cx.expansions + cx.heur_expansions - cx.known_fail_expansions;
    };

    // Fast allocation-light joined_pads for a net already known to have zero conflicts:
    // identical to joined_pads(net) without re-running per-vertex conflict checks or per-node
    // unordered_map allocations (zero Windows heap contention across parallel workers).
    auto joined_pads_clean = [&](const Ctx* cx, int net) -> std::vector<uint8_t> {
        const NetPlan& p = plans_[net];
        const NetState& st = state_of(cx, net);
        const std::size_t np = p.terms.size();
        const std::size_t nc = st.conns.size();
        std::vector<uint8_t> joined(np, 0);
        if (p.fanout) {
            for (std::size_t k = 0; k < np; ++k) {
                if (!p.fanout_pad[k] || (k < p.fanout_existing.size() && p.fanout_existing[k])) {
                    joined[k] = 1;
                    continue;
                }
                for (const auto& c : st.conns)
                    if (std::find(p.terms[k].begin(), p.terms[k].end(), c.nodes.front()) != p.terms[k].end()) joined[k] = 1;
            }
            return joined;
        }
        bool found_tree = false;
        if (nc > 0) {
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
            std::size_t total_pts = 0;
            for (const auto& t : p.terms) total_pts += t.size();
            for (const auto& c : st.conns) total_pts += c.nodes.size();
            std::vector<std::pair<int, int>> entries;
            entries.reserve(total_pts);
            for (std::size_t k = 0; k < np; ++k)
                for (int nd : p.terms[k]) entries.emplace_back(nd, static_cast<int>(k));
            for (std::size_t i = 0; i < nc; ++i)
                for (int nd : st.conns[i].nodes) entries.emplace_back(nd, static_cast<int>(np + i));
            std::sort(entries.begin(), entries.end());
            for (std::size_t i = 1; i < entries.size(); ++i)
                if (entries[i].first == entries[i - 1].first) unite(entries[i - 1].second, entries[i].second);
            std::vector<int> size(np + nc, 0);
            int root = -1;
            for (std::size_t k = 0; k < np; ++k) {
                if (p.terms[k].empty()) continue;
                const int r = find(static_cast<int>(k));
                if (++size[r] > (root < 0 ? 0 : size[root])) root = r;
            }
            if (root >= 0 && size[root] >= 2) {
                found_tree = true;
                for (std::size_t k = 0; k < np; ++k)
                    if (!p.terms[k].empty() && find(static_cast<int>(k)) == root) joined[k] = 1;
                if (std::find(joined.begin(), joined.end(), 0) != joined.end())
                    for (std::size_t i = 0; i < nc; ++i)
                        if (find(static_cast<int>(np + i)) == root) add_via_contacts(net, st.conns[i], joined);
            }
        }
        if (!found_tree) {
            for (std::size_t k = 0; k < np; ++k)
                if (!p.terms[k].empty()) {
                    joined[k] = 1;
                    break;
                }
        }
        if (p.group.size() == np) {
            std::vector<uint8_t> reached(np, 0);
            for (std::size_t k = 0; k < np; ++k)
                if (joined[k] && p.group[k] >= 0) reached[static_cast<std::size_t>(p.rep[k])] = 1;
            for (std::size_t k = 0; k < np; ++k)
                if (p.group[k] >= 0 && reached[static_cast<std::size_t>(p.rep[k])]) joined[k] = 1;
        }
        return joined;
    };

    // Flat-vector union-find stretch splitter (zero per-node heap allocations / zero allocator
    // lock contention across parallel workers).
    auto split_stretch_fast = [&](const Ctx* cx, int net, int ci, std::size_t cut_a, std::size_t cut_b,
                                  std::vector<int>& comp_a, std::vector<int>& comp_b) -> bool {
        const NetState& st = state_of(cx, net);
        if (ci < 0 || static_cast<std::size_t>(ci) >= st.conns.size()) return false;
        const auto& nodes = st.conns[static_cast<std::size_t>(ci)].nodes;
        const std::size_t sz = nodes.size();
        if (cut_a >= cut_b || cut_b >= sz) return false;
        const bool has_pref = cut_a > 0;
        const bool has_suff = cut_b + 1 < sz;
        const NetPlan& p = plans_[net];
        const std::size_t np = p.terms.size();
        const std::size_t nc = st.conns.size();
        const std::size_t pref_id = np + nc;
        const std::size_t suff_id = np + nc + 1;
        std::vector<int> parent(np + nc + 2);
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
        if (p.group.size() == np) {
            for (std::size_t k = 0; k < np; ++k)
                if (p.group[k] >= 0) unite(static_cast<int>(k), p.rep[k]);
        }
        std::size_t total_pts = 0;
        for (const auto& t : p.terms) total_pts += t.size();
        for (std::size_t i = 0; i < nc; ++i)
            if (static_cast<int>(i) != ci) total_pts += st.conns[i].nodes.size();
        if (has_pref) total_pts += cut_a + 1;
        if (has_suff) total_pts += sz - cut_b;
        std::vector<std::pair<int, int>> entries;
        entries.reserve(total_pts);
        for (std::size_t k = 0; k < np; ++k)
            for (int nd : p.terms[k]) entries.emplace_back(nd, static_cast<int>(k));
        for (std::size_t i = 0; i < nc; ++i) {
            if (static_cast<int>(i) == ci) continue;
            for (int nd : st.conns[i].nodes) entries.emplace_back(nd, static_cast<int>(np + i));
        }
        if (has_pref)
            for (std::size_t k = 0; k <= cut_a; ++k) entries.emplace_back(nodes[k], static_cast<int>(pref_id));
        if (has_suff)
            for (std::size_t k = cut_b; k < sz; ++k) entries.emplace_back(nodes[k], static_cast<int>(suff_id));
        std::sort(entries.begin(), entries.end());
        for (std::size_t i = 1; i < entries.size(); ++i)
            if (entries[i].first == entries[i - 1].first) unite(entries[i - 1].second, entries[i].second);

        auto find_owner = [&](int nd) -> int {
            auto it = std::lower_bound(entries.begin(), entries.end(), std::pair<int, int>{nd, -1});
            if (it == entries.end() || it->first != nd) return -1;
            return it->second;
        };
        const int oa = find_owner(nodes[cut_a]);
        const int ob = find_owner(nodes[cut_b]);
        if (oa < 0 || ob < 0) return false;
        const int ra = find(oa);
        const int rb = find(ob);
        if (ra == rb) return false;
        for (std::size_t k = cut_a + 1; k < cut_b; ++k) {
            const int ok_o = find_owner(nodes[k]);
            if (ok_o < 0) continue;
            const int r = find(ok_o);
            if (r != ra && r != rb) return false;
        }
        comp_a.clear();
        comp_b.clear();
        for (std::size_t k = 0; k < np; ++k) {
            const int rk = find(static_cast<int>(k));
            if (rk == ra) comp_a.insert(comp_a.end(), p.terms[k].begin(), p.terms[k].end());
            else if (rk == rb) comp_b.insert(comp_b.end(), p.terms[k].begin(), p.terms[k].end());
        }
        for (std::size_t i = 0; i < nc; ++i) {
            if (static_cast<int>(i) == ci) continue;
            const int ri = find(static_cast<int>(np + i));
            if (ri == ra) comp_a.insert(comp_a.end(), st.conns[i].nodes.begin(), st.conns[i].nodes.end());
            else if (ri == rb) comp_b.insert(comp_b.end(), st.conns[i].nodes.begin(), st.conns[i].nodes.end());
        }
        if (has_pref) {
            const int rp = find(static_cast<int>(pref_id));
            if (rp == ra) comp_a.insert(comp_a.end(), nodes.begin(), nodes.begin() + static_cast<std::ptrdiff_t>(cut_a + 1));
            else if (rp == rb)
                comp_b.insert(comp_b.end(), nodes.begin(), nodes.begin() + static_cast<std::ptrdiff_t>(cut_a + 1));
        }
        if (has_suff) {
            const int rs = find(static_cast<int>(suff_id));
            if (rs == ra) comp_a.insert(comp_a.end(), nodes.begin() + static_cast<std::ptrdiff_t>(cut_b), nodes.end());
            else if (rs == rb) comp_b.insert(comp_b.end(), nodes.begin() + static_cast<std::ptrdiff_t>(cut_b), nodes.end());
        }
        std::sort(comp_a.begin(), comp_a.end());
        comp_a.erase(std::unique(comp_a.begin(), comp_a.end()), comp_a.end());
        std::sort(comp_b.begin(), comp_b.end());
        comp_b.erase(std::unique(comp_b.begin(), comp_b.end()), comp_b.end());
        return !comp_a.empty() && !comp_b.empty();
    };

    struct StretchRef {
        int ci = -1;
        std::size_t cut_a = 0, cut_b = 0;
        int v_st = 0;
    };
    // O(total_nodes log total_nodes) ONCE per net (instead of O(nc * total_nodes) per connection).
    auto collect_net_stretches = [&](int net, std::vector<StretchRef>& out) {
        const NetState& st = states_[net];
        const NetPlan& p = plans_[net];
        const std::size_t nc = st.conns.size();
        if (nc == 0) return;
        if (nc == 1 && p.terms.size() <= 2) {
            const auto& nodes = st.conns[0].nodes;
            const int v = nodes.size() >= 2 ? path_vias(nodes, layer_stride) : 0;
            if (v > 0) out.push_back({0, 0, nodes.size() - 1, v});
            return;
        }
        std::size_t total_cnodes = 0, total_pnodes = 0;
        for (const auto& c : st.conns) total_cnodes += c.nodes.size();
        for (const auto& t : p.terms) total_pnodes += t.size();
        // Map each node -> unique owning ci, or -1 if used by >= 2 connections.
        std::vector<std::pair<int, int>> cnodes;
        cnodes.reserve(total_cnodes);
        for (int ci = 0; ci < static_cast<int>(nc); ++ci)
            for (int nd : st.conns[static_cast<std::size_t>(ci)].nodes) cnodes.emplace_back(nd, ci);
        std::sort(cnodes.begin(), cnodes.end());
        std::vector<std::pair<int, int>> cowner;
        cowner.reserve(cnodes.size());
        for (const auto& [nd, ci] : cnodes) {
            if (!cowner.empty() && cowner.back().first == nd) {
                if (cowner.back().second != ci) cowner.back().second = -1;
            } else {
                cowner.emplace_back(nd, ci);
            }
        }
        std::vector<std::pair<int, int>> pnodes;
        pnodes.reserve(total_pnodes);
        for (std::size_t k = 0; k < p.terms.size(); ++k)
            for (int nd : p.terms[k]) pnodes.emplace_back(nd, static_cast<int>(k));
        std::sort(pnodes.begin(), pnodes.end());
        pnodes.erase(std::unique(pnodes.begin(), pnodes.end(),
                                 [](const auto& a, const auto& b) { return a.first == b.first; }),
                     pnodes.end());
        auto used_other = [&](int nd, int ci) -> bool {
            auto it = std::lower_bound(cowner.begin(), cowner.end(), std::pair<int, int>{nd, -2});
            return it != cowner.end() && it->first == nd && it->second != ci;
        };
        auto pad_of = [&](int nd) -> int {
            auto it = std::lower_bound(pnodes.begin(), pnodes.end(), std::pair<int, int>{nd, -1});
            return (it != pnodes.end() && it->first == nd) ? it->second : -1;
        };

        std::vector<std::size_t> cuts;
        for (int ci = 0; ci < static_cast<int>(nc); ++ci) {
            const auto& nodes = st.conns[static_cast<std::size_t>(ci)].nodes;
            const std::size_t sz = nodes.size();
            if (sz < 2 || path_vias(nodes, layer_stride) == 0) continue;
            cuts.clear();
            cuts.push_back(0);
            int prev_pad = pad_of(nodes[0]);
            for (std::size_t k = 1; k + 1 < sz; ++k) {
                bool is_cut = used_other(nodes[k], ci);
                if (!is_cut) {
                    const int pk = pad_of(nodes[k]);
                    if (pk >= 0 && pk != prev_pad) {
                        is_cut = true;
                        prev_pad = pk;
                    }
                }
                if (is_cut) cuts.push_back(k);
            }
            cuts.push_back(sz - 1);
            for (std::size_t s = 0; s + 1 < cuts.size(); ++s) {
                int v = 0;
                for (std::size_t k = cuts[s]; k < cuts[s + 1]; ++k)
                    if (nodes[k] / layer_stride != nodes[k + 1] / layer_stride) ++v;
                if (v > 0) out.push_back({ci, cuts[s], cuts[s + 1], v});
            }
        }
    };

    auto search_between = [&](Ctx& cx, int net, const std::vector<int>& set_a, const std::vector<int>& set_b, bool forbid_vias,
                              uint32_t allow_mask, double via_mult, double search_wt, long long exp_limit,
                              std::vector<int>& path, bool& capped) -> bool {
        capped = false;
        if (set_a.empty() || set_b.empty()) return false;
        auto bbox_of = [&](const std::vector<int>& v) {
            Box b;
            for (int u : v) b.add(Vec2{static_cast<double>(node_x(u)), static_cast<double>(node_y(u))});
            return b;
        };
        const Box ba = bbox_of(set_a), bb = bbox_of(set_b);
        const double area_a = (ba.x1 - ba.x0 + 1.0) * (ba.y1 - ba.y0 + 1.0);
        const double area_b = (bb.x1 - bb.x0 + 1.0) * (bb.y1 - bb.y0 + 1.0);
        const bool a_is_goal = area_a < area_b || (area_a == area_b && set_a.size() <= set_b.size());
        const std::vector<int>& goals = a_is_goal ? set_a : set_b;
        const std::vector<int>& all_src = a_is_goal ? set_b : set_a;
        const Box& gbox = a_is_goal ? ba : bb;
        const Box& sbox_all = a_is_goal ? bb : ba;

        auto dist_to_gbox = [&](int u) {
            const double x = static_cast<double>(node_x(u)), y = static_cast<double>(node_y(u));
            const double dx = std::max(0.0, std::max(gbox.x0 - x, x - gbox.x1));
            const double dy = std::max(0.0, std::max(gbox.y0 - y, y - gbox.y1));
            return std::max(dx, dy) + (kSqrt2 - 1.0) * std::min(dx, dy);
        };

        std::vector<int> near_src;
        const std::vector<int>* srcs = &all_src;
        Box win = gbox;
        bool local_sprawl = false;
        if (all_src.size() > 64) {
            double dmin = 1e300;
            for (int u : all_src) dmin = std::min(dmin, dist_to_gbox(u));
            const double cut = std::max(dmin * 2.0 + 48.0, 120.0);
            for (int u : all_src)
                if (dist_to_gbox(u) <= cut) {
                    near_src.push_back(u);
                    win.add(Vec2{static_cast<double>(node_x(u)), static_cast<double>(node_y(u))});
                }
            if (!near_src.empty() && near_src.size() < all_src.size()) {
                srcs = &near_src;
                local_sprawl = true;
            }
        }
        int rx0, ry0, rx1, ry1;
        if (local_sprawl) {
            double dmin = 1e300;
            for (int u : *srcs) dmin = std::min(dmin, dist_to_gbox(u));
            const int mg = std::clamp(static_cast<int>(std::ceil(dmin + 48.0)), 48, 180);
            rx0 = std::max(0, static_cast<int>(win.x0) - mg);
            ry0 = std::max(0, static_cast<int>(win.y0) - mg);
            rx1 = std::min(nx_ - 1, static_cast<int>(win.x1) + mg);
            ry1 = std::min(ny_ - 1, static_cast<int>(win.y1) + mg);
        } else {
            win.add(sbox_all);
            const double span = std::max(win.x1 - win.x0, win.y1 - win.y0);
            const int mg = std::clamp(static_cast<int>(std::ceil(span + 128.0)), 128, 512);
            rx0 = std::max(0, static_cast<int>(win.x0) - mg);
            ry0 = std::max(0, static_cast<int>(win.y0) - mg);
            rx1 = std::min(nx_ - 1, static_cast<int>(win.x1) + mg);
            ry1 = std::min(ny_ - 1, static_cast<int>(win.y1) + mg);
        }

        clear_flag(cx, cx.marked_goals, kFlagGoal);
        cx.goal_hash = 0;
        for (int g : goals) {
            NodeRec& gr = cx.nodes.mut_idx(static_cast<std::size_t>(g));
            if (!(gr.flags & kFlagGoal)) {
                gr.flags |= kFlagGoal;
                cx.marked_goals.push_back(g);
                cx.goal_hash += detail::set_term(0x676f616c, static_cast<uint64_t>(g));
            }
        }
        cx.ov->via_cost = saved_via_cost * via_mult;
        cx.forbid_vias = forbid_vias;
        cx.wide_route = true;
        cx.no_heur = is_penalised(cx);
        cx.no_track_layers = 0;
        if (allow_mask != 0 && nl_ <= 32) {
            for (int l = 0; l < nl_; ++l)
                if (!(allow_mask & (1u << l))) cx.no_track_layers |= 1u << l;
        }
        cx.search_weight = search_wt;
        cx.exp_limit = exp_limit;
        cx.hcache_valid = false;

        bool found = false;
        const int max_tries = forbid_vias ? 1 : 8;
        for (int attempt = 0; attempt < max_tries; ++attempt) {
            path.clear();
            found = search(cx, net, *srcs, gbox, rx0, ry0, rx1, ry1, path);
            if (!found) {
                capped = cx.limit_hit;
                break;
            }
            if (forbid_vias) break;
            const int bad = bad_via_in_path(net, path);
            if (bad < 0) break;
            mark_own_site(cx, static_cast<std::size_t>(node_y(bad)) * nx_ + node_x(bad));
            found = false;
        }

        cx.ov->via_cost = saved_via_cost;
        cx.forbid_vias = false;
        cx.wide_route = false;
        cx.no_heur = false;
        cx.heur_cap = 0;
        cx.no_track_layers = 0;
        cx.search_weight = 0.0;
        cx.exp_limit = 0;
        cx.hcache_valid = false;
        clear_flag(cx, cx.marked_goals, kFlagGoal);
        cx.goal_hash = 0;
        return found && path.size() >= 2;
    };

    struct ViaTaskResult {
        struct NetChange {
            int net = -1;
            NetState st;
            std::vector<uint8_t> joined_before;
            int vias_before = 0;
            int routed_before = 0;
        };
        int net = -1;
        int ci = -1;
        std::size_t cut_a = 0, cut_b = 0;
        bool considered = false;
        bool improved = false;
        bool hit_budget = false;
        bool stopped = false;
        // True for any single-net 0-via stretch win (full-conn or sub-stretch): allows merging
        // multiple non-colliding stretches on the same net within a single wave.
        bool single_stretch_0via = false;
        std::vector<int> repl_path;
        std::vector<uint8_t> repl_narrow;
        std::vector<NetChange> changes;
        int vias_before_total = 0;
        int vias_after_total = 0;
        std::array<long long, kSpecCountN> counts{};
        SearchRepeats rep;
        LegalityCounts legality;
        TargetFailureCounts target_failures;
        std::vector<Ctx::SpecSeen> seen;
        std::vector<SearchRec> top;
        long long stamps = 0;
        long long conflict_calls = 0;
        uint32_t forbid_seq = 0;
        std::vector<ViaReduceAttempt> via_attempts;
        std::vector<int> accepted_attempt_indices;
    };

    // Another change in this wave can move a junction or remove the last contact
    // to a branch. The pad count alone cannot detect a branch without pads.
    auto rejoins_current_tree = [&](const ViaTaskResult& r) {
        std::vector<int> a, b;
        if (r.repl_path.empty() || !split_stretch_fast(nullptr, r.net, r.ci, r.cut_a, r.cut_b, a, b)) return false;
        const int first = r.repl_path.front(), last = r.repl_path.back();
        auto contains = [](const std::vector<int>& nodes, int n) {
            return std::binary_search(nodes.begin(), nodes.end(), n);
        };
        return (contains(a, first) && contains(b, last)) || (contains(b, first) && contains(a, last));
    };

    auto record_ov = [&](const Ctx& cx, ViaTaskResult& out, int net, const char* mode, const char* outcome, int old_v,
                         int new_v, long long e0, long long c0, long long s0, bool accepted = false) {
        const long long srch = cx.searches - s0;
        if (srch <= 0) return;
        const long long exp = cx.expansions + cx.coarse_expansions - e0;
        const long long coarse = cx.coarse_expansions - c0;
        if (accepted) out.accepted_attempt_indices.push_back(static_cast<int>(out.via_attempts.size()));
        out.via_attempts.push_back({b_.nets[net].name, mode, outcome, old_v, new_v, exp, coarse, srch});
    };

    auto ov_clean_no_new_conflicts = [&](const Ctx& cx, std::size_t mark) -> bool {
        int bx[4];
        if (!change_box(cx, mark, bx)) return true;
        for (std::size_t o = 0; o < states_.size(); ++o) {
            const int oi = static_cast<int>(o);
            if (state_of(cx, oi).conns.empty() || !touches(cx, oi, bx)) continue;
            const int c_now = conflicts_in(oi, bx, &cx);
            if (c_now > 0 && (net_conflicts_[o] == 0 || c_now > net_conflicts_[o])) return false;
        }
        return true;
    };

    auto eval_via_task = [&](Ctx& wcx, auto&& fn) -> ViaTaskResult {
        ViaTaskResult out;
        if (!wcx.repair_ov) wcx.repair_ov = std::make_unique<RepairOverlay>();
        RepairOverlay& ov = *wcx.repair_ov;
        ov.init(states_.size(), static_cast<std::size_t>(blk_nx_) * static_cast<std::size_t>(blk_ny_));
        ov.hard = true;
        ov.pres = 0.0f;
        ov.penalised = false;
        ov.via_cost = saved_via_cost;
        ov.epoch = 1;
        ov.base_total_routed = 0;
        ov.budget_rem = 0;
        ov.starved = false;
        ov.aborted = false;
        ov.inner_denials = 0;
        ov.attempts = 0;
        ov.reroutes = 0;
        ov.locked_rejects = 0;
        ov.many_rejects = 0;
        ov.barred_searches = 0;
        ov.stamps = 0;
        ov.conflict_calls = 0;
        ov.forbid_seq = 0;
        ov.result_box = RepairBox{};
        ov.my_k = 0;
        ov.cancel_at = nullptr;

        std::array<long long, kSpecCountN> before{};
        for (std::size_t i = 0; i < kSpecCountN; ++i) {
            before[i] = wcx.*kSpecCounts[i];
            wcx.*kSpecCounts[i] = 0;
        }
        const SearchRepeats rep0 = wcx.rep;
        const LegalityCounts leg0 = wcx.legality;
        const TargetFailureCounts tf0 = wcx.target_failures;
        const bool prev_spec_record = wcx.spec_record;
        const bool prev_concurrent = wcx.concurrent;
        const bool prev_clipped = wcx.clipped;
        const bool prev_clip_failed = wcx.clip_failed;
        wcx.rep = {};
        wcx.legality = {};
        wcx.target_failures = {};
        wcx.spec_seen.clear();
        wcx.spec_top.clear();
        wcx.spec_record = true;
        wcx.concurrent = false;
        wcx.clipped = false;
        wcx.clip_failed = false;
        wcx.forbid_vias = false;
        wcx.wide_route = false;
        wcx.no_heur = false;
        wcx.heur_cap = 0;
        wcx.no_track_layers = 0;
        wcx.search_weight = 0.0;
        wcx.exp_limit = 0;
        wcx.via_budget = -1;
        wcx.must_join = nullptr;
        wcx.hcache_valid = false;
        wcx.occ_epoch = -1;
        wcx.ov = &ov;

        struct Guard {
            Ctx& cx;
            RepairOverlay& ov;
            const std::array<long long, kSpecCountN>& before;
            const SearchRepeats& rep0;
            const LegalityCounts& leg0;
            const TargetFailureCounts& tf0;
            bool prev_spec_record, prev_concurrent, prev_clipped, prev_clip_failed;
            ~Guard() {
                clear_own_stamp(cx);
                clear_flag(cx, cx.marked_terms, kFlagTerm);
                clear_flag(cx, cx.marked_necks, kFlagNeck);
                clear_flag(cx, cx.marked_goals, kFlagGoal);
                clear_flag(cx, cx.marked_targets, kFlagTarget);
                clear_own_sites(cx);
                cx.marks_net = -1;
                cx.goal_hash = 0;
                cx.forbid_vias = false;
                cx.wide_route = false;
                cx.no_heur = false;
                cx.heur_cap = 0;
                cx.no_track_layers = 0;
                cx.search_weight = 0.0;
                cx.exp_limit = 0;
                cx.via_budget = -1;
                cx.must_join = nullptr;
                for (std::size_t i = 0; i < kSpecCountN; ++i) cx.*kSpecCounts[i] = before[i];
                cx.rep = rep0;
                cx.legality = leg0;
                cx.target_failures = tf0;
                cx.spec_seen.clear();
                cx.spec_top.clear();
                cx.spec_record = prev_spec_record;
                cx.concurrent = prev_concurrent;
                cx.clipped = prev_clipped;
                cx.clip_failed = prev_clip_failed;
                ov_clear(cx, ov);
                cx.ov = nullptr;
                maybe_recycle_scratch(cx);
            }
        } guard{wcx, ov, before, rep0, leg0, tf0, prev_spec_record, prev_concurrent, prev_clipped, prev_clip_failed};

        fn(wcx, out);

        out.stopped = stopped_early_.load(std::memory_order_relaxed);
        out.stamps = ov.stamps;
        out.conflict_calls = ov.conflict_calls;
        out.forbid_seq = ov.forbid_seq;
        for (std::size_t i = 0; i < kSpecCountN; ++i) out.counts[i] = wcx.*kSpecCounts[i];
        out.rep = wcx.rep;
        out.legality = wcx.legality;
        out.target_failures = wcx.target_failures;
        out.seen.swap(wcx.spec_seen);
        out.top.swap(wcx.spec_top);
        return out;
    };

    std::vector<uint8_t> swap_dirty(states_.size(), 1);
    auto mark_dirty_near = [&](std::size_t mark) {
        int dbx[4];
        if (!change_box(main_cx, mark, dbx)) return;
        dbx[0] = std::max(0, dbx[0] - 48);
        dbx[1] = std::max(0, dbx[1] - 48);
        dbx[2] = std::min(nx_ - 1, dbx[2] + 48);
        dbx[3] = std::min(ny_ - 1, dbx[3] + 48);
        for (std::size_t o = 0; o < states_.size(); ++o)
            if (!states_[o].conns.empty() && touches(main_cx, static_cast<int>(o), dbx)) swap_dirty[o] = 1;
    };

    // Generic parallel wave executor + canonical-order commit.
    auto run_waves = [&](const auto& tasks, std::size_t wave_size, long long stage_limit, bool& capped_budget,
                         bool mark_swap_dirty, std::vector<std::pair<int, int>>* deferred_cis, int& stage_saved,
                         auto&& worker_fn) {
        const bool shuffled = opt_.pool_shuffle != 0;
        for (std::size_t base = 0; base < tasks.size() && !capped_budget && !out_of_time(); base += wave_size) {
            if (total_expansions() >= stage_limit) {
                capped_budget = true;
                break;
            }
            const std::size_t len = std::min(wave_size, tasks.size() - base);
            const long long wave_exp0 = total_expansions();
            const long long task_budget = stage_limit - wave_exp0;

            std::vector<ViaTaskResult> results(len);
            auto eval_wave_k = [&](std::size_t ti, std::size_t k) {
                Ctx& wcx = worker_ctx(ti);
                results[k] = eval_via_task(wcx, [&](Ctx& cx, ViaTaskResult& out) {
                    worker_fn(cx, tasks[base + k], task_budget, out);
                });
            };
            if (!shuffled && pool_->multi_domain() && len >= detail::kSpatialMinJobs) {
                auto dec = [&](int u, int& x, int& y) { x = node_x(u), y = node_y(u); };
                detail::run_spatial_wave(
                    *pool_, len, static_cast<double>(nx_), static_cast<double>(ny_),
                    [&](std::size_t k) -> std::pair<double, double> {
                        const auto& tk = tasks[base + k];
                        const int n = tk.net;
                        if (n < 0 || static_cast<std::size_t>(n) >= plans_.size())
                            return {0.5 * static_cast<double>(nx_), 0.5 * static_cast<double>(ny_)};
                        const std::size_t un = static_cast<std::size_t>(n);
                        if constexpr (requires { tk.ci; }) {
                            const auto& conns = states_[un].conns;
                            if (tk.ci >= 0 && static_cast<std::size_t>(tk.ci) < conns.size() &&
                                !conns[static_cast<std::size_t>(tk.ci)].nodes.empty()) {
                                return detail::path_spatial_centroid(conns[static_cast<std::size_t>(tk.ci)].nodes, nx_, ny_, dec);
                            }
                        }
                        return detail::net_spatial_centroid(net_stamped_[un] != 0, net_box_[un], plans_[un].terms, nx_, ny_, dec);
                    },
                    [&](std::size_t k) { return tasks[base + k].est_weight; }, eval_wave_k, [&] { return out_of_time(); });
            } else {
                std::vector<std::size_t> disp(len);
                std::iota(disp.begin(), disp.end(), std::size_t{0});
                std::stable_sort(disp.begin(), disp.end(), [&](std::size_t a, std::size_t b) {
                    return tasks[base + a].est_weight > tasks[base + b].est_weight;
                });
                pool_->run(
                    len, [&](std::size_t ti, std::size_t rk) { eval_wave_k(ti, disp[rk]); }, [&] { return out_of_time(); },
                    WorkerPool::Deal::Spread,
                    shuffled ? opt_.pool_shuffle + 0x9E3779B97F4A7C15ull * static_cast<std::uint64_t>(pool_->tasks_run() + 1)
                             : 0);
            }

            std::vector<uint8_t> wave_mod(states_.size(), 0);
            std::vector<uint8_t> wave_whole_mod(states_.size(), 0);
            std::set<std::pair<int, int>> wave_mod_ci;
            int committed_in_wave = 0;
            long long wave_committed_exp = 0;

            auto defer_conflict = [&](ViaTaskResult& r) {
                for (int idx : r.accepted_attempt_indices) {
                    if (idx >= 0 && static_cast<std::size_t>(idx) < r.via_attempts.size()) {
                        r.via_attempts[static_cast<std::size_t>(idx)].outcome = "wave_conflict";
                        r.via_attempts[static_cast<std::size_t>(idx)].new_vias =
                            r.via_attempts[static_cast<std::size_t>(idx)].old_vias;
                    }
                }
                if (r.net >= 0) {
                    if (mark_swap_dirty) swap_dirty[static_cast<std::size_t>(r.net)] = 1;
                    if (deferred_cis) deferred_cis->emplace_back(r.net, r.ci);
                }
            };

            for (std::size_t k = 0; k < len; ++k) {
                ViaTaskResult& r = results[k];
                if (out_of_time() || r.stopped) break;
                if (total_expansions() >= stage_limit) {
                    capped_budget = true;
                    break;
                }
                if (r.considered && r.net >= 0 && !net_seen[static_cast<std::size_t>(r.net)]) {
                    net_seen[static_cast<std::size_t>(r.net)] = 1;
                    ++considered;
                }
                for (std::size_t i = 0; i < kSpecCountN; ++i) main_cx.*kSpecCounts[i] += r.counts[i];
                main_cx.rep += r.rep;
                main_cx.legality += r.legality;
                main_cx.target_failures += r.target_failures;
                for (const auto& e : r.seen) {
                    detail::SearchKey kx, kc;
                    const uint32_t fg = e.forbid_on ? (repair_forbid_base_ + e.forbid_seq) : 0;
                    key_finish(e.pre, e.net, e.forbid_on, fg, e.forbid_bars, e.win[0], e.win[1], e.win[2], e.win[3], kx, kc);
                    note_seen(main_cx, kx, kc, seen_exact_.find(kx), seen_content_.find(kc), e.found, e.expansions);
                }
                repair_forbid_base_ += r.forbid_seq;
                if (opt_.profile_searches > 0)
                    for (const auto& rec : r.top) keep_top(main_cx.top, rec, static_cast<std::size_t>(opt_.profile_searches));
                stamps_ += r.stamps;
                conflict_calls_ += r.conflict_calls;
                ++committed_in_wave;
                wave_committed_exp += r.counts[0] + r.counts[4];

                if (r.improved && !r.changes.empty()) {
                    bool overlap = false;
                    for (const auto& ch : r.changes) {
                        if (wave_mod[static_cast<std::size_t>(ch.net)]) {
                            overlap = true;
                            break;
                        }
                    }
                    if (!overlap) {
                        const std::size_t mark = undo_.size();
                        for (auto& ch : r.changes) {
                            change_begin(main_cx, ch.net);
                            states_[ch.net] = ch.st;
                            stamp_net(ch.net, +1);
                        }
                        bool ok = clean_since(main_cx, mark);
                        int vias_after = 0;
                        for (const auto& ch : r.changes) {
                            if (states_[ch.net].routed < ch.routed_before || conflicts(ch.net) > 0 ||
                                !keeps_joined_pads(ch.joined_before, joined_pads_clean(nullptr, ch.net))) {
                                ok = false;
                            }
                            vias_after += via_len(ch.net).first;
                        }
                        if (vias_after >= r.vias_before_total) ok = false;
                        if (ok) {
                            if (mark_swap_dirty) mark_dirty_near(mark);
                            undo_.resize(mark);
                            for (const auto& ch : r.changes) {
                                net_conflicts_[static_cast<std::size_t>(ch.net)] = 0;
                                wave_mod[static_cast<std::size_t>(ch.net)] = 1;
                                if (!r.single_stretch_0via) wave_whole_mod[static_cast<std::size_t>(ch.net)] = 1;
                            }
                            if (r.single_stretch_0via) wave_mod_ci.insert({r.net, r.ci});
                            net_improved_flag[static_cast<std::size_t>(r.net)] = 1;
                            vias_removed += r.vias_before_total - vias_after;
                            stage_saved += r.vias_before_total - vias_after;
                        } else {
                            undo_to(main_cx, mark);
                            defer_conflict(r);
                        }
                    } else if (r.single_stretch_0via && r.changes.size() == 1 && r.net >= 0 &&
                               !wave_whole_mod[static_cast<std::size_t>(r.net)] &&
                               !wave_mod_ci.count({r.net, r.ci}) && rejoins_current_tree(r)) {
                        // Same-net 0-via stretch fast-path merge (works for both full connections
                        // and sub-stretches because apply_stretch_nar replaces conns[ci] in place
                        // and appends split parts at the back without shifting other indices).
                        const int cur_v = via_len(r.net).first;
                        const auto cur_joined = joined_pads_clean(nullptr, r.net);
                        const int cur_routed = states_[r.net].routed;
                        const std::size_t mark = undo_.size();
                        change_begin(main_cx, r.net);
                        apply_stretch_nar(states_[r.net], r.ci, r.cut_a, r.cut_b, r.repl_path, r.repl_narrow);
                        stamp_net(r.net, +1);
                        const int new_v = via_len(r.net).first;
                        const bool ok = new_v < cur_v && states_[r.net].routed >= cur_routed &&
                                        clean_since(main_cx, mark) && conflicts(r.net) == 0 &&
                                        keeps_joined_pads(cur_joined, joined_pads_clean(nullptr, r.net));
                        if (ok) {
                            if (mark_swap_dirty) mark_dirty_near(mark);
                            undo_.resize(mark);
                            net_conflicts_[static_cast<std::size_t>(r.net)] = 0;
                            wave_mod_ci.insert({r.net, r.ci});
                            net_improved_flag[static_cast<std::size_t>(r.net)] = 1;
                            vias_removed += cur_v - new_v;
                            stage_saved += cur_v - new_v;
                            for (int idx : r.accepted_attempt_indices) {
                                if (idx >= 0 && static_cast<std::size_t>(idx) < r.via_attempts.size()) {
                                    r.via_attempts[static_cast<std::size_t>(idx)].old_vias = cur_v;
                                    r.via_attempts[static_cast<std::size_t>(idx)].new_vias = new_v;
                                }
                            }
                        } else {
                            undo_to(main_cx, mark);
                            defer_conflict(r);
                        }
                    } else {
                        defer_conflict(r);
                    }
                }

                for (const auto& a : r.via_attempts) {
                    phase_open_.via_attempts.push_back(a);
                    log(std::string("layer-reroute ") + a.net + " mode=" + a.mode + " outcome=" + a.outcome +
                        " vias=" + std::to_string(a.old_vias) + "->" + std::to_string(a.new_vias) +
                        " exp=" + std::to_string(a.expansions) + " coarse=" + std::to_string(a.coarse_expansions) +
                        " searches=" + std::to_string(a.searches));
                }
                if (r.hit_budget || total_expansions() >= stage_limit) {
                    capped_budget = true;
                    break;
                }
            }
            if (committed_in_wave > 0) {
                ++phase_open_.batches;
                phase_open_.batched_nets += committed_in_wave;
                if (len > 1) phase_open_.parallel_expansions += wave_committed_exp;
            }
        }
    };

    // Resolve blockers hit by a penalised via-reducing candidate already stamped in `cx.ov` on
    // net `n` (with `cx.ov->undo` marked at `mark`). Runs completely inside `cx.ov`.
    auto resolve_blockers_ov = [&](Ctx& cx, ViaTaskResult& out, int n, const char* mode,
                                   const std::vector<uint8_t>& joined_n, int vn0, int vn1, std::size_t mark,
                                   long long blk_exp_lim, long long task_budget, long long e0, long long c0, long long s0,
                                   bool restore_on_fail = true) -> bool {
        auto fail_out = [&](const char* why, int vb_rec) -> bool {
            if (restore_on_fail) undo_to(cx, mark);
            record_ov(cx, out, n, mode, why, vb_rec, vb_rec, e0, c0, s0);
            return false;
        };
        const int v_drop = vn0 - vn1;
        int bx[4];
        change_box(cx, mark, bx);
        std::vector<int> blockers;
        for (std::size_t o = 0; o < states_.size(); ++o) {
            const int oi = static_cast<int>(o);
            if (oi == n || state_of(cx, oi).conns.empty()) continue;
            if (touches(cx, oi, bx) && conflicts_in(oi, bx, &cx) > 0) blockers.push_back(oi);
        }
        if (blockers.empty()) {
            if (clean_since(cx, mark) && keeps_joined_pads(joined_n, joined_pads_clean(&cx, n))) {
                cx.ov->undo.resize(mark);
                record_ov(cx, out, n, mode, "accepted", vn0, vn1, e0, c0, s0, /*accepted=*/true);
                return true;
            }
            return fail_out("new_conflict", vn0);
        }
        const std::size_t max_blk = v_drop >= 3 ? 4 : (v_drop >= 2 ? 3 : 2);
        if (blockers.size() > max_blk) return fail_out("too_many_blockers", vn0);

        struct BlkPlan {
            int net = -1;
            bool single_conn = false;
            int bad_ci = -1;
            std::vector<int> comp_a, comp_b;
            std::vector<uint8_t> joined;
            int routed0 = 0;
            int vb0 = 0;
            int rep_v0 = 0;
        };
        std::vector<BlkPlan> bplans;
        bplans.reserve(blockers.size());
        int vias_before = vn0;
        int total_rep_v0 = 0;
        for (int b : blockers) {
            const NetPlan& bp = plans_[b];
            if (!bp.routable || bp.fanout || net_conflicts_[static_cast<std::size_t>(b)] > 0)
                return fail_out("blocker_ineligible", vn0);
            const NetState& bst = state_of(cx, b);
            BlkPlan pl;
            pl.net = b;
            pl.routed0 = bst.routed;
            pl.vb0 = via_len(b, &cx).first;
            std::vector<int> bad_conns;
            for (int bci = 0; bci < static_cast<int>(bst.conns.size()); ++bci) {
                const auto& c = bst.conns[static_cast<std::size_t>(bci)];
                bool hit = false;
                for (std::size_t k = 0; k < c.nodes.size(); ++k) {
                    const int x = node_x(c.nodes[k]), y = node_y(c.nodes[k]);
                    if (x >= bx[0] && x <= bx[2] && y >= bx[1] && y <= bx[3] && vertex_conflict(b, c, k, &cx)) {
                        hit = true;
                        break;
                    }
                }
                if (hit) bad_conns.push_back(bci);
            }
            if (bad_conns.size() == 1 && bst.conns.size() > 1) {
                const std::size_t bsz = bst.conns[static_cast<std::size_t>(bad_conns[0])].nodes.size();
                if (bsz >= 2 && split_stretch_fast(&cx, b, bad_conns[0], 0, bsz - 1, pl.comp_a, pl.comp_b)) {
                    pl.single_conn = true;
                    pl.bad_ci = bad_conns[0];
                    pl.rep_v0 = path_vias(bst.conns[static_cast<std::size_t>(pl.bad_ci)].nodes, layer_stride);
                }
            }
            if (!pl.single_conn) {
                if (bst.conns.size() > kViaSwapMaxBlockerConns) return fail_out("blocker_ineligible", vn0);
                pl.rep_v0 = pl.vb0;
            }
            vias_before += pl.vb0;
            total_rep_v0 += pl.rep_v0;
            bplans.push_back(std::move(pl));
        }

        int rem_rep_budget = (v_drop - 1) + total_rep_v0;
        if (rem_rep_budget < 0) return fail_out("no_via_drop", vn0);
        std::stable_sort(bplans.begin(), bplans.end(), [&](const BlkPlan& a, const BlkPlan& b) {
            if (a.single_conn != b.single_conn) return a.single_conn > b.single_conn;
            if (a.rep_v0 != b.rep_v0) return a.rep_v0 < b.rep_v0;
            return a.net < b.net;
        });

        // Capture each blocker's pre-conflict joined pads directly (clean net topology, no
        // redundant unstamp/re-stamp of `n`!).
        for (auto& pl : bplans) {
            const int b = pl.net;
            pl.joined = joined_pads_clean(&cx, b);
            change_begin(cx, b);
            if (pl.single_conn) {
                NetState& bst = state_mut(cx, b);
                bst.conns.erase(bst.conns.begin() + pl.bad_ci);
                rebuild_junctions(bst);
                ov_stamp_net(cx, b, +1);
            } else {
                state_mut(cx, b).conns.clear();
            }
        }

        bool all_ok = true;
        int vias_after = vn1;
        for (auto& pl : bplans) {
            if (out_of_time() || ov_spent(cx) >= task_budget) {
                if (ov_spent(cx) >= task_budget) out.hit_budget = true;
                all_ok = false;
                break;
            }
            const int b = pl.net;
            const NetPlan& bp = plans_[b];
            bool placed = false;
            if (pl.single_conn) {
                const int kept_vias = pl.vb0 - pl.rep_v0;
                ov_stamp_net(cx, b, -1);
                mark_net_terms(cx, b);
                for (const auto& c : state_of(cx, b).conns) mark_own_vias(cx, b, c.nodes);
                uint32_t ma = 0, mb = 0;
                for (int u : pl.comp_a) ma |= 1u << node_l(u);
                for (int u : pl.comp_b) mb |= 1u << node_l(u);
                const uint32_t cm = (ma & mb) & ~foreign_pour_mask(b);
                std::vector<int> bpath;
                bool bcap = false;
                bool bfound = false;
                if (cm != 0) {
                    std::vector<int> sl, dl;
                    for (int u : pl.comp_a)
                        if (cm & (1u << node_l(u))) sl.push_back(u);
                    for (int u : pl.comp_b)
                        if (cm & (1u << node_l(u))) dl.push_back(u);
                    cx.heur_cap = 3500;
                    bfound = search_between(cx, b, sl, dl, true, cm, 1.0, kViaReduceWeight, blk_exp_lim, bpath, bcap);
                    if (bfound && path_vias(bpath, layer_stride) > 0) bfound = false;
                    if (!bfound && bcap && nl_ == 2 && cm == 3u && !out_of_time() && ov_spent(cx) < task_budget) {
                        for (uint32_t lm : {1u, 2u}) {
                            if (bfound || ov_spent(cx) >= task_budget) break;
                            std::vector<int> s1, d1;
                            for (int u : pl.comp_a)
                                if (lm & (1u << node_l(u))) s1.push_back(u);
                            for (int u : pl.comp_b)
                                if (lm & (1u << node_l(u))) d1.push_back(u);
                            bool c2 = false;
                            cx.heur_cap = 3500;
                            if (!s1.empty() && !d1.empty() &&
                                search_between(cx, b, s1, d1, true, lm, 1.0, kViaReduceWeight, blk_exp_lim, bpath, c2) &&
                                path_vias(bpath, layer_stride) == 0)
                                bfound = true;
                        }
                    }
                }
                if (!bfound && rem_rep_budget > 0 && !out_of_time() && ov_spent(cx) < task_budget) {
                    cx.heur_cap = 3500;
                    bfound = search_between(cx, b, pl.comp_a, pl.comp_b, false, 0u, 3.0, kViaReduceWeight, blk_exp_lim, bpath,
                                            bcap);
                    if (bfound && path_vias(bpath, layer_stride) > rem_rep_budget) bfound = false;
                }
                if (bfound) {
                    const int v_used = path_vias(bpath, layer_stride);
                    std::vector<uint8_t> bnar = make_narrow(cx, bp, bpath);
                    clear_flag(cx, cx.marked_terms, kFlagTerm);
                    clear_flag(cx, cx.marked_necks, kFlagNeck);
                    clear_own_sites(cx);
                    NetState& bst = state_mut(cx, b);
                    bst.conns.push_back({std::move(bpath), std::move(bnar)});
                    rebuild_junctions(bst);
                    ov_stamp_net(cx, b, +1);
                    if (conflicts_of(cx, b) == 0 && keeps_joined_pads(pl.joined, joined_pads_clean(&cx, b))) {
                        placed = true;
                        rem_rep_budget -= v_used;
                        vias_after += kept_vias + v_used;
                    } else {
                        ov_stamp_net(cx, b, -1);
                        state_mut(cx, b).conns.clear();
                    }
                } else {
                    clear_flag(cx, cx.marked_terms, kFlagTerm);
                    clear_flag(cx, cx.marked_necks, kFlagNeck);
                    clear_own_sites(cx);
                    state_mut(cx, b).conns.clear();
                }
            } else {
                std::vector<int> jpads;
                for (std::size_t pk = 0; pk < pl.joined.size(); ++pk)
                    if (pl.joined[pk] && !bp.terms[pk].empty()) jpads.push_back(static_cast<int>(pk));
                const bool direct_two = (pl.routed0 == 1 && jpads.size() == 2 && bp.group.empty());
                if (direct_two) {
                    const auto& ta = bp.terms[static_cast<std::size_t>(jpads[0])];
                    const auto& tb = bp.terms[static_cast<std::size_t>(jpads[1])];
                    uint32_t ma = 0, mb = 0;
                    for (int u : ta) ma |= 1u << node_l(u);
                    for (int u : tb) mb |= 1u << node_l(u);
                    const uint32_t cm = (ma & mb) & ~foreign_pour_mask(b);
                    mark_net_terms(cx, b);
                    std::vector<int> bpath;
                    bool bcap = false;
                    bool bfound = false;
                    if (cm != 0) {
                        std::vector<int> sl, dl;
                        for (int u : ta)
                            if (cm & (1u << node_l(u))) sl.push_back(u);
                        for (int u : tb)
                            if (cm & (1u << node_l(u))) dl.push_back(u);
                        cx.heur_cap = 3500;
                        bfound = search_between(cx, b, sl, dl, true, cm, 1.0, kViaReduceWeight, blk_exp_lim, bpath, bcap);
                        if (bfound && path_vias(bpath, layer_stride) > 0) bfound = false;
                        if (!bfound && bcap && nl_ == 2 && cm == 3u && !out_of_time() && ov_spent(cx) < task_budget) {
                            for (uint32_t lm : {1u, 2u}) {
                                if (bfound || ov_spent(cx) >= task_budget) break;
                                std::vector<int> s1, d1;
                                for (int u : ta)
                                    if (lm & (1u << node_l(u))) s1.push_back(u);
                                for (int u : tb)
                                    if (lm & (1u << node_l(u))) d1.push_back(u);
                                bool c2 = false;
                                cx.heur_cap = 3500;
                                if (!s1.empty() && !d1.empty() &&
                                    search_between(cx, b, s1, d1, true, lm, 1.0, kViaReduceWeight, blk_exp_lim, bpath, c2) &&
                                    path_vias(bpath, layer_stride) == 0)
                                    bfound = true;
                            }
                        }
                    }
                    if (!bfound && rem_rep_budget > 0 && !out_of_time() && ov_spent(cx) < task_budget) {
                        cx.heur_cap = 3500;
                        bfound = search_between(cx, b, ta, tb, false, 0u, 3.0, kViaReduceWeight, blk_exp_lim, bpath, bcap);
                        if (bfound && path_vias(bpath, layer_stride) > rem_rep_budget) bfound = false;
                    }
                    if (bfound) {
                        const int v_used = path_vias(bpath, layer_stride);
                        std::vector<uint8_t> bnar = make_narrow(cx, bp, bpath);
                        clear_flag(cx, cx.marked_terms, kFlagTerm);
                        clear_flag(cx, cx.marked_necks, kFlagNeck);
                        clear_own_sites(cx);
                        NetState& bst = state_mut(cx, b);
                        bst.conns = {{std::move(bpath), std::move(bnar)}};
                        bst.routed = 1;
                        rebuild_junctions(bst);
                        ov_stamp_net(cx, b, +1);
                        if (conflicts_of(cx, b) == 0 && keeps_joined_pads(pl.joined, joined_pads_clean(&cx, b))) {
                            placed = true;
                            rem_rep_budget -= v_used;
                            vias_after += v_used;
                        } else {
                            ov_stamp_net(cx, b, -1);
                            state_mut(cx, b).conns.clear();
                        }
                    } else {
                        clear_flag(cx, cx.marked_terms, kFlagTerm);
                        clear_flag(cx, cx.marked_necks, kFlagNeck);
                        clear_own_sites(cx);
                        state_mut(cx, b).conns.clear();
                    }
                } else {
                    if (pl.vb0 == 0 || rem_rep_budget == 0 || through_hole_only(b)) {
                        cx.forbid_vias = true;
                        cx.wide_route = true;
                        cx.no_track_layers = foreign_pour_mask(b);
                        cx.heur_cap = 2000;
                        cx.search_weight = kViaReduceWeight;
                        cx.exp_limit = blk_exp_lim;
                        cx.via_budget = 0;
                        cx.must_join = &pl.joined;
                        cx.hcache_valid = false;
                        route_net(cx, b);
                        reset_worker_search(cx);
                        if (state_of(cx, b).routed >= pl.routed0 && via_len(b, &cx).first == 0) {
                            ov_stamp_net(cx, b, +1);
                            if (conflicts_of(cx, b) == 0 && keeps_joined_pads(pl.joined, joined_pads_clean(&cx, b))) {
                                placed = true;
                            } else {
                                ov_stamp_net(cx, b, -1);
                                state_mut(cx, b).conns.clear();
                            }
                        } else {
                            state_mut(cx, b).conns.clear();
                        }
                    }
                    if (!placed && rem_rep_budget > 0 && !out_of_time() && ov_spent(cx) < task_budget) {
                        cx.ov->via_cost = saved_via_cost * 3.0;
                        cx.forbid_vias = false;
                        cx.wide_route = true;
                        cx.heur_cap = 2000;
                        cx.search_weight = kViaReduceWeight;
                        cx.exp_limit = blk_exp_lim;
                        cx.via_budget = rem_rep_budget;
                        cx.must_join = &pl.joined;
                        cx.hcache_valid = false;
                        route_net(cx, b);
                        reset_worker_search(cx);
                        const int vb1 = via_len(b, &cx).first;
                        if (state_of(cx, b).routed >= pl.routed0 && vb1 <= rem_rep_budget) {
                            ov_stamp_net(cx, b, +1);
                            if (conflicts_of(cx, b) == 0 && keeps_joined_pads(pl.joined, joined_pads_clean(&cx, b))) {
                                placed = true;
                                rem_rep_budget -= vb1;
                                vias_after += vb1;
                            } else {
                                ov_stamp_net(cx, b, -1);
                                state_mut(cx, b).conns.clear();
                            }
                        } else {
                            state_mut(cx, b).conns.clear();
                        }
                    }
                }
            }
            if (!placed) {
                all_ok = false;
                break;
            }
        }

        if (all_ok && vias_after < vias_before && clean_since(cx, mark) &&
            keeps_joined_pads(joined_n, joined_pads_clean(&cx, n))) {
            cx.ov->undo.resize(mark);
            record_ov(cx, out, n, mode, "accepted", vias_before, vias_after, e0, c0, s0, /*accepted=*/true);
            return true;
        }
        return fail_out("blocker_failed", vias_before);
    };

    auto finalize_ov_changes = [&](const Ctx& cx, ViaTaskResult& out) {
        out.changes.clear();
        out.vias_before_total = 0;
        out.vias_after_total = 0;
        for (const auto& e : cx.ov->nets) {
            if (e.st == states_[static_cast<std::size_t>(e.net)]) continue;
            ViaTaskResult::NetChange ch;
            ch.net = e.net;
            ch.st = e.st;
            ch.joined_before = joined_pads_clean(nullptr, e.net);
            ch.vias_before = via_len(e.net).first;
            ch.routed_before = states_[static_cast<std::size_t>(e.net)].routed;
            out.vias_before_total += ch.vias_before;
            out.vias_after_total += via_len(e.net, &cx).first;
            out.changes.push_back(std::move(ch));
        }
        std::sort(out.changes.begin(), out.changes.end(),
                  [](const ViaTaskResult::NetChange& a, const ViaTaskResult::NetChange& b) { return a.net < b.net; });
        out.improved = !out.changes.empty() && out.vias_after_total < out.vias_before_total;
    };

    // Single-net stage runner (Tiers 1, 1b, 3): stretch-granularity parallel waves using
    // zero-overlay mark_own_stamp during searches + RepairOverlay verification only on hits.
    auto run_single_net_stage = [&](const std::vector<int>& net_order, long long conn_lim, long long elev_lim,
                                    bool try_whole_th, long long stage_limit, int max_passes) {
        bool capped_budget = false;
        struct StretchTask {
            int net = -1;
            int ci = -1;
            std::size_t cut_a = 0, cut_b = 0;
            int v_st = 0;
            int est_weight = 0;
        };
        auto run_stretch_tasks = [&](const std::vector<StretchTask>& tasks,
                                     std::vector<std::pair<int, int>>* deferred_out, int& pass_saved) {
            if (tasks.empty()) return;
            run_waves(tasks, kSingleWave, stage_limit, capped_budget, /*mark_swap_dirty=*/false, deferred_out, pass_saved,
                      [&](Ctx& cx, const StretchTask& tk, long long task_budget, ViaTaskResult& out) {
                          const int n = tk.net;
                          const int ci = tk.ci;
                          const std::size_t cut_a = tk.cut_a, cut_b = tk.cut_b;
                          const int v_st = tk.v_st;
                          out.net = n;
                          out.ci = ci;
                          out.cut_a = cut_a;
                          out.cut_b = cut_b;
                          const NetPlan& plan = plans_[n];
                          std::vector<int> comp_a, comp_b;
                          if (!split_stretch_fast(nullptr, n, ci, cut_a, cut_b, comp_a, comp_b)) return;
                          out.considered = true;

                          uint32_t mask_a = 0, mask_b = 0;
                          if (nl_ <= 32) {
                              for (int u : comp_a) mask_a |= 1u << node_l(u);
                              for (int u : comp_b) mask_b |= 1u << node_l(u);
                          }
                          const uint32_t common = (mask_a & mask_b) & ~foreign_pour_mask(n);
                          const bool can_0via = common != 0 && nl_ <= 32;
                          const bool can_elev = elev_lim > 0 && v_st >= 2 && nl_ <= 32;
                          if (!can_0via && !can_elev) return;

                          const NetState& orig_n = states_[n];
                          const int before = via_len(n).first;
                          const int saved_routed = orig_n.routed;

                          // Subtract `n`'s own occupancy with zero-allocation bit flags during search!
                          mark_own_stamp(cx, n, orig_n);
                          mark_net_terms(cx, n);
                          for (int k = 0; k < static_cast<int>(orig_n.conns.size()); ++k) {
                              if (k != ci) {
                                  mark_own_vias(cx, n, orig_n.conns[static_cast<std::size_t>(k)].nodes);
                              } else {
                                  const auto& nds = orig_n.conns[static_cast<std::size_t>(ci)].nodes;
                                  if (cut_a > 0) {
                                      std::vector<int> pre(nds.begin(), nds.begin() + static_cast<std::ptrdiff_t>(cut_a + 1));
                                      mark_own_vias(cx, n, pre);
                                  }
                                  if (cut_b + 1 < nds.size()) {
                                      std::vector<int> suf(nds.begin() + static_cast<std::ptrdiff_t>(cut_b), nds.end());
                                      mark_own_vias(cx, n, suf);
                                  }
                              }
                          }

                          const std::vector<int>& small_c = comp_a.size() <= comp_b.size() ? comp_a : comp_b;
                          const std::vector<int>& large_c = comp_a.size() <= comp_b.size() ? comp_b : comp_a;
                          const uint32_t mask_s = comp_a.size() <= comp_b.size() ? mask_a : mask_b;
                          const uint32_t mask_l = comp_a.size() <= comp_b.size() ? mask_b : mask_a;

                          std::vector<int> path;
                          bool found = false;
                          const char* mode_used = "conn_0via";
                          long long e0 = cx.expansions + cx.coarse_expansions;
                          long long c0 = cx.coarse_expansions;
                          long long s0 = cx.searches;
                          if (can_0via) {
                              std::vector<int> src_l, dst_l;
                              for (int u : small_c)
                                  if (common & (1u << node_l(u))) src_l.push_back(u);
                              for (int u : large_c)
                                  if (common & (1u << node_l(u))) dst_l.push_back(u);
                              if (!src_l.empty() && !dst_l.empty()) {
                                  bool capped = false;
                                  found = search_between(cx, n, src_l, dst_l, true, common, 1.0, kViaReduceWeight, conn_lim,
                                                         path, capped);
                                  if (!found || path_vias(path, layer_stride) >= v_st) {
                                      const int nv = found ? before - v_st + path_vias(path, layer_stride) : before;
                                      record_ov(cx, out, n, "conn_0via", !found ? (capped ? "cap_hit" : "no_path") : "no_via_drop",
                                                before, nv, e0, c0, s0);
                                      found = false;
                                  }
                              }
                          }

                          if (!found && can_elev && !out_of_time()) {
                              if (ov_spent(cx) >= task_budget) {
                                  out.hit_budget = true;
                              } else {
                                  mode_used = "conn_elev";
                                  e0 = cx.expansions + cx.coarse_expansions;
                                  c0 = cx.coarse_expansions;
                                  s0 = cx.searches;
                                  std::vector<int> try_layers;
                                  for (int l1 = 0; l1 < nl_; ++l1) {
                                      if ((mask_s & (1u << l1)) && (mask_l & ~(1u << l1))) try_layers.push_back(l1);
                                  }
                                  if (try_layers.size() > 2) try_layers = {try_layers.front(), try_layers.back()};
                                  std::vector<int> best_path;
                                  int best_v = v_st;
                                  bool any_cap = false;
                                  for (int l1 : try_layers) {
                                      if (ov_spent(cx) >= task_budget) {
                                          out.hit_budget = true;
                                          break;
                                      }
                                      std::vector<int> src_1, dst_1;
                                      for (int u : small_c)
                                          if (node_l(u) == l1) src_1.push_back(u);
                                      for (int u : large_c)
                                          if (node_l(u) != l1) dst_1.push_back(u);
                                      std::vector<int> cand;
                                      bool capped = false;
                                      if (search_between(cx, n, src_1, dst_1, false, 0u, kViaDisjointMult, kViaReduceWeight,
                                                         elev_lim, cand, capped)) {
                                          const int vc = path_vias(cand, layer_stride);
                                          if (vc < best_v) {
                                              best_v = vc;
                                              best_path = std::move(cand);
                                              if (best_v == 1) break;
                                          }
                                      } else if (capped) {
                                          any_cap = true;
                                      }
                                  }
                                  if (best_v >= v_st && v_st >= 4 && !out.hit_budget && !out_of_time() &&
                                      ov_spent(cx) < task_budget) {
                                      std::vector<int> cand;
                                      bool capped = false;
                                      if (search_between(cx, n, small_c, large_c, false, 0u, kViaMultiMult, kViaReduceWeight,
                                                         elev_lim, cand, capped)) {
                                          const int vc = path_vias(cand, layer_stride);
                                          if (vc < best_v) {
                                              best_v = vc;
                                              best_path = std::move(cand);
                                          }
                                      } else if (capped) {
                                          any_cap = true;
                                      }
                                  }
                                  if (best_v < v_st && !best_path.empty()) {
                                      path = std::move(best_path);
                                      found = true;
                                  } else {
                                      record_ov(cx, out, n, "conn_elev", any_cap ? "cap_hit" : "no_via_drop", before, before, e0,
                                                c0, s0);
                                  }
                              }
                          }

                          if (!found) {
                              clear_own_stamp(cx);
                              return;
                          }

                          // Compute narrow flags BEFORE clearing kFlagNeck!
                          std::vector<uint8_t> nar = make_narrow(cx, plan, path);
                          const int new_path_vias = path_vias(path, layer_stride);
                          clear_own_stamp(cx);
                          clear_flag(cx, cx.marked_terms, kFlagTerm);
                          clear_flag(cx, cx.marked_necks, kFlagNeck);
                          clear_own_sites(cx);

                          // Only stamp into RepairOverlay for the ~7-15% of searches that found a path!
                          const auto joined = joined_pads_clean(nullptr, n);
                          const std::size_t mark = cx.ov->undo.size();
                          change_begin(cx, n);
                          NetState& st_n = state_mut(cx, n);
                          apply_stretch_nar(st_n, ci, cut_a, cut_b, path, nar);
                          ov_stamp_net(cx, n, +1);
                          const int after = via_len(n, &cx).first;
                          if (st_n.routed < saved_routed || after >= before || !ov_clean_no_new_conflicts(cx, mark) ||
                              conflicts_of(cx, n) > 0 || !keeps_joined_pads(joined, joined_pads_clean(&cx, n))) {
                              const char* why = st_n.routed < saved_routed                          ? "lost_connections"
                                                : after >= before                                   ? "no_via_drop"
                                                : !keeps_joined_pads(joined, joined_pads_clean(&cx, n)) ? "lost_pad"
                                                                                                    : "new_conflict";
                              record_ov(cx, out, n, mode_used, why, before, after, e0, c0, s0);
                              return;
                          }
                          record_ov(cx, out, n, mode_used, "accepted", before, after, e0, c0, s0, /*accepted=*/true);
                          if (new_path_vias == 0) {
                              out.single_stretch_0via = true;
                              out.repl_path = std::move(path);
                              out.repl_narrow = std::move(nar);
                          }
                          finalize_ov_changes(cx, out);
                      });
        };

        for (int pass = 0; pass < max_passes && !capped_budget && !out_of_time(); ++pass) {
            int pass_saved = 0;
            std::vector<StretchTask> tasks;
            std::vector<StretchRef> srefs;
            for (int n : net_order) {
                const NetPlan& plan = plans_[n];
                if (!plan.routable || plan.fanout || plan.via < 0) continue;
                const NetState& st = states_[n];
                if (st.conns.empty() || conflicts(n) > 0 || via_len(n).first == 0) continue;
                srefs.clear();
                collect_net_stretches(n, srefs);
                for (const auto& sr : srefs) {
                    const int wt = sr.v_st * 1000 + static_cast<int>(sr.cut_b - sr.cut_a) + (elev_lim > 0 && sr.v_st >= 2 ? 5000 : 0);
                    tasks.push_back({n, sr.ci, sr.cut_a, sr.cut_b, sr.v_st, wt});
                }
            }
            std::vector<std::pair<int, int>> deferred_cis;
            run_stretch_tasks(tasks, &deferred_cis, pass_saved);
            if (!deferred_cis.empty() && !capped_budget && !out_of_time() && total_expansions() < stage_limit) {
                // Targeted follow-up wave ONLY for the specific (net, ci) stretches that collided.
                std::set<std::pair<int, int>> uniq_ci(deferred_cis.begin(), deferred_cis.end());
                std::vector<StretchTask> retry_tasks;
                std::vector<int> retry_nets;
                for (const auto& [dn, dci] : deferred_cis)
                    if (retry_nets.empty() || std::find(retry_nets.begin(), retry_nets.end(), dn) == retry_nets.end())
                        retry_nets.push_back(dn);
                for (int n : retry_nets) {
                    if (states_[n].conns.empty() || conflicts(n) > 0 || via_len(n).first == 0) continue;
                    srefs.clear();
                    collect_net_stretches(n, srefs);
                    for (const auto& sr : srefs) {
                        if (!uniq_ci.count({n, sr.ci})) continue;
                        const int wt = sr.v_st * 1000 + static_cast<int>(sr.cut_b - sr.cut_a) +
                                       (elev_lim > 0 && sr.v_st >= 2 ? 5000 : 0);
                        retry_tasks.push_back({n, sr.ci, sr.cut_a, sr.cut_b, sr.v_st, wt});
                    }
                }
                run_stretch_tasks(retry_tasks, nullptr, pass_saved);
            }

            if (try_whole_th && pass == 0 && !capped_budget && !out_of_time() && total_expansions() < stage_limit) {
                struct WholeTask {
                    int net = -1;
                    int est_weight = 0;
                };
                std::vector<WholeTask> wtasks;
                for (int n : net_order) {
                    const NetPlan& plan = plans_[n];
                    if (!plan.routable || plan.fanout || plan.via < 0) continue;
                    const NetState& st = states_[n];
                    if (st.conns.size() < 2 || st.conns.size() > kWholeNetMaxConns || conflicts(n) > 0) continue;
                    const int v_now = via_len(n).first;
                    if (v_now == 0 || !through_hole_only(n)) continue;
                    wtasks.push_back({n, v_now * 1000 + static_cast<int>(st.conns.size()) * 100});
                }
                if (!wtasks.empty()) {
                    run_waves(wtasks, kSingleWave, stage_limit, capped_budget, /*mark_swap_dirty=*/false, nullptr, pass_saved,
                              [&](Ctx& cx, const WholeTask& tk, long long task_budget, ViaTaskResult& out) {
                                  const int n = tk.net;
                                  out.net = n;
                                  out.considered = true;
                                  const NetPlan& plan = plans_[n];
                                  const auto joined = joined_pads_clean(nullptr, n);
                                  const int cur_v = via_len(n).first;
                                  const int saved_routed = states_[n].routed;
                                  auto try_whole = [&](int root_pad) -> bool {
                                      if (ov_spent(cx) >= task_budget) {
                                          out.hit_budget = true;
                                          return false;
                                      }
                                      const long long e0 = cx.expansions + cx.coarse_expansions;
                                      const long long c0 = cx.coarse_expansions;
                                      const long long s0 = cx.searches;
                                      const std::size_t mark = cx.ov->undo.size();
                                      change_begin(cx, n);
                                      cx.ov->via_cost = saved_via_cost;
                                      cx.forbid_vias = true;
                                      cx.wide_route = true;
                                      cx.no_track_layers = foreign_pour_mask(n);
                                      cx.search_weight = kViaReduceWeight;
                                      cx.exp_limit = kViaConnExpLimit;
                                      cx.heur_cap = 0;
                                      cx.via_budget = 0;
                                      cx.must_join = &joined;
                                      cx.hcache_valid = false;
                                      if (root_pad >= 0 && static_cast<std::size_t>(root_pad) < plan.terms.size()) {
                                          std::vector<uint8_t> seed_pads(plan.terms.size(), 0);
                                          seed_pads[static_cast<std::size_t>(root_pad)] = 1;
                                          route_net_from(cx, n, {}, seed_pads);
                                      } else {
                                          route_net(cx, n);
                                      }
                                      reset_worker_search(cx);
                                      ov_stamp_net(cx, n, +1);
                                      const int v1 = via_len(n, &cx).first;
                                      const NetState& st_n = state_of(cx, n);
                                      if (st_n.routed < saved_routed || v1 >= cur_v || !ov_clean_no_new_conflicts(cx, mark) ||
                                          conflicts_of(cx, n) > 0 || !keeps_joined_pads(joined, joined_pads_clean(&cx, n))) {
                                          const char* why = st_n.routed < saved_routed                          ? "lost_connections"
                                                            : v1 >= cur_v                                       ? "no_via_drop"
                                                            : !keeps_joined_pads(joined, joined_pads_clean(&cx, n)) ? "lost_pad"
                                                                                                                : "new_conflict";
                                          record_ov(cx, out, n, "whole_0via", why, cur_v, v1, e0, c0, s0);
                                          undo_to(cx, mark);
                                          return false;
                                      }
                                      record_ov(cx, out, n, "whole_0via", "accepted", cur_v, v1, e0, c0, s0, /*accepted=*/true);
                                      finalize_ov_changes(cx, out);
                                      return true;
                                  };
                                  bool ok = try_whole(-1);
                                  if (!ok && !out.hit_budget) {
                                      int tried = 0;
                                      bool skipped_first = false;
                                      for (std::size_t pk = 0; pk < plan.terms.size() && !ok && !out.hit_budget && tried < 2; ++pk) {
                                          if (plan.terms[pk].empty()) continue;
                                          if (!skipped_first) {
                                              skipped_first = true;
                                              continue;
                                          }
                                          ++tried;
                                          ok = try_whole(static_cast<int>(pk));
                                      }
                                  }
                              });
                }
            }
            if (pass_saved == 0) break;
        }
    };

    // Multi-net via-swap runner (Tier 2 and Tier 3b): parallel waves for swap_pair, swap_tail,
    // swap_0via / swap_1via, and swap_whole, using mark_own_stamp on initial candidate search so
    // the ~70-90% non-improving searches pay zero overlay stamping cost.
    auto run_swap_stage = [&](long long swap_lim, long long blk_lim, bool do_full_0via, bool allow_1via, int max_passes) {
        std::fill(swap_dirty.begin(), swap_dirty.end(), uint8_t{1});
        for (int spass = 0; spass < max_passes && !hit_budget && !out_of_time() && nl_ <= 32; ++spass) {
            std::vector<int> cands;
            for (int n : order) {
                if (!swap_dirty[static_cast<std::size_t>(n)]) continue;
                const NetPlan& plan = plans_[n];
                if (!plan.routable || plan.fanout || plan.via < 0) continue;
                if (states_[n].conns.empty() || conflicts(n) > 0) continue;
                if (via_len(n).first > 0) cands.push_back(n);
            }
            if (cands.empty()) break;
            for (int n : cands) swap_dirty[static_cast<std::size_t>(n)] = 0;
            std::stable_sort(cands.begin(), cands.end(), [&](int a, int b) {
                const int ta = through_hole_only(a) ? 0 : 1, tb = through_hole_only(b) ? 0 : 1;
                if (ta != tb) return ta < tb;
                const auto [va, la] = via_len(a);
                const auto [vb, lb] = via_len(b);
                if (va != vb) return va < vb;
                if (std::abs(la - lb) > 1e-6) return la < lb;
                return a < b;
            });
            int swap_saved = 0;

            // Sub-pass 1: local return-pair push-aside (`swap_pair`).
            {
                struct PairTask {
                    int net = -1;
                    int ci = -1;
                    std::size_t i = 0, j = 0;
                    int est_weight = 0;
                };
                std::vector<PairTask> ptasks;
                for (int n : cands) {
                    if (states_[n].conns.empty() || conflicts(n) > 0 || via_len(n).first < 2) continue;
                    std::vector<std::array<int, 3>> seen_pairs;
                    const int max_p = via_len(n).first;
                    for (int it = 0; it < max_p; ++it) {
                        int ci = 0;
                        std::size_t i = 0, j = 0;
                        if (!next_return_pair(n, seen_pairs, ci, i, j)) break;
                        const Conn& src = states_[n].conns[static_cast<std::size_t>(ci)];
                        if (src.narrow.size() != src.nodes.size() || j + 1 >= src.nodes.size()) break;
                        const int entry = src.nodes[i];
                        const int exit_n = src.nodes[j + 1];
                        const int layer_a = node_l(entry);
                        seen_pairs.push_back({ci, entry, exit_n});
                        if (foreign_pour_mask(n) & (1u << layer_a)) continue;
                        ptasks.push_back({n, ci, i, j, static_cast<int>(j - i) + 100});
                    }
                }
                if (!ptasks.empty()) {
                    run_waves(ptasks, kSwapWave, limit_exp, hit_budget, /*mark_swap_dirty=*/true, nullptr, swap_saved,
                              [&](Ctx& cx, const PairTask& tk, long long task_budget, ViaTaskResult& out) {
                                  const int n = tk.net;
                                  const int ci = tk.ci;
                                  const std::size_t i = tk.i, j = tk.j;
                                  out.net = n;
                                  out.ci = ci;
                                  out.considered = true;
                                  const NetPlan& plan = plans_[n];
                                  const NetState& orig_n = states_[n];
                                  if (static_cast<std::size_t>(ci) >= orig_n.conns.size()) return;
                                  const Conn& held = orig_n.conns[static_cast<std::size_t>(ci)];
                                  if (held.narrow.size() != held.nodes.size() || j + 1 >= held.nodes.size()) return;
                                  const int entry = held.nodes[i];
                                  const int exit_n = held.nodes[j + 1];
                                  const int layer_a = node_l(entry);
                                  const long long e0 = cx.expansions + cx.coarse_expansions;
                                  const long long c0 = cx.coarse_expansions;
                                  const long long s0 = cx.searches;
                                  const int saved_routed_n = orig_n.routed;
                                  const int vn0 = via_len(n).first;

                                  mark_own_stamp(cx, n, orig_n);
                                  mark_net_terms(cx, n);
                                  int x0 = nx_, y0 = ny_, x1 = -1, y1 = -1;
                                  for (std::size_t k = i; k <= j + 1; ++k) {
                                      const int x = node_x(held.nodes[k]), y = node_y(held.nodes[k]);
                                      x0 = std::min(x0, x);
                                      y0 = std::min(y0, y);
                                      x1 = std::max(x1, x);
                                      y1 = std::max(y1, y);
                                  }
                                  const int span = std::max(x1 - x0, y1 - y0);
                                  const int mg = std::clamp(span / 2 + 48, 48, 160);
                                  const int rx0 = std::max(0, x0 - mg), ry0 = std::max(0, y0 - mg);
                                  const int rx1 = std::min(nx_ - 1, x1 + mg), ry1 = std::min(ny_ - 1, y1 + mg);
                                  clear_flag(cx, cx.marked_goals, kFlagGoal);
                                  set_flag(cx, cx.marked_goals, exit_n, kFlagGoal);
                                  cx.goal_hash = detail::set_term(0x676f616c, static_cast<uint64_t>(exit_n));
                                  cx.ov->hard = false;
                                  cx.ov->pres = kViaSwapPres;
                                  cx.ov->penalised = true;
                                  cx.forbid_vias = true;
                                  cx.no_heur = true;
                                  cx.no_track_layers = 0;
                                  for (int l = 0; l < nl_; ++l)
                                      if (l != layer_a) cx.no_track_layers |= 1u << l;
                                  cx.search_weight = kViaSwapWeight;
                                  cx.exp_limit = swap_lim;
                                  cx.hcache_valid = false;
                                  Box tbox;
                                  tbox.add(Vec2{static_cast<double>(node_x(entry)), static_cast<double>(node_y(entry))});
                                  tbox.add(Vec2{static_cast<double>(node_x(exit_n)), static_cast<double>(node_y(exit_n))});
                                  std::vector<int> cand_path;
                                  const bool found = search(cx, n, std::vector<int>{entry}, tbox, rx0, ry0, rx1, ry1, cand_path);
                                  const bool capped = !found && cx.limit_hit;
                                  reset_worker_search(cx);

                                  bool one_layer = cand_path.size() >= 2 && cand_path.front() == entry && cand_path.back() == exit_n;
                                  if (one_layer) {
                                      for (int nd : cand_path)
                                          if (node_l(nd) != layer_a) one_layer = false;
                                  }
                                  if (!found || !one_layer) {
                                      clear_own_stamp(cx);
                                      record_ov(cx, out, n, "swap_pair", capped ? "cap_hit" : "no_path", vn0, vn0, e0, c0, s0);
                                      return;
                                  }
                                  std::vector<uint8_t> narrow = make_narrow(cx, plan, cand_path);
                                  clear_own_stamp(cx);
                                  clear_flag(cx, cx.marked_terms, kFlagTerm);
                                  clear_flag(cx, cx.marked_necks, kFlagNeck);
                                  clear_own_sites(cx);
                                  Conn merged;
                                  merged.nodes.insert(merged.nodes.end(), held.nodes.begin(),
                                                      held.nodes.begin() + static_cast<std::ptrdiff_t>(i));
                                  merged.narrow.insert(merged.narrow.end(), held.narrow.begin(),
                                                       held.narrow.begin() + static_cast<std::ptrdiff_t>(i));
                                  merged.nodes.insert(merged.nodes.end(), cand_path.begin(), cand_path.end());
                                  merged.narrow.insert(merged.narrow.end(), narrow.begin(), narrow.end());
                                  merged.nodes.insert(merged.nodes.end(),
                                                      held.nodes.begin() + static_cast<std::ptrdiff_t>(j + 2), held.nodes.end());
                                  merged.narrow.insert(merged.narrow.end(),
                                                       held.narrow.begin() + static_cast<std::ptrdiff_t>(j + 2),
                                                       held.narrow.end());
                                  const auto joined_n = joined_pads_clean(nullptr, n);
                                  const std::size_t mark = cx.ov->undo.size();
                                  change_begin(cx, n);
                                  NetState& st_n = state_mut(cx, n);
                                  st_n.conns[static_cast<std::size_t>(ci)] = std::move(merged);
                                  rebuild_junctions(st_n);
                                  ov_stamp_net(cx, n, +1);
                                  const int vn1 = via_len(n, &cx).first;
                                  if (vn1 >= vn0 || st_n.routed < saved_routed_n) {
                                      record_ov(cx, out, n, "swap_pair", "no_via_drop", vn0, vn1, e0, c0, s0);
                                      return;
                                  }
                                  if (resolve_blockers_ov(cx, out, n, "swap_pair", joined_n, vn0, vn1, mark, blk_lim,
                                                          task_budget, e0, c0, s0, /*restore_on_fail=*/false)) {
                                      finalize_ov_changes(cx, out);
                                  }
                              });
                }
            }

            // Sub-pass 1b: local pad-tail single-via push-aside (`swap_tail`).
            if (!hit_budget && !out_of_time()) {
                struct TailTask {
                    int net = -1;
                    int ci = -1;
                    int est_weight = 0;
                };
                std::vector<TailTask> ttasks;
                for (int n : cands) {
                    if (states_[n].conns.empty() || conflicts(n) > 0 || via_len(n).first == 0) continue;
                    const NetPlan& plan = plans_[n];
                    std::vector<int> pnodes;
                    for (const auto& t : plan.terms) pnodes.insert(pnodes.end(), t.begin(), t.end());
                    std::sort(pnodes.begin(), pnodes.end());
                    pnodes.erase(std::unique(pnodes.begin(), pnodes.end()), pnodes.end());
                    const auto& cs = states_[n].conns;
                    for (int ci = 0; ci < static_cast<int>(cs.size()); ++ci) {
                        const auto& nds = cs[static_cast<std::size_t>(ci)].nodes;
                        if (nds.size() < 2 || cs[static_cast<std::size_t>(ci)].narrow.size() != nds.size()) continue;
                        const int nv = path_vias(nds, layer_stride);
                        if (nv == 0) continue;
                        if (!std::binary_search(pnodes.begin(), pnodes.end(), nds.front()) &&
                            !std::binary_search(pnodes.begin(), pnodes.end(), nds.back()))
                            continue;
                        ttasks.push_back({n, ci, nv * 200 + static_cast<int>(nds.size())});
                    }
                }
                if (!ttasks.empty()) {
                    run_waves(ttasks, kSwapWave, limit_exp, hit_budget, /*mark_swap_dirty=*/true, nullptr, swap_saved,
                              [&](Ctx& cx, const TailTask& tk, long long task_budget, ViaTaskResult& out) {
                                  const int n = tk.net;
                                  const int ci = tk.ci;
                                  out.net = n;
                                  out.ci = ci;
                                  const NetPlan& plan = plans_[n];
                                  std::vector<std::pair<int, int>> pnodes;
                                  for (std::size_t pk = 0; pk < plan.terms.size(); ++pk)
                                      for (int nd : plan.terms[pk]) pnodes.emplace_back(nd, static_cast<int>(pk));
                                  std::sort(pnodes.begin(), pnodes.end());
                                  pnodes.erase(std::unique(pnodes.begin(), pnodes.end(),
                                                           [](const auto& a, const auto& b) { return a.first == b.first; }),
                                               pnodes.end());
                                  auto pad_of = [&](int nd) -> int {
                                      auto it = std::lower_bound(pnodes.begin(), pnodes.end(), std::pair<int, int>{nd, -1});
                                      return (it != pnodes.end() && it->first == nd) ? it->second : -1;
                                  };
                                  std::vector<std::pair<int, int>> cowner;
                                  auto rebuild_tail_owner = [&]() {
                                      const auto& cs = state_of(cx, n).conns;
                                      std::vector<std::pair<int, int>> tmp;
                                      for (int c = 0; c < static_cast<int>(cs.size()); ++c)
                                          for (int nd : cs[static_cast<std::size_t>(c)].nodes) tmp.emplace_back(nd, c);
                                      std::sort(tmp.begin(), tmp.end());
                                      cowner.clear();
                                      cowner.reserve(tmp.size());
                                      for (const auto& [nd, c] : tmp) {
                                          if (!cowner.empty() && cowner.back().first == nd) {
                                              if (cowner.back().second != c) cowner.back().second = -1;
                                          } else {
                                              cowner.emplace_back(nd, c);
                                          }
                                      }
                                  };
                                  rebuild_tail_owner();
                                  auto tail_used_other = [&](int nd, int cix) {
                                      auto it = std::lower_bound(cowner.begin(), cowner.end(), std::pair<int, int>{nd, -2});
                                      return it != cowner.end() && it->first == nd && it->second != cix;
                                  };

                                  bool any_won = false;
                                  for (int rep = 0; rep < 4 && !out.hit_budget && !out_of_time(); ++rep) {
                                      const NetState& st_cur = state_of(cx, n);
                                      if (static_cast<std::size_t>(ci) >= st_cur.conns.size()) break;
                                      const Conn& cur = st_cur.conns[static_cast<std::size_t>(ci)];
                                      const std::size_t sz = cur.nodes.size();
                                      if (sz < 2 || cur.narrow.size() != sz) break;
                                      std::size_t first_v = sz, last_v = sz;
                                      for (std::size_t k = 0; k + 1 < sz; ++k) {
                                          if (node_l(cur.nodes[k]) != node_l(cur.nodes[k + 1])) {
                                              if (first_v == sz) first_v = k;
                                              last_v = k;
                                          }
                                      }
                                      if (first_v == sz) break;

                                      struct TailSpec {
                                          bool is_start = true;
                                          std::size_t v_idx = 0;
                                          int layer_a = 0;
                                          int anchor = -1;
                                          int pad_k = -1;
                                          std::size_t seg_len = 0;
                                      };
                                      std::vector<TailSpec> tails;
                                      {
                                          const int la = node_l(cur.nodes[first_v + 1]);
                                          const int pk = (foreign_pour_mask(n) & (1u << la)) ? -1 : pad_of(cur.nodes[0]);
                                          if (pk >= 0) {
                                              bool has_la = false;
                                              for (int nd : plan.terms[static_cast<std::size_t>(pk)])
                                                  if (node_l(nd) == la) {
                                                      has_la = true;
                                                      break;
                                                  }
                                              bool interior_ok = has_la;
                                              for (std::size_t k = 1; k <= first_v && interior_ok; ++k) {
                                                  if (tail_used_other(cur.nodes[k], ci)) interior_ok = false;
                                                  const int pk2 = pad_of(cur.nodes[k]);
                                                  if (pk2 >= 0 && pk2 != pk) interior_ok = false;
                                              }
                                              if (interior_ok)
                                                  tails.push_back({true, first_v, la, cur.nodes[first_v + 1], pk, first_v + 1});
                                          }
                                      }
                                      {
                                          const int la = node_l(cur.nodes[last_v]);
                                          const int pk = (foreign_pour_mask(n) & (1u << la)) ? -1 : pad_of(cur.nodes[sz - 1]);
                                          if (pk >= 0) {
                                              bool has_la = false;
                                              for (int nd : plan.terms[static_cast<std::size_t>(pk)])
                                                  if (node_l(nd) == la) {
                                                      has_la = true;
                                                      break;
                                                  }
                                              bool interior_ok = has_la;
                                              for (std::size_t k = last_v + 1; k + 1 < sz && interior_ok; ++k) {
                                                  if (tail_used_other(cur.nodes[k], ci)) interior_ok = false;
                                                  const int pk2 = pad_of(cur.nodes[k]);
                                                  if (pk2 >= 0 && pk2 != pk) interior_ok = false;
                                              }
                                              if (interior_ok)
                                                  tails.push_back({false, last_v, la, cur.nodes[last_v], pk, sz - 1 - last_v});
                                          }
                                      }
                                      if (tails.empty()) break;
                                      std::stable_sort(tails.begin(), tails.end(),
                                                       [](const TailSpec& a, const TailSpec& b) { return a.seg_len < b.seg_len; });

                                      bool improved_tail = false;
                                      for (std::size_t ti_idx = 0; ti_idx < tails.size(); ++ti_idx) {
                                          const auto& ts = tails[ti_idx];
                                          if (out_of_time() || ov_spent(cx) >= task_budget) {
                                              if (ov_spent(cx) >= task_budget) out.hit_budget = true;
                                              break;
                                          }
                                          out.considered = true;
                                          std::vector<int> pad_terms;
                                          for (int nd : plan.terms[static_cast<std::size_t>(ts.pad_k)])
                                              if (node_l(nd) == ts.layer_a) pad_terms.push_back(nd);
                                          if (pad_terms.empty()) continue;

                                          const long long e0 = cx.expansions + cx.coarse_expansions;
                                          const long long c0 = cx.coarse_expansions;
                                          const long long s0 = cx.searches;
                                          const NetState orig_n = state_of(cx, n);
                                          const int saved_routed_n = orig_n.routed;
                                          const int vn0 = via_len(n, &cx).first;
                                          const bool fast_own = !any_won && cx.ov->nets.empty();
                                          std::size_t mark = 0;
                                          if (fast_own) {
                                              mark_own_stamp(cx, n, orig_n);
                                          } else {
                                              mark = cx.ov->undo.size();
                                              change_begin(cx, n);
                                              state_mut(cx, n).conns.clear();
                                          }
                                          mark_net_terms(cx, n);

                                          const Conn& held = orig_n.conns[static_cast<std::size_t>(ci)];
                                          const std::size_t lo = ts.is_start ? 0 : ts.v_idx;
                                          const std::size_t hi = ts.is_start ? (ts.v_idx + 1) : (held.nodes.size() - 1);
                                          int x0 = nx_, y0 = ny_, x1 = -1, y1 = -1;
                                          for (std::size_t k = lo; k <= hi; ++k) {
                                              const int x = node_x(held.nodes[k]), y = node_y(held.nodes[k]);
                                              x0 = std::min(x0, x);
                                              y0 = std::min(y0, y);
                                              x1 = std::max(x1, x);
                                              y1 = std::max(y1, y);
                                          }
                                          for (int nd : pad_terms) {
                                              const int x = node_x(nd), y = node_y(nd);
                                              x0 = std::min(x0, x);
                                              y0 = std::min(y0, y);
                                              x1 = std::max(x1, x);
                                              y1 = std::max(y1, y);
                                          }
                                          const int span = std::max(x1 - x0, y1 - y0);
                                          const int mg = std::clamp(span / 2 + 48, 48, 160);
                                          const int rx0 = std::max(0, x0 - mg), ry0 = std::max(0, y0 - mg);
                                          const int rx1 = std::min(nx_ - 1, x1 + mg), ry1 = std::min(ny_ - 1, y1 + mg);

                                          clear_flag(cx, cx.marked_goals, kFlagGoal);
                                          cx.goal_hash = 0;
                                          Box tbox;
                                          std::vector<int> srcs;
                                          if (ts.is_start) {
                                              srcs = pad_terms;
                                              set_flag(cx, cx.marked_goals, ts.anchor, kFlagGoal);
                                              cx.goal_hash = detail::set_term(0x676f616c, static_cast<uint64_t>(ts.anchor));
                                              tbox.add(Vec2{static_cast<double>(node_x(ts.anchor)),
                                                            static_cast<double>(node_y(ts.anchor))});
                                          } else {
                                              srcs = {ts.anchor};
                                              for (int g : pad_terms) {
                                                  NodeRec& gr = cx.nodes.mut_idx(static_cast<std::size_t>(g));
                                                  if (!(gr.flags & kFlagGoal)) {
                                                      gr.flags |= kFlagGoal;
                                                      cx.marked_goals.push_back(g);
                                                      cx.goal_hash += detail::set_term(0x676f616c, static_cast<uint64_t>(g));
                                                  }
                                                  tbox.add(Vec2{static_cast<double>(node_x(g)), static_cast<double>(node_y(g))});
                                              }
                                          }
                                          cx.ov->hard = false;
                                          cx.ov->pres = kViaSwapPres;
                                          cx.ov->penalised = true;
                                          cx.forbid_vias = true;
                                          cx.no_heur = true;
                                          cx.no_track_layers = 0;
                                          for (int l = 0; l < nl_; ++l)
                                              if (l != ts.layer_a) cx.no_track_layers |= 1u << l;
                                          cx.search_weight = kViaSwapWeight;
                                          cx.exp_limit = swap_lim;
                                          cx.hcache_valid = false;
                                          std::vector<int> cand_path;
                                          const bool found = search(cx, n, srcs, tbox, rx0, ry0, rx1, ry1, cand_path);
                                          const bool capped = !found && cx.limit_hit;
                                          reset_worker_search(cx);

                                          bool path_ok = found && cand_path.size() >= 2;
                                          if (path_ok) {
                                              for (int nd : cand_path)
                                                  if (node_l(nd) != ts.layer_a) path_ok = false;
                                              if (ts.is_start && cand_path.back() != ts.anchor) path_ok = false;
                                              if (!ts.is_start && cand_path.front() != ts.anchor) path_ok = false;
                                          }
                                          if (!path_ok) {
                                              if (fast_own) clear_own_stamp(cx);
                                              else undo_to(cx, mark);
                                              clear_flag(cx, cx.marked_terms, kFlagTerm);
                                              clear_flag(cx, cx.marked_necks, kFlagNeck);
                                              clear_own_sites(cx);
                                              record_ov(cx, out, n, "swap_tail", capped ? "cap_hit" : "no_path", vn0, vn0, e0, c0,
                                                        s0);
                                              continue;
                                          }

                                          std::vector<uint8_t> narrow = make_narrow(cx, plan, cand_path);
                                          if (fast_own) clear_own_stamp(cx);
                                          clear_flag(cx, cx.marked_terms, kFlagTerm);
                                          clear_flag(cx, cx.marked_necks, kFlagNeck);
                                          clear_own_sites(cx);
                                          Conn merged;
                                          if (ts.is_start) {
                                              merged.nodes.insert(merged.nodes.end(), cand_path.begin(), cand_path.end());
                                              merged.narrow.insert(merged.narrow.end(), narrow.begin(), narrow.end());
                                              merged.nodes.insert(merged.nodes.end(),
                                                                  held.nodes.begin() + static_cast<std::ptrdiff_t>(ts.v_idx + 2),
                                                                  held.nodes.end());
                                              merged.narrow.insert(merged.narrow.end(),
                                                                   held.narrow.begin() + static_cast<std::ptrdiff_t>(ts.v_idx + 2),
                                                                   held.narrow.end());
                                          } else {
                                              merged.nodes.insert(merged.nodes.end(), held.nodes.begin(),
                                                                  held.nodes.begin() + static_cast<std::ptrdiff_t>(ts.v_idx));
                                              merged.narrow.insert(merged.narrow.end(), held.narrow.begin(),
                                                                   held.narrow.begin() + static_cast<std::ptrdiff_t>(ts.v_idx));
                                              merged.nodes.insert(merged.nodes.end(), cand_path.begin(), cand_path.end());
                                              merged.narrow.insert(merged.narrow.end(), narrow.begin(), narrow.end());
                                          }
                                          const auto joined_n = joined_pads_clean(&cx, n);
                                          if (fast_own) {
                                              mark = cx.ov->undo.size();
                                              change_begin(cx, n);
                                          }
                                          NetState& st_n = state_mut(cx, n);
                                          st_n = orig_n;
                                          st_n.conns[static_cast<std::size_t>(ci)] = std::move(merged);
                                          rebuild_junctions(st_n);
                                          ov_stamp_net(cx, n, +1);
                                          const int vn1 = via_len(n, &cx).first;
                                          const bool more_tails = (ti_idx + 1 < tails.size()) || any_won;
                                          if (vn1 >= vn0 || st_n.routed < saved_routed_n) {
                                              if (more_tails) undo_to(cx, mark);
                                              record_ov(cx, out, n, "swap_tail", "no_via_drop", vn0, vn1, e0, c0, s0);
                                              continue;
                                          }
                                          if (resolve_blockers_ov(cx, out, n, "swap_tail", joined_n, vn0, vn1, mark, blk_lim,
                                                                  task_budget, e0, c0, s0, /*restore_on_fail=*/more_tails)) {
                                              improved_tail = true;
                                              any_won = true;
                                              rebuild_tail_owner();
                                              break;
                                          }
                                      }
                                      if (!improved_tail) break;
                                  }
                                  if (any_won) finalize_ov_changes(cx, out);
                              });
                }
            }

            // Sub-pass 2: full-stretch 0-via (and optional disjoint 1-via) swaps.
            if ((do_full_0via || allow_1via) && !hit_budget && !out_of_time()) {
                struct SwapStretchTask {
                    int net = -1;
                    int ci = -1;
                    std::size_t cut_a = 0, cut_b = 0;
                    int v_st = 0;
                    int est_weight = 0;
                };
                std::vector<SwapStretchTask> stasks;
                std::vector<StretchRef> srefs;
                for (int n : cands) {
                    if (states_[n].conns.empty() || conflicts(n) > 0 || via_len(n).first == 0) continue;
                    srefs.clear();
                    collect_net_stretches(n, srefs);
                    for (const auto& sr : srefs) {
                        if (!do_full_0via && sr.v_st < 2) continue;
                        stasks.push_back({n, sr.ci, sr.cut_a, sr.cut_b, sr.v_st,
                                          sr.v_st * 500 + static_cast<int>(sr.cut_b - sr.cut_a)});
                    }
                }
                if (!stasks.empty()) {
                    run_waves(stasks, kSwapWave, limit_exp, hit_budget, /*mark_swap_dirty=*/true, nullptr, swap_saved,
                              [&](Ctx& cx, const SwapStretchTask& tk, long long task_budget, ViaTaskResult& out) {
                                  const int n = tk.net;
                                  const int ci = tk.ci;
                                  const std::size_t cut_a = tk.cut_a, cut_b = tk.cut_b;
                                  const int v_st = tk.v_st;
                                  out.net = n;
                                  out.ci = ci;
                                  const NetPlan& plan = plans_[n];
                                  std::vector<int> comp_a, comp_b;
                                  if (!split_stretch_fast(nullptr, n, ci, cut_a, cut_b, comp_a, comp_b)) return;
                                  uint32_t mask_a = 0, mask_b = 0;
                                  for (int u : comp_a) mask_a |= 1u << node_l(u);
                                  for (int u : comp_b) mask_b |= 1u << node_l(u);
                                  const uint32_t common = (mask_a & mask_b) & ~foreign_pour_mask(n);
                                  const std::vector<int>& small_c = comp_a.size() <= comp_b.size() ? comp_a : comp_b;
                                  const std::vector<int>& large_c = comp_a.size() <= comp_b.size() ? comp_b : comp_a;
                                  const uint32_t mask_s = comp_a.size() <= comp_b.size() ? mask_a : mask_b;
                                  const uint32_t mask_l = comp_a.size() <= comp_b.size() ? mask_b : mask_a;

                                  auto run_swap = [&](bool mode_zero, uint32_t layer_override, bool may_retry) -> bool {
                                      if (ov_spent(cx) >= task_budget) {
                                          out.hit_budget = true;
                                          return false;
                                      }
                                      out.considered = true;
                                      const char* mode = mode_zero ? "swap_0via" : "swap_1via";
                                      const long long e0 = cx.expansions + cx.coarse_expansions;
                                      const long long c0 = cx.coarse_expansions;
                                      const long long s0 = cx.searches;
                                      const NetState& orig_n = states_[n];
                                      const int saved_routed_n = orig_n.routed;
                                      const int vn0 = via_len(n).first;

                                      mark_own_stamp(cx, n, orig_n);
                                      mark_net_terms(cx, n);
                                      for (int k = 0; k < static_cast<int>(orig_n.conns.size()); ++k) {
                                          if (k != ci) {
                                              mark_own_vias(cx, n, orig_n.conns[static_cast<std::size_t>(k)].nodes);
                                          } else {
                                              const auto& nds = orig_n.conns[static_cast<std::size_t>(ci)].nodes;
                                              if (cut_a > 0) {
                                                  std::vector<int> pre(nds.begin(),
                                                                       nds.begin() + static_cast<std::ptrdiff_t>(cut_a + 1));
                                                  mark_own_vias(cx, n, pre);
                                              }
                                              if (cut_b + 1 < nds.size()) {
                                                  std::vector<int> suf(nds.begin() + static_cast<std::ptrdiff_t>(cut_b), nds.end());
                                                  mark_own_vias(cx, n, suf);
                                              }
                                          }
                                      }

                                      std::vector<int> cand_path;
                                      bool found = false;
                                      bool capped = false;
                                      cx.ov->hard = false;
                                      cx.ov->pres = kViaSwapPres;
                                      cx.ov->penalised = true;
                                      if (mode_zero) {
                                          const uint32_t am = layer_override ? layer_override : common;
                                          std::vector<int> src_l, dst_l;
                                          for (int u : small_c)
                                              if (am & (1u << node_l(u))) src_l.push_back(u);
                                          for (int u : large_c)
                                              if (am & (1u << node_l(u))) dst_l.push_back(u);
                                          found = search_between(cx, n, src_l, dst_l, true, am, 1.0, kViaSwapWeight, swap_lim,
                                                                 cand_path, capped);
                                          if (found && path_vias(cand_path, layer_stride) >= v_st) found = false;
                                      } else {
                                          std::vector<int> try_layers;
                                          for (int l1 = 0; l1 < nl_; ++l1)
                                              if ((mask_s & (1u << l1)) && (mask_l & ~(1u << l1))) try_layers.push_back(l1);
                                          if (try_layers.size() > 2) try_layers = {try_layers.front(), try_layers.back()};
                                          int best_v = v_st;
                                          const long long lim1 = std::min(swap_lim, kViaSwap1ExpLimit);
                                          for (int l1 : try_layers) {
                                              if (ov_spent(cx) >= task_budget) {
                                                  out.hit_budget = true;
                                                  break;
                                              }
                                              std::vector<int> src_1, dst_1;
                                              for (int u : small_c)
                                                  if (node_l(u) == l1) src_1.push_back(u);
                                              for (int u : large_c)
                                                  if (node_l(u) != l1) dst_1.push_back(u);
                                              std::vector<int> p;
                                              bool c2 = false;
                                              if (search_between(cx, n, src_1, dst_1, false, 0u, kViaDisjointMult, kViaSwapWeight,
                                                                 lim1, p, c2)) {
                                                  const int vc = path_vias(p, layer_stride);
                                                  if (vc < best_v) {
                                                      best_v = vc;
                                                      cand_path = std::move(p);
                                                      found = true;
                                                      if (best_v == 1) break;
                                                  }
                                              } else if (c2) {
                                                  capped = true;
                                              }
                                          }
                                      }
                                      reset_worker_search(cx);

                                      if (!found) {
                                          clear_own_stamp(cx);
                                          clear_flag(cx, cx.marked_terms, kFlagTerm);
                                          clear_flag(cx, cx.marked_necks, kFlagNeck);
                                          clear_own_sites(cx);
                                          record_ov(cx, out, n, mode, capped ? "cap_hit" : "no_path", vn0, vn0, e0, c0, s0);
                                          return false;
                                      }

                                      std::vector<uint8_t> nar = make_narrow(cx, plan, cand_path);
                                      clear_own_stamp(cx);
                                      clear_flag(cx, cx.marked_terms, kFlagTerm);
                                      clear_flag(cx, cx.marked_necks, kFlagNeck);
                                      clear_own_sites(cx);
                                      const auto joined_n = joined_pads_clean(nullptr, n);
                                      const std::size_t mark = cx.ov->undo.size();
                                      change_begin(cx, n);
                                      NetState& st_n = state_mut(cx, n);
                                      apply_stretch_nar(st_n, ci, cut_a, cut_b, std::move(cand_path), std::move(nar));
                                      ov_stamp_net(cx, n, +1);
                                      const int vn1 = via_len(n, &cx).first;
                                      if (vn1 >= vn0 || st_n.routed < saved_routed_n) {
                                          if (may_retry) undo_to(cx, mark);
                                          record_ov(cx, out, n, mode, "no_via_drop", vn0, vn1, e0, c0, s0);
                                          return false;
                                      }
                                      return resolve_blockers_ov(cx, out, n, mode, joined_n, vn0, vn1, mark, blk_lim, task_budget,
                                                                 e0, c0, s0, /*restore_on_fail=*/may_retry);
                                  };

                                  bool has_disjoint = false;
                                  if (allow_1via && v_st >= 2) {
                                      for (int l1 = 0; l1 < nl_; ++l1)
                                          if ((mask_s & (1u << l1)) && (mask_l & ~(1u << l1))) has_disjoint = true;
                                  }
                                  bool won = false;
                                  if (do_full_0via) {
                                      if (nl_ == 2 && common == 3u) {
                                          won = run_swap(true, 1u, /*may_retry=*/true);
                                          if (!won && !out.hit_budget && !out_of_time())
                                              won = run_swap(true, 2u, /*may_retry=*/has_disjoint);
                                      } else if (common != 0) {
                                          won = run_swap(true, 0u, /*may_retry=*/has_disjoint);
                                      }
                                  }
                                  if (!won && has_disjoint && !out.hit_budget && !out_of_time()) {
                                      won = run_swap(false, 0u, /*may_retry=*/false);
                                  }
                                  if (won) finalize_ov_changes(cx, out);
                              });
                }
            }

            // Sub-pass 2b: whole-net single-layer swap for 2..6-conn TH nets (`swap_whole`).
            if (do_full_0via && !hit_budget && !out_of_time()) {
                struct WholeSwapTask {
                    int net = -1;
                    int est_weight = 0;
                };
                std::vector<WholeSwapTask> wstasks;
                for (int n : cands) {
                    if (!through_hole_only(n) || states_[n].conns.size() < 2 || states_[n].conns.size() > 6) continue;
                    if (conflicts(n) > 0) continue;
                    const int vn0 = via_len(n).first;
                    if (vn0 < 2) continue;
                    wstasks.push_back({n, vn0 * 1000 + static_cast<int>(states_[n].conns.size()) * 200});
                }
                if (!wstasks.empty()) {
                    run_waves(wstasks, kSwapWave, limit_exp, hit_budget, /*mark_swap_dirty=*/true, nullptr, swap_saved,
                              [&](Ctx& cx, const WholeSwapTask& tk, long long task_budget, ViaTaskResult& out) {
                                  const int n = tk.net;
                                  out.net = n;
                                  out.considered = true;
                                  const auto joined_n = joined_pads_clean(nullptr, n);
                                  const int saved_routed_n = states_[n].routed;
                                  const int vn0 = via_len(n).first;
                                  bool won_whole = false;
                                  for (int l = 0; l < nl_ && !won_whole && !out.hit_budget && !out_of_time(); ++l) {
                                      if (foreign_pour_mask(n) & (1u << l)) continue;
                                      if (ov_spent(cx) >= task_budget) {
                                          out.hit_budget = true;
                                          break;
                                      }
                                      const long long e0 = cx.expansions + cx.coarse_expansions;
                                      const long long c0 = cx.coarse_expansions;
                                      const long long s0 = cx.searches;
                                      const std::size_t mark = cx.ov->undo.size();
                                      change_begin(cx, n);
                                      cx.ov->hard = false;
                                      cx.ov->pres = kViaSwapPres;
                                      cx.ov->penalised = true;
                                      cx.ov->via_cost = saved_via_cost;
                                      cx.forbid_vias = true;
                                      cx.wide_route = true;
                                      cx.no_heur = true;
                                      cx.no_track_layers = 0;
                                      for (int ol = 0; ol < nl_; ++ol)
                                          if (ol != l) cx.no_track_layers |= 1u << ol;
                                      cx.search_weight = kViaSwapWeight;
                                      cx.exp_limit = swap_lim;
                                      cx.via_budget = 0;
                                      cx.must_join = &joined_n;
                                      cx.hcache_valid = false;
                                      route_net(cx, n);
                                      reset_worker_search(cx);
                                      ov_stamp_net(cx, n, +1);
                                      const int vn1 = via_len(n, &cx).first;
                                      const int routed1 = state_of(cx, n).routed;
                                      if (routed1 < saved_routed_n || vn1 >= vn0) {
                                          undo_to(cx, mark);
                                          record_ov(cx, out, n, "swap_whole",
                                                    routed1 < saved_routed_n ? "cap_hit" : "no_via_drop", vn0, vn1, e0, c0, s0);
                                          continue;
                                      }
                                      won_whole = resolve_blockers_ov(cx, out, n, "swap_whole", joined_n, vn0, vn1, mark, blk_lim,
                                                                      task_budget, e0, c0, s0, /*restore_on_fail=*/l + 1 < nl_);
                                  }
                                  if (won_whole) finalize_ov_changes(cx, out);
                              });
                }
            }
            if (swap_saved == 0) break;
        }
    };

    // Tier 1 (fast zero-coarse sweep, exp_limit = 500 < 512 active_trigger).
    const long long lcr_start = total_expansions();
    const long long lcr_budget = std::max(0LL, limit_exp - lcr_start);
    const long long fast_a_limit = lcr_start + std::max(kViaPairWorkFloor, (lcr_budget * 10) / 100);
    run_single_net_stage(order, kViaFastExpLimit, 0, /*try_whole_th=*/true, std::min(limit_exp, fast_a_limit), 1);

    // Tier 1b (same-layer power daisy-chaining: multi-pad power/bus nets >= 8 pads).
    if (!out_of_time() && total_expansions() < limit_exp) {
        std::vector<int> power_order;
        for (int n : order) {
            const NetPlan& plan = plans_[n];
            if (!plan.routable || plan.fanout || plan.via < 0 || plan.terms.size() < 8) continue;
            if (!states_[n].conns.empty() && conflicts(n) == 0 && via_len(n).first > 0) power_order.push_back(n);
        }
        std::stable_sort(power_order.begin(), power_order.end(), [&](int a, int b) {
            const int va = via_len(a).first, vb = via_len(b).first;
            if (va != vb) return va > vb;
            return a < b;
        });
        if (!power_order.empty()) {
            const long long p_start = total_expansions();
            const long long p_rem = std::max(0LL, limit_exp - p_start);
            const long long p_limit = p_start + std::max(kViaPairWorkFloor, (p_rem * 30) / 100);
            run_single_net_stage(power_order, kViaConnExpLimit, 0, /*try_whole_th=*/false, std::min(limit_exp, p_limit), 1);
        }
    }

    // Tier 2: unified dirty-tracked multi-net swaps (`swap_pair`, `swap_tail`, `swap_0via`, `swap_whole`).
    if (!out_of_time() && total_expansions() < limit_exp) {
        run_swap_stage(kViaSwapExpLimit, kViaSwapBlockerExpLimit, /*do_full_0via=*/true, /*allow_1via=*/false, 4);
    }

    // Tier 3: deep single-net 0-via + elevated sweep and disjoint 1-via swaps on remaining budget.
    if (!out_of_time() && total_expansions() < limit_exp) {
        run_single_net_stage(order, kViaConnExpLimit, kViaConnExpLimit, /*try_whole_th=*/false, limit_exp, 1);
    }
    if (!out_of_time() && total_expansions() < limit_exp) {
        run_swap_stage(kViaSwap1ExpLimit, kViaSwapBlockerExpLimit, /*do_full_0via=*/false, /*allow_1via=*/true, 1);
    }
    if (total_expansions() >= limit_exp) hit_budget = true;

    via_cost_ = saved_via_cost;
    hard_ = true;
    pres_ = 0;
    penalised_ = false;
    int improved = 0;
    for (uint8_t f : net_improved_flag) improved += f;
    if (considered > 0)
        note(res, "layer-change reroute considered " + std::to_string(considered) + " nets, removed " +
                      std::to_string(vias_removed) + " vias on " + std::to_string(improved) + " nets");
    return vias_removed;
}

GridRouter::ScopedHistoryClear::ScopedHistoryClear(GridRouter* r) : self(r) {
    for (int by = 0; by < self->blk_ny_; ++by) {
        for (int bx = 0; bx < self->blk_nx_; ++bx) {
            if (self->blk_nz_h_[static_cast<std::size_t>(by) * self->blk_nx_ + bx] == 0) continue;
            const int x0 = bx << 3, x1 = std::min(self->nx_, x0 + 8);
            const int y0 = by << 3, y1 = std::min(self->ny_, y0 + 8);
            for (int l = 0; l < self->nl_; ++l) {
                const std::size_t lbase = static_cast<std::size_t>(l) * self->layer_cells_;
                for (int y = y0; y < y1; ++y) {
                    const std::size_t rbase = lbase + static_cast<std::size_t>(y) * self->nx_;
                    for (int x = x0; x < x1; ++x) {
                        const std::size_t idx = rbase + x;
                        const float v = self->hist_[idx];
                        if (v != 0.0f) {
                            saved.emplace_back(idx, v);
                            self->add_history(idx, -v);
                        }
                    }
                }
            }
        }
    }
    if (!saved.empty()) {
        self->grid_stamp_.flush();
        for (auto& c : self->ctx_) c.hcache_valid = false;
    }
}

GridRouter::ScopedHistoryClear::~ScopedHistoryClear() {
    if (saved.empty()) return;
    for (const auto& [idx, v] : saved) self->add_history(idx, v);
    self->grid_stamp_.flush();
    for (auto& c : self->ctx_) c.hcache_valid = false;
}

int GridRouter::flip_connected_trunks(RouteResult& res, const std::vector<int>& order, long long limit_exp) {
    // Plan item 1101: deterministic connected-trunk F.Cu <-> B.Cu layer-flip and paired-via
    // elimination pass on 2-layer boards. Flips unobstructed multi-segment trunks to remove
    // both endpoint vias (or a PTH-anchored via) at once, and optionally swaps/reroutes 1-2
    // crossing non-protected tracks when DRC-clean and strictly via-reducing.
    if (nl_ != 2 || partial_vias_active_ || out_of_time()) return 0;
    Ctx& cx = ctx_[0];
    const double saved_via_cost = via_cost_;

    auto is_protected = [&](int n, bool check_cur_conflicts) -> bool {
        const NetPlan& p = plans_[static_cast<std::size_t>(n)];
        if (!p.routable || p.fanout || p.via < 0) return true;
        if (states_[static_cast<std::size_t>(n)].conns.empty()) return true;
        if (check_cur_conflicts ? (conflicts(n) > 0) : (net_conflicts_[static_cast<std::size_t>(n)] > 0)) return true;
        const std::string& nm = b_.nets[static_cast<std::size_t>(n)].name;
        if (std::find(opt_.protected_nets.begin(), opt_.protected_nets.end(), nm) != opt_.protected_nets.end())
            return true;
        if (policy_.is_kelvin_net(n) || policy_.is_sense_tap_net(n) || policy_.net_has_soft_keep_away(n) ||
            policy_.net_has_quiet_rules(n))
            return true;
        if (opt_.dru_engine && opt_.dru_engine->is_diff_pair_net(n)) return true;
        if (static_cast<std::size_t>(n) < opt_.pin_trees.size() &&
            !opt_.pin_trees[static_cast<std::size_t>(n)].order.empty())
            return true;
        if (static_cast<std::size_t>(n) < net_guide_.size() && net_guide_[static_cast<std::size_t>(n)] != nullptr)
            return true;
        if (inc_) {
            for (const auto& fw : work_.fixed_wires)
                if (fw.net == n) return true;
            for (const auto& fv : work_.fixed_vias)
                if (fv.net == n) return true;
        }
        return false;
    };

    auto foreign_pour_mask = [&](int net) -> uint32_t {
        uint32_t m = 0;
        for (const auto& pl : b_.planes)
            if (pl.net != net && pl.layer >= 0 && pl.layer < 2) m |= 1u << pl.layer;
        if ((m & 3u) == 3u) return 0u;
        return m;
    };

    auto rebuild_junctions = [](NetState& st) {
        st.junctions.clear();
        for (const auto& c : st.conns) {
            if (c.nodes.empty()) continue;
            st.junctions.push_back(c.nodes.front());
            st.junctions.push_back(c.nodes.back());
        }
    };

    struct TrunkCand {
        int layer = 0;
        int v_touch = 0;
        int node_count = 0;
        int min_node = 0;
        std::vector<std::vector<uint8_t>> mask;  // [ci][k] == 1 iff vertex is in this trunk
    };

    // Extract all statically legal flippable trunks of `n` (sorted: most vias touched first).
    auto extract_trunks = [&](int n, bool require_via_touch, int only_layer,
                              std::vector<TrunkCand>& out) {
        out.clear();
        const NetPlan& p = plans_[static_cast<std::size_t>(n)];
        const NetState& st = states_[static_cast<std::size_t>(n)];
        const uint32_t fpm = foreign_pour_mask(n);
        std::vector<std::size_t> base(st.conns.size() + 1, 0);
        for (std::size_t ci = 0; ci < st.conns.size(); ++ci) base[ci + 1] = base[ci] + st.conns[ci].nodes.size();
        const std::size_t total_v = base.back();
        if (total_v < 2) return;

        std::vector<int> uf(total_v);
        std::iota(uf.begin(), uf.end(), 0);
        auto find = [&](int a) {
            while (uf[static_cast<std::size_t>(a)] != a)
                a = uf[static_cast<std::size_t>(a)] = uf[static_cast<std::size_t>(uf[static_cast<std::size_t>(a)])];
            return a;
        };
        auto unite = [&](int a, int b) {
            a = find(a);
            b = find(b);
            if (a != b) uf[static_cast<std::size_t>(std::max(a, b))] = std::min(a, b);
        };

        RouteMap<int, int> first_vid;
        for (std::size_t ci = 0; ci < st.conns.size(); ++ci) {
            const auto& nds = st.conns[ci].nodes;
            for (std::size_t k = 0; k < nds.size(); ++k) {
                const int vid = static_cast<int>(base[ci] + k);
                auto [it, fresh] = first_vid.emplace(nds[k], vid);
                if (!fresh) unite(it->second, vid);
                if (k + 1 < nds.size() && node_l(nds[k]) == node_l(nds[k + 1])) unite(vid, vid + 1);
            }
        }

        // Terminal lookup for pad-layer preservation checks.
        RouteMap<int, uint8_t> term_set;
        for (const auto& tv : p.terms)
            for (int nd : tv) term_set[nd] = 1;

        // Group vertices by component root.
        RouteMap<int, int> root_slot;
        struct CompInfo {
            int layer = 0;
            int v_touch = 0;
            int node_count = 0;
            int min_node = std::numeric_limits<int>::max();
            bool legal = true;
            std::vector<std::pair<std::size_t, std::size_t>> verts;
        };
        std::vector<CompInfo> comps;
        for (std::size_t ci = 0; ci < st.conns.size(); ++ci) {
            const auto& nds = st.conns[ci].nodes;
            for (std::size_t k = 0; k < nds.size(); ++k) {
                const int r = find(static_cast<int>(base[ci] + k));
                auto [it, fresh] = root_slot.emplace(r, static_cast<int>(comps.size()));
                if (fresh) {
                    CompInfo ci_info;
                    ci_info.layer = node_l(nds[k]);
                    comps.push_back(std::move(ci_info));
                }
                CompInfo& info = comps[static_cast<std::size_t>(it->second)];
                info.verts.emplace_back(ci, k);
                ++info.node_count;
                if (nds[k] < info.min_node) info.min_node = nds[k];
            }
        }
        // Count real vias touching each component.
        for (std::size_t ci = 0; ci < st.conns.size(); ++ci) {
            const auto& nds = st.conns[ci].nodes;
            for (std::size_t k = 0; k + 1 < nds.size(); ++k) {
                if (!is_real_via_step(n, nds[k], nds[k + 1])) continue;
                const int ra = find(static_cast<int>(base[ci] + k));
                const int rb = find(static_cast<int>(base[ci] + k + 1));
                ++comps[static_cast<std::size_t>(root_slot[ra])].v_touch;
                ++comps[static_cast<std::size_t>(root_slot[rb])].v_touch;
            }
        }

        for (auto& info : comps) {
            if (require_via_touch && info.v_touch == 0) continue;
            if (only_layer >= 0 && info.layer != only_layer) continue;
            const int target_l = 1 - info.layer;
            if (fpm & (1u << target_l)) continue;
            if (policy_.net_layers_active && !policy_.is_layer_allowed(n, target_l)) continue;
            // Verify every pad terminal touched by this trunk also has a legal terminal on target_l,
            // and every node/segment of this trunk is statically legal on target_l.
            std::vector<std::vector<uint8_t>> mask(st.conns.size());
            for (std::size_t ci = 0; ci < st.conns.size(); ++ci) mask[ci].assign(st.conns[ci].nodes.size(), 0);
            for (const auto& [ci, k] : info.verts) mask[ci][k] = 1;

            bool ok = true;
            for (const auto& [ci, k] : info.verts) {
                const int nd = st.conns[ci].nodes[k];
                const int x = node_x(nd), y = node_y(nd);
                const int flipped = static_cast<int>(idx(target_l, x, y));
                if (term_set.count(nd) > 0 && term_set.count(flipped) == 0) {
                    ok = false;
                    break;
                }
                const bool nar = k < st.conns[ci].narrow.size() && st.conns[ci].narrow[k] != 0;
                const double w = net_layer_width(n, target_l, nar);
                const Vec2 pt = center(x, y);
                if (!exact_ok(cx, n, target_l, pt, pt, w)) {
                    ok = false;
                    break;
                }
                if (k + 1 < st.conns[ci].nodes.size() && mask[ci][k + 1]) {
                    const int nd2 = st.conns[ci].nodes[k + 1];
                    const bool nar2 = (k + 1 < st.conns[ci].narrow.size() && st.conns[ci].narrow[k + 1] != 0) || nar;
                    const double sw = net_layer_width(n, target_l, nar2);
                    if (!exact_ok(cx, n, target_l, pt, center(node_x(nd2), node_y(nd2)), sw)) {
                        ok = false;
                        break;
                    }
                }
            }
            if (!ok) continue;
            out.push_back({info.layer, info.v_touch, info.node_count, info.min_node, std::move(mask)});
        }
        std::stable_sort(out.begin(), out.end(), [](const TrunkCand& a, const TrunkCand& b) {
            if (a.v_touch != b.v_touch) return a.v_touch > b.v_touch;
            if (a.node_count != b.node_count) return a.node_count < b.node_count;
            return a.min_node < b.min_node;
        });
    };

    auto build_flipped_state = [&](int n, const TrunkCand& tc, NetState& out_st) -> bool {
        const NetState& orig = states_[static_cast<std::size_t>(n)];
        const int target_l = 1 - tc.layer;
        out_st = orig;
        std::vector<Conn> new_conns;
        new_conns.reserve(orig.conns.size());
        for (std::size_t ci = 0; ci < orig.conns.size(); ++ci) {
            const Conn& src = orig.conns[ci];
            Conn dst;
            dst.nodes.reserve(src.nodes.size());
            dst.narrow.reserve(src.narrow.size());
            for (std::size_t k = 0; k < src.nodes.size(); ++k) {
                int nd = src.nodes[k];
                if (tc.mask[ci][k]) nd = static_cast<int>(idx(target_l, node_x(nd), node_y(nd)));
                const uint8_t nar = k < src.narrow.size() ? src.narrow[k] : 0;
                if (!dst.nodes.empty() && dst.nodes.back() == nd) {
                    dst.narrow.back() |= nar;
                    continue;
                }
                dst.nodes.push_back(nd);
                dst.narrow.push_back(nar);
            }
            if (dst.nodes.size() >= 2) {
                if (bad_via_in_path(n, dst.nodes) >= 0) return false;
                new_conns.push_back(std::move(dst));
            }
        }
        if (new_conns.empty()) return false;
        out_st.conns = std::move(new_conns);
        rebuild_junctions(out_st);
        return true;
    };

    int total_removed = 0;
    int flips_committed = 0;
    for (int pass = 0; pass < 4 && !out_of_time(); ++pass) {
        int pass_removed = 0;
        for (int n : order) {
            if (out_of_time()) break;
            if (is_protected(n, true)) continue;
            if (via_len(n).first == 0) continue;

            for (int iter = 0; iter < 8 && !out_of_time(); ++iter) {
                const int vn0 = via_len(n).first;
                if (vn0 == 0 || conflicts(n) > 0) break;
                std::vector<TrunkCand> trunks;
                extract_trunks(n, /*require_via_touch=*/true, /*only_layer=*/-1, trunks);
                if (trunks.empty()) break;

                bool committed_one = false;
                const auto joined_n = joined_pads(n);
                const int routed_n0 = states_[static_cast<std::size_t>(n)].routed;

                for (const TrunkCand& tc : trunks) {
                    if (out_of_time()) break;
                    NetState cand;
                    if (!build_flipped_state(n, tc, cand)) continue;
                    const std::size_t mark = undo_.size();
                    change_begin(cx, n);
                    states_[static_cast<std::size_t>(n)] = std::move(cand);
                    stamp_net(n, +1);

                    const int vn1 = via_len(n).first;
                    if (vn1 >= vn0 || states_[static_cast<std::size_t>(n)].routed < routed_n0) {
                        undo_to(cx, mark);
                        continue;
                    }

                    // Case 1: unobstructed flip (zero crossing tracks, zero A* expansions).
                    if (clean_since(cx, mark)) {
                        if (keeps_joined_pads(joined_n, joined_pads(n))) {
                            undo_.resize(mark);
                            net_conflicts_[static_cast<std::size_t>(n)] = 0;
                            total_removed += vn0 - vn1;
                            pass_removed += vn0 - vn1;
                            ++flips_committed;
                            committed_one = true;
                            break;
                        }
                        undo_to(cx, mark);
                        continue;
                    }

                    // Case 2: 1-2 crossing non-protected tracks -> try in-place opposite-layer
                    // flip (zero A* expansions) or bounded zero/low-via reroute (within limit_exp).
                    int bx[4];
                    change_box(cx, mark, bx);
                    std::vector<int> blockers;
                    for (std::size_t o = 0; o < states_.size(); ++o) {
                        const int oi = static_cast<int>(o);
                        if (oi == n || states_[o].conns.empty()) continue;
                        if (touches(cx, oi, bx) && conflicts_in(oi, bx) > 0) blockers.push_back(oi);
                    }
                    if (blockers.empty() || blockers.size() > 2) {
                        undo_to(cx, mark);
                        continue;
                    }
                    bool blk_eligible = true;
                    for (int b : blockers) {
                        if (is_protected(b, false)) {
                            blk_eligible = false;
                            break;
                        }
                    }
                    if (!blk_eligible) {
                        undo_to(cx, mark);
                        continue;
                    }

                    // Capture pre-conflict pad connectivity for every blocker (with `n` unstamped).
                    stamp_net(n, -1);
                    struct BlkInfo {
                        int net = -1;
                        int vb0 = 0;
                        int routed0 = 0;
                        std::vector<uint8_t> joined;
                    };
                    std::vector<BlkInfo> binfos;
                    int vias_before_total = vn0;
                    for (int b : blockers) {
                        BlkInfo bi;
                        bi.net = b;
                        bi.vb0 = via_len(b).first;
                        bi.routed0 = states_[static_cast<std::size_t>(b)].routed;
                        bi.joined = joined_pads(b);
                        vias_before_total += bi.vb0;
                        binfos.push_back(std::move(bi));
                    }
                    stamp_net(n, +1);

                    const int target_l = 1 - tc.layer;
                    int vias_after_total = vn1;
                    int rem_via_budget = (vias_before_total - 1) - vn1;
                    bool all_resolved = (rem_via_budget >= 0);

                    for (const BlkInfo& bi : binfos) {
                        if (!all_resolved || out_of_time()) {
                            all_resolved = false;
                            break;
                        }
                        const int b = bi.net;
                        bool placed = false;

                        // Attempt 2a: direct in-place opposite-layer flip of blocker's trunk(s) on target_l!
                        std::vector<TrunkCand> btrunks;
                        extract_trunks(b, /*require_via_touch=*/false, /*only_layer=*/target_l, btrunks);
                        for (const TrunkCand& btc : btrunks) {
                            NetState bcand;
                            if (!build_flipped_state(b, btc, bcand)) continue;
                            const std::size_t bmark = undo_.size();
                            change_begin(cx, b);
                            states_[static_cast<std::size_t>(b)] = std::move(bcand);
                            stamp_net(b, +1);
                            const int vb1 = via_len(b).first;
                            if (vb1 <= rem_via_budget && conflicts(b) == 0 &&
                                keeps_joined_pads(bi.joined, joined_pads(b))) {
                                placed = true;
                                rem_via_budget -= vb1;
                                vias_after_total += vb1;
                                break;
                            }
                            undo_to(cx, bmark);
                        }

                        // Attempt 2b: bounded reroute of blocker net (<= 6 connections) within strict via budget.
                        if (!placed && states_[static_cast<std::size_t>(b)].conns.size() <= 6 &&
                            total_expansions() < limit_exp) {
                            const std::size_t bmark = undo_.size();
                            change_begin(cx, b);
                            states_[static_cast<std::size_t>(b)].conns.clear();
                            const int max_b_vias = std::min(bi.vb0, rem_via_budget);
                            via_cost_ = saved_via_cost * 4.0;
                            hard_ = true;
                            pres_ = 0.0f;
                            penalised_ = false;
                            cx.forbid_vias = (max_b_vias == 0);
                            cx.wide_route = true;
                            cx.no_heur = false;
                            cx.no_track_layers = (max_b_vias == 0) ? foreign_pour_mask(b) : 0u;
                            cx.search_weight = kViaReduceWeight;
                            cx.exp_limit = kViaSwapBlockerExpLimit;
                            cx.via_budget = max_b_vias;
                            cx.must_join = &bi.joined;
                            cx.hcache_valid = false;
                            route_net(cx, b);
                            via_cost_ = saved_via_cost;
                            cx.forbid_vias = false;
                            cx.wide_route = false;
                            cx.no_track_layers = 0;
                            cx.search_weight = 0.0;
                            cx.exp_limit = 0;
                            cx.via_budget = -1;
                            cx.must_join = nullptr;
                            cx.hcache_valid = false;
                            stamp_net(b, +1);
                            const int vb1 = via_len(b).first;
                            if (states_[static_cast<std::size_t>(b)].routed >= bi.routed0 && vb1 <= rem_via_budget &&
                                conflicts(b) == 0 && keeps_joined_pads(bi.joined, joined_pads(b))) {
                                placed = true;
                                rem_via_budget -= vb1;
                                vias_after_total += vb1;
                            } else {
                                undo_to(cx, bmark);
                            }
                        }

                        if (!placed) {
                            all_resolved = false;
                            break;
                        }
                    }

                    if (all_resolved && vias_after_total < vias_before_total && clean_since(cx, mark) &&
                        keeps_joined_pads(joined_n, joined_pads(n))) {
                        bool all_joined = true;
                        for (const BlkInfo& bi : binfos) {
                            if (!keeps_joined_pads(bi.joined, joined_pads(bi.net))) {
                                all_joined = false;
                                break;
                            }
                        }
                        if (all_joined) {
                            undo_.resize(mark);
                            net_conflicts_[static_cast<std::size_t>(n)] = 0;
                            for (const BlkInfo& bi : binfos) net_conflicts_[static_cast<std::size_t>(bi.net)] = 0;
                            total_removed += vias_before_total - vias_after_total;
                            pass_removed += vias_before_total - vias_after_total;
                            ++flips_committed;
                            committed_one = true;
                            break;
                        }
                    }
                    undo_to(cx, mark);
                }
                if (!committed_one) break;
            }
        }
        if (pass_removed == 0) break;
    }

    via_cost_ = saved_via_cost;
    if (total_removed > 0) {
        note(res, "trunk layer-flip committed " + std::to_string(flips_committed) + " flips, removing " +
                      std::to_string(total_removed) + " vias");
    }
    return total_removed;
}

int GridRouter::reduce_layer_changes(RouteResult& res, const std::vector<int>& order) {
    // After clean-up's second chance, so a detour that completes a net cannot put a via pair back.
    // Plan item 66: skip through-via-only return-pair / layer-change rewrites when partial vias are
    // active so chosen per-transition padstacks and micro-via stack spacing stay intact.
    if (partial_vias_active_ || out_of_time()) return 0;
    // Negotiation history is stale once all tracks are legally placed: high history on
    // formerly-congested free cells breaks A* guidance and inflates via costs in via reduction.
    // Temporarily clear non-zero entries (via the 8x8 block summary) and restore them on exit.
    ScopedHistoryClear hist_guard(this);

    const long long start_exp = total_expansions();
    const long long budget =
        test_via_budget_ >= 0
            ? test_via_budget_
            : std::min(kViaReduceWorkCap,
                       std::max(kViaReduceWorkFloor,
                                static_cast<long long>(kViaReduceWorkShare * static_cast<double>(start_exp))));
    const long long limit_exp = start_exp + budget;
    // Cap via-pair removal at 45% of the work budget (with a small-board floor) so it removes
    // all easy return pairs without ever starving layer-change reroute (as happened on
    // multichannel_mixer after #112).
    const long long pair_limit = start_exp + std::min(budget, std::max(kViaPairWorkFloor, (budget * 45) / 100));
    phase("via pair removal");
    int removed = remove_return_pairs(res, order, pair_limit);
    if (out_of_time()) return removed;
    bool hit_budget = total_expansions() >= limit_exp;
    phase("layer-change reroute");
    if (!hit_budget) removed += reroute_layer_changes(res, order, limit_exp, hit_budget);
    if (nl_ == 2 && (board_2l_via_min_ || board_has_hybrid_pad_cluster_) && !out_of_time()) {
        removed += flip_connected_trunks(res, order, limit_exp);
    }
    if (hit_budget) note(res, "via reduction stopped at its work budget");
    return removed;
}

// Retry with the two shortest octilinear paths. Never alter another net.
// Check all tree edges before committing. Counts alone miss a broken branch.
bool retry_detour(const Board& board, RouteResult& result, int net, const RouterOptions& opt) {
    auto& route = result.nets.at(net);
    const auto& spec = board.nets.at(net);
    if (!opt.detour_retry || !opt.verify || !route.complete() || route.connections <= 0 ||
        route.connections_existing || route.fanout || route.wires.empty() ||
        std::find(opt.protected_nets.begin(), opt.protected_nets.end(), spec.name) != opt.protected_nets.end())
        return false;
    const auto same_net = [net](const auto& item) { return item.net == net; };
    if (std::any_of(board.fixed_wires.begin(), board.fixed_wires.end(), same_net) ||
        std::any_of(board.fixed_vias.begin(), board.fixed_vias.end(), same_net) ||
        std::any_of(board.planes.begin(), board.planes.end(), same_net)) return false;
    const auto before = connection_detours(board, result, net, opt);
    if (std::none_of(before.begin(), before.end(), [](const auto& r) { return r.flagged; }) ||
        std::any_of(before.begin(), before.end(), [](const auto& r) { return !r.routed_mm; }))
        return false;

    const auto accept = [&]() {
        const auto after = connection_detours(board, result, net, opt);
        bool better = false;
        for (std::size_t k = 0; k < before.size(); ++k) {
            const auto& a = before[k];
            const auto& b = after[k];
            if (!b.routed_mm || *b.routed_mm > *a.routed_mm || *b.vias > *a.vias) return false;
            if (a.flagged && (*b.routed_mm < *a.routed_mm - kZeroGap / 1000 || *b.vias < *a.vias))
                better = true;
        }
        return better && detail::verify_routes_raw(board, result, opt).empty();
    };
    const auto path = [](Vec2 a, Vec2 b, bool diagonal_first) {
        const Vec2 delta = b - a;
        const double d = std::min(std::abs(delta.x), std::abs(delta.y));
        const Vec2 diagonal{std::copysign(d, delta.x), std::copysign(d, delta.y)};
        const Vec2 bend = diagonal_first ? a + diagonal : b - diagonal;
        std::vector<Vec2> pts{a};
        if (norm(bend - a) > kZeroGap && norm(bend - b) > kZeroGap) pts.push_back(bend);
        pts.push_back(b);
        return pts;
    };

    // On an isolated two-pad net we can also remove the complete via chain.
    // Keep an existing layer and width. Do not extend a neck-down.
    const double width = route.wires.front().width;
    if (spec.pads.size() == 2 && !route.vias.empty() &&
        std::all_of(route.wires.begin(), route.wires.end(), [&](const auto& w) { return w.width == width; })) {
        const auto& a = board.pads[spec.pads[0]];
        const auto& b = board.pads[spec.pads[1]];
        const int layer = route.wires.front().layer;
        if (a.on_layer(layer) && b.on_layer(layer) && norm(a.pos - b.pos) > kZeroGap) {
            auto wires = std::move(route.wires);
            auto vias = std::move(route.vias);
            route.vias.clear();
            for (bool diagonal : {true, false}) {
                route.wires = {{layer, width, path(a.pos, b.pos, diagonal)}};
                if (accept()) return true;
            }
            route.wires = std::move(wires);
            route.vias = std::move(vias);
        }
    }

    // KiCad can report an open circuit when only the edges touch. Keep each
    // centreline junction, including contacts away from a pad or via centre.
    const auto touches = [](const std::vector<Vec2>& pts, const auto& distance) {
        for (std::size_t k = 1; k < pts.size(); ++k)
            if (distance(pts[k - 1], pts[k]) <= kZeroGap) return true;
        return false;
    };
    const auto on_path = [&](Vec2 point, const std::vector<Vec2>& pts) {
        return touches(pts, [&](Vec2 a, Vec2 b) { return dist_point_segment(point, a, b); });
    };
    int tried = 0;
    for (auto& wire : route.wires) {
        if (wire.pts.size() < 3 || norm(wire.pts.front() - wire.pts.back()) <= kZeroGap) continue;
        if (++tried > 8) break;  // bound repeat graph construction on large nets
        auto saved = std::move(wire.pts);
        const auto loses_contact = [&](const auto& distance) {
            return touches(saved, distance) && !touches(wire.pts, distance);
        };
        const auto loses_point = [&](Vec2 p) { return on_path(p, saved) && !on_path(p, wire.pts); };
        const auto loses_pad = [&](Vec2 centre, const Shape& shape) {
            return loses_point(centre) ||
                   loses_contact([&](Vec2 a, Vec2 b) { return dist_segment_shape(a, b, shape); });
        };
        const auto loses_branch = [&] {
            for (const auto& other : route.wires) {
                if (&other == &wire || other.layer != wire.layer) continue;
                for (Vec2 p : other.pts)
                    if (loses_point(p)) return true;
                for (Vec2 p : saved)
                    if (on_path(p, other.pts) && !on_path(p, wire.pts)) return true;
                for (std::size_t k = 1; k < other.pts.size(); ++k) {
                    if (loses_contact([&](Vec2 a, Vec2 b) {
                            return dist_segment_segment(a, b, other.pts[k - 1], other.pts[k]);
                        })) return true;
                }
            }
            for (const auto& v : route.vias) {
                if (v.padstack < 0 || static_cast<std::size_t>(v.padstack) >= board.vias.size()) continue;
                const auto& via = board.vias[v.padstack];
                if (effective_via_span(board, via).contains(wire.layer) &&
                    loses_pad(v.pos, Shape::circle(v.pos, via.diameter / 2))) return true;
            }
            for (int pi : spec.pads) {
                const auto& pad = board.pads[pi];
                for (const auto& c : pad.copper)
                    if ((c.layer < 0 || c.layer == wire.layer) && loses_pad(pad.pos, c.shape)) return true;
            }
            return false;
        };
        for (bool diagonal : {true, false}) {
            wire.pts = path(saved.front(), saved.back(), diagonal);
            if (!loses_branch() && accept()) return true;
        }
        wire.pts = std::move(saved);
    }
    return false;
}

void GridRouter::cleanup(RouteResult& res, const std::vector<int>& order) {
    const double cleanup_via_mult = (nl_ == 2 && board_2l_via_min_) ? 6.0 : 3.0;
    if (opt_.wide_batch) {
        const double saved_via_cost = via_cost_;
        via_cost_ = saved_via_cost * cleanup_via_mult;
        int improved = 0, vias_removed = 0;
        std::vector<int> all_cand;
        std::vector<std::pair<int, double>> old_vl(states_.size());  // by net
        for (int n : order) {
            const NetState& st = states_[n];
            if (st.conns.empty() || conflicts(n) > 0) continue;
            auto vl = via_len(n);
            if (vl.first == 0) continue;
            all_cand.push_back(n);
            old_vl[static_cast<std::size_t>(n)] = vl;
        }
        // One wave, or one for each group of soft keep-away partners (soft_keep_away_groups).
        for (const std::vector<int>& cand : soft_keep_away_groups(all_cand)) {
            if (out_of_time()) break;
            if (test_wave_hook_) test_wave_hook_("cleanup", cand);
            ++phase_open_.batches;
            phase_open_.batched_nets += static_cast<int>(cand.size());
            std::vector<NetState> old_states(cand.size());
            for (std::size_t k = 0; k < cand.size(); ++k) old_states[k] = states_[cand[k]];
            const long long e0 = cand.size() > 1 ? work_now().expansions : 0;
            auto run_cleanup_net = [&](std::size_t ti, std::size_t k) {
                Ctx& wcx = worker_ctx(ti);
                const int n = cand[k];
                wcx.concurrent = cand.size() > 1;
                wcx.clipped = false;
                wcx.clip_failed = false;
                mark_own_stamp(wcx, n, old_states[k]);
                route_net(wcx, n);
                clear_own_stamp(wcx);
                maybe_recycle_scratch(wcx);
                wcx.concurrent = false;
            };
            if (pool_->multi_domain() && cand.size() >= detail::kSpatialMinJobs) {
                auto dec = [&](int u, int& x, int& y) { x = node_x(u), y = node_y(u); };
                detail::run_spatial_wave(
                    *pool_, cand.size(), static_cast<double>(nx_), static_cast<double>(ny_),
                    [&](std::size_t k) {
                        const std::size_t n = static_cast<std::size_t>(cand[k]);
                        return detail::net_spatial_centroid(net_stamped_[n] != 0, net_box_[n], plans_[n].terms, nx_, ny_, dec);
                    },
                    [&](std::size_t k) { return plans_[static_cast<std::size_t>(cand[k])].hpwl; }, run_cleanup_net,
                    [&] { return out_of_time(); });
            } else {
                std::vector<std::size_t> cdisp(cand.size());
                std::iota(cdisp.begin(), cdisp.end(), std::size_t{0});
                std::stable_sort(cdisp.begin(), cdisp.end(), [&](std::size_t a, std::size_t b) {
                    return plans_[cand[a]].hpwl > plans_[cand[b]].hpwl;
                });
                pool_->run(
                    cand.size(), [&](std::size_t ti, std::size_t rk) { run_cleanup_net(ti, cdisp[rk]); },
                    [&] { return out_of_time(); }, WorkerPool::Deal::Spread, 0);
            }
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
                auto [v0, l0] = old_vl[static_cast<std::size_t>(n)];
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
    via_cost_ = saved_via_cost * cleanup_via_mult;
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

void GridRouter::widen_kept_pass(RouteResult& res) {
    if (raw_opt_.widen_kept.empty() || !input_ || out_of_time() || live_stop_requested()) return;
    WidenKeptOptions wopt;
    wopt.targets = raw_opt_.widen_kept;
    if (has_deadline_ || opt_.cancel || opt_.live_view || opt_.live_stop_source) {
        wopt.should_stop = [this]() { return out_of_time() || live_stop_requested(); };
    }
    res.widen_kept = widen_kept_copper(*input_, res, raw_opt_, wopt);
    for (const std::string& msg : res.widen_kept.notes) {
        note(res, msg);
    }
    if (res.widen_kept.segments_widened > 0) {
        note(res, "widen-kept widened " + std::to_string(res.widen_kept.segments_widened) + " of " +
                      std::to_string(res.widen_kept.segments_examined) + " segments (" +
                      std::to_string(res.widen_kept.remaining_thin_run_count) + " thin runs remain)");
    } else if (res.widen_kept.gate_rolled_back) {
        note(res, "widen-kept rolled back by ImprovementGate: " + res.widen_kept.gate_reason);
    }
}

}  // namespace kr::grid_router
