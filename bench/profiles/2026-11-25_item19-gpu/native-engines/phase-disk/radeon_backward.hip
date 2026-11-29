// SPDX-License-Identifier: AGPL-3.0-or-later
#include <hip/hip_runtime.h>
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>
#include "backward_patch.hpp"
#include "backward_regions.hpp"

namespace backward_patch {
using uint = unsigned;
using uchar = unsigned char;
using ushort = unsigned short;
#include "backward_kernels.hpp"

// A second binary heap holds indices into the resident queue. Only the ranked
// keys cross the link. Equal keys retain their multiplicity.
__device__ bool later(const uint2* keys, unsigned a, unsigned b) {
    if (earlier(keys[b],keys[a])) return true;
    return !earlier(keys[a],keys[b]) && a>b;
}
__global__ void rank_keys(const uint2* heap, const unsigned* size, unsigned count, Key* out) {
    unsigned frontier[258], n=1;
    frontier[0]=0;
    for (unsigned rank=0;rank<count;++rank) {
        unsigned index=frontier[0];
        out[rank]={heap[index].x,heap[index].y};
        if (rank+1==count) break;
        unsigned last=frontier[--n], parent=0;
        while (2*parent+1<n) {
            unsigned child=2*parent+1;
            if (child+1<n && later(heap,frontier[child],frontier[child+1])) ++child;
            if (!later(heap,last,frontier[child])) break;
            frontier[parent]=frontier[child]; parent=child;
        }
        frontier[parent]=last;
        for (unsigned child=2*index+1;child<2*index+3 && child<*size;++child) {
            unsigned at=n++;
            while (at && later(heap,frontier[(at-1)/2],child)) {
                frontier[at]=frontier[(at-1)/2]; at=(at-1)/2;
            }
            frontier[at]=child;
        }
    }
}

void check(hipError_t err) {
    if (err!=hipSuccess) throw std::runtime_error(std::string("backward HIP: ")+hipGetErrorString(err));
}
template<class T> struct Buffer {
    T* ptr=nullptr;
    size_t capacity=0;
    void reserve(size_t n) {
        if (n<=capacity) return;
        T* next=nullptr;
        check(hipMalloc(&next,n*sizeof(T)));
        if (ptr) check(hipFree(ptr));
        ptr=next; capacity=n;
    }
    void put(const T* from,size_t n) { reserve(n); check(hipMemcpy(ptr,from,n*sizeof(T),hipMemcpyHostToDevice)); }
    void get(T* to,size_t n) const {
        if (n>capacity) throw std::runtime_error("oversized backward handback");
        if (n) check(hipMemcpy(to,ptr,n*sizeof(T),hipMemcpyDeviceToHost));
    }
    ~Buffer() { if(ptr) (void)hipFree(ptr); }
};
struct State {
    Buffer<uint2> heap;
    Buffer<U> size,wire,journal;
    Buffer<Key> ranked;
    Buffer<uint4> status;
    Buffer<Vertex> vertex;
    Buffer<Square> square;
    Buffer<Cell> cell;
    Buffer<Site> site;
    Buffer<ushort> occupancy;
    Buffer<uchar> vvalid,svalid;
    Buffer<Span> spans;
    Buffer<Pop> pops;
    hipEvent_t events[3]{};
    std::array<RegionPlane,5> planes;
    unsigned build=0, pending=0;
};
static State* state=nullptr;
static void write_file(const char* name,const void* data,size_t bytes) {
    auto file=std::fopen(name,"wbx");
    if (!file || std::fwrite(data,1,bytes,file)!=bytes || std::fclose(file)) throw std::runtime_error(name);
}
static void heap_file(unsigned build,const char* side,const std::vector<Key>& keys) {
    char name[70]; std::snprintf(name,sizeof(name),"global-%u-%s.bin",build,side);
    write_file(name,keys.data(),keys.size()*sizeof(Key));
}
U begin_queue(U build,const std::vector<Key>& keys,U extra) {
    auto begin=Clock::now();
    if (state || keys.empty() || keys.size()>UINT32_MAX-extra) throw std::logic_error("invalid queue initialization");
    hipDeviceProp_t prop{};
    int active;
    check(hipGetDevice(&active));
    check(hipGetDeviceProperties(&prop,active));
    std::fprintf(stderr,"hr_backward_hip %s %s\n",prop.name,prop.gcnArchName);
    if (std::string(prop.name)!="AMD Radeon RX 9070 XT" || std::string(prop.gcnArchName).find("gfx1201")!=0)
        throw std::runtime_error("unexpected active Radeon device");
    state=new State;
    auto& s=*state;
    s.build=build; s.pending=U(keys.size());
    s.heap.reserve(keys.size()+extra);
    static_assert(sizeof(Key)==sizeof(uint2));
    check(hipMemcpy(s.heap.ptr,keys.data(),keys.size()*sizeof(Key),hipMemcpyHostToDevice));
    s.size.put(&s.pending,1); s.ranked.reserve(257);
    for(auto& event:s.events) check(hipEventCreate(&event));
    std::fprintf(stderr,"hr_global_init %u %u %zu %lld\n",build,s.pending,s.heap.capacity,(long long)nanos(begin,Clock::now()));
    heap_file(build,"initial",keys);
    return keys[0].id;
}
std::vector<Key> pending_prefix(unsigned count,unsigned& fetched) {
    auto& s=*state;
    count=std::min(count,s.pending);
    if (!count || count>257) throw std::runtime_error("invalid rank count");
    std::vector<Key> result(count);
    rank_keys<<<1,1>>>(s.heap.ptr,s.size.ptr,count,s.ranked.ptr); check(hipGetLastError());
    s.ranked.get(result.data(),count);
    fetched=count; // Number of ranked keys read back by the host.
    return result;
}
void check_queue(U build,const std::vector<Key>& expected) {
    auto begin=Clock::now();
    auto& s=*state;
    U n; s.size.get(&n,1);
    if (build!=s.build || n!=expected.size() || n!=s.pending || n>s.heap.capacity) throw std::runtime_error("heap size differs");
    std::vector<Key> keys(n);
    check(hipMemcpy(keys.data(),s.heap.ptr,8*n,hipMemcpyDeviceToHost));
    auto less=[](Key a,Key b){return a.key<b.key || (a.key==b.key && a.id<b.id);};
    if (!std::is_heap(keys.begin(),keys.end(),[&](Key a,Key b){return less(b,a);})) throw std::runtime_error("heap order differs");
    std::sort(keys.begin(),keys.end(),less);
    if(std::memcmp(keys.data(),expected.data(),8*n)) throw std::runtime_error("final key multiset differs");
    heap_file(build,"final",keys);
    for(auto& event:s.events) check(hipEventDestroy(event));
    delete state; state=nullptr;
    std::fprintf(stderr,"hr_global_final %u %u %lld\n",build,n,(long long)nanos(begin,Clock::now()));
}
void Patch::execute(unsigned build,int) {
    auto begin=Clock::now(); auto& s=*state;
    const int W=cfg.grid_w,H=cfg.grid_height,L=cfg.layers,x=cfg.x,y=cfg.y,w=cfg.w,h=cfg.h;
    const size_t plane=size_t(W)*H;
    if (!s.vertex.ptr) {
        s.vertex.reserve(plane*L); s.square.reserve(plane*L); s.cell.reserve(16*plane*L);
        s.site.reserve(16*plane); s.occupancy.reserve(16*plane);
        s.vvalid.reserve(plane); s.svalid.reserve(plane);
        check(hipMemset(s.vvalid.ptr,0,plane)); check(hipMemset(s.svalid.ptr,0,plane));
        s.planes[0].allocate(W,H,L); s.planes[1].allocate(W,H,L);
        s.planes[2].allocate(4*W,4*H,L); s.planes[3].allocate(4*W,4*H,1); s.planes[4].allocate(4*W,4*H,1);
        s.pops.reserve(256); s.status.reserve(1);
        s.journal.reserve(1+256*(1+3*(12+4*(L-1))+4*(4+2*16)));
    }
    auto ready=Clock::now();
    PackedRows rows;
    auto pack=[&](const Patch& p) {
        const auto& c=p.cfg;
        s.planes[0].pack(rows,0,c.x,c.y,c.w+1,c.h+1,p.vertices);
        s.planes[1].pack(rows,1,c.x,c.y,c.w,c.h,p.squares);
        s.planes[2].pack(rows,2,4*c.x,4*c.y,4*c.w,4*c.h,p.cells);
        s.planes[3].pack(rows,3,4*c.x,4*c.y,4*c.w,4*c.h,p.sites);
        s.planes[4].pack(rows,4,c.ox,c.oy,c.ow,c.oh,p.occupancy);
    };
    pack(*this); for (const auto& p:extra) pack(p);
    auto wire=rows.packet(); auto packed=Clock::now();
    s.wire.put(wire.data(),wire.size()); s.spans.put(spans.data(),spans.size());
    int2 shape=make_int2(fine_shape[0],fine_shape[1]);
    auto uploaded=Clock::now();
    check(hipEventRecord(s.events[0]));
    if (wire[0]) load_rows<<<wire[0],64>>>(s.wire.ptr,(uint*)s.vertex.ptr,(uint*)s.square.ptr,
        (uint*)s.cell.ptr,(uint*)s.site.ptr,s.occupancy.ptr,s.vvalid.ptr,s.svalid.ptr,cfg);
    check(hipGetLastError()); check(hipEventRecord(s.events[1]));
    walk<<<1,1>>>(cfg,s.vertex.ptr,s.square.ptr,s.cell.ptr,s.site.ptr,s.occupancy.ptr,s.spans.ptr,
                  s.pops.ptr,s.status.ptr,s.heap.ptr,s.size.ptr,s.journal.ptr,s.vvalid.ptr,s.svalid.ptr,shape);
    check(hipGetLastError()); check(hipEventRecord(s.events[2])); check(hipEventSynchronize(s.events[2]));
    auto done=Clock::now();
    float unpack_ms=0,walk_ms=0; check(hipEventElapsedTime(&unpack_ms,s.events[0],s.events[1]));
    check(hipEventElapsedTime(&walk_ms,s.events[1],s.events[2]));
    uint4 status; s.status.get(&status,1);
    if (status.x>cfg.limit || status.y>3 || status.w>s.heap.capacity) throw std::runtime_error("invalid backward status");
    reason=status.y; next=status.z; s.pending=status.w;
    pops.resize(status.x); s.pops.get(pops.data(),pops.size());
    U used; s.journal.get(&used,1);
    if (used>=s.journal.capacity) throw std::runtime_error("invalid mutation count");
    std::vector<U> changes(used);
    if (used) check(hipMemcpy(changes.data(),s.journal.ptr+1,used*4,hipMemcpyDeviceToHost));
#include "backward_apply.hpp"
    auto applied=Clock::now();
    setup_ns=nanos(begin,ready); upload_ns=nanos(ready,uploaded);
    command_ns=nanos(uploaded,done); read_ns=nanos(done,applied);
    input=wire.size()*4+spans.size()*sizeof(Span); // Config and shape are HIP kernel arguments.
    output=sizeof(status)+4+pops.size()*sizeof(Pop)+4*used;
    char name[96]; std::snprintf(name,sizeof(name),"packed-%u-part-%u.bin",build,sequence);
    write_file(name,wire.data(),wire.size()*4);
    std::snprintf(name,sizeof(name),"answer-%u-part-%u.bin",build,sequence);
    auto file=std::fopen(name,"wbx");
    if (!file || std::fwrite(&status,sizeof(status),1,file)!=1 || std::fwrite(&used,4,1,file)!=1 ||
        std::fwrite(pops.data(),sizeof(Pop),pops.size(),file)!=pops.size() ||
        std::fwrite(changes.data(),4,used,file)!=used || std::fclose(file)) throw std::runtime_error(name);
    std::fprintf(stderr,"hr_radeon_walk %u %u %lld %lld %.6f %.6f\n",build,sequence,
                 (long long)nanos(ready,packed),(long long)nanos(packed,uploaded),unpack_ms,walk_ms);
}
}
