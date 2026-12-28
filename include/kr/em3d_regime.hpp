// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <iosfwd>
#include <string>
#include <string_view>
#include <vector>

namespace kr {

struct KiCadPcb;

// One net, loop or connector per request. See item 565 in ARCHITECTURE.md
// for the input units and calibration rules. No solver runs during triage.
// Incomplete data gives "unknown". Invalid data throws std::invalid_argument.
std::string em3d_regime_report(const KiCadPcb& board, std::string_view request_json,
                               std::string_view format = "text");

int run_sim_triage(const std::vector<std::string>& args, std::istream& input,
                   std::ostream& out, std::ostream& err);

}  // namespace kr
