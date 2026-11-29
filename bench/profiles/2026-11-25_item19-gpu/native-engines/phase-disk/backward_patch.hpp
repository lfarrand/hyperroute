// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <chrono>
#include <cstdint>
#include <functional>
#include <vector>

namespace backward_patch {
using U = std::uint32_t;
using Clock = std::chrono::steady_clock;
inline auto nanos(Clock::time_point from, Clock::time_point to) {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(to-from).count();
}
struct Vertex { U id,flags,key; float distance,h; };
struct Square {
    float horizontal,vertical,diagonal,track,via;
    U cached,called,written;
};
struct Site { U valid,value,owner; };
struct Cell { U eligible,occ; float history; };
struct Span { int dy,left,right; };
struct Pop { U id,key; float distance; };
struct Config {
    int x,y,w,h,layers,grid_w,cx0,cy0,cx1,cy1,rx0,ry0,rx1,ry1;
    int ox,oy,ow,oh,nspans,hard,vias,has_cap;
    U no_tracks,external_key,external_id;
    float pressure,base,cap;
};
struct Patch {
    Config cfg{};
    std::vector<Vertex> vertices;
    std::vector<Square> squares;
    std::vector<Cell> cells;
    std::vector<Site> sites;
    std::vector<unsigned short> occupancy;
    std::vector<Span> spans;
    std::vector<Pop> pops;
    U reason=0;
    std::size_t input=0,output=0;
    long long setup_ns=0,upload_ns=0,command_ns=0,read_ns=0;
    void execute(unsigned build,int radius);
};
struct Hook {
    unsigned build=0;
    std::function<void(Patch&)> gather;
    std::function<void(const Patch&)> verify_sites;
};
inline thread_local Hook hook;
}
