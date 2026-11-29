// SPDX-License-Identifier: AGPL-3.0-or-later
#import <Metal/Metal.h>
#include "batch.hpp"
#include <iostream>
#include <cstring>

using namespace indexed_search;
int main(int argc, char** argv) {
    @autoreleasepool {
        try {
            if (argc < 4) throw std::runtime_error("usage: check-metal library.metallib new-trace.txt windows...");
            Batch batch;
            for (int k = 3; k < argc; ++k) batch.add(argv[k]);
            id<MTLDevice> device = MTLCreateSystemDefaultDevice();
            NSError* error = nil;
            auto lib = [device newLibraryWithURL:[NSURL fileURLWithPath:[NSString stringWithUTF8String:argv[1]]] error:&error];
            auto fn = [lib newFunctionWithName:@"route"];
            if (!fn) throw std::runtime_error(error ? error.localizedDescription.UTF8String : "missing route kernel");
            auto pipeline = [device newComputePipelineStateWithFunction:fn error:&error];
            if (!pipeline || pipeline.threadExecutionWidth != 32)
                throw std::runtime_error(error ? error.localizedDescription.UTF8String : "requires a 32-lane SIMD group");
            const auto storage = MTLResourceStorageModeShared;
            auto windows = [device newBufferWithBytes:batch.windows.data() length:batch.windows.size()*sizeof(Window) options:storage];
            auto cells = [device newBufferWithBytes:batch.cells.data() length:batch.cells.size()*sizeof(Cell) options:storage];
            auto state = [device newBufferWithLength:batch.cells.size()*sizeof(Node) options:storage];
            auto heaps = [device newBufferWithLength:std::size_t(batch.heap_keys)*8 options:storage];
            auto traces = [device newBufferWithLength:std::size_t(batch.trace_keys)*8 options:storage];
            auto paths = [device newBufferWithLength:batch.cells.size()*sizeof(U) options:storage];
            auto results = [device newBufferWithLength:batch.jobs.size()*sizeof(Result) options:storage];
#ifdef HR_INDEXED_SEED_LIST
            auto seeds = [device newBufferWithLength:std::max<std::size_t>(1,batch.seeds.size()) * sizeof(Seed) options:storage];
            if (!seeds) throw std::runtime_error("Metal seed allocation failed");
            if (!batch.seeds.empty()) std::memcpy(seeds.contents, batch.seeds.data(), batch.seeds.size()*sizeof(Seed));
#endif
            auto queue = [device newCommandQueue];
            auto cmd = [queue commandBuffer];
            auto enc = [cmd computeCommandEncoder];
            if (!windows || !cells || !state || !heaps || !traces || !paths || !results || !enc)
                throw std::runtime_error("Metal allocation or encoder failed");
#ifdef HR_INDEXED_LAZY_STATE
            std::memset(state.contents, 0xa5, state.length);
            std::memset(heaps.contents, 0xff, heaps.length);
#endif
            [enc setComputePipelineState:pipeline];
            NSArray<id<MTLBuffer>>* buffers = @[windows,cells,state,heaps,traces,paths,results];
            for (unsigned i = 0; i < buffers.count; ++i) [enc setBuffer:buffers[i] offset:0 atIndex:i];
#ifdef HR_INDEXED_SEED_LIST
            [enc setBuffer:seeds offset:0 atIndex:7];
#endif
            [enc dispatchThreadgroups:MTLSizeMake(batch.jobs.size(),1,1) threadsPerThreadgroup:MTLSizeMake(32,1,1)];
            [enc endEncoding];
            [cmd commit];
            [cmd waitUntilCompleted];
            if (cmd.status != MTLCommandBufferStatusCompleted)
                throw std::runtime_error(cmd.error ? cmd.error.localizedDescription.UTF8String : "kernel failed");
            std::ofstream out(argv[2]);
            out.exceptions(std::ios::failbit | std::ios::badbit);
            batch.check(out, static_cast<const Result*>(results.contents), static_cast<const U*>(paths.contents),
                        static_cast<const std::uint64_t*>(traces.contents));
#ifdef HR_INDEXED_PACKED_MIN
            const auto* counts = static_cast<const Result*>(results.contents);
            for (std::size_t i = 0; i < batch.jobs.size(); ++i) {
                if (counts[i].packed_offset > counts[i].taken) throw std::runtime_error("invalid packed-pop count");
#ifdef HR_INDEXED_PREDICT_LANE
                const char* label = "lane-hit ";
#else
                const char* label = "band ";
#endif
                std::cout << label << i << ' ' << counts[i].taken << ' ' << counts[i].packed_offset << '\n';
            }
#endif
#ifdef HR_INDEXED_LAZY_STATE
            const auto* nodes = static_cast<const Node*>(state.contents);
            Node poison;
            std::memset(&poison, 0xa5, sizeof(poison));
            for (std::size_t i = 0; i < batch.windows.size(); ++i) {
                const auto& window = batch.windows[i];
                std::cout << "touched " << i << ' ';
                const char hex[] = "0123456789abcdef";
                for (unsigned first = 0; first < window.count; first += 8) {
                    unsigned byte = 0;
                    for (unsigned bit = 0; bit < 8 && first + bit < window.count; ++bit)
                        if (std::memcmp(nodes + window.base + first + bit, &poison, sizeof(Node)))
                            byte |= 1u << bit;
                    std::cout << hex[byte >> 4] << hex[byte & 15];
                }
                std::cout << '\n';
            }
#endif
            std::cout << batch.jobs.size() << " complete windows on " << device.name.UTF8String << '\n';
        } catch (const std::exception& e) {
            std::cerr << e.what() << '\n';
            return 1;
        }
    }
}
