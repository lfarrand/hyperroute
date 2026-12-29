// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
//
// Step MC6(a) (plan item 78): runtime CPUID + OS XGETBV dispatch and reference Scalar
// implementation for exact-copper SoA clearance scanning.
#include "exact_copper_simd.hpp"

#include <atomic>
#include <cstdlib>

#if defined(KR_EXACT_SIMD_X86_64) && (defined(__x86_64__) || defined(_M_X64))
#define KR_SIMD_CAN_DETECT_X86_64 1
#if defined(_MSC_VER) && !defined(__clang__)
#include <intrin.h>
#else
#include <cpuid.h>
#endif
#else
#define KR_SIMD_CAN_DETECT_X86_64 0
#endif

namespace kr::grid_router::exact_simd {

#if defined(KR_EXACT_SIMD_NEON) && (defined(__aarch64__) || defined(_M_ARM64))
const ExactCopperOps& exact_copper_ops_neon() noexcept;
#endif

namespace {

#if KR_SIMD_CAN_DETECT_X86_64
inline void query_cpuid(uint32_t leaf, uint32_t subleaf, uint32_t& eax, uint32_t& ebx, uint32_t& ecx,
                        uint32_t& edx) noexcept {
#if defined(_MSC_VER) && !defined(__clang__)
    int regs[4] = {0, 0, 0, 0};
    __cpuidex(regs, static_cast<int>(leaf), static_cast<int>(subleaf));
    eax = static_cast<uint32_t>(regs[0]);
    ebx = static_cast<uint32_t>(regs[1]);
    ecx = static_cast<uint32_t>(regs[2]);
    edx = static_cast<uint32_t>(regs[3]);
#else
    __cpuid_count(leaf, subleaf, eax, ebx, ecx, edx);
#endif
}

inline uint64_t read_xcr0() noexcept {
#if defined(_MSC_VER) && !defined(__clang__)
    return _xgetbv(0);
#else
    uint32_t eax = 0, edx = 0;
    __asm__ volatile("xgetbv" : "=a"(eax), "=d"(edx) : "c"(0u));
    return (static_cast<uint64_t>(edx) << 32) | static_cast<uint64_t>(eax);
#endif
}

SimdLevel detect_hw_simd_level() noexcept {
    uint32_t eax = 0, ebx = 0, ecx = 0, edx = 0;
    query_cpuid(0, 0, eax, ebx, ecx, edx);
    if (eax < 7u) return SimdLevel::Scalar;

    query_cpuid(1, 0, eax, ebx, ecx, edx);
    constexpr uint32_t kBitOsxsave = 1u << 27;
    constexpr uint32_t kBitAvx = 1u << 28;
    if ((ecx & (kBitOsxsave | kBitAvx)) != (kBitOsxsave | kBitAvx)) return SimdLevel::Scalar;

    const uint64_t xcr0 = read_xcr0();
    // OS must save/restore XMM (bit 1) and YMM (bit 2) state.
    if ((xcr0 & 0x06ull) != 0x06ull) return SimdLevel::Scalar;

    query_cpuid(7, 0, eax, ebx, ecx, edx);
    constexpr uint32_t kBitAvx2 = 1u << 5;
    if ((ebx & kBitAvx2) == 0u) return SimdLevel::Scalar;

    // OS must save/restore opmask (bit 5), ZMM_Hi256 (bit 6), and Hi16_ZMM (bit 7) state: 0xE6.
    constexpr uint64_t kXcr0Avx512 = 0xE6ull;
    constexpr uint32_t kBitAvx512F = 1u << 16;
    constexpr uint32_t kBitAvx512DQ = 1u << 17;
    constexpr uint32_t kBitAvx512VL = 1u << 31;
    constexpr uint32_t kAvx512Mask = kBitAvx512F | kBitAvx512DQ | kBitAvx512VL;
    if ((xcr0 & kXcr0Avx512) == kXcr0Avx512 && (ebx & kAvx512Mask) == kAvx512Mask) {
        return SimdLevel::Avx512;
    }
    return SimdLevel::Avx2;
}
#elif defined(KR_EXACT_SIMD_NEON) && (defined(__aarch64__) || defined(_M_ARM64))
SimdLevel detect_hw_simd_level() noexcept { return SimdLevel::Neon; }
#else
SimdLevel detect_hw_simd_level() noexcept { return SimdLevel::Scalar; }
#endif

inline bool scalar_match_net(int32_t item_net, int32_t match_net, bool single_other, const int32_t* ov_slot) noexcept {
    if (single_other) return item_net == match_net;
    if (item_net == match_net) return false;
    if (ov_slot && ov_slot[static_cast<std::size_t>(item_net)] >= 0) return false;
    return true;
}

// A difference of two int32_t coordinates can overflow even a signed 64-bit
// square. Fast queries have a radius below 10^7 cells (make_int_bounds).
// Leave room for two unit steps and twice the sum of both squared gaps.
inline bool outside_unit_scan(int64_t ax, int64_t ay) noexcept {
    constexpr int64_t limit = (int64_t{1} << 30) - 3;
    return std::abs(ax) > limit || std::abs(ay) > limit;
}

bool scalar_scan_def_vertex_bucket_idx(const ExactDefBucket& b, std::size_t bi, const DefVertexQuery& q,
                                       DefFallbackFn fallback, void* cb_ctx) {
    const uint32_t n = b.size();
    if (n == 0) return false;
    const int32_t* nets = b.net_data();
    const int32_t* xs = b.x_data();
    const int32_t* ys = b.y_data();
    const int8_t* dxs = b.dx_data();
    const int8_t* dys = b.dy_data();
    for (uint32_t i = 0; i < n; ++i) {
        if (!scalar_match_net(nets[i], q.match_net, q.single_other, q.ov_slot)) continue;
        if (q.fast) {
            const int64_t ax = static_cast<int64_t>(xs[i]) - static_cast<int64_t>(q.x);
            const int64_t ay = static_cast<int64_t>(ys[i]) - static_cast<int64_t>(q.y);
            if (outside_unit_scan(ax, ay)) continue;
            const int64_t dx = static_cast<int64_t>(dxs[i]);
            const int64_t dy = static_cast<int64_t>(dys[i]);
            const int64_t ix0 = dx < 0 ? ax + dx : ax;
            const int64_t ix1 = dx > 0 ? ax + dx : ax;
            const int64_t iy0 = dy < 0 ? ay + dy : ay;
            const int64_t iy1 = dy > 0 ? ay + dy : ay;
            const int64_t gx = ix0 > 0 ? ix0 : (ix1 < 0 ? -ix1 : 0);
            const int64_t gy = iy0 > 0 ? iy0 : (iy1 < 0 ? -iy1 : 0);
            if (gx * gx + gy * gy > q.hi_box_d2) continue;
            if (ax * ax + ay * ay < q.lo_pt_d2) return true;
            const int64_t d2_twice = unit_pt_seg_d2_twice(ax, ay, dx, dy);
            if (d2_twice > q.hi_d2_twice) continue;
            if (d2_twice < q.lo_d2_twice) return true;
        }
        if (fallback(cb_ctx, bi, i)) return true;
    }
    return false;
}

bool scalar_scan_def_segment_bucket_idx(const ExactDefBucket& b, std::size_t bi, const DefSegmentQuery& q,
                                        DefFallbackFn fallback, void* cb_ctx) {
    const uint32_t n = b.size();
    if (n == 0) return false;
    const int32_t* nets = b.net_data();
    const int32_t* xs = b.x_data();
    const int32_t* ys = b.y_data();
    const int8_t* dxs = b.dx_data();
    const int8_t* dys = b.dy_data();
    const int64_t sdx = q.sdx, sdy = q.sdy;
    const int64_t qx0 = q.qx0, qx1 = q.qx1, qy0 = q.qy0, qy1 = q.qy1;
    for (uint32_t i = 0; i < n; ++i) {
        if (!scalar_match_net(nets[i], q.match_net, q.single_other, q.ov_slot)) continue;
        if (q.fast) {
            const int64_t ax = static_cast<int64_t>(xs[i]) - static_cast<int64_t>(q.x0);
            const int64_t ay = static_cast<int64_t>(ys[i]) - static_cast<int64_t>(q.y0);
            if (outside_unit_scan(ax, ay)) continue;
            const int64_t dx = static_cast<int64_t>(dxs[i]);
            const int64_t dy = static_cast<int64_t>(dys[i]);
            const int64_t ix0 = dx < 0 ? ax + dx : ax;
            const int64_t ix1 = dx > 0 ? ax + dx : ax;
            const int64_t iy0 = dy < 0 ? ay + dy : ay;
            const int64_t iy1 = dy > 0 ? ay + dy : ay;
            const int64_t gx = ix0 > qx1 ? (ix0 - qx1) : (qx0 > ix1 ? (qx0 - ix1) : 0);
            const int64_t gy = iy0 > qy1 ? (iy0 - qy1) : (qy0 > iy1 ? (qy0 - iy1) : 0);
            if (gx * gx + gy * gy > q.hi_box_d2) continue;
            if (ax * ax + ay * ay < q.lo_pt_d2) return true;
            if (gx > 0 || gy > 0) {
                const int64_t d2_twice = unit_seg_seg_d2_twice(sdx, sdy, ax, ay, dx, dy);
                if (d2_twice > q.hi_d2_twice) continue;
                if (d2_twice < q.lo_d2_twice) return true;
            }
        }
        if (fallback(cb_ctx, bi, i)) return true;
    }
    return false;
}

bool scalar_scan_wide_bucket_idx(const ExactWideBucket& b, std::size_t bi, const TrackBoxQuery& q, BoxHitFn on_hit,
                                 void* cb_ctx) {
    const uint32_t n = b.size();
    if (n == 0) return false;
    const int32_t* nets = b.net_data();
    const int32_t* xs = b.x_data();
    const int32_t* ys = b.y_data();
    const int8_t* dxs = b.dx_data();
    const int8_t* dys = b.dy_data();
    const int64_t qx0 = q.qx0, qx1 = q.qx1, qy0 = q.qy0, qy1 = q.qy1;
    for (uint32_t i = 0; i < n; ++i) {
        if (!scalar_match_net(nets[i], q.match_net, q.single_other, q.ov_slot)) continue;
        int64_t box_d2 = 0;
        if (q.fast) {
            const int64_t ax = static_cast<int64_t>(xs[i]) - static_cast<int64_t>(q.x0);
            const int64_t ay = static_cast<int64_t>(ys[i]) - static_cast<int64_t>(q.y0);
            if (outside_unit_scan(ax, ay)) continue;
            const int64_t dx = static_cast<int64_t>(dxs[i]);
            const int64_t dy = static_cast<int64_t>(dys[i]);
            const int64_t ix0 = dx < 0 ? ax + dx : ax;
            const int64_t ix1 = dx > 0 ? ax + dx : ax;
            const int64_t iy0 = dy < 0 ? ay + dy : ay;
            const int64_t iy1 = dy > 0 ? ay + dy : ay;
            const int64_t gx = ix0 > qx1 ? (ix0 - qx1) : (qx0 > ix1 ? (qx0 - ix1) : 0);
            const int64_t gy = iy0 > qy1 ? (iy0 - qy1) : (qy0 > iy1 ? (qy0 - iy1) : 0);
            box_d2 = gx * gx + gy * gy;
            if (box_d2 > q.hi_box_d2) continue;
        }
        if (on_hit(cb_ctx, bi, i, box_d2)) return true;
    }
    return false;
}

bool scalar_scan_via_bucket_idx(const ExactViaBucket& b, std::size_t bi, const ViaBoxQuery& q, BoxHitFn on_hit,
                                void* cb_ctx) {
    const uint32_t n = b.size();
    if (n == 0) return false;
    const int32_t* nets = b.net_data();
    const int32_t* xs = b.x_data();
    const int32_t* ys = b.y_data();
    const int64_t qx0 = q.qx0, qx1 = q.qx1, qy0 = q.qy0, qy1 = q.qy1;
    for (uint32_t i = 0; i < n; ++i) {
        if (!scalar_match_net(nets[i], q.match_net, q.single_other, q.ov_slot)) continue;
        int64_t box_d2 = 0;
        if (q.fast) {
            const int64_t ax = static_cast<int64_t>(xs[i]) - static_cast<int64_t>(q.x0);
            const int64_t ay = static_cast<int64_t>(ys[i]) - static_cast<int64_t>(q.y0);
            if (outside_unit_scan(ax, ay)) continue;
            const int64_t gx = ax > qx1 ? (ax - qx1) : (qx0 > ax ? (qx0 - ax) : 0);
            const int64_t gy = ay > qy1 ? (ay - qy1) : (qy0 > ay ? (qy0 - ay) : 0);
            box_d2 = gx * gx + gy * gy;
            if (box_d2 > q.hi_box_d2) continue;
        }
        if (on_hit(cb_ctx, bi, i, box_d2)) return true;
    }
    return false;
}

bool scalar_scan_def_vertex_grid(const uint64_t* bits, int bx0, int bx1, int by0, int by1, int exact_bw, int exact_bx,
                                 const ExactDefBucket* buckets, const DefVertexQuery& q, DefFallbackFn fallback,
                                 void* cb_ctx) {
    return for_each_2d_bucket(bits, bx0, bx1, by0, by1, exact_bw, exact_bx, [&](std::size_t bi) {
        return scalar_scan_def_vertex_bucket_idx(buckets[bi], bi, q, fallback, cb_ctx);
    });
}

bool scalar_scan_def_segment_grid(const uint64_t* bits, int bx0, int bx1, int by0, int by1, int exact_bw, int exact_bx,
                                  const ExactDefBucket* buckets, const DefSegmentQuery& q, DefFallbackFn fallback,
                                  void* cb_ctx) {
    return for_each_2d_bucket(bits, bx0, bx1, by0, by1, exact_bw, exact_bx, [&](std::size_t bi) {
        return scalar_scan_def_segment_bucket_idx(buckets[bi], bi, q, fallback, cb_ctx);
    });
}

bool scalar_scan_wide_grid(const uint64_t* bits, int bx0, int bx1, int by0, int by1, int exact_bw, int exact_bx,
                           const ExactWideBucket* buckets, const TrackBoxQuery& q, BoxHitFn on_hit, void* cb_ctx) {
    return for_each_2d_bucket(bits, bx0, bx1, by0, by1, exact_bw, exact_bx, [&](std::size_t bi) {
        return scalar_scan_wide_bucket_idx(buckets[bi], bi, q, on_hit, cb_ctx);
    });
}

bool scalar_scan_via_grid(const uint64_t* bits, int bx0, int bx1, int by0, int by1, int exact_bw, int exact_bx,
                          const ExactViaBucket* buckets, const ViaBoxQuery& q, BoxHitFn on_hit, void* cb_ctx) {
    return for_each_2d_bucket(bits, bx0, bx1, by0, by1, exact_bw, exact_bx, [&](std::size_t bi) {
        return scalar_scan_via_bucket_idx(buckets[bi], bi, q, on_hit, cb_ctx);
    });
}

bool scalar_scan_def_vertex_bucket(const ExactDefBucket& b, const DefVertexQuery& q, DefFallbackFn fallback,
                                   void* cb_ctx) {
    return scalar_scan_def_vertex_bucket_idx(b, 0, q, fallback, cb_ctx);
}

bool scalar_scan_def_segment_bucket(const ExactDefBucket& b, const DefSegmentQuery& q, DefFallbackFn fallback,
                                    void* cb_ctx) {
    return scalar_scan_def_segment_bucket_idx(b, 0, q, fallback, cb_ctx);
}

bool scalar_scan_wide_bucket(const ExactWideBucket& b, const TrackBoxQuery& q, BoxHitFn on_hit, void* cb_ctx) {
    return scalar_scan_wide_bucket_idx(b, 0, q, on_hit, cb_ctx);
}

bool scalar_scan_via_bucket(const ExactViaBucket& b, const ViaBoxQuery& q, BoxHitFn on_hit, void* cb_ctx) {
    return scalar_scan_via_bucket_idx(b, 0, q, on_hit, cb_ctx);
}

const ExactCopperOps kScalarOps = {
    SimdLevel::Scalar,
    &scalar_scan_def_vertex_grid,
    &scalar_scan_def_segment_grid,
    &scalar_scan_wide_grid,
    &scalar_scan_via_grid,
    &scalar_scan_def_vertex_bucket,
    &scalar_scan_def_segment_bucket,
    &scalar_scan_wide_bucket,
    &scalar_scan_via_bucket,
};

std::atomic<const ExactCopperOps*>& active_ops_slot() noexcept {
    static std::atomic<const ExactCopperOps*> slot{exact_copper_ops_for(detected_simd_level())};
    return slot;
}

}  // namespace

const ExactCopperOps& exact_copper_ops_scalar() noexcept { return kScalarOps; }

SimdLevel detected_simd_level() noexcept {
    static const SimdLevel kLevel = detect_hw_simd_level();
    return kLevel;
}

const ExactCopperOps& exact_copper_ops() noexcept {
    return *active_ops_slot().load(std::memory_order_relaxed);
}

const ExactCopperOps* exact_copper_ops_for(SimdLevel level) noexcept {
    if (level == SimdLevel::Scalar) return &kScalarOps;
#if KR_SIMD_CAN_DETECT_X86_64
    const SimdLevel hw = detected_simd_level();
    if (level == SimdLevel::Avx2 && hw >= SimdLevel::Avx2) return &exact_copper_ops_avx2();
    if (level == SimdLevel::Avx512 && hw >= SimdLevel::Avx512) return &exact_copper_ops_avx512();
#elif defined(KR_EXACT_SIMD_NEON) && (defined(__aarch64__) || defined(_M_ARM64))
    if (level == SimdLevel::Neon) return &exact_copper_ops_neon();
#endif
    return nullptr;
}

ScopedSimdOverride::ScopedSimdOverride(SimdLevel level) noexcept {
    const ExactCopperOps* ops = exact_copper_ops_for(level);
    if (ops) {
        prev_ = active_ops_slot().exchange(ops, std::memory_order_acq_rel);
        applied_ = true;
    }
}

ScopedSimdOverride::~ScopedSimdOverride() noexcept {
    if (applied_ && prev_) {
        active_ops_slot().store(prev_, std::memory_order_release);
    }
}

}  // namespace kr::grid_router::exact_simd
