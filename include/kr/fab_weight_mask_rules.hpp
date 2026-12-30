// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/fab_profile_audit.hpp"

namespace kr {

struct FabWeightMaskOptions {
    std::optional<double> copper_weight_oz;  // Only supplies missing foil thickness.
};

enum class FabMargin { Unknown, Fail, Warning, Pass };

struct FabThreshold {
    std::optional<double> minimum_um;
    std::optional<double> recommended_um;
    FabMargin evaluate(double measured_um) const;
    // Only a confirmed minimum can have a preferred value.
    double preferred_um() const;
};

// Board-wide hole limits do not depend on the foil or mask.
struct FabHoleMargins {
    FabThreshold pth_outer, via_ring;
};

FabHoleMargins fab_hole_margins(const FabCapabilityProfile& profile);

// An absent threshold has no published row for this combination.
struct FabLayerRules {
    std::string layer;
    std::optional<double> copper_weight_oz;
    bool supplied = false;
    std::string mask_color;
    FabThreshold width, spacing, pth_ring, mask_bridge;
    std::string_view source, date;
    bool mask_required = false;
};

FabLayerRules fab_layer_rules(std::string_view profile, std::string_view layer,
                              std::optional<double> copper_weight_oz, std::string_view mask_color = {});

struct FabWeightMaskAudit {
    std::vector<FabLayerRules> layers;
    FabHoleMargins holes;
    std::vector<FabLimitFinding> warnings;
    std::vector<FabLimitFinding> mask_findings;
    FabLayerRules* find(std::string_view layer);
};

FabWeightMaskAudit select_fab_weight_mask_rules(const KiCadPcb& pcb, std::string_view profile,
                                                const FabWeightMaskOptions& options = {});

// The hygiene pass supplies the distances between generated openings on each face.
FabProfileAuditReport audit_weighted_fab_profile(const KiCadPcb& pcb, FabCapabilityProfile profile,
                                                 FabWeightMaskAudit& audit);
std::string format_fab_weight_mask_json(const FabWeightMaskAudit& audit,
                                       std::string (*quote)(std::string_view));

struct Board;
struct RouterOptions;
struct RouteResult;

// Keep the first pass as fixed copper when the minimum permits a retry.
RouteResult route_with_fab_margins(const Board& board, const KiCadPcb& pcb, const RouterOptions& options,
                                   const FabCapabilityProfile& profile);

}  // namespace kr
