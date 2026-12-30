// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <complex>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace kr {

enum class DecapDielectric { X5R, X7R, C0G };

struct DecapPart {
    std::string mpn;
    double nominal_f = 0, tolerance = 0;
    DecapDielectric dielectric = DecapDielectric::X7R;
    std::vector<std::pair<double, double>> retention; // Increasing DC volts, retained fraction.
    // Series R + sL + R_loss*s/(s + 2*pi*knee). The last term is a parallel RL section.
    double esr_ohm = 0, body_h = 0, loss_ohm = 0, knee_hz = 0;
    double rated_rms_a = 0;
    std::int64_t unit_micro = 0; // Millionths of one currency unit.
    std::optional<std::uint64_t> stock;

    // corner = -1, 0 or +1 for minimum, nominal or maximum at the given bias.
    double capacitance(double bias_v, int corner) const;
};

struct DecapPosition {
    double x_mm = 0, y_mm = 0;
    bool operator==(const DecapPosition&) const = default;
};

struct DecapSite {
    std::string ref;
    DecapPosition position;
    double depth_mm = 0, via_pitch_mm = 0, drill_mm = 0;
    double pad_entry_mm = 0, width_mm = 0;
    std::string fitted; // Empty means DNP, including in the returned population.
    std::vector<std::string> approved;
    bool allow_dnp = true;

    double mounting_h() const;
};

struct DecapPort {
    std::string name;
    DecapPosition position;
};

struct DecapTone {
    double hz;
    std::vector<std::complex<double>> rms_a; // One coherent phasor per port.
};

struct DecapProblem {
    std::string rail;
    bool qualified = false; // Explicit, absolute targets and validated model over the requested band.
    std::vector<std::pair<double, double>> target; // Hz, ohms. Linear in log frequency.
    std::vector<double> biases_v;
    double min_c = -55, max_c = 85;
    DecapPosition vrm;
    double vrm_r_ohm = 0, vrm_l_h = 0;
    double plane_f = 0, spreading_h_per_mm = 0, spreading_ohm_per_mm = 0;
    std::vector<DecapPort> ports;
    std::vector<DecapSite> sites;
    std::vector<DecapPart> library;
    std::vector<DecapTone> ripple;
    // Apply this ramp separately at each load, observing every port through stop_s.
    double step_a = 0, rise_s = 0, stop_s = 0, droop_limit_v = 0;
    std::uint64_t build_qty = 1;
    bool enforce_stock = false;
    std::size_t max_populations = 10000, max_corners = 4096;
    unsigned points_per_decade = 100, max_bisections = 30;
};

using DecapPopulation = std::map<std::string, std::string>;

struct DecapPeak {
    std::string drive, sense, corner;
    double hz = 0, ohm = 0, target_ohm = 0;
};

struct DecapAudit {
    DecapPopulation population;
    std::int64_t cost_micro = 0;
    std::size_t skus = 0, corners = 0;
    bool in_stock = true, resolved = true, rechecked = false;
    std::string unresolved_reason;
    DecapPeak worst;
    std::vector<DecapPeak> peaks;
    double droop_v = 0, droop_bound_v = 0, droop_limit_v = 0, ripple_ratio = 0;
    std::map<std::string, double> rms_a;

    bool feasible() const;
};

struct DecapReport {
    std::string rail, status;
    DecapAudit before;
    std::vector<DecapAudit> frontier; // Cheapest first, then fewest lines and lexical population.
    std::vector<std::pair<DecapPopulation, DecapPeak>> rejected_peaks;
    std::map<std::string, std::size_t> unresolved_reasons;
    std::size_t evaluated = 0, unresolved = 0;
    bool complete = false;
    std::optional<std::int64_t> lower_bound_micro;

    std::string json() const;
};

class DecapPopulationOptimizer {
public:
    // Invalid or unqualified input throws std::invalid_argument. No board is modified.
    DecapReport optimize(const DecapProblem& problem) const;
    DecapAudit evaluate(const DecapProblem& problem, const DecapPopulation& population) const;
};

}  // namespace kr
