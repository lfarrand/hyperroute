// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/gpu_capability.hpp"

#include <compare>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Item 202. Opt-in hardware parity checks, independent of the router and its default build.
namespace kr::scoped {

enum class Tier { CpuAuthoritative, AppleMetal, NvidiaCuda, AmdHipVulkan, IntelLevelZero };
std::string_view engine(Tier tier);

struct Adapter {
    Tier tier{};
    bool available{}, verified{}, discrete{};
    std::uint64_t calibration_ns{};  // for this workload, lower wins
};
struct Selection {
    Tier tier{};
    bool unavailable{};  // explicit engine request failed
};
Selection select(std::span<const Adapter> devices, std::string_view requested = {});

struct Probe {
    std::string name, driver, error;
    bool unified{}, apple7{}, apple8{}, apple9{}, raytracing{};
    std::size_t max_threads{}, shared_bytes{}, simd_width{}, max_buffer{};
    bool compute_ready{}, ray_ready{};
};
Probe probe();

// Nanometres. For conflicts use the closed AABB of a,b expanded by radius
// (half-width plus assigned clearance). For queries use the closed capsule.
// Contacts, including tangencies, count only across nets on a common layer.
struct Point { std::int32_t x, y; };
struct Segment {
    Point a, b;
    std::uint32_t radius, net, layers;
};
enum class Shape : std::uint32_t { Capsule, Zone };
struct Stamp {
    Point a, b;  // equal for a round pad, opposite corners for a closed zone box
    std::uint32_t radius, layers;  // radius applies only to capsules
    Shape shape = Shape::Capsule;
};
struct Grid {
    Point first{};  // cell centre
    std::uint32_t pitch = 1, width{}, height{};
};
struct Batch {
    std::span<const Segment> candidates{};
    Grid grid{};
    std::span<const Stamp> stamps{};
    std::span<const Segment> queries{}, copper{};
};

struct Pair {
    std::uint32_t u, v;
    friend auto operator<=>(const Pair&, const Pair&) = default;
};
using Pairs = std::vector<Pair>;
using Cells = std::vector<std::uint32_t>;
struct Answers {
    Pairs edges;  // u < v, lexicographic
    Cells cells;  // row-major, one bit per layer
    Pairs contacts;  // (query, copper), lexicographic
    friend bool operator==(const Answers&, const Answers&) = default;
};
struct Parity {
    std::size_t missed_edges{}, extra_edges{}, mismatched_cells{}, missed_pairs{};
    bool canonical = true;
    bool passed() const;
};
struct Trial {
    // A successful submission is still untrusted until finish() checks its class.
    bool graph{}, raster{}, traversal{};
    Pairs edges;
    Cells cells;
    Pairs candidates;  // Class B raw hit set, never used as a clearance decision
    std::string error;
};
struct Report {
    Answers answers;
    Parity parity;
    Tier graph{}, raster{}, traversal{};
    Pairs candidates;
    std::string error;
};

inline constexpr auto graph_class = gpu::ResultClass::Exact;
inline constexpr auto raster_class = gpu::ResultClass::Exact;
inline constexpr auto traversal_class = gpu::ResultClass::Filter;

// This validation path always computes the exhaustive oracle. A failed or
// unavailable workload keeps its CPU answer and cannot claim Metal provenance.
Answers reference(const Batch&);
Report finish(const Batch&, Trial);
// run(b) honours HR_GPU_ENGINE. The explicit overload takes an engine
// name or the empty string for automatic selection. Only the Metal module
// is implemented here. Build it with KR_ENABLE_METAL and Objective-C++ ARC.
Report run(const Batch&);
Report run(const Batch&, std::string_view requested);

namespace detail {
Trial dispatch(const Batch&);
}
}  // namespace kr::scoped
