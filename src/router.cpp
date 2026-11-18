// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/router.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <memory>
#include <thread>
#include <tuple>
#include <cmath>
#include <cstdint>
#include <exception>
#include <limits>
#include <map>
#include <numeric>
#include <queue>
#include <set>
#include <sstream>
#include <unordered_map>

#include "obstacles.hpp"
#include "reverse_bar.hpp"

namespace kr {

using detail::SpatialIndex;
using detail::StaticItem;

namespace {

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

// Via legality shape shared by every net with the same via disk, plus a cache of the
// grid positions where that disk touches no static obstacle of any net at all (so the
// static part of the via check passes for every net without looking at the disk).
struct ViaClass {
    std::vector<Offset> disk;
    std::vector<int> lin;          // disk as linear offsets within one layer
    int r = 0;                     // max |dx|, |dy|
    std::vector<uint8_t> free;     // per (x,y): 1 = disk clear of all static items on all layers
};

// Grid cells whose centres lie within `r` (um) of the origin cell centre.
std::vector<Offset> disk_offsets(double r, double g) {
    std::vector<Offset> out;
    if (r <= 0) {
        out.push_back({0, 0});
        return out;
    }
    int rc = static_cast<int>(std::ceil(r / g));
    for (int dy = -rc; dy <= rc; ++dy)
        for (int dx = -rc; dx <= rc; ++dx)
            if (len2(dx * g, dy * g) <= r + 1e-9) out.push_back({dx, dy});
    return out;
}

// Chebyshev reach of a disk (max |dx|, |dy|), in cells.
int disk_reach(const std::vector<Offset>& disk) {
    int r = 0;
    for (const auto& o : disk) r = std::max({r, std::abs(o.dx), std::abs(o.dy)});
    return r;
}

struct NetPlan {
    bool routable = false;
    double w = 0, c = 0;
    double stamp_r = 0;       // occupancy stamp radius for this net's tracks
    double via_stamp_r = 0;   // occupancy stamp radius for this net's vias
    bool via_padded = false;  // via_disk is padded by 2m (so its margin stamp is too)
    bool exact_edges = false; // default-class net: static clearance checked exactly per edge
    std::vector<Offset> track_disk;
    std::vector<Offset> via_disk;
    int via = -1;             // via padstack index, -1 = no vias
    double via_spacing = 0;   // min centre distance between this net's own vias
    int via_class = -1;       // index into GridRouter::via_classes_
    // Neck-down: pads a wide net can only reach at the narrowest class width get a zone
    // around them where the net is routed at that width (keeping its own clearance).
    bool has_neck = false;
    std::vector<uint8_t> neck_pad;   // per net pad
    double stamp_r_neck = 0;
    bool neck_exact_edges = false;
    std::vector<Offset> neck_disk;
    std::vector<std::vector<int>> terms;  // per net pad: terminal node indices
    double hpwl = 0;
    // Plane fan-out: a skipped net with a copper pour only gets a short stub and a via into
    // the pour from each pad that isn't on a pour layer (fanout_pad), not a routed tree.
    bool fanout = false;
    std::vector<uint8_t> fanout_pad;  // per net pad
    int fanout_count = 0;
};

// A routed connection: grid node path from a new pad to the existing tree.
struct Conn {
    std::vector<int> nodes;
    std::vector<uint8_t> narrow;  // per node: inside a neck-down zone (routed at the narrow width)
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
};

class GridRouter {
public:
    // The router works on its own copy of the board, so that planned escapes can sit in it as
    // existing copper of their nets while routing (see plan_escapes).
    GridRouter(const Board& b, const RouterOptions& o) : work_(b), b_(work_), opt_(o) {}

    RouteResult run() {
        auto t0 = std::chrono::steady_clock::now();
        RouteResult res;
        res.nets.resize(b_.nets.size());
        phase("setup");
        plan_nets();
        res.nets_skipped = skipped_;
        if (skipped_ > 0) note(res, std::to_string(skipped_) + " nets skipped as requested (left to copper pours)");
        choose_grid(res);
        if (nl_ == 0 || nx_ == 0) {
            finish_profile(res);
            res.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            return res;
        }
        if (opt_.escape_planner) phase("escape planning");
        plan_escapes(res);
        phase("static build");
        build_static();
        build_coarse();
        build_dir_steps();
        allocate_edge_cache();
        build_via_classes();
        allocate();
        build_terminals(res);
        compute_reach();
        negotiate(res);
        phase("export");
        export_result(res);
        // Smooth while the escapes are still fixed copper of the board: pull-tight then can't
        // straighten an escape's dog-leg away from a path that ends part-way along its stub.
        if (opt_.cleanup) {
            phase("smoothing");
            int smoothed = detail::pull_tight(b_, res, opt_);
            if (smoothed > 0) note(res, "pull-tight straightened " + std::to_string(smoothed) + " wires");
        }
        if (opt_.escape_planner) phase("finish escapes");
        finish_escapes(res);

        phase("verify");
        progress("verify");
        // Safety net: exact verification, dropping offenders until clean.
        int guard = opt_.verify ? static_cast<int>(b_.nets.size()) + 1 : 0;
        while (guard-- > 0) {
            auto v = detail::verify_routes_raw(b_, res, opt_);  // opt_ already includes the margin
            if (v.empty()) break;
            std::map<int, int> hits;
            for (const auto& x : v) {
                if (x.net_a >= 0 && !res.nets[x.net_a].wires.empty()) hits[x.net_a]++;
                if (x.net_b >= 0 && !res.nets[x.net_b].wires.empty()) hits[x.net_b]++;
                if (x.net_a >= 0 && !res.nets[x.net_a].vias.empty()) hits[x.net_a]++;
                if (x.net_b >= 0 && !res.nets[x.net_b].vias.empty()) hits[x.net_b]++;
            }
            if (hits.empty()) break;
            int worst = std::max_element(hits.begin(), hits.end(), [](auto& a, auto& b) { return a.second < b.second; })->first;
            std::string why = v.front().what;
            for (const auto& x : v)
                if (x.net_a == worst || x.net_b == worst) {
                    why = x.what;
                    break;
                }
            std::ostringstream ss;
            ss << "verifier: removed net '" << b_.nets[worst].name << "' (" << why << ")";
            res.notes.push_back(ss.str());
            res.nets[worst].wires.clear();
            res.nets[worst].vias.clear();
            res.nets[worst].connections_routed = 0;
            res.nets[worst].issues = {"removed by the exact clearance verifier (" + why + ")"};
            if (opt_.explain_unrouted) {
                UnroutedExplain e;
                e.pad = "*";
                e.stage = res.nets[worst].issues.front();
                e.kind = "verifier";
                e.where = v.front().where;
                for (const auto& x : v)
                    if (x.net_a == worst || x.net_b == worst) {
                        e.where = x.where;
                        const int o = x.net_a == worst ? x.net_b : x.net_a;
                        if (o >= 0) e.blockers.push_back({b_.nets[o].name, 1});
                        break;
                    }
                res.nets[worst].explain = {e};
            }
            res.nets_dropped_by_verifier++;
        }
        res.nets_complete = 0;
        res.connections_routed = 0;
        for (const auto& n : res.nets) {
            res.connections_routed += n.connections_routed;
            if (n.connections > 0 && n.complete()) res.nets_complete++;
        }
        // All the A* work, the coarse corridor searches included (the repair budget,
        // total_expansions(), counts the fine searches only).
        finish_profile(res);
        const WorkSnap total = work_now();
        res.expansions = total.expansions;
        res.searches = total.searches;
        res.stopped_early = stopped_early_.load();
        res.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        progress("done");
        return res;
    }

private:
    Board work_;
    const Board& b_;
    RouterOptions opt_;

    // grid
    int nl_ = 0, nx_ = 0, ny_ = 0;
    double g_ = 0, m_ = 0;
    Vec2 origin_;
    double w_def_ = 0, c_def_ = 0;
    // Extra margin static obstacles get over routed copper (detail::static_extra_margin).
    const double sx_ = detail::static_extra_margin(b_, opt_);

    std::vector<StaticItem> items_;
    double max_item_clearance_ = 0;
    SpatialIndex index_;
    std::vector<NetPlan> plans_;
    std::vector<NetState> states_;

    std::vector<int32_t> static_;    // per node: kFree, kBlocked or owning net
    std::vector<uint8_t> near_;      // per node: within a grid margin of some static obstacle
    // Per node: close enough to a static obstacle that a wider-class track (one with a padded
    // disk) is checked exactly there instead of with its disk; empty if every net is default.
    std::vector<uint8_t> near_wide_;
    double e_max_ = 0;               // largest class excess (width/2 + clearance over default)
    std::vector<uint8_t> wire_block_;  // per node: inside a wire keepout (tracks only)
    // Coarse grid for corridor searches: cf_ x cf_ fine cells per coarse cell (0 = off), and
    // per layer and coarse cell the number of statically free fine cells.
    int cf_ = 0, cnx_ = 0, cny_ = 0;
    // Step length per layer and direction, times the preferred-direction penalty: even layers
    // prefer horizontal, odd layers vertical (--layer-direction-cost; 0 = plain lengths).
    std::vector<std::array<float, 8>> dir_step_;
    std::vector<uint32_t> cfree_;
    std::vector<int32_t> edge_slot_; // per node: slot in edge_val_ (near nodes only), -1 = none
    // per slot and direction: kFree / net / kBlocked, or kUnknown until first needed. Atomic
    // because threads fill it lazily; the computed value is the same whichever thread wins.
    std::unique_ptr<std::atomic<int32_t>[]> edge_val_;
    std::vector<uint8_t> no_via_;    // per (x,y)
    std::vector<uint16_t> count_;    // per node: number of nets whose stamp covers it (exact radius)
    std::vector<uint16_t> count_m_;  // same with a grid margin: safe one-sided test for hard mode
    std::vector<uint32_t> stamp_gen_;
    std::vector<uint32_t> stamp_gen_m_;
    uint32_t stamp_counter_ = 0;
    std::vector<float> hist_;

    std::vector<ViaClass> via_classes_;
    double via_cost_ = 10;
    float pres_ = 0;
    struct QItem {
        float f;
        int node;
        // Min-heap on f; ties broken by node so the pop order is a total order and doesn't
        // depend on the standard library's heap implementation (libc++ and libstdc++ differ).
        // (Preferring the larger g on ties cut expansions ~15% but routed no better: interf_u
        // lost 7 connections, StickHub gained 10.)
        bool operator<(const QItem& o) const { return f > o.f || (f == o.f && node > o.node); }
    };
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
    // Per-thread search state. Everything a net's routing writes lives here or in that
    // net's own NetState, so nets can be routed concurrently against frozen shared maps.
    struct Ctx {
        std::vector<float> gcost;
        std::vector<int32_t> parent;
        std::vector<uint8_t> dir;
        std::vector<uint32_t> seen;
        uint32_t search_gen = 0;
        std::vector<uint32_t> target;   // membership of the current net's tree
        uint32_t target_gen = 0;
        std::vector<uint32_t> goal;     // terminals of the pad currently being connected
        uint32_t goal_gen = 0;
        std::vector<uint32_t> term;
        uint32_t term_gen = 0;
        std::vector<uint32_t> neck;     // neck-down zone of the current net
        uint32_t neck_gen = 0;
        std::vector<uint32_t> own_via;  // per (x,y): too close to one of the current net's vias
        uint32_t own_via_gen = 0;
        // Cells the current search may not enter (sized on first use): a clean-wanted search
        // that ran too close to a wider net bars the cells that net's clearance needs, and
        // searches again (see bar_reverse_conflicts).
        std::vector<uint32_t> forbid;
        uint32_t forbid_gen = 0;
        bool forbid_on = false;
        bool forbid_any = false;  // something is barred in this series (see may_mark_unreachable)
        std::vector<uint32_t> via_seen;
        std::vector<uint16_t> via_occ;  // 0xFFFF = illegal
        std::vector<QItem> heap;
        detail::QueryScratch qs;
        long long expansions = 0, searches = 0;
        // Batched routing confines every search to the net's own window (so nets in a batch
        // can't interact); a connection that fails there sets clip_failed instead of being
        // marked unreachable, and the net is rerouted alone after the batch.
        bool clipped = false, clip_failed = false;
        int clip[4] = {0, 0, 0, 0};
        // Corridor search: coarse A* scratch, and the corridor mask the fine search obeys.
        std::vector<float> cgcost;
        std::vector<int> cparent;
        std::vector<uint32_t> cseen, cgoal, corr;
        uint32_t cseen_gen = 0, cgoal_gen = 0, corr_gen = 0;
        bool corr_on = false;
        // Plane fan-out: tracks may not run on the pour layers (bit per layer), so a pour-layer
        // goal can only be reached through a via landing on it.
        uint32_t no_track_layers = 0;
        std::vector<QItem> cheap;
        long long corridor_searches = 0, corridor_hits = 0;
        long long coarse_expansions = 0;  // coarse-grid A* (corridors); not in the repair budget
        // Work outside the A* loop proper (RouteResult::work).
        long long exact_checks = 0, edge_lookups = 0, edge_misses = 0, via_checks = 0;
        // The most expensive searches so far (RouterOptions::profile_searches): a heap with
        // the cheapest of them at the front.
        std::vector<SearchRec> top;
    };
    std::vector<Ctx> ctx_;
    bool hard_ = false;
    // A penalised search is running (sharing allowed, priced above any detour). Set
    // explicitly: negotiation's own present-congestion factor can grow past kPenalisedPres.
    bool penalised_ = false;
    int reach_cells_ = 0;  // farthest any net's stamp reaches from its copper, in cells (+ margin)
    int threads_ = 1;
    int skipped_ = 0;
    std::chrono::steady_clock::time_point deadline_;
    bool has_deadline_ = false;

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
    };
    WorkSnap work_now() const {
        WorkSnap w;
        for (const auto& c : ctx_) {
            w.expansions += c.expansions + c.coarse_expansions;
            w.searches += c.searches + c.corridor_searches;
            w.coarse += c.coarse_expansions;
        }
        return w;
    }
    std::vector<PhaseProfile> phases_;
    PhaseProfile phase_open_;  // the open phase; its parallel counts accumulate as it runs
    bool phase_is_open_ = false;
    WorkSnap phase_w0_;
    std::chrono::steady_clock::time_point phase_t0_{};
    int phase_index_ = 0;  // index phases_ will give the open phase (SearchRec::phase)

    void phase(const std::string& next) {
        const auto now = std::chrono::steady_clock::now();
        const WorkSnap w = work_now();
        if (phase_is_open_) {
            phase_open_.seconds = std::chrono::duration<double>(now - phase_t0_).count();
            phase_open_.expansions = w.expansions - phase_w0_.expansions;
            phase_open_.searches = w.searches - phase_w0_.searches;
            phase_open_.coarse_expansions = w.coarse - phase_w0_.coarse;
            phases_.push_back(std::move(phase_open_));
        }
        phase_open_ = PhaseProfile{};
        phase_is_open_ = !next.empty();
        phase_open_.name = next;
        phase_w0_ = w;
        phase_t0_ = now;
        phase_index_ = static_cast<int>(phases_.size());
    }

    // Close the last phase and copy the profile into the result.
    void finish_profile(RouteResult& res) {
        phase("");
        res.phases = phases_;
        res.work.stamps = stamps_;
        res.work.stamp_seconds = stamp_seconds_;
        res.work.conflict_checks = conflict_calls_;
        res.work.conflict_seconds = conflict_seconds_;
        std::vector<SearchRec> top;
        for (const auto& c : ctx_) {
            res.work.exact_edge_checks += c.exact_checks;
            res.work.edge_cache_lookups += c.edge_lookups;
            res.work.edge_cache_misses += c.edge_misses;
            res.work.via_checks += c.via_checks;
            top.insert(top.end(), c.top.begin(), c.top.end());
        }
        std::sort(top.begin(), top.end(), costlier);
        if (top.size() > static_cast<std::size_t>(std::max(0, opt_.profile_searches)))
            top.resize(static_cast<std::size_t>(std::max(0, opt_.profile_searches)));
        res.top_searches.clear();
        for (const auto& r : top) {
            SearchProfile sp;
            sp.net = b_.nets[r.net].name;
            sp.phase = r.phase < static_cast<int>(phases_.size()) ? phases_[r.phase].name : std::string();
            sp.expansions = r.expansions;
            sp.window_cells = r.window;
            sp.path_cells = r.path;
            sp.found = r.found;
            sp.corridor = r.corridor;
            res.top_searches.push_back(std::move(sp));
        }
    }

    std::size_t idx(int l, int x, int y) const { return (static_cast<std::size_t>(l) * ny_ + y) * nx_ + x; }
    int node_l(int n) const { return n / (nx_ * ny_); }
    int node_y(int n) const { return (n / nx_) % ny_; }
    int node_x(int n) const { return n % nx_; }
    Vec2 center(int x, int y) const { return {origin_.x + x * g_, origin_.y + y * g_}; }
    int to_cx(double x) const { return static_cast<int>(std::floor((x - origin_.x) / g_ + 0.5)); }
    int to_cy(double y) const { return static_cast<int>(std::floor((y - origin_.y) / g_ + 0.5)); }

    void note(RouteResult& r, const std::string& s) {
        r.notes.push_back(s);
        if (opt_.verbose && opt_.log) opt_.log(s);
    }
    void log(const std::string& s) {
        if (opt_.verbose && opt_.log) opt_.log(s);
    }

    // ---------------------------------------------------------------- planning
    void plan_nets() {
        nl_ = static_cast<int>(b_.layers.size());
        plans_.assign(b_.nets.size(), {});
        states_.assign(b_.nets.size(), {});
        w_def_ = 1e300;
        c_def_ = 1e300;
        for (std::size_t i = 0; i < b_.nets.size(); ++i) {
            const Net& n = b_.nets[i];
            NetPlan& p = plans_[i];
            p.routable = n.pads.size() >= 2;
            if (std::find(opt_.skip_nets.begin(), opt_.skip_nets.end(), n.name) != opt_.skip_nets.end()) {
                if (p.routable) ++skipped_;
                p.routable = false;
                // Fan-out doesn't need two pads: one pad off the pour layer still needs a via.
                if (!n.pads.empty()) plan_fanout(static_cast<int>(i), p);
            }
            p.w = n.width > 0 ? n.width : b_.default_width;
            // Routed-to-routed clearance; static obstacles add sx_ back (see routed_margin_um).
            p.c = detail::routed_clearance(b_, static_cast<int>(i), opt_);
            p.via = n.via;
            Box bb;
            for (int pi : n.pads) bb.add(b_.pads[pi].pos);
            p.hpwl = bb.empty() ? 0 : (bb.x1 - bb.x0) + (bb.y1 - bb.y0);
            if (p.routable) {
                w_def_ = std::min(w_def_, p.w);
                c_def_ = std::min(c_def_, p.c);
            }
        }
        if (w_def_ > 1e299) w_def_ = b_.default_width;
        if (c_def_ > 1e299) c_def_ = std::max(b_.default_clearance, opt_.min_clearance_um);
    }

    // A skipped net with planes: pads with no copper on a plane layer of the net need a via
    // into the pour. Such a net is routed as independent pad-to-plane stubs.
    void plan_fanout(int net, NetPlan& p) const {
        const Net& n = b_.nets[net];
        if (opt_.plane_fanout_um <= 0 || n.via < 0) return;
        std::vector<int> plane_layers;
        for (const auto& pl : b_.planes)
            if (pl.net == net) plane_layers.push_back(pl.layer);
        if (plane_layers.empty()) return;
        p.fanout_pad.assign(n.pads.size(), 0);
        for (std::size_t k = 0; k < n.pads.size(); ++k) {
            bool on_plane = false;
            for (const auto& cs : b_.pads[n.pads[k]].copper)
                if (cs.layer == -1 || std::find(plane_layers.begin(), plane_layers.end(), cs.layer) != plane_layers.end())
                    on_plane = true;
            if (!on_plane && !b_.pads[n.pads[k]].copper.empty()) {
                p.fanout_pad[k] = 1;
                ++p.fanout_count;
            }
        }
        if (p.fanout_count > 0) p.fanout = p.routable = true;
    }

    void choose_grid(RouteResult& res) {
        if (nl_ == 0) {
            note(res, "board has no copper layers");
            return;
        }
        Box area = b_.outline_bbox();
        if (area.empty())
            for (const auto& p : b_.pads)
                for (const auto& c : p.copper) area.add(c.shape.bbox());
        if (area.empty()) {
            note(res, "nothing to route: no outline and no pads");
            nx_ = 0;
            return;
        }
        double g = opt_.grid_um;
        if (g <= 0) {
            g = (w_def_ + c_def_ + sx_) / 4.0;  // as with a uniform margin: same grid
            // Small pads need cell centres inside them for terminals.
            for (std::size_t i = 0; i < b_.nets.size(); ++i) {
                if (!plans_[i].routable) continue;
                for (int pi : b_.nets[i].pads)
                    for (const auto& c : b_.pads[pi].copper) {
                        Box bb = c.shape.bbox();
                        double minor = std::min(bb.x1 - bb.x0, bb.y1 - bb.y0);
                        if (minor > 0) g = std::min(g, minor / 2.0);
                    }
            }
            g = std::max(g, 10.0);
        }
        auto cells_for = [&](double gg) {
            double nx = std::ceil((area.x1 - area.x0) / gg) + 5, ny = std::ceil((area.y1 - area.y0) / gg) + 5;
            return nx * ny * nl_;
        };
        if (cells_for(g) > opt_.max_cells) {
            double ng = g * std::sqrt(cells_for(g) / opt_.max_cells) * 1.01;
            while (cells_for(ng) > opt_.max_cells) ng *= 1.02;  // the +5 border makes the estimate optimistic
            std::ostringstream ss;
            ss << "grid coarsened from " << g << " um to " << ng << " um to stay under " << opt_.max_cells << " cells";
            note(res, ss.str());
            g = ng;
        }
        Vec2 off{0, 0};
        if (opt_.grid_um <= 0) {
            // Alignment only ever shrinks the pitch; keep it only if it still fits the budget.
            Vec2 aligned_off;
            double ga = choose_aligned_pitch(g, aligned_off);
            if (cells_for(ga) <= opt_.max_cells) {
                g = ga;
                off = aligned_off;
            } else {
                off = best_offset(g);
            }
        } else {
            off = best_offset(g);
        }
        g_ = g;
        m_ = g_ * kSqrt2 / 2.0;
        // Align the grid with the dominant pad positions so channels between pins land on grid lines.
        origin_ = {off.x + std::floor((area.x0 - 2 * g_ - off.x) / g_) * g_,
                   off.y + std::floor((area.y0 - 2 * g_ - off.y) / g_) * g_};
        nx_ = static_cast<int>(std::ceil((area.x1 - area.x0) / g_)) + 5;
        ny_ = static_cast<int>(std::ceil((area.y1 - area.y0) / g_)) + 5;
        res.grid_um = g_;
        res.grid_nx = nx_;
        res.grid_ny = ny_;
        double max_dv = 0;
        for (const auto& v : b_.vias) max_dv = std::max(max_dv, v.diameter);
        via_cost_ = opt_.via_cost > 0 ? opt_.via_cost : std::max(4.0, 2.0 * (max_dv + c_def_ + sx_) / g_);
        for (auto& p : plans_) {
            if (!p.routable) continue;
            // Track stamps use the exact radius: the closest approach of two segments is
            // always from an endpoint of one to the other, and conflicts are checked both ways.
            p.stamp_r = p.w / 2 + p.c + w_def_ / 2;
            double e = (p.w - w_def_) / 2 + (p.c - c_def_);
            p.exact_edges = e <= 1e-9;
            p.track_disk = e > 1e-9 ? disk_offsets(e + 2 * m_, g_) : disk_offsets(0, g_);
            double e_neck = p.c - c_def_;
            p.stamp_r_neck = w_def_ / 2 + p.c + w_def_ / 2;
            p.neck_exact_edges = e_neck <= 1e-9;
            p.neck_disk = e_neck > 1e-9 ? disk_offsets(e_neck + 2 * m_, g_) : disk_offsets(0, g_);
            if (p.via >= 0) {
                double dv = b_.vias[p.via].diameter, dr = b_.vias[p.via].drill;
                // How far this via's copper/hole must stay from foreign copper centre-lines.
                double reach = std::max(dv / 2 + p.c, dr > 0 ? dr / 2 + opt_.hole_clearance_um : 0.0);
                p.via_stamp_r = reach + w_def_ / 2;
                double rho = reach - c_def_ - w_def_ / 2;
                p.via_disk = rho > 1e-9 ? disk_offsets(rho + 2 * m_, g_) : disk_offsets(0, g_);
                p.via_padded = rho > 1e-9;
                p.via_spacing = std::max(dv, dr > 0 ? dr + opt_.hole_to_hole_um : 0.0);
            }
        }
    }

    // Offset (mod g) that puts the most routable pad centres on grid points.
    Vec2 best_offset(double g, int* score = nullptr) const {
        const int bins = 64;
        std::vector<int> hx(bins, 0), hy(bins, 0);
        for (std::size_t i = 0; i < b_.nets.size(); ++i) {
            if (!plans_[i].routable) continue;
            for (int pi : b_.nets[i].pads) {
                Vec2 p = b_.pads[pi].pos;
                double fx = std::fmod(p.x, g), fy = std::fmod(p.y, g);
                if (fx < 0) fx += g;
                if (fy < 0) fy += g;
                hx[static_cast<int>(fx / g * bins + 0.5) % bins]++;
                hy[static_cast<int>(fy / g * bins + 0.5) % bins]++;
            }
        }
        int bx = static_cast<int>(std::max_element(hx.begin(), hx.end()) - hx.begin());
        int by = static_cast<int>(std::max_element(hy.begin(), hy.end()) - hy.begin());
        if (score) *score = hx[bx] + hy[by];
        return {bx * g / bins, by * g / bins};
    }

    // Pick a pitch <= `target` that aligns with common placement grids (inch or mm).
    double choose_aligned_pitch(double target, Vec2& off) const {
        double best_g = target;
        int best_score = -1;
        best_offset(target, &best_score);
        off = best_offset(target);
        for (double base : {1270.0, 1000.0}) {
            int n = static_cast<int>(std::ceil(base / target - 1e-9));
            for (int k = 0; k < 2; ++k, ++n) {
                double g = base / n;
                if (g > target + 1e-9 || g < 10) continue;
                int sc = 0;
                Vec2 o = best_offset(g, &sc);
                // prefer alignment; break ties with the coarser (faster) grid
                if (sc > best_score || (sc == best_score && g > best_g)) {
                    best_score = sc;
                    best_g = g;
                    off = o;
                }
            }
        }
        return best_g;
    }

    // ---------------------------------------------------------- static map
    void mark(std::size_t i, int net) {
        int32_t cur = static_[i];
        if (cur == kBlocked) return;
        if (net < 0) {
            static_[i] = kBlocked;
            return;
        }
        if (cur == kFree)
            static_[i] = net;
        else if (cur != net)
            static_[i] = kBlocked;
    }

    // Cells closer than r to the shape are owned/blocked; cells closer than r + m are "near"
    // (segments leaving them may clip the obstacle, so edges there are checked exactly).
    void stamp_static_shape(const Shape& s, int layer, double r, int net) {
        const double band = wide_band(r);
        Box bb = s.bbox().inflated(band);
        int x0 = std::max(0, to_cx(bb.x0) - 1), x1 = std::min(nx_ - 1, to_cx(bb.x1) + 1);
        int y0 = std::max(0, to_cy(bb.y0) - 1), y1 = std::min(ny_ - 1, to_cy(bb.y1) + 1);
        for (int y = y0; y <= y1; ++y)
            for (int x = x0; x <= x1; ++x) {
                double d = dist_point_shape(center(x, y), s);
                if (d >= band) continue;
                for (int l = (layer < 0 ? 0 : layer); l < (layer < 0 ? nl_ : layer + 1); ++l) {
                    std::size_t i = idx(l, x, y);
                    if (!near_wide_.empty()) near_wide_[i] = 1;
                    if (d >= r + m_) continue;
                    near_[i] = 1;
                    if (d < r) mark(i, net);
                }
            }
    }

    // Distance from an obstacle within which wider-class tracks are checked exactly: beyond
    // it, every cell of their padded disk (radius e + 2m) is at least r from the obstacle,
    // so the disk check can't reject what the exact check would accept.
    double wide_band(double r) const { return near_wide_.empty() ? r + m_ : std::max(r + m_, r + e_max_ + 2 * m_ + 1e-6); }

    // Track-only blocking (wire keepouts): through vias may still pass these cells.
    void stamp_wire_block(const Shape& s, int layer, double r) {
        const double band = wide_band(r);
        Box bb = s.bbox().inflated(band);
        int x0 = std::max(0, to_cx(bb.x0) - 1), x1 = std::min(nx_ - 1, to_cx(bb.x1) + 1);
        int y0 = std::max(0, to_cy(bb.y0) - 1), y1 = std::min(ny_ - 1, to_cy(bb.y1) + 1);
        for (int y = y0; y <= y1; ++y)
            for (int x = x0; x <= x1; ++x) {
                double d = dist_point_shape(center(x, y), s);
                if (d >= band) continue;
                for (int l = (layer < 0 ? 0 : layer); l < (layer < 0 ? nl_ : layer + 1); ++l) {
                    std::size_t i = idx(l, x, y);
                    if (!near_wide_.empty()) near_wide_[i] = 1;
                    if (d >= r + m_) continue;
                    near_[i] = 1;
                    if (d < r) wire_block_[i] = 1;
                }
            }
    }

    bool wire_ok(int l, int x, int y, const std::vector<Offset>& disk) const {
        for (const auto& o : disk) {
            int xx = x + o.dx, yy = y + o.dy;
            if (xx < 0 || yy < 0 || xx >= nx_ || yy >= ny_) return false;
            if (wire_block_[idx(l, xx, yy)]) return false;
        }
        return true;
    }

    static constexpr int32_t kUnknown = std::numeric_limits<int32_t>::min();

    // Exact static clearance of the grid edge n -> n+dir for default-class nets:
    // kFree, the single net whose copper it may touch, or kBlocked.
    int32_t edge_blocker(Ctx& cx, int n, int d) {
        ++cx.edge_lookups;
        // The edge n->nb is cached under n (direction d) or, if n is not a near node, under
        // nb (opposite direction): the clearance of a segment doesn't depend on its direction.
        std::atomic<int32_t>* v = nullptr;
        if (edge_slot_[n] >= 0) {
            v = &edge_val_[static_cast<std::size_t>(edge_slot_[n]) * 8 + d];
        } else {
            int nb2 = n + kDy[d] * nx_ + kDx[d];
            if (edge_slot_[nb2] >= 0) v = &edge_val_[static_cast<std::size_t>(edge_slot_[nb2]) * 8 + ((d + 4) & 7)];
        }
        if (v) {
            int32_t cached = v->load(std::memory_order_relaxed);
            if (cached != kUnknown) return cached;
        }
        // A miss runs its own exact query. The cache is shared between threads, so two
        // workers may both miss one edge: unlike every other count, this one can vary.
        ++cx.edge_misses;
        // Canonical endpoint order: the cached value must not depend on which end (and so
        // which thread) computed it first, or results would vary with scheduling.
        int nb = n + kDy[d] * nx_ + kDx[d];
        int lo = std::min(n, nb), hi = std::max(n, nb);
        int l = node_l(lo);
        Vec2 a = center(node_x(lo), node_y(lo)), b = center(node_x(hi), node_y(hi));
        double reach = std::max(opt_.edge_clearance_um, max_item_clearance_) + w_def_ / 2;
        Box q;
        q.add(a);
        q.add(b);
        int32_t res = kFree;
        index_.query(q.inflated(reach), cx.qs, [&](int i) {
            if (res == kBlocked) return;
            const StaticItem& it = items_[i];
            if (it.layer >= 0 && it.layer != l) return;
            if (it.kind == StaticItem::Kind::ViaKeepout) return;
            double need = it.kind == StaticItem::Kind::Edge      ? opt_.edge_clearance_um + w_def_ / 2
                          : (it.kind == StaticItem::Kind::Keepout || it.kind == StaticItem::Kind::WireKeepout) ? c_def_ + sx_ + w_def_ / 2
                                                                 : std::max(it.clearance, c_def_ + sx_) + w_def_ / 2;
            if (dist_segment_shape(a, b, it.shape) >= need - 1e-6) return;
            int owner = ((it.kind == StaticItem::Kind::Pad || it.kind == StaticItem::Kind::FixedCopper) && it.net >= 0)
                            ? it.net
                            : -1;
            if (owner < 0 || (res != kFree && res != owner))
                res = kBlocked;
            else
                res = owner;
        });
        if (v) v->store(res, std::memory_order_relaxed);
        return res;
    }

    void build_static() {
        std::size_t layer_cells = static_cast<std::size_t>(nx_) * ny_;
        static_.assign(layer_cells * nl_, kFree);
        near_.assign(layer_cells * nl_, 0);
        e_max_ = 0;
        for (const auto& p : plans_)
            if (p.routable) {
                e_max_ = std::max(e_max_, (p.w - w_def_) / 2 + (p.c - c_def_));
                if (p.has_neck) e_max_ = std::max(e_max_, p.c - c_def_);
            }
        if (e_max_ > 1e-9) near_wide_.assign(layer_cells * nl_, 0);
        else near_wide_.clear();
        wire_block_.assign(layer_cells * nl_, 0);
        edge_slot_.assign(layer_cells * nl_, -1);
        edge_val_.reset();
        no_via_.assign(layer_cells, 0);
        items_ = detail::build_static_items(b_, opt_);
        max_item_clearance_ = c_def_ + sx_;
        for (const auto& it : items_) max_item_clearance_ = std::max(max_item_clearance_, it.clearance);
        std::vector<Box> boxes;
        boxes.reserve(items_.size());
        for (const auto& it : items_) boxes.push_back(it.shape.bbox());
        index_.build(boxes, 2000);

        // Board outline: cells outside are blocked (scanline, even-odd).
        if (!b_.boundaries.empty()) {
            std::vector<double> xs;
            for (int y = 0; y < ny_; ++y) {
                double cyv = origin_.y + y * g_;
                xs.clear();
                for (const auto& poly : b_.boundaries)
                    for (std::size_t i = 0; i < poly.size(); ++i) {
                        Vec2 a = poly[i], c = poly[(i + 1) % poly.size()];
                        if ((a.y > cyv) != (c.y > cyv)) xs.push_back(a.x + (cyv - a.y) * (c.x - a.x) / (c.y - a.y));
                    }
                std::sort(xs.begin(), xs.end());
                int x = 0;
                bool inside = false;
                std::size_t k = 0;
                for (; x < nx_; ++x) {
                    double cxv = origin_.x + x * g_;
                    while (k < xs.size() && xs[k] <= cxv) {
                        inside = !inside;
                        ++k;
                    }
                    if (!inside)
                        for (int l = 0; l < nl_; ++l) static_[idx(l, x, y)] = kBlocked;
                }
            }
        }
        double max_dv = 0;
        for (const auto& v : b_.vias) max_dv = std::max(max_dv, v.diameter);
        for (const auto& it : items_) {
            double r = 0;
            switch (it.kind) {
                case StaticItem::Kind::Edge:
                    r = opt_.edge_clearance_um + w_def_ / 2;
                    stamp_static_shape(it.shape, -1, r, -1);
                    break;
                case StaticItem::Kind::ViaKeepout:
                    stamp_no_via(it.shape, max_dv / 2 + c_def_ + sx_ + m_);
                    break;
                case StaticItem::Kind::Keepout:
                    r = c_def_ + sx_ + w_def_ / 2;
                    stamp_static_shape(it.shape, it.layer, r, -1);
                    stamp_no_via(it.shape, max_dv / 2 + c_def_ + sx_ + m_);
                    break;
                case StaticItem::Kind::WireKeepout:
                    stamp_wire_block(it.shape, it.layer, c_def_ + sx_ + w_def_ / 2);
                    break;
                case StaticItem::Kind::Pad:
                case StaticItem::Kind::FixedCopper:
                    r = std::max(it.clearance, c_def_ + sx_) + w_def_ / 2;
                    stamp_static_shape(it.shape, it.layer, r, it.net);
                    // Never drill a via through a multi-layer pad or existing via.
                    if (it.multilayer) stamp_no_via(it.shape, max_dv / 2 + m_);
                    break;
            }
        }
    }

    // Farthest a change to one net's copper can move another net's conflict count: its stamp
    // (with the margin and via padding) plus the widest disk any net checks itself with.
    void compute_reach() {
        double stamp = 0;
        int disk = 0;
        for (const auto& p : plans_) {
            if (!p.routable) continue;
            stamp = std::max({stamp, p.stamp_r, p.via_stamp_r, p.stamp_r_neck});
            for (const auto* d : {&p.track_disk, &p.via_disk, &p.neck_disk})
                for (const auto& o : *d) disk = std::max({disk, std::abs(o.dx), std::abs(o.dy)});
        }
        reach_cells_ = static_cast<int>(std::ceil((stamp + 3 * m_) / g_)) + disk + 2;
    }

    // One cache slot (8 directions) per near node, allocated up front so concurrent searches
    // only ever touch existing atomics.
    void allocate_edge_cache() {
        int32_t slots = 0;
        for (std::size_t i = 0; i < near_.size(); ++i)
            if (near_[i]) edge_slot_[i] = slots++;
        edge_val_ = std::make_unique<std::atomic<int32_t>[]>(static_cast<std::size_t>(slots) * 8);
        for (std::size_t k = 0; k < static_cast<std::size_t>(slots) * 8; ++k) edge_val_[k].store(kUnknown, std::memory_order_relaxed);
    }

    void stamp_no_via(const Shape& s, double r) {
        Box bb = s.bbox().inflated(r);
        int x0 = std::max(0, to_cx(bb.x0) - 1), x1 = std::min(nx_ - 1, to_cx(bb.x1) + 1);
        int y0 = std::max(0, to_cy(bb.y0) - 1), y1 = std::min(ny_ - 1, to_cy(bb.y1) + 1);
        for (int y = y0; y <= y1; ++y)
            for (int x = x0; x <= x1; ++x)
                if (dist_point_shape(center(x, y), s) < r) no_via_[static_cast<std::size_t>(y) * nx_ + x] = 1;
    }

    void build_via_classes() {
        via_classes_.clear();
        std::size_t layer_cells = static_cast<std::size_t>(nx_) * ny_;
        std::vector<uint8_t> free2d(layer_cells, 1);
        for (int l = 0; l < nl_; ++l)
            for (std::size_t c = 0; c < layer_cells; ++c)
                if (static_[l * layer_cells + c] != kFree) free2d[c] = 0;
        for (auto& p : plans_) {
            if (!p.routable || p.via < 0) continue;
            for (std::size_t k = 0; k < via_classes_.size(); ++k)
                if (via_classes_[k].disk == p.via_disk) p.via_class = static_cast<int>(k);
            if (p.via_class >= 0) continue;
            ViaClass vc;
            vc.disk = p.via_disk;
            for (const auto& o : vc.disk) {
                vc.lin.push_back(o.dy * nx_ + o.dx);
                vc.r = std::max({vc.r, std::abs(o.dx), std::abs(o.dy)});
            }
            vc.free.assign(layer_cells, 0);
            for (int y = vc.r; y < ny_ - vc.r; ++y)
                for (int x = vc.r; x < nx_ - vc.r; ++x) {
                    std::size_t c = static_cast<std::size_t>(y) * nx_ + x;
                    if (no_via_[c]) continue;
                    bool ok = true;
                    for (int o : vc.lin)
                        if (!free2d[c + o]) {
                            ok = false;
                            break;
                        }
                    vc.free[c] = ok ? 1 : 0;
                }
            p.via_class = static_cast<int>(via_classes_.size());
            via_classes_.push_back(std::move(vc));
        }
    }

    // Exact clearance of a point (or segment if a != b) of net `net` on `layer`.
    bool exact_ok(Ctx& cx, int net, int layer, Vec2 a, Vec2 b, double width = -1) const {
        ++cx.exact_checks;
        const NetPlan& p = plans_[net];
        const double w = width > 0 ? width : p.w;
        // Query far enough for the largest clearance any obstacle may demand.
        double reach = std::max({p.c + sx_, opt_.edge_clearance_um, c_def_ + sx_, max_item_clearance_}) + w / 2 + 2 * g_;
        bool ok = true;
        Box qq;
        qq.add(a);
        qq.add(b);
        qq = qq.inflated(reach);
        index_.query(qq, cx.qs, [&](int i) {
            if (!ok) return;
            const StaticItem& it = items_[i];
            if (it.layer >= 0 && it.layer != layer) return;
            if (it.kind == StaticItem::Kind::ViaKeepout) return;
            if ((it.kind == StaticItem::Kind::Pad || it.kind == StaticItem::Kind::FixedCopper) && it.net == net) return;
            double need = it.kind == StaticItem::Kind::Edge ? opt_.edge_clearance_um + w / 2
                          : (it.kind == StaticItem::Kind::Keepout || it.kind == StaticItem::Kind::WireKeepout) ? p.c + sx_ + w / 2
                                                                 : std::max(p.c + sx_, it.clearance) + w / 2;
            if (dist_segment_shape(a, b, it.shape) < need - 1e-6) ok = false;
        });
        if (!ok) return false;
        if (!b_.boundaries.empty() && (!b_.inside_outline(a) || !b_.inside_outline(b))) return false;
        return true;
    }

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
        double width = 0, dia = 0, drill = 0;
        int px = 0, py = 0;          // the pad's grid cell
        std::vector<int> nodes;      // terminal nodes added for it (not the pad's own)
        bool used = false;
    };
    std::vector<Escape> escapes_;
    std::size_t base_wires_ = 0, base_vias_ = 0;
    static constexpr std::size_t kEscapeMinPads = 8;  // parts with fewer pins are left alone
    static constexpr int kEscapeTries = 6;            // extra grid steps tried per side
    static constexpr int kEscapeJog = 3;              // sideways cells a dog-leg escape may take

    bool escape_clear(const Escape& c) const {
        auto segs = [](const Escape& e) {
            std::vector<Shape> out;
            for (std::size_t i = 0; i + 1 < e.pts.size(); ++i) out.push_back(Shape::capsule(e.pts[i], e.pts[i + 1], e.width / 2));
            return out;
        };
        const std::vector<Shape> stub = segs(c);
        const Shape via = Shape::circle(c.to, c.dia / 2);
        for (const auto& e : escapes_) {
            if (norm(c.to - e.to) < (c.drill + e.drill) / 2 + opt_.hole_to_hole_um) return false;
            // Same net: copper may touch, but two vias may not overlap (the verifier drops a net
            // with overlapping vias, and with it every connection the net had).
            if (e.net == c.net) {
                if (norm(c.to - e.to) < (c.dia + e.dia) / 2) return false;
                continue;
            }
            if (norm(c.to - e.to) > 10 * (c.dia + e.dia) + norm(c.from - c.to) + norm(e.from - e.to)) continue;  // far apart
            const std::vector<Shape> es = segs(e);
            const Shape ev = Shape::circle(e.to, e.dia / 2);
            const double need = std::max(detail::net_clearance(b_, c.net, opt_), detail::net_clearance(b_, e.net, opt_));
            const double hc = opt_.hole_clearance_um;
            if (dist_shape_shape(via, ev) < need || dist_point_shape(c.to, ev) < c.drill / 2 + hc ||
                dist_point_shape(e.to, via) < e.drill / 2 + hc)
                return false;
            for (const auto& a : stub) {
                if (dist_shape_shape(a, ev) < need || dist_point_shape(e.to, a) < e.drill / 2 + hc) return false;
                if (e.layer == c.layer)
                    for (const auto& b : es)
                        if (dist_shape_shape(a, b) < need) return false;
            }
            for (const auto& b : es)
                if (dist_shape_shape(via, b) < need || dist_point_shape(c.to, b) < c.drill / 2 + hc) return false;
        }
        return true;
    }

    void plan_escapes(RouteResult& res) {
        base_wires_ = work_.fixed_wires.size();
        base_vias_ = work_.fixed_vias.size();
        if (!opt_.escape_planner || nl_ < 2) return;
        const detail::StaticChecker checker(b_, opt_);
        std::map<std::string, std::vector<int>> parts;
        for (std::size_t i = 0; i < b_.pads.size(); ++i) parts[b_.pads[i].ref].push_back(static_cast<int>(i));
        const double pass = w_def_ + 2 * (c_def_ + sx_);  // a track between two pins needs this gap
        int fine = 0;
        struct Pending {
            std::size_t order = 0;
            std::string name, part;
            std::vector<Escape> options;  // clear of the board, most preferred first
        };
        std::vector<Pending> pending;
        for (const auto& [ref, pads] : parts) {
            if (pads.size() < kEscapeMinPads) continue;
            Vec2 mid{0, 0};
            for (int pi : pads) mid = mid + b_.pads[pi].pos;
            mid = mid * (1.0 / static_cast<double>(pads.size()));
            struct Pin { int pi, layer, ux, uy; double key; };
            std::vector<Pin> pins;
            for (int pi : pads) {
                const Pad& pad = b_.pads[pi];
                int layer = -2;  // single-layer (SMD) pads only
                for (const auto& c : pad.copper) layer = (layer == -2 || layer == c.layer) ? c.layer : -3;
                if (layer < 0 || pad.net < 0) continue;
                const NetPlan& np = plans_[pad.net];
                if (!np.routable || np.fanout || np.via < 0) continue;
                double gap = 1e300;
                for (int qi : pads)
                    if (qi != pi)
                        for (const auto& a : pad.copper)
                            for (const auto& c : b_.pads[qi].copper)
                                if (c.layer == -1 || c.layer == a.layer) gap = std::min(gap, dist_shape_shape(a.shape, c.shape));
                if (gap >= pass) continue;
                const Vec2 v = pad.pos - mid;
                Pin pin{pi, layer, 0, 0, 0};
                if (std::abs(v.x) >= std::abs(v.y)) {
                    pin.ux = v.x >= 0 ? 1 : -1;
                    pin.key = pad.pos.y;
                } else {
                    pin.uy = v.y >= 0 ? 1 : -1;
                    pin.key = pad.pos.x;
                }
                pins.push_back(pin);
            }
            // Along each row, alternate the first choice between outward and inward.
            std::stable_sort(pins.begin(), pins.end(), [](const Pin& a, const Pin& b) {
                if (a.ux != b.ux) return a.ux < b.ux;
                if (a.uy != b.uy) return a.uy < b.uy;
                return a.key < b.key;
            });
            int rank = 0;  // position within the current row
            for (std::size_t i = 0; i < pins.size(); ++i) {
                const Pin& pin = pins[i];
                rank = (i > 0 && pins[i - 1].ux == pin.ux && pins[i - 1].uy == pin.uy) ? rank + 1 : 0;
                const bool odd = rank % 2 == 1;
                ++fine;
                const Pad& pad = b_.pads[pin.pi];
                const int net = pad.net;
                const NetPlan& np = plans_[net];
                const Net& bn = b_.nets[net];
                const ViaPadstack& vp = b_.vias[np.via];
                Box bb;
                for (const auto& c : pad.copper) bb.add(c.shape.bbox());
                Escape e;
                e.net = net;
                e.layer = pin.layer;
                // From the pin origin, or the copper's centre for a pad offset from its origin, so
                // the stub always starts on the pad.
                auto on_copper = [&](Vec2 q) {
                    for (const auto& c : pad.copper)
                        if (point_in_shape(q, c.shape)) return true;
                    return false;
                };
                e.from = pad.pos;
                if (!on_copper(e.from)) e.from = {(bb.x0 + bb.x1) / 2, (bb.y0 + bb.y1) / 2};
                if (!on_copper(e.from)) {
                    // A concave pad (a custom shape): the point on its copper nearest the
                    // middle of its box, from a 17 x 17 sample of the box.
                    const Vec2 mid_bb = e.from;
                    double best = 1e300;
                    for (int iy = 0; iy <= 16; ++iy)
                        for (int ix = 0; ix <= 16; ++ix) {
                            const Vec2 q{bb.x0 + (bb.x1 - bb.x0) * ix / 16.0, bb.y0 + (bb.y1 - bb.y0) * iy / 16.0};
                            if (on_copper(q) && norm(q - mid_bb) < best) {
                                best = norm(q - mid_bb);
                                e.from = q;
                            }
                        }
                    if (best > 1e299) continue;  // no copper found: leave this pin to the router
                }
                e.dia = vp.diameter;
                e.drill = vp.drill;
                e.px = to_cx(e.from.x);
                e.py = to_cy(e.from.y);
                for (std::size_t k = 0; k < bn.pads.size(); ++k)
                    if (bn.pads[k] == pin.pi) e.k = static_cast<int>(k);
                std::vector<double> widths{np.w};
                if (opt_.neckdown_um > 0 && np.w > w_def_ + 1e-9 && bn.min_width <= w_def_ + 1e-9) widths.push_back(w_def_);
                // A narrow stub is a neck-down, so it must stay inside the same zone the router
                // allows one in (mark_neck_zone): the pad's copper on this layer, grown by
                // neckdown_um. The stub is straight segments, so its corners inside means all of it.
                Box neck_box;
                for (const auto& c : pad.copper)
                    if (c.layer == -1 || c.layer == pin.layer) neck_box.add(c.shape.bbox());
                if (!neck_box.empty()) neck_box = neck_box.inflated(opt_.neckdown_um);
                auto in_neck_zone = [&](const Escape& c) {
                    if (neck_box.empty()) return false;
                    for (const auto& q : c.pts)
                        if (q.x < neck_box.x0 || q.x > neck_box.x1 || q.y < neck_box.y0 || q.y > neck_box.y1) return false;
                    return true;
                };
                auto stub_clear = [&](const Escape& c) {
                    for (std::size_t j = 0; j + 1 < c.pts.size(); ++j)
                        if (!checker.clear(net, c.layer, false, Shape::capsule(c.pts[j], c.pts[j + 1], c.width / 2), 0)) return false;
                    return true;
                };
                // Every site clear of the board, in order of preference: straight out first, then
                // dog-legs (a 45-degree jog of j cells before the via), the preferred side before
                // the other, nearer before further. Escapes conflict with each other only later.
                Pending pend;
                pend.order = pending.size();
                for (int jog = 0; jog <= kEscapeJog; ++jog)
                    for (int side : {odd ? -1 : 1, odd ? 1 : -1}) {
                        const int dx = pin.ux * side, dy = pin.uy * side;
                        const double reach = dx > 0 ? bb.x1 - e.from.x : dx < 0 ? e.from.x - bb.x0 : dy > 0 ? bb.y1 - e.from.y : e.from.y - bb.y0;
                        const int steps0 = static_cast<int>(std::ceil((reach + vp.diameter / 2 + detail::net_clearance(b_, net, opt_)) / g_));
                        for (int extra = 0; extra <= kEscapeTries; ++extra)
                            for (int turn : {1, -1}) {
                                if (jog == 0 && turn == -1) break;
                                const int straight = steps0 + extra - jog;
                                if (straight < 1) continue;
                                const int sx = -dy * turn, sy = dx * turn;  // sideways
                                e.cells.clear();
                                for (int t = 1; t <= straight; ++t) e.cells.push_back({e.px + dx * t, e.py + dy * t});
                                for (int t = 1; t <= jog; ++t) e.cells.push_back({e.px + dx * (straight + t) + sx * t, e.py + dy * (straight + t) + sy * t});
                                const auto [vx, vy] = e.cells.back();
                                if (vx < 0 || vy < 0 || vx >= nx_ || vy >= ny_) continue;
                                e.to = center(vx, vy);
                                e.pts = {e.from};
                                if (jog > 0) e.pts.push_back(center(e.px + dx * straight, e.py + dy * straight));
                                e.pts.push_back(e.to);
                                for (double w : widths) {
                                    e.width = w;
                                    if (w < np.w - 1e-9 && !in_neck_zone(e)) continue;
                                    if (stub_clear(e) && checker.clear(net, -1, true, Shape::circle(e.to, e.dia / 2), e.drill)) {
                                        pend.options.push_back(e);
                                        break;
                                    }
                                }
                            }
                    }
                pend.name = pad.ref + "-" + pad.pin + " (" + bn.name + ")";
                pend.part = pad.ref;
                pending.push_back(std::move(pend));
            }
        }
        // Most constrained pins choose first: a pin with few sites left takes one before its
        // neighbours, who could also have gone the other way, fill them.
        std::stable_sort(pending.begin(), pending.end(),
                         [](const Pending& a, const Pending& b) { return a.options.size() < b.options.size(); });
        std::map<std::string, std::pair<int, int>> per_part;  // part -> (placed, fine pins)
        std::vector<std::string> part_of;                     // per escape
        for (auto& pd : pending) {
            bool placed = false;
            ++per_part[pd.part].second;
            for (auto& c : pd.options) {
                if (!escape_clear(c)) continue;
                escapes_.push_back(std::move(c));
                part_of.push_back(pd.part);
                ++per_part[pd.part].first;
                placed = true;
                break;
            }
            if (!placed && opt_.verbose && opt_.log) opt_.log("escape planner: no escape for " + pd.name);
        }
        // A part where most pins found no escape is better left to the router: the few
        // escapes only fence its other pins in (StickHub's QFN: 4 of 46, and 4 fewer routed).
        std::vector<Escape> kept;
        for (std::size_t i = 0; i < escapes_.size(); ++i) {
            const auto [placed_n, fine_n] = per_part[part_of[i]];
            if (2 * placed_n < fine_n) continue;
            const Escape& c = escapes_[i];
            work_.fixed_wires.push_back({c.net, c.layer, c.width, c.pts});
            work_.fixed_vias.push_back({c.net, plans_[c.net].via, c.to});
            kept.push_back(std::move(escapes_[i]));
        }
        escapes_ = std::move(kept);
        if (fine > 0)
            note(res, "escape planner: " + std::to_string(escapes_.size()) + " of " + std::to_string(fine) +
                          " fine-pitch pins given an escape via");
    }

    // The escape's via (every layer) and stub (its pad's layer) as extra terminals of its pad.
    void add_escape_terms(Ctx& cx, Escape& e, NetPlan& p, std::vector<int>& out) {
        const double w = p.neck_pad[static_cast<std::size_t>(e.k)] ? w_def_ : p.w;
        std::vector<int> add;
        const auto [vx, vy] = e.cells.back();
        for (int l = 0; l < nl_; ++l)
            if (exact_ok(cx, e.net, l, e.to, e.to, w)) add.push_back(static_cast<int>(idx(l, vx, vy)));
        const Pad& pad = b_.pads[b_.nets[e.net].pads[static_cast<std::size_t>(e.k)]];
        // The cells follow the grid, the stub runs from the pad's (maybe off-grid) copper: a cell
        // is a terminal only if its centre is on the stub's copper, so a path ending there joins it.
        auto on_stub = [&](Vec2 c) {
            for (std::size_t j = 0; j + 1 < e.pts.size(); ++j)
                if (dist_point_shape(c, Shape::capsule(e.pts[j], e.pts[j + 1], e.width / 2)) <= 1e-6) return true;
            return false;
        };
        for (std::size_t t = 0; t + 1 < e.cells.size(); ++t) {
            const auto [x, y] = e.cells[t];
            const Vec2 c = center(x, y);
            bool inside = false;
            for (const auto& cs : pad.copper)
                if (point_in_shape(c, cs.shape)) inside = true;
            if (!inside && on_stub(c) && exact_ok(cx, e.net, e.layer, c, c, w)) add.push_back(static_cast<int>(idx(e.layer, x, y)));
        }
        for (int n : add)
            if (std::find(out.begin(), out.end(), n) == out.end()) {
                out.push_back(n);
                e.nodes.push_back(n);
            }
    }

    // Keep the escapes a connection ended on, as routed copper of their nets; drop the rest
    // (they only ever kept other nets clear) and give the board back its own copper.
    void finish_escapes(RouteResult& res) {
        int used = 0;
        for (auto& e : escapes_) {
            if (e.nodes.empty() || states_[e.net].routed == 0) continue;
            // Any node of a path, not only its ends: a path between two other pads that runs
            // through the escape's terminals is how the tree reached this pad.
            for (const auto& c : states_[e.net].conns) {
                for (int n : c.nodes)
                    if (std::find(e.nodes.begin(), e.nodes.end(), n) != e.nodes.end()) {
                        e.used = true;
                        break;
                    }
                if (e.used) break;
            }
            // A pad of the net whose terminals overlap the escape (say a bottom-layer pad
            // under its via) was joined to it without a path: the escape is that connection.
            const auto& terms = plans_[e.net].terms;
            for (std::size_t j = 0; j < terms.size() && !e.used; ++j) {
                if (static_cast<int>(j) == e.k) continue;
                for (int n : terms[j])
                    if (std::find(e.nodes.begin(), e.nodes.end(), n) != e.nodes.end()) {
                        e.used = true;
                        break;
                    }
            }
            if (!e.used) continue;
            ++used;
            res.nets[e.net].wires.push_back({e.layer, e.width, e.pts});
            res.nets[e.net].vias.push_back({plans_[e.net].via, e.to});
        }
        work_.fixed_wires.resize(base_wires_);
        work_.fixed_vias.resize(base_vias_);
        if (!escapes_.empty()) note(res, "escape planner: " + std::to_string(used) + " escapes used");
    }

    void build_terminals(RouteResult& res) {
        Ctx& cx = ctx_[0];
        for (std::size_t ni = 0; ni < b_.nets.size(); ++ni) {
            NetPlan& p = plans_[ni];
            if (!p.routable) continue;
            const Net& net = b_.nets[ni];
            p.terms.assign(net.pads.size(), {});
            p.neck_pad.assign(net.pads.size(), 0);
            for (std::size_t k = 0; k < net.pads.size(); ++k) {
                const Pad& pad = b_.pads[net.pads[k]];
                std::vector<int>& out = p.terms[k];
                auto collect = [&](double width) {
                    out.clear();
                    for (int l = 0; l < nl_; ++l) {
                        Box bb;
                        for (const auto& c : pad.copper)
                            if (c.layer == -1 || c.layer == l) bb.add(c.shape.bbox());
                        if (bb.empty()) continue;
                        int x0 = std::max(0, to_cx(bb.x0)), x1 = std::min(nx_ - 1, to_cx(bb.x1));
                        int y0 = std::max(0, to_cy(bb.y0)), y1 = std::min(ny_ - 1, to_cy(bb.y1));
                        for (int y = y0; y <= y1; ++y)
                            for (int x = x0; x <= x1; ++x) {
                                Vec2 c = center(x, y);
                                bool inside = false;
                                for (const auto& cs : pad.copper)
                                    if ((cs.layer == -1 || cs.layer == l) && point_in_shape(c, cs.shape)) inside = true;
                                if (!inside) continue;
                                if (!exact_ok(cx, static_cast<int>(ni), l, c, c, width)) continue;
                                out.push_back(static_cast<int>(idx(l, x, y)));
                            }
                    }
                };
                collect(p.w);
                // Never below the net's own rule floor (RuleFloor): neck-down is only a way in.
                if (out.empty() && opt_.neckdown_um > 0 && p.w > w_def_ + 1e-9 && net.min_width <= w_def_ + 1e-9) {
                    collect(w_def_);
                    if (!out.empty()) {
                        p.neck_pad[k] = 1;
                        p.has_neck = true;
                    }
                }
                for (auto& e : escapes_)
                    if (e.net == static_cast<int>(ni) && e.k == static_cast<int>(k)) add_escape_terms(cx, e, p, out);
                if (out.empty()) {
                    bool outside = !b_.boundaries.empty() && !b_.inside_outline(pad.pos);
                    note(res, "pad " + pad.ref + "-" + pad.pin + " (net " + net.name + ") " +
                                  (outside ? "is outside the board outline; not routed"
                                           : "has no legal grid terminal; try a finer --grid-um"));
                }
            }
        }
    }

    void allocate() {
        std::size_t n = static_cast<std::size_t>(nl_) * nx_ * ny_;
        count_.assign(n, 0);
        count_m_.assign(n, 0);
        stamp_gen_.assign(n, 0);
        stamp_gen_m_.assign(n, 0);
        hist_.assign(n, 0.0f);
        // Each worker needs full-grid search state; size the pool to the hardware and the budget.
        std::size_t layer_cells = static_cast<std::size_t>(nx_) * ny_;
        double per_ctx = static_cast<double>(n) * (4 + 4 + 1 + 4 + 4 + 4 + 4 + 4) + static_cast<double>(layer_cells) * (4 + 4 + 2);
        int want = opt_.threads > 0 ? opt_.threads : static_cast<int>(std::max(1u, std::thread::hardware_concurrency()));
        // No more contexts than can ever be busy: a batch holds at most batch_size nets.
        int routable = 0;
        for (const auto& p : plans_) routable += p.routable ? 1 : 0;
        want = std::min({want, std::max(1, opt_.batch_size), std::max(1, routable)});
        // Only ctx_[0] runs penalised searches (endgame, second chance, explain), and it alone
        // allocates the full-grid `forbid` array (4 bytes a node) on first use: reserve that
        // once from the budget rather than per context.
        const double budget = opt_.max_scratch_mb * 1048576.0 - static_cast<double>(n) * 4;
        int fit = static_cast<int>(std::max(1.0, budget / per_ctx));
        threads_ = std::max(1, std::min({want, fit, 256}));
        ctx_.clear();
        ctx_.resize(static_cast<std::size_t>(threads_));
        for (auto& w : ctx_) init_ctx(w);
    }

    void init_ctx(Ctx& cx) const {
        std::size_t n = static_cast<std::size_t>(nl_) * nx_ * ny_;
        cx.gcost.assign(n, 0.0f);
        cx.parent.assign(n, -1);
        cx.dir.assign(n, kDirNone);
        cx.seen.assign(n, 0);
        cx.target.assign(n, 0);
        cx.goal.assign(n, 0);
        cx.term.assign(n, 0);
        cx.neck.assign(n, 0);
        std::size_t layer_cells = static_cast<std::size_t>(nx_) * ny_;
        cx.via_seen.assign(layer_cells, 0);
        cx.own_via.assign(layer_cells, 0);
        cx.via_occ.assign(layer_cells, 0);
        if (cf_ > 0) {
            std::size_t cn = static_cast<std::size_t>(nl_) * cnx_ * cny_;
            cx.cgcost.assign(cn, 0.0f);
            cx.cparent.assign(cn, -1);
            cx.cseen.assign(cn, 0);
            cx.cgoal.assign(cn, 0);
            cx.corr.assign(static_cast<std::size_t>(cnx_) * cny_, 0);
        }
    }

    // ------------------------------------------------------- legality / cost
    bool static_ok(int net, int l, int x, int y, const std::vector<Offset>& disk) const {
        for (const auto& o : disk) {
            int xx = x + o.dx, yy = y + o.dy;
            if (xx < 0 || yy < 0 || xx >= nx_ || yy >= ny_) return false;
            int32_t s = static_[idx(l, xx, yy)];
            if (s != kFree && s != net) return false;
        }
        return true;
    }

    int occupancy(int l, int x, int y, const std::vector<Offset>& disk) const {
        const std::vector<uint16_t>& cnt = hard_ ? count_m_ : count_;
        int best = 0;
        for (const auto& o : disk) {
            int xx = x + o.dx, yy = y + o.dy;
            if (xx < 0 || yy < 0 || xx >= nx_ || yy >= ny_) continue;
            best = std::max(best, static_cast<int>(cnt[idx(l, xx, yy)]));
        }
        return best;
    }

    // Exact-radius occupancy, used for conflict accounting regardless of mode.
    int occupancy_exact(int l, int x, int y, const std::vector<Offset>& disk) const {
        int best = 0;
        for (const auto& o : disk) {
            int xx = x + o.dx, yy = y + o.dy;
            if (xx < 0 || yy < 0 || xx >= nx_ || yy >= ny_) continue;
            best = std::max(best, static_cast<int>(count_[idx(l, xx, yy)]));
        }
        return best;
    }

    bool is_term(const Ctx& cx, int n) const { return cx.term[n] == cx.term_gen; }

    bool track_ok(const Ctx& cx, int net, int n) const {
        if (is_term(cx, n)) return true;
        int l = node_l(n), x = node_x(n), y = node_y(n);
        const NetPlan& p = plans_[net];
        const auto& disk = (p.has_neck && in_neck(cx, n)) ? p.neck_disk : p.track_disk;
        return static_ok(net, l, x, y, disk) && wire_ok(l, x, y, disk);
    }

    // Returns occupancy (>=0) if a via of `net` may be placed at (x,y), else -1.
    int via_check(Ctx& cx, int net, int x, int y) {
        std::size_t c = static_cast<std::size_t>(y) * nx_ + x;
        if (cx.via_seen[c] == cx.search_gen) return cx.via_occ[c] == 0xFFFF ? -1 : cx.via_occ[c];
        cx.via_seen[c] = cx.search_gen;
        ++cx.via_checks;
        const NetPlan& p = plans_[net];
        const ViaClass& vc = via_classes_[p.via_class];
        bool ok = !no_via_[c];
        // Static part: cached as "clear for every net" away from obstacles; exact per-net check otherwise.
        if (ok && !vc.free[c])
            for (int l = 0; ok && l < nl_; ++l) ok = static_ok(net, l, x, y, p.via_disk);
        int occ = 0;
        // Occupancy only matters when it can change the outcome: never while sharing is free
        // (pres_ == 0), and in no-sharing mode the first hit decides.
        if (ok && (hard_ || pres_ > 0)) {
            const std::vector<uint16_t>& cnt = hard_ ? count_m_ : count_;
            const std::size_t layer_cells = static_cast<std::size_t>(nx_) * ny_;
            const bool interior = x >= vc.r && y >= vc.r && x < nx_ - vc.r && y < ny_ - vc.r;
            for (int l = 0; l < nl_ && !(hard_ && occ > 0); ++l) {
                if (interior) {
                    const std::size_t base = l * layer_cells + c;
                    for (int o : vc.lin) {
                        int v = cnt[base + o];
                        if (v > occ) {
                            occ = v;
                            if (hard_) break;
                        }
                    }
                } else {
                    occ = std::max(occ, occupancy(l, x, y, p.via_disk));
                }
            }
        }
        cx.via_occ[c] = ok ? static_cast<uint16_t>(std::min(occ, 0xFFFE)) : 0xFFFF;
        return ok ? occ : -1;
    }

    float node_cost(int n, int occ) const {
        return (1.0f + hist_[n]) * (1.0f + pres_ * static_cast<float>(occ));
    }

    // ----------------------------------------------------------------- A*

    bool search(Ctx& cx, int net, const std::vector<int>& sources, const Box& tbox, int rx0, int ry0, int rx1, int ry1,
                std::vector<int>& path) {
        if (cx.clipped) {
            rx0 = std::max(rx0, cx.clip[0]);
            ry0 = std::max(ry0, cx.clip[1]);
            rx1 = std::min(rx1, cx.clip[2]);
            ry1 = std::min(ry1, cx.clip[3]);
            if (rx0 > rx1 || ry0 > ry1) return false;
        }
        const long long e0 = cx.expansions;
        const bool found = search_window(cx, net, sources, tbox, rx0, ry0, rx1, ry1, path);
        if (opt_.profile_searches > 0) {
            SearchRec r;
            r.expansions = cx.expansions - e0;
            r.window = static_cast<long long>(rx1 - rx0 + 1) * (ry1 - ry0 + 1);
            r.path = found ? static_cast<int>(path.size()) : 0;
            r.net = net;
            r.phase = phase_index_;
            r.found = found;
            r.corridor = cx.corr_on;
            keep_top(cx.top, r, static_cast<std::size_t>(opt_.profile_searches));
        }
        return found;
    }

    // Keep the n costliest searches in `top` (a heap, cheapest kept at the front).
    static void keep_top(std::vector<SearchRec>& top, const SearchRec& r, std::size_t n) {
        if (top.size() < n) {
            top.push_back(r);
            std::push_heap(top.begin(), top.end(), costlier);
        } else if (costlier(r, top.front())) {
            std::pop_heap(top.begin(), top.end(), costlier);
            top.back() = r;
            std::push_heap(top.begin(), top.end(), costlier);
        }
    }

    // A* inside the (already clipped) window rx0..rx1, ry0..ry1.
    bool search_window(Ctx& cx, int net, const std::vector<int>& sources, const Box& tbox, int rx0, int ry0, int rx1,
                       int ry1, std::vector<int>& path) {
        ++cx.search_gen;
        if (cx.search_gen == 0) {
            std::fill(cx.seen.begin(), cx.seen.end(), 0);
            std::fill(cx.via_seen.begin(), cx.via_seen.end(), 0);
            cx.search_gen = 1;
        }
        const NetPlan& p = plans_[net];
        ++cx.searches;
        // Binary heap on a buffer reused across searches (same ordering as std::priority_queue).
        std::vector<QItem>& open = cx.heap;
        open.clear();
        auto push = [&open](QItem q) {
            open.push_back(q);
            std::push_heap(open.begin(), open.end());
        };
        const double hw = opt_.astar_weight;
        auto h = [&tbox, hw](int x, int y) {
            double dx = tbox.x0 - x > 0 ? tbox.x0 - x : (x - tbox.x1 > 0 ? x - tbox.x1 : 0.0);
            double dy = tbox.y0 - y > 0 ? tbox.y0 - y : (y - tbox.y1 > 0 ? y - tbox.y1 : 0.0);
            double mn = dx < dy ? dx : dy, mx = dx < dy ? dy : dx;
            return static_cast<float>((mx - mn + mn * kSqrt2) * hw);
        };
        // Single-cell checks (default-class nets) skip the disk loops; neighbours are
        // already inside the search window, which is inside the grid.
        const bool single = p.track_disk.size() == 1 && p.track_disk[0].dx == 0 && p.track_disk[0].dy == 0;
        const std::vector<uint16_t>& cnt = hard_ ? count_m_ : count_;
        float bend_tab[9][8];
        for (int a = 0; a < 9; ++a)
            for (int d = 0; d < 8; ++d) {
                float bc = static_cast<float>(opt_.bend_cost);
                int diff = std::abs(a - d);
                diff = std::min(diff, 8 - diff);
                bend_tab[a][d] = (a >= 8 || a == d) ? 0.0f : diff == 1 ? bc : diff == 2 ? 2 * bc : 8 * bc;
            }
        for (int s : sources) {
            int x = node_x(s), y = node_y(s);
            if (x < rx0 || x > rx1 || y < ry0 || y > ry1) continue;
            // Start cells are subject to the same sharing rules as any other cell.
            int occ = occupancy(node_l(s), x, y, (p.has_neck && in_neck(cx, s)) ? p.neck_disk : p.track_disk);
            if (hard_ && occ > 0) continue;
            cx.seen[s] = cx.search_gen;
            cx.gcost[s] = node_cost(s, occ) - 1.0f;
            cx.parent[s] = -1;
            cx.dir[s] = kDirNone;
            push({h(x, y), s});
        }
        const int layer_stride = nx_ * ny_;
        while (!open.empty()) {
            std::pop_heap(open.begin(), open.end());
            QItem top = open.back();
            open.pop_back();
            int n = top.node;
            int x = node_x(n), y = node_y(n), l = node_l(n);
            float gn = cx.gcost[n];
            if (top.f > gn + h(x, y) + 1e-4f) continue;  // stale entry
            ++cx.expansions;
            if (cx.goal[n] == cx.goal_gen) {
                path.clear();
                for (int c = n; c >= 0; c = cx.parent[c]) path.push_back(c);
                std::reverse(path.begin(), path.end());
                return true;
            }
            uint8_t pd = cx.dir[n];
            const bool term_n = is_term(cx, n);
            const bool tracks_here = !(cx.no_track_layers & (1u << l));
            const bool near_n = near_[n] != 0;
            const float* bend_row = bend_tab[pd < 8 ? pd : 8];
            for (int d = 0; d < 8 && tracks_here; ++d) {
                int xx = x + kDx[d], yy = y + kDy[d];
                if (xx < rx0 || xx > rx1 || yy < ry0 || yy > ry1) continue;
                if (cx.corr_on && cx.corr[static_cast<std::size_t>(yy / cf_) * cnx_ + xx / cf_] != cx.corr_gen) continue;
                int nb = n + kDy[d] * nx_ + kDx[d];
                if (cx.forbid_on && cx.forbid[nb] == cx.forbid_gen) continue;
                const bool term_nb = is_term(cx, nb);
                // Inside a neck-down zone the net uses the narrow width (and its own clearance).
                const bool narrow_nb = p.has_neck && in_neck(cx, nb);
                const bool narrow_seg = narrow_nb || (p.has_neck && in_neck(cx, n));
                const auto& disk = narrow_nb ? p.neck_disk : p.track_disk;
                const bool one = narrow_nb ? (p.neck_disk.size() == 1) : single;
                // Narrow segments next to obstacles are checked exactly (net width + clearance):
                // the conservative disk is too coarse at fine pitch, where neck-down is needed.
                // Tracks with a padded disk (wider class, or narrow with a higher clearance) are
                // checked exactly near obstacles: the padded disk is too coarse to pass between
                // pins it really fits between (e.g. a 0.5 mm power track through a 0.1" PGA).
                const bool exact_narrow = !one && (near_wide_.empty() ? (narrow_seg && (near_n || near_[nb]))
                                                                      : (near_wide_[n] || near_wide_[nb]));
                if (!term_nb && !exact_narrow) {
                    if (one) {
                        int32_t s = static_[nb];
                        if ((s != kFree && s != net) || wire_block_[nb]) continue;
                    } else if (!static_ok(net, l, xx, yy, disk) || !wire_ok(l, xx, yy, disk)) {
                        continue;
                    }
                }
                if (term_n || term_nb || exact_narrow) {
                    if (!exact_ok(cx, net, l, center(x, y), center(xx, yy), narrow_seg ? w_def_ : p.w)) continue;
                } else if ((narrow_seg ? p.neck_exact_edges : p.exact_edges) && (near_n || near_[nb])) {
                    int32_t bl = edge_blocker(cx, n, d);
                    if (bl != kFree && bl != net) continue;
                }
                int occ = one ? static_cast<int>(cnt[nb]) : occupancy(l, xx, yy, disk);
                if (hard_ && occ > 0) continue;
                float step = dir_step_[l][d];
                float cost = step * node_cost(nb, occ);
                cost += bend_row[d];
                float ng = gn + cost;
                if (cx.seen[nb] != cx.search_gen || ng < cx.gcost[nb]) {
                    cx.seen[nb] = cx.search_gen;
                    cx.gcost[nb] = ng;
                    cx.parent[nb] = n;
                    cx.dir[nb] = static_cast<uint8_t>(d);
                    push({ng + h(xx, yy), nb});
                }
            }
            if (p.via >= 0 && nl_ > 1 && pd != kDirVia && cx.own_via[static_cast<std::size_t>(y) * nx_ + x] != cx.own_via_gen) {
                // memoised legality first; the parent-chain walk only for legal sites
                int occ = via_check(cx, net, x, y);
                if (occ >= 0 && !(hard_ && occ > 0) && !recent_via_near(cx, n, x, y, p.via_spacing)) {
                    for (int l2 = 0; l2 < nl_; ++l2) {
                        if (l2 == l) continue;
                        int nb = n + (l2 - l) * layer_stride;
                        if (cx.forbid_on && cx.forbid[nb] == cx.forbid_gen) continue;
                        if (!track_ok(cx, net, nb)) continue;
                        int tocc = occupancy(l2, x, y, (p.has_neck && in_neck(cx, nb)) ? p.neck_disk : p.track_disk);
                        if (hard_ && tocc > 0) continue;
                        float ng = gn + static_cast<float>(via_cost_) * node_cost(nb, std::max(occ, tocc));
                        if (cx.seen[nb] != cx.search_gen || ng < cx.gcost[nb]) {
                            cx.seen[nb] = cx.search_gen;
                            cx.gcost[nb] = ng;
                            cx.parent[nb] = n;
                            cx.dir[nb] = kDirVia;
                            push({ng + h(x, y), nb});
                        }
                    }
                }
            }
        }
        return false;
    }

    // Cells within opt_.neckdown_um of a neck-down pad, on that pad's layers.
    void mark_neck_zone(Ctx& cx, int net) {
        const NetPlan& p = plans_[net];
        const Net& bn = b_.nets[net];
        for (std::size_t k = 0; k < bn.pads.size(); ++k) {
            if (!p.neck_pad[k]) continue;
            const Pad& pad = b_.pads[bn.pads[k]];
            for (int l = 0; l < nl_; ++l) {
                Box bb;
                for (const auto& c : pad.copper)
                    if (c.layer == -1 || c.layer == l) bb.add(c.shape.bbox());
                if (bb.empty()) continue;
                bb = bb.inflated(opt_.neckdown_um);
                int x0 = std::max(0, to_cx(bb.x0)), x1 = std::min(nx_ - 1, to_cx(bb.x1));
                int y0 = std::max(0, to_cy(bb.y0)), y1 = std::min(ny_ - 1, to_cy(bb.y1));
                for (int y = y0; y <= y1; ++y)
                    for (int x = x0; x <= x1; ++x) cx.neck[idx(l, x, y)] = cx.neck_gen;
            }
        }
    }

    bool in_neck(const Ctx& cx, int n) const { return cx.neck[n] == cx.neck_gen; }

    // True if the partial path ending at `n` already has a via closer than `spacing` to (x,y).
    bool recent_via_near(const Ctx& cx, int n, int x, int y, double spacing) const {
        int steps = static_cast<int>(std::ceil(spacing / g_)) + 2;
        for (int c = n; c >= 0 && steps-- > 0; c = cx.parent[c])
            if (cx.dir[c] == kDirVia && len2(node_x(c) - x, node_y(c) - y) * g_ < spacing) return true;
        return false;
    }

    void mark_own_vias(Ctx& cx, int net, const std::vector<int>& path) {
        const NetPlan& p = plans_[net];
        auto disk = disk_offsets(p.via_spacing, g_);
        for (std::size_t k = 0; k + 1 < path.size(); ++k) {
            if (node_l(path[k]) == node_l(path[k + 1])) continue;
            int x = node_x(path[k]), y = node_y(path[k]);
            for (const auto& o : disk) {
                int xx = x + o.dx, yy = y + o.dy;
                if (xx < 0 || yy < 0 || xx >= nx_ || yy >= ny_) continue;
                if (len2(o.dx, o.dy) * g_ >= p.via_spacing - 1e-9) continue;
                cx.own_via[static_cast<std::size_t>(yy) * nx_ + xx] = cx.own_via_gen;
            }
        }
    }

    // ------------------------------------------------------------ per net
    void route_net(Ctx& cx, int net) { route_net_from(cx, net, {}, {}); }

    // Route a net's pads as a growing tree (Prim order). With a seed, the tree starts from the
    // given connections and the pads they already join, and only the other pads are routed.
    void route_net_from(Ctx& cx, int net, std::vector<Conn> seed_conns, std::vector<uint8_t> seed_pads) {
        NetState& st = states_[net];
        const NetPlan& p = plans_[net];
        st.conns.clear();
        st.junctions.clear();
        const auto& terms = p.terms;
        std::size_t np = terms.size();
        if (st.unreachable.size() != np) st.unreachable.assign(np, 0);
        st.connections = static_cast<int>(np) - 1;
        st.routed = 0;
        ++cx.term_gen;
        ++cx.target_gen;
        ++cx.own_via_gen;
        if (cx.term_gen == 0 || cx.target_gen == 0 || cx.own_via_gen == 0) {
            std::fill(cx.term.begin(), cx.term.end(), 0);
            std::fill(cx.target.begin(), cx.target.end(), 0);
            std::fill(cx.own_via.begin(), cx.own_via.end(), 0);
            cx.term_gen = cx.target_gen = cx.own_via_gen = 1;
        }
        for (const auto& t : terms)
            for (int n : t) cx.term[n] = cx.term_gen;
        if (++cx.neck_gen == 0) {
            std::fill(cx.neck.begin(), cx.neck.end(), 0);
            cx.neck_gen = 1;
        }
        if (p.has_neck) mark_neck_zone(cx, net);
        if (p.fanout) {
            route_fanout(cx, net);
            return;
        }

        // Prim order over pad positions.
        const Net& bn = b_.nets[net];
        std::vector<bool> in_tree(np, false);
        std::vector<int> tree_nodes;
        auto add_target = [&](int n) {
            if (cx.target[n] == cx.target_gen) return;
            cx.target[n] = cx.target_gen;
            tree_nodes.push_back(n);
        };
        std::vector<Vec2> tree_pts;
        std::size_t in_count = 0;
        if (!seed_pads.empty()) {
            for (std::size_t k = 0; k < np; ++k)
                if (seed_pads[k] && !terms[k].empty()) {
                    in_tree[k] = true;
                    ++in_count;
                    for (int n : terms[k]) add_target(n);
                    tree_pts.push_back(b_.pads[bn.pads[k]].pos);
                }
            for (auto& c : seed_conns) {
                mark_own_vias(cx, net, c.nodes);
                st.junctions.push_back(c.nodes.front());
                st.junctions.push_back(c.nodes.back());
                for (int n : c.nodes) add_target(n);
                st.conns.push_back(std::move(c));
            }
            st.routed = in_count > 0 ? static_cast<int>(in_count) - 1 : 0;
        }
        if (in_count == 0) {
            std::size_t first = np;
            for (std::size_t k = 0; k < np; ++k)
                if (!terms[k].empty()) {
                    first = k;
                    break;
                }
            if (first == np) return;
            in_tree[first] = true;
            in_count = 1;
            for (int n : terms[first]) add_target(n);
            tree_pts.push_back(b_.pads[bn.pads[first]].pos);
        }
        for (std::size_t step = in_count; step < np; ++step) {
            // choose the closest pad not yet in the tree
            std::size_t best = np;
            double bd = 1e300;
            for (std::size_t k = 0; k < np; ++k) {
                if (in_tree[k]) continue;
                Vec2 pp = b_.pads[bn.pads[k]].pos;
                for (auto tp : tree_pts) {
                    double d = norm(pp - tp);
                    if (d < bd) {
                        bd = d;
                        best = k;
                    }
                }
            }
            if (best == np) break;
            in_tree[best] = true;
            if (terms[best].empty()) continue;
            if (out_of_time()) continue;  // remaining connections stay unrouted
            // Already touching the tree (overlapping pads)?
            bool touching = false;
            for (int n : terms[best])
                if (cx.target[n] == cx.target_gen) touching = true;
            std::vector<int> path;
            bool ok = touching;
            if (!ok && !st.unreachable[best]) {
                ok = route_connection(cx, net, terms[best], tree_nodes, path);
                if (!ok && cx.clipped) cx.clip_failed = true;
                else if (!ok && detail::may_mark_unreachable(hard_, cx.forbid_on, cx.forbid_any)) st.unreachable[best] = 1;
            }
            if (ok) {
                st.routed++;
                if (!path.empty()) {
                    mark_own_vias(cx, net, path);
                    st.junctions.push_back(path.back());
                    st.junctions.push_back(path.front());
                    for (int n : path) add_target(n);
                    std::vector<uint8_t> narrow(path.size(), 0);
                    if (p.has_neck)
                        for (std::size_t k = 0; k < path.size(); ++k) narrow[k] = in_neck(cx, path[k]) ? 1 : 0;
                    st.conns.push_back({std::move(path), std::move(narrow)});
                }
                for (int n : terms[best]) add_target(n);
                tree_pts.push_back(b_.pads[bn.pads[best]].pos);
            }
        }
    }

    // Plane fan-out: connect each pad that needs it to the nearest legal via site inside one
    // of the net's planes, within plane_fanout_um. The via must sit far enough inside the pour
    // (by its radius plus the net's clearance) for the refilled pour to reach it.
    void route_fanout(Ctx& cx, int net) {
        NetState& st = states_[net];
        const NetPlan& p = plans_[net];
        st.connections = p.fanout_count;
        st.routed = 0;
        const int reach = std::max(4, static_cast<int>(std::ceil(opt_.plane_fanout_um / g_)));
        const double via_r = p.via >= 0 ? b_.vias[p.via].diameter / 2 : 0;
        const double inset = via_r + p.c + sx_;
        auto far_inside = [&](Vec2 c, const std::vector<Vec2>& poly) {
            for (std::size_t i = 0; i < poly.size(); ++i)
                if (dist_point_shape(c, Shape::capsule(poly[i], poly[(i + 1) % poly.size()], 0)) < inset) return false;
            return true;
        };
        uint32_t plane_mask = 0;
        for (const auto& pl : b_.planes)
            if (pl.net == net && pl.layer < 32) plane_mask |= 1u << pl.layer;
        const Net& bn = b_.nets[net];
        for (std::size_t k = 0; k < p.terms.size(); ++k) {
            if (!p.fanout_pad[k] || p.terms[k].empty() || out_of_time()) continue;
            if (!hard_ && st.unreachable[k]) continue;
            const Pad& pad = b_.pads[bn.pads[k]];
            // The via must be within plane_fanout_um of the pad's copper (the box below is
            // only a search bound).
            auto near_pad = [&](Vec2 c) {
                for (const auto& cs : pad.copper)
                    if (dist_point_shape(c, cs.shape) <= opt_.plane_fanout_um) return true;
                return false;
            };
            Box pb;
            for (int t : p.terms[k]) pb.add(Vec2{static_cast<double>(node_x(t)), static_cast<double>(node_y(t))});
            int x0 = std::max(0, static_cast<int>(pb.x0) - reach), x1 = std::min(nx_ - 1, static_cast<int>(pb.x1) + reach);
            int y0 = std::max(0, static_cast<int>(pb.y0) - reach), y1 = std::min(ny_ - 1, static_cast<int>(pb.y1) + reach);
            if (++cx.goal_gen == 0) {
                std::fill(cx.goal.begin(), cx.goal.end(), 0);
                cx.goal_gen = 1;
            }
            int goals = 0;
            for (const auto& pl : b_.planes) {
                if (pl.net != net) continue;
                for (int y = y0; y <= y1; ++y)
                    for (int x = x0; x <= x1; ++x) {
                        Vec2 c = center(x, y);
                        if (!near_pad(c) || !point_in_polygon(c, pl.outline) || !far_inside(c, pl.outline)) continue;
                        bool in_hole = false;
                        for (const auto& w : pl.windows)
                            if (point_in_polygon(c, w) || !far_inside(c, w)) in_hole = true;
                        if (in_hole) continue;
                        cx.goal[idx(pl.layer, x, y)] = cx.goal_gen;
                        ++goals;
                    }
            }
            std::vector<int> path;
            bool ok = false;
            Box all{static_cast<double>(x0), static_cast<double>(y0), static_cast<double>(x1), static_cast<double>(y1)};
            // No tracks on the pour layers: a goal there is only reached by a via landing on it,
            // so the via itself sits at a checked site.
            cx.no_track_layers = plane_mask;
            for (int attempt = 0; goals > 0 && attempt < 32; ++attempt) {
                if (!search(cx, net, p.terms[k], all, x0, y0, x1, y1, path)) break;
                int bad = bad_via_in_path(net, path);
                if (bad < 0) {
                    ok = true;
                    break;
                }
                cx.own_via[static_cast<std::size_t>(node_y(bad)) * nx_ + node_x(bad)] = cx.own_via_gen;
            }
            cx.no_track_layers = 0;
            if (!ok) {
                if (cx.clipped) cx.clip_failed = true;
                else if (detail::may_mark_unreachable(hard_, cx.forbid_on, cx.forbid_any)) st.unreachable[k] = 1;
                continue;
            }
            ++st.routed;
            mark_own_vias(cx, net, path);
            st.junctions.push_back(path.front());
            st.junctions.push_back(path.back());
            std::vector<uint8_t> narrow(path.size(), 0);
            if (p.has_neck)
                for (std::size_t q = 0; q < path.size(); ++q) narrow[q] = in_neck(cx, path[q]) ? 1 : 0;
            st.conns.push_back({std::move(path), std::move(narrow)});
        }
    }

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
    // used, or a floor that lets small boards repair fully. interf_u's negotiation is 18M
    // expansions and its repair needs about as much again; coldfire's is 149M, and unbounded
    // repair there tripled the routing time for 7 more connections.
    static constexpr double kExtraWorkShare = 0.1;
    static constexpr long long kExtraWorkFloor = 40'000'000;
    long long extra_budget_ = 0, extra_used_ = 0;
    long long extra_open_ = -1;  // expansion count when the current budgeted step began, -1 = none
    long long extra_spent() const { return extra_used_ + (extra_open_ >= 0 ? total_expansions() - extra_open_ : 0); }
    bool extra_left() const { return extra_spent() < extra_budget_; }
    // Bracket a budgeted step: its work counts against the budget while it runs (so a long
    // repair chain stops placing nets once the budget is spent) and after.
    void extra_begin() { extra_open_ = total_expansions(); }
    void extra_end() {
        extra_used_ = extra_spent();
        extra_open_ = -1;
    }
    long long total_expansions() const {
        long long t = 0;
        for (const auto& w : ctx_) t += w.expansions;
        return t;
    }

    void build_dir_steps() {
        const float k = static_cast<float>(nl_ > 1 ? opt_.layer_direction_cost : 0.0);
        dir_step_.assign(static_cast<std::size_t>(nl_), {});
        for (int l = 0; l < nl_; ++l)
            for (int d = 0; d < 8; ++d) {
                float len = (d & 1) ? static_cast<float>(kSqrt2) : 1.0f;
                bool horizontal = kDy[d] == 0, vertical = kDx[d] == 0;
                bool against = (l % 2 == 0) ? vertical : horizontal;
                float pen = (d & 1) ? k / 2 : (against ? k : 0.0f);
                dir_step_[static_cast<std::size_t>(l)][static_cast<std::size_t>(d)] = len * (1.0f + pen);
            }
    }

    void build_coarse() {
        cf_ = 0;
        if (static_cast<std::size_t>(nx_) * ny_ < kCorridorMinCells) return;
        cf_ = std::max(3, static_cast<int>(std::lround(1000.0 / g_)));
        cnx_ = (nx_ + cf_ - 1) / cf_;
        cny_ = (ny_ + cf_ - 1) / cf_;
        cfree_.assign(static_cast<std::size_t>(nl_) * cnx_ * cny_, 0);
        for (int l = 0; l < nl_; ++l)
            for (int y = 0; y < ny_; ++y)
                for (int x = 0; x < nx_; ++x) {
                    std::size_t i = idx(l, x, y);
                    if (static_[i] == kFree && !wire_block_[i]) ++cfree_[(static_cast<std::size_t>(l) * cny_ + y / cf_) * cnx_ + x / cf_];
                }
    }

    // Coarse path from the pad's cells to the tree's, widened into cx.corr. Fills the fine
    // window the corridor spans. False if the coarse grid has no path.
    bool make_corridor(Ctx& cx, int net, const std::vector<int>& pad_terms, const std::vector<int>& tree, int win[4]) {
        const NetPlan& p = plans_[net];
        const int cl = cnx_ * cny_;
        auto cnode = [&](int n) { return (node_l(n) * cny_ + node_y(n) / cf_) * cnx_ + node_x(n) / cf_; };
        if (++cx.cseen_gen == 0) {
            std::fill(cx.cseen.begin(), cx.cseen.end(), 0);
            cx.cseen_gen = 1;
        }
        if (++cx.cgoal_gen == 0) {
            std::fill(cx.cgoal.begin(), cx.cgoal.end(), 0);
            cx.cgoal_gen = 1;
        }
        // Coarse cells the clip box (batched routing) allows.
        int cx0 = 0, cy0 = 0, cx1 = cnx_ - 1, cy1 = cny_ - 1;
        if (cx.clipped) {
            cx0 = cx.clip[0] / cf_, cy0 = cx.clip[1] / cf_, cx1 = cx.clip[2] / cf_, cy1 = cx.clip[3] / cf_;
        }
        Box gb;
        for (int n : tree) {
            int c = cnode(n);
            cx.cgoal[c] = cx.cgoal_gen;
            gb.add(Vec2{static_cast<double>(node_x(n) / cf_), static_cast<double>(node_y(n) / cf_)});
        }
        auto h = [&gb](int X, int Y) {
            double dx = std::max({0.0, gb.x0 - X, X - gb.x1}), dy = std::max({0.0, gb.y0 - Y, Y - gb.y1});
            return static_cast<float>(std::max(dx, dy) + (kSqrt2 - 1) * std::min(dx, dy));
        };
        const uint32_t pass = static_cast<uint32_t>(cf_);  // at least a row's worth of free cells
        std::vector<QItem>& open = cx.cheap;
        open.clear();
        for (int t : pad_terms) {
            int c = cnode(t);
            if (cx.cseen[c] == cx.cseen_gen) continue;
            cx.cseen[c] = cx.cseen_gen;
            cx.cgcost[c] = 0;
            cx.cparent[c] = -1;
            open.push_back({h(node_x(t) / cf_, node_y(t) / cf_), c});
            std::push_heap(open.begin(), open.end());
        }
        const float via_c = static_cast<float>(via_cost_ / cf_);
        int found = -1;
        while (!open.empty()) {
            std::pop_heap(open.begin(), open.end());
            QItem top = open.back();
            open.pop_back();
            int c = top.node, L = c / cl, Y = (c % cl) / cnx_, X = c % cnx_;
            float gc = cx.cgcost[c];
            if (top.f > gc + h(X, Y) + 1e-4f) continue;
            ++cx.coarse_expansions;
            if (cx.cgoal[c] == cx.cgoal_gen) {
                found = c;
                break;
            }
            auto relax = [&](int nc, float ng, int NX, int NY) {
                if (cx.cseen[nc] == cx.cseen_gen && ng >= cx.cgcost[nc]) return;
                cx.cseen[nc] = cx.cseen_gen;
                cx.cgcost[nc] = ng;
                cx.cparent[nc] = c;
                open.push_back({ng + h(NX, NY), nc});
                std::push_heap(open.begin(), open.end());
            };
            for (int d = 0; d < 8; ++d) {
                int NX = X + kDx[d], NY = Y + kDy[d];
                if (NX < cx0 || NX > cx1 || NY < cy0 || NY > cy1) continue;
                int nc = (L * cny_ + NY) * cnx_ + NX;
                if (cfree_[nc] < pass && cx.cgoal[nc] != cx.cgoal_gen) continue;
                relax(nc, gc + ((d & 1) ? static_cast<float>(kSqrt2) : 1.0f), NX, NY);
            }
            if (p.via >= 0 && cfree_[c] >= pass)
                for (int L2 = 0; L2 < nl_; ++L2) {
                    if (L2 == L) continue;
                    int nc = (L2 * cny_ + Y) * cnx_ + X;
                    if (cfree_[nc] < pass && cx.cgoal[nc] != cx.cgoal_gen) continue;
                    relax(nc, gc + via_c, X, Y);
                }
        }
        if (found < 0) return false;
        if (++cx.corr_gen == 0) {
            std::fill(cx.corr.begin(), cx.corr.end(), 0);
            cx.corr_gen = 1;
        }
        int bx0 = cnx_, by0 = cny_, bx1 = -1, by1 = -1;
        for (int c = found; c >= 0; c = cx.cparent[c]) {
            int Y = (c % cl) / cnx_, X = c % cnx_;
            for (int dy = -kCorridorR; dy <= kCorridorR; ++dy)
                for (int dx = -kCorridorR; dx <= kCorridorR; ++dx) {
                    int XX = X + dx, YY = Y + dy;
                    if (XX < 0 || YY < 0 || XX >= cnx_ || YY >= cny_) continue;
                    cx.corr[static_cast<std::size_t>(YY) * cnx_ + XX] = cx.corr_gen;
                    bx0 = std::min(bx0, XX), by0 = std::min(by0, YY), bx1 = std::max(bx1, XX), by1 = std::max(by1, YY);
                }
        }
        win[0] = bx0 * cf_;
        win[1] = by0 * cf_;
        win[2] = std::min(nx_ - 1, (bx1 + 1) * cf_ - 1);
        win[3] = std::min(ny_ - 1, (by1 + 1) * cf_ - 1);
        return true;
    }

    // Fine search confined to the corridor between the pad and the tree.
    bool corridor_search(Ctx& cx, int net, const std::vector<int>& sources, const Box& tbox, const std::vector<int>& pad_terms,
                         const std::vector<int>& tree, std::vector<int>& path) {
        if (cf_ == 0) return false;
        int win[4];
        ++cx.corridor_searches;
        if (!make_corridor(cx, net, pad_terms, tree, win)) return false;
        cx.corr_on = true;
        bool ok = search(cx, net, sources, tbox, win[0], win[1], win[2], win[3], path);
        cx.corr_on = false;
        if (ok) ++cx.corridor_hits;
        return ok;
    }

    // Connect a pad to the net's existing tree. The search runs from the tree towards the
    // pad: the pad's small terminal box gives A* a tight heuristic even for nets whose tree
    // spans the whole board. Only tree nodes near the pad seed the first, windowed attempt.
    bool route_connection(Ctx& cx, int net, const std::vector<int>& pad_terms, const std::vector<int>& tree, std::vector<int>& path) {
        ++cx.goal_gen;
        if (cx.goal_gen == 0) {
            std::fill(cx.goal.begin(), cx.goal.end(), 0);
            cx.goal_gen = 1;
        }
        Box pbox;
        for (int t : pad_terms) {
            cx.goal[t] = cx.goal_gen;
            pbox.add(Vec2{static_cast<double>(node_x(t)), static_cast<double>(node_y(t))});
        }
        auto dist_to_pad = [&](int n) {
            double dx = std::max({0.0, pbox.x0 - node_x(n), node_x(n) - pbox.x1});
            double dy = std::max({0.0, pbox.y0 - node_y(n), node_y(n) - pbox.y1});
            return std::max(dx, dy) + (kSqrt2 - 1) * std::min(dx, dy);
        };
        double dmin = 1e300;
        for (int n : tree) dmin = std::min(dmin, dist_to_pad(n));
        std::vector<int> near_tree;
        Box sb = pbox;
        for (int n : tree)
            if (dist_to_pad(n) <= dmin * 1.5 + 40) {
                near_tree.push_back(n);
                sb.add(Vec2{static_cast<double>(node_x(n)), static_cast<double>(node_y(n))});
            }
        double span = std::max(sb.x1 - sb.x0, sb.y1 - sb.y0);
        int margin = static_cast<int>(std::max(30.0, 0.5 * span));
        int rx0 = std::max(0, static_cast<int>(sb.x0) - margin), rx1 = std::min(nx_ - 1, static_cast<int>(sb.x1) + margin);
        int ry0 = std::max(0, static_cast<int>(sb.y0) - margin), ry1 = std::min(ny_ - 1, static_cast<int>(sb.y1) + margin);
        bool full = rx0 == 0 && ry0 == 0 && rx1 == nx_ - 1 && ry1 == ny_ - 1 && near_tree.size() == tree.size();
        // A* may re-open nodes, so the in-search via spacing test is advisory: re-check the
        // final path and forbid the offending via site until the path is clean.
        // Forward search (pad -> tree) explores less when the tree's bounding box is a good
        // heuristic; for sprawling trees (GND...) the box says "distance 0" and A* degrades to
        // Dijkstra, so search backwards from the nearby tree to the pad instead.
        Box tb;
        for (int n : tree) tb.add(Vec2{static_cast<double>(node_x(n)), static_cast<double>(node_y(n))});
        double box_d = std::max({0.0, tb.x0 - pbox.x1, pbox.x0 - tb.x1, tb.y0 - pbox.y1, pbox.y0 - tb.y1});
        bool forward = box_d >= 0.5 * dmin || dmin < 80;
        if (forward) {
            ++cx.goal_gen;
            if (cx.goal_gen == 0) {
                std::fill(cx.goal.begin(), cx.goal.end(), 0);
                cx.goal_gen = 1;
            }
            for (int n : tree) cx.goal[n] = cx.goal_gen;
            Box sb2 = tb;
            sb2.add(pbox);
            double sp2 = std::max(sb2.x1 - sb2.x0, sb2.y1 - sb2.y0);
            int mg = static_cast<int>(std::max(30.0, 0.5 * sp2));
            int ax0 = std::max(0, int(sb2.x0) - mg), ax1 = std::min(nx_ - 1, int(sb2.x1) + mg);
            int ay0 = std::max(0, int(sb2.y0) - mg), ay1 = std::min(ny_ - 1, int(sb2.y1) + mg);
            for (int attempt = 0; attempt < 32; ++attempt) {
                // Large windows: try the corridor first, it is far cheaper when it works.
                const bool big = static_cast<double>(ax1 - ax0 + 1) * (ay1 - ay0 + 1) > kCorridorFirstCells;
                bool found = big && corridor_search(cx, net, pad_terms, tb, pad_terms, tree, path);
                if (!found) found = search(cx, net, pad_terms, tb, ax0, ay0, ax1, ay1, path);
                if (!found && !big) found = corridor_search(cx, net, pad_terms, tb, pad_terms, tree, path);
                if (!found) {
                    int w[4];
                    fallback_window(sb2, w);
                    found = search(cx, net, pad_terms, tb, w[0], w[1], w[2], w[3], path);
                } else if (penalised() && want_clean_ && path_crosses(net, path)) {
                    // A crossing path from a corridor or window: a legal detour beyond it may exist.
                    int w[4];
                    fallback_window(sb2, w);
                    std::vector<int> alt;
                    if (search(cx, net, pad_terms, tb, w[0], w[1], w[2], w[3], alt) && !path_crosses(net, alt)) path.swap(alt);
                }
                if (!found) return false;
                int bad = bad_via_in_path(net, path);
                if (bad < 0) return true;
                cx.own_via[static_cast<std::size_t>(node_y(bad)) * nx_ + node_x(bad)] = cx.own_via_gen;
            }
            return false;
        }
        for (int attempt = 0; attempt < 32; ++attempt) {
            const bool big = static_cast<double>(rx1 - rx0 + 1) * (ry1 - ry0 + 1) > kCorridorFirstCells;
            bool found = big && corridor_search(cx, net, near_tree, pbox, pad_terms, near_tree, path);
            if (!found) found = search(cx, net, near_tree, pbox, rx0, ry0, rx1, ry1, path);
            if (!found && !full && !big) found = corridor_search(cx, net, tree, pbox, pad_terms, tree, path);
            if (!found && !full) {
                int w[4];
                fallback_window(sb, w);
                found = search(cx, net, tree, pbox, w[0], w[1], w[2], w[3], path);
            } else if (found && !full && penalised() && want_clean_ && path_crosses(net, path)) {
                int w[4];
                fallback_window(sb, w);
                std::vector<int> alt;
                if (search(cx, net, tree, pbox, w[0], w[1], w[2], w[3], alt) && !path_crosses(net, alt)) path.swap(alt);
            }
            if (!found) return false;
            int bad = bad_via_in_path(net, path);
            if (bad < 0) return true;
            cx.own_via[static_cast<std::size_t>(node_y(bad)) * nx_ + node_x(bad)] = cx.own_via_gen;
        }
        return false;
    }

    // Start a search series with nothing barred.
    void begin_forbid(Ctx& cx) const {
        detail::next_generation(cx.forbid, cx.forbid_gen, static_cast<std::size_t>(nl_) * nx_ * ny_);
        cx.forbid_on = true;
        cx.forbid_any = false;
    }

    // `net` (stamped) was just routed. If its own vertices are clean but other nets gained
    // conflicts (their disks are wider than its own), bar this net's path cells within reach
    // of those nets' conflicting vertices, its own pads' terminals excepted, and return how
    // many were barred (0: nothing to retry).
    int bar_reverse_conflicts(Ctx& cx, int net, const std::vector<int>& before) {
        if (conflicts(net) > 0) return 0;  // its own crossing: barring won't make it clean
        std::vector<int> cells;
        std::vector<detail::ReverseHit> hits;
        // A vertex of another net conflicts when its disk reaches this net's stamp, which
        // itself reaches past this net's path cells.
        const NetPlan& p = plans_[net];
        const int own = static_cast<int>(std::ceil(std::max(p.stamp_r, p.via_stamp_r) / g_)) + 1;
        for (std::size_t o = 0; o < states_.size(); ++o) {
            if (static_cast<int>(o) == net || states_[o].conns.empty()) continue;
            if (conflicts(static_cast<int>(o)) <= before[o]) continue;
            cells.clear();
            conflicts(static_cast<int>(o), &cells);
            const NetPlan& op = plans_[o];
            const int reach = std::max({disk_reach(op.track_disk), disk_reach(op.via_disk), disk_reach(op.neck_disk)}) + own;
            for (int v : cells) hits.push_back({v, reach, false});
        }
        if (hits.empty()) return 0;
        // Which hit vertices are vias (copper on every layer) of any other net.
        {
            std::set<int> hs;
            for (const auto& h : hits) hs.insert(h.node);
            std::set<int> vias;
            for (std::size_t o = 0; o < states_.size(); ++o) {
                if (static_cast<int>(o) == net) continue;
                for (const auto& c : states_[o].conns)
                    for (std::size_t k = 0; k + 1 < c.nodes.size(); ++k)
                        if (node_l(c.nodes[k + 1]) != node_l(c.nodes[k])) {
                            if (hs.count(c.nodes[k])) vias.insert(c.nodes[k]);
                            if (hs.count(c.nodes[k + 1])) vias.insert(c.nodes[k + 1]);
                        }
            }
            for (auto& h : hits) h.via = vias.count(h.node) > 0;
        }
        std::set<int> terms;
        for (const auto& t : p.terms) terms.insert(t.begin(), t.end());
        const int barred = detail::bar_near_hits(nx_, ny_, states_[net].conns, terms, hits, cx.forbid, cx.forbid_gen);
        if (barred > 0) cx.forbid_any = true;
        return barred;
    }

    // Penalised search (diagnostics, second chance, repair): sharing allowed but priced above
    // any detour.
    bool penalised() const { return penalised_; }
    // Only a clean result is any use (second chance, diagnostics): a penalised search that
    // finds a crossing path in its first window also tries the whole board.
    bool want_clean_ = false;
    // True if a path of `net` (not stamped) touches another net's copper.
    bool path_crosses(int net, const std::vector<int>& path) const {
        const NetPlan& p = plans_[net];
        for (std::size_t k = 0; k < path.size(); ++k) {
            const int n = path[k];
            const int l = node_l(n), x = node_x(n), y = node_y(n);
            if (occupancy_exact(l, x, y, p.track_disk) > 0) return true;
            if (k + 1 < path.size() && node_l(path[k + 1]) != l)
                for (int ll = 0; ll < nl_; ++ll)
                    if (occupancy_exact(ll, x, y, p.via_disk) > 0) return true;
        }
        return false;
    }

    // Second-attempt search window. Sharing-allowed passes may use the whole board (a
    // failure there marks the pad unreachable); no-sharing passes fail often and a
    // full-board failure costs seconds on big boards, so they widen the window instead.
    void fallback_window(const Box& b, int w[4]) const {
        if (!hard_) {
            w[0] = 0, w[1] = 0, w[2] = nx_ - 1, w[3] = ny_ - 1;
            return;
        }
        double span = std::max(b.x1 - b.x0, b.y1 - b.y0);
        int m = static_cast<int>(std::max(120.0, 1.5 * span));
        w[0] = std::max(0, static_cast<int>(b.x0) - m);
        w[1] = std::max(0, static_cast<int>(b.y0) - m);
        w[2] = std::min(nx_ - 1, static_cast<int>(b.x1) + m);
        w[3] = std::min(ny_ - 1, static_cast<int>(b.y1) + m);
    }

    // Returns a via node of `path` that sits too close to an earlier via of the path, or -1.
    int bad_via_in_path(int net, const std::vector<int>& path) const {
        double sp = plans_[net].via_spacing;
        std::vector<int> vias;
        for (std::size_t k = 0; k + 1 < path.size(); ++k) {
            if (node_l(path[k]) == node_l(path[k + 1])) continue;
            int n = path[k];
            for (int v : vias)
                if (len2(node_x(v) - node_x(n), node_y(v) - node_y(n)) * g_ < sp - 1e-9) return n;
            vias.push_back(n);
        }
        return -1;
    }

    // Distinct-net stamping of a net's copper into count_.
    void stamp_net(int net, int delta) {
        const NetPlan& p = plans_[net];
        const NetState& st = states_[net];
        if (st.conns.empty()) return;
        Timed timed(stamps_, stamp_seconds_, stamp_depth_);
        ++stamp_counter_;
        if (stamp_counter_ == 0) {
            std::fill(stamp_gen_.begin(), stamp_gen_.end(), 0);
            std::fill(stamp_gen_m_.begin(), stamp_gen_m_.end(), 0);
            stamp_counter_ = 1;
        }
        const double mc = m_ / g_;  // margin in cells
        // d = distance in cells; exact stamp if d <= r, margin stamp if d <= r + mc
        auto touch = [&](std::size_t i, double d, double r, double extra = 0) {
            if (d <= r + mc + extra + 1e-9 && stamp_gen_m_[i] != stamp_counter_) {
                stamp_gen_m_[i] = stamp_counter_;
                count_m_[i] = static_cast<uint16_t>(count_m_[i] + delta);
            }
            if (d <= r + 1e-9 && stamp_gen_[i] != stamp_counter_) {
                stamp_gen_[i] = stamp_counter_;
                count_[i] = static_cast<uint16_t>(count_[i] + delta);
            }
        };
        double rc = p.stamp_r / g_;
        double vr = p.via_stamp_r / g_;
        for (const auto& c : st.conns) {
            for (std::size_t k = 0; k < c.nodes.size(); ++k) {
                int n = c.nodes[k];
                int l = node_l(n), x = node_x(n), y = node_y(n);
                int nn = k + 1 < c.nodes.size() ? c.nodes[k + 1] : n;
                if (node_l(nn) != l) {
                    // via: stamp on every layer
                    // Conflicts at a via vertex are counted with a disk 2m wider than exact (see
                    // via_disk), so the no-sharing margin map keeps tracks that much further off
                    // too: otherwise a hard-mode reroute could be legal yet counted as a clash.
                    const double vx = p.via_padded ? 2 * m_ / g_ : 0.0;
                    int r = static_cast<int>(std::ceil(vr + mc + vx));
                    for (int yy = std::max(0, y - r); yy <= std::min(ny_ - 1, y + r); ++yy)
                        for (int xx = std::max(0, x - r); xx <= std::min(nx_ - 1, x + r); ++xx) {
                            double d = len2(xx - x, yy - y);
                            if (d <= vr + mc + vx + 1e-9)
                                for (int ll = 0; ll < nl_; ++ll) touch(idx(ll, xx, yy), d, vr, vx);
                        }
                    nn = n;
                }
                int x2 = node_x(nn), y2 = node_y(nn);
                // a segment touching a neck-down zone is routed (and stamped) narrow
                bool narrow = c.narrow[k] || (k + 1 < c.nodes.size() && nn != n && c.narrow[k + 1]);
                double rs = narrow ? p.stamp_r_neck / g_ : rc;
                // Padded conflict disk (wider or higher-clearance class): widen the margin
                // stamp by the same 2m, as for vias below.
                const double tx = (narrow ? !p.neck_exact_edges : !p.exact_edges) ? 2 * m_ / g_ : 0.0;
                int r = static_cast<int>(std::ceil(rs + mc + tx));
                for (int yy = std::max(0, std::min(y, y2) - r); yy <= std::min(ny_ - 1, std::max(y, y2) + r); ++yy)
                    for (int xx = std::max(0, std::min(x, x2) - r); xx <= std::min(nx_ - 1, std::max(x, x2) + r); ++xx) {
                        double d = dist_point_segment({double(xx), double(yy)}, {double(x), double(y)}, {double(x2), double(y2)});
                        if (d <= rs + mc + tx + 1e-9) touch(idx(l, xx, yy), d, rs, tx);
                    }
            }
        }
    }

    // Number of this net's vertices that sit inside another net's stamp.
    int conflicts(int net, std::vector<int>* cells = nullptr) const {
        Timed timed(conflict_calls_, conflict_seconds_, conflict_depth_);
        int bad = 0;
        for (const auto& c : states_[net].conns) bad += conn_conflicts(net, c, cells);
        return bad;
    }

    // Conflicting vertices of one connection of `net` (which must be stamped).
    int conn_conflicts(int net, const Conn& c, std::vector<int>* cells = nullptr) const {
        int bad = 0;
        for (std::size_t k = 0; k < c.nodes.size(); ++k)
            if (vertex_conflict(net, c, k)) {
                ++bad;
                if (cells) cells->push_back(c.nodes[k]);
            }
        return bad;
    }

    bool vertex_conflict(int net, const Conn& c, std::size_t k) const {
        const NetPlan& p = plans_[net];
        const int n = c.nodes[k];
        const int l = node_l(n), x = node_x(n), y = node_y(n);
        const bool is_via = k + 1 < c.nodes.size() && node_l(c.nodes[k + 1]) != l;
        int occ = occupancy_exact(l, x, y, c.narrow[k] ? p.neck_disk : p.track_disk) - 1;
        if (is_via)
            for (int ll = 0; ll < nl_; ++ll) occ = std::max(occ, occupancy_exact(ll, x, y, p.via_disk) - 1);
        return occ > 0;
    }

    // Conflicting vertices of `net` inside the cell box bx (x0, y0, x1, y1).
    int conflicts_in(int net, const int bx[4]) const {
        Timed timed(conflict_calls_, conflict_seconds_, conflict_depth_);
        int bad = 0;
        for (const auto& c : states_[net].conns)
            for (std::size_t k = 0; k < c.nodes.size(); ++k) {
                const int x = node_x(c.nodes[k]), y = node_y(c.nodes[k]);
                if (x >= bx[0] && x <= bx[2] && y >= bx[1] && y <= bx[3] && vertex_conflict(net, c, k)) ++bad;
            }
        return bad;
    }

    bool out_of_time() const {
        const bool out = (has_deadline_ && std::chrono::steady_clock::now() > deadline_) || cancelled();
        if (out) stopped_early_.store(true, std::memory_order_relaxed);
        return out;
    }
    // Set once the time limit or a cancel has cut any work short: such a run depends on
    // timing, so it is neither reproducible nor comparable by its work counts.
    mutable std::atomic<bool> stopped_early_{false};

    // Polls opt_.cancel at most every 100 ms; once it says stop, stays stopped.
    bool cancelled() const {
        if (!opt_.cancel) return false;
        if (cancelled_.load(std::memory_order_relaxed)) return true;
        const long long now = std::chrono::duration_cast<std::chrono::milliseconds>(
                                  std::chrono::steady_clock::now().time_since_epoch())
                                  .count();
        long long last = last_cancel_poll_.load(std::memory_order_relaxed);
        if (now - last < 100 || !last_cancel_poll_.compare_exchange_strong(last, now)) return false;
        if (opt_.cancel()) cancelled_.store(true);
        return cancelled_.load();
    }
    mutable std::atomic<bool> cancelled_{false};
    mutable std::atomic<long long> last_cancel_poll_{0};

    void progress(const std::string& phase, int pass = 0, int conflicts = 0) const {
        if (!opt_.progress) return;
        Progress pr;
        pr.phase = phase;
        pr.pass = pass;
        pr.nets_in_conflict = conflicts;
        pr.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t_start_).count();
        opt_.progress(pr);
    }

    std::chrono::steady_clock::time_point t_start_ = std::chrono::steady_clock::now();

    // Window a net's routing is expected to stay in (pads + search margin + stamp reach), in cells.
    Box net_window(int net) const {
        Box b;
        for (const auto& t : plans_[net].terms)
            for (int n : t) b.add(Vec2{static_cast<double>(node_x(n)), static_cast<double>(node_y(n))});
        if (b.empty()) return b;
        double span = std::max(b.x1 - b.x0, b.y1 - b.y0);
        double reach = std::max(plans_[net].stamp_r, plans_[net].via_stamp_r) / g_;
        return b.inflated(std::max(30.0, 0.5 * span) + reach + 2);
    }

    // One sharing-allowed routing pass. Nets are taken in order and grouped into batches
    // whose windows don't overlap; a batch is ripped up, routed concurrently against the
    // shared maps as they stand, then stamped back in order. Batch membership doesn't depend
    // on the thread count, so results are identical however many threads run.
    struct Seed {
        bool ok = false;
        std::vector<Conn> conns;
        std::vector<uint8_t> pads;
    };
    std::vector<Seed> batch_seeds_;  // per batch entry, filled by route_pass

    // Route a batch entry: from its clean seed when there is one, else from scratch.
    void route_batch_net(Ctx& cx, const std::vector<int>& batch, std::size_t k) {
        if (k < batch_seeds_.size() && batch_seeds_[k].ok)
            route_net_from(cx, batch[k], batch_seeds_[k].conns, batch_seeds_[k].pads);
        else
            route_net(cx, batch[k]);
    }

    void route_pass(const std::vector<int>& todo, bool partial = false) {
        const std::size_t kBatch = static_cast<std::size_t>(std::max(1, opt_.batch_size));
        constexpr std::size_t kLookahead = 256;
        std::vector<char> taken(todo.size(), 0);
        std::size_t first = 0;
        while (first < todo.size()) {
            if (out_of_time()) break;
            std::vector<int> batch;
            std::vector<Box> boxes;
            std::size_t scanned = 0;
            for (std::size_t k = first; k < todo.size() && batch.size() < kBatch && scanned < kLookahead; ++k) {
                if (taken[k]) continue;
                ++scanned;
                Box w = net_window(todo[k]);
                bool clear = true;
                for (const auto& o : boxes)
                    if (!(w.x1 < o.x0 || w.x0 > o.x1 || w.y1 < o.y0 || w.y0 > o.y1)) {
                        clear = false;
                        break;
                    }
                if (!clear) continue;
                taken[k] = 1;
                batch.push_back(todo[k]);
                boxes.push_back(w);
            }
            while (first < todo.size() && taken[first]) ++first;
            // Connection-level negotiation: after the first pass a conflicting net keeps its
            // clean connections (taken while it is still stamped) and reroutes the rest.
            batch_seeds_.assign(batch.size(), {});
            if (partial)
                for (std::size_t k = 0; k < batch.size(); ++k) {
                    Seed& sd = batch_seeds_[k];
                    sd.ok = clean_seed(batch[k], sd.conns, sd.pads);
                }
            for (int n : batch) stamp_net(n, -1);
            const long long e0 = batch.size() > 1 ? work_now().expansions : 0;
            std::vector<char> deferred = run_batch(batch);
            ++phase_open_.batches;
            phase_open_.batched_nets += static_cast<int>(batch.size());
            if (batch.size() > 1) phase_open_.parallel_expansions += work_now().expansions - e0;
            for (std::size_t k = 0; k < batch.size(); ++k)
                if (!deferred[k]) stamp_net(batch[k], +1);
            // Nets that didn't fit their window route alone, in batch order, unclipped.
            for (std::size_t k = 0; k < batch.size(); ++k) {
                if (!deferred[k]) continue;
                if (!out_of_time()) {
                    ++phase_open_.solo_reroutes;
                    route_batch_net(ctx_[0], batch, k);
                }
                stamp_net(batch[k], +1);
            }
        }
    }

    // Search box (in cells) a batched net is confined to: its window less the stamp reach,
    // so everything it stamps or reads stays inside its (disjoint) window.
    void batch_clip(int net, int clip[4]) const {
        Box w = net_window(net);
        if (w.empty()) {  // no terminals: nothing will be routed, so don't clip
            clip[0] = 0, clip[1] = 0, clip[2] = nx_ - 1, clip[3] = ny_ - 1;
            return;
        }
        double reach = std::max(plans_[net].stamp_r, plans_[net].via_stamp_r) / g_ + 2;
        clip[0] = std::max(0, static_cast<int>(std::ceil(w.x0 + reach)));
        clip[1] = std::max(0, static_cast<int>(std::ceil(w.y0 + reach)));
        clip[2] = std::min(nx_ - 1, static_cast<int>(std::floor(w.x1 - reach)));
        clip[3] = std::min(ny_ - 1, static_cast<int>(std::floor(w.y1 - reach)));
    }

    // Route the nets of a batch, spreading them over the worker contexts. A net is only
    // started before the deadline: one not started keeps its previous routing, which the
    // caller stamps back. A worker's exception is rethrown here once every thread has joined.
    // In a batch of several nets each search is clipped to the net's window; the result
    // flags the nets that need rerouting alone. Clipping depends only on the batch, never on
    // the thread count, so the output is the same for any number of threads.
    std::vector<char> run_batch(const std::vector<int>& batch) {
        std::vector<char> deferred(batch.size(), 0);
        const bool clip = batch.size() > 1;
        auto one = [&](Ctx& cx, std::size_t k) {
            cx.clipped = clip;
            cx.clip_failed = false;
            if (clip) batch_clip(batch[k], cx.clip);
            route_batch_net(cx, batch, k);
            deferred[k] = cx.clip_failed ? 1 : 0;
            cx.clipped = cx.clip_failed = false;
        };
        std::size_t workers = std::min<std::size_t>(ctx_.size(), batch.size());
        if (workers <= 1) {
            for (std::size_t k = 0; k < batch.size(); ++k) {
                if (out_of_time()) break;
                one(ctx_[0], k);
            }
            return deferred;
        }
        std::atomic<std::size_t> next{0};
        std::vector<std::exception_ptr> errors(workers);
        auto work = [&](std::size_t t) {
            try {
                for (std::size_t k = next.fetch_add(1); k < batch.size(); k = next.fetch_add(1)) {
                    if (out_of_time()) break;
                    one(ctx_[t], k);
                }
            } catch (...) {
                errors[t] = std::current_exception();
                next.store(batch.size());
            }
        };
        std::vector<std::thread> pool;
        pool.reserve(workers - 1);
        struct Joiner {
            std::vector<std::thread>& threads;
            ~Joiner() {
                for (auto& th : threads)
                    if (th.joinable()) th.join();
            }
        } joiner{pool};
        for (std::size_t t = 1; t < workers; ++t) pool.emplace_back(work, t);
        work(0);
        for (auto& th : pool) th.join();
        for (auto& e : errors)
            if (e) std::rethrow_exception(e);
        return deferred;
    }

    void negotiate(RouteResult& res) {
        Ctx& cx = ctx_[0];
        // Negotiation gets 70% of the time budget; the endgame needs the rest to reroute
        // conflicting nets instead of just deleting them.
        std::chrono::steady_clock::time_point final_deadline{};
        if (opt_.time_limit_s > 0) {
            has_deadline_ = true;
            auto now = std::chrono::steady_clock::now();
            final_deadline = now + std::chrono::milliseconds(static_cast<long long>(opt_.time_limit_s * 1000));
            deadline_ = now + std::chrono::milliseconds(static_cast<long long>(opt_.time_limit_s * 700));
        }
        std::vector<int> order;
        for (std::size_t i = 0; i < plans_.size(); ++i)
            if (plans_[i].routable) order.push_back(static_cast<int>(i));
        std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return plans_[a].hpwl < plans_[b].hpwl; });
        res.nets_to_route = static_cast<int>(order.size());

        std::vector<int> todo = order;
        float pres = 0.5f;
        int iter = 0;
        std::size_t best_conflicts = std::numeric_limits<std::size_t>::max();
        int since_best = 0;
        for (; iter < std::max(1, opt_.max_iterations) && !todo.empty(); ++iter) {
            pres_ = iter == 0 ? 0.0f : pres;
            hard_ = false;
            phase("negotiate " + std::to_string(iter + 1));
            route_pass(todo, opt_.partial_negotiation && iter > 0);
            std::vector<int> cells;
            std::vector<int> next;
            for (int n : order) {
                cells.clear();
                if (conflicts(n, &cells) > 0) {
                    next.push_back(n);
                    for (int cell : cells) hist_[cell] += static_cast<float>(opt_.hist_increment);
                }
            }
            long long searches = 0, expansions = 0, corridors = 0, corridor_hits = 0;
            for (const auto& w : ctx_) {
                searches += w.searches;
                expansions += w.expansions;
                corridors += w.corridor_searches;
                corridor_hits += w.corridor_hits;
            }
            std::ostringstream ss;
            ss << "iteration " << iter + 1 << ": " << todo.size() << " nets routed, " << next.size()
               << " still in conflict (" << searches << " searches, " << expansions / 1000 << "k expansions, "
               << corridor_hits << "/" << corridors << " corridor hits, "
               << std::chrono::duration<double>(std::chrono::steady_clock::now() - t_start_).count() << " s)";
            log(ss.str());
            progress("negotiate", iter + 1, static_cast<int>(next.size()));
            if (next.size() < best_conflicts) {
                best_conflicts = next.size();
                since_best = 0;
            } else if (++since_best >= opt_.stall_iterations && opt_.stall_iterations > 0) {
                note(res, "negotiation stopped after " + std::to_string(iter + 1) + " passes without progress");
                ++iter;
                break;
            }
            if (opt_.reroute_all && !next.empty())
                todo = order;
            else
                todo.swap(next);
            // Cap stops unbounded growth over long runs (lower caps measurably hurt completion).
            pres = std::min(pres * static_cast<float>(opt_.pres_growth), 1e9f);
            if (out_of_time()) {
                if (!cancelled()) note(res, "time limit reached during negotiation");
                ++iter;
                break;
            }
        }
        res.iterations = iter;

        if (has_deadline_) deadline_ = final_deadline;
        phase("endgame");
        progress("endgame");
        // The penalised second chance and rip-up repair may spend at most this much search
        // work (A* expansions, a deterministic measure) in total, relative to negotiation.
        extra_budget_ = std::max(kExtraWorkFloor, static_cast<long long>(kExtraWorkShare * static_cast<double>(total_expansions())));
        extra_used_ = 0;
        // Endgame: settle conflicts one net at a time. The cheapest conflicting net (fewest
        // connections, then most conflicts) is ripped up and rerouted without sharing, keeping
        // whatever part of it still fits. Conflicts only ever decrease, so this terminates.
        hard_ = true;
        pres_ = 0;
        int resolved = 0, clashes = 0, partial = 0, trimmed = 0, penalised_wins = 0;
        int forbid_retries = 0, forbid_exhausted = 0;  // reverse-conflict re-searches (see reverse_bar.hpp)
        for (int guard = 0; guard < 4 * static_cast<int>(order.size()) + 4; ++guard) {
            int worst = -1, wc = 0, wconn = 0;
            for (int n : order) {
                int c = conflicts(n);
                if (c == 0) continue;
                int conn = states_[n].connections;
                if (worst < 0 || conn < wconn || (conn == wconn && c > wc)) {
                    wc = c;
                    wconn = conn;
                    worst = n;
                }
            }
            if (worst < 0) break;
            ++resolved;
            // The net's clean connections, and the largest group of pads they still join.
            std::vector<Conn> seed;
            std::vector<uint8_t> seed_pads;
            const bool has_seed = clean_seed(worst, seed, seed_pads);
            const NetState saved = states_[worst];
            stamp_net(worst, -1);
            const std::vector<int> before = conflict_counts(worst);
            // Try a state; keep it if it introduces no conflict, else rip it up again.
            auto attempt = [&](auto&& build) {
                build();
                stamp_net(worst, +1);
                if (!introduced_conflicts(worst, before)) return true;
                stamp_net(worst, -1);
                return false;
            };
            // 1. Keep the clean connections and reroute only the pads the conflicting ones
            //    joined; big nets (GND) then keep most of their routing.
            if (has_seed && !out_of_time() && attempt([&] { route_net_from(cx, worst, seed, seed_pads); })) {
                ++partial;
                continue;
            }
            // 2. Reroute the whole net.
            if (!out_of_time() && attempt([&] { route_net(cx, worst); })) continue;
            // 3. Keep just the clean connections; their other pads stay unrouted.
            if (has_seed && attempt([&] { seed_state(worst, saved, seed, seed_pads); })) {
                ++trimmed;
                states_[worst].fate = 1;
                continue;
            }
            // 4. Remove the net.
            ++clashes;
            states_[worst] = saved;
            states_[worst].conns.clear();
            states_[worst].junctions.clear();
            states_[worst].routed = 0;
            states_[worst].fate = 2;
        }
        // Second chance for incomplete nets now that the board has settled: first extend the
        // net's existing tree, then try routing it afresh.
        auto second_chance = [&](int first_pass) {
        for (int n : order) {
            NetState& st = states_[n];
            if (st.routed >= st.connections) continue;
            std::vector<Conn> seed;
            std::vector<uint8_t> seed_pads;
            bool has_seed = clean_seed(n, seed, seed_pads, /*need_conflict=*/false);
            // Passes 0-1 search without sharing (margin map, bounded window). Passes 2-3 search
            // the whole board with sharing allowed but priced far above any detour, then keep
            // the result only if it crosses no other net: the margin map and window of the
            // no-sharing search can miss a long legal detour that exact accounting accepts.
            bool kept = false;  // an earlier pass changed the net: its clean part must be recomputed
            for (int pass = std::max(first_pass, has_seed ? 0 : 1); pass < 4 && st.routed < st.connections; ++pass) {
                if (out_of_time()) break;
                if (pass == 2 && kept) {
                    seed.clear();
                    seed_pads.clear();
                    has_seed = clean_seed(n, seed, seed_pads, /*need_conflict=*/false);
                }
                if (pass == 2 && !has_seed) continue;
                if (pass >= 2 && !extra_left()) break;
                NetState saved = st;
                stamp_net(n, -1);
                std::vector<int> before = conflict_counts(n);
                const bool penalised = pass >= 2;
                if (penalised) {
                    hard_ = false;
                    pres_ = kPenalisedPres;
                    penalised_ = true;
                    want_clean_ = true;
                    extra_begin();
                }
                auto search = [&] {
                    if (pass == 0 || pass == 2) route_net_from(cx, n, seed, seed_pads);
                    else route_net(cx, n);
                    return st.routed > saved.routed;
                };
                if (!penalised) {
                    search();
                } else {
                    // A path whose own vertices are clean can still sit inside a wider net's
                    // clearance (its disk reaches further than this net's): bar those cells
                    // and search again.
                    begin_forbid(cx);
                    const detail::ForbidRun fr = detail::run_forbid_rounds(
                        detail::kForbidRounds, search,
                        [&] {
                            stamp_net(n, +1);
                            const int barred = bar_reverse_conflicts(cx, n, before);
                            stamp_net(n, -1);
                            return barred;
                        },
                        [&] { st = saved; });
                    cx.forbid_on = false;
                    forbid_retries += fr.barred_rounds;
                    forbid_exhausted += fr.exhausted ? 1 : 0;
                }
                if (penalised) {
                    hard_ = true;
                    pres_ = 0;
                    penalised_ = false;
                    want_clean_ = false;
                    extra_end();
                }
                stamp_net(n, +1);
                if (st.routed <= saved.routed || introduced_conflicts(n, before)) {
                    stamp_net(n, -1);
                    st = std::move(saved);
                    stamp_net(n, +1);
                } else {
                    kept = true;
                    if (penalised) ++penalised_wins;
                }
            }
        }
        };
        phase("second chance");
        second_chance(0);

        // Rip-up repair: an incomplete net takes its least-conflicting path through the nets in
        // its way, which are then rerouted around it. Kept only if the board routes more
        // connections in total and stays conflict-free; otherwise everything is restored.
        int repairs = 0;
        if (opt_.repair_rounds > 0) {
            phase("repair");
            progress("repair");
        }
        for (int round = 0; round < opt_.repair_rounds; ++round) {
            int gained = 0;
            for (int n : order) {
                if (out_of_time() || !extra_left()) break;
                if (states_[n].routed >= states_[n].connections || plans_[n].fanout) continue;
                extra_begin();
                if (try_rip_up(cx, n)) ++gained;
                extra_end();
            }
            repairs += gained;
            log("repair round " + std::to_string(round + 1) + ": " + std::to_string(gained) + " nets improved, " +
                std::to_string(repair_attempts_) + " attempts, " + std::to_string(repair_reroutes_) + " reroutes, " +
                std::to_string(std::chrono::duration<double>(std::chrono::steady_clock::now() - t_start_).count()) + " s");
            if (gained == 0) break;
        }
        if (!extra_left() && opt_.repair_rounds > 0) note(res, "rip-up repair stopped at its work budget");
        if (repairs > 0) note(res, std::to_string(repairs) + " incomplete nets were completed further by ripping up and rerouting the nets in their way");
        if (opt_.cleanup) {
            phase("cleanup");
            progress("cleanup");
            cleanup(res, order);
            // Clean-up moves nets (shorter, fewer vias): room a long detour needed may now be
            // free, so incomplete nets get the whole-board detour once more.
            phase("cleanup second chance");
            second_chance(2);
        }
        // After clean-up's second chance, so its gains are counted too.
        if (penalised_wins > 0)
            note(res, std::to_string(penalised_wins) + " incomplete nets gained connections from a whole-board detour after the endgame");
        if (forbid_retries > 0 || forbid_exhausted > 0)
            note(res, "whole-board detours: " + std::to_string(forbid_retries) +
                          " re-searches after barring cells inside a wider net's clearance" +
                          (forbid_exhausted ? " (" + std::to_string(forbid_exhausted) + " still too close after " +
                                                  std::to_string(detail::kForbidRounds) + ")"
                                            : std::string()));
        hard_ = false;
        if (cancelled()) note(res, "cancelled: routing stopped early; the result is what was routed by then");
        long long corridors = 0, corridor_hits = 0;
        for (const auto& w : ctx_) {
            corridors += w.corridor_searches;
            corridor_hits += w.corridor_hits;
        }
        if (corridors > 0)
            note(res, "coarse-grid corridors: " + std::to_string(corridor_hits) + " of " + std::to_string(corridors) +
                          " searches found a path inside their corridor");
        if (resolved > 0)
            note(res, std::to_string(resolved) + " conflicting nets were rerouted without sharing after negotiation" +
                          (partial ? " (" + std::to_string(partial) + " kept their clean connections)" : std::string()) +
                          (trimmed ? " (" + std::to_string(trimmed) + " lost only their conflicting connections)" : std::string()) +
                          (clashes ? " (" + std::to_string(clashes) + " clashed and were removed)" : std::string()));
    }

    // ------------------------------------------------------------- rip-up repair
    // Undo log: every state change made by a repair is recorded so that a failed attempt,
    // at any depth, restores the board (states and stamps) exactly.
    struct Undo {
        int net;
        NetState st;
    };
    std::vector<Undo> undo_;

    void change_begin(int net) {
        stamp_net(net, -1);
        undo_.push_back({net, states_[net]});
    }
    void undo_to(std::size_t mark) {
        while (undo_.size() > mark) {
            Undo u = std::move(undo_.back());
            undo_.pop_back();
            stamp_net(u.net, -1);
            states_[u.net] = std::move(u.st);
            stamp_net(u.net, +1);
        }
    }
    long long total_routed() const {
        long long t = 0;
        for (const auto& st : states_) t += st.routed;
        return t;
    }
    // Cell box around everything the undo log changed since `mark` (old and new copper),
    // widened by the farthest any stamp reaches: outside it no conflict count can change.
    // Returns false when nothing changed.
    bool change_box(std::size_t mark, int bx[4]) const {
        empty_box(bx);
        for (std::size_t i = mark; i < undo_.size(); ++i) {
            grow_box(undo_[i].st, bx);
            grow_box(states_[undo_[i].net], bx);
        }
        return widen_box(bx);
    }
    void empty_box(int bx[4]) const { bx[0] = nx_, bx[1] = ny_, bx[2] = -1, bx[3] = -1; }
    void grow_box(const NetState& st, int bx[4]) const {
        for (const auto& c : st.conns)
            for (int n : c.nodes) {
                bx[0] = std::min(bx[0], node_x(n));
                bx[1] = std::min(bx[1], node_y(n));
                bx[2] = std::max(bx[2], node_x(n));
                bx[3] = std::max(bx[3], node_y(n));
            }
    }
    // Widen a box by the stamp reach; false (box unchanged) when it is empty.
    bool widen_box(int bx[4]) const {
        if (bx[2] < 0) return false;
        bx[0] = std::max(0, bx[0] - reach_cells_);
        bx[1] = std::max(0, bx[1] - reach_cells_);
        bx[2] = std::min(nx_ - 1, bx[2] + reach_cells_);
        bx[3] = std::min(ny_ - 1, bx[3] + reach_cells_);
        return true;
    }
    bool touches(int net, const int bx[4]) const {
        for (const auto& c : states_[net].conns)
            for (int n : c.nodes) {
                const int x = node_x(n), y = node_y(n);
                if (x >= bx[0] && x <= bx[2] && y >= bx[1] && y <= bx[3]) return true;
            }
        return false;
    }
    // Conflict count inside bx of every net with copper there (others 0).
    std::vector<int> conflicts_in_box(const int bx[4]) const {
        std::vector<int> c(states_.size(), 0);
        for (std::size_t o = 0; o < states_.size(); ++o)
            if (!states_[o].conns.empty() && touches(static_cast<int>(o), bx)) c[o] = conflicts_in(static_cast<int>(o), bx);
        return c;
    }
    // The board was conflict-free at `mark`: is it still? Only copper near the changes can
    // have gained conflicts.
    bool clean_since(std::size_t mark) const {
        int bx[4];
        if (!change_box(mark, bx)) return true;
        for (std::size_t o = 0; o < states_.size(); ++o)
            if (!states_[o].conns.empty() && touches(static_cast<int>(o), bx) && conflicts_in(static_cast<int>(o), bx) > 0)
                return false;
        return true;
    }
    // Reroute a stamped net. mode: 0 from its clean part, 1 afresh (both without sharing),
    // 2 and 3 the same with sharing allowed but priced above any detour. The net is left
    // stamped; returns false (doing nothing) for mode 0/2 when it has no clean part.
    long long repair_attempts_ = 0, repair_reroutes_ = 0;
    bool reroute(Ctx& cx, int net, int mode) {
        ++repair_reroutes_;
        std::vector<Conn> seed;
        std::vector<uint8_t> pads;
        const bool from_seed = mode == 0 || mode == 2;
        if (from_seed && !clean_seed(net, seed, pads, /*need_conflict=*/false)) return false;
        change_begin(net);
        const bool penalised = mode >= 2;
        if (penalised) {
            hard_ = false;
            pres_ = kPenalisedPres;
            penalised_ = true;
        }
        if (from_seed) route_net_from(cx, net, seed, pads);
        else route_net(cx, net);
        hard_ = true;
        pres_ = 0;
        penalised_ = false;
        stamp_net(net, +1);
        return true;
    }

    // Reroute net b (stamped) in the first way that is clean (b crosses nothing and no other
    // net gains a conflict, compared in the box around b's old and new copper) and routes at
    // least `target` connections, else the clean way that routes the most if that beats
    // `floor`. Tries its clean part first, then afresh; without, then with penalised sharing.
    // Returns false, leaving b as it was, if no way qualifies.
    bool place_net(Ctx& cx, int b, int target, int floor) {
        int best_mode = -1, best_routed = floor;
        for (int mode : {0, 2, 1, 3}) {
            if (out_of_time() || !extra_left()) break;
            const std::size_t mk = undo_.size();
            if (!reroute(cx, b, mode)) continue;
            int bx[4];
            change_box(mk, bx);
            const std::vector<int> after = conflicts_in_box(bx);
            const int r = states_[b].routed;
            undo_to(mk);
            const std::vector<int> before = conflicts_in_box(bx);
            bool clean = after[static_cast<std::size_t>(b)] == 0;
            for (std::size_t o = 0; clean && o < after.size(); ++o)
                if (static_cast<int>(o) != b && after[o] > before[o]) clean = false;
            if (clean && r > best_routed) {
                best_routed = r;
                best_mode = mode;
            }
            if (clean && r >= target) break;
        }
        if (best_mode < 0) return false;
        reroute(cx, b, best_mode);  // deterministic: the same result again
        return true;
    }

    // Repair attempt for incomplete net `n` (endgame, hard mode, conflict-free board): kept
    // if the board then routes more connections in total and is still conflict-free.
    bool try_rip_up(Ctx& cx, int n) {
        // A net whose last attempt failed is only retried once a later repair changed the
        // board where that attempt worked.
        if (static_cast<std::size_t>(n) < repair_fail_.size() && repair_fail_[n].seq >= 0) {
            const RepairBox& f = repair_fail_[n];
            bool touched = false;
            for (std::size_t i = static_cast<std::size_t>(f.seq); i < repair_wins_.size() && !touched; ++i)
                touched = boxes_overlap(f.box, repair_wins_[i].box);
            if (!touched) return false;
        }
        ++repair_attempts_;
        const std::size_t mark = undo_.size();
        const long long base = total_routed();
        std::vector<int> locked{n};
        if (repair_net(cx, n, kRepairDepth, locked)) {
            // Moving nets may have freed room for other incomplete nets nearby: a repair that
            // costs a blocker one connection can still pay off when it lets two others in.
            int bx[4];
            if (change_box(mark, bx))
                for (std::size_t o = 0; o < states_.size(); ++o) {
                    const NetState& st = states_[o];
                    if (out_of_time() || !extra_left()) break;
                    if (static_cast<int>(o) == n || st.routed >= st.connections || plans_[o].fanout) continue;
                    bool near = touches(static_cast<int>(o), bx);
                    for (std::size_t k = 0; !near && k < plans_[o].terms.size(); ++k)
                        for (int t : plans_[o].terms[k])
                            if (node_x(t) >= bx[0] && node_x(t) <= bx[2] && node_y(t) >= bx[1] && node_y(t) <= bx[3]) {
                                near = true;
                                break;
                            }
                    if (near) place_net(cx, static_cast<int>(o), st.connections, st.routed);
                }
        }
        RepairBox rb;
        const bool changed = change_box(mark, rb.box);
        if (total_routed() > base && clean_since(mark)) {
            undo_.resize(mark);
            repair_wins_.push_back(rb);
            return true;
        }
        undo_to(mark);
        if (repair_fail_.size() != states_.size()) repair_fail_.assign(states_.size(), RepairBox{});
        if (!changed) {
            // Nothing was kept even briefly: the net's own copper and pads bound the area.
            empty_box(rb.box);
            grow_box(states_[n], rb.box);
            for (const auto& t : plans_[n].terms)
                for (int node : t) {
                    rb.box[0] = std::min(rb.box[0], node_x(node));
                    rb.box[1] = std::min(rb.box[1], node_y(node));
                    rb.box[2] = std::max(rb.box[2], node_x(node));
                    rb.box[3] = std::max(rb.box[3], node_y(node));
                }
            widen_box(rb.box);
        }
        rb.seq = static_cast<int>(repair_wins_.size());
        repair_fail_[n] = rb;
        return false;
    }
    struct RepairBox {
        int box[4] = {0, 0, -1, -1};
        int seq = -1;  // failures: index of the first win after this attempt
    };
    std::vector<RepairBox> repair_fail_, repair_wins_;
    static bool boxes_overlap(const int a[4], const int b[4]) {
        return a[0] <= b[2] && b[0] <= a[2] && a[1] <= b[3] && b[1] <= a[3];
    }

    // Route `n` further through the nets in its way, then reroute those around it. Leaves the
    // board conflict-free: either with n improved, or exactly as it was (returns false).
    bool repair_net(Ctx& cx, int n, int depth, std::vector<int>& locked) {
        const std::size_t m0 = undo_.size();
        const int routed0 = states_[n].routed;
        if (!reroute(cx, n, 2)) reroute(cx, n, 3);
        if (states_[n].routed <= routed0) {
            undo_to(m0);
            return false;
        }
        // The board was clean: every net in conflict now conflicts with n's new copper.
        std::vector<int> blockers;
        int bx[4];
        if (change_box(m0, bx))
            for (std::size_t o = 0; o < states_.size(); ++o)
                if (static_cast<int>(o) != n && !states_[o].conns.empty() && touches(static_cast<int>(o), bx) &&
                    conflicts_in(static_cast<int>(o), bx) > 0)
                    blockers.push_back(static_cast<int>(o));
        bool ok = static_cast<int>(blockers.size()) <= kRepairMaxBlockers;
        for (int b : blockers)
            if (std::find(locked.begin(), locked.end(), b) != locked.end()) ok = false;
        if (!ok) {
            undo_to(m0);
            return false;
        }
        for (int b : blockers) locked.push_back(b);
        // Move each blocker off n: from its clean part first (keeping most of it), then
        // afresh, without and then with penalised sharing; keep the first clean full
        // restore, else the best clean partial one, else rip it up.
        std::vector<int> target;  // what each blocker had routed
        for (int b : blockers) target.push_back(states_[b].routed);
        for (std::size_t i = 0; i < blockers.size(); ++i) {
            const int b = blockers[i];
            if (!place_net(cx, b, target[i], -1)) {
                change_begin(b);
                states_[b].conns.clear();
                states_[b].junctions.clear();
                states_[b].routed = 0;
            }
        }
        if (!clean_since(m0)) {
            undo_to(m0);
            return false;
        }
        // Blockers that lost connections may in turn push others aside.
        for (std::size_t i = 0; i < blockers.size(); ++i)
            if (states_[blockers[i]].routed < target[i] && depth > 0 && !out_of_time() && extra_left())
                repair_net(cx, blockers[i], depth - 1, locked);
        return true;
    }

    // Keep the clean part of a stamped net: drop its conflicting connections and return the
    // largest group of pads that the remaining connections still join, plus those
    // connections. Returns false when there is nothing worth keeping (no conflicting
    // connection, or no clean one).
    bool clean_seed(int net, std::vector<Conn>& seed_conns, std::vector<uint8_t>& seed_pads, bool need_conflict = true) const {
        if (plans_[net].fanout) return false;  // independent stubs, not a tree
        const NetState& st = states_[net];
        const auto& terms = plans_[net].terms;
        const std::size_t np = terms.size(), nc = st.conns.size();
        std::vector<char> bad(nc, 0);
        std::size_t nbad = 0;
        for (std::size_t i = 0; i < nc; ++i)
            if (conn_conflicts(net, st.conns[i]) > 0) {
                bad[i] = 1;
                ++nbad;
            }
        if ((need_conflict && nbad == 0) || nbad == nc) return false;
        // Union-find over pads [0, np) and connections [np, np + nc): two elements join when
        // they share a grid node (a connection ends exactly on a pad terminal or on the tree).
        std::vector<int> parent(np + nc);
        for (std::size_t i = 0; i < parent.size(); ++i) parent[i] = static_cast<int>(i);
        auto find = [&](int a) {
            while (parent[a] != a) a = parent[a] = parent[parent[a]];
            return a;
        };
        auto unite = [&](int a, int b) {
            a = find(a);
            b = find(b);
            if (a != b) parent[std::max(a, b)] = std::min(a, b);
        };
        std::unordered_map<int, int> owner;
        auto touch = [&](int node, int elem) {
            auto [it, fresh] = owner.emplace(node, elem);
            if (!fresh) unite(it->second, elem);
        };
        for (std::size_t k = 0; k < np; ++k)
            for (int n : terms[k]) touch(n, static_cast<int>(k));
        for (std::size_t i = 0; i < nc; ++i)
            if (!bad[i])
                for (int n : st.conns[i].nodes) touch(n, static_cast<int>(np + i));
        std::vector<int> size(np + nc, 0);
        int root = -1;
        for (std::size_t k = 0; k < np; ++k) {
            if (terms[k].empty()) continue;
            int r = find(static_cast<int>(k));
            if (++size[r] > (root < 0 ? 0 : size[root])) root = r;
        }
        if (root < 0 || size[root] < 2) return false;
        seed_pads.assign(np, 0);
        for (std::size_t k = 0; k < np; ++k)
            if (!terms[k].empty() && find(static_cast<int>(k)) == root) seed_pads[k] = 1;
        seed_conns.clear();
        for (std::size_t i = 0; i < nc; ++i)
            if (!bad[i] && find(static_cast<int>(np + i)) == root) seed_conns.push_back(st.conns[i]);
        return true;
    }

    // Vias and track length of a net's current routing (length in cells).
    std::pair<int, double> via_len(int net) const {
        int vias = 0;
        double len = 0;
        for (const auto& c : states_[net].conns)
            for (std::size_t k = 0; k + 1 < c.nodes.size(); ++k) {
                int a = c.nodes[k], b = c.nodes[k + 1];
                if (node_l(a) != node_l(b)) ++vias;
                else len += len2(node_x(a) - node_x(b), node_y(a) - node_y(b));
            }
        return {vias, len};
    }

    // Clean-up pass: each net with vias is rerouted on the settled board, without sharing and
    // with vias priced higher. The new routing is kept only if it routes as much, introduces
    // no conflict, and has fewer vias (or as many and less track). Nets are taken in order,
    // so the result is deterministic.
    void cleanup(RouteResult& res, const std::vector<int>& order) {
        Ctx& cx = ctx_[0];
        const double saved_via_cost = via_cost_;
        via_cost_ = saved_via_cost * 3;
        int improved = 0, vias_removed = 0;
        for (int n : order) {
            if (out_of_time()) break;
            NetState& st = states_[n];
            auto [v0, l0] = via_len(n);
            if (v0 == 0 || st.conns.empty() || conflicts(n) > 0) continue;
            NetState saved = st;
            stamp_net(n, -1);
            std::vector<int> before = conflict_counts(n);
            route_net(cx, n);
            stamp_net(n, +1);
            auto [v1, l1] = via_len(n);
            bool better = v1 < v0 || (v1 == v0 && l1 < l0 - 1e-9);
            if (st.routed < saved.routed || !better || introduced_conflicts(n, before)) {
                stamp_net(n, -1);
                st = std::move(saved);
                stamp_net(n, +1);
                continue;
            }
            ++improved;
            vias_removed += v0 - v1;
        }
        via_cost_ = saved_via_cost;
        if (improved > 0)
            note(res, "clean-up rerouted " + std::to_string(improved) + " nets, removing " + std::to_string(vias_removed) +
                          " vias");
    }

    // Set a net's state to just the given clean connections (from clean_seed): the pads they
    // join count as routed, the rest are left unrouted.
    void seed_state(int net, const NetState& base, const std::vector<Conn>& seed, const std::vector<uint8_t>& pads) {
        NetState& st = states_[net];
        st = base;
        st.conns = seed;
        st.junctions.clear();
        for (const auto& c : seed) {
            st.junctions.push_back(c.nodes.front());
            st.junctions.push_back(c.nodes.back());
        }
        int in = 0;
        for (auto p : pads) in += p ? 1 : 0;
        st.routed = std::max(0, in - 1);
    }

    // Conflict count of every net while `skip` is ripped up (its entry is left at 0).
    std::vector<int> conflict_counts(int skip) const {
        Timed timed(conflict_calls_, conflict_seconds_, conflict_depth_);
        std::vector<int> c(states_.size(), 0);
        for (std::size_t o = 0; o < states_.size(); ++o)
            if (static_cast<int>(o) != skip && !states_[o].conns.empty()) c[o] = conflicts(static_cast<int>(o));
        return c;
    }

    // Hard mode only checks the rerouted net's own vertices; the reverse direction (others'
    // vertices near its new segments) is checked here. Only conflicts this net introduced
    // count: conflicts other pairs already had are left for their own turn.
    bool introduced_conflicts(int net, const std::vector<int>& before) const {
        if (states_[net].conns.empty()) return false;
        Timed timed(conflict_calls_, conflict_seconds_, conflict_depth_);
        if (conflicts(net) > 0) return true;
        for (std::size_t o = 0; o < states_.size(); ++o)
            if (static_cast<int>(o) != net && !states_[o].conns.empty() && conflicts(static_cast<int>(o)) > before[o])
                return true;
        return false;
    }

    // ------------------------------------------------------------- export
    void export_result(RouteResult& res) {
        res.connections = 0;
        for (std::size_t ni = 0; ni < b_.nets.size(); ++ni) {
            const NetPlan& p = plans_[ni];
            NetRoute& out = res.nets[ni];
            out = NetRoute{};
            if (!p.routable) continue;
            const NetState& st = states_[ni];
            out.connections = p.fanout ? p.fanout_count : static_cast<int>(b_.nets[ni].pads.size()) - 1;
            out.connections_routed = st.routed;
            if (st.routed < out.connections) {
                out.issues = unrouted_reasons(static_cast<int>(ni));
                if (opt_.explain_unrouted) out.explain = explain_net(static_cast<int>(ni));
            }
            res.connections += out.connections;
            std::set<int> keep(st.junctions.begin(), st.junctions.end());
            for (const auto& c : st.conns) {
                std::vector<int> run;
                std::vector<uint8_t> nar;
                auto flush = [&]() {
                    if (run.size() >= 2) emit_wires(run, nar, p.w, w_def_, keep, out.wires);
                    run.clear();
                    nar.clear();
                };
                for (std::size_t k = 0; k < c.nodes.size(); ++k) {
                    int n = c.nodes[k];
                    if (!run.empty() && node_l(run.back()) != node_l(n)) {
                        flush();
                        out.vias.push_back({p.via, center(node_x(n), node_y(n))});
                    }
                    run.push_back(n);
                    nar.push_back(c.narrow[k]);
                }
                flush();
            }
        }
    }

    // Why a net is incomplete: one (pad index, reason) per pad the routing doesn't join.
    std::vector<std::pair<std::size_t, std::string>> pad_reasons(int net) const {
        const NetPlan& p = plans_[net];
        const NetState& st = states_[net];
        const Net& bn = b_.nets[net];
        const std::size_t np = p.terms.size();
        // Pads joined: for a tree, the largest group its connections join; for fan-out, the
        // pads a stub starts from.
        std::vector<uint8_t> joined = joined_pads(net);
        const bool timed_out = has_deadline_ && std::chrono::steady_clock::now() > deadline_;
        std::vector<std::pair<std::size_t, std::string>> out;
        for (std::size_t k = 0; k < np; ++k) {
            if (joined[k]) continue;
            const Pad& pad = b_.pads[bn.pads[k]];
            std::string why;
            if (p.terms[k].empty())
                why = (!b_.boundaries.empty() && !b_.inside_outline(pad.pos)) ? "outside the board outline"
                                                                               : "no legal grid terminal (try a finer --grid-um)";
            else if (k < st.unreachable.size() && st.unreachable[k])
                why = p.fanout ? "no legal via site in the pour within --plane-fanout-um"
                               : "boxed in: no path even ignoring other nets' routing";
            else if (st.fate == 2)
                why = "net removed in the endgame: every reroute clashed with other nets";
            else if (st.fate == 1)
                why = "connection dropped in the endgame: it conflicted with other nets";
            else if (timed_out)
                why = "time limit reached";
            else
                why = "no room left by other nets' routing";
            out.push_back({k, why});
        }
        return out;
    }

    std::vector<uint8_t> joined_pads(int net) const {
        const NetPlan& p = plans_[net];
        const NetState& st = states_[net];
        const std::size_t np = p.terms.size();
        std::vector<uint8_t> joined(np, 0);
        if (p.fanout) {
            for (std::size_t k = 0; k < np; ++k) {
                if (!p.fanout_pad[k]) {
                    joined[k] = 1;
                    continue;
                }
                for (const auto& c : st.conns)
                    if (std::find(p.terms[k].begin(), p.terms[k].end(), c.nodes.front()) != p.terms[k].end()) joined[k] = 1;
            }
        } else {
            std::vector<Conn> seed;
            if (!clean_seed(net, seed, joined, /*need_conflict=*/false)) {
                // No tree: the pad routing starts from (the first with terminals) is its root.
                joined.assign(np, 0);
                for (std::size_t k = 0; k < np; ++k)
                    if (!p.terms[k].empty()) {
                        joined[k] = 1;
                        break;
                    }
            }
        }
        return joined;
    }

    // Why a net is incomplete, pad by pad, grouped into one line per reason.
    std::vector<std::string> unrouted_reasons(int net) const {
        const Net& bn = b_.nets[net];
        std::vector<std::pair<std::string, std::string>> by_reason;  // reason, pads
        for (const auto& [k, why] : pad_reasons(net)) {
            const Pad& pad = b_.pads[bn.pads[k]];
            std::string name = pad.ref + "-" + pad.pin;
            auto it = std::find_if(by_reason.begin(), by_reason.end(), [&](const auto& e) { return e.first == why; });
            if (it == by_reason.end()) by_reason.push_back({why, name});
            else it->second += " " + name;
        }
        std::vector<std::string> out;
        for (const auto& [why, pads] : by_reason) out.push_back(why + ": " + pads);
        return out;
    }

    // Failure diagnostics for one incomplete net (RouterOptions::explain_unrouted). Each
    // unjoined pad's connection is searched again with sharing allowed but heavily
    // penalised, so the path found crosses as little other copper as the board allows;
    // the nets whose copper it still crosses are its blockers. Every net (this one
    // included) stays stamped as it was, and no NetState changes.
    std::vector<UnroutedExplain> explain_net(int net) {
        std::vector<UnroutedExplain> out;
        const NetPlan& p = plans_[net];
        const Net& bn = b_.nets[net];
        const auto reasons = pad_reasons(net);
        if (reasons.empty()) return out;
        Ctx& cx = ctx_[0];
        const bool saved_hard = hard_;
        const float saved_pres = pres_;
        const bool saved_clipped = cx.clipped;
        hard_ = false;
        pres_ = kPenalisedPres;
        penalised_ = true;
        want_clean_ = true;
        cx.clipped = false;
        stamp_net(net, -1);
        // Tree: the clean connections and the pads they join (as the endgame's seed).
        std::vector<uint8_t> joined = joined_pads(net);
        std::vector<Conn> seed;
        std::vector<uint8_t> seed_pads;
        if (!p.fanout && clean_seed(net, seed, seed_pads, /*need_conflict=*/false)) joined = seed_pads;
        ++cx.term_gen;
        ++cx.target_gen;
        ++cx.own_via_gen;
        if (cx.term_gen == 0 || cx.target_gen == 0 || cx.own_via_gen == 0) {
            std::fill(cx.term.begin(), cx.term.end(), 0);
            std::fill(cx.target.begin(), cx.target.end(), 0);
            std::fill(cx.own_via.begin(), cx.own_via.end(), 0);
            cx.term_gen = cx.target_gen = cx.own_via_gen = 1;
        }
        for (const auto& t : p.terms)
            for (int n : t) cx.term[n] = cx.term_gen;
        if (++cx.neck_gen == 0) {
            std::fill(cx.neck.begin(), cx.neck.end(), 0);
            cx.neck_gen = 1;
        }
        if (p.has_neck) mark_neck_zone(cx, net);
        std::vector<int> tree;
        auto add = [&](int n) {
            if (cx.target[n] == cx.target_gen) return;
            cx.target[n] = cx.target_gen;
            tree.push_back(n);
        };
        for (std::size_t k = 0; k < p.terms.size(); ++k)
            if (joined[k])
                for (int n : p.terms[k]) add(n);
        for (const auto& c : seed) {
            mark_own_vias(cx, net, c.nodes);
            for (int n : c.nodes) add(n);
        }
        for (const auto& [k, why] : reasons) {
            const Pad& pad = b_.pads[bn.pads[k]];
            UnroutedExplain e;
            e.pad = pad.ref + "-" + pad.pin;
            e.stage = why;
            e.where = pad.pos;
            if (p.terms[k].empty()) {
                e.kind = "no terminal";
                out.push_back(std::move(e));
                continue;
            }
            if (out_of_time()) {  // past the time limit or cancelled: don't hold up the output
                e.kind = "not checked (time limit)";
                out.push_back(std::move(e));
                continue;
            }
            std::vector<int> path;
            const bool found = p.fanout ? false : (!tree.empty() && route_connection(cx, net, p.terms[k], tree, path));
            if (!found) {
                e.kind = p.fanout ? "plane fan-out" : "static";
                out.push_back(std::move(e));
                continue;
            }
            e.kind = "blocked by other nets";
            std::vector<uint8_t> narrow(path.size(), 0);
            if (p.has_neck)
                for (std::size_t i = 0; i < path.size(); ++i) narrow[i] = in_neck(cx, path[i]) ? 1 : 0;
            explain_path(net, path, narrow, e);
            explain_reverse(net, path, narrow, e);
            out.push_back(std::move(e));
        }
        stamp_net(net, +1);
        hard_ = saved_hard;
        pres_ = saved_pres;
        penalised_ = false;
        want_clean_ = false;
        cx.clipped = saved_clipped;
        return out;
    }

    // Conflicts of a candidate path of `net` (unstamped) against the other nets' copper, and
    // which nets cause them: a net blocks a vertex if removing its stamp lowers the count of
    // any cell in that vertex's conflict disk.
    void explain_path(int net, const std::vector<int>& path, const std::vector<uint8_t>& narrow, UnroutedExplain& e) {
        const NetPlan& p = plans_[net];
        std::vector<int> bad;  // path indices of conflicting vertices
        // Occupancy as the search saw it: the narrow disk inside a neck-down zone.
        auto occ_at = [&](std::size_t k) {
            const int n = path[k];
            const int l = node_l(n), x = node_x(n), y = node_y(n);
            int occ = occupancy_exact(l, x, y, narrow[k] ? p.neck_disk : p.track_disk);
            if (k + 1 < path.size() && node_l(path[k + 1]) != l)
                for (int ll = 0; ll < nl_; ++ll) occ = std::max(occ, occupancy_exact(ll, x, y, p.via_disk));
            return occ;
        };
        for (std::size_t k = 0; k < path.size(); ++k) {
            const int n = path[k];
            if (k > 0) {
                const int a = path[k - 1];
                if (node_l(a) != node_l(n)) ++e.path_vias;
                else e.path_mm += len2(node_x(n) - node_x(a), node_y(n) - node_y(a)) * g_ / 1000.0;
            }
            e.max_history = std::max(e.max_history, static_cast<double>(hist_[n]));
            if (occ_at(k) > 0) bad.push_back(static_cast<int>(k));
        }
        e.conflict_cells = static_cast<int>(bad.size());
        if (bad.empty()) return;
        // Every cell a vertex's conflict disk covers (every layer for a via), not just the
        // most occupied: two nets touching different cells of one disk both block it, though
        // removing either leaves the maximum where it was.
        auto sample = [&](std::size_t k) {
            std::vector<uint16_t> v;
            const int n = path[k];
            const int l = node_l(n), x = node_x(n), y = node_y(n);
            auto add = [&](int ll, const std::vector<Offset>& disk) {
                for (const auto& o : disk) {
                    const int xx = x + o.dx, yy = y + o.dy;
                    v.push_back(xx < 0 || yy < 0 || xx >= nx_ || yy >= ny_ ? 0 : count_[idx(ll, xx, yy)]);
                }
            };
            add(l, narrow[k] ? p.neck_disk : p.track_disk);
            if (k + 1 < path.size() && node_l(path[k + 1]) != l)
                for (int ll = 0; ll < nl_; ++ll) add(ll, p.via_disk);
            return v;
        };
        std::vector<std::vector<uint16_t>> before;
        for (int k : bad) before.push_back(sample(static_cast<std::size_t>(k)));
        e.where = center(node_x(path[bad.front()]), node_y(path[bad.front()]));
        // Candidate blockers: nets with copper near a conflicting vertex.
        int bx0 = nx_, by0 = ny_, bx1 = -1, by1 = -1;
        for (int k : bad) {
            bx0 = std::min(bx0, node_x(path[k]));
            bx1 = std::max(bx1, node_x(path[k]));
            by0 = std::min(by0, node_y(path[k]));
            by1 = std::max(by1, node_y(path[k]));
        }
        // The diagnosed vertex's own conflict disk (track, neck-down or via) reaches this many
        // cells beyond it, so a net whose stamp only touches the disk's rim still blocks it.
        const int own = std::max({disk_reach(p.track_disk), disk_reach(p.via_disk), disk_reach(p.neck_disk)});
        std::map<int, int> cells;  // net -> vertices it covers
        for (std::size_t other = 0; other < plans_.size(); ++other) {
            if (static_cast<int>(other) == net || states_[other].conns.empty()) continue;
            const NetPlan& q = plans_[other];
            const int reach =
                static_cast<int>(std::ceil((std::max(q.stamp_r, q.via_stamp_r) + 2 * m_) / g_)) + own + kExplainReach;
            bool nearby = false;
            for (const auto& c : states_[other].conns) {
                for (int n : c.nodes) {
                    const int x = node_x(n), y = node_y(n);
                    if (x >= bx0 - reach && x <= bx1 + reach && y >= by0 - reach && y <= by1 + reach) {
                        nearby = true;
                        break;
                    }
                }
                if (nearby) break;
            }
            if (!nearby) continue;
            // The net covers the vertices where removing it lowers the count of any cell of the
            // disk (a vertex under two nets counts for both).
            stamp_net(static_cast<int>(other), -1);
            int covered = 0;
            for (std::size_t i = 0; i < bad.size(); ++i) {
                const std::vector<uint16_t> without = sample(static_cast<std::size_t>(bad[i]));
                for (std::size_t c = 0; c < without.size(); ++c)
                    if (without[c] < before[i][c]) {
                        ++covered;
                        break;
                    }
            }
            stamp_net(static_cast<int>(other), +1);
            if (covered > 0) cells[static_cast<int>(other)] = covered;
        }
        for (const auto& [n, c] : cells) e.blockers.push_back({b_.nets[n].name, c, 0});
        std::stable_sort(e.blockers.begin(), e.blockers.end(), [](const auto& a, const auto& b) { return a.cells > b.cells; });
    }

    // The reverse direction: other nets' vertices the path would put in conflict. Where the
    // path crosses a net this mirrors explain_path; where a net's conflict disk reaches
    // further than this net's (a wider or higher-clearance class) it is the only sign, and
    // introduced_conflicts rejects such a path even when its own vertices are clean. `net`
    // must be unstamped; the path alone is stamped, so only what it adds is counted. Merges
    // into e.blockers, so a net seen only this way is named too.
    void explain_reverse(int net, const std::vector<int>& path, const std::vector<uint8_t>& narrow, UnroutedExplain& e) {
        if (path.empty()) return;
        // The path's stamp changes counts only this far from its cells, and another net's
        // vertex can change only if its own disk reaches a changed cell: count each net's
        // conflicts inside that box, not over the whole board (one count per unrouted pad).
        const NetPlan& p = plans_[net];
        const int own = static_cast<int>(std::ceil(std::max(p.stamp_r, p.via_stamp_r) / g_)) + 1;
        int px0 = nx_, py0 = ny_, px1 = -1, py1 = -1;
        for (int n : path) {
            px0 = std::min(px0, node_x(n));
            px1 = std::max(px1, node_x(n));
            py0 = std::min(py0, node_y(n));
            py1 = std::max(py1, node_y(n));
        }
        std::vector<std::array<int, 4>> box(states_.size());
        std::vector<int> before(states_.size(), 0);
        for (std::size_t o = 0; o < states_.size(); ++o) {
            if (static_cast<int>(o) == net || states_[o].conns.empty()) continue;
            const NetPlan& q = plans_[o];
            const int r = own + std::max({disk_reach(q.track_disk), disk_reach(q.via_disk), disk_reach(q.neck_disk)});
            box[o] = {px0 - r, py0 - r, px1 + r, py1 + r};
            before[o] = conflicts_in(static_cast<int>(o), box[o].data());
        }
        std::vector<Conn> kept;
        kept.swap(states_[net].conns);
        states_[net].conns.push_back({path, narrow});
        stamp_net(net, +1);
        std::vector<std::pair<int, int>> hit;  // net, vertices newly in conflict
        for (std::size_t o = 0; o < states_.size(); ++o) {
            if (static_cast<int>(o) == net || states_[o].conns.empty()) continue;
            const int now = conflicts_in(static_cast<int>(o), box[o].data());
            if (now > before[o]) hit.emplace_back(static_cast<int>(o), now - before[o]);
        }
        stamp_net(net, -1);
        states_[net].conns.swap(kept);
        for (const auto& [o, k] : hit) {
            e.reverse_cells += k;
            auto it = std::find_if(e.blockers.begin(), e.blockers.end(), [&](const auto& b) { return b.net == b_.nets[o].name; });
            if (it != e.blockers.end()) it->reverse_cells = k;
            else e.blockers.push_back({b_.nets[o].name, 0, k});
        }
        std::stable_sort(e.blockers.begin(), e.blockers.end(), [](const auto& a, const auto& b) {
            return a.cells != b.cells ? a.cells > b.cells : a.reverse_cells > b.reverse_cells;
        });
    }

    // Split a same-layer run into wires of constant width: a segment is narrow when either
    // end lies in a neck-down zone.
    void emit_wires(const std::vector<int>& run, const std::vector<uint8_t>& nar, double wide, double narrow_w,
                    const std::set<int>& keep, std::vector<RoutedWire>& out) const {
        std::size_t start = 0;
        auto seg_narrow = [&](std::size_t k) { return nar[k] || nar[k + 1]; };
        for (std::size_t k = 1; k + 1 < run.size() + 1; ++k) {
            bool end = k + 1 == run.size() || seg_narrow(k) != seg_narrow(k - 1);
            if (!end) continue;
            std::vector<int> part(run.begin() + static_cast<std::ptrdiff_t>(start), run.begin() + static_cast<std::ptrdiff_t>(k) + 1);
            out.push_back(make_wire(part, seg_narrow(k - 1) ? narrow_w : wide, keep));
            start = k;
        }
    }

    RoutedWire make_wire(const std::vector<int>& run, double width, const std::set<int>& keep) const {
        RoutedWire w;
        w.layer = node_l(run.front());
        w.width = width;
        // keep endpoints, junctions and direction changes
        for (std::size_t k = 0; k < run.size(); ++k) {
            bool vertex = k == 0 || k + 1 == run.size() || keep.count(run[k]);
            if (!vertex) {
                int dx1 = node_x(run[k]) - node_x(run[k - 1]), dy1 = node_y(run[k]) - node_y(run[k - 1]);
                int dx2 = node_x(run[k + 1]) - node_x(run[k]), dy2 = node_y(run[k + 1]) - node_y(run[k]);
                vertex = dx1 != dx2 || dy1 != dy2;
            }
            if (vertex) w.pts.push_back(center(node_x(run[k]), node_y(run[k])));
        }
        return w;
    }
};

}  // namespace

RouteResult route_board(const Board& board, const RouterOptions& opt) {
    GridRouter r(board, detail::with_margin(opt));
    return r.run();
}

}  // namespace kr
