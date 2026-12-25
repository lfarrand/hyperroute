// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Exact integer-geometry check of saved KiCad zone fills before DC and other
// fill-dependent calculations (plan item 325).

#include <string>
#include <vector>

#include "kr/geometry.hpp"
#include "kr/kicad_pcb.hpp"

namespace kr {

struct ThermalDcBoard;

// Statement of what this check cannot detect, written into every JSON report.
inline constexpr const char* kZoneFillCheckLimitation =
    "This check detects only missing fills and saved fills that touch or overlap copper of "
    "another net. It cannot detect a fill that is too small, retracted, or missing copper "
    "after a removed obstacle, or a change to zone clearance or thermal settings. Refill "
    "all zones in KiCad after any board edit.";

struct MissingZoneFill {
    std::string zone_name;
    std::string zone_uuid;
    std::string net;
    std::string layer;
};

struct StaleZoneFill {
    std::string zone_name;
    std::string zone_uuid;
    std::string net;
    std::string layer;
    std::string other_object;
    std::string other_kind;  // "track", "arc", "via", "pad", "zone"
    std::string other_net;
    Vec2 location_um;
};

struct ZoneFillCheckReport {
    bool ok = true;  // false when at least one old/stale fill is found
    int zones_checked = 0;
    int fills_checked = 0;
    std::vector<std::string> nets_checked;
    std::vector<MissingZoneFill> missing_fills;
    std::vector<StaleZoneFill> stale_fills;
    std::string limitation = kZoneFillCheckLimitation;

    bool has_warnings() const { return !missing_fills.empty(); }
    bool has_stale_fills() const { return !stale_fills.empty(); }

    // ASD-STE100 warning lines (one per missing fill layer).
    std::vector<std::string> warning_messages() const;
    // ASD-STE100 refusal text naming the zone, layer, other object, and KiCad refill action.
    std::string refusal_message() const;
    // ASD-STE100 missing-fill text appended to "no copper path" failures.
    std::string missing_fill_message() const;
    // Deterministic locale-independent JSON object.
    std::string to_json() const;
};

// Check saved fills of non-keepout copper zones in `pcb` using exact integer geometry.
// When `nets` is empty, checks all non-keepout copper zones; otherwise checks only zones
// whose net is in `nets`.
ZoneFillCheckReport check_zone_fills(const KiCadPcb& pcb,
                                     const std::vector<std::string>& nets = {});

// Overload for synthetic ThermalDcBoard inputs without a source KiCadPcb.
ZoneFillCheckReport check_zone_fills(const ThermalDcBoard& board,
                                     const std::vector<std::string>& nets = {});

}  // namespace kr
