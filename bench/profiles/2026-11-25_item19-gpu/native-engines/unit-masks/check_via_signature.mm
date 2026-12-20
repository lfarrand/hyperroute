// SPDX-License-Identifier: AGPL-3.0-or-later
#import <Metal/Metal.h>
#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <vector>

int main(int argc, char** argv) {
    @autoreleasepool {
        if (argc != 5) return 2;
        const size_t nx = std::stoul(argv[3]), ny = std::stoul(argv[4]);
        if (!nx || !ny || nx > UINT32_MAX / ny) return 2;
        if (std::filesystem::file_size(argv[2]) != nx * ny * sizeof(int32_t)) return 2;
        std::vector<int32_t> owners(nx * ny);
        std::ifstream file(argv[2], std::ios::binary);
        if (!file.read(reinterpret_cast<char*>(owners.data()), owners.size() * sizeof(int32_t))) return 2;
        const size_t sx = (nx + 3) / 4, squares = sx * ((ny + 3) / 4);
        NSError* error = nil;
        auto device = MTLCreateSystemDefaultDevice();
        auto source = [NSString stringWithContentsOfFile:@(argv[1]) encoding:NSUTF8StringEncoding error:&error];
        if (!source || !device) return 2;
        auto library = [device newLibraryWithSource:source options:nil error:&error];
        auto fn = [library newFunctionWithName:@"via_signatures"];
        auto pipe = fn ? [device newComputePipelineStateWithFunction:fn error:&error] : nil;
        if (!pipe) { NSLog(@"%@", error); return 2; }
        auto queue = [device newCommandQueue];
        auto input = [device newBufferWithBytes:owners.data() length:owners.size()*sizeof(int32_t)
                                       options:MTLResourceStorageModeShared];
        auto output = [device newBufferWithLength:squares*sizeof(uint32_t) options:MTLResourceStorageModeShared];
        auto cmd = [queue commandBuffer];
        auto enc = [cmd computeCommandEncoder];
        if (!input || !output || !enc) return 2;
        // Form the oracle cell by cell in row order, independently of the kernel's square iteration.
        std::vector<uint32_t> expected(squares);
        for (size_t y = 0; y < ny; ++y) for (size_t x = 0; x < nx; ++x) {
            const auto id = owners[y*nx+x];
            auto& mask = expected[(y/4)*sx+x/4];
            if (id >= 0) mask |= uint32_t{1} << (id & 31);
            else if (id == -1) mask = UINT32_MAX;
            else if (id != -2) return 2;
        }
        auto* masks = static_cast<uint32_t*>(output.contents);
        std::transform(expected.begin(), expected.end(), masks, [](uint32_t v){ return ~v; });
        const uint32_t dims[] = {static_cast<uint32_t>(nx), static_cast<uint32_t>(ny)};
        [enc setComputePipelineState:pipe];
        [enc setBuffer:input offset:0 atIndex:0];
        [enc setBuffer:output offset:0 atIndex:1];
        [enc setBytes:dims length:sizeof(dims) atIndex:2];
        [enc dispatchThreads:MTLSizeMake(squares,1,1) threadsPerThreadgroup:MTLSizeMake(pipe.threadExecutionWidth,1,1)];
        [enc endEncoding];
        [cmd commit];
        [cmd waitUntilCompleted];
        if (cmd.status != MTLCommandBufferStatusCompleted) { NSLog(@"%@", cmd.error); return 1; }
        if (!std::equal(expected.begin(), expected.end(), masks)) return 1;
        std::cout << device.name.UTF8String << '\t' << squares << '\t'
                  << std::count(expected.begin(), expected.end(), 0u) << '\t'
                  << std::count(expected.begin(), expected.end(), UINT32_MAX) << '\n';
    }
}
