// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/zen5_avx512_accel.hpp"

#include <algorithm>
#include <bit>
#include <cerrno>
#include <new>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__linux__)
#include <fstream>
#include <sched.h>
#include <string>
#include <sys/mman.h>
#endif

#if defined(__x86_64__) || (defined(_M_X64) && !defined(_M_ARM64EC))
#include <immintrin.h>
#if defined(_MSC_VER) && !defined(__clang__)
#include <intrin.h>
// Build at the baseline ISA. Only these noinline bodies use explicit wide intrinsics.
#define KR_WIDE __declspec(noinline)
#else
#define KR_WIDE __attribute__((target("avx512f,avx512vl,avx512dq,avx512bw"), noinline))
#endif
#endif

namespace kr::zen5 {

Features features() {
#if defined(KR_WIDE) && defined(_MSC_VER) && !defined(__clang__)
    int r[4];
    __cpuidex(r, 0, 0);
    if (r[0] < 7) return {};
    __cpuidex(r, 1, 0);
    if ((r[2] & 0x18000000) != 0x18000000 || (_xgetbv(0) & 0xe6) != 0xe6) return {};
    __cpuidex(r, 7, 0);
    const auto bits = static_cast<unsigned>(r[1]);
    return {bool(bits & (1u << 16)), bool(bits & (1u << 31)), bool(bits & (1u << 17)), bool(bits & (1u << 30))};
#elif defined(KR_WIDE)
    return {bool(__builtin_cpu_supports("avx512f")), bool(__builtin_cpu_supports("avx512vl")),
            bool(__builtin_cpu_supports("avx512dq")), bool(__builtin_cpu_supports("avx512bw"))};
#else
    return {};
#endif
}

std::vector<L3> probe_l3() {
    std::vector<L3> result;
#if defined(_WIN32)
    DWORD_PTR allowed{}, system_mask{};
    GROUP_AFFINITY group{};
    if (GetActiveProcessorGroupCount() != 1 || !GetProcessAffinityMask(GetCurrentProcess(), &allowed, &system_mask) ||
        !GetThreadGroupAffinity(GetCurrentThread(), &group)) return {};
    DWORD size = 0;
    GetLogicalProcessorInformationEx(RelationCache, nullptr, &size);
    std::vector<std::byte> data(size);
    using Entry = SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX;
    if (!size || !GetLogicalProcessorInformationEx(RelationCache, reinterpret_cast<Entry*>(data.data()), &size))
        return {};
    for (DWORD offset = 0; offset < size;) {
        const auto& entry = *reinterpret_cast<const Entry*>(data.data() + offset);
        const auto& cache = entry.Cache;
        const auto mask = cache.GroupMask.Mask & allowed & group.Mask;
        if (cache.Level == 3 && cache.GroupMask.Group == group.Group && mask)
            result.push_back({mask, cache.CacheSize});
        offset += entry.Size;
    }
#elif defined(__linux__)
    cpu_set_t allowed;
    if (sched_getaffinity(0, sizeof(allowed), &allowed)) return {};
    std::uint64_t seen = 0;
    for (unsigned cpu = 0; cpu < 64; ++cpu) {
        if (!CPU_ISSET(cpu, &allowed) || (seen & (1ULL << cpu))) continue;
        for (unsigned index = 0;; ++index) {
            const auto path = "/sys/devices/system/cpu/cpu" + std::to_string(cpu) + "/cache/index" +
                              std::to_string(index) + "/";
            unsigned level;
            if (!(std::ifstream(path + "level") >> level)) break;
            if (level != 3) continue;
            std::uint64_t kb;
            char unit;
            if (!(std::ifstream(path + "size") >> kb >> unit) || unit != 'K') break;
            std::ifstream list(path + "shared_cpu_list");
            unsigned first;
            std::uint64_t mask = 0;
            while (list >> first) {
                unsigned last = first;
                if (list.peek() == '-') list.ignore() >> last;
                for (unsigned i = first; i <= last && i < 64; ++i)
                    if (CPU_ISSET(i, &allowed)) mask |= 1ULL << i;
                if (list.get() != ',') break;
            }
            if (mask) result.push_back({mask, kb * 1024});
            seen |= mask;
            break;
        }
    }
#endif
    return result;
}

std::uint64_t affinity(std::span<const L3> caches, CcdWorkloadRole role) {
    L3 best{};
    std::uint64_t all = 0;
    for (const auto& c : caches) {
        all |= c.mask;
        if (c.mask && (c.bytes > best.bytes || (c.bytes == best.bytes && c.mask < best.mask))) best = c;
    }
    const auto other = all & ~best.mask;
    if (role == CcdWorkloadRole::AStarStraggler || role == CcdWorkloadRole::CoarseHeuristic || !other)
        return best.mask;
    return other;
}

namespace {
#ifdef KR_WIDE
bool use_wide(Kernel mode) {
    static const bool available = features().available();
    return mode != Kernel::Scalar && available;
}

KR_WIDE void wide_keys(const Neighbors& n, Keys& out) {
    const auto p = static_cast<long long>(n.pitch);
    const auto delta = _mm512_set_epi64(1 - p, -p, -1 - p, -1, p - 1, p, p + 1, 1);
    const auto nodes = _mm512_add_epi64(_mm512_set1_epi64(n.center), delta);
    const auto steps = _mm512_set_epi64(14, 10, 14, 10, 14, 10, 14, 10);
    const auto h = _mm512_maskz_cvtepu32_epi64(0xff, _mm256_loadu_si256(
        reinterpret_cast<const __m256i*>(n.heuristic.data())));
    const auto penalty = _mm512_maskz_cvtepu32_epi64(0xff, _mm256_loadu_si256(
        reinterpret_cast<const __m256i*>(n.penalty.data())));
    const auto g = _mm512_add_epi64(_mm512_set1_epi64(n.g), steps);
    const auto f = _mm512_add_epi64(g, _mm512_add_epi64(h, penalty));
    const auto valid = _mm512_mask_cmplt_epu64_mask(static_cast<__mmask8>(~n.blocked), f,
                                                    _mm512_set1_epi64(UINT32_MAX));
    const auto ids = _mm512_and_si512(nodes, _mm512_set1_epi64(UINT32_MAX));
    const auto keys = _mm512_or_si512(_mm512_maskz_slli_epi64(0xff, f, 32), ids);
    _mm512_storeu_si512(out.data(), _mm512_mask_mov_epi64(_mm512_set1_epi64(-1), valid, keys));
}

KR_WIDE void wide_boxes(const Bucket& b, Box q, Candidates& out) {
    auto m = _mm512_mask_cmple_epi32_mask(b.active, _mm512_loadu_si512(b.left.data()), _mm512_set1_epi32(q.right));
    m = _mm512_mask_cmpge_epi32_mask(m, _mm512_loadu_si512(b.right.data()), _mm512_set1_epi32(q.left));
    m = _mm512_mask_cmple_epi32_mask(m, _mm512_loadu_si512(b.bottom.data()), _mm512_set1_epi32(q.top));
    m = _mm512_mask_cmpge_epi32_mask(m, _mm512_loadu_si512(b.top.data()), _mm512_set1_epi32(q.bottom));
    _mm512_mask_compressstoreu_epi32(out.index.data(), m, _mm512_loadu_si512(b.index.data()));
    out.count = std::popcount(static_cast<unsigned>(m));
}

KR_WIDE void wide_yee(Field& field, const Field& coefficient, const Field& da, const Field& db) {
    const auto curl = _mm512_sub_pd(_mm512_loadu_pd(da.data()), _mm512_loadu_pd(db.data()));
    const auto step = _mm512_mul_pd(_mm512_loadu_pd(coefficient.data()), curl);
    _mm512_storeu_pd(field.data(), _mm512_add_pd(_mm512_loadu_pd(field.data()), step));
}
#endif
}  // namespace

Kernel evaluate(const Neighbors& n, Keys& out, [[maybe_unused]] Kernel mode) {
#ifdef KR_WIDE
    if (use_wide(mode)) {
        wide_keys(n, out);
        return Kernel::Avx512;
    }
#endif
    constexpr int dx[] = {1, 1, 0, -1, -1, -1, 0, 1};
    constexpr int dy[] = {0, 1, 1, 1, 0, -1, -1, -1};
    for (unsigned i = 0; i < 8; ++i) {
        const auto node = n.center + static_cast<unsigned>(dx[i]) + static_cast<unsigned>(dy[i]) * n.pitch;
        const std::uint64_t f = std::uint64_t(n.g) + (i % 2 ? 14 : 10) + n.penalty[i] + n.heuristic[i];
        out[i] = (n.blocked & (1u << i)) || f >= UINT32_MAX ? UINT64_MAX : (f << 32) | node;
    }
    return Kernel::Scalar;
}

Kernel compact(const Bucket& b, Box q, Candidates& out, [[maybe_unused]] Kernel mode) {
#ifdef KR_WIDE
    if (use_wide(mode)) {
        wide_boxes(b, q, out);
        return Kernel::Avx512;
    }
#endif
    out.count = 0;
    for (unsigned i = 0; i < 16; ++i)
        if ((b.active & (1u << i)) && b.left[i] <= q.right && b.right[i] >= q.left &&
            b.bottom[i] <= q.top && b.top[i] >= q.bottom)
            out.index[out.count++] = b.index[i];
    return Kernel::Scalar;
}

Kernel yee(Field& field, const Field& coefficient, const Field& da, const Field& db, [[maybe_unused]] Kernel mode) {
#ifdef KR_WIDE
    if (use_wide(mode)) {
        wide_yee(field, coefficient, da, db);
        return Kernel::Avx512;
    }
#endif
    for (std::size_t i = 0; i < field.size(); ++i) field[i] += coefficient[i] * (da[i] - db[i]);
    return Kernel::Scalar;
}

Slabs::Slabs(std::size_t requested_bytes, Admission admit) {
    const auto count = requested_bytes / bytes + (requested_bytes % bytes != 0);
    blocks_.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        unsigned long refusal = admit ? admit(i) : 0;
#if defined(_WIN32)
        if (!refusal) {
            const auto minimum = GetLargePageMinimum();
            if (minimum == bytes) {
                auto* p = VirtualAlloc(nullptr, bytes, MEM_RESERVE | MEM_COMMIT | MEM_LARGE_PAGES, PAGE_READWRITE);
                if (p) blocks_.emplace_back(static_cast<std::byte*>(p), [](std::byte* b) { VirtualFree(b, 0, MEM_RELEASE); });
                else refusal = GetLastError();
            } else {
                refusal = ERROR_NOT_SUPPORTED;
            }
        }
#elif defined(__linux__) && defined(MADV_COLLAPSE)
        if (!refusal) {
            // An accepted THP hint alone proves nothing. Require synchronous collapse.
            void* raw = mmap(nullptr, bytes * 2, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
            if (raw == MAP_FAILED) {
                refusal = errno;
            } else {
                const auto prefix = (bytes - reinterpret_cast<std::uintptr_t>(raw) % bytes) % bytes;
                auto* b = static_cast<std::byte*>(raw) + prefix;
                if (prefix) munmap(raw, prefix);
                munmap(b + bytes, bytes - prefix);
                Block slab(b, [](std::byte* p) { munmap(p, bytes); });
                *static_cast<volatile std::byte*>(b) = std::byte{};
                if (madvise(b, bytes, MADV_HUGEPAGE) || madvise(b, bytes, MADV_COLLAPSE)) refusal = errno;
                else blocks_.push_back(std::move(slab));
            }
        }
#else
        if (!refusal) refusal = ENOTSUP;  // No synchronous large-page API.
#endif
        if (refusal) {
            if (!stats_.first_refusal_code) stats_.first_refusal_code = refusal;
            auto* p = static_cast<std::byte*>(::operator new(bytes, std::align_val_t{bytes}));
            blocks_.emplace_back(p, [](std::byte* b) { ::operator delete(b, std::align_val_t{bytes}); });
            ++stats_.ordinary_fallback_slabs;
        } else {
            ++stats_.large_page_slabs;
        }
        ++stats_.total_slabs;
    }
}

}  // namespace kr::zen5
