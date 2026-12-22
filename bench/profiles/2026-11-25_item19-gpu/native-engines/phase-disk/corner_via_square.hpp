// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <array>
#include <bit>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <stdexcept>
#include <vector>

namespace hr_via_square {
using U = std::uint32_t;
using Clock = std::chrono::steady_clock;
struct Cell {
    U valid, blocked, track, term, layer_occ, history, seen, memo, owner, offset, count;
};
struct Params { U net, gen, hard, pressure, base; };
struct Answer { U price, calls, writes, memo[16]; };
static_assert(sizeof(Cell)==44 && sizeof(Params)==20 && sizeof(Answer)==76);
Answer solve(const Params&, const std::array<Cell,16>&, const std::vector<U>&, std::uint64_t& setup);
struct Census {
    std::array<unsigned,6> queries{}, corners{}, previous{};
    void count(unsigned branch,unsigned pop) {
        ++queries[branch];
        if (previous[branch]!=pop) { ++corners[branch]; previous[branch]=pop; }
    }
    void print(unsigned build) const {
        std::fprintf(stderr,"hr_via_census %u",build);
        for (auto n:queries) std::fprintf(stderr," %u",n);
        for (auto n:corners) std::fprintf(stderr," %u",n);
        std::fputc('\n',stderr);
    }
};
inline void record(const std::array<U,8>& header,const Params& params,const std::array<Cell,16>& cells,
                   const std::vector<U>& disk,const Answer& result,const std::array<std::uint64_t,3>& clocks) {
    static auto* f=std::fopen("via-square.bin","wbx");
    auto put=[&](const void* ptr,std::size_t n) {
        if (!f || (n && std::fwrite(ptr,1,n,f)!=n)) throw std::runtime_error("could not write via square");
    };
    put(header.data(),sizeof(header)); put(&params,sizeof(params)); put(cells.data(),sizeof(cells));
    put(disk.data(),sizeof(U)*disk.size()); put(&result,sizeof(result)); put(clocks.data(),sizeof(clocks));
}
}
