// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/rf_feed_poc_audit.hpp"

#include <complex>
#include <cstddef>
#include <optional>
#include <utility>
#include <vector>

namespace kr {

// Measure the bare choke at this winding current. Use a 50 ohm reference.
// Supply one complex reflection coefficient for each frequency in s11_mhz.
struct PocBiasRow {
    double current_a = 0, inductance_uh = 0;
    std::vector<std::complex<double>> s11;
};

struct PocLadderStage {
    double esr_ohm = 0, winding_pf = 0, saturation_a = 0;
    std::optional<double> parallel_damping_ohm;
    std::vector<PocBiasRow> bias;
};

struct PocLadderEnd {
    std::vector<PocLadderStage> coax_to_supply;
    std::optional<double> blocking_nf;
    double termination_ohm = 0;
    bool block_shorted = false;
};

struct PocBand {
    double low_mhz = 0, high_mhz = 0;
};

struct PocChokeLadder {
    PocLadderEnd source, camera;
    PocBand forward, reverse;
    std::vector<double> s11_mhz;
    std::vector<std::pair<double, double>> cable_mhz_db;
    double supply_v = 0, required_v = 0, current_a = 0;
    double cable_ohm = 0, cable_delay_ns = 0;
    double max_insertion_db = 0, min_return_db = 0;
};

enum class PocFault {
    InvalidInput, MissingBlock, ShortedBlock, ReversedChoke, Saturation, VoltageDrop,
    BiasCoverage, S11Coverage, ModelMismatch, CableCoverage, LowIsolation,
    AntiResonance, InsertionLoss, ReturnLoss
};

enum class PocLocation { Link, Source, Camera, Forward, Reverse };

struct PocDiagnostic {
    PocFault fault;
    PocLocation location = PocLocation::Link;
    std::optional<std::size_t> stage = std::nullopt;  // Stage zero is next to the coax.
    bool operator==(const PocDiagnostic&) const = default;
};

struct PocWinding {
    double current_a, inductance_uh, margin_a, drop_v;
    bool operator==(const PocWinding&) const = default;
};

struct PocBandResult {
    std::vector<PocPoint> sweep, holes;
    double coverage = 0;  // Fraction of the logarithmic band width with both ends at or above 1 kOhm.
};

struct PocLadderReport {
    std::vector<PocDiagnostic> diagnostics;
    std::vector<PocWinding> source, camera;
    double current_a = 0, drop_v = 0, camera_v = 0, margin_v = 0;
    PocBandResult forward, reverse;
    bool passed() const;
};

// Use only the complete report for acceptance. Each band has a separate sweep.
PocLadderReport audit_poc_choke_ladder(const PocChokeLadder&);

} // namespace kr
