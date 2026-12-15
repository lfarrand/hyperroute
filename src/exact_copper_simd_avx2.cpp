// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
//
// Step MC6(a) (plan item 78): 8-wide AVX2 exact-copper SoA clearance kernels (x86-64 only).
// Compiled in its own translation unit with -mavx2 (Clang/GCC) or /arch:AVX2 (MSVC) so zero
// AVX2 instructions are emitted into non-dispatched code. Uses 100% pure integer math.
#include "exact_copper_simd.hpp"

#if defined(KR_EXACT_SIMD_X86_64) && (defined(__x86_64__) || defined(_M_X64))

#include <immintrin.h>

namespace kr::grid_router::exact_simd {

namespace {

inline uint32_t movemask_epi32(__m256i v) noexcept {
    return static_cast<uint32_t>(_mm256_movemask_ps(_mm256_castsi256_ps(v)));
}

inline __m256i load_i8x8_as_i32(const int8_t* ptr) noexcept {
    return _mm256_cvtepi8_epi32(_mm_loadl_epi64(reinterpret_cast<const __m128i*>(ptr)));
}

inline __m256i unit_pt_seg_d2_twice_avx2(__m256i rx, __m256i ry, __m256i dx, __m256i dy, __m256i v_zero,
                                         __m256i v_one) noexcept {
    const __m256i r2 = _mm256_add_epi32(_mm256_mullo_epi32(rx, rx), _mm256_mullo_epi32(ry, ry));
    const __m256i len2 = _mm256_add_epi32(_mm256_mullo_epi32(dx, dx), _mm256_mullo_epi32(dy, dy));
    const __m256i dot = _mm256_add_epi32(_mm256_mullo_epi32(rx, dx), _mm256_mullo_epi32(ry, dy));
    const __m256i num = _mm256_sub_epi32(v_zero, dot);
    const __m256i d2_base = _mm256_slli_epi32(r2, 1);
    const __m256i end_r2 = _mm256_add_epi32(_mm256_sub_epi32(r2, _mm256_slli_epi32(num, 1)), len2);
    const __m256i d2_end = _mm256_slli_epi32(end_r2, 1);
    const __m256i d2_mid = _mm256_sub_epi32(d2_base, v_one);
    const __m256i m_pos = _mm256_and_si256(_mm256_cmpgt_epi32(len2, v_zero), _mm256_cmpgt_epi32(num, v_zero));
    const __m256i m_lt = _mm256_cmpgt_epi32(len2, num);
    const __m256i d2_pos = _mm256_blendv_epi8(d2_end, d2_mid, m_lt);
    return _mm256_blendv_epi8(d2_base, d2_pos, m_pos);
}

inline __m256i unit_seg_seg_d2_twice_avx2(__m256i sdx, __m256i sdy, __m256i ax, __m256i ay, __m256i dx, __m256i dy,
                                          __m256i v_zero, __m256i v_one) noexcept {
    __m256i d2 = unit_pt_seg_d2_twice_avx2(ax, ay, dx, dy, v_zero, v_one);
    d2 = _mm256_min_epi32(d2, unit_pt_seg_d2_twice_avx2(_mm256_sub_epi32(ax, sdx), _mm256_sub_epi32(ay, sdy), dx, dy,
                                                        v_zero, v_one));
    const __m256i neg_ax = _mm256_sub_epi32(v_zero, ax);
    const __m256i neg_ay = _mm256_sub_epi32(v_zero, ay);
    d2 = _mm256_min_epi32(d2, unit_pt_seg_d2_twice_avx2(neg_ax, neg_ay, sdx, sdy, v_zero, v_one));
    d2 = _mm256_min_epi32(d2, unit_pt_seg_d2_twice_avx2(_mm256_sub_epi32(neg_ax, dx), _mm256_sub_epi32(neg_ay, dy),
                                                        sdx, sdy, v_zero, v_one));
    return d2;
}

inline bool scan_def_vertex_one(const ExactDefBucket& b, std::size_t bi, const DefVertexQuery& q,
                                DefFallbackFn fallback, void* cb_ctx) {
    const uint32_t n = b.size();
    if (n == 0) return false;
    const int32_t* nets = b.net_data();
    const int32_t* xs = b.x_data();
    const int32_t* ys = b.y_data();
    const int8_t* dxs = b.dx_data();
    const int8_t* dys = b.dy_data();

    const __m256i v_net = _mm256_set1_epi32(q.match_net);
    const __m256i v_xlo = _mm256_set1_epi32(q.xlo);
    const __m256i v_xhi = _mm256_set1_epi32(q.xhi);
    const __m256i v_ylo = _mm256_set1_epi32(q.ylo);
    const __m256i v_yhi = _mm256_set1_epi32(q.yhi);
    const int32_t* ov_slot = q.single_other ? nullptr : q.ov_slot;

    for (uint32_t base = 0; base < n; base += 8u) {
        const uint32_t rem = n - base;
        const uint32_t active = rem >= 8u ? 0xFFu : ((1u << rem) - 1u);

        const __m256i vn = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(nets + base));
        const __m256i vx = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(xs + base));
        const __m256i vy = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(ys + base));
        const __m256i eq = _mm256_cmpeq_epi32(vn, v_net);
        const __m256i out_xy = _mm256_or_si256(
            _mm256_or_si256(_mm256_cmpgt_epi32(v_xlo, vx), _mm256_cmpgt_epi32(vx, v_xhi)),
            _mm256_or_si256(_mm256_cmpgt_epi32(v_ylo, vy), _mm256_cmpgt_epi32(vy, v_yhi)));
        const __m256i keep = q.single_other ? _mm256_andnot_si256(out_xy, eq)
                                            : _mm256_andnot_si256(_mm256_or_si256(eq, out_xy), _mm256_set1_epi32(-1));
        uint32_t mask = movemask_epi32(keep) & active;
        if (!mask) continue;

        const __m256i v_zero = _mm256_setzero_si256();
        const __m256i ax = _mm256_sub_epi32(vx, _mm256_set1_epi32(q.x));
        const __m256i ay = _mm256_sub_epi32(vy, _mm256_set1_epi32(q.y));
        const __m256i dx = load_i8x8_as_i32(dxs + base);
        const __m256i dy = load_i8x8_as_i32(dys + base);
        const __m256i ax2 = _mm256_add_epi32(ax, dx);
        const __m256i ay2 = _mm256_add_epi32(ay, dy);
        const __m256i ix0 = _mm256_min_epi32(ax, ax2);
        const __m256i ix1 = _mm256_max_epi32(ax, ax2);
        const __m256i iy0 = _mm256_min_epi32(ay, ay2);
        const __m256i iy1 = _mm256_max_epi32(ay, ay2);
        const __m256i gx = _mm256_max_epi32(v_zero, _mm256_max_epi32(ix0, _mm256_sub_epi32(v_zero, ix1)));
        const __m256i gy = _mm256_max_epi32(v_zero, _mm256_max_epi32(iy0, _mm256_sub_epi32(v_zero, iy1)));
        const __m256i box_d2 = _mm256_add_epi32(_mm256_mullo_epi32(gx, gx), _mm256_mullo_epi32(gy, gy));
        mask &= ~movemask_epi32(_mm256_cmpgt_epi32(box_d2, _mm256_set1_epi32(q.hi_box_d2_32)));
        if (!mask) continue;

        if (ov_slot) {
            while (mask) {
                const uint32_t lane = static_cast<uint32_t>(std::countr_zero(mask));
                mask &= mask - 1u;
                const uint32_t idx = base + lane;
                if (ov_slot[static_cast<std::size_t>(nets[idx])] >= 0) continue;
                const int64_t sax = static_cast<int64_t>(xs[idx]) - q.x;
                const int64_t say = static_cast<int64_t>(ys[idx]) - q.y;
                if (sax * sax + say * say < q.lo_pt_d2) return true;
                const int64_t d2t = unit_pt_seg_d2_twice(sax, say, dxs[idx], dys[idx]);
                if (d2t > q.hi_d2_twice) continue;
                if (d2t < q.lo_d2_twice) return true;
                if (fallback(cb_ctx, bi, idx)) return true;
            }
            continue;
        }

        const __m256i pt_d2 = _mm256_add_epi32(_mm256_mullo_epi32(ax, ax), _mm256_mullo_epi32(ay, ay));
        if (mask & movemask_epi32(_mm256_cmpgt_epi32(_mm256_set1_epi32(q.lo_pt_d2_32), pt_d2))) return true;

        const __m256i d2t = unit_pt_seg_d2_twice_avx2(ax, ay, dx, dy, v_zero, _mm256_set1_epi32(1));
        if (mask & movemask_epi32(_mm256_cmpgt_epi32(_mm256_set1_epi32(q.lo_d2_twice_32), d2t))) return true;
        mask &= ~movemask_epi32(_mm256_cmpgt_epi32(d2t, _mm256_set1_epi32(q.hi_d2_twice_32)));
        while (mask) {
            const uint32_t lane = static_cast<uint32_t>(std::countr_zero(mask));
            mask &= mask - 1u;
            if (fallback(cb_ctx, bi, base + lane)) return true;
        }
    }
    return false;
}

inline bool scan_def_segment_one(const ExactDefBucket& b, std::size_t bi, const DefSegmentQuery& q,
                                 DefFallbackFn fallback, void* cb_ctx) {
    const uint32_t n = b.size();
    if (n == 0) return false;
    const int32_t* nets = b.net_data();
    const int32_t* xs = b.x_data();
    const int32_t* ys = b.y_data();
    const int8_t* dxs = b.dx_data();
    const int8_t* dys = b.dy_data();

    const __m256i v_net = _mm256_set1_epi32(q.match_net);
    const __m256i v_xlo = _mm256_set1_epi32(q.xlo);
    const __m256i v_xhi = _mm256_set1_epi32(q.xhi);
    const __m256i v_ylo = _mm256_set1_epi32(q.ylo);
    const __m256i v_yhi = _mm256_set1_epi32(q.yhi);
    const int32_t* ov_slot = q.single_other ? nullptr : q.ov_slot;

    for (uint32_t base = 0; base < n; base += 8u) {
        const uint32_t rem = n - base;
        const uint32_t active = rem >= 8u ? 0xFFu : ((1u << rem) - 1u);

        const __m256i vn = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(nets + base));
        const __m256i vx = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(xs + base));
        const __m256i vy = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(ys + base));
        const __m256i eq = _mm256_cmpeq_epi32(vn, v_net);
        const __m256i out_xy = _mm256_or_si256(
            _mm256_or_si256(_mm256_cmpgt_epi32(v_xlo, vx), _mm256_cmpgt_epi32(vx, v_xhi)),
            _mm256_or_si256(_mm256_cmpgt_epi32(v_ylo, vy), _mm256_cmpgt_epi32(vy, v_yhi)));
        const __m256i keep = q.single_other ? _mm256_andnot_si256(out_xy, eq)
                                            : _mm256_andnot_si256(_mm256_or_si256(eq, out_xy), _mm256_set1_epi32(-1));
        uint32_t mask = movemask_epi32(keep) & active;
        if (!mask) continue;

        const __m256i v_zero = _mm256_setzero_si256();
        const __m256i ax = _mm256_sub_epi32(vx, _mm256_set1_epi32(q.x0));
        const __m256i ay = _mm256_sub_epi32(vy, _mm256_set1_epi32(q.y0));
        const __m256i dx = load_i8x8_as_i32(dxs + base);
        const __m256i dy = load_i8x8_as_i32(dys + base);
        const __m256i ax2 = _mm256_add_epi32(ax, dx);
        const __m256i ay2 = _mm256_add_epi32(ay, dy);
        const __m256i ix0 = _mm256_min_epi32(ax, ax2);
        const __m256i ix1 = _mm256_max_epi32(ax, ax2);
        const __m256i iy0 = _mm256_min_epi32(ay, ay2);
        const __m256i iy1 = _mm256_max_epi32(ay, ay2);
        const __m256i gx = _mm256_max_epi32(
            v_zero,
            _mm256_max_epi32(_mm256_sub_epi32(ix0, _mm256_set1_epi32(q.qx1)), _mm256_sub_epi32(_mm256_set1_epi32(q.qx0), ix1)));
        const __m256i gy = _mm256_max_epi32(
            v_zero,
            _mm256_max_epi32(_mm256_sub_epi32(iy0, _mm256_set1_epi32(q.qy1)), _mm256_sub_epi32(_mm256_set1_epi32(q.qy0), iy1)));
        const __m256i box_d2 = _mm256_add_epi32(_mm256_mullo_epi32(gx, gx), _mm256_mullo_epi32(gy, gy));
        mask &= ~movemask_epi32(_mm256_cmpgt_epi32(box_d2, _mm256_set1_epi32(q.hi_box_d2_32)));
        if (!mask) continue;

        if (ov_slot) {
            alignas(32) int32_t b_arr[8];
            _mm256_store_si256(reinterpret_cast<__m256i*>(b_arr), box_d2);
            while (mask) {
                const uint32_t lane = static_cast<uint32_t>(std::countr_zero(mask));
                mask &= mask - 1u;
                const uint32_t idx = base + lane;
                if (ov_slot[static_cast<std::size_t>(nets[idx])] >= 0) continue;
                const int64_t sax = static_cast<int64_t>(xs[idx]) - q.x0;
                const int64_t say = static_cast<int64_t>(ys[idx]) - q.y0;
                if (sax * sax + say * say < q.lo_pt_d2) return true;
                if (b_arr[lane] > 0) {
                    const int64_t d2t = unit_seg_seg_d2_twice(q.sdx, q.sdy, sax, say, dxs[idx], dys[idx]);
                    if (d2t > q.hi_d2_twice) continue;
                    if (d2t < q.lo_d2_twice) return true;
                }
                if (fallback(cb_ctx, bi, idx)) return true;
            }
            continue;
        }

        const __m256i pt_d2 = _mm256_add_epi32(_mm256_mullo_epi32(ax, ax), _mm256_mullo_epi32(ay, ay));
        if (mask & movemask_epi32(_mm256_cmpgt_epi32(_mm256_set1_epi32(q.lo_pt_d2_32), pt_d2))) return true;

        const uint32_t m_disjoint = mask & movemask_epi32(_mm256_cmpgt_epi32(box_d2, v_zero));
        uint32_t m_fb = mask & ~m_disjoint;
        if (m_disjoint) {
            const __m256i d2t = unit_seg_seg_d2_twice_avx2(_mm256_set1_epi32(q.sdx), _mm256_set1_epi32(q.sdy), ax, ay,
                                                           dx, dy, v_zero, _mm256_set1_epi32(1));
            if (m_disjoint & movemask_epi32(_mm256_cmpgt_epi32(_mm256_set1_epi32(q.lo_d2_twice_32), d2t))) return true;
            m_fb |= m_disjoint & ~movemask_epi32(_mm256_cmpgt_epi32(d2t, _mm256_set1_epi32(q.hi_d2_twice_32)));
        }
        while (m_fb) {
            const uint32_t lane = static_cast<uint32_t>(std::countr_zero(m_fb));
            m_fb &= m_fb - 1u;
            if (fallback(cb_ctx, bi, base + lane)) return true;
        }
    }
    return false;
}

inline bool scan_wide_one(const ExactWideBucket& b, std::size_t bi, const TrackBoxQuery& q, BoxHitFn on_hit,
                          void* cb_ctx) {
    const uint32_t n = b.size();
    if (n == 0) return false;
    const int32_t* nets = b.net_data();
    const int32_t* xs = b.x_data();
    const int32_t* ys = b.y_data();
    const int8_t* dxs = b.dx_data();
    const int8_t* dys = b.dy_data();

    const __m256i v_net = _mm256_set1_epi32(q.match_net);
    const __m256i v_xlo = _mm256_set1_epi32(q.xlo);
    const __m256i v_xhi = _mm256_set1_epi32(q.xhi);
    const __m256i v_ylo = _mm256_set1_epi32(q.ylo);
    const __m256i v_yhi = _mm256_set1_epi32(q.yhi);
    const int32_t* ov_slot = q.single_other ? nullptr : q.ov_slot;

    for (uint32_t base = 0; base < n; base += 8u) {
        const uint32_t rem = n - base;
        const uint32_t active = rem >= 8u ? 0xFFu : ((1u << rem) - 1u);

        const __m256i vn = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(nets + base));
        const __m256i vx = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(xs + base));
        const __m256i vy = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(ys + base));
        const __m256i eq = _mm256_cmpeq_epi32(vn, v_net);
        const __m256i out_xy = _mm256_or_si256(
            _mm256_or_si256(_mm256_cmpgt_epi32(v_xlo, vx), _mm256_cmpgt_epi32(vx, v_xhi)),
            _mm256_or_si256(_mm256_cmpgt_epi32(v_ylo, vy), _mm256_cmpgt_epi32(vy, v_yhi)));
        const __m256i keep = q.single_other ? _mm256_andnot_si256(out_xy, eq)
                                            : _mm256_andnot_si256(_mm256_or_si256(eq, out_xy), _mm256_set1_epi32(-1));
        uint32_t mask = movemask_epi32(keep) & active;
        if (!mask) continue;

        const __m256i v_zero = _mm256_setzero_si256();
        const __m256i ax = _mm256_sub_epi32(vx, _mm256_set1_epi32(q.x0));
        const __m256i ay = _mm256_sub_epi32(vy, _mm256_set1_epi32(q.y0));
        const __m256i dx = load_i8x8_as_i32(dxs + base);
        const __m256i dy = load_i8x8_as_i32(dys + base);
        const __m256i ax2 = _mm256_add_epi32(ax, dx);
        const __m256i ay2 = _mm256_add_epi32(ay, dy);
        const __m256i ix0 = _mm256_min_epi32(ax, ax2);
        const __m256i ix1 = _mm256_max_epi32(ax, ax2);
        const __m256i iy0 = _mm256_min_epi32(ay, ay2);
        const __m256i iy1 = _mm256_max_epi32(ay, ay2);
        const __m256i gx = _mm256_max_epi32(
            v_zero,
            _mm256_max_epi32(_mm256_sub_epi32(ix0, _mm256_set1_epi32(q.qx1)), _mm256_sub_epi32(_mm256_set1_epi32(q.qx0), ix1)));
        const __m256i gy = _mm256_max_epi32(
            v_zero,
            _mm256_max_epi32(_mm256_sub_epi32(iy0, _mm256_set1_epi32(q.qy1)), _mm256_sub_epi32(_mm256_set1_epi32(q.qy0), iy1)));
        const __m256i box_d2 = _mm256_add_epi32(_mm256_mullo_epi32(gx, gx), _mm256_mullo_epi32(gy, gy));
        mask &= ~movemask_epi32(_mm256_cmpgt_epi32(box_d2, _mm256_set1_epi32(q.hi_box_d2_32)));
        if (!mask) continue;

        alignas(32) int32_t d2_arr[8];
        _mm256_store_si256(reinterpret_cast<__m256i*>(d2_arr), box_d2);
        while (mask) {
            const uint32_t lane = static_cast<uint32_t>(std::countr_zero(mask));
            mask &= mask - 1u;
            const uint32_t idx = base + lane;
            if (ov_slot && ov_slot[static_cast<std::size_t>(nets[idx])] >= 0) continue;
            if (on_hit(cb_ctx, bi, idx, static_cast<int64_t>(d2_arr[lane]))) return true;
        }
    }
    return false;
}

inline bool scan_via_one(const ExactViaBucket& b, std::size_t bi, const ViaBoxQuery& q, BoxHitFn on_hit,
                         void* cb_ctx) {
    const uint32_t n = b.size();
    if (n == 0) return false;
    const int32_t* nets = b.net_data();
    const int32_t* xs = b.x_data();
    const int32_t* ys = b.y_data();
    const int32_t* ov_slot = q.single_other ? nullptr : q.ov_slot;
    if (n <= 2u || b.capacity() < 8u) {
        for (uint32_t i = 0; i < n; ++i) {
            const int32_t inet = nets[i];
            if (q.single_other ? (inet != q.match_net)
                               : (inet == q.match_net || (ov_slot && ov_slot[static_cast<std::size_t>(inet)] >= 0)))
                continue;
            const int64_t ax = static_cast<int64_t>(xs[i]) - q.x0;
            const int64_t ay = static_cast<int64_t>(ys[i]) - q.y0;
            const int64_t gx = ax > q.qx1 ? (ax - q.qx1) : (q.qx0 > ax ? (q.qx0 - ax) : 0);
            const int64_t gy = ay > q.qy1 ? (ay - q.qy1) : (q.qy0 > ay ? (q.qy0 - ay) : 0);
            const int64_t d2 = gx * gx + gy * gy;
            if (d2 > q.hi_box_d2) continue;
            if (on_hit(cb_ctx, bi, i, d2)) return true;
        }
        return false;
    }

    const __m256i v_net = _mm256_set1_epi32(q.match_net);
    const __m256i v_xlo = _mm256_set1_epi32(q.xlo);
    const __m256i v_xhi = _mm256_set1_epi32(q.xhi);
    const __m256i v_ylo = _mm256_set1_epi32(q.ylo);
    const __m256i v_yhi = _mm256_set1_epi32(q.yhi);

    for (uint32_t base = 0; base < n; base += 8u) {
        const uint32_t rem = n - base;
        const uint32_t active = rem >= 8u ? 0xFFu : ((1u << rem) - 1u);

        const __m256i vn = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(nets + base));
        const __m256i vx = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(xs + base));
        const __m256i vy = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(ys + base));
        const __m256i eq = _mm256_cmpeq_epi32(vn, v_net);
        const __m256i out_xy = _mm256_or_si256(
            _mm256_or_si256(_mm256_cmpgt_epi32(v_xlo, vx), _mm256_cmpgt_epi32(vx, v_xhi)),
            _mm256_or_si256(_mm256_cmpgt_epi32(v_ylo, vy), _mm256_cmpgt_epi32(vy, v_yhi)));
        const __m256i keep = q.single_other ? _mm256_andnot_si256(out_xy, eq)
                                            : _mm256_andnot_si256(_mm256_or_si256(eq, out_xy), _mm256_set1_epi32(-1));
        uint32_t mask = movemask_epi32(keep) & active;
        if (!mask) continue;

        const __m256i v_zero = _mm256_setzero_si256();
        const __m256i ax = _mm256_sub_epi32(vx, _mm256_set1_epi32(q.x0));
        const __m256i ay = _mm256_sub_epi32(vy, _mm256_set1_epi32(q.y0));
        const __m256i gx = _mm256_max_epi32(
            v_zero,
            _mm256_max_epi32(_mm256_sub_epi32(ax, _mm256_set1_epi32(q.qx1)), _mm256_sub_epi32(_mm256_set1_epi32(q.qx0), ax)));
        const __m256i gy = _mm256_max_epi32(
            v_zero,
            _mm256_max_epi32(_mm256_sub_epi32(ay, _mm256_set1_epi32(q.qy1)), _mm256_sub_epi32(_mm256_set1_epi32(q.qy0), ay)));
        const __m256i d2 = _mm256_add_epi32(_mm256_mullo_epi32(gx, gx), _mm256_mullo_epi32(gy, gy));
        mask &= ~movemask_epi32(_mm256_cmpgt_epi32(d2, _mm256_set1_epi32(q.hi_box_d2_32)));
        if (!mask) continue;

        alignas(32) int32_t d2_arr[8];
        _mm256_store_si256(reinterpret_cast<__m256i*>(d2_arr), d2);
        while (mask) {
            const uint32_t lane = static_cast<uint32_t>(std::countr_zero(mask));
            mask &= mask - 1u;
            const uint32_t idx = base + lane;
            if (ov_slot && ov_slot[static_cast<std::size_t>(nets[idx])] >= 0) continue;
            if (on_hit(cb_ctx, bi, idx, static_cast<int64_t>(d2_arr[lane]))) return true;
        }
    }
    return false;
}

bool avx2_scan_def_vertex_grid(const uint64_t* bits, int bx0, int bx1, int by0, int by1, int exact_bw, int exact_bx,
                               const ExactDefBucket* buckets, const DefVertexQuery& q, DefFallbackFn fallback,
                               void* cb_ctx) {
    if (!q.fast32)
        return exact_copper_ops_scalar().scan_def_vertex_grid(bits, bx0, bx1, by0, by1, exact_bw, exact_bx, buckets, q,
                                                              fallback, cb_ctx);
    return for_each_2d_bucket(bits, bx0, bx1, by0, by1, exact_bw, exact_bx,
                              [&](std::size_t bi) { return scan_def_vertex_one(buckets[bi], bi, q, fallback, cb_ctx); });
}

bool avx2_scan_def_segment_grid(const uint64_t* bits, int bx0, int bx1, int by0, int by1, int exact_bw, int exact_bx,
                                const ExactDefBucket* buckets, const DefSegmentQuery& q, DefFallbackFn fallback,
                                void* cb_ctx) {
    if (!q.fast32)
        return exact_copper_ops_scalar().scan_def_segment_grid(bits, bx0, bx1, by0, by1, exact_bw, exact_bx, buckets, q,
                                                               fallback, cb_ctx);
    return for_each_2d_bucket(bits, bx0, bx1, by0, by1, exact_bw, exact_bx, [&](std::size_t bi) {
        return scan_def_segment_one(buckets[bi], bi, q, fallback, cb_ctx);
    });
}

bool avx2_scan_wide_grid(const uint64_t* bits, int bx0, int bx1, int by0, int by1, int exact_bw, int exact_bx,
                         const ExactWideBucket* buckets, const TrackBoxQuery& q, BoxHitFn on_hit, void* cb_ctx) {
    if (!q.fast32)
        return exact_copper_ops_scalar().scan_wide_grid(bits, bx0, bx1, by0, by1, exact_bw, exact_bx, buckets, q,
                                                        on_hit, cb_ctx);
    return for_each_2d_bucket(bits, bx0, bx1, by0, by1, exact_bw, exact_bx,
                              [&](std::size_t bi) { return scan_wide_one(buckets[bi], bi, q, on_hit, cb_ctx); });
}

bool avx2_scan_via_grid(const uint64_t* bits, int bx0, int bx1, int by0, int by1, int exact_bw, int exact_bx,
                        const ExactViaBucket* buckets, const ViaBoxQuery& q, BoxHitFn on_hit, void* cb_ctx) {
    if (!q.fast32)
        return exact_copper_ops_scalar().scan_via_grid(bits, bx0, bx1, by0, by1, exact_bw, exact_bx, buckets, q, on_hit,
                                                       cb_ctx);
    return for_each_2d_bucket(bits, bx0, bx1, by0, by1, exact_bw, exact_bx,
                              [&](std::size_t bi) { return scan_via_one(buckets[bi], bi, q, on_hit, cb_ctx); });
}

bool avx2_scan_def_vertex_bucket(const ExactDefBucket& b, const DefVertexQuery& q, DefFallbackFn fallback,
                                 void* cb_ctx) {
    if (!q.fast32) return exact_copper_ops_scalar().scan_def_vertex_bucket(b, q, fallback, cb_ctx);
    return scan_def_vertex_one(b, 0, q, fallback, cb_ctx);
}

bool avx2_scan_def_segment_bucket(const ExactDefBucket& b, const DefSegmentQuery& q, DefFallbackFn fallback,
                                  void* cb_ctx) {
    if (!q.fast32) return exact_copper_ops_scalar().scan_def_segment_bucket(b, q, fallback, cb_ctx);
    return scan_def_segment_one(b, 0, q, fallback, cb_ctx);
}

bool avx2_scan_wide_bucket(const ExactWideBucket& b, const TrackBoxQuery& q, BoxHitFn on_hit, void* cb_ctx) {
    if (!q.fast32) return exact_copper_ops_scalar().scan_wide_bucket(b, q, on_hit, cb_ctx);
    return scan_wide_one(b, 0, q, on_hit, cb_ctx);
}

bool avx2_scan_via_bucket(const ExactViaBucket& b, const ViaBoxQuery& q, BoxHitFn on_hit, void* cb_ctx) {
    if (!q.fast32) return exact_copper_ops_scalar().scan_via_bucket(b, q, on_hit, cb_ctx);
    return scan_via_one(b, 0, q, on_hit, cb_ctx);
}

const ExactCopperOps kAvx2Ops = {
    SimdLevel::Avx2,
    &avx2_scan_def_vertex_grid,
    &avx2_scan_def_segment_grid,
    &avx2_scan_wide_grid,
    &avx2_scan_via_grid,
    &avx2_scan_def_vertex_bucket,
    &avx2_scan_def_segment_bucket,
    &avx2_scan_wide_bucket,
    &avx2_scan_via_bucket,
};

}  // namespace

const ExactCopperOps& exact_copper_ops_avx2() noexcept { return kAvx2Ops; }

}  // namespace kr::grid_router::exact_simd

#endif  // KR_EXACT_SIMD_X86_64
