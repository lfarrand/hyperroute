// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include "astar_heap.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cstdlib>
#include <fstream>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>

namespace kr::lookahead {
#ifdef KR_LOOKAHEAD_WIDE
constexpr std::array widths{64,256,512,1024};
constexpr std::array end_lags{64,256,512,1024};
#else
constexpr std::array widths{8,32,64,128};
constexpr std::array end_lags{8,16,32,64};
#endif
struct Label {
    uint64_t key;
    uint32_t g;
    int parent, rank;
    uint8_t dir, since;
};
struct Counts {
    uint64_t samples{}, spatial_cells{};
    std::array<uint64_t,4> issued{}, observed{}, spatial_hits{};
    std::array<std::array<uint64_t,4>,4> node_hits{}, label_hits{};
};
inline std::array<Counts,3> totals{};
inline uint64_t expansions = 0;
template<class Node>
Label label(uint64_t key,const Node& node,int rank) {
    return {key,std::bit_cast<uint32_t>(node.g),node.parent,rank,node.dir,node.since_via};
}
struct Window {
    std::unordered_map<int,Label> candidates;
    std::unordered_set<int> spatial;
    unsigned age = end_lags.back();
    Counts* result{};

    template<class Nodes>
    void observe(const detail::RadixHeap& heap, const Nodes& nodes, uint64_t top,
                 int phase, uint8_t expanded_flag, int nx, int ny) {
        // Only accepted pops enter, before the current node relaxes any neighbour.
        ++expansions;
        if (expansions%8191==1) {
            result=&totals[phase];
            ++result->samples;
            candidates.clear();
            spatial.clear();
            const int current=detail::heap_node(top);
            const int stride=nx*ny;
            auto add_neighbours=[&](int node) {
                const int loc=node%stride, y=loc/nx, x=loc%nx;
                for(int yy=std::max(0,y-1); yy<=std::min(ny-1,y+1); ++yy)
                    for(int xx=std::max(0,x-1); xx<=std::min(nx-1,x+1); ++xx)
                        spatial.insert(node-loc+yy*nx+xx);
            };
            add_neighbours(current);
            auto copy=heap;
            while(!copy.empty() && candidates.size()<size_t(widths.back())) {
                auto key=copy.pop();
                const int id=detail::heap_node(key);
                if(id==current || (nodes[id].flags&expanded_flag)) continue;
                const int rank=static_cast<int>(candidates.size())+1;
                if(candidates.emplace(id,label(key,nodes[id],rank)).second && rank<=8)
                    add_neighbours(id);
            }
            for(size_t w=0;w<widths.size();++w)
                result->issued[w]+=std::min(candidates.size(),static_cast<size_t>(widths[w]));
            result->spatial_cells+=spatial.size();
            age=0;
            return;
        }
        if(age==end_lags.back()) return;
        ++age;
        const size_t lag=static_cast<size_t>(std::lower_bound(end_lags.begin(),end_lags.end(),int(age))-end_lags.begin());
        ++result->observed[lag];
        const int id=detail::heap_node(top);
        result->spatial_hits[lag]+=spatial.contains(id);
        auto it=candidates.find(id);
        if(it==candidates.end()) return;
        const Label& saved=it->second;
        const Label now=label(top,nodes[id],saved.rank);
        const bool match=saved.key==top && saved.g==now.g && saved.parent==now.parent &&
                         saved.dir==now.dir && saved.since==now.since;
        for(size_t w=0;w<widths.size();++w) {
            if(saved.rank>widths[w]) continue;
            ++result->node_hits[lag][w];
            result->label_hits[lag][w]+=match;
        }
    }
};
inline void write(const char* dest) {
    std::ofstream out(dest);
    out<<"phase,expansions_all,samples,lag_begin,lag_end,width,issued,observed,node_hits,label_hits,spatial_cells,spatial_hits\n";
    const char* phases[]={"ordinary","penalised","hard"};
    for(size_t p=0;p<totals.size();++p) {
        const auto& c=totals[p];
        for(size_t l=0;l<end_lags.size();++l)
            for(size_t w=0;w<widths.size();++w)
                out<<phases[p]<<','<<expansions<<','<<c.samples<<','<<(l==0?1:end_lags[l-1]+1)<<','
                   <<end_lags[l]<<','<<widths[w]<<','<<c.issued[w]<<','<<c.observed[l]<<','
                   <<c.node_hits[l][w]<<','<<c.label_hits[l][w]<<','<<c.spatial_cells<<','<<c.spatial_hits[l]<<'\n';
    }
    out.close();
    if(!out) throw std::runtime_error("could not save heap lookahead sample");
}
} // namespace kr::lookahead
