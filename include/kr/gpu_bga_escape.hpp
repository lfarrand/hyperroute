// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Plan item 84 (Step GPU2 — Phase 1):
// CPU-authoritative, GPU-advisory batched dense multi-BGA escape (CERT-style candidate
// enumeration & fixed-point SoA scoring), performance-driven multi-layer assignment (GAP-LA),
// and a synthetic 8-16-layer multi-BGA carrier stress generator with GPU2 batch sizing census.
//
// Strict contract:
// - All scoring uses exact 64-bit fixed-point integer arithmetic (zero float tie-break ambiguity).
// - Batches are partitioned into WDDM TDR-safe chunks (<= kGpu2MaxCandidatesPerChunk).
// - Any advisory scorer output (CPU multi-threaded reference or RX 9070 XT HIP kernel) is
//   strictly untrusted: the CPU certifier enforces canonical tie-breaking, exact continuous
//   clearance (StaticChecker + pairwise segment/via/pad checks + verify_routes()), and copper
//   connectivity, guaranteeing bit-identical 1t == Nt output and 0 new clearance violations.

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "kr/board.hpp"
#include "kr/geometry.hpp"
#include "kr/router.hpp"

namespace kr {

// WDDM TDR chunk cap (<= 2 s GPU dispatch budget per chunk) and GPU2 batch-size census floor.
inline constexpr std::uint32_t kGpu2MaxCandidatesPerChunk = 65536u;
inline constexpr std::size_t kGpu2MinDispatchCandidates = 2048u;

// ---------------------------------------------------------------------------
// The HIP object contains only gfx1201 code.
std::optional<BgaAdapter> select_bga_adapter(const std::vector<BgaAdapter>& adapters);

// Part 1: Dense Multi-BGA Escape (CERT-style candidate enumeration & scoring)
// ---------------------------------------------------------------------------

enum class BgaExitSide : std::uint8_t {
    North = 0,  // +Y
    South = 1,  // -Y
    East = 2,   // +X
    West = 3,   // -X
};

enum class BgaEscapeDir : std::uint8_t {
    N = 0,
    NE = 1,
    E = 2,
    SE = 3,
    S = 4,
    SW = 5,
    W = 6,
    NW = 7,
};

struct BgaBallSpec {
    int pad_index = -1;            // index into Board::pads
    int net_index = -1;            // index into Board::nets
    int row = 0;                   // 0 .. rows - 1 (increasing Y)
    int col = 0;                   // 0 .. cols - 1 (increasing X)
    int ring = 0;                  // 0 = outermost perimeter ring, increasing inward
    Vec2 pos{};                    // ball pad centre in um
    int bus_group_id = -1;         // optional bus group id for ordered exit scoring
    bool has_target_centroid = false;
    Vec2 target_centroid{};        // destination centroid of this ball's net/bus in um
};

struct BgaArraySpec {
    std::string ref;
    int rows = 0;
    int cols = 0;
    std::int64_t pitch_nm = 0;     // regular ball pitch in nanometres (e.g. 800000 = 0.8 mm)
    double pad_diameter_um = 0.0;
    Vec2 origin_um{};              // position of ball (row=0, col=0) in um
    Box bbox_um{};                 // bounding box of ball centres
    int pad_layer = 0;             // copper layer of SMD BGA pads (0 = top)
    bool via_in_pad = false;       // allow via-in-pad escape in addition to dogbone
    std::array<bool, 4> exit_sides = {true, true, true, true};  // N, S, E, W allowed exits
    std::vector<int> routing_layers;            // candidate copper layer indices
    std::vector<double> layer_track_width_um;   // optional per-board-layer track width (um)
    std::vector<double> layer_clearance_um;     // optional per-board-layer clearance (um)
    double default_track_width_um = 100.0;
    double default_clearance_um = 100.0;
    int via_padstack = -1;         // index into Board::vias (-1 = resolve from net/board)
    double via_diameter_um = 300.0;
    double via_drill_um = 150.0;
    std::vector<BgaBallSpec> balls;
};

struct BgaEscapeCandidate {
    int bga_idx = 0;
    int ball_idx = 0;
    int candidate_idx = 0;         // canonical candidate ordinal within (bga_idx, ball_idx)
    int pad_index = -1;
    int net_index = -1;
    int escape_layer = 0;
    BgaExitSide exit_side = BgaExitSide::East;
    BgaEscapeDir dogbone_dir = BgaEscapeDir::NE;
    bool uses_via = false;
    bool via_in_pad = false;
    int via_padstack = -1;
    Vec2 via_pos{};
    double track_width_um = 0.0;
    double clearance_um = 0.0;
    std::vector<Vec2> dogbone_pts; // polyline on pad_layer (pad -> via), empty if no dogbone
    std::vector<Vec2> escape_pts;  // octilinear polyline on escape_layer to boundary exit
    Vec2 exit_point{};             // final boundary exit coordinate (um)
    int boundary_exit_slot = 0;    // discrete ordered exit index along exit_side
    int channel_id = 0;            // discrete channel key (layer, side, channel slot)
    int lane_offset_idx = 0;       // 0 = centre lane, -1 / +1 = dual-lane channel offsets
    std::int64_t length_nm = 0;    // exact integer path length in nanometres
    int via_count = 0;
    int via_span_layers = 0;
    int crossing_inversions = 0;   // exit-order inversions against peer bus target centroids
    std::int64_t fixed_point_score = 0;
};

struct BgaScoringWeights {
    std::int64_t length_per_um = 4;
    std::int64_t via_penalty = 5000;
    std::int64_t via_span_penalty = 500;
    std::int64_t congestion_penalty = 500;
    std::int64_t crossing_inversion_penalty = 25000;
    std::int64_t target_misalign_per_mm = 1000;
    std::int64_t ring_layer_penalty = 4000;
    std::int64_t non_primary_dogbone_penalty = 50000;
};

// Flat Structure-of-Arrays (SoA) batch representation designed to be scored identically by
// score_bga_escape_batch_cpu() or an RX 9070 XT HIP kernel in WDDM TDR chunks.
struct BgaCandidateBatch {
    std::vector<std::int32_t> bga_idx;
    std::vector<std::int32_t> ball_idx;
    std::vector<std::int32_t> candidate_idx;
    std::vector<std::int32_t> escape_layer;
    std::vector<std::uint8_t> exit_side;
    std::vector<std::uint8_t> dogbone_dir;
    std::vector<std::uint8_t> non_primary_dogbone;
    std::vector<std::int32_t> boundary_exit_slot;
    std::vector<std::int32_t> channel_id;
    std::vector<std::int32_t> channel_demand;
    std::vector<std::int64_t> length_nm;
    std::vector<std::int32_t> via_count;
    std::vector<std::int32_t> via_span_layers;
    std::vector<std::int32_t> crossing_inversions;
    std::vector<std::int64_t> target_misalign_nm;
    std::vector<std::int32_t> ring_layer_mismatch;
    std::vector<std::int64_t> scores;

    std::size_t size() const { return bga_idx.size(); }
    bool empty() const { return bga_idx.empty(); }
    std::size_t soa_bytes() const;
};

struct BgaChunkTelemetry {
    std::uint32_t chunk_index = 0;
    std::size_t offset = 0;
    std::size_t count = 0;
    double elapsed_ms = 0.0;
};

struct BgaEscapeOptions {
    int threads = 1;
    std::uint32_t max_candidates_per_chunk = kGpu2MaxCandidatesPerChunk;
    double exit_margin_um = 600.0;
    bool allow_octilinear_dogbone = true;
    bool allow_multi_lane_channels = true;
    bool require_verify_routes = true;
    bool require_copper_connected = true;
    BgaScoringWeights weights;
    // Optional untrusted advisory scorer (e.g., HIP backend or fault-injection test).
    // Must write one int64_t score per batch entry; malformed/hostile scores are caught and
    // rejected by the CPU-authoritative certifier.
    std::function<void(const BgaCandidateBatch&, std::vector<std::int64_t>&)> advisory_scorer;
};

struct BgaEscapeResult {
    bool ok = false;
    std::string error;
    int total_balls = 0;
    int escaped_balls = 0;
    int outer_ring_total = 0;
    int outer_ring_escaped = 0;
    int candidates_generated = 0;
    int candidates_rejected_static = 0;
    int candidates_rejected_conflict = 0;
    int advisory_anomalies_rejected = 0;
    int total_crossing_inversions = 0;
    int verify_violations = 0;
    int copper_continuity_failures = 0;
    std::vector<BgaEscapeCandidate> chosen;
    std::vector<BgaChunkTelemetry> chunks;
    std::uint64_t result_hash = 0;
    std::string result_sha256;
};

// Detect regular SMD BGA pin arrays from Board::pads (grouped by component reference).
std::vector<BgaArraySpec> detect_bga_arrays(const Board& board, const RouterOptions& opt,
                                            int min_rows = 4, int min_cols = 4);

// Enumerate legal octilinear dogbone + via + channel-exit trajectories across candidate layers
// and exit sides, populating both the geometric candidates and their flat SoA scoring batch.
void enumerate_bga_escape_candidates(const Board& board, const std::vector<BgaArraySpec>& bgas,
                                     const RouterOptions& router_opt, const BgaEscapeOptions& escape_opt,
                                     std::vector<BgaEscapeCandidate>& out_candidates,
                                     BgaCandidateBatch& out_batch);

// Deterministic CPU fixed-point reference scorer over BgaCandidateBatch (bit-identical 1t == Nt).
std::vector<BgaChunkTelemetry> score_bga_escape_batch_cpu(
    BgaCandidateBatch& batch, const BgaScoringWeights& weights, int threads = 1,
    std::uint32_t max_candidates_per_chunk = kGpu2MaxCandidatesPerChunk);

// CPU-authoritative selection, exact geometric conflict checking, RouteResult emission,
// verify_routes() certification, and escape-pad copper continuity verification.
BgaEscapeResult solve_bga_escapes_cpu_authoritative(const Board& board,
                                                    const std::vector<BgaArraySpec>& bgas,
                                                    const RouterOptions& router_opt,
                                                    const BgaEscapeOptions& escape_opt,
                                                    RouteResult& out_route);

// Exact union-find check confirming that `pad_index` has routed escape copper touching its pad
// copper (and that any escape via bridges its dogbone and escape channel layers).
bool verify_escape_pad_connectivity(const Board& board, const RouteResult& result, int pad_index);

// Deterministic SHA-256 hex digest over quantized routed geometry (wires and vias) of `result`.
std::string hash_route_result_sha256(const RouteResult& result);

// ---------------------------------------------------------------------------
// Part 2: Multi-Layer Assignment Macro (GAP-LA)
// ---------------------------------------------------------------------------

struct LayerAssignNet {
    int net_index = -1;
    Box bbox_um{};
    std::int64_t wirelength_nm = 0;
    std::int32_t criticality_weight = 1;
    int bus_group_id = -1;
    int source_layer = 0;
    int target_layer = 0;
    std::uint64_t allowed_layer_mask = ~std::uint64_t{0};
    int fixed_layer = -1;  // >= 0 locks net to this layer
    std::vector<int> preferred_ref_layers;
};

struct LayerAssignLayerSpec {
    int layer_index = 0;
    bool is_plane = false;
    bool prefer_horizontal = true;
    int capacity_per_tile = 16;
    int reference_plane_distance = 1;
};

struct LayerAssignWeights {
    std::int64_t alpha_overflow = 50000;
    std::int64_t beta_via_span = 2000;
    std::int64_t gamma_non_pref_dir = 4000;
    std::int64_t delta_ref_plane_dist = 3000;
    std::int64_t bus_cohesion_penalty = 1500;
};

struct LayerAssignProblem {
    Box board_bbox_um{};
    int tile_nx = 8;
    int tile_ny = 8;
    std::vector<LayerAssignLayerSpec> layers;
    std::vector<LayerAssignNet> nets;
    LayerAssignWeights weights;
};

// Flat SoA batch evaluating every candidate (net_idx, layer_idx) pair.
struct LayerAssignBatch {
    std::vector<std::int32_t> net_idx;
    std::vector<std::int32_t> layer_idx;
    std::vector<std::int32_t> tile_overflow_delta;
    std::vector<std::int32_t> via_span_cost;
    std::vector<std::int32_t> non_pref_dir_penalty;
    std::vector<std::int32_t> ref_plane_dist_penalty;
    std::vector<std::int32_t> bus_mismatch_penalty;
    std::vector<std::uint8_t> legal;
    std::vector<std::int64_t> scores;

    std::size_t size() const { return net_idx.size(); }
    bool empty() const { return net_idx.empty(); }
    std::size_t soa_bytes() const;
};

struct LayerAssignOptions {
    int threads = 1;
    int refinement_passes = 3;
    std::uint32_t max_candidates_per_chunk = kGpu2MaxCandidatesPerChunk;
    std::function<void(const LayerAssignBatch&, std::vector<std::int64_t>&)> advisory_scorer;
};

struct LayerAssignResult {
    bool ok = false;
    std::string error;
    std::vector<int> assigned_layer;          // parallel to problem.nets (-1 if infeasible)
    std::vector<int> nets_per_layer;          // parallel to problem.layers
    std::vector<int> peak_tile_demand_per_layer;
    int max_tile_overflow = 0;
    std::int64_t total_objective = 0;
    std::int64_t total_via_span_cost = 0;
    int advisory_anomalies_rejected = 0;
    std::vector<BgaChunkTelemetry> chunks;
    std::string result_sha256;
};

// Build the flat SoA (net_idx, layer_idx) candidate batch given a current assignment state
// (empty vector = no nets currently placed).
void build_layer_assign_batch(const LayerAssignProblem& problem,
                              const std::vector<int>& current_assignment,
                              LayerAssignBatch& out_batch);

// Deterministic CPU fixed-point reference scorer over LayerAssignBatch (bit-identical 1t == Nt).
std::vector<BgaChunkTelemetry> score_layer_assign_batch_cpu(
    LayerAssignBatch& batch, const LayerAssignWeights& weights, int threads = 1,
    std::uint32_t max_candidates_per_chunk = kGpu2MaxCandidatesPerChunk);

// CPU-authoritative deterministic GAP-LA solver balancing congestion across 2..16+ routing layers.
LayerAssignResult solve_layer_assignment_cpu_authoritative(const LayerAssignProblem& problem,
                                                           const LayerAssignOptions& opt);

// ---------------------------------------------------------------------------
// Part 3: Synthetic 8-16-Layer Multi-BGA Carrier Stress Generator & Census
// ---------------------------------------------------------------------------

struct CarrierGeneratorConfig {
    int bga_grid_x = 2;
    int bga_grid_y = 2;
    int bga_rows = 12;
    int bga_cols = 12;
    std::int64_t pitch_nm = 1000000;  // 1.0 mm default (800000 = 0.8 mm)
    int copper_layers = 8;            // 4..16 copper layers
    bool include_reference_planes = true;
    double bga_spacing_mm = 16.0;
    double board_margin_mm = 6.0;
    double pad_diameter_um = 400.0;
    double track_width_um = 100.0;
    double clearance_um = 100.0;
    double via_diameter_um = 300.0;
    double via_drill_um = 150.0;
    int bus_width = 16;
    int target_nets = 0;              // 0 = derive from full inter-BGA ball pairing
    bool add_perimeter_breakout_pads = false;
};

struct SyntheticCarrierBoard {
    Board board;
    std::vector<BgaArraySpec> bgas;
    LayerAssignProblem layer_problem;
    int total_balls = 0;
    int total_nets = 0;
    int signal_layers = 0;
    int plane_layers = 0;
};

struct Gpu2BatchCensus {
    std::size_t bga_count = 0;
    std::size_t ball_count = 0;
    std::size_t net_count = 0;
    int copper_layers = 0;
    int signal_layers = 0;
    std::size_t escape_candidate_count = 0;
    std::size_t layer_assign_candidate_count = 0;
    std::size_t total_candidates = 0;
    double escape_soa_mib = 0.0;
    double layer_assign_soa_mib = 0.0;
    double total_soa_mib = 0.0;
    std::uint32_t max_candidates_per_chunk = kGpu2MaxCandidatesPerChunk;
    std::size_t escape_tdr_chunks = 0;
    std::size_t layer_assign_tdr_chunks = 0;
    std::size_t dispatch_threshold = kGpu2MinDispatchCandidates;
    bool escape_crosses_threshold = false;
    bool layer_assign_crosses_threshold = false;
    bool crosses_gpu_dispatch_threshold = false;
};

// Generate a realistic, DRC-clean synthetic multi-BGA carrier board (2..16 layers, bus groups
// interconnecting adjacent BGAs, full padstacks/vias/netlists, and matching GAP-LA problem).
SyntheticCarrierBoard make_synthetic_multibga_carrier(const CarrierGeneratorConfig& cfg);

// Compute exact GPU2 batch sizing census from materialized escape and layer-assignment batches.
Gpu2BatchCensus analyze_gpu2_batch_census(
    const BgaCandidateBatch& escape_batch, const LayerAssignBatch& la_batch,
    const SyntheticCarrierBoard& carrier,
    std::uint32_t max_candidates_per_chunk = kGpu2MaxCandidatesPerChunk);

// Fast analytical GPU2 batch sizing census for large carrier parameter profiles (e.g. >= 5,000 nets
// on 16 layers) without materializing multi-hundred-thousand-candidate geometry buffers.
Gpu2BatchCensus estimate_gpu2_batch_census(
    const CarrierGeneratorConfig& cfg,
    std::uint32_t max_candidates_per_chunk = kGpu2MaxCandidatesPerChunk);

}  // namespace kr
