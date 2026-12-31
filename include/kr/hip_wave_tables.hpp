// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace kr::hip_wave {

// Sample at (origin_x_nm + x * pitch_nm, origin_y_nm + y * pitch_nm).
// Like WaveRecord, cells are numbered (layer * height + y) * width + x.
struct Grid {
    int width, height, layers;
    std::int32_t pitch_nm, origin_x_nm = 0, origin_y_nm = 0;
};

enum class Kind : std::uint32_t { Segment = 1, Via = 2, Pad = 4, Zone = 8 };

// Closed geometry in nm. Segments are capsules, vias are disks (A == B).
// Pads and zones are axis-aligned boxes between A and B. A pad may add a
// rounding radius outside that box. Layer endpoints are inclusive.
struct Copper {
    Kind kind;
    int first_layer, last_layer;
    std::int32_t ax, ay, bx, by, radius_nm = 0;
};

// The grid has at most INT32_MAX nodes. Across all sample points and
// primitive endpoints, each axis may span at most INT32_MAX nm.
struct FrozenWave {
    std::uint64_t epoch, revision;
    Grid grid;
    std::vector<Copper> copper;
};

// Publish one immutable snapshot per change. The source returns the current
// snapshot for the requested wave, e.g. via an atomic shared_ptr load.
using Snapshot = std::shared_ptr<const FrozenWave>;
using Source = std::function<Snapshot()>;

struct Cell {
    std::uint32_t flags = 0, count = 0;  // OR of Kind bits and number of covering primitives
    // Floor of Euclidean clearance to copper. UINT32_MAX means an empty layer.
    // This is a geometric bound, distinct from the router's path cost to a goal.
    std::uint32_t distance_nm = UINT32_MAX;
    bool operator==(const Cell&) const = default;
};

// Inclusive WaveSearch window on one layer. Invalid windows are rejected.
struct TileRect {
    int layer, x0, y0, x1, y1;
};

struct Run {
    std::uint32_t first, count, packed_offset;
    bool operator==(const Run&) const = default;
};

// Sorted disjoint union. Each requested node appears once, in node order.
std::vector<Run> plan_tiles(Grid grid, std::span<const TileRect> tiles);
std::vector<Cell> cpu_reference(const FrozenWave& wave);

struct Parity {
    std::size_t mismatched_cells = 0;  // occupancy flags or count
    std::size_t distance_mismatches = 0, overestimated_cells = 0;
};
Parity verify(std::span<const Cell> reference, std::span<const Cell> actual);

enum class Backend { CpuFallback, Hip };

struct Telemetry {
    Backend backend = Backend::CpuFallback;
    std::string device_name;
    bool vram_resident = false;
    // The following counters are cumulative for both slots, including retries.
    std::uint64_t builds = 0, invalidations = 0, upload_bytes = 0;
    // Device to host only. Explicit full-grid requests count as full copies.
    std::uint64_t readback_bytes = 0, transfers = 0, full_table_copies = 0;
};

struct Readback {
    std::uint64_t epoch, revision;
    std::vector<Run> runs;
    std::vector<Cell> cells;
    std::size_t full_table_bytes, readback_bytes;  // For the accepted query only.
};

namespace detail {
// Compile the C++ unit with KR_ENABLE_HIP_WAVE_TABLES and link the HIP unit
// to enable device execution. No HIP headers are needed by callers.
struct DeviceSlot {
    virtual ~DeviceSlot() = default;
    virtual void start(const FrozenWave&, std::size_t cells, Telemetry&) = 0;
    virtual bool busy() const = 0;
    virtual void read(Readback&, Telemetry&) = 0;
};
std::unique_ptr<DeviceSlot> make_device_slot(Telemetry&);
}  // namespace detail

template <std::size_t Slots = 2>
class HipWaveTableRing;

// Single submitting CPU thread. GPU work continues after prefetch returns.
// Slot k % 2 can be reused after wave k has been consumed. A read checks
// publication again after completion and retries on replacement. Continuous
// churn or a device error throws instead of exposing an unchecked table.
template <>
class HipWaveTableRing<2> {
public:
    HipWaveTableRing();
    void prefetch(std::uint64_t wave, Snapshot state);
    bool busy(std::uint64_t wave) const;
    Readback read(std::uint64_t wave, const Source& current, std::span<const TileRect> tiles);
    const Telemetry& telemetry() const { return stats_; }

private:
    struct Slot {
        std::uint64_t wave = 0, epoch = 0, revision = 0;
        Snapshot state;
        std::vector<Cell> cpu;
        std::unique_ptr<detail::DeviceSlot> device;
        bool matches(std::uint64_t k, const Snapshot& s) const;
    };
    Telemetry stats_;
    Slot slots_[2];
};

}  // namespace kr::hip_wave
