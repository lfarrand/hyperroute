// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Step GPU1 (plan item 83, Phase 1 & Phase 2): CPU-authoritative / GPU-advisory
// bulk conflict-graph Maximum Independent Set (MIS) corridor/track assignment,
// capability-based discrete gfx1201 adapter selection, optional HIP dispatch,
// and deterministic fixed-point candidate scoring.
//
// Architectural contract (strictly obeying closed plan item 19's ban on
// fine-grid GPU maze search):
//  * Pure int64_t fixed-point candidate scoring with overflow-safe saturated
//    arithmetic (zero floating-point reduction drift across platforms).
//  * Bounded WDDM TDR dispatch chunking (hard-clamped <= 2,000 ms per chunk)
//    in canonical (net_id, cand_id) order.
//  * Untrusted GPU advisory scores and proposed independent sets are sanitized
//    by the CPU: non-finite floats, invalid indices, and colliding pairs are
//    rejected deterministically, ties break canonically on (net_id, cand_id),
//    and Blelloch-style parallel-friendly MIS rounds run deterministically
//    across any thread count (1t == 16t bit-identical).
//  * CPU-authoritative exact-clearance commit gate verifies every selected
//    candidate against continuous geometry (`verify_routes()`) and rolls back
//    any illegal candidate so GPU advisory bugs can never introduce a KiCad
//    DRC violation.

#include <compare>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "kr/board.hpp"
#include "kr/router.hpp"

namespace kr {

// Windows WDDM Timeout Detection and Recovery (TDR) hard ceiling (2 seconds).
inline constexpr int kWddmTdrHardLimitMs = 2000;
inline constexpr int kDefaultMaxChunkCandidates = 4096;
inline constexpr int kDefaultMaxChunkEdges = 65536;
inline constexpr int kDefaultTdrBudgetMs = 250;
// Item 83 mandatory bulk concurrency gate (simultaneous candidates per wave).
inline constexpr int kGpuMisMinBatchGate = 2048;

// Canonical identity of one candidate route/corridor for a net.
struct CandidateKey {
    int net_id = -1;
    int cand_id = 0;

    bool operator==(const CandidateKey&) const = default;
    auto operator<=>(const CandidateKey&) const = default;
};

// Pure-integer candidate attributes for deterministic fixed-point scoring.
struct CandidateMetrics {
    CandidateKey key;
    std::int64_t wire_length_nm = 0;      // total wire length in integer nanometres
    std::int32_t via_count = 0;           // number of vias
    std::int32_t bend_count = 0;          // number of wire bends
    std::int32_t congestion_cost_fp = 0;  // fixed-point congestion penalty
    std::int32_t history_cost_fp = 0;     // fixed-point negotiation history penalty
    std::int32_t conflict_degree = 0;     // degree in the bulk conflict graph
    std::int32_t priority_bonus_fp = 0;   // positive priority bonus (e.g. critical net)
};

// Fixed-point integer weights (higher resulting score wins priority).
struct FixedPointWeights {
    std::int64_t length_weight = -1;
    std::int64_t via_weight = -100'000;
    std::int64_t bend_weight = -10'000;
    std::int64_t congestion_weight = -1'000;
    std::int64_t history_weight = -2'000;
    std::int64_t degree_weight = -5'000;
    std::int64_t priority_weight = 1'000;
};

// Saturated int64_t fixed-point scoring (zero floating-point operations, no UB).
std::int64_t score_candidate_fixed_point(const CandidateMetrics& m, const FixedPointWeights& w = {});
std::vector<std::int64_t> score_candidates_fixed_point(const std::vector<CandidateMetrics>& metrics,
                                                       const FixedPointWeights& w = {});

// Extract deterministic integer metrics from a candidate NetRoute (lengths
// rounded to exact integer nanometres).
CandidateMetrics candidate_metrics_from_route(int net_id, int cand_id, const NetRoute& route,
                                              std::int32_t congestion_cost_fp = 0,
                                              std::int32_t history_cost_fp = 0,
                                              std::int32_t conflict_degree = 0,
                                              std::int32_t priority_bonus_fp = 0);

// Bulk undirected conflict graph over candidate tracks/corridors.
struct MisConflictGraph {
    std::vector<CandidateKey> keys;
    std::vector<std::pair<int, int>> edges;
    // When true, candidates sharing the same non-negative net_id are mutually
    // exclusive even without an explicit edge between them.
    bool enforce_one_per_net = true;
};

// WDDM TDR chunking bounds (<= 2 s per dispatch).
struct TdrChunkConfig {
    int max_chunk_candidates = kDefaultMaxChunkCandidates;
    int max_chunk_edges = kDefaultMaxChunkEdges;
    int tdr_limit_ms = kDefaultTdrBudgetMs;  // clamped to [1, kWddmTdrHardLimitMs]
    std::int64_t estimated_ns_per_candidate = 250;
    std::int64_t estimated_ns_per_edge = 100;
};

struct DispatchChunk {
    int chunk_index = 0;
    std::vector<int> candidate_indices;  // original indices into MisConflictGraph::keys
    int internal_edge_count = 0;         // undirected edges with both endpoints in this chunk
    int incident_edge_count = 0;         // sum of degrees (counted once per endpoint in chunk)
    int estimated_ms = 0;
};

// Deterministically partition `graph` into WDDM-TDR-bounded dispatch chunks in
// canonical (net_id, cand_id) order.
std::vector<DispatchChunk> plan_tdr_chunks(const MisConflictGraph& graph, const TdrChunkConfig& cfg = {});

// Untrusted advisory payload that may come from a GPU kernel.
struct GpuAdvisory {
    // Optional fixed-point advisory scores parallel to MisConflictGraph::keys.
    std::vector<std::int64_t> fixed_scores;
    // Optional raw floating-point advisory scores (used only when fixed_scores
    // is empty); non-finite values (NaN/+Inf/-Inf) are deterministically
    // sanitized to the CPU baseline score.
    std::vector<double> raw_scores;
    // Optional untrusted candidate indices proposed directly by a GPU MIS
    // kernel. Invalid, duplicate, or conflicting indices are rejected by CPU
    // verification and any uncovered active vertices are completed via Blelloch
    // MIS rounds so the final set is guaranteed conflict-free and maximal.
    std::vector<int> proposed_mis;
    // Scale multiplier when quantizing finite raw_scores into int64_t.
    double raw_score_scale = 1000.0;
};

struct MisOptions {
    TdrChunkConfig chunking;
    // Worker thread count for parallel-friendly Blelloch rounds. Output is
    // strictly bit-identical for any value (1t == 16t).
    int threads = 1;
    bool use_chunked_dispatch = true;
};

// Capability selector policy for choosing a discrete GPU adapter without ever
// assuming HIP device ordinal 0 (plan item 83, Phase 2).
struct AdapterSelectorOptions {
    std::string preferred_arch = "gfx1201";
    int min_compute_units = 8;
    std::uint64_t min_vram_bytes = 1ULL << 30;  // 1 GiB minimum dedicated VRAM
    bool require_discrete = true;
};

// Returns true when built with -DKR_ENABLE_GPU_MIS_HIP=ON.
bool gpu_mis_hip_compiled();

// Enumerate discovered GPU adapters via HIP (empty on CPU-only builds).
std::vector<GpuAdapterInfo> probe_gpu_mis_adapters();

// Deterministically select the highest-capability discrete adapter from
// `adapters`, preferring `opt.preferred_arch` (e.g. gfx1201), discrete PCIe
// devices over integrated GPUs, higher compute units, and larger VRAM. Never
// assumes ordinal 0 and returns CPU fallback when no adapter qualifies.
GpuAdapterSelection select_gpu_mis_adapter(const std::vector<GpuAdapterInfo>& adapters,
                                           const AdapterSelectorOptions& opt = {});

// Outcome of running optional HIP advisory scoring/MIS dispatch (or CPU fallback).
struct GpuBackendDispatchResult {
    GpuAdapterSelection device;
    bool hip_compiled = false;
    bool hip_dispatched = false;
    int hip_chunks_dispatched = 0;
    std::string fallback_reason;
    GpuAdvisory advisory;
};

// Deterministic telemetry report for bulk MIS selection and exact commit.
struct GpuMisReport {
    int candidate_count = 0;
    int edge_count = 0;
    int chunk_count = 0;
    int max_chunk_candidates_observed = 0;
    int max_chunk_edges_observed = 0;
    int tdr_limit_ms = kDefaultTdrBudgetMs;
    int max_chunk_estimated_ms = 0;
    bool edge_cap_exceeded = false;
    bool tdr_guard_satisfied = true;
    int luby_rounds = 0;
    int selected_count = 0;
    int sanitized_non_finite_scores = 0;
    int advisory_conflicts_rejected = 0;
    int advisory_invalid_indices_rejected = 0;
    bool advisory_fallback_used = false;
    bool independent_verified = false;
    bool maximal_verified = false;
    int committed_count = 0;
    int clearance_rejected_count = 0;
    int final_violations = 0;
    std::uint64_t selection_hash = 0;
    bool hip_dispatched = false;
    int hip_chunks_dispatched = 0;
    GpuAdapterSelection selected_device;

    std::string to_json() const;
};

struct MisResult {
    std::vector<int> selected_indices;       // original indices, sorted by canonical CandidateKey
    std::vector<CandidateKey> selected_keys; // parallel to selected_indices
    std::vector<std::int64_t> effective_scores;  // sanitized scores parallel to MisConflictGraph::keys
    std::vector<DispatchChunk> chunks;
    GpuMisReport report;
};

// Exact CPU conflict verifier: returns true iff every selected index is valid,
// unique, has no explicit conflict edge to another selected index, and (when
// graph.enforce_one_per_net is true) has a unique non-negative net_id.
bool verify_mis_independent(const MisConflictGraph& graph, const std::vector<int>& selected_indices,
                            std::string* reason = nullptr);

// Exact CPU maximality verifier: returns true iff the set is independent AND
// every unselected candidate conflicts with at least one selected candidate
// (by explicit edge or same-net mutual exclusion).
bool verify_mis_maximal(const MisConflictGraph& graph, const std::vector<int>& selected_indices,
                        std::string* reason = nullptr);

// Deterministic Blelloch/Luby parallel-friendly MIS over `graph` using
// CPU-authoritative canonical (net_id, cand_id) tie-breaking and untrusted
// `advisory` sanitization.
MisResult select_conflict_mis(const MisConflictGraph& graph,
                              const std::vector<std::int64_t>& cpu_baseline_scores,
                              const GpuAdvisory& advisory = {}, const MisOptions& opt = {});

// Run capability-based adapter selection and optional HIP advisory scoring/MIS
// dispatch in WDDM-TDR-bounded chunks, falling back cleanly to CPU when HIP is
// absent, no discrete adapter qualifies, or a TDR guard triggers.
GpuBackendDispatchResult dispatch_gpu_mis_advisory(
    const MisConflictGraph& graph,
    const std::vector<CandidateMetrics>& metrics,
    const FixedPointWeights& weights = {},
    const MisOptions& opt = {},
    const AdapterSelectorOptions& adapter_opt = {},
    const std::vector<GpuAdapterInfo>* injected_adapters = nullptr);

// Convenience end-to-end entry point: compute CPU fixed-point baseline scores,
// dispatch optional HIP advisory scoring/MIS on the capability-selected discrete
// adapter, and run CPU-authoritative select_conflict_mis() with device metadata
// recorded in `MisResult::report.selected_device`.
MisResult select_conflict_mis_with_backend(
    const MisConflictGraph& graph,
    const std::vector<CandidateMetrics>& metrics,
    const FixedPointWeights& weights = {},
    const MisOptions& opt = {},
    const AdapterSelectorOptions& adapter_opt = {},
    const std::vector<GpuAdapterInfo>* injected_adapters = nullptr);

// Candidate route payload for exact continuous clearance commit gating.
struct MisCandidateRoute {
    CandidateKey key;
    NetRoute route;
    CandidateMetrics metrics;
};

// Build a geometric conflict graph over candidate routes using exact copper
// bounding-box + clearance overlap checks (with optional same-net exclusion).
MisConflictGraph build_conflict_graph_from_candidates(const Board& board,
                                                   const std::vector<MisCandidateRoute>& candidates,
                                                   const RouterOptions& opt,
                                                   bool enforce_one_per_net = true);

struct RejectedCandidate {
    int candidate_index = -1;
    CandidateKey key;
    std::string reason;
    int violation_count = 0;
};

struct CommitOptions {
    // When true, if a net's MIS-selected candidate fails exact clearance
    // verification, try remaining candidates for that same net in descending
    // effective-score / canonical-key order, committing the first legal one.
    bool fallback_on_reject = false;
};

struct CommitResult {
    RouteResult committed;
    std::vector<int> accepted_candidates;
    std::vector<RejectedCandidate> rejected_candidates;
    GpuMisReport report;
};

// CPU-authoritative exact-clearance commit gate: validates every selected
// candidate in canonical (net_id, cand_id) order against `verify_routes()`,
// rolling back any illegal candidate cleanly so GPU advisory bugs can never
// introduce a KiCad DRC violation or break thread-count determinism.
CommitResult commit_advisory_mis(const Board& board, const RouterOptions& opt,
                                 const RouteResult& base_result,
                                 const std::vector<MisCandidateRoute>& candidates,
                                 const MisResult& mis, const CommitOptions& commit_opt = {});

}  // namespace kr
