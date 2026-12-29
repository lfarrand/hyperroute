// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/geometry.hpp"

#include <map>
#include <optional>
#include <string>
#include <vector>

namespace kr {

struct KiCadPcb;

enum class ApertureStatus { Unknown, Match, Different };

struct ApertureDifference {
    enum class Kind { Missing, Extra };
    Kind kind;
    Box box_um;  // Native board coordinates, Y down.
    double area_um2;
    std::vector<std::string> sources;  // Empty for detached extra material.
};

// Optional process limits on the merged openings. Zero disables a limit.
// Supply only copper that must remain covered, in native board coordinates.
struct ApertureLimits {
    double min_web_um = 0;
    double min_clearance_um = 0;
    std::map<std::string, std::vector<Shape>> protected_copper;  // F.Mask and B.Mask
    double stencil_um = 0;
    double min_area_ratio = 0;
    // Tighten the plot rounding allowance independently of process limits.
    // Zero requests exact agreement on the reader's polygon representation.
    std::optional<double> max_tolerance_um;
};

struct ApertureViolation {
    std::string rule;
    Box box_um;
    double measured, limit;
};

struct ApertureLayerReport {
    ApertureStatus status = ApertureStatus::Unknown;  // Plot agreement only.
    double precision_um = 0, tolerance_um = 0;
    double expected_um2 = 0, plotted_um2 = 0;
    std::vector<ApertureDifference> differences;
    std::vector<std::string> unknown;
    std::vector<ApertureViolation> violations;
};

// Supply X2 file contents keyed by F.Mask, B.Mask, F.Paste and B.Paste.
// Each file selects its own precision (5 or 6 decimals in mm). Missing files
// and unsupported objects leave only the corresponding layer unknown.
using AperturePlots = std::map<std::string, std::string>;
using ApertureReports = std::map<std::string, ApertureLayerReport>;
ApertureReports verify_non_pad_apertures(const KiCadPcb& board, const AperturePlots& plots,
                                         const ApertureLimits& limits = {});

}  // namespace kr
