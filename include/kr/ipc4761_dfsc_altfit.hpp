// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/geometry.hpp"
#include "kr/via_protection.hpp"

#include <array>
#include <optional>
#include <string>

namespace kr::dfsc {

enum class AssessmentStatus { Unassessed, Pass, Fail };
struct Assessment {
    std::string subject;
    AssessmentStatus status = AssessmentStatus::Unassessed;
    std::vector<std::string> reasons;
};

enum class Protection {
    TypeI_Tented, TypeII_TentedCovered, TypeIII_Plugged, TypeIV_PluggedCovered,
    TypeV_Filled, TypeVI_FilledCovered, TypeVII_FilledCapped_VIPPO
};
struct ViaSite {
    std::string id;
    Protection required;
    ViaProtection resolved;  // Resolve board defaults first.
    // Worst case over all protected faces. Positive overlap covers the hole rim.
    double mask_overlap_um, pad_encroachment_um, surface_deviation_um;
    bool in_pad, paste_over_hole;
};
struct ViaLimits {
    double min_overlap_um, max_encroachment_um, max_deviation_um;
};
Assessment assess_via(const ViaSite&, ViaLimits);

struct Dimensions {
    int ring, trace, space, hole_to_copper, toe, heel, side;  // um
    bool operator==(const Dimensions&) const = default;
};
struct Profile {
    int ipc_class;
    char level;
    int revision;
    std::string provenance;
    Dimensions minimum;
    bool operator==(const Profile&) const = default;
};
// Project screening values, not a certification or a reproduction of standard tables.
// The whole row must match, including source and revision.
const std::array<Profile, 9>& profiles();
Assessment assess_dimensions(const Profile&, std::string id, Dimensions actual);

struct PlaneVoid {
    std::string layer, id;
    Shape outline;  // One solid per distinct void on a negative plane.
};
struct Sliver {
    std::string layer, first, second;
    double web_um;
};
std::vector<Sliver> slivers(const std::vector<PlaneVoid>&, double min_web_um);

struct Insertion {
    double thickness_um, standoff_um, lead_um, diameter_um, finished_hole_um;
};
struct InsertionLimits {
    double min_protrusion_um, max_protrusion_um, min_ratio, max_ratio;
};
Assessment assess_insertion(std::string id, Insertion, InsertionLimits);

struct Range {
    double min, max;
};
struct Alternate {
    std::string mpn;
    std::optional<Range> width, span, length, pin_diameter;
};
struct Bore {
    double diameter_um, thickness_um, standoff_um;
    InsertionLimits limits;
};
// One opposed pair of lands in the terminal frame, with guaranteed copper sizes.
// Surface mount: outside span and foot length. Through hole: centre span and
// lead length from body. Supply worst-case pin diameter (circumscribed if flat).
struct Lands {
    double width_um, length_um, pitch_um;
    std::optional<Bore> bore;
};
std::vector<Assessment> assess_alternates(const Profile&, Lands, const std::vector<Alternate>& approved);

}  // namespace kr::dfsc
