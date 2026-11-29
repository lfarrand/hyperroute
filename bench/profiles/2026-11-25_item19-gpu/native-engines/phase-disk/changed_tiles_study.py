# SPDX-License-Identifier: AGPL-3.0-or-later
"""Retain committed dense Metal fields and apply checked word corrections on the next gather."""
from pathlib import Path
from zipfile import ZipFile

from corner_page_batch import replace

ROOT = Path(__file__).resolve().parent

MAP = """
    uint ref_at=prefix+2*halos+group;
    if (wire[0]==2) {
        device const uint* meta=src+prefix+2*halos;
        uint old_prefix=meta[0], old_tiles=meta[1], old_halos=meta[2];
        device const uint* maps=meta+4;
        bool regular_tile=group<regular;
        uint id=regular_tile ? group/per_tile : tiles+(group-regular)/copies;
        uint field=regular_tile ? group%per_tile : (group-regular)%copies;
        uint mapping=maps[id];
        if (mapping & 0x80000000u) {
            uint t=mapping&0x7fffffffu, old_nodes=old_prefix+384*old_tiles;
            uint at;
            if (!regular_tile) {
                uint old_halo=old_nodes+old_tiles*layers*64*9+old_halos;
                at=old_halo+t*step+1+64*field+lane;
            } else if (field<6) at=old_prefix+(64*t+lane)*6+field;
            else {
                uint f=field-6;
                at=old_nodes+((f/9*old_tiles+t)*64+lane)*9+f%9;
            }
            dst[out]=committed[at];
            return;
        }
        ref_at=prefix+2*halos+4+tiles+halos+mapping+field;
    }
    uint ref=src[ref_at], count=ref>>27;"""

AFTER_SEARCH = """
        [encoder endEncoding];
        if (!input[2]) {
            auto replay=[command computeCommandEncoder];
            if (!replay) throw std::bad_alloc();
            uint32_t prefix=changed_tiles::Layout(input).prefix;
            [replay setComputePipelineState:metal.replay];
            [replay setBuffer:clean offset:0 atIndex:0]; [replay setBuffer:result offset:0 atIndex:1];
            [replay setBytes:&prefix length:4 atIndex:2];
            [replay dispatchThreads:MTLSizeMake(1,1,1) threadsPerThreadgroup:MTLSizeMake(1,1,1)];
            [replay endEncoding];
        }
        auto submitted=Clock::now();"""

AUDIT = """
        auto read_done=Clock::now();
        if (!input[2]) {
            mirror=input;
            changed_tiles::apply_commits(mirror,batch);
            retained=wire[0] ? wire_buffer : nil;
        }
        auto mirrored=Clock::now();
        // Independent full-word audit, issued after the measured search command.
        auto audit=[metal.queue commandBuffer];
        auto check=[metal.dev newBufferWithLength:raw.length options:MTLResourceStorageModeShared];
        if (!audit || !check) throw std::bad_alloc();
        if (input[2]) decode(audit,check);
        else {
            auto copy=[audit blitCommandEncoder];
            if (!copy) throw std::bad_alloc();
            [copy copyFromBuffer:clean sourceOffset:0 toBuffer:check destinationOffset:0 size:check.length];
            [copy endEncoding];
        }
        [audit commit]; [audit waitUntilCompleted];
        const auto& expected=input[2] ? input : mirror;
        if (audit.status!=MTLCommandBufferStatusCompleted ||
            std::memcmp(expected.data(),check.contents,check.length))
            throw std::runtime_error("committed or restored dense words differ");
        auto audited=Clock::now();
        std::fprintf(stderr,"hr_changed_transport %u %u %u %zu %zu %zu %zu %lld %lld %lld\\n",
            input[1],input[2],wire[0],ordinary.size()*4,clean.length,corrections,check.length,
            (long long)ns(packed,encoded),(long long)ns(read_done,mirrored),(long long)ns(mirrored,audited));
        if (input[2]) {
            clean=nil; retained=nil; forward_vectors::Words{}.swap(mirror);
        }
"""


def prepare(src):
    with ZipFile(ROOT/'m4-forward-neighbor.zip') as base:
        for name in ('patch_live.mm','forward_vectors.hpp','forward_vectors_decode.hpp','router_search.cpp'):
            if (src/name).read_bytes()!=base.read('live/source/src/'+name):
                raise ValueError('unexpected input source '+name)
    (src/'forward_changed_tiles.hpp').write_bytes((ROOT/'forward_changed_tiles.hpp').read_bytes())
    shader = src/'forward_vectors_decode.hpp'
    s = replace(shader.read_text(),'uint group [[threadgroup_position_in_grid]],',
                'device const uint* committed [[buffer(3)]],\n                           uint group [[threadgroup_position_in_grid]],')
    s = replace(s,'    uint ref=src[prefix+2*halos+group], count=ref>>27;',MAP)
    shader.write_text(replace(s,')MSL";',(ROOT/'changed_tiles.metal').read_text()+')MSL";'))
    host = src/'patch_live.mm'
    t = replace(host.read_text(),'#include "forward_vectors.hpp"','#include "forward_changed_tiles.hpp"')
    t = replace(t,'id<MTLComputePipelineState> decode;', 'id<MTLComputePipelineState> decode,replay,correct;')
    t = replace(t, '        queue=[dev newCommandQueue];','''        replay=[dev newComputePipelineStateWithFunction:[dec newFunctionWithName:@"replay_committed"] error:&error];
        correct=[dev newComputePipelineStateWithFunction:[dec newFunctionWithName:@"correct_words"] error:&error];
        if (!replay || !correct) throw std::runtime_error(error.localizedDescription.UTF8String);
        queue=[dev newCommandQueue];''')
    t = replace(t,'static id<MTLBuffer> retained=nil;', 'static id<MTLBuffer> retained=nil, clean=nil;\n        static forward_vectors::Words mirror;')
    t = replace(t,'auto wire=vectors.pack(input);','''auto ordinary=vectors.pack(input);
        auto packed=Clock::now();
        auto wire=input[2] ? changed_tiles::pack(input,mirror,ordinary) : ordinary;''')
    a=t.index('        if (wire[0]) {')
    b=t.index('        retained=(!input',a)
    chunk=t[a:b].replace('[command ', '[cmd ').replace('setBuffer:raw ', 'setBuffer:target ').replace('toBuffer:raw ', 'toBuffer:target ')
    chunk=replace(chunk,'            [unpack setBuffer:target offset:0 atIndex:2];','''            [unpack setBuffer:target offset:0 atIndex:2];
            [unpack setBuffer:(clean ? clean : wire_buffer) offset:0 atIndex:3];''')
    chunk=replace(chunk,'size_t groups=wire[3]-4-directories+(directories+63)/64;', 'size_t groups=input[15]/8*42+input[12]*(input[17] && !input[16] ? 4 : 1)+(directories+63)/64;')
    b=t.index('        auto encoder=',b)
    t=t[:a]+'''        size_t changes_at=wire[0]==2 ? wire[4+wire[2]+2*input[12]+3] : wire.size();
        size_t corrections=(wire.size()-changes_at)/2;
        auto decode=[&](id<MTLCommandBuffer> cmd,id<MTLBuffer> target) {
'''+chunk+'''        if (corrections) {
            auto fix=[cmd computeCommandEncoder];
            if (!fix) throw std::bad_alloc();
            [fix setComputePipelineState:metal.correct];
            [fix setBuffer:wire_buffer offset:4*changes_at atIndex:0];
            [fix setBuffer:target offset:0 atIndex:1];
            [fix dispatchThreads:MTLSizeMake(corrections,1,1) threadsPerThreadgroup:MTLSizeMake(64,1,1)];
            [fix endEncoding];
        }
        };
        decode(command,raw);
        if (!input[2]) {
            clean=[metal.dev newBufferWithLength:raw.length options:MTLResourceStorageModePrivate];
            auto copy=[command blitCommandEncoder];
            if (!clean || !copy) throw std::bad_alloc();
            [copy copyFromBuffer:raw sourceOffset:0 toBuffer:clean destinationOffset:0 size:raw.length];
            [copy endEncoding];
        }
'''+t[b:]
    t=replace(t,'        [encoder endEncoding]; auto submitted=Clock::now();',AFTER_SEARCH)
    t=replace(t,'        std::fprintf(stderr,"hr_vector_wire',AUDIT+'        std::fprintf(stderr,"hr_vector_wire')
    host.write_text(replace(t,'ns(done,Clock::now())','ns(done,read_done)'))
