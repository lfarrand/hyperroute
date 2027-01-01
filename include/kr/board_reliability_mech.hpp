// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <array>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace kr {
struct MaterialSelection;

enum class MechVerdict { UNASSESSED, PASS, FAIL };
enum class MechMount { unknown, simply_supported_4_edges, clamped_corners, standoff_grid,
                       simply_supported_strip }; // strip spans x
enum class MechPackage { unknown, BGA, QFN, LQFP, MLCC_0805, MLCC_1206, DIP };
enum class MechAlloy { unknown, SAC305, SnPb };

struct MechMaterial {
    double e_gpa = 0;
    std::optional<double> nu;
    std::optional<double> cte_ppm_k;
    // Omit for isotropy. Otherwise supply all three in the local material axes.
    std::optional<double> ey_gpa;
    std::optional<double> gxy_gpa;
    std::optional<double> cte_y_ppm_k;
};

struct MechLayer {
    double thickness_mm = 0;
    MechMaterial matrix; // resin or laminate in the non-copper area
    double copper_fill = 0; // fraction, 1 for solid foil
    double angle_deg = 0; // material x counterclockwise from board x
    std::shared_ptr<const MaterialSelection> matrix_record{}; // Replaces matrix at the ply temperature.
};

struct MechPart {
    std::string reference;
    MechPackage package = MechPackage::unknown;
    std::optional<double> x_mm, y_mm; // package centre from lower left
    double length_mm = 0, width_mm = 0;
    std::optional<double> mass_g;
    std::optional<double> cte_ppm_k;
    double solder_height_mm = 0;
    std::optional<double> dnp_mm; // outer joint radius, defaults to half diagonal
    MechAlloy alloy = MechAlloy::unknown;
    bool bottom = false;
};

struct MechMission {
    // Exactly one excitation. RMS requires a flat band containing the resonance.
    std::optional<double> asd_g2_hz, g_rms;
    double band_low_hz = 0, band_high_hz = 0;
    std::optional<double> q;
    double cold_c = 0, hot_c = 0, dwell_min = 0;
    double target_cycles = 0;
    double weibull_shape = 3;
};

struct MechBoard {
    double a_mm = 0, b_mm = 0, bare_mass_g = 0;
    bool smt = true;
    MechMount mount = MechMount::unknown;
    unsigned bays_x = 0, bays_y = 0; // equal intervals between grid posts, including perimeter posts
    std::vector<MechLayer> layers; // bottom to top, +z towards top
    MechMaterial copper{110, 0.34, 16.7, {}, {}, {}};
    double reference_c = 25;
    std::optional<double> reflow_c;
    // Alternative to reflow_c. Measured or converged temperatures at all n+1 interfaces.
    std::vector<double> interface_c;
    std::optional<double> clearance_mm; // either side of the centre tangent plane
    double uncertainty_mm = 0;
    std::vector<MechPart> parts;
};

using MechVector = std::array<double, 3>; // x, y, engineering xy
using MechMatrix = std::array<MechVector, 3>;

struct MechScreen {
    static constexpr bool screening_model_only = true;
    static constexpr const char* qualification =
        "Fixture screen only. Require measured coupons, physical IPC-9701B and shake-table tests.";
    MechVerdict verdict = MechVerdict::UNASSESSED;
};

struct MechWarpage : MechScreen {
    MechMatrix a_n_m{}, b_n{}, d_nm{}, relaxed_d_nm{};
    MechVector midplane_strain{}, curvature_per_m{};
    MechVector top_cte_ppm_k{}, bottom_cte_ppm_k{};
    double thickness_mm = 0;
    double bow_percent = 0, twist_percent = 0, limit_percent = 0;
    double displacement_bound_mm = 0;
    std::optional<double> clearance_margin_mm;
};

struct MechModes : MechScreen {
    double total_mass_g = 0, span_x_mm = 0, span_y_mm = 0;
    double fundamental_hz = 0, second_hz = 0;
    double post_x_weight = 0; // x contribution to the corner-supported trial shape
    double q = 0, z_3sigma_mm = 0; // antinode peak
};

struct MechPartResult : MechScreen {
    std::string reference;
    MechVerdict vibration = MechVerdict::UNASSESSED;
    MechVerdict fatigue = MechVerdict::UNASSESSED;
    double position_factor = 0;
    std::optional<double> z_max_mm; // no finite limit at an exact node
    MechVector peak_pad_strain{}; // first-mode bending at the footprint centre
    double dnp_mm = 0, delta_cte_ppm_k = 0, delta_gamma = 0;
    std::optional<double> n63, n1_percent; // absent at zero mismatch or if unassessed
};

struct BoardMechReport : MechScreen {
    MechWarpage warpage;
    MechModes modes;
    std::vector<MechPartResult> parts; // input order, including unassessed parts
};

// Rectangular shell handoff. Adjacent x and y coordinates define a quad.
// Rows start at y=0, x varies fastest. The board retains layer and point mass data.
struct MechMesh {
    MechBoard board;
    std::vector<double> x_mm, y_mm;
    std::vector<bool> supported;
};

class BoardMechReliabilityScreener {
public:
    static BoardMechReport screen(const MechBoard& board, const MechMission& mission);
    static std::optional<MechMesh> mesh(const MechBoard& board, unsigned divisions_per_bay);
};

} // namespace kr
