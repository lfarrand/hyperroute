// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
#include "kr/stackup_dispersion.hpp"
#include "kr/kicad_pcb.hpp"
#include <set>

namespace kr {
enum class AssessmentStatus { Unknown, Pass, Fail };
struct StackupZProfile {
    StackupRegion region;
    // The supplier verified each listed foil thickness and all its plies.
    // Elevations start at the outer surface of the first foil.
    std::set<std::string> verified_layers;
};
// A file supplies geometry, never verification. Missing dimensions stay
// missing and are reported by assess_z_clearance.
StackupZProfile stackup_z_profile(const KiCadPcb &, std::set<std::string> verified_layers);

struct ZCopper {
    std::string id, net, layer;
    Shape shape; // native micrometres, or a swept circular arc below
    std::optional<KiCadArc> arc = {};
    std::string end_layer = {}; // nonempty for a barrel, top to bottom
    double potential_v = 0;
    std::int64_t top_cut_nm = 0, bottom_cut_nm = 0;
    bool cuts_verified = false;
    std::string missing_input = {};
};
struct VerifiedBackdrill {
    std::int64_t top_nm = 0, bottom_nm = 0;
};
// Use the actual plated outer diameter. Pad lands on individual foils can
// be supplied separately when their diameters exceed the barrel diameter.
ZCopper z_barrel(const KiCadVia &, double outer_um, double potential_v, std::optional<VerifiedBackdrill> cuts = {});

struct ZRule {
    double clearance_mm, dielectric_kv_per_mm;
};
struct ZWitness {
    std::int64_t x, y, z;
    bool operator==(const ZWitness &) const = default;
};
struct ZFinding {
    std::string net_a, net_b, layer_a, layer_b, id_a, id_b;
    double dz_um, dist_3d_um, overlap_area_mm2, required_clearance_um;
    double required_dielectric_kv_per_mm, applied_field_kv_per_mm;
    ZWitness witness_a_xyz_nm, witness_b_xyz_nm;
    bool clearance_failed, dielectric_failed;
    bool operator==(const ZFinding &) const = default;
};
struct ZAssessment {
    AssessmentStatus status = AssessmentStatus::Unknown;
    std::vector<std::string> diagnostics;
    std::vector<ZFinding> findings;
    std::string canonical() const;
    std::string sha256() const;
};
// The dielectric field is the voltage difference divided by the dielectric
// path length. Foil thickness earns no dielectric credit.
ZAssessment assess_z_clearance(const StackupZProfile &, std::vector<ZCopper> copper, ZRule, unsigned threads = 1);
} // namespace kr
