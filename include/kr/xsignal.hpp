// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// First-class named xSignals through series passive components and differential
// pairs (plan item 408).
//
// Conventions:
//  * Internal lengths and coordinates are in micrometres (um) in KiCad's native
//    board frame (+X right, +Y down). Serialized JSON uses explicit units
//    (mm, ps) with schema_version = 1.
//  * One shared 3D Z-stack delay model (StackupDelayModel) computes effective
//    permittivity, microstrip and stripline trace delay, and traversed via
//    barrel Z-length and Z-delay across xSignal audit, routing, and tuning.
//  * Read-only discovery and audit never change the input KiCadPcb.
//  * Default routing stays unchanged when no xSignals are declared.

#include <cstddef>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "kr/diff_pair_inspector.hpp"
#include "kr/geometry.hpp"
#include "kr/kicad_pcb.hpp"

namespace kr {

inline constexpr int kXSignalSchemaVersion = 1;

enum class XSignalPolarity {
    SingleEnded,
    Positive,
    Negative,
};

const char* xsignal_polarity_name(XSignalPolarity polarity);
std::optional<XSignalPolarity> parse_xsignal_polarity(std::string_view text);

enum class XSignalFindingKind {
    OpenPath,
    PolaritySwap,
    AmbiguousBranch,
    LengthOutOfRange,
    DelayOutOfRange,
    GroupSkewExceeded,
    IntraPairSkewExceeded,
    MissingComponentDelay,
    Unassessed,
};

const char* xsignal_finding_kind_name(XSignalFindingKind kind);

// ---------------------------------------------------------------------------
// First-class xSignal object model
// ---------------------------------------------------------------------------

struct XSignalSeriesComponentSpec {
    std::string ref;                       // e.g. "R1", "C1", "L1", "FB1", "CMC1"
    std::string kind = "series_passive";   // "resistor", "capacitor", "inductor", "ferrite_bead",
                                           // "common_mode_choke", "series_passive"
    std::string in_pin;                    // Optional entry pad number (required for 4-pin chokes)
    std::string out_pin;                   // Optional exit pad number (required for 4-pin chokes)
    std::optional<double> propagation_delay_ps;

    bool operator==(const XSignalSeriesComponentSpec&) const = default;
};

struct XSignalBudget {
    std::optional<double> min_length_mm;
    std::optional<double> max_length_mm;
    std::optional<double> min_delay_ps;
    std::optional<double> max_delay_ps;
    std::optional<double> group_tolerance_mm;
    std::optional<double> group_tolerance_ps;
    std::optional<double> intra_pair_skew_mm;
    std::optional<double> intra_pair_skew_ps;

    bool empty() const {
        return !min_length_mm && !max_length_mm && !min_delay_ps && !max_delay_ps &&
               !group_tolerance_mm && !group_tolerance_ps && !intra_pair_skew_mm && !intra_pair_skew_ps;
    }

    bool has_delay_budget() const {
        return min_delay_ps.has_value() || max_delay_ps.has_value() ||
               group_tolerance_ps.has_value() || intra_pair_skew_ps.has_value();
    }

    bool operator==(const XSignalBudget&) const = default;
};

struct XSignalSpec {
    std::string name;
    std::string class_name;
    std::string group_name;
    std::string start_pin;  // Canonical "REF-PIN" (also accepts "REF.PIN" or "REF:PIN")
    std::vector<XSignalSeriesComponentSpec> series_components;
    std::string end_pin;
    std::string diff_pair_name;
    XSignalPolarity polarity = XSignalPolarity::SingleEnded;
    std::string mate_xsignal;
    std::optional<double> start_package_delay_ps;
    std::optional<double> end_package_delay_ps;
    XSignalBudget budget;
    bool require_declared_delays = false;
    std::vector<std::string> ordered_nets = {};  // Optional binding, checked again on every audit.

    bool operator==(const XSignalSpec&) const = default;
};

// Resolve a linear member set by walking from the declared source. The
// order of a native membership list is not the electrical traversal order.
// Throws std::invalid_argument for a branch, cycle or ambiguous pin.
XSignalSpec resolve_signal_chain(const KiCadPcb& pcb, XSignalSpec path,
                                 const std::vector<std::string>& members);

enum class PassiveKind {
    SeriesResistor,
    AcCapacitor,
    ResistorPack,
    CommonModeChoke,
    Ferrite,
    Unknown,
    Active
};
struct PassiveChannel {
    std::string a, b;
    std::optional<double> delay_ps = {};
};
struct PassiveApproval {
    std::string ref, library_id, value;
    PassiveKind kind;
    std::vector<PassiveChannel> channels;
};
std::string passive_kind_name(PassiveKind kind);
std::string passive_approval_json(const PassiveApproval& approval);
struct PassiveXNet {
    std::vector<std::string> nets; // Ordered from the lexically first terminal.
    std::vector<XSignalSeriesComponentSpec> hops;
    std::vector<std::string> mapping_sha256; // One complete approval digest per hop.
    const std::string& name() const { return nets.at(0); }
    bool operator==(const PassiveXNet&) const = default;
};
struct PassiveDiscovery {
    std::vector<PassiveXNet> paths;
    std::map<std::string, std::string> refused;
    bool operator==(const PassiveDiscovery&) const = default;
};
// Approval is bound to the exact populated instance, footprint and value. A bad
// channel rejects its entire table. Branched/cyclic components have no series path.
PassiveDiscovery discover_passive_xnets(const KiCadPcb&, const std::vector<PassiveApproval>&);

struct XSignalGroupSpec {
    std::string name;
    std::string class_name;
    std::vector<std::string> xsignal_names;
    std::optional<double> target_length_mm;
    std::optional<double> target_delay_ps;
    std::optional<double> tolerance_mm;
    std::optional<double> tolerance_ps;
    std::optional<double> intra_pair_skew_mm;
    std::optional<double> intra_pair_skew_ps;
    bool time_matching = false;

    bool operator==(const XSignalGroupSpec&) const = default;
};

struct XSignalDiscoverySpec {
    std::string name_prefix;
    std::string class_name;
    std::string group_name;
    std::string source_component;       // Component ref ("U1") or pin ("U1-1")
    std::string destination_component;  // Component ref ("U2") or pin ("U2-1")
    std::vector<std::string> source_pins;
    std::vector<std::string> destination_pins;
    std::map<std::string, double> component_delays_ps;
    std::map<std::string, double> package_delays_ps;
    XSignalBudget budget;
    bool discover_diff_pairs = true;
    int max_series_hops = 6;

    bool operator==(const XSignalDiscoverySpec&) const = default;
};

struct XSignalConfig {
    std::vector<XSignalSpec> xsignals;
    std::vector<XSignalGroupSpec> groups;
    std::vector<XSignalDiscoverySpec> discoveries;

    bool empty() const { return xsignals.empty() && groups.empty() && discoveries.empty(); }
    bool operator==(const XSignalConfig&) const = default;
};

// ---------------------------------------------------------------------------
// Shared 3D Z-stack delay model (item 312 equations)
// ---------------------------------------------------------------------------

struct StackupDielectricGap {
    double height_um = 0.0;
    double er = 0.0;
    double barrel_um = 0.0;
};

struct StackupDelayModel {
    std::vector<std::string> copper_layers;
    std::vector<double> copper_thickness_um;
    std::vector<StackupDielectricGap> gaps;  // Empty -> FR4 and 1.6 mm fallback
    std::optional<PairDelayCalibration> calibration;
    bool used_fallback = false;

    static StackupDelayModel build(const KiCadPcb& pcb,
                                   const std::optional<PairDelayCalibration>& cal = std::nullopt);

    int layer_index(std::string_view layer_name) const;
    bool is_outer_layer(int layer_idx) const;
    std::string track_topology(int layer_idx) const;
    double track_effective_er(int layer_idx, double width_um) const;
    double track_ps_per_mm(int layer_idx, double width_um) const;
    double track_ps_per_um(int layer_idx, double width_um) const;

    // Traversed vertical via barrel length (um) and delay (ps) across one adjacent copper gap.
    std::pair<double, double> via_gap_len_um_and_delay_ps(int lower_layer_idx) const;
    // Traversed vertical via barrel length (um) and delay (ps) between two copper layers.
    std::pair<double, double> via_span_len_um_and_delay_ps(std::string_view from_layer,
                                                           std::string_view to_layer) const;

    std::string status_name() const;
};

// ---------------------------------------------------------------------------
// Series passive discovery and automatic xSignal topology discovery
// ---------------------------------------------------------------------------

struct SeriesPassiveLink {
    std::string footprint_ref;
    std::string kind;  // "resistor", "capacitor", "inductor", "ferrite_bead", "common_mode_choke"
    std::string pad_a_number;
    std::string pad_b_number;
    std::string net_a;
    std::string net_b;
    Vec2 pad_a_pos;
    Vec2 pad_b_pos;
};

// Discover deterministic series passive links across two-pin passives (R, C, L, FB)
// and four-pin common-mode chokes (CMC, FL, T, L). Excludes power and ground nets.
std::vector<SeriesPassiveLink> discover_series_passive_links(const KiCadPcb& pcb);

struct XSignalFinding {
    XSignalFindingKind kind = XSignalFindingKind::Unassessed;
    std::string code;
    std::string severity = "error";  // "error", "warning", "info"
    std::string xsignal_name;
    std::string group_name;
    std::string component;
    std::string layer;
    std::optional<Vec2> pos_um;
    std::optional<double> measured_value;
    std::optional<double> limit_value;
    std::string units;
    std::string message;
};

struct XSignalDiscoveryResult {
    std::vector<XSignalSpec> xsignals;
    std::vector<XSignalGroupSpec> groups;
    std::vector<XSignalFinding> findings;
    std::vector<std::string> warnings;
};

// Discover named xSignals deterministically from source-to-destination component or pin
// specifications across series passives and differential pairs.
XSignalDiscoveryResult discover_xsignals(const KiCadPcb& pcb, const XSignalDiscoverySpec& spec);

// ---------------------------------------------------------------------------
// xSignal measurement, audit, JSON, and HTML reporting
// ---------------------------------------------------------------------------

struct XSignalNetSegmentBreakdown {
    std::string net_name;
    std::string layer;
    std::string topology;
    double effective_er = 0.0;
    int segment_count = 0;
    double length_mm = 0.0;
    double delay_ps = 0.0;
};

struct XSignalViaBreakdown {
    std::string net_name;
    Vec2 position_um;
    std::string from_layer;
    std::string to_layer;
    double barrel_length_mm = 0.0;
    double barrel_delay_ps = 0.0;
};

struct XSignalSeriesBreakdown {
    std::string ref;
    std::string kind;
    std::string in_pin;
    std::string out_pin;
    std::string in_net;
    std::string out_net;
    double propagation_delay_ps = 0.0;
    bool delay_declared = false;
    const char* source() const { return delay_declared ? "declared_passive" : "unknown"; }
    bool operator==(const XSignalSeriesBreakdown&) const = default;
};

// Package length is independent physical evidence. When it alone is
// available, estimate flight time with nominal Er=4 (149.896229 um/ps).
struct EndpointDelay {
    std::optional<double> ps;
    std::optional<double> length_um;
    std::string source = "unknown";
    bool declared() const { return ps && (source == "override" || source == "declared_pad_time"); }
    bool operator==(const EndpointDelay&) const = default;
};

std::string delay_value(std::optional<double> ps);
EndpointDelay resolve_endpoint_delay(const KiCadPad& pad, std::optional<double> override_ps = {});

// Optional ordered geometry before the audit groups lengths by net and layer.
struct XSignalStep {
    enum class Kind { Trace, Via, Bridge } kind;
    Vec2 from_um, to_um;
    std::string layer, to_layer, uuid;
    double width_um, length_mm, delay_ps;
    std::string from_pad_uuid, to_pad_uuid;
};

struct XSignalMeasurement {
    std::string name;
    std::string class_name;
    std::string group_name;
    std::string start_pin;
    std::string end_pin;
    std::string diff_pair_name;
    XSignalPolarity polarity = XSignalPolarity::SingleEnded;
    std::string mate_xsignal;

    bool connected = false;
    bool ambiguous_branch = false;
    bool polarity_swapped = false;

    std::vector<std::string> net_names;
    std::vector<XSignalNetSegmentBreakdown> net_segments;
    std::vector<XSignalViaBreakdown> vias;
    std::vector<XSignalStep> path = {};
    std::vector<XSignalSeriesBreakdown> series_components;

    double copper_length_mm = 0.0;
    double copper_delay_ps = 0.0;
    double via_barrel_length_mm = 0.0;
    double via_barrel_delay_ps = 0.0;
    double series_delay_ps = 0.0;
    EndpointDelay start_package, end_package;
    // Keep the path and its limits separate from the live delay data.
    std::string timing_binding, delay_inputs;
    bool delays_declared = false;
    std::optional<double> delay_margin_ps;  // Smallest signed slack across applicable time limits.
    double start_package_delay_ps = 0.0;
    double end_package_delay_ps = 0.0;
    double die_length_mm = 0.0;
    double total_length_mm = 0.0;
    double total_delay_ps = 0.0;

    std::optional<double> intra_pair_skew_mm;
    std::optional<double> intra_pair_skew_ps;
    std::optional<double> group_skew_mm;
    std::optional<double> group_skew_ps;

    std::string delay_model = "estimated_fr4";
    std::string status = "unassessed";  // "pass", "fail", "unassessed"
    std::vector<std::string> notes;
};

struct XSignalGroupAuditSummary {
    std::string name;
    std::vector<std::string> members;
    double min_length_mm = 0.0;
    double max_length_mm = 0.0;
    double spread_length_mm = 0.0;
    double min_delay_ps = 0.0;
    double max_delay_ps = 0.0;
    double spread_delay_ps = 0.0;
    std::optional<double> tolerance_mm;
    std::optional<double> tolerance_ps;
    std::string status = "unassessed";
};

struct XSignalPairAuditSummary {
    std::string diff_pair_name;
    std::string positive_xsignal;
    std::string negative_xsignal;
    double signed_length_skew_mm = 0.0;  // P - N
    double abs_length_skew_mm = 0.0;
    double signed_delay_skew_ps = 0.0;   // P - N
    double abs_delay_skew_ps = 0.0;
    std::optional<double> skew_limit_mm;
    std::optional<double> skew_limit_ps;
    bool polarity_swapped = false;
    std::string status = "unassessed";
};

// Net and layer scoped, so applying a pair profile cannot recalibrate
// unrelated tracks on the same foil.
struct TraceProfileBinding;
struct SignalTraceProfile {
    double width_um, ps_per_mm, effective_er;
    std::string mate = {};
    double gap_um = 0;
    std::shared_ptr<const TraceProfileBinding> binding = {};
};
using SignalTraceProfiles = std::map<std::pair<std::string, std::string>, SignalTraceProfile>;

struct XSignalAuditOptions {
    bool include_via_barrel = true;
    bool read_board_properties = true;
    bool flag_missing_component_delays = true;
    std::optional<PairDelayCalibration> calibration;
    std::vector<XSignalDiscoverySpec> discoveries;
    SignalTraceProfiles profiles = {};
    bool retain_path = false;
};

struct XSignalAuditReport {
    int schema_version = kXSignalSchemaVersion;
    bool read_only = true;
    std::string status = "not_run";  // "not_run", "pass", "fail", "unassessed"
    std::string delay_model = "estimated_fr4";
    std::vector<XSignalMeasurement> xsignals;
    std::vector<XSignalGroupAuditSummary> groups;
    std::vector<XSignalPairAuditSummary> diff_pairs;
    std::vector<XSignalFinding> findings;
    std::vector<std::string> warnings;

    bool empty() const { return xsignals.empty() && findings.empty() && status == "not_run"; }
};

XSignalAuditReport audit_xsignals(const KiCadPcb& pcb,
                                  const std::vector<XSignalSpec>& xsignals,
                                  const std::vector<XSignalGroupSpec>& groups = {},
                                  const XSignalAuditOptions& options = {});

std::string format_xsignal_audit_json(const XSignalAuditReport& report);
std::string render_xsignal_audit_html(const XSignalAuditReport& report);

// ---------------------------------------------------------------------------
// Lossless native board property persistence and JSON config I/O
// ---------------------------------------------------------------------------

KiCadBoardProperty encode_xsignal_property(const XSignalSpec& spec);
std::optional<XSignalSpec> decode_xsignal_property(const KiCadBoardProperty& prop,
                                                   std::string* error = nullptr);
std::vector<XSignalSpec> read_xsignals_from_pcb(const KiCadPcb& pcb,
                                                std::vector<std::string>* warnings = nullptr);

KiCadBoardProperty encode_xsignal_group_property(const XSignalGroupSpec& spec);
std::optional<XSignalGroupSpec> decode_xsignal_group_property(const KiCadBoardProperty& prop,
                                                              std::string* error = nullptr);
std::vector<XSignalGroupSpec> read_xsignal_groups_from_pcb(const KiCadPcb& pcb,
                                                           std::vector<std::string>* warnings = nullptr);

bool parse_xsignal_config_json(std::string_view json_text, XSignalConfig& out,
                               std::vector<std::string>& errors);
std::string serialize_xsignal_config_json(const XSignalConfig& config);

// ---------------------------------------------------------------------------
// xSignal length and delay tuning (distributes meanders across series sides)
// ---------------------------------------------------------------------------

struct XSignalTuneOptions {
    bool time_matching = false;
    bool include_via_barrel = true;
    bool read_board_properties = true;
    bool persist_xsignal_properties = false;
    bool distribute_across_series_sides = true;
    bool lock_tuned_segments = true;
    bool record_protected_metadata = true;
    bool respect_protected = true;
    bool use_kicad_default_floors = true;
    double default_tolerance_mm = 0.25;
    double default_tolerance_ps = 2.0;
    double static_margin_um = 10.0;
    double routed_margin_um = 1.0;
    double min_spacing_factor = 2.5;
    double max_amplitude_um = 3000.0;
    double min_amplitude_um = 150.0;
    double lead_margin_um = 250.0;
    std::optional<PairDelayCalibration> calibration;
    std::vector<Box> extra_keepout_boxes_um;
    SignalTraceProfiles profiles = {};
};

struct XSignalTuneResult {
    int schema_version = kXSignalSchemaVersion;
    bool ok = true;
    bool all_matched = true;
    bool modified = false;
    XSignalAuditReport before_audit;
    XSignalAuditReport after_audit;
    int total_meanders = 0;
    std::vector<std::string> tuned_nets;
    std::vector<std::string> locked_segment_uuids;
    std::vector<std::string> warnings;
    std::vector<std::string> notes;
    KiCadEditSet edits;
    std::string tuned_pcb_text;
};

XSignalTuneResult tune_xsignals(const KiCadPcb& pcb,
                                const XSignalConfig& config,
                                const KiCadDesignRules* rules = nullptr,
                                const XSignalTuneOptions& options = {});

// Route multi-hop differential xSignal pairs across series passives, then tune
// intra-pair skew with the shared 3D Z-stack delay model.
struct XSignalDiffPairRouteResult {
    bool ok = false;
    int hops_requested = 0;
    int hops_routed = 0;
    int total_expansions = 0;
    bool tuned = false;
    XSignalAuditReport audit;
    KiCadEditSet edits;
    std::string routed_pcb_text;
    std::vector<std::string> errors;
    std::vector<std::string> notes;
};

XSignalDiffPairRouteResult route_xsignal_diff_pairs(const KiCadPcb& pcb,
                                                    const XSignalConfig& config,
                                                    const KiCadDesignRules& rules,
                                                    bool tune_skew = true);

}  // namespace kr
