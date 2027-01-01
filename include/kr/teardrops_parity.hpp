// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/altium_reader.hpp"
#include "kr/teardrops.hpp"

#include <set>
#include <variant>

namespace kr {

enum class TeardropStyle { Zone, Arc, Track };
enum class TeardropSizingMode { RatioClamped, PercentageOfDiameter, AbsoluteDimension };
enum class TeardropOperation { Add, Update, Remove };
enum class LayerScope { AllCopper, OuterOnly, InnerOnly, Explicit };
enum class TeardropTarget { Pad, Via, TJunction, WidthChange };
enum class TeardropParitySkipReason {
    Disabled,
    OutOfScope,
    ProtectedHighSpeedNet,
    ExistingTeardrop,
    Locked,
    ZoneConnection,
    FilterRatio,
    TooShort,
    TooNarrow,
    InvalidGeometry,
    UnsupportedGeometry,
    ClearanceForeignPad,
    ClearanceForeignTrack,
    ClearanceForeignVia,
    ClearanceForeignZone,
    ClearanceHole,
    ClearanceKeepout,
    ClearanceBoardEdge,
    ClearanceGraphicCopper
};

constexpr double teardrop_mil_to_mm(double mil) {
    return mil * 0.0254;
}

// One record per primitive. The junction ID is common to both sides of a fillet.
// Coordinates use the native board frame (um). opaque holds original importer data.
using TeardropPrimitive = std::variant<AltiumRegion, AltiumArc, AltiumTrack>;
struct AltiumTeardropRecord {
    std::string junction_id;
    TeardropTarget target = TeardropTarget::Pad;
    TeardropStyle style = TeardropStyle::Zone;
    TeardropSizingMode sizing = TeardropSizingMode::RatioClamped;
    double length_percent = 50, width_percent = 100;
    TeardropPrimitive primitive;
    std::string opaque;
    bool locked() const;
};

// Versioned exchange record between the PcbDoc importer and exporter.
std::string serialize_teardrop_record(const AltiumTeardropRecord&);
AltiumTeardropRecord deserialize_teardrop_record(std::string_view);
bool has_teardrop(const std::vector<AltiumTeardropRecord>&, std::string_view junction_id);

struct TeardropParityOptions : TeardropOptions {
    TeardropStyle style = TeardropStyle::Zone;
    TeardropSizingMode sizing = TeardropSizingMode::RatioClamped;
    TeardropOperation operation = TeardropOperation::Add;
    double length_percent = 50, width_percent = 100;
    double length_mm = 0.5, width_mm = 1;
    double min_length_mm = 0.05, min_width_mm = 0.1;
    bool only_when_needed = true, td_onpadinzone = false;
    // Inherit the project's board.design_settings, then apply local object overrides.
    bool board_setup = true;
    std::string project_json;
    std::set<std::string> explicit_keys;
    bool adjust_to_fit = true, allow_asymmetric_fit = true, force_teardrops = false;
    bool enable_through_vias = true, enable_blind_buried_vias = true, enable_microvias = true;
    bool enable_pth_pads = true, enable_round_oval_pads = true, enable_rect_custom_pads = true;
    bool enable_npth_testpoints = false;
    bool enable_t_junctions = true, enable_width_changes = true;
    double width_change_min_ratio = 1.25;
    LayerScope layer_scope = LayerScope::AllCopper;
    std::set<std::string> allowed_layers, net_allowlist, net_denylist, net_class_allowlist;
    std::set<std::string> footprint_allowlist, selected_uuids;
    std::optional<Box> region_bbox_um;
    // This switch controls additional class-name heuristics. Explicit intent always needs opt-in.
    bool skip_protected_high_speed = true, allow_on_high_speed = false;
    // Explicit project intent supplements named pairs, tuning profiles and class metadata.
    std::set<std::string> differential_nets, length_matched_nets, delay_matched_nets, impedance_classes;
    std::vector<AltiumTeardropRecord> imported;
    // Junction discovery can run in parallel. Fits commit in board order, independent of the caller's worker budget.
    unsigned threads = 1;
};

struct TeardropParityPreview;

// Return only verified group members. Do not treat these flanks as extra route length.
std::set<std::string> teardrop_members(const KiCadPcb& pcb);

// All front ends use the same names, units and range checks.
TeardropParityOptions parse_teardrop_options(std::string_view settings, TeardropParityOptions base = {});
TeardropPlanResult teardrop_report(const TeardropParityPreview& preview, const TeardropParityOptions& options);

struct TeardropOptionSpec {
    std::string plan_key, cli_flag, gui_label, type;
};
const std::vector<TeardropOptionSpec>& teardrop_parity_option_specs();

struct TeardropParityJunction {
    std::string id, net, layer, anchor_uuid, track_uuid;
    TeardropTarget target;
    Vec2 contact_um, tangent;
    double length_um = 0, left_width_um = 0, right_width_um = 0; // half widths
    std::optional<TeardropParitySkipReason> skip;
};

struct TeardropParityPreview {
    std::string before, after, before_sha256, after_sha256;
    // KiCad discards manually fitted native zones on refill unless this board-wide
    // switch is on. Undo restores its previous value. Remove leaves settings alone.
    bool enabled_legacy_teardrops = false;
    std::vector<TeardropParityJunction> junctions;
    std::vector<AltiumTeardropRecord> overlay;
    std::size_t added = 0, removed = 0, skipped = 0;
    std::size_t fitted_full_size = 0, fitted_shrunk_symmetric = 0, fitted_shrunk_asymmetric = 0;
    std::size_t shrunk() const { return fitted_shrunk_symmetric + fitted_shrunk_asymmetric; }
    // The preview is Y-down like KiCad. Export a Y-up copy relative to the
    // supplied board origin. Layer and net names remain the caller's mapping.
    std::vector<AltiumTeardropRecord> altium_records(Vec2 origin_um = {}) const;
    bool apply(std::string& live) const;
    bool undo(std::string& live) const;
};

struct TeardropPropertiesDialog {
    TeardropParityOptions options;
    TeardropParityPreview preview(std::string_view live, const KiCadDesignRules* rules = nullptr) const;
};

TeardropParityPreview preview_teardrops(std::string_view live, const TeardropParityOptions& options = {},
                                        const KiCadDesignRules* rules = nullptr);

} // namespace kr
