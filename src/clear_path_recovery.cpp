// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Item 94. Try direct paths, local gaps and changes to GND copper after pull-tight.
#include "clear_path_recovery.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <memory>
#include <queue>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "kr/board_audit.hpp"
#include "kr/via_spans.hpp"
#include "existing.hpp"
#include "obstacles.hpp"

namespace kr::detail {
namespace {

constexpr double kSafetyEps = 0.25;  // absorbs 0.1 um SES quantization
constexpr double kCoordSnap = 10.0;  // 0.1 um resolution
constexpr std::size_t kMaxAxisCoords = 144;
constexpr long long kPostSmoothSearchExp = 10000;
constexpr long long kPostSmoothTotalExp = 250000;
constexpr long long kGndSigSearchExp = 12000;
constexpr long long kGndRerouteExp = 8000;
constexpr long long kGndTotalExp = 300000;
constexpr std::size_t kMaxGndCandidatesPerNet = 12;
constexpr double kViaPenaltyUm = 2500.0;
constexpr double kAStarWeight = 1.15;
constexpr double kSqrt2 = 1.41421356237309504880;

double snap_01um(double v) { return std::round(v * kCoordSnap) / kCoordSnap; }
Vec2 snap_pt(Vec2 p) { return {snap_01um(p.x), snap_01um(p.y)}; }

bool octilinear_seg(Vec2 a, Vec2 b) {
    const double dx = std::abs(b.x - a.x);
    const double dy = std::abs(b.y - a.y);
    constexpr double kEps = 0.15;
    return dx <= kEps || dy <= kEps || std::abs(dx - dy) <= kEps;
}

std::string lower_ascii(const std::string& s) {
    std::string out = s;
    for (char& ch : out)
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
    return out;
}

bool excluded(const RouterOptions& opt, const std::string& name, const NetRoute& route) {
    return route.fanout ||
           std::find(opt.protected_nets.begin(), opt.protected_nets.end(), name) != opt.protected_nets.end() ||
           std::find(opt.skip_nets.begin(), opt.skip_nets.end(), name) != opt.skip_nets.end();
}

bool is_gnd_net_name(const std::string& name) {
    const std::string lo = lower_ascii(name);
    if (lo == "gnd" || lo == "agnd" || lo == "dgnd" || lo == "pgnd" || lo == "gnda" || lo == "gndd") return true;
    return lo.size() >= 4 && lo.compare(lo.size() - 4, 4, "/gnd") == 0;
}

int find_bottom_layer(const Board& board) {
    const int nl = static_cast<int>(board.layers.size());
    if (nl < 2) return -1;
    for (int l = 0; l < nl; ++l) {
        const std::string lo = lower_ascii(board.layers[static_cast<std::size_t>(l)].name);
        if (lo == "b.cu" || lo == "bottom_copper") return l;
    }
    return nl - 1;
}

bool pad_is_on_board(const Board& board, const Pad& pad) {
    if (board.boundaries.empty()) return true;
    for (const auto& cs : pad.copper) {
        const Box bb = cs.shape.bbox();
        const Vec2 corners[4] = {{bb.x0, bb.y0}, {bb.x1, bb.y0}, {bb.x1, bb.y1}, {bb.x0, bb.y1}};
        for (const Vec2& pt : corners)
            if (!board.inside_outline(pt)) return false;
    }
    return true;
}

void prune_collinear(std::vector<Vec2>& pts) {
    if (pts.size() <= 2) return;
    std::vector<Vec2> clean;
    clean.reserve(pts.size());
    clean.push_back(pts.front());
    for (std::size_t i = 1; i < pts.size(); ++i)
        if (norm(pts[i] - clean.back()) > 0.05) clean.push_back(pts[i]);
    if (clean.size() <= 2) {
        pts = std::move(clean);
        return;
    }
    std::vector<Vec2> out;
    out.reserve(clean.size());
    out.push_back(clean.front());
    for (std::size_t i = 1; i + 1 < clean.size(); ++i) {
        const Vec2 d1 = clean[i] - out.back();
        const Vec2 d2 = clean[i + 1] - clean[i];
        const double l1 = norm(d1);
        const double l2 = norm(d2);
        if (l1 > 1e-6 && l2 > 1e-6) {
            const double cr = std::abs(d1.x * d2.y - d1.y * d2.x) / (l1 * l2);
            const double dt = (d1.x * d2.x + d1.y * d2.y) / (l1 * l2);
            if (cr <= 1e-4 && dt > 0.0) continue;
        }
        out.push_back(clean[i]);
    }
    out.push_back(clean.back());
    pts = std::move(out);
}

struct DynItem {
    int net = -1;
    LayerSpan span;
    Shape shape;
    double drill = 0.0;
    bool alive = true;
};

class DynCopperIndex {
public:
    DynCopperIndex(const Box& area, double bucket) : area_(area), bucket_(bucket) {
        bucket_ = bucket_grid(area, bucket, nx_, ny_);
        cells_.resize(static_cast<std::size_t>(nx_) * static_cast<std::size_t>(ny_));
    }

    int add(const DynItem& item) {
        const int id = static_cast<int>(items_.size());
        items_.push_back(item);
        seen_.push_back(0);
        visit_cells(item.shape.bbox(), [&](std::vector<int>& cell) { cell.push_back(id); });
        return id;
    }

    void set_alive(int id, bool alive) { items_[static_cast<std::size_t>(id)].alive = alive; }

    template <class F>
    void query(const Box& q, F&& fn) {
        if (++stamp_ == 0) {
            std::fill(seen_.begin(), seen_.end(), 0u);
            stamp_ = 1;
        }
        visit_cells(q, [&](std::vector<int>& cell) {
            for (int id : cell) {
                const std::size_t uid = static_cast<std::size_t>(id);
                if (seen_[uid] == stamp_ || !items_[uid].alive) continue;
                seen_[uid] = stamp_;
                fn(items_[uid]);
            }
        });
    }

private:
    template <class F>
    void visit_cells(const Box& box, F&& fn) {
        const int x0 = std::clamp(floor_to_cell((box.x0 - area_.x0) / bucket_), 0, nx_ - 1);
        const int x1 = std::clamp(floor_to_cell((box.x1 - area_.x0) / bucket_), 0, nx_ - 1);
        const int y0 = std::clamp(floor_to_cell((box.y0 - area_.y0) / bucket_), 0, ny_ - 1);
        const int y1 = std::clamp(floor_to_cell((box.y1 - area_.y0) / bucket_), 0, ny_ - 1);
        for (int gy = y0; gy <= y1; ++gy)
            for (int gx = x0; gx <= x1; ++gx)
                fn(cells_[static_cast<std::size_t>(gy) * static_cast<std::size_t>(nx_) + static_cast<std::size_t>(gx)]);
    }

    Box area_;
    double bucket_ = 2000.0;
    int nx_ = 1;
    int ny_ = 1;
    std::vector<std::vector<int>> cells_;
    std::vector<DynItem> items_;
    std::vector<std::uint32_t> seen_;
    std::uint32_t stamp_ = 0;
};

struct NetCopperItem {
    LayerSpan span;
    Shape shape;
    int pad_k = -1;
};

struct Anchor {
    int layer = 0;
    Vec2 pos;
};

struct CandidateRoute {
    bool found = false;
    bool direct = false;
    std::vector<RoutedWire> wires;
    std::vector<RoutedVia> vias;
};

std::vector<NetCopperItem> collect_net_copper(const Board& board, const RouteResult& result, int net_id,
                                              std::vector<int>& onboard_pad_ks) {
    std::vector<NetCopperItem> items;
    const int nl = static_cast<int>(board.layers.size());
    const LayerSpan all_layers{0, nl - 1};
    const Net& bn = board.nets[static_cast<std::size_t>(net_id)];
    onboard_pad_ks.clear();
    for (std::size_t k = 0; k < bn.pads.size(); ++k) {
        const Pad& pad = board.pads[static_cast<std::size_t>(bn.pads[k])];
        if (!pad_is_on_board(board, pad)) continue;
        onboard_pad_ks.push_back(static_cast<int>(k));
        for (const auto& cs : pad.copper) {
            const LayerSpan sp = cs.layer < 0 ? all_layers : LayerSpan{cs.layer, cs.layer};
            items.push_back({sp, cs.shape, static_cast<int>(k)});
        }
    }
    for (const auto& fw : board.fixed_wires) {
        if (fw.net != net_id || fw.pts.size() < 2) continue;
        const LayerSpan sp{fw.layer, fw.layer};
        for (std::size_t k = 0; k + 1 < fw.pts.size(); ++k)
            items.push_back({sp, Shape::capsule(fw.pts[k], fw.pts[k + 1], fw.width * 0.5), -1});
    }
    for (const auto& fv : board.fixed_vias) {
        if (fv.net != net_id) continue;
        if (fv.padstack < 0 || static_cast<std::size_t>(fv.padstack) >= board.vias.size()) continue;
        const ViaPadstack& vp = board.vias[static_cast<std::size_t>(fv.padstack)];
        const LayerSpan sp = resolve_via_span(board, fv);
        items.push_back({sp.valid(nl) ? sp : all_layers, Shape::circle(fv.pos, vp.diameter * 0.5), -1});
    }
    for (const auto& pl : board.planes) {
        if (pl.net != net_id || pl.outline.size() < 3) continue;
        Shape sh = Shape::polygon(pl.outline);
        for (const auto& win : pl.windows)
            if (win.size() >= 3) sh.holes.push_back(Shape::polygon(win));
        const LayerSpan sp = pl.layer < 0 ? all_layers : LayerSpan{pl.layer, pl.layer};
        items.push_back({sp, std::move(sh), -1});
    }
    const NetRoute& nr = result.nets[static_cast<std::size_t>(net_id)];
    for (const auto& w : nr.wires) {
        const LayerSpan sp{w.layer, w.layer};
        for (std::size_t k = 0; k + 1 < w.pts.size(); ++k)
            items.push_back({sp, Shape::capsule(w.pts[k], w.pts[k + 1], w.width * 0.5), -1});
    }
    for (const auto& v : nr.vias) {
        if (v.padstack < 0 || static_cast<std::size_t>(v.padstack) >= board.vias.size()) continue;
        const ViaPadstack& vp = board.vias[static_cast<std::size_t>(v.padstack)];
        const LayerSpan sp = effective_via_span(board, vp);
        items.push_back({sp.valid(nl) ? sp : all_layers, Shape::circle(v.pos, vp.diameter * 0.5), -1});
    }
    return items;
}

std::vector<int> compute_copper_roots(const std::vector<NetCopperItem>& copper, std::size_t num_pads) {
    const std::size_t n = copper.size();
    std::vector<int> parent(n);
    for (std::size_t i = 0; i < n; ++i) parent[i] = static_cast<int>(i);
    auto uf_find = [&](int a) {
        while (parent[static_cast<std::size_t>(a)] != a) {
            parent[static_cast<std::size_t>(a)] = parent[static_cast<std::size_t>(parent[static_cast<std::size_t>(a)])];
            a = parent[static_cast<std::size_t>(a)];
        }
        return a;
    };
    auto uf_unite = [&](int a, int b) {
        a = uf_find(a);
        b = uf_find(b);
        if (a != b) parent[static_cast<std::size_t>(std::max(a, b))] = std::min(a, b);
    };
    std::vector<int> first_of_pad(num_pads, -1);
    std::vector<Box> boxes(n);
    for (std::size_t i = 0; i < n; ++i) {
        boxes[i] = copper[i].shape.bbox();
        if (copper[i].pad_k >= 0 && static_cast<std::size_t>(copper[i].pad_k) < num_pads) {
            int& slot = first_of_pad[static_cast<std::size_t>(copper[i].pad_k)];
            if (slot < 0) slot = static_cast<int>(i);
            else uf_unite(slot, static_cast<int>(i));
        }
    }
    for (std::size_t i = 0; i < n; ++i) {
        const Box qi = boxes[i].inflated(kTouchTol + 1.0);
        for (std::size_t j = i + 1; j < n; ++j) {
            if (!spans_overlap(copper[i].span, copper[j].span)) continue;
            if (qi.x1 < boxes[j].x0 || boxes[j].x1 < qi.x0 || qi.y1 < boxes[j].y0 || boxes[j].y1 < qi.y0) continue;
            if (shapes_connect(copper[i].shape, copper[j].shape))
                uf_unite(static_cast<int>(i), static_cast<int>(j));
        }
    }
    std::vector<int> roots(n);
    for (std::size_t i = 0; i < n; ++i) roots[i] = uf_find(static_cast<int>(i));
    return roots;
}

std::map<int, int> pad_component_map(const Board& board, const RouteResult& result, int net_id) {
    std::vector<int> onboard;
    const auto copper = collect_net_copper(board, result, net_id, onboard);
    const auto roots = compute_copper_roots(copper, board.nets[static_cast<std::size_t>(net_id)].pads.size());
    std::map<int, int> out;
    for (std::size_t i = 0; i < copper.size(); ++i)
        if (copper[i].pad_k >= 0) out[copper[i].pad_k] = roots[i];
    return out;
}

void append_preserved_pairs(int net_id, const std::map<int, int>& before_map, const std::map<int, int>& cur_map,
                            std::vector<std::string>& out) {
    std::map<int, std::vector<int>> groups;
    for (const auto& [pk, root] : before_map) groups[root].push_back(pk);
    for (const auto& [root, pads] : groups) {
        (void)root;
        if (pads.size() < 2) continue;
        const int anchor = pads.front();
        const auto ita = cur_map.find(anchor);
        if (ita == cur_map.end()) continue;
        for (std::size_t i = 1; i < pads.size(); ++i) {
            const auto itb = cur_map.find(pads[i]);
            if (itb != cur_map.end() && itb->second == ita->second)
                out.push_back(std::to_string(net_id) + ":" + std::to_string(anchor) + "-" + std::to_string(pads[i]));
        }
    }
}

std::vector<double> build_axis(std::vector<double> anchors, std::vector<std::pair<double, double>> slots,
                               double lo, double hi, double pitch) {
    std::vector<double> coords;
    auto push_unique = [&](double val, double tol) {
        const double q = snap_01um(val);
        if (q < lo - 0.1 || q > hi + 0.1) return;
        for (double existing : coords)
            if (std::abs(existing - q) <= tol) return;
        coords.push_back(q);
    };
    for (double a : anchors) {
        if (coords.size() == kMaxAxisCoords) break;
        push_unique(a, 0.25);
    }
    std::sort(slots.begin(), slots.end(), [](const auto& a, const auto& b) {
        if (a.first != b.first) return a.first < b.first;
        return a.second < b.second;
    });
    const std::size_t slot_cap = kMaxAxisCoords / 2;
    for (const auto& [gap, mid] : slots) {
        (void)gap;
        if (coords.size() >= slot_cap) break;
        push_unique(mid, 1.0);
    }
    const double span = std::max(0.0, hi - lo);
    const std::size_t rem = coords.size() < kMaxAxisCoords ? (kMaxAxisCoords - coords.size()) : 0;
    const double step = rem > 2 ? std::max(pitch, span / static_cast<double>(rem - 1)) : std::max(pitch, span + 1.0);
    const double start = std::ceil(lo / step) * step;
    for (double v = start; v <= hi + 0.1 && coords.size() < kMaxAxisCoords; v += step) push_unique(v, step * 0.25);
    std::sort(coords.begin(), coords.end());
    return coords;
}

double dist_seg_to_seg_2d(Vec2 a0, Vec2 a1, Vec2 b0, Vec2 b1) {
    return dist_shape_shape(Shape::capsule(a0, a1, 0.0), Shape::capsule(b0, b1, 0.0));
}

class ExactRecoveryContext {
public:
    ExactRecoveryContext(const Board& board, const RouteResult& result, const RouterOptions& opt, RecoveryCopper copper,
                         const std::function<bool()>& stop)
        : written_(copper == RecoveryCopper::Original &&
                           (!result.fixed_wire_removed.empty() || !result.fixed_via_removed.empty())
                       ? std::make_unique<Board>(board_as_written(board, result))
                       : nullptr),
          board_(written_ ? *written_ : board),
          opt_(opt),
          stop_(stop),
          nl_(static_cast<int>(board_.layers.size())),
          all_layers_{0, std::max(0, static_cast<int>(board_.layers.size()) - 1)},
          pol_(PolicyContext::build(board_, opt)),
          pol_on_(pol_.active),
          rm_(routed_margin(board_, opt)),
          statics_(build_static_items(board_, opt, true)),
          base_pitch_(std::clamp(result.grid_um > 0.0 ? result.grid_um : 100.0, 80.0, 200.0)) {
        std::vector<Box> boxes;
        boxes.reserve(statics_.size());
        for (const auto& si : statics_) {
            boxes.push_back(si.shape.bbox());
            board_area_.add(boxes.back());
        }
        sidx_.build(boxes, 2000.0);
        for (const auto& nr : result.nets) {
            for (const auto& w : nr.wires)
                for (const Vec2& pt : w.pts) board_area_.add(pt);
            for (const auto& v : nr.vias) board_area_.add(v.pos);
        }
        if (!board_.boundaries.empty()) {
            for (const auto& poly : board_.boundaries)
                for (const Vec2& bp : poly) outline_box_.add(bp);
        }
        double max_c = opt_.edge_clearance_um;
        for (const auto& si : statics_) max_c = std::max({max_c, si.clearance, si.pad_floor});
        for (std::size_t ni = 0; ni < board_.nets.size(); ++ni)
            max_c = std::max(max_c, net_clearance(board_, static_cast<int>(ni), opt_));
        double max_drill = 0.0;
        double max_via_dia = 0.0;
        for (const auto& vp : board_.vias) {
            max_drill = std::max(max_drill, vp.drill);
            max_via_dia = std::max(max_via_dia, vp.diameter);
        }
        max_c = std::max({max_c, opt_.hole_clearance_um + max_drill * 0.5, opt_.hole_to_hole_um + max_drill});
        if (pol_on_) {
            max_c = std::max(max_c, std::max(pol_.global_max_hard_ka, pol_.global_max_dru_clearance) + opt_.clearance_margin_um);
        }
        double max_w = board_.default_width;
        for (const auto& nr : result.nets)
            for (const auto& w : nr.wires) max_w = std::max(max_w, w.width);
        reach_ = max_c + std::max(max_w, max_via_dia) + max_drill + 2.0;

        if (!board_area_.empty()) {
            rebuild_dyn(result);
        }
    }

    bool stopped() const { return stop_ && stop_(); }
    bool ready() const { return dyn_ != nullptr && nl_ > 0; }

    void rebuild_dyn(const RouteResult& result) {
        dyn_ = std::make_unique<DynCopperIndex>(board_area_.inflated(reach_), 2000.0);
        wire_seg_ids_.assign(result.nets.size(), {});
        for (std::size_t ni = 0; ni < result.nets.size(); ++ni) {
            const NetRoute& nr = result.nets[ni];
            wire_seg_ids_[ni].resize(nr.wires.size());
            for (std::size_t wi = 0; wi < nr.wires.size(); ++wi) {
                const auto& w = nr.wires[wi];
                const LayerSpan wsp{w.layer, w.layer};
                for (std::size_t k = 0; k + 1 < w.pts.size(); ++k) {
                    const int id = dyn_->add({static_cast<int>(ni), wsp, Shape::capsule(w.pts[k], w.pts[k + 1], w.width * 0.5), 0.0, true});
                    wire_seg_ids_[ni][wi].push_back(id);
                }
            }
            for (const auto& v : nr.vias) add_via_dyn(static_cast<int>(ni), v);
        }
    }

    int add_via_dyn(int net_id, const RoutedVia& v) {
        if (v.padstack < 0 || static_cast<std::size_t>(v.padstack) >= board_.vias.size()) return -1;
        const ViaPadstack& vp = board_.vias[static_cast<std::size_t>(v.padstack)];
        const LayerSpan vsp = effective_via_span(board_, vp);
        return dyn_->add({net_id, vsp.valid(nl_) ? vsp : all_layers_, Shape::circle(v.pos, vp.diameter * 0.5), vp.drill, true});
    }

    std::vector<int> add_route_dyn(int net_id, const CandidateRoute& route) {
        std::vector<int> ids;
        for (const auto& w : route.wires) {
            const LayerSpan wsp{w.layer, w.layer};
            for (std::size_t k = 0; k + 1 < w.pts.size(); ++k)
                ids.push_back(dyn_->add({net_id, wsp, Shape::capsule(w.pts[k], w.pts[k + 1], w.width * 0.5), 0.0, true}));
        }
        for (const auto& v : route.vias) {
            const int id = add_via_dyn(net_id, v);
            if (id >= 0) ids.push_back(id);
        }
        return ids;
    }

    void set_ids_alive(const std::vector<int>& ids, bool alive) {
        for (int id : ids) dyn_->set_alive(id, alive);
    }

    bool route_clear(int net_id, const CandidateRoute& route) {
        for (const auto& w : route.wires) {
            for (std::size_t k = 0; k + 1 < w.pts.size(); ++k)
                if (!clear_seg(net_id, w.layer, w.pts[k], w.pts[k + 1], w.width)) return false;
        }
        for (const auto& v : route.vias)
            if (!clear_via(net_id, v.pos, v.padstack)) return false;
        return true;
    }

    const std::vector<std::vector<std::vector<int>>>& wire_seg_ids() const { return wire_seg_ids_; }
    const PolicyContext& policy() const { return pol_; }
    bool policy_on() const { return pol_on_; }

    int net_via_padstack(int net_id) const {
        const int v = board_.nets[static_cast<std::size_t>(net_id)].via;
        if (v < 0 || static_cast<std::size_t>(v) >= board_.vias.size()) return -1;
        const auto& via = board_.vias[static_cast<std::size_t>(v)];
        if (via.kind != ViaKind::Through && !opt_.allow_partial_vias) return -1;
        return effective_via_span(board_, via).valid(nl_) ? v : -1;
    }

    double net_nominal_width(int net_id) const {
        const Net& bn = board_.nets[static_cast<std::size_t>(net_id)];
        double w = bn.width > 0.0 ? bn.width : board_.default_width;
        if (w <= 0.0) w = 150.0;
        return w;
    }

    double net_neck_width(int net_id) const {
        const double w = net_nominal_width(net_id);
        if (opt_.neckdown_um <= 0.0 || (pol_on_ && pol_.is_neckdown_forbidden(net_id))) return w;
        const Net& bn = board_.nets[static_cast<std::size_t>(net_id)];
        double nw = w;
        if (bn.min_width > 0.0) nw = std::min(nw, bn.min_width);
        if (board_.default_width > 0.0) nw = std::min(nw, board_.default_width);
        return nw;
    }

    bool clear_seg(int net_id, int layer, Vec2 pa, Vec2 pb, double width) {
        if (layer < 0 || layer >= nl_) return false;
        if (pol_on_) {
            if (!pol_.is_layer_allowed(net_id, layer)) return false;
            if (pol_.dru_active && !pol_.check_dru_segment(net_id, layer, pa, pb, width, opt_.clearance_margin_um))
                return false;
        }
        if (!board_.boundaries.empty() && (!board_.inside_outline(pa) || !board_.inside_outline(pb))) return false;
        const Shape seg = Shape::capsule(pa, pb, width * 0.5);
        const double cl = net_clearance(board_, net_id, opt_);
        const double rcl = routed_clearance(board_, net_id, opt_);
        const Box qbox = seg.bbox().inflated(reach_);
        bool ok = true;
        sidx_.query(qbox, [&](int si) {
            if (!ok) return;
            const StaticItem& st = statics_[static_cast<std::size_t>(si)];
            if (st.layer >= 0 && st.layer != layer) return;
            double need = cl;
            switch (st.kind) {
                case StaticItem::Kind::ViaKeepout:
                    return;
                case StaticItem::Kind::Edge:
                    need = opt_.edge_clearance_um;
                    break;
                case StaticItem::Kind::Keepout:
                case StaticItem::Kind::WireKeepout:
                    break;
                case StaticItem::Kind::MaskKeepout:
                    if (st.net == net_id && net_id >= 0) return;
                    need = st.clearance;
                    break;
                case StaticItem::Kind::Pad:
                case StaticItem::Kind::FixedCopper:
                    if (st.net == net_id && net_id >= 0) return;
                    need = std::max(cl, st.clearance);
                    if (pol_on_)
                        need = pol_.effective_pair_clearance(net_id, st.net, layer, pa, pb, need, opt_.clearance_margin_um);
                    if (st.drill > 0.0) {
                        double hole_need = std::max(opt_.hole_clearance_um, st.pad_floor);
                        if (pol_on_ && pol_.dru_active)
                            hole_need = pol_.dru_hole_clearance(net_id, layer, st.shape.a, hole_need, opt_.clearance_margin_um);
                        if (dist_point_shape(st.shape.a, seg) < st.drill * 0.5 + hole_need + kSafetyEps) ok = false;
                    }
                    break;
            }
            const double dist = dist_shape_shape(seg, st.shape);
            if (dist < need + kSafetyEps || dist <= kZeroGap) ok = false;
        });
        if (!ok) return false;
        const LayerSpan lsp{layer, layer};
        dyn_->query(qbox, [&](const DynItem& other) {
            if (!ok || other.net == net_id) return;
            if (!spans_overlap(lsp, other.span)) return;
            double need = std::max(rcl, routed_clearance(board_, other.net, opt_));
            if (pol_on_) need = pol_.effective_pair_clearance(net_id, other.net, layer, pa, pb, need, rm_);
            const double dist = dist_shape_shape(seg, other.shape);
            if (dist < need + kSafetyEps || dist <= kZeroGap) ok = false;
            if (other.drill > 0.0) {
                double hole_need = opt_.hole_clearance_um;
                if (pol_on_ && pol_.dru_active)
                    hole_need = pol_.dru_hole_clearance(net_id, layer, other.shape.a, hole_need, opt_.clearance_margin_um);
                if (dist_point_shape(other.shape.a, seg) < other.drill * 0.5 + hole_need + kSafetyEps) ok = false;
            }
        });
        return ok;
    }

    bool clear_via(int net_id, Vec2 pos, int padstack) {
        if (padstack < 0 || static_cast<std::size_t>(padstack) >= board_.vias.size()) return false;
        if (!board_.boundaries.empty() && !board_.inside_outline(pos)) return false;
        const ViaPadstack& vp = board_.vias[static_cast<std::size_t>(padstack)];
        const LayerSpan vsp = effective_via_span(board_, vp);
        const LayerSpan eff = vsp.valid(nl_) ? vsp : all_layers_;
        const Shape vshape = Shape::circle(pos, vp.diameter * 0.5);
        const double cl = net_clearance(board_, net_id, opt_);
        const double rcl = routed_clearance(board_, net_id, opt_);
        const Box qbox = vshape.bbox().inflated(reach_);
        bool ok = true;
        sidx_.query(qbox, [&](int si) {
            if (!ok) return;
            const StaticItem& st = statics_[static_cast<std::size_t>(si)];
            if (st.layer >= 0 && !via_touches_layer(eff, st.layer)) return;
            if (st.kind == StaticItem::Kind::WireKeepout) return;
            if (st.kind == StaticItem::Kind::Pad || st.kind == StaticItem::Kind::FixedCopper) {
                if (st.net == net_id && net_id >= 0) {
                    if (st.drill > 0.0 && vp.drill > 0.0) {
                        const double d = norm(pos - st.shape.a);
                        if (d < (st.drill + vp.drill) * 0.5 + opt_.hole_to_hole_um + kSafetyEps) ok = false;
                    }
                    return;
                }
                double need = std::max(cl, st.clearance);
                if (pol_on_) {
                    const int clayer = st.layer >= 0 ? st.layer : eff.from;
                    need = pol_.effective_pair_clearance(net_id, st.net, clayer, pos, pos, need, opt_.clearance_margin_um);
                }
                const double dist = dist_shape_shape(vshape, st.shape);
                if (dist < need + kSafetyEps || dist <= kZeroGap) ok = false;
                if (vp.drill > 0.0 && dist_point_shape(pos, st.shape) < vp.drill * 0.5 + opt_.hole_clearance_um + kSafetyEps)
                    ok = false;
                if (st.drill > 0.0) {
                    if (dist_point_shape(st.shape.a, vshape) < st.drill * 0.5 + opt_.hole_clearance_um + kSafetyEps)
                        ok = false;
                    if (vp.drill > 0.0 && norm(pos - st.shape.a) < (st.drill + vp.drill) * 0.5 + opt_.hole_to_hole_um + kSafetyEps)
                        ok = false;
                }
                return;
            }
            if (st.kind == StaticItem::Kind::MaskKeepout) {
                if (st.net == net_id && net_id >= 0) return;
                const double mneed = st.mask_via_clearance > 0.0 ? st.mask_via_clearance : st.clearance;
                const double dist = dist_shape_shape(vshape, st.shape);
                if (dist < mneed + kSafetyEps || dist <= kZeroGap) ok = false;
                return;
            }
            const double need = st.kind == StaticItem::Kind::Edge ? opt_.edge_clearance_um : cl;
            const double dist = dist_shape_shape(vshape, st.shape);
            if (dist < need + kSafetyEps || dist <= kZeroGap) ok = false;
        });
        if (!ok) return false;
        dyn_->query(qbox, [&](const DynItem& other) {
            if (!ok) return;
            if (other.net == net_id) {
                if (other.drill > 0.0 && vp.drill > 0.0) {
                    const double d = norm(pos - other.shape.a);
                    if (d > 1e-3 && d < (other.drill + vp.drill) * 0.5 + opt_.hole_to_hole_um + kSafetyEps) ok = false;
                }
                return;
            }
            if (!spans_overlap(eff, other.span)) return;
            double need = std::max(rcl, routed_clearance(board_, other.net, opt_));
            if (pol_on_) need = pol_.effective_pair_clearance(net_id, other.net, eff.from, pos, pos, need, rm_);
            const double dist = dist_shape_shape(vshape, other.shape);
            if (dist < need + kSafetyEps || dist <= kZeroGap) ok = false;
            if (vp.drill > 0.0 && dist_point_shape(pos, other.shape) < vp.drill * 0.5 + opt_.hole_clearance_um + kSafetyEps)
                ok = false;
            if (other.drill > 0.0) {
                if (dist_point_shape(other.shape.a, vshape) < other.drill * 0.5 + opt_.hole_clearance_um + kSafetyEps)
                    ok = false;
                if (vp.drill > 0.0 && norm(pos - other.shape.a) < (other.drill + vp.drill) * 0.5 + opt_.hole_to_hole_um + kSafetyEps)
                    ok = false;
            }
        });
        return ok;
    }

    CandidateRoute try_direct(int net_id, const std::vector<Anchor>& src_anchors, const std::vector<Anchor>& dst_anchors,
                              double width) {
        CandidateRoute out;
        struct Pair {
            double d2 = 0.0;
            int layer = 0;
            Vec2 a;
            Vec2 b;
        };
        std::vector<Pair> pairs;
        for (const auto& sa : src_anchors) {
            for (const auto& da : dst_anchors) {
                if (sa.layer != da.layer) continue;
                const double dx = sa.pos.x - da.pos.x;
                const double dy = sa.pos.y - da.pos.y;
                pairs.push_back({dx * dx + dy * dy, sa.layer, snap_pt(sa.pos), snap_pt(da.pos)});
            }
        }
        std::sort(pairs.begin(), pairs.end(), [](const Pair& x, const Pair& y) {
            if (x.d2 != y.d2) return x.d2 < y.d2;
            if (x.layer != y.layer) return x.layer < y.layer;
            if (x.a.x != y.a.x) return x.a.x < y.a.x;
            if (x.a.y != y.a.y) return x.a.y < y.a.y;
            if (x.b.x != y.b.x) return x.b.x < y.b.x;
            return x.b.y < y.b.y;
        });
        const std::size_t limit = std::min<std::size_t>(pairs.size(), 16);
        auto try_poly = [&](int layer, std::vector<Vec2> pts) -> bool {
            prune_collinear(pts);
            if (pts.size() < 2) return false;
            for (std::size_t k = 0; k + 1 < pts.size(); ++k)
                if (!clear_seg(net_id, layer, pts[k], pts[k + 1], width)) return false;
            out.found = true;
            out.direct = true;
            out.wires.push_back({layer, width, std::move(pts)});
            return true;
        };
        for (std::size_t i = 0; i < limit; ++i) {
            const Pair& pr = pairs[i];
            const Vec2 pa = pr.a;
            const Vec2 pb = pr.b;
            if (norm(pb - pa) <= 0.05) continue;
            if (octilinear_seg(pa, pb) && try_poly(pr.layer, {pa, pb})) return out;
            const double diag = std::min(std::abs(pb.x - pa.x), std::abs(pb.y - pa.y));
            const double sx = pb.x >= pa.x ? 1.0 : -1.0;
            const double sy = pb.y >= pa.y ? 1.0 : -1.0;
            if (diag > 0.05) {
                const Vec2 m1 = snap_pt({pa.x + sx * diag, pa.y + sy * diag});
                const Vec2 m2 = snap_pt({pb.x - sx * diag, pb.y - sy * diag});
                if (try_poly(pr.layer, {pa, m1, pb})) return out;
                if (try_poly(pr.layer, {pa, m2, pb})) return out;
            }
            const double cl = net_clearance(board_, net_id, opt_);
            const double step1 = snap_01um(width + cl + base_pitch_);
            const double step2 = snap_01um(step1 * 2.0);
            for (double off : {step1, -step1, step2, -step2}) {
                if (std::abs(pb.x - pa.x) >= std::abs(pb.y - pa.y)) {
                    const Vec2 p1 = snap_pt({pa.x, pa.y + off});
                    const Vec2 p2 = snap_pt({pb.x, pb.y + off});
                    if (octilinear_seg(p1, p2) && try_poly(pr.layer, {pa, p1, p2, pb})) return out;
                } else {
                    const Vec2 p1 = snap_pt({pa.x + off, pa.y});
                    const Vec2 p2 = snap_pt({pb.x + off, pb.y});
                    if (octilinear_seg(p1, p2) && try_poly(pr.layer, {pa, p1, p2, pb})) return out;
                }
            }
        }
        return out;
    }

    CandidateRoute search_slot_route(int net_id, const std::vector<Anchor>& src_anchors,
                                     const std::vector<Anchor>& dst_anchors, double width, bool allow_via,
                                     double window_margin, long long exp_limit, long long& exp_used) {
        CandidateRoute out;
        if (src_anchors.empty() || dst_anchors.empty() || exp_limit <= 0) return out;

        const int via_ps = allow_via ? net_via_padstack(net_id) : -1;
        LayerSpan via_span{-1, -1};
        if (via_ps >= 0) {
            via_span = effective_via_span(board_, board_.vias[static_cast<std::size_t>(via_ps)]);
            if (!via_span.valid(nl_)) via_span = all_layers_;
        }

        std::vector<int> active_layers;
        if (via_ps >= 0) {
            for (int l = 0; l < nl_; ++l) {
                if (!via_touches_layer(via_span, l)) continue;
                if (pol_on_ && !pol_.is_layer_allowed(net_id, l)) continue;
                active_layers.push_back(l);
            }
        } else {
            std::set<int> sl, dl;
            for (const auto& a : src_anchors) sl.insert(a.layer);
            for (const auto& a : dst_anchors) dl.insert(a.layer);
            for (int l : sl)
                if (dl.count(l) && (!pol_on_ || pol_.is_layer_allowed(net_id, l))) active_layers.push_back(l);
        }
        if (active_layers.empty()) return out;

        std::map<int, int> layer_to_idx;
        for (std::size_t li = 0; li < active_layers.size(); ++li)
            layer_to_idx[active_layers[li]] = static_cast<int>(li);

        double best_d2 = std::numeric_limits<double>::infinity();
        Vec2 best_a = src_anchors.front().pos;
        Vec2 best_b = dst_anchors.front().pos;
        for (const auto& sa : src_anchors) {
            if (!layer_to_idx.count(sa.layer)) continue;
            for (const auto& da : dst_anchors) {
                if (!layer_to_idx.count(da.layer)) continue;
                const double dx = sa.pos.x - da.pos.x;
                const double dy = sa.pos.y - da.pos.y;
                const double d2 = dx * dx + dy * dy;
                if (d2 < best_d2) {
                    best_d2 = d2;
                    best_a = sa.pos;
                    best_b = da.pos;
                }
            }
        }
        if (!std::isfinite(best_d2)) return out;

        Box win;
        win.add(best_a);
        win.add(best_b);
        win = win.inflated(window_margin);
        if (!outline_box_.empty()) {
            win.x0 = std::max(win.x0, outline_box_.x0 - 50.0);
            win.y0 = std::max(win.y0, outline_box_.y0 - 50.0);
            win.x1 = std::min(win.x1, outline_box_.x1 + 50.0);
            win.y1 = std::min(win.y1, outline_box_.y1 + 50.0);
        }

        const double hw = width * 0.5;
        const double cl = net_clearance(board_, net_id, opt_);
        const double rcl = routed_clearance(board_, net_id, opt_);

        std::vector<std::pair<double, double>> slot_x, slot_y;
        const Box qwin = win.inflated(reach_);
        const double slot_cap = 3.0 * base_pitch_;
        for (int layer : active_layers) {
            std::vector<Box> obs;
            sidx_.query(qwin, [&](int si) {
                const StaticItem& st = statics_[static_cast<std::size_t>(si)];
                if (st.layer >= 0 && st.layer != layer) return;
                if (st.kind == StaticItem::Kind::ViaKeepout) return;
                if ((st.kind == StaticItem::Kind::Pad || st.kind == StaticItem::Kind::FixedCopper ||
                     st.kind == StaticItem::Kind::MaskKeepout) &&
                    st.net == net_id && net_id >= 0)
                    return;
                const double need = st.kind == StaticItem::Kind::Edge
                                        ? opt_.edge_clearance_um
                                        : (st.kind == StaticItem::Kind::MaskKeepout ? st.clearance
                                                                                    : std::max(cl, st.clearance));
                obs.push_back(st.shape.bbox().inflated(hw + need));
            });
            const LayerSpan lsp{layer, layer};
            dyn_->query(qwin, [&](const DynItem& other) {
                if (other.net == net_id || !spans_overlap(lsp, other.span)) return;
                const double need = std::max(rcl, routed_clearance(board_, other.net, opt_));
                obs.push_back(other.shape.bbox().inflated(hw + need));
            });
            const std::size_t obs_limit = std::min<std::size_t>(obs.size(), 96);
            for (std::size_t oi = 0; oi < obs_limit; ++oi) {
                const Box& ba = obs[oi];
                for (std::size_t oj = oi + 1; oj < obs_limit; ++oj) {
                    const Box& bb = obs[oj];
                    if (std::min(ba.y1, bb.y1) >= std::max(ba.y0, bb.y0)) {
                        if (ba.x1 < bb.x0 && bb.x0 - ba.x1 > 0.1 && bb.x0 - ba.x1 <= slot_cap)
                            slot_x.emplace_back(bb.x0 - ba.x1, snap_01um((ba.x1 + bb.x0) * 0.5));
                        else if (bb.x1 < ba.x0 && ba.x0 - bb.x1 > 0.1 && ba.x0 - bb.x1 <= slot_cap)
                            slot_x.emplace_back(ba.x0 - bb.x1, snap_01um((bb.x1 + ba.x0) * 0.5));
                    }
                    if (std::min(ba.x1, bb.x1) >= std::max(ba.x0, bb.x0)) {
                        if (ba.y1 < bb.y0 && bb.y0 - ba.y1 > 0.1 && bb.y0 - ba.y1 <= slot_cap)
                            slot_y.emplace_back(bb.y0 - ba.y1, snap_01um((ba.y1 + bb.y0) * 0.5));
                        else if (bb.y1 < ba.y0 && ba.y0 - bb.y1 > 0.1 && ba.y0 - bb.y1 <= slot_cap)
                            slot_y.emplace_back(ba.y0 - bb.y1, snap_01um((bb.y1 + ba.y0) * 0.5));
                    }
                }
            }
        }

        std::vector<double> ax, ay;
        for (const auto& sa : src_anchors) {
            if (layer_to_idx.count(sa.layer) && win.contains(sa.pos)) {
                ax.push_back(sa.pos.x);
                ay.push_back(sa.pos.y);
            }
        }
        for (const auto& da : dst_anchors) {
            if (layer_to_idx.count(da.layer) && win.contains(da.pos)) {
                ax.push_back(da.pos.x);
                ay.push_back(da.pos.y);
            }
        }
        const std::vector<double> xs = build_axis(std::move(ax), std::move(slot_x), win.x0, win.x1, base_pitch_);
        const std::vector<double> ys = build_axis(std::move(ay), std::move(slot_y), win.y0, win.y1, base_pitch_);
        if (xs.empty() || ys.empty()) return out;

        const int nx = static_cast<int>(xs.size());
        const int ny = static_cast<int>(ys.size());
        const int nl_act = static_cast<int>(active_layers.size());
        const int plane_sz = nx * ny;
        const std::size_t total_nodes = static_cast<std::size_t>(nl_act) * static_cast<std::size_t>(plane_sz);
        auto make_id = [nx, plane_sz](int li, int gx, int gy) { return li * plane_sz + gy * nx + gx; };
        auto node_pt = [&](int id) -> Vec2 {
            const int rem = id % plane_sz;
            return {xs[static_cast<std::size_t>(rem % nx)], ys[static_cast<std::size_t>(rem / nx)]};
        };
        auto nearest_idx = [](const std::vector<double>& arr, double v) -> int {
            auto it = std::lower_bound(arr.begin(), arr.end(), v);
            if (it == arr.end()) return static_cast<int>(arr.size()) - 1;
            if (it == arr.begin()) return 0;
            const auto prev = std::prev(it);
            return (v - *prev <= *it - v) ? static_cast<int>(prev - arr.begin()) : static_cast<int>(it - arr.begin());
        };

        std::vector<std::int8_t> pt_ok(total_nodes, -1);
        std::vector<std::int8_t> via_ok(static_cast<std::size_t>(plane_sz), -1);
        auto vertex_clear = [&](int id) -> bool {
            std::int8_t& slot = pt_ok[static_cast<std::size_t>(id)];
            if (slot < 0) {
                const int li = id / plane_sz;
                const Vec2 pt = node_pt(id);
                slot = clear_seg(net_id, active_layers[static_cast<std::size_t>(li)], pt, pt, width) ? 1 : 0;
            }
            return slot == 1;
        };
        auto site_via_clear = [&](int xy) -> bool {
            if (via_ps < 0) return false;
            std::int8_t& slot = via_ok[static_cast<std::size_t>(xy)];
            if (slot < 0) {
                const Vec2 pt{xs[static_cast<std::size_t>(xy % nx)], ys[static_cast<std::size_t>(xy / nx)]};
                slot = clear_via(net_id, pt, via_ps) ? 1 : 0;
            }
            return slot == 1;
        };

        std::vector<std::uint8_t> is_goal(total_nodes, 0);
        std::vector<Vec2> goal_pts;
        std::vector<int> start_ids;
        for (const auto& sa : src_anchors) {
            auto it = layer_to_idx.find(sa.layer);
            if (it == layer_to_idx.end() || !win.contains(sa.pos)) continue;
            const int gx = nearest_idx(xs, sa.pos.x);
            const int gy = nearest_idx(ys, sa.pos.y);
            if (std::abs(xs[static_cast<std::size_t>(gx)] - sa.pos.x) > 1.0 ||
                std::abs(ys[static_cast<std::size_t>(gy)] - sa.pos.y) > 1.0)
                continue;
            const int id = make_id(it->second, gx, gy);
            if (vertex_clear(id)) start_ids.push_back(id);
        }
        for (const auto& da : dst_anchors) {
            auto it = layer_to_idx.find(da.layer);
            if (it == layer_to_idx.end() || !win.contains(da.pos)) continue;
            const int gx = nearest_idx(xs, da.pos.x);
            const int gy = nearest_idx(ys, da.pos.y);
            if (std::abs(xs[static_cast<std::size_t>(gx)] - da.pos.x) > 1.0 ||
                std::abs(ys[static_cast<std::size_t>(gy)] - da.pos.y) > 1.0)
                continue;
            const int id = make_id(it->second, gx, gy);
            if (vertex_clear(id) && !is_goal[static_cast<std::size_t>(id)]) {
                is_goal[static_cast<std::size_t>(id)] = 1;
                goal_pts.push_back(node_pt(id));
            }
        }
        if (start_ids.empty() || goal_pts.empty()) return out;

        auto heur = [&](Vec2 p) -> double {
            double best = std::numeric_limits<double>::infinity();
            for (const Vec2& gp : goal_pts) {
                const double dx = std::abs(p.x - gp.x);
                const double dy = std::abs(p.y - gp.y);
                const double d = std::max(dx, dy) + (kSqrt2 - 1.0) * std::min(dx, dy);
                if (d < best) best = d;
            }
            return best;
        };

        struct HeapItem {
            double f = 0.0;
            double g = 0.0;
            int id = 0;
            bool operator>(const HeapItem& o) const {
                if (f != o.f) return f > o.f;
                if (g != o.g) return g > o.g;
                return id > o.id;
            }
        };

        std::vector<double> g_cost(total_nodes, std::numeric_limits<double>::infinity());
        std::vector<int> prev_node(total_nodes, -1);
        std::vector<std::uint8_t> prev_bend(total_nodes, 0);
        std::vector<std::uint8_t> closed(total_nodes, 0);
        std::priority_queue<HeapItem, std::vector<HeapItem>, std::greater<HeapItem>> open;

        std::sort(start_ids.begin(), start_ids.end());
        start_ids.erase(std::unique(start_ids.begin(), start_ids.end()), start_ids.end());
        for (int sid : start_ids) {
            g_cost[static_cast<std::size_t>(sid)] = 0.0;
            open.push({kAStarWeight * heur(node_pt(sid)), 0.0, sid});
        }

        constexpr int kDx[8] = {1, -1, 0, 0, 1, 1, -1, -1};
        constexpr int kDy[8] = {0, 0, 1, -1, 1, -1, 1, -1};
        int goal_hit = -1;
        long long local_exp = 0;

        while (!open.empty() && local_exp < exp_limit) {
            if (local_exp % 256 == 0 && stopped()) break;
            const HeapItem cur = open.top();
            open.pop();
            const std::size_t u = static_cast<std::size_t>(cur.id);
            if (closed[u]) continue;
            closed[u] = 1;
            ++local_exp;
            if (is_goal[u]) {
                goal_hit = cur.id;
                break;
            }
            const int li = cur.id / plane_sz;
            const int xy = cur.id % plane_sz;
            const int gx = xy % nx;
            const int gy = xy / nx;
            const int layer = active_layers[static_cast<std::size_t>(li)];
            const Vec2 pa = node_pt(cur.id);

            for (int dir = 0; dir < 8; ++dir) {
                const int nx_i = gx + kDx[dir];
                const int ny_i = gy + kDy[dir];
                if (nx_i < 0 || nx_i >= nx || ny_i < 0 || ny_i >= ny) continue;
                const int nid = make_id(li, nx_i, ny_i);
                const std::size_t nu = static_cast<std::size_t>(nid);
                if (closed[nu] || !vertex_clear(nid)) continue;
                const Vec2 pb = node_pt(nid);
                std::uint8_t bend = 0;
                double step_len = 0.0;
                if (kDx[dir] == 0 || kDy[dir] == 0) {
                    if (!clear_seg(net_id, layer, pa, pb, width)) continue;
                    step_len = norm(pb - pa);
                } else {
                    const double dx = std::abs(pb.x - pa.x);
                    const double dy = std::abs(pb.y - pa.y);
                    const double diag = std::min(dx, dy);
                    const double sx = pb.x > pa.x ? 1.0 : -1.0;
                    const double sy = pb.y > pa.y ? 1.0 : -1.0;
                    if (std::abs(dx - dy) <= 0.15) {
                        if (!clear_seg(net_id, layer, pa, pb, width)) continue;
                        step_len = norm(pb - pa);
                    } else {
                        const Vec2 m1 = snap_pt({pa.x + sx * diag, pa.y + sy * diag});
                        const Vec2 m2 = snap_pt({pb.x - sx * diag, pb.y - sy * diag});
                        if (clear_seg(net_id, layer, pa, m1, width) && clear_seg(net_id, layer, m1, pb, width)) {
                            bend = 1;
                            step_len = norm(m1 - pa) + norm(pb - m1);
                        } else if (clear_seg(net_id, layer, pa, m2, width) && clear_seg(net_id, layer, m2, pb, width)) {
                            bend = 2;
                            step_len = norm(m2 - pa) + norm(pb - m2);
                        } else {
                            continue;
                        }
                    }
                }
                const double ng = cur.g + step_len;
                if (ng + 1e-6 < g_cost[nu]) {
                    g_cost[nu] = ng;
                    prev_node[nu] = cur.id;
                    prev_bend[nu] = bend;
                    open.push({ng + kAStarWeight * heur(pb), ng, nid});
                }
            }

            if (via_ps >= 0 && nl_act > 1 && site_via_clear(xy)) {
                for (int nli = 0; nli < nl_act; ++nli) {
                    if (nli == li) continue;
                    const int nid = make_id(nli, gx, gy);
                    const std::size_t nu = static_cast<std::size_t>(nid);
                    if (closed[nu] || !vertex_clear(nid)) continue;
                    const double ng = cur.g + kViaPenaltyUm;
                    if (ng + 1e-6 < g_cost[nu]) {
                        g_cost[nu] = ng;
                        prev_node[nu] = cur.id;
                        prev_bend[nu] = 0;
                        open.push({ng + kAStarWeight * heur(pa), ng, nid});
                    }
                }
            }
        }
        exp_used += local_exp;
        if (goal_hit < 0) return out;

        std::vector<int> rev;
        for (int c = goal_hit; c >= 0; c = prev_node[static_cast<std::size_t>(c)]) rev.push_back(c);
        std::reverse(rev.begin(), rev.end());
        if (rev.size() < 2) return out;

        std::vector<RoutedWire> wires;
        std::vector<RoutedVia> vias;
        std::vector<Vec2> cur_pts;
        int cur_layer = active_layers[static_cast<std::size_t>(rev.front() / plane_sz)];
        cur_pts.push_back(node_pt(rev.front()));

        auto flush_wire = [&]() {
            prune_collinear(cur_pts);
            if (cur_pts.size() >= 2) {
                for (int pass = 0; pass < 2; ++pass) {
                    bool shortened = false;
                    std::vector<Vec2> simp;
                    simp.push_back(cur_pts.front());
                    std::size_t idx = 0;
                    while (idx + 1 < cur_pts.size()) {
                        std::size_t best_j = idx + 1;
                        std::vector<Vec2> repl{cur_pts[idx + 1]};
                        for (std::size_t j = cur_pts.size() - 1; j > idx + 1; --j) {
                            const Vec2 a = cur_pts[idx];
                            const Vec2 b = cur_pts[j];
                            if (octilinear_seg(a, b) && clear_seg(net_id, cur_layer, a, b, width)) {
                                best_j = j;
                                repl = {b};
                                shortened = true;
                                break;
                            }
                            const double diag = std::min(std::abs(b.x - a.x), std::abs(b.y - a.y));
                            if (diag > 0.05) {
                                const double sx = b.x > a.x ? 1.0 : -1.0;
                                const double sy = b.y > a.y ? 1.0 : -1.0;
                                const Vec2 m1 = snap_pt({a.x + sx * diag, a.y + sy * diag});
                                const Vec2 m2 = snap_pt({b.x - sx * diag, b.y - sy * diag});
                                if (clear_seg(net_id, cur_layer, a, m1, width) && clear_seg(net_id, cur_layer, m1, b, width)) {
                                    best_j = j;
                                    repl = {m1, b};
                                    shortened = true;
                                    break;
                                }
                                if (clear_seg(net_id, cur_layer, a, m2, width) && clear_seg(net_id, cur_layer, m2, b, width)) {
                                    best_j = j;
                                    repl = {m2, b};
                                    shortened = true;
                                    break;
                                }
                            }
                        }
                        for (const Vec2& p : repl)
                            if (norm(p - simp.back()) > 0.05) simp.push_back(p);
                        idx = best_j;
                    }
                    prune_collinear(simp);
                    cur_pts = std::move(simp);
                    if (!shortened) break;
                }
                wires.push_back({cur_layer, width, std::move(cur_pts)});
            }
            cur_pts.clear();
        };

        for (std::size_t ri = 1; ri < rev.size(); ++ri) {
            const int prev_id = rev[ri - 1];
            const int cur_id = rev[ri];
            const int prev_li = prev_id / plane_sz;
            const int cur_li = cur_id / plane_sz;
            const Vec2 pa = node_pt(prev_id);
            const Vec2 pb = node_pt(cur_id);
            if (prev_li != cur_li) {
                flush_wire();
                vias.push_back({via_ps, pa});
                cur_layer = active_layers[static_cast<std::size_t>(cur_li)];
                cur_pts.push_back(pb);
                continue;
            }
            const std::uint8_t bend = prev_bend[static_cast<std::size_t>(cur_id)];
            if (bend != 0) {
                const double diag = std::min(std::abs(pb.x - pa.x), std::abs(pb.y - pa.y));
                const double sx = pb.x > pa.x ? 1.0 : -1.0;
                const double sy = pb.y > pa.y ? 1.0 : -1.0;
                const Vec2 mid = (bend == 1) ? snap_pt({pa.x + sx * diag, pa.y + sy * diag})
                                             : snap_pt({pb.x - sx * diag, pb.y - sy * diag});
                if (norm(mid - cur_pts.back()) > 0.05) cur_pts.push_back(mid);
            }
            if (norm(pb - cur_pts.back()) > 0.05) cur_pts.push_back(pb);
        }
        flush_wire();

        if (wires.empty() && vias.empty()) return out;
        for (const auto& w : wires) {
            for (std::size_t k = 0; k + 1 < w.pts.size(); ++k)
                if (!clear_seg(net_id, w.layer, w.pts[k], w.pts[k + 1], w.width)) return out;
        }
        for (const auto& v : vias)
            if (!clear_via(net_id, v.pos, v.padstack)) return out;

        out.found = true;
        out.direct = false;
        out.wires = std::move(wires);
        out.vias = std::move(vias);
        return out;
    }

    bool find_disconnected_anchors(const RouteResult& result, int net_id, std::vector<Anchor>& src_anchors,
                                   std::vector<Anchor>& dst_anchors) const {
        src_anchors.clear();
        dst_anchors.clear();
        const Net& bn = board_.nets[static_cast<std::size_t>(net_id)];
        std::vector<int> onboard;
        const auto copper = collect_net_copper(board_, result, net_id, onboard);
        if (onboard.size() < 2) return false;
        const auto roots = compute_copper_roots(copper, bn.pads.size());

        std::map<int, int> pad_counts;
        std::vector<std::uint8_t> seen_pad(bn.pads.size(), 0);
        for (std::size_t i = 0; i < copper.size(); ++i) {
            if (copper[i].pad_k < 0) continue;
            const std::size_t pk = static_cast<std::size_t>(copper[i].pad_k);
            if (seen_pad[pk]) continue;
            seen_pad[pk] = 1;
            ++pad_counts[roots[i]];
        }
        if (pad_counts.size() < 2) return false;

        int main_root = -1;
        int main_cnt = -1;
        for (const auto& [rt, cnt] : pad_counts) {
            if (cnt > main_cnt || (cnt == main_cnt && rt < main_root)) {
                main_cnt = cnt;
                main_root = rt;
            }
        }
        int open_root = -1;
        for (const auto& [rt, cnt] : pad_counts) {
            (void)cnt;
            if (rt != main_root) {
                open_root = rt;
                break;
            }
        }
        if (open_root < 0) return false;

        auto push_anchors = [&](const NetCopperItem& item, std::vector<Anchor>& dst) {
            std::vector<Vec2> pts;
            if (item.pad_k >= 0) {
                const Pad& pad = board_.pads[static_cast<std::size_t>(bn.pads[static_cast<std::size_t>(item.pad_k)])];
                const Box bb = item.shape.bbox();
                Vec2 pt = point_in_shape(pad.pos, item.shape) ? pad.pos
                                                              : Vec2{(bb.x0 + bb.x1) * 0.5, (bb.y0 + bb.y1) * 0.5};
                const Vec2 qpt = snap_pt(pt);
                if (point_in_shape(qpt, item.shape)) pt = qpt;
                pts.push_back(pt);
            } else if (item.shape.kind == Shape::Kind::Capsule) {
                pts.push_back(snap_pt(item.shape.a));
                pts.push_back(snap_pt(item.shape.b));
            } else if (item.shape.kind == Shape::Kind::Circle) {
                pts.push_back(snap_pt(item.shape.a));
            }
            for (int l = item.span.from; l <= item.span.to; ++l) {
                if (l < 0 || l >= nl_) continue;
                for (const Vec2& p : pts) dst.push_back({l, p});
            }
        };

        for (std::size_t i = 0; i < copper.size(); ++i) {
            if (roots[i] == open_root) push_anchors(copper[i], src_anchors);
            else if (pad_counts.count(roots[i]) != 0) push_anchors(copper[i], dst_anchors);
        }
        return !src_anchors.empty() && !dst_anchors.empty();
    }

    template <typename ApplyFn>
    bool commit_with_gate(ImprovementGate& gate, std::string_view step_name, RouteResult& result,
                          const std::vector<int>& touched_nets, ApplyFn&& apply_fn) const {
        RouteResult trial = result;
        apply_fn(trial);

        // The first net must join two groups of pads. A shorter GND route alone cannot pass this check.
        const int target = touched_nets.front();
        auto component_count = [](const std::map<int, int>& pads) {
            std::set<int> roots;
            for (const auto& pad : pads) roots.insert(pad.second);
            return roots.size();
        };
        std::map<int, std::map<int, int>> before_maps, after_maps;
        for (int ni : touched_nets) {
            before_maps[ni] = pad_component_map(board_, result, ni);
            after_maps[ni] = pad_component_map(board_, trial, ni);
        }
        if (component_count(after_maps.at(target)) >= component_count(before_maps.at(target))) return false;
        auto& recovered = trial.nets[static_cast<std::size_t>(target)];
        ++recovered.connections_routed;
        if (recovered.connections_routed == recovered.connections) recovered.issues.clear();

        auto grade_fn = [&](const RouteResult& r, const auto& maps) -> BoardGrade {
            BoardGrade g;
            const auto viols = verify_routes_raw(board_, r, opt_);
            g.drc_violations = static_cast<int>(viols.size());
            g.violation_ids.reserve(viols.size());
            for (const auto& v : viols)
                g.violation_ids.push_back(v.what + ":" + std::to_string(v.net_a) + ":" + std::to_string(v.net_b));
            int total_conns = 0;
            int routed_conns = 0;
            int vias = 0;
            double wire_um = 0.0;
            for (const auto& nr : r.nets) {
                total_conns += nr.connections;
                routed_conns += nr.connections_routed;
                vias += static_cast<int>(nr.vias.size());
                for (const auto& w : nr.wires)
                    for (std::size_t k = 0; k + 1 < w.pts.size(); ++k) wire_um += norm(w.pts[k + 1] - w.pts[k]);
            }
            g.total_connections = total_conns;
            g.routed_connections = routed_conns;
            g.unrouted_connections = std::max(0, total_conns - routed_conns);
            g.via_count = vias;
            g.total_wirelength_um = wire_um;
            g.objective_score = wire_um + static_cast<double>(vias) * 1000.0;
            for (int ni : touched_nets)
                append_preserved_pairs(ni, before_maps.at(ni), maps.at(ni), g.connected_pair_ids);
            return g;
        };

        const auto before = grade_fn(result, before_maps);
        const auto after = grade_fn(trial, after_maps);
        if (!gate.evaluate(step_name, before, after).accepted || stopped()) return false;
        result = std::move(trial);
        return true;
    }

private:
    // Use the same fixed copper for anchors, static obstacles and verification.
    std::unique_ptr<Board> written_;
    const Board& board_;
    const RouterOptions& opt_;
    const std::function<bool()>& stop_;
    int nl_ = 0;
    LayerSpan all_layers_{0, 0};
    PolicyContext pol_;
    bool pol_on_ = false;
    double rm_ = 1.0;
    std::vector<StaticItem> statics_;
    SpatialIndex sidx_;
    Box board_area_;
    Box outline_box_;
    double reach_ = 0.0;
    double base_pitch_ = 100.0;
    std::unique_ptr<DynCopperIndex> dyn_;
    std::vector<std::vector<std::vector<int>>> wire_seg_ids_;
};

void replace_gnd_wire_segment(NetRoute& gnd_nr, std::size_t wi, int seg_k, const CandidateRoute& repl) {
    RoutedWire orig = std::move(gnd_nr.wires[wi]);
    gnd_nr.wires.erase(gnd_nr.wires.begin() + static_cast<std::ptrdiff_t>(wi));
    if (seg_k >= 0) {
        const std::size_t sk = static_cast<std::size_t>(seg_k);
        if (sk >= 1) {
            RoutedWire pre;
            pre.layer = orig.layer;
            pre.width = orig.width;
            pre.pts.assign(orig.pts.begin(), orig.pts.begin() + static_cast<std::ptrdiff_t>(sk + 1));
            gnd_nr.wires.push_back(std::move(pre));
        }
        if (sk + 2 < orig.pts.size()) {
            RoutedWire suf;
            suf.layer = orig.layer;
            suf.width = orig.width;
            suf.pts.assign(orig.pts.begin() + static_cast<std::ptrdiff_t>(sk + 1), orig.pts.end());
            gnd_nr.wires.push_back(std::move(suf));
        }
    }
    for (const auto& w : repl.wires) gnd_nr.wires.push_back(w);
    for (const auto& v : repl.vias) gnd_nr.vias.push_back(v);
}

}  // namespace

int post_smooth_clear_path_recovery(const Board& board, RouteResult& result, const RouterOptions& opt,
                                    RecoveryCopper copper, const std::function<bool()>& stop) {
    auto& stats = result.clear_path_recovery;
    if (result.nets.empty() || board.nets.empty() || board.layers.empty()) return 0;

    const std::size_t num_nets = std::min(board.nets.size(), result.nets.size());
    std::vector<int> open_nets;
    for (std::size_t ni = 0; ni < num_nets; ++ni) {
        if (excluded(opt, board.nets[ni].name, result.nets[ni])) continue;
        const NetRoute& nr = result.nets[ni];
        if (nr.connections <= 0 || nr.connections_routed >= nr.connections) continue;
        open_nets.push_back(static_cast<int>(ni));
    }
    if (open_nets.empty()) return 0;

    ExactRecoveryContext ctx(board, result, opt, copper, stop);
    if (!ctx.ready()) return 0;

    ImprovementGate gate;
    long long exp_used = 0;
    for (int net_id : open_nets) {
        if (exp_used >= kPostSmoothTotalExp || ctx.stopped()) break;
        if (ctx.policy_on() && ctx.policy().is_kelvin_net(net_id)) continue;
        ++stats.nets_checked;

        const std::size_t uni = static_cast<std::size_t>(net_id);
        const double w_nom = ctx.net_nominal_width(net_id);
        const double w_neck = ctx.net_neck_width(net_id);
        std::vector<double> widths{w_nom};
        if (w_neck < w_nom - 1e-6) widths.push_back(w_neck);

        while (result.nets[uni].connections_routed < result.nets[uni].connections && exp_used < kPostSmoothTotalExp) {
            std::vector<Anchor> src_a, dst_a;
            if (!ctx.find_disconnected_anchors(result, net_id, src_a, dst_a)) break;
            ++stats.attempts;

            CandidateRoute cand;
            for (double w : widths) {
                cand = ctx.try_direct(net_id, src_a, dst_a, w);
                if (cand.found) break;
                const long long budget = std::min(kPostSmoothSearchExp, kPostSmoothTotalExp - exp_used);
                cand = ctx.search_slot_route(net_id, src_a, dst_a, w, false, 3000.0, budget, exp_used);
                if (cand.found) break;
                const long long via_budget = std::min(kPostSmoothSearchExp, kPostSmoothTotalExp - exp_used);
                cand = ctx.search_slot_route(net_id, src_a, dst_a, w, true, 3000.0, via_budget, exp_used);
                if (cand.found) break;
            }
            if (!cand.found) break;

            const bool accepted = ctx.commit_with_gate(
                gate, "post_smooth_clear_path_recovery", result, {net_id}, [&](RouteResult& r) {
                    NetRoute& nr = r.nets[uni];
                    for (const auto& w : cand.wires) nr.wires.push_back(w);
                    for (const auto& v : cand.vias) nr.vias.push_back(v);
                });

            if (accepted) {
                ++stats.gate_accepted;
                ++stats.connections_gained;
                if (cand.direct) ++stats.direct_hits;
                else ++stats.search_hits;
                stats.vias_added += static_cast<int>(cand.vias.size());
                ctx.add_route_dyn(net_id, cand);
            } else {
                ++stats.gate_rejected;
                break;
            }
        }
    }
    stats.expansions = exp_used;
    return stats.connections_gained;
}

int gnd_conegotiate_bcu(const Board& board, RouteResult& result, const RouterOptions& opt,
                        RecoveryCopper copper, const std::function<bool()>& stop) {
    auto& stats = result.gnd_conegotiate;
    const int bcu_layer = find_bottom_layer(board);
    if (bcu_layer < 0 || result.nets.empty() || board.nets.empty()) return 0;

    const std::size_t num_nets = std::min(board.nets.size(), result.nets.size());
    std::vector<int> gnd_nets;
    std::vector<int> open_nets;
    for (std::size_t ni = 0; ni < num_nets; ++ni) {
        if (excluded(opt, board.nets[ni].name, result.nets[ni])) continue;
        if (is_gnd_net_name(board.nets[ni].name)) {
            gnd_nets.push_back(static_cast<int>(ni));
            continue;
        }
        const NetRoute& nr = result.nets[ni];
        if (nr.connections <= 0 || nr.connections_routed >= nr.connections) continue;
        open_nets.push_back(static_cast<int>(ni));
    }
    if (gnd_nets.empty() || open_nets.empty()) return 0;

    ExactRecoveryContext ctx(board, result, opt, copper, stop);
    if (!ctx.ready()) return 0;

    ImprovementGate gate;
    long long exp_used = 0;

    struct GndSegCand {
        int gnd_net = -1;
        std::size_t wi = 0;
        int seg_k = -1;
        Vec2 p0;
        Vec2 p1;
        double width = 0.0;
        double dist = 0.0;
        std::vector<int> dyn_ids;
    };

    for (int sig_net : open_nets) {
        if (exp_used >= kGndTotalExp || ctx.stopped()) break;
        if (ctx.policy_on() && ctx.policy().is_kelvin_net(sig_net)) continue;
        ++stats.nets_checked;

        const std::size_t suni = static_cast<std::size_t>(sig_net);
        const double w_nom = ctx.net_nominal_width(sig_net);
        const double w_neck = ctx.net_neck_width(sig_net);
        std::vector<double> sig_widths{w_nom};
        if (w_neck < w_nom - 1e-6) sig_widths.push_back(w_neck);

        while (result.nets[suni].connections_routed < result.nets[suni].connections && exp_used < kGndTotalExp) {
            std::vector<Anchor> src_a, dst_a;
            if (!ctx.find_disconnected_anchors(result, sig_net, src_a, dst_a)) break;

            double best_d2 = std::numeric_limits<double>::infinity();
            Vec2 best_pa = src_a.front().pos;
            Vec2 best_pb = dst_a.front().pos;
            for (const auto& sa : src_a) {
                for (const auto& da : dst_a) {
                    const double dx = sa.pos.x - da.pos.x;
                    const double dy = sa.pos.y - da.pos.y;
                    const double d2 = dx * dx + dy * dy;
                    if (d2 < best_d2) {
                        best_d2 = d2;
                        best_pa = sa.pos;
                        best_pb = da.pos;
                    }
                }
            }
            Box corridor;
            corridor.add(best_pa);
            corridor.add(best_pb);
            corridor = corridor.inflated(3000.0);

            std::vector<GndSegCand> cands;
            const auto& seg_ids = ctx.wire_seg_ids();
            for (int gni : gnd_nets) {
                if (ctx.policy_on() && ctx.policy().is_kelvin_net(gni)) continue;
                const std::size_t guni = static_cast<std::size_t>(gni);
                const NetRoute& gnr = result.nets[guni];
                for (std::size_t wi = 0; wi < gnr.wires.size(); ++wi) {
                    const RoutedWire& w = gnr.wires[wi];
                    if (w.layer != bcu_layer || w.pts.size() < 2) continue;
                    double wire_len = 0.0;
                    double min_wire_dist = std::numeric_limits<double>::infinity();
                    bool any_in = false;
                    for (std::size_t k = 0; k + 1 < w.pts.size(); ++k) {
                        const Vec2 a = w.pts[k];
                        const Vec2 b = w.pts[k + 1];
                        wire_len += norm(b - a);
                        Box sb;
                        sb.add(a);
                        sb.add(b);
                        if (sb.x1 < corridor.x0 || corridor.x1 < sb.x0 || sb.y1 < corridor.y0 || corridor.y1 < sb.y0)
                            continue;
                        any_in = true;
                        const double d = dist_seg_to_seg_2d(a, b, best_pa, best_pb);
                        min_wire_dist = std::min(min_wire_dist, d);
                        if (wi < seg_ids[guni].size() && k < seg_ids[guni][wi].size()) {
                            cands.push_back({gni, wi, static_cast<int>(k), snap_pt(a), snap_pt(b), w.width, d,
                                             {seg_ids[guni][wi][k]}});
                        }
                    }
                    if (any_in && w.pts.size() >= 3 && wire_len <= 6000.0 && wi < seg_ids[guni].size() &&
                        !seg_ids[guni][wi].empty()) {
                        cands.push_back({gni, wi, -1, snap_pt(w.pts.front()), snap_pt(w.pts.back()), w.width,
                                         min_wire_dist, seg_ids[guni][wi]});
                    }
                }
            }
            if (cands.empty()) break;

            std::sort(cands.begin(), cands.end(), [](const GndSegCand& x, const GndSegCand& y) {
                if (x.dist != y.dist) return x.dist < y.dist;
                if (x.gnd_net != y.gnd_net) return x.gnd_net < y.gnd_net;
                if (x.wi != y.wi) return x.wi < y.wi;
                return x.seg_k < y.seg_k;
            });
            if (cands.size() > kMaxGndCandidatesPerNet) cands.resize(kMaxGndCandidatesPerNet);

            bool gained_one = false;
            for (const auto& cand : cands) {
                if (exp_used >= kGndTotalExp || ctx.stopped()) break;
                ++stats.gnd_segments_tested;

                ctx.set_ids_alive(cand.dyn_ids, false);
                CandidateRoute sig_route;
                for (double sw : sig_widths) {
                    sig_route = ctx.try_direct(sig_net, src_a, dst_a, sw);
                    if (sig_route.found) break;
                    const long long sbud = std::min(kGndSigSearchExp, kGndTotalExp - exp_used);
                    sig_route = ctx.search_slot_route(sig_net, src_a, dst_a, sw, true, 3500.0, sbud, exp_used);
                    if (sig_route.found) break;
                }
                if (!sig_route.found) {
                    ctx.set_ids_alive(cand.dyn_ids, true);
                    continue;
                }
                // Restore GND to check that the signal needs this space.
                ctx.set_ids_alive(cand.dyn_ids, true);
                const bool needed_gnd_lift = !ctx.route_clear(sig_net, sig_route);
                if (!needed_gnd_lift) continue;
                ctx.set_ids_alive(cand.dyn_ids, false);
                ++stats.signal_routes_found;

                const std::vector<int> temp_sig_ids = ctx.add_route_dyn(sig_net, sig_route);
                const std::vector<Anchor> gsrc{{bcu_layer, cand.p0}};
                const std::vector<Anchor> gdst{{bcu_layer, cand.p1}};

                CandidateRoute gnd_route = ctx.try_direct(cand.gnd_net, gsrc, gdst, cand.width);
                if (!gnd_route.found && exp_used < kGndTotalExp) {
                    const long long gbud = std::min(kGndRerouteExp, kGndTotalExp - exp_used);
                    gnd_route = ctx.search_slot_route(cand.gnd_net, gsrc, gdst, cand.width, false, 3500.0, gbud, exp_used);
                }
                if (!gnd_route.found && exp_used < kGndTotalExp) {
                    const long long gbud = std::min(kGndRerouteExp, kGndTotalExp - exp_used);
                    gnd_route = ctx.search_slot_route(cand.gnd_net, gsrc, gdst, cand.width, true, 3500.0, gbud, exp_used);
                }

                ctx.set_ids_alive(temp_sig_ids, false);
                ctx.set_ids_alive(cand.dyn_ids, true);

                if (!gnd_route.found) continue;
                ++stats.gnd_reroutes_found;

                const std::size_t guni = static_cast<std::size_t>(cand.gnd_net);
                const bool accepted = ctx.commit_with_gate(
                    gate, "gnd_conegotiate_bcu", result, {sig_net, cand.gnd_net}, [&](RouteResult& r) {
                        NetRoute& snr = r.nets[suni];
                        for (const auto& w : sig_route.wires) snr.wires.push_back(w);
                        for (const auto& v : sig_route.vias) snr.vias.push_back(v);
                        replace_gnd_wire_segment(r.nets[guni], cand.wi, cand.seg_k, gnd_route);
                    });

                if (accepted) {
                    ++stats.gate_accepted;
                    ++stats.connections_gained;
                    stats.vias_added +=
                        static_cast<int>(sig_route.vias.size()) + static_cast<int>(gnd_route.vias.size());
                    ctx.rebuild_dyn(result);
                    gained_one = true;
                    break;
                }
                ++stats.gate_rejected;
            }
            if (!gained_one) break;
        }
    }
    stats.expansions = exp_used;
    return stats.connections_gained;
}

}  // namespace kr::detail
