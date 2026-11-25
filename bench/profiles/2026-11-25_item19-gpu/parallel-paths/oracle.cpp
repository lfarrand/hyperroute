// SPDX-License-Identifier: AGPL-3.0-or-later
// Independent directional Dijkstra on the raw capture. No GPU tables or heuristic.
#include "../forward-batches/window.hpp"
#include <algorithm>
#include <functional>
#include <iostream>
#include <limits>
#include <queue>

uint32_t minimum(const Job& j) {
    const int plane=j.w*j.h;
    const int words=j.weighted ? 4 : 2;
    const int offset[]={1,j.w+1,j.w,j.w-1,-1,-j.w-1,-j.w,-j.w+1};
    const float infinity=std::numeric_limits<float>::infinity();
    std::vector<float> dist(static_cast<size_t>(plane)*j.layers*10,infinity);
    using Entry=std::pair<float,int>;
    std::priority_queue<Entry,std::vector<Entry>,std::greater<>> heap;
    auto put=[&](int state,float cost) {
        if(cost<dist[state]) {dist[state]=cost;heap.emplace(cost,state);}
    };
    for(size_t i=0;i<j.seeds.size();i+=j.weighted ? 2 : 1)
        put(10*j.seeds[i]+9,j.weighted ? std::bit_cast<float>(j.seeds[i+1]) : 0.0f);
    while(!heap.empty()) {
        auto [g,state]=heap.top();heap.pop();
        if(g!=dist[state]) continue;
        int node=state/10,old=state%10,layer=node/plane;
        uint32_t flags=j.graph[words*node];
        if(flags&256u) return std::bit_cast<uint32_t>(g);
        for(int d=0;d<8;++d) {
            if(!(flags&(1u<<d))) continue;
            int dest=node+offset[d];
            float price=j.weighted ? std::bit_cast<float>(j.graph[words*dest+2]) : 1.0f;
            float step=std::bit_cast<float>(j.step[8*layer+d]);
            float bend=std::bit_cast<float>(j.bend[8*std::min(old,8)+d]);
            put(10*dest+d,g+(step*price+bend));
        }
        if(old!=8 && (flags&1024u)) {
            for(int l=0;l<j.layers;++l) {
                int dest=l*plane+node%plane;
                if(l==layer || !(j.graph[words*dest]&512u)) continue;
                float price=j.weighted ? std::bit_cast<float>(j.graph[words*dest+3]) : 1.0f;
                put(10*dest+8,g+j.via*price);
            }
        }
    }
    return std::bit_cast<uint32_t>(infinity);
}
int main(int argc,char** argv) {
    for(int i=1;i<argc;++i) std::cout<<minimum(load(argv[i]))<<"\n";
}
