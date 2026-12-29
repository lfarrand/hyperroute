// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/library_mech_audit.hpp"

namespace kr {

struct FoldLimits {
    double clearance_mm = 0;
    double resolution_deg = 0.01; // Maximum width of the first contact interval.
    std::size_t max_subdivisions = 4096; // Shared by the full sequence.
};

struct FoldContact {
    double angle_deg;
    MechFace first, second; // Indices in the input assembly.
    double gap_mm; // Negative for penetration.
    MechPoint witness_mm; // Assembly coordinates at angle_deg.
};

struct FoldInterval {
    std::size_t step; // Zero-based sequence index.
    double from_deg, to_deg; // In travel order, including for negative bends.
    std::optional<FoldContact> contact; // Empty for an unresolved interval.
};

enum class FoldStatus { Unknown, Unresolved, Fail, Pass };
struct FoldReport {
    FoldStatus status = FoldStatus::Unknown;
    std::string unknown;
    // Flat pose, then each completed step. Empty entries are clear poses.
    std::vector<std::optional<FoldContact>> poses;
    std::optional<FoldInterval> first;
    std::size_t subdivisions = 0;
};

// Use version 2 of the rigid-flex sidecar. Supply the flat board sections,
// mounted solids and optional enclosure in one assembly. Include hidden parts.
// Check pairs on different regions and each region against the enclosure.
// Contact within the STEP closure tolerance counts as a collision.
FoldReport audit_rigid_flex_folds(const MechAssembly& assembly, std::string_view sidecar,
                                 const FoldLimits& limits = {});

}  // namespace kr
