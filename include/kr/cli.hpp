// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
#include <ostream>
#include <string>
#include <vector>

namespace kr {

// Exit codes
constexpr int kExitOk = 0;         // every connection routed
constexpr int kExitError = 1;      // failure, nothing written
constexpr int kExitPartial = 2;    // session written, some connections unrouted
constexpr int kExitUsage = 64;     // bad command line

int run_cli(const std::vector<std::string>& args, std::ostream& out, std::ostream& err);

}  // namespace kr
