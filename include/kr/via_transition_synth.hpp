// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "kr/em3d_contract.hpp"

#include <array>
#include <optional>
#include <string>
#include <vector>

namespace kr {

// Six copper layers, numbered from zero. The entry is F.Cu, all layers
// other than the two signal layers are solid references. Homogeneous plies.
struct ViaTransitionStack {
    std::array<int, 5> dielectric_um{};
    int copper_um = 0, plating_um = 0, exit_layer = 0;
    double er_eff = 0, loss_tangent = -1;
};

struct ViaTransitionFab {
    int annular_ring_um = 75, hole_gap_um = 250, pad_gap_um = 150, antipad_gap_um = 125;
    int registration_um = 25;  // Common drill displacement along the pair axis.
    int depth_tolerance_um = 100;
    double thickness_fraction = 0.05;  // Correlated dielectric thickness variation.
    int backdrill_oversize_um = 150, point_height_um = 75, contact_guard_um = 50;
};

struct ViaTransitionSpec {
    ViaTransitionStack stack;
    double data_rate_gbps = 0, target_ohm = 0;  // Binary signalling.
    ViaTransitionFab fab{};
    int pitch_um = 1200, drill_um = 300, pad_um = 500;
    int entry_width_um = 180, taper_um = 350;  // Zero taper for a straight entry.
    std::optional<int> backdrill_um{};  // Commanded point depth from the bottom face.
};

struct ViaTransitionLayout {
    int antipad_radius_um;  // Capsule end radius, centres at the two signals.
    int return_radius_um;   // Distance to the nearer signal before translation.
    int return_count;
    int return_shift_um = 0;  // Translate the ring along the pair axis for imbalance studies.
};

struct ViaTransitionResponse {
    // Power-wave magnitudes, linear. Maximum reflection and conversion, minimum transmission.
    double sdd11 = 0, sdd21 = 1, scd21 = 0;
};

struct ViaTransitionCorner {
    int registration_um, depth_error_um;
    double thickness_scale, residual_um;
    std::optional<double> resonance_ghz;
    double inductance_nh, capacitance_pf, z_diff_ohm, tdr_reflection;
    ViaTransitionResponse worst;
};

struct ViaTransitionResult {
    ViaTransitionSpec spec;
    ViaTransitionLayout layout;
    std::vector<Vec2> returns_um;  // Relative to the pair midpoint.
    ViaTransitionCorner nominal;
    std::vector<ViaTransitionCorner> corners;
    ViaTransitionResponse worst;
    std::array<double, 3> harmonics_ghz;
    std::array<bool, 3> resonance_in_band;  // At or below each harmonic in any corner.
    std::optional<int> proposed_backdrill_um;  // Never applied implicitly.
    bool asymmetric_returns;
    double score;

    bool compatible(const ViaTransitionStack& actual) const;
    std::string json() const;
};

struct ViaTransitionFixture {
    std::string kicad_pcb;
    Em3dCutout request;
    // Version 1 accepts intact barrels only. Apply these two cuts before solving.
    std::optional<int> bottom_point_depth_um;
    int tool_diameter_um, point_height_um;
};

class ViaTransitionSynthesizer {
public:
    // Analytical screening only. Invalid dimensions and unsafe layouts throw invalid_argument.
    static std::optional<double> quarter_wave_ghz(double residual_um, double er_eff);
    static ViaTransitionResult evaluate(const ViaTransitionSpec&, ViaTransitionLayout);
    static ViaTransitionResult optimize(const ViaTransitionSpec&, const std::vector<int>& antipad_radii_um,
                                        const std::vector<int>& return_radii_um);
    static ViaTransitionFixture fixture(const ViaTransitionResult&, const ViaTransitionStack& actual);
};

}  // namespace kr
