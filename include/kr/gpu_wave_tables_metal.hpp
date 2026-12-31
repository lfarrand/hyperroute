// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace kr::gpu::metal {

// Build with KR_METAL_TABLES and the ARC Objective-C++ implementation for live dispatch.
// Without it, automatic selection reports the refusal and evaluates the same inputs on CPU.
enum class Mode { cpu, automatic, required };
struct Dispatch {
    std::string backend = "cpu", device_name, reason;
    unsigned identical_buffers = 0;
};

namespace detail {
std::size_t page_bytes(std::size_t bytes);
void* allocate_pages(std::size_t bytes);
void free_pages(void* ptr) noexcept;
} // namespace detail

// Use these vectors as the original storage for the frozen maps. Each allocation owns
// whole VM pages, including the unused tail. Dispatch is synchronous.
template <class T> struct PageAllocator {
    using value_type = T;
    PageAllocator() = default;
    template <class U> PageAllocator(const PageAllocator<U>&) noexcept {}
    template <class U> bool operator==(const PageAllocator<U>&) const noexcept { return true; }
    T* allocate(std::size_t count) {
        if (count > SIZE_MAX / sizeof(T)) throw std::bad_array_new_length();
        return static_cast<T*>(detail::allocate_pages(count * sizeof(T)));
    }
    void deallocate(T* p, std::size_t) noexcept { detail::free_pages(p); }
};
template <class T> using Pages = std::vector<T, PageAllocator<T>>;

struct Offset {
    int16_t dx, dy;
};
struct Wave {
    uint32_t width, height, layers; // x fastest, then y, then layer
    Pages<Offset> disk;             // padded track footprint, including the centre
    Pages<uint32_t> cells;          // GridRouter static_cell_ words
    Pages<uint16_t> count;
    // CPU exact vertex conflict for rim-only hits, union over class members.
    // Stamped-net corrections still belong to the lookup on the CPU.
    Pages<uint8_t> rim_conflict;
};
struct Occupancy {
    Dispatch run;
    Pages<uint32_t> blocker; // UINT32_MAX free, UINT32_MAX-1 blocked, else owner
    Pages<uint16_t> maximum;
};
Occupancy occupancy(const Wave&, Mode = Mode::automatic);

// One vertex per layer cell. Supply the legal FORWARD steps and via landings in
// CSR order, with directed layer/direction prices in integer units rounded down.
// Keep every legal move. Omit nonnegative bend, history and congestion costs.
// Every real suffix then projects to a walk costing at least this minimum.
struct Edge {
    uint32_t to, cost;
};
struct StaticGraph {
    Pages<uint32_t> row;
    Pages<Edge> edges;
    Pages<uint32_t> goals;
    // Limit synchronous GPU rounds on long thin graphs. Automatic mode
    // discards unfinished labels and reruns exact CPU Dijkstra.
    uint32_t max_metal_rounds = UINT32_MAX;
};
struct Distances {
    Dispatch run;
    Pages<uint64_t> cost; // UINT64_MAX for unreachable cells
};
Distances distances(const StaticGraph&, Mode = Mode::automatic);

} // namespace kr::gpu::metal

#if defined(__OBJC__) && defined(KR_METAL_TABLES)
#import <Metal/Metal.h>
#include <stdexcept>

namespace kr::gpu::metal::detail {
// Synchronous so the caller can immediately reuse or release the host pages.
struct Device {
    id<MTLDevice> gpu = MTLCreateSystemDefaultDevice();
    id<MTLCommandQueue> queue = [gpu newCommandQueue];

    Device() {
        if (!queue || !gpu.hasUnifiedMemory) throw std::runtime_error("unified Metal device unavailable");
    }
    id<MTLComputePipelineState> pipeline(const char* source, NSString* name) const {
        NSError* error = nil;
        auto options = [MTLCompileOptions new];
        if (@available(macOS 15.0, *))
            options.mathMode = MTLMathModeSafe;
        else {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
            options.fastMathEnabled = NO;
#pragma clang diagnostic pop
        }
        auto lib = [gpu newLibraryWithSource:@(source) options:options error:&error];
        auto fn = [lib newFunctionWithName:name];
        auto state = fn ? [gpu newComputePipelineStateWithFunction:fn error:&error] : nil;
        if (!state)
            throw std::runtime_error(error ? error.localizedDescription.UTF8String : "Metal pipeline unavailable");
        return state;
    }
    id<MTLBuffer> buffer(std::size_t bytes) const {
        if (bytes > gpu.maxBufferLength) throw std::runtime_error("Metal buffer limit exceeded");
        auto b = [gpu newBufferWithLength:bytes options:MTLResourceStorageModeShared];
        if (!b) throw std::runtime_error("Metal allocation failed");
        return b;
    }
    static void finish(id<MTLCommandBuffer> cmd) {
        [cmd commit];
        [cmd waitUntilCompleted];
        if (!cmd || cmd.status != MTLCommandBufferStatusCompleted)
            throw std::runtime_error(cmd.error ? cmd.error.localizedDescription.UTF8String
                                               : "Metal command failed");
    }
    template <class Encode> void launch(id<MTLComputePipelineState> state, std::size_t n, Encode bind) const {
        auto cmd = [queue commandBuffer];
        auto enc = [cmd computeCommandEncoder];
        if (!enc) throw std::runtime_error("Metal encoder unavailable");
        [enc setComputePipelineState:state];
        bind(enc);
        auto width = std::min<NSUInteger>(128, state.maxTotalThreadsPerThreadgroup);
        [enc dispatchThreads:MTLSizeMake(n, 1, 1) threadsPerThreadgroup:MTLSizeMake(width, 1, 1)];
        [enc endEncoding];
        finish(cmd);
    }
};
} // namespace kr::gpu::metal::detail
#endif
