// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/pdn_impedance.hpp"

namespace kr {

struct PdnCavityRequest {
    std::string net, load, vrm;  // Ports use RefDes.Pin.
    double f_max_hz = 1e9;
    double rise_s = 0, hold_s = 0, v_min = 0, v_max = 0;
};

struct PdnCavitySample {
    double hz;
    std::complex<double> z11, z21;
};

struct PdnCavityPeak {
    double hz, ohm;
    std::string mode, branch;
};

struct PdnCavityAc {
    std::string method, supply_layer, return_layer;
    std::vector<std::pair<std::string, double>> modes;
    std::vector<PdnCavitySample> sweep;
    std::vector<PdnCavityPeak> peaks;
    std::optional<double> target_ohm;
    std::size_t above_target = 0;
};

struct PdnCavityStep {
    std::string deck;
    double dv_min, dv_max, lower_margin_v, upper_margin_v;
    double pex_hz, stop_s, max_step_s, refinement_error_v, confirmation_s;
    std::optional<double> settling_s;
    std::string settling_reason;
};

struct PdnCavityReport {
    PdnCavityRequest request;
    std::optional<PdnCavityAc> ac;
    std::optional<PdnCavityStep> step;
    std::string ac_reason, step_reason;
};

PdnCavityRequest parse_pdn_cavity(std::string_view spec);
PdnCavityReport audit_pdn_cavity(const KiCadPcb& pcb, const PdnCavityRequest& request,
                                 const PdnImpedanceOptions& options, const PdnImpedanceReport& impedance);
std::string format_pdn_cavity_json(const PdnCavityReport& report);
std::string render_pdn_cavity_html(const PdnCavityReport& report);

}  // namespace kr
