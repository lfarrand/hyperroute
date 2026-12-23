// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Plan item 210: what a GPU module says about its device. This header crosses the module
// boundary and the vendor compilers read it, so it holds plain C++17 types only.

#include <cstdint>
#include <string_view>

namespace kr::gpu {

// A vendor API cannot answer every question. Unknown never permits a variant.
enum class Flag : std::uint8_t { Unknown, No, Yes };
constexpr Flag flag(bool value) { return value ? Flag::Yes : Flag::No; }

struct Capabilities {
    Flag unified_memory{};       // the CPU and the GPU use the same pages
    Flag ray_traversal{};        // traversal in hardware, not an API that emulates it
    Flag int64{};
    Flag atomics64{};            // add and compare-exchange too, not only minimum and maximum
    Flag float64{};
    Flag conservative_raster{};
    Flag watchdog{};             // the system stops a kernel that runs too long
    std::uint32_t watchdog_ms{};       // 0: the limit is not known
    std::uint64_t max_buffer_bytes{};  // 0: not known. HIP and CUDA state no limit: the device memory.
};

struct Device {
    char name[256]{};
    char driver[128]{};
    Capabilities flags;
};

// HIP has no query for ray hardware. RDNA2 (gfx103x) and later have it. CDNA (gfx9) does not.
constexpr Flag amd_ray_traversal(std::string_view arch) {
    const auto has = [arch](std::string_view prefix) { return arch.substr(0, prefix.size()) == prefix; };
    if (has("gfx103") || has("gfx11") || has("gfx12")) return Flag::Yes;
    if (has("gfx101") || has("gfx9") || has("gfx8")) return Flag::No;
    return Flag::Unknown;
}

}  // namespace kr::gpu
