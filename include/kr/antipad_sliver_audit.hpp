// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Post-refill via-antipad plane-slot audit and same-net etching-sliver audit
// (plan item 191).
//
// Conventions:
//  * All lengths and coordinates use micrometres (um) in the KiCad board frame.
//  * All audit functions are strictly read-only and deterministic.
//  * Serialized JSON and HTML use explicit units (mm, um) and classic locale.

#include <cstddef>
#include <string>
#include <vector>

#include "kr/geometry.hpp"
#include "kr/kicad_pcb.hpp"

namespace kr {

// ---------------------------------------------------------------------------
// 1. Merged Plane Antipad Slot Audit (`merged_plane_antipad_slot`)
// ---------------------------------------------------------------------------

enum class AntipadSlotSource {
    RefilledZonePolygon,
    UnrefilledAntipadUnion,
};

const char* antipad_slot_source_name(AntipadSlotSource source);

struct CrossedSignalTrace {
    std::string net_name;
    std::string signal_layer;
    std::string classification;  // "diff_pair", "clock_high_speed", "switching_loop", "signal"
    Vec2 entry_um;
    Vec2 exit_um;
    double crossing_length_um = 0.0;
};

struct MergedPlaneAntipadSlotFinding {
    std::string code = "merged_plane_antipad_slot";
    std::string severity = "warning";
    AntipadSlotSource source = AntipadSlotSource::RefilledZonePolygon;
    std::string reference_layer;
    std::string reference_net;
    Vec2 start_um;
    Vec2 end_um;
    Vec2 centroid_um;
    double slot_length_um = 0.0;
    double slot_width_um = 0.0;
    double min_web_um = 0.0;
    double required_web_um = 150.0;
    double max_slot_length_um = 1500.0;
    int hole_count = 0;
    std::vector<Vec2> hole_positions_um;
    std::vector<CrossedSignalTrace> crossed_traces;
    std::vector<std::string> crossed_nets;
    std::string reason;
};

struct AntipadSlotAuditOptions {
    double max_slot_length_um = 1500.0;
    double min_web_um = 150.0;
    double default_plane_clearance_um = 200.0;
    double min_crossing_length_um = 50.0;
    bool flag_uncrossed_slots = false;
    bool include_general_adjacent_signals = true;
    std::vector<std::string> reference_nets;
};

// ---------------------------------------------------------------------------
// 2. Same-Net Etching-Sliver Audit (`same_net_etch_sliver`)
// ---------------------------------------------------------------------------

struct SameNetEtchSliverFinding {
    std::string code = "same_net_etch_sliver";
    std::string severity = "warning";
    std::string pair_kind;  // "track_track", "track_pad", "via_track", "via_pad", "via_via"
    std::string net_name;
    std::string layer;
    Vec2 pos_um;
    Vec2 point_a_um;
    Vec2 point_b_um;
    double gap_um = 0.0;
    double min_etch_gap_um = 90.0;
    std::string reference_a;
    std::string reference_b;
    std::string reason;
};

struct SameNetEtchSliverOptions {
    double min_etch_gap_um = 90.0;
    double touch_tolerance_um = 0.5;
};

// ---------------------------------------------------------------------------
// 3. Combined Report, Sorters, and Serializers
// ---------------------------------------------------------------------------

struct AntipadSliverAuditOptions {
    AntipadSlotAuditOptions antipad_slots;
    SameNetEtchSliverOptions etch_slivers;
};

struct AntipadSliverAuditReport {
    int reference_planes_checked = 0;
    int slots_evaluated = 0;
    int nets_checked = 0;
    std::vector<MergedPlaneAntipadSlotFinding> merged_plane_antipad_slots;
    std::vector<SameNetEtchSliverFinding> same_net_etch_slivers;

    int total_findings() const {
        return static_cast<int>(merged_plane_antipad_slots.size() + same_net_etch_slivers.size());
    }
};

std::vector<MergedPlaneAntipadSlotFinding> audit_merged_plane_antipad_slots(
    const KiCadPcb& pcb,
    const KiCadDesignRules* rules = nullptr,
    const AntipadSlotAuditOptions& options = {},
    int* out_planes_checked = nullptr,
    int* out_slots_evaluated = nullptr);

std::vector<SameNetEtchSliverFinding> audit_same_net_etch_slivers(
    const KiCadPcb& pcb,
    const SameNetEtchSliverOptions& options = {},
    int* out_nets_checked = nullptr);

AntipadSliverAuditReport audit_antipad_slots_and_etch_slivers(
    const KiCadPcb& pcb,
    const KiCadDesignRules* rules = nullptr,
    const AntipadSliverAuditOptions& options = {});

std::vector<MergedPlaneAntipadSlotFinding> sorted_merged_plane_antipad_slots(
    const std::vector<MergedPlaneAntipadSlotFinding>& in);

std::vector<SameNetEtchSliverFinding> sorted_same_net_etch_slivers(
    const std::vector<SameNetEtchSliverFinding>& in);

// Format the report as a deterministic JSON object with the given base indent.
std::string format_antipad_sliver_audit_json(const AntipadSliverAuditReport& report,
                                             int base_indent = 2);

// Render the report as a self-contained HTML section body.
std::string render_antipad_sliver_audit_html(const AntipadSliverAuditReport& report);

}  // namespace kr
