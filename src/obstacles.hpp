// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Internal: static obstacles (pads, keepouts, fixed copper, board edge) and a
// bucketed spatial index over them. Shared by the router and the verifier.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <type_traits>
#include <utility>
#include <vector>

#include "kr/board.hpp"
#include "kr/router.hpp"

namespace kr::detail {

struct StaticItem {
    // Keepout: no copper at all. WireKeepout: no tracks (vias may pass). ViaKeepout: no vias.
    // MaskKeepout: solder-mask opening on an outer layer; enforces mask clearance (not copper
    // or via-hole clearance) against tracks and vias, optionally exempting `net` when only
    // pads of that single net are exposed in the opening.
    enum class Kind { Pad, Keepout, FixedCopper, Edge, ViaKeepout, WireKeepout, MaskKeepout };
    Kind kind = Kind::Pad;
    int layer = -1;        // -1 = all layers
    int net = -1;          // owning/allowed net, -1 = none (blocks every net)
    double clearance = 0;  // clearance of the owning net or MaskKeepout (0 for edge/ordinary keepout)
    bool multilayer = false;
    double drill = 0;      // > 0: this item is the drilled hole of an existing via
    Shape shape;
    double mask_via_clearance = 0;
    std::string name{};      // optional obstacle label (e.g. graphic source) for terminal diagnostics
    double pad_floor = 0;  // local floor including static margin, zero when absent
    bool pad_hole = false; // shape is the bore of an overridden pad, possibly a slot
    bool is_cutout = false; // true when Kind::Edge comes from Board::cutouts (never relaxed by edge-pad windows)
};

// Effective clearance of a net: the board-wide floor, plus the safety margin.
double net_clearance(const Board& b, int net, const RouterOptions& opt);

// Options with the safety margin folded into the edge and hole rules. Copper clearances get
// it inside net_clearance(); apply this exactly once at each public entry point.
RouterOptions with_margin(const RouterOptions& opt);

// Margin actually kept between routed copper of different nets: routed_margin_um, but at
// least twice the session's resolution unit (write_ses rounds every coordinate and width to
// it: KiCad's "um 10" is 0.1 um, but "mil 10" is 2.54 um), and at most clearance_margin_um.
double routed_margin(const Board& b, const RouterOptions& opt);

// How much less margin routed copper keeps from other routed copper than from everything
// else: clearance_margin_um - routed_margin(), never negative.
double static_extra_margin(const Board& b, const RouterOptions& opt);

// Clearance between this net's routed copper and another net's routed copper (with the
// smaller routed margin); net_clearance() applies to everything else.
double routed_clearance(const Board& b, int net, const RouterOptions& opt);

// A claimable mask aperture (Keepout::claimable) blocks nothing while routing: any one net may
// cross it, and verify_routes_raw() keeps one net per aperture. With `claimable_masks` they
// are included as closed MaskKeepouts, for passes that must not add a new claim (pull_tight).
std::vector<StaticItem> build_static_items(const Board& b, const RouterOptions& opt, bool claimable_masks = false);

// Routed nets reaching each claimable mask aperture beyond its first claimant, as violations
// naming only the extra net (net_b = -1), so the verifier's rollback removes it. The claimant
// kept is the net with the most routed connections (ties: the lower net index); an existing
// track or via of a net claims first.
void check_mask_claims(const Board& b, const RouteResult& r, const RouterOptions& opt, std::vector<Violation>& out);

// A claimable aperture more than one net reaches: the net kept (as above) and the others, each
// with where it first reaches the aperture. Apertures one net or none reaches are left out.
struct MaskClaim {
    std::size_t keepout = 0;  // index in Board::keepouts
    int keep = -1;
    std::vector<std::pair<int, Vec2>> extra;
};
std::vector<MaskClaim> contested_mask_claims(const Board& b, const RouteResult& r, const RouterOptions& opt);

// Straighten routed wires in place (see smooth.cpp); returns the number of wires changed.
// Options must already include the safety margin.
int pull_tight(const Board& b, RouteResult& r, const RouterOptions& opt,
               const std::vector<uint8_t>* skip_nets = nullptr);

// Compute final-copper clean-up audit metrics on surviving routed copper (`opt` without extra
// margin; the function applies `with_margin(opt)` for the close-run room check).
CopperAudit audit_copper(const Board& b, const RouteResult& r, const RouterOptions& opt);

// verify_routes() with options that already include the safety margin.
std::vector<Violation> verify_routes_raw(const Board& b, const RouteResult& r, const RouterOptions& opt);

class SpatialIndex;

// Local outline-clearance window for a pad deliberately placed at or straddling the board
// outline (edge-connector finger or castellated half-hole pad). Relaxes edge_clearance_um
// strictly against outer board boundaries (never board cutouts), strictly for the pad's own
// net and compatible layer, and strictly for track copper inside the pad's local entry window.
struct EdgePadOutlineWindow {
    int pad = -1;                  // index into Board::pads
    int net = -1;                  // owning net (>= 0)
    int layer = -1;                // copper layer (-1 = all layers)
    Shape pad_shape;               // pad copper shape touching/near the outer boundary
    Box window;                    // local entry window (pad bbox extended inward up to edge_clearance_um)
    bool crosses_outline = false;  // true if pad copper touches or crosses the outer outline
};

// Recognize edge-connector fingers and castellated half-hole pads whose copper touches,
// crosses, or lies within edge_clearance_um of Board::boundaries while still having on-board
// copper (excluding pads in board cutouts or wholly outside the board).
std::vector<EdgePadOutlineWindow> edge_pad_outline_windows(const Board& b, double edge_clearance_um);

// True when a non-via track `shape` of `(net, layer)` is exempted from `edge_clearance_um`
// against outer boundary edge `[edge_a, edge_b]` by one of `windows`.
bool edge_window_exempts(const std::vector<EdgePadOutlineWindow>& windows, int net, int layer, bool via,
                         const Shape& shape, Vec2 edge_a, Vec2 edge_b, double edge_clearance_um);

// Exact check of one piece of routed copper against a board's static items (pads, keepouts,
// existing copper, the edge, holes) and its outline: the verifier's own rules, built once
// and queried per item. `opt` must already include the margin (with_margin).
class StaticChecker {
public:
    StaticChecker(const Board& b, const RouterOptions& opt);
    ~StaticChecker();
    StaticChecker(const StaticChecker&) = delete;
    StaticChecker& operator=(const StaticChecker&) = delete;
    // Appends a Violation per rule broken. layer -1 = all layers (a via); drill > 0 = a via hole.
    void check(int net, int layer, bool via, const Shape& shape, double drill, std::vector<Violation>& out) const;
    bool clear(int net, int layer, bool via, const Shape& shape, double drill) const {
        std::vector<Violation> v;
        check(net, layer, via, shape, drill, v);
        return v.empty();
    }
    // Opt-in outline-window check: enforces all StaticChecker rules (including strict cutout
    // edge_clearance_um and foreign-net edge_clearance_um), relaxing outer-boundary
    // edge_clearance_um and outline containment ONLY inside matching EdgePadOutlineWindows.
    void check_with_edge_windows(int net, int layer, bool via, const Shape& shape, double drill,
                                 const std::vector<EdgePadOutlineWindow>& windows,
                                 std::vector<Violation>& out) const;
    bool clear_with_edge_windows(int net, int layer, bool via, const Shape& shape, double drill,
                                 const std::vector<EdgePadOutlineWindow>& windows) const {
        std::vector<Violation> v;
        check_with_edge_windows(net, layer, via, shape, drill, windows, v);
        return v.empty();
    }

private:
    const Board& b_;
    RouterOptions opt_;
    std::vector<StaticItem> statics_;
    SpatialIndex* sidx_;
    double max_c_ = 0;
};
// The bucket table of an index over `area`. Starting from `bucket` (1000 if it is not positive),
// the bucket size is doubled until the table has at most kMaxBuckets entries: one item far from
// the rest, such as a stray track metres off the board, must not make the table gigabytes. Sets
// nx and ny, each at least 1, and returns the size used. An area that is empty or not finite
// gets one bucket.
inline constexpr double kMaxBuckets = 4e6;

// floor(v) as an int, saturated to +-2^30 (NaN gives the low end). Casting a double outside int's
// range is undefined, and a cell or bucket index can be that far out when a coordinate in the DSN
// is metres off the board (fuzz/regressions/far-wire-cell-index.dsn). Every in-range value is
// unchanged, so no route moves; callers clamp to their grid as before, and the margin of 2^30
// leaves room for their +-1.
inline constexpr int kCellLimit = 1 << 30;
inline int floor_to_cell(double v) {
    if (!(v > -static_cast<double>(kCellLimit))) return -kCellLimit;
    if (!(v < static_cast<double>(kCellLimit))) return kCellLimit;
    return static_cast<int>(std::floor(v));
}
// ceil(v) as an int, saturated the same way (NaN gives the high end). For a reach in cells: a
// width or clearance far beyond the board made the stamp radius 8e43 cells
// (fuzz/regressions/huge-class-width.dsn).
inline int ceil_to_cell(double v) { return -floor_to_cell(-v); }
double bucket_grid(const Box& area, double bucket, int& nx, int& ny);

// Per-caller de-duplication state for SpatialIndex::query, so several threads can query
// the same index concurrently (each with its own scratch).
struct QueryScratch {
    std::vector<uint32_t> seen;
    uint32_t stamp = 0;
};

class SpatialIndex {
public:
    void build(const std::vector<Box>& boxes, double bucket);
    std::size_t size() const { return boxes_.size(); }
    const Box& box(int i) const { return boxes_[static_cast<std::size_t>(i)]; }

    // Calls f(i) once for every item whose box may intersect `q`. Thread-safe as long as
    // each concurrent caller passes its own scratch. If `f(i)` returns bool, returning false
    // stops the query immediately.
    template <class F>
    void query(const Box& q, QueryScratch& s, F&& f) const {
        if (boxes_.empty() || q.empty()) return;
        if (s.seen.size() != boxes_.size()) {
            s.seen.assign(boxes_.size(), 0u);
            s.stamp = 0;
        }
        int x0 = cx(q.x0), x1 = cx(q.x1), y0 = cy(q.y0), y1 = cy(q.y1);
        if (++s.stamp == 0) {  // wrapped: clear stale marks
            std::fill(s.seen.begin(), s.seen.end(), 0u);
            s.stamp = 1;
        }
        for (int y = y0; y <= y1; ++y) {
            const std::size_t row = static_cast<std::size_t>(y) * nx_;
            for (int x = x0; x <= x1; ++x) {
                const std::size_t c = row + static_cast<std::size_t>(x);
                const uint32_t end = cell_off_[c + 1];
                for (uint32_t k = cell_off_[c]; k < end; ++k) {
                    const int i = cell_items_[k];
                    if (s.seen[i] == s.stamp) continue;
                    s.seen[i] = s.stamp;
                    const Box& b = boxes_[i];
                    if (b.x1 < q.x0 || b.x0 > q.x1 || b.y1 < q.y0 || b.y0 > q.y1) continue;
                    if constexpr (std::is_same_v<decltype(f(i)), bool>) {
                        if (!f(i)) return;
                    } else {
                        f(i);
                    }
                }
            }
        }
    }

    // Single-threaded convenience overload using the index's own scratch.
    template <class F>
    void query(const Box& q, F&& f) const {
        query(q, own_, std::forward<F>(f));
    }

private:
    std::vector<Box> boxes_;
    // Compressed sparse row (CSR) bucket table: bucket c holds cell_items_[cell_off_[c]..cell_off_[c+1]).
    std::vector<uint32_t> cell_off_;
    std::vector<int> cell_items_;
    mutable QueryScratch own_;
    Box area_;
    double bucket_ = 1;
    int nx_ = 1, ny_ = 1;
    int cx(double x) const;
    int cy(double y) const;
};

// Convert the first `plane_count` pre-existing copper pour planes on `board` into hard
// obstacle-zone keepouts (shared by GridRouter::apply_obstacle_zones() and --initial-session
// import validation so both enforce identical --obstacle-zones rules).
void build_obstacle_zone_keepouts(const Board& board, std::size_t plane_count,
                                  std::vector<Keepout>& out_keepouts,
                                  std::vector<std::string>* out_notes = nullptr);

}  // namespace kr::detail
