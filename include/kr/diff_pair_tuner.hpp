// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Local differential-pair skew tuning against impedance, mode-conversion,
// clearance, and area budgets on native KiCad .kicad_pcb boards
// (plan item 60 / Step D5).
//
// Conventions:
//  * All lengths and board coordinates are in micrometres (um) in KiCad's
//    native board frame (+X right, +Y down); serialized JSON reports explicit
//    units (mm, mm^2, ps, ohm, dB, percent) with schema_version = 1.
//  * Signed mismatch follows D3's convention: P minus N (negative => P arrives
//    earlier and receives compensation; positive => N arrives earlier).
//  * In-budget guard: pairs already meeting their skew and impedance budgets
//    select MeanderCandidateKind::NoChange and are returned byte-identically
//    untouched (empty KiCadEditSet, tuned_pcb_text == pcb.serialize()).
//  * Candidate topology ranking and EM-effective efficiency heuristics are
//    grounded in Step D4's validated meander topology ranking
//    (A < F [broad] < C [sparse] < C_far [remote] < D [dense] < B [untuned])
//    with explicit uncertainty bounds and hardware-calibration disclaimer.
//    All field-model heuristics stay strictly outside A* search.
//  * Cleanup preservation: tuned meander segments are emitted with
//    `(locked yes)` and tracked in lossless board property metadata so native
//    post-route cleanup / pull-tight preserves them verbatim.

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "kr/diff_pair_inspector.hpp"
#include "kr/diff_pair_router.hpp"
#include "kr/geometry.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/xsignal.hpp"

namespace kr {

constexpr int kDiffPairTunerReportSchemaVersion = 1;

enum class MeanderCandidateKind {
    NoChange,
    LocalSparse,
    BroadTrombone,
    DenseMeander,   // Control: tightly packed serpentine (self-coupling / mode-conversion control)
    RemoteMeander,  // Control: far-from-onset correction (peak local intra-pair skew control)
};

const char* meander_candidate_kind_name(MeanderCandidateKind kind);
bool meander_candidate_is_control(MeanderCandidateKind kind);

struct DiffPairTuneOptions {
    // Inspection options forwarded to D3's inspect_diff_pair().
    DiffPairInspectOptions inspect_options;

    // Standing safety margins (AGENTS.md): 10 um vs static copper/edge/holes,
    // 1 um between our own routed copper.
    double static_margin_um = 10.0;
    double routed_margin_um = 1.0;

    // Optional explicit budget overrides (take precedence over intent/rules/inspect_options).
    std::optional<double> skew_limit_ps;
    std::optional<double> skew_limit_um;
    std::optional<double> peak_local_skew_limit_ps;
    std::optional<double> peak_local_skew_limit_um;
    std::optional<double> uncoupled_length_limit_um;
    std::optional<double> target_impedance_ohm;
    std::optional<double> impedance_tolerance_ohm;

    // D4-calibrated EM-effective skew and mode-conversion / return-loss limits (offline heuristic).
    // When check_em_effective_skew is true and delay is available, skew_limit_ps is also checked
    // against the D4-calibrated effective residual skew (capturing meander self-coupling efficiency).
    bool check_em_effective_skew = true;
    std::optional<double> max_mode_conversion_db;  // e.g. -18.0 dB (more negative is better)
    std::optional<double> max_return_loss_db;      // e.g. -18.0 dB (more negative is better)

    // Available lateral corridor and area budgets.
    std::optional<double> max_excursion_area_mm2;
    double max_amplitude_um = 4000.0;         // Lateral reach ceiling (BroadTrombone)
    double sparse_max_amplitude_um = 1200.0;  // Lateral amplitude ceiling for LocalSparse excursions
    double sparse_min_gap_factor = 3.0;       // Minimum inter-finger gap / width for LocalSparse
    double broad_min_flat_factor = 4.5;       // Minimum flat-top / width for BroadTrombone
    double dense_gap_factor = 1.25;           // Tight inter-finger gap / width for DenseMeander control
    double lead_margin_um = 300.0;            // Keep meander clear of segment endpoints / corners

    // Optional caller-supplied keepout rectangles on the tuning layer (in addition to native keepout zones).
    std::vector<Box> extra_keepout_boxes_um;

    // Cleanup preservation: mark tuned meander segments with (locked yes) and record metadata property.
    bool lock_tuned_segments = true;
    bool record_preserved_metadata = true;

    // Evaluate all candidates (including DenseMeander and RemoteMeander controls) for comparison reporting.
    bool evaluate_controls = true;
    // Controls are comparison-only by default; primary selection considers NoChange, LocalSparse, BroadTrombone.
    bool allow_control_selection = false;
    // Apply KiCad 10 built-in board defaults when .kicad_pro omits a board floor.
    bool use_kicad_default_floors = true;
};

struct MeanderGeometrySummary {
    bool modified = false;
    std::string tuned_leg;  // "P" or "N" (earlier-arriving member)
    std::string tuned_layer;
    std::size_t replaced_segment_top_level_index = 0;
    Vec2 excursion_start_um;
    Vec2 excursion_end_um;
    double onset_distance_from_source_um = 0.0;
    double placement_distance_from_source_um = 0.0;
    double distance_from_onset_um = 0.0;
    int bump_count = 0;
    double amplitude_um = 0.0;
    double longitudinal_span_um = 0.0;
    double inter_finger_gap_um = 0.0;
    double added_length_um = 0.0;
    double target_deficit_um = 0.0;
    double excursion_area_mm2 = 0.0;
    Box copper_bbox_um;
    double copper_bbox_area_mm2 = 0.0;
    int emitted_segment_count = 0;
    int locked_segment_count = 0;
};

struct MeanderCandidateReport {
    MeanderCandidateKind kind = MeanderCandidateKind::NoChange;
    bool is_control = false;
    bool generated = false;
    bool clearance_ok = false;
    bool area_ok = false;
    bool skew_ok = false;
    bool peak_local_skew_ok = false;
    bool impedance_ok = false;
    bool mode_conversion_ok = false;
    bool legal = false;
    bool selected = false;

    MeanderGeometrySummary geometry;

    // Exact D3 post-tuning inspection report on the candidate native .kicad_pcb.
    DiffPairInspectReport inspect;

    // D4-calibrated offline surrogate metrics (strictly outside A*, hardware_calibrated = false).
    double compensation_efficiency_eta = 0.0;
    std::optional<double> em_effective_skew_ps;
    std::optional<double> em_skew_uncertainty_ps;
    std::optional<double> mode_conversion_scd21_rms_db;
    std::optional<double> return_loss_sdd11_max_db;
    double selection_score = 0.0;

    std::vector<std::string> failure_reasons;
    std::vector<std::string> notes;

    // Candidate lossless edit set (empty for NoChange or failed generation).
    KiCadEditSet edits;
};

struct TunedSpanMetadata {
    std::string pair_name;
    std::string tuned_leg;
    std::string tuned_net;
    std::string layer;
    MeanderCandidateKind kind = MeanderCandidateKind::NoChange;
    std::vector<std::string> locked_segment_uuids;
};

// Lossless board-property encoding/decoding for preserved tuned skew-compensation spans.
KiCadBoardProperty encode_tuned_spans_property(const std::vector<TunedSpanMetadata>& spans);
std::vector<TunedSpanMetadata> decode_tuned_spans_property(const KiCadBoardProperty& prop,
                                                           std::string* error = nullptr);
std::vector<TunedSpanMetadata> read_tuned_spans_from_pcb(const KiCadPcb& pcb,
                                                         std::vector<std::string>* warnings = nullptr);

struct DiffPairTuneResult {
    int schema_version = kDiffPairTunerReportSchemaVersion;
    bool hardware_calibrated = false;
    bool hardware_accuracy_claim_withheld = true;
    std::string model_disclaimer;

    std::string pair_name;
    std::string net_p;
    std::string net_n;

    bool ok = false;
    bool in_budget_untouched = false;
    bool modified = false;
    MeanderCandidateKind selected_kind = MeanderCandidateKind::NoChange;

    std::string earlier_leg;  // "P", "N", or "" when balanced
    double initial_length_mismatch_um = 0.0;
    std::optional<double> initial_delay_skew_ps;
    double skew_onset_distance_um = 0.0;

    DiffPairInspectReport baseline_inspect;
    DiffPairInspectReport final_inspect;
    std::vector<MeanderCandidateReport> candidates;

    KiCadEditSet edits;
    std::string tuned_pcb_text;

    std::vector<std::string> refusal_reasons;
    std::vector<std::string> notes;
};

// Tune skew locally on one declared differential pair against skew, impedance, mode-conversion,
// clearance, and area budgets. Deterministic; leaves in-budget pairs byte-identically untouched.
DiffPairTuneResult tune_diff_pair_skew(const KiCadPcb& pcb, const DiffPairIntent& intent,
                                       const KiCadDesignRules* rules = nullptr,
                                       const DiffPairTuneOptions& options = {});

// Convenience wrapper: look up `pair_name` on `pcb` and tune it.
DiffPairTuneResult tune_diff_pair_skew_by_name(const KiCadPcb& pcb, std::string_view pair_name,
                                               const KiCadDesignRules* rules = nullptr,
                                               const DiffPairTuneOptions& options = {});

// Tune intra-pair skew on a differential xSignal pair through series passives
// using the shared 3D Z-stack delay model and multi-side meander distribution.
XSignalTuneResult tune_xsignal_diff_pair_skew(const KiCadPcb& pcb,
                                              const XSignalSpec& pos_xsignal,
                                              const XSignalSpec& neg_xsignal,
                                              const KiCadDesignRules* rules = nullptr,
                                              const XSignalTuneOptions& options = {});

// Serialize `result` to deterministic versioned JSON (schema_version = 1) with explicit units.
std::string format_diff_pair_tune_report_json(const DiffPairTuneResult& result);

// Verify that pad-center-to-pad-center + via-barrel lengths of a tuned differential pair
// before write-back match the lengths re-measured after reloading the saved `.kicad_pcb`
// within `< tolerance_um` (default 1.0 um) across coupled runs, meanders, and paired vias.
DiffPairReloadLengthReport check_tuned_pair_reload_length_invariance(
    const KiCadPcb& original_pcb, const DiffPairIntent& intent,
    const DiffPairTuneResult& tuned, const KiCadDesignRules* rules = nullptr,
    double tolerance_um = 1.0);

// Native post-route cleanup / pull-tight with preservation of locked / tuned skew-compensation spans.
struct NativeCleanupOptions {
    bool respect_locked_tuned_spans = true;
    double static_margin_um = 10.0;
    double routed_margin_um = 1.0;
    bool use_kicad_default_floors = true;
};

struct NativeCleanupResult {
    bool modified = false;
    int preserved_tuned_segments = 0;
    int simplified_segments = 0;
    double length_removed_um = 0.0;
    KiCadEditSet edits;
    std::string cleaned_pcb_text;
    std::vector<std::string> notes;
};

NativeCleanupResult cleanup_native_diff_pair(const KiCadPcb& pcb, const DiffPairIntent& intent,
                                             const KiCadDesignRules* rules = nullptr,
                                             const NativeCleanupOptions& options = {});

}  // namespace kr
