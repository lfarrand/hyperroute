# SPDX-License-Identifier: AGPL-3.0-or-later
"""Supply up to 81 eight-cell tiles around the lowest pending keys of a live frontier."""
import argparse
from pathlib import Path
from instrument import change
from patch_live import prepare as live


def prepare(tree):
    live(tree)
    src=tree/"src"
    search=src/"router_search.cpp"
    change(search,'#include "patch_live.hpp"', '#include "patch_live.hpp"\n#include <fstream>')
    lo='            const int ox=std::max(0,(x/8-4)*8), oy=std::max(0,(y/8-4)*8);'
    hi='            const int width=std::min(72,nx_-ox), height=std::min(72,ny_-oy);'
    change(search,lo+'\n'+hi,'')
    anchor='            for (int v : {1,int(ordinal),part,nx_,ny_,nl_,net,int(cx.search_gen),'
    change(search,anchor,"""            const int bx=(nx_+7)/8, by=(ny_+7)/8;
            std::vector<int> centers;
            for (auto key:keys) {
                const int node=detail::heap_node(key), tile=(node_y(node)/8)*bx+node_x(node)/8;
                if (std::find(centers.begin(),centers.end(),tile)==centers.end()) centers.push_back(tile);
                if (centers.size()==40) break;
            }
            std::vector<int> tiles=centers;
            const size_t budget=std::min<size_t>(81,size_t(bx)*by);
            for (int radius=1; tiles.size()<budget; ++radius) {
                for (int t:centers) {
                    for (int dy=-radius;dy<=radius;++dy) for (int dx=-radius;dx<=radius;++dx) {
                        if (std::abs(dx)+std::abs(dy)!=radius || tiles.size()==budget) continue;
                        int tx=t%bx+dx, ty=t/bx+dy;
                        if (tx<0 || tx>=bx || ty<0 || ty>=by) continue;
                        int tile=ty*bx+tx;
                        if (std::find(tiles.begin(),tiles.end(),tile)==tiles.end()) tiles.push_back(tile);
                    }
                }
            }
            std::sort(tiles.begin(),tiles.end());
            auto emit_cells=[&](auto emit) {
                for (int t:tiles) for (int pos=0;pos<64;++pos) {
                    // Tail padding at a board boundary is never addressable by the kernel.
                    int xx=std::min(nx_-1,(t%bx)*8+pos%8), yy=std::min(ny_-1,(t/bx)*8+pos/8);
                    emit(xx,yy);
                }
            };
            const int ox=0,oy=0,width=8,height=int(tiles.size())*8;
            for (int v : {2,int(ordinal),part,nx_,ny_,nl_,net,int(cx.search_gen),""")
    anchor='            for (int yy=oy;yy<oy+height;++yy) for (int xx=ox;xx<ox+width;++xx) {'
    change(search,anchor,'            for (int tile:tiles) u(tile);\n            emit_cells([&](int xx,int yy) {')
    change(search,'            }\n            for (int ll=0;ll<nl_;++ll) for (int yy=oy;yy<oy+height;++yy) for (int xx=ox;xx<ox+width;++xx) {',
           '            });\n            for (int ll=0;ll<nl_;++ll) emit_cells([&](int xx,int yy) {')
    change(search,'                f(hv);\n            }\n            device=patch_live::run(input);',"""                f(hv);
            });
            const auto stem="tiles-"+std::to_string(ordinal)+"-"+std::to_string(part);
            auto write=[&](const std::string& filename,const std::vector<uint32_t>& words) {
                std::ofstream out; out.exceptions(std::ios::badbit|std::ios::failbit);
                out.open(filename,std::ios::binary); out.write(reinterpret_cast<const char*>(words.data()),4*words.size());
                out.close();
            };
            write(stem+".bin",input);
            device=patch_live::run(input);
            std::vector<uint32_t> result{uint32_t(device.pops.size()),device.stop};
            for (const auto& pop:device.pops)
                result.insert(result.end(),pop.words.begin(),pop.words.begin()+7+6*pop.words[2]);
            write(stem+".device",result);""")
    kernel=src/"patch_kernel.hpp"
    change(kernel,'    device const Params* p;','    device const Params* p;\n    device const uint* tiles;')
    change(kernel,'''        if (x<p->ox || x>=p->ox+p->width || y<p->oy || y>=p->oy+p->height) return -1;
        return (y-p->oy)*p->width+x-p->ox;''','''        if (x<0 || y<0 || x>=int(p->nx) || y>=int(p->ny)) return -1;
        uint tile=(uint(y)/8)*((p->nx+7)/8)+uint(x)/8;
        int lo=0,hi=p->height/8;
        while (lo<hi) {
            int mid=(lo+hi)/2;
            if (tiles[mid]<tile) lo=mid+1;
            else hi=mid;
        }
        if (lo>=p->height/8 || tiles[lo]!=tile) return -1;
        return lo*64+(y%8)*8+x%8;''')
    change(kernel,'    s.sites=reinterpret_cast<device Site*>(ptr);',
           '    s.tiles=ptr; ptr+=p->height/8;\n    s.sites=reinterpret_cast<device Site*>(ptr);')


if __name__=="__main__":
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("source",type=Path)
    prepare(p.parse_args().source)
