// SPDX-License-Identifier: AGPL-3.0-or-later
// Check a selected build with the original heap and the recorded first-use prices.
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <vector>

using Word = std::uint32_t;
template<class T> void read(std::istream& in, T* dest, std::size_t count) {
    if (!in.read(reinterpret_cast<char*>(dest), sizeof(T)*count)) throw std::runtime_error("truncated capture");
}
static void require(bool ok,const char* why) { if (!ok) throw std::runtime_error(why); }

struct Corner { Word id,bits; };
struct Price { Word pop,via,layer,x,y,bits; };
struct Lane { Word dest,via; float origin,length,weight,heuristic,prior; };
struct Answer { float distance; Word accepted,high,low; };
static_assert(sizeof(Corner)==8 && sizeof(Price)==24 && sizeof(Lane)==28 && sizeof(Answer)==16);

struct Partition {
    unsigned start=1,size=0,count=0,singletons=0,full=0;
    void close() {
        if (!size) return;
        ++count;
        singletons += size==1;
        full += size==32;
        start+=size;
        size=0;
    }
    void settle(unsigned producer,unsigned width) {
        if (producer>=start || size==width) close();
        require(producer<start,"producer is in the new batch");
        ++size;
    }
};
struct Replay {
    std::ifstream prices,lanes;
    std::vector<Corner> expected;
    std::vector<unsigned> producer;
    std::vector<Lane> packet;
    std::vector<Answer> answers;
    Partition width32,unlimited;
    unsigned pop=0,selected=0,first=0,position=0;
    unsigned long long price_count=0,offers=0,writes=0,sample_writes=0,packet_count=0;
    unsigned long long gated=0,extra=0,gated_corners=0,fresh_corners=0,track=0,via=0;
    unsigned long long extra_eventually_needed=0,extra_lanes_ever_needed=0;
    unsigned last_gated=0,last_fresh=0;
    std::vector<unsigned> speculative_reads;
    void conditional(unsigned index,bool finite) {
        if (finite) {
            ++gated;
            if (last_gated!=pop) { last_gated=pop; ++gated_corners; }
        } else {
            ++extra;
            ++speculative_reads.at(index);
        }
    }
    void open(unsigned build) {
        std::string prefix="corner-"+std::to_string(build);
        prices.open(prefix+".prices",std::ios::binary);
        lanes.open(prefix+".lanes",std::ios::binary);
        require(prices && lanes,"missing callback or device trace");
        first=(build==614 || build==679) ? 8193 : 33;
        producer.resize(4*863*297);
        speculative_reads.resize(4*862*296);
    }
    bool sampling() const { return pop>=first && pop<first+32; }
    void settle(int vertex,float cost) {
        if (sampling()) require(position==packet.size(),"GPU offer count differs");
        ++pop;
        auto corner=expected.at(pop-1);
        require(corner.id==unsigned(vertex) && corner.bits==std::bit_cast<Word>(cost),"settled order or distance differs");
        width32.settle(producer.at(vertex),32);
        unlimited.settle(producer.at(vertex),std::numeric_limits<unsigned>::max());
        if (!sampling()) return;
        std::array<Word,3> h;
        read(lanes,h.data(),h.size());
        require(h[0]==pop && h[1]==corner.id && h[2]<=32,"device sample belongs to another corner");
        packet.resize(h[2]); answers.resize(h[2]);
        read(lanes,packet.data(),packet.size());
        read(lanes,answers.data(),answers.size());
        ++selected;
        packet_count+=packet.size();
        position=0;
    }
    float price(unsigned via,int l,int x,int y) {
        Price p;
        read(prices,&p,1);
        require(p.pop==pop && p.via==via && p.layer==unsigned(l) && p.x==unsigned(x) && p.y==unsigned(y),
                "first-use price order differs");
        if (last_fresh!=pop) { last_fresh=pop; ++fresh_corners; }
        if (!via) {
            ++track;
            unsigned& requests=speculative_reads.at((l*296+y)*862+x);
            if (requests) {
                ++extra_lanes_ever_needed;
                extra_eventually_needed+=requests;
                requests=0;
            }
        } else ++this->via;
        ++price_count;
        return std::bit_cast<float>(p.bits);
    }
    void offer(int dest,float distance,float prior,float h,std::uint64_t key) {
        bool accepted=distance<prior;
        ++offers;
        if (accepted) { producer.at(dest)=pop; ++writes; }
        if (!sampling()) return;
        const Lane& lane=packet.at(position);
        const Answer& answer=answers.at(position);
        float start=lane.prior;
        for (unsigned j=0;j<position;++j)
            if (packet[j].dest==lane.dest) start=std::min(start,answers[j].distance);
        float scalar=lane.origin+(lane.via ? lane.weight : lane.length*lane.weight);
        require(lane.dest==unsigned(dest) && start==prior && lane.heuristic==h && distance==scalar
                && lane.origin==std::bit_cast<float>(expected.at(pop-1).bits),"device inputs differ from scalar replay");
        require(answer.distance==distance && answer.accepted==unsigned(accepted)
                && ((std::uint64_t(answer.high)<<32)|answer.low)==key,"ordered device write or heap key differs");
        sample_writes+=accepted;
        ++position;
    }
    void finish() {
        if (sampling()) require(position==packet.size(),"incomplete final corner");
        require(pop==expected.size() && selected==32 && prices.peek()==EOF && lanes.peek()==EOF,"incomplete replay");
        width32.close(); unlimited.close();
    }
};
static Replay* replay;
#include "corner_reference.hpp"

int main(int argc,char** argv) try {
    require(argc==2,"expected complete HRD1 stream");
    std::ifstream stream(argv[1],std::ios::binary);
    require(bool(stream),"missing HRD1 stream");
    for (unsigned build=1;stream.peek()!=EOF;++build) {
        Word magic; std::array<Word,10> h; std::array<std::uint64_t,4> context;
        read(stream,&magic,1); require(magic==0x31445248,"wrong trace");
        read(stream,h.data(),h.size()); read(stream,context.data(),context.size());
        std::vector<int> goals(h[8]),sources(h[9]);
        read(stream,goals.data(),goals.size()); read(stream,sources.data(),sources.size());
        std::array<Word,3> stop;
        read(stream,stop.data(),stop.size());
        if (!std::filesystem::exists("corner-"+std::to_string(build)+".prices")) {
            stream.seekg(sizeof(Corner)*stop[0],std::ios::cur);
            continue;
        }
        Replay state;
        state.open(build);
        state.expected.resize(stop[0]); read(stream,state.expected.data(),stop[0]);
        replay=&state;
        kr::detail::CoarseHeuristic field;
        field.init(4,3445,1181,2);
        auto decode=[](int v,int& l,int& x,int& y) { x=v%3445; y=v/3445%1181; l=v/3445/1181; };
        auto track=[&](int l,int x,int y,int,int,int,int){return state.price(0,l,x,y);};
        auto via=[&](int l,int x,int y,int,int,int,int){return state.price(1,l,x,y);};
        long long expansions=0;
        bool ok=field.build(goals,sources,h[1],h[2],h[3],h[4],h[5],true,1.0f,16.0f,
                            decode,track,via,expansions);
        require(expansions==stop[0] && ok==bool(stop[1]) && field.exhausted()==bool(stop[2]),"different stop");
        state.finish();
        std::cout<<build<<','<<state.pop<<','<<state.price_count<<','<<state.offers<<','<<state.writes
                 <<','<<state.width32.count<<','<<state.width32.singletons<<','<<state.width32.full
                 <<','<<state.unlimited.count<<','<<state.selected<<','<<state.packet_count<<','<<state.sample_writes
                 <<','<<state.track<<','<<state.via<<','<<state.fresh_corners<<','<<state.gated_corners
                 <<','<<state.gated<<','<<state.extra<<','<<state.extra_eventually_needed<<','<<state.extra_lanes_ever_needed<<'\n';
    }
} catch (const std::exception& e) { std::cerr<<e.what()<<'\n'; return 1; }
