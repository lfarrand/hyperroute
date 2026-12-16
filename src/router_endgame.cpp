// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// The endgame after negotiation: settling conflicts, and the second chance.
// Part of GridRouter: see router_internal.hpp.
#include "router_internal.hpp"

namespace kr::grid_router {

void GridRouter::settle_conflicts(Ctx& cx, const std::vector<int>& order, EndgameTally& t) {
    if (opt_.profile_endgame || opt_.profile_residual) phase_open_.endgame_attempts.emplace();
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
        EndgameChoice* record = nullptr;
        if (phase_open_.endgame_attempts) {
            record = &phase_open_.endgame_attempts->emplace_back();
            record->net = worst;
            record->has_seed = has_seed;
        }
        const NetState saved = states_[worst];
        int obx[4];
        const bool had_box = net_widen_box(worst, obx);
        stamp_net(worst, -1);
        net_conflicts_[static_cast<std::size_t>(worst)] = 0;
        if (had_box) refresh_conflicts_near(worst, obx, nullptr);
        check_conflicts_before(worst);
        // Try a state; keep it if it introduces no conflict, else rip it up again.
        std::chrono::steady_clock::time_point seed_start;
        auto attempt = [&](auto&& build, std::optional<EndgameWork>* work = nullptr) {
            if (work) {
                const long long before = cx.expansions + cx.coarse_expansions;
                const auto start = std::chrono::steady_clock::now();
                build();
                const auto elapsed = std::chrono::steady_clock::now() - start;
                work->emplace(EndgameWork{std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed).count(),
                                          cx.expansions + cx.coarse_expansions - before});
                if (work == &record->seeded) {
                    seed_start = start;
                } else if (record->seeded) {
                    // Both timestamps precede their route calls. The master stamped, checked
                    // and undid the rejected seed before launching this fallback.
                    record->seed_to_fallback_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(start - seed_start).count();
                }
            } else {
                build();
            }
            stamp_net(worst, +1);
            if (!introduced_conflicts(worst, net_conflicts_)) return true;
            stamp_net(worst, -1);
            return false;
        };
        // 1. Keep the clean connections and reroute only the pads the conflicting ones
        //    joined; big nets (GND) then keep most of their routing.
        if (has_seed && !out_of_time() &&
            attempt([&] { route_net_from(cx, worst, seed, seed_pads); }, record ? &record->seeded : nullptr)) {
            if (record) record->kept = "seeded";
            ++t.partial;
            continue;
        }
        // 2. Reroute the whole net.
        if (!out_of_time() && attempt([&] { route_net(cx, worst); }, record ? &record->whole : nullptr)) {
            if (record) record->kept = "whole";
            continue;
        }
        // 3. Keep just the clean connections; their other pads stay unrouted.
        if (has_seed && attempt([&] { seed_state(worst, saved, seed, seed_pads); })) {
            if (record) record->kept = "trimmed";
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
    if (opt_.wide_batch) {
        constexpr std::size_t kPenalisedWave = 16;
        auto run_pass = [&](int pass, std::vector<int> cand) {
            const bool penalised = pass >= 2;
            for (int retry_round = 0; retry_round < 4 && !cand.empty(); ++retry_round) {
                if (out_of_time()) break;
                if (penalised && !extra_left()) break;
                struct CandSeed {
                    int net = -1;
                    bool has_seed = false;
                    std::vector<Conn> conns;
                    std::vector<uint8_t> pads;
                };
                std::vector<CandSeed> wave;
                wave.reserve(cand.size());
                for (int n : cand) {
                    if (states_[n].routed >= states_[n].connections) continue;
                    CandSeed cs;
                    cs.net = n;
                    if (pass == 0 || pass == 2) {
                        cs.has_seed = clean_seed(n, cs.conns, cs.pads, /*need_conflict=*/false);
                        if (!cs.has_seed) continue;
                    }
                    wave.push_back(std::move(cs));
                }
                if (wave.empty()) break;
                ++phase_open_.batches;
                phase_open_.batched_nets += static_cast<int>(wave.size());
                std::vector<NetState> old_states(wave.size());
                for (std::size_t k = 0; k < wave.size(); ++k) old_states[k] = states_[wave[k].net];
                if (penalised) {
                    hard_ = false;
                    pres_ = kPenalisedPres;
                    penalised_ = true;
                    want_clean_ = true;
                    extra_begin();
                }
                const long long e0 = wave.size() > 1 ? work_now().expansions : 0;
                auto run_sc_net = [&](std::size_t ti, std::size_t k) {
                    Ctx& wcx = worker_ctx(ti);
                    const int n = wave[k].net;
                    wcx.concurrent = wave.size() > 1;
                    wcx.clipped = false;
                    wcx.clip_failed = false;
                    mark_own_stamp(wcx, n, old_states[k]);
                    if (pass == 0 || pass == 2) route_net_from(wcx, n, wave[k].conns, wave[k].pads);
                    else route_net(wcx, n);
                    clear_own_stamp(wcx);
                    maybe_recycle_scratch(wcx);
                    wcx.concurrent = false;
                };
                if (pool_->multi_domain() && wave.size() >= detail::kSpatialMinJobs) {
                    auto dec = [&](int u, int& x, int& y) { x = node_x(u), y = node_y(u); };
                    detail::run_spatial_wave(
                        *pool_, wave.size(), static_cast<double>(nx_), static_cast<double>(ny_),
                        [&](std::size_t k) {
                            const std::size_t n = static_cast<std::size_t>(wave[k].net);
                            return detail::net_spatial_centroid(net_stamped_[n] != 0, net_box_[n], plans_[n].terms, nx_, ny_, dec);
                        },
                        [&](std::size_t k) { return plans_[static_cast<std::size_t>(wave[k].net)].hpwl; }, run_sc_net,
                        [&] { return out_of_time(); });
                } else {
                    std::vector<std::size_t> sdisp(wave.size());
                    std::iota(sdisp.begin(), sdisp.end(), std::size_t{0});
                    std::stable_sort(sdisp.begin(), sdisp.end(), [&](std::size_t a, std::size_t b) {
                        return plans_[wave[a].net].hpwl > plans_[wave[b].net].hpwl;
                    });
                    pool_->run(
                        wave.size(), [&](std::size_t ti, std::size_t rk) { run_sc_net(ti, sdisp[rk]); },
                        [&] { return out_of_time(); }, WorkerPool::Deal::Spread, 0);
                }
                commit_search_tables();
                if (wave.size() > 1) phase_open_.parallel_expansions += work_now().expansions - e0;
                if (penalised) {
                    hard_ = true;
                    pres_ = 0;
                    penalised_ = false;
                    want_clean_ = false;
                    extra_end();
                }
                std::vector<NetState> cand_states(wave.size());
                for (std::size_t k = 0; k < wave.size(); ++k) {
                    const int n = wave[k].net;
                    cand_states[k] = std::move(states_[n]);
                    states_[n] = std::move(old_states[k]);
                }
                struct ForbidJob {
                    std::size_t k = 0;
                    std::vector<int> barred;
                };
                std::vector<ForbidJob> fjobs;
                std::vector<int> retry;
                std::vector<std::array<int, 4>> accepted_boxes;
                auto collect_barred = [&](int net, std::vector<int>& dst) -> int {
                    begin_forbid(cx);
                    const int b = bar_reverse_conflicts(cx, net, net_conflicts_);
                    if (b > 0) {
                        for (const auto& c : states_[net].conns)
                            for (int node : c.nodes)
                                if (cx.forbid.get_idx(static_cast<std::size_t>(node)) == cx.forbid_gen)
                                    dst.push_back(node);
                    }
                    cx.forbid_on = false;
                    return b;
                };
                for (std::size_t k = 0; k < wave.size(); ++k) {
                    const int n = wave[k].net;
                    if (cand_states[k].routed <= states_[n].routed) continue;
                    NetState& st = states_[n];
                    NetState saved = st;
                    int obx[4];
                    const bool had_box = net_widen_box(n, obx);
                    stamp_net(n, -1);
                    const int saved_self_c = net_conflicts_[static_cast<std::size_t>(n)];
                    net_conflicts_[static_cast<std::size_t>(n)] = 0;
                    std::vector<std::pair<int, int>> saved_c;
                    if (had_box) refresh_conflicts_near(n, obx, &saved_c);
                    st = std::move(cand_states[k]);
                    stamp_net(n, +1);
                    const bool rev_only = penalised && conflicts(n) == 0;
                    if (!introduced_conflicts(n, net_conflicts_) || (penalised && keep_clean_part(n, saved))) {
                        if (penalised) ++t.penalised_wins;
                        if (had_box) accepted_boxes.push_back({obx[0], obx[1], obx[2], obx[3]});
                        int nbx[4];
                        if (net_widen_box(n, nbx)) accepted_boxes.push_back({nbx[0], nbx[1], nbx[2], nbx[3]});
                    } else {
                        int cbx[4];
                        const bool has_cbx = net_widen_box(n, cbx);
                        if (rev_only && extra_left() && !out_of_time()) {
                            ForbidJob fj;
                            fj.k = k;
                            if (collect_barred(n, fj.barred) > 0) fjobs.push_back(std::move(fj));
                        }
                        stamp_net(n, -1);
                        st = std::move(saved);
                        stamp_net(n, +1);
                        net_conflicts_[static_cast<std::size_t>(n)] = saved_self_c;
                        for (const auto& [o, prev] : saved_c) net_conflicts_[static_cast<std::size_t>(o)] = prev;
                        if (fjobs.empty() || fjobs.back().k != k) {
                            bool interfered = false;
                            if (has_cbx) {
                                for (const auto& abx : accepted_boxes)
                                    if (boxes_overlap(cbx, abx.data())) {
                                        interfered = true;
                                        break;
                                    }
                            }
                            if (interfered) retry.push_back(n);
                        }
                    }
                }
                for (int fr_round = 1; fr_round < detail::kForbidRounds && !fjobs.empty() && extra_left() && !out_of_time(); ++fr_round) {
                    const std::size_t fn = fjobs.size();
                    std::vector<NetState> f_old(fn);
                    for (std::size_t j = 0; j < fn; ++j) f_old[j] = states_[wave[fjobs[j].k].net];
                    hard_ = false;
                    pres_ = kPenalisedPres;
                    penalised_ = true;
                    want_clean_ = true;
                    extra_begin();
                    const long long fe0 = fn > 1 ? work_now().expansions : 0;
                    auto run_forbid_job = [&](std::size_t ti, std::size_t j) {
                        Ctx& wcx = worker_ctx(ti);
                        const std::size_t k = fjobs[j].k;
                        const int n = wave[k].net;
                        wcx.concurrent = fn > 1;
                        wcx.clipped = false;
                        wcx.clip_failed = false;
                        begin_forbid(wcx);
                        for (int node : fjobs[j].barred) wcx.forbid.mut_idx(static_cast<std::size_t>(node)) = wcx.forbid_gen;
                        wcx.forbid_any = true;
                        mark_own_stamp(wcx, n, f_old[j]);
                        if (pass == 2) route_net_from(wcx, n, wave[k].conns, wave[k].pads);
                        else route_net(wcx, n);
                        clear_own_stamp(wcx);
                        wcx.forbid_on = false;
                        maybe_recycle_scratch(wcx);
                        wcx.concurrent = false;
                    };
                    if (pool_->multi_domain() && fn >= detail::kSpatialMinJobs) {
                        auto dec = [&](int u, int& x, int& y) { x = node_x(u), y = node_y(u); };
                        detail::run_spatial_wave(
                            *pool_, fn, static_cast<double>(nx_), static_cast<double>(ny_),
                            [&](std::size_t j) {
                                const std::size_t n = static_cast<std::size_t>(wave[fjobs[j].k].net);
                                return detail::net_spatial_centroid(net_stamped_[n] != 0, net_box_[n], plans_[n].terms, nx_, ny_, dec);
                            },
                            [&](std::size_t j) { return plans_[static_cast<std::size_t>(wave[fjobs[j].k].net)].hpwl; },
                            run_forbid_job, [&] { return out_of_time(); });
                    } else {
                        std::vector<std::size_t> fdisp(fn);
                        std::iota(fdisp.begin(), fdisp.end(), std::size_t{0});
                        std::stable_sort(fdisp.begin(), fdisp.end(), [&](std::size_t a, std::size_t b) {
                            return plans_[wave[fjobs[a].k].net].hpwl > plans_[wave[fjobs[b].k].net].hpwl;
                        });
                        pool_->run(
                            fn, [&](std::size_t ti, std::size_t rk) { run_forbid_job(ti, fdisp[rk]); },
                            [&] { return out_of_time(); }, WorkerPool::Deal::Spread, 0);
                    }
                    commit_search_tables();
                    if (fn > 1) phase_open_.parallel_expansions += work_now().expansions - fe0;
                    hard_ = true;
                    pres_ = 0;
                    penalised_ = false;
                    want_clean_ = false;
                    extra_end();
                    t.forbid_retries += static_cast<int>(fn);
                    std::vector<NetState> f_cand(fn);
                    for (std::size_t j = 0; j < fn; ++j) {
                        const int n = wave[fjobs[j].k].net;
                        f_cand[j] = std::move(states_[n]);
                        states_[n] = std::move(f_old[j]);
                    }
                    std::vector<ForbidJob> next_fjobs;
                    for (std::size_t j = 0; j < fn; ++j) {
                        const std::size_t k = fjobs[j].k;
                        const int n = wave[k].net;
                        NetState& st = states_[n];
                        if (f_cand[j].routed <= st.routed) continue;
                        NetState saved = st;
                        int obx[4];
                        const bool had_box = net_widen_box(n, obx);
                        stamp_net(n, -1);
                        const int saved_self_c = net_conflicts_[static_cast<std::size_t>(n)];
                        net_conflicts_[static_cast<std::size_t>(n)] = 0;
                        std::vector<std::pair<int, int>> saved_c;
                        if (had_box) refresh_conflicts_near(n, obx, &saved_c);
                        st = std::move(f_cand[j]);
                        stamp_net(n, +1);
                        const bool rev_only = conflicts(n) == 0;
                        if (!introduced_conflicts(n, net_conflicts_) || keep_clean_part(n, saved)) {
                            ++t.penalised_wins;
                            continue;
                        }
                        bool more = false;
                        if (rev_only && fr_round + 1 < detail::kForbidRounds) {
                            more = collect_barred(n, fjobs[j].barred) > 0;
                        } else if (rev_only && fr_round + 1 == detail::kForbidRounds) {
                            ++t.forbid_exhausted;
                        }
                        stamp_net(n, -1);
                        st = std::move(saved);
                        stamp_net(n, +1);
                        net_conflicts_[static_cast<std::size_t>(n)] = saved_self_c;
                        for (const auto& [o, prev] : saved_c) net_conflicts_[static_cast<std::size_t>(o)] = prev;
                        if (more) next_fjobs.push_back(std::move(fjobs[j]));
                    }
                    fjobs.swap(next_fjobs);
                }
                cand.swap(retry);
            }
        };

        // Passes 0-1 (hard, unbudgeted): run all incomplete nets as a full wave per pass.
        // Passes 2-3 (penalised, budgeted): run in shortest-HPWL chunks of kPenalisedWave per pass
        // so pass 2 (cheap seeded detours) completes across all chunks before pass 3 (whole-net
        // detours), while checking extra_left() between chunks so blocked nets don't starve repair.
        std::vector<int> denied;
        bool starved = false;
        for (int pass = first_pass; pass < 4 && !starved; ++pass) {
            if (out_of_time()) break;
            const long long before_routed = total_routed();
            const bool penalised = pass >= 2;
            std::vector<int> all_cand;
            for (int n : order)
                if (states_[n].routed < states_[n].connections) all_cand.push_back(n);
            const std::size_t chunk_sz = penalised ? kPenalisedWave : all_cand.size();
            for (std::size_t off = 0; off < all_cand.size(); off += std::max<std::size_t>(1, chunk_sz)) {
                if (out_of_time()) break;
                if (penalised && !extra_left()) {
                    for (std::size_t k = off; k < all_cand.size(); ++k)
                        if (states_[all_cand[k]].routed < states_[all_cand[k]].connections) denied.push_back(all_cand[k]);
                    starved = true;
                    break;
                }
                const std::size_t end = std::min(all_cand.size(), off + chunk_sz);
                std::vector<int> chunk(all_cand.begin() + static_cast<std::ptrdiff_t>(off),
                                       all_cand.begin() + static_cast<std::ptrdiff_t>(end));
                run_pass(pass, std::move(chunk));
            }
            if (total_routed() > before_routed) maybe_checkpoint("second chance", pass + 1);
        }
        if (first_pass == 2 && !denied.empty()) {
            const long long reserve = starved_cleanup_reserve();
            if (reserve > 0) starved_clear_pass(cx, denied, t, reserve);
        }
        return;
    }

    std::vector<int> denied;
    for (std::size_t at = 0; at < order.size(); ++at) second_chance_net(cx, order, at, first_pass, t, -1, &denied);
    spec_finish();  // nothing started ahead outlives the phase
    if (first_pass == 2 && !denied.empty()) {
        const long long reserve = starved_cleanup_reserve();
        if (reserve > 0) starved_clear_pass(cx, denied, t, reserve);
    }
}

void GridRouter::second_chance_net(Ctx& cx, const std::vector<int>& order, std::size_t at, int first_pass, EndgameTally& t,
                                   int only_pass, std::vector<int>* denied) {
    const int n = order[at];
    NetState& st = states_[n];
    if (st.routed >= st.connections) return;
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
        if (only_pass >= 0) {
            // A replica runs one pass. The budget is the routing thread's to judge, at the
            // pass's turn.
            if (pass < only_pass) continue;
            if (pass > only_pass) break;
        } else if (pass >= 2) {
            if (!extra_left()) {
                budget_unit(n, pass, PhaseProfile::BudgetUnit::denied);
                if (denied) denied->push_back(n);
                break;
            }
            budget_unit(n, pass, PhaseProfile::BudgetUnit::admitted);
        }
        bool kept_now = false;
        // The pass is a unit of plan item 13: what follows it, if it keeps nothing, may be
        // tried ahead while it runs (router_speculate.cpp).
        const auto body = [&] {
            NetState saved = st;
            int obx[4];
            const bool had_box = net_widen_box(n, obx);
            stamp_net(n, -1);
            const int saved_self_c = net_conflicts_[static_cast<std::size_t>(n)];
            net_conflicts_[static_cast<std::size_t>(n)] = 0;
            std::vector<std::pair<int, int>> saved_c;
            if (had_box) refresh_conflicts_near(n, obx, &saved_c);
            check_conflicts_before(n);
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
            const bool clean = st.routed > saved.routed &&
                               (!introduced_conflicts(n, net_conflicts_) || (penalised && keep_clean_part(n, saved)));
            if (!clean) {
                stamp_net(n, -1);
                st = std::move(saved);
                stamp_net(n, +1);
                net_conflicts_[static_cast<std::size_t>(n)] = saved_self_c;
                for (const auto& [o, prev] : saved_c) net_conflicts_[static_cast<std::size_t>(o)] = prev;
            } else {
                kept_now = true;
                if (penalised) ++t.penalised_wins;
            }
        };
        if (only_pass >= 0) {
            body();
        } else {
            spec_unit(
                SpecKey{kSpecSecond, n, pass, first_pass},
                [&](std::vector<SpecKey>& out, std::size_t max) { predict_second(order, at, pass, has_seed, first_pass, out, max); },
                body);
        }
        if (kept_now) {
            kept = true;
            spec_drop_all();  // the board changed: nothing started ahead of this holds
        }
    }
}

bool GridRouter::keep_clean_part(int net, const NetState& saved) {
    std::vector<Conn> clean_conns;
    std::vector<uint8_t> clean_pads;
    if (!clean_seed(net, clean_conns, clean_pads, /*need_conflict=*/true)) return false;
    stamp_net(net, -1);
    seed_state(net, saved, clean_conns, clean_pads);
    stamp_net(net, +1);
    return states_[net].routed > saved.routed && !introduced_conflicts(net, net_conflicts_);
}

void GridRouter::starved_clear_pass(Ctx& cx, const std::vector<int>& nets, EndgameTally& t, long long reserve) {
    const long long start_exp = total_expansions();
    for (int n : nets) {
        bool won = false;
        for (;;) {
            if (out_of_time()) {
                if (won) ++t.penalised_wins;
                return;
            }
            if (total_expansions() - start_exp >= reserve) {
                if (won) ++t.penalised_wins;
                return;
            }
            NetState& st = states_[n];
            if (st.routed >= st.connections) break;
            std::vector<Conn> seed;
            std::vector<uint8_t> seed_pads;
            const bool has_seed = clean_seed(n, seed, seed_pads, /*need_conflict=*/false);
            NetState saved = st;
            int obx[4];
            const bool had_box = net_widen_box(n, obx);
            stamp_net(n, -1);
            const int saved_self_c = net_conflicts_[static_cast<std::size_t>(n)];
            net_conflicts_[static_cast<std::size_t>(n)] = 0;
            std::vector<std::pair<int, int>> saved_c;
            if (had_box) refresh_conflicts_near(n, obx, &saved_c);
            check_conflicts_before(n);

            hard_ = true;
            exact_hard_ = true;
            pres_ = 0.0f;
            penalised_ = false;
            want_clean_ = false;
            auto search = [&] {
                const long long left = reserve - (total_expansions() - start_exp);
                if (left <= 0 || out_of_time()) return false;
                cx.exp_limit = left;
                if (has_seed) route_net_from(cx, n, seed, seed_pads);
                else route_net(cx, n);
                return st.routed > saved.routed;
            };
            begin_forbid(cx);
            const detail::ForbidRun fr = detail::run_forbid_rounds(
                detail::kForbidRounds, search,
                [&] {
                    if (total_expansions() - start_exp >= reserve) return 0;
                    stamp_net(n, +1);
                    const int barred = bar_reverse_conflicts(cx, n, net_conflicts_);
                    stamp_net(n, -1);
                    return barred;
                },
                [&] { st = saved; });
            cx.forbid_on = false;
            cx.exp_limit = 0;
            exact_hard_ = false;
            t.forbid_retries += fr.barred_rounds;
            t.forbid_exhausted += fr.exhausted ? 1 : 0;

            stamp_net(n, +1);
            if (st.routed <= saved.routed || introduced_conflicts(n, net_conflicts_)) {
                stamp_net(n, -1);
                st = std::move(saved);
                stamp_net(n, +1);
                net_conflicts_[static_cast<std::size_t>(n)] = saved_self_c;
                for (const auto& [o, prev] : saved_c) net_conflicts_[static_cast<std::size_t>(o)] = prev;
                break;
            }
            won = true;
        }
        if (won) ++t.penalised_wins;
    }
}

bool GridRouter::clean_seed(int net, std::vector<Conn>& seed_conns, std::vector<uint8_t>& seed_pads, bool need_conflict,
                            const Ctx* cx) const {
    if (plans_[net].fanout) return false;  // independent stubs, not a tree
    const NetState& st = state_of(cx, net);
    const auto& terms = plans_[net].terms;
    const std::size_t np = terms.size(), nc = st.conns.size();
    std::vector<char> bad(nc, 0);
    std::size_t nbad = 0;
    for (std::size_t i = 0; i < nc; ++i)
        if (conn_conflicts(net, st.conns[i], nullptr, cx) > 0) {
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
    const bool scoped = [&] {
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
    }();
    if (opt_.self_check) {
        // The rule the scoped test stands for: no routed net, anywhere, has more conflicts than
        // it had before this net was put back.
        const bool self_bad = conflicts(net) > 0;
        bool rev = false;
        for (std::size_t o = 0; o < states_.size(); ++o)
            if (static_cast<int>(o) != net && !states_[o].conns.empty() && conflicts(static_cast<int>(o)) > before[o]) {
                rev = true;
                break;
            }
        const bool whole = self_bad || rev;
        ++self_.runs;
        if (whole != scoped) ++self_.introduced;
        // Plan item 40: a net accepted as forward-clean must put no other net into conflict.
        if (rev && !self_bad) {
            bool forward_clean = true;
            for (const auto& c : states_[net].conns)
                if (!conn_forward_clean(net, c)) {
                    forward_clean = false;
                    break;
                }
            if (forward_clean) ++self_.forward_reverse;
        }
    }
    return scoped;
}

void GridRouter::check_conflicts_before(int skip) const {
    if (!opt_.self_check) return;
    ++self_.runs;
    for (std::size_t o = 0; o < states_.size(); ++o)
        if (static_cast<int>(o) != skip && !states_[o].conns.empty() && net_conflicts_[o] != conflicts(static_cast<int>(o)))
            ++self_.conflict_counts;
}

std::array<int, 4> GridRouter::box_of(int net) const {
    std::array<int, 4> bx{nx_, ny_, -1, -1};
    for (const auto& c : states_[net].conns)
        for (int n : c.nodes) {
            const int x = node_x(n), y = node_y(n);
            bx = {std::min(bx[0], x), std::min(bx[1], y), std::max(bx[2], x), std::max(bx[3], y)};
        }
    return bx;
}

void GridRouter::check_maps() const {
    if (!opt_.self_check) return;
    ++self_.runs;
    const std::size_t cells = layer_cells_, nodes = cells * static_cast<std::size_t>(nl_);
    // 1. The occupancy maps, from scratch: every routed net stamped by distance, each cell once
    //    per net and per map, with no table and no shared mark.
    std::vector<uint16_t> exact(nodes, 0), margin(nodes, 0);
    std::vector<uint8_t> mark(nodes, 0);
    std::vector<std::size_t> touched;
    const double mc = m_ / g_;
    for (std::size_t net = 0; net < states_.size(); ++net) {
        const NetState& st = states_[net];
        if (st.conns.empty()) continue;
        const NetPlan& p = plans_[net];
        auto touch = [&](std::size_t i, std::size_t, int, int, bool is_exact) {
            if (mark[i] == 0) touched.push_back(i);
            if (!(mark[i] & 2)) ++margin[i];
            if (is_exact && !(mark[i] & 1)) ++exact[i];
            mark[i] |= is_exact ? 3 : 2;
        };
        for (const auto& c : st.conns)
            for (std::size_t k = 0; k < c.nodes.size(); ++k) {
                const int n = c.nodes[k];
                const int l = node_l(n), x = node_x(n), y = node_y(n);
                int nn = k + 1 < c.nodes.size() ? c.nodes[k + 1] : n;
                if (node_l(nn) != l) {  // a via: disk on its spanned layers (all layers for through vias)
                    double vr = p.via_stamp_r / g_;
                    int lo = 0, hi = nl_ - 1;
                    if (partial_vias_active_) {
                        const int ps = resolve_conn_via_padstack(static_cast<int>(net), c, k, l, node_l(nn));
                        const int pvi = p.partial_via_idx(ps);
                        if (pvi >= 0) {
                            const PartialViaInfo& pv = p.partial_vias[static_cast<std::size_t>(pvi)];
                            vr = pv.stamp_r / g_;
                            lo = pv.raw_span.from;
                            hi = pv.raw_span.to;
                        }
                    }
                    const double vx = 0.0;
                    const int r = std::min(detail::ceil_to_cell(vr + mc + vx), std::max(nx_, ny_));
                    for (int yy = std::max(0, y - r); yy <= std::min(ny_ - 1, y + r); ++yy)
                        for (int xx = std::max(0, x - r); xx <= std::min(nx_ - 1, x + r); ++xx) {
                            const double d = len2(xx - x, yy - y);
                            if (d > vr + mc + vx + 1e-9) continue;
                            const std::size_t cc = static_cast<std::size_t>(yy) * nx_ + static_cast<std::size_t>(xx);
                            for (int ll = lo; ll <= hi; ++ll) touch(static_cast<std::size_t>(ll) * cells + cc, cc, xx, yy, d <= vr + 1e-9);
                        }
                    if (is_stack_mid(c, k)) continue;
                    nn = n;
                }
                const bool narrow = c.narrow[k] || (k + 1 < c.nodes.size() && nn != n && c.narrow[k + 1]);
                const double rs = (narrow ? p.stamp_r_neck : p.stamp_r) / g_;
                const double tx = 0.0;
                stamp_segment_by_distance(l, x, y, node_x(nn), node_y(nn), rs, tx, touch);
            }
        for (std::size_t i : touched) mark[i] = 0;
        touched.clear();
    }
    for (std::size_t i = 0; i < nodes; ++i) self_.occupancy += (exact[i] != count_[i]) + (margin[i] != count_m_[i]);
    // 2. The 2D via maps and their 8x8 block counts, from the maps as they stand.
    std::vector<uint16_t> blk(blk_nz_.size(), 0), blk_m(blk_nz_m_.size(), 0);
    for (int y = 0; y < ny_; ++y)
        for (int x = 0; x < nx_; ++x) {
            const std::size_t c = static_cast<std::size_t>(y) * nx_ + static_cast<std::size_t>(x);
            uint16_t mx = 0, nz = 0;
            for (int l = 0; l < nl_; ++l) {
                mx = std::max(mx, count_[static_cast<std::size_t>(l) * cells + c]);
                nz = static_cast<uint16_t>(nz + (count_m_[static_cast<std::size_t>(l) * cells + c] != 0));
            }
            self_.site_maps += (site_occ_[c] != mx) + (site_m_nz_[c] != nz);
            if (mx != 0) ++blk[blk_idx(x, y)];
            if (nz != 0) ++blk_m[blk_idx(x, y)];
        }
    for (std::size_t b = 0; b < blk.size(); ++b) self_.site_maps += (blk[b] != blk_nz_[b]) + (blk_m[b] != blk_nz_m_[b]);
    // 3. Every routed net's box holds its nodes (the scoped tests reject by box) and net_stamped_ matches.
    std::vector<std::tuple<int32_t, int32_t, int32_t, int32_t, int8_t, int8_t, uint8_t, double, double>> exp_tracks;
    std::vector<std::tuple<int32_t, int32_t, int32_t, int32_t, int32_t, int32_t, uint8_t, double, double>> exp_longs;
    std::vector<std::tuple<int32_t, int32_t, int32_t, int32_t, double, double, double, double>> exp_vias;
    std::vector<std::tuple<int32_t, int32_t, int32_t, int32_t, int32_t, int32_t, int32_t, double, double, double, double>>
        exp_pvias;
    for (std::size_t net = 0; net < states_.size(); ++net) {
        const bool has = !states_[net].conns.empty();
        if ((net_stamped_[net] != 0) != has) ++self_.net_boxes;
        if (!has) {
            if (net_has_exact_items(net)) ++self_.net_boxes;
            continue;
        }
        const NetPlan& q = plans_[net];
        for (const auto& c : states_[net].conns) {
            const std::size_t sz = c.nodes.size();
            for (std::size_t j = 0; j < sz; ++j) {
                int ul, ux, uy;
                decode(c.nodes[j], ul, ux, uy);
                const bool o_via = j + 1 < sz && node_l(c.nodes[j + 1]) != ul;
                const bool has_seg = !o_via && j + 1 < sz;
                const bool nar = c.narrow[j] != 0 || (has_seg && c.narrow[j + 1] != 0);
                const double qhw = (nar ? w_def_ : q.w) * 0.5;
                if (o_via) {
                    if (partial_vias_active_) {
                        const PartialExactVia pev =
                            make_partial_exact_via(static_cast<int>(net), c, j, ux, uy, ul, is_stack_mid(c, j) ? 0.0 : qhw);
                        exp_pvias.emplace_back(pev.net, pev.l_from, pev.x, pev.y, pev.span_lo, pev.span_hi, pev.padstack,
                                               pev.vd_half, pev.drill, pev.qc, pev.qhw);
                    } else {
                        exp_vias.emplace_back(static_cast<int32_t>(net), ul, ux, uy, q.via_dia * 0.5, q.via_drill, q.c, qhw);
                    }
                } else if (has_seg) {
                    int vl, x2, y2;
                    decode(c.nodes[j + 1], vl, x2, y2);
                    const uint8_t fl = static_cast<uint8_t>(kExactSeg | (nar ? kExactNarrow : 0));
                    if (std::abs(x2 - ux) > 1 || std::abs(y2 - uy) > 1)
                        exp_longs.emplace_back(static_cast<int32_t>(net), ul, ux, uy, x2, y2, fl, qhw, q.c);
                    else
                        exp_tracks.emplace_back(static_cast<int32_t>(net), ul, ux, uy, static_cast<int8_t>(x2 - ux),
                                                static_cast<int8_t>(y2 - uy), fl, qhw, q.c);
                } else {
                    const uint8_t fl = nar ? kExactNarrow : 0;
                    exp_tracks.emplace_back(static_cast<int32_t>(net), ul, ux, uy, static_cast<int8_t>(0),
                                            static_cast<int8_t>(0), fl, qhw, q.c);
                }
            }
        }
        const std::array<int, 4> bx = box_of(static_cast<int>(net)), &kept = net_box_[net];
        if (bx[0] < kept[0] || bx[1] < kept[1] || bx[2] > kept[2] || bx[3] > kept[3]) ++self_.net_boxes;
    }
    // Verify the board-wide exact copper spatial index (plan item 40 / Step S1): bitmaps, bucket
    // placement, and exact multiset match against states_.
    std::vector<std::tuple<int32_t, int32_t, int32_t, int32_t, int8_t, int8_t, uint8_t, double, double>> got_tracks;
    std::vector<std::tuple<int32_t, int32_t, int32_t, int32_t, int32_t, int32_t, uint8_t, double, double>> got_longs;
    std::vector<std::tuple<int32_t, int32_t, int32_t, int32_t, double, double, double, double>> got_vias;
    std::size_t wide_counted = 0;
    const double def_hw = w_def_ * 0.5;
    for (int l = 0; l < nl_; ++l) {
        const std::size_t bbase = static_cast<std::size_t>(l) * exact_layer_buckets_;
        const std::size_t wbase = static_cast<std::size_t>(l) * exact_layer_words_;
        for (int by = 0; by < exact_by_; ++by)
            for (int bx = 0; bx < exact_bx_; ++bx) {
                const std::size_t bidx = bbase + static_cast<std::size_t>(by) * exact_bx_ + static_cast<std::size_t>(bx);
                const std::size_t widx = wbase + static_cast<std::size_t>(by) * exact_bw_ + static_cast<std::size_t>(bx >> 6);
                const uint64_t mask = uint64_t{1} << (bx & 63);
                const bool def_nonempty = !exact_def_buckets_[bidx].empty();
                if (def_nonempty != ((exact_def_bits_[widx] & mask) != 0)) ++self_.net_boxes;
                for (const auto& it : exact_def_buckets_[bidx]) {
                    if ((it.x >> exact_shift_) != bx || (it.y >> exact_shift_) != by) ++self_.net_boxes;
                    got_tracks.emplace_back(it.net, l, it.x, it.y, it.dx, it.dy, it.flags, def_hw, c_def_);
                }
                if (!exact_wide_buckets_.empty()) {
                    const bool wide_nonempty = !exact_wide_buckets_[bidx].empty();
                    if (wide_nonempty != ((exact_wide_bits_[widx] & mask) != 0)) ++self_.net_boxes;
                    wide_counted += exact_wide_buckets_[bidx].size();
                    for (const auto& it : exact_wide_buckets_[bidx]) {
                        if ((it.x >> exact_shift_) != bx || (it.y >> exact_shift_) != by) ++self_.net_boxes;
                        got_tracks.emplace_back(it.net, l, it.x, it.y, it.dx, it.dy, it.flags, it.qhw, it.qc);
                    }
                }
            }
        for (const auto& it : exact_long_tracks_[static_cast<std::size_t>(l)])
            got_longs.emplace_back(it.net, l, it.x, it.y, it.x2, it.y2, it.flags, it.qhw, it.qc);
    }
    if (wide_counted != exact_wide_count_) ++self_.net_boxes;
    for (int by = 0; by < exact_by_; ++by)
        for (int bx = 0; bx < exact_bx_; ++bx) {
            const std::size_t bidx = static_cast<std::size_t>(by) * exact_bx_ + static_cast<std::size_t>(bx);
            const bool nonempty = !exact_via_buckets_[bidx].empty();
            const bool bit = (exact_via_bits_[static_cast<std::size_t>(by) * exact_bw_ + static_cast<std::size_t>(bx >> 6)] &
                              (uint64_t{1} << (bx & 63))) != 0;
            if (nonempty != bit) ++self_.net_boxes;
            for (const auto& it : exact_via_buckets_[bidx]) {
                if ((it.x >> exact_shift_) != bx || (it.y >> exact_shift_) != by) ++self_.net_boxes;
                got_vias.emplace_back(it.net, it.l, it.x, it.y, it.qvd_half, it.qdrill, it.qc, it.qhw);
            }
        }
    std::sort(exp_tracks.begin(), exp_tracks.end());
    std::sort(got_tracks.begin(), got_tracks.end());
    std::sort(exp_longs.begin(), exp_longs.end());
    std::sort(got_longs.begin(), got_longs.end());
    std::sort(exp_vias.begin(), exp_vias.end());
    std::sort(got_vias.begin(), got_vias.end());
    if (partial_vias_active_) {
        std::vector<std::tuple<int32_t, int32_t, int32_t, int32_t, int32_t, int32_t, int32_t, double, double, double, double>>
            got_pvias;
        for (std::size_t ni = 0; ni < partial_exact_vias_by_net_.size(); ++ni) {
            for (const PartialExactVia& pev : partial_exact_vias_by_net_[ni]) {
                if (pev.net != static_cast<int32_t>(ni)) ++self_.net_boxes;
                got_pvias.emplace_back(pev.net, pev.l_from, pev.x, pev.y, pev.span_lo, pev.span_hi, pev.padstack,
                                       pev.vd_half, pev.drill, pev.qc, pev.qhw);
            }
        }
        std::sort(exp_pvias.begin(), exp_pvias.end());
        std::sort(got_pvias.begin(), got_pvias.end());
        if (exp_pvias != got_pvias) ++self_.net_boxes;
        std::vector<std::tuple<int32_t, int32_t, int32_t, int32_t, int32_t, int32_t, int32_t, double, double, double, double>>
            buck_pvias;
        for (std::size_t bi = 0; bi < partial_exact_via_buckets_.size(); ++bi) {
            const int by = static_cast<int>(bi / exact_bx_);
            const int bx = static_cast<int>(bi % exact_bx_);
            const bool bit = (partial_exact_via_bits_[static_cast<std::size_t>(by) * exact_bw_ + static_cast<std::size_t>(bx >> 6)] &
                              (uint64_t{1} << (bx & 63))) != 0;
            const auto& buck = partial_exact_via_buckets_[bi];
            if (bit != !buck.empty()) ++self_.net_boxes;
            for (const PartialExactVia& pev : buck) {
                buck_pvias.emplace_back(pev.net, pev.l_from, pev.x, pev.y, pev.span_lo, pev.span_hi, pev.padstack,
                                        pev.vd_half, pev.drill, pev.qc, pev.qhw);
            }
        }
        std::sort(buck_pvias.begin(), buck_pvias.end());
        if (exp_pvias != buck_pvias) ++self_.net_boxes;
    }
    if (exp_tracks != got_tracks || exp_longs != got_longs || exp_vias != got_vias) ++self_.net_boxes;
}

}  // namespace kr::grid_router
