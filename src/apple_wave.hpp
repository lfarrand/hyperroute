// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <algorithm>
#include <cstddef>
#include <thread>

#if defined(KR_APPLE_CPU_TRIAL) && defined(__APPLE__) && defined(__aarch64__)
#include "kr/apple_silicon_cpu_squeeze.hpp"
#endif

namespace kr::detail {
#if defined(__aarch64__) || defined(_M_ARM64)
inline constexpr std::size_t KR_CACHE_LINE_SIZE = 128;
#else
inline constexpr std::size_t KR_CACHE_LINE_SIZE = 64;
#endif

#ifdef KR_APPLE_CPU_TRIAL
inline constexpr std::size_t wave_line = KR_CACHE_LINE_SIZE;
#else
inline constexpr std::size_t wave_line = 64;
#endif

#if defined(KR_APPLE_CPU_TRIAL) && defined(__APPLE__) && defined(__aarch64__)

// Read the core count once. The caller can still set an explicit thread count.
inline int default_wave_threads() {
    static const int cores = static_cast<int>(cq::performance_cores());
    return cores;
}

// Only change the priority of threads that the pool owns.
inline void start_wave_worker() { cq::set_wave_qos(); }
#else
inline int default_wave_threads() { return static_cast<int>(std::max(1u, std::thread::hardware_concurrency())); }
inline void start_wave_worker() {}
#endif
}  // namespace kr::detail
