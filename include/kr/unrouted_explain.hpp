// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Scoped unroutability explanations from bounded window models (Plan Item 130).
//
// Conventions:
//  * Zero external dependencies; strictly deterministic across platforms and thread counts.
//  * Bounded window UNSAT cores report strictly the minimal contending net set, their
//    contended cells/tracks/vias (with layer and um coordinates), the window bounding box,
//    and the per-net candidate counts K.
//  * Strict wording contract:
//      - Bounded window UNSAT cores state "no solution among K candidates in this window".
//      - "no path" is permitted ONLY when an obstacle-only bare-board reachability search
//        (ignoring movable copper of other nets) proves zero legal path exists.
//      - "unroutable" and "infeasible" are never emitted without a bare-board proof.

#include <cstdint>
#include <string>
#include <vector>

#include "kr/board.hpp"

namespace kr {

struct RouterOptions;
struct RouteResult;
struct NetRoute;
struct UnroutedExplain;
struct ConflictZone;
struct ConflictSatOptions;
struct ConflictSatResult;

inline constexpr const char* kScopedExplainSchemaVersion = "unrouted_explain.v1";

// Plan item 229: obstacle class for each static object or rule in a bare-board proof.
enum class BareBoardObstacleClass {
    SamePartPad,
    OtherPartPad,
    Keepout,
    Hole,
    BoardEdge,
    ViaRule,
    LayerLimit,
};

const char* bare_board_obstacle_class_name(BareBoardObstacleClass c);
bool is_valid_bare_board_obstacle_class(const std::string& name);

struct BareBoardObstacle {
    // One of: "same_part_pad", "other_part_pad", "keepout", "hole",
    // "board_edge", "via_rule", "layer_limit".
    std::string obstacle_class;
    // Canonical deterministic identifier for this object or rule.
    std::string id;
    // Component reference when the object belongs to a footprint (empty otherwise).
    std::string ref;
    // Owning net name when applicable (empty otherwise).
    std::string net;
    // Layer index (-1 for all layers or board-wide rules) and canonical name ("" if all).
    int layer = -1;
    std::string layer_name;
    // Representative board position in micrometres when geometric (has_position == true).
    double x_um = 0.0;
    double y_um = 0.0;
    bool has_position = false;
    // Specific subtype or rule detail (e.g. "pad_hole", "cutout", "via_in_pad_rule", "power_layer").
    std::string detail;

    bool operator==(const BareBoardObstacle&) const = default;
};

struct WindowBoxUm {
    double x0_um = 0.0;
    double y0_um = 0.0;
    double x1_um = 0.0;
    double y1_um = 0.0;
    bool valid = false;

    bool operator==(const WindowBoxUm&) const = default;
};

struct ContendedResource {
    // One of "cell", "track", or "via".
    std::string kind;
    int layer = -1;
    std::string layer_name;
    double x_um = 0.0;
    double y_um = 0.0;
    // For "track", the second endpoint of the contended segment; equals (x_um, y_um) for cell/via.
    double x2_um = 0.0;
    double y2_um = 0.0;
    // Canonical sorted names of the contending nets meeting at this resource.
    std::vector<std::string> nets;

    bool operator==(const ContendedResource&) const = default;
};

struct NetCandidateCount {
    int net_id = -1;
    std::string net;
    int candidates = 0;

    bool operator==(const NetCandidateCount&) const = default;
};

struct ScopedUnroutedCore {
    // True once populated with either a bounded-window minimal UNSAT core or a stated reason.
    bool present = false;
    // True iff a minimal UNSAT core was proved from a bounded window model.
    bool has_core = false;
    // True ONLY when an obstacle-only bare-board search proved zero legal path exists.
    bool bare_board_proven = false;
    // Canonical status: "window_unsat_core", "bare_board_no_path", or "no_core".
    std::string status;
    // Exact wording-checked summary statement.
    std::string statement;
    // Explicit machine-readable reason when has_core == false (empty when has_core == true).
    std::string reason;

    // Minimal UNSAT core members, sorted ascending by Board::nets index.
    std::vector<int> core_net_ids;
    std::vector<std::string> core_nets;

    // Window bounding box in micrometres (valid when a window was defined).
    WindowBoxUm window;

    // Candidate path counts K tried per net in the core, sorted ascending by net_id.
    std::vector<NetCandidateCount> candidates_per_net;
    int total_candidates_tried = 0;

    // Contended cells, tracks, and vias with layer and um coordinates, sorted deterministically.
    std::vector<ContendedResource> contended;

    // Plan item 229: minimal set of static objects or rules separating the two pad groups
    // on the bare board (populated when bare_board_proven == true), sorted deterministically.
    std::vector<BareBoardObstacle> bare_board_obstacles;

    bool operator==(const ScopedUnroutedCore&) const = default;
};

struct WordingViolation {
    std::string where;
    std::string message;

    bool operator==(const WordingViolation&) const = default;
};

// Format the canonical statement for `core` obeying Plan Item 130 wording rules.
std::string format_scoped_core_statement(const ScopedUnroutedCore& core);

// Build a bare-board proven "no path" explanation (ONLY for obstacle-only bare-board proofs).
ScopedUnroutedCore make_bare_board_no_path_explanation(
    const WindowBoxUm& window = {},
    std::vector<BareBoardObstacle> obstacles = {});

// Build a stated-reason explanation when no bounded-window minimal UNSAT core was computed.
ScopedUnroutedCore make_scoped_no_core_explanation(
    const std::string& reason,
    const WindowBoxUm& window = {},
    std::vector<NetCandidateCount> candidates_per_net = {},
    std::vector<ContendedResource> contended = {});

// Build a scoped explanation from an already-solved ConflictSatResult without re-solving.
ScopedUnroutedCore build_scoped_unsat_core_explanation_from_result(
    const Board& board,
    const RouterOptions& router_opt,
    const ConflictZone& zone,
    const ConflictSatResult& solution,
    const WindowBoxUm& window = {},
    std::vector<ContendedResource> extra_contended = {},
    int max_contended_items = 64);

// Solve `zone` with Track B CDCL + minimal UNSAT-core extraction and build a scoped explanation.
ScopedUnroutedCore build_scoped_unsat_core_explanation(
    const Board& board,
    const RouterOptions& router_opt,
    const ConflictZone& zone,
    const WindowBoxUm& window = {},
    const ConflictSatOptions* sat_opt = nullptr,
    std::vector<ContendedResource> extra_contended = {},
    int max_contended_items = 64);

// Deterministic locale-independent JSON serialization of a ScopedUnroutedCore.
std::string scoped_core_to_json(const ScopedUnroutedCore& core);

// Concise single-line text representation for --explain-unrouted stderr output.
std::string scoped_core_to_text(const ScopedUnroutedCore& core);

// Verify a ScopedUnroutedCore against Plan Item 130 wording and structural invariants.
std::vector<WordingViolation> verify_scoped_core_wording(
    const ScopedUnroutedCore& core,
    const std::string& context = "");

// Scan an explanation text string for wording violations:
//  - Rejects "unroutable" or "infeasible" without a bare-board proof.
//  - Rejects "no path" when bare_board_proven == false.
//  - Requires "no solution among <K> candidates in this window" when has_window_core == true.
std::vector<WordingViolation> verify_explanation_text_wording(
    const std::string& text,
    bool has_window_core,
    bool bare_board_proven,
    const std::string& context = "");

// Replace stale negotiation "no path" wording in `explain.stage` when no bare-board proof holds.
bool sanitize_unproven_stage_wording(
    UnroutedExplain& explain,
    bool path_found,
    bool target_tree_empty,
    bool time_limited);

// Rebuild `net_route.issues` from `net_route.explain` after stage wording updates.
void sync_unrouted_issues_from_explain(NetRoute& net_route);

// Verify all open connections in a RouteResult obey Plan Item 130 wording rules.
std::vector<WordingViolation> verify_route_result_wording(
    const Board& board,
    const RouteResult& res,
    bool require_all_open_explained = true);

}  // namespace kr
