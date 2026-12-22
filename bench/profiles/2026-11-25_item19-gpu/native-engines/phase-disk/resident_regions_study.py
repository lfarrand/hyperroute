# SPDX-License-Identifier: AGPL-3.0-or-later
"""Build a live Metal queue that reads all spatial regions loaded in this build."""
from pathlib import Path
from zipfile import ZipFile

from corner_page_batch import replace

ROOT = Path(__file__).resolve().parent

ALLOC = """
        auto& planes=global.planes;
        const int W=cfg.grid_w,H=cfg.grid_height,L=cfg.layers;
        std::size_t cold=0;
        if (!planes[0].buffer) {
            planes[0].allocate(pipeline.device,W,H,L,sizeof(Vertex),true);
            planes[1].allocate(pipeline.device,W,H,L,sizeof(Square),true);
            planes[2].allocate(pipeline.device,4*W,4*H,L,sizeof(Cell),false);
            planes[3].allocate(pipeline.device,4*W,4*H,1,sizeof(Site),false);
            planes[4].allocate(pipeline.device,4*W,4*H,1,sizeof(unsigned short),false);
            cold=planes[0].valid.length+planes[1].valid.length;
        }
"""
STORE = """
        const int x=cfg.x,y=cfg.y,w=cfg.w,h=cfg.h;
        std::size_t sent_fields[5]={
            planes[0].load(x,y,w+1,h+1,vertices), planes[1].load(x,y,w,h,squares),
            planes[2].load(4*x,4*y,4*w,4*h,cells), planes[3].load(4*x,4*y,4*w,4*h,sites),
            planes[4].load(cfg.ox,cfg.oy,cfg.ow,cfg.oh,occupancy)};
        for (int i=0;i<5;++i) { buffers[i+1]=planes[i].buffer; input+=sent_fields[i]; }
        put(6,spans.data(),sizeof(Span)*spans.size());
        [encoder setBuffer:planes[0].valid offset:0 atIndex:12];
        [encoder setBuffer:planes[1].valid offset:0 atIndex:13];
        [encoder setBytes:fine_shape length:sizeof(fine_shape) atIndex:14]; input+=sizeof(fine_shape);
        input+=cold;
"""
LOCAL = """
            const bool fine=(tag&3u)==2;
            const int step=fine ? 4*W : W,rows=fine ? 4*H : H;
            const int l=index/(step*rows),gx=index%step,gy=(index/step)%rows;
            const bool vertex=(tag&3u)<2;
            const int px=fine?4*x:x,py=fine?4*y:y;
            const int width=fine?4*w:w+int(vertex),height=fine?4*h:h+int(vertex);
            if (gx<px || gy<py || gx>=px+width || gy>=py+height) {
                const unsigned extra[]={0,2,1,3};
                for (unsigned i=0;i<extra[tag&3u];++i) word();
                continue;
            }
            index=unsigned((l*height+gy-py)*width+gx-px);
"""
MISSING = """
        bool missing=false;
        for (int Y=yl;Y<=yh;++Y) for (int X=xl;X<=xh;++X)
            missing=missing || !sq_valid[Y*stride+X];
        if (missing) { reason=2; break; }
"""


def prepare(tree):
    src = tree / "src"
    with ZipFile(ROOT / "m4-backward-mutations.zip") as archive:
        for name in ("backward_patch.hpp", "backward_patch.mm", "router_search.cpp"):
            if (src / name).read_bytes() != archive.read("audit/source/src/" + name):
                raise ValueError("mutation source differs")
    (src / "resident_regions.hpp").write_bytes((ROOT / "resident_regions.hpp").read_bytes())
    h = src / "backward_patch.hpp"
    h.write_text(replace(h.read_text(), "Config cfg{};", "Config cfg{}; int fine_shape[2]{};"))
    r = src / "router_search.cpp"
    r.write_text(replace(r.read_text(), "auto& vc=via_classes_[p.via_class];\n            c.hard", "b.fine_shape[0]=nx_; b.fine_shape[1]=ny_;\n            auto& vc=via_classes_[p.via_class];\n            c.hard"))
    mm = src / "backward_patch.mm"
    t = replace(mm.read_text(), "namespace backward_patch {", '#include "resident_regions.hpp"\nnamespace backward_patch {')
    t = replace(t, "struct GlobalQueue {", "struct GlobalQueue {\n    std::array<RegionPlane,5> planes;")
    t = replace(t, "q.build=0;", "q.planes={}; q.build=0;")
    t = replace(t, "auto ready=Clock::now();", ALLOC + "\n        auto ready=Clock::now();")
    t = replace(t, "device const Span* spans) {", "device const Span* spans,constant int2& shape) {")
    t = replace(t, "int i=(y-4*c.y)*4*c.w+x-4*c.x;", "int i=y*4*c.grid_w+x;")
    t = replace(t, "cells[layer*16*c.w*c.h+i]", "cells[layer*16*c.grid_w*c.grid_height+i]")
    t = replace(t, "yy<c.oy || yy>=c.oy+c.oh", "yy<0 || yy>=shape.y")
    t = replace(t, "max(c.ox,x+spans[s].left);xx<=min(c.ox+c.ow-1,x+spans[s].right)", "max(0,x+spans[s].left);xx<=min(shape.x-1,x+spans[s].right)")
    t = replace(t, "occupancy[(yy-c.oy)*c.ow+xx-c.ox]", "occupancy[yy*4*c.grid_w+xx]")
    t = replace(t, "device uint* journal [[buffer(11)]])", """device uint* journal [[buffer(11)]],
                 device const uchar* v_valid [[buffer(12)]],device const uchar* sq_valid [[buffer(13)]],
                 constant int2& shape [[buffer(14)]])""")
    t = replace(t, "int stride=c.w+1, plane=stride*(c.h+1), total=plane*c.layers;", "int stride=c.grid_w, plane=stride*int(c.grid_height);")
    t = replace(t, "if (x<c.x || x>c.x+c.w || y<c.y || y>c.y+c.h)", "if (!v_valid[y*stride+x])")
    t = replace(t, "int rem=(y-c.y)*stride+x-c.x", "int rem=y*stride+x")
    t = replace(t, "if (xl<c.x || xh>=c.x+c.w || yl<c.y || yh>=c.y+c.h) { reason=2; break; }", MISSING)
    t = replace(t, "sq[(l*c.h+Y-c.y)*c.w+X-c.x]", "sq[l*plane+Y*stride+X]")
    t = replace(t, "int j=(Y-c.y)*c.w+X-c.x;", "int j=Y*stride+X;")
    t = replace(t, "uint index=uint(l*c.w*c.h+j)", "uint index=uint(l*plane+j)")
    t = replace(t, "cells,sites,occ,spans);", "cells,sites,occ,spans,shape);")
    t = replace(t, "sq[dest*c.w*c.h+j]", "sq[dest*plane+j]")
    a = t.index("        auto vec=")
    t = t[:a] + STORE + t[t.index("        buffers[7]=", a):]
    t = replace(t, "            switch (tag&3u)", LOCAL + "            switch (tag&3u)")
    # Save the exact gather once before mutation. File I/O sits outside the component clocks.
    t = replace(t, "        auto hash_done=", """
        char raw_name[64]; std::snprintf(raw_name,sizeof(raw_name),"region-%u-part-%u.bin",build,sequence);
        auto raw=std::fopen(raw_name,"wbx");
        if (!raw) throw std::runtime_error("fresh spatial capture required");
        auto save=[&](const void* p,std::size_t n){
            if (std::fwrite(p,1,n,raw)!=n) throw std::runtime_error("spatial capture write failed");
        };
        auto vector=[&](const auto& v){save(v.data(),v.size()*sizeof(v[0]));};
        save(&cfg,sizeof(cfg)); vector(vertices); vector(squares); vector(cells); vector(sites);
        vector(occupancy); vector(spans);
        if (std::fclose(raw)) throw std::runtime_error("spatial capture close failed");
        auto hash_done=""")
    t = replace(t, "        digest(false,after);", """
        std::fprintf(stderr,"hr_region_bytes %u %u %zu %zu %zu %zu %zu %zu %d %d\\n",build,sequence,cold,
                     sent_fields[0],sent_fields[1],sent_fields[2],sent_fields[3],sent_fields[4],fine_shape[0],fine_shape[1]);
        digest(false,after);""")
    mm.write_text(t)
