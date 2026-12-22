// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <bit>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
namespace corner_refill {
struct Row {
    std::uint32_t pop,vertex,square,price,calls,writes,occupancy;
};
static_assert(sizeof(Row)==28);
struct Capture {
    std::FILE* file=nullptr;
    Row row{};
    int left=0,top=0,fx=0,fy=0;
    inline static thread_local Capture* current=nullptr;
    explicit Capture(unsigned build) {
        switch (build) {
        case 161: case 530: case 540: case 560: case 614: case 679: case 745: case 1121: case 1164:
            char name[40];
            std::snprintf(name,sizeof(name),"via-reads-%u.bin",build);
            file=std::fopen(name,"wbx");
            if (!file) throw std::runtime_error("fresh via read ledger required");
        }
    }
    ~Capture() { current=nullptr; if (file && std::fclose(file)) std::abort(); }
    void begin(unsigned pop,unsigned vertex,unsigned square,int x,int y) {
        fx=x; fy=y; left=x/8-1; top=y/8-1; row={pop,vertex,square,0,0,0,0}; current=this;
    }
    void memo(int x,int y,bool fresh) {
        unsigned bit=1u<<(4*(y-fy)+x-fx);
        row.calls|=bit; if (fresh) row.writes|=bit;
    }
    void occupancy(int x,int y) {
        int tx=x/8-left, ty=y/8-top;
        if (tx<0 || tx>=4 || ty<0 || ty>=4) throw std::logic_error("via read outside capture");
        row.occupancy|=1u<<(4*ty+tx);
    }
    void end(float price) {
        current=nullptr; row.price=std::bit_cast<std::uint32_t>(price);
        if (std::fwrite(&row,sizeof(row),1,file)!=1) throw std::runtime_error("via read ledger failed");
    }
};
}
