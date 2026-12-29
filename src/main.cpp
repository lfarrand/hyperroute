// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <iostream>
#include <string>
#include <vector>

#include "kr/cli.hpp"

#ifdef _WIN32
#include <clocale>
#include <filesystem>
#include <memory>
#include <windows.h>
#include <shellapi.h>
#endif

#ifdef KR_MIMALLOC
// Build option KR_MIMALLOC (plan item 32): this one translation unit replaces the program's
// operator new and delete with mimalloc's. MIMALLOC_VERBOSE=1 in the environment shows it.
#include <mimalloc-new-delete.h>
#endif

int main(int argc, char** argv) {
    std::vector<std::string> args;
#ifdef _WIN32
    int count = 0;
    const std::unique_ptr<wchar_t*[], decltype(&LocalFree)> wide(
        CommandLineToArgvW(GetCommandLineW(), &count), &LocalFree);
    if (wide) {
        // Narrow file streams must interpret these bytes the same way. Leave
        // numeric formatting and parsing in the C locale.
        if (!std::setlocale(LC_CTYPE, ".UTF8")) {
            std::cerr << "Cannot select UTF-8 for command-line paths.\n";
            return kr::kExitUsage;
        }
        for (int i = 1; i < count; ++i) {
            const auto bytes = std::filesystem::path(wide[i]).u8string();
            args.emplace_back(bytes.begin(), bytes.end());
        }
    } else
#endif
    {
        args.assign(argv + 1, argv + argc);
    }
    if (!args.empty() && args.front() == "--explain-rule")
        return kr::explain_rule_cli(args, std::cout, std::cerr);
    return kr::run_cli(args, std::cout, std::cerr);
}
