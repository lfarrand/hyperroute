// SPDX-License-Identifier: AGPL-3.0-or-later
// Persistent block per independent capture. The frontier contains cells and a
// ten-bit mask of arrivals improved in that generation.
#include <hip/hip_runtime.h>
#include "../forward-batches/window.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <iostream>
#include <limits>
#include <string>

namespace {
using U = unsigned;
constexpr U inf = 0x7f800000u;
constexpr U path_cap = 1024;
struct Cell { U flags, track, via, seed; };
struct Window {
    U base, n, w, h, layers, steps;
    float via;
    float bends[72];
};
struct Result { U goal_cost, length, rounds, cells, offers; };

void check(hipError_t e) {
    if (e != hipSuccess) throw std::runtime_error(hipGetErrorString(e));
}
template<class T> struct Buffer {
    T* ptr{};
    explicit Buffer(size_t count) { check(hipMalloc(&ptr, count * sizeof(T))); }
    explicit Buffer(const std::vector<T>& data) : Buffer(data.size()) {
        check(hipMemcpy(ptr, data.data(), data.size() * sizeof(T), hipMemcpyHostToDevice));
    }
    ~Buffer() { (void)hipFree(ptr); }
    Buffer(const Buffer&) = delete;
    Buffer& operator=(const Buffer&) = delete;
};

__device__ int offset(U d, int w) {
    const int offsets[] = {1,w+1,w,w-1,-1,-w-1,-w,-w+1};
    return offsets[d];
}
__device__ float edge(const Window& w, const Cell* graph, const float* steps, U dest, U old, U dir) {
    if (dir == 8) return w.via * __uint_as_float(graph[dest].via);
    const U layer = dest / (w.w * w.h);
    return steps[8 * layer + dir] * __uint_as_float(graph[dest].track) + w.bends[8 * min(old, 8u) + dir];
}
struct Frontier {
    U *dist, *mask, *queue, *count;
    __device__ void offer(U node, U dir, U cost) {
        if (cost >= atomicMin(dist + node * 10 + dir, cost)) return;
        if (!atomicOr(mask + node, 1u << dir)) queue[atomicAdd(count, 1u)] = node;
    }
};

template<bool group>
__device__ U relax(const Window& w, const Cell* graph, const float* steps, const U* frozen,
                   U mask, U dest, U dir, U bound, Frontier next) {
    U best = inf, offers = 0;
    if (dir == 8) mask &= ~(1u << 8);
    while (mask) {
        const U old = __ffs(static_cast<int>(mask)) - 1;
        mask &= mask - 1;
        const U g = frozen[old];
        if (g >= bound) continue;
        // Parenthesization is shared with the raw-capture directional oracle.
        const U cost = __float_as_uint(__uint_as_float(g) + edge(w, graph, steps, dest, old, dir));
        if (cost > bound) continue;
        if constexpr (group) best = min(best, cost);
        else { next.offer(dest, dir, cost); ++offers; }
    }
    if constexpr (group) {
        if (best != inf) { next.offer(dest, dir, best); ++offers; }
    }
    return offers;
}

// Choose the lowest (parent cell, incoming heading) reaching the saved
// distance at the originally rounded edge cost. Positive costs ensure descent.
__device__ U predecessor(const Window& w, const Cell* graph, const float* steps, const U* dist, U id) {
    const U node = id / 10, dir = id % 10, plane = w.w * w.h;
    const U want = dist[id], layer = node / plane;
    const U count = dir == 8 ? w.layers : 1;
    for (U k = 0; k < count; ++k) {
        U parent;
        if (dir == 8) {
            parent = k * plane + node % plane;
            if (k == layer || !(graph[node].flags & 512u) || !(graph[parent].flags & 1024u)) continue;
        } else {
            // A finite planar-arrival label was produced by this exact directed edge.
            parent = node - offset(dir, w.w);
            if (parent >= w.n || !(graph[parent].flags & (1u << dir))) continue;
        }
        for (U old = 0; old < 10; ++old) {
            if (dir == 8 && old == 8) continue;
            const U g = dist[parent * 10 + old];
            if (g < want && __float_as_uint(__uint_as_float(g) + edge(w, graph, steps, node, old, dir)) == want)
                return parent * 10 + old;
        }
    }
    return ~0u;
}

template<bool group>
__global__ void search(const Window* windows, const Cell* all_cells, const float* all_steps,
                       U* all_dist, U* all_frozen, U* all_masks, U* all_queues, Result* out, U* paths, U first = 0) {
    const U wi = first + blockIdx.x, lane = threadIdx.x;
    const Window& w = windows[wi];
    const Cell* graph = all_cells + w.base;
    const float* steps = all_steps + w.steps;
    U* dist = all_dist + size_t(w.base) * 10;
    U* frozen = all_frozen + size_t(w.base) * 10;
    U* masks = all_masks + size_t(w.base) * 2;
    U* queues = all_queues + size_t(w.base) * 2;
    __shared__ U counts[2], best, goal, sum_offers;
    if (!lane) { counts[0] = counts[1] = sum_offers = 0; best = inf; goal = ~0u; }
    __syncthreads();
    for (U i = lane; i < w.n; i += blockDim.x) {
        const U seed = graph[i].seed;
        for (U old = 0; old < 9; ++old) dist[10 * i + old] = inf;
        dist[10 * i + 9] = seed;
        masks[i] = seed == inf ? 0 : 1u << 9;
        masks[w.n + i] = 0;
        if (seed != inf) queues[atomicAdd(&counts[0],1u)] = i;
    }
    __syncthreads();
    U round = 0, visits = 0, offers = 0;
    const U plane = w.w * w.h;
    while (counts[round % 2] && round < 10 * w.n) {
        const U parity = round % 2, count = counts[parity];
        const U* current = queues + parity * w.n;
        U* active = masks + parity * w.n;
        Frontier next{dist, masks + (1 - parity) * w.n, queues + (1 - parity) * w.n, counts + (1 - parity)};
        // Freeze every changed label before any lane writes a successor distance.
        for (U i = lane; i < 16 * count; i += blockDim.x) {
            const U node = current[i / 16], old = i % 16;
            if (old < 10 && (active[node] & (1u << old))) {
                const U g = dist[node * 10 + old];
                frozen[node * 10 + old] = g;
                if (graph[node].flags & 256u) atomicMin(&best, g);
            }
        }
        __syncthreads();
        const U bound = best;
        for (U i = lane; i < 16 * count; i += blockDim.x) {
            const U node = current[i / 16], dir = i % 16, bits = graph[node].flags;
            if (bits & 256u) continue;
            const U* prices = frozen + node * 10;
            if (dir < 8 && (bits & (1u << dir))) {
                offers += relax<group>(w,graph,steps,prices,active[node],node + offset(dir,w.w),dir,bound,next);
            } else if (dir == 8 && (bits & 1024u)) {
                for (U dest = node % plane; dest < w.n; dest += plane)
                    if (dest != node && (graph[dest].flags & 512u))
                        offers += relax<group>(w,graph,steps,prices,active[node],dest,8,bound,next);
            }
        }
        __syncthreads();
        for (U i = lane; i < count; i += blockDim.x) active[current[i]] = 0;
        if (!lane) counts[parity] = 0;
        ++round;
        visits += count;
        __syncthreads();
    }
    atomicAdd(&sum_offers, offers);
    if (best != inf)
        for (U i = lane; i < w.n; i += blockDim.x)
            if (graph[i].flags & 256u)
                for (U old = 0; old < 10; ++old)
                    if (dist[10 * i + old] == best) atomicMin(&goal, 10 * i + old);
    __syncthreads();
    if (!lane) {
        U id = goal, len = 0;
        if (counts[round % 2] || (best != inf && id == ~0u)) len = path_cap + 1;
        else while (id != ~0u) {
            if (len == path_cap) { ++len; break; }
            paths[wi * path_cap + len++] = id / 10;
            if (id % 10 == 9 && graph[id / 10].seed == dist[id]) break;
            if (id % 10 == 9 || (id = predecessor(w,graph,steps,dist,id)) == ~0u) { len = path_cap + 1; break; }
        }
        out[wi] = {best,len,round,visits,sum_offers};
    }
}

__global__ void pack(const Result* rows, const U* paths, U* packed) {
    U base = 0;
    for (U i = 0; i < blockIdx.x; ++i) base += min(path_cap, rows[i].length);
    const U length = rows[blockIdx.x].length;
    if (length > path_cap) return;
    for (U k = threadIdx.x; k < length; k += blockDim.x)
        packed[base + k] = paths[blockIdx.x * path_cap + length - 1 - k];
}
}

int main(int argc, char** argv) {
    try {
        if (argc < 2) throw std::runtime_error("expected captured windows");
        std::vector<Window> windows;
        std::vector<Cell> cells;
        std::vector<float> steps;
        for (int i = 1; i < argc; ++i) {
            const Job j = load(argv[i]);
            const size_t n = j.graph.size() / (j.weighted ? 4 : 2);
            if (!n || n > 32768 || cells.size() + n > std::numeric_limits<U>::max() / 16)
                throw std::runtime_error("outside bounded capture size");
            Window w{static_cast<U>(cells.size()),static_cast<U>(n),static_cast<U>(j.w),static_cast<U>(j.h),
                     static_cast<U>(j.layers),static_cast<U>(steps.size()),j.via,{}};
            for (U k = 0; k < 72; ++k) w.bends[k] = std::bit_cast<float>(j.bend[k]);
            for (U v : j.step) steps.push_back(std::bit_cast<float>(v));
            for (size_t c = 0; c < n; ++c) {
                const U pos = c * (j.weighted ? 4 : 2);
                cells.push_back({j.graph[pos],j.weighted ? j.graph[pos+2] : 0x3f800000u,
                                 j.weighted ? j.graph[pos+3] : 0x3f800000u,inf});
            }
            for (size_t k = 0; k < j.seeds.size(); k += j.weighted ? 2 : 1) {
                if (j.seeds[k] >= n) throw std::runtime_error("invalid seed");
                U& seed = cells[w.base + j.seeds[k]].seed;
                seed = std::min(seed,j.weighted ? j.seeds[k+1] : 0u);
            }
            windows.push_back(w);
        }
        int count = 0, ordinal = 0;
        hipDeviceProp_t device{};
        check(hipGetDeviceCount(&count));
        for (; ordinal < count; ++ordinal) {
            check(hipGetDeviceProperties(&device,ordinal));
            if (!device.integrated) break;
        }
        if (ordinal == count) throw std::runtime_error("discrete HIP device required");
        check(hipSetDevice(ordinal));
        Buffer<Window> jobs(windows);
        Buffer<Cell> graph(cells);
        Buffer<float> costs(steps);
        Buffer<U> dist(cells.size()*10), frozen(cells.size()*10), masks(cells.size()*2), queues(cells.size()*2);
        Buffer<Result> results(windows.size());
        Buffer<U> paths(windows.size()*path_cap), packed(windows.size()*path_cap);
        std::vector<Result> rows(windows.size());
        const auto blocks = static_cast<U>(windows.size());
        std::cout << "ready " << blocks << ' ' << device.name << std::endl;
        for (std::string mode; std::getline(std::cin,mode);) {
            const auto start = std::chrono::steady_clock::now();
            if (mode == "grouped")
                search<true><<<blocks,256>>>(jobs.ptr,graph.ptr,costs.ptr,dist.ptr,frozen.ptr,masks.ptr,queues.ptr,results.ptr,paths.ptr);
            else if (mode == "serial-grouped") {
                for (U i = 0; i < blocks; ++i)
                    search<true><<<1,256>>>(jobs.ptr,graph.ptr,costs.ptr,dist.ptr,frozen.ptr,masks.ptr,queues.ptr,results.ptr,paths.ptr,i);
            } else if (mode == "individual")
                search<false><<<blocks,256>>>(jobs.ptr,graph.ptr,costs.ptr,dist.ptr,frozen.ptr,masks.ptr,queues.ptr,results.ptr,paths.ptr);
            else throw std::runtime_error("unknown mode");
            check(hipGetLastError());
            pack<<<blocks,64>>>(results.ptr,paths.ptr,packed.ptr);
            check(hipGetLastError());
            check(hipMemcpy(rows.data(),results.ptr,rows.size()*sizeof(Result),hipMemcpyDeviceToHost));
            U words = 0;
            for (const auto& row : rows) {
                if (row.length > path_cap) throw std::runtime_error("path recovery or convergence failure");
                words += row.length;
            }
            std::vector<U> nodes(words);
            if (words) check(hipMemcpy(nodes.data(),packed.ptr,words*sizeof(U),hipMemcpyDeviceToHost));
            const auto ms = std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
            std::cout << ms << '\n';
            U index = 0;
            for (const auto& row : rows) {
                std::cout << row.goal_cost << ' ' << row.rounds << ' ' << row.cells << ' ' << row.offers << ' ' << row.length;
                for (U k = 0; k < row.length; ++k) std::cout << ' ' << nodes[index++];
                std::cout << '\n';
            }
            std::cout.flush();
        }
    } catch(const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
