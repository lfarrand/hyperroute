// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <complex>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace kr {

struct ExtractedSchematicNetlist;

struct SpiceOptions {
    std::string engine = "native";
    const ExtractedSchematicNetlist* schematic = nullptr;
    std::string pex;
    std::vector<std::string> sheet_hashes;
    std::string ibis;  // Local file bytes. The deck supplies the pin map.
    std::size_t max_points = 200000;
    std::string tune;  // ref,series,min,max,metric,node,target
    std::stop_token stop{}; // Cancel a local ngspice probe.
};

enum class SpiceEdge { rise, fall, any };

// Borrow both arrays. Keep them unchanged for the lifetime of the view.
// Real traces use signed values. Complex traces use magnitude for scalar tests.
class SpiceWaveform {
public:
    using Complex = std::complex<double>;
    SpiceWaveform(std::span<const double> x, std::span<const double> y, bool log_x = false);
    SpiceWaveform(std::span<const double> x, std::span<const Complex> y, bool log_x = false);
    Complex at(double x) const;
    std::optional<double> crossing(double level, SpiceEdge edge = SpiceEdge::any) const;
    std::optional<double> bandwidth() const;
    std::optional<double> phase_margin() const;
    double ripple() const;
    double overshoot() const;
    std::optional<double> settling_time(double target, double tolerance) const;
    double rms_noise() const;

private:
    std::span<const double> axis, real;
    std::span<const Complex> samples;
    bool log_axis;
    Complex value(std::size_t i) const;
    double scalar(std::size_t i) const;
    double position(std::size_t i, double fraction) const;
    void validate(std::size_t size) const;
    std::optional<double> falling_gain(double level, bool margin) const;
};

// Check local bytes only. Return the source record for a successful import.
// The optional existing record can supply the source and pin the digest.
std::string lint_spice_model(std::string_view bytes, std::string_view source = {});

// Single-pulse analysis for the PDN audit. The deck step is an upper
// bound. Reject a response that does not converge on finer grids.
struct SpicePulse {
    double minimum, maximum, max_step_s, error_v, guard_s;
    std::optional<double> settling_s;
    std::string reason;
};
SpicePulse simulate_spice_pulse(std::string_view deck, double v_min, double v_max);

struct SpiceProbe {
    std::string node;
    std::vector<std::complex<double>> samples;
    std::map<std::string, double> metrics;
};

struct SpiceResult {
    bool passed = true;
    std::vector<double> axis;
    std::vector<SpiceProbe> probes;
    std::string json;
    std::string html;
    std::string diagnostic;  // Unavailable or failed optional ngspice analysis.
};

// Use one analysis per deck. Invalid input and linear solver failures throw.
// A failed limit or optional analysis returns both reports with passed = false.
SpiceResult simulate_spice(std::string_view deck, const SpiceOptions& options = {});

// Keep the requested probes and accepted row count separate from the data.
// An importer must get these from the experiment and solver, never from a plot.
struct TransientRecord {
    std::string circuit, models, port_map, stimulus, initial_state, start_procedure;
    std::string units = "s, V";
    double start_s{}, stop_s{};
    std::set<std::string> requested;
    std::string engine, version, solver;
    double step_s{};
    std::size_t accepted_points{};
    std::vector<double> time_s;
    std::map<std::string, std::vector<double>> volts;
};

// Run one fixed .tran deck. Return all accepted samples before plot reduction.
TransientRecord simulate_transient_record(std::string_view deck, const SpiceOptions& options = {});

struct SpiceParameter {
    std::string reference;
    double value;  // Positive SI value of a resistor, capacitor or uncoupled inductor.
};

struct SpicePreparation {
    std::size_t preparations{}, solves{}, plans{}, arena_bytes{}, stamp_bytes{};
    std::string fallback;
    bool operator==(const SpicePreparation&) const = default;
};

// One request owns its input snapshot and scratch space. Run trials in order.
// Each run starts from nominal values. A record keeps all transient samples.
class PreparedSpice {
public:
    PreparedSpice(std::string_view deck, const SpiceOptions& options = {}, std::size_t threads = 1);
    ~PreparedSpice();
    SpiceResult run(std::span<const SpiceParameter> changes = {}, TransientRecord* record = nullptr);
    const SpicePreparation& counts() const;

private:
    struct State;
    std::unique_ptr<State> state;
};

// Select common plot rows from a full result. An empty list means keep every row.
std::vector<std::size_t> spice_plot_rows(const SpiceResult& result, std::size_t limit, bool phasors);

enum class TransientDifference { engine, version, solver, step };

// Equality is high. A transition must persist for dwell_s inside the window.
// Apply the gap limit to every sample pair that spans any part of the window.
struct TransientWindow {
    std::string node;
    double begin_s{}, end_s{}, threshold_v{}, dwell_s{}, time_tolerance_s{}, max_gap_s{};
};

struct TransientLimits {
    std::set<TransientDifference> permitted;
    double rms_v{}, peak_v{};
    std::vector<TransientWindow> windows;
};

struct TransientError {
    double rms_v{}, peak_v{}, peak_time_s{};
};

struct TransientComparison {
    std::string verdict;  // pass, fail, different_experiment, invalid or inconclusive
    std::string first_mismatch;
    std::map<std::string, TransientError> errors;
    std::string json;
};

TransientComparison transient_equivalence_check(const TransientRecord& reference,
                                               const TransientRecord& candidate,
                                               const TransientLimits& limits);

}  // namespace kr
