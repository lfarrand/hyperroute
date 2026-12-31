// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/hip_wave_tables.hpp"

#include <hip/hip_runtime.h>

#include <algorithm>
#include <cstring>
#include <stdexcept>

namespace kr::hip_wave::detail {
namespace {

using I = std::int64_t;
using U = std::uint64_t;
using Wide = unsigned __int128;

// Fuse the occupancy and clearance reductions. Each lane owns one sample
// and visits each primitive once. No atomics or order-dependent rounding.
__global__ void build_cells(Grid g, const Copper* copper, unsigned count, Cell* cells, unsigned n) {
    const unsigned i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i >= n) return;
    const int l = i / (g.width * g.height);
    const I x = g.origin_x_nm + I(i % g.width) * g.pitch_nm;
    const I y = g.origin_y_nm + I(i / g.width % g.height) * g.pitch_nm;
    Cell cell;
    for (unsigned j = 0; j < count; ++j) {
        const Copper p = copper[j];
        if (l < p.first_layer || l > p.last_layer) continue;
        const I ax = x - p.ax, ay = y - p.ay, bx = x - p.bx, by = y - p.by;
        // Axis gaps to the box, also a cheap reject for capsules.
        const I dx = (ax > 0 && bx > 0) ? min(ax, bx) : max(I(0), min(-ax, -bx));
        const I dy = (ay > 0 && by > 0) ? min(ay, by) : max(I(0), min(-ay, -by));
        const U r = p.radius_nm;
        if (U(max(dx, dy)) > r + cell.distance_nm) continue;

        Wide squared = dx * dx + dy * dy;
        U scale = 1;
        if (p.kind == Kind::Segment) {
            const I vx = ax - bx, vy = ay - by;
            if (ax * vx + ay * vy <= 0) squared = ax * ax + ay * ay;
            else if (bx * vx + by * vy >= 0) squared = bx * bx + by * by;
            else {
                const I area = ax * by - ay * bx;
                const U mag = area < 0 ? -area : area;
                squared = Wide(mag) * mag;
                scale = vx * vx + vy * vy;
            }
        }
        if (squared <= Wide(r * r) * scale) {
            cell.flags |= static_cast<unsigned>(p.kind);
            ++cell.count;
            cell.distance_nm = 0;
        } else if (cell.distance_nm) {
            // Restore the integer square root from the high bit down.
            // No floating point division even for oblique segment projections.
            U root = 0;
            for (U bit = U(1) << 31; bit; bit >>= 1) {
                const U trial = root | bit;
                if (Wide(trial * trial) * scale <= squared) root = trial;
            }
            if (root - r < cell.distance_nm) cell.distance_nm = root - r;
        }
    }
    cells[i] = cell;
}

__global__ void gather(const Cell* cells, const Run* runs, unsigned count, Cell* packed) {
    for (unsigned j = blockIdx.x; j < count; j += gridDim.x) {
        const Run r = runs[j];
        for (unsigned k = threadIdx.x; k < r.count; k += blockDim.x)
            packed[r.packed_offset + k] = cells[r.first + k];
    }
}

void check(hipError_t status) {
    if (status != hipSuccess) throw std::runtime_error(std::string("HIP wave: ") + hipGetErrorString(status));
}

// Grow only after draining this slot. Retain capacity for successive queries.
template <class T, bool Pinned = false>
class Buffer {
    T* data_ = nullptr;
    std::size_t capacity_ = 0;

    void release() {
        if (!data_) return;
        if constexpr (Pinned) (void)hipHostFree(data_);
        else (void)hipFree(data_);
    }

public:
    Buffer() = default;
    Buffer(const Buffer&) = delete;
    Buffer& operator=(const Buffer&) = delete;
    ~Buffer() { release(); }

    T* get() const { return data_; }
    void reserve(std::size_t n) {
        if (n <= capacity_) return;
        T* next = nullptr;
        if constexpr (Pinned) check(hipHostMalloc(&next, n * sizeof(T)));
        else check(hipMalloc(&next, n * sizeof(T)));
        release();
        data_ = next;
        capacity_ = n;
    }
};

class HipSlot final : public DeviceSlot {
    hipStream_t stream_{};
    Buffer<Copper, true> upload_;
    Buffer<Copper> copper_;
    Buffer<Cell> cells_, packed_;
    Buffer<Run> plan_;
    Buffer<Run, true> host_plan_;
    Buffer<Cell, true> download_;

public:
    HipSlot() { check(hipStreamCreateWithFlags(&stream_, hipStreamNonBlocking)); }
    ~HipSlot() override {
        (void)hipStreamSynchronize(stream_);
        (void)hipStreamDestroy(stream_);
    }

    bool busy() const override {
        const auto status = hipStreamQuery(stream_);
        if (status == hipErrorNotReady) return true;
        check(status);
        return false;
    }

    void start(const FrozenWave& w, std::size_t n, Telemetry& stats) override {
        check(hipStreamSynchronize(stream_));
        const auto count = w.copper.size();
        cells_.reserve(n);
        if (count) {
            copper_.reserve(count);
            upload_.reserve(count);
            const auto bytes = count * sizeof(Copper);
            std::memcpy(upload_.get(), w.copper.data(), bytes);
            check(hipMemcpyAsync(copper_.get(), upload_.get(), bytes, hipMemcpyHostToDevice, stream_));
            stats.upload_bytes += bytes;
        }
        build_cells<<<(n + 255) / 256, 256, 0, stream_>>>(w.grid, copper_.get(), count, cells_.get(), n);
        check(hipGetLastError());
        stats.vram_resident = true;
    }

    void read(Readback& result, Telemetry& stats) override {
        const auto n = result.cells.size();
        const auto runs = result.runs.size();
        download_.reserve(n);
        const Cell* source = cells_.get() + result.runs.front().first;
        if (runs > 1) {
            plan_.reserve(runs);
            host_plan_.reserve(runs);
            packed_.reserve(n);
            const auto bytes = runs * sizeof(Run);
            std::memcpy(host_plan_.get(), result.runs.data(), bytes);
            check(hipMemcpyAsync(plan_.get(), host_plan_.get(), bytes, hipMemcpyHostToDevice, stream_));
            stats.upload_bytes += bytes;
            const auto blocks = std::min<std::size_t>(runs, 65535);
            gather<<<blocks, 128, 0, stream_>>>(cells_.get(), plan_.get(), runs, packed_.get());
            check(hipGetLastError());
            source = packed_.get();
        }
        result.readback_bytes = n * sizeof(Cell);
        check(hipMemcpyAsync(download_.get(), source, result.readback_bytes, hipMemcpyDeviceToHost, stream_));
        check(hipStreamSynchronize(stream_));
        std::memcpy(result.cells.data(), download_.get(), result.readback_bytes);
        stats.readback_bytes += result.readback_bytes;
        ++stats.transfers;
        if (result.readback_bytes == result.full_table_bytes) ++stats.full_table_copies;
    }
};

}  // namespace

std::unique_ptr<DeviceSlot> make_device_slot(Telemetry& stats) {
    int device = 0;
    hipDeviceProp_t prop{};
    check(hipGetDevice(&device));
    check(hipGetDeviceProperties(&prop, device));
    stats.device_name = std::string(prop.name) + " / " + prop.gcnArchName;
    stats.backend = Backend::Hip;
    return std::make_unique<HipSlot>();
}

}  // namespace kr::hip_wave::detail
