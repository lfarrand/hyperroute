// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <bit>
#include <cstdint>
#include <fstream>
#include <stdexcept>
#include <vector>

struct Job {
    int w,h,layers,steps,near; bool weighted;
    float via;
    uint32_t expected,trace,edge;
    std::vector<uint32_t> bend,step,seeds,graph,path;
};
inline Job load(const char* path) {
    std::ifstream in(path,std::ios::binary);
    auto read=[&](){uint32_t n;if(!in.read(reinterpret_cast<char*>(&n),4))throw std::runtime_error("short input");return n;};
    auto vec=[&](size_t n){std::vector<uint32_t> a(n);for(auto& v:a)v=read();return a;};
    Job j;
    auto magic=read();j.weighted=magic==0x46574432u; if(!j.weighted && magic!=0x46574431u)throw std::runtime_error("bad magic");
    j.w=read();j.h=read();j.layers=read();read();read();j.via=std::bit_cast<float>(read());
    j.steps=read();j.near=std::bit_cast<int>(read());j.bend=vec(72);j.step=vec(8*j.layers);
    j.seeds=vec(read()*(j.weighted?2:1));j.graph=vec((j.weighted?4:2)*j.w*j.h*j.layers);j.expected=read();j.trace=read();j.edge=read();j.path=vec(read());return j;
}
