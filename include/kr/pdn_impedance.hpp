// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Supply rail PDN impedance model from placed decoupling capacitors (Plan Item 343).
//
// Model summary:
//  * Builds a lumped-element RLC network for each supply rail at each supply pin:
//    regulator/VRM (R_vrm, L_vrm), power/ground plane pair (C_plane, spreading
//    inductance), and each fitted decoupling capacitor (C_eff, ESR, ESL, plus
//    track and via mounting inductance and path inductance to the pin).
//  * Uses qualified Item 342 DC-bias effective capacitance when available in the
//    part cache and the rail voltage is known.
//  * Sweeps |Z(f)| from 1 kHz up to the quarter-wave plane validity limit (below
//    the first plane cavity mode), detects series resonances and parallel
//    anti-resonance peaks, and identifies the exact cause of each peak from branch
//    susceptance decomposition.
//  * Computes target impedance Z_target = voltage * ripple / step only when the
//    user explicitly supplies voltage, permitted ripple, and current step.
//  * Kill criterion (Item 343): no published measured board with a complete public
//    stackup, part list, and VNA impedance dataset was available for hardware
//    correlation. Output is strictly informational and for relative comparison
//    between placements or capacitor populations, with no pass or fail verdict.

#include <complex>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "kr/assembly_variant.hpp"
#include "kr/feedthrough_esl_audit.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/part_data.hpp"
#include "kr/passive_ratings.hpp"

namespace kr {

inline constexpr int kPdnImpedanceSchemaVersion = 1;
inline constexpr double kPdnDefaultMinFreqHz = 1.0e3;
inline constexpr double kPdnDefaultMaxFreqHz = 5.0e8;
inline constexpr int kPdnDefaultPointsPerDecade = 100;
inline constexpr double kPdnDefaultVrmROhm = 0.005;
inline constexpr double kPdnDefaultVrmLH = 100.0e-9;

enum class PdnPeakType {
    SeriesResonance,
    ParallelAntiResonance,
};

const char* pdn_peak_type_str(PdnPeakType type);

enum class PdnPeakCause {
    CapacitorSeriesResonance,
    ParallelCapAntiResonance,
    VrmBulkResonance,
    CapPlaneAntiResonance,
    CombinedResonance,
};

const char* pdn_peak_cause_str(PdnPeakCause cause);

// Explicit user target and optional VRM parameters for one supply rail.
// Target impedance is computed only when voltage_v, ripple_fraction, and current_step_a
// are all provided and strictly positive.
struct PdnRailTargetSpec {
    std::string net_name;
    std::optional<double> voltage_v;
    std::optional<double> ripple_fraction;
    std::optional<double> current_step_a;
    std::optional<double> vrm_r_ohm;
    std::optional<double> vrm_l_h;

    std::optional<double> target_impedance_ohm() const;
    bool operator==(const PdnRailTargetSpec&) const = default;
};

struct PdnVrmModel {
    bool enabled = true;
    double r_ohm = kPdnDefaultVrmROhm;
    double l_h = kPdnDefaultVrmLH;
    std::string source = "default_assumption";
};

struct PdnPlanePairModel {
    bool present = false;
    std::string supply_layer;
    std::string return_layer;
    double overlap_area_mm2 = 0.0;
    double max_span_mm = 0.0;
    double dielectric_height_mm = 0.0;
    double epsilon_r = 4.4;
    std::string dielectric_source = "default_assumption";
    double capacitance_f = 0.0;
    double esr_ohm = 0.0;
    double spreading_inductance_per_ln_h = 0.0;
    double first_cavity_mode_hz = 0.0;
    double quarter_wave_limit_hz = 0.0;
};

struct PdnCapacitorBranch {
    std::string reference;
    std::string value;
    std::string footprint_name;
    double nominal_capacitance_f = 0.0;
    double effective_capacitance_f = 0.0;
    std::optional<double> dc_bias_retention_ratio;
    std::string capacitance_source = "nominal_value";
    double esr_ohm = 0.0;
    std::string esr_source = "default_assumption";
    double esl_h = 0.0;
    std::string esl_source = "default_assumption";
    double mount_r_ohm = 0.0;
    double mount_l_h = 0.0;
    double mount_track_length_mm = 0.0;
    int mount_via_count = 0;
    double path_r_ohm = 0.0;
    double path_l_h = 0.0;
    double path_length_mm = 0.0;
    std::string path_source = "copper_path";

    double total_r_ohm() const { return esr_ohm + mount_r_ohm + path_r_ohm; }
    double total_l_h() const { return esl_h + mount_l_h + path_l_h; }
    double srf_hz() const;
};

struct PdnPinNetwork {
    std::string rail_net;
    std::string return_net;
    std::string component_ref;
    std::string pad_number;
    double pin_series_r_ohm = 0.0;
    double pin_series_l_h = 0.0;
    PdnVrmModel vrm;
    double plane_capacitance_f = 0.0;
    double plane_esr_ohm = 0.0;
    double plane_esl_h = 0.0;
    std::vector<PdnCapacitorBranch> capacitors;
};

struct PdnSweepPoint {
    double freq_hz = 0.0;
    double impedance_ohm = 0.0;
    double phase_deg = 0.0;
};

struct PdnResonancePeak {
    PdnPeakType type = PdnPeakType::ParallelAntiResonance;
    PdnPeakCause cause = PdnPeakCause::CombinedResonance;
    double freq_hz = 0.0;
    double impedance_ohm = 0.0;
    double prominence_ratio = 1.0;
    std::vector<std::string> inductive_contributors;
    std::vector<std::string> capacitive_contributors;
    std::string description;
};

struct PdnPinImpedanceResult {
    std::string component_ref;
    std::string pad_number;
    std::string layer;
    Vec2 position_um;
    PdnPinNetwork network;

    double min_freq_hz = kPdnDefaultMinFreqHz;
    double max_freq_hz = kPdnDefaultMaxFreqHz;
    double min_impedance_ohm = 0.0;
    double min_impedance_hz = 0.0;
    double max_impedance_ohm = 0.0;
    double max_impedance_hz = 0.0;
    double impedance_at_1khz_ohm = 0.0;
    double impedance_at_1mhz_ohm = 0.0;
    double impedance_at_10mhz_ohm = 0.0;
    double impedance_at_100mhz_ohm = 0.0;

    std::optional<double> target_impedance_ohm;
    std::optional<double> max_to_target_ratio;
    int peaks_above_target = 0;

    std::vector<PdnResonancePeak> peaks;
    std::vector<PdnSweepPoint> sweep;
    std::vector<std::string> notes;
};

struct PdnRailImpedanceReport {
    std::string rail_net;
    std::string return_net;
    std::optional<double> rail_voltage_v;
    std::string rail_voltage_source;
    bool rail_voltage_from_net_name = false;

    std::optional<double> target_voltage_v;
    std::optional<double> target_ripple_fraction;
    std::optional<double> target_current_step_a;
    std::optional<double> target_impedance_ohm;

    double min_freq_hz = kPdnDefaultMinFreqHz;
    double max_freq_hz = kPdnDefaultMaxFreqHz;
    std::string max_freq_reason;

    PdnVrmModel vrm;
    PdnPlanePairModel plane_pair;
    int fitted_capacitor_count = 0;
    int dc_bias_capacitor_count = 0;
    int skipped_unknown_capacitor_count = 0;
    std::vector<PdnCapacitorBranch> capacitors;
    std::vector<PdnPinImpedanceResult> pins;
    std::vector<std::string> notes;
};

struct PdnImpedanceOptions {
    std::vector<PdnRailTargetSpec> rail_targets;
    const PartDataCache* part_cache = nullptr;
    std::map<std::string, PassiveRailVoltage> rail_voltages;
    const AssemblyVariantReport* assembly_variant = nullptr;
    double min_freq_hz = kPdnDefaultMinFreqHz;
    double max_freq_hz = kPdnDefaultMaxFreqHz;
    int points_per_decade = kPdnDefaultPointsPerDecade;
    bool include_sweep_points = true;
    double default_copper_thickness_um = 35.0;
    // Each key is a footprint reference. An entry overrides the board property.
    std::map<std::string, FeedthroughSpec> feedthroughs;
};

struct PdnImpedanceReport {
    int schema_version = kPdnImpedanceSchemaVersion;
    bool relative_comparison_only = true;
    std::string verdict = "informational";
    std::string kill_criterion_note;
    std::vector<std::string> model_limits;
    std::vector<PdnRailImpedanceReport> rails;

    std::map<std::string, FeedthroughAudit> feedthroughs;

    bool empty() const { return rails.empty() && feedthroughs.empty(); }
};

struct PdnPinComparisonEntry {
    std::string rail_net;
    std::string component_ref;
    std::string pad_number;
    double baseline_max_ohm = 0.0;
    double candidate_max_ohm = 0.0;
    double delta_max_ohm = 0.0;
    double ratio_max = 1.0;
    double baseline_max_hz = 0.0;
    double candidate_max_hz = 0.0;
    int baseline_antiresonance_count = 0;
    int candidate_antiresonance_count = 0;
    double baseline_1mhz_ohm = 0.0;
    double candidate_1mhz_ohm = 0.0;
    double baseline_10mhz_ohm = 0.0;
    double candidate_10mhz_ohm = 0.0;
    double baseline_100mhz_ohm = 0.0;
    double candidate_100mhz_ohm = 0.0;
};

struct PdnComparisonReport {
    bool relative_comparison_only = true;
    std::string verdict = "informational";
    std::string note;
    std::vector<PdnPinComparisonEntry> entries;
};

// ---------------------------------------------------------------------------
// Analytical building blocks (deterministic, unit-testable)
// ---------------------------------------------------------------------------

// Package ESL in Henries from KYOCERA AVX paper (0.60 nH to 1.25 nH) and explicit fallbacks.
double estimate_capacitor_package_esl_h(std::string_view footprint_name,
                                        std::string_view package_hint = {},
                                        std::string* source_out = nullptr);

// Default ESR estimate in Ohms when part_data has no dc_resistance_ohm.
double estimate_capacitor_default_esr_ohm(double capacitance_f,
                                          bool is_electrolytic = false,
                                          std::string* source_out = nullptr);

// Via-pair loop inductance in Henries: (mu_0 * h / pi) * (ln(2 * D / d) + 0.25).
// Matches Sierra Circuits' 1.53 nH example (h = 1.5 mm, D = 40 mil, d = 8 mil).
double estimate_pdn_via_pair_inductance_h(double height_mm,
                                          double pitch_mm,
                                          double drill_diameter_mm);

// Mounting track inductance in Henries (microstrip image-return over a plane when
// height_to_plane_mm is present, or rectangular straight strip inductance in free space).
double estimate_pdn_track_inductance_h(double length_mm,
                                       double width_mm,
                                       std::optional<double> height_to_plane_mm,
                                       double thickness_mm = 0.035);

// Exact complex lumped-element impedance Z(j * 2 * pi * freq_hz) in Ohms.
std::complex<double> evaluate_pdn_network_impedance(const PdnPinNetwork& net, double freq_hz);

// Run log-spaced sweep, detect series and parallel resonances with cause attribution.
PdnPinImpedanceResult analyze_pdn_pin_network(
    const PdnPinNetwork& net,
    double min_freq_hz = kPdnDefaultMinFreqHz,
    double max_freq_hz = kPdnDefaultMaxFreqHz,
    int points_per_decade = kPdnDefaultPointsPerDecade,
    std::optional<double> target_impedance_ohm = std::nullopt,
    bool include_sweep_points = true);

// Export the exact lumped-element RLC network as a standard SPICE AC netlist.
// With I_probe = 1 A AC into node `pin`, |V(pin)| equals |Z(f)| in Ohms.
std::string export_pdn_network_spice_netlist(
    const PdnPinNetwork& net,
    double min_freq_hz = kPdnDefaultMinFreqHz,
    double max_freq_hz = kPdnDefaultMaxFreqHz,
    int points_per_decade = kPdnDefaultPointsPerDecade);

// Compare two PDN reports relatively (no pass or fail verdict).
PdnComparisonReport compare_pdn_impedance_reports(const PdnImpedanceReport& baseline,
                                                  const PdnImpedanceReport& candidate);

// Parse a CLI target spec "NET=VOLTAGE:RIPPLE:STEP" (e.g. "+3V3=3.3:0.05:0.5").
// Throws std::invalid_argument on malformed input or non-positive values.
PdnRailTargetSpec parse_pdn_target_spec(std::string_view spec);

// ---------------------------------------------------------------------------
// Read-only board audit entry point & report formatters
// ---------------------------------------------------------------------------

PdnImpedanceReport audit_pdn_impedance(const KiCadPcb& pcb,
                                       const PdnImpedanceOptions& options = {});

std::string format_pdn_impedance_json(const PdnImpedanceReport& report);
std::string render_pdn_impedance_html(const PdnImpedanceReport& report);

}  // namespace kr
