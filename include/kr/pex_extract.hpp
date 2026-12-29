// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Deterministic post-layout parasitic R, L and C extractor to SPICE subcircuits
// (plan item 403).
//
// Physics solvers:
//  * Multi-conductor microstrip and stripline: 2D quasi-TEM electrostatic Method
//    of Moments (MoM) with exact analytical panel log-kernel integration and
//    Chebyshev corner clustering.
//  * Plated vias through reference-plane antipads: 2D axisymmetric (r, z)
//    finite-volume Laplace solver for capacitance, plus finite-length hollow
//    cylinder Grover partial self and mutual inductance.
//  * Resistance: DC copper resistivity and frequency-dependent skin-effect
//    resistance at f_max.
//  * Output: deterministic SPICE3/ngspice .subckt with RefDes.Pin ports and a
//    versioned JSON manifest of element counts, totals and model assumptions.

#include <cstddef>
#include <string>
#include <vector>

#include "kr/geometry.hpp"
#include "kr/kicad_pcb.hpp"

namespace kr {

// Cross-section topology for the 2D quasi-TEM MoM solver.
enum class PexLineTopology {
    Microstrip,
    Stripline,
    Isolated,
};

struct PexConductorSpec {
    double center_x_um = 0.0;
    double width_um = 200.0;
};

struct PexLineCrossSection {
    PexLineTopology topology = PexLineTopology::Microstrip;
    std::vector<PexConductorSpec> conductors;
    double copper_thickness_um = 35.0;
    double h1_um = 200.0;   // Distance to lower (or single) reference plane in um.
    double er1 = 4.5;
    double h2_um = 0.0;     // Distance to upper reference plane in um (stripline only).
    double er2 = 4.5;
    double df = 0.02;
};

struct PexLinePulResult {
    bool valid = false;
    std::string error;
    std::size_t n_conductors = 0;
    // Row-major N x N Maxwell capacitance matrix [F/m].
    // Diagonal entries are total capacitance to all other conductors;
    // off-diagonal entries are negative mutual capacitances (-Cm).
    std::vector<double> c_matrix_f_per_m;
    // Row-major N x N inductance matrix [H/m].
    std::vector<double> l_matrix_h_per_m;
    std::vector<double> r_dc_ohm_per_m;
    std::vector<double> r_ac_ohm_per_m;
    std::vector<double> z0_ohm;
    std::vector<double> er_eff;
    // Convenience 2-conductor differential/crosstalk quantities (0 when N != 2).
    double z_even_ohm = 0.0;
    double z_odd_ohm = 0.0;
    double z_diff_ohm = 0.0;
    double kb = 0.0;
};

struct PexPlaneCut {
    double z_bottom_um = 0.0;       // Plane copper bottom Z from bottom of via span (um).
    double thickness_um = 35.0;     // Plane copper thickness (um).
    double antipad_diameter_um = 1000.0;
};

struct PexViaGeometry {
    double drill_um = 300.0;
    double plating_um = 25.0;
    double pad_diameter_um = 600.0;
    double barrel_height_um = 1470.0;       // Total copper-to-copper span height (um).
    double outer_pad_thickness_um = 35.0;
    double er = 4.5;
    bool has_top_pad = true;
    bool has_bottom_pad = true;
    std::vector<PexPlaneCut> planes;
};

struct PexViaResult {
    bool valid = false;
    std::string error;
    double r_dc_ohm = 0.0;
    double r_ac_ohm = 0.0;
    double l_self_nh = 0.0;
    double c_total_pf = 0.0;
};

struct PexOptions {
    double f_max_hz = 1.0e9;                // Maximum frequency of interest in Hz.
    double segments_per_wavelength = 20.0;  // Maximum segment length <= lambda / N.
    double min_segment_um = 50.0;           // Lower bound on subdivision length in um.
    double copper_conductivity_s_m = 5.8e7; // Annealed copper conductivity at 20 C.
    double default_copper_thickness_um = 35.0;
    double default_via_plating_um = 25.0;
    double default_er = 4.5;
    double default_df = 0.02;
    double default_dielectric_um = 200.0;
    double coupling_max_gap_um = 1500.0;    // Max same-layer edge-to-edge gap for coupling.
    double via_coupling_max_dist_um = 3000.0;
    bool skin_effect = true;
    bool extract_coupling = true;
    double reduce_r_ohm = 0.0;              // Opt-in passive RC reduction (0 = off).
    double reduce_tau_ps = 0.0;             // Opt-in passive RC reduction (0 = off).
    std::vector<std::string> include_nets;  // Empty = all non-reference routed nets.
    std::vector<std::string> reference_nets;
    std::string subckt_name;                // Empty = "hyperroute_pex".
    bool extract_inductance = true;         // Set false for an RC model without L or K.
    double reduce_r_path_max_ohm = 0.0;     // Maximum cumulative DC loss. Zero forbids shorts.
    std::size_t reduce_max_degree = 4;      // Maximum TICER star degree, from 1 to 4.
    // Internal SPICE node names to retain for probes or sources. Ports are always retained.
    std::vector<std::string> reduce_protected_nodes;
    // Optional fixed .tran deck with .probe. Check the same deck on both PEX models.
    std::string reduce_transient_deck;
    double reduce_full_scale_v = 1.0;
};

struct PexPort {
    std::string port_name;      // Explicit SPICE port name mapped to RefDes.Pin.
    std::string footprint_ref;
    std::string pad_number;
    std::string net_name;
    std::string layer;
    Vec2 position_um;
};

struct PexResistor {
    std::string name;
    std::string node_a;
    std::string node_b;
    std::string net_name;
    double r_ohm = 0.0;
    double r_dc_ohm = 0.0;
    double r_ac_ohm = 0.0;
    bool is_via = false;
};

struct PexInductor {
    std::string name;
    std::string node_a;
    std::string node_b;
    std::string net_name;
    double l_h = 0.0;
    bool is_via = false;
};

struct PexMutualInductance {
    std::string name;
    std::string inductor_a;
    std::string inductor_b;
    double k = 0.0;
    double m_h = 0.0;
};

struct PexCapacitor {
    std::string name;
    std::string node_a;
    std::string node_b;         // "0" for ground/plane shunt capacitance.
    double c_f = 0.0;
    bool is_coupling = false;
};

struct PexNetSummary {
    std::string net_name;
    std::size_t port_count = 0;
    std::size_t segment_count = 0;
    std::size_t via_count = 0;
    std::size_t pruned_isolated_segments = 0;
    double total_length_mm = 0.0;
    double total_r_dc_ohm = 0.0;
    double total_r_ac_ohm = 0.0;
    double total_r_emitted_ohm = 0.0;
    double total_l_nh = 0.0;
    double total_c_gnd_pf = 0.0;
    double total_c_coupling_pf = 0.0;
    double total_c_pf = 0.0;
};

struct PexReductionSummary {
    bool enabled = false;
    double r_threshold_ohm = 0.0;
    double tau_threshold_ps = 0.0;
    std::size_t nodes_collapsed = 0;
    std::size_t r_before = 0;
    std::size_t r_after = 0;
    std::size_t c_before = 0;
    std::size_t c_after = 0;
    std::size_t cc_before = 0;
    std::size_t cc_after = 0;
    double total_c_before_pf = 0.0;
    double total_c_after_pf = 0.0;
    std::size_t nodes_merged = 0;
    std::size_t nodes_eliminated = 0;
    std::size_t max_eliminated_degree = 0;
    double r_path_max_ohm = 0.0;
    double worst_shorted_path_ohm = 0.0;
    double dc_loss_bound_ohm = 0.0;
    double dc_bound_before_ohm = 0.0;
    double dc_bound_after_ohm = 0.0;
    bool transient_checked = false;
    double transient_limit_v = 0.0;
    double transient_peak_v = 0.0;
};

struct PexResult {
    bool ok = false;
    std::string error;
    std::string subckt_name;
    double f_max_hz = 0.0;
    double segments_per_wavelength = 20.0;
    bool skin_effect = true;
    bool extract_coupling = true;
    bool stackup_complete = false;
    std::vector<std::string> reference_nets;
    std::vector<std::string> model_assumptions;
    std::vector<std::string> warnings;
    std::vector<PexPort> ports;
    std::vector<PexResistor> resistors;
    std::vector<PexInductor> inductors;
    std::vector<PexMutualInductance> mutual_inductances;
    std::vector<PexCapacitor> capacitors;
    std::vector<PexNetSummary> nets;
    PexReductionSummary reduction;
};

// Direct 2D quasi-TEM electrostatic MoM solver for N parallel traces.
PexLinePulResult solve_pex_line_2d_mom(const PexLineCrossSection& xs,
                                       double f_hz,
                                       double sigma_s_m = 5.8e7,
                                       bool skin_effect = true);

// Direct 2D axisymmetric (r, z) Laplace solver and Grover barrel model for a plated via.
PexViaResult solve_pex_via_axisymmetric(const PexViaGeometry& via,
                                        double f_hz,
                                        double sigma_s_m = 5.8e7,
                                        bool skin_effect = true);

// Exact Grover mutual partial inductance (nH) for two parallel finite vias.
double pex_via_mutual_inductance_nh(double height_um, double pitch_um);

// Extract a complete deterministic RLCK parasitic network from a native KiCad PCB.
PexResult extract_pex(const KiCadPcb& pcb, const PexOptions& options = {});

// Format a deterministic SPICE3/ngspice .subckt netlist with RefDes.Pin ports.
std::string format_pex_spice_subckt(const PexResult& result);

// Format a deterministic schema_version=1 JSON manifest of extracted parasitics.
std::string format_pex_manifest_json(const PexResult& result);

}  // namespace kr
