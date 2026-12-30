// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <optional>
#include <string>
#include <vector>

#include "kr/geometry.hpp"

namespace kr {

enum class GlassStyle { S106, S1080, S2116, S3313, S7628 };

// Warp yarns run along local X and repeat in Y. Weft yarns run along Y.
struct WeaveYarn {
    double pitch_um;
    double width_um;
};

struct WeaveFabric {
    GlassStyle style;
    WeaveYarn warp, weft;
    bool spread = false;  // Descriptive only. Supply the actual spread widths.
};

// Nominal thread counts only. Override both pitches for a measured construction.
WeaveFabric nominal_weave(GlassStyle style, double warp_width_um, double weft_width_um);

struct WeavePly {
    double dk_glass, dk_resin;
    std::optional<WeaveFabric> fabric{};  // Missing dimensions allow only a material bound.
    double warp_angle_deg = 0.0;
    Vec2 origin_um{};
    double df_glass = 0.0, df_resin = 0.0;
    double dk_uncertainty = 0.0;  // Absolute +/- tolerance on either material.
};

struct WeavePair {
    std::vector<Vec2> p, n;
};

// Optional symmetric two-line 2D PEX model. No upper plane means microstrip.
struct WeaveStack {
    double trace_width_um, spacing_um;  // Centre-to-centre spacing.
    double copper_um, lower_plane_um;
    std::optional<double> upper_plane_um{};
};

struct WeaveSweep {
    int phases_per_axis = 16;
    double frequency_hz = 1.0e9;
    std::optional<WeaveStack> stack{};
};

struct WeaveImpedance {
    double min_ohm, max_ohm;
};

struct WeaveEstimate {
    // Extrema of the sampled, signed P minus N delay. Worst and p95 use magnitudes.
    double min_skew_ps, max_skew_ps, worst_skew_ps, p95_skew_ps;
    Vec2 worst_phase_um;
    double max_scd21;  // Linear magnitude, ideal matched lines, delay only.
    std::optional<WeaveImpedance> differential;
};

struct WeaveReport {
    double length_p_um, length_n_um, length_delta_um;
    Vec2 projected_p_um, projected_n_um;  // Total absolute travel along the ply axes.
    double material_bound_ps;  // Conservative absolute bound independent of registration.
    std::optional<WeaveEstimate> estimate;
};

class FiberWeaveAnalyzer {
public:
    explicit FiberWeaveAnalyzer(WeavePly ply);
    // Phase is a translation in the fabric frame. Unknown geometry has no point Dk.
    std::optional<double> dk_at(Vec2 board_um, Vec2 phase_um = {}) const;
    WeaveReport analyze(const WeavePair& pair, const WeaveSweep& sweep = {}) const;
    // Rotate the board relative to the ply. Results follow the supplied angle order.
    std::vector<WeaveReport> panel_sweep(const WeavePair& pair, const std::vector<double>& angles_deg,
                                         const WeaveSweep& sweep = {}) const;

private:
    WeavePly ply_;
};

struct WeaveZigzag {
    double trace_width_um, min_gap_um, clearance_um;
    double pitch_um = 8000.0;  // Full cycle, fitted to a whole number of cycles.
    double angle_deg = 12.0;   // Deflection from the original run.
    double max_amplitude_um = 500.0;  // Corridor each side of each centreline.
    double min_amplitude_um = 25.0;
    std::optional<double> skew_limit_ps{};
    std::optional<WeaveImpedance> allowed_impedance{};
};

struct WeavePreview {
    WeaveReport before;
    std::optional<WeaveReport> after;
    WeavePair candidate;  // Empty on refusal. Never writes board copper.
    double amplitude_um = 0.0, min_gap_um = 0.0;
    std::string refusal;
};

class WeaveMitigator {
public:
    // Two parallel, equal straight runs in the same direction. Supply all foreign
    // copper and keepouts on this layer as solid shapes, excluding the old pair.
    static WeavePreview preview(const FiberWeaveAnalyzer& analyzer, const WeavePair& runs,
                                const std::vector<Shape>& obstacles, const WeaveZigzag& options,
                                const WeaveSweep& sweep = {});
};

}  // namespace kr
