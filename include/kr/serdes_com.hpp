// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/sexpr.hpp"
#include "kr/ssc_cdr_replay.hpp"

#include <complex>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace kr {

// One-based Touchstone port numbers, in order of polarity. List each lane's
// TX pair then RX pair. The victim is first, all remaining lanes are aggressors.
struct SerdesPair {
    unsigned positive, negative;
};

struct SerdesFrequency {
    double hz{};
    std::complex<double> sdd21{}, sdd11{}, scd21{};
    std::vector<std::complex<double>> next, fext;  // Coupling into the victim RX.
    double insertion_loss_db{}, return_loss_db{}, ild_db{};
    std::optional<double> icr_db;  // Empty for zero coupled power.
};

enum class CrosstalkEnd { near_end, far_end };

class SerdesChannel {
public:
    // Full single-ended Touchstone 1.x S tables on a uniform grid. DC may
    // be omitted. The delay must fit in the first half of the DFT period.
    static SerdesChannel read(std::string_view bytes, std::vector<SerdesPair> pairs,
                              double max_negative_energy_fraction = 0.01);
    // Separate, independently qualified .s4p coupling measurements must
    // use the victim's reference impedance, grid and end assignments.
    void add_aggressor(const SerdesChannel& path, CrosstalkEnd end);
    const auto& frequencies() const { return frequencies_; }
    const auto& impulse() const { return impulse_; }  // Discrete weights, sum = DC gain.
    std::vector<double> single_bit_response(unsigned samples_per_ui) const;
    double sample_interval_s() const { return dt_; }
    double negative_energy_fraction() const { return negative_; }
    bool extrapolated_dc() const { return extrapolated_; }

private:
    SerdesChannel() = default;
    friend class IbisAmiEngine;
    friend class ComAnalyzer;
    std::vector<SerdesPair> pairs_;
    std::vector<SerdesFrequency> frequencies_;
    std::vector<double> impulse_;
    struct Coupling {
        std::vector<double> impulse;
        CrosstalkEnd end;
        std::string digest;
    };
    std::vector<Coupling> coupling_;
    std::string digest_;
    double dt_{}, z0_{}, negative_{}, tolerance_{};
    bool extrapolated_{};
};

enum class SerdesModulation { nrz, pam4 };
enum class SerdesPattern { prbs7, prbs15 };

struct SerdesEqualizer {
    std::vector<double> ffe{1};  // Earliest coefficient first.
    unsigned main_tap = 0;
    // H(s) = (1+s/wz)/(1+s/wp), both frequencies zero for bypass.
    double ctle_zero_hz = 0, ctle_pole_hz = 0;
    double ctle_dc_db = 0, ctle_second_pole_hz = 0;
};

struct SerdesSettings : SerdesEqualizer {
    SerdesModulation modulation = SerdesModulation::nrz;
    SerdesPattern pattern = SerdesPattern::prbs15;
    unsigned samples_per_ui = 16, symbols = 32767;
    double tx_peak_v = 0.4;
    // Optional reference front end. Set baud to resample a band-limited
    // channel onto this symbol grid (zero preserves the input sample rate).
    double baud = 0, tx_rise_s = 0, rx_bandwidth_hz = 0;
    double noise_density_v2_per_ghz = 0;
    std::vector<double> dfe_limits;  // Absolute limits relative to cursor.
    std::optional<unsigned> phase;   // Sample index within UI, empty for CDR.
    double rj_rms_ui = 0, dj_pp_ui = 0, dcd_pp_ui = 0;
    double rx_noise_rms_v = 0.002, tx_snr_db = 40;
    double next_peak_v = 0.4, fext_peak_v = 0.4;
    double level_mismatch = 1, detector_error_ratio = 1e-5, required_com_db = 3;
    double mask_half_height_v = 0, mask_half_width_ui = 0;
    // Data only. No library names, callbacks or executable payloads.
    std::string ami;
    bool isolated_init = false;  // Require the Linux restricted process for Init.
};

struct SerdesEye {
    double height_v{}, width_ui{};
    std::vector<double> opening_v, ber;  // Worst adjacent gap and bit error probability per phase.
    // [phase][level], from negative to positive. Statistical bounds include
    // bounded distortion. Gaussian tails contribute to BER separately.
    std::vector<std::vector<double>> lower_v, upper_v;
};

struct SerdesResult {
    SerdesEye statistical, measured;
    unsigned phase{};
    double ui_s{}, peak_isi_v{}, noise_rms_v{}, jitter_rms_v{};
    std::vector<double> dfe_v, pulse_v, waveform_v, clock_s;
    std::size_t bits{}, errors{}, mask_hits{};
    std::optional<double> zero_error_upper_95;
    std::string svg() const;
};

// Item 807. The timing eye contains only observed threshold crossings.
// It gives no bit error probability.
struct SerdesClockReplay {
    static constexpr std::string_view evidence = "finite-record timing";
    EyeReplay eye;  // Fixed mean period and tracking clock. Includes the loop settings.
    double nominal_pp_ui{}, nominal_eye_ui{};  // Fixed clock at the specified bit rate.
    double peak_error_s{};  // Largest absolute tracking error after acquisition.
    std::size_t gaps{};  // Intervals with missing transitions after acquisition.
    // This lower bound uses the frequency limit from the first crossing.
    // The linear loop reports its own slip count after acquisition in eye.
    std::uint64_t minimum_slips{};
};

class IbisAmiEngine {
public:
    // Supply the bit index and time of each observed crossing.
    static std::optional<SerdesClockReplay> replay_clock(const RecoveryConfig&,
                                                          std::span<const DataTransition>);
    // IBIS 7.2 parameter tree, with a closed reference-model vocabulary.
    static SNode parse(std::string_view ami);
    static SerdesResult simulate(const SerdesChannel&, const SerdesSettings&);
};

struct ComResult {
    double signal_v{}, interference_v{}, com_db{};
    bool pass{};
    SerdesResult eye;
    std::optional<std::size_t> chosen_equalizer;
    std::string json;
};

class ComAnalyzer {
public:
    // Annex 93A signal / interference quantile at the supplied reference
    // planes. The caller supplies the receiver and clause-specific parameters.
    static ComResult analyze(const SerdesChannel&, const SerdesSettings&);
    // Search a declared set of permitted TX/CTLE settings with the same
    // reference receiver. Retrain the clock and DFE for each candidate.
    static ComResult optimize(const SerdesChannel&, const SerdesSettings&,
                              const std::vector<SerdesEqualizer>& candidates);
};

}  // namespace kr
