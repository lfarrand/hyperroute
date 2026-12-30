// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <optional>
#include <string>
#include <vector>

#include "kr/kicad_pcb.hpp"

namespace kr {

// Supply actual equipment and part envelopes in one panel frame, in micrometres.
// Transform local shapes (including bottom-side mirrors) with Transform::apply.
// No package names, process classes or RF intent are inferred from board text.
enum class FactoryStatus { Unknown, Pass, Fail };
struct FactoryFinding {
    std::string rule, subject, other;
    double measured = 0, limit = 0;  // gap in um, or metal volume in mm^3
    bool high_risk = false;
};
struct FactoryReport {
    FactoryStatus status = FactoryStatus::Unknown;
    std::string issue;
    std::vector<FactoryFinding> findings;
};

struct FactoryBody {
    std::string ref;
    Shape body;
    bool bottom = false;
    std::optional<double> height_um;
    bool fragile = false;
};
struct WaveTool {
    double outer_diameter_um, travel_margin_um, standoff_um, shadow_um;
};
struct PressTool {
    double anvil_radius_um, underside_gap_um, head_radius_um, head_gap_um;
};
enum class AssemblyClass { Class2, Class3 };
struct PasteProfile {
    AssemblyClass assembly_class;
    double stencil_um, metal_fraction, bridge_gap_um;
};
struct PasteJoint {
    std::string ref;
    double finished_bore_um, pin_area_mm2, thickness_um, fillet_mm3;
    Box aperture;  // rectangular stencil opening in panel coordinates
    std::vector<Shape> adjacent_pads;
};
struct PasteReport : FactoryReport {
    double barrel_mm3 = 0, required_metal_mm3 = 0, wet_paste_mm3 = 0, delivered_metal_mm3 = 0;
    double fill_fraction = 0;
};

struct CoatingProfile {
    double keepout_margin_um, bleed_um, wick_reach_um;
};
struct CoatingSite {
    std::string ref;
    Shape feature;
    bool must_coat = false;
    std::vector<Box> exclusions, wet_regions;
    std::vector<Shape> shadows;
    // Each continuous capillary channel starts at a wet source and ends near the site.
    std::vector<std::vector<Vec2>> channels;
};
enum class FabFinish { GoldFinger, PeelableMask, CarbonInk };
struct FinishProfile {
    std::string gold_layer, peelable_layer, carbon_layer;
    double bevel_gap_um, plating_bar_gap_um;
};
struct FinishFeature {
    std::string ref;
    FabFinish finish;
    std::string layer;
    Shape artwork;
};
enum class StrainPart { Mlcc, Bga, Qfn, Crystal, Connector };
struct StrainProfile {
    double score_gap_um, tab_gap_um, parallel_tolerance_deg;
};
struct BreakLine {
    Vec2 start, end;
    double half_width_um;  // bevel or tab extent beyond its centreline
    bool mouse_bite;
};

class FactoryProcessDfmAuditor {
public:
    // One operation per call. Each approach runs from entry to the through-hole joint.
    static FactoryReport selective_wave(const std::optional<WaveTool>& tool, Vec2 entry, Vec2 joint,
                                        const std::vector<FactoryBody>& neighbours);
    static PasteReport pin_in_paste(const std::optional<PasteProfile>& profile, const PasteJoint& joint);
    static FactoryReport press_fit(const std::optional<PressTool>& tool, Vec2 pin,
                                   const std::vector<FactoryBody>& neighbours);
    static FactoryReport coating(const std::optional<CoatingProfile>& profile, const CoatingSite& site);
    // Supply bevel and plating bar envelopes for gold fingers. Other artwork is layer checked.
    static FactoryReport specialty_fab(const std::optional<FinishProfile>& profile, const FinishFeature& feature,
                                       const std::optional<Shape>& bevel = {}, const std::optional<Shape>& bar = {});
    static FactoryReport depanel(const std::optional<StrainProfile>& profile, const BreakLine& cut,
                                 const FactoryBody& part, StrainPart kind, Vec2 long_axis, double length_um);
};

enum class ThievingPattern { Dot, Square, Crosshatch };
struct SignalExclusions {
    // Project protected nets and RF/antenna regions through the entire stack.
    std::vector<std::string> nets;
    std::vector<Shape> regions;
};
struct ThievingProfile {
    std::string layer;
    ThievingPattern pattern;
    double pitch_um, size_um, pullback_um, clearance_um, signal_gap_um, target_fraction;
    // Required even when the caller has verified that there are no sensitive regions.
    std::optional<SignalExclusions> signals;
};
struct ThievingCell {
    double board_mm2, before, after;
};
struct ThievingResult {
    std::string issue;  // nonempty means no edits are safe
    KiCadEditSet edits;
    Vec2 origin_um;
    int columns = 0, rows = 0;
    std::vector<ThievingCell> cells;  // 5 mm grid, row-major, on the requested layer
    std::vector<Vec2> centres_um;
};
class CopperThievingGenerator {
public:
    // Apply once to the original native board using KiCadPcb::write_with_edits.
    static ThievingResult generate(const KiCadPcb& pcb, const std::optional<ThievingProfile>& profile);
};

}  // namespace kr
