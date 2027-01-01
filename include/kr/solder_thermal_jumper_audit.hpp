// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/finding_order.hpp"
#include "kr/thermal_solder_specialty.hpp"

#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace kr {

struct Board;

struct SolderContactAudit {
    double nominal_contact_k_w = 7;
    SolderReport best, nominal, worst;
    std::optional<FindingRecord> finding;
};

// Use the finished hole diameter. Set liquidus_c to 217 for SAC305.
// The contact resistances are 4, joint.contact_k_w (default 7) and 12 K/W.
// The finding covers the full range. An empty result means invalid input.
std::optional<SolderContactAudit> audit_sac305(PlatedJoint joint, const std::string& object);

struct AlnJumperRating {
    double body_k_w = 0;
    double interface_k_w = 0;  // One solder joint at each end.
    double capacitance_pf = 0;
    double isolation_v = 0;
};

struct JumperSite {
    std::size_t sink_pad = 0;  // Index in Board::pads.
    double spread_k_w = 0;     // Local resistance from this pad to the sink.
};

struct JumperPerimeter {
    std::size_t hot_pad = 0;
    int ground_net = -1;  // Index in Board::nets.
    int layer = 0;
    std::array<JumperSite, 4> sites;  // Supply one ground pad on each side in any order.
    AlnJumperRating small_0603, wide_0612;
    double sink_c = 0, power_w = 0, bare_k_w = 0, voltage_v = 0;
    double common_k_w = 0;  // All jumpers share this path from the hot pad to its perimeter.
    std::optional<double> max_capacitance_pf = std::nullopt;
};

struct PerimeterCooling {
    JumperLayout layout;
    double hot_c, perimeter_c, bare_heat_w, total_pf;
    // Each entry gives the heat that leaves the perimeter and enters the sink.
    // The order is the same as the order of the bridges in the layout.
    std::vector<double> heat_w;
};

// Compare the bare pad, all subsets of 0603 sites and each single 0612 site.
// Use only sites that can accept either package. Check footprint fit separately.
// The coolest permitted layout is first. Invalid input gives no layouts.
std::vector<PerimeterCooling> advise_aln_perimeter(const Board& board, const JumperPerimeter& model);

}  // namespace kr
