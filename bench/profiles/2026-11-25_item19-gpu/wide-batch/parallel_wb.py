# SPDX-License-Identifier: AGPL-3.0-or-later
"""Build and verify thread-count-independent parallel wide-batch Jacobi router (negotiation + second chance + cleanup)."""
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys

_HERE = Path(__file__).resolve().parent
REPO = _HERE.parents[3] if len(_HERE.parents) > 3 else _HERE.parent


OWN_STAMP_METHODS = r'''
    void mark_own_stamp(Ctx& cx, int net, const NetState& st) const {
        if (st.conns.empty()) {
            cx.own_stamp_on = false;
            return;
        }
        const NetPlan& p = plans_[static_cast<std::size_t>(net)];
        auto mark_exact = [&](std::size_t i, std::size_t c) {
            uint8_t& fl = cx.nodes[i].flags;
            if (!(fl & (kFlagOwnExact | kFlagOwnMargin))) cx.marked_own_nodes.push_back(i);
            fl |= static_cast<uint8_t>(kFlagOwnExact | kFlagOwnMargin);
            uint8_t& os = cx.sites[c].own_stamp;
            if (!os) cx.marked_own_sites.push_back(c);
            os |= 3u;
        };
        auto mark_margin = [&](std::size_t i, std::size_t c) {
            uint8_t& fl = cx.nodes[i].flags;
            if (!(fl & (kFlagOwnExact | kFlagOwnMargin))) cx.marked_own_nodes.push_back(i);
            fl |= kFlagOwnMargin;
            uint8_t& os = cx.sites[c].own_stamp;
            if (!os) cx.marked_own_sites.push_back(c);
            os |= 2u;
        };
        auto apply_track = [&](const std::vector<StampOff>& offs, bool exact, std::size_t loff, std::size_t base_c,
                               int x, int y, bool interior) {
            for (const auto& o : offs) {
                const int xx = x + o.dx, yy = y + o.dy;
                if (!interior && (xx < 0 || xx >= nx_ || yy < 0 || yy >= ny_)) continue;
                const std::size_t cc = static_cast<std::size_t>(static_cast<std::ptrdiff_t>(base_c) + o.lin);
                if (exact) mark_exact(loff + cc, cc);
                else mark_margin(loff + cc, cc);
            }
        };
        auto apply_via = [&](const std::vector<StampOff>& offs, bool exact, std::size_t base_c, int x, int y, bool interior) {
            for (const auto& o : offs) {
                const int xx = x + o.dx, yy = y + o.dy;
                if (!interior && (xx < 0 || xx >= nx_ || yy < 0 || yy >= ny_)) continue;
                const std::size_t cc = static_cast<std::size_t>(static_cast<std::ptrdiff_t>(base_c) + o.lin);
                for (int ll = 0; ll < nl_; ++ll) {
                    const std::size_t i = static_cast<std::size_t>(ll) * layer_cells_ + cc;
                    if (exact) mark_exact(i, cc);
                    else mark_margin(i, cc);
                }
            }
        };
        const TrackStampClass& tc_wide = track_stamp_classes_[static_cast<std::size_t>(p.track_stamp_class)];
        const TrackStampClass& tc_neck = track_stamp_classes_[static_cast<std::size_t>(p.neck_stamp_class)];
        const ViaStampClass* vc = p.via_stamp_class >= 0 ? &via_stamp_classes_[static_cast<std::size_t>(p.via_stamp_class)] : nullptr;
        for (const auto& c : st.conns) {
            const std::size_t sz = c.nodes.size();
            for (std::size_t k = 0; k < sz; ++k) {
                const int n = c.nodes[k];
                int l, x, y;
                decode(n, l, x, y);
                int nn = k + 1 < sz ? c.nodes[k + 1] : n;
                int l2 = l, x2 = x, y2 = y;
                if (nn != n) decode(nn, l2, x2, y2);
                const std::size_t base_c = static_cast<std::size_t>(y) * nx_ + static_cast<std::size_t>(x);
                if (l2 != l) {
                    const bool interior = x >= vc->reach && x < nx_ - vc->reach && y >= vc->reach && y < ny_ - vc->reach;
                    apply_via(vc->exact, true, base_c, x, y, interior);
                    apply_via(vc->margin, false, base_c, x, y, interior);
                    nn = n;
                    x2 = x;
                    y2 = y;
                }
                const bool narrow = c.narrow[k] || (k + 1 < sz && nn != n && c.narrow[k + 1]);
                const TrackStampClass& tc = narrow ? tc_neck : tc_wide;
                if (static_cast<unsigned>(x2 - x + 1) > 2u || static_cast<unsigned>(y2 - y + 1) > 2u) {
                    stamp_segment_by_distance(l, x, y, x2, y2, tc.rs, tc.tx, [&](std::size_t i, std::size_t cc, int, int, bool exact) {
                        if (exact) mark_exact(i, cc);
                        else mark_margin(i, cc);
                    });
                    continue;
                }
                const int s = (y2 - y + 1) * 3 + (x2 - x + 1);
                const std::size_t loff = static_cast<std::size_t>(l) * layer_cells_;
                const bool interior = x >= tc.reach && x < nx_ - tc.reach && y >= tc.reach && y < ny_ - tc.reach;
                apply_track(tc.exact[s], true, loff, base_c, x, y, interior);
                apply_track(tc.margin[s], false, loff, base_c, x, y, interior);
            }
        }
        cx.own_stamp_on = true;
    }
    static void clear_own_stamp(Ctx& cx) {
        if (!cx.own_stamp_on) return;
        const uint8_t clr = static_cast<uint8_t>(~(kFlagOwnExact | kFlagOwnMargin));
        for (std::size_t i : cx.marked_own_nodes) cx.nodes[i].flags &= clr;
        cx.marked_own_nodes.clear();
        for (std::size_t c : cx.marked_own_sites) cx.sites[c].own_stamp = 0;
        cx.marked_own_sites.clear();
        cx.own_stamp_on = false;
    }
    int cell_occ_ctx(const Ctx& cx, std::size_t i) const {
        const bool m = margin_map();
        const int raw = static_cast<int>((m ? count_m_ : count_)[i]);
        if (!cx.own_stamp_on) return raw;
        const uint8_t bit = m ? kFlagOwnMargin : kFlagOwnExact;
        return raw - ((cx.nodes[i].flags & bit) ? 1 : 0);
    }
    int cell_occ_exact_ctx(const Ctx& cx, std::size_t i) const {
        const int raw = static_cast<int>(count_[i]);
        if (!cx.own_stamp_on) return raw;
        return raw - ((cx.nodes[i].flags & kFlagOwnExact) ? 1 : 0);
    }
    int occupancy_ctx(const Ctx& cx, int l, int x, int y, const std::vector<Offset>& disk) const {
        if (!cx.own_stamp_on) return occupancy(l, x, y, disk);
        const bool m = margin_map();
        const auto& cnt = m ? count_m_ : count_;
        const uint8_t bit = m ? kFlagOwnMargin : kFlagOwnExact;
        int best = 0;
        for (const auto& o : disk) {
            const int xx = x + o.dx, yy = y + o.dy;
            if (xx < 0 || yy < 0 || xx >= nx_ || yy >= ny_) continue;
            const std::size_t ii = idx(l, xx, yy);
            const int v = static_cast<int>(cnt[ii]) - ((cx.nodes[ii].flags & bit) ? 1 : 0);
            if (v > best) best = v;
        }
        return best;
    }
    int occupancy_exact_ctx(const Ctx& cx, int l, int x, int y, const std::vector<Offset>& disk) const {
        if (!cx.own_stamp_on) return occupancy_exact(l, x, y, disk);
        int best = 0;
        for (const auto& o : disk) {
            const int xx = x + o.dx, yy = y + o.dy;
            if (xx < 0 || yy < 0 || xx >= nx_ || yy >= ny_) continue;
            const std::size_t ii = idx(l, xx, yy);
            const int v = static_cast<int>(count_[ii]) - ((cx.nodes[ii].flags & kFlagOwnExact) ? 1 : 0);
            if (v > best) best = v;
        }
        return best;
    }
'''

JACOBI_PAR_HOOK = r'''
    if (const char* jw = std::getenv("HR_JACOBI_WAVES"); jw && std::atoi(jw) > 0 && !hard_) {
        const int min_nets = std::getenv("HR_JACOBI_MIN_NETS") ? std::atoi(std::getenv("HR_JACOBI_MIN_NETS")) : 0;
        if (pass_index_ > 0 && static_cast<int>(todo.size()) < min_nets) {
            // Small tail or small board: fall through to exact sequential route_pass for peak quality.
        } else {
        const int K = std::max(1, std::atoi(jw));
        const char* jm = std::getenv("HR_JACOBI_MODE");
        const std::string mode = jm ? jm : "self";
        const char* js = std::getenv("HR_JACOBI_SPLIT");
        const std::string split = js ? js : "hash";
        const int co_power = std::getenv("HR_JACOBI_CO_POWER") ? std::max(0, std::atoi(std::getenv("HR_JACOBI_CO_POWER"))) : 0;
        const int waves_n = pass_index_ == 0 ? 1 : std::min(K, static_cast<int>(todo.size()));
        std::vector<std::vector<int>> waves(static_cast<std::size_t>(waves_n));
        if (waves_n == 1) {
            waves[0] = todo;
        } else {
            // Optional power-net co-scheduling: put top `co_power` largest-HPWL nets together in wave 0
            // so +5V and GND run in parallel on separate cores instead of stalling every wave sequentially!
            std::vector<uint8_t> pinned0(todo.size(), 0);
            if (co_power > 0 && todo.size() > static_cast<std::size_t>(co_power)) {
                std::vector<std::size_t> by_hpwl(todo.size());
                std::iota(by_hpwl.begin(), by_hpwl.end(), std::size_t{0});
                std::stable_sort(by_hpwl.begin(), by_hpwl.end(), [&](std::size_t a, std::size_t b) {
                    const auto& pa = plans_[todo[a]];
                    const auto& pb = plans_[todo[b]];
                    const double sa = pa.hpwl * static_cast<double>(std::max<std::size_t>(1, pa.terms.size()));
                    const double sb = pb.hpwl * static_cast<double>(std::max<std::size_t>(1, pb.terms.size()));
                    return sa > sb;
                });
                for (int c = 0; c < co_power; ++c) pinned0[by_hpwl[static_cast<std::size_t>(c)]] = 1;
            }
            for (std::size_t idx = 0; idx < todo.size(); ++idx) {
                const int n = todo[idx];
                int w = 0;
                if (pinned0[idx]) {
                    w = 0;
                } else if (split == "stride") {
                    w = static_cast<int>(idx % static_cast<std::size_t>(waves_n));
                } else if (split == "block") {
                    w = static_cast<int>((idx * static_cast<std::size_t>(waves_n)) / todo.size());
                } else {
                    uint32_t h = static_cast<uint32_t>(n) * 2654435761u ^ static_cast<uint32_t>(pass_index_ + 1) * 2246822519u;
                    h ^= h >> 16;
                    h *= 0x7feb352du;
                    h ^= h >> 15;
                    w = static_cast<int>(h % static_cast<uint32_t>(waves_n));
                }
                waves[static_cast<std::size_t>(w)].push_back(n);
            }
        }
        for (const auto& W : waves) {
            if (W.empty() || out_of_time()) continue;
            const bool use_seed = (mode == "self_partial" || partial) && pass_index_ > 0;
            std::vector<Seed> seeds(W.size());
            if (use_seed) {
                for (std::size_t k = 0; k < W.size(); ++k)
                    seeds[k].ok = clean_seed(W[k], seeds[k].conns, seeds[k].pads);
            }
            std::vector<NetState> old_states(W.size());
            for (std::size_t k = 0; k < W.size(); ++k) old_states[k] = states_[W[k]];
            const long long e0 = W.size() > 1 ? work_now().expansions : 0;
            // LPT dispatch order (largest HPWL first): zero change to output, eliminates wave tail stragglers.
            std::vector<std::size_t> disp(W.size());
            std::iota(disp.begin(), disp.end(), std::size_t{0});
            std::stable_sort(disp.begin(), disp.end(), [&](std::size_t a, std::size_t b) {
                return plans_[W[a]].hpwl > plans_[W[b]].hpwl;
            });
            // True Jacobi in parallel: every worker reads the frozen wave-start occupancy maps
            // and subtracts ONLY net W[k]'s own stamped cells via per-Ctx flags.
            pool_->run(
                W.size(),
                [&](std::size_t t, std::size_t rk) {
                    const std::size_t k = disp[rk];
                    Ctx& cx = worker_ctx(t);
                    const int n = W[k];
                    cx.concurrent = W.size() > 1;
                    cx.clipped = false;
                    cx.clip_failed = false;
                    mark_own_stamp(cx, n, old_states[k]);
                    if (seeds[k].ok)
                        route_net_from(cx, n, seeds[k].conns, seeds[k].pads);
                    else
                        route_net(cx, n);
                    clear_own_stamp(cx);
                    cx.concurrent = false;
                },
                [&] { return out_of_time(); },
                WorkerPool::Deal::Spread, 0);
            commit_search_tables();
            // Swap old states back briefly to unstamp old copper cleanly, then stamp new states.
            std::vector<NetState> new_states(W.size());
            for (std::size_t k = 0; k < W.size(); ++k) {
                new_states[k] = std::move(states_[W[k]]);
                states_[W[k]] = std::move(old_states[k]);
            }
            for (int n : W) stamp_net(n, -1);
            for (std::size_t k = 0; k < W.size(); ++k) {
                states_[W[k]] = std::move(new_states[k]);
                stamp_net(W[k], +1);
            }
            ++phase_open_.batches;
            phase_open_.batched_nets += static_cast<int>(W.size());
            if (W.size() > 1) phase_open_.parallel_expansions += work_now().expansions - e0;
        }
        return;
        }
    }
'''

ENDGAME_PAR_HOOK = r'''
    if (const char* iseg = std::getenv("HR_IS_ENDGAME"); iseg && std::atoi(iseg) > 0) {
        // Conflict-free independent-set parallel endgame: only non-overlapping conflicting nets
        // are unstamped and routed in parallel (clipped to their non-overlapping windows),
        // eliminating all peer interference while unlocking multi-core parallelism!
        net_conflicts_.assign(states_.size(), 0);
        for (int n : order)
            if (!states_[n].conns.empty()) net_conflicts_[static_cast<std::size_t>(n)] = conflicts(n);
        const int max_ib = std::max(2, std::atoi(iseg) == 1 ? 16 : std::atoi(iseg));
        auto settle_one = [&](int worst) {
            ++t.resolved;
            std::vector<Conn> seed;
            std::vector<uint8_t> seed_pads;
            const bool has_seed = clean_seed(worst, seed, seed_pads);
            const NetState saved = states_[worst];
            int obx[4];
            const bool had_box = net_widen_box(worst, obx);
            stamp_net(worst, -1);
            net_conflicts_[static_cast<std::size_t>(worst)] = 0;
            if (had_box) refresh_conflicts_near(worst, obx, nullptr);
            auto attempt = [&](auto&& build) {
                build();
                stamp_net(worst, +1);
                if (!introduced_conflicts(worst, net_conflicts_)) return true;
                stamp_net(worst, -1);
                return false;
            };
            if (has_seed && !out_of_time() && attempt([&] { route_net_from(cx, worst, seed, seed_pads); })) {
                ++t.partial;
            } else if (!out_of_time() && attempt([&] { route_net(cx, worst); })) {
            } else if (has_seed && attempt([&] { seed_state(worst, saved, seed, seed_pads); })) {
                ++t.trimmed;
                states_[worst].fate = 1;
            } else {
                ++t.clashes;
                states_[worst] = saved;
                states_[worst].conns.clear();
                states_[worst].junctions.clear();
                states_[worst].routed = routed_count(worst, {});
                states_[worst].fate = 2;
            }
        };
        auto net_guard_box = [&](int n) {
            Box w = net_window(n);
            const int r = reach_cells_ + 2;
            std::array<int, 4> bx{
                std::max(0, static_cast<int>(std::floor(w.x0)) - r),
                std::max(0, static_cast<int>(std::floor(w.y0)) - r),
                std::min(nx_ - 1, static_cast<int>(std::ceil(w.x1)) + r),
                std::min(ny_ - 1, static_cast<int>(std::ceil(w.y1)) + r)
            };
            if (!states_[n].conns.empty()) {
                const auto& nb = net_box_[static_cast<std::size_t>(n)];
                bx[0] = std::min(bx[0], std::max(0, nb[0] - r));
                bx[1] = std::min(bx[1], std::max(0, nb[1] - r));
                bx[2] = std::max(bx[2], std::min(nx_ - 1, nb[2] + r));
                bx[3] = std::max(bx[3], std::min(ny_ - 1, nb[3] + r));
            }
            return bx;
        };
        for (int guard = 0; guard < 4 * static_cast<int>(order.size()) + 4 && !out_of_time(); ++guard) {
            std::vector<int> conf;
            for (int n : order)
                if (net_conflicts_[static_cast<std::size_t>(n)] > 0) conf.push_back(n);
            if (conf.empty()) break;
            std::stable_sort(conf.begin(), conf.end(), [&](int a, int b) {
                const int ca = states_[a].connections, cb = states_[b].connections;
                if (ca != cb) return ca < cb;
                return net_conflicts_[static_cast<std::size_t>(a)] > net_conflicts_[static_cast<std::size_t>(b)];
            });
            std::vector<int> ib;
            std::vector<std::array<int, 4>> ib_boxes;
            for (int n : conf) {
                const auto bx = net_guard_box(n);
                bool ov = false;
                for (const auto& ob : ib_boxes) {
                    if (boxes_overlap(bx.data(), ob.data())) { ov = true; break; }
                }
                if (ov) continue;
                ib.push_back(n);
                ib_boxes.push_back(bx);
                if (static_cast<int>(ib.size()) >= max_ib) break;
            }
            if (ib.size() <= 1) {
                settle_one(ib[0]);
                continue;
            }
            const std::size_t wn = ib.size();
            struct IsCand {
                bool has_seed = false;
                std::vector<Conn> seed;
                std::vector<uint8_t> seed_pads;
                NetState saved;
                NetState cand_state;
                bool clip_failed = false;
            };
            std::vector<IsCand> cands(wn);
            // Unstamp ALL nets in the independent set before routing in parallel!
            for (std::size_t k = 0; k < wn; ++k) {
                const int n = ib[k];
                cands[k].saved = states_[n];
                cands[k].has_seed = clean_seed(n, cands[k].seed, cands[k].seed_pads);
                int obx[4];
                const bool had_box = net_widen_box(n, obx);
                stamp_net(n, -1);
                net_conflicts_[static_cast<std::size_t>(n)] = 0;
                if (had_box) refresh_conflicts_near(n, obx, nullptr);
            }
            std::vector<std::size_t> disp(wn);
            std::iota(disp.begin(), disp.end(), std::size_t{0});
            std::stable_sort(disp.begin(), disp.end(), [&](std::size_t a, std::size_t b) {
                return plans_[ib[a]].hpwl > plans_[ib[b]].hpwl;
            });
            ++phase_open_.batches;
            phase_open_.batched_nets += static_cast<int>(wn);
            const long long e0 = work_now().expansions;
            pool_->run(
                wn,
                [&](std::size_t ti, std::size_t rk) {
                    const std::size_t k = disp[rk];
                    Ctx& wcx = worker_ctx(ti);
                    const int n = ib[k];
                    wcx.concurrent = true;
                    wcx.clipped = true;
                    wcx.clip_failed = false;
                    batch_clip(n, wcx.clip);
                    if (cands[k].has_seed)
                        route_net_from(wcx, n, cands[k].seed, cands[k].seed_pads);
                    else
                        route_net(wcx, n);
                    cands[k].cand_state = std::move(states_[n]);
                    cands[k].clip_failed = wcx.clip_failed;
                    wcx.clipped = wcx.clip_failed = wcx.concurrent = false;
                },
                [&] { return out_of_time(); },
                WorkerPool::Deal::Spread, 0);
            commit_search_tables();
            phase_open_.parallel_expansions += work_now().expansions - e0;
            // Commit each net in exact priority order; any clip-fail or conflict falls back cleanly.
            for (std::size_t k = 0; k < wn; ++k) {
                const int n = ib[k];
                ++t.resolved;
                bool ok = false;
                if (!cands[k].clip_failed) {
                    states_[n] = std::move(cands[k].cand_state);
                    stamp_net(n, +1);
                    if (!introduced_conflicts(n, net_conflicts_)) {
                        if (cands[k].has_seed) ++t.partial;
                        ok = true;
                    } else {
                        stamp_net(n, -1);
                    }
                }
                if (ok) continue;
                auto attempt = [&](auto&& build) {
                    build();
                    stamp_net(n, +1);
                    if (!introduced_conflicts(n, net_conflicts_)) return true;
                    stamp_net(n, -1);
                    return false;
                };
                if (cands[k].has_seed && cands[k].clip_failed && !out_of_time() &&
                    attempt([&] { route_net_from(cx, n, cands[k].seed, cands[k].seed_pads); })) {
                    ++t.partial;
                } else if (!out_of_time() && attempt([&] { route_net(cx, n); })) {
                } else if (cands[k].has_seed && attempt([&] { seed_state(n, cands[k].saved, cands[k].seed, cands[k].seed_pads); })) {
                    ++t.trimmed;
                    states_[n].fate = 1;
                } else {
                    ++t.clashes;
                    states_[n] = cands[k].saved;
                    states_[n].conns.clear();
                    states_[n].junctions.clear();
                    states_[n].routed = routed_count(n, {});
                    states_[n].fate = 2;
                }
            }
        }
        return;
    }
'''

SC_PAR_HOOK = r'''
    if (const char* bsc = std::getenv("HR_BATCH_SC"); bsc && std::atoi(bsc) > 0) {
        for (int pass = first_pass; pass < 4; ++pass) {
            if (out_of_time()) break;
            const bool penalised = pass >= 2;
            std::vector<int> cand;
            for (int n : order)
                if (states_[n].routed < states_[n].connections) cand.push_back(n);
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
                std::vector<std::size_t> sdisp(wave.size());
                std::iota(sdisp.begin(), sdisp.end(), std::size_t{0});
                std::stable_sort(sdisp.begin(), sdisp.end(), [&](std::size_t a, std::size_t b) {
                    return plans_[wave[a].net].hpwl > plans_[wave[b].net].hpwl;
                });
                const long long e0 = wave.size() > 1 ? work_now().expansions : 0;
                pool_->run(
                    wave.size(),
                    [&](std::size_t t, std::size_t rk) {
                        const std::size_t k = sdisp[rk];
                        Ctx& wcx = worker_ctx(t);
                        const int n = wave[k].net;
                        wcx.concurrent = wave.size() > 1;
                        wcx.clipped = false;
                        wcx.clip_failed = false;
                        mark_own_stamp(wcx, n, old_states[k]);
                        if (pass == 0 || pass == 2)
                            route_net_from(wcx, n, wave[k].conns, wave[k].pads);
                        else
                            route_net(wcx, n);
                        clear_own_stamp(wcx);
                        wcx.concurrent = false;
                    },
                    [&] { return out_of_time(); },
                    WorkerPool::Deal::Spread, 0);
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
                // Commit non-overlapping winners in deterministic order; collect any penalised
                // candidates that hit a wider net's reverse clearance and run their forbid rounds IN PARALLEL!
                struct ForbidJob {
                    std::size_t k = 0;
                    std::vector<int> barred;
                };
                std::vector<ForbidJob> fjobs;
                std::vector<int> retry;
                auto collect_barred = [&](int net, std::vector<int>& dst) -> int {
                    begin_forbid(cx);
                    const int b = bar_reverse_conflicts(cx, net, net_conflicts_);
                    if (b > 0) {
                        for (const auto& c : states_[net].conns)
                            for (int node : c.nodes)
                                if (cx.forbid[static_cast<std::size_t>(node)] == cx.forbid_gen)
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
                    const bool ok = !introduced_conflicts(n, net_conflicts_);
                    if (ok) {
                        if (penalised) ++t.penalised_wins;
                    } else {
                        if (penalised && conflicts(n) == 0 && extra_left() && !out_of_time()) {
                            ForbidJob fj;
                            fj.k = k;
                            if (collect_barred(n, fj.barred) > 0) {
                                fjobs.push_back(std::move(fj));
                            }
                        }
                        stamp_net(n, -1);
                        st = std::move(saved);
                        stamp_net(n, +1);
                        net_conflicts_[static_cast<std::size_t>(n)] = saved_self_c;
                        for (const auto& [o, prev] : saved_c) net_conflicts_[static_cast<std::size_t>(o)] = prev;
                        if (fjobs.empty() || fjobs.back().k != k) retry.push_back(n);
                    }
                }
                // Run reverse-clearance forbid rounds in parallel across all fjobs!
                for (int fr_round = 1; fr_round < detail::kForbidRounds && !fjobs.empty() && extra_left() && !out_of_time(); ++fr_round) {
                    const std::size_t fn = fjobs.size();
                    std::vector<NetState> f_old(fn);
                    for (std::size_t j = 0; j < fn; ++j) f_old[j] = states_[wave[fjobs[j].k].net];
                    hard_ = false;
                    pres_ = kPenalisedPres;
                    penalised_ = true;
                    want_clean_ = true;
                    extra_begin();
                    std::vector<std::size_t> fdisp(fn);
                    std::iota(fdisp.begin(), fdisp.end(), std::size_t{0});
                    std::stable_sort(fdisp.begin(), fdisp.end(), [&](std::size_t a, std::size_t b) {
                        return plans_[wave[fjobs[a].k].net].hpwl > plans_[wave[fjobs[b].k].net].hpwl;
                    });
                    const long long fe0 = fn > 1 ? work_now().expansions : 0;
                    pool_->run(
                        fn,
                        [&](std::size_t ti, std::size_t rk) {
                            const std::size_t j = fdisp[rk];
                            Ctx& wcx = worker_ctx(ti);
                            const std::size_t k = fjobs[j].k;
                            const int n = wave[k].net;
                            wcx.concurrent = fn > 1;
                            wcx.clipped = false;
                            wcx.clip_failed = false;
                            begin_forbid(wcx);
                            for (int node : fjobs[j].barred) wcx.forbid[static_cast<std::size_t>(node)] = wcx.forbid_gen;
                            wcx.forbid_any = true;
                            mark_own_stamp(wcx, n, f_old[j]);
                            if (pass == 2) route_net_from(wcx, n, wave[k].conns, wave[k].pads);
                            else route_net(wcx, n);
                            clear_own_stamp(wcx);
                            wcx.forbid_on = false;
                            wcx.concurrent = false;
                        },
                        [&] { return out_of_time(); },
                        WorkerPool::Deal::Spread, 0);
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
                        if (!introduced_conflicts(n, net_conflicts_)) {
                            ++t.penalised_wins;
                            continue;
                        }
                        bool more = false;
                        if (conflicts(n) == 0 && fr_round + 1 < detail::kForbidRounds) {
                            more = collect_barred(n, fjobs[j].barred) > 0;
                        } else if (conflicts(n) == 0 && fr_round + 1 == detail::kForbidRounds) {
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
        }
        return;
    }
'''

CLEANUP_PAR_HOOK = r'''
    if (const char* bcl = std::getenv("HR_BATCH_CLEANUP"); bcl && std::atoi(bcl) > 0) {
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
                [&](std::size_t t, std::size_t rk) {
                    const std::size_t k = cdisp[rk];
                    Ctx& wcx = worker_ctx(t);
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
'''


def patch_tree(src: Path):
    # 1. src/router_internal.hpp
    hdr = src / 'src/router_internal.hpp'
    ht = hdr.read_text()
    def rep(text, old, new, label):
        if text.count(old) != 1:
            raise RuntimeError(f'anchor {label} count={text.count(old)}')
        return text.replace(old, new, 1)

    ht = rep(ht,
        'static constexpr uint8_t kFlagExpanded = 1u << 4;  // expanded in current search (valid when seen == search_gen)',
        'static constexpr uint8_t kFlagExpanded  = 1u << 4;  // expanded in current search (valid when seen == search_gen)\n'
        '    static constexpr uint8_t kFlagOwnExact  = 1u << 5;  // covered by current net own exact stamp (Jacobi)\n'
        '    static constexpr uint8_t kFlagOwnMargin = 1u << 6;  // covered by current net own margin stamp (Jacobi)',
        'kFlagExpanded')
    ht = rep(ht,
        '        uint8_t own = 0;     // 1 = too close to one of the current net\'s own vias\n        uint8_t pad_ = 0;',
        '        uint8_t own = 0;     // 1 = too close to one of the current net\'s own vias\n        uint8_t own_stamp = 0; // bit 0: exact, bit 1: margin (Jacobi)',
        'SiteRec')
    ht = rep(ht,
        '        std::vector<std::size_t> marked_own_sites;',
        '        std::vector<std::size_t> marked_own_sites;\n'
        '        std::vector<std::size_t> marked_own_nodes;\n'
        '        std::vector<std::size_t> marked_own_stamp_sites;\n'
        '        bool own_stamp_on = false;',
        'marked_own_sites')
    ht = rep(ht,
        '    int occupancy(int l, int x, int y, const std::vector<Offset>& disk) const;',
        '    int occupancy(int l, int x, int y, const std::vector<Offset>& disk) const;\n' + OWN_STAMP_METHODS.replace('marked_own_sites', 'marked_own_stamp_sites'),
        'occupancy_decl')
    ht = rep(ht,
        '    bool path_crosses(int net, const std::vector<int>& path) const;',
        '    bool path_crosses(const Ctx& cx, int net, const std::vector<int>& path) const;',
        'path_crosses_decl')
    hdr.write_text(ht)

    # 2. src/router_search.cpp
    rs = src / 'src/router_search.cpp'
    st = rs.read_text()
    if '#include <cstdlib>' not in st:
        st = rep(st, '#include "router_internal.hpp"', '#include "router_internal.hpp"\n#include <cstdlib>', 'rs_cstdlib')
    # Allow wide batches to use all requested threads even without --first-pass-at-once
    st = rep(st,
        '    if (!opt_.first_pass_at_once) want = std::min(want, std::max(1, opt_.batch_size));',
        '    if (!opt_.first_pass_at_once && !(std::getenv("HR_JACOBI_WAVES") || std::getenv("HR_BATCH_SC") || std::getenv("HR_BATCH_CLEANUP") || std::getenv("HR_IS_ENDGAME"))) want = std::min(want, std::max(1, opt_.batch_size));',
        'want_batch_cap')
    # Initialize heuristic buffers in init_ctx so worker threads can run post_neg searches safely
    st = rep(st,
        '    cx.hcache_valid = false;\n}',
        '    if (nx_ > 0 && ny_ > 0 && nl_ > 0) {\n'
        '        cx.heur.init(nl_, nx_, ny_, kHeurShift);\n'
        '        cx.hterm_sq.assign(static_cast<std::size_t>(nl_) * hsx_ * hsy_, 0);\n'
        '        cx.hterm_gen = 0;\n'
        '    }\n'
        '    cx.hcache_valid = false;\n}',
        'init_ctx_heur')
    # class_occupancy: use occupancy_ctx and invalidate occ_memo when own_stamp_on
    st = rep(st,
        '    if (cx.occ_epoch == map_epoch_ && cx.occ_hard == margin_map() && cx.occ_net == net) return;',
        '    if (!cx.own_stamp_on && cx.occ_epoch == map_epoch_ && cx.occ_hard == margin_map() && cx.occ_net == net) return;',
        'begin_class_memo')
    st = rep(st,
        '        cx.self_class_bad += m.val != occupancy(l, x, y, disk) ? 1 : 0;\n        return m.val;\n    }\n    ++cx.occ_misses;\n    const int occ = occupancy(l, x, y, disk);',
        '        cx.self_class_bad += m.val != occupancy_ctx(cx, l, x, y, disk) ? 1 : 0;\n        return m.val;\n    }\n    ++cx.occ_misses;\n    const int occ = occupancy_ctx(cx, l, x, y, disk);',
        'class_occupancy')
    # via_check: exact own_stamp subtraction on sites touched by current net
    st = rep(st,
        '            if (!hard_ && soft_margin_on_) {\n'
        '                // Plan item 28 (soft_margin): the margin map with its multiplicity, so that a\n'
        '                // via through N nets\' margins is priced N times, as a track is.\n'
        '                occ = detail::disk_max_count(count_m_.data(), site_m_nz_.data(), vc.spans.data(), vc.spans.size(), nl_, nx_,\n'
        '                                             ny_, layer_cells_, x, y);\n'
        '            } else if (hard_) {\n'
        '                if (site_m_nz_[c] != 0) {\n'
        '                    occ = 1;\n'
        '                } else {\n'
        '                    const uint16_t* base = site_m_nz_.data();\n'
        '                    for (const auto& sp : vc.spans) {\n'
        '                        const int yy = y + sp.dy;\n'
        '                        if (!interior && (yy < 0 || yy >= ny_)) continue;\n'
        '                        const int x0 = interior ? x + sp.dx0 : std::max(0, x + sp.dx0);\n'
        '                        const int x1 = interior ? x + sp.dx1 : std::min(nx_ - 1, x + sp.dx1);\n'
        '                        const uint16_t* row = base + static_cast<std::size_t>(yy) * nx_;\n'
        '                        for (int xx = x0; xx <= x1; ++xx)\n'
        '                            if (row[xx] != 0) {\n'
        '                                occ = 1;\n'
        '                                break;\n'
        '                            }\n'
        '                        if (occ) break;\n'
        '                    }\n'
        '                }\n'
        '            } else {\n'
        '                int m = 0;\n'
        '                const uint16_t* base = site_occ_.data();\n'
        '                for (const auto& sp : vc.spans) {\n'
        '                    const int yy = y + sp.dy;\n'
        '                    if (!interior && (yy < 0 || yy >= ny_)) continue;\n'
        '                    const int x0 = interior ? x + sp.dx0 : std::max(0, x + sp.dx0);\n'
        '                    const int x1 = interior ? x + sp.dx1 : std::min(nx_ - 1, x + sp.dx1);\n'
        '                    const uint16_t* row = base + static_cast<std::size_t>(yy) * nx_;\n'
        '                    for (int xx = x0; xx <= x1; ++xx) m = std::max(m, static_cast<int>(row[xx]));\n'
        '                }\n'
        '                occ = m;\n'
        '            }',
        '            if (!hard_ && soft_margin_on_) {\n'
        '                if (!cx.own_stamp_on) {\n'
        '                    occ = detail::disk_max_count(count_m_.data(), site_m_nz_.data(), vc.spans.data(), vc.spans.size(), nl_, nx_,\n'
        '                                                 ny_, layer_cells_, x, y);\n'
        '                } else {\n'
        '                    int m = 0;\n'
        '                    for (const auto& sp : vc.spans) {\n'
        '                        const int yy = y + sp.dy;\n'
        '                        if (!interior && (yy < 0 || yy >= ny_)) continue;\n'
        '                        const int x0 = interior ? x + sp.dx0 : std::max(0, x + sp.dx0);\n'
        '                        const int x1 = interior ? x + sp.dx1 : std::min(nx_ - 1, x + sp.dx1);\n'
        '                        const std::size_t rbase = static_cast<std::size_t>(yy) * nx_;\n'
        '                        for (int xx = x0; xx <= x1; ++xx) {\n'
        '                            const std::size_t cc = rbase + xx;\n'
        '                            if (site_m_nz_[cc] == 0) continue;\n'
        '                            for (int ll = 0; ll < nl_; ++ll) {\n'
        '                                const std::size_t ii = static_cast<std::size_t>(ll) * layer_cells_ + cc;\n'
        '                                const int v = static_cast<int>(count_m_[ii]) - ((cx.nodes[ii].flags & kFlagOwnMargin) ? 1 : 0);\n'
        '                                if (v > m) m = v;\n'
        '                            }\n'
        '                        }\n'
        '                    }\n'
        '                    occ = m;\n'
        '                }\n'
        '            } else if (hard_) {\n'
        '                auto site_hard_occ = [&](std::size_t cc) -> bool {\n'
        '                    if (site_m_nz_[cc] == 0) return false;\n'
        '                    if (!cx.own_stamp_on || !(cx.sites[cc].own_stamp & 2u)) return true;\n'
        '                    for (int ll = 0; ll < nl_; ++ll) {\n'
        '                        const std::size_t ii = static_cast<std::size_t>(ll) * layer_cells_ + cc;\n'
        '                        if (static_cast<int>(count_m_[ii]) - ((cx.nodes[ii].flags & kFlagOwnMargin) ? 1 : 0) > 0) return true;\n'
        '                    }\n'
        '                    return false;\n'
        '                };\n'
        '                if (site_hard_occ(c)) {\n'
        '                    occ = 1;\n'
        '                } else {\n'
        '                    for (const auto& sp : vc.spans) {\n'
        '                        const int yy = y + sp.dy;\n'
        '                        if (!interior && (yy < 0 || yy >= ny_)) continue;\n'
        '                        const int x0 = interior ? x + sp.dx0 : std::max(0, x + sp.dx0);\n'
        '                        const int x1 = interior ? x + sp.dx1 : std::min(nx_ - 1, x + sp.dx1);\n'
        '                        const std::size_t rbase = static_cast<std::size_t>(yy) * nx_;\n'
        '                        for (int xx = x0; xx <= x1; ++xx)\n'
        '                            if (site_hard_occ(rbase + xx)) {\n'
        '                                occ = 1;\n'
        '                                break;\n'
        '                            }\n'
        '                        if (occ) break;\n'
        '                    }\n'
        '                }\n'
        '            } else {\n'
        '                int m = 0;\n'
        '                const uint16_t* base = site_occ_.data();\n'
        '                const bool own = cx.own_stamp_on;\n'
        '                const SiteRec* sites = cx.sites.data();\n'
        '                for (const auto& sp : vc.spans) {\n'
        '                    const int yy = y + sp.dy;\n'
        '                    if (!interior && (yy < 0 || yy >= ny_)) continue;\n'
        '                    const int x0 = interior ? x + sp.dx0 : std::max(0, x + sp.dx0);\n'
        '                    const int x1 = interior ? x + sp.dx1 : std::min(nx_ - 1, x + sp.dx1);\n'
        '                    const std::size_t rbase = static_cast<std::size_t>(yy) * nx_;\n'
        '                    for (int xx = x0; xx <= x1; ++xx) {\n'
        '                        const std::size_t cc = rbase + xx;\n'
        '                        int v = static_cast<int>(base[cc]);\n'
        '                        if (v > m && own && (sites[cc].own_stamp & 1u)) {\n'
        '                            v = 0;\n'
        '                            for (int ll = 0; ll < nl_; ++ll) {\n'
        '                                const std::size_t ii = static_cast<std::size_t>(ll) * layer_cells_ + cc;\n'
        '                                const int lv = static_cast<int>(count_[ii]) - ((cx.nodes[ii].flags & kFlagOwnExact) ? 1 : 0);\n'
        '                                if (lv > v) v = lv;\n'
        '                            }\n'
        '                        }\n'
        '                        if (v > m) m = v;\n'
        '                    }\n'
        '                }\n'
        '                occ = m;\n'
        '            }',
        'via_check_occ')
    # activate_coarse_heuristic fine_stage & coarse stage
    st = rep(st,
        '            const int occ = one ? static_cast<int>(cnt_arr[n])\n'
        '                                : occupancy(l, x, y, narrow ? p.neck_disk : p.track_disk);',
        '            const int occ = one ? cell_occ_ctx(cx, static_cast<std::size_t>(n))\n'
        '                                : occupancy_ctx(cx, l, x, y, narrow ? p.neck_disk : p.track_disk);',
        'fheur_occ')
    st = rep(st,
        '            const int tocc = one ? static_cast<int>(cnt_arr[n])\n'
        '                                 : occupancy(l, x, y, narrow ? p.neck_disk : p.track_disk);',
        '            const int tocc = one ? cell_occ_ctx(cx, static_cast<std::size_t>(n))\n'
        '                                 : occupancy_ctx(cx, l, x, y, narrow ? p.neck_disk : p.track_disk);',
        'fheur_tocc')
    st = rep(st,
        '                const int occ = one ? static_cast<int>((margin_map() ? count_m_ : count_)[ni])\n'
        '                                    : occupancy(l, x, y, narrow ? p.neck_disk : p.track_disk);',
        '                const int occ = one ? cell_occ_ctx(cx, ni)\n'
        '                                    : occupancy_ctx(cx, l, x, y, narrow ? p.neck_disk : p.track_disk);',
        'cheur_occ')
    st = rep(st,
        '                const int tocc = one ? static_cast<int>((margin_map() ? count_m_ : count_)[ni])\n'
        '                                     : occupancy(dest_l, x, y, narrow ? p.neck_disk : p.track_disk);',
        '                const int tocc = one ? cell_occ_ctx(cx, ni)\n'
        '                                     : occupancy_ctx(cx, dest_l, x, y, narrow ? p.neck_disk : p.track_disk);',
        'cheur_tocc')
    # search_window goals, sources, fast track loop, general track loop, via loop
    st = rep(st,
        '        if (hard_ && count_m_[gn] > 0) continue;',
        '        if (hard_ && cell_occ_ctx(cx, static_cast<std::size_t>(gn)) > 0) continue;',
        'sw_goal_hard')
    st = rep(st,
        '        int occ = disk_s.size() > 1 ? occ_kept(node_l(s), x, y, s, neck_s ? 1 : 0, disk_s) : occupancy(node_l(s), x, y, disk_s);',
        '        int occ = disk_s.size() > 1 ? occ_kept(node_l(s), x, y, s, neck_s ? 1 : 0, disk_s) : occupancy_ctx(cx, node_l(s), x, y, disk_s);',
        'sw_src_occ')
    st = rep(st,
        '                const uint32_t* const forbid_arr = forbid_on ? cx.forbid.data() : nullptr;',
        '                const uint32_t* const forbid_arr = forbid_on ? cx.forbid.data() : nullptr;\n'
        '                const uint8_t own_bit = cx.own_stamp_on ? (margin_map() ? kFlagOwnMargin : kFlagOwnExact) : 0u;',
        'sw_fast_own_bit')
    st = rep(st,
        '                    const int occ = static_cast<int>(cnt_arr[nb]);',
        '                    const int occ = static_cast<int>(cnt_arr[nb]) - ((nrf & own_bit) ? 1 : 0);',
        'sw_fast_occ')
    st = rep(st,
        '                    int occ = one ? static_cast<int>(cnt[nb]) : occ_kept(l, xx, yy, nb, narrow_nb ? 1 : 0, disk);',
        '                    int occ = one ? cell_occ_ctx(cx, static_cast<std::size_t>(nb)) : occ_kept(l, xx, yy, nb, narrow_nb ? 1 : 0, disk);',
        'sw_gen_occ')
    st = rep(st,
        '                    if (hard_ && cnt[nb] > 0) continue;',
        '                    if (hard_ && cell_occ_ctx(cx, static_cast<std::size_t>(nb)) > 0) continue;',
        'sw_via_cand_hard')
    st = rep(st,
        '                                tocc = static_cast<int>(cnt[nb]);',
        '                                tocc = cell_occ_ctx(cx, static_cast<std::size_t>(nb));',
        'sw_via_tocc1')
    st = rep(st,
        '                                tocc = one ? static_cast<int>(cnt[nb])\n'
        '                                           : occ_kept(l2, x, y, nb, narrow_nb ? 1 : 0, narrow_nb ? p.neck_disk : p.track_disk);',
        '                                tocc = one ? cell_occ_ctx(cx, static_cast<std::size_t>(nb))\n'
        '                                           : occ_kept(l2, x, y, nb, narrow_nb ? 1 : 0, narrow_nb ? p.neck_disk : p.track_disk);',
        'sw_via_tocc2')
    # path_crosses
    st = rep(st,
        '            } else if (penalised() && want_clean_ && path_crosses(net, path)) {',
        '            } else if (penalised() && want_clean_ && path_crosses(cx, net, path)) {',
        'pc_call1')
    st = rep(st,
        '                if (search(cx, net, pad_terms, tb, w[0], w[1], w[2], w[3], alt) && !path_crosses(net, alt)) path.swap(alt);',
        '                if (search(cx, net, pad_terms, tb, w[0], w[1], w[2], w[3], alt) && !path_crosses(cx, net, alt)) path.swap(alt);',
        'pc_call2')
    st = rep(st,
        '        } else if (found && !full && penalised() && want_clean_ && path_crosses(net, path)) {',
        '        } else if (found && !full && penalised() && want_clean_ && path_crosses(cx, net, path)) {',
        'pc_call3')
    st = rep(st,
        '            if (search(cx, net, tree, pbox, w[0], w[1], w[2], w[3], alt) && !path_crosses(net, alt)) path.swap(alt);',
        '            if (search(cx, net, tree, pbox, w[0], w[1], w[2], w[3], alt) && !path_crosses(cx, net, alt)) path.swap(alt);',
        'pc_call4')
    st = rep(st,
        'bool GridRouter::path_crosses(int net, const std::vector<int>& path) const {\n'
        '    const NetPlan& p = plans_[net];\n'
        '    for (std::size_t k = 0; k < path.size(); ++k) {\n'
        '        const int n = path[k];\n'
        '        const int l = node_l(n), x = node_x(n), y = node_y(n);\n'
        '        if (occupancy_exact(l, x, y, p.track_disk) > 0) return true;\n'
        '        if (k + 1 < path.size() && node_l(path[k + 1]) != l)\n'
        '            for (int ll = 0; ll < nl_; ++ll)\n'
        '                if (occupancy_exact(ll, x, y, p.via_disk) > 0) return true;\n'
        '    }\n'
        '    return false;\n'
        '}',
        'bool GridRouter::path_crosses(const Ctx& cx, int net, const std::vector<int>& path) const {\n'
        '    const NetPlan& p = plans_[net];\n'
        '    for (std::size_t k = 0; k < path.size(); ++k) {\n'
        '        const int n = path[k];\n'
        '        const int l = node_l(n), x = node_x(n), y = node_y(n);\n'
        '        if (occupancy_exact_ctx(cx, l, x, y, p.track_disk) > 0) return true;\n'
        '        if (k + 1 < path.size() && node_l(path[k + 1]) != l)\n'
        '            for (int ll = 0; ll < nl_; ++ll)\n'
        '                if (occupancy_exact_ctx(cx, ll, x, y, p.via_disk) > 0) return true;\n'
        '    }\n'
        '    return false;\n'
        '}',
        'path_crosses_def')
    rs.write_text(st)

    # 3. src/router_negotiate.cpp
    rn = src / 'src/router_negotiate.cpp'
    nt = rn.read_text()
    if '#include <cstdlib>' not in nt:
        nt = rep(nt, '#include "router_internal.hpp"', '#include "router_internal.hpp"\n#include <cstdlib>', 'rn_cstdlib')
    nt = rep(nt,
        'void GridRouter::route_pass(const std::vector<int>& todo, bool partial) {',
        'void GridRouter::route_pass(const std::vector<int>& todo, bool partial) {\n' + JACOBI_PAR_HOOK,
        'route_pass_hook')
    rn.write_text(nt)

    # 4. src/router_endgame.cpp
    re_f = src / 'src/router_endgame.cpp'
    et = re_f.read_text()
    if '#include <cstdlib>' not in et:
        et = rep(et, '#include "router_internal.hpp"', '#include "router_internal.hpp"\n#include <cstdlib>', 're_cstdlib')
    et = rep(et,
        'void GridRouter::settle_conflicts(Ctx& cx, const std::vector<int>& order, EndgameTally& t) {',
        'void GridRouter::settle_conflicts(Ctx& cx, const std::vector<int>& order, EndgameTally& t) {\n' + ENDGAME_PAR_HOOK,
        'eg_hook')
    et = rep(et,
        'void GridRouter::second_chance(Ctx& cx, const std::vector<int>& order, int first_pass, EndgameTally& t) {',
        'void GridRouter::second_chance(Ctx& cx, const std::vector<int>& order, int first_pass, EndgameTally& t) {\n' + SC_PAR_HOOK,
        'sc_hook')
    re_f.write_text(et)

    # 5. src/router_cleanup.cpp
    rc = src / 'src/router_cleanup.cpp'
    ct = rc.read_text()
    if '#include <cstdlib>' not in ct:
        ct = rep(ct, '#include "router_internal.hpp"', '#include "router_internal.hpp"\n#include <cstdlib>', 'rc_cstdlib')
    ct = rep(ct,
        'void GridRouter::cleanup(RouteResult& res, const std::vector<int>& order) {',
        'void GridRouter::cleanup(RouteResult& res, const std::vector<int>& order) {\n' + CLEANUP_PAR_HOOK,
        'cleanup_hook')
    rc.write_text(ct)


def build_stage(stage: Path, repo: Path = REPO, compiler_args=None):
    src = stage / 'source'
    bld = stage / 'build'
    sig = hashlib.sha256((OWN_STAMP_METHODS + JACOBI_PAR_HOOK + ENDGAME_PAR_HOOK + SC_PAR_HOOK + CLEANUP_PAR_HOOK).encode()).hexdigest()
    sig_file = stage / 'hook.sha'
    exe_name = 'hyperroute.exe' if os.name == 'nt' else 'hyperroute'
    if (bld / exe_name).exists() and sig_file.exists() and sig_file.read_text().strip() == sig:
        return bld / exe_name
    if stage.exists():
        shutil.rmtree(stage)
    stage.mkdir(parents=True)
    src.mkdir(parents=True)
    for item in ('CMakeLists.txt', 'cmake', 'include', 'src'):
        p = repo / item
        if p.is_dir():
            shutil.copytree(p, src / item)
        elif p.exists():
            shutil.copy2(p, src / item)
    patch_tree(src)
    cfg = ['cmake', '-S', str(src), '-B', str(bld), '-DCMAKE_BUILD_TYPE=Release',
           '-DKR_BUILD_TESTS=OFF', '-DKR_NATIVE_GPU=OFF', *(compiler_args or [])]
    subprocess.run(cfg, check=True)
    subprocess.run(['cmake', '--build', str(bld), '--target', 'hyperroute', '-j', '12'], check=True)
    sig_file.write_text(sig + '\n')
    return bld / exe_name


if __name__ == '__main__':
    stage = Path(sys.argv[1]) if len(sys.argv) > 1 else Path.home() / 'Library/Caches/hyperroute-item19/wide-batch-par'
    exe = build_stage(stage)
    print('built:', exe)
