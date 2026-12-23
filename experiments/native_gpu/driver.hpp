// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include "kr/gpu_device.hpp"
#include <cstdint>

// Versioned module boundary. One owner, one outstanding batch. Staging memory belongs
// to the driver and stays valid until close. Host access resumes only after poll returns 1.
// Change the suffix of both symbols when a type here or in kr/gpu_device.hpp changes.
#define HR_GPU_PROBE_SYMBOL "hr_probe_gpu_v2"
#define HR_GPU_OPEN_SYMBOL "hr_open_gpu_v2"

namespace kr::gpu {
struct Cell { float history; std::uint32_t occupancy; };
static_assert(sizeof(Cell) == 8);
struct Queue {
    void* context{};
    Cell* input{};
    const float* output{};
    bool (*submit)(void*, std::uint32_t, float) noexcept {};
    int (*poll)(void*) noexcept {}; // 0 pending, 1 complete, -1 device error
    void (*close)(void*) noexcept {};
};
// The probe reads the device that open would use. It allocates nothing on it.
using Probe = bool (*)(Device*, char* reason, std::uint32_t reason_size) noexcept;
using Open = bool (*)(std::uint32_t capacity, const char* variant, Queue*, char* reason,
                      std::uint32_t reason_size) noexcept;
}
