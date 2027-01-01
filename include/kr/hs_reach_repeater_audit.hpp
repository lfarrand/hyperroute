// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/hs_channel_reach_cphy.hpp"
#include "kr/xsignal.hpp"

#include <map>
#include <optional>
#include <string>
#include <vector>

namespace kr {

// Use the sum of the conductor and dielectric losses at Nyquist.
struct HsTraceLoss {
    double db_per_in = 0, jitter_ps_per_mm = 0;
};

struct HsReachRules {
    bool usb4 = false;
    double rate_mbps = 0;
    double launch_jitter_ps = 0;
    EyeBudget port{}, far_end{};
    std::optional<LossSpan> cable; // Supply an explicit zero for a lossless cable.
    std::map<std::string, HsTraceLoss> layers;
    double via_loss_db = 0, via_jitter_ps = 0; // Per traversed barrel.

    // Supply one model per series part in path order. Set each series_ref.
    // Use a zero-length LossSpan for a passive part. Use the same dB limit
    // for absolute conversion and the ratio of S_cd21 to S_dd21.
    std::vector<ChannelPart> series;
    // Use REF-PIN for each fitted shunt on the data path.
    std::map<std::string, DataClamp> data_clamps;
    // Supply the worst case for each snapback device on a power rail.
    std::map<std::string, RailClamp> rail_clamps;
};

struct HsEyeLocation {
    std::string clock_source, receiver;
    bool operator==(const HsEyeLocation&) const = default;
};

struct HsReachReport {
    ReachReport channel;
    std::vector<HsEyeLocation> locations; // Same order as channel.eyes.
    std::vector<std::string> data_pins;   // Same order as channel.capacitances_pf.
    std::string refusal;
};

// Item 801. Measure one lane from the source to the port. The cable starts
// at the port. Only a channel with status "pass" meets all the limits.
HsReachReport audit_hs_reach(const KiCadPcb& pcb, const XSignalSpec& path, const HsReachRules& rules);

} // namespace kr
