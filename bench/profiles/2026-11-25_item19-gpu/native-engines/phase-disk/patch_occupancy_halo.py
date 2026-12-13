# SPDX-License-Identifier: AGPL-3.0-or-later
"""Extend the priority-tiled diagnostic with read-only occupancy around its writable tiles."""
import argparse
from pathlib import Path

from instrument import change


def prepare(tree):
    src = tree / "src"
    search = src / "router_search.cpp"
    change(search, "            const int ox=0,oy=0,width=8,height=int(tiles.size())*8;", """
            // Cover all via-disk reads from writable cells, including block probes.
            std::vector<int> halo;
            for (int tile : tiles) {
                int x=8*(tile%bx), y=8*(tile/bx);
                for (int ty=std::max(0,y-vc.r)/8;ty<=std::min(ny_-1,y+7+vc.r)/8;++ty)
                    for (int tx=std::max(0,x-vc.r)/8;tx<=std::min(nx_-1,x+7+vc.r)/8;++tx) {
                        int t=ty*bx+tx;
                        if (!std::binary_search(tiles.begin(),tiles.end(),t)) halo.push_back(t);
                    }
            }
            std::sort(halo.begin(),halo.end());
            halo.erase(std::unique(halo.begin(),halo.end()),halo.end());
            const int ox=int(halo.size()),oy=0,width=8,height=int(tiles.size())*8;""")
    change(search, "for (int v : {2,int(ordinal)", "for (int v : {3,int(ordinal)")
    anchor = '            const auto stem="tiles-"'
    change(search, anchor, """            for (int t:halo) u(t);
            for (int t:halo) {
                u(blocks[(t/bx)*blk_nx_+t%bx]);
                const bool per_layer=soft_margin_on_ && !hard_;
                for (int ll=0;ll<(per_layer ? nl_ : 1);++ll) {
                    for (int pos=0;pos<64;++pos) {
                        int xx=std::min(nx_-1,(t%bx)*8+pos%8);
                        int yy=std::min(ny_-1,(t/bx)*8+pos/8);
                        int cc=yy*nx_+xx;
                        u(per_layer ? cnt[ll*layer_stride+cc] : (margin_map()?site_m_nz_[cc]:site_occ_[cc]));
                    }
                }
            }
""" + anchor)

    kernel = src / "patch_kernel.hpp"
    change(kernel, "    device const uint* tiles;", """    device const uint* tiles;
    device const uint* halo_ids;
    device const uint* halo_data;
    device const uint* occupancy_tile(int x,int y) {
        uint tile=(uint(y)/8)*((p->nx+7)/8)+uint(x)/8;
        int lo=0,hi=p->ox;
        while (lo<hi) {
            int mid=(lo+hi)/2;
            if (halo_ids[mid]<tile) lo=mid+1;
            else hi=mid;
        }
        if (lo>=p->ox || halo_ids[lo]!=tile) return nullptr;
        uint layers=(p->margin && !p->hard) ? p->nl : 1;
        return halo_data+lo*(1+64*layers);
    }""")
    change(kernel, "    s.nodes=reinterpret_cast<device Node*>(ptr);", """    s.nodes=reinterpret_cast<device Node*>(ptr);
    s.halo_ids=ptr+9*p->nl*s.area();
    s.halo_data=s.halo_ids+p->ox;""")
    change(kernel, """                    if (k<0) return false;
                    occupied=sites[k].block!=0;""", """                    if (k>=0) occupied=sites[k].block!=0;
                    else {
                        device const uint* halo=occupancy_tile(8*bx,8*by);
                        if (!halo) return false;
                        occupied=halo[0]!=0;
                    }""")
    change(kernel, "                        if (k<0) return false;", """                        if (k<0) {
                            device const uint* halo=occupancy_tile(xx,yy);
                            if (!halo) return false;
                            uint offset=1+(yy%8)*8+xx%8;
                            if (p->hard) {
                                if (halo[offset]) { value=1; break; }
                            } else {
                                uint layers=p->margin ? p->nl : 1;
                                for (uint l=0;l<layers;++l) value=max(value,int(halo[offset+l*64]));
                            }
                            continue;
                        }""")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("sparse_source", type=Path)
    prepare(parser.parse_args().sparse_source)
