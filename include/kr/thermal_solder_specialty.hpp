// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
#include <complex>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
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

struct CellModel {
    std::string chemistry;
    double capacity_ah, soc, ohmic_ohm, polarization_ohm, tau_s, min_v, max_v, min_charge_c;
    std::vector<std::pair<double, double>> ocv; // SOC, open circuit V
};
struct MissionEvent {
    double seconds, current_a, temperature_c; // positive discharge
    // One current per cell. Positive bypass draw, negative active transfer in.
    std::vector<double> balance_a;
};
struct BatteryMission {
    std::vector<CellModel> cells;
    std::vector<MissionEvent> events;
};
struct MissionReport {
    std::string status = "unassessed", reason;
    std::vector<double> soc, sag_v, voltage_v;
    double seconds = 0, pack_v = 0, average_a = 0, charge_ah = 0, energy_wh = 0, balance_wh = 0;
    std::optional<size_t> cutoff_cell;
};
MissionReport run_mission(const BatteryMission&);

struct SimoRail {
    double load_a, capacitance_uf, esr_ohm, limit_mv;
};
struct SimoPacket {
    size_t rail;
    double duration_us, charge_uc;
};
struct SimoSchedule {
    std::vector<SimoRail> rails;
    std::vector<SimoPacket> cycle; // explicit, non-overlapping, repeated in order
};
struct SimoReport {
    std::string status = "unassessed";
    double utilization = 0;
    std::vector<double> unattended_us, droop_mv;
    std::vector<size_t> starved;
};
SimoReport schedule_simo(const SimoSchedule&);

struct Thermoelectric {
    double alpha_v_k, resistance_ohm, conductance_w_k;
    double mean_a, rms_a;
};
struct TecStack {
    double cold_k, hot_k;
    std::vector<Thermoelectric> cold_to_hot;
};
struct TecFlow {
    double cold_k, hot_k, qc_w, qh_w, voltage_v, electrical_w, joule_w;
};
struct TecReport {
    std::string status = "unassessed";
    std::vector<TecFlow> stages;
};
TecReport solve_tec(const TecStack&);
TecReport matched_teg(double cold_k, double hot_k, double alpha_v_k, double ohm, double w_k);

struct TagLink {
    double mhz, distance_m, eirp_w, receive_gain_dbi, tag_gain_dbi, polarization_db, detuning_db;
    double wake_uw, write_uw, reader_floor_w;
    // Qualified complex reflection states at mhz. No assumed modulation depth.
    std::optional<std::complex<double>> state_a, state_b;
};
struct TagReport {
    std::string status = "unassessed";
    double forward_uw = 0, echo_w = 0, wake_m = 0, write_m = 0, return_m = 0;
    bool awake = false, writable = false, readable = false;
};
TagReport audit_tag(const TagLink&);

using SpecialtyInput = std::variant<BatteryMission, SimoSchedule, TecStack, TagLink>;
// Strict JSON object, kind = battery, simo, tec or rfid. Member names and
// units match the structs above. Tuples and complex states are two numbers.
std::optional<SpecialtyInput> parse_specialty(std::string_view json);
} // namespace kr
