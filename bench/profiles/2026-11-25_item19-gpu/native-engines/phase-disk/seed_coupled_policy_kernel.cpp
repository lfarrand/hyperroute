// SPDX-License-Identifier: AGPL-3.0-or-later
// Offline replay of trusted archive fixtures with the patched portable kernel.
#include "seed_coupled_policy.hpp"
#include "portable_run.hpp"
#include "astar_heap.hpp"
#include <fstream>
#include <iostream>


static std::vector<uint> read(const char* path) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    file.exceptions(std::ios::badbit | std::ios::failbit);
    const auto length = file.tellg();
    if (length % 4) throw std::runtime_error("unaligned fixture");
    std::vector<uint> values(length / 4);
    file.seekg(0);
    file.read(reinterpret_cast<char*>(values.data()), length);
    return values;
}

int main(int argc, char** argv) {
    if (argc != 5) return 2;
    auto raw = read(argv[2]), bounds = read(argv[3]);
    auto p = reinterpret_cast<const Params*>(raw.data());
    if (std::string_view(argv[1]) != "run") {
        const auto policy = seed_coupled_policy::budget(argv[1]);
        kr::detail::RadixHeap heap;
        for (unsigned i = 0; i < p->nkeys; ++i)
            heap.push((uint64_t(raw[31+2*i]) << 32) | raw[30+2*i]);
        if (p->limited) heap.push((uint64_t(p->floor_hi) << 32) | p->floor_lo);
        auto top = heap.pop();
        auto q = seed_coupled_policy::gather(top, heap, policy.keys);
        for (auto key : q.keys) std::cout << key << ' ';
        std::cout << '\n' << q.floor.has_value() << ' ' << q.floor.value_or(0) << '\n';
        size_t centers = 0;
        auto ids = seed_coupled_policy::directory(p->nx, p->ny, q.keys, policy, false, centers);
        std::sort(ids.begin(), ids.end());
        for (auto t : ids) std::cout << t << ' ';
        return 0;
    }
    auto clean = raw;
    std::vector<PrefixKey> heap(256+11*1024);
    std::vector<uint> out(2+1024*(73+12)+256);
    run_patch(raw.data(), heap.data(), out.data(), bounds.data(), bounds.data());
    uint count = out[0];
    if (count > 480 || out[1] > 6) throw std::runtime_error("invalid kernel result");
    auto prefix = 30 + 2*p->nkeys + 72 + 8*p->nl + 3*p->nspans
                + (2*p->steps+1)*(2*p->steps+1) + p->height/8;
    replay_committed(clean.data(), out.data(), prefix);
    std::ofstream snapshot(argv[4], std::ios::binary);
    snapshot.exceptions(std::ios::badbit | std::ios::failbit);
    snapshot.write(reinterpret_cast<char*>(clean.data()), clean.size()*4);
    std::cout << count << ' ' << out[1] << '\n';
    for (unsigned i = 0; i < count; ++i) {
        const uint *r = out.data()+2+73*i, *probes = out.data()+2+1024*73+12*i;
        if (r[2] > 11 || probes[0] > 11) throw std::runtime_error("invalid kernel row");
        for (unsigned j = 0; j < 7+6*r[2]; ++j) std::cout << r[j] << ' ';
        std::cout << probes[0] << ' ';
        for (unsigned j = 1; j <= probes[0]; ++j) std::cout << probes[j] << ' ';
        std::cout << ((out[2+1024*(73+12)+i/4] >> (8*(i%4))) & 255) << '\n';
    }
}
