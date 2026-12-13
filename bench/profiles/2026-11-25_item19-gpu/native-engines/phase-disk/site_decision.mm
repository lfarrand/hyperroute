// SPDX-License-Identifier: AGPL-3.0-or-later
#import <Metal/Metal.h>
#include "site_decision.hpp"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <stdexcept>
#include <string>

namespace site_decision {
thread_local Window* Window::current = nullptr;
Window::~Window() noexcept(false) {
    if (current == this) current=nullptr;
    if (slice && !std::uncaught_exceptions()) slice->finish();
}
namespace {
static_assert(sizeof(Params)==36 && sizeof(Span)==12 && sizeof(Reply)==16);
const char* source=R"(
#include <metal_stdlib>
using namespace metal;
struct Params { uint nx,ny,nl,bx,r,net,gen,mode,nspans; };
struct Span { int dy,lo,hi; };
kernel void solve(device uint* tiles [[buffer(0)]], device const uint* dir [[buffer(1)]],
                  device const Span* spans [[buffer(2)]], constant Params& p [[buffer(3)]],
                  device const uint* cells [[buffer(4)]], device uint4* replies [[buffer(5)]],
                  constant uint& count [[buffer(6)]]) {
    uint stride=4+(p.mode==3?p.nl:0), tile_words=1+64*stride;
    for(uint i=0;i<count;++i) {
        uint c=cells[i], x=c%p.nx,y=c/p.nx;
        uint tile=dir[(y/8)*p.bx+x/8], off=tile*tile_words+1+((y%8)*8+x%8)*stride;
        uint packed=tiles[off+2], occ=packed&65535u, branch=0;
        int value=(occ==65535u) ? -1 : int(occ);
        if(tiles[off+1]!=p.gen) {
            int owner=as_type<int>(tiles[off]);
            bool allowed=owner==-1 || owner==int(p.net);
            value=allowed?0:-1;
            branch=allowed?2:1;
            if(allowed && p.mode) {
                bool any=false;
                uint x0=uint(max(0,int(x)-int(p.r)))/8, y0=uint(max(0,int(y)-int(p.r)))/8;
                for(uint by=y0;by<=min(p.ny-1,y+p.r)/8 && !any;++by)
                    for(uint bx=x0;bx<=min(p.nx-1,x+p.r)/8;++bx)
                        if(tiles[dir[by*p.bx+bx]*tile_words]) {any=true;break;}
                if(any) {
                    branch=3;
                    for(uint j=0;j<p.nspans;++j) {
                        int yy=int(y)+spans[j].dy;
                        if(yy<0 || yy>=int(p.ny)) continue;
                        for(int xx=max(0,int(x)+spans[j].lo);xx<=min(int(p.nx)-1,int(x)+spans[j].hi);++xx) {
                            uint page=dir[(uint(yy)/8)*p.bx+uint(xx)/8];
                            uint k=page*tile_words+1+((uint(yy)%8)*8+uint(xx)%8)*stride;
                            uint v=tiles[k+3];
                            if(p.mode==1) value=max(value,int(v));
                            if(p.mode==2 && v) {value=1;break;}
                            if(p.mode==3 && v) for(uint l=0;l<p.nl;++l) value=max(value,int(tiles[k+4+l]));
                        }
                        if(p.mode==2 && value) break;
                    }
                }
            }
            packed=(packed&0xffff0000u)|(allowed?uint(min(value,65534)):65535u);
            tiles[off+1]=p.gen; tiles[off+2]=packed;
        }
        replies[i]=uint4(as_type<uint>(value),tiles[off+1],packed,branch);
    }
}
)";
struct Pipeline {
    id<MTLDevice> dev=MTLCreateSystemDefaultDevice();
    id<MTLCommandQueue> queue;
    id<MTLComputePipelineState> kernel;
    Pipeline() {
        NSError* e=nil;
        auto lib=[dev newLibraryWithSource:[NSString stringWithUTF8String:source] options:nil error:&e];
        if (!lib) throw std::runtime_error(e.localizedDescription.UTF8String);
        kernel=[dev newComputePipelineStateWithFunction:[lib newFunctionWithName:@"solve"] error:&e];
        queue=[dev newCommandQueue];
        if (!kernel || !queue) throw std::runtime_error("via decision pipeline unavailable");
        std::fprintf(stderr,"hr_site_device %s\n",dev.name.UTF8String);
    }
    id<MTLBuffer> buffer(std::size_t n) {
        auto b=[dev newBufferWithLength:n options:MTLResourceStorageModeShared];
        if (!b) throw std::bad_alloc();
        return b;
    }
};
Pipeline& pipeline(){static Pipeline p;return p;}
template<class T> void save(std::ofstream& out,const T* ptr,std::size_t n) {
    out.write(reinterpret_cast<const char*>(ptr),sizeof(T)*n);
}
}
struct Slice::Impl {
    unsigned ordinal,part;
    Params p;
    std::vector<Span> spans;
    std::vector<U> ids,init,cells,pops;
    std::vector<Reply> answers;
    id<MTLBuffer> tiles,dir,span_buffer,one,result;
    std::size_t tile_words;
    Impl(unsigned i,unsigned j,const Params& params,const std::vector<Span>& s):
        ordinal(i),part(j),p(params),spans(s),tile_words(1+64*(4+(p.mode==3?p.nl:0))) {
        auto& metal=pipeline();
        dir=metal.buffer(sizeof(U)*p.bx*((p.ny+7)/8));
        std::memset(dir.contents,0xff,dir.length);
        span_buffer=metal.buffer(spans.size()*sizeof(Span)); std::memcpy(span_buffer.contents,spans.data(),span_buffer.length);
        one=metal.buffer(sizeof(U)); result=metal.buffer(sizeof(Reply));
    }
    void dispatch(id<MTLBuffer> queries,id<MTLBuffer> results,U count) {
        auto& pipe=pipeline(); auto cmd=[pipe.queue commandBuffer]; auto enc=[cmd computeCommandEncoder];
        if (!enc) throw std::runtime_error("no via decision encoder");
        [enc setComputePipelineState:pipe.kernel];
        [enc setBuffer:tiles offset:0 atIndex:0]; [enc setBuffer:dir offset:0 atIndex:1];
        [enc setBuffer:span_buffer offset:0 atIndex:2]; [enc setBytes:&p length:sizeof(p) atIndex:3];
        [enc setBuffer:queries offset:0 atIndex:4]; [enc setBuffer:results offset:0 atIndex:5];
        [enc setBytes:&count length:sizeof(count) atIndex:6];
        [enc dispatchThreads:MTLSizeMake(1,1,1) threadsPerThreadgroup:MTLSizeMake(1,1,1)];
        [enc endEncoding]; [cmd commit]; [cmd waitUntilCompleted];
        if(cmd.status!=MTLCommandBufferStatusCompleted) throw std::runtime_error(cmd.error.localizedDescription.UTF8String);
    }
};
Slice::Slice(unsigned i,unsigned j,const Params& p,const std::vector<Span>& s):impl(std::make_unique<Impl>(i,j,p,s)) {}
Slice::~Slice()=default;
bool Slice::needs(U tile) const {return static_cast<U*>(impl->dir.contents)[tile]==UINT32_MAX;}
void Slice::add(U tile,const std::vector<U>& words) {
    auto& s=*impl;
    if (!needs(tile) || words.size()!=s.tile_words) throw std::logic_error("duplicate or malformed via tile");
    const auto used=s.init.size()*sizeof(U), size=words.size()*sizeof(U);
    if (!s.tiles || used+size>s.tiles.length) {
        auto larger=pipeline().buffer(std::max(used+size,2*s.tiles.length));
        if (used) std::memcpy(larger.contents,s.tiles.contents,used);
        s.tiles=larger;
    }
    static_cast<U*>(s.dir.contents)[tile]=static_cast<U>(s.ids.size());
    s.ids.push_back(tile); s.init.insert(s.init.end(),words.begin(),words.end());
    std::memcpy(static_cast<char*>(s.tiles.contents)+used,words.data(),size);
}
Reply Slice::query(U c,U pop) {
    @autoreleasepool {
        auto& s=*impl;
        *static_cast<U*>(s.one.contents)=c; s.dispatch(s.one,s.result,1);
        auto r=*static_cast<const Reply*>(s.result.contents);
        s.cells.push_back(c); s.pops.push_back(pop); s.answers.push_back(r);
        return r;
    }
}
void Slice::finish() {
    @autoreleasepool {
        auto& s=*impl;
        if(s.cells.empty()) return;
        const auto n=s.cells.size(), bytes=s.init.size()*sizeof(U);
        const auto* live=static_cast<const U*>(s.tiles.contents);
        const std::vector<U> final(live,live+s.init.size());
        std::memcpy(s.tiles.contents,s.init.data(),bytes);
        auto qs=pipeline().buffer(n*sizeof(U)), rs=pipeline().buffer(n*sizeof(Reply));
        std::memcpy(qs.contents,s.cells.data(),qs.length);
        s.dispatch(qs,rs,static_cast<U>(n));
        if(std::memcmp(rs.contents,s.answers.data(),rs.length) || std::memcmp(s.tiles.contents,final.data(),bytes))
            throw std::logic_error("ordered batch of via decisions differs from live calls");
        std::ofstream file("site-"+std::to_string(s.ordinal)+"-"+std::to_string(s.part)+".bin",std::ios::binary);
        file.exceptions(std::ios::badbit|std::ios::failbit);
        U sizes[]={s.ordinal,s.part,static_cast<U>(s.ids.size()),static_cast<U>(n)};
        save(file,sizes,4); save(file,&s.p,1); save(file,s.spans.data(),s.spans.size()); save(file,s.ids.data(),s.ids.size());
        save(file,s.init.data(),s.init.size()); save(file,s.cells.data(),n); save(file,s.pops.data(),n);
        save(file,s.answers.data(),n); save(file,final.data(),final.size()); file.close();
        std::fprintf(stderr,"hr_site_slice %u %u %zu %zu %zu %zu\n",s.ordinal,s.part,n,s.ids.size(),bytes,s.dir.length);
    }
}
}
