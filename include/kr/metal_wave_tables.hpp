// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <new>
#include <string>
#include <vector>

namespace kr::wave_tables {

namespace detail {
// Allocate the final backing store before the caller fills the frozen wave.
void* allocate(std::size_t bytes);
void release(void* p) noexcept;
std::size_t page_bytes(std::size_t bytes);

template <class T>
struct PageAllocator {
    using value_type = T;
    PageAllocator() = default;
    template <class U>
    PageAllocator(const PageAllocator<U>&) noexcept {}
    T* allocate(std::size_t n) {
        if (n > SIZE_MAX / sizeof(T)) throw std::bad_array_new_length();
        return static_cast<T*>(detail::allocate(n * sizeof(T)));
    }
    void deallocate(T* p, std::size_t) noexcept { release(p); }
    bool operator==(const PageAllocator&) const = default;
};
}  // namespace detail

template <class T>
using SharedArray = std::vector<T, detail::PageAllocator<T>>;

enum class Kind : std::uint32_t { Segment = 1, Via = 2, Pad = 4, Zone = 8 };

// Signed 32-bit coordinates in nm. Segment is a closed capsule, via a disk at a,
// pad and zone closed rectangles with opposite corners a,b. Width adds a
// round stroke to each shape. The caller includes class margins in clearance.
// width + 2*clearance must fit uint32_t. Net -1 denotes unowned copper.
struct Copper {
    std::int32_t ax, ay, bx, by;
    std::uint32_t width, clearance, layers;
    std::int32_t net;
    Kind kind;
};

struct Grid {
    std::int32_t x0, y0;  // centre of the first cell
    std::uint32_t pitch, nx, ny, layers;
    bool operator==(const Grid&) const = default;
};

struct Stamp {
    std::uint64_t epoch, revision, wave;
    bool operator==(const Stamp&) const = default;
};

struct FrozenWave {
    Stamp stamp;
    Grid grid;
    SharedArray<Copper> copper;
    // Apply on the CPU before freezing a per-net snapshot.
    void exclude_net(std::int32_t net);
};

enum class Backend { CpuReference, Metal, CpuFallback };

struct Report {
    Backend backend = Backend::CpuReference;
    bool zero_copy_verified = false;
    std::size_t page_size_bytes = 0, aligned_bytes = 0;
    std::string device_name, reason;
};

// Item 209 order (layer * ny + y) * nx + x. Count is primitive multiplicity,
// distinct from the router's stamped net count. Distance bounds clearance to
// the nearest expanded obstacle in nm, not path cost to a goal. UINT32_MAX
// denotes unbounded clearance on an empty layer (also the largest finite gap).
struct Tables {
    Stamp stamp;
    Grid grid;
    SharedArray<std::uint32_t> count;
    SharedArray<std::uint16_t> occupancy;  // OR of Kind bits
    SharedArray<std::uint32_t> distance_nm;
    Report report;
};

Tables reference(const FrozenWave& wave);

struct Parity {
    std::size_t mismatched_cells = 0, distance_mismatches = 0, overestimated_cells = 0;
    bool ok() const { return !mismatched_cells && !distance_mismatches && !overestimated_cells; }
};

// Check equality and the stronger bound against the CPU's proven lower bound.
// Throws for a different wave, shape, or missing cells.
Parity compare(const Tables& cpu, const Tables& candidate);

namespace detail {
struct Command {
    virtual ~Command() = default;
    virtual bool wait(Report&) = 0;
};
std::unique_ptr<Command> submit(const FrozenWave&, Tables&, std::size_t byte_limit);
struct Slot;
}  // namespace detail

using Snapshot = std::shared_ptr<const FrozenWave>;

// One coordinating thread. Publish a fresh immutable snapshot on every edit,
// even when reusing a wave number. The source must return the same shared
// object until replaced (e.g. under the board lock). acquire samples again
// AFTER completion and retries on replacement. Returned tables belong to
// that snapshot only. No reader ever shares a writable slot with the GPU.
template <std::size_t Slots = 2>
class WaveTableRing {
    static_assert(Slots == 2);

public:
    // Per submission, including the rounded size of all four buffers.
    explicit WaveTableRing(std::size_t byte_limit = SIZE_MAX);
    ~WaveTableRing();
    void prefetch(Snapshot wave);
    Tables acquire(const std::function<Snapshot()>& current);
    std::size_t discarded() const { return discarded_; }

private:
    std::size_t byte_limit_, discarded_ = 0;
    std::array<std::unique_ptr<detail::Slot>, Slots> slots_;
};

extern template class WaveTableRing<2>;

}  // namespace kr::wave_tables
