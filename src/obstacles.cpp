// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "obstacles.hpp"

#include <cmath>
#include <cctype>
#include <numeric>
#include <set>
#include <sstream>
#include <unordered_map>

#include "kr/kicad_pcb.hpp"
#include "kr/power_layer_route_guard.hpp"
#include "kr/via_spans.hpp"

namespace kr::detail {

const char* obstacle_kind(const StaticItem& item) {
    using Kind = StaticItem::Kind;
    switch (item.kind) {
        case Kind::Pad: return item.pad_hole ? "pad_hole" : "pad";
        case Kind::Keepout: return "keepout";
        case Kind::WireKeepout: return "wire_keepout";
        case Kind::ViaKeepout: return "via_keepout";
        case Kind::MaskKeepout: return "mask_keepout";
        case Kind::Edge: return item.is_cutout ? "cutout" : "edge";
        case Kind::FixedCopper: return item.drill > 0 ? "via_hole" : "fixed_copper";
    }
    return "unknown";
}

double net_clearance(const Board& b, int net, const RouterOptions& opt) {
    double c = (net >= 0 && net < static_cast<int>(b.nets.size())) ? b.nets[net].clearance : b.default_clearance;
    return std::max(c, opt.min_clearance_um) + opt.clearance_margin_um;
}

double routed_margin(const Board& b, const RouterOptions& opt) {
    const double upu = b.units_per_um();
    const double unit_um = upu > 0 ? 1.0 / upu : 0.0;
    const double m = std::max(std::max(0.0, opt.routed_margin_um), 2.0 * unit_um);
    return std::min(m, std::max(0.0, opt.clearance_margin_um));
}

double static_extra_margin(const Board& b, const RouterOptions& opt) {
    return std::max(0.0, opt.clearance_margin_um - routed_margin(b, opt));
}

double routed_clearance(const Board& b, int net, const RouterOptions& opt) {
    return net_clearance(b, net, opt) - static_extra_margin(b, opt);
}

RouterOptions with_margin(const RouterOptions& opt) {
    RouterOptions o = opt;
    if (opt.dru_engine) {
        if (const auto holes = opt.dru_engine->net_hole_distances()) {
            o.hole_to_hole_um = std::max(o.hole_to_hole_um, holes->same_um);
            o.hole_to_hole_other_net_um = std::max(o.hole_to_hole_other_net_um, holes->other_um);
        }
    }
    o.edge_clearance_um += opt.clearance_margin_um;
    o.hole_clearance_um += opt.clearance_margin_um;
    o.hole_to_hole_um += opt.clearance_margin_um;
    o.hole_to_hole_other_net_um += opt.clearance_margin_um;
    return o;
}

// Classify each loop in Board::boundaries using the same even-odd nesting rule as
// Board::inside_outline(): a loop enclosed by an odd number of other boundary loops is an
// inner board-hole (cutout) loop, while even nesting depth is an outer board outline.
std::vector<uint8_t> classify_boundary_holes(const Board& b) {
    const std::size_t nb = b.boundaries.size();
    std::vector<uint8_t> is_hole(nb, 0);
    if (nb < 2) return is_hole;
    std::vector<Box> bboxes(nb);
    for (std::size_t i = 0; i < nb; ++i)
        for (Vec2 p : b.boundaries[i]) bboxes[i].add(p);
    for (std::size_t i = 0; i < nb; ++i) {
        const auto& poly = b.boundaries[i];
        if (poly.size() < 3) continue;
        int depth = 0;
        for (std::size_t j = 0; j < nb; ++j) {
            if (i == j || b.boundaries[j].size() < 3) continue;
            if (bboxes[j].x0 > bboxes[i].x0 + kZeroGap || bboxes[j].x1 < bboxes[i].x1 - kZeroGap ||
                bboxes[j].y0 > bboxes[i].y0 + kZeroGap || bboxes[j].y1 < bboxes[i].y1 - kZeroGap)
                continue;
            Vec2 probe = poly[0];
            bool picked = false;
            for (std::size_t k = 0; k < poly.size(); ++k) {
                if (dist_point_polyline_closed(poly[k], b.boundaries[j]) > kZeroGap) {
                    probe = poly[k];
                    picked = true;
                    break;
                }
            }
            if (!picked) {
                for (std::size_t k = 0; k < poly.size(); ++k) {
                    const Vec2 mid = (poly[k] + poly[(k + 1) % poly.size()]) * 0.5;
                    if (dist_point_polyline_closed(mid, b.boundaries[j]) > kZeroGap) {
                        probe = mid;
                        break;
                    }
                }
            }
            if (point_in_polygon(probe, b.boundaries[j])) ++depth;
        }
        is_hole[i] = (depth % 2 == 1) ? 1 : 0;
    }
    return is_hole;
}

namespace {

Vec2 closest_point_on_segment(Vec2 p, Vec2 a, Vec2 b) {
    const Vec2 ab = b - a;
    const double len2 = dot(ab, ab);
    if (len2 <= 0.0) return a;
    const double t = std::clamp(dot(p - a, ab) / len2, 0.0, 1.0);
    return a + ab * t;
}

// Return the point `q` on segment `[e0, e1]` closest to segment `[a, b]`, and the exact distance.
std::pair<Vec2, double> closest_on_edge_to_segment(Vec2 a, Vec2 b, Vec2 e0, Vec2 e1) {
    if (segments_intersect(a, b, e0, e1)) {
        const Vec2 d = b - a, ev = e1 - e0;
        const double denom = cross(d, ev);
        const double scale = std::max(std::max(std::fabs(d.x), std::fabs(d.y)),
                                      std::max(std::max(std::fabs(ev.x), std::fabs(ev.y)), 1.0));
        if (std::fabs(denom) > 1e-12 * scale * scale) {
            const double s = std::clamp(cross(e0 - a, d) / denom, 0.0, 1.0);
            return {e0 + ev * s, 0.0};
        }
        // Collinear overlap: project segment [a, b] onto [e0, e1] and pick overlap midpoint.
        const double len2 = dot(ev, ev);
        if (len2 > 0.0) {
            const double sa = std::clamp(dot(a - e0, ev) / len2, 0.0, 1.0);
            const double sb = std::clamp(dot(b - e0, ev) / len2, 0.0, 1.0);
            return {e0 + ev * (0.5 * (sa + sb)), 0.0};
        }
        return {e0, 0.0};
    }
    Vec2 best_q = e0;
    double best_d = 1e300;
    auto consider = [&](Vec2 q, double d) {
        if (d < best_d) {
            best_d = d;
            best_q = q;
        }
    };
    const Vec2 qa = closest_point_on_segment(a, e0, e1);
    consider(qa, norm(a - qa));
    const Vec2 qb = closest_point_on_segment(b, e0, e1);
    consider(qb, norm(b - qb));
    consider(e0, dist_point_segment(e0, a, b));
    consider(e1, dist_point_segment(e1, a, b));
    return {best_q, best_d};
}

}  // namespace

std::vector<StaticItem> build_static_items(const Board& b, const RouterOptions& opt, bool claimable_masks) {
    std::vector<StaticItem> items;
    int nl = static_cast<int>(b.layers.size());
    for (std::size_t pi = 0; pi < b.pads.size(); ++pi) {
        const auto& pad = b.pads[pi];
        std::vector<bool> on(nl, false);
        for (const auto& c : pad.copper) {
            if (c.layer == -1)
                std::fill(on.begin(), on.end(), true);
            else if (c.layer < nl)
                on[c.layer] = true;
        }
        int count = 0;
        for (bool v : on) count += v ? 1 : 0;
        for (const auto& c : pad.copper) {
            StaticItem it;
            it.kind = StaticItem::Kind::Pad;
            it.pad_index = static_cast<int>(pi);
            it.layer = c.layer;
            it.net = pad.net;
            it.clearance = net_clearance(b, pad.net, opt);
            it.multilayer = count > 1 || b.forbid_via_in_pad;
            it.shape = c.shape;
            items.push_back(std::move(it));
        }
    }
    for (std::size_t pci = 0; pci < b.pad_clearances.size(); ++pci) {
        const auto& pad = b.pad_clearances[pci];
        StaticItem it;
        it.net = pad.net;
        it.pad_floor = pad.floor + opt.clearance_margin_um;
        it.clearance = std::max(it.pad_floor, net_clearance(b, pad.net, opt));
        it.pad_clearance_index = static_cast<int>(pci);
        for (const auto& copper : pad.copper) {
            it.layer = copper.layer;
            it.shape = copper.shape;
            items.push_back(it);
        }
        it.layer = -1;
        it.multilayer = it.pad_hole = true;
        it.clearance = std::max(it.clearance, pad_hole_clearance(pad, opt));
        for (const auto& hole : pad.holes) {
            it.shape = hole;
            items.push_back(it);
        }
    }
    for (std::size_t ki = 0; ki < b.keepouts.size(); ++ki) {
        const auto& ko = b.keepouts[ki];
        if (ko.kind == Keepout::Kind::Mask && ko.claimable && !claimable_masks) continue;
        StaticItem it;
        set_keepout(it, ko, b, opt);
        it.layer = ko.layer;
        it.name = ko.name;
        it.is_hole = ko.is_hole;
        it.keepout_index = static_cast<int>(ki);
        items.push_back(std::move(it));
    }
    for (const auto& w : b.fixed_wires) {
        for (std::size_t i = 0; i < w.pts.size(); ++i) {
            if (i + 1 == w.pts.size() && w.pts.size() > 1) break;
            Vec2 a = w.pts[i], c = w.pts.size() > 1 ? w.pts[i + 1] : w.pts[i];
            StaticItem it;
            it.kind = StaticItem::Kind::FixedCopper;
            it.layer = w.layer;
            it.net = w.net;
            it.fixed_index = static_cast<int>(&w - b.fixed_wires.data());
            it.clearance = net_clearance(b, w.net, opt);
            it.shape = Shape::capsule(a, c, w.width / 2);
            items.push_back(std::move(it));
        }
    }
    for (const auto& v : b.fixed_vias) {
        if (v.padstack < 0 || static_cast<std::size_t>(v.padstack) >= b.vias.size()) continue;
        const ViaPadstack& vp = b.vias[static_cast<std::size_t>(v.padstack)];
        const LayerSpan raw_span = resolve_via_span(b, v);
        const LayerSpan eff_span = effective_via_span(b, v);
        auto emit_copper = [&](int layer) {
            StaticItem it;
            it.kind = StaticItem::Kind::FixedCopper;
            it.layer = layer;
            it.net = v.net;
            it.fixed_index = static_cast<int>(&v - b.fixed_vias.data());
            it.clearance = net_clearance(b, v.net, opt);
            it.multilayer = true;
            it.is_fixed_via = true;
            it.shape = Shape::circle(v.pos, vp.diameter / 2);
            items.push_back(std::move(it));
        };
        auto emit_drill = [&](int layer) {
            if (vp.drill <= 0) return;
            StaticItem it;
            it.kind = StaticItem::Kind::FixedCopper;
            it.layer = layer;
            it.net = v.net;
            it.fixed_index = static_cast<int>(&v - b.fixed_vias.data());
            it.clearance = opt.hole_clearance_um;
            it.multilayer = true;
            it.drill = layer < 0 ? vp.drill : vp.drill_on({layer, layer});
            it.via_radius = vp.diameter / 2;
            it.drill_first = layer < 0 ? 0 : raw_span.from;
            it.drill_last = layer < 0 ? nl - 1 : raw_span.to;
            it.shape = Shape::circle(v.pos, it.drill / 2);
            items.push_back(std::move(it));
        };
        const bool eff_partial = eff_span.valid(nl) && !eff_span.is_full_through(nl);
        const bool raw_partial = raw_span.valid(nl) && !raw_span.is_full_through(nl);
        if (!eff_partial) {
            emit_copper(-1);
        } else {
            for (int l = eff_span.from; l <= eff_span.to; ++l) emit_copper(l);
        }
        if (!raw_partial && !vp.has_backdrill()) {
            emit_drill(-1);
        } else {
            for (int l = raw_span.from; l <= raw_span.to; ++l) emit_drill(l);
        }
    }
    const std::vector<uint8_t> boundary_holes = classify_boundary_holes(b);
    int next_boundary_hole_id = static_cast<int>(b.cutouts.size());
    for (std::size_t bi = 0; bi < b.boundaries.size(); ++bi) {
        const auto& poly = b.boundaries[bi];
        const bool hole_loop = boundary_holes[bi] != 0;
        const int loop_cutout_id = hole_loop ? next_boundary_hole_id++ : -1;
        for (std::size_t i = 0; i < poly.size(); ++i) {
            StaticItem it;
            it.kind = StaticItem::Kind::Edge;
            it.layer = -1;
            it.net = -1;
            it.clearance = opt.edge_clearance_um;
            it.shape = Shape::capsule(poly[i], poly[(i + 1) % poly.size()], 0);
            it.is_cutout = hole_loop;
            it.fixed_index = static_cast<int>(bi);
            it.cutout_index = loop_cutout_id;
            items.push_back(std::move(it));
        }
    }
    // Board cut-outs (holes in Edge.Cuts, exported by KiCad as solid signal keepouts) are real
    // board edges and must enforce copper-to-edge clearance, not only ordinary keepout clearance.
    for (std::size_t ci = 0; ci < b.cutouts.size(); ++ci) {
        const auto& cutout = b.cutouts[ci];
        StaticItem it;
        it.kind = StaticItem::Kind::Edge;
        it.layer = -1;
        it.net = -1;
        it.clearance = opt.edge_clearance_um;
        it.shape = cutout;
        it.is_cutout = true;
        it.cutout_index = static_cast<int>(ci);
        items.push_back(std::move(it));
    }
    return items;
}

namespace {

Shape kicad_shape_to_dsn(const Shape& s) {
    auto flip = [](Vec2 p) -> Vec2 { return {p.x, -p.y}; };
    switch (s.kind) {
        case Shape::Kind::Circle:
            return Shape::circle(flip(s.a), s.r);
        case Shape::Kind::Capsule:
            return Shape::capsule(flip(s.a), flip(s.b), s.r);
        case Shape::Kind::Polygon: {
            std::vector<Vec2> pts;
            pts.reserve(s.pts.size());
            for (Vec2 p : s.pts) pts.push_back(flip(p));
            Shape out = Shape::polygon(std::move(pts));
            out.holes.reserve(s.holes.size());
            for (const Shape& hole : s.holes) out.holes.push_back(kicad_shape_to_dsn(hole));
            return out;
        }
    }
    return s;
}

Vec2 kicad_rot_offset(Vec2 p, double deg) {
    constexpr double kPi = 3.14159265358979323846;
    const double rad = deg * (kPi / 180.0);
    const double c = std::cos(rad);
    const double s = std::sin(rad);
    return {p.x * c + p.y * s, -p.x * s + p.y * c};
}

int resolve_board_copper_layer(const Board& board, const KiCadPcb& pcb, const std::string& canonical_name) {
    int idx = board.layer_index(canonical_name);
    if (idx >= 0) return idx;
    if (const KiCadLayer* kl = pcb.find_layer(canonical_name)) {
        if (!kl->user_name.empty()) {
            idx = board.layer_index(kl->user_name);
            if (idx >= 0) return idx;
        }
        if (kl->copper_order >= 0 &&
            static_cast<std::size_t>(kl->copper_order) < board.layers.size() &&
            pcb.copper_layer_names().size() == board.layers.size()) {
            return kl->copper_order;
        }
    }
    return -1;
}

int resolve_board_net_index(const Board& board, const std::string& net_name) {
    if (net_name.empty()) return -1;
    int idx = board.net_index(net_name);
    if (idx >= 0) return idx;
    if (net_name.find('"') != std::string::npos) {
        std::string escaped;
        escaped.reserve(net_name.size() + 4);
        for (char c : net_name) {
            if (c == '"') escaped += "''";
            else escaped.push_back(c);
        }
        idx = board.net_index(escaped);
    }
    return idx;
}

}  // namespace

void add_fab_pth_clearances(Board& board, const KiCadPcb& pcb, double gap_um, const RouterOptions& opt) {
    if (gap_um <= opt.hole_clearance_um) return;
    double floor = board.default_clearance;
    for (const auto& net : board.nets) floor = std::min(floor, net.clearance);
    floor = std::max(floor, opt.min_clearance_um);
    const int front = resolve_board_copper_layer(board, pcb, "F.Cu");
    const int back = resolve_board_copper_layer(board, pcb, "B.Cu");
    for (const auto& fp : pcb.footprints) {
        for (const auto& pad : fp.pads) {
            if (pad.pad_type != "thru_hole") continue;
            const auto hole = pad.hole_shape_world();
            if (!hole) continue;
            // Skip redundant obstacles when the land already enforces the gap.
            if (pad.pad_shape == "circle" && pad.on_layer("F.Cu") && pad.on_layer("B.Cu") &&
                0.5 * std::min(pad.size_um.x, pad.size_um.y) + floor >=
                    gap_um + hole->r + norm(hole->b - hole->a) * 0.5 + norm(pad.drill_offset_um)) continue;
            PadClearance margin;
            margin.net = resolve_board_net_index(board, pad.net_name);
            margin.floor = gap_um;
            for (int face : {front, back})
                if (face >= 0) margin.copper.push_back({face, kicad_shape_to_dsn(*hole)});
            board.pad_clearances.push_back(std::move(margin));
        }
    }
}

void apply_native_pad_clearances(Board& board, const KiCadPcb& pcb, double hole_clearance_um,
                                 double min_clearance_um) {
    const int nl = static_cast<int>(board.layers.size());
    if (nl <= 0 || pcb.footprints.empty()) return;

    double copper_floor = board.default_clearance;
    for (const Net& net : board.nets) {
        if (net.clearance > 0.0) copper_floor = std::min(copper_floor, net.clearance);
    }
    copper_floor = std::max(copper_floor, std::max(0.0, min_clearance_um));
    const double hole_margin = hole_clearance_um - copper_floor;
    const std::vector<std::string> board_copper_names = pcb.copper_layer_names();

    std::unordered_map<std::string, std::size_t> existing_by_uuid;
    existing_by_uuid.reserve(board.pad_clearances.size());
    for (std::size_t i = 0; i < board.pad_clearances.size(); ++i) {
        if (!board.pad_clearances[i].uuid.empty()) {
            existing_by_uuid.emplace(board.pad_clearances[i].uuid, i);
        }
    }

    auto upsert = [&](PadClearance&& pc) {
        if (!pc.uuid.empty()) {
            auto it = existing_by_uuid.find(pc.uuid);
            if (it != existing_by_uuid.end()) {
                PadClearance& dst = board.pad_clearances[it->second];
                dst.floor = std::max(dst.floor, pc.floor);
                dst.npth_slot = dst.npth_slot || pc.npth_slot;
                if (dst.net < 0 && pc.net >= 0) dst.net = pc.net;
                if (dst.copper.empty() && !pc.copper.empty()) dst.copper = std::move(pc.copper);
                if (dst.holes.empty() && !pc.holes.empty()) dst.holes = std::move(pc.holes);
                return;
            }
            existing_by_uuid.emplace(pc.uuid, board.pad_clearances.size());
        }
        board.pad_clearances.push_back(std::move(pc));
    };

    for (std::size_t fi = 0; fi < pcb.footprints.size(); ++fi) {
        const KiCadFootprint& fp = pcb.footprints[fi];
        for (std::size_t pi = 0; pi < fp.pads.size(); ++pi) {
            const KiCadPad& pad = fp.pads[pi];
            const bool is_npth = (pad.pad_type == "np_thru_hole");
            const double local_clr = pad.effective_clearance_um(fp).value_or(0.0);
            const std::optional<Shape> hole_kicad = pad.hole_shape_world();
            const bool has_hole = hole_kicad.has_value();
            const bool npth_slot = is_npth && has_hole && norm(hole_kicad->a - hole_kicad->b) > kZeroGap;

            std::vector<int> pad_board_layers;
            if (!is_npth && pad.size_um.x > 0.0 && pad.size_um.y > 0.0) {
                const std::vector<std::string>& src_layers =
                    pad.has_layer_list ? pad.copper_layers
                                       : (pad.pad_type == "thru_hole" ? board_copper_names : pad.copper_layers);
                for (const std::string& cl : src_layers) {
                    const int li = resolve_board_copper_layer(board, pcb, cl);
                    if (li >= 0 &&
                        std::find(pad_board_layers.begin(), pad_board_layers.end(), li) == pad_board_layers.end()) {
                        pad_board_layers.push_back(li);
                    }
                }
            }

            auto land_covers_hole = [&]() -> bool {
                if (is_npth || static_cast<int>(pad_board_layers.size()) < nl) return false;
                if (pad.pad_shape != "circle" && pad.pad_shape != "rect" && pad.pad_shape != "oval" &&
                    pad.pad_shape != "roundrect") {
                    return false;
                }
                const double dx = pad.drill_size_um.x > 0.0 ? pad.drill_size_um.x : pad.drill_um;
                const double dy = pad.drill_size_um.y > 0.0 ? pad.drill_size_um.y : dx;
                const double ring = std::min(pad.size_um.x - dx, pad.size_um.y - dy) * 0.5 - norm(pad.drill_offset_um);
                return ring >= hole_margin;
            };

            const std::string base_uuid =
                !pad.uuid.empty() ? pad.uuid
                                  : ("native:" + fp.reference + ":" + std::to_string(fi) + ":" +
                                     pad.pad_number + ":" + std::to_string(pi));
            const int net_idx = is_npth ? -1 : resolve_board_net_index(board, pad.net_name);

            if (local_clr > 0.0) {
                PadClearance pc;
                pc.uuid = base_uuid;
                pc.net = net_idx;
                pc.floor = is_npth ? std::max(local_clr, hole_clearance_um) : local_clr;
                pc.npth_slot = npth_slot;

                if (!pad_board_layers.empty()) {
                    std::vector<Shape> kicad_shapes;
                    if (pad.pad_shape == "roundrect" && pad.roundrect_rratio && *pad.roundrect_rratio > 0.0) {
                        const Vec2 center = pad.position_um + kicad_rot_offset(pad.drill_offset_um, pad.rotation_deg);
                        const double radius =
                            std::min(pad.size_um.x, pad.size_um.y) * std::min(0.5, *pad.roundrect_rratio);
                        append_rounded_rect_shapes(center, pad.size_um, radius, pad.rotation_deg, kicad_shapes);
                    } else {
                        kicad_shapes.push_back(pad.copper_shape_world());
                    }
                    std::vector<Shape> dsn_shapes;
                    dsn_shapes.reserve(kicad_shapes.size());
                    for (const Shape& s : kicad_shapes) dsn_shapes.push_back(kicad_shape_to_dsn(s));
                    for (int li : pad_board_layers) {
                        for (const Shape& ds : dsn_shapes) pc.copper.push_back({li, ds});
                    }
                }
                if (has_hole) {
                    const Shape dsn_hole = kicad_shape_to_dsn(*hole_kicad);
                    if (!is_npth && hole_clearance_um > local_clr && !land_covers_hole()) {
                        PadClearance hpc;
                        hpc.uuid = base_uuid + ":hole";
                        hpc.net = net_idx;
                        hpc.floor = hole_clearance_um;
                        hpc.holes.push_back(dsn_hole);
                        upsert(std::move(hpc));
                    } else {
                        pc.holes.push_back(dsn_hole);
                    }
                }
                if (!pc.copper.empty() || !pc.holes.empty()) {
                    upsert(std::move(pc));
                }
            } else if (has_hole && (npth_slot || hole_clearance_um > 0.0) && !land_covers_hole()) {
                PadClearance pc;
                pc.uuid = base_uuid;
                pc.net = net_idx;
                pc.floor = hole_clearance_um;
                pc.npth_slot = npth_slot;
                pc.holes.push_back(kicad_shape_to_dsn(*hole_kicad));
                upsert(std::move(pc));
            }

            // Plan item 1107: preserve custom pad/footprint solder-mask opening clearance on
            // unnetted fiducial pads (and unnetted pads with explicit custom solder_mask_margin)
            // in native routing so foreign copper cannot enter the fiducial's mask aperture.
            if (!is_npth && !fp.allow_soldermask_bridges && !pad_board_layers.empty() &&
                pad.net_name.empty()) {
                auto lower_ascii = [](std::string_view s) {
                    std::string out;
                    out.reserve(s.size());
                    for (unsigned char c : s) out.push_back(static_cast<char>(std::tolower(c)));
                    return out;
                };
                const std::string fp_low = lower_ascii(fp.library_id);
                const std::string ref_low = lower_ascii(fp.reference);
                const bool is_fid =
                    pad.is_global_fiducial() || pad.is_local_fiducial() ||
                    fp_low.find("fiducial") != std::string::npos ||
                    (ref_low.rfind("fid", 0) == 0 &&
                     (ref_low.size() == 3 || std::isdigit(static_cast<unsigned char>(ref_low[3])) ||
                      ref_low[3] == '_' || ref_low[3] == '-'));
                const std::optional<double> custom_sm = pad.effective_solder_mask_margin_um(fp);
                if (is_fid || (custom_sm.has_value() && *custom_sm > 0.0)) {
                    const double sm_margin = custom_sm.value_or(pcb.pad_to_mask_clearance_um);
                    const double mask_reach = std::max(0.0, sm_margin + pcb.solder_mask_to_copper_clearance_um);
                    const double cu_floor = std::max(copper_floor, local_clr);
                    const std::array<std::pair<const char*, const char*>, 2> faces = {{
                        {"F.Mask", "F.Cu"},
                        {"B.Mask", "B.Cu"},
                    }};
                    for (const auto& [mask_l, cu_l] : faces) {
                        if (!pad.has_mask_layer(mask_l)) continue;
                        const int li = resolve_board_copper_layer(board, pcb, cu_l);
                        if (li < 0 || std::find(pad_board_layers.begin(), pad_board_layers.end(), li) ==
                                          pad_board_layers.end()) {
                            continue;
                        }
                        const bool tented = (std::string_view(cu_l) == "F.Cu")
                                                ? (pcb.via_defaults.tent_front == ViaFeature::Yes)
                                                : (pcb.via_defaults.tent_back == ViaFeature::Yes);
                        double via_reach = mask_reach;
                        if (!tented) {
                            via_reach = std::max(
                                via_reach,
                                std::max(pcb.solder_mask_min_width_um, pcb.solder_mask_to_copper_clearance_um) +
                                    sm_margin + pcb.pad_to_mask_clearance_um);
                        }
                        if (via_reach <= cu_floor + kZeroGap && mask_reach <= cu_floor + kZeroGap) continue;
                        const std::string ko_name = "hr_fid_mask:" + base_uuid + ":" + cu_l;
                        const bool already_present = std::any_of(
                            board.keepouts.begin(), board.keepouts.end(), [&](const Keepout& k) {
                                return k.kind == Keepout::Kind::Mask && k.layer == li && k.name == ko_name;
                            });
                        if (already_present) continue;
                        Keepout ko;
                        ko.layer = li;
                        ko.kind = Keepout::Kind::Mask;
                        ko.shape = kicad_shape_to_dsn(pad.copper_shape_world());
                        ko.name = ko_name;
                        ko.clearance = mask_reach;
                        ko.via_clearance = via_reach;
                        ko.allowed_net = -1;
                        ko.claimable = false;
                        board.keepouts.push_back(std::move(ko));
                    }
                }
            }
        }
    }
}

namespace {

bool point_strictly_on_board(const Board& b, Vec2 p) {
    if (!b.inside_outline(p) || b.dist_to_outline(p) <= kZeroGap) return false;
    for (const auto& cut : b.cutouts)
        if (dist_point_shape(p, cut) <= kZeroGap) return false;
    return true;
}

// Smallest positive distance t in (kZeroGap, max_t] where ray `origin + dir * t` intersects
// any edge of Board::boundaries, or `max_t` if none hits within max_t.
double ray_boundary_hit_dist(const Board& b, Vec2 origin, Vec2 dir, double max_t) {
    double best = max_t;
    for (const auto& poly : b.boundaries) {
        const std::size_t n = poly.size();
        for (std::size_t i = 0; i < n; ++i) {
            const Vec2 e0 = poly[i], e1 = poly[(i + 1) % n];
            const Vec2 ev = e1 - e0;
            const double denom = cross(dir, ev);
            if (std::fabs(denom) <= 1e-12) continue;
            const double t = cross(e0 - origin, ev) / denom;
            const double s = cross(e0 - origin, dir) / denom;
            if (t > kZeroGap && t < best && s >= -1e-9 && s <= 1.0 + 1e-9) best = t;
        }
    }
    return best;
}

// Given a boundary corner `v = poly[i]` with incident neighbours `prev` and `next` that lies
// strictly inside a shape with margin `pen > kZeroGap`, derive the exact interior angle-bisector
// direction (handles arbitrarily acute or reflex board corners without fixed angle probes).
bool vertex_bisector_enters_board(const Board& b, Vec2 prev, Vec2 v, Vec2 next, double pen) {
    if (!(pen > kZeroGap)) return false;
    const Vec2 d1 = prev - v;
    const Vec2 d2 = next - v;
    const double l1 = norm(d1), l2 = norm(d2);
    if (l1 <= kZeroGap || l2 <= kZeroGap) return false;
    const Vec2 u1{d1.x / l1, d1.y / l1};
    const Vec2 u2{d2.x / l2, d2.y / l2};
    Vec2 bis = u1 + u2;
    const double bl = norm(bis);
    if (bl <= 1e-9) return false;
    bis = bis * (1.0 / bl);
    const double max_step = std::min(0.9 * pen, 100.0);
    for (Vec2 dir : {bis, Vec2{-bis.x, -bis.y}}) {
        const double hit = ray_boundary_hit_dist(b, v, dir, max_step);
        if (hit > kZeroGap && point_strictly_on_board(b, v + dir * (0.5 * hit))) return true;
    }
    return false;
}

// Given a point `q` on boundary edge `[e0, e1]` that lies strictly inside a shape with margin
// `pen > kZeroGap` to the shape's rim, test whether stepping inward from `q` within the open
// ball of radius `pen` lands strictly inside the board (using exact ray-exit clamping so thin
// wedges and acute corners are never overshot).
bool edge_penetration_enters_board(const Board& b, Vec2 q, Vec2 e0, Vec2 e1, double pen) {
    if (!(pen > kZeroGap)) return false;
    const Vec2 ed = e1 - e0;
    const double elen = norm(ed);
    if (elen <= kZeroGap) return false;
    const Vec2 t_unit{ed.x / elen, ed.y / elen};
    const Vec2 n1{-t_unit.y, t_unit.x};
    const Vec2 n2{t_unit.y, -t_unit.x};
    const double max_step = std::min(0.9 * pen, 100.0);
    for (Vec2 ni : {n1, n2}) {
        const double hit = ray_boundary_hit_dist(b, q, ni, max_step);
        if (hit > kZeroGap && point_strictly_on_board(b, q + ni * (0.5 * hit))) return true;
    }
    return false;
}

// Exact geometric test for whether solid shape `s` has positive copper area strictly inside the
// board (inside Board::boundaries under even-odd and outside Board::cutouts).
bool shape_has_on_board_copper(const Board& b, const Shape& s) {
    switch (s.kind) {
        case Shape::Kind::Circle: {
            if (point_strictly_on_board(b, s.a)) return true;
            if (s.r <= kZeroGap) return false;
            for (const auto& poly : b.boundaries) {
                const std::size_t n = poly.size();
                for (std::size_t i = 0; i < n; ++i) {
                    const Vec2 e0 = poly[i], e1 = poly[(i + 1) % n];
                    const double dv = norm(s.a - e0);
                    if (dv < s.r - kZeroGap &&
                        vertex_bisector_enters_board(b, poly[(i + n - 1) % n], e0, e1, s.r - dv))
                        return true;
                    const Vec2 q = closest_point_on_segment(s.a, e0, e1);
                    const double d = norm(s.a - q);
                    if (d < s.r - kZeroGap && edge_penetration_enters_board(b, q, e0, e1, s.r - d)) return true;
                }
            }
            return false;
        }
        case Shape::Kind::Capsule: {
            if (point_strictly_on_board(b, s.a) || point_strictly_on_board(b, s.b) ||
                point_strictly_on_board(b, (s.a + s.b) * 0.5))
                return true;
            // Check centerline intersections chording across the board (even when r == 0).
            const Vec2 ab = s.b - s.a;
            const double ab_len = norm(ab);
            std::vector<double> ts{0.0, 1.0};
            for (const auto& poly : b.boundaries) {
                const std::size_t n = poly.size();
                for (std::size_t i = 0; i < n; ++i) {
                    const Vec2 e0 = poly[i], e1 = poly[(i + 1) % n];
                    if (s.r > kZeroGap) {
                        const double dv = dist_point_segment(e0, s.a, s.b);
                        if (dv < s.r - kZeroGap &&
                            vertex_bisector_enters_board(b, poly[(i + n - 1) % n], e0, e1, s.r - dv))
                            return true;
                        const auto [q, d] = closest_on_edge_to_segment(s.a, s.b, e0, e1);
                        if (d < s.r - kZeroGap && edge_penetration_enters_board(b, q, e0, e1, s.r - d)) return true;
                    }
                    if (ab_len > kZeroGap && segments_intersect(s.a, s.b, e0, e1)) {
                        const Vec2 ev = e1 - e0;
                        const double denom = cross(ab, ev);
                        if (std::fabs(denom) > 1e-12) {
                            const double t = cross(e0 - s.a, ev) / denom;
                            if (t > 0.0 && t < 1.0) ts.push_back(t);
                        }
                    }
                }
            }
            if (ts.size() > 2) {
                std::sort(ts.begin(), ts.end());
                for (std::size_t i = 0; i + 1 < ts.size(); ++i)
                    if (point_strictly_on_board(b, s.a + ab * (0.5 * (ts[i] + ts[i + 1])))) return true;
            }
            return false;
        }
        case Shape::Kind::Polygon: {
            const std::size_t n = s.pts.size();
            if (n == 0) return false;
            Vec2 cen{0.0, 0.0};
            for (Vec2 p : s.pts) {
                if (point_strictly_on_board(b, p)) return true;
                cen = cen + p;
            }
            cen = cen * (1.0 / static_cast<double>(n));
            if (point_in_shape(cen, s) && point_strictly_on_board(b, cen)) return true;
            // Check every polygon edge against all boundary edges for interior segments.
            for (std::size_t i = 0; i < n; ++i) {
                const Vec2 p0 = s.pts[i], p1 = s.pts[(i + 1) % n];
                const Vec2 d = p1 - p0;
                std::vector<double> ts{0.0, 1.0};
                for (const auto& poly : b.boundaries) {
                    const std::size_t m = poly.size();
                    for (std::size_t j = 0; j < m; ++j) {
                        const Vec2 e0 = poly[j], e1 = poly[(j + 1) % m];
                        if (!segments_intersect(p0, p1, e0, e1)) continue;
                        const Vec2 ev = e1 - e0;
                        const double denom = cross(d, ev);
                        if (std::fabs(denom) > 1e-12) {
                            const double t = cross(e0 - p0, ev) / denom;
                            if (t > 0.0 && t < 1.0) ts.push_back(t);
                        }
                    }
                }
                std::sort(ts.begin(), ts.end());
                for (std::size_t k = 0; k + 1 < ts.size(); ++k) {
                    if (point_strictly_on_board(b, p0 + d * (0.5 * (ts[k] + ts[k + 1])))) return true;
                }
            }
            // Check whether any board boundary edge or vertex enters the interior of polygon `s`.
            if (n >= 3) {
                for (const auto& poly : b.boundaries) {
                    const std::size_t m = poly.size();
                    for (std::size_t j = 0; j < m; ++j) {
                        const Vec2 e0 = poly[j], e1 = poly[(j + 1) % m];
                        const Vec2 ev = e1 - e0;
                        std::vector<double> ts{0.0, 1.0};
                        for (std::size_t i = 0; i < n; ++i) {
                            const Vec2 p0 = s.pts[i], p1 = s.pts[(i + 1) % n];
                            if (!segments_intersect(e0, e1, p0, p1)) continue;
                            const Vec2 d = p1 - p0;
                            const double denom = cross(ev, d);
                            if (std::fabs(denom) > 1e-12) {
                                const double t = cross(p0 - e0, d) / denom;
                                if (t > 0.0 && t < 1.0) ts.push_back(t);
                            }
                        }
                        std::sort(ts.begin(), ts.end());
                        for (std::size_t k = 0; k + 1 < ts.size(); ++k) {
                            const Vec2 mid = e0 + ev * (0.5 * (ts[k] + ts[k + 1]));
                            if (point_in_polygon(mid, s.pts)) {
                                const double pen = dist_point_polyline_closed(mid, s.pts);
                                if (pen > kZeroGap && edge_penetration_enters_board(b, mid, e0, e1, pen)) return true;
                            }
                        }
                        if (point_in_polygon(e0, s.pts)) {
                            const double pen = dist_point_polyline_closed(e0, s.pts);
                            if (pen > kZeroGap &&
                                (vertex_bisector_enters_board(b, poly[(j + m - 1) % m], e0, e1, pen) ||
                                 edge_penetration_enters_board(b, e0, e0, e1, pen)))
                                return true;
                        }
                    }
                }
            }
            return false;
        }
    }
    return false;
}

bool shape_touches_cutout_or_hole(const Board& b, const std::vector<uint8_t>& boundary_holes, const Shape& s) {
    for (const auto& cut : b.cutouts)
        if (dist_shape_shape(s, cut) <= kZeroGap) return true;
    for (std::size_t bi = 0; bi < b.boundaries.size(); ++bi) {
        if (!boundary_holes[bi]) continue;
        const auto& poly = b.boundaries[bi];
        const std::size_t n = poly.size();
        for (std::size_t i = 0; i < n; ++i)
            if (dist_segment_shape(poly[i], poly[(i + 1) % n], s) <= kZeroGap) return true;
    }
    return false;
}

double shape_dist_to_outer_boundaries(const Board& b, const std::vector<uint8_t>& boundary_holes, const Shape& s) {
    double best = 1e300;
    for (std::size_t bi = 0; bi < b.boundaries.size(); ++bi) {
        if (boundary_holes[bi]) continue;
        const auto& poly = b.boundaries[bi];
        const std::size_t n = poly.size();
        for (std::size_t i = 0; i < n; ++i)
            best = std::min(best, dist_segment_shape(poly[i], poly[(i + 1) % n], s));
    }
    return best;
}

std::pair<double, double> project_shape_on_axis(const Shape& s, Vec2 origin, Vec2 axis) {
    switch (s.kind) {
        case Shape::Kind::Circle: {
            const double c = dot(s.a - origin, axis);
            return {c - s.r, c + s.r};
        }
        case Shape::Kind::Capsule: {
            const double pa = dot(s.a - origin, axis);
            const double pb = dot(s.b - origin, axis);
            return {std::min(pa, pb) - s.r, std::max(pa, pb) + s.r};
        }
        case Shape::Kind::Polygon: {
            double lo = 1e300, hi = -1e300;
            for (Vec2 p : s.pts) {
                const double t = dot(p - origin, axis);
                lo = std::min(lo, t);
                hi = std::max(hi, t);
            }
            return {lo, hi};
        }
    }
    return {1e300, -1e300};
}

bool too_close_exact(double d, double need, double tol) { return d < need - tol || d <= kZeroGap; }

std::string describe_static(const Board& b, const std::string& what, int na, int nb) {
    std::ostringstream ss;
    ss << what << " between " << (na >= 0 && na < static_cast<int>(b.nets.size()) ? b.nets[na].name : std::string("<none>"))
       << " and " << (nb >= 0 && nb < static_cast<int>(b.nets.size()) ? b.nets[nb].name : std::string("<obstacle>"));
    return ss.str();
}

}  // namespace

std::vector<EdgePadOutlineWindow> edge_pad_outline_windows(const Board& b, double edge_clearance_um) {
    std::vector<EdgePadOutlineWindow> out;
    if (b.boundaries.empty()) return out;
    const std::vector<uint8_t> boundary_holes = classify_boundary_holes(b);
    const double clear = std::max(0.0, edge_clearance_um);
    for (std::size_t pi = 0; pi < b.pads.size(); ++pi) {
        const Pad& pad = b.pads[pi];
        if (pad.net < 0) continue;
        for (const LayerShape& c : pad.copper) {
            if (shape_touches_cutout_or_hole(b, boundary_holes, c.shape)) continue;
            const double d = shape_dist_to_outer_boundaries(b, boundary_holes, c.shape);
            if (d > clear + kZeroGap) continue;
            if (!shape_has_on_board_copper(b, c.shape)) continue;

            const Box pb = c.shape.bbox();
            Box win = pb;
            const Vec2 pb_center{(pb.x0 + pb.x1) * 0.5, (pb.y0 + pb.y1) * 0.5};
            for (std::size_t bi = 0; bi < b.boundaries.size(); ++bi) {
                if (boundary_holes[bi]) continue;
                const auto& poly = b.boundaries[bi];
                const std::size_t n = poly.size();
                for (std::size_t i = 0; i < n; ++i) {
                    const Vec2 e0 = poly[i], e1 = poly[(i + 1) % n];
                    if (dist_segment_shape(e0, e1, c.shape) > clear + kZeroGap) continue;
                    const Vec2 ed = e1 - e0;
                    const double elen = norm(ed);
                    if (elen <= kZeroGap) continue;
                    const double t = std::clamp(dot(pb_center - e0, ed) / dot(ed, ed), 0.0, 1.0);
                    const Vec2 anchor = e0 + ed * t;
                    const Vec2 n1{-ed.y / elen, ed.x / elen};
                    const Vec2 n2{ed.y / elen, -ed.x / elen};
                    for (Vec2 ni : {n1, n2}) {
                        bool inward = false;
                        for (double step : {1.0, 0.1, 0.01}) {
                            if (b.inside_outline(anchor + ni * step)) {
                                inward = true;
                                break;
                            }
                        }
                        if (inward) {
                            const Vec2 shift = ni * clear;
                            win.add(Vec2{pb.x0, pb.y0} + shift);
                            win.add(Vec2{pb.x1, pb.y0} + shift);
                            win.add(Vec2{pb.x1, pb.y1} + shift);
                            win.add(Vec2{pb.x0, pb.y1} + shift);
                        }
                    }
                }
            }
            EdgePadOutlineWindow w;
            w.pad = static_cast<int>(pi);
            w.net = pad.net;
            w.layer = c.layer;
            w.pad_shape = c.shape;
            w.window = win;
            w.crosses_outline = (d <= kZeroGap);
            out.push_back(std::move(w));
        }
    }
    return out;
}

namespace {

// Clip segment `[a, b]` to the convex sub-interval where `dist_point_segment(p, edge_a, edge_b) <= thresh`.
// Rejects disjoint segment/edge bounding boxes in O(1) before running ternary search.
// Returns true and appends the clipped endpoints to `probes` if any point on `[a, b]` enters the band.
bool collect_segment_band_probes(Vec2 a, Vec2 b, Vec2 edge_a, Vec2 edge_b, double thresh, std::vector<Vec2>& probes) {
    if (thresh < 0.0) return false;
    if (std::max(a.x, b.x) + thresh < std::min(edge_a.x, edge_b.x) ||
        std::max(edge_a.x, edge_b.x) + thresh < std::min(a.x, b.x) ||
        std::max(a.y, b.y) + thresh < std::min(edge_a.y, edge_b.y) ||
        std::max(edge_a.y, edge_b.y) + thresh < std::min(a.y, b.y))
        return false;
    const Vec2 ab = b - a;
    if (norm(ab) <= kZeroGap) {
        if (dist_point_segment(a, edge_a, edge_b) <= thresh) {
            probes.push_back(a);
            return true;
        }
        return false;
    }
    auto f = [&](double t) { return dist_point_segment(a + ab * t, edge_a, edge_b); };
    double lo = 0.0, hi = 1.0;
    for (int it = 0; it < 48; ++it) {
        const double m1 = lo + (hi - lo) / 3.0;
        const double m2 = hi - (hi - lo) / 3.0;
        if (f(m1) < f(m2)) hi = m2;
        else lo = m1;
    }
    const double t_mid = 0.5 * (lo + hi);
    if (f(t_mid) > thresh) return false;
    double t0 = 0.0;
    if (f(0.0) > thresh) {
        double a0 = 0.0, b0 = t_mid;
        for (int it = 0; it < 44; ++it) {
            const double m = 0.5 * (a0 + b0);
            if (f(m) <= thresh) b0 = m;
            else a0 = m;
        }
        t0 = b0;
    }
    double t1 = 1.0;
    if (f(1.0) > thresh) {
        double a1 = t_mid, b1 = 1.0;
        for (int it = 0; it < 44; ++it) {
            const double m = 0.5 * (a1 + b1);
            if (f(m) <= thresh) a1 = m;
            else b1 = m;
        }
        t1 = a1;
    }
    probes.push_back(a + ab * t0);
    probes.push_back(a + ab * t1);
    return true;
}

bool is_convex_polygon(const std::vector<Vec2>& pts) {
    const std::size_t n = pts.size();
    if (n < 3) return false;
    int sign = 0;
    for (std::size_t i = 0; i < n; ++i) {
        const Vec2 a = pts[i];
        const Vec2 b = pts[(i + 1) % n];
        const Vec2 c = pts[(i + 2) % n];
        const double z = cross(b - a, c - b);
        if (std::fabs(z) <= 1e-9) continue;
        const int s = (z > 0.0) ? 1 : -1;
        if (sign == 0) sign = s;
        else if (s != sign) return false;
    }
    return sign != 0;
}

bool disk_wholly_in_shape(Vec2 center, double r, const Shape& pad, double tol) {
    if (!pad.holes.empty()) return false;
    switch (pad.kind) {
        case Shape::Kind::Circle:
            return norm(center - pad.a) + r <= pad.r + tol;
        case Shape::Kind::Capsule:
            return dist_point_segment(center, pad.a, pad.b) + r <= pad.r + tol;
        case Shape::Kind::Polygon:
            if (pad.pts.size() < 3 || !point_in_polygon(center, pad.pts)) return false;
            return dist_point_polyline_closed(center, pad.pts) >= r - tol;
    }
    return false;
}

// Exact analytical proof that every off-board point of disk `(center, r)` lies inside `pad`.
// Uses exact circle-outline arc decomposition plus the exact radial/normal support maximizers
// of Circle, Capsule, and convex Polygon pads (conservatively rejects non-convex polygons unless
// wholly contained).
bool disk_off_board_in_pad(const Board& b, Vec2 center, double r, const Shape& pad) {
    constexpr double kTol = 1e-3;
    constexpr double kPi = 3.14159265358979323846;
    constexpr double kTwoPi = 2.0 * kPi;
    if (disk_wholly_in_shape(center, r, pad, kTol)) return true;
    if (r <= kZeroGap) return dist_point_shape(center, pad) <= kTol;
    if (!pad.holes.empty()) return false;
    if (pad.kind == Shape::Kind::Polygon && !is_convex_polygon(pad.pts)) return false;

    const bool center_in = b.inside_outline(center);
    if (!center_in && dist_point_shape(center, pad) > kTol) return false;

    // Collect all exact angles where Circle(center, r) crosses any edge of Board::boundaries.
    std::vector<double> angs;
    for (const auto& poly : b.boundaries) {
        const std::size_t n = poly.size();
        for (std::size_t i = 0; i < n; ++i) {
            const Vec2 e0 = poly[i], e1 = poly[(i + 1) % n];
            if (std::max(e0.x, e1.x) + r + kTol < center.x || std::min(e0.x, e1.x) - r - kTol > center.x ||
                std::max(e0.y, e1.y) + r + kTol < center.y || std::min(e0.y, e1.y) - r - kTol > center.y)
                continue;
            // An entire outline loop can fit inside the disk without a rim intersection.
            if (norm(e0 - center) < r - kTol && dist_point_shape(e0, pad) > kTol) return false;
            const Vec2 d = e1 - e0;
            const double A = dot(d, d);
            if (A <= 0.0) continue;
            const Vec2 f = e0 - center;
            const double B = dot(f, d);
            const double C = dot(f, f) - r * r;
            const double disc = B * B - A * C;
            if (disc < 0.0) continue;
            const double sd = std::sqrt(disc);
            for (double s : {(-B - sd) / A, (-B + sd) / A}) {
                if (s >= -1e-9 && s <= 1.0 + 1e-9) {
                    const Vec2 pt = e0 + d * std::clamp(s, 0.0, 1.0);
                    double ang = std::atan2(pt.y - center.y, pt.x - center.x);
                    if (ang < 0.0) ang += kTwoPi;
                    angs.push_back(ang);
                }
            }
        }
    }
    std::sort(angs.begin(), angs.end());
    std::vector<double> uniq;
    for (double a : angs)
        if (uniq.empty() || a - uniq.back() > 1e-9) uniq.push_back(a);
    if (uniq.size() >= 2 && uniq.front() + kTwoPi - uniq.back() <= 1e-9) uniq.pop_back();

    if (uniq.size() < 2) {
        // Probe away from a possible tangent. A disk can enclose the entire board.
        const double angle = uniq.empty() ? 0 : uniq.front() + kPi;
        return b.inside_outline(center + Vec2{r * std::cos(angle), r * std::sin(angle)});
    }

    // Exact maximizer directions of distance-to-pad on Circle(center, r).
    std::vector<double> max_angs;
    auto push_dir = [&](Vec2 v) {
        if (norm(v) <= kZeroGap) return;
        double a = std::atan2(v.y, v.x);
        if (a < 0.0) a += kTwoPi;
        max_angs.push_back(a);
    };
    if (pad.kind == Shape::Kind::Circle) {
        push_dir(center - pad.a);
    } else if (pad.kind == Shape::Kind::Capsule) {
        push_dir(center - pad.a);
        push_dir(center - pad.b);
        const Vec2 ab = pad.b - pad.a;
        push_dir({-ab.y, ab.x});
        push_dir({ab.y, -ab.x});
    } else {
        const std::size_t m = pad.pts.size();
        for (std::size_t i = 0; i < m; ++i) {
            const Vec2 e = pad.pts[(i + 1) % m] - pad.pts[i];
            push_dir({-e.y, e.x});
            push_dir({e.y, -e.x});
        }
    }

    auto rim_pt = [&](double ang) { return Vec2{center.x + r * std::cos(ang), center.y + r * std::sin(ang)}; };
    auto angle_in_arc = [&](double ang, double a0, double a1) {
        double d = std::fmod(ang - a0, kTwoPi);
        if (d < 0.0) d += kTwoPi;
        return d <= (a1 - a0) + 1e-9;
    };

    for (std::size_t k = 0; k < uniq.size(); ++k) {
        const double a0 = uniq[k];
        const double a1 = (k + 1 < uniq.size()) ? uniq[k + 1] : (uniq[0] + kTwoPi);
        const double amid = 0.5 * (a0 + a1);
        const Vec2 pmid = rim_pt(amid);
        if (b.inside_outline(pmid)) continue;
        if (dist_point_shape(rim_pt(a0), pad) > kTol || dist_point_shape(rim_pt(a1), pad) > kTol ||
            dist_point_shape(pmid, pad) > kTol)
            return false;
        for (double ma : max_angs) {
            if (angle_in_arc(ma, a0, a1) && dist_point_shape(rim_pt(ma), pad) > kTol) return false;
        }
    }
    return true;
}

// The sweep consists of two disks and a rectangle. For a convex pad it suffices to
// check the vertices of each off-board part of the rectangle. The disks cover its
// corners. Clip each outline edge to the rectangle to get all other vertices.
bool sweep_off_board_in_pad(const Board& b, Vec2 a, Vec2 end, double r, const Shape& pad) {
    constexpr double kTol = 1e-3;
    if (!pad.holes.empty() || (pad.kind == Shape::Kind::Polygon && !is_convex_polygon(pad.pts))) return false;
    if (!disk_off_board_in_pad(b, a, r, pad) || !disk_off_board_in_pad(b, end, r, pad)) return false;
    const Vec2 axis = end - a;
    const double length = norm(axis);
    if (length <= kZeroGap || r <= kZeroGap) return true;
    const Vec2 along = axis * (1.0 / length);
    const Vec2 across{-along.y, along.x};
    const Box box = Shape::capsule(a, end, r).bbox();
    for (const auto& poly : b.boundaries) {
        for (std::size_t i = 0; i < poly.size(); ++i) {
            const Vec2 p = poly[i], q = poly[(i + 1) % poly.size()];
            if (std::max(p.x, q.x) < box.x0 || std::min(p.x, q.x) > box.x1 ||
                std::max(p.y, q.y) < box.y0 || std::min(p.y, q.y) > box.y1) continue;
            const Vec2 d = q - p;
            double lo = 0, hi = 1;
            auto clip = [&](Vec2 unit, double low, double high) {
                const double start = dot(p - a, unit), delta = dot(d, unit);
                if (delta == 0) return low <= start && start <= high;
                const double t0 = (low - start) / delta, t1 = (high - start) / delta;
                lo = std::max(lo, std::min(t0, t1));
                hi = std::min(hi, std::max(t0, t1));
                return lo <= hi;
            };
            if (!clip(along, 0, length) || !clip(across, -r, r)) continue;
            if (dist_point_shape(p + d * lo, pad) > kTol || dist_point_shape(p + d * hi, pad) > kTol)
                return false;
        }
    }
    return true;
}

// Check that every off-board copper point of the disk `(center, r)` (including outward end caps
// protruding across any outline edge) is proven to lie inside a single matching EdgePadOutlineWindow.
bool disk_off_board_ok(const Board& b, const std::vector<EdgePadOutlineWindow>& windows, int net, int layer, bool via,
                       Vec2 center, double r) {
    constexpr double kTol = 1e-3;
    if (b.inside_outline(center) && b.dist_to_outline(center) >= r - kTol) return true;
    if (via) return false;
    for (const EdgePadOutlineWindow& w : windows) {
        if (w.net != net) continue;
        if (layer >= 0 && w.layer >= 0 && w.layer != layer) continue;
        if (disk_off_board_in_pad(b, center, r, w.pad_shape)) return true;
    }
    return false;
}

// Validate that a segment `[a, b]` (with optional copper radius `r`) has no off-board centerline
// or outward copper outside a matching EdgePadOutlineWindow.
bool segment_off_board_ok(const Board& b, const std::vector<EdgePadOutlineWindow>& windows, int net, int layer,
                          bool via, Vec2 a, Vec2 b_pt, double r) {
    constexpr double kTol = 1e-3;
    if (!disk_off_board_ok(b, windows, net, layer, via, a, r)) return false;
    const Vec2 ab = b_pt - a;
    if (norm(ab) <= kZeroGap) return true;
    if (!disk_off_board_ok(b, windows, net, layer, via, b_pt, r)) return false;

    // 1. Split centerline [a, b] against all boundary edges: every off-board sub-segment must lie
    //    inside one matching pad wherever its copper extends off the board.
    std::vector<double> ts{0.0, 1.0};
    for (const auto& poly : b.boundaries) {
        const std::size_t n = poly.size();
        for (std::size_t i = 0; i < n; ++i) {
            const Vec2 e0 = poly[i], e1 = poly[(i + 1) % n];
            if (!segments_intersect(a, b_pt, e0, e1)) continue;
            const Vec2 ev = e1 - e0;
            const double denom = cross(ab, ev);
            if (std::fabs(denom) > 1e-12) {
                const double t = cross(e0 - a, ev) / denom;
                if (t > 1e-9 && t < 1.0 - 1e-9) ts.push_back(t);
            }
        }
    }
    std::sort(ts.begin(), ts.end());
    for (std::size_t k = 0; k + 1 < ts.size(); ++k) {
        if (ts[k + 1] - ts[k] <= 1e-12) continue;
        const Vec2 p0 = a + ab * ts[k];
        const Vec2 p1 = a + ab * ts[k + 1];
        const Vec2 mid = (p0 + p1) * 0.5;
        if (b.inside_outline(mid)) continue;
        if (via) return false;
        bool covered = false;
        for (const EdgePadOutlineWindow& w : windows) {
            if (w.net != net) continue;
            if (layer >= 0 && w.layer >= 0 && w.layer != layer) continue;
            if (sweep_off_board_in_pad(b, p0, p1, r, w.pad_shape)) {
                covered = true;
                break;
            }
        }
        if (!covered) return false;
    }

    // 2. Check any interior sub-segment where an on-board centerline passes within r of an edge
    //    so its side copper bulges off-board across that boundary edge (disjoint bboxes rejected
    //    in O(1) inside collect_segment_band_probes()).
    if (r > kZeroGap) {
        std::vector<Vec2> bulge;
        for (const auto& poly : b.boundaries) {
            const std::size_t n = poly.size();
            for (std::size_t i = 0; i < n; ++i) {
                bulge.clear();
                if (!collect_segment_band_probes(a, b_pt, poly[i], poly[(i + 1) % n], r - kTol, bulge)) continue;
                bool covered = false;
                const Vec2 q0 = bulge[0];
                const Vec2 q1 = bulge.size() >= 2 ? bulge[1] : bulge[0];
                for (const EdgePadOutlineWindow& w : windows) {
                    if (w.net != net) continue;
                    if (layer >= 0 && w.layer >= 0 && w.layer != layer) continue;
                    if (sweep_off_board_in_pad(b, q0, q1, r, w.pad_shape)) {
                        covered = true;
                        break;
                    }
                }
                if (!covered) return false;
            }
        }
    }
    return true;
}

}  // namespace

bool shape_outline_ok_with_windows(const Board& b, const std::vector<EdgePadOutlineWindow>& windows, int net,
                                   int layer, bool via, const Shape& shape) {
    if (shape.kind == Shape::Kind::Circle)
        return disk_off_board_ok(b, windows, net, layer, via, shape.a, shape.r);
    if (shape.kind == Shape::Kind::Capsule)
        return segment_off_board_ok(b, windows, net, layer, via, shape.a, shape.b, shape.r);
    const std::size_t n = shape.pts.size();
    for (std::size_t i = 0; i < n; ++i) {
        if (!segment_off_board_ok(b, windows, net, layer, via, shape.pts[i], shape.pts[(i + 1) % n], 0.0))
            return false;
    }
    return true;
}

bool edge_window_exempts(const std::vector<EdgePadOutlineWindow>& windows, int net, int layer, bool via,
                         const Shape& shape, Vec2 edge_a, Vec2 edge_b, double edge_clearance_um) {
    constexpr double kTol = 1e-3;
    if (via || net < 0 || windows.empty()) return false;
    const Vec2 ed = edge_b - edge_a;
    const double elen = norm(ed);
    if (elen <= kZeroGap) return false;
    const Vec2 T{ed.x / elen, ed.y / elen};
    const double clear = std::max(0.0, edge_clearance_um);

    // Collect the clipped endpoints of every sub-region of `shape` that enters within
    // edge_clearance_um of `[edge_a, edge_b]`.
    std::vector<Vec2> probes;
    double sr = 0.0;
    if (shape.kind == Shape::Kind::Circle) {
        sr = shape.r;
        probes.push_back(shape.a);
    } else if (shape.kind == Shape::Kind::Capsule) {
        sr = shape.r;
        if (!collect_segment_band_probes(shape.a, shape.b, edge_a, edge_b, sr + clear + kZeroGap, probes))
            return false;
    } else {
        const std::size_t n = shape.pts.size();
        for (std::size_t i = 0; i < n; ++i)
            collect_segment_band_probes(shape.pts[i], shape.pts[(i + 1) % n], edge_a, edge_b, clear + kZeroGap, probes);
        if (point_in_shape(edge_a, shape)) probes.push_back(edge_a);
        if (point_in_shape(edge_b, shape)) probes.push_back(edge_b);
        if (probes.empty()) return false;
    }

    const Shape edge_seg = Shape::capsule(edge_a, edge_b, 0.0);
    const double shape_edge_dist = dist_shape_shape(shape, edge_seg);

    for (const EdgePadOutlineWindow& w : windows) {
        if (w.net != net) continue;
        if (layer >= 0 && w.layer >= 0 && w.layer != layer) continue;
        const double pad_edge_dist = dist_segment_shape(edge_a, edge_b, w.pad_shape);
        if (pad_edge_dist > clear + kZeroGap) continue;
        // A pad can cross another edge at a corner. Only this edge sets the inward limit.
        if (pad_edge_dist > kZeroGap && shape_edge_dist < pad_edge_dist - kTol) continue;
        const auto [t_min, t_max] = project_shape_on_axis(w.pad_shape, edge_a, T);
        const Box win = w.window.inflated(sr + kTol);
        bool all_inside = true;
        for (Vec2 p : probes) {
            const double tp = dot(p - edge_a, T);
            if (tp - sr < t_min - kTol || tp + sr > t_max + kTol || !win.contains(p) ||
                dist_point_shape(p, w.pad_shape) > sr + clear + kTol) {
                all_inside = false;
                break;
            }
        }
        if (all_inside) return true;
    }
    return false;
}

void StaticChecker::check_with_edge_windows(int net, int layer, bool via, const Shape& shape, double drill,
                                            const std::vector<EdgePadOutlineWindow>& windows,
                                            std::vector<Violation>& out) const {
    if (windows.empty()) {
        check(net, layer, via, shape, drill, out);
        return;
    }
    constexpr double kTol = 1e-3;
    const Board& b = b_;
    const RouterOptions& opt = opt_;
    const double c = net_clearance(b, net, opt);
    const PolicyContext* pol = policy_ptr_;
    const double pol_extra = (pol && pol->active)
                                 ? std::max(pol->global_max_hard_ka, pol->global_max_dru_clearance) + opt.clearance_margin_um
                                 : 0.0;
    const Box q = shape.bbox().inflated(std::max(max_c_, pol_extra) + 1);
    if (!b.boundaries.empty() && !shape_outline_ok_with_windows(b, windows, net, layer, via, shape)) {
        const Vec2 probe = shape.kind == Shape::Kind::Polygon && !shape.pts.empty() ? shape.pts[0] : shape.a;
        out.push_back({describe_static(b, "copper outside board outline", net, -1), net, -1, probe});
    }
    if (pol && pol->active) {
        if (!via && layer >= 0 && !pol->is_layer_allowed(net, layer)) {
            out.push_back({describe_static(b, "wire on forbidden layer", net, -1), net, -1, shape.a});
        }
        if (pol->dru_active) {
            std::string dru_reason;
            if (via) {
                const int l0 = layer >= 0 ? layer : 0;
                const int l1 = layer >= 0 ? layer : std::max(0, static_cast<int>(b.layers.size()) - 1);
                if (!pol->check_dru_via(net, shape.a, shape.r * 2.0, drill, l0, l1, ViaKind::Through,
                                        opt.clearance_margin_um, &dru_reason)) {
                    out.push_back({describe_static(b, dru_reason, net, -1), net, -1, shape.a});
                }
            } else if (layer >= 0) {
                const Vec2 sa = shape.a;
                const Vec2 sb = shape.kind == Shape::Kind::Capsule ? shape.b : shape.a;
                if (!pol->check_dru_segment(net, layer, sa, sb, shape.r * 2.0, opt.clearance_margin_um, &dru_reason)) {
                    out.push_back({describe_static(b, dru_reason, net, -1), net, -1, sa});
                }
            }
        }
    }
    sidx_->query(q, [&](int si) {
        const StaticItem& s = statics_[si];
        if (layer >= 0 && s.layer >= 0 && s.layer != layer) return;
        double need = 0;
        switch (s.kind) {
            case StaticItem::Kind::Edge:
                need = opt.edge_clearance_um;
                break;
            case StaticItem::Kind::Keepout:
                need = s.rule_area ? s.clearance : c;
                break;
            case StaticItem::Kind::WireKeepout:
                if (via) return;
                need = s.rule_area ? s.clearance : c;
                break;
            case StaticItem::Kind::ViaKeepout:
                if (!via) return;
                need = s.rule_area ? s.clearance : c;
                break;
            case StaticItem::Kind::MaskKeepout:
                if (s.net == net && s.net >= 0) return;
                need = via ? std::max(s.clearance, s.mask_via_clearance) : s.clearance;
                break;
            case StaticItem::Kind::Pad:
            case StaticItem::Kind::FixedCopper: {
                const bool same = s.net == net;
                const HoleSpacingScope scope{{shape.a, shape.r}, {s.shape.a, s.via_radius},
                    layer >= 0 ? layer : s.drill_first, layer >= 0 ? layer : s.drill_last};
                const double gap = pol && via && drill > 0 && s.drill > 0
                    ? scope.minimum(*pol, same, opt.hole_gap(same), opt.clearance_margin_um)
                    : opt.hole_gap(same);
                if (via && drill > 0 && s.drill > 0 &&
                    norm(shape.a - s.shape.a) < (drill + s.drill) / 2 + gap - kTol) {
                    out.push_back({describe_static(b, "via holes too close", net, s.net), net, s.net, shape.a});
                    return;
                }
                if (s.pad_hole && via && drill > 0 &&
                    dist_point_shape(shape.a, s.shape) < drill / 2 + gap - kTol) {
                    out.push_back({describe_static(b, "via hole too close to pad hole", net, s.net), net, s.net, shape.a});
                    return;
                }
                if (s.net == net && s.net >= 0) {
                    if (via && s.multilayer && dist_shape_shape(shape, s.shape) < kTol)
                        out.push_back({describe_static(b, via_on_pad_reason(b), net, s.net), net, s.net,
                                       shape.a});
                    return;
                }
                need = std::max(c, s.clearance);
                if (pol && pol->active) {
                    const int nl = static_cast<int>(b.layers.size());
                    const int l_lo = layer >= 0 ? layer : (s.layer >= 0 ? s.layer : 0);
                    const int l_hi = layer >= 0 ? layer : (s.layer >= 0 ? s.layer : std::max(0, nl - 1));
                    const DruItemType ta = via ? DruItemType::Via : DruItemType::Track;
                    const DruItemType tb =
                        static_item_dru_type(s.kind, s.multilayer, s.is_fixed_via, s.drill, s.pad_hole);
                    need = pol->effective_pair_clearance_span(net, s.net, l_lo, l_hi, shape, s.shape, need,
                                                              opt.clearance_margin_um, ta, tb);
                }
                break;
            }
        }
        const double d = dist_shape_shape(shape, s.shape);
        if (too_close_exact(d, need, kTol)) {
            if (s.kind == StaticItem::Kind::Edge && !s.is_cutout && s.shape.kind == Shape::Kind::Capsule &&
                edge_window_exempts(windows, net, layer, via, shape, s.shape.a, s.shape.b, opt.edge_clearance_um))
                return;
            std::ostringstream ss;
            ss << "clearance " << d << " um < " << need << " um";
            out.push_back({describe_static(b, ss.str(), net, s.net), net, s.net, shape.a});
        } else if (via && drill > 0 && !s.rule_area && s.kind != StaticItem::Kind::Edge && s.kind != StaticItem::Kind::ViaKeepout &&
                   s.kind != StaticItem::Kind::WireKeepout && s.kind != StaticItem::Kind::MaskKeepout &&
                   dist_point_shape(shape.a, s.shape) < drill / 2 + std::max(opt.hole_clearance_um, s.pad_floor) - kTol) {
            out.push_back({describe_static(b, "via hole too close to copper", net, s.net), net, s.net, shape.a});
        }
    });
}

static double bounded_bucket_grid(const Box& area, double bucket, int& nx, int& ny, double limit) {
    if (!(bucket > 0) || !std::isfinite(bucket)) bucket = 1000;
    const double w = area.x1 - area.x0, h = area.y1 - area.y0;
    nx = ny = 1;
    if (!std::isfinite(w) || !std::isfinite(h) || w < 0 || h < 0) return bucket;
    // Counted in doubles: an extent of many kilometres must not overflow an int on the way.
    auto count = [&](double extent) { return std::ceil(extent / bucket) + 1; };
    while (count(w) * count(h) > limit) bucket *= 2;
    nx = static_cast<int>(count(w));
    ny = static_cast<int>(count(h));
    return bucket;
}

double bucket_grid(const Box& area, double bucket, int& nx, int& ny) {
    return bounded_bucket_grid(area, bucket, nx, ny, kMaxBuckets);
}

DynamicBuckets::DynamicBuckets(const Box& area, double bucket)
    : area_(area), pitch_(bucket_grid(area, bucket, nx_, ny_)) {
    pages_.resize((static_cast<std::size_t>(nx_) * ny_ + kPage - 1) / kPage);
}

void DynamicBuckets::add(const Box& box, int id) {
    visit(box, [&](std::size_t page, int first, int last) {
        auto& cells = pages_[page];
        if (!cells) cells = std::make_unique<Cell[]>(kPage);
        for (int i = first; i <= last; ++i) cells[i].push_back(id);
    });
}

std::size_t DynamicBuckets::storage_bytes() const {
    std::size_t bytes = pages_.capacity() * sizeof(pages_[0]);
    for (const auto& cells : pages_) {
        if (!cells) continue;
        bytes += kPage * sizeof(Cell);
        for (int i = 0; i < kPage; ++i) bytes += cells[i].capacity() * sizeof(int);
    }
    return bytes;
}

void SpatialIndex::build(const std::vector<Box>& boxes, double bucket) {
    // A rebuild with fewer items must release the previous board's storage.
    if (boxes.size() < boxes_.capacity() / 2) std::vector<Box>().swap(boxes_);
    boxes_ = boxes;
    area_ = Box{};
    for (const auto& b : boxes_) area_.add(b);
    if (area_.empty()) area_ = Box{0, 0, 1, 1};
    // Allow 16 offsets per item (64 bytes), with a small floor for tiny boards.
    // Double the pitch as before so an outlier cannot force a large empty table.
    const double limit = std::clamp(16.0 * static_cast<double>(boxes.size()), 64.0, kMaxBuckets);
    visit_pitch_ = bucket_grid(area_, bucket, visit_nx_, visit_ny_);
    bucket_ = visit_pitch_;
    nx_ = visit_nx_;
    ny_ = visit_ny_;
    if (nx_ * ny_ > limit) bucket_ = bounded_bucket_grid(area_, visit_pitch_, nx_, ny_, limit);
    const std::size_t ncells = static_cast<std::size_t>(nx_) * ny_;
    cell_off_ = std::vector<uint32_t>(ncells + 1, 0u);
    own_ = QueryScratch{};
    for (std::size_t i = 0; i < boxes_.size(); ++i) {
        const Box& b = boxes_[i];
        if (b.empty()) continue;
        const int x0 = cx(b.x0), x1 = cx(b.x1), y0 = cy(b.y0), y1 = cy(b.y1);
        for (int y = y0; y <= y1; ++y) {
            const std::size_t row = static_cast<std::size_t>(y) * nx_;
            for (int x = x0; x <= x1; ++x) ++cell_off_[row + static_cast<std::size_t>(x) + 1];
        }
    }
    for (std::size_t c = 0; c < ncells; ++c) cell_off_[c + 1] += cell_off_[c];
    if (cell_off_[ncells] < cell_items_.capacity() / 2) std::vector<int>().swap(cell_items_);
    cell_items_.resize(cell_off_[ncells]);
    std::vector<uint32_t> cur = cell_off_;
    for (std::size_t i = 0; i < boxes_.size(); ++i) {
        const Box& b = boxes_[i];
        if (b.empty()) continue;
        const int x0 = cx(b.x0), x1 = cx(b.x1), y0 = cy(b.y0), y1 = cy(b.y1);
        for (int y = y0; y <= y1; ++y) {
            const std::size_t row = static_cast<std::size_t>(y) * nx_;
            for (int x = x0; x <= x1; ++x)
                cell_items_[cur[row + static_cast<std::size_t>(x)]++] = static_cast<int>(i);
        }
    }
}

// A larger bucket can change which item an early-exit query sees first.
// The original row-major scan first saw each hit at the lower corner of
// its intersection with q. Items in that bucket were in input order.
void SpatialIndex::collect_ordered(const Box& q, QueryScratch& s) const {
    s.ordered.clear();
    visit(q, s, [&](int i) {
        const Box& b = boxes_[i];
        const int x = std::clamp(floor_to_cell((std::max(q.x0, b.x0) - area_.x0) / visit_pitch_), 0, visit_nx_ - 1);
        const int y = std::clamp(floor_to_cell((std::max(q.y0, b.y0) - area_.y0) / visit_pitch_), 0, visit_ny_ - 1);
        s.ordered.emplace_back(y * visit_nx_ + x, i);
    });
    std::sort(s.ordered.begin(), s.ordered.end());
}

int SpatialIndex::cx(double x) const {
    int v = floor_to_cell((x - area_.x0) / bucket_);
    return std::clamp(v, 0, nx_ - 1);
}

int SpatialIndex::cy(double y) const {
    int v = floor_to_cell((y - area_.y0) / bucket_);
    return std::clamp(v, 0, ny_ - 1);
}

void build_obstacle_zone_keepouts(const Board& board, std::size_t plane_count,
                                  std::vector<Keepout>& out_keepouts,
                                  std::vector<std::string>* out_notes) {
    const int nl = static_cast<int>(board.layers.size());
    if (plane_count == 0 || nl <= 0) return;
    const Box board_bb = board.outline_bbox();
    const double board_area = board_bb.empty() ? 0.0 : (board_bb.x1 - board_bb.x0) * (board_bb.y1 - board_bb.y0);
    auto poly_area = [](const std::vector<Vec2>& pts) {
        if (pts.size() < 3) return 0.0;
        double a = 0.0;
        for (std::size_t i = 0; i < pts.size(); ++i) {
            const Vec2& p = pts[i];
            const Vec2& q = pts[(i + 1) % pts.size()];
            a += p.x * q.y - q.x * p.y;
        }
        return std::abs(0.5 * a);
    };
    for (std::size_t pi = 0; pi < plane_count && pi < board.planes.size(); ++pi) {
        const Plane& pl = board.planes[pi];
        if (pl.outline.size() < 3 || pl.layer < 0 || pl.layer >= nl) continue;
        const bool is_inner = (pl.layer > 0 && pl.layer < nl - 1);
        const double zarea = poly_area(pl.outline);
        bool encloses_foreign_tht_pad = false;
        bool encloses_foreign_sole_layer_pad = false;
        std::string stranded_pad_label;
        for (const Pad& pad : board.pads) {
            if (pad.net == pl.net && pl.net >= 0) continue;
            if (!pad.on_layer(pl.layer)) continue;
            if (!point_in_polygon(pad.pos, pl.outline)) continue;
            bool in_win = false;
            for (const auto& w : pl.windows) {
                if (point_in_polygon(pad.pos, w)) {
                    in_win = true;
                    break;
                }
            }
            if (in_win) continue;
            bool has_other_layer = false;
            for (int l2 = 0; l2 < nl; ++l2) {
                if (l2 != pl.layer && pad.on_layer(l2)) {
                    has_other_layer = true;
                    break;
                }
            }
            if (has_other_layer) {
                encloses_foreign_tht_pad = true;
            } else {
                encloses_foreign_sole_layer_pad = true;
                if (stranded_pad_label.empty()) stranded_pad_label = pad.ref + "-" + pad.pin;
            }
        }
        Keepout ko;
        ko.layer = pl.layer;
        ko.shape = Shape::polygon(pl.outline);
        for (const auto& w : pl.windows) {
            if (w.size() >= 3) ko.shape.holes.push_back(Shape::polygon(w));
        }
        const std::string net_lbl =
            (pl.net >= 0 && static_cast<std::size_t>(pl.net) < board.nets.size())
                ? board.nets[static_cast<std::size_t>(pl.net)].name
                : std::string("netless");
        ko.name = "obstacle_zone_" + board.layers[static_cast<std::size_t>(pl.layer)].name + "_" + net_lbl;
        if (is_inner && board_area > 0.0 && zarea > 0.65 * board_area) {
            // Whole-board inner pour: bar foreign tracks from slicing it while allowing through-vias with antipads.
            ko.kind = Keepout::Kind::Wire;
            ko.allowed_net = -1;
        } else if (!encloses_foreign_sole_layer_pad && !encloses_foreign_tht_pad) {
            // Local/partial copper pour zone: hard copper obstacle owned by pl.net (blocks foreign tracks and vias).
            ko.kind = Keepout::Kind::All;
            ko.allowed_net = pl.net;
        } else if (!encloses_foreign_sole_layer_pad && encloses_foreign_tht_pad) {
            // Pour encloses only foreign through-hole/multi-layer pads (which escape on other layers):
            // keep Wire keepout so foreign tracks cannot slice the kept pour while allowing THT/vias.
            ko.kind = Keepout::Kind::Wire;
            ko.allowed_net = pl.net;
        } else {
            // Foreign sole-layer pad lies inside this zone without a cutout window: cannot block its sole layer
            // without stranding it; record explicit diagnostic note.
            if (out_notes) {
                out_notes->push_back(
                    "obstacle-zones: skipped obstacle for zone '" + ko.name +
                    "' because foreign sole-layer pad '" + stranded_pad_label + "' lies inside its outline");
            }
            continue;
        }
        out_keepouts.push_back(std::move(ko));
    }
}

namespace {

bool ci_eq(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i])))
            return false;
    }
    return true;
}

bool glob_match_ci(std::string_view pat, std::string_view text) {
    std::size_t pi = 0, ti = 0, star_p = std::string_view::npos, star_t = 0;
    while (ti < text.size()) {
        if (pi < pat.size() &&
            (pat[pi] == '?' ||
             std::tolower(static_cast<unsigned char>(pat[pi])) == std::tolower(static_cast<unsigned char>(text[ti])))) {
            ++pi;
            ++ti;
        } else if (pi < pat.size() && pat[pi] == '*') {
            star_p = pi++;
            star_t = ti;
        } else if (star_p != std::string_view::npos) {
            pi = star_p + 1;
            ti = ++star_t;
        } else {
            return false;
        }
    }
    while (pi < pat.size() && pat[pi] == '*') ++pi;
    return pi == pat.size();
}

std::vector<std::string> net_classes_of(const Board& b, int ni, const DruRuleEngine* dru, int dru_net) {
    std::vector<std::string> out;
    auto push_unique = [&](std::string_view tok) {
        while (!tok.empty() && std::isspace(static_cast<unsigned char>(tok.front()))) tok.remove_prefix(1);
        while (!tok.empty() && std::isspace(static_cast<unsigned char>(tok.back()))) tok.remove_suffix(1);
        if (tok.empty()) return;
        for (const auto& e : out)
            if (ci_eq(e, tok)) return;
        out.emplace_back(tok);
    };
    if (dru && dru_net >= 0) {
        for (const auto& c : dru->net_classes_for(dru_net)) push_unique(c);
    }
    if (ni >= 0 && static_cast<std::size_t>(ni) < b.nets.size()) {
        const std::string& cn = b.nets[static_cast<std::size_t>(ni)].class_name;
        std::size_t pos = 0;
        while (pos < cn.size()) {
            std::size_t comma = cn.find(',', pos);
            if (comma == std::string::npos) comma = cn.size();
            push_unique(std::string_view(cn).substr(pos, comma - pos));
            pos = comma + 1;
        }
    }
    if (out.empty()) out.push_back("Default");
    return out;
}

bool class_matches_pattern(const std::vector<std::string>& classes, std::string_view pat) {
    const bool pat_is_default = ci_eq(pat, "Default") || ci_eq(pat, "kicad_default");
    for (const auto& c : classes) {
        if (glob_match_ci(pat, c)) return true;
        if (pat_is_default && (ci_eq(c, "Default") || ci_eq(c, "kicad_default"))) return true;
    }
    return false;
}

bool selector_matches_net(const Board& b, int ni, const std::vector<std::string>& classes,
                          const KeepAwaySelector& sel) {
    if (ni < 0 || static_cast<std::size_t>(ni) >= b.nets.size()) return false;
    if (sel.kind == KeepAwaySelector::Kind::Net) {
        return glob_match_ci(sel.pattern, b.nets[static_cast<std::size_t>(ni)].name);
    }
    return class_matches_pattern(classes, sel.pattern);
}

uint64_t match_board_layers(const Board& b, const DruRuleEngine* dru, const std::vector<int>& b2d_layer,
                            std::string_view spec) {
    const int nl = static_cast<int>(b.layers.size());
    uint64_t mask = 0;
    if (ci_eq(spec, "*") || ci_eq(spec, "*.Cu")) {
        return nl >= 64 ? ~uint64_t{0} : (nl > 0 ? ((uint64_t{1} << nl) - 1) : 0ULL);
    }
    if (ci_eq(spec, "outer")) {
        if (nl >= 1) mask |= uint64_t{1} << 0;
        if (nl >= 2 && nl - 1 < 64) mask |= uint64_t{1} << (nl - 1);
        return mask;
    }
    if (ci_eq(spec, "inner")) {
        for (int l = 1; l + 1 < nl && l < 64; ++l) mask |= uint64_t{1} << l;
        return mask;
    }
    for (int l = 0; l < nl && l < 64; ++l) {
        if (glob_match_ci(spec, b.layers[static_cast<std::size_t>(l)].name)) {
            mask |= uint64_t{1} << l;
            continue;
        }
        if (dru && static_cast<std::size_t>(l) < b2d_layer.size()) {
            const int dl = b2d_layer[static_cast<std::size_t>(l)];
            if (dl >= 0 && glob_match_ci(spec, dru->layer_name(dl))) mask |= uint64_t{1} << l;
        }
    }
    return mask;
}

}  // namespace

std::vector<uint8_t> PolicyContext::class_members(const Board& b, const std::string& pattern) const {
    std::vector<uint8_t> members(b.nets.size());
    for (int n = 0; n < static_cast<int>(b.nets.size()); ++n) {
        const int dn = dru_active ? board_to_dru_net[n] : -1;
        members[n] = class_matches_pattern(net_classes_of(b, n, dru, dn), pattern);
    }
    return members;
}

PolicyContext PolicyContext::build(const Board& b, const RouterOptions& opt, const EscalatedNetFloorMap* escalated) {
    PolicyContext ctx;
    const auto power = PowerLayerRouteGuard::automatic_masks(b, opt);
    // Report each outer power layer even when there are no layer restrictions.
    if (!opt.protect_outer_power_layers) {
        for (std::size_t l = 0; l < b.layers.size(); ++l) {
            if (l > 0 && l + 1 < b.layers.size()) continue;
            if (b.layers[l].power)
                ctx.warnings.push_back("outer power layer " + b.layers[l].name +
                                       " is available for routing. Use --protect-outer-power-layers to restrict it.");
        }
    }
    const bool has_esc = escalated != nullptr && !escalated->empty();
    if (!opt.dru_engine && !opt.poured_inner_layers && opt.layer_cost_multipliers.empty() &&
        opt.net_layer_restrictions.empty() && opt.keep_away_rules.empty() && opt.no_neckdown_classes.empty() &&
        opt.sense_taps.empty() && !has_esc && power.empty()) {
        return ctx;
    }

    ctx.nl = static_cast<int>(b.layers.size());
    ctx.nn = static_cast<int>(b.nets.size());
    ctx.dru = opt.dru_engine;
    if (ctx.dru) ctx.clearance_metrics = ctx.dru->clearance_metrics();
    ctx.dru_active = (opt.dru_engine != nullptr);

    // Map Board layers and nets to DruRuleEngine indices.
    ctx.board_to_dru_layer.assign(static_cast<std::size_t>(ctx.nl), -1);
    ctx.board_to_dru_net.assign(static_cast<std::size_t>(ctx.nn), -1);
    if (ctx.dru_active) {
        for (int l = 0; l < ctx.nl; ++l) {
            int dl = ctx.dru->layer_index(b.layers[static_cast<std::size_t>(l)].name);
            if (dl < 0 && ctx.dru->num_layers() == ctx.nl) dl = l;
            ctx.board_to_dru_layer[static_cast<std::size_t>(l)] = dl;
        }
        for (int ni = 0; ni < ctx.nn; ++ni) {
            ctx.board_to_dru_net[static_cast<std::size_t>(ni)] =
                ctx.dru->net_index(b.nets[static_cast<std::size_t>(ni)].name);
        }
    }

    // Cache net classes per net once (for rule matching).
    std::vector<std::vector<std::string>> all_classes(static_cast<std::size_t>(ctx.nn));
    for (int ni = 0; ni < ctx.nn; ++ni) {
        all_classes[static_cast<std::size_t>(ni)] =
            net_classes_of(b, ni, ctx.dru, ctx.board_to_dru_net[static_cast<std::size_t>(ni)]);
    }

    // 1. Per-layer routing cost multipliers.
    ctx.layer_cost_scale.assign(static_cast<std::size_t>(ctx.nl), 1.0);
    // Apply manual costs last. A manual cost of 1 also overrides the automatic cost.
    for (int l = 1; l + 1 < ctx.nl && l < 64; ++l)
        if (opt.poured_inner_layers & (uint64_t{1} << l)) ctx.layer_cost_scale[l] = 3.0;
    if (ctx.dru_active) {
        for (int l = 0; l < ctx.nl; ++l) {
            const int dl = ctx.board_to_dru_layer[static_cast<std::size_t>(l)];
            if (ctx.dru->has_layer_cost_override(dl)) {
                const double m = ctx.dru->layer_cost_multiplier(dl);
                if (std::isfinite(m) && m > 0.0) ctx.layer_cost_scale[static_cast<std::size_t>(l)] = m;
            }
        }
    }
    for (const LayerCostOverride& ov : opt.layer_cost_multipliers) {
        if (!std::isfinite(ov.multiplier) || ov.multiplier <= 0.0) {
            ctx.errors.push_back("layer-cost: multiplier for '" + ov.layer_name + "' must be finite and > 0");
            continue;
        }
        const uint64_t lm = match_board_layers(b, ctx.dru, ctx.board_to_dru_layer, ov.layer_name);
        if (lm == 0) {
            ctx.warnings.push_back("layer-cost: layer '" + ov.layer_name + "' matched no copper layer");
            continue;
        }
        for (int l = 0; l < ctx.nl && l < 64; ++l) {
            if (lm & (uint64_t{1} << l)) ctx.layer_cost_scale[static_cast<std::size_t>(l)] = ov.multiplier;
        }
    }
    for (double s : ctx.layer_cost_scale) {
        if (std::abs(s - 1.0) > 1e-9) {
            ctx.layer_cost_active = true;
            break;
        }
    }

    // 2. Per-net allowed-layer restrictions.
    const uint64_t all_m = ctx.all_layers_mask();
    ctx.net_allowed_layers.assign(static_cast<std::size_t>(ctx.nn), all_m);
    if (ctx.dru_active) {
        for (int ni = 0; ni < ctx.nn; ++ni) {
            const int dn = ctx.board_to_dru_net[static_cast<std::size_t>(ni)];
            if (dn < 0) continue;
            const uint64_t dm = ctx.dru->allowed_layers_mask(dn);
            uint64_t bm = 0;
            for (int l = 0; l < ctx.nl && l < 64; ++l) {
                const int dl = ctx.board_to_dru_layer[static_cast<std::size_t>(l)];
                if (dl < 0 || (dl < 64 && (dm & (uint64_t{1} << dl)) != 0)) bm |= (uint64_t{1} << l);
            }
            ctx.net_allowed_layers[static_cast<std::size_t>(ni)] &= bm;
        }
    }
    for (const NetLayerRestriction& r : opt.net_layer_restrictions) {
        uint64_t rmask = 0;
        for (const std::string& lname : r.allowed_layers) {
            const uint64_t m = match_board_layers(b, ctx.dru, ctx.board_to_dru_layer, lname);
            if (m == 0) ctx.warnings.push_back("net-layers: unknown layer '" + lname + "'");
            rmask |= m;
        }
        for (int ni = 0; ni < ctx.nn; ++ni) {
            const bool match = (r.target == NetLayerRestriction::Target::Net)
                                   ? glob_match_ci(r.pattern, b.nets[static_cast<std::size_t>(ni)].name)
                                   : class_matches_pattern(all_classes[static_cast<std::size_t>(ni)], r.pattern);
            if (match) ctx.net_allowed_layers[static_cast<std::size_t>(ni)] &= rmask;
        }
    }
    if (!power.empty()) {
        for (std::size_t n = 0; n < power.size(); ++n) ctx.net_allowed_layers[n] &= power[n];
        for (std::size_t l = 0; l < b.layers.size(); ++l) {
            if (!b.layers[l].power) continue;
            const auto skipped = std::count_if(power.begin(), power.end(), [l](uint64_t mask) {
                return !(mask & (uint64_t{1} << l));
            });
            if (skipped) ctx.warnings.push_back("power layer: skip " + b.layers[l].name + " for " +
                                                std::to_string(skipped) + " net(s)");
        }
    }
    for (int ni = 0; ni < ctx.nn; ++ni) {
        const uint64_t m = ctx.net_allowed_layers[static_cast<std::size_t>(ni)];
        if (m != all_m) ctx.net_layers_active = true;
        const Net& bn = b.nets[static_cast<std::size_t>(ni)];
        if (bn.pads.size() < 2) continue;
        if (m == 0) {
            ctx.errors.push_back("net '" + bn.name + "': allowed-layer restrictions exclude all copper layers");
        } else if (m != all_m) {
            for (int pi : bn.pads) {
                const Pad& pad = b.pads[static_cast<std::size_t>(pi)];
                if (b.pad_place(pad) != PadPlace::OnBoard || pad.copper.empty()) continue;
                bool touches_allowed = false;
                for (const auto& cs : pad.copper) {
                    if (cs.layer < 0) {
                        touches_allowed = true;
                        break;
                    }
                    if (cs.layer < 64 && (m & (uint64_t{1} << cs.layer)) != 0) {
                        touches_allowed = true;
                        break;
                    }
                }
                if (!touches_allowed) {
                    ctx.warnings.push_back("net '" + bn.name + "': pad " + pad.ref + "-" + pad.pin +
                                           " has no copper on any allowed layer");
                }
            }
        }
    }

    // 3. --no-neckdown-classes.
    ctx.net_no_neckdown.assign(static_cast<std::size_t>(ctx.nn), 0);
    for (int ni = 0; ni < ctx.nn; ++ni) {
        bool forbid = false;
        if (ctx.dru_active) {
            const int dn = ctx.board_to_dru_net[static_cast<std::size_t>(ni)];
            if (dn >= 0 && ctx.dru->is_neckdown_forbidden(dn)) forbid = true;
        }
        if (!forbid) {
            for (const std::string& pat : opt.no_neckdown_classes) {
                if (class_matches_pattern(all_classes[static_cast<std::size_t>(ni)], pat)) {
                    forbid = true;
                    break;
                }
            }
        }
        if (forbid) {
            ctx.net_no_neckdown[static_cast<std::size_t>(ni)] = 1;
            ctx.no_neckdown_active = true;
        }
    }

    // 4. Disclosed escalation net floors (optional).
    ctx.net_escalated.assign(static_cast<std::size_t>(ctx.nn), 0);
    ctx.net_esc_width.assign(static_cast<std::size_t>(ctx.nn), 0.0);
    ctx.net_esc_clearance.assign(static_cast<std::size_t>(ctx.nn), 0.0);
    if (has_esc) {
        for (int ni = 0; ni < ctx.nn; ++ni) {
            auto it = escalated->find(b.nets[static_cast<std::size_t>(ni)].name);
            if (it == escalated->end()) continue;
            ctx.net_escalated[static_cast<std::size_t>(ni)] = 1;
            ctx.net_esc_width[static_cast<std::size_t>(ni)] = it->second.width_um;
            ctx.net_esc_clearance[static_cast<std::size_t>(ni)] = it->second.clearance_um;
        }
    }

    // 5. Pairwise keep-away (hard + soft), symmetric and deterministic.
    ctx.keep_away_adj.assign(static_cast<std::size_t>(ctx.nn), {});
    ctx.net_max_hard_ka.assign(static_cast<std::size_t>(ctx.nn), 0.0);
    ctx.net_max_soft_dist.assign(static_cast<std::size_t>(ctx.nn), 0.0);
    const bool check_ka = !opt.keep_away_rules.empty() || ctx.dru_active;
    if (check_ka && ctx.nn > 1) {
        // Precompute rule membership bitsets for opt.keep_away_rules to stay O(R * N + pairs).
        std::vector<std::vector<uint8_t>> r_in_a(opt.keep_away_rules.size());
        std::vector<std::vector<uint8_t>> r_in_b(opt.keep_away_rules.size());
        for (std::size_t ri = 0; ri < opt.keep_away_rules.size(); ++ri) {
            const KeepAwayRule& kr = opt.keep_away_rules[ri];
            r_in_a[ri].assign(static_cast<std::size_t>(ctx.nn), 0);
            r_in_b[ri].assign(static_cast<std::size_t>(ctx.nn), 0);
            for (int ni = 0; ni < ctx.nn; ++ni) {
                if (selector_matches_net(b, ni, all_classes[static_cast<std::size_t>(ni)], kr.group_a))
                    r_in_a[ri][static_cast<std::size_t>(ni)] = 1;
                if (selector_matches_net(b, ni, all_classes[static_cast<std::size_t>(ni)], kr.group_b))
                    r_in_b[ri][static_cast<std::size_t>(ni)] = 1;
            }
        }
        for (int a = 0; a < ctx.nn; ++a) {
            const int dna = ctx.board_to_dru_net[static_cast<std::size_t>(a)];
            for (int nb = a + 1; nb < ctx.nn; ++nb) {
                double hard_um = 0.0, soft_d = 0.0, soft_p = 0.0;
                if (ctx.dru_active && dna >= 0) {
                    const int dnb = ctx.board_to_dru_net[static_cast<std::size_t>(nb)];
                    if (dnb >= 0) {
                        const KeepAwayQuery kaq = ctx.dru->query_keep_away(dna, dnb);
                        hard_um = std::max(hard_um, kaq.hard_clearance_um);
                        if (kaq.soft_distance_um > 0.0 && kaq.soft_cost_penalty > 0.0) {
                            soft_d = std::max(soft_d, kaq.soft_distance_um);
                            soft_p = std::max(soft_p, kaq.soft_cost_penalty);
                        }
                    }
                }
                for (std::size_t ri = 0; ri < opt.keep_away_rules.size(); ++ri) {
                    const bool match =
                        (r_in_a[ri][static_cast<std::size_t>(a)] && r_in_b[ri][static_cast<std::size_t>(nb)]) ||
                        (r_in_a[ri][static_cast<std::size_t>(nb)] && r_in_b[ri][static_cast<std::size_t>(a)]);
                    if (!match) continue;
                    const KeepAwayRule& rule = opt.keep_away_rules[ri];
                    if (std::isfinite(rule.min_clearance_um) && rule.min_clearance_um > 0.0)
                        hard_um = std::max(hard_um, rule.min_clearance_um);
                    if (std::isfinite(rule.soft_distance_um) && rule.soft_distance_um > 0.0 &&
                        std::isfinite(rule.soft_cost_penalty) && rule.soft_cost_penalty > 0.0) {
                        soft_d = std::max(soft_d, rule.soft_distance_um);
                        soft_p = std::max(soft_p, rule.soft_cost_penalty);
                    }
                }
                if (hard_um > 0.0 || (soft_d > 0.0 && soft_p > 0.0)) {
                    ctx.keep_away_adj[static_cast<std::size_t>(a)].push_back({nb, hard_um, soft_d, soft_p});
                    ctx.keep_away_adj[static_cast<std::size_t>(nb)].push_back({a, hard_um, soft_d, soft_p});
                    ctx.keep_away_active = true;
                    if (hard_um > 0.0) {
                        ctx.keep_away_hard_active = true;
                        ctx.net_max_hard_ka[static_cast<std::size_t>(a)] =
                            std::max(ctx.net_max_hard_ka[static_cast<std::size_t>(a)], hard_um);
                        ctx.net_max_hard_ka[static_cast<std::size_t>(nb)] =
                            std::max(ctx.net_max_hard_ka[static_cast<std::size_t>(nb)], hard_um);
                        ctx.global_max_hard_ka = std::max(ctx.global_max_hard_ka, hard_um);
                    }
                    if (soft_d > 0.0 && soft_p > 0.0) {
                        ctx.keep_away_soft_active = true;
                        ctx.net_max_soft_dist[static_cast<std::size_t>(a)] =
                            std::max(ctx.net_max_soft_dist[static_cast<std::size_t>(a)], soft_d);
                        ctx.net_max_soft_dist[static_cast<std::size_t>(nb)] =
                            std::max(ctx.net_max_soft_dist[static_cast<std::size_t>(nb)], soft_d);
                        ctx.global_max_soft_dist = std::max(ctx.global_max_soft_dist, soft_d);
                    }
                }
            }
        }
    }

    // 6. Per-(net, layer) DRU track width & clearance tables.
    if (ctx.dru_active && ctx.nl > 0 && ctx.nn > 0) {
        ctx.net_layer_width.assign(static_cast<std::size_t>(ctx.nn) * static_cast<std::size_t>(ctx.nl), 0.0);
        ctx.net_layer_clearance.assign(static_cast<std::size_t>(ctx.nn) * static_cast<std::size_t>(ctx.nl), 0.0);
        ctx.net_max_width.assign(static_cast<std::size_t>(ctx.nn), 0.0);
        ctx.net_max_clearance.assign(static_cast<std::size_t>(ctx.nn), 0.0);
        for (int ni = 0; ni < ctx.nn; ++ni) {
            const Net& bn = b.nets[static_cast<std::size_t>(ni)];
            const int dn = ctx.board_to_dru_net[static_cast<std::size_t>(ni)];
            const double base_w = bn.width > 0.0 ? bn.width : b.default_width;
            const double base_c = bn.clearance > 0.0 ? bn.clearance : b.default_clearance;
            double first_w = -1.0;
            for (int l = 0; l < ctx.nl; ++l) {
                const int dl = ctx.board_to_dru_layer[static_cast<std::size_t>(l)];
                double w = base_w;
                double c = base_c;
                if (dn >= 0 && dl >= 0) {
                    WidthQuery wq;
                    wq.net_idx = dn;
                    wq.layer_idx = dl;
                    const ResolvedScalarRule tw = ctx.dru->query_track_width(wq);
                    if (tw.source_kind == RuleSourceKind::CustomDruRule && tw.effective_um > 0.0) {
                        w = tw.effective_um;
                    } else if (tw.min_um && *tw.min_um > w) {
                        w = *tw.min_um;
                    }
                    ClearanceQuery cq;
                    cq.net_a = dn;
                    cq.net_b = -1;
                    cq.layer_idx = dl;
                    cq.single_net = true;
                    const ResolvedScalarRule cl = ctx.dru->query_clearance(cq);
                    if ((cl.source_kind == RuleSourceKind::CustomDruRule && cl.effective_um > 0.0) ||
                        cl.effective_um > c) {
                        c = cl.effective_um;
                    }
                }
                if (ctx.is_net_escalated(ni)) {
                    if (!ctx.is_neckdown_forbidden(ni) && ctx.net_esc_width[static_cast<std::size_t>(ni)] > 0.0)
                        w = std::min(w, ctx.net_esc_width[static_cast<std::size_t>(ni)]);
                    if (ctx.net_esc_clearance[static_cast<std::size_t>(ni)] > 0.0)
                        c = std::min(c, ctx.net_esc_clearance[static_cast<std::size_t>(ni)]);
                }
                const std::size_t idx =
                    static_cast<std::size_t>(ni) * static_cast<std::size_t>(ctx.nl) + static_cast<std::size_t>(l);
                ctx.net_layer_width[idx] = w;
                ctx.net_layer_clearance[idx] = c;
                if (ctx.is_layer_allowed(ni, l)) {
                    ctx.net_max_width[static_cast<std::size_t>(ni)] =
                        std::max(ctx.net_max_width[static_cast<std::size_t>(ni)], w);
                    ctx.net_max_clearance[static_cast<std::size_t>(ni)] =
                        std::max(ctx.net_max_clearance[static_cast<std::size_t>(ni)], c);
                    ctx.global_max_dru_clearance = std::max(ctx.global_max_dru_clearance, c);
                    if (first_w < 0.0) first_w = w;
                    else if (std::abs(w - first_w) > 1e-6) ctx.has_layer_width_variation = true;
                }
            }
        }
        // A routed via or pairwise custom DRU rule can require more clearance than any
        // single-net base rule. Keep global_max_dru_clearance sound for spatial queries, while
        // tracking tight per-net and per-pair bounds so low-voltage nets stay fast.
        ctx.net_max_dru_clearance = ctx.net_max_clearance;
        const double hole_bound = std::max(ctx.dru->hole_clearance_bound_um(), ctx.dru->hole_to_hole_bound_um());
        ctx.area_pad_holes = ctx.dru->area_pad_holes();
        const bool area_holes = ctx.dru->has_area_hole_rules();
        if (area_holes || ctx.dru->net_hole_distances())
            ctx.custom_hole_bound = ctx.dru->hole_to_hole_bound_um() + opt.clearance_margin_um;
        if (area_holes) {
            // A DSN pad may have no native counterpart. Prefer the native land
            // when clearance and drill data are in separate records.
            std::set<std::pair<double, double>> native;
            for (const auto& pad : ctx.area_pad_holes) {
                const Vec2 p = (pad.drill.a + pad.drill.b) * 0.5;
                native.emplace(p.x, p.y);
            }
            for (const auto& pc : b.pad_clearances) {
                for (const auto& drill : pc.holes) {
                    const Vec2 p = to_kicad(drill.kind == Shape::Kind::Circle ? drill.a : (drill.a + drill.b) * 0.5);
                    if (native.contains({p.x, p.y})) continue;
                    DruRuleEngine::AreaPadHole pad;
                    pad.label = pc.uuid;
                    pad.net = pc.net >= 0 && pc.net < ctx.nn ? ctx.board_to_dru_net[static_cast<std::size_t>(pc.net)] : -1;
                    pad.drill = kicad_shape_to_dsn(drill);
                    for (const auto& land : pc.copper) pad.copper.push_back(kicad_shape_to_dsn(land.shape));
                    if (pad.copper.empty()) pad.copper.push_back(pad.drill);
                    ctx.area_pad_holes.push_back(std::move(pad));
                }
            }
        }
        double netless_obs_bound = 0.0;
        for (const auto& obs : ctx.dru->netless_pad_obstacles()) {
            netless_obs_bound = std::max({netless_obs_bound, obs.copper_clearance_um, obs.hole_clearance_um});
        }
        ctx.netless_max_dru_clearance = std::max({netless_obs_bound, hole_bound,
                                                  ctx.dru->net_pair_clearance_bound_um(-1)});
        for (int ni = 0; ni < ctx.nn; ++ni) {
            const int dn = ctx.board_to_dru_net[static_cast<std::size_t>(ni)];
            double nc = std::max({ctx.net_max_dru_clearance[static_cast<std::size_t>(ni)], hole_bound,
                                  netless_obs_bound});
            if (dn >= 0) nc = std::max(nc, ctx.dru->net_pair_clearance_bound_um(dn));
            ctx.net_max_dru_clearance[static_cast<std::size_t>(ni)] = nc;
            ctx.global_max_dru_clearance = std::max(ctx.global_max_dru_clearance, nc);
        }
        ctx.global_max_dru_clearance = std::max({ctx.global_max_dru_clearance, ctx.dru->pair_clearance_bound_um(),
                                                 hole_bound, netless_obs_bound});
    }

    // Build O(1) pairwise bound & custom-rule tables for fast spatial pruning and hot-loop checks.
    if ((ctx.dru_active || ctx.keep_away_hard_active) && ctx.nn > 0 && ctx.nn <= PolicyContext::kMaxPairTableNets) {
        const std::size_t nsz = static_cast<std::size_t>(ctx.nn);
        ctx.pair_bound_um.assign(nsz * nsz, 0.0f);
        if (ctx.dru_active) ctx.pair_has_custom_dru.assign(nsz * nsz, 0);
        for (int a = 0; a < ctx.nn; ++a) {
            const int dna = ctx.dru_active ? ctx.board_to_dru_net[static_cast<std::size_t>(a)] : -1;
            for (int b_i = a; b_i < ctx.nn; ++b_i) {
                const int dnb = ctx.dru_active ? ctx.board_to_dru_net[static_cast<std::size_t>(b_i)] : -1;
                double ub = (a != b_i) ? ctx.pair_hard_clearance(a, b_i) : 0.0;
                uint8_t has_custom = 0;
                if (ctx.dru_active && ctx.dru) {
                    ub = std::max(ub, ctx.dru->pair_clearance_upper_bound_um(dna, dnb));
                    has_custom = ctx.dru->pair_may_have_custom_clearance(dna, dnb) ? 1 : 0;
                }
                const std::size_t idx_ab = static_cast<std::size_t>(a) * nsz + static_cast<std::size_t>(b_i);
                const std::size_t idx_ba = static_cast<std::size_t>(b_i) * nsz + static_cast<std::size_t>(a);
                ctx.pair_bound_um[idx_ab] = static_cast<float>(ub);
                ctx.pair_bound_um[idx_ba] = static_cast<float>(ub);
                if (ctx.dru_active) {
                    ctx.pair_has_custom_dru[idx_ab] = has_custom;
                    ctx.pair_has_custom_dru[idx_ba] = has_custom;
                }
            }
        }
    }

    // 7. Kelvin sense star-point rules (from compiled DruRuleEngine).
    if (ctx.dru_active && !ctx.dru->kelvin_sense_rules().empty()) {
        ctx.kelvin_by_net.resize(static_cast<std::size_t>(ctx.nn));
        const auto& krules = ctx.dru->kelvin_sense_rules();
        for (std::size_t ri = 0; ri < krules.size(); ++ri) {
            const KelvinSenseRule& kr = krules[ri];
            const int ni = b.net_index(kr.net_name);
            if (ni < 0 || ni >= ctx.nn) continue;
            const Net& bn = b.nets[static_cast<std::size_t>(ni)];
            KelvinNetInfo info;
            info.rule_idx = static_cast<int>(ri);
            info.is_sense_pad.assign(bn.pads.size(), 0);

            for (std::size_t k = 0; k < bn.pads.size(); ++k) {
                const Pad& pad = b.pads[static_cast<std::size_t>(bn.pads[k])];
                if (pad.ref == kr.star_footprint_ref && pad.pin == kr.star_pad_number) {
                    info.star_pad_k = static_cast<int>(k);
                }
                for (const auto& [sref, spin] : kr.sense_ref_pads) {
                    if (pad.ref == sref && pad.pin == spin) {
                        info.is_sense_pad[k] = 1;
                        info.sense_pad_ks.push_back(static_cast<int>(k));
                        break;
                    }
                }
            }
            if (info.star_pad_k < 0 || info.sense_pad_ks.empty()) continue;

            for (std::size_t k = 0; k < bn.pads.size(); ++k) {
                if (static_cast<int>(k) == info.star_pad_k || info.is_sense_pad[k]) continue;
                const Pad& pad = b.pads[static_cast<std::size_t>(bn.pads[k])];
                if (b.pad_place(pad) == PadPlace::OnBoard) info.power_pad_ks.push_back(static_cast<int>(k));
            }

            // Map Dru star_layer_mask -> Board layer mask.
            uint64_t bmask = 0;
            for (int l = 0; l < ctx.nl && l < 64; ++l) {
                const int dl = ctx.board_to_dru_layer[static_cast<std::size_t>(l)];
                if (dl >= 0 && dl < 64 && (kr.star_layer_mask & (uint64_t{1} << dl)) != 0) bmask |= (uint64_t{1} << l);
            }
            const Pad& star_pad = b.pads[static_cast<std::size_t>(bn.pads[static_cast<std::size_t>(info.star_pad_k)])];
            if (bmask == 0) {
                for (const auto& cs : star_pad.copper) {
                    if (cs.layer < 0) bmask |= all_m;
                    else if (cs.layer < 64) bmask |= (uint64_t{1} << cs.layer);
                }
            }
            info.star_layer_mask = bmask;
            if (!star_pad.copper.empty()) info.star_shape_board = star_pad.copper.front().shape;
            else info.star_shape_board = Shape::circle(star_pad.pos, 100.0);

            ctx.kelvin_by_net[static_cast<std::size_t>(ni)].push_back(std::move(info));
            ctx.kelvin_active = true;
        }
    }

    // 7. Physical Kelvin sense-tap and switching quiet-zone contracts (plan item 194).
    if (!opt.sense_taps.empty()) {
        ctx.sense_tap_by_net.resize(static_cast<std::size_t>(ctx.nn));
        ctx.quiet_rules_by_net.resize(static_cast<std::size_t>(ctx.nn));
        ctx.is_quiet_aggressor_net.assign(static_cast<std::size_t>(ctx.nn), 0);
        ctx.sense_quiet_adj.resize(static_cast<std::size_t>(ctx.nn));
        if (ctx.keep_away_adj.size() < static_cast<std::size_t>(ctx.nn)) {
            ctx.keep_away_adj.resize(static_cast<std::size_t>(ctx.nn));
            ctx.net_max_hard_ka.resize(static_cast<std::size_t>(ctx.nn), 0.0);
            ctx.net_max_soft_dist.resize(static_cast<std::size_t>(ctx.nn), 0.0);
        }

        auto add_quiet_partner = [&](int sn, int agg, const QuietKeepAwaySpec& qspec) {
            if (sn < 0 || agg < 0 || sn == agg || sn >= ctx.nn || agg >= ctx.nn) return;
            ctx.is_quiet_aggressor_net[static_cast<std::size_t>(agg)] = 1;
            auto push_unique = [](std::vector<int>& v, int val) {
                if (std::find(v.begin(), v.end(), val) == v.end()) v.push_back(val);
            };
            push_unique(ctx.sense_quiet_adj[static_cast<std::size_t>(sn)], agg);
            push_unique(ctx.sense_quiet_adj[static_cast<std::size_t>(agg)], sn);
            ctx.sense_quiet_active = true;
            if (!qspec.hard && qspec.min_clearance_um > 0.0 && qspec.soft_penalty > 0.0) {
                auto add_soft = [&](int u, int v) {
                    auto& adj = ctx.keep_away_adj[static_cast<std::size_t>(u)];
                    bool found = false;
                    for (auto& e : adj) {
                        if (e.other == v) {
                            e.soft_dist_um = std::max(e.soft_dist_um, qspec.min_clearance_um);
                            e.soft_penalty = std::max(e.soft_penalty, qspec.soft_penalty);
                            found = true;
                            break;
                        }
                    }
                    if (!found) adj.push_back({v, 0.0, qspec.min_clearance_um, qspec.soft_penalty});
                    ctx.net_max_soft_dist[static_cast<std::size_t>(u)] =
                        std::max(ctx.net_max_soft_dist[static_cast<std::size_t>(u)], qspec.min_clearance_um);
                };
                add_soft(sn, agg);
                add_soft(agg, sn);
                ctx.global_max_soft_dist = std::max(ctx.global_max_soft_dist, qspec.min_clearance_um);
                ctx.keep_away_soft_active = true;
                ctx.keep_away_active = true;
            }
        };

        auto resolve_quiet_rule = [&](const QuietKeepAwaySpec& qspec, int target_net) -> PolicyContext::QuietRuleResolved {
            PolicyContext::QuietRuleResolved qr;
            qr.min_clearance_um = qspec.min_clearance_um;
            qr.adjacent_layer_guard = qspec.adjacent_layer_guard;
            qr.all_layers_projection = qspec.all_layers_projection;
            qr.hard = qspec.hard;
            qr.soft_penalty = qspec.soft_penalty;

            auto net_matches = [&](int ni) -> bool {
                if (ni < 0 || ni >= ctx.nn || ni == target_net) return false;
                if (qspec.net.empty()) return true;
                return glob_match(qspec.net, b.nets[static_cast<std::size_t>(ni)].name);
            };
            auto zone_matches = [&](const std::string& zname) -> bool {
                if (qspec.zone_name.empty()) return true;
                return glob_match(qspec.zone_name, zname);
            };

            // A zone selector restricts the rule to that copper, even with a net filter.
            if (qspec.zone_name.empty()) {
                for (int ani = 0; ani < ctx.nn; ++ani) {
                    if (!net_matches(ani)) continue;
                    qr.aggressor_nets.push_back(ani);
                    add_quiet_partner(target_net, ani, qspec);
                }
            }

            // Static aggressor shapes: planes, copper keepouts, pads, fixed wires, and fixed vias.
            for (const auto& pl : b.planes) {
                if (!net_matches(pl.net) || !qspec.zone_name.empty()) continue;
                if (pl.outline.size() < 3 || pl.layer < 0 || pl.layer >= ctx.nl) continue;
                Shape sh = Shape::polygon(pl.outline);
                for (const auto& win : pl.windows) {
                    if (win.size() >= 3) sh.holes.push_back(Shape::polygon(win));
                }
                qr.static_shapes.push_back({pl.layer, pl.layer, std::move(sh)});
            }
            for (const auto& ko : b.keepouts) {
                if (ko.kind != Keepout::Kind::All || !net_matches(ko.allowed_net) || !zone_matches(ko.name)) continue;
                const int l0 = ko.layer < 0 ? 0 : ko.layer;
                const int l1 = ko.layer < 0 ? std::max(0, ctx.nl - 1) : ko.layer;
                qr.static_shapes.push_back({l0, l1, ko.shape});
            }
            if (qspec.zone_name.empty()) {
                for (const auto& pad : b.pads) {
                    if (!net_matches(pad.net)) continue;
                    for (const auto& cs : pad.copper) {
                        const int l0 = cs.layer < 0 ? 0 : cs.layer;
                        const int l1 = cs.layer < 0 ? std::max(0, ctx.nl - 1) : cs.layer;
                        qr.static_shapes.push_back({l0, l1, cs.shape});
                    }
                }
                for (const auto& fw : b.fixed_wires) {
                    if (!net_matches(fw.net)) continue;
                    for (std::size_t k = 0; k + 1 < fw.pts.size(); ++k) {
                        qr.static_shapes.push_back(
                            {fw.layer, fw.layer, Shape::capsule(fw.pts[k], fw.pts[k + 1], 0.5 * fw.width)});
                    }
                }
                for (const auto& fv : b.fixed_vias) {
                    if (!net_matches(fv.net)) continue;
                    if (fv.padstack < 0 || static_cast<std::size_t>(fv.padstack) >= b.vias.size()) continue;
                    const ViaPadstack& vp = b.vias[static_cast<std::size_t>(fv.padstack)];
                    const LayerSpan sp = effective_via_span(b, fv);
                    const int l0 = sp.valid(ctx.nl) ? sp.from : 0;
                    const int l1 = sp.valid(ctx.nl) ? sp.to : std::max(0, ctx.nl - 1);
                    qr.static_shapes.push_back({l0, l1, Shape::circle(fv.pos, 0.5 * vp.diameter)});
                }
            }
            if (!qr.static_shapes.empty()) {
                ctx.sense_quiet_active = true;
                if (!qr.hard && qr.min_clearance_um > 0.0 && qr.soft_penalty > 0.0) {
                    auto& dist = ctx.net_max_soft_dist[static_cast<std::size_t>(target_net)];
                    dist = std::max(dist, qr.min_clearance_um);
                    ctx.global_max_soft_dist = std::max(ctx.global_max_soft_dist, dist);
                    ctx.keep_away_soft_active = true;
                    ctx.keep_away_active = true;
                }
            }
            return qr;
        };

        for (std::size_t ci = 0; ci < opt.sense_taps.size(); ++ci) {
            const SenseTapContract& stc = opt.sense_taps[ci];
            int ni = stc.net.empty() ? -1 : b.net_index(stc.net);
            if (ni < 0) {
                for (const auto& pad : b.pads) {
                    if (pad.net >= 0 && board_pad_matches(pad, stc.sense_pin)) {
                        ni = pad.net;
                        break;
                    }
                }
            }
            if (ni >= 0 && ni < ctx.nn) {
                const Net& bn = b.nets[static_cast<std::size_t>(ni)];
                PolicyContext::SenseTapNetInfo info;
                info.contract_idx = static_cast<int>(ci);
                info.tap_radius_um = stc.tap_radius_um;
                for (std::size_t k = 0; k < bn.pads.size(); ++k) {
                    const Pad& pad = b.pads[static_cast<std::size_t>(bn.pads[k])];
                    if (board_pad_matches(pad, stc.sense_pin)) info.sense_pad_k = static_cast<int>(k);
                    for (const auto& a : stc.allowed_tap_pads) {
                        if (board_pad_matches(pad, a)) info.allowed_pad_ks.push_back(static_cast<int>(k));
                    }
                    for (const auto& f : stc.forbidden_shared_load_pads) {
                        if (board_pad_matches(pad, f)) info.forbidden_pad_ks.push_back(static_cast<int>(k));
                    }
                }
                for (const auto& qspec : stc.quiet_keep_away) {
                    PolicyContext::QuietRuleResolved qr = resolve_quiet_rule(qspec, ni);
                    if (!qr.aggressor_nets.empty() || !qr.static_shapes.empty()) {
                        info.quiet_rules.push_back(std::move(qr));
                    }
                }
                if (info.sense_pad_k >= 0 && !info.allowed_pad_ks.empty()) {
                    ctx.sense_tap_by_net[static_cast<std::size_t>(ni)].push_back(std::move(info));
                    ctx.sense_tap_active = true;
                } else if (!info.quiet_rules.empty()) {
                    for (auto& qr : info.quiet_rules) {
                        ctx.quiet_rules_by_net[static_cast<std::size_t>(ni)].push_back(std::move(qr));
                    }
                    ctx.sense_quiet_active = true;
                }
            }
            // Dedicated quiet_sense_nets (for example "/FB" downstream of a divider).
            for (const auto& pat : stc.quiet_sense_nets) {
                for (int qni = 0; qni < ctx.nn; ++qni) {
                    if (!glob_match(pat, b.nets[static_cast<std::size_t>(qni)].name)) continue;
                    for (const auto& qspec : stc.quiet_keep_away) {
                        PolicyContext::QuietRuleResolved qr = resolve_quiet_rule(qspec, qni);
                        if (!qr.aggressor_nets.empty() || !qr.static_shapes.empty()) {
                            ctx.quiet_rules_by_net[static_cast<std::size_t>(qni)].push_back(std::move(qr));
                            ctx.sense_quiet_active = true;
                        }
                    }
                }
            }
        }
    }

    ctx.active = ctx.dru_active || ctx.layer_cost_active || ctx.net_layers_active || ctx.keep_away_active ||
                 ctx.no_neckdown_active || ctx.kelvin_active || ctx.sense_tap_active || ctx.sense_quiet_active ||
                 has_esc;
    return ctx;
}

double PolicyContext::effective_pair_clearance(int net_a, int net_b, int layer, Vec2 a, Vec2 b, double base_need_um,
                                               double margin_um, DruItemType type_a, DruItemType type_b) const {
    double need = base_need_um;
    const double ka = pair_hard_clearance(net_a, net_b);
    if (ka > 0.0) need = std::max(need, ka + margin_um);
    if (!dru_active || !dru) return need;

    const int dna = (net_a >= 0 && net_a < nn) ? board_to_dru_net[static_cast<std::size_t>(net_a)] : -1;
    const int dnb = (net_b >= 0 && net_b < nn) ? board_to_dru_net[static_cast<std::size_t>(net_b)] : -1;
    const int dl = (layer >= 0 && layer < nl) ? board_to_dru_layer[static_cast<std::size_t>(layer)] : -1;
    if (dna < 0 && dnb < 0) return need;

    if (clearance_metrics) clearance_metrics->pair_checks.fetch_add(1, std::memory_order_relaxed);
    // Fast path: when no custom .kicad_dru clearance rule can match (net_a, net_b), use the
    // precomputed per-(net, layer) base clearances without running AST evaluation.
    if (net_a >= 0 && net_a < nn && net_b >= 0 && net_b < nn && !pair_has_custom_dru_rule(net_a, net_b)) {
        if (layer >= 0 && layer < nl && !net_layer_clearance.empty()) {
            const double ca = net_layer_clearance[static_cast<std::size_t>(net_a) * static_cast<std::size_t>(nl) +
                                                  static_cast<std::size_t>(layer)];
            const double cb = net_layer_clearance[static_cast<std::size_t>(net_b) * static_cast<std::size_t>(nl) +
                                                  static_cast<std::size_t>(layer)];
            const double dru_base = std::max(ca, cb);
            if (dru_base > 0.0) need = std::max(need, dru_base + margin_um);
        }
        return need;
    }

    ClearanceQuery cq;
    cq.net_a = dna;
    cq.net_b = dnb;
    cq.layer_idx = dl;
    cq.type_a = type_a;
    cq.type_b = type_b;
    const Vec2 k_a = to_kicad(a);
    const Vec2 k_b = to_kicad(b);
    if (norm(k_b - k_a) > kZeroGap) cq.segment_um = std::make_pair(k_a, k_b);
    else cq.point_um = k_a;
    if (dnb < 0) cq.point_b_um = k_a;

    const ResolvedScalarRule cl = dru->query_edge_clearance(cq);
    if (cl.effective_um <= 0.0) return need;

    // Respect disclosed fab-floor escalation on escalated nets (while preserving hard keep-away).
    double dru_eff = cl.effective_um;
    const bool esc_a = is_net_escalated(net_a);
    const bool esc_b = is_net_escalated(net_b);
    if ((esc_a || esc_b) && cl.source_kind != RuleSourceKind::KeepAwayHard) {
        double esc_cap = 0.0;
        if (esc_a && net_esc_clearance[static_cast<std::size_t>(net_a)] > 0.0)
            esc_cap = std::max(esc_cap, net_esc_clearance[static_cast<std::size_t>(net_a)]);
        if (esc_b && net_esc_clearance[static_cast<std::size_t>(net_b)] > 0.0)
            esc_cap = std::max(esc_cap, net_esc_clearance[static_cast<std::size_t>(net_b)]);
        if (esc_cap > 0.0) dru_eff = std::min(dru_eff, esc_cap);
    }

    if (cl.source_kind == RuleSourceKind::CustomDruRule && !esc_a && !esc_b) {
        // An area/layer/pair custom rule overrides the default net-class clearance (e.g. tighter BGA rule area
        // or wider HV/layer rule), while never dropping below a hard keep-away floor.
        need = std::max(dru_eff + margin_um, ka > 0.0 ? ka + margin_um : 0.0);
    } else {
        need = std::max(need, dru_eff + margin_um);
    }
    return need;
}

double PolicyContext::effective_pair_clearance_span(int net_a, int net_b, int l_lo, int l_hi, const Shape& shape_a,
                                                    const Shape& shape_b, double base_need_um, double margin_um,
                                                    DruItemType type_a, DruItemType type_b) const {
    if (!keep_away_hard_active && !dru_active) return base_need_um;
    const double ka = pair_hard_clearance(net_a, net_b);
    const double ka_floor = ka > 0.0 ? (ka + margin_um) : 0.0;
    if (!dru_active || !dru) return std::max(base_need_um, ka_floor);

    auto shape_pts = [](const Shape& sh) -> std::pair<Vec2, Vec2> {
        if (sh.kind == Shape::Kind::Capsule) return {sh.a, sh.b};
        if (sh.kind == Shape::Kind::Polygon && !sh.pts.empty()) {
            const Box bb = sh.bbox();
            const Vec2 mid{0.5 * (bb.x0 + bb.x1), 0.5 * (bb.y0 + bb.y1)};
            return {mid, mid};
        }
        return {sh.a, sh.a};
    };
    const auto [aa, ab] = shape_pts(shape_a);
    const auto [ba, bb] = shape_pts(shape_b);
    const int lo = std::clamp(l_lo < 0 ? 0 : l_lo, 0, std::max(0, nl - 1));
    const int hi = std::clamp(l_hi < 0 ? std::max(0, nl - 1) : l_hi, lo, std::max(0, nl - 1));
    double need = ka_floor;
    for (int l = lo; l <= hi; ++l) {
        need = std::max(need, effective_pair_clearance(net_a, net_b, l, aa, ab, base_need_um, margin_um, type_a, type_b));
        need = std::max(need, effective_pair_clearance(net_b, net_a, l, ba, bb, base_need_um, margin_um, type_b, type_a));
    }
    return need;
}

bool PolicyContext::check_dru_segment(int net, int layer, Vec2 a, Vec2 b, double width_um, double margin_um,
                                      std::string* reason) const {
    if (!dru_active || !dru) return true;
    const int dn = (net >= 0 && net < nn) ? board_to_dru_net[static_cast<std::size_t>(net)] : -1;
    const int dl = (layer >= 0 && layer < nl) ? board_to_dru_layer[static_cast<std::size_t>(layer)] : -1;
    const Vec2 ka = to_kicad(a);
    const Vec2 kb = to_kicad(b);
    const double hw = width_um * 0.5;

    // 1. Keepout zones & custom (constraint disallow ...) rules.
    std::string blk;
    if (dru->is_segment_blocked_by_keepout(ka, kb, hw, margin_um, dl, KeepoutQueryKind::Track, dn, &blk)) {
        if (reason) *reason = "DRU keepout/disallow: " + blk;
        return false;
    }

    // 2. Area/layer-scoped track width minimum.
    if (!is_net_escalated(net) && dn >= 0 && dl >= 0) {
        WidthQuery wq;
        wq.net_idx = dn;
        wq.layer_idx = dl;
        wq.item_type = DruItemType::Track;
        if (norm(kb - ka) > kZeroGap) wq.segment_um = std::make_pair(ka, kb);
        else wq.point_um = ka;
        const ResolvedScalarRule tw = dru->query_track_width(wq);
        if (tw.source_kind == RuleSourceKind::CustomDruRule && tw.min_um && width_um + 1e-3 < *tw.min_um) {
            if (reason) {
                std::ostringstream ss;
                ss << "DRU track_width " << width_um << " um < min " << *tw.min_um << " um (" << tw.source_name << ")";
                *reason = ss.str();
            }
            return false;
        }
    }

    // 3. Exact-shape solder-mask opening clearance (handles concave/L-shaped F.Mask/B.Mask openings).
    if (dru->solder_mask_opening_count() > 0) {
        const MaskClearanceResult mr = dru->check_solder_mask_clearance(ka, kb, hw, dl, dn, margin_um);
        if (!mr.clear) {
            if (reason) *reason = "DRU solder-mask clearance: " + mr.blocking_name;
            return false;
        }
    }

    // 4. Netless-pad copper & mounting-hole / drill-hole clearances.
    if (!dru->netless_pad_obstacles().empty()) {
        const HoleClearanceCheck hr = dru->check_netless_pad_and_hole_clearance(ka, kb, hw + margin_um, dl, dn);
        if (!hr.clear) {
            if (reason) *reason = "DRU netless/hole clearance: " + hr.obstacle_label;
            return false;
        }
    }
    return true;
}

bool PolicyContext::check_dru_via(int net, Vec2 pos, double diameter_um, double drill_um, int l_from, int l_to,
                                  ViaKind kind, double margin_um, std::string* reason) const {
    if (!dru_active || !dru) return true;
    const int dn = (net >= 0 && net < nn) ? board_to_dru_net[static_cast<std::size_t>(net)] : -1;
    const int lo = std::max(0, std::min(l_from, l_to));
    const int hi = std::min(nl - 1, std::max(l_from, l_to));
    const int dl0 = (lo < nl) ? board_to_dru_layer[static_cast<std::size_t>(lo)] : -1;
    const int dl1 = (hi < nl) ? board_to_dru_layer[static_cast<std::size_t>(hi)] : -1;
    const uint64_t dru_mask = board_span_to_dru_mask(lo, hi);
    const Vec2 kpos = to_kicad(pos);
    const double vr = diameter_um * 0.5;

    // 1. Keepout zones & custom (constraint disallow via|through_via|...) rules.
    std::string blk;
    if (dru->is_via_blocked_by_keepout(kpos, vr, margin_um, dru_mask, dn, &blk)) {
        if (reason) *reason = "DRU via keepout/disallow: " + blk;
        return false;
    }

    // 2. Area/condition-aware via rules (disallow blind/micro/through, allowed spans, custom min dia/drill).
    if (dn >= 0 && dl0 >= 0 && dl1 >= 0) {
        const ViaRuleResolution vrr = dru->query_via_rules(dn, dl0, dl1, kpos);
        if ((kind == ViaKind::Through && !vrr.allow_through) ||
            (kind == ViaKind::Blind && !vrr.allow_blind) ||
            (kind == ViaKind::Buried && !vrr.allow_buried) ||
            (kind == ViaKind::Micro && !vrr.allow_micro)) {
            if (reason) *reason = "DRU via kind disallowed at location";
            return false;
        }
        if (!vrr.allowed_spans.empty()) {
            const uint64_t b0 = (dl0 >= 0 && dl0 < 64) ? (uint64_t{1} << dl0) : 0;
            const uint64_t b1 = (dl1 >= 0 && dl1 < 64) ? (uint64_t{1} << dl1) : 0;
            bool span_ok = false;
            for (const auto& [ma, mb] : vrr.allowed_spans) {
                if (((ma & b0) != 0 && (mb & b1) != 0) || ((ma & b1) != 0 && (mb & b0) != 0)) {
                    span_ok = true;
                    break;
                }
            }
            if (!span_ok) {
                if (reason) *reason = "DRU via span disallowed at location";
                return false;
            }
        }
        if (!is_net_escalated(net)) {
            if (vrr.diameter.source_kind == RuleSourceKind::CustomDruRule && vrr.diameter.min_um &&
                diameter_um > 0.0 && diameter_um + 1e-3 < *vrr.diameter.min_um) {
                if (reason) *reason = "DRU via diameter below custom rule min (" + vrr.diameter.source_name + ")";
                return false;
            }
            if (vrr.drill.source_kind == RuleSourceKind::CustomDruRule && vrr.drill.min_um &&
                drill_um > 0.0 && drill_um + 1e-3 < *vrr.drill.min_um) {
                if (reason) *reason = "DRU via drill below custom rule min (" + vrr.drill.source_name + ")";
                return false;
            }
        }
    }

    // 3. Exact-shape solder-mask opening clearance on every spanned layer.
    if (dru->solder_mask_opening_count() > 0) {
        for (int l = lo; l <= hi; ++l) {
            const int dl = board_to_dru_layer[static_cast<std::size_t>(l)];
            if (dl < 0) continue;
            const MaskClearanceResult mr = dru->check_solder_mask_clearance(kpos, kpos, vr, dl, dn, margin_um);
            if (!mr.clear) {
                if (reason) *reason = "DRU via solder-mask clearance: " + mr.blocking_name;
                return false;
            }
        }
    }

    // 4. Netless-pad copper & mounting-hole / drill-hole clearances & hole-to-hole spacing.
    if (!dru->netless_pad_obstacles().empty()) {
        for (int l = lo; l <= hi; ++l) {
            const int dl = board_to_dru_layer[static_cast<std::size_t>(l)];
            if (dl < 0) continue;
            const HoleClearanceCheck hr = dru->check_netless_pad_and_hole_clearance(kpos, kpos, vr + margin_um, dl, dn);
            if (!hr.clear) {
                if (reason) *reason = "DRU via netless/hole clearance: " + hr.obstacle_label;
                return false;
            }
        }
        if (drill_um > 0.0 && area_pad_holes.empty()) {
            const double bound = dru->hole_to_hole_bound_um() + 1.0;
            for (const auto& obs : dru->netless_pad_obstacles()) {
                if (obs.drill_um <= 0.0) continue;
                const double hole_radii = 0.5 * (drill_um + 2.0 * margin_um + obs.drill_um);
                if (norm(obs.hole_position_um - kpos) > hole_radii + bound) continue;
                const HoleSpacingScope scope{{pos, vr}, {to_kicad(obs.hole_position_um), obs.hole_shape.r}, lo, hi};
                const double gap = scope.minimum(*this, dn < 0, 0, 0);
                if (norm(obs.hole_position_um - kpos) < hole_radii + gap - 1e-3) {
                    if (reason) *reason = "DRU via hole-to-hole clearance: " + obs.footprint_ref + "." + obs.pad_number;
                    return false;
                }
            }
        }
    }
    // Both search and verification reach this check, including a plated hole
    // that does not need an extra copper-clearance obstacle.
    if (drill_um > 0 && !area_pad_holes.empty()) {
        const double bound = dru->hole_to_hole_bound_um() + margin_um;
        for (const auto& pad : area_pad_holes) {
            const double wall = dist_point_shape(kpos, pad.drill) - drill_um / 2;
            if (wall >= bound) continue;
            const HoleSpacingScope scope{{pos, vr}, {}, lo, hi};
            if (wall < scope.minimum(*this, dn == pad.net, 0, margin_um, &pad) - 1e-3) {
                if (reason) *reason = "DRU via hole-to-hole clearance: " + pad.label;
                return false;
            }
        }
    }
    return true;
}

double PolicyContext::dru_hole_clearance(int net, int layer, Vec2 pos, double base_hole_um, double margin_um) const {
    if (!dru_active || !dru) return base_hole_um;
    const int dn = (net >= 0 && net < nn) ? board_to_dru_net[static_cast<std::size_t>(net)] : -1;
    const int dl = (layer >= 0 && layer < nl) ? board_to_dru_layer[static_cast<std::size_t>(layer)] : -1;
    if (dn < 0) return base_hole_um;
    const ResolvedScalarRule hr = dru->query_hole_clearance(dn, dl, to_kicad(pos));
    return std::max(base_hole_um, hr.effective_um + margin_um);
}

EscalatedNetFloorMap build_escalated_floors_from_result(const Board& b, const RouteResult& r,
                                                        const RouterOptions& opt) {
    EscalatedNetFloorMap out;
    if (!r.used_fab_floor_escalation || r.escalated_nets.empty() ||
        opt.escalation.mode != EscalationMode::Disclosed) {
        return out;
    }
    FabFloorSpec floor =
        (opt.dru_engine && opt.dru_engine->escalation_policy().fab_tier != FabTier::None)
            ? opt.dru_engine->active_fab_floor()
            : fab_tier_preset(opt.escalation.fab_tier);
    if (opt.escalation.overrides.min_track_width_um) floor.min_track_width_um = *opt.escalation.overrides.min_track_width_um;
    if (opt.escalation.overrides.min_clearance_um) floor.min_clearance_um = *opt.escalation.overrides.min_clearance_um;
    if (opt.escalation.overrides.min_via_diameter_um)
        floor.min_via_diameter_um = *opt.escalation.overrides.min_via_diameter_um;
    if (opt.escalation.overrides.min_via_drill_um) floor.min_via_drill_um = *opt.escalation.overrides.min_via_drill_um;

    const PolicyContext base_pol = PolicyContext::build(b, opt);
    for (const std::string& nname : r.escalated_nets) {
        const int ni = b.net_index(nname);
        if (ni < 0) continue;
        const Net& bn = b.nets[static_cast<std::size_t>(ni)];
        const double orig_w = bn.width > 0.0 ? bn.width : b.default_width;
        const double orig_c = bn.clearance > 0.0 ? bn.clearance : b.default_clearance;
        const bool no_neck = base_pol.is_neckdown_forbidden(ni);
        const double eff_w = (!no_neck && floor.min_track_width_um > 0.0) ? std::min(orig_w, floor.min_track_width_um)
                                                                          : orig_w;
        const double eff_c = (floor.min_clearance_um > 0.0) ? std::min(orig_c, floor.min_clearance_um) : orig_c;
        out[nname] = EscalatedNetFloor{eff_w, eff_c};
    }
    return out;
}

int audit_kelvin_routes(const Board& b, const RouteResult& r, const PolicyContext& policy,
                        std::vector<Violation>* out_violations) {
    if (!policy.kelvin_active || !policy.dru) return 0;
    int total_violations = 0;
    const int nl = static_cast<int>(b.layers.size());
    constexpr double kTouchTol = 2.0;

    auto shape_touch_point = [](const Shape& a, const Shape& b_sh) -> Vec2 {
        if (a.kind == Shape::Kind::Circle) return a.a;
        if (b_sh.kind == Shape::Kind::Circle) return b_sh.a;
        if (a.kind == Shape::Kind::Capsule && b_sh.kind == Shape::Kind::Capsule) {
            // Find closest endpoint pair or segment intersection midpoint.
            if (segments_intersect(a.a, a.b, b_sh.a, b_sh.b)) {
                const Vec2 d = a.b - a.a, e = b_sh.b - b_sh.a;
                const double denom = cross(d, e);
                if (std::fabs(denom) > 1e-9) {
                    const double t = std::clamp(cross(b_sh.a - a.a, e) / denom, 0.0, 1.0);
                    return a.a + d * t;
                }
            }
            const std::array<Vec2, 4> pts = {a.a, a.b, b_sh.a, b_sh.b};
            double best_d = 1e300;
            Vec2 best_p = a.a;
            for (int i = 0; i < 2; ++i) {
                const double d = dist_point_segment(pts[static_cast<std::size_t>(i)], b_sh.a, b_sh.b);
                if (d < best_d) {
                    best_d = d;
                    best_p = pts[static_cast<std::size_t>(i)];
                }
            }
            for (int i = 2; i < 4; ++i) {
                const double d = dist_point_segment(pts[static_cast<std::size_t>(i)], a.a, a.b);
                if (d < best_d) {
                    best_d = d;
                    best_p = pts[static_cast<std::size_t>(i)];
                }
            }
            return best_p;
        }
        return a.a;
    };

    for (int ni = 0; ni < static_cast<int>(b.nets.size()); ++ni) {
        if (!policy.is_kelvin_net(ni) || static_cast<std::size_t>(ni) >= r.nets.size()) continue;
        const Net& bn = b.nets[static_cast<std::size_t>(ni)];
        const NetRoute& nr = r.nets[static_cast<std::size_t>(ni)];
        const int dn = policy.board_to_dru_net[static_cast<std::size_t>(ni)];

        for (const auto& kinfo : policy.kelvin_by_net[static_cast<std::size_t>(ni)]) {
            if (kinfo.star_pad_k < 0 || kinfo.sense_pad_ks.empty() || kinfo.power_pad_ks.empty()) continue;

            // Build non-star copper connectivity graph: every non-star pad, routed wire segment,
            // retained fixed wire segment, routed via, and retained fixed via.
            // Two items connect in this graph ONLY when they touch outside an accepted star-pad join.
            struct Item {
                int layer_lo = 0;
                int layer_hi = 0;
                Shape shape;
                int pad_k = -1;
            };
            std::vector<Item> items;
            std::vector<int> pad_first_item(bn.pads.size(), -1);

            for (std::size_t k = 0; k < bn.pads.size(); ++k) {
                if (static_cast<int>(k) == kinfo.star_pad_k) continue;  // star pad is the legal join boundary
                const Pad& pad = b.pads[static_cast<std::size_t>(bn.pads[k])];
                for (const auto& cs : pad.copper) {
                    const int lo = cs.layer < 0 ? 0 : cs.layer;
                    const int hi = cs.layer < 0 ? std::max(0, nl - 1) : cs.layer;
                    if (pad_first_item[k] < 0) pad_first_item[k] = static_cast<int>(items.size());
                    items.push_back({lo, hi, cs.shape, static_cast<int>(k)});
                }
            }
            auto add_wire = [&](int layer, double width, const std::vector<Vec2>& pts) {
                for (std::size_t i = 0; i + 1 < pts.size(); ++i) {
                    items.push_back({layer, layer, Shape::capsule(pts[i], pts[i + 1], std::max(width * 0.5, 1.0)), -1});
                }
            };
            auto add_via = [&](int padstack, Vec2 pos) {
                double rad = 100.0;
                int lo = 0, hi = std::max(0, nl - 1);
                if (padstack >= 0 && static_cast<std::size_t>(padstack) < b.vias.size()) {
                    const ViaPadstack& vp = b.vias[static_cast<std::size_t>(padstack)];
                    rad = std::max(vp.diameter * 0.5, 1.0);
                    const LayerSpan sp = effective_via_span(b, vp);
                    if (sp.valid(nl)) {
                        lo = sp.from;
                        hi = sp.to;
                    }
                }
                items.push_back({lo, hi, Shape::circle(pos, rad), -1});
            };
            for (const RoutedWire& w : nr.wires) add_wire(w.layer, w.width, w.pts);
            for (const RoutedVia& v : nr.vias) add_via(v.padstack, v.pos);
            for (std::size_t fi = 0; fi < b.fixed_wires.size(); ++fi) {
                if (b.fixed_wires[fi].net != ni) continue;
                if (fi < r.fixed_wire_removed.size() && r.fixed_wire_removed[fi]) continue;
                add_wire(b.fixed_wires[fi].layer, b.fixed_wires[fi].width, b.fixed_wires[fi].pts);
            }
            for (const auto& [src, part] : r.fixed_wire_kept_parts) {
                (void)src;
                if (part.net == ni) add_wire(part.layer, part.width, part.pts);
            }
            for (std::size_t fi = 0; fi < b.fixed_vias.size(); ++fi) {
                if (b.fixed_vias[fi].net != ni) continue;
                if (fi < r.fixed_via_removed.size() && r.fixed_via_removed[fi]) continue;
                add_via(b.fixed_vias[fi].padstack, b.fixed_vias[fi].pos);
            }

            std::vector<int> up(items.size());
            std::iota(up.begin(), up.end(), 0);
            auto uf_find = [&](int x) {
                while (up[static_cast<std::size_t>(x)] != x) {
                    up[static_cast<std::size_t>(x)] = up[static_cast<std::size_t>(up[static_cast<std::size_t>(x)])];
                    x = up[static_cast<std::size_t>(x)];
                }
                return x;
            };
            auto uf_unite = [&](int a_idx, int b_idx) {
                a_idx = uf_find(a_idx);
                b_idx = uf_find(b_idx);
                if (a_idx != b_idx) up[static_cast<std::size_t>(b_idx)] = a_idx;
            };
            // Unite multiple copper shapes belonging to the same non-star pad.
            for (std::size_t i = 0; i < items.size(); ++i) {
                if (items[i].pad_k >= 0) uf_unite(pad_first_item[static_cast<std::size_t>(items[i].pad_k)],
                                                  static_cast<int>(i));
            }
            std::vector<Box> bbs(items.size());
            for (std::size_t i = 0; i < items.size(); ++i) bbs[i] = items[i].shape.bbox();

            auto is_accepted_star_join = [&](Vec2 pt, int overlap_lo, int overlap_hi) -> bool {
                for (int l = overlap_lo; l <= overlap_hi; ++l) {
                    const int dl = (l >= 0 && l < policy.nl) ? policy.board_to_dru_layer[static_cast<std::size_t>(l)] : -1;
                    if (dn >= 0 && dl >= 0) {
                        const KelvinJoinCheck kc = policy.dru->check_kelvin_join(dn, PolicyContext::to_kicad(pt), dl);
                        if (kc.verdict == KelvinJoinVerdict::AcceptedAtStarPad) return true;
                    } else if (l >= 0 && l < 64 && (kinfo.star_layer_mask & (uint64_t{1} << l)) != 0 &&
                               dist_point_shape(pt, kinfo.star_shape_board) <= kTouchTol) {
                        return true;
                    }
                }
                return false;
            };

            for (std::size_t i = 0; i < items.size(); ++i) {
                for (std::size_t j = i + 1; j < items.size(); ++j) {
                    const int ov_lo = std::max(items[i].layer_lo, items[j].layer_lo);
                    const int ov_hi = std::min(items[i].layer_hi, items[j].layer_hi);
                    if (ov_lo > ov_hi) continue;
                    if (bbs[i].x1 + kTouchTol < bbs[j].x0 || bbs[j].x1 + kTouchTol < bbs[i].x0 ||
                        bbs[i].y1 + kTouchTol < bbs[j].y0 || bbs[j].y1 + kTouchTol < bbs[i].y0)
                        continue;
                    if (dist_shape_shape(items[i].shape, items[j].shape) > kTouchTol) continue;
                    const Vec2 tpt = shape_touch_point(items[i].shape, items[j].shape);
                    if (is_accepted_star_join(tpt, ov_lo, ov_hi)) continue;
                    uf_unite(static_cast<int>(i), static_cast<int>(j));
                }
            }

            const auto& krule = policy.dru->kelvin_sense_rules()[static_cast<std::size_t>(kinfo.rule_idx)];
            for (int sk : kinfo.sense_pad_ks) {
                const int s_it = pad_first_item[static_cast<std::size_t>(sk)];
                if (s_it < 0) continue;
                const int s_root = uf_find(s_it);
                for (int pk : kinfo.power_pad_ks) {
                    const int p_it = pad_first_item[static_cast<std::size_t>(pk)];
                    if (p_it < 0) continue;
                    if (uf_find(p_it) == s_root) {
                        ++total_violations;
                        if (out_violations) {
                            const Pad& spad = b.pads[static_cast<std::size_t>(bn.pads[static_cast<std::size_t>(sk)])];
                            out_violations->push_back(
                                {"Kelvin star-point violation on net '" + bn.name + "': sense pad " + spad.ref + "." +
                                     spad.pin + " joins power branch outside star pad " + krule.star_footprint_ref +
                                     "." + krule.star_pad_number,
                                 ni, ni, spad.pos});
                        }
                        break;
                    }
                }
            }
        }
    }
    return total_violations;
}

}  // namespace kr::detail
