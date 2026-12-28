// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/widen_kept.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <locale>
#include <map>
#include <set>
#include <sstream>
#include <unordered_map>
#include <utility>
#include <vector>

#include "kr/board.hpp"
#include "kr/board_audit.hpp"
#include "kr/router.hpp"
#include "kr/via_spans.hpp"
#include "existing.hpp"
#include "obstacles.hpp"

namespace kr {

namespace {

constexpr double kMinWidthGainUm = 1e-6;
constexpr double kWidthTolUm = 1e-6;
constexpr double kClearanceCheckTolUm = 1e-9;
constexpr double kTouchConnTolUm = 1e-6;

bool parse_strict_positive_double(const std::string& text, double& value) {
    if (text.empty()) return false;
    for (unsigned char ch : text) {
        if (std::isspace(ch)) return false;
    }
    std::size_t pos = 0;
    try {
        value = std::stod(text, &pos);
    } catch (...) {
        return false;
    }
    return pos == text.size() && std::isfinite(value) && value > 0.0;
}

std::string escape_json_string(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 2);
    out.push_back('"');
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    static const char kHex[] = "0123456789abcdef";
                    out += "\\u00";
                    out.push_back(kHex[(c >> 4) & 0xF]);
                    out.push_back(kHex[c & 0xF]);
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    out.push_back('"');
    return out;
}

double quantize_down_ses(double width_um, double upu) {
    if (!(width_um > 0.0) || !(upu > 0.0)) return 0.0;
    long long ticks = static_cast<long long>(std::floor(width_um * upu + 1e-9));
    while (ticks > 0 && static_cast<double>(ticks) / upu > width_um + 1e-12) {
        --ticks;
    }
    return ticks > 0 ? static_cast<double>(ticks) / upu : 0.0;
}

std::string layer_name_for(const Board& board, int layer) {
    if (layer >= 0 && static_cast<std::size_t>(layer) < board.layers.size()) {
        return board.layers[static_cast<std::size_t>(layer)].name;
    }
    return "layer_" + std::to_string(layer);
}

std::string net_label_for(const Board& board, int net) {
    if (net >= 0 && static_cast<std::size_t>(net) < board.nets.size()) {
        return "net " + board.nets[static_cast<std::size_t>(net)].name;
    }
    return "no net";
}

struct StaticObstacle {
    detail::StaticItem::Kind kind = detail::StaticItem::Kind::Pad;
    LayerSpan copper_span;
    LayerSpan drill_span;
    int net = -1;
    double clearance = 0.0;
    double pad_floor = 0.0;
    double drill = 0.0;
    bool pad_hole = false;
    bool is_cutout = false;
    bool claimable_mask = false;
    std::string label;
    Shape shape;
};

struct DynCopper {
    int net = -1;
    LayerSpan copper_span;
    LayerSpan drill_span;
    bool is_via = false;
    bool is_kept = false;
    double drill = 0.0;
    Shape shape;
    bool alive = true;
};

class DynamicCopperIndex {
public:
    DynamicCopperIndex(const Box& area, double bucket) : area_(area), bucket_(bucket) {
        bucket_ = detail::bucket_grid(area, bucket, nx_, ny_);
        cells_.resize(static_cast<std::size_t>(nx_) * static_cast<std::size_t>(ny_));
    }

    int add(const DynCopper& item) {
        const int id = static_cast<int>(items_.size());
        items_.push_back(item);
        seen_.push_back(0);
        visit_cells(item.shape.bbox(), [&](std::vector<int>& cell) { cell.push_back(id); });
        return id;
    }

    void remove(int id) {
        if (id >= 0 && static_cast<std::size_t>(id) < items_.size()) {
            items_[static_cast<std::size_t>(id)].alive = false;
        }
    }

    template <class Fn>
    void query(const Box& q, Fn&& fn) {
        if (++stamp_ == 0) {
            std::fill(seen_.begin(), seen_.end(), 0u);
            stamp_ = 1;
        }
        visit_cells(q, [&](const std::vector<int>& cell) {
            for (int id : cell) {
                const std::size_t idx = static_cast<std::size_t>(id);
                if (seen_[idx] == stamp_ || !items_[idx].alive) continue;
                seen_[idx] = stamp_;
                fn(items_[idx]);
            }
        });
    }

private:
    template <class Fn>
    void visit_cells(const Box& b, Fn&& fn) {
        const int x0 = cx(b.x0);
        const int x1 = cx(b.x1);
        const int y0 = cy(b.y0);
        const int y1 = cy(b.y1);
        for (int y = y0; y <= y1; ++y) {
            const std::size_t row = static_cast<std::size_t>(y) * static_cast<std::size_t>(nx_);
            for (int x = x0; x <= x1; ++x) {
                fn(cells_[row + static_cast<std::size_t>(x)]);
            }
        }
    }

    int cx(double x) const {
        return std::clamp(detail::floor_to_cell((x - area_.x0) / bucket_), 0, nx_ - 1);
    }

    int cy(double y) const {
        return std::clamp(detail::floor_to_cell((y - area_.y0) / bucket_), 0, ny_ - 1);
    }

    Box area_;
    double bucket_ = 2000.0;
    int nx_ = 1;
    int ny_ = 1;
    std::vector<std::vector<int>> cells_;
    std::vector<DynCopper> items_;
    std::vector<uint32_t> seen_;
    uint32_t stamp_ = 0;
};

struct SegmentRef {
    bool is_kept = false;
    int src_fixed_index = -1;     // index into board.fixed_wires when is_kept
    std::size_t wire_slot = 0;    // index into kept piece list or result.nets[ni].wires
    std::size_t seg_index = 0;    // segment index within polyline
    int layer = 0;
    Vec2 a;
    Vec2 b;
    double length_um = 0.0;
    double orig_width_um = 0.0;
    double cur_width_um = 0.0;
    int dyn_id = -1;
    std::string blocker;
};

struct BoardConnectivity {
    // Per net: component root for each pad index in board.nets[ni].pads (-1 if net has < 2 pads).
    std::vector<std::vector<int>> pad_components;
    int unrouted_connections = 0;
    int routed_connections = 0;
    int total_connections = 0;
};

BoardConnectivity measure_board_connectivity(const Board& board, const RouteResult& result) {
    BoardConnectivity out;
    out.pad_components.resize(board.nets.size());

    struct ConnItem {
        LayerSpan span;
        Shape shape;
        int pad = -1;
    };
    auto layer_span = [](int layer) {
        return layer < 0 ? LayerSpan{-1, -1} : LayerSpan{layer, layer};
    };

    const Board written = detail::board_as_written(board, result);
    std::vector<std::vector<const FixedWire*>> fixed_wires_by_net(board.nets.size());
    for (const FixedWire& fw : written.fixed_wires) {
        if (fw.net >= 0 && static_cast<std::size_t>(fw.net) < board.nets.size()) {
            fixed_wires_by_net[static_cast<std::size_t>(fw.net)].push_back(&fw);
        }
    }
    std::vector<std::vector<const FixedVia*>> fixed_vias_by_net(board.nets.size());
    for (const FixedVia& fv : written.fixed_vias) {
        if (fv.net >= 0 && static_cast<std::size_t>(fv.net) < board.nets.size()) {
            fixed_vias_by_net[static_cast<std::size_t>(fv.net)].push_back(&fv);
        }
    }

    for (std::size_t ni = 0; ni < board.nets.size(); ++ni) {
        const Net& net = board.nets[ni];
        if (net.pads.size() < 2) continue;

        std::vector<ConnItem> items;
        std::vector<int> on_board_pads;
        for (std::size_t k = 0; k < net.pads.size(); ++k) {
            const Pad& pad = board.pads[static_cast<std::size_t>(net.pads[k])];
            if (board.pad_place(pad) != PadPlace::OnBoard) continue;
            on_board_pads.push_back(static_cast<int>(k));
            for (const auto& cs : pad.copper) {
                items.push_back({layer_span(cs.layer), cs.shape, static_cast<int>(k)});
            }
        }
        if (on_board_pads.size() < 2) continue;

        if (ni < result.nets.size()) {
            const NetRoute& nr = result.nets[ni];
            for (const RoutedWire& w : nr.wires) {
                for (std::size_t k = 0; k + 1 < w.pts.size(); ++k) {
                    items.push_back(
                        {layer_span(w.layer), Shape::capsule(w.pts[k], w.pts[k + 1], w.width / 2.0), -1});
                }
            }
            for (const RoutedVia& v : nr.vias) {
                if (v.padstack < 0 || static_cast<std::size_t>(v.padstack) >= board.vias.size()) continue;
                const ViaPadstack& vp = board.vias[static_cast<std::size_t>(v.padstack)];
                items.push_back({effective_via_span(board, vp), Shape::circle(v.pos, vp.diameter / 2.0), -1});
            }
        }
        for (const FixedWire* fw : fixed_wires_by_net[ni]) {
            for (std::size_t k = 0; k == 0 || k + 1 < fw->pts.size(); ++k) {
                if (fw->pts.empty()) break;
                const Vec2 end = fw->pts.size() > 1 ? fw->pts[k + 1] : fw->pts[k];
                items.push_back({layer_span(fw->layer), Shape::capsule(fw->pts[k], end, fw->width / 2.0), -1});
            }
        }
        for (const FixedVia* fv : fixed_vias_by_net[ni]) {
            if (fv->padstack < 0 || static_cast<std::size_t>(fv->padstack) >= board.vias.size()) continue;
            const bool has_override = fv->layer_from >= 0 || fv->layer_to >= 0 || fv->kind != ViaKind::Through;
            const LayerSpan vspan =
                has_override ? resolve_via_span(board, *fv)
                             : effective_via_span(board, board.vias[static_cast<std::size_t>(fv->padstack)]);
            items.push_back(
                {vspan, Shape::circle(fv->pos, board.vias[static_cast<std::size_t>(fv->padstack)].diameter / 2.0), -1});
        }

        std::vector<int> parent(items.size());
        for (std::size_t i = 0; i < parent.size(); ++i) parent[i] = static_cast<int>(i);
        auto find_root = [&](int x) {
            while (parent[static_cast<std::size_t>(x)] != x) {
                parent[static_cast<std::size_t>(x)] = parent[static_cast<std::size_t>(parent[static_cast<std::size_t>(x)])];
                x = parent[static_cast<std::size_t>(x)];
            }
            return x;
        };
        auto unite = [&](int a, int b) {
            a = find_root(a);
            b = find_root(b);
            if (a != b) parent[static_cast<std::size_t>(std::max(a, b))] = std::min(a, b);
        };

        std::vector<int> first_shape(net.pads.size(), -1);
        for (std::size_t i = 0; i < items.size(); ++i) {
            const int p = items[i].pad;
            if (p < 0) continue;
            if (first_shape[static_cast<std::size_t>(p)] < 0) {
                first_shape[static_cast<std::size_t>(p)] = static_cast<int>(i);
            } else {
                unite(static_cast<int>(i), first_shape[static_cast<std::size_t>(p)]);
            }
        }

        std::vector<Box> boxes;
        boxes.reserve(items.size());
        for (const auto& it : items) boxes.push_back(it.shape.bbox());
        detail::SpatialIndex idx;
        idx.build(boxes, 2000.0);
        detail::QueryScratch scratch;
        for (std::size_t i = 0; i < items.size(); ++i) {
            const ConnItem& a = items[i];
            idx.query(boxes[i].inflated(1.0), scratch, [&](int j) {
                if (j <= static_cast<int>(i)) return;
                const ConnItem& c = items[static_cast<std::size_t>(j)];
                if (!spans_overlap(a.span, c.span)) return;
                if (dist_shape_shape(a.shape, c.shape) <= kTouchConnTolUm) {
                    unite(static_cast<int>(i), j);
                }
            });
        }

        out.pad_components[ni].assign(net.pads.size(), -1);
        std::set<int> roots;
        for (int pk : on_board_pads) {
            const int fs = first_shape[static_cast<std::size_t>(pk)];
            const int root = fs >= 0 ? find_root(fs) : -1;
            out.pad_components[ni][static_cast<std::size_t>(pk)] = root;
            if (root >= 0) roots.insert(root);
        }
        const int need_conns = static_cast<int>(on_board_pads.size()) - 1;
        const int missing = std::max(0, static_cast<int>(roots.size()) - 1);
        out.total_connections += need_conns;
        out.unrouted_connections += missing;
        out.routed_connections += (need_conns - missing);
    }
    return out;
}

std::vector<std::string> detect_broken_pad_pairs(const Board& board,
                                                 const BoardConnectivity& before,
                                                 const BoardConnectivity& after) {
    std::vector<std::string> broken;
    for (std::size_t ni = 0; ni < board.nets.size(); ++ni) {
        if (ni >= before.pad_components.size() || ni >= after.pad_components.size()) continue;
        const auto& bc = before.pad_components[ni];
        const auto& ac = after.pad_components[ni];
        if (bc.size() != ac.size() || bc.empty()) continue;
        // Map each pre-edit component root to its first seen (pad_idx, after_root).
        std::map<int, std::pair<int, int>> first_in_comp;
        for (std::size_t pk = 0; pk < bc.size(); ++pk) {
            if (bc[pk] < 0) continue;
            auto it = first_in_comp.find(bc[pk]);
            if (it == first_in_comp.end()) {
                first_in_comp.emplace(bc[pk], std::make_pair(static_cast<int>(pk), ac[pk]));
            } else if (ac[pk] != it->second.second) {
                broken.push_back(board.nets[ni].name + ":" + std::to_string(it->second.first) + "-" +
                                 std::to_string(pk));
            }
        }
    }
    return broken;
}

struct ClearanceEnv {
    const Board& board;
    RouterOptions opt_m;
    detail::PolicyContext pol;
    double rm = 0.0;
    std::vector<detail::EdgePadOutlineWindow> edge_windows;
    std::vector<StaticObstacle> statics;
    detail::SpatialIndex sidx;
    std::unique_ptr<DynamicCopperIndex> didx;
    double reach = 0.0;
    std::vector<std::pair<int, std::vector<FixedWire>>> kept_wires_by_src;
    std::vector<std::vector<SegmentRef>> net_segments;

    ClearanceEnv(const Board& b, const RouterOptions& raw_opt, const RouteResult& res,
                 const std::set<int>& target_nets)
        : board(b),
          opt_m(detail::with_margin(raw_opt)),
          pol(detail::PolicyContext::build(b, opt_m)),
          rm(detail::routed_margin(b, opt_m)),
          edge_windows(opt_m.edge_pad_windows ? detail::edge_pad_outline_windows(b, opt_m.edge_clearance_um)
                                              : std::vector<detail::EdgePadOutlineWindow>{}) {
        const int nl = static_cast<int>(b.layers.size());
        const LayerSpan all_layers{0, std::max(0, nl - 1)};
        auto layer_to_span = [&](int layer) {
            return layer < 0 ? all_layers : LayerSpan{layer, layer};
        };

        const Board written = detail::board_as_written(b, res);

        // 1. Pads.
        for (const Pad& pad : b.pads) {
            for (const auto& c : pad.copper) {
                StaticObstacle so;
                so.kind = detail::StaticItem::Kind::Pad;
                so.copper_span = layer_to_span(c.layer);
                so.drill_span = so.copper_span;
                so.net = pad.net;
                so.clearance = detail::net_clearance(b, pad.net, opt_m);
                so.label = "pad (" + net_label_for(b, pad.net) + ")";
                so.shape = c.shape;
                statics.push_back(std::move(so));
            }
        }

        // 2. Pad clearance overrides and holes.
        for (const auto& pc : b.pad_clearances) {
            const double floor_c = pc.floor + opt_m.clearance_margin_um;
            const double eff_c = std::max(floor_c, detail::net_clearance(b, pc.net, opt_m));
            for (const auto& c : pc.copper) {
                StaticObstacle so;
                so.kind = detail::StaticItem::Kind::Pad;
                so.copper_span = layer_to_span(c.layer);
                so.drill_span = so.copper_span;
                so.net = pc.net;
                so.pad_floor = floor_c;
                so.clearance = eff_c;
                so.label = "pad (" + net_label_for(b, pc.net) + ")";
                so.shape = c.shape;
                statics.push_back(std::move(so));
            }
            for (const auto& hole : pc.holes) {
                StaticObstacle so;
                so.kind = detail::StaticItem::Kind::Pad;
                so.copper_span = all_layers;
                so.drill_span = all_layers;
                so.net = pc.net;
                so.pad_floor = floor_c;
                so.pad_hole = true;
                so.clearance = std::max(eff_c, opt_m.hole_clearance_um);
                so.label = "pad hole (" + net_label_for(b, pc.net) + ")";
                so.shape = hole;
                statics.push_back(std::move(so));
            }
        }

        // 3. Keepouts (including solder-mask apertures).
        for (const Keepout& ko : b.keepouts) {
            if (ko.kind == Keepout::Kind::Via) continue;  // tracks ignore via-only keepouts
            StaticObstacle so;
            so.kind = ko.kind == Keepout::Kind::Wire   ? detail::StaticItem::Kind::WireKeepout
                      : ko.kind == Keepout::Kind::Mask ? detail::StaticItem::Kind::MaskKeepout
                      : ko.allowed_net >= 0            ? detail::StaticItem::Kind::FixedCopper
                                                       : detail::StaticItem::Kind::Keepout;
            so.copper_span = layer_to_span(ko.layer);
            so.drill_span = so.copper_span;
            so.net = ko.allowed_net;
            so.claimable_mask = (ko.kind == Keepout::Kind::Mask && ko.claimable);
            if (ko.kind == Keepout::Kind::Mask) {
                so.clearance = std::max(0.0, ko.clearance) + opt_m.clearance_margin_um;
                so.label = ko.name.empty() ? "solder-mask opening" : ("solder-mask opening (" + ko.name + ")");
            } else if (so.net >= 0) {
                so.clearance = detail::net_clearance(b, so.net, opt_m);
                so.label = "fixed copper (" + net_label_for(b, so.net) + ")";
            } else {
                so.label = ko.kind == Keepout::Kind::Wire ? "wire keepout" : "keepout";
                if (!ko.name.empty()) so.label += " (" + ko.name + ")";
            }
            so.shape = ko.shape;
            statics.push_back(std::move(so));
        }

        // 4. Non-target fixed wires in static index.
        for (const FixedWire& fw : written.fixed_wires) {
            if (target_nets.count(fw.net) > 0) continue;
            for (std::size_t k = 0; k < fw.pts.size(); ++k) {
                if (k + 1 == fw.pts.size() && fw.pts.size() > 1) break;
                const Vec2 p0 = fw.pts[k];
                const Vec2 p1 = fw.pts.size() > 1 ? fw.pts[k + 1] : p0;
                StaticObstacle so;
                so.kind = detail::StaticItem::Kind::FixedCopper;
                so.copper_span = layer_to_span(fw.layer);
                so.drill_span = so.copper_span;
                so.net = fw.net;
                so.clearance = detail::net_clearance(b, fw.net, opt_m);
                so.label = "fixed copper (" + net_label_for(b, fw.net) + ")";
                so.shape = Shape::capsule(p0, p1, fw.width / 2.0);
                statics.push_back(std::move(so));
            }
        }

        // 5. Fixed vias (copper + drill hole).
        for (const FixedVia& fv : written.fixed_vias) {
            if (fv.padstack < 0 || static_cast<std::size_t>(fv.padstack) >= b.vias.size()) continue;
            const ViaPadstack& vp = b.vias[static_cast<std::size_t>(fv.padstack)];
            const LayerSpan fraw = resolve_via_span(b, fv);
            const LayerSpan feff =
                (fv.layer_from >= 0 || fv.layer_to >= 0) ? fraw : effective_via_span(b, vp);
            StaticObstacle so;
            so.kind = detail::StaticItem::Kind::FixedCopper;
            so.copper_span = feff.valid(nl) ? feff : fraw;
            so.drill_span = fraw.valid(nl) ? fraw : all_layers;
            so.net = fv.net;
            so.clearance = detail::net_clearance(b, fv.net, opt_m);
            so.drill = vp.drill;
            so.label = "fixed via (" + net_label_for(b, fv.net) + ")";
            so.shape = Shape::circle(fv.pos, vp.diameter / 2.0);
            statics.push_back(std::move(so));
        }

        // 6. Board outline edges and cutouts.
        const auto holes = opt_m.edge_pad_windows ? detail::classify_boundary_holes(b) : std::vector<uint8_t>{};
        for (std::size_t bi = 0; bi < b.boundaries.size(); ++bi) {
            const auto& poly = b.boundaries[bi];
            const bool is_hole = !holes.empty() && holes[bi] != 0;
            for (std::size_t k = 0; k < poly.size(); ++k) {
                StaticObstacle so;
                so.kind = detail::StaticItem::Kind::Edge;
                so.copper_span = all_layers;
                so.drill_span = all_layers;
                so.net = -1;
                so.clearance = opt_m.edge_clearance_um;
                so.is_cutout = is_hole;
                so.label = is_hole ? "board cutout" : "board edge";
                so.shape = Shape::capsule(poly[k], poly[(k + 1) % poly.size()], 0.0);
                statics.push_back(std::move(so));
            }
        }
        for (const Shape& cut : b.cutouts) {
            StaticObstacle so;
            so.kind = detail::StaticItem::Kind::Edge;
            so.copper_span = all_layers;
            so.drill_span = all_layers;
            so.net = -1;
            so.clearance = opt_m.edge_clearance_um;
            so.is_cutout = true;
            so.label = "board cutout";
            so.shape = cut;
            statics.push_back(std::move(so));
        }

        // Build spatial index over static obstacles.
        Box area;
        std::vector<Box> sboxes;
        sboxes.reserve(statics.size());
        for (const auto& so : statics) {
            const Box bb = so.shape.bbox();
            sboxes.push_back(bb);
            area.add(bb);
        }
        sidx.build(sboxes, 2000.0);

        // Compute search reach for spatial queries.
        double max_c = opt_m.edge_clearance_um;
        for (std::size_t i = 0; i < b.nets.size(); ++i) {
            max_c = std::max(max_c, detail::net_clearance(b, static_cast<int>(i), opt_m));
        }
        for (const auto& so : statics) max_c = std::max(max_c, so.clearance);
        double max_drill = 0.0;
        for (const auto& vp : b.vias) max_drill = std::max(max_drill, vp.drill);
        max_c = std::max(max_c, opt_m.hole_clearance_um + max_drill * 0.5);
        if (pol.active) {
            max_c = std::max(max_c, std::max(pol.global_max_hard_ka, pol.global_max_dru_clearance) +
                                        opt_m.clearance_margin_um);
        }
        double max_w = b.default_width;
        for (const FixedWire& fw : written.fixed_wires) {
            max_w = std::max(max_w, fw.width);
            for (const Vec2& p : fw.pts) area.add(p);
        }
        for (const NetRoute& nr : res.nets) {
            for (const RoutedWire& rw : nr.wires) {
                max_w = std::max(max_w, rw.width);
                for (const Vec2& p : rw.pts) area.add(p);
            }
            for (const RoutedVia& rv : nr.vias) area.add(rv.pos);
        }
        reach = max_c + max_w + max_drill + 10.0;

        didx = std::make_unique<DynamicCopperIndex>(area.empty() ? Box{0, 0, 1, 1} : area.inflated(reach), 2000.0);
        net_segments.resize(b.nets.size());

        // Populate kept fixed wires for target nets (grouped by source fixed_wire index).
        kept_wires_by_src.reserve(b.fixed_wires.size());
        for (std::size_t fi = 0; fi < b.fixed_wires.size(); ++fi) {
            const bool removed = fi < res.fixed_wire_removed.size() && res.fixed_wire_removed[fi] != 0;
            std::vector<FixedWire> pieces;
            if (!removed) {
                if (target_nets.count(b.fixed_wires[fi].net) > 0) {
                    pieces.push_back(b.fixed_wires[fi]);
                }
            } else {
                for (const auto& [src, part] : res.fixed_wire_kept_parts) {
                    if (src == static_cast<int>(fi) && target_nets.count(part.net) > 0) {
                        pieces.push_back(part);
                    }
                }
            }
            if (pieces.empty()) continue;
            const std::size_t slot = kept_wires_by_src.size();
            kept_wires_by_src.push_back({static_cast<int>(fi), std::move(pieces)});
            const auto& stored = kept_wires_by_src.back().second;
            for (std::size_t pi = 0; pi < stored.size(); ++pi) {
                const FixedWire& fw = stored[pi];
                if (fw.net < 0 || static_cast<std::size_t>(fw.net) >= b.nets.size()) continue;
                for (std::size_t k = 0; k + 1 < fw.pts.size(); ++k) {
                    const double len = norm(fw.pts[k + 1] - fw.pts[k]);
                    DynCopper dc;
                    dc.net = fw.net;
                    dc.copper_span = layer_to_span(fw.layer);
                    dc.drill_span = dc.copper_span;
                    dc.is_via = false;
                    dc.is_kept = true;
                    dc.shape = Shape::capsule(fw.pts[k], fw.pts[k + 1], fw.width / 2.0);
                    const int id = didx->add(dc);
                    if (len < 1e-6) continue;
                    SegmentRef ref;
                    ref.is_kept = true;
                    ref.src_fixed_index = static_cast<int>(slot);
                    ref.wire_slot = pi;
                    ref.seg_index = k;
                    ref.layer = fw.layer;
                    ref.a = fw.pts[k];
                    ref.b = fw.pts[k + 1];
                    ref.length_um = len;
                    ref.orig_width_um = fw.width;
                    ref.cur_width_um = fw.width;
                    ref.dyn_id = id;
                    net_segments[static_cast<std::size_t>(fw.net)].push_back(std::move(ref));
                }
            }
        }

        // Populate all routed wires and routed vias in dynamic index.
        for (std::size_t ni = 0; ni < res.nets.size() && ni < b.nets.size(); ++ni) {
            const NetRoute& nr = res.nets[ni];
            const bool is_target = target_nets.count(static_cast<int>(ni)) > 0;
            for (std::size_t wi = 0; wi < nr.wires.size(); ++wi) {
                const RoutedWire& rw = nr.wires[wi];
                for (std::size_t k = 0; k + 1 < rw.pts.size(); ++k) {
                    const double len = norm(rw.pts[k + 1] - rw.pts[k]);
                    DynCopper dc;
                    dc.net = static_cast<int>(ni);
                    dc.copper_span = layer_to_span(rw.layer);
                    dc.drill_span = dc.copper_span;
                    dc.is_via = false;
                    dc.is_kept = false;
                    dc.shape = Shape::capsule(rw.pts[k], rw.pts[k + 1], rw.width / 2.0);
                    const int id = didx->add(dc);
                    if (!is_target || len < 1e-6) continue;
                    SegmentRef ref;
                    ref.is_kept = false;
                    ref.src_fixed_index = -1;
                    ref.wire_slot = wi;
                    ref.seg_index = k;
                    ref.layer = rw.layer;
                    ref.a = rw.pts[k];
                    ref.b = rw.pts[k + 1];
                    ref.length_um = len;
                    ref.orig_width_um = rw.width;
                    ref.cur_width_um = rw.width;
                    ref.dyn_id = id;
                    net_segments[ni].push_back(std::move(ref));
                }
            }
            for (const RoutedVia& rv : nr.vias) {
                if (rv.padstack < 0 || static_cast<std::size_t>(rv.padstack) >= b.vias.size()) continue;
                const ViaPadstack& vp = b.vias[static_cast<std::size_t>(rv.padstack)];
                const LayerSpan raw_sp = resolve_via_span(vp, nl);
                const LayerSpan eff_sp = effective_via_span(vp, nl);
                DynCopper dc;
                dc.net = static_cast<int>(ni);
                dc.copper_span = eff_sp.valid(nl) ? eff_sp : all_layers;
                dc.drill_span = raw_sp.valid(nl) ? raw_sp : all_layers;
                dc.is_via = true;
                dc.is_kept = false;
                dc.drill = vp.drill;
                dc.shape = Shape::circle(rv.pos, vp.diameter / 2.0);
                didx->add(dc);
            }
        }
    }

    // Compute analytical upper bound on legal width (<= target_um) and the tightest blocker.
    double max_legal_width_bound(int net, int layer, Vec2 a, Vec2 b, double cur_w, bool is_kept,
                                 double target_um, std::string& out_blocker) {
        out_blocker.clear();
        double best_w = target_um;
        auto tighten = [&](double limit_w, const std::string& reason) {
            if (limit_w < best_w - 1e-9 ||
                (std::abs(limit_w - best_w) <= 1e-9 && (out_blocker.empty() || reason < out_blocker))) {
                if (limit_w < target_um - 1e-9) {
                    best_w = std::min(best_w, limit_w);
                    out_blocker = reason;
                }
            }
        };

        if (pol.active && !pol.is_layer_allowed(net, layer)) {
            out_blocker = "forbidden layer";
            return 0.0;
        }
        if (!board.boundaries.empty()) {
            const Shape cur_shape = Shape::capsule(a, b, cur_w / 2.0);
            if ((!board.inside_outline(a) || !board.inside_outline(b)) &&
                (edge_windows.empty() ||
                 !detail::shape_outline_ok_with_windows(board, edge_windows, net, layer, false, cur_shape))) {
                out_blocker = "board outline";
                return 0.0;
            }
        }

        const double net_c = detail::net_clearance(board, net, opt_m);
        const double query_inflate = reach + target_um * 0.5 + 1.0;
        const Box q = Shape::capsule(a, b, 0.0).bbox().inflated(query_inflate);
        const Shape probe_target = Shape::capsule(a, b, target_um * 0.5);

        // 1. Static obstacles.
        sidx.query(q, [&](int si) {
            const StaticObstacle& s = statics[static_cast<std::size_t>(si)];
            const bool copper_hit = via_touches_layer(s.copper_span, layer);
            const bool drill_hit = s.drill > 0.0 && via_touches_layer(s.drill_span, layer);
            if (!copper_hit && !drill_hit) return;

            if (s.kind == detail::StaticItem::Kind::Pad || s.kind == detail::StaticItem::Kind::FixedCopper) {
                if (s.net == net && net >= 0) return;
            } else if (s.kind == detail::StaticItem::Kind::MaskKeepout) {
                if (s.net == net && net >= 0) return;
                if (s.claimable_mask) {
                    const double d_cur = dist_shape_shape(Shape::capsule(a, b, cur_w * 0.5), s.shape);
                    if (d_cur < s.clearance || d_cur <= kZeroGap) return;
                }
            }

            if (copper_hit) {
                double need = net_c;
                switch (s.kind) {
                    case detail::StaticItem::Kind::Edge:
                        if (!s.is_cutout && !edge_windows.empty() &&
                            detail::edge_window_exempts(edge_windows, net, layer, false, probe_target, s.shape.a,
                                                        s.shape.b, opt_m.edge_clearance_um)) {
                            return;
                        }
                        need = opt_m.edge_clearance_um;
                        break;
                    case detail::StaticItem::Kind::Keepout:
                    case detail::StaticItem::Kind::WireKeepout:
                        need = net_c;
                        break;
                    case detail::StaticItem::Kind::MaskKeepout:
                        need = s.clearance;
                        break;
                    case detail::StaticItem::Kind::ViaKeepout:
                        return;
                    case detail::StaticItem::Kind::Pad:
                    case detail::StaticItem::Kind::FixedCopper:
                        need = std::max(net_c, s.clearance);
                        if (pol.active) {
                            const DruItemType tb =
                                s.kind == detail::StaticItem::Kind::Pad
                                    ? (s.pad_hole ? DruItemType::Hole
                                                  : (s.copper_span.from != s.copper_span.to ? DruItemType::PTH
                                                                                            : DruItemType::Pad))
                                    : (s.drill > 0.0 ? DruItemType::Via : DruItemType::Track);
                            need = pol.effective_pair_clearance_span(net, s.net, layer, layer, probe_target, s.shape,
                                                                     need, opt_m.clearance_margin_um,
                                                                     DruItemType::Track, tb);
                        }
                        break;
                }
                const double d_center = dist_segment_shape(a, b, s.shape);
                const double limit_w = 2.0 * (d_center - need);
                tighten(limit_w, s.label);
            }

            if (drill_hit && s.kind == detail::StaticItem::Kind::FixedCopper) {
                const double base_hc = std::max(opt_m.hole_clearance_um, s.pad_floor);
                const double eff_hc = pol.active
                                          ? pol.dru_hole_clearance(s.net, layer, s.shape.a, base_hc,
                                                                   opt_m.clearance_margin_um)
                                          : base_hc;
                const double d_center = dist_point_segment(s.shape.a, a, b);
                const double limit_w = 2.0 * (d_center - (s.drill * 0.5 + eff_hc));
                tighten(limit_w, "fixed via hole (" + net_label_for(board, s.net) + ")");
            }
        });

        // 2. Dynamic copper (routed wires/vias and target-net kept wires).
        didx->query(q, [&](const DynCopper& o) {
            if (o.net == net) return;
            const bool copper_hit = via_touches_layer(o.copper_span, layer);
            const bool drill_hit = o.is_via && o.drill > 0.0 && via_touches_layer(o.drill_span, layer);
            if (!copper_hit && !drill_hit) return;

            if (copper_hit) {
                const bool use_full_margin = is_kept || o.is_kept;
                double need = use_full_margin
                                  ? std::max(net_c, detail::net_clearance(board, o.net, opt_m))
                                  : std::max(detail::routed_clearance(board, net, opt_m),
                                             detail::routed_clearance(board, o.net, opt_m));
                if (pol.active) {
                    const DruItemType tb = o.is_via ? DruItemType::Via : DruItemType::Track;
                    need = pol.effective_pair_clearance_span(net, o.net, layer, layer, probe_target, o.shape, need,
                                                             use_full_margin ? opt_m.clearance_margin_um : rm,
                                                             DruItemType::Track, tb);
                }
                const double d_center = dist_segment_shape(a, b, o.shape);
                const double limit_w = 2.0 * (d_center - need);
                const std::string kind_str =
                    o.is_via ? "routed via (" : (o.is_kept ? "kept copper (" : "routed copper (");
                tighten(limit_w, kind_str + net_label_for(board, o.net) + ")");
            }

            if (drill_hit) {
                const double eff_hc = pol.active
                                          ? pol.dru_hole_clearance(o.net, layer, o.shape.a, opt_m.hole_clearance_um,
                                                                   is_kept ? opt_m.clearance_margin_um : rm)
                                          : opt_m.hole_clearance_um;
                const double d_center = dist_point_segment(o.shape.a, a, b);
                const double limit_w = 2.0 * (d_center - (o.drill * 0.5 + eff_hc));
                tighten(limit_w, "routed via hole (" + net_label_for(board, o.net) + ")");
            }
        });

        return best_w;
    }

    // Exact verification of one candidate segment width against all obstacles, rules, and dynamic copper.
    bool verify_segment_width(int net, int layer, Vec2 a, Vec2 b, double cur_w, double cand_w, bool is_kept,
                              std::string* out_reason = nullptr) {
        const Shape seg = Shape::capsule(a, b, cand_w * 0.5);
        if (!board.boundaries.empty()) {
            if ((!board.inside_outline(a) || !board.inside_outline(b)) &&
                (edge_windows.empty() ||
                 !detail::shape_outline_ok_with_windows(board, edge_windows, net, layer, false, seg))) {
                if (out_reason) *out_reason = "board outline";
                return false;
            }
        }
        if (pol.active) {
            if (!pol.is_layer_allowed(net, layer)) {
                if (out_reason) *out_reason = "forbidden layer";
                return false;
            }
            if (pol.dru_active) {
                std::string dru_why;
                if (!pol.check_dru_segment(net, layer, a, b, cand_w, opt_m.clearance_margin_um, &dru_why)) {
                    if (out_reason) *out_reason = "dru rule: " + dru_why;
                    return false;
                }
            }
        }

        const double net_c = detail::net_clearance(board, net, opt_m);
        const Box q = seg.bbox().inflated(reach);
        bool ok = true;

        sidx.query(q, [&](int si) {
            if (!ok) return;
            const StaticObstacle& s = statics[static_cast<std::size_t>(si)];
            const bool copper_hit = via_touches_layer(s.copper_span, layer);
            const bool drill_hit = s.drill > 0.0 && via_touches_layer(s.drill_span, layer);
            if (!copper_hit && !drill_hit) return;

            if (s.kind == detail::StaticItem::Kind::Pad || s.kind == detail::StaticItem::Kind::FixedCopper) {
                if (s.net == net && net >= 0) return;
            } else if (s.kind == detail::StaticItem::Kind::MaskKeepout) {
                if (s.net == net && net >= 0) return;
                if (s.claimable_mask) {
                    const double d_cur = dist_shape_shape(Shape::capsule(a, b, cur_w * 0.5), s.shape);
                    if (d_cur < s.clearance || d_cur <= kZeroGap) return;
                }
            }

            if (copper_hit) {
                double need = net_c;
                switch (s.kind) {
                    case detail::StaticItem::Kind::Edge:
                        if (!s.is_cutout && !edge_windows.empty() &&
                            detail::edge_window_exempts(edge_windows, net, layer, false, seg, s.shape.a, s.shape.b,
                                                        opt_m.edge_clearance_um)) {
                            return;
                        }
                        need = opt_m.edge_clearance_um;
                        break;
                    case detail::StaticItem::Kind::Keepout:
                    case detail::StaticItem::Kind::WireKeepout:
                        need = net_c;
                        break;
                    case detail::StaticItem::Kind::MaskKeepout:
                        need = s.clearance;
                        break;
                    case detail::StaticItem::Kind::ViaKeepout:
                        return;
                    case detail::StaticItem::Kind::Pad:
                    case detail::StaticItem::Kind::FixedCopper:
                        need = std::max(net_c, s.clearance);
                        if (pol.active) {
                            const DruItemType tb =
                                s.kind == detail::StaticItem::Kind::Pad
                                    ? (s.pad_hole ? DruItemType::Hole
                                                  : (s.copper_span.from != s.copper_span.to ? DruItemType::PTH
                                                                                            : DruItemType::Pad))
                                    : (s.drill > 0.0 ? DruItemType::Via : DruItemType::Track);
                            need = pol.effective_pair_clearance_span(net, s.net, layer, layer, seg, s.shape, need,
                                                                     opt_m.clearance_margin_um, DruItemType::Track, tb);
                        }
                        break;
                }
                const double d = dist_shape_shape(seg, s.shape);
                if (d < need - kClearanceCheckTolUm || d <= kZeroGap) {
                    ok = false;
                    if (out_reason) *out_reason = s.label;
                    return;
                }
            }

            if (drill_hit && s.kind == detail::StaticItem::Kind::FixedCopper) {
                const double base_hc = std::max(opt_m.hole_clearance_um, s.pad_floor);
                const double eff_hc = pol.active
                                          ? pol.dru_hole_clearance(s.net, layer, s.shape.a, base_hc,
                                                                   opt_m.clearance_margin_um)
                                          : base_hc;
                if (dist_point_shape(s.shape.a, seg) < s.drill * 0.5 + eff_hc - kClearanceCheckTolUm) {
                    ok = false;
                    if (out_reason) *out_reason = "fixed via hole (" + net_label_for(board, s.net) + ")";
                    return;
                }
            }
        });
        if (!ok) return false;

        didx->query(q, [&](const DynCopper& o) {
            if (!ok || o.net == net) return;
            const bool copper_hit = via_touches_layer(o.copper_span, layer);
            const bool drill_hit = o.is_via && o.drill > 0.0 && via_touches_layer(o.drill_span, layer);
            if (!copper_hit && !drill_hit) return;

            if (copper_hit) {
                const bool use_full_margin = is_kept || o.is_kept;
                double need = use_full_margin
                                  ? std::max(net_c, detail::net_clearance(board, o.net, opt_m))
                                  : std::max(detail::routed_clearance(board, net, opt_m),
                                             detail::routed_clearance(board, o.net, opt_m));
                if (pol.active) {
                    const DruItemType tb = o.is_via ? DruItemType::Via : DruItemType::Track;
                    need = pol.effective_pair_clearance_span(net, o.net, layer, layer, seg, o.shape, need,
                                                             use_full_margin ? opt_m.clearance_margin_um : rm,
                                                             DruItemType::Track, tb);
                }
                const double d = dist_shape_shape(seg, o.shape);
                if (d < need - kClearanceCheckTolUm || d <= kZeroGap) {
                    ok = false;
                    if (out_reason) {
                        const std::string kind_str =
                            o.is_via ? "routed via (" : (o.is_kept ? "kept copper (" : "routed copper (");
                        *out_reason = kind_str + net_label_for(board, o.net) + ")";
                    }
                    return;
                }
            }

            if (drill_hit) {
                const double eff_hc = pol.active
                                          ? pol.dru_hole_clearance(o.net, layer, o.shape.a, opt_m.hole_clearance_um,
                                                                   is_kept ? opt_m.clearance_margin_um : rm)
                                          : opt_m.hole_clearance_um;
                if (dist_point_shape(o.shape.a, seg) < o.drill * 0.5 + eff_hc - kClearanceCheckTolUm) {
                    ok = false;
                    if (out_reason) *out_reason = "routed via hole (" + net_label_for(board, o.net) + ")";
                    return;
                }
            }
        });
        return ok;
    }

    int update_dynamic_segment(int old_id, int net, int layer, Vec2 a, Vec2 b, double new_w, bool is_kept) {
        didx->remove(old_id);
        DynCopper dc;
        dc.net = net;
        dc.copper_span = LayerSpan{layer, layer};
        dc.drill_span = dc.copper_span;
        dc.is_via = false;
        dc.is_kept = is_kept;
        dc.shape = Shape::capsule(a, b, new_w * 0.5);
        return didx->add(dc);
    }
};

// Reconstruct polylines by splitting only where consecutive segments have different widths.
template <typename WireT>
std::vector<WireT> split_wire_by_widths(const WireT& orig, const std::vector<double>& seg_widths) {
    std::vector<WireT> out;
    if (orig.pts.size() < 2) {
        out.push_back(orig);
        return out;
    }
    if (seg_widths.size() + 1 != orig.pts.size()) {
        out.push_back(orig);
        return out;
    }
    std::size_t k = 0;
    while (k < seg_widths.size()) {
        const double w = seg_widths[k];
        std::size_t end = k + 1;
        while (end < seg_widths.size() && std::abs(seg_widths[end] - w) <= 1e-9) {
            ++end;
        }
        WireT piece = orig;
        piece.width = w;
        piece.pts.assign(orig.pts.begin() + static_cast<std::ptrdiff_t>(k),
                         orig.pts.begin() + static_cast<std::ptrdiff_t>(end + 1));
        out.push_back(std::move(piece));
        k = end;
    }
    return out;
}

// Only remove the shared vertex when the two capsules cover exactly the same
// centreline as the replacement. Never bridge a gap or fold back on a track.
template <typename Wire>
bool join_collinear(Wire& left, Wire& right) {
    auto& a = left.pts;
    auto& b = right.pts;
    if (left.layer != right.layer || left.width != right.width || a.size() < 2 || b.size() < 2) return false;
    const auto same = [](Vec2 x, Vec2 y) { return x.x == y.x && x.y == y.y; };
    const bool reverse_a = !same(a.back(), b.front()) && !same(a.back(), b.back());
    const Vec2 joint = reverse_a ? a.front() : a.back();
    const bool reverse_b = !same(joint, b.front());
    if (reverse_b && !same(joint, b.back())) return false;
    const Vec2 in = joint - (reverse_a ? a[1] : a[a.size() - 2]);
    const Vec2 out = (reverse_b ? b[b.size() - 2] : b[1]) - joint;
    if (cross(in, out) != 0.0 || dot(in, out) <= 0.0) return false;
    if (reverse_a) std::reverse(a.begin(), a.end());
    if (reverse_b) std::reverse(b.begin(), b.end());
    a.pop_back();
    a.insert(a.end(), b.begin() + 1, b.end());
    return true;
}

// Compute width summary and shortfall area on the actual RouteResult + Board for a target net.
struct NetWidthStats {
    int segments = 0;
    double min_width_um = 0.0;
    double weighted_width_um = 0.0;
    double shortfall_area_um2 = 0.0;
};

NetWidthStats measure_net_widths(const Board& board, const RouteResult& result, int ni, double target_um) {
    NetWidthStats s;
    double total_len = 0.0;
    double weighted_sum = 0.0;
    double min_w = 1e300;
    auto visit_poly = [&](const std::vector<Vec2>& pts, double width) {
        for (std::size_t k = 0; k + 1 < pts.size(); ++k) {
            const double len = norm(pts[k + 1] - pts[k]);
            if (len < 1e-6) continue;
            ++s.segments;
            total_len += len;
            weighted_sum += len * width;
            min_w = std::min(min_w, width);
            if (width + kWidthTolUm < target_um) {
                s.shortfall_area_um2 += len * (target_um - width);
            }
        }
    };

    const Board written = detail::board_as_written(board, result);
    for (const FixedWire& fw : written.fixed_wires) {
        if (fw.net == ni) visit_poly(fw.pts, fw.width);
    }
    if (ni >= 0 && static_cast<std::size_t>(ni) < result.nets.size()) {
        for (const RoutedWire& rw : result.nets[static_cast<std::size_t>(ni)].wires) {
            visit_poly(rw.pts, rw.width);
        }
    }
    if (s.segments > 0) {
        s.min_width_um = min_w;
        s.weighted_width_um = total_len > 0.0 ? (weighted_sum / total_len) : min_w;
    }
    return s;
}

// Check kept target-net segments for any clearance violation (verify_routes checks routed copper
// only; checking kept copper too ensures ImprovementGate rejects any kept-copper violation).
std::vector<std::string> verify_kept_target_violations(const Board& board,
                                                       const RouteResult& result,
                                                       const RouterOptions& opt,
                                                       const std::set<int>& target_nets) {
    std::vector<std::string> ids;
    if (target_nets.empty()) return ids;
    ClearanceEnv env(board, opt, result, target_nets);
    for (int ni : target_nets) {
        if (ni < 0 || static_cast<std::size_t>(ni) >= env.net_segments.size()) continue;
        for (const SegmentRef& ref : env.net_segments[static_cast<std::size_t>(ni)]) {
            if (!ref.is_kept) continue;
            std::string why;
            if (!env.verify_segment_width(ni, ref.layer, ref.a, ref.b, ref.cur_width_um, ref.cur_width_um, true,
                                          &why)) {
                std::ostringstream os;
                os.imbue(std::locale::classic());
                os << "kept:" << board.nets[static_cast<std::size_t>(ni)].name << ":L" << ref.layer << ":"
                   << std::llround(ref.a.x) << "," << std::llround(ref.a.y) << "->" << std::llround(ref.b.x) << ","
                   << std::llround(ref.b.y) << ":" << why;
                ids.push_back(os.str());
            }
        }
    }
    return ids;
}

std::string violation_id(const Board& board, const Violation& v) {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    const std::string na =
        (v.net_a >= 0 && static_cast<std::size_t>(v.net_a) < board.nets.size())
            ? board.nets[static_cast<std::size_t>(v.net_a)].name
            : "<none>";
    const std::string nb =
        (v.net_b >= 0 && static_cast<std::size_t>(v.net_b) < board.nets.size())
            ? board.nets[static_cast<std::size_t>(v.net_b)].name
            : "<obstacle>";
    os << "routed:" << na << ":" << nb << ":" << std::llround(v.where.x) << "," << std::llround(v.where.y) << ":"
       << v.what;
    return os.str();
}

}  // namespace

bool parse_widen_kept_spec(const std::string& spec, WidenKeptTarget& out, std::string& error) {
    const std::size_t eq = spec.rfind('=');
    if (eq == std::string::npos || eq == 0 || eq + 1 >= spec.size()) {
        error = "Use NET=UM with a positive width in micrometres.";
        return false;
    }
    const std::string net = spec.substr(0, eq);
    const std::string width_str = spec.substr(eq + 1);
    bool has_non_space = false;
    for (unsigned char ch : net) {
        if (!std::isspace(ch)) {
            has_non_space = true;
            break;
        }
    }
    if (!has_non_space) {
        error = "The net name before '=' must not be empty.";
        return false;
    }
    double width_um = 0.0;
    if (!parse_strict_positive_double(width_str, width_um) || width_um > kMaxLengthUm) {
        std::ostringstream os;
        os.imbue(std::locale::classic());
        os << "Width '" << width_str << "' must be finite and in (0, " << kMaxLengthUm << "] micrometres.";
        error = os.str();
        return false;
    }
    out.net = net;
    out.target_width_um = width_um;
    return true;
}

WidenKeptReport widen_kept_copper(const Board& board,
                                  RouteResult& result,
                                  const RouterOptions& opt,
                                  const WidenKeptOptions& widen_opt,
                                  const std::function<void(RouteResult&)>& post_edit_hook) {
    WidenKeptReport report;
    if (widen_opt.targets.empty()) return report;
    report.enabled = true;

    // Deduplicate targets in input order, keeping the largest target width per net.
    std::vector<WidenKeptTarget> merged_targets;
    std::unordered_map<std::string, std::size_t> target_pos;
    for (const WidenKeptTarget& t : widen_opt.targets) {
        if (t.net.empty() || !std::isfinite(t.target_width_um) || !(t.target_width_um > 0.0)) continue;
        auto it = target_pos.find(t.net);
        if (it == target_pos.end()) {
            target_pos.emplace(t.net, merged_targets.size());
            merged_targets.push_back(t);
        } else {
            merged_targets[it->second].target_width_um =
                std::max(merged_targets[it->second].target_width_um, t.target_width_um);
        }
    }
    if (merged_targets.empty()) {
        report.enabled = false;
        return report;
    }

    // Resolve net names to board indices and respect protected nets.
    std::unordered_map<std::string, int> net_index_by_name;
    net_index_by_name.reserve(board.nets.size());
    for (std::size_t ni = 0; ni < board.nets.size(); ++ni) {
        net_index_by_name.emplace(board.nets[ni].name, static_cast<int>(ni));
    }
    std::set<std::string> protected_set(opt.protected_nets.begin(), opt.protected_nets.end());

    struct ResolvedTarget {
        std::string net;
        double target_um = 0.0;
        int ni = -1;
        bool is_protected = false;
    };
    std::vector<ResolvedTarget> resolved;
    std::set<int> active_target_nets;
    for (const WidenKeptTarget& t : merged_targets) {
        ResolvedTarget rt;
        rt.net = t.net;
        rt.target_um = t.target_width_um;
        auto it = net_index_by_name.find(t.net);
        if (it != net_index_by_name.end()) {
            rt.ni = it->second;
            rt.is_protected = protected_set.count(t.net) > 0;
            if (!rt.is_protected) active_target_nets.insert(rt.ni);
        }
        resolved.push_back(std::move(rt));
    }

    const double upu = board.units_per_um() > 0.0 ? board.units_per_um() : 10.0;
    const double step_um =
        (std::isfinite(widen_opt.step_um) && widen_opt.step_um > 0.0) ? widen_opt.step_um : 1.0;

    // Pre-pass baseline measurements for ImprovementGate and report before-metrics.
    const BoardConnectivity conn_before = measure_board_connectivity(board, result);
    std::vector<NetWidthStats> before_stats(resolved.size());
    for (std::size_t ti = 0; ti < resolved.size(); ++ti) {
        if (resolved[ti].ni >= 0) {
            before_stats[ti] = measure_net_widths(board, result, resolved[ti].ni, resolved[ti].target_um);
        }
    }

    auto build_grade = [&](const RouteResult& state, bool is_after) -> BoardGrade {
        BoardGrade g;
        const std::vector<Violation> routed_viols = verify_routes(board, state, opt);
        const std::vector<std::string> kept_viols =
            verify_kept_target_violations(board, state, opt, active_target_nets);
        g.drc_violations = static_cast<int>(routed_viols.size() + kept_viols.size());
        g.violation_ids.reserve(routed_viols.size() + kept_viols.size());
        for (const Violation& v : routed_viols) g.violation_ids.push_back(violation_id(board, v));
        for (const std::string& kv : kept_viols) g.violation_ids.push_back(kv);

        const BoardConnectivity conn_now = is_after ? measure_board_connectivity(board, state) : conn_before;
        g.unrouted_connections = conn_now.unrouted_connections;
        g.routed_connections = conn_now.routed_connections;
        g.total_connections = conn_now.total_connections;
        if (is_after) {
            const std::vector<std::string> broken = detect_broken_pad_pairs(board, conn_before, conn_now);
            // Any broken pair appears in before's implicit set; represent it by giving `after`
            // an unrouted increase and recording broken pairs explicitly on the grade check below.
            if (!broken.empty()) {
                g.unrouted_connections = std::max(g.unrouted_connections, conn_before.unrouted_connections +
                                                                              static_cast<int>(broken.size()));
            }
        }

        double shortfall = 0.0;
        for (const ResolvedTarget& rt : resolved) {
            if (rt.ni < 0 || rt.is_protected) continue;
            shortfall += measure_net_widths(board, state, rt.ni, rt.target_um).shortfall_area_um2;
        }
        g.objective_score = shortfall;
        return g;
    };

    auto verified_width = [&](ClearanceEnv& env, const ResolvedTarget& rt, const SegmentRef& ref,
                              std::string& blocker) {
        const double bound_w = env.max_legal_width_bound(rt.ni, ref.layer, ref.a, ref.b, ref.orig_width_um,
                                                         ref.is_kept, rt.target_um, blocker);

        double cand_w = 0.0;
        if (bound_w >= rt.target_um - 1e-9) {
            const double snapped_target = quantize_down_ses(rt.target_um, upu);
            cand_w = (std::abs(snapped_target - rt.target_um) <= 1e-9) ? rt.target_um : snapped_target;
        } else if (bound_w > ref.orig_width_um + kMinWidthGainUm) {
            const double stepped = std::floor((bound_w + 1e-9) / step_um) * step_um;
            cand_w = quantize_down_ses(std::min(stepped, bound_w), upu);
        }

        double accepted_w = ref.orig_width_um;
        if (cand_w > ref.orig_width_um + kMinWidthGainUm) {
            std::string verify_why;
            if (env.verify_segment_width(rt.ni, ref.layer, ref.a, ref.b, ref.orig_width_um, cand_w,
                                         ref.is_kept, &verify_why)) {
                accepted_w = cand_w;
            } else {
                if (!verify_why.empty()) blocker = verify_why;
                // Each rejection lowers the upper limit. Keep the reason for the lowest rejected width.
                const long long lo_step = static_cast<long long>(std::floor(ref.orig_width_um / step_um)) + 1;
                const long long hi_step = static_cast<long long>(std::floor(cand_w / step_um));
                long long lo = lo_step;
                long long hi = hi_step;
                while (lo <= hi) {
                    const long long mid = lo + (hi - lo) / 2;
                    const double try_w = quantize_down_ses(static_cast<double>(mid) * step_um, upu);
                    if (try_w <= ref.orig_width_um + kMinWidthGainUm) {
                        lo = mid + 1;
                        continue;
                    }
                    std::string mid_why;
                    if (env.verify_segment_width(rt.ni, ref.layer, ref.a, ref.b, ref.orig_width_um, try_w,
                                                 ref.is_kept, &mid_why)) {
                        accepted_w = try_w;
                        lo = mid + 1;
                    } else {
                        if (!mid_why.empty()) blocker = mid_why;
                        hi = mid - 1;
                    }
                }
            }
        }
        return accepted_w;
    };

    // Per-target pass details populated during the candidate edit step.
    struct PassSnapshot {
        std::vector<WidenKeptNetReport> net_reports;
        std::vector<WidenKeptThinRun> thin_runs;
        bool any_widened = false;
    };
    PassSnapshot pass_data;

    auto step_fn = [&](RouteResult& state) {
        ClearanceEnv env(board, opt, state, active_target_nets);
        pass_data = {};
        pass_data.net_reports.resize(resolved.size());

        // Track modified widths per kept piece and per routed wire.
        std::map<std::pair<int, std::size_t>, std::vector<double>> kept_widths;
        std::set<int> changed_sources;
        for (std::size_t slot = 0; slot < env.kept_wires_by_src.size(); ++slot) {
            const auto& pieces = env.kept_wires_by_src[slot].second;
            for (std::size_t pi = 0; pi < pieces.size(); ++pi) {
                const std::size_t nseg = pieces[pi].pts.size() >= 2 ? (pieces[pi].pts.size() - 1) : 0;
                kept_widths[{static_cast<int>(slot), pi}].assign(nseg, pieces[pi].width);
            }
        }
        std::map<std::pair<int, std::size_t>, std::vector<double>> routed_widths;
        std::map<std::pair<int, std::size_t>, bool> routed_modified;
        for (int ni : active_target_nets) {
            if (ni < 0 || static_cast<std::size_t>(ni) >= state.nets.size()) continue;
            const auto& wires = state.nets[static_cast<std::size_t>(ni)].wires;
            for (std::size_t wi = 0; wi < wires.size(); ++wi) {
                const std::size_t nseg = wires[wi].pts.size() >= 2 ? (wires[wi].pts.size() - 1) : 0;
                routed_widths[{ni, wi}].assign(nseg, wires[wi].width);
            }
        }

        for (std::size_t ti = 0; ti < resolved.size(); ++ti) {
            if (widen_opt.should_stop && widen_opt.should_stop()) break;
            const ResolvedTarget& rt = resolved[ti];
            WidenKeptNetReport& nr = pass_data.net_reports[ti];
            nr.net = rt.net;
            nr.target_width_um = rt.target_um;
            nr.found = rt.ni >= 0;
            nr.min_width_before_um = before_stats[ti].min_width_um;
            nr.weighted_width_before_um = before_stats[ti].weighted_width_um;

            if (rt.ni < 0 || rt.is_protected) continue;

            auto& segs = env.net_segments[static_cast<std::size_t>(rt.ni)];
            nr.segments_examined = static_cast<int>(segs.size());

            for (SegmentRef& ref : segs) {
                if (widen_opt.should_stop && widen_opt.should_stop()) break;
                if (ref.orig_width_um + kWidthTolUm >= rt.target_um) {
                    continue;
                }
                ++nr.segments_below_target_before;

                std::string blocker;
                const double accepted_w = verified_width(env, rt, ref, blocker);

                if (accepted_w > ref.orig_width_um + kMinWidthGainUm) {
                    ref.cur_width_um = accepted_w;
                    ref.dyn_id = env.update_dynamic_segment(ref.dyn_id, rt.ni, ref.layer, ref.a, ref.b, accepted_w,
                                                            ref.is_kept);
                    pass_data.any_widened = true;
                    ++nr.segments_widened;
                    if (accepted_w + kWidthTolUm >= rt.target_um) {
                        ++nr.segments_reached_target;
                    } else {
                        ++nr.segments_partial_widened;
                    }
                    if (ref.is_kept) {
                        kept_widths[{ref.src_fixed_index, ref.wire_slot}][ref.seg_index] = accepted_w;
                        changed_sources.insert(env.kept_wires_by_src[ref.src_fixed_index].first);
                    } else {
                        routed_widths[{rt.ni, ref.wire_slot}][ref.seg_index] = accepted_w;
                        routed_modified[{rt.ni, ref.wire_slot}] = true;
                    }
                } else {
                    ++nr.segments_rolled_back;
                }

                if (ref.cur_width_um + kWidthTolUm < rt.target_um) {
                    WidenKeptThinRun tr;
                    tr.net = rt.net;
                    tr.layer = ref.layer;
                    tr.layer_name = layer_name_for(board, ref.layer);
                    tr.start_um = ref.a;
                    tr.end_um = ref.b;
                    tr.length_um = ref.length_um;
                    tr.actual_width_um = ref.cur_width_um;
                    tr.target_width_um = rt.target_um;
                    tr.shortfall_um = std::max(0.0, rt.target_um - ref.cur_width_um);
                    tr.kept_copper = ref.is_kept;
                    tr.blocker = blocker.empty() ? "no legal increase" : blocker;
                    ++nr.remaining_thin_runs;
                    pass_data.thin_runs.push_back(std::move(tr));
                }
            }
        }

        // Both source wires stay marked as removed. Store a joined replacement once,
        // under the first source, so board_as_written and the session writer agree.
        std::vector<std::pair<int, FixedWire>> replacements;
        for (std::size_t slot = 0; slot < env.kept_wires_by_src.size(); ++slot) {
            const int orig_fi = env.kept_wires_by_src[slot].first;
            const auto& pieces = env.kept_wires_by_src[slot].second;
            for (std::size_t pi = 0; pi < pieces.size(); ++pi) {
                const auto& widths = kept_widths[{static_cast<int>(slot), pi}];
                for (auto& fw : split_wire_by_widths(pieces[pi], widths)) {
                    if (!replacements.empty()) {
                        auto& [src, prev] = replacements.back();
                        if (prev.net == fw.net && prev.locked == fw.locked &&
                            (changed_sources.count(src) || changed_sources.count(orig_fi)) &&
                            join_collinear(prev, fw)) {
                            changed_sources.insert(src);
                            changed_sources.insert(orig_fi);
                            continue;
                        }
                    }
                    replacements.emplace_back(orig_fi, std::move(fw));
                }
            }
        }

        if (!changed_sources.empty()) {
            state.fixed_wire_removed.resize(board.fixed_wires.size(), 0);
            for (int src : changed_sources) state.fixed_wire_removed[src] = 1;
            std::erase_if(state.fixed_wire_kept_parts, [&](const auto& part) {
                return changed_sources.count(part.first) != 0;
            });
            for (auto& part : replacements)
                if (changed_sources.count(part.first)) state.fixed_wire_kept_parts.push_back(std::move(part));
        }

        // Write modified routed wires back into state.nets[ni].wires.
        for (int ni : active_target_nets) {
            if (ni < 0 || static_cast<std::size_t>(ni) >= state.nets.size()) continue;
            auto& wires = state.nets[static_cast<std::size_t>(ni)].wires;
            bool any_wire_mod = false;
            for (std::size_t wi = 0; wi < wires.size(); ++wi) {
                if (routed_modified[{ni, wi}]) {
                    any_wire_mod = true;
                    break;
                }
            }
            if (!any_wire_mod) continue;

            std::vector<RoutedWire> rebuilt_all;
            rebuilt_all.reserve(wires.size());
            for (std::size_t wi = 0; wi < wires.size(); ++wi) {
                for (auto& piece : split_wire_by_widths(wires[wi], routed_widths[{ni, wi}])) {
                    if (rebuilt_all.empty() || !join_collinear(rebuilt_all.back(), piece))
                        rebuilt_all.push_back(std::move(piece));
                }
            }
            wires = std::move(rebuilt_all);
        }

        if (post_edit_hook) {
            post_edit_hook(state);
        }
    };

    // Run inside ImprovementGate.
    ImprovementGate gate(GatePolicy{false, 1e-9});
    bool graded_once = false;
    auto grade_fn = [&](const RouteResult& state) -> BoardGrade {
        const bool is_after = graded_once;
        graded_once = true;
        return build_grade(state, is_after);
    };

    const GateDecisionRecord rec = gate.run_step("widen_kept", result, step_fn, grade_fn);
    report.gate_accepted = rec.accepted;
    report.gate_rolled_back = rec.rolled_back && (pass_data.any_widened || static_cast<bool>(post_edit_hook));
    report.gate_reason = rec.reason;

    if (!report.gate_rolled_back) {
        report.nets = std::move(pass_data.net_reports);
        report.thin_runs = std::move(pass_data.thin_runs);
    } else {
        // Check the restored copper. Other segments can have different widths after a rollback.
        const std::string gate_blocker = "rolled back by ImprovementGate (" + rec.reason + ")";
        ClearanceEnv post_env(board, opt, result, active_target_nets);
        report.nets.resize(resolved.size());
        for (std::size_t ti = 0; ti < resolved.size(); ++ti) {
            const ResolvedTarget& rt = resolved[ti];
            WidenKeptNetReport& nr = report.nets[ti];
            nr.net = rt.net;
            nr.target_width_um = rt.target_um;
            nr.found = rt.ni >= 0;
            nr.min_width_before_um = before_stats[ti].min_width_um;
            nr.weighted_width_before_um = before_stats[ti].weighted_width_um;
            if (rt.ni < 0 || rt.is_protected) continue;
            const auto& segs = post_env.net_segments[static_cast<std::size_t>(rt.ni)];
            nr.segments_examined = static_cast<int>(segs.size());
            for (const SegmentRef& ref : segs) {
                if (ref.orig_width_um + kWidthTolUm >= rt.target_um) continue;
                ++nr.segments_below_target_before;
                ++nr.segments_rolled_back;
                std::string blocker;
                verified_width(post_env, rt, ref, blocker);
                WidenKeptThinRun tr;
                tr.net = rt.net;
                tr.layer = ref.layer;
                tr.layer_name = layer_name_for(board, ref.layer);
                tr.start_um = ref.a;
                tr.end_um = ref.b;
                tr.length_um = ref.length_um;
                tr.actual_width_um = ref.orig_width_um;
                tr.target_width_um = rt.target_um;
                tr.shortfall_um = std::max(0.0, rt.target_um - ref.orig_width_um);
                tr.kept_copper = ref.is_kept;
                tr.blocker = blocker.empty() ? gate_blocker : blocker;
                ++nr.remaining_thin_runs;
                report.thin_runs.push_back(std::move(tr));
            }
        }
    }

    // Finalize after-width statistics and totals from the actual surviving RouteResult.
    for (std::size_t ti = 0; ti < resolved.size(); ++ti) {
        const ResolvedTarget& rt = resolved[ti];
        WidenKeptNetReport& nr = report.nets[ti];
        if (rt.ni < 0) {
            report.notes.push_back("widen-kept: net '" + rt.net + "' was not found on the board");
            continue;
        }
        if (rt.is_protected) {
            report.notes.push_back("widen-kept: net '" + rt.net + "' is protected and was not changed");
            nr.min_width_after_um = nr.min_width_before_um;
            nr.weighted_width_after_um = nr.weighted_width_before_um;
            continue;
        }
        const NetWidthStats after_stats = measure_net_widths(board, result, rt.ni, rt.target_um);
        nr.min_width_after_um = after_stats.min_width_um;
        nr.weighted_width_after_um = after_stats.weighted_width_um;

        report.segments_examined += nr.segments_examined;
        report.segments_widened += nr.segments_widened;
        report.segments_reached_target += nr.segments_reached_target;
        report.segments_partial_widened += nr.segments_partial_widened;
        report.segments_rolled_back += nr.segments_rolled_back;
    }
    report.remaining_thin_run_count = static_cast<int>(report.thin_runs.size());
    return report;
}

WidenKeptReport widen_kept_copper(const Board& board, RouteResult& result, const RouterOptions& opt) {
    WidenKeptOptions wopt;
    wopt.targets = opt.widen_kept;
    return widen_kept_copper(board, result, opt, wopt, nullptr);
}

std::string format_widen_kept_json(const WidenKeptReport& report) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << std::fixed << std::setprecision(3);
    o << "{\"enabled\": " << (report.enabled ? "true" : "false")
      << ", \"gate_accepted\": " << (report.gate_accepted ? "true" : "false")
      << ", \"gate_rolled_back\": " << (report.gate_rolled_back ? "true" : "false")
      << ", \"gate_reason\": " << escape_json_string(report.gate_reason)
      << ", \"segments_examined\": " << report.segments_examined
      << ", \"segments_widened\": " << report.segments_widened
      << ", \"segments_reached_target\": " << report.segments_reached_target
      << ", \"segments_partial_widened\": " << report.segments_partial_widened
      << ", \"segments_rolled_back\": " << report.segments_rolled_back
      << ", \"remaining_thin_run_count\": " << report.remaining_thin_run_count
      << ", \"nets\": [";
    for (std::size_t i = 0; i < report.nets.size(); ++i) {
        const WidenKeptNetReport& n = report.nets[i];
        o << (i ? ", " : "")
          << "{\"net\": " << escape_json_string(n.net)
          << ", \"found\": " << (n.found ? "true" : "false")
          << ", \"target_width_um\": " << n.target_width_um
          << ", \"segments_examined\": " << n.segments_examined
          << ", \"segments_below_target_before\": " << n.segments_below_target_before
          << ", \"segments_widened\": " << n.segments_widened
          << ", \"segments_reached_target\": " << n.segments_reached_target
          << ", \"segments_partial_widened\": " << n.segments_partial_widened
          << ", \"segments_rolled_back\": " << n.segments_rolled_back
          << ", \"remaining_thin_runs\": " << n.remaining_thin_runs
          << ", \"min_width_before_um\": " << n.min_width_before_um
          << ", \"min_width_after_um\": " << n.min_width_after_um
          << ", \"weighted_width_before_um\": " << n.weighted_width_before_um
          << ", \"weighted_width_after_um\": " << n.weighted_width_after_um
          << "}";
    }
    o << "], \"thin_runs\": [";
    for (std::size_t i = 0; i < report.thin_runs.size(); ++i) {
        const WidenKeptThinRun& tr = report.thin_runs[i];
        o << (i ? ", " : "")
          << "{\"net\": " << escape_json_string(tr.net)
          << ", \"layer\": " << escape_json_string(tr.layer_name)
          << ", \"layer_index\": " << tr.layer
          << ", \"start_um\": [" << tr.start_um.x << ", " << tr.start_um.y << "]"
          << ", \"end_um\": [" << tr.end_um.x << ", " << tr.end_um.y << "]"
          << ", \"length_um\": " << tr.length_um
          << ", \"actual_width_um\": " << tr.actual_width_um
          << ", \"target_width_um\": " << tr.target_width_um
          << ", \"shortfall_um\": " << tr.shortfall_um
          << ", \"kept_copper\": " << (tr.kept_copper ? "true" : "false")
          << ", \"blocker\": " << escape_json_string(tr.blocker)
          << "}";
    }
    o << "]}";
    return o.str();
}

}  // namespace kr
