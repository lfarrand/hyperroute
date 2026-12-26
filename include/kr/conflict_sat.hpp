// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Bounded deterministic minimal UNSAT-core (SATRoute pattern) and local conflict-zone
// multi-net solver (Plan Item 82 / Step MC10, Track B).
//
// Conventions:
//  * Zero external dependencies; strictly deterministic across platforms and thread counts.
//  * Budgets are counted in solver branching decisions (`max_decisions`), never wall-clock time.
//  * Pairwise candidate incompatibility uses exact continuous segment/via/hole clearance
//    matching `verify_routes()` (routed_clearance + kZeroGap + kTol, hole_to_hole, hole_clearance).
//  * Every proposed multi-net assignment is certified by `verify_routes()` on a copy of
//    `RouteResult` before committing; any violation rolls back cleanly with full diagnostics.

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "kr/board.hpp"
#include "kr/router.hpp"

namespace kr {

inline constexpr int kMaxConflictZoneNets = 32;
inline constexpr int kMaxCandidatesPerNet = 256;
inline constexpr int kMaxConflictEdges = 200'000;
inline constexpr std::int64_t kDefaultConflictSatMaxDecisions = 100'000;
inline constexpr const char* kConflictSatSchemaVersion = "conflict_sat.v1";

enum class ConflictSatStatus {
    Sat,
    Unsat,
    BudgetExceeded,
};

// Canonical status string: "SAT", "UNSAT", or "BUDGET_EXCEEDED".
const char* conflict_sat_status_name(ConflictSatStatus status);

// One candidate legal route for a single net inside a local conflict zone.
// `candidate_id` must be non-negative and unique within its net (`-1` is reserved as the
// unrouted sentinel in `ConflictSatResult::assignment`).
struct CandidateRoute {
    int candidate_id = 0;            // canonical non-negative ID, unique per net
    std::vector<RoutedWire> wires;
    std::vector<RoutedVia> vias;
    int connections_routed = -1;     // < 0 => auto (net's on-board pad count - 1)
    int via_count = -1;              // < 0 => auto (static_cast<int>(vias.size()))
    std::int64_t track_um = -1;      // < 0 => auto (quantized integer micrometres via llround)
};

// One net participating in a local conflict zone, together with its candidate routes.
struct ConflictZoneNet {
    int net_id = -1;                 // index into Board::nets
    std::vector<CandidateRoute> candidates;
    // Required connections for this net (< 0 => auto: max(0, on_board_pads - 1); set explicitly
    // for plane fan-out nets where each pad needing a plane drop counts as one connection).
    int required_connections = -1;
};

// A local conflict zone of 1..kMaxConflictZoneNets (target 5..20) tightly coupled nets.
struct ConflictZone {
    std::vector<ConflictZoneNet> nets;
};

struct ConflictSatOptions {
    std::int64_t max_decisions = kDefaultConflictSatMaxDecisions;
    int max_conflict_edges = kMaxConflictEdges;  // deterministic edge/clause cap (< 0 => unlimited)
    bool allow_partial = false;      // when UNSAT, solve MaxSAT partial fallback
    bool optimize_objective = true;  // minimize (total_vias, total_track_um) with canonical tie-break
    bool extract_unsat_core = true;  // when UNSAT, extract minimal UNSAT core (MUS)
    int restart_base = 32;           // Luby restart multiplier in conflicts (clamped >= 1)
};

struct ChosenCandidate {
    int net_id = -1;
    int candidate_id = -1;
    int candidate_index = -1;        // index into ConflictZoneNet::candidates
    int via_count = 0;
    std::int64_t track_um = 0;

    bool operator==(const ChosenCandidate&) const = default;
};

struct ConflictObjectiveDelta {
    int routed_nets_delta = 0;
    int routed_connections_delta = 0;
    int vias_delta = 0;
    std::int64_t track_um_delta = 0;

    bool operator==(const ConflictObjectiveDelta&) const = default;
};

// Structured versioned telemetry emitted by conflict-zone solving and certification.
struct ConflictSatReport {
    std::string schema_version = kConflictSatSchemaVersion;
    ConflictSatStatus status = ConflictSatStatus::Unsat;
    bool proved_optimal = false;
    bool partial_solution = false;
    int total_nets = 0;
    int routed_nets = 0;
    int total_candidates = 0;
    int conflict_edges = 0;
    std::int64_t decisions = 0;
    std::int64_t propagations = 0;
    std::int64_t conflicts = 0;
    std::int64_t learned_clauses = 0;
    std::int64_t restarts = 0;
    std::int64_t backjumps = 0;
    std::int64_t max_decisions = 0;
    int total_vias = 0;
    std::int64_t total_track_um = 0;
    bool minimal_unsat_core_proved = false;        // true iff deletion minimization finished within budget
    std::vector<int> minimal_unsat_core_net_ids;   // populated only when minimal_unsat_core_proved == true
    std::vector<ChosenCandidate> chosen_candidates; // sorted by net_id
    ConflictObjectiveDelta objective_delta;
    bool certified = false;
    int certification_violations = 0;

    std::string to_json() const;
    bool operator==(const ConflictSatReport&) const = default;
};

std::string conflict_sat_report_to_json(const ConflictSatReport& report);

// Deterministic total wire length of a candidate route in quantized integer micrometres.
std::int64_t candidate_track_um(const CandidateRoute& cand);

// Exact continuous-geometry pairwise incompatibility test between two candidates of distinct
// nets, matching `verify_routes()`'s routed-vs-routed rules: copper clearance
// (`routed_clearance`, `kZeroGap`, `kTol`), via hole-to-hole, via hole-to-copper, and shared
// claimable solder-mask apertures (`Keepout::claimable`).
bool candidates_conflict(const Board& board,
                         const RouterOptions& router_opt,
                         int net_a,
                         const CandidateRoute& cand_a,
                         int net_b,
                         const CandidateRoute& cand_b);

// One exact continuous-geometry conflict site between two candidates of distinct nets.
struct CandidateConflictSite {
    std::string kind;   // "track", "via", or "cell" (claimable mask aperture)
    int layer = -1;
    double x_um = 0.0;
    double y_um = 0.0;
    double x2_um = 0.0;
    double y2_um = 0.0;

    bool operator==(const CandidateConflictSite&) const = default;
};

// Extract exact geometric conflict sites (tracks, vias, or shared claimable apertures) between
// two candidates of distinct nets, using the same SES-quantized rules as `candidates_conflict()`.
std::vector<CandidateConflictSite> find_candidate_conflict_sites(
    const Board& board,
    const RouterOptions& router_opt,
    int net_a,
    const CandidateRoute& cand_a,
    int net_b,
    const CandidateRoute& cand_b,
    int max_sites = 32);

// Precomputed canonical pairwise incompatibility graph for a ConflictZone.
// Nets are sorted ascending by `net_id`; each net's candidates are sorted ascending by
// `(candidate_id, source_candidate_index)`.
struct ConflictGraph {
    struct NormalizedCandidate {
        int candidate_id = 0;
        int source_candidate_index = 0;
        int via_count = 0;
        std::int64_t track_um = 0;
    };

    struct NormalizedNet {
        int net_id = -1;
        int source_net_index = -1;
        std::vector<NormalizedCandidate> candidates;
    };

    std::vector<NormalizedNet> nets;
    std::vector<int> var_offset;      // size == nets.size() + 1; var(i, p) = var_offset[i] + p
    int total_vars = 0;
    int conflict_edges = 0;
    bool edge_budget_exceeded = false;
    // Symmetric adjacency lists over candidate variable indices, each sorted ascending.
    std::vector<std::vector<int>> adj;

    // Query pairwise incompatibility between normalized net/candidate indices.
    bool conflicts(int net_idx_a, int cand_idx_a, int net_idx_b, int cand_idx_b) const;
};

// Validate `zone` (at most kMaxConflictZoneNets, unique valid Board::nets indices, at most
// kMaxCandidatesPerNet per net, non-negative unique candidate_id per net, valid wire layers and
// SES-positive widths) and build the exact SES-quantized pairwise incompatibility graph
// (excluding explicitly incomplete candidates). Stops early with `edge_budget_exceeded = true`
// if pairwise conflicts exceed `max_conflict_edges` (< 0 => unlimited).
// Throws std::invalid_argument on validation failure.
ConflictGraph build_conflict_graph(const Board& board,
                                   const RouterOptions& router_opt,
                                   const ConflictZone& zone,
                                   int max_conflict_edges = kMaxConflictEdges);

struct ConflictSatResult {
    ConflictSatStatus status = ConflictSatStatus::Unsat;
    // Canonical pairs of (net_id, chosen candidate_id or -1 if unrouted), sorted by net_id.
    std::vector<std::pair<int, int>> assignment;
    // Canonical sorted Board::nets indices of the minimal UNSAT core (empty when SAT).
    std::vector<int> minimal_unsat_core_net_ids;
    ConflictSatReport report;

    bool operator==(const ConflictSatResult&) const = default;
};

// Solve a prebuilt ConflictGraph with CDCL + 1-UIP learning + Luby restarts + weighted B&B.
ConflictSatResult solve_conflict_graph(const ConflictGraph& graph,
                                       const ConflictSatOptions& sat_opt = {});

// Build the exact continuous-geometry conflict graph and solve the local conflict zone.
ConflictSatResult solve_conflict_zone(const Board& board,
                                      const RouterOptions& router_opt,
                                      const ConflictZone& zone,
                                      const ConflictSatOptions& sat_opt = {});

// Result of standalone minimal UNSAT-core extraction (SATRoute pattern).
struct UnsatCoreResult {
    ConflictSatStatus status = ConflictSatStatus::Unsat;
    std::vector<int> core_net_ids;    // canonical sorted Board::nets indices (empty when SAT)
    bool proved_minimal = false;      // true iff removing any single core net makes it SAT
    std::int64_t decisions = 0;
    std::int64_t conflicts = 0;
    std::int64_t learned_clauses = 0;

    bool operator==(const UnsatCoreResult&) const = default;
};

// Extract a deterministic minimal UNSAT core (MUS) via assumption-based CDCL + deletion
// minimization in canonical net_id order, strictly bounded by `max_decisions` and
// `max_conflict_edges`.
UnsatCoreResult extract_minimal_unsat_core(
    const ConflictGraph& graph,
    std::int64_t max_decisions = kDefaultConflictSatMaxDecisions,
    int max_conflict_edges = kMaxConflictEdges);

UnsatCoreResult extract_minimal_unsat_core(
    const Board& board,
    const RouterOptions& router_opt,
    const ConflictZone& zone,
    std::int64_t max_decisions = kDefaultConflictSatMaxDecisions,
    int max_conflict_edges = kMaxConflictEdges);

struct ConflictCertificationResult {
    bool committed = false;
    std::string reject_reason;
    std::vector<Violation> violations;
    ConflictObjectiveDelta objective_delta;
    ConflictSatReport report;
};

// Certified exact commit adapter: applies `solution` into a copy of `result`, runs
// `verify_routes(board, candidate_result, router_opt)`, and commits into `result` ONLY if
// `violations.empty()`. On any violation (or if `solution` has no committable assignment),
// `result` is left completely untouched and full violation diagnostics are returned.
ConflictCertificationResult certify_and_apply_conflict_solution(
    const Board& board,
    const RouterOptions& router_opt,
    const ConflictZone& zone,
    const ConflictSatResult& solution,
    RouteResult& result,
    bool allow_partial_commit = true);

// Certified exact commit adapter for plan item 228 (--core-grow).
// Commits `solution` into `result` only when `verify_routes()` reports zero violations,
// every non-target zone net stays fully copper-connected, and `target_net_id` keeps every
// previously connected pad pair while strictly increasing its physical connected pad count.
ConflictCertificationResult certify_and_apply_core_grow_solution(
    const Board& board,
    const RouterOptions& router_opt,
    const ConflictZone& zone,
    const ConflictSatResult& solution,
    int target_net_id,
    RouteResult& result);

}  // namespace kr
