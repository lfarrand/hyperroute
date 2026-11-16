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

// Quote a Specctra token when needed (spaces, parentheses, quotes or empty).
std::string ses_token(const std::string& s);

}  // namespace kr
