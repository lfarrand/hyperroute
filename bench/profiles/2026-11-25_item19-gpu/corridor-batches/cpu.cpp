// SPDX-License-Identifier: AGPL-3.0-or-later
// Replay real make_corridor requests with the production open list and generation-tagged scratch.
#include "astar_heap.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>
using namespace kr::detail;
struct Job {
    uint32_t batch, net, x0,y0,x1,y1, via, via_bits, expansions,trace,peak;
    std::vector<uint32_t> seeds,goals,path;
};
int main(int argc,char** argv) {
    if(argc!=2) return 1;
    std::ifstream in(argv[1],std::ios::binary);
    auto read=[&]() { uint32_t n; if(!in.read(reinterpret_cast<char*>(&n),4)) throw std::runtime_error("short file"); return n; };
    auto vec=[&](size_t n) { std::vector<uint32_t> out(n); for(auto& v:out) v=read(); return out; };
    if(read()!=0x434f5231) return 1;
    const int w=read(),h=read(),layers=read(),plane=w*h, n=plane*layers;
    read(); auto free=vec(n), lut=vec(plane);
    std::vector<Job> jobs;
    while(in.peek()!=EOF) {
        Job j{};
        j.batch=read();j.net=read();j.x0=read();j.y0=read();j.x1=read();j.y1=read();j.via=read();j.via_bits=read();
        j.expansions=read();j.trace=read();j.peak=read();j.seeds=vec(read());j.goals=vec(read());j.path=vec(read());
        jobs.push_back(std::move(j));
    }
    RadixHeap open;
    std::vector<uint32_t> seen(n),goal(n);
    std::vector<float> dist(n);
    std::vector<int> parent(n);
    constexpr int dx[]{1,1,0,-1,-1,-1,0,1},dy[]{0,1,1,1,0,-1,-1,-1};
    uint32_t gen=0;
    std::cout<<"ready"<<std::endl;
    for(std::string command; std::getline(std::cin,command);) {
        double total_ms=0;
        for(const auto& j:jobs) {
            auto start=std::chrono::steady_clock::now();
            ++gen;
            int x0=w,y0=h,x1=-1,y1=-1;
            for(auto c:j.goals) {
                goal[c]=gen;int x=c%w,y=c/w%h;
                x0=std::min(x,x0);y0=std::min(y,y0);x1=std::max(x,x1);y1=std::max(y,y1);
            }
            auto heuristic=[&](int x,int y) {
                int gx=std::max({0,x0-x,x-x1}),gy=std::max({0,y0-y,y-y1});
                return std::bit_cast<float>(lut[gy*w+gx]);
            };
            open.clear();
            for(auto c:j.seeds) {
                if(seen[c]==gen) continue;
                seen[c]=gen;dist[c]=0;parent[c]=-1;open.push(heap_key(heuristic(c%w,c/w%h),c));
            }
            int found=-1; uint32_t trace=2166136261u, expanded=0;
            while(!open.empty()) {
                auto top=open.pop();int c=heap_node(top),x=c%w,y=c/w%h,l=c/plane;
                auto g=dist[c];if(heap_f(top)>g+heuristic(x,y)+1e-4f) continue;
                ++expanded;trace=(trace^uint32_t(c))*16777619u;
                if(goal[c]==gen) { found=c;break; }
                auto relax=[&](int u,int xx,int yy,float ng) {
                    if(!free[u] && goal[u]!=gen) return;
                    if(seen[u]==gen && ng>=dist[u]) return;
                    seen[u]=gen;dist[u]=ng;parent[u]=c;open.push(heap_key(ng+heuristic(xx,yy),u));
                };
                for(int d=0;d<8;++d) {
                    int xx=x+dx[d],yy=y+dy[d];
                    if(xx<int(j.x0)||yy<int(j.y0)||xx>int(j.x1)||yy>int(j.y1))continue;
                    relax((l*h+yy)*w+xx,xx,yy,g+(d%2?1.4142135623730951f:1.f));
                }
                if(j.via && free[c]) for(int k=0;k<layers;++k) if(k!=l)
                    relax(k*plane+c%plane,x,y,g+std::bit_cast<float>(j.via_bits));
            }
            std::vector<uint32_t> path;
            for(int c=found;c>=0;c=parent[c]) path.push_back(c);
            total_ms+=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
            if(path!=j.path || expanded!=j.expansions || trace!=j.trace) throw std::runtime_error("capture mismatch");
        }
        std::cout<<total_ms<<std::endl;
    }
}
