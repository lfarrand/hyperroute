// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// libFuzzer harness for the DSN reader and, for inputs that parse into small boards, the router.
// Build: cmake -S . -B build-fuzz -DCMAKE_CXX_COMPILER=clang++ -DKR_FUZZ=ON && cmake --build build-fuzz
// Run:   build-fuzz/fuzz/fuzz_dsn -max_total_time=300 WORK fuzz/corpus
//        (new inputs are written to the first folder, WORK: keep fuzz/corpus to its seeds.)
// An input that breaks something goes into fuzz/regressions once it is fixed. CI replays that
// folder and the corpus and then runs a fixed number of mutations (the fuzz job in ci.yml).
// Keep such inputs out of fuzz/corpus when they are slow: mutations of the first one, a track
// 25 m from the board, cut the harness from 900 runs a second to under 20.
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "kr/dsn_reader.hpp"
#include "kr/router.hpp"

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    kr::Board b;
    try {
        b = kr::read_dsn(std::string_view(reinterpret_cast<const char*>(data), size));
    } catch (const std::exception&) {
        return 0;
    }
    if (b.pads.size() > 64 || b.nets.size() > 32) return 0;  // keep each run fast
    kr::RouterOptions o;
    o.max_iterations = 2;
    o.max_cells = 1e6;
    o.time_limit_s = 1;
    o.threads = 1;
    try {
        kr::RouteResult r = kr::route_board(b, o);
        (void)kr::verify_routes(b, r, o);
    } catch (const std::exception&) {
    }
    return 0;
}
