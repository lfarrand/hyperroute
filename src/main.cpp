// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <iostream>
#include <string>
#include <vector>

#include "kr/cli.hpp"
#include "kr/em3d_regime.hpp"

#ifdef _WIN32
#include <filesystem>
#include <windows.h>
#include <shellapi.h>
#endif

#ifdef KR_MIMALLOC
// Build option KR_MIMALLOC (plan item 32): this one translation unit replaces the program's
// operator new and delete with mimalloc's. MIMALLOC_VERBOSE=1 in the environment shows it.
#include <mimalloc-new-delete.h>
#endif

int main(int argc, char** argv) {
    std::vector<std::string> args(argv + 1, argv + argc);
    if (!args.empty() && args.front() == "--sim-triage")
        return kr::run_sim_triage(args, std::cin, std::cout, std::cerr);
#ifdef _WIN32
    // The narrow CRT argument can lose characters before the viewer sees it.
    // Keep the existing encoding of every other option.
    for (int i = 1; i + 1 < argc; ++i) {
        if (args[i - 1] != "--live-board") continue;
        int count = 0;
        auto** wide = CommandLineToArgvW(GetCommandLineW(), &count);
        if (!wide || count != argc) {
            if (wide) LocalFree(wide);
            std::cerr << "Cannot read the board file name.\n";
            return kr::kExitUsage;
        }
        const auto bytes = std::filesystem::path(wide[i + 1]).u8string();
        LocalFree(wide);
        args[i].assign(bytes.begin(), bytes.end());
        break;
    }
#endif
    return kr::run_cli(args, std::cout, std::cerr);
}
