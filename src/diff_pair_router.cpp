// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/diff_pair_router.hpp"
#include "kr/diff_pair_inspector.hpp"
#include "kr/xsignal.hpp"

#include "board_shapes.hpp"
#include "edge_blocks.hpp"
#include "obstacles.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <map>
#include <queue>
#include <set>
#include <sstream>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace kr {

const char* diff_pair_strategy_name(DiffPairStrategy strategy) {
    switch (strategy) {
        case DiffPairStrategy::Joint: return "joint";
        case DiffPairStrategy::LeadAndFollow: return "lead_and_follow";
    }
    return "unknown";
}

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kSqrt2 = 1.41421356237309504880;
constexpr double kInvSqrt2 = 0.70710678118654752440;
constexpr double kEpsUm = 1e-6;

// KiCad 10 built-in board defaults when .kicad_pro omits them.
constexpr double kKiCadDefaultMinTrackWidthUm = 200.0;
constexpr double kKiCadDefaultClearanceUm = 200.0;
constexpr double kKiCadDefaultMinViaDiaUm = 500.0;
constexpr double kKiCadDefaultMinViaDrillUm = 300.0;
constexpr double kKiCadDefaultMinViaAnnularUm = 100.0;
constexpr double kKiCadDefaultMinHoleClearanceUm = 250.0;
constexpr double kKiCadDefaultMinHoleToHoleUm = 250.0;
constexpr double kKiCadDefaultMinEdgeClearanceUm = 500.0;

// 8 octilinear headings in KiCad board frame (+X right, +Y down).
constexpr int kDx[8] = {1, 1, 0, -1, -1, -1, 0, 1};
constexpr int kDy[8] = {0, 1, 1, 1, 0, -1, -1, -1};

inline Vec2 dir_unit(int d) {
    d = ((d % 8) + 8) % 8;
    const double s = (kDx[d] != 0 && kDy[d] != 0) ? kInvSqrt2 : 1.0;
    return {kDx[d] * s, kDy[d] * s};
}

// 90-degree CCW on screen (to the left of travel in KiCad Y-down frame).
inline Vec2 dir_left(int d) {
    const Vec2 u = dir_unit(d);
    return {u.y, -u.x};
}

inline double octile_distance(Vec2 a, Vec2 b) {
    const double dx = std::abs(b.x - a.x);
    const double dy = std::abs(b.y - a.y);
    const double mn = std::min(dx, dy);
    const double mx = std::max(dx, dy);
    return (mx - mn) + mn * kSqrt2;
}

std::string format_um_clean(double um) {
    char buf[48];
    std::snprintf(buf, sizeof(buf), "%.1f", um);
    std::string s(buf);
    if (s.size() >= 2 && s.substr(s.size() - 2) == ".0") s.resize(s.size() - 2);
    return s;
}

// ---------------------------------------------------------------------------
// Native KiCad board obstacle & exact clearance context
// ---------------------------------------------------------------------------

using detail::EdgeSegment;

struct PadObstacle {
    Shape shape;
    Box bbox;
    std::string net_name;
    std::vector<int> layers;
    double drill_um = 0.0;
    Vec2 pos;
};

struct SegObstacle {
    Vec2 a;
    Vec2 b;
    double half_w = 0.0;
    Box bbox;
    int layer = -1;
    std::string net_name;
};

struct ViaObstacle {
    Vec2 pos;
    double copper_r = 0.0;
    double drill_r = 0.0;
    std::vector<int> span_layers;
    std::string net_name;
};

struct DrillObstacle {
    Vec2 pos;
    double drill_r = 0.0;
    std::string net_name;
};

struct KeepoutObstacle {
    Shape shape;
    Box bbox;
    std::vector<int> layers;
    bool block_tracks = true;
    bool block_vias = true;
    bool dsn = false;
};

struct ZoneObstacle {
    Shape shape;
    Box bbox;
    int layer = -1;
    std::string net_name;
    bool fixed = false;  // see zone_fill_is_fixed()
};

struct DynamicSeg {
    Vec2 a;
    Vec2 b;
    double half_w = 0.0;
    Box bbox;
    int layer = -1;
    std::string net_name;
    int pair_index = -1;
};

struct DynamicVia {
    Vec2 pos;
    double copper_r = 0.0;
    double drill_r = 0.0;
    std::vector<int> span_layers;
    std::string net_name;
    int pair_index = -1;
};

struct GuardHalo {
    std::string pad_id;
    Shape shape;
    Box bbox;
    Vec2 pos;
    std::vector<int> layers;
    double standoff_um = 0.0;
};

struct PairRoutingRules {
    double width_um = 200.0;
    double half_w_um = 100.0;
    double gap_um = 200.0;
    double pitch_um = 400.0;
    double half_pitch_um = 200.0;
    double clearance_um = 200.0;
    double via_dia_um = 500.0;
    double via_r_um = 250.0;
    double via_drill_um = 300.0;
    double via_drill_r_um = 150.0;
    double via_annular_um = 100.0;
    double via_gap_um = 200.0;
    double via_pitch_um = 750.0;
    double half_via_pitch_um = 375.0;
    double hole_clearance_um = 250.0;
    double hole_to_hole_um = 250.0;
    double hole_to_hole_other_um = 250.0;  // for two nets
    double edge_clearance_um = 500.0;
    double static_margin_um = 10.0;
    double routed_margin_um = 1.0;
    bool allow_blind_buried = false;
    bool allow_microvias = false;
    std::vector<int> allowed_layer_indices;

    // Trunk width, breakout distance, and narrow-leg limits (plan item 368).
    bool trunk_limits_active = false;
    bool any_narrow_allowance = false;
    double min_legal_width_um = 200.0;
    double breakout_width_um = 200.0;
    double half_breakout_w_um = 100.0;
    std::optional<double> max_breakout_um;
    std::optional<double> max_leg_length_um;
    std::optional<double> max_narrow_share;
    bool narrow_leg_layers_specified = false;
    std::vector<int> narrow_leg_layer_indices;

    bool narrow_permitted_on_layer(int layer) const {
        if (!trunk_limits_active || !any_narrow_allowance) return false;
        if (breakout_width_um >= width_um - 0.5) return false;
        if (max_breakout_um && *max_breakout_um <= kEpsUm) return false;
        if (max_leg_length_um && *max_leg_length_um <= kEpsUm) return false;
        if (max_narrow_share && *max_narrow_share <= kEpsUm) return false;
        return std::find(narrow_leg_layer_indices.begin(), narrow_leg_layer_indices.end(), layer) !=
               narrow_leg_layer_indices.end();
    }

    double effective_breakout_limit_um() const {
        double lim = std::numeric_limits<double>::infinity();
        if (max_breakout_um) lim = std::min(lim, *max_breakout_um);
        if (max_leg_length_um) lim = std::min(lim, *max_leg_length_um);
        return lim;
    }
};

bool layer_list_contains(const std::vector<int>& layers, int l) {
    return std::find(layers.begin(), layers.end(), l) != layers.end();
}

struct NativeBoardContext {
    const KiCadPcb* pcb = nullptr;
    std::vector<std::string> copper_layers;
    std::map<std::string, int> layer_to_idx;

    std::vector<EdgeSegment> edge_segments;
    std::vector<Box> edge_boxes;
    std::vector<Vec2> board_outline;
    std::vector<std::string> outline_notes;
    Box board_bbox;
    bool has_outline = false;

    std::vector<PadObstacle> pads;
    std::vector<SegObstacle> static_segs;
    std::vector<ViaObstacle> static_vias;
    std::vector<DrillObstacle> static_drills;
    std::vector<ZoneObstacle> filled_zones;
    std::vector<KeepoutObstacle> keepouts;
    std::map<std::string_view, double> dsn_clearance;
    double dsn_hole_clearance = 0;

    void add_dsn_keepouts(const Board& board, const RouterOptions& options) {
        for (const auto& ko : board.keepouts) {
            if (ko.source == Keepout::Source::RuleArea || ko.kind == Keepout::Kind::Mask || ko.allowed_net >= 0)
                continue;
            KeepoutObstacle obstacle;
            obstacle.dsn = true;
            obstacle.block_tracks = ko.kind != Keepout::Kind::Via;
            obstacle.block_vias = ko.kind != Keepout::Kind::Wire;
            // Board to KiCad coordinates: reflect Y, including every window.
            obstacle.shape = Transform{{}, 180, true}.apply(ko.shape);
            obstacle.bbox = obstacle.shape.bbox();
            // validate_native_plan has checked layer order, including user aliases.
            for (int i = 0; i < static_cast<int>(board.layers.size()); ++i)
                if (ko.layer < 0 || ko.layer == i) obstacle.layers.push_back(i);
            keepouts.push_back(std::move(obstacle));
        }
        for (int i = 0; i < static_cast<int>(board.nets.size()); ++i)
            dsn_clearance.emplace(board.nets[i].name, detail::net_clearance(board, i, options));
        dsn_hole_clearance = options.hole_clearance_um + options.clearance_margin_um;
    }

    std::vector<DynamicSeg> dyn_segs;
    std::vector<DynamicVia> dyn_vias;
    std::vector<GuardHalo> guard_halos;
    std::vector<Vec2> active_pair_endpoints;

    explicit NativeBoardContext(const KiCadPcb& p) : pcb(&p) {
        copper_layers = p.copper_layer_names();
        for (int i = 0; i < static_cast<int>(copper_layers.size()); ++i) {
            layer_to_idx[copper_layers[static_cast<std::size_t>(i)]] = i;
        }

        auto edge_cuts = detail::read_edge_cuts(p);
        edge_segments = std::move(edge_cuts.segments);
        board_outline = std::move(edge_cuts.outline);
        outline_notes = std::move(edge_cuts.notes);
        for (const auto& e : edge_segments) {
            board_bbox.add(e.a);
            board_bbox.add(e.b);
        }
        edge_boxes = detail::edge_blocks(edge_segments);
        has_outline = !board_outline.empty();

        for (const auto& fp : p.footprints) {
            for (const auto& pad : fp.pads) {
                std::vector<int> lidxs;
                for (const auto& lname : pad.copper_layers) {
                    auto it = layer_to_idx.find(lname);
                    if (it != layer_to_idx.end()) lidxs.push_back(it->second);
                }
                if (!lidxs.empty()) {
                    Shape sh = pad.copper_shape_world();
                    Box bb = sh.bbox();
                    if (!has_outline) board_bbox.add(bb);
                    pads.push_back({std::move(sh), bb, pad.net_name, std::move(lidxs), pad.drill_um, pad.position_um});
                }
                if (pad.drill_um > kEpsUm) {
                    static_drills.push_back({pad.position_um, pad.drill_um * 0.5, pad.net_name});
                    if (!has_outline) board_bbox.add(pad.position_um);
                }
            }
        }

        auto add_obstacle = [&](const KiCadSegment& seg) {
            auto it = layer_to_idx.find(seg.layer);
            if (it == layer_to_idx.end()) return;
            const double hw = seg.width_um * 0.5;
            Box bb = Shape::capsule(seg.start_um, seg.end_um, hw).bbox();
            if (!has_outline) board_bbox.add(bb);
            static_segs.push_back({seg.start_um, seg.end_um, hw, bb, it->second, seg.net_name});
        };
        for (const auto& seg : p.segments) add_obstacle(seg);
        for (const auto& arc : p.arcs) {
            for (const auto& chord : arc.chords(true)) add_obstacle(chord);
        }

        for (const auto& via : p.vias) {
            std::vector<int> span;
            for (const auto& l : via.span_layers) {
                auto it = layer_to_idx.find(l);
                if (it != layer_to_idx.end()) span.push_back(it->second);
            }
            if (span.empty()) {
                for (int i = 0; i < static_cast<int>(copper_layers.size()); ++i) span.push_back(i);
            }
            if (!has_outline) board_bbox.add(via.position_um);
            static_vias.push_back({via.position_um, via.size_um * 0.5, via.drill_um * 0.5, span, via.net_name});
            if (via.drill_um > kEpsUm) {
                static_drills.push_back({via.position_um, via.drill_um * 0.5, via.net_name});
            }
        }

        for (const auto& z : p.zones) {
            if (z.is_keepout && z.outline_um.size() >= 3) {
                KeepoutObstacle ko;
                ko.shape = z.area();
                ko.bbox = ko.shape.bbox();
                for (const auto& l : z.layers) {
                    auto it = layer_to_idx.find(l);
                    if (it != layer_to_idx.end()) ko.layers.push_back(it->second);
                }
                if (z.top_level_index < p.root.items.size()) {
                    if (const auto* kn = p.root.items[z.top_level_index].find("keepout")) {
                        if (const auto* tr = kn->find("tracks"); tr && tr->size() >= 2) {
                            ko.block_tracks = (tr->atom_at(1) == "not_allowed");
                        }
                        if (const auto* vi = kn->find("vias"); vi && vi->size() >= 2) {
                            ko.block_vias = (vi->atom_at(1) == "not_allowed");
                        }
                    }
                }
                if (!ko.layers.empty() && (ko.block_tracks || ko.block_vias)) {
                    keepouts.push_back(std::move(ko));
                }
            } else if (!z.is_keepout) {
                const bool fixed = zone_fill_is_fixed(p, z);
                for (const auto& fp : z.filled_polygons) {
                    auto it = layer_to_idx.find(fp.layer);
                    if (it == layer_to_idx.end() || fp.pts_um.size() < 3) continue;
                    Shape sh = Shape::polygon(fp.pts_um);
                    filled_zones.push_back({std::move(sh), fp.bbox_um, it->second, fp.net_name, fixed});
                }
            }
        }

        if (board_bbox.empty()) {
            board_bbox = {0.0, 0.0, 50000.0, 50000.0};
        } else if (!has_outline) {
            board_bbox = board_bbox.inflated(10000.0);
        }
    }

    int layer_index(std::string_view name) const {
        auto it = layer_to_idx.find(std::string(name));
        return it == layer_to_idx.end() ? -1 : it->second;
    }

    bool segment_inside_edges(Vec2 a, Vec2 b, double copper_r, double edge_clr, double static_margin) const {
        if (has_outline) {
            if (!point_in_polygon(a, board_outline) || !point_in_polygon(b, board_outline)) return false;
        }
        const double req_base = copper_r + edge_clr + static_margin;
        return detail::segment_clears_edges(a, b, req_base, kEpsUm, edge_segments, edge_boxes);
    }

    bool point_inside_edges(Vec2 p, double copper_r, double edge_clr, double static_margin) const {
        return segment_inside_edges(p, p, copper_r, edge_clr, static_margin);
    }

    bool segment_clear(int layer, Vec2 a, Vec2 b, double half_w, std::string_view net,
                       const PairRoutingRules& r,
                       const std::vector<DynamicSeg>* extra_segs = nullptr,
                       const std::vector<DynamicVia>* extra_vias = nullptr,
                       std::string* blocker = nullptr,
                       bool check_dyn = true,
                       int* hit_pair_index = nullptr,
                       bool check_guards = true) const {
        if (hit_pair_index) *hit_pair_index = -1;
        // Only a failed search asks for the name of the obstacle.
        auto blocked = [&](const char* what, std::string_view owner) {
            if (blocker) {
                *blocker = what;
                if (!owner.empty()) *blocker += " of net " + std::string(owner);
            }
            return false;
        };
        if (!segment_inside_edges(a, b, half_w, r.edge_clearance_um, r.static_margin_um)) return blocked("the board edge", {});

        const Box sbb = Shape::capsule(a, b, 0.0).bbox();
        const double static_clr = half_w + r.clearance_um + r.static_margin_um;
        const double routed_clr = half_w + r.clearance_um + r.routed_margin_um;
        const double static_hole_clr = half_w + r.hole_clearance_um + r.static_margin_um;
        const double routed_hole_clr = half_w + r.hole_clearance_um + r.routed_margin_um;

        // 1. Static pads
        for (const auto& pad : pads) {
            if (pad.net_name == net) continue;
            if (!layer_list_contains(pad.layers, layer)) continue;
            if (sbb.x1 + static_clr < pad.bbox.x0 || sbb.x0 - static_clr > pad.bbox.x1 ||
                sbb.y1 + static_clr < pad.bbox.y0 || sbb.y0 - static_clr > pad.bbox.y1) {
                continue;
            }
            if (segment_closer_than(a, b, pad.shape, static_clr)) return blocked("a pad", pad.net_name);
        }

        // 2. Static drills (hole clearance against foreign copper)
        for (const auto& dr : static_drills) {
            if (dr.net_name == net) continue;
            const double req = dr.drill_r + static_hole_clr;
            if (sbb.x1 + req < dr.pos.x || sbb.x0 - req > dr.pos.x ||
                sbb.y1 + req < dr.pos.y || sbb.y0 - req > dr.pos.y) {
                continue;
            }
            if (dist_point_segment(dr.pos, a, b) + kEpsUm < req) return blocked("a hole", dr.net_name);
        }

        // 3. Static segments
        for (const auto& s : static_segs) {
            if (s.layer != layer || s.net_name == net) continue;
            const double req = s.half_w + static_clr;
            if (sbb.x1 + req < s.bbox.x0 || sbb.x0 - req > s.bbox.x1 ||
                sbb.y1 + req < s.bbox.y0 || sbb.y0 - req > s.bbox.y1) {
                continue;
            }
            if (dist_segment_segment(a, b, s.a, s.b) + kEpsUm < req) return blocked("a track", s.net_name);
        }

        // 4. Static vias
        for (const auto& v : static_vias) {
            if (v.net_name == net) continue;
            if (layer_list_contains(v.span_layers, layer)) {
                const double req = v.copper_r + static_clr;
                if (dist_point_segment(v.pos, a, b) + kEpsUm < req) return blocked("a via", v.net_name);
            }
        }

        // 5. Keepout zones
        for (const auto& ko : keepouts) {
            if (!ko.block_tracks || !layer_list_contains(ko.layers, layer)) continue;
            const double req = half_w + (ko.dsn ? dsn_clearance.at(net) : r.static_margin_um);
            if (sbb.x1 + req < ko.bbox.x0 || sbb.x0 - req > ko.bbox.x1 ||
                sbb.y1 + req < ko.bbox.y0 || sbb.y0 - req > ko.bbox.y1) {
                continue;
            }
            if (segment_closer_than(a, b, ko.shape, req)) return blocked(ko.dsn ? "a DSN keepout" : "a rule area", {});
        }

        // 6. Fixed fills of foreign nets on the same layer
        for (const auto& z : filled_zones) {
            if (!z.fixed || z.layer != layer || z.net_name == net) continue;
            if (sbb.x1 + static_clr < z.bbox.x0 || sbb.x0 - static_clr > z.bbox.x1 ||
                sbb.y1 + static_clr < z.bbox.y0 || sbb.y0 - static_clr > z.bbox.y1) {
                continue;
            }
            if (segment_closer_than(a, b, z.shape, static_clr)) return blocked("a fixed fill", z.net_name);
        }

        // 7. Dynamic committed & extra segments
        auto check_dyn_segs = [&](const std::vector<DynamicSeg>& list) -> bool {
            for (const auto& s : list) {
                if (s.layer != layer || s.net_name == net) continue;
                const double req = s.half_w + routed_clr;
                if (sbb.x1 + req < s.bbox.x0 || sbb.x0 - req > s.bbox.x1 ||
                    sbb.y1 + req < s.bbox.y0 || sbb.y0 - req > s.bbox.y1) {
                    continue;
                }
                if (dist_segment_segment(a, b, s.a, s.b) + kEpsUm < req) {
                    if (hit_pair_index && s.pair_index >= 0) *hit_pair_index = s.pair_index;
                    return blocked("a track", s.net_name);
                }
            }
            return true;
        };
        if (check_dyn && !check_dyn_segs(dyn_segs)) return false;
        if (extra_segs && !check_dyn_segs(*extra_segs)) return false;

        // 8. Dynamic committed & extra vias
        auto check_dyn_vias = [&](const std::vector<DynamicVia>& list) -> bool {
            for (const auto& v : list) {
                if (v.net_name == net) continue;
                const double req_hole = v.drill_r + routed_hole_clr;
                const double req_cu = layer_list_contains(v.span_layers, layer) ? (v.copper_r + routed_clr) : 0.0;
                const double req = std::max(req_hole, req_cu);
                if (dist_point_segment(v.pos, a, b) + kEpsUm < req) {
                    if (hit_pair_index && v.pair_index >= 0) *hit_pair_index = v.pair_index;
                    return blocked("a via", v.net_name);
                }
            }
            return true;
        };
        if (check_dyn && !check_dyn_vias(dyn_vias)) return false;
        if (extra_vias && !check_dyn_vias(*extra_vias)) return false;

        // 9. Guard halos around trapped non-pair pads (plan item 1106).
        if (check_guards && !guard_halos.empty()) {
            for (const auto& gh : guard_halos) {
                if (!layer_list_contains(gh.layers, layer)) continue;
                const double req = half_w + r.clearance_um + r.static_margin_um + gh.standoff_um;
                if (sbb.x1 + req < gh.bbox.x0 || sbb.x0 - req > gh.bbox.x1 ||
                    sbb.y1 + req < gh.bbox.y0 || sbb.y0 - req > gh.bbox.y1) {
                    continue;
                }
                if (!segment_closer_than(a, b, gh.shape, req)) continue;
                // When a pair's own endpoint pad sits inside `req` of the guarded non-pair pad
                // (e.g. adjacent pins on the same IC row), allow segments that remain strictly in
                // the half-plane on the endpoint's side away from the guarded pad and never move
                // closer to the guarded pad than the endpoint itself.
                bool allowed_away = false;
                for (const Vec2& ep : active_pair_endpoints) {
                    const double d_ep = dist_point_shape(ep, gh.shape);
                    if (d_ep >= req) continue;
                    const Vec2 away = ep - gh.pos;
                    const double away_len = norm(away);
                    if (away_len <= 1.0) continue;
                    const Vec2 u_away = away * (1.0 / away_len);
                    if (dot(a - ep, u_away) >= -1.0 && dot(b - ep, u_away) >= -1.0 &&
                        !segment_closer_than(a, b, gh.shape, std::max(0.0, d_ep - 1.0))) {
                        allowed_away = true;
                        break;
                    }
                }
                if (!allowed_away) return blocked("a guard halo", gh.pad_id);
            }
        }

        return true;
    }

    bool via_clear(Vec2 pos, const std::vector<int>& span_layers, double copper_r, double drill_r,
                   std::string_view net, const PairRoutingRules& r,
                   const std::vector<DynamicSeg>* extra_segs = nullptr,
                   const std::vector<DynamicVia>* extra_vias = nullptr,
                   int entry_layer = -1, int exit_layer = -1,
                   bool check_dyn = true,
                   int* hit_pair_index = nullptr,
                   bool check_guards = true) const {
        if (hit_pair_index) *hit_pair_index = -1;
        if (!point_inside_edges(pos, copper_r, r.edge_clearance_um, r.static_margin_um)) return false;

        const double static_clr = copper_r + r.clearance_um + r.static_margin_um;
        const double routed_clr = copper_r + r.clearance_um + r.routed_margin_um;
        const double static_hole_clr = drill_r + r.hole_clearance_um + r.static_margin_um;
        const double routed_hole_clr = drill_r + r.hole_clearance_um + r.routed_margin_um;

        auto spans_any = [&](const std::vector<int>& other_layers) {
            for (int l : other_layers) {
                if (layer_list_contains(span_layers, l)) return true;
            }
            return false;
        };

        // 1. Static pads
        for (const auto& pad : pads) {
            if (pad.net_name == net) {
                // Never drill a via into a THT pad's drill even on the same net.
                if (pad.drill_um > kEpsUm) {
                    const double req_hh = drill_r + pad.drill_um * 0.5 + r.hole_to_hole_um + r.static_margin_um;
                    if (norm(pos - pad.pos) + kEpsUm < req_hh) return false;
                }
                continue;
            }
            const bool layer_hit = spans_any(pad.layers);
            const double req = layer_hit ? std::max(static_clr, static_hole_clr) : static_hole_clr;
            if (pos.x + req < pad.bbox.x0 || pos.x - req > pad.bbox.x1 ||
                pos.y + req < pad.bbox.y0 || pos.y - req > pad.bbox.y1) {
                continue;
            }
            if (dist_point_shape(pos, pad.shape) + kEpsUm < req) return false;
        }

        // 2. Static drills (hole-to-hole applies to ALL nets; hole-to-copper to foreign nets)
        for (const auto& dr : static_drills) {
            const double req_hh = drill_r + dr.drill_r + (dr.net_name == net ? r.hole_to_hole_um : r.hole_to_hole_other_um) + r.static_margin_um;
            const double req_hc = (dr.net_name != net)
                                      ? (copper_r + dr.drill_r + r.hole_clearance_um + r.static_margin_um)
                                      : 0.0;
            const double req = std::max(req_hh, req_hc);
            if (norm(pos - dr.pos) + kEpsUm < req) return false;
        }

        // 3. Static segments
        for (const auto& s : static_segs) {
            if (s.net_name == net) continue;
            const bool layer_hit = layer_list_contains(span_layers, s.layer);
            const double req_cu = layer_hit ? (s.half_w + static_clr) : 0.0;
            const double req_hc = s.half_w + static_hole_clr;
            const double req = std::max(req_cu, req_hc);
            if (pos.x + req < s.bbox.x0 || pos.x - req > s.bbox.x1 ||
                pos.y + req < s.bbox.y0 || pos.y - req > s.bbox.y1) {
                continue;
            }
            if (dist_point_segment(pos, s.a, s.b) + kEpsUm < req) return false;
        }

        // 4. Static vias
        for (const auto& v : static_vias) {
            const double req_hh = drill_r + v.drill_r + (v.net_name == net ? r.hole_to_hole_um : r.hole_to_hole_other_um) + r.static_margin_um;
            double req = req_hh;
            if (v.net_name != net) {
                if (spans_any(v.span_layers)) req = std::max(req, v.copper_r + static_clr);
                req = std::max(req, v.copper_r + static_hole_clr);
                req = std::max(req, copper_r + v.drill_r + r.hole_clearance_um + r.static_margin_um);
            }
            if (norm(pos - v.pos) + kEpsUm < req) return false;
        }

        // 5. Keepout zones
        for (const auto& ko : keepouts) {
            if (!ko.block_vias || !spans_any(ko.layers)) continue;
            double req = copper_r + (ko.dsn ? dsn_clearance.at(net) : r.static_margin_um);
            if (ko.dsn && ko.block_tracks && drill_r > 0)
                req = std::max(req, drill_r + dsn_hole_clearance);
            if (pos.x + req < ko.bbox.x0 || pos.x - req > ko.bbox.x1 ||
                pos.y + req < ko.bbox.y0 || pos.y - req > ko.bbox.y1) {
                continue;
            }
            if (dist_point_shape(pos, ko.shape) + kEpsUm < req) return false;
        }

        // 6. Fixed fills on entry/exit signal layers: reject sites colliding with
        //    foreign filled copper on the via's entry or exit signal layers, while allowing
        //    through vias to pass through intermediate reference-plane layers (where KiCad's
        //    zone filler carves antipads around through vias).
        for (const auto& z : filled_zones) {
            if (!z.fixed || z.net_name == net || !layer_list_contains(span_layers, z.layer)) continue;
            if (entry_layer >= 0 && exit_layer >= 0 && z.layer != entry_layer && z.layer != exit_layer) {
                continue;
            }
            const double req = std::max(static_clr, static_hole_clr);
            if (pos.x + req < z.bbox.x0 || pos.x - req > z.bbox.x1 ||
                pos.y + req < z.bbox.y0 || pos.y - req > z.bbox.y1) {
                continue;
            }
            if (dist_point_shape(pos, z.shape) + kEpsUm < req) return false;
        }

        // 7. Dynamic segments
        auto check_dyn_segs = [&](const std::vector<DynamicSeg>& list) -> bool {
            for (const auto& s : list) {
                if (s.net_name == net) continue;
                const bool layer_hit = layer_list_contains(span_layers, s.layer);
                const double req = std::max(layer_hit ? (s.half_w + routed_clr) : 0.0, s.half_w + routed_hole_clr);
                if (dist_point_segment(pos, s.a, s.b) + kEpsUm < req) {
                    if (hit_pair_index && s.pair_index >= 0) *hit_pair_index = s.pair_index;
                    return false;
                }
            }
            return true;
        };
        if (check_dyn && !check_dyn_segs(dyn_segs)) return false;
        if (extra_segs && !check_dyn_segs(*extra_segs)) return false;

        // 8. Dynamic vias (hole-to-hole applies even on same net!)
        auto check_dyn_vias = [&](const std::vector<DynamicVia>& list) -> bool {
            for (const auto& v : list) {
                double req = drill_r + v.drill_r + (v.net_name == net ? r.hole_to_hole_um : r.hole_to_hole_other_um) + r.routed_margin_um;
                if (v.net_name != net) {
                    if (spans_any(v.span_layers)) req = std::max(req, v.copper_r + routed_clr);
                    req = std::max(req, v.copper_r + routed_hole_clr);
                    req = std::max(req, copper_r + v.drill_r + r.hole_clearance_um + r.routed_margin_um);
                }
                if (norm(pos - v.pos) + kEpsUm < req) {
                    if (hit_pair_index && v.pair_index >= 0) *hit_pair_index = v.pair_index;
                    return false;
                }
            }
            return true;
        };
        if (check_dyn && !check_dyn_vias(dyn_vias)) return false;
        if (extra_vias && !check_dyn_vias(*extra_vias)) return false;

        // 9. Guard halos around trapped non-pair pads (plan item 1106).
        if (check_guards && !guard_halos.empty()) {
            for (const auto& gh : guard_halos) {
                if (!spans_any(gh.layers)) continue;
                const double req = std::max(static_clr, static_hole_clr) + gh.standoff_um;
                if (pos.x + req < gh.bbox.x0 || pos.x - req > gh.bbox.x1 ||
                    pos.y + req < gh.bbox.y0 || pos.y - req > gh.bbox.y1) {
                    continue;
                }
                if (dist_point_shape(pos, gh.shape) + kEpsUm < req) return false;
            }
        }

        return true;
    }

    // Reference-plane helpers (for return-path check & ref-gap routing cost)
    std::vector<int> reference_layers_for(int sig_layer, const DiffPairIntent& intent) const {
        std::vector<int> refs;
        const std::string& lname = copper_layers[static_cast<std::size_t>(sig_layer)];
        std::pair<std::string, std::string> adj =
            pcb->stackup.has_stackup ? pcb->stackup.adjacent_copper_layers(lname)
                                     : std::pair<std::string, std::string>{
                                           sig_layer > 0 ? copper_layers[static_cast<std::size_t>(sig_layer - 1)] : "",
                                           sig_layer + 1 < static_cast<int>(copper_layers.size())
                                               ? copper_layers[static_cast<std::size_t>(sig_layer + 1)]
                                               : ""};
        if (!intent.reference_layers.empty()) {
            for (const auto& rl : intent.reference_layers) {
                if (rl == adj.first || rl == adj.second) {
                    int idx = layer_index(rl);
                    if (idx >= 0) refs.push_back(idx);
                }
            }
        } else {
            if (!adj.first.empty()) {
                int idx = layer_index(adj.first);
                if (idx >= 0) refs.push_back(idx);
            }
            if (!adj.second.empty()) {
                int idx = layer_index(adj.second);
                if (idx >= 0) refs.push_back(idx);
            }
        }
        return refs;
    }

    bool point_has_reference_copper(int ref_layer, Vec2 p, const DiffPairIntent& intent) const {
        for (const auto& z : filled_zones) {
            if (z.layer != ref_layer) continue;
            if (z.net_name == intent.net_p || z.net_name == intent.net_n) continue;
            if (!intent.reference_nets.empty() &&
                std::find(intent.reference_nets.begin(), intent.reference_nets.end(), z.net_name) ==
                    intent.reference_nets.end()) {
                continue;
            }
            if (!z.bbox.inflated(1.0).contains(p)) continue;
            if (point_in_shape(p, z.shape)) return true;
        }
        return false;
    }

    bool layer_has_any_reference_zones(int ref_layer, const DiffPairIntent& intent) const {
        for (const auto& z : filled_zones) {
            if (z.layer != ref_layer) continue;
            if (z.net_name == intent.net_p || z.net_name == intent.net_n) continue;
            if (!intent.reference_nets.empty() &&
                std::find(intent.reference_nets.begin(), intent.reference_nets.end(), z.net_name) ==
                    intent.reference_nets.end()) {
                continue;
            }
            return true;
        }
        return false;
    }

    // Returns fraction [0, 1] of segment (a, b) on `sig_layer` lacking filled reference copper
    // when reference copper exists on an adjacent reference layer.
    double segment_ref_gap_fraction(int sig_layer, Vec2 a, Vec2 b, const DiffPairIntent& intent) const {
        const auto refs = reference_layers_for(sig_layer, intent);
        if (refs.empty()) return 0.0;
        bool any_ref_zones = false;
        for (int rl : refs) {
            if (layer_has_any_reference_zones(rl, intent)) any_ref_zones = true;
        }
        if (!any_ref_zones) return 0.0;
        constexpr int kSamples = 3;
        int missing = 0;
        for (int i = 0; i < kSamples; ++i) {
            const double t = (static_cast<double>(i) + 0.5) / kSamples;
            const Vec2 pt = a + (b - a) * t;
            bool covered = false;
            for (int rl : refs) {
                if (point_has_reference_copper(rl, pt, intent)) {
                    covered = true;
                    break;
                }
            }
            if (!covered) ++missing;
        }
        return static_cast<double>(missing) / kSamples;
    }

    void check_return_path(Vec2 center_pos, int from_layer, int to_layer, const DiffPairIntent& intent,
                           double max_dist_um, bool& checked, bool& ok, std::string& note) const {
        checked = false;
        ok = true;
        note.clear();

        const auto refs_from = reference_layers_for(from_layer, intent);
        const auto refs_to = reference_layers_for(to_layer, intent);
        if (refs_from.empty() || refs_to.empty()) {
            note = "stackup/reference layers unavailable; return-path check skipped";
            return;
        }
        if (!pcb->stackup.has_stackup && intent.reference_layers.empty() && filled_zones.empty()) {
            note = "no stackup or filled reference zones; return-path check skipped";
            return;
        }
        checked = true;

        // If from_layer and to_layer share an adjacent reference layer, return current stays on the same plane.
        for (int r1 : refs_from) {
            if (layer_list_contains(refs_to, r1)) {
                note = "shared reference layer " + copper_layers[static_cast<std::size_t>(r1)];
                ok = true;
                return;
            }
        }

        // Different reference planes: look for a stitching via or THT pad on a reference net
        // within max_dist_um that connects a reference layer of `from_layer` to one of `to_layer`.
        std::set<std::string> ref_nets(intent.reference_nets.begin(), intent.reference_nets.end());
        if (ref_nets.empty()) {
            for (const auto& z : filled_zones) {
                if (layer_list_contains(refs_from, z.layer) || layer_list_contains(refs_to, z.layer)) {
                    if (!z.net_name.empty() && z.net_name != intent.net_p && z.net_name != intent.net_n) {
                        ref_nets.insert(z.net_name);
                    }
                }
            }
            if (ref_nets.empty()) {
                for (const auto& n : pcb->nets) {
                    if (n.name == "GND" || n.name == "/GND" || n.name == "AGND" || n.name == "DGND") {
                        ref_nets.insert(n.name);
                    }
                }
            }
        }

        double best_dist = std::numeric_limits<double>::infinity();
        std::string best_net;
        auto check_site = [&](Vec2 pos, const std::string& net_name, const std::vector<int>& span) {
            if (net_name.empty() || net_name == intent.net_p || net_name == intent.net_n) return;
            if (!ref_nets.empty() && !ref_nets.count(net_name)) return;
            bool hits_from = false;
            bool hits_to = false;
            for (int r1 : refs_from) {
                if (layer_list_contains(span, r1)) hits_from = true;
            }
            for (int r2 : refs_to) {
                if (layer_list_contains(span, r2)) hits_to = true;
            }
            if (!hits_from || !hits_to) return;
            const double d = norm(pos - center_pos);
            if (d < best_dist) {
                best_dist = d;
                best_net = net_name;
            }
        };

        for (const auto& v : static_vias) check_site(v.pos, v.net_name, v.span_layers);
        for (const auto& p : pads) {
            if (p.drill_um > kEpsUm) check_site(p.pos, p.net_name, p.layers);
        }

        if (best_dist <= max_dist_um + kEpsUm) {
            ok = true;
            note = "return stitching via on '" + best_net + "' at " + format_um_clean(best_dist) + " um";
        } else {
            ok = false;
            note = "no reference-net stitching via within " + format_um_clean(max_dist_um) +
                   " um bridging " + copper_layers[static_cast<std::size_t>(refs_from.front())] +
                   " and " + copper_layers[static_cast<std::size_t>(refs_to.front())];
        }
    }
};

// ---------------------------------------------------------------------------
// Rule normalization, permitted transitions, and hard-limit validation
// ---------------------------------------------------------------------------

KiCadDesignRules apply_kicad_defaults_if_needed(const KiCadDesignRules& rules, bool use_defaults) {
    KiCadDesignRules eff = rules;
    if (!use_defaults) return eff;

    if (!eff.board_rules.min_track_width_um) eff.board_rules.min_track_width_um = kKiCadDefaultMinTrackWidthUm;
    bool any_class_clearance = false;
    for (const auto& nc : eff.net_classes) {
        if (nc.clearance_um && *nc.clearance_um > 0.0) {
            any_class_clearance = true;
            break;
        }
    }
    if (!eff.board_rules.min_clearance_um && !any_class_clearance) {
        eff.board_rules.min_clearance_um = kKiCadDefaultClearanceUm;
    }
    if (!eff.board_rules.min_via_diameter_um) eff.board_rules.min_via_diameter_um = kKiCadDefaultMinViaDiaUm;
    if (!eff.board_rules.min_via_drill_um) eff.board_rules.min_via_drill_um = kKiCadDefaultMinViaDrillUm;
    if (!eff.board_rules.min_via_annular_width_um) {
        eff.board_rules.min_via_annular_width_um = kKiCadDefaultMinViaAnnularUm;
    }
    if (!eff.board_rules.min_hole_clearance_um) eff.board_rules.min_hole_clearance_um = kKiCadDefaultMinHoleClearanceUm;
    if (!eff.board_rules.min_hole_to_hole_um) eff.board_rules.min_hole_to_hole_um = kKiCadDefaultMinHoleToHoleUm;
    if (!eff.board_rules.min_copper_edge_clearance_um) {
        eff.board_rules.min_copper_edge_clearance_um = kKiCadDefaultMinEdgeClearanceUm;
    }
    return eff;
}

// A permitted transition can require a larger via than the default for this pair.
double paired_via_pitch(const PairRoutingRules& r, double dia, double drill) {
    const double min_cu_pitch = dia + std::max(r.clearance_um, r.via_gap_um) + r.routed_margin_um;
    const double min_hh_pitch = drill + r.hole_to_hole_other_um + r.routed_margin_um;
    const double min_hc_pitch = 0.5 * (dia + drill) + r.hole_clearance_um + r.routed_margin_um;
    const double min_trk_via_pitch =
        std::max(r.half_w_um + 0.5 * dia + r.clearance_um + r.routed_margin_um,
                 r.half_w_um + 0.5 * drill + r.hole_clearance_um + r.routed_margin_um);
    const double pitch = std::max({min_cu_pitch, min_hh_pitch, min_hc_pitch, min_trk_via_pitch, r.pitch_um});
    // Round up cleanly to 10 um for crisp deterministic KiCad coordinates.
    return std::ceil(pitch / 10.0 - 1e-9) * 10.0;
}

struct ViaTransitionSpec {
    bool permitted = false;
    std::string via_type = "through";
    int span_start = 0;
    int span_end = 0;
    std::vector<int> span_layers;
    double size_um = 0.0;
    double drill_um = 0.0;
};

ViaTransitionSpec evaluate_via_transition(const NativeBoardContext& board, const DiffPairIntent& intent,
                                          const PairRoutingRules& r, int from_l, int to_l) {
    ViaTransitionSpec spec;
    if (from_l == to_l || from_l < 0 || to_l < 0 ||
        from_l >= static_cast<int>(board.copper_layers.size()) ||
        to_l >= static_cast<int>(board.copper_layers.size())) {
        return spec;
    }
    const std::string& l_from = board.copper_layers[static_cast<std::size_t>(from_l)];
    const std::string& l_to = board.copper_layers[static_cast<std::size_t>(to_l)];
    const int n_layers = static_cast<int>(board.copper_layers.size());

    auto fill_span = [&](const std::string& vtype, double dia, double drl) -> bool {
        if (vtype == "blind" && !r.allow_blind_buried) return false;
        if (vtype == "micro" && !r.allow_microvias) return false;
        spec.via_type = vtype;
        if (vtype == "through") {
            spec.span_start = 0;
            spec.span_end = n_layers - 1;
        } else {
            spec.span_start = std::min(from_l, to_l);
            spec.span_end = std::max(from_l, to_l);
            if (vtype == "micro" && spec.span_end - spec.span_start != 1) return false;
        }
        spec.span_layers.clear();
        for (int i = spec.span_start; i <= spec.span_end; ++i) spec.span_layers.push_back(i);
        spec.drill_um = std::max(drl, r.via_drill_um);
        spec.size_um = std::max({dia, r.via_dia_um, spec.drill_um + 2.0 * r.via_annular_um});
        spec.permitted = true;
        return true;
    };

    if (!intent.permitted_transitions.empty()) {
        for (const auto& pt : intent.permitted_transitions) {
            const bool match = (pt.from_layer == l_from && pt.to_layer == l_to) ||
                               (pt.from_layer == l_to && pt.to_layer == l_from);
            if (!match) continue;
            const std::string vtype = pt.via_type.empty() ? "through" : pt.via_type;
            const double dia = pt.diameter_um.value_or(r.via_dia_um);
            const double drl = pt.drill_um.value_or(r.via_drill_um);
            if (fill_span(vtype, dia, drl)) return spec;
        }
        return spec;
    }

    // Default: through-hole via spanning F.Cu..B.Cu.
    fill_span("through", r.via_dia_um, r.via_drill_um);
    return spec;
}

// Use one P pad and one N pad on each footprint. The source and load set the direction.
bool extract_fly_by(const KiCadPcb& pcb, const DiffPairIntent& intent, std::vector<DiffPairIntent>& hops) {
    const auto& src = intent.source_p->footprint_ref;
    const auto& dst = intent.load_p->footprint_ref;
    if (src != intent.source_n->footprint_ref || dst != intent.load_n->footprint_ref || src == dst) return false;

    std::map<std::string, const KiCadPad*> pos, neg;
    for (const auto* pad : pcb.pads_on_net(intent.net_p)) {
        if (!pos.emplace(pad->footprint_ref, pad).second) return false;
    }
    for (const auto* pad : pcb.pads_on_net(intent.net_n)) {
        if (!neg.emplace(pad->footprint_ref, pad).second) return false;
    }
    if (pos.size() != neg.size()) return false;
    const Vec2 start = (intent.source_p->position_um + intent.source_n->position_um) * 0.5;
    const Vec2 axis = (intent.load_p->position_um + intent.load_n->position_um) * 0.5 - start;
    std::map<double, std::string> stations;
    for (const auto& [ref, p] : pos) {
        if (ref == src || ref == dst) continue;
        if (!neg.count(ref) || ref.empty()) return false;
        const auto* n = neg.at(ref);
        if (norm(p->position_um - n->position_um) < 1.0) return false;
        const double along = dot((p->position_um + n->position_um) * 0.5 - start, axis);
        if (!(along > 0 && along < dot(axis, axis)) || !stations.emplace(along, ref).second) return false;
    }
    auto endpoint = [](const KiCadPad& pad) {
        return DiffPairEndpoint{pad.footprint_ref, pad.pad_number, pad.uuid, pad.position_um, pad.copper_layers,
                                pad.package_delay_ps, pad.package_length_um};
    };
    DiffPairIntent hop = intent;
    for (const auto& [distance, ref] : stations) {
        hop.load_p = endpoint(*pos.at(ref));
        hop.load_n = endpoint(*neg.at(ref));
        hops.push_back(hop);
        hop.source_p = hop.load_p;
        hop.source_n = hop.load_n;
    }
    hop.load_p = intent.load_p;
    hop.load_n = intent.load_n;
    hops.push_back(std::move(hop));
    return true;
}

// Make one hop to each pad pair of `between`, and one to the load.
bool make_hops(const KiCadPcb& pcb, const DiffPairIntent& intent, std::vector<DiffPairIntent>& hops,
               std::vector<std::string>& errors) {
    DiffPairIntent hop = intent;
    hop.between.clear();
    for (const auto& [p, n] : intent.between) {
        hop.load_p = p;
        hop.load_n = n;
        if (!resolve_pair_endpoints(pcb, hop, &errors)) return false;
        if (norm(hop.load_p->position_um - hop.load_n->position_um) < 1.0) {
            errors.push_back("differential pair '" + intent.name + "' has coincident P and N pads at " + p.footprint_ref);
            return false;
        }
        hops.push_back(hop);
        hop.source_p = hop.load_p;
        hop.source_n = hop.load_n;
    }
    hop.load_p = intent.load_p;
    hop.load_n = intent.load_n;
    hops.push_back(std::move(hop));
    return true;
}

bool prepare_pair_rules_and_validate(const NativeBoardContext& board, DiffPairIntent& intent,
                                     const KiCadDesignRules& raw_rules,
                                     const DiffPairRouteOptions& options, PairRoutingRules& out_rules,
                                     RoutedDiffPairResult& res) {
    res.pair_name = intent.name;
    res.net_p = intent.net_p;
    res.net_n = intent.net_n;
    res.strategy = options.strategy;

    // 1. Validate endpoints first (preserves both endpoints without proposing copper if incomplete).
    std::vector<std::string> ep_errors;
    if (!resolve_pair_endpoints(*board.pcb, intent, &ep_errors) || !intent.source_p || !intent.load_p ||
        !intent.source_n || !intent.load_n) {
        res.refused_hard_limit = true;
        if (ep_errors.empty()) {
            res.refusal_reasons.push_back("differential pair '" + intent.name +
                                          "' is missing resolved source or load endpoints");
        } else {
            for (const auto& e : ep_errors) res.refusal_reasons.push_back(e);
        }
        return false;
    }
    if (norm(intent.source_p->position_um - intent.source_n->position_um) < 1.0 ||
        norm(intent.load_p->position_um - intent.load_n->position_um) < 1.0) {
        res.refused_hard_limit = true;
        res.refusal_reasons.push_back("differential pair '" + intent.name +
                                      "' has coincident P and N endpoint pads");
        return false;
    }

    // 2. Apply KiCad defaults when requested and resolve rules before search.
    const KiCadDesignRules eff_rules = apply_kicad_defaults_if_needed(raw_rules, options.use_kicad_default_floors);
    res.resolved_rules = resolve_diff_pair_rules(*board.pcb, intent, eff_rules);

    // Check explicit negative/zero preferences before anything else.
    if (intent.preferred_gap_um && *intent.preferred_gap_um <= kEpsUm) {
        res.refused_hard_limit = true;
        res.refusal_reasons.push_back("impossible differential pair gap: requested preferred_gap_um (" +
                                      format_um_clean(*intent.preferred_gap_um) + " um) must be positive");
    }
    if (intent.preferred_width_um && *intent.preferred_width_um <= kEpsUm) {
        res.refused_hard_limit = true;
        res.refusal_reasons.push_back("impossible differential pair width: requested preferred_width_um (" +
                                      format_um_clean(*intent.preferred_width_um) + " um) must be positive");
    }
    if (intent.trunk_limits.trunk_width_um &&
        (!std::isfinite(*intent.trunk_limits.trunk_width_um) || *intent.trunk_limits.trunk_width_um <= kEpsUm)) {
        res.refused_hard_limit = true;
        res.refusal_reasons.push_back("impossible differential pair trunk width: trunk_width_um must be positive");
    }
    if (intent.trunk_limits.trunk_gap_um &&
        (!std::isfinite(*intent.trunk_limits.trunk_gap_um) || *intent.trunk_limits.trunk_gap_um <= kEpsUm)) {
        res.refused_hard_limit = true;
        res.refusal_reasons.push_back("impossible differential pair trunk gap: trunk_gap_um must be positive");
    }
    if (intent.trunk_limits.breakout_width_um &&
        (!std::isfinite(*intent.trunk_limits.breakout_width_um) || *intent.trunk_limits.breakout_width_um <= kEpsUm)) {
        res.refused_hard_limit = true;
        res.refusal_reasons.push_back("impossible breakout width: breakout_width_um must be positive");
    }
    if (intent.trunk_limits.max_breakout_um &&
        (!std::isfinite(*intent.trunk_limits.max_breakout_um) || *intent.trunk_limits.max_breakout_um < -kEpsUm)) {
        res.refused_hard_limit = true;
        res.refusal_reasons.push_back("invalid max_breakout_um: must be non-negative");
    }
    if (intent.trunk_limits.max_leg_length_um &&
        (!std::isfinite(*intent.trunk_limits.max_leg_length_um) || *intent.trunk_limits.max_leg_length_um < -kEpsUm)) {
        res.refused_hard_limit = true;
        res.refusal_reasons.push_back("invalid max_leg_length_um: must be non-negative");
    }
    if (intent.trunk_limits.max_narrow_share &&
        (!std::isfinite(*intent.trunk_limits.max_narrow_share) || *intent.trunk_limits.max_narrow_share < -kEpsUm ||
         *intent.trunk_limits.max_narrow_share > 1.0 + kEpsUm)) {
        res.refused_hard_limit = true;
        res.refusal_reasons.push_back("invalid max_narrow_share: must be in [0, 1]");
    }
    if (intent.trunk_limits.trunk_width_um && intent.preferred_width_um &&
        std::abs(*intent.trunk_limits.trunk_width_um - *intent.preferred_width_um) > 1e-6) {
        res.refused_hard_limit = true;
        res.refusal_reasons.push_back("conflicting pair widths: preferred_width_um (" +
                                      format_um_clean(*intent.preferred_width_um) + " um) differs from trunk_width_um (" +
                                      format_um_clean(*intent.trunk_limits.trunk_width_um) + " um)");
    }
    if (intent.trunk_limits.trunk_gap_um && intent.preferred_gap_um &&
        std::abs(*intent.trunk_limits.trunk_gap_um - *intent.preferred_gap_um) > 1e-6) {
        res.refused_hard_limit = true;
        res.refusal_reasons.push_back("conflicting pair gaps: preferred_gap_um (" +
                                      format_um_clean(*intent.preferred_gap_um) + " um) differs from trunk_gap_um (" +
                                      format_um_clean(*intent.trunk_limits.trunk_gap_um) + " um)");
    }

    // Check board-wide resolution conflicts.
    if (!res.resolved_rules.ok || !res.resolved_rules.hard_limit_conflicts.empty()) {
        res.refused_hard_limit = true;
        for (const auto& c : res.resolved_rules.hard_limit_conflicts) res.refusal_reasons.push_back(c);
    }

    // Determine allowed copper layers and also check layer-specific rule conflicts.
    std::vector<int> allowed_layers;
    if (intent.allowed_layers.empty()) {
        for (int i = 0; i < static_cast<int>(board.copper_layers.size()); ++i) allowed_layers.push_back(i);
    } else {
        for (const auto& lname : intent.allowed_layers) {
            int idx = board.layer_index(lname);
            if (idx >= 0) allowed_layers.push_back(idx);
        }
    }
    if (allowed_layers.empty()) {
        res.refused_hard_limit = true;
        res.refusal_reasons.push_back("no valid copper layers in allowed_layers for pair '" + intent.name + "'");
    } else {
        // If per-layer constraints or DRU rules exist, ensure at least one allowed layer has no hard conflict,
        // and tighten floors across allowed layers when all layers share them.
        bool any_layer_ok = false;
        std::vector<std::string> layer_conflicts;
        for (int li : allowed_layers) {
            ResolvedPairRules lr =
                resolve_diff_pair_rules(*board.pcb, intent, eff_rules, board.copper_layers[static_cast<std::size_t>(li)]);
            if (lr.ok && lr.hard_limit_conflicts.empty()) {
                any_layer_ok = true;
            } else {
                for (const auto& c : lr.hard_limit_conflicts) layer_conflicts.push_back(c);
            }
        }
        if (!any_layer_ok) {
            res.refused_hard_limit = true;
            for (const auto& c : layer_conflicts) {
                if (std::find(res.refusal_reasons.begin(), res.refusal_reasons.end(), c) == res.refusal_reasons.end()) {
                    res.refusal_reasons.push_back(c);
                }
            }
        }
    }

    if (res.refused_hard_limit) return false;

    out_rules.width_um = res.resolved_rules.effective_width_um;
    out_rules.half_w_um = 0.5 * out_rules.width_um;
    out_rules.clearance_um = res.resolved_rules.effective_clearance_um;
    out_rules.gap_um = res.resolved_rules.effective_gap_um;
    if (out_rules.gap_um <= kEpsUm) {
        out_rules.gap_um = std::max(out_rules.clearance_um, out_rules.width_um);
    }
    if (out_rules.gap_um + kEpsUm < out_rules.clearance_um) {
        res.refused_hard_limit = true;
        res.refusal_reasons.push_back("impossible differential pair gap: effective gap " +
                                      format_um_clean(out_rules.gap_um) + " um is below clearance floor " +
                                      format_um_clean(out_rules.clearance_um) + " um");
        return false;
    }

    // Validate and resolve trunk width, breakout width, and narrow-leg limits (plan item 368).
    const double width_floor_um =
        std::max(res.resolved_rules.leg_p.width.floor_um, res.resolved_rules.leg_n.width.floor_um);
    out_rules.min_legal_width_um = (width_floor_um > kEpsUm) ? width_floor_um : out_rules.width_um;
    out_rules.trunk_limits_active = intent.trunk_limits.active();
    out_rules.breakout_width_um = out_rules.width_um;
    out_rules.half_breakout_w_um = out_rules.half_w_um;

    if (out_rules.trunk_limits_active) {
        if (intent.trunk_limits.trunk_width_um && *intent.trunk_limits.trunk_width_um + kEpsUm < width_floor_um) {
            res.refused_hard_limit = true;
            res.refusal_reasons.push_back("trunk_width_um (" + format_um_clean(*intent.trunk_limits.trunk_width_um) +
                                          " um) is below minimum track width floor (" +
                                          format_um_clean(width_floor_um) + " um)");
            return false;
        }
        if (intent.trunk_limits.trunk_gap_um && *intent.trunk_limits.trunk_gap_um + kEpsUm < out_rules.clearance_um) {
            res.refused_hard_limit = true;
            res.refusal_reasons.push_back("trunk_gap_um (" + format_um_clean(*intent.trunk_limits.trunk_gap_um) +
                                          " um) is below clearance floor (" + format_um_clean(out_rules.clearance_um) +
                                          " um)");
            return false;
        }
        out_rules.any_narrow_allowance = intent.trunk_limits.breakout_width_um.has_value() ||
                                         intent.trunk_limits.max_breakout_um.has_value() ||
                                         intent.trunk_limits.max_leg_length_um.has_value() ||
                                         intent.trunk_limits.narrow_leg_layers_specified ||
                                         intent.trunk_limits.max_narrow_share.has_value();
        if (intent.trunk_limits.breakout_width_um) {
            const double bw = *intent.trunk_limits.breakout_width_um;
            if (bw > out_rules.width_um + kEpsUm) {
                res.refused_hard_limit = true;
                res.refusal_reasons.push_back("breakout_width_um (" + format_um_clean(bw) +
                                              " um) exceeds trunk width (" + format_um_clean(out_rules.width_um) +
                                              " um)");
                return false;
            }
            if (bw + kEpsUm < out_rules.min_legal_width_um) {
                res.refused_hard_limit = true;
                res.refusal_reasons.push_back("breakout_width_um (" + format_um_clean(bw) +
                                              " um) is below minimum track width floor (" +
                                              format_um_clean(out_rules.min_legal_width_um) + " um)");
                return false;
            }
            out_rules.breakout_width_um = bw;
        } else if (out_rules.any_narrow_allowance && out_rules.min_legal_width_um < out_rules.width_um - 0.5) {
            out_rules.breakout_width_um = out_rules.min_legal_width_um;
        }
        out_rules.half_breakout_w_um = 0.5 * out_rules.breakout_width_um;
        out_rules.max_breakout_um = intent.trunk_limits.max_breakout_um;
        out_rules.max_leg_length_um = intent.trunk_limits.max_leg_length_um;
        out_rules.max_narrow_share = intent.trunk_limits.max_narrow_share;
        out_rules.narrow_leg_layers_specified = intent.trunk_limits.narrow_leg_layers_specified;
        if (intent.trunk_limits.narrow_leg_layers_specified) {
            for (const auto& lname : intent.trunk_limits.narrow_leg_layers) {
                const int li = board.layer_index(lname);
                if (li < 0) {
                    res.refused_hard_limit = true;
                    res.refusal_reasons.push_back("unknown copper layer '" + lname +
                                                  "' in narrow_leg_layers for pair '" + intent.name + "'");
                    return false;
                }
                if (!layer_list_contains(out_rules.narrow_leg_layer_indices, li)) {
                    out_rules.narrow_leg_layer_indices.push_back(li);
                }
            }
        } else {
            out_rules.narrow_leg_layer_indices = allowed_layers;
        }
    }

    out_rules.static_margin_um = std::max(0.0, options.static_margin_um);
    out_rules.routed_margin_um = std::max(0.0, options.routed_margin_um);
    // Ensure the physical routed edge gap respects clearance + routed_margin (with a 1 um
    // cushion for diagonal coordinate rounding so KiCad 10 DRC is strictly clean).
    const double routed_gap_um =
        std::max(out_rules.gap_um, out_rules.clearance_um + out_rules.routed_margin_um + 1.0);
    out_rules.pitch_um = out_rules.width_um + routed_gap_um;
    out_rules.half_pitch_um = 0.5 * out_rules.pitch_um;
    out_rules.edge_clearance_um = eff_rules.board_rules.min_copper_edge_clearance_um.value_or(0.0);
    out_rules.hole_clearance_um = eff_rules.board_rules.min_hole_clearance_um.value_or(0.0);
    out_rules.hole_to_hole_um = eff_rules.board_rules.min_hole_to_hole_um.value_or(0.0);
    out_rules.hole_to_hole_other_um = std::max(out_rules.hole_to_hole_um, options.hole_to_hole_other_net_um);
    out_rules.via_annular_um = eff_rules.board_rules.min_via_annular_width_um.value_or(0.0);
    out_rules.allow_blind_buried = eff_rules.board_rules.allow_blind_buried_vias.value_or(false);
    out_rules.allow_microvias = eff_rules.board_rules.allow_microvias.value_or(false);
    out_rules.allowed_layer_indices = std::move(allowed_layers);

    // Physical board interior fit check for impossible huge gaps.
    if (board.has_outline) {
        const double inner_w = (board.board_bbox.x1 - board.board_bbox.x0) -
                               2.0 * (out_rules.edge_clearance_um + out_rules.static_margin_um);
        const double inner_h = (board.board_bbox.y1 - board.board_bbox.y0) -
                               2.0 * (out_rules.edge_clearance_um + out_rules.static_margin_um);
        const double pair_span = 2.0 * out_rules.width_um + out_rules.gap_um;
        if (pair_span > std::min(inner_w, inner_h) + kEpsUm) {
            res.refused_hard_limit = true;
            res.refusal_reasons.push_back(
                "impossible differential pair gap: coupled pair span (" + format_um_clean(pair_span) +
                " um = 2*" + format_um_clean(out_rules.width_um) + " + " + format_um_clean(out_rules.gap_um) +
                " um) exceeds routable board interior (" + format_um_clean(std::max(0.0, inner_w)) + " x " +
                format_um_clean(std::max(0.0, inner_h)) + " um)");
            return false;
        }
    }

    // Resolve via geometry against board and net-class floors.
    double class_via_dia = 0.0;
    double class_via_drill = 0.0;
    double class_via_gap = 0.0;
    for (const auto& net_name : {intent.net_p, intent.net_n}) {
        for (const auto& cls_name : eff_rules.net_classes_for_net(net_name)) {
            if (const auto* nc = eff_rules.find_net_class(cls_name)) {
                if (nc->via_diameter_um) class_via_dia = std::max(class_via_dia, *nc->via_diameter_um);
                if (nc->via_drill_um) class_via_drill = std::max(class_via_drill, *nc->via_drill_um);
                if (nc->diff_pair_via_gap_um) class_via_gap = std::max(class_via_gap, *nc->diff_pair_via_gap_um);
            }
        }
    }
    const double board_min_via_dia = eff_rules.board_rules.min_via_diameter_um.value_or(0.0);
    const double board_min_via_drill = eff_rules.board_rules.min_via_drill_um.value_or(0.0);

    double drill = options.via_drill_um.value_or(class_via_drill > 0.0 ? class_via_drill : board_min_via_drill);
    if (drill <= kEpsUm) drill = kKiCadDefaultMinViaDrillUm;
    if (drill + kEpsUm < board_min_via_drill) {
        if (options.via_drill_um) {
            res.refused_hard_limit = true;
            res.refusal_reasons.push_back("requested via_drill_um (" + format_um_clean(*options.via_drill_um) +
                                          " um) is below board min_via_drill (" +
                                          format_um_clean(board_min_via_drill) + " um)");
            return false;
        }
        drill = board_min_via_drill;
    }

    double dia = options.via_diameter_um.value_or(class_via_dia > 0.0 ? class_via_dia : board_min_via_dia);
    if (dia <= kEpsUm) dia = std::max(kKiCadDefaultMinViaDiaUm, drill + 2.0 * out_rules.via_annular_um);
    const double min_legal_dia = std::max(board_min_via_dia, drill + 2.0 * out_rules.via_annular_um);
    if (dia + kEpsUm < min_legal_dia) {
        if (options.via_diameter_um) {
            res.refused_hard_limit = true;
            res.refusal_reasons.push_back("requested via_diameter_um (" + format_um_clean(*options.via_diameter_um) +
                                          " um) violates board via/annular floor (" +
                                          format_um_clean(min_legal_dia) + " um)");
            return false;
        }
        dia = min_legal_dia;
    }

    out_rules.via_drill_um = drill;
    out_rules.via_drill_r_um = 0.5 * drill;
    out_rules.via_dia_um = dia;
    out_rules.via_r_um = 0.5 * dia;

    out_rules.via_gap_um = intent.preferred_via_gap_um.value_or(
        class_via_gap > 0.0 ? class_via_gap : out_rules.gap_um);
    out_rules.via_pitch_um = paired_via_pitch(out_rules, dia, drill);
    out_rules.half_via_pitch_um = 0.5 * out_rules.via_pitch_um;

    res.effective_via_diameter_um = out_rules.via_dia_um;
    res.effective_via_drill_um = out_rules.via_drill_um;
    res.effective_via_pitch_um = out_rules.via_pitch_um;
    return true;
}

// ---------------------------------------------------------------------------
// Geometry & segment cleanup helpers
// ---------------------------------------------------------------------------

void append_clean_segment(std::vector<KiCadSegment>& segs, Vec2 a, Vec2 b, double width_um,
                          const std::string& layer, const std::string& net_name) {
    if (norm(b - a) < 0.5) return;
    if (!segs.empty() && segs.back().layer == layer && std::abs(segs.back().width_um - width_um) < 1e-3 &&
        norm(segs.back().end_um - a) < 0.5) {
        const Vec2 v1 = segs.back().end_um - segs.back().start_um;
        const Vec2 v2 = b - a;
        const double l1 = norm(v1);
        const double l2 = norm(v2);
        if (l1 > 1e-3 && l2 > 1e-3) {
            const double c = std::abs(cross(v1, v2)) / (l1 * l2);
            const double d = dot(v1, v2) / (l1 * l2);
            if (c < 1e-4 && d > 0.9999) {
                segs.back().end_um = b;
                return;
            }
        }
    }
    KiCadSegment s;
    s.start_um = a;
    s.end_um = b;
    s.width_um = width_um;
    s.layer = layer;
    s.net_name = net_name;
    segs.push_back(std::move(s));
}

bool verify_pair_copper_exact(const NativeBoardContext& board, const DiffPairIntent& intent,
                              const PairRoutingRules& r, const std::vector<KiCadSegment>& segs_p,
                              const std::vector<KiCadSegment>& segs_n,
                              const std::vector<KiCadVia>& vias_p, const std::vector<KiCadVia>& vias_n,
                              std::string* reason_out = nullptr) {
    if (segs_p.empty() || segs_n.empty()) {
        if (reason_out) *reason_out = "one or both legs have zero routed segments";
        return false;
    }

    // Build dynamic lists for N so we can check P against N (and static + already committed pairs).
    auto check_seg_width = [&](const KiCadSegment& s, int li, const char* leg_label) -> bool {
        if (!r.trunk_limits_active) {
            if (s.width_um + kEpsUm < r.width_um) {
                if (reason_out) *reason_out = std::string(leg_label) + " segment width below floor";
                return false;
            }
            return true;
        }
        const double min_w = std::max(r.min_legal_width_um, r.breakout_width_um);
        if (s.width_um + kEpsUm < min_w) {
            if (reason_out) *reason_out = std::string(leg_label) + " segment width below breakout floor";
            return false;
        }
        if (s.width_um < r.width_um - 0.5 && !r.narrow_permitted_on_layer(li)) {
            if (reason_out) {
                *reason_out = std::string(leg_label) + " narrow leg not permitted on layer " + s.layer;
            }
            return false;
        }
        return true;
    };

    std::vector<DynamicSeg> dyn_n_segs;
    dyn_n_segs.reserve(segs_n.size());
    for (const auto& s : segs_n) {
        int li = board.layer_index(s.layer);
        if (li < 0) {
            if (reason_out) *reason_out = "unknown layer '" + s.layer + "' on leg N";
            return false;
        }
        if (!check_seg_width(s, li, "leg N")) return false;
        dyn_n_segs.push_back({s.start_um, s.end_um, s.width_um * 0.5,
                              Shape::capsule(s.start_um, s.end_um, s.width_um * 0.5).bbox(), li, intent.net_n, -1});
    }
    std::vector<DynamicVia> dyn_n_vias;
    dyn_n_vias.reserve(vias_n.size());
    for (const auto& v : vias_n) {
        std::vector<int> span;
        for (const auto& l : v.span_layers) {
            int li = board.layer_index(l);
            if (li >= 0) span.push_back(li);
        }
        dyn_n_vias.push_back({v.position_um, v.size_um * 0.5, v.drill_um * 0.5, std::move(span), intent.net_n, -1});
    }

    // Check every P segment against board + committed pairs + N.
    for (const auto& s : segs_p) {
        int li = board.layer_index(s.layer);
        if (li < 0) {
            if (reason_out) *reason_out = "unknown layer '" + s.layer + "' on leg P";
            return false;
        }
        if (!check_seg_width(s, li, "leg P")) return false;
        if (!board.segment_clear(li, s.start_um, s.end_um, s.width_um * 0.5, intent.net_p, r, &dyn_n_segs,
                                 &dyn_n_vias)) {
            if (reason_out) *reason_out = "leg P segment clearance violation on " + s.layer;
            return false;
        }
    }

        // Check every P via against board + committed pairs + N + other P vias.
    for (std::size_t i = 0; i < vias_p.size(); ++i) {
        const auto& v = vias_p[i];
        std::vector<int> span;
        for (const auto& l : v.span_layers) {
            int li = board.layer_index(l);
            if (li >= 0) span.push_back(li);
        }
        int v_ent = -1, v_ext = -1;
        for (const auto& s : segs_p) {
            if (norm(s.start_um - v.position_um) < 2.0 || norm(s.end_um - v.position_um) < 2.0) {
                int sl = board.layer_index(s.layer);
                if (v_ent < 0) v_ent = sl;
                else if (sl != v_ent) v_ext = sl;
            }
        }
        if (!board.via_clear(v.position_um, span, v.size_um * 0.5, v.drill_um * 0.5, intent.net_p, r, &dyn_n_segs,
                             &dyn_n_vias, v_ent, v_ext)) {
            if (reason_out) *reason_out = "leg P via clearance violation";
            return false;
        }
        for (std::size_t j = i + 1; j < vias_p.size(); ++j) {
            const double req = 0.5 * (v.drill_um + vias_p[j].drill_um) + r.hole_to_hole_um + r.routed_margin_um;
            if (norm(v.position_um - vias_p[j].position_um) + kEpsUm < req) {
                if (reason_out) *reason_out = "same-net leg P via hole-to-hole violation";
                return false;
            }
        }
    }

    // Check every N segment and via against board + committed pairs (mutual P/N already checked above).
    for (const auto& s : segs_n) {
        int li = board.layer_index(s.layer);
        if (!board.segment_clear(li, s.start_um, s.end_um, s.width_um * 0.5, intent.net_n, r)) {
            if (reason_out) *reason_out = "leg N segment clearance violation on " + s.layer;
            return false;
        }
    }
    for (std::size_t i = 0; i < vias_n.size(); ++i) {
        const auto& v = vias_n[i];
        std::vector<int> span;
        for (const auto& l : v.span_layers) {
            int li = board.layer_index(l);
            if (li >= 0) span.push_back(li);
        }
        int v_ent = -1, v_ext = -1;
        for (const auto& s : segs_n) {
            if (norm(s.start_um - v.position_um) < 2.0 || norm(s.end_um - v.position_um) < 2.0) {
                int sl = board.layer_index(s.layer);
                if (v_ent < 0) v_ent = sl;
                else if (sl != v_ent) v_ext = sl;
            }
        }
        if (!board.via_clear(v.position_um, span, v.size_um * 0.5, v.drill_um * 0.5, intent.net_n, r, nullptr,
                             nullptr, v_ent, v_ext)) {
            if (reason_out) *reason_out = "leg N via clearance violation";
            return false;
        }
        for (std::size_t j = i + 1; j < vias_n.size(); ++j) {
            const double req = 0.5 * (v.drill_um + vias_n[j].drill_um) + r.hole_to_hole_um + r.routed_margin_um;
            if (norm(v.position_um - vias_n[j].position_um) + kEpsUm < req) {
                if (reason_out) *reason_out = "same-net leg N via hole-to-hole violation";
                return false;
            }
        }
    }
    return true;
}

// ---------------------------------------------------------------------------
// Pin escape / gather & fan-out generator (exact octilinear, zero-crossing)
// ---------------------------------------------------------------------------

struct LegPolyline {
    std::vector<Vec2> pts;
    double length_um = 0.0;
};

double polyline_length(const std::vector<Vec2>& pts) {
    double sum = 0.0;
    for (std::size_t i = 0; i + 1 < pts.size(); ++i) sum += norm(pts[i + 1] - pts[i]);
    return sum;
}

std::vector<Vec2> simplify_polyline(const std::vector<Vec2>& raw) {
    std::vector<Vec2> out;
    for (const Vec2& p : raw) {
        if (!out.empty() && norm(out.back() - p) < 0.5) continue;
        while (out.size() >= 2) {
            const Vec2 a = out[out.size() - 2];
            const Vec2 b = out[out.size() - 1];
            const Vec2 v1 = b - a;
            const Vec2 v2 = p - b;
            const double l1 = norm(v1);
            const double l2 = norm(v2);
            if (l1 > 1e-3 && l2 > 1e-3 && std::abs(cross(v1, v2)) / (l1 * l2) < 1e-4 &&
                dot(v1, v2) / (l1 * l2) > 0.9999) {
                out.pop_back();
            } else {
                break;
            }
        }
        out.push_back(p);
    }
    return out;
}

// Build candidate octilinear paths from `a` to `b` aligned with heading `u` (normal `n`).
// `stub_at_start`: true for pad-exit (stub first, then 45 deg, then straight);
//                  false for pad-entry (straight, then 45 deg, then straight into pad).
std::vector<LegPolyline> build_octilinear_connectors(Vec2 a, Vec2 b, Vec2 u, Vec2 n, bool stub_at_start,
                                                     double preferred_stub_um) {
    std::vector<LegPolyline> cands;
    const Vec2 delta = b - a;
    const double da = dot(delta, u);
    const double dn = dot(delta, n);
    const double abs_dn = std::abs(dn);
    const double sgn_dn = (dn >= 0.0) ? 1.0 : -1.0;

    auto push_pts = [&](std::vector<Vec2> raw) {
        auto simp = simplify_polyline(raw);
        if (simp.size() >= 2) cands.push_back({std::move(simp), 0.0});
    };

    if (abs_dn < 1.0 && da >= 0.0) {
        push_pts({a, b});
    } else if (da >= abs_dn - 1.0) {
        const double slack = std::max(0.0, da - abs_dn);
        if (stub_at_start) {
            // Option 1: exit straight out of pad by preferred_stub, then 45 deg, then straight to anchor.
            if (preferred_stub_um > 1.0 && slack >= preferred_stub_um - 1.0) {
                const double s0 = std::min(slack, preferred_stub_um);
                const Vec2 p1 = a + u * s0;
                const Vec2 p2 = p1 + u * abs_dn + n * (sgn_dn * abs_dn);
                push_pts({a, p1, p2, b});
            }
            // Option 2: straight slack first, then 45 deg into anchor.
            {
                const Vec2 p1 = a + u * slack;
                push_pts({a, p1, b});
            }
            // Option 3: immediate 45 deg, then straight.
            {
                const Vec2 p1 = a + u * abs_dn + n * (sgn_dn * abs_dn);
                push_pts({a, p1, b});
            }
        } else {
            // Pad entry (landing): 45 deg first (leaving coupled anchor cleanly), then straight into pad.
            {
                const Vec2 p1 = a + u * abs_dn + n * (sgn_dn * abs_dn);
                push_pts({a, p1, b});
            }
            if (preferred_stub_um > 1.0 && slack >= preferred_stub_um - 1.0) {
                const double s_end = std::min(slack, preferred_stub_um);
                const double s_pre = slack - s_end;
                const Vec2 p1 = a + u * s_pre;
                const Vec2 p2 = p1 + u * abs_dn + n * (sgn_dn * abs_dn);
                push_pts({a, p1, p2, b});
            }
            {
                const Vec2 p1 = a + u * slack;
                push_pts({a, p1, b});
            }
        }
    } else if (da > 0.0) {
        // Short longitudinal space: split orthogonal + 45 deg.
        const Vec2 p1 = a + u * da + n * (sgn_dn * da);
        push_pts({a, p1, b});
        const Vec2 p2 = a + n * (sgn_dn * (abs_dn - da));
        push_pts({a, p2, b});
        push_pts({a, a + u * da, b});
        push_pts({a, a + n * dn, b});
    }

    for (auto& c : cands) c.length_um = polyline_length(c.pts);
    return cands;
}

bool polylines_clear_mutual(const std::vector<Vec2>& pa, const std::vector<Vec2>& pb, double min_center_dist) {
    for (std::size_t i = 0; i + 1 < pa.size(); ++i) {
        for (std::size_t j = 0; j + 1 < pb.size(); ++j) {
            if (dist_segment_segment(pa[i], pa[i + 1], pb[j], pb[j + 1]) + kEpsUm < min_center_dist) {
                return false;
            }
        }
    }
    return true;
}

bool polyline_clear_board(const NativeBoardContext& board, int layer, const std::vector<Vec2>& pts,
                          std::string_view net, const PairRoutingRules& r, double half_w_um) {
    for (std::size_t i = 0; i + 1 < pts.size(); ++i) {
        if (!board.segment_clear(layer, pts[i], pts[i + 1], half_w_um, net, r)) return false;
    }
    return true;
}

struct CoupledTerminal {
    int layer = 0;
    int gx = 0;
    int gy = 0;
    int dir = 0;
    int side_idx = 0;  // 0 => side_sign=-1, 1 => side_sign=+1
    Vec2 center_um;
    std::vector<Vec2> path_p;  // launch: pad_p -> anchor_p; land: anchor_p -> pad_p
    std::vector<Vec2> path_n;  // launch: pad_n -> anchor_n; land: anchor_n -> pad_n
    double width_um = 0.0;
    bool is_narrow = false;
    double cost = 0.0;
};

struct TerminalRejectionStats {
    bool saw_layer_forbidden = false;
    std::string forbidden_layer;
    bool saw_breakout_exceeded = false;
    double min_needed_breakout_um = std::numeric_limits<double>::infinity();
    std::string breakout_layer;
};

bool build_best_terminal_connector(const NativeBoardContext& board, const DiffPairIntent& intent,
                                   const PairRoutingRules& r, int layer, Vec2 center_um, int dir, int side_idx,
                                   bool is_launch, CoupledTerminal& out,
                                   TerminalRejectionStats* stats = nullptr) {
    const double s = (side_idx == 1) ? 1.0 : -1.0;
    const Vec2 u = dir_unit(dir);
    const Vec2 nl = dir_left(dir);
    const Vec2 anc_p = center_um + nl * (s * r.half_pitch_um);
    const Vec2 anc_n = center_um - nl * (s * r.half_pitch_um);

    const Vec2 pad_p = is_launch ? intent.source_p->position_um : intent.load_p->position_um;
    const Vec2 pad_n = is_launch ? intent.source_n->position_um : intent.load_n->position_um;

    // Require non-inverted orientation when pads are separated laterally across the heading.
    const double lateral_dot = dot(pad_p - pad_n, nl * s);
    if (lateral_dot < -10.0) return false;

    // Estimate pad half-extent along exit direction for clean straight stub out of fine-pitch SMD pads.
    double stub_um = 0.0;
    const auto& ep_p = is_launch ? *intent.source_p : *intent.load_p;
    if (const auto* kp = board.pcb->find_pad(ep_p.footprint_ref, ep_p.pad_number)) {
        const double max_dim = std::max(kp->size_um.x, kp->size_um.y);
        if (kp->pad_type == "smd") stub_um = 0.5 * max_dim + r.clearance_um;
    }

    const auto cands_p = is_launch ? build_octilinear_connectors(pad_p, anc_p, u, nl, true, stub_um)
                                   : build_octilinear_connectors(anc_p, pad_p, u, nl, false, stub_um);
    const auto cands_n = is_launch ? build_octilinear_connectors(pad_n, anc_n, u, nl, true, stub_um)
                                   : build_octilinear_connectors(anc_n, pad_n, u, nl, false, stub_um);
    if (cands_p.empty() || cands_n.empty()) return false;

    auto try_with_width = [&](double w_um, bool is_narrow) -> bool {
        const double hw_um = 0.5 * w_um;
        const double min_mutual = w_um + r.clearance_um + r.routed_margin_um;
        const double breakout_lim = r.effective_breakout_limit_um();
        double best_score = std::numeric_limits<double>::infinity();
        bool found = false;

        for (const auto& cp : cands_p) {
            if (!polyline_clear_board(board, layer, cp.pts, intent.net_p, r, hw_um)) continue;
            for (const auto& cn : cands_n) {
                if (!polylines_clear_mutual(cp.pts, cn.pts, min_mutual)) continue;
                if (!polyline_clear_board(board, layer, cn.pts, intent.net_n, r, hw_um)) continue;

                if (is_narrow) {
                    if (!layer_list_contains(r.narrow_leg_layer_indices, layer)) {
                        if (stats && !stats->saw_layer_forbidden) {
                            stats->saw_layer_forbidden = true;
                            stats->forbidden_layer = board.copper_layers[static_cast<std::size_t>(layer)];
                        }
                        continue;
                    }
                    const double max_leg = std::max(cp.length_um, cn.length_um);
                    if (max_leg > breakout_lim + 1e-3) {
                        if (stats && max_leg < stats->min_needed_breakout_um) {
                            stats->saw_breakout_exceeded = true;
                            stats->min_needed_breakout_um = max_leg;
                            stats->breakout_layer = board.copper_layers[static_cast<std::size_t>(layer)];
                        }
                        continue;
                    }
                    if (!r.narrow_permitted_on_layer(layer)) continue;
                }

                // Prefer short, low-skew symmetric fanouts; keep narrow legs short and prefer full trunk width.
                const double skew = std::abs(cp.length_um - cn.length_um);
                double score = 0.5 * (cp.length_um + cn.length_um) + 0.5 * skew;
                if (is_narrow) score += 0.25 * (cp.length_um + cn.length_um);
                if (score + 1e-6 < best_score) {
                    best_score = score;
                    out.layer = layer;
                    out.dir = dir;
                    out.side_idx = side_idx;
                    out.center_um = center_um;
                    out.path_p = cp.pts;
                    out.path_n = cn.pts;
                    out.width_um = w_um;
                    out.is_narrow = is_narrow;
                    out.cost = score;
                    found = true;
                }
            }
        }
        return found;
    };

    // Always try full trunk width first.
    if (try_with_width(r.width_um, false)) return true;

    // Narrow breakout fallback (only when trunk_limits permits a narrower breakout width and trunk width
    // clears at the coupled transition anchor).
    if (r.trunk_limits_active && r.any_narrow_allowance && r.breakout_width_um < r.width_um - 0.5) {
        const Vec2 step_dir = is_launch ? u : (u * -1.0);
        if (board.segment_clear(layer, anc_p, anc_p + step_dir * 1.0, r.half_w_um, intent.net_p, r) &&
            board.segment_clear(layer, anc_n, anc_n + step_dir * 1.0, r.half_w_um, intent.net_n, r)) {
            if (try_with_width(r.breakout_width_um, true)) return true;
        }
    }
    return false;
}

// Name the obstacle that stops most of the eight straight exits of the pads.
std::string pad_exit_blocker(const NativeBoardContext& board, const PairRoutingRules& r, const std::vector<int>& layers,
                             const std::vector<std::pair<const DiffPairEndpoint*, std::string_view>>& pads, double reach_um) {
    std::map<std::string, int> count;
    std::string name;
    for (const auto& [pad, net] : pads)
        for (int layer : layers)
            for (int dir = 0; dir < 8; ++dir)
                if (!board.segment_clear(layer, pad->position_um, pad->position_um + dir_unit(dir) * reach_um, r.half_w_um,
                                         net, r, nullptr, nullptr, &name))
                    ++count[name];
    std::string text;
    for (const auto& [pad, net] : pads) text += (text.empty() ? "" : " and ") + pad->footprint_ref + "-" + pad->pad_number;
    text = "no legal exit from " + text;
    const auto most = std::max_element(count.begin(), count.end(), [](const auto& a, const auto& b) { return a.second < b.second; });
    return most == count.end() ? text : text + ", stopped by " + most->first;
}

// The place nearest to the load where an obstacle stopped the search.
struct SearchStop {
    double distance_um = std::numeric_limits<double>::infinity();
    Vec2 at;
    int layer = 0;
    std::string blocker;

    std::string text(const NativeBoardContext& board, double grid_um, int expansions, bool budget_used) const {
        std::string out = (budget_used ? "used the full budget of " : "exhausted search after ") +
                          std::to_string(expansions) + " expansions on a grid of " + format_um_clean(grid_um) + " um";
        if (blocker.empty()) return out;
        return out + "; nearest to the load, " + blocker + " stopped it at (" + format_um_clean(at.x / 1000) + ", " +
               format_um_clean(at.y / 1000) + ") mm on " + board.copper_layers[static_cast<std::size_t>(layer)];
    }
};

// ---------------------------------------------------------------------------
// Strategy 1: Joint Coupled Ribbon State-Space A*
// ---------------------------------------------------------------------------

struct GridFrame {
    double x0 = 0.0;
    double y0 = 0.0;
    double pitch = 200.0;
    int nx = 0;
    int ny = 0;
    int n_layers = 0;

    Vec2 to_world(int gx, int gy) const { return {x0 + gx * pitch, y0 + gy * pitch}; }
    int to_gx(double x) const { return static_cast<int>(std::llround((x - x0) / pitch)); }
    int to_gy(double y) const { return static_cast<int>(std::llround((y - y0) / pitch)); }
    bool in_bounds(int gx, int gy) const { return gx >= 0 && gx < nx && gy >= 0 && gy < ny; }
};

GridFrame make_grid_frame(const NativeBoardContext& board, const Box& box, double pitch_um) {
    GridFrame gf;
    gf.pitch = pitch_um;
    gf.n_layers = static_cast<int>(board.copper_layers.size());
    gf.x0 = std::floor(box.x0 / pitch_um) * pitch_um;
    gf.y0 = std::floor(box.y0 / pitch_um) * pitch_um;
    const double x1 = std::ceil(box.x1 / pitch_um) * pitch_um;
    const double y1 = std::ceil(box.y1 / pitch_um) * pitch_um;
    gf.nx = std::max(2, static_cast<int>(std::llround((x1 - gf.x0) / pitch_um)) + 1);
    gf.ny = std::max(2, static_cast<int>(std::llround((y1 - gf.y0) / pitch_um)) + 1);
    return gf;
}

// Item 386: a large board gets a coarse grid, and pads with a fine pitch can then have no exit.
// If this search fails, search in a window around the pads of the pair. Each window has the cell
// limit of the full board, so a small window has a fine grid. The number of windows and the
// budget of each search are fixed.
constexpr double kWindowMarginsUm[] = {5000.0, 15000.0, 45000.0};

double grid_pitch_for(const Box& box, double pitch_um, double max_cells) {
    const double span_x = std::max(1.0, box.x1 - box.x0);
    const double span_y = std::max(1.0, box.y1 - box.y0);
    while ((span_x / pitch_um) * (span_y / pitch_um) > max_cells) pitch_um *= 1.25;
    return pitch_um;
}

template <class Search>
bool search_board_then_windows(const NativeBoardContext& board, const DiffPairIntent& intent, double fine_um, double max_cells,
                               RoutedDiffPairResult& out, Search search) {
    const double board_um = grid_pitch_for(board.board_bbox, fine_um, max_cells);
    const std::size_t notes = out.notes.size();
    if (search(make_grid_frame(board, board.board_bbox, board_um))) return true;
    if (board_um <= fine_um) return false;

    Box pads;
    for (const auto* pad : {&*intent.source_p, &*intent.source_n, &*intent.load_p, &*intent.load_n}) pads.add(pad->position_um);
    std::string last;
    for (const double margin : kWindowMarginsUm) {
        Box window;
        window.add(Vec2{std::max(pads.x0 - margin, board.board_bbox.x0), std::max(pads.y0 - margin, board.board_bbox.y0)});
        window.add(Vec2{std::min(pads.x1 + margin, board.board_bbox.x1), std::min(pads.y1 + margin, board.board_bbox.y1)});
        const double window_um = grid_pitch_for(window, fine_um, max_cells);
        if (window_um >= board_um) break;
        last = "window of " + format_um_clean((window.x1 - window.x0) / 1000) + " x " + format_um_clean((window.y1 - window.y0) / 1000) +
               " mm around the pads, grid of " + format_um_clean(window_um) + " um";
        if (search(make_grid_frame(board, window, window_um))) {
            out.notes.resize(notes);
            out.notes.push_back("found in a " + last);
            return true;
        }
    }
    if (!last.empty() && out.notes.size() > notes) out.notes.back() += "; the last search used a " + last;
    return false;
}

Vec2 miter_offset(int d0, int d1, double signed_half_pitch) {
    const Vec2 n0 = dir_left(d0);
    if (d0 == d1) return n0 * signed_half_pitch;
    const Vec2 n1 = dir_left(d1);
    const double denom = 1.0 + dot(n0, n1);
    if (denom < 1e-6) return n0 * signed_half_pitch;
    return (n0 + n1) * (signed_half_pitch / denom);
}

// Both vias sit on the same side of the centre line. The first leg crosses
// on the new layer. The second leg crosses on the original layer.
struct StaggeredCrossing {
    std::array<Vec2, 6> early;
    std::array<Vec2, 6> late;
    int steps;
    double length;
    double uncoupled;
};

StaggeredCrossing staggered_crossing(Vec2 start, Vec2 u, Vec2 side, double step, const PairRoutingRules& r,
                                      const ViaTransitionSpec& vt) {
    const double h = r.half_pitch_um;
    const double clearance = r.half_w_um + r.routed_margin_um +
        std::max(0.5 * vt.size_um + r.clearance_um, 0.5 * vt.drill_um + r.hole_clearance_um);
    const double offset = std::max(h, clearance - h + 1.0);
    const double flare = offset - h;
    const double diagonal = offset + h;
    const double spacing = std::max(paired_via_pitch(r, vt.size_um, vt.drill_um), diagonal + 2 * clearance);
    const int steps = static_cast<int>(std::ceil((spacing + 2 * flare) / step));
    const double run = steps * step;
    const double lead = (run - spacing) * 0.5 - flare;
    const Vec2 end = start + u * run;
    const Vec2 first = start + u * (lead + flare) + side * offset;
    const Vec2 last = first + u * spacing;
    const Vec2 a = start + u * ((run - diagonal) * 0.5);
    const Vec2 b = a + u * diagonal;
    // Each leg has one flare and one diagonal. Only the equal straight
    // sections before and after the flares run at the coupled pitch.
    const double length = run + (kSqrt2 - 1) * (diagonal + flare);
    return {{{start + side * h, start + side * h + u * lead, first, a + side * offset, b - side * h, end - side * h}},
            {{start - side * h, a - side * h, b + side * offset, last, end + side * h - u * lead, end + side * h}},
            steps, length, length - 2 * lead};
}

// Require one continuous fill on each side of the layer change. A short
// slot between sample points must also stop a transition.
bool crossover_return(const NativeBoardContext& board, const DiffPairIntent& intent, int from, int to,
                      const StaggeredCrossing& x, double reach) {
    const auto before = board.reference_layers_for(from, intent);
    const auto after = board.reference_layers_for(to, intent);
    auto supports = [&](const ZoneObstacle& z) {
        if (z.net_name.empty() || z.net_name == intent.net_p || z.net_name == intent.net_n) return false;
        if (!intent.reference_nets.empty() &&
            std::find(intent.reference_nets.begin(), intent.reference_nets.end(), z.net_name) == intent.reference_nets.end())
            return false;
        const auto& poly = z.shape.pts;
        for (const auto* leg : {&x.early, &x.late}) {
            if (!point_in_polygon(leg->front(), poly)) return false;
            for (std::size_t i = 1; i < leg->size(); ++i)
                for (std::size_t j = 0; j < poly.size(); ++j)
                    if (segments_intersect((*leg)[i - 1], (*leg)[i], poly[j], poly[(j + 1) % poly.size()])) return false;
        }
        return true;
    };
    for (const auto& a : board.filled_zones) {
        if (!layer_list_contains(before, a.layer) || !supports(a)) continue;
        if (layer_list_contains(after, a.layer)) return true;
        for (const auto& b : board.filled_zones) {
            if (!layer_list_contains(after, b.layer) || a.net_name != b.net_name || !supports(b)) continue;
            auto stitch = [&](Vec2 pos, const std::string& net, const std::vector<int>& span) {
                return net == a.net_name && layer_list_contains(span, a.layer) && layer_list_contains(span, b.layer) &&
                       norm(pos - x.early[2]) <= reach && norm(pos - x.late[3]) <= reach &&
                       point_in_shape(pos, a.shape) && point_in_shape(pos, b.shape);
            };
            for (const auto& v : board.static_vias)
                if (stitch(v.pos, v.net_name, v.span_layers)) return true;
            for (const auto& p : board.pads)
                if (p.drill_um > kEpsUm && stitch(p.pos, p.net_name, p.layers)) return true;
        }
    }
    return false;
}

bool search_pair_joint(const NativeBoardContext& board, const DiffPairIntent& intent, const PairRoutingRules& r,
                       const DiffPairRouteOptions& options, const GridFrame& gf, RoutedDiffPairResult& out) {
    const double grid_pitch = gf.pitch;
    const int n_layers = gf.n_layers;
    const std::size_t state_count =
        static_cast<std::size_t>(n_layers) * static_cast<std::size_t>(gf.nx) * static_cast<std::size_t>(gf.ny) * 16U;

    auto pack = [&](int l, int gx, int gy, int dir, int side_idx) -> std::uint32_t {
        const std::size_t cell =
            (static_cast<std::size_t>(l) * static_cast<std::size_t>(gf.ny) + static_cast<std::size_t>(gy)) *
                static_cast<std::size_t>(gf.nx) +
            static_cast<std::size_t>(gx);
        return static_cast<std::uint32_t>(cell * 16U + static_cast<std::size_t>(dir * 2 + side_idx));
    };
    auto unpack = [&](std::uint32_t st, int& l, int& gx, int& gy, int& dir, int& side_idx) {
        const int ds = static_cast<int>(st % 16U);
        side_idx = ds & 1;
        dir = ds >> 1;
        std::uint32_t cell = st / 16U;
        gx = static_cast<int>(cell % static_cast<std::uint32_t>(gf.nx));
        cell /= static_cast<std::uint32_t>(gf.nx);
        gy = static_cast<int>(cell % static_cast<std::uint32_t>(gf.ny));
        l = static_cast<int>(cell / static_cast<std::uint32_t>(gf.ny));
    };

    // Determine shared source & load layers inside allowed_layer_indices.
    std::vector<int> src_layers;
    std::vector<int> dst_layers;
    for (int li : r.allowed_layer_indices) {
        const std::string& lname = board.copper_layers[static_cast<std::size_t>(li)];
        const bool sp = std::find(intent.source_p->layers.begin(), intent.source_p->layers.end(), lname) !=
                        intent.source_p->layers.end();
        const bool sn = std::find(intent.source_n->layers.begin(), intent.source_n->layers.end(), lname) !=
                        intent.source_n->layers.end();
        if (sp && sn) src_layers.push_back(li);
        const bool lp = std::find(intent.load_p->layers.begin(), intent.load_p->layers.end(), lname) !=
                        intent.load_p->layers.end();
        const bool ln = std::find(intent.load_n->layers.begin(), intent.load_n->layers.end(), lname) !=
                        intent.load_n->layers.end();
        if (lp && ln) dst_layers.push_back(li);
    }
    if (src_layers.empty() || dst_layers.empty()) {
        out.notes.push_back("joint search: source or load pads share no allowed copper layer");
        return false;
    }

    // Generate deterministic launch and landing terminals around source & load pad midpoints.
    auto collect_terminals = [&](const std::vector<int>& layers, Vec2 pad_p, Vec2 pad_n, bool is_launch,
                                 TerminalRejectionStats& stats) {
        std::vector<CoupledTerminal> list;
        const Vec2 mid = (pad_p + pad_n) * 0.5;
        const double pad_sep = norm(pad_p - pad_n);
        const double fan_need = r.trunk_limits_active ? std::abs(0.5 * pad_sep - r.half_pitch_um)
                                                      : std::max(0.0, 0.5 * pad_sep - r.half_pitch_um);
        // Probe distances along heading direction from pad midpoint.
        const double min_d = std::max(grid_pitch, fan_need + 200.0);
        double max_d = std::max(min_d + 4.0 * grid_pitch, fan_need + 1800.0);
        int max_r_cells = 12;
        if (r.trunk_limits_active && r.any_narrow_allowance) {
            const double b_lim = r.effective_breakout_limit_um();
            if (std::isfinite(b_lim)) {
                max_d = std::max(max_d, std::min(b_lim + 2.0 * grid_pitch, 6000.0));
            }
            max_r_cells = 24;
        }
        const int r_cells = std::clamp(static_cast<int>(std::ceil(max_d / grid_pitch)), 2, max_r_cells);

        const int cgx = gf.to_gx(mid.x);
        const int cgy = gf.to_gy(mid.y);
        std::set<std::uint32_t> seen;

        for (int li : layers) {
            for (int dir = 0; dir < 8; ++dir) {
                const Vec2 u = dir_unit(dir);
                const Vec2 nl = dir_left(dir);
                for (int side_idx = 0; side_idx < 2; ++side_idx) {
                    const double s = (side_idx == 1) ? 1.0 : -1.0;
                    if (dot(pad_p - pad_n, nl * s) < -10.0) continue;

                    // Pick the closest valid grid anchors along this heading.
                    const int max_per_dir = r.trunk_limits_active ? 5 : 3;
                    int added_for_dir = 0;
                    for (int dist_step = 1; dist_step <= r_cells && added_for_dir < max_per_dir; ++dist_step) {
                        const double probe_dist = dist_step * grid_pitch;
                        const Vec2 target_c = is_launch ? (mid + u * probe_dist) : (mid - u * probe_dist);
                        const int gx0 = gf.to_gx(target_c.x);
                        const int gy0 = gf.to_gy(target_c.y);
                        for (int oy = -1; oy <= 1 && added_for_dir < max_per_dir; ++oy) {
                            for (int ox = -1; ox <= 1 && added_for_dir < max_per_dir; ++ox) {
                                const int gx = gx0 + ox;
                                const int gy = gy0 + oy;
                                if (!gf.in_bounds(gx, gy)) continue;
                                if (std::abs(gx - cgx) > r_cells + 1 || std::abs(gy - cgy) > r_cells + 1) continue;
                                const std::uint32_t st = pack(li, gx, gy, dir, side_idx);
                                if (seen.count(st)) continue;
                                const Vec2 cpos = gf.to_world(gx, gy);
                                CoupledTerminal term;
                                term.gx = gx;
                                term.gy = gy;
                                if (build_best_terminal_connector(board, intent, r, li, cpos, dir, side_idx, is_launch,
                                                                  term, &stats)) {
                                    seen.insert(st);
                                    list.push_back(std::move(term));
                                    ++added_for_dir;
                                }
                            }
                        }
                    }
                }
            }
        }
        return list;
    };

    TerminalRejectionStats launch_stats;
    TerminalRejectionStats land_stats;
    const auto launches =
        collect_terminals(src_layers, intent.source_p->position_um, intent.source_n->position_um, true, launch_stats);
    const auto landings =
        collect_terminals(dst_layers, intent.load_p->position_um, intent.load_n->position_um, false, land_stats);
    if (launches.empty() || landings.empty()) {
        const bool at_source = launches.empty();
        const auto& p = at_source ? *intent.source_p : *intent.load_p;
        const auto& n = at_source ? *intent.source_n : *intent.load_n;
        const auto& stats = at_source ? launch_stats : land_stats;
        if (r.trunk_limits_active && stats.saw_breakout_exceeded) {
            const std::string msg = "breakout length limit " +
                                    format_um_clean(r.effective_breakout_limit_um() / 1000.0) + " mm exceeded at " +
                                    p.footprint_ref + "-" + p.pad_number + " and " + n.footprint_ref + "-" +
                                    n.pad_number + " on " + stats.breakout_layer + " (shortest narrow breakout needed " +
                                    format_um_clean(stats.min_needed_breakout_um / 1000.0) + " mm)";
            out.refusal_reasons.push_back(msg);
            out.notes.push_back("joint search: " + msg);
        } else if (r.trunk_limits_active && stats.saw_layer_forbidden) {
            const std::string msg = "narrow leg not permitted on layer " + stats.forbidden_layer + "; trunk width " +
                                    format_um_clean(r.width_um) + " um has no legal exit from " + p.footprint_ref +
                                    "-" + p.pad_number + " and " + n.footprint_ref + "-" + n.pad_number;
            out.refusal_reasons.push_back(msg);
            out.notes.push_back("joint search: " + msg);
        } else {
            out.notes.push_back("joint search: " + pad_exit_blocker(board, r, at_source ? src_layers : dst_layers,
                                                                    {{&p, intent.net_p}, {&n, intent.net_n}},
                                                                    grid_pitch + r.pitch_um));
        }
        return false;
    }

    // Index landing states for O(log N) lookup and compute landing bounding box for admissible heuristic.
    std::map<std::uint32_t, std::size_t> landing_by_state;
    std::vector<Vec2> landing_centers;
    landing_centers.reserve(landings.size());
    for (std::size_t i = 0; i < landings.size(); ++i) {
        const auto& ld = landings[i];
        const std::uint32_t st = pack(ld.layer, ld.gx, ld.gy, ld.dir, ld.side_idx);
        landing_by_state[st] = i;
        landing_centers.push_back(ld.center_um);
    }

    auto heuristic = [&](Vec2 pos, int layer) -> double {
        double best = std::numeric_limits<double>::infinity();
        for (std::size_t i = 0; i < landings.size(); ++i) {
            double h = octile_distance(pos, landing_centers[i]) + landings[i].cost;
            if (landings[i].layer != layer) h += options.via_cost_factor * r.pitch_um * 0.5;
            if (h < best) best = h;
        }
        return best;
    };

    // State tables for deterministic A*
    std::vector<double> g_cost(state_count, std::numeric_limits<double>::infinity());
    std::vector<std::uint32_t> parent(state_count, UINT32_MAX);
    // 0 launch, 1 coupled, 2 straight via, 3 reverse via, 4 P first, 5 N first
    std::vector<std::uint8_t> move_kind(state_count, 0);
    std::vector<std::uint8_t> via_app_narrow(state_count, 0);
    std::vector<std::uint8_t> via_ext_narrow(state_count, 0);
    std::vector<Vec2> via_center_at(state_count, Vec2{0.0, 0.0});
    std::vector<int> launch_idx_at(state_count, -1);

    struct PQNode {
        double f = 0.0;
        double g = 0.0;
        std::int64_t f_key = 0;
        std::int64_t g_key = 0;
        std::uint32_t st = 0;
        PQNode(double f_, double g_, std::uint32_t st_)
            : f(f_),
              g(g_),
              f_key(static_cast<std::int64_t>(std::llround(f_ * 1e4))),
              g_key(static_cast<std::int64_t>(std::llround(g_ * 1e4))),
              st(st_) {}
        bool operator>(const PQNode& o) const {
            if (f_key != o.f_key) return f_key > o.f_key;
            if (g_key != o.g_key) return g_key > o.g_key;
            return st > o.st;
        }
    };
    std::priority_queue<PQNode, std::vector<PQNode>, std::greater<PQNode>> open;

    for (std::size_t i = 0; i < launches.size(); ++i) {
        const auto& lc = launches[i];
        const std::uint32_t st = pack(lc.layer, lc.gx, lc.gy, lc.dir, lc.side_idx);
        if (lc.cost < g_cost[st]) {
            g_cost[st] = lc.cost;
            parent[st] = UINT32_MAX;
            move_kind[st] = 0;
            launch_idx_at[st] = static_cast<int>(i);
            open.push({lc.cost + heuristic(lc.center_um, lc.layer), lc.cost, st});
        }
    }

    double best_goal_total = std::numeric_limits<double>::infinity();
    std::uint32_t best_goal_st = UINT32_MAX;
    std::size_t best_landing_idx = 0;
    int expansions = 0;

    const double via_base_cost = options.via_cost_factor * r.pitch_um;
    const double bend_cost = options.bend_cost_factor * r.half_pitch_um;
    const double flare_need = std::max(0.0, r.half_via_pitch_um - r.half_pitch_um);

    const Vec2 travel = (intent.load_p->position_um - intent.source_p->position_um) +
                        (intent.load_n->position_um - intent.source_n->position_um);
    while (!open.empty() && expansions < options.max_expansions) {
        const PQNode cur = open.top();
        open.pop();
        if (cur.g > g_cost[cur.st] + 1e-7) continue;
        if (cur.f >= best_goal_total - 1e-7) break;

        ++expansions;

        // Check if current state matches a valid landing terminal.
        auto lit = landing_by_state.find(cur.st);
        if (lit != landing_by_state.end()) {
            const double total = cur.g + landings[lit->second].cost;
            if (total + 1e-7 < best_goal_total) {
                best_goal_total = total;
                best_goal_st = cur.st;
                best_landing_idx = lit->second;
            }
            continue;
        }

        int l = 0, gx = 0, gy = 0, d = 0, side_idx = 0;
        unpack(cur.st, l, gx, gy, d, side_idx);
        const double s = (side_idx == 1) ? 1.0 : -1.0;
        const Vec2 c0 = gf.to_world(gx, gy);

        // 1. Coupled planar steps: straight (0) and +/-45 degree bends.
        // Require a straight step right after a launch or paired-via exit so the inner miter
        // vertex never folds back over the launch/exit anchor.
        const bool must_go_straight = (move_kind[cur.st] != 1);
        constexpr int kTurnOffsets[3] = {0, 1, 7};
        for (int turn : kTurnOffsets) {
            if (must_go_straight && turn != 0) continue;
            const int nd = (d + turn) % 8;
            const int ngx = gx + kDx[nd];
            const int ngy = gy + kDy[nd];
            if (!gf.in_bounds(ngx, ngy)) continue;
            const std::uint32_t nst = pack(l, ngx, ngy, nd, side_idx);

            const double step_len = (kDx[nd] != 0 && kDy[nd] != 0) ? (grid_pitch * kSqrt2) : grid_pitch;
            const Vec2 c1 = gf.to_world(ngx, ngy);

            // Exact clearance check for both P and N along the mitered step!
            const Vec2 off_m_p = miter_offset(d, nd, s * r.half_pitch_um);
            const Vec2 off_m_n = miter_offset(d, nd, -s * r.half_pitch_um);
            const Vec2 p_m = c0 + off_m_p;
            const Vec2 n_m = c0 + off_m_n;
            const Vec2 nl1 = dir_left(nd);
            const Vec2 p1 = c1 + nl1 * (s * r.half_pitch_um);
            const Vec2 n1 = c1 - nl1 * (s * r.half_pitch_um);

            const double ref_gap = std::max(board.segment_ref_gap_fraction(l, p_m, p1, intent),
                                            board.segment_ref_gap_fraction(l, n_m, n1, intent));
            const double edge_cost =
                step_len + (turn != 0 ? bend_cost : 0.0) + ref_gap * options.ref_gap_penalty * step_len;
            const double ng = cur.g + edge_cost;
            if (ng + 1e-7 >= g_cost[nst] || ng >= best_goal_total) continue;

            if (turn != 0) {
                const Vec2 nl0 = dir_left(d);
                const Vec2 p0 = c0 + nl0 * (s * r.half_pitch_um);
                const Vec2 n0 = c0 - nl0 * (s * r.half_pitch_um);
                if (!board.segment_clear(l, p0, p_m, r.half_w_um, intent.net_p, r)) continue;
                if (!board.segment_clear(l, n0, n_m, r.half_w_um, intent.net_n, r)) continue;
            }
            if (!board.segment_clear(l, p_m, p1, r.half_w_um, intent.net_p, r)) continue;
            if (!board.segment_clear(l, n_m, n1, r.half_w_um, intent.net_n, r)) continue;

            g_cost[nst] = ng;
            parent[nst] = cur.st;
            move_kind[nst] = 1;
            open.push({ng + heuristic(c1, l), ng, nst});
        }

        // 2. The staggered edge keeps d and changes only the side bit.
        // Try either leg first. An obstacle can block just one via site.
        if (options.staggered_crossover && dot(dir_unit(d), travel) > 0) {
            const Vec2 u = dir_unit(d);
            const double step = grid_pitch * (d % 2 ? kSqrt2 : 1.0);
            for (int l2 : r.allowed_layer_indices) {
                if (l == l2) continue;
                const auto vt = evaluate_via_transition(board, intent, r, l, l2);
                if (!vt.permitted) continue;
                if (vt.via_type != "through" && vt.via_type != "blind" && vt.via_type != "micro" &&
                    !(vt.via_type == "buried" && r.allow_blind_buried && vt.span_start > 0 &&
                      vt.span_end + 1 < n_layers)) continue;
                for (bool p_first : {true, false}) {
                    const auto x = staggered_crossing(c0, u, dir_left(d) * (p_first ? s : -s), step, r, vt);
                    if (intent.budgets.uncoupled_length_limit_um &&
                        x.uncoupled > *intent.budgets.uncoupled_length_limit_um + kEpsUm) continue;
                    const int ox = gx + x.steps * kDx[d], oy = gy + x.steps * kDy[d];
                    if (!gf.in_bounds(ox, oy)) continue;
                    const auto next = pack(l2, ox, oy, d, 1 - side_idx);
                    const double ng = cur.g + 2 * (via_base_cost + x.length + options.uncoupled_penalty * x.uncoupled);
                    if (ng + 1e-7 >= g_cost[next] || ng >= best_goal_total) continue;
                    auto clear = [&](const auto& leg, std::size_t via, const std::string& net) {
                        if (!board.via_clear(leg[via], vt.span_layers, vt.size_um * 0.5, vt.drill_um * 0.5,
                                             net, r, nullptr, nullptr, l, l2)) return false;
                        for (std::size_t i = 1; i < leg.size(); ++i)
                            if (!board.segment_clear(i <= via ? l : l2, leg[i - 1], leg[i], r.half_w_um, net, r))
                                return false;
                        return true;
                    };
                    if (!clear(x.early, 2, p_first ? intent.net_p : intent.net_n) ||
                        !clear(x.late, 3, p_first ? intent.net_n : intent.net_p)) continue;
                    if (!crossover_return(board, intent, l, l2, x, options.return_via_max_dist_um)) continue;
                    g_cost[next] = ng;
                    parent[next] = cur.st;
                    move_kind[next] = p_first ? 4 : 5;
                    open.push({ng + heuristic(gf.to_world(ox, oy), l2), ng, next});
                }
            }
        }

        // 3. Paired-via layer transitions (straight-through and reverse/under-escape).
        if (options.allow_vias && r.allowed_layer_indices.size() > 1) {
            const double step_unit = (kDx[d] != 0 && kDy[d] != 0) ? (grid_pitch * kSqrt2) : grid_pitch;
            const int k_steps = std::max(1, static_cast<int>(std::ceil((flare_need + 1.0) / step_unit)));
            const int vgx = gx + k_steps * kDx[d];
            const int vgy = gy + k_steps * kDy[d];
            if (!gf.in_bounds(vgx, vgy)) continue;

            const Vec2 c_via = gf.to_world(vgx, vgy);
            const Vec2 u = dir_unit(d);
            const Vec2 nl = dir_left(d);
            const Vec2 vp = c_via + nl * (s * r.half_via_pitch_um);
            const Vec2 vn = c_via - nl * (s * r.half_via_pitch_um);

            // Approach flare on `l`: straight then 45-degree flare into via centers.
            const double run_len = k_steps * step_unit;
            const double pre_straight = std::max(0.0, run_len - flare_need);
            const Vec2 p_start = c0 + nl * (s * r.half_pitch_um);
            const Vec2 n_start = c0 - nl * (s * r.half_pitch_um);
            const Vec2 p_knee = p_start + u * pre_straight;
            const Vec2 n_knee = n_start + u * pre_straight;

            const bool pre_ok =
                pre_straight < 1.0 || (board.segment_clear(l, p_start, p_knee, r.half_w_um, intent.net_p, r) &&
                                       board.segment_clear(l, n_start, n_knee, r.half_w_um, intent.net_n, r));
            if (!pre_ok) continue;

            const double app_flare_len = std::max(norm(vp - p_knee), norm(vn - n_knee));
            bool app_narrow = false;
            double app_hw = r.half_w_um;
            bool app_ok = board.segment_clear(l, p_knee, vp, r.half_w_um, intent.net_p, r) &&
                          board.segment_clear(l, n_knee, vn, r.half_w_um, intent.net_n, r);
            if (!app_ok && r.narrow_permitted_on_layer(l) &&
                app_flare_len <= r.effective_breakout_limit_um() + 1e-3 &&
                board.segment_clear(l, p_knee, vp, r.half_breakout_w_um, intent.net_p, r) &&
                board.segment_clear(l, n_knee, vn, r.half_breakout_w_um, intent.net_n, r)) {
                app_ok = true;
                app_narrow = true;
                app_hw = r.half_breakout_w_um;
            }
            if (!app_ok) continue;

            for (int l2 : r.allowed_layer_indices) {
                if (l2 == l) continue;
                const ViaTransitionSpec vt = evaluate_via_transition(board, intent, r, l, l2);
                if (!vt.permitted) continue;

                // Check both vias against static & committed copper (mutual spacing already guaranteed by via_pitch).
                const double vr = vt.size_um * 0.5;
                const double vdr = vt.drill_um * 0.5;
                if (!board.via_clear(vp, vt.span_layers, vr, vdr, intent.net_p, r, nullptr, nullptr, l, l2)) continue;
                if (!board.via_clear(vn, vt.span_layers, vr, vdr, intent.net_n, r, nullptr, nullptr, l, l2)) continue;

                // Also verify that approach flare segments clear the opposite via!
                const double req_app_vs_mate_via =
                    std::max(app_hw + vr + r.clearance_um + r.routed_margin_um,
                             app_hw + vdr + r.hole_clearance_um + r.routed_margin_um);
                if (dist_point_segment(vn, p_knee, vp) + kEpsUm < req_app_vs_mate_via) continue;
                if (dist_point_segment(vp, n_knee, vn) + kEpsUm < req_app_vs_mate_via) continue;

                bool rp_checked = false, rp_ok = true;
                std::string rp_note;
                board.check_return_path(c_via, l, l2, intent, options.return_via_max_dist_um, rp_checked, rp_ok,
                                        rp_note);
                const double rp_pen = (rp_checked && !rp_ok) ? (0.5 * via_base_cost) : 0.0;

                // Mode 0: straight exit on l2 (d_out = d, side_out = side_idx).
                // Mode 1: reverse/under-escape exit on l2 (d_out = (d+4)%8, side_out = 1 - side_idx).
                for (int mode = 0; mode < 2; ++mode) {
                    const int d_out = (mode == 0) ? d : ((d + 4) % 8);
                    const int side_out = (mode == 0) ? side_idx : (1 - side_idx);
                    const double s_out = (side_out == 1) ? 1.0 : -1.0;
                    const int ogx = vgx + k_steps * kDx[d_out];
                    const int ogy = vgy + k_steps * kDy[d_out];
                    if (!gf.in_bounds(ogx, ogy)) continue;

                    const std::uint32_t nst = pack(l2, ogx, ogy, d_out, side_out);
                    const double narrow_app_pen = app_narrow ? (0.25 * app_flare_len) : 0.0;
                    const double base_ng =
                        cur.g + via_base_cost + 2.0 * run_len + rp_pen + (mode == 1 ? 50.0 : 0.0) + narrow_app_pen;
                    if (base_ng + 1e-7 >= g_cost[nst] || base_ng >= best_goal_total) continue;

                    const Vec2 c_out = gf.to_world(ogx, ogy);
                    const Vec2 u_out = dir_unit(d_out);
                    const Vec2 nl_out = dir_left(d_out);
                    const Vec2 p_end = c_out + nl_out * (s_out * r.half_pitch_um);
                    const Vec2 n_end = c_out - nl_out * (s_out * r.half_pitch_um);
                    const Vec2 p_eknee = vp + u_out * flare_need + nl_out * (-s_out * flare_need);
                    const Vec2 n_eknee = vn + u_out * flare_need + nl_out * (s_out * flare_need);

                    const bool post_ok =
                        pre_straight < 1.0 ||
                        (board.segment_clear(l2, p_eknee, p_end, r.half_w_um, intent.net_p, r) &&
                         board.segment_clear(l2, n_eknee, n_end, r.half_w_um, intent.net_n, r));
                    if (!post_ok) continue;

                    const double ext_flare_len = std::max(norm(p_eknee - vp), norm(n_eknee - vn));
                    bool ext_narrow = false;
                    auto check_ext = [&](double hw) {
                        const double req_ext_vs_mate =
                            std::max(hw + vr + r.clearance_um + r.routed_margin_um,
                                     hw + vdr + r.hole_clearance_um + r.routed_margin_um);
                        return board.segment_clear(l2, vp, p_eknee, hw, intent.net_p, r) &&
                               board.segment_clear(l2, vn, n_eknee, hw, intent.net_n, r) &&
                               dist_point_segment(vn, vp, p_eknee) + kEpsUm >= req_ext_vs_mate &&
                               dist_point_segment(vp, vn, n_eknee) + kEpsUm >= req_ext_vs_mate;
                    };
                    bool exit_ok = check_ext(r.half_w_um);
                    if (!exit_ok && r.narrow_permitted_on_layer(l2) &&
                        ext_flare_len <= r.effective_breakout_limit_um() + 1e-3 &&
                        check_ext(r.half_breakout_w_um)) {
                        exit_ok = true;
                        ext_narrow = true;
                    }
                    if (!exit_ok) continue;

                    const double ng = base_ng + (ext_narrow ? (0.25 * ext_flare_len) : 0.0);
                    if (ng + 1e-7 >= g_cost[nst] || ng >= best_goal_total) continue;

                    g_cost[nst] = ng;
                    parent[nst] = cur.st;
                    move_kind[nst] = static_cast<std::uint8_t>(mode == 0 ? 2 : 3);
                    via_app_narrow[nst] = app_narrow ? 1 : 0;
                    via_ext_narrow[nst] = ext_narrow ? 1 : 0;
                    via_center_at[nst] = c_via;
                    open.push({ng + heuristic(c_out, l2), ng, nst});
                }
            }
        }
    }

    out.expansions += expansions;
    if (best_goal_st == UINT32_MAX) {
        const Vec2 load = (intent.load_p->position_um + intent.load_n->position_um) * 0.5;
        SearchStop stop;
        std::string name;
        for (std::uint32_t st = 0; st < state_count; ++st) {
            if (!std::isfinite(g_cost[st])) continue;
            int l = 0, gx = 0, gy = 0, d = 0, side_idx = 0;
            unpack(st, l, gx, gy, d, side_idx);
            const Vec2 c0 = gf.to_world(gx, gy);
            const double distance = norm(c0 - load);
            if (distance >= stop.distance_um) continue;
            const Vec2 step = dir_unit(d) * grid_pitch;
            const Vec2 side = dir_left(d) * ((side_idx == 1 ? 1.0 : -1.0) * r.half_pitch_um);
            if (!board.segment_clear(l, c0 + side, c0 + side + step, r.half_w_um, intent.net_p, r, nullptr, nullptr, &name) ||
                !board.segment_clear(l, c0 - side, c0 - side + step, r.half_w_um, intent.net_n, r, nullptr, nullptr, &name))
                stop = {distance, c0, l, name};
        }
        out.notes.push_back("joint search: " + stop.text(board, grid_pitch, expansions, expansions >= options.max_expansions));
        return false;
    }

    // Reconstruct state chain from launch to landing.
    std::vector<std::uint32_t> chain;
    for (std::uint32_t st = best_goal_st; st != UINT32_MAX; st = parent[st]) {
        chain.push_back(st);
    }
    std::reverse(chain.begin(), chain.end());

    const auto& launch = launches[static_cast<std::size_t>(launch_idx_at[chain.front()])];
    const auto& landing = landings[best_landing_idx];

    std::vector<KiCadSegment> segs_p, segs_n;
    std::vector<KiCadVia> vias_p, vias_n;
    std::vector<PairedViaRecord> paired_vias;

    // 1. Emit launch segments.
    const std::string& l_launch = board.copper_layers[static_cast<std::size_t>(launch.layer)];
    const double launch_w = (launch.width_um > kEpsUm) ? launch.width_um : r.width_um;
    for (std::size_t i = 0; i + 1 < launch.path_p.size(); ++i) {
        append_clean_segment(segs_p, launch.path_p[i], launch.path_p[i + 1], launch_w, l_launch, intent.net_p);
    }
    for (std::size_t i = 0; i + 1 < launch.path_n.size(); ++i) {
        append_clean_segment(segs_n, launch.path_n[i], launch.path_n[i + 1], launch_w, l_launch, intent.net_n);
    }

    // Current active polyline endpoints at the start of the coupled trunk.
    Vec2 cur_p = launch.path_p.back();
    Vec2 cur_n = launch.path_n.back();

    // 2. Emit coupled trunk & paired-via transitions.
    for (std::size_t i = 1; i < chain.size(); ++i) {
        const std::uint32_t st_prev = chain[i - 1];
        const std::uint32_t st_cur = chain[i];
        int l0 = 0, gx0 = 0, gy0 = 0, d0 = 0, s0_idx = 0;
        int l1 = 0, gx1 = 0, gy1 = 0, d1 = 0, s1_idx = 0;
        unpack(st_prev, l0, gx0, gy0, d0, s0_idx);
        unpack(st_cur, l1, gx1, gy1, d1, s1_idx);
        const double s0 = (s0_idx == 1) ? 1.0 : -1.0;
        const double s1 = (s1_idx == 1) ? 1.0 : -1.0;
        const Vec2 c0 = gf.to_world(gx0, gy0);
        const Vec2 c1 = gf.to_world(gx1, gy1);
        const std::string& lname0 = board.copper_layers[static_cast<std::size_t>(l0)];
        const std::string& lname1 = board.copper_layers[static_cast<std::size_t>(l1)];

        const std::uint8_t mk = move_kind[st_cur];
        if (mk == 1) {
            // Coupled planar step (straight or 45-degree mitered bend at c0).
            const Vec2 mp = c0 + miter_offset(d0, d1, s0 * r.half_pitch_um);
            const Vec2 mn = c0 + miter_offset(d0, d1, -s0 * r.half_pitch_um);
            append_clean_segment(segs_p, cur_p, mp, r.width_um, lname0, intent.net_p);
            append_clean_segment(segs_n, cur_n, mn, r.width_um, lname0, intent.net_n);
            cur_p = mp;
            cur_n = mn;

            // If this is the last trunk step, or the next step is a via transition, close cleanly to c1.
            if (i + 1 == chain.size() || move_kind[chain[i + 1]] >= 2) {
                const Vec2 nl1 = dir_left(d1);
                const Vec2 ep = c1 + nl1 * (s1 * r.half_pitch_um);
                const Vec2 en = c1 - nl1 * (s1 * r.half_pitch_um);
                append_clean_segment(segs_p, cur_p, ep, r.width_um, lname0, intent.net_p);
                append_clean_segment(segs_n, cur_n, en, r.width_um, lname0, intent.net_n);
                cur_p = ep;
                cur_n = en;
            }
        } else {
            const ViaTransitionSpec vt = evaluate_via_transition(board, intent, r, l0, l1);
            const Vec2 c_via = via_center_at[st_cur];
            const Vec2 u0 = dir_unit(d0);
            const Vec2 nl0 = dir_left(d0);
            Vec2 vp, vn;
            if (mk >= 4) {
                const bool p_first = mk == 4;
                const double step = grid_pitch * (d0 % 2 ? kSqrt2 : 1.0);
                const auto x = staggered_crossing(c0, u0, nl0 * (p_first ? s0 : -s0), step, r, vt);
                auto emit = [&](const auto& leg, std::size_t via, bool positive) {
                    auto& segments = positive ? segs_p : segs_n;
                    const auto& net = positive ? intent.net_p : intent.net_n;
                    for (std::size_t j = 1; j < leg.size(); ++j)
                        append_clean_segment(segments, leg[j - 1], leg[j], r.width_um, j <= via ? lname0 : lname1, net);
                    (positive ? cur_p : cur_n) = leg.back();
                    (positive ? vp : vn) = leg[via];
                };
                emit(x.early, 2, p_first);
                emit(x.late, 3, !p_first);
            } else {
                vp = c_via + nl0 * (s0 * r.half_via_pitch_um);
                vn = c_via - nl0 * (s0 * r.half_via_pitch_um);

                const double run_len = norm(c_via - c0);
                const double pre_straight = std::max(0.0, run_len - flare_need);
                const Vec2 p_knee = c0 + nl0 * (s0 * r.half_pitch_um) + u0 * pre_straight;
                const Vec2 n_knee = c0 - nl0 * (s0 * r.half_pitch_um) + u0 * pre_straight;
                const double app_w = via_app_narrow[st_cur] ? r.breakout_width_um : r.width_um;
                append_clean_segment(segs_p, cur_p, p_knee, r.width_um, lname0, intent.net_p);
                append_clean_segment(segs_n, cur_n, n_knee, r.width_um, lname0, intent.net_n);
                append_clean_segment(segs_p, p_knee, vp, app_w, lname0, intent.net_p);
                append_clean_segment(segs_n, n_knee, vn, app_w, lname0, intent.net_n);
            }
            auto make_via = [&](Vec2 pos, const std::string& net_name) {
                KiCadVia v;
                v.position_um = pos;
                v.size_um = vt.size_um;
                v.drill_um = vt.drill_um;
                v.via_type = vt.via_type;
                v.start_layer = board.copper_layers[static_cast<std::size_t>(vt.span_start)];
                v.end_layer = board.copper_layers[static_cast<std::size_t>(vt.span_end)];
                for (int sl : vt.span_layers) v.span_layers.push_back(board.copper_layers[static_cast<std::size_t>(sl)]);
                v.net_name = net_name;
                return v;
            };
            vias_p.push_back(make_via(vp, intent.net_p));
            vias_n.push_back(make_via(vn, intent.net_n));

            PairedViaRecord rec;
            rec.pos_p_um = vp;
            rec.pos_n_um = vn;
            rec.size_um = vt.size_um;
            rec.drill_um = vt.drill_um;
            rec.via_type = vt.via_type;
            rec.from_layer = lname0;
            rec.to_layer = lname1;
            rec.center_spacing_um = norm(vp - vn);
            rec.polarity_preserved = true;
            rec.transition_permitted = vt.permitted;
            if (mk >= 4) {
                rec.staggered_crossover = true;
                rec.return_path_checked = true;
                rec.return_path_note = "Continuous reference copper at both staggered vias.";
                paired_vias.push_back(std::move(rec));
                continue;
            }
            board.check_return_path(c_via, l0, l1, intent, options.return_via_max_dist_um, rec.return_path_checked,
                                    rec.return_path_ok, rec.return_path_note);
            paired_vias.push_back(std::move(rec));

            // Exit flare on l1 from via centers back to coupled pitch at c1.
            const Vec2 u1 = dir_unit(d1);
            const Vec2 nl1 = dir_left(d1);
            const Vec2 p_eknee = vp + u1 * flare_need + nl1 * (-s1 * flare_need);
            const Vec2 n_eknee = vn + u1 * flare_need + nl1 * (s1 * flare_need);
            const Vec2 p_end = c1 + nl1 * (s1 * r.half_pitch_um);
            const Vec2 n_end = c1 - nl1 * (s1 * r.half_pitch_um);
            const double ext_w = via_ext_narrow[st_cur] ? r.breakout_width_um : r.width_um;
            append_clean_segment(segs_p, vp, p_eknee, ext_w, lname1, intent.net_p);
            append_clean_segment(segs_n, vn, n_eknee, ext_w, lname1, intent.net_n);
            append_clean_segment(segs_p, p_eknee, p_end, r.width_um, lname1, intent.net_p);
            append_clean_segment(segs_n, n_eknee, n_end, r.width_um, lname1, intent.net_n);
            cur_p = p_end;
            cur_n = n_end;
        }
    }

    // 3. Emit landing segments.
    const std::string& l_land = board.copper_layers[static_cast<std::size_t>(landing.layer)];
    const double land_w = (landing.width_um > kEpsUm) ? landing.width_um : r.width_um;
    append_clean_segment(segs_p, cur_p, landing.path_p.front(), r.width_um, l_land, intent.net_p);
    append_clean_segment(segs_n, cur_n, landing.path_n.front(), r.width_um, l_land, intent.net_n);
    for (std::size_t i = 0; i + 1 < landing.path_p.size(); ++i) {
        append_clean_segment(segs_p, landing.path_p[i], landing.path_p[i + 1], land_w, l_land, intent.net_p);
    }
    for (std::size_t i = 0; i + 1 < landing.path_n.size(); ++i) {
        append_clean_segment(segs_n, landing.path_n[i], landing.path_n[i + 1], land_w, l_land, intent.net_n);
    }

    // 4. Exact final clearance & width verification (atomic rollback on any violation).
    std::string verify_err;
    if (!verify_pair_copper_exact(board, intent, r, segs_p, segs_n, vias_p, vias_n, &verify_err)) {
        out.notes.push_back("joint search rejected candidate during exact verification: " + verify_err);
        return false;
    }

    out.segments_p = std::move(segs_p);
    out.segments_n = std::move(segs_n);
    out.vias_p = std::move(vias_p);
    out.vias_n = std::move(vias_n);
    out.paired_vias = std::move(paired_vias);
    out.routed = true;
    return true;
}

bool route_single_pair_joint(const NativeBoardContext& board, const DiffPairIntent& intent,
                             const PairRoutingRules& r, const DiffPairRouteOptions& options,
                             RoutedDiffPairResult& out) {
    // Grid pitch >= half_pitch guarantees consecutive 45-degree miter trims never cross:
    // 2 * H * tan(22.5 deg) = 0.8284 * H < H <= grid_pitch.
    const double fine_um = (options.grid_pitch_um > 0.0) ? std::max(options.grid_pitch_um, r.half_pitch_um)
                                                         : std::clamp(r.half_pitch_um, 100.0, 500.0);
    // Keep a successful ordinary route. Charge both searches to the same grid budget.
    const bool mirrored = options.staggered_crossover && options.allow_vias &&
        dot(intent.source_p->position_um - intent.source_n->position_um,
            intent.load_p->position_um - intent.load_n->position_um) < 0;
    auto ordinary = options;
    ordinary.staggered_crossover = false;
    return search_board_then_windows(board, intent, fine_um, 45000.0, out, [&](const GridFrame& gf) {
        const int before = out.expansions;
        const auto notes = out.notes.size();
        if (search_pair_joint(board, intent, r, ordinary, gf, out)) return true;
        const int spent = out.expansions - before;
        if (!mirrored || spent == 0 || spent >= options.max_expansions) return false;
        auto retry = options;
        retry.max_expansions -= spent;
        ++out.attempts;
        out.notes.resize(notes);
        return search_pair_joint(board, intent, r, retry, gf, out);
    });
}

// ---------------------------------------------------------------------------
// Strategy 2: Waffle-style Lead-and-Follow Band-Guided Routing
// ---------------------------------------------------------------------------

struct LeadGuide {
    std::vector<DynamicSeg> segs;
    std::vector<DynamicVia> vias;
    // The follower must visit these layers in order, even on a return to a layer.
    std::vector<int> layers;
    double target_pitch_um = 400.0;
    double gap_tol_um = 50.0;
    double cos_ang_tol = 0.996194698;  // cos(5 deg)
    double uncoupled_penalty = 3.0;
};

double follower_edge_cost_multiplier(const LeadGuide& guide, int layer, Vec2 a, Vec2 b) {
    const Vec2 d = b - a;
    const double len = norm(d);
    if (len < 1e-6 || guide.segs.empty()) return 1.0 + guide.uncoupled_penalty;
    const Vec2 u = d * (1.0 / len);
    const Vec2 mid = (a + b) * 0.5;

    double best_err = std::numeric_limits<double>::infinity();
    bool parallel_hit = false;

    for (const auto& ls : guide.segs) {
        if (ls.layer != layer) continue;
        const Vec2 ld = ls.b - ls.a;
        const double llen = norm(ld);
        if (llen < 1e-6) continue;
        const Vec2 lu = ld * (1.0 / llen);
        if (std::abs(dot(u, lu)) < guide.cos_ang_tol) continue;

        const double t = dot(mid - ls.a, ld) / (llen * llen);
        if (t < -0.15 || t > 1.15) continue;
        const double tc = std::clamp(t, 0.0, 1.0);
        const Vec2 proj = ls.a + ld * tc;
        const double dist = norm(mid - proj);
        const double err = std::abs(dist - guide.target_pitch_um);
        if (err < best_err) {
            best_err = err;
            parallel_hit = true;
        }
    }

    if (!parallel_hit) return 1.0 + guide.uncoupled_penalty;
    if (best_err <= guide.gap_tol_um + kEpsUm) return 1.0;
    const double band_falloff = std::max(guide.target_pitch_um * 2.0, 400.0);
    const double frac = std::clamp((best_err - guide.gap_tol_um) / band_falloff, 0.0, 1.0);
    return 1.0 + guide.uncoupled_penalty * frac;
}

bool route_single_leg_astar(const NativeBoardContext& board, const DiffPairIntent& intent, const PairRoutingRules& r,
                            const DiffPairRouteOptions& options, const GridFrame& gf, const std::string& net_name,
                            const DiffPairEndpoint& src_ep, const DiffPairEndpoint& dst_ep,
                            const LeadGuide* follow_guide, double lead_room_margin_um, int prefer_layer,
                            std::vector<KiCadSegment>& out_segs, std::vector<KiCadVia>& out_vias,
                            int& expansions_out, std::string& cause, std::vector<int>* lead_layers = nullptr) {
    out_segs.clear();
    out_vias.clear();

    const std::vector<DynamicSeg>* extra_segs = follow_guide ? &follow_guide->segs : nullptr;
    const std::vector<DynamicVia>* extra_vias = follow_guide ? &follow_guide->vias : nullptr;

    std::vector<int> src_layers, dst_layers;
    for (int li : r.allowed_layer_indices) {
        const std::string& lname = board.copper_layers[static_cast<std::size_t>(li)];
        if (std::find(src_ep.layers.begin(), src_ep.layers.end(), lname) != src_ep.layers.end()) src_layers.push_back(li);
        if (std::find(dst_ep.layers.begin(), dst_ep.layers.end(), lname) != dst_ep.layers.end()) dst_layers.push_back(li);
    }
    if (follow_guide) {
        const auto& layers = follow_guide->layers;
        if (!layer_list_contains(src_layers, layers.front()) || !layer_list_contains(dst_layers, layers.back())) {
            cause = "a pad is not on the layer of the other leg";
            return false;
        }
        src_layers = {layers.front()};
        dst_layers = {layers.back()};
    }
    if (src_layers.empty() || dst_layers.empty()) {
        cause = "a pad has no allowed copper layer";
        return false;
    }

    const std::size_t n_cells =
        (follow_guide ? follow_guide->layers.size() : static_cast<std::size_t>(gf.n_layers)) *
        static_cast<std::size_t>(gf.nx) * static_cast<std::size_t>(gf.ny);
    if (n_cells > UINT32_MAX / 9U) {
        cause = "the search grid is too large";
        return false;
    }
    const std::size_t state_count = n_cells * 9U;  // prev_dir in 0..8 (8 = launch)

    auto pack = [&](int l, int gx, int gy, int pdir) -> std::uint32_t {
        const std::size_t cell =
            (static_cast<std::size_t>(l) * static_cast<std::size_t>(gf.ny) + static_cast<std::size_t>(gy)) *
                static_cast<std::size_t>(gf.nx) +
            static_cast<std::size_t>(gx);
        return static_cast<std::uint32_t>(cell * 9U + static_cast<std::size_t>(pdir));
    };
    auto unpack = [&](std::uint32_t st, int& l, int& gx, int& gy, int& pdir) {
        pdir = static_cast<int>(st % 9U);
        std::uint32_t cell = st / 9U;
        gx = static_cast<int>(cell % static_cast<std::uint32_t>(gf.nx));
        cell /= static_cast<std::uint32_t>(gf.nx);
        gy = static_cast<int>(cell % static_cast<std::uint32_t>(gf.ny));
        l = static_cast<int>(cell / static_cast<std::uint32_t>(gf.ny));
    };

    // Collect legal start and goal grid points reachable cleanly from src_ep / dst_ep.
    struct PadStub {
        int layer = 0;
        int gx = 0;
        int gy = 0;
        std::vector<Vec2> pts;  // pad -> grid (start) or grid -> pad (goal)
        double len = 0.0;
        double width_um = 0.0;
        bool is_narrow = false;
    };

    auto collect_stubs = [&](const std::vector<int>& layers, const DiffPairEndpoint& ep, bool is_start,
                             TerminalRejectionStats& stats) {
        std::vector<PadStub> stubs;
        const int cgx = gf.to_gx(ep.position_um.x);
        const int cgy = gf.to_gy(ep.position_um.y);
        double pad_stub = 0.0;
        if (const auto* kp = board.pcb->find_pad(ep.footprint_ref, ep.pad_number)) {
            if (kp->pad_type == "smd") pad_stub = 0.5 * std::max(kp->size_um.x, kp->size_um.y) + r.clearance_um;
        }
        int rad = std::clamp(static_cast<int>(std::ceil((pad_stub + 2.0 * gf.pitch) / gf.pitch)), 2, 6);
        if (r.trunk_limits_active && r.any_narrow_allowance) {
            const double b_lim = r.effective_breakout_limit_um();
            if (std::isfinite(b_lim)) {
                const int b_rad = static_cast<int>(std::ceil(std::min(b_lim, 6000.0) / gf.pitch)) + 1;
                rad = std::clamp(std::max(rad, b_rad), 2, 16);
            }
        }
        const double breakout_lim = r.effective_breakout_limit_um();

        for (int li : layers) {
            for (int dy = -rad; dy <= rad; ++dy) {
                for (int dx = -rad; dx <= rad; ++dx) {
                    const int gx = cgx + dx;
                    const int gy = cgy + dy;
                    if (!gf.in_bounds(gx, gy)) continue;
                    const Vec2 gp = gf.to_world(gx, gy);
                    if (norm(gp - ep.position_um) > rad * gf.pitch + 1.0) continue;

                    // Try direct straight segment, plus X-first and Y-first elbows so fine-pitch pads escape cleanly.
                    std::vector<std::vector<Vec2>> tries;
                    const Vec2 p0 = is_start ? ep.position_um : gp;
                    const Vec2 p1 = is_start ? gp : ep.position_um;
                    tries.push_back({p0, p1});
                    tries.push_back({p0, {p1.x, p0.y}, p1});
                    tries.push_back({p0, {p0.x, p1.y}, p1});

                    auto try_stub_width = [&](double w_um, bool is_narrow) -> bool {
                        const double hw_um = 0.5 * w_um;
                        for (auto& raw : tries) {
                            auto pts = simplify_polyline(raw);
                            if (pts.size() < 2) continue;
                            bool ok = true;
                            for (std::size_t k = 0; k + 1 < pts.size(); ++k) {
                                if (!board.segment_clear(li, pts[k], pts[k + 1], hw_um, net_name, r, extra_segs,
                                                         extra_vias)) {
                                    ok = false;
                                    break;
                                }
                            }
                            if (!ok) continue;
                            const double plen = polyline_length(pts);
                            if (is_narrow) {
                                if (!layer_list_contains(r.narrow_leg_layer_indices, li)) {
                                    if (!stats.saw_layer_forbidden) {
                                        stats.saw_layer_forbidden = true;
                                        stats.forbidden_layer = board.copper_layers[static_cast<std::size_t>(li)];
                                    }
                                    continue;
                                }
                                if (plen > breakout_lim + 1e-3) {
                                    if (plen < stats.min_needed_breakout_um) {
                                        stats.saw_breakout_exceeded = true;
                                        stats.min_needed_breakout_um = plen;
                                        stats.breakout_layer = board.copper_layers[static_cast<std::size_t>(li)];
                                    }
                                    continue;
                                }
                                if (!r.narrow_permitted_on_layer(li)) continue;
                            }
                            stubs.push_back({li, gx, gy, std::move(pts), plen, w_um, is_narrow});
                            return true;
                        }
                        return false;
                    };

                    if (try_stub_width(r.width_um, false)) continue;
                    if (r.trunk_limits_active && r.any_narrow_allowance && r.breakout_width_um < r.width_um - 0.5) {
                        if (board.segment_clear(li, gp, gp, r.half_w_um, net_name, r, extra_segs, extra_vias)) {
                            try_stub_width(r.breakout_width_um, true);
                        }
                    }
                }
            }
        }
        return stubs;
    };

    TerminalRejectionStats start_stats;
    TerminalRejectionStats goal_stats;
    const auto starts = collect_stubs(src_layers, src_ep, true, start_stats);
    const auto goals = collect_stubs(dst_layers, dst_ep, false, goal_stats);
    if (starts.empty() || goals.empty()) {
        const auto& stats = starts.empty() ? start_stats : goal_stats;
        const auto& ep = starts.empty() ? src_ep : dst_ep;
        if (r.trunk_limits_active && stats.saw_breakout_exceeded) {
            cause = "breakout length limit " + format_um_clean(r.effective_breakout_limit_um() / 1000.0) +
                    " mm exceeded at " + ep.footprint_ref + "-" + ep.pad_number + " on " + stats.breakout_layer +
                    " (shortest narrow breakout needed " + format_um_clean(stats.min_needed_breakout_um / 1000.0) +
                    " mm)";
        } else if (r.trunk_limits_active && stats.saw_layer_forbidden) {
            cause = "narrow leg not permitted on layer " + stats.forbidden_layer + "; trunk width " +
                    format_um_clean(r.width_um) + " um has no legal exit from " + ep.footprint_ref + "-" +
                    ep.pad_number;
        } else {
            cause = pad_exit_blocker(board, r, starts.empty() ? src_layers : dst_layers, {{&ep, net_name}},
                                     2.0 * gf.pitch);
        }
        return false;
    }

    std::map<std::uint64_t, std::size_t> goal_by_cell;
    auto cell_key = [](int l, int gx, int gy) -> std::uint64_t {
        return (static_cast<std::uint64_t>(l) << 40) | (static_cast<std::uint64_t>(gy) << 20) |
               static_cast<std::uint64_t>(gx);
    };
    for (std::size_t i = 0; i < goals.size(); ++i) {
        const std::uint64_t k = cell_key(goals[i].layer, goals[i].gx, goals[i].gy);
        auto it = goal_by_cell.find(k);
        if (it == goal_by_cell.end() || goals[i].len < goals[it->second].len) goal_by_cell[k] = i;
    }

    auto heuristic = [&](Vec2 p) -> double { return octile_distance(p, dst_ep.position_um); };

    std::vector<double> g_cost(state_count, std::numeric_limits<double>::infinity());
    std::vector<std::uint32_t> parent(state_count, UINT32_MAX);
    std::vector<int> start_idx_at(state_count, -1);

    struct PQItem {
        double f = 0.0;
        double g = 0.0;
        std::int64_t f_key = 0;
        std::int64_t g_key = 0;
        std::uint32_t st = 0;
        PQItem(double f_, double g_, std::uint32_t st_)
            : f(f_),
              g(g_),
              f_key(static_cast<std::int64_t>(std::llround(f_ * 1e4))),
              g_key(static_cast<std::int64_t>(std::llround(g_ * 1e4))),
              st(st_) {}
        bool operator>(const PQItem& o) const {
            if (f_key != o.f_key) return f_key > o.f_key;
            if (g_key != o.g_key) return g_key > o.g_key;
            return st > o.st;
        }
    };
    std::priority_queue<PQItem, std::vector<PQItem>, std::greater<PQItem>> open;

    for (std::size_t i = 0; i < starts.size(); ++i) {
        const auto& s = starts[i];
        const std::uint32_t st = pack(follow_guide ? 0 : s.layer, s.gx, s.gy, 8);
        if (s.len < g_cost[st]) {
            g_cost[st] = s.len;
            parent[st] = UINT32_MAX;
            start_idx_at[st] = static_cast<int>(i);
            open.push({s.len + heuristic(gf.to_world(s.gx, s.gy)), s.len, st});
        }
    }

    double best_total = std::numeric_limits<double>::infinity();
    std::uint32_t best_goal_st = UINT32_MAX;
    std::size_t best_goal_idx = 0;
    int expansions = 0;
    const int exp_cap = std::max(10000, options.max_expansions / 2);
    const double via_base_cost = options.via_cost_factor * r.pitch_um;
    const double bend_cost = options.bend_cost_factor * gf.pitch;

    // Lead room margin check: soft penalty if lead leg hugs obstacles too tightly for follower to sit beside it.
    PairRoutingRules room_rules = r;
    if (!follow_guide && lead_room_margin_um > 0.0) {
        room_rules.clearance_um = r.clearance_um + lead_room_margin_um;
    }

    while (!open.empty() && expansions < exp_cap) {
        const PQItem cur = open.top();
        open.pop();
        if (cur.g > g_cost[cur.st] + 1e-7) continue;
        if (cur.f >= best_total - 1e-7) break;
        ++expansions;

        int stage = 0, gx = 0, gy = 0, pdir = 0;
        unpack(cur.st, stage, gx, gy, pdir);
        const int l = follow_guide ? follow_guide->layers[stage] : stage;
        const bool last = !follow_guide || static_cast<std::size_t>(stage) == follow_guide->vias.size();

        auto git = goal_by_cell.find(cell_key(l, gx, gy));
        if (last && git != goal_by_cell.end()) {
            const double total = cur.g + goals[git->second].len;
            if (total + 1e-7 < best_total) {
                best_total = total;
                best_goal_st = cur.st;
                best_goal_idx = git->second;
            }
            continue;
        }

        const Vec2 p0 = gf.to_world(gx, gy);

        // 1. 8 octilinear moves
        for (int nd = 0; nd < 8; ++nd) {
            if (pdir < 8 && ((nd - pdir + 8) % 8 == 4)) continue;  // no immediate 180-deg reversal
            const int ngx = gx + kDx[nd];
            const int ngy = gy + kDy[nd];
            if (!gf.in_bounds(ngx, ngy)) continue;
            const std::uint32_t nst = pack(stage, ngx, ngy, nd);
            const Vec2 p1 = gf.to_world(ngx, ngy);
            const double step_len = (kDx[nd] != 0 && kDy[nd] != 0) ? (gf.pitch * kSqrt2) : gf.pitch;

            double mult = 1.0;
            if (follow_guide) {
                mult = follower_edge_cost_multiplier(*follow_guide, l, p0, p1);
            } else if (prefer_layer >= 0 && l != prefer_layer) {
                mult += 0.15;
            }
            const double ref_gap = board.segment_ref_gap_fraction(l, p0, p1, intent);
            const double turn_pen = (pdir < 8 && nd != pdir) ? bend_cost : 0.0;
            double edge_cost = step_len * mult + turn_pen + ref_gap * options.ref_gap_penalty * step_len;

            if (cur.g + edge_cost + 1e-7 >= g_cost[nst] || cur.g + edge_cost >= best_total) continue;
            if (!board.segment_clear(l, p0, p1, r.half_w_um, net_name, r, extra_segs, extra_vias)) continue;

            // Soft room penalty for lead leg when obstacle sits closer than mate pitch.
            if (!follow_guide && lead_room_margin_um > 0.0 &&
                !board.segment_clear(l, p0, p1, r.half_w_um, net_name, room_rules, extra_segs, extra_vias)) {
                edge_cost += 0.4 * step_len;
            }

            const double ng = cur.g + edge_cost;
            if (ng + 1e-7 < g_cost[nst] && ng < best_total) {
                g_cost[nst] = ng;
                parent[nst] = cur.st;
                open.push({ng + heuristic(p1), ng, nst});
            }
        }

        // 2. Via transitions
        if (options.allow_vias && r.allowed_layer_indices.size() > 1) {
            for (int l2 : r.allowed_layer_indices) {
                if (l2 == l) continue;
                if (follow_guide) {
                    if (last || l2 != follow_guide->layers[stage + 1]) continue;
                    const auto& lead = follow_guide->vias[stage];
                    const double pitch = paired_via_pitch(r, 2 * lead.copper_r, 2 * lead.drill_r);
                    const double spacing = norm(lead.pos - p0);
                    // Permit one grid step above the minimum pitch.
                    if (spacing + kEpsUm < pitch || spacing > pitch + gf.pitch + kEpsUm) continue;
                }
                const ViaTransitionSpec vt = evaluate_via_transition(board, intent, r, l, l2);
                if (!vt.permitted) continue;
                const std::uint32_t nst = pack(follow_guide ? stage + 1 : l2, gx, gy, 8);
                const double ng = cur.g + via_base_cost;
                if (ng + 1e-7 >= g_cost[nst] || ng >= best_total) continue;
                if (!board.via_clear(p0, vt.span_layers, vt.size_um * 0.5, vt.drill_um * 0.5, net_name, r, extra_segs,
                                     extra_vias, l, l2)) {
                    continue;
                }

                g_cost[nst] = ng;
                parent[nst] = cur.st;
                open.push({ng + heuristic(p0), ng, nst});
            }
        }
    }

    expansions_out += expansions;
    if (best_goal_st == UINT32_MAX) {
        SearchStop stop;
        std::string name;
        for (std::uint32_t st = 0; st < state_count; ++st) {
            if (!std::isfinite(g_cost[st])) continue;
            int stage = 0, gx = 0, gy = 0, pdir = 0;
            unpack(st, stage, gx, gy, pdir);
            const int l = follow_guide ? follow_guide->layers[stage] : stage;
            const Vec2 p0 = gf.to_world(gx, gy);
            const double distance = norm(p0 - dst_ep.position_um);
            for (int nd = 0; nd < 8 && distance < stop.distance_um; ++nd)
                if (!board.segment_clear(l, p0, p0 + dir_unit(nd) * gf.pitch, r.half_w_um, net_name, r, extra_segs,
                                         extra_vias, &name))
                    stop = {distance, p0, l, name};
        }
        cause = stop.text(board, gf.pitch, expansions, expansions >= exp_cap);
        return false;
    }

    std::vector<std::uint32_t> chain;
    for (std::uint32_t st = best_goal_st; st != UINT32_MAX; st = parent[st]) chain.push_back(st);
    std::reverse(chain.begin(), chain.end());

    const auto& st_stub = starts[static_cast<std::size_t>(start_idx_at[chain.front()])];
    const auto& gl_stub = goals[best_goal_idx];

    if (lead_layers) lead_layers->push_back(st_stub.layer);
    const std::string& l_start = board.copper_layers[static_cast<std::size_t>(st_stub.layer)];
    const double start_w = (st_stub.width_um > kEpsUm) ? st_stub.width_um : r.width_um;
    for (std::size_t i = 0; i + 1 < st_stub.pts.size(); ++i) {
        append_clean_segment(out_segs, st_stub.pts[i], st_stub.pts[i + 1], start_w, l_start, net_name);
    }

    for (std::size_t i = 1; i < chain.size(); ++i) {
        int l0 = 0, gx0 = 0, gy0 = 0, pd0 = 0;
        int l1 = 0, gx1 = 0, gy1 = 0, pd1 = 0;
        unpack(chain[i - 1], l0, gx0, gy0, pd0);
        unpack(chain[i], l1, gx1, gy1, pd1);
        if (follow_guide) {
            l0 = follow_guide->layers[l0];
            l1 = follow_guide->layers[l1];
        }
        const Vec2 p0 = gf.to_world(gx0, gy0);
        const Vec2 p1 = gf.to_world(gx1, gy1);
        if (l0 == l1) {
            append_clean_segment(out_segs, p0, p1, r.width_um, board.copper_layers[static_cast<std::size_t>(l0)],
                                 net_name);
        } else {
            if (lead_layers) lead_layers->push_back(l1);
            const ViaTransitionSpec vt = evaluate_via_transition(board, intent, r, l0, l1);
            KiCadVia v;
            v.position_um = p0;
            v.size_um = vt.size_um;
            v.drill_um = vt.drill_um;
            v.via_type = vt.via_type;
            v.start_layer = board.copper_layers[static_cast<std::size_t>(vt.span_start)];
            v.end_layer = board.copper_layers[static_cast<std::size_t>(vt.span_end)];
            for (int sl : vt.span_layers) v.span_layers.push_back(board.copper_layers[static_cast<std::size_t>(sl)]);
            v.net_name = net_name;
            out_vias.push_back(std::move(v));
        }
    }

    const std::string& l_goal = board.copper_layers[static_cast<std::size_t>(gl_stub.layer)];
    const double goal_w = (gl_stub.width_um > kEpsUm) ? gl_stub.width_um : r.width_um;
    for (std::size_t i = 0; i + 1 < gl_stub.pts.size(); ++i) {
        append_clean_segment(out_segs, gl_stub.pts[i], gl_stub.pts[i + 1], goal_w, l_goal, net_name);
    }
    return !out_segs.empty();
}

bool search_pair_lead_and_follow(const NativeBoardContext& board, const DiffPairIntent& intent,
                                 const PairRoutingRules& r, const DiffPairRouteOptions& options, const GridFrame& gf,
                                 RoutedDiffPairResult& out, int& rollbacks_out) {
    const int max_tries = std::max(1, options.max_lead_follow_retries);
    struct TrialConfig {
        bool lead_is_p = true;
        double room_margin = 0.0;
        int prefer_layer = -1;
    };
    std::vector<TrialConfig> schedule;
    const int alt_layer = (r.allowed_layer_indices.size() >= 2) ? r.allowed_layer_indices[1] : -1;
    schedule.push_back({true, r.pitch_um, -1});
    schedule.push_back({false, r.pitch_um, -1});
    schedule.push_back({true, r.pitch_um * 1.5, alt_layer});
    schedule.push_back({false, r.pitch_um * 1.5, alt_layer});
    while (static_cast<int>(schedule.size()) < max_tries) {
        const int idx = static_cast<int>(schedule.size());
        const int retry_pair = idx / 2;  // Both lead choices use the same margin.
        schedule.push_back({(idx % 2) == 0, r.pitch_um * (0.5 + 0.5 * retry_pair), -1});
    }

    for (int attempt = 0; attempt < max_tries; ++attempt) {
        ++out.attempts;
        const auto& cfg = schedule[static_cast<std::size_t>(attempt)];
        const std::string& lead_net = cfg.lead_is_p ? intent.net_p : intent.net_n;
        const std::string& follow_net = cfg.lead_is_p ? intent.net_n : intent.net_p;
        const DiffPairEndpoint& lead_src = cfg.lead_is_p ? *intent.source_p : *intent.source_n;
        const DiffPairEndpoint& lead_dst = cfg.lead_is_p ? *intent.load_p : *intent.load_n;
        const DiffPairEndpoint& follow_src = cfg.lead_is_p ? *intent.source_n : *intent.source_p;
        const DiffPairEndpoint& follow_dst = cfg.lead_is_p ? *intent.load_n : *intent.load_p;

        std::vector<KiCadSegment> lead_segs, follow_segs;
        std::vector<KiCadVia> lead_vias, follow_vias;

        LeadGuide guide;
        std::string cause;
        // Stage 1: Route lead leg.
        const bool lead_ok = route_single_leg_astar(board, intent, r, options, gf, lead_net, lead_src, lead_dst,
                                                    nullptr, cfg.room_margin, cfg.prefer_layer, lead_segs, lead_vias,
                                                    out.expansions, cause, &guide.layers);
        if (!lead_ok) {
            ++rollbacks_out;
            out.notes.push_back("lead-and-follow attempt " + std::to_string(attempt + 1) + ": leg '" + lead_net + "': " + cause);
            continue;
        }

        // Stage 2: Build pitch band around lead leg and route follower leg.
        guide.target_pitch_um = r.pitch_um;
        guide.gap_tol_um = options.gap_tolerance_um;
        guide.cos_ang_tol = std::cos(options.angle_tolerance_deg * (kPi / 180.0));
        guide.uncoupled_penalty = options.uncoupled_penalty;
        for (const auto& s : lead_segs) {
            int li = board.layer_index(s.layer);
            if (li < 0) continue;
            guide.segs.push_back({s.start_um, s.end_um, s.width_um * 0.5,
                                  Shape::capsule(s.start_um, s.end_um, s.width_um * 0.5).bbox(), li, lead_net, -1});
        }
        for (const auto& v : lead_vias) {
            std::vector<int> span;
            for (const auto& l : v.span_layers) {
                int li = board.layer_index(l);
                if (li >= 0) span.push_back(li);
            }
            guide.vias.push_back({v.position_um, v.size_um * 0.5, v.drill_um * 0.5, std::move(span), lead_net, -1});
        }

        const bool follow_ok = route_single_leg_astar(board, intent, r, options, gf, follow_net, follow_src, follow_dst,
                                                      &guide, 0.0, -1, follow_segs, follow_vias, out.expansions, cause);
        if (!follow_ok) {
            // Atomic rollback: discard lead leg as well — never leave an orphan leg!
            ++rollbacks_out;
            out.notes.push_back("lead-and-follow attempt " + std::to_string(attempt + 1) +
                                ": leg '" + follow_net + "': " + cause + "; rolled back lead leg '" + lead_net +
                                "' atomically");
            continue;
        }

        auto& segs_p = cfg.lead_is_p ? lead_segs : follow_segs;
        auto& segs_n = cfg.lead_is_p ? follow_segs : lead_segs;
        auto& vias_p = cfg.lead_is_p ? lead_vias : follow_vias;
        auto& vias_n = cfg.lead_is_p ? follow_vias : lead_vias;

        // Exact final clearance & legality verification.
        std::string verify_err;
        if (!verify_pair_copper_exact(board, intent, r, segs_p, segs_n, vias_p, vias_n, &verify_err)) {
            ++rollbacks_out;
            out.notes.push_back("lead-and-follow attempt " + std::to_string(attempt + 1) +
                                ": exact verification failed (" + verify_err + "); rolled back both legs");
            continue;
        }

        // Each step in the layer sequence gives one pair of vias.
        std::vector<PairedViaRecord> pvs;
        for (std::size_t i = 0; i < lead_vias.size(); ++i) {
            const auto& vp = vias_p[i];
            const auto& vn = vias_n[i];
            const int from = guide.layers[i];
            const int to = guide.layers[i + 1];
            PairedViaRecord rec;
            rec.pos_p_um = vp.position_um;
            rec.pos_n_um = vn.position_um;
            rec.size_um = vp.size_um;
            rec.drill_um = vp.drill_um;
            rec.via_type = vp.via_type;
            rec.from_layer = board.copper_layers[from];
            rec.to_layer = board.copper_layers[to];
            rec.center_spacing_um = norm(vp.position_um - vn.position_um);
            rec.polarity_preserved = true;
            rec.transition_permitted = true;
            board.check_return_path((vp.position_um + vn.position_um) * 0.5, from, to, intent,
                                    options.return_via_max_dist_um, rec.return_path_checked, rec.return_path_ok,
                                    rec.return_path_note);
            pvs.push_back(std::move(rec));
        }

        out.segments_p = std::move(segs_p);
        out.segments_n = std::move(segs_n);
        out.vias_p = std::move(vias_p);
        out.vias_n = std::move(vias_n);
        out.paired_vias = std::move(pvs);
        out.routed = true;
        return true;
    }

    return false;
}

bool route_single_pair_lead_and_follow(const NativeBoardContext& board, const DiffPairIntent& intent,
                                       const PairRoutingRules& r, const DiffPairRouteOptions& options,
                                       RoutedDiffPairResult& out, int& rollbacks_out) {
    const double fine_um = (options.grid_pitch_um > 0.0) ? options.grid_pitch_um : std::clamp(r.half_pitch_um, 100.0, 350.0);
    return search_board_then_windows(board, intent, fine_um, 55000.0, out, [&](const GridFrame& gf) {
        return search_pair_lead_and_follow(board, intent, r, options, gf, out, rollbacks_out);
    });
}

// ---------------------------------------------------------------------------
// Dynamic board state helpers & atomic pair commit / remove
// ---------------------------------------------------------------------------

void commit_pair_to_board(NativeBoardContext& board, int pair_index, const RoutedDiffPairResult& pr) {
    if (!pr.routed) return;
    auto push_segs = [&](const std::vector<KiCadSegment>& segs, const std::string& net) {
        for (const auto& s : segs) {
            int li = board.layer_index(s.layer);
            if (li < 0) continue;
            board.dyn_segs.push_back({s.start_um, s.end_um, s.width_um * 0.5,
                                      Shape::capsule(s.start_um, s.end_um, s.width_um * 0.5).bbox(), li, net,
                                      pair_index});
        }
    };
    auto push_vias = [&](const std::vector<KiCadVia>& vias, const std::string& net) {
        for (const auto& v : vias) {
            std::vector<int> span;
            for (const auto& l : v.span_layers) {
                int li = board.layer_index(l);
                if (li >= 0) span.push_back(li);
            }
            board.dyn_vias.push_back({v.position_um, v.size_um * 0.5, v.drill_um * 0.5, std::move(span), net,
                                      pair_index});
        }
    };
    push_segs(pr.segments_p, pr.net_p);
    push_segs(pr.segments_n, pr.net_n);
    push_vias(pr.vias_p, pr.net_p);
    push_vias(pr.vias_n, pr.net_n);
}

void remove_pair_from_board(NativeBoardContext& board, int pair_index) {
    board.dyn_segs.erase(
        std::remove_if(board.dyn_segs.begin(), board.dyn_segs.end(),
                       [pair_index](const DynamicSeg& s) { return s.pair_index == pair_index; }),
        board.dyn_segs.end());
    board.dyn_vias.erase(
        std::remove_if(board.dyn_vias.begin(), board.dyn_vias.end(),
                       [pair_index](const DynamicVia& v) { return v.pair_index == pair_index; }),
        board.dyn_vias.end());
}

void rebuild_edits_and_text(DiffPairBoardRouteResult& state, const KiCadPcb& original_pcb) {
    state.edits = KiCadEditSet{};
    state.pairs_routed = 0;
    state.pairs_refused = 0;
    for (const auto& pr : state.pairs) {
        if (pr.refused_hard_limit) ++state.pairs_refused;
        if (!pr.routed) continue;
        ++state.pairs_routed;
        for (const auto& s : pr.segments_p) state.edits.add_segments.push_back(s);
        for (const auto& s : pr.segments_n) state.edits.add_segments.push_back(s);
        for (const auto& v : pr.vias_p) state.edits.add_vias.push_back(v);
        for (const auto& v : pr.vias_n) state.edits.add_vias.push_back(v);
    }
    state.all_routed = (state.pairs_requested > 0 && state.pairs_routed == state.pairs_requested);
    state.routed_pcb_text = original_pcb.write_with_edits(state.edits);
}

// ---------------------------------------------------------------------------
// Post-pair escape-trap probe & guard-halo helpers (plan item 1106)
// ---------------------------------------------------------------------------

struct CandidateEscapePad {
    std::string pad_id;
    std::string net_name;
    Vec2 pos;
    Shape shape;
    Box bbox;
    double drill_um = 0.0;
    std::vector<int> layers;
};

struct EscapeTrapProbeResult {
    std::vector<CandidateEscapePad> trapped_pads;
    std::set<int> affected_pairs;
    int expansions = 0;
};

double resolve_base_guard_radius_um(const KiCadDesignRules& eff_rules, const DiffPairRouteOptions& options) {
    if (options.escape_guard_radius_um > kEpsUm) return options.escape_guard_radius_um;
    const double w = eff_rules.board_rules.min_track_width_um.value_or(kKiCadDefaultMinTrackWidthUm);
    const double clr = eff_rules.board_rules.min_clearance_um.value_or(kKiCadDefaultClearanceUm);
    const double via_d = eff_rules.board_rules.min_via_diameter_um.value_or(kKiCadDefaultMinViaDiaUm);
    return std::clamp(std::max(via_d + 2.0 * clr + w, 2.5 * (w + clr)), 500.0, 2500.0);
}

std::vector<int> signal_copper_layers_for_probe(const NativeBoardContext& board, const KiCadPcb& pcb) {
    std::vector<int> sigs;
    for (int i = 0; i < static_cast<int>(board.copper_layers.size()); ++i) {
        const auto* kl = pcb.find_layer(board.copper_layers[static_cast<std::size_t>(i)]);
        if (!kl || kl->kind != KiCadLayerKind::Power) sigs.push_back(i);
    }
    if (sigs.empty()) {
        for (int i = 0; i < static_cast<int>(board.copper_layers.size()); ++i) sigs.push_back(i);
    }
    return sigs;
}

bool static_net_already_connected(const KiCadPcb& pcb, const std::string& net_name) {
    const auto pads = pcb.pads_on_net(net_name);
    if (pads.size() < 2) return true;
    const auto segs = pcb.segments_on_net(net_name);
    const auto arcs = pcb.arcs_on_net(net_name);
    const auto vias = pcb.vias_on_net(net_name);
    if (segs.empty() && arcs.empty() && vias.empty()) return false;

    // Simple deterministic union-find over pads connected by existing static copper.
    constexpr double kTolUm = 10.0;
    const std::size_t n_pads = pads.size();
    std::vector<int> uf(n_pads);
    for (std::size_t i = 0; i < n_pads; ++i) uf[i] = static_cast<int>(i);
    auto find_root = [&](int x) {
        while (uf[static_cast<std::size_t>(x)] != x) {
            uf[static_cast<std::size_t>(x)] = uf[static_cast<std::size_t>(uf[static_cast<std::size_t>(x)])];
            x = uf[static_cast<std::size_t>(x)];
        }
        return x;
    };
    auto unite = [&](int a, int b) {
        a = find_root(a);
        b = find_root(b);
        if (a != b) uf[static_cast<std::size_t>(b)] = a;
    };

    struct Node {
        std::string layer;
        Vec2 pos;
    };
    std::vector<Node> nodes;
    std::vector<std::vector<int>> adj;
    auto intern = [&](const std::string& layer, Vec2 pos) -> int {
        for (std::size_t i = 0; i < nodes.size(); ++i) {
            if (nodes[i].layer == layer && norm(nodes[i].pos - pos) <= kTolUm) return static_cast<int>(i);
        }
        nodes.push_back({layer, pos});
        adj.emplace_back();
        return static_cast<int>(nodes.size() - 1);
    };
    auto link = [&](int u, int v) {
        if (u == v) return;
        adj[static_cast<std::size_t>(u)].push_back(v);
        adj[static_cast<std::size_t>(v)].push_back(u);
    };
    for (const auto* s : segs) link(intern(s->layer, s->start_um), intern(s->layer, s->end_um));
    for (const auto* a : arcs) link(intern(a->layer, a->start_um), intern(a->layer, a->end_um));
    for (const auto* v : vias) {
        std::vector<int> vnodes;
        for (const auto& l : v->span_layers) vnodes.push_back(intern(l, v->position_um));
        for (std::size_t i = 1; i < vnodes.size(); ++i) link(vnodes[0], vnodes[i]);
    }

    std::vector<int> comp(nodes.size(), -1);
    int cid = 0;
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        if (comp[i] >= 0) continue;
        std::vector<int> q{static_cast<int>(i)};
        comp[i] = cid;
        for (std::size_t qi = 0; qi < q.size(); ++qi) {
            const int u = q[qi];
            for (int v : adj[static_cast<std::size_t>(u)]) {
                if (comp[static_cast<std::size_t>(v)] < 0) {
                    comp[static_cast<std::size_t>(v)] = cid;
                    q.push_back(v);
                }
            }
        }
        ++cid;
    }

    std::map<int, int> comp_to_pad;
    for (std::size_t pi = 0; pi < n_pads; ++pi) {
        const Shape psh = pads[pi]->copper_shape_world();
        for (std::size_t ni = 0; ni < nodes.size(); ++ni) {
            if (!pads[pi]->on_layer(nodes[ni].layer)) continue;
            if (dist_point_shape(nodes[ni].pos, psh) <= kTolUm) {
                auto [it, ins] = comp_to_pad.emplace(comp[ni], static_cast<int>(pi));
                if (!ins) unite(it->second, static_cast<int>(pi));
            }
        }
    }
    const int r0 = find_root(0);
    for (std::size_t i = 1; i < n_pads; ++i) {
        if (find_root(static_cast<int>(i)) != r0) return false;
    }
    return true;
}

PairRoutingRules build_probe_rules_for_net(const KiCadDesignRules& eff_rules, const std::string& net_name,
                                           const std::vector<int>& signal_layers,
                                           const DiffPairRouteOptions& options) {
    PairRoutingRules r;
    const double board_min_w = eff_rules.board_rules.min_track_width_um.value_or(kKiCadDefaultMinTrackWidthUm);
    const double board_min_clr = eff_rules.board_rules.min_clearance_um.value_or(kKiCadDefaultClearanceUm);
    double cls_w = board_min_w;
    double cls_clr = board_min_clr;
    double cls_via_dia = eff_rules.board_rules.min_via_diameter_um.value_or(kKiCadDefaultMinViaDiaUm);
    double cls_via_drill = eff_rules.board_rules.min_via_drill_um.value_or(kKiCadDefaultMinViaDrillUm);
    for (const auto& cls_name : eff_rules.net_classes_for_net(net_name)) {
        if (const auto* nc = eff_rules.find_net_class(cls_name)) {
            if (nc->track_width_um && *nc->track_width_um > kEpsUm) cls_w = std::max(cls_w, *nc->track_width_um);
            if (nc->clearance_um && *nc->clearance_um > kEpsUm) cls_clr = std::max(cls_clr, *nc->clearance_um);
            if (nc->via_diameter_um && *nc->via_diameter_um > kEpsUm) {
                cls_via_dia = std::max(cls_via_dia, *nc->via_diameter_um);
            }
            if (nc->via_drill_um && *nc->via_drill_um > kEpsUm) {
                cls_via_drill = std::max(cls_via_drill, *nc->via_drill_um);
            }
        }
    }
    // Allow local neck-down to board_min_w at pad exits during escape probing so wide non-pair
    // nets are not falsely flagged when neckdown can escape cleanly.
    r.width_um = std::min(cls_w, board_min_w);
    r.half_w_um = 0.5 * r.width_um;
    r.clearance_um = cls_clr;
    r.via_drill_um = std::max(cls_via_drill, eff_rules.board_rules.min_via_drill_um.value_or(kKiCadDefaultMinViaDrillUm));
    r.via_drill_r_um = 0.5 * r.via_drill_um;
    r.via_annular_um = eff_rules.board_rules.min_via_annular_width_um.value_or(kKiCadDefaultMinViaAnnularUm);
    r.via_dia_um = std::max({cls_via_dia, eff_rules.board_rules.min_via_diameter_um.value_or(kKiCadDefaultMinViaDiaUm),
                             r.via_drill_um + 2.0 * r.via_annular_um});
    r.via_r_um = 0.5 * r.via_dia_um;
    r.edge_clearance_um = eff_rules.board_rules.min_copper_edge_clearance_um.value_or(kKiCadDefaultMinEdgeClearanceUm);
    r.hole_clearance_um = eff_rules.board_rules.min_hole_clearance_um.value_or(kKiCadDefaultMinHoleClearanceUm);
    r.hole_to_hole_um = eff_rules.board_rules.min_hole_to_hole_um.value_or(kKiCadDefaultMinHoleToHoleUm);
    r.hole_to_hole_other_um = std::max(r.hole_to_hole_um, options.hole_to_hole_other_net_um);
    r.static_margin_um = std::max(0.0, options.static_margin_um);
    r.routed_margin_um = std::max(0.0, options.routed_margin_um);
    r.allowed_layer_indices = signal_layers;
    return r;
}

bool probe_pad_escape_bfs(const NativeBoardContext& board, const CandidateEscapePad& pad,
                          const std::vector<const PadObstacle*>& peer_pads, const PairRoutingRules& pad_r,
                          const std::vector<int>& signal_layers, double probe_radius_um, int max_expansions,
                          bool allow_vias, bool include_dyn, std::set<int>* blocking_pairs_out,
                          int& expansions_out) {
    const double step_um = std::clamp(0.5 * (pad_r.width_um + pad_r.clearance_um), 100.0, 200.0);
    const int half_cells = std::clamp(static_cast<int>(std::ceil(probe_radius_um / step_um)), 4, 24);
    const int side = 2 * half_cells + 1;
    const int n_layers = static_cast<int>(board.copper_layers.size());
    if (n_layers <= 0) return true;

    std::vector<int> all_copper_span;
    all_copper_span.reserve(static_cast<std::size_t>(n_layers));
    for (int i = 0; i < n_layers; ++i) all_copper_span.push_back(i);

    std::vector<std::uint8_t> visited(
        static_cast<std::size_t>(n_layers) * static_cast<std::size_t>(side) * static_cast<std::size_t>(side), 0);
    auto vidx = [&](int l, int gx, int gy) -> std::size_t {
        return (static_cast<std::size_t>(l) * static_cast<std::size_t>(side) +
                static_cast<std::size_t>(gy + half_cells)) *
                   static_cast<std::size_t>(side) +
               static_cast<std::size_t>(gx + half_cells);
    };
    auto to_world = [&](int gx, int gy) -> Vec2 {
        return {pad.pos.x + static_cast<double>(gx) * step_um, pad.pos.y + static_cast<double>(gy) * step_um};
    };

    struct State {
        int l = 0;
        int gx = 0;
        int gy = 0;
    };
    std::vector<State> queue;
    queue.reserve(256);

    for (int l : pad.layers) {
        if (!layer_list_contains(signal_layers, l)) continue;
        visited[vidx(l, 0, 0)] = 1;
        queue.push_back({l, 0, 0});
    }
    if (queue.empty()) return false;

    int local_exp = 0;
    for (std::size_t qi = 0; qi < queue.size() && local_exp < max_expansions; ++qi) {
        const State cur = queue[qi];
        ++local_exp;

        if (std::abs(cur.gx) >= half_cells || std::abs(cur.gy) >= half_cells) {
            expansions_out += local_exp;
            return true;
        }
        const Vec2 p0 = to_world(cur.gx, cur.gy);

        // If another pad of the same net sits within local reach, connecting directly escapes.
        for (const auto* peer : peer_pads) {
            if (!layer_list_contains(peer->layers, cur.l)) continue;
            if (norm(p0 - peer->pos) <= step_um * 1.6) {
                int hit_pair = -1;
                if (board.segment_clear(cur.l, p0, peer->pos, pad_r.half_w_um, pad.net_name, pad_r, nullptr, nullptr,
                                        nullptr, include_dyn, &hit_pair, /*check_guards=*/false)) {
                    expansions_out += local_exp;
                    return true;
                }
                if (include_dyn && blocking_pairs_out && hit_pair >= 0) blocking_pairs_out->insert(hit_pair);
            }
        }

        // 8 deterministic octilinear moves on the current layer.
        for (int nd = 0; nd < 8; ++nd) {
            const int ngx = cur.gx + kDx[nd];
            const int ngy = cur.gy + kDy[nd];
            if (ngx < -half_cells || ngx > half_cells || ngy < -half_cells || ngy > half_cells) continue;
            const std::size_t idx = vidx(cur.l, ngx, ngy);
            if (visited[idx]) continue;
            const Vec2 p1 = to_world(ngx, ngy);
            int hit_pair = -1;
            if (board.segment_clear(cur.l, p0, p1, pad_r.half_w_um, pad.net_name, pad_r, nullptr, nullptr, nullptr,
                                    include_dyn, &hit_pair, /*check_guards=*/false)) {
                visited[idx] = 1;
                queue.push_back({cur.l, ngx, ngy});
            } else if (include_dyn && blocking_pairs_out && hit_pair >= 0) {
                blocking_pairs_out->insert(hit_pair);
            }
        }

        // Off-pad via transitions to other allowed signal layers (no via-in-SMD-pad shortcut).
        if (allow_vias && signal_layers.size() > 1 && pad.drill_um <= kEpsUm &&
            (cur.gx != 0 || cur.gy != 0) &&
            dist_point_shape(p0, pad.shape) + kEpsUm >= pad_r.via_drill_r_um) {
            for (int l2 : signal_layers) {
                if (l2 == cur.l) continue;
                const std::size_t idx = vidx(l2, cur.gx, cur.gy);
                if (visited[idx]) continue;
                int hit_pair = -1;
                if (board.via_clear(p0, all_copper_span, pad_r.via_r_um, pad_r.via_drill_r_um, pad.net_name, pad_r,
                                    nullptr, nullptr, cur.l, l2, include_dyn, &hit_pair, /*check_guards=*/false)) {
                    visited[idx] = 1;
                    queue.push_back({l2, cur.gx, cur.gy});
                } else if (include_dyn && blocking_pairs_out && hit_pair >= 0) {
                    blocking_pairs_out->insert(hit_pair);
                }
            }
        }
    }

    expansions_out += local_exp;
    return false;
}

EscapeTrapProbeResult probe_non_pair_escape_traps(const NativeBoardContext& board, const KiCadPcb& pcb,
                                                  const std::vector<DiffPairIntent>& resolved_intents,
                                                  const KiCadDesignRules& eff_rules,
                                                  const DiffPairRouteOptions& options) {
    EscapeTrapProbeResult out;
    if (board.dyn_segs.empty() && board.dyn_vias.empty()) return out;

    std::set<std::string> pair_nets;
    for (const auto& intent : resolved_intents) {
        pair_nets.insert(intent.net_p);
        pair_nets.insert(intent.net_n);
    }
    std::set<std::string> skip_nets;
    if (options.routing_options) {
        skip_nets.insert(options.routing_options->skip_nets.begin(), options.routing_options->skip_nets.end());
    }

    std::map<std::string, int> net_pad_counts;
    for (const auto& fp : pcb.footprints) {
        for (const auto& pad : fp.pads) {
            if (!pad.net_name.empty()) ++net_pad_counts[pad.net_name];
        }
    }

    // Collect candidate non-pair pads with deterministic stable IDs.
    struct RawPad {
        std::string base_id;
        std::int64_t x_nm = 0;
        std::int64_t y_nm = 0;
        CandidateEscapePad data;
    };
    std::vector<RawPad> raw_pads;
    std::map<std::string, bool> net_connected_cache;

    for (const auto& fp : pcb.footprints) {
        for (const auto& pad : fp.pads) {
            if (pad.net_name.empty()) continue;
            if (pair_nets.count(pad.net_name) || skip_nets.count(pad.net_name)) continue;
            if (net_pad_counts[pad.net_name] < 2) continue;

            auto [it, ins] = net_connected_cache.emplace(pad.net_name, false);
            if (ins) it->second = static_net_already_connected(pcb, pad.net_name);
            if (it->second) continue;

            std::vector<int> lidxs;
            for (const auto& lname : pad.copper_layers) {
                const int li = board.layer_index(lname);
                if (li >= 0) lidxs.push_back(li);
            }
            if (lidxs.empty()) continue;

            CandidateEscapePad cp;
            cp.net_name = pad.net_name;
            cp.pos = pad.position_um;
            cp.shape = pad.copper_shape_world();
            cp.bbox = cp.shape.bbox();
            cp.drill_um = pad.drill_um;
            cp.layers = std::move(lidxs);

            const std::string base = fp.reference + ":" + pad.pad_number;
            raw_pads.push_back({base, static_cast<std::int64_t>(std::llround(pad.position_um.x * 1000.0)),
                                static_cast<std::int64_t>(std::llround(pad.position_um.y * 1000.0)), std::move(cp)});
        }
    }

    std::sort(raw_pads.begin(), raw_pads.end(), [](const RawPad& a, const RawPad& b) {
        if (a.base_id != b.base_id) return a.base_id < b.base_id;
        if (a.x_nm != b.x_nm) return a.x_nm < b.x_nm;
        return a.y_nm < b.y_nm;
    });

    std::vector<CandidateEscapePad> candidates;
    candidates.reserve(raw_pads.size());
    std::map<std::string, int> seen_id_count;
    for (auto& rp : raw_pads) {
        const int occ = ++seen_id_count[rp.base_id];
        rp.data.pad_id = (occ == 1) ? rp.base_id : (rp.base_id + "#" + std::to_string(occ));
        candidates.push_back(std::move(rp.data));
    }

    const double base_radius = resolve_base_guard_radius_um(eff_rules, options);
    const double probe_radius_um = (options.escape_guard_probe_radius_um > kEpsUm)
                                       ? options.escape_guard_probe_radius_um
                                       : std::clamp(std::max(2400.0, 3.0 * base_radius), 2400.0, 4500.0);
    const double adjacency_um = probe_radius_um + 1000.0;
    const int max_exp = std::max(200, options.escape_guard_probe_max_expansions);
    const std::vector<int> signal_layers = signal_copper_layers_for_probe(board, pcb);

    auto pad_adjacent_to_pair_copper = [&](const CandidateEscapePad& cp, std::set<int>& near_pairs) -> bool {
        bool near = false;
        for (const auto& s : board.dyn_segs) {
            if (cp.pos.x + adjacency_um < s.bbox.x0 || cp.pos.x - adjacency_um > s.bbox.x1 ||
                cp.pos.y + adjacency_um < s.bbox.y0 || cp.pos.y - adjacency_um > s.bbox.y1) {
                continue;
            }
            if (dist_point_segment(cp.pos, s.a, s.b) <= adjacency_um + s.half_w) {
                near = true;
                if (s.pair_index >= 0) near_pairs.insert(s.pair_index);
            }
        }
        for (const auto& v : board.dyn_vias) {
            if (norm(cp.pos - v.pos) <= adjacency_um + v.copper_r) {
                near = true;
                if (v.pair_index >= 0) near_pairs.insert(v.pair_index);
            }
        }
        return near;
    };

    for (const auto& cp : candidates) {
        std::set<int> near_pairs;
        if (!pad_adjacent_to_pair_copper(cp, near_pairs)) continue;

        std::vector<const PadObstacle*> peer_pads;
        for (const auto& po : board.pads) {
            if (po.net_name == cp.net_name && norm(po.pos - cp.pos) > 1.0 &&
                norm(po.pos - cp.pos) <= probe_radius_um + 500.0) {
                peer_pads.push_back(&po);
            }
        }

        const PairRoutingRules pad_r = build_probe_rules_for_net(eff_rules, cp.net_name, signal_layers, options);
        std::set<int> blocking_pairs;
        const bool escaped_with_pairs =
            probe_pad_escape_bfs(board, cp, peer_pads, pad_r, signal_layers, probe_radius_um, max_exp,
                                 options.allow_vias, /*include_dyn=*/true, &blocking_pairs, out.expansions);
        if (escaped_with_pairs) continue;

        // Confirm pad was escapable BEFORE pair copper was placed (solely trapped by pairs).
        const bool escaped_before_pairs =
            probe_pad_escape_bfs(board, cp, peer_pads, pad_r, signal_layers, probe_radius_um, max_exp,
                                 options.allow_vias, /*include_dyn=*/false, nullptr, out.expansions);
        if (!escaped_before_pairs) continue;

        out.trapped_pads.push_back(cp);
        if (!blocking_pairs.empty()) {
            out.affected_pairs.insert(blocking_pairs.begin(), blocking_pairs.end());
        } else {
            out.affected_pairs.insert(near_pairs.begin(), near_pairs.end());
        }
    }

    return out;
}

// ---------------------------------------------------------------------------
// Pad-center-to-pad-center + via-barrel reload length-invariance helpers
// ---------------------------------------------------------------------------

double compute_via_barrel_um_for_reload(const KiCadPcb& pcb, std::string_view from_layer,
                                        std::string_view to_layer) {
    if (from_layer == to_layer) return 0.0;
    if (pcb.stackup.has_stackup) {
        const auto* ca = pcb.stackup.find_copper(from_layer);
        const auto* cb = pcb.stackup.find_copper(to_layer);
        if (ca && cb && ca->stackup_index >= 0 && cb->stackup_index >= 0 && ca->thickness_um && cb->thickness_um &&
            *ca->thickness_um > 0.0 && *cb->thickness_um > 0.0) {
            if (ca->stackup_index == cb->stackup_index) return 0.0;
            const int lo = std::min(ca->stackup_index, cb->stackup_index);
            const int hi = std::max(ca->stackup_index, cb->stackup_index);
            double total = 0.5 * (*ca->thickness_um + *cb->thickness_um);
            bool complete = true;
            int die_count = 0;
            for (const auto& d : pcb.stackup.dielectrics) {
                if (d.stackup_index > lo && d.stackup_index < hi) {
                    if (!d.thickness_um || *d.thickness_um <= 0.0) {
                        complete = false;
                        break;
                    }
                    total += *d.thickness_um;
                    ++die_count;
                }
            }
            if (complete && die_count > 0) {
                for (const auto& c : pcb.stackup.copper_layers) {
                    if (c.stackup_index > lo && c.stackup_index < hi) {
                        if (!c.thickness_um || *c.thickness_um <= 0.0) {
                            complete = false;
                            break;
                        }
                        total += *c.thickness_um;
                    }
                }
                if (complete) return total;
            }
        }
    }
    if (pcb.stackup.board_thickness_um && *pcb.stackup.board_thickness_um > 0.0) {
        const auto copper = pcb.copper_layer_names();
        int ia = -1, ib = -1;
        for (int i = 0; i < static_cast<int>(copper.size()); ++i) {
            if (copper[static_cast<std::size_t>(i)] == from_layer) ia = i;
            if (copper[static_cast<std::size_t>(i)] == to_layer) ib = i;
        }
        if (ia >= 0 && ib >= 0 && copper.size() > 1) {
            const double frac =
                static_cast<double>(std::abs(ib - ia)) / static_cast<double>(copper.size() - 1);
            return (*pcb.stackup.board_thickness_um) * frac;
        }
    }
    return 0.0;
}

struct LegPadToPadMeasurement {
    bool connected = false;
    double planar_um = 0.0;
    double via_barrel_um = 0.0;
    double total_um = 0.0;
};

LegPadToPadMeasurement measure_leg_pad_center_and_barrel_um(const KiCadPcb& pcb, const KiCadPad& src_pad,
                                                            const KiCadPad& dst_pad,
                                                            const std::vector<KiCadSegment>& segs,
                                                            const std::vector<KiCadArc>& arcs,
                                                            const std::vector<KiCadVia>& vias) {
    LegPadToPadMeasurement out;
    constexpr double kConnTolUm = 5.0;

    struct SubSeg {
        Vec2 a;
        Vec2 b;
        std::string layer;
        double len_um = 0.0;
    };
    std::vector<SubSeg> subsegs;
    subsegs.reserve(segs.size() + arcs.size() * 4);

    // Split straight segments at segment endpoints, arc endpoints, via positions, and pad centers.
    for (std::size_t i = 0; i < segs.size(); ++i) {
        const auto& s = segs[i];
        const Vec2 d = s.end_um - s.start_um;
        const double len = norm(d);
        if (len <= kEpsUm) continue;
        std::vector<double> cuts = {0.0, 1.0};
        auto maybe_cut = [&](Vec2 p) {
            const double t = dot(p - s.start_um, d) / (len * len);
            if (t <= 1e-6 || t >= 1.0 - 1e-6) return;
            const Vec2 proj = s.start_um + d * t;
            if (norm(p - proj) <= kConnTolUm) cuts.push_back(t);
        };
        for (std::size_t j = 0; j < segs.size(); ++j) {
            if (j == i || segs[j].layer != s.layer) continue;
            maybe_cut(segs[j].start_um);
            maybe_cut(segs[j].end_um);
        }
        for (const auto& a : arcs) {
            if (a.layer != s.layer) continue;
            maybe_cut(a.start_um);
            maybe_cut(a.end_um);
        }
        for (const auto& v : vias) {
            if (v.spans_layer(s.layer)) maybe_cut(v.position_um);
        }
        if (src_pad.on_layer(s.layer)) maybe_cut(src_pad.position_um);
        if (dst_pad.on_layer(s.layer)) maybe_cut(dst_pad.position_um);
        std::sort(cuts.begin(), cuts.end());
        std::vector<double> uniq;
        for (double c : cuts) {
            if (uniq.empty() || c - uniq.back() > 1e-6) uniq.push_back(c);
        }
        for (std::size_t k = 1; k < uniq.size(); ++k) {
            const Vec2 p0 = s.start_um + d * uniq[k - 1];
            const Vec2 p1 = s.start_um + d * uniq[k];
            subsegs.push_back({p0, p1, s.layer, norm(p1 - p0)});
        }
    }
    for (const auto& a : arcs) {
        const auto chords = a.chords(false);
        const double total_arc_len = a.length_um();
        const double chord_len_sum = [&]() {
            double s = 0.0;
            for (const auto& ch : chords) s += norm(ch.end_um - ch.start_um);
            return s;
        }();
        for (const auto& ch : chords) {
            const double seg_l = norm(ch.end_um - ch.start_um);
            const double weighted_l = (chord_len_sum > kEpsUm) ? (total_arc_len * (seg_l / chord_len_sum)) : seg_l;
            subsegs.push_back({ch.start_um, ch.end_um, a.layer, weighted_l});
        }
    }

    struct Vertex {
        std::string layer;
        Vec2 pos;
    };
    std::vector<Vertex> verts;
    verts.push_back({"", src_pad.position_um});  // 0: SOURCE
    verts.push_back({"", dst_pad.position_um});  // 1: LOAD

    auto intern = [&](const std::string& layer, Vec2 pos) -> int {
        for (std::size_t i = 2; i < verts.size(); ++i) {
            if (verts[i].layer == layer && norm(verts[i].pos - pos) <= kConnTolUm) return static_cast<int>(i);
        }
        verts.push_back({layer, pos});
        return static_cast<int>(verts.size() - 1);
    };

    std::vector<std::pair<int, int>> seg_nodes;
    seg_nodes.reserve(subsegs.size());
    for (const auto& ss : subsegs) seg_nodes.emplace_back(intern(ss.layer, ss.a), intern(ss.layer, ss.b));

    std::vector<std::vector<int>> via_nodes(vias.size());
    for (std::size_t vi = 0; vi < vias.size(); ++vi) {
        for (const auto& l : vias[vi].span_layers) via_nodes[vi].push_back(intern(l, vias[vi].position_um));
    }

    struct Edge {
        int to = -1;
        double planar_um = 0.0;
        double barrel_um = 0.0;
        double cost = 0.0;
    };
    std::vector<std::vector<Edge>> adj(verts.size());
    auto add_undir = [&](int u, int v, double planar, double barrel, double cost) {
        if (u == v) return;
        adj[static_cast<std::size_t>(u)].push_back({v, planar, barrel, cost});
        adj[static_cast<std::size_t>(v)].push_back({u, planar, barrel, cost});
    };

    for (std::size_t i = 0; i < subsegs.size(); ++i) {
        add_undir(seg_nodes[i].first, seg_nodes[i].second, subsegs[i].len_um, 0.0, subsegs[i].len_um);
    }

    for (std::size_t vi = 0; vi < vias.size(); ++vi) {
        const auto& v = vias[vi];
        const double attach_r = std::max(kConnTolUm, v.size_um * 0.5);
        const auto& lnodes = via_nodes[vi];
        for (std::size_t a = 0; a < lnodes.size(); ++a) {
            const std::string& la = verts[static_cast<std::size_t>(lnodes[a])].layer;
            for (std::size_t k = 2; k < verts.size(); ++k) {
                if (static_cast<int>(k) != lnodes[a] && verts[k].layer == la &&
                    norm(verts[k].pos - v.position_um) <= attach_r + kEpsUm) {
                    const double d = norm(verts[k].pos - v.position_um);
                    add_undir(lnodes[a], static_cast<int>(k), d, 0.0, d);
                }
            }
            for (std::size_t b = a + 1; b < lnodes.size(); ++b) {
                const std::string& lb = verts[static_cast<std::size_t>(lnodes[b])].layer;
                const double bl = compute_via_barrel_um_for_reload(pcb, la, lb);
                add_undir(lnodes[a], lnodes[b], 0.0, bl, bl + 1e-6);
            }
        }
    }

    const Shape src_shape = src_pad.copper_shape_world();
    const Shape dst_shape = dst_pad.copper_shape_world();
    for (std::size_t k = 2; k < verts.size(); ++k) {
        if (src_pad.on_layer(verts[k].layer) && dist_point_shape(verts[k].pos, src_shape) <= kConnTolUm) {
            const double d = norm(verts[k].pos - src_pad.position_um);
            const double c = (d <= kConnTolUm) ? 0.0 : d;
            adj[0].push_back({static_cast<int>(k), c, 0.0, c});
        }
        if (dst_pad.on_layer(verts[k].layer) && dist_point_shape(verts[k].pos, dst_shape) <= kConnTolUm) {
            const double d = norm(verts[k].pos - dst_pad.position_um);
            const double c = (d <= kConnTolUm) ? 0.0 : d;
            adj[k].push_back({1, c, 0.0, c});
        }
    }

    const std::size_t N = verts.size();
    std::vector<double> dist(N, std::numeric_limits<double>::infinity());
    std::vector<int> prev_node(N, -1);
    std::vector<Edge> prev_edge(N);
    using QItem = std::tuple<double, int, int>;
    std::priority_queue<QItem, std::vector<QItem>, std::greater<QItem>> pq;
    dist[0] = 0.0;
    pq.push({0.0, 0, 0});

    while (!pq.empty()) {
        auto [d, hops, u] = pq.top();
        pq.pop();
        if (d > dist[static_cast<std::size_t>(u)] + 1e-9) continue;
        if (u == 1) break;
        for (const auto& e : adj[static_cast<std::size_t>(u)]) {
            const double nd = d + e.cost;
            if (nd + 1e-9 < dist[static_cast<std::size_t>(e.to)]) {
                dist[static_cast<std::size_t>(e.to)] = nd;
                prev_node[static_cast<std::size_t>(e.to)] = u;
                prev_edge[static_cast<std::size_t>(e.to)] = e;
                pq.push({nd, hops + 1, e.to});
            }
        }
    }

    if (!std::isfinite(dist[1])) return out;

    out.connected = true;
    for (int cur = 1; cur != 0; cur = prev_node[static_cast<std::size_t>(cur)]) {
        const Edge& e = prev_edge[static_cast<std::size_t>(cur)];
        out.planar_um += e.planar_um;
        out.via_barrel_um += e.barrel_um;
    }
    out.total_um = out.planar_um + out.via_barrel_um;
    return out;
}

DiffPairReloadLengthPair compare_pair_reload_lengths(
    const KiCadPcb& before_pcb, const KiCadPcb& after_pcb, const DiffPairIntent& raw_intent,
    const std::vector<KiCadSegment>* extra_segs_p, const std::vector<KiCadSegment>* extra_segs_n,
    const std::vector<KiCadVia>* extra_vias_p, const std::vector<KiCadVia>* extra_vias_n,
    double tolerance_um) {
    DiffPairReloadLengthPair entry;
    entry.pair_name = raw_intent.name;
    entry.net_p = raw_intent.net_p;
    entry.net_n = raw_intent.net_n;

    DiffPairIntent before_intent = raw_intent;
    DiffPairIntent after_intent = raw_intent;
    std::vector<std::string> ep_errs;
    if (!resolve_pair_endpoints(before_pcb, before_intent, &ep_errs) || !before_intent.source_p ||
        !before_intent.load_p || !before_intent.source_n || !before_intent.load_n) {
        entry.error = ep_errs.empty() ? "unresolved pair endpoints before save" : ep_errs.front();
        return entry;
    }
    ep_errs.clear();
    if (!resolve_pair_endpoints(after_pcb, after_intent, &ep_errs) || !after_intent.source_p ||
        !after_intent.load_p || !after_intent.source_n || !after_intent.load_n) {
        entry.error = ep_errs.empty() ? "unresolved pair endpoints after reload" : ep_errs.front();
        return entry;
    }

    const KiCadPad* sp_b = before_pcb.find_pad(before_intent.source_p->footprint_ref, before_intent.source_p->pad_number);
    const KiCadPad* dp_b = before_pcb.find_pad(before_intent.load_p->footprint_ref, before_intent.load_p->pad_number);
    const KiCadPad* sn_b = before_pcb.find_pad(before_intent.source_n->footprint_ref, before_intent.source_n->pad_number);
    const KiCadPad* dn_b = before_pcb.find_pad(before_intent.load_n->footprint_ref, before_intent.load_n->pad_number);
    const KiCadPad* sp_a = after_pcb.find_pad(after_intent.source_p->footprint_ref, after_intent.source_p->pad_number);
    const KiCadPad* dp_a = after_pcb.find_pad(after_intent.load_p->footprint_ref, after_intent.load_p->pad_number);
    const KiCadPad* sn_a = after_pcb.find_pad(after_intent.source_n->footprint_ref, after_intent.source_n->pad_number);
    const KiCadPad* dn_a = after_pcb.find_pad(after_intent.load_n->footprint_ref, after_intent.load_n->pad_number);
    if (!sp_b || !dp_b || !sn_b || !dn_b || !sp_a || !dp_a || !sn_a || !dn_a) {
        entry.error = "missing source or load pad geometry on board";
        return entry;
    }

    auto collect_copper = [](const KiCadPcb& pcb, const std::string& net,
                             const std::vector<KiCadSegment>* extra_segs,
                             const std::vector<KiCadVia>* extra_vias,
                             std::vector<KiCadSegment>& segs, std::vector<KiCadArc>& arcs,
                             std::vector<KiCadVia>& vias) {
        for (const auto* s : pcb.segments_on_net(net)) segs.push_back(*s);
        if (extra_segs) segs.insert(segs.end(), extra_segs->begin(), extra_segs->end());
        for (const auto* a : pcb.arcs_on_net(net)) arcs.push_back(*a);
        for (const auto* v : pcb.vias_on_net(net)) vias.push_back(*v);
        if (extra_vias) vias.insert(vias.end(), extra_vias->begin(), extra_vias->end());
    };

    std::vector<KiCadSegment> sp_segs_b, sn_segs_b, sp_segs_a, sn_segs_a;
    std::vector<KiCadArc> sp_arcs_b, sn_arcs_b, sp_arcs_a, sn_arcs_a;
    std::vector<KiCadVia> sp_vias_b, sn_vias_b, sp_vias_a, sn_vias_a;
    collect_copper(before_pcb, raw_intent.net_p, extra_segs_p, extra_vias_p, sp_segs_b, sp_arcs_b, sp_vias_b);
    collect_copper(before_pcb, raw_intent.net_n, extra_segs_n, extra_vias_n, sn_segs_b, sn_arcs_b, sn_vias_b);
    collect_copper(after_pcb, raw_intent.net_p, nullptr, nullptr, sp_segs_a, sp_arcs_a, sp_vias_a);
    collect_copper(after_pcb, raw_intent.net_n, nullptr, nullptr, sn_segs_a, sn_arcs_a, sn_vias_a);

    const auto mp_b = measure_leg_pad_center_and_barrel_um(before_pcb, *sp_b, *dp_b, sp_segs_b, sp_arcs_b, sp_vias_b);
    const auto mn_b = measure_leg_pad_center_and_barrel_um(before_pcb, *sn_b, *dn_b, sn_segs_b, sn_arcs_b, sn_vias_b);
    const auto mp_a = measure_leg_pad_center_and_barrel_um(after_pcb, *sp_a, *dp_a, sp_segs_a, sp_arcs_a, sp_vias_a);
    const auto mn_a = measure_leg_pad_center_and_barrel_um(after_pcb, *sn_a, *dn_a, sn_segs_a, sn_arcs_a, sn_vias_a);

    entry.endpoints_connected_before = mp_b.connected && mn_b.connected;
    entry.endpoints_connected_after = mp_a.connected && mn_a.connected;
    entry.in_memory_leg_p_um = mp_b.total_um;
    entry.reloaded_leg_p_um = mp_a.total_um;
    entry.delta_leg_p_um = std::abs(mp_a.total_um - mp_b.total_um);
    entry.in_memory_leg_n_um = mn_b.total_um;
    entry.reloaded_leg_n_um = mn_a.total_um;
    entry.delta_leg_n_um = std::abs(mn_a.total_um - mn_b.total_um);
    entry.in_memory_via_barrel_p_um = mp_b.via_barrel_um;
    entry.reloaded_via_barrel_p_um = mp_a.via_barrel_um;
    entry.in_memory_via_barrel_n_um = mn_b.via_barrel_um;
    entry.reloaded_via_barrel_n_um = mn_a.via_barrel_um;
    entry.in_memory_skew_um = mp_b.total_um - mn_b.total_um;
    entry.reloaded_skew_um = mp_a.total_um - mn_a.total_um;
    entry.delta_skew_um = std::abs(entry.reloaded_skew_um - entry.in_memory_skew_um);
    entry.max_delta_um = std::max({entry.delta_leg_p_um, entry.delta_leg_n_um, entry.delta_skew_um});

    if (!entry.endpoints_connected_before || !entry.endpoints_connected_after) {
        entry.ok = false;
        entry.error = "pair endpoints disconnected before or after reload";
    } else if (entry.max_delta_um >= tolerance_um) {
        entry.ok = false;
        entry.error = "reload length drift " + format_um_clean(entry.max_delta_um) + " um >= tolerance " +
                      format_um_clean(tolerance_um) + " um";
    } else {
        entry.ok = true;
    }
    return entry;
}

}  // namespace

// ---------------------------------------------------------------------------
// Public API implementations
// ---------------------------------------------------------------------------

CoupledPairMetrics measure_coupled_pair_metrics(const KiCadPcb& pcb, const DiffPairIntent& intent,
                                                double target_gap_um, const KiCadDesignRules* rules,
                                                const DiffPairRouteOptions& options) {
    CoupledPairMetrics m;
    m.pair_name = intent.name;
    m.net_p = intent.net_p;
    m.net_n = intent.net_n;
    m.target_gap_um = target_gap_um;
    m.gap_tolerance_um = options.gap_tolerance_um;

    const RoutedPairView view = inspect_routed_diff_pair(pcb, intent, rules);
    m.endpoints_connected = view.geometry_complete;
    if (view.resolved_rules) {
        m.target_width_um = view.resolved_rules->effective_width_um;
        if (m.target_gap_um <= kEpsUm) m.target_gap_um = view.resolved_rules->effective_gap_um;
    } else if (!view.leg_p.spans.empty()) {
        m.target_width_um = view.leg_p.spans.front().width_um;
    }

    m.leg_p_length_um = view.leg_p.copper_length_um;
    m.leg_n_length_um = view.leg_n.copper_length_um;
    m.signed_skew_um = m.leg_p_length_um - m.leg_n_length_um;
    m.abs_skew_um = std::abs(m.signed_skew_um);
    m.return_path_gap_count =
        static_cast<int>(view.leg_p.reference_gaps.size() + view.leg_n.reference_gaps.size());
    for (const auto& rv : view.rule_violations) m.violations.push_back(rv);

    // Parallelism & gap sampling matching Waffle's independent native-copper check.
    const double cos_ang = std::cos(options.angle_tolerance_deg * (kPi / 180.0));
    const double step_um = std::max(5.0, options.sample_step_um);
    double min_edge_gap = std::numeric_limits<double>::infinity();
    double coupled_gap_weighted_sum = 0.0;
    double coupled_gap_weight_total = 0.0;

    auto measure_leg_against = [&](const RoutedPairLeg& leg, const RoutedPairLeg& mate, double& parallel_len,
                                   double& longest_uncoupled) {
        parallel_len = 0.0;
        longest_uncoupled = 0.0;
        double cur_uncoupled = 0.0;

        for (const auto& sp : leg.spans) {
            if (sp.length_um <= kEpsUm) continue;
            const Vec2 t_sp = (sp.end_um - sp.start_um) * (1.0 / norm(sp.end_um - sp.start_um));
            const int n_samples = std::max(1, static_cast<int>(std::ceil(sp.length_um / step_um)));
            const double ds = sp.length_um / n_samples;

            for (int i = 0; i < n_samples; ++i) {
                const double frac = (static_cast<double>(i) + 0.5) / n_samples;
                const Vec2 pt = sp.start_um + (sp.end_um - sp.start_um) * frac;

                bool coupled = false;
                double best_coupled_gap = 0.0;
                double best_err = std::numeric_limits<double>::infinity();

                for (const auto& msp : mate.spans) {
                    if (msp.layer != sp.layer || msp.length_um <= kEpsUm) continue;
                    const Vec2 md = msp.end_um - msp.start_um;
                    const Vec2 t_m = md * (1.0 / norm(md));
                    if (std::abs(dot(t_sp, t_m)) < cos_ang) continue;

                    const double u = dot(pt - msp.start_um, md) / dot(md, md);
                    if (u < -1e-6 || u > 1.0 + 1e-6) continue;
                    const Vec2 proj = msp.start_um + md * std::clamp(u, 0.0, 1.0);
                    const double edge_gap = norm(pt - proj) - 0.5 * (sp.width_um + msp.width_um);
                    if (edge_gap < min_edge_gap) min_edge_gap = edge_gap;

                    const double err = std::abs(edge_gap - m.target_gap_um);
                    if (err <= options.gap_tolerance_um + kEpsUm && err < best_err) {
                        best_err = err;
                        best_coupled_gap = edge_gap;
                        coupled = true;
                    }
                }

                if (coupled) {
                    parallel_len += ds;
                    coupled_gap_weighted_sum += best_coupled_gap * ds;
                    coupled_gap_weight_total += ds;
                    cur_uncoupled = 0.0;
                } else {
                    cur_uncoupled += ds;
                    if (cur_uncoupled > longest_uncoupled) longest_uncoupled = cur_uncoupled;
                }
            }
        }
    };

    if (m.endpoints_connected) {
        measure_leg_against(view.leg_p, view.leg_n, m.leg_p_parallel_length_um, m.leg_p_longest_uncoupled_um);
        measure_leg_against(view.leg_n, view.leg_p, m.leg_n_parallel_length_um, m.leg_n_longest_uncoupled_um);
        const std::optional<double> trunk_w =
            intent.trunk_limits.active()
                ? (intent.trunk_limits.trunk_width_um ? intent.trunk_limits.trunk_width_um
                                                      : std::optional<double>(m.target_width_um))
                : std::nullopt;
        m.length_by_width_layer = summarize_pair_length_by_width_layer(pcb, view, trunk_w);
        if (intent.trunk_limits.active()) {
            DiffPairInspectOptions iopt;
            iopt.gap_tolerance_um = options.gap_tolerance_um;
            iopt.angle_tolerance_deg = options.angle_tolerance_deg;
            iopt.return_via_max_distance_um = options.return_via_max_dist_um;
            const DiffPairInspectReport irep = inspect_diff_pair(pcb, intent, rules, iopt);
            m.leg_p_narrow_length_um = irep.leg_p_narrow_length_um;
            m.leg_n_narrow_length_um = irep.leg_n_narrow_length_um;
            m.leg_p_narrow_share = irep.leg_p_narrow_share;
            m.leg_n_narrow_share = irep.leg_n_narrow_share;
            m.combined_narrow_share = irep.combined_narrow_share;
            m.max_breakout_distance_um = irep.max_breakout_distance_um;
            m.max_narrow_leg_length_um = irep.max_narrow_leg_length_um;
            for (const auto& f : irep.findings) {
                if (f.check == "trunk_and_breakout") m.violations.push_back(f.summary);
            }
        }
    }

    m.leg_p_parallel_fraction =
        (m.leg_p_length_um > kEpsUm) ? (m.leg_p_parallel_length_um / m.leg_p_length_um) : 0.0;
    m.leg_n_parallel_fraction =
        (m.leg_n_length_um > kEpsUm) ? (m.leg_n_parallel_length_um / m.leg_n_length_um) : 0.0;
    const double total_len = m.leg_p_length_um + m.leg_n_length_um;
    m.combined_parallel_fraction =
        (total_len > kEpsUm) ? ((m.leg_p_parallel_length_um + m.leg_n_parallel_length_um) / total_len) : 0.0;
    m.max_longest_uncoupled_um = std::max(m.leg_p_longest_uncoupled_um, m.leg_n_longest_uncoupled_um);
    if (std::isfinite(min_edge_gap)) m.min_edge_gap_um = min_edge_gap;
    if (coupled_gap_weight_total > kEpsUm) {
        m.mean_coupled_edge_gap_um = coupled_gap_weighted_sum / coupled_gap_weight_total;
    }

    // Polarity preservation: both legs connect their own source->load AND never cross on any layer.
    bool crossed = false;
    for (const auto& sp : view.leg_p.spans) {
        for (const auto& sn : view.leg_n.spans) {
            if (sp.layer != sn.layer) continue;
            if (segments_intersect(sp.start_um, sp.end_um, sn.start_um, sn.end_um)) {
                crossed = true;
                m.violations.push_back("P and N legs intersect on layer " + sp.layer);
                break;
            }
        }
        if (crossed) break;
    }
    m.polarity_preserved = m.endpoints_connected && !crossed;

    // Via transition accounting.
    m.leg_p_via_count = static_cast<int>(view.leg_p.vias.size());
    m.leg_n_via_count = static_cast<int>(view.leg_n.vias.size());
    m.all_via_transitions_permitted = true;
    for (const auto& v : view.leg_p.vias) {
        if (!v.transition_permitted) {
            m.all_via_transitions_permitted = false;
            m.violations.push_back("leg P unpermitted via transition: " + v.transition_note);
        }
    }
    for (const auto& v : view.leg_n.vias) {
        if (!v.transition_permitted) {
            m.all_via_transitions_permitted = false;
            m.violations.push_back("leg N unpermitted via transition: " + v.transition_note);
        }
    }

    std::vector<bool> matched_n(view.leg_n.vias.size(), false);
    int paired = 0;
    for (const auto& vp : view.leg_p.vias) {
        int best_j = -1;
        double best_d = 3500.0;
        for (std::size_t j = 0; j < view.leg_n.vias.size(); ++j) {
            if (matched_n[j]) continue;
            const auto& vn = view.leg_n.vias[j];
            const bool same_layers = (vp.from_layer == vn.from_layer && vp.to_layer == vn.to_layer) ||
                                     (vp.from_layer == vn.to_layer && vp.to_layer == vn.from_layer);
            if (!same_layers) continue;
            const double d = norm(vp.position_um - vn.position_um);
            if (d < best_d) {
                best_d = d;
                best_j = static_cast<int>(j);
            }
        }
        if (best_j >= 0) {
            matched_n[static_cast<std::size_t>(best_j)] = true;
            ++paired;
        }
    }
    m.paired_via_transitions = paired;
    m.unpaired_via_count = (m.leg_p_via_count - paired) + (m.leg_n_via_count - paired);

    // Delay skew when stackup & dielectric inputs are complete (shared 3D Z-stack model).
    if (view.electrical_model_ready) {
        const StackupDelayModel delay_model = StackupDelayModel::build(pcb);
        auto leg_delay_ps = [&](const RoutedPairLeg& leg) -> std::optional<double> {
            if (delay_model.used_fallback) return std::nullopt;
            double total_ps = 0.0;
            if (leg.source_pad && leg.source_pad->package_delay_ps) total_ps += *leg.source_pad->package_delay_ps;
            if (leg.load_pad && leg.load_pad->package_delay_ps) total_ps += *leg.load_pad->package_delay_ps;
            for (const auto& sp : leg.spans) {
                const int lidx = delay_model.layer_index(sp.layer);
                if (lidx < 0) return std::nullopt;
                total_ps += sp.length_um * delay_model.track_ps_per_um(lidx, sp.width_um);
            }
            for (const auto& vt : leg.vias) {
                if (vt.from_layer != vt.to_layer) {
                    const auto [vlen, vps] = delay_model.via_span_len_um_and_delay_ps(vt.from_layer, vt.to_layer);
                    (void)vlen;
                    total_ps += vps;
                }
            }
            return total_ps;
        };
        const auto dp = leg_delay_ps(view.leg_p);
        const auto dn = leg_delay_ps(view.leg_n);
        if (dp && dn) {
            m.signed_delay_skew_ps = *dp - *dn;
        } else {
            m.delay_unavailable_reason = "incomplete dielectric or via barrel data for delay model";
        }
    } else if (!view.refusal_reasons.empty()) {
        m.delay_unavailable_reason = view.refusal_reasons.front();
    } else {
        m.delay_unavailable_reason = "electrical model inputs unavailable";
    }

    return m;
}

bool check_pair_atomicity_invariant(const KiCadPcb& pcb, const std::vector<DiffPairIntent>& intents,
                                    std::vector<std::string>* violations) {
    bool ok = true;
    for (const auto& intent : intents) {
        const bool has_p = !pcb.segments_on_net(intent.net_p).empty() || !pcb.arcs_on_net(intent.net_p).empty() ||
                           !pcb.vias_on_net(intent.net_p).empty();
        const bool has_n = !pcb.segments_on_net(intent.net_n).empty() || !pcb.arcs_on_net(intent.net_n).empty() ||
                           !pcb.vias_on_net(intent.net_n).empty();
        if (has_p != has_n) {
            ok = false;
            if (violations) {
                violations->push_back("pair '" + intent.name + "' violates atomicity invariant: net '" +
                                      (has_p ? intent.net_p : intent.net_n) + "' has copper while mate '" +
                                      (has_p ? intent.net_n : intent.net_p) + "' has none");
            }
        }
    }
    return ok;
}

bool atomic_rip_up_pair_by_net(DiffPairBoardRouteResult& state, const KiCadPcb& original_pcb,
                               std::string_view net_name) {
    for (auto& pr : state.pairs) {
        if (pr.net_p == net_name || pr.net_n == net_name) {
            if (!pr.routed || pr.locked) return false;
            pr.segments_p.clear();
            pr.segments_n.clear();
            pr.vias_p.clear();
            pr.vias_n.clear();
            pr.paired_vias.clear();
            pr.routed = false;
            pr.metrics = CoupledPairMetrics{};
            pr.metrics.pair_name = pr.pair_name;
            pr.metrics.net_p = pr.net_p;
            pr.metrics.net_n = pr.net_n;
            ++pr.ripup_count;
            ++state.total_atomic_ripups;
            rebuild_edits_and_text(state, original_pcb);
            return true;
        }
    }
    return false;
}

bool zone_fill_is_fixed(const KiCadPcb& pcb, const KiCadZone& zone) {
    if (zone.outline_um.size() < 3 || zone.name == "$teardrop_padvia$") return true;
    const auto* attr = zone.top_level_index < pcb.root.items.size()
                           ? pcb.root.items[zone.top_level_index].find("attr") : nullptr;
    return attr && attr->find("teardrop");
}

DiffPairBoardRouteResult route_diff_pairs(const KiCadPcb& pcb, const std::vector<DiffPairIntent>& intents,
                                          const KiCadDesignRules& rules,
                                          const DiffPairRouteOptions& options) {
    DiffPairBoardRouteResult result;
    result.strategy = options.strategy;
    result.pairs_requested = static_cast<int>(intents.size());
    result.pairs.resize(intents.size());

    NativeBoardContext board(pcb);
    if (options.routing_board && options.routing_options)
        board.add_dsn_keepouts(*options.routing_board, *options.routing_options);
    result.notes = board.outline_notes;
    std::vector<DiffPairIntent> resolved_intents = intents;
    std::vector<PairRoutingRules> pair_rules(intents.size());
    std::vector<bool> valid_for_search(intents.size(), false);
    std::vector<std::vector<DiffPairIntent>> hops(intents.size());

    // Phase 1: Pre-validate endpoints and hard rule floors before proposing any copper.
    for (std::size_t i = 0; i < intents.size(); ++i) {
        valid_for_search[i] =
            prepare_pair_rules_and_validate(board, resolved_intents[i], rules, options, pair_rules[i], result.pairs[i]);
        if (valid_for_search[i] && !resolved_intents[i].between.empty()) {
            valid_for_search[i] = make_hops(pcb, resolved_intents[i], hops[i], result.pairs[i].refusal_reasons);
            result.pairs[i].refused_hard_limit = !valid_for_search[i];
        } else if (valid_for_search[i] && options.route_fly_by && !extract_fly_by(pcb, resolved_intents[i], hops[i])) {
            valid_for_search[i] = false;
            result.pairs[i].refused_hard_limit = true;
            result.pairs[i].refusal_reasons.push_back("The fly-by route requires one pad pair per footprint in a unique order.");
        }
    }

    const KiCadDesignRules eff_rules_for_check = apply_kicad_defaults_if_needed(rules, options.use_kicad_default_floors);

    auto verify_trunk_and_leg_limits = [&](std::size_t idx, const RoutedDiffPairResult& cand,
                                           std::vector<std::string>& failure_msgs) -> bool {
        const auto& intent = resolved_intents[idx];
        const auto& pr = pair_rules[idx];
        const bool crossed = std::any_of(cand.paired_vias.begin(), cand.paired_vias.end(),
                                         [](const auto& v) { return v.staggered_crossover; });
        if (!crossed && !pr.trunk_limits_active && !intent.budgets.uncoupled_length_limit_um) return true;
        KiCadEditSet cand_edits;
        for (const auto& s : cand.segments_p) cand_edits.add_segments.push_back(s);
        for (const auto& s : cand.segments_n) cand_edits.add_segments.push_back(s);
        for (const auto& v : cand.vias_p) cand_edits.add_vias.push_back(v);
        for (const auto& v : cand.vias_n) cand_edits.add_vias.push_back(v);
        const KiCadPcb cand_pcb = read_kicad_pcb(pcb.write_with_edits(cand_edits));
        DiffPairInspectOptions iopt;
        iopt.gap_tolerance_um = options.gap_tolerance_um;
        iopt.angle_tolerance_deg = options.angle_tolerance_deg;
        iopt.return_via_max_distance_um = options.return_via_max_dist_um;
        const DiffPairInspectReport irep = inspect_diff_pair(cand_pcb, intent, &eff_rules_for_check, iopt);
        bool ok = true;
        if (crossed) {
            const auto& limits = intent.budgets;
            if (irep.check_connectivity.status != CheckStatus::Pass ||
                irep.check_reference_copper.status != CheckStatus::Pass || irep.check_return_vias.status != CheckStatus::Pass)
                failure_msgs.push_back("The crossover lacks connectivity or return copper.");
            // Parallel spans can hide an asynchronous via event from the sampled profile.
            // Match the two actual stations, even when N changes layers first.
            auto station = [&](Vec2 pos, const char* leg) {
                for (const auto& t : irep.layer_transitions)
                    if (t.leg == leg && norm(t.position_um - pos) < 0.01) return t.distance_from_source_um;
                return std::numeric_limits<double>::infinity();
            };
            double peak = irep.peak_local_length_mismatch.abs_value;
            for (const auto& pair : cand.paired_vias) {
                if (!pair.staggered_crossover) continue;
                const double p = station(pair.pos_p_um, "P") + irep.leg_p.source_package_length_um;
                const double n = station(pair.pos_n_um, "N") + irep.leg_n.source_package_length_um;
                if (!std::isfinite(p) || !std::isfinite(n))
                    failure_msgs.push_back("Cannot verify both staggered vias.");
                peak = std::max(peak, std::abs(p - n));
            }
            if (limits.skew_limit_um && (irep.check_length_skew.status != CheckStatus::Pass ||
                                         peak > *limits.skew_limit_um + kEpsUm))
                failure_msgs.push_back("The crossover exceeds the local or final length skew limit.");
            if (limits.skew_limit_ps && (irep.check_delay_skew.status != CheckStatus::Pass ||
                                         irep.peak_local_delay_skew.abs_value > *limits.skew_limit_ps + 1e-9))
                failure_msgs.push_back("Cannot verify the crossover within the local and final delay skew limit.");
            ok = failure_msgs.empty();
        }
        if (pr.trunk_limits_active && irep.check_trunk_and_breakout.status == CheckStatus::Fail) {
            ok = false;
            for (const auto& f : irep.findings) {
                if (f.check == "trunk_and_breakout") failure_msgs.push_back(f.summary);
            }
            if (failure_msgs.empty()) failure_msgs.push_back(irep.check_trunk_and_breakout.summary);
        }
        if (intent.budgets.uncoupled_length_limit_um &&
            (irep.check_uncoupled_length.status == CheckStatus::Fail ||
             (crossed && irep.check_uncoupled_length.status != CheckStatus::Pass))) {
            ok = false;
            for (const auto& f : irep.findings) {
                if (f.check == "uncoupled_length") failure_msgs.push_back(f.summary);
            }
            if (failure_msgs.empty()) failure_msgs.push_back(irep.check_uncoupled_length.summary);
        }
        return ok;
    };

    auto attempt_route_with_rules = [&](std::size_t idx, const PairRoutingRules& active_rules,
                                        RoutedDiffPairResult& target) -> bool {
        target.segments_p.clear();
        target.segments_n.clear();
        target.vias_p.clear();
        target.vias_n.clear();
        target.paired_vias.clear();
        target.routed = false;
        auto route_hop = [&](const DiffPairIntent& hop, RoutedDiffPairResult& part) {
            if (options.strategy == DiffPairStrategy::Joint) {
                ++part.attempts;
                return route_single_pair_joint(board, hop, active_rules, options, part);
            }
            return route_single_pair_lead_and_follow(board, hop, active_rules, options, part, result.total_rollbacks);
        };
        if (hops[idx].size() < 2) return route_hop(resolved_intents[idx], target);

        // Reserve each hop for the next search. Commit both legs only after the last hop.
        RoutedDiffPairResult chain;
        for (const auto& hop : hops[idx]) {
            RoutedDiffPairResult part;
            part.net_p = hop.net_p;
            part.net_n = hop.net_n;
            const bool ok = route_hop(hop, part);
            target.expansions += part.expansions;
            target.attempts += part.attempts;
            target.notes.insert(target.notes.end(), part.notes.begin(), part.notes.end());
            target.refusal_reasons.insert(target.refusal_reasons.end(), part.refusal_reasons.begin(),
                                          part.refusal_reasons.end());
            if (!ok) {
                if (!target.notes.empty())
                    target.notes.back() += " (from " + hop.source_p->footprint_ref + " to " + hop.load_p->footprint_ref + ")";
                remove_pair_from_board(board, static_cast<int>(idx));
                ++result.total_rollbacks;
                return false;
            }
            commit_pair_to_board(board, static_cast<int>(idx), part);
            auto append = [](auto& dst, const auto& src) { dst.insert(dst.end(), src.begin(), src.end()); };
            append(chain.segments_p, part.segments_p);
            append(chain.segments_n, part.segments_n);
            append(chain.vias_p, part.vias_p);
            append(chain.vias_n, part.vias_n);
            append(chain.paired_vias, part.paired_vias);
        }
        remove_pair_from_board(board, static_cast<int>(idx));
        target.segments_p = std::move(chain.segments_p);
        target.segments_n = std::move(chain.segments_n);
        target.vias_p = std::move(chain.vias_p);
        target.vias_n = std::move(chain.vias_n);
        target.paired_vias = std::move(chain.paired_vias);
        target.routed = true;
        return true;
    };

    auto attempt_route_one = [&](std::size_t idx, RoutedDiffPairResult& target) -> bool {
        if (!attempt_route_with_rules(idx, pair_rules[idx], target)) return false;
        std::vector<std::string> limit_errs;
        if (verify_trunk_and_leg_limits(idx, target, limit_errs)) return true;

        // If narrow legs were used and caused a trunk/breakout/share/uncoupled violation, retry once at strict
        // trunk width to see if a pure-trunk route satisfies every limit.
        const bool used_narrow = std::any_of(target.segments_p.begin(), target.segments_p.end(),
                                             [&](const KiCadSegment& s) {
                                                 return s.width_um < pair_rules[idx].width_um - 0.5;
                                             }) ||
                                 std::any_of(target.segments_n.begin(), target.segments_n.end(),
                                             [&](const KiCadSegment& s) {
                                                 return s.width_um < pair_rules[idx].width_um - 0.5;
                                             });
        if (used_narrow && pair_rules[idx].trunk_limits_active) {
            PairRoutingRules strict_rules = pair_rules[idx];
            strict_rules.breakout_width_um = strict_rules.width_um;
            strict_rules.half_breakout_w_um = strict_rules.half_w_um;
            strict_rules.any_narrow_allowance = false;
            RoutedDiffPairResult retry = target;
            retry.refusal_reasons.clear();
            if (attempt_route_with_rules(idx, strict_rules, retry)) {
                std::vector<std::string> retry_errs;
                if (verify_trunk_and_leg_limits(idx, retry, retry_errs)) {
                    target = std::move(retry);
                    return true;
                }
            } else {
                target.expansions = retry.expansions;
                target.attempts = retry.attempts;
            }
        }

        target.segments_p.clear();
        target.segments_n.clear();
        target.vias_p.clear();
        target.vias_n.clear();
        target.paired_vias.clear();
        target.routed = false;
        for (const auto& e : limit_errs) target.refusal_reasons.push_back(e);
        ++result.total_rollbacks;
        return false;
    };

    // Phase 2: Route each valid pair in deterministic order; if blocked by an earlier unlocked pair,
    // perform atomic pair rip-up (removing BOTH legs of the blocker), route the blocked pair first,
    // and re-route the ripped pair preserving coupled geometry — or roll back atomically.
    for (std::size_t i = 0; i < intents.size(); ++i) {
        if (!valid_for_search[i]) continue;
        if (attempt_route_one(i, result.pairs[i])) {
            commit_pair_to_board(board, static_cast<int>(i), result.pairs[i]);
            continue;
        }

        // Atomic rip-up repair over earlier unlocked routed pairs (deterministic order).
        bool repaired = false;
        int repair_tries = 0;
        for (std::size_t b = 0; b < i && repair_tries < options.max_repair_attempts && !repaired; ++b) {
            if (!result.pairs[b].routed || result.pairs[b].locked) continue;
            ++repair_tries;

            // Snapshot blocker `b` for atomic rollback if repair does not improve routed count.
            const RoutedDiffPairResult saved_b = result.pairs[b];
            remove_pair_from_board(board, static_cast<int>(b));
            ++result.pairs[b].ripup_count;
            ++result.total_atomic_ripups;

            RoutedDiffPairResult trial_i = result.pairs[i];
            if (attempt_route_one(i, trial_i)) {
                commit_pair_to_board(board, static_cast<int>(i), trial_i);
                RoutedDiffPairResult trial_b = result.pairs[b];
                if (attempt_route_one(b, trial_b)) {
                    // Both pairs succeeded cleanly with full coupled geometry!
                    result.pairs[i] = std::move(trial_i);
                    result.pairs[b] = std::move(trial_b);
                    commit_pair_to_board(board, static_cast<int>(b), result.pairs[b]);
                    result.notes.push_back("atomic pair rip-up repair: ripped both legs of '" +
                                           result.pairs[b].pair_name + "', routed '" + result.pairs[i].pair_name +
                                           "', and restored coupled route for '" + result.pairs[b].pair_name + "'");
                    repaired = true;
                    break;
                }
                // Re-routing b failed: roll back i and restore b atomically!
                remove_pair_from_board(board, static_cast<int>(i));
                result.pairs[i].expansions = trial_i.expansions;
                result.pairs[i].attempts = trial_i.attempts;
                result.pairs[b].expansions = trial_b.expansions;
                result.pairs[b].attempts = trial_b.attempts;
            } else {
                result.pairs[i].expansions = trial_i.expansions;
                result.pairs[i].attempts = trial_i.attempts;
            }

            // Restore blocker `b` verbatim (atomic rollback: never leave an orphan leg).
            const int b_exp = result.pairs[b].expansions;
            const int b_att = result.pairs[b].attempts;
            const int b_rip = result.pairs[b].ripup_count;
            result.pairs[b] = saved_b;
            result.pairs[b].expansions = b_exp;
            result.pairs[b].attempts = b_att;
            result.pairs[b].ripup_count = b_rip;
            commit_pair_to_board(board, static_cast<int>(b), result.pairs[b]);
            ++result.total_rollbacks;
        }

        if (!repaired && !result.pairs[i].routed && result.pairs[i].refusal_reasons.empty()) {
            result.pairs[i].refusal_reasons.push_back("no legal coupled route found for pair '" +
                                                      result.pairs[i].pair_name +
                                                      "' within hard rules and expansion budget" +
                                                      (result.pairs[i].notes.empty() ? "" : ": " + result.pairs[i].notes.back()));
        }
    }

    // Phase 2b (opt-in, plan item 1106): Post-pair escape-trap detection and deterministic
    // guard-halo iterative re-routing. Default OFF so default-off pair routes stay byte-identical.
    if (options.escape_guard) {
        const double base_guard_radius = resolve_base_guard_radius_um(eff_rules_for_check, options);
        result.escape_guard.enabled = true;
        result.escape_guard.guard_radius_um = base_guard_radius;

        auto build_cand_pcb_and_metrics =
            [&](const std::vector<RoutedDiffPairResult>& cand_pairs,
                std::vector<CoupledPairMetrics>& out_metrics, KiCadPcb& out_pcb) {
                KiCadEditSet cand_edits;
                for (const auto& pr : cand_pairs) {
                    if (!pr.routed) continue;
                    for (const auto& s : pr.segments_p) cand_edits.add_segments.push_back(s);
                    for (const auto& s : pr.segments_n) cand_edits.add_segments.push_back(s);
                    for (const auto& v : pr.vias_p) cand_edits.add_vias.push_back(v);
                    for (const auto& v : pr.vias_n) cand_edits.add_vias.push_back(v);
                }
                out_pcb = cand_edits.empty() ? pcb : read_kicad_pcb(pcb.write_with_edits(cand_edits));
                out_metrics.resize(cand_pairs.size());
                for (std::size_t i = 0; i < cand_pairs.size(); ++i) {
                    if (cand_pairs[i].routed) {
                        out_metrics[i] = measure_coupled_pair_metrics(out_pcb, resolved_intents[i],
                                                                      pair_rules[i].gap_um, &eff_rules_for_check,
                                                                      options);
                    }
                }
            };

        using GuardScore = std::tuple<int, std::int64_t, int, std::int64_t>;
        auto compute_guard_score = [&](int trapped_count, const std::vector<RoutedDiffPairResult>& cand_pairs,
                                       const std::vector<CoupledPairMetrics>& metrics) -> GuardScore {
            double coupling_sum = 0.0;
            int routed_cnt = 0;
            int total_vias = 0;
            double total_len_um = 0.0;
            for (std::size_t i = 0; i < cand_pairs.size(); ++i) {
                if (!cand_pairs[i].routed) continue;
                ++routed_cnt;
                coupling_sum += metrics[i].combined_parallel_fraction;
                total_vias += static_cast<int>(cand_pairs[i].vias_p.size() + cand_pairs[i].vias_n.size());
                total_len_um += metrics[i].leg_p_length_um + metrics[i].leg_n_length_um;
            }
            const double mean_coupling = (routed_cnt > 0) ? (coupling_sum / static_cast<double>(routed_cnt)) : 0.0;
            return {trapped_count, -static_cast<std::int64_t>(std::llround(mean_coupling * 10000.0)), total_vias,
                    static_cast<std::int64_t>(std::llround(total_len_um * 10.0))};
        };

        auto set_active_endpoints = [&](std::size_t idx) {
            board.active_pair_endpoints.clear();
            auto push_ep = [&](const std::optional<DiffPairEndpoint>& ep) {
                if (ep) board.active_pair_endpoints.push_back(ep->position_um);
            };
            push_ep(resolved_intents[idx].source_p);
            push_ep(resolved_intents[idx].source_n);
            push_ep(resolved_intents[idx].load_p);
            push_ep(resolved_intents[idx].load_n);
            for (const auto& hop : hops[idx]) {
                push_ep(hop.source_p);
                push_ep(hop.source_n);
                push_ep(hop.load_p);
                push_ep(hop.load_n);
            }
        };

        EscapeTrapProbeResult init_probe =
            probe_non_pair_escape_traps(board, pcb, resolved_intents, eff_rules_for_check, options);
        result.escape_guard.probe_expansions += init_probe.expansions;
        result.escape_guard.trapped_pads_before = static_cast<int>(init_probe.trapped_pads.size());
        for (const auto& tp : init_probe.trapped_pads) {
            result.escape_guard.trapped_pad_ids_before.push_back(tp.pad_id);
        }

        if (init_probe.trapped_pads.empty()) {
            // Kill criterion: never change pair routes when zero non-pair pads are trapped.
            result.escape_guard.trapped_pads_after = 0;
            result.escape_guard.notes.push_back(
                "escape-guard probe found 0 trapped non-pair pads; pair routes left untouched");
        } else {
            std::vector<CoupledPairMetrics> best_metrics;
            KiCadPcb best_pcb;
            build_cand_pcb_and_metrics(result.pairs, best_metrics, best_pcb);
            std::vector<CoupledPairMetrics> baseline_metrics = best_metrics;
            GuardScore best_score =
                compute_guard_score(static_cast<int>(init_probe.trapped_pads.size()), result.pairs, best_metrics);

            std::vector<RoutedDiffPairResult> best_pairs = result.pairs;
            std::vector<DynamicSeg> best_dyn_segs = board.dyn_segs;
            std::vector<DynamicVia> best_dyn_vias = board.dyn_vias;
            EscapeTrapProbeResult best_probe = init_probe;

            // Deterministic guard list sorted by stable pad ID.
            std::map<std::string, CandidateEscapePad> guard_pads_by_id;
            std::map<std::string, int> guard_repeat_count;
            for (const auto& tp : init_probe.trapped_pads) {
                guard_pads_by_id[tp.pad_id] = tp;
                guard_repeat_count[tp.pad_id] = 1;
            }

            double radius_scale = 1.0;
            const int max_passes = std::max(0, options.escape_guard_max_passes);

            for (int pass = 1; pass <= max_passes && !best_probe.trapped_pads.empty(); ++pass) {
                std::vector<std::size_t> affected_pairs;
                for (int pidx : best_probe.affected_pairs) {
                    if (pidx < 0 || static_cast<std::size_t>(pidx) >= best_pairs.size()) continue;
                    const auto idx = static_cast<std::size_t>(pidx);
                    if (best_pairs[idx].routed && !best_pairs[idx].locked) affected_pairs.push_back(idx);
                }
                if (affected_pairs.empty()) break;

                ++result.escape_guard.guard_passes_run;

                // Build deterministic guard halos in stable pad-ID order.
                // When multiple neighbouring non-pair pads are trapped together, scale the default
                // standoff by extra track-pitch lanes so subsequent general routing can escape all
                // of them concurrently without starving the second pad.
                const double lane_pitch_um =
                    eff_rules_for_check.board_rules.min_track_width_um.value_or(kKiCadDefaultMinTrackWidthUm) +
                    eff_rules_for_check.board_rules.min_clearance_um.value_or(kKiCadDefaultClearanceUm);
                const int multi_pad_lanes =
                    (options.escape_guard_radius_um > kEpsUm)
                        ? 0
                        : std::clamp(static_cast<int>(guard_repeat_count.size()) - 1, 0, 2);
                const double eff_base_radius = base_guard_radius + static_cast<double>(multi_pad_lanes) * lane_pitch_um;
                board.guard_halos.clear();
                for (const auto& [pid, rep_cnt] : guard_repeat_count) {
                    const auto& cp = guard_pads_by_id.at(pid);
                    const double mult = std::min(2.5, (1.0 + 0.5 * static_cast<double>(rep_cnt - 1)) * radius_scale);
                    board.guard_halos.push_back({pid, cp.shape, cp.bbox, cp.pos, cp.layers, eff_base_radius * mult});
                }

                // Restore working board state to current best before removing affected pairs.
                board.dyn_segs = best_dyn_segs;
                board.dyn_vias = best_dyn_vias;
                std::vector<RoutedDiffPairResult> trial_pairs = best_pairs;
                for (std::size_t idx : affected_pairs) {
                    remove_pair_from_board(board, static_cast<int>(idx));
                }

                bool pass_routed_ok = true;
                for (std::size_t idx : affected_pairs) {
                    RoutedDiffPairResult trial = trial_pairs[idx];
                    const int prev_exp = trial.expansions;
                    const int prev_att = trial.attempts;
                    trial.refusal_reasons.clear();
                    set_active_endpoints(idx);
                    const bool ok = attempt_route_one(idx, trial);
                    board.active_pair_endpoints.clear();
                    ++result.escape_guard.rerouted_pairs;

                    // Account deterministic expansions even when rolled back.
                    const int added_exp = std::max(0, trial.expansions - prev_exp);
                    const int added_att = std::max(0, trial.attempts - prev_att);
                    best_pairs[idx].expansions += added_exp;
                    best_pairs[idx].attempts += added_att;
                    trial.expansions = best_pairs[idx].expansions;
                    trial.attempts = best_pairs[idx].attempts;

                    if (!ok) {
                        pass_routed_ok = false;
                        break;
                    }
                    trial_pairs[idx] = std::move(trial);
                    commit_pair_to_board(board, static_cast<int>(idx), trial_pairs[idx]);
                }
                board.guard_halos.clear();

                bool invariants_ok = pass_routed_ok;
                std::vector<CoupledPairMetrics> cand_metrics;
                KiCadPcb cand_pcb;
                if (invariants_ok) {
                    build_cand_pcb_and_metrics(trial_pairs, cand_metrics, cand_pcb);
                    if (!check_pair_atomicity_invariant(cand_pcb, resolved_intents)) {
                        invariants_ok = false;
                    }
                }
                if (invariants_ok) {
                    for (std::size_t idx : affected_pairs) {
                        const auto& intent = resolved_intents[idx];
                        const auto& m = cand_metrics[idx];
                        const auto& base_m = baseline_metrics[idx];
                        if (!m.endpoints_connected || !m.polarity_preserved || !m.all_via_transitions_permitted ||
                            !m.violations.empty()) {
                            invariants_ok = false;
                            break;
                        }
                        // Reject silent coupling collapse.
                        if (options.escape_guard_min_coupling_fraction > kEpsUm &&
                            m.combined_parallel_fraction + 1e-6 < options.escape_guard_min_coupling_fraction) {
                            invariants_ok = false;
                            break;
                        }
                        if (base_m.combined_parallel_fraction >= 0.5 && m.combined_parallel_fraction < 0.25) {
                            invariants_ok = false;
                            break;
                        }
                        // Reject silent skew or uncoupled-length degradation.
                        if (intent.budgets.skew_limit_um &&
                            m.abs_skew_um > *intent.budgets.skew_limit_um + kEpsUm) {
                            invariants_ok = false;
                            break;
                        }
                        if (intent.budgets.skew_limit_ps && m.signed_delay_skew_ps &&
                            std::abs(*m.signed_delay_skew_ps) > *intent.budgets.skew_limit_ps + 1e-6) {
                            invariants_ok = false;
                            break;
                        }
                        if (intent.budgets.uncoupled_length_limit_um &&
                            m.max_longest_uncoupled_um > *intent.budgets.uncoupled_length_limit_um + kEpsUm) {
                            invariants_ok = false;
                            break;
                        }
                        // Independent exact clearance verification without guard halos against all other pairs.
                        remove_pair_from_board(board, static_cast<int>(idx));
                        const bool exact_ok = verify_pair_copper_exact(
                            board, intent, pair_rules[idx], trial_pairs[idx].segments_p, trial_pairs[idx].segments_n,
                            trial_pairs[idx].vias_p, trial_pairs[idx].vias_n);
                        commit_pair_to_board(board, static_cast<int>(idx), trial_pairs[idx]);
                        if (!exact_ok) {
                            invariants_ok = false;
                            break;
                        }
                    }
                }

                if (!invariants_ok) {
                    // Atomic rollback to best state.
                    board.dyn_segs = best_dyn_segs;
                    board.dyn_vias = best_dyn_vias;
                    ++result.escape_guard.rollbacks;
                    ++result.total_rollbacks;
                    result.escape_guard.notes.push_back("escape-guard pass " + std::to_string(pass) +
                                                        " rolled back atomically (routing or pair invariant rejected)");
                    if (!pass_routed_ok && radius_scale > 0.6) {
                        radius_scale *= 0.75;
                        continue;
                    }
                    break;
                }

                EscapeTrapProbeResult cand_probe =
                    probe_non_pair_escape_traps(board, pcb, resolved_intents, eff_rules_for_check, options);
                result.escape_guard.probe_expansions += cand_probe.expansions;
                const GuardScore cand_score = compute_guard_score(static_cast<int>(cand_probe.trapped_pads.size()),
                                                                  trial_pairs, cand_metrics);

                if (cand_probe.trapped_pads.size() <= best_probe.trapped_pads.size() && cand_score < best_score) {
                    best_pairs = std::move(trial_pairs);
                    best_dyn_segs = board.dyn_segs;
                    best_dyn_vias = board.dyn_vias;
                    best_metrics = std::move(cand_metrics);
                    best_probe = std::move(cand_probe);
                    best_score = cand_score;
                    result.escape_guard.modified = true;
                    result.escape_guard.notes.push_back(
                        "escape-guard pass " + std::to_string(pass) + " accepted: trapped pads=" +
                        std::to_string(best_probe.trapped_pads.size()));
                    for (const auto& tp : best_probe.trapped_pads) {
                        guard_pads_by_id[tp.pad_id] = tp;
                        ++guard_repeat_count[tp.pad_id];
                    }
                } else {
                    // Never accept worsened trapping or inferior candidate; roll back atomically,
                    // while accumulating any newly observed trapped pads for the next outer pass.
                    for (const auto& tp : cand_probe.trapped_pads) {
                        guard_pads_by_id[tp.pad_id] = tp;
                        if (!guard_repeat_count.count(tp.pad_id)) {
                            guard_repeat_count[tp.pad_id] = 1;
                        }
                    }
                    for (const auto& tp : best_probe.trapped_pads) {
                        ++guard_repeat_count[tp.pad_id];
                    }
                    board.dyn_segs = best_dyn_segs;
                    board.dyn_vias = best_dyn_vias;
                    ++result.escape_guard.rollbacks;
                    ++result.total_rollbacks;
                    result.escape_guard.notes.push_back(
                        "escape-guard pass " + std::to_string(pass) +
                        " rolled back atomically (no improvement: candidate trapped=" +
                        std::to_string(cand_probe.trapped_pads.size()) + ", best trapped=" +
                        std::to_string(best_probe.trapped_pads.size()) + ")");
                }
            }

            result.pairs = std::move(best_pairs);
            board.dyn_segs = std::move(best_dyn_segs);
            board.dyn_vias = std::move(best_dyn_vias);
            result.escape_guard.trapped_pads_after = static_cast<int>(best_probe.trapped_pads.size());
            for (const auto& tp : best_probe.trapped_pads) {
                result.escape_guard.trapped_pad_ids_after.push_back(tp.pad_id);
            }
            for (const auto& kv : guard_repeat_count) {
                result.escape_guard.guard_pad_ids.push_back(kv.first);
            }
            result.escape_guard.improved =
                result.escape_guard.trapped_pads_after < result.escape_guard.trapped_pads_before;
        }
    }

    // Phase 3: Serialize edits losslessly onto the native board and measure final copper metrics.
    for (const auto& pr : result.pairs) result.total_expansions += pr.expansions;
    rebuild_edits_and_text(result, pcb);

    const KiCadPcb final_pcb = result.edits.empty() ? pcb : read_kicad_pcb(result.routed_pcb_text);
    const KiCadDesignRules eff_rules = apply_kicad_defaults_if_needed(rules, options.use_kicad_default_floors);

    for (std::size_t i = 0; i < result.pairs.size(); ++i) {
        if (result.pairs[i].routed) {
            result.pairs[i].metrics = measure_coupled_pair_metrics(final_pcb, resolved_intents[i],
                                                                   pair_rules[i].gap_um, &eff_rules, options);
        } else {
            result.pairs[i].metrics.pair_name = resolved_intents[i].name;
            result.pairs[i].metrics.net_p = resolved_intents[i].net_p;
            result.pairs[i].metrics.net_n = resolved_intents[i].net_n;
            result.pairs[i].metrics.target_width_um = result.pairs[i].resolved_rules.effective_width_um;
            result.pairs[i].metrics.target_gap_um = result.pairs[i].resolved_rules.effective_gap_um;
            result.pairs[i].metrics.gap_tolerance_um = options.gap_tolerance_um;
        }
    }

    if (options.escape_guard || options.verify_reload_length_invariance) {
        result.reload_length_check = check_diff_pair_reload_length_invariance(
            pcb, resolved_intents, result, &eff_rules, options.reload_length_tolerance_um);
    }

    return result;
}

DiffPairReloadLengthReport check_diff_pair_reload_length_invariance(
    const KiCadPcb& original_pcb, const std::vector<DiffPairIntent>& intents,
    const DiffPairBoardRouteResult& routed, const KiCadDesignRules* rules, double tolerance_um) {
    (void)rules;
    DiffPairReloadLengthReport rep;
    rep.checked = true;
    rep.tolerance_um = (tolerance_um > 0.0) ? tolerance_um : 1.0;

    const KiCadPcb reloaded = routed.edits.empty() ? original_pcb : read_kicad_pcb(routed.routed_pcb_text);
    const std::size_t count = std::min(intents.size(), routed.pairs.size());
    for (std::size_t i = 0; i < count; ++i) {
        if (!routed.pairs[i].routed) continue;
        DiffPairReloadLengthPair entry = compare_pair_reload_lengths(
            original_pcb, reloaded, intents[i], &routed.pairs[i].segments_p, &routed.pairs[i].segments_n,
            &routed.pairs[i].vias_p, &routed.pairs[i].vias_n, rep.tolerance_um);
        rep.max_delta_um = std::max(rep.max_delta_um, entry.max_delta_um);
        if (!entry.ok) rep.ok = false;
        rep.pairs.push_back(std::move(entry));
    }
    return rep;
}

DiffPairReloadLengthReport check_diff_pair_reload_length_invariance(
    const KiCadPcb& pre_save_pcb, const std::string& saved_pcb_text,
    const std::vector<DiffPairIntent>& intents, const KiCadDesignRules* rules, double tolerance_um) {
    (void)rules;
    DiffPairReloadLengthReport rep;
    rep.checked = true;
    rep.tolerance_um = (tolerance_um > 0.0) ? tolerance_um : 1.0;

    const KiCadPcb reloaded = read_kicad_pcb(saved_pcb_text);
    for (const auto& intent : intents) {
        DiffPairReloadLengthPair entry = compare_pair_reload_lengths(
            pre_save_pcb, reloaded, intent, nullptr, nullptr, nullptr, nullptr, rep.tolerance_um);
        rep.max_delta_um = std::max(rep.max_delta_um, entry.max_delta_um);
        if (!entry.ok) rep.ok = false;
        rep.pairs.push_back(std::move(entry));
    }
    return rep;
}

RoutedDiffPairResult route_diff_pair(const KiCadPcb& pcb, const DiffPairIntent& intent,
                                     const KiCadDesignRules& rules, const DiffPairRouteOptions& options,
                                     std::string* routed_pcb_text_out) {
    DiffPairBoardRouteResult board_res = route_diff_pairs(pcb, {intent}, rules, options);
    if (routed_pcb_text_out) *routed_pcb_text_out = std::move(board_res.routed_pcb_text);
    return std::move(board_res.pairs.front());
}

}  // namespace kr
