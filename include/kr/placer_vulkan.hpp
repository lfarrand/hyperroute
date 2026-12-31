// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "kr/gpu_placer.hpp"

#include <cstdint>
#include <span>
#include <string_view>

namespace kr {

// Raw Vulkan properties. No SDK or loader is needed for CPU builds.
struct VulkanPlacerDevice {
    std::string deviceName;
    std::uint32_t driverVersion{}, apiVersion{}, vendorID{}, deviceID{}, deviceType{};
    bool compute_queue{};
    std::uint32_t storage_bytes{}, push_bytes{}, shared_bytes{}, groups_x{}, size_x{}, invocations{};
};

// Return a unique exact name usable by the grid backend. Never select integrated
// graphics, even when the substring matches only that device.
std::optional<VulkanPlacerDevice> select_placer_device(
    std::span<const VulkanPlacerDevice> devices, std::string_view substring,
    std::uint64_t bytes, unsigned starts);

// Check the SPIR-V header and compute group size. Run spirv-val at build time
// for full validation of the module before generating placer_density.inc.
bool placer_shader_layout(std::span<const std::uint32_t> words);

struct VulkanPlacement {
    GpuPlacerResult placement;
    std::optional<VulkanPlacerDevice> adapter;  // Empty on fallback or refusal.
    std::string to_json() const;
};

// options.device is a case-sensitive substring here. The underlying grid
// backend accepts only the full name. Require adapter and placement.board for a live result.
VulkanPlacement place_board_vulkan(const PlacerBoard& board, const FloorplanSpec& floorplan,
                                    const GpuPlacerOptions& options, const PlacerRouteScorer& scorer);

}  // namespace kr
