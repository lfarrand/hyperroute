// SPDX-License-Identifier: AGPL-3.0-or-later
#include <algorithm>
#include <bit>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <vector>
using uint=uint32_t;
using std::isfinite;
using std::max;
using std::min;
#define __global__
#define __device__
#define __syncthreads() ((void)0)
uint __float_as_uint(float v) {return std::bit_cast<uint>(v);}
float __uint_as_float(uint v) {return std::bit_cast<float>(v);}
struct { uint x; } threadIdx,blockIdx;
namespace original {
#include "serial.hpp"
}
namespace wave {
#include "prefix_search.hip.hpp"
}
std::vector<uint> words(const char* filename) {
    std::ifstream in(filename,std::ios::ate|std::ios::binary);
    assert(in && in.tellg()>=0 && in.tellg()%4==0);
    std::vector<uint> v(static_cast<size_t>(in.tellg())/4);
    in.seekg(0);
    in.read(reinterpret_cast<char*>(v.data()),4*v.size());
    assert(in);
    return v;
}
int main(int argc,char** argv) {
    assert(argc==3);
    auto raw=words(argv[1]), expected=words(argv[2]), serial=raw;
    std::vector<unsigned long long> heap(1024+11*1024), previous(heap);
    std::vector<uint> result(2+1024*(73+12)), baseline(result);
    original::run_patch(serial.data(),previous.data(),baseline.data());
    wave::WaveOwner owner{};
    wave::WaveProposal pending[32];
    wave::start_waves(raw.data(),heap.data(),&owner);
    while (!owner.done) {
        wave::select_keys(owner);
        for (uint i=0;i<owner.count;++i) wave::price_key(owner,i,pending[i]);
        wave::commit_wave(owner,pending,result.data());
        assert(owner.batches<=32768);
    }
    assert(serial==raw && previous==heap && result[0]==baseline[0] && result[1]==baseline[1]);
    std::vector<uint> compact{result[0],result[1]};
    for (uint i=0;i<result[0];++i) {
        uint row=2+73*i, probes=2+73*1024+12*i, size=7+6*result[row+2];
        compact.insert(compact.end(),result.begin()+row,result.begin()+row+size);
        assert(std::equal(result.begin()+probes,result.begin()+probes+1+result[probes],baseline.begin()+probes));
    }
    assert(compact==expected);
    std::cout<<owner.batches<<" "<<owner.proposals<<" "<<owner.retired<<" "<<owner.committed<<" "
             <<owner.preempted<<" "<<owner.labels<<" "<<owner.sites<<" "<<owner.validity<<" "<<owner.stale<<"\n";
}
