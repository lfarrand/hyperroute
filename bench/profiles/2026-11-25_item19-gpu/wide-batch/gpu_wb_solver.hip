// SPDX-License-Identifier: AGPL-3.0-or-later
// VRAM-resident RX 9070 XT GPU-native wide-batch wavefront solver v3:
// - 1-label-per-cell uint64 atomicMin (100% deterministic)
// - 2-tier in-place bucketed waiting queues (near_q + far_q): congested cells (f >> base_f)
//   park in far_q ONCE and are NEVER rescanned while uncongested bands advance!
// - Per-2D-site cached via_check_cached in own_site[l2d] upper 16 bits
// - Direction-parallel expansion (8 planar + nl layers in parallel, zero serial loops)
// - Hardware-bandwidth hipMemsetAsync batch scratch clear
#include <hip/hip_runtime.h>
#include "gpu_wb_abi.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using U32 = uint32_t;
using U64 = uint64_t;

constexpr U32 kInfF = 0x7f800000u;
constexpr U32 kStaticOwnerMask = 0x0FFFFFFFu;
constexpr U32 kCellFree = 0x0FFFFFFFu;
constexpr U32 kStaticWireBlock = 1u << 28;
constexpr U32 kStaticNear = 1u << 29;
constexpr int32_t kEdgeFree = -1;

// Per-local-cell state word bits (d_flags[lc]):
constexpr U32 kBitQ0        = 1u << 0;
constexpr U32 kBitQ1        = 1u << 1;
constexpr U32 kBitNear      = 1u << 2;
constexpr U32 kBitFar       = 1u << 3;
constexpr U32 kBitGoal      = 1u << 4;
constexpr U32 kBitTerm      = 1u << 5;
constexpr U32 kBitOwnExact  = 1u << 6;
constexpr U32 kBitOwnMargin = 1u << 7;
// bits 8..15: precomputed 8-bit exact_ok exit mask for terminal cells

// Per-local-2D-site word bits (d_own_site[l2d]):
constexpr U32 kSiteOwnExact  = 1u << 0;
constexpr U32 kSiteOwnMargin = 1u << 1;
constexpr U32 kSiteOwnVia    = 1u << 2;
constexpr U32 kSiteViaCached = 1u << 15;
// bits 16..31: cached via_check result (0xFFFF = illegal, else vocc)

__constant__ int32_t c_dx[8] = {1, 1, 0, -1, -1, -1, 0, 1};
__constant__ int32_t c_dy[8] = {0, 1, 1, 1, 0, -1, -1, -1};

struct DevViaClass {
    uint32_t sites_off;
    uint32_t spans_off;
    uint32_t num_spans;
    uint32_t disk_off;
    uint32_t num_disk;
    int32_t r;
};

struct DevBoard {
    int32_t nl, nx, ny, cf, cnx, cny, blk_nx, blk_ny;
    uint32_t layer_cells;
    const U32* static_cell;
    const uint8_t* no_via;
    const int32_t* edge_slot;
    const int32_t* edge_val;
    const float* dir_step;
    const float* bend_tab;
    const DevViaClass* via_classes;
    const uint8_t* via_sites_all;
    const HrGpuViaSpan* via_spans_all;
    const HrGpuOffset* via_disk_all;
    const uint16_t* count;
    const uint16_t* count_m;
    const uint16_t* site_occ;
    const uint16_t* site_m_nz;
    const uint16_t* blk_nz;
    const uint16_t* blk_nz_m;
    const float* hist;
};

__device__ __forceinline__ U64 pack_label(float g, U32 dir, U32 parent) {
    return (static_cast<U64>(__float_as_uint(g)) << 32) | (static_cast<U64>(dir & 0xFu) << 28) |
           static_cast<U64>(parent & 0x0FFFFFFFu);
}

__device__ __forceinline__ float unpack_g(U64 v) { return __uint_as_float(static_cast<U32>(v >> 32)); }
__device__ __forceinline__ U32 unpack_g_bits(U64 v) { return static_cast<U32>(v >> 32); }
__device__ __forceinline__ U32 unpack_dir(U64 v) { return static_cast<U32>((v >> 28) & 0xFu); }
__device__ __forceinline__ U32 unpack_parent(U64 v) { return static_cast<U32>(v & 0x0FFFFFFFu); }

__device__ __forceinline__ bool cell_static_ok(U32 sc, U32 u_net) {
    const U32 own = sc & kStaticOwnerMask;
    return own == kCellFree || own == u_net;
}

__device__ __forceinline__ bool cell_track_ok(U32 sc, U32 u_net) {
    const U32 own = sc & kStaticOwnerMask;
    return (own == kCellFree || own == u_net) && !(sc & kStaticWireBlock);
}

__device__ __forceinline__ float octile_h(int32_t x, int32_t y, const HrGpuJobDesc& job) {
    const int32_t dx = x < job.tx0 ? (job.tx0 - x) : (x > job.tx1 ? (x - job.tx1) : 0);
    const int32_t dy = y < job.ty0 ? (job.ty0 - y) : (y > job.ty1 ? (y - job.ty1) : 0);
    const int32_t mn = dx < dy ? dx : dy;
    const int32_t mx = dx < dy ? dy : dx;
    return (static_cast<float>(mx - mn) + static_cast<float>(mn) * 1.4142135623730950488f) * job.hw;
}

__device__ __forceinline__ bool in_corridor(int32_t x, int32_t y, const HrGpuJobDesc& job, const DevBoard& b,
                                            const U32* corr_bits) {
    if (!job.corr_on) return true;
    const int32_t cx = x / b.cf - job.corr_cx0;
    const int32_t cy = y / b.cf - job.corr_cy0;
    if (cx < 0 || cy < 0 || cx >= job.corr_cw || cy >= job.corr_ch) return false;
    const U32 bit = static_cast<U32>(cy * job.corr_cw + cx);
    return (corr_bits[job.corr_off + (bit >> 5)] & (1u << (bit & 31u))) != 0u;
}

__device__ __forceinline__ int32_t via_check_cached(const DevBoard& b, const HrGpuJobDesc& job, int32_t x, int32_t y,
                                                    const U32* flags, U32* own_site, U32 w, U32 h) {
    const U32 l2d = static_cast<U32>(y - job.ry0) * w + static_cast<U32>(x - job.rx0);
    const U32 sw = own_site[l2d];
    if (sw & kSiteViaCached) {
        const U32 enc = sw >> 16;
        return enc == 0xFFFFu ? -1 : static_cast<int32_t>(enc);
    }
    int32_t res = 0;
    const U32 gc = static_cast<U32>(y) * static_cast<U32>(b.nx) + static_cast<U32>(x);
    if (b.no_via[gc] || (sw & kSiteOwnVia)) {
        res = -1;
    } else {
        const DevViaClass vc = b.via_classes[job.via_class];
        const uint8_t site_kind = b.via_sites_all[vc.sites_off + gc];
        if (site_kind == 2u) {
            res = -1;
        } else {
            const U32 u_net = static_cast<U32>(job.net);
            if (site_kind == 0u) {
                const HrGpuOffset* disk = b.via_disk_all + vc.disk_off;
                for (int32_t l = 0; l < b.nl && res >= 0; ++l) {
                    const U32 loff = static_cast<U32>(l) * b.layer_cells;
                    for (U32 k = 0; k < vc.num_disk; ++k) {
                        const int32_t xx = x + disk[k].dx;
                        const int32_t yy = y + disk[k].dy;
                        if (xx < 0 || yy < 0 || xx >= b.nx || yy >= b.ny ||
                            !cell_static_ok(b.static_cell[loff + static_cast<U32>(yy) * static_cast<U32>(b.nx) + static_cast<U32>(xx)], u_net)) {
                            res = -1;
                            break;
                        }
                    }
                }
            }
            if (res >= 0 && (job.hard || job.pres > 0.0f)) {
                const int32_t bx0 = max(0, x - vc.r) >> 3;
                const int32_t bx1 = min(b.nx - 1, x + vc.r) >> 3;
                const int32_t by0 = max(0, y - vc.r) >> 3;
                const int32_t by1 = min(b.ny - 1, y + vc.r) >> 3;
                const uint16_t* blk = job.hard ? b.blk_nz_m : b.blk_nz;
                bool any_blk = false;
                for (int32_t by = by0; by <= by1 && !any_blk; ++by) {
                    const uint16_t* brow = blk + static_cast<U32>(by) * static_cast<U32>(b.blk_nx);
                    for (int32_t bx = bx0; bx <= bx1; ++bx) {
                        if (brow[bx] != 0) {
                            any_blk = true;
                            break;
                        }
                    }
                }
                if (any_blk) {
                    const HrGpuViaSpan* spans = b.via_spans_all + vc.spans_off;
                    const U32 lplane = w * h;
                    if (job.hard) {
                        for (U32 k = 0; k < vc.num_spans && res == 0; ++k) {
                            const int32_t yy = y + spans[k].dy;
                            if (yy < 0 || yy >= b.ny) continue;
                            const int32_t x0 = max(0, x + spans[k].dx0);
                            const int32_t x1 = min(b.nx - 1, x + spans[k].dx1);
                            const U32 rbase = static_cast<U32>(yy) * static_cast<U32>(b.nx);
                            const bool y_in = (yy >= job.ry0 && yy <= job.ry1);
                            for (int32_t xx = x0; xx <= x1; ++xx) {
                                const U32 cc = rbase + static_cast<U32>(xx);
                                if (b.site_m_nz[cc] == 0) continue;
                                if (y_in && xx >= job.rx0 && xx <= job.rx1) {
                                    const U32 s2d = static_cast<U32>(yy - job.ry0) * w + static_cast<U32>(xx - job.rx0);
                                    if (own_site[s2d] & kSiteOwnMargin) {
                                        bool any_other = false;
                                        for (int32_t ll = 0; ll < b.nl; ++ll) {
                                            const U32 gi = static_cast<U32>(ll) * b.layer_cells + cc;
                                            const U32 li = static_cast<U32>(ll) * lplane + s2d;
                                            const int32_t sub = (flags[li] & kBitOwnMargin) ? 1 : 0;
                                            if (static_cast<int32_t>(b.count_m[gi]) - sub > 0) {
                                                any_other = true;
                                                break;
                                            }
                                        }
                                        if (any_other) { res = 1; break; }
                                        continue;
                                    }
                                }
                                res = 1;
                                break;
                            }
                        }
                    } else {
                        int32_t m = 0;
                        for (U32 k = 0; k < vc.num_spans; ++k) {
                            const int32_t yy = y + spans[k].dy;
                            if (yy < 0 || yy >= b.ny) continue;
                            const int32_t x0 = max(0, x + spans[k].dx0);
                            const int32_t x1 = min(b.nx - 1, x + spans[k].dx1);
                            const U32 rbase = static_cast<U32>(yy) * static_cast<U32>(b.nx);
                            const bool y_in = (yy >= job.ry0 && yy <= job.ry1);
                            for (int32_t xx = x0; xx <= x1; ++xx) {
                                const U32 cc = rbase + static_cast<U32>(xx);
                                int32_t v = static_cast<int32_t>(b.site_occ[cc]);
                                if (v > m && y_in && xx >= job.rx0 && xx <= job.rx1) {
                                    const U32 s2d = static_cast<U32>(yy - job.ry0) * w + static_cast<U32>(xx - job.rx0);
                                    if (own_site[s2d] & kSiteOwnExact) {
                                        v = 0;
                                        for (int32_t ll = 0; ll < b.nl; ++ll) {
                                            const U32 gi = static_cast<U32>(ll) * b.layer_cells + cc;
                                            const U32 li = static_cast<U32>(ll) * lplane + s2d;
                                            const int32_t sub = (flags[li] & kBitOwnExact) ? 1 : 0;
                                            const int32_t lv = static_cast<int32_t>(b.count[gi]) - sub;
                                            if (lv > v) v = lv;
                                        }
                                    }
                                }
                                if (v > m) m = v;
                            }
                        }
                        res = m;
                    }
                }
            }
        }
    }
    const U32 enc = res < 0 ? 0xFFFFu : static_cast<U32>(min(res, 0xFFFE));
    atomicOr(&own_site[l2d], kSiteViaCached | (enc << 16));
    return res;
}

__global__ void search_wide_batch_kernel(
    DevBoard b,
    const HrGpuJobDesc* jobs,
    const int32_t* all_sources,
    const int32_t* all_goals,
    const HrGpuTermCell* all_terms,
    const U32* all_own_exact,
    const U32* all_own_margin,
    const int32_t* all_own_vias,
    const U32* all_corr_bits,
    U64* all_dist,
    U64* all_frozen,
    U32* all_flags,
    U32* all_own_site,
    U32* all_q0,
    U32* all_q1,
    U32* all_near,
    U32* all_far,
    U32* all_act,
    HrGpuJobRes* out_res,
    int32_t* out_paths,
    U32 path_cap,
    float band_w,
    U32 round_cap,
    U32 exp_cap) {
    const U32 ji = blockIdx.x;
    const U32 lane = threadIdx.x;
    const HrGpuJobDesc job = jobs[ji];
    const U32 w = static_cast<U32>(job.rx1 - job.rx0 + 1);
    const U32 h = static_cast<U32>(job.ry1 - job.ry0 + 1);
    const U32 lplane = w * h;
    const U32 n_cells = static_cast<U32>(b.nl) * lplane;

    U64* dist = all_dist + job.scratch_base;
    U64* frozen = all_frozen + job.scratch_base;
    U32* flags = all_flags + job.scratch_base;
    U32* own_site = all_own_site + job.site_base;
    U32* q0 = all_q0 + job.scratch_base;
    U32* q1 = all_q1 + job.scratch_base;
    U32* near_q = all_near + job.scratch_base;
    U32* far_q = all_far + job.scratch_base;
    U32* aq = all_act + job.scratch_base;

    __shared__ U32 q_cnt[2];
    __shared__ U32 act_cnt;
    __shared__ U32 near_cnt;
    __shared__ U32 far_cnt;
    __shared__ U32 near_min_f;
    __shared__ U32 far_min_f;
    __shared__ U32 best_goal_bits;
    __shared__ U32 best_goal_lc;
    __shared__ U32 band_base_bits;
    __shared__ U32 near_ceil_bits;
    __shared__ U32 expanded_total;

    if (lane == 0u) {
        q_cnt[0] = 0u;
        q_cnt[1] = 0u;
        act_cnt = 0u;
        near_cnt = 0u;
        far_cnt = 0u;
        near_min_f = kInfF;
        far_min_f = kInfF;
        best_goal_bits = kInfF;
        best_goal_lc = 0xFFFFFFFFu;
        band_base_bits = kInfF;
        near_ceil_bits = kInfF;
        expanded_total = 0u;
    }
    __syncthreads();

    // 1. Scatter own exact & margin stamps & own_vias inside this window.
    for (U32 k = lane; k < job.own_exact_cnt; k += blockDim.x) {
        const U32 gn = all_own_exact[job.own_exact_off + k];
        const U32 l = gn / b.layer_cells;
        const U32 rem = gn - l * b.layer_cells;
        const int32_t y = static_cast<int32_t>(rem / static_cast<U32>(b.nx));
        const int32_t x = static_cast<int32_t>(rem - static_cast<U32>(y) * static_cast<U32>(b.nx));
        if (x >= job.rx0 && x <= job.rx1 && y >= job.ry0 && y <= job.ry1) {
            const U32 s2d = static_cast<U32>(y - job.ry0) * w + static_cast<U32>(x - job.rx0);
            const U32 lc = l * lplane + s2d;
            atomicOr(&flags[lc], kBitOwnExact | kBitOwnMargin);
            atomicOr(&own_site[s2d], kSiteOwnExact | kSiteOwnMargin);
        }
    }
    if (job.hard) {
        for (U32 k = lane; k < job.own_margin_cnt; k += blockDim.x) {
            const U32 gn = all_own_margin[job.own_margin_off + k];
            const U32 l = gn / b.layer_cells;
            const U32 rem = gn - l * b.layer_cells;
            const int32_t y = static_cast<int32_t>(rem / static_cast<U32>(b.nx));
            const int32_t x = static_cast<int32_t>(rem - static_cast<U32>(y) * static_cast<U32>(b.nx));
            if (x >= job.rx0 && x <= job.rx1 && y >= job.ry0 && y <= job.ry1) {
                const U32 s2d = static_cast<U32>(y - job.ry0) * w + static_cast<U32>(x - job.rx0);
                const U32 lc = l * lplane + s2d;
                atomicOr(&flags[lc], kBitOwnMargin);
                atomicOr(&own_site[s2d], kSiteOwnMargin);
            }
        }
    }
    for (U32 k = lane; k < job.own_via_cnt; k += blockDim.x) {
        const U32 gc = static_cast<U32>(all_own_vias[job.own_via_off + k]);
        const int32_t y = static_cast<int32_t>(gc / static_cast<U32>(b.nx));
        const int32_t x = static_cast<int32_t>(gc - static_cast<U32>(y) * static_cast<U32>(b.nx));
        if (x >= job.rx0 && x <= job.rx1 && y >= job.ry0 && y <= job.ry1) {
            const U32 s2d = static_cast<U32>(y - job.ry0) * w + static_cast<U32>(x - job.rx0);
            atomicOr(&own_site[s2d], kSiteOwnVia);
        }
    }
    __syncthreads();

    // 2. Mark terminals (with exact_ok exit masks) and goals.
    for (U32 k = lane; k < job.term_cnt; k += blockDim.x) {
        const HrGpuTermCell tc = all_terms[job.term_off + k];
        const U32 gn = static_cast<U32>(tc.node);
        const U32 l = gn / b.layer_cells;
        const U32 rem = gn - l * b.layer_cells;
        const int32_t y = static_cast<int32_t>(rem / static_cast<U32>(b.nx));
        const int32_t x = static_cast<int32_t>(rem - static_cast<U32>(y) * static_cast<U32>(b.nx));
        if (x >= job.rx0 && x <= job.rx1 && y >= job.ry0 && y <= job.ry1) {
            const U32 lc = l * lplane + static_cast<U32>(y - job.ry0) * w + static_cast<U32>(x - job.rx0);
            atomicOr(&flags[lc], kBitTerm | (static_cast<U32>(tc.exit_mask) << 8));
        }
    }
    for (U32 k = lane; k < job.goal_cnt; k += blockDim.x) {
        const U32 gn = static_cast<U32>(all_goals[job.goal_off + k]);
        const U32 l = gn / b.layer_cells;
        const U32 rem = gn - l * b.layer_cells;
        const int32_t y = static_cast<int32_t>(rem / static_cast<U32>(b.nx));
        const int32_t x = static_cast<int32_t>(rem - static_cast<U32>(y) * static_cast<U32>(b.nx));
        if (x >= job.rx0 && x <= job.rx1 && y >= job.ry0 && y <= job.ry1) {
            if (!in_corridor(x, y, job, b, all_corr_bits)) continue;
            const U32 lc = l * lplane + static_cast<U32>(y - job.ry0) * w + static_cast<U32>(x - job.rx0);
            if (job.hard) {
                const int32_t sub = (flags[lc] & kBitOwnMargin) ? 1 : 0;
                if (static_cast<int32_t>(b.count_m[gn]) - sub > 0) continue;
            }
            atomicOr(&flags[lc], kBitGoal);
        }
    }
    __syncthreads();

    // 3. Seed sources into q0 and compute initial band_base_bits.
    const float kBandW = band_w;
    const float kNearSpan = band_w * 16.0f;  // isolates congested cells (f >> base_f) in far_q!
    const uint16_t* const cnt_arr = job.hard ? b.count_m : b.count;
    const U32 own_bit = job.hard ? kBitOwnMargin : kBitOwnExact;
    U32 init_min_f = kInfF;
    for (U32 k = lane; k < job.src_cnt; k += blockDim.x) {
        const U32 gn = static_cast<U32>(all_sources[job.src_off + k]);
        const U32 l = gn / b.layer_cells;
        const U32 rem = gn - l * b.layer_cells;
        const int32_t y = static_cast<int32_t>(rem / static_cast<U32>(b.nx));
        const int32_t x = static_cast<int32_t>(rem - static_cast<U32>(y) * static_cast<U32>(b.nx));
        if (x < job.rx0 || x > job.rx1 || y < job.ry0 || y > job.ry1) continue;
        if (!in_corridor(x, y, job, b, all_corr_bits)) continue;
        const U32 lc = l * lplane + static_cast<U32>(y - job.ry0) * w + static_cast<U32>(x - job.rx0);
        const int32_t occ = static_cast<int32_t>(cnt_arr[gn]) - ((flags[lc] & own_bit) ? 1 : 0);
        if (job.hard && occ > 0) continue;
        const float ht = 1.0f + b.hist[gn];
        const float nc = occ == 0 ? ht : ht * (1.0f + job.pres * static_cast<float>(occ));
        const float g0 = fmaxf(0.0f, nc - 1.0f);
        const U64 lbl = pack_label(g0, 9u, lc);
        if (lbl < atomicMin(&dist[lc], lbl)) {
            if (!(atomicOr(&flags[lc], kBitQ0) & kBitQ0)) {
                q0[atomicAdd(&q_cnt[0], 1u)] = lc;
            }
            const U32 fb = __float_as_uint(g0 + octile_h(x, y, job));
            if (fb < init_min_f) init_min_f = fb;
        }
    }
    atomicMin(&band_base_bits, init_min_f);
    __syncthreads();
    if (lane == 0u && band_base_bits < kInfF) {
        near_ceil_bits = __float_as_uint(__uint_as_float(band_base_bits) + kNearSpan);
    }
    __syncthreads();

    const U32 u_net = static_cast<U32>(job.net);
    const U32 max_rounds = min(n_cells * 2u, round_cap);
    const U32 lanes_per_cell = 8u + static_cast<U32>(b.nl);
    U32 round = 0u;

    while (round < max_rounds && (exp_cap == 0u || expanded_total < exp_cap)) {
        const U32 parity = round & 1u;
        const U32 cnt = q_cnt[parity];
        if (cnt == 0u) break;
        U32* q_cur = parity ? q1 : q0;
        U32* q_nxt = parity ? q0 : q1;
        const U32 cur_qbit = parity ? kBitQ1 : kBitQ0;
        const U32 nxt_qbit = parity ? kBitQ0 : kBitQ1;

        // Phase A1: freeze current frontier labels & update best_goal_bits.
        for (U32 i = lane; i < cnt; i += blockDim.x) {
            const U32 lc = q_cur[i];
            const U64 val = dist[lc];
            frozen[lc] = val;
            if (flags[lc] & kBitGoal) {
                atomicMin(&best_goal_bits, unpack_g_bits(val));
            }
        }
        if (lane == 0u) act_cnt = 0u;
        __syncthreads();

        const U32 bound_bits = best_goal_bits;
        const float bound_f = __uint_as_float(bound_bits);
        const float band_ceil = __uint_as_float(band_base_bits) + kBandW;
        const float near_ceil = __uint_as_float(near_ceil_bits);

        // Phase A2: partition q_cur into active (aq), near_q, or far_q (congested cells go to far_q ONCE!).
        U32 l_near_min = kInfF;
        U32 l_far_min = kInfF;
        for (U32 i = lane; i < cnt; i += blockDim.x) {
            const U32 lc = q_cur[i];
            U32 fl = flags[lc] & ~cur_qbit;
            const U64 val = frozen[lc];
            const U32 g_bits = unpack_g_bits(val);
            if (!(fl & kBitGoal) && g_bits < bound_bits) {
                const U32 rem = lc % lplane;
                const int32_t ly = static_cast<int32_t>(rem / w);
                const int32_t lx = static_cast<int32_t>(rem - static_cast<U32>(ly) * w);
                const float f = __uint_as_float(g_bits) + octile_h(job.rx0 + lx, job.ry0 + ly, job);
                if (f < bound_f) {
                    const U32 fb = __float_as_uint(f);
                    if (f <= band_ceil) {
                        aq[atomicAdd(&act_cnt, 1u)] = lc;
                    } else if (f <= near_ceil) {
                        if (fb < l_near_min) l_near_min = fb;
                        if (!(fl & kBitNear)) {
                            fl |= kBitNear;
                            near_q[atomicAdd(&near_cnt, 1u)] = lc;
                        }
                    } else {
                        if (fb < l_far_min) l_far_min = fb;
                        if (!(fl & kBitFar)) {
                            fl |= kBitFar;
                            far_q[atomicAdd(&far_cnt, 1u)] = lc;
                        }
                    }
                }
            }
            flags[lc] = fl;
        }
        if (l_near_min < kInfF) atomicMin(&near_min_f, l_near_min);
        if (l_far_min < kInfF) atomicMin(&far_min_f, l_far_min);
        __syncthreads();

        const U32 ac = act_cnt;
        if (lane == 0u) expanded_total += ac;

        // Phase B: direction-parallel relaxation (8 planar + nl layers in parallel!).
        const U32 total_edges = ac * lanes_per_cell;
        for (U32 it = lane; it < total_edges; it += blockDim.x) {
            const U32 lc = aq[it / lanes_per_cell];
            const U32 d = it % lanes_per_cell;
            const U64 val = frozen[lc];
            const float gn = unpack_g(val);
            const U32 pd = unpack_dir(val);
            const U32 l = lc / lplane;
            const U32 rem = lc - l * lplane;
            const int32_t ly = static_cast<int32_t>(rem / w);
            const int32_t lx = static_cast<int32_t>(rem - static_cast<U32>(ly) * w);
            const int32_t gx = job.rx0 + lx;
            const int32_t gy = job.ry0 + ly;

            if (d < 8u) {
                if (job.no_track_layers & (1u << l)) continue;
                const int32_t nlx = lx + c_dx[d];
                const int32_t nly = ly + c_dy[d];
                if (nlx < 0 || nly < 0 || nlx >= static_cast<int32_t>(w) || nly >= static_cast<int32_t>(h)) continue;
                const int32_t nxx = job.rx0 + nlx;
                const int32_t nyy = job.ry0 + nly;
                if (!in_corridor(nxx, nyy, job, b, all_corr_bits)) continue;
                const float hv = octile_h(nxx, nyy, job);
                const float step = b.dir_step[l * 8u + d];
                const float bend = b.bend_tab[(pd < 8u ? pd : 8u) * 8u + d];
                if (gn + (step + bend) + hv >= bound_f) continue;

                const U32 nlc = l * lplane + static_cast<U32>(nly) * w + static_cast<U32>(nlx);
                const U32 gn_id = l * b.layer_cells + static_cast<U32>(gy) * static_cast<U32>(b.nx) + static_cast<U32>(gx);
                const U32 gnb = l * b.layer_cells + static_cast<U32>(nyy) * static_cast<U32>(b.nx) + static_cast<U32>(nxx);
                const U32 fl = flags[lc];
                const U32 nfl = flags[nlc];
                const bool term_n = (fl & kBitTerm) != 0u;
                const bool term_nb = (nfl & kBitTerm) != 0u;
                const U32 sc_nb = b.static_cell[gnb];
                if (!term_nb && !cell_track_ok(sc_nb, u_net)) continue;
                if (term_n) {
                    if (!(((fl >> 8) & 0xFFu) & (1u << d))) continue;
                } else if (term_nb) {
                    if (!(((nfl >> 8) & 0xFFu) & (1u << ((d + 4u) & 7u)))) continue;
                } else if ((b.static_cell[gn_id] | sc_nb) & kStaticNear) {
                    int32_t bl = kEdgeFree;
                    const int32_t sn = b.edge_slot[gn_id];
                    if (sn >= 0) {
                        bl = b.edge_val[static_cast<U32>(sn) * 8u + d];
                    } else {
                        const int32_t sb = b.edge_slot[gnb];
                        if (sb >= 0) bl = b.edge_val[static_cast<U32>(sb) * 8u + ((d + 4u) & 7u)];
                    }
                    if (bl != kEdgeFree && bl != job.net) continue;
                }
                const int32_t occ = static_cast<int32_t>(cnt_arr[gnb]) - ((nfl & own_bit) ? 1 : 0);
                if (job.hard && occ > 0) continue;
                const float ht = 1.0f + b.hist[gnb];
                const float nc = occ == 0 ? ht : ht * (1.0f + job.pres * static_cast<float>(occ));
                const float ng = gn + (step * nc + bend);
                const float nf = ng + hv;
                if (nf >= bound_f) continue;
                const U64 offer = pack_label(ng, d, lc);
                if (offer < atomicMin(&dist[nlc], offer)) {
                    if (nf <= band_ceil) {
                        if (!(atomicOr(&flags[nlc], nxt_qbit) & nxt_qbit)) {
                            q_nxt[atomicAdd(&q_cnt[1u - parity], 1u)] = nlc;
                        }
                    } else if (nf <= near_ceil) {
                        atomicMin(&near_min_f, __float_as_uint(nf));
                        if (!(atomicOr(&flags[nlc], kBitNear) & kBitNear)) {
                            near_q[atomicAdd(&near_cnt, 1u)] = nlc;
                        }
                    } else {
                        atomicMin(&far_min_f, __float_as_uint(nf));
                        if (!(atomicOr(&flags[nlc], kBitFar) & kBitFar)) {
                            far_q[atomicAdd(&far_cnt, 1u)] = nlc;
                        }
                    }
                }
            } else {
                const U32 l2 = d - 8u;
                if (!job.allow_via || l2 == l || pd == 8u) continue;
                const float hv = octile_h(gx, gy, job);
                if (gn + job.via_cost + hv >= bound_f) continue;
                const U32 nlc = l2 * lplane + rem;
                const U32 gnb = l2 * b.layer_cells + static_cast<U32>(gy) * static_cast<U32>(b.nx) + static_cast<U32>(gx);
                const U32 nfl = flags[nlc];
                if (!(nfl & kBitTerm) && !cell_track_ok(b.static_cell[gnb], u_net)) continue;
                const int32_t tocc = static_cast<int32_t>(cnt_arr[gnb]) - ((nfl & own_bit) ? 1 : 0);
                if (job.hard && tocc > 0) continue;
                const int32_t vocc = via_check_cached(b, job, gx, gy, flags, own_site, w, h);
                if (vocc < 0 || (job.hard && vocc > 0)) continue;
                const int32_t occ = vocc > tocc ? vocc : tocc;
                const float ht = 1.0f + b.hist[gnb];
                const float nc = occ == 0 ? ht : ht * (1.0f + job.pres * static_cast<float>(occ));
                const float ng = gn + job.via_cost * nc;
                const float nf = ng + hv;
                if (nf >= bound_f) continue;
                const U64 offer = pack_label(ng, 8u, lc);
                if (offer < atomicMin(&dist[nlc], offer)) {
                    if (nf <= band_ceil) {
                        if (!(atomicOr(&flags[nlc], nxt_qbit) & nxt_qbit)) {
                            q_nxt[atomicAdd(&q_cnt[1u - parity], 1u)] = nlc;
                        }
                    } else if (nf <= near_ceil) {
                        atomicMin(&near_min_f, __float_as_uint(nf));
                        if (!(atomicOr(&flags[nlc], kBitNear) & kBitNear)) {
                            near_q[atomicAdd(&near_cnt, 1u)] = nlc;
                        }
                    } else {
                        atomicMin(&far_min_f, __float_as_uint(nf));
                        if (!(atomicOr(&flags[nlc], kBitFar) & kBitFar)) {
                            far_q[atomicAdd(&far_cnt, 1u)] = nlc;
                        }
                    }
                }
            }
        }
        __syncthreads();
        if (lane == 0u) q_cnt[parity] = 0u;
        __syncthreads();

        // Phase C: if current band drained, promote IN PLACE from tiny near_q (NEVER touching far_q!),
        // and only touch far_q when near_q is completely empty!
        while (q_cnt[1u - parity] == 0u) {
            const U32 b_bits = best_goal_bits;
            const float b_f = __uint_as_float(b_bits);
            if (near_cnt > 0u && near_min_f < b_bits) {
                const U32 nc = near_cnt;
                const U32 new_base = near_min_f;
                const float new_ceil = __uint_as_float(new_base) + kBandW;
                if (lane == 0u) {
                    band_base_bits = new_base;
                    act_cnt = 0u;        // reuse aq as compacted temp for remaining near_q!
                    near_min_f = kInfF;
                }
                __syncthreads();
                U32 lmin = kInfF;
                for (U32 i = lane; i < nc; i += blockDim.x) {
                    const U32 lc = near_q[i];
                    const U64 val = dist[lc];
                    const U32 g_bits = unpack_g_bits(val);
                    if (g_bits >= b_bits) {
                        atomicAnd(&flags[lc], ~kBitNear);
                        continue;
                    }
                    const U32 rem = lc % lplane;
                    const int32_t ly = static_cast<int32_t>(rem / w);
                    const int32_t lx = static_cast<int32_t>(rem - static_cast<U32>(ly) * w);
                    const float f = __uint_as_float(g_bits) + octile_h(job.rx0 + lx, job.ry0 + ly, job);
                    if (f >= b_f) {
                        atomicAnd(&flags[lc], ~kBitNear);
                    } else if (f <= new_ceil) {
                        atomicAnd(&flags[lc], ~kBitNear);
                        if (!(atomicOr(&flags[lc], nxt_qbit) & nxt_qbit)) {
                            q_nxt[atomicAdd(&q_cnt[1u - parity], 1u)] = lc;
                        }
                    } else {
                        const U32 fb = __float_as_uint(f);
                        if (fb < lmin) lmin = fb;
                        aq[atomicAdd(&act_cnt, 1u)] = lc;
                    }
                }
                if (lmin < kInfF) atomicMin(&near_min_f, lmin);
                __syncthreads();
                const U32 kept = act_cnt;
                for (U32 i = lane; i < kept; i += blockDim.x) near_q[i] = aq[i];
                __syncthreads();
                if (lane == 0u) near_cnt = kept;
                __syncthreads();
                if (q_cnt[1u - parity] > 0u) break;
                if (kept == 0u && (far_cnt == 0u || far_min_f >= b_bits)) break;
            } else if (far_cnt > 0u && far_min_f < b_bits) {
                // Near queue empty (or all >= bound): clear stale kBitNear flags first, then jump to far_min_f!
                const U32 old_nc = near_cnt;
                for (U32 i = lane; i < old_nc; i += blockDim.x) {
                    atomicAnd(&flags[near_q[i]], ~kBitNear);
                }
                __syncthreads();
                const U32 fc = far_cnt;
                const U32 new_base = far_min_f;
                const float new_band_ceil = __uint_as_float(new_base) + kBandW;
                const float new_near_ceil = __uint_as_float(new_base) + kNearSpan;
                if (lane == 0u) {
                    band_base_bits = new_base;
                    near_ceil_bits = __float_as_uint(new_near_ceil);
                    act_cnt = 0u;  // reuse aq to compact remaining far_q
                    far_min_f = kInfF;
                    near_cnt = 0u;
                    near_min_f = kInfF;
                }
                __syncthreads();
                U32 l_nmin = kInfF, l_fmin = kInfF;
                for (U32 i = lane; i < fc; i += blockDim.x) {
                    const U32 lc = far_q[i];
                    const U64 val = dist[lc];
                    const U32 g_bits = unpack_g_bits(val);
                    if (g_bits >= b_bits) {
                        atomicAnd(&flags[lc], ~kBitFar);
                        continue;
                    }
                    const U32 rem = lc % lplane;
                    const int32_t ly = static_cast<int32_t>(rem / w);
                    const int32_t lx = static_cast<int32_t>(rem - static_cast<U32>(ly) * w);
                    const float f = __uint_as_float(g_bits) + octile_h(job.rx0 + lx, job.ry0 + ly, job);
                    if (f >= b_f) {
                        atomicAnd(&flags[lc], ~kBitFar);
                    } else if (f <= new_band_ceil) {
                        atomicAnd(&flags[lc], ~kBitFar);
                        if (!(atomicOr(&flags[lc], nxt_qbit) & nxt_qbit)) {
                            q_nxt[atomicAdd(&q_cnt[1u - parity], 1u)] = lc;
                        }
                    } else if (f <= new_near_ceil) {
                        atomicAnd(&flags[lc], ~kBitFar);
                        const U32 fb = __float_as_uint(f);
                        if (fb < l_nmin) l_nmin = fb;
                        if (!(atomicOr(&flags[lc], kBitNear) & kBitNear)) {
                            near_q[atomicAdd(&near_cnt, 1u)] = lc;
                        }
                    } else {
                        const U32 fb = __float_as_uint(f);
                        if (fb < l_fmin) l_fmin = fb;
                        aq[atomicAdd(&act_cnt, 1u)] = lc;
                    }
                }
                if (l_nmin < kInfF) atomicMin(&near_min_f, l_nmin);
                if (l_fmin < kInfF) atomicMin(&far_min_f, l_fmin);
                __syncthreads();
                const U32 kept = act_cnt;
                for (U32 i = lane; i < kept; i += blockDim.x) far_q[i] = aq[i];
                __syncthreads();
                if (lane == 0u) far_cnt = kept;
                __syncthreads();
                if (q_cnt[1u - parity] > 0u) break;
                if (near_cnt == 0u && kept == 0u) break;
            } else {
                break;
            }
        }
        ++round;
    }

    if (best_goal_bits != kInfF) {
        for (U32 k = lane; k < job.goal_cnt; k += blockDim.x) {
            const U32 gn = static_cast<U32>(all_goals[job.goal_off + k]);
            const U32 l = gn / b.layer_cells;
            const U32 rem = gn - l * b.layer_cells;
            const int32_t y = static_cast<int32_t>(rem / static_cast<U32>(b.nx));
            const int32_t x = static_cast<int32_t>(rem - static_cast<U32>(y) * static_cast<U32>(b.nx));
            if (x >= job.rx0 && x <= job.rx1 && y >= job.ry0 && y <= job.ry1) {
                const U32 lc = l * lplane + static_cast<U32>(y - job.ry0) * w + static_cast<U32>(x - job.rx0);
                if ((flags[lc] & kBitGoal) && unpack_g_bits(dist[lc]) == best_goal_bits) {
                    atomicMin(&best_goal_lc, lc);
                }
            }
        }
    }
    __syncthreads();

    if (lane == 0u) {
        U32 len = 0u;
        int32_t* dst = out_paths + static_cast<size_t>(ji) * path_cap;
        if (best_goal_bits != kInfF && best_goal_lc != 0xFFFFFFFFu) {
            U32 cur = best_goal_lc;
            while (true) {
                if (len >= path_cap) {
                    len = path_cap + 1u;
                    break;
                }
                const U32 l = cur / lplane;
                const U32 rem = cur - l * lplane;
                const int32_t ly = static_cast<int32_t>(rem / w);
                const int32_t lx = static_cast<int32_t>(rem - static_cast<U32>(ly) * w);
                const int32_t gn = static_cast<int32_t>(l * b.layer_cells +
                                                        static_cast<U32>(job.ry0 + ly) * static_cast<U32>(b.nx) +
                                                        static_cast<U32>(job.rx0 + lx));
                dst[len++] = gn;
                const U64 lbl = dist[cur];
                const U32 d = unpack_dir(lbl);
                const U32 par = unpack_parent(lbl);
                if (d == 9u || par == cur) break;
                cur = par;
            }
            if (len <= path_cap) {
                for (U32 a = 0u, e = len - 1u; a < e; ++a, --e) {
                    const int32_t tmp = dst[a];
                    dst[a] = dst[e];
                    dst[e] = tmp;
                }
            }
        }
        out_res[ji] = {best_goal_bits, len, round, expanded_total};
    }
}

// GAMER-style alternating coalesced row/column/diagonal/layer sweeps (Lin et al., TCAD 2022)
// adapted to HyperRoute's 4-layer 8-direction octile PCB grid with exact static/edge/via rules.
// Zero atomics during sweeps, zero queues, 100% deterministic.
__global__ void search_gamer_kernel(
    DevBoard b,
    const HrGpuJobDesc* jobs,
    const int32_t* all_sources,
    const int32_t* all_goals,
    const HrGpuTermCell* all_terms,
    const U32* all_own_exact,
    const U32* all_own_margin,
    const int32_t* all_own_vias,
    const U32* all_corr_bits,
    U64* all_dist,
    U64* all_frozen,
    U32* all_flags,
    U32* all_own_site,
    U32* all_q0,
    U32* all_q1,
    HrGpuJobRes* out_res,
    int32_t* out_paths,
    U32 path_cap,
    U32 max_sweeps) {
    const U32 ji = blockIdx.x;
    const U32 lane = threadIdx.x;
    const HrGpuJobDesc job = jobs[ji];
    const U32 w = static_cast<U32>(job.rx1 - job.rx0 + 1);
    const U32 h = static_cast<U32>(job.ry1 - job.ry0 + 1);
    const U32 lplane = w * h;
    const U32 n_cells = static_cast<U32>(b.nl) * lplane;
    const U32 u_net = static_cast<U32>(job.net);

    float* gdist = reinterpret_cast<float*>(all_dist + job.scratch_base);
    U32* gpar = reinterpret_cast<U32*>(all_frozen + job.scratch_base);
    U32* flags = all_flags + job.scratch_base;
    U32* own_site = all_own_site + job.site_base;
    float* ccost = reinterpret_cast<float*>(all_q0 + job.scratch_base);
    float* vcost = reinterpret_cast<float*>(all_q1 + job.site_base);

    __shared__ U32 changed;
    __shared__ U32 best_goal_bits;
    __shared__ U32 best_goal_lc;
    if (lane == 0u) {
        changed = 0u;
        best_goal_bits = kInfF;
        best_goal_lc = 0xFFFFFFFFu;
    }
    __syncthreads();

    // 1. Scatter own stamps, own vias, terminals, goals.
    for (U32 k = lane; k < job.own_exact_cnt; k += blockDim.x) {
        const U32 gn = all_own_exact[job.own_exact_off + k];
        const U32 l = gn / b.layer_cells;
        const U32 rem = gn - l * b.layer_cells;
        const int32_t y = static_cast<int32_t>(rem / static_cast<U32>(b.nx));
        const int32_t x = static_cast<int32_t>(rem - static_cast<U32>(y) * static_cast<U32>(b.nx));
        if (x >= job.rx0 && x <= job.rx1 && y >= job.ry0 && y <= job.ry1) {
            const U32 s2d = static_cast<U32>(y - job.ry0) * w + static_cast<U32>(x - job.rx0);
            atomicOr(&flags[l * lplane + s2d], kBitOwnExact | kBitOwnMargin);
            atomicOr(&own_site[s2d], kSiteOwnExact | kSiteOwnMargin);
        }
    }
    if (job.hard) {
        for (U32 k = lane; k < job.own_margin_cnt; k += blockDim.x) {
            const U32 gn = all_own_margin[job.own_margin_off + k];
            const U32 l = gn / b.layer_cells;
            const U32 rem = gn - l * b.layer_cells;
            const int32_t y = static_cast<int32_t>(rem / static_cast<U32>(b.nx));
            const int32_t x = static_cast<int32_t>(rem - static_cast<U32>(y) * static_cast<U32>(b.nx));
            if (x >= job.rx0 && x <= job.rx1 && y >= job.ry0 && y <= job.ry1) {
                const U32 s2d = static_cast<U32>(y - job.ry0) * w + static_cast<U32>(x - job.rx0);
                atomicOr(&flags[l * lplane + s2d], kBitOwnMargin);
                atomicOr(&own_site[s2d], kSiteOwnMargin);
            }
        }
    }
    for (U32 k = lane; k < job.own_via_cnt; k += blockDim.x) {
        const U32 gc = static_cast<U32>(all_own_vias[job.own_via_off + k]);
        const int32_t y = static_cast<int32_t>(gc / static_cast<U32>(b.nx));
        const int32_t x = static_cast<int32_t>(gc - static_cast<U32>(y) * static_cast<U32>(b.nx));
        if (x >= job.rx0 && x <= job.rx1 && y >= job.ry0 && y <= job.ry1) {
            atomicOr(&own_site[static_cast<U32>(y - job.ry0) * w + static_cast<U32>(x - job.rx0)], kSiteOwnVia);
        }
    }
    for (U32 k = lane; k < job.term_cnt; k += blockDim.x) {
        const HrGpuTermCell tc = all_terms[job.term_off + k];
        const U32 gn = static_cast<U32>(tc.node);
        const U32 l = gn / b.layer_cells;
        const U32 rem = gn - l * b.layer_cells;
        const int32_t y = static_cast<int32_t>(rem / static_cast<U32>(b.nx));
        const int32_t x = static_cast<int32_t>(rem - static_cast<U32>(y) * static_cast<U32>(b.nx));
        if (x >= job.rx0 && x <= job.rx1 && y >= job.ry0 && y <= job.ry1) {
            const U32 lc = l * lplane + static_cast<U32>(y - job.ry0) * w + static_cast<U32>(x - job.rx0);
            atomicOr(&flags[lc], kBitTerm | (static_cast<U32>(tc.exit_mask) << 8));
        }
    }
    __syncthreads();

    // 2. Precompute contiguous cell_cost[lc] and init gdist/gpar in one coalesced pass!
    const uint16_t* const cnt_arr = job.hard ? b.count_m : b.count;
    const U32 own_bit = job.hard ? kBitOwnMargin : kBitOwnExact;
    for (U32 lc = lane; lc < n_cells; lc += blockDim.x) {
        gdist[lc] = __uint_as_float(kInfF);
        gpar[lc] = 0xFFFFFFFFu;
        const U32 l = lc / lplane;
        const U32 rem = lc - l * lplane;
        const int32_t ly = static_cast<int32_t>(rem / w);
        const int32_t lx = static_cast<int32_t>(rem - static_cast<U32>(ly) * w);
        const int32_t gx = job.rx0 + lx;
        const int32_t gy = job.ry0 + ly;
        const U32 fl = flags[lc];
        if (!in_corridor(gx, gy, job, b, all_corr_bits)) {
            ccost[lc] = -1.0f;
            continue;
        }
        const U32 gn = l * b.layer_cells + static_cast<U32>(gy) * static_cast<U32>(b.nx) + static_cast<U32>(gx);
        const U32 sc = b.static_cell[gn];
        const bool is_term = (fl & kBitTerm) != 0u;
        if (!is_term && !cell_track_ok(sc, u_net)) {
            ccost[lc] = -1.0f;
            continue;
        }
        const int32_t occ = static_cast<int32_t>(cnt_arr[gn]) - ((fl & own_bit) ? 1 : 0);
        if (job.hard && occ > 0) {
            ccost[lc] = -1.0f;
            continue;
        }
        if (sc & kStaticNear) flags[lc] = fl | kBitNear;  // mark near-obstacle cells for edge check
        const float ht = 1.0f + b.hist[gn];
        ccost[lc] = occ == 0 ? ht : ht * (1.0f + job.pres * static_cast<float>(occ));
    }
    // Precompute via legality/cost lazily or per-2D-site (mark uncomputed with -2.0f so we only
    // check via_check_cached on sites that actually have finite gdist!).
    for (U32 s2d = lane; s2d < lplane; s2d += blockDim.x) {
        vcost[s2d] = -2.0f;
    }
    __syncthreads();

    // Mark goals and seed sources.
    for (U32 k = lane; k < job.goal_cnt; k += blockDim.x) {
        const U32 gn = static_cast<U32>(all_goals[job.goal_off + k]);
        const U32 l = gn / b.layer_cells;
        const U32 rem = gn - l * b.layer_cells;
        const int32_t y = static_cast<int32_t>(rem / static_cast<U32>(b.nx));
        const int32_t x = static_cast<int32_t>(rem - static_cast<U32>(y) * static_cast<U32>(b.nx));
        if (x >= job.rx0 && x <= job.rx1 && y >= job.ry0 && y <= job.ry1) {
            const U32 lc = l * lplane + static_cast<U32>(y - job.ry0) * w + static_cast<U32>(x - job.rx0);
            if (ccost[lc] >= 0.0f) atomicOr(&flags[lc], kBitGoal);
        }
    }
    for (U32 k = lane; k < job.src_cnt; k += blockDim.x) {
        const U32 gn = static_cast<U32>(all_sources[job.src_off + k]);
        const U32 l = gn / b.layer_cells;
        const U32 rem = gn - l * b.layer_cells;
        const int32_t y = static_cast<int32_t>(rem / static_cast<U32>(b.nx));
        const int32_t x = static_cast<int32_t>(rem - static_cast<U32>(y) * static_cast<U32>(b.nx));
        if (x < job.rx0 || x > job.rx1 || y < job.ry0 || y > job.ry1) continue;
        const U32 lc = l * lplane + static_cast<U32>(y - job.ry0) * w + static_cast<U32>(x - job.rx0);
        const float nc = ccost[lc];
        if (nc < 0.0f) continue;
        const float g0 = fmaxf(0.0f, nc - 1.0f);
        gdist[lc] = g0;
        gpar[lc] = (9u << 28) | lc;
        if (flags[lc] & kBitGoal) atomicMin(&best_goal_bits, __float_as_uint(g0));
    }
    __syncthreads();

    auto edge_ok = [&](U32 l, int32_t lx, int32_t ly, U32 lc, U32 nlc, U32 d, U32 fl, U32 nfl) -> bool {
        if (!((fl | nfl) & (kBitTerm | kBitNear))) return true;
        if (fl & kBitTerm) return (((fl >> 8) & 0xFFu) & (1u << d)) != 0u;
        if (nfl & kBitTerm) return (((nfl >> 8) & 0xFFu) & (1u << ((d + 4u) & 7u))) != 0u;
        const int32_t gx = job.rx0 + lx, gy = job.ry0 + ly;
        const U32 gn_id = l * b.layer_cells + static_cast<U32>(gy) * static_cast<U32>(b.nx) + static_cast<U32>(gx);
        const int32_t sn = b.edge_slot[gn_id];
        int32_t bl = kEdgeFree;
        if (sn >= 0) {
            bl = b.edge_val[static_cast<U32>(sn) * 8u + d];
        } else {
            const U32 gnb = l * b.layer_cells + static_cast<U32>(gy + c_dy[d]) * static_cast<U32>(b.nx) + static_cast<U32>(gx + c_dx[d]);
            const int32_t sb = b.edge_slot[gnb];
            if (sb >= 0) bl = b.edge_val[static_cast<U32>(sb) * 8u + ((d + 4u) & 7u)];
        }
        return bl == kEdgeFree || bl == job.net;
    };

    const U32 total_rows = static_cast<U32>(b.nl) * h;
    const U32 total_cols = static_cast<U32>(b.nl) * w;
    U32 sweep = 0u;
    for (; sweep < max_sweeps; ++sweep) {
        if (lane == 0u) changed = 0u;
        __syncthreads();
        const float bound_f = __uint_as_float(best_goal_bits);
        U32 loc_chg = 0u;

        // Pass 1: X-sweep L->R (d=0) and R->L (d=4), one thread per (layer, row) — ZERO atomics!
        for (U32 r = lane; r < total_rows; r += blockDim.x) {
            const U32 l = r / h;
            if (job.no_track_layers & (1u << l)) continue;
            const int32_t ly = static_cast<int32_t>(r - l * h);
            const U32 row_base = l * lplane + static_cast<U32>(ly) * w;
            const float step_e = b.dir_step[l * 8u + 0u];
            const float step_w = b.dir_step[l * 8u + 4u];
            // Left -> Right (d = 0)
            for (U32 lx = 0u; lx + 1u < w; ++lx) {
                const U32 lc = row_base + lx;
                const float g = gdist[lc];
                if (g >= bound_f) continue;
                const U32 nlc = lc + 1u;
                const float nc = ccost[nlc];
                if (nc < 0.0f) continue;
                const U32 pd = (gpar[lc] >> 28) & 0xFu;
                const float ng = g + (step_e * nc + b.bend_tab[(pd < 8u ? pd : 8u) * 8u + 0u]);
                if (ng < gdist[nlc] && ng < bound_f && ng > g) {
                    const U32 fl = flags[lc], nfl = flags[nlc];
                    if (edge_ok(l, static_cast<int32_t>(lx), ly, lc, nlc, 0u, fl, nfl)) {
                        gdist[nlc] = ng;
                        gpar[nlc] = (0u << 28) | lc;
                        loc_chg = 1u;
                        if (nfl & kBitGoal) atomicMin(&best_goal_bits, __float_as_uint(ng));
                    }
                }
            }
            // Right -> Left (d = 4)
            for (int32_t lx = static_cast<int32_t>(w) - 1; lx > 0; --lx) {
                const U32 lc = row_base + static_cast<U32>(lx);
                const float g = gdist[lc];
                if (g >= bound_f) continue;
                const U32 nlc = lc - 1u;
                const float nc = ccost[nlc];
                if (nc < 0.0f) continue;
                const U32 pd = (gpar[lc] >> 28) & 0xFu;
                const float ng = g + (step_w * nc + b.bend_tab[(pd < 8u ? pd : 8u) * 8u + 4u]);
                if (ng < gdist[nlc] && ng < bound_f && ng > g) {
                    const U32 fl = flags[lc], nfl = flags[nlc];
                    if (edge_ok(l, lx, ly, lc, nlc, 4u, fl, nfl)) {
                        gdist[nlc] = ng;
                        gpar[nlc] = (4u << 28) | lc;
                        loc_chg = 1u;
                        if (nfl & kBitGoal) atomicMin(&best_goal_bits, __float_as_uint(ng));
                    }
                }
            }
        }
        __syncthreads();

        // Pass 2: Race-free 100% coalesced row-by-row Y + 45° diagonal sweeps (T->B and B->T).
        // Each row ly reads ONLY row ly-1 (or ly+1) after __syncthreads(): ZERO races, 100% deterministic,
        // and 100% unit-stride coalesced across lx!
        const float bound_f2 = __uint_as_float(best_goal_bits);
        for (U32 l = 0u; l < static_cast<U32>(b.nl); ++l) {
            if (job.no_track_layers & (1u << l)) continue;
            const U32 loff = l * lplane;
            // Top -> Bottom: relax into (lx, ly) from (lx, ly-1) [d=2], (lx-1, ly-1) [d=1], (lx+1, ly-1) [d=3]
            for (int32_t ly = 1; ly < static_cast<int32_t>(h); ++ly) {
                for (int32_t lx = static_cast<int32_t>(lane); lx < static_cast<int32_t>(w); lx += static_cast<int32_t>(blockDim.x)) {
                    const U32 nlc = loff + static_cast<U32>(ly) * w + static_cast<U32>(lx);
                    const float nc = ccost[nlc];
                    if (nc < 0.0f) continue;
                    float best_g = gdist[nlc];
                    U32 best_p = gpar[nlc];
                    const U32 nfl = flags[nlc];
                    const int32_t src_dx[3] = {0, -1, 1};
                    const U32 dirs[3] = {2u, 1u, 3u};
                    for (int k = 0; k < 3; ++k) {
                        const int32_t sx = lx + src_dx[k];
                        if (sx < 0 || sx >= static_cast<int32_t>(w)) continue;
                        const U32 lc = loff + static_cast<U32>(ly - 1) * w + static_cast<U32>(sx);
                        const float g = gdist[lc];
                        if (g >= bound_f2 || g >= best_g) continue;
                        const U32 pd = (gpar[lc] >> 28) & 0xFu;
                        const U32 d = dirs[k];
                        const float ng = g + (b.dir_step[l * 8u + d] * nc + b.bend_tab[(pd < 8u ? pd : 8u) * 8u + d]);
                        if (ng < best_g && ng < bound_f2 && ng > g) {
                            const U32 fl = flags[lc];
                            if (edge_ok(l, sx, ly - 1, lc, nlc, d, fl, nfl)) {
                                best_g = ng;
                                best_p = (d << 28) | lc;
                            }
                        }
                    }
                    if (best_g < gdist[nlc]) {
                        gdist[nlc] = best_g;
                        gpar[nlc] = best_p;
                        loc_chg = 1u;
                        if (nfl & kBitGoal) atomicMin(&best_goal_bits, __float_as_uint(best_g));
                    }
                }
                __syncthreads();
            }
            // Bottom -> Top: relax into (lx, ly) from (lx, ly+1) [d=6], (lx+1, ly+1) [d=5], (lx-1, ly+1) [d=7]
            for (int32_t ly = static_cast<int32_t>(h) - 2; ly >= 0; --ly) {
                for (int32_t lx = static_cast<int32_t>(lane); lx < static_cast<int32_t>(w); lx += static_cast<int32_t>(blockDim.x)) {
                    const U32 nlc = loff + static_cast<U32>(ly) * w + static_cast<U32>(lx);
                    const float nc = ccost[nlc];
                    if (nc < 0.0f) continue;
                    float best_g = gdist[nlc];
                    U32 best_p = gpar[nlc];
                    const U32 nfl = flags[nlc];
                    const int32_t src_dx[3] = {0, 1, -1};
                    const U32 dirs[3] = {6u, 5u, 7u};
                    for (int k = 0; k < 3; ++k) {
                        const int32_t sx = lx + src_dx[k];
                        if (sx < 0 || sx >= static_cast<int32_t>(w)) continue;
                        const U32 lc = loff + static_cast<U32>(ly + 1) * w + static_cast<U32>(sx);
                        const float g = gdist[lc];
                        if (g >= bound_f2 || g >= best_g) continue;
                        const U32 pd = (gpar[lc] >> 28) & 0xFu;
                        const U32 d = dirs[k];
                        const float ng = g + (b.dir_step[l * 8u + d] * nc + b.bend_tab[(pd < 8u ? pd : 8u) * 8u + d]);
                        if (ng < best_g && ng < bound_f2 && ng > g) {
                            const U32 fl = flags[lc];
                            if (edge_ok(l, sx, ly + 1, lc, nlc, d, fl, nfl)) {
                                best_g = ng;
                                best_p = (d << 28) | lc;
                            }
                        }
                    }
                    if (best_g < gdist[nlc]) {
                        gdist[nlc] = best_g;
                        gpar[nlc] = best_p;
                        loc_chg = 1u;
                        if (nfl & kBitGoal) atomicMin(&best_goal_bits, __float_as_uint(best_g));
                    }
                }
                __syncthreads();
            }
        }

        // Pass 3: Z-sweep (via transitions across all layers at each 2D site) — 100% coalesced!
        if (job.allow_via && b.nl > 1) {
            const float bound_f3 = __uint_as_float(best_goal_bits);
            for (U32 s2d = lane; s2d < lplane; s2d += blockDim.x) {
                float min_g = bound_f3;
                U32 min_l = 0xFFFFFFFFu;
                for (U32 l = 0u; l < static_cast<U32>(b.nl); ++l) {
                    const U32 lc = l * lplane + s2d;
                    const float g = gdist[lc];
                    const U32 pd = (gpar[lc] >> 28) & 0xFu;
                    if (g < min_g && pd != 8u) {
                        min_g = g;
                        min_l = l;
                    }
                }
                if (min_l == 0xFFFFFFFFu || min_g + job.via_cost >= bound_f3) continue;
                float vc_val = vcost[s2d];
                if (vc_val == -2.0f) {
                    const int32_t ly = static_cast<int32_t>(s2d / w);
                    const int32_t lx = static_cast<int32_t>(s2d - static_cast<U32>(ly) * w);
                    const int32_t vocc = via_check_cached(b, job, job.rx0 + lx, job.ry0 + ly, flags, own_site, w, h);
                    vc_val = (vocc < 0 || (job.hard && vocc > 0)) ? -1.0f : static_cast<float>(vocc);
                    vcost[s2d] = vc_val;
                }
                if (vc_val < 0.0f) continue;
                const int32_t vocc = static_cast<int32_t>(vc_val);
                const U32 src_lc = min_l * lplane + s2d;
                const int32_t ly = static_cast<int32_t>(s2d / w);
                const int32_t lx = static_cast<int32_t>(s2d - static_cast<U32>(ly) * w);
                const U32 gc = static_cast<U32>(job.ry0 + ly) * static_cast<U32>(b.nx) + static_cast<U32>(job.rx0 + lx);
                for (U32 l2 = 0u; l2 < static_cast<U32>(b.nl); ++l2) {
                    if (l2 == min_l) continue;
                    const U32 nlc = l2 * lplane + s2d;
                    if (ccost[nlc] < 0.0f) continue;
                    const U32 gnb = l2 * b.layer_cells + gc;
                    const U32 nfl = flags[nlc];
                    const int32_t tocc = static_cast<int32_t>(cnt_arr[gnb]) - ((nfl & own_bit) ? 1 : 0);
                    const int32_t occ = vocc > tocc ? vocc : tocc;
                    const float ht = 1.0f + b.hist[gnb];
                    const float nc = occ == 0 ? ht : ht * (1.0f + job.pres * static_cast<float>(occ));
                    const float ng = min_g + job.via_cost * nc;
                    if (ng < gdist[nlc] && ng < bound_f3 && ng > min_g) {
                        gdist[nlc] = ng;
                        gpar[nlc] = (8u << 28) | src_lc;
                        loc_chg = 1u;
                        if (nfl & kBitGoal) atomicMin(&best_goal_bits, __float_as_uint(ng));
                    }
                }
            }
        }
        if (loc_chg) atomicOr(&changed, 1u);
        __syncthreads();
        if (changed == 0u) {
            ++sweep;
            break;
        }
    }

    if (best_goal_bits != kInfF) {
        for (U32 k = lane; k < job.goal_cnt; k += blockDim.x) {
            const U32 gn = static_cast<U32>(all_goals[job.goal_off + k]);
            const U32 l = gn / b.layer_cells;
            const U32 rem = gn - l * b.layer_cells;
            const int32_t y = static_cast<int32_t>(rem / static_cast<U32>(b.nx));
            const int32_t x = static_cast<int32_t>(rem - static_cast<U32>(y) * static_cast<U32>(b.nx));
            if (x >= job.rx0 && x <= job.rx1 && y >= job.ry0 && y <= job.ry1) {
                const U32 lc = l * lplane + static_cast<U32>(y - job.ry0) * w + static_cast<U32>(x - job.rx0);
                if ((flags[lc] & kBitGoal) && __float_as_uint(gdist[lc]) == best_goal_bits) {
                    atomicMin(&best_goal_lc, lc);
                }
            }
        }
    }
    __syncthreads();

    if (lane == 0u) {
        U32 len = 0u;
        int32_t* dst = out_paths + static_cast<size_t>(ji) * path_cap;
        if (best_goal_bits != kInfF && best_goal_lc != 0xFFFFFFFFu) {
            U32 cur = best_goal_lc;
            while (true) {
                if (len >= path_cap) {
                    len = path_cap + 1u;
                    break;
                }
                const U32 l = cur / lplane;
                const U32 rem = cur - l * lplane;
                const int32_t ly = static_cast<int32_t>(rem / w);
                const int32_t lx = static_cast<int32_t>(rem - static_cast<U32>(ly) * w);
                const int32_t gn = static_cast<int32_t>(l * b.layer_cells +
                                                        static_cast<U32>(job.ry0 + ly) * static_cast<U32>(b.nx) +
                                                        static_cast<U32>(job.rx0 + lx));
                dst[len++] = gn;
                const U32 pword = gpar[cur];
                const U32 d = (pword >> 28) & 0xFu;
                const U32 par = pword & 0x0FFFFFFFu;
                if (d == 9u || par == cur || pword == 0xFFFFFFFFu) break;
                cur = par;
            }
            if (len <= path_cap) {
                for (U32 a = 0u, e = len - 1u; a < e; ++a, --e) {
                    const int32_t tmp = dst[a];
                    dst[a] = dst[e];
                    dst[e] = tmp;
                }
            }
        }
        out_res[ji] = {best_goal_bits, len, sweep, sweep * n_cells};
    }
}

void set_err(char* buf, int cap, const std::string& msg) {
    if (!buf || cap <= 0) return;
    const size_t n = std::min(msg.size(), static_cast<size_t>(cap - 1));
    std::memcpy(buf, msg.data(), n);
    buf[n] = '\0';
}

void hip_check(hipError_t e, const char* what) {
    if (e != hipSuccess) {
        throw std::runtime_error(std::string(what) + ": " + hipGetErrorString(e));
    }
}

template <class T>
struct DevBuf {
    T* ptr = nullptr;
    size_t cap = 0;
    void ensure(size_t n, const char* tag) {
        if (n <= cap) return;
        if (ptr) (void)hipFree(ptr);
        ptr = nullptr;
        cap = 0;
        if (n == 0) return;
        hip_check(hipMalloc(&ptr, n * sizeof(T)), tag);
        cap = n;
    }
    void upload(const T* src, size_t n, const char* tag) {
        ensure(n, tag);
        if (n > 0) hip_check(hipMemcpy(ptr, src, n * sizeof(T), hipMemcpyHostToDevice), tag);
    }
    ~DevBuf() {
        if (ptr) (void)hipFree(ptr);
    }
};

}  // namespace

struct HrGpuWbCtx {
    int device_ordinal = -1;
    std::string device_name;
    DevBoard board{};
    uint32_t scratch_cell_cap = 0;
    uint32_t site_cell_cap = 0;
    size_t total_nodes = 0;
    size_t blk_cells = 0;

    DevBuf<U32> d_static_cell;
    DevBuf<uint8_t> d_no_via;
    DevBuf<int32_t> d_edge_slot;
    DevBuf<int32_t> d_edge_val;
    DevBuf<float> d_dir_step;
    DevBuf<float> d_bend_tab;
    DevBuf<DevViaClass> d_via_classes;
    DevBuf<uint8_t> d_via_sites;
    DevBuf<HrGpuViaSpan> d_via_spans;
    DevBuf<HrGpuOffset> d_via_disk;

    DevBuf<uint16_t> d_count;
    DevBuf<uint16_t> d_count_m;
    DevBuf<uint16_t> d_site_occ;
    DevBuf<uint16_t> d_site_m_nz;
    DevBuf<uint16_t> d_blk_nz;
    DevBuf<uint16_t> d_blk_nz_m;
    DevBuf<float> d_hist;

    DevBuf<U32> d_own_exact;
    DevBuf<U32> d_own_margin;

    DevBuf<HrGpuJobDesc> d_jobs;
    DevBuf<int32_t> d_sources;
    DevBuf<int32_t> d_goals;
    DevBuf<HrGpuTermCell> d_terms;
    DevBuf<int32_t> d_own_vias;
    DevBuf<U32> d_corr_bits;
    DevBuf<HrGpuJobRes> d_res;
    DevBuf<int32_t> d_paths;

    DevBuf<U64> d_dist;
    DevBuf<U64> d_frozen;
    DevBuf<U32> d_flags;
    DevBuf<U32> d_own_site;
    DevBuf<U32> d_q0;
    DevBuf<U32> d_q1;
    DevBuf<U32> d_near;
    DevBuf<U32> d_far;
    DevBuf<U32> d_act;

    HrGpuStats stats{};
};

extern "C" {

HR_GPU_API HrGpuWbCtx* hr_gpu_wb_create(const HrGpuBoardStatic* b, char* device_name_out, int device_name_cap,
                                        char* err_out, int err_cap) {
    try {
        int count = 0;
        hip_check(hipGetDeviceCount(&count), "hipGetDeviceCount");
        int ordinal = -1;
        hipDeviceProp_t prop{};
        for (int i = 0; i < count; ++i) {
            hipDeviceProp_t p{};
            hip_check(hipGetDeviceProperties(&p, i), "hipGetDeviceProperties");
            if (!p.integrated) {
                ordinal = i;
                prop = p;
                break;
            }
        }
        if (ordinal < 0) throw std::runtime_error("no discrete HIP GPU found");
        hip_check(hipSetDevice(ordinal), "hipSetDevice");

        auto* ctx = new HrGpuWbCtx();
        ctx->device_ordinal = ordinal;
        ctx->device_name = std::string(prop.name) + " (" + prop.gcnArchName + ")";
        set_err(device_name_out, device_name_cap, ctx->device_name);

        const size_t lc = static_cast<size_t>(b->nx) * static_cast<size_t>(b->ny);
        const size_t tn = static_cast<size_t>(b->nl) * lc;
        const size_t bc = static_cast<size_t>(b->blk_nx) * static_cast<size_t>(b->blk_ny);
        ctx->total_nodes = tn;
        ctx->blk_cells = bc;

        ctx->d_static_cell.upload(b->static_cell, tn, "static_cell");
        ctx->d_no_via.upload(b->no_via, lc, "no_via");
        ctx->d_edge_slot.upload(b->edge_slot, tn, "edge_slot");
        ctx->d_edge_val.upload(b->edge_val, static_cast<size_t>(b->num_edge_slots) * 8u, "edge_val");
        ctx->d_dir_step.upload(b->dir_step, static_cast<size_t>(b->nl) * 8u, "dir_step");
        ctx->d_bend_tab.upload(b->bend_tab, 72u, "bend_tab");

        std::vector<DevViaClass> vcs(b->num_via_classes);
        std::vector<uint8_t> vsites;
        std::vector<HrGpuViaSpan> vspans;
        std::vector<HrGpuOffset> vdisk;
        for (uint32_t i = 0; i < b->num_via_classes; ++i) {
            const auto& src = b->via_classes[i];
            vcs[i].sites_off = static_cast<uint32_t>(vsites.size());
            vcs[i].spans_off = static_cast<uint32_t>(vspans.size());
            vcs[i].num_spans = src.num_spans;
            vcs[i].disk_off = static_cast<uint32_t>(vdisk.size());
            vcs[i].num_disk = src.num_disk;
            vcs[i].r = src.r;
            vsites.insert(vsites.end(), src.sites, src.sites + lc);
            vspans.insert(vspans.end(), src.spans, src.spans + src.num_spans);
            vdisk.insert(vdisk.end(), src.disk, src.disk + src.num_disk);
        }
        ctx->d_via_classes.upload(vcs.data(), vcs.size(), "via_classes");
        ctx->d_via_sites.upload(vsites.data(), vsites.size(), "via_sites");
        ctx->d_via_spans.upload(vspans.data(), vspans.size(), "via_spans");
        ctx->d_via_disk.upload(vdisk.data(), vdisk.size(), "via_disk");

        ctx->d_count.ensure(tn, "count");
        ctx->d_count_m.ensure(tn, "count_m");
        ctx->d_site_occ.ensure(lc, "site_occ");
        ctx->d_site_m_nz.ensure(lc, "site_m_nz");
        ctx->d_blk_nz.ensure(bc, "blk_nz");
        ctx->d_blk_nz_m.ensure(bc, "blk_nz_m");
        ctx->d_hist.ensure(tn, "hist");

        const uint32_t cap = b->scratch_cell_cap > 0 ? b->scratch_cell_cap : (48u << 20);
        const uint32_t scap = (cap / static_cast<uint32_t>(std::max(1, b->nl))) + 4096u;
        ctx->scratch_cell_cap = cap;
        ctx->site_cell_cap = scap;
        ctx->d_dist.ensure(cap, "dist");
        ctx->d_frozen.ensure(cap, "frozen");
        ctx->d_flags.ensure(cap, "flags");
        ctx->d_own_site.ensure(scap, "own_site");
        ctx->d_q0.ensure(cap, "q0");
        ctx->d_q1.ensure(cap, "q1");
        ctx->d_near.ensure(cap, "near");
        ctx->d_far.ensure(cap, "far");
        ctx->d_act.ensure(cap, "act");

        ctx->board = {
            b->nl, b->nx, b->ny, b->cf, b->cnx, b->cny, b->blk_nx, b->blk_ny,
            static_cast<uint32_t>(lc),
            ctx->d_static_cell.ptr, ctx->d_no_via.ptr, ctx->d_edge_slot.ptr, ctx->d_edge_val.ptr,
            ctx->d_dir_step.ptr, ctx->d_bend_tab.ptr,
            ctx->d_via_classes.ptr, ctx->d_via_sites.ptr, ctx->d_via_spans.ptr, ctx->d_via_disk.ptr,
            ctx->d_count.ptr, ctx->d_count_m.ptr, ctx->d_site_occ.ptr, ctx->d_site_m_nz.ptr,
            ctx->d_blk_nz.ptr, ctx->d_blk_nz_m.ptr, ctx->d_hist.ptr
        };
        return ctx;
    } catch (const std::exception& e) {
        set_err(err_out, err_cap, e.what());
        return nullptr;
    }
}

HR_GPU_API int hr_gpu_wb_sync_dynamic(HrGpuWbCtx* ctx, const HrGpuBoardDynamic* dyn, char* err_out, int err_cap) {
    try {
        const auto t0 = std::chrono::steady_clock::now();
        hip_check(hipSetDevice(ctx->device_ordinal), "hipSetDevice");
        const size_t lc = ctx->board.layer_cells;
        const size_t tn = ctx->total_nodes;
        const size_t bc = ctx->blk_cells;
        ctx->d_count.upload(dyn->count, tn, "count");
        ctx->d_site_occ.upload(dyn->site_occ, lc, "site_occ");
        ctx->d_blk_nz.upload(dyn->blk_nz, bc, "blk_nz");
        ctx->d_hist.upload(dyn->hist, tn, "hist");
        if (dyn->upload_margin && dyn->count_m && dyn->site_m_nz && dyn->blk_nz_m) {
            ctx->d_count_m.upload(dyn->count_m, tn, "count_m");
            ctx->d_site_m_nz.upload(dyn->site_m_nz, lc, "site_m_nz");
            ctx->d_blk_nz_m.upload(dyn->blk_nz_m, bc, "blk_nz_m");
        }
        ctx->stats.sync_calls++;
        ctx->stats.sync_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        return 0;
    } catch (const std::exception& e) {
        set_err(err_out, err_cap, e.what());
        return -1;
    }
}

HR_GPU_API int hr_gpu_wb_upload_own(HrGpuWbCtx* ctx, const uint32_t* own_exact, uint32_t n_exact,
                                    const uint32_t* own_margin, uint32_t n_margin, char* err_out, int err_cap) {
    try {
        const auto t0 = std::chrono::steady_clock::now();
        hip_check(hipSetDevice(ctx->device_ordinal), "hipSetDevice");
        ctx->d_own_exact.upload(own_exact, n_exact, "own_exact");
        ctx->d_own_margin.upload(own_margin, n_margin, "own_margin");
        ctx->stats.own_upload_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        return 0;
    } catch (const std::exception& e) {
        set_err(err_out, err_cap, e.what());
        return -1;
    }
}

HR_GPU_API int hr_gpu_wb_solve_batch(HrGpuWbCtx* ctx, const HrGpuBatchReq* req, HrGpuJobRes* res_out,
                                     int32_t* paths_out, char* err_out, int err_cap) {
    try {
        if (req->num_jobs == 0) return 0;
        hip_check(hipSetDevice(ctx->device_ordinal), "hipSetDevice");
        const auto t0 = std::chrono::steady_clock::now();
        ctx->d_sources.upload(req->sources, req->num_sources, "sources");
        ctx->d_goals.upload(req->goals, req->num_goals, "goals");
        ctx->d_terms.upload(req->terms, req->num_terms, "terms");
        ctx->d_own_vias.upload(req->own_vias, req->num_own_vias, "own_vias");
        ctx->d_corr_bits.upload(req->corr_bits, req->num_corr_words, "corr_bits");
        ctx->stats.batch_upload_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();

        std::vector<HrGpuJobDesc> chunk;
        chunk.reserve(req->num_jobs);
        uint32_t idx = 0;
        while (idx < req->num_jobs) {
            chunk.clear();
            uint32_t used_cells = 0;
            uint32_t used_sites = 0;
            const uint32_t start_idx = idx;
            while (idx < req->num_jobs) {
                HrGpuJobDesc j = req->jobs[idx];
                const uint32_t w = static_cast<uint32_t>(j.rx1 - j.rx0 + 1);
                const uint32_t h = static_cast<uint32_t>(j.ry1 - j.ry0 + 1);
                const uint32_t lplane = w * h;
                const uint32_t ncells = static_cast<uint32_t>(ctx->board.nl) * lplane;
                if (ncells > ctx->scratch_cell_cap || lplane > ctx->site_cell_cap) {
                    throw std::runtime_error("single GPU job exceeds scratch_cell_cap");
                }
                if (!chunk.empty() && (used_cells + ncells > ctx->scratch_cell_cap || used_sites + lplane > ctx->site_cell_cap)) {
                    break;
                }
                j.scratch_base = used_cells;
                j.site_base = used_sites;
                used_cells += ncells;
                used_sites += lplane;
                chunk.push_back(j);
                ++idx;
            }
            const uint32_t csize = static_cast<uint32_t>(chunk.size());
            const auto tu0 = std::chrono::steady_clock::now();
            ctx->d_jobs.upload(chunk.data(), csize, "jobs");
            ctx->d_res.ensure(csize, "res");
            ctx->d_paths.ensure(static_cast<size_t>(csize) * req->path_cap, "paths");
            ctx->stats.batch_upload_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tu0).count();

            const char* solver_env = std::getenv("HR_GPU_SOLVER");
            const bool use_gamer = solver_env && std::strcmp(solver_env, "gamer") == 0;
            const float band_w = std::getenv("HR_GPU_BAND_W") ? std::max(1.0f, static_cast<float>(std::atof(std::getenv("HR_GPU_BAND_W")))) : 16.0f;
            const U32 round_cap = std::getenv("HR_GPU_MAX_ROUNDS") ? static_cast<U32>(std::max(1, std::atoi(std::getenv("HR_GPU_MAX_ROUNDS")))) : (use_gamer ? 12u : 600u);
            const U32 exp_cap = std::getenv("HR_GPU_MAX_EXP") ? static_cast<U32>(std::max(0, std::atoi(std::getenv("HR_GPU_MAX_EXP")))) : 250000u;
            const auto tk0 = std::chrono::steady_clock::now();
            hip_check(hipMemsetAsync(ctx->d_flags.ptr, 0, static_cast<size_t>(used_cells) * sizeof(U32)), "memset flags");
            hip_check(hipMemsetAsync(ctx->d_own_site.ptr, 0, static_cast<size_t>(used_sites) * sizeof(U32)), "memset own_site");
            if (use_gamer) {
                search_gamer_kernel<<<csize, 256>>>(
                    ctx->board, ctx->d_jobs.ptr, ctx->d_sources.ptr, ctx->d_goals.ptr, ctx->d_terms.ptr,
                    ctx->d_own_exact.ptr, ctx->d_own_margin.ptr, ctx->d_own_vias.ptr, ctx->d_corr_bits.ptr,
                    ctx->d_dist.ptr, ctx->d_frozen.ptr, ctx->d_flags.ptr, ctx->d_own_site.ptr,
                    ctx->d_q0.ptr, ctx->d_q1.ptr,
                    ctx->d_res.ptr, ctx->d_paths.ptr, req->path_cap, round_cap);
            } else {
                hip_check(hipMemsetAsync(ctx->d_dist.ptr, 0xFF, static_cast<size_t>(used_cells) * sizeof(U64)), "memset dist");
                search_wide_batch_kernel<<<csize, 256>>>(
                    ctx->board, ctx->d_jobs.ptr, ctx->d_sources.ptr, ctx->d_goals.ptr, ctx->d_terms.ptr,
                    ctx->d_own_exact.ptr, ctx->d_own_margin.ptr, ctx->d_own_vias.ptr, ctx->d_corr_bits.ptr,
                    ctx->d_dist.ptr, ctx->d_frozen.ptr, ctx->d_flags.ptr, ctx->d_own_site.ptr,
                    ctx->d_q0.ptr, ctx->d_q1.ptr, ctx->d_near.ptr, ctx->d_far.ptr, ctx->d_act.ptr,
                    ctx->d_res.ptr, ctx->d_paths.ptr, req->path_cap, band_w, round_cap, exp_cap);
            }
            hip_check(hipGetLastError(), "search_wide_batch_kernel launch");
            hip_check(hipDeviceSynchronize(), "search_wide_batch_kernel sync");
            const double kms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tk0).count();
            ctx->stats.kernel_ms += kms;

            const auto tr0 = std::chrono::steady_clock::now();
            hip_check(hipMemcpy(res_out + start_idx, ctx->d_res.ptr, csize * sizeof(HrGpuJobRes), hipMemcpyDeviceToHost),
                      "readback res");
            hip_check(hipMemcpy(paths_out + static_cast<size_t>(start_idx) * req->path_cap, ctx->d_paths.ptr,
                                static_cast<size_t>(csize) * req->path_cap * sizeof(int32_t), hipMemcpyDeviceToHost),
                      "readback paths");
            ctx->stats.readback_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tr0).count();
            if (std::getenv("HR_GPU_TRACE") && kms >= 20.0) {
                U32 max_r = 0, max_e = 0, cap_hits = 0;
                uint64_t sum_e = 0;
                std::vector<U32> rs;
                rs.reserve(csize);
                for (uint32_t k = 0; k < csize; ++k) {
                    const auto& rr = res_out[start_idx + k];
                    rs.push_back(rr.rounds);
                    if (rr.rounds > max_r) max_r = rr.rounds;
                    if (rr.expanded_cells > max_e) max_e = rr.expanded_cells;
                    if (rr.rounds >= round_cap || (exp_cap > 0u && rr.expanded_cells >= exp_cap)) ++cap_hits;
                    sum_e += rr.expanded_cells;
                }
                std::sort(rs.begin(), rs.end());
                const U32 med_r = rs[rs.size() / 2];
                std::fprintf(stderr, "[gpu_trace] b=%llu csize=%u cells=%.2fM ms=%.1f medR=%u maxR=%u capHits=%u sumExp=%.2fM maxExp=%u\n",
                             static_cast<unsigned long long>(ctx->stats.batches), csize, used_cells / 1e6, kms,
                             med_r, max_r, cap_hits, sum_e / 1e6, max_e);
            }
            ctx->stats.batches++;
            ctx->stats.jobs_total += csize;
            for (uint32_t k = 0; k < csize; ++k) {
                if (res_out[start_idx + k].path_len > 0 && res_out[start_idx + k].path_len <= req->path_cap) {
                    ctx->stats.jobs_found++;
                }
            }
        }
        return 0;
    } catch (const std::exception& e) {
        set_err(err_out, err_cap, e.what());
        return -1;
    }
}

HR_GPU_API void hr_gpu_wb_stats(const HrGpuWbCtx* ctx, HrGpuStats* out) {
    if (ctx && out) *out = ctx->stats;
}

HR_GPU_API void hr_gpu_wb_destroy(HrGpuWbCtx* ctx) { delete ctx; }

}  // extern "C"
