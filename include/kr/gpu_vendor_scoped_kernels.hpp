// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/exact_geometry.hpp"
#include "kr/gpu_capability.hpp"

#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace kr::gpu::scoped {

// Item 202. One probe per device, driver and API. A module supplies positive
// evidence for each workload separately. No GPU module is enabled by default.
enum class Vendor { Unknown, Nvidia, Intel, Amd, Apple };
enum class Tier { CpuAuthoritative, NvidiaCuda, IntelLevelZero, VulkanSubgroup, AmdHipVulkan, AppleMetal };
enum class Traversal { None, Optix, VulkanRayQuery, HipRt, MetalRayTracing };
enum class Solver { Cpu, CuDss, OneMklPardiso, RocSolver, AccelerateSparse };
enum class Kernel : std::uint32_t { Adjacency, Raster, Broadphase };
constexpr ResultClass result_class(Kernel k) {
    return k == Kernel::Broadphase ? ResultClass::Filter : ResultClass::Exact;
}

struct Evidence {
    bool passed = false;
    std::uint64_t calibration_ns = 0;
    std::uint32_t dispatch_bound_ms = 0; // worst case for the permitted batch
};

struct Probe {
    Vendor vendor{};
    Tier tier{};
    Device device{};
    std::string_view id; // stable adapter id, unique within this API
    bool enabled = false, runtime = false, discrete = false;
    unsigned lanes = 0, sm = 0;
    bool ballot = false, shuffle = false, arithmetic = false, vulkan12 = false;
    bool ray_api = false, solver_library = false, bytes_no_copy = false;
    std::array<Evidence, 3> evidence{};
};

struct Selection {
    Kernel kernel{};
    Tier tier{};
    std::string_view id;
    Traversal traversal{}; // capability only, never authority to accept a pair
    Solver solver{};
    bool bytes_no_copy = false;
    bool unavailable = false; // a forced engine could not be opened
};

// Pass HR_GPU_ENGINE or an empty string for automatic selection.
Selection select(std::span<const Probe> probes, Kernel kernel, std::string_view engine = {});

// Shared wire format for CUDA and std430. A box has opposite corners a,b.
// A segment has round caps. A circular pad is a zero-length segment.
// All distances are nm. Touch counts. Each bit denotes one copper layer.
enum class Kind : std::uint32_t { Segment, Box };
struct alignas(8) Shape {
    exact::Point a, b;
    std::uint32_t net = 0, layers = 0, radius = 0, clearance = 0;
    Kind kind = Kind::Segment;
    std::uint32_t reserved = 0;
};
struct Grid {
    exact::Point first; // centre of cell (0,0)
    std::uint32_t pitch = 1, width = 0, height = 0;
};
struct Pair {
    std::uint32_t u, v; // indices in the frozen input, u < v
    friend auto operator<=>(const Pair&, const Pair&) = default;
};
using Pairs = std::vector<Pair>;
using Raster = std::vector<std::uint32_t>; // row-major layer masks

// Class A. Adjacency compares AABBs with both radii and the larger clearance.
// Class B. The exact CPU test compares filled shapes at the same separation.
// Both exclude equal nets and disjoint layers. Raster ignores clearance.
Pairs adjacency(std::span<const Shape> shapes);
Pairs exact_pairs(std::span<const Shape> shapes);
Raster raster(std::span<const Shape> shapes, Grid grid);

enum class Status { Cpu, Verified, SubmissionFailed, CompletionFailed, InvalidTrace, Mismatch };
template <typename T> struct Result {
    T value;
    Tier used = Tier::CpuAuthoritative;
    Status status = Status::Cpu;
    std::size_t missed = 0;
};

// Conformance always computes an independent CPU answer. Only Completed
// permits reading a trace. A filter may return duplicates or unordered hits.
enum class Completion { SubmissionFailed, CompletionFailed, Completed };
Result<Pairs> verify_pairs(Selection selected, Kernel kernel, std::span<const Shape> shapes, Completion completion,
                           Pairs trace);
Result<Raster> verify_raster(Selection selected, std::span<const Shape> shapes, Grid grid, Completion completion,
                             Raster trace);

// Binding 0 = Shape[], binding 1 = uint[]. CUDA arguments are those two
// pointers and Params by value. Vulkan uses Params as push constants.
// Pair groups write count followed by sorted v indices in 129-word records.
// Groups are in row order, one per 128 columns. Raster groups write 32 cells.
// Split a launch at group boundaries using first_group and rebind the output
// to the corresponding slice. No pre-clear or cross-group atomics required.
struct Params {
    exact::Point first;
    std::uint32_t pitch, width, cells, count;
    Kernel kernel;
    std::uint32_t first_group;
};
static_assert(sizeof(Shape) == 56 && offsetof(Shape, net) == 32 && offsetof(Shape, kind) == 48);
static_assert(sizeof(Params) == 40 && offsetof(Params, pitch) == 16 && offsetof(Params, kernel) == 32);

struct Launch {
    std::string_view source, entry;
    Params params;
    std::uint32_t groups, words;
    static constexpr unsigned threads = 128;
};

// Only the two modules in this lane have descriptors. No descriptor means
// use the CPU, including for a raster outside the device's exact domain.
std::optional<Launch> describe(Tier tier, Kernel kernel, std::span<const Shape> shapes, Grid grid = {});
std::optional<Pairs> unpack(std::span<const std::uint32_t> records, std::uint32_t count);

} // namespace kr::gpu::scoped
