# SPDX-License-Identifier: AGPL-3.0-or-later
"""Install the measured 16-byte / eight-reference decoder into the audited Metal image."""
from pathlib import Path
from zipfile import ZipFile

from corner_page_batch import replace

ROOT = Path(__file__).resolve().parent

SHADER = """
kernel void unpack(device const uint4* leaves [[buffer(0)]],
                   device const uint* groups [[buffer(1)]],
                   device const ushort* ids [[buffer(2)]],
                   device uint4* output [[buffer(3)]],
                   constant uint* header [[buffer(4)]],
                   uint i [[thread_position_in_grid]]) {
    if (i>=(header[0]+15)/16) return;
    uint group=header[2]+header[5]<=65536 ? uint(ids[i/8]) : ((device const uint*)ids)[i/8];
    output[i]=leaves[groups[8*group+i%8]];
}
"""

UPLOAD = """
        auto& dict=global.dictionary;
        dict.dense.clear();
        std::array<std::size_t,7> offsets{};
        auto append=[&](unsigned i,const void* ptr,std::size_t bytes){
            offsets.at(i)=dict.dense.size();
            auto p=static_cast<const unsigned char*>(ptr);
            dict.dense.insert(dict.dense.end(),p,p+bytes);
        };
        append(0,&cfg,sizeof(cfg));
        auto field=[&](unsigned i,const auto& v){append(i,v.data(),sizeof(v[0])*v.size());};
        field(1,vertices); field(2,squares); field(3,cells); field(4,sites); field(5,occupancy); field(6,spans);
        if (offsets[6]%alignof(Span)) throw std::runtime_error("unaligned study span");
        if (!dict.leaves.storage) {
            dict.leaves.allocate(pipeline.device);
            dict.groups.allocate(pipeline.device);
        }
        U old_leaves=U(dict.leaves.ids.size()),old_groups=U(dict.groups.ids.size());
        auto allocated=Clock::now();
        std::size_t relocated=0;
        auto command=[pipeline.queue commandBuffer];
        if (!command) throw std::runtime_error("dictionary command unavailable");
        dict.encode(command,relocated);
        U header[]={U(dict.dense.size()),old_leaves,old_groups,16,
                    U(dict.leaves.ids.size()-old_leaves),U(dict.groups.ids.size()-old_groups)};
        auto encoded=Clock::now();
        const auto top_bytes=dict.top.size()*sizeof(dict.top[0]);
        auto indices=[pipeline.device newBufferWithBytes:dict.top.data() length:top_bytes options:MTLResourceStorageModeShared];
        auto length=(dict.dense.size()+15)/16;
        if (!dict.decoded || dict.decoded.length<length*16)
            dict.decoded=[pipeline.device newBufferWithLength:length*16 options:MTLResourceStorageModeShared];
        if (!indices || !dict.decoded) throw std::bad_alloc();
        auto unpack=[command computeCommandEncoder];
        if (!unpack) throw std::runtime_error("unpack encoder unavailable");
        [unpack setComputePipelineState:pipeline.unpack];
        [unpack setBuffer:dict.leaves.storage offset:0 atIndex:0];
        [unpack setBuffer:dict.groups.storage offset:0 atIndex:1];
        [unpack setBuffer:indices offset:0 atIndex:2];
        [unpack setBuffer:dict.decoded offset:0 atIndex:3];
        [unpack setBytes:header length:sizeof(header) atIndex:4];
        [unpack dispatchThreads:MTLSizeMake(length,1,1) threadsPerThreadgroup:MTLSizeMake(64,1,1)];
        [unpack endEncoding];
        input=sizeof(header)+16*header[4]+32*header[5]+top_bytes;
        auto encoder=[command computeCommandEncoder];
        if (!encoder) throw std::runtime_error("walk encoder unavailable");
        [encoder setComputePipelineState:pipeline.kernel];
        for (unsigned i=0;i<7;++i) [encoder setBuffer:dict.decoded offset:offsets[i] atIndex:i];
"""
JOURNAL = """
        char wire_name[64]; std::snprintf(wire_name,sizeof(wire_name),"wire-%u-part-%u.bin",build,sequence);
        auto* wire=std::fopen(wire_name,"wbx");
        if (!wire) throw std::runtime_error("fresh dictionary journal required");
        auto record=[&](const void* p,std::size_t n){
            if (std::fwrite(p,1,n,wire)!=n) throw std::runtime_error("dictionary journal failed");
        };
        record(header,sizeof(header));
        record(static_cast<char*>(dict.leaves.storage.contents)+16*old_leaves,16*header[4]);
        record(static_cast<char*>(dict.groups.storage.contents)+32*old_groups,32*header[5]);
        record(dict.top.data(),top_bytes);
        if (std::fclose(wire)) throw std::runtime_error("dictionary journal close failed");
        std::fprintf(stderr,"hr_dict_cost %u %u %zu %lld %lld %lld\\n",build,sequence,relocated,
                     (long long)nanos(hash_done,allocated),(long long)nanos(allocated,encoded),(long long)nanos(encoded,sent));
"""

def prepare(tree):
    path = tree / "src/backward_patch.mm"
    with ZipFile(ROOT / "m4-backward-mutations.zip") as archive:
        if path.read_bytes() != archive.read("audit/source/src/backward_patch.mm"):
            raise ValueError("mutation source differs")
    t = replace(path.read_text(), "namespace backward_patch {", '#include "backward_dictionary.hpp"\nnamespace backward_patch {')
    t = replace(t, "id<MTLComputePipelineState> kernel;", "id<MTLComputePipelineState> kernel, unpack;")
    t = replace(t, ")METAL", SHADER + ")METAL")
    t = replace(t, "if (!kernel || !queue)", 'unpack=[device newComputePipelineStateWithFunction:[library newFunctionWithName:@"unpack"] error:&error];\n        if (!unpack || !kernel || !queue)')
    t = replace(t, "struct GlobalQueue {", "struct GlobalQueue {\n    InputDictionary dictionary;")
    t = replace(t, "q.journal=nil; q.build=0;", "q.journal=nil; q.dictionary=InputDictionary{}; q.build=0;")
    a = t.index("        auto put=")
    b = t.index("        buffers[7]=", a)
    t = t[:a] + UPLOAD + t[b:]
    t = replace(t, "for (int i=0;i<9;", "for (int i=7;i<9;")
    t = replace(t, "        digest(false,after);", JOURNAL + "        digest(false,after);")
    path.write_text(t)
    (tree / "src/backward_dictionary.hpp").write_bytes((ROOT / "backward_dictionary.hpp").read_bytes())
