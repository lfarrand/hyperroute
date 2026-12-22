// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <chrono>
#include <cstdint>

namespace kr::gpu {
// Only instantiated in a separate profiling build. Host intervals are disjoint.
struct HostProfile {
    using Clock = std::chrono::steady_clock;
    using Duration = Clock::duration;
    Duration open{}, pack{}, submit{}, poll{};
    std::uint64_t polls{}, eligible{}, busy{}, cells{}, ready_windows{};
    std::uint64_t previous_submitted{}, previous_consumed{};
};
}
