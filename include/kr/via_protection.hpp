// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// IPC-4761 via protection as KiCad 10 stores it (plan item 267): tenting, covering and
// plugging for each face, capping and filling for the whole via.

#include <cstdint>
#include <string>

namespace kr {

// KiCad stores three states for each feature. FromBoard means that the via states nothing.
enum class ViaFeature : std::uint8_t { FromBoard, Yes, No };

struct ViaProtection {
    ViaFeature tent_front = ViaFeature::FromBoard;
    ViaFeature tent_back = ViaFeature::FromBoard;
    ViaFeature cover_front = ViaFeature::FromBoard;
    ViaFeature cover_back = ViaFeature::FromBoard;
    ViaFeature plug_front = ViaFeature::FromBoard;
    ViaFeature plug_back = ViaFeature::FromBoard;
    ViaFeature capped = ViaFeature::FromBoard;
    ViaFeature filled = ViaFeature::FromBoard;

    bool operator==(const ViaProtection&) const = default;
    bool stated() const { return *this != ViaProtection{}; }
};

// The seven IPC-4761 types. Other is a combination that the standard does not name.
enum class ViaProtectionType : std::uint8_t { None, I, II, III, IV, V, VI, VII, Other };

// Replace each FromBoard value of `via` with the value of `board`.
ViaProtection resolve_via_protection(const ViaProtection& via, const ViaProtection& board);

// Classify a resolved protection. FromBoard counts as No.
ViaProtectionType via_protection_type(const ViaProtection& resolved);
// "none", "I", ... "VII" or "other".
const char* via_protection_type_name(ViaProtectionType type);
// The type name with the IPC-4761 side suffix: -a for one face, -b for both faces.
std::string via_protection_label(const ViaProtection& resolved);

}  // namespace kr
