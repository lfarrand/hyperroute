// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/fdtd_accel.hpp"
#include "kr/spice_gpu.hpp"

#include <memory>

namespace kr::gpu::qual {

// Standalone qualification only. No changes to automatic backend selection.
struct IntelDevice {
    Device device{};
    std::uint32_t id{}, driver{}, subgroup{};
    bool storage8{};
    std::vector<std::uint64_t> heaps;
};

IntelDevice probe_intel(std::string_view requested);
inline constexpr std::string_view unsupported = "shaderFloat64_unsupported";

// Require a matching live dispatch or an explicit FP64 refusal. A missing
// module, missing board or unrelated solver failure must fail qualification.
std::string_view check_spice(const Device&, const SpiceWaveforms&);
std::string_view check_field(const Device&, const FdtdProfile&, bool dispatched);

// Report the original backend status separately from the returned samples.
template<class T> struct Qualified {
    T result;
    std::string_view refusal;
};
// Item 405 fixed 1 ps ramp, probes 1 and 2. Keep native LDL^T replay
// available for comparison with the explicitly requested sparse LU path.
using Voltages = std::vector<std::vector<double>>;
struct Ladder {
    SpiceWaveforms native;
    Qualified<Voltages> output;
};
Ladder ladder(const Device&, unsigned nodes);
Qualified<FdtdResult> field(const Device&, const FieldMesh&, const FdtdRequest&, bool separate);
Qualified<FdtdReflection> port(const Device&, const FieldMesh&, const FdtdRequest&, const FdtdPort&, bool separate);

struct Placement {
    std::string pcb, report;
};
Placement place_and_route(const Device&, const std::string& board, std::string_view floorplan = {});

// Optional CUDA translation unit. Plane indices use component * nodes + node.
// Mur replaces an inactive tangential E wall, with one active inward neighbour.
// ratio = (wave_speed * dt - spacing) / (wave_speed * dt + spacing).
struct MurWall {
    std::size_t wall, inward;
    double ratio;
};
std::unique_ptr<detail::FieldKernel> cuda_yee(std::size_t nodes, bool separate,
                                              std::span<const MurWall> walls = {});

}  // namespace kr::gpu::qual
