// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Circuit-inferred per-connection design current and per-part power dissipation
// model (Plan Item 44 / Step T3, PR 1 of 2).
//
// Conventions:
//  * All currents are in Amperes (A), voltages in Volts (V), resistances in Ohms,
//    inductances in Henries (H), capacitances in Farads (F), powers in Watts (W),
//    and board coordinates in micrometres (um).
//  * Every inferred figure carries explicit provenance, derivation, assumptions,
//    and confidence class (UpperBound, Estimate, UserOverride, or Unknown).
//  * When part ratings, overrides, and recognized circuit patterns are absent,
//    figures are reported explicitly as Unknown (std::nullopt) — never guessed —
//    so boards without part data route identically to default settings.
//  * All graph walks, Prim MST construction, tie-breaking, and JSON formatting
//    execute in strict deterministic canonical order with std::locale::classic(),
//    independent of machine, OS, or thread count.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "kr/current_sizing.hpp"
#include "kr/geometry.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/operating_power.hpp"

namespace kr {

// ---------------------------------------------------------------------------
// Component, pin, and provenance enumerations
// ---------------------------------------------------------------------------

enum class InferPartKind {
    Unknown,
    Resistor,
    Capacitor,
    Inductor,
    FerriteBead,
    Fuse,
    Diode,
    Led,
    Mosfet,
    Bjt,
    LinearRegulator,
    SwitchingRegulator,
    Connector,
    Ic,
    TestPoint,
};

enum class InferPinRole {
    Unknown,
    PowerIn,
    PowerOut,
    Ground,
    Feedback,
    SwitchNode,
    Gate,
    Drain,
    Source,
    Anode,
    Cathode,
    Passive,
    SensePos,
    SenseNeg,
    Signal,
};

enum class InferVoltageSource {
    Unknown,
    UserSupplied,
    FeedbackDivider,
    RegulatorFixed,
    RailNameConvention,
};

enum class InferPadCurrentRole {
    Unknown,
    Source,
    Sink,
    SeriesPassThrough,
    GroundReturn,
    SignalPassive,
};

enum class InferConfidenceKind {
    Unknown,
    UpperBound,
    Estimate,
    UserOverride,
};

const char* infer_part_kind_name(InferPartKind kind);
const char* infer_pin_role_name(InferPinRole role);
const char* infer_voltage_source_name(InferVoltageSource source);
const char* infer_pad_current_role_name(InferPadCurrentRole role);
const char* infer_confidence_kind_name(InferConfidenceKind kind);

// ---------------------------------------------------------------------------
// Self-contained circuit input model
// ---------------------------------------------------------------------------

struct InferPartRatings {
    std::optional<double> resistance_ohm;
    std::optional<double> resistance_tol_pct;
    std::optional<double> inductance_h;
    std::optional<double> capacitance_f;

    std::optional<double> i_rating_a;           // fuse rating or general max current
    std::optional<double> i_sat_a;              // inductor saturation current
    std::optional<double> dcr_ohm;              // inductor / ferrite bead DC resistance
    std::optional<double> rds_on_ohm;           // MOSFET on-resistance
    std::optional<double> i_max_a;              // MOSFET / diode / LED / device max current
    std::optional<double> v_f_v;                // diode / LED forward voltage

    std::optional<double> v_ref_v;              // regulator feedback reference voltage
    std::optional<double> v_out_nominal_v;      // fixed regulator nominal output voltage
    std::optional<double> i_limit_a;            // regulator output current limit
    std::optional<double> i_quiescent_a;        // regulator quiescent ground current
    std::optional<double> efficiency;           // switching regulator efficiency in (0, 1]
    std::optional<double> dropout_v;            // linear regulator dropout voltage
    std::optional<bool> is_switching;           // explicit switching vs linear selector
    std::optional<double> switching_freq_hz;    // optional f_sw for switching-loss disclosure

    std::optional<double> v_sense_threshold_v;  // current-sense trip voltage V_sense across R_sense
    std::optional<double> pin_i_max_a;          // connector per-pin max current

    std::optional<double> i_supply_max_a;       // IC max supply current
    std::optional<double> i_supply_typical_a;   // IC typical supply current
    std::optional<double> p_max_w;              // explicit IC / part max power
    std::optional<double> p_typical_w;          // explicit IC / part typical power

    std::string source_note;
};

struct InferCircuitPin {
    std::string part_ref;
    std::string pad_number;
    std::string net_name;
    std::string pin_name;
    std::string pin_type;
    InferPinRole role = InferPinRole::Unknown;
    Vec2 position_um;
    std::optional<double> explicit_i_max_a;
    std::optional<double> explicit_i_typical_a;
};

struct InferCircuitPart {
    std::string ref;
    std::string value;
    std::string library_id;
    InferPartKind kind = InferPartKind::Unknown;
    InferPartRatings ratings;
    std::vector<InferCircuitPin> pins;
    FootprintPower footprint_power;
};

struct InferNetTreeEdge {
    std::string net_name;
    std::string from_ref;
    std::string from_pin;
    std::string to_ref;
    std::string to_pin;
};

struct InferCircuitNet {
    std::string name;
    std::vector<std::pair<std::string, std::string>> pins;  // (part_ref, pad_number)
    std::vector<InferNetTreeEdge> explicit_tree;
};

struct InferCircuitBoard {
    std::string name;
    std::vector<InferCircuitPart> parts;
    std::vector<InferCircuitNet> nets;

    const InferCircuitPart* find_part(std::string_view ref) const;
    const InferCircuitNet* find_net(std::string_view net_name) const;
    const InferCircuitPin* find_pin(std::string_view part_ref, std::string_view pad_number) const;
};

// ---------------------------------------------------------------------------
// Overrides and inference options
// ---------------------------------------------------------------------------

struct InferVoltageOverride {
    std::string net_name;
    double voltage_v = 0.0;
    double uncertainty_v = 0.0;
    std::string note;
};

struct InferCurrentOverride {
    std::string net_name;
    std::string from_ref;  // empty from/to applies to all branches on `net_name`
    std::string from_pin;
    std::string to_ref;
    std::string to_pin;
    double current_max_a = 0.0;
    std::optional<double> current_typical_a;
    std::string note;
};

struct InferPowerOverride {
    std::string part_ref;
    double power_max_w = 0.0;
    std::optional<double> power_typical_w;
    std::string note;
};

struct CurrentInferOptions {
    double default_resistor_tol_pct = 2.0;        // +/- 2% feedback-divider tolerance when unset
    double default_switching_efficiency = 0.85;   // flagged fallback when switcher omits efficiency
    double default_power_uncertainty_pct = 15.0;  // nominal uncertainty band for power estimates
    double default_temp_rise_c = kDefaultDeltaTC;
    double default_ambient_temp_c = kDefaultAmbientTC;

    std::vector<InferVoltageOverride> voltage_overrides;
    std::vector<InferCurrentOverride> current_overrides;
    std::vector<InferPowerOverride> power_overrides;
    std::vector<InferNetTreeEdge> explicit_tree_edges;
};

// ---------------------------------------------------------------------------
// Structured inference outputs
// ---------------------------------------------------------------------------

struct RailVoltageEstimate {
    std::string net_name;
    InferVoltageSource source = InferVoltageSource::Unknown;
    bool is_ground = false;
    std::optional<double> voltage_v;
    double uncertainty_v = 0.0;
    std::string derivation;
    std::vector<std::string> source_parts;
};

struct CurrentLimiterRef {
    std::string part_ref;
    std::string kind;    // "fuse", "connector", "regulator_limit", "inductor_sat", "current_sense", ...
    double limit_a = 0.0;
    std::string detail;
};

struct PadCurrentBound {
    std::string net_name;
    std::string part_ref;
    std::string pad_number;
    InferPadCurrentRole role = InferPadCurrentRole::Unknown;
    InferConfidenceKind confidence = InferConfidenceKind::Unknown;
    std::optional<double> max_a;
    std::optional<double> typical_a;
    std::optional<CurrentLimiterRef> tightest_limiter;
    std::vector<CurrentLimiterRef> upstream_limiters;
    std::string derivation;
    std::vector<std::string> assumptions;
};

struct BranchCurrentEstimate {
    std::string net_name;
    std::string from_ref;
    std::string from_pin;
    std::string to_ref;
    std::string to_pin;
    bool from_explicit_tree = false;
    bool is_ground_return = false;
    InferConfidenceKind confidence = InferConfidenceKind::Unknown;
    std::optional<double> max_a;
    std::optional<double> typical_a;
    std::optional<CurrentLimiterRef> governing_limiter;
    std::vector<std::string> downstream_sinks;
    std::string derivation;
    std::vector<std::string> assumptions;
};

struct PartPowerEstimate {
    std::string part_ref;
    std::string part_value;
    InferPartKind kind = InferPartKind::Unknown;
    InferConfidenceKind confidence = InferConfidenceKind::Unknown;
    std::optional<double> power_max_w;
    std::optional<double> power_typical_w;
    double uncertainty_pct = 0.0;
    bool is_upper_bound = false;
    bool missing_switching_loss_term = false;
    std::string derivation;
    std::vector<std::string> assumptions;
    OperatingPower operating_power;
};

struct CurrentInferReport {
    bool ok = true;
    bool has_inferred_data = false;
    std::string board_name;

    int known_voltage_count = 0;
    int unknown_voltage_count = 0;
    int known_branch_count = 0;
    int unknown_branch_count = 0;
    int known_power_count = 0;
    int unknown_power_count = 0;
    int unknown_count = 0;

    std::vector<RailVoltageEstimate> voltages;
    std::vector<PadCurrentBound> pad_bounds;
    std::vector<BranchCurrentEstimate> branches;
    std::vector<PartPowerEstimate> part_powers;
    std::vector<std::string> warnings;
    std::vector<std::string> notes;

    const RailVoltageEstimate* find_voltage(std::string_view net_name) const;
    const PartPowerEstimate* find_part_power(std::string_view part_ref) const;
    std::vector<const BranchCurrentEstimate*> branches_on_net(std::string_view net_name) const;
    const BranchCurrentEstimate* find_branch(std::string_view net_name,
                                             std::string_view ref_a, std::string_view pin_a,
                                             std::string_view ref_b, std::string_view pin_b) const;

    // Export inferred per-connection design currents to Item 17's NetCurrentSpec format.
    // Emits nothing for Unknown branches so boards without part data route unchanged.
    std::vector<NetCurrentSpec> to_net_current_specs(
        double temp_rise_c = kDefaultDeltaTC,
        double ambient_temp_c = kDefaultAmbientTC) const;

    // Deterministic locale-independent JSON report (std::locale::classic()).
    std::string to_json() const;
};

// ---------------------------------------------------------------------------
// Independent validation and underestimate audit
// ---------------------------------------------------------------------------

struct BranchCurrentGroundTruth {
    std::string net_name;
    std::string from_ref;
    std::string from_pin;
    std::string to_ref;
    std::string to_pin;
    double expected_current_a = 0.0;
    std::string source_note;
};

struct PartPowerGroundTruth {
    std::string part_ref;
    double expected_power_w = 0.0;
    std::string source_note;
};

struct BranchAuditEntry {
    std::string net_name;
    std::string from_ref;
    std::string from_pin;
    std::string to_ref;
    std::string to_pin;
    double expected_current_a = 0.0;
    std::optional<double> inferred_current_a;
    std::optional<double> overestimate_ratio;
    bool is_underestimate = false;
    bool is_missing = false;
    std::string cause;
    std::string source_note;
    InferConfidenceKind confidence = InferConfidenceKind::Unknown;
    std::optional<CurrentLimiterRef> governing_limiter;
    std::string derivation;
};

struct PartPowerAuditEntry {
    std::string part_ref;
    double expected_power_w = 0.0;
    std::optional<double> inferred_power_w;
    std::optional<double> overestimate_ratio;
    bool is_underestimate = false;
    bool is_missing = false;
    std::string cause;
};

struct CurrentInferAuditReport {
    bool passed = false;
    int branch_checked_count = 0;
    int branch_underestimate_count = 0;
    int branch_missing_count = 0;
    int power_checked_count = 0;
    int power_underestimate_count = 0;
    int power_missing_count = 0;
    int underestimate_count = 0;
    int missing_count = 0;

    std::optional<double> min_branch_ratio;
    std::optional<double> median_branch_ratio;
    std::optional<double> max_branch_ratio;
    std::optional<double> min_power_ratio;
    std::optional<double> median_power_ratio;
    std::optional<double> max_power_ratio;

    std::vector<BranchAuditEntry> branch_entries;
    std::vector<PartPowerAuditEntry> power_entries;
    std::vector<std::string> underestimates;
    std::size_t unreferenced_branch_count = 0;
    int unknown_branch_count = 0;

    std::string to_json() const;
};

// One fixed operating point. Only a complete, safe final comparison supplies
// per-connection currents to item 17. The first report retains all initial errors.
struct BranchCurrentComparison {
    std::string board_name;
    std::string operating_conditions;
    CurrentInferAuditReport before;
    CurrentInferAuditReport after;
    bool ready_for_sizing = false;
    std::vector<NetCurrentSpec> current_specs;

    std::string to_json() const;
};

// ---------------------------------------------------------------------------
// Deterministic parsers, KiCad adapter, core inference, and audit entry points
// ---------------------------------------------------------------------------

// Parse passive component value strings (e.g. "10k", "2.2k", "4R7", "0.05R", "100mR",
// "40mOhm", "4.7uH", "100nF"). Returns std::nullopt when unrecognized or non-positive.
std::optional<double> parse_resistance_ohm(std::string_view text);
std::optional<double> parse_inductance_h(std::string_view text);
std::optional<double> parse_capacitance_f(std::string_view text);

// Parse fixed-output regulator nominal voltage from part value (e.g. "AMS1117-3.3",
// "TPS7A05-1.8", "LM7805"). Refuses adjustable/unknown part numbers.
std::optional<double> parse_fixed_regulator_voltage_v(std::string_view value_text);

// Parse rail voltage by naming convention ("+3V3", "3.3V", "+5V", "VBUS", "+12V",
// "+24V", "+1V8", "VDD_3V3", "GND" = 0 V, etc.) while strictly rejecting signal names
// ("5V_EN", "3V3_PG", "VBUS_SENSE", "12V_FAULT", etc.).
RailVoltageEstimate parse_rail_name_voltage(std::string_view net_name);

// Read-only adapter extracting footprints, pads, net connections, and passive values
// from a parsed KiCadPcb without inventing missing part ratings.
InferCircuitBoard build_infer_circuit_from_kicad_pcb(const KiCadPcb& pcb);

// Run deterministic circuit-level rail voltage, per-pad bound, per-connection branch
// current, and per-part power dissipation inference.
CurrentInferReport infer_circuit_currents(
    const InferCircuitBoard& board,
    const CurrentInferOptions& opt = {});

// Compare inferred branch currents and part powers against independent ground-truth
// tables, reporting overestimate ratios and listing every underestimate with its cause.
CurrentInferAuditReport audit_current_inference(
    const CurrentInferReport& report,
    const std::vector<BranchCurrentGroundTruth>& branch_truth,
    const std::vector<PartPowerGroundTruth>& power_truth = {},
    double rel_tol = 1e-6);

// Keep the same tree for both passes. Only the audit reads the reference loads.
BranchCurrentComparison compare_branch_currents(
    const InferCircuitBoard& board,
    const CurrentInferOptions& opt,
    const std::vector<BranchCurrentGroundTruth>& references,
    std::string operating_conditions);

}  // namespace kr
