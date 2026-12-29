// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/fdtd_multiport_tdr.hpp"

#include <array>
#include <complex>
#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace kr {

enum class RadioVerdict { pass, fail, unresolved };

struct MimoField {
    // Embedded phasors at a common origin. Squared magnitudes are the two
    // components of linear realised gain, already including mismatch and loss.
    std::complex<double> e_theta, e_phi;
};

struct MimoPatterns {
    std::string state;
    double hz = 0;
    bool coherent = false;
    // Uniform midpoint grid, theta in (0, pi), phi in (0, 2*pi), phi fastest.
    std::size_t theta_count = 0, phi_count = 0;
    std::vector<std::vector<MimoField>> ports;
};

struct MimoChannel {
    double xpr = 1;  // Linear incident theta / phi power ratio.
    std::vector<double> density;  // Per steradian on the same grid. Empty means isotropic.
};

struct MimoAntenna {
    double x_mm, y_mm, polarisation_deg;  // Linear axis, modulo 180 degrees.
};

struct MimoDecoupler {
    enum class Kind { neutralisation, ground_slot, parasitic };
    Kind kind;
    double clearance_mm, keepout_mm;
    bool return_path_intact;
    RadioVerdict clearance() const;
    RadioVerdict return_path() const;
};

struct MimoRequest {
    // One solved state per frequency. Change the state ID and supply fresh data
    // after changing terminations, switch/filter settings, bias or shield bonds.
    std::string state;
    FdtdScattering network{};
    std::optional<MimoPatterns> patterns;
    std::optional<MimoChannel> channel;
    std::vector<double> eta_rad;  // Optional per-port evidence, never a substitute for fields.
    double min_isolation_db = 15, max_tarc = 0.31622776601683794;
    // Per relative phase, excluding the repeated full turn. At most one
    // million combinations per drive (100 steps for four ports, 1000 otherwise).
    unsigned phase_steps = 12;
    std::vector<std::vector<double>> drives;  // Amplitude sets. Empty means equal drive.
    std::vector<MimoAntenna> layout;
    double orthogonal_tolerance_deg = 10;
    std::vector<MimoDecoupler> decouplers;
};

struct MimoPair {
    std::size_t first, second;  // Zero-based.
    std::optional<double> ecc, meg_difference_db;
    RadioVerdict balance = RadioVerdict::unresolved;
    std::optional<double> spacing_mm, axis_angle_deg;
    RadioVerdict spacing = RadioVerdict::unresolved, orthogonal = RadioVerdict::unresolved;
};

struct MimoIsolation {
    std::size_t receiver, drive;
    double magnitude, isolation_lower_bound_db;
    RadioVerdict verdict;
};

struct MimoSweep {
    std::vector<double> amplitudes, worst_phase_deg;
    double minimum = 1, maximum = 0;  // Linear TARC over the sampled phase combinations.
    RadioVerdict verdict = RadioVerdict::unresolved;
};

struct MimoReport {
    std::string state, field_status;
    double hz, min_isolation_db, isolation_floor, max_tarc, orthogonal_tolerance_deg;
    std::optional<double> xpr;
    unsigned phase_steps;
    std::vector<std::optional<double>> meg;  // Linear.
    std::vector<MimoPair> pairs;
    std::vector<MimoIsolation> isolation;
    std::vector<MimoSweep> tarc;
    std::vector<MimoDecoupler> decouplers;
    std::string json() const;
    std::string html() const;
};

class MimoAnalyzer {
public:
    static MimoReport analyze(const MimoRequest&);
};

struct RadioPath {
    double isolation_db, rejection_db;  // Positive antenna isolation and additional path loss.
};

struct RadioHarmonic {
    double suppression_dbc;  // Positive suppression relative to TX power.
    RadioPath path;  // At the harmonic, independent of the carrier.
};

struct RadioTransmitter {
    std::string name;
    double hz = 0, bandwidth_hz = 0, power_dbm = 0;
    RadioPath carrier{};
    // Flat spectral density at the victim frequency and coupling to the RX
    // antenna. The victim's in-band insertion loss is counted separately.
    std::optional<double> noise_dbm_hz;
    std::optional<RadioPath> noise_path;
    std::array<std::optional<RadioHarmonic>, 2> harmonics{};  // Second and third.
};

struct CoexistenceRequest {
    // All transmitters active together, one victim and one solved hardware state.
    std::string state, receiver;
    double hz = 0, bandwidth_hz = 0;
    double filter_loss_db = 0, lna_nf_db = 0, max_desense_db = 1;
    // Limits at the LNA input. Use a measured blocker ceiling and/or P1dB.
    std::optional<double> blocker_dbm, p1db_dbm, iip3_dbm, in_band_limit_dbm;
    std::vector<RadioTransmitter> transmitters;
};

struct RadioBudget {
    std::string source, mechanism;
    double hz;
    // Individual and total noise powers are integrated over the victim band.
    // Positive margin means headroom. Required isolation assumes fixed path rejection.
    std::optional<double> input_dbm, limit_dbm, required_isolation_db, margin_db;
    RadioVerdict verdict = RadioVerdict::unresolved;
};

struct CoexistenceReport {
    std::string state, receiver;
    double hz, bandwidth_hz, system_nf_db, max_desense_db;
    std::optional<double> degradation_db;
    std::vector<RadioBudget> budgets;
    RadioVerdict verdict = RadioVerdict::unresolved;
    std::string json() const;
    std::string html() const;
};

class CoexistenceAuditor {
public:
    static CoexistenceReport audit(const CoexistenceRequest&);
};

}  // namespace kr
