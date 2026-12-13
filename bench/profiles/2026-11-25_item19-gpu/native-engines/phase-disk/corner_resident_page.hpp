// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <stdexcept>
#include <vector>

namespace hr_corner_page {
using Word=std::uint32_t;
using Page=std::array<Word,768>; // 16 by 16 fine cells, three words per cell.
using Params=std::array<Word,8>;
Word price_device(const Params&,const std::vector<Word>&, bool first, unsigned long long* times);
struct Slot {
    Word tile=~0u,build=0,used=0;
    Page page{};
};
struct Cache {
    std::array<Slot,64> slots;
    Word sequence=0;
    std::FILE* file=nullptr;
    ~Cache() { if (file && std::fclose(file)) std::terminate(); }
    template<class Gather> float price(Word build,Word ordinal,Word layer,Word x,Word y,
                                       Word net,Word hard,Word pressure,Gather gather) {
        using Clock=std::chrono::steady_clock;
        auto entry=Clock::now();
        if (!file) {
            file=std::fopen("resident-pages.bin","wbx");
            if (!file) throw std::runtime_error("fresh resident page journal required");
        }
        ++sequence;
        Word tile=(layer*296+y/4)*862+x/4;
        unsigned slot=0;
        for (unsigned i=0;i<slots.size();++i) {
            if (slots[i].tile==tile) { slot=i; break; }
            if (slots[i].used<slots[slot].used) slot=i;
        }
        Slot& s=slots[slot];
        bool hit=s.tile==tile && s.build==build;
        unsigned mode=0;
        auto before=Clock::now();
        Page current;
        if (!hit) gather(current);
        auto gathered=Clock::now();
        std::vector<Word> packet;
        if (!hit) {
            for (unsigned i=0;i<current.size();++i)
                if (current[i]!=s.page[i]) { packet.push_back(i); packet.push_back(current[i]); }
            if (packet.size()>=current.size()) { mode=1; packet.assign(current.begin(),current.end()); }
            else if (!packet.empty()) mode=2;
            s.page=current;
            s.tile=tile; s.build=build;
        }
        s.used=sequence;
        Params params{slot,mode,Word(packet.size()),x%4,y%4,net,hard,pressure};
        auto encoded=Clock::now();
        unsigned long long times[2]{};
        Word answer=price_device(params,packet,sequence==1,times);
        auto finished=Clock::now();
        auto ns=[](auto a,auto b) {return std::chrono::duration_cast<std::chrono::nanoseconds>(b-a).count();};
        Word header[]{build,ordinal,layer,x,y,tile,Word(hit),answer};
        auto write=[&](const void* bytes,std::size_t size) {
            if (size && std::fwrite(bytes,1,size,file)!=size) throw std::runtime_error("resident journal write");
        };
        write(header,sizeof(header)); write(params.data(),sizeof(params));
        write(packet.data(),packet.size()*sizeof(Word));
        if (!hit) write(current.data(),sizeof(current));
        unsigned long long clocks[]{static_cast<unsigned long long>(ns(entry,before)),
            static_cast<unsigned long long>(ns(before,gathered)),static_cast<unsigned long long>(ns(gathered,encoded)),
            times[0], times[1], static_cast<unsigned long long>(ns(entry,finished))};
        write(clocks,sizeof(clocks));
        return std::bit_cast<float>(answer);
    }
};
}
