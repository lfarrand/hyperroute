# SPDX-License-Identifier: AGPL-3.0-or-later
"""Consume the screened block packet in both live forward phases on Metal."""
from pathlib import Path
from zipfile import ZipFile

from corner_page_batch import replace

ROOT = Path(__file__).resolve().parent
KERNEL = """
kernel void read_blocks(device const uint* wire [[buffer(0)]],device const uint* blocks [[buffer(1)]],
                        device uint* packet [[buffer(2)]],uint i [[thread_position_in_grid]]) {
    if (i>=wire[0]/4) return;
    device const uint* refs=wire+4+4*wire[3];
    uint index=wire[2]+wire[3]<=65536 ? uint(((device const ushort*)refs)[i/4]) : refs[i/4];
    packet[i]=blocks[index*4+i%4];
}
"""

UNPACK = """
        auto wire_buffer=[metal.dev newBufferWithBytes:wire.data() length:wire.size()*4 options:MTLResourceStorageModeShared];
        if (!wire_buffer || !command) throw std::bad_alloc();
        id<MTLBuffer> packet=wire_buffer;
        unsigned packet_offset=16;
        if (wire[1]) {
            auto blit=[command blitCommandEncoder];
            if (!blit) throw std::runtime_error("dictionary copy unavailable");
            auto length=std::size_t(wire[2]+wire[3])*16;
            if (!blocks.resident || blocks.resident.length<length) {
                auto larger=[metal.dev newBufferWithLength:length options:MTLResourceStorageModePrivate];
                if (!larger) throw std::bad_alloc();
                if (wire[2]) {
                    [blit copyFromBuffer:blocks.resident sourceOffset:0 toBuffer:larger destinationOffset:0 size:16*wire[2]];
                    relocation=16*wire[2];
                }
                blocks.resident=larger;
            }
            if (wire[3]) [blit copyFromBuffer:wire_buffer sourceOffset:16 toBuffer:blocks.resident
                                destinationOffset:16*wire[2] size:16*wire[3]];
            [blit endEncoding];
            packet=[metal.dev newBufferWithLength:wire[0] options:MTLResourceStorageModePrivate]; packet_offset=0;
            auto expand=[command computeCommandEncoder];
            if (!packet || !expand) throw std::bad_alloc();
            [expand setComputePipelineState:metal.block_decoder];
            [expand setBuffer:wire_buffer offset:0 atIndex:0]; [expand setBuffer:blocks.resident offset:0 atIndex:1];
            [expand setBuffer:packet offset:0 atIndex:2];
            [expand dispatchThreads:MTLSizeMake(wire[0]/4,1,1) threadsPerThreadgroup:MTLSizeMake(64,1,1)];
            [expand endEncoding];
        }
"""


def prepare(tree):
    src = tree / "src"
    with ZipFile(ROOT / "m4-current-labels.zip") as a:
        for name in ("patch_live.mm", "router_search.cpp"):
            if (src / name).read_bytes() != a.read("live/source/src/" + name):
                raise ValueError("generation-filtered source differs")
    (src / "forward_dictionary.hpp").write_bytes((ROOT / "forward_dictionary.hpp").read_bytes())
    mm = src / "patch_live.mm"
    t = replace(mm.read_text(), "namespace patch_live {", '#include "forward_dictionary.hpp"\nnamespace patch_live {')
    t = replace(t, "id<MTLComputePipelineState> decode;", "id<MTLComputePipelineState> decode,block_decoder;")
    t = replace(t, "        queue=[dev newCommandQueue];", '''        auto blocklib=[dev newLibraryWithSource:[NSString stringWithUTF8String:R"MSL(
#include <metal_stdlib>
using namespace metal;
''' + KERNEL + ''')MSL"] options:options error:&error];
        block_decoder=[dev newComputePipelineStateWithFunction:[blocklib newFunctionWithName:@"read_blocks"] error:&error];
        if (!block_decoder) throw std::runtime_error("forward block kernel failed");
        queue=[dev newCommandQueue];''')
    t = replace(t, "        static Pipeline metal;", """        using Clock=std::chrono::steady_clock;
        auto ns=[](auto a,auto b){return std::chrono::duration_cast<std::chrono::nanoseconds>(b-a).count();};
        auto begin=Clock::now();
        static Pipeline metal; static ForwardBlocks blocks;
        auto ready=Clock::now();""")
    a=t.index("        auto packet="); b=t.index("        std::ofstream",a)
    t=t[:a]+"""        auto planed=Clock::now();
        auto wire=blocks.pack(packed.words,input[1],input[2]);
        auto encoded=Clock::now();
        std::size_t relocation=0;
"""+t[b:]
    t=replace(t,"        auto heap=",'''        out.open("wire-"+std::to_string(input[1])+"-"+std::to_string(input[2])+".bin",std::ios::binary);
        out.write(reinterpret_cast<const char*>(wire.data()),wire.size()*4); out.close();
        auto before_upload=Clock::now();
        auto raw=[metal.dev newBufferWithLength:4*input.size() options:MTLResourceStorageModePrivate];
        auto heap=''')
    t=replace(t,"        auto unpack=",UNPACK+"        auto unpack=")
    t=t.replace("[unpack setBuffer:packet offset:0", "[unpack setBuffer:packet offset:packet_offset")
    t=replace(t,"[encoder endEncoding]; [command commit]; [command waitUntilCompleted];",
              "[encoder endEncoding]; auto submitted=Clock::now(); [command commit]; [command waitUntilCompleted]; auto done=Clock::now();")
    t=replace(t,"        return batch;",'''        std::fprintf(stderr,"hr_forward_wire %u %u %zu %zu %lld %lld %lld %lld %lld %lld\\n",
            input[1],input[2],wire.size()*4,relocation,(long long)ns(begin,ready),(long long)ns(ready,planed),
            (long long)ns(planed,encoded),(long long)ns(before_upload,submitted),(long long)ns(submitted,done),
            (long long)ns(done,Clock::now()));
        return batch;''')
    mm.write_text(t)
    router=src/"router_search.cpp"
    t='#include <chrono>\n'+router.read_text()
    t=replace(t,"            std::vector<uint32_t> input;", "            auto gather_begin=std::chrono::steady_clock::now();\n            std::vector<uint32_t> input;")
    router.write_text(replace(t,'            const auto stem="tiles-"','''            auto gather_ns=std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now()-gather_begin).count();
            std::fprintf(stderr,"hr_forward_gather %u %d %lld\\n",ordinal,part,(long long)gather_ns);
            const auto stem="tiles-"'''))
