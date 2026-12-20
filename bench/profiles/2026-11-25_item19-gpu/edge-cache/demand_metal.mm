// SPDX-License-Identifier: AGPL-3.0-or-later
#import <Metal/Metal.h>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <vector>

void metal_edge_replay(int nx, int ny, int nl, const int32_t* slots, const std::vector<int32_t>& offsets,
                       const std::vector<int32_t>& ids, const std::vector<int32_t>& records) {
    @autoreleasepool {
        std::ifstream in("video.edges", std::ios::binary);
        std::array<uint32_t,4> header{};
        if (!in.read(reinterpret_cast<char*>(header.data()), sizeof(header)) ||
            header != std::array<uint32_t,4>{0x31444548, unsigned(nx), unsigned(ny), unsigned(nl)})
            throw std::runtime_error("edge snapshot dimensions changed");
        const size_t count = size_t(nx) * ny * nl;
        std::vector<uint8_t> near((count + 7) / 8);
        if (!in.read(reinterpret_cast<char*>(near.data()), near.size())) throw std::runtime_error("short slot map");
        for (size_t n = 0; n < count; ++n)
            if (bool(near[n/8] & (1u << (n%8))) != (slots[n] >= 0)) throw std::runtime_error("slot map changed");
        std::vector<std::array<uint32_t,2>> queries;
        std::vector<int32_t> expected;
        std::array<int32_t,3> row{};
        while (in.read(reinterpret_cast<char*>(row.data()), sizeof(row))) {
            if (row[0] < 0 || size_t(row[0]) >= count || row[1] < 8 || row[1] > 15 || slots[row[0]] < 0)
                throw std::runtime_error("expected cacheable edge in this capture");
            queries.push_back({unsigned(row[0]),unsigned(row[1] - 8)});
            expected.push_back(row[2]);
        }
        if (!in.eof() || in.gcount() || queries.empty() || queries.size() > UINT32_MAX)
            throw std::runtime_error("incomplete edge events");
        id<MTLDevice> dev = MTLCreateSystemDefaultDevice();
        NSError* error = nil;
        auto lib = [dev newLibraryWithURL:[NSURL fileURLWithPath:@"demand.metallib"] error:&error];
        auto fn = [lib newFunctionWithName:@"certificates"];
        if (!fn) throw std::runtime_error(error ? error.localizedDescription.UTF8String : "no certificate kernel");
        auto pipe = [dev newComputePipelineStateWithFunction:fn error:&error];
        if (!pipe) throw std::runtime_error(error.localizedDescription.UTF8String);
        auto upload = [&](const auto& vec) -> id<MTLBuffer> {
            return [dev newBufferWithBytes:vec.data() length:vec.size()*sizeof(vec[0]) options:MTLResourceStorageModeShared];
        };
        id<MTLBuffer> q = upload(queries), off = upload(offsets), idbuf = upload(ids), rec = upload(records);
        auto out = [dev newBufferWithLength:queries.size()*sizeof(int32_t) options:MTLResourceStorageModeShared];
        auto queue = [dev newCommandQueue]; auto cmd = [queue commandBuffer]; auto enc = [cmd computeCommandEncoder];
        if (!q || !off || !idbuf || !rec || !out || !enc) throw std::runtime_error("Metal allocation failed");
        [enc setComputePipelineState:pipe];
        NSArray<id<MTLBuffer>>* inputs = @[q,off,idbuf,rec,out];
        for (unsigned i=0; i<inputs.count; ++i) [enc setBuffer:inputs[i] offset:0 atIndex:i];
        uint32_t dims[]{unsigned(nx), unsigned(ny), unsigned(nl), unsigned(queries.size())};
        [enc setBytes:dims length:sizeof(dims) atIndex:5];
        [enc dispatchThreads:MTLSizeMake(queries.size(),1,1) threadsPerThreadgroup:MTLSizeMake(pipe.threadExecutionWidth,1,1)];
        [enc endEncoding]; [cmd commit]; [cmd waitUntilCompleted];
        if (cmd.status != MTLCommandBufferStatusCompleted) throw std::runtime_error(cmd.error.localizedDescription.UTF8String);
        auto values = static_cast<const int32_t*>(out.contents);
        size_t certified = 0;
        for (size_t i=0; i<queries.size(); ++i) {
            if (values[i] == std::numeric_limits<int32_t>::min()) continue;
            if (values[i] != expected[i]) throw std::runtime_error("incorrect GPU edge certificate");
            ++certified;
        }
        std::ofstream result("certificates.bin",std::ios::binary);
        result.exceptions(std::ios::badbit | std::ios::failbit);
        result.write(reinterpret_cast<const char*>(values), queries.size()*sizeof(*values));
        result.close();
        std::fprintf(stderr, "edge certificates %zu of %zu on %s\n", certified, queries.size(), dev.name.UTF8String);
    }
}
