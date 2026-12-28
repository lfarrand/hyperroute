// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <iostream>
#include <string>
#include <vector>

#include "kr/cli.hpp"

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
#ifdef _WIN32
    // The narrow CRT argument can lose characters in viewer, replay and triage paths.
    // Keep the existing encoding of every other option.
    const bool triage = !args.empty() && (args.front() == "--sim-triage" ||
        (args.size() >= 3 && args.front() == "--pcb-in" && args[2] == "--sim-triage"));
    for (int i = 1; i + 1 < argc; ++i) {
        if (!triage && args[i - 1] != "--live-board" && args[i - 1] != "--conflict-replay") continue;
        int count = 0;
        auto** wide = CommandLineToArgvW(GetCommandLineW(), &count);
        if (!wide || count != argc) {
            if (wide) LocalFree(wide);
            std::cerr << "Cannot read the file name.\n";
            return kr::kExitUsage;
        }
        const auto convert = [&](int index) {
            const auto bytes = std::filesystem::path(wide[index + 1]).u8string();
            args[index].assign(bytes.begin(), bytes.end());
        };
        convert(i);
        if (triage && args.size() >= 4) convert(3);
        LocalFree(wide);
        break;
    }
#endif
    return kr::run_cli(args, std::cout, std::cerr);
}
