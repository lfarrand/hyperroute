// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Single-ended length matching and multi-net bus/group delay matching on native
// KiCad .kicad_pcb boards (plan item 69).
//
// Conventions:
//  * Internal lengths and coordinates are in micrometres (um) in KiCad's native
//    board frame (+X right, +Y down); serialized JSON reports explicit units
//    (mm, ps, ps_per_mm) with schema_version = 1.
//  * Default routing is 100% untouched unless length/delay matching is explicitly
//    requested.
//  * Deterministic across runs and thread counts (-ffp-contract=off, canonical
//    ordering, deterministic UUIDs).
//  * Never silently violates DRC: if physical room is exhausted, keeps the best
//    exact-clearance-verified partial tune and reports exact shortfall_mm /
//    shortfall_ps cleanly.
//  * Marks tuned meander segments with `(locked yes)` and persists protection
//    metadata in lossless board properties so subsequent cleanup or re-tuning
//    passes preserve matched meanders verbatim.

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "kr/diff_pair_inspector.hpp"
#include "kr/diff_pair_tuner.hpp"
#include "kr/geometry.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/xsignal.hpp"

namespace kr {

constexpr int kLengthMatchReportSchemaVersion = 1;

enum class LengthMatchMode {
    Length,
    Time,
};

const char* length_match_mode_name(LengthMatchMode mode);

enum class LengthGroupSource {
    Explicit,
    KiCadTuningProfile,
    AutoDDR,
    JsonConfig,
};

const char* length_group_source_name(LengthGroupSource source);

enum class LengthMatchMemberKind {
    SingleEnded,
    DiffPair,
    PinPair,
};

const char* length_match_member_kind_name(LengthMatchMemberKind kind);

struct LengthMatchGroupSpec {
    std::string name;
    LengthGroupSource source = LengthGroupSource::Explicit;
    std::vector<std::string> net_patterns;
    std::vector<std::string> diff_pair_names;
    std::optional<double> target_length_um;
    std::optional<double> target_delay_ps;
    std::optional<double> tolerance_um;
    std::optional<double> tolerance_ps;
    bool include_diff_pairs = true;
    bool trace_series_components = true;
    // Driver-to-receiver path matching (plan item 366).
    // When driver_pin is set (for example "U1-1" or "U1"), each path from the
    // driver pad to each receiver pad is measured across series two-pad parts,
    // and only exclusive segments of short branches are tuned.
    std::string driver_pin;
    std::vector<std::string> receiver_pins;
    std::optional<double> max_diff_um;
    std::optional<double> max_diff_ps;
};

struct LengthMatchOptions {
    LengthMatchMode mode = LengthMatchMode::Length;
    std::vector<LengthMatchGroupSpec> groups;

    // When `groups` is empty, discover groups from KiCad 10 .kicad_pro tuning
    // profiles and/or automatic DDR2-DDR5 / LPDDR4/5 classification.
    bool use_kicad_tuning_profiles = true;
    bool use_auto_ddr = true;

    // Optional raw .kicad_pro JSON text (parsed for KiCad 10 tuning_profiles and
    // tuning_pattern_settings when supplied or loaded by match_board_lengths_file).
    std::string kicad_pro_json;

    // Default tolerances when a group spec omits explicit values.
    double default_tolerance_um = 250.0;  // 0.25 mm
    double default_tolerance_ps = 2.0;    // 2.0 ps

    // Standing exact-clearance safety margins (AGENTS.md).
    double static_margin_um = 10.0;
    double routed_margin_um = 1.0;

    // 45-degree trombone meander geometry parameters.
    double min_spacing_factor = 2.5;   // Minimum inter-finger gap / track width
    double max_amplitude_um = 3000.0;  // Maximum lateral excursion amplitude
    double min_amplitude_um = 150.0;   // Minimum lateral excursion amplitude
    double lead_margin_um = 250.0;     // Keep meanders clear of segment endpoints
    bool single_sided = false;         // Restrict trombones to one side of the trace

    // Include stackup via-barrel vertical length in physical length matching.
    bool include_via_barrel = true;

    // Protection & cleanup preservation.
    bool lock_tuned_segments = true;
    bool record_protected_metadata = true;
    bool respect_protected = true;

    // Apply KiCad 10 built-in board defaults when .kicad_pro omits a board floor.
    bool use_kicad_default_floors = true;

    // Optional hardware-calibrated propagation delays; falls back to board property,
    // then stackup analytical model, then FR4 estimated fallback.
    std::optional<PairDelayCalibration> calibration;

    // Optional caller-supplied keepout rectangles (in addition to native keepout zones).
    std::vector<Box> extra_keepout_boxes_um;

    // Optional named xSignal definitions, groups, and discovery specs (plan item 408).
    std::optional<XSignalConfig> xsignal_config;
    bool persist_xsignal_properties = false;
    SignalTraceProfiles xsignal_profiles = {};
};

// Quasi-static delay for a homogeneous dielectric and finite-thickness microstrip.
double dielectric_ps_per_mm(double er);
double microstrip_effective_er(double width_um, double height_um, double copper_um, double er);
double microstrip_ps_per_mm(double width_um, double height_um, double copper_um, double er);

// The DSN has no stackup. Use the same FR4 estimates as the native matcher.
double estimated_fr4_ps_per_mm(bool outer);
double estimated_board_thickness_um();

struct LayerDelayModel {
    std::string layer;
    std::string topology = "unknown";  // "microstrip", "stripline", "unknown"
    double effective_er = 1.0;
    double ps_per_mm = 0.0;
    std::string source = "estimated";  // "hardware_calibrated", "stackup_calibrated", "estimated"
};

struct LayerLengthContribution {
    std::string layer;
    double length_um = 0.0;
    double delay_ps = 0.0;
};

struct SeriesChainBreakdown {
    std::vector<std::string> net_names;
    std::vector<std::string> series_components;  // e.g. ["R1"], ["C1"]
    double copper_length_um = 0.0;
    std::vector<LayerLengthContribution> layer_contributions;
    int via_count = 0;
    double via_barrel_length_um = 0.0;
    double via_barrel_delay_ps = 0.0;
    double die_length_um = 0.0;
    EndpointDelay start_package, end_package;
    double series_delay_ps = 0;
    std::optional<double> delay_margin_ps;
    double die_delay_ps = 0.0;
    std::string die_delay_source = "none";
    std::string start_pin, end_pin;
    std::vector<XSignalSeriesBreakdown> series_delays;
    double copper_delay_ps = 0.0;
    double total_length_um = 0.0;
    double total_delay_ps = 0.0;
};

struct MeanderRunRecord {
    std::string net_name;
    std::string layer;
    std::size_t replaced_segment_top_level_index = 0;
    int bump_count = 0;
    double amplitude_um = 0.0;
    double added_length_um = 0.0;
    double added_delay_ps = 0.0;
    int emitted_segment_count = 0;
    std::vector<std::string> locked_segment_uuids;
};

struct GuiSnapshot;
struct GuiCommand;

// One straight run, including its two leads. Distances along the base start
// at base_start_um. The target and tolerance apply to this run alone.
struct LengthPattern {
    std::string id;
    std::string net_name;
    std::string layer;
    std::vector<std::string> member_uuids;
    Vec2 base_start_um, base_end_um;
    double target_um = 0, tolerance_um = 0;
    double begin_um = 0, end_um = 0;
    double amplitude_um = 0, min_amplitude_um = 0, max_amplitude_um = 0;
    int bumps = 0;
    std::string xsignal_name = {};
    bool delay_inputs_changed = false;
    std::optional<XSignalMeasurement> measured_path = {};  // Refreshed on reopen, never serialized.
};

struct LengthPatternEdit {
    std::optional<double> begin_um, end_um, amplitude_um;
};

// Reject damaged records, changed members and duplicate ownership. Stage
// the returned command on the source document to preview it before Accept.
std::vector<LengthPattern> read_length_patterns(const KiCadPcb& pcb, const XSignalAuditOptions& timing = {});
GuiCommand preview_length_pattern(const GuiSnapshot& source, std::string_view id,
                                  const LengthPatternEdit& edit, const XSignalAuditOptions& timing = {});

struct LengthMatchMemberReport {
    std::string name;
    LengthMatchMemberKind kind = LengthMatchMemberKind::SingleEnded;
    std::string driver_pin;
    std::string receiver_pin;

    // Populated for SingleEnded and PinPair; for DiffPair, leg_p and leg_n carry each leg's chain.
    SeriesChainBreakdown chain;
    std::optional<SeriesChainBreakdown> leg_p;
    std::optional<SeriesChainBreakdown> leg_n;

    double initial_length_um = 0.0;
    double achieved_length_um = 0.0;
    double initial_delay_ps = 0.0;
    double achieved_delay_ps = 0.0;
    double shortfall_um = 0.0;
    double shortfall_ps = 0.0;

    int meander_count = 0;
    std::vector<MeanderRunRecord> meander_runs;

    // "untouched", "matched", "shortfall", "protected", "unrouted"
    std::string status = "untouched";
    std::vector<std::string> protected_nets;
    std::vector<std::string> notes;
};

struct LengthMatchGroupReport {
    std::string name;
    LengthGroupSource source = LengthGroupSource::Explicit;
    LengthMatchMode mode = LengthMatchMode::Length;
    std::string driver_pin;

    double target_length_um = 0.0;
    double target_delay_ps = 0.0;
    double tolerance_um = 0.0;
    double tolerance_ps = 0.0;

    bool all_matched = true;
    double max_shortfall_um = 0.0;
    double max_shortfall_ps = 0.0;
    double achieved_spread_um = 0.0;
    double achieved_spread_ps = 0.0;
    int total_meanders = 0;

    std::vector<LengthMatchMemberReport> members;
    std::vector<std::string> protected_nets;
    std::vector<std::string> notes;
};

struct ProtectedLengthNetMetadata {
    std::string group_name;
    std::string member_name;
    std::vector<std::string> nets;
    std::vector<std::string> locked_segment_uuids;
};

struct LengthMatchResult {
    int schema_version = kLengthMatchReportSchemaVersion;
    bool ok = true;
    bool all_matched = true;
    bool modified = false;
    LengthMatchMode mode = LengthMatchMode::Length;

    // "hardware_calibrated", "stackup_calibrated", or "estimated"
    std::string delay_model_status = "estimated";
    std::vector<LayerDelayModel> layer_models;
    std::vector<LengthMatchGroupReport> groups;
    std::vector<std::string> protected_nets;

    std::vector<std::string> model_assumptions;
    std::vector<std::string> warnings;

    KiCadEditSet edits;
    std::string tuned_pcb_text;
};

// Parse one `--length-group` specification:
//   "NAME:PAT1,PAT2[;tol=0.1mm|1.5ps][;target=25mm|150ps][;pair=PAIR_NAME][;driver=REF-PIN][;receivers=P1,P2][;max_diff=0.5mm|5ps][;no-series]"
// Special keywords "auto" and "profiles" return true with `out.name` set to that keyword
// and the corresponding `LengthGroupSource`.
bool parse_length_group_spec(std::string_view spec, LengthMatchGroupSpec& out,
                             std::string* error = nullptr);

// Parse a JSON array or object (`{"groups": [...]}`) of matching group definitions.
bool parse_length_groups_json(std::string_view json_text, std::vector<LengthMatchGroupSpec>& out,
                              std::string* error = nullptr);

// Deterministic auto classification for DDR2-DDR5 / LPDDR4/5 / HyperRAM byte lanes
// (DQ/DQS/DM/RAM_D*), clock pairs (CK/SCK/CLK), and command/address groups.
std::vector<LengthMatchGroupSpec> discover_auto_ddr_groups(const KiCadPcb& pcb);

// Discover matching groups from KiCad 10 .kicad_pro tuning profiles and net classes.
std::vector<LengthMatchGroupSpec> discover_kicad_tuning_profile_groups(
    const KiCadPcb& pcb, const KiCadDesignRules& rules, std::string_view pro_json_text = {});

// Lossless board-property encoding/decoding for protected length-matched nets/segments.
KiCadBoardProperty encode_protected_nets_property(const std::vector<ProtectedLengthNetMetadata>& entries);
std::vector<ProtectedLengthNetMetadata> decode_protected_nets_property(const KiCadBoardProperty& prop,
                                                                       std::string* error = nullptr);
std::vector<ProtectedLengthNetMetadata> read_protected_nets_from_pcb(
    const KiCadPcb& pcb, std::vector<std::string>* warnings = nullptr);

// Match lengths or propagation delays across all configured/discovered groups on `pcb`.
// Strictly deterministic; keeps best DRC-clean partial tune and reports exact shortfall
// whenever physical room is exhausted.
LengthMatchResult match_board_lengths(const KiCadPcb& pcb, const KiCadDesignRules* rules = nullptr,
                                      const LengthMatchOptions& options = {});

// Use the board already read by the caller and load its companion rules and tuning defaults.
LengthMatchResult match_board_lengths_with_project(const KiCadPcb& pcb, const std::string& pcb_path,
                                                    const LengthMatchOptions& options);

// Convenience file wrapper: reads `pcb_path` and companion `.kicad_pro` / `.kicad_dru` rules.
LengthMatchResult match_board_lengths_file(const std::string& pcb_path,
                                           const LengthMatchOptions& options = {});

// Native KiCad copper continuity check (every pad of `net_name` joined by touching
// segments and vias on shared copper layers).
bool verify_length_matched_board_connectivity(const KiCadPcb& pcb, std::string_view net_name);

// Native post-route cleanup / collinear simplification that preserves all locked and
// protected length-matched meander segments verbatim.
NativeCleanupResult cleanup_native_length_matched(const KiCadPcb& pcb,
                                                  const KiCadDesignRules* rules = nullptr,
                                                  const NativeCleanupOptions& options = {});

// Serialize `result` to deterministic versioned JSON (schema_version = 1) with explicit units.
std::string format_length_match_report_json(const LengthMatchResult& result);

}  // namespace kr
