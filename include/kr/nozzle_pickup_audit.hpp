// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/pick_and_place_audit.hpp"

#include <string_view>

namespace kr {

struct NozzlePickupFinding {
    std::string reference, object_id, package;
    std::size_t row = 0;
    std::string status = "unassessed", reason;
    std::optional<Vec2> pickup_um, pad_center_um;  // Unflipped package frame, Y down.
    std::optional<double> margin_um;               // Zero permits exact contact.
};

struct NozzlePickupReport {
    std::string status = "unassessed", reason;
    std::string variant, position_profile, csv_sha256, profiles_sha256;
    std::vector<NozzlePickupFinding> findings;
};

// Key the JSON object by the full package name from the fitted variant.
// Each package needs flat_um, excluded_um, radius_um, tolerance_um and
// machine_offset_um. See the example in docs/ARCHITECTURE.md.
NozzlePickupReport audit_nozzle_pickup(const KiCadPcb& pcb, const AssemblyVariantReport& assembly,
                                      const PickAndPlaceOptions& positions, std::string_view profiles_json);
std::string format_nozzle_pickup_json(const NozzlePickupReport& report);

}  // namespace kr
