// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/apple_silicon_cpu_squeeze.hpp"

#include <algorithm>
#include <climits>
#include <stdexcept>
#include <thread>

#if defined(__APPLE__) && !defined(KR_CQ_PORTABLE)
#define ACCELERATE_NEW_LAPACK
#include <Accelerate/Accelerate.h>
#include <pthread/qos.h>
#include <sys/sysctl.h>
#endif
#if defined(__aarch64__) && !defined(KR_CQ_PORTABLE)
#include <arm_neon.h>
#endif

namespace kr::cq {

unsigned performance_cores() noexcept {
#if defined(__APPLE__) && !defined(KR_CQ_PORTABLE)
    int count = 0;
    std::size_t bytes = sizeof(count);
    if (sysctlbyname("hw.perflevel0.physicalcpu", &count, &bytes, nullptr, 0) == 0 && count > 0)
        return static_cast<unsigned>(count);
#endif
    return std::max(1u, std::thread::hardware_concurrency());
}

unsigned wave_workers(unsigned jobs, unsigned requested) noexcept {
    return std::min(jobs, requested ? requested : performance_cores());
}

bool set_wave_qos() noexcept {
#if defined(__APPLE__) && !defined(KR_CQ_PORTABLE)
    return pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0) == 0;
#else
    return false;
#endif
}

std::vector<std::uint8_t> clearance_mask(Box q, std::span<const Box> boxes,
                                         std::uint32_t gap, [[maybe_unused]] Kernel kernel) {
    // Expand once in 64 bits so INT_MIN/MAX and large clearances never wrap.
    auto clamp = [](std::int64_t v) {
        return static_cast<std::int32_t>(std::clamp<std::int64_t>(v, INT32_MIN, INT32_MAX));
    };
    const std::int64_t g = gap;
    q = {clamp(q.left - g), clamp(q.bottom - g), clamp(q.right + g), clamp(q.top + g), q.layer};
    std::vector<std::uint8_t> out(boxes.size());
    std::size_t i = 0;
#if defined(__aarch64__) && !defined(KR_CQ_PORTABLE)
    if (kernel == Kernel::automatic) {
        for (; i + 4 <= boxes.size(); i += 4) {
            const auto* b = boxes.data() + i;
            auto gather = [b](std::int32_t Box::*field) -> int32x4_t {
                const std::int32_t lanes[4] = {b[0].*field, b[1].*field, b[2].*field, b[3].*field};
                return vld1q_s32(lanes);
            };
            auto hit = vceqq_s32(gather(&Box::layer), vdupq_n_s32(q.layer));
            hit = vandq_u32(hit, vcleq_s32(gather(&Box::left), vdupq_n_s32(q.right)));
            hit = vandq_u32(hit, vcgeq_s32(gather(&Box::right), vdupq_n_s32(q.left)));
            hit = vandq_u32(hit, vcleq_s32(gather(&Box::bottom), vdupq_n_s32(q.top)));
            hit = vandq_u32(hit, vcgeq_s32(gather(&Box::top), vdupq_n_s32(q.bottom)));
            std::uint32_t hit_lanes[4]{};
            vst1q_u32(hit_lanes, hit);
            for (unsigned lane = 0; lane < 4; ++lane)
                out[i + lane] = hit_lanes[lane] != 0;
        }
    }
#endif
    for (; i < boxes.size(); ++i) {
        auto b = boxes[i];
        out[i] = b.layer == q.layer && b.left <= q.right && b.right >= q.left &&
                 b.bottom <= q.top && b.top >= q.bottom;
    }
    return out;
}

void stamp_zone(std::span<std::uint8_t> row, std::span<const std::uint8_t> mask,
                [[maybe_unused]] Kernel kernel) {
    if (row.size() != mask.size())
        throw std::invalid_argument("zone row length");
    std::size_t i = 0;
#if defined(__aarch64__) && !defined(KR_CQ_PORTABLE)
    if (kernel == Kernel::automatic)
        for (; i + 16 <= row.size(); i += 16)
            vst1q_u8(row.data() + i, vorrq_u8(vld1q_u8(row.data() + i), vld1q_u8(mask.data() + i)));
#endif
    for (; i < row.size(); ++i)
        row[i] |= mask[i];
}

Field schur(unsigned n, unsigned k, std::span<const double> d, std::span<const double> c,
            std::span<const double> x, [[maybe_unused]] Kernel kernel) {
    if (!n || !k || n > INT_MAX || k > INT_MAX || d.size() != std::uint64_t(n) * n ||
        c.size() != std::uint64_t(n) * k || x.size() != c.size())
        throw std::invalid_argument("Schur block dimensions");
    Field result(d.begin(), d.end());
#if defined(__APPLE__) && !defined(KR_CQ_PORTABLE)
    // Accelerate selects the hardware implementation at runtime.
    if (kernel == Kernel::automatic) {
        cblas_dgemm(CblasRowMajor, CblasNoTrans, CblasNoTrans, n, n, k, -1.0, c.data(), k,
                    x.data(), n, 1.0, result.data(), n);
        return result;
    }
#endif
    for (std::size_t i = 0; i < n; ++i)
        for (std::size_t j = 0; j < n; ++j)
            for (std::size_t p = 0; p < k; ++p)
                result[i * n + j] -= c[i * k + p] * x[p * n + j];
    return result;
}

Field smooth(unsigned width, unsigned height, std::span<const double> input,
             std::span<const double> rhs, [[maybe_unused]] Kernel kernel) {
    if (width < 3 || height < 3 || input.size() != std::uint64_t(width) * height ||
        rhs.size() != input.size())
        throw std::invalid_argument("smoother grid dimensions");
    Field out(input.begin(), input.end());
    for (std::size_t y = 1; y + 1 < height; ++y) {
        const auto start = y * width + 1;
#if defined(__APPLE__) && !defined(KR_CQ_PORTABLE)
        if (kernel == Kernel::automatic) {
            const double* p = input.data() + start;
            double* dst = out.data() + start;
            const auto count = width - 2;
            const double scale = 0.25;
            vDSP_vaddD(p - width, 1, p + width, 1, dst, 1, count);
            vDSP_vaddD(dst, 1, p - 1, 1, dst, 1, count);
            vDSP_vaddD(dst, 1, p + 1, 1, dst, 1, count);
            vDSP_vaddD(dst, 1, rhs.data() + start, 1, dst, 1, count);
            vDSP_vsmulD(dst, 1, &scale, dst, 1, count);
            continue;
        }
#endif
        for (auto i = start; i < start + width - 2; ++i)
            out[i] = 0.25 * (input[i - width] + input[i + width] + input[i - 1] +
                             input[i + 1] + rhs[i]);
    }
    return out;
}
} // namespace kr::cq
