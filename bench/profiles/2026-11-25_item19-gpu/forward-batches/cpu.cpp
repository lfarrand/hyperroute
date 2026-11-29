// SPDX-License-Identifier: AGPL-3.0-or-later
#include "astar_heap.hpp"
#include "window.hpp"
#ifdef HR_INDEXED_QUEUE
#include "../native-engines/queue-replay/indexed.hpp"
#endif
#include <algorithm>
#include <array>
#include <chrono>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>
using namespace kr::detail;
#ifdef HR_RECORD_QUEUE
#include "../native-engines/queue-replay/record.hpp"
#endif
struct Node {
    float g=0;
    int parent=-1;
    uint32_t gen=0;
    uint8_t dir=9,since=255;
    bool expanded=false;
};
int main(int argc,char** argv) {
    std::vector<Job> jobs;size_t max_nodes=0;
    int first_input = 1;
#ifdef HR_RECORD_QUEUE
    if (argc < 3) throw std::runtime_error("expected trace output and window inputs");
    RecordingHeap heap(argv[first_input++]);
#elif defined(HR_INDEXED_QUEUE)
    if (argc < 3) throw std::runtime_error("expected output trace and window inputs");
    std::ofstream trace_output(argv[first_input++]);
    trace_output.exceptions(std::ios::badbit | std::ios::failbit);
    IndexedFrontier heap(trace_output);
#else
    RadixHeap heap;
#endif
    for(int k=first_input;k<argc;++k){jobs.push_back(load(argv[k]));max_nodes=std::max(max_nodes,jobs.back().graph.size()/(jobs.back().weighted?4:2));}
    std::vector<Node> nodes(max_nodes);
    constexpr int dx[]={1,1,0,-1,-1,-1,0,1},dy[]={0,1,1,1,0,-1,-1,-1};
    uint32_t gen=0;
    std::cout<<"ready"<<std::endl;
    for(std::string command;std::getline(std::cin,command);) {
        double ms=0;
        for(const Job& j:jobs) {
            auto start=std::chrono::steady_clock::now();
            ++gen;
#ifdef HR_INDEXED_QUEUE
            heap.begin(j.w, j.h, j.layers);
#else
            heap.clear();
#endif
            const int plane=j.w*j.h, stride=j.weighted?4:2;
            auto h=[&](int n){return std::bit_cast<float>(j.graph[stride*n+1]);};
            for(size_t k=0;k<j.seeds.size();k+=j.weighted?2:1){
                int n=j.seeds[k];float g=j.weighted?std::bit_cast<float>(j.seeds[k+1]):0;
                nodes[n]={g,-1,gen,9,255,false};heap.push(heap_key(h(n),n));
            }
            bool valid=true,touched=false;
            uint32_t taken=0,trace=2166136261u;int found=-1;
            while(!heap.empty()){
                auto key=heap.pop();int c=heap_node(key);auto& rec=nodes[c];
                if(rec.expanded)continue;
                ++taken;trace=((trace^uint32_t(c))*16777619u^std::bit_cast<uint32_t>(heap_f(key)))*16777619u;
                int layer=c/plane,x=c%j.w,y=c/j.w%j.h;
                touched|=x==0||y==0||x+1==j.w||y+1==j.h;
                uint32_t flags=j.graph[stride*c];if(flags&256u){found=c;break;}
                rec.expanded=true;
                auto update=[&](int dest,float g,int dir,int since){
                    auto& to=nodes[dest];
                    if(to.gen==gen && to.g<=g)return;
                    if(to.gen==gen && to.expanded){if(since<to.since)valid=false;}
                    else to.since=static_cast<uint8_t>(since);
                    to.gen=gen;to.g=g;to.parent=c;to.dir=static_cast<uint8_t>(dir);to.expanded=false;
                    heap.push(heap_key(g+h(dest),dest));
                };
                for(int d=0;d<8;d++)if(flags&(1u<<d)){
                    float step=std::bit_cast<float>(j.step[layer*8+d]),bend=std::bit_cast<float>(j.bend[std::min<int>(8,rec.dir)*8+d]);
                    int dest=c+dy[d]*j.w+dx[d];
                    float cost=j.weighted?std::bit_cast<float>(j.graph[stride*dest+2]):1;
                    update(dest,rec.g+(step*cost+bend),d,std::min<int>(255,rec.since+1));
                }
                if(rec.dir!=8 && (flags&1024u)){
                    bool near=false;
                    if(!valid || rec.since<j.steps)for(int n=c,k=0;n>=0 && k<j.steps;n=nodes[n].parent,++k){
                        int vx=n%j.w-x,vy=n/j.w%j.h-y;
                        if(nodes[n].dir==8 && vx*vx+vy*vy<=j.near){near=true;break;}
                    }
                    if(!near)for(int l=0;l<j.layers;++l){
                        int dest=l*plane+c%plane;
                        if(l!=layer && (j.graph[stride*dest]&512u)){
                            float cost=j.weighted?std::bit_cast<float>(j.graph[stride*dest+3]):1;
                            update(dest,rec.g+j.via*cost,8,0);
                        }
                    }
                }
            }
            std::vector<uint32_t> path;
            for(int c=found;c>=0;c=nodes[c].parent)path.push_back(c);
            std::reverse(path.begin(),path.end());
            ms+=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
            if(touched!=j.edge || taken!=j.expected || trace!=j.trace || path!=j.path)throw std::runtime_error("CPU mismatch");
#ifdef HR_RECORD_QUEUE
            heap.write_window();
#elif defined(HR_INDEXED_QUEUE)
            heap.finish();
#endif
        }
        std::cout<<ms<<std::endl;
    }
}
