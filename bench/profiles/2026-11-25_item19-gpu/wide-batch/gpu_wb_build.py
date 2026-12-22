# SPDX-License-Identifier: AGPL-3.0-or-later
"""Build HyperRoute with both parallel wide-batch CPU and VRAM-resident RX 9070 XT GPU wide-batch support."""
import hashlib
from pathlib import Path
import shutil
import subprocess
import sys

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[3] if len(HERE.parents) > 3 else HERE.parent
sys.path.insert(0, str(HERE))
import parallel_wb as pw

GPU_MEMBERS = r'''
    // Wide-batch GPU solver state (optional runtime-loaded hr_gpu_wb.dll via HR_GPU_WB_DLL)
    struct Seed;
    mutable kr::gpu_wb::Api gpu_wb_;
    mutable std::vector<std::vector<HrGpuTermCell>> gpu_term_cells_;
    void ensure_gpu_wb();
    void collect_own_cells(int net, const NetState& st, bool want_margin,
                           std::vector<uint32_t>& exact_out, std::vector<uint32_t>& margin_out) const;
    bool route_wave_gpu(const std::vector<int>& W, const std::vector<NetState>& old_states,
                        const std::vector<Seed>& seeds);
'''

GPU_IMPL = r'''
void GridRouter::collect_own_cells(int net, const NetState& st, bool want_margin,
                                   std::vector<uint32_t>& exact_out, std::vector<uint32_t>& margin_out) const {
    if (st.conns.empty()) return;
    const NetPlan& p = plans_[static_cast<std::size_t>(net)];
    const TrackStampClass& tc_wide = track_stamp_classes_[static_cast<std::size_t>(p.track_stamp_class)];
    const TrackStampClass& tc_neck = track_stamp_classes_[static_cast<std::size_t>(p.neck_stamp_class)];
    const ViaStampClass* vc = p.via_stamp_class >= 0 ? &via_stamp_classes_[static_cast<std::size_t>(p.via_stamp_class)] : nullptr;
    auto push_track = [&](const std::vector<StampOff>& offs, std::vector<uint32_t>& dst,
                          std::size_t loff, std::size_t base_c, int x, int y, bool interior) {
        for (const auto& o : offs) {
            const int xx = x + o.dx, yy = y + o.dy;
            if (!interior && (xx < 0 || xx >= nx_ || yy < 0 || yy >= ny_)) continue;
            const std::size_t cc = static_cast<std::size_t>(static_cast<std::ptrdiff_t>(base_c) + o.lin);
            dst.push_back(static_cast<uint32_t>(loff + cc));
        }
    };
    auto push_via = [&](const std::vector<StampOff>& offs, std::vector<uint32_t>& dst,
                        std::size_t base_c, int x, int y, bool interior) {
        for (const auto& o : offs) {
            const int xx = x + o.dx, yy = y + o.dy;
            if (!interior && (xx < 0 || xx >= nx_ || yy < 0 || yy >= ny_)) continue;
            const std::size_t cc = static_cast<std::size_t>(static_cast<std::ptrdiff_t>(base_c) + o.lin);
            for (int ll = 0; ll < nl_; ++ll)
                dst.push_back(static_cast<uint32_t>(static_cast<std::size_t>(ll) * layer_cells_ + cc));
        }
    };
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
                push_via(vc->exact, exact_out, base_c, x, y, interior);
                if (want_margin) push_via(vc->margin, margin_out, base_c, x, y, interior);
                nn = n;
                x2 = x;
                y2 = y;
            }
            const bool narrow = c.narrow[k] || (k + 1 < sz && nn != n && c.narrow[k + 1]);
            const TrackStampClass& tc = narrow ? tc_neck : tc_wide;
            if (static_cast<unsigned>(x2 - x + 1) > 2u || static_cast<unsigned>(y2 - y + 1) > 2u) {
                stamp_segment_by_distance(l, x, y, x2, y2, tc.rs, tc.tx, [&](std::size_t i, std::size_t, int, int, bool exact) {
                    if (exact) exact_out.push_back(static_cast<uint32_t>(i));
                    else if (want_margin) margin_out.push_back(static_cast<uint32_t>(i));
                });
                continue;
            }
            const int s = (y2 - y + 1) * 3 + (x2 - x + 1);
            const std::size_t loff = static_cast<std::size_t>(l) * layer_cells_;
            const bool interior = x >= tc.reach && x < nx_ - tc.reach && y >= tc.reach && y < ny_ - tc.reach;
            push_track(tc.exact[s], exact_out, loff, base_c, x, y, interior);
            if (want_margin) push_track(tc.margin[s], margin_out, loff, base_c, x, y, interior);
        }
    }
}

void GridRouter::ensure_gpu_wb() {
    if (gpu_wb_.attempted) return;
    gpu_wb_.attempted = true;
    const char* dll = std::getenv("HR_GPU_WB_DLL");
    if (!dll || !*dll) return;
    const auto t0 = std::chrono::steady_clock::now();
    if (!gpu_wb_.load(dll)) return;

    // 1. Pre-populate all near edge_val_ slots once in parallel so GPU edge checks are O(1) loads.
    const std::size_t total_nodes = static_cast<std::size_t>(nl_) * layer_cells_;
    std::vector<int> near_nodes;
    near_nodes.reserve(edge_val_.size() / 8 + 1);
    for (std::size_t i = 0; i < total_nodes; ++i)
        if (edge_slot_[i] >= 0) near_nodes.push_back(static_cast<int>(i));
    pool_->run(
        near_nodes.size(),
        [&](std::size_t t, std::size_t k) {
            Ctx& wcx = worker_ctx(t);
            const int n = near_nodes[k];
            int l, x, y;
            decode(n, l, x, y);
            for (int d = 0; d < 8; ++d) {
                const int xx = x + kDx[d], yy = y + kDy[d];
                if (xx < 0 || yy < 0 || xx >= nx_ || yy >= ny_) continue;
                (void)edge_blocker(wcx, n, d);
            }
        },
        [] { return false; },
        WorkerPool::Deal::Spread, 0);

    std::vector<int32_t> flat_edge_val(edge_val_.size(), kFree);
    for (std::size_t i = 0; i < edge_val_.size(); ++i) {
        const int32_t v = edge_val_[i].load(std::memory_order_relaxed);
        flat_edge_val[i] = (v == kUnknown) ? kFree : v;
    }

    // 2. Precompute exact_ok 8-bit exit masks for every terminal cell of default-class routable nets.
    gpu_term_cells_.assign(plans_.size(), {});
    std::vector<int> def_nets;
    for (std::size_t ni = 0; ni < plans_.size(); ++ni) {
        const NetPlan& p = plans_[ni];
        const bool single = p.track_disk.size() == 1 && p.track_disk[0].dx == 0 && p.track_disk[0].dy == 0;
        if (p.routable && !p.fanout && single && !p.has_neck) def_nets.push_back(static_cast<int>(ni));
    }
    pool_->run(
        def_nets.size(),
        [&](std::size_t t, std::size_t k) {
            Ctx& wcx = worker_ctx(t);
            const int ni = def_nets[k];
            const NetPlan& p = plans_[static_cast<std::size_t>(ni)];
            std::vector<int> uniq;
            for (const auto& pt : p.terms) uniq.insert(uniq.end(), pt.begin(), pt.end());
            std::sort(uniq.begin(), uniq.end());
            uniq.erase(std::unique(uniq.begin(), uniq.end()), uniq.end());
            auto& dst = gpu_term_cells_[static_cast<std::size_t>(ni)];
            dst.reserve(uniq.size());
            for (int tn : uniq) {
                int l, x, y;
                decode(tn, l, x, y);
                uint8_t mask = 0;
                const Vec2 ca = center(x, y);
                for (int d = 0; d < 8; ++d) {
                    const int xx = x + kDx[d], yy = y + kDy[d];
                    if (xx < 0 || yy < 0 || xx >= nx_ || yy >= ny_) continue;
                    if (exact_ok(wcx, ni, l, ca, center(xx, yy), p.w)) mask |= static_cast<uint8_t>(1u << d);
                }
                dst.push_back({tn, mask, {0, 0, 0}});
            }
        },
        [] { return false; },
        WorkerPool::Deal::Spread, 0);

    // 3. Pack dir_step, bend_tab, via_classes and upload static board to RX 9070 XT VRAM.
    std::vector<float> flat_dir_step(static_cast<std::size_t>(nl_) * 8u, 1.0f);
    for (int l = 0; l < nl_; ++l)
        for (int d = 0; d < 8; ++d) flat_dir_step[static_cast<std::size_t>(l) * 8u + d] = dir_step_[l][d];
    float bend_tab[72];
    for (int a = 0; a < 9; ++a)
        for (int d = 0; d < 8; ++d) {
            const float bc = static_cast<float>(opt_.bend_cost);
            int diff = std::abs(a - d);
            diff = std::min(diff, 8 - diff);
            bend_tab[a * 8 + d] = (a >= 8 || a == d) ? 0.0f : diff == 1 ? bc : diff == 2 ? 2 * bc : 8 * bc;
        }
    std::vector<std::vector<uint8_t>> vc_sites(via_classes_.size());
    std::vector<std::vector<HrGpuViaSpan>> vc_spans(via_classes_.size());
    std::vector<std::vector<HrGpuOffset>> vc_disks(via_classes_.size());
    std::vector<HrGpuViaClassDesc> vc_descs(via_classes_.size());
    for (std::size_t i = 0; i < via_classes_.size(); ++i) {
        const auto& vc = via_classes_[i];
        vc_sites[i].resize(vc.sites.size());
        for (std::size_t s = 0; s < vc.sites.size(); ++s) vc_sites[i][s] = static_cast<uint8_t>(vc.sites[s]);
        vc_spans[i].reserve(vc.spans.size());
        for (const auto& sp : vc.spans) vc_spans[i].push_back({sp.dy, sp.dx0, sp.dx1});
        vc_disks[i].reserve(vc.disk.size());
        for (const auto& o : vc.disk) vc_disks[i].push_back({o.dx, o.dy});
        vc_descs[i] = {
            vc_sites[i].data(), vc_spans[i].data(), static_cast<uint32_t>(vc_spans[i].size()),
            vc_disks[i].data(), static_cast<uint32_t>(vc_disks[i].size()), vc.r
        };
    }
    const char* cap_env = std::getenv("HR_GPU_SCRATCH_MB");
    const uint32_t scratch_cells = cap_env && std::atoi(cap_env) > 0
        ? static_cast<uint32_t>(std::atoi(cap_env)) * (1048576u / 36u)
        : (48u << 20);
    HrGpuBoardStatic bs{
        nl_, nx_, ny_, cf_, cnx_, cny_, blk_nx_, blk_ny_,
        static_cell_.data(), no_via_.data(), edge_slot_.data(), flat_edge_val.data(),
        static_cast<uint32_t>(flat_edge_val.size() / 8u),
        flat_dir_step.data(), bend_tab,
        vc_descs.data(), static_cast<uint32_t>(vc_descs.size()),
        scratch_cells
    };
    char dev[256] = {}, err[512] = {};
    gpu_wb_.ctx = gpu_wb_.create(&bs, dev, sizeof(dev), err, sizeof(err));
    gpu_wb_.init_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    if (!gpu_wb_.ctx) {
        std::cerr << "[gpu_wb] create failed: " << err << "\n";
        return;
    }
    gpu_wb_.device_name = dev;
    gpu_wb_.ready = true;
}

bool GridRouter::route_wave_gpu(const std::vector<int>& W, const std::vector<NetState>& old_states,
                                const std::vector<Seed>& seeds) {
    ensure_gpu_wb();
    if (!gpu_wb_.ready) return false;
    const int min_batch = std::getenv("HR_GPU_MIN_BATCH") ? std::max(1, std::atoi(std::getenv("HR_GPU_MIN_BATCH"))) : 8;
    if (static_cast<int>(W.size()) < min_batch) return false;
    const uint32_t max_win_cells = std::getenv("HR_GPU_MAX_WIN")
        ? static_cast<uint32_t>(std::strtoul(std::getenv("HR_GPU_MAX_WIN"), nullptr, 10))
        : 4000000u;
    const float gpu_hw = (!hard_ && std::getenv("HR_GPU_HW") && std::atof(std::getenv("HR_GPU_HW")) >= 1.0)
        ? static_cast<float>(std::atof(std::getenv("HR_GPU_HW")))
        : static_cast<float>(opt_.astar_weight);
    const bool hetero = std::getenv("HR_GPU_HETERO") && std::atoi(std::getenv("HR_GPU_HETERO")) > 0;
    const double max_hpwl = std::getenv("HR_GPU_MAX_HPWL") ? std::atof(std::getenv("HR_GPU_MAX_HPWL")) : 1200.0;
    const std::size_t max_pads = std::getenv("HR_GPU_MAX_PADS") ? static_cast<std::size_t>(std::max(2, std::atoi(std::getenv("HR_GPU_MAX_PADS")))) : 16u;
    const uint32_t path_cap = 4096u;
    char err[512] = {};

    // In HR_GPU_HETERO=1 mode: split W into small/medium GPU-friendly nets vs large/power CPU nets,
    // and run RX 9070 XT (in gpu_thr, touching zero Ctx) CONCURRENTLY with all 16 CPU cores on pool_!
    if (hetero) {
        struct HWaveNet {
            std::size_t wi = 0;
            int net = -1;
            std::size_t np = 0;
            bool groups = false;
            std::vector<uint8_t> in_tree;
            std::vector<uint8_t> connected;
            std::vector<int> tree_nodes;
            std::vector<Vec2> pad_pos;
            std::vector<double> near_d;
            std::vector<int32_t> own_vias;
            uint32_t own_exact_off = 0, own_exact_cnt = 0;
            uint32_t own_margin_off = 0, own_margin_cnt = 0;
            bool done = false;
            bool needs_cpu_finish = false;
        };
        std::vector<std::size_t> gpu_wi, cpu_wi;
        for (std::size_t k = 0; k < W.size(); ++k) {
            const int n = W[k];
            const NetPlan& p = plans_[static_cast<std::size_t>(n)];
            const bool single = p.track_disk.size() == 1 && p.track_disk[0].dx == 0 && p.track_disk[0].dy == 0;
            const bool elig = single && !p.has_neck && !p.fanout && !soft_margin_on_ &&
                              p.via_class >= 0 && via_classes_[static_cast<std::size_t>(p.via_class)].mask_owners.empty() &&
                              (p.hpwl / g_) <= max_hpwl && p.terms.size() <= max_pads;
            if (elig) gpu_wi.push_back(k);
            else cpu_wi.push_back(k);
        }
        if (static_cast<int>(gpu_wi.size()) < min_batch) return false;

        // Sort CPU nets LPT (largest HPWL first) so +5V / GND start immediately on core 0 & 1!
        std::stable_sort(cpu_wi.begin(), cpu_wi.end(), [&](std::size_t a, std::size_t b) {
            return plans_[W[a]].hpwl > plans_[W[b]].hpwl;
        });

        std::vector<HWaveNet> gnets;
        bool gpu_ok = true;
        std::thread gpu_thr([&]() {
            HrGpuBoardDynamic dyn{
                count_.data(), hard_ ? count_m_.data() : nullptr,
                site_occ_.data(), hard_ ? site_m_nz_.data() : nullptr,
                blk_nz_.data(), hard_ ? blk_nz_m_.data() : nullptr,
                hist_.data(), hard_ ? 1 : 0
            };
            if (gpu_wb_.sync_dynamic(gpu_wb_.ctx, &dyn, err, sizeof(err)) != 0) {
                std::cerr << "[gpu_wb] hetero sync_dynamic failed: " << err << "\n";
                gpu_ok = false;
                return;
            }
            const auto tprep0 = std::chrono::steady_clock::now();
            std::vector<uint32_t> own_exact_all, own_margin_all;
            gnets.reserve(gpu_wi.size());
            for (std::size_t k : gpu_wi) {
                const int n = W[k];
                const NetPlan& p = plans_[static_cast<std::size_t>(n)];
                HWaveNet wn;
                wn.wi = k;
                wn.net = n;
                wn.own_exact_off = static_cast<uint32_t>(own_exact_all.size());
                wn.own_margin_off = static_cast<uint32_t>(own_margin_all.size());
                collect_own_cells(n, old_states[k], hard_, own_exact_all, own_margin_all);
                wn.own_exact_cnt = static_cast<uint32_t>(own_exact_all.size()) - wn.own_exact_off;
                wn.own_margin_cnt = static_cast<uint32_t>(own_margin_all.size()) - wn.own_margin_off;

                NetState& st = states_[static_cast<std::size_t>(n)];
                st.conns.clear();
                st.junctions.clear();
                wn.np = p.terms.size();
                if (st.unreachable.size() != wn.np) st.unreachable.assign(wn.np, 0);
                st.connections = std::max(0, p.on_board - 1);
                st.routed = 0;
                wn.groups = p.group.size() == wn.np;
                wn.in_tree.assign(wn.np, 0);
                wn.connected.assign(wn.np, 0);
                wn.pad_pos.resize(wn.np);
                const Net& bn = b_.nets[static_cast<std::size_t>(n)];
                for (std::size_t j = 0; j < wn.np; ++j) wn.pad_pos[j] = b_.pads[bn.pads[j]].pos;
                wn.near_d.assign(wn.np, std::numeric_limits<double>::infinity());
                auto group_terms = [&](std::size_t j) -> const std::vector<int>& {
                    return wn.groups ? p.terms[static_cast<std::size_t>(p.rep[j])] : p.terms[j];
                };
                auto join = [&](std::size_t j) {
                    for (std::size_t m = 0; m < wn.np; ++m) {
                        const bool mate = m == j || (wn.groups && p.group[j] >= 0 && p.rep[m] == p.rep[j]);
                        if (!mate || wn.connected[m]) continue;
                        wn.connected[m] = 1;
                        wn.in_tree[m] = 1;
                        for (int tn : p.terms[m]) wn.tree_nodes.push_back(tn);
                        for (std::size_t q = 0; q < wn.np; ++q) {
                            if (wn.in_tree[q]) continue;
                            const double d = norm(wn.pad_pos[q] - wn.pad_pos[m]);
                            if (d < wn.near_d[q]) wn.near_d[q] = d;
                        }
                    }
                };
                auto add_path_vias = [&](const std::vector<int>& path) {
                    if (p.via < 0) return;
                    auto disk = disk_offsets(p.via_spacing, g_);
                    for (std::size_t i = 0; i + 1 < path.size(); ++i) {
                        if (node_l(path[i]) == node_l(path[i + 1])) continue;
                        const int vx = node_x(path[i]), vy = node_y(path[i]);
                        for (const auto& o : disk) {
                            const int xx = vx + o.dx, yy = vy + o.dy;
                            if (xx < 0 || yy < 0 || xx >= nx_ || yy >= ny_) continue;
                            if (len2(o.dx, o.dy) * g_ >= p.via_spacing - 1e-9) continue;
                            wn.own_vias.push_back(yy * nx_ + xx);
                        }
                    }
                };
                std::size_t in_count = 0;
                if (seeds[k].ok && !seeds[k].pads.empty()) {
                    for (std::size_t j = 0; j < wn.np; ++j)
                        if (seeds[k].pads[j] && !p.terms[j].empty()) { ++in_count; join(j); }
                    for (const auto& c : seeds[k].conns) {
                        add_path_vias(c.nodes);
                        st.junctions.push_back(c.nodes.front());
                        st.junctions.push_back(c.nodes.back());
                        for (int tn : c.nodes) wn.tree_nodes.push_back(tn);
                        st.conns.push_back(c);
                    }
                }
                if (in_count == 0) {
                    std::size_t first = wn.np;
                    for (std::size_t j = 0; j < wn.np; ++j)
                        if (!group_terms(j).empty()) { first = j; break; }
                    if (first == wn.np) {
                        st.routed = routed_count(n, wn.connected);
                        wn.done = true;
                    } else {
                        join(first);
                    }
                }
                gnets.push_back(std::move(wn));
            }
            gpu_wb_.prep_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tprep0).count();
            if (gpu_wb_.upload_own(gpu_wb_.ctx, own_exact_all.data(), static_cast<uint32_t>(own_exact_all.size()),
                                   own_margin_all.data(), static_cast<uint32_t>(own_margin_all.size()), err, sizeof(err)) != 0) {
                std::cerr << "[gpu_wb] hetero upload_own failed: " << err << "\n";
                gpu_ok = false;
                return;
            }
            while (!out_of_time()) {
                std::vector<std::size_t> active;
                for (std::size_t gi = 0; gi < gnets.size(); ++gi)
                    if (!gnets[gi].done) active.push_back(gi);
                if (active.empty()) break;
                if (static_cast<int>(active.size()) < min_batch) {
                    for (std::size_t gi : active) {
                        gnets[gi].done = true;
                        gnets[gi].needs_cpu_finish = true;
                    }
                    break;
                }
                const auto tp0 = std::chrono::steady_clock::now();
                std::vector<HrGpuJobDesc> jobs;
                std::vector<std::size_t> job_gi, job_pad;
                std::vector<int32_t> all_src, all_goal, all_ov;
                std::vector<HrGpuTermCell> all_terms;
                std::vector<uint32_t> all_corr;
                for (std::size_t gi : active) {
                    HWaveNet& wn = gnets[gi];
                    const int n = wn.net;
                    const NetPlan& p = plans_[static_cast<std::size_t>(n)];
                    NetState& st = states_[static_cast<std::size_t>(n)];
                    auto group_terms = [&](std::size_t j) -> const std::vector<int>& {
                        return wn.groups ? p.terms[static_cast<std::size_t>(p.rep[j])] : p.terms[j];
                    };
                    auto join = [&](std::size_t j) {
                        for (std::size_t m = 0; m < wn.np; ++m) {
                            const bool mate = m == j || (wn.groups && p.group[j] >= 0 && p.rep[m] == p.rep[j]);
                            if (!mate || wn.connected[m]) continue;
                            wn.connected[m] = 1;
                            wn.in_tree[m] = 1;
                            for (int tn : p.terms[m]) wn.tree_nodes.push_back(tn);
                            for (std::size_t q = 0; q < wn.np; ++q) {
                                if (wn.in_tree[q]) continue;
                                const double d = norm(wn.pad_pos[q] - wn.pad_pos[m]);
                                if (d < wn.near_d[q]) wn.near_d[q] = d;
                            }
                        }
                    };
                    for (;;) {
                        std::size_t best = wn.np;
                        double bd = 1e300;
                        for (std::size_t j = 0; j < wn.np; ++j) {
                            if (wn.in_tree[j]) continue;
                            if (wn.near_d[j] < bd) { bd = wn.near_d[j]; best = j; }
                        }
                        if (best == wn.np) {
                            st.routed = routed_count(n, wn.connected);
                            wn.done = true;
                            break;
                        }
                        wn.in_tree[best] = 1;
                        const auto& src_pad = group_terms(best);
                        if (src_pad.empty() || st.unreachable[best]) continue;
                        bool touching = false;
                        for (int tn : src_pad)
                            if (std::find(wn.tree_nodes.begin(), wn.tree_nodes.end(), tn) != wn.tree_nodes.end()) {
                                touching = true; break;
                            }
                        if (touching) { join(best); continue; }
                        Box pbox;
                        for (int tn : src_pad) pbox.add(Vec2{static_cast<double>(node_x(tn)), static_cast<double>(node_y(tn))});
                        auto dist_to_pad = [&](int node) {
                            int nl, nx, ny; decode(node, nl, nx, ny);
                            const double xd = static_cast<double>(nx), yd = static_cast<double>(ny);
                            const double dx = std::max(0.0, std::max(pbox.x0 - xd, xd - pbox.x1));
                            const double dy = std::max(0.0, std::max(pbox.y0 - yd, yd - pbox.y1));
                            return std::max(dx, dy) + (kSqrt2 - 1) * std::min(dx, dy);
                        };
                        double dmin = 1e300;
                        for (int tn : wn.tree_nodes) dmin = std::min(dmin, dist_to_pad(tn));
                        Box tb;
                        for (int tn : wn.tree_nodes) tb.add(Vec2{static_cast<double>(node_x(tn)), static_cast<double>(node_y(tn))});
                        const double box_d = std::max({0.0, tb.x0 - pbox.x1, pbox.x0 - tb.x1, tb.y0 - pbox.y1, pbox.y0 - tb.y1});
                        const bool forward = box_d >= 0.5 * dmin || dmin < 80;
                        int rx0, ry0, rx1, ry1;
                        std::vector<int32_t> srcs, goals;
                        if (forward) {
                            Box sb2 = tb; sb2.add(pbox);
                            const double sp2 = std::max(sb2.x1 - sb2.x0, sb2.y1 - sb2.y0);
                            const int mg = static_cast<int>(std::max(30.0, 0.5 * sp2));
                            rx0 = std::max(0, static_cast<int>(sb2.x0) - mg);
                            rx1 = std::min(nx_ - 1, static_cast<int>(sb2.x1) + mg);
                            ry0 = std::max(0, static_cast<int>(sb2.y0) - mg);
                            ry1 = std::min(ny_ - 1, static_cast<int>(sb2.y1) + mg);
                            srcs.assign(src_pad.begin(), src_pad.end());
                            goals.assign(wn.tree_nodes.begin(), wn.tree_nodes.end());
                        } else {
                            Box sb = pbox;
                            std::vector<int> near_tree;
                            for (int tn : wn.tree_nodes)
                                if (dist_to_pad(tn) <= dmin * 1.5 + 40) {
                                    near_tree.push_back(tn);
                                    sb.add(Vec2{static_cast<double>(node_x(tn)), static_cast<double>(node_y(tn))});
                                }
                            const double span = std::max(sb.x1 - sb.x0, sb.y1 - sb.y0);
                            const int margin = static_cast<int>(std::max(30.0, 0.5 * span));
                            rx0 = std::max(0, static_cast<int>(sb.x0) - margin);
                            rx1 = std::min(nx_ - 1, static_cast<int>(sb.x1) + margin);
                            ry0 = std::max(0, static_cast<int>(sb.y0) - margin);
                            ry1 = std::min(ny_ - 1, static_cast<int>(sb.y1) + margin);
                            srcs.assign(near_tree.begin(), near_tree.end());
                            goals.assign(src_pad.begin(), src_pad.end());
                        }
                        int tx0 = nx_, ty0 = ny_, tx1 = -1, ty1 = -1;
                        for (int gn : goals) {
                            const int gx = node_x(gn), gy = node_y(gn);
                            if (gx < rx0 || gx > rx1 || gy < ry0 || gy > ry1) continue;
                            if (gx < tx0) tx0 = gx;
                            if (gx > tx1) tx1 = gx;
                            if (gy < ty0) ty0 = gy;
                            if (gy > ty1) ty1 = gy;
                        }
                        const uint64_t ncells = static_cast<uint64_t>(nl_) * static_cast<uint64_t>(rx1 - rx0 + 1) * static_cast<uint64_t>(ry1 - ry0 + 1);
                        if (tx1 < tx0 || ncells > max_win_cells || srcs.empty()) {
                            wn.done = true;
                            wn.needs_cpu_finish = true;
                            gpu_wb_.cpu_fallback_other++;
                            break;
                        }
                        HrGpuJobDesc j{};
                        j.net = n;
                        j.via_class = p.via_class;
                        j.rx0 = rx0; j.ry0 = ry0; j.rx1 = rx1; j.ry1 = ry1;
                        j.tx0 = tx0; j.ty0 = ty0; j.tx1 = tx1; j.ty1 = ty1;
                        j.src_off = static_cast<uint32_t>(all_src.size());
                        j.src_cnt = static_cast<uint32_t>(srcs.size());
                        all_src.insert(all_src.end(), srcs.begin(), srcs.end());
                        j.goal_off = static_cast<uint32_t>(all_goal.size());
                        j.goal_cnt = static_cast<uint32_t>(goals.size());
                        all_goal.insert(all_goal.end(), goals.begin(), goals.end());
                        const auto& tc = gpu_term_cells_[static_cast<std::size_t>(n)];
                        j.term_off = static_cast<uint32_t>(all_terms.size());
                        j.term_cnt = static_cast<uint32_t>(tc.size());
                        all_terms.insert(all_terms.end(), tc.begin(), tc.end());
                        j.own_exact_off = wn.own_exact_off;
                        j.own_exact_cnt = wn.own_exact_cnt;
                        j.own_margin_off = wn.own_margin_off;
                        j.own_margin_cnt = wn.own_margin_cnt;
                        j.own_via_off = static_cast<uint32_t>(all_ov.size());
                        j.own_via_cnt = static_cast<uint32_t>(wn.own_vias.size());
                        all_ov.insert(all_ov.end(), wn.own_vias.begin(), wn.own_vias.end());
                        j.corr_off = 0; j.corr_on = 0;
                        j.pres = pres_;
                        j.via_cost = static_cast<float>(via_cost_);
                        j.hw = gpu_hw;
                        j.no_track_layers = 0u;
                        j.hard = hard_ ? 1 : 0;
                        j.allow_via = (p.via >= 0 && nl_ > 1) ? 1 : 0;
                        jobs.push_back(j);
                        job_gi.push_back(gi);
                        job_pad.push_back(best);
                        break;
                    }
                }
                gpu_wb_.prep_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tp0).count();
                if (jobs.empty()) continue;
                HrGpuBatchReq req{
                    jobs.data(), static_cast<uint32_t>(jobs.size()),
                    all_src.data(), static_cast<uint32_t>(all_src.size()),
                    all_goal.data(), static_cast<uint32_t>(all_goal.size()),
                    all_terms.data(), static_cast<uint32_t>(all_terms.size()),
                    all_ov.data(), static_cast<uint32_t>(all_ov.size()),
                    all_corr.data(), static_cast<uint32_t>(all_corr.size()),
                    path_cap
                };
                std::vector<HrGpuJobRes> res(jobs.size());
                std::vector<int32_t> paths(jobs.size() * path_cap);
                if (gpu_wb_.solve_batch(gpu_wb_.ctx, &req, res.data(), paths.data(), err, sizeof(err)) != 0) {
                    std::cerr << "[gpu_wb] hetero solve_batch failed: " << err << "\n";
                    gpu_ok = false;
                    return;
                }
                for (std::size_t ji = 0; ji < jobs.size(); ++ji) {
                    HWaveNet& wn = gnets[job_gi[ji]];
                    const int n = wn.net;
                    const NetPlan& p = plans_[static_cast<std::size_t>(n)];
                    NetState& st = states_[static_cast<std::size_t>(n)];
                    const uint32_t len = res[ji].path_len;
                    if (len == 0 || len > path_cap) {
                        wn.done = true;
                        wn.needs_cpu_finish = true;
                        gpu_wb_.gpu_miss_fallback++;
                        continue;
                    }
                    std::vector<int> path(len);
                    for (uint32_t k = 0; k < len; ++k) path[k] = paths[ji * path_cap + k];
                    if (bad_via_in_path(n, path) >= 0) {
                        wn.done = true;
                        wn.needs_cpu_finish = true;
                        gpu_wb_.gpu_via_reject++;
                        continue;
                    }
                    gpu_wb_.gpu_accepted++;
                    if (p.via >= 0) {
                        auto disk = disk_offsets(p.via_spacing, g_);
                        for (std::size_t k = 0; k + 1 < path.size(); ++k) {
                            if (node_l(path[k]) == node_l(path[k + 1])) continue;
                            const int vx = node_x(path[k]), vy = node_y(path[k]);
                            for (const auto& o : disk) {
                                const int xx = vx + o.dx, yy = vy + o.dy;
                                if (xx < 0 || yy < 0 || xx >= nx_ || yy >= ny_) continue;
                                if (len2(o.dx, o.dy) * g_ >= p.via_spacing - 1e-9) continue;
                                wn.own_vias.push_back(yy * nx_ + xx);
                            }
                        }
                    }
                    st.junctions.push_back(path.back());
                    st.junctions.push_back(path.front());
                    for (int tn : path) wn.tree_nodes.push_back(tn);
                    std::vector<uint8_t> narrow(path.size(), 0);
                    st.conns.push_back({std::move(path), std::move(narrow)});
                    const std::size_t pad = job_pad[ji];
                    for (std::size_t m = 0; m < wn.np; ++m) {
                        const bool mate = m == pad || (wn.groups && p.group[pad] >= 0 && p.rep[m] == p.rep[pad]);
                        if (!mate || wn.connected[m]) continue;
                        wn.connected[m] = 1;
                        wn.in_tree[m] = 1;
                        for (int tn : p.terms[m]) wn.tree_nodes.push_back(tn);
                        for (std::size_t q = 0; q < wn.np; ++q) {
                            if (wn.in_tree[q]) continue;
                            const double d = norm(wn.pad_pos[q] - wn.pad_pos[m]);
                            if (d < wn.near_d[q]) wn.near_d[q] = d;
                        }
                    }
                }
            }
        });

        // CONCURRENTLY on all CPU cores: route the large/power/wide nets LPT-sorted!
        if (!cpu_wi.empty()) {
            pool_->run(
                cpu_wi.size(),
                [&](std::size_t t, std::size_t ci) {
                    Ctx& cx = worker_ctx(t);
                    const std::size_t k = cpu_wi[ci];
                    const int n = W[k];
                    cx.concurrent = true;
                    cx.clipped = false;
                    cx.clip_failed = false;
                    mark_own_stamp(cx, n, old_states[k]);
                    if (seeds[k].ok) route_net_from(cx, n, seeds[k].conns, seeds[k].pads);
                    else route_net(cx, n);
                    clear_own_stamp(cx);
                    cx.concurrent = false;
                },
                [&] { return out_of_time(); },
                WorkerPool::Deal::Spread, 0);
        }
        gpu_thr.join();

        if (!gpu_ok) {
            pool_->run(
                gpu_wi.size(),
                [&](std::size_t t, std::size_t gi) {
                    Ctx& cx = worker_ctx(t);
                    const std::size_t k = gpu_wi[gi];
                    const int n = W[k];
                    cx.concurrent = true;
                    cx.clipped = false;
                    cx.clip_failed = false;
                    mark_own_stamp(cx, n, old_states[k]);
                    if (seeds[k].ok) route_net_from(cx, n, seeds[k].conns, seeds[k].pads);
                    else route_net(cx, n);
                    clear_own_stamp(cx);
                    cx.concurrent = false;
                },
                [&] { return out_of_time(); },
                WorkerPool::Deal::Spread, 0);
        } else {
            std::vector<std::size_t> missed;
            for (std::size_t gi = 0; gi < gnets.size(); ++gi)
                if (gnets[gi].needs_cpu_finish) missed.push_back(gi);
            if (!missed.empty()) {
                const auto tf0 = std::chrono::steady_clock::now();
                pool_->run(
                    missed.size(),
                    [&](std::size_t t, std::size_t mi) {
                        Ctx& cx = worker_ctx(t);
                        HWaveNet& wn = gnets[missed[mi]];
                        const int n = wn.net;
                        NetState& st = states_[static_cast<std::size_t>(n)];
                        std::vector<Conn> cur_conns = std::move(st.conns);
                        std::vector<uint8_t> cur_pads = wn.connected;
                        cx.concurrent = true;
                        cx.clipped = false;
                        cx.clip_failed = false;
                        mark_own_stamp(cx, n, old_states[wn.wi]);
                        route_net_from(cx, n, cur_conns, cur_pads);
                        clear_own_stamp(cx);
                        cx.concurrent = false;
                    },
                    [&] { return out_of_time(); },
                    WorkerPool::Deal::Spread, 0);
                gpu_wb_.fallback_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tf0).count();
            }
        }
        commit_search_tables();
        return true;
    }

    // 1. Sync dynamic occupancy & history maps to VRAM once for this wide wave.
    HrGpuBoardDynamic dyn{
        count_.data(), hard_ ? count_m_.data() : nullptr,
        site_occ_.data(), hard_ ? site_m_nz_.data() : nullptr,
        blk_nz_.data(), hard_ ? blk_nz_m_.data() : nullptr,
        hist_.data(), hard_ ? 1 : 0
    };
    if (gpu_wb_.sync_dynamic(gpu_wb_.ctx, &dyn, err, sizeof(err)) != 0) {
        std::cerr << "[gpu_wb] sync_dynamic failed: " << err << "\n";
        return false;
    }

    // 2. Partition W into GPU-eligible default-class nets and CPU-only nets.
    struct WaveNet {
        std::size_t wi = 0;
        int net = -1;
        std::size_t np = 0;
        bool groups = false;
        std::vector<uint8_t> in_tree;
        std::vector<uint8_t> connected;
        std::vector<int> tree_nodes;
        std::vector<Vec2> pad_pos;
        std::vector<double> near_d;
        std::vector<int32_t> own_vias;
        uint32_t own_exact_off = 0, own_exact_cnt = 0;
        uint32_t own_margin_off = 0, own_margin_cnt = 0;
        bool done = false;
    };
    std::vector<WaveNet> gnets;
    std::vector<std::size_t> cpu_only;
    std::vector<uint32_t> own_exact_all, own_margin_all;
    gnets.reserve(W.size());
    const auto tprep0 = std::chrono::steady_clock::now();
    for (std::size_t k = 0; k < W.size(); ++k) {
        const int n = W[k];
        const NetPlan& p = plans_[static_cast<std::size_t>(n)];
        const bool single = p.track_disk.size() == 1 && p.track_disk[0].dx == 0 && p.track_disk[0].dy == 0;
        const bool elig = single && !p.has_neck && !p.fanout && !soft_margin_on_ &&
                          p.via_class >= 0 && via_classes_[static_cast<std::size_t>(p.via_class)].mask_owners.empty();
        if (!elig) {
            cpu_only.push_back(k);
            continue;
        }
        WaveNet wn;
        wn.wi = k;
        wn.net = n;
        wn.own_exact_off = static_cast<uint32_t>(own_exact_all.size());
        wn.own_margin_off = static_cast<uint32_t>(own_margin_all.size());
        collect_own_cells(n, old_states[k], hard_, own_exact_all, own_margin_all);
        wn.own_exact_cnt = static_cast<uint32_t>(own_exact_all.size()) - wn.own_exact_off;
        wn.own_margin_cnt = static_cast<uint32_t>(own_margin_all.size()) - wn.own_margin_off;

        // Initialize incremental Prim tree state matching route_net_work().
        NetState& st = states_[static_cast<std::size_t>(n)];
        st.conns.clear();
        st.junctions.clear();
        wn.np = p.terms.size();
        if (st.unreachable.size() != wn.np) st.unreachable.assign(wn.np, 0);
        st.connections = std::max(0, p.on_board - 1);
        st.routed = 0;
        wn.groups = p.group.size() == wn.np;
        wn.in_tree.assign(wn.np, 0);
        wn.connected.assign(wn.np, 0);
        wn.pad_pos.resize(wn.np);
        const Net& bn = b_.nets[static_cast<std::size_t>(n)];
        for (std::size_t j = 0; j < wn.np; ++j) wn.pad_pos[j] = b_.pads[bn.pads[j]].pos;
        wn.near_d.assign(wn.np, std::numeric_limits<double>::infinity());

        auto add_target = [&](int node) {
            wn.tree_nodes.push_back(node);
        };
        auto add_tree_pt = [&](Vec2 tp) {
            for (std::size_t j = 0; j < wn.np; ++j) {
                if (wn.in_tree[j]) continue;
                const double d = norm(wn.pad_pos[j] - tp);
                if (d < wn.near_d[j]) wn.near_d[j] = d;
            }
        };
        auto group_terms = [&](std::size_t j) -> const std::vector<int>& {
            return wn.groups ? p.terms[static_cast<std::size_t>(p.rep[j])] : p.terms[j];
        };
        auto join = [&](std::size_t j) {
            for (std::size_t m = 0; m < wn.np; ++m) {
                const bool mate = m == j || (wn.groups && p.group[j] >= 0 && p.rep[m] == p.rep[j]);
                if (!mate || wn.connected[m]) continue;
                wn.connected[m] = 1;
                wn.in_tree[m] = 1;
                for (int tn : p.terms[m]) add_target(tn);
                add_tree_pt(wn.pad_pos[m]);
            }
        };
        auto add_path_vias = [&](const std::vector<int>& path) {
            if (p.via < 0) return;
            auto disk = disk_offsets(p.via_spacing, g_);
            for (std::size_t i = 0; i + 1 < path.size(); ++i) {
                if (node_l(path[i]) == node_l(path[i + 1])) continue;
                const int vx = node_x(path[i]), vy = node_y(path[i]);
                for (const auto& o : disk) {
                    const int xx = vx + o.dx, yy = vy + o.dy;
                    if (xx < 0 || yy < 0 || xx >= nx_ || yy >= ny_) continue;
                    if (len2(o.dx, o.dy) * g_ >= p.via_spacing - 1e-9) continue;
                    wn.own_vias.push_back(yy * nx_ + xx);
                }
            }
        };

        std::size_t in_count = 0;
        if (seeds[k].ok && !seeds[k].pads.empty()) {
            for (std::size_t j = 0; j < wn.np; ++j)
                if (seeds[k].pads[j] && !p.terms[j].empty()) {
                    ++in_count;
                    join(j);
                }
            for (const auto& c : seeds[k].conns) {
                add_path_vias(c.nodes);
                st.junctions.push_back(c.nodes.front());
                st.junctions.push_back(c.nodes.back());
                for (int tn : c.nodes) add_target(tn);
                st.conns.push_back(c);
            }
        }
        if (in_count == 0) {
            std::size_t first = wn.np;
            for (std::size_t j = 0; j < wn.np; ++j)
                if (!group_terms(j).empty()) {
                    first = j;
                    break;
                }
            if (first == wn.np) {
                st.routed = routed_count(n, wn.connected);
                wn.done = true;
            } else {
                join(first);
            }
        }
        gnets.push_back(std::move(wn));
    }
    gpu_wb_.prep_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tprep0).count();

    if (gpu_wb_.upload_own(gpu_wb_.ctx, own_exact_all.data(), static_cast<uint32_t>(own_exact_all.size()),
                           own_margin_all.data(), static_cast<uint32_t>(own_margin_all.size()), err, sizeof(err)) != 0) {
        std::cerr << "[gpu_wb] upload_own failed: " << err << "\n";
        return false;
    }

    // Helper to finish any remaining pads of a WaveNet on a CPU worker cleanly.
    auto finish_net_cpu = [&](Ctx& cx, WaveNet& wn) {
        const int n = wn.net;
        NetState& st = states_[static_cast<std::size_t>(n)];
        std::vector<Conn> cur_conns = std::move(st.conns);
        std::vector<uint8_t> cur_pads = wn.connected;
        cx.concurrent = true;
        cx.clipped = false;
        cx.clip_failed = false;
        mark_own_stamp(cx, n, old_states[wn.wi]);
        route_net_from(cx, n, cur_conns, cur_pads);
        clear_own_stamp(cx);
        cx.concurrent = false;
        wn.done = true;
    };

    // 3. Lockstep connection rounds across all active GPU-eligible nets!
    struct RoundItem {
        std::size_t gi = 0;
        std::size_t pad = 0;
        bool use_gpu = false;
        HrGpuJobDesc job{};
        std::vector<int32_t> sources;
        std::vector<int32_t> goals;
        std::vector<uint32_t> corr_bits;
    };
    while (!out_of_time()) {
        std::vector<std::size_t> active;
        for (std::size_t gi = 0; gi < gnets.size(); ++gi)
            if (!gnets[gi].done) active.push_back(gi);
        if (active.empty()) break;

        if (static_cast<int>(active.size()) < min_batch) {
            // Tail (just the 1-2 huge power/GND nets): finish cleanly in parallel on CPU workers.
            const auto tf0 = std::chrono::steady_clock::now();
            pool_->run(
                active.size(),
                [&](std::size_t t, std::size_t idx) { finish_net_cpu(worker_ctx(t), gnets[active[idx]]); },
                [&] { return out_of_time(); },
                WorkerPool::Deal::Spread, 0);
            gpu_wb_.fallback_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tf0).count();
            break;
        }

        const auto tp0 = std::chrono::steady_clock::now();
        std::vector<RoundItem> items(active.size());
        std::vector<uint8_t> needs_route(active.size(), 0);
        pool_->run(
            active.size(),
            [&](std::size_t t, std::size_t idx) {
                Ctx& cx = worker_ctx(t);
                WaveNet& wn = gnets[active[idx]];
                const int n = wn.net;
                const NetPlan& p = plans_[static_cast<std::size_t>(n)];
                NetState& st = states_[static_cast<std::size_t>(n)];
                auto group_terms = [&](std::size_t j) -> const std::vector<int>& {
                    return wn.groups ? p.terms[static_cast<std::size_t>(p.rep[j])] : p.terms[j];
                };
                auto join = [&](std::size_t j) {
                    for (std::size_t m = 0; m < wn.np; ++m) {
                        const bool mate = m == j || (wn.groups && p.group[j] >= 0 && p.rep[m] == p.rep[j]);
                        if (!mate || wn.connected[m]) continue;
                        wn.connected[m] = 1;
                        wn.in_tree[m] = 1;
                        for (int tn : p.terms[m]) wn.tree_nodes.push_back(tn);
                        for (std::size_t q = 0; q < wn.np; ++q) {
                            if (wn.in_tree[q]) continue;
                            const double d = norm(wn.pad_pos[q] - wn.pad_pos[m]);
                            if (d < wn.near_d[q]) wn.near_d[q] = d;
                        }
                    }
                };
                // Advance past empty/touching/unreachable pads until one pad needs routing or net finishes.
                for (;;) {
                    std::size_t best = wn.np;
                    double bd = 1e300;
                    for (std::size_t j = 0; j < wn.np; ++j) {
                        if (wn.in_tree[j]) continue;
                        if (wn.near_d[j] < bd) {
                            bd = wn.near_d[j];
                            best = j;
                        }
                    }
                    if (best == wn.np) {
                        st.routed = routed_count(n, wn.connected);
                        wn.done = true;
                        return;
                    }
                    wn.in_tree[best] = 1;
                    const auto& src_pad = group_terms(best);
                    if (src_pad.empty() || st.unreachable[best]) continue;
                    // Check if touching tree already
                    bool touching = false;
                    for (int tn : src_pad) {
                        if (std::find(wn.tree_nodes.begin(), wn.tree_nodes.end(), tn) != wn.tree_nodes.end()) {
                            touching = true;
                            break;
                        }
                    }
                    if (touching) {
                        join(best);
                        continue;
                    }
                    // Build search window (exact same geometry + corridor logic as route_connection)
                    RoundItem& it = items[idx];
                    it.gi = active[idx];
                    it.pad = best;
                    needs_route[idx] = 1;

                    Box pbox;
                    for (int tn : src_pad) pbox.add(Vec2{static_cast<double>(node_x(tn)), static_cast<double>(node_y(tn))});
                    auto dist_to_pad = [&](int node) {
                        int nl, nx, ny;
                        decode(node, nl, nx, ny);
                        const double xd = static_cast<double>(nx), yd = static_cast<double>(ny);
                        const double dx = std::max(0.0, std::max(pbox.x0 - xd, xd - pbox.x1));
                        const double dy = std::max(0.0, std::max(pbox.y0 - yd, yd - pbox.y1));
                        return std::max(dx, dy) + (kSqrt2 - 1) * std::min(dx, dy);
                    };
                    double dmin = 1e300;
                    for (int tn : wn.tree_nodes) dmin = std::min(dmin, dist_to_pad(tn));
                    Box tb;
                    for (int tn : wn.tree_nodes) tb.add(Vec2{static_cast<double>(node_x(tn)), static_cast<double>(node_y(tn))});
                    const double box_d = std::max({0.0, tb.x0 - pbox.x1, pbox.x0 - tb.x1, tb.y0 - pbox.y1, pbox.y0 - tb.y1});
                    const bool forward = box_d >= 0.5 * dmin || dmin < 80;

                    int rx0, ry0, rx1, ry1;
                    std::vector<int> near_tree;
                    if (forward) {
                        Box sb2 = tb;
                        sb2.add(pbox);
                        const double sp2 = std::max(sb2.x1 - sb2.x0, sb2.y1 - sb2.y0);
                        const int mg = static_cast<int>(std::max(30.0, 0.5 * sp2));
                        rx0 = std::max(0, static_cast<int>(sb2.x0) - mg);
                        rx1 = std::min(nx_ - 1, static_cast<int>(sb2.x1) + mg);
                        ry0 = std::max(0, static_cast<int>(sb2.y0) - mg);
                        ry1 = std::min(ny_ - 1, static_cast<int>(sb2.y1) + mg);
                        it.sources.assign(src_pad.begin(), src_pad.end());
                        it.goals.assign(wn.tree_nodes.begin(), wn.tree_nodes.end());
                    } else {
                        Box sb = pbox;
                        for (int tn : wn.tree_nodes)
                            if (dist_to_pad(tn) <= dmin * 1.5 + 40) {
                                near_tree.push_back(tn);
                                sb.add(Vec2{static_cast<double>(node_x(tn)), static_cast<double>(node_y(tn))});
                            }
                        const double span = std::max(sb.x1 - sb.x0, sb.y1 - sb.y0);
                        const int margin = static_cast<int>(std::max(30.0, 0.5 * span));
                        rx0 = std::max(0, static_cast<int>(sb.x0) - margin);
                        rx1 = std::min(nx_ - 1, static_cast<int>(sb.x1) + margin);
                        ry0 = std::max(0, static_cast<int>(sb.y0) - margin);
                        ry1 = std::min(ny_ - 1, static_cast<int>(sb.y1) + margin);
                        it.sources.assign(near_tree.begin(), near_tree.end());
                        it.goals.assign(src_pad.begin(), src_pad.end());
                    }
                    // Try coarse corridor first for large windows, exact same threshold as CPU!
                    const double wcells = static_cast<double>(rx1 - rx0 + 1) * (ry1 - ry0 + 1);
                    int corr_on = 0, ccx0 = 0, ccy0 = 0, ccw = 0, cch = 0;
                    if (cf_ > 0 && wcells > kCorridorFirstCells) {
                        int cwin[4];
                        const auto& ctree = forward ? wn.tree_nodes : near_tree;
                        if (make_corridor(cx, n, src_pad, ctree, cwin)) {
                            rx0 = cwin[0]; ry0 = cwin[1]; rx1 = cwin[2]; ry1 = cwin[3];
                            corr_on = 1;
                            ccx0 = rx0 / cf_; ccy0 = ry0 / cf_;
                            const int ccx1 = rx1 / cf_, ccy1 = ry1 / cf_;
                            ccw = ccx1 - ccx0 + 1;
                            cch = ccy1 - ccy0 + 1;
                            const std::size_t nbits = static_cast<std::size_t>(ccw) * static_cast<std::size_t>(cch);
                            it.corr_bits.assign((nbits + 31u) / 32u, 0u);
                            for (int Y = 0; Y < cch; ++Y)
                                for (int X = 0; X < ccw; ++X) {
                                    const std::size_t cc = static_cast<std::size_t>(ccy0 + Y) * static_cast<std::size_t>(cnx_) + (ccx0 + X);
                                    if (cx.corr[cc] == cx.corr_gen) {
                                        const std::size_t bidx = static_cast<std::size_t>(Y) * ccw + X;
                                        it.corr_bits[bidx >> 5] |= (1u << (bidx & 31u));
                                    }
                                }
                        }
                    }
                    // Compute tight goal bbox inside window
                    int tx0 = nx_, ty0 = ny_, tx1 = -1, ty1 = -1;
                    for (int gn : it.goals) {
                        const int gx = node_x(gn), gy = node_y(gn);
                        if (gx < rx0 || gx > rx1 || gy < ry0 || gy > ry1) continue;
                        if (gx < tx0) tx0 = gx;
                        if (gx > tx1) tx1 = gx;
                        if (gy < ty0) ty0 = gy;
                        if (gy > ty1) ty1 = gy;
                    }
                    const uint64_t ncells = static_cast<uint64_t>(nl_) * static_cast<uint64_t>(rx1 - rx0 + 1) * static_cast<uint64_t>(ry1 - ry0 + 1);
                    if (tx1 >= tx0 && ncells <= max_win_cells && !it.sources.empty()) {
                        it.use_gpu = true;
                        it.job.net = n;
                        it.job.via_class = p.via_class;
                        it.job.rx0 = rx0; it.job.ry0 = ry0; it.job.rx1 = rx1; it.job.ry1 = ry1;
                        it.job.tx0 = tx0; it.job.ty0 = ty0; it.job.tx1 = tx1; it.job.ty1 = ty1;
                        it.job.own_exact_off = wn.own_exact_off;
                        it.job.own_exact_cnt = wn.own_exact_cnt;
                        it.job.own_margin_off = wn.own_margin_off;
                        it.job.own_margin_cnt = wn.own_margin_cnt;
                        it.job.corr_on = corr_on;
                        it.job.corr_cx0 = ccx0; it.job.corr_cy0 = ccy0; it.job.corr_cw = ccw; it.job.corr_ch = cch;
                        it.job.pres = pres_;
                        it.job.via_cost = static_cast<float>(via_cost_);
                        it.job.hw = gpu_hw;
                        it.job.no_track_layers = 0u;
                        it.job.hard = hard_ ? 1 : 0;
                        it.job.allow_via = (p.via >= 0 && nl_ > 1) ? 1 : 0;
                    }
                    return;
                }
            },
            [&] { return out_of_time(); },
            WorkerPool::Deal::Spread, 0);

        // Pack GPU batch
        std::vector<std::size_t> gpu_item_idx;
        std::vector<std::size_t> cpu_fb_idx;
        std::vector<HrGpuJobDesc> jobs;
        std::vector<int32_t> all_src, all_goal, all_ov;
        std::vector<HrGpuTermCell> all_terms;
        std::vector<uint32_t> all_corr;
        for (std::size_t idx = 0; idx < active.size(); ++idx) {
            if (!needs_route[idx]) continue;
            auto& it = items[idx];
            if (!it.use_gpu) {
                cpu_fb_idx.push_back(idx);
                gpu_wb_.cpu_fallback_other++;
                continue;
            }
            const WaveNet& wn = gnets[it.gi];
            HrGpuJobDesc j = it.job;
            j.src_off = static_cast<uint32_t>(all_src.size());
            j.src_cnt = static_cast<uint32_t>(it.sources.size());
            all_src.insert(all_src.end(), it.sources.begin(), it.sources.end());
            j.goal_off = static_cast<uint32_t>(all_goal.size());
            j.goal_cnt = static_cast<uint32_t>(it.goals.size());
            all_goal.insert(all_goal.end(), it.goals.begin(), it.goals.end());
            const auto& tc = gpu_term_cells_[static_cast<std::size_t>(wn.net)];
            j.term_off = static_cast<uint32_t>(all_terms.size());
            j.term_cnt = static_cast<uint32_t>(tc.size());
            all_terms.insert(all_terms.end(), tc.begin(), tc.end());
            j.own_via_off = static_cast<uint32_t>(all_ov.size());
            j.own_via_cnt = static_cast<uint32_t>(wn.own_vias.size());
            all_ov.insert(all_ov.end(), wn.own_vias.begin(), wn.own_vias.end());
            j.corr_off = static_cast<uint32_t>(all_corr.size());
            all_corr.insert(all_corr.end(), it.corr_bits.begin(), it.corr_bits.end());
            jobs.push_back(j);
            gpu_item_idx.push_back(idx);
        }
        gpu_wb_.prep_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tp0).count();

        if (!jobs.empty()) {
            HrGpuBatchReq req{
                jobs.data(), static_cast<uint32_t>(jobs.size()),
                all_src.data(), static_cast<uint32_t>(all_src.size()),
                all_goal.data(), static_cast<uint32_t>(all_goal.size()),
                all_terms.data(), static_cast<uint32_t>(all_terms.size()),
                all_ov.data(), static_cast<uint32_t>(all_ov.size()),
                all_corr.data(), static_cast<uint32_t>(all_corr.size()),
                path_cap
            };
            std::vector<HrGpuJobRes> res(jobs.size());
            std::vector<int32_t> paths(jobs.size() * path_cap);
            if (gpu_wb_.solve_batch(gpu_wb_.ctx, &req, res.data(), paths.data(), err, sizeof(err)) != 0) {
                std::cerr << "[gpu_wb] solve_batch failed: " << err << "\n";
                return false;
            }
            for (std::size_t ji = 0; ji < jobs.size(); ++ji) {
                const std::size_t idx = gpu_item_idx[ji];
                const auto& it = items[idx];
                WaveNet& wn = gnets[it.gi];
                const int n = wn.net;
                const NetPlan& p = plans_[static_cast<std::size_t>(n)];
                NetState& st = states_[static_cast<std::size_t>(n)];
                const uint32_t len = res[ji].path_len;
                if (len == 0 || len > path_cap) {
                    cpu_fb_idx.push_back(idx);
                    gpu_wb_.gpu_miss_fallback++;
                    continue;
                }
                std::vector<int> path(len);
                for (uint32_t k = 0; k < len; ++k) path[k] = paths[ji * path_cap + k];
                if (bad_via_in_path(n, path) >= 0) {
                    cpu_fb_idx.push_back(idx);
                    gpu_wb_.gpu_via_reject++;
                    continue;
                }
                gpu_wb_.gpu_accepted++;
                // Accept path into WaveNet tree!
                if (p.via >= 0) {
                    auto disk = disk_offsets(p.via_spacing, g_);
                    for (std::size_t k = 0; k + 1 < path.size(); ++k) {
                        if (node_l(path[k]) == node_l(path[k + 1])) continue;
                        const int vx = node_x(path[k]), vy = node_y(path[k]);
                        for (const auto& o : disk) {
                            const int xx = vx + o.dx, yy = vy + o.dy;
                            if (xx < 0 || yy < 0 || xx >= nx_ || yy >= ny_) continue;
                            if (len2(o.dx, o.dy) * g_ >= p.via_spacing - 1e-9) continue;
                            wn.own_vias.push_back(yy * nx_ + xx);
                        }
                    }
                }
                st.junctions.push_back(path.back());
                st.junctions.push_back(path.front());
                for (int tn : path) wn.tree_nodes.push_back(tn);
                std::vector<uint8_t> narrow(path.size(), 0);
                st.conns.push_back({std::move(path), std::move(narrow)});
                // Join pad into tree
                for (std::size_t m = 0; m < wn.np; ++m) {
                    const bool mate = m == it.pad || (wn.groups && p.group[it.pad] >= 0 && p.rep[m] == p.rep[it.pad]);
                    if (!mate || wn.connected[m]) continue;
                    wn.connected[m] = 1;
                    wn.in_tree[m] = 1;
                    for (int tn : p.terms[m]) wn.tree_nodes.push_back(tn);
                    for (std::size_t q = 0; q < wn.np; ++q) {
                        if (wn.in_tree[q]) continue;
                        const double d = norm(wn.pad_pos[q] - wn.pad_pos[m]);
                        if (d < wn.near_d[q]) wn.near_d[q] = d;
                    }
                }
            }
        }

        // Run any CPU fallbacks for this round in parallel on pool_!
        if (!cpu_fb_idx.empty()) {
            const auto tf0 = std::chrono::steady_clock::now();
            pool_->run(
                cpu_fb_idx.size(),
                [&](std::size_t t, std::size_t fi) {
                    Ctx& cx = worker_ctx(t);
                    const auto& it = items[cpu_fb_idx[fi]];
                    WaveNet& wn = gnets[it.gi];
                    const int n = wn.net;
                    const NetPlan& p = plans_[static_cast<std::size_t>(n)];
                    NetState& st = states_[static_cast<std::size_t>(n)];
                    cx.concurrent = true;
                    cx.clipped = false;
                    cx.clip_failed = false;
                    clear_flag(cx, cx.marked_terms, kFlagTerm);
                    clear_flag(cx, cx.marked_targets, kFlagTarget);
                    clear_own_sites(cx);
                    clear_flag(cx, cx.marked_necks, kFlagNeck);
                    cx.marks_net = n;
                    cx.hcache_valid = false;
                    for (const auto& pt : p.terms)
                        for (int tn : pt) set_flag(cx, cx.marked_terms, tn, kFlagTerm);
                    for (int32_t ov : wn.own_vias) mark_own_site(cx, static_cast<std::size_t>(ov));
                    mark_own_stamp(cx, n, old_states[wn.wi]);
                    const auto& src_pad = wn.groups ? p.terms[static_cast<std::size_t>(p.rep[it.pad])] : p.terms[it.pad];
                    std::vector<int> path;
                    cx.route_pad = static_cast<int>(it.pad);
                    const bool ok = route_connection(cx, n, src_pad, wn.tree_nodes, path);
                    cx.route_pad = -1;
                    clear_own_stamp(cx);
                    cx.concurrent = false;
                    if (!ok) {
                        if (detail::may_mark_unreachable(hard_, cx.forbid_on, cx.forbid_any)) st.unreachable[it.pad] = 1;
                    } else {
                        if (!path.empty()) {
                            if (p.via >= 0) {
                                auto disk = disk_offsets(p.via_spacing, g_);
                                for (std::size_t k = 0; k + 1 < path.size(); ++k) {
                                    if (node_l(path[k]) == node_l(path[k + 1])) continue;
                                    const int vx = node_x(path[k]), vy = node_y(path[k]);
                                    for (const auto& o : disk) {
                                        const int xx = vx + o.dx, yy = vy + o.dy;
                                        if (xx < 0 || yy < 0 || xx >= nx_ || yy >= ny_) continue;
                                        if (len2(o.dx, o.dy) * g_ >= p.via_spacing - 1e-9) continue;
                                        wn.own_vias.push_back(yy * nx_ + xx);
                                    }
                                }
                            }
                            st.junctions.push_back(path.back());
                            st.junctions.push_back(path.front());
                            for (int tn : path) wn.tree_nodes.push_back(tn);
                            std::vector<uint8_t> narrow(path.size(), 0);
                            st.conns.push_back({std::move(path), std::move(narrow)});
                        }
                        for (std::size_t m = 0; m < wn.np; ++m) {
                            const bool mate = m == it.pad || (wn.groups && p.group[it.pad] >= 0 && p.rep[m] == p.rep[it.pad]);
                            if (!mate || wn.connected[m]) continue;
                            wn.connected[m] = 1;
                            wn.in_tree[m] = 1;
                            for (int tn : p.terms[m]) wn.tree_nodes.push_back(tn);
                            for (std::size_t q = 0; q < wn.np; ++q) {
                                if (wn.in_tree[q]) continue;
                                const double d = norm(wn.pad_pos[q] - wn.pad_pos[m]);
                                if (d < wn.near_d[q]) wn.near_d[q] = d;
                            }
                        }
                    }
                },
                [&] { return out_of_time(); },
                WorkerPool::Deal::Spread, 0);
            gpu_wb_.fallback_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tf0).count();
        }
    }

    // 4. Route CPU-only nets (wide pwr nets, etc.) in parallel on pool_.
    if (!cpu_only.empty()) {
        const auto tf0 = std::chrono::steady_clock::now();
        pool_->run(
            cpu_only.size(),
            [&](std::size_t t, std::size_t ci) {
                Ctx& cx = worker_ctx(t);
                const std::size_t k = cpu_only[ci];
                const int n = W[k];
                cx.concurrent = true;
                cx.clipped = false;
                cx.clip_failed = false;
                mark_own_stamp(cx, n, old_states[k]);
                if (seeds[k].ok) route_net_from(cx, n, seeds[k].conns, seeds[k].pads);
                else route_net(cx, n);
                clear_own_stamp(cx);
                cx.concurrent = false;
            },
            [&] { return out_of_time(); },
            WorkerPool::Deal::Spread, 0);
        gpu_wb_.fallback_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tf0).count();
    }
    commit_search_tables();
    return true;
}
'''


def patch_gpu_tree(src: Path):
    pw.patch_tree(src)
    shutil.copy2(HERE / 'gpu_wb_abi.h', src / 'src/gpu_wb_abi.h')
    shutil.copy2(HERE / 'gpu_wb_host.hpp', src / 'src/gpu_wb_host.hpp')

    hdr = src / 'src/router_internal.hpp'
    ht = hdr.read_text()
    def rep(text, old, new, label):
        if text.count(old) != 1:
            raise RuntimeError(f'gpu anchor {label} count={text.count(old)}')
        return text.replace(old, new, 1)

    ht = rep(ht, '#include "corridor_profile.hpp"', '#include "corridor_profile.hpp"\n#include "gpu_wb_host.hpp"', 'hdr_inc')
    ht = rep(ht, '    void mark_own_stamp(Ctx& cx, int net, const NetState& st) const {',
             GPU_MEMBERS + '\n    void mark_own_stamp(Ctx& cx, int net, const NetState& st) const {', 'hdr_members')
    hdr.write_text(ht)

    rn = src / 'src/router_negotiate.cpp'
    nt = rn.read_text()
    if '#include <thread>' not in nt:
        nt = rep(nt, '#include "router_internal.hpp"', '#include "router_internal.hpp"\n#include <thread>', 'rn_thread')
    # Replace the pool_->run inside JACOBI_PAR_HOOK with GPU dispatch when HR_GPU_WB_DLL is set!
    old_block = '''            // LPT dispatch order (largest HPWL first): zero change to output, eliminates wave tail stragglers.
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
            commit_search_tables();'''
    new_block = '''            if (!route_wave_gpu(W, old_states, seeds)) {
                std::vector<std::size_t> disp(W.size());
                std::iota(disp.begin(), disp.end(), std::size_t{0});
                std::stable_sort(disp.begin(), disp.end(), [&](std::size_t a, std::size_t b) {
                    return plans_[W[a]].hpwl > plans_[W[b]].hpwl;
                });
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
            }'''
    nt = rep(nt, old_block, new_block, 'jacobi_gpu_dispatch')
    nt = rep(nt, '}  // namespace kr::grid_router', GPU_IMPL + '\n}  // namespace kr::grid_router', 'gpu_impl')
    rn.write_text(nt)


def build_stage(stage: Path, repo: Path = REPO, compiler_args=None):
    src = stage / 'source'
    bld = stage / 'build'
    sig = hashlib.sha256((
        pw.OWN_STAMP_METHODS + pw.JACOBI_PAR_HOOK + pw.ENDGAME_PAR_HOOK + pw.SC_PAR_HOOK + pw.CLEANUP_PAR_HOOK +
        GPU_MEMBERS + GPU_IMPL +
        (HERE / 'gpu_wb_abi.h').read_text() + (HERE / 'gpu_wb_host.hpp').read_text()
    ).encode()).hexdigest()
    sig_file = stage / 'hook.sha'
    exe_name = 'hyperroute.exe' if sys.platform == 'win32' else 'hyperroute'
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
    patch_gpu_tree(src)
    cfg = ['cmake', '-S', str(src), '-B', str(bld), '-DCMAKE_BUILD_TYPE=Release',
           '-DKR_BUILD_TESTS=OFF', '-DKR_NATIVE_GPU=OFF', *(compiler_args or [])]
    subprocess.run(cfg, check=True)
    subprocess.run(['cmake', '--build', str(bld), '--target', 'hyperroute', '-j', '12'], check=True)
    sig_file.write_text(sig + '\n')
    return bld / exe_name


if __name__ == '__main__':
    stage = Path(sys.argv[1]) if len(sys.argv) > 1 else Path.home() / 'Library/Caches/hyperroute-item19/wide-batch-gpu-host'
    exe = build_stage(stage)
    print('built:', exe)
