// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <complex>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace kr {
struct SpreadClock {
    double hz, triangle_hz, triangle_peak_hz, random_peak_hz, dwell_s;
    std::uint32_t seed;
    // Below the declared threshold the clock folds back and dither stops.
    double load_a, pfm_threshold_a, pfm_hz;
};
struct ClockRecord {
    bool pfm;
    std::vector<double> times_s;
};
std::optional<ClockRecord> spread_clock(const SpreadClock&);

struct IfCalibration {
    double center_hz, rbw_hz, dwell_s, charge_s, discharge_s, gain;
};
struct IfSample {
    double time_s;
    std::complex<double> value; // RF impulse area (V s) or held downconverted IQ (V)
};
enum class ReplayInput { RfImpulses, BasebandIQ };
struct ReplayReading {
    static constexpr std::string_view evidence = "finite-record IF replay";
    double peak_v = 0, average_v = 0, quasi_peak_v = 0;
};
// Four matched IF sections, unity gain at centre, full -6 dB RBW.
// IQ samples are already mixed to centre. RF impulses mix coherently.
std::optional<ReplayReading> replay_if(const IfCalibration&, ReplayInput, std::span<const IfSample>);

struct DataTransition {
    std::uint64_t bit;
    double time_s;
};
enum class RecoveryLoop { FirstOrderV1, GoldenPllV1 };
struct RecoveryConfig {
    RecoveryLoop loop;
    double bit_rate_hz, bandwidth_hz, capture_fraction, acquisition_s;
    std::uint64_t max_gap_ui;
};
struct EyeReplay {
    static constexpr std::string_view evidence = "observed transitions only";
    RecoveryConfig config;
    bool locked = true;
    std::uint64_t longest_gap_ui = 0;
    std::size_t excluded = 0, cycle_slips = 0;
    double fixed_pp_ui = 0, tracking_pp_s = 0, fixed_eye_ui = 0, tracking_eye_ui = 0;
    std::vector<double> phase_error_s;
};
// Unwrapped transition times with known bit indices, e.g. a captured PRBS.
// Fixed UI is the single mean period over the entire record. Only the
// tracking reference adapts to local drift. No extrapolated low-BER tails.
std::optional<EyeReplay> replay_eye(const RecoveryConfig&, std::span<const DataTransition>);
} // namespace kr
