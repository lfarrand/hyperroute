// SPDX-License-Identifier: AGPL-3.0-or-later
// Model first-demand input tiles in exact callback order, resetting at the original build boundary.
#include <cstdint>
#include <fstream>
#include <iostream>
#include <limits>
#include <list>
#include <stdexcept>
#include <unordered_map>
#include <vector>

using Word=std::uint32_t;
struct Price { Word pop, via, layer, x, y, bits; };
static_assert(sizeof(Price)==24);

struct Counts {
    unsigned long long loads=0, reloads=0, fault_corners=0, peak=0, keys=0;
};

Counts simulate(const std::vector<Price>& prices, unsigned side, unsigned capacity, bool all_layers) {
    std::list<unsigned> lru;
    std::unordered_map<unsigned,std::list<unsigned>::iterator> cached;
    std::vector<bool> seen(4*862*296);
    Counts c;
    Word last_fault=0;
    for (const auto& p : prices) {
        if (p.pop==0 || p.layer>=4 || p.x>=862 || p.y>=296 || p.via>1)
            throw std::runtime_error("invalid price address");
        unsigned layer=all_layers ? 0 : p.layer;
        unsigned tile=(layer*296+p.y/side)*862+p.x/side;
        auto entry=cached.find(tile);
        if (entry!=cached.end()) {
            lru.splice(lru.begin(),lru,entry->second);
            continue;
        }
        ++c.loads;
        if (seen[tile]) ++c.reloads;
        else { seen[tile]=true; ++c.keys; }
        if (last_fault!=p.pop) { last_fault=p.pop; ++c.fault_corners; }
        if (cached.size()==capacity) {
            cached.erase(lru.back());
            lru.pop_back();
        }
        lru.push_front(tile);
        cached.emplace(tile,lru.begin());
        if (c.peak<cached.size()) c.peak=cached.size();
    }
    return c;
}

int main(int argc,char** argv) try {
    for (int a=1; a<argc; ++a) {
        std::ifstream f(argv[a],std::ios::binary|std::ios::ate);
        if (!f || f.tellg()<=0 || static_cast<std::size_t>(f.tellg())%sizeof(Price))
            throw std::runtime_error("incomplete input");
        std::vector<Price> prices(static_cast<std::size_t>(f.tellg())/sizeof(Price));
        f.seekg(0); f.read(reinterpret_cast<char*>(prices.data()),prices.size()*sizeof(Price));
        if (!f) throw std::runtime_error("price trace read failed");
        for (unsigned side : {1,2,4,8,16}) {
            for (bool all_layers : {false,true}) {
                // Equal maximum numbers of fine layer-cells per finite-cache comparison.
                for (unsigned cells : {16384u,262144u,0u}) {
                    unsigned cells_per_tile=16*side*side*(all_layers ? 4 : 1);
                    unsigned capacity=cells ? cells/cells_per_tile : std::numeric_limits<unsigned>::max();
                    auto c=simulate(prices,side,capacity,all_layers);
                    std::cout<<argv[a]<<','<<side<<','<<all_layers<<','<<cells<<','<<c.keys<<','<<c.loads
                             <<','<<c.reloads<<','<<c.fault_corners<<','<<c.peak<<','<<c.loads*cells_per_tile<<'\n';
                }
            }
        }
    }
} catch (const std::exception& error) { std::cerr<<error.what()<<'\n'; return 1; }
