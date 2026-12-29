// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#import <Metal/Metal.h>

#include <bit>
#include <cmath>
#include <cstdint>
#include <random>

#include <catch2/catch_test_macros.hpp>

namespace {
constexpr const char* arithmetic =
#include "fdtd_yee_metal.inc"
R"metal(
kernel void check_arithmetic(device ulong* data [[buffer(0)]], uint i [[thread_position_in_grid]]) {
    device ulong* p = data + i * 5;
    p[2] = plus64(p[0], p[1]);
    p[3] = times64(p[0], p[1]);
    p[4] = divide_spacing(p[0], p[1]);
}
)metal";
}  // namespace

TEST_CASE("Metal binary64 rounds cancellation and subnormal results like the CPU", "[.][fdtd_metal]") {
    @autoreleasepool {
        auto device = MTLCreateSystemDefaultDevice();
        REQUIRE(device != nil);
        NSError* error = nil;
        auto source = [NSString stringWithUTF8String:arithmetic];
        auto lib = [device newLibraryWithSource:source options:nil error:&error];
        REQUIRE(lib != nil);
        auto function = [lib newFunctionWithName:@"check_arithmetic"];
        auto pipeline = [device newComputePipelineStateWithFunction:function error:&error];
        REQUIRE(pipeline != nil);
        constexpr unsigned count = 1 << 20;
        auto buffer = [device newBufferWithLength:count * 5 * sizeof(double) options:MTLResourceStorageModeShared];
        REQUIRE(buffer != nil);
        auto* data = static_cast<double*>(buffer.contents);
        std::mt19937_64 random(546);
        for (unsigned i = 0; i < count; ++i) {
            double a = std::bit_cast<double>(random());
            double b = std::abs(std::bit_cast<double>(random()));
            if (i % 4 == 0) a = -b;
            if (i % 4 == 1) a = -std::nextafter(b, 0.);
            if (i % 4 == 2) b = std::bit_cast<double>((random() >> 12) | 1ull);
            data[5 * i] = a;
            data[5 * i + 1] = std::isfinite(b) && b > 0 ? b : 1.;
        }
        auto queue = [device newCommandQueue];
        auto command = [queue commandBuffer];
        auto encoder = [command computeCommandEncoder];
        REQUIRE(encoder != nil);
        [encoder setComputePipelineState:pipeline];
        [encoder setBuffer:buffer offset:0 atIndex:0];
        [encoder dispatchThreadgroups:MTLSizeMake(count / 64, 1, 1) threadsPerThreadgroup:MTLSizeMake(64, 1, 1)];
        [encoder endEncoding];
        [command commit];
        [command waitUntilCompleted];
        REQUIRE(command.status == MTLCommandBufferStatusCompleted);
        for (unsigned i = 0; i < count; ++i) {
            const auto* p = data + 5 * i;
            const double a = p[0], b = p[1];
            const double reference[] = {a + b, a * b, a / b};
            for (int j = 0; j < 3; ++j) {
                const auto expected = reference[j], actual = p[2 + j];
                if (std::isnan(expected) && std::isnan(actual)) continue;
                if (std::bit_cast<std::uint64_t>(expected) == std::bit_cast<std::uint64_t>(actual)) continue;
                CAPTURE(i, j, a, b, expected, actual);
                FAIL("Metal binary64 mismatch");
            }
        }
    }
}
