// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Internal: static obstacles (pads, keepouts, fixed copper, board edge) and a
// bucketed spatial index over them. Shared by the router and the verifier.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <functional>
#include <vector>

#include "kr/board.hpp"
#include "kr/hole_spacing_scope.hpp"
#include "kr/router.hpp"

namespace kr {
struct KiCadPcb;
}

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
    bool rule_area = false;  // KiCad tests copper overlap, so only the static margin applies.
    bool multilayer = false;
    double drill = 0;      // > 0: this item is the drilled hole of an existing via
    Shape shape;
    double mask_via_clearance = 0;
    std::string name{};      // optional obstacle label (e.g. graphic source) for terminal diagnostics
    double pad_floor = 0;  // local floor including static margin, zero when absent
    bool pad_hole = false; // shape is the bore of an overridden pad, possibly a slot
    bool is_cutout = false; // true when Kind::Edge comes from Board::cutouts (never relaxed by edge-pad windows)
    bool is_hole = false;   // true when Kind::Keepout represents an NPTH mounting/drilled hole
    bool is_fixed_via = false;  // true when Kind::FixedCopper comes from Board::fixed_vias
    int pad_index = -1;  // use the pin origin to identify a pad in clearance reports
    int keepout_index = -1;        // index into Board::keepouts (-1 if not from a keepout)
    int cutout_index = -1;         // index into Board::cutouts or inner boundary loop (-1 if none)
    int pad_clearance_index = -1;  // index into Board::pad_clearances (-1 if none)
    int fixed_index = -1;  // Source wire, via or boundary loop for a diagnostic replay.
    double via_radius = 0;         // copper radius of a fixed drill for rule area tests
    int drill_first = -1, drill_last = -1;  // full drill span even for an item indexed on one layer
};

inline DruItemType static_item_dru_type(StaticItem::Kind kind, bool multilayer, bool is_fixed_via,
                                        double drill, bool pad_hole) {
    if (kind == StaticItem::Kind::Pad) {
        if (pad_hole) return DruItemType::Hole;
        return multilayer ? DruItemType::PTH : DruItemType::Pad;
    }
    if (kind == StaticItem::Kind::FixedCopper) {
        return (is_fixed_via || drill > 0.0) ? DruItemType::Via : DruItemType::Track;
    }
    return DruItemType::Track;
}

// Why a via cannot touch a pad of its own net.
inline const char* via_on_pad_reason(const Board& b) {
    return b.forbid_via_in_pad ? "via in a pad that the fabrication profile does not permit"
                               : "via drilled into a through-hole pad";
}

// Effective clearance of a net: the board-wide floor, plus the safety margin.
double net_clearance(const Board& b, int net, const RouterOptions& opt);

// KiCad also measures copper to the milled wall of a non-plated slot as a board edge.
inline double pad_hole_clearance(const PadClearance& pad, const RouterOptions& opt) {
    return pad.npth_slot ? std::max(opt.hole_clearance_um, opt.edge_clearance_um) : opt.hole_clearance_um;
}

// Both the flat and span-aware indexes use the same distances.
template <typename Item>
void set_keepout(Item& it, const Keepout& ko, const Board& b, const RouterOptions& opt) {
    it.kind = ko.kind == Keepout::Kind::Via    ? StaticItem::Kind::ViaKeepout
              : ko.kind == Keepout::Kind::Wire ? StaticItem::Kind::WireKeepout
              : ko.kind == Keepout::Kind::Mask ? StaticItem::Kind::MaskKeepout
              : ko.allowed_net >= 0            ? StaticItem::Kind::FixedCopper
                                               : StaticItem::Kind::Keepout;
    it.net = ko.allowed_net;
    it.shape = ko.shape;
    it.rule_area = ko.source == Keepout::Source::RuleArea;
    if (it.rule_area) {
        it.clearance = opt.clearance_margin_um;
    } else if (ko.kind == Keepout::Kind::Mask) {
        it.mask_via_clearance = std::max(ko.via_clearance, ko.clearance) + opt.clearance_margin_um;
        it.clearance = std::max(0.0, ko.clearance) + opt.clearance_margin_um;
    } else if (it.net >= 0) {
        it.clearance = net_clearance(b, it.net, opt);
    }
}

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

// Plan item 235: populate Board::pad_clearances from a native KiCadPcb (--pcb-in) for
// footprint-level and pad-level (clearance ...) overrides, unplated holes (np_thru_hole),
// and plated holes whose land does not cover hole_clearance_um. Merges cleanly with any
// existing HR_PAD_V1 records from the DSN without creating duplicates.
void apply_native_pad_clearances(Board& board, const KiCadPcb& pcb, double hole_clearance_um,
                                 double min_clearance_um = 0.0);

// A component hole has its own outer-layer limit. Do not raise the clearance
// of its land, a mechanical hole, an inner layer or the routing net's vias.
void add_fab_pth_clearances(Board& board, const KiCadPcb& pcb, double gap_um, const RouterOptions& opt);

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
// With fixed_owners, also include apertures that existing copper owns without a contest.
std::vector<MaskClaim> contested_mask_claims(const Board& b, const RouteResult& r, const RouterOptions& opt,
                                              bool fixed_owners = false);

// Straighten routed wires in place (see smooth.cpp); returns the number of wires changed.
// Options must already include the safety margin.
int pull_tight(const Board& b, RouteResult& r, const RouterOptions& opt,
               const std::vector<uint8_t>* skip_nets = nullptr,
               const std::function<bool()>& should_stop = {});

// Compute final-copper clean-up audit metrics on surviving routed copper (`opt` without extra
// margin; the function applies `with_margin(opt)` for the close-run room check).
CopperAudit audit_copper(const Board& b, const RouteResult& r, const RouterOptions& opt);

struct ClearanceMetrics {
    std::optional<double> clearance_min_ratio;
    std::optional<double> tight_segment_share;
};

// Use the original copper rules and the final board. Exclude the router safety margins.
ClearanceMetrics clearance_metrics(const Board& board, const RouteResult& result, const RouterOptions& opt);

// verify_routes() with options that already include the safety margin.
std::vector<Violation> verify_routes_raw(const Board& b, const RouteResult& r, const RouterOptions& opt);

class SpatialIndex;
struct PolicyContext;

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

std::vector<uint8_t> classify_boundary_holes(const Board& b);
bool shape_outline_ok_with_windows(const Board& b, const std::vector<EdgePadOutlineWindow>& windows, int net,
                                   int layer, bool via, const Shape& shape);

// Recognize edge-connector fingers and castellated half-hole pads whose copper touches,
// crosses, or lies within edge_clearance_um of Board::boundaries while still having on-board
// copper (excluding pads in board cutouts or wholly outside the board).
std::vector<EdgePadOutlineWindow> edge_pad_outline_windows(const Board& b, double edge_clearance_um);

// True when a non-via track `shape` of `(net, layer)` is exempted from `edge_clearance_um`
// against outer boundary edge `[edge_a, edge_b]` by one of `windows`.
bool edge_window_exempts(const std::vector<EdgePadOutlineWindow>& windows, int net, int layer, bool via,
                         const Shape& shape, Vec2 edge_a, Vec2 edge_b, double edge_clearance_um);

// The item belongs to the checker. A null item indicates a point outside the outline.
struct ClearanceHit {
    const StaticItem* item;
    const char* reason;
    double distance, required;
};
const char* obstacle_kind(const StaticItem& item);

// Exact check of one piece of routed copper against a board's static items (pads, keepouts,
// existing copper, the edge, holes) and its outline: the verifier's own rules, built once
// and queried per item. `opt` must already include the margin (with_margin).
class StaticChecker {
public:
    StaticChecker(const Board& b, const RouterOptions& opt, const PolicyContext* policy = nullptr);
    ~StaticChecker();
    StaticChecker(const StaticChecker&) = delete;
    StaticChecker& operator=(const StaticChecker&) = delete;
    // Appends a Violation per rule broken. layer -1 = all layers (a via); drill > 0 = a via hole.
    void check(int net, int layer, bool via, const Shape& shape, double drill, std::vector<Violation>& out,
               std::vector<ClearanceHit>* hits = nullptr) const;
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
    std::vector<EdgePadOutlineWindow> edge_windows_;
    SpatialIndex* sidx_;
    double max_c_ = 0;
    const PolicyContext* policy_ptr_ = nullptr;
    std::unique_ptr<PolicyContext> owned_policy_;
};
// The caller bounds the disk before enumeration. Each site is an independent choice.
std::vector<Vec2> query_via_sites(const StaticChecker& checker, int net, const ViaPadstack& via,
                                  Vec2 centre, double radius, double pitch);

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

// Pull-tight can insert and remove segments. Keep the original cell boundaries
// and visit order, but allocate a page of lists only when a segment uses it.
class DynamicBuckets {
public:
    DynamicBuckets(const Box& area, double bucket);
    void add(const Box& box, int id);
    std::size_t storage_bytes() const;

    template <class F>
    void query(const Box& box, F&& f) const {
        visit(box, [&](std::size_t page, int first, int last) {
            const auto& cells = pages_[page];
            if (!cells) return;
            for (int i = first; i <= last; ++i) f(cells[i]);
        });
    }

private:
    using Cell = std::vector<int>;
    static constexpr int kPage = 256;
    std::vector<std::unique_ptr<Cell[]>> pages_;
    Box area_;
    int nx_ = 1, ny_ = 1;
    double pitch_;

    template <class F>
    void visit(const Box& box, F&& f) const {
        const auto cx = [&](double x) { return std::clamp(floor_to_cell((x - area_.x0) / pitch_), 0, nx_ - 1); };
        const auto cy = [&](double y) { return std::clamp(floor_to_cell((y - area_.y0) / pitch_), 0, ny_ - 1); };
        const int x0 = cx(box.x0), x1 = cx(box.x1), y0 = cy(box.y0), y1 = cy(box.y1);
        for (int y = y0; y <= y1; ++y) {
            const int last = y * nx_ + x1;
            for (int i = y * nx_ + x0; i <= last;) {
                const int end = std::min(last, i - i % kPage + kPage - 1);
                f(static_cast<std::size_t>(i / kPage), i % kPage, end % kPage);
                i = end + 1;
            }
        }
    }
};

// Per-caller de-duplication state for SpatialIndex::query, so several threads can query
// the same index concurrently (each with its own scratch).
struct QueryScratch {
    std::vector<uint32_t> seen;
    uint32_t stamp = 0;
    std::vector<std::pair<int, int>> ordered;  // first original bucket, then item index
};

class SpatialIndex {
public:
    void build(const std::vector<Box>& boxes, double bucket);
    std::size_t size() const { return boxes_.size(); }
    std::size_t bucket_count() const { return cell_off_.empty() ? 0 : cell_off_.size() - 1; }
    std::size_t storage_bytes() const {
        return boxes_.capacity() * sizeof(Box) + cell_off_.capacity() * sizeof(uint32_t) +
               cell_items_.capacity() * sizeof(int) + own_.seen.capacity() * sizeof(uint32_t) +
               own_.ordered.capacity() * sizeof(own_.ordered[0]);
    }
    const Box& box(int i) const { return boxes_[static_cast<std::size_t>(i)]; }

    // Calls f(i) once for every item whose box may intersect `q`. Thread-safe as long as
    // each concurrent caller passes its own scratch. If `f(i)` returns bool, returning false
    // stops the query immediately.
    template <class F>
    void query(const Box& q, QueryScratch& s, F&& f) const {
        if (boxes_.empty() || q.empty()) return;
        if (bucket_ == visit_pitch_) return visit(q, s, f);
        collect_ordered(q, s);
        for (const auto& hit : s.ordered) {
            if constexpr (std::is_same_v<decltype(f(hit.second)), bool>) {
                if (!f(hit.second)) return;
            } else {
                f(hit.second);
            }
        }
    }

    // Single-threaded convenience overload using the index's own scratch.
    template <class F>
    void query(const Box& q, F&& f) const {
        query(q, own_, std::forward<F>(f));
    }

private:
    void collect_ordered(const Box& q, QueryScratch& s) const;

    template <class F>
    void visit(const Box& q, QueryScratch& s, F&& f) const {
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

    std::vector<Box> boxes_;
    // Compressed sparse row (CSR) bucket table: bucket c holds cell_items_[cell_off_[c]..cell_off_[c+1]).
    std::vector<uint32_t> cell_off_;
    std::vector<int> cell_items_;
    mutable QueryScratch own_;
    Box area_;
    double bucket_ = 1, visit_pitch_ = 1;
    int nx_ = 1, ny_ = 1, visit_nx_ = 1, visit_ny_ = 1;
    int cx(double x) const;
    int cy(double y) const;
};

// Convert the first `plane_count` pre-existing copper pour planes on `board` into hard
// obstacle-zone keepouts (shared by GridRouter::apply_obstacle_zones() and --initial-session
// import validation so both enforce identical --obstacle-zones rules).
void build_obstacle_zone_keepouts(const Board& board, std::size_t plane_count,
                                  std::vector<Keepout>& out_keepouts,
                                  std::vector<std::string>* out_notes = nullptr);

// Plan item 67: per-net disclosed fab-floor override active during recovery routing and verification.
struct EscalatedNetFloor {
    double width_um = 0.0;
    double clearance_um = 0.0;
};
using EscalatedNetFloorMap = std::unordered_map<std::string, EscalatedNetFloor>;

// Pre-compiled routing policy & .kicad_dru context shared by GridRouter, StaticChecker,
// verify_routes(), and pull_tight(). Zero allocations and O(1) inactive check when no DRU
// engine or policy controls are configured.
struct PolicyContext {
    bool active = false;
    bool dru_active = false;
    bool layer_cost_active = false;
    bool net_layers_active = false;
    bool keep_away_active = false;
    bool keep_away_hard_active = false;
    bool keep_away_soft_active = false;
    bool no_neckdown_active = false;
    bool kelvin_active = false;
    bool sense_tap_active = false;
    bool sense_quiet_active = false;

    const DruRuleEngine* dru = nullptr;
    DruClearanceMetrics* clearance_metrics = nullptr;  // owned by dru when profiling is enabled
    int nl = 0;
    int nn = 0;

    std::vector<int> board_to_dru_net;
    std::vector<int> board_to_dru_layer;

    std::vector<double> layer_cost_scale;
    std::vector<uint64_t> net_allowed_layers;
    std::vector<uint8_t> net_no_neckdown;

    std::vector<double> net_layer_width;      // flat [ni * nl + l]
    std::vector<double> net_layer_clearance;  // flat [ni * nl + l]
    std::vector<double> net_max_width;
    std::vector<double> net_max_clearance;
    std::vector<double> net_max_dru_clearance;  // per-net upper bound including pairwise DRU rules
    double netless_max_dru_clearance = 0.0;
    double global_max_dru_clearance = 0.0;
    double custom_hole_bound = 0.0;  // search distance only, including the static margin
    std::vector<DruRuleEngine::AreaPadHole> area_pad_holes;
    bool has_layer_width_variation = false;
    // Compact O(1) pairwise lookup tables (populated when nn <= kMaxPairTableNets).
    static constexpr int kMaxPairTableNets = 2048;
    std::vector<float> pair_bound_um;         // flat [a * nn + b]: upper bound on clearance(a, b)
    std::vector<uint8_t> pair_has_custom_dru; // flat [a * nn + b]: 1 if any custom DRU clearance rule can match (a, b)

    std::vector<uint8_t> net_escalated;
    std::vector<double> net_esc_width;
    std::vector<double> net_esc_clearance;

    struct KeepAwayEdge {
        int other = -1;
        double hard_um = 0.0;
        double soft_dist_um = 0.0;
        double soft_penalty = 0.0;
    };
    std::vector<std::vector<KeepAwayEdge>> keep_away_adj;
    std::vector<double> net_max_hard_ka;
    std::vector<double> net_max_soft_dist;
    double global_max_hard_ka = 0.0;
    double global_max_soft_dist = 0.0;

    struct KelvinNetInfo {
        int rule_idx = -1;
        int star_pad_k = -1;
        std::vector<int> sense_pad_ks;
        std::vector<int> power_pad_ks;
        std::vector<uint8_t> is_sense_pad;
        uint64_t star_layer_mask = 0;
        Shape star_shape_board;
    };
    std::vector<std::vector<KelvinNetInfo>> kelvin_by_net;

    struct QuietZoneStaticShape {
        int from_layer = 0;
        int to_layer = 0;
        Shape shape;
    };

    struct QuietRuleResolved {
        std::vector<int> aggressor_nets;
        double min_clearance_um = kDefaultQuietClearanceUm;
        bool adjacent_layer_guard = true;
        bool all_layers_projection = false;
        bool hard = true;
        double soft_penalty = 20.0;
        std::vector<QuietZoneStaticShape> static_shapes;
    };

    struct SenseTapNetInfo {
        int contract_idx = -1;
        int sense_pad_k = -1;
        std::vector<int> allowed_pad_ks;
        std::vector<int> forbidden_pad_ks;
        double tap_radius_um = kDefaultTapRadiusUm;
        std::vector<QuietRuleResolved> quiet_rules;
    };
    std::vector<std::vector<SenseTapNetInfo>> sense_tap_by_net;
    std::vector<std::vector<QuietRuleResolved>> quiet_rules_by_net;
    std::vector<uint8_t> is_quiet_aggressor_net;
    std::vector<std::vector<int>> sense_quiet_adj;

    std::vector<std::string> errors;
    std::vector<std::string> warnings;

    static PolicyContext build(const Board& b, const RouterOptions& opt,
                               const EscalatedNetFloorMap* escalated = nullptr);
    // Use the same class names and aliases as the keep-away and width policies.
    std::vector<uint8_t> class_members(const Board& b, const std::string& pattern) const;

    // Exact Board (DSN Y-up) <-> KiCad / DruRuleEngine (Y-down) coordinate transform.
    static inline Vec2 to_kicad(Vec2 p) { return {p.x, -p.y}; }

    inline uint64_t all_layers_mask() const {
        return nl >= 64 ? ~uint64_t{0} : (nl > 0 ? ((uint64_t{1} << nl) - 1) : 0ULL);
    }

    inline uint64_t allowed_layers(int net) const {
        if (!net_layers_active || net < 0 || net >= nn) return all_layers_mask();
        return net_allowed_layers[static_cast<std::size_t>(net)];
    }

    inline bool is_layer_allowed(int net, int layer) const {
        if (!net_layers_active) return true;
        if (layer < 0 || layer >= nl) return false;
        if (net < 0 || net >= nn) return true;
        if (layer >= 64) return true;
        return (net_allowed_layers[static_cast<std::size_t>(net)] & (uint64_t{1} << layer)) != 0;
    }

    inline int allowed_layer_count(int net) const {
        uint64_t m = allowed_layers(net);
        int cnt = 0;
        while (m) {
            m &= (m - 1);
            ++cnt;
        }
        return cnt;
    }

    inline bool is_neckdown_forbidden(int net) const {
        if (!no_neckdown_active || net < 0 || net >= nn) return false;
        return net_no_neckdown[static_cast<std::size_t>(net)] != 0;
    }

    inline bool is_net_escalated(int net) const {
        if (net < 0 || static_cast<std::size_t>(net) >= net_escalated.size()) return false;
        return net_escalated[static_cast<std::size_t>(net)] != 0;
    }

    inline bool is_kelvin_net(int net) const {
        if (!kelvin_active || net < 0 || static_cast<std::size_t>(net) >= kelvin_by_net.size()) return false;
        return !kelvin_by_net[static_cast<std::size_t>(net)].empty();
    }

    inline bool is_sense_tap_net(int net) const {
        if (!sense_tap_active || net < 0 || static_cast<std::size_t>(net) >= sense_tap_by_net.size()) return false;
        return !sense_tap_by_net[static_cast<std::size_t>(net)].empty();
    }

    inline bool net_has_quiet_rules(int net) const {
        if (!sense_quiet_active || net < 0 || static_cast<std::size_t>(net) >= quiet_rules_by_net.size()) return false;
        return !quiet_rules_by_net[static_cast<std::size_t>(net)].empty();
    }

    inline bool is_quiet_aggressor(int net) const {
        if (!sense_quiet_active || net < 0 || static_cast<std::size_t>(net) >= is_quiet_aggressor_net.size())
            return false;
        return is_quiet_aggressor_net[static_cast<std::size_t>(net)] != 0;
    }

    inline bool are_sense_quiet_partners(int a, int b) const {
        if (!sense_quiet_active || a < 0 || b < 0 || a == b ||
            static_cast<std::size_t>(a) >= sense_quiet_adj.size())
            return false;
        for (int other : sense_quiet_adj[static_cast<std::size_t>(a)]) {
            if (other == b) return true;
        }
        return false;
    }

    inline bool net_has_hard_keep_away(int net) const {
        if (!keep_away_hard_active || net < 0 || static_cast<std::size_t>(net) >= net_max_hard_ka.size()) return false;
        return net_max_hard_ka[static_cast<std::size_t>(net)] > 0.0;
    }

    inline bool net_has_soft_keep_away(int net) const {
        if (!keep_away_soft_active || net < 0 || static_cast<std::size_t>(net) >= net_max_soft_dist.size())
            return false;
        return net_max_soft_dist[static_cast<std::size_t>(net)] > 0.0;
    }

    inline bool are_keep_away_partners(int a, int b) const {
        if (!keep_away_active || a < 0 || b < 0 || a == b || static_cast<std::size_t>(a) >= keep_away_adj.size())
            return false;
        const auto& adj = keep_away_adj[static_cast<std::size_t>(a)];
        for (const auto& e : adj) {
            if (e.other == b) return true;
        }
        return false;
    }

    inline double pair_hard_clearance(int a, int b) const {
        if (!keep_away_hard_active || a < 0 || b < 0 || a == b || static_cast<std::size_t>(a) >= keep_away_adj.size())
            return 0.0;
        for (const auto& e : keep_away_adj[static_cast<std::size_t>(a)]) {
            if (e.other == b) return e.hard_um;
        }
        return 0.0;
    }

    inline bool pair_soft_keep_away(int a, int b, double& soft_dist_um, double& soft_penalty) const {
        if (!keep_away_soft_active || a < 0 || b < 0 || a == b || static_cast<std::size_t>(a) >= keep_away_adj.size())
            return false;
        for (const auto& e : keep_away_adj[static_cast<std::size_t>(a)]) {
            if (e.other == b && e.soft_dist_um > 0.0 && e.soft_penalty > 0.0) {
                soft_dist_um = e.soft_dist_um;
                soft_penalty = e.soft_penalty;
                return true;
            }
        }
        return false;
    }

    inline double layer_width(int net, int layer, double fallback) const {
        if (!dru_active || net < 0 || net >= nn || layer < 0 || layer >= nl) return fallback;
        const double w = net_layer_width[static_cast<std::size_t>(net) * static_cast<std::size_t>(nl) +
                                         static_cast<std::size_t>(layer)];
        return w > 0.0 ? w : fallback;
    }

    inline double min_allowed_layer_cost(int net) const {
        if (!layer_cost_active) return 1.0;
        const uint64_t mask = allowed_layers(net);
        double mn = 1e300;
        for (int l = 0; l < nl; ++l) {
            if (l < 64 && !(mask & (uint64_t{1} << l))) continue;
            mn = std::min(mn, layer_cost_scale[static_cast<std::size_t>(l)]);
        }
        return mn < 1e299 ? mn : 1.0;
    }

    inline uint64_t board_span_to_dru_mask(int l_from, int l_to) const {
        if (!dru_active) return 0ULL;
        const int lo = std::max(0, std::min(l_from, l_to));
        const int hi = std::min(nl - 1, std::max(l_from, l_to));
        uint64_t m = 0;
        for (int l = lo; l <= hi; ++l) {
            const int dl = board_to_dru_layer[static_cast<std::size_t>(l)];
            if (dl >= 0 && dl < 64) m |= (uint64_t{1} << dl);
        }
        return m;
    }

    inline double net_max_pair_clearance(int net) const {
        double c = 0.0;
        if (keep_away_hard_active && net >= 0 && static_cast<std::size_t>(net) < net_max_hard_ka.size())
            c = std::max(c, net_max_hard_ka[static_cast<std::size_t>(net)]);
        if (dru_active && net >= 0 && static_cast<std::size_t>(net) < net_max_dru_clearance.size())
            c = std::max(c, net_max_dru_clearance[static_cast<std::size_t>(net)]);
        return c;
    }

    inline double pair_clearance_upper_bound(int a, int b) const {
        if (!pair_bound_um.empty() && a >= 0 && a < nn && b >= 0 && b < nn) {
            return static_cast<double>(
                pair_bound_um[static_cast<std::size_t>(a) * static_cast<std::size_t>(nn) +
                              static_cast<std::size_t>(b)]);
        }
        double c = std::max(pair_hard_clearance(a, b), 0.0);
        if (dru_active && dru) {
            const int dna = (a >= 0 && a < nn) ? board_to_dru_net[static_cast<std::size_t>(a)] : -1;
            const int dnb = (b >= 0 && b < nn) ? board_to_dru_net[static_cast<std::size_t>(b)] : -1;
            c = std::max(c, dru->pair_clearance_upper_bound_um(dna, dnb));
        }
        return c;
    }

    inline bool pair_has_custom_dru_rule(int a, int b) const {
        if (!dru_active) return false;
        if (!pair_has_custom_dru.empty() && a >= 0 && a < nn && b >= 0 && b < nn) {
            return pair_has_custom_dru[static_cast<std::size_t>(a) * static_cast<std::size_t>(nn) +
                                       static_cast<std::size_t>(b)] != 0;
        }
        return true;
    }

    double effective_pair_clearance(int net_a, int net_b, int layer, Vec2 a, Vec2 b, double base_need_um,
                                    double margin_um, DruItemType type_a = DruItemType::Track,
                                    DruItemType type_b = DruItemType::Track) const;
    double effective_pair_clearance_span(int net_a, int net_b, int l_lo, int l_hi, const Shape& shape_a,
                                         const Shape& shape_b, double base_need_um, double margin_um,
                                         DruItemType type_a = DruItemType::Track,
                                         DruItemType type_b = DruItemType::Track) const;
    bool check_dru_segment(int net, int layer, Vec2 a, Vec2 b, double width_um, double margin_um,
                           std::string* reason = nullptr) const;
    bool check_dru_via(int net, Vec2 pos, double diameter_um, double drill_um, int l_from, int l_to, ViaKind kind,
                       double margin_um, std::string* reason = nullptr) const;
    double dru_hole_clearance(int net, int layer, Vec2 pos, double base_hole_um, double margin_um) const;
};

// Reconstruct per-net disclosed escalation floors from a completed escalated RouteResult so
// verify_routes(board, result, opt) enforces the disclosed fab floor (while still respecting
// no-neckdown-classes, hard keep-away, keepouts, layer restrictions, and Kelvin rules).
EscalatedNetFloorMap build_escalated_floors_from_result(const Board& b, const RouteResult& r,
                                                        const RouterOptions& opt);

// Audit Kelvin sense star-point isolation directly on Board + RouteResult (using Board Y-up
// geometry converted to KiCad Y-down for DruRuleEngine::check_kelvin_join). Returns the count
// of Kelvin star-point violations and optionally appends Violation entries.
int audit_kelvin_routes(const Board& b, const RouteResult& r, const PolicyContext& policy,
                        std::vector<Violation>* out_violations = nullptr);

}  // namespace kr::detail
