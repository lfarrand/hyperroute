// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#import <Metal/Metal.h>

#include "fdtd_kernel.hpp"

#include <cstdio>
#include <cstring>

namespace kr::detail {
namespace {
constexpr const char* source =
#include "fdtd_yee_metal.inc"
;

// The shader reads the host layout as 64-bit words.
static_assert(sizeof(FieldSpan) == 32 && sizeof(FieldCoefficients) == 88 && sizeof(Difference) == 40);
static_assert(Difference::zero == 0x7fffffffffffffff);

struct SharedFields final : MetalFields {
    id<MTLBuffer> buffer;
    id<MTLCommandQueue> queue;
    id<MTLComputePipelineState> update, transform;
    std::size_t nodes, spans_offset, table_offset;
    std::array<std::size_t, 4> counts{};

    double* contents() override { return static_cast<double*>(buffer.contents); }

    void dispatch(std::size_t offset, std::size_t count) {
        @autoreleasepool {
            auto command = [queue commandBuffer];
            auto encoder = [command computeCommandEncoder];
            if (!encoder) throw FieldRefusal("Metal command encoder unavailable");
            const auto lanes = MTLSizeMake(64, 1, 1);
            if (count) {
                [encoder setComputePipelineState:transform];
                [encoder setBuffer:buffer offset:offset * sizeof(double) atIndex:0];
                [encoder setBytes:&count length:sizeof(count) atIndex:1];
                [encoder dispatchThreadgroups:MTLSizeMake((count + 63) / 64, 1, 1) threadsPerThreadgroup:lanes];
            } else {
                [encoder setComputePipelineState:update];
                [encoder setBuffer:buffer offset:0 atIndex:0];
                [encoder setBytes:&nodes length:sizeof(nodes) atIndex:3];
                // A serial encoder completes both H groups before E reads H.
                auto start = spans_offset;
                for (auto n : counts) {
                    if (!n) continue;
                    [encoder setBuffer:buffer offset:start atIndex:1];
                    [encoder setBuffer:buffer offset:table_offset atIndex:2];
                    [encoder dispatchThreadgroups:MTLSizeMake(n, 1, 1) threadsPerThreadgroup:lanes];
                    start += n * sizeof(FieldSpan);
                }
            }
            [encoder endEncoding];
            [command commit];
            [command waitUntilCompleted];
            if (command.status != MTLCommandBufferStatusCompleted)
                throw FieldRefusal(command.error ? command.error.localizedDescription.UTF8String : "Metal command failed");
        }
    }

    void step() override { dispatch(0, 0); }
    void sum(std::size_t offset, std::size_t count) override {
        if (count) dispatch(offset, count);
    }
};
}  // namespace

std::unique_ptr<MetalFields> open_metal_fields(const FdtdOptions& options, FdtdProfile& profile,
                                             std::size_t nodes, std::size_t bytes, std::size_t words,
                                             const std::array<std::vector<FieldSpan>, 4>& groups,
                                             std::span<const FieldCoefficients> table) {
    @autoreleasepool {
        auto device = MTLCreateSystemDefaultDevice();
        if (!device || ![device supportsFamily:MTLGPUFamilyApple1])
            throw FieldRefusal("Apple Metal GPU unavailable");
        auto& info = profile.device;
        std::snprintf(info.name, sizeof info.name, "%s", device.name.UTF8String);
        std::snprintf(info.driver, sizeof info.driver, "macOS %s",
                      NSProcessInfo.processInfo.operatingSystemVersionString.UTF8String);
        info.flags.unified_memory = gpu::flag(device.hasUnifiedMemory);
        info.flags.int64 = gpu::Flag::Yes;
        info.flags.float64 = gpu::Flag::No;
        info.flags.max_buffer_bytes = device.maxBufferLength;
        profile.precision = "binary64 (software)";
        auto reason = gpu::missing_flags({.unified_memory = true, .int64 = true, .buffer_bytes = bytes}, info.flags);
        if (!options.device_name.empty() && options.device_name != info.name) reason += " device name mismatch";
        if (!reason.empty()) throw FieldRefusal(std::string(info.name) + ": " + reason);
        constexpr auto limit = std::numeric_limits<std::uint32_t>::max();
        if (profile.spans > limit || words > limit) throw FieldRefusal("Metal dispatch limit exceeded");

        NSError* error = nil;
        auto lib = [device newLibraryWithSource:[NSString stringWithUTF8String:source] options:nil error:&error];
        if (!lib) throw FieldRefusal(error ? error.localizedDescription.UTF8String : "Metal compilation failed");
        const auto pipeline = [&](NSString* name) {
            auto function = [lib newFunctionWithName:name];
            if (!function) throw FieldRefusal("Metal field function unavailable");
            auto state = [device newComputePipelineStateWithFunction:function error:&error];
            if (!state) throw FieldRefusal(error ? error.localizedDescription.UTF8String : "Metal pipeline failed");
            if (state.maxTotalThreadsPerThreadgroup < 64) throw FieldRefusal("Metal needs 64 lanes");
            return state;
        };
        auto fields = std::make_unique<SharedFields>();
        fields->update = pipeline(@"update_spans");
        fields->transform = pipeline(@"add_phasors");
        fields->queue = [device newCommandQueue];
        fields->buffer = [device newBufferWithLength:bytes options:MTLResourceStorageModeShared];
        if (!fields->queue || !fields->buffer) throw FieldRefusal("Metal allocation failed");
        fields->nodes = nodes;
        fields->spans_offset = words * sizeof(double);
        auto* base = static_cast<std::byte*>(fields->buffer.contents);
        std::memset(base, 0, fields->spans_offset);
        auto offset = fields->spans_offset;
        for (std::size_t i = 0; i < groups.size(); ++i) {
            fields->counts[i] = groups[i].size();
            if (groups[i].empty()) continue;
            const auto size = groups[i].size() * sizeof(FieldSpan);
            std::memcpy(base + offset, groups[i].data(), size);
            offset += size;
        }
        fields->table_offset = offset;
        if (!table.empty()) std::memcpy(base + offset, table.data(), table.size_bytes());
        return fields;
    }
}
}  // namespace kr::detail
