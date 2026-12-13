// SPDX-License-Identifier: AGPL-3.0-or-later
#include "seed_goal_handback.hpp"
#include <forward_changed_tiles.hpp>
#include <fstream>
#include <iostream>
using patch_live::Words;

static Words read(const char* name) {
    std::ifstream stream;
    stream.exceptions(std::ios::badbit | std::ios::failbit);
    stream.open(name,std::ios::binary | std::ios::ate);
    std::streamoff size=stream.tellg();
    if (size<0 || size%4) throw std::runtime_error("invalid fixture");
    Words words(size/4);
    stream.seekg(0);
    stream.read(reinterpret_cast<char*>(words.data()),size);
    return words;
}
static void check(bool ok,const char* what) {
    if (!ok) throw std::runtime_error(what);
}
// Three sources tie on priority. The duplicate at the front is stale after
// its first pop. The goal has to wait for the remaining lower-index source.
static void queue_cases() {
    seed_host_handback::Position entry{};
    seed_coupled_policy::Queue seeds;
    const uint64_t priority = uint64_t(7) << 32;
    seeds.keys = {priority+1, priority+1, priority+2, priority+3};
    patch_live::Batch batch;
    batch.stop = 5;
    batch.goal_key = priority+3;
    batch.path = {3};
    for (unsigned node : {1u, 2u}) {
        patch_live::Pop pop{};
        pop.words[0] = node;
        pop.words[1] = 7;
        batch.pops.push_back(pop);
    }
    auto accepts = [&](uint64_t top, unsigned goal) {
        return seed_goal_handback::accepts(batch, batch.pops.size(), entry, entry, top, seeds, true,
            [](unsigned n) { return n >= 1 && n <= 3; }, [goal](unsigned n) { return n == goal; });
    };
    check(accepts(priority+1, 3), "duplicate stale key or tied priority");
    check(!accepts(priority+2, 3), "different live queue top");
    check(!accepts(priority+1, 2), "earlier live goal");
    check(!accepts(priority+1, 4), "unmarked goal");
    std::swap(batch.pops[0], batch.pops[1]);
    check(!accepts(priority+1, 3), "reordered equal-priority pops");
    std::swap(batch.pops[0], batch.pops[1]);
    seeds.floor = batch.goal_key;
    check(!accepts(priority+1, 3), "goal ties excluded key");
    seeds.floor.reset();
    seeds.keys.pop_back();
    check(!accepts(priority+1, 3), "queue exhausted before goal");
    seeds.keys.push_back(priority+4);
    check(!accepts(priority+1, 3), "non-source in cold queue");
    seeds.keys.clear();
    check(!accepts(priority+1, 3), "empty seed set");
    seeds.keys = {priority+3};
    batch.pops.clear();
    seeds.floor = priority+4;
    check(accepts(priority+3, 3), "first source is the goal below the excluded floor");
    batch.stop = 6;
    check(!accepts(priority+3, 3), "empty-queue stop with a goal receipt");
}
int main(int argc,char** argv) {
    if (argc!=2) return 2;
    const std::string_view which(argv[1]);
    if (which == "queue") {
        queue_cases();
        return 0;
    }
    if (which != "goal" && which != "denial") return 2;
    const auto input=read("entry.bin");
    auto batch=patch_live::run(input,read("bounds.bin"),nullptr,nullptr);
    changed_tiles::Layout layout(input);
    seed_coupled_policy::Queue seeds;
    for (unsigned i=0;i<input[26];++i)
        seeds.keys.push_back(uint64_t(input[31+2*i])<<32 | input[30+2*i]);
    if (input[27]) seeds.floor=uint64_t(input[29])<<32 | input[28];
    auto flags=[&](unsigned node) -> const uint32_t* {
        unsigned x=node%layout.nx, y=node/layout.nx%layout.ny, l=node/layout.nx/layout.ny;
        unsigned id=(y/8)*((layout.nx+7)/8)+x/8;
        auto end=input.begin()+layout.prefix, first=end-layout.tiles;
        auto tile=std::lower_bound(first,end,id);
        if (tile==end || *tile!=id || l>=input[5]) return nullptr;
        return input.data()+layout.node(tile-first,l)+9*(y%8*8+x%8);
    };
    auto source=[&](unsigned n) {
        auto label=flags(n);
        return label && label[1]==UINT32_MAX && label[2]==input[7] && !(label[3]&0x1000);
    };
    auto goal=[&](unsigned n) { auto label=flags(n); return label && (label[3]&0x200); };
    seed_host_handback::Position entry{};
    entry.world.generation=input[7];
    auto live=entry;
    auto accept=[&](size_t count,bool fixed=true) {
        return seed_goal_handback::accepts(batch,count,entry,live,seeds.keys.front(),seeds,fixed,source,goal);
    };
    const size_t count=batch.pops.size();
    if (which=="denial") {
        const auto events=read("checked.bin"); // ordinal, source, direction, allowed
        size_t i=0, j=0;
        auto kept=seed_host_handback::accepted_prefix(batch,[&](const auto& pop) {
            ++i;
            for (unsigned dir=0;dir<8;++dir) if (pop.geometry_requests & (1u<<dir)) {
                check(events.at(j)==i && events.at(j+1)==pop.words[0] && events.at(j+2)==dir,
                      "geometry request order");
                j+=4;
                if (!events[j-1]) return false;
            }
            return true;
        });
        check(j==events.size() && kept==222 && count==480 && !accept(kept),"denial fallback");
        std::cout<<"denied row 223 retained 222 rejected 258\n";
        return 0;
    }
    check(count==269 && batch.stop==5 && batch.path==read("path.bin") && accept(count),"real goal");
    check(!accept(count-1) && !accept(count,false),"incomplete rows or transition accepted");
    auto original=batch;
    auto path=batch.path;
    auto floor=seeds.floor;
    seeds.floor=batch.goal_key;
    check(!accept(count),"external floor tie");
    seeds.floor=floor;
    ++live.world.generation;
    check(!accept(count),"stale token");
    live=entry;
    batch.goal_key^=uint64_t(1)<<32;
    check(!accept(count),"incorrect goal priority");
    batch=original;
    ++batch.path.at(batch.path.size()/2);
    check(!accept(count),"corrupt parent chain");
    batch.path=path;
    batch.path.erase(batch.path.begin());
    check(!accept(count),"missing source");
    batch.path.clear();
    check(!accept(count),"missing path receipt");
    batch=original;
    check(accept(count),"rejected cases affected reusable inputs");
    std::cout<<"goal "<<batch.goal_key<<" prefix "<<count<<" path "<<path.size()
             <<" source "<<path.front()<<" goal "<<path.back()<<"\n";
}
