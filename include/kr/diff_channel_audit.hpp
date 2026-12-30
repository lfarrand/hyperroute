// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Whole-channel differential-pair topology, multi-net skew, polarity, ESD stub,
// uncoupled pad-launch compensation, and plug-orientation audit (plan item 189).
//
// Conventions:
//  * Strictly read-only: inspecting a .kicad_pcb never modifies the board or file.
//  * Internal lengths and coordinates are in micrometres (um) in KiCad's native
//    board frame (+X right, +Y down); serialized JSON uses explicit units
//    (mm, um, ps, ohm, pct) with schema_version = 1.
//  * Signed mismatch convention is always P minus N (positive means P is longer
//    or later along the traced true-P signal path).
//  * Unknown IC, series-passive, connector, or mux internal package delays are
//    explicitly marked as "unmodeled_package_delay" rather than assumed zero.

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "kr/diff_pair_inspector.hpp"
#include "kr/zone_fill_check.hpp"
#include "kr/geometry.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/xsignal.hpp"

namespace kr {

inline constexpr int kDiffChannelReportSchemaVersion = 1;
inline constexpr double kDefaultHighSpeedMaxStubMm = 1.5;
inline constexpr double kDefaultUncoupledLaunchLimitMm = 1.0;

// ---------------------------------------------------------------------------
// Declarative multi-span differential-channel schema
// ---------------------------------------------------------------------------

struct DiffChannelLegSpec {
    std::string id;
    std::string net_p;
    std::string net_n;
    std::string source_p;  // Pin reference such as "U1.1", "U1:1", or "U1-1"
    std::string load_p;
    std::string source_n;
    std::string load_n;
    std::vector<std::string> esd_pads_p;
    std::vector<std::string> esd_pads_n;

    bool operator==(const DiffChannelLegSpec&) const = default;
};

struct DiffChannelSeriesComponentSpec {
    std::string id;
    std::string kind = "series_passive";  // "series_passive", "common_mode_choke", "esd_inline"
    std::string p_in;
    std::string p_out;
    std::string n_in;
    std::string n_out;
    std::optional<double> package_delay_p_ps;
    std::optional<double> package_delay_n_ps;

    bool operator==(const DiffChannelSeriesComponentSpec&) const = default;
};

struct DiffChannelMuxMappingSpec {
    std::string ref;
    std::string p_in;
    std::string p_out;
    std::string n_in;
    std::string n_out;
    bool polarity_inverted = false;
    std::optional<double> package_delay_p_ps;
    std::optional<double> package_delay_n_ps;

    bool operator==(const DiffChannelMuxMappingSpec&) const = default;
};

struct DiffChannelMuxStateSpec {
    std::string state;  // e.g. "plug_a", "plug_b"
    std::vector<std::string> leg_ids;
    std::vector<DiffChannelMuxMappingSpec> mux_mappings;

    bool operator==(const DiffChannelMuxStateSpec&) const = default;
};

struct DiffChannelSpec {
    std::string name;
    std::string net_class;
    std::optional<double> skew_budget_mm;
    std::optional<double> skew_budget_ps;
    int max_via_asymmetry = 0;
    double max_stub_mm = kDefaultHighSpeedMaxStubMm;
    double uncoupled_launch_limit_mm = kDefaultUncoupledLaunchLimitMm;
    std::optional<double> target_impedance_ohm;
    std::optional<double> impedance_tolerance_ohm;
    std::optional<double> coupled_width_um;
    std::optional<double> coupled_gap_um;
    double gap_tolerance_um = 50.0;
    double min_ref_coverage_pct = 100.0;
    bool allow_polarity_inversion = false;
    std::optional<double> source_package_delay_p_ps;
    std::optional<double> source_package_delay_n_ps;
    std::optional<double> load_package_delay_p_ps;
    std::optional<double> load_package_delay_n_ps;
    std::vector<DiffChannelLegSpec> legs;
    std::vector<DiffChannelSeriesComponentSpec> series_components;
    std::vector<DiffChannelMuxStateSpec> mux_states;

    bool operator==(const DiffChannelSpec&) const = default;
};

// ---------------------------------------------------------------------------
// Audit report structures
// ---------------------------------------------------------------------------

enum class ChannelFindingKind {
    ChannelBarrelSkewExceeded,
    ChannelDelaySkewExceeded,
    ChannelEsdPadDisconnected,
    ChannelEsdStubExceeded,
    ChannelLengthSkewExceeded,
    ChannelOpenLeg,
    ChannelPolarityInversion,
    ChannelReferencePlaneGap,
    ChannelSplitReferencePlane,
    ChannelViaAsymmetry,
    UncompensatedUncoupledLaunch,
    UnmodeledPackageDelay,
};

const char* channel_finding_kind_name(ChannelFindingKind kind);

struct ChannelFinding {
    std::string kind;
    std::string check;
    std::string severity = "error";  // "error", "warning", "info"
    std::string state;
    std::string leg_id;
    std::string leg = "pair";        // "P", "N", or "pair"
    std::string layer;
    std::string component;
    std::optional<Vec2> pos_um;
    std::optional<double> measured_value;
    std::optional<double> limit_value;
    std::string units;
    std::string summary;
};

struct ChannelStubMeasurement {
    std::string leg_id;
    std::string leg;       // "P" or "N"
    std::string net_name;
    std::string pad_ref;   // e.g. "D1.1" or "dangling"
    std::string kind;      // "esd_or_test_pad" or "dangling_stub"
    bool flow_through = false;
    double stub_length_um = 0.0;
    double max_stub_um = kDefaultHighSpeedMaxStubMm * 1000.0;
    bool exceeds_limit = false;
    std::string layer;
    Vec2 tap_pos_um;
    Vec2 end_pos_um;
};

struct ChannelUncoupledLaunchMeasurement {
    std::string leg_id;
    std::string leg;  // "P" or "N"
    std::string layer;
    std::string adjacent_component;
    bool near_fine_pitch_or_series = false;
    std::optional<double> component_min_pitch_um;
    double length_um = 0.0;
    double limit_um = kDefaultUncoupledLaunchLimitMm * 1000.0;
    double launch_width_um = 0.0;
    std::optional<double> coupled_width_um;
    std::optional<double> recommended_se_width_um;
    std::optional<double> uncoupled_z_diff_ohm;
    std::optional<double> target_z_diff_ohm;
    std::optional<double> impedance_tolerance_ohm;
    bool width_compensated = false;
    bool impedance_evaluated = false;
    bool exceeds_limit = false;
    Vec2 start_um;
    Vec2 end_um;
    std::string reason;
};

struct ChannelUnmodeledPackageDelay {
    std::string code = channel_finding_kind_name(ChannelFindingKind::UnmodeledPackageDelay);
    std::string component;
    std::string role;  // "source_ic", "series_passive", "common_mode_choke", "esd_inline", "mux", "load_connector"
    std::string state;
    std::vector<std::string> pins_p;
    std::vector<std::string> pins_n;
    std::string reason;
};

struct ChannelPolarityEvent {
    std::string location;
    std::string kind;  // "leg_swap", "series_component_swap", "mux_swap", "net_label_swap"
    std::string summary;
};

struct ChannelLegAuditReport {
    std::string leg_id;
    std::string net_p;
    std::string net_n;
    std::string source_p;
    std::string load_p;
    std::string source_n;
    std::string load_n;
    bool complete = false;
    bool polarity_inverted_on_leg = false;
    double planar_length_p_um = 0.0;
    double planar_length_n_um = 0.0;
    double planar_mismatch_um = 0.0;  // P - N
    std::optional<double> via_barrel_p_um;
    std::optional<double> via_barrel_n_um;
    std::optional<double> barrel_included_p_um;
    std::optional<double> barrel_included_n_um;
    std::optional<double> barrel_included_mismatch_um;  // P - N
    int vias_p = 0;
    int vias_n = 0;
    int via_asymmetry = 0;  // vias_p - vias_n
    bool delay_available = false;
    std::optional<double> delay_p_ps;
    std::optional<double> delay_n_ps;
    std::optional<double> signed_delay_skew_ps;  // P - N
    DelayCalibrationStatus delay_calibration_status = DelayCalibrationStatus::Unavailable;
    double ref_coverage_p_pct = 0.0;
    double ref_coverage_n_pct = 0.0;
    double ref_coverage_pct = 0.0;
    bool ref_coverage_available = false;
    double ref_gap_length_p_um = 0.0;
    double ref_gap_length_n_um = 0.0;
    int ref_gap_count = 0;
    int split_plane_crossings = 0;
    bool unfilled_zones_present = false;
    std::vector<ChannelStubMeasurement> stubs;
    std::vector<ChannelUncoupledLaunchMeasurement> uncoupled_launches;
    std::vector<std::string> errors;
};

struct ChannelStateAuditReport {
    std::string state;
    CheckStatus overall_status = CheckStatus::Unavailable;
    CheckResult check_connectivity;
    CheckResult check_length_skew;
    CheckResult check_delay_skew;
    CheckResult check_via_balance;
    CheckResult check_polarity;
    CheckResult check_esd_stubs;
    CheckResult check_uncoupled_launch;
    CheckResult check_reference_coverage;

    bool complete = false;
    double total_planar_p_um = 0.0;
    double total_planar_n_um = 0.0;
    double end_to_end_planar_mismatch_um = 0.0;  // P - N
    double sum_abs_leg_planar_mismatch_um = 0.0;
    bool skew_cancelled = false;

    std::optional<double> total_via_barrel_p_um;
    std::optional<double> total_via_barrel_n_um;
    std::optional<double> total_barrel_included_p_um;
    std::optional<double> total_barrel_included_n_um;
    std::optional<double> end_to_end_barrel_included_mismatch_um;  // P - N

    int vias_p = 0;
    int vias_n = 0;
    int via_asymmetry = 0;  // vias_p - vias_n

    bool delay_available = false;
    std::string delay_unavailable_reason;
    std::string delay_scope = "unavailable";
    EndpointDelay source_p, source_n, load_p, load_n;
    std::optional<double> skew_margin_ps;
    bool declared_delays() const;
    std::string package_delay_status = "unmodeled_package_delay";
    bool has_unmodeled_package_delay = false;
    std::optional<double> total_delay_p_ps;
    std::optional<double> total_delay_n_ps;
    std::optional<double> cumulative_signed_delay_skew_ps;  // P - N
    std::vector<ChannelUnmodeledPackageDelay> unmodeled_package_delays;

    int polarity_inversions_count = 0;
    bool end_to_end_polarity_inverted = false;
    std::vector<ChannelPolarityEvent> polarity_events;

    double max_stub_um = 0.0;
    int stub_violations_count = 0;
    int flow_through_pad_count = 0;
    int uncompensated_launch_count = 0;

    double ref_coverage_pct = 0.0;
    bool ref_coverage_available = false;
    int total_ref_gap_count = 0;

    std::vector<ChannelLegAuditReport> legs;
    std::vector<ChannelFinding> findings;
};

struct DiffChannelAuditReport {
    int schema_version = kDiffChannelReportSchemaVersion;
    bool read_only = true;
    std::string channel_name;
    std::string net_class;
    CheckStatus overall_status = CheckStatus::Unavailable;
    std::vector<ChannelStateAuditReport> states;
    std::vector<ChannelFinding> findings;
    std::vector<std::string> warnings;
    ZoneFillCheckReport zone_fill_check;
};

// Inspect one multi-span differential channel across all declared mux/plug states (read-only).
DiffChannelAuditReport inspect_diff_channel(const KiCadPcb& pcb,
                                            const DiffChannelSpec& spec,
                                            const KiCadDesignRules* rules = nullptr,
                                            const DiffPairInspectOptions& options = {});

// Read-only file wrapper: opens `pcb_path` without modifying it on disk.
DiffChannelAuditReport inspect_diff_channel_file(const std::string& pcb_path,
                                                 const DiffChannelSpec& spec,
                                                 const DiffPairInspectOptions& options = {});

// Inspect multiple multi-span differential channels deterministically (read-only).
std::vector<DiffChannelAuditReport> audit_diff_channels(const KiCadPcb& pcb,
                                                        const std::vector<DiffChannelSpec>& specs,
                                                        const KiCadDesignRules* rules = nullptr,
                                                        const DiffPairInspectOptions& options = {});

// Parse a standalone JSON document containing either a RoutingPlan with "channels",
// a wrapper {"schema_version": 1, "channels": [...]}, or a single channel object.
bool parse_diff_channel_specs_json(std::string_view json_text,
                                   std::vector<DiffChannelSpec>& out_channels,
                                   std::vector<std::string>& out_errors);

// Deterministic versioned JSON serializers (schema_version = 1, explicit units).
std::string format_diff_channel_report_json(const DiffChannelAuditReport& report);
std::string format_diff_channels_json(const std::vector<DiffChannelAuditReport>& reports);
std::string format_diff_channels_array_json(const std::vector<DiffChannelAuditReport>& reports);

}  // namespace kr
