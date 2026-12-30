// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

// Opt-in comparison backend. Build with the router's private src include path.
#include "exact_raster.hpp"

namespace kr::raster::amd {

enum class Fallback { None, Disabled, Unavailable, Budget, Geometry, DeviceError };

struct Options {
    bool enabled = true;
    std::size_t budget = SIZE_MAX;  // bytes of device scratch
    bool poison = false;            // test reuse with nonzero scratch before every launch
};

// One instance per thread and current HIP device. All calls are synchronous.
// last() describes the last completed operation. None means HIP produced the result.
class Backend {
public:
    explicit Backend(Options options = {}) : options_(options) {}
    ~Backend();
    Backend(const Backend&) = delete;
    Backend& operator=(const Backend&) = delete;

    Fallback last() const { return last_; }
    std::size_t reserved() const { return capacity_; }

    Mask static_build(Grid, std::span<const Shape> obstacles, double clearance);
    Mask make_raster_grid(Grid, const Shape& zone, Test boundary = Test::Ring);
    Islands flood_fill_zone_raster(int nx, int ny, std::span<const std::uint8_t> surviving);
    Table<std::uint64_t> squared_edt(int nx, int ny, std::span<const std::uint8_t> seeds);

private:
    struct Stamp {
        Params params;
        std::size_t offset;
    };
    Options options_;
    Fallback last_ = Fallback::Unavailable;
    void* scratch_ = nullptr;
    std::size_t capacity_ = 0;

    Mask masks(Grid, std::span<const Shape>, Test, double);
    Fallback prepare(std::size_t bytes);
    Fallback hip_masks(std::span<const Stamp>, std::span<const Point>, Mask&);
    Fallback hip_labels(int, std::span<const std::uint8_t>, Islands&);
    Fallback hip_edt(int, int, std::span<const std::uint8_t>, Table<std::uint64_t>&);
};
}  // namespace kr::raster::amd
