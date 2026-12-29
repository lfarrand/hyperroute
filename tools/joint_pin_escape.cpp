// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "joint_pin_escape.hpp"

#include <charconv>
#include <iostream>
#include <string_view>
#ifdef _WIN32
#include <cstdio>
#include <fcntl.h>
#include <io.h>
#endif

int main(int argc, char** argv) {
    const std::string_view arg(argc == 2 ? argv[1] : "");
    const auto end = arg.data() + arg.size();
    int threads = 0;
    const auto parsed = std::from_chars(arg.data(), end, threads);
    if (parsed.ec != std::errc{} || parsed.ptr != end) {
        std::cerr << "Usage: kr_joint_pin_escape THREADS > results.json\n";
        return 64;
    }
    try {
        using namespace kr::joint_pin_escape;
#ifdef _WIN32
        // Keep redirected records byte-identical to the LF file on every host.
        if (_setmode(_fileno(stdout), _O_BINARY) == -1) throw std::runtime_error("Cannot set binary output");
#endif
        std::cout << results_json(compare(threads));
        return std::cout.flush() ? 0 : 1;
    } catch (const std::exception& e) {
        std::cerr << "Pin escape comparison failed. " << e.what() << '\n';
        return 1;
    }
}
