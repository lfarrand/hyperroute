// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Step R6 (plan item 55): directional escape lanes and ordered bus fan-outs.
#include "kr/escape_lanes.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <map>
#include <numeric>
#include <set>
#include <tuple>

#include "kr/router.hpp"
#include "kr/via_spans.hpp"
#include "obstacles.hpp"

namespace kr {

const char* escape_region_kind_name(EscapeRegionKind kind) {
    switch (kind) {
        case EscapeRegionKind::BgaArray: return "bga";
        case EscapeRegionKind::ConnectorBus: return "connector";
        case EscapeRegionKind::IrregularSkipped: return "irregular_skipped";
    }
    return "irregular_skipped";
}

int count_bus_inversions(const std::vector<double>& keys) {
    int inv = 0;
    constexpr double kEps = 1e-3;  // 1 nm tolerance against floating-point noise
    for (std::size_t i = 0; i < keys.size(); ++i)
        for (std::size_t j = i + 1; j < keys.size(); ++j)
            if (keys[i] > keys[j] + kEps) ++inv;
    return inv;
}

std::vector<int> preferred_signal_layers(const Board& board, int dx, int dy) {
    const int nl = static_cast<int>(board.layers.size());
    if (nl <= 0) return {};

    std::vector<uint8_t> is_plane(static_cast<std::size_t>(nl), 0);
    for (int l = 0; l < nl; ++l)
        if (board.layers[static_cast<std::size_t>(l)].power) is_plane[static_cast<std::size_t>(l)] = 1;
    for (const auto& pl : board.planes)
        if (pl.layer >= 0 && pl.layer < nl) is_plane[static_cast<std::size_t>(pl.layer)] = 1;

    std::vector<int> sig;
    for (int l = 0; l < nl; ++l)
        if (!board.layers[static_cast<std::size_t>(l)].power) sig.push_back(l);
    if (sig.empty()) {
        for (int l = 0; l < nl; ++l) sig.push_back(l);
    }

    const bool want_horiz = std::abs(dx) >= std::abs(dy);
    struct Entry {
        int layer = 0;
        bool dir_match = false;
        bool adj_plane = false;
    };
    std::vector<Entry> ranked;
    ranked.reserve(sig.size());
    for (std::size_t si = 0; si < sig.size(); ++si) {
        const int l = sig[si];
        const bool layer_horiz = (si % 2 == 0);
        const bool match = (sig.size() == 1) || (layer_horiz == want_horiz);
        const bool adj = (l > 0 && is_plane[static_cast<std::size_t>(l - 1)] != 0) ||
                         (l + 1 < nl && is_plane[static_cast<std::size_t>(l + 1)] != 0);
        ranked.push_back({l, match, adj});
    }
    std::stable_sort(ranked.begin(), ranked.end(), [](const Entry& a, const Entry& b) {
        if (a.dir_match != b.dir_match) return a.dir_match > b.dir_match;
        if (a.adj_plane != b.adj_plane) return a.adj_plane > b.adj_plane;
        return a.layer < b.layer;
    });
    std::vector<int> out;
    out.reserve(ranked.size());
    for (const auto& e : ranked) out.push_back(e.layer);
    return out;
}

namespace {

inline int64_t quantize_nm(double um) {
    if (!std::isfinite(um)) return 0;
    const double clamped = std::clamp(um * 1000.0, -4.0e15, 4.0e15);
    return static_cast<int64_t>(std::llround(clamped));
}

inline int safe_clamp_interior(int64_t v, int dim) {
    if (dim < 3) return 0;
    const int64_t hi = static_cast<int64_t>(dim) - 2;
    return static_cast<int>(std::clamp<int64_t>(v, 1, hi));
}

inline bool too_close_dist(double d, double need) {
    return d < need || d <= kZeroGap;
}

inline double dist2(Vec2 a, Vec2 b) {
    const double dx = a.x - b.x;
    const double dy = a.y - b.y;
    return std::sqrt(dx * dx + dy * dy);
}

inline double median_sorted(const std::vector<double>& v) {
    if (v.empty()) return 0.0;
    const std::size_t n = v.size();
    return (n % 2 == 1) ? v[n / 2] : 0.5 * (v[n / 2 - 1] + v[n / 2]);
}

// Compute a fallback grid when plan_directional_escape_lanes() is invoked standalone
// (outside GridRouter). When GridRouter calls plan_directional_escape_lanes_raw(), it
// supplies its exact grid verbatim.
EscapeGridSpec resolve_grid(const Board& board, const RouterOptions& opt, const EscapeGridSpec& given) {
    if (given.g > 0.0 && given.nx > 0 && given.ny > 0) return given;
    double w_def = 1e300, c_def = 1e300;
    for (std::size_t i = 0; i < board.nets.size(); ++i) {
        if (board.nets[i].pads.size() < 2) continue;
        const double w = board.nets[i].width > 0 ? board.nets[i].width : board.default_width;
        const double c = detail::routed_clearance(board, static_cast<int>(i), opt);
        w_def = std::min(w_def, w);
        c_def = std::min(c_def, c);
    }
    if (w_def > 1e299) w_def = board.default_width > 0 ? board.default_width : 200.0;
    if (c_def > 1e299) c_def = std::max(board.default_clearance, opt.min_clearance_um);
    double g = opt.grid_um > 0.0 ? opt.grid_um : std::clamp((w_def + c_def) / 4.0, 25.0, 250.0);
    if (opt.grid_um <= 0.0) {
        // Snap cleanly to a common metric divisor so synthetic boards align cleanly.
        constexpr double kSnaps[] = {25.0, 50.0, 62.5, 100.0, 125.0, 200.0, 250.0};
        double best = kSnaps[0];
        for (double s : kSnaps)
            if (s <= g + 1e-9) best = s;
        g = best;
    }
    Box bb = board.outline_bbox();
    if (bb.empty()) {
        for (const auto& p : board.pads) {
            bb.add(p.pos);
            for (const auto& cs : p.copper) bb.add(cs.shape.bbox());
        }
    }
    if (bb.empty()) bb = {0.0, 0.0, 10000.0, 10000.0};
    EscapeGridSpec out;
    out.g = g;
    out.origin = {bb.x0, bb.y0};
    out.nx = std::max(2, detail::ceil_to_cell((bb.x1 - bb.x0) / g) + 1);
    out.ny = std::max(2, detail::ceil_to_cell((bb.y1 - bb.y0) / g) + 1);
    return out;
}

inline Vec2 grid_center(const EscapeGridSpec& gr, int gx, int gy) {
    return {gr.origin.x + static_cast<double>(gx) * gr.g, gr.origin.y + static_cast<double>(gy) * gr.g};
}

inline int to_gx(const EscapeGridSpec& gr, double x) {
    return std::clamp(detail::floor_to_cell((x - gr.origin.x) / gr.g + 0.5), 0, gr.nx - 1);
}

inline int to_gy(const EscapeGridSpec& gr, double y) {
    return std::clamp(detail::floor_to_cell((y - gr.origin.y) / gr.g + 0.5), 0, gr.ny - 1);
}

inline bool in_grid(const EscapeGridSpec& gr, int gx, int gy) {
    return gx >= 0 && gy >= 0 && gx < gr.nx && gy < gr.ny;
}

// Find a point guaranteed to lie on the pad's copper on `layer` (or any layer when layer < 0).
bool find_pad_anchor_on_layer(const Pad& pad, int layer, Vec2& out) {
    auto layer_matches = [&](const LayerShape& c) { return layer < 0 || c.layer < 0 || c.layer == layer; };
    auto on_copper = [&](Vec2 q) {
        for (const auto& c : pad.copper)
            if (layer_matches(c) && point_in_shape(q, c.shape)) return true;
        return false;
    };
    if (on_copper(pad.pos)) {
        out = pad.pos;
        return true;
    }
    Box bb;
    for (const auto& c : pad.copper)
        if (layer_matches(c)) bb.add(c.shape.bbox());
    if (bb.empty()) return false;
    const Vec2 mid{(bb.x0 + bb.x1) * 0.5, (bb.y0 + bb.y1) * 0.5};
    if (on_copper(mid)) {
        out = mid;
        return true;
    }
    double best = 1e300;
    for (int iy = 0; iy <= 16; ++iy)
        for (int ix = 0; ix <= 16; ++ix) {
            const Vec2 q{bb.x0 + (bb.x1 - bb.x0) * ix / 16.0, bb.y0 + (bb.y1 - bb.y0) * iy / 16.0};
            const double d = dist2(q, mid);
            if (on_copper(q) && d < best) {
                best = d;
                out = q;
            }
        }
    return best < 1e299;
}

struct PadLayerInfo {
    bool is_tht = false;
    int single_layer = -2;  // >= 0 for single-layer SMD, -1 for THT, -2 for partial/empty
};

PadLayerInfo classify_pad_layers(const Pad& pad, int nl) {
    PadLayerInfo info;
    if (pad.copper.empty() || nl <= 0) return info;
    std::set<int> layers;
    for (const auto& cs : pad.copper) {
        if (cs.layer < 0) {
            info.is_tht = true;
            info.single_layer = -1;
            return info;
        }
        if (cs.layer < nl) layers.insert(cs.layer);
    }
    if (layers.size() == 1) {
        info.single_layer = *layers.begin();
    } else if (static_cast<int>(layers.size()) == nl && nl >= 2) {
        info.is_tht = true;
        info.single_layer = -1;
    }
    return info;
}

// Compute the centroid of all OTHER on-board pads of `net` outside component `ref`.
bool remote_net_centroid(const Board& board, const std::vector<PadPlace>& places, int net, const std::string& ref,
                         Vec2& out) {
    if (net < 0 || static_cast<std::size_t>(net) >= board.nets.size()) return false;
    Vec2 sum{0.0, 0.0};
    int count = 0;
    for (int pi : board.nets[static_cast<std::size_t>(net)].pads) {
        if (places[static_cast<std::size_t>(pi)] != PadPlace::OnBoard) continue;
        const Pad& p = board.pads[static_cast<std::size_t>(pi)];
        if (p.ref == ref) continue;
        sum = sum + p.pos;
        ++count;
    }
    if (count == 0) return false;
    out = sum * (1.0 / static_cast<double>(count));
    return true;
}

// Compress consecutive duplicate or collinear points along an octilinear polyline while
// preserving endpoints.
std::vector<Vec2> compress_polyline(const std::vector<Vec2>& raw) {
    std::vector<Vec2> out;
    for (const Vec2& p : raw) {
        if (!out.empty() && dist2(out.back(), p) <= 1e-6) continue;
        if (out.size() >= 2) {
            const Vec2& a = out[out.size() - 2];
            const Vec2& b = out.back();
            const Vec2 ab = b - a;
            const Vec2 bc = p - b;
            const double cross_v = std::abs(ab.x * bc.y - ab.y * bc.x);
            const double dot_v = ab.x * bc.x + ab.y * bc.y;
            if (cross_v <= 1e-6 && dot_v >= 0.0) {
                out.back() = p;
                continue;
            }
        }
        out.push_back(p);
    }
    return out;
}

// Append every unit octilinear step from `a` to `b` (exclusive of `a`, inclusive of `b`).
void append_grid_steps(std::vector<std::pair<int, int>>& cells, std::pair<int, int> a, std::pair<int, int> b) {
    int x = a.first, y = a.second;
    while (x != b.first || y != b.second) {
        if (x < b.first) ++x;
        else if (x > b.first) --x;
        if (y < b.second) ++y;
        else if (y > b.second) --y;
        cells.push_back({x, y});
    }
}

// Build a strictly octilinear grid-aligned path from `(sx, sy)` moving out in direction
// `side` (0=+X, 1=-X, 2=+Y, 3=-Y) through corridor coordinate `corr_t` (transverse grid
// coord), jogging at longitudinal grid coord `jog_l` to final transverse exit `exit_t`,
// and ending at longitudinal grid coord `exit_l`.
bool build_octilinear_lane(const EscapeGridSpec& gr, int side, int sx, int sy, int corr_t, int jog_l, int exit_l,
                           int exit_t, std::vector<Vec2>& pts_out, std::vector<std::pair<int, int>>& cells_out) {
    pts_out.clear();
    cells_out.clear();
    if (!in_grid(gr, sx, sy)) return false;

    const bool horiz = (side == 0 || side == 1);
    const int dir = (side == 0 || side == 2) ? 1 : -1;

    // Work in local (longitudinal L, transverse T) grid coordinates where `dir` is +1 or -1.
    const int sL = horiz ? sx : sy;
    const int sT = horiz ? sy : sx;
    auto to_xy = [&](int L, int T) -> std::pair<int, int> { return horiz ? std::pair<int, int>{L, T} : std::pair<int, int>{T, L}; };

    // Ensure exit_l is strictly in the escape direction from sL (or at least non-retreating).
    if ((exit_l - sL) * dir <= 0) return false;

    std::vector<std::pair<int, int>> wp;
    wp.push_back({sL, sT});

    auto push_wp = [&](int L, int T) {
        if (wp.back().first == L && wp.back().second == T) return;
        wp.push_back({L, T});
    };

    // 1. Move from start transverse T to corridor transverse `corr_t` via a 45-degree step.
    int curL = sL, curT = sT;
    if (curT != corr_t) {
        const int dT = corr_t - curT;
        const int stepL = std::abs(dT);
        const int nextL = curL + dir * stepL;
        if ((exit_l - nextL) * dir < 0) return false;
        push_wp(nextL, corr_t);
        curL = nextL;
        curT = corr_t;
    }

    // 2. Advance along corridor to `jog_l` (clamped so we don't overshoot `exit_l` or retreat).
    const int dExitT = exit_t - curT;
    const int jogDiag = std::abs(dExitT);
    const int maxJogL = exit_l - dir * jogDiag;
    int effJogL = jog_l;
    if ((effJogL - curL) * dir < 0) effJogL = curL;
    if ((effJogL - maxJogL) * dir > 0) effJogL = maxJogL;
    if ((effJogL - curL) * dir < 0) {
        // Not enough longitudinal room for a pure 45-degree jog: step partway 45-deg then transverse.
        const int avail = std::abs(exit_l - curL);
        if (avail > 0) {
            const int signT = dExitT > 0 ? 1 : -1;
            const int diag = std::min(avail, jogDiag);
            push_wp(curL + dir * diag, curT + signT * diag);
            curL += dir * diag;
            curT += signT * diag;
        }
        if (curT != exit_t) {
            push_wp(curL, exit_t);
            curT = exit_t;
        }
        if (curL != exit_l) {
            push_wp(exit_l, exit_t);
            curL = exit_l;
        }
    } else {
        if (effJogL != curL) {
            push_wp(effJogL, curT);
            curL = effJogL;
        }
        if (curT != exit_t) {
            push_wp(curL + dir * jogDiag, exit_t);
            curL += dir * jogDiag;
            curT = exit_t;
        }
        if (curL != exit_l) {
            push_wp(exit_l, exit_t);
            curL = exit_l;
        }
    }

    if (wp.size() < 2) return false;

    // Validate bounds and expand grid cells + world coordinates.
    std::vector<Vec2> raw_pts;
    raw_pts.reserve(wp.size());
    for (std::size_t i = 0; i < wp.size(); ++i) {
        const auto xy = to_xy(wp[i].first, wp[i].second);
        if (!in_grid(gr, xy.first, xy.second)) return false;
        raw_pts.push_back(grid_center(gr, xy.first, xy.second));
        if (i == 0) {
            cells_out.push_back(xy);
        } else {
            const auto prev = to_xy(wp[i - 1].first, wp[i - 1].second);
            append_grid_steps(cells_out, prev, xy);
        }
    }
    pts_out = compress_polyline(raw_pts);
    return pts_out.size() >= 2 && cells_out.size() >= 2;
}

// Fast exact clearance ledger for committed escape lanes.
class LaneLedger {
public:
    LaneLedger(const Board& board, const RouterOptions& opt, const detail::StaticChecker& checker)
        : b_(board), opt_(opt), checker_(checker) {
        net_clr_.resize(b_.nets.size(), 0.0);
        for (std::size_t i = 0; i < b_.nets.size(); ++i) {
            net_clr_[i] = detail::net_clearance(b_, static_cast<int>(i), opt_);
            max_clr_ = std::max(max_clr_, net_clr_[i]);
        }
        max_reach_ = max_clr_ + opt_.hole_clearance_um + opt_.hole_to_hole_um;
    }

    std::size_t size() const { return lanes_.size(); }

    void rollback(std::size_t mark) {
        lanes_.resize(mark);
        cached_.resize(mark);
    }

    const std::vector<PlannedEscapeLane>& lanes() const { return lanes_; }
    std::vector<PlannedEscapeLane> take_lanes() { return std::move(lanes_); }

    bool check_candidate(const PlannedEscapeLane& c) const {
        const int nl = static_cast<int>(b_.layers.size());
        if (c.net < 0 || static_cast<std::size_t>(c.net) >= b_.nets.size()) return false;
        if (c.pad_layer < 0 || c.pad_layer >= nl) return false;
        if (c.escape_layer < 0 || c.escape_layer >= nl) return false;
        if (c.pad_stub.size() < 2) return false;
        if (c.has_via) {
            if (c.via_padstack < 0 || static_cast<std::size_t>(c.via_padstack) >= b_.vias.size()) return false;
            const ViaPadstack& vp = b_.vias[static_cast<std::size_t>(c.via_padstack)];
            const LayerSpan span = effective_via_span(b_, vp);
            if (!span.valid(nl) || !via_touches_layer(span, c.pad_layer) || !via_touches_layer(span, c.escape_layer))
                return false;
        } else {
            if (c.escape_layer != c.pad_layer) return false;
        }

        // Verify the stub's starting point lies on the pad's copper on `c.pad_layer`.
        if (c.pad_index >= 0 && static_cast<std::size_t>(c.pad_index) < b_.pads.size()) {
            const Pad& pad = b_.pads[static_cast<std::size_t>(c.pad_index)];
            bool start_on_pad = false;
            for (const auto& cs : pad.copper) {
                if ((cs.layer < 0 || cs.layer == c.pad_layer) && point_in_shape(c.pad_stub.front(), cs.shape)) {
                    start_on_pad = true;
                    break;
                }
            }
            if (!start_on_pad) return false;
        }

        // 1. Exact static checks against board pads, keepouts, edge, cutouts, existing copper.
        for (std::size_t i = 0; i + 1 < c.pad_stub.size(); ++i) {
            const Shape seg = Shape::capsule(c.pad_stub[i], c.pad_stub[i + 1], c.width * 0.5);
            if (!checker_.clear(c.net, c.pad_layer, false, seg, 0.0)) return false;
        }
        if (c.has_via) {
            const Shape via_s = Shape::circle(c.via_pos, c.via_dia * 0.5);
            if (!checker_.clear(c.net, -1, true, via_s, c.via_drill)) return false;
        }
        for (std::size_t i = 0; i + 1 < c.lane_pts.size(); ++i) {
            const Shape seg = Shape::capsule(c.lane_pts[i], c.lane_pts[i + 1], c.width * 0.5);
            if (!checker_.clear(c.net, c.escape_layer, false, seg, 0.0)) return false;
        }

        // 2. Exact clearance against every committed sibling escape lane.
        const Cached cand = make_cached(c);
        const double c_clr = net_clr_[static_cast<std::size_t>(c.net)];
        const double hc = opt_.hole_clearance_um;
        const double h2h = opt_.hole_to_hole_um;

        for (std::size_t idx = 0; idx < lanes_.size(); ++idx) {
            const PlannedEscapeLane& e = lanes_[idx];
            const Cached& ec = cached_[idx];
            const double inflate = std::max(c_clr, ec.clr) + std::max(hc, h2h) + 0.5 * (c.via_dia + e.via_dia) + 1.0;
            if (cand.bb.x1 + inflate < ec.bb.x0 || ec.bb.x1 + inflate < cand.bb.x0 ||
                cand.bb.y1 + inflate < ec.bb.y0 || ec.bb.y1 + inflate < cand.bb.y0)
                continue;

            // Hole-to-hole and same-net via overlap checks (apply even when e.net == c.net).
            if (c.has_via && e.has_via) {
                const double dv = dist2(c.via_pos, e.via_pos);
                if (too_close_dist(dv, 0.5 * (c.via_drill + e.via_drill) + h2h)) return false;
                if (e.net == c.net && too_close_dist(dv, 0.5 * (c.via_dia + e.via_dia))) return false;
            }
            if (e.net == c.net) continue;

            const double need = std::max(c_clr, ec.clr);
            if (c.has_via && e.has_via) {
                if (too_close_dist(dist_shape_shape(cand.via, ec.via), need) ||
                    too_close_dist(dist_point_shape(c.via_pos, ec.via), 0.5 * c.via_drill + hc) ||
                    too_close_dist(dist_point_shape(e.via_pos, cand.via), 0.5 * e.via_drill + hc))
                    return false;
            }

            auto segs_vs_via = [&](const std::vector<Shape>& segs, const Shape& via_s, Vec2 vpos, double vdrill) {
                for (const auto& s : segs)
                    if (too_close_dist(dist_shape_shape(s, via_s), need) ||
                        too_close_dist(dist_point_shape(vpos, s), 0.5 * vdrill + hc))
                        return false;
                return true;
            };
            auto segs_vs_segs = [&](const std::vector<Shape>& a, const std::vector<Shape>& b) {
                for (const auto& sa : a)
                    for (const auto& sb : b)
                        if (too_close_dist(dist_shape_shape(sa, sb), need)) return false;
                return true;
            };

            if (e.has_via) {
                if (!segs_vs_via(cand.stub_segs, ec.via, e.via_pos, e.via_drill)) return false;
                if (!segs_vs_via(cand.lane_segs, ec.via, e.via_pos, e.via_drill)) return false;
            }
            if (c.has_via) {
                if (!segs_vs_via(ec.stub_segs, cand.via, c.via_pos, c.via_drill)) return false;
                if (!segs_vs_via(ec.lane_segs, cand.via, c.via_pos, c.via_drill)) return false;
            }
            if (c.pad_layer == e.pad_layer && !segs_vs_segs(cand.stub_segs, ec.stub_segs)) return false;
            if (!ec.lane_segs.empty() && c.pad_layer == e.escape_layer && !segs_vs_segs(cand.stub_segs, ec.lane_segs))
                return false;
            if (!cand.lane_segs.empty() && c.escape_layer == e.pad_layer && !segs_vs_segs(cand.lane_segs, ec.stub_segs))
                return false;
            if (!cand.lane_segs.empty() && !ec.lane_segs.empty() && c.escape_layer == e.escape_layer &&
                !segs_vs_segs(cand.lane_segs, ec.lane_segs))
                return false;
        }
        return true;
    }

    bool try_commit(PlannedEscapeLane c) {
        if (!check_candidate(c)) return false;
        cached_.push_back(make_cached(c));
        lanes_.push_back(std::move(c));
        return true;
    }

    double net_clearance(int net) const { return net_clr_[static_cast<std::size_t>(net)]; }

private:
    struct Cached {
        Box bb;
        double clr = 0.0;
        Shape via;
        std::vector<Shape> stub_segs;
        std::vector<Shape> lane_segs;
    };

    Cached make_cached(const PlannedEscapeLane& c) const {
        Cached out;
        out.clr = net_clr_[static_cast<std::size_t>(c.net)];
        for (std::size_t i = 0; i + 1 < c.pad_stub.size(); ++i) {
            Shape s = Shape::capsule(c.pad_stub[i], c.pad_stub[i + 1], c.width * 0.5);
            out.bb.add(s.bbox());
            out.stub_segs.push_back(std::move(s));
        }
        if (c.has_via) {
            out.via = Shape::circle(c.via_pos, c.via_dia * 0.5);
            out.bb.add(out.via.bbox());
        }
        for (std::size_t i = 0; i + 1 < c.lane_pts.size(); ++i) {
            Shape s = Shape::capsule(c.lane_pts[i], c.lane_pts[i + 1], c.width * 0.5);
            out.bb.add(s.bbox());
            out.lane_segs.push_back(std::move(s));
        }
        return out;
    }

    const Board& b_;
    RouterOptions opt_;
    const detail::StaticChecker& checker_;
    std::vector<double> net_clr_;
    double max_clr_ = 0.0;
    double max_reach_ = 0.0;
    std::vector<PlannedEscapeLane> lanes_;
    std::vector<Cached> cached_;
};

// Cluster sorted 1D coordinates with a fixed tolerance, returning cluster centroids.
std::vector<double> cluster_1d(const std::vector<double>& vals, double tol) {
    if (vals.empty()) return {};
    std::vector<double> s = vals;
    std::sort(s.begin(), s.end());
    std::vector<double> out;
    double sum = s[0];
    int cnt = 1;
    double cur = s[0];
    for (std::size_t i = 1; i < s.size(); ++i) {
        if (s[i] - cur <= tol) {
            sum += s[i];
            ++cnt;
            cur = sum / static_cast<double>(cnt);
        } else {
            out.push_back(cur);
            sum = s[i];
            cnt = 1;
            cur = s[i];
        }
    }
    out.push_back(cur);
    return out;
}

bool axis_pitch_uniform(const std::vector<double>& coords, double& pitch_out) {
    pitch_out = 0.0;
    if (coords.size() < 2) return true;
    std::vector<double> diffs;
    diffs.reserve(coords.size() - 1);
    for (std::size_t i = 0; i + 1 < coords.size(); ++i) diffs.push_back(coords[i + 1] - coords[i]);
    std::vector<double> sorted = diffs;
    std::sort(sorted.begin(), sorted.end());
    const double med = median_sorted(sorted);
    if (med <= 1.0) return false;
    int unit_hits = 0;
    for (double d : diffs) {
        const bool is_1x = std::abs(d - med) <= 0.12 * med;
        const bool is_2x = std::abs(d - 2.0 * med) <= 0.12 * med;
        if (!is_1x && !is_2x) return false;
        if (is_1x) ++unit_hits;
    }
    if (unit_hits * 5 < static_cast<int>(diffs.size()) * 4) return false;  // >= 80% unit steps
    pitch_out = med;
    return true;
}

struct GridPad {
    int pad_index = -1;
    int net = -1;
    int net_pad_k = -1;
    int col = 0;
    int row = 0;
    bool routable = false;
    bool is_tht = false;
    int pad_layer = -2;
    Vec2 pos;
    Vec2 anchor;
    double width = 0.0;
    double clearance = 0.0;
    int via_padstack = -1;
};

struct DetectedRegion {
    std::string ref;
    EscapeRegionKind kind = EscapeRegionKind::IrregularSkipped;
    std::string skip_reason;
    int rows = 0;
    int cols = 0;
    double pitch_x = 0.0;
    double pitch_y = 0.0;
    int dominant_pad_layer = 0;
    bool dominant_tht = false;
    Box copper_bb;
    std::vector<double> xs, ys;
    std::vector<GridPad> pads;
    int pads_routable = 0;
};

DetectedRegion analyze_component(const Board& board, const RouterOptions& opt, const std::vector<PadPlace>& places,
                                 const std::vector<uint8_t>& net_routable, const std::string& ref,
                                 const std::vector<int>& pad_ids) {
    DetectedRegion reg;
    reg.ref = ref;
    const int nl = static_cast<int>(board.layers.size());

    // Minimum pairwise spacing between distinct pad centers.
    double nn_min = 1e300;
    for (std::size_t i = 0; i < pad_ids.size(); ++i) {
        const Vec2 pi = board.pads[static_cast<std::size_t>(pad_ids[i])].pos;
        double best = 1e300;
        for (std::size_t j = 0; j < pad_ids.size(); ++j) {
            if (i == j) continue;
            const double d = dist2(pi, board.pads[static_cast<std::size_t>(pad_ids[j])].pos);
            if (d > 1.0 && d < best) best = d;
        }
        if (best < nn_min) nn_min = best;
    }
    if (nn_min > 1e299) {
        reg.skip_reason = "degenerate_pads";
        return reg;
    }

    const double tol = std::clamp(0.15 * nn_min, 10.0, 50.0);
    std::vector<double> raw_x, raw_y;
    raw_x.reserve(pad_ids.size());
    raw_y.reserve(pad_ids.size());
    Box pos_bb;
    for (int pi : pad_ids) {
        const Pad& p = board.pads[static_cast<std::size_t>(pi)];
        raw_x.push_back(p.pos.x);
        raw_y.push_back(p.pos.y);
        pos_bb.add(p.pos);
        reg.copper_bb.add(p.pos);
        for (const auto& cs : p.copper) reg.copper_bb.add(cs.shape.bbox());
    }
    reg.xs = cluster_1d(raw_x, tol);
    reg.ys = cluster_1d(raw_y, tol);
    reg.cols = static_cast<int>(reg.xs.size());
    reg.rows = static_cast<int>(reg.ys.size());

    // Detect 4-sided hollow packages (e.g. QFPs, whose corner standoff exceeds pin pitch)
    // before pitch-uniformity filtering so they report "hollow_package" cleanly.
    const double pw = pos_bb.x1 - pos_bb.x0;
    const double ph = pos_bb.y1 - pos_bb.y0;
    if (pw > 1e-6 && ph > 1e-6 && pad_ids.size() >= 12) {
        const Vec2 mid{0.5 * (pos_bb.x0 + pos_bb.x1), 0.5 * (pos_bb.y0 + pos_bb.y1)};
        const Box core{mid.x - 0.25 * pw, mid.y - 0.25 * ph, mid.x + 0.25 * pw, mid.y + 0.25 * ph};
        bool hollow = true;
        int side_mid[4] = {0, 0, 0, 0};
        for (int pi : pad_ids) {
            const Pad& pad = board.pads[static_cast<std::size_t>(pi)];
            for (const auto& c : pad.copper) {
                const Box cb = c.shape.bbox();
                if (cb.x1 >= core.x0 && cb.x0 <= core.x1 && cb.y1 >= core.y0 && cb.y0 <= core.y1) {
                    hollow = false;
                    break;
                }
            }
            if (!hollow) break;
            const Vec2 v = pad.pos - mid;
            if (v.x > 0.25 * pw && std::abs(v.y) <= 0.35 * ph) ++side_mid[0];
            else if (v.x < -0.25 * pw && std::abs(v.y) <= 0.35 * ph) ++side_mid[1];
            else if (v.y > 0.25 * ph && std::abs(v.x) <= 0.35 * pw) ++side_mid[2];
            else if (v.y < -0.25 * ph && std::abs(v.x) <= 0.35 * pw) ++side_mid[3];
        }
        if (hollow && side_mid[0] >= 3 && side_mid[1] >= 3 && side_mid[2] >= 3 && side_mid[3] >= 3) {
            reg.skip_reason = "hollow_package";
            return reg;
        }
    }

    if (!axis_pitch_uniform(reg.xs, reg.pitch_x) || !axis_pitch_uniform(reg.ys, reg.pitch_y)) {
        reg.skip_reason = "irregular_pitch";
        return reg;
    }

    // Map each pad to its unique (col, row) cell.
    auto nearest_idx = [](const std::vector<double>& c, double v) {
        int best = 0;
        double bd = std::abs(v - c[0]);
        for (std::size_t i = 1; i < c.size(); ++i) {
            const double d = std::abs(v - c[i]);
            if (d < bd) {
                bd = d;
                best = static_cast<int>(i);
            }
        }
        return std::pair<int, double>{best, bd};
    };

    const double max_jitter = std::max(tol, 0.10 * std::max(reg.pitch_x, reg.pitch_y));
    std::set<std::pair<int, int>> occupied;
    std::map<int, int> layer_hist;
    int tht_count = 0;
    int interior_pads = 0;

    for (int pi : pad_ids) {
        const Pad& pad = board.pads[static_cast<std::size_t>(pi)];
        const auto [col, err_x] = nearest_idx(reg.xs, pad.pos.x);
        const auto [row, err_y] = nearest_idx(reg.ys, pad.pos.y);
        if (err_x > max_jitter || err_y > max_jitter) {
            reg.skip_reason = "irregular_pitch";
            return reg;
        }
        if (!occupied.insert({col, row}).second) {
            reg.skip_reason = "overlapping_grid_cells";
            return reg;
        }
        if (col > 0 && col < reg.cols - 1 && row > 0 && row < reg.rows - 1) ++interior_pads;

        GridPad gp;
        gp.pad_index = pi;
        gp.net = pad.net;
        gp.col = col;
        gp.row = row;
        gp.pos = pad.pos;
        const PadLayerInfo li = classify_pad_layers(pad, nl);
        gp.is_tht = li.is_tht;
        gp.pad_layer = li.single_layer;
        if (li.is_tht) ++tht_count;
        else if (li.single_layer >= 0) ++layer_hist[li.single_layer];

        const bool has_anchor = find_pad_anchor_on_layer(pad, gp.is_tht ? -1 : gp.pad_layer, gp.anchor);
        if (has_anchor && pad.net >= 0 && static_cast<std::size_t>(pad.net) < board.nets.size() &&
            net_routable[static_cast<std::size_t>(pad.net)] != 0 &&
            places[static_cast<std::size_t>(pi)] == PadPlace::OnBoard &&
            (gp.is_tht || gp.pad_layer >= 0)) {
            const Net& bn = board.nets[static_cast<std::size_t>(pad.net)];
            for (std::size_t k = 0; k < bn.pads.size(); ++k)
                if (bn.pads[k] == pi) {
                    gp.net_pad_k = static_cast<int>(k);
                    break;
                }
            if (gp.net_pad_k >= 0) {
                gp.routable = true;
                gp.width = bn.width > 0.0 ? bn.width : board.default_width;
                gp.clearance = detail::net_clearance(board, pad.net, opt);
                gp.via_padstack = bn.via;
                ++reg.pads_routable;
            }
        }
        reg.pads.push_back(gp);
    }

    if (tht_count * 2 >= static_cast<int>(reg.pads.size())) {
        reg.dominant_tht = true;
    } else {
        int best_l = 0, best_c = -1;
        for (const auto& [l, c] : layer_hist) {
            if (c > best_c) {
                best_c = c;
                best_l = l;
            }
        }
        reg.dominant_pad_layer = best_l;
    }

    const int major = std::max(reg.rows, reg.cols);
    const int minor = std::min(reg.rows, reg.cols);
    const double fill = static_cast<double>(reg.pads.size()) / static_cast<double>(reg.rows * reg.cols);

    // 1. Regular 1D/2D multi-row connector or backplane bus header.
    const bool is_connector_shape =
        major >= 4 && minor >= 1 && minor <= 6 && (minor <= 3 || major >= 2 * minor) && fill >= 0.75 - 1e-9;
    bool connector_pitch_ok = true;
    if (is_connector_shape && minor >= 2) {
        const double p_maj = (reg.rows >= reg.cols) ? reg.pitch_y : reg.pitch_x;
        const double p_min = (reg.rows >= reg.cols) ? reg.pitch_x : reg.pitch_y;
        if (p_min < 0.25 * p_maj || p_min > 6.0 * p_maj) connector_pitch_ok = false;
    }
    if (is_connector_shape && connector_pitch_ok) {
        if (reg.pads_routable < 4) {
            reg.skip_reason = "too_few_routable";
            return reg;
        }
        reg.kind = EscapeRegionKind::ConnectorBus;
        return reg;
    }

    // 2. Regular 2D BGA pin array (requires interior balls to distinguish from hollow QFPs).
    const bool is_bga_shape = reg.rows >= 4 && reg.cols >= 4 && interior_pads >= 4 && fill >= 0.45 - 1e-9 &&
                              !reg.dominant_tht &&
                              std::abs(reg.pitch_x - reg.pitch_y) <= 0.35 * std::max(reg.pitch_x, reg.pitch_y);
    if (is_bga_shape) {
        int smd_same_layer = 0;
        for (const auto& gp : reg.pads)
            if (!gp.is_tht && gp.pad_layer == reg.dominant_pad_layer) ++smd_same_layer;
        if (smd_same_layer * 10 < static_cast<int>(reg.pads.size()) * 9) {
            reg.skip_reason = "mixed_pad_layers";
            return reg;
        }
        if (reg.pads_routable < 4) {
            reg.skip_reason = "too_few_routable";
            return reg;
        }
        reg.kind = EscapeRegionKind::BgaArray;
        return reg;
    }

    if (reg.rows >= 4 && reg.cols >= 4 && interior_pads == 0) {
        reg.skip_reason = "hollow_package";
    } else if (fill < 0.45) {
        reg.skip_reason = "non_uniform_grid";
    } else {
        reg.skip_reason = "irregular_geometry";
    }
    return reg;
}

// Compute channel pitch in grid cells and micrometres for a region's routable pads.
// Returns false if the required channel pitch exceeds the grid's interior span or overflows.
bool compute_channel_pitch(const DetectedRegion& reg, const EscapeGridSpec& gr, int& steps_out, double& um_out) {
    double max_pitch = 0.0;
    for (const auto& gp : reg.pads)
        if (gp.routable) max_pitch = std::max(max_pitch, gp.width + gp.clearance);
    if (!(max_pitch > 0.0)) max_pitch = gr.g;
    if (!std::isfinite(max_pitch) || !(gr.g > 0.0)) return false;
    const double raw_steps = std::ceil(max_pitch / gr.g);
    const int64_t max_dim = static_cast<int64_t>(std::max(gr.nx, gr.ny));
    if (!std::isfinite(raw_steps) || raw_steps >= static_cast<double>(max_dim)) return false;
    steps_out = std::max(1, static_cast<int>(raw_steps));
    um_out = static_cast<double>(steps_out) * gr.g;
    return true;
}

// Check whether a via padstack's effective span permits transitioning between `l_a` and `l_b`.
bool via_allows(const Board& board, int via_idx, int l_a, int l_b) {
    const int nl = static_cast<int>(board.layers.size());
    if (l_a < 0 || l_a >= nl || l_b < 0 || l_b >= nl) return false;
    if (via_idx < 0 || static_cast<std::size_t>(via_idx) >= board.vias.size()) return false;
    const ViaPadstack& vp = board.vias[static_cast<std::size_t>(via_idx)];
    const LayerSpan span = effective_via_span(board, vp);
    return span.valid(nl) && via_touches_layer(span, l_a) && via_touches_layer(span, l_b);
}

// Direction vector for side 0..3 (+X, -X, +Y, -Y).
std::pair<int, int> side_dir(int side) {
    switch (side) {
        case 0: return {1, 0};
        case 1: return {-1, 0};
        case 2: return {0, 1};
        default: return {0, -1};
    }
}

// Evaluate total length of a slice of committed lanes for tie-breaking topology candidates.
double total_lane_length(const std::vector<PlannedEscapeLane>& lanes, std::size_t from) {
    double len = 0.0;
    for (std::size_t i = from; i < lanes.size(); ++i) {
        const auto& l = lanes[i];
        for (std::size_t k = 0; k + 1 < l.pad_stub.size(); ++k) len += dist2(l.pad_stub[k], l.pad_stub[k + 1]);
        for (std::size_t k = 0; k + 1 < l.lane_pts.size(); ++k) len += dist2(l.lane_pts[k], l.lane_pts[k + 1]);
    }
    return len;
}

// One routable pad's pre-escape geometric exit record, used to compute `bus_inversions_before`
// and `bus_inversions_after` over the EXACT SAME pad population (unescaped pads remain at their
// original raw coordinate so failed escapes can never artificially reduce inversion counts).
struct PopPad {
    int pad_index = -1;
    int side = 0;
    int tie_rank = 0;  // ring or depth
    double raw_t = 0.0;
    double target_t = 0.0;
};

int count_population_inversions(const std::vector<PopPad>& pop, const std::vector<PlannedEscapeLane>& lanes,
                                std::size_t from) {
    std::map<int, const PlannedEscapeLane*> committed;
    for (std::size_t i = from; i < lanes.size(); ++i) committed[lanes[i].pad_index] = &lanes[i];

    int total = 0;
    for (int side = 0; side < 4; ++side) {
        struct ExitItem {
            int64_t exit_nm = 0;
            int tie_rank = 0;
            int layer = 0;
            int pad_index = 0;
            double target_t = 0.0;
        };
        std::vector<ExitItem> items;
        const bool horiz = (side == 0 || side == 1);
        for (const auto& pp : pop) {
            if (pp.side != side) continue;
            auto it = committed.find(pp.pad_index);
            if (it != committed.end()) {
                const PlannedEscapeLane& l = *it->second;
                const double et = horiz ? l.exit_pos.y : l.exit_pos.x;
                items.push_back({quantize_nm(et), pp.tie_rank, l.escape_layer, pp.pad_index, pp.target_t});
            } else {
                items.push_back({quantize_nm(pp.raw_t), pp.tie_rank, -1, pp.pad_index, pp.target_t});
            }
        }
        std::stable_sort(items.begin(), items.end(), [](const ExitItem& a, const ExitItem& b) {
            return std::tie(a.exit_nm, a.tie_rank, a.layer, a.pad_index) <
                   std::tie(b.exit_nm, b.tie_rank, b.layer, b.pad_index);
        });
        std::vector<double> keys;
        keys.reserve(items.size());
        for (const auto& it : items) keys.push_back(it.target_t);
        total += count_bus_inversions(keys);
    }
    return total;
}

// Build a same-layer escape lane (0 vias) from a pad anchor on `escape_layer` to an ordered boundary exit.
bool build_same_layer_candidate(const Board& board, const GridPad& gp, const std::string& ref, const EscapeGridSpec& gr,
                                int escape_layer, int side, int ring, int lane_order, double target_coord, int corr_t,
                                int jog_l, int exit_l, int exit_t, PlannedEscapeLane& out) {
    if (escape_layer < 0 || escape_layer >= static_cast<int>(board.layers.size())) return false;
    Vec2 anchor;
    if (!find_pad_anchor_on_layer(board.pads[static_cast<std::size_t>(gp.pad_index)], escape_layer, anchor))
        return false;
    const int px = to_gx(gr, anchor.x);
    const int py = to_gy(gr, anchor.y);
    std::vector<Vec2> lane_pts;
    std::vector<std::pair<int, int>> lane_cells;
    if (!build_octilinear_lane(gr, side, px, py, corr_t, jog_l, exit_l, exit_t, lane_pts, lane_cells)) return false;

    std::vector<Vec2> stub;
    stub.reserve(lane_pts.size() + 1);
    stub.push_back(anchor);
    for (const Vec2& p : lane_pts) stub.push_back(p);
    stub = compress_polyline(stub);
    if (stub.size() < 2) return false;

    out = PlannedEscapeLane{};
    out.net = gp.net;
    out.pad_index = gp.pad_index;
    out.net_pad_k = gp.net_pad_k;
    out.part_ref = ref;
    out.pad_layer = escape_layer;
    out.escape_layer = escape_layer;
    out.via_padstack = -1;
    out.has_via = false;
    out.pad_anchor = anchor;
    out.via_pos = stub.back();
    out.exit_pos = stub.back();
    out.pad_stub = std::move(stub);
    // Drop the starting cell if it sits inside the pad's own cell, keeping every cell out to exit.
    if (lane_cells.size() >= 2) {
        out.stub_cells.assign(lane_cells.begin() + 1, lane_cells.end());
    } else {
        out.stub_cells = lane_cells;
    }
    out.width = gp.width;
    out.side = side;
    out.ring = ring;
    out.lane_order = lane_order;
    out.target_coord = target_coord;
    return true;
}

// Build a dogbone-via + directional escape lane candidate.
bool build_via_lane_candidate(const Board& board, const GridPad& gp, const std::string& ref, const EscapeGridSpec& gr,
                              int escape_layer, int side, int ring, int lane_order, double target_coord, int vx, int vy,
                              int corr_t, int jog_l, int exit_l, int exit_t, PlannedEscapeLane& out) {
    if (!in_grid(gr, vx, vy)) return false;
    if (gp.pad_layer < 0 || escape_layer < 0) return false;
    if (!via_allows(board, gp.via_padstack, gp.pad_layer, escape_layer)) return false;
    Vec2 anchor;
    if (!find_pad_anchor_on_layer(board.pads[static_cast<std::size_t>(gp.pad_index)], gp.pad_layer, anchor))
        return false;
    const ViaPadstack& vp = board.vias[static_cast<std::size_t>(gp.via_padstack)];
    const Vec2 vpos = grid_center(gr, vx, vy);
    if (dist2(anchor, vpos) <= 1e-6) return false;

    std::vector<Vec2> lane_pts;
    std::vector<std::pair<int, int>> lane_cells;
    if (!build_octilinear_lane(gr, side, vx, vy, corr_t, jog_l, exit_l, exit_t, lane_pts, lane_cells)) return false;

    out = PlannedEscapeLane{};
    out.net = gp.net;
    out.pad_index = gp.pad_index;
    out.net_pad_k = gp.net_pad_k;
    out.part_ref = ref;
    out.pad_layer = gp.pad_layer;
    out.escape_layer = escape_layer;
    out.via_padstack = gp.via_padstack;
    out.has_via = true;
    out.pad_anchor = anchor;
    out.via_pos = vpos;
    out.exit_pos = lane_pts.back();
    out.pad_stub = {anchor, vpos};
    out.stub_cells = {{vx, vy}};
    out.lane_pts = std::move(lane_pts);
    out.lane_cells = std::move(lane_cells);
    out.width = gp.width;
    out.via_dia = vp.diameter;
    out.via_drill = vp.drill;
    out.side = side;
    out.ring = ring;
    out.lane_order = lane_order;
    out.target_coord = target_coord;
    return true;
}

// Plan a regular 2D BGA array region: quadrant-symmetric dogbones, 0-via outer ring escapes,
// directional inner-layer corridors, and optional topology-first ordered exits.
void plan_bga_region(const Board& board, const EscapeGridSpec& gr, const std::vector<PadPlace>& places,
                     const DetectedRegion& reg, const EscapeLaneConfig& cfg, LaneLedger& ledger,
                     EscapeLaneRegionReport& rrep) {
    int ch_steps = 1;
    double ch_um = 0.0;
    if (!compute_channel_pitch(reg, gr, ch_steps, ch_um)) {
        rrep.skip_reason = "channel_pitch_exceeds_grid";
        return;
    }
    rrep.channel_pitch_um = ch_um;

    const double cx = 0.5 * (reg.xs.front() + reg.xs.back());
    const double cy = 0.5 * (reg.ys.front() + reg.ys.back());
    const double half_w = std::max(1.0, 0.5 * (reg.xs.back() - reg.xs.front()));
    const double half_h = std::max(1.0, 0.5 * (reg.ys.back() - reg.ys.front()));

    // Boundary longitudinal coordinates just outside the BGA copper bounding box.
    double max_pad_margin = 0.0;
    for (const auto& gp : reg.pads)
        if (gp.routable) max_pad_margin = std::max(max_pad_margin, gp.width * 0.5 + gp.clearance);
    const double out_pad = std::max(max_pad_margin + 2.0 * gr.g, 0.75 * std::max(reg.pitch_x, reg.pitch_y));

    const int bnd_l[4] = {
        to_gx(gr, reg.copper_bb.x1 + out_pad),
        to_gx(gr, reg.copper_bb.x0 - out_pad),
        to_gy(gr, reg.copper_bb.y1 + out_pad),
        to_gy(gr, reg.copper_bb.y0 - out_pad),
    };

    struct BgaTask {
        const GridPad* gp = nullptr;
        int side = 0;
        int ring = 0;
        double raw_t = 0.0;
        double target_t = 0.0;
        int sx = 1, sy = 1;  // quadrant-symmetric dogbone signs
    };

    std::array<std::vector<BgaTask>, 4> by_side;
    std::vector<PopPad> pop;
    for (const auto& gp : reg.pads) {
        if (!gp.routable) continue;
        const int ring = std::min({gp.col, reg.cols - 1 - gp.col, gp.row, reg.rows - 1 - gp.row});
        const double nx = (gp.pos.x - cx) / half_w;
        const double ny = (gp.pos.y - cy) / half_h;
        int side = 0;
        if (std::abs(nx) >= std::abs(ny)) side = (nx >= 0.0) ? 0 : 1;
        else side = (ny >= 0.0) ? 2 : 3;

        const bool horiz = (side == 0 || side == 1);
        const double raw_t = horiz ? gp.pos.y : gp.pos.x;
        Vec2 rem;
        double target_t = raw_t;
        if (remote_net_centroid(board, places, gp.net, reg.ref, rem)) target_t = horiz ? rem.y : rem.x;
        const int sx = (gp.pos.x >= cx - 1e-6) ? 1 : -1;
        const int sy = (gp.pos.y >= cy - 1e-6) ? 1 : -1;
        by_side[static_cast<std::size_t>(side)].push_back({&gp, side, ring, raw_t, target_t, sx, sy});
        pop.push_back({gp.pad_index, side, ring, raw_t, target_t});
    }

    // Measure raw bus inversions over the full routable pad population before ordering.
    const std::size_t region_mark = ledger.size();
    rrep.bus_inversions_before = count_population_inversions(pop, ledger.lanes(), region_mark);

    // Helper: embed all 4 quadrants under either direct exits or ordered boundary fan-outs.
    auto run_bga_arm = [&](bool ordered_exits) {
        const int64_t ch64 = static_cast<int64_t>(ch_steps);
        for (int side = 0; side < 4; ++side) {
            auto tasks = by_side[static_cast<std::size_t>(side)];
            if (tasks.empty()) continue;
            const auto [dx, dy] = side_dir(side);
            const bool horiz = (side == 0 || side == 1);
            const int dir = horiz ? dx : dy;
            const int dim_l = horiz ? gr.nx : gr.ny;
            const int dim_t = horiz ? gr.ny : gr.nx;
            if (ch64 >= static_cast<int64_t>(dim_t) - 1 || ch64 >= static_cast<int64_t>(dim_l) - 1) continue;
            const std::vector<int> pref_layers = preferred_signal_layers(board, dx, dy);
            if (pref_layers.empty()) continue;

            // Process outer ring first (ring 0), then inner rings (ring 1, 2, ...).
            std::stable_sort(tasks.begin(), tasks.end(), [](const BgaTask& a, const BgaTask& b) {
                return std::make_tuple(a.ring, quantize_nm(a.raw_t), a.gp->pad_index) <
                       std::make_tuple(b.ring, quantize_nm(b.raw_t), b.gp->pad_index);
            });

            // Precompute global ordered exit slots along this side when topology-first ordering is enabled.
            std::map<int, int> ordered_slot_t;
            std::map<int, int> ordered_rank;
            if (ordered_exits) {
                auto by_target = tasks;
                std::stable_sort(by_target.begin(), by_target.end(), [](const BgaTask& a, const BgaTask& b) {
                    return std::make_tuple(quantize_nm(a.target_t), quantize_nm(a.raw_t), a.gp->pad_index) <
                           std::make_tuple(quantize_nm(b.target_t), quantize_nm(b.raw_t), b.gp->pad_index);
                });
                const int64_t n = static_cast<int64_t>(by_target.size());
                const double center_t = horiz ? cy : cx;
                const int64_t center_g = horiz ? to_gy(gr, center_t) : to_gx(gr, center_t);
                const int64_t start_g = center_g - ((n - 1) * ch64) / 2;
                for (int64_t i = 0; i < n; ++i) {
                    const int slot = safe_clamp_interior(start_g + i * ch64, dim_t);
                    ordered_slot_t[by_target[static_cast<std::size_t>(i)].gp->pad_index] = slot;
                    ordered_rank[by_target[static_cast<std::size_t>(i)].gp->pad_index] = static_cast<int>(i);
                }
            }

            // Compute extra longitudinal reach for ordered fan-out jogs outside the BGA perimeter.
            const int64_t extra_jog =
                ordered_exits ? std::min<int64_t>(static_cast<int64_t>(tasks.size()) * ch64, 24 * ch64) : 0;
            const int outer_l = safe_clamp_interior(static_cast<int64_t>(bnd_l[side]) + dir * extra_jog, dim_l);

            for (std::size_t ti = 0; ti < tasks.size(); ++ti) {
                const BgaTask& task = tasks[ti];
                const GridPad& gp = *task.gp;
                const int corr_base = horiz ? to_gy(gr, gp.pos.y) : to_gx(gr, gp.pos.x);
                const int want_exit_t = ordered_exits ? ordered_slot_t[gp.pad_index] : corr_base;
                const int rank = ordered_exits ? ordered_rank[gp.pad_index] : static_cast<int>(ti);

                // Step 1: For ring 0 (outer perimeter), prefer a 0-via straight escape on a valid
                // pad copper layer (gp.pad_layer for SMD, dominant/preferred layer for THT).
                // Every lane on a side reaches the same exit plane `outer_l` so no fallback lane
                // stops short behind a sibling lane's jog.
                bool placed = false;
                if (task.ring == 0) {
                    std::vector<int> zero_via_layers;
                    if (gp.is_tht) {
                        zero_via_layers = pref_layers;
                    } else if (gp.pad_layer >= 0) {
                        zero_via_layers.push_back(gp.pad_layer);
                    }
                    const int try_exits[2][2] = {
                        {outer_l, want_exit_t},
                        {outer_l, corr_base},
                    };
                    const int n_try = ordered_exits ? 2 : 1;
                    const int jog_l = safe_clamp_interior(static_cast<int64_t>(bnd_l[side]) + dir * ch64, dim_l);
                    for (int zl : zero_via_layers) {
                        for (int k = 0; k < n_try && !placed; ++k) {
                            const int ex_l = try_exits[k][0];
                            const int ex_t = try_exits[k][1];
                            PlannedEscapeLane cand;
                            if (build_same_layer_candidate(board, gp, reg.ref, gr, zl, side, task.ring, rank,
                                                           task.target_t, corr_base, jog_l, ex_l, ex_t, cand) &&
                                ledger.try_commit(std::move(cand))) {
                                placed = true;
                            }
                        }
                        if (placed) break;
                    }
                }
                if (placed) continue;

                // Step 2: For a THT interior pad (rare mixed SMD/THT array), try 0-via launch on
                // preferred signal layers directly before skipping dogbone vias.
                if (gp.is_tht) {
                    const int jog_l = safe_clamp_interior(
                        static_cast<int64_t>(bnd_l[side]) + dir * (static_cast<int64_t>(task.ring) * ch64), dim_l);
                    for (int el : pref_layers) {
                        PlannedEscapeLane cand;
                        if (build_same_layer_candidate(board, gp, reg.ref, gr, el, side, task.ring, rank,
                                                       task.target_t, corr_base, jog_l, outer_l, want_exit_t, cand) &&
                            ledger.try_commit(std::move(cand))) {
                            placed = true;
                            break;
                        }
                    }
                    continue;
                }

                // Step 3: Dogbone via + directional escape lane on a preferred signal layer != pad_layer.
                if (gp.pad_layer < 0 || gp.via_padstack < 0) continue;

                // Candidate escape layers: inner/other signal layers first, rotated by ring depth.
                std::vector<int> esc_layers;
                for (int l : pref_layers)
                    if (l != gp.pad_layer && via_allows(board, gp.via_padstack, gp.pad_layer, l))
                        esc_layers.push_back(l);
                if (esc_layers.empty()) continue;

                // Rotate layer preference by ring depth so consecutive rings naturally spread across layers.
                const std::size_t rot = static_cast<std::size_t>(std::max(0, task.ring - 1)) % esc_layers.size();
                std::rotate(esc_layers.begin(), esc_layers.begin() + static_cast<std::ptrdiff_t>(rot),
                            esc_layers.end());

                // Build candidate dogbone via grid positions: quadrant-symmetric midpoint first,
                // with small local grid adjustments to handle off-grid BGA origins.
                const std::array<std::pair<int, int>, 4> quad_signs = {{
                    {task.sx, task.sy},
                    {task.sx, -task.sy},
                    {-task.sx, task.sy},
                    {-task.sx, -task.sy},
                }};
                constexpr int kSnapOff[][2] = {
                    {0, 0}, {1, 0}, {-1, 0}, {0, 1}, {0, -1}, {1, 1}, {-1, 1}, {1, -1}, {-1, -1},
                };

                // Corridor lateral offsets (0 = exact centerline under balls, then +-channel pitch).
                const int64_t lat_offs[3] = {0, ch64, -ch64};
                const int jog_l = safe_clamp_interior(
                    static_cast<int64_t>(bnd_l[side]) + dir * (static_cast<int64_t>(task.ring) * ch64), dim_l);

                for (std::size_t qi = 0; qi < quad_signs.size() && !placed; ++qi) {
                    const double ideal_x = gp.pos.x + 0.5 * quad_signs[qi].first * reg.pitch_x;
                    const double ideal_y = gp.pos.y + 0.5 * quad_signs[qi].second * reg.pitch_y;
                    const int base_vx = to_gx(gr, ideal_x);
                    const int base_vy = to_gy(gr, ideal_y);

                    for (const auto& off : kSnapOff) {
                        if (placed) break;
                        const int vx = base_vx + off[0];
                        const int vy = base_vy + off[1];
                        if (!in_grid(gr, vx, vy)) continue;

                        for (int el : esc_layers) {
                            if (placed) break;
                            for (int64_t lat : lat_offs) {
                                if (placed) break;
                                const int64_t corr64 = static_cast<int64_t>(corr_base) + lat;
                                if (corr64 < 0 || corr64 >= dim_t) continue;
                                const int corr_t = static_cast<int>(corr64);
                                // Try ordered exit first (when enabled), then straight exit on the same plane `outer_l`.
                                const int try_exits[2][2] = {
                                    {outer_l, want_exit_t},
                                    {outer_l, corr_t},
                                };
                                const int n_try = ordered_exits ? 2 : 1;
                                for (int k = 0; k < n_try && !placed; ++k) {
                                    const int ex_l = try_exits[k][0];
                                    const int ex_t = try_exits[k][1];
                                    PlannedEscapeLane cand;
                                    if (build_via_lane_candidate(board, gp, reg.ref, gr, el, side, task.ring, rank,
                                                                 task.target_t, vx, vy, corr_t, jog_l, ex_l, ex_t,
                                                                 cand) &&
                                        ledger.try_commit(std::move(cand))) {
                                        placed = true;
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    };

    if (!cfg.topology_first) {
        run_bga_arm(false);
    } else {
        // Evaluate topology-first ordered arm vs direct arm and keep strictly better legal result.
        run_bga_arm(true);
        const std::vector<PlannedEscapeLane> ordered_lanes(
            ledger.lanes().begin() + static_cast<std::ptrdiff_t>(region_mark), ledger.lanes().end());
        const int ord_escaped = static_cast<int>(ordered_lanes.size());
        const int ord_inv = count_population_inversions(pop, ledger.lanes(), region_mark);
        int ord_vias = 0;
        for (const auto& l : ordered_lanes)
            if (l.has_via) ++ord_vias;
        const double ord_len = total_lane_length(ledger.lanes(), region_mark);

        ledger.rollback(region_mark);
        run_bga_arm(false);
        const int dir_escaped = static_cast<int>(ledger.lanes().size() - region_mark);
        const int dir_inv = count_population_inversions(pop, ledger.lanes(), region_mark);
        int dir_vias = 0;
        for (std::size_t i = region_mark; i < ledger.lanes().size(); ++i)
            if (ledger.lanes()[i].has_via) ++dir_vias;
        const double dir_len = total_lane_length(ledger.lanes(), region_mark);

        const bool ordered_wins =
            std::tie(ord_escaped, dir_inv, dir_vias, dir_len) > std::tie(dir_escaped, ord_inv, ord_vias, ord_len);
        if (ordered_wins) {
            ledger.rollback(region_mark);
            for (const auto& l : ordered_lanes) ledger.try_commit(l);
        }
    }

    rrep.bus_inversions_after = count_population_inversions(pop, ledger.lanes(), region_mark);
}

// Plan a regular 1D/2D connector or backplane bus header with directional layers and
// topology-first monotonic layer decomposition (patience sorting) + ordered bus exits.
void plan_connector_region(const Board& board, const EscapeGridSpec& gr, const std::vector<PadPlace>& places,
                           const DetectedRegion& reg, const EscapeLaneConfig& cfg, LaneLedger& ledger,
                           EscapeLaneRegionReport& rrep) {
    int ch_steps = 1;
    double ch_um = 0.0;
    if (!compute_channel_pitch(reg, gr, ch_steps, ch_um)) {
        rrep.skip_reason = "channel_pitch_exceeds_grid";
        return;
    }
    rrep.channel_pitch_um = ch_um;

    const bool vertical = (reg.rows >= reg.cols);  // vertical connector exits East (0) / West (1)
    const double cx = 0.5 * (reg.xs.front() + reg.xs.back());
    const double cy = 0.5 * (reg.ys.front() + reg.ys.back());

    struct ConnTask {
        const GridPad* gp = nullptr;
        int side = 0;
        int depth = 0;       // 0 = outermost column/row facing exit, 1+ = deeper inward
        double raw_t = 0.0;  // coordinate along connector major axis
        double target_t = 0.0;
    };

    // Determine preferred exit side per pad from remote centroid.
    int count_pos = 0, count_neg = 0;
    std::vector<std::pair<const GridPad*, int>> raw_sides;
    for (const auto& gp : reg.pads) {
        if (!gp.routable) continue;
        Vec2 rem;
        int pref = vertical ? 0 : 2;
        if (remote_net_centroid(board, places, gp.net, reg.ref, rem)) {
            if (vertical) pref = (rem.x >= cx) ? 0 : 1;
            else pref = (rem.y >= cy) ? 2 : 3;
        }
        if (pref == (vertical ? 0 : 2)) ++count_pos;
        else ++count_neg;
        raw_sides.push_back({&gp, pref});
    }

    const int total_r = count_pos + count_neg;
    const int pos_side = vertical ? 0 : 2;
    const int neg_side = vertical ? 1 : 3;
    const int dominant_side = (count_pos >= count_neg) ? pos_side : neg_side;
    const bool single_sided = (std::max(count_pos, count_neg) * 4 >= total_r * 3);

    std::array<std::vector<ConnTask>, 4> by_side;
    std::vector<PopPad> pop;
    for (const auto& [gp, pref] : raw_sides) {
        const int side = single_sided ? dominant_side : pref;
        int depth = 0;
        if (side == 0) depth = (reg.cols - 1) - gp->col;
        else if (side == 1) depth = gp->col;
        else if (side == 2) depth = (reg.rows - 1) - gp->row;
        else depth = gp->row;

        const bool horiz = (side == 0 || side == 1);
        const double raw_t = horiz ? gp->pos.y : gp->pos.x;
        Vec2 rem;
        double target_t = raw_t;
        if (remote_net_centroid(board, places, gp->net, reg.ref, rem)) target_t = horiz ? rem.y : rem.x;
        by_side[static_cast<std::size_t>(side)].push_back({gp, side, depth, raw_t, target_t});
        pop.push_back({gp->pad_index, side, depth, raw_t, target_t});
    }

    // Measure raw bus inversions over the full routable pad population before ordering.
    const std::size_t region_mark = ledger.size();
    rrep.bus_inversions_before = count_population_inversions(pop, ledger.lanes(), region_mark);

    double max_pad_margin = 0.0;
    for (const auto& gp : reg.pads)
        if (gp.routable) max_pad_margin = std::max(max_pad_margin, gp.width * 0.5 + gp.clearance);
    const double minor_pitch = vertical ? (reg.pitch_x > 0.0 ? reg.pitch_x : reg.pitch_y)
                                        : (reg.pitch_y > 0.0 ? reg.pitch_y : reg.pitch_x);
    const double out_pad = std::max(max_pad_margin + 2.0 * gr.g, 0.75 * minor_pitch);

    const int bnd_l[4] = {
        to_gx(gr, reg.copper_bb.x1 + out_pad),
        to_gx(gr, reg.copper_bb.x0 - out_pad),
        to_gy(gr, reg.copper_bb.y1 + out_pad),
        to_gy(gr, reg.copper_bb.y0 - out_pad),
    };

    auto run_connector_arm = [&](bool topology_first) {
        const int64_t ch64 = static_cast<int64_t>(ch_steps);
        for (int side = 0; side < 4; ++side) {
            auto tasks = by_side[static_cast<std::size_t>(side)];
            if (tasks.empty()) continue;

            const auto [dx, dy] = side_dir(side);
            const bool horiz = (side == 0 || side == 1);
            const int dir = horiz ? dx : dy;
            const int dim_l = horiz ? gr.nx : gr.ny;
            const int dim_t = horiz ? gr.ny : gr.nx;
            if (ch64 >= static_cast<int64_t>(dim_t) - 1 || ch64 >= static_cast<int64_t>(dim_l) - 1) continue;
            const std::vector<int> sig_layers = preferred_signal_layers(board, dx, dy);
            if (sig_layers.empty()) continue;

            // Sort tasks geometrically along the connector major axis (strictly transitive key).
            std::stable_sort(tasks.begin(), tasks.end(), [](const ConnTask& a, const ConnTask& b) {
                return std::make_tuple(quantize_nm(a.raw_t), a.depth, a.gp->pad_index) <
                       std::make_tuple(quantize_nm(b.raw_t), b.depth, b.gp->pad_index);
            });

            // Assign preferred target escape layer per task.
            std::vector<int> assigned_layer(tasks.size(), sig_layers.front());
            std::vector<int> exit_slot_t(tasks.size(), 0);
            std::vector<int> exit_rank(tasks.size(), 0);

            if (topology_first) {
                // Topology-first pass:
                // 1. Monotonic chain layer decomposition (Dilworth / patience sorting):
                //    reuse an active compatible chain (up to per-row track capacity) before
                //    opening an unused layer chain, preserving free signal layers for inverted
                //    bus rows while keeping SMD inner columns off pad_layer when alternatives exist.
                const double maj_p = vertical ? reg.pitch_y : reg.pitch_x;
                double max_via_d = 0.0, max_clr = 0.0;
                for (const auto& t : tasks) {
                    max_clr = std::max(max_clr, t.gp->clearance);
                    if (!t.gp->is_tht && t.gp->via_padstack >= 0 &&
                        static_cast<std::size_t>(t.gp->via_padstack) < board.vias.size())
                        max_via_d = std::max(max_via_d, board.vias[static_cast<std::size_t>(t.gp->via_padstack)].diameter);
                }
                const double clear_gap = (maj_p > 0.0 ? maj_p : ch_um) - max_via_d - max_clr;
                const int row_cap = std::max(1, static_cast<int>(std::floor(clear_gap / ch_um)));
                struct Chain {
                    int layer = 0;
                    int64_t last_target_nm = std::numeric_limits<int64_t>::min();
                    int same_target_cnt = 0;
                    int count = 0;
                };
                std::vector<Chain> chains;
                chains.reserve(sig_layers.size());
                for (int l : sig_layers) chains.push_back({l, std::numeric_limits<int64_t>::min(), 0, 0});

                for (std::size_t i = 0; i < tasks.size(); ++i) {
                    const GridPad& gp = *tasks[i].gp;
                    const int64_t target_nm = quantize_nm(tasks[i].target_t);
                    int best_ci = -1;
                    int best_tier = -1;
                    int64_t best_tail_nm = std::numeric_limits<int64_t>::min();
                    int best_cnt = std::numeric_limits<int>::max();
                    for (std::size_t ci = 0; ci < chains.size(); ++ci) {
                        const int l = chains[ci].layer;
                        if (!gp.is_tht && l != gp.pad_layer && !via_allows(board, gp.via_padstack, gp.pad_layer, l))
                            continue;
                        const bool smd_inner_on_pad = (!gp.is_tht && tasks[i].depth >= 1 && l == gp.pad_layer);
                        const bool empty = (chains[ci].count == 0);
                        const bool same_t = (!empty && chains[ci].last_target_nm == target_nm);
                        const bool strict_up = (!empty && chains[ci].last_target_nm < target_nm);
                        if (!empty && !strict_up && !(same_t && chains[ci].same_target_cnt < row_cap)) continue;

                        const bool zero_via_outer = (!gp.is_tht && tasks[i].depth == 0 && l == gp.pad_layer);
                        int tier = 1;
                        if (!smd_inner_on_pad) {
                            if (!empty) tier = zero_via_outer ? 5 : 4;
                            else tier = zero_via_outer ? 3 : 2;
                        }

                        bool better = false;
                        if (best_ci < 0 || tier > best_tier) {
                            better = true;
                        } else if (tier == best_tier) {
                            if (chains[ci].last_target_nm > best_tail_nm ||
                                (chains[ci].last_target_nm == best_tail_nm && chains[ci].count < best_cnt))
                                better = true;
                        }
                        if (better) {
                            best_ci = static_cast<int>(ci);
                            best_tier = tier;
                            best_tail_nm = chains[ci].last_target_nm;
                            best_cnt = chains[ci].count;
                        }
                    }
                    if (best_ci < 0) {
                        int min_cnt = std::numeric_limits<int>::max();
                        for (std::size_t ci = 0; ci < chains.size(); ++ci) {
                            const int l = chains[ci].layer;
                            if (!gp.is_tht && l != gp.pad_layer &&
                                !via_allows(board, gp.via_padstack, gp.pad_layer, l))
                                continue;
                            const bool smd_inner_on_pad = (!gp.is_tht && tasks[i].depth >= 1 && l == gp.pad_layer);
                            const int eff_cnt = chains[ci].count + (smd_inner_on_pad ? 1000 : 0);
                            if (eff_cnt < min_cnt) {
                                min_cnt = eff_cnt;
                                best_ci = static_cast<int>(ci);
                            }
                        }
                    }
                    if (best_ci < 0) best_ci = 0;
                    Chain& chosen = chains[static_cast<std::size_t>(best_ci)];
                    assigned_layer[i] = chosen.layer;
                    if (chosen.count > 0 && chosen.last_target_nm == target_nm) {
                        ++chosen.same_target_cnt;
                    } else {
                        chosen.last_target_nm = target_nm;
                        chosen.same_target_cnt = 1;
                    }
                    ++chosen.count;
                }

                // 2. Planar per-layer target-pulling exit slot allocation:
                //    On any single signal layer, exit slots MUST preserve `raw_t` order so sibling
                //    lanes on that layer never cross. Within that planar constraint, pull each lane
                //    as close as possible to its `target_t` (using alternating UP/DOWN bias across
                //    layers when a layer still contains an inverted pair).
                const int64_t max_t64 = static_cast<int64_t>(dim_t) - 2;
                std::map<int, std::vector<std::size_t>> by_layer;
                for (std::size_t i = 0; i < tasks.size(); ++i) by_layer[assigned_layer[i]].push_back(i);
                int layer_ord = 0;
                for (auto& [l, idxs] : by_layer) {
                    const bool bias_up = (layer_ord++ % 2 == 0);
                    std::stable_sort(idxs.begin(), idxs.end(), [&](std::size_t a, std::size_t b) {
                        return std::make_tuple(quantize_nm(tasks[a].raw_t), quantize_nm(tasks[a].target_t),
                                               tasks[a].gp->pad_index) <
                               std::make_tuple(quantize_nm(tasks[b].raw_t), quantize_nm(tasks[b].target_t),
                                               tasks[b].gp->pad_index);
                    });
                    const std::size_t m = idxs.size();
                    std::vector<int64_t> want(m, 0), base(m, 0), slots(m, 0);
                    for (std::size_t r = 0; r < m; ++r) {
                        want[r] = safe_clamp_interior(horiz ? to_gy(gr, tasks[idxs[r]].target_t)
                                                            : to_gx(gr, tasks[idxs[r]].target_t),
                                                      dim_t);
                        base[r] = safe_clamp_interior(horiz ? to_gy(gr, tasks[idxs[r]].raw_t)
                                                            : to_gx(gr, tasks[idxs[r]].raw_t),
                                                      dim_t);
                        slots[r] = want[r];
                    }
                    if (bias_up) {
                        for (std::size_t r = 0; r < m; ++r) {
                            if (r + 1 < m && want[r] > want[r + 1]) {
                                slots[r] = std::max(base[r], std::min(want[r], base[r + 1] - ch64));
                                slots[r + 1] = std::max(base[r + 1], slots[r] + ch64);
                                ++r;
                            }
                        }
                    } else {
                        for (std::size_t r = 0; r < m; ++r) {
                            if (r + 1 < m && want[r] > want[r + 1]) {
                                slots[r] = base[r];
                                slots[r + 1] = std::min(base[r + 1], std::max(want[r + 1], base[r] + ch64));
                                ++r;
                            }
                        }
                    }
                    for (std::size_t r = 1; r < m; ++r)
                        if (slots[r] < slots[r - 1] + ch64) slots[r] = slots[r - 1] + ch64;
                    if (!slots.empty() && slots.back() > max_t64) {
                        slots.back() = max_t64;
                        for (std::size_t r = m - 1; r > 0; --r)
                            if (slots[r - 1] > slots[r] - ch64)
                                slots[r - 1] = std::max<int64_t>(1, slots[r] - ch64);
                    }
                    for (std::size_t r = 0; r < m; ++r) {
                        exit_slot_t[idxs[r]] = safe_clamp_interior(slots[r], dim_t);
                        exit_rank[idxs[r]] = static_cast<int>(r);
                    }
                }
            } else {
                // Direct geometric arm: assign layers by row/column depth and exit straight in pin order.
                for (std::size_t i = 0; i < tasks.size(); ++i) {
                    const GridPad& gp = *tasks[i].gp;
                    if (!gp.is_tht && tasks[i].depth == 0) {
                        assigned_layer[i] = gp.pad_layer;
                    } else {
                        assigned_layer[i] = sig_layers[static_cast<std::size_t>(tasks[i].depth) % sig_layers.size()];
                    }
                    const int base_t = horiz ? to_gy(gr, gp.pos.y) : to_gx(gr, gp.pos.x);
                    exit_slot_t[i] = base_t;
                    exit_rank[i] = static_cast<int>(i);
                }
            }

            // Compute exit boundary longitudinal coord with room for ordered bus fan-out jogs.
            int64_t max_delta_t = 0;
            for (std::size_t i = 0; i < tasks.size(); ++i) {
                const int64_t base_t = horiz ? to_gy(gr, tasks[i].gp->pos.y) : to_gx(gr, tasks[i].gp->pos.x);
                max_delta_t = std::max(max_delta_t, std::abs(static_cast<int64_t>(exit_slot_t[i]) - base_t));
            }
            const int64_t fan_reach =
                topology_first ? std::min<int64_t>(max_delta_t + 3 * ch64, 32 * ch64) : ch64;
            const int exit_l = safe_clamp_interior(static_cast<int64_t>(bnd_l[side]) + dir * fan_reach, dim_l);

            // Embed tasks ordered by depth (outermost first) then geometric order.
            std::vector<std::size_t> embed_order(tasks.size());
            std::iota(embed_order.begin(), embed_order.end(), 0);
            std::stable_sort(embed_order.begin(), embed_order.end(), [&](std::size_t a, std::size_t b) {
                if (tasks[a].depth != tasks[b].depth) return tasks[a].depth < tasks[b].depth;
                return a < b;
            });

            // Mid-pitch transverse offset lets inner-column THT/SMD pads weave cleanly between outer pads.
            const double major_pitch_um = vertical ? reg.pitch_y : reg.pitch_x;
            const int64_t half_maj_steps =
                major_pitch_um > 0.0
                    ? std::clamp<int64_t>(detail::floor_to_cell(0.5 * major_pitch_um / gr.g + 0.5), ch64,
                                          static_cast<int64_t>(dim_t))
                    : ch64;

            // Track per-layer jog stagger so adjacent 45-degree jogs never pinch.
            std::map<int, int> layer_jog_count;

            for (std::size_t idx : embed_order) {
                const ConnTask& task = tasks[idx];
                const GridPad& gp = *task.gp;
                const int pref_l = assigned_layer[idx];
                const int want_t = exit_slot_t[idx];
                const int rank = exit_rank[idx];
                const int base_t = horiz ? to_gy(gr, gp.pos.y) : to_gx(gr, gp.pos.x);

                // Candidate layer order: assigned layer first, then other directional signal layers
                // (putting pad_layer last for SMD inner columns).
                std::vector<int> try_layers;
                try_layers.push_back(pref_l);
                for (int l : sig_layers)
                    if (l != pref_l && (gp.is_tht || task.depth == 0 || l != gp.pad_layer)) try_layers.push_back(l);
                if (!gp.is_tht && task.depth >= 1 && pref_l != gp.pad_layer &&
                    std::find(sig_layers.begin(), sig_layers.end(), gp.pad_layer) != sig_layers.end())
                    try_layers.push_back(gp.pad_layer);

                bool placed = false;
                for (int el : try_layers) {
                    if (placed) break;
                    const int j_idx = layer_jog_count[el];

                    // Case A: 0-via launch (THT pad on ANY layer, or SMD pad on its own pad_layer).
                    if (gp.is_tht || el == gp.pad_layer) {
                        std::vector<int64_t> lat_offs;
                        if (task.depth >= 1) {
                            lat_offs = {half_maj_steps, -half_maj_steps, half_maj_steps + ch64,
                                        -(half_maj_steps + ch64), 0, ch64, -ch64};
                        } else {
                            lat_offs = {0, ch64, -ch64, half_maj_steps, -half_maj_steps};
                        }
                        const int jog_tries[3] = {
                            safe_clamp_interior(static_cast<int64_t>(bnd_l[side]) + dir * ((j_idx % 4) * ch64), dim_l),
                            safe_clamp_interior(static_cast<int64_t>(bnd_l[side]) + dir * ch64, dim_l),
                            bnd_l[side],
                        };
                        for (int64_t lat : lat_offs) {
                            if (placed) break;
                            const int64_t corr64 = static_cast<int64_t>(base_t) + lat;
                            if (corr64 < 0 || corr64 >= dim_t) continue;
                            const int corr_t = static_cast<int>(corr64);
                            for (int jog_l : jog_tries) {
                                if (placed) break;
                                PlannedEscapeLane cand;
                                if (build_same_layer_candidate(board, gp, reg.ref, gr, el, side, task.depth, rank,
                                                               task.target_t, corr_t, jog_l, exit_l, want_t, cand) &&
                                    ledger.try_commit(std::move(cand))) {
                                    ++layer_jog_count[el];
                                    placed = true;
                                }
                            }
                        }
                        if (!placed && topology_first && want_t != base_t) {
                            // Clean straight fallback out to the same exit plane `exit_l`.
                            for (int64_t lat : lat_offs) {
                                if (placed) break;
                                const int64_t corr64 = static_cast<int64_t>(base_t) + lat;
                                if (corr64 < 0 || corr64 >= dim_t) continue;
                                const int corr_t = static_cast<int>(corr64);
                                PlannedEscapeLane cand;
                                if (build_same_layer_candidate(board, gp, reg.ref, gr, el, side, task.depth, rank,
                                                               task.target_t, corr_t, bnd_l[side], exit_l, corr_t,
                                                               cand) &&
                                    ledger.try_commit(std::move(cand))) {
                                    ++layer_jog_count[el];
                                    placed = true;
                                }
                            }
                        }
                        continue;
                    }

                    // Case B: SMD pad transitioning to `el != pad_layer` via a clearance-verified dogbone via.
                    if (!via_allows(board, gp.via_padstack, gp.pad_layer, el)) continue;
                    const ViaPadstack& vp = board.vias[static_cast<std::size_t>(gp.via_padstack)];
                    const double step_um = std::max(0.5 * minor_pitch, gp.width + vp.diameter * 0.5 + gp.clearance);
                    const double half_maj = major_pitch_um > 0.0 ? 0.5 * major_pitch_um : step_um;
                    const int stag = 1;  // uniform pitch-aligned via grid leaves full corridor at base_t

                    const std::array<Vec2, 6> via_offs = {{
                        {horiz ? dir * step_um : stag * half_maj, horiz ? stag * half_maj : dir * step_um},
                        {horiz ? -dir * step_um : stag * half_maj, horiz ? stag * half_maj : -dir * step_um},
                        {horiz ? dir * step_um : -stag * half_maj, horiz ? -stag * half_maj : dir * step_um},
                        {horiz ? -dir * step_um : -stag * half_maj, horiz ? -stag * half_maj : -dir * step_um},
                        {horiz ? dir * step_um : 0.0, horiz ? 0.0 : dir * step_um},
                        {horiz ? -dir * step_um : 0.0, horiz ? 0.0 : -dir * step_um},
                    }};
                    constexpr int kSnap[][2] = {{0, 0}, {1, 0}, {-1, 0}, {0, 1}, {0, -1}};
                    const int64_t corr_offs[3] = {0, ch64, -ch64};
                    const int jog_l =
                        safe_clamp_interior(static_cast<int64_t>(bnd_l[side]) + dir * ((j_idx % 4) * ch64), dim_l);

                    for (const Vec2& vo : via_offs) {
                        if (placed) break;
                        const int bvx = to_gx(gr, gp.pos.x + vo.x);
                        const int bvy = to_gy(gr, gp.pos.y + vo.y);
                        for (const auto& sn : kSnap) {
                            if (placed) break;
                            const int vx = bvx + sn[0];
                            const int vy = bvy + sn[1];
                            if (!in_grid(gr, vx, vy)) continue;
                            for (int64_t clat : corr_offs) {
                                if (placed) break;
                                const int64_t corr64 = static_cast<int64_t>(base_t) + clat;
                                if (corr64 < 0 || corr64 >= dim_t) continue;
                                const int corr_t = static_cast<int>(corr64);
                                PlannedEscapeLane cand;
                                if (build_via_lane_candidate(board, gp, reg.ref, gr, el, side, task.depth, rank,
                                                             task.target_t, vx, vy, corr_t, jog_l, exit_l, want_t,
                                                             cand) &&
                                    ledger.try_commit(std::move(cand))) {
                                    ++layer_jog_count[el];
                                    placed = true;
                                } else if (topology_first && want_t != corr_t &&
                                           build_via_lane_candidate(board, gp, reg.ref, gr, el, side, task.depth, rank,
                                                                    task.target_t, vx, vy, corr_t, bnd_l[side], exit_l,
                                                                    corr_t, cand) &&
                                           ledger.try_commit(std::move(cand))) {
                                    ++layer_jog_count[el];
                                    placed = true;
                                }
                            }
                        }
                    }
                }
            }
        }
    };

    if (!cfg.topology_first) {
        run_connector_arm(false);
    } else {
        // Score topology-first ordered bus fan-out against direct geometric embedding and keep the winner.
        run_connector_arm(true);
        const std::vector<PlannedEscapeLane> topo_lanes(
            ledger.lanes().begin() + static_cast<std::ptrdiff_t>(region_mark), ledger.lanes().end());
        const int topo_escaped = static_cast<int>(topo_lanes.size());
        const int topo_inv = count_population_inversions(pop, ledger.lanes(), region_mark);
        int topo_vias = 0;
        for (const auto& l : topo_lanes)
            if (l.has_via) ++topo_vias;
        const double topo_len = total_lane_length(ledger.lanes(), region_mark);

        ledger.rollback(region_mark);
        run_connector_arm(false);
        const int dir_escaped = static_cast<int>(ledger.lanes().size() - region_mark);
        const int dir_inv = count_population_inversions(pop, ledger.lanes(), region_mark);
        int dir_vias = 0;
        for (std::size_t i = region_mark; i < ledger.lanes().size(); ++i)
            if (ledger.lanes()[i].has_via) ++dir_vias;
        const double dir_len = total_lane_length(ledger.lanes(), region_mark);

        const bool topo_wins =
            std::tie(topo_escaped, dir_inv, dir_vias, dir_len) >= std::tie(dir_escaped, topo_inv, topo_vias, topo_len);
        if (topo_wins) {
            ledger.rollback(region_mark);
            for (const auto& l : topo_lanes) ledger.try_commit(l);
        }
    }

    rrep.bus_inversions_after = count_population_inversions(pop, ledger.lanes(), region_mark);
}

}  // namespace

namespace detail {

EscapeLanePlan plan_directional_escape_lanes_raw(const Board& board, const RouterOptions& opt_with_margin,
                                                 const EscapeGridSpec& grid_in, const EscapeLaneConfig& cfg,
                                                 const std::vector<uint8_t>* routable_nets) {
    EscapeLanePlan plan;
    plan.report.enabled = true;
    plan.report.topology_first = cfg.topology_first;
    plan.grid = resolve_grid(board, opt_with_margin, grid_in);

    // Require at least one interior grid cell on both axes (nx >= 3 && ny >= 3).
    if (board.layers.empty() || board.pads.empty() || plan.grid.nx < 3 || plan.grid.ny < 3) return plan;

    std::vector<PadPlace> places(board.pads.size(), PadPlace::OnBoard);
    for (std::size_t i = 0; i < board.pads.size(); ++i) places[i] = board.pad_place(board.pads[i]);

    std::vector<uint8_t> net_ok(board.nets.size(), 0);
    if (routable_nets && routable_nets->size() == board.nets.size()) {
        net_ok = *routable_nets;
    } else {
        const bool select = !opt_with_margin.only_nets.empty() || !opt_with_margin.only_parts.empty();
        const std::set<std::string> parts(opt_with_margin.only_parts.begin(), opt_with_margin.only_parts.end());
        auto named = [](const std::vector<std::string>& v, const std::string& s) {
            return std::find(v.begin(), v.end(), s) != v.end();
        };
        for (std::size_t ni = 0; ni < board.nets.size(); ++ni) {
            const Net& n = board.nets[ni];
            int on_board = 0;
            for (int pi : n.pads)
                if (places[static_cast<std::size_t>(pi)] == PadPlace::OnBoard) ++on_board;
            if (on_board < 2) continue;
            if (select && !named(opt_with_margin.only_nets, n.name) && !named(opt_with_margin.reroute_nets, n.name) &&
                std::none_of(n.pads.begin(), n.pads.end(),
                             [&](int pi) { return parts.count(board.pads[static_cast<std::size_t>(pi)].ref) > 0; }))
                continue;
            if (named(opt_with_margin.skip_nets, n.name)) continue;
            net_ok[ni] = 1;
        }
    }

    // Group on-board pads deterministically by component reference.
    std::map<std::string, std::vector<int>> by_part;
    for (std::size_t i = 0; i < board.pads.size(); ++i) {
        if (places[i] != PadPlace::OnBoard) continue;
        if (board.pads[i].ref.empty()) continue;
        by_part[board.pads[i].ref].push_back(static_cast<int>(i));
    }

    const detail::StaticChecker checker(board, opt_with_margin);
    LaneLedger ledger(board, opt_with_margin, checker);

    std::set<int> global_layers;
    for (const auto& [ref, pad_ids] : by_part) {
        if (pad_ids.size() < 6) continue;  // skip tiny passives / 2-5 pin parts

        const DetectedRegion reg = analyze_component(board, opt_with_margin, places, net_ok, ref, pad_ids);

        EscapeLaneRegionReport rrep;
        rrep.ref = reg.ref;
        rrep.kind = reg.kind;
        rrep.skip_reason = reg.skip_reason;
        rrep.rows = reg.rows;
        rrep.cols = reg.cols;
        rrep.pitch_x_um = reg.pitch_x;
        rrep.pitch_y_um = reg.pitch_y;
        rrep.pads_total = static_cast<int>(pad_ids.size());
        rrep.pads_routable = reg.pads_routable;

        if (reg.kind == EscapeRegionKind::IrregularSkipped) {
            ++plan.report.regions_irregular_skipped;
            plan.report.regions.push_back(std::move(rrep));
            continue;
        }

        const std::size_t before = ledger.size();
        if (reg.kind == EscapeRegionKind::BgaArray) {
            ++plan.report.regions_bga;
            plan_bga_region(board, plan.grid, places, reg, cfg, ledger, rrep);
        } else {
            ++plan.report.regions_connector;
            plan_connector_region(board, plan.grid, places, reg, cfg, ledger, rrep);
        }

        const int region_escaped = static_cast<int>(ledger.lanes().size() - before);
        if (region_escaped > 0 && 2 * region_escaped < reg.pads_routable) {
            // A region where fewer than half of its routable pads found a legal escape lane is
            // better left to the router: partial frozen lanes only fence its other pins in.
            ledger.rollback(before);
            rrep.skip_reason = "partial_escape_rollback";
            rrep.bus_inversions_after = rrep.bus_inversions_before;
        }

        std::set<int> reg_layers;
        for (std::size_t i = before; i < ledger.lanes().size(); ++i) {
            const auto& l = ledger.lanes()[i];
            ++rrep.pads_escaped;
            if (l.has_via) ++rrep.escape_vias;
            reg_layers.insert(l.escape_layer);
            global_layers.insert(l.escape_layer);
        }
        rrep.layers_used.assign(reg_layers.begin(), reg_layers.end());

        plan.report.pads_escaped += rrep.pads_escaped;
        plan.report.escape_vias += rrep.escape_vias;
        plan.report.bus_inversions_before += rrep.bus_inversions_before;
        plan.report.bus_inversions_after += rrep.bus_inversions_after;
        plan.report.regions.push_back(std::move(rrep));
    }

    plan.report.layers_used.assign(global_layers.begin(), global_layers.end());
    plan.lanes = ledger.take_lanes();
    return plan;
}

}  // namespace detail

EscapeLanePlan plan_directional_escape_lanes(const Board& board, const RouterOptions& opt, const EscapeLaneConfig& cfg) {
    const RouterOptions margined = detail::with_margin(opt);
    return detail::plan_directional_escape_lanes_raw(board, margined, EscapeGridSpec{}, cfg, nullptr);
}

}  // namespace kr
