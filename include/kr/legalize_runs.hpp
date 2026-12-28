// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Deterministic covered-run interval pruner, outward contact-site generator, and
// per-start zero-undo multi-part trial-move staging engine for placement legalization
// (plan item 510).
//
// Conventions:
//  * All coordinates and distances are in micrometres (double), Y axis up.
//  * All outputs are deterministic across runs, compilers, and thread counts.
//  * Blocked runs are open intervals (lo, hi) where every x with lo < x < hi is
//    provably illegal. Boundary points stay unpruned so exact checks decide them.

#include <compare>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <vector>

#include "kr/geometry.hpp"
#include "kr/placer.hpp"

namespace kr {

// Safety margin in micrometres removed from each end of a blocked run so floating-point
// rounding never skips a legal boundary coordinate.
inline constexpr double kCoveredRunSafetyUm = 1e-3;

// Open blocked interval (lo, hi) on the X axis for one candidate row.
// Every coordinate x that satisfies lo < x && x < hi is provably illegal.
struct BlockedRun {
    double lo = 0.0;
    double hi = 0.0;

    bool empty() const { return !(lo < hi); }
    bool covers(double x) const { return lo < x && x < hi; }
};

// Sorted set of disjoint open blocked runs on one candidate row.
// Supports O(log k) point lookup and O(1) amortized run skipping across sorted arrays
// and uniform candidate grids.
class CoveredRunSet {
public:
    void clear();
    void reserve(std::size_t count);
    void add_run(double lo, double hi);
    void finalize();

    bool empty() const { return runs_.empty(); }
    std::size_t run_count() const { return runs_.size(); }
    const std::vector<BlockedRun>& runs() const { return runs_; }

    // Return true when x falls strictly inside a blocked run (O(log k)).
    bool contains(double x) const;
    // Return the covering run for x, or nullptr when x is uncovered (O(log k)).
    const BlockedRun* covering_run(double x) const;

    // Return the first coordinate >= x that is not strictly inside a blocked run (O(log k)).
    double next_uncovered_right(double x) const;
    // Return the first coordinate <= x that is not strictly inside a blocked run (O(log k)).
    double next_uncovered_left(double x) const;

    // Advance an ascending index in `sorted_xs` past all contiguous covered coordinates.
    // `run_cursor` must start at an index <= the run covering `sorted_xs[idx]` (0 is valid).
    std::size_t skip_covered_ascending(const std::vector<double>& sorted_xs, std::size_t idx,
                                       std::size_t& run_cursor,
                                       std::uint64_t* pruned_count = nullptr) const;

    // Retreat a descending 1-based index `count_left` (next element is `sorted_xs[count_left - 1]`)
    // past all contiguous covered coordinates.
    // `run_cursor` must start at an index >= the run covering `sorted_xs[count_left - 1]`
    // (`run_count()` is valid).
    std::size_t skip_covered_descending(const std::vector<double>& sorted_xs,
                                        std::size_t count_left, std::size_t& run_cursor,
                                        std::uint64_t* pruned_count = nullptr) const;

    // Skip covered uniform grid indices `origin_x + ix * step_x` moving right up to `ix_max`.
    std::int64_t skip_grid_right(double origin_x, double step_x, std::int64_t ix,
                                 std::int64_t ix_max, std::size_t& run_cursor,
                                 std::uint64_t* pruned_count = nullptr) const;

    // Skip covered uniform grid indices `origin_x + ix * step_x` moving left down to `ix_min`.
    std::int64_t skip_grid_left(double origin_x, double step_x, std::int64_t ix,
                                std::int64_t ix_min, std::size_t& run_cursor,
                                std::uint64_t* pruned_count = nullptr) const;

private:
    std::vector<BlockedRun> runs_;
};

// Compute the exact open blocked X run for a movable part with `local_courtyard` at `row_y`
// against an axis-aligned obstacle box with required courtyard gap `required_gap_um`.
// Returns std::nullopt when the obstacle does not block row_y or when required_gap_um < 0.
std::optional<BlockedRun> blocked_run_for_box(const Box& local_courtyard, double row_y,
                                              double required_gap_um, const Box& obstacle_box);

// Append sound open blocked X runs caused by a cutout or keepout polygon at `row_y`.
void append_blocked_runs_for_polygon_obstacle(const Box& local_courtyard, double row_y,
                                              double required_gap_um,
                                              const std::vector<Vec2>& polygon,
                                              CoveredRunSet& out);

// Append sound open blocked X runs for positions outside the board outline or closer than
// `edge_margin_um` to an outline edge at `row_y`.
void append_blocked_runs_for_outline_outside(const Box& local_courtyard, double row_y,
                                             double edge_margin_um,
                                             const std::vector<Vec2>& outline,
                                             CoveredRunSet& out);

// --- Outward contact-site generator ---

struct ContactSite {
    Vec2 pos_um{0.0, 0.0};
    std::int64_t disp_nm = 0;
    std::int64_t y_nm = 0;
    std::int64_t x_nm = 0;

    bool operator<(const ContactSite& other) const {
        if (disp_nm != other.disp_nm) return disp_nm < other.disp_nm;
        if (y_nm != other.y_nm) return y_nm < other.y_nm;
        return x_nm < other.x_nm;
    }
    bool operator==(const ContactSite& other) const {
        return disp_nm == other.disp_nm && y_nm == other.y_nm && x_nm == other.x_nm;
    }
};

struct ContactSiteGrid {
    Box domain_um{};
    bool valid = false;
    std::vector<double> sorted_xs;
    std::vector<double> sorted_ys;
    std::vector<double> outward_ys;
};

struct LegalizeRunOptions {
    // Non-negative weight on incident wirelength added to displacement cost.
    double hpwl_weight = 0.0;
    bool include_neighbor_contact_edges = true;
    bool include_grid_lines = true;
    int max_grid_steps_per_axis = 256;
    // Optional radius bound for neighbor contact edges (0 = include all active neighbors).
    double contact_search_radius_um = 0.0;
};

// Build the deterministic candidate X/Y contact grid for one movable part orientation.
ContactSiteGrid build_contact_site_grid(const PlacerBoard& board, const FloorplanSpec& floorplan,
                                        const PlacerOptions& options, std::size_t part_idx,
                                        Vec2 target_pos, double angle_deg, PlacerSide side,
                                        const std::vector<std::uint8_t>& active_mask,
                                        const LegalizeRunOptions& run_opts = {});

// Generate candidate contact sites outward from `target_pos`, sorted by (disp_nm, y_nm, x_nm).
// When `max_sites > 0`, return at most the closest `max_sites` sites.
std::vector<ContactSite> generate_outward_contact_sites(const ContactSiteGrid& grid,
                                                        Vec2 target_pos,
                                                        std::size_t max_sites = 0);

// --- Deterministic pose ordering and covered-run legalizer ---

// Strict total order key quantized to integer nanometres and millidegrees so the winner
// never depends on candidate visit order or floating-point epsilon transitivity.
struct LegalizePoseKey {
    std::int64_t cost_nm = 0;
    std::int64_t disp_nm = 0;
    int side = 0;
    int angle_mdeg = 0;
    std::int64_t y_nm = 0;
    std::int64_t x_nm = 0;

    auto operator<=>(const LegalizePoseKey&) const = default;
};

struct LegalizePose {
    bool found = false;
    Vec2 pos_um{0.0, 0.0};
    double angle_deg = 0.0;
    PlacerSide side = PlacerSide::Front;
    double cost_um = std::numeric_limits<double>::infinity();
    double disp_um = std::numeric_limits<double>::infinity();
    LegalizePoseKey key{};
};

struct LegalizeRunStats {
    std::uint64_t total_grid_sites = 0;
    std::uint64_t coordinates_pruned_by_runs = 0;
    std::uint64_t coordinates_pruned_by_bound = 0;
    std::uint64_t legality_checks_run = 0;
    std::uint64_t rows_visited = 0;
    std::uint64_t rows_pruned_by_bound = 0;
    std::uint64_t covered_runs_built = 0;

    double pruned_fraction() const {
        if (total_grid_sites == 0) return 0.0;
        const std::uint64_t pruned = coordinates_pruned_by_runs + coordinates_pruned_by_bound;
        return static_cast<double>(pruned) / static_cast<double>(total_grid_sites);
    }
};

struct LegalizeBoardResult {
    bool ok = true;
    int movable_parts = 0;
    int placed_parts = 0;
    std::vector<std::string> unplaced_parts;
    LegalizeRunStats stats{};
};

// Exact hard-constraint check for placing `part_idx` at `(pos_um, angle_deg, side)` against
// board outline, cutouts, keepouts, hard fences, active parts, local keepouts, hard keep_away,
// and inter-net pad clearance rules.
bool is_legalize_pose_valid(const PlacerBoard& board, const FloorplanSpec& floorplan,
                            const PlacerOptions& options, std::size_t part_idx, Vec2 pos_um,
                            double angle_deg, PlacerSide side,
                            const std::vector<std::uint8_t>& active_mask);

// Unpruned exhaustive reference legalizer over the contact-site grid for one part.
LegalizePose find_best_legal_pose_reference(const PlacerBoard& board,
                                            const FloorplanSpec& floorplan,
                                            const PlacerOptions& options, std::size_t part_idx,
                                            Vec2 target_pos, double target_angle_deg,
                                            PlacerSide target_side,
                                            const std::vector<std::uint8_t>& active_mask,
                                            const LegalizeRunOptions& run_opts = {},
                                            LegalizeRunStats* stats = nullptr);

// Covered-run pruned legalizer over the same contact-site grid for one part.
// Produces bit-for-bit identical poses to `find_best_legal_pose_reference`.
LegalizePose find_best_legal_pose_pruned(const PlacerBoard& board, const FloorplanSpec& floorplan,
                                         const PlacerOptions& options, std::size_t part_idx,
                                         Vec2 target_pos, double target_angle_deg,
                                         PlacerSide target_side,
                                         const std::vector<std::uint8_t>& active_mask,
                                         const LegalizeRunOptions& run_opts = {},
                                         LegalizeRunStats* stats = nullptr);

// Full-board deterministic legalization: unpruned reference vs covered-run pruned engine.
LegalizeBoardResult legalize_board_reference(PlacerBoard& board, const FloorplanSpec& floorplan,
                                             const PlacerOptions& options,
                                             const LegalizeRunOptions& run_opts = {});

LegalizeBoardResult legalize_board_pruned(PlacerBoard& board, const FloorplanSpec& floorplan,
                                          const PlacerOptions& options,
                                          const LegalizeRunOptions& run_opts = {});

// --- Per-start zero-undo multi-part trial-move staging engine ---

struct PartPoseState {
    Vec2 pos_um{0.0, 0.0};
    double angle_deg = 0.0;
    PlacerSide side = PlacerSide::Front;

    bool operator==(const PartPoseState& other) const {
        return pos_um.x == other.pos_um.x && pos_um.y == other.pos_um.y &&
               angle_deg == other.angle_deg && side == other.side;
    }
};

struct SharedStateMutationCounters {
    std::uint64_t pose_writes = 0;
    std::uint64_t spatial_grid_writes = 0;
    std::uint64_t net_state_writes = 0;
    std::uint64_t commits = 0;

    std::uint64_t total_writes() const {
        return pose_writes + spatial_grid_writes + net_state_writes;
    }
};

struct StagedPartDelta {
    std::size_t part_idx = 0;
    PartPoseState pose{};
    Box courtyard_um{};
    Box collision_um{};
};

struct TrialMoveEvaluation {
    bool legal = false;
    double hpwl_delta_um = 0.0;
    double new_total_hpwl_um = 0.0;
    std::size_t nets_evaluated = 0;
};

struct TrialMoveProposal {
    std::vector<std::pair<std::size_t, PartPoseState>> moves;
};

// Committed shared placement state holding poses, a bucketed 2D spatial grid, and
// per-net HPWL state. All read queries are strictly const and thread-safe.
class PlacementSharedState {
public:
    struct NetPinRef {
        std::size_t part_idx = 0;
        std::size_t pin_idx = 0;
    };
    struct SharedNet {
        std::string name;
        double weight = 1.0;
        double min_clearance_um = 0.0;
        double cached_hpwl_um = 0.0;
        std::vector<NetPinRef> pins;
    };

    static PlacementSharedState build(const PlacerBoard& board, const PlacerOptions& options);

    std::size_t part_count() const { return poses_.size(); }
    std::size_t net_count() const { return nets_.size(); }

    const PartPoseState& pose(std::size_t part_idx) const { return poses_[part_idx]; }
    const Box& courtyard(std::size_t part_idx) const { return courtyards_[part_idx]; }
    const Box& collision_box(std::size_t part_idx) const { return collisions_[part_idx]; }
    const SharedNet& net(std::size_t net_idx) const { return nets_[net_idx]; }
    const std::vector<std::size_t>& part_nets(std::size_t part_idx) const {
        return part_nets_[part_idx];
    }
    double total_weighted_hpwl() const { return total_weighted_hpwl_; }
    double max_pair_margin_um() const { return max_pair_margin_um_; }
    const SharedStateMutationCounters& counters() const { return counters_; }

    // Read-only thread-safe spatial query writing sorted unique part indices into `out_parts`.
    void query_spatial_box(const Box& query_box, std::vector<std::size_t>& out_parts) const;

    // Read-only thread-safe Y-band query writing sorted unique part indices into `out_parts`.
    void query_y_band(double y0, double y1, std::vector<std::size_t>& out_parts) const;

    // Recompute exact canonical total weighted HPWL across all nets without mutating state.
    double recompute_exact_total_hpwl() const;

    // Copy committed poses back onto `board`.
    void sync_to_board(PlacerBoard& board) const;

private:
    friend class TrialMoveStaging;

    void grid_insert(std::size_t part_idx, const Box& box);
    void grid_remove(std::size_t part_idx, const Box& box);
    void apply_part_commit(std::size_t part_idx, const PartPoseState& pose, const Box& courtyard,
                           const Box& collision);
    void apply_net_commit(std::size_t net_idx, double new_hpwl_um);

    Box domain_{};
    int grid_side_ = 1;
    double max_pair_margin_um_ = 0.0;
    std::vector<PartPoseState> poses_;
    std::vector<Box> courtyards_;
    std::vector<Box> collisions_;
    std::vector<std::vector<std::size_t>> grid_bins_;
    std::vector<std::size_t> large_parts_;
    std::vector<std::vector<std::size_t>> y_strips_;
    std::vector<SharedNet> nets_;
    std::vector<std::vector<std::size_t>> part_nets_;
    double total_weighted_hpwl_ = 0.0;
    SharedStateMutationCounters counters_{};
};

// Per-start / thread-local staging buffer for multi-part swap and relocation trial moves.
// Rejected trials perform zero writes to `PlacementSharedState`.
class TrialMoveStaging {
public:
    explicit TrialMoveStaging(std::size_t part_count = 0, std::size_t net_count = 0);

    void reset_for_state(const PlacementSharedState& shared);
    void begin_trial();

    // Stage a new pose for `part_idx` (overwrites any prior staged move for `part_idx` in this trial).
    void stage_part(const PlacementSharedState& shared, const PlacerBoard& board,
                    std::size_t part_idx, const PartPoseState& new_pose);

    // Stage a two-part position (and optional side) swap.
    void stage_swap(const PlacementSharedState& shared, const PlacerBoard& board,
                    std::size_t part_a, std::size_t part_b, bool swap_side = true);

    bool is_staged(std::size_t part_idx) const;
    const PartPoseState& effective_pose(const PlacementSharedState& shared,
                                        std::size_t part_idx) const;
    const Box& effective_courtyard(const PlacementSharedState& shared,
                                   std::size_t part_idx) const;
    const std::vector<StagedPartDelta>& staged_moves() const { return moves_; }

    // Evaluate legality and incremental HPWL delta without writing to `shared` or `board`.
    TrialMoveEvaluation evaluate(const PlacementSharedState& shared, const PlacerBoard& board,
                                 const FloorplanSpec& floorplan, const PlacerOptions& options,
                                 const std::vector<std::uint8_t>& active_mask);

    // Drop the staged trial in O(1) time with zero shared-state writes.
    void discard();

    // Commit all staged part deltas and touched net deltas atomically into `shared`
    // (and optionally into `board`). Returns false if no moves are staged.
    bool commit(PlacementSharedState& shared, PlacerBoard* board = nullptr);

private:
    struct StagedNetDelta {
        std::size_t net_idx = 0;
        double new_hpwl_um = 0.0;
    };

    std::uint64_t epoch_ = 1;
    std::vector<std::uint64_t> part_epoch_;
    std::vector<std::size_t> part_slot_;
    std::vector<StagedPartDelta> moves_;
    std::vector<std::uint64_t> net_epoch_;
    std::vector<StagedNetDelta> net_deltas_;
    std::vector<std::size_t> scratch_neighbors_;
    bool evaluated_ = false;
    bool last_legal_ = false;
};

// Evaluate a list of multi-part trial proposals across `num_threads` worker threads using
// independent per-thread `TrialMoveStaging` buffers against a read-only `PlacementSharedState`.
// Output order and values are bit-for-bit identical for any `num_threads >= 1`.
std::vector<TrialMoveEvaluation> evaluate_trial_proposals_parallel(
    const PlacementSharedState& shared, const PlacerBoard& board, const FloorplanSpec& floorplan,
    const PlacerOptions& options, const std::vector<std::uint8_t>& active_mask,
    const std::vector<TrialMoveProposal>& proposals, int num_threads = 1);

}  // namespace kr
