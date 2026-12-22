# SPDX-License-Identifier: AGPL-3.0-or-later
"""Keep the exact pending backward key multiset in a Metal heap across spatial input requests."""
from pathlib import Path
from zipfile import ZipFile
from corner_page_batch import replace

ROOT=Path(__file__).resolve().parent

INITIALIZE=r"""
        auto queue_keys=[&]() {
            std::vector<backward_patch::Key> keys;
            auto copy=heap_;
            while (!copy.empty()) {
                auto k=copy.pop();
                keys.push_back({unsigned(heap_node(k)),std::bit_cast<unsigned>(heap_f(k))});
            }
            return keys;
        };
        unsigned requested=0,dispatches=0;
        long long entry=0;
        bool initialized=false,finished=false;
        backward_patch::Patch patch;
        auto run_patch=[&](backward_patch::Patch& b,int radius) {
            auto begin=backward_patch::Clock::now();
            if (!initialized) {
                auto keys=queue_keys();
                // At most twelve track and four offers per other layer for each committed corner.
                requested=backward_patch::begin_queue(hook.build,keys,256*(12+4*(nl_-1)));
                initialized=true;
            }
            const int first=int(requested);
"""
DRIVE=r"""
            if ((hook.build==614 || hook.build==679) && !finished && expansions_out>=start &&
                (!initialized || expansions_out==entry+static_cast<long long>(patch.pops.size()))) {
                if (initialized) {
                    auto reached=backward_patch::Clock::now();
                    verify_patch(patch);
                    auto checked=backward_patch::Clock::now();
                    std::fprintf(stderr,"hr_global_mirror %u %u %lld %lld\n",hook.build,dispatches,
                        (long long)backward_patch::nanos(mirror_start,reached),(long long)backward_patch::nanos(reached,checked));
                }
                if (expansions_out==start+256 || (initialized && patch.reason==3)) {
                    backward_patch::check_queue(hook.build,queue_keys());
                    finished=true;
                } else {
                    do {
                        entry=expansions_out;
                        patch={};
                        if (++dispatches>1024) throw std::runtime_error("global backward queue made no progress");
                        run_patch(patch,4);
                        requested=patch.next;
                        mirror_start=backward_patch::Clock::now();
                        if (!patch.pops.empty()) break;
                        verify_patch(patch);
                        if (patch.reason==3 || requested==UINT32_MAX) {
                            backward_patch::check_queue(hook.build,queue_keys());
                            finished=true;
                            break;
                        }
                    } while (true);
                }
            }
"""
BACKEND=r"""
struct GlobalQueue {
    id<MTLBuffer> keys=nil, size=nil;
    unsigned build=0,capacity=0;
};
GlobalQueue& global_queue() { static GlobalQueue q; return q; }
Pipeline& pipe() {static Pipeline pipeline; return pipeline;}
void save_keys(unsigned build,const char* side,const std::vector<Key>& keys) {
    char path[96]; std::snprintf(path,sizeof(path),"global-%u-%s.bin",build,side);
    auto* file=std::fopen(path,"wbx");
    if (!file || std::fwrite(keys.data(),sizeof(Key),keys.size(),file)!=keys.size() || std::fclose(file))
        throw std::runtime_error("global heap journal write failed");
}
unsigned begin_queue(unsigned build,const std::vector<Key>& keys,unsigned extra) {
    auto begin=Clock::now();
    if (keys.empty() || keys.size()>UINT32_MAX-extra) throw std::length_error("invalid global heap");
    auto& p=pipe(); auto& q=global_queue();
    if (q.keys) throw std::logic_error("global heap already in use");
    q.build=build; q.capacity=unsigned(keys.size())+extra;
    q.keys=[p.device newBufferWithLength:sizeof(Key)*q.capacity options:MTLResourceStorageModeShared];
    unsigned size=unsigned(keys.size());
    q.size=[p.device newBufferWithBytes:&size length:sizeof(size) options:MTLResourceStorageModeShared];
    if (!q.keys || !q.size) throw std::bad_alloc();
    auto less=[](Key a,Key b){return a.key<b.key || (a.key==b.key && a.id<b.id);};
    if (!std::is_sorted(keys.begin(),keys.end(),less)) throw std::logic_error("initial radix order");
    std::memcpy(q.keys.contents,keys.data(),keys.size()*sizeof(Key));
    auto end=Clock::now();
    save_keys(build,"initial",keys);
    std::fprintf(stderr,"hr_global_init %u %u %u %lld\n",build,size,q.capacity,(long long)nanos(begin,end));
    return keys.front().id;
}
void check_queue(unsigned build,const std::vector<Key>& expected) {
    auto begin=Clock::now();
    auto& q=global_queue();
    const auto n=*static_cast<const unsigned*>(q.size.contents);
    if (q.build!=build || n!=expected.size() || n>q.capacity) throw std::runtime_error("global heap size differs");
    const auto* heap=static_cast<const Key*>(q.keys.contents);
    auto less=[](Key a,Key b){return a.key<b.key || (a.key==b.key && a.id<b.id);};
    for (unsigned i=1;i<n;++i) if (less(heap[i],heap[(i-1)/2])) throw std::runtime_error("global heap order differs");
    std::vector<Key> actual(heap,heap+n);
    std::sort(actual.begin(),actual.end(),less);
    if (std::memcmp(actual.data(),expected.data(),n*sizeof(Key))) throw std::runtime_error("global pending keys differ");
    auto end=Clock::now();
    save_keys(build,"final",actual);
    std::fprintf(stderr,"hr_global_final %u %u %lld\n",build,n,(long long)nanos(begin,end));
    q.keys=nil; q.size=nil; q.build=0;
}
"""

def prepare(tree):
    src=tree/"src"
    with ZipFile(ROOT/"m4-backward-patch.zip") as a:
        for n in ("router_search.cpp","backward_patch.hpp","backward_patch.mm","heuristic.hpp"):
            if (src/n).read_bytes()!=a.read("audit/source/src/"+n):
                raise ValueError("unexpected prior source "+n)
    header=src/"backward_patch.hpp"
    t=header.read_text().replace("external_key,external_id","grid_height,limit")
    t=replace(t,"struct Patch {","""struct Key { U id,key; };
U begin_queue(U build,const std::vector<Key>& keys,U extra);
void check_queue(U build,const std::vector<Key>& expected);
struct Patch {
    U sequence=0,next=UINT32_MAX;""")
    header.write_text(t)
    search=src/"heuristic.hpp"
    t=search.read_text()
    a=t.index("        backward_patch::Patch patches[2];")
    b=t.index("            int center_x=",a)
    t=t[:a]+INITIALIZE+t[b:]
    t=replace(t,"c.external_key=c.external_id=UINT32_MAX;","c.grid_height=vy_; c.limit=unsigned(start+256-entry);")
    a=t.index("            copy=heap_;")
    b=t.index("            for (int l=0;l<nl_;++l) {",a)
    t=t[:a]+t[b:]
    t=replace(t,"            b.execute(hook.build,radius);","            b.sequence=dispatches;\n            b.execute(hook.build,radius);")
    t=replace(t,"hook.build,radius,start,b.pops.size()","hook.build,b.sequence,unsigned(entry),b.pops.size()")
    a=t.index("            if (hook.build && !attempted")
    b=t.index("            const uint64_t top =",a)
    t=t[:a]+DRIVE+t[b:]
    t=replace(t,"if (attempted && expansions_out>=start)","if (initialized && !finished && expansions_out>=entry)")
    t=replace(t,"expansions_out-start);","expansions_out-entry);")
    t=replace(t,"for (const auto& b:patches) if (at<b.pops.size()) {\n                    auto p=b.pops[at];",
                "if (at<patch.pops.size()) {\n                    auto p=patch.pops[at];")
    a=t.index("            if (attempted) {")
    b=t.index("        }\n        exhausted_",a)
    search.write_text(t[:a]+t[b:])

    shader=(ROOT/"backward_patch.metal").read_text().replace("external_key,external_id","grid_height,limit")
    shader=replace(shader,"void offer(device Vertex& target,float distance)",(ROOT/"backward_global_heap.metal").read_text()+
                   "\nvoid offer(device uint2* heap,device uint& size,device Vertex& target,float distance)")
    shader=replace(shader,"target.key=as_type<uint>(distance+target.h);",
                   "target.key=as_type<uint>(distance+target.h);\n        enqueue(heap,size,uint2(target.id,target.key));")
    shader=shader.replace("offer(v[","offer(heap,size,v[").replace("offer(target,","offer(heap,size,target,")
    shader=replace(shader,"device uint2& result [[buffer(8)]])","device uint4& result [[buffer(8)]],\n"
                   "                 device uint2* heap [[buffer(9)]],device uint& size [[buffer(10)]])")
    a=shader.index("    for (;count<256;")
    b=shader.index("        int xl=",a)
    shader=shader[:a]+"""    while (count<c.limit) {
        if (!size) { reason=1; break; }
        uint2 top=heap[0];
        uint id=top.x,key=top.y;
        int x=int(id%uint(c.grid_w)), row=int(id/uint(c.grid_w));
        int y=row%int(c.grid_height),l=row/int(c.grid_height);
        if (x<c.x || x>c.x+c.w || y<c.y || y>c.y+c.h) { reason=1; break; }
        int rem=(y-c.y)*stride+x-c.x,winner=l*plane+rem;
        if (v[winner].flags&4) { retire(heap,size); continue; }
"""+shader[b:]
    shader=replace(shader,"pops[count]={id,key,d};","retire(heap,size);\n        pops[count++]={id,key,d};")
    shader=replace(shader,"result=uint2(count,reason);","result=uint4(count,reason,size?heap[0].x:0xffffffffu,size);")
    metal=src/"backward_patch.mm"
    text=metal.read_text()
    a=text.index('R"METAL(')+len('R"METAL('); b=text.index(')METAL"',a)
    text='#include <algorithm>\n'+text[:a]+shader+text[b:]
    text=replace(text,"void Patch::execute(",BACKEND+"\nvoid Patch::execute(")
    text=replace(text,"        static Pipeline pipeline;","        auto& pipeline=pipe(); auto& global=global_queue();")
    text=replace(text,"U status[2]","U status[4]")
    text=replace(text,'"backward-%u-r%d.bin",build,radius','"global-%u-part-%u.bin",build,sequence')
    text=replace(text,"        [encoder dispatchThreads:", """        [encoder setBuffer:global.keys offset:0 atIndex:9];
        [encoder setBuffer:global.size offset:0 atIndex:10];
        [encoder dispatchThreads:""")
    text=replace(text,"        reason=status[1];","        reason=status[1]; next=status[2];\n"
                 "        if (status[3]>global.capacity) throw std::runtime_error(\"global capacity exceeded\");")
    metal.write_text(text)
