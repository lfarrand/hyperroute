// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
//
// Internal to the router: the GridRouter class and the types it shares. The class is defined
// once, here; its member functions are split by stage over the router_*.cpp files:
//
//   router.cpp            run() and its phases, the profile, export, --explain-unrouted
//   router_grid.cpp       grid choice, static stamping, via classes, terminals
//   router_search.cpp     A*, corridors, routing a net connection by connection
//   router_negotiate.cpp  stamping, conflicts, the batched negotiation passes
//   router_endgame.cpp    settling conflicts after negotiation, the second chance
//   router_repair.cpp     rip-up repair and its undo log
//   router_speculate.cpp  the second chance and repair tried ahead on copies (plan item 13)
//   router_escape.cpp     the escape planner
//   router_cleanup.cpp    clean-up
//   router_incremental.cpp  existing copper joined into the tree (incremental routing)
//   router_wave.cpp       a wave recorded, and its searches run again (plan item 209)
//
// Small helpers stay defined in the class, so every file can inline them. The hot A* helpers
// (edge_blocker, exact_ok, via_check, ...) live in router_search.cpp with search_window.
//
// Threading rules. One routing thread runs everything except run_batch's workers.
// - A worker writes only its own Ctx (ctx_[t]) and the NetState of the net it routes. Ctx 0
//   belongs to the routing thread whenever no batch runs.
// - Everything else is shared and frozen while a batch runs: the grid and static maps
//   (static_cell_, no_via_, cfree_, dir_step_, via_classes_, track_stamp_classes_,
//   via_stamp_classes_), the occupancy and history maps (count_, count_m_, site_occ_,
//   site_m_nz_, blk_nz_, blk_nz_m_, stamp_mark_, hist_), plans_, the
//   batch's seeds (batch_seeds_, filled by route_pass) and the search settings (pres_, hard_,
//   penalised_, want_clean_). The routing thread changes them only between batches (stamp_net,
//   route_pass, negotiate, the endgame, repair, clean-up).
// - A search reads the NetState of one net other than its own: a soft keep-away partner's
//   (soft_keep_away_penalty). So the two never route in one batch or in one wide-batch wave
//   (form_batch, soft_keep_away_groups).
// - Exceptions, all thread-safe: edge_val_ (atomics filled lazily; every thread computes the
//   same value), stopped_early_, cancelled_ and last_cancel_poll_ (atomics). The profile
//   counters (stamps_, conflict_calls_, ...) and phase_open_ are touched on the routing thread
//   only; workers count into their Ctx.
// - Output must not depend on which thread routed which net: batch membership and clipping
//   depend only on the batch, never on the thread count (see run_batch).
// - The workers are one pool for the whole run (scheduler.hpp, plan item 27): worker t uses
//   ctx_[t], and a Ctx other than ctx_[0] gets its full-grid arrays the first time its worker
//   routes a net (worker_ctx), on that worker's own thread.
// - Plan item 13 (router_speculate.cpp): in the second chance and in repair, units that follow
//   the one the routing thread is on are tried ahead, each on a replica: a second GridRouter
//   with every map of its own, brought to this one's state while no unit runs. A replica reads
//   this router only while it is being synchronised (nothing here changes then) and through
//   the cancel flag (atomic). What a replica found is used only by the routing thread, in
//   order, and only while this router's state is still the one the replica started from.
#pragma once
#ifdef KR_NATIVE_GPU
#include "engine.hpp"
#endif
#include "search_contract.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <memory>
#include <thread>
#include <tuple>
#include <cmath>
#include <cstdint>
#include <deque>
#include <exception>
#include <functional>
#include <limits>
#include <map>
#include <numeric>
#include <queue>
#include <set>
#include <shared_mutex>
#include <sstream>
#include <unordered_map>

#include "kr/router.hpp"
#include "kr/rnd_tree.hpp"
#include "kr/wave_replay.hpp"
#include "obstacles.hpp"
#include "existing.hpp"
#include "astar_heap.hpp"
#include "global_router.hpp"
#include "heuristic.hpp"
#include "convergence.hpp"
#include "reverse_bar.hpp"
#include "search_memo.hpp"
#include "page_alloc.hpp"
#include "paged_grid.hpp"
#include "exact_copper_simd.hpp"
#include "scheduler.hpp"
#include "corridor_profile.hpp"
#include "parallel_astar.hpp"

namespace kr::grid_router {
#ifdef KR_PERSISTENT_RT
struct LiveRayTiles;
#endif

// Item 293. The limit applies to one order across all active buses.
long long bus_lane_order_budget(const RouteResult& base, long long width, long long layers);

// Use the verifier's options, which already include the safety margin.
bool retry_detour(const Board& board, RouteResult& result, int net, const RouterOptions& opt);

// Exercise different bucket layouts without changing net IDs, costs or input order.
#ifdef KR_TEST_HASH_SALT
template <typename Key>
struct RouteHash {
    std::size_t operator()(const Key& key) const noexcept {
        auto h = static_cast<std::uint64_t>(std::hash<Key>{}(key));
        h ^= KR_TEST_HASH_SALT * 0x9e3779b97f4a7c15ULL;
        h = (h ^ (h >> 30)) * 0xbf58476d1ce4e5b9ULL;
        return static_cast<std::size_t>(h ^ (h >> 27));
    }
};
#else
template <typename Key>
using RouteHash = std::hash<Key>;
#endif

template <typename Key, typename Value>
using RouteMap = std::unordered_map<Key, Value, RouteHash<Key>>;

using detail::SpatialIndex;
using detail::StaticItem;

// Euclidean length. std::hypot isn't required to be correctly rounded, so it can differ in
// the last bit between C libraries; sqrt is exact-rounded everywhere, which keeps routing
// identical across platforms.
inline double len2(double dx, double dy) { return std::sqrt(dx * dx + dy * dy); }

constexpr int32_t kFree = -1;
constexpr int32_t kBlocked = -2;
constexpr double kSqrt2 = 1.41421356237309504880;
constexpr int kDx[8] = {1, 1, 0, -1, -1, -1, 0, 1};
constexpr int kDy[8] = {0, 1, 1, 1, 0, -1, -1, -1};
constexpr uint8_t kDirVia = 8;
constexpr uint8_t kDirNone = 9;

struct Offset {
    int dx, dy;
    bool operator==(const Offset& o) const { return dx == o.dx && dy == o.dy; }
};

// One horizontal span of a grid disk: cells (dx0..dx1, dy) relative to the origin cell.
struct RowSpan {
    int32_t dy = 0, dx0 = 0, dx1 = 0;
    bool operator==(const RowSpan&) const = default;
};

// Bounded O(min(r, ny)) representation of a Euclidean clearance disk as horizontal row spans.
struct DiskSpans {
    int reach = 0;               // max(|dx|, |dy|) over covered cells
    bool single = true;          // true iff the disk covers only the origin cell {(0, 0)}
    std::vector<RowSpan> spans;  // sorted by dy, each dx0 <= dx1
    bool operator==(const DiskSpans&) const = default;
};

// Via legality shape shared by every net with the same via disk, plus a cache of the
// grid positions where that disk touches no static obstacle of any net at all (so the
// static part of the via check passes for every net without looking at the disk).
struct ViaClass {
    int disk_id = -1;              // index into GridRouter::clearance_disks_
    int r = 0;                     // max |dx|, |dy|
    enum class Site : uint8_t { CheckStatic, Free, MaskBlocked, ExactStatic };
    std::vector<Site> sites;       // per (x,y), shared by nets with the same via class
    double diameter = 0;
    double drill = 0;
    double clearance = 0;          // net routed clearance p.c (static clearance is clearance + sx_)
    double exact_reach = 0;        // spatial query radius for exact static via check
    // Only sites with a single possible owner need a net number.
    std::unordered_map<std::size_t, int> mask_owners;
    // Exact static via blocker (kFree, owning net, or kBlocked) precomputed for ExactStatic sites
    // (cells inside pockets of statically boxed-in SMD pads).
    std::unordered_map<std::size_t, int32_t> exact_owners;
    bool mask_permits(std::size_t cell, int net) const {
        if (sites[cell] == Site::MaskBlocked) return false;
        if (mask_owners.empty()) return true;
        auto it = mask_owners.find(cell);
        return it == mask_owners.end() || it->second == net;
    }
    bool exact_permits(std::size_t cell, int net) const {
        auto it = exact_owners.find(cell);
        return it != exact_owners.end() && (it->second == kFree || it->second == net);
    }
};

// One horizontal row of a capsule or disk stamp:
// - [m0, m1] is the outer (exact U margin) interval (always non-empty: m0 <= m1)
// - [e0, e1] is the exact interval (empty when e0 > e1; otherwise m0 <= e0 <= e1 <= m1)
// Margin-only cells on this row are [m0, e0 - 1] and [e1 + 1, m1] when e0 <= e1, else [m0, m1].
struct StampRow {
    int32_t dy = 0;
    int32_t m0 = 0, m1 = -1;
    int32_t e0 = 1, e1 = 0;
    bool operator==(const StampRow&) const = default;
};

// Precomputed bounded O(min(r, ny)) track stamp rows for the four canonical unit steps:
// (0, 0), (+1, 0), (0, +1), (+1, +1). The other five steps of {-1, 0, 1}^2 follow by reflection.
struct TrackStampClass {
    static constexpr int kZero = 0, kHoriz = 1, kVert = 2, kDiag = 3;
    int reach = 0;
    std::array<std::vector<StampRow>, 4> rows;
    bool operator==(const TrackStampClass&) const = default;
};

// Precomputed bounded O(min(r, ny)) via stamp rows (stamped on every layer).
struct ViaStampClass {
    int reach = 0;
    std::vector<StampRow> rows;
    bool operator==(const ViaStampClass&) const = default;
};

// Summary of clearance disk and stamp table storage on a GridRouter (tests and diagnostics).
struct ClearanceStorageStats {
    std::size_t disk_classes = 0;
    std::size_t disk_spans = 0;
    std::size_t disk_bytes = 0;
    std::size_t track_stamp_classes = 0;
    std::size_t track_stamp_rows = 0;
    std::size_t track_stamp_bytes = 0;
    std::size_t via_stamp_classes = 0;
    std::size_t via_stamp_rows = 0;
    std::size_t via_stamp_bytes = 0;
};

// Horizontal row spans of grid cells whose centres lie within `r` (um) of the origin cell.
DiskSpans make_disk_spans(double r, double g, int nx, int ny);

// Horizontal row spans of grid cells strictly too close (um) for own-via spacing.
DiskSpans make_via_spacing_spans(double spacing, double g, int nx, int ny);

// Bounded row-span builders for track and via stamp classes.
TrackStampClass make_track_stamp_class(double rs, double mc, double tx, int nx, int ny);
ViaStampClass make_via_stamp_class(double vr, double mc, double vx, int nx, int ny);

// Grid cells whose centres lie within `r` (um) of the origin cell centre.
std::vector<Offset> disk_offsets(double r, double g, int nx, int ny);

// Plan item 66 (PR 2): precomputed per-net legal partial/full via padstack descriptor.
struct PartialViaInfo {
    int padstack = -1;
    ViaKind kind = ViaKind::Through;
    LayerSpan raw_span;
    LayerSpan eff_span;
    LayerSpan backdrill_span;  // removed layers when backdrilled ({-1, -1} if none)
    double diameter = 0.0;
    double drill = 0.0;
    bool plugged_or_capped = false;
    double stamp_r = 0.0;
    double via_spacing = 0.0;
    double exact_reach = 0.0;
    int via_disk = 0;         // index into GridRouter::clearance_disks_
    int stamp_class = -1;     // index into GridRouter::via_stamp_classes_
    bool padded = false;
    float cost_mult = 1.0f;
};

// Plan item 66 (PR 2): atomic via transition for a layer pair (either a single via padstack
// or a complete legal concentric micro-via stack ordered monotonically from lower to higher layer).
struct PartialTransition {
    std::vector<int> hops;     // indices into NetPlan::partial_vias (1 = single via, >= 2 = micro-via stack)
    LayerSpan union_raw_span;
    LayerSpan union_eff_span;
    float cost_mult = 1.0f;    // sum of hop cost_mults
    double max_diameter = 0.0;
    double max_drill = 0.0;
};

struct NetPlan {
    bool routable = false;
    double w = 0, c = 0;
    double stamp_r = 0;       // occupancy stamp radius for this net's tracks
    double via_stamp_r = 0;   // occupancy stamp radius for this net's vias
    bool via_padded = false;  // via_disk is padded by 2m (so its margin stamp is too)
    bool exact_edges = false; // default-class net: static clearance checked exactly per edge
    // Plan item 10: indices into GridRouter::exact_classes_ and disk_classes_ (-1 = none), for
    // the net's own width and for its neck-down width.
    int exact_class = -1, neck_exact_class = -1;
    int disk_class = -1, neck_disk_class = -1;
    // How far from an obstacle's rasterised edge this net's own exact checks are needed: its
    // largest excess over the default class plus 2m (GridRouter::near_gap_). Infinite until
    // the classes are made, so that the board-wide zone alone decides.
    double near_thr = std::numeric_limits<double>::infinity();
    int track_disk = 0;       // index into GridRouter::clearance_disks_
    int via_disk = -1;        // index into GridRouter::clearance_disks_ (-1 when via < 0)
    int via_spacing_disk = -1;  // index into GridRouter::clearance_disks_ (-1 when none)
    int via = -1;             // via padstack index, -1 = no vias
    double via_dia = 0;       // via land diameter (um), 0 when via < 0
    double via_drill = 0;     // via drill diameter (um), 0 when via < 0 or unknown
    double via_spacing = 0;   // upper bound on the required center distance between this net's own vias
    int via_class = -1;       // index into GridRouter::via_classes_
    int track_stamp_class = -1;  // index into GridRouter::track_stamp_classes_
    int neck_stamp_class = -1;   // index into GridRouter::track_stamp_classes_
    int via_stamp_class = -1;    // index into GridRouter::via_stamp_classes_
    // Neck-down: pads a wide net can only reach at the narrowest class width get a zone
    // around them where the net is routed at that width (keeping its own clearance).
    bool has_neck = false;
    std::vector<uint8_t> neck_pad;   // per net pad
    double stamp_r_neck = 0;
    bool neck_exact_edges = false;
    int neck_disk = 0;        // index into GridRouter::clearance_disks_
    std::vector<std::vector<int>> terms;  // per net pad: terminal node indices
    // Per net pad: label of obstructing static keepout/graphic when terms[k] is empty; empty
    // when every pad has legal terminals or none was blocked by a named keepout.
    std::vector<std::string> term_blocker;
    double hpwl = 0;
    // Plane fan-out: a skipped net with a copper pour only gets a short stub and a via into
    // the pour from each pad that isn't on a pour layer (fanout_pad), not a routed tree.
    bool fanout = false;
    bool planned_plane = false;       // served by a planned power plane (--auto-planes / --plane)
    std::vector<uint8_t> fanout_pad;  // per net pad
    std::vector<uint8_t> fanout_outside;  // per net pad: 1 = pad sits outside its net's planned zone(s)
    int fanout_count = 0;
    // Incremental: per net pad, existing copper already joins it to the pour (no new fan-out).
    std::vector<uint8_t> fanout_existing;
    // Incremental routing: per net pad, the group of existing copper it is in (-1 = none) and
    // the group's first pad (the pad itself when none). That pad's terms hold the whole
    // group's terminals: its pads' and the grid cells on its copper. A group's pads join the
    // tree together. Empty when incremental routing is off.
    std::vector<int> group, rep;
    int existing = 0;          // connections existing copper makes: pads less their groups
    bool not_selected = false; // only_nets / only_parts leave the net alone
    // Plan item 36: per net pad, 1 = the pad is off the board (Board::pad_place) and is neither
    // routed nor counted; empty when every pad is on the board. Such a pad never has a
    // terminal, a fan-out stub or a group of existing copper.
    std::vector<uint8_t> off_board;
    int on_board = 0;          // pads on the board
    int off_board_conns = 0;   // connections left out of the count because of off-board pads
    bool off(std::size_t k) const { return k < off_board.size() && off_board[k] != 0; }
    // Plan item 1101: SMD/PTH classification and free same-net THT pad-barrel layer bridges.
    bool has_smd_pad = false;
    bool has_tht_pad = false;
    bool is_mixed_smd_pth = false;
    RouteMap<std::size_t, uint32_t> tht_bridges;
    uint32_t tht_bridge_mask(std::size_t cell2d) const {
        if (tht_bridges.empty()) return 0u;
        auto it = tht_bridges.find(cell2d);
        return it != tht_bridges.end() ? it->second : 0u;
    }
    // Plan item 66 (PR 2): legal via padstacks and atomic transitions (single vias + legal
    // stacked micro-via chains) for this net when RouterOptions::allow_partial_vias is on.
    // `partial_pair_cands[l0 * nl + l1]` (with l0 < l1) lists indices into `partial_transitions`
    // in deterministic preference order.
    std::vector<PartialViaInfo> partial_vias;
    std::vector<PartialTransition> partial_transitions;
    std::vector<std::vector<int>> partial_pair_cands;
    int partial_via_idx(int padstack) const {
        for (std::size_t i = 0; i < partial_vias.size(); ++i)
            if (partial_vias[i].padstack == padstack) return static_cast<int>(i);
        return -1;
    }
};

// Result of scanning a connection's tree against its pad terminal box (step S2).
// When `forward` is true, `near_tree` and `sb` are not populated because the forward branch
// searches pad -> tree using `tb` directly. When `forward` is false, `near_tree` holds every
// node in `tree` with octile distance <= dmin * 1.5 + 40 in exact `tree` order, and `sb` is
// the bounding box of `pbox` union `near_tree`.
struct TreePlan {
    Box tb;
    Box sb;
    bool forward = true;
};

template <class DecodeXY>
inline TreePlan plan_connection_tree(const Box& pbox, const std::vector<int>& tree, DecodeXY&& decode_xy,
                                     const Box* known_tb, std::vector<double>& dist_scratch,
                                     std::vector<int>& near_tree) {
    auto dist_to_pad_xy = [&](int x, int y) {
        const double xd = static_cast<double>(x), yd = static_cast<double>(y);
        // Binary std::max stays inline; the initializer_list overload dispatches to MSVC's
        // vector_algorithms library on Windows.
        const double dx = std::max(0.0, std::max(pbox.x0 - xd, xd - pbox.x1));
        const double dy = std::max(0.0, std::max(pbox.y0 - yd, yd - pbox.y1));
        return std::max(dx, dy) + (kSqrt2 - 1) * std::min(dx, dy);
    };

    TreePlan plan;
    double box_d = 0.0;
    const bool have_tb = known_tb != nullptr;
    if (have_tb) {
        plan.tb = *known_tb;
        box_d = std::max(0.0, std::max(std::max(plan.tb.x0 - pbox.x1, pbox.x0 - plan.tb.x1),
                                       std::max(plan.tb.y0 - pbox.y1, pbox.y0 - plan.tb.y1)));
    }

    // Reverse scan (newest tree nodes first, which Prim's order tends to place nearest to the
    // next pad). Store distances in dist_scratch in reverse order so the backward branch reuses
    // them without a second dist_to_pad pass. Any single node with d < 80 or (when tb is known)
    // box_d >= 0.5 * d proves forward == true immediately since dmin <= d and 0.5 * d is exact
    // and monotone in IEEE-754 arithmetic.
    dist_scratch.clear();
    double dmin = 1e300;
    bool early_fwd = false;
    const std::size_t ntree = tree.size();
    for (std::size_t ri = ntree; ri-- > 0;) {
        int x, y;
        decode_xy(tree[ri], x, y);
        if (!have_tb) plan.tb.add(Vec2{static_cast<double>(x), static_cast<double>(y)});
        const double d = dist_to_pad_xy(x, y);
        if (d < 80.0 || (have_tb && box_d >= 0.5 * d)) {
            early_fwd = true;
            if (!have_tb) {
                while (ri-- > 0) {
                    decode_xy(tree[ri], x, y);
                    plan.tb.add(Vec2{static_cast<double>(x), static_cast<double>(y)});
                }
            }
            break;
        }
        if (d < dmin) dmin = d;
        dist_scratch.push_back(d);
    }
    if (!have_tb) {
        box_d = std::max(0.0, std::max(std::max(plan.tb.x0 - pbox.x1, pbox.x0 - plan.tb.x1),
                                       std::max(plan.tb.y0 - pbox.y1, pbox.y0 - plan.tb.y1)));
    }
    plan.forward = early_fwd || box_d >= 0.5 * dmin || dmin < 80;
    if (plan.forward) return plan;

    // Backward branch: reuse the exact distances from dist_scratch in exact `tree` order.
    const double cutoff = dmin * 1.5 + 40;
    near_tree.clear();
    plan.sb = pbox;
    for (std::size_t i = 0; i < ntree; ++i) {
        if (dist_scratch[ntree - 1 - i] <= cutoff) {
            const int n = tree[i];
            near_tree.push_back(n);
            int x, y;
            decode_xy(n, x, y);
            plan.sb.add(Vec2{static_cast<double>(x), static_cast<double>(y)});
        }
    }
    return plan;
}

// A routed connection: grid node path from a new pad to the existing tree.
struct Conn {
    std::vector<int> nodes;
    std::vector<uint8_t> narrow;  // per node: inside a neck-down zone (routed at the narrow width)
    // Plan item 66 (PR 2): parallel to `nodes` when allow_partial_vias is active (empty otherwise).
    // Entry k holds the chosen ViaPadstack index for the transition nodes[k] -> nodes[k+1] when
    // node_l(nodes[k]) != node_l(nodes[k+1]), else -1.
    std::vector<int> via_padstacks{};
    bool operator==(const Conn&) const = default;
};

struct NetState {
    std::vector<Conn> conns;
    int connections = 0;
    int routed = 0;
    bool dropped = false;
    // How the endgame left the net: 0 untouched or rerouted, 1 kept only its clean
    // connections, 2 removed because every reroute clashed.
    uint8_t fate = 0;
    std::vector<int> junctions;  // nodes that must stay as wire vertices
    // Per pad: a sharing-allowed search already failed, so the pad is boxed in by
    // static obstacles; don't burn a full-grid search on it again every pass.
    std::vector<uint8_t> unreachable;
    bool operator==(const NetState&) const = default;
};

// Shared by the heuristic cache and both search keys. Keep these bits clear of the
// hard, corridor, barred-cell, soft-margin and fine-heuristic flags (bits 0 to 4).
constexpr uint32_t via_search_flags(bool forbid_vias, bool wide_route) {
    return (forbid_vias ? 32u : 0u) | (wide_route ? 64u : 0u);
}

// Plan item 209: throws std::invalid_argument for an option a recorded wave cannot represent.
void check_wave_options(const RouterOptions& opt);

// Plan item 209: the searches of one net of a wave that is being recorded, in order.
struct WaveLog {
    std::vector<WaveSearch> searches;
    std::vector<int> heuristic_sources;  // of the coarse backward heuristic built last
    bool unsupported = false;            // a search used a mode the format does not hold
};

// A whole-net reroute can reach a different set of pads at the same count.
inline bool keeps_joined_pads(const std::vector<uint8_t>& before, const std::vector<uint8_t>& after) {
    if (before.size() != after.size()) return false;
    for (std::size_t k = 0; k < before.size(); ++k)
        if (before[k] && !after[k]) return false;
    return true;
}

// Steps C4 & C5 (plan items 14 & 53): deterministic counters for witnessed-neighbourhood
// legal-approach repair and bounded multi-tree regional repair.
struct WitnessedRepairStats {
    long long targets_considered = 0;
    long long structural_skips = 0;
    long long approaches_generated = 0;
    long long candidates_tried = 0;
    long long width_floor_rejects = 0;
    long long locked_or_static_rejects = 0;
    long long reconnect_failures = 0;
    long long conflict_rejects = 0;
    long long no_gain_rejects = 0;
    long long recoveries = 0;
    long long rollbacks = 0;
    long long multi_tree_reconnections = 0;
    long long connections_gained = 0;
    long long expansions_spent = 0;
    long long walled_in_pins = 0;
    bool operator==(const WitnessedRepairStats&) const = default;
};

// Count calls to connect a pad to a tree, not the searches within one call.
// Each worker owns its counts. Replay a speculative result only when its work counts.
struct ConnectionAttempts {
    std::map<std::pair<int, int>, std::size_t> counts;

    void add(int net, int pad) { ++counts[{net, pad}]; }
    void merge(const ConnectionAttempts& other) {
        for (const auto& [key, n] : other.counts) counts[key] += n;
    }
    void finish(PhaseProfile& phase) {
        if (phase.connection_attempts)
            for (const auto& entry : counts) ++(*phase.connection_attempts)[entry.second];
        counts.clear();
    }
};

class GridRouter {
public:
    // The router works on its own copy of the board, so that planned escapes can sit in it as
    // existing copper of their nets while routing (see plan_escapes).
    // o: the options with the safety margin folded in (detail::with_margin); raw: as given,
    // for judging existing copper by the board's own rules.
    GridRouter(const Board& b, const RouterOptions& o, const RouterOptions& raw,
               const detail::EscalatedNetFloorMap* escalated_floors = nullptr)
        : input_(&b), work_(b), b_(work_), opt_(o), raw_opt_(raw) {
        if (escalated_floors) escalated_floors_ = *escalated_floors;
        if (opt_.bus_corridors || !opt_.guide_polylines.empty()) {
            opt_.global_route = true;
            if (opt_.global_min_cells == 0) opt_.global_min_cells = 1;
        }
        pages_.configure(opt_.large_pages);
    }
    GridRouter(const GridRouter&) = delete;
    GridRouter& operator=(const GridRouter&) = delete;
    ~GridRouter();  // router_speculate.cpp: stops the crew of plan item 13
    // Stop before allocating cell storage. Returns the same on-board counts as setup.
    void estimate_dimensions(RouteResult& res);

    // The internal override exercises real admission boundaries on small test boards.
    RouteResult run(long long test_budget = -1);
    // Plan item 209 (router_wave.cpp), instead of run(): set the board up, take the state of the
    // record and run its searches.
    WaveReplay replay_wave(const WaveRecord& rec, const WaveKernel& kernel);
    // Tests only: override the bounded starved-cleanup clear-path reserve (-1 = default).
    void set_test_starved_reserve(long long limit) { test_starved_reserve_ = limit; }
    // Tests only: override the post-route via-reduction expansion budget (-1 = default).
    void set_test_via_budget(long long limit) { test_via_budget_ = limit; }
    // Tests only: override the single-CCD parallel A* handoff threshold (-1 = default).
    void set_test_parallel_threshold(long long limit) { test_parallel_threshold_ = limit; }
    // Tests only: callback invoked inside parallel endgame workers when a net evaluation begins.
    void set_test_endgame_worker_hook(std::function<void(int)> hook) { test_endgame_worker_hook_ = std::move(hook); }
    // Tests only: callback invoked on the routing thread with the nets of each wide-batch wave
    // ("negotiate", "second chance" or "cleanup") before the pool routes them side by side.
    void set_test_wave_hook(std::function<void(const char*, const std::vector<int>&)> hook) {
        test_wave_hook_ = std::move(hook);
    }
    // Tests only: inspect the computed global route for `net` and the RND decomposition.
    const detail::GlobalNetRoute* test_global_route_of(int net) const {
        if (net < 0 || static_cast<std::size_t>(net) >= net_to_global_.size()) return nullptr;
        const int gi = net_to_global_[static_cast<std::size_t>(net)];
        return gi >= 0 ? global_router_.route_of(static_cast<std::size_t>(gi)) : nullptr;
    }
    const RndDecomposition& test_rnd_decomp() const { return rnd_decomp_; }
    const detail::GlobalGraph& test_global_graph() const { return global_graph_; }
    int test_coarse_factor() const { return cf_; }
    int test_to_cx(double x) const { return to_cx(x); }
    int test_to_cy(double y) const { return to_cy(y); }
    // Tests only: total monotonic-tightening heuristic cache hits recorded during run().
    long long monotonic_heur_hits() const {
        long long total = 0;
        for (const auto& c : ctx_) total += c.heur_mono_hits + c.fheur_mono_hits;
        return total;
    }
    // Steps C4 & C5 (plan items 14 & 53): witnessed-neighbourhood legal-approach repair and
    // bounded multi-tree regional repair guard (-1 = default on, 0 = off, 1 = on).
    void set_witnessed_repair(int mode) { witnessed_repair_mode_ = mode; }
    // Tests only: override the witnessed-neighbourhood repair expansion budget (-1 = default).
    void set_test_witnessed_budget(long long limit) { test_witnessed_budget_ = limit; }
    const WitnessedRepairStats& witnessed_repair_stats() const { return witnessed_stats_; }

private:
    const Board* input_;  // the board as given: a replica is built from it (plan item 13)
    Board work_;
    const Board& b_;
    RouterOptions opt_;
    RouterOptions raw_opt_;

    // grid
    int nl_ = 0, nx_ = 0, ny_ = 0;
    std::size_t layer_cells_ = 0;
    detail::FastDiv div_x_, div_y_;  // by nx_ and ny_ (node_x, node_y, node_l)
    double g_ = 0, m_ = 0;
    Vec2 origin_;
    double w_def_ = 0, c_def_ = 0;
    // Extra margin static obstacles get over routed copper (detail::static_extra_margin).
    const double sx_ = detail::static_extra_margin(b_, opt_);
    const double rm_ = detail::routed_margin(b_, opt_);
    // Plan item 67: pre-compiled .kicad_dru & routing policy tables (zero-overhead when !policy_.active).
    detail::PolicyContext policy_;
    detail::EscalatedNetFloorMap escalated_floors_;

    inline double net_layer_width(int net, int layer, bool narrow) const {
        const NetPlan& p = plans_[static_cast<std::size_t>(net)];
        if (narrow && !policy_.is_neckdown_forbidden(net)) return w_def_;
        if (policy_.dru_active) return policy_.layer_width(net, layer, p.w);
        return p.w;
    }
    double pair_routed_clearance(int net_a, int net_b, int layer, Vec2 a, Vec2 b, double base_need,
                                 DruItemType type_a = DruItemType::Track,
                                 DruItemType type_b = DruItemType::Track) const {
        if (!policy_.keep_away_hard_active && !policy_.dru_active) return base_need;
        return policy_.effective_pair_clearance(net_a, net_b, layer, a, b, base_need, rm_, type_a, type_b);
    }
    bool via_policy_static_ok(detail::QueryScratch& qs, int net, Vec2 pos, double diameter, double drill,
                              int l_from, int l_to, ViaKind kind) const;

    // The allocator of the grid's large arrays (plan item 34, RouterOptions::large_pages).
    // Declared before every array over it, so that it outlives them. Mutable because worker
    // threads allocate their own search state on first use, through const functions.
    mutable detail::PagePool pages_;
    template <class T>
    detail::PageAllocator<T> paged(const char* name) const { return {&pages_, name}; }

    std::vector<StaticItem> items_;
    double max_item_clearance_ = 0;
    double max_pad_floor_ = 0;
    double max_fixed_drill_ = 0;
    double max_mask_via_clearance_ = 0;
    SpatialIndex index_;
    std::vector<NetPlan> plans_;
    std::vector<NetState> states_;
    PowerPlanePlanReport plane_plan_;
    bool planes_requested_ = false;
    std::vector<uint8_t> soft_plane_layer_;
    std::size_t preexisting_plane_count_ = 0;
    std::vector<NetCurrentSizingEntry> current_sizing_plan_;
    std::vector<std::string> current_sizing_notes_;
    std::vector<std::string> obstacle_zone_notes_;

    // Packed per-node static flags and owner (one 4-byte word instead of four separate maps):
    // bits 0..27: owning net index, kCellFree (0x0FFFFFFF) or kCellBlocked (0x0FFFFFFE), so a
    // net index of 0x0FFFFFFE or more cannot own a cell: mark() blocks the cell instead;
    // bit 28: wire keepout (tracks only); bit 29: near obstacle (exact edge check);
    // bit 30: near obstacle for wide-class exact checks.
    static constexpr uint32_t kStaticOwnerMask = 0x0FFFFFFFu;
    static constexpr uint32_t kCellFree        = 0x0FFFFFFFu;
    static constexpr uint32_t kCellBlocked     = 0x0FFFFFFEu;
    static constexpr uint32_t kStaticWireBlock = 1u << 28;
    static constexpr uint32_t kStaticNear      = 1u << 29;
    static constexpr uint32_t kStaticNearWide  = 1u << 30;
    static uint32_t cell_owner(uint32_t sc) { return sc & kStaticOwnerMask; }
    static bool cell_static_ok(uint32_t sc, uint32_t u_net) {
        const uint32_t own = sc & kStaticOwnerMask;
        return own == kCellFree || own == u_net;
    }
    static bool cell_track_ok(uint32_t sc, uint32_t u_net) {
        const uint32_t own = sc & kStaticOwnerMask;
        return (own == kCellFree || own == u_net) && !(sc & kStaticWireBlock);
    }
    detail::PageVec<uint32_t> static_cell_{paged<uint32_t>("static_cell")};
    bool has_wide_ = false;
    double e_max_ = 0;               // largest class excess (width/2 + clearance over default)
    // Coarse grid for corridor searches: cf_ x cf_ fine cells per coarse cell (0 = off), and
    // per layer and coarse cell the number of statically free fine cells.
    int cf_ = 0, cnx_ = 0, cny_ = 0;
    detail::FastDiv div_cf_;
    // Step length per layer and direction, times the preferred-direction penalty: even layers
    // prefer horizontal, odd layers vertical (--layer-direction-cost; 0 = plain lengths).
    std::vector<std::array<float, 8>> dir_step_;
    std::vector<uint32_t> cfree_;
    detail::PageVec<int32_t> edge_slot_{paged<int32_t>("edge_slot")}; // per node: slot in edge_val_ (near nodes only), -1 = none
    // per slot and direction: kFree / net / kBlocked, or kUnknown until first needed. Atomic
    // because threads fill it lazily; the computed value is the same whichever thread wins.
    detail::PageVec<std::atomic<int32_t>> edge_val_{paged<std::atomic<int32_t>>("edge_val")};
    // Plan item 10: what the nets outside the default class ask of the static obstacles,
    // remembered. Both tests depend on the board and the class alone, so each answer is kept the
    // first time it is needed, in the form edge_val_ keeps: kFree, the one net whose copper is
    // all that is in the way (that net may pass), or kBlocked; kUnknown until asked. Atomic and
    // the same whichever thread fills it, as edge_val_.
    // - An exact class is a (track width, clearance) pair: per near node and direction, the exact
    //   check of that grid edge (exact_ok). Slots are class_slot_'s.
    // - A disk class is a disk of cells: per node, the disk test of that cell
    //   (static_and_wire_ok).
    // Keep one pointer per 4 KiB of possible answers. Workers publish complete
    // blocks and never replace them. The directory owns them until all workers stop.
    class ClassTable {
        using Value = std::atomic<int32_t>;
        using Block = detail::PageVec<Value>;
        static constexpr std::size_t kBlock = 1024;
        struct Slot {
            mutable std::atomic<Block*> block{nullptr};
            ~Slot() { delete block.load(std::memory_order_relaxed); }
        };
        detail::PageVec<Slot> slots_;
        detail::PageAllocator<Value> alloc_;
        std::size_t size_ = 0;
        Block* publish(const Slot& slot, std::size_t start) const;

    public:
        void init(std::size_t size, detail::PagePool& pool, const char* index, const char* values);
        Value& operator[](std::size_t i) const {
            const auto& slot = slots_[i / kBlock];
            Block* block = slot.block.load(std::memory_order_acquire);
            if (!block) block = publish(slot, i - i % kBlock);
            return (*block)[i % kBlock];
        }
        // The search can use its contiguous fast path only for a single block.
        Value* data() { return slots_.size() == 1 ? &(*this)[0] : nullptr; }
        std::size_t capacity() const;
    };
    struct ExactClass {
        double w = 0, c = 0;
        ClassTable val;
    };
    struct DiskClass {
        int disk_id = -1;  // index into GridRouter::clearance_disks_
        ClassTable val;
    };
    // One shared index for all widths. Bits in node order identify near cells.
    // The number of set bits before a cell gives its slot in every edge table.
    static constexpr std::size_t kClassWordBits = 32;
    struct ClassSlots {
        int32_t first = 0;
        uint32_t near_mask = 0;
    };
    static std::size_t class_words(std::size_t cells) { return (cells + kClassWordBits - 1) / kClassWordBits; }
    detail::PageVec<ClassSlots> class_slot_{paged<ClassSlots>("class_slot")};
    int32_t class_slot(std::size_t node) const {
        const auto& word = class_slot_[node / kClassWordBits];
        const uint32_t bit = uint32_t{1} << (node % kClassWordBits);
        return (word.near_mask & bit) ? word.first + std::popcount(word.near_mask & (bit - 1)) : -1;
    }
    // A zone per class (plan item 10). kStaticNearWide marks the cells within the widest class's
    // reach of an obstacle, where a padded disk is too coarse and the exact check decides. A
    // net of a narrower class needs it only within its own reach: per node, the least of
    // (distance to an obstacle - the radius it was rasterised at) over the obstacles in the
    // board-wide zone, rounded down. A cell is near for a net when that is under the net's
    // near_thr. Beyond it every cell of the net's padded disk is at least the rasterised radius
    // from every obstacle, so the disk test passes exactly where the exact check would
    // (wide_band's own argument, with the class's excess for the largest). Sized only when the
    // board has classes of more than one excess; cells within a disk's reach of the grid's
    // edge are kept near.
    detail::PageVec<float> near_gap_{paged<float>("near_gap")};
    void note_gap(std::size_t i, double gap) {
        float f = static_cast<float>(gap);
        if (static_cast<double>(f) > gap) f = std::nextafter(f, -std::numeric_limits<float>::infinity());
        if (f < near_gap_[i]) near_gap_[i] = f;
    }
    // The minimum static radius must exceed 5m/4 for the free disk test.
    // See the proof for axis and diagonal edges in docs/ARCHITECTURE.md.
    double min_static_r_ = std::numeric_limits<double>::infinity();
    bool free_skip_ = false;
    mutable std::vector<ExactClass> exact_classes_;
    mutable std::vector<DiskClass> disk_classes_;
    detail::PageVec<uint8_t> no_via_{paged<uint8_t>("no_via")};    // per (x,y)
    std::vector<std::size_t> boxed_via_cells_;                     // 2D cells unlocked for exact via-in-pad
    std::vector<std::size_t> fine_pitch_via_cells_;                // 2D cells unlocked for exact fine-pitch breakout vias
    detail::PageVec<uint16_t> count_{paged<uint16_t>("count")};    // per node: number of nets whose stamp covers it (exact radius)
    detail::PageVec<uint16_t> count_m_{paged<uint16_t>("count_m")};  // same with a grid margin: safe one-sided test for hard mode
    // 2D collapsed occupancy maps for via_check(): per (x,y), max_l count_ and number of layers
    // with count_m_ > 0, plus 8x8 coarse non-zero block counts for fast empty-space rejection.
    detail::PageVec<uint16_t> site_occ_{paged<uint16_t>("site_occ")};
    detail::PageVec<uint16_t> site_m_nz_{paged<uint16_t>("site_m_nz")};
    int blk_nx_ = 0, blk_ny_ = 0;
    std::vector<uint16_t> blk_nz_;
    std::vector<uint16_t> blk_nz_m_;
    std::vector<uint32_t> blk_nz_h_;  // 8x8 block count of nodes with hist_ > 0 (all layers)
    // Plan item 9: obstacle- and congestion-aware post-negotiation heuristic parameters and
    // static coarse summaries (per B x B square, B = 1 << kHeurShift).
    static constexpr int kHeurShift = 2;
    static constexpr long long kHeurTrigger = 8192;
    static constexpr long long kHeurFinePenTrigger = 131072;
    static constexpr long long kHeurFineHardTrigger = 524288;
    // Plan item 207: two-stage exact integer heuristic triggers and coarse cap for the search contract.
    static constexpr long long kHeurContractCoarseTrigger = 8192;
    static constexpr long long kHeurContractCoarseMaxExp = 4096;
    static constexpr long long kHeurContractFineTrigger = 32768;
    static constexpr long long kHeurFineMaxExp = 250000;
    static constexpr float kHeurCapMult = 1.0f;
    static constexpr float kHeurCapAdd = 16.0f;
    int hsx_ = 0, hsy_ = 0;
    std::vector<uint8_t> h_stat_kind_;  // per (l, X, Y): 0=all blocked, 1=has free, 2=net-owned only
    std::vector<uint8_t> h_stat_via_;   // per (X, Y): 1 if any cell in square has !no_via_
    // Per-node deduplication flags during a single stamp_net() call (bit 0 = exact, bit 1 = margin),
    // cleared from stamp_touched_ at the end of stamp_net().
    detail::PageVec<uint8_t> stamp_mark_{paged<uint8_t>("stamp_mark")};
    std::vector<std::size_t> stamp_touched_;
    detail::PageVec<float> hist_{paged<float>("hist")};

    std::vector<DiskSpans> clearance_disks_;
    std::vector<ViaClass> via_classes_;
    std::vector<TrackStampClass> track_stamp_classes_;
    std::vector<ViaStampClass> via_stamp_classes_;

    const DiskSpans& disk_of(int id) const { return clearance_disks_[static_cast<std::size_t>(id)]; }
    const std::vector<RowSpan>& via_spans(const ViaClass& vc) const {
        return clearance_disks_[static_cast<std::size_t>(vc.disk_id)].spans;
    }
    int disk_reach(int id) const { return id >= 0 ? clearance_disks_[static_cast<std::size_t>(id)].reach : 0; }
    bool disk_single(int id) const { return id < 0 || clearance_disks_[static_cast<std::size_t>(id)].single; }
    // Per-net cell bounding box {x0, y0, x1, y1} (updated by stamp_net(+1)) and incremental
    // conflict counts used in the endgame, second chance and clean-up.
    std::vector<std::array<int, 4>> net_box_;
    std::vector<uint8_t> net_stamped_;  // 1 while net's copper is stamped into count_/count_m_
    // Plan item 40 (Step S1) + plan item 78 (Step MC6(a)): board-wide spatial index of stamped
    // exact copper items stored in 64-byte-aligned single-slab SoA buckets (exact_copper_simd.hpp)
    // and scanned through runtime-dispatched Scalar / AVX2 / AVX-512 pure-integer kernels:
    // default-class tracks (ExactDefBucket), non-default wide/high-clearance tracks
    // (ExactWideBucket, allocated only on multi-class boards), through vias (ExactViaBucket), and
    // rare long steps (>1 cell, ExactLongTrack). Updated single-threaded in stamp_net();
    // read-only during parallel batches.
    struct ExactLongTrack {
        int32_t net;
        int32_t x, y, x2, y2;
        uint8_t flags;
        double qhw;
        double qc;
    };
    // Per-net exact copper record used only inside RepairOverlay::OvNet for the handful of nets
    // modified by a parallel repair worker under --wide-batch.
    struct ExactItem {
        int key;          // (y >> exact_shift_) * exact_bx_ + (x >> exact_shift_), or -1 for a long step
        int x, y;         // the vertex
        int x2, y2;       // the next vertex, when kExactSeg
        uint8_t l;        // its layer
        uint8_t flags;    // kExactVia, kExactSeg, kExactNarrow
    };
    static constexpr uint8_t kExactVia = 1, kExactSeg = 2, kExactNarrow = 4;
    int exact_shift_ = 3;  // 8x8 cells per bucket by default (doubled if grid is huge)
    int exact_bx_ = 0, exact_by_ = 0, exact_bw_ = 0;
    std::size_t exact_layer_buckets_ = 0, exact_layer_words_ = 0;
    std::vector<exact_simd::ExactDefBucket> exact_def_buckets_;
    std::vector<uint64_t> exact_def_bits_;
    std::vector<exact_simd::ExactWideBucket> exact_wide_buckets_;
    std::vector<uint64_t> exact_wide_bits_;
    std::size_t exact_wide_count_ = 0;
    std::vector<std::vector<ExactLongTrack>> exact_long_tracks_;
    std::vector<exact_simd::ExactViaBucket> exact_via_buckets_;
    std::vector<uint64_t> exact_via_bits_;
    // Per-net lists of touched bucket indices for O(touched) removal in stamp_net(-1).
    std::vector<std::vector<uint32_t>> net_def_buckets_;
    std::vector<std::vector<uint32_t>> net_wide_buckets_;
    std::vector<std::vector<uint32_t>> net_via_buckets_;
    std::vector<std::vector<int>> net_long_layers_;
    // Board-wide maxima over routable nets for tight per-query spatial reach.
    bool exact_has_wide_class_ = false;
    double exact_max_qhw_ = 0, exact_max_qhw_c_ = 0;
    double exact_max_qvd_ = 0, exact_max_qvd_c_ = 0;
    double exact_max_qdr_ = 0;
    bool exact_has_qdr_ = false;
    // Per-net wide-pair tables so HV isolation rules (e.g. 8 mm) do not inflate
    // exact_reach_cells_ globally for low-voltage or same-domain nets.
    double base_max_pair_c_ = 0.0;
    std::vector<std::vector<int>> wide_peers_;
    std::vector<uint8_t> has_wide_peer_;
    std::vector<uint8_t> net_has_wide_netless_;
    std::vector<Box> static_net_box_;
    std::vector<std::vector<int>> static_items_by_net_;
    std::vector<int> wide_netless_static_items_;
    std::vector<std::vector<ExactItem>> wide_net_exact_items_;
    int pair_exact_reach_cells(int a, int b) const {
        if (!policy_.keep_away_hard_active && !policy_.dru_active) return exact_reach_cells_;
        const double ub = policy_.pair_clearance_upper_bound(a, b) + rm_;
        if (ub <= base_max_pair_c_ + 1e-6) return exact_reach_cells_;
        const double max_sep = std::max(exact_max_qhw_ * 2.0, exact_max_qvd_ * 2.0) + ub;
        const int grid_span = std::max(nx_, ny_);
        return std::max(exact_reach_cells_, std::min(detail::ceil_to_cell((max_sep + 2 * m_) / g_), grid_span) + 2);
    }
    bool exact_items_vertex_conflict(int net, int l, int x, int y, double width, bool is_via, bool check_track,
                                     double extra_margin, int other, const std::vector<ExactItem>& exact_items,
                                     const int box[4], const NetState* st_for_partial) const;
    bool exact_items_segment_conflict(int net, int l, int x0, int y0, int x1, int y1, double width, int other,
                                      const std::vector<ExactItem>& exact_items, const int box[4],
                                      const NetState* st_for_partial) const;
    void allocate_exact_index();
    void exact_index_add(int net);
    void exact_index_remove(int net);
    void build_exact_items_state(int net, const NetState& st, std::vector<ExactItem>& out) const;
    bool net_has_exact_items(std::size_t net) const {
        return !net_def_buckets_[net].empty() || !net_wide_buckets_[net].empty() ||
               !net_via_buckets_[net].empty() || !net_long_layers_[net].empty() ||
               (net < partial_exact_vias_by_net_.size() && !partial_exact_vias_by_net_[net].empty());
    }
    // Plan item 66 (PR 2): span-aware static items, exact routed partial vias, and helpers
    // (populated and used ONLY when RouterOptions::allow_partial_vias is enabled).
    bool partial_vias_active_ = false;
    bool extra_via_hole_check() const {
        return policy_.custom_hole_bound > 0 || opt_.hole_to_hole_other_net_um > opt_.hole_to_hole_um;
    }
    double via_hole_gap(bool same, Vec2 a, Vec2 b, double ra, double rb, int lo = -1, int hi = -1) const {
        const double base = opt_.hole_gap(same);
        if (policy_.custom_hole_bound <= base) return base;
        return detail::HoleSpacingScope{{a, ra}, {b, rb}, lo, hi}.minimum(policy_, same, base, rm_);
    }
    double own_via_spacing(const NetPlan& p, int x, int y, int ox, int oy) const {
        if (policy_.custom_hole_bound <= 0 || p.via_drill <= 0) return p.via_spacing;
        const double r = p.via_dia / 2;
        return std::max(p.via_dia, p.via_drill + via_hole_gap(true, center(x, y), center(ox, oy), r, r));
    }
    struct SpanStaticItem {
        StaticItem::Kind kind = StaticItem::Kind::Pad;
        LayerSpan span;
        int net = -1;
        double clearance = 0.0;
        bool rule_area = false;
        bool multilayer = false;
        double drill = 0.0;
        Shape shape;
        double mask_via_clearance = 0.0;
        double pad_floor = 0.0;
        bool pad_hole = false;
        int pad_index = -1;
        bool is_fixed_via = false;
        ViaKind via_kind = ViaKind::Through;
        double fixed_via_drill = 0.0;
    };
    std::vector<SpanStaticItem> partial_statics_;
    SpatialIndex partial_sidx_;
    struct PartialExactVia {
        int32_t net = -1;
        int32_t x = 0, y = 0;
        int8_t l_from = 0;
        int8_t span_lo = 0, span_hi = 0;
        int padstack = -1;
        double vd_half = 0.0;
        double drill = 0.0;
        double qc = 0.0;
        double qhw = 0.0;
    };
    std::vector<std::vector<PartialExactVia>> partial_exact_vias_by_net_;
    std::vector<std::vector<PartialExactVia>> partial_exact_via_buckets_;
    std::vector<uint64_t> partial_exact_via_bits_;
    std::vector<std::vector<uint32_t>> partial_exact_via_net_buckets_;
    bool net_can_via(int net) const {
        const NetPlan& p = plans_[static_cast<std::size_t>(net)];
        return partial_vias_active_ ? !p.partial_vias.empty() : (p.via >= 0);
    }
    bool net_has_partial_via_candidate(int net) const;
    bool is_stack_mid(const Conn& c, std::size_t k) const {
        if (!partial_vias_active_ || k == 0 || k + 1 >= c.nodes.size()) return false;
        const int l = node_l(c.nodes[k]);
        return node_l(c.nodes[k - 1]) != l && node_l(c.nodes[k + 1]) != l;
    }
    std::size_t partial_pair_index(int l0, int l1) const {
        const int a = std::min(l0, l1), b = std::max(l0, l1);
        return static_cast<std::size_t>(a) * static_cast<std::size_t>(nl_) + static_cast<std::size_t>(b);
    }
    void build_partial_via_tables();
    void build_partial_via_stamps();
    bool partial_via_static_ok(detail::QueryScratch& qs, int net, const PartialViaInfo& pv, Vec2 pos) const;
    int resolve_conn_via_padstack(int net, const Conn& c, std::size_t k, int l0, int l1) const;
    const ViaStampClass* partial_via_stamp_for_conn(int net, const Conn& c, std::size_t k, int l0, int l1, int& lo,
                                                    int& hi) const;
    PartialExactVia make_partial_exact_via(int net, const Conn& c, std::size_t j, int ux, int uy, int ul,
                                           double qhw) const;
    bool partial_item_hits_vertex(const PartialExactVia& it, int l, int x, int y, double g, double pc,
                                         double hw, double vd_half, double vdrill, bool is_via, bool check_track,
                                         double extra_margin, double hole_c) const;
    static bool partial_item_hits_seg(const PartialExactVia& it, int l, int x0, int y0, const Vec2& seg_b, double g,
                                      double pc, double hw, double hole_c);
    void partial_exact_via_reset();
    void partial_exact_via_add(int net, const Conn& c, std::size_t j, int ux, int uy, int ul, double qhw);
    void partial_exact_via_remove(int net);
    struct RepairOverlay;
    struct Ctx;
    struct QuietForbidGuard;
    struct QuietViaObstacle {
        Shape shape;
        Box bounds;
        LayerSpan layers;
        double clearance;
    };
    bool quiet_via_blocked(const Ctx& cx, Vec2 pos, LayerSpan span, double diameter) const;
    bool quiet_via_blocked(const Ctx& cx, int net, int x, int y) const;
    float soft_keep_away_penalty(int net, int layer, int x, int y, Ctx& cx) const;
    void route_kelvin_net_work(Ctx& cx, int net);
    void bar_quiet_keep_away_envelopes(Ctx& cx, int net,
                                       const std::vector<detail::PolicyContext::QuietRuleResolved>& rules,
                                       const std::vector<int>& exempt_nodes,
                                       std::vector<int>& temp_barred, bool had_forbid) const;
    void route_sense_tap_net_work(Ctx& cx, int net);
    bool partial_via_exact_conflict(int net, const PartialViaInfo& pv, int x, int y, double extra_margin,
                                    const Ctx* cx = nullptr) const;
    bool partial_via_only_exact_conflict(int net, const PartialViaInfo& pv, int x, int y, double extra_margin,
                                         const Ctx* cx = nullptr) const;
    bool partial_exact_vias_vertex_conflict(int net, int l, int x, int y, double width, bool is_via, bool check_track,
                                            double extra_margin, int only_other, const RepairOverlay* ov) const;
    bool partial_exact_vias_seg_conflict(int net, int l, int x0, int y0, int x1, int y1, double width, int only_other,
                                         const RepairOverlay* ov) const;
    bool partial_ov_vias_vertex_conflict(int net, int l, int x, int y, double width, bool is_via, bool check_track,
                                         double extra_margin, int other, const NetState& st, const int box[4]) const;
    bool partial_ov_vias_seg_conflict(int net, int l, int x0, int y0, int x1, int y1, double width, int other,
                                      const NetState& st, const int box[4]) const;
    bool partial_vertex_conflict(int net, const Conn& c, std::size_t k, const Ctx* cx = nullptr) const;
    int partial_via_exact_occ(int net, int padstack, int x, int y, const Ctx* cx = nullptr) const;
    void tally_partial_vias(RouteResult& res) const;
    template <class F>
    bool any_ov_exact_item(const std::vector<ExactItem>& v, int x0, int y0, int x1, int y1, F&& f) const {
        if (v.empty()) return false;
        // Long steps can cross the query box with both ends outside. Their key sorts first.
        for (const auto& item : v) {
            if (item.key >= 0) break;
            if (f(item)) return true;
        }
        if (x1 < 0 || x0 >= nx_ || y1 < 0 || y0 >= ny_) return false;
        const int bx0 = std::max(0, x0) >> exact_shift_, bx1 = std::min(nx_ - 1, x1) >> exact_shift_;
        const int by0 = std::max(0, y0) >> exact_shift_, by1 = std::min(ny_ - 1, y1) >> exact_shift_;
        if (bx0 > bx1 || by0 > by1) return false;
        for (int by = by0; by <= by1; ++by) {
            const int lo = by * exact_bx_ + bx0, hi = by * exact_bx_ + bx1;
            auto it = std::lower_bound(v.begin(), v.end(), lo, [](const ExactItem& a, int k) { return a.key < k; });
            for (; it != v.end() && it->key <= hi; ++it)
                if (f(*it)) return true;
        }
        return false;
    }
    double exact_def_max_um(const NetPlan& p, double hw, bool is_via, bool check_track, double extra_margin) const;
    double exact_wide_max_um(const NetPlan& p, double hw, bool is_via, bool check_track, double extra_margin) const;
    double exact_via_max_um(const NetPlan& p, double hw, bool is_via, bool check_track, double extra_margin) const;
    template <bool SingleOther, bool IsVia, bool CheckTrack, bool HasOv>
    bool vertex_exact_conflict_core(int net, int l, int x, int y, double width, double extra_margin, int only_other,
                                    const RepairOverlay* ov) const;
    template <bool SingleOther, bool HasOv>
    bool segment_exact_conflict_core(int net, int l, int x0, int y0, int x1, int y1, double width, int only_other,
                                     const RepairOverlay* ov) const;
    std::vector<int> net_conflicts_;
    bool board_has_hybrid_pad_cluster_ = false;
    bool board_2l_via_min_ = false;
    double via_cost_ = 10;
    float pres_ = 0;
    // The open lists pop the smallest f first, ties broken by the smaller node, so the pop
    // order is a total order and doesn't depend on any library's heap (libc++ and libstdc++
    // differ): detail::heap_key packs both into one integer. (Preferring the larger g on ties cut
    // expansions ~15% but routed no better: interf_u lost 7 connections, StickHub gained 10.)
    // One search, as RouterOptions::profile_searches records it.
    struct SearchRec {
        long long expansions = 0, window = 0;
        int path = 0, net = 0, phase = 0;
        bool found = false, corridor = false;
    };
    // Strict total order, most expensive first; ties fall to the other fields so that the
    // N kept are the same whatever thread ran which search.
    static bool costlier(const SearchRec& a, const SearchRec& b) {
        return std::tie(b.expansions, a.phase, a.net, b.window, b.path, b.found, b.corridor) <
               std::tie(a.expansions, b.phase, b.net, a.window, a.path, a.found, a.corridor);
    }
    // Bit flags in NodeRec::flags: per-net/per-connection boolean sets are cleared from small
    // marked-node vectors rather than 32-bit generation counters, halving NodeRec from 32 B to
    // 16 B (four node records per 64-byte cache line, half the per-thread memory and TLB footprint).
    static constexpr uint8_t kFlagTerm     = 1u << 0;  // terminal of the current net
    static constexpr uint8_t kFlagGoal     = 1u << 1;  // goal of the current connection
    static constexpr uint8_t kFlagNeck     = 1u << 2;  // in the current net's neck-down zone
    static constexpr uint8_t kFlagTarget   = 1u << 3;  // in the current net's tree
    static constexpr uint8_t kFlagExpanded  = 1u << 4;  // expanded in current search (valid when seen == search_gen)
    static constexpr uint8_t kFlagOwnExact  = 1u << 5;  // covered by current net own exact stamp (wide_batch)
    static constexpr uint8_t kFlagOwnMargin = 1u << 6;  // covered by current net own margin stamp (wide_batch)
    static constexpr uint8_t kFlagOvDirty   = 1u << 7;  // modified by per-worker repair overlay (pad_ holds packed delta)
    static constexpr uint8_t kSiteOvDirty   = 1u << 2;  // 2D site modified by per-worker repair overlay

    // A node's search state, one 16-byte record per node and per thread.
    struct alignas(16) NodeRec {
        float g = 0.0f;           // path cost, valid when seen == search_gen
        int32_t parent = -1;
        uint32_t seen = 0;
        uint8_t dir = kDirNone;   // direction the node was reached in (kDirVia, kDirNone)
        uint8_t flags = 0;        // kFlag*
        uint8_t since_via = 255;  // lower bound on parent hops to nearest via (when via_cache_valid)
        uint8_t pad_ = 0;         // when kFlagOvDirty: packed (dm+7)<<4 | (de+7), or 0xFF for spill
    };
    static_assert(sizeof(NodeRec) == 16, "four node records per cache line");
    // Per (x,y) and per thread: the via site memo of the current search, and whether the site is
    // too close to one of the current net's own vias. One 8-byte record, read together per expansion.
    struct alignas(8) SiteRec {
        uint32_t seen = 0;   // == search_gen: occ is this search's via_check result
        uint16_t occ = 0;    // 0xFFFF = illegal
        uint8_t own = 0;     // 1 = too close to one of the current net's own vias
        uint8_t own_stamp = 0; // bit 0: exact, bit 1: margin (wide_batch), bit 2: kSiteOvDirty (repair overlay)
    };
    static_assert(sizeof(SiteRec) == 8, "eight site records per cache line");
    // Undo log entry for rip-up repair (both sequential undo_ and per-worker RepairOverlay).
    struct Undo {
        int net;
        NetState st;
    };
    struct RepairBox {
        int box[4] = {0, 0, -1, -1};
        int seq = -1;  // failures: index of the first win after this attempt
    };
    // Plan item 64 (Step S6): per-worker sparse overlay for parallel rip-up repair.
    // Lets worker threads execute full try_rip_up attempts (including blocker reroutes and
    // depth-0 recursion) concurrently against the frozen shared board without allocating
    // full-grid occupancy replicas. Small node deltas ([-7, +7]) pack directly into
    // NodeRec::pad_ gated by kFlagOvDirty; larger deltas spill into `spill`.
    struct RepairOverlay {
        struct OvNet {
            int net = -1;
            NetState st;
            std::array<int, 4> box{0, 0, -1, -1};
            uint8_t stamped = 0;
            std::vector<ExactItem> exact_items;
        };
        struct StampSlot {
            std::size_t key = 0;
            uint32_t gen = 0;
            uint8_t mk = 0;
        };
        bool hard = true;
        float pres = 0.0f;
        bool penalised = false;
        double via_cost = -1.0;
        long long epoch = 0;
        uint64_t monotonic_reset_gen = 0;
        long long base_total_routed = 0;
        long long budget_rem = 0;
        bool starved = false;
        bool aborted = false;
        int inner_denials = 0;
        long long attempts = 0, reroutes = 0;
        long long locked_rejects = 0, many_rejects = 0, barred_searches = 0;
        long long stamps = 0, conflict_calls = 0;
        uint32_t forbid_seq = 0;
        RepairBox result_box;
        std::size_t my_k = 0;
        const std::atomic<std::size_t>* cancel_at = nullptr;

        std::vector<int32_t> slot;   // per net -> index into `nets`, -1 = unmodified
        std::vector<OvNet> nets;
        std::vector<Undo> undo;
        std::vector<std::size_t> touched_nodes;
        std::unordered_map<std::size_t, std::pair<int16_t, int16_t>> spill;
        std::vector<std::size_t> touched_sites;
        std::vector<uint8_t> blk_dirty;
        std::vector<std::size_t> touched_blks;
        std::vector<StampSlot> stamp_tab;
        uint32_t stamp_gen = 0;
        std::size_t stamp_used = 0;

        bool cancelled() const {
            return cancel_at && my_k > cancel_at->load(std::memory_order_relaxed);
        }
        void init(std::size_t n_nets, std::size_t n_blks) {
            if (slot.size() != n_nets) slot.assign(n_nets, -1);
            if (blk_dirty.size() != n_blks) blk_dirty.assign(n_blks, 0);
        }
        void begin_stamp() {
            if (stamp_tab.empty()) stamp_tab.resize(8192);
            if (++stamp_gen == 0) {
                for (auto& s : stamp_tab) s.gen = 0;
                stamp_gen = 1;
            }
            stamp_used = 0;
        }
        void rehash_stamp() {
            std::vector<StampSlot> old = std::move(stamp_tab);
            stamp_tab.assign(old.size() * 2, StampSlot{});
            const std::size_t mask = stamp_tab.size() - 1;
            const uint32_t g = stamp_gen;
            for (const auto& e : old) {
                if (e.gen != g) continue;
                std::size_t h = (e.key * 11400714819323198485ull) >> 32;
                h ^= e.key;
                for (std::size_t p = h & mask;; p = (p + 1) & mask) {
                    if (stamp_tab[p].gen != g) {
                        stamp_tab[p] = e;
                        break;
                    }
                }
            }
        }
        uint8_t& stamp_mark_at(std::size_t node) {
            if ((stamp_used + 1) * 2 > stamp_tab.size()) rehash_stamp();
            const std::size_t mask = stamp_tab.size() - 1;
            std::size_t h = (node * 11400714819323198485ull) >> 32;
            h ^= node;
            for (std::size_t p = h & mask;; p = (p + 1) & mask) {
                StampSlot& s = stamp_tab[p];
                if (s.gen != stamp_gen) {
                    s.key = node;
                    s.gen = stamp_gen;
                    s.mk = 0;
                    ++stamp_used;
                    return s.mk;
                }
                if (s.key == node) return s.mk;
            }
        }
        bool has_net(int net) const {
            return slot[static_cast<std::size_t>(net)] >= 0;
        }
        OvNet& ensure(int net, const std::vector<NetState>& base_states,
                      const std::vector<std::array<int, 4>>& base_box,
                      const std::vector<uint8_t>& base_stamped,
                      bool* created = nullptr) {
            const std::size_t u = static_cast<std::size_t>(net);
            int32_t& s = slot[u];
            if (s < 0) {
                s = static_cast<int32_t>(nets.size());
                OvNet entry;
                entry.net = net;
                entry.st = base_states[u];
                entry.box = base_box[u];
                entry.stamped = base_stamped[u];
                nets.push_back(std::move(entry));
                if (created) *created = true;
            } else if (created) {
                *created = false;
            }
            return nets[static_cast<std::size_t>(s)];
        }
    };
    // Per-thread search state. Everything a net's routing writes lives here or in that
    // net's own NetState, so nets can be routed concurrently against frozen shared maps.
    struct Ctx {
        TableBounds bounds;
        // Two-level 32x32 tile-paged per-worker search scratch (plan item 75, Step MC3).
        // nodes, sites, occ_memo, and forbid allocate slabs lazily through the router's page pool
        // when --large-pages is active; fheur is likewise tile-paged on first Stage-2 escalation.
        detail::PagedGrid3D<NodeRec> nodes;
        uint32_t search_gen = 0;
        std::vector<int> marked_terms;
        std::vector<int> marked_goals;
        std::vector<int> marked_necks;
        std::vector<int> marked_targets;
        detail::PagedGrid2D<SiteRec> sites;     // per (x,y)
        std::vector<std::size_t> marked_own_sites;
        // Plan item 66 (PR 2): per-worker partial-via search state (empty/unused when allow_partial_vias is off).
        struct OwnPartialVia {
            int x = 0, y = 0;
            int padstack = -1;
        };
        struct OwnBackdrill {
            int x = 0, y = 0;
            int8_t lo = -1, hi = -1;
            double r = 0.0;
        };
        struct PartialViaMeta {
            int32_t prev_via_p1 = 0;  // (previous via node index + 1) along A* path; 0 = none
            int32_t trans_p1 = 0;     // (chosen PartialTransition index + 1) when reached via kDirVia; 0 = unset
        };
        std::vector<OwnPartialVia> own_partial_vias;
        std::vector<OwnBackdrill> own_backdrills;
        std::vector<std::pair<std::size_t, int>> bad_partial_sites;  // (2D cell, padstack) blocked in retry loop
        detail::PagedGrid3D<PartialViaMeta> via_meta;                // per 3D node partial-via transition & prev-via chain
        std::vector<int> last_path_vias;                             // parallel to last reconstructed `path`
        std::vector<std::size_t> marked_own_nodes;
        std::vector<std::size_t> marked_own_stamp_sites;
        bool own_stamp_on = false;
        // Cells the current search may not enter (tile-paged on first use): a clean-wanted search
        // that ran too close to a wider net bars the cells that net's clearance needs, and
        // searches again (see bar_reverse_conflicts).
        detail::PagedGrid3D<uint32_t> forbid;
        uint32_t forbid_gen = 0;
        std::vector<QuietViaObstacle> quiet_via_obstacles;
        bool forbid_on = false;
        bool forbid_any = false;  // something is barred in this series (see may_mark_unreachable)
        detail::RadixHeap heap;  // open list (detail::heap_key)
        detail::QueryScratch qs;
        long long expansions = 0, searches = 0;
        // Plan item 207, with a search contract: the cells expanded, by the backward heuristic too.
        // Then `expansions` holds the charge of each search, which follows from its cost.
        long long search_nodes = 0;
        detail::QuadHeap contract_ties;  // the open cells of the smallest bound: (cost, cell)
        // Batched routing confines every search to the net's own window (so nets in a batch
        // can't interact); a connection that fails there sets clip_failed instead of being
        // marked unreachable, and the net is rerouted alone after the batch.
        bool clipped = false, clip_failed = false;
        // The search runs beside other workers' (a batch of several nets, clipped or not):
        // what it would add to the shared search tables is kept in seen_later instead.
        bool concurrent = false;
        // The union of the windows of the searches since it was last emptied (profile_nets).
        int read_box[4] = {0, 0, -1, -1};
        bool ready = false;  // the full-grid arrays are sized (init_ctx); see worker_ctx
        int clip[4] = {0, 0, 0, 0};
        // Corridor search: coarse A* scratch, and the corridor mask the fine search obeys.
        std::vector<float> cgcost;
        std::vector<int> cparent;
        std::vector<uint32_t> cseen, cgoal, corr;
        std::vector<uint64_t> layer_pref;  // per coarse 2D cell: bitmask of assigned coarse layers (item 11)
        uint32_t cseen_gen = 0, cgoal_gen = 0, corr_gen = 0;
        bool corr_on = false;
        int route_pad = -1;  // pad index being connected in route_net_from (item 11)
        // Plane fan-out: tracks may not run on the pour layers (bit per layer), so a pour-layer
        // goal can only be reached through a via landing on it.
        uint32_t no_track_layers = 0;
        // Plan item 16: pair removal searches on one layer. Via expansion is skipped, and the
        // bit is part of the heuristic and search keys so a later search does not reuse it.
        bool forbid_vias = false;
        // Item 16 elevated reroute. Skip corridors, which would accept the via path in the
        // current corridor, and grow the search window so a same-layer detour is visible.
        // The search keys include this mode, the via cost, the weight override and the cap.
        bool wide_route = false;
        // Skip B=4 / fine backward heuristic activation on bounded local searches (item 16),
        // where a coarse flood over the whole window costs several times the fine expansion cap.
        bool no_heur = false;
        // Optional per-search cap on B=4 coarse heuristic expansions (>0 overrides default 16000).
        long long heur_cap = 0;
        // Per-search override of RouterOptions::astar_weight (>0 uses this weight instead).
        double search_weight = 0.0;
        // Deterministic per-search A* expansion cap (>0 stops search_window and sets limit_hit).
        long long exp_limit = 0;
        long long conflict_end = 0;  // Absolute fine A* limit for one conflict candidate, retries included.
        bool limit_hit = false;
        // Early-abort hints for route_net_work during via reduction (-1 / nullptr = off).
        int via_budget = -1;
        const std::vector<uint8_t>* must_join = nullptr;
        detail::RadixHeap cheap;
        long long corridor_searches = 0, corridor_hits = 0;
        long long global_corridor_searches = 0, global_corridor_hits = 0;
        long long coarse_expansions = 0;      // coarse-grid A* (corridors + heuristic passes)
        long long heur_expansions = 0;        // heuristic backward pass expansions (counted in extra_budget_)
        long long known_fail_expansions = 0;  // expansions of fallbacks known to fail (run only when !skip_known_failures; excluded from work budgets)
        // Work outside the A* loop proper (RouteResult::work).
        long long exact_checks = 0, edge_lookups = 0, edge_misses = 0, via_checks = 0;
        long long class_edge_misses = 0, disk_lookups = 0, disk_misses = 0;
        // Plan item 10: the occupancy of a padded disk (the largest count under it), remembered
        // per node for as long as the shared maps stay as they are (map_epoch_, hard_) and the
        // net is the same: [0] for the net's track disk, [1] for its neck disk. A cell holds the
        // generation it was filled in; a search starts a new one when anything the answers rest
        // on has changed (begin_class_memo). Sized the first time this context routes such a net.
        struct OccMemo {
            uint32_t gen = 0;
            uint16_t val = 0;
        };
        detail::PagedGrid3D<OccMemo> occ_memo[2];
        uint32_t occ_gen = 0;
        long long occ_epoch = -1;
        bool occ_hard = false;
        int occ_net = -1;
        long long occ_lookups = 0, occ_misses = 0;
        long long self_class_compared = 0, self_class_bad = 0;  // RouterOptions::self_check
        long long zone_skips = 0, free_skips = 0;  // exact checks a class's own zone / free disks made unnecessary
        LegalityCounts legality;  // RouterOptions::count_cost_first
        TargetFailureCounts target_failures;  // RouterOptions::count_target_failures (plan item 33)
        // Lazily allocated reverse-flood scratch used only when count_target_failures is on.
        struct TFloodNode {
            int node;
            int parent_idx;
            uint8_t via;
        };
        std::vector<uint32_t> tflood_seen;
        uint32_t tflood_gen = 0;
        std::vector<TFloodNode> tflood_q;
        detail::QueryScratch tflood_qs;
        // The most expensive searches so far (RouterOptions::profile_searches): a heap with
        // the cheapest of them at the front.
        std::vector<SearchRec> top;
        // Plan item 23: what a search's identity needs beyond its arguments, and its counts.
        int marks_net = -1;          // the net whose terminal and neck marks are set (route_net_from)
        uint64_t goal_hash = 0;      // set hash of the goal marks (goal_gen)
        uint64_t own_hash = 0;       // set hash of the own-via sites (own_via_gen)
        uint64_t corr_hash = 0;      // set hash of the corridor's coarse cells (corr_gen)
        uint64_t forbid_bars = 0;    // bar_reverse_conflicts calls that barred cells, this series
        int role = 0;                // the search's link in the chain (kRole*)
        bool met_edge = false;       // the last search expanded a node on its window's edge
        SearchRepeats rep;
        // A search confined to its batch window (clipped) runs beside other workers: the
        // identities it sees are kept here and added to the shared tables after the batch, in
        // net order (commit_search_tables), so no worker sees another's.
        struct Seen {
            int net;
            detail::SearchKey exact, content;
            bool found;
        };
        std::vector<Seen> seen_later;
        // A pass routed at once (route_pass_at_once): the maps a search of the ordinary pass
        // would have read are those left by the batches before its net's, and they are not
        // stamped yet when it runs. So the search's identity is finished later, by the routing
        // thread, from what is kept here: the part of it that does not read the maps, the
        // window, and what the counts of repeats need.
        bool keys_later = false;
        struct Asked {
            int net;
            detail::SeqHash pre{0};  // key_prefix: the identity less the maps and the barred cells
            bool forbid_on;
            uint32_t forbid_gen;
            uint64_t forbid_bars;
            std::array<int, 4> window;
            long long expansions;
            bool found;
        };
        std::vector<Asked> asked_later;
        // Plan item 13, a replica's context only (spec_record): a search's identity is kept
        // unfinished, and its place among the costliest searches undecided, for the routing
        // thread to settle in the order a run without replicas would have met them.
        struct SpecSeen {
            detail::SeqHash pre{0};  // the identity less what only the routing thread knows
            int net = -1;
            bool forbid_on = false;
            uint32_t forbid_seq = 0;
            uint64_t forbid_bars = 0;
            int win[4] = {0, 0, 0, 0};
            bool found = false;
            long long expansions = 0;
        };
        bool spec_record = false;
        ConnectionAttempts attempts, spec_attempts;
        bool count_attempts = false;
        void note_attempt(int net, int pad) {
            if (count_attempts) (spec_record ? spec_attempts : attempts).add(net, pad);
        }
        std::vector<SpecSeen> spec_seen;
        std::vector<SearchRec> spec_top;
        std::unique_ptr<RepairOverlay> repair_ov;
        RepairOverlay* ov = nullptr;
        // Plan item 9: post-negotiation backward heuristic scratch (allocated on ctx_[0] only),
        // cache key and frontier re-key buffer.
        detail::CoarseHeuristic heur;
        detail::CoarseTriangleHeuristic cheur;
        detail::FineBackwardHeuristic fheur;
        std::vector<uint32_t> hterm_sq;
        uint32_t hterm_gen = 0;
        std::vector<int> rekey_buf;
        struct HCacheKey {
            int net = -1, rx0 = 0, ry0 = 0, rx1 = 0, ry1 = 0;
            uint64_t goal_hash = 0, own_hash = 0, corr_hash = 0, forbid_key = 0, stamp_events = 0, via_cost_bits = 0;
            long long heur_cap = 0;
            uint32_t no_track_layers = 0, mode_flags = 0, pres_bits = 0;
            bool operator==(const HCacheKey& o) const = default;
        };
        HCacheKey hcache_key;
        uint64_t hcache_source_hash = 0;
        bool hcache_valid = false;
        // Plan item 79 (Step MC7): independent monotonic-tightening admissible field cache slots.
        detail::MonotonicHeurKey heur_mono_key;
        uint64_t heur_mono_src_hash = 0;
        bool heur_mono_valid = false;
        detail::MonotonicHeurKey fheur_mono_key;
        uint64_t fheur_mono_src_hash = 0;
        bool fheur_mono_valid = false;
        long long heur_mono_hits = 0;
        long long fheur_mono_hits = 0;
        // Per-worker tile-recycling thresholds (populated by allocate() / init_ctx()
        // from the router's fair-share budget; unused in flat mode).
        struct ScratchLimits {
            std::size_t node_recycle_tiles = 0;
            std::size_t node_retain_bytes = 0;
            std::size_t node_high_water_bytes = 0;
            std::size_t site_recycle_tiles = 0;
            std::size_t site_retain_bytes = 0;
            std::size_t site_high_water_bytes = 0;
            std::size_t occ_recycle_tiles = 0;
            std::size_t occ_retain_bytes = 0;
            std::size_t occ_high_water_bytes = 0;
            std::size_t forbid_recycle_tiles = 0;
            std::size_t forbid_retain_bytes = 0;
            std::size_t forbid_high_water_bytes = 0;
            std::size_t fheur_recycle_tiles = 0;
            std::size_t fheur_retain_bytes = 0;
            std::size_t fheur_high_water_bytes = 0;
        } limits;
        // Plan item 12 (RouterOptions::profile_corridors): worker-local search corridor footprints.
        int corr_pass_order = -1;
        int corr_attempt_phase = 0;
        int corr_seq = 0;
        long long corr_pending_coarse = 0;
        std::vector<detail::RowSpan> corr_expanded_raw;
        std::vector<detail::CorridorSearchRec> corr_recs;
        // Reusable scratch for route_connection (step S2): avoids per-call near_tree heap
        // allocations and caches pad distances from the minimum-distance scan for selection.
        std::vector<double> rc_dist;
        std::vector<int> rc_near;
        // Plan item 77 (Step MC5): reusable Q=8 sharded-ownership Epoch-KBFS scratch (allocated lazily).
        std::unique_ptr<detail::ShardedSearchState> par_state;
        // Plan item 209: where the searches of the net under way are recorded (null = not recorded).
        WaveLog* wave_log = nullptr;
    };
    static constexpr int kRoleOther = 0, kRoleCorridor = 1, kRoleWindow = 2, kRoleFallback = 3, kRoleDetour = 4;
    std::vector<Ctx> ctx_;
#ifdef KR_NATIVE_GPU
    gpu::Prices gpu_prices_;
#endif
    // Plan item 23: the change stamp of the occupancy and history maps, and the identities of
    // the searches run so far, keyed by the event stamp (exact) and by the content stamp.
    // Written on the routing thread only; read by workers while a batch runs.
    detail::GridStamp grid_stamp_;
    // The static maps are built once, before allocate() resets these. 2^16 sets of 4 ways:
    // 262,144 identities each, 8 MB each.
    static constexpr int kSearchTableBits = 16;
    detail::SearchTable seen_exact_, seen_content_;
    bool hard_ = false;
    // Plan item 39: strict 0-conflict search on the exact occupancy map over the full board,
    // used for bounded clear-path recovery when cleanup's second chance is starved of shared budget.
    bool exact_hard_ = false;
    // Plan item 28 (ConvergenceOptions::soft_margin): true during negotiation's passes when the
    // option is on. Sharing is then priced on the margin map, as the no-sharing phases read it.
    bool soft_margin_on_ = false;
    bool margin_map() const { return (hard_ && !exact_hard_) || soft_margin_on_; }
    // A penalised search is running (sharing allowed, priced above any detour). Set
    // explicitly: negotiation's own present-congestion factor can grow past kPenalisedPres.
    bool penalised_ = false;
    bool pass_corr_prof_ = false;
    std::vector<std::vector<int>> corr_pad_hw_;
    std::vector<detail::CorridorSearchRec> pass_corr_recs_;
    int reach_cells_ = 0;  // farthest any net's stamp reaches from its copper, in cells (+ margin)
    int exact_reach_cells_ = 0;  // max cell reach for exact routed-vs-routed clearance queries
    int threads_ = 1;
    std::unique_ptr<WorkerPool> pool_;  // threads_ workers; made with the contexts
    std::unique_ptr<detail::SingleCcdPool> par_pool_;  // single-CCD intra-search pool (plan item 77)
    // Hybrid flat / 32x32 tile-paged per-worker A* scratch (plan item 75, Step MC3 / MC3b).
    // Flat whole-board scratch is used whenever flat_fit >= want (zero indirection overhead);
    // tile-paged scratch activates only when flat scratch would clamp worker concurrency below
    // want (or under RouterOptions::force_paged_scratch in unit tests). Between independent nets,
    // recycle_warm() clears active directory pointers without zero-filling previously initialized
    // tiles and retains warm slabs up to the worker's fair-share cap to eliminate OS page faults.
    bool use_paged_scratch_ = false;
    Ctx::ScratchLimits scratch_limits_;

    static void maybe_recycle_scratch(Ctx& cx) {
        if (cx.nodes.is_flat() || cx.ov || cx.own_stamp_on) return;
        const auto& lim = cx.limits;
        if (cx.nodes.allocated_tiles() >= lim.node_recycle_tiles || cx.nodes.slab_bytes() > lim.node_high_water_bytes) {
            clear_flag(cx, cx.marked_terms, kFlagTerm);
            clear_flag(cx, cx.marked_goals, kFlagGoal);
            clear_flag(cx, cx.marked_necks, kFlagNeck);
            clear_flag(cx, cx.marked_targets, kFlagTarget);
            cx.marks_net = -1;
            cx.goal_hash = 0;
            cx.hcache_valid = false;
            cx.nodes.recycle_warm(lim.node_retain_bytes, lim.node_high_water_bytes);
            if (!cx.via_meta.empty())
                cx.via_meta.recycle_warm(lim.node_retain_bytes / 2, lim.node_high_water_bytes / 2);
        }
        if (cx.sites.allocated_tiles() >= lim.site_recycle_tiles || cx.sites.slab_bytes() > lim.site_high_water_bytes) {
            clear_own_sites(cx);
            cx.hcache_valid = false;
            cx.sites.recycle_warm(lim.site_retain_bytes, lim.site_high_water_bytes);
        }
        for (auto& memo : cx.occ_memo) {
            if (memo.allocated_tiles() >= lim.occ_recycle_tiles || memo.slab_bytes() > lim.occ_high_water_bytes) {
                memo.recycle_warm(lim.occ_retain_bytes, lim.occ_high_water_bytes);
                cx.occ_epoch = -1;
            }
        }
        if (!cx.forbid_on && (cx.forbid.allocated_tiles() >= lim.forbid_recycle_tiles ||
                              cx.forbid.slab_bytes() > lim.forbid_high_water_bytes))
            cx.forbid.recycle_warm(lim.forbid_retain_bytes, lim.forbid_high_water_bytes);
        if (cx.fheur.recycle()) {
            cx.hcache_valid = false;
            cx.fheur_mono_valid = false;
        }
    }

    // Worker t's context, its tile directories sized on first use. Called by worker t only, so
    // the first use and every later one are on one thread.
    Ctx& worker_ctx(std::size_t t) {
        Ctx& cx = ctx_[t];
        if (!cx.ready) init_ctx(cx);
        else maybe_recycle_scratch(cx);
        return cx;
    }
    // What the pool had done when the open phase began (worker_busy by worker).
    long long phase_pool_tasks0_ = 0, phase_pool_stolen0_ = 0;
    std::vector<double> phase_pool_busy0_;
    int skipped_ = 0;
    // Plan item 36: the pads on a net that are off the board, in net then pad order.
    std::vector<OffBoardPad> off_board_pads_;
    std::vector<PadPlace> pad_place_;  // per Board::pads element
    std::chrono::steady_clock::time_point deadline_{};
    std::chrono::steady_clock::time_point final_deadline_{};
    bool has_deadline_ = false;
    bool prepare_stopped_early_ = false;
    mutable std::atomic<bool> final_deadline_hit_{false};
    mutable std::atomic<bool> soft_deadline_hit_{false};
    mutable std::mutex time_limit_phase_mu_;
    std::string current_phase_name_;
    mutable std::string time_limit_phase_;

    void init_deadline(std::chrono::steady_clock::time_point t0) {
        if (opt_.time_limit_s > 0.0) {
            has_deadline_ = true;
            const auto start = opt_.time_limit_start ? *opt_.time_limit_start : t0;
            const double clamped_s = std::min(opt_.time_limit_s, 1e9);
            const auto budget = std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                std::chrono::duration<double>(clamped_s));
            final_deadline_ = start + budget;
            deadline_ = final_deadline_;
        }
    }

    bool deadline_expired() const {
        if (!has_deadline_) return false;
        const auto now = profile_now();
        if (now <= deadline_) return false;
        stopped_early_.store(true, std::memory_order_relaxed);
        if (now > final_deadline_) {
            if (!final_deadline_hit_.exchange(true, std::memory_order_acq_rel)) {
                std::lock_guard<std::mutex> lk(time_limit_phase_mu_);
                time_limit_phase_ = current_phase_name_;
            }
        } else {
            if (!soft_deadline_hit_.exchange(true, std::memory_order_acq_rel)) {
                std::lock_guard<std::mutex> lk(time_limit_phase_mu_);
                if (time_limit_phase_.empty()) time_limit_phase_ = current_phase_name_;
            }
        }
        return true;
    }

    void export_unprepared_result(RouteResult& res);

    // ------------------------------------------------------------ profile
    // Work outside the A* loop, counted and timed on the routing thread (RouteResult::work).
    // Only the outermost of nested calls counts, so conflict_counts' own calls to
    // conflicts() are not counted (or timed) twice.
    struct Timed {
        long long& calls;
        double& seconds;
        int& depth;
        bool outer;
        std::chrono::steady_clock::time_point t0{};
        Timed(long long& c, double& s, int& d) : calls(c), seconds(s), depth(d), outer(d++ == 0) {
            if (outer) {
                ++calls;
                t0 = std::chrono::steady_clock::now();
            }
        }
        ~Timed() {
            if (outer) seconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            --depth;
        }
        Timed(const Timed&) = delete;
        Timed& operator=(const Timed&) = delete;
    };
    long long stamps_ = 0;
    // Counts every change to the occupancy maps (stamp_net). What a context remembers of them
    // (Ctx::occ_memo) holds while this stands still. Routing thread only, as the maps are.
    long long map_epoch_ = 0;
    // Plan item 79 (Step MC7): increments whenever any occupancy or history cell decreases
    // (any net rip-up or history reduction). Unchanged while copper/costs only tighten.
    uint64_t monotonic_reset_gen_ = 0;
    double stamp_seconds_ = 0;
    int stamp_depth_ = 0;
    mutable long long conflict_calls_ = 0;
    mutable double conflict_seconds_ = 0;
    mutable int conflict_depth_ = 0;

    // Phases (RouteResult::phases): phase(name) closes the open phase and opens the next. The
    // work of a phase is the difference of the summed thread counters at its two boundaries,
    // so the phases add up to the totals by construction. Called on the routing thread
    // between batches only, while no worker runs.
    struct WorkSnap {
        long long expansions = 0, searches = 0, coarse = 0;
        SearchRepeats rep;
    };
    WorkSnap work_now() const {
        WorkSnap w;
        for (const auto& c : ctx_) {
            w.expansions += c.expansions + c.coarse_expansions;
            w.searches += c.searches + c.corridor_searches;
            w.coarse += c.coarse_expansions;
            w.rep += c.rep;
        }
        return w;
    }
    std::vector<PhaseProfile> phases_;
    PhaseProfile phase_open_;  // the open phase; its parallel counts accumulate as it runs
    bool phase_is_open_ = false;
    WorkSnap phase_w0_;
    std::chrono::steady_clock::time_point phase_t0_{};
    int phase_index_ = 0;  // index phases_ will give the open phase (SearchRec::phase)

    void phase(const std::string& next);
    friend class ConflictReplay;
    class AiRouteTrace* ai_trace_ = nullptr;
    friend struct ConflictReplayTest;
    friend struct PhaseProfileTest;
    friend struct ViaMinimizationTest;
    friend struct TableBoundsTest;

    // Shared read-only from pool dispatch through join. Single-cell classes already
    // have count_/count_m_ and static_cell_ and need no additional table.
    struct WaveClass {
        std::vector<uint16_t> occupancy;
        std::vector<int32_t> blocker;
    };
    std::vector<WaveClass> wave_classes_;
    std::vector<std::array<const WaveClass*, 2>> wave_class_of_;
    void build_wave_classes(const std::vector<int>& nets);
    bool distance_bound_active_ = false;
    std::vector<double> static_distances(Ctx& cx, int net);
    void finish_bounds();
    void close_phase_profile();
    std::chrono::steady_clock::time_point profile_now() const {
        return opt_.profile_clock ? opt_.profile_clock() : std::chrono::steady_clock::now();
    }
    void notify_watchdog_commit(int net) const;
    void maybe_checkpoint(const std::string& stage, int pass);

    // Close the last phase and copy the profile into the result.
    void finish_profile(RouteResult& res);

    std::size_t idx(int l, int x, int y) const { return (static_cast<std::size_t>(l) * ny_ + y) * nx_ + x; }
    // Node index to (layer, x, y) without division (detail::FastDiv; plan item 8).
    int node_l(int n) const { return static_cast<int>(div_y_.div(div_x_.div(static_cast<uint32_t>(n)))); }
    int node_y(int n) const {
        const uint32_t q = div_x_.div(static_cast<uint32_t>(n));
        return static_cast<int>(q - div_y_.div(q) * static_cast<uint32_t>(ny_));
    }
    int node_x(int n) const {
        const uint32_t u = static_cast<uint32_t>(n);
        return static_cast<int>(u - div_x_.div(u) * static_cast<uint32_t>(nx_));
    }
    void decode(int n, int& l, int& x, int& y) const {
        const uint32_t u = static_cast<uint32_t>(n);
        const uint32_t q = div_x_.div(u), r = div_y_.div(q);
        x = static_cast<int>(u - q * static_cast<uint32_t>(nx_));
        y = static_cast<int>(q - r * static_cast<uint32_t>(ny_));
        l = static_cast<int>(r);
    }
    Vec2 center(int x, int y) const { return {origin_.x + x * g_, origin_.y + y * g_}; }
    int to_cx(double x) const { return detail::floor_to_cell((x - origin_.x) / g_ + 0.5); }
    int to_cy(double y) const { return detail::floor_to_cell((y - origin_.y) / g_ + 0.5); }

    void note(RouteResult& r, const std::string& s) {
        r.notes.push_back(s);
        if (opt_.verbose && opt_.log) opt_.log(s);
        if (opt_.live_view && !spec_master_) live_log(s);
    }
    void log(const std::string& s) {
        if (opt_.verbose && opt_.log) opt_.log(s);
        if (opt_.live_view && !spec_master_) live_log(s);
    }

    // ---------------------------------------------------------------- planning
    void apply_power_planes(RouteResult& res);
    void apply_obstacle_zones();
    void apply_current_sizing();
    void finalize_power_plane_report(RouteResult& res);
    void plan_nets();

    // A skipped net with planes: pads with no copper on a plane layer of the net need a via
    // into the pour. Such a net is routed as independent pad-to-plane stubs.
    void plan_fanout(int net, NetPlan& p) const;

    void choose_grid(RouteResult& res);
    void choose_grid_dimensions(RouteResult& res);
    void init_net_disks(NetPlan& p);

    // Offset (mod g) that puts the most routable pad centres on grid points.
    Vec2 best_offset(double g, int* score = nullptr) const;

    // Pick a pitch <= `target` that aligns with common placement grids (inch or mm).
    double choose_aligned_pitch(double target, Vec2& off) const;

    // ---------------------------------------------------------- static map
    void mark(std::size_t i, int net);

    // Cells closer than r to the shape are owned/blocked; cells closer than r + m are "near"
    // (segments leaving them may clip the obstacle, so edges there are checked exactly).
    void stamp_static_shape(const Shape& s, int layer, double r, int net);

    // Distance from an obstacle within which wider-class tracks are checked exactly: beyond
    // it, every cell of their padded disk (radius e + 2m) is at least r from the obstacle,
    // so the disk check can't reject what the exact check would accept.
    double wide_band(double r) const { return !has_wide_ ? r + m_ : std::max(r + m_, r + e_max_ + 2 * m_ + 1e-6); }

    // Track-only blocking (wire keepouts): through vias may still pass these cells.
    void stamp_wire_block(const Shape& s, int layer, double r);

    static constexpr int32_t kUnknown = std::numeric_limits<int32_t>::min();

    // Exact static clearance of the grid edge n -> n+dir for default-class nets:
    // kFree, the single net whose copper it may touch, or kBlocked.
    int32_t edge_blocker(Ctx& cx, int n, int d);
    // Thread-safe variant for parallel A* workers using worker-local QueryScratch & counters.
    int32_t edge_blocker_ro(detail::QueryScratch& qs, int n, int d, long long& lookups, long long& misses);

    // Plan item 10. class_edge_ok is exact_ok for the grid edge n -> n+dir of a net outside the
    // default class (narrow: at its neck-down width), remembered per exact class.
    // class_disk_ok is static_and_wire_ok for the net's track disk (narrow: its neck disk) at a
    // cell, remembered per disk class. exact_blocker is what both exact tests compute.
    int32_t exact_blocker(Ctx& cx, int layer, Vec2 a, Vec2 b, double w, double c) const;
    bool class_edge_ok(Ctx& cx, int net, int n, int d, bool narrow) const;
    bool class_disk_ok(Ctx& cx, int net, int l, int x, int y, bool narrow) const;
    int32_t disk_blocker(int l, int x, int y, const DiskSpans& disk) const;
    // The kept answer of disk class k at a cell, made if not yet asked.
    int32_t disk_value(Ctx& cx, int k, int l, int x, int y) const;
    // occupancy() of a padded disk at a cell, remembered in the context (which: 0 the track
    // disk, 1 the neck disk).
    int class_occupancy(Ctx& cx, int net, int l, int x, int y, int which, bool narrow) const;
    // The three tests are asked at every move of a class net, so the answer already kept is
    // read in the search's loop itself (the *_kept functions, in router_search.cpp) and only a
    // first asking, or the self-check, comes to the functions above.
    // begin_class_memo: called at the start of every search of a net that takes the general
    // loop; sizes the context's occupancy tables and starts a new generation when needed.
    void begin_class_memo(Ctx& cx, int net) const;

    void build_class_tests();
    void build_static();

    // Farthest a change to one net's copper can move another net's conflict count: its stamp
    // (with the margin and via padding) plus the widest disk any net checks itself with.
    void compute_reach();

    // One cache slot (8 directions) per near node, allocated up front so concurrent searches
    // only ever touch existing atomics.
    void allocate_edge_cache();
#ifdef KR_PERSISTENT_RT
    std::shared_ptr<LiveRayTiles> ray_tiles_;
    void init_ray_tiles();
    void query_ray_tile(int n);
    void stop_ray_worker();
    void run_ray_worker();
    void gather_ray_tile(int n, uint32_t& count);
    void publish_ray_batch(uint32_t count);
#endif

    void stamp_no_via(const Shape& s, double r, ViaClass* mask_class = nullptr, int owner = -1);

    // Exact static clearance of a via centred at `pos` (kFree, owning net, or kBlocked).
    double via_exact_reach(double diameter, double drill, double clearance) const;
    int32_t exact_via_blocker_at(detail::QueryScratch& qs, Vec2 pos, double diameter, double drill, double clearance,
                                 double exact_reach) const;
    bool via_static_ok(int net, int x, int y) const;
    bool local_layer_escapes(detail::QueryScratch& qs, int net, int layer, double w, bool allow_exact_via,
                             int main_via_limit, double vreach, double margin_um,
                             const std::vector<std::pair<int, int>>& seeds, int tx0, int ty0, int tx1, int ty1,
                             std::size_t cap, std::vector<uint32_t>& seen, uint32_t& gen,
                             std::vector<std::pair<int, int>>* pocket_out) const;
    bool find_boxed_pad_pocket(detail::QueryScratch& qs, int net, std::size_t k, bool allow_exact_via,
                               int main_via_limit, double vreach, double margin_um, double area_um2,
                               std::vector<uint32_t>& seen, uint32_t& gen, std::vector<std::pair<int, int>>& pocket,
                               double& width) const;
    void mark_boxed_via_sites();
    void mark_fine_pitch_via_sites();

    void build_via_classes();
    void build_stamp_tables();

    // Exact clearance of a point (or segment if a != b) of net `net` on `layer`.
    bool exact_ok(Ctx& cx, int net, int layer, Vec2 a, Vec2 b, double width = -1) const;
    // Read-only legality checks for plan item 33 count 2 (--count-target-failures): never mutate
    // search state, caches or counters, so switching the option on leaves routes identical.
    bool exact_ok_ro(detail::QueryScratch& qs, int net, int layer, Vec2 a, Vec2 b, double width) const;
    bool edge_ok_ro(detail::QueryScratch& qs, int net, int n, int d) const;
    bool via_ok_ro(const Ctx& cx, int net, int x, int y) const;
    void record_target_failure(Ctx& cx, int net, int rx0, int ry0, int rx1, int ry1, long long search_exp) const;
    void build_corridor_pad_disks();
    detail::Footprint2D marked_corridor_footprint(const Ctx& cx, int rx0, int ry0, int rx1, int ry1,
                                                  const std::vector<int>& hw) const;
    void record_failed_coarse_corridor(Ctx& cx, int net, long long coarse_exp) const;
    void record_corridor_search(Ctx& cx, int net, const std::vector<int>& sources, const std::vector<int>& path, bool found,
                                int rx0, int ry0, int rx1, int ry1, long long total_exp) const;
    void merge_corridor_batch();
    void finish_corridor_pass();

    // ------------------------------------------------------------ escape planner
    // Fine-pitch parts (pins too close for a track to pass between them) lose pins in the
    // congestion around them: each pin's way out is taken before it routes. Before routing,
    // every such pin gets an escape: a straight stub to a via, alternately outward and inward
    // (under the body) along the pins' row so neighbouring vias never sit side by side, each
    // checked exactly against the board and the escapes already placed. While routing the
    // escapes are existing copper of their nets (other nets keep clear; their own net may
    // use them), and the via and stub join the pad's terminals, so the pin can be reached on
    // any layer. Afterwards an escape is kept only if a connection ended on it.
    struct Escape {
        int net = -1, k = -1;        // net, and the pad's index within the net
        int layer = 0;               // the pad's layer
        Vec2 from, to;               // pad centre, via centre
        std::vector<Vec2> pts;       // the stub: pad centre, an optional knee, via centre
        std::vector<std::pair<int, int>> cells;  // grid cells of the stub after the pad's, ending at the via
        double width = 0, dia = 0, drill = 0;  // dia == 0 for a same-face pad access stub
        int px = 0, py = 0;          // the pad's grid cell
        std::vector<int> nodes;      // terminal nodes added for it (not the pad's own)
        bool used = false;
        // Step R6 (plan item 55, --escape-lanes): optional directional escape lane segment on
        // a target signal layer beyond the dogbone via, plus region attribution.
        int lane_layer = -1;
        std::vector<Vec2> lane_pts;
        std::vector<std::pair<int, int>> lane_cells;
        std::vector<int> lane_nodes;
        bool is_lane = false;
        bool lane_used_via = false;
        std::string lane_part;
    };
    std::vector<Escape> escapes_;
    // Sorted nodes beside each net's proposed BGA lanes. Empty without soft lanes.
    std::vector<std::vector<int>> escape_fringe_;
    std::size_t base_wires_ = 0, base_vias_ = 0;
    static constexpr std::size_t kEscapeMinPads = 8;  // parts with fewer pins are left alone
    static constexpr int kEscapeTries = 6;            // extra grid steps tried per side
    static constexpr int kEscapeJog = 3;              // sideways cells a dog-leg escape may take

    bool escape_clear(const Escape& c) const;

    void plan_escapes(RouteResult& res);
    void reserve_bga_power(RouteResult& res);
    void plan_directional_escapes(RouteResult& res);
    void plan_qfn_underpad_escapes(RouteResult& res);
    bool plan_graphic_access();
    bool plan_boxed_pad_access();
    bool plan_no_terminal_pad_access();

    // The escape's via (every layer) and stub (its pad's layer) as extra terminals of its pad.
    void add_escape_terms(Ctx& cx, Escape& e, NetPlan& p, std::vector<int>& out);

    // Keep the escapes a connection ended on, as routed copper of their nets; drop the rest
    // (they only ever kept other nets clear) and give the board back its own copper.
    void collect_used_escapes(RouteResult& res, int* via_escapes_out = nullptr, int* used_vias_out = nullptr,
                              int* used_stubs_out = nullptr, int* pad_stubs_out = nullptr,
                              std::vector<uint8_t>* used_flags = nullptr,
                              std::vector<uint8_t>* lane_via_flags = nullptr) const;
    void finish_escapes(RouteResult& res);
    void finalize_escape_lanes_report(RouteResult& res);
    void widen_kept_pass(RouteResult& res);

    void build_terminals(RouteResult& res);
    std::string terminal_blocker(Ctx& cx, int net, const Pad& pad, double width) const;

    // ------------------------------------------------------------ incremental routing
    // (router_incremental.cpp)
    bool inc_ = false;                     // existing copper joins pads (RouterOptions::incremental)
    detail::ExistingCopper existing_;      // over the board as given (indices into its wiring)
    std::vector<FixedVia> existing_vias_;  // the board's vias as given (existing_.via_* index them)
    // Decide incremental routing, analyse the existing copper and remove what is dropped
    // (reroute_nets, drop_dangling) from the working board. After plan_nets, before the grid.
    void plan_existing(RouteResult& res);
    // Give each group of existing copper its terminals (on its first pad), and count the
    // connections it makes. After a net's own pad terms are built.
    // Plan item 1101: forbid drilling a through-via inside an SMD pad when --allow-partial-vias
    // and explicit via-in-pad policies are off, either globally under --minimize-vias or by default
    // on boards with hybrid SMD+PTH footprints (or nets with overlapping SMD+PTH pad clusters).
    bool pad_forbids_via(const StaticItem& it) const {
        if (it.kind != StaticItem::Kind::Pad || it.multilayer) return false;
        if (opt_.allow_partial_vias || b_.via_span_rules.via_in_pad.active()) return false;
        if (opt_.minimize_vias) return true;
        if (board_has_hybrid_pad_cluster_ && it.net >= 0 &&
            static_cast<std::size_t>(it.net) < plans_.size() &&
            plans_[static_cast<std::size_t>(it.net)].is_mixed_smd_pth)
            return true;
        return false;
    }
    bool is_pad_layer_bridge(int net, int n1, int n2) const {
        const NetPlan& p = plans_[static_cast<std::size_t>(net)];
        if (p.tht_bridges.empty()) return false;
        int l1, x1, y1, l2, x2, y2;
        decode(n1, l1, x1, y1);
        decode(n2, l2, x2, y2);
        if (l1 == l2 || x1 != x2 || y1 != y2) return false;
        if (l1 < 0 || l2 < 0 || l1 >= 32 || l2 >= 32) return false;
        const uint32_t m = p.tht_bridge_mask(static_cast<std::size_t>(y1) * static_cast<std::size_t>(nx_) +
                                             static_cast<std::size_t>(x1));
        return (m & (1u << l1)) != 0u && (m & (1u << l2)) != 0u;
    }
    bool is_real_via_step(int net, int a, int b) const {
        return node_l(a) != node_l(b) && !is_pad_layer_bridge(net, a, b);
    }
    void add_pad_overlap_groups(int net);
    void add_existing_terms(Ctx& cx, int net);
    // A net's routed connections when `connected` pads (per net pad) are in the tree: pads less
    // the parts they form, a group of existing copper being one part. Empty = none connected.
    int routed_count(int net, const std::vector<uint8_t>& connected) const;
    // Existing copper that breaks a clearance rule, by the board's own rules (no margin).
    void report_existing(RouteResult& res);

    void allocate();

    void init_ctx(Ctx& cx) const;

    // ------------------------------------------------------- legality / cost
    bool static_ok(int net, int l, int x, int y, const DiskSpans& disk) const;
    bool static_and_wire_ok(int net, int l, int x, int y, const DiskSpans& disk) const;

    int occupancy(int l, int x, int y, const DiskSpans& disk) const;

    template <class Exact, class Margin>
    void visit_stamp_state(int net, const NetState& st, Exact&& exact, Margin&& margin) const {
        const NetPlan& p = plans_[static_cast<std::size_t>(net)];
        auto apply_track = [&](const std::vector<StampRow>& rows, bool flip_x, bool flip_y, std::size_t loff,
                               int x, int y, bool interior) {
            for (const auto& r : rows) {
                const int yy = flip_y ? (y - r.dy) : (y + r.dy);
                if (!interior && (yy < 0 || yy >= ny_)) continue;
                const std::size_t row_c = static_cast<std::size_t>(yy) * nx_;
                const std::size_t row_i = loff + row_c;
                const int m0 = flip_x ? -r.m1 : r.m0;
                const int m1 = flip_x ? -r.m0 : r.m1;
                auto run = [&](int dx_lo, int dx_hi, bool ex) {
                    const int x0 = interior ? (x + dx_lo) : std::max(0, x + dx_lo);
                    const int x1 = interior ? (x + dx_hi) : std::min(nx_ - 1, x + dx_hi);
                    for (int xx = x0; xx <= x1; ++xx) {
                        const std::size_t cc = row_c + static_cast<std::size_t>(xx);
                        if (ex) exact(row_i + static_cast<std::size_t>(xx), cc, xx, yy);
                        else margin(row_i + static_cast<std::size_t>(xx), cc, xx, yy);
                    }
                };
                if (r.e0 <= r.e1) {
                    const int e0 = flip_x ? -r.e1 : r.e0;
                    const int e1 = flip_x ? -r.e0 : r.e1;
                    if (m0 < e0) run(m0, e0 - 1, false);
                    run(e0, e1, true);
                    if (e1 < m1) run(e1 + 1, m1, false);
                } else {
                    run(m0, m1, false);
                }
            }
        };
        auto apply_via_span = [&](const std::vector<StampRow>& rows, int x, int y, int lo, int hi, bool interior) {
            for (const auto& r : rows) {
                const int yy = y + r.dy;
                if (!interior && (yy < 0 || yy >= ny_)) continue;
                const std::size_t row_c = static_cast<std::size_t>(yy) * nx_;
                auto run = [&](int dx_lo, int dx_hi, bool ex) {
                    const int x0 = interior ? (x + dx_lo) : std::max(0, x + dx_lo);
                    const int x1 = interior ? (x + dx_hi) : std::min(nx_ - 1, x + dx_hi);
                    if (x0 > x1) return;
                    for (int ll = lo; ll <= hi; ++ll) {
                        const std::size_t row_i = static_cast<std::size_t>(ll) * layer_cells_ + row_c;
                        for (int xx = x0; xx <= x1; ++xx) {
                            const std::size_t cc = row_c + static_cast<std::size_t>(xx);
                            if (ex) exact(row_i + static_cast<std::size_t>(xx), cc, xx, yy);
                            else margin(row_i + static_cast<std::size_t>(xx), cc, xx, yy);
                        }
                    }
                };
                if (r.e0 <= r.e1) {
                    if (r.m0 < r.e0) run(r.m0, r.e0 - 1, false);
                    run(r.e0, r.e1, true);
                    if (r.e1 < r.m1) run(r.e1 + 1, r.m1, false);
                } else {
                    run(r.m0, r.m1, false);
                }
            }
        };
        static constexpr int kCanonShape[9] = {
            TrackStampClass::kDiag,  TrackStampClass::kVert,  TrackStampClass::kDiag,
            TrackStampClass::kHoriz, TrackStampClass::kZero,  TrackStampClass::kHoriz,
            TrackStampClass::kDiag,  TrackStampClass::kVert,  TrackStampClass::kDiag,
        };
        static constexpr bool kFlipX[9] = {true, false, false, true, false, false, true, false, false};
        static constexpr bool kFlipY[9] = {true, true, true, false, false, false, false, false, false};
        const TrackStampClass& tc_wide = track_stamp_classes_[static_cast<std::size_t>(p.track_stamp_class)];
        const TrackStampClass& tc_neck = track_stamp_classes_[static_cast<std::size_t>(p.neck_stamp_class)];
        const ViaStampClass* vc = p.via_stamp_class >= 0 ? &via_stamp_classes_[static_cast<std::size_t>(p.via_stamp_class)] : nullptr;
        for (const auto& c : st.conns) {
            const std::size_t sz = c.nodes.size();
            for (std::size_t k = 0; k < sz; ++k) {
                const int n = c.nodes[k];
                int l, x, y;
                decode(n, l, x, y);
                int nn = k + 1 < sz ? c.nodes[k + 1] : n;
                int l2 = l, x2 = x, y2 = y;
                if (nn != n) decode(nn, l2, x2, y2);
                if (l2 != l) {
                    if (!is_pad_layer_bridge(net, n, nn)) {
                        if (partial_vias_active_) {
                            int lo = 0, hi = nl_ - 1;
                            const ViaStampClass* pvc = partial_via_stamp_for_conn(net, c, k, l, l2, lo, hi);
                            if (pvc) {
                                const bool interior = x >= pvc->reach && x < nx_ - pvc->reach && y >= pvc->reach && y < ny_ - pvc->reach;
                                apply_via_span(pvc->rows, x, y, lo, hi, interior);
                            }
                            if (is_stack_mid(c, k)) continue;  // intermediate micro-via stack landing has no planar track
                        } else if (vc) {
                            const bool interior = x >= vc->reach && x < nx_ - vc->reach && y >= vc->reach && y < ny_ - vc->reach;
                            apply_via_span(vc->rows, x, y, 0, nl_ - 1, interior);
                        }
                    }
                    nn = n;
                    x2 = x;
                    y2 = y;
                }
                const bool narrow = c.narrow[k] || (k + 1 < sz && nn != n && c.narrow[k + 1]);
                const TrackStampClass& tc = narrow ? tc_neck : tc_wide;
                if (static_cast<unsigned>(x2 - x + 1) > 2u || static_cast<unsigned>(y2 - y + 1) > 2u) {
                    const double rs = (narrow ? p.stamp_r_neck : p.stamp_r) / g_;
                    stamp_segment_by_distance(l, x, y, x2, y2, rs, 0.0,
                                              [&](std::size_t i, std::size_t cc, int xx, int yy, bool ex) {
                                                  if (ex) exact(i, cc, xx, yy);
                                                  else margin(i, cc, xx, yy);
                                              });
                    continue;
                }
                const int s = (y2 - y + 1) * 3 + (x2 - x + 1);
                const std::size_t loff = static_cast<std::size_t>(l) * layer_cells_;
                const bool interior = x >= tc.reach && x < nx_ - tc.reach && y >= tc.reach && y < ny_ - tc.reach;
                apply_track(tc.rows[static_cast<std::size_t>(kCanonShape[s])], kFlipX[s], kFlipY[s], loff, x, y, interior);
            }
        }
    }

    // Plan item 64: zero-memory own-stamp subtraction for true Jacobi wide-batch routing.
    void mark_own_stamp(Ctx& cx, int net, const NetState& st) const {
        if (st.conns.empty()) {
            cx.own_stamp_on = false;
            return;
        }
        if (cx.nodes.is_flat()) {
            NodeRec* const nflat = cx.nodes.flat_data();
            SiteRec* const sflat = cx.sites.flat_data();
            auto mark_exact = [&](std::size_t i, std::size_t c, int, int) {
                uint8_t& fl = nflat[i].flags;
                if (!(fl & (kFlagOwnExact | kFlagOwnMargin))) cx.marked_own_nodes.push_back(i);
                fl |= static_cast<uint8_t>(kFlagOwnExact | kFlagOwnMargin);
                uint8_t& os = sflat[c].own_stamp;
                if (!(os & 3u)) cx.marked_own_stamp_sites.push_back(c);
                os |= 3u;
            };
            auto mark_margin = [&](std::size_t i, std::size_t c, int, int) {
                uint8_t& fl = nflat[i].flags;
                if (!(fl & (kFlagOwnExact | kFlagOwnMargin))) cx.marked_own_nodes.push_back(i);
                fl |= kFlagOwnMargin;
                uint8_t& os = sflat[c].own_stamp;
                if (!(os & 3u)) cx.marked_own_stamp_sites.push_back(c);
                os |= 2u;
            };
            visit_stamp_state(net, st, mark_exact, mark_margin);
        } else {
            auto mark_exact = [&](std::size_t i, std::size_t c, int xx, int yy) {
                uint8_t& fl = cx.nodes.mut_idx(i).flags;
                if (!(fl & (kFlagOwnExact | kFlagOwnMargin))) cx.marked_own_nodes.push_back(i);
                fl |= static_cast<uint8_t>(kFlagOwnExact | kFlagOwnMargin);
                uint8_t& os = cx.sites.mut(xx, yy).own_stamp;
                if (!(os & 3u)) cx.marked_own_stamp_sites.push_back(c);
                os |= 3u;
            };
            auto mark_margin = [&](std::size_t i, std::size_t c, int xx, int yy) {
                uint8_t& fl = cx.nodes.mut_idx(i).flags;
                if (!(fl & (kFlagOwnExact | kFlagOwnMargin))) cx.marked_own_nodes.push_back(i);
                fl |= kFlagOwnMargin;
                uint8_t& os = cx.sites.mut(xx, yy).own_stamp;
                if (!(os & 3u)) cx.marked_own_stamp_sites.push_back(c);
                os |= 2u;
            };
            visit_stamp_state(net, st, mark_exact, mark_margin);
        }
        cx.own_stamp_on = true;
    }
    static void clear_own_stamp(Ctx& cx) {
        if (!cx.own_stamp_on) return;
        const uint8_t clr = static_cast<uint8_t>(~(kFlagOwnExact | kFlagOwnMargin));
        const uint8_t clr_s = static_cast<uint8_t>(~3u);
        if (cx.nodes.is_flat()) {
            NodeRec* const nflat = cx.nodes.flat_data();
            for (std::size_t i : cx.marked_own_nodes) nflat[i].flags &= clr;
            SiteRec* const sflat = cx.sites.flat_data();
            for (std::size_t c : cx.marked_own_stamp_sites) sflat[c].own_stamp &= clr_s;
        } else {
            for (std::size_t i : cx.marked_own_nodes)
                if (NodeRec* nr = cx.nodes.try_get_mut_idx(i)) nr->flags &= clr;
            for (std::size_t c : cx.marked_own_stamp_sites)
                if (SiteRec* sr = cx.sites.try_get_mut_idx(c)) sr->own_stamp &= clr_s;
        }
        cx.marked_own_nodes.clear();
        cx.marked_own_stamp_sites.clear();
        cx.own_stamp_on = false;
    }
    bool is_hard(const Ctx& cx) const { return cx.ov ? cx.ov->hard : hard_; }
    bool is_exact_hard(const Ctx& cx) const { return !cx.ov && exact_hard_; }
    float cur_pres(const Ctx& cx) const { return cx.ov ? cx.ov->pres : pres_; }
    bool is_penalised(const Ctx& cx) const { return cx.ov ? cx.ov->penalised : penalised_; }
    double cur_via_cost(const Ctx& cx) const { return (cx.ov && cx.ov->via_cost >= 0.0) ? cx.ov->via_cost : via_cost_; }
    bool use_margin(const Ctx& cx) const { return (is_hard(cx) && !is_exact_hard(cx)) || soft_margin_on_; }
    int ov_delta_exact(const Ctx& cx, std::size_t i, const NodeRec& nr) const {
        if (!(nr.flags & kFlagOvDirty)) return 0;
        if (nr.pad_ != 0xFF) return static_cast<int>(nr.pad_ & 0x0Fu) - 7;
        return cx.ov->spill.at(i).first;
    }
    int ov_delta_margin(const Ctx& cx, std::size_t i, const NodeRec& nr) const {
        if (!(nr.flags & kFlagOvDirty)) return 0;
        if (nr.pad_ != 0xFF) return static_cast<int>(nr.pad_ >> 4) - 7;
        return cx.ov->spill.at(i).second;
    }
    int ov_delta_exact(const Ctx& cx, std::size_t i) const { return ov_delta_exact(cx, i, cx.nodes.get_idx(i)); }
    int ov_delta_margin(const Ctx& cx, std::size_t i) const { return ov_delta_margin(cx, i, cx.nodes.get_idx(i)); }
    const NetState& state_of(const Ctx* cx, int net) const {
        const std::size_t u = static_cast<std::size_t>(net);
        if (cx && cx->ov) {
            const int32_t s = cx->ov->slot[u];
            if (s >= 0) return cx->ov->nets[static_cast<std::size_t>(s)].st;
        }
        return states_[u];
    }
    const NetState& state_of(const Ctx& cx, int net) const { return state_of(&cx, net); }
    NetState& state_mut(Ctx& cx, int net) {
        if (cx.ov) {
            bool created = false;
            RepairOverlay::OvNet& entry = cx.ov->ensure(net, states_, net_box_, net_stamped_, &created);
            if (created && entry.stamped != 0) build_exact_items_state(net, entry.st, entry.exact_items);
            return entry.st;
        }
        return states_[static_cast<std::size_t>(net)];
    }
    uint8_t stamped_of(const Ctx* cx, int net) const {
        const std::size_t u = static_cast<std::size_t>(net);
        if (cx && cx->ov) {
            const int32_t s = cx->ov->slot[u];
            if (s >= 0) return cx->ov->nets[static_cast<std::size_t>(s)].stamped;
        }
        return net_stamped_[u];
    }
    const std::array<int, 4>& net_box_of(const Ctx* cx, int net) const {
        const std::size_t u = static_cast<std::size_t>(net);
        if (cx && cx->ov) {
            const int32_t s = cx->ov->slot[u];
            if (s >= 0) return cx->ov->nets[static_cast<std::size_t>(s)].box;
        }
        return net_box_[u];
    }
    static void ov_add_node_delta(Ctx& cx, RepairOverlay& ov, std::size_t i, int de, int dm) {
        if (de < 0 || dm < 0) ++ov.monotonic_reset_gen;
        NodeRec& nr = cx.nodes.mut_idx(i);
        if (!(nr.flags & kFlagOvDirty)) {
            nr.flags |= kFlagOvDirty;
            ov.touched_nodes.push_back(i);
            nr.pad_ = static_cast<uint8_t>(((dm + 7) << 4) | (de + 7));
        } else if (nr.pad_ == 0xFF) {
            auto& sp = ov.spill[i];
            sp.first = static_cast<int16_t>(sp.first + de);
            sp.second = static_cast<int16_t>(sp.second + dm);
        } else {
            const int ne = (static_cast<int>(nr.pad_ & 0x0Fu) - 7) + de;
            const int nm = (static_cast<int>(nr.pad_ >> 4) - 7) + dm;
            if (ne >= -7 && ne <= 7 && nm >= -7 && nm <= 7) {
                nr.pad_ = static_cast<uint8_t>(((nm + 7) << 4) | (ne + 7));
            } else {
                nr.pad_ = 0xFF;
                ov.spill[i] = {static_cast<int16_t>(ne), static_cast<int16_t>(nm)};
            }
        }
    }
    static void ov_touch_site_blk(Ctx& cx, RepairOverlay& ov, std::size_t c, std::size_t b) {
        SiteRec& sr = cx.sites.mut_idx(c);
        if (!(sr.own_stamp & kSiteOvDirty)) {
            sr.own_stamp |= kSiteOvDirty;
            ov.touched_sites.push_back(c);
        }
        if (!ov.blk_dirty[b]) {
            ov.blk_dirty[b] = 1;
            ov.touched_blks.push_back(b);
        }
    }
    static void ov_clear(Ctx& cx, RepairOverlay& ov) {
        const uint8_t clr_n = static_cast<uint8_t>(~kFlagOvDirty);
        const uint8_t clr_s = static_cast<uint8_t>(~kSiteOvDirty);
        if (cx.nodes.is_flat()) {
            NodeRec* const nflat = cx.nodes.flat_data();
            for (std::size_t i : ov.touched_nodes) {
                nflat[i].flags &= clr_n;
                nflat[i].pad_ = 0;
            }
            SiteRec* const sflat = cx.sites.flat_data();
            for (std::size_t c : ov.touched_sites) sflat[c].own_stamp &= clr_s;
        } else {
            for (std::size_t i : ov.touched_nodes) {
                if (NodeRec* nr = cx.nodes.try_get_mut_idx(i)) {
                    nr->flags &= clr_n;
                    nr->pad_ = 0;
                }
            }
            for (std::size_t c : ov.touched_sites)
                if (SiteRec* sr = cx.sites.try_get_mut_idx(c)) sr->own_stamp &= clr_s;
        }
        ov.touched_nodes.clear();
        ov.spill.clear();
        ov.touched_sites.clear();
        for (std::size_t b : ov.touched_blks) ov.blk_dirty[b] = 0;
        ov.touched_blks.clear();
        for (const auto& e : ov.nets) ov.slot[static_cast<std::size_t>(e.net)] = -1;
        ov.nets.clear();
        ov.undo.clear();
        ++ov.monotonic_reset_gen;
        cx.forbid_on = false;
        cx.hcache_valid = false;
        cx.heur_mono_valid = false;
        cx.fheur_mono_valid = false;
        cx.occ_epoch = -1;
    }
    template <bool Paged>
    int cell_occ_exact_ctx_t(const Ctx& cx, std::size_t i, [[maybe_unused]] int l, [[maybe_unused]] int x,
                             [[maybe_unused]] int y) const {
        int v = static_cast<int>(count_[i]);
        if ((!cx.own_stamp_on || v == 0) && !cx.ov) return v;
        const NodeRec& nr = [&]() -> const NodeRec& {
            if constexpr (Paged) return cx.nodes.get(l, x, y);
            else return cx.nodes.flat_data()[i];
        }();
        if (cx.own_stamp_on) v -= (nr.flags & kFlagOwnExact) ? 1 : 0;
        if (cx.ov && (nr.flags & kFlagOvDirty)) v += ov_delta_exact(cx, i, nr);
        return v;
    }
    template <bool Paged>
    int cell_occ_margin_ctx_t(const Ctx& cx, std::size_t i, [[maybe_unused]] int l, [[maybe_unused]] int x,
                              [[maybe_unused]] int y) const {
        int v = static_cast<int>(count_m_[i]);
        if ((!cx.own_stamp_on || v == 0) && !cx.ov) return v;
        const NodeRec& nr = [&]() -> const NodeRec& {
            if constexpr (Paged) return cx.nodes.get(l, x, y);
            else return cx.nodes.flat_data()[i];
        }();
        if (cx.own_stamp_on) v -= (nr.flags & kFlagOwnMargin) ? 1 : 0;
        if (cx.ov && (nr.flags & kFlagOvDirty)) v += ov_delta_margin(cx, i, nr);
        return v;
    }
    template <bool Paged>
    int cell_occ_ctx_t(const Ctx& cx, std::size_t i, int l, int x, int y) const {
        return use_margin(cx) ? cell_occ_margin_ctx_t<Paged>(cx, i, l, x, y)
                              : cell_occ_exact_ctx_t<Paged>(cx, i, l, x, y);
    }
    template <bool Paged>
    int site_occ_exact_ctx_t(const Ctx& cx, std::size_t c, int x, int y) const {
        int v = static_cast<int>(site_occ_[c]);
        if ((!cx.own_stamp_on || v == 0) && !cx.ov) return v;
        const uint8_t os = [&]() {
            if constexpr (Paged) return cx.sites.get(x, y).own_stamp;
            else return cx.sites.flat_data()[c].own_stamp;
        }();
        if (cx.ov && (os & kSiteOvDirty)) {
            v = 0;
            for (int ll = 0; ll < nl_; ++ll) {
                const std::size_t ii = static_cast<std::size_t>(ll) * layer_cells_ + c;
                const int lv = cell_occ_exact_ctx_t<Paged>(cx, ii, ll, x, y);
                if (lv > v) v = lv;
            }
            return v;
        }
        if (v > 0 && cx.own_stamp_on && (os & 1u)) {
            v = 0;
            for (int ll = 0; ll < nl_; ++ll) {
                const std::size_t ii = static_cast<std::size_t>(ll) * layer_cells_ + c;
                const uint8_t fl = [&]() {
                    if constexpr (Paged) return cx.nodes.get(ll, x, y).flags;
                    else return cx.nodes.flat_data()[ii].flags;
                }();
                const int lv = static_cast<int>(count_[ii]) - ((fl & kFlagOwnExact) ? 1 : 0);
                if (lv > v) v = lv;
            }
        }
        return v;
    }
    template <bool Paged>
    bool site_occ_margin_ctx_t(const Ctx& cx, std::size_t c, int x, int y) const {
        if (!cx.ov) {
            if (site_m_nz_[c] == 0) return false;
            if (!cx.own_stamp_on) return true;
            const uint8_t os = [&]() {
                if constexpr (Paged) return cx.sites.get(x, y).own_stamp;
                else return cx.sites.flat_data()[c].own_stamp;
            }();
            if (!(os & 2u)) return true;
            for (int ll = 0; ll < nl_; ++ll) {
                const std::size_t ii = static_cast<std::size_t>(ll) * layer_cells_ + c;
                const uint8_t fl = [&]() {
                    if constexpr (Paged) return cx.nodes.get(ll, x, y).flags;
                    else return cx.nodes.flat_data()[ii].flags;
                }();
                if (static_cast<int>(count_m_[ii]) - ((fl & kFlagOwnMargin) ? 1 : 0) > 0) return true;
            }
            return false;
        }
        const uint8_t os = [&]() {
            if constexpr (Paged) return cx.sites.get(x, y).own_stamp;
            else return cx.sites.flat_data()[c].own_stamp;
        }();
        if (os & kSiteOvDirty) {
            for (int ll = 0; ll < nl_; ++ll) {
                const std::size_t ii = static_cast<std::size_t>(ll) * layer_cells_ + c;
                if (cell_occ_margin_ctx_t<Paged>(cx, ii, ll, x, y) > 0) return true;
            }
            return false;
        }
        if (site_m_nz_[c] == 0) return false;
        if (!cx.own_stamp_on || !(os & 2u)) return true;
        for (int ll = 0; ll < nl_; ++ll) {
            const std::size_t ii = static_cast<std::size_t>(ll) * layer_cells_ + c;
            const uint8_t fl = [&]() {
                if constexpr (Paged) return cx.nodes.get(ll, x, y).flags;
                else return cx.nodes.flat_data()[ii].flags;
            }();
            if (static_cast<int>(count_m_[ii]) - ((fl & kFlagOwnMargin) ? 1 : 0) > 0) return true;
        }
        return false;
    }
    int cell_occ_ctx(const Ctx& cx, std::size_t i) const {
        return use_margin(cx) ? cell_occ_margin_ctx(cx, i) : cell_occ_exact_ctx(cx, i);
    }
    int cell_occ_ctx(const Ctx& cx, std::size_t i, int l, int x, int y) const {
        return use_margin(cx) ? cell_occ_margin_ctx(cx, i, l, x, y) : cell_occ_exact_ctx(cx, i, l, x, y);
    }
    int cell_occ_exact_ctx(const Ctx& cx, std::size_t i) const {
        int v = static_cast<int>(count_[i]);
        if ((!cx.own_stamp_on || v == 0) && !cx.ov) return v;
        const NodeRec& nr = cx.nodes.get_idx(i);
        if (cx.own_stamp_on) v -= (nr.flags & kFlagOwnExact) ? 1 : 0;
        if (cx.ov && (nr.flags & kFlagOvDirty)) v += ov_delta_exact(cx, i, nr);
        return v;
    }
    int cell_occ_exact_ctx(const Ctx& cx, std::size_t i, int l, int x, int y) const {
        int v = static_cast<int>(count_[i]);
        if ((!cx.own_stamp_on || v == 0) && !cx.ov) return v;
        const NodeRec& nr = cx.nodes.get(l, x, y);
        if (cx.own_stamp_on) v -= (nr.flags & kFlagOwnExact) ? 1 : 0;
        if (cx.ov && (nr.flags & kFlagOvDirty)) v += ov_delta_exact(cx, i, nr);
        return v;
    }
    int cell_occ_margin_ctx(const Ctx& cx, std::size_t i) const {
        int v = static_cast<int>(count_m_[i]);
        if ((!cx.own_stamp_on || v == 0) && !cx.ov) return v;
        const NodeRec& nr = cx.nodes.get_idx(i);
        if (cx.own_stamp_on) v -= (nr.flags & kFlagOwnMargin) ? 1 : 0;
        if (cx.ov && (nr.flags & kFlagOvDirty)) v += ov_delta_margin(cx, i, nr);
        return v;
    }
    int cell_occ_margin_ctx(const Ctx& cx, std::size_t i, int l, int x, int y) const {
        int v = static_cast<int>(count_m_[i]);
        if ((!cx.own_stamp_on || v == 0) && !cx.ov) return v;
        const NodeRec& nr = cx.nodes.get(l, x, y);
        if (cx.own_stamp_on) v -= (nr.flags & kFlagOwnMargin) ? 1 : 0;
        if (cx.ov && (nr.flags & kFlagOvDirty)) v += ov_delta_margin(cx, i, nr);
        return v;
    }
    int site_occ_exact_ctx(const Ctx& cx, std::size_t c, int x, int y) const {
        int v = static_cast<int>(site_occ_[c]);
        if ((!cx.own_stamp_on || v == 0) && !cx.ov) return v;
        const uint8_t os = cx.sites.get(x, y).own_stamp;
        if (cx.ov && (os & kSiteOvDirty)) {
            v = 0;
            for (int ll = 0; ll < nl_; ++ll) {
                const std::size_t ii = static_cast<std::size_t>(ll) * layer_cells_ + c;
                const int lv = cell_occ_exact_ctx(cx, ii, ll, x, y);
                if (lv > v) v = lv;
            }
            return v;
        }
        if (v > 0 && cx.own_stamp_on && (os & 1u)) {
            v = 0;
            for (int ll = 0; ll < nl_; ++ll) {
                const std::size_t ii = static_cast<std::size_t>(ll) * layer_cells_ + c;
                const int lv = static_cast<int>(count_[ii]) - ((cx.nodes.get(ll, x, y).flags & kFlagOwnExact) ? 1 : 0);
                if (lv > v) v = lv;
            }
        }
        return v;
    }
    int site_occ_exact_ctx(const Ctx& cx, std::size_t c) const {
        if (!cx.own_stamp_on && !cx.ov) return static_cast<int>(site_occ_[c]);
        int x, y;
        cx.sites.decode_2d(c, x, y);
        return site_occ_exact_ctx(cx, c, x, y);
    }
    bool site_occ_margin_ctx(const Ctx& cx, std::size_t c, int x, int y) const {
        if (!cx.ov) {
            if (site_m_nz_[c] == 0) return false;
            if (!cx.own_stamp_on) return true;
            if (!(cx.sites.get(x, y).own_stamp & 2u)) return true;
            for (int ll = 0; ll < nl_; ++ll) {
                const std::size_t ii = static_cast<std::size_t>(ll) * layer_cells_ + c;
                if (static_cast<int>(count_m_[ii]) - ((cx.nodes.get(ll, x, y).flags & kFlagOwnMargin) ? 1 : 0) > 0)
                    return true;
            }
            return false;
        }
        const uint8_t os = cx.sites.get(x, y).own_stamp;
        if (os & kSiteOvDirty) {
            for (int ll = 0; ll < nl_; ++ll) {
                const std::size_t ii = static_cast<std::size_t>(ll) * layer_cells_ + c;
                if (cell_occ_margin_ctx(cx, ii, ll, x, y) > 0) return true;
            }
            return false;
        }
        if (site_m_nz_[c] == 0) return false;
        if (!cx.own_stamp_on || !(os & 2u)) return true;
        for (int ll = 0; ll < nl_; ++ll) {
            const std::size_t ii = static_cast<std::size_t>(ll) * layer_cells_ + c;
            if (static_cast<int>(count_m_[ii]) - ((cx.nodes.get(ll, x, y).flags & kFlagOwnMargin) ? 1 : 0) > 0) return true;
        }
        return false;
    }
    bool site_occ_margin_ctx(const Ctx& cx, std::size_t c) const {
        if (!cx.own_stamp_on && !cx.ov) return site_m_nz_[c] != 0;
        int x, y;
        cx.sites.decode_2d(c, x, y);
        return site_occ_margin_ctx(cx, c, x, y);
    }
    int occupancy_ctx(const Ctx& cx, int l, int x, int y, const DiskSpans& disk) const {
        if (!cx.own_stamp_on && !cx.ov) return occupancy(l, x, y, disk);
        const bool m = use_margin(cx);
        const std::size_t lbase = static_cast<std::size_t>(l) * layer_cells_;
        const bool interior = x >= disk.reach && y >= disk.reach && x < nx_ - disk.reach && y < ny_ - disk.reach;
        int best = 0;
        if (!cx.ov) {
            const uint16_t* const arr = m ? count_m_.data() : count_.data();
            const uint8_t own_bit = m ? kFlagOwnMargin : kFlagOwnExact;
            if (cx.nodes.is_flat()) {
                const NodeRec* const nflat = cx.nodes.flat_data();
                for (const auto& sp : disk.spans) {
                    const int yy = y + sp.dy;
                    if (!interior && (yy < 0 || yy >= ny_)) continue;
                    const int x0 = interior ? (x + sp.dx0) : std::max(0, x + sp.dx0);
                    const int x1 = interior ? (x + sp.dx1) : std::min(nx_ - 1, x + sp.dx1);
                    const std::size_t row = lbase + static_cast<std::size_t>(yy) * nx_;
                    for (int xx = x0; xx <= x1; ++xx) {
                        const std::size_t ii = row + static_cast<std::size_t>(xx);
                        int v = static_cast<int>(arr[ii]);
                        if (v <= best) continue;
                        if (nflat[ii].flags & own_bit) --v;
                        if (v > best) best = v;
                    }
                }
                return best;
            }
            const NodeRec* const* const ndir = cx.nodes.dir_data();
            const std::size_t ntx = static_cast<std::size_t>(cx.nodes.tx());
            const std::size_t ltile = static_cast<std::size_t>(l) * cx.nodes.tiles_per_layer();
            for (const auto& sp : disk.spans) {
                const int yy = y + sp.dy;
                if (!interior && (yy < 0 || yy >= ny_)) continue;
                const int x0 = interior ? (x + sp.dx0) : std::max(0, x + sp.dx0);
                const int x1 = interior ? (x + sp.dx1) : std::min(nx_ - 1, x + sp.dx1);
                const std::size_t row = lbase + static_cast<std::size_t>(yy) * nx_;
                const std::size_t rtile = ltile + static_cast<std::size_t>(yy >> detail::kTileShift) * ntx;
                const std::size_t yoff = static_cast<std::size_t>(yy & detail::kTileMask) << detail::kTileShift;
                for (int xx = x0; xx <= x1; ++xx) {
                    int v = static_cast<int>(arr[row + static_cast<std::size_t>(xx)]);
                    if (v <= best) continue;
                    const NodeRec* t = ndir[rtile + static_cast<std::size_t>(xx >> detail::kTileShift)];
                    if (t && (t[yoff | static_cast<std::size_t>(xx & detail::kTileMask)].flags & own_bit)) --v;
                    if (v > best) best = v;
                }
            }
            return best;
        }
        for (const auto& sp : disk.spans) {
            const int yy = y + sp.dy;
            if (!interior && (yy < 0 || yy >= ny_)) continue;
            const int x0 = interior ? (x + sp.dx0) : std::max(0, x + sp.dx0);
            const int x1 = interior ? (x + sp.dx1) : std::min(nx_ - 1, x + sp.dx1);
            const std::size_t row = lbase + static_cast<std::size_t>(yy) * nx_;
            for (int xx = x0; xx <= x1; ++xx) {
                const std::size_t ii = row + static_cast<std::size_t>(xx);
                const int v = m ? cell_occ_margin_ctx(cx, ii, l, xx, yy) : cell_occ_exact_ctx(cx, ii, l, xx, yy);
                if (v > best) best = v;
            }
        }
        return best;
    }
    int occupancy_exact_ctx(const Ctx& cx, int l, int x, int y, const DiskSpans& disk) const {
        if (!cx.own_stamp_on && !cx.ov) return occupancy_exact(l, x, y, disk);
        const std::size_t lbase = static_cast<std::size_t>(l) * layer_cells_;
        const bool interior = x >= disk.reach && y >= disk.reach && x < nx_ - disk.reach && y < ny_ - disk.reach;
        int best = 0;
        if (!cx.ov) {
            const uint16_t* const arr = count_.data();
            if (cx.nodes.is_flat()) {
                const NodeRec* const nflat = cx.nodes.flat_data();
                for (const auto& sp : disk.spans) {
                    const int yy = y + sp.dy;
                    if (!interior && (yy < 0 || yy >= ny_)) continue;
                    const int x0 = interior ? (x + sp.dx0) : std::max(0, x + sp.dx0);
                    const int x1 = interior ? (x + sp.dx1) : std::min(nx_ - 1, x + sp.dx1);
                    const std::size_t row = lbase + static_cast<std::size_t>(yy) * nx_;
                    for (int xx = x0; xx <= x1; ++xx) {
                        const std::size_t ii = row + static_cast<std::size_t>(xx);
                        int v = static_cast<int>(arr[ii]);
                        if (v <= best) continue;
                        if (nflat[ii].flags & kFlagOwnExact) --v;
                        if (v > best) best = v;
                    }
                }
                return best;
            }
            const NodeRec* const* const ndir = cx.nodes.dir_data();
            const std::size_t ntx = static_cast<std::size_t>(cx.nodes.tx());
            const std::size_t ltile = static_cast<std::size_t>(l) * cx.nodes.tiles_per_layer();
            for (const auto& sp : disk.spans) {
                const int yy = y + sp.dy;
                if (!interior && (yy < 0 || yy >= ny_)) continue;
                const int x0 = interior ? (x + sp.dx0) : std::max(0, x + sp.dx0);
                const int x1 = interior ? (x + sp.dx1) : std::min(nx_ - 1, x + sp.dx1);
                const std::size_t row = lbase + static_cast<std::size_t>(yy) * nx_;
                const std::size_t rtile = ltile + static_cast<std::size_t>(yy >> detail::kTileShift) * ntx;
                const std::size_t yoff = static_cast<std::size_t>(yy & detail::kTileMask) << detail::kTileShift;
                for (int xx = x0; xx <= x1; ++xx) {
                    int v = static_cast<int>(arr[row + static_cast<std::size_t>(xx)]);
                    if (v <= best) continue;
                    const NodeRec* t = ndir[rtile + static_cast<std::size_t>(xx >> detail::kTileShift)];
                    if (t && (t[yoff | static_cast<std::size_t>(xx & detail::kTileMask)].flags & kFlagOwnExact)) --v;
                    if (v > best) best = v;
                }
            }
            return best;
        }
        for (const auto& sp : disk.spans) {
            const int yy = y + sp.dy;
            if (!interior && (yy < 0 || yy >= ny_)) continue;
            const int x0 = interior ? (x + sp.dx0) : std::max(0, x + sp.dx0);
            const int x1 = interior ? (x + sp.dx1) : std::min(nx_ - 1, x + sp.dx1);
            const std::size_t row = lbase + static_cast<std::size_t>(yy) * nx_;
            for (int xx = x0; xx <= x1; ++xx) {
                const std::size_t ii = row + static_cast<std::size_t>(xx);
                const int v = cell_occ_exact_ctx(cx, ii, l, xx, yy);
                if (v > best) best = v;
            }
        }
        return best;
    }


    // Exact-radius occupancy, used for conflict accounting regardless of mode.
    int occupancy_exact(int l, int x, int y, const DiskSpans& disk) const;

    // Occupancy of a net's track vertex (exact on padded-disk rim hits).
    int track_occupancy(int net, int l, int x, int y, bool narrow, bool exact_only = false, const Ctx* cx = nullptr) const;
    // Exact routed-vs-routed clearance check of one vertex (track and/or via) against one stamped net or all stamped nets.
    bool ov_net_exact_conflict(int net, int l, int x, int y, double width, bool is_via, bool check_track,
                               double extra_margin, const RepairOverlay::OvNet& entry) const;
    bool ov_segment_exact_conflict_with(int net, int l, int x0, int y0, int x1, int y1, double width,
                                        const RepairOverlay::OvNet& entry) const;
    bool net_exact_conflict(int net, int l, int x, int y, double width, bool is_via, bool check_track, double extra_margin,
                            int other, const Ctx* cx = nullptr) const;
    bool vertex_exact_conflict(int net, int l, int x, int y, double width, bool is_via, bool check_track = true,
                               double extra_margin = 0.0, const Ctx* cx = nullptr) const;
    // Exact routed-vs-routed clearance check of a single grid track step against one or all stamped nets.
    bool segment_exact_conflict_with(int net, int l, int x0, int y0, int x1, int y1, double width, int other,
                                     const Ctx* cx = nullptr) const;
    bool segment_exact_conflict(int net, int l, int x0, int y0, int x1, int y1, double width,
                                const Ctx* cx = nullptr) const;
    // Exact-map via occupancy for an unstamped candidate path vertex (explain_path / path_crosses).
    int via_exact_occ(int net, int x, int y, const Ctx* cx = nullptr) const;
    // True when every vertex, diagonal step and via of `c` passes the exact forward clearance test
    // against all other stamped nets (used by RouterOptions::self_check).
    bool conn_forward_clean(int net, const Conn& c) const;

    bool is_term(const Ctx& cx, int n) const { return (cx.nodes.get_idx(static_cast<std::size_t>(n)).flags & kFlagTerm) != 0; }
    // Empty one generation mark of every initialized cell (when search_gen wraps to 0).
    static void clear_marks(Ctx& cx, uint32_t NodeRec::*mark) {
        cx.nodes.for_each_initialized_tile([mark](NodeRec* tile, std::size_t count) {
            for (std::size_t i = 0; i < count; ++i) tile[i].*mark = 0;
        });
    }
    static void clear_sites(Ctx& cx, uint32_t SiteRec::*mark) {
        cx.sites.for_each_initialized_tile([mark](SiteRec* tile, std::size_t count) {
            for (std::size_t i = 0; i < count; ++i) tile[i].*mark = 0;
        });
    }
    static void clear_flag(Ctx& cx, std::vector<int>& marked, uint8_t bit) {
        if (marked.empty()) return;
        const uint8_t keep = static_cast<uint8_t>(~bit);
        if (cx.nodes.is_flat()) {
            NodeRec* const nflat = cx.nodes.flat_data();
            for (int n : marked) nflat[static_cast<std::size_t>(n)].flags &= keep;
        } else {
            for (int n : marked)
                if (NodeRec* nr = cx.nodes.try_get_mut_idx(static_cast<std::size_t>(n))) nr->flags &= keep;
        }
        marked.clear();
    }
    static void set_flag(Ctx& cx, std::vector<int>& marked, int n, uint8_t bit) {
        NodeRec& nr = cx.nodes.mut_idx(static_cast<std::size_t>(n));
        if (nr.flags & bit) return;
        nr.flags |= bit;
        marked.push_back(n);
    }
    static void set_flag(Ctx& cx, std::vector<int>& marked, int l, int x, int y, int n, uint8_t bit) {
        NodeRec& nr = cx.nodes.mut(l, x, y);
        if (nr.flags & bit) return;
        nr.flags |= bit;
        marked.push_back(n);
    }
    static void clear_own_sites(Ctx& cx) {
        if (!cx.marked_own_sites.empty()) {
            if (cx.sites.is_flat()) {
                SiteRec* const sflat = cx.sites.flat_data();
                for (std::size_t s : cx.marked_own_sites) sflat[s].own = 0;
            } else {
                for (std::size_t s : cx.marked_own_sites)
                    if (SiteRec* sr = cx.sites.try_get_mut_idx(s)) sr->own = 0;
            }
            cx.marked_own_sites.clear();
        }
        cx.own_partial_vias.clear();
        cx.own_backdrills.clear();
        cx.bad_partial_sites.clear();
        cx.own_hash = 0;
    }

    // Plan item 66 (PR 2): span-aware via occupancy and own-via conflict helpers (router_search.cpp).
    template <bool Paged>
    int partial_via_occ_impl(const Ctx& cx, int net, const PartialViaInfo& pv, int x, int y) const;
    bool partial_via_pair_conflicts(int net, int x1, int y1, const PartialViaInfo& a, int x2, int y2,
                                    const PartialViaInfo& b) const;
    bool partial_transition_own_conflict(const Ctx& cx, int net, int cur_node, int x, int y,
                                         const PartialTransition& tr) const;
    void mark_own_partial_vias(Ctx& cx, int net, const std::vector<int>& path, const std::vector<int>& path_vias) const;
    int bad_via_in_path_partial(int net, const std::vector<int>& path, const std::vector<int>& path_vias,
                                const Ctx* cx = nullptr) const;
    int resolve_path_via_padstack(const NetPlan& p, const std::vector<int>& path, const std::vector<int>& path_vias,
                                  std::size_t k) const;
    bool reject_bad_partial_via(Ctx& cx, int net, const std::vector<int>& path) const;

    // Returns occupancy (>=0) if a via of `net` may be placed at (x,y), else -1.
    template <bool Paged>
    int via_check_impl(Ctx& cx, int net, int x, int y);
    template <bool Paged>
    int via_check_ro(const Ctx& cx, int net, int x, int y, uint32_t sgen, bool& missed) const;
    int via_check(Ctx& cx, int net, int x, int y);

    float node_cost(int n, int occ) const;
    float node_cost(const Ctx& cx, int n, int occ) const {
        return (1.0f + hist_[n]) * (1.0f + cur_pres(cx) * static_cast<float>(occ));
    }

    // ----------------------------------------------------------------- A*

    bool search(Ctx& cx, int net, const std::vector<int>& sources, const Box& tbox, int rx0, int ry0, int rx1, int ry1,
                std::vector<int>& path);

    // Plan item 207. A search that finds no path has no cost. Its charge is this constant, so it
    // does not depend on what was expanded before the failure was known.
    static constexpr long long kContractFailCharge = 4096;
    bool contract_on() const { return opt_.search_contract != SearchContract::Off; }

    // Keep the n costliest searches in `top` (a heap, cheapest kept at the front).
    static void keep_top(std::vector<SearchRec>& top, const SearchRec& r, std::size_t n);

    // A* inside the (already clipped) window rx0..rx1, ry0..ry1.
    // Contract: the search of plan item 207.
    template <bool Paged, bool Contract>
    bool search_window_impl(Ctx& cx, int net, const std::vector<int>& sources, const Box& tbox, int rx0, int ry0,
                            int rx1, int ry1, std::vector<int>& path);
    // Plan item 77 (Step MC5): single-CCD Q=8 sharded-ownership deterministic Epoch-KBFS handoff.
    template <bool Paged>
    bool search_window_parallel_impl(Ctx& cx, int net, const std::vector<int>& valid_sources, int rx0, int ry0,
                                     int rx1, int ry1, int tx0, int ty0, int tx1, int ty1, double hw,
                                     bool heur_b4_active, bool heur_fine_active, bool lazy_trigger,
                                     long long active_trigger, bool stage2_pending, long long s2_trig,
                                     long long e_start, bool via_cache_valid, std::vector<int>& path);
    bool search_window(Ctx& cx, int net, const std::vector<int>& sources, const Box& tbox, int rx0, int ry0, int rx1,
                       int ry1, std::vector<int>& path);

    // Cells within opt_.neckdown_um of a neck-down pad, on that pad's layers.
    void mark_neck_zone(Ctx& cx, int net);

    bool in_neck(const Ctx& cx, int n) const { return (cx.nodes.get_idx(static_cast<std::size_t>(n)).flags & kFlagNeck) != 0; }

    // Check nearby vias on the path to this node.
    bool recent_via_near(const Ctx& cx, int n, int x, int y, const NetPlan& p) const;

    void mark_own_vias(Ctx& cx, int net, const std::vector<int>& path);
    // Mark site (x, y) too close to one of the current net's vias, keeping cx.own_hash.
    void mark_own_site(Ctx& cx, std::size_t site) const {
        SiteRec& r = cx.sites.mut_idx(site);
        if (r.own) return;
        r.own = 1;
        cx.marked_own_sites.push_back(site);
        cx.own_hash += detail::set_term(0x6f776e, site);
    }
    void mark_own_site(Ctx& cx, int x, int y, std::size_t site) const {
        SiteRec& r = cx.sites.mut(x, y);
        if (r.own) return;
        r.own = 1;
        cx.marked_own_sites.push_back(site);
        cx.own_hash += detail::set_term(0x6f776e, site);
    }
    // Plan item 23: the identity of a search about to run, and its accounting.
    void search_keys(const Ctx& cx, int net, const std::vector<int>& sources, const Box& tbox, int rx0, int ry0,
                     int rx1, int ry1, detail::SearchKey& exact, detail::SearchKey& content) const;
    // search_keys in two steps (plan item 13). key_prefix hashes what a replica knows as well as
    // the routing thread does; key_finish adds what only the routing thread has at the search's
    // turn: the generation of its barred cells and the event stamp of its maps.
    detail::SeqHash key_prefix(const Ctx& cx, int net, const std::vector<int>& sources, const Box& tbox, int rx0, int ry0,
                               int rx1, int ry1) const;
    void key_finish(detail::SeqHash pre, int net, bool forbid_on, uint32_t forbid_gen, uint64_t forbid_bars, int rx0, int ry0,
                    int rx1, int ry1, detail::SearchKey& exact, detail::SearchKey& content) const;
    // One search's share of the repeats: seen before by its exact identity, by its content.
    static void count_repeat(SearchRepeats& r, bool seen_exact, bool seen_content, bool found, long long ex);
    // A finished search meets the tables of identities: counted if seen before, then added.
    void note_seen(Ctx& cx, const detail::SearchKey& kx, const detail::SearchKey& kc, uint8_t sx, uint8_t sc, bool found,
                   long long expansions);
    // The writes to the occupancy and history maps, each noted in the change stamp (plan item
    // 23; map 0 count_, 1 count_m_, 2 hist_). The routing thread calls grid_stamp_.flush() once
    // it has finished a run of them, before any search.
    std::size_t blk_idx(int x, int y) const { return static_cast<std::size_t>(y >> 3) * blk_nx_ + static_cast<std::size_t>(x >> 3); }
    void add_count(std::size_t i, std::size_t c, int x, int y, int delta) {
        if (delta < 0) ++monotonic_reset_gen_;
        const uint16_t was = count_[i];
        const uint16_t now = static_cast<uint16_t>(was + delta);
        count_[i] = now;
        grid_stamp_.note(x, y, i, 0, was, now);
        const uint16_t old_max = site_occ_[c];
        if (now > old_max) {
            site_occ_[c] = now;
            if (old_max == 0) ++blk_nz_[blk_idx(x, y)];
        } else if (was == old_max && now < was) {
            uint16_t mx = 0;
            for (int l = 0; l < nl_; ++l) mx = std::max(mx, count_[static_cast<std::size_t>(l) * layer_cells_ + c]);
            site_occ_[c] = mx;
            if (mx == 0) --blk_nz_[blk_idx(x, y)];
        }
    }
    void add_count_m(std::size_t i, std::size_t c, int x, int y, int delta) {
        if (delta < 0) ++monotonic_reset_gen_;
        const uint16_t was = count_m_[i];
        const uint16_t now = static_cast<uint16_t>(was + delta);
        count_m_[i] = now;
        grid_stamp_.note(x, y, i, 1, was, now);
        if (was == 0 && now > 0) {
            if (site_m_nz_[c]++ == 0) ++blk_nz_m_[blk_idx(x, y)];
        } else if (was > 0 && now == 0) {
            if (--site_m_nz_[c] == 0) --blk_nz_m_[blk_idx(x, y)];
        }
    }
    void add_history(std::size_t i) { add_history(i, static_cast<float>(opt_.hist_increment)); }
    void add_history(std::size_t i, float step) { set_history(i, hist_[i] + step); }
    void set_history(std::size_t i, float now) {
        const float was = hist_[i];
        if (detail::float_bits(was) == detail::float_bits(now)) return;
        if (now < was) ++monotonic_reset_gen_;
        hist_[i] = now;
        const std::size_t c = i % layer_cells_;
        const int x = static_cast<int>(c % nx_), y = static_cast<int>(c / nx_);
        if (was == 0.0f && now != 0.0f) ++blk_nz_h_[blk_idx(x, y)];
        else if (was != 0.0f && now == 0.0f) --blk_nz_h_[blk_idx(x, y)];
        grid_stamp_.note(x, y, i, 2, detail::float_bits(was), detail::float_bits(now));
    }
    static bool contains(const int outer[4], const int inner[4]) { return detail::contains_window(outer, inner); }
    // Plan item 23: whether a connection's fallback search can be skipped (detail::known_failure:
    // `same_sources` means the window search ran from the sources the fallback uses, and nothing
    // a search reads has changed since: the corridor search in between writes only its own
    // marks, which a fallback does not read; the clip of a batch narrows both windows alike).
    // Counted when skipped, with the direction of the search (`backward`: tree to pad).
    bool fallback_known_to_fail(Ctx& cx, detail::KnownFailure k, bool backward) const {
        if (!opt_.skip_known_failures || k == detail::KnownFailure::None) return false;
        ++(k == detail::KnownFailure::Same ? cx.rep.skipped_same : cx.rep.skipped_interior);
        if (backward) ++cx.rep.skipped_backward;
        // Whether the failure was known can depend on the cells expanded. The charge and count must not.
        if (contract_on()) {
            cx.expansions += cx.exp_limit > 0 ? std::min(cx.exp_limit, kContractFailCharge) : kContractFailCharge;
            ++cx.searches;
        }
        return true;
    }
    // A fallback search after a window search that failed without meeting its edge.
    static void count_interior(Ctx& cx, bool found, long long e0) {
        ++cx.rep.interior_failed;
        if (found) ++cx.rep.interior_fallback_found;
        cx.rep.interior_fallback_expansions += cx.expansions - e0;
    }
    // Add the identities workers kept during a batch to the shared tables, in net order.
    void commit_search_tables();
    // The stamp's read reach: the widest disk any routable net tests, in cells.
    int search_read_reach() const;

    // ------------------------------------------------------------ per net
    void route_net(Ctx& cx, int net) { route_net_from(cx, net, {}, {}); }

    // Route a net's pads as a growing tree (Prim order). With a seed, the tree starts from the
    // given connections and the pads they already join, and only the other pads are routed.
    // Routes the net from a seed (none: afresh). The work is route_net_work; this is where a
    // replica writes down what it found and where the routing thread takes it up (plan item 13).
    void route_net_from(Ctx& cx, int net, std::vector<Conn> seed_conns, std::vector<uint8_t> seed_pads) {
        if (replay_ && spec_replay_call(cx, net, seed_conns, seed_pads)) return;
        if (record_) spec_record_call(cx, net, std::move(seed_conns), std::move(seed_pads));
        else route_net_work(cx, net, std::move(seed_conns), std::move(seed_pads));
    }
    void mark_net_terms(Ctx& cx, int net);
    void route_net_work(Ctx& cx, int net, std::vector<Conn> seed_conns, std::vector<uint8_t> seed_pads);

    // Plane fan-out: connect each pad that needs it to the nearest legal via site inside one
    // of the net's planes, within plane_fanout_um. The via must sit far enough inside the pour
    // (by its radius plus the net's clearance) for the refilled pour to reach it.
    void route_fanout(Ctx& cx, int net);

    // ------------------------------------------------------------ corridors
    // Big grids get a coarse grid of roughly 1 mm cells. A connection whose windowed search
    // fails first finds a path on the coarse grid, then searches the fine grid only inside
    // that path widened by kCorridorR coarse cells, before falling back to a wide window.
    static constexpr int kCorridorR = 2;
    static constexpr std::size_t kCorridorMinCells = 250000;  // per layer; smaller grids are fast anyway
    // Search windows above this try a corridor first. Lower thresholds also sped up video but
    // cost completion on interf_u (corridors ignore congestion), so only big windows use them.
    static constexpr double kCorridorFirstCells = 250000;
    // Extra cells around a diagnosed path within which other nets are tested as blockers.
    static constexpr int kExplainReach = 2;
    // Present-congestion factor of the penalised searches (diagnostics, second chance):
    // crossing another net's copper costs more than any detour on the board.
    static constexpr float kPenalisedPres = 1000.0f;
    // Rip-up repair: the most nets one repair may move.
    static constexpr int kRepairMaxBlockers = 4;
    static constexpr int kRepairDepth = 1;  // how many times a moved net may move others in turn
    // Work budget of the penalised second chance and repair together, in A* expansions (so
    // results don't depend on machine speed or thread count): a share of what negotiation
    // used, or a floor that keeps post-negotiation decoupled from negotiation speed-ups on
    // today's boards (plan item 9 raised the floor from 40M to 65M after negotiation shrank by
    // 18-30% on coldfire and video, while keeping kExtraWorkShare for larger future boards).
    static constexpr double kExtraWorkShare = 0.1;
    static constexpr long long kExtraWorkFloor = 65'000'000;
    // Plan item 39: bounded expansion reserve for strict 0-conflict clear-path recovery when
    // cleanup's second chance enters with the shared pool exhausted (25% of extra_budget_,
    // i.e. 16.25M at the 65M floor and at most 2.5% of negotiation on larger boards).
    static constexpr double kStarvedCleanupShare = 0.25;
    long long test_starved_reserve_ = -1;
    long long test_via_budget_ = -1;
    long long test_parallel_threshold_ = -1;
    long long starved_cleanup_reserve() const {
        if (test_starved_reserve_ >= 0) return test_starved_reserve_;
        if (extra_budget_ < kExtraWorkFloor) return 0;
        return static_cast<long long>(kStarvedCleanupShare * static_cast<double>(extra_budget_));
    }
    long long extra_budget_ = 0, extra_used_ = 0;
    long long extra_open_ = -1;  // expansion count when the current budgeted step began, -1 = none
    long long extra_spent() const { return extra_used_ + (extra_open_ >= 0 ? total_expansions() - extra_open_ : 0); }
    void budget_unit(int net, int pass, PhaseProfile::BudgetUnit::State state) {
        if (phase_open_.budget_limit >= 0)
            phase_open_.budget_units.push_back({net, pass, state, extra_used_});
    }
    bool extra_left() {
        const bool left = extra_spent() < extra_budget_;
        if (!left) spec_starved_ = true;  // a replica's unit met the end of the budget (plan item 13)
        if (!left && extra_open_ >= 0 && phase_open_.budget_limit >= 0 && !phase_open_.budget_units.empty())
            ++phase_open_.budget_units.back().inner_denials;
        return left;
    }
    // Bracket a budgeted step: its work counts against the budget while it runs (so a long
    // repair chain stops placing nets once the budget is spent) and after.
    void extra_begin() { extra_open_ = total_expansions(); }
    void extra_end() {
        const long long total = extra_spent();
        if (phase_open_.budget_limit >= 0 && !phase_open_.budget_units.empty())
            phase_open_.budget_units.back().spent = total - extra_used_;
        extra_used_ = total;
        extra_open_ = -1;
    }
    long long total_expansions() const {
        long long t = 0;
        for (const auto& w : ctx_) t += w.expansions + w.heur_expansions - w.known_fail_expansions;
        return t;
    }

    void build_dir_steps();

    void build_coarse();
    void build_global_graph();
    void plan_bus_and_guides(RouteResult& res, std::vector<int>& order);
    void run_global_route(const std::vector<int>& order);
    void replan_global(const std::vector<int>& order, const std::vector<int>& conflicting);
    void build_heuristic();
    Ctx::HCacheKey make_hcache_key(const Ctx& cx, int net, int rx0, int ry0, int rx1, int ry1, bool fine_stage) const;
    detail::MonotonicHeurKey make_monotonic_heur_key(const Ctx& cx, int net, int rx0, int ry0, int rx1, int ry1) const;
    template <bool Paged>
    bool activate_coarse_heuristic_impl(Ctx& cx, int net, const std::vector<int>& sources, int rx0, int ry0, int rx1,
                                        int ry1, bool fine_stage = false, detail::SingleCcdPool* par_pool = nullptr,
                                        const detail::FineBackwardHeuristic::UnitsConfig* units_cfg = nullptr,
                                        long long coarse_max_exp = 0);
    bool activate_coarse_heuristic(Ctx& cx, int net, const std::vector<int>& sources, int rx0, int ry0, int rx1, int ry1,
                                   bool fine_stage = false);

    // The global router keeps its original corridors. Item 81 uses portals only for open connections.
    static constexpr int kGlobalCorridorR = 1;
    friend struct RndRepairTest;
    int repair_rnd_fragments(const std::vector<int>& order);
    bool join_rnd_connection(const RndConnection& conn);
    void ensure_rnd_decomp();
    RndDecomposition rnd_decomp_;
    bool rnd_decomp_ready_ = false;
    detail::GlobalGraph global_graph_;
    detail::GlobalRouter global_router_;
    std::vector<detail::GlobalNetInput> global_inputs_;
    std::vector<int> net_to_global_;
    std::vector<uint8_t> global_congested_;
    bool global_on_ = false;
    long long global_nodes_ = 0;
    long long global_expansions_ = 0;
    double global_seconds_ = 0.0;
    // Plan item 70 (PR 2): deterministic bus corridor and User.* guide polyline state (empty when off).
    BusPlan bus_plan_;
    std::vector<std::pair<int, int>> net_bus_ref_;  // per net: {cluster_idx, member_idx}, or {-1, -1}
    std::vector<const GuidePolyline*> net_guide_;   // per net: matched User.* guide polyline, or nullptr

    // Fine search confined to the congestion-aware global route's widened corridor. Skipped when
    // `max_win_cells > 0` and the expanded corridor covers at least as many cells as the local window.
    bool global_corridor_search(Ctx& cx, int net, const std::vector<int>& sources, const Box& tbox,
                                const std::vector<int>& pad_terms, double max_win_cells, std::vector<int>& path);

    // Coarse path from the pad's cells to the tree's, widened into cx.corr. Fills the fine
    // window the corridor spans. False if the coarse grid has no path.
    int contract_corridor_path(Ctx& cx, int net, const std::vector<int>& pad_terms, const Box& goals, int cx0, int cy0,
                               int cx1, int cy1);
    bool make_corridor(Ctx& cx, int net, const std::vector<int>& pad_terms, const std::vector<int>& tree, int win[4]);

    // Fine search confined to the corridor between the pad and the tree.
    bool corridor_search(Ctx& cx, int net, const std::vector<int>& sources, const Box& tbox, const std::vector<int>& pad_terms,
                         const std::vector<int>& tree, std::vector<int>& path);

    // Incremental tree bounding box and kFlagGoal prefix state for route_net_work's
    // append-only tree_nodes vector, avoiding repeated full-tree scans in route_connection.
    struct TreeScanState {
        Box box;
        std::size_t goal_synced = 0;  // prefix tree[0..goal_synced) already marked as kFlagGoal
    };

    // Connect a pad to the net's existing tree. The search runs from the tree towards the
    // pad: the pad's small terminal box gives A* a tight heuristic even for nets whose tree
    // spans the whole board. Only tree nodes near the pad seed the first, windowed attempt.
    bool route_connection(Ctx& cx, int net, const std::vector<int>& pad_terms, const std::vector<int>& tree,
                          std::vector<int>& path, TreeScanState* tree_state = nullptr);

    // Start a search series with nothing barred.
    void begin_forbid(Ctx& cx) const;

    // `net` (stamped) was just routed. If its own vertices are clean but other nets gained
    // conflicts (their disks are wider than its own), bar this net's path cells within reach
    // of those nets' conflicting vertices, its own pads' terminals excepted, and return how
    // many were barred (0: nothing to retry).
    int bar_reverse_conflicts(Ctx& cx, int net, const std::vector<int>& before);

    // Penalised search (diagnostics, second chance, repair): sharing allowed but priced above
    // any detour.
    bool penalised() const { return penalised_; }
    // Only a clean result is any use (second chance, diagnostics): a penalised search that
    // finds a crossing path in its first window also tries the whole board.
    bool want_clean_ = false;
    // True if a path of `net` (not stamped) touches another net's copper.
    bool path_crosses(const Ctx& cx, int net, const std::vector<int>& path) const;

    // Second-attempt search window. Sharing-allowed passes may use the whole board (a
    // failure there marks the pad unreachable); no-sharing passes fail often and a
    // full-board failure costs seconds on big boards, so they widen the window instead.
    void fallback_window(const Box& b, int w[4]) const;
    void fallback_window(const Ctx& cx, const Box& b, int w[4]) const;

    // Returns a via node of `path` that sits too close to an earlier via of the path, or -1.
    int bad_via_in_path(int net, const std::vector<int>& path) const;

    // Distinct-net stamping of a net's copper into count_.
    void stamp_net(int net, int delta);
    // Calls exact(i, cell, x, y) and margin(i, cell, x, y) for every node index i the net's
    // copper stamps (a node may come more than once). stamp_net and ov_stamp_net use this.
    template <class Exact, class Margin>
    void visit_stamp(int net, Exact&& exact, Margin&& margin) const {
        visit_stamp_state(net, states_[static_cast<std::size_t>(net)], std::forward<Exact>(exact),
                          std::forward<Margin>(margin));
    }
    // Repair (RouterOptions::repair_bar_locked): starts a series of barred cells in which the
    // copper of every net in `locked` but `net` is barred to the searches of `net`, so that they
    // go round it instead of crossing it and being undone. Returns the cells barred (0: none,
    // and no series started).
    int bar_locked_copper(Ctx& cx, int net, const std::vector<int>& locked) const;

    // Number of this net's vertices that sit inside another net's stamp.
    int conflicts(int net, std::vector<int>* cells = nullptr) const;

    // Conflicting vertices of one connection of `net` (which must be stamped).
    int conn_conflicts(int net, const Conn& c, std::vector<int>* cells = nullptr, const Ctx* cx = nullptr) const;

    bool vertex_conflict(int net, const Conn& c, std::size_t k, const Ctx* cx = nullptr) const;

    // Conflicting vertices of `net` inside the cell box bx (x0, y0, x1, y1).
    int conflicts_in(int net, const int bx[4], const Ctx* cx = nullptr) const;

    bool out_of_time() const {
        const bool out = deadline_expired() || cancelled() ||
                         (spec_cancel_ && spec_cancel_->load(std::memory_order_relaxed));
        if (out) stopped_early_.store(true, std::memory_order_relaxed);
        return out;
    }
    // Set once the time limit or a cancel has cut any work short: such a run depends on
    // timing, so it is neither reproducible nor comparable by its work counts. (A cancel by
    // RouterOptions::max_expansions is counted, not timed: that run is reproducible.)
    mutable std::atomic<bool> stopped_early_{false};

    // Polls opt_.cancel at most every opt_.cancel_poll_ms; once it says stop, stays stopped.
    // RouterOptions::max_expansions cancels the same way, at the first check after the fine
    // searches have made that many expansions. route_board() lets it through for one routing
    // thread only, so the count read here is this thread's own.
    bool cancelled() const {
        if (cancelled_.load(std::memory_order_relaxed)) return true;
        if (opt_.max_expansions > 0 && total_expansions() >= opt_.max_expansions) {
            cancelled_.store(true);
            return true;
        }
        if (!opt_.cancel) return false;
        const long long now = std::chrono::duration_cast<std::chrono::milliseconds>(
                                  std::chrono::steady_clock::now().time_since_epoch())
                                  .count();
        long long last = last_cancel_poll_.load(std::memory_order_relaxed);
        if (now - last < opt_.cancel_poll_ms || !last_cancel_poll_.compare_exchange_strong(last, now))
            return false;
        if (opt_.cancel()) cancelled_.store(true);
        return cancelled_.load();
    }
    mutable std::atomic<bool> cancelled_{false};
    mutable std::atomic<long long> last_cancel_poll_{0};

    void live_publish(RouteResult& result, const std::string& phase, int pass = 0, int conflicts = 0,
                      const RouteResult* exported = nullptr) const;
    void live_log(const std::string& s) const;
    bool live_stop_requested() const;

    void progress(const std::string& phase, int pass = 0, int conflicts = 0) const {
        if (!opt_.progress) return;
        Progress pr;
        pr.phase = phase;
        pr.pass = pass;
        pr.nets_in_conflict = conflicts;
        pr.expansions = work_now().expansions;
        for (std::size_t i = 0; i < plans_.size() && i < states_.size(); ++i) {
            const auto& plan = plans_[i];
            if (!plan.routable) continue;
            pr.total += plan.fanout ? plan.fanout_count : std::max(0, plan.on_board - 1);
            pr.routed += states_[i].routed;
        }
        pr.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t_start_).count();
        opt_.progress(pr);
    }

    std::chrono::steady_clock::time_point t_start_ = std::chrono::steady_clock::now();

    // Window a net's routing is expected to stay in (pads + search margin + stamp reach), in cells.
    Box net_window(int net) const;

    // One sharing-allowed routing pass. Nets are taken in order and grouped into batches
    // whose windows don't overlap; a batch is ripped up, routed concurrently against the
    // shared maps as they stand, then stamped back in order. Batch membership doesn't depend
    // on the thread count, so results are identical however many threads run.
    struct Seed {
        bool ok = false;
        std::vector<Conn> conns;
        std::vector<uint8_t> pads;
    };
    void trace_pass(const std::vector<int>& todo, bool partial) const;
    void trace_dispatch(const std::vector<int>& nets, const std::vector<Seed>& seeds, bool wide) const;
    std::vector<Seed> batch_seeds_;  // per batch entry, filled by route_pass
    // Per batch entry, written by the worker that routes it: the expansions it took.
    std::vector<long long> batch_expansions_;
    std::vector<std::array<int, 4>> batch_read_;  // and the union of its searches' windows
    bool net_inside_clip(int net) const;  // RouterOptions::profile_nets
    int pass_index_ = 0;                  // the negotiation pass under way, from 0
    // Plan item 12's experiment: the size of this pass's snapshot groups, 0 when the pass
    // forms batches of disjoint windows.
    std::size_t snapshot_group() const;
    Box route_box(int net) const;  // RouterOptions::snapshot_apart

    // Route a batch entry: from its clean seed when there is one, else from scratch.
    void route_batch_net(Ctx& cx, const std::vector<int>& batch, std::size_t k);

    void route_pass(const std::vector<int>& todo, bool partial = false);
    // Item 83. Compare the new routes with the previous routes in a wide batch.
    void apply_wide_batch_gpu_mis(const std::vector<int>& wave, std::vector<NetState>& new_states);
    GpuMisNegotiateStats gpu_mis_stats_;

    // One batch of a pass: its nets, their windows, and each one's place in the pass's order.
    struct PassBatch {
        std::vector<int> nets;
        std::vector<Box> boxes;
        std::vector<int> orders;
    };
    // The next batch of `todo` from `first`, by the rule of the pass under way (disjoint
    // windows, or the experiment's groups); marks its nets taken and moves `first` on.
    // False when no net is left.
    bool form_batch(const std::vector<int>& todo, std::vector<char>& taken, std::size_t& first, PassBatch& b) const;
    // `nets` in order, as groups none of which holds two nets with a soft keep-away between
    // them (first fit). A search of such a net reads its partner's NetState
    // (soft_keep_away_penalty), which is frozen only while the partner is not being routed.
    // form_batch keeps the two out of one batch; a wide-batch wave takes its nets from here.
    // One group, `nets`, on a board without a soft keep-away.
    std::vector<std::vector<int>> soft_keep_away_groups(const std::vector<int>& nets) const;
    std::function<void(const char*, const std::vector<int>&)> test_wave_hook_;  // tests only
    // Plan item 209 (router_wave.cpp). wave_state: the maps and routes as they are now.
    // log_wave_search and wave_result: one search, on the worker that runs it.
    uint64_t wave_fingerprint() const;
    uint64_t wave_grid_hash() const;
    WaveRecord wave_state() const;
    void log_wave_search(const Ctx& cx, int net, const std::vector<int>& sources, int rx0, int ry0, int rx1, int ry1) const;
    static WaveResult wave_result(const Ctx& cx, bool found, const std::vector<int>& path, long long expansions);
    void finish_wave_record(WaveRecord& rec, std::vector<WaveLog>& logs);
    void load_wave_state(const WaveRecord& rec);
    WaveResult replay_search(Ctx& cx, const WaveSearch& s);
    // RouterOptions::profile_nets: record entry k of batch b.
    void profile_batch_net(const PassBatch& b, std::size_t k, int batch_index, long long expansions, long long solo_expansions,
                           bool solo, const std::array<int, 4>& read, const std::array<int, 4>& old_box);

    // Plan item 12, RouterOptions::first_pass_at_once. A pass is free when no net of it can
    // see another's route: sharing costs nothing (pres_ == 0) and none of its nets holds
    // copper yet. route_pass_at_once routes such a pass's nets in one run of the pool, each
    // exactly as its batch would have routed it, then stamps them in batch order: the routes,
    // the expansions and the report's counts are the ordinary pass's, for any thread count.
    // The search tables are read and written only after the run, batch by batch
    // (Ctx::keys_later). A run stopped inside the pass counts and stamps the nets it started.
    bool pass_is_free(const std::vector<int>& todo, bool partial) const;
    void route_pass_at_once(const std::vector<int>& todo);

    // Search box (in cells) a batched net is confined to: its window less the stamp reach,
    // so everything it stamps or reads stays inside its (disjoint) window.
    void batch_clip(int net, int clip[4]) const;

    // Route the nets of a batch, spreading them over the worker contexts. A net is only
    // started before the deadline: one not started keeps its previous routing, which the
    // caller stamps back. A worker's exception is rethrown here once every thread has joined.
    // In a batch of several nets each search is clipped to the net's window; the result
    // flags the nets that need rerouting alone. Clipping depends only on the batch, never on
    // the thread count, so the output is the same for any number of threads.
    // clip: confine each net of a batch of several to its own window (disjoint batches).
    std::vector<char> run_batch(const std::vector<int>& batch, bool clip = true, const std::vector<int>* orders = nullptr);

    // One net's entry in the pass's conflict record (PhaseProfile::conflicts).
    NetConflict conflict_record(int net, std::vector<int> cells) const;
    // Plan item 28 (ConvergenceOptions::history_spread): add `step` of history to every cell of
    // the footprint a track of each net claims round its conflicting vertices, the vertices
    // themselves left out, each cell once.
    void spread_history(const std::vector<std::pair<int, std::vector<int>>>& found, float step);
    // Plan item 87 (Step C12): cleanly restore states_ and all occupancy maps / exact copper
    // index to target_states (unstamping and re-stamping only nets whose copper changed).
    void restore_all_states(const std::vector<NetState>& target_states);
    // Plan item 87 (Step C12): bounded static-only multi-component BFS (ignoring dynamic nets
    // and path-dependent via spacing) checking whether any unrouted pad component of `net` can
    // still connect to the current tree or to another unrouted component. Clears stale
    // unreachable flags for reachable/inconclusive components and marks confirmed isolated
    // unrouted pads in states_[net].unreachable only when all unrouted components are proven
    // statically disconnected within budget.
    bool probe_solo_unroutable(Ctx& cx, int net, int& reachable_conns, long long exp_budget = kSoloProbePerNetBudget,
                               long long* exp_used = nullptr, long long* comp_visits = nullptr);
    // Per-net flag set during negotiation when --prune-unroutable caps whole-net rip-up cascades
    // on a failing/stubborn net so route_pass seeds its clean connections instead of full rip-up.
    std::vector<uint8_t> cap_whole_ripup_;
    // 1-based negotiation pass index when cap_whole_ripup_[u] first triggered (0 if never).
    std::vector<int> cap_whole_ripup_iter_;
    // Plan item 87 (Step C12): per-net solo-probe cache validated against routed count, tree
    // geometry hash, and unreachable flags (invalidated whenever pass rollback restores states).
    struct SoloProbeCache {
        bool valid = false;
        int routed = -1;
        uint64_t tree_hash = 0;
        std::vector<uint8_t> unreachable;
    };
    static uint64_t hash_net_tree(const NetState& st);
    static bool solo_probe_cache_matches(const SoloProbeCache& cache, const NetState& st);
    static void solo_probe_cache_record(SoloProbeCache& cache, const NetState& st);
    // Plan item 87 (Step C12): pass-rollback evaluation state machine shared by negotiate() and tests.
    struct PassRollbackState {
        long long rb_routed = -1;
        std::size_t rb_conflicts = std::numeric_limits<std::size_t>::max();
        long long rb_vertices = std::numeric_limits<long long>::max();
        bool has_snapshot = false;
        std::size_t best_conflicts = std::numeric_limits<std::size_t>::max();
        long long best_vertices = std::numeric_limits<long long>::max();
        int since_best = 0;
        int consecutive_rollbacks = 0;
        int no_progress_streak = 0;
    };
    enum class PassRollbackAction { Keep, SaveSnapshot, Rollback };
    static PassRollbackAction eval_pass_rollback(PassRollbackState& s, int iter, long long cur_routed,
                                                 std::size_t cur_conflicts, long long cur_vertices);
    void negotiate(RouteResult& res, long long test_budget);

    // ------------------------------------------------------------- endgame
    // What the endgame and the second chance did, for negotiate()'s notes.
    struct EndgameTally {
        int resolved = 0, clashes = 0, partial = 0, trimmed = 0, penalised_wins = 0;
        int forbid_retries = 0, forbid_exhausted = 0;  // reverse-conflict re-searches (see reverse_bar.hpp)
    };

    // Endgame: settle conflicts one net at a time. The cheapest conflicting net (fewest
    // connections, then most conflicts) is ripped up and rerouted without sharing, keeping
    // whatever part of it still fits. Conflicts only ever decrease, so this terminates.
    void settle_conflicts(Ctx& cx, const std::vector<int>& order, EndgameTally& t);
    // Plan item 81 (Step MC9): deterministic spatial/RND-wave parallel endgame and second chance
    // using sparse per-worker RepairOverlay and canonical net-order conflict-free commit.
    void settle_conflicts_parallel(Ctx& cx, const std::vector<int>& order, EndgameTally& t);
    void second_chance_parallel(Ctx& cx, const std::vector<int>& order, int first_pass, EndgameTally& t);
    bool ov_introduced_conflicts(const Ctx& cx, int net, const std::vector<int>& base_conflicts,
                                 const std::vector<std::pair<int, int>>& refreshed) const;
    std::function<void(int)> test_endgame_worker_hook_;
    // Plan item 87 (Step C12): post-negotiation rollback + settle_conflicts preserving a
    // conflict-free final pass whenever settling a higher-routed conflicted snapshot loses
    // connections. Returns true iff the clean fallback was restored.
    bool settle_with_rollback_fallback(Ctx& cx, const std::vector<int>& order, const std::vector<NetState>& rb_states,
                                       long long rb_routed, std::size_t rb_conflicts, std::size_t last_conflicts,
                                       EndgameTally& t);

    // Second chance for incomplete nets now that the board has settled: first extend the
    // net's existing tree, then try routing it afresh.
    void second_chance(Ctx& cx, const std::vector<int>& order, int first_pass, EndgameTally& t);
    // The second chance of order[at]. only_pass >= 0 (a replica): that pass alone, as the loop
    // runs it when no earlier pass of the net kept anything.
    void second_chance_net(Ctx& cx, const std::vector<int>& order, std::size_t at, int first_pass, EndgameTally& t,
                           int only_pass, std::vector<int>* denied = nullptr);
    // Plan item 39: if a penalised second-chance search routed both clean and conflicting pads,
    // keep its clean component when it still adds connections without introducing conflicts.
    bool keep_clean_part(int net, const NetState& saved);
    // Plan item 39: bounded strict 0-conflict clear-path recovery on the exact occupancy map
    // for nets denied cleanup's second chance when the shared post-negotiation budget ran out.
    void starved_clear_pass(Ctx& cx, const std::vector<int>& nets, EndgameTally& t, long long reserve);

    // ------------------------------------------------------------- rip-up repair
    // Undo log: every state change made by a repair is recorded so that a failed attempt,
    // at any depth, restores the board (states and stamps) exactly.
    std::vector<Undo> undo_;

    void ov_stamp_net(Ctx& cx, int net, int delta) const;
    bool repair_extra_left(Ctx& cx);
    void change_begin(Ctx& cx, int net);
    void undo_to(Ctx& cx, std::size_t mark);
    long long total_routed() const;
    long long total_routed(const Ctx& cx) const;
    // Cell box around everything the undo log changed since `mark` (old and new copper),
    // widened by the farthest any stamp reaches: outside it no conflict count can change.
    // Returns false when nothing changed.
    bool change_box(const Ctx& cx, std::size_t mark, int bx[4]) const;
    void empty_box(int bx[4]) const { bx[0] = nx_, bx[1] = ny_, bx[2] = -1, bx[3] = -1; }
    void grow_box(const NetState& st, int bx[4]) const;
    // Widen a box by the stamp reach; false (box unchanged) when it is empty.
    bool widen_box(int bx[4]) const;
    bool touches(const Ctx& cx, int net, const int bx[4]) const;
    // Conflict count inside bx of every net with copper there (others 0).
    std::vector<int> conflicts_in_box(const Ctx& cx, const int bx[4]) const;
    // The board was conflict-free at `mark`: is it still? Only copper near the changes can
    // have gained conflicts.
    bool clean_since(const Ctx& cx, std::size_t mark) const;
    // Reroute a stamped net. mode: 0 from its clean part, 1 afresh (both without sharing),
    // 2 and 3 the same with sharing allowed but priced above any detour. The net is left
    // stamped; returns false (doing nothing) for mode 0/2 when it has no clean part.
    long long repair_attempts_ = 0, repair_reroutes_ = 0;
    long long repair_locked_rejects_ = 0, repair_many_rejects_ = 0, repair_barred_searches_ = 0;  // repair_net results undone, by cause
    uint32_t repair_forbid_base_ = 0;
    bool reroute(Ctx& cx, int net, int mode);

    // Reroute net b (stamped) in the first way that is clean (b crosses nothing and no other
    // net gains a conflict, compared in the box around b's old and new copper) and routes at
    // least `target` connections, else the clean way that routes the most if that beats
    // `floor`. Tries its clean part first, then afresh; without, then with penalised sharing.
    // Returns false, leaving b as it was, if no way qualifies.
    bool place_net(Ctx& cx, int b, int target, int floor);

    // Repair attempt for incomplete net `n` (endgame, hard mode, conflict-free board): kept
    // if the board then routes more connections in total and is still conflict-free.
    bool try_rip_up(Ctx& cx, int n);
    // try_rip_up would return at once: the net's last attempt failed and no repair since has
    // changed the board where it worked.
    bool repair_waits(int n) const;
    // One round of repair over the nets in order; returns how many it improved.
    int repair_round(Ctx& cx, const std::vector<int>& order, int round);
    int repair_round_parallel(Ctx& cx, const std::vector<int>& order, int round);
    std::vector<RepairBox> repair_fail_, repair_wins_;
    static bool boxes_overlap(const int a[4], const int b[4]);

    // Route `n` further through the nets in its way, then reroute those around it. Leaves the
    // board conflict-free: either with n improved, or exactly as it was (returns false).
    bool repair_net(Ctx& cx, int n, int depth, std::vector<int>& locked);

    // Steps C4 & C5 (plan items 14 & 53): witnessed-neighbourhood legal-approach repair and
    // bounded multi-tree regional repair (implemented in router_repair.cpp).
    int witnessed_repair_mode_ = -1;       // -1 = default on, 0 = off, 1 = on
    long long test_witnessed_budget_ = -1; // -1 = default bounded share
    int witnessed_repair_passes_ = 0;
    WitnessedRepairStats witnessed_stats_;
    struct WitnessApproach {
        int pad = -1;
        std::vector<int> nodes;
        std::vector<uint8_t> narrow;
        std::vector<int> blockers;
        int vias = 0;
    };
    double effective_min_width(int net) const;
    bool conn_width_floor_ok(int net, const Conn& c) const;
    bool state_width_floor_ok(int net, const NetState& st) const;
    std::vector<int> pad_components(int net, const NetState& st) const;
    int routed_count_from_state(int net, const NetState& st) const;
    bool preserves_joined_components(int net, const std::vector<int>& before_comp,
                                     const std::vector<int>& after_comp) const;
    void local_rip_conns(int net, const NetState& st, const int rbox[4], std::vector<Conn>& kept_conns) const;
    void window_rip_conns(int net, const NetState& st, const int wbox[4], std::vector<Conn>& kept_conns,
                          const int* hit_box = nullptr) const;
    bool reconnect_multi_tree(Ctx& cx, int net, const std::vector<Conn>& kept_conns, const std::vector<int>& before_comp,
                              int before_routed, bool connect_open, long long search_cap, bool allow_sharing,
                              bool exact_hard_mode, const int* focus_box, int& merges_done,
                              bool clip_to_focus = false, int first_pad = -1);
    void collect_path_blockers(int net, const std::vector<int>& path, const std::vector<uint8_t>& narrow,
                               std::vector<int>& blockers_out, int cbox[4]) const;
    void enumerate_legal_approaches(Ctx& cx, int net, std::size_t pad_k, std::vector<WitnessApproach>& out);
    bool try_witnessed_approach_repair(Ctx& cx, int target, const std::vector<int>& target_before_comp,
                                       int target_before_routed, const std::vector<std::size_t>& open_pads,
                                       const std::vector<int>& witness_blockers, const int wbox[4],
                                       long long budget_end);
    bool try_regional_multitree_repair(Ctx& cx, int target, const std::vector<int>& witness_blockers,
                                       const int conflict_box[4], const int path_box[4], long long budget_end);
    bool try_witnessed_net(Ctx& cx, int net, long long budget_end);
    long long count_walled_in_pins(Ctx& cx, const int bx[4], int skip_net);
    int witnessed_repair_pass(Ctx& cx, const std::vector<int>& order, int round);
    bool repair_candidate(Ctx& cx, int n, const int* box, bool share, long long cap, NetState& candidate);
    bool local_blocker_eligible(int n) const;
    void local_blocker_repair_pass(RouteResult& res);
    friend struct LocalBlockerRepairTest;
    void conflict_repair_pass(RouteResult& res);
    void core_grow_pass(RouteResult& res);
    void attach_conflict_repair_explanations(RouteResult& res);
    std::vector<ScopedUnroutedCore> conflict_repair_cores_;
    friend struct ConflictRepairTest;
    friend struct CoreGrowTest;
    friend struct SenseTapRepairTest;

    // ------------------------------------------------ plan item 13 (router_speculate.cpp)
    // The second chance and repair take the incomplete nets one at a time, and most attempts
    // leave the board as it was. A *unit* is one such attempt: a pass of one net's second
    // chance, or one net's try_rip_up. The units that will follow the one the routing thread
    // is on, if nothing changes, are run ahead by a crew of threads, each on a replica (a
    // second router with maps of its own, brought to this router's state). A replica writes
    // down what each of its route_net_from calls found. When the routing thread reaches such a
    // unit it runs the unit's own code as always and takes the answers of route_net_from from
    // the replica's log: the same stamps, the same conflict checks, the same budget, in the
    // same order, without the searches. A unit that changes the board cancels every unit
    // started ahead of it. So the routes, the expansions counted and the budget are those of a
    // run with no replica, whatever the thread count.
    //
    // Threads. The routing thread holds spec_state_mu_ exclusively from the crew's start to
    // spec_finish, except while it waits in spec_yield or for a unit ahead: only then may a
    // crew thread hold it shared, which it does while (and only while) it copies this
    // router's state into its replica. Everything else a crew thread touches is its replica,
    // its task and the crew's queue (under the crew's mutex).
    static constexpr int kSpecSecond = 1, kSpecRepair = 2;
    static constexpr int kSpecMaxWidth = 8;  // units side by side when --speculate is not given
    struct SpecKey {
        int kind = 0, net = -1;
        int pass = 0;  // second chance: the pass; repair: the round
        int arg = 0;   // second chance: first_pass
        bool operator==(const SpecKey&) const = default;
    };
    // What a route_net_from call reads besides the board and its arguments.
    struct SpecMode {
        bool hard = false, penalised = false, want_clean = false, forbid_on = false;
        float pres = 0;
        double via_cost = 0;
        uint64_t forbid_bars = 0;
        bool operator==(const SpecMode&) const = default;
    };
    // The counters of a context that a route_net_from call adds to.
    static constexpr long long Ctx::* kSpecCounts[] = {
        &Ctx::expansions,   &Ctx::searches,          &Ctx::corridor_searches,  &Ctx::corridor_hits, &Ctx::coarse_expansions,
        &Ctx::heur_expansions, &Ctx::exact_checks,   &Ctx::edge_lookups,       &Ctx::edge_misses,   &Ctx::via_checks,
        &Ctx::class_edge_misses, &Ctx::disk_lookups, &Ctx::disk_misses,        &Ctx::occ_lookups,   &Ctx::occ_misses,
        &Ctx::self_class_compared, &Ctx::self_class_bad, &Ctx::zone_skips,     &Ctx::free_skips,    &Ctx::known_fail_expansions,
        &Ctx::search_nodes};
    static constexpr std::size_t kSpecCountN = sizeof(kSpecCounts) / sizeof(kSpecCounts[0]);
    static constexpr std::size_t kSpecSelfCompared = 15, kSpecSelfBad = 16;  // their places in kSpecCounts
    struct SpecCall {
        int net = -1;
        SpecMode mode;
        std::vector<Conn> seed;
        std::vector<uint8_t> pads, unreachable;  // the call's arguments and the net's flags before it
        NetState after;                          // the net's state when the call returned
        std::array<long long, kSpecCountN> counts{};
        SearchRepeats rep;
        LegalityCounts legality;
        TargetFailureCounts target_failures;
        ConnectionAttempts connections;
        std::vector<Ctx::SpecSeen> seen;
        std::vector<SearchRec> top;
        long long work() const { return counts[0] + counts[4]; }  // as PhaseProfile::expansions counts
    };
    struct SpecLog {
        SpecKey key;
        std::vector<SpecCall> calls;
        std::size_t next = 0;    // the first call not yet taken
        long long used = 0;      // budgeted expansions the unit spent (extra_used_)
        long long work = 0;      // expansions of all its calls
        bool starved = false;    // it met the end of the budget
        bool stopped = false;    // it met the time limit or a cancel
    };
    // A unit handed to the crew. `cancel` is set by the routing thread and read by the crew;
    // the rest is the crew's until `done` (set under the crew's mutex), then the routing thread's.
    struct SpecTask {
        SpecKey key;
        SpecLog log;
        std::atomic<bool> cancel{false};
        bool active = false;  // under crew mutex
        std::optional<std::chrono::steady_clock::time_point> cancelled_active_at;
        bool done = false;
    };
    struct SpecCrew;  // router_speculate.cpp
    struct SpecCrewDeleter {
        void operator()(SpecCrew* c) const;
    };
    using SpecPredict = std::function<void(std::vector<SpecKey>&, std::size_t)>;
    const GridRouter* spec_master_ = nullptr;         // set on a replica
    const std::atomic<bool>* spec_cancel_ = nullptr;  // a replica: its unit is no longer wanted
    std::shared_mutex spec_state_mu_;
    bool spec_locked_ = false;                     // the routing thread holds spec_state_mu_
    std::unique_ptr<SpecCrew, SpecCrewDeleter> spec_crew_;
    std::deque<std::shared_ptr<SpecTask>> spec_pending_;  // the units ahead, in the order foreseen
    SpecLog* replay_ = nullptr;         // the routing thread: the log the unit under way takes from
    SpecLog* record_ = nullptr;         // a replica: the log the unit under way writes
    mutable bool spec_starved_ = false;
    long long spec_warm_ = 0;           // expansions units cost before the crew was started
    int spec_width() const;
    // Runs the unit `key` (body): from the crew's log of it when there is a good one, and
    // otherwise itself. Either way the units `predict` names are handed to the crew first.
    void spec_unit(const SpecKey& key, const SpecPredict& predict, const std::function<void()>& body);
    std::shared_ptr<SpecTask> spec_take(const SpecKey& key);
    // The board changed, or a phase ended: nothing started ahead holds any more.
    void spec_drop_all();
    // Lets the crew threads that wait to copy this router's state do so; with `until`, also
    // waits for that task to be done.
    void spec_yield(const SpecTask* until = nullptr);
    // No unit ahead is wanted any more and no crew thread will read this router again.
    void spec_finish();
    void spec_close_phase();
    void spec_report(RouteResult& res) const;  // the replicas, and what their own self-checks found
    void replica_options(RouterOptions& o, RouterOptions& raw) const;
    std::unique_ptr<GridRouter> make_replica(const RouterOptions& o, const RouterOptions& raw) const;
    void spec_prepare();
    bool spec_synced_ = false;  // a replica: it has been brought to the router's state once
    void spec_sync(const GridRouter& m);
    SpecLog spec_run(const SpecKey& key);
    SpecMode spec_mode(const Ctx& cx) const;
    bool spec_replay_call(Ctx& cx, int net, const std::vector<Conn>& seed, const std::vector<uint8_t>& pads);
    void spec_record_call(Ctx& cx, int net, std::vector<Conn> seed, std::vector<uint8_t> pads);
    void predict_second(const std::vector<int>& order, std::size_t at, int pass, bool has_seed, int first_pass,
                        std::vector<SpecKey>& out, std::size_t max) const;
    void predict_repair(const std::vector<int>& order, std::size_t at, int round, std::vector<SpecKey>& out,
                        std::size_t max) const;

    // Plan item 64 (Step S6): self-contained outcome of one worker's parallel repair attempt.
    struct RepairAttemptResult {
        bool skipped = true;
        bool aborted = false;
        bool stopped = false;
        bool starved = false;
        bool won = false;
        long long used = 0;
        int inner_denials = 0;
        long long attempts = 0, reroutes = 0;
        long long locked_rejects = 0, many_rejects = 0, barred_searches = 0;
        long long stamps = 0, conflict_calls = 0;
        uint32_t forbid_seq = 0;
        RepairBox box;
        std::vector<Undo> changes;
        std::array<long long, kSpecCountN> counts{};
        SearchRepeats rep;
        LegalityCounts legality;
        TargetFailureCounts target_failures;
        ConnectionAttempts connections;
        std::vector<Ctx::SpecSeen> seen;
        std::vector<SearchRec> top;
    };
    RepairAttemptResult run_repair_attempt(Ctx& cx, int net, long long base_routed, long long budget_rem,
                                           std::size_t my_k, const std::atomic<std::size_t>* cancel_at);

    // Keep the clean part of a stamped net: drop its conflicting connections and return the
    // largest group of pads that the remaining connections still join, plus those
    // connections. Returns false when there is nothing worth keeping (no conflicting
    // connection, or no clean one).
    bool clean_seed(int net, std::vector<Conn>& seed_conns, std::vector<uint8_t>& seed_pads,
                    bool need_conflict = true, const Ctx* cx = nullptr) const;

    // Vias and track length of a net's current routing (length in cells).
    std::pair<int, double> via_len(int net, const Ctx* cx = nullptr) const;

    // Clean-up pass: each net with vias is rerouted on the settled board, without sharing and
    // with vias priced higher. The new routing is kept only if it routes as much, introduces
    // no conflict, and has fewer vias (or as many and less track). Nets are taken in order, so
    // the result is deterministic. Via-pair removal and the elevated reroute are
    // reduce_layer_changes, after clean-up's second chance.
    void cleanup(RouteResult& res, const std::vector<int>& order);
    // Plan item 1101: deterministic connected-trunk F.Cu/B.Cu layer-flip & paired-via elimination pass.
    int flip_connected_trunks(RouteResult& res, const std::vector<int>& order, long long limit_exp);
    // Number of vias removed by pair removal and the elevated via-cost reroute.
    int reduce_layer_changes(RouteResult& res, const std::vector<int>& order);
    // RAII guard that temporarily saves and clears all non-zero negotiation history entries
    // via blk_nz_h_ and restores them on exit (used by reduce_layer_changes).
    struct ScopedHistoryClear {
        GridRouter* self = nullptr;
        std::vector<std::pair<std::size_t, float>> saved;
        explicit ScopedHistoryClear(GridRouter* r);
        ~ScopedHistoryClear();
        ScopedHistoryClear(const ScopedHistoryClear&) = delete;
        ScopedHistoryClear& operator=(const ScopedHistoryClear&) = delete;
    };
    // Every on-board pad has copper on every signal layer (a through-hole-only net).
    bool through_hole_only(int net) const;
    // The next A-B-A via pair on `net` whose B-run is not shared with another connection.
    // `skip` holds (connection, entry node, exit node) pairs already rejected.
    bool next_return_pair(int net, const std::vector<std::array<int, 3>>& skip, int& ci, std::size_t& i, std::size_t& j,
                          const Ctx* cx = nullptr) const;
    bool has_return_pair(int net) const;
    void restore_stamped(int net, NetState saved, const std::vector<std::pair<int, int>>& saved_c);
    int remove_return_pairs(RouteResult& res, const std::vector<int>& order, long long limit_exp);
    // Partition net's pads and connections (excluding skip_ci) into the two components joined by skip_ci.
    bool split_without_conn(int net, int skip_ci, std::vector<int>& comp_a, std::vector<int>& comp_b,
                            const Ctx* cx = nullptr) const;
    // Overlay-aware helper for parallel layer-change reroute (router_cleanup.cpp).
    int conflicts_of(const Ctx& cx, int net) const;
    // Returns how many vias the elevated reroute removed; sets hit_budget when limit_exp stops it.
    int reroute_layer_changes(RouteResult& res, const std::vector<int>& order, long long limit_exp, bool& hit_budget);
    int reroute_layer_changes_parallel(RouteResult& res, const std::vector<int>& order, long long limit_exp, bool& hit_budget);

    // Set a net's state to just the given clean connections (from clean_seed): the pads they
    // join count as routed, the rest are left unrouted.
    void seed_state(int net, const NetState& base, const std::vector<Conn>& seed, const std::vector<uint8_t>& pads);

    // Widened cell box of `net`'s current copper; false when it has no routed connections.
    bool net_widen_box(int net, int bx[4]) const;

    // After unstamping `skip`, update net_conflicts_ for every conflicting net whose box overlaps
    // `bx`. When `saved` is non-null, records (net, previous_count) for any entry that changed.
    void refresh_conflicts_near(int skip, const int bx[4], std::vector<std::pair<int, int>>* saved);

    // RouterOptions::self_check (tests only; each returns at once when it is off).
    // With `skip` ripped up: is net_conflicts_ the fresh count of every other routed net? That
    // is what the endgame, the second chance and clean-up take as "before".
    void check_conflicts_before(int skip) const;
    // Are the 2D via maps, their block counts, every net's box and the occupancy maps what a
    // from-scratch pass over the routed nets gives? Call with every routed net stamped.
    void check_maps() const;
public:
    // Tests only (kr::self_check_long_steps): set the board up as run() does, then stamp one
    // path as unit steps and as runs given by their ends, and compare the occupancy maps.
    SelfCheck probe_long_steps();
    // Tests only: inspect bounded clearance disk and stamp table storage sizes.
    ClearanceStorageStats clearance_storage_stats() const;
    // Tests only: prepare grid and stamp tables without routing, returning storage stats.
    bool prepare_for_test(RouteResult& res);
    // The regression test supplies a tree before the parallel pass removes vias.
    friend struct ViaReductionTest;
    // The regression test for plan item 231 supplies a tree that has a free end.
    friend struct FreeEndTest;
    // Tests only: run spread_history on a prepared router and copy out hist_.
    bool probe_spread_history(RouteResult& res, const std::vector<std::pair<int, std::vector<int>>>& found, float step,
                              std::vector<float>& hist_out);
    static constexpr long long kSoloProbePerNetBudget = 200000;
    static constexpr long long kSoloProbeTotalBudget = 2000000;
    // Tests only: run probe_solo_unroutable on a prepared router (optionally routing `net`
    // solo first and/or seeding initial unreachable flags) and return the probe outcome,
    // reachable_conns, resulting flags, and probe expansions used.
    bool probe_solo_unroutable_for_test(RouteResult& res, int net, const std::vector<uint8_t>& init_unreach,
                                        int& reachable_out, std::vector<uint8_t>& unreach_out,
                                        bool route_first = false, long long exp_budget = kSoloProbePerNetBudget,
                                        long long* exp_used_out = nullptr, long long* comp_visits_out = nullptr);
    // Tests only: run negotiation and copy out cap_whole_ripup_iter_ (1-based pass per net).
    bool probe_prune_ripup_cap_for_test(RouteResult& res, std::vector<int>& cap_pass_out);
    // Tests only: exercise settle_with_rollback_fallback on a prepared router with a clean or
    // low-conflict final state (clean_nets routed) vs a higher-routed conflicted snapshot.
    bool probe_clean_fallback_for_test(RouteResult& res, const std::vector<int>& clean_nets,
                                       const std::vector<int>& conflicted_nets, long long& settled_routed_out,
                                       bool& fallback_restored_out, bool allow_conflicted_final = false,
                                       std::size_t* last_conflicts_out = nullptr);
    // Tests only: expose SoloProbeCache helpers for cache-validation / rollback-invalidation tests.
    using TestSoloProbeCache = SoloProbeCache;
    static bool solo_probe_cache_matches_for_test(const SoloProbeCache& cache, const NetState& st) {
        return solo_probe_cache_matches(cache, st);
    }
    static void solo_probe_cache_record_for_test(SoloProbeCache& cache, const NetState& st) {
        solo_probe_cache_record(cache, st);
    }
    // Tests only: expose PassRollbackState / PassRollbackAction evaluation for unit testing.
    using TestPassRollbackState = PassRollbackState;
    using TestPassRollbackAction = PassRollbackAction;
    static PassRollbackAction eval_pass_rollback_for_test(PassRollbackState& s, int iter, long long cur_routed,
                                                          std::size_t cur_conflicts, long long cur_vertices) {
        return eval_pass_rollback(s, iter, cur_routed, cur_conflicts, cur_vertices);
    }
private:
    // run()'s setup, up to the point where routing starts. False when there is no grid.
    bool prepare(RouteResult& res);
    // The cell box of a net's nodes ({nx_, ny_, -1, -1} when it has none).
    std::array<int, 4> box_of(int net) const;
    // Stamp one track segment of any length by distance (the general rule the stamp tables are
    // built from): `touch(i, c, x, y, exact)` is called for each cell in reach.
    template <class F>
    void stamp_segment_by_distance(int l, int x, int y, int x2, int y2, double rs, double tx, F&& touch) const {
        const double mc = m_ / g_;
        const int r = std::min(detail::ceil_to_cell(rs + mc + tx), std::max(nx_, ny_));
        for (int yy = std::max(0, std::min(y, y2) - r); yy <= std::min(ny_ - 1, std::max(y, y2) + r); ++yy)
            for (int xx = std::max(0, std::min(x, x2) - r); xx <= std::min(nx_ - 1, std::max(x, x2) + r); ++xx) {
                const double d = dist_point_segment({double(xx), double(yy)}, {double(x), double(y)}, {double(x2), double(y2)});
                if (d > rs + mc + tx + 1e-9) continue;
                const std::size_t c = static_cast<std::size_t>(yy) * nx_ + static_cast<std::size_t>(xx);
                touch(static_cast<std::size_t>(l) * layer_cells_ + c, c, xx, yy, d <= rs + 1e-9);
            }
    }
    mutable SelfCheck self_;

    // Hard mode only checks the rerouted net's own vertices; the reverse direction (others'
    // vertices near its new segments) is checked here. Only conflicts this net introduced
    // count: conflicts other pairs already had are left for their own turn.
    bool introduced_conflicts(int net, const std::vector<int>& before) const;

    // ------------------------------------------------------------- export
    void export_result(RouteResult& res);
    // Re-check final routed copper with KiCad's contact rule so open connections are never counted routed.
    void reconcile_copper_connectivity(RouteResult& res) const;
    // A state with only a part of the net's copper needs trim = false, because its path can end on copper that is not in it.
    void export_copper(std::size_t ni, const NetState& st, NetRoute& out, bool trim = true) const;
    // Copy the net's connections to `out` without their free ends. False (and no copy) when the
    // net has no free end.
    bool trim_free_ends(int net, const std::vector<Conn>& conns, std::vector<Conn>& out) const;

    // Why a net is incomplete: one (pad index, reason) per pad the routing doesn't join.
    std::vector<std::pair<std::size_t, std::string>> pad_reasons(int net, const std::vector<uint8_t>& joined) const;

    void add_via_contacts(int net, const Conn& c, std::vector<uint8_t>& joined) const;
    std::vector<uint8_t> joined_pads(int net) const;

    // Why a net is incomplete, pad by pad, grouped into one line per reason.
    std::vector<std::string> unrouted_reasons(int net, const std::vector<uint8_t>& joined) const;

    // Failure diagnostics for incomplete nets (RouterOptions::explain_unrouted), run after
    // pull-tight so every path is searched and checked against the copper the board ends with.
    void explain_unrouted_nets(RouteResult& res, const std::vector<std::vector<std::vector<Vec2>>>* pre_smooth,
                               const std::vector<std::size_t>* smoothed_wire_counts = nullptr);
    void sync_smoothed_copper(const RouteResult& res, const std::vector<std::vector<std::vector<Vec2>>>& pre_smooth,
                              const std::vector<std::size_t>* smoothed_wire_counts = nullptr);

    // A worker owns one job at a time. Only the routing thread stamps trial paths
    // and runs the scoped solver, after the batch (immediately for serial runs).
    struct ExplainWitness {
        std::size_t pad;
        std::size_t index;
        Conn path;
        std::vector<ContendedResource> cells;
    };
    struct ExplainJob {
        int net;
        std::vector<std::pair<std::size_t, std::string>> reasons;
        std::vector<uint8_t> joined;
        std::vector<int> tree;
        std::vector<UnroutedExplain> explanations;
        std::vector<ExplainWitness> witnesses;
    };
    void explain_net(Ctx& cx, ExplainJob& job);
    void finish_explain_witness(const ExplainJob& job, const ExplainWitness& witness, UnroutedExplain& e);

    // Conflicts of a candidate path of `net` (unstamped) against the other nets' copper, and
    // which nets cause them: a net blocks a vertex if removing its stamp lowers the count of
    // any cell in that vertex's conflict disk.
    void explain_path(const Ctx& cx, int net, const std::vector<int>& path, const std::vector<uint8_t>& narrow,
                      UnroutedExplain& e, std::vector<ContendedResource>* grid_cells);

    // Plan item 229: cached board-level logical obstacle index for bare-board proof attribution
    // (built lazily on the first bare-board proof; untouched during normal routing).
    struct BareLogicalObstacle {
        enum class Kind { Pad, Keepout, Hole, BoardEdge, ViaRule, LayerLimit };
        Kind kind = Kind::Keepout;
        std::string id;
        std::string ref;
        int net = -1;
        int layer = -1;
        Vec2 pos{0.0, 0.0};
        bool has_pos = false;
        std::string detail;
        int pad_index = -1;
    };
    struct BareObstacleTable {
        bool built = false;
        std::vector<BareLogicalObstacle> objects;
        std::vector<int> item_to_obj;
        std::vector<uint8_t> boundary_holes;
        std::vector<int> cutout_obj_ids;  // parallel to b_.cutouts, then inner boundary hole loops
        int board_edge_obj = -1;
        int no_via_padstack_obj = -1;
        int vias_forbidden_obj = -1;
        int via_in_pad_obj = -1;
        int via_span_obj = -1;
        int via_dru_obj = -1;
        std::vector<int> power_layer_obj;
        std::vector<int> net_layer_obj;
        std::vector<int> dru_layer_obj;
    };
    BareObstacleTable bare_obs_table_;

    void ensure_bare_obstacle_table();
    std::vector<BareBoardObstacle> explain_bare_board_obstacles(int net, std::size_t pad_idx,
                                                                const std::vector<int>& pad_terms,
                                                                const std::vector<int>& tree);

    // Plan item 130: build a bounded-window minimal UNSAT core (or explicit stated reason)
    // for one open pad without modifying any routed copper or permanent NetState.
    void explain_scoped_window_core(int net, std::size_t pad_idx, const std::vector<int>& tree,
                                    const std::vector<int>& path, const std::vector<uint8_t>& narrow,
                                    UnroutedExplain& e, const std::vector<ContendedResource>& grid_cells);

    // The reverse direction: other nets' vertices the path would put in conflict. Where the
    // path crosses a net this mirrors explain_path; where a net's conflict disk reaches
    // further than this net's (a wider or higher-clearance class) it is the only sign, and
    // introduced_conflicts rejects such a path even when its own vertices are clean. `net`
    // must be unstamped; the path alone is stamped, so only what it adds is counted. Merges
    // into e.blockers, so a net seen only this way is named too.
    void explain_reverse(int net, const std::vector<int>& path, const std::vector<uint8_t>& narrow, UnroutedExplain& e);

    // Split a same-layer run into wires of constant width: a segment is narrow when either
    // end lies in a neck-down zone.
    void emit_wires(const std::vector<int>& run, const std::vector<uint8_t>& nar, double wide, double narrow_w,
                    const std::set<int>& keep, std::vector<RoutedWire>& out) const;

    RoutedWire make_wire(const std::vector<int>& run, double width, const std::set<int>& keep) const;
};

}  // namespace kr::grid_router
