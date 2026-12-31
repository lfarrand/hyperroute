// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <complex>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace kr {

// Item 667. SI units, RMS phasors, exp(+jwt). No compliance verdict.
enum class EmcReceiverProfile { Cispr32A, Cispr32B, Fcc15A, Fcc15B, Cispr25Class3, Cispr25Class5 };
enum class EmcObservation { Conducted, Radiated };
enum class EmcRbw { Automatic, Hz200, Khz9, Khz120, Mhz1 };

struct EmcCalibration {
    double low_hz;
    double high_hz;
    double correction_db;  // additive, constant over this interval
};

struct EmcSwitchingSource {
    double switching_hz = 0;
    double line_step_v = 0;    // open-circuit, signed steps relative to the reference
    double return_step_v = 0;
    double duty = 0.5;         // between the midpoints of the two ramps
    double rise_s = 0;
    double fall_s = 0;
    double spread_fraction = 0;  // uniform frequency dither, +/- fraction of nominal
};

struct EmcCapacitor {
    double capacitance_f = 0;  // zero omits the shunt
    double esr_ohm = 0;
    double esl_h = 0;
};

struct EmcInductor {
    double inductance_h = 0;
    double resistance_ohm = 0;
    double epc_f = 0;  // parallel winding capacitance
};

struct EmcPiFilter {
    EmcCapacitor input;
    EmcInductor series;
    EmcCapacitor output;
};

struct EmcCableMode {
    double source_ohm;
    double characteristic_ohm;
    double termination_ohm;  // radiated only, replaced by the LISN in conducted measurements
    EmcPiFilter filter;
};

struct EmcCable {
    bool reference_conductor = false;
    double length_m = 0;
    double velocity_factor = 1;
    double h_m = 0;         // horizontal pair, receiver at the same height
    double spacing_m = 0;   // conductor separation along the observation direction
    // Modal impedances use Vcm=(V1+V2)/2, Icm=I1+I2, Vdm=V1-V2, Idm=(I1-I2)/2.
    EmcCableMode common{25, 150, 1e6, {}};
    EmcCableMode differential{100, 100, 100, {}};
    EmcInductor ferrite;  // series CM clamp, in parallel with the core loss resistance
    double core_loss_ohm = 1000;
};

struct EmcReceiverFixture {
    EmcReceiverProfile profile = EmcReceiverProfile::Cispr32B;
    EmcObservation observation = EmcObservation::Conducted;
    EmcSwitchingSource source;
    EmcCable cable;
    std::optional<EmcCalibration> source_calibration;
    std::optional<EmcCalibration> detector_calibration;
    double distance_m = 3;       // 3 or 10 m, 1 m for automotive ALSE
    double reflection = -1;      // horizontal electric field, 0 for free space
    double pulse_rate_hz = 0;    // 0 = continuous tone, otherwise repetitive IF impulses
    EmcRbw rbw = EmcRbw::Automatic;
};

enum class EmcEvidence { Analytical, FiniteRecord };

struct EmcDetectorResponse {
    static constexpr auto evidence = EmcEvidence::Analytical;
    double rbw_hz;
    double peak;         // linear envelope factors relative to an undithered tone
    double quasi_peak;
    double average;
};

struct EmcModeResponse {
    std::complex<double> cable_input_ohm;
    std::complex<double> load_v;
    std::complex<double> feed_a;
    std::complex<double> current_integral_am;  // integral along the harness, A m
    double insertion_loss_db;                 // relative to the same unfiltered fixture
};

struct EmcIndication {
    double level_db;
    std::optional<double> limit_db;
    std::optional<double> margin_db;  // limit minus indication
};

struct EmcReceiverReading {
    EmcModeResponse common;
    EmcModeResponse differential;
    std::complex<double> ferrite_ohm;
    // Conducted uses the larger of the two reconstructed 50 ohm port voltages.
    // Radiated uses the magnitude of the coherent broadside field.
    std::string_view units;
    double rbw_hz;
    EmcIndication peak;
    EmcIndication quasi_peak;
    EmcIndication average;
};

struct EmcReceiverResult {
    static constexpr auto evidence = EmcEvidence::Analytical;
    static constexpr bool prescreen_model_only = true;
    static constexpr std::string_view notice = "Accredited EMC chamber verification required.";
    unsigned harmonic;
    double frequency_hz;
    std::string_view withheld_reason;
    std::optional<EmcReceiverReading> reading;
};

// Item 807. Supply the signed area of each short pulse at the receiver port.
// For a sampled voltage, use the sample voltage times the sample interval.
// Sample above the Nyquist rate of the input. Put each sample at its midpoint.
struct EmcPulse {
    double time_s;
    double area_vs;
};

struct EmcReplaySettings {
    double tuned_hz;
    double dwell_s;  // The record starts at zero. Include all quiet time.
    EmcCalibration detector;
    EmcRbw rbw = EmcRbw::Automatic;
    // Set this limit only for one pulse per switching cycle. A longer gap
    // indicates a possible PWM dropout. The gap alone cannot identify the cause.
    double max_pwm_period_s = 0;
};

struct EmcReplayResult {
    static constexpr auto evidence = EmcEvidence::FiniteRecord;
    static constexpr bool prescreen_model_only = true;
    double tuned_hz, dwell_s, rbw_hz;
    double peak_v{}, average_v{}, quasi_peak_v{};  // RMS voltage of an equivalent tone
    double longest_gap_s{};
    bool pwm_dropout{};
};

class EmcSystemReceiverModel {
public:
    // Start with zero filter and detector state. Use at most 100 million
    // detector steps. Supply pulses in time order within the dwell.
    static std::optional<EmcReplayResult> replay(const EmcReplaySettings&,
                                                  std::span<const EmcPulse> pulses);
    // Per conductor, ideal RF ground on supply side. Empty outside the network band.
    static std::optional<std::complex<double>> lisn_impedance(EmcReceiverProfile profile, double hz);
    // Dimensionless detector response, also usable for Band A below the LISN range.
    static std::optional<EmcDetectorResponse> detector(double hz, double pulse_rate_hz,
        EmcRbw rbw = EmcRbw::Automatic, double spread_fraction = 0);
    static EmcReceiverResult measure(const EmcReceiverFixture& fixture, unsigned harmonic);
    // One independent tuned measurement per requested order, in caller order.
    static std::vector<EmcReceiverResult> spectrum(const EmcReceiverFixture& fixture,
                                                    std::span<const unsigned> harmonics);
};

}  // namespace kr
