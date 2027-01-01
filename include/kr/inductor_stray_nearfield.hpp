// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/em3d_field_slices.hpp"
#include <complex>
#include <span>

namespace kr {
enum class InductorConstruction {
    UnshieldedDrum,
    SemiShieldedDrum,
    PcbSpiral,
    ThinFilm,
    SpacerGapPot,
    MoldedPowder,
    ShieldedDrum,
    Multilayer,
    SmdToroid,
    CenterPostPot
};
// Only the 4.7 uH, 1 mm victim fixture in Notes 12 and 36. Never inferred for an unknown part.
std::optional<double> reference_mutual_h(InductorConstruction);
std::optional<double> magnetic_pickup_v(double signed_mutual_h, double slew_a_per_s);

struct BeadPoint {
    double hz, dc_a;
    std::complex<double> impedance_ohm;
};
struct BeadAudit {
    bool needs_bias_curve = false, assessed = false, peaking = false;
    double worst_loss_fraction = 0, peak_db = 0, peak_hz = 0;
};
// Compare qualified samples at matching frequencies and exact bias. Thermal
// rating is used only for the 20% warning, never as a saturation knee.
BeadAudit audit_bead(std::span<const BeadPoint>, double dc_a, double thermal_a, double downstream_f,
                     double esr_ohm);
struct SpiralAudit {
    std::string_view finding;
    double loss_fraction;
};
std::optional<SpiralAudit> audit_spiral(std::optional<bool> intact_plane, double free_h, double installed_h);

struct ProbeRegistration {
    std::string revision, axis;
    double height_mm, aperture_mm, rbw_hz, frequency_hz, floor;
    Vec2 offset_mm;
    double angle_deg;
    bool calibrated = false, magnitude_only = true;

    Vec2 board_mm(Vec2 probe_mm) const {
        const Vec2 u = rotate({1, 0}, angle_deg);
        return offset_mm + u * probe_mm.x + Vec2{-u.y, u.x} * probe_mm.y;
    }
};
struct ProbeResidual {
    Vec2 board_mm;
    double measured, simulated;
    std::optional<double> residual;
};
struct ScanComparison {
    bool absolute = false;
    std::vector<ProbeResidual> samples;
    Vec2 measured_peak_mm, simulated_peak_mm;
};
// Local CSV rows x_mm,y_mm,value in probe axes. Offset is in slice world
// coordinates. Only calibrated, phase-referenced Z data admit absolute residuals.
std::optional<ScanComparison> compare_nearfield(std::string_view csv, const ProbeRegistration&,
                                                const EmFieldBundle&, std::string_view plane_id,
                                                const EmFieldKey&);
} // namespace kr
