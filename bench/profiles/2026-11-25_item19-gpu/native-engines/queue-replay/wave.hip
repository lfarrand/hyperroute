// SPDX-License-Identifier: AGPL-3.0-or-later
// One block per captured window. Each lane maintains its own binary min-heap.
// Only the lane with the global minimum removes a key, including when keys tie.
#include <hip/hip_runtime.h>
#include "astar_heap.hpp"
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

using Key = unsigned long long;
using Index = unsigned;
constexpr Key pop_bit = 1ull << 63;
struct Pop { Index end; Key expected; };
struct Window { Index first_push, first_pop, end_pop, scratch; };
struct Trace {
    std::vector<Key> pushes;
    std::vector<Pop> pops;
    std::vector<Window> windows;
    Index scratch_size{};
};

template<class T> T read_word(std::istream& in) {
    T value{};
    in.read(reinterpret_cast<char*>(&value), sizeof(value));
    if (!in) throw std::runtime_error("truncated trace");
    return value;
}
Trace load(const char* file) {
    std::ifstream in(file, std::ios::binary);
    char magic[4]{};
    if (!in.read(magic, 4) || std::string(magic, 4) != "HRQ1")
        throw std::runtime_error("invalid trace header");
    Trace t;
    while (in.peek() != std::char_traits<char>::eof()) {
        const auto count = read_word<Index>(in);
        const auto limit = std::numeric_limits<Index>::max();
        if (!count || static_cast<Key>(count) + t.scratch_size + 31 > limit || count > limit - t.pops.size())
            throw std::runtime_error("unsupported trace size");
        Window w{static_cast<Index>(t.pushes.size()), static_cast<Index>(t.pops.size()), 0, t.scratch_size};
        Index live = 0;
        for (Index i = 0; i < count; ++i) {
            const Key k = read_word<Key>(in);
            if (k & pop_bit) {
                if (!live) throw std::runtime_error("pop on empty queue");
                --live;
                t.pops.push_back({static_cast<Index>(t.pushes.size()), k});
            } else {
                ++live;
                t.pushes.push_back(k | pop_bit);
            }
        }
        w.end_pop = static_cast<Index>(t.pops.size());
        if (w.end_pop == w.first_pop || t.pops.back().end != t.pushes.size())
            throw std::runtime_error("capture must end at a pop");
        // Each lane gets at most ceil(pushes / 32) keys, even without any pops.
        const Index pushes = static_cast<Index>(t.pushes.size()) - w.first_push;
        t.scratch_size += (pushes + 31u) & ~31u;
        t.windows.push_back(w);
    }
    if (t.windows.empty()) throw std::runtime_error("empty trace");
    return t;
}

template<unsigned lanes>
__global__ void replay(const Window* windows, const Pop* pops, const Key* pushes,
                       Key* scratch, Index* mismatch) {
    const unsigned lane = threadIdx.x;
    const Window w = windows[blockIdx.x];
    Key* heap = scratch + w.scratch + lane;
    Index size = 0, start = w.first_push;
    for (Index i = w.first_pop; i < w.end_pop; ++i) {
        const Index end = pops[i].end;
        const unsigned owner = (start - w.first_push) % lanes;
        for (auto p = static_cast<Key>(start) + ((lane + lanes - owner) % lanes); p < end; p += lanes) {
            const Key k = pushes[p];
            Index slot = size++;
            while (slot) {
                const Index parent = (slot - 1) / 2;
                const Key up = heap[parent * lanes];
                if (up <= k) break;
                heap[slot * lanes] = up;
                slot = parent;
            }
            heap[slot * lanes] = k;
        }
        start = end;
        const Key top = size ? heap[0] : ~Key{0};
        Key best = top;
        unsigned winner = lane;
        for (unsigned delta = lanes / 2; delta; delta /= 2) {
            const Key other = __shfl_xor(best, delta, lanes);
            const unsigned other_lane = __shfl_xor(winner, delta, lanes);
            if (other < best || (other == best && other_lane < winner)) {
                best = other;
                winner = other_lane;
            }
        }
        if (best != pops[i].expected) {
            if (!lane) mismatch[blockIdx.x] = i + 1;
            return;
        }
        if (lane == winner) {
            const Key last = heap[(--size) * lanes];
            Index slot = 0;
            while (slot < size / 2) {
                Index child = 2 * slot + 1;
                if (child + 1 < size && heap[(child + 1) * lanes] < heap[child * lanes]) ++child;
                if (last <= heap[child * lanes]) break;
                heap[slot * lanes] = heap[child * lanes];
                slot = child;
            }
            heap[slot * lanes] = last;
        }
    }
    if (!lane) mismatch[blockIdx.x] = 0;
}

void require(hipError_t status) {
    if (status != hipSuccess) throw std::runtime_error(hipGetErrorString(status));
}
template<class T> struct Buffer {
    T* ptr{};
    explicit Buffer(size_t n) { require(hipMalloc(&ptr, n * sizeof(T))); }
    explicit Buffer(const std::vector<T>& v) : Buffer(v.size()) {
        require(hipMemcpy(ptr, v.data(), v.size() * sizeof(T), hipMemcpyHostToDevice));
    }
    ~Buffer() { hipFree(ptr); }
    Buffer(const Buffer&) = delete;
    Buffer& operator=(const Buffer&) = delete;
};
void cpu_replay(const Trace& t, kr::detail::RadixHeap& heap) {
    for (const Window& w : t.windows) {
        heap.clear();
        Index p = w.first_push;
        for (Index i = w.first_pop; i < w.end_pop; ++i) {
            while (p < t.pops[i].end) heap.push(t.pushes[p++]);
            if (heap.pop() != t.pops[i].expected) throw std::runtime_error("CPU pop mismatch");
        }
    }
}

int main(int argc, char** argv) {
    try {
        if (argc != 2) throw std::runtime_error("expected one HRQ1 trace file");
        auto t = load(argv[1]);
        hipDeviceProp_t device{};
        int count = 0, ordinal = 0;
        require(hipGetDeviceCount(&count));
        for (; ordinal < count; ++ordinal) {
            require(hipGetDeviceProperties(&device, ordinal));
            if (!device.integrated && device.warpSize == 32) break;
        }
        if (ordinal == count) throw std::runtime_error("this experiment requires a discrete 32-lane GPU");
        require(hipSetDevice(ordinal));
        Buffer<Window> windows(t.windows);
        Buffer<Pop> pops(t.pops);
        Buffer<Key> pushes(t.pushes), scratch(t.scratch_size);
        Buffer<Index> mismatch(t.windows.size());
        std::vector<Index> errors(t.windows.size());
        kr::detail::RadixHeap heap;
        std::cout << "ready " << t.windows.size() << ' ' << t.pushes.size() << ' ' << t.pops.size()
                  << ' ' << device.name << std::endl;
        for (std::string mode; std::getline(std::cin, mode);) {
            const auto start = std::chrono::steady_clock::now();
            if (mode == "cpu") {
                cpu_replay(t, heap);
            } else {
                const dim3 blocks(static_cast<unsigned>(t.windows.size()));
                if (mode == "wave") {
                    replay<32><<<blocks, 32>>>(windows.ptr, pops.ptr, pushes.ptr, scratch.ptr, mismatch.ptr);
                } else if (mode == "lane") {
                    replay<1><<<blocks, 1>>>(windows.ptr, pops.ptr, pushes.ptr, scratch.ptr, mismatch.ptr);
                } else throw std::runtime_error("unknown replay mode");
                require(hipGetLastError());
                require(hipMemcpy(errors.data(), mismatch.ptr, errors.size() * sizeof(Index), hipMemcpyDeviceToHost));
                for (Index error : errors) if (error)
                    throw std::runtime_error("HIP pop mismatch at record " + std::to_string(error - 1));
            }
            std::cout << std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count()
                      << std::endl;
        }
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
