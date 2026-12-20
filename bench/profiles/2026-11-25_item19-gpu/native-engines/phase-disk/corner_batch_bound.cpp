// SPDX-License-Identifier: AGPL-3.0-or-later
// Read the video HRD1 trace and find minimum consecutive batch counts under optimistic offers.
#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <iostream>
#include <limits>
#include <string>
#include <stdexcept>
#include <vector>

using Word = std::uint32_t;
constexpr Word infinity = std::numeric_limits<Word>::max();

template<class T>
void read(T* dst, std::size_t count) {
    if (!std::cin.read(reinterpret_cast<char*>(dst), count * sizeof(T)))
        throw std::runtime_error("truncated HRD1 stream");
}

struct Corner {
    Word vertex, distance_bits;
};
static_assert(sizeof(Corner) == 8);

struct Grid {
    int nx, ny, layers, vx, vy, plane;
    Grid(int x, int y, int l)
        : nx(x), ny(y), layers(l), vx((x+3)/4+1), vy((y+3)/4+1), plane(vx*vy) {}
};

struct Batches {
    unsigned count = 0, largest = 0, singletons = 0, full = 0;
};

Batches partition(const Grid& grid, Word no_tracks, const std::vector<int>& seeds,
                  const std::vector<Corner>& pops, unsigned width) {
    std::vector<Word> offered(grid.plane*grid.layers, infinity);
    for (int seed : seeds) offered[seed] = 0;
    Batches result;
    for (std::size_t begin = 0; begin < pops.size();) {
        auto end = begin;
        while (end < pops.size() && end-begin < width && offered[pops[end].vertex] <= pops[end].distance_bits)
            ++end;
        if (end == begin) throw std::runtime_error("no seed or earlier admissible producer");
        const unsigned size = static_cast<unsigned>(end-begin);
        ++result.count;
        result.largest = std::max(result.largest, size);
        result.singletons += size == 1;
        result.full += size == width;
        // A settled producer may supply any nonnegative edge weight. Retain even obsolete offers.
        for (auto i = begin; i < end; ++i) {
            const auto [vertex, bits] = pops[i];
            int l = vertex / grid.plane, local = vertex % grid.plane;
            auto offer = [&](int to) { offered[to] = std::min(offered[to], bits); };
            if (!(no_tracks & (1u << l))) {
                int x = local % grid.vx, y = local / grid.vx;
                for (int dy = std::max(-y,-1); dy <= std::min(grid.vy-1-y,1); ++dy)
                    for (int dx = std::max(-x,-1); dx <= std::min(grid.vx-1-x,1); ++dx)
                        if (dx || dy) offer(static_cast<int>(vertex) + dy*grid.vx + dx);
            }
            for (int dest = 0; dest < grid.layers; ++dest)
                if (dest != l) offer(dest*grid.plane + local);
        }
        begin = end;
    }
    return result;
}

int main(int argc, char** argv) try {
    static_assert(std::endian::native == std::endian::little);
    if (argc != 4) return 2;
    int nx = std::stoi(argv[1]), ny = std::stoi(argv[2]), layers = std::stoi(argv[3]);
    if (nx != 3445 || ny != 1181 || layers != 4)
        throw std::runtime_error("requires the pinned video grid");
    Grid grid(nx,ny,layers);
    while (std::cin.peek() != std::char_traits<char>::eof()) {
        std::array<char,4> magic;
        read(magic.data(),4);
        if (magic != std::array{'H','R','D','1'}) throw std::runtime_error("invalid magic");
        std::array<Word,10> header;
        std::array<std::uint64_t,4> context;
        read(header.data(),header.size());
        read(context.data(),context.size());
        std::vector<Word> goals(header[8]), sources(header[9]);
        read(goals.data(),goals.size());
        read(sources.data(),sources.size());
        std::array<Word,3> stop;
        read(stop.data(),stop.size());
        std::vector<Corner> pops(stop[0]);
        read(pops.data(),pops.size());
        std::vector<int> seeds;
        for (auto g : goals) {
            Word x = g % grid.nx, y = g / grid.nx % grid.ny, l = g / grid.nx / grid.ny;
            if (l >= static_cast<Word>(grid.layers)) throw std::runtime_error("invalid goal");
            if (x < header[1] || y < header[2] || x > header[3] || y > header[4]) continue;
            int base = l*grid.plane + (y/4)*grid.vx + x/4;
            for (int offset : {0,1,grid.vx,grid.vx+1}) seeds.push_back(base+offset);
        }
        for (auto p : pops)
            if (p.vertex >= static_cast<Word>(grid.plane*grid.layers) || p.distance_bits >= 0x7f800000u)
                throw std::runtime_error("invalid settled corner");
        std::cout << pops.size();
        for (Word width : {32u,infinity}) {
            Batches b = partition(grid,header[5],seeds,pops,width);
            std::cout << ',' << b.count << ',' << b.largest << ',' << b.singletons << ',' << b.full;
        }
        std::cout << '\n';
    }
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
