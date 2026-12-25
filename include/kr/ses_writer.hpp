// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
#include <ostream>
#include <string>
#include <vector>

#include "kr/board.hpp"
#include "kr/router.hpp"
#include "kr/swap_contract.hpp"

namespace kr {

// Free-angle copper arc supplied to session serialization (DSN Y-up coordinates, um).
// Specctra .ses has no native arc primitive, so arcs are chorded to kArcChordErrorUm before export.
struct SesArc {
    int net = -1;
    int layer = 0;
    double width = 0.0;
    Vec2 start;
    Vec2 mid;
    Vec2 end;
};

struct SesClearanceCheckResult {
    bool ok = true;
    double worst_source_gap_um = 0.0;
    double worst_output_gap_um = 0.0;
    double required_clearance_um = 0.0;
    std::string reason;
};

// Check whether Specctra .ses coordinate quantization (and arc chording when `arcs` is given)
// breaks a required clearance for any foreign-net copper pair that is legal before serialization.
SesClearanceCheckResult check_ses_clearance_preservation(const Board& board, const RouteResult& result,
                                                       const std::vector<SesArc>* arcs = nullptr);

// Write a Specctra session (.ses) for the routed result. Existing wiring from the
// DSN is re-emitted so a KiCad import keeps it. Via padstacks are copied from the
// DSN library unchanged (through vias only), as KiCad's importer expects.
// Throws std::invalid_argument with code `ses.clearance_broken` if coordinate rounding
// breaks a clearance that holds before serialization.
void write_ses(std::ostream& os, const Board& board, const RouteResult& result, const std::string& session_name,
               const std::string& base_design);

// Write a Specctra session (.ses) that also carries chorded copper arcs. Refuses with
// `ses.clearance_broken` if arc chording or coordinate rounding breaks any clearance.
void write_ses_with_arcs(std::ostream& os, const Board& board, const RouteResult& result,
                         const std::vector<SesArc>& arcs, const std::string& session_name,
                         const std::string& base_design);

// Write a Specctra session (.ses) with an optional (was_is (pins ...)) block for
// accepted pin swaps (plan item 260). When `was_is_moves` has no non-identity moves,
// the output is byte-identical to the 5-argument overload.
void write_ses(std::ostream& os, const Board& board, const RouteResult& result, const std::string& session_name,
               const std::string& base_design, const std::vector<SwapMove>& was_is_moves);

// Quote a Specctra token when needed (spaces, parentheses or empty). Throws
// std::invalid_argument for names containing '"', which a session cannot represent.
std::string ses_token(const std::string& s);

}  // namespace kr
