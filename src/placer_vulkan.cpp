// SPDX-License-Identifier: AGPL-3.0-or-later
#include "kr/placer_vulkan.hpp"
#include "gpu_placer_internal.hpp"

#include <algorithm>
#include <cstddef>
#include <stdexcept>

#ifdef KR_GPU_PLACER
#include <vulkan/vulkan_raii.hpp>
#endif

namespace kr {
namespace {

constexpr unsigned lanes = 64;
constexpr unsigned density_bytes = 16 * 16 * 2 * sizeof(float);
constexpr unsigned discrete = 2;  // VkPhysicalDeviceType
static_assert(offsetof(grid_placement::Step, input) == 4 && offsetof(grid_placement::Step, output) == 8);
static_assert(offsetof(grid_placement::Step, gamma) == 12 && offsetof(grid_placement::Step, width) == 24);

#ifdef KR_GPU_PLACER
static_assert(discrete == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU);

// The same generated initializer goes into the pipeline in gpu_placer.cpp.
constexpr std::uint32_t shader[] =
#include "placer_density.inc"
;

std::vector<VulkanPlacerDevice> enumerate() {
    vk::raii::Context context;
    auto instance = context.createInstance(vk::InstanceCreateInfo{});
    std::vector<VulkanPlacerDevice> devices;
    for (const auto& device : instance.enumeratePhysicalDevices()) {
        const auto p = device.getProperties();
        const auto& l = p.limits;
        const auto queues = device.getQueueFamilyProperties();
        const bool compute = std::any_of(queues.begin(), queues.end(), [](const auto& q) {
            return q.queueCount && (q.queueFlags & vk::QueueFlagBits::eCompute);
        });
        devices.push_back({p.deviceName.data(), p.driverVersion, p.apiVersion, p.vendorID,
                           p.deviceID, static_cast<unsigned>(p.deviceType), compute,
                           l.maxStorageBufferRange, l.maxPushConstantsSize, l.maxComputeSharedMemorySize,
                           l.maxComputeWorkGroupCount[0], l.maxComputeWorkGroupSize[0],
                           l.maxComputeWorkGroupInvocations});
    }
    return devices;
}
#endif

}  // namespace

std::optional<VulkanPlacerDevice> select_placer_device(
    std::span<const VulkanPlacerDevice> devices, std::string_view substring,
    std::uint64_t bytes, unsigned starts) {
    std::optional<VulkanPlacerDevice> best;
    for (const auto& d : devices) {
        if (d.deviceType != discrete || !d.compute_queue || d.deviceName.empty() ||
            d.deviceName.find(substring) == std::string::npos || bytes > d.storage_bytes ||
            d.push_bytes < sizeof(grid_placement::Step) || d.shared_bytes < density_bytes ||
            d.groups_x < starts || d.size_x < lanes || d.invocations < lanes) continue;
        // The existing backend identifies an adapter by name. A duplicate
        // could send the dispatch to a different device from the one reported.
        if (std::count_if(devices.begin(), devices.end(), [&](const auto& other) {
                return other.deviceName == d.deviceName;
            }) != 1) continue;
        if (!best || d.deviceName < best->deviceName) best = d;
    }
    return best;
}

bool placer_shader_layout(std::span<const std::uint32_t> words) {
    if (words.size() < 5 || words[0] != 0x07230203 || words[1] != 0x00010000 || words[4]) return false;
    words = words.subspan(5);
    bool local_size = false;
    while (!words.empty()) {
        const auto count = words.front() >> 16;
        if (!count || count > words.size()) return false;
        // OpExecutionMode <entry> LocalSize 64 1 1
        if ((words.front() & 0xffff) == 16 && count == 6 && words[2] == 17)
            local_size = words[3] == lanes && words[4] == 1 && words[5] == 1;
        words = words.subspan(count);
    }
    return local_size;
}

VulkanPlacement place_board_vulkan(const PlacerBoard& board, const FloorplanSpec& floorplan,
                                    const GpuPlacerOptions& options, const PlacerRouteScorer& scorer) {
    auto grid = options;
    auto cpu = [&](const std::string& reason) {
        grid.cpu_reference = true;
        auto result = place_board_gpu(board, floorplan, grid, scorer);
        result.fallback_reason = reason;
        return VulkanPlacement{std::move(result), std::nullopt};
    };
    if (grid.cpu_reference) return cpu({});
#ifdef KR_GPU_PLACER
    if (!placer_shader_layout(shader)) return cpu("Unexpected grid shader layout.");
    // Same upper bound as prepare(): two shape records, two position banks
    // and at most one pin and one link per pad.
    std::uint64_t records = board.parts.size() * (2ULL + 2ULL * grid.starts);
    for (const auto& part : board.parts) records += 2ULL * part.pins.size();
    std::optional<VulkanPlacerDevice> adapter;
    try {
        adapter = select_placer_device(enumerate(), grid.device,
                                       records * sizeof(grid_placement::Record), grid.starts);
    } catch (const std::runtime_error& e) {
        return cpu(e.what());
    }
    if (!adapter) return cpu("No matching discrete Vulkan grid device with a unique name.");
    grid.device = adapter->deviceName;
    // One submission, alternating input/output banks and a compute barrier
    // after each dispatch. The shared host legalizes and scores every start.
    auto result = place_board_gpu(board, floorplan, grid, scorer);
    if (result.variant != "vulkan-grid-lse") adapter.reset();
    return {std::move(result), std::move(adapter)};
#else
    return cpu("Vulkan placement is disabled in this build.");
#endif
}

std::string VulkanPlacement::to_json() const {
    auto json = placement.to_json();
    if (!adapter) return json;
    const auto& d = *adapter;
    constexpr char hex[] = "0123456789abcdef";
    std::string name;
    for (unsigned char c : d.deviceName) {
        if (c < 32 || c == '"' || c == '\\') {
            name += "\\u00";
            name += hex[c >> 4];
            name += hex[c & 15];
        } else {
            name += static_cast<char>(c);
        }
    }
    json.pop_back();
    return json + ",\"deviceName\":\"" + name + "\"" +
           ",\"driverVersion\":" + std::to_string(d.driverVersion) +
           ",\"apiVersion\":" + std::to_string(d.apiVersion) +
           ",\"vendorID\":" + std::to_string(d.vendorID) +
           ",\"deviceID\":" + std::to_string(d.deviceID) +
           ",\"deviceType\":" + std::to_string(d.deviceType) + "}";
}

}  // namespace kr
