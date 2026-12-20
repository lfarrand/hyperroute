// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
#include <ostream>
#include <string>

#include "kr/board.hpp"
#include "kr/router.hpp"

namespace kr {

// Write a Specctra session (.ses) for the routed result. Existing wiring from the
// DSN is re-emitted so a KiCad import keeps it. Via padstacks are copied from the
// DSN library unchanged (through vias only), as KiCad's importer expects.
void write_ses(std::ostream& os, const Board& board, const RouteResult& result, const std::string& session_name,
               const std::string& base_design);

// Quote a Specctra token when needed (spaces, parentheses or empty). Throws
// std::invalid_argument for names containing '"', which a session cannot represent.
std::string ses_token(const std::string& s);

}  // namespace kr
