// SPDX-License-Identifier: AGPL-3.0-or-later
#import <Metal/Metal.h>
#include "live_refill.hpp"
#include "refill_source.hpp"
#include "refill_input.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace kr::detail {
namespace {
using Buffer = id<MTLBuffer>;
using Pipeline = id<MTLComputePipelineState>;
struct DeviceFailure : std::runtime_error { using std::runtime_error::runtime_error; };

struct Scratch {
    uint32_t capacity = 0;
    Buffer keys, minima, pivot, tags, offsets, totals, output;
};

struct Engine {
    id<MTLDevice> device;
    id<MTLCommandQueue> queue;
    NSArray<Pipeline>* pipelines;
    Scratch scratch{};
    bool unavailable = false;
    bool enabled = false;
    bool audit = false;
    size_t calls = 0, keys = 0, checked = 0, fallbacks = 0;
    Engine() {
        const char* name = std::getenv("HR_GPU_ENGINE");
        enabled = name && std::strcmp(name, "metal") == 0;
        const char* flag = std::getenv("HR_REFILL_AUDIT");
        audit = flag && std::strcmp(flag, "1") == 0;
    }
    ~Engine() {
        if (enabled)
            std::fprintf(stderr, "hr_live_refill_total %zu %zu %zu %zu\n", calls, keys, checked, fallbacks);
    }

    void prepare(uint32_t n) {
        if (!pipelines) {
            device = MTLCreateSystemDefaultDevice();
            queue = [device newCommandQueue];
            NSError* err = nil;
            auto source = [NSString stringWithUTF8String:refill_source];
            auto lib = [device newLibraryWithSource:source options:nil error:&err];
            if (!lib || !queue) throw DeviceFailure(err.localizedDescription.UTF8String ?: "Metal unavailable");
            NSMutableArray<Pipeline>* stages = [NSMutableArray array];
            for (NSString* name in @[@"tile_min", @"final_min", @"classify", @"prefix", @"scatter"]) {
                auto fn = [lib newFunctionWithName:name];
                auto pipe = fn ? [device newComputePipelineStateWithFunction:fn error:&err] : nil;
                if (!pipe || pipe.maxTotalThreadsPerThreadgroup < 64)
                    throw DeviceFailure(err.localizedDescription.UTF8String ?: "missing pipeline");
                [stages addObject:pipe];
            }
            pipelines = [stages copy];
            std::fprintf(stderr, "hr_live_refill_device %s\n", device.name.UTF8String);
        }
        if (scratch.capacity >= n) return;
        auto alloc = [&](size_t bytes) -> Buffer {
            auto buf = [device newBufferWithLength:bytes options:MTLResourceStorageModeShared];
            if (!buf) throw DeviceFailure("Metal scratch allocation failed");
            return buf;
        };
        // Geometric growth across neighboring sizes without rounding up to a second full image.
        size_t capacity = std::max<size_t>(n, scratch.capacity + size_t(scratch.capacity) / 2);
        capacity = std::min<size_t>(capacity, UINT32_MAX);
        size_t groups = 1 + (capacity - 1) / 64;
        scratch = {static_cast<uint32_t>(capacity), alloc(capacity * 8), alloc(groups * 8), alloc(8),
                   alloc(capacity * 4), alloc(groups * 65 * 4), alloc(65 * 4), alloc(capacity * 8)};
    }

    void execute(const std::vector<uint64_t>& input) {
        const auto n = static_cast<uint32_t>(input.size());
        prepare(n);
        auto& s = scratch;
        uint32_t groups = 1 + (n - 1) / 64;
        std::memcpy(s.keys.contents, input.data(), size_t(n) * 8);
        auto cmd = [queue commandBuffer];
        auto dispatch = [&](unsigned stage, uint32_t tiles, NSArray<Buffer>* args, uint32_t scalar) {
            auto enc = [cmd computeCommandEncoder];
            if (!enc) throw DeviceFailure("Metal encoder unavailable");
            [enc setComputePipelineState:pipelines[stage]];
            unsigned slot = 0;
            for (Buffer arg in args) {
                if (slot == 1) ++slot;
                [enc setBuffer:arg offset:0 atIndex:slot++];
            }
            [enc setBytes:&scalar length:sizeof(scalar) atIndex:1];
            [enc dispatchThreadgroups:MTLSizeMake(tiles,1,1) threadsPerThreadgroup:MTLSizeMake(64,1,1)];
            [enc endEncoding];
        };
        dispatch(0, groups, @[s.keys, s.minima], n);
        dispatch(1, 1, @[s.minima, s.pivot], groups);
        dispatch(2, groups, @[s.keys, s.pivot, s.tags, s.offsets], n);
        dispatch(3, 65, @[s.offsets, s.totals], groups);
        dispatch(4, groups, @[s.keys, s.tags, s.offsets, s.totals, s.output], n);
        [cmd commit]; [cmd waitUntilCompleted];
        if (cmd.status != MTLCommandBufferStatusCompleted)
            throw DeviceFailure(cmd.error.localizedDescription.UTF8String ?: "Metal command failed");
    }
};
}  // namespace

bool metal_refill(std::vector<uint64_t> (&buckets)[65], unsigned source, uint64_t& pivot,
                  uint64_t& non_empty) {
    auto& input = buckets[source];
    thread_local Engine engine;
    if (!engine.enabled) return false;
    if (engine.unavailable || input.size() > UINT32_MAX) {
        ++engine.fallbacks;
        return false;
    }
    @autoreleasepool {
        try {
            engine.execute(input);
        } catch (const DeviceFailure& e) {
            std::fprintf(stderr, "hr_live_refill_unavailable %s\n", e.what());
            engine.unavailable = true;
            ++engine.fallbacks;
            return false;
        }
        auto& s = engine.scratch;
        auto minimum = *static_cast<const uint64_t*>(s.pivot.contents);
        auto* totals = static_cast<const uint32_t*>(s.totals.contents);
        auto* out = static_cast<const uint64_t*>(s.output.contents);
        uint64_t sum = 0, mask = 0;
        for (unsigned b = 0; b < 65; ++b) {
            if (b >= source && totals[b]) throw std::runtime_error("GPU refill above source bucket");
            if (b < source && !buckets[b].empty()) throw std::runtime_error("occupied lower bucket");
            sum += totals[b];
            if (b && totals[b]) mask |= uint64_t{1} << (b - 1);
        }
        if (sum != input.size() || !totals[0] || minimum <= pivot ||
            static_cast<unsigned>(std::bit_width(minimum ^ pivot)) != source)
            throw std::runtime_error("GPU refill returned invalid minimum or counts");
        if (engine.audit) {
            auto cpu = refill::partition(input);
            for (unsigned b = 0; b < 65; ++b)
                if (totals[b] != cpu.counts[b] + (b == 0)) throw std::runtime_error("GPU bucket count differs");
            if (cpu.minimum != minimum || !std::equal(cpu.survivors.begin(), cpu.survivors.end(), out))
                throw std::runtime_error("GPU stable refill differs");
            engine.checked += input.size() - 1;
        }
        const size_t n = input.size();
        // Reserve all host destinations before changing a single bucket's contents.
        for (unsigned b = 0; b < source; ++b) buckets[b].reserve(totals[b] - (b == 0));
        for (unsigned b = 0; b < source; ++b) {
            const size_t count = totals[b] - (b == 0);
            if (count) buckets[b].assign(out, out + count);
            out += count;
        }
        if (engine.audit)
            std::fprintf(stderr, "hr_live_refill_checked %u %zu %llu %llu\n", source, n,
                         static_cast<unsigned long long>(minimum), static_cast<unsigned long long>(mask));
        input.clear();
        pivot = minimum;
        non_empty |= mask;
        ++engine.calls;
        engine.keys += n;
        return true;
    }
}
}  // namespace kr::detail
