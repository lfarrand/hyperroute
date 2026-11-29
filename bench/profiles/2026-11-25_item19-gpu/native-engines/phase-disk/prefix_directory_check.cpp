// SPDX-License-Identifier: AGPL-3.0-or-later
#include <algorithm>
#include <bit>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <vector>

using uint = uint32_t;
using std::isfinite;
using std::min;
using std::max;
#define __global__
#define __device__
#define __shared__
uint __float_as_uint(float v) { return std::bit_cast<uint>(v); }
float __uint_as_float(uint v) { return std::bit_cast<float>(v); }
struct { unsigned x; } threadIdx, blockIdx;

struct Counts {
    uint64_t writable = 0, halo = 0, binary_steps = 0, direct = 0;
};
Counts calls;
unsigned limit;
int directory_area;
namespace baseline {
#include "baseline.hpp"
}
namespace candidate {
#include "candidate.hpp"
}

std::vector<uint> read_words(const char* filename) {
    std::ifstream in(filename, std::ios::binary | std::ios::ate);
    assert(in && in.tellg() >= 0 && in.tellg() % 4 == 0);
    std::vector<uint> words(static_cast<size_t>(in.tellg()) / 4);
    in.seekg(0);
    in.read(reinterpret_cast<char*>(words.data()), 4 * words.size());
    assert(in);
    return words;
}

int main(int argc, char** argv) {
    assert(argc == 4);
    limit = unsigned(std::stoi(argv[3]));
    assert(limit == 128 || limit == 1024);
    auto raw = read_words(argv[1]), alternative = raw;
    auto expected = read_words(argv[2]);
    std::vector<uint> original(2+1024*(73+12)), replacement(original);
    std::vector<unsigned long long> heap(1024+11*1024), other_heap(heap);
    baseline::run_patch(raw.data(), heap.data(), original.data());
    Counts before = calls;
    calls = {};
    candidate::run_patch(alternative.data(), other_heap.data(), replacement.data());
    assert(alternative == raw && other_heap == heap && replacement == original);
    assert(calls.writable == before.writable && calls.halo == before.halo);
    std::vector<uint> committed{replacement[0], replacement[1]};
    for (unsigned i = 0; i < replacement[0]; ++i) {
        const uint* row = replacement.data()+2+73*i;
        assert(row[2] <= 11);
        committed.insert(committed.end(), row, row+7+6*row[2]);
    }
    assert(committed == expected);
    std::cout << directory_area << ' ' << replacement[0] << ' ' << before.writable << ' '
              << before.halo << ' ' << before.binary_steps << ' ' << calls.binary_steps
              << ' ' << calls.direct << '\n';
}
