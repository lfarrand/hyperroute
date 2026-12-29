// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace kr {

struct KiCadPcb;

enum class Msl { Unknown, M1, M2, M2A, M3, M4, M5, M5A, M6 };
enum class ReflowAlloy { SAC305, SnBi, SnPb };
enum class ReflowStage { Bottom, Top, WaveSelective };
// Verified attests to the moisture barrier bag, desiccant, humidity indicator
// and (levels 2A through 5A) supplier drying before packing.
enum class DryPack { Unknown, Verified, Wet };

struct ReflowProfile {
    ReflowAlloy alloy = ReflowAlloy::SAC305;
    double peak_c = 250;  // package body peak, not oven set point
    double tal_s = 90;
    double ramp_up_c_s = 2;
    double ramp_down_c_s = 3; // positive magnitude
    bool custom = false; // override the nominal peak window, retain the alloy and package limits
};

struct ReflowPass {
    ReflowStage stage = ReflowStage::Bottom;
    std::int64_t time_s = 0; // completion in nonnegative seconds on a common clock
    ReflowProfile profile;
    // Wave/selective is local. Only listed, already mounted parts see this
    // additional reflow-equivalent thermal cycle. No paste is applied to them.
    std::vector<std::string> heated_references{};
};

struct ReflowPart {
    std::string ordering_code; // exact match to footprint MPN
    Msl msl = Msl::Unknown;
    std::optional<double> rated_peak_c;
    std::optional<unsigned> max_reflow_passes;
    std::optional<double> thickness_mm;
    std::optional<double> body_volume_mm3; // excludes external terminals
    std::optional<ReflowAlloy> ball_alloy;
    std::optional<double> mass_g;
    std::optional<double> wettable_area_mm2; // total solderable contact, not land bounding boxes
    bool glue_dot_required = false;

    std::string lot;
    DryPack dry_pack = DryPack::Unknown;
    // Count continuous shop-floor time from opening through the final pass.
    // Supply a reopened bag's earlier accumulated time separately, excluding
    // qualified dry storage. All timestamps use the same origin as the passes.
    std::optional<std::int64_t> opened_s;
    double prior_exposure_h = 0; // cumulative floor time before this opening
    // A documented, qualified bake ends at this time. Reflow never resets the clock.
    std::optional<std::int64_t> bake_completed_s;
    std::optional<double> label_limit_h; // level 6 time on label
    // Maximum shop-floor conditions for this lot. No off-table extrapolation.
    double ambient_c = 30;
    double rh_percent = 60;
    bool stacked_die_or_large_bga = false; // stacked die or BGA larger than 17 x 17 mm
};

struct MslBake {
    // User bake alternatives in hours. Check carrier, board and device limits
    // before choosing one. Absent alternatives require supplier review.
    unsigned hours_125;
    std::optional<unsigned> hours_90;
    std::optional<unsigned> hours_40;
};

enum class ReflowSeverity { Unassessed, Conflict, Review };

struct ReflowFinding {
    ReflowSeverity severity;
    std::string code;
    std::size_t pass; // one-based, zero for part-level findings
};

struct ReflowExposure {
    std::size_t pass;
    std::int64_t time_s;
    std::optional<double> classification_c;
    std::optional<double> floor_used_h;
};

struct ReflowAssessment {
    std::string reference;
    std::string side;
    ReflowPart part;
    std::optional<double> floor_limit_h;
    std::vector<ReflowExposure> exposures;
    std::vector<ReflowFinding> findings;
    std::optional<double> loading_g_mm2;
    bool bake_required = false;
    std::optional<MslBake> bake;
};

struct MslReflowReport {
    std::vector<ReflowPass> passes;
    std::vector<ReflowAssessment> parts; // reference order, DNP omitted
    bool clear() const;
    std::string json() const;
    std::string traveler() const;
};

class MslReflowAuditor {
public:
    // Evidence is keyed by fitted reference. Missing or mismatched evidence
    // leaves a part unassessed. Ambiguous boards and malformed recipes throw
    // std::invalid_argument. The first oven cycle on each face places that face.
    static MslReflowReport audit(const KiCadPcb& board,
                                 const std::map<std::string, ReflowPart>& evidence,
                                 const std::vector<ReflowPass>& passes);
    static double classification_c(ReflowAlloy alloy, double thickness_mm, double body_volume_mm3);
};

} // namespace kr
