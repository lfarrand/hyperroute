// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// The endgame after negotiation: settling conflicts, and the second chance.
// Part of GridRouter: see router_internal.hpp.
#include "router_internal.hpp"

namespace kr::grid_router {

void GridRouter::settle_conflicts(Ctx& cx, const std::vector<int>& order, EndgameTally& t) {
    if ((opt_.parallel_endgame || opt_.rnd_decompose) && !spec_master_ && pool_) {
        settle_conflicts_parallel(cx, order, t);
        return;
    }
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
    if ((opt_.parallel_endgame || opt_.rnd_decompose) && !spec_master_ && pool_) {
        second_chance_parallel(cx, order, first_pass, t);
        return;
    }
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
                if (test_wave_hook_) {
                    std::vector<int> wave_nets;
                    for (const CandSeed& cs : wave) wave_nets.push_back(cs.net);
                    test_wave_hook_("second chance", wave_nets);
                }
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
            // The chunks, each one wave: soft keep-away partners never share one (soft_keep_away_groups).
            std::vector<std::vector<int>> chunks;
            for (std::size_t off = 0; off < all_cand.size(); off += std::max<std::size_t>(1, chunk_sz)) {
                const std::size_t end = std::min(all_cand.size(), off + chunk_sz);
                const std::vector<int> chunk(all_cand.begin() + static_cast<std::ptrdiff_t>(off),
                                             all_cand.begin() + static_cast<std::ptrdiff_t>(end));
                for (std::vector<int>& part : soft_keep_away_groups(chunk)) chunks.push_back(std::move(part));
            }
            for (std::size_t ci = 0; ci < chunks.size(); ++ci) {
                if (out_of_time()) break;
                if (penalised && !extra_left()) {
                    for (std::size_t cj = ci; cj < chunks.size(); ++cj)
                        for (int n : chunks[cj])
                            if (states_[n].routed < states_[n].connections) denied.push_back(n);
                    starved = true;
                    break;
                }
                run_pass(pass, std::move(chunks[ci]));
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

bool GridRouter::ov_introduced_conflicts(const Ctx& cx, int net, const std::vector<int>& base_conflicts,
                                         const std::vector<std::pair<int, int>>& refreshed) const {
    if (state_of(cx, net).conns.empty()) return false;
    if (conflicts_of(cx, net) > 0) return true;
    const auto& nb = net_box_of(&cx, net);
    int nbx[4] = {nb[0], nb[1], nb[2], nb[3]};
    if (!widen_box(nbx)) return false;
    for (std::size_t o = 0; o < states_.size(); ++o) {
        const int oi = static_cast<int>(o);
        if (oi == net || state_of(cx, oi).conns.empty()) continue;
        if (!boxes_overlap(net_box_of(&cx, oi).data(), nbx)) continue;
        int prev = base_conflicts[o];
        for (const auto& [rn, rc] : refreshed) {
            if (rn == oi) {
                prev = rc;
                break;
            }
        }
        const int now = prev == 0 ? conflicts_in(oi, nbx, &cx) : conflicts_of(cx, oi);
        if (now > prev) return true;
    }
    return false;
}

namespace {

template <class Router, class Ctx, class RepairOverlay, class SpecSeen, class SearchRec, std::size_t NCounts>
struct EndgameOverlayRun {
    bool completed = false;
    long long stamps = 0;
    long long conflict_calls = 0;
    uint32_t forbid_seq = 0;
    std::array<long long, NCounts> counts{};
    SearchRepeats rep;
    LegalityCounts legality;
    TargetFailureCounts target_failures;
    std::vector<SpecSeen> seen;
    std::vector<SearchRec> top;
};

}  // namespace

void GridRouter::settle_conflicts_parallel(Ctx& cx, const std::vector<int>& order, EndgameTally& t) {
    constexpr std::size_t kEndgameWaveMax = 32;
    if (opt_.profile_endgame || opt_.profile_residual) phase_open_.endgame_attempts.emplace();
    if (opt_.rnd_decompose) {
        ensure_rnd_decomp();
        phase_open_.rnd_regions = rnd_decomp_.tree.leaf_count;
        phase_open_.rnd_portals_placed = static_cast<int>(rnd_decomp_.portals.size());
    }

    net_conflicts_.assign(states_.size(), 0);
    std::vector<int> order_pos(states_.size(), static_cast<int>(order.size()));
    for (std::size_t i = 0; i < order.size(); ++i) {
        const int n = order[i];
        order_pos[static_cast<std::size_t>(n)] = static_cast<int>(i);
        if (!states_[static_cast<std::size_t>(n)].conns.empty())
            net_conflicts_[static_cast<std::size_t>(n)] = conflicts(n);
    }

    std::vector<int> net_leaf(states_.size(), -1);
    if (rnd_decomp_.activated) {
        for (const auto& nc : rnd_decomp_.nets) {
            if (nc.leaf_local && nc.net >= 0 && static_cast<std::size_t>(nc.net) < net_leaf.size())
                net_leaf[static_cast<std::size_t>(nc.net)] = nc.home_leaf;
        }
    }

    using OvStats = EndgameOverlayRun<GridRouter, Ctx, RepairOverlay, Ctx::SpecSeen, SearchRec, kSpecCountN>;
    struct EndgameTaskResult {
        OvStats stats;
        bool has_seed = false;
        uint8_t kept_kind = 3;  // 0=seeded, 1=whole, 2=trimmed, 3=removed
        NetState candidate;
        EndgameChoice choice;
    };

    auto eval_endgame_net = [&](Ctx& wcx, int n, bool want_profile) -> EndgameTaskResult {
        EndgameTaskResult out;
        if (!wcx.repair_ov) wcx.repair_ov = std::make_unique<RepairOverlay>();
        RepairOverlay& ov = *wcx.repair_ov;
        ov.init(states_.size(), static_cast<std::size_t>(blk_nx_) * static_cast<std::size_t>(blk_ny_));
        ov.hard = true;
        ov.pres = 0.0f;
        ov.penalised = false;
        ov.via_cost = -1.0;
        ov.epoch = 1;
        ov.base_total_routed = 0;
        ov.budget_rem = 0;
        ov.starved = false;
        ov.aborted = false;
        ov.inner_denials = 0;
        ov.attempts = ov.reroutes = ov.locked_rejects = ov.many_rejects = ov.barred_searches = 0;
        ov.stamps = ov.conflict_calls = 0;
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
        const bool prev_spec_record = wcx.spec_record, prev_concurrent = wcx.concurrent;
        const bool prev_clipped = wcx.clipped, prev_clip_failed = wcx.clip_failed;
        wcx.rep = {};
        wcx.legality = {};
        wcx.target_failures = {};
        wcx.spec_seen.clear();
        wcx.spec_top.clear();
        wcx.spec_record = true;
        wcx.concurrent = wcx.clipped = wcx.clip_failed = wcx.hcache_valid = false;
        wcx.heur_mono_valid = wcx.fheur_mono_valid = false;
        wcx.route_pad = -1;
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
                clear_flag(cx, cx.marked_terms, kFlagTerm);
                clear_flag(cx, cx.marked_necks, kFlagNeck);
                clear_flag(cx, cx.marked_goals, kFlagGoal);
                clear_flag(cx, cx.marked_targets, kFlagTarget);
                clear_own_sites(cx);
                cx.marks_net = -1;
                cx.goal_hash = 0;
                cx.forbid_on = false;
                cx.forbid_bars = 0;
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

        std::vector<Conn> seed;
        std::vector<uint8_t> seed_pads;
        const bool has_seed = clean_seed(n, seed, seed_pads, /*need_conflict=*/true, &wcx);
        out.has_seed = has_seed;
        out.choice.net = n;
        out.choice.has_seed = has_seed;
        const NetState saved = states_[static_cast<std::size_t>(n)];
        int obx[4];
        const bool had_box = net_widen_box(n, obx);
        ov_stamp_net(wcx, n, -1);

        std::vector<std::pair<int, int>> refreshed;
        if (had_box) {
            for (std::size_t o = 0; o < states_.size(); ++o) {
                const int oi = static_cast<int>(o);
                if (oi == n || net_conflicts_[o] == 0 || states_[o].conns.empty()) continue;
                if (!boxes_overlap(net_box_[o].data(), obx)) continue;
                const int now = conflicts_of(wcx, oi);
                if (now != net_conflicts_[o]) refreshed.emplace_back(oi, now);
            }
        }

        std::chrono::steady_clock::time_point seed_start{};
        auto attempt = [&](auto&& build, std::optional<EndgameWork>* work) -> bool {
            if (work) {
                const long long e0 = wcx.expansions + wcx.coarse_expansions;
                const auto s0 = std::chrono::steady_clock::now();
                build();
                const auto dt = std::chrono::steady_clock::now() - s0;
                work->emplace(EndgameWork{std::chrono::duration_cast<std::chrono::nanoseconds>(dt).count(),
                                          wcx.expansions + wcx.coarse_expansions - e0});
                if (work == &out.choice.seeded) seed_start = s0;
                else if (out.choice.seeded)
                    out.choice.seed_to_fallback_ns =
                        std::chrono::duration_cast<std::chrono::nanoseconds>(s0 - seed_start).count();
            } else {
                build();
            }
            ov_stamp_net(wcx, n, +1);
            if (!ov_introduced_conflicts(wcx, n, net_conflicts_, refreshed)) return true;
            ov_stamp_net(wcx, n, -1);
            return false;
        };

        bool accepted = false;
        if (test_endgame_worker_hook_) test_endgame_worker_hook_(n);
        if (has_seed && !out_of_time() &&
            attempt([&] { route_net_from(wcx, n, seed, seed_pads); }, want_profile ? &out.choice.seeded : nullptr)) {
            out.kept_kind = 0;
            out.choice.kept = "seeded";
            out.candidate = state_of(wcx, n);
            accepted = true;
        }
        if (!accepted && !out_of_time() &&
            attempt([&] { route_net(wcx, n); }, want_profile ? &out.choice.whole : nullptr)) {
            out.kept_kind = 1;
            out.choice.kept = "whole";
            out.candidate = state_of(wcx, n);
            accepted = true;
        }
        if (!accepted && has_seed) {
            auto build_trim = [&] {
                NetState& st = state_mut(wcx, n);
                st = saved;
                st.conns = seed;
                st.junctions.clear();
                for (const auto& c : seed) {
                    st.junctions.push_back(c.nodes.front());
                    st.junctions.push_back(c.nodes.back());
                }
                st.routed = routed_count(n, seed_pads);
                st.fate = 1;
            };
            if (attempt(build_trim, nullptr)) {
                out.kept_kind = 2;
                out.choice.kept = "trimmed";
                out.candidate = state_of(wcx, n);
                accepted = true;
            }
        }
        if (!accepted) {
            out.kept_kind = 3;
            out.choice.kept = "removed";
            out.candidate = saved;
            out.candidate.conns.clear();
            out.candidate.junctions.clear();
            out.candidate.routed = routed_count(n, {});
            out.candidate.fate = 2;
        }

        out.stats.completed = true;
        out.stats.stamps = ov.stamps;
        out.stats.conflict_calls = ov.conflict_calls;
        out.stats.forbid_seq = ov.forbid_seq;
        for (std::size_t i = 0; i < kSpecCountN; ++i) out.stats.counts[i] = wcx.*kSpecCounts[i];
        out.stats.rep = wcx.rep;
        out.stats.legality = wcx.legality;
        out.stats.target_failures = wcx.target_failures;
        out.stats.seen.swap(wcx.spec_seen);
        out.stats.top.swap(wcx.spec_top);
        return out;
    };

    const bool shuffled = opt_.pool_shuffle != 0;
    const bool want_profile = phase_open_.endgame_attempts.has_value();

    // A wave can skip a higher priority net if its copper overlaps another net in the wave.
    // Keep independent results until the serial rule selects their nets.
    std::map<int, EndgameTaskResult> pending;
    std::vector<uint8_t> deferred(states_.size(), 0);
    auto priority = [&](int a, int b) {
        const int ca = states_[a].connections, cb = states_[b].connections;
        if (ca != cb) return ca < cb;
        if (net_conflicts_[a] != net_conflicts_[b]) return net_conflicts_[a] > net_conflicts_[b];
        return order_pos[a] < order_pos[b];
    };
    for (int guard = 0; guard < 4 * static_cast<int>(order.size()) + 4; ++guard) {
        std::vector<int> cand;
        for (int n : order)
            if (net_conflicts_[static_cast<std::size_t>(n)] > 0) cand.push_back(n);
        if (cand.empty() || out_of_time()) break;

        std::stable_sort(cand.begin(), cand.end(), priority);

        // Deterministic thread-count-independent disjoint spatial / RND-region wave formation.
        std::vector<std::array<int, 4>> cand_boxes(cand.size());
        std::vector<uint8_t> cand_has_box(cand.size(), 0);
        for (std::size_t i = 0; i < cand.size(); ++i) {
            int bx[4] = {0, 0, -1, -1};
            if (net_widen_box(cand[i], bx)) {
                cand_boxes[i] = {bx[0], bx[1], bx[2], bx[3]};
                cand_has_box[i] = 1;
            }
        }

        std::vector<int> wave;
        std::vector<std::array<int, 4>> wave_boxes;
        std::vector<uint8_t> picked(cand.size(), 0);
        auto try_add = [&](std::size_t i) -> bool {
            if (picked[i] || wave.size() + pending.size() >= kEndgameWaveMax) return false;
            // Retry a stale result only at its turn. A soft keep-away rule can read distant copper.
            const int n = cand[i];
            if (i && (deferred[n] || pending.contains(n) || policy_.net_has_soft_keep_away(n))) return false;
            if (cand_has_box[i]) {
                for (const auto& wb : wave_boxes) {
                    if (boxes_overlap(cand_boxes[i].data(), wb.data())) return false;
                }
            }
            picked[i] = 1;
            wave.push_back(cand[i]);
            if (cand_has_box[i]) wave_boxes.push_back(cand_boxes[i]);
            return true;
        };

        try_add(0);
        if (rnd_decomp_.activated && rnd_decomp_.tree.leaf_count > 1) {
            std::vector<uint8_t> leaf_used(static_cast<std::size_t>(rnd_decomp_.tree.leaf_count), 0);
            const int lf0 = net_leaf[static_cast<std::size_t>(cand[0])];
            if (lf0 >= 0) leaf_used[static_cast<std::size_t>(lf0)] = 1;
            for (std::size_t i = 1; i < cand.size() && wave.size() < kEndgameWaveMax; ++i) {
                const int lf = net_leaf[static_cast<std::size_t>(cand[i])];
                if (lf >= 0 && !leaf_used[static_cast<std::size_t>(lf)] && try_add(i))
                    leaf_used[static_cast<std::size_t>(lf)] = 1;
            }
        }
        for (std::size_t i = 1; i < cand.size() && wave.size() < kEndgameWaveMax; ++i) try_add(i);

        std::vector<EndgameTaskResult> results(wave.size());
        if (wave.size() == 1) {
            results[0] = eval_endgame_net(cx, wave[0], want_profile);
        } else {
            auto run_k = [&](std::size_t ti, std::size_t k) {
                Ctx& wcx = worker_ctx(ti);
                results[k] = eval_endgame_net(wcx, wave[k], want_profile);
            };
            std::vector<std::size_t> disp(wave.size());
            std::iota(disp.begin(), disp.end(), std::size_t{0});
            std::stable_sort(disp.begin(), disp.end(), [&](std::size_t a, std::size_t b) {
                return plans_[static_cast<std::size_t>(wave[a])].hpwl > plans_[static_cast<std::size_t>(wave[b])].hpwl;
            });
            pool_->run(
                wave.size(), [&](std::size_t ti, std::size_t rk) { run_k(ti, disp[rk]); },
                [&] { return out_of_time(); }, WorkerPool::Deal::Spread,
                shuffled
                    ? opt_.pool_shuffle + 0x9E3779B97F4A7C15ull * static_cast<std::uint64_t>(pool_->tasks_run() + 1)
                    : 0);
        }

        ++phase_open_.batches;
        phase_open_.batched_nets += static_cast<int>(wave.size());
        ++phase_open_.parallel_endgame_waves;
        phase_open_.parallel_endgame_nets += static_cast<int>(wave.size());

        long long wave_exp = 0;
        for (std::size_t k = 0; k < wave.size(); ++k) {
            OvStats& s = results[k].stats;
            if (!s.completed) continue;
            for (std::size_t i = 0; i < kSpecCountN; ++i) cx.*kSpecCounts[i] += s.counts[i];
            wave_exp += s.counts[0] + s.counts[4];
            cx.rep += s.rep;
            cx.legality += s.legality;
            cx.target_failures += s.target_failures;
            for (const auto& e : s.seen) {
                detail::SearchKey kx, kc;
                const uint32_t fg = e.forbid_on ? (repair_forbid_base_ + e.forbid_seq) : 0;
                key_finish(e.pre, e.net, e.forbid_on, fg, e.forbid_bars, e.win[0], e.win[1], e.win[2], e.win[3], kx, kc);
                note_seen(cx, kx, kc, seen_exact_.find(kx), seen_content_.find(kc), e.found, e.expansions);
            }
            repair_forbid_base_ += s.forbid_seq;
            if (opt_.profile_searches > 0)
                for (const auto& rec : s.top) keep_top(cx.top, rec, static_cast<std::size_t>(opt_.profile_searches));
            stamps_ += s.stamps;
            conflict_calls_ += s.conflict_calls;
            pending.emplace(wave[k], std::move(results[k]));
        }
        if (wave.size() > 1) phase_open_.parallel_expansions += wave_exp;

        while (!pending.empty()) {
            // Each commit can change the priority of other nets or clear their conflicts.
            int n = -1;
            for (int other : cand)
                if (net_conflicts_[other] > 0 && (n < 0 || priority(other, n))) n = other;
            auto task = pending.extract(n);
            if (task.empty()) break;
            EndgameTaskResult& r = task.mapped();

            const NetState saved = states_[static_cast<std::size_t>(n)];
            int obx[4];
            const bool had_box = net_widen_box(n, obx);
            const int saved_self_c = net_conflicts_[static_cast<std::size_t>(n)];
            std::vector<std::pair<int, int>> saved_c;
            stamp_net(n, -1);
            net_conflicts_[static_cast<std::size_t>(n)] = 0;
            if (had_box) refresh_conflicts_near(n, obx, &saved_c);
            check_conflicts_before(n);

            states_[static_cast<std::size_t>(n)] = std::move(r.candidate);
            stamp_net(n, +1);
            if (!introduced_conflicts(n, net_conflicts_)) {
                ++t.resolved;
                if (r.kept_kind == 0) ++t.partial;
                else if (r.kept_kind == 2) ++t.trimmed;
                else if (r.kept_kind == 3) ++t.clashes;
                if (phase_open_.endgame_attempts) phase_open_.endgame_attempts->push_back(std::move(r.choice));

                // A search can miss a path that the previous commit opened. Check all search
                // windows and the original seed against both the old and the new stamp.
                int nbx[4];
                const bool has_box = net_widen_box(n, nbx);
                auto changed = [&](const int* box) {
                    return (had_box && boxes_overlap(box, obx)) || (has_box && boxes_overlap(box, nbx));
                };
                std::erase_if(pending, [&](const auto& entry) {
                    const int other = entry.first;
                    if (!net_conflicts_[other]) return true;
                    const auto& reads = entry.second.stats.seen;
                    if (!changed(net_box_[other].data()) &&
                        std::none_of(reads.begin(), reads.end(), [&](const auto& e) { return changed(e.win); }))
                        return false;
                    deferred[other] = 1;
                    ++phase_open_.parallel_endgame_conflicts_deferred;
                    return true;
                });
            } else {
                stamp_net(n, -1);
                states_[static_cast<std::size_t>(n)] = std::move(saved);
                stamp_net(n, +1);
                net_conflicts_[static_cast<std::size_t>(n)] = saved_self_c;
                for (const auto& [o, prev] : saved_c) net_conflicts_[static_cast<std::size_t>(o)] = prev;
                ++phase_open_.parallel_endgame_conflicts_deferred;
                deferred[n] = 1;
                break;
            }
        }
    }

    // Post-cancellation / deadline safety sweep: trim or remove any remaining conflicting nets
    // with zero A* searches so the board always exits settle_conflicts 100% violation-free.
    for (int n : order) {
        if (net_conflicts_[static_cast<std::size_t>(n)] == 0) continue;
        ++t.resolved;
        std::vector<Conn> seed;
        std::vector<uint8_t> seed_pads;
        const bool has_seed = clean_seed(n, seed, seed_pads);
        const NetState saved = states_[static_cast<std::size_t>(n)];
        int obx[4];
        const bool had_box = net_widen_box(n, obx);
        stamp_net(n, -1);
        net_conflicts_[static_cast<std::size_t>(n)] = 0;
        if (had_box) refresh_conflicts_near(n, obx, nullptr);
        if (has_seed) {
            seed_state(n, saved, seed, seed_pads);
            stamp_net(n, +1);
            if (!introduced_conflicts(n, net_conflicts_)) {
                ++t.trimmed;
                states_[static_cast<std::size_t>(n)].fate = 1;
                continue;
            }
            stamp_net(n, -1);
        }
        ++t.clashes;
        states_[static_cast<std::size_t>(n)] = saved;
        states_[static_cast<std::size_t>(n)].conns.clear();
        states_[static_cast<std::size_t>(n)].junctions.clear();
        states_[static_cast<std::size_t>(n)].routed = routed_count(n, {});
        states_[static_cast<std::size_t>(n)].fate = 2;
    }
}

void GridRouter::second_chance_parallel(Ctx& cx, const std::vector<int>& order, int first_pass, EndgameTally& t) {
    constexpr std::size_t kHardWave = 32;
    constexpr std::size_t kPenalisedWave = 16;

    if (opt_.rnd_decompose) {
        ensure_rnd_decomp();
        phase_open_.rnd_regions = rnd_decomp_.tree.leaf_count;
        phase_open_.rnd_portals_placed = static_cast<int>(rnd_decomp_.portals.size());
    }

    std::vector<int> net_leaf(states_.size(), -1);
    if (rnd_decomp_.activated) {
        for (const auto& nc : rnd_decomp_.nets) {
            if (nc.leaf_local && nc.net >= 0 && static_cast<std::size_t>(nc.net) < net_leaf.size())
                net_leaf[static_cast<std::size_t>(nc.net)] = nc.home_leaf;
        }
    }

    using OvStats = EndgameOverlayRun<GridRouter, Ctx, RepairOverlay, Ctx::SpecSeen, SearchRec, kSpecCountN>;
    struct ScTaskResult {
        OvStats stats;
        NetState candidate;
    };

    auto eval_sc_net = [&](Ctx& wcx, int n, bool penalised, bool from_seed, const std::vector<Conn>& seed_conns,
                           const std::vector<uint8_t>& seed_pads, const std::vector<int>& barred) -> ScTaskResult {
        ScTaskResult out;
        if (!wcx.repair_ov) wcx.repair_ov = std::make_unique<RepairOverlay>();
        RepairOverlay& ov = *wcx.repair_ov;
        ov.init(states_.size(), static_cast<std::size_t>(blk_nx_) * static_cast<std::size_t>(blk_ny_));
        ov.hard = !penalised;
        ov.pres = penalised ? kPenalisedPres : 0.0f;
        ov.penalised = penalised;
        ov.via_cost = -1.0;
        ov.epoch = 1;
        ov.base_total_routed = 0;
        ov.budget_rem = 0;
        ov.starved = ov.aborted = false;
        ov.inner_denials = 0;
        ov.attempts = ov.reroutes = ov.locked_rejects = ov.many_rejects = ov.barred_searches = 0;
        ov.stamps = ov.conflict_calls = 0;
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
        const bool prev_spec_record = wcx.spec_record, prev_concurrent = wcx.concurrent;
        const bool prev_clipped = wcx.clipped, prev_clip_failed = wcx.clip_failed;
        wcx.rep = {};
        wcx.legality = {};
        wcx.target_failures = {};
        wcx.spec_seen.clear();
        wcx.spec_top.clear();
        wcx.spec_record = true;
        wcx.concurrent = wcx.clipped = wcx.clip_failed = wcx.hcache_valid = false;
        wcx.heur_mono_valid = wcx.fheur_mono_valid = false;
        wcx.route_pad = -1;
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
                clear_flag(cx, cx.marked_terms, kFlagTerm);
                clear_flag(cx, cx.marked_necks, kFlagNeck);
                clear_flag(cx, cx.marked_goals, kFlagGoal);
                clear_flag(cx, cx.marked_targets, kFlagTarget);
                clear_own_sites(cx);
                cx.marks_net = -1;
                cx.goal_hash = 0;
                cx.forbid_on = false;
                cx.forbid_bars = 0;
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

        ov_stamp_net(wcx, n, -1);
        if (!barred.empty()) {
            begin_forbid(wcx);
            for (int node : barred) wcx.forbid.mut_idx(static_cast<std::size_t>(node)) = wcx.forbid_gen;
            wcx.forbid_any = true;
        }
        if (from_seed) route_net_from(wcx, n, seed_conns, seed_pads);
        else route_net(wcx, n);
        out.candidate = state_of(wcx, n);
        out.stats.completed = true;
        out.stats.stamps = ov.stamps;
        out.stats.conflict_calls = ov.conflict_calls;
        out.stats.forbid_seq = ov.forbid_seq;
        for (std::size_t i = 0; i < kSpecCountN; ++i) out.stats.counts[i] = wcx.*kSpecCounts[i];
        out.stats.rep = wcx.rep;
        out.stats.legality = wcx.legality;
        out.stats.target_failures = wcx.target_failures;
        out.stats.seen.swap(wcx.spec_seen);
        out.stats.top.swap(wcx.spec_top);
        return out;
    };

    auto replay_sc_stats = [&](OvStats& s) -> long long {
        for (std::size_t i = 0; i < kSpecCountN; ++i) cx.*kSpecCounts[i] += s.counts[i];
        cx.rep += s.rep;
        cx.legality += s.legality;
        cx.target_failures += s.target_failures;
        for (const auto& e : s.seen) {
            detail::SearchKey kx, kc;
            const uint32_t fg = e.forbid_on ? (repair_forbid_base_ + e.forbid_seq) : 0;
            key_finish(e.pre, e.net, e.forbid_on, fg, e.forbid_bars, e.win[0], e.win[1], e.win[2], e.win[3], kx, kc);
            note_seen(cx, kx, kc, seen_exact_.find(kx), seen_content_.find(kc), e.found, e.expansions);
        }
        repair_forbid_base_ += s.forbid_seq;
        if (opt_.profile_searches > 0)
            for (const auto& rec : s.top) keep_top(cx.top, rec, static_cast<std::size_t>(opt_.profile_searches));
        stamps_ += s.stamps;
        conflict_calls_ += s.conflict_calls;
        return s.counts[0] + s.counts[4];
    };

    auto net_approx_box = [&](int n) -> std::array<int, 4> {
        int x0 = nx_, y0 = ny_, x1 = -1, y1 = -1;
        const auto& nb = net_box_[static_cast<std::size_t>(n)];
        if (nb[2] >= nb[0]) {
            x0 = nb[0];
            y0 = nb[1];
            x1 = nb[2];
            y1 = nb[3];
        }
        for (const auto& ts : plans_[static_cast<std::size_t>(n)].terms)
            for (int u : ts) {
                x0 = std::min(x0, node_x(u));
                y0 = std::min(y0, node_y(u));
                x1 = std::max(x1, node_x(u));
                y1 = std::max(y1, node_y(u));
            }
        int ubx[4] = {x0, y0, x1, y1};
        if (widen_box(ubx)) return {ubx[0], ubx[1], ubx[2], ubx[3]};
        return {0, 0, -1, -1};
    };

    const bool shuffled = opt_.pool_shuffle != 0;

    std::vector<int> denied;
    std::vector<uint8_t> denied_seen(states_.size(), 0);
    auto record_denied = [&](int n, int unit_pass) {
        if (states_[static_cast<std::size_t>(n)].routed >= states_[static_cast<std::size_t>(n)].connections) return;
        if (denied_seen[static_cast<std::size_t>(n)]) return;
        denied_seen[static_cast<std::size_t>(n)] = 1;
        budget_unit(n, unit_pass, PhaseProfile::BudgetUnit::denied);
        denied.push_back(n);
    };
    bool starved = false;

    auto run_sc_batch = [&](int pass, std::vector<int> cand) {
        const bool penalised = pass >= 2;
        const bool from_seed = (pass == 0 || pass == 2);
        struct CandSeed {
            int net = -1;
            std::array<int, 4> box{};
            bool parallel = false;
            std::vector<Conn> conns;
            std::vector<uint8_t> pads;
            std::vector<int> barred;
        };
        std::vector<CandSeed> reverse;
        int round = 0;
        while (!cand.empty() || !reverse.empty()) {
            if (out_of_time()) break;
            if (penalised && !extra_left()) {
                for (const auto& task : reverse) record_denied(task.net, pass);
                for (int n : cand) record_denied(n, pass);
                starved = true;
                break;
            }

            // Finish all reverse retries before the next batch of spatial collisions.
            // Each round sees the copper committed by the entire preceding round.
            std::vector<CandSeed> batch;
            if (!reverse.empty()) {
                batch.swap(reverse);
                ++round;
            } else {
                round = 0;
                batch.reserve(cand.size());
                for (int n : cand) {
                    if (states_[n].routed >= states_[n].connections) continue;
                    CandSeed cs;
                    cs.net = n;
                    if (from_seed && !clean_seed(n, cs.conns, cs.pads, /*need_conflict=*/false)) continue;
                    cs.box = net_approx_box(n);
                    batch.push_back(std::move(cs));
                }
                cand.clear();
            }
            if (batch.empty()) break;

            if (penalised) {
                hard_ = false;
                pres_ = kPenalisedPres;
                penalised_ = true;
                want_clean_ = true;
            }
            // The spatial waves share one copper snapshot. A commit between waves can close
            // a path before a higher priority net tries it.
            std::vector<ScTaskResult> results(batch.size());
            const std::size_t cap = penalised ? kPenalisedWave : kHardWave;
            std::vector<uint8_t> used(batch.size(), 0);
            std::size_t remaining = batch.size();
            while (remaining && !out_of_time()) {
                std::vector<std::size_t> wave;
                auto add_disjoint = [&](std::size_t i) {
                    if (used[i]) return false;
                    const auto& box = batch[i].box;
                    if (box[2] >= box[0]) {
                        for (std::size_t k : wave) {
                            const auto& other = batch[k].box;
                            if (other[2] >= other[0] && boxes_overlap(box.data(), other.data())) return false;
                        }
                    }
                    used[i] = 1;
                    --remaining;
                    wave.push_back(i);
                    return true;
                };
                if (rnd_decomp_.activated && rnd_decomp_.tree.leaf_count > 1) {
                    std::vector<uint8_t> leaf_used(static_cast<std::size_t>(rnd_decomp_.tree.leaf_count), 0);
                    for (std::size_t i = 0; i < batch.size() && wave.size() < cap; ++i) {
                        const int lf = net_leaf[static_cast<std::size_t>(batch[i].net)];
                        if (lf >= 0 && !leaf_used[lf] && add_disjoint(i)) leaf_used[lf] = 1;
                    }
                }
                for (std::size_t i = 0; i < batch.size() && wave.size() < cap; ++i) add_disjoint(i);

                ++phase_open_.batches;
                phase_open_.batched_nets += static_cast<int>(wave.size());
                ++phase_open_.parallel_endgame_waves;
                phase_open_.parallel_endgame_nets += static_cast<int>(wave.size());
                auto run_k = [&](Ctx& wcx, std::size_t k) {
                    auto& task = batch[k];
                    task.parallel = wave.size() > 1;
                    results[k] = eval_sc_net(wcx, task.net, penalised, from_seed, task.conns, task.pads, task.barred);
                };
                if (wave.size() == 1) {
                    run_k(cx, wave.front());
                    continue;
                }
                std::stable_sort(wave.begin(), wave.end(), [&](std::size_t a, std::size_t b) {
                    return plans_[static_cast<std::size_t>(batch[a].net)].hpwl >
                           plans_[static_cast<std::size_t>(batch[b].net)].hpwl;
                });
                pool_->run(
                    wave.size(), [&](std::size_t ti, std::size_t rk) { run_k(worker_ctx(ti), wave[rk]); },
                    [&] { return out_of_time(); }, WorkerPool::Deal::Spread,
                    shuffled ? opt_.pool_shuffle +
                                   0x9E3779B97F4A7C15ull * static_cast<std::uint64_t>(pool_->tasks_run() + 1)
                             : 0);
            }
            if (penalised) {
                hard_ = true;
                pres_ = 0.0f;
                penalised_ = false;
                want_clean_ = false;
            }

            // Replay the work and commit in the original batch order, independent of dispatch.
            for (std::size_t k = 0; k < batch.size(); ++k) {
                if (!results[k].stats.completed) continue;
                if (penalised) {
                    budget_unit(batch[k].net, pass, PhaseProfile::BudgetUnit::admitted);
                    extra_begin();
                }
                const long long expansions = replay_sc_stats(results[k].stats);
                if (batch[k].parallel) phase_open_.parallel_expansions += expansions;
                if (round > 0) ++t.forbid_retries;
                if (penalised) extra_end();
            }

            std::vector<int> retry;
            std::vector<int> accepted_nets;
            std::vector<std::array<int, 4>> accepted_boxes;
            bool any_progress = false;
            for (std::size_t k = 0; k < batch.size(); ++k) {
                if (!results[k].stats.completed) continue;
                const int n = batch[k].net;
                NetState& st = states_[static_cast<std::size_t>(n)];
                if (results[k].candidate.routed <= st.routed) continue;

                NetState saved = st;
                int obx[4];
                const bool had_box = net_widen_box(n, obx);
                stamp_net(n, -1);
                const int saved_self_c = net_conflicts_[static_cast<std::size_t>(n)];
                net_conflicts_[static_cast<std::size_t>(n)] = 0;
                std::vector<std::pair<int, int>> saved_c;
                if (had_box) refresh_conflicts_near(n, obx, &saved_c);
                st = std::move(results[k].candidate);
                stamp_net(n, +1);
                // Check actual copper conflict against earlier commits BEFORE keep_clean_part()
                // can trim `st`, so genuine clashes with earlier wave commits are preserved
                // without amplifying bounding-box false positives on pre-existing blockers.
                int cbx[4];
                const bool has_cbx = net_widen_box(n, cbx);
                auto hits_accepted_net = [&] {
                    if (!has_cbx) return false;
                    for (int an : accepted_nets) {
                        if (states_[static_cast<std::size_t>(an)].conns.empty()) continue;
                        if (!boxes_overlap(net_box_[static_cast<std::size_t>(an)].data(), cbx)) continue;
                        if (conflicts_in(an, cbx) > 0) return true;
                    }
                    return false;
                };
                const bool full_clean = !introduced_conflicts(n, net_conflicts_);
                const bool hit_batch_net = !full_clean && round == 0 && hits_accepted_net();
                const bool reverse_only = !full_clean && penalised && conflicts(n) == 0;
                const bool partial_clean = !full_clean && penalised && keep_clean_part(n, saved);
                if (full_clean || partial_clean) {
                    // Only re-queue a partial keep_clean_part gain in pass 3 when it actually
                    // clashed with an earlier batch commit. In pass 2, pass 3 runs next after
                    // every remaining chunk gets its share of the penalised budget.
                    const bool partial_interfered =
                        partial_clean && pass == 3 && st.routed < st.connections && hit_batch_net;
                    if (penalised) ++t.penalised_wins;
                    any_progress = true;
                    accepted_nets.push_back(n);
                    if (had_box) accepted_boxes.push_back({obx[0], obx[1], obx[2], obx[3]});
                    int nbx[4];
                    if (net_widen_box(n, nbx)) accepted_boxes.push_back({nbx[0], nbx[1], nbx[2], nbx[3]});
                    if (partial_interfered) {
                        ++phase_open_.parallel_endgame_conflicts_deferred;
                        retry.push_back(n);
                    }
                } else {
                    int pbx[4];
                    const bool has_pbx = net_widen_box(n, pbx);
                    bool queued = false;
                    if (reverse_only && round + 1 == detail::kForbidRounds) {
                        ++t.forbid_exhausted;
                    } else if (reverse_only) {
                        begin_forbid(cx);
                        if (bar_reverse_conflicts(cx, n, net_conflicts_) > 0) {
                            auto& task = batch[k];
                            for (const auto& c : st.conns)
                                for (int node : c.nodes)
                                    if (cx.forbid.get_idx(static_cast<std::size_t>(node)) == cx.forbid_gen)
                                        task.barred.push_back(node);
                            reverse.push_back(std::move(task));
                            queued = true;
                        }
                        cx.forbid_on = false;
                    }
                    stamp_net(n, -1);
                    st = std::move(saved);
                    stamp_net(n, +1);
                    net_conflicts_[static_cast<std::size_t>(n)] = saved_self_c;
                    for (const auto& [o, prev] : saved_c) net_conflicts_[static_cast<std::size_t>(o)] = prev;
                    if (round == 0 && !queued) {
                        bool interfered = hit_batch_net;
                        if (!interfered && has_pbx) {
                            for (const auto& abx : accepted_boxes)
                                if (boxes_overlap(pbx, abx.data())) {
                                    interfered = true;
                                    break;
                                }
                        }
                        if (interfered) {
                            ++phase_open_.parallel_endgame_conflicts_deferred;
                            retry.push_back(n);
                        }
                    }
                }
            }
            if (round == 0 && any_progress) cand.swap(retry);
        }
    };

    for (int pass = first_pass; pass < 4 && !starved; ++pass) {
        if (out_of_time()) break;
        std::vector<int> all_cand;
        for (int n : order)
            if (states_[static_cast<std::size_t>(n)].routed < states_[static_cast<std::size_t>(n)].connections)
                all_cand.push_back(n);
        if (all_cand.empty()) continue;

        // Use the same batch boundaries as the wide second chance. A soft keep-away partner
        // must see the copper from the previous group.
        const std::size_t chunk_size = pass >= 2 ? kPenalisedWave : all_cand.size();
        for (std::size_t off = 0; off < all_cand.size() && !starved; off += chunk_size) {
            if (out_of_time()) break;
            const std::size_t end = std::min(all_cand.size(), off + chunk_size);
            const std::vector<int> chunk(all_cand.begin() + static_cast<std::ptrdiff_t>(off),
                                         all_cand.begin() + static_cast<std::ptrdiff_t>(end));
            auto groups = soft_keep_away_groups(chunk);
            for (std::size_t i = 0; i < groups.size(); ++i) {
                if (out_of_time()) break;
                run_sc_batch(pass, std::move(groups[i]));
                if (!starved) continue;
                // Pass 2 can also deny pass 3 to an incomplete net that had no clean seed.
                for (std::size_t j = i + 1; j < groups.size(); ++j)
                    for (int n : groups[j]) record_denied(n, pass);
                for (std::size_t j = end; j < all_cand.size(); ++j) record_denied(all_cand[j], pass);
                if (pass == 2)
                    for (int n : all_cand) record_denied(n, 3);
                break;
            }
        }
    }
    if (first_pass == 2 && !denied.empty()) {
        const long long reserve = starved_cleanup_reserve();
        if (reserve > 0) starved_clear_pass(cx, denied, t, reserve);
    }
}

// Use one fixed order for commits. The workers read the same copper for every
// fragment of a connection. A failed chain leaves the original net in place.
int GridRouter::repair_rnd_fragments(const std::vector<int>& order) {
    if (!pool_ || !rnd_decomp_.activated || partial_vias_active_) return 0;
    std::vector<std::vector<const RndConnection*>> split(states_.size());
    for (const auto& c : rnd_decomp_.connections)
        if (c.kind == RndConnKind::PortalSplit) split[c.net].push_back(&c);

    // Use exact copper clearance (no 1-cell margin over-approximation) and disable
    // pad-to-pad global corridors so fragment legs can route cleanly to seam portals.
    struct ModeGuard {
        GridRouter& r;
        bool hard, exact_hard, penalised, want_clean, global_on;
        float pres;
        ~ModeGuard() {
            r.hard_ = hard;
            r.exact_hard_ = exact_hard;
            r.pres_ = pres;
            r.penalised_ = penalised;
            r.want_clean_ = want_clean;
            r.global_on_ = global_on;
        }
    } mode{*this, hard_, exact_hard_, penalised_, want_clean_, global_on_, pres_};
    hard_ = true;
    exact_hard_ = true;
    pres_ = 0.0f;
    penalised_ = false;
    want_clean_ = false;
    global_on_ = false;

    int gained = 0;
    for (int n : order) {
        const auto& p = plans_[n];
        const auto u = static_cast<std::size_t>(n);
        if (split[n].empty() || !p.routable || p.not_selected || p.fanout || policy_.is_kelvin_net(n) ||
            (u < net_guide_.size() && net_guide_[u]) || (u < net_bus_ref_.size() && net_bus_ref_[u].first >= 0))
            continue;
        for (const auto* c : split[n]) {
            const auto& st = states_[n];
            if (st.routed >= st.connections) break;
            if (out_of_time()) return gained;
            const int before = st.routed;
            if (join_rnd_connection(*c)) gained += st.routed - before;
        }
    }
    return gained;
}

bool GridRouter::join_rnd_connection(const RndConnection& conn) {
    const int net = conn.net;
    const auto& pads = b_.nets[net].pads;
    const auto& plan = plans_[net];
    auto local = [&](int pad) {
        return static_cast<std::size_t>(std::find(pads.begin(), pads.end(), pad) - pads.begin());
    };
    const auto a = local(conn.pad_a), b = local(conn.pad_b);
    auto& st = states_[net];
    const auto before = pad_components(net, st);
    if (a >= before.size() || b >= before.size() || before[a] < 0 || before[b] < 0 || before[a] == before[b])
        return false;
    if (conn.portal_ids.empty() || conn.fragment_ids.size() != conn.portal_ids.size() + 1) return false;

    const auto& tree = rnd_decomp_.tree;
    auto leaf_clip = [&](int leaf_id) -> std::array<int, 4> {
        const auto& leaf = tree.nodes[tree.leaf_node_ids[static_cast<std::size_t>(leaf_id)]];
        return {leaf.face_node_x0 < 0 ? 0 : to_cx(leaf.dom_x0), leaf.face_node_y0 < 0 ? 0 : to_cy(leaf.dom_y0),
                leaf.face_node_x1 < 0 ? nx_ - 1 : to_cx(leaf.dom_x1),
                leaf.face_node_y1 < 0 ? ny_ - 1 : to_cy(leaf.dom_y1)};
    };

    // Collect every legal grid node of an already-connected component inside its terminal leaf
    // so multi-pad nets can join at any free copper on their component, not only the single pin.
    auto collect_component_nodes = [&](int target_comp, const std::array<int, 4>& clip,
                                       const std::vector<int>& fallback) -> std::vector<int> {
        if (st.conns.empty()) return fallback;
        std::set<int> comp_set;
        for (std::size_t k = 0; k < before.size() && k < plan.terms.size(); ++k) {
            if (before[k] == target_comp)
                for (int u : plan.terms[k]) comp_set.insert(u);
        }
        std::vector<uint8_t> taken(st.conns.size(), 0);
        bool grew = true;
        while (grew) {
            grew = false;
            for (std::size_t ci = 0; ci < st.conns.size(); ++ci) {
                if (taken[ci]) continue;
                bool touches_comp = false;
                for (int u : st.conns[ci].nodes)
                    if (comp_set.count(u)) {
                        touches_comp = true;
                        break;
                    }
                if (!touches_comp) continue;
                taken[ci] = 1;
                grew = true;
                for (int u : st.conns[ci].nodes) comp_set.insert(u);
            }
        }
        std::set<int> picked(fallback.begin(), fallback.end());
        for (int u : comp_set) {
            const int x = node_x(u), y = node_y(u);
            if (x >= clip[0] && x <= clip[2] && y >= clip[1] && y <= clip[3]) picked.insert(u);
        }
        return std::vector<int>(picked.begin(), picked.end());
    };

    const auto first_clip = leaf_clip(rnd_decomp_.fragments[conn.fragment_ids.front()].leaf_id);
    const auto last_clip = leaf_clip(rnd_decomp_.fragments[conn.fragment_ids.back()].leaf_id);
    const std::vector<int> start_nodes = collect_component_nodes(before[a], first_clip, plan.terms[a]);
    const std::vector<int> end_nodes = collect_component_nodes(before[b], last_clip, plan.terms[b]);
    if (start_nodes.empty() || end_nodes.empty()) return false;

    // Choose statically AND dynamically clear seam grid nodes (with this net's own stamp excluded).
    // For single-portal chains, keep up to two distinct candidates (for example a different signal
    // layer) in case one layer is walled off on one side of the seam.
    constexpr int kMaxSeamShift = 16;
    const std::size_t max_candidates = conn.portal_ids.size() == 1 ? 2u : 1u;
    std::vector<std::vector<int>> portal_sites(conn.portal_ids.size());
    {
        struct OwnGuard {
            Ctx& cx;
            ~OwnGuard() { clear_own_stamp(cx); }
        } own_guard{ctx_[0]};
        mark_own_stamp(ctx_[0], net, st);

        for (std::size_t pi = 0; pi < conn.portal_ids.size(); ++pi) {
            const auto& pt = rnd_decomp_.portals[conn.portal_ids[pi]];
            if (pt.layer < 0 || pt.layer >= nl_) return false;
            const auto lclip = leaf_clip(pt.left_leaf);
            const auto rclip = leaf_clip(pt.right_leaf);
            const int seam_lo = pt.cut_axis == RndCutAxis::Vertical ? std::max(lclip[1], rclip[1])
                                                                    : std::max(lclip[0], rclip[0]);
            const int seam_hi = pt.cut_axis == RndCutAxis::Vertical ? std::min(lclip[3], rclip[3])
                                                                    : std::min(lclip[2], rclip[2]);
            const int base_x = to_cx(pt.pos.x);
            const int base_y = to_cy(pt.pos.y);

            std::vector<int> cand_layers{pt.layer};
            if (net_can_via(net)) {
                for (int prefer_pass = 0; prefer_pass < 2; ++prefer_pass) {
                    for (int l = 0; l < nl_; ++l) {
                        if (l == pt.layer || b_.layers[static_cast<std::size_t>(l)].power) continue;
                        if (policy_.net_layers_active && !policy_.is_layer_allowed(net, l)) continue;
                        const bool prefer = (pt.cut_axis == RndCutAxis::Vertical) ? ((l % 2) == 0) : ((l % 2) != 0);
                        if ((prefer_pass == 0) == prefer) cand_layers.push_back(l);
                    }
                }
            }

            auto site_legal = [&](int layer, int x, int y) -> bool {
                if (x < 0 || x >= nx_ || y < 0 || y >= ny_) return false;
                const int along = pt.cut_axis == RndCutAxis::Vertical ? y : x;
                if (along < seam_lo || along > seam_hi) return false;
                const Vec2 pos = center(x, y);
                const double w = net_layer_width(net, layer, false);
                if (!static_and_wire_ok(net, layer, x, y, disk_of(plan.track_disk)) ||
                    !exact_ok(ctx_[0], net, layer, pos, pos, w))
                    return false;
                if (track_occupancy(net, layer, x, y, /*narrow=*/false, /*exact_only=*/true, &ctx_[0]) > 0)
                    return false;
                return !vertex_exact_conflict(net, layer, x, y, w, /*is_via=*/false, /*check_track=*/true, 0.0,
                                              &ctx_[0]);
            };

            auto& picks = portal_sites[pi];
            auto try_add = [&](int layer, int offset) {
                if (picks.size() >= max_candidates) return;
                const int x = base_x + (pt.cut_axis == RndCutAxis::Horizontal ? offset : 0);
                const int y = base_y + (pt.cut_axis == RndCutAxis::Vertical ? offset : 0);
                if (!site_legal(layer, x, y)) return;
                const int node = static_cast<int>(idx(layer, x, y));
                if (std::find(picks.begin(), picks.end(), node) != picks.end()) return;
                // Keep a second candidate diverse (different layer, or shifted by >= 4 cells on 1-layer).
                if (!picks.empty()) {
                    const int prev = picks.front();
                    if (node_l(prev) == layer &&
                        std::abs(node_x(prev) - x) + std::abs(node_y(prev) - y) < 4)
                        return;
                }
                picks.push_back(node);
            };

            // Preserve original {0, -1, +1} preference on pt.layer first, then other layers,
            // then outward offsets along the seam.
            for (int offset : {0, -1, 1}) try_add(pt.layer, offset);
            for (std::size_t li = 1; li < cand_layers.size() && picks.size() < max_candidates; ++li) {
                for (int offset : {0, -1, 1}) try_add(cand_layers[li], offset);
            }
            for (int step = 2; step <= kMaxSeamShift && picks.size() < max_candidates; ++step) {
                for (int layer : cand_layers) {
                    try_add(layer, -step);
                    try_add(layer, step);
                }
            }
            if (picks.empty()) return false;
        }
    }

    const std::size_t n_attempts = conn.portal_ids.size() == 1 ? portal_sites[0].size() : 1u;
    for (std::size_t attempt = 0; attempt < n_attempts; ++attempt) {
        if (out_of_time()) return false;
        std::vector<std::vector<int>> ends;
        ends.reserve(conn.fragment_ids.size() + 1);
        ends.push_back(start_nodes);
        for (std::size_t pi = 0; pi < conn.portal_ids.size(); ++pi) {
            const std::size_t pick_i = conn.portal_ids.size() == 1 ? attempt : 0u;
            ends.push_back({portal_sites[pi][pick_i]});
        }
        ends.push_back(end_nodes);

        struct Leg {
            Conn path;
            std::vector<Ctx::Asked> searches;
        };
        std::vector<Leg> legs(conn.fragment_ids.size());
        auto route_leg = [&](std::size_t ti, std::size_t k) {
            const auto& frag = rnd_decomp_.fragments[conn.fragment_ids[k]];
            const auto clip = leaf_clip(frag.leaf_id);
            Ctx& cx = worker_ctx(ti);
            cx.clip[0] = clip[0];
            cx.clip[1] = clip[1];
            cx.clip[2] = clip[2];
            cx.clip[3] = clip[3];
            // Ensure endpoints (pad copper straddling a seam or shifted portals) stay inside clip.
            for (int u : ends[k]) {
                cx.clip[0] = std::min(cx.clip[0], node_x(u));
                cx.clip[1] = std::min(cx.clip[1], node_y(u));
                cx.clip[2] = std::max(cx.clip[2], node_x(u));
                cx.clip[3] = std::max(cx.clip[3], node_y(u));
            }
            for (int u : ends[k + 1]) {
                cx.clip[0] = std::min(cx.clip[0], node_x(u));
                cx.clip[1] = std::min(cx.clip[1], node_y(u));
                cx.clip[2] = std::max(cx.clip[2], node_x(u));
                cx.clip[3] = std::max(cx.clip[3], node_y(u));
            }
            cx.clipped = cx.concurrent = cx.keys_later = true;
            cx.asked_later.clear();
            cx.route_pad = -1;
            cx.no_track_layers = 0;
            cx.search_weight = 0.0;
            cx.forbid_vias = false;
            cx.wide_route = false;
            cx.forbid_on = false;
            cx.hcache_valid = false;
            cx.heur_mono_valid = cx.fheur_mono_valid = false;
            cx.occ_epoch = -1;
            cx.exp_limit = 0;
            clear_flag(cx, cx.marked_targets, kFlagTarget);
            mark_net_terms(cx, net);
            mark_own_stamp(cx, net, st);
            for (const auto& c : st.conns) mark_own_vias(cx, net, c.nodes);
            auto& leg = legs[k];
            auto& nodes = leg.path.nodes;
            if (route_connection(cx, net, ends[k], ends[k + 1], nodes) && !nodes.empty()) {
                if (std::find(ends[k].begin(), ends[k].end(), nodes.front()) == ends[k].end())
                    std::reverse(nodes.begin(), nodes.end());
                for (int node : nodes) leg.path.narrow.push_back(plan.has_neck && in_neck(cx, node));
            } else {
                nodes.clear();
            }
            leg.searches.swap(cx.asked_later);
            clear_own_stamp(cx);
            clear_own_sites(cx);
            cx.clipped = cx.concurrent = cx.keys_later = false;
            cx.occ_epoch = -1;
        };
        pool_->run(legs.size(), route_leg, [&] { return out_of_time(); }, WorkerPool::Deal::Spread, 0);
        // Two fragments of one net can run on different workers. Replay the search
        // records in chain order so assignment to a worker cannot affect the tables.
        for (const auto& leg : legs) {
            for (const auto& e : leg.searches) {
                detail::SearchKey kx, kc;
                key_finish(e.pre, net, e.forbid_on, e.forbid_gen, e.forbid_bars, e.window[0], e.window[1],
                           e.window[2], e.window[3], kx, kc);
                note_seen(ctx_[0], kx, kc, seen_exact_.find(kx), seen_content_.find(kc), e.found, e.expansions);
            }
        }
        if (out_of_time()) return false;

        // Splice consecutive legs, erasing any simple seam-line loop shared between adjacent leaves.
        Conn joined;
        std::unordered_map<int, std::size_t> pos;
        bool chain_ok = true;
        for (std::size_t k = 0; k < legs.size(); ++k) {
            const auto& path = legs[k].path;
            if (path.nodes.empty() ||
                std::find(ends[k].begin(), ends[k].end(), path.nodes.front()) == ends[k].end() ||
                std::find(ends[k + 1].begin(), ends[k + 1].end(), path.nodes.back()) == ends[k + 1].end()) {
                chain_ok = false;
                break;
            }
            for (std::size_t i = k == 0 ? 0 : 1; i < path.nodes.size(); ++i) {
                const int u = path.nodes[i];
                if (auto it = pos.find(u); it != pos.end()) {
                    const std::size_t keep = it->second + 1;
                    for (std::size_t r = keep; r < joined.nodes.size(); ++r) pos.erase(joined.nodes[r]);
                    joined.nodes.resize(keep);
                    joined.narrow.resize(keep);
                    continue;
                }
                pos.emplace(u, joined.nodes.size());
                joined.nodes.push_back(u);
                joined.narrow.push_back(path.narrow[i]);
            }
        }
        if (!chain_ok || joined.nodes.size() < 2) continue;
        if (bad_via_in_path(net, joined.nodes) >= 0 || !conn_width_floor_ok(net, joined)) continue;

        NetState candidate = st;
        candidate.junctions.push_back(joined.nodes.front());
        candidate.junctions.push_back(joined.nodes.back());
        candidate.conns.push_back(std::move(joined));
        const auto after = pad_components(net, candidate);
        candidate.routed = routed_count_from_state(net, candidate);
        if (after[a] != after[b] || candidate.routed <= st.routed ||
            !preserves_joined_components(net, before, after))
            continue;
        stamp_net(net, -1);
        std::swap(st, candidate);
        stamp_net(net, +1);
        if (!introduced_conflicts(net, net_conflicts_)) return true;
        stamp_net(net, -1);
        std::swap(st, candidate);
        stamp_net(net, +1);
    }
    return false;
}

}  // namespace kr::grid_router
