// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include "kr/gpu_capability.hpp"
#ifdef KR_NATIVE_GPU_PROFILE
#include <chrono>
#include <cstdint>
#endif

namespace kr::gpu {
struct HostProfile {
    Report report;  // the device, its flags and the variant of each workload, in every native build
#ifdef KR_NATIVE_GPU_PROFILE
    // Host intervals are disjoint. report_phase() clears them.
    using Clock = std::chrono::steady_clock;
    using Duration = Clock::duration;
    Duration open{}, pack{}, submit{}, poll{};
    std::uint64_t polls{}, eligible{}, busy{}, cells{}, ready_windows{};
    std::uint64_t previous_submitted{}, previous_consumed{};
#endif
};
}
