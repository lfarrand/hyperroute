# SPDX-License-Identifier: AGPL-3.0-or-later
"""Return sparse committed changes from the pinned persistent backward Metal queue."""
from pathlib import Path
from zipfile import ZipFile

from corner_page_batch import replace

ROOT = Path(__file__).resolve().parent

APPLY = r"""
        const U used=*static_cast<const U*>(global.journal.contents);
        const U* data=static_cast<const U*>(global.journal.contents)+1;
        if (used+std::uint64_t(1)>global.journal.length/sizeof(U))
            throw std::runtime_error("invalid backward mutation count");
        std::vector<U> changes(data,data+used);
        output+=sizeof(U)*(1+changes.size());
        std::size_t at=0;
        auto word=[&](){
            if (at>=changes.size()) throw std::runtime_error("truncated backward mutation");
            return changes[at++];
        };
        auto as_float=[](U bits){float value; std::memcpy(&value,&bits,sizeof(value)); return value;};
        while (at<changes.size()) {
            U tag=word(),index=tag>>2;
            switch (tag&3u) {
            case 0: vertices.at(index).flags|=4; break;
            case 1: {
                auto& v=vertices.at(index);
                v.flags=(v.flags&1u)|2u;
                v.distance=as_float(word());
                v.key=word();
                break;
            }
            case 2: {
                auto& s=sites.at(index);
                if (s.valid) throw std::runtime_error("duplicate fine site write");
                s.valid=1; s.value=word();
                break;
            }
            case 3: {
                auto& s=squares.at(index);
                if (s.cached) throw std::runtime_error("duplicate via square write");
                s.cached=1; s.via=as_float(word());
                s.called=word(); s.written=word();
                break;
            }
            }
        }
"""

HASH = r"""
        auto digest=[&](bool before,unsigned char* dst){
            CC_SHA256_CTX ctx; CC_SHA256_Init(&ctx);
            auto block=[&](const void* ptr,std::size_t n){
                if (n>UINT32_MAX) throw std::runtime_error("oversized diagnostic hash block");
                if (n) CC_SHA256_Update(&ctx,ptr,CC_LONG(n));
            };
            auto fields=[&](const auto& v){block(v.data(),v.size()*sizeof(v[0]));};
            if (before) {
                block(&cfg,sizeof(cfg)); fields(vertices); fields(squares); fields(cells); fields(sites);
                fields(occupancy); fields(spans);
            } else {
                block(status,sizeof(status)); fields(pops); fields(vertices); fields(squares); fields(sites);
            }
            CC_SHA256_Final(dst,&ctx);
        };
        unsigned char before[CC_SHA256_DIGEST_LENGTH],after[CC_SHA256_DIGEST_LENGTH];
        digest(true,before);
"""


def prepare(tree):
    metal=tree/"src/backward_patch.mm"
    with ZipFile(ROOT/"m4-backward-global-queue.zip") as a:
        if metal.read_bytes()!=a.read("audit/source/src/backward_patch.mm"):
            raise ValueError("global queue source differs")
    t='#include <CommonCrypto/CommonDigest.h>\n'+metal.read_text()
    t=replace(t,"void offer(device uint2* heap","void offer(device uint* log,thread uint& used,device Vertex* base,device uint2* heap")
    t=replace(t,"        enqueue(heap,size,uint2(target.id,target.key));","""        enqueue(heap,size,uint2(target.id,target.key));
        log[used++]=(uint(&target-base)<<2)|1u;
        log[used++]=as_type<uint>(target.distance); log[used++]=target.key;""")
    t=t.replace("offer(heap,size,", "offer(log,used,v,heap,size,")
    t=replace(t,"float via_price(constant Config&", "float via_price(device uint* log,thread uint& used,constant Config&")
    t=replace(t,"                square.written|=bit;","""                square.written|=bit;
                log[used++]=(uint(i)<<2)|2u; log[used++]=site.value;""")
    t=replace(t,"device uint& size [[buffer(10)]])", "device uint& size [[buffer(10)]], device uint* journal [[buffer(11)]])")
    t=replace(t,"    uint count=0,reason=0;","    uint count=0,reason=0,used=0; device uint* log=journal+1;")
    t=replace(t,"        v[winner].flags|=4;","        v[winner].flags|=4; log[used++]=uint(winner)<<2;")
    t=replace(t,"float price=via_price(c,sq[l*c.w*c.h+j],X,Y,l,cells,sites,occ,spans);","""uint index=uint(l*c.w*c.h+j);
                device Square& square=sq[index];
                bool fresh=!square.cached;
                float price=via_price(log,used,c,square,X,Y,l,cells,sites,occ,spans);
                if (fresh) {
                    log[used++]=(index<<2)|3u; log[used++]=as_type<uint>(price);
                    log[used++]=square.called; log[used++]=square.written;
                }""")
    t=replace(t,"    result=uint4(count,reason,", "    journal[0]=used;\n    result=uint4(count,reason,")
    t=replace(t,"keys=nil, size=nil;","keys=nil, size=nil, journal=nil;")
    t=replace(t,"q.keys=nil; q.size=nil;", "q.keys=nil; q.size=nil; q.journal=nil;")
    t=replace(t,"        auto ready=Clock::now();","""        // Each settlement marks one vertex, offers up to 12 tracks and 4 vias per other layer,
        // and can evaluate four fresh via squares with up to sixteen memo writes apiece.
        if (!global.journal) {
            auto words=1+256*(1+3*(12+4*(cfg.layers-1))+4*(4+2*16));
            global.journal=[pipeline.device newBufferWithLength:sizeof(U)*words options:MTLResourceStorageModeShared];
            if (!global.journal) throw std::bad_alloc();
        }
        auto ready=Clock::now();""")
    t=replace(t,'"global-%u-part-%u.bin"','"changes-%u-part-%u.bin"')
    t=replace(t,"        auto put=",HASH+"        auto hash_done=Clock::now();\n        auto put=")
    t=replace(t,"        [encoder dispatchThreads:","        [encoder setBuffer:global.journal offset:0 atIndex:11];\n        [encoder dispatchThreads:")
    a=t.index("        // Time the host copies")
    b=t.index("        auto fetch=",a)
    t=t[:a]+t[b:]
    a=t.index(" fetch(1,vertices,initial_vertices.size());")
    b=t.index("        auto read=Clock::now();",a)
    t=t[:a]+"\n"+APPLY+t[b:]
    t=replace(t,"upload_ns=nanos(ready,sent)","upload_ns=nanos(hash_done,sent)")
    a=t.index("        auto save=")
    b=t.index("        if (std::fclose(file))",a)
    metal.write_text(t[:a]+"""        digest(false,after);
        write(before,sizeof(before)); write(after,sizeof(after)); write(status,sizeof(status)); write(&used,sizeof(used));
        write(pops.data(),pops.size()*sizeof(Pop)); write(changes.data(),changes.size()*sizeof(U));
"""+t[b:])
