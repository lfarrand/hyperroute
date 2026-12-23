// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Internal: the exact pad copper of the board verifier (audit_report.cpp), the Edge.Cuts curves of
// the inside corner check (board_audit.cpp) and the fabrication limit checks that use both.

#include <map>
#include <optional>
#include <vector>

#include "kr/fab_profile_audit.hpp"
#include "kr/geometry.hpp"
#include "kr/kicad_pcb.hpp"

namespace kr::detail {

struct ExactPadGeom {
    const KiCadPad* pad = nullptr;
    std::vector<Shape> shapes;
    Box bbox;
    bool unverified = false;
};
std::map<const KiCadPad*, ExactPadGeom> exact_pad_geometry(const KiCadPcb& pcb);

// A line, or an arc through `mid`.
struct BoardEdge {
    Vec2 a, b;
    std::optional<Vec2> mid;
};
// `skipped` gets the box of each Edge.Cuts shape that the reader does not support. The box is empty if it is not known.
std::vector<BoardEdge> board_edges(const KiCadPcb& pcb, std::vector<Box>& skipped);

inline constexpr const char* kNoRingLimit = "The source of the profile gives no ring limit for a board with 1 copper layer";
// Compare track width, copper spacing, via ring and edge distance with the profile (plan item 329).
void check_board_copper_limits(const KiCadPcb& pcb, const FabCapabilityProfile& profile, FabProfileAuditReport& report);

}  // namespace kr::detail
