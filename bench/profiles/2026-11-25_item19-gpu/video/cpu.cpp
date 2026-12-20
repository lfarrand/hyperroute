// SPDX-License-Identifier: AGPL-3.0-or-later
// Time the production heuristic on the same materialized costs as the GPU.
#include "heuristic.hpp"
#include <chrono>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>

using Clock = std::chrono::steady_clock;
int main(int argc, char** argv) {
    if (argc != 2) return 2;
    std::ifstream in(argv[1], std::ios::binary);
    in.exceptions(std::ios::badbit | std::ios::failbit);
    uint32_t header[10];
    in.read(reinterpret_cast<char*>(header), sizeof(header));
    const int w = header[0], h = header[1], layers = header[2];
    const int plane = w*h, n = plane*layers;
    std::vector<std::array<float,8>> steps(layers);
    in.read(reinterpret_cast<char*>(steps.data()), layers*sizeof(steps[0]));
    struct Site { float pass, via; uint32_t flags; };
    std::vector<Site> sites(n);
    std::vector<uint32_t> expected(n), field(n);
    std::vector<int> goals, sources;
    for (int i=0; i<n; ++i) {
        in.read(reinterpret_cast<char*>(&sites[i]), sizeof(Site));
        in.read(reinterpret_cast<char*>(&expected[i]), 4);
        if (sites[i].flags & 256u) sources.push_back(i);
        if (sites[i].flags & 512u) goals.push_back(i);
    }
    kr::detail::FineBackwardHeuristic cpu;
    cpu.init(layers,w,h);
    auto decode = [&](int u,int& l,int& x,int& y) { l=u/plane; x=u%w; y=u/ w%h; };
    std::cout << "ready" << std::endl;
    for (std::string cmd; std::getline(std::cin,cmd) && cmd=="run";) {
        long long expanded = 0;
        auto start = Clock::now();
        bool ok = cpu.build(goals,sources,0,0,w-1,h-1,header[3],header[4],1,16,steps,decode,
            [&](int u,int,int,int) { return sites[u].pass; },
            [&](int v,int d,int,int,int,int,int,int) { return (sites[v].flags & (1u<<d))!=0; },
            [&](int u,int,int,int) { return sites[u].via; },expanded,250000);
        auto built = Clock::now();
        for (int i=0; i<n; ++i)
            field[i] = std::bit_cast<uint32_t>(cpu.lookup(i/plane,i%w,i/w%h));
        auto end = Clock::now();
        if (field!=expected || expanded!=header[5] || ok!=bool(header[6]) || cpu.exhausted()!=bool(header[7]))
            throw std::runtime_error("CPU replay differs from live capture");
        std::cout << std::chrono::duration<double,std::milli>(built-start).count() << ' '
                  << std::chrono::duration<double,std::milli>(end-start).count() << std::endl;
    }
}
