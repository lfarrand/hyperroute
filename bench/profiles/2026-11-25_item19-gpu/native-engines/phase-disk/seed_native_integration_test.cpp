// SPDX-License-Identifier: AGPL-3.0-or-later
#include <forward_changed_tiles.hpp>
#include "seed_goal_handback.hpp"
#include "seed_native_controls.hpp"
#include "seed_native_frame_decode.hpp"
#include "seed_native_goal_receipt_price.hpp"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <unordered_set>

using patch_live::Words;
namespace fs = std::filesystem;
extern "C" seed_frame::Run hr_prefix_seed_integrated_v1;
extern "C" size_t test_download(unsigned index);
extern "C" void test_reset(bool stale);
static void check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}
static Words read(const fs::path& path) {
    std::ifstream in;
    in.exceptions(std::ios::badbit | std::ios::failbit);
    in.open(path,std::ios::binary | std::ios::ate);
    const std::streamoff bytes=in.tellg();
    check(bytes>=0 && bytes%4==0,"bad fixture extent");
    Words result(bytes/4);
    in.seekg(0);
    if (bytes) in.read(reinterpret_cast<char*>(result.data()),bytes);
    return result;
}
struct Heap {
    std::vector<uint64_t> keys;
    size_t pos=1;
    bool empty() const {return pos==keys.size();}
    uint64_t pop() {return keys.at(pos++);}
};
static seed_coupled_policy::Queue select(const Words& input, const Words& all, unsigned phase) {
    Heap heap;
    for (unsigned i=0;i<all[26];++i)
        heap.keys.push_back(uint64_t(all[31+2*i])<<32 | all[30+2*i]);
    if (all[27]) heap.keys.push_back(uint64_t(all[29])<<32 | all[28]);
    const auto budget=seed_controls::budget(phase ? "second chance" : "negotiate 0");
    auto seeds=seed_coupled_policy::gather(heap.keys.front(),heap,budget.keys);
    check(seeds.keys.size()==input[26] && bool(seeds.floor)==bool(input[27]),"selected key count/floor");
    for (size_t i=0;i<seeds.keys.size();++i)
        check(seeds.keys[i]==(uint64_t(input[31+2*i])<<32 | input[30+2*i]),"selected key differs");
    if (seeds.floor) check(*seeds.floor==(uint64_t(input[29])<<32 | input[28]),"selected floor differs");
    size_t centers=0;
    auto tiles=seed_coupled_policy::directory(input[3],input[4],seeds.keys,budget,false,centers);
    std::sort(tiles.begin(),tiles.end());
    changed_tiles::Layout g(input);
    check(tiles.size()==g.tiles && std::equal(tiles.begin(),tiles.end(),input.begin()+g.prefix-g.tiles),
          "selected directory differs");
    return seeds;
}
static void replay(const Words& input,const seed_coupled_policy::Queue& seeds,unsigned flags,
                   unsigned serial,bool audit) {
    const auto bounds=read("bounds.bin");
    test_reset(false);
    auto batch=patch_live::run(input,bounds,nullptr,nullptr);
    const auto stem=std::to_string(input[1])+"-0.bin";
    auto frame=read("seed_native_integration-"+stem);
    const auto literal=read("expected.bin");
    const unsigned path=flags & seed_frame::receipt ? literal[3] : 0;
    auto body=flags & seed_frame::sparse ? read("sparse.bin") : literal;
    if (!(flags & seed_frame::sparse)) {
        if (body[3]) body.resize(body.size()-2-body[3]);
        body[0]=body.size();
        body[3]=0;
    }
    Words expected{0,serial,flags,path};
    expected.insert(expected.end(),body.begin(),body.end());
    if (path) expected.insert(expected.end(),literal.end()-2-path,literal.end());
    expected[0]=expected.size();
    check(frame==expected,"frame differs from independent encoders");
    check(test_download(0)==16 && test_download(1)==4*(frame.size()-4) &&
          test_download(2)==(audit ? input.size()*4 : 0) && !test_download(3),"download extents");
    check(read("wire-"+stem)==read("expected-wire.bin"),"upload differs");
    if (audit) check(read("audit-"+stem)==read("expected-audit.bin"),"snapshot differs");
    auto rows=read("rows.bin"), probes=read("probes.bin"), masks=read("mask-words.bin");
    check(batch.stop==rows.at(1) && batch.pops.size()==rows.at(0),"decoded extent");
    size_t r=2,p=0,i=0;
    for (auto& pop : batch.pops) {
        size_t n=7+6*rows.at(r+2), m=1+probes.at(p);
        check(std::equal(rows.begin()+r,rows.begin()+r+n,pop.words.begin()) &&
              std::equal(probes.begin()+p,probes.begin()+p+m,pop.probes.begin()) &&
              pop.geometry_requests==((masks.at(i/4)>>(8*(i%4)))&255),"decoded ordinary row");
        r+=n; p+=m; ++i;
    }
    check(r==rows.size() && p==probes.size(),"trailing rows");
    check(batch.path==(path ? read("path.bin") : Words{}) &&
          batch.goal_key==(path ? (uint64_t(literal[literal.size()-path-1])<<32 | literal[literal.size()-path-2]) : 0),
          "decoded goal path or key");
    auto edges=read("edges.bin"), outcome=read("outcome.bin");
    size_t cursor=0,row=0;
    const size_t accepted=seed_host_handback::accepted_prefix(batch,[&](const auto& pop) {
        ++row;
        for (unsigned d=0;d<8;++d) if (pop.geometry_requests & (1u<<d)) {
            check(edges.at(cursor)==row && edges.at(cursor+1)==pop.words[0] && edges.at(cursor+2)==d,
                  "geometry order");
            cursor+=4;
            if (!edges.at(cursor-1)) return false;
        }
        return true;
    });
    check(accepted==outcome[0] && cursor==edges.size(),"geometry denial boundary");
    changed_tiles::Layout g(input);
    auto label=[&](unsigned node)->const unsigned* {
        unsigned x=node%g.nx,y=node/g.nx%g.ny,l=node/g.nx/g.ny,id=y/8*((g.nx+7)/8)+x/8;
        auto end=input.begin()+g.prefix,start=end-g.tiles,tile=std::lower_bound(start,end,id);
        if (l>=input[5] || tile==end || *tile!=id) return nullptr;
        return input.data()+g.node(tile-start,l)+9*(y%8*8+x%8);
    };
    auto source=[&](unsigned n){auto v=label(n);return v && v[1]==UINT32_MAX && v[2]==input[7] && !(v[3]&0x1000);};
    auto goal=[&](unsigned n){auto v=label(n);return v && (v[3]&0x200);};
    seed_host_handback::Position entry{};
    entry.world.window=input[1]; entry.world.generation=input[7];
    auto live=entry;
    const auto top=seeds.keys.front();
    auto completes=[&](bool quiet){
        bool fixed=seed_controls::receipt() && quiet;
        return seed_goal_handback::accepts(batch,accepted,entry,live,top,seeds,fixed,source,goal)
            || (fixed && seed_goal_handback::certifies_empty(batch,accepted,entry,live,top,seeds,source,goal));
    };
    bool done=completes(true);
    check(done==(bool(flags & seed_frame::receipt) && outcome[1]) && !completes(false),"completion or fallback");
    if (done && batch.stop==6) {
        unsigned accounted=0, replayed=0, released=0;
        check(seed_host_handback::retire_empty(batch,accepted,entry,live,top,!seeds.floor,done,
                  [&](const auto&){++replayed;},[&](auto,auto){++accounted;},[&]{++released;})
              && replayed==accepted && accounted==accepted && released==1,"empty retirement effects");
    }
    if (path>1) {
        auto prior=batch.path[1];
        ++batch.path[1];
        check(!completes(true),"corrupt goal chain accepted");
        batch.path[1]=prior;
    }
    if (accepted<batch.pops.size()) {
        // Recover the live frontier from accepted offers only, then compare its next
        // unexpanded key to the independent scalar oracle at the first denied row.
        std::priority_queue<uint64_t,std::vector<uint64_t>,std::greater<>> queue;
        for (auto k : seeds.keys) queue.push(k);
        std::unordered_set<unsigned> expanded;
        auto next=[&] {
            while (!queue.empty() && expanded.contains(unsigned(queue.top()))) queue.pop();
            check(!queue.empty(),"missing continuation");
            return queue.top();
        };
        for (size_t i=0;i<accepted;++i) {
            const auto& pop=batch.pops[i];
            check(next()==seed_host_handback::key(pop),"fallback heap order");
            queue.pop();
            expanded.insert(pop.words[0]);
            seed_host_handback::apply_row(pop,[](const auto&){},[](auto){},
                [&](unsigned n,uint64_t key,const unsigned*){expanded.erase(n);queue.push(key);},
                [](bool,unsigned,unsigned,unsigned){});
        }
        auto oracle=read("continuation.bin");
        check(next()==(uint64_t(oracle.at(1))<<32 | oracle.at(0)) &&
              (!seeds.floor || next()<*seeds.floor),"first scalar key after denial");
    }
    ++live.world.generation;
    check(!completes(true),"stale generation accepted");
    live=entry; ++live.expansions;
    check(!completes(true),"stale progress accepted");
    if (accepted) {
        bool rejected=false;
        try { seed_host_handback::check_row(entry,live,0,top,batch.pops[0]); }
        catch (const std::logic_error&) {rejected=true;}
        check(rejected && patch_live::committed_input().empty(),"stale ordinary retirement");
    }
    // The DLL must reject a short destination or a stale device header before returning body or snapshot.
    if (input[1]==16982) {
        auto wire=read("expected-wire.bin");
        unsigned groups=g.tiles*38+g.halos*g.copies+(g.prefix+2*g.halos+63)/64;
        Words dest(frame.size(),0xaaaa), snapshot(input.size(),0xcccc);
        for (bool stale : {false,true}) {
            unsigned used=99;
            double times[8]{};
            test_reset(stale);
            check(hr_prefix_seed_integrated_v1(wire.data(),wire.size()*4,input.size()*4,0,groups,g.prefix,0,
                  wire.size()-16,flags,serial,dest.data(),frame.size()-!stale,&used,snapshot.data(),times)!=0
                  && !used && test_download(0)==16 && !test_download(1) &&
                  dest==Words(frame.size(),0xaaaa) && snapshot==Words(input.size(),0xcccc),"failed ABI extent/identity");
        }
    }
    std::cout<<input[1]<<','<<seed_controls::coupled()<<','<<bool(flags&1)<<','<<bool(flags&2)<<','<<audit
             <<','<<batch.pops.size()<<','<<accepted<<','<<batch.stop<<','<<done<<','<<path<<','<<frame.size()*4<<'\n';
}
int main(int argc,char** argv) {
    check(argc>1,"fixture directories required");
    for (bool control : {false,true}) {
        setenv("HR_PREFIX_CPU_CONTROL",control ? "1" : "0",1);
        for (bool window_pending : {false,true}) for (bool prior_pending : {false,true}) {
            bool quiet=seed_native_goal_receipt::quiet(window_pending,nullptr,0,prior_pending);
            check(seed_controls::can_launch(quiet)==(!control && !window_pending && !prior_pending),
                  "price or scalar control admitted native prefix");
        }
    }
    setenv("HR_PREFIX_CPU_CONTROL","0",1);
    unsigned serial=0;
    for (int i=1;i<argc;++i) {
        fs::current_path(argv[i]);
        auto input=read("entry.bin");
        bool coupled=fs::current_path().filename().string().ends_with("-coupled");
        setenv("HR_COUPLED_SEED_POLICY",coupled ? "1" : "0",1);
        auto seeds=select(input,read("full-keys.bin"),read("phase.bin")[0]);
        for (unsigned flags=0;flags<4;++flags) for (bool audit : {false,true}) {
            setenv("HR_PACKED_RETURN",flags&1 ? "1" : "0",1);
            setenv("HR_SEED_NATIVE_GOAL_RECEIPT",flags&2 ? "1" : "0",1);
            setenv("HR_SEED_SPARSE_AUDIT",audit ? "1" : "0",1);
            replay(input,seeds,flags,++serial,audit);
        }
    }
}
