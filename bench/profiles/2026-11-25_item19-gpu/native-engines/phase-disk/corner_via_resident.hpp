// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include "corner_via_square.hpp"
#include <algorithm>
#include <unordered_map>
namespace hr_via_square {
struct Inputs { U cell,blocked,track,term,layer_occ,history,owner; };
struct Span { int dy,lo,hi; };
struct Memo { U seen,occ; bool operator==(const Memo&) const = default; };
struct Tile { U id; std::uint16_t values[64]{}; };
struct Seed { U cell; Memo memo; };
struct Map { std::uint16_t* occupancy; Memo* sites; };
static_assert(sizeof(Inputs)==28 && sizeof(Tile)==132 && sizeof(Seed)==12 && sizeof(Memo)==8);
Map shared_map(U nx,U ny);
Answer resident_price(const Params&,const std::array<Inputs,16>&,const std::vector<Span>&,U nx,U ny);
struct Resident {
    U build=0;
    Map map{};
    std::vector<U> loaded;
    std::unordered_map<U,Memo> mirror;
    std::vector<Tile> tiles;
    std::vector<Seed> seeds;
    std::vector<Span> spans;
    bool begin(U next,U nx,U ny) {
        bool first=!map.sites;
        if (first) {
            map=shared_map(nx,ny);
            loaded.resize(((nx+7)/8)*((ny+7)/8));
        }
        tiles.clear(); seeds.clear();
        if (build!=next) { mirror.clear(); spans.clear(); build=next; }
        return first;
    }
    void seed(U cell,Memo memo) {
        auto found=mirror.find(cell);
        if (found!=mirror.end() && found->second==memo) return;
        seeds.push_back({cell,memo}); map.sites[cell]=memo; mirror[cell]=memo;
    }
    template<class Gather> void load(U id,Gather gather) {
        if (loaded.at(id)==build) return;
        Tile tile{id}; gather(tile.values);
        std::copy_n(tile.values,64,map.occupancy+std::size_t(id)*64);
        tiles.push_back(tile); loaded[id]=build;
    }
};
inline void resident_log(const std::array<U,12>& h,const Params& p,const std::array<Inputs,16>& cells,
                         const Resident& cache,const Answer& a,const std::array<std::uint64_t,4>& clocks) {
    static auto* f=std::fopen("resident-via.bin","wbx");
    auto put=[&](const void* ptr,std::size_t n) {
        if (!f || (n && std::fwrite(ptr,1,n,f)!=n)) throw std::runtime_error("resident via journal failure");
    };
    put(h.data(),sizeof(h));put(&p,sizeof(p));put(cells.data(),sizeof(cells));
    put(cache.spans.data(),cache.spans.size()*sizeof(Span));
    put(cache.tiles.data(),cache.tiles.size()*sizeof(Tile));put(cache.seeds.data(),cache.seeds.size()*sizeof(Seed));
    put(&a,sizeof(a));put(clocks.data(),sizeof(clocks));
}
}
