// SPDX-License-Identifier: AGPL-3.0-or-later
// Compare a persistent GPU raster after clipping, overlapping reads, edits and a buffer resize.
#include "resident.hpp"

namespace {
struct Offset { int dx, dy; };
constexpr int side = 16, w = 48-3, h = 32-1, cols = 3;
using Map = std::vector<uint16_t>;
std::vector<Offset> disk(int r) {
    std::vector<Offset> offsets;
    for (int y=-r; y<=r; ++y)
        for (int x=-r; x<=r; ++x)
            if (x*x+y*y <= r*r) offsets.push_back({x,y});
    return offsets;
}
}

int main(int argc, char** argv) {
    if (argc!=2) throw std::runtime_error("usage: check-resident resident.spv");
    dyn_via::ResidentMaps resident(w,h,2);
    dyn_via::PersistentKernel kernel(argv[1]);
    std::array<Map,2> maps{Map(w*h), Map(w*h)};
    for (int i=0; i<w*h; ++i) {
        maps[0][i]=static_cast<uint16_t>(i%71);
        maps[1][i]=i%31==0 ? 9 : 0;
    }
    std::array<std::vector<long long>,2> versions;
    for (auto& v:versions) v.assign(6,0);
    const std::vector<int> sparse{0,5};
    const std::vector<int> all{0,1,2,3,4,5};
    auto check=[&](bool hard,int r,const std::vector<int>& ids){
        auto offsets=disk(r);
        const Map& map=maps[hard];
        resident.submit(kernel,hard,r,offsets,ids,versions[hard],map.data());
        auto* out=kernel.collect();
        for (size_t k=0;k<ids.size();++k)
            for(int cell=0;cell<side*side;++cell) {
                int x=(ids[k]%cols)*side+cell%side, y=(ids[k]/cols)*side+cell/side;
                uint32_t value=0;
                for(auto [dx,dy]:offsets) {
                    int xx=x+dx, yy=y+dy;
                    if(xx>=0 && xx<w && yy>=0 && yy<h)
                        value=std::max(value,static_cast<uint32_t>(map[yy*w+xx]));
                }
                if(out[k*side*side+cell]!=(hard ? uint32_t(value!=0) : value))
                    throw std::runtime_error("resident result differs from scalar");
            }
    };
    check(false,1,sparse);
    const auto first=resident.tiles_written;
    check(false,1,all);
    if (first!=6 || resident.tiles_written!=first) throw std::runtime_error("unchanged tiles copied again");
    maps[0][w*16+16]=4095;
    ++versions[0][4];
    check(false,1,all);
    if (resident.tiles_written!=first+1) throw std::runtime_error("incremental upload missed changed tile");
    check(true,2,all);  // More disk taps grow the buffer, invalidating both device mirrors.
    check(false,1,all);
    if (resident.tiles_written!=first+1+12) throw std::runtime_error("failed to refill after resize");
    std::cout<<"Resident map matched both modes, partial tiles, edited neighbour and buffer growth.\n";
}
