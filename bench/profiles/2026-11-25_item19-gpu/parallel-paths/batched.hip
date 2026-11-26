// SPDX-License-Identifier: AGPL-3.0-or-later
// Persistent block per independent capture. The frontier contains cells and a
// ten-bit mask of arrivals improved in that generation.
#include <hip/hip_runtime.h>
#include "../forward-batches/window.hpp"
#include "goal_distance.hpp"
#include "open_grid_reference.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <iostream>
#include <limits>
#include <sstream>
#include <string>

namespace {
using U = unsigned;
constexpr U inf = 0x7f800000u;
constexpr U path_cap = 1024;
struct Cell { U flags, track, via, seed, estimate; };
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
    __device__ void enqueue(U node, U bits) {
        if (!atomicOr(mask + node, bits)) queue[atomicAdd(count, 1u)] = node;
    }
    __device__ void offer(U node, U dir, U cost) {
        if (cost >= atomicMin(dist + node * 10 + dir, cost)) return;
        enqueue(node, 1u << dir);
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

// Reverse breadth-first search ignores the incoming heading and recent vias. Its
// move count is a lower bound whenever each legal forward edge costs at least one.
__device__ void reverse_hops(const Window& w, const Cell* graph, U* hops, U* queues) {
    const U lane = threadIdx.x, plane = w.w * w.h;
    __shared__ U counts[2];
    if (!lane) counts[0] = counts[1] = 0;
    __syncthreads();
    for (U node = lane; node < w.n; node += blockDim.x) {
        const bool goal = graph[node].flags & 256u;
        hops[node] = goal ? 0 : ~0u;
        if (goal) queues[atomicAdd(&counts[0],1u)] = node;
    }
    __syncthreads();
    for (U depth = 0; counts[depth % 2]; ++depth) {
        const U p = depth % 2, count = counts[p];
        for (U it = lane; it < 16 * count; it += blockDim.x) {
            const U node = queues[p * w.n + it / 16], d = it % 16;
            auto discover = [&](U parent) {
                if (atomicCAS(hops + parent,~0u,depth + 1) == ~0u)
                    queues[(1 - p) * w.n + atomicAdd(counts + (1 - p),1u)] = parent;
            };
            if (d < 8) {
                // Only a captured legal directed edge can discover a predecessor.
                const U parent = node - offset(d,w.w);
                if (parent < w.n && (graph[parent].flags & (1u << d))) discover(parent);
            } else if (d == 8 && (graph[node].flags & 512u)) {
                for (U parent = node % plane; parent < w.n; parent += plane)
                    if (parent != node && (graph[parent].flags & 1024u)) discover(parent);
            }
        }
        __syncthreads();
        if (!lane) counts[p] = 0;
        __syncthreads();
    }
}

// The geometric bound needs no frontier synchronization across the window.
// One wave scans each row, then adjacent lanes accumulate adjacent columns.
__global__ void goal_rows(const Window* jobs, const Cell* graph, U* sums, U first) {
    const Window& w = jobs[first + blockIdx.y];
    const U row = blockIdx.x, lane = threadIdx.x;
    if (row >= w.h * w.layers) return;
    const U base = w.base + row * w.w;
    U carry = 0;
    for (U tile = 0; tile < w.w; tile += 32) {
        const U x = tile + lane;
        U n = x < w.w && (graph[base + x].flags & 256u);
        for (int stride = 1; stride < 32; stride *= 2) {
            const U left = __shfl_up(n, stride, 32);
            if (lane >= static_cast<U>(stride)) n += left;
        }
        if (x < w.w) sums[base + x] = carry + n;
        carry += __shfl(n, 31, 32);
    }
}

__global__ void goal_columns(const Window* jobs, U* sums, U first) {
    const Window& w = jobs[first + blockIdx.y];
    const U col = blockIdx.x * blockDim.x + threadIdx.x;
    if (col >= w.w * w.layers) return;
    const U base = w.base + (col / w.w) * w.w * w.h + col % w.w;
    U sum = 0;
    for (U y = 0; y < w.h; ++y) {
        sum += sums[base + y * w.w];
        sums[base + y * w.w] = sum;
    }
}

__global__ void goal_bounds(const Window* jobs, const U* sums, U* hops, U first) {
    const Window& w = jobs[first + blockIdx.y];
    const U node = blockIdx.x * blockDim.x + threadIdx.x;
    if (node < w.n)
        hops[w.base + node] = goal_distance::remaining(sums + w.base, w.w, w.h, w.layers, node);
}

// A completed seed walk is a feasible upper bound in the frozen directional
// graph. Strict descent in the hop field prevents cycles; a dead end gives no bound.
__device__ U downhill_bound(const Window& w, const Cell* graph, const float* steps, const U* hops, U node) {
    U cost = graph[node].seed, old = 9;
    const U plane = w.w * w.h;
    while (!(graph[node].flags & 256u)) {
        const U distance = hops[node];
        if (distance == ~0u || distance == 0) return inf;
        U winner = ~0u, heading = 9, lowest = inf;
        auto consider = [&](U dest, U dir) {
            if (hops[dest] >= distance) return;
            const U g = __float_as_uint(__uint_as_float(cost) + edge(w, graph, steps, dest, old, dir));
            if (g < lowest || (g == lowest && dest < winner)) {
                lowest = g;
                winner = dest;
                heading = dir;
            }
        };
        for (U dir = 0; dir < 8; ++dir)
            if (graph[node].flags & (1u << dir)) consider(node + offset(dir,w.w),dir);
        if (old != 8 && (graph[node].flags & 1024u)) {
            for (U dest = node % plane; dest < w.n; dest += plane)
                if (dest != node && (graph[dest].flags & 512u)) consider(dest,8);
        }
        if (lowest == inf) return inf;
        node = winner;
        old = heading;
        cost = lowest;
    }
    return cost;
}

template<bool group, bool banded = false, bool use_hops = false, bool parked = false, bool prepared_hops = false, bool seed_bound = false>
__global__ void search(const Window* windows, const Cell* all_cells, const float* all_steps,
                       U* all_dist, U* all_frozen, U* all_masks, U* all_queues, Result* out, U* paths, U* all_hops, U* all_wait, U first = 0) {
    const U wi = first + blockIdx.x, lane = threadIdx.x;
    const Window& w = windows[wi];
    const Cell* graph = all_cells + w.base;
    const float* steps = all_steps + w.steps;
    U* dist = all_dist + size_t(w.base) * 10;
    U* frozen = all_frozen + size_t(w.base) * 10;
    U* masks = all_masks + size_t(w.base) * 2;
    U* queues = all_queues + size_t(w.base) * 2;
    U* hops = all_hops + w.base;
    U* wait_mask = all_wait + size_t(w.base) * 2;
    U* wait_queue = wait_mask + w.n;
    if constexpr (use_hops && !prepared_hops) reverse_hops(w,graph,hops,queues);
    __shared__ U counts[2], best, goal, sum_offers, lowest, wait_count;
    __shared__ bool promote;
    if constexpr (parked) {
        if (!lane) { wait_count = 0; promote = true; }
    }
    if (!lane) { counts[0] = counts[1] = sum_offers = 0; best = inf; goal = ~0u; }
    __syncthreads();
    for (U i = lane; i < w.n; i += blockDim.x) {
        const U seed = graph[i].seed;
        for (U old = 0; old < 9; ++old) dist[10 * i + old] = inf;
        dist[10 * i + 9] = seed;
        masks[i] = seed == inf ? 0 : 1u << 9;
        masks[w.n + i] = 0;
        if constexpr (parked) wait_mask[i] = 0;
        if (seed != inf) queues[atomicAdd(&counts[0],1u)] = i;
    }
    __syncthreads();
    if constexpr (seed_bound) {
        static_assert(parked && use_hops);
        U bound = inf;
        for (U i = lane; i < counts[0]; i += blockDim.x)
            bound = min(bound, downhill_bound(w,graph,steps,hops,queues[i]));
        atomicMin(&best, bound);
        __syncthreads();
    }
    U round = 0, visits = 0, offers = 0;
    const U plane = w.w * w.h;
    while (counts[round % 2] && round < 10 * w.n) {
        const U parity = round % 2, count = counts[parity];
        const U* current = queues + parity * w.n;
        U* active = masks + parity * w.n;
        Frontier next{dist, masks + (1 - parity) * w.n, queues + (1 - parity) * w.n, counts + (1 - parity)};
        if constexpr (banded) {
            if (!lane && (!parked || promote)) lowest = inf;
            __syncthreads();
        }
        U lane_min = inf;
        // Freeze every changed label before any lane writes a successor distance.
        for (U i = lane; i < 16 * count; i += blockDim.x) {
            const U node = current[i / 16], old = i % 16;
            if (old < 10 && (active[node] & (1u << old))) {
                const U g = dist[node * 10 + old];
                frozen[node * 10 + old] = g;
                if (graph[node].flags & 256u) atomicMin(&best, g);
                if constexpr (banded) {
                    const U priority = __float_as_uint(__uint_as_float(g) + __uint_as_float(graph[node].estimate));
                    lane_min = min(lane_min, priority);
                }
            }
        }
        if constexpr (banded) {
            if (!parked || promote) atomicMin(&lowest, lane_min);
        }
        __syncthreads();
        const U bound = best;
        if constexpr (use_hops || banded) {
            float ceiling = 0;
            if constexpr (banded) ceiling = __uint_as_float(lowest) + 4.0f;
            for (U i = lane; i < count; i += blockDim.x) {
                const U node = current[i];
                U keep = 0, deferred = 0;
                if (!(graph[node].flags & 256u)) {
                    for (U bits = active[node]; bits; bits &= bits - 1) {
                        const U old = __ffs(static_cast<int>(bits)) - 1;
                        const U g = frozen[node * 10 + old];
                        if (g >= bound) continue;
                        if constexpr (use_hops) {
                            if (hops[node] == ~0u || (bound < 0x4b000000u &&
                                floorf(__uint_as_float(g)) + static_cast<float>(hops[node]) > __uint_as_float(bound)))
                                continue;
                        }
                        if (banded && __uint_as_float(g) + __uint_as_float(graph[node].estimate) > ceiling)
                            deferred |= 1u << old;
                        else keep |= 1u << old;
                    }
                }
                if (deferred) {
                    if constexpr (parked) {
                        // A cell occurs once in the current generation. Its later
                        // improvements share this slot until the waiting list is promoted.
                        if (!wait_mask[node]) wait_queue[atomicAdd(&wait_count, 1u)] = node;
                        wait_mask[node] |= deferred;
                    } else next.enqueue(node, deferred);
                }
                active[node] = keep;
            }
            __syncthreads();
        }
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
        if constexpr (parked) {
            // Read wait_count before clearing it. All lanes enter promotion together.
            if (!lane) promote = counts[round % 2] == 0 && wait_count != 0;
            __syncthreads();
            if (promote) {
                for (U i = lane; i < wait_count; i += blockDim.x) {
                    const U node = wait_queue[i];
                    next.queue[i] = node;
                    next.mask[node] = wait_mask[node];
                    wait_mask[node] = 0;
                }
                __syncthreads();
                if (!lane) { *next.count = wait_count; wait_count = 0; }
                __syncthreads();
            }
        }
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
        bool unit_edges = true;
        for (int i = 1; i < argc; ++i) {
            const Job j = load(argv[i]);
            const size_t n = j.graph.size() / (j.weighted ? 4 : 2);
            if (!n || n > 32768 || cells.size() + n > std::numeric_limits<U>::max() / 16)
                throw std::runtime_error("outside bounded capture size");
            Window w{static_cast<U>(cells.size()),static_cast<U>(n),static_cast<U>(j.w),static_cast<U>(j.h),
                     static_cast<U>(j.layers),static_cast<U>(steps.size()),j.via,{}};
            for (U k = 0; k < 72; ++k) w.bends[k] = std::bit_cast<float>(j.bend[k]);
            unit_edges &= j.via >= 1.0f && std::all_of(std::begin(w.bends), std::end(w.bends), [](float b){ return b >= 0; });
            for (U v : j.step) {
                const float step = std::bit_cast<float>(v);
                unit_edges &= step >= 1.0f;
                steps.push_back(step);
            }
            for (size_t c = 0; c < n; ++c) {
                const U pos = c * (j.weighted ? 4 : 2);
                cells.push_back({j.graph[pos],j.weighted ? j.graph[pos+2] : 0x3f800000u,
                                 j.weighted ? j.graph[pos+3] : 0x3f800000u,inf,j.graph[pos+1]});
            }
            for (size_t c = w.base; c < cells.size(); ++c)
                unit_edges &= std::bit_cast<float>(cells[c].track) >= 1.0f && std::bit_cast<float>(cells[c].via) >= 1.0f;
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
        Buffer<U> waiting(cells.size()*2), hops(cells.size()), dist(cells.size()*10), frozen(cells.size()*10), masks(cells.size()*2), queues(cells.size()*2);
        Buffer<Result> results(windows.size());
        Buffer<U> paths(windows.size()*path_cap), packed(windows.size()*path_cap);
        const auto blocks = static_cast<U>(windows.size());
        const auto prepare_geometry = [&](U first, U size) {
            U max_rows = 0, max_columns = 0, max_nodes = 0;
            for (U i = first; i < first + size; ++i) {
                const auto& w = windows[i];
                max_rows = std::max(max_rows, w.h * w.layers);
                max_columns = std::max(max_columns, w.w * w.layers);
                max_nodes = std::max(max_nodes, w.n);
            }
            // Queue storage is idle until search starts. Its first cells.size()
            // words can hold all prefix tables, including disjoint batch slices.
            goal_rows<<<dim3(max_rows,size),32>>>(jobs.ptr,graph.ptr,queues.ptr,first);
            check(hipGetLastError());
            goal_columns<<<dim3((max_columns+127)/128,size),128>>>(jobs.ptr,queues.ptr,first);
            check(hipGetLastError());
            goal_bounds<<<dim3((max_nodes+255)/256,size),256>>>(jobs.ptr,queues.ptr,hops.ptr,first);
            check(hipGetLastError());
        };
        std::cout << "ready " << blocks << ' ' << device.name << std::endl;
        bool fields_ready = false;
        for (std::string mode; std::getline(std::cin,mode);) {
            if (mode == "prepare-fields") {
                const auto start = std::chrono::steady_clock::now();
                prepare_geometry(0, blocks);
                check(hipDeviceSynchronize());
                fields_ready = true;
                const auto ms = std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
                std::cout << "prepared " << cells.size() << ' ' << ms << std::endl;
                continue;
            }
            if (mode == "verify-goal-field") {
                prepare_geometry(0, blocks);
                std::vector<U> field(cells.size());
                check(hipMemcpy(field.data(),hops.ptr,field.size()*sizeof(U),hipMemcpyDeviceToHost));
                for (const auto& w : windows) {
                    const auto expected = open_grid_distances(w.w, w.h, w.layers, [&](int i) {
                        return cells[w.base + i].flags & 256u;
                    });
                    if (!std::equal(expected.begin(), expected.end(), field.begin() + w.base))
                        throw std::runtime_error("device goal field disagrees with open-grid BFS");
                }
                std::cout << "verified " << field.size() << std::endl;
                continue;
            }
            const bool prepared = mode.starts_with("prepared-range ");
            if (prepared && !fields_ready) throw std::runtime_error("goal fields have not been prepared");
            // Other solvers share hop storage and may overwrite the saved fields.
            if (!prepared) fields_ready = false;
            const bool seed_geometry = mode.starts_with("seed-geometry-range ");
            const bool seed_bound = seed_geometry || mode.starts_with("seed-directed-range ");
            const bool geometry = prepared || seed_geometry || mode.starts_with("geometry-range ");
            const bool band_only = mode.starts_with("band-range ");
            const bool range = seed_bound || geometry || band_only || mode.starts_with("parked-range ");
            U first = 0, size = blocks;
            if (range) {
                std::istringstream args(mode.substr(mode.find(' ')+1));
                std::string extra;
                if (!(args >> first >> size) || (args >> extra) || first >= blocks || !size || size > blocks-first)
                    throw std::runtime_error("invalid resident window range");
                if (geometry) mode = "parked-geometry";
                else if (band_only) mode = "parked";
                else mode = "parked-hops";
            }
            std::vector<Result> rows(size);
            if ((mode == "grouped-hops" || mode == "band4-hops" || mode == "parked-hops" || mode == "parked-geometry") && !unit_edges)
                throw std::runtime_error("reverse move bound requires a minimum edge cost of one");
            const auto start = std::chrono::steady_clock::now();
            if (mode == "parked-geometry") {
                if (!prepared) prepare_geometry(first, size);
                if (seed_bound)
                    search<true,true,true,true,true,true><<<size,256>>>(jobs.ptr,graph.ptr,costs.ptr,dist.ptr,frozen.ptr,masks.ptr,queues.ptr,results.ptr,paths.ptr,hops.ptr,waiting.ptr,first);
                else search<true,true,true,true,true><<<size,256>>>(jobs.ptr,graph.ptr,costs.ptr,dist.ptr,frozen.ptr,masks.ptr,queues.ptr,results.ptr,paths.ptr,hops.ptr,waiting.ptr,first);
            } else if (seed_bound)
                search<true,true,true,true,false,true><<<size,256>>>(jobs.ptr,graph.ptr,costs.ptr,dist.ptr,frozen.ptr,masks.ptr,queues.ptr,results.ptr,paths.ptr,hops.ptr,waiting.ptr,first);
            else if (mode == "parked")
                search<true,true,false,true><<<size,256>>>(jobs.ptr,graph.ptr,costs.ptr,dist.ptr,frozen.ptr,masks.ptr,queues.ptr,results.ptr,paths.ptr,hops.ptr,waiting.ptr,first);
            else if (mode == "parked-hops")
                search<true,true,true,true><<<size,256>>>(jobs.ptr,graph.ptr,costs.ptr,dist.ptr,frozen.ptr,masks.ptr,queues.ptr,results.ptr,paths.ptr,hops.ptr,waiting.ptr,first);
            else if (mode == "grouped-hops")
                search<true,false,true><<<blocks,256>>>(jobs.ptr,graph.ptr,costs.ptr,dist.ptr,frozen.ptr,masks.ptr,queues.ptr,results.ptr,paths.ptr,hops.ptr,waiting.ptr);
            else if (mode == "band4-hops")
                search<true,true,true><<<blocks,256>>>(jobs.ptr,graph.ptr,costs.ptr,dist.ptr,frozen.ptr,masks.ptr,queues.ptr,results.ptr,paths.ptr,hops.ptr,waiting.ptr);
            else if (mode == "band4")
                search<true,true><<<blocks,256>>>(jobs.ptr,graph.ptr,costs.ptr,dist.ptr,frozen.ptr,masks.ptr,queues.ptr,results.ptr,paths.ptr,hops.ptr,waiting.ptr);
            else if (mode == "grouped")
                search<true><<<blocks,256>>>(jobs.ptr,graph.ptr,costs.ptr,dist.ptr,frozen.ptr,masks.ptr,queues.ptr,results.ptr,paths.ptr,hops.ptr,waiting.ptr);
            else if (mode == "serial-grouped") {
                for (U i = 0; i < blocks; ++i)
                    search<true><<<1,256>>>(jobs.ptr,graph.ptr,costs.ptr,dist.ptr,frozen.ptr,masks.ptr,queues.ptr,results.ptr,paths.ptr,hops.ptr,waiting.ptr,i);
            } else if (mode == "individual")
                search<false><<<blocks,256>>>(jobs.ptr,graph.ptr,costs.ptr,dist.ptr,frozen.ptr,masks.ptr,queues.ptr,results.ptr,paths.ptr,hops.ptr,waiting.ptr);
            else throw std::runtime_error("unknown mode");
            check(hipGetLastError());
            pack<<<size,64>>>(results.ptr + first,paths.ptr + size_t(first)*path_cap,packed.ptr);
            check(hipGetLastError());
            check(hipMemcpy(rows.data(),results.ptr + first,rows.size()*sizeof(Result),hipMemcpyDeviceToHost));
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
