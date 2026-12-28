// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gpu_capability.hpp"

#include <array>
#ifdef KR_SPICE_VULKAN
#include <vulkan/vulkan.h>
#endif

namespace kr::gpu {
namespace {

// One batch of the price module: 65,536 cells of 8 bytes.
constexpr Requirements kPriceBatch{.buffer_bytes = 65536 * 8};
constexpr Requirements kSharedPriceBatch{.unified_memory = true, .buffer_bytes = 65536 * 8};

constexpr std::array kPriceVariants{
    Variant{"metal-shared", "metal", kSharedPriceBatch},
    Variant{"hip-staged", "hip", kPriceBatch},
    Variant{"hip-mapped", "hip", kPriceBatch},
    Variant{"cuda-staged", "cuda", kPriceBatch},
    Variant{"level-zero-staged", "level-zero", kPriceBatch},
};

constexpr std::array kTransientVariants{
    Variant{"vulkan-fp64", "vulkan", {.float64 = true}},
    Variant{"cuda-cudss", "cuda", {.float64 = true}},
};

constexpr std::array kWorkloads{
    // Binary32 values that the search uses directly. They are in class A only because the class
    // test compares each bit with the CPU.
    Workload{"cell_prices", ResultClass::Exact, kPriceVariants},
    Workload{"track_clearance_rays", ResultClass::Filter, {}},  // bench/gridless_rt
    Workload{"conflict_mis", ResultClass::Advice, {}},          // gpu_mis
    Workload{"pex_transient", ResultClass::Analysis, kTransientVariants},
    Workload{"bga_escape", ResultClass::Advice, {}},            // gpu_bga_escape
};

}  // namespace

#ifdef KR_SPICE_VULKAN
Capabilities vulkan_spice_capabilities(VkPhysicalDevice device) {
    VkPhysicalDeviceFeatures features{};
    VkPhysicalDeviceProperties properties{};
    vkGetPhysicalDeviceFeatures(device, &features);
    vkGetPhysicalDeviceProperties(device, &properties);
    Capabilities flags;
    flags.float64 = flag(features.shaderFloat64 == VK_TRUE);
    flags.max_buffer_bytes = properties.limits.maxStorageBufferRange;
    return flags;
}
#endif

std::span<const Workload> workloads() { return kWorkloads; }
const Workload& cell_prices() { return kWorkloads.front(); }

std::string missing_flags(const Requirements& needs, const Capabilities& has) {
    std::string missing;
    const auto add = [&missing](std::string_view name) {
        missing += missing.empty() ? "needs " : ", ";
        missing += name;
    };
    const auto check = [&add](bool need, Flag value, std::string_view name) {
        if (need && value != Flag::Yes) add(name);
    };
    check(needs.unified_memory, has.unified_memory, "unified_memory");
    check(needs.ray_traversal, has.ray_traversal, "ray_traversal");
    check(needs.int64, has.int64, "int64");
    check(needs.atomics64, has.atomics64, "atomics64");
    check(needs.float64, has.float64, "float64");
    check(needs.conservative_raster, has.conservative_raster, "conservative_raster");
    if (has.max_buffer_bytes < needs.buffer_bytes) add("a buffer of " + std::to_string(needs.buffer_bytes) + " bytes");
    return missing;
}

WorkloadReport select_variant(const Workload& workload, std::string_view engine, const Capabilities& flags,
                              std::string_view forced, const std::function<Trial(const Variant&)>& run) {
    WorkloadReport report;
    report.name = workload.name;
    report.result_class = workload.result_class;
    std::optional<double> best;
    int permitted = 0;
    for (const Variant& variant : workload.variants) {
        if (variant.engine != engine) continue;
        auto& row = report.variants.emplace_back();
        row.name = variant.name;
        if (!forced.empty() && variant.name != forced) {
            row.reason = "a different variant is forced";
            continue;
        }
        row.reason = missing_flags(variant.needs, flags);
        if (!row.reason.empty()) continue;
        const Trial trial = run(variant);
        row.class_test = trial.class_test;
        row.reason = trial.failure;
        if (row.reason.empty() && !trial.class_test.value_or(false)) row.reason = "the class test did not pass";
        if (!row.reason.empty()) continue;
        row.permitted = true;
        row.calibration_us = trial.microseconds;
        ++permitted;
        if (!best || trial.microseconds < *best) {
            best = trial.microseconds;
            report.variant = variant.name;
        }
    }
    if (permitted) report.selection = !forced.empty() ? "forced" : permitted == 1 ? "only" : "fastest";
    return report;
}

}  // namespace kr::gpu
