// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <array>
#include <bit>
#include <exception>
#include <cstdint>
#include <cstdio>
#include <stdexcept>

namespace hr_corner_lanes {
struct Offer {
    std::uint32_t dest, via;
    float origin, length, weight, heuristic, prior;
};
struct Answer {
    float distance;
    std::uint32_t accepted, key_hi, key_lo;
};
static_assert(sizeof(Offer) == 28 && sizeof(Answer) == 16);
void evaluate(const Offer* input, Answer* output, unsigned count);

struct Capture {
    inline static thread_local unsigned sequence = 0;
    unsigned build = ++sequence, pop = 0, misses = 0, count = 0;
    unsigned hist[21]{};
    bool active = false;
    std::FILE* prices = nullptr;
    std::FILE* lanes = nullptr;
    std::array<Offer,32> offers;
    std::array<Answer,32> answers;
    Capture() {
        switch (build) {
            case 161: case 530: case 540: case 560: case 1121: case 1164:
            case 614: case 679: case 745:
                prices = open("prices");
                lanes = open("lanes");
        }
    }
    std::FILE* open(const char* label) const {
        char name[64];
        std::snprintf(name,sizeof(name),"corner-%u.%s",build,label);
        auto* f=std::fopen(name,"wbx");
        if (!f) throw std::runtime_error("fresh corner output required");
        return f;
    }
    ~Capture() {
        if ((prices && std::fclose(prices)) || (lanes && std::fclose(lanes))) std::terminate();
        std::fprintf(stderr,"hr_corner_misses %u %u",build,pop);
        for (auto n : hist) std::fprintf(stderr," %u",n);
        std::fputc('\n',stderr);
    }
    void begin_pop() {
        ++pop;
        unsigned start = build==614 || build==679 ? 8193 : 33;
        active = lanes && pop >= start && pop < start+32;
        misses = count = 0;
    }
    void price(unsigned kind,unsigned layer,unsigned x,unsigned y,float value) {
        ++misses;
        if (!prices) return;
        const std::uint32_t words[]{pop,kind,layer,x,y,std::bit_cast<std::uint32_t>(value)};
        write(prices,words,sizeof(words));
    }
    static void write(std::FILE* file,const void* data,std::size_t bytes) {
        if (std::fwrite(data,1,bytes,file)!=bytes) throw std::runtime_error("corner trace write failed");
    }
    void add(Offer value) {
        if (count==offers.size()) throw std::runtime_error("corner offer capacity");
        offers[count++]=value;
    }
    void finish(unsigned vertex) {
        if (misses>=std::size(hist)) throw std::runtime_error("corner miss capacity");
        ++hist[misses];
        if (!active) return;
        if (count) evaluate(offers.data(),answers.data(),count);
        const std::uint32_t header[]{pop,vertex,count};
        write(lanes,header,sizeof(header));
        write(lanes,offers.data(),count*sizeof(Offer));
        write(lanes,answers.data(),count*sizeof(Answer));
    }
};
}
