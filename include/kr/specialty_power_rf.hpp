// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
#include <complex>
#include <cstddef>
#include <limits>
#include <utility>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace kr {
// A missing value must not become a valid zero.
inline constexpr double kSpecialtyMissing = std::numeric_limits<double>::quiet_NaN();

struct CellModel {
    std::string chemistry;
    double capacity_ah = kSpecialtyMissing, soc = kSpecialtyMissing, ohmic_ohm = kSpecialtyMissing,
           polarization_ohm = kSpecialtyMissing, tau_s = kSpecialtyMissing, min_v = kSpecialtyMissing,
           max_v = kSpecialtyMissing, min_charge_c = kSpecialtyMissing;
    std::vector<std::pair<double, double>> ocv; // SOC, open circuit V
};
struct MissionEvent {
    // Positive current discharges the pack.
    double seconds = kSpecialtyMissing, current_a = kSpecialtyMissing, temperature_c = kSpecialtyMissing;
    // Give one current per cell. A negative value supplies charge to the cell.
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
    std::optional<std::size_t> cutoff_cell;
};
MissionReport run_mission(const BatteryMission&);

struct SimoRail {
    double load_a = kSpecialtyMissing, capacitance_uf = kSpecialtyMissing, esr_ohm = kSpecialtyMissing,
           limit_mv = kSpecialtyMissing;
};
struct SimoPacket {
    std::size_t rail = std::numeric_limits<std::size_t>::max();
    double duration_us = kSpecialtyMissing, charge_uc = kSpecialtyMissing;
};
struct SimoSchedule {
    std::vector<SimoRail> rails;
    std::vector<SimoPacket> cycle; // explicit, non-overlapping, repeated in order
};
struct SimoReport {
    std::string status = "unassessed";
    double utilization = 0;
    std::vector<double> unattended_us, droop_mv;
    std::vector<std::size_t> starved;
};
SimoReport schedule_simo(const SimoSchedule&);

struct Thermoelectric {
    double alpha_v_k = kSpecialtyMissing, resistance_ohm = kSpecialtyMissing,
           conductance_w_k = kSpecialtyMissing;
    double mean_a = kSpecialtyMissing, rms_a = kSpecialtyMissing;
};
struct TecStack {
    double cold_k = kSpecialtyMissing, hot_k = kSpecialtyMissing;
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

struct TagLink {
    double mhz = kSpecialtyMissing, distance_m = kSpecialtyMissing, eirp_w = kSpecialtyMissing,
           receive_gain_dbi = kSpecialtyMissing, tag_gain_dbi = kSpecialtyMissing,
           polarization_db = kSpecialtyMissing, detuning_db = kSpecialtyMissing;
    double wake_uw = kSpecialtyMissing, write_uw = kSpecialtyMissing, reader_floor_w = kSpecialtyMissing;
    // Supply both complex reflection coefficients at the specified frequency.
    std::optional<std::complex<double>> state_a, state_b;
};
struct TagReport {
    std::string status = "unassessed";
    double forward_uw = 0, echo_w = 0, wake_m = 0, write_m = 0, return_m = 0;
    bool awake = false, writable = false, readable = false;
    double read_m = 0;
};
TagReport audit_tag(const TagLink&);

struct MatchedTeg {
    double cold_k = kSpecialtyMissing, hot_k = kSpecialtyMissing;
    double alpha_v_k = kSpecialtyMissing, resistance_ohm = kSpecialtyMissing;
    double conductance_w_k = kSpecialtyMissing;
};

TecReport matched_teg(const MatchedTeg& input);
TecReport matched_teg(double cold_k, double hot_k, double alpha_v_k, double ohm, double w_k);

using SpecialtyInput = std::variant<BatteryMission, SimoSchedule, TecStack, TagLink, MatchedTeg>;
// Use the member names and units above. Each tuple or complex state has two numbers.
// The JSON kind is battery, simo, tec, rfid or matched_teg.
std::optional<SpecialtyInput> parse_specialty(std::string_view json);
std::optional<std::string> specialty_json(const SpecialtyInput& input);
} // namespace kr
