// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
#include "kr/specialty_power_rf.hpp"
#include <optional>
#include <string>
#include <vector>

namespace kr {
struct PlatedJoint {
    double outer_mm, hole_mm, barrel_plating_mm, board_mm, foil_um;
    unsigned planes, spokes; // zero spokes = solid copper
    double spoke_width_mm, relief_mm, plane_radius_mm;
    double conductivity_w_mk, heat_capacity_j_m3k;
    double ambient_c, liquidus_c, tip_c, dwell_s;
    bool soldered;
    double contact_k_w = 7;
};
struct SolderReport {
    std::string status = "unassessed";
    std::vector<std::string> issues;
    double required_tip_c = 0, far_side_c = 0, relief_penalty_k_w = 0;
    std::optional<double> liquidus_s;
    std::string limitations = "Conduction only, excludes latent heat and wetting";
};
SolderReport solder_audit(const PlatedJoint&);
// Thermal graph only. Net names identify distinct pads, never create copper.
struct ThermalJumperElement {
    std::string hot_net, cold_net, perimeter_site;
    double body_k_w, interface_k_w, spread_k_w, capacitance_pf, isolation_v;
};
struct JumperLayout {
    std::string name;
    std::vector<ThermalJumperElement> bridges;
};
struct CoolingOption {
    std::string name;
    double hot_c, total_pf;
    std::vector<double> heat_w;
};
struct CoolingReport {
    std::string status = "unassessed";
    std::vector<CoolingOption> ranked;
};
CoolingReport advise_jumpers(double sink_c, double power_w, double bare_k_w, double voltage_v,
                             const std::vector<JumperLayout>& options);
} // namespace kr
