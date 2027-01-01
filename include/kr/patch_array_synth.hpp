// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/em3d_contract.hpp"
#include "kr/em3d_floquet_array.hpp"

#include <complex>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace kr {

enum class PatchFeed { Truncated, Quadrature, Inset, Series, Corporate };
enum class PatchTaper { Uniform, DolphChebyshev };

struct PatchSubstrate {
    // Finished dimensions and material data evaluated at the design frequency.
    std::int64_t height_nm = 127000, copper_nm = 18000;
    double er = 3, loss_tangent = 0.001, roughness_rms_um = 0;
    bool fr4 = false;
    double dk_tolerance = 0;  // Absolute change. Zero omits the two extra corners.
};

struct PatchArraySpec {
    static constexpr std::int64_t l1 = 1575420000, l2 = 1227600000, l5 = 1176450000;
    std::int64_t frequency_hz = 77000000000;
    PatchFeed feed = PatchFeed::Inset;
    PatchSubstrate substrate;
    double edge_ohm = 300;     // Cavity edge resistance, before the inset.
    double loaded_q = 35;      // GNSS modal Q estimate.
    int count = 4;             // Series elements (2..32) or corporate side (2 or 4).
    PatchTaper taper = PatchTaper::Uniform;
    double sidelobe_db = -25;
    double max_scan_deg = 30;
    std::int64_t pitch_nm = 0;  // Auto: half-wave link plus patch, or 0.64 lambda.
    std::int64_t upper_hz = 0;  // Highest scan frequency. Zero uses frequency_hz.
    // The generated solid backing covers all copper. Check a smaller installed margin explicitly.
    std::optional<std::int64_t> ground_margin_nm;
    bool ground_unbroken = true;
};

struct PatchElement {
    std::int64_t x_nm, y_nm, width_nm, length_nm;  // Centre in KiCad coordinates.
    double weight;  // Ideal voltage excitation, before coupling and feed losses.
};

struct PatchCorner {
    std::int64_t bias_nm;  // Total change in finished length and trace width, not per edge.
    std::int64_t length_nm, trace_nm;
    double er, resonance_mhz, drift_mhz;
};

struct PatchGeometry {
    std::string kicad_mod;  // Library footprint with no net assignments.
    std::string kicad_pcb;  // Isolated coupon with the same pads, stackup and board outline.
    Em3dCutout cutout;      // Pass with kicad_pcb to export_em3d_cutout.
};

// Independent patch ports on a rectangular grid. No feed network is implied.
struct PatchGrid {
    std::size_t rows = 0, columns = 0;
    std::int64_t pitch_x_nm = 0, pitch_y_nm = 0;
    PatchTaper taper = PatchTaper::Uniform;
    double sidelobe_db = -25;
};

struct PatchBeam {
    // Principal cut of the ideal array factor. Absent if no crossing or sidelobe is resolved.
    std::optional<double> hpbw_deg, sll_db;
};

struct PatchArrayDesign {
    double wavelength_nm = 0, max_scan_deg = 0;
    static constexpr const char* qualification = "Analytical seed only. Requires full-wave EM verification.";
    double effective_er = 0, fringe_nm = 0, spacing_limit_nm = 0;
    double roughness_loss_factor = 1;  // Hammerstad multiplier on smooth conductor loss.
    std::int64_t inset_nm = 0, truncation_nm = 0, pitch_nm = 0, ground_margin_nm = 0;
    std::int64_t transformer_width_nm = 0, quarter_wave_nm = 0, series_link_nm = 0;
    std::optional<double> axial_ratio_bandwidth_mhz;
    std::vector<std::string> warnings;
    std::vector<PatchElement> elements;
    std::vector<PatchCorner> corners;  // Nominal first, then the process sweep.
    PatchGeometry nominal;
};

class PatchArraySynthesizer {
public:
    // Invalid dimensions, unreachable matches and grating lobes throw std::invalid_argument.
    static PatchArrayDesign synthesize(const PatchArraySpec&);
    // Generate a process corner by index into design.corners without retuning the antenna.
    static PatchGeometry geometry(const PatchArraySpec&, std::size_t corner);

    // Prepare independent ports for the measured or simulated S and embedded fields.
    // Use the patch centres and weights in row order. The feed tree has no phase control.
    static FiniteArray finite_array(const PatchArrayDesign&, std::size_t rows, std::size_t columns,
        std::size_t observations, std::size_t memory_cap_bytes = array_budget_bytes);

    static FiniteArray finite_array(const PatchGrid&, std::size_t observations,
        std::size_t memory_cap_bytes = array_budget_bytes);

    // Normalized ideal AF with exp(+jwt), phi from +X towards -Y in the KiCad plane.
    // Steering is hypothetical. The passive feed has no phase shifters. Optional complex
    // multipliers model phase error, quantization and outages (zero). No embedded gain.
    static std::complex<double> array_factor(const PatchArrayDesign&, double theta_deg, double phi_deg,
        double scan_deg = 0, double scan_phi_deg = 0,
        const std::vector<std::complex<double>>& multipliers = {});
    static PatchBeam beam(const PatchArrayDesign&, double scan_deg = 0, double phi_deg = 0);

private:
    static PatchArrayDesign build(const PatchArraySpec&, std::size_t corner);
};

}  // namespace kr
