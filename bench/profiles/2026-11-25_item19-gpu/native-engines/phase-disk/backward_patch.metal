// SPDX-License-Identifier: AGPL-3.0-or-later
#include <metal_stdlib>
using namespace metal;
#pragma clang fp contract(off)
struct Vertex { uint id,flags,key; float distance,h; };
struct Square { float horizontal,vertical,diagonal,track,via; uint cached,called,written; };
struct Site { uint valid,value,owner; };
struct Cell { uint eligible,occ; float history; };
struct Span { int dy,left,right; };
struct Pop { uint id,key; float distance; };
struct Config {
    int x,y,w,h,layers,grid_w,cx0,cy0,cx1,cy1,rx0,ry0,rx1,ry1;
    int ox,oy,ow,oh,nspans,hard,vias,has_cap;
    uint no_tracks,external_key,external_id;
    float pressure,base,cap;
};

void offer(device Vertex& target,float distance) {
    if (!(target.flags&2) || distance<target.distance) {
        target.flags=(target.flags&1)|2;
        target.distance=distance;
        target.key=as_type<uint>(distance+target.h);
    }
}

float via_price(constant Config& c,device Square& square,int X,int Y,int layer,
                device const Cell* cells,device Site* sites,device const ushort* occupancy,
                device const Span* spans) {
    if (square.cached) return square.via;
    square.cached=1;
    // A finite value or infinity is the scalar static/clean shortcut. NaN requests the disk scan.
    if (!isnan(square.via)) return square.via;
    float best=INFINITY;
    int x0=max(4*X,c.rx0), y0=max(4*Y,c.ry0);
    for (int y=y0;y<=min(4*Y+3,c.ry1);++y) {
        for (int x=x0;x<=min(4*X+3,c.rx1);++x) {
            int i=(y-4*c.y)*4*c.w+x-4*c.x;
            Cell cell=cells[layer*16*c.w*c.h+i];
            if (!cell.eligible) continue;
            uint bit=1u<<((y-y0)*4+x-x0);
            square.called|=bit;
            device Site& site=sites[i];
            uint value=site.value;
            if (!site.valid) {
                value=site.owner ? 0u : 65535u;
                if (site.owner && (c.hard || c.pressure>0.0f)) {
                    for (int s=0;s<c.nspans;++s) {
                        int yy=y+spans[s].dy;
                        if (yy<c.oy || yy>=c.oy+c.oh) continue;
                        for (int xx=max(c.ox,x+spans[s].left);xx<=min(c.ox+c.ow-1,x+spans[s].right);++xx)
                            value=max(value,uint(occupancy[(yy-c.oy)*c.ow+xx-c.ox]));
                    }
                    if (c.hard && value) value=1;
                }
                site.valid=1; site.value=site.owner ? min(value,65534u) : 65535u;
                square.written|=bit;
            }
            if (!site.owner || (value==65535u && !(square.written&bit)) || (c.hard && value)) continue;
            float cost=1.0f+cell.history;
            if (!c.hard) cost=cost*(1.0f+fma(c.pressure,float(max(cell.occ,value)),0.0f));
            best=min(best,c.base*cost);
            if (best<=c.base) { square.via=c.base; return c.base; }
        }
    }
    square.via=best; return best;
}

kernel void walk(constant Config& c [[buffer(0)]],device Vertex* v [[buffer(1)]],
                 device Square* sq [[buffer(2)]],device const Cell* cells [[buffer(3)]],
                 device Site* sites [[buffer(4)]],device const ushort* occ [[buffer(5)]],
                 device const Span* spans [[buffer(6)]],device Pop* pops [[buffer(7)]],
                 device uint2& result [[buffer(8)]]) {
    int stride=c.w+1, plane=stride*(c.h+1), total=plane*c.layers;
    uint count=0,reason=0;
    for (;count<256;++count) {
        uint key=c.external_key,id=c.external_id; int winner=-1;
        for (int i=0;i<total;++i) {
            if ((v[i].flags&6)!=2) continue;
            if (v[i].key<key || (v[i].key==key && v[i].id<id)) {
                key=v[i].key; id=v[i].id; winner=i;
            }
        }
        if (winner<0) { reason=1; break; }
        int l=winner/plane, rem=winner%plane;
        int x=c.x+rem%stride, y=c.y+rem/stride;
        int xl=max(c.cx0,x-1),xh=min(c.cx1,x),yl=max(c.cy0,y-1),yh=min(c.cy1,y);
        if (xl<c.x || xh>=c.x+c.w || yl<c.y || yh>=c.y+c.h) { reason=2; break; }
        // Return before the first source can establish a new cap, or the active cap stops the build.
        if ((v[winner].flags&1) || (c.has_cap && as_type<float>(key)>=c.cap)) { reason=3; break; }
        float d=v[winner].distance;
        pops[count]={id,key,d};
        v[winner].flags|=4;
        if (l>=32 || !(c.no_tracks&(1u<<l))) {
            for (int Y=yl;Y<=yh;++Y) for (int X=xl;X<=xh;++X) {
                device Square& s=sq[(l*c.h+Y-c.y)*c.w+X-c.x];
                if (!isfinite(s.track)) continue;
                int dx=(x==X ? 1 : -1),dy=(y==Y ? stride : -stride);
                offer(v[winner+dx],d+fma(s.horizontal,s.track,0.0f));
                offer(v[winner+dy],d+fma(s.vertical,s.track,0.0f));
                offer(v[winner+dx+dy],d+fma(s.diagonal,s.track,0.0f));
            }
        }
        if (c.vias) {
            for (int Y=yl;Y<=yh;++Y) for (int X=xl;X<=xh;++X) {
                int j=(Y-c.y)*c.w+X-c.x;
                float price=via_price(c,sq[l*c.w*c.h+j],X,Y,l,cells,sites,occ,spans);
                if (!isfinite(price)) continue;
                for (int dest=0;dest<c.layers;++dest) {
                    if (dest==l) continue;
                    device Vertex& target=v[dest*plane+rem];
                    if ((target.flags&1) || isfinite(sq[dest*c.w*c.h+j].track))
                        offer(target,d+price);
                }
            }
        }
    }
    result=uint2(count,reason);
}
