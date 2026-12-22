// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Canonical multilayer zone-family semantic signature and drift comparator (plan item 198).
//
// Computes a deterministic semantic digest for every copper pour zone on a native
// KiCad .kicad_pcb (net, stack-ordered expanded copper layers, priority, connect_pads
// mode and clearance, min_thickness, thermal_gap, thermal_bridge_width,
// island_removal_mode, canonical outline polygon vertex digest, and per-layer filled
// copper area and same-net pad contacts). Compares reference and candidate boards to
// emit ZoneSemanticDrift findings when native write-back or format conversion drops a
// copper layer, alters priority nesting, flips connect_pads mode, changes zone settings
// or outline geometry, or loses filled copper or pad contacts in conversion-parity mode.

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include "kr/kicad_pcb.hpp"

namespace kr {

// Stable refusal code emitted when zone semantics drift across write-back or conversion.
inline constexpr const char* kRefCodeZoneSemanticDrift = "referee.zone_semantic_drift";

enum class ZoneDriftKind {
    ZoneMissing,
    ZoneExtra,
    LayersDropped,
    LayersChanged,
    PriorityChanged,
    ConnectPadsChanged,
    SettingsChanged,
    OutlineChanged,
    FilledAreaDrift,
    PadContactDrift,
};

std::string zone_drift_kind_name(ZoneDriftKind kind);

// Per-layer post-refill filled copper summary for one copper zone.
struct ZoneLayerFillSummary {
    std::string layer;
    std::size_t filled_polygon_count = 0;
    std::size_t island_polygon_count = 0;
    double filled_area_um2 = 0.0;
    std::vector<std::string> contacted_pads;  // sorted unique REF.PAD (or REF.PAD#slot)
};

// Canonical semantic signature of one non-keepout copper pour zone.
struct ZoneSemanticSignature {
    std::string uuid;
    std::string name;
    std::string net_name;
    std::vector<std::string> expanded_layers;  // deduplicated, sorted in board copper stack order
    int priority = 0;
    std::string connect_pads_mode = "thermal";  // "thermal", "yes", "no", "thru_hole_only"
    double clearance_um = 200.0;
    double min_thickness_um = 200.0;
    double thermal_gap_um = 250.0;
    double thermal_bridge_width_um = 300.0;
    int island_removal_mode = 0;
    std::string outline_digest;
    std::size_t outline_vertex_count = 0;
    double outline_area_um2 = 0.0;
    bool has_filled_polygons = false;
    std::vector<ZoneLayerFillSummary> layer_fills;
    std::string declaration_digest;
};

// Grouped semantic signature for all copper zones belonging to one net.
struct ZoneFamilySignature {
    std::string net_name;
    std::vector<ZoneSemanticSignature> zones;
    std::vector<std::string> covered_layers;
    std::vector<int> priority_levels;
    std::string family_digest;
};

// Whole-board canonical zone-family signature.
struct BoardZoneSignature {
    int schema_version = 1;
    std::vector<std::string> copper_layers;
    std::vector<ZoneSemanticSignature> zones;
    std::vector<ZoneFamilySignature> families;
    std::string board_digest;

    std::string to_json() const;
};

// One deterministic zone semantic drift finding.
struct ZoneSemanticDrift {
    ZoneDriftKind kind = ZoneDriftKind::SettingsChanged;
    std::string code = kRefCodeZoneSemanticDrift;
    std::string net_name;
    std::string zone_label;
    std::string detail;
    std::vector<std::string> expected_layers;
    std::vector<std::string> actual_layers;
};

// Policy options for zone-family signature comparison.
struct ZoneComparisonOptions {
    double setting_tol_um = 1.0;
    double filled_area_rel_tol = 0.05;
    double filled_area_abs_tol_um2 = 10000.0;  // 0.01 mm^2 floor
    bool check_filled_parity = false;  // true in conversion/downgrade parity checks
    bool allow_extra_zones = false;    // true when routing stages may add new power pours
};

struct ZoneComparisonReport {
    int schema_version = 1;
    bool passed = true;
    std::size_t zones_checked = 0;
    std::size_t families_checked = 0;
    std::vector<ZoneSemanticDrift> drifts;
    BoardZoneSignature reference_signature;
    BoardZoneSignature candidate_signature;

    bool has_kind(ZoneDriftKind kind) const;
    std::string to_json() const;
};

// Compute the canonical zone-family semantic signature of a parsed KiCad board.
BoardZoneSignature compute_board_zone_signature(const KiCadPcb& pcb);

// Compare two canonical board zone signatures.
ZoneComparisonReport compare_board_zone_signatures(const BoardZoneSignature& reference,
                                                   const BoardZoneSignature& candidate,
                                                   const ZoneComparisonOptions& options = {});

// Convenience wrapper that computes signatures for both boards and compares them.
ZoneComparisonReport compare_pcb_zones(const KiCadPcb& reference_pcb,
                                       const KiCadPcb& candidate_pcb,
                                       const ZoneComparisonOptions& options = {});

}  // namespace kr
