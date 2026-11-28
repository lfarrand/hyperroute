// SPDX-License-Identifier: AGPL-3.0-or-later
#include "emulated_dll.hpp"
#include "seed_native_goal_receipt_decode.hpp"
#include "seed_native_goal_receipt_price.hpp"
#include "seed_goal_handback.hpp"
#include "forward_changed_tiles.hpp"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string_view>

namespace receipt = seed_native_goal_receipt;
using patch_live::Words;
static void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}
static Words read(const std::string& name) {
    std::ifstream file;
    file.exceptions(std::ios::badbit | std::ios::failbit);
    file.open(name,std::ios::binary | std::ios::ate);
    std::streamoff bytes=file.tellg();
    require(bytes>=0 && bytes%4==0,"invalid fixture");
    Words data(bytes/4);
    file.seekg(0);
    if (bytes) file.read(reinterpret_cast<char*>(data.data()),bytes);
    return data;
}
static void reject(const Words& frame) {
    try { (void)receipt::decode(frame); }
    catch (const std::runtime_error&) { return; }
    throw std::logic_error("malformed receipt accepted");
}
static void bounds_cases() {
    constexpr unsigned count=receipt::limit;
    Words scratch(receipt::scratch), goal(receipt::goal_capacity), frame(receipt::maximum+1,0xabcdef);
    scratch[0]=count;
    scratch[1]=5;
    goal[2]=count+1;
    for (unsigned i=0;i<count;++i) {
        scratch[2+73*i+2]=11;
        scratch[receipt::probe_at+12*i]=11;
    }
    receipt::emit(scratch.data(),goal.data(),frame.data());
    require(frame[0]==receipt::maximum && frame.back()==0xabcdef,"maximum receipt extent");
    frame.pop_back();
    require(receipt::decode(frame).path.size()==count+1,"maximum path");
    goal[2]++;
    receipt::emit(scratch.data(),goal.data(),frame.data());
    reject(frame);
    reject({});
    reject({4,0,7,0});
    reject({4,0,6,1});
    reject({4,481,6,0});
    // Source at the goal with zero preceding rows.
    require(receipt::decode({7,0,5,1,97,1,97}).path==Words{97},"single-node path");
    reject({7,0,5,1,97,1,98});
    require(receipt::decode({4,0,5,0}).path.empty(),"unproven path must be absent");
    require(receipt::decode({4,0,6,0}).stop==6,"empty stop");
    Words row(13);
    row[0]=13; row[1]=1;
    (void)receipt::decode(row);
    row.back()=256; reject(row); row.back()=0;
    row[6]=12; reject(row); row[6]=1; reject(row); row[6]=0;
    row[11]=12; reject(row); row[11]=1; reject(row); row[11]=0;
    row.push_back(0); reject(row);
    row[0]++; reject(row);
    for (auto [offset, value] : {std::pair{0u,count+1}, {1u,7u},{4u,12u},{receipt::probe_at,12u}}) {
        scratch[1]=6;
        auto old=scratch[offset];
        scratch[offset]=value;
        receipt::emit(scratch.data(),goal.data(),frame.data());
        require(!frame[0],"failed emitter retained a usable header");
        scratch[offset]=old;
    }
}

static void poll_cases() {
    struct Prices {
        float price=1;
        unsigned polls=0, ready_on=0;
        const float* poll() { return ++polls==ready_on ? &price : nullptr; }
    };
    for (unsigned ready_on : {0u,1u,2u,5u}) {
        Prices engine; engine.ready_on=ready_on;
        const float* output=nullptr;
        bool pending=true;
        unsigned tick=0;
        for (unsigned pop=1;pop<=270;++pop) {
            require(!receipt::quiet(pending,output,tick,pending),"pending/consumed batch admitted");
            bool due=(!ready_on || pop<=1+64*(ready_on-1)) && (pop-1)%64==0;
            require(receipt::poll_if_due(pending,output,tick,engine)==due,"scalar price poll moved");
        }
        require(engine.polls==(ready_on ? ready_on : 5),"number of polls");
    }
    require(receipt::quiet(false,nullptr,0,false),"inactive price queue");
    require(!receipt::quiet(false,nullptr,0,true),"outstanding prior-window price batch");
    require(!receipt::quiet(true,nullptr,0,false),"pending window");
    require(!receipt::quiet(false,nullptr,1,false),"prior poll");
    float active=1;
    require(!receipt::quiet(false,&active,0,false),"materialized prices");
}

static void replay() {
    const auto input=read("entry.bin"), expected=read("expected.bin");
    downloads.clear();
    auto batch=patch_live::run(input,read("bounds.bin"),nullptr,nullptr);
    const auto stem=std::to_string(input[1])+"-0.bin";
    auto frame=read("seed_native_goal_receipt-"+stem);
    require(frame==expected,"native receipt bytes differ");
    require(read("wire-"+stem)==read("expected-wire.bin"),"wire differs");
    require(read("audit-"+stem)==read("expected-audit.bin"),"snapshot differs");
    require(downloads==std::vector<size_t>{16,4*(frame.size()-4),4*input.size()},"download extents");
    auto rows=read("rows.bin"), probes=read("probes.bin"), masks=read("mask-words.bin");
    size_t r=2,p=0,i=0;
    require(rows.at(0)==batch.pops.size() && rows.at(1)==batch.stop,"decoded stop/count");
    for (const auto& pop : batch.pops) {
        size_t n=7+6*rows.at(r+2), m=1+probes.at(p);
        require(std::equal(rows.begin()+r,rows.begin()+r+n,pop.words.begin())
                && std::equal(probes.begin()+p,probes.begin()+p+m,pop.probes.begin())
                && pop.geometry_requests==((masks.at(i/4)>>(8*(i%4))) & 255),"decoded row differs");
        ++i;
        r+=n;
        p+=m;
    }
    require(r==rows.size() && p==probes.size(),"archived row extents");
    auto bad=frame;
    bad.pop_back(); reject(bad);
    // A short caller-owned destination receives neither a partial receipt nor an audit.
    auto wire=read("expected-wire.bin");
    changed_tiles::Layout grid(input);
    unsigned groups=grid.tiles*38+grid.halos*grid.copies+(grid.prefix+2*grid.halos+63)/64;
    Words short_buffer(frame.size(),0xaaaa),audit(input.size(),0xcccc);
    unsigned used=99;
    double times[8]{};
    downloads.clear();
    require(hr_prefix_seed_native_goal_receipt_v1(wire.data(),4*wire.size(),4*input.size(),0,
              groups,grid.prefix,0,wire.size()-16,short_buffer.data(),frame.size()-1,&used,audit.data(),times)
              && !used && downloads==std::vector<size_t>{16}
              && short_buffer==Words(frame.size(),0xaaaa) && audit==Words(input.size(),0xcccc),
              "short destination copied payload");

    seed_coupled_policy::Queue seeds;
    for (unsigned i=0;i<input[26];++i)
        seeds.keys.push_back(uint64_t(input[31+2*i])<<32 | input[30+2*i]);
    if (input[27]) seeds.floor=uint64_t(input[29])<<32 | input[28];
    auto label=[&](unsigned n)->const unsigned* {
        unsigned x=n%grid.nx, y=n/grid.nx%grid.ny, layer=n/grid.nx/grid.ny;
        auto last=input.begin()+grid.prefix, first=last-grid.tiles;
        unsigned id=(y/8)*((grid.nx+7)/8)+x/8;
        auto tile=std::lower_bound(first,last,id);
        if (layer>=input[5] || tile==last || *tile!=id) return nullptr;
        return input.data()+grid.node(tile-first,layer)+9*(y%8*8+x%8);
    };
    auto source=[&](unsigned n) {
        auto v=label(n);
        return v && v[1]==UINT32_MAX && v[2]==input[7] && !(v[3]&0x1000);
    };
    auto goal=[&](unsigned n) { auto v=label(n); return v && (v[3]&0x200); };
    const auto events=read("edges.bin");
    const auto outcome=read("outcome.bin");
    size_t cursor=0,index=0;
    size_t accepted=seed_host_handback::accepted_prefix(batch,[&](const auto& pop) {
        ++index;
        for (unsigned dir=0;dir<8;++dir) if (pop.geometry_requests & (1u<<dir)) {
            require(events.at(cursor)==index && events.at(cursor+1)==pop.words[0]
                    && events.at(cursor+2)==dir,"geometry request differs");
            cursor+=4;
            if (!events[cursor-1]) return false;
        }
        return true;
    });
    require(cursor==events.size() && accepted==outcome.at(0),"accepted geometry prefix differs");
    seed_host_handback::Position entry{};
    entry.world.generation=input[7];
    auto live=entry;
    auto top=seeds.keys.front();
    auto complete=[&](bool fixed) {
        return seed_goal_handback::certifies(batch,accepted,entry,live,top,seeds,fixed,source,goal,batch.stop==6);
    };
    bool done=outcome.at(1);
    require(complete(true)==done && !complete(false),"host certificate or price veto");
    if (done) {
        --accepted; require(!complete(true),"partial prefix accepted"); ++accepted;
        ++live.world.generation; require(!complete(true),"stale generation accepted"); live=entry;
        ++live.expansions; require(!complete(true),"stale progress accepted"); live=entry;
        auto floor=seeds.floor; seeds.floor=top; require(!complete(true),"excluded queue key"); seeds.floor=floor;
        if (batch.stop==5) {
            require(batch.path==read("path.bin") && batch.goal_key==14010383842988484293ull,"scalar path/key");
            auto old=batch.path;
            ++batch.path.at(1); require(!complete(true),"wrong parent");
            batch.path.clear(); require(!complete(true),"absent goal path"); batch.path=old;
            batch.goal_key^=1ull<<32; require(!complete(true),"wrong goal priority");
        } else {
            unsigned accounted=0,released=0,replayed=0;
            require(seed_host_handback::retire_empty(batch,accepted,entry,live,top,!seeds.floor,
                        complete(true),[&](const auto&){++replayed;},[&](auto,auto){++accounted;},
                        [&]{++released;}) && accounted==348 && replayed==348 && released==1,"empty retirement");
        }
    }
}
int main(int argc,char** argv) {
    if (argc==1) { bounds_cases(); poll_cases(); }
    for (int i=1;i<argc;++i) {
        std::filesystem::current_path(argv[i]);
        replay();
    }
}
