// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "kr/em3d_contract.hpp"

namespace kr {

struct KiCadPcb;
struct KiCadSegment;

struct PadCutoutFinding {
    std::string code;
};

// A bare-pad geometry check. Only findings are advisories. A missing measurement is null.
struct PadCutoutCheck {
    Em3dPadRef pad;
    std::string net, layer, reference_layer, reference_net;
    double pad_width_um = 0;
    double trace_width_um = 0;
    std::optional<double> height_um;
    std::optional<double> overhang_um;  // Larger half-difference in X or Y span.
    std::optional<Vec2> offset_um;       // Cutout center minus pad (or shared pair) center.
    std::string unassessed_reason;
    std::vector<PadCutoutFinding> findings;
};

// Use the SI audit's pair map, routed segments (including arc chords) and reference nets.
std::vector<PadCutoutCheck> audit_pad_cutouts(
    const KiCadPcb& pcb, const std::map<std::string, std::string>& mates,
    const std::map<std::string, std::vector<const KiCadSegment*>>& segments,
    const std::set<std::string>& reference_nets);
std::string format_pad_cutouts_json(const std::vector<PadCutoutCheck>& checks,
                                    std::string (*quote)(std::string_view));

struct PadCutoutSample {
    double margin_um = 0;
    std::string package_json;
};

// request.pads selects the two signal pads. Keep the item 558 clip and ports fixed.
// The caller supplies KiCad bytes after a real refill for each requested plane opening.
// Return at most nine packages. Margins must increase on the nm grid from 0 to 500 um.
std::vector<PadCutoutSample> export_pad_cutout_sweep(
    const KiCadPcb& pcb, const Em3dCutout& request, std::string_view reference_net,
    const std::vector<double>& margins_um, const std::function<std::string(Box)>& refill);

}  // namespace kr
