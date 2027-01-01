// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once

#include "kr/ipc4761_dfsc_altfit.hpp"
#include "kr/kicad_pcb.hpp"

#include <map>
#include <set>
#include <variant>

namespace kr::dfsc {

// Use KiCad board coordinates (um, Y down). Register each supplier drawing
// to the placed body datum. Include all placement tolerances in the centres.
struct Centre {
    Range x_um{1, 0}, y_um{1, 0};  // Omitted axes have no valid interval.
};
enum class Toe { Left, Right, Up, Down };
struct Foot {
    std::optional<Centre> centre;
    std::optional<Range> width_um, length_um;
    std::optional<Toe> toe;
};
struct Pin {
    std::optional<Centre> centre;
    std::optional<Range> diameter_um, length_um, standoff_um;
};
struct Drawing {
    std::string source_revision;
    std::map<std::string, std::variant<Foot, Pin>> terminals;  // By pad number.
};
struct Assembly {
    KiCadFootprint footprint;  // Actual copper. Use finished round hole diameters.
    std::set<std::string> approved;  // The audit also includes footprint.mpn.
    std::map<std::string, Drawing> drawings;  // Exact MPN, including suffix.
};

struct Wave {
    double thickness_um;
    Range depth_um;  // From the entry face to the lead tip.
    InsertionLimits limits;  // Protrusion from exit face and lead/hole ratio.
};
struct ViaCheck {
    std::string layer;
    Vec2 at;
    ViaSite via{};
    ViaLimits limits{};
};
struct DimensionCheck {
    std::string layer, id;
    Vec2 at;
    Dimensions measured{};
};
struct AuditJob {
    Profile profile{};  // Select one complete row from profiles().
    std::string process_revision;
    std::vector<ViaCheck> vias;
    std::vector<DimensionCheck> dimensions;
    std::vector<PlaneVoid> negative_plane_voids;
    double min_web_um = 0;
    std::optional<double> min_foot_width_um;
    std::optional<Wave> wave;
    std::vector<Assembly> assemblies;
};

struct Witness {
    std::string rule, layer, id;
    Vec2 at;
    std::optional<Vec2> other;
    std::string related, reference, mpn;
    std::map<std::string, double> values;
    AssessmentStatus status = AssessmentStatus::Pass;
    std::vector<std::string> reasons;
};
struct Fit {
    std::string reference, mpn, source_revision;
    AssessmentStatus status;
};
struct AuditReport {
    AssessmentStatus status = AssessmentStatus::Unassessed;
    std::vector<Witness> witnesses;
    std::vector<Fit> alternates;
    std::string json, sha256;  // SHA-256 of the exact JSON bytes.
};

// Invalid job geometry, limits or profile throw std::invalid_argument.
// Missing supplier data produce an unassessed fit. The audit makes no edits.
AuditReport audit_factory(const AuditJob& job);

}  // namespace kr::dfsc
