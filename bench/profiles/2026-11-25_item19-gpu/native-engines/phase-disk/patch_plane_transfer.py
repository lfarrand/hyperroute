# SPDX-License-Identifier: AGPL-3.0-or-later
"""Run the live extended search from compact packets and retain one pre-search snapshot."""
import argparse
from pathlib import Path
import shutil

from instrument import change


def prepare(tree):
    src = tree / "src"
    here = Path(__file__).resolve().parent
    shutil.copyfile(here/"patch_plane_packet.hpp", src/"patch_plane_packet.hpp")
    metal = (here/"patch_plane_decode.metal").read_text()
    (src/"patch_plane_decode.hpp").write_text('constexpr char plane_decoder[]=R"PLANE('+metal+')PLANE";\n')
    search = src/"router_search.cpp"
    lines = [s for s in search.read_text().splitlines() if s.startswith("        const bool extended =")]
    if len(lines)!=1:
        raise ValueError("expected the extended-prefix source")
    change(search, lines[0], "        const bool extended = part >= 0;")

    host = src/"patch_live.mm"
    change(host, '#include "patch_kernel.hpp"', '#include "patch_kernel.hpp"\n#include "patch_plane_packet.hpp"\n#include "patch_plane_decode.hpp"\n#include <fstream>')
    change(host, "    id<MTLCommandQueue> queue;", """    id<MTLCommandQueue> queue;
    id<MTLComputePipelineState> decode;
    id<MTLBuffer> previous;
    plane_packet::Snapshot last;""")
    change(host, "        queue=[dev newCommandQueue];", """        auto dec=[dev newLibraryWithSource:[NSString stringWithUTF8String:plane_decoder] options:options error:&error];
        if (!dec) throw std::runtime_error(error.localizedDescription.UTF8String);
        decode=[dev newComputePipelineStateWithFunction:[dec newFunctionWithName:@"decode_planes"] error:&error];
        if (!decode) throw std::runtime_error(error.localizedDescription.UTF8String);
        queue=[dev newCommandQueue];""")
    change(host, "        auto raw=[metal.dev newBufferWithBytes:input.data() length:4*input.size() options:MTLResourceStorageModeShared];", """        const bool reuse=input[2]==1 && !metal.last.words.empty() && metal.last.words[1]==input[1] && metal.last.words[2]==0;
        if (!reuse) { metal.previous=nil; metal.last={}; }
        plane_packet::Snapshot current{input,{}};
        auto packed=plane_packet::encode(current,reuse ? &metal.last : nullptr);
        auto packet=[metal.dev newBufferWithBytes:packed.words.data() length:4*packed.words.size() options:MTLResourceStorageModeShared];
        auto snapshot=[metal.dev newBufferWithLength:4*input.size() options:MTLResourceStorageModeShared];
        auto raw=[metal.dev newBufferWithLength:4*input.size() options:MTLResourceStorageModePrivate];
        std::ofstream out;
        out.exceptions(std::ios::badbit|std::ios::failbit);
        out.open("packet-"+std::to_string(input[1])+"-"+std::to_string(input[2])+".bin",std::ios::binary);
        out.write(reinterpret_cast<const char*>(packed.words.data()),4*packed.words.size()); out.close();
        std::fprintf(stderr,"hr_plane_packet %u %u %u %zu %u %u %zu\\n",input[1],input[2],packed.words[0],packed.words.size()*4,packed.cold_words*4,packed.reused,input.size()*4);""")
    change(host, "        auto command=[metal.queue commandBuffer]; auto encoder=[command computeCommandEncoder];", """        auto command=[metal.queue commandBuffer];
        auto unpack=[command computeCommandEncoder];
        if (!packet || !snapshot || !raw || !unpack) throw std::runtime_error("packet allocation failed");
        [unpack setComputePipelineState:metal.decode]; [unpack setBuffer:packet offset:0 atIndex:0];
        [unpack setBuffer:(reuse ? metal.previous : packet) offset:0 atIndex:1];
        [unpack setBuffer:snapshot offset:0 atIndex:2];
        [unpack dispatchThreadgroups:MTLSizeMake(packed.words[0],1,1) threadsPerThreadgroup:MTLSizeMake(64,1,1)];
        [unpack endEncoding];
        auto copy=[command blitCommandEncoder];
        if (!copy) throw std::runtime_error("scratch blit unavailable");
        [copy copyFromBuffer:snapshot sourceOffset:0 toBuffer:raw destinationOffset:0 size:4*input.size()];
        [copy endEncoding];
        auto encoder=[command computeCommandEncoder];""")
    change(host, "        const auto* data=", """        if (std::memcmp(snapshot.contents,input.data(),4*input.size())!=0) throw std::runtime_error("device reconstruction differs");
        if (input[2]==0) { metal.last=std::move(current); metal.previous=snapshot; }
        else { metal.last={}; metal.previous=nil; }
        const auto* data=""")
    change(host, "#include <fstream>", "#include <fstream>\n#include <cstring>")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    prepare(parser.parse_args().source)
