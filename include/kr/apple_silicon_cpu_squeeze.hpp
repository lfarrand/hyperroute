// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/metal4_timeline_bvh_refit.hpp"

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace kr::cq {

// Exactly one writer per slot. Read totals after joining the wave.
struct alignas(128) WorkerSlot128 {
    std::uint64_t expansions = 0, pushes = 0, pops = 0;
    std::array<std::uint32_t, 26> frontier{};
};
static_assert(alignof(WorkerSlot128) == 128 && sizeof(WorkerSlot128) % 128 == 0);

unsigned performance_cores() noexcept;
unsigned wave_workers(unsigned jobs, unsigned requested = 0) noexcept;
// Called inside the worker. QoS is a scheduling hint, never an affinity mask.
bool set_wave_qos() noexcept;

enum class Kernel { automatic, scalar };
// Closed AABB broad phase. Expand each axis by gap, retaining layer matches.
std::vector<std::uint8_t> clearance_mask(Box query, std::span<const Box> boxes,
                                         std::uint32_t gap, Kernel = Kernel::automatic);
// OR one packed zone row into an equal-sized, non-overlapping destination.
void stamp_zone(std::span<std::uint8_t> row, std::span<const std::uint8_t> mask,
                Kernel = Kernel::automatic);

using Field = std::vector<double>;
// Row-major Schur update D - C X, with X = A^-1 B already solved.
// D is n by n, C is n by k and X is k by n.
Field schur(unsigned n, unsigned k, std::span<const double> d, std::span<const double> c,
            std::span<const double> x, Kernel = Kernel::automatic);
// One Jacobi sweep of the unit-spacing five-point Poisson stencil.
// Boundary samples are fixed. Input and right-hand side are row-major.
Field smooth(unsigned width, unsigned height, std::span<const double> input,
             std::span<const double> rhs, Kernel = Kernel::automatic);
} // namespace kr::cq
