// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Deterministic repeated-channel placement macros, isomorphic channel-slice discovery,
// exact pitch- and rotation-locked macro legalization, and free/soft/hard routed
// wirelength comparison (plan item 195).
//
// Conventions:
//  * All coordinates and lengths are in micrometres (double), matching kr::PlacerBoard.
//  * Channel arrays are strictly opt-in: when FloorplanSpec::channel_arrays is empty,
//    default placement and routing execute unchanged.
//  * Discovery and legalization are deterministic and invariant under input part/net
//    permutation (canonical sorting by refdes/net/pin names, no pointer or hash ordering).

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "kr/geometry.hpp"

namespace kr {

struct PlacerBoard;
struct PlacerOptions;
struct PlacerResult;
struct PlacerRouteScore;
struct FloorplanSpec;
struct PlacementBoard;
struct InferBoard;

enum class ChannelArrayMode {
    Free,
    Soft,
    Hard,
};
const char* channel_array_mode_name(ChannelArrayMode mode);
std::optional<ChannelArrayMode> parse_channel_array_mode(std::string_view text);

enum class ChannelArrayLayout {
    Row,
    Grid,
};
const char* channel_array_layout_name(ChannelArrayLayout layout);
std::optional<ChannelArrayLayout> parse_channel_array_layout(std::string_view text);

enum class ChannelArraySide {
    Any,
    Front,
    Back,
};
const char* channel_array_side_name(ChannelArraySide side);
std::optional<ChannelArraySide> parse_channel_array_side(std::string_view text);

struct ChannelArrayMemberRole {
    std::string role;
    Vec2 offset_um{0.0, 0.0};
    double rotation_deg = 0.0;
    ChannelArraySide side = ChannelArraySide::Any;
};

struct ChannelArraySlice {
    int channel_index = 0;
    std::vector<std::string> refs;
    std::string anchor_ref;
    std::string anchor_pin;
};

struct FloorplanChannelArray {
    std::string name;
    ChannelArrayMode mode = ChannelArrayMode::Hard;
    ChannelArrayLayout layout = ChannelArrayLayout::Row;
    int columns = 0;            // 0 = all channels in one row (Row) or ceil(sqrt(N)) (Grid)
    double pitch_x_um = 0.0;    // <= 0 derives pitch from max slice width + courtyard margin
    double pitch_y_um = 0.0;    // <= 0 derives pitch for Grid; ignored for Row
    std::optional<Vec2> origin_um;
    double soft_weight = 4.0;   // Quadratic slot-attraction weight in Soft mode
    bool auto_discover = false; // Discover isomorphic k = 0..N-1 slices when slices is empty
    std::string anchor_ref;     // Optional connector/expander ref anchor for discovery
    int min_channels = 2;       // Minimum repeated slices required for discovery
    std::vector<ChannelArrayMemberRole> roles;
    std::vector<ChannelArraySlice> slices;
    std::string source;  // Optional provenance: "user", "kicad_group", "sheet", or "inferred". Ignored by the placer.
};

struct ChannelArrayDiscoverOptions {
    int min_channels = 2;
    std::string anchor_ref;
    ChannelArrayMode default_mode = ChannelArrayMode::Hard;
    ChannelArrayLayout default_layout = ChannelArrayLayout::Row;
    int default_columns = 0;
    double default_pitch_x_um = 0.0;
    double default_pitch_y_um = 0.0;
    double default_rotation_deg = 0.0;
    double member_spacing_um = 500.0;
    double grid_um = 250.0;
    bool stack_roles_negative_y = true;  // Place secondary roles behind role 0 along -Y
};

struct ResolvedChannelSlot {
    int channel_index = 0;
    int row = 0;
    int col = 0;
    int role_index = 0;
    std::string ref;
    Vec2 local_slot_offset_um{0.0, 0.0};  // Relative to array origin_um
    double rotation_deg = 0.0;
    ChannelArraySide side = ChannelArraySide::Any;
};

struct ResolvedChannelArray {
    std::string name;
    ChannelArrayMode mode = ChannelArrayMode::Hard;
    ChannelArrayLayout layout = ChannelArrayLayout::Row;
    bool discovered = false;
    int channel_count = 0;
    int roles_per_channel = 0;
    int columns = 0;
    int rows = 0;
    double pitch_x_um = 0.0;
    double pitch_y_um = 0.0;
    double soft_weight = 4.0;
    std::optional<Vec2> requested_origin_um;
    Vec2 resolved_origin_um{0.0, 0.0};
    std::vector<ChannelArrayMemberRole> roles;
    std::vector<ChannelArraySlice> slices;
    std::vector<ResolvedChannelSlot> slots;
};

struct ChannelArrayReport {
    std::string name;
    ChannelArrayMode mode = ChannelArrayMode::Hard;
    ChannelArrayLayout layout = ChannelArrayLayout::Row;
    bool discovered = false;
    int channel_count = 0;
    int roles_per_channel = 0;
    int columns = 0;
    int rows = 0;
    double pitch_x_um = 0.0;
    double pitch_y_um = 0.0;
    Vec2 origin_um{0.0, 0.0};
    bool collinear_y_ok = false;
    bool uniform_rotation_ok = false;
    bool fixed_offset_ok = false;
    bool pitch_exact_ok = false;
    double max_slot_error_um = 0.0;
    std::vector<std::string> ordered_refs;
};

struct ChannelArrayModeMetrics {
    ChannelArrayMode mode = ChannelArrayMode::Free;
    bool legal = false;
    double weighted_hpwl_um = 0.0;
    double routed_wirelength_um = 0.0;
    int routed_vias = 0;
    int routed_connections = 0;
    int total_connections = 0;
    int new_drc_violations = 0;
    double hpwl_delta_vs_free_um = 0.0;
    double hpwl_delta_vs_free_pct = 0.0;
    double routed_wirelength_delta_vs_free_um = 0.0;
    double routed_wirelength_delta_vs_free_pct = 0.0;
    int routed_vias_delta_vs_free = 0;
};

struct ChannelArrayComparisonReport {
    ChannelArrayModeMetrics free_mode;
    ChannelArrayModeMetrics soft_mode;
    ChannelArrayModeMetrics hard_mode;

    std::string to_json() const;
};

// Deterministic isomorphic repeated-channel discovery from PlacerBoard, InferBoard,
// or PlacementBoard. Invariant under arbitrary part, pin, and net input ordering.
std::vector<FloorplanChannelArray> discover_channel_arrays(
    const PlacerBoard& board, const ChannelArrayDiscoverOptions& options = {});
std::vector<FloorplanChannelArray> discover_channel_arrays(
    const InferBoard& board, const ChannelArrayDiscoverOptions& options = {});
std::vector<FloorplanChannelArray> discover_channel_arrays(
    const PlacementBoard& board, const ChannelArrayDiscoverOptions& options = {});

// Validate structural invariants of channel_arrays independent of board geometry.
bool validate_channel_arrays(const std::vector<FloorplanChannelArray>& arrays,
                             std::string* error = nullptr);

// Resolve explicit and auto-discovered channel arrays against a PlacerBoard and options.
bool resolve_channel_arrays(const PlacerBoard& board, const FloorplanSpec& floorplan,
                            const PlacerOptions& options,
                            std::vector<ResolvedChannelArray>& out,
                            std::string* error = nullptr);

// Compute a deterministic legal-search target origin for a resolved channel array.
Vec2 compute_channel_array_default_origin(const PlacerBoard& board,
                                          const ResolvedChannelArray& arr,
                                          const PlacerOptions& options);

// Legalize a single hard channel array as a pitch- and rotation-locked macro against
// board outline, cutouts, keepouts, hard fences, locked parts, and already-active parts.
bool legalize_hard_channel_array(PlacerBoard& board, const FloorplanSpec& floorplan,
                                 const PlacerOptions& options,
                                 ResolvedChannelArray& arr,
                                 const std::vector<std::string>& already_active_refs,
                                 std::string* error = nullptr);

// Measure post-placement alignment, uniform rotation, relative offset, and slot error.
std::vector<ChannelArrayReport> evaluate_channel_array_reports(
    const PlacerBoard& board, const std::vector<ResolvedChannelArray>& arrays);

// Serialize a FloorplanChannelArray list to canonical JSON (used in reports and diagnostics).
std::string channel_arrays_to_json(const std::vector<FloorplanChannelArray>& arrays);

// Run Free, Soft, and Hard placement modes on the same board and floorplan, scoring
// each placement via the supplied router callback to report HPWL, routed track-length,
// and routed via deltas against Free placement.
using ChannelArrayRouteScorer =
    std::function<PlacerRouteScore(const PlacerBoard& placed, ChannelArrayMode mode)>;

struct ChannelArrayComparisonResult {
    bool ok = false;
    std::string error;
    std::unique_ptr<PlacerResult> free_result;
    std::unique_ptr<PlacerResult> soft_result;
    std::unique_ptr<PlacerResult> hard_result;
    ChannelArrayComparisonReport comparison;
};

ChannelArrayComparisonResult compare_channel_array_modes(
    const PlacerBoard& board, const FloorplanSpec& floorplan, const PlacerOptions& options,
    const ChannelArrayRouteScorer& scorer = {});

}  // namespace kr
