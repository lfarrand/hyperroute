// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once

#include "kr/board.hpp"
#include "kr/caf_surface_migration.hpp"
#include "kr/fmeda_safety.hpp"

#include <array>
#include <limits>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace kr::dfa {

// Give one function and one disjoint pair in each study. Use the order in beta_ccf.
enum class Path { power, timing, heat, strain, electromagnetic, local, migration };
struct Channel {
    std::string signal_pin, supply_pin, return_pin;
    // Map each clock, reset or supervisor pin to its source reference on that net.
    std::map<std::string, std::string> timing_sources;
    std::string connector_pin;
    std::string coverage_proof;
    double proof_test_h = 0; // A complete test of faults that remain latent.
};

struct Cause {
    std::string event, source;
    double beta = 0; // Fraction of the smaller multiple-point rate.
};

inline constexpr double unknown = std::numeric_limits<double>::quiet_NaN();
struct Physical {
    std::string source; // Identify the layout, field data, limits and separation review.
    double transfer_ohm = unknown, step_a = unknown, supply_margin_v = unknown;
    Vec2 hotspot_mm{unknown, unknown};
    double hot_radius_mm = unknown;
    double sample_radius_mm = unknown, strain_limit = unknown;
    double mutual_h = unknown, slew_a_s = unknown;
    double mutual_f = unknown, slew_v_s = unknown, victim_ohm = unknown, noise_margin_v = unknown;
    double bridge_mm = unknown;
    migration::Study environment; // Holes A and B are at the two signal pads.
};

struct HighDemand {
    std::string source;
    double proof_test_h = 0, repair_h = 0;
};

struct Study {
    FmedaInput safety;
    std::array<Channel, 2> channels;
    Physical physical;
    // Give the source for the background beta, even if its value is zero.
    std::string background_source;
    std::map<Path, Cause> causes; // Use the same event ID for paths with one initiator.
    HighDemand iec;
};

struct Witness {
    Path path;
    std::string feature, event;
    double value, limit;
};

struct Cut {
    Cause cause;
    double fit;
};

struct Contribution {
    FmedaRow row;
    FmedaSource source;
    std::string citation, coverage_proof;
    double exposure_h;             // Mean time to the next complete test.
    double dual_fit, iec_dual_fit; // This mode fails first.
};

struct Iso26262 {
    double spfm, lfm, dual_fit, pmhf_fit;
};

struct Iec61508 {
    double safe_fraction, dangerous_detected_fit, dangerous_undetected_fit;
    double dual_fit, high_demand_per_h;
};

struct Metrics {
    FmedaRates rates;
    double beta, common_fit;
    Iso26262 iso;
    Iec61508 iec;
};

struct Dossier {
    std::string unassessed;
    FmedaRevision revision;
    std::string goal, physical_source, background_source;
    std::array<std::string, 2> signal_contacts;
    FmedaPair refs;
    HighDemand iec;
    std::vector<Witness> witnesses;
    std::vector<Cut> cuts;
    std::vector<Contribution> worksheet;
    std::optional<Metrics> metrics;
};

// An offline screen. No integrity level or certification follows from these results.
Dossier assess(const Board&, const Study&, unsigned workers = 1);

} // namespace kr::dfa
