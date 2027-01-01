// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <array>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace kr {
enum class RippleHeating { Unknown, HalvePer5C, HalvePer10C };
struct SealModel {
    double rated_hours, rated_c, ambient_c, ripple_rms_a, esr_ohm, thermal_k_per_w;
    RippleHeating heating;
    double seal_years;
    std::string_view manufacturer_qualification; // required to specify >15 yr
};
struct SealLife {
    double years, rise_c;
    bool limited, ambient_clamped, outside_validity;
};
std::optional<SealLife> seal_life(const SealModel&);
// Use the rise from a thermal model in place of the steady I²R estimate.
std::optional<SealLife> seal_life_at_rise(double rated_hours, double rated_c, double ambient_c,
                                         double rise_c, RippleHeating heating, double seal_years,
                                         std::string_view manufacturer_qualification);

struct AgingCap {
    double farads, esr_ohm, esl_h;
};
struct CeramicCurve {
    // Qualified fractions at the operating DC voltage and temperature.
    double bias_fraction, temperature_fraction, percent_per_decade, test_v_rms;
};
std::optional<double> aged_mlcc_f(double label_f, const CeramicCurve&, double hours);
enum class StorageKind { Mlcc, Polymer, Electrolytic, Supercap, Lic };
struct PulseStorage {
    StorageKind kind;
    AgingCap cap;
    double rated_a, min_v, max_v;
};
struct HoldUp {
    StorageKind kind;
    double drop_v;
    bool sufficient;
};
std::optional<HoldUp> pulse_holdup(const PulseStorage&, double initial_v, double current_a, double rise_s,
                                   double duration_s);

struct AgingBuck {
    double input_v, output_v, hz, inductor_h, series_ohm, load_a, step_a, rise_s;
    // Peak-current type-II controller, fixed at all three corners.
    double gain_per_ohm_s, zero_s, pole_s, slope_a_per_s, step_phase;
    AgingCap can, ceramic;
    CeramicCurve curve;
    double ripple_limit_v, droop_limit_v, impedance_limit_ohm;
    std::vector<double> check_hz;
};
struct AgingCorner {
    AgingCap can, ceramic;
    double ripple_v, droop_v;
    std::vector<double> impedance_ohm;
    bool ripple_breach, droop_breach, impedance_breach;
};
struct RailAging {
    bool small_signal_warning;
    std::array<AgingCorner, 3> corners; // nominal, DC biased at 48 h, Year-N EOL envelope
};
std::optional<RailAging> rail_aging(const AgingBuck&, double years);
// Adapter for the two CLI tokens --aging-years N.
std::optional<RailAging> rail_aging(const AgingBuck&, std::span<const std::string_view> args);
} // namespace kr
