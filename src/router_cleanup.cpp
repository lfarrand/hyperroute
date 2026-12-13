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
constexpr long long kViaPairExpLimit = 4000;
constexpr long long kViaConnExpLimit = 4000;
constexpr double kViaRerouteMult = 40.0;
constexpr std::size_t kWholeNetMaxConns = 6;
// Deterministic expansion budget for post-route via reduction (item 16: "Budget in expansions").
// Bounded as a share of the run's expansions prior to via reduction so no board exceeds the
// 5% work ceiling, with a floor for small synthetic boards.
constexpr long long kViaReduceWorkFloor = 40'000;
constexpr double kViaReduceWorkShare = 0.035;

int path_vias(const std::vector<int>& nodes, int layer_stride) {
    int v = 0;
    for (std::size_t k = 0; k + 1 < nodes.size(); ++k)
        if (nodes[k] / layer_stride != nodes[k + 1] / layer_stride) ++v;
    return v;
}

}  // namespace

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

bool GridRouter::remove_return_pairs(RouteResult& res, const std::vector<int>& order, long long limit_exp) {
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
            const bool capped = !found && cx.limit_hit;
            cx.forbid_vias = false;
            cx.no_track_layers = 0;
            cx.search_weight = 0.0;
            cx.exp_limit = 0;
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
        cx.no_track_layers = 0;
        cx.search_weight = 0.0;
        cx.exp_limit = 0;
        cx.hcache_valid = false;
        if (hit_budget) break;
    }
    if (improved > 0)
        note(res, "via-pair removal rerouted " + std::to_string(improved) + " stretches, removing " +
                      std::to_string(vias_removed) + " vias");
    return hit_budget;
}

bool GridRouter::split_without_conn(int net, int skip_ci, std::vector<int>& comp_a, std::vector<int>& comp_b) const {
    const NetPlan& p = plans_[net];
    const NetState& st = states_[net];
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
    std::unordered_map<int, int> owner;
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
    Ctx& cx = ctx_[0];
    const double saved_via_cost = via_cost_;
    const int layer_stride = nx_ * ny_;
    int considered = 0, improved = 0, vias_removed = 0;
    auto record = [&](int net, const char* mode, const char* outcome, int old_v, int new_v, long long e0, long long c0,
                      long long s0) {
        const long long exp = cx.expansions + cx.coarse_expansions - e0;
        const long long coarse = cx.coarse_expansions - c0;
        const long long srch = cx.searches - s0;
        phase_open_.via_attempts.push_back({b_.nets[net].name, mode, outcome, old_v, new_v, exp, coarse, srch});
        log(std::string("layer-reroute ") + b_.nets[net].name + " mode=" + mode + " outcome=" + outcome +
            " vias=" + std::to_string(old_v) + "->" + std::to_string(new_v) + " exp=" + std::to_string(exp) +
            " coarse=" + std::to_string(coarse) + " searches=" + std::to_string(srch));
    };

    // Tier 1: per-connection via removal. Each via-bearing connection is replaced between the
    // two tree components it joins, keeping every other connection of the net intact.
    for (int n : order) {
        if (out_of_time()) break;
        if (total_expansions() >= limit_exp) {
            hit_budget = true;
            break;
        }
        const NetPlan& plan = plans_[n];
        if (!plan.routable || plan.fanout || plan.via < 0) continue;
        NetState& st = states_[n];
        const int v0 = via_len(n).first;
        if (v0 == 0 || st.conns.empty() || conflicts(n) > 0) continue;
        const bool is_th = through_hole_only(n);
        const bool is_pair = has_return_pair(n);
        const bool few_vias = v0 >= 2 && v0 <= 8;
        if (!is_th && !is_pair && !few_vias) continue;

        bool net_counted = false;
        bool net_improved = false;
        const int nc = static_cast<int>(st.conns.size());
        for (int ci = 0; ci < nc; ++ci) {
            if (out_of_time()) break;
            if (total_expansions() >= limit_exp) {
                hit_budget = true;
                break;
            }
            if (static_cast<std::size_t>(ci) >= st.conns.size()) break;
            const int v_ci = path_vias(st.conns[static_cast<std::size_t>(ci)].nodes, layer_stride);
            if (v_ci == 0) continue;
            std::vector<int> comp_a, comp_b;
            if (!split_without_conn(n, ci, comp_a, comp_b)) continue;
            if (!net_counted) {
                ++considered;
                net_counted = true;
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
            for (int k = 0; k < static_cast<int>(st.conns.size()); ++k)
                if (k != ci) mark_own_vias(cx, n, st.conns[static_cast<std::size_t>(k)].nodes);

            uint32_t mask_a = 0, mask_b = 0;
            if (nl_ <= 32) {
                for (int u : comp_a) mask_a |= 1u << node_l(u);
                for (int u : comp_b) mask_b |= 1u << node_l(u);
            }
            const uint32_t common = mask_a & mask_b;
            const std::vector<int>& small_c = comp_a.size() <= comp_b.size() ? comp_a : comp_b;
            const std::vector<int>& large_c = comp_a.size() <= comp_b.size() ? comp_b : comp_a;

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
                    cx.forbid_vias = true;
                    cx.wide_route = true;
                    cx.no_track_layers = 0;
                    for (int l = 0; l < nl_; ++l)
                        if (!(common & (1u << l))) cx.no_track_layers |= 1u << l;
                    cx.search_weight = kViaReduceWeight;
                    cx.exp_limit = kViaConnExpLimit;
                    cx.hcache_valid = false;
                    found = route_connection(cx, n, src_l, dst_l, path);
                    const bool capped = !found && cx.limit_hit;
                    cx.forbid_vias = false;
                    cx.wide_route = false;
                    cx.no_track_layers = 0;
                    cx.search_weight = 0.0;
                    cx.exp_limit = 0;
                    cx.hcache_valid = false;
                    if (!found || path.size() < 2 || path_vias(path, layer_stride) >= v_ci) {
                        const int nv = found ? before - v_ci + path_vias(path, layer_stride) : before;
                        record(n, "conn_0via", !found ? (capped ? "cap_hit" : "no_path") : "no_via_drop", before, nv, e0, c0, s0);
                        found = false;
                    }
                }
            }
            if (!found && v_ci >= 2 && !out_of_time()) {
                if (total_expansions() >= limit_exp) {
                    hit_budget = true;
                } else {
                    mode_used = "conn_elev";
                    e0 = cx.expansions + cx.coarse_expansions;
                    c0 = cx.coarse_expansions;
                    s0 = cx.searches;
                    via_cost_ = saved_via_cost * kViaRerouteMult;
                    cx.forbid_vias = false;
                    cx.wide_route = true;
                    cx.no_track_layers = 0;
                    cx.search_weight = kViaReduceWeight;
                    cx.exp_limit = kViaConnExpLimit;
                    cx.hcache_valid = false;
                    found = route_connection(cx, n, small_c, large_c, path);
                    const bool capped = !found && cx.limit_hit;
                    via_cost_ = saved_via_cost;
                    cx.wide_route = false;
                    cx.search_weight = 0.0;
                    cx.exp_limit = 0;
                    cx.hcache_valid = false;
                    if (!found || path.size() < 2 || path_vias(path, layer_stride) >= v_ci) {
                        const int nv = found ? before - v_ci + path_vias(path, layer_stride) : before;
                        record(n, "conn_elev", !found ? (capped ? "cap_hit" : "no_path") : "no_via_drop", before, nv, e0, c0, s0);
                        found = false;
                    }
                }
            }
            if (!found) {
                clear_flag(cx, cx.marked_terms, kFlagTerm);
                clear_flag(cx, cx.marked_necks, kFlagNeck);
                clear_own_sites(cx);
                stamp_net(n, +1);
                for (const auto& [o, prev] : saved_c) net_conflicts_[static_cast<std::size_t>(o)] = prev;
                if (hit_budget) break;
                continue;
            }
            std::vector<uint8_t> narrow(path.size(), 0);
            if (plan.has_neck)
                for (std::size_t k = 0; k < path.size(); ++k) narrow[k] = in_neck(cx, path[k]) ? 1 : 0;
            clear_flag(cx, cx.marked_terms, kFlagTerm);
            clear_flag(cx, cx.marked_necks, kFlagNeck);
            clear_own_sites(cx);
            st.conns[static_cast<std::size_t>(ci)] = {std::move(path), std::move(narrow)};
            st.junctions.clear();
            for (const auto& c : st.conns) {
                if (c.nodes.empty()) continue;
                st.junctions.push_back(c.nodes.front());
                st.junctions.push_back(c.nodes.back());
            }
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
            net_improved = true;
            vias_removed += before - after;
            record(n, mode_used, "accepted", before, after, e0, c0, s0);
        }

        // Tier 2: small multi-connection through-hole nets that still have vias may drop them by
        // switching the whole tree's layer together (e.g. a 3-pad through-hole net moving to B.Cu).
        const int v_after_conn = via_len(n).first;
        if (!hit_budget && !out_of_time() && is_th && v_after_conn > 0 && st.conns.size() >= 2 &&
            st.conns.size() <= kWholeNetMaxConns) {
            if (!net_counted) {
                ++considered;
                net_counted = true;
            }
            auto try_whole = [&](bool forbid_vias, double mult) -> bool {
                if (total_expansions() >= limit_exp) {
                    hit_budget = true;
                    return false;
                }
                const char* mode = forbid_vias ? "whole_0via" : "whole_elev";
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
                via_cost_ = saved_via_cost * mult;
                cx.forbid_vias = forbid_vias;
                cx.wide_route = true;
                cx.search_weight = kViaReduceWeight;
                cx.exp_limit = kViaConnExpLimit;
                cx.via_budget = cur_v - 1;
                cx.must_join = &joined;
                cx.hcache_valid = false;
                route_net(cx, n);
                via_cost_ = saved_via_cost;
                cx.forbid_vias = false;
                cx.wide_route = false;
                cx.search_weight = 0.0;
                cx.exp_limit = 0;
                cx.via_budget = -1;
                cx.must_join = nullptr;
                cx.hcache_valid = false;
                stamp_net(n, +1);
                const int v1 = via_len(n).first;
                if (st.routed < saved.routed || v1 >= cur_v || introduced_conflicts(n, net_conflicts_) ||
                    !keeps_joined_pads(joined, joined_pads(n))) {
                    const char* why = st.routed < saved.routed                     ? "lost_connections"
                                      : v1 >= cur_v                                ? "no_via_drop"
                                      : !keeps_joined_pads(joined, joined_pads(n)) ? "lost_pad"
                                                                                   : "new_conflict";
                    record(n, mode, why, cur_v, v1, e0, c0, s0);
                    restore_stamped(n, std::move(saved), saved_c);
                    return false;
                }
                net_conflicts_[static_cast<std::size_t>(n)] = 0;
                net_improved = true;
                vias_removed += cur_v - v1;
                record(n, mode, "accepted", cur_v, v1, e0, c0, s0);
                return true;
            };
            bool ok = false;
            if (is_th) ok = try_whole(true, 1.0);
            if (!ok && !hit_budget && via_len(n).first >= 2) try_whole(false, kViaRerouteMult);
        }
        if (net_improved) ++improved;
        if (hit_budget) break;
    }
    via_cost_ = saved_via_cost;
    cx.forbid_vias = false;
    cx.wide_route = false;
    cx.search_weight = 0.0;
    cx.exp_limit = 0;
    cx.via_budget = -1;
    cx.must_join = nullptr;
    if (considered > 0)
        note(res, "layer-change reroute considered " + std::to_string(considered) + " nets, removed " +
                      std::to_string(vias_removed) + " vias on " + std::to_string(improved) + " nets");
    return vias_removed;
}

void GridRouter::reduce_layer_changes(RouteResult& res, const std::vector<int>& order) {
    // After clean-up's second chance, so a detour that completes a net cannot put a via pair back.
    if (out_of_time()) return;
    const long long start_exp = total_expansions();
    const long long budget =
        std::max(kViaReduceWorkFloor, static_cast<long long>(kViaReduceWorkShare * static_cast<double>(start_exp)));
    const long long limit_exp = start_exp + budget;
    phase("via pair removal");
    bool hit_budget = remove_return_pairs(res, order, limit_exp);
    if (out_of_time()) return;
    phase("layer-change reroute");
    if (!hit_budget) reroute_layer_changes(res, order, limit_exp, hit_budget);
    if (hit_budget) note(res, "via reduction stopped at its work budget");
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
