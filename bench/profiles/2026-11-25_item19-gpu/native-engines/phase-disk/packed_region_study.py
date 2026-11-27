# SPDX-License-Identifier: AGPL-3.0-or-later
"""Load compressed first-use rows into the live backward search's retained regions."""
from pathlib import Path
from zipfile import ZipFile

from corner_page_batch import replace

ROOT = Path(__file__).resolve().parent

LOAD = """
    template<class T>
    void pack(PackedRows& dst,unsigned kind,int x,int y,int w,int h,const std::vector<T>& records) {
        if (x<0 || y<0 || x+w>pitch || y+h>height || records.size()!=std::size_t(w)*h*layers)
            throw std::runtime_error("packed refill outside plane");
        for (int row=0;row<h;++row) {
            int col=0;
            while (col<w) {
                auto at=std::size_t(y+row)*pitch+x+col;
                if (loaded[at]) { ++col; continue; }
                int end=col;
                while (end<w && end-col<64 && !loaded[at+end-col]) ++end;
                std::fill_n(loaded.begin()+at,end-col,1);
                for (int l=0;l<layers;++l) {
                    auto index=at+std::size_t(l)*pitch*height;
                    dst.run(kind,unsigned(index),records.data()+(l*h+row)*w+col,end-col);
                }
                col=end;
            }
        }
    }
"""

SEND = """
        const int x=cfg.x,y=cfg.y,w=cfg.w,h=cfg.h;
        PackedRows rows;
        planes[0].pack(rows,0,x,y,w+1,h+1,vertices);
        planes[1].pack(rows,1,x,y,w,h,squares);
        planes[2].pack(rows,2,4*x,4*y,4*w,4*h,cells);
        planes[3].pack(rows,3,4*x,4*y,4*w,4*h,sites);
        planes[4].pack(rows,4,cfg.ox,cfg.oy,cfg.ow,cfg.oh,occupancy);
        auto wire=rows.packet();
        auto encoded=Clock::now();
        auto command=[pipeline.queue commandBuffer];
        if (!command) throw std::runtime_error("packed refill command unavailable");
        if (cold) {
            auto clear=[command blitCommandEncoder];
            if (!clear) throw std::runtime_error("directory clear unavailable");
            for (unsigned i=0;i<2;++i)
                [clear fillBuffer:planes[i].valid range:NSMakeRange(0,planes[i].valid.length) value:0];
            [clear endEncoding];
        }
        put(0,&cfg,sizeof(cfg));
        for (unsigned i=0;i<5;++i) buffers[i+1]=planes[i].buffer;
        put(6,spans.data(),sizeof(Span)*spans.size());
        if (wire[0]) {
            auto storage=[pipeline.device newBufferWithBytes:wire.data() length:wire.size()*4 options:MTLResourceStorageModeShared];
            auto unpack=[command computeCommandEncoder];
            if (!storage || !unpack) throw std::bad_alloc();
            input+=wire.size()*4;
            [unpack setComputePipelineState:pipeline.unpack];
            [unpack setBuffer:storage offset:0 atIndex:0];
            for (unsigned i=1;i<=5;++i) [unpack setBuffer:buffers[i] offset:0 atIndex:i];
            [unpack setBuffer:planes[0].valid offset:0 atIndex:6]; [unpack setBuffer:planes[1].valid offset:0 atIndex:7];
            [unpack setBuffer:buffers[0] offset:0 atIndex:8];
            [unpack dispatchThreadgroups:MTLSizeMake(wire[0],1,1) threadsPerThreadgroup:MTLSizeMake(64,1,1)];
            [unpack endEncoding];
        }
        auto encoder=[command computeCommandEncoder];
        if (!encoder) throw std::runtime_error("backward encoder failed");
        [encoder setComputePipelineState:pipeline.kernel];
"""
JOURNAL = """
        char wire_name[64]; std::snprintf(wire_name,sizeof(wire_name),"packed-%u-part-%u.bin",build,sequence);
        auto wire_file=std::fopen(wire_name,"wbx");
        if (!wire_file || std::fwrite(wire.data(),4,wire.size(),wire_file)!=wire.size() || std::fclose(wire_file))
            throw std::runtime_error("packed region journal failed");
        std::fprintf(stderr,"hr_packed_rows %u %u %u %zu %zu %lld %lld\\n",build,sequence,wire[0],wire.size()*4,cold,
                     (long long)nanos(hash_done,encoded),(long long)nanos(encoded,sent));
"""


def prepare(tree):
    src = tree / "src"
    mm, header = src/"backward_patch.mm", src/"resident_regions.hpp"
    with ZipFile(ROOT/"m4-backward-regions.zip") as old:
        for f in (mm, header):
            if f.read_bytes() != old.read("audit/source/src/" + f.name):
                raise ValueError("retained region source differs")
    t = header.read_text()
    t = replace(t, "#include <array>", '#include "packed_region_rows.hpp"')
    t = replace(t, "newBufferWithLength:plane options:", "newBufferWithLength:((plane+3)/4)*4 options:")
    a=t.index("            // Count this cold initialization")
    t=t[:a]+t[t.index("        }",a):]
    a=t.index("    template<class T>")
    header.write_text(t[:a] + LOAD + t[t.index("\n};",a):])
    (src / "packed_region_rows.hpp").write_bytes((ROOT / "packed_region_rows.hpp").read_bytes())
    t = replace(mm.read_text(), "id<MTLComputePipelineState> kernel;", "id<MTLComputePipelineState> kernel,unpack;")
    t = replace(t, ")METAL", (ROOT / "packed_region_rows.metal").read_text() + ")METAL")
    t = replace(t, "if (!kernel || !queue)", 'unpack=[device newComputePipelineStateWithFunction:[library newFunctionWithName:@"load_rows"] error:&error];\n        if (!unpack || !kernel || !queue)')
    a=t.index("        auto command=[pipeline.queue commandBuffer]")
    t=t[:a] + SEND + t[t.index("        [encoder setBuffer:planes[0].valid",a):]
    t=replace(t,"        input+=cold;","")
    a=t.index('        std::fprintf(stderr,"hr_region_bytes')
    t=t[:a]+JOURNAL+t[t.index("        digest(false,after);",a):]
    mm.write_text(t)
