#include "kr/router.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <numeric>
#include <queue>
#include <set>
#include <sstream>

#include "obstacles.hpp"

namespace kr {

using detail::SpatialIndex;
using detail::StaticItem;

namespace {

constexpr int32_t kFree = -1;
constexpr int32_t kBlocked = -2;
constexpr double kSqrt2 = 1.41421356237309504880;
constexpr int kDx[8] = {1, 1, 0, -1, -1, -1, 0, 1};
constexpr int kDy[8] = {0, 1, 1, 1, 0, -1, -1, -1};
constexpr uint8_t kDirVia = 8;
constexpr uint8_t kDirNone = 9;

struct Offset {
    int dx, dy;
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
            if (std::hypot(dx * g, dy * g) <= r + 1e-9) out.push_back({dx, dy});
    return out;
}

struct NetPlan {
    bool routable = false;
    double w = 0, c = 0;
    double stamp_r = 0;       // occupancy stamp radius for this net's tracks
    double via_stamp_r = 0;   // occupancy stamp radius for this net's vias
    bool exact_edges = false; // default-class net: static clearance checked exactly per edge
    std::vector<Offset> track_disk;
    std::vector<Offset> via_disk;
    int via = -1;             // via padstack index, -1 = no vias
    double via_spacing = 0;   // min centre distance between this net's own vias
    std::vector<std::vector<int>> terms;  // per net pad: terminal node indices
    double hpwl = 0;
};

// A routed connection: grid node path from a new pad to the existing tree.
struct Conn {
    std::vector<int> nodes;
};

struct NetState {
    std::vector<Conn> conns;
    int connections = 0;
    int routed = 0;
    bool dropped = false;
    std::vector<int> junctions;  // nodes that must stay as wire vertices
    // Per pad: a sharing-allowed search already failed, so the pad is boxed in by
    // static obstacles; don't burn a full-grid search on it again every pass.
    std::vector<uint8_t> unreachable;
};

class GridRouter {
public:
    GridRouter(const Board& b, const RouterOptions& o) : b_(b), opt_(o) {}

    RouteResult run() {
        auto t0 = std::chrono::steady_clock::now();
        RouteResult res;
        res.nets.resize(b_.nets.size());
        plan_nets();
        choose_grid(res);
        if (nl_ == 0 || nx_ == 0) return res;
        build_static();
        build_terminals(res);
        allocate();
        negotiate(res);
        export_result(res);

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
            res.nets_dropped_by_verifier++;
        }
        res.nets_complete = 0;
        res.connections_routed = 0;
        for (const auto& n : res.nets) {
            res.connections_routed += n.connections_routed;
            if (n.connections > 0 && n.complete()) res.nets_complete++;
        }
        res.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        return res;
    }

private:
    const Board& b_;
    RouterOptions opt_;

    // grid
    int nl_ = 0, nx_ = 0, ny_ = 0;
    double g_ = 0, m_ = 0;
    Vec2 origin_;
    double w_def_ = 0, c_def_ = 0;

    std::vector<StaticItem> items_;
    double max_item_clearance_ = 0;
    SpatialIndex index_;
    std::vector<NetPlan> plans_;
    std::vector<NetState> states_;

    std::vector<int32_t> static_;    // per node: kFree, kBlocked or owning net
    std::vector<uint8_t> near_;      // per node: within a grid margin of some static obstacle
    std::vector<int32_t> edge_slot_; // per node: index into edge_val_, -1 = not computed
    std::vector<std::array<int32_t, 8>> edge_val_;  // per direction: kFree / net / kBlocked / kUnknown
    std::vector<uint8_t> no_via_;    // per (x,y)
    std::vector<uint16_t> count_;    // per node: number of nets whose stamp covers it (exact radius)
    std::vector<uint16_t> count_m_;  // same with a grid margin: safe one-sided test for hard mode
    std::vector<uint32_t> stamp_gen_;
    std::vector<uint32_t> stamp_gen_m_;
    uint32_t stamp_counter_ = 0;
    std::vector<float> hist_;

    // search scratch
    std::vector<float> gcost_;
    std::vector<int32_t> parent_;
    std::vector<uint8_t> dir_;
    std::vector<uint32_t> seen_;
    uint32_t search_gen_ = 0;
    std::vector<uint32_t> target_;   // membership of the current net's tree
    uint32_t target_gen_ = 0;
    std::vector<uint32_t> goal_;     // terminals of the pad currently being connected
    uint32_t goal_gen_ = 0;
    std::vector<uint32_t> term_;
    uint32_t term_gen_ = 0;
    std::vector<uint32_t> own_via_;   // per (x,y): too close to one of the current net's vias
    uint32_t own_via_gen_ = 0;
    std::vector<uint32_t> via_seen_;
    std::vector<uint16_t> via_occ_;  // 0xFFFF = illegal
    double via_cost_ = 10;
    float pres_ = 0;
    long long expansions_ = 0, searches_ = 0;
    bool hard_ = false;
    std::chrono::steady_clock::time_point deadline_;
    bool has_deadline_ = false;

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
            p.w = n.width > 0 ? n.width : b_.default_width;
            p.c = detail::net_clearance(b_, static_cast<int>(i), opt_);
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
            g = (w_def_ + c_def_) / 4.0;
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
        via_cost_ = opt_.via_cost > 0 ? opt_.via_cost : std::max(4.0, 2.0 * (max_dv + c_def_) / g_);
        for (auto& p : plans_) {
            if (!p.routable) continue;
            // Track stamps use the exact radius: the closest approach of two segments is
            // always from an endpoint of one to the other, and conflicts are checked both ways.
            p.stamp_r = p.w / 2 + p.c + w_def_ / 2;
            double e = (p.w - w_def_) / 2 + (p.c - c_def_);
            p.exact_edges = e <= 1e-9;
            p.track_disk = e > 1e-9 ? disk_offsets(e + 2 * m_, g_) : disk_offsets(0, g_);
            if (p.via >= 0) {
                double dv = b_.vias[p.via].diameter, dr = b_.vias[p.via].drill;
                // How far this via's copper/hole must stay from foreign copper centre-lines.
                double reach = std::max(dv / 2 + p.c, dr > 0 ? dr / 2 + opt_.hole_clearance_um : 0.0);
                p.via_stamp_r = reach + w_def_ / 2;
                double rho = reach - c_def_ - w_def_ / 2;
                p.via_disk = rho > 1e-9 ? disk_offsets(rho + 2 * m_, g_) : disk_offsets(0, g_);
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
        Box bb = s.bbox().inflated(r + m_);
        int x0 = std::max(0, to_cx(bb.x0) - 1), x1 = std::min(nx_ - 1, to_cx(bb.x1) + 1);
        int y0 = std::max(0, to_cy(bb.y0) - 1), y1 = std::min(ny_ - 1, to_cy(bb.y1) + 1);
        for (int y = y0; y <= y1; ++y)
            for (int x = x0; x <= x1; ++x) {
                double d = dist_point_shape(center(x, y), s);
                if (d >= r + m_) continue;
                for (int l = (layer < 0 ? 0 : layer); l < (layer < 0 ? nl_ : layer + 1); ++l) {
                    std::size_t i = idx(l, x, y);
                    near_[i] = 1;
                    if (d < r) mark(i, net);
                }
            }
    }

    static constexpr int32_t kUnknown = std::numeric_limits<int32_t>::min();

    // Exact static clearance of the grid edge n -> n+dir for default-class nets:
    // kFree, the single net whose copper it may touch, or kBlocked.
    int32_t edge_blocker(int n, int d) {
        int32_t& slot = edge_slot_[n];
        if (slot < 0) {
            slot = static_cast<int32_t>(edge_val_.size());
            std::array<int32_t, 8> init;
            init.fill(kUnknown);
            edge_val_.push_back(init);
        }
        int32_t& v = edge_val_[slot][d];
        if (v != kUnknown) return v;
        int l = node_l(n), x = node_x(n), y = node_y(n);
        Vec2 a = center(x, y), b = center(x + kDx[d], y + kDy[d]);
        double reach = std::max(opt_.edge_clearance_um, max_item_clearance_) + w_def_ / 2;
        Box q;
        q.add(a);
        q.add(b);
        int32_t res = kFree;
        index_.query(q.inflated(reach), [&](int i) {
            if (res == kBlocked) return;
            const StaticItem& it = items_[i];
            if (it.layer >= 0 && it.layer != l) return;
            if (it.kind == StaticItem::Kind::ViaKeepout) return;
            double need = it.kind == StaticItem::Kind::Edge      ? opt_.edge_clearance_um + w_def_ / 2
                          : it.kind == StaticItem::Kind::Keepout ? c_def_ + w_def_ / 2
                                                                 : std::max(it.clearance, c_def_) + w_def_ / 2;
            if (dist_segment_shape(a, b, it.shape) >= need - 1e-6) return;
            int owner = ((it.kind == StaticItem::Kind::Pad || it.kind == StaticItem::Kind::FixedCopper) && it.net >= 0)
                            ? it.net
                            : -1;
            if (owner < 0 || (res != kFree && res != owner))
                res = kBlocked;
            else
                res = owner;
        });
        v = res;
        return res;
    }

    void build_static() {
        std::size_t layer_cells = static_cast<std::size_t>(nx_) * ny_;
        static_.assign(layer_cells * nl_, kFree);
        near_.assign(layer_cells * nl_, 0);
        edge_slot_.assign(layer_cells * nl_, -1);
        edge_val_.clear();
        no_via_.assign(layer_cells, 0);
        items_ = detail::build_static_items(b_, opt_);
        max_item_clearance_ = c_def_;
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
                    stamp_no_via(it.shape, max_dv / 2 + c_def_ + m_);
                    break;
                case StaticItem::Kind::Keepout:
                    r = c_def_ + w_def_ / 2;
                    stamp_static_shape(it.shape, it.layer, r, -1);
                    stamp_no_via(it.shape, max_dv / 2 + c_def_ + m_);
                    break;
                case StaticItem::Kind::Pad:
                case StaticItem::Kind::FixedCopper:
                    r = std::max(it.clearance, c_def_) + w_def_ / 2;
                    stamp_static_shape(it.shape, it.layer, r, it.net);
                    // Never drill a via through a multi-layer pad or existing via.
                    if (it.multilayer) stamp_no_via(it.shape, max_dv / 2 + m_);
                    break;
            }
        }
    }

    void stamp_no_via(const Shape& s, double r) {
        Box bb = s.bbox().inflated(r);
        int x0 = std::max(0, to_cx(bb.x0) - 1), x1 = std::min(nx_ - 1, to_cx(bb.x1) + 1);
        int y0 = std::max(0, to_cy(bb.y0) - 1), y1 = std::min(ny_ - 1, to_cy(bb.y1) + 1);
        for (int y = y0; y <= y1; ++y)
            for (int x = x0; x <= x1; ++x)
                if (dist_point_shape(center(x, y), s) < r) no_via_[static_cast<std::size_t>(y) * nx_ + x] = 1;
    }

    // Exact clearance of a point (or segment if a != b) of net `net` on `layer`.
    bool exact_ok(int net, int layer, Vec2 a, Vec2 b) const {
        const NetPlan& p = plans_[net];
        double reach = std::max({p.c, opt_.edge_clearance_um, c_def_}) + p.w / 2 + 2 * g_;
        bool ok = true;
        Box qq;
        qq.add(a);
        qq.add(b);
        qq = qq.inflated(reach);
        index_.query(qq, [&](int i) {
            if (!ok) return;
            const StaticItem& it = items_[i];
            if (it.layer >= 0 && it.layer != layer) return;
            if (it.kind == StaticItem::Kind::ViaKeepout) return;
            if ((it.kind == StaticItem::Kind::Pad || it.kind == StaticItem::Kind::FixedCopper) && it.net == net) return;
            double need = it.kind == StaticItem::Kind::Edge ? opt_.edge_clearance_um + p.w / 2
                          : it.kind == StaticItem::Kind::Keepout ? p.c + p.w / 2
                                                                 : std::max(p.c, it.clearance) + p.w / 2;
            if (dist_segment_shape(a, b, it.shape) < need - 1e-6) ok = false;
        });
        if (!ok) return false;
        if (!b_.boundaries.empty() && (!b_.inside_outline(a) || !b_.inside_outline(b))) return false;
        return true;
    }

    void build_terminals(RouteResult& res) {
        for (std::size_t ni = 0; ni < b_.nets.size(); ++ni) {
            NetPlan& p = plans_[ni];
            if (!p.routable) continue;
            const Net& net = b_.nets[ni];
            p.terms.assign(net.pads.size(), {});
            for (std::size_t k = 0; k < net.pads.size(); ++k) {
                const Pad& pad = b_.pads[net.pads[k]];
                std::vector<int>& out = p.terms[k];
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
                            if (!exact_ok(static_cast<int>(ni), l, c, c)) continue;
                            out.push_back(static_cast<int>(idx(l, x, y)));
                        }
                }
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
        gcost_.assign(n, 0.0f);
        parent_.assign(n, -1);
        dir_.assign(n, kDirNone);
        seen_.assign(n, 0);
        target_.assign(n, 0);
        goal_.assign(n, 0);
        term_.assign(n, 0);
        std::size_t layer_cells = static_cast<std::size_t>(nx_) * ny_;
        via_seen_.assign(layer_cells, 0);
        own_via_.assign(layer_cells, 0);
        via_occ_.assign(layer_cells, 0);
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

    bool is_term(int n) const { return term_[n] == term_gen_; }

    bool track_ok(int net, int n) const {
        if (is_term(n)) return true;
        return static_ok(net, node_l(n), node_x(n), node_y(n), plans_[net].track_disk);
    }

    // Returns occupancy (>=0) if a via of `net` may be placed at (x,y), else -1.
    int via_check(int net, int x, int y) {
        std::size_t c = static_cast<std::size_t>(y) * nx_ + x;
        if (via_seen_[c] == search_gen_) return via_occ_[c] == 0xFFFF ? -1 : via_occ_[c];
        via_seen_[c] = search_gen_;
        const NetPlan& p = plans_[net];
        int occ = 0;
        bool ok = !no_via_[c];
        for (int l = 0; ok && l < nl_; ++l) {
            if (!static_ok(net, l, x, y, p.via_disk)) ok = false;
            else occ = std::max(occ, occupancy(l, x, y, p.via_disk));
        }
        via_occ_[c] = ok ? static_cast<uint16_t>(std::min(occ, 0xFFFE)) : 0xFFFF;
        return ok ? occ : -1;
    }

    float node_cost(int n, int occ) const {
        return (1.0f + hist_[n]) * (1.0f + pres_ * static_cast<float>(occ));
    }

    // ----------------------------------------------------------------- A*
    struct QItem {
        float f;
        int node;
        bool operator<(const QItem& o) const { return f > o.f; }
    };

    bool search(int net, const std::vector<int>& sources, const Box& tbox, int rx0, int ry0, int rx1, int ry1,
                std::vector<int>& path) {
        ++search_gen_;
        if (search_gen_ == 0) {
            std::fill(seen_.begin(), seen_.end(), 0);
            std::fill(via_seen_.begin(), via_seen_.end(), 0);
            search_gen_ = 1;
        }
        const NetPlan& p = plans_[net];
        ++searches_;
        std::priority_queue<QItem> open;
        auto h = [&](int x, int y) {
            double dx = std::max({0.0, tbox.x0 - x, x - tbox.x1});
            double dy = std::max({0.0, tbox.y0 - y, y - tbox.y1});
            double mn = std::min(dx, dy), mx = std::max(dx, dy);
            return static_cast<float>((mx - mn + mn * kSqrt2) * opt_.astar_weight);
        };
        for (int s : sources) {
            int x = node_x(s), y = node_y(s);
            if (x < rx0 || x > rx1 || y < ry0 || y > ry1) continue;
            // Start cells are subject to the same sharing rules as any other cell.
            int occ = occupancy(node_l(s), x, y, p.track_disk);
            if (hard_ && occ > 0) continue;
            seen_[s] = search_gen_;
            gcost_[s] = node_cost(s, occ) - 1.0f;
            parent_[s] = -1;
            dir_[s] = kDirNone;
            open.push({h(x, y), s});
        }
        const int layer_stride = nx_ * ny_;
        while (!open.empty()) {
            QItem top = open.top();
            open.pop();
            int n = top.node;
            int x = node_x(n), y = node_y(n), l = node_l(n);
            float gn = gcost_[n];
            if (top.f > gn + h(x, y) + 1e-4f) continue;  // stale entry
            ++expansions_;
            if (goal_[n] == goal_gen_) {
                path.clear();
                for (int c = n; c >= 0; c = parent_[c]) path.push_back(c);
                std::reverse(path.begin(), path.end());
                return true;
            }
            uint8_t pd = dir_[n];
            for (int d = 0; d < 8; ++d) {
                int xx = x + kDx[d], yy = y + kDy[d];
                if (xx < rx0 || xx > rx1 || yy < ry0 || yy > ry1) continue;
                int nb = n + kDy[d] * nx_ + kDx[d];
                if (!track_ok(net, nb)) continue;
                if (is_term(n) || is_term(nb)) {
                    if (!exact_ok(net, l, center(x, y), center(xx, yy))) continue;
                } else if (p.exact_edges && (near_[n] || near_[nb])) {
                    int32_t bl = edge_blocker(n, d);
                    if (bl != kFree && bl != net) continue;
                }
                int occ = occupancy(l, xx, yy, p.track_disk);
                if (hard_ && occ > 0) continue;
                float step = (d & 1) ? static_cast<float>(kSqrt2) : 1.0f;
                float cost = step * node_cost(nb, occ);
                if (pd < 8 && pd != d) {
                    int diff = std::abs(pd - d);
                    diff = std::min(diff, 8 - diff);
                    float bc = static_cast<float>(opt_.bend_cost);
                    cost += diff == 1 ? bc : diff == 2 ? 2 * bc : 8 * bc;
                }
                float ng = gn + cost;
                if (seen_[nb] != search_gen_ || ng < gcost_[nb]) {
                    seen_[nb] = search_gen_;
                    gcost_[nb] = ng;
                    parent_[nb] = n;
                    dir_[nb] = static_cast<uint8_t>(d);
                    open.push({ng + h(xx, yy), nb});
                }
            }
            if (p.via >= 0 && nl_ > 1 && pd != kDirVia && own_via_[static_cast<std::size_t>(y) * nx_ + x] != own_via_gen_ &&
                !recent_via_near(n, x, y, p.via_spacing)) {
                int occ = via_check(net, x, y);
                if (occ >= 0 && !(hard_ && occ > 0)) {
                    for (int l2 = 0; l2 < nl_; ++l2) {
                        if (l2 == l) continue;
                        int nb = n + (l2 - l) * layer_stride;
                        if (!track_ok(net, nb)) continue;
                        int tocc = occupancy(l2, x, y, p.track_disk);
                        if (hard_ && tocc > 0) continue;
                        float ng = gn + static_cast<float>(via_cost_) * node_cost(nb, std::max(occ, tocc));
                        if (seen_[nb] != search_gen_ || ng < gcost_[nb]) {
                            seen_[nb] = search_gen_;
                            gcost_[nb] = ng;
                            parent_[nb] = n;
                            dir_[nb] = kDirVia;
                            open.push({ng + h(x, y), nb});
                        }
                    }
                }
            }
        }
        return false;
    }

    // True if the partial path ending at `n` already has a via closer than `spacing` to (x,y).
    bool recent_via_near(int n, int x, int y, double spacing) const {
        int steps = static_cast<int>(std::ceil(spacing / g_)) + 2;
        for (int c = n; c >= 0 && steps-- > 0; c = parent_[c])
            if (dir_[c] == kDirVia && std::hypot(node_x(c) - x, node_y(c) - y) * g_ < spacing) return true;
        return false;
    }

    void mark_own_vias(int net, const std::vector<int>& path) {
        const NetPlan& p = plans_[net];
        auto disk = disk_offsets(p.via_spacing, g_);
        for (std::size_t k = 0; k + 1 < path.size(); ++k) {
            if (node_l(path[k]) == node_l(path[k + 1])) continue;
            int x = node_x(path[k]), y = node_y(path[k]);
            for (const auto& o : disk) {
                int xx = x + o.dx, yy = y + o.dy;
                if (xx < 0 || yy < 0 || xx >= nx_ || yy >= ny_) continue;
                if (std::hypot(o.dx, o.dy) * g_ >= p.via_spacing - 1e-9) continue;
                own_via_[static_cast<std::size_t>(yy) * nx_ + xx] = own_via_gen_;
            }
        }
    }

    // ------------------------------------------------------------ per net
    void route_net(int net) {
        NetState& st = states_[net];
        NetPlan& p = plans_[net];
        st.conns.clear();
        st.junctions.clear();
        const auto& terms = p.terms;
        std::size_t np = terms.size();
        if (st.unreachable.size() != np) st.unreachable.assign(np, 0);
        st.connections = static_cast<int>(np) - 1;
        st.routed = 0;
        ++term_gen_;
        ++target_gen_;
        ++own_via_gen_;
        if (term_gen_ == 0 || target_gen_ == 0 || own_via_gen_ == 0) {
            std::fill(term_.begin(), term_.end(), 0);
            std::fill(target_.begin(), target_.end(), 0);
            std::fill(own_via_.begin(), own_via_.end(), 0);
            term_gen_ = target_gen_ = own_via_gen_ = 1;
        }
        for (const auto& t : terms)
            for (int n : t) term_[n] = term_gen_;

        // Prim order over pad positions.
        const Net& bn = b_.nets[net];
        std::vector<bool> in_tree(np, false);
        std::size_t first = np;
        for (std::size_t k = 0; k < np; ++k)
            if (!terms[k].empty()) {
                first = k;
                break;
            }
        if (first == np) return;
        std::vector<int> tree_nodes;
        auto add_target = [&](int n) {
            if (target_[n] == target_gen_) return;
            target_[n] = target_gen_;
            tree_nodes.push_back(n);
        };
        in_tree[first] = true;
        for (int n : terms[first]) add_target(n);
        std::vector<Vec2> tree_pts{b_.pads[bn.pads[first]].pos};
        for (std::size_t step = 1; step < np; ++step) {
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
                if (target_[n] == target_gen_) touching = true;
            std::vector<int> path;
            bool ok = touching;
            if (!ok && !st.unreachable[best]) {
                ok = route_connection(net, terms[best], tree_nodes, path);
                if (!ok && !hard_) st.unreachable[best] = 1;
            }
            if (ok) {
                st.routed++;
                if (!path.empty()) {
                    mark_own_vias(net, path);
                    st.junctions.push_back(path.back());
                    st.junctions.push_back(path.front());
                    for (int n : path) add_target(n);
                    st.conns.push_back({std::move(path)});
                }
                for (int n : terms[best]) add_target(n);
                tree_pts.push_back(b_.pads[bn.pads[best]].pos);
            }
        }
    }

    // Connect a pad to the net's existing tree. The search runs from the tree towards the
    // pad: the pad's small terminal box gives A* a tight heuristic even for nets whose tree
    // spans the whole board. Only tree nodes near the pad seed the first, windowed attempt.
    bool route_connection(int net, const std::vector<int>& pad_terms, const std::vector<int>& tree, std::vector<int>& path) {
        ++goal_gen_;
        if (goal_gen_ == 0) {
            std::fill(goal_.begin(), goal_.end(), 0);
            goal_gen_ = 1;
        }
        Box pbox;
        for (int t : pad_terms) {
            goal_[t] = goal_gen_;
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
            ++goal_gen_;
            if (goal_gen_ == 0) {
                std::fill(goal_.begin(), goal_.end(), 0);
                goal_gen_ = 1;
            }
            for (int n : tree) goal_[n] = goal_gen_;
            Box sb2 = tb;
            sb2.add(pbox);
            double sp2 = std::max(sb2.x1 - sb2.x0, sb2.y1 - sb2.y0);
            int mg = static_cast<int>(std::max(30.0, 0.5 * sp2));
            int ax0 = std::max(0, int(sb2.x0) - mg), ax1 = std::min(nx_ - 1, int(sb2.x1) + mg);
            int ay0 = std::max(0, int(sb2.y0) - mg), ay1 = std::min(ny_ - 1, int(sb2.y1) + mg);
            for (int attempt = 0; attempt < 32; ++attempt) {
                bool found = search(net, pad_terms, tb, ax0, ay0, ax1, ay1, path);
                if (!found) {
                    int w[4];
                    fallback_window(sb2, w);
                    found = search(net, pad_terms, tb, w[0], w[1], w[2], w[3], path);
                }
                if (!found) return false;
                int bad = bad_via_in_path(net, path);
                if (bad < 0) return true;
                own_via_[static_cast<std::size_t>(node_y(bad)) * nx_ + node_x(bad)] = own_via_gen_;
            }
            return false;
        }
        for (int attempt = 0; attempt < 32; ++attempt) {
            bool found = search(net, near_tree, pbox, rx0, ry0, rx1, ry1, path);
            if (!found && !full) {
                int w[4];
                fallback_window(sb, w);
                found = search(net, tree, pbox, w[0], w[1], w[2], w[3], path);
            }
            if (!found) return false;
            int bad = bad_via_in_path(net, path);
            if (bad < 0) return true;
            own_via_[static_cast<std::size_t>(node_y(bad)) * nx_ + node_x(bad)] = own_via_gen_;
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
                if (std::hypot(node_x(v) - node_x(n), node_y(v) - node_y(n)) * g_ < sp - 1e-9) return n;
            vias.push_back(n);
        }
        return -1;
    }

    // Distinct-net stamping of a net's copper into count_.
    void stamp_net(int net, int delta) {
        const NetPlan& p = plans_[net];
        const NetState& st = states_[net];
        if (st.conns.empty()) return;
        ++stamp_counter_;
        if (stamp_counter_ == 0) {
            std::fill(stamp_gen_.begin(), stamp_gen_.end(), 0);
            std::fill(stamp_gen_m_.begin(), stamp_gen_m_.end(), 0);
            stamp_counter_ = 1;
        }
        const double mc = m_ / g_;  // margin in cells
        // d = distance in cells; exact stamp if d <= r, margin stamp if d <= r + mc
        auto touch = [&](std::size_t i, double d, double r) {
            if (d <= r + mc + 1e-9 && stamp_gen_m_[i] != stamp_counter_) {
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
                    int r = static_cast<int>(std::ceil(vr + mc));
                    for (int yy = std::max(0, y - r); yy <= std::min(ny_ - 1, y + r); ++yy)
                        for (int xx = std::max(0, x - r); xx <= std::min(nx_ - 1, x + r); ++xx) {
                            double d = std::hypot(xx - x, yy - y);
                            if (d <= vr + mc + 1e-9)
                                for (int ll = 0; ll < nl_; ++ll) touch(idx(ll, xx, yy), d, vr);
                        }
                    nn = n;
                }
                int x2 = node_x(nn), y2 = node_y(nn);
                int r = static_cast<int>(std::ceil(rc + mc));
                for (int yy = std::max(0, std::min(y, y2) - r); yy <= std::min(ny_ - 1, std::max(y, y2) + r); ++yy)
                    for (int xx = std::max(0, std::min(x, x2) - r); xx <= std::min(nx_ - 1, std::max(x, x2) + r); ++xx) {
                        double d = dist_point_segment({double(xx), double(yy)}, {double(x), double(y)}, {double(x2), double(y2)});
                        if (d <= rc + mc + 1e-9) touch(idx(l, xx, yy), d, rc);
                    }
            }
        }
    }

    // Number of this net's vertices that sit inside another net's stamp.
    int conflicts(int net, std::vector<int>* cells = nullptr) const {
        const NetPlan& p = plans_[net];
        const NetState& st = states_[net];
        int bad = 0;
        for (const auto& c : st.conns)
            for (std::size_t k = 0; k < c.nodes.size(); ++k) {
                int n = c.nodes[k];
                int l = node_l(n), x = node_x(n), y = node_y(n);
                bool is_via = k + 1 < c.nodes.size() && node_l(c.nodes[k + 1]) != l;
                int occ = occupancy_exact(l, x, y, p.track_disk) - 1;
                if (is_via)
                    for (int ll = 0; ll < nl_; ++ll) occ = std::max(occ, occupancy_exact(ll, x, y, p.via_disk) - 1);
                if (occ > 0) {
                    ++bad;
                    if (cells) cells->push_back(n);
                }
            }
        return bad;
    }

    bool out_of_time() const { return has_deadline_ && std::chrono::steady_clock::now() > deadline_; }

    std::chrono::steady_clock::time_point t_start_ = std::chrono::steady_clock::now();

    void negotiate(RouteResult& res) {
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
            for (int n : todo) {
                if (out_of_time()) break;
                stamp_net(n, -1);
                route_net(n);
                stamp_net(n, +1);
            }
            std::vector<int> cells;
            std::vector<int> next;
            for (int n : order) {
                cells.clear();
                if (conflicts(n, &cells) > 0) {
                    next.push_back(n);
                    for (int c : cells) hist_[c] += static_cast<float>(opt_.hist_increment);
                }
            }
            std::ostringstream ss;
            ss << "iteration " << iter + 1 << ": " << todo.size() << " nets routed, " << next.size()
               << " still in conflict (" << searches_ << " searches, " << expansions_ / 1000 << "k expansions, "
               << std::chrono::duration<double>(std::chrono::steady_clock::now() - t_start_).count() << " s)";
            log(ss.str());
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
                note(res, "time limit reached during negotiation");
                ++iter;
                break;
            }
        }
        res.iterations = iter;

        if (has_deadline_) deadline_ = final_deadline;
        // Endgame: settle conflicts one net at a time. The cheapest conflicting net (fewest
        // connections, then most conflicts) is ripped up and rerouted without sharing, keeping
        // whatever part of it still fits. Conflicts only ever decrease, so this terminates.
        hard_ = true;
        pres_ = 0;
        int resolved = 0, clashes = 0;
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
            stamp_net(worst, -1);
            std::vector<int> before = conflict_counts(worst);
            if (!out_of_time()) route_net(worst);
            else {
                states_[worst].conns.clear();
                states_[worst].routed = 0;
            }
            stamp_net(worst, +1);
            ++resolved;
            if (introduced_conflicts(worst, before)) {
                ++clashes;
                stamp_net(worst, -1);
                states_[worst].conns.clear();
                states_[worst].routed = 0;
            }
        }
        // Second chance for incomplete nets now that the board has settled.
        for (int n : order) {
            if (out_of_time()) break;
            NetState& st = states_[n];
            if (st.routed >= st.connections) continue;
            NetState saved = st;
            stamp_net(n, -1);
            std::vector<int> before = conflict_counts(n);
            route_net(n);
            stamp_net(n, +1);
            if (st.routed <= saved.routed || introduced_conflicts(n, before)) {
                stamp_net(n, -1);
                st = std::move(saved);
                stamp_net(n, +1);
            }
        }
        hard_ = false;
        if (resolved > 0)
            note(res, std::to_string(resolved) + " conflicting nets were rerouted without sharing after negotiation" +
                          (clashes ? " (" + std::to_string(clashes) + " clashed and were removed)" : std::string()));
    }

    // Conflict count of every net while `skip` is ripped up (its entry is left at 0).
    std::vector<int> conflict_counts(int skip) const {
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
            out.connections = static_cast<int>(b_.nets[ni].pads.size()) - 1;
            out.connections_routed = st.routed;
            res.connections += out.connections;
            std::set<int> keep(st.junctions.begin(), st.junctions.end());
            for (const auto& c : st.conns) {
                std::vector<int> run;
                auto flush = [&]() {
                    if (run.size() >= 2) out.wires.push_back(make_wire(run, p.w, keep));
                    run.clear();
                };
                for (std::size_t k = 0; k < c.nodes.size(); ++k) {
                    int n = c.nodes[k];
                    if (!run.empty() && node_l(run.back()) != node_l(n)) {
                        flush();
                        out.vias.push_back({p.via, center(node_x(n), node_y(n))});
                    }
                    run.push_back(n);
                }
                flush();
            }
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
