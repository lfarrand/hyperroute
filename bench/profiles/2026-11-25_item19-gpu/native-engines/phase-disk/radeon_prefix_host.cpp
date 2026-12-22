// SPDX-License-Identifier: AGPL-3.0-or-later
#define NOMINMAX
#include <windows.h>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include "patch_live.hpp"
#include "patch_plane_packet.hpp"

namespace patch_live {
using Clock = std::chrono::steady_clock;
using Run = int (*)(const unsigned*, size_t, size_t, unsigned*, double*);

static Run load() {
    wchar_t executable[32768];
    auto length = GetModuleFileNameW(nullptr, executable, 32768);
    if (!length || length == 32768) throw std::runtime_error("cannot resolve router image");
    auto path = std::filesystem::path(executable).parent_path() / L"hr_prefix_hip.dll";
    HMODULE module = LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    if (!module) throw std::runtime_error("cannot load sibling hr_prefix_hip.dll: "+std::to_string(GetLastError()));
    auto entry = reinterpret_cast<Run>(GetProcAddress(module, "hr_prefix_run"));
    if (!entry) throw std::runtime_error("prefix entry point missing");
    return entry;
}
Batch run(const std::vector<uint32_t>& input) {
    auto begin = Clock::now();
    auto packed = plane_packet::encode(input);
    auto packed_at = Clock::now();
    static Run execute = load();
    std::vector<unsigned> result(2+1024*(73+12));
    double times[6]{};
    if (execute(packed.words.data(), 4*packed.words.size(), 4*input.size(), result.data(), times))
        throw std::runtime_error("Radeon prefix failed");
    Batch batch;
    batch.stop = result[1];
    batch.pops.resize(result[0]);
    for (size_t i=0; i<batch.pops.size(); ++i) {
        auto words = result.data()+2+73*i;
        auto probes = result.data()+2+73*1024+12*i;
        if (words[2]>11 || probes[0]>11) throw std::runtime_error("invalid Radeon offer or probe count");
        std::copy_n(words, 7+6*words[2], batch.pops[i].words.begin());
        std::copy_n(probes, 1+probes[0], batch.pops[i].probes.begin());
    }
    auto done = Clock::now();
    auto us = [](auto a, auto b){ return std::chrono::duration<double,std::micro>(b-a).count(); };
    std::fprintf(stderr,"hr_prefix_cost %u %u %zu %zu %.3f %.3f %.3f %.3f %.3f %.3f %.3f %.3f\n",
                 input[1], input[2], 4*packed.words.size(), 8+4*(73+12)*batch.pops.size(),
                 us(begin,packed_at),times[0],times[1],times[2],times[3],times[4],times[5],us(begin,done));
    std::ofstream out;
    out.exceptions(std::ios::badbit | std::ios::failbit);
    out.open("packet-"+std::to_string(input[1])+"-"+std::to_string(input[2])+".bin", std::ios::binary);
    out.write(reinterpret_cast<const char*>(packed.words.data()), 4*packed.words.size());
    return batch;
}
}
