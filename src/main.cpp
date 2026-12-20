// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <iostream>
#include <string>
#include <vector>

#include "kr/cli.hpp"

#ifdef KR_MIMALLOC
// Build option KR_MIMALLOC (plan item 32): this one translation unit replaces the program's
// operator new and delete with mimalloc's. MIMALLOC_VERBOSE=1 in the environment shows it.
#include <mimalloc-new-delete.h>
#endif

int main(int argc, char** argv) {
    std::vector<std::string> args(argv + 1, argv + argc);
    return kr::run_cli(args, std::cout, std::cerr);
}
