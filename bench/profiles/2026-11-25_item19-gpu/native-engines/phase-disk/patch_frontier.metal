// SPDX-License-Identifier: AGPL-3.0-or-later
#include <metal_stdlib>
using namespace metal;
#pragma clang fp contract(off)

struct Params {
    uint version, ordinal, part, nx, ny, nl, net, gen;
    int rx0, ry0, rx1, ry1, ox, oy, width, height;
    uint hard, margin;
    float pres, via_cost;
    uint steps, valid, pathmax, no_tracks, radius, nspans, nkeys, limited, floor_lo, floor_hi;
};
struct Node {
    float g;
    int parent;
    uint seen, fields, physical, count;
    float history;
    uint forbidden;
    float heuristic;
};
struct Site { int owner; uint seen, memo, occupancy, block, corridor; };
enum Stop : uint { limit, outside, external_key, geometry, missing_parent, reached_goal, empty_queue };

struct Search {
    device const Params* p;
    device ulong* queue;
    device const float* bend;
    device const float* step;
    device const int* spans;
    device const uint* near_mask;
    device Node* nodes;
    device Site* sites;
    uint size, valid;
#ifdef HR_PATCH_LIVE
    device uint* probes;
#endif
    int area() { return p->width*p->height; }
    int slot(int x,int y) {
        if (x<p->ox || x>=p->ox+p->width || y<p->oy || y>=p->oy+p->height) return -1;
        return (y-p->oy)*p->width+x-p->ox;
    }
    int dx(int n) { return n%int(p->nx); }
    int dy(int n) { return (n/int(p->nx))%int(p->ny); }
    int layer(int n) { return n/int(p->nx*p->ny); }
    bool track_ok(uint physical) {
        uint who=physical&0x0fffffffu;
        return !(physical&0x10000000u) && (who==0x0fffffffu || who==p->net);
    }
    void push(ulong key) {
        uint i=size++;
        while (i) {
            uint parent=(i-1)/2;
            if (queue[parent]<=key) break;
            queue[i]=queue[parent]; i=parent;
        }
        queue[i]=key;
    }
    ulong pop() {
        ulong key=queue[0], last=queue[--size];
        uint i=0;
        while (2*i+1<size) {
            uint child=2*i+1;
            if (child+1<size && queue[child+1]<queue[child]) ++child;
            if (last<=queue[child]) break;
            queue[i]=queue[child]; i=child;
        }
        if (size) queue[i]=last;
        return key;
    }
    void offer(device Node& dest,int n,int nb,uint direction,uint since,float cost,
               float popped,device uint* row) {
        bool seen=dest.seen==p->gen;
        if (seen && cost>=dest.g) return;
#ifdef HR_PATCH_LIVE
        // The host must reproduce the original heuristic cache touches, including infinite estimates.
        ++probes[0];
        probes[probes[0]]=uint(nb);
#endif
        if (!isfinite(dest.heuristic)) return;
        bool reopened=seen && (dest.fields&0x1000u);
        if (reopened && since<((dest.fields>>16)&255u)) valid=0;
        dest.g=cost; dest.parent=n; dest.seen=p->gen;
        dest.fields=(dest.fields&~0x10ffu)|direction;
        if (!reopened) dest.fields=(dest.fields&~0xff0000u)|(since<<16);
        float priority=cost+dest.heuristic;
        if (p->pathmax && popped>priority) priority=popped;
        uint bits=as_type<uint>(priority+0.0f);
        uint hi=(bits&0x80000000u)?~bits:(bits|0x80000000u);
        push((ulong(hi)<<32)|uint(nb));
        device uint* output=row+7+6*row[2]++;
        output[0]=nb; output[1]=hi; output[2]=as_type<uint>(dest.g);
        output[3]=dest.parent; output[4]=dest.seen; output[5]=dest.fields;
    }
    // Return false if this fresh site's original occupancy inputs extend beyond the patch.
    bool via(int x,int y,device Site& site,thread int& value,thread uint& misses) {
        if (site.seen==p->gen) {
            uint stored=site.memo&65535u;
            value=stored==65535u?-1:int(stored); return true;
        }
        ++misses;
        bool allowed=site.owner==-1 || site.owner==int(p->net);
        value=allowed?0:-1;
        if (allowed && (p->hard || p->pres>0.0f)) {
            int r=int(p->radius);
            bool occupied=false;
            for (int by=max(0,y-r)/8;by<=min(int(p->ny)-1,y+r)/8 && !occupied;++by)
                for (int bx=max(0,x-r)/8;bx<=min(int(p->nx)-1,x+r)/8 && !occupied;++bx) {
                    int k=slot(8*bx,8*by);
                    if (k<0) return false;
                    occupied=sites[k].block!=0;
                }
            if (occupied) {
                for (uint j=0;j<p->nspans;++j) {
                    int yy=y+spans[3*j];
                    if (yy<0 || yy>=int(p->ny)) continue;
                    for (int xx=max(0,x+spans[3*j+1]);xx<=min(int(p->nx)-1,x+spans[3*j+2]);++xx) {
                        int k=slot(xx,yy);
                        if (k<0) return false;
                        if (p->hard) {
                            if (sites[k].occupancy) { value=1; break; }
                        } else if (p->margin) {
                            for (uint l=0;l<p->nl;++l) value=max(value,int(nodes[l*area()+k].count));
                        } else value=max(value,int(sites[k].occupancy));
                    }
                    if (p->hard && value) break;
                }
            }
        }
        site.seen=p->gen;
        site.memo=(site.memo&0xffff0000u)|(allowed?uint(min(value,65534)):65535u);
        return true;
    }
    Stop expand(ulong key,int n,int l,int x,int y,int k,float f,device uint* row) {
        device Node& cur=nodes[l*area()+k];
        uint flags=(cur.fields>>8)&255u, pd=cur.fields&255u, since=(cur.fields>>16)&255u;
        if (flags&2) return reached_goal;
        cur.fields|=0x1000u;
        float g=cur.g;
        row[0]=uint(key); row[1]=uint(key>>32); row[2]=0;
        const int xx_dir[8]={1,1,0,-1,-1,-1,0,1}, yy_dir[8]={0,1,1,1,0,-1,-1,-1};
        if (!(p->no_tracks&(1u<<l))) for (uint d=0;d<8;++d) {
            int xx=x+xx_dir[d], yy=y+yy_dir[d];
            if (xx<p->rx0 || xx>p->rx1 || yy<p->ry0 || yy>p->ry1) continue;
            int nk=slot(xx,yy);
            if (nk<0) return outside;
            if (!sites[nk].corridor) continue;
            device Node& dest=nodes[l*area()+nk];
            if (dest.forbidden) continue;
            float stride=step[l*8+d], b=bend[min(pd,8u)*8+d];
            if (dest.seen==p->gen && (g+(stride+b)>=dest.g || g+(stride*(1.0f+dest.history)+b)>=dest.g)) continue;
            bool terminal=dest.fields&0x100u;
            if (!terminal && !track_ok(dest.physical)) continue;
            if ((flags&1) || terminal || ((cur.physical|dest.physical)&0x20000000u)) return geometry;
            if (p->hard && dest.count) continue;
            float price=(1.0f+dest.history)*(1.0f+p->pres*float(dest.count));
            int nb=int((l*p->ny+yy)*p->nx+xx);
            offer(dest,n,nb,d,min(255u,since+1),g+(stride*price+b),f,row);
        }
        uint misses=0;
        device Site& site=sites[k];
        if (pd!=8 && !(site.memo&0xff0000u)) {
            uint mask=0;
            for (uint j=0;j<p->nl;++j) {
                if (int(j)==l) continue;
                device Node& dest=nodes[j*area()+k];
                if (dest.forbidden || (dest.seen==p->gen && (g+p->via_cost>=dest.g ||
                    g+p->via_cost*(1.0f+dest.history)>=dest.g))) continue;
                if (!(dest.fields&0x100u) && !track_ok(dest.physical)) continue;
                if (p->hard && dest.count) continue;
                mask|=1u<<j;
            }
            int occ=0;
            if (mask && !via(x,y,site,occ,misses)) return outside;
            if (mask && occ>=0 && !(p->hard && occ)) {
                bool near=false;
                if (!(valid && since>=p->steps)) {
                    int parent=n;
                    for (uint i=0;i<p->steps && parent>=0;++i) {
                        int px=dx(parent),py=dy(parent), t=slot(px,py);
                        if (t<0) return missing_parent;
                        device Node& prev=nodes[layer(parent)*area()+t];
                        int ax=px-x,ay=py-y,steps=int(p->steps);
                        if ((prev.fields&255u)==8 && abs(ax)<=steps && abs(ay)<=steps &&
                            near_mask[(ay+steps)*(2*steps+1)+ax+steps]) { near=true; break; }
                        parent=prev.parent;
                    }
                }
                if (!near) for (uint j=0;j<p->nl;++j) if (mask&(1u<<j)) {
                    device Node& dest=nodes[j*area()+k];
                    float price=(1.0f+dest.history)*(1.0f+p->pres*float(max(uint(occ),dest.count)));
                    offer(dest,n,(j*p->ny+y)*p->nx+x,8,0,g+p->via_cost*price,f,row);
                }
            }
        }
        row[3]=valid; row[4]=misses; row[5]=site.seen; row[6]=site.memo;
        return limit;
    }
};

kernel void run_patch(device uint* raw [[buffer(0)]],device ulong* heap [[buffer(1)]],
                      device uint* result [[buffer(2)]]) {
    device const Params* p=reinterpret_cast<device const Params*>(raw);
    Search s;
    s.p=p; s.queue=heap; s.size=0; s.valid=p->valid;
    device uint* ptr=raw+30;
    for (uint i=0;i<p->nkeys;++i) { s.push((ulong(ptr[1])<<32)|ptr[0]); ptr+=2; }
    s.bend=reinterpret_cast<device float*>(ptr); ptr+=72;
    s.step=reinterpret_cast<device float*>(ptr); ptr+=8*p->nl;
    s.spans=reinterpret_cast<device int*>(ptr); ptr+=3*p->nspans;
    s.near_mask=ptr; ptr+=(2*p->steps+1)*(2*p->steps+1);
    s.sites=reinterpret_cast<device Site*>(ptr); ptr+=6*s.area();
    s.nodes=reinterpret_cast<device Node*>(ptr);
    uint completed=0;
    Stop reason=limit;
    while (completed<128) {
        if (!s.size) { reason=empty_queue; break; }
        ulong k=s.pop();
        if (p->limited && k>=((ulong(p->floor_hi)<<32)|p->floor_lo)) { reason=external_key; break; }
        int n=int(uint(k)), x=s.dx(n), y=s.dy(n), l=s.layer(n), index=s.slot(x,y);
        if (index<0) { reason=outside; break; }
        device Node& node=s.nodes[l*s.area()+index];
        if ((node.fields&0x1000u) || !isfinite(node.heuristic)) continue;
        uint hi=uint(k>>32);
        float f=as_type<float>((hi&0x80000000u)?(hi&0x7fffffffu):~hi);
#ifdef HR_PATCH_LIVE
        s.probes=result+2+128*73+12*completed;
        s.probes[0]=0;
#endif
        reason=s.expand(k,n,l,x,y,index,f,result+2+completed*73);
        if (reason!=limit) break;
        ++completed;
    }
    result[0]=completed; result[1]=uint(reason);
}
