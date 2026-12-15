// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
//
// Step MC6(a) (plan item 78): Zen 5 adaptive 8-wide AVX-512VL / 16-wide AVX-512F+DQ+VL
// exact-copper SoA clearance kernels (x86-64 only).
// Compiled in its own translation unit with -mavx2 -mavx512f -mavx512dq -mavx512vl (Clang/GCC)
// or /arch:AVX512 (MSVC) so zero AVX-512 instructions leak into non-dispatched code.
// Uses 100% pure integer math with opmask k-register predication and keeps the hot Chebyshev
// filter inside Windows-x64 volatile registers (ZMM0-ZMM5) to avoid callee-saved XMM spills.
#include "exact_copper_simd.hpp"

#if defined(KR_EXACT_SIMD_X86_64) && (defined(__x86_64__) || defined(_M_X64))

#include <immintrin.h>

namespace kr::grid_router::exact_simd {

namespace {

struct Traits256 {
    using Vec = __m256i;
    using Mask = __mmask8;
    static constexpr uint32_t kWidth = 8u;
    static constexpr Mask kFullMask = 0xFFu;

    static inline Vec set1(int32_t v) noexcept { return _mm256_set1_epi32(v); }
    static inline Vec zero() noexcept { return _mm256_setzero_si256(); }
    static inline Vec load_u(const int32_t* p) noexcept { return _mm256_loadu_si256(reinterpret_cast<const __m256i*>(p)); }
    static inline Vec load_i8(const int8_t* p) noexcept {
        return _mm256_cvtepi8_epi32(_mm_loadl_epi64(reinterpret_cast<const __m128i*>(p)));
    }
    static inline void store(int32_t* dst, Vec v) noexcept { _mm256_store_si256(reinterpret_cast<__m256i*>(dst), v); }
    static inline Mask cmp_eq(Mask m, Vec a, Vec b) noexcept { return _mm256_mask_cmpeq_epi32_mask(m, a, b); }
    static inline Mask cmp_neq(Mask m, Vec a, Vec b) noexcept { return _mm256_mask_cmpneq_epi32_mask(m, a, b); }
    static inline Mask cmp_ge(Mask m, Vec a, Vec b) noexcept { return _mm256_mask_cmpge_epi32_mask(m, a, b); }
    static inline Mask cmp_le(Mask m, Vec a, Vec b) noexcept { return _mm256_mask_cmple_epi32_mask(m, a, b); }
    static inline Mask cmp_lt(Mask m, Vec a, Vec b) noexcept { return _mm256_mask_cmplt_epi32_mask(m, a, b); }
    static inline Mask cmp_gt(Mask m, Vec a, Vec b) noexcept { return _mm256_mask_cmpgt_epi32_mask(m, a, b); }
    static inline Vec add(Vec a, Vec b) noexcept { return _mm256_add_epi32(a, b); }
    static inline Vec sub(Vec a, Vec b) noexcept { return _mm256_sub_epi32(a, b); }
    static inline Vec mullo(Vec a, Vec b) noexcept { return _mm256_mullo_epi32(a, b); }
    static inline Vec vmin(Vec a, Vec b) noexcept { return _mm256_min_epi32(a, b); }
    static inline Vec vmax(Vec a, Vec b) noexcept { return _mm256_max_epi32(a, b); }
    static inline Vec slli1(Vec a) noexcept { return _mm256_slli_epi32(a, 1); }
    static inline Vec mask_mov(Vec src, Mask m, Vec a) noexcept { return _mm256_mask_mov_epi32(src, m, a); }
};

struct Traits512 {
    using Vec = __m512i;
    using Mask = __mmask16;
    static constexpr uint32_t kWidth = 16u;
    static constexpr Mask kFullMask = 0xFFFFu;

    static inline Vec set1(int32_t v) noexcept { return _mm512_set1_epi32(v); }
    static inline Vec zero() noexcept { return _mm512_setzero_si512(); }
    static inline Vec load_u(const int32_t* p) noexcept { return _mm512_loadu_si512(reinterpret_cast<const __m512i*>(p)); }
    static inline Vec load_i8(const int8_t* p) noexcept {
        return _mm512_cvtepi8_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(p)));
    }
    static inline void store(int32_t* dst, Vec v) noexcept { _mm512_store_si512(reinterpret_cast<__m512i*>(dst), v); }
    static inline Mask cmp_eq(Mask m, Vec a, Vec b) noexcept { return _mm512_mask_cmpeq_epi32_mask(m, a, b); }
    static inline Mask cmp_neq(Mask m, Vec a, Vec b) noexcept { return _mm512_mask_cmpneq_epi32_mask(m, a, b); }
    static inline Mask cmp_ge(Mask m, Vec a, Vec b) noexcept { return _mm512_mask_cmpge_epi32_mask(m, a, b); }
    static inline Mask cmp_le(Mask m, Vec a, Vec b) noexcept { return _mm512_mask_cmple_epi32_mask(m, a, b); }
    static inline Mask cmp_lt(Mask m, Vec a, Vec b) noexcept { return _mm512_mask_cmplt_epi32_mask(m, a, b); }
    static inline Mask cmp_gt(Mask m, Vec a, Vec b) noexcept { return _mm512_mask_cmpgt_epi32_mask(m, a, b); }
    static inline Vec add(Vec a, Vec b) noexcept { return _mm512_add_epi32(a, b); }
    static inline Vec sub(Vec a, Vec b) noexcept { return _mm512_sub_epi32(a, b); }
    static inline Vec mullo(Vec a, Vec b) noexcept { return _mm512_mullo_epi32(a, b); }
    static inline Vec vmin(Vec a, Vec b) noexcept { return _mm512_min_epi32(a, b); }
    static inline Vec vmax(Vec a, Vec b) noexcept { return _mm512_max_epi32(a, b); }
    static inline Vec slli1(Vec a) noexcept { return _mm512_slli_epi32(a, 1); }
    static inline Vec mask_mov(Vec src, Mask m, Vec a) noexcept { return _mm512_mask_mov_epi32(src, m, a); }
};

template <class T>
inline typename T::Vec unit_pt_seg_d2_twice_v(typename T::Vec rx, typename T::Vec ry, typename T::Vec dx,
                                              typename T::Vec dy, typename T::Vec v_zero,
                                              typename T::Vec v_one) noexcept {
    using Vec = typename T::Vec;
    using Mask = typename T::Mask;
    const Vec r2 = T::add(T::mullo(rx, rx), T::mullo(ry, ry));
    const Vec len2 = T::add(T::mullo(dx, dx), T::mullo(dy, dy));
    const Vec dot = T::add(T::mullo(rx, dx), T::mullo(ry, dy));
    const Vec num = T::sub(v_zero, dot);
    const Vec d2_base = T::slli1(r2);
    const Vec d2_end = T::slli1(T::add(T::sub(r2, T::slli1(num)), len2));
    const Vec d2_mid = T::sub(d2_base, v_one);
    const Mask m_pos = static_cast<Mask>(T::cmp_gt(T::kFullMask, len2, v_zero) & T::cmp_gt(T::kFullMask, num, v_zero));
    const Mask m_lt = T::cmp_lt(m_pos, num, len2);
    const Vec d2_pos = T::mask_mov(d2_end, m_lt, d2_mid);
    return T::mask_mov(d2_base, m_pos, d2_pos);
}

template <class T>
inline typename T::Vec unit_seg_seg_d2_twice_v(typename T::Vec sdx, typename T::Vec sdy, typename T::Vec ax,
                                               typename T::Vec ay, typename T::Vec dx, typename T::Vec dy,
                                               typename T::Vec v_zero, typename T::Vec v_one) noexcept {
    using Vec = typename T::Vec;
    Vec d2 = unit_pt_seg_d2_twice_v<T>(ax, ay, dx, dy, v_zero, v_one);
    d2 = T::vmin(d2, unit_pt_seg_d2_twice_v<T>(T::sub(ax, sdx), T::sub(ay, sdy), dx, dy, v_zero, v_one));
    const Vec neg_ax = T::sub(v_zero, ax);
    const Vec neg_ay = T::sub(v_zero, ay);
    d2 = T::vmin(d2, unit_pt_seg_d2_twice_v<T>(neg_ax, neg_ay, sdx, sdy, v_zero, v_one));
    d2 = T::vmin(d2, unit_pt_seg_d2_twice_v<T>(T::sub(neg_ax, dx), T::sub(neg_ay, dy), sdx, sdy, v_zero, v_one));
    return d2;
}

template <class T>
inline bool scan_def_vertex_chunks(const ExactDefBucket& b, std::size_t bi, const DefVertexQuery& q,
                                   DefFallbackFn fallback, void* cb_ctx) {
    using Vec = typename T::Vec;
    using Mask = typename T::Mask;
    const uint32_t n = b.size();
    const int32_t* nets = b.net_data();
    const int32_t* xs = b.x_data();
    const int32_t* ys = b.y_data();
    const int8_t* dxs = b.dx_data();
    const int8_t* dys = b.dy_data();

    const Vec vn_q = T::set1(q.match_net);
    const Vec vxlo = T::set1(q.xlo);
    const Vec vxhi = T::set1(q.xhi);
    const Vec vylo = T::set1(q.ylo);
    const Vec vyhi = T::set1(q.yhi);
    const int32_t* ov_slot = q.single_other ? nullptr : q.ov_slot;

    for (uint32_t base = 0; base < n; base += T::kWidth) {
        const uint32_t rem = n - base;
        const Mask active = rem >= T::kWidth ? T::kFullMask : static_cast<Mask>((1u << rem) - 1u);

        const Vec vn = T::load_u(nets + base);
        const Vec vx = T::load_u(xs + base);
        const Vec vy = T::load_u(ys + base);
        Mask m = q.single_other ? T::cmp_eq(active, vn, vn_q) : T::cmp_neq(active, vn, vn_q);
        m = T::cmp_ge(m, vx, vxlo);
        m = T::cmp_le(m, vx, vxhi);
        m = T::cmp_ge(m, vy, vylo);
        m = T::cmp_le(m, vy, vyhi);
        if (!m) continue;

        const Vec v0 = T::zero();
        const Vec ax = T::sub(vx, T::set1(q.x));
        const Vec ay = T::sub(vy, T::set1(q.y));
        const Vec dx = T::load_i8(dxs + base);
        const Vec dy = T::load_i8(dys + base);
        const Vec ax2 = T::add(ax, dx);
        const Vec ay2 = T::add(ay, dy);
        const Vec ix0 = T::vmin(ax, ax2);
        const Vec ix1 = T::vmax(ax, ax2);
        const Vec iy0 = T::vmin(ay, ay2);
        const Vec iy1 = T::vmax(ay, ay2);
        const Vec gx = T::vmax(v0, T::vmax(ix0, T::sub(v0, ix1)));
        const Vec gy = T::vmax(v0, T::vmax(iy0, T::sub(v0, iy1)));
        const Vec box_d2 = T::add(T::mullo(gx, gx), T::mullo(gy, gy));
        m = T::cmp_le(m, box_d2, T::set1(q.hi_box_d2_32));
        if (!m) continue;

        if (ov_slot) {
            uint32_t bits = static_cast<uint32_t>(m);
            while (bits) {
                const uint32_t lane = static_cast<uint32_t>(std::countr_zero(bits));
                bits &= bits - 1u;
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

        const Vec pt_d2 = T::add(T::mullo(ax, ax), T::mullo(ay, ay));
        if (T::cmp_lt(m, pt_d2, T::set1(q.lo_pt_d2_32))) return true;

        const Vec d2t = unit_pt_seg_d2_twice_v<T>(ax, ay, dx, dy, v0, T::set1(1));
        if (T::cmp_lt(m, d2t, T::set1(q.lo_d2_twice_32))) return true;
        m = T::cmp_le(m, d2t, T::set1(q.hi_d2_twice_32));
        uint32_t bits = static_cast<uint32_t>(m);
        while (bits) {
            const uint32_t lane = static_cast<uint32_t>(std::countr_zero(bits));
            bits &= bits - 1u;
            if (fallback(cb_ctx, bi, base + lane)) return true;
        }
    }
    return false;
}

template <class T>
inline bool scan_def_segment_chunks(const ExactDefBucket& b, std::size_t bi, const DefSegmentQuery& q,
                                    DefFallbackFn fallback, void* cb_ctx) {
    using Vec = typename T::Vec;
    using Mask = typename T::Mask;
    const uint32_t n = b.size();
    const int32_t* nets = b.net_data();
    const int32_t* xs = b.x_data();
    const int32_t* ys = b.y_data();
    const int8_t* dxs = b.dx_data();
    const int8_t* dys = b.dy_data();

    const Vec vn_q = T::set1(q.match_net);
    const Vec vxlo = T::set1(q.xlo);
    const Vec vxhi = T::set1(q.xhi);
    const Vec vylo = T::set1(q.ylo);
    const Vec vyhi = T::set1(q.yhi);
    const int32_t* ov_slot = q.single_other ? nullptr : q.ov_slot;

    for (uint32_t base = 0; base < n; base += T::kWidth) {
        const uint32_t rem = n - base;
        const Mask active = rem >= T::kWidth ? T::kFullMask : static_cast<Mask>((1u << rem) - 1u);

        const Vec vn = T::load_u(nets + base);
        const Vec vx = T::load_u(xs + base);
        const Vec vy = T::load_u(ys + base);
        Mask m = q.single_other ? T::cmp_eq(active, vn, vn_q) : T::cmp_neq(active, vn, vn_q);
        m = T::cmp_ge(m, vx, vxlo);
        m = T::cmp_le(m, vx, vxhi);
        m = T::cmp_ge(m, vy, vylo);
        m = T::cmp_le(m, vy, vyhi);
        if (!m) continue;

        const Vec v0 = T::zero();
        const Vec ax = T::sub(vx, T::set1(q.x0));
        const Vec ay = T::sub(vy, T::set1(q.y0));
        const Vec dx = T::load_i8(dxs + base);
        const Vec dy = T::load_i8(dys + base);
        const Vec ax2 = T::add(ax, dx);
        const Vec ay2 = T::add(ay, dy);
        const Vec ix0 = T::vmin(ax, ax2);
        const Vec ix1 = T::vmax(ax, ax2);
        const Vec iy0 = T::vmin(ay, ay2);
        const Vec iy1 = T::vmax(ay, ay2);
        const Vec gx = T::vmax(v0, T::vmax(T::sub(ix0, T::set1(q.qx1)), T::sub(T::set1(q.qx0), ix1)));
        const Vec gy = T::vmax(v0, T::vmax(T::sub(iy0, T::set1(q.qy1)), T::sub(T::set1(q.qy0), iy1)));
        const Vec box_d2 = T::add(T::mullo(gx, gx), T::mullo(gy, gy));
        m = T::cmp_le(m, box_d2, T::set1(q.hi_box_d2_32));
        if (!m) continue;

        if (ov_slot) {
            alignas(64) int32_t b_arr[T::kWidth];
            T::store(b_arr, box_d2);
            uint32_t bits = static_cast<uint32_t>(m);
            while (bits) {
                const uint32_t lane = static_cast<uint32_t>(std::countr_zero(bits));
                bits &= bits - 1u;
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

        const Vec pt_d2 = T::add(T::mullo(ax, ax), T::mullo(ay, ay));
        if (T::cmp_lt(m, pt_d2, T::set1(q.lo_pt_d2_32))) return true;

        const Mask m_disjoint = T::cmp_gt(m, box_d2, v0);
        uint32_t fb_bits = static_cast<uint32_t>(m) & ~static_cast<uint32_t>(m_disjoint);
        if (m_disjoint) {
            const Vec d2t =
                unit_seg_seg_d2_twice_v<T>(T::set1(q.sdx), T::set1(q.sdy), ax, ay, dx, dy, v0, T::set1(1));
            if (T::cmp_lt(m_disjoint, d2t, T::set1(q.lo_d2_twice_32))) return true;
            fb_bits |= static_cast<uint32_t>(T::cmp_le(m_disjoint, d2t, T::set1(q.hi_d2_twice_32)));
        }
        while (fb_bits) {
            const uint32_t lane = static_cast<uint32_t>(std::countr_zero(fb_bits));
            fb_bits &= fb_bits - 1u;
            if (fallback(cb_ctx, bi, base + lane)) return true;
        }
    }
    return false;
}

template <class T>
inline bool scan_wide_chunks(const ExactWideBucket& b, std::size_t bi, const TrackBoxQuery& q, BoxHitFn on_hit,
                             void* cb_ctx) {
    using Vec = typename T::Vec;
    using Mask = typename T::Mask;
    const uint32_t n = b.size();
    const int32_t* nets = b.net_data();
    const int32_t* xs = b.x_data();
    const int32_t* ys = b.y_data();
    const int8_t* dxs = b.dx_data();
    const int8_t* dys = b.dy_data();

    const Vec vn_q = T::set1(q.match_net);
    const Vec vxlo = T::set1(q.xlo);
    const Vec vxhi = T::set1(q.xhi);
    const Vec vylo = T::set1(q.ylo);
    const Vec vyhi = T::set1(q.yhi);
    const int32_t* ov_slot = q.single_other ? nullptr : q.ov_slot;

    for (uint32_t base = 0; base < n; base += T::kWidth) {
        const uint32_t rem = n - base;
        const Mask active = rem >= T::kWidth ? T::kFullMask : static_cast<Mask>((1u << rem) - 1u);

        const Vec vn = T::load_u(nets + base);
        const Vec vx = T::load_u(xs + base);
        const Vec vy = T::load_u(ys + base);
        Mask m = q.single_other ? T::cmp_eq(active, vn, vn_q) : T::cmp_neq(active, vn, vn_q);
        m = T::cmp_ge(m, vx, vxlo);
        m = T::cmp_le(m, vx, vxhi);
        m = T::cmp_ge(m, vy, vylo);
        m = T::cmp_le(m, vy, vyhi);
        if (!m) continue;

        const Vec v0 = T::zero();
        const Vec ax = T::sub(vx, T::set1(q.x0));
        const Vec ay = T::sub(vy, T::set1(q.y0));
        const Vec dx = T::load_i8(dxs + base);
        const Vec dy = T::load_i8(dys + base);
        const Vec ax2 = T::add(ax, dx);
        const Vec ay2 = T::add(ay, dy);
        const Vec ix0 = T::vmin(ax, ax2);
        const Vec ix1 = T::vmax(ax, ax2);
        const Vec iy0 = T::vmin(ay, ay2);
        const Vec iy1 = T::vmax(ay, ay2);
        const Vec gx = T::vmax(v0, T::vmax(T::sub(ix0, T::set1(q.qx1)), T::sub(T::set1(q.qx0), ix1)));
        const Vec gy = T::vmax(v0, T::vmax(T::sub(iy0, T::set1(q.qy1)), T::sub(T::set1(q.qy0), iy1)));
        const Vec box_d2 = T::add(T::mullo(gx, gx), T::mullo(gy, gy));
        m = T::cmp_le(m, box_d2, T::set1(q.hi_box_d2_32));
        if (!m) continue;

        alignas(64) int32_t d2_arr[T::kWidth];
        T::store(d2_arr, box_d2);
        uint32_t bits = static_cast<uint32_t>(m);
        while (bits) {
            const uint32_t lane = static_cast<uint32_t>(std::countr_zero(bits));
            bits &= bits - 1u;
            const uint32_t idx = base + lane;
            if (ov_slot && ov_slot[static_cast<std::size_t>(nets[idx])] >= 0) continue;
            if (on_hit(cb_ctx, bi, idx, static_cast<int64_t>(d2_arr[lane]))) return true;
        }
    }
    return false;
}

template <class T>
inline bool scan_via_chunks(const ExactViaBucket& b, std::size_t bi, const ViaBoxQuery& q, BoxHitFn on_hit,
                            void* cb_ctx) {
    using Vec = typename T::Vec;
    using Mask = typename T::Mask;
    const uint32_t n = b.size();
    const int32_t* nets = b.net_data();
    const int32_t* xs = b.x_data();
    const int32_t* ys = b.y_data();

    const Vec vn_q = T::set1(q.match_net);
    const Vec vxlo = T::set1(q.xlo);
    const Vec vxhi = T::set1(q.xhi);
    const Vec vylo = T::set1(q.ylo);
    const Vec vyhi = T::set1(q.yhi);
    const int32_t* ov_slot = q.single_other ? nullptr : q.ov_slot;

    for (uint32_t base = 0; base < n; base += T::kWidth) {
        const uint32_t rem = n - base;
        const Mask active = rem >= T::kWidth ? T::kFullMask : static_cast<Mask>((1u << rem) - 1u);

        const Vec vn = T::load_u(nets + base);
        const Vec vx = T::load_u(xs + base);
        const Vec vy = T::load_u(ys + base);
        Mask m = q.single_other ? T::cmp_eq(active, vn, vn_q) : T::cmp_neq(active, vn, vn_q);
        m = T::cmp_ge(m, vx, vxlo);
        m = T::cmp_le(m, vx, vxhi);
        m = T::cmp_ge(m, vy, vylo);
        m = T::cmp_le(m, vy, vyhi);
        if (!m) continue;

        const Vec v0 = T::zero();
        const Vec ax = T::sub(vx, T::set1(q.x0));
        const Vec ay = T::sub(vy, T::set1(q.y0));
        const Vec gx = T::vmax(v0, T::vmax(T::sub(ax, T::set1(q.qx1)), T::sub(T::set1(q.qx0), ax)));
        const Vec gy = T::vmax(v0, T::vmax(T::sub(ay, T::set1(q.qy1)), T::sub(T::set1(q.qy0), ay)));
        const Vec d2 = T::add(T::mullo(gx, gx), T::mullo(gy, gy));
        m = T::cmp_le(m, d2, T::set1(q.hi_box_d2_32));
        if (!m) continue;

        alignas(64) int32_t d2_arr[T::kWidth];
        T::store(d2_arr, d2);
        uint32_t bits = static_cast<uint32_t>(m);
        while (bits) {
            const uint32_t lane = static_cast<uint32_t>(std::countr_zero(bits));
            bits &= bits - 1u;
            const uint32_t idx = base + lane;
            if (ov_slot && ov_slot[static_cast<std::size_t>(nets[idx])] >= 0) continue;
            if (on_hit(cb_ctx, bi, idx, static_cast<int64_t>(d2_arr[lane]))) return true;
        }
    }
    return false;
}

inline bool scan_def_vertex_one(const ExactDefBucket& b, std::size_t bi, const DefVertexQuery& q,
                                DefFallbackFn fallback, void* cb_ctx) {
    const uint32_t n = b.size();
    if (n == 0) return false;
    if (n <= 8u) return scan_def_vertex_chunks<Traits256>(b, bi, q, fallback, cb_ctx);
    return scan_def_vertex_chunks<Traits512>(b, bi, q, fallback, cb_ctx);
}

inline bool scan_def_segment_one(const ExactDefBucket& b, std::size_t bi, const DefSegmentQuery& q,
                                 DefFallbackFn fallback, void* cb_ctx) {
    const uint32_t n = b.size();
    if (n == 0) return false;
    if (n <= 8u) return scan_def_segment_chunks<Traits256>(b, bi, q, fallback, cb_ctx);
    return scan_def_segment_chunks<Traits512>(b, bi, q, fallback, cb_ctx);
}

inline bool scan_wide_one(const ExactWideBucket& b, std::size_t bi, const TrackBoxQuery& q, BoxHitFn on_hit,
                          void* cb_ctx) {
    const uint32_t n = b.size();
    if (n == 0) return false;
    if (n <= 8u) return scan_wide_chunks<Traits256>(b, bi, q, on_hit, cb_ctx);
    return scan_wide_chunks<Traits512>(b, bi, q, on_hit, cb_ctx);
}

inline bool scan_via_one(const ExactViaBucket& b, std::size_t bi, const ViaBoxQuery& q, BoxHitFn on_hit,
                         void* cb_ctx) {
    const uint32_t n = b.size();
    if (n == 0) return false;
    if (n <= 2u || b.capacity() < 8u) {
        const int32_t* nets = b.net_data();
        const int32_t* xs = b.x_data();
        const int32_t* ys = b.y_data();
        const int32_t* ov_slot = q.single_other ? nullptr : q.ov_slot;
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
    if (n <= 8u) return scan_via_chunks<Traits256>(b, bi, q, on_hit, cb_ctx);
    return scan_via_chunks<Traits512>(b, bi, q, on_hit, cb_ctx);
}

bool avx512_scan_def_vertex_grid(const uint64_t* bits, int bx0, int bx1, int by0, int by1, int exact_bw, int exact_bx,
                                 const ExactDefBucket* buckets, const DefVertexQuery& q, DefFallbackFn fallback,
                                 void* cb_ctx) {
    if (!q.fast32)
        return exact_copper_ops_scalar().scan_def_vertex_grid(bits, bx0, bx1, by0, by1, exact_bw, exact_bx, buckets, q,
                                                              fallback, cb_ctx);
    return for_each_2d_bucket(bits, bx0, bx1, by0, by1, exact_bw, exact_bx,
                              [&](std::size_t bi) { return scan_def_vertex_one(buckets[bi], bi, q, fallback, cb_ctx); });
}

bool avx512_scan_def_segment_grid(const uint64_t* bits, int bx0, int bx1, int by0, int by1, int exact_bw, int exact_bx,
                                  const ExactDefBucket* buckets, const DefSegmentQuery& q, DefFallbackFn fallback,
                                  void* cb_ctx) {
    if (!q.fast32)
        return exact_copper_ops_scalar().scan_def_segment_grid(bits, bx0, bx1, by0, by1, exact_bw, exact_bx, buckets, q,
                                                               fallback, cb_ctx);
    return for_each_2d_bucket(bits, bx0, bx1, by0, by1, exact_bw, exact_bx, [&](std::size_t bi) {
        return scan_def_segment_one(buckets[bi], bi, q, fallback, cb_ctx);
    });
}

bool avx512_scan_wide_grid(const uint64_t* bits, int bx0, int bx1, int by0, int by1, int exact_bw, int exact_bx,
                           const ExactWideBucket* buckets, const TrackBoxQuery& q, BoxHitFn on_hit, void* cb_ctx) {
    if (!q.fast32)
        return exact_copper_ops_scalar().scan_wide_grid(bits, bx0, bx1, by0, by1, exact_bw, exact_bx, buckets, q,
                                                        on_hit, cb_ctx);
    return for_each_2d_bucket(bits, bx0, bx1, by0, by1, exact_bw, exact_bx,
                              [&](std::size_t bi) { return scan_wide_one(buckets[bi], bi, q, on_hit, cb_ctx); });
}

bool avx512_scan_via_grid(const uint64_t* bits, int bx0, int bx1, int by0, int by1, int exact_bw, int exact_bx,
                          const ExactViaBucket* buckets, const ViaBoxQuery& q, BoxHitFn on_hit, void* cb_ctx) {
    if (!q.fast32)
        return exact_copper_ops_scalar().scan_via_grid(bits, bx0, bx1, by0, by1, exact_bw, exact_bx, buckets, q, on_hit,
                                                       cb_ctx);
    return for_each_2d_bucket(bits, bx0, bx1, by0, by1, exact_bw, exact_bx,
                              [&](std::size_t bi) { return scan_via_one(buckets[bi], bi, q, on_hit, cb_ctx); });
}

bool avx512_scan_def_vertex_bucket(const ExactDefBucket& b, const DefVertexQuery& q, DefFallbackFn fallback,
                                   void* cb_ctx) {
    if (!q.fast32) return exact_copper_ops_scalar().scan_def_vertex_bucket(b, q, fallback, cb_ctx);
    return scan_def_vertex_one(b, 0, q, fallback, cb_ctx);
}

bool avx512_scan_def_segment_bucket(const ExactDefBucket& b, const DefSegmentQuery& q, DefFallbackFn fallback,
                                    void* cb_ctx) {
    if (!q.fast32) return exact_copper_ops_scalar().scan_def_segment_bucket(b, q, fallback, cb_ctx);
    return scan_def_segment_one(b, 0, q, fallback, cb_ctx);
}

bool avx512_scan_wide_bucket(const ExactWideBucket& b, const TrackBoxQuery& q, BoxHitFn on_hit, void* cb_ctx) {
    if (!q.fast32) return exact_copper_ops_scalar().scan_wide_bucket(b, q, on_hit, cb_ctx);
    return scan_wide_one(b, 0, q, on_hit, cb_ctx);
}

bool avx512_scan_via_bucket(const ExactViaBucket& b, const ViaBoxQuery& q, BoxHitFn on_hit, void* cb_ctx) {
    if (!q.fast32) return exact_copper_ops_scalar().scan_via_bucket(b, q, on_hit, cb_ctx);
    return scan_via_one(b, 0, q, on_hit, cb_ctx);
}

const ExactCopperOps kAvx512Ops = {
    SimdLevel::Avx512,
    &avx512_scan_def_vertex_grid,
    &avx512_scan_def_segment_grid,
    &avx512_scan_wide_grid,
    &avx512_scan_via_grid,
    &avx512_scan_def_vertex_bucket,
    &avx512_scan_def_segment_bucket,
    &avx512_scan_wide_bucket,
    &avx512_scan_via_bucket,
};

}  // namespace

const ExactCopperOps& exact_copper_ops_avx512() noexcept { return kAvx512Ops; }

}  // namespace kr::grid_router::exact_simd

#endif  // KR_EXACT_SIMD_X86_64
