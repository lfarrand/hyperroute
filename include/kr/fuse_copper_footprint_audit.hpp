// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/reliability_preflight_audit.hpp"
#include "kr/via_protection.hpp"

#include <limits>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace kr::reliability_preflight {

// Both limits belong to the interval. The default interval has no data.
struct Band {
    double low = std::numeric_limits<double>::quiet_NaN();
    double high = std::numeric_limits<double>::quiet_NaN();
};

// Each cell gives the full I²t tolerance band for one rectangle.
// List the current cells in order for each successive temperature row.
// Adjacent cells share their boundary. Include both bands at that boundary.
struct I2tCurve {
    std::string source;
    std::vector<double> current_edges_a, ambient_edges_c;
    std::vector<Band> cells_a2s;
};

enum class CopperKind { unknown, trace, via_barrel, pad_escape_neck };
struct CopperFeature {
    std::string id;
    CopperKind kind = CopperKind::unknown;
    I2tCurve damage;
};

struct FaultPath {
    std::string fuse;
    Band current_a, ambient_c;
    I2tCurve clearing;
    // Include every feature in series, in path order.
    std::vector<CopperFeature> copper;
};

enum class Ordering { indeterminate, fuse_clears_first, copper_fails_first };
struct FaultResult {
    Ordering order = Ordering::indeterminate;
    Report report;
};
FaultResult audit_fuse_path(const FaultPath& path);

enum class PadFunction { unknown, connect, isolate, not_exposed };
struct PadVia {
    std::string id;
    ViaProtection protection;
    std::string process_source;  // The fabrication order must specify the fill and cap.
};

// Check one pad and its escape channel. Use a separate call for each pad or gap.
struct PackagePad {
    std::string package, pin;  // For example, QFN and U1.17.
    PadFunction function = PadFunction::unknown;
    std::string required_net, function_source;
    std::optional<std::string> board_net;  // An empty string means a known open pad.
    double pad_area_mm2 = 0;
    Band aperture_area_mm2;  // Total area of the disjoint paste windows on this pad.
    std::optional<std::vector<PadVia>> vias;  // An empty list confirms that the pad has no vias.
    Band copper_gap_um, mask_opening_gap_um;
};

struct MaskRule {
    double minimum_dam_um = 0;
    Parameter registration_um;  // Maximum movement of each edge.
};
struct FootprintProcess {
    std::string source;
    Band paste_percent;
    double trace_width_um = 0, clearance_um = 0;
    std::map<std::string, MaskRule> mask_by_color;
};

Report audit_package_pad(const PackagePad& pad, const FootprintProcess& process,
                         const std::string& mask_color);

}  // namespace kr::reliability_preflight
