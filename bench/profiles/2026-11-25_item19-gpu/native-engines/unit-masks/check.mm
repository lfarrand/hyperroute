// SPDX-License-Identifier: AGPL-3.0-or-later
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include "../coarse-square-replay/replay.hpp"
#include <cstdio>

int main(int argc, char** argv) {
    if (argc < 3) return 2;
    @autoreleasepool {
        NSError* error = nil;
        auto gpu = MTLCreateSystemDefaultDevice();
        auto source = [NSString stringWithContentsOfFile:@(argv[1]) encoding:NSUTF8StringEncoding error:&error];
        if (!gpu || !source) return 2;
        auto library = [gpu newLibraryWithSource:source options:nil error:&error];
        auto kernel = [library newFunctionWithName:@"unit_masks"];
        auto pipe = kernel ? [gpu newComputePipelineStateWithFunction:kernel error:&error] : nil;
        if (!pipe || pipe.threadExecutionWidth % 16 || pipe.maxTotalThreadsPerThreadgroup < 128) {
            NSLog(@"unit mask pipeline unavailable: %@", error);
            return 2;
        }
        auto queue = [gpu newCommandQueue];
        std::printf("device %s\n", gpu.name.UTF8String);
        for (int i = 2; i < argc; ++i) {
            auto batch = squares::load(argv[i]); // Recomputes every original scalar cost.
            const auto count = static_cast<unsigned>(batch.input.size());
            auto input = [gpu newBufferWithBytes:batch.input.data() length:count * sizeof(squares::Input)
                                         options:MTLResourceStorageModeShared];
            auto output = [gpu newBufferWithLength:4 * count * sizeof(unsigned) options:MTLResourceStorageModeShared];
            auto command = [queue commandBuffer];
            auto encoder = [command computeCommandEncoder];
            if (!input || !output || !encoder) return 2;
            [encoder setComputePipelineState:pipe];
            [encoder setBuffer:input offset:0 atIndex:0];
            [encoder setBuffer:output offset:0 atIndex:1];
            [encoder setBytes:&count length:sizeof(count) atIndex:2];
            [encoder dispatchThreadgroups:MTLSizeMake((count+7)/8,1,1)
                    threadsPerThreadgroup:MTLSizeMake(128,1,1)];
            [encoder endEncoding];
            [command commit];
            [command waitUntilCompleted];
            if (command.status != MTLCommandBufferStatusCompleted) {
                NSLog(@"%@", command.error);
                return 1;
            }
            const auto* masks = static_cast<const unsigned*>(output.contents);
            unsigned unit_cost = 0, certified = 0, impassable = 0, infinite = 0;
            for (unsigned j = 0; j < count; ++j) {
                const auto& s = batch.input[j];
                unsigned mask = 0, banned = 0, occupied = 0;
                for (unsigned k = 0; k < 16; ++k) {
                    const bool free = (s.cell[k] & 0x0fffffffu) == 0x0fffffffu;
                    const bool blocked = (s.cell[k] & 0x10000000u) != 0;
                    if (blocked) banned |= 1u << k;
                    if (s.occupancy[k]) occupied |= 1u << k;
                    if (free && !blocked && s.occupancy[k] == 0 && s.history[k] == 0)
                        mask |= 1u << k;
                }
                const auto* bits = masks + 4*j;
                if (bits[0] != mask || bits[1] != banned || bits[2] != occupied) throw std::runtime_error("mask bits differ");
                const bool unit = batch.expected[j] == std::bit_cast<unsigned>(1.0f);
                unit_cost += unit;
                const bool unreachable = batch.expected[j] == std::bit_cast<unsigned>(std::numeric_limits<float>::infinity());
                infinite += unreachable;
                const unsigned legal = s.active & (~bits[1] | s.terminals) & (batch.params[1] ? ~bits[2] : ~0u);
                if (!legal) {
                    if (!unreachable) throw std::runtime_error("false impassable answer");
                    ++impassable;
                }
                if ((bits[0] & s.active) != 0) {
                    if (!unit) throw std::runtime_error("false unit-cost answer");
                    ++certified;
                }
            }
            std::printf("%s requests %u scalar_unit %u certified %u infinite %u impassable %u\n",
                        argv[i], count, unit_cost, certified, infinite, impassable);
        }
    }
}
