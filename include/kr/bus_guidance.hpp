// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Plan Item 70 (PR 1 of 3):
//   1. Deterministic endpoint-clustered bus corridors, middle-out ordering,
//      shared corridor guide centerlines + parallel offset lanes, neighbour-attraction
//      cost helper, and pre-route stub layer-swap optimizer.
//   2. User-layer guide polyline parser (User.Drawings, User.Comments, User.Eco1,
//      User.Eco2, User.1..User.9) from native KiCad S-expression .kicad_pcb text,
//      segment chaining, net/bus tag matching, waypoint sampling, and soft/hard
//      corridor penalties.
//   3. Allow-listed deterministic Hungarian (Kuhn-Munkres) O(N^3) pin/target swapping
//      with 2-opt crossing refinement, strict refusal of non-allow-listed pins,
//      deterministic schema_version=1 ECO JSON report, and lossless .kicad_pcb
//      pad-net byte-span rewriter.
//
// All lengths and coordinates are in micrometres (um) in the caller's board frame
// (DSN y-up when built from Board, KiCad y-down when built from KiCadPcb / .kicad_pcb text).

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "kr/board.hpp"
#include "kr/geometry.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/sexpr.hpp"

namespace kr {

// ===========================================================================
// 1. Deterministic Endpoint-Clustered Bus Corridors
// ===========================================================================

struct BusEndpointPad {
    std::string ref;
    std::string pin;
    Vec2 pos_um;
    int preferred_layer = 0;  // 0 = top copper (F.Cu), -1 = any / through-hole
};

struct BusNetInput {
    int net_id = -1;
    std::string net_name;
    double track_width_um = 150.0;
    double clearance_um = 150.0;
    std::vector<BusEndpointPad> pads;
};

struct BusClusterOptions {
    // Maximum distance between co-located endpoints of neighbouring nets in a cluster.
    double endpoint_radius_um = 3500.0;
    // Minimum cosine of angle between two nets' start->end vectors to belong to one corridor.
    double min_direction_cosine = 0.70;
    // Minimum number of nets required to form a bus cluster.
    std::size_t min_cluster_size = 3;
    // Maximum pads on a single net considered for bus clustering (filters wide power/fanout nets).
    std::size_t max_net_pads = 8;
    // Default track width and clearance (um) when net rules are zero/unspecified.
    double default_track_width_um = 150.0;
    double default_clearance_um = 150.0;
    // Number of centerline samples (>= 2) emitted for each shared bus corridor.
    std::size_t corridor_waypoints = 5;
    // Filter out canonical power/ground/reference nets automatically.
    bool filter_power_nets = true;
};

struct BusMember {
    int net_id = -1;
    std::string net_name;
    BusEndpointPad start_pad;
    BusEndpointPad end_pad;
    std::vector<Vec2> tap_positions_um;  // intermediate pads for >2-pin bus nets
    double track_width_um = 150.0;
    double clearance_um = 150.0;
    // Parallel slot index 0..M-1 sorted across the corridor perpendicular axis.
    int lane_index = 0;
    // Deterministic middle-out routing rank 0..M-1 (0 = center wire routed first).
    int route_order = 0;
    // Transverse offset (um) from cluster centerline along cluster.perp.
    double lane_offset_um = 0.0;
    // Stub layer assignment (initial vs after stub layer-swap optimization).
    int initial_layer = 0;
    int assigned_layer = 0;
    // Ordered waypoints from start_pad through the parallel corridor lane to end_pad.
    std::vector<Vec2> lane_waypoints_um;
};

struct StubLayerSwap {
    std::string net_a;
    std::string net_b;
    int old_layer_a = 0;
    int new_layer_a = 0;
    int old_layer_b = 0;
    int new_layer_b = 0;
    int crossings_before = 0;
    int crossings_after = 0;
};

struct BusCluster {
    int cluster_id = 0;
    std::string name;
    Vec2 start_centroid_um;
    Vec2 end_centroid_um;
    Vec2 axis;  // unit vector from start_centroid to end_centroid
    Vec2 perp;  // unit vector perpendicular to axis: (-axis.y, axis.x)
    double lane_pitch_um = 300.0;
    std::vector<Vec2> centerline_um;
    // Members ordered by lane_index (0..M-1).
    std::vector<BusMember> members;
    // Indices into `members` in middle-out routing order (route_order 0..M-1).
    std::vector<std::size_t> middle_out_order;

    // Crossing and wirelength metrics.
    int endpoint_inversions_before = 0;  // planar inversions in initial/name order
    int endpoint_inversions_after = 0;   // planar inversions along corridor axis
    int segment_crossings_before = 0;    // 2D straight-line intersections across members
    int same_layer_crossings_before = 0;
    int same_layer_crossings_after = 0;
    int vias_saved_estimate = 0;
    double total_manhattan_before_um = 0.0;
    double total_euclidean_before_um = 0.0;
    double total_manhattan_after_um = 0.0;
    double total_euclidean_after_um = 0.0;
    std::vector<StubLayerSwap> stub_layer_swaps;
};

struct BusPlan {
    std::vector<BusCluster> clusters;
    std::vector<std::string> unclustered_nets;
    std::vector<std::string> filtered_power_nets;
};

// Returns true if `net_name` looks like a power, ground, or voltage-reference rail.
bool is_power_or_ground_net_name(std::string_view net_name);
bool is_bus_power_pin_type(std::string_view pin_type);

// Cluster signal nets into deterministic endpoint-clustered bus corridors.
BusPlan cluster_buses(const std::vector<BusNetInput>& nets, const BusClusterOptions& opt = {});
BusPlan cluster_buses(const Board& board, const BusClusterOptions& opt = {});
BusPlan cluster_buses(const KiCadPcb& pcb, const BusClusterOptions& opt = {});

// Deterministic per-bus lane-order alternatives (plan item 131).
enum class BusLaneOrder {
    Default = 0,         // middle-out (mid, mid+1, mid-1, ...)
    Reversed = 1,        // descending transverse lane order (M-1, M-2, ..., 0)
    OutsideIn = 2,       // outermost lanes inward (0, M-1, 1, M-2, ...)
    PadRowPosition = 3,  // ascending start-pad position along the pad row
};

const char* bus_lane_order_name(BusLaneOrder order);
std::vector<std::size_t> compute_bus_lane_order(const BusCluster& cluster, BusLaneOrder order);

// Count planar endpoint order inversions along `perp` for the given member endpoints.
int count_bus_inversions(const std::vector<BusMember>& members, Vec2 start_origin, Vec2 end_origin,
                         Vec2 perp, bool same_layer_only = false);

// Count exact 2D straight-line segment crossings among bus member endpoint pairs.
int count_bus_segment_crossings(const std::vector<BusMember>& members, bool same_layer_only = false);

// Pre-route stub layer-swap optimizer: deterministically swaps/assigns stub layers
// across `available_layers` to eliminate same-layer planar crossings and save vias.
void optimize_bus_stub_layers(BusCluster& cluster, const std::vector<int>& available_layers);

// Neighbour-attraction cost helper for search along a bus corridor.
struct BusAttractionParams {
    double lane_deviation_weight = 0.002;     // penalty per um off assigned parallel lane
    double neighbour_spacing_weight = 0.004;  // penalty per um deviation from target lane pitch
    double max_neighbour_influence_um = 2000.0;
};

// Index paths by cluster member. Leave unrouted lanes and the current lane empty.
// For a compact list, the endpoint pairs identify the neighbours.
double bus_neighbour_attraction_cost(
    Vec2 pos_um, const BusMember& member, const BusCluster& cluster,
    const std::vector<std::vector<Vec2>>& routed_neighbour_paths,
    const BusAttractionParams& params = {});

// ===========================================================================
// 2. User-Layer Guide Polylines
// ===========================================================================

// Normalize KiCad user layer names:
//   "Dwgs.User" / "User.Drawings" -> "User.Drawings"
//   "Cmts.User" / "User.Comments" -> "User.Comments"
//   "Eco1.User" / "User.Eco1"     -> "User.Eco1"
//   "Eco2.User" / "User.Eco2"     -> "User.Eco2"
//   "User.1" .. "User.9"          -> "User.1" .. "User.9"
// Returns empty string for non-user layers (F.Cu, F.SilkS, Edge.Cuts, etc.).
std::string canonical_user_layer_name(std::string_view layer);
bool is_user_guide_layer(std::string_view layer);

struct GuideParseOptions {
    // Allowed user layers (empty = all standard User.* layers).
    std::vector<std::string> layers;
    // Maximum gap (um) to chain adjacent gr_line / gr_arc endpoints into one polyline.
    double endpoint_snap_tol_um = 50.0;
    // Number of chord segments used to approximate a gr_arc (>= 2).
    int arc_segments = 8;
    // Maximum distance (um) from a gr_text label to a polyline for automatic tag matching.
    double label_max_dist_um = 5000.0;
};

struct GuidePolyline {
    int guide_id = 0;
    std::string layer;           // canonical user layer name, e.g. "User.Drawings"
    std::string tag;             // matched gr_text label or net/bus name (empty if untagged)
    std::string matched_net;     // resolved net/bus name (if matched)
    bool closed = false;         // true for gr_poly or closed loop
    double total_length_um = 0.0;
    std::vector<Vec2> pts_um;    // ordered polyline vertices in KiCad um
};

// Parse gr_line, gr_poly, gr_arc, and gr_text on allowed User.* layers directly from
// .kicad_pcb S-expression text and chain connected segments into ordered GuidePolylines.
std::vector<GuidePolyline> parse_user_guide_polylines(std::string_view pcb_text,
                                                      const GuideParseOptions& opt = {},
                                                      std::vector<std::string>* warnings = nullptr);

// Match untagged (or pattern-tagged) guide polylines against nets in a KiCadPcb by
// text tag (exact/glob) or nearest pad-pair endpoints, orienting each matched guide
// from the net's first endpoint to its second endpoint.
void match_guides_to_pcb(std::vector<GuidePolyline>& guides, const KiCadPcb& pcb,
                         double endpoint_match_tol_um = 3000.0);

// Resample a GuidePolyline into deterministically ordered waypoints spaced at most
// `spacing_um` apart, always including exact start and end points.
std::vector<Vec2> sample_guide_waypoints(const GuidePolyline& guide, double spacing_um);

enum class GuideCorridorMode {
    Soft = 0,
    Hard = 1,
};

struct GuideCorridorOptions {
    GuideCorridorMode mode = GuideCorridorMode::Soft;
    double half_width_um = 500.0;            // zero-penalty ribbon half-width
    double hard_limit_um = 1000.0;           // hard cutoff in Hard mode (>= half_width_um)
    double soft_weight_per_um = 0.01;        // penalty per um outside half_width_um
    double backtrack_weight_per_um = 0.005;  // penalty per um of backwards progression
    double hard_violation_penalty = 1e12;
};

struct GuideCorridorScore {
    bool allowed = true;
    double dist_um = 0.0;
    double along_um = 0.0;      // arc-length projection along guide [0, total_length_um]
    std::size_t nearest_segment = 0;
    double penalty = 0.0;
};

// Evaluate soft or hard corridor distance penalty for a query point against `guide`.
GuideCorridorScore evaluate_guide_corridor_cost(Vec2 pos_um, const GuidePolyline& guide,
                                                const GuideCorridorOptions& opt = {});

// Evaluate ordered step transition from `prev_pos_um` to `next_pos_um` along `guide`,
// combining corridor distance penalty with monotone forward waypoint progression.
GuideCorridorScore evaluate_guide_step_cost(Vec2 prev_pos_um, Vec2 next_pos_um,
                                            const GuidePolyline& guide,
                                            const GuideCorridorOptions& opt = {});

// ===========================================================================
// 3. Allow-Listed Hungarian Pin & Target Swapping + ECO Report
// ===========================================================================

struct HungarianResult {
    // assignment[row] = assigned column index, or -1 if row could not be assigned (R > C).
    std::vector<int> assignment;
    std::int64_t total_cost = 0;
};

// Exact deterministic O(N^3) Kuhn-Munkres / Hungarian minimum-cost bipartite assignment
// on arbitrary finite int64_t integer costs (128-bit internal dual arithmetic, zero
// floating-point rounding drift, canonical lowest-column tie-break).
// Throws std::invalid_argument on jagged matrices, or std::overflow_error if the optimal
// total_cost exceeds int64_t range.
HungarianResult solve_hungarian(const std::vector<std::vector<std::int64_t>>& cost_matrix);

// Quantize a micrometre length/cost deterministically to integer nanometres (or custom scale).
std::int64_t quantize_cost_um(double value_um, double scale = 1000.0);

enum class SwapGroupKind {
    PinGroup = 0,          // interchangeable single pins (FPGA bank IOs, DDR DQ bits)
    DiffPairPolarity = 1,  // atomic P/N polarity swap between exactly two pads
    ChannelGroup = 2,      // interchangeable 2-pin channels (e.g. resistor array)
};

struct SwappablePinGroup {
    std::string name;
    SwapGroupKind kind = SwapGroupKind::PinGroup;
    std::string ref;
    // Allow-listed pads on `ref` for PinGroup or DiffPairPolarity (size 2).
    std::vector<std::string> pads;
    // Allow-listed 2-pin channels on `ref` for ChannelGroup (e.g. {{"1","8"}, {"2","7"}}).
    std::vector<std::pair<std::string, std::string>> channel_pairs;
    // For ChannelGroup: whether the two ends of a single resistor channel may also flip.
    bool allow_channel_flip = false;
};

struct PinSwapOptions {
    // Crossing weight (um equivalent) used during 2-opt planar uncrossing refinement.
    double crossing_penalty_um = 5000.0;
    // Maximum wirelength increase (um) tolerated when a 2-opt swap strictly eliminates a crossing.
    double max_wirelength_increase_for_uncrossing_um = 2000.0;
    // Never swap pads belonging to power/ground nets or power_in/power_out pins unless explicitly opted in.
    bool allow_power_pins = false;
    // Refuse swapping pads that already have attached routed copper (tracks, vias, or filled zones)
    // unless the caller explicitly opts in after reconciling/removing copper.
    bool allow_routed_pads = false;
    // Optional explicit candidate pads requested for swapping; any pad listed here that is
    // NOT in any SwappablePinGroup is explicitly refused and recorded in `refusals`.
    std::vector<std::pair<std::string, std::string>> requested_candidate_pads;
};

struct PinSwapEntry {
    std::string group_name;
    std::string ref;
    std::string pad_a;
    std::string old_net_a;
    std::string new_net_a;
    std::string pad_b;
    std::string old_net_b;
    std::string new_net_b;
    double wirelength_delta_um = 0.0;
    int crossings_before = 0;
    int crossings_after = 0;
};

struct PinFinalAssignment {
    std::string ref;
    std::string pad;
    std::string old_net;
    std::string new_net;
};

struct PinSwapRefusal {
    std::string group_name;
    std::string ref;
    std::string pad;
    std::string reason;
};

struct PinSwapPlan {
    int schema_version = 1;
    std::vector<PinSwapEntry> swaps;
    std::vector<PinFinalAssignment> final_assignments;
    std::vector<PinSwapRefusal> refusals;
    double wirelength_before_um = 0.0;
    double wirelength_after_um = 0.0;
    double wirelength_delta_um = 0.0;
    int crossings_before = 0;
    int crossings_after = 0;
};

// Optimize allow-listed pin/target swaps on `pcb` using exact integer Hungarian assignment
// plus deterministic 2-opt crossing refinement. Pads not in `allow_list` are never modified.
PinSwapPlan optimize_pin_swaps(const KiCadPcb& pcb,
                               const std::vector<SwappablePinGroup>& allow_list,
                               const PinSwapOptions& opt = {});

// Emit a deterministic, schema_version=1 machine-readable ECO swap JSON report.
std::string format_pin_swap_eco_json(const PinSwapPlan& plan);

// Replay the swaps and check that the two lists agree if both are present.
// Throw std::runtime_error before either board writer can apply a partial plan.
std::vector<PinFinalAssignment> checked_pin_assignments(const PinSwapPlan& plan,
                                                        std::vector<std::string>* warnings = nullptr);

// Losslessly rewrite ONLY the swapped pads' `(net ...)` tokens in `.kicad_pcb` text,
// preserving every unrelated byte verbatim (supports both KiCad 10 named nets and
// KiCad 6-9 numeric nets).
// Atomically preflights every target pad, expected old_net, replacement numeric net ID,
// and (unless `allow_routed_pads` is true) absence of attached routed copper before
// modifying a single byte; throws std::runtime_error on any preflight failure.
std::string apply_pin_swaps_to_pcb_text(std::string_view pcb_text, const PinSwapPlan& plan,
                                        std::vector<std::string>* warnings = nullptr,
                                        bool allow_routed_pads = false);

}  // namespace kr
