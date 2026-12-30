// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/version.hpp"
#include <cstdio>
#include <string_view>
#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif
#include "kr/multiboard.hpp"

#include <iostream>
#include <iterator>

int main(int argc, char** argv) {
    constexpr auto usage = "Usage: kr_multiboard < input\nRead one multi-board JSON manifest from stdin. Write the audit to stdout.\n";
    if (argc == 2 && std::string_view(argv[1]) == "--version") {
        std::cout << "kr_multiboard " KR_VERSION "\n";
        return 0;
    }
    if (argc == 2 && std::string_view(argv[1]) == "--help") {
        std::cout << usage;
        return 0;
    }
#ifdef _WIN32
    const bool interactive = _isatty(_fileno(stdin)) != 0;
#else
    const bool interactive = isatty(STDIN_FILENO) != 0;
#endif
    if (argc != 1 || interactive) {
        std::cerr << usage;
        return 2;
    }
    const std::string input(std::istreambuf_iterator<char>(std::cin), {});
    std::cout << kr::audit_multiboard(input) << '\n';
}
