// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
#include <array>
#include <cstdint>
#include <future>
#include <memory>
#include <string>
#include <vector>

namespace kr::gpu {
inline constexpr uint32_t wave_free = UINT32_MAX, wave_blocked = UINT32_MAX - 1;
inline constexpr uint64_t wave_infinity = UINT64_MAX;

// Layer-major, then y, then x. Packed GridRouter static_cell words (owner
// in bits 0..27, wire block in bit 28) and frozen exact or margin counts.
struct FrozenWave {
    uint32_t width, height, layers;
    std::vector<uint32_t> cells;
    std::vector<uint16_t> counts;
};
struct WaveSpan {
    int32_t dy, left, right;
};
struct WaveVia {
    uint32_t from, to, cost;
};
struct WaveTile {
    uint32_t layer, x, y, width, height;
};

struct WaveRequest {
    std::vector<WaveSpan> disk;
    // Per-class vertex_exact_conflict at empty centres. Own-stamp
    // correction of positive results remains with the router.
    std::vector<uint8_t> rim_conflict;
    // Forward static legality supplied by the router, including terminal
    // exemptions. Bits follow kDx/kDy (east, southeast, ...). Cost units
    // must round down. No history, bend, or occupancy charge.
    std::vector<uint8_t> directions;
    std::vector<std::array<uint32_t, 8>> costs;
    std::vector<WaveVia> vias;
    std::vector<uint32_t> goals;
    std::vector<WaveTile> tiles; // empty selects all, otherwise disjoint
};
struct WaveResult {
    std::string backend = "cpu", device_name = "host", reason;
    std::vector<uint32_t> indices, blocker;
    std::vector<uint16_t> occupancy;
    std::vector<uint64_t> distance;
    uint64_t table_bytes_read = 0, control_bytes_read = 0;
};

namespace detail {
struct WaveDevice {
    virtual ~WaveDevice() = default;
    virtual void run(unsigned slot, const WaveRequest&, WaveResult&) = 0;
};
} // namespace detail

// Single submitting thread. One immutable upload per instance, two
// independent slots. finish() waits only for the requested slot.
class HipWaveTables {
  public:
    explicit HipWaveTables(FrozenWave board, bool request_hip = true);
    HipWaveTables(const HipWaveTables&) = delete;
    HipWaveTables& operator=(const HipWaveTables&) = delete;
    void submit(unsigned slot, WaveRequest request);
    WaveResult finish(unsigned slot);

  private:
    FrozenWave board_;
    std::string reason_;
    std::unique_ptr<detail::WaveDevice> gpu_;
    std::array<std::future<WaveResult>, 2> jobs_; // join before releasing GPU and board
};
} // namespace kr::gpu
