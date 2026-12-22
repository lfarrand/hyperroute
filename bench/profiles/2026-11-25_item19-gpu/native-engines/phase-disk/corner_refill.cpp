// SPDX-License-Identifier: AGPL-3.0-or-later
// Replay actual memo and occupancy reads. A causal refill knows only the current heap minimum.
#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using U=std::uint32_t;
constexpr int nx=3445,ny=1181,bx=(nx+7)/8,by=(ny+7)/8,sx=(nx+3)/4,sy=(ny+3)/4;
struct Row { U pop,vertex,square,price,calls,writes,occupancy; };
static_assert(sizeof(Row)==28);
struct State {
    std::vector<char> memo=std::vector<char>(bx*by),occ=std::vector<char>(bx*by);
    std::vector<unsigned> faults;
    void fill(std::vector<char>& tiles,int x,int y,int radius) {
        for (int ty=std::max(0,y-radius);ty<=std::min(by-1,y+radius);++ty) {
            auto first=tiles.begin()+ty*bx;
            std::fill(first+std::max(0,x-radius),first+std::min(bx-1,x+radius)+1,1);
        }
    }
    void access(const Row& q,int x0,int y0,int radius,bool local_memo) {
        int tile=x0/8+bx*(y0/8);
        bool use_memo=q.calls && !local_memo;
        bool miss=use_memo && !memo[tile];
        std::array<int,16> required{};
        unsigned count=0;
        for (U mask=q.occupancy;mask;mask&=mask-1) {
            unsigned bit=std::countr_zero(mask);
            int tx=x0/8-1+int(bit%4),ty=y0/8-1+int(bit/4);
            if (tx<0 || tx>=bx || ty<0 || ty>=by) throw std::runtime_error("bad occupancy tile");
            required[count++]=ty*bx+tx;
            if (!occ[ty*bx+tx]) miss=true;
        }
        if (!miss) return;
        if (radius) {
            if (!faults.empty() && faults.back()==q.pop) throw std::runtime_error("refill missed its own corner");
            int cx=std::min(nx-1,int(q.vertex%(sx+1))*4)/8;
            int cy=std::min(ny-1,int(q.vertex/(sx+1)%(sy+1))*4)/8;
            if (!local_memo) fill(memo,cx,cy,radius);
            fill(occ,cx,cy,radius+1);
            if (use_memo && !memo[tile]) throw std::runtime_error("refill missed memo");
            for (unsigned i=0;i<count;++i)
                if (!occ[required[i]]) throw std::runtime_error("refill missed occupancy");
        } else {
            if (use_memo) memo[tile]=1;
            for (unsigned i=0;i<count;++i) occ[required[i]]=1;
        }
        if (faults.empty() || faults.back()!=q.pop) faults.push_back(q.pop);
    }
    void report(unsigned build,unsigned radius,unsigned settled,bool local_memo,unsigned warm,unsigned cold) const {
        std::vector<unsigned> spans;
        unsigned start=1;
        for (auto f:faults) { if(f>start) spans.push_back(f-start); start=f; }
        spans.push_back(settled-start+1);
        std::sort(spans.begin(),spans.end());
        unsigned total=0,long_pops=0;
        for(auto n:spans) {total+=n;if(n>=256) long_pops+=n;}
        if (total!=settled) throw std::runtime_error("incomplete intervals");
        double median=(double(spans[(spans.size()-1)/2])+spans[spans.size()/2])/2;
        std::cout<<build<<','<<local_memo<<','<<warm<<','<<cold<<','<<radius<<','<<settled<<','<<faults.size()<<','<<std::count(memo.begin(),memo.end(),1)
                 <<','<<std::count(occ.begin(),occ.end(),1)<<','<<spans.size()<<','<<spans.front()<<','<<median
                 <<','<<spans.back()<<','<<long_pops<<'\n';
    }
};
}
int main(int argc,char** argv) try {
    if (argc!=6) throw std::runtime_error("expected ledger, build, settlements and x/y lower bounds");
    unsigned build=std::stoul(argv[2]),settled=std::stoul(argv[3]);
    int left=std::stoi(argv[4]),top=std::stoi(argv[5]);
    std::ifstream f(argv[1],std::ios::binary);
    if (!f) throw std::runtime_error("missing ledger");
    constexpr std::array<int,4> radii{0,1,4,12};
    std::array<State,8> states;
    std::vector<char> seen(nx*ny);
    unsigned warm=0,cold=0;
    Row row{};
    while (f.read(reinterpret_cast<char*>(&row),sizeof(row))) {
        if (!row.pop || row.pop>settled || row.occupancy>65535 || (row.writes&~row.calls))
            throw std::runtime_error("invalid ledger fields");
        int x0=std::max(left,4*int(row.square%sx)),y0=std::max(top,4*int(row.square/sx%sy));
        for (U bits=row.calls;bits;bits&=bits-1) {
            int i=std::countr_zero(bits);
            int key=(y0+i/4)*nx+x0+i%4;
            bool write=(row.writes>>i)&1u;
            if (seen.at(key) && write) throw std::runtime_error("repeated fresh site in a build");
            if (!seen[key]) { seen[key]=1; if(write) ++cold; else ++warm; }
        }
        for (unsigned i=0;i<states.size();++i) states[i].access(row,x0,y0,radii[i%4],i>=4);
    }
    if (!f.eof() || f.gcount()) throw std::runtime_error("partial ledger");
    for (unsigned i=0;i<states.size();++i) states[i].report(build,radii[i%4],settled,i>=4,warm,cold);
} catch (const std::exception& e) {std::cerr<<e.what()<<'\n';return 1;}
