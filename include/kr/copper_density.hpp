// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace kr {

struct KiCadPcb;

// Item 269. Each limit is inclusive. An absent limit has no default.
struct DensityProfile {
    std::optional<double> min_fraction, max_fraction, max_pair_delta, max_dielectric_delta_um;
};

struct DensityCell {
    double fraction = 0;
    bool outside = false;
    bool pair_outside = false;
};

struct DensityLayer {
    std::string name;
    double fraction = 0;
    std::vector<DensityCell> cells;
};

struct DensityPair {
    std::string first, second;
    double first_value, second_value, delta;
    bool outside;
};

struct CopperDensity {
    static constexpr double pitch_um = 5000;
    static constexpr double strip_um = 5;
    DensityProfile profile;
    std::string issue, stackup_issue;
    double x_um = 0, y_um = 0;
    int columns = 0, rows = 0;
    // Row-major, in KiCad coordinates. Ignore cells with zero board area.
    std::vector<double> board_mm2;
    std::vector<DensityLayer> layers;
    std::vector<DensityPair> pairs, dielectrics;
};

DensityProfile parse_density_profile(std::string_view text);
CopperDensity audit_copper_density(const KiCadPcb& pcb, const DensityProfile& profile = {},
                                   bool fills_stale = false);
std::string density_summary(const CopperDensity& report);
using DensityEscape = std::string (*)(std::string_view);
std::string format_density_json(const CopperDensity& report, DensityEscape quote);
std::string render_density_html(const CopperDensity& report, DensityEscape escape);

}  // namespace kr
