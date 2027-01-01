// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/capacitor_eol_aging.hpp"

#include <map>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace kr {

enum class StressClass {
    Unknown, Resistor, MLCC, Tantalum, Electrolytic, MOSFET, BJT, Diode, IC, Regulator, Inductor
};
enum class StressStatus { Pass, DeratingWarn, AbsMaxViolation, Unassessed };
enum class DeratingProfile { CommercialIndustrial, Automotive, HighReliability };

// Screening assumptions. Replace fractions and temperature headroom with project rules.
// AEC-Q qualification alone does not prescribe application derating.
struct DeratingLimits {
    double voltage, current, power, soa, energy;  // Fractions in (0, 1].
    double temperature_margin_c;
    double resistor_knee_c = 70;
};
struct DeratingPolicy {
    DeratingProfile profile = DeratingProfile::CommercialIndustrial;
    std::map<StressClass, DeratingLimits> limits;
};
DeratingPolicy derating_policy(DeratingProfile profile);

struct SoaLimit {
    double width_s, power_w;  // Single rectangular pulse, log-log interpolation.
};
struct EnergyLimit {
    double window_s, energy_j;
};
struct StressRatings {
    std::optional<double> voltage_v, current_a, power_w;
    std::optional<double> max_temperature_c, min_temperature_c, resistor_knee_c;
    std::optional<double> ripple_rms_a, surge_a, saturation_a, rms_a, clamp_a;
    std::optional<double> reverse_voltage_v;  // Required for reverse-biased polarized capacitors.
    // Optional polarized capacitor excursion above working voltage. Supply both.
    std::optional<double> surge_voltage_v, surge_duration_s;
    // Life at max_temperature_c. Specify the lowest valid prediction temperature.
    std::optional<double> life_hours, life_min_c;
    std::vector<SoaLimit> soa;
    std::vector<EnergyLimit> energy_limits;
    // Use the Panasonic rule unless the part requires the Chemi-Con rule.
    RippleHeating ripple_heating = RippleHeating::HalvePer10C;
    double seal_years = 15;
    std::string manufacturer_qualification;
};

struct FosterStage {
    double resistance_k_per_w, tau_s;
};
struct CauerStage {
    double resistance_k_per_w, capacitance_j_per_k;
};
struct ThermalImpedance {
    // Select one model. JC requires case_c. RC networks end at the ambient.
    std::optional<double> theta_ja, theta_jc, case_c;
    std::vector<FosterStage> foster;
    std::vector<CauerStage> cauer;  // Junction first, shunt C then series R.
};

// Left hold on [t_s, next t_s). Include the final sample in instantaneous checks.
// Supply actual heat generation for reactive devices and multiport regulators.
// Otherwise the conservative heating proxy is |V I|. Clamp current is a separate probe.
struct StressSample {
    double t_s, voltage_v, current_a;
    std::optional<double> loss_w = {}, clamp_a = {};
};
struct ComponentMission {
    std::string reference;
    StressClass kind = StressClass::Unknown;
    bool fitted = true;
    bool current_leaves_positive_terminal = false;
    double ambient_c = 25;
    StressRatings ratings;
    ThermalImpedance thermal;
    std::vector<StressSample> waveform;
};

struct StressInterval {
    double start_s, end_s;
};
struct TemperatureSample {
    double t_s, temperature_c;
};
struct StressPulse {
    StressInterval interval;
    double peak_power_w, energy_j;  // Signed integral of V I with passive current reference.
    std::optional<double> soa_limit_w, soa_margin_w, soa_width_margin_s;
};
struct StressCheck {
    std::string metric;
    StressStatus status = StressStatus::Pass;
    double measured{}, rated{}, derated{};
    StressInterval limiting{};
    // Keep the first policy crossing even if a later sample exceeds the absolute maximum.
    std::optional<StressInterval> first_offending, first_absolute;
};
struct ComponentStress {
    std::string reference;
    StressClass kind = StressClass::Unknown;
    StressStatus status = StressStatus::Pass;
    bool measured = false;
    double peak_voltage_v{}, peak_current_a{}, peak_power_w{}, rms_a{}, ripple_rms_a{}, energy_j{};
    std::vector<TemperatureSample> trajectory;
    std::optional<TemperatureSample> peak_temperature;
    std::optional<double> life_hours, soa_margin_w, soa_width_margin_s;
    std::optional<SealLife> seal;
    std::optional<double> worst_rated_percent, worst_derated_percent;
    std::vector<StressPulse> pulses;
    std::vector<StressCheck> checks;
    std::vector<std::string> missing;
};
struct StressFinding {
    std::string reference, metric;
    StressStatus status;
    std::optional<StressInterval> interval;
};
struct ComponentStressReport {
    DeratingProfile profile = DeratingProfile::CommercialIndustrial;
    std::vector<ComponentStress> parts;
    std::vector<StressFinding> violations;  // Absolute, unassessed, warning, then reference/metric.
};

class ComponentStressDeratingAnalyzer {
public:
    // One unique reference per fitted part. Duplicate or empty references throw.
    // Invalid measurements, models or limits cannot yield a pass.
    static ComponentStressReport analyze(
        std::span<const ComponentMission> missions,
        const DeratingPolicy& policy = derating_policy(DeratingProfile::CommercialIndustrial));
};

std::string format_component_stress_json(const ComponentStressReport& report);

}  // namespace kr
