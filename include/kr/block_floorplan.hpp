// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Interactive functional-block floorplan editor, advisory area estimator,
// reference-circuit pin and net matcher, and private-copy placement and route
// preview manager (plan item 428).
//
// Rules:
//  * All lengths and coordinates use micrometres (Y-up in PlacerBoard).
//  * Area and shape estimates are advisory only (estimate_only = true).
//    They are never enforced as hard placement constraints.
//  * Locked parts and connectors never move during edit or preview.
//  * Placement and route previews run on private copies. Cancel leaves the
//    base floorplan unchanged.

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "kr/board.hpp"
#include "kr/geometry.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/layout_match.hpp"
#include "kr/layout_template.hpp"
#include "kr/place_route_loop.hpp"
#include "kr/placement_io.hpp"
#include "kr/placer.hpp"
#include "kr/router.hpp"

namespace kr {

inline constexpr int kBlockFloorplanSchemaVersion = 1;
inline constexpr double kDefaultBlockGapUm = 250.0;
inline constexpr double kDefaultBlockTracePitchUm = 450.0;
inline constexpr double kDefaultBlockTraceAllowanceRatio = 0.25;

// ---------------------------------------------------------------------------
// Advisory block area and shape estimate (never a hard constraint)
// ---------------------------------------------------------------------------

struct BlockEstimateOptions {
    double courtyard_gap_um = kDefaultBlockGapUm;
    double trace_pitch_um = kDefaultBlockTracePitchUm;
    double trace_allowance_ratio = kDefaultBlockTraceAllowanceRatio;
    double target_aspect_ratio = 1.25;
};

struct BlockAreaEstimate {
    std::string block_name;
    bool estimate_only = true;
    bool enforces_hard_constraint = false;

    int member_count = 0;
    int locked_member_count = 0;
    int connected_pad_count = 0;
    int internal_net_count = 0;
    int boundary_net_count = 0;

    double courtyard_area_um2 = 0.0;
    double gap_area_um2 = 0.0;
    double trace_allowance_um2 = 0.0;
    double total_estimated_area_um2 = 0.0;

    double min_member_width_um = 0.0;
    double min_member_height_um = 0.0;
    double suggested_width_um = 0.0;
    double suggested_height_um = 0.0;
    double suggested_aspect_ratio = 1.0;

    std::optional<double> assigned_area_um2;
    double utilization_ratio = 0.0;
    bool undersized = false;
    std::string undersized_reason;
    std::vector<std::string> notes;
};

// Compute an advisory area and shape estimate for one block.
// This estimate is strictly advisory and never adds a hard constraint.
BlockAreaEstimate estimate_block_area(const PlacerBoard& board,
                                      const FloorplanBlock& block,
                                      const BlockEstimateOptions& options = {});

// ---------------------------------------------------------------------------
// Block editing, drag, and resize diagnostics
// ---------------------------------------------------------------------------

enum class BlockResizeAnchor {
    BottomLeft,
    Center,
};

struct BlockEditDiagnostic {
    std::string code;
    std::string block_name;
    std::string part_ref;
    std::string detail;
    bool hard_violation = false;
    bool advisory = false;
};

struct BlockEditResult {
    bool ok = false;
    bool undersized = false;
    std::optional<FloorplanBox> applied_box_um;
    std::optional<BlockAreaEstimate> estimate;
    std::vector<std::string> locked_parts_preserved;
    std::vector<BlockEditDiagnostic> diagnostics;
    std::string error;
};

// ---------------------------------------------------------------------------
// Item 388 manufacturer reference-circuit matcher and deviation report
// ---------------------------------------------------------------------------

enum class ReferenceMatchStatus {
    Matched,
    Partial,
    PinMapMismatch,
    Ambiguous,
};

const char* reference_match_status_name(ReferenceMatchStatus status);

struct ReferenceTemplateSource {
    std::string mpn;
    std::string package;
    std::string device_kind;
    std::string provider;
    bool reviewed = false;
    std::string file;
    std::string title;
    std::string revision;
    std::string sha256;
    std::string source_url;
    std::optional<LayoutCitation> figure;
};

struct ReferencePinMatch {
    std::string pin_number;
    std::string template_pin_name;
    std::string template_function;
    std::string board_pin_function;
    std::string board_net;
    bool matched = false;
};

struct ReferencePartMatch {
    std::string id;
    std::string role;
    std::string kind;
    std::string board_ref;
    int alternatives = 0;
    bool matched = false;
    std::string reason;
};

struct ReferenceDeviation {
    std::string kind;
    std::string pin_number;
    std::string template_name;
    std::string expected;
    std::string actual;
    std::string part_ref;
    std::string detail;
};

struct ReferenceCircuitMatch {
    std::string ic_ref;
    ReferenceMatchStatus status = ReferenceMatchStatus::PinMapMismatch;
    bool accepted_for_placement = false;
    ReferenceTemplateSource source;
    std::vector<ReferencePinMatch> pins;
    std::map<std::string, std::string> matched_nets;
    std::vector<ReferencePartMatch> parts;
    std::vector<ReferenceDeviation> deviations;
    std::vector<std::string> notes;
    std::string summary;
};

struct ReferenceMatchReport {
    std::vector<ReferenceCircuitMatch> matches;
    LayoutPlan accepted_layout_plan;
};

// Match Item 388 templates by pins and nets. Report the exact template source,
// matched pins and nets, and every pin or net deviation.
// A template with a pin map error is never accepted for placement.
ReferenceMatchReport match_reference_circuits(const PlacerBoard& board,
                                              const std::vector<LayoutPartFacts>& facts,
                                              const std::vector<LayoutTemplate>& templates);

// ---------------------------------------------------------------------------
// Private-copy placement and route preview
// ---------------------------------------------------------------------------

struct BlockPreviewOptions {
    PlacerOptions placer_options;
    RouterOptions router_options;
    BlockEstimateOptions estimate_options;
    bool run_route = true;
    bool write_preview_pcb = true;
    bool apply_matched_templates = true;
    std::vector<LayoutTemplate> reference_templates;
    double default_width_um = 250.0;
    double default_clearance_um = 200.0;
    double default_via_diameter_um = 600.0;
    double default_via_drill_um = 300.0;
};

struct BlockRoutePreviewSummary {
    bool ran = false;
    int total_connections = 0;
    int routed_connections = 0;
    int unrouted_connections = 0;
    int vias = 0;
    double total_length_mm = 0.0;
    int verifier_violations = 0;
    bool all_nets_copper_connected = false;
    std::vector<std::string> disconnected_nets;
    bool passed = false;
};

struct BlockPreviewState {
    FloorplanSpec floorplan;
    std::vector<BlockAreaEstimate> estimates;
    std::vector<ReferenceCircuitMatch> reference_matches;

    PlacerReport placer_report;
    PlacerLegalityReport placement_legality;
    std::optional<PlacementLegalityReport> kicad_placement_legality;
    bool placement_legal = false;

    bool locked_part_moved = false;
    std::vector<std::string> moved_locked_parts;
    std::vector<std::string> locked_parts_verified;

    PlacerBoard preview_board;
    std::optional<Board> preview_router_board;
    std::optional<RouteResult> preview_route_result;
    std::string preview_pcb_text;
    BlockRoutePreviewSummary route_summary;

    bool acceptable = false;
    std::vector<std::string> blocking_reasons;
};

// ---------------------------------------------------------------------------
// Interactive functional-block floorplan session
// ---------------------------------------------------------------------------

class BlockFloorplanSession {
public:
    static BlockFloorplanSession from_kicad_pcb(const KiCadPcb& pcb,
                                                const KiCadDesignRules* rules = nullptr);
    static BlockFloorplanSession from_kicad_pcb_text(std::string_view pcb_text,
                                                     const KiCadDesignRules* rules = nullptr);
    static BlockFloorplanSession from_placer_board(const PlacerBoard& board,
                                                   std::vector<LayoutPartFacts> facts = {});

    // Load an exported --floorplan-out JSON document or a FloorplanSpec.
    bool load_floorplan_json(std::string_view json_text, std::string* error = nullptr);
    bool load_floorplan_spec(const FloorplanSpec& spec, std::string* error = nullptr);
    bool reload_floorplan_json(std::string_view json_text, std::string* error = nullptr);

    // Export inferred groups from the attached KiCad board and load them.
    bool load_inferred_from_board(const PlaceRouteLoopOptions& options = {},
                                  std::string* error = nullptr);

    // Save the committed (default) or draft floorplan as schema_version = 1 JSON.
    // Advisory estimates are never written as hard constraints.
    std::string save_floorplan_json(bool use_draft = false) const;

    // Group editing on the draft floorplan.
    BlockEditResult split_block(std::string_view source_block_name,
                                std::string_view new_block_name,
                                const std::vector<std::string>& moved_refs,
                                std::string_view new_domain = {});
    BlockEditResult join_blocks(const std::vector<std::string>& source_block_names,
                                std::string_view joined_name,
                                std::string_view joined_domain = {});

    // Interactive block box placement, drag, and resize with legality checks.
    BlockEditResult set_block_box(std::string_view block_name,
                                  const FloorplanBox& box_um,
                                  bool as_hard_fence = false,
                                  const BlockEstimateOptions& est_opt = {});
    BlockEditResult drag_block(std::string_view block_name,
                               double dx_um,
                               double dy_um,
                               const BlockEstimateOptions& est_opt = {});
    BlockEditResult resize_block(std::string_view block_name,
                                 double new_width_um,
                                 double new_height_um,
                                 BlockResizeAnchor anchor = BlockResizeAnchor::BottomLeft,
                                 const BlockEstimateOptions& est_opt = {});

    // Advisory area and shape estimates for all draft blocks.
    std::vector<BlockAreaEstimate> estimate_all_blocks(
        const BlockEstimateOptions& options = {}) const;

    // Item 388 reference-circuit match report for this board.
    ReferenceMatchReport match_reference_circuits(
        const std::vector<LayoutTemplate>& templates) const;

    // Run placement and route preview on a private copy.
    // Never mutates the base board or committed floorplan.
    const BlockPreviewState& preview_placement_and_route(
        const BlockPreviewOptions& options = {});

    // Commit the pending preview if it passes legality and locked-part checks.
    bool accept_preview(std::string* error = nullptr);

    // Cancel the pending preview. Optionally discard draft edits back to base.
    void cancel_preview(bool discard_draft_edits = true);

    // Read-only state accessors.
    const PlacerBoard& base_board() const { return base_board_; }
    const std::vector<LayoutPartFacts>& part_facts() const { return part_facts_; }
    const FloorplanSpec& committed_floorplan() const { return committed_floorplan_; }
    const FloorplanSpec& draft_floorplan() const { return draft_floorplan_; }
    bool has_pending_preview() const { return pending_preview_.has_value(); }
    const BlockPreviewState* pending_preview() const {
        return pending_preview_ ? &(*pending_preview_) : nullptr;
    }
    bool has_accepted_result() const { return accepted_placed_board_.has_value(); }
    const PlacerBoard* accepted_placed_board() const {
        return accepted_placed_board_ ? &(*accepted_placed_board_) : nullptr;
    }
    const Board* accepted_router_board() const {
        return accepted_router_board_ ? &(*accepted_router_board_) : nullptr;
    }
    const RouteResult* accepted_route_result() const {
        return accepted_route_result_ ? &(*accepted_route_result_) : nullptr;
    }
    const std::string& accepted_pcb_text() const { return accepted_pcb_text_; }

private:
    std::optional<KiCadPcb> base_pcb_;
    std::optional<PlacementBoard> base_placement_;
    std::optional<KiCadDesignRules> design_rules_;
    PlacerBoard base_board_;
    std::vector<LayoutPartFacts> part_facts_;

    FloorplanSpec committed_floorplan_;
    FloorplanSpec draft_floorplan_;
    std::optional<BlockPreviewState> pending_preview_;

    std::optional<PlacerBoard> accepted_placed_board_;
    std::optional<Board> accepted_router_board_;
    std::optional<RouteResult> accepted_route_result_;
    std::string accepted_pcb_text_;
};

// ---------------------------------------------------------------------------
// Deterministic, locale-independent JSON formatters
// ---------------------------------------------------------------------------

std::string format_block_area_estimate_json(const BlockAreaEstimate& estimate);
std::string format_reference_matches_json(const std::vector<ReferenceCircuitMatch>& matches);
std::string format_block_preview_json(const BlockPreviewState& preview);

}  // namespace kr
