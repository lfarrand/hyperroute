// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Unified EMC pre-compliance risk analysis for FCC Part 15, CISPR 32, and
// CISPR 25 (plan item 406).
//
// Conventions:
//  * Read-only: never modifies the input KiCadPcb or files on disk.
//  * Deterministic: canonical ordering, classic locale, finite-number guards,
//    no thread or hash-order dependence.
//  * Pre-compliance geometry screening only: never turns analytical emission
//    estimates into hard pass/fail chamber compliance claims, and never alters
//    BoardVerdict or routing exit codes.
//  * Kill criterion: when a clock frequency, rise time, or required dielectric
//    input is missing so a harmonic or radiation formula cannot bound its
//    assumptions, report the check as `unassessed` (`emc.unassessed`) and name
//    the missing input rather than inventing a default pass.

#include <cstddef>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "kr/antipad_sliver_audit.hpp"
#include "kr/commutation_loop.hpp"
#include "kr/connector_esd_corridor.hpp"
#include "kr/geometry.hpp"
#include "kr/ground_join_audit.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/parallel_runs.hpp"
#include "kr/signal_boundary_audit.hpp"
#include "kr/via_stubs.hpp"

namespace kr {

struct SiAuditReport;

inline constexpr int kEmcAuditSchemaVersion = 1;

// ---------------------------------------------------------------------------
// 1. Regulatory Profiles and Documented Frequency Bands
// ---------------------------------------------------------------------------

enum class EmcProfile {
    FccPart15ClassB = 0,
    FccPart15ClassA = 1,
    Cispr32ClassB = 2,
    Cispr32ClassA = 3,
    Cispr25 = 4,
};

const char* emc_profile_name(EmcProfile profile);
const char* emc_profile_label(EmcProfile profile);
std::optional<EmcProfile> parse_emc_profile(std::string_view text);

struct EmcFrequencyBand {
    std::string name;
    std::string emission_type;  // "conducted" or "radiated"
    double min_mhz = 0.0;
    double max_mhz = 0.0;
    std::string limit_note;
    std::string standard_clause;
};

// Return the documented conducted and radiated frequency bands for `profile`.
std::vector<EmcFrequencyBand> emc_profile_bands(EmcProfile profile);

// ---------------------------------------------------------------------------
// 2. EMC Rule Codes and Risk Severity Levels
// ---------------------------------------------------------------------------

enum class EmcRuleKind {
    ClockPlaneSplit,
    ReturnPathDiscontinuity,
    SwitchingLoopArea,
    HarmonicBandExposure,
    EdgeRadiationPerimeter,
    SlotAntennaResonance,
    IoEsdDistance,
    CrosstalkCoupling,
    ViaStubResonance,
    GroundJoinRisk,
    Unassessed,
    ShellFloating,
    ShellSingleTab,
    ShellCapOvervoltage,
    EsdReturnCrossing,
};

const char* emc_rule_code_name(EmcRuleKind kind);

enum class EmcSeverity {
    Critical = 0,
    High = 1,
    Medium = 2,
    Low = 3,
    Unassessed = 4,
};

const char* emc_severity_text(EmcSeverity severity);

// ---------------------------------------------------------------------------
// 3. Input Configuration and Options
// ---------------------------------------------------------------------------

struct EmcSignalSpec {
    std::string net;
    std::string source_type = "clock";  // "clock" or "switching_regulator"
    std::optional<double> frequency_mhz;
    std::optional<double> rise_time_ns;

    bool operator==(const EmcSignalSpec&) const = default;
};

struct EmcIoConnectorSpec {
    std::string ref;
    std::string interface_type;  // e.g. "usb", "ethernet", "can", "external_io"
    std::vector<std::string> signal_nets;
    std::vector<std::string> protection_refs;
    std::optional<double> max_protection_distance_mm;

    bool operator==(const EmcIoConnectorSpec&) const = default;
};

// Item 795. Declare the ground plane and the external return pads.
// Use shell_pads for connectors without SHELL or SHIELD pin functions.
struct ShellEsdOptions {
    std::string ground_net = "GND", layer = "In1.Cu";
    std::map<std::string, std::set<std::string>> shell_pads;
    std::map<std::string, std::string> exit_pads;
    std::map<std::string, double> sensitive_ic_a, capacitor_ratings_v;
    double cell_mm = 1, stitch_radius_mm = 2;
    double tab_nh = 0.8, via_nh = 0.2, spike_limit_v = 20;

    bool operator==(const ShellEsdOptions&) const = default;
};

struct EmcAuditOptions {
    EmcProfile profile = EmcProfile::FccPart15ClassB;
    std::vector<EmcSignalSpec> signals;
    std::vector<EmcIoConnectorSpec> io_connectors;
    std::vector<std::string> reference_nets;

    double max_switching_loop_area_mm2 = 25.0;
    double perimeter_margin_mm = 2.0;
    double io_protection_max_mm = 10.0;
    double io_return_max_mm = 5.0;
    double min_slot_length_mm = 1.5;
    int max_harmonics_per_source = 25;
    std::optional<ShellEsdOptions> shell_esd;

    bool operator==(const EmcAuditOptions&) const = default;
};

// Parse strict RFC-8259 JSON configuration for EMC pre-compliance analysis.
// Rejects malformed JSON, duplicate keys, unknown fields, and invalid numbers.
EmcAuditOptions parse_emc_config_json(std::string_view text);

// Pre-computed sub-audit inputs aggregated by `audit_emc`.
// Any null pointer causes `audit_emc` to skip or compute that input as needed.
struct EmcAuditInputs {
    const SiAuditReport* si = nullptr;
    const AntipadSliverAuditReport* antipad_sliver = nullptr;
    const CommutationLoopAuditReport* commutation_loops = nullptr;
    const ParallelRunReport* parallel_runs = nullptr;
    const ViaStubReport* via_stubs = nullptr;
    const SignalBoundaryAuditReport* signal_boundaries = nullptr;
    const GroundJoinAuditReport* ground_joins = nullptr;
};

// ---------------------------------------------------------------------------
// 4. EMC Report Structures
// ---------------------------------------------------------------------------

struct EmcHarmonicEntry {
    int harmonic_order = 1;
    double frequency_mhz = 0.0;
    double relative_envelope_db = 0.0;
    std::vector<std::string> matched_bands;
};

struct EmcHarmonicAnalysis {
    std::string net;
    std::string source_type;  // "clock" or "switching_regulator"
    std::string status = "unassessed";  // "assessed" or "unassessed"
    std::optional<double> frequency_mhz;
    std::optional<double> rise_time_ns;
    std::optional<double> knee_frequency_mhz;
    int odd_harmonics_up_to_knee = 0;
    std::vector<std::string> missing_inputs;
    std::vector<std::string> affected_bands;
    std::vector<EmcHarmonicEntry> harmonics;
    std::string uncertainty_note;
};

struct EmcFinding {
    EmcRuleKind kind = EmcRuleKind::Unassessed;
    EmcSeverity severity = EmcSeverity::Unassessed;
    double risk_score = 0.0;  // 0..100 deterministic screening rank (higher = higher risk)
    std::string source_item;  // e.g. "item_140", "item_191", "item_196", "item_406"
    std::string category;     // e.g. "return_path", "switching_loop", "edge_radiation", "io_filtering"
    std::string net_name;
    std::string reference;
    std::string layer;
    std::optional<Vec2> pos_um;
    std::optional<Vec2> end_um;
    std::optional<double> measured_value;
    std::optional<double> threshold_value;
    std::string units;
    std::string emission_risk_band;
    std::vector<std::string> affected_bands;
    std::vector<std::string> missing_inputs;
    std::string uncertainty_note;
    std::string message;
    std::string remediation;
};

struct EmcNetRiskSummary {
    std::string net_name;
    double max_risk_score = 0.0;
    double total_risk_score = 0.0;
    int finding_count = 0;
    int unassessed_count = 0;
    EmcSeverity worst_severity = EmcSeverity::Low;
    std::vector<std::string> rule_ids;
};

struct EmcUncertaintyBounds {
    bool chamber_compliance_claim = false;
    std::string method_label;
    std::string field_estimate_uncertainty_db;
    std::string slot_frequency_uncertainty;
    std::vector<std::string> unmodeled_factors;
    std::string disclaimer;
};

struct EmcLabTestStep {
    int priority = 1;
    std::string test_name;
    std::string probe_or_setup;
    std::string frequency_band_mhz;
    std::vector<std::string> triggering_rules;
    std::vector<std::string> target_locations;
    std::string objective;
};

struct ShellEsdResult {
    std::string reference, capacitor;
    ShellConnection connection;
    ShellStress contact_4kv, contact_8kv;
    // The 8 kV pulse supplies the peak return current.
    std::optional<double> relative_error;
    std::map<std::string, double> exit_a, courtyard_inflow_a;
};

struct EmcAuditReport {
    int schema_version = kEmcAuditSchemaVersion;
    bool read_only = true;
    EmcProfile profile = EmcProfile::FccPart15ClassB;
    std::string screening_status = "no_geometry_hazards_detected";
    // "findings_detected", "unassessed_inputs", or "no_geometry_hazards_detected".
    // Never claims chamber compliance pass/fail.
    bool chamber_compliance_claim = false;

    int aggregated_item_140_count = 0;
    int aggregated_item_191_count = 0;
    int aggregated_item_193_count = 0;
    int aggregated_item_196_count = 0;
    int aggregated_item_338_count = 0;
    int aggregated_item_340_count = 0;
    int aggregated_item_341_count = 0;
    int aggregated_item_344_count = 0;

    int critical_count = 0;
    int high_count = 0;
    int medium_count = 0;
    int low_count = 0;
    int unassessed_count = 0;

    std::vector<EmcFrequencyBand> profile_bands;
    std::vector<EmcHarmonicAnalysis> harmonic_analyses;
    std::vector<EmcFinding> findings;
    std::vector<EmcNetRiskSummary> net_risks;
    EmcUncertaintyBounds uncertainty_bounds;
    std::vector<EmcLabTestStep> lab_test_plan;
    std::vector<ShellEsdResult> shells;
};

// Run read-only unified EMC pre-compliance risk analysis on `pcb`.
// When `inputs` is null, runs the required sub-audits directly on `pcb`.
EmcAuditReport audit_emc(const KiCadPcb& pcb,
                         const KiCadDesignRules* rules = nullptr,
                         const EmcAuditOptions& options = {},
                         const EmcAuditInputs* inputs = nullptr);

// Deterministic locale-independent JSON object serializer.
std::string format_emc_audit_json(const EmcAuditReport& report, int base_indent = 2);

// Self-contained HTML section fragment for the unified board audit report.
std::string render_emc_audit_html(const EmcAuditReport& report);

// Standalone offline HTML5 pre-compliance report (zero external scripts or URLs).
std::string render_emc_report_html(const EmcAuditReport& report, std::string_view board_name = "");

}  // namespace kr
