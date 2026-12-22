// SPDX-License-Identifier: AGPL-3.0-or-later
// One immutable snapshot per wave. Each lane owns its proposal words.
struct Proposal { uint state, distance, words; };
struct Batch { uint issued, retired, settled_mask, exit; unsigned long long rank_hash; };

__device__ void quote(uint* words,uint& used,uint dest,float distance) {
    words[used++]=(dest<<2)|1u;
    words[used++]=__float_as_uint(distance);
}

__device__ Proposal price_corner(Config c,uint2 top,const Vertex* vertices,const Square* squares,
                                 const Cell* cells,const Site* sites,const ushort* occ,const Span* spans,
                                 int2 shape,const uchar* vvalid,const uchar* svalid,uint* words) {
    Proposal p{};
    int W=c.grid_w,H=c.grid_height,plane=W*H;
    int id=top.x,x=id%W,y=id/W%H,l=id/plane;
    if (!vvalid[y*W+x]) { p.state=1; return p; }
    Vertex origin=vertices[id];
    if (origin.flags&4) { p.state=4; return p; }
    int xl=max(c.cx0,x-1),xh=min(c.cx1,x),yl=max(c.cy0,y-1),yh=min(c.cy1,y);
    for (int Y=yl;Y<=yh;++Y) for (int X=xl;X<=xh;++X) {
        if (!svalid[Y*W+X]) { p.state=2; return p; }
    }
    if ((origin.flags&1) || (c.has_cap && __uint_as_float(top.y)>=c.cap)) { p.state=3; return p; }
    float d=origin.distance;
    p.distance=__float_as_uint(d);
    if (l>=32 || !(c.no_tracks&(1u<<l))) {
        for (int Y=yl;Y<=yh;++Y) for (int X=xl;X<=xh;++X) {
            const Square& s=squares[l*plane+Y*W+X];
            if (!isfinite(s.track)) continue;
            int dx=x==X ? 1 : -1, dy=y==Y ? W : -W;
            quote(words,p.words,id+dx,d+fmaf(s.horizontal,s.track,0.0f));
            quote(words,p.words,id+dy,d+fmaf(s.vertical,s.track,0.0f));
            quote(words,p.words,id+dx+dy,d+fmaf(s.diagonal,s.track,0.0f));
        }
    }
    if (c.vias) {
        for (int Y=yl;Y<=yh;++Y) for (int X=xl;X<=xh;++X) {
            int pos=Y*W+X, index=l*plane+pos;
            Square s=squares[index];
            bool fresh=!s.cached;
            float price=proposal_via(words,p.words,c,s,X,Y,l,cells,sites,occ,spans,shape);
            if (fresh) {
                words[p.words++]=(uint(index)<<2)|3u;
                words[p.words++]=__float_as_uint(price);
                words[p.words++]=s.called;
                words[p.words++]=s.written;
            }
            if (!isfinite(price)) continue;
            for (int dest=0;dest<c.layers;++dest) {
                if (dest==l) continue;
                uint target=dest*plane+y*W+x;
                if ((vertices[target].flags&1) || isfinite(squares[dest*plane+pos].track))
                    quote(words,p.words,target,d+price);
            }
        }
    }
    return p;
}

// Valid site and square values are immutable for this build. Each originally
// invalid record consulted by a proposal produces a write in its private log.
__device__ uint cache_conflict(const uint* words,uint length,const Square* squares,const Site* sites) {
    for (uint i=0;i<length;) {
        uint tag=words[i], kind=tag&3, index=tag>>2;
        if (kind==2 && sites[index].valid) return 4;
        if (kind==3 && squares[index].cached) return 3;
        i+=kind==3 ? 4 : 2;
    }
    return 0;
}

__device__ void commit(const uint* words,uint length,Vertex* vertices,Square* squares,Site* sites,
                       uint2* heap,uint& size,uint* journal,uint& used) {
    for (uint i=0;i<length;) {
        uint tag=words[i++],kind=tag&3,index=tag>>2;
        uint value=words[i++];
        if (kind==1) {
            // Include rejected and superseded offers in the proposal, then test
            // the current label in the original order at commit.
            offer(journal,used,vertices,heap,size,vertices[index],__uint_as_float(value));
        } else {
            journal[used++]=tag;
            journal[used++]=value;
            if (kind==2) {
                sites[index].valid=1;
                sites[index].value=value;
            } else {
                Square& s=squares[index];
                s.cached=1; s.via=__uint_as_float(value);
                journal[used++]=s.called=words[i++];
                journal[used++]=s.written=words[i++];
            }
        }
    }
}

__global__ void walk(Config c,Vertex* v,Square* sq,const Cell* cells,Site* sites,const ushort* occ,
                     const Span* spans,Pop* pops,uint4* result,const uint2* seed,uint end,uint2* backup,
                     uint2* counts,bool local,uint* journal,const uchar* vvalid,const uchar* svalid,
                     int2 shape,uint* scratch,Batch* batches,uint* batch_count) {
    extern __shared__ uint2 local_keys[];
    __shared__ uint2 ranked[32];
    __shared__ Proposal proposals[32];
    __shared__ uint issued;
    const uint lane=threadIdx.x;
    uint2* heap=local ? local_keys : backup;
    uint size=counts->y,cursor=counts->x;
    if (local) for (uint i=lane;i<size;i+=32) heap[i]=backup[i];
    __syncthreads();
    uint count=0,reason=0,used=0,rounds=0;
    const uint stride=2*(12+4*(c.layers-1))+4*(4+2*16);
    while (true) {
        if (lane==0) {
            issued=0;
            if (count<c.limit && !reason) {
                uint at=cursor;
                uint generated_mask=0;
                while (issued<32 && (at<end || size)) {
                    if (seed_wins(seed,end,at,heap,size)) ranked[issued]=seed[at++];
                    else {
                        ranked[issued]=heap[0];
                        retire(heap,size);
                        generated_mask|=1u<<issued;
                    }
                    ++issued;
                }
                for (uint i=0;i<issued;++i)
                    if (generated_mask&(1u<<i)) enqueue(heap,size,ranked[i]);
                if (!issued) reason=1;
            }
        }
        __syncthreads();
        if (!issued) break;
        if (lane<issued)
            proposals[lane]=price_corner(c,ranked[lane],v,sq,cells,sites,occ,spans,shape,vvalid,svalid,scratch+lane*stride);
        __syncthreads();
        if (lane==0) {
            Batch b{issued,0,0,0,14695981039346656037ull};
            for (uint i=0;i<issued;++i) {
                b.rank_hash=(b.rank_hash^ranked[i].x)*1099511628211ull;
                b.rank_hash=(b.rank_hash^ranked[i].y)*1099511628211ull;
            }
            for (uint i=0;i<issued;++i) {
                bool from_seed=seed_wins(seed,end,cursor,heap,size);
                uint2 key=from_seed ? seed[cursor] : heap[0];
                if (key.x!=ranked[i].x || key.y!=ranked[i].y) { b.exit=1; break; }
                Proposal p=proposals[i];
                // Spatial validity cannot change mid-command. A stale key can
                // retire immediately, even if its earlier proposal did more work.
                if (p.state!=1 && (v[key.x].flags&4)) {
                    pop_split(from_seed,cursor,heap,size);
                    ++b.retired;
                    continue;
                }
                if (p.state==4) { b.exit=2; break; }
                if (p.state) { reason=p.state; b.exit=6; break; }
                if (__float_as_uint(v[key.x].distance)!=p.distance) { b.exit=2; break; }
                const uint* words=scratch+i*stride;
                b.exit=cache_conflict(words,p.words,sq,sites);
                if (b.exit) break;
                pop_split(from_seed,cursor,heap,size);
                ++b.retired;
                b.settled_mask|=1u<<i;
                pops[count++]={key.x,key.y,__uint_as_float(p.distance)};
                v[key.x].flags|=4;
                journal[1+used++]=key.x<<2;
                commit(words,p.words,v,sq,sites,heap,size,journal+1,used);
                if (count==c.limit) { b.exit=5; break; }
            }
            batches[rounds++]=b;
        }
        __syncthreads();
    }
    if (lane==0) {
        journal[0]=used;
        uint total=end-cursor+size,next=0xffffffffu;
        if (total) next=seed_wins(seed,end,cursor,heap,size) ? seed[cursor].x : heap[0].x;
        *result=make_uint4(count,reason,next,total);
        *counts=make_uint2(cursor,size);
        *batch_count=rounds;
    }
    __syncthreads();
    if (local) for (uint i=lane;i<counts->y;i+=32) backup[i]=heap[i];
}
