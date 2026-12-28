// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/free_angle_window.hpp"

#include "obstacles.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <limits>
#include <map>
#include <queue>
#include <set>
#include <sstream>
#include <tuple>
#include <utility>

namespace kr {

const char* window_path_label(WindowPathClass cls) {
    switch (cls) {
        case WindowPathClass::GridPath: return "grid_path";
        case WindowPathClass::OffGrid45Only: return "off_grid_45_only";
        case WindowPathClass::FreeAngleOnly: return "free_angle_only";
        case WindowPathClass::NoPath: return "no_path";
    }
    return "no_path";
}

namespace {

constexpr double kSqrt2 = 1.41421356237309504880;
constexpr double kPi = 3.14159265358979323846;
constexpr int kDx[8] = {1, 1, 0, -1, -1, -1, 0, 1};
constexpr int kDy[8] = {0, 1, 1, 1, 0, -1, -1, -1};
constexpr double kStepLen[8] = {1.0, kSqrt2, 1.0, kSqrt2, 1.0, kSqrt2, 1.0, kSqrt2};

inline exact::Point to_nm(Vec2 p) {
    return {static_cast<std::int64_t>(std::llround(p.x * 1000.0)),
            static_cast<std::int64_t>(std::llround(p.y * 1000.0))};
}

inline bool is_octilinear_nm(exact::Point a, exact::Point b) {
    const std::int64_t dx = std::llabs(b.x - a.x);
    const std::int64_t dy = std::llabs(b.y - a.y);
    // Allow 1 nm rounding tolerance when coordinates come from um conversions.
    return dx <= 1 || dy <= 1 || std::llabs(dx - dy) <= 1;
}

inline double octile_dist(double dx, double dy) {
    const double ax = std::fabs(dx), ay = std::fabs(dy);
    const double mn = std::min(ax, ay), mx = std::max(ax, ay);
    return (mx - mn) + mn * kSqrt2;
}

std::string json_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 2);
    out.push_back('"');
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    out.push_back('"');
    return out;
}

struct RoutedItem {
    int net = -1;
    int layer = -1;  // -1 = via spanning [top, bot]
    int top = 0;
    int bot = 0;
    bool via = false;
    double radius = 0.0;  // half-width for wire, radius for via
    double drill = 0.0;
    double clearance = 0.0;
    Vec2 a;
    Vec2 b;
    exact::Point pa;
    exact::Point pb;
    Shape shape;
};

struct ObsPrim {
    enum class Kind : std::uint8_t { Circle, Segment };
    Kind kind = Kind::Circle;
    Vec2 a;
    Vec2 b;
    double r = 0.0;
    double clearance = 0.0;
    Box box;
};

Vec2 closest_pt_on_seg(Vec2 p, Vec2 a, Vec2 b) {
    const Vec2 ab = b - a;
    const double d2 = dot(ab, ab);
    if (d2 <= 1e-18) return a;
    const double t = std::clamp(dot(p - a, ab) / d2, 0.0, 1.0);
    return a + ab * t;
}

// Closest points (q1 on p1, q2 on p2) between two simplified obstacle primitives.
void closest_points_prims(const ObsPrim& p1, const ObsPrim& p2, Vec2& q1, Vec2& q2) {
    if (p1.kind == ObsPrim::Kind::Circle && p2.kind == ObsPrim::Kind::Circle) {
        q1 = p1.a;
        q2 = p2.a;
        return;
    }
    if (p1.kind == ObsPrim::Kind::Circle && p2.kind == ObsPrim::Kind::Segment) {
        q1 = p1.a;
        q2 = closest_pt_on_seg(p1.a, p2.a, p2.b);
        return;
    }
    if (p1.kind == ObsPrim::Kind::Segment && p2.kind == ObsPrim::Kind::Circle) {
        q1 = closest_pt_on_seg(p2.a, p1.a, p1.b);
        q2 = p2.a;
        return;
    }
    // Segment-segment: check intersection first, else minimum over 4 endpoint-to-segment pairs.
    if (segments_intersect(p1.a, p1.b, p2.a, p2.b)) {
        q1 = (p1.a + p1.b) * 0.5;
        q2 = q1;
        return;
    }
    double best = 1e300;
    auto try_pair = [&](Vec2 u, Vec2 v) {
        const double d = norm(u - v);
        if (d < best) {
            best = d;
            q1 = u;
            q2 = v;
        }
    };
    try_pair(p1.a, closest_pt_on_seg(p1.a, p2.a, p2.b));
    try_pair(p1.b, closest_pt_on_seg(p1.b, p2.a, p2.b));
    try_pair(closest_pt_on_seg(p2.a, p1.a, p1.b), p2.a);
    try_pair(closest_pt_on_seg(p2.b, p1.a, p1.b), p2.b);
}

void append_shape_prims(const Shape& s, double clearance, std::vector<ObsPrim>& out) {
    if (s.kind == Shape::Kind::Circle) {
        ObsPrim p;
        p.kind = ObsPrim::Kind::Circle;
        p.a = p.b = s.a;
        p.r = s.r;
        p.clearance = clearance;
        p.box = s.bbox();
        out.push_back(p);
    } else if (s.kind == Shape::Kind::Capsule) {
        ObsPrim p;
        p.kind = ObsPrim::Kind::Segment;
        p.a = s.a;
        p.b = s.b;
        p.r = s.r;
        p.clearance = clearance;
        p.box = s.bbox();
        out.push_back(p);
    } else if (s.kind == Shape::Kind::Polygon && s.pts.size() >= 2) {
        const std::size_t n = s.pts.size();
        for (std::size_t i = 0; i < n; ++i) {
            ObsPrim p;
            p.kind = ObsPrim::Kind::Segment;
            p.a = s.pts[i];
            p.b = s.pts[(i + 1) % n];
            p.r = 0.0;
            p.clearance = clearance;
            p.box.add(p.a);
            p.box.add(p.b);
            out.push_back(p);
        }
    }
}

class ExactWindowOracle {
public:
    ExactWindowOracle(const Board& board, const RouterOptions& raw_opt,
                      bool include_routed, const SesData* ses)
        : board_(board),
          raw_opt_(raw_opt),
          margin_opt_(detail::with_margin(raw_opt)),
          static_checker_(board, margin_opt_),
          statics_(detail::build_static_items(board, margin_opt_)),
          include_routed_(include_routed && ses != nullptr) {
        const int nl = static_cast<int>(board_.layers.size());
        for (int l = 0; l < nl; ++l) {
            if (!board_.layers[static_cast<std::size_t>(l)].power) usable_layers_.push_back(l);
        }
        std::vector<Box> sboxes;
        sboxes.reserve(statics_.size());
        for (const auto& it : statics_) {
            sboxes.push_back(it.shape.bbox());
            max_static_c_ = std::max(max_static_c_, it.clearance);
        }
        static_idx_.build(sboxes, 1000.0);

        if (include_routed_) {
            build_routed_index(*ses);
        }
    }

    const Board& board() const { return board_; }
    const RouterOptions& raw_opt() const { return raw_opt_; }
    const RouterOptions& margin_opt() const { return margin_opt_; }
    const std::vector<int>& usable_layers() const { return usable_layers_; }
    bool is_layer_usable(int l) const {
        return l >= 0 && l < static_cast<int>(board_.layers.size()) &&
               !board_.layers[static_cast<std::size_t>(l)].power;
    }

    double net_width(int net) const {
        double w = (net >= 0 && static_cast<std::size_t>(net) < board_.nets.size() &&
                    board_.nets[static_cast<std::size_t>(net)].width > 0.0)
                       ? board_.nets[static_cast<std::size_t>(net)].width
                       : board_.default_width;
        if (net >= 0 && static_cast<std::size_t>(net) < board_.nets.size() &&
            board_.nets[static_cast<std::size_t>(net)].min_width > w) {
            w = board_.nets[static_cast<std::size_t>(net)].min_width;
        }
        return w;
    }

    double net_req_clearance(int net) const {
        return detail::net_clearance(board_, net, margin_opt_);
    }

    double net_routed_clearance(int net) const {
        return detail::routed_clearance(board_, net, margin_opt_);
    }

    int net_via_padstack(int net) const {
        if (usable_layers_.size() < 2 || board_.vias.empty()) return -1;
        if (net >= 0 && static_cast<std::size_t>(net) < board_.nets.size()) {
            const int vi = board_.nets[static_cast<std::size_t>(net)].via;
            if (vi >= 0 && static_cast<std::size_t>(vi) < board_.vias.size()) return vi;
        }
        return 0;
    }

    double via_spacing_um(int net) const {
        const int vi = net_via_padstack(net);
        if (vi < 0) return 0.0;
        const ViaPadstack& vp = board_.vias[static_cast<std::size_t>(vi)];
        double sp = vp.diameter + net_routed_clearance(net);
        if (vp.drill > 0.0 && raw_opt_.hole_to_hole_um > 0.0) {
            sp = std::max(sp, vp.drill + raw_opt_.hole_to_hole_um + detail::routed_margin(board_, margin_opt_));
        }
        return sp;
    }

    // Exact segment clearance test using StaticChecker + kr::exact predicates on routed copper.
    bool segment_clear(int net, int layer, Vec2 a, Vec2 b, double width, WindowSearchOps& ops) const {
        if (!is_layer_usable(layer)) return false;
        ++ops.clearance_checks;
        const Shape cap = Shape::capsule(a, b, width * 0.5);
        if (!static_checker_.clear(net, layer, false, cap, 0.0)) return false;
        if (!include_routed_) return true;
        return routed_segment_clear(net, layer, a, b, width, ops);
    }

    bool point_clear(int net, int layer, Vec2 p, double width, WindowSearchOps& ops) const {
        return segment_clear(net, layer, p, p, width, ops);
    }

    bool via_clear(int net, Vec2 pos, WindowSearchOps& ops) const {
        const int vi = net_via_padstack(net);
        if (vi < 0) return false;
        ++ops.via_checks;
        const ViaPadstack& vp = board_.vias[static_cast<std::size_t>(vi)];
        const Shape disk = Shape::circle(pos, vp.diameter * 0.5);
        if (!static_checker_.clear(net, -1, true, disk, vp.drill)) return false;
        if (!include_routed_) return true;
        return routed_via_clear(net, pos, vp, ops);
    }

    // Independent exact verification of a candidate route: runs kr::verify_routes() on the bare
    // board AND verifies every wire and via against all foreign routed copper under exact
    // verify_routes_raw rules.
    bool verify_route(int net, const NetRoute& nr, WindowSearchOps& ops) const {
        ++ops.verify_calls;
        if (net < 0 || static_cast<std::size_t>(net) >= board_.nets.size()) return false;
        RouteResult rr;
        rr.nets.resize(board_.nets.size());
        rr.nets[static_cast<std::size_t>(net)] = nr;
        const auto static_v = verify_routes(board_, rr, raw_opt_);
        if (!static_v.empty()) return false;
        if (!include_routed_) return true;

        constexpr double kTol = 1e-3;
        const double net_rc = detail::routed_clearance(board_, net, margin_opt_);
        const double r_margin = detail::routed_margin(board_, margin_opt_);
        const double h2c_routed = raw_opt_.hole_clearance_um + r_margin;
        const double h2h_routed = raw_opt_.hole_to_hole_um + r_margin;
        const double extra_q = std::max({net_rc, max_routed_c_, h2c_routed, h2h_routed}) + 10.0;

        for (const auto& w : nr.wires) {
            if (!is_layer_usable(w.layer)) return false;
            for (std::size_t i = 1; i < w.pts.size(); ++i) {
                const Shape cap = Shape::capsule(w.pts[i - 1], w.pts[i], w.width * 0.5);
                bool ok = true;
                routed_idx_.query(cap.bbox().inflated(extra_q), routed_scratch_, [&](int idx) -> bool {
                    const RoutedItem& ri = routed_items_[static_cast<std::size_t>(idx)];
                    if (ri.net == net) return true;
                    if (!ri.via && ri.layer != w.layer) return true;
                    if (ri.via && (w.layer < ri.top || w.layer > ri.bot)) return true;
                    const double need = std::max(net_rc, ri.clearance);
                    const double d = dist_shape_shape(cap, ri.shape);
                    if (d < need - kTol || d <= kZeroGap) {
                        ok = false;
                        return false;
                    }
                    if (ri.via && ri.drill > 0.0 && raw_opt_.hole_clearance_um > 0.0) {
                        const double dh = dist_shape_shape(cap, Shape::circle(ri.a, ri.drill * 0.5));
                        if (dh < h2c_routed - kTol || dh <= kZeroGap) {
                            ok = false;
                            return false;
                        }
                    }
                    return true;
                });
                if (!ok) return false;
            }
        }
        for (const auto& v : nr.vias) {
            if (v.padstack < 0 || static_cast<std::size_t>(v.padstack) >= board_.vias.size()) return false;
            const ViaPadstack& vp = board_.vias[static_cast<std::size_t>(v.padstack)];
            const Shape disk = Shape::circle(v.pos, vp.diameter * 0.5);
            const Shape hole = Shape::circle(v.pos, vp.drill * 0.5);
            bool ok = true;
            routed_idx_.query(disk.bbox().inflated(extra_q), routed_scratch_, [&](int idx) -> bool {
                const RoutedItem& ri = routed_items_[static_cast<std::size_t>(idx)];
                if (ri.net == net) return true;
                const double need = std::max(net_rc, ri.clearance);
                const double d = dist_shape_shape(disk, ri.shape);
                if (d < need - kTol || d <= kZeroGap) {
                    ok = false;
                    return false;
                }
                if (vp.drill > 0.0 && raw_opt_.hole_clearance_um > 0.0 && !ri.via) {
                    const double dh = dist_shape_shape(hole, ri.shape);
                    if (dh < h2c_routed - kTol || dh <= kZeroGap) {
                        ok = false;
                        return false;
                    }
                }
                if (ri.via && vp.drill > 0.0 && ri.drill > 0.0 && raw_opt_.hole_to_hole_um > 0.0) {
                    const double dh2h = norm(v.pos - ri.a) - (vp.drill + ri.drill) * 0.5;
                    if (dh2h < h2h_routed - kTol || dh2h <= kZeroGap) {
                        ok = false;
                        return false;
                    }
                }
                if (ri.via && ri.drill > 0.0 && raw_opt_.hole_clearance_um > 0.0) {
                    const double dh = dist_shape_shape(disk, Shape::circle(ri.a, ri.drill * 0.5));
                    if (dh < h2c_routed - kTol || dh <= kZeroGap) {
                        ok = false;
                        return false;
                    }
                }
                if (ri.via && vp.drill > 0.0 && raw_opt_.hole_clearance_um > 0.0) {
                    const double dh = dist_shape_shape(hole, ri.shape);
                    if (dh < h2c_routed - kTol || dh <= kZeroGap) {
                        ok = false;
                        return false;
                    }
                }
                return true;
            });
            if (!ok) return false;
        }
        return true;
    }

    // Collect simplified obstacle primitives on `layer` intersecting `query_box` for net `net`.
    void collect_obstacles(int net, int layer, const Box& query_box, std::vector<ObsPrim>& out) const {
        const double net_c = detail::net_clearance(board_, net, margin_opt_);
        const double net_rc = detail::routed_clearance(board_, net, margin_opt_);
        static_idx_.query(query_box, static_scratch_, [&](int idx) {
            const detail::StaticItem& it = statics_[static_cast<std::size_t>(idx)];
            if (it.layer >= 0 && it.layer != layer) return;
            if (it.net == net && (it.kind == detail::StaticItem::Kind::Pad ||
                                  it.kind == detail::StaticItem::Kind::FixedCopper ||
                                  it.kind == detail::StaticItem::Kind::MaskKeepout)) {
                return;
            }
            if (it.kind == detail::StaticItem::Kind::ViaKeepout) return;
            const double c =
                (it.kind == detail::StaticItem::Kind::Edge || it.kind == detail::StaticItem::Kind::MaskKeepout)
                    ? it.clearance
                    : std::max(net_c, it.clearance);
            append_shape_prims(it.shape, c, out);
        });
        if (include_routed_) {
            routed_idx_.query(query_box, routed_scratch_, [&](int idx) {
                const RoutedItem& ri = routed_items_[static_cast<std::size_t>(idx)];
                if (ri.net == net) return;
                if (!ri.via && ri.layer != layer) return;
                if (ri.via && (layer < ri.top || layer > ri.bot)) return;
                const double c = std::max(net_rc, ri.clearance);
                append_shape_prims(ri.shape, c, out);
            });
        }
    }

private:
    void build_routed_index(const SesData& ses) {
        const int nl = static_cast<int>(board_.layers.size());
        std::map<std::string, ViaPadstack> ses_vias;
        for (const auto& vp : board_.vias) ses_vias[vp.name] = vp;
        for (const auto& sp : ses.padstacks) {
            ViaPadstack vp;
            vp.name = sp.name;
            vp.diameter = sp.diameter_um;
            vp.drill = sp.drill_um;
            vp.top = 0;
            vp.bot = std::max(0, nl - 1);
            if (!sp.layers.empty()) {
                int lo = nl, hi = -1;
                for (const auto& lname : sp.layers) {
                    const int li = board_.layer_index(lname);
                    if (li >= 0) {
                        lo = std::min(lo, li);
                        hi = std::max(hi, li);
                    }
                }
                if (lo <= hi) {
                    vp.top = lo;
                    vp.bot = hi;
                }
            }
            ses_vias[vp.name] = vp;
        }

        for (const auto& w : ses.wires) {
            const int net = board_.net_index(w.net);
            const int layer = board_.layer_index(w.layer);
            if (layer < 0 || w.pts.size() < 2) continue;
            const double rc = detail::routed_clearance(board_, net, margin_opt_);
            max_routed_c_ = std::max(max_routed_c_, rc);
            for (std::size_t i = 1; i < w.pts.size(); ++i) {
                RoutedItem ri;
                ri.net = net;
                ri.layer = layer;
                ri.top = ri.bot = layer;
                ri.via = false;
                ri.radius = w.width_um * 0.5;
                ri.clearance = rc;
                ri.a = w.pts[i - 1];
                ri.b = w.pts[i];
                ri.pa = to_nm(ri.a);
                ri.pb = to_nm(ri.b);
                ri.shape = Shape::capsule(ri.a, ri.b, ri.radius);
                routed_items_.push_back(std::move(ri));
            }
        }
        for (const auto& v : ses.vias) {
            const int net = board_.net_index(v.net);
            auto it = ses_vias.find(v.padstack);
            ViaPadstack vp;
            if (it != ses_vias.end()) {
                vp = it->second;
            } else if (!board_.vias.empty()) {
                vp = board_.vias[0];
            } else {
                continue;
            }
            const double rc = detail::routed_clearance(board_, net, margin_opt_);
            max_routed_c_ = std::max(max_routed_c_, rc);
            RoutedItem ri;
            ri.net = net;
            ri.layer = -1;
            ri.top = vp.top;
            ri.bot = vp.bot;
            ri.via = true;
            ri.radius = vp.diameter * 0.5;
            ri.drill = vp.drill;
            ri.clearance = rc;
            ri.a = ri.b = v.pos;
            ri.pa = ri.pb = to_nm(v.pos);
            ri.shape = Shape::circle(v.pos, ri.radius);
            routed_items_.push_back(std::move(ri));
        }

        std::vector<Box> rboxes;
        rboxes.reserve(routed_items_.size());
        for (const auto& ri : routed_items_) rboxes.push_back(ri.shape.bbox());
        routed_idx_.build(rboxes, 1000.0);
    }

    // Exact integer-nm segment clearance check against foreign routed copper using Item 239
    // kr::exact::crossing and kr::exact::contact predicates.
    bool routed_segment_clear(int net, int layer, Vec2 a, Vec2 b, double width, WindowSearchOps& ops) const {
        const double hw = width * 0.5;
        const double net_rc = detail::routed_clearance(board_, net, margin_opt_);
        const double r_margin = detail::routed_margin(board_, margin_opt_);
        const double h2c = raw_opt_.hole_clearance_um + r_margin;
        const double pad = hw + std::max({net_rc, max_routed_c_, h2c}) + 5.0;
        Box q;
        q.add(a);
        q.add(b);
        const exact::Point pa = to_nm(a), pb = to_nm(b);
        bool ok = true;
        routed_idx_.query(q.inflated(pad), routed_scratch_, [&](int idx) -> bool {
            const RoutedItem& ri = routed_items_[static_cast<std::size_t>(idx)];
            if (ri.net == net) return true;
            if (!ri.via && ri.layer != layer) return true;
            if (ri.via && (layer < ri.top || layer > ri.bot)) return true;

            const double req_um = hw + ri.radius + std::max(net_rc, ri.clearance);
            const std::int64_t req_nm = std::max<std::int64_t>(1, static_cast<std::int64_t>(std::ceil(req_um * 1000.0)));
            if (ri.via) {
                ++ops.exact_predicates;
                if (exact::contact(pa, pb, ri.pa, req_nm) == exact::Contact::Inside) {
                    ok = false;
                    return false;
                }
                if (ri.drill > 0.0 && raw_opt_.hole_clearance_um > 0.0) {
                    const double hreq = hw + ri.drill * 0.5 + h2c;
                    const std::int64_t hreq_nm =
                        std::max<std::int64_t>(1, static_cast<std::int64_t>(std::ceil(hreq * 1000.0)));
                    ++ops.exact_predicates;
                    if (exact::contact(pa, pb, ri.pa, hreq_nm) == exact::Contact::Inside) {
                        ok = false;
                        return false;
                    }
                }
                return true;
            }
            // Exact segment-to-segment test via kr::exact::crossing + 4 exact::contact checks.
            ++ops.exact_predicates;
            if (exact::crossing(pa, pb, ri.pa, ri.pb) != exact::Crossing::Apart) {
                ok = false;
                return false;
            }
            ops.exact_predicates += 4;
            if (exact::contact(pa, pb, ri.pa, req_nm) == exact::Contact::Inside ||
                exact::contact(pa, pb, ri.pb, req_nm) == exact::Contact::Inside ||
                exact::contact(ri.pa, ri.pb, pa, req_nm) == exact::Contact::Inside ||
                exact::contact(ri.pa, ri.pb, pb, req_nm) == exact::Contact::Inside) {
                ok = false;
                return false;
            }
            return true;
        });
        return ok;
    }

    bool routed_via_clear(int net, Vec2 pos, const ViaPadstack& vp, WindowSearchOps& ops) const {
        const double vr = vp.diameter * 0.5;
        const double hr = vp.drill * 0.5;
        const double net_rc = detail::routed_clearance(board_, net, margin_opt_);
        const double r_margin = detail::routed_margin(board_, margin_opt_);
        const double h2c = raw_opt_.hole_clearance_um + r_margin;
        const double h2h = raw_opt_.hole_to_hole_um + r_margin;
        const double pad = vr + std::max({net_rc, max_routed_c_, h2c, h2h}) + 5.0;
        Box q;
        q.add(pos);
        const exact::Point vp_nm = to_nm(pos);
        bool ok = true;
        routed_idx_.query(q.inflated(pad), routed_scratch_, [&](int idx) -> bool {
            const RoutedItem& ri = routed_items_[static_cast<std::size_t>(idx)];
            if (ri.net == net) return true;
            const double req_um = vr + ri.radius + std::max(net_rc, ri.clearance);
            const std::int64_t req_nm = std::max<std::int64_t>(1, static_cast<std::int64_t>(std::ceil(req_um * 1000.0)));
            ++ops.exact_predicates;
            if (exact::contact(ri.pa, ri.pb, vp_nm, req_nm) == exact::Contact::Inside) {
                ok = false;
                return false;
            }
            if (vp.drill > 0.0 && raw_opt_.hole_clearance_um > 0.0) {
                const double hreq = hr + ri.radius + h2c;
                const std::int64_t hreq_nm =
                    std::max<std::int64_t>(1, static_cast<std::int64_t>(std::ceil(hreq * 1000.0)));
                ++ops.exact_predicates;
                if (exact::contact(ri.pa, ri.pb, vp_nm, hreq_nm) == exact::Contact::Inside) {
                    ok = false;
                    return false;
                }
            }
            if (ri.via && ri.drill > 0.0 && raw_opt_.hole_clearance_um > 0.0) {
                const double hreq = vr + ri.drill * 0.5 + h2c;
                const std::int64_t hreq_nm =
                    std::max<std::int64_t>(1, static_cast<std::int64_t>(std::ceil(hreq * 1000.0)));
                ++ops.exact_predicates;
                if (exact::contact(ri.pa, ri.pb, vp_nm, hreq_nm) == exact::Contact::Inside) {
                    ok = false;
                    return false;
                }
            }
            if (ri.via && vp.drill > 0.0 && ri.drill > 0.0 && raw_opt_.hole_to_hole_um > 0.0) {
                const double hreq = hr + ri.drill * 0.5 + h2h;
                const std::int64_t hreq_nm =
                    std::max<std::int64_t>(1, static_cast<std::int64_t>(std::ceil(hreq * 1000.0)));
                ++ops.exact_predicates;
                if (exact::contact(ri.pa, ri.pb, vp_nm, hreq_nm) == exact::Contact::Inside) {
                    ok = false;
                    return false;
                }
            }
            return true;
        });
        return ok;
    }

    const Board& board_;
    RouterOptions raw_opt_;
    RouterOptions margin_opt_;
    detail::StaticChecker static_checker_;
    std::vector<detail::StaticItem> statics_;
    detail::SpatialIndex static_idx_;
    mutable detail::QueryScratch static_scratch_;
    double max_static_c_ = 0.0;

    bool include_routed_ = false;
    std::vector<RoutedItem> routed_items_;
    detail::SpatialIndex routed_idx_;
    mutable detail::QueryScratch routed_scratch_;
    double max_routed_c_ = 0.0;
    std::vector<int> usable_layers_;
};

// Collect deterministic anchor points on usable layers for one side of the connection.
std::vector<WindowTerminalPoint> collect_side_anchors(
    const ExactWindowOracle& oracle,
    const std::vector<int>& pad_indices,
    const std::vector<WindowTerminalPoint>& extra_copper,
    const Box& window,
    bool include_pad_rim) {
    std::vector<WindowTerminalPoint> raw;
    const Board& b = oracle.board();
    for (int pi : pad_indices) {
        if (pi < 0 || static_cast<std::size_t>(pi) >= b.pads.size()) continue;
        const Pad& pad = b.pads[static_cast<std::size_t>(pi)];
        Box pbb;
        for (const auto& c : pad.copper) pbb.add(c.shape.bbox());
        if (!pbb.empty() &&
            (pbb.x1 < window.x0 || pbb.x0 > window.x1 || pbb.y1 < window.y0 || pbb.y0 > window.y1)) {
            continue;
        }
        for (int l : oracle.usable_layers()) {
            bool on_l = false;
            Box lbb;
            for (const auto& c : pad.copper) {
                if (c.layer == -1 || c.layer == l) {
                    on_l = true;
                    lbb.add(c.shape.bbox());
                }
            }
            if (!on_l) continue;
            raw.push_back({l, pad.pos});
            if (!lbb.empty()) {
                const Vec2 mid{(lbb.x0 + lbb.x1) * 0.5, (lbb.y0 + lbb.y1) * 0.5};
                if (norm(mid - pad.pos) > 1.0) raw.push_back({l, mid});
                if (include_pad_rim) {
                    const double rx = (lbb.x1 - lbb.x0) * 0.4;
                    const double ry = (lbb.y1 - lbb.y0) * 0.4;
                    if (rx > 5.0 || ry > 5.0) {
                        const std::array<Vec2, 8> rim{{
                            {mid.x + rx, mid.y}, {mid.x - rx, mid.y},
                            {mid.x, mid.y + ry}, {mid.x, mid.y - ry},
                            {mid.x + rx, mid.y + ry}, {mid.x - rx, mid.y + ry},
                            {mid.x + rx, mid.y - ry}, {mid.x - rx, mid.y - ry},
                        }};
                        for (const Vec2& rp : rim) {
                            for (const auto& c : pad.copper) {
                                if ((c.layer == -1 || c.layer == l) && point_in_shape(rp, c.shape)) {
                                    raw.push_back({l, rp});
                                    break;
                                }
                            }
                        }
                    }
                }
            }
        }
    }
    for (const auto& cp : extra_copper) {
        if (!window.contains(cp.pos)) continue;
        if (cp.layer < 0) {
            for (int l : oracle.usable_layers()) raw.push_back({l, cp.pos});
        } else if (oracle.is_layer_usable(cp.layer)) {
            raw.push_back(cp);
        }
    }
    // Deterministic deduplication in integer nm.
    std::sort(raw.begin(), raw.end(), [](const WindowTerminalPoint& lhs, const WindowTerminalPoint& rhs) {
        const auto pa = to_nm(lhs.pos), pb = to_nm(rhs.pos);
        return std::tie(lhs.layer, pa.x, pa.y) < std::tie(rhs.layer, pb.x, pb.y);
    });
    std::vector<WindowTerminalPoint> out;
    for (const auto& pt : raw) {
        if (!out.empty() && out.back().layer == pt.layer && norm(out.back().pos - pt.pos) < 1.0) continue;
        out.push_back(pt);
    }
    return out;
}

Box compute_window(const Board& board, const WindowConnectionSpec& conn, const WindowSearchOptions& opt) {
    Box bb;
    // In bare-board mode there is no routed copper, so anchors must cover the closest pair of
    // actual pads between side A and side B (otherwise a KiCad ratsnest anchor on a routed track
    // far from its pad can place the pad outside the bounded window).
    if (opt.include_routed_copper && conn.has_anchors) {
        bb.add(conn.anchor_a);
        bb.add(conn.anchor_b);
    } else if (!conn.group_a_pads.empty() && !conn.group_b_pads.empty()) {
        double best_d = 1e300;
        Vec2 best_a{}, best_b{};
        bool found_pair = false;
        for (int pia : conn.group_a_pads) {
            if (pia < 0 || static_cast<std::size_t>(pia) >= board.pads.size()) continue;
            const Vec2 pa = board.pads[static_cast<std::size_t>(pia)].pos;
            for (int pib : conn.group_b_pads) {
                if (pib < 0 || static_cast<std::size_t>(pib) >= board.pads.size()) continue;
                const Vec2 pb = board.pads[static_cast<std::size_t>(pib)].pos;
                const double d = norm(pa - pb);
                if (d < best_d) {
                    best_d = d;
                    best_a = pa;
                    best_b = pb;
                    found_pair = true;
                }
            }
        }
        if (found_pair) {
            bb.add(best_a);
            bb.add(best_b);
        }
    }
    if (bb.empty() && conn.has_anchors) {
        bb.add(conn.anchor_a);
        bb.add(conn.anchor_b);
    }
    if (bb.empty()) return bb;
    const double span = std::max(bb.x1 - bb.x0, bb.y1 - bb.y0);
    const double margin = std::clamp(span * opt.window_margin_frac,
                                     opt.window_margin_min_um,
                                     opt.window_margin_max_um);
    Box w = bb.inflated(margin);
    const Box obb = board.outline_bbox();
    if (!obb.empty()) {
        const Box lim = obb.inflated(1000.0);
        w.x0 = std::max(w.x0, lim.x0);
        w.y0 = std::max(w.y0, lim.y0);
        w.x1 = std::min(w.x1, lim.x1);
        w.y1 = std::min(w.y1, lim.y1);
    }
    return w;
}

struct PathNode {
    int layer = 0;
    Vec2 pos;
};

NetRoute build_route_from_path(const ExactWindowOracle& oracle, int net, double width,
                               const std::vector<PathNode>& path, int& out_vias,
                               int& out_segs, double& out_len_um, bool& out_non45) {
    NetRoute nr;
    out_vias = 0;
    out_segs = 0;
    out_len_um = 0.0;
    out_non45 = false;
    const int vi = oracle.net_via_padstack(net);
    for (std::size_t i = 1; i < path.size(); ++i) {
        const auto& a = path[i - 1];
        const auto& b = path[i];
        if (a.layer != b.layer) {
            if (vi >= 0) {
                nr.vias.push_back({vi, a.pos});
                ++out_vias;
            }
            continue;
        }
        const double d = norm(b.pos - a.pos);
        if (d <= 1e-6) continue;
        if (!is_octilinear_nm(to_nm(a.pos), to_nm(b.pos))) out_non45 = true;
        out_len_um += d;
        ++out_segs;
        if (!nr.wires.empty() && nr.wires.back().layer == a.layer &&
            std::fabs(nr.wires.back().width - width) < 1e-9 &&
            norm(nr.wires.back().pts.back() - a.pos) < 1e-6) {
            nr.wires.back().pts.push_back(b.pos);
        } else {
            nr.wires.push_back({a.layer, width, {a.pos, b.pos}});
        }
    }
    return nr;
}

// ---------------------------------------------------------------------------
// Mode 1: Bidirectional Exact On-Grid 45-degree A*
// ---------------------------------------------------------------------------

struct GridOutcome {
    bool found = false;
    bool exhausted = false;
    bool via_pruned = false;
    int terminals_a = 0;
    int terminals_b = 0;
    std::vector<PathNode> path;
    std::vector<Vec2> stuck_points;
};

GridOutcome run_grid_search(
    const ExactWindowOracle& oracle,
    int net,
    double width,
    const Box& window,
    const std::vector<int>& pad_indices_a,
    const std::vector<int>& pad_indices_b,
    const std::vector<WindowTerminalPoint>& anchors_a,
    const std::vector<WindowTerminalPoint>& anchors_b,
    double grid_um,
    Vec2 grid_phase,
    int max_expansions,
    bool octilinear_stubs,
    WindowSearchOps& ops,
    bool grid_only = false) {
    GridOutcome out;
    if (grid_um <= 0.0 || (!grid_only && (anchors_a.empty() || anchors_b.empty()))) return out;

    const double ox = grid_phase.x + std::floor((window.x0 - grid_phase.x) / grid_um) * grid_um;
    const double oy = grid_phase.y + std::floor((window.y0 - grid_phase.y) / grid_um) * grid_um;
    const int nx = std::max(1, static_cast<int>(std::ceil((window.x1 - ox) / grid_um)) + 1);
    const int ny = std::max(1, static_cast<int>(std::ceil((window.y1 - oy) / grid_um)) + 1);
    const int nl = static_cast<int>(oracle.board().layers.size());
    const std::int64_t plane = static_cast<std::int64_t>(nx) * ny;

    auto gpos = [&](int gx, int gy) -> Vec2 { return {ox + gx * grid_um, oy + gy * grid_um}; };
    auto gid = [&](int l, int gx, int gy) -> std::int64_t {
        return static_cast<std::int64_t>(l) * plane + static_cast<std::int64_t>(gy) * nx + gx;
    };
    auto decode = [&](std::int64_t id, int& l, int& gx, int& gy) {
        l = static_cast<int>(id / plane);
        const std::int64_t rem = id % plane;
        gy = static_cast<int>(rem / nx);
        gx = static_cast<int>(rem % nx);
    };

    // Direct 1-segment check between adjacent terminals on the same layer (e.g., stub-length).
    for (const auto& ta : anchors_a) {
        if (out.found) break;
        for (const auto& tb : anchors_b) {
            if (ta.layer != tb.layer) continue;
            if (grid_only && (!window.contains(ta.pos) || !window.contains(tb.pos))) continue;
            const double d = norm(ta.pos - tb.pos);
            if (d <= 2.0 * grid_um + 1.0 && is_octilinear_nm(to_nm(ta.pos), to_nm(tb.pos)) &&
                oracle.segment_clear(net, ta.layer, ta.pos, tb.pos, width, ops)) {
                out.found = true;
                out.path = {{ta.layer, ta.pos}, {tb.layer, tb.pos}};
                if (!grid_only) return out;
                break;  // Even a direct path needs an access count on each grid.
            }
        }
    }

    // Collect legal grid terminals for each side:
    //  1) Any grid point directly inside a pad of this group (no stub needed).
    //  2) Any grid point within 2 * grid_um of an anchor with a legal straight stub.
    struct TermInfo {
        Vec2 anchor;
        double stub_len = 0.0;
        bool has_stub = true;
    };
    auto collect_terms = [&](const std::vector<int>& pad_indices,
                             const std::vector<WindowTerminalPoint>& anchors,
                             bool octilinear_stubs_only) {
        std::map<std::int64_t, TermInfo> terms;
        const Board& b = oracle.board();
        for (int pi : pad_indices) {
            if (pi < 0 || static_cast<std::size_t>(pi) >= b.pads.size()) continue;
            const Pad& pad = b.pads[static_cast<std::size_t>(pi)];
            for (int l : oracle.usable_layers()) {
                Box bb;
                for (const auto& c : pad.copper) {
                    if (c.layer == -1 || c.layer == l) bb.add(c.shape.bbox());
                }
                if (bb.empty()) continue;
                const int gx0 = std::max(0, static_cast<int>(std::floor((bb.x0 - ox) / grid_um)));
                const int gx1 = std::min(nx - 1, static_cast<int>(std::ceil((bb.x1 - ox) / grid_um)));
                const int gy0 = std::max(0, static_cast<int>(std::floor((bb.y0 - oy) / grid_um)));
                const int gy1 = std::min(ny - 1, static_cast<int>(std::ceil((bb.y1 - oy) / grid_um)));
                for (int gy = gy0; gy <= gy1; ++gy) {
                    for (int gx = gx0; gx <= gx1; ++gx) {
                        const Vec2 gp = gpos(gx, gy);
                        if (grid_only && !window.contains(gp)) continue;
                        bool inside = false;
                        for (const auto& c : pad.copper) {
                            if ((c.layer == -1 || c.layer == l) && point_in_shape(gp, c.shape)) {
                                inside = true;
                                break;
                            }
                        }
                        if (!inside) continue;
                        if (!oracle.point_clear(net, l, gp, width, ops)) continue;
                        terms[gid(l, gx, gy)] = {gp, 0.0, false};
                    }
                }
            }
        }
        const int reach = 2;
        for (const auto& a : anchors) {
            if (grid_only && !window.contains(a.pos)) continue;
            const int cx = static_cast<int>(std::llround((a.pos.x - ox) / grid_um));
            const int cy = static_cast<int>(std::llround((a.pos.y - oy) / grid_um));
            for (int dy = -reach; dy <= reach; ++dy) {
                const int gy = cy + dy;
                if (gy < 0 || gy >= ny) continue;
                for (int dx = -reach; dx <= reach; ++dx) {
                    const int gx = cx + dx;
                    if (gx < 0 || gx >= nx) continue;
                    const Vec2 gp = gpos(gx, gy);
                    if (grid_only && !window.contains(gp)) continue;
                    const double d = norm(gp - a.pos);
                    if (d > 2.0 * grid_um + 1e-3) continue;
                    if (octilinear_stubs_only && !is_octilinear_nm(to_nm(a.pos), to_nm(gp))) continue;
                    const std::int64_t id = gid(a.layer, gx, gy);
                    auto it = terms.find(id);
                    if (it != terms.end() && it->second.stub_len <= d) continue;
                    if (oracle.segment_clear(net, a.layer, a.pos, gp, width, ops)) {
                        terms[id] = {a.pos, d, d > 1e-6};
                    }
                }
            }
        }
        return terms;
    };

    const auto terms_a = collect_terms(pad_indices_a, anchors_a, octilinear_stubs);
    const auto terms_b = collect_terms(pad_indices_b, anchors_b, octilinear_stubs);
    out.terminals_a = static_cast<int>(terms_a.size());
    out.terminals_b = static_cast<int>(terms_b.size());
    if (out.found) return out;
    if (terms_a.empty() || terms_b.empty()) {
        out.exhausted = true;
        return out;
    }

    // Check shared grid terminal (meet immediately).
    for (const auto& [id, ta] : terms_a) {
        auto it = terms_b.find(id);
        if (it != terms_b.end()) {
            int l = 0, gx = 0, gy = 0;
            decode(id, l, gx, gy);
            out.found = true;
            out.path = {{l, ta.anchor}, {l, gpos(gx, gy)}, {l, it->second.anchor}};
            return out;
        }
    }

    Box bb_a, bb_b;
    for (const auto& [id, _] : terms_a) {
        int l = 0, gx = 0, gy = 0;
        decode(id, l, gx, gy);
        bb_a.add(gpos(gx, gy));
    }
    for (const auto& [id, _] : terms_b) {
        int l = 0, gx = 0, gy = 0;
        decode(id, l, gx, gy);
        bb_b.add(gpos(gx, gy));
    }
    auto h_to_box = [](Vec2 p, const Box& bb) -> double {
        const double dx = p.x < bb.x0 ? bb.x0 - p.x : (p.x > bb.x1 ? p.x - bb.x1 : 0.0);
        const double dy = p.y < bb.y0 ? bb.y0 - p.y : (p.y > bb.y1 ? p.y - bb.y1 : 0.0);
        return octile_dist(dx, dy);
    };

    const double via_cost = std::max(4.0 * grid_um, 800.0);
    // Weighted A* (1.5x) preserves completeness for path-existence queries while crossing
    // long open boards (e.g., 280 mm on video) in thousands rather than hundreds of thousands
    // of expansions.
    constexpr double kHWeight = 1.5;
    const double min_via_sp = oracle.via_spacing_um(net);
    const bool can_via = oracle.net_via_padstack(net) >= 0 && oracle.usable_layers().size() >= 2;

    struct State {
        double g = 0.0;
        std::int64_t parent = -1;
        bool closed = false;
    };
    struct HeapItem {
        double f = 0.0;
        std::int64_t id = 0;
        bool operator>(const HeapItem& o) const {
            if (f != o.f) return f > o.f;
            return id > o.id;
        }
    };

    std::array<std::map<std::int64_t, State>, 2> st;
    std::array<std::priority_queue<HeapItem, std::vector<HeapItem>, std::greater<HeapItem>>, 2> pq;
    std::map<std::int64_t, bool> via_cache;

    auto seed_side = [&](int side, const std::map<std::int64_t, TermInfo>& terms, const Box& goal_bb) {
        for (const auto& [id, ti] : terms) {
            int l = 0, gx = 0, gy = 0;
            decode(id, l, gx, gy);
            st[static_cast<std::size_t>(side)][id] = {ti.stub_len, -1, false};
            pq[static_cast<std::size_t>(side)].push({ti.stub_len + kHWeight * h_to_box(gpos(gx, gy), goal_bb), id});
        }
    };
    seed_side(0, terms_a, bb_b);
    seed_side(1, terms_b, bb_a);

    std::array<bool, 2> pruned{};
    auto via_spacing_ok = [&](int side, std::int64_t node, Vec2 pos) -> bool {
        if (min_via_sp <= 0.0) return true;
        std::int64_t cur = node;
        int prev_l = -1;
        int steps = 0;
        while (cur >= 0 && steps < 4096) {
            ++steps;
            int cl = 0, cx = 0, cy = 0;
            decode(cur, cl, cx, cy);
            if (prev_l >= 0 && cl != prev_l) {
                if (norm(gpos(cx, cy) - pos) + 1e-6 < min_via_sp) {
                    pruned[static_cast<std::size_t>(side)] = true;
                    return false;
                }
            }
            prev_l = cl;
            auto it = st[static_cast<std::size_t>(side)].find(cur);
            if (it == st[static_cast<std::size_t>(side)].end()) break;
            cur = it->second.parent;
        }
        return true;
    };

    std::int64_t meet = -1;
    double best_meet_cost = 1e300;
    std::array<std::pair<double, Vec2>, 2> closest{{{1e300, {}}, {1e300, {}}}};

    int expansions = 0;
    while (!pq[0].empty() && !pq[1].empty() && expansions < max_expansions) {
        // Always expand the side with the smaller frontier top f (tie-break: smaller open size, then side 0).
        int side = 0;
        if (pq[1].top().f < pq[0].top().f ||
            (pq[1].top().f == pq[0].top().f && pq[1].size() < pq[0].size())) {
            side = 1;
        }
        const auto cur_item = pq[static_cast<std::size_t>(side)].top();
        pq[static_cast<std::size_t>(side)].pop();
        auto& S = st[static_cast<std::size_t>(side)];
        auto& O = st[static_cast<std::size_t>(1 - side)];
        auto it = S.find(cur_item.id);
        if (it == S.end() || it->second.closed) continue;
        if (cur_item.f >= best_meet_cost) break;
        it->second.closed = true;
        ++expansions;
        ++ops.grid_expansions;

        int l = 0, gx = 0, gy = 0;
        decode(cur_item.id, l, gx, gy);
        const Vec2 p = gpos(gx, gy);
        const double h_rem = h_to_box(p, side == 0 ? bb_b : bb_a);
        if (h_rem < closest[static_cast<std::size_t>(side)].first) {
            closest[static_cast<std::size_t>(side)] = {h_rem, p};
        }

        if (auto oit = O.find(cur_item.id); oit != O.end()) {
            const double tot = it->second.g + oit->second.g;
            if (tot < best_meet_cost) {
                best_meet_cost = tot;
                meet = cur_item.id;
                break;
            }
        }

        const double gn = it->second.g;
        const Box& goal_bb = (side == 0) ? bb_b : bb_a;

        for (int d = 0; d < 8; ++d) {
            const int ngx = gx + kDx[d];
            const int ngy = gy + kDy[d];
            if (ngx < 0 || ngx >= nx || ngy < 0 || ngy >= ny) continue;
            const std::int64_t nid = gid(l, ngx, ngy);
            auto nit = S.find(nid);
            if (nit != S.end() && nit->second.closed) continue;
            const double ng = gn + kStepLen[d] * grid_um;
            if (nit != S.end() && ng >= nit->second.g - 1e-9) continue;
            const Vec2 np = gpos(ngx, ngy);
            if (grid_only && !window.contains(np)) continue;
            if (!oracle.segment_clear(net, l, p, np, width, ops)) continue;
            S[nid] = {ng, cur_item.id, false};
            pq[static_cast<std::size_t>(side)].push({ng + kHWeight * h_to_box(np, goal_bb), nid});
            if (auto oit = O.find(nid); oit != O.end()) {
                const double tot = ng + oit->second.g;
                if (tot < best_meet_cost) {
                    best_meet_cost = tot;
                    meet = nid;
                }
            }
        }

        if (can_via) {
            const std::int64_t xy_key = static_cast<std::int64_t>(gy) * nx + gx;
            bool v_ok = false;
            if (auto vit = via_cache.find(xy_key); vit != via_cache.end()) {
                v_ok = vit->second;
            } else {
                v_ok = oracle.via_clear(net, p, ops);
                via_cache[xy_key] = v_ok;
            }
            if (v_ok && via_spacing_ok(side, cur_item.id, p)) {
                for (int l2 : oracle.usable_layers()) {
                    if (l2 == l || l2 < 0 || l2 >= nl) continue;
                    const std::int64_t nid = gid(l2, gx, gy);
                    auto nit = S.find(nid);
                    if (nit != S.end() && nit->second.closed) continue;
                    const double ng = gn + via_cost;
                    if (nit != S.end() && ng >= nit->second.g - 1e-9) continue;
                    if (!oracle.point_clear(net, l2, p, width, ops)) continue;
                    S[nid] = {ng, cur_item.id, false};
                    pq[static_cast<std::size_t>(side)].push({ng + kHWeight * h_to_box(p, goal_bb), nid});
                    if (auto oit = O.find(nid); oit != O.end()) {
                        const double tot = ng + oit->second.g;
                        if (tot < best_meet_cost) {
                            best_meet_cost = tot;
                            meet = nid;
                        }
                    }
                }
            }
        }
    }

    if (meet < 0) {
        out.exhausted = (pq[0].empty() || pq[1].empty());
        // A single parent per node loses alternative via histories. Only an
        // unpruned, empty frontier proves disconnection in the window.
        out.via_pruned = out.exhausted && !(pq[0].empty() && !pruned[0]) &&
                         !(pq[1].empty() && !pruned[1]);
        for (int s = 0; s < 2; ++s) {
            if (closest[static_cast<std::size_t>(s)].first < 1e299) {
                out.stuck_points.push_back(closest[static_cast<std::size_t>(s)].second);
            }
        }
        return out;
    }

    std::vector<PathNode> left;
    for (std::int64_t cur = meet; cur >= 0;) {
        int l = 0, gx = 0, gy = 0;
        decode(cur, l, gx, gy);
        left.push_back({l, gpos(gx, gy)});
        const auto it = st[0].find(cur);
        if (it == st[0].end()) break;
        if (it->second.parent < 0) {
            if (auto tit = terms_a.find(cur); tit != terms_a.end() && norm(tit->second.anchor - gpos(gx, gy)) > 1e-6) {
                left.push_back({l, tit->second.anchor});
            }
            break;
        }
        cur = it->second.parent;
    }
    std::reverse(left.begin(), left.end());

    std::vector<PathNode> right;
    if (auto it = st[1].find(meet); it != st[1].end()) {
        std::int64_t cur = it->second.parent;
        if (cur < 0) {
            if (auto tit = terms_b.find(meet); tit != terms_b.end()) {
                int l = 0, gx = 0, gy = 0;
                decode(meet, l, gx, gy);
                if (norm(tit->second.anchor - gpos(gx, gy)) > 1e-6) right.push_back({l, tit->second.anchor});
            }
        }
        while (cur >= 0) {
            int l = 0, gx = 0, gy = 0;
            decode(cur, l, gx, gy);
            right.push_back({l, gpos(gx, gy)});
            const auto rit = st[1].find(cur);
            if (rit == st[1].end()) break;
            if (rit->second.parent < 0) {
                if (auto tit = terms_b.find(cur); tit != terms_b.end() && norm(tit->second.anchor - gpos(gx, gy)) > 1e-6) {
                    right.push_back({l, tit->second.anchor});
                }
                break;
            }
            cur = rit->second.parent;
        }
    }
    out.path = std::move(left);
    out.path.insert(out.path.end(), right.begin(), right.end());
    out.found = true;
    return out;
}

// ---------------------------------------------------------------------------
// Waypoint generation shared by Mode 2 (off-grid 45-deg) and Mode 3 (free-angle)
// ---------------------------------------------------------------------------

struct Waypoint {
    int layer = 0;
    Vec2 pos;
    exact::Point nm;
    int side = 0;  // 1 = side A terminal, 2 = side B terminal, 0 = interior
    bool via_ok = false;
    int priority = 0;  // 0 = terminal, 1 = Voronoi gap center, 2 = obstacle ring, 3 = bridge grid
};

std::vector<Box> build_focus_boxes(const Box& window,
                                   const std::vector<WindowTerminalPoint>& anchors_a,
                                   const std::vector<WindowTerminalPoint>& anchors_b,
                                   const std::vector<Vec2>& stuck_points,
                                   double local_radius_um) {
    const double wx = window.x1 - window.x0;
    const double wy = window.y1 - window.y0;
    if (wx <= 10000.0 && wy <= 10000.0) return {window};

    std::vector<Box> boxes;
    auto add_pt = [&](Vec2 p) {
        Box b;
        b.add(p);
        b = b.inflated(local_radius_um);
        b.x0 = std::max(b.x0, window.x0);
        b.y0 = std::max(b.y0, window.y0);
        b.x1 = std::min(b.x1, window.x1);
        b.y1 = std::min(b.y1, window.y1);
        boxes.push_back(b);
    };
    if (!anchors_a.empty()) add_pt(anchors_a.front().pos);
    if (!anchors_b.empty()) add_pt(anchors_b.front().pos);
    for (const Vec2& sp : stuck_points) add_pt(sp);
    return boxes;
}

std::vector<Waypoint> build_waypoints(
    const ExactWindowOracle& oracle,
    int net,
    double width,
    const Box& window,
    const std::vector<WindowTerminalPoint>& anchors_a,
    const std::vector<WindowTerminalPoint>& anchors_b,
    const std::vector<Vec2>& stuck_points,
    const WindowSearchOptions& opt,
    bool include_free_angle_rings,
    WindowSearchOps& ops) {
    const double req_c = oracle.net_req_clearance(net);
    const double r_clear = width * 0.5 + req_c + 2.0;
    const std::vector<Box> focus = build_focus_boxes(window, anchors_a, anchors_b, stuck_points, opt.local_radius_um);
    const bool can_via = oracle.net_via_padstack(net) >= 0 && oracle.usable_layers().size() >= 2;

    Vec2 mid_a{0.0, 0.0}, mid_b{0.0, 0.0};
    if (!anchors_a.empty()) mid_a = anchors_a.front().pos;
    if (!anchors_b.empty()) mid_b = anchors_b.front().pos;

    std::vector<Waypoint> all;
    auto push_wp = [&](int layer, Vec2 p, int side, int prio) {
        if (!window.contains(p)) return;
        if (side == 0 && !oracle.point_clear(net, layer, p, width, ops)) return;
        Waypoint w;
        w.layer = layer;
        w.pos = p;
        w.nm = to_nm(p);
        w.side = side;
        w.priority = prio;
        all.push_back(w);
    };

    for (const auto& a : anchors_a) {
        if (oracle.point_clear(net, a.layer, a.pos, width, ops)) push_wp(a.layer, a.pos, 1, 0);
    }
    for (const auto& b : anchors_b) {
        if (oracle.point_clear(net, b.layer, b.pos, width, ops)) push_wp(b.layer, b.pos, 2, 0);
    }

    // Per-layer Voronoi gap centers & obstacle-clearance ring waypoints.
    for (int l : oracle.usable_layers()) {
        std::vector<ObsPrim> prims;
        for (const Box& fb : focus) {
            oracle.collect_obstacles(net, l, fb.inflated(r_clear + 200.0), prims);
        }
        // Deterministic ordering & cap on primitives per layer.
        std::sort(prims.begin(), prims.end(), [](const ObsPrim& a, const ObsPrim& b) {
            const auto aa = to_nm(a.a), ab = to_nm(a.b), ba = to_nm(b.a), bb = to_nm(b.b);
            return std::tie(aa.x, aa.y, ab.x, ab.y) < std::tie(ba.x, ba.y, bb.x, bb.y);
        });
        std::vector<ObsPrim> uniq;
        for (const auto& pr : prims) {
            if (!uniq.empty() && norm(uniq.back().a - pr.a) < 1.0 && norm(uniq.back().b - pr.b) < 1.0 &&
                std::fabs(uniq.back().r - pr.r) < 1.0) {
                continue;
            }
            uniq.push_back(pr);
        }
        if (uniq.size() > 260) {
            // Keep primitives closest to anchors_a / anchors_b / stuck_points.
            std::sort(uniq.begin(), uniq.end(), [&](const ObsPrim& a, const ObsPrim& b) {
                auto score = [&](const ObsPrim& p) {
                    const Vec2 c = (p.a + p.b) * 0.5;
                    double d = std::min(norm(c - mid_a), norm(c - mid_b));
                    for (const Vec2& sp : stuck_points) d = std::min(d, norm(c - sp));
                    return d;
                };
                const double sa = score(a), sb = score(b);
                if (sa != sb) return sa < sb;
                const auto aa = to_nm(a.a), ba = to_nm(b.a);
                return std::tie(aa.x, aa.y) < std::tie(ba.x, ba.y);
            });
            uniq.resize(260);
        }

        // Exact pairwise Voronoi gap centers (keyholes between adjacent obstacles).
        const double max_pair_gap = 3.5 * (width + 2.0 * req_c) + 400.0;
        const double min_pair_gap = width + 2.0 * oracle.net_routed_clearance(net) - 10.0;
        for (std::size_t i = 0; i < uniq.size(); ++i) {
            const Box bi = uniq[i].box.inflated(max_pair_gap);
            for (std::size_t j = i + 1; j < uniq.size(); ++j) {
                if (uniq[j].box.x1 < bi.x0 || uniq[j].box.x0 > bi.x1 ||
                    uniq[j].box.y1 < bi.y0 || uniq[j].box.y0 > bi.y1) {
                    continue;
                }
                Vec2 q1, q2;
                closest_points_prims(uniq[i], uniq[j], q1, q2);
                const Vec2 diff = q2 - q1;
                const double dist = norm(diff);
                if (dist <= 1e-6) continue;
                const double gap = dist - uniq[i].r - uniq[j].r;
                if (gap < min_pair_gap || gap > max_pair_gap) continue;
                const Vec2 u = diff * (1.0 / dist);
                const Vec2 mid = q1 + u * (uniq[i].r + 0.5 * gap);
                push_wp(l, mid, 0, 1);
                // Keyhole entrance and exit along the perpendicular bisector.
                const Vec2 perp{-u.y, u.x};
                const double step = std::max(width + req_c, 0.5 * gap);
                push_wp(l, mid + perp * step, 0, 1);
                push_wp(l, mid - perp * step, 0, 1);
            }
        }

        // Obstacle clearance rings (12-gon for free-angle, 8-gon octilinear for off-grid 45).
        const int n_ang = include_free_angle_rings ? 12 : 8;
        for (const auto& pr : uniq) {
            const double off = pr.r + width * 0.5 + pr.clearance + 2.0;
            auto ring_at = [&](Vec2 c) {
                for (int k = 0; k < n_ang; ++k) {
                    const double ang = (2.0 * kPi * k) / static_cast<double>(n_ang);
                    push_wp(l, {c.x + off * std::cos(ang), c.y + off * std::sin(ang)}, 0, 2);
                }
            };
            ring_at(pr.a);
            if (pr.kind == ObsPrim::Kind::Segment && norm(pr.b - pr.a) > 10.0) {
                ring_at(pr.b);
            }
        }

        // Coarse bridge waypoints across the window so escapes can traverse open regions.
        const double span = std::max(window.x1 - window.x0, window.y1 - window.y0);
        const double bstep = std::max(opt.grid_um, span / 14.0);
        if (bstep > 0.0) {
            for (double y = window.y0 + 0.5 * bstep; y < window.y1; y += bstep) {
                for (double x = window.x0 + 0.5 * bstep; x < window.x1; x += bstep) {
                    push_wp(l, {x, y}, 0, 3);
                }
            }
        }
    }

    // Deduplicate per layer deterministically, keeping higher-priority (lower number) points.
    std::sort(all.begin(), all.end(), [](const Waypoint& a, const Waypoint& b) {
        return std::tie(a.layer, a.priority, a.nm.x, a.nm.y, a.side) <
               std::tie(b.layer, b.priority, b.nm.x, b.nm.y, b.side);
    });

    std::vector<Waypoint> kept;
    const std::size_t per_layer_cap = static_cast<std::size_t>(std::max(64, opt.max_visibility_waypoints));
    for (int l : oracle.usable_layers()) {
        std::vector<Waypoint> layer_pts;
        for (const auto& wp : all) {
            if (wp.layer != l) continue;
            bool dup = false;
            const double min_d = (wp.side != 0) ? 0.5 : (wp.priority <= 1 ? 4.0 : 12.0);
            for (const auto& ex : layer_pts) {
                if (ex.side == wp.side && norm(ex.pos - wp.pos) < min_d) {
                    dup = true;
                    break;
                }
            }
            if (!dup) layer_pts.push_back(wp);
        }
        if (layer_pts.size() > per_layer_cap) {
            std::sort(layer_pts.begin(), layer_pts.end(), [&](const Waypoint& a, const Waypoint& b) {
                if (a.priority != b.priority) return a.priority < b.priority;
                const double da = std::min(norm(a.pos - mid_a), norm(a.pos - mid_b));
                const double db = std::min(norm(b.pos - mid_a), norm(b.pos - mid_b));
                if (da != db) return da < db;
                return std::tie(a.nm.x, a.nm.y) < std::tie(b.nm.x, b.nm.y);
            });
            layer_pts.resize(per_layer_cap);
        }
        kept.insert(kept.end(), layer_pts.begin(), layer_pts.end());
    }

    // For multi-layer boards, mirror legal via sites across all usable layers.
    if (can_via) {
        std::map<std::pair<std::int64_t, std::int64_t>, bool> vcache;
        std::vector<Waypoint> via_clones;
        for (auto& wp : kept) {
            const auto key = std::make_pair(wp.nm.x / 5000, wp.nm.y / 5000);
            auto it = vcache.find(key);
            if (it == vcache.end()) {
                const bool vok = oracle.via_clear(net, wp.pos, ops);
                vcache[key] = vok;
                wp.via_ok = vok;
            } else {
                wp.via_ok = it->second;
            }
            if (wp.via_ok) {
                for (int l2 : oracle.usable_layers()) {
                    if (l2 == wp.layer) continue;
                    if (oracle.point_clear(net, l2, wp.pos, width, ops)) {
                        Waypoint cl = wp;
                        cl.layer = l2;
                        cl.side = 0;
                        via_clones.push_back(cl);
                    }
                }
            }
        }
        for (const auto& cl : via_clones) {
            bool exists = false;
            for (const auto& ex : kept) {
                if (ex.layer == cl.layer && norm(ex.pos - cl.pos) < 1.0) {
                    exists = true;
                    break;
                }
            }
            if (!exists) kept.push_back(cl);
        }
    }

    std::sort(kept.begin(), kept.end(), [](const Waypoint& a, const Waypoint& b) {
        return std::tie(a.layer, a.nm.x, a.nm.y, a.side) < std::tie(b.layer, b.nm.x, b.nm.y, b.side);
    });
    ops.waypoints_built += kept.size();
    return kept;
}

// Try replacing non-45 segment (a -> b) on `layer` with a legal 1-, 2-, or 3-segment 45-deg dogleg.
bool find_octilinear_dogleg(const ExactWindowOracle& oracle, int net, int layer, Vec2 a, Vec2 b,
                            double width, std::vector<Vec2>& out_pts, WindowSearchOps& ops) {
    if (is_octilinear_nm(to_nm(a), to_nm(b))) {
        if (oracle.segment_clear(net, layer, a, b, width, ops)) {
            out_pts = {a, b};
            return true;
        }
        return false;
    }
    const double dx = b.x - a.x;
    const double dy = b.y - a.y;
    const double ax = std::fabs(dx), ay = std::fabs(dy);
    const double sx = dx >= 0.0 ? 1.0 : -1.0;
    const double sy = dy >= 0.0 ? 1.0 : -1.0;
    const double d = std::min(ax, ay);

    // 2-segment dogleg 1: diagonal first, then orthogonal.
    const Vec2 m1{a.x + sx * d, a.y + sy * d};
    if (oracle.segment_clear(net, layer, a, m1, width, ops) &&
        oracle.segment_clear(net, layer, m1, b, width, ops)) {
        out_pts = {a, m1, b};
        return true;
    }
    // 2-segment dogleg 2: orthogonal first, then diagonal.
    const Vec2 m2{b.x - sx * d, b.y - sy * d};
    if (oracle.segment_clear(net, layer, a, m2, width, ops) &&
        oracle.segment_clear(net, layer, m2, b, width, ops)) {
        out_pts = {a, m2, b};
        return true;
    }
    // 3-segment symmetric dogleg: half ortho, full diagonal, half ortho.
    const Vec2 ortho_half = (ax > ay) ? Vec2{0.5 * sx * (ax - ay), 0.0}
                                      : Vec2{0.0, 0.5 * sy * (ay - ax)};
    const Vec2 m3a = a + ortho_half;
    const Vec2 m3b = b - ortho_half;
    if (oracle.segment_clear(net, layer, a, m3a, width, ops) &&
        oracle.segment_clear(net, layer, m3a, m3b, width, ops) &&
        oracle.segment_clear(net, layer, m3b, b, width, ops)) {
        out_pts = {a, m3a, m3b, b};
        return true;
    }
    // 3-segment symmetric dogleg: half diagonal, full ortho, half diagonal.
    const Vec2 diag_half{0.5 * sx * d, 0.5 * sy * d};
    const Vec2 m4a = a + diag_half;
    const Vec2 m4b = b - diag_half;
    if (oracle.segment_clear(net, layer, a, m4a, width, ops) &&
        oracle.segment_clear(net, layer, m4a, m4b, width, ops) &&
        oracle.segment_clear(net, layer, m4b, b, width, ops)) {
        out_pts = {a, m4a, m4b, b};
        return true;
    }
    return false;
}

// ---------------------------------------------------------------------------
// Generic Lazy Multi-Layer Waypoint A* (supports Mode 2 octilinear & Mode 3 free-angle)
// ---------------------------------------------------------------------------

struct WaypointOutcome {
    bool found = false;
    std::vector<PathNode> path;
};

WaypointOutcome run_waypoint_search(
    const ExactWindowOracle& oracle,
    int net,
    double width,
    const std::vector<Waypoint>& wps,
    bool octilinear_only,
    int max_expansions,
    WindowSearchOps& ops) {
    WaypointOutcome out;
    if (wps.empty()) return out;

    std::vector<int> starts, goals;
    std::map<int, std::vector<int>> by_layer;
    std::map<std::pair<std::int64_t, std::int64_t>, std::vector<int>> via_groups;
    for (int i = 0; i < static_cast<int>(wps.size()); ++i) {
        const auto& w = wps[static_cast<std::size_t>(i)];
        if (w.side == 1) starts.push_back(i);
        if (w.side == 2) goals.push_back(i);
        by_layer[w.layer].push_back(i);
        if (w.via_ok) via_groups[{w.nm.x / 1000, w.nm.y / 1000}].push_back(i);
    }
    if (starts.empty() || goals.empty()) return out;

    std::vector<uint8_t> is_goal(wps.size(), 0);
    Box goal_bb;
    for (int g : goals) {
        is_goal[static_cast<std::size_t>(g)] = 1;
        goal_bb.add(wps[static_cast<std::size_t>(g)].pos);
    }
    auto h_val = [&](Vec2 p) -> double {
        const double dx = p.x < goal_bb.x0 ? goal_bb.x0 - p.x : (p.x > goal_bb.x1 ? p.x - goal_bb.x1 : 0.0);
        const double dy = p.y < goal_bb.y0 ? goal_bb.y0 - p.y : (p.y > goal_bb.y1 ? p.y - goal_bb.y1 : 0.0);
        return octilinear_only ? octile_dist(dx, dy) : std::sqrt(dx * dx + dy * dy);
    };

    // Precompute deterministic candidate neighbor lists per node (k-nearest + all goals on same layer).
    const std::size_t kNearest = octilinear_only ? 36 : 48;
    std::vector<std::vector<int>> cand_adj(wps.size());
    for (const auto& [layer, idxs] : by_layer) {
        (void)layer;
        for (int u : idxs) {
            const Vec2 pu = wps[static_cast<std::size_t>(u)].pos;
            std::vector<std::pair<double, int>> dists;
            dists.reserve(idxs.size());
            for (int v : idxs) {
                if (v == u) continue;
                dists.emplace_back(norm(wps[static_cast<std::size_t>(v)].pos - pu), v);
            }
            std::sort(dists.begin(), dists.end());
            auto& adj = cand_adj[static_cast<std::size_t>(u)];
            const std::size_t take = std::min(kNearest, dists.size());
            adj.reserve(take + 32 + goals.size());
            for (std::size_t k = 0; k < take; ++k) adj.push_back(dists[k].second);
            // Also include up to 32 nearest high-priority waypoints (terminals + Voronoi gap centers)
            // so keyhole entrances always see neighboring keyhole exits through dense obstacle rings.
            std::size_t prio_added = 0;
            for (std::size_t k = take; k < dists.size() && prio_added < 32; ++k) {
                const int v = dists[k].second;
                if (wps[static_cast<std::size_t>(v)].priority <= 1) {
                    adj.push_back(v);
                    ++prio_added;
                }
            }
            for (int g : goals) {
                if (g != u && wps[static_cast<std::size_t>(g)].layer == wps[static_cast<std::size_t>(u)].layer) {
                    if (std::find(adj.begin(), adj.end(), g) == adj.end()) adj.push_back(g);
                }
            }
        }
    }

    const double via_cost = 800.0;
    const double min_via_sp = oracle.via_spacing_um(net);
    std::vector<double> g_score(wps.size(), 1e300);
    std::vector<int> parent(wps.size(), -1);
    std::vector<std::vector<Vec2>> edge_pts(wps.size());
    std::vector<uint8_t> closed(wps.size(), 0);

    struct HeapItem {
        double f = 0.0;
        int id = 0;
        bool operator>(const HeapItem& o) const {
            if (f != o.f) return f > o.f;
            return id > o.id;
        }
    };
    std::priority_queue<HeapItem, std::vector<HeapItem>, std::greater<HeapItem>> pq;
    for (int s : starts) {
        g_score[static_cast<std::size_t>(s)] = 0.0;
        pq.push({h_val(wps[static_cast<std::size_t>(s)].pos), s});
    }

    auto via_spacing_ok = [&](int node, Vec2 pos) -> bool {
        if (min_via_sp <= 0.0) return true;
        int cur = node;
        int prev_l = -1;
        int steps = 0;
        while (cur >= 0 && steps < 4096) {
            ++steps;
            const auto& w = wps[static_cast<std::size_t>(cur)];
            if (prev_l >= 0 && w.layer != prev_l) {
                if (norm(w.pos - pos) + 1e-6 < min_via_sp) return false;
            }
            prev_l = w.layer;
            cur = parent[static_cast<std::size_t>(cur)];
        }
        return true;
    };

    // Collect up to 3 candidate goal reaches and pick deterministically with kr::exact::order_candidates.
    std::vector<std::pair<exact::Candidate, std::vector<PathNode>>> found_paths;
    int expansions = 0;

    while (!pq.empty() && expansions < max_expansions) {
        const auto top = pq.top();
        pq.pop();
        const int u = top.id;
        if (closed[static_cast<std::size_t>(u)]) continue;
        closed[static_cast<std::size_t>(u)] = 1;
        ++expansions;
        if (octilinear_only) ++ops.offgrid45_expansions;
        else ++ops.free_angle_expansions;

        if (is_goal[static_cast<std::size_t>(u)]) {
            std::vector<PathNode> rev;
            int cur = u;
            while (cur >= 0) {
                const int p = parent[static_cast<std::size_t>(cur)];
                const auto& wc = wps[static_cast<std::size_t>(cur)];
                if (p >= 0 && wps[static_cast<std::size_t>(p)].layer == wc.layer &&
                    !edge_pts[static_cast<std::size_t>(cur)].empty()) {
                    const auto& ep = edge_pts[static_cast<std::size_t>(cur)];
                    for (std::size_t k = ep.size(); k-- > 1;) {
                        rev.push_back({wc.layer, ep[k]});
                    }
                } else {
                    rev.push_back({wc.layer, wc.pos});
                }
                cur = p;
            }
            std::reverse(rev.begin(), rev.end());
            exact::Candidate cand;
            cand.net = oracle.board().nets[static_cast<std::size_t>(net)].name;
            for (const auto& pn : rev) cand.path.push_back(to_nm(pn.pos));
            found_paths.emplace_back(std::move(cand), std::move(rev));
            break;
        }

        const auto& wu = wps[static_cast<std::size_t>(u)];
        const double gu = g_score[static_cast<std::size_t>(u)];

        for (int v : cand_adj[static_cast<std::size_t>(u)]) {
            if (closed[static_cast<std::size_t>(v)]) continue;
            const auto& wv = wps[static_cast<std::size_t>(v)];
            const double d = octilinear_only ? octile_dist(wv.pos.x - wu.pos.x, wv.pos.y - wu.pos.y)
                                             : norm(wv.pos - wu.pos);
            const double ng = gu + d;
            if (ng >= g_score[static_cast<std::size_t>(v)] - 1e-9) continue;

            if (octilinear_only) {
                std::vector<Vec2> dog;
                if (!find_octilinear_dogleg(oracle, net, wu.layer, wu.pos, wv.pos, width, dog, ops)) continue;
                g_score[static_cast<std::size_t>(v)] = ng;
                parent[static_cast<std::size_t>(v)] = u;
                edge_pts[static_cast<std::size_t>(v)] = std::move(dog);
                pq.push({ng + h_val(wv.pos), v});
            } else {
                if (!oracle.segment_clear(net, wu.layer, wu.pos, wv.pos, width, ops)) continue;
                g_score[static_cast<std::size_t>(v)] = ng;
                parent[static_cast<std::size_t>(v)] = u;
                edge_pts[static_cast<std::size_t>(v)] = {wu.pos, wv.pos};
                pq.push({ng + h_val(wv.pos), v});
            }
        }

        if (wu.via_ok && via_spacing_ok(u, wu.pos)) {
            const auto vkey = std::make_pair(wu.nm.x / 1000, wu.nm.y / 1000);
            if (auto vit = via_groups.find(vkey); vit != via_groups.end()) {
                for (int v : vit->second) {
                    if (v == u || closed[static_cast<std::size_t>(v)]) continue;
                    const double ng = gu + via_cost;
                    if (ng >= g_score[static_cast<std::size_t>(v)] - 1e-9) continue;
                    g_score[static_cast<std::size_t>(v)] = ng;
                    parent[static_cast<std::size_t>(v)] = u;
                    edge_pts[static_cast<std::size_t>(v)].clear();
                    pq.push({ng + h_val(wps[static_cast<std::size_t>(v)].pos), v});
                }
            }
        }
    }

    if (!found_paths.empty()) {
        std::vector<exact::Candidate> cands;
        cands.reserve(found_paths.size());
        for (const auto& fp : found_paths) cands.push_back(fp.first);
        exact::order_candidates(cands);
        for (const auto& fp : found_paths) {
            if (fp.first == cands.front()) {
                out.found = true;
                out.path = fp.second;
                break;
            }
        }
    }
    return out;
}

// Try to convert every non-45 segment of a verified free-angle path into a legal 45-deg dogleg.
bool try_octilinearize_path(const ExactWindowOracle& oracle, int net, double width,
                            const std::vector<PathNode>& free_path,
                            std::vector<PathNode>& out_oct_path, WindowSearchOps& ops) {
    out_oct_path.clear();
    if (free_path.empty()) return false;
    out_oct_path.push_back(free_path.front());
    for (std::size_t i = 1; i < free_path.size(); ++i) {
        const auto& a = free_path[i - 1];
        const auto& b = free_path[i];
        if (a.layer != b.layer) {
            out_oct_path.push_back(b);
            continue;
        }
        if (norm(b.pos - a.pos) <= 1e-6) continue;
        std::vector<Vec2> dog;
        if (!find_octilinear_dogleg(oracle, net, a.layer, a.pos, b.pos, width, dog, ops)) {
            return false;
        }
        for (std::size_t k = 1; k < dog.size(); ++k) {
            out_oct_path.push_back({a.layer, dog[k]});
        }
    }
    int vias = 0, segs = 0;
    double len = 0.0;
    bool non45 = false;
    const NetRoute nr = build_route_from_path(oracle, net, width, out_oct_path, vias, segs, len, non45);
    return !non45 && oracle.verify_route(net, nr, ops);
}

WindowSearchResult solve_one(const ExactWindowOracle& oracle,
                             const WindowSearchOptions& opt,
                             const WindowConnectionSpec& conn) {
    WindowSearchResult res;
    res.id = conn.id;
    const Board& b = oracle.board();
    if (conn.net < 0 || static_cast<std::size_t>(conn.net) >= b.nets.size()) {
        res.note = "invalid_net";
        return res;
    }
    res.net_name = b.nets[static_cast<std::size_t>(conn.net)].name;
    res.window = compute_window(b, conn, opt);
    if (res.window.empty()) {
        res.note = "empty_window";
        return res;
    }
    const double width = oracle.net_width(conn.net);

    const auto anchors_a_core = collect_side_anchors(oracle, conn.group_a_pads, conn.group_a_copper, res.window, false);
    const auto anchors_b_core = collect_side_anchors(oracle, conn.group_b_pads, conn.group_b_copper, res.window, false);
    if (!opt.grid_only && (anchors_a_core.empty() || anchors_b_core.empty())) {
        res.note = "no_usable_terminals";
        return res;
    }

    auto commit_path = [&](WindowPathClass cls, const std::vector<PathNode>& path, const char* note_str) -> bool {
        int vias = 0, segs = 0;
        double len = 0.0;
        bool non45 = false;
        NetRoute nr = build_route_from_path(oracle, conn.net, width, path, vias, segs, len, non45);
        if (opt.grid_only) {
            // The two frontiers can each have a legal via too close to one
            // from the other frontier. Check the entire reconstructed path.
            const double spacing = oracle.via_spacing_um(conn.net);
            for (std::size_t i = 0; i < nr.vias.size(); ++i) {
                for (std::size_t j = 0; j < i; ++j) {
                    if (norm(nr.vias[i].pos - nr.vias[j].pos) + 1e-6 < spacing) return false;
                }
            }
        }
        if (!oracle.verify_route(conn.net, nr, res.ops)) return false;
        res.path_class = cls;
        res.verified = true;
        res.vias = vias;
        res.segments = segs;
        res.length_um = len;
        res.has_non_45_segment = non45;
        res.route = std::move(nr);
        res.note = note_str;
        return true;
    };

    // 1. On-grid 45-degree search (exact board routing grid + pad stubs).
    const GridOutcome grid_out = run_grid_search(
        oracle, conn.net, width, res.window, conn.group_a_pads, conn.group_b_pads,
        anchors_a_core, anchors_b_core, opt.grid_um, opt.grid_phase,
        opt.max_grid_expansions, false, res.ops, opt.grid_only);
    res.terminals_a = grid_out.terminals_a;
    res.terminals_b = grid_out.terminals_b;
    if (opt.grid_only && (!res.terminals_a || !res.terminals_b)) {
        res.note = "no_access";
        return res;
    }
    if (grid_out.found && commit_path(WindowPathClass::GridPath, grid_out.path, "verified_grid")) {
        res.has_grid_path = true;
        if (opt.grid_only) return res;
        res.has_offgrid45_path = true;
        res.has_free_angle_path = true;
        return res;
    }
    if (opt.grid_only) {
        if (grid_out.found) res.note = "rejected";
        else if (!grid_out.exhausted) res.note = "work_limit";
        else res.note = grid_out.via_pruned ? "via_pruned" : "exhausted";
        return res;
    }

    // 2. Off-grid 45-degree search (fine local grid + exact Voronoi gap centers with 45-deg doglegs).
    const auto anchors_a_full = collect_side_anchors(oracle, conn.group_a_pads, conn.group_a_copper, res.window, true);
    const auto anchors_b_full = collect_side_anchors(oracle, conn.group_b_pads, conn.group_b_copper, res.window, true);

    // 2a. Fine off-grid 45-deg lattice on small windows (<= 8 mm).
    const double span = std::max(res.window.x1 - res.window.x0, res.window.y1 - res.window.y0);
    if (opt.fine_step_um > 0.0 && opt.fine_step_um < opt.grid_um && span <= 8000.0) {
        const GridOutcome fine_out = run_grid_search(
            oracle, conn.net, width, res.window, conn.group_a_pads, conn.group_b_pads,
            anchors_a_full, anchors_b_full, opt.fine_step_um, {0.0, 0.0},
            opt.max_offgrid45_expansions / 2, true, res.ops);
        if (fine_out.found && commit_path(WindowPathClass::OffGrid45Only, fine_out.path, "verified_offgrid45_fine")) {
            res.has_offgrid45_path = true;
            res.has_free_angle_path = true;
            return res;
        }
    }

    // 2b. Voronoi gap-center & obstacle-ring off-grid 45-deg search.
    const auto wps_45 = build_waypoints(
        oracle, conn.net, width, res.window, anchors_a_full, anchors_b_full,
        grid_out.stuck_points, opt, false, res.ops);
    const WaypointOutcome off45_out = run_waypoint_search(
        oracle, conn.net, width, wps_45, true, opt.max_offgrid45_expansions, res.ops);
    if (off45_out.found && commit_path(WindowPathClass::OffGrid45Only, off45_out.path, "verified_offgrid45_voronoi")) {
        res.has_offgrid45_path = true;
        res.has_free_angle_path = true;
        return res;
    }

    // 3. Free-angle (any-angle) visibility-graph search over Voronoi gap centers + 12-gon rings.
    const auto wps_free = build_waypoints(
        oracle, conn.net, width, res.window, anchors_a_full, anchors_b_full,
        grid_out.stuck_points, opt, true, res.ops);
    const WaypointOutcome free_out = run_waypoint_search(
        oracle, conn.net, width, wps_free, false, opt.max_free_angle_expansions, res.ops);
    if (free_out.found) {
        // Double-check whether the free-angle path can be legally replaced by off-grid 45-deg doglegs.
        std::vector<PathNode> oct_path;
        if (try_octilinearize_path(oracle, conn.net, width, free_out.path, oct_path, res.ops) &&
            commit_path(WindowPathClass::OffGrid45Only, oct_path, "verified_offgrid45_from_free")) {
            res.has_offgrid45_path = true;
            res.has_free_angle_path = true;
            return res;
        }
        if (commit_path(WindowPathClass::FreeAngleOnly, free_out.path, "verified_free_angle_only")) {
            res.has_free_angle_path = true;
            return res;
        }
    }

    res.path_class = WindowPathClass::NoPath;
    res.note = grid_out.exhausted ? "no_path_exhausted" : "no_path_in_window";
    return res;
}

}  // namespace

std::vector<WindowSearchResult> analyze_free_angle_windows(
    const Board& board,
    const RouterOptions& router_opt,
    const WindowSearchOptions& search_opt,
    const std::vector<WindowConnectionSpec>& connections,
    const SesData* routed_session) {
    const ExactWindowOracle oracle(board, router_opt, search_opt.include_routed_copper, routed_session);
    std::vector<WindowSearchResult> results;
    results.reserve(connections.size());
    for (const auto& conn : connections) {
        results.push_back(solve_one(oracle, search_opt, conn));
    }
    return results;
}

WindowSearchResult analyze_free_angle_window(
    const Board& board,
    const RouterOptions& router_opt,
    const WindowSearchOptions& search_opt,
    const WindowConnectionSpec& connection,
    const SesData* routed_session) {
    auto all = analyze_free_angle_windows(board, router_opt, search_opt, {connection}, routed_session);
    return all.empty() ? WindowSearchResult{} : std::move(all.front());
}

std::string window_search_result_to_json(const WindowSearchResult& r, bool grid_only) {
    std::ostringstream os;
    os << std::fixed << std::setprecision(3);
    os << '{'
       << "\"id\":" << json_escape(r.id)
       << ",\"net\":" << json_escape(r.net_name)
       << ",\"path_class\":" << json_escape(window_path_label(r.path_class))
       << ",\"verified\":" << (r.verified ? "true" : "false")
       << ",\"has_grid_path\":" << (r.has_grid_path ? "true" : "false")
       << ",\"has_offgrid45_path\":" << (r.has_offgrid45_path ? "true" : "false")
       << ",\"has_free_angle_path\":" << (r.has_free_angle_path ? "true" : "false")
       << ",\"has_non_45_segment\":" << (r.has_non_45_segment ? "true" : "false")
       << ",\"vias\":" << r.vias
       << ",\"segments\":" << r.segments
       << ",\"length_um\":" << r.length_um
       << ",\"window\":[" << r.window.x0 << ',' << r.window.y0 << ',' << r.window.x1 << ',' << r.window.y1 << ']'
       << ",\"ops\":{"
       << "\"grid_expansions\":" << r.ops.grid_expansions
       << ",\"offgrid45_expansions\":" << r.ops.offgrid45_expansions
       << ",\"free_angle_expansions\":" << r.ops.free_angle_expansions
       << ",\"clearance_checks\":" << r.ops.clearance_checks
       << ",\"via_checks\":" << r.ops.via_checks
       << ",\"exact_predicates\":" << r.ops.exact_predicates
       << ",\"verify_calls\":" << r.ops.verify_calls
       << ",\"waypoints_built\":" << r.ops.waypoints_built
       << ",\"total_operations\":" << r.ops.total_operations()
       << '}'
       << ",\"note\":" << json_escape(r.note);
    if (grid_only) {
        os << ",\"access\":[" << r.terminals_a << ',' << r.terminals_b << ']'
           << ",\"wires\":[" << std::setprecision(6);
        bool first = true;
        for (const auto& wire : r.route.wires) {
            if (!first) os << ',';
            first = false;
            os << '[' << wire.layer << ',' << wire.width;
            for (const auto& p : wire.pts) os << ",[" << p.x << ',' << p.y << ']';
            os << ']';
        }
        os << "],\"via_sites\":[";
        first = true;
        for (const auto& via : r.route.vias) {
            if (!first) os << ',';
            first = false;
            os << '[' << via.padstack << ',' << via.pos.x << ',' << via.pos.y << ']';
        }
        os << ']';
    }
    os << '}';
    return os.str();
}

}  // namespace kr
