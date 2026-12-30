// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/hip_explain_unrouted.hpp"

#include <hip/hip_runtime.h>

#include <limits>
#include <new>

namespace kr::hip_explain::detail {
namespace {

constexpr unsigned frozen = 1, bare = 2, copper_contact = 4, static_contact = 8;

__host__ __device__ int global_index(ExplainWindow grid, Window w, int i) {
    const int y = i / w.size.columns;
    return (w.layer + y / w.size.rows) * (grid.rows * grid.columns) +
           (w.y + y % w.size.rows) * grid.columns + w.x + i % w.size.columns;
}

constexpr unsigned threads = 128;

struct Summary {
    Status status;
    int bottleneck;
};

__device__ int first_contact(const Cell* board, int a, int b) {
    if (a < 0) return b;
    if (b < 0) return a;
    const Cell left = board[a], right = board[b];
    if (left.net_id != right.net_id) return left.net_id < right.net_id ? a : b;
    if (left.obstacle_id != right.obstacle_id) return left.obstacle_id < right.obstacle_id ? a : b;
    return a < b ? a : b;
}

// One block per search. Even and odd checkerboard cells alternate: every
// neighbour read refers to the other colour, and each cell has one writer.
// The low two bits propagate independently. The high bits identify the
// boundary of each source component and never propagate to neighbours.
__global__ void explain_windows(const Cell* board, ExplainWindow grid, const Window* jobs,
                                unsigned char* storage, Summary* summaries) {
    const Window w = jobs[blockIdx.x];
    const int width = w.size.columns, plane = width * w.size.rows, n = plane * w.size.layers;
    auto* marks = storage + static_cast<std::size_t>(blockIdx.x) * n;
    for (unsigned i = threadIdx.x; i < static_cast<unsigned>(n); i += blockDim.x) marks[i] = 0;
    __syncthreads();

    int changed;
    do {
        changed = 0;
        for (int colour = 0; colour < 2; ++colour) {
            for (unsigned k = threadIdx.x; k < static_cast<unsigned>(n); k += blockDim.x) {
                const int i = static_cast<int>(k);
                const int x = i % width, y = (i / width) % w.size.rows, z = i / plane;
                if (((x ^ y ^ z) & 1) != colour) continue;
                unsigned reach = i == w.source ? frozen | bare : 0;
                if (x > 0) reach |= marks[i - 1];
                if (x + 1 < width) reach |= marks[i + 1];
                if (y > 0) reach |= marks[i - width];
                if (y + 1 < w.size.rows) reach |= marks[i + width];
                if (z > 0) reach |= marks[i - plane];
                if (z + 1 < w.size.layers) reach |= marks[i + plane];
                reach &= frozen | bare;
                if (!reach) continue;
                const Cell cell = board[global_index(grid, w, i)];
                const bool copper = cell.object == Object::Copper;
                const bool own = (copper || cell.object == Object::Pad) && cell.net_id == w.net_id;
                unsigned next = reach;
                if (!own && cell.object != Object::Empty) {
                    next = copper ? ((reach & bare) | ((reach & frozen) ? copper_contact : 0))
                                  : static_contact;
                }
                if (next != marks[i]) {
                    marks[i] = static_cast<unsigned char>(next);
                    changed = 1;
                }
            }
            __syncthreads();
        }
    } while (__syncthreads_or(changed));

    const unsigned target = marks[w.target];
    const Status result = (target & frozen) ? Status::Reachable :
                          (target & bare) ? Status::BlockedByOtherNets : Status::Static;
    if (result == Status::Reachable) {
        if (threadIdx.x == 0) summaries[blockIdx.x] = {result, global_index(grid, w, w.source)};
        return;
    }
    // Finish all target reads before replacing the private marks by the contact mask.
    __syncthreads();
    const unsigned filter = result == Status::Static ? static_contact : copper_contact;
    int best = -1;
    for (unsigned i = threadIdx.x; i < static_cast<unsigned>(n); i += blockDim.x) {
        marks[i] = (marks[i] & filter) != 0;
        if (marks[i]) best = first_contact(board, best, global_index(grid, w, i));
    }
    // The minimum is independent of which lane first reached an obstacle.
    __shared__ int candidates[threads];
    candidates[threadIdx.x] = best;
    for (unsigned stride = threads / 2; stride; stride /= 2) {
        __syncthreads();
        if (threadIdx.x < stride)
            candidates[threadIdx.x] = first_contact(board, candidates[threadIdx.x], candidates[threadIdx.x + stride]);
    }
    if (threadIdx.x == 0) summaries[blockIdx.x] = {result, candidates[0]};
}

template <class T>
struct Buffer {
    T* data = nullptr;
    Buffer() = default;
    Buffer(const Buffer&) = delete;
    Buffer& operator=(const Buffer&) = delete;
    ~Buffer() {
        if (data) (void)hipFree(data);
    }

    bool allocate(std::size_t count) {
        return count <= std::numeric_limits<std::size_t>::max() / sizeof(T) &&
               hipMalloc(&data, count * sizeof(T)) == hipSuccess;
    }
    bool upload(const std::vector<T>& values) {
        return allocate(values.size()) &&
               hipMemcpy(data, values.data(), values.size() * sizeof(T), hipMemcpyHostToDevice) == hipSuccess;
    }
    bool download(std::vector<T>& values) const {
        return hipMemcpy(values.data(), data, values.size() * sizeof(T), hipMemcpyDeviceToHost) == hipSuccess;
    }
};

}  // namespace

DeviceGrid::~DeviceGrid() {
    if (board_) (void)hipFree(board_);
}

bool DeviceGrid::run(const Grid& grid, const std::vector<Search>& searches, const ExplainBatch& batch,
                     std::vector<Frontier>& results) try {
    const auto count = batch.indices.size();
    const auto shape = batch.window;
    const int n = shape.columns * shape.rows * shape.layers;
    if (count > std::numeric_limits<int>::max() || count > std::numeric_limits<std::size_t>::max() / n)
        return false;

    std::vector<Window> jobs;
    jobs.reserve(count);
    for (auto i : batch.indices) jobs.push_back(searches[i].window);
    if (!board_) {
        Buffer<Cell> snapshot;
        if (!snapshot.upload(grid.cells)) return false;
        board_ = snapshot.data;
        snapshot.data = nullptr;
    }
    Buffer<Window> windows;
    Buffer<unsigned char> marks;
    Buffer<Summary> summaries;
    if (!windows.upload(jobs) || !marks.allocate(count * n) || !summaries.allocate(count))
        return false;
    std::vector<unsigned char> contacts(count * n);
    std::vector<Summary> summary(count);
    explain_windows<<<static_cast<unsigned>(count), threads>>>(
        board_, grid.size, windows.data, marks.data, summaries.data);
    if (hipGetLastError() != hipSuccess || !summaries.download(summary) || !marks.download(contacts)) return false;

    // Only materialise cells selected on the device. The host merge orders
    // object IDs identically for device, mixed fallback and CPU-only runs.
    for (std::size_t k = 0; k < count; ++k) {
        Frontier& out = results[batch.indices[k]];
        out.status = summary[k].status;
        out.bottleneck = summary[k].bottleneck;
        if (out.bottleneck < 0 || static_cast<std::size_t>(out.bottleneck) >= grid.cells.size()) return false;
        if (out.status == Status::Reachable) continue;
        for (int i = 0; i < n; ++i)
            if (contacts[k * n + i]) out.cells.push_back(global_index(grid.size, jobs[k], i));
        if (out.cells.empty()) return false;
    }
    return true;
} catch (const std::bad_alloc&) {
    return false;
}

}  // namespace kr::hip_explain::detail
