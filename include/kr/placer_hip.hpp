// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "kr/gpu_placer.hpp"

#include <span>

namespace kr::hip_placer {

struct Device {
    int ordinal;
    std::string device_name;
    std::string gcnArchName;
    bool integrated;
    std::uint64_t totalGlobalMem;
    int multiProcessorCount;
    int wave_size;
    int driver;
};

// The selected HIP ordinal need not be the index in this list.
std::optional<Device> select_device(std::span<const Device> devices, std::string_view name = {});

struct Result : GpuPlacerResult {
    std::optional<Device> adapter;
};

// Class C advice. Call from the one-round grid path after its copper pour and
// automatic plane checks. PlacerBoard itself has no zone or generation flags.
// options.device is a case-sensitive name substring. cpu_reference bypasses HIP.
Result place(const PlacerBoard& board, const FloorplanSpec& floorplan,
             const GpuPlacerOptions& options, const PlacerRouteScorer& scorer);

}  // namespace kr::hip_placer
