// SPDX-License-Identifier: AGPL-3.0-or-later
#include "bounded_neighbour.hpp"
#include <iostream>
#include <random>
#include <stdexcept>

struct Offset { int dx, dy; };
struct Site { uint32_t seen = 0; uint16_t occ = 0; };

int main() {
    constexpr int stride = 21, centre = stride*10 + 10;
    std::vector<uint16_t> grid(stride*stride);
    std::vector<Site> sites(stride*stride);
    std::mt19937 rng(19);
    kr::detail::BoundedDisk disk;
    for (int r = 1; r <= 8; ++r) {
        std::vector<Offset> shape;
        for (int y = -r; y <= r; ++y)
            for (int x = -r; x <= r; ++x)
                if (x*x + y*y <= r*r && (x - y) % 3 != 1) shape.push_back({x,y});
        disk.build(shape, stride);
        for (unsigned i = 0; i < disk.shifts.size(); ++i) {
            auto& site = sites[centre + disk.neighbour[i]];
            for (uint16_t rejected : {65534, 65535}) {
                site = {5,rejected};
                if (disk.known_maximum(sites.data()+centre,5) != -1) throw std::runtime_error("invalid bound");
            }
            site = {4,2};
            if (disk.known_maximum(sites.data()+centre,5) != -1) throw std::runtime_error("stale bound");
            if (disk.offsets[i].size()+disk.overlap[i].size()!=shape.size()) throw std::runtime_error("disk coverage");
            for (unsigned round = 0; round < 80; ++round) {
                for (auto& cell : grid) cell = round == 0 ? 0 : rng() % (round + 1);
                uint16_t expected = 0, bound = 0;
                for (auto [x,y] : shape) {
                    const int at = centre + x + stride*y;
                    expected = std::max(expected,grid[at]);
                    bound = std::max(bound,grid[at+disk.neighbour[i]]);
                }
                site = {5,bound};
                uint64_t common_reads = 0;
                if (disk.known_maximum(sites.data()+centre,5)!=static_cast<int>(i) ||
                    disk.bounded_maximum<true>(grid.data()+centre,i,bound,common_reads)!=expected ||
                    common_reads>disk.overlap[i].size()) throw std::runtime_error("wrong bounded maximum");
                uint64_t untouched = 17;
                if (disk.bounded_maximum<false>(grid.data()+centre,i,bound,untouched)!=expected || untouched!=17)
                    throw std::runtime_error("wrong release maximum");
            }
            site = {};
        }
    }
    std::cout << "2,560 bounded maxima and saturated, illegal and stale cache records passed\n";
}
