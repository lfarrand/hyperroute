// SPDX-License-Identifier: AGPL-3.0-or-later
#include <hip/hip_runtime.h>
#include "batch.hpp"
#include <chrono>
#include <iostream>
#include <memory>
#include <string>

namespace indexed_search {
using Key = std::uint64_t;
__device__ inline uint float_bits(float f) { return __float_as_uint(f); }
__device__ inline float bits_float(uint u) { return __uint_as_float(u); }
__device__ inline uint wave_min(uint u) {
    for (int delta = 16; delta; delta /= 2) u = min(u, __shfl_xor(u, delta, 32));
    return u;
}
__device__ inline bool wave_any(bool b) { return __any(b); }
__device__ inline uint wave_first(uint u) { return __shfl(u, 0, 32); }
#ifdef HR_INDEXED_PREDICT_LANE
__device__ inline uint wave_read(uint u, uint lane) { return __shfl(u, lane, 32); }
#endif
__device__ inline void wave_barrier() { __syncthreads(); }
}
#define HR_DEVICE __device__
#define GLOBAL
#define PRIVATE
#include "search_core.hpp"
using namespace indexed_search;

template<bool Audit>
__global__ void route(const Window* windows, const Cell* cells, Node* nodes, Key* heaps,
                      Key* traces, U* paths, Result* results, const Seed* seeds) {
    search_window<Audit>(windows, cells, nodes, heaps, traces, paths, results, blockIdx.x, threadIdx.x, seeds);
}

// One reservation per window; all recovered paths then cross PCIe in one copy.
__global__ void pack_paths(const Window* windows, Result* results, const U* paths, U* packed, U* total) {
    const auto i = blockIdx.x;
    __shared__ U offset;
    const U length = results[i].path_size;
    if (threadIdx.x == 0) {
        offset = atomicAdd(total, length);
        results[i].packed_offset = offset;
    }
    __syncthreads();
    for (U j = threadIdx.x; j < length; j += blockDim.x)
        packed[offset + j] = paths[windows[i].base + j];
}

static void require(hipError_t status) {
    if (status != hipSuccess) throw std::runtime_error(hipGetErrorString(status));
}
template<class T> struct Buffer {
    T* ptr{};
    explicit Buffer(std::size_t n) { require(hipMalloc(&ptr, n * sizeof(T))); }
    Buffer(const Buffer&) = delete;
    ~Buffer() { (void)hipFree(ptr); }
    void upload(const std::vector<T>& host) {
        require(hipMemcpy(ptr, host.data(), host.size() * sizeof(T), hipMemcpyHostToDevice));
    }
};

int main(int argc, char** argv) {
    try {
        if (argc < 3) throw std::runtime_error("usage: indexed-hip new-audit-trace windows...");
        int count = 0, ordinal = 0;
        require(hipGetDeviceCount(&count));
        hipDeviceProp_t device{};
        for (; ordinal < count; ++ordinal) {
            require(hipGetDeviceProperties(&device, ordinal));
            if (!device.integrated && device.warpSize == 32) break;
        }
        if (ordinal == count) throw std::runtime_error("a discrete 32-lane GPU is required");
        require(hipSetDevice(ordinal));
        Batch batch;
        for (int i = 2; i < argc; ++i) batch.add(argv[i]);
        const auto nw = batch.jobs.size();
        Buffer<Window> windows(nw);
        Buffer<Cell> cells(batch.cells.size());
        Buffer<Node> nodes(batch.cells.size());
        Buffer<Key> heaps(batch.heap_keys);
        Buffer<U> paths(batch.cells.size()), packed(batch.cells.size()), total(1);
        Buffer<Result> results(nw);
        std::vector<Result> summaries(nw);
        std::vector<U> host_paths(batch.cells.size());
        const Seed* seed_data = nullptr;
#ifdef HR_INDEXED_SEED_LIST
        Buffer<Seed> seeds(std::max<std::size_t>(1, batch.seeds.size()));
        if (!batch.seeds.empty()) seeds.upload(batch.seeds);
        seed_data = seeds.ptr;
#endif
        windows.upload(batch.windows);
        cells.upload(batch.cells);
        std::cout << "ready " << device.name << std::endl;
        for (std::string mode; std::getline(std::cin, mode);) {
            if (mode != "audit" && mode != "resident" && mode != "upload")
                throw std::runtime_error("expected audit, resident or upload");
            const bool audit = mode == "audit";
            // Full pop traces exist only for the correctness pass.
            std::unique_ptr<Buffer<Key>> traces;
            if (audit) traces = std::make_unique<Buffer<Key>>(batch.trace_keys);
            auto start = std::chrono::steady_clock::now();
            if (mode == "upload") {
                windows.upload(batch.windows);
                cells.upload(batch.cells);
#ifdef HR_INDEXED_SEED_LIST
                if (!batch.seeds.empty()) seeds.upload(batch.seeds);
#endif
            }
            require(hipMemsetAsync(total.ptr, 0, sizeof(U)));
            if (audit) route<true><<<nw,32>>>(windows.ptr, cells.ptr, nodes.ptr, heaps.ptr, traces->ptr, paths.ptr, results.ptr, seed_data);
            else route<false><<<nw,32>>>(windows.ptr, cells.ptr, nodes.ptr, heaps.ptr, nullptr, paths.ptr, results.ptr, seed_data);
            require(hipGetLastError());
            pack_paths<<<nw,64>>>(windows.ptr, results.ptr, paths.ptr, packed.ptr, total.ptr);
            require(hipGetLastError());
            require(hipMemcpy(summaries.data(), results.ptr, nw * sizeof(Result), hipMemcpyDeviceToHost));
            std::size_t path_nodes = 0;
            for (std::size_t i = 0; i < nw; ++i) {
                const auto& r = summaries[i];
                const auto& w = batch.windows[i];
                if (r.status || r.path_size > w.count) throw std::runtime_error("invalid device path size or budget exceeded");
                path_nodes += r.path_size;
            }
            if (path_nodes) require(hipMemcpy(host_paths.data(), packed.ptr, path_nodes * sizeof(U), hipMemcpyDeviceToHost));
            const auto elapsed = std::chrono::steady_clock::now() - start;
            for (std::size_t i = 0; i < nw; ++i) {
                const auto& r = summaries[i];
                if (std::size_t(r.packed_offset) + r.path_size > path_nodes)
                    throw std::runtime_error("invalid packed path range");
                batch.check_result(i, r, host_paths.data() + r.packed_offset);
            }
            if (audit) {
                std::vector<Key> keys(batch.trace_keys);
                require(hipMemcpy(keys.data(), traces->ptr, keys.size() * sizeof(Key), hipMemcpyDeviceToHost));
                std::ofstream output(argv[1]);
                output.exceptions(std::ios::badbit | std::ios::failbit);
                batch.check(output, summaries.data(), host_paths.data(), keys.data(), true);
            }
            std::cout << mode << ' ' << std::chrono::duration<double,std::milli>(elapsed).count()
                      << ' ' << nw << ' ' << path_nodes << std::endl;
        }
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
