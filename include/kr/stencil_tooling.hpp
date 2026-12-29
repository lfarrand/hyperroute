// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/kicad_pcb.hpp"

#include <compare>
#include <map>
#include <string>
#include <vector>

namespace kr {

// All lengths in um. Board positions and pockets use native Y down on both faces.
enum class StencilFace { Top, Bottom };
enum class StencilPattern { Original, HomePlate, InvertedHomePlate, UNotch, WindowPane,
                            FineLead, Ball, Anchor, PinInPaste };
enum class StencilPowder { Type3 = 3, Type4, Type5 };

// Indices distinguish unnamed technical pads and repeated pad numbers.
struct StencilPad {
    std::size_t footprint = 0, pad = 0;
    StencilFace face = StencilFace::Top;
    auto operator<=>(const StencilPad&) const = default;
};

struct StencilRule {
    StencilPattern pattern = StencilPattern::Original;
    std::string package = "original";
    double min_coverage = 0, max_coverage = 1; // Fraction of source paste area. Set >1 for overprint.
    double min_web_um = 0; // Can tighten the global web on either side of a gap.
    double pullback_um = 75;
    int columns = 2, rows = 2;
    double target_coverage = 0.62, pane_web_um = 300;
    double reduction = 0.10, corner_um = 50;
    double overprint_um = 100;
    double pin_diameter_um = 0, barrel_fill = 0.75, metal_volume_fraction = 0.5;
};

struct StencilPocket {
    StencilFace face = StencilFace::Top;
    Box bounds_um;
    double foil_um = 0;
};

struct StencilProcess {
    std::string evidence; // Reviewed process specification and revision.
    double foil_um = 0;
    StencilPowder powder = StencilPowder::Type4;
    bool nano_coated = false;
    double min_aspect = 1.5, min_web_um = 100, step_clearance_um = 3000, via_clearance_um = 50;
    std::vector<StencilPocket> pockets;
    // Library ID and pad number. Explicit exceptions take precedence.
    std::map<std::pair<std::string, std::string>, StencilRule> library;
    std::map<StencilPad, StencilRule> exceptions;
};

struct StencilRelease {
    double area_um2, perimeter_um, width_um, area_ratio, aspect_ratio;
};

struct StencilOpening {
    StencilPad source;
    double foil_um, min_web_um;
    StencilRelease design, plotted;
    Shape image; // Reimported, in native board coordinates.
};

struct StencilTooling {
    std::vector<StencilOpening> openings;
    std::vector<std::string> violations;
    std::string top_gerber, bottom_gerber, json;
    bool ready() const { return violations.empty(); }
};

class StencilToolingGenerator {
public:
    // Straight walls. A radius of half the short dimension gives an oval or circle.
    static StencilRelease rounded_rect(Vec2 size_um, double radius_um, double foil_um);
    static StencilRelease polygon(const std::vector<Vec2>& vertices_um, double foil_um);

    // Requires the native layer records. Infeasible jobs return diagnostics and no plots.
    static StencilTooling generate(const KiCadPcb& board, const StencilProcess& process);
};

} // namespace kr
