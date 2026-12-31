// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
#include "kr/protocol_compliance.hpp"
#include <array>
#include <variant>
#include <limits>

namespace kr {
struct LossSpan {
    double length_mm, db_per_in, fixed_db, jitter_ps;
    // Via spans use traversed barrel length and an explicit via loss.
    bool via = false;
    std::string series_ref{};
};
struct EyeBudget {
    double loss_db, jitter_ps;
};
struct Repeater {
    enum class Type { Redriver, Retimer } type;
    EyeBudget input;
    double output_jitter_ps, equalization_db;
    std::string series_ref{};
};
struct DataClamp {
    double operating_v, ceiling_pf;
    std::vector<std::pair<double, double>> cj_v_pf;
};
struct RailClamp {
    double rail_max_v, hold_min_v;
};
struct MixedModePoint {
    double mhz, sdd21_db = std::numeric_limits<double>::quiet_NaN(),
                scd21_db = std::numeric_limits<double>::quiet_NaN();
};
struct DifferentialChoke {
    double max_loss_db, max_conversion_db;
    std::vector<MixedModePoint> samples;
    std::string series_ref{};
};
using ChannelPart = std::variant<LossSpan, Repeater, DataClamp, RailClamp, DifferentialChoke>;
struct ReachModel {
    bool usb4;
    double rate_mbps, launch_jitter_ps;
    EyeBudget port, far_end;
    LossSpan cable;
    std::vector<ChannelPart> ordered_parts;
};
struct EyeCheck {
    std::string endpoint;
    double loss_db, jitter_ps, loss_margin_db, jitter_margin_ps;
};
struct ReachReport {
    std::string status = "unassessed";
    double third_mhz = 0;
    std::vector<double> capacitances_pf;
    std::vector<EyeCheck> eyes;
    std::vector<std::string> issues;
};
// Limit for a homogeneous span with known connector/via allocation.
std::optional<double> passive_reach_mm(double budget_db, double fixed_db, double db_per_in);
ReachReport audit_reach(const ReachModel&);
ReachReport audit_reach(const XSignalMeasurement&, const ReachModel&);

using TrioMatrix = std::array<std::array<double, 3>, 3>;
struct TrioWire {
    std::string name;
    double length_mm, package_ps;
};
struct CphyTrio {
    std::array<TrioWire, 3> wires;
    // Full symmetric positive definite field extraction, including the
    // return. A complete diagonal matrix is valid for isolated conductors.
    TrioMatrix l_ph_mm, c_pf_mm;
    double intra_gap_w, inter_gap_w;
    std::optional<bool> continuous_return;
};
struct TrioReport {
    std::string status = "unassessed";
    std::array<double, 3> pair_ohm{}; // AB, BC, CA
    std::array<std::array<double, 3>, 6> crossings_ps{};
    ChannelMeasurement channel;
    std::vector<std::string> issues;
};
TrioReport extract_trio(const CphyTrio&);
// Both PHY pin functions at each physical pin, in connector order.
// Compare to the declared device pinout, including ground/unused positions.
struct ComboPin {
    std::string dphy, cphy;
    bool operator==(const ComboPin&) const = default;
};
std::string validate_combo(const std::vector<ComboPin>& expected, const std::vector<ComboPin>& wired);
ProtocolComplianceReport check_trio(const CphyTrio&, ProtocolComplianceKit kit, ChannelMeasurement evidence);
} // namespace kr
