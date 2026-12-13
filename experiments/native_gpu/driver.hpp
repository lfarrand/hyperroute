// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <cstdint>

// Versioned module boundary. One owner, one outstanding batch. Staging memory belongs
// to the driver and stays valid until close. Host access resumes only after poll returns 1.
namespace kr::gpu {
struct Cell { float history; std::uint32_t occupancy; };
static_assert(sizeof(Cell) == 8);
struct Queue {
    void* context{};
    Cell* input{};
    const float* output{};
    char device[256]{};
    bool integrated{};
    bool (*submit)(void*, std::uint32_t, float) noexcept {};
    int (*poll)(void*) noexcept {}; // 0 pending, 1 complete, -1 device error
    void (*close)(void*) noexcept {};
};
using Open = bool (*)(std::uint32_t capacity, Queue*, char* reason, std::uint32_t reason_size) noexcept;
}
