// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <complex>
#include <string>
#include <string_view>
#include <vector>

namespace kr {

enum class WireTopology { dipole, whip, helix, yagi };
enum class WireGround { free_space, perfect, sommerfeld_norton };

// SI units. height_m is the lowest wire centreline for a ground model.
// The free-space dipole and helix are centred at the origin.
struct WireAntennaModel {
    WireTopology topology = WireTopology::dipole;
    WireGround ground = WireGround::free_space;
    double frequency_hz = 299792458, radius_m = 0.00001, height_m = 0;
    double substrate_er = 1, ground_er = 13, conductivity_s_m = 0.005;
    bool pcb_trace = false, extended_kernel = false;
    int segments = 21;    // Whole driven wire, or each element of an array.
    double length_m = 0;  // Zero selects half a wavelength (quarter for a whip).
    double coil_radius_m = 0.02, pitch_m = 0.05;
    int turns = 2;
    double spacing_m = 0.2, reflector_m = 0.52, director_m = 0.45;
    int directors = 1;
    double load_ohm = 0;  // Series resistance at the 1 V delta-gap feed.
    int phi_count = 36;   // 1 for a single elevation cut.
};

struct WireGainSample {
    double theta_deg, phi_deg, gain_dbi;
    std::complex<double> r_e_theta_v, r_e_phi_v;
};

struct WireAntennaResult {
    double frequency_hz = 0, efficiency_percent = 0, vswr = 0;
    int feed_segment = 0;
    std::complex<double> impedance_ohm, s11;
    std::vector<std::complex<double>> currents_a;
    std::vector<WireGainSample> pattern;
};

// One frequency and one driven segment per deck. Invalid geometry and
// incomplete or non-passive solver responses throw std::invalid_argument.
std::string generate_nec2_deck(const WireAntennaModel&);
WireAntennaResult parse_nec2_output(std::string_view output, double reference_ohm = 50);

}  // namespace kr
