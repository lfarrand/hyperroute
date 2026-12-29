// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/harness_cut_list.hpp"

#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>

#ifdef _WIN32
#include <cstdio>
#include <fcntl.h>
#include <io.h>
#endif

namespace {
std::string read_input(const char* path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) throw std::runtime_error(std::string("Cannot open ") + path);
    return std::string(std::istreambuf_iterator<char>(file), {});
}
}  // namespace

int main(int argc, char** argv) {
    if (argc != 4 || (std::string_view(argv[3]) != "json" && std::string_view(argv[3]) != "csv")) {
        std::cerr << "Usage: kr_harness_cut_list cable.json bundle.json json|csv\n";
        return 2;
    }
    try {
        const auto list = kr::harness_cut_list(read_input(argv[1]), read_input(argv[2]));
#ifdef _WIN32
        _setmode(_fileno(stdout), _O_BINARY);
#endif
        std::cout << (std::string_view(argv[3]) == "json" ? list.json : list.csv) << std::flush;
        if (!std::cout) throw std::runtime_error("Cannot write the cut list");
    } catch (const std::exception& e) {
        std::cerr << "kr_harness_cut_list: " << e.what() << '\n';
        return 2;
    }
}
