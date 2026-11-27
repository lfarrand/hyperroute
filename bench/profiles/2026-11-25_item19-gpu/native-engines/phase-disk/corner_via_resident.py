# SPDX-License-Identifier: AGPL-3.0-or-later
"""Use shared Metal occupancy and site maps across sampled backward via squares."""
from pathlib import Path
from zipfile import ZipFile

from corner_page_batch import replace

GATHER = """
        static thread_local hr_via_square::Resident cache;
        std::array<hr_via_square::Inputs,16> cells{};
        for (auto& cell:cells) cell.cell=UINT32_MAX;
        std::array<SiteRec,16> before{};
        std::array<std::size_t,16> indices{};
        const auto& vc=via_classes_[p.via_class];
        using hr_via_square::Clock;
        auto start=Clock::now();
        bool first=cache.begin(build,unsigned(nx_),unsigned(ny_));
        auto allocated=Clock::now();
        if (cache.spans.empty())
            for (auto span:vc.spans) cache.spans.push_back({span.dy,span.dx0,span.dx1});
        for (int y=fy0;y<=fy1;++y) for (int x=fx0;x<=fx1;++x) {
            unsigned i=4*(y-fy0)+(x-fx0);
            std::size_t c=std::size_t(y)*nx_+x, n=lbase+c;
            before[i]=cx.sites[c]; indices[i]=c;
            bool corr=!cx.corr_on || cx.corr[std::size_t(div_cf_.div(uint32_t(y)))*cnx_+div_cf_.div(uint32_t(x))]==cx.corr_gen;
            bool blocked=!corr || no_via_[c] || before[i].own || (cx.forbid_on && cx.forbid[n]==cx.forbid_gen);
            cells[i]={unsigned(c),unsigned(blocked),static_cell_[n],unsigned(bool(cx.nodes[n].flags&kFlagTerm)),
                      unsigned((margin_map()?count_m_:count_)[n]),std::bit_cast<unsigned>(hist_[n]),unsigned(vc.owner_field[c])};
            cache.seed(unsigned(c),{before[i].seen,before[i].occ});
        }
        if (hard_ || pres_>0.0f) {
            const int stride=(nx_+7)/8;
            for (int by=std::max(0,fy0-vc.r)/8;by<=std::min(ny_-1,fy1+vc.r)/8;++by)
                for (int bx=std::max(0,fx0-vc.r)/8;bx<=std::min(nx_-1,fx1+vc.r)/8;++bx)
                    cache.load(by*stride+bx,[&](std::uint16_t* tile) {
                        for (int y=8*by;y<std::min(ny_,8*by+8);++y)
                            for (int x=8*bx;x<std::min(nx_,8*bx+8);++x) {
                                std::size_t c=std::size_t(y)*nx_+x;
                                tile[(y%8)*8+x%8]=hard_ ? site_m_nz_[c] : site_occ_[c];
                            }
                    });
        }
"""
SHADER_SCAN = """else if (p.hard || as_type<float>(p.pressure)>0.0f) {
                int x=int(c.cell%dims.x), y=int(c.cell/dims.x);
                uint stride=(dims.x+7)/8;
                for (uint j=0;j<dims.z;++j) {
                    int yy=y+spans[j].dy;
                    if (yy<0 || yy>=int(dims.y)) continue;
                    for (int xx=max(0,x+spans[j].lo); xx<=min(int(dims.x)-1,x+spans[j].hi); ++xx) {
                        uint tile=(uint(yy)/8)*stride+uint(xx)/8;
                        value=max(value,uint(occupancy[tile*64+(uint(yy)%8)*8+uint(xx)%8]));
                    }
                }
            }"""
BACKEND = """
    id<MTLBuffer> occupancy,sites;
    U width=0,height=0;
    Map map(U nx,U ny) {
        if (!sites) {
            width=nx; height=ny;
            occupancy=[dev newBufferWithLength:std::size_t((nx+7)/8)*((ny+7)/8)*128 options:MTLResourceStorageModeShared];
            sites=[dev newBufferWithLength:std::size_t(nx)*ny*sizeof(Memo) options:MTLResourceStorageModeShared];
            if (!sites || !occupancy) throw std::bad_alloc();
            std::fprintf(stderr,"hr_resident_via_map %u %u %zu %zu\\n",nx,ny,std::size_t(occupancy.length),std::size_t(sites.length));
        }
        if (nx!=width || ny!=height) throw std::logic_error("different board in resident diagnostic");
        return {static_cast<std::uint16_t*>(occupancy.contents),static_cast<Memo*>(sites.contents)};
    }
};
Pipe& pipeline() {static Pipe p;return p;}
Map shared_map(U nx,U ny) {return pipeline().map(nx,ny);}
Answer resident_price(const Params& params,const std::array<Inputs,16>& cells,const std::vector<Span>& spans,U nx,U ny) {
    @autoreleasepool {
        auto& p=pipeline();
        auto cmd=[p.queue commandBuffer]; auto enc=[cmd computeCommandEncoder];
        if (!enc || spans.empty() || spans.size()*sizeof(Span)>4096) throw std::runtime_error("bad via square inputs");
        U dims[4]{nx,ny,U(spans.size()),0};
        [enc setComputePipelineState:p.kernel]; [enc setBytes:&params length:sizeof(params) atIndex:0];
        [enc setBytes:cells.data() length:sizeof(cells) atIndex:1];
        [enc setBuffer:p.occupancy offset:0 atIndex:2]; [enc setBuffer:p.output offset:0 atIndex:3];
        [enc setBuffer:p.sites offset:0 atIndex:4]; [enc setBytes:dims length:sizeof(dims) atIndex:5];
        [enc setBytes:spans.data() length:spans.size()*sizeof(Span) atIndex:6];
        [enc dispatchThreadgroups:MTLSizeMake(1,1,1) threadsPerThreadgroup:MTLSizeMake(16,1,1)];
        [enc endEncoding]; [cmd commit]; [cmd waitUntilCompleted];
        if (cmd.status!=MTLCommandBufferStatusCompleted) throw std::runtime_error("resident square command failed");
        Answer answer; std::memcpy(&answer,p.output.contents,sizeof(answer)); return answer;
    }
}
}
"""


def prepare(tree):
    root=Path(__file__).resolve().parent
    src=tree/"src"
    with ZipFile(root/"m4-corner-via-square.zip") as archive:
        for name in ("router_search.cpp","corner_via_square.mm","corner_via_square.hpp"):
            if (src/name).read_bytes()!=archive.read("audit/source/src/"+name):
                raise ValueError("unexpected original via square source")
    (src/"corner_via_resident.hpp").write_bytes((root/"corner_via_resident.hpp").read_bytes())
    search=src/"router_search.cpp"
    t=search.read_text().replace('#include "corner_via_square.hpp"','#include "corner_via_resident.hpp"')
    start=t.index("        std::array<hr_via_square::Cell,16>")
    end=t.index("        hr_via_square::Params params",start)
    t=t[:start]+GATHER+t[end:]
    t=replace(t,"        std::uint64_t setup=0;\n        auto result=hr_via_square::solve(params,cells,disk,setup);",
              "        auto result=hr_via_square::resident_price(params,cells,cache.spans,nx_,ny_);")
    t=replace(t,"if (cells[i].valid)", "if (cells[i].cell!=UINT32_MAX)")
    t=replace(t,"            actual=before[i];","""            auto pos=cells[i].cell;
            const auto device=cache.map.sites[pos];
            if (device.seen!=actual.seen || device.occ!=actual.occ) throw std::runtime_error("resident cache state differs");
            cache.mirror.at(pos)=device;
            actual=before[i];""")
    start=t.index("        hr_via_square::record({")
    end=t.index("        return std::bit_cast<float>(result.price);",start)
    t=t[:start]+"""        auto applied=Clock::now();
        hr_via_square::resident_log({build,index,pop,unsigned(dest_l),unsigned(X),unsigned(Y),unsigned(part),
            unsigned(cache.tiles.size()),unsigned(cache.seeds.size()),unsigned(cache.spans.size()),unsigned(nx_),unsigned(ny_)},
            params,cells,cache,result,{first?ns(start,allocated):0,ns(start,ready),ns(ready,done),ns(done,applied)});
"""+t[end:]
    search.write_text(t)
    metal=src/"corner_via_square.mm"
    t=metal.read_text().replace('#include "corner_via_square.hpp"','#include "corner_via_resident.hpp"')
    t=replace(t,"uint valid,blocked,track,term,layer_occ,history,seen,memo,owner,offset,count;",
              "uint cell,blocked,track,term,layer_occ,history,owner;")
    t=replace(t,"kernel void square","struct Span {int dy,lo,hi;};\nkernel void square")
    t=replace(t,"device const uint* disk", "device const ushort* occupancy")
    t=replace(t,"uint i [[thread_index_in_threadgroup]]", """device uint2* sites [[buffer(4)]], constant uint4& dims [[buffer(5)]],
                   constant Span* spans [[buffer(6)]], uint i [[thread_index_in_threadgroup]]""")
    t=replace(t,"    bool track=", "    bool valid=c.cell!=0xffffffffu;\n    uint2 memo=valid ? sites[c.cell] : uint2(0);\n    bool track=")
    t=t.replace("call=c.valid","call=valid").replace("c.seen","memo.x").replace("c.memo","memo.y")
    t=replace(t,"else for (uint j=0;j<c.count;++j) value=max(value,disk[c.offset+j]);",SHADER_SCAN)
    t=replace(t,"\n}\n)\";", """
    threadgroup_barrier(mem_flags::mem_device);
    if ((a.writes>>i)&1u) sites[c.cell]=uint2(p.gen,a.memo[i]);
}
)\";""")
    metal.write_text(t[:t.index("};\nAnswer solve(")]+BACKEND)
