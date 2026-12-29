// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
#include <ostream>
#include <string>
#include <vector>

namespace kr {

// Exit codes
constexpr int kExitOk = 0;         // every connection routed / audit complete-clean
constexpr int kExitError = 1;      // failure, --report lists completed outputs
constexpr int kExitPartial = 2;    // incomplete route or check. --require-complete withholds route files.
constexpr int kExitDrcFailed = 3;  // audit / DRC failure. --require-complete withholds route files.
constexpr int kExitSimulationFailed = 4;  // DC case input or solver failure
constexpr int kExitUsage = 64;     // bad command line

struct Board;
struct Violation;

namespace detail {
// The offline checker fixture uses the same report format as the CLI.
std::string violations_json(const Board& board, const std::vector<Violation>& violations);
}  // namespace detail

// Read-only standalone query. Arguments start with --explain-rule.
int explain_rule_cli(const std::vector<std::string>& args, std::ostream& out, std::ostream& err);

int run_cli(const std::vector<std::string>& args, std::ostream& out, std::ostream& err);

}  // namespace kr
