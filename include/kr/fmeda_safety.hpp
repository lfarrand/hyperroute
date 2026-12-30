// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace kr {

enum class FmedaMode { Open, Short, Drift, StuckHigh, StuckLow, Parametric };
enum class FmedaFault {
    Unknown, Safe, SinglePointFault, ResidualFault, LatentMultiPointFault,
    DetectedMultiPointFault, PerceivedMultiPointFault
};
enum class FmedaSource { Unknown, IecTr62380, Sn29500, Supplier };
enum class FmedaAsil { B, C, D };

struct FmedaRevision {
    std::string variant, netlist_sha256, bom_sha256;
    bool operator==(const FmedaRevision&) const = default;
};

struct FmedaComponent {
    std::string block;
    // Redundant channels require explicit layout data. Empty means no such connection.
    std::optional<std::string> rail, package, connector;
    std::optional<double> x_mm, y_mm;
};

struct FmedaTemperature {
    double reference_c{}, activation_ev{};
    std::map<double, double> time_fraction_by_c;
};

struct FmedaWindow {
    double low_v{}, high_v{};  // A sample outside this inclusive band raises the alarm.
};

struct FmedaDiagnostic {
    std::string mechanism, signal;
    std::optional<double> dc_spf, dc_mpf;
    double interval_s{};
    // Supply either measured latency or a window on a simulated probe.
    std::optional<double> measured_s;
    std::optional<FmedaWindow> window;
};

struct FmedaEffect {
    FmedaFault fault = FmedaFault::Unknown;
    std::string consequence;
    std::optional<FmedaDiagnostic> diagnostic;
};

struct FmedaSplit {
    double fraction{};
    std::map<std::string, FmedaEffect> by_goal;
    // Optional resistor fault on a private transient trial. Supply the changed
    // resistance for drift. Open and short use 1 Tohm and 1 microohm.
    bool inject = false;
    std::optional<double> drift_ohm;
};

struct FmedaModel {
    FmedaSource source = FmedaSource::Unknown;
    std::string citation;
    std::optional<double> lambda_fit;  // Failures per billion hours at reference conditions.
    std::optional<FmedaTemperature> temperature;
    std::map<FmedaMode, FmedaSplit> modes;
};

using FmedaPair = std::pair<std::string, std::string>;  // Two distinct RefDes, in lexical order.

struct FmedaGoal {
    FmedaAsil asil = FmedaAsil::D;
    int sil = 3;
    bool type_b = true;  // IEC 61508 Route 1H subsystem type and hardware fault tolerance.
    int hft = 0;
    // Disjoint two-channel cut sets. A shared resource requires an explicit positive beta.
    std::map<FmedaPair, std::optional<double>> beta_ccf;
};

struct FmedaInput {
    FmedaRevision current, evidence;
    double lifetime_h{}, proximity_mm{};
    std::map<std::string, FmedaComponent> bom;  // All safety-relevant fitted references.
    std::map<std::string, FmedaModel> models;
    std::map<std::string, FmedaGoal> goals;
    std::string transient_deck;
};

struct FmedaRates {
    double safe{}, spf{}, rf{}, mpf_l{}, mpf_d{}, mpf_p{};
    double multiple() const { return mpf_l + mpf_d + mpf_p; }
    double total() const { return safe + spf + rf + multiple(); }
};

struct FmedaRow {
    std::string ref, block, goal, reason;
    std::optional<FmedaMode> mode;
    FmedaEffect effect;
    std::optional<double> fraction, base_fit, acceleration, injected_ohm, detection_s;
    std::string detection;  // unmonitored, detected, late or missed
    std::optional<FmedaRates> rates;  // Absent means UNASSESSED.
};

struct FmedaDependency {
    FmedaPair refs;
    std::string common_cause_risk;
    std::optional<double> beta_ccf;
    double common_fit{}, dual_fit{};
};

struct FmedaMetrics {
    FmedaRates rates;
    double spfm{}, lfm{}, pmhf_fit{}, sff{}, dangerous_undetected_fit{};
    double dual_fit{}, common_fit{};
    int max_architectural_sil{};
    bool asil_pass{}, sil_pass{};
};

struct FmedaSummary {
    std::string reason;
    std::vector<FmedaDependency> dependencies;
    std::optional<FmedaMetrics> metrics;
};

struct FmedaReport {
    std::vector<FmedaRow> worksheet;
    std::map<std::string, FmedaSummary> goals;
    std::string json, csv;
};

// Invalid numeric data or ambiguous bindings throw std::invalid_argument.
// Missing or stale evidence leaves the affected summary UNASSESSED.
class FmedaSafetyAnalyzer {
public:
    static FmedaReport analyze(const FmedaInput& input);
};

}  // namespace kr
