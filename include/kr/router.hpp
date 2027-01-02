// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// CPU grid router: octilinear multi-layer A* with negotiated congestion
// (PathFinder-style rip-up and reroute) and through vias.
//
// Output is DRC-clean by construction: clearances are enforced with conservative
// grid stamps, terminal moves are checked with exact geometry, and the final result
// is re-checked by an exact verifier; any net that still violates is removed and
// reported as unrouted rather than emitted.

#include <array>
#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "kr/board.hpp"
#include "kr/copper_legalize.hpp"
#include "kr/layer_direction_profile.hpp"
#include "kr/bus_guidance.hpp"
#include "kr/gate_loop.hpp"
#include "kr/gpu_capability.hpp"
#include "kr/current_sizing.hpp"
#include "kr/dru_rules.hpp"
#include "kr/learned_potential.hpp"
#include "kr/pad_via_array.hpp"
#include "kr/page_alloc.hpp"
#include "kr/power_planes.hpp"
#include "kr/escape_lanes.hpp"
#include "kr/widen_kept.hpp"
#include "kr/sense_tap.hpp"
#include "kr/unrouted_explain.hpp"

namespace kr {

namespace raster { struct Audit; }

namespace detail {
class SurfaceRouting;
class TrialViaPrices;
const float* trial_via_row(const TrialViaPrices& prices, int net);
}

class RegionalStackMap;
struct BgaCandidateBatch;
struct LayerAssignBatch;

struct BgaAdapter {
    int ordinal = -1;
    std::string name, arch;
    bool integrated = false;
    int compute_units = 0;
    std::uint64_t vram_bytes = 0;
    int pci_bus = 0, pci_device = 0;
};

struct BgaMacroReport {
    bool enabled = false;
    int adapters_probed = 0;
    std::optional<BgaAdapter> selected_device;
    std::string fallback, error;
    std::size_t arrays = 0, escapes = 0, assigned_nets = 0;
    std::size_t escape_chunks = 0, layer_chunks = 0;
    int rejected_scores = 0;
};

struct InitialSessionStats;
struct MisConflictGraph;
struct GpuAdvisory;

// The HIP runtime gives these properties for each adapter (item 83).
struct GpuAdapterInfo {
    int ordinal = -1;                  // backend device ordinal (never assumed to be 0)
    std::string name;                  // device product name (e.g. "AMD Radeon RX 9070 XT")
    std::string arch;                  // gcnArchName / ISA target (e.g. "gfx1201")
    int compute_units = 0;             // multiProcessorCount
    std::uint64_t vram_bytes = 0;      // totalGlobalMem (dedicated VRAM for discrete adapters)
    bool integrated = false;           // true for APU / iGPU
    int pci_bus_id = -1;               // PCIe bus ID (>= 0 when present)
    int pci_device_id = -1;            // PCIe device ID (>= 0 when present)
    bool supports_int64_atomics = true;
    bool operator==(const GpuAdapterInfo&) const = default;
};

// The report identifies the adapter or gives the cause of CPU fallback.
struct GpuAdapterSelection {
    bool gpu_selected = false;
    bool cpu_fallback = true;
    int ordinal = -1;
    std::string name;
    std::string arch;
    int compute_units = 0;
    std::uint64_t vram_bytes = 0;
    bool integrated = false;
    std::string selection_reason;
    int adapters_probed = 0;
    bool operator==(const GpuAdapterSelection&) const = default;
};

// The report gives totals for all waves with --gpu-mis.
struct GpuMisNegotiateStats {
    bool enabled = false;
    bool hip_compiled = false;
    bool hip_dispatched = false;
    int hip_chunks_dispatched = 0;
    int min_candidates_threshold = 2048;
    int waves_evaluated = 0;
    int waves_below_threshold = 0;
    long long candidates_evaluated = 0;
    long long edges_evaluated = 0;
    long long chunks_planned = 0;
    int max_chunk_candidates_observed = 0;
    int max_chunk_edges_observed = 0;
    int max_chunk_estimated_ms = 0;
    bool tdr_guard_satisfied = true;
    long long selected_candidates = 0;
    long long kept_previous_routes = 0;
    long long sanitized_non_finite_scores = 0;
    long long advisory_conflicts_rejected = 0;
    long long advisory_invalid_indices_rejected = 0;
    int advisory_fallbacks = 0;
    GpuAdapterSelection selected_device;
};
class LiveViewServer;
class RouteEventQueue;
struct WaveCapture;

// Progress report, delivered through RouterOptions::progress.
struct Progress {
    std::string phase;     // "negotiate", "endgame", "repair", "cleanup", "verify" or "done"
    int pass = 0;          // negotiation pass (1-based), 0 outside negotiation
    int nets_in_conflict = 0;
    double seconds = 0;    // since routing started
    int routed = 0, total = 0;  // provisional until final connectivity verification
    long long expansions = 0;
};

// Plan item 33, count 3: order in which a net's pads join its growing tree (measurement option;
// Prim is the default).
enum class PinOrder {
    Prim = 0,      // nearest pad to the current tree first (default)
    Farthest = 1,  // farthest pad from the current tree first
    Dsn = 2,       // order the pads appear in the DSN
};

// The plan resolves pin names to positions in Net::pads before the first search.
struct PinTree {
    enum class Kind { Chain, Star, Tee };
    Kind kind = Kind::Chain;
    std::vector<std::size_t> order;  // First pin is the source or star hub.
};

// Experiments of plan item 28 (convergence of negotiation). Each is off by default, changes the
// routes when on, and depends on nothing but the board and the options: never on the thread
// count. `--converge` sets them.
struct ConvergenceOptions {
    // After the first pass, route a pass's nets in the order of how many passes in a row each
    // has been in conflict, longest first; ties keep today's order (by size).
    bool conflict_order = false;
    // Stop negotiating as soon as a pass leaves at most this many nets in conflict (and at
    // least one), and let the endgame settle them without sharing. 0 = off.
    int endgame_handoff = 0;
    // A pass after the first that routes at most this many nets reroutes only their
    // conflicting connections (RouterOptions::partial_negotiation, for those passes). 0 = off.
    int tail_partial = 0;
    // In every pass after the first, a net of at least this many connections reroutes only its
    // conflicting connections; smaller nets are rerouted whole, as today. 0 = off.
    int big_partial = 0;
    // A two-phase schedule: as today until a pass leaves no fewer nets in conflict than the one
    // before it; from then on the present cost grows by the square root of pres_growth per pass
    // and the history step is doubled.
    bool two_phase = false;
    // After a pass that leaves no fewer nets in conflict than the best pass so far, history is
    // also added over the footprint a track claims round each conflicting vertex: half a step
    // times the number of such passes in a row.
    bool history_spread = false;
    // The history step shrinks with the pass and with the conflict left: hist_increment * 8 /
    // (pass * sqrt(conflicting vertices)), at most 4 * hist_increment.
    bool history_decay = false;
    // While negotiating, price sharing on the margin map (the footprint the no-sharing phases
    // keep clear, wider than the exact one) instead of the exact map.
    bool soft_margin = false;
    bool any() const {
        return conflict_order || endgame_handoff > 0 || tail_partial > 0 || big_partial > 0 || two_phase || history_spread ||
               history_decay || soft_margin;
    }
};

// Plan item 207 (decision 46): how a search chooses its path.
enum class SearchContract {
    Off,       // the path follows from the order of the heap
    Index,     // least integer cost; of equal offers, the one from the smaller cell index
    Straight,  // least integer cost; of equal offers, first the one without a bend
};

struct RouterOptions {
    double grid_um = 0;               // 0 = automatic
    double edge_clearance_um = 500;   // copper to board edge
    double min_clearance_um = 0;      // board-wide minimum clearance floor
    double hole_clearance_um = 250;   // via drill to other-net copper
    double hole_to_hole_um = 250;     // drill to drill (any nets)
    double hole_to_hole_other_net_um = 0;  // drill to drill of different nets; no effect if it is not the larger value
    double hole_gap(bool same_net) const {
        return same_net ? hole_to_hole_um : std::max(hole_to_hole_um, hole_to_hole_other_net_um);
    }
    // Added to every clearance rule (copper, edge, hole). KiCad's DSN export approximates
    // arcs (e.g. rounded-rectangle pad corners) with chords inside the true outline, by up
    // to its 5 um arc tolerance, and both DSN and SES round coordinates; this absorbs that.
    double clearance_margin_um = 10;
    // Margin between routed tracks and vias of different nets, used instead of
    // clearance_margin_um there (capped at it): their shapes reach KiCad exactly (segments
    // with round ends, circles), so only coordinate rounding needs absorbing: the margin kept
    // is at least twice the DSN resolution unit the session is written in. Against pads,
    // keepouts, pours, existing copper, the edge and holes the full margin still applies.
    double routed_margin_um = 1;
    // Neck-down: a wide net that can only reach a pad at the narrowest class width is routed
    // at that width within this distance of the pad (0 = disabled).
    double neckdown_um = 1000;
    double plane_fanout_um = 3000;    // skipped nets with a pour: max reach of a pad's stub to a via into the pour (0 = off)
    // Automatic and explicit power-plane planning (plan items 17, 65, 68). Off by default so
    // default routing stays 100% byte-identical.
    bool auto_planes = false;
    bool relax_thermal_gap = false;
    std::vector<std::string> current_planes;  // Continuous planes that can cool adjacent traces.
    bool power_stage_pours = false;              // opt-in switching power-stage polygon bridges & nested zone families (Item 192)
    std::vector<ZoneFamilySpec> zone_families;   // declarative priority-nested power-stage zone families (Item 192)
    // Wave 94 Plan Item 1104: opt-in oriented thermal & current via-array synthesis on large
    // exposed plane pads with IPC-2152 sizing and mandatory VIPPO/wicking disclosure.
    // Off by default so default routing stays 100% byte-identical.
    bool pad_vias = false;
    PadViaArrayConfig pad_via_config;
    bool allow_split_planes = true;
    bool edge_pad_windows = false;
    bool protect_outer_power_layers = false;  // Always protect inner power layers.
    std::vector<std::string> power_layer_allowlist;  // Exact NET:LAYER grants for automatic tracks.
    std::vector<std::string> plane_specs;        // explicit NET:LAYER assignments
    double plane_share_um = 0.0;                 // hierarchical leader/follower plane-via sharing radius in um (0 = off)
    std::vector<std::string> plane_solid_nets;   // nets using solid pad connections (connect_pads yes) instead of thermals
    bool plane_thru_hole_only = false;           // emit connect_pads thru_hole_only (solid SMD, thermal PTH) on non-solid zones
    std::vector<std::pair<std::string, double>> layer_copper_thickness_um;  // optional per-layer copper thickness from KiCadStackup
    // IPC-2152 copper-weight current sizing, plane stitching/return vias, and foreign obstacle zones (Step W3).
    // All off / empty by default so default routing stays 100% byte-identical.
    std::vector<NetCurrentSpec> net_currents;    // declared net/connection currents (--net-current / --currents-file)
    double temp_rise_c = kDefaultDeltaTC;        // default IPC-2152 temperature rise in C (--temp-rise-c, default 10 C)
    double stitch_spacing_mm = 0.0;              // deterministic stitching via grid spacing in mm (0 = off)
    bool auto_stitch_pitch = false;              // opt-in auto 2-5 mm ground stitch pitch avoiding foreign pours (item 115)
    bool power_width_fallback = false;           // opt-in retry incomplete wide power nets at netclass width (item 115)
    bool obstacle_zones = false;                 // treat pre-existing foreign copper pour zones as hard copper obstacles
    std::optional<KiCadStackup> stackup;         // optional native KiCadStackup for copper thickness & via barrel span
    // Nets not to route at all (e.g. ones a copper pour will connect). Their pads still
    // block other nets.
    std::vector<std::string> skip_nets;
    int max_iterations = 20;          // negotiation passes (20 for wide-batch default; sequential defaults to 40)
    int stall_iterations = 6;         // stop negotiating after this many passes without fewer conflicts (0 = never)
    // Step S12 (plan item 40, decision 32): sequential negotiation marginal-yield stop rule
    // (yield_w4_m40M_p10). Stops sequential negotiation (not wide_batch) at the end of pass
    // iter + 1 >= yield_stop_min_pass when the last yield_stop_window passes spent strictly more
    // than yield_stop_exp_per_cleared * max(1, best_conflicts_cleared) expansions. 0 disables.
    int yield_stop_window = 4;
    int yield_stop_min_pass = 10;
    long long yield_stop_exp_per_cleared = 40'000'000LL;
    double via_cost = 0;              // 0 = automatic (in grid steps)
    double bend_cost = 0.25;
    std::optional<LayerDirectionProfile> router_profile;
    double layer_direction_cost = 0;  // extra cost (x step) against a layer's preferred direction: even layers horizontal, odd vertical          // extra cost per direction change (grid steps)
    double astar_weight = 1.0;        // heuristic weight (>1 = faster, slightly less optimal)
    // Plan item 23: skip a connection's fallback search when it can only fail as the window
    // search before it did (the same search, or a failure that never met its window's edge).
    // Exact: the routes are the same either way unless a budget in expansions is reached. Off
    // only for tests that show that.
    bool skip_known_failures = true;
    // Plan item 9 (tests only, no command-line option): return failure immediately when the
    // admissible backward heuristic exhausts the window without reaching any source. Off only
    // for tests that compare outcomes with the exact failure test on and off.
    bool heuristic_fail_test = true;
    // Plan item 9 (tests only, no command-line option): override the expansion trigger for the
    // post-negotiation backward heuristic (-1 = default 8192; 0 = activate before expansion 0,
    // used by tests on small synthetic boards).
    long long heuristic_trigger = -1;
    // Plan item 9 (tests only, no command-line option): override the Stage-2 fine-grid backward
    // escalation trigger (-1 = defaults 131072 penalised / 524288 hard).
    long long heuristic_stage2_trigger = -1;
    double pres_growth = 1.7;         // negotiation: present-congestion factor growth per pass
    double hist_increment = 0.5;      // negotiation: history cost added per conflict per pass
    bool reroute_all = false;         // negotiation: reroute every net each pass (classic PathFinder)
    double max_cells = 60e6;          // grid size cap (all layers); grid is coarsened to fit
    double time_limit_s = 0;          // 0 = unlimited (starts at job start, shared across phases)
    // Optional job start time for --time-limit-s (plan item 360). When set and time_limit_s > 0,
    // the deadline is *time_limit_start + time_limit_s so earlier job work (input loading, earlier
    // plan stages, multi-pass retries) counts toward the limit.
    std::optional<std::chrono::steady_clock::time_point> time_limit_start;
    // A limit on the run's work in place of its time: once the fine searches have made this
    // many A* expansions the run is cancelled, as if `cancel` below had said stop (0 or less =
    // no limit; asked where the time limit is, so the search under way is finished first). It
    // is counted, not timed: a run that reaches it stops at the same place on every machine,
    // which is what a test or the fuzz harness needs of a limit. For one routing thread only
    // (threads == 1, no portfolio, no speculation): with more, the check that sees the count
    // pass the limit depends on timing, and route_board() refuses the two together.
    long long max_expansions = 0;
    int threads = 0;                  // worker threads; 0 = all hardware threads (results don't depend on it)
    int batch_size = 32;              // nets routed concurrently per batch (1 = strictly sequential)
    bool crowded_source = false;
    bool reachability_abort = false;
    long long reachability_threshold = 100'000;
    int search_mem_mb = 0;  // MiB per A* window. Zero removes the limit.
    double max_scratch_mb = 2048;     // memory budget for per-thread search state; caps the thread count
    bool partial_negotiation = false; // negotiation reroutes only a net's conflicting connections, not whole nets
    ConvergenceOptions convergence;   // plan item 28's experiments (all off)
    // Rip-up repair after the endgame: passes over the incomplete nets in which each takes its
    // least-conflicting path and the nets in its way are rerouted around it (kept only when
    // the board then routes more, conflict-free). 0 = off.
    int repair_rounds = 3;
    // In repair, bar the copper of the nets already moved (and of the net that started the
    // repair) to the search of the next net moved, so that it goes round them instead of
    // crossing them and being undone.
    bool repair_bar_locked = false;
    // The optional serial pass accepts only complete, certified assignments.
    bool conflict_repair = false;
    // Each pair gives the pad name and the net that blocks its exit.
    std::vector<std::pair<std::string, std::string>> local_blockers;
    // Plan item 228: grow the window of each bounded UNSAT core until a route exists,
    // the window limit is reached, or the bare board has no path. Off by default.
    bool core_grow = false;
    // Item 94. Both recovery passes are optional.
    bool post_smooth_recovery = false;
    bool gnd_conegotiate = false;
    // Escape planner: before routing, give every pin of a fine-pitch part (one whose pins are
    // too close for a track to pass between) a reserved stub and via, alternately outward and
    // inward; kept only where a connection uses it. Default on (Step C9, plan item 15);
    // --no-escape-planner turns it off.
    bool escape_planner = true;
    bool gpu_escape_macros = false;
    // Optional providers for untrusted score batches. The CPU checks every row.
    std::function<void(const BgaCandidateBatch&, std::vector<std::int64_t>&)> bga_escape_scorer;
    std::function<void(const LayerAssignBatch&, std::vector<std::int64_t>&)> bga_layer_scorer;
    // Step R6 (plan item 55, opt-in): directional escape lanes and ordered bus fan-outs for
    // regular 2D BGA pin arrays and multi-row connector/bus headers. Default OFF so default
    // routing and --escape-planner stay 100% bit-identical.
    bool escape_lanes = false;
    // Internal/test knob (no CLI option): enable topology-first monotonic channel ordering
    // before grid embedding when escape_lanes is active (default true).
    bool escape_lanes_topology_first = true;
    // Congestion-aware global routing (plan item 11, opt-in): before detailed negotiation, run a
    // capacity-constrained coarse global router, guide detailed searches along adaptively widened
    // corridors, and re-plan conflicting nets on real occupancy once after pass 3.
    bool global_route = false;
    // Item 230, C++ API only. Reserve BGA pad-to-plane vias before signal escapes.
    bool bga_power_reserve = false;
    // Tests only (no command-line option): minimum grid cells per layer for the coarse global
    // graph (0 = default kCorridorMinCells). Lets synthetic unit tests exercise global routing
    // on small grids without slowing down coverage builds.
    std::size_t global_min_cells = 0;
    bool detour_retry = false;  // retry flagged routes after verification
    double detour_ratio = 3.0;
    int detour_vias = 2;
    bool cleanup = true;              // after routing, reroute nets with vias to remove the ones not needed
    bool taut_corridor = false;       // plan item 242: opt-in rule-aware taut-path corridor shortening
    bool tangent_paths = false;       // item 496: compare whole spans with the taut path and its fillets
    bool topological_cdt = false;     // Try planar two-pad bundles after grid routing.
    bool arc_fillets = false;         // plan item 243: opt-in checked tangent arc fillets on corners
    bool route_tidy = false;          // plan item 139: opt-in transactional post-route tidy passes behind ImprovementGate
    // Plan item 87 (Step C12): opt-in mid-negotiation solo-unroutable pruning with rip-up
    // cascade capping.
    bool prune_unroutable = false;
    // Plan item 87 (Step C12) & Decision 52: mid-negotiation bad-pass explosion rollback and
    // end-of-negotiation best-snapshot dual-settlement. Default on; --no-pass-rollback turns it off.
    bool pass_rollback = true;
    // Incremental routing. Existing copper (the DSN's wiring) joins the pads it touches: those
    // connections count as routed (NetRoute::connections_existing), and a new connection may
    // end anywhere on that copper. -1 = on when the DSN has wiring, 0 = off (existing copper is
    // only an obstacle and every connection is routed again), 1 = on.
    int incremental = -1;
    // Route only these nets, and the nets with a pad on these parts (references); empty both =
    // every net. The others keep their copper and are not touched.
    std::vector<std::string> only_nets;
    std::vector<std::string> only_parts;
    std::vector<std::string> protected_nets;  // Exact names after the CLI expands the patterns.
    // Remove these nets' existing copper and route them afresh (routed even when only_nets or
    // only_parts leave them out).
    std::vector<std::string> reroute_nets;
    // Limit reroute_nets to unlocked pieces strictly inside this rectangle (DSN micrometres).
    std::optional<Box> reroute_box;
    // Remove existing copper of the nets being routed that no longer reaches a pad (see
    // RouteResult::removed_copper).
    bool drop_dangling = false;
    bool verify = true;               // exact re-check; drop nets that violate (keep on!)
    // Failure diagnostics: for every pad left unrouted, re-search its connection with sharing
    // allowed (but heavily penalised) and report the nets the cheapest such path still
    // crosses, the congestion it meets, and the stage that lost it (NetRoute::explain).
    bool explain_unrouted = false;
    // Profiling: record the N searches that expanded the most nodes (RouteResult::top_searches).
    // 0 = off. The per-phase profile (RouteResult::phases) is always kept.
    int profile_searches = 0;
    // Record every net routed in every negotiation pass (PhaseProfile::nets): its window, its
    // batch and its expansions. tools/ready_set.py reads them to say how many nets could run at
    // once under another rule of scheduling. Changes no route.
    bool profile_nets = false;
    bool stage_hashes = false;  // Record copper and live airlines at each completed stage.
    // Plan item 12: record each negotiation pass's search corridors (padded by the net's
    // clearance margin) and compute the 8-worker disjoint-corridor expansion and speed-up
    // bounds (PhaseProfile::corridors). Changes no route; off by default.
    bool profile_corridors = false;
    bool profile_budget = false;  // record shared post-negotiation budget decisions by net
    // Experiment of plan item 12 (snapshot batches). When above 0, a negotiation pass takes
    // its nets this many at a time in their fixed order, whatever their windows, rips the
    // group up, routes its nets side by side and unclipped against the maps as they then
    // stand, and stamps them back in order. The result depends on this number and never on
    // the thread count. 0 = off: batches of nets with disjoint windows (batch_size).
    int snapshot_batch = 0;
    // With snapshot_batch: halve the group size every this many passes, down to 1 (staleness
    // matters more as the passes settle). 0 = the same size in every pass.
    int snapshot_halve_every = 0;
    // With snapshot_batch: when 0 or more, two nets share a group only if the boxes of the
    // routes they hold (their pads' box before they have one), each grown by its stamp reach
    // and this many cells, do not overlap; the group is filled from the next nets in order
    // that fit, as the default's batches are. Nets that contend for the same cells are then
    // routed one after another and the rest side by side. -1 = off: the next nets as they come.
    int snapshot_apart = -1;
    // Plan item 12: route every net of a negotiation pass in which sharing is free (the first:
    // its present-sharing cost is 0, so no net's search can see another's route) in one run of
    // the worker pool, instead of batch after batch of nets with disjoint windows. Each net is
    // routed exactly as its batch would have routed it, so the routes, the expansions and the
    // report's work counts (the repeats and the search table's among them: the searches'
    // identities are made batch by batch after the run, from the maps the batches would have
    // read) are the same with it on or off and for any thread count; only how many workers
    // have something to do changes, and batch_size no longer caps them (RouteResult::workers).
    // Does nothing with global_route or snapshot_batch.
    // Off by default until it is timed on the PC.
    bool first_pass_at_once = false;
    // Plan item 64: true Jacobi wide-batch CPU routing (per-context own-stamp subtraction, K=4
    // hash-partitioned negotiation waves with wave-0 power-net co-scheduling and small-tail
    // fallback, batched second_chance with parallel reverse-clearance retries, and batched
    // cleanup). Default on (Step S8); stays deterministic independent of thread count. Set
    // false (--no-wide-batch) for sequential negotiation.
    bool wide_batch = true;
    // Plan item 77 (Step MC5): opt-in single-CCD deterministic sharded-ownership parallel A*
    // inside slow solo default-class searches (> 100,000 expansions). Partitions the open list
    // and node ownership across Q = 8 fixed 2D shards on up to 8 physical cores sharing one L3
    // cache; off by default, changes routes relative to serial A* when triggered, and stays
    // byte-identical across any thread count (1t == 4t == 8t == 16t == 32t).
    bool parallel_astar = false;
    // Plan item 207: with a rule, the path of each search depends on the costs and the rule only,
    // and each limit on expansions is a limit on cost. Then parallel_astar does nothing, and the
    // heuristic weights are 1. Off by default: the routes are different.
    SearchContract search_contract = SearchContract::Off;
    bool learned_potential = false;  // Item 998. Only for the integer search contract.
    // Tests only (no command-line option): with search_contract, expand cells of equal bound in
    // the opposite order.
    bool contract_reverse_heap = false;
    // Tests only (no command-line option): with search_contract, use no lower bound (Dijkstra).
    bool contract_no_bound = false;
    // Profiling: count the legality tests of the A* loop that a cost test placed before them
    // would skip (WorkProfile::legality). Changes no route; off by default because the count
    // itself costs a few loads per neighbour.
    bool count_cost_first = false;
    // Plan item 33, count 2: on each failed search, run a cost-free reverse flood from the target
    // inside the same window (capped at 100,001 cells) and bucket how many failures end within
    // 1k, 10k and 100k cells (WorkProfile::target_failures). Changes no route; off by default.
    // Lazily allocates 4 B/node (tflood_seen) plus up to 100,001 queue entries per worker that
    // encounters a failure, outside max_scratch_mb and the large-page pool.
    bool count_target_failures = false;
    // Item 208. Independent CPU bounds, negotiation only.
    bool wave_occupancy_bound = false;
    bool static_distance_bound = false;
    // Plan item 33, count 3: order in which a net's pads join its tree (default: Prim).
    PinOrder pin_order = PinOrder::Prim;
    std::vector<PinTree> pin_trees;  // Indexed by net. An empty order keeps pin_order.
    // Tests only (no command-line option): check the tables the router keeps beside the
    // occupancy maps against the maps themselves, and the conflict counts it keeps per net
    // against a fresh count, at every place the endgame, the second chance and clean-up rely on
    // them (WorkProfile::self_check). Changes no route; costs a full recount each time.
    bool self_check = false;
    // Tests of the worker pool (plan item 27): when not 0, a batch's nets are all dealt to the
    // routing thread's queue in an order made from this number, so the other workers route only
    // what they steal. Output must be the same for every value.
    unsigned long long pool_shuffle = 0;
    // Ask the system for large pages for the grid's large arrays (plan item 34): on Windows
    // VirtualAlloc with MEM_LARGE_PAGES, which needs the "Lock pages in memory" right on the
    // account; on Linux transparent huge pages by madvise, which is advice only. An array the
    // system refuses is allocated as without the option. Changes no route; what was obtained
    // is in RouteResult::large_pages.
    bool large_pages = false;
    // Plan item 13: how many units of the second chance and of repair run side by side, the
    // one the routing thread is on and those tried ahead of it on replicas of the router. 1 =
    // none tried ahead, the default: the run-ahead is opt-in (Lee, 2026-11-23), because on his
    // PC it took video from 2.7 GB to 6.5 GB and coldfire from 1.8 GB to 6.9 GB for a gain of
    // a few per cent. 0 = the thread count, at most 8, and no more replicas than speculate_mb
    // allows; N = N, whatever the thread count and the memory. The routes, the expansions and
    // the budget are the same for every value. A replica is a whole second router: it takes
    // about as much memory as a run with one thread.
    int speculate = 1;
    // The memory the replicas may take together when `speculate` is 0, in megabytes, by an
    // estimate of 128 bytes per grid node each.
    double speculate_mb = 8192;
    // No replica is made until the units of these phases have cost this many expansions: a
    // board whose later phases are short never pays for one.
    long long speculate_after = 2'000'000;
    // Tests only (no command-line option): force 32x32 tile-paged per-worker A* scratch even when
    // flat whole-board scratch fits inside max_scratch_mb, so unit tests can verify flat == paged
    // bit-identity and paged PagePool / recycling invariants on small synthetic boards.
    bool force_paged_scratch = false;
    // Tests only (no command-line option): 1 = no replica can be built, 2 = none can be brought
    // to the router's state, 3 = only the first crew thread can be started, 4 = a unit fails as
    // it runs on a replica. Either way the routing thread runs the units itself.
    int speculate_break = 0;
    // Plan item 78 (Step MC6b): opt-in deterministic multi-strategy parallel portfolio.
    // 1 = off (default, byte-identical to single-run routing); 2..16 = run N independent
    // deterministic routing configurations concurrently and pick the single best legal solution
    // by portfolio_better() (0 verifier violations, most routed, fewest vias, shortest track,
    // lowest attempt index). Attempt 0 is always the unmodified baseline configuration.
    int portfolio = 1;
    // Opt in to the verified Pareto set (item 280). Called in frontier order on the
    // routing thread before the automatic winner is moved. References last for the call.
    std::function<void(const struct PortfolioChoice&, const struct RouteResult&)> on_portfolio_choice;
    // Plan item 86 (Step P6): best-so-far atomic checkpoints, initial .ses resume, and watchdog.
    bool checkpoint = false;          // atomically write best-so-far .ses on stage improvements
    std::string initial_session;      // existing Specctra .ses loaded as initial wiring
    double watchdog_s = 30.0;         // emit watchdog progress when a stage exceeds N s (0 = off)
    bool verbose = false;
    std::function<void(const std::string&)> log;  // optional log sink
    // Optional hooks. progress is called on the routing thread after each negotiation pass
    // and at each phase change. cancel is polled (at most every cancel_poll_ms, possibly from
    // worker threads, so it must be thread-safe); returning true stops routing early as if the
    // time limit were reached, keeping the best routing found so far.
    std::function<void(const Progress&)> progress;
    std::function<bool()> cancel;
    // Optional checkpoint snapshot sink invoked on the routing thread (or serialized by the
    // portfolio orchestrator) when on_checkpoint is set. When checkpoint == true, fires after
    // escape/prepare, every negotiation pass, endgame, repair/cleanup passes, and verify; when
    // checkpoint == false, fires only at settled conflict-free boundaries for in-memory retention.
    std::function<void(const struct RouteResult&, const std::string&, int)> on_checkpoint;
    // Optional sink for watchdog progress lines (must be thread-safe; required for watchdog
    // output so the background timer thread never invokes a non-thread-safe `log` sink).
    std::function<void(const std::string&)> watchdog_log;
    // Optional monotonic clock for phase timing profiling (default: std::chrono::steady_clock::now).
    // Primarily for deterministic unit tests verifying phase-timing isolation around checkpoints.
    std::function<std::chrono::steady_clock::time_point()> profile_clock;
    // The least time between two calls of cancel, in milliseconds. 0 or less asks it at every
    // check, which is what a test that must not depend on the clock sets.
    int cancel_poll_ms = 100;
    bool profile_endgame = false;  // time the serial route calls for each selected conflicting net
    bool profile_residual = false;  // endgame, clean-up and the existing speculation crew
    // Plan item 85 (Step P5): optional local browser live viewer (--live, --live-port).
    // Binds strictly to 127.0.0.1 (port 0 = OS-assigned ephemeral port). Changes no route unless Stop is triggered.
    bool live = false;
    int live_port = 0;
    RouteEventQueue* live_events = nullptr;  // One ordered producer per direct grid route.
    LiveViewServer* live_view = nullptr;             // optional externally-owned live viewer bridge
    const LiveViewServer* live_stop_source = nullptr;  // internal: shared pass-boundary stop signal (portfolio)
    // Plan item 209: record one wave of wide-batch negotiation (kr/wave_replay.hpp). Changes no route.
    WaveCapture* wave_capture = nullptr;
    // Plan item 81 (Step MC9): opt-in fixed-tree Region-Based Net Decomposition (RND) with
    // checked portals for open connections and disjoint regional endgame waves.
    // Off by default so default routing stays 100% byte-identical.
    bool rnd_decompose = false;
    // Plan item 81 (Step MC9): opt-in deterministic parallel wave execution for endgame
    // (settle_conflicts) and second_chance using sparse per-worker RepairOverlay with canonical
    // net-order conflict-free commit. Off by default so default routing stays 100% byte-identical.
    bool parallel_endgame = false;
    // Tests only (no command-line option): bypass calibrated RND size gates (`min_nets_for_rnd`,
    // `min_spanning_conns`) so small synthetic unit tests exercise RND portal decomposition.
    bool rnd_force_enable = false;
    // Plan item 66 (PR 2): opt-in span-aware blind, buried, micro-via and via-in-pad routing.
    // Off by default so default through-via routing stays 100% bit-identical ([golden]).
    bool allow_partial_vias = false;
    double blind_via_cost_mult = 1.0;     // cost multiplier relative to via_cost for blind vias
    double buried_via_cost_mult = 1.15;   // cost multiplier relative to via_cost for buried vias
    double microvia_cost_mult = 0.85;     // cost multiplier relative to via_cost for micro-vias
    // Plan item 70 (PR 2): opt-in endpoint-clustered bus corridors, middle-out ordering,
    // neighbour attraction, User.* guide polylines, and QFN under-pad/paired escape parity.
    // All off/empty by default so default routing stays 100% bit-identical ([golden]).
    bool bus_corridors = false;
    bool bus_optimize_stub_layers = true;
    BusClusterOptions bus_options;
    BusAttractionParams bus_attraction;
    std::vector<GuidePolyline> guide_polylines;  // in Board Y-up frame (um)
    GuideCorridorOptions guide_options;
    std::vector<int> bus_net_order_override;     // optional deterministic priority order for pass 1
    bool qfn_underpad_escape = false;
    // Plan item 67 (PR 2): opt-in .kicad_dru custom rules, rule areas, keepouts, routing
    // policies, Kelvin star-point routing, and disclosed fab-tier recovery ladder.
    // All off/empty by default so default routing stays 100% bit-identical ([golden]).
    const DruRuleEngine* dru_engine = nullptr;               // non-owning compiled DRU engine
    std::vector<LayerCostOverride> layer_cost_multipliers;   // per-layer routing cost multipliers (finite > 0)
    std::uint64_t poured_inner_layers = 0;                    // inner layers with at least 80% input pour cover
    bool c10_pad_recovery = false;  // Try off-grid pad access and local vias without a change to other copper.
    std::vector<NetLayerRestriction> net_layer_restrictions; // per-net/class allowed copper layer restrictions
    std::vector<KeepAwayRule> keep_away_rules;               // symmetric pairwise hard/soft keep-away rules
    std::vector<std::string> no_neckdown_classes;            // net-class globs forbidden from neckdown/narrowing
    std::vector<ProtectedArea> protected_areas;              // named zones/keepouts restricted to one permitted net (item 359)
    EscalationPolicy escalation;                             // StrictSizes (default) vs Disclosed fab-tier ladder
    // Plan item 118: opt-in checked in-place width repair of kept and routed segments (--widen-kept NET=UM).
    // Empty by default so default routing stays byte-identical.
    std::vector<WidenKeptTarget> widen_kept;
    // Plan item 194: physical Kelvin sense-tap and switching quiet-zone contracts.
    // Empty by default so default routing stays 100% bit-identical ([golden]).
    std::vector<SenseTapContract> sense_taps;
    // Plan item 193: opt-in asymmetric gate-drive and switching-return loop corridors.
    // Empty by default so default routing stays byte-identical ([golden]).
    std::vector<GateLoopSpec> gate_loops;
    // Plan item 131: opt-in deterministic per-bus lane-order alternatives tried within an
    // expansion budget, keeping the best by fixed ranking. Off by default (byte-identical).
    bool bus_lane_orders = false;
    bool bus_lane_order_override_active = false;
    BusLaneOrder bus_lane_order = BusLaneOrder::Default;
    bool bus_serial_pass0 = false;
    long long pass_expansions_budget = 0;
    // Item 83. The CPU selects the routes in each wide batch.
    bool gpu_mis_advisory = false;
    // Tests can change the wave threshold, the proposals, and the list of adapters.
    int gpu_mis_min_candidates = 2048;
    std::function<void(const MisConflictGraph&, GpuAdvisory&)> gpu_mis_advisory_hook;
    const std::vector<GpuAdapterInfo>* gpu_mis_adapters_override = nullptr;

    // Item 249. The direct, serial route owns the checked board and the counters.
    detail::SurfaceRouting* surface_routing = nullptr;
    // Item 629. Only the offline trial owns a frozen price table.
    const detail::TrialViaPrices* trial_via_prices = nullptr;

    // Item 212. Caller-owned for this route only. Compare every candidate cell
    // with the CPU before using it. The normal build never selects a device.
    raster::Audit* raster_audit = nullptr;

    // The caller owns the map. Use native KiCad coordinates for its zones.
    const RegionalStackMap* regional_stacks = nullptr;
};

struct RoutedWire {
    int layer = 0;
    double width = 0;
    std::vector<Vec2> pts;
};

struct RoutedArc {
    int layer = 0;
    double width = 0;
    Vec2 start;
    Vec2 mid;
    Vec2 end;
};

struct RoutedVia {
    int padstack = -1;
    Vec2 pos;
};

// Why one pad of a net is unrouted (RouterOptions::explain_unrouted).
struct UnroutedExplain {
    std::string pad;                  // "REF-PIN"
    std::string stage;                // the reason line it falls under (see NetRoute::issues)
    // "blocked by other nets": a path exists once other nets' copper may be crossed;
    // "static": no path even ignoring other nets' routing (pads, keepouts, edge, rules);
    // "no terminal": the pad has no legal grid terminal; "not checked (time limit)": the
    // time limit had passed (or routing was cancelled), so no search was run.
    std::string kind;
    struct Blocker {
        std::string net;
        int cells = 0;                // conflicting path vertices this net's copper covers
        // This net's own vertices the path would put in conflict. With `cells` 0 the path is
        // clear of its copper but inside its padded conflict disk (a wider class, or a via).
        int reverse_cells = 0;
    };
    std::vector<Blocker> blockers;    // most cells first, then most reverse cells
    int conflict_cells = 0;           // path vertices inside other nets' copper
    int reverse_cells = 0;            // other nets' vertices the path would put in conflict
    double path_mm = 0;               // length of the least-conflicting path
    int path_vias = 0;
    double max_history = 0;           // highest negotiation history cost along that path
    Vec2 where;                       // first conflicting vertex (or the pad when none)
    // Plan item 130: bounded-window minimal UNSAT core or explicit stated reason.
    ScopedUnroutedCore scoped_core;
};

struct NetRoute {
    std::vector<RoutedWire> wires;
    std::vector<RoutedVia> vias;
    int connections = 0;          // pin-to-tree connections required, between pads on the board
    int connections_routed = 0;
    int connections_off_board = 0;  // left out of `connections`: they end on a pad off the board
    // Of connections_routed, those existing copper already made (incremental routing).
    int connections_existing = 0;
    bool fanout = false;
    std::vector<uint8_t> fanout_pads;  // per Board::nets[ni].pads: 1 iff plan_fanout() marked this pad for a fanout tap          // skipped net routed as pad-to-plane fanout stubs
    std::vector<std::string> issues;  // why the net is incomplete, one line per reason (pads listed)
    std::vector<UnroutedExplain> explain;  // per unrouted pad, with RouterOptions::explain_unrouted
    std::vector<RoutedArc> arcs;  // plan item 243: checked tangent arc fillets (empty by default)
    bool complete() const { return connections_routed == connections; }
};

struct ClearanceMeasurement {
    double actual_um;
    std::optional<Vec2> other_where;  // some extra clearance shapes have no pin origin
    int layer;  // -1 if the pair spans several layers
};

struct Violation {
    std::string what;
    int net_a = -1, net_b = -1;
    Vec2 where;
    std::optional<ClearanceMeasurement> clearance = std::nullopt;
};

// Existing copper removed before routing, per net and reason.
struct RemovedCopper {
    int net = -1;
    std::string why;      // "rerouted" (--reroute-nets) or "dangling" (--drop-dangling)
    int segments = 0;     // straight pieces of wire
    int vias = 0;
    double length_um = 0;
};

// Work and wall time of one routing phase (RouteResult::phases). The phases partition the run:
// their expansions, searches and coarse expansions add up to the run's totals.
// Repeated and failed searches in one phase (plan item 23). Counts and expansions are of fine
// searches (corridor searches included, their coarse part not); they do not depend on the
// thread count. "Seen" means a search with the same identity ran earlier in the run (see
// src/search_memo.hpp): exactly, by the event stamp, which no change in reach of the window has
// moved since; or by content, by a hash of the values in reach of the window.
struct SearchRepeats {
    long long failed = 0, failed_expansions = 0;                    // searches that found no path
    long long repeat_failed = 0, repeat_failed_expansions = 0;      // failed, identity seen exactly
    long long repeat_found = 0, repeat_found_expansions = 0;        // found a path, identity seen exactly
    long long content_repeat_failed = 0, content_repeat_failed_expansions = 0;  // the same, by content
    long long content_repeat_found = 0, content_repeat_found_expansions = 0;
    // The search chain of a connection (route_connection): failures of each link.
    long long corridor_failed = 0, corridor_failed_expansions = 0;
    long long window_failed = 0, window_failed_expansions = 0;
    long long fallback_failed = 0, fallback_failed_expansions = 0;
    // Window searches that failed without expanding a node on the window's edge, followed by a
    // fallback search from the same sources over a window that contains it; and how many of
    // those fallbacks found a path (none should: a larger window reaches the same nodes), with
    // the fallbacks' expansions.
    long long interior_failed = 0;
    long long interior_fallback_found = 0, interior_fallback_expansions = 0;
    // Fallback searches not run because they could only fail (RouterOptions::skip_known_failures):
    // the same window as the failed window search, or after an interior failure.
    long long skipped_same = 0, skipped_interior = 0;
    long long skipped_backward = 0;  // of those, skipped in a search from the tree to the pad

    SearchRepeats& operator+=(const SearchRepeats& o);
    SearchRepeats& operator-=(const SearchRepeats& o);
    bool operator==(const SearchRepeats& o) const;
};

// One net routed in a negotiation pass (RouterOptions::profile_nets; plan item 27, step 2).
// Every field but none depends on the thread count: the batches, the windows and the
// expansions are the same on any machine.
struct NetTask {
    int order = 0;              // its place in the pass's fixed order of nets
    int net = 0;                // index into Board::nets
    int batch = 0;              // the batch of the pass it was routed in, counted from 0
    double window[4] = {0, 0, 0, 0};  // its search window in grid cells: x0, y0, x1, y1
    long long expansions = 0;   // A* expansions spent on it inside its batch
    long long solo_expansions = 0;  // and alone afterwards, when it failed in its window
    bool solo = false;          // it failed in its batch window and was rerouted alone
    // Everything it routed lies inside its clip (the window less the stamp reach), so a search
    // clipped to the window would have had room for it. Always true for a net of a batch of
    // several that was not rerouted alone; for a net routed alone it is a measurement.
    bool inside = true;
    bool complete = true;       // every connection of it was routed
    // For the exact schedule of plan item 12 (a net routed ahead of its turn keeps its result
    // only if nothing it read has changed). All in grid cells, x0, y0, x1, y1; empty when
    // x1 < x0.
    int read[4] = {0, 0, -1, -1};      // every cell its searches could read: their windows, grown by the read reach
    int route_old[4] = {0, 0, -1, -1}; // the cells its route held before the pass, grown by its stamp reach
    int route_new[4] = {0, 0, -1, -1}; // and after
};

// One net still in conflict when a negotiation pass ended (RouterOptions::profile_nets; plan
// item 28). The same for any thread count.
struct NetConflict {
    int net = 0;                // index into Board::nets
    int vertices = 0;           // vertices of its route that share a cell's footprint with another net
    int box[4] = {0, 0, -1, -1};  // their bounding box in grid cells: x0, y0, x1, y1
    // A hash of the set of those vertices (FNV-1a over the sorted node indices): two passes with
    // the same value for a net left it in conflict at the same cells.
    unsigned long long cells_hash = 0;
};

// Plan item 12 (RouterOptions::profile_corridors): one corridor footprint definition's
// disjoint-corridor expansion and 8-worker span bounds for a negotiation pass. All counts are in
// A* expansions (fine + coarse) and do not depend on the thread count.
struct CorridorDomainProfile {
    long long confined_searches = 0;
    long long confined_expansions = 0;
    long long max_cell_expansions = 0;
    long long oracle_search_span_8 = 0;
    long long oracle_net_span_8 = 0;
    long long unordered_span_8 = 0;
    long long unordered_concurrent_expansions = 0;
    long long net_ordered_span_8 = 0;
    long long net_ordered_concurrent_expansions = 0;
    long long fixed_order_dag_span_8 = 0;
    long long fixed_order_dag_concurrent_expansions = 0;
    long long fixed_order_batch_span_8 = 0;
    long long fixed_order_batch_concurrent_expansions = 0;

    bool operator==(const CorridorDomainProfile&) const = default;
};

struct CorridorPassProfile {
    bool active = false;
    long long searches = 0;
    long long expansions = 0;
    long long corridor_searches = 0;
    long long corridor_expansions = 0;
    long long window_searches = 0;
    long long window_expansions = 0;
    long long full_board_searches = 0;
    long long full_board_expansions = 0;
    long long max_search_expansions = 0;
    long long max_net_expansions = 0;
    CorridorDomainProfile strict_corridor;
    CorridorDomainProfile confined_domain;
    CorridorDomainProfile expanded_footprint;
    CorridorDomainProfile path_footprint;

    bool operator==(const CorridorPassProfile&) const = default;
};

struct EndgameWork {
    long long route_ns = 0;  // route call only, before stamping and testing the candidate
    long long expansions = 0;  // fine and coarse, as in the phase total
};

struct EndgameChoice {
    int net = -1;
    bool has_seed = false;
    std::optional<EndgameWork> seeded, whole;  // disengaged if that branch was skipped
    std::string kept = "removed";  // seeded, whole, trimmed, or removed
    std::optional<long long> seed_to_fallback_ns;  // launch to launch, only if both calls ran
};

struct CleanupChoice {
    int net = -1, revision = 0;  // prior accepted clean-up changes
    int refreshed_conflicts = 0;  // neighbour counts changed at rip-up; restored if this attempt rolls back
    std::string outcome;
    int old_vias = 0, proposed_vias = 0, old_routed = 0, proposed_routed = 0;
    double old_length = 0, proposed_length = 0;  // grid cells
    std::array<int, 4> old_box{0, 0, -1, -1}, proposed_box{0, 0, -1, -1}, search_window{0, 0, -1, -1};
    long long expansions = 0, route_ns = 0, rollback_ns = 0;
};

struct ViaReduceAttempt {
    std::string net;
    std::string mode;     // "return_pair", "conn_0via", "conn_elev", "whole_0via", "whole_elev"
    std::string outcome;  // "accepted", "no_path", "cap_hit", "no_via_drop", "lost_connections", "lost_pad", "new_conflict", "bad_path"
    int old_vias = 0;
    int new_vias = 0;
    long long expansions = 0;
    long long coarse_expansions = 0;
    long long searches = 0;
    bool operator==(const ViaReduceAttempt&) const = default;
};

struct TableBounds {
    // Payloads only. Occupancy is shared per wave, distance is private per search.
    std::uint64_t wave_peak_bytes = 0, distance_bytes = 0;
    long long wave_tables = 0, distance_tables = 0, wave_lookups = 0, own_corrections = 0;
    double wave_build_seconds = 0;       // routing thread wall time
    double distance_worker_seconds = 0;  // sum across workers, can overlap
};

struct SearchEfficiency {
    long long crowded_source_reversals = 0;
    long long reachability_checks = 0;
    long long reachability_aborts = 0;
    long long failed_strict_expansions = 0;
    long long search_mem_caps = 0;
    long long search_mem_windows = 0;
    long long search_mem_refusals = 0;
    std::uint64_t search_peak_bytes = 0;
};

struct PhaseProfile {
    TableBounds bounds;
    // "setup", "escape planning", "static build", "negotiate 1", "negotiate 2", ..., "endgame",
    // "second chance", "repair", "cleanup", "cleanup second chance", "via pair removal",
    // "layer-change reroute", "export", "smoothing", "finish escapes" or "verify"; phases that
    // did not run are left out.
    std::string name;
    double seconds = 0;               // wall time (informative: machine and thread dependent)
    long long expansions = 0;         // as RouteResult::expansions (coarse ones included)
    long long searches = 0;           // as RouteResult::searches (corridor searches included)
    long long coarse_expansions = 0;  // the coarse corridor part of `expansions`
    // Parallel accounting, negotiation passes only. Nets are routed in batches whose windows
    // don't overlap; the nets of a batch of 2+ can run on separate threads. These counts don't
    // depend on the thread count: they say how much of the pass *can* run in parallel.
    int batches = 0;
    int batched_nets = 0;             // nets routed in batches (sum of the batch sizes)
    int solo_reroutes = 0;            // nets that failed inside their batch window and were rerouted alone
    long long parallel_expansions = 0;  // expansions inside batches of 2+ nets
    SearchRepeats repeats;              // plan item 23
    // The worker pool (plan item 27). Unlike the counts above these depend on the thread count
    // and on timing: they say how the work *was* shared, and are informative like `seconds`.
    long long pool_tasks = 0;           // nets the pool's workers routed in this phase
    long long pool_stolen = 0;          // of those, taken from another worker's queue
    // Seconds each worker spent routing nets in this phase, worker 0 (the routing thread)
    // first; workers after the last one that did anything are left out. Against `seconds`
    // it is each worker's share of the phase.
    std::vector<double> worker_busy_seconds;
    std::vector<NetTask> nets;          // RouterOptions::profile_nets: negotiation passes only
    // Nets still in conflict when a negotiation pass ended (plan items 12 and 28); -1 for
    // every other phase. The same for any thread count.
    int conflict_nets = -1;
    // Nets routed in one run of the pool because the pass was free
    // (RouterOptions::first_pass_at_once; plan item 12); 0 for every other phase and with the
    // option off. The same for any thread count. In a run stopped inside that pass, the nets
    // that were started (batched_nets counts the same ones there).
    int at_once_nets = 0;
    // Those nets, in the fixed order of the nets (RouterOptions::profile_nets; plan item 28).
    std::vector<NetConflict> conflicts;
    // Plan item 13, the second chance and repair. Units (a pass of a net's second chance, a
    // net's repair attempt) started ahead on replicas while the routing thread was on the unit
    // before them. All 0 when nothing was started ahead (one thread, or short phases). Which
    // units are started and which are used does not depend on timing; how far a cancelled
    // unit got does.
    long long spec_units = 0;              // units handed to the crew
    long long spec_used = 0;               // of those, units whose result the routing thread took
    // The part of `expansions` that came from them: the share of the phase's A* work the
    // routing thread did not do itself.
    long long spec_used_expansions = 0;
    // Spent by the crew on units not taken, as far as they got before the phase closed; not in
    // `expansions`. Informative: it depends on timing.
    long long spec_wasted_expansions = 0;
    // Calls a unit made that its log did not hold, or held and were not made. 0 unless the run
    // was stopped early.
    long long spec_mismatches = 0;
    // Plan item 12 (RouterOptions::profile_corridors): negotiation passes only; active is false
    // when the option is off or in non-negotiation phases.
    CorridorPassProfile corridors;

    // --profile-budget, routing thread only. Passes 2 and 3 draw on the shared pool;
    // for repair, pass is the zero-based round. A unit requests permission to start,
    // without reserving a number of expansions, and can overrun the available balance.
    struct BudgetUnit {
        int net, pass;
        enum State { admitted, denied, unvisited } state;
        long long used_before, spent = 0;
        int inner_denials = 0;  // failed budget checks inside this repair attempt
        bool operator==(const BudgetUnit&) const = default;
    };
    long long budget_limit = -1, budget_used_before = 0, budget_used_after = 0;
    std::vector<BudgetUnit> budget_units;
    // In serial selection order. Engaged (even if empty) only for a profiled endgame.
    std::optional<std::vector<EndgameChoice>> endgame_attempts;
    std::optional<std::vector<CleanupChoice>> cleanup_choices;
    std::vector<ViaReduceAttempt> via_attempts;
    // Plan item 81 (Step MC9): deterministic RND portal and parallel endgame/second_chance telemetry.
    int rnd_regions = 0;
    int rnd_portals_placed = 0;
    int parallel_endgame_waves = 0;
    int parallel_endgame_nets = 0;
    int parallel_endgame_conflicts_deferred = 0;

    // The process peak is cumulative. The arrays are capacities at phase close.
    struct Memory {
        std::optional<std::uint64_t> peak_working_set_bytes;
        std::uint64_t grid_bytes = 0, heuristic_bytes = 0, scratch_bytes = 0, overlay_bytes = 0;
    } memory;
    // Attempts -> number of distinct (net, source pad) pairs in this phase. No value: this phase
    // does not count attempts. An empty map: it counts them, and it made none.
    std::optional<std::map<std::size_t, std::size_t>> connection_attempts;

    // profile_nets: one row per negotiation pool dispatch, in dispatch order. Each
    // slot is one net in the original wave order, independent of worker assignment.
    // The maximum expansions divided by the sum gives the longest net's share.
    // Serial retries after the barrier are separate from that parallel work.
    struct WaveNet {
        int net = -1;  // board index, or -1 if a time limit prevented the start
        long long searches = 0, expansions = 0;  // includes coarse expansions
        long long solo_searches = 0, solo_expansions = 0;
    };
    std::vector<std::vector<WaveNet>> waves;
    std::optional<RelaxRescueTelemetry> relax_rescue;
    SearchEfficiency search_efficiency;
};

// One expensive A* search (RouterOptions::profile_searches).
struct SearchProfile {
    std::string net;
    std::string phase;                // PhaseProfile::name of the phase it ran in
    long long expansions = 0;
    long long window_cells = 0;       // search window, in grid cells per layer
    int path_cells = 0;               // vertices of the path found (0 when none)
    bool found = false;
    bool corridor = false;            // confined to a coarse-grid corridor
};

// Legality tests of track neighbours in the A* loop (RouterOptions::count_cost_first).
// "cell": the two loads of a default-class net. "disk": the static and wire disk loops of a
// wider or higher-clearance class. "exact": an exact segment check (a terminal, or a padded
// class near an obstacle). "edge": a cached exact edge lookup near an obstacle.
// *_skippable counts those of each kind whose neighbour the cost test would have rejected.
struct LegalityCounts {
    long long cell = 0, cell_skippable = 0;
    long long disk = 0, disk_skippable = 0;
    long long exact = 0, exact_skippable = 0;
    long long edge = 0, edge_skippable = 0;
    // A check of the rule itself: neighbours the cost test would have rejected that the loop
    // then accepted. Always 0, or the lower bound is wrong.
    long long skippable_relaxed = 0;
    LegalityCounts& operator+=(const LegalityCounts& o) {
        cell += o.cell; cell_skippable += o.cell_skippable;
        disk += o.disk; disk_skippable += o.disk_skippable;
        exact += o.exact; exact_skippable += o.exact_skippable;
        edge += o.edge; edge_skippable += o.edge_skippable;
        skippable_relaxed += o.skippable_relaxed;
        return *this;
    }
};

// Plan item 33, count 2 (RouterOptions::count_target_failures): for each failed search, cells
// reachable from its target inside the same window under a cost-free reverse BFS (capped at
// 100,001 cells). Enforces static, occupancy, corridor, forbid, own-via and BFS-tree same-path
// via spacing (single-visit-per-node BFS, so path-dependent via spacing is tree-advisory).
// Cumulative buckets (under_1k <= under_10k <= under_100k; under_100k + over_100k ==
// failed_searches). All zero when the option is off. Deterministic.
struct TargetFailureCounts {
    long long failed_searches = 0;
    long long failed_expansions = 0;
    long long under_1k = 0, under_1k_expansions = 0;
    long long under_10k = 0, under_10k_expansions = 0;
    long long under_100k = 0, under_100k_expansions = 0;
    long long over_100k = 0, over_100k_expansions = 0;
    TargetFailureCounts& operator+=(const TargetFailureCounts& o) {
        failed_searches += o.failed_searches;
        failed_expansions += o.failed_expansions;
        under_1k += o.under_1k;
        under_1k_expansions += o.under_1k_expansions;
        under_10k += o.under_10k;
        under_10k_expansions += o.under_10k_expansions;
        under_100k += o.under_100k;
        under_100k_expansions += o.under_100k_expansions;
        over_100k += o.over_100k;
        over_100k_expansions += o.over_100k_expansions;
        return *this;
    }
    bool operator==(const TargetFailureCounts& o) const = default;
};

// Work outside the A* inner loop, over the whole run. Counts are deterministic (except
// edge_cache_misses); seconds are wall time on the routing thread.
// RouterOptions::self_check: what was compared and how often it differed. Every field but
// `runs` is 0 in a correct router.
struct SelfCheck {
    long long runs = 0;             // comparisons made (of any kind)
    long long conflict_counts = 0;  // nets whose kept conflict count was not the fresh count
    long long introduced = 0;       // "did this net introduce a conflict" answered differently
                                    // by the scoped test and by a count of every net
    long long occupancy = 0;        // cells of count_ / count_m_ that a from-scratch stamp of
                                    // every net (by distance, without the tables) disagrees with
    long long site_maps = 0;        // entries of the 2D via maps and their block counts that
                                    // the occupancy maps do not give
    long long net_boxes = 0;        // routed nets with a node outside their kept box, a stamped
                                    // flag that is wrong, or an exact-check index (plan item 40)
                                    // that is not their copper
    // Plan item 10: answers of the three remembered tests of the nets outside the default class
    // (the exact check of a grid edge, the static disk test, the occupancy under a disk) that
    // were compared with the test done afresh, and how many differed.
    long long class_compared = 0;
    long long class_tests = 0;
    // Plan item 40: forward-clean paths or nets whose stamped copper put another net into
    // conflict (forward/reverse disagreement).
    long long forward_reverse = 0;
    long long failures() const {
        return conflict_counts + introduced + occupancy + site_maps + net_boxes + class_tests + forward_reverse;
    }
};

// Tests only. Sets `board` up as route_board does, routes nothing, and stamps one path twice on
// the board's first routable net: once as the search gives a path (each step to a neighbour) and
// once with its straight runs given by their ends only, which no path of the search has. Both
// must leave the same occupancy maps, and the maps must be empty again once unstamped.
// `runs` is 0 when the board has no routable net or its grid is under 24 cells a side.
SelfCheck self_check_long_steps(const Board& board, const RouterOptions& opt);

struct ReplicaMemory {
    bool prepared = false;
    long long prepare_ns = 0, sync_ns = 0, sync_calls = 0;  // completed prepare and synchronizations
    long long peak_page_bytes = 0;
    std::vector<std::pair<std::string, long long>> peak_by_array;
};

struct CrewProfile {
    bool pages_tracked = false;
    int preparing_at_final_wait = 0;
    long long final_wait_ns = 0, phase_drain_ns = 0;
    long long cancelled_queued = 0, cancelled_active = 0, discarded_done = 0, cancel_to_done_ns = 0;
    std::vector<ReplicaMemory> replicas;
    std::optional<std::size_t> process_peak_private_bytes;
};

struct WorkProfile {
    long long stamps = 0;             // net stamp / unstamp operations on the shared maps
    double stamp_seconds = 0;
    long long conflict_checks = 0;    // conflict-counting calls (a net, or every net)
    double conflict_seconds = 0;
    long long exact_edge_checks = 0;  // exact segment-against-obstacle checks (spatial index queries)
    long long edge_cache_lookups = 0; // cached exact edge checks near obstacles (hits and misses)
    // Lookups that missed and ran their own exact query. Not deterministic: the cache is shared
    // between threads, and two may both miss one edge (never more than once per thread).
    long long edge_cache_misses = 0;
    // Plan item 10, the nets outside the default class. Their exact edge checks are counted in
    // exact_edge_checks as before; class_edge_misses is how many of them ran a query (the rest
    // were remembered). class_disk_lookups is their disk tests of the static obstacles and
    // class_disk_misses how many walked the disk. The two miss counts are not deterministic, as
    // edge_cache_misses is not.
    long long class_edge_misses = 0;
    long long class_disk_lookups = 0;
    long long class_disk_misses = 0;
    // Their occupancy tests under a padded disk, and how many walked the disk: an answer is
    // remembered per thread until a net is stamped or unstamped. Both are deterministic.
    long long class_occupancy_lookups = 0;
    long long class_occupancy_misses = 0;
    // Moves of those nets inside the board-wide near-obstacle zone that needed no exact check:
    // class_zone_skips because the cell is beyond the net's own class's reach of any obstacle
    // (the disk test decides there, with the same answer), class_free_skips because the net's
    // padded disks were entirely free at both ends of the edge. Deterministic. They are not in
    // exact_edge_checks.
    long long class_zone_skips = 0;
    long long class_free_skips = 0;
    long long via_checks = 0;         // via site legality checks (memo misses)
    // Plan item 13: replicas of the router made for units started ahead, and the seconds spent
    // building them (summed over the replicas, which are built side by side).
    int spec_replicas = 0;
    double spec_replica_seconds = 0;
    // RouterOptions::count_cost_first: the legality tests the A* loop ran on a track
    // neighbour, by kind, and how many of each a cost test placed first would have skipped
    // (the neighbour was already reached at no greater cost than this move can give it, even
    // with no congestion on it). All zero when the option is off. Deterministic.
    // Plan item 207, with a search contract: the cells that the searches and their lower bounds
    // expanded. The other expansion counts then hold charges, which follow from the costs.
    long long contract_nodes = 0;
    PotentialCounts potential;
    LegalityCounts legality;
    TargetFailureCounts target_failures;  // RouterOptions::count_target_failures (plan item 33, count 2)
    SelfCheck self_check;  // The CLI reports this data only with --self-check.
    // The table of search identities (SearchRepeats): its size in entries, and how many
    // inserts and drops (oldest entry of a full set) each of its two keys made.
    long long search_table_capacity = 0;
    long long search_table_inserts = 0;
    long long search_table_drops = 0, search_table_content_drops = 0;
    // Plan items 11 and 31: coarse global router graph size, expansions and wall time.
    long long global_nodes = 0;
    long long global_expansions = 0;
    double global_seconds = 0.0;
    std::optional<CrewProfile> crew_profile;
};

// What RouterOptions::large_pages obtained, per array of the grid (plan item 34). Arrays kept
// per thread ("nodes", "sites") have one block for each thread that routed.
struct PageArrayReport {
    std::string name;
    long long blocks = 0;        // blocks held at the end of the run
    long long bytes = 0;         // their size
    long long large_blocks = 0;  // blocks the system mapped for large pages
    // Bytes of the array in large pages. Windows: exact (a block is in large pages whole or
    // not at all). Linux: what the kernel reports at the end of the run (AnonHugePages); a
    // mapped block can have none.
    long long large_bytes = 0;
    long long refused = 0;       // requests the system refused (the array then fell back)
};
struct LargePagesReport {
    bool requested = false;
    long long page_bytes = 0;    // the system's large page size; 0 = it has none
    // "off"; "ok"; or why no request could succeed: "privilege not held" (Windows),
    // "thp never" (Linux), "unsupported".
    std::string status = "off";
    long long bytes = 0, large_bytes = 0;  // sums over arrays
    std::vector<PageArrayReport> arrays;   // by name; empty when not requested
    std::optional<PageSetupError> setup_error;
    std::optional<PageAllocEvent> first_refusal;  // first by completion, even if requests overlap
    std::vector<PageAllocEvent> events;           // in request order
};

// A pad that is on a net and off the board (plan item 36): not routed and not counted.
struct OffBoardPad {
    int pad = -1;                 // index into Board::pads
    int net = -1;                 // index into Board::nets
    PadPlace place = PadPlace::Outside;
};

// Final-copper clean-up audit metrics (plan item 16 / #144): counted on the surviving
// routed copper after smoothing and verification. Report-only; gates nothing.
struct CopperAudit {
    int vias = 0;
    int segments = 0;
    double track_mm = 0.0;
    int right_angle_corners = 0;      // degree-2 same-net same-layer joints with a 90 deg turn
    int acute_corners = 0;            // same-net same-layer joints leaving an acute (<85 deg) angle (e.g. 135 deg turn)
    int stubs = 0;                    // degree-1 track ends touching no pad, via or other copper of their net
    int vias_in_smd_pads = 0;         // routed vias whose hole centre lies inside a single-layer pad of their net
    int width_changes_neckdown = 0;   // same-net width-change joints within neckdown_um of a same-net pad
    int width_changes_other = 0;      // same-net width-change joints outside any pad's neck-down zone
    double close_run_mm = 0.0;        // mm of parallel track hugging another net's track while room exists opposite
};

// Per-worker A* scratch summary (plan item 75, Step MC3 / MC3b). Report-only.
struct ScratchTilesReport {
    std::string scratch_mode = "flat";   // "flat" when flat scratch fits all workers, else "paged"
    int contexts_ready = 0;              // worker contexts initialized during the run
    long long tiles_3d_total = 0;        // total 32x32 tiles across all layers (per worker)
    long long tiles_2d_total = 0;        // total 32x32 tiles on one layer (per worker)
    long long node_tiles_peak_sum = 0;   // sum of per-worker peak active NodeRec tiles
    long long node_tiles_peak_max = 0;   // max single-worker peak active NodeRec tiles
    long long site_tiles_peak_sum = 0;   // sum of per-worker peak active SiteRec tiles
    long long occ_tiles_peak_sum = 0;    // sum of per-worker peak active OccMemo tiles
    long long slab_bytes_total = 0;      // retained slab bytes across all contexts at end of run
    long long dir_bytes_total = 0;       // pointer directory bytes across all contexts
    long long recycles = 0;              // total between-net tile directory recycles
    long long slab_frees = 0;            // overflow slabs returned to the OS during recycles
    long long warm_reuses = 0;           // warm tiles reused without zero-fill after recycle
};

// One attempt of a deterministic parallel portfolio run (RouterOptions::portfolio > 1; plan item 78).
struct PortfolioAttemptReport {
    int index = 0;
    std::string label;
    int routed = 0;
    int connections = 0;
    int violations = 0;
    int vias = 0;
    double track_mm = 0.0;
    long long expansions = 0;
    double seconds = 0.0;
    bool stopped_early = false;
};

// Summary of a deterministic parallel portfolio run (plan item 78). size == 0 when portfolio <= 1.
struct PortfolioReport {
    int size = 0;
    int winner_index = 0;
    std::string winner_label;
    std::vector<PortfolioAttemptReport> attempts;
};

// Strict deterministic total order for portfolio attempts: returns true iff `a` strictly beats `b`.
// Ranking: fewer verifier violations (0 beats >0) -> more connections routed -> fewer vias ->
// shorter total track length (quantized to 1 um / 1e-3 mm) -> lower attempt index.
bool portfolio_better(const PortfolioAttemptReport& a, const PortfolioAttemptReport& b);

// Plan item 131: one candidate lane-order attempt and summary report.
struct BusLaneOrderAttemptReport {
    int index = 0;
    std::string label;
    int routed = 0;
    int connections = 0;
    int violations = 0;
    int vias = 0;
    double track_mm = 0.0;
    long long expansions = 0;
    bool budget_stopped = false;
};

struct BusLaneOrderReport {
    bool enabled = false;
    int clusters = 0;
    int winner_index = 0;
    std::string winner_label;
    long long budget_per_order = 0;
    std::vector<BusLaneOrderAttemptReport> attempts;
};

// Strict deterministic total order for bus lane-order candidates.
bool bus_lane_order_better(const BusLaneOrderAttemptReport& a, const BusLaneOrderAttemptReport& b);

struct ConflictRepairStats {
    int probes = 0;
    int zones = 0;
    int candidates = 0;
    int cores = 0;
    int rejected = 0;
    int commits = 0;
    int gained = 0;
    long long decisions = 0;
    long long expansions = 0;
    bool operator==(const ConflictRepairStats&) const = default;
};

// Plan item 228: one open connection evaluated by --core-grow.
struct CoreGrowEntry {
    int net_id = -1;
    std::string net;
    std::string pad;                      // "REF-PIN" of the open pad
    bool initial_core = false;            // true when the initial bounded window proved a minimal UNSAT core
    std::string outcome;                  // "sat", "limit", or "bare_board_no_path"
    double initial_window_um = 0.0;       // initial bounded window span in um
    double final_window_um = 0.0;         // final window span reached in um
    double sat_window_um = 0.0;           // smallest satisfiable window span in um (0 when not sat)
    int doublings = 0;                    // number of window doublings from initial window
    WindowBoxUm window;                   // stopping window bounds in um
    std::vector<std::string> initial_core_nets;  // minimal UNSAT core nets at the initial window
    std::vector<std::string> moved_nets;         // nets that must move in the SAT assignment
    bool committed = false;               // true only after verify_routes and copper connectivity pass
    int connections_gained = 0;
    std::string reject_reason;            // non-empty if certification rolled back a SAT solution
    long long solver_conflicts = 0;       // CDCL solver conflicts across all windows for this entry
    long long solver_decisions = 0;       // CDCL solver decisions across all windows for this entry
    long long expansions = 0;             // A* expansions across all windows for this entry
    bool operator==(const CoreGrowEntry&) const = default;
};

struct CoreGrowStats {
    int open_checked = 0;
    int initial_cores = 0;
    int sat = 0;
    int limit = 0;
    int bare_board_no_path = 0;
    int commits = 0;
    int rollbacks = 0;
    int gained = 0;
    long long solver_conflicts = 0;
    long long solver_decisions = 0;
    long long expansions = 0;
    std::vector<CoreGrowEntry> entries;
    bool operator==(const CoreGrowStats&) const = default;
};

struct LocalBlockerPadRecord {
    std::string net;
    std::string pad;
    std::string status;
    std::vector<std::string> blockers;
    long long expansions = 0;
    bool operator==(const LocalBlockerPadRecord&) const = default;
};

struct LocalBlockerRepairStats {
    int attempts = 0;
    int verified_recoveries = 0;
    int rollbacks = 0;
    long long expansions = 0;
    std::vector<LocalBlockerPadRecord> pads;
    bool operator==(const LocalBlockerRepairStats&) const = default;
};

struct RouteStageHash {
    std::string stage;
    int pass = 0;
    unsigned long long copper = 0;
    unsigned long long airlines = 0;
};

// One row per skipped net with a pour. Both pour counts exclude solid copper.
struct PourConnections {
    std::string net;
    int copper = 0;
    int estimated = 0;
    int verified = 0;
    bool refill_checked = false;
};

std::string pour_connections_json(const std::vector<PourConnections>& rows);

struct ClearPathRecoveryStats {
    int nets_checked = 0;
    int attempts = 0;
    int direct_hits = 0;
    int search_hits = 0;
    int vias_added = 0;
    int connections_gained = 0;
    int gate_accepted = 0;
    int gate_rejected = 0;
    long long expansions = 0;
    bool operator==(const ClearPathRecoveryStats&) const = default;
};

struct GndConegotiateStats {
    int nets_checked = 0;
    int gnd_segments_tested = 0;
    int signal_routes_found = 0;
    int gnd_reroutes_found = 0;
    int vias_added = 0;
    int connections_gained = 0;
    int gate_accepted = 0;
    int gate_rejected = 0;
    long long expansions = 0;
    bool operator==(const GndConegotiateStats&) const = default;
};

struct RouteResult {
    std::vector<PourConnections> pour_connections;
    void set_net_counts(int net, int total, int routed, int existing);
    std::vector<RouteStageHash> stage_hashes;
    std::vector<NetRoute> nets;   // parallel to Board::nets
    double grid_um = 0;
    int grid_nx = 0, grid_ny = 0;
    int iterations = 0;
    int nets_to_route = 0;        // nets with 2+ pads
    int nets_complete = 0;
    // Connections between pads on the board. A connection to a pad off the board (plan item
    // 36) is not attempted and not counted here: connections_off_board says how many were
    // left out, and off_board_pads names the pads (of every net, selected or not).
    int connections = 0;
    int connections_routed = 0;
    int connections_off_board = 0;
    std::vector<OffBoardPad> off_board_pads;
    int nets_dropped_by_verifier = 0;
    int nets_skipped = 0;
    // Incremental routing: connections existing copper already made (part of
    // connections_routed), and nets left alone by only_nets / only_parts.
    int connections_existing = 0;
    int nets_not_selected = 0;
    // Existing copper the router removed (reroute_nets, drop_dangling). Per Board::fixed_wires
    // and Board::fixed_vias element: 1 = removed (write_ses leaves it out); empty = none removed.
    // A wire removed only in part is replaced by the pieces of its path that remain, each
    // given with the index of the wire it came from.
    std::vector<uint8_t> fixed_wire_removed, fixed_via_removed;
    std::vector<std::pair<int, FixedWire>> fixed_wire_kept_parts;
    std::vector<RemovedCopper> removed_copper;
    // Existing copper that breaks a clearance rule (against pads, other nets' copper, the
    // edge or keepouts). It is kept, and reported here.
    std::vector<Violation> existing_violations;
    // Claimable solder-mask apertures (Keepout::claimable) that more than one net reached before
    // the verifier's rollback: (index in Board::keepouts, the net kept). route_board() routes
    // once more with each given to that net, and keeps the pass that routes more connections.
    std::vector<std::pair<int, int>> contested_mask_apertures;
    // Work done, in A* node expansions and searches, over the whole run (every phase, every
    // thread, the coarse corridor searches included). Unlike `seconds`, these are the same on any machine and for any thread
    // count, so they are what the regression gate measures speed by.
    long long expansions = 0;
    long long searches = 0;
    // The time limit, a cancel or RouterOptions::max_expansions cut some work short. Its work
    // counts are not comparable with a whole run's. Unless max_expansions was what stopped it,
    // such a run also depends on timing, and is not reproducible.
    bool stopped_early = false;
    // Plan item 360: name of the phase that reached --time-limit-s (empty when the wall-clock
    // time limit was not reached).
    std::string time_limit_phase;
    // How many workers the run's pool had: the threads asked for, capped by the batch size
    // (not with first_pass_at_once, whose pass is not held to its batches), by
    // the number of nets to route and by RouterOptions::max_scratch_mb (plan item 12: on a
    // large grid that budget, not the thread count, is what limits them). No route depends on it.
    int workers = 0;
    double seconds = 0;
    std::vector<PhaseProfile> phases;        // in run order; sums equal the totals above
    std::vector<SearchProfile> top_searches; // most expansions first (RouterOptions::profile_searches)
    WorkProfile work;
    LargePagesReport large_pages;
    ScratchTilesReport scratch_tiles;
    gpu::Report gpu;                        // plan item 210: the device and the variant that ran
    CopperAudit audit;
    PortfolioReport portfolio;
    PowerPlanePlanReport power_planes;
    PadViaArrayReport pad_vias;
    CurrentSizingReport current_sizing;
    // Plan item 87 (Step C12): negotiation pruning and pass-rollback telemetry counters.
    int pruned_unroutable_nets = 0;
    int pass_rollbacks = 0;
    ConflictRepairStats conflict_repair;
    LocalBlockerRepairStats local_blocker_repair;
    CoreGrowStats core_grow;
    ClearPathRecoveryStats clear_path_recovery;
    GndConegotiateStats gnd_conegotiate;
    EscapeLaneReport escape_lanes;
    BgaMacroReport gpu_escape_macros;
    std::vector<std::string> notes;
    // Plan item 66 (PR 2): deterministic counts of surviving routed partial-span, micro, and via-in-pad vias.
    int partial_vias_placed = 0;
    int microvias_placed = 0;
    int via_in_pad_placed = 0;
    // Plan item 70 (PR 2): deterministic telemetry for bus corridors and User.* guide polylines.
    int bus_clusters_planned = 0;
    int bus_nets_guided = 0;
    int guide_polylines_applied = 0;
    int bus_stub_layer_swaps = 0;
    // Plan item 67 (PR 2): disclosed fab-tier recovery ladder and Kelvin star-point audit telemetry.
    bool used_fab_floor_escalation = false;
    std::vector<std::string> escalated_nets;
    std::string escalation_report_json;
    int kelvin_violations = 0;
    WidenKeptReport widen_kept;
    // Plan item 194: physical Kelvin sense-tap and quiet-zone violation counts.
    int sense_tap_violations = 0;
    int quiet_zone_violations = 0;
    // Plan item 139: optional transactional post-route tidy JSON report (empty when --route-tidy is off).
    std::string route_tidy_report_json;
    // Plan item 242: optional rule-aware taut-path corridor shortening JSON report.
    std::string taut_corridor_report_json;
    // Plan item 243: optional checked arc-fillet JSON report.
    std::string arc_fillets_report_json;
    // Plan item 115: wide power-net fallback retry telemetry.
    struct PowerWidthFallbackEntry {
        std::string net_name;
        double wide_width_um = 0.0;
        double fallback_width_um = 0.0;
        int connections_before = 0;
        int connections_after = 0;
        int total_connections = 0;
        bool kept_narrow = false;
        std::string reason;
    };
    struct PowerWidthFallbackReport {
        bool enabled = false;
        int nets_tried = 0;
        int nets_left_narrow = 0;
        int connections_recovered = 0;
        std::vector<PowerWidthFallbackEntry> entries;
        std::vector<std::string> narrow_nets;
    };
    PowerWidthFallbackReport power_width_fallback;
    // Plan item 193: count of gate-loop drive/gate nets guided in bounded return corridors.
    int gate_loops_guided = 0;
    // Plan item 131: opt-in per-bus lane-order alternatives report and pass-budget flag.
    BusLaneOrderReport bus_lane_orders;
    bool pass_budget_stopped = false;
    GpuMisNegotiateStats gpu_mis;
};

// One edge of the pad-centre minimum spanning tree. Indices refer to Net::pads.
struct ConnectionDetour {
    int from = 0, to = 0;
    double airline_mm = 0;
    std::optional<double> routed_mm, ratio;
    std::optional<int> vias;
    bool flagged = false;
};

std::vector<ConnectionDetour> connection_detours(const Board& board, const RouteResult& result,
                                               int net, const RouterOptions& opt);

// Route `board` with `opt`. `opt.initial_session` must be empty here (apply it to `board`
// via apply_initial_session() or use route_board_with_session() so the augmented Board is
// preserved for write_ses() and verify_routes()); throws std::invalid_argument otherwise.
RouteResult route_board(const Board& board, const RouterOptions& opt);

// Load `opt.initial_session` (when non-empty) into `board` via apply_initial_session(),
// mutating `board` in place so callers retain all resumed copper and padstacks for write_ses()
// and verify_routes(), then route `board`. Any import warnings are appended to `board.warnings`
// and `RouteResult::notes`, forwarded to `opt.log` when set, and optionally returned via `stats_out`.
RouteResult route_board_with_session(Board& board, const RouterOptions& opt,
                                     InitialSessionStats* stats_out = nullptr);

// Exact clearance check of routed copper against pads, keepouts, the board edge
// and other nets' routed copper. Pre-existing pad-to-pad issues are not reported.
std::vector<Violation> verify_routes(const Board& board, const RouteResult& result, const RouterOptions& opt);

FabRuleCheck check_fab_rules(const Board& board, const RouteResult& result, const RouterOptions& opt);

namespace detail {

inline std::chrono::steady_clock::time_point router_clock_now(const RouterOptions& opt) {
    return opt.profile_clock ? opt.profile_clock() : std::chrono::steady_clock::now();
}

inline std::optional<std::chrono::steady_clock::time_point> router_deadline(const RouterOptions& opt) {
    if (!(opt.time_limit_s > 0.0)) return std::nullopt;
    const auto start = opt.time_limit_start ? *opt.time_limit_start : router_clock_now(opt);
    const double clamped_s = opt.time_limit_s > 1e9 ? 1e9 : opt.time_limit_s;
    const auto budget = std::chrono::duration_cast<std::chrono::steady_clock::duration>(
        std::chrono::duration<double>(clamped_s));
    return start + budget;
}

inline double router_time_remaining_s(const RouterOptions& opt) {
    const auto dl = router_deadline(opt);
    if (!dl) return 0.0;
    return std::chrono::duration<double>(*dl - router_clock_now(opt)).count();
}

inline bool router_time_expired(const RouterOptions& opt) {
    const auto dl = router_deadline(opt);
    return dl.has_value() && router_clock_now(opt) > *dl;
}

}  // namespace detail

}  // namespace kr
