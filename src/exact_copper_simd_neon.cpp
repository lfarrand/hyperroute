// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
//
// Item 297. The Arm64 kernels check four items at a time with integer arithmetic.
#include "exact_copper_simd.hpp"

#if defined(__aarch64__) || defined(_M_ARM64)
#if defined(_MSC_VER) && !defined(__clang__)
#include <arm64_neon.h>
#else
#include <arm_neon.h>
#endif
#include <type_traits>

namespace kr::grid_router::exact_simd {
namespace {

using Vec = int32x4_t;

inline Vec load_steps(const int8_t* steps) noexcept {
    // Read only four bytes, including at the end of the slab.
    int8_t bytes[8]{};
    std::memcpy(bytes, steps, 4);
    return vmovl_s16(vget_low_s16(vmovl_s8(vld1_s8(bytes))));
}

inline uint32_t lane_mask(uint32x4_t lanes) noexcept {
    constexpr uint32_t bits[] = {1, 2, 4, 8};
    return vaddvq_u32(vandq_u32(lanes, vld1q_u32(bits)));
}

// Unsigned subtraction maps the closed interval to [0, hi - lo].
// Coordinates below lo wrap above the upper bound.
inline uint32x4_t in_range(Vec value, int32_t lo, int32_t hi) noexcept {
    const auto offset = vsubq_u32(vreinterpretq_u32_s32(value), vdupq_n_u32(static_cast<uint32_t>(lo)));
    return vcleq_u32(offset, vdupq_n_u32(static_cast<uint32_t>(hi) - static_cast<uint32_t>(lo)));
}

inline Vec squared(Vec x, Vec y) noexcept {
    return vmlaq_s32(vmulq_s32(x, x), y, y);
}

inline Vec gap(Vec start, Vec step, int32_t lo, int32_t hi) noexcept {
    const Vec end = vaddq_s32(start, step);
    const Vec right = vsubq_s32(vminq_s32(start, end), vdupq_n_s32(hi));
    const Vec left = vsubq_s32(vdupq_n_s32(lo), vmaxq_s32(start, end));
    return vmaxq_s32(vdupq_n_s32(0), vmaxq_s32(left, right));
}

// For a unit step, the nearest point is an endpoint or the midpoint of a diagonal.
inline Vec point_distance_twice(Vec x, Vec y, Vec dx, Vec dy) noexcept {
    const Vec start = vshlq_n_s32(squared(x, y), 1);
    const Vec length2 = squared(dx, dy);
    const Vec num = vnegq_s32(vmlaq_s32(vmulq_s32(x, dx), y, dy));
    const Vec end = vaddq_s32(start, vshlq_n_s32(vsubq_s32(length2, vshlq_n_s32(num, 1)), 1));
    const Vec middle = vsubq_s32(start, vdupq_n_s32(1));
    return vbslq_s32(vcleq_s32(num, vdupq_n_s32(0)), start, vbslq_s32(vcltq_s32(num, length2), middle, end));
}

inline Vec segment_distance_twice(Vec x, Vec y, Vec dx, Vec dy, Vec sx, Vec sy) noexcept {
    const Vec a = point_distance_twice(x, y, dx, dy);
    const Vec b = point_distance_twice(vsubq_s32(x, sx), vsubq_s32(y, sy), dx, dy);
    const Vec c = point_distance_twice(vnegq_s32(x), vnegq_s32(y), sx, sy);
    const Vec d = point_distance_twice(vnegq_s32(vaddq_s32(x, dx)), vnegq_s32(vaddq_s32(y, dy)), sx, sy);
    return vminq_s32(vminq_s32(a, b), vminq_s32(c, d));
}

template <class Bucket, class Query, class Callback>
bool scan_one(const Bucket& b, std::size_t bi, const Query& q, Callback callback, void* ctx) {
    constexpr bool vertex = std::is_same_v<Query, DefVertexQuery>;
    constexpr bool via = std::is_same_v<Query, ViaBoxQuery>;
    const uint32_t n = b.size();
    for (uint32_t base = 0; base < n; base += 4) {
        // All slabs except the single-via slab have a capacity that is a multiple of eight.
        const auto load = [&](const int32_t* data) {
            if constexpr (via) {
                if (b.capacity() == 1) return vld1q_dup_s32(data);
            }
            return vld1q_s32(data + base);
        };
        const Vec x = load(b.x_data()), y = load(b.y_data());
        const auto eq = vceqq_s32(load(b.net_data()), vdupq_n_s32(q.match_net));
        auto keep = q.single_other ? eq : vmvnq_u32(eq);
        keep = vandq_u32(keep, vandq_u32(in_range(x, q.xlo, q.xhi), in_range(y, q.ylo, q.yhi)));
        if (!vmaxvq_u32(keep)) continue;

        Vec dx = vdupq_n_s32(0), dy = vdupq_n_s32(0);
        if constexpr (!via) {
            dx = load_steps(b.dx_data() + base);
            dy = load_steps(b.dy_data() + base);
        }
        Vec ax, ay, box;
        if constexpr (vertex) {
            ax = vsubq_s32(x, vdupq_n_s32(q.x));
            ay = vsubq_s32(y, vdupq_n_s32(q.y));
            box = squared(gap(ax, dx, 0, 0), gap(ay, dy, 0, 0));
        } else {
            ax = vsubq_s32(x, vdupq_n_s32(q.x0));
            ay = vsubq_s32(y, vdupq_n_s32(q.y0));
            box = squared(gap(ax, dx, q.qx0, q.qx1), gap(ay, dy, q.qy0, q.qy1));
        }
        keep = vandq_u32(keep, vcleq_s32(box, vdupq_n_s32(q.hi_box_d2_32)));
        const uint32_t active = (1u << std::min(4u, n - base)) - 1u;
        uint32_t mask = lane_mask(keep) & active;
        if (!mask) continue;

        uint32_t conflict = 0;
        int32_t distances[4];
        if constexpr (std::is_same_v<Bucket, ExactDefBucket>) {
            conflict = mask & lane_mask(vcltq_s32(squared(ax, ay), vdupq_n_s32(q.lo_pt_d2_32)));
            uint32_t remaining = mask & ~conflict;
            if constexpr (!vertex) {
                // A crossing inside overlapping boxes needs the exact callback.
                remaining &= lane_mask(vcgtq_s32(box, vdupq_n_s32(0)));
            }
            // Skip the projections when every live lane is already decided or
            // needs the callback. Resolve conflicts in lane order below.
            if (remaining) {
                Vec twice;
                if constexpr (vertex) {
                    twice = point_distance_twice(ax, ay, dx, dy);
                } else {
                    twice = segment_distance_twice(ax, ay, dx, dy, vdupq_n_s32(q.sdx), vdupq_n_s32(q.sdy));
                }
                mask &= ~(remaining & lane_mask(vcgtq_s32(twice, vdupq_n_s32(q.hi_d2_twice_32))));
                conflict |= remaining & lane_mask(vcltq_s32(twice, vdupq_n_s32(q.lo_d2_twice_32)));
            }
        } else {
            vst1q_s32(distances, box);
        }
        // Keep scalar order. An earlier lane can need the callback before a later conflict.
        while (mask) {
            const uint32_t lane = std::countr_zero(mask);
            mask &= mask - 1;
            const uint32_t i = base + lane;
            if (!q.single_other && q.ov_slot && q.ov_slot[b.net_data()[i]] >= 0) continue;
            if constexpr (std::is_same_v<Bucket, ExactDefBucket>) {
                if ((conflict & (1u << lane)) || callback(ctx, bi, i)) return true;
            } else {
                if (callback(ctx, bi, i, distances[lane])) return true;
            }
        }
    }
    return false;
}

template <auto Scalar, class Bucket, class Query, class Callback>
bool scan_grid(const uint64_t* bits, int bx0, int bx1, int by0, int by1, int bw, int bx,
               const Bucket* buckets, const Query& q, Callback callback, void* ctx) {
    if (!q.fast32)
        return (exact_copper_ops_scalar().*Scalar)(bits, bx0, bx1, by0, by1, bw, bx, buckets, q, callback, ctx);
    return for_each_2d_bucket(bits, bx0, bx1, by0, by1, bw, bx, [&](std::size_t bi) {
        return scan_one(buckets[bi], bi, q, callback, ctx);
    });
}

template <auto Scalar, class Bucket, class Query, class Callback>
bool scan_bucket(const Bucket& b, const Query& q, Callback callback, void* ctx) {
    if (!q.fast32) return (exact_copper_ops_scalar().*Scalar)(b, q, callback, ctx);
    return scan_one(b, 0, q, callback, ctx);
}

}  // namespace

const ExactCopperOps& exact_copper_ops_neon() noexcept {
    // NEON is part of the Arm64 baseline. The explicit Scalar override stays portable.
    static const ExactCopperOps ops = {
        SimdLevel::Neon,
        &scan_grid<&ExactCopperOps::scan_def_vertex_grid>,
        &scan_grid<&ExactCopperOps::scan_def_segment_grid>,
        &scan_grid<&ExactCopperOps::scan_wide_grid>,
        &scan_grid<&ExactCopperOps::scan_via_grid>,
        &scan_bucket<&ExactCopperOps::scan_def_vertex_bucket>,
        &scan_bucket<&ExactCopperOps::scan_def_segment_bucket>,
        &scan_bucket<&ExactCopperOps::scan_wide_bucket>,
        &scan_bucket<&ExactCopperOps::scan_via_bucket>,
    };
    return ops;
}

}  // namespace kr::grid_router::exact_simd
#endif
