// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/bus_router.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <set>
#include <stdexcept>
#include <tuple>
#include <unordered_map>
#include <utility>

namespace kr {

namespace {

constexpr double kEpsUm = 1e-4;

std::int64_t round_nm(double um) {
    if (!std::isfinite(um)) return 0;
    return static_cast<std::int64_t>(std::llround(um * 1000.0));
}

bool is_bus_tag_prefix_local(const std::string& tag) {
    if (tag.size() < 4) return false;
    return (tag[0] == 'b' || tag[0] == 'B') && (tag[1] == 'u' || tag[1] == 'U') &&
           (tag[2] == 's' || tag[2] == 'S') && tag[3] == ':';
}

int count_result_vias(const RouteResult& r) {
    int total = 0;
    for (const auto& nr : r.nets) total += static_cast<int>(nr.vias.size());
    return total;
}

std::string resolve_kicad_copper_layer_name(const Board& board, int layer_idx, const KiCadPcb& pcb) {
    if (layer_idx >= 0 && static_cast<std::size_t>(layer_idx) < board.layers.size()) {
        const std::string& raw = board.layers[static_cast<std::size_t>(layer_idx)].name;
        if (pcb.find_layer(raw) != nullptr) return raw;
    }
    const std::vector<std::string> copper = pcb.copper_layer_names();
    if (layer_idx >= 0 && static_cast<std::size_t>(layer_idx) < copper.size()) {
        return copper[static_cast<std::size_t>(layer_idx)];
    }
    if (layer_idx >= 0 && static_cast<std::size_t>(layer_idx) < board.layers.size()) {
        return board.layers[static_cast<std::size_t>(layer_idx)].name;
    }
    return "F.Cu";
}

// Match a single Board-frame GuidePolyline to its target net indices in `board`.
std::vector<int> match_guide_to_board_nets(const Board& board, const GuidePolyline& gp, double tol_um) {
    std::vector<int> matched;
    if (gp.pts_um.size() < 2) return matched;
    if (!gp.matched_net.empty()) {
        if (is_bus_tag_prefix_local(gp.tag)) {
            for (std::size_t ni = 0; ni < board.nets.size(); ++ni) {
                if (glob_match(gp.matched_net, board.nets[ni].name, false)) {
                    matched.push_back(static_cast<int>(ni));
                }
            }
            return matched;
        }
        for (std::size_t ni = 0; ni < board.nets.size(); ++ni) {
            if (board.nets[ni].name == gp.matched_net) {
                matched.push_back(static_cast<int>(ni));
                return matched;
            }
        }
        for (std::size_t ni = 0; ni < board.nets.size(); ++ni) {
            if (glob_match(gp.matched_net, board.nets[ni].name, false)) {
                matched.push_back(static_cast<int>(ni));
                return matched;
            }
        }
        return matched;
    }
    if (gp.closed) return matched;
    int best_net = -1;
    double best_score = std::numeric_limits<double>::infinity();
    for (std::size_t ni = 0; ni < board.nets.size(); ++ni) {
        const auto& npads = board.nets[ni].pads;
        if (npads.size() < 2) continue;
        for (std::size_t i = 0; i < npads.size(); ++i) {
            const Vec2 pi = board.pads[static_cast<std::size_t>(npads[i])].pos;
            for (std::size_t j = i + 1; j < npads.size(); ++j) {
                const Vec2 pj = board.pads[static_cast<std::size_t>(npads[j])].pos;
                const double df = norm(gp.pts_um.front() - pi) + norm(gp.pts_um.back() - pj);
                if (norm(gp.pts_um.front() - pi) <= tol_um && norm(gp.pts_um.back() - pj) <= tol_um && df < best_score) {
                    best_score = df;
                    best_net = static_cast<int>(ni);
                }
                const double dr = norm(gp.pts_um.front() - pj) + norm(gp.pts_um.back() - pi);
                if (norm(gp.pts_um.front() - pj) <= tol_um && norm(gp.pts_um.back() - pi) <= tol_um && dr < best_score) {
                    best_score = dr;
                    best_net = static_cast<int>(ni);
                }
            }
        }
    }
    if (best_net >= 0) matched.push_back(best_net);
    return matched;
}

bool is_single_layer_smd(const Pad& pad) {
    if (pad.copper.empty()) return false;
    int layer = -2;
    for (const auto& c : pad.copper) {
        if (c.layer < 0) return false;
        if (layer == -2) layer = c.layer;
        else if (layer != c.layer) return false;
    }
    return layer >= 0;
}

}  // namespace

GuidePolyline transform_guide_kicad_to_board(const GuidePolyline& guide, bool flip_y) {
    GuidePolyline out = guide;
    if (flip_y) {
        for (Vec2& pt : out.pts_um) pt.y = -pt.y;
    }
    return out;
}

std::vector<GuidePolyline> transform_guides_kicad_to_board(const std::vector<GuidePolyline>& guides, bool flip_y) {
    std::vector<GuidePolyline> out;
    out.reserve(guides.size());
    for (const auto& g : guides) out.push_back(transform_guide_kicad_to_board(g, flip_y));
    return out;
}

void apply_pin_swaps_to_board(Board& board, const PinSwapPlan& plan) {
    if (plan.final_assignments.empty()) return;

    std::unordered_map<std::string, int> net_by_name;
    net_by_name.reserve(board.nets.size());
    for (std::size_t ni = 0; ni < board.nets.size(); ++ni) {
        net_by_name[board.nets[ni].name] = static_cast<int>(ni);
    }

    struct PendingUpdate {
        std::vector<std::size_t> pad_indices;
        int new_net_idx = -1;
    };
    std::vector<PendingUpdate> updates;
    updates.reserve(plan.final_assignments.size());

    // Atomic preflight: verify every target pad, expected old net, and replacement net.
    for (const auto& fa : plan.final_assignments) {
        PendingUpdate upd;
        if (!fa.new_net.empty()) {
            auto it = net_by_name.find(fa.new_net);
            if (it == net_by_name.end()) {
                throw std::runtime_error("apply_pin_swaps_to_board: unknown replacement net '" + fa.new_net + "' for " +
                                         fa.ref + "-" + fa.pad);
            }
            upd.new_net_idx = it->second;
        }
        for (std::size_t pi = 0; pi < board.pads.size(); ++pi) {
            const Pad& pad = board.pads[pi];
            if (pad.ref != fa.ref) continue;
            const bool exact = (pad.pin == fa.pad);
            const bool dup = (!exact && pad.pin.size() > fa.pad.size() + 1 &&
                              pad.pin.compare(0, fa.pad.size(), fa.pad) == 0 && pad.pin[fa.pad.size()] == '@');
            if (!exact && !dup) continue;
            const std::string cur_net =
                (pad.net >= 0 && static_cast<std::size_t>(pad.net) < board.nets.size())
                    ? board.nets[static_cast<std::size_t>(pad.net)].name
                    : std::string{};
            if (cur_net != fa.old_net) {
                throw std::runtime_error("apply_pin_swaps_to_board: expected pad " + fa.ref + "-" + pad.pin +
                                         " on net '" + fa.old_net + "', found '" + cur_net + "'");
            }
            upd.pad_indices.push_back(pi);
        }
        if (upd.pad_indices.empty()) {
            throw std::runtime_error("apply_pin_swaps_to_board: pad " + fa.ref + "-" + fa.pad + " not found on board");
        }
        updates.push_back(std::move(upd));
    }

    // Commit updates and rebuild each net's canonical pad list.
    for (const auto& upd : updates) {
        for (std::size_t pi : upd.pad_indices) {
            board.pads[pi].net = upd.new_net_idx;
        }
    }
    for (auto& net : board.nets) net.pads.clear();
    for (std::size_t pi = 0; pi < board.pads.size(); ++pi) {
        const int ni = board.pads[pi].net;
        if (ni >= 0 && static_cast<std::size_t>(ni) < board.nets.size()) {
            board.nets[static_cast<std::size_t>(ni)].pads.push_back(static_cast<int>(pi));
        }
    }
}

std::vector<BgaRingOrderEntry> compute_bga_multi_ring_order(const Board& board) {
    std::vector<BgaRingOrderEntry> out;
    std::map<std::string, std::vector<int>> by_ref;
    for (std::size_t i = 0; i < board.pads.size(); ++i) {
        by_ref[board.pads[i].ref].push_back(static_cast<int>(i));
    }

    for (const auto& [ref, pads] : by_ref) {
        // Require at least 9 single-layer SMD pads forming a multi-row 2D array (BGA).
        std::vector<int> smd_pads;
        smd_pads.reserve(pads.size());
        for (int pi : pads) {
            if (is_single_layer_smd(board.pads[static_cast<std::size_t>(pi)])) smd_pads.push_back(pi);
        }
        if (smd_pads.size() < 9) continue;

        // Detect dominant nearest-neighbor spacing and principal orientation (0 deg vs 45 deg rotated).
        double min_nn = std::numeric_limits<double>::infinity();
        std::vector<Vec2> nn_vecs;
        nn_vecs.reserve(smd_pads.size());
        for (int pi : smd_pads) {
            const Vec2 pa = board.pads[static_cast<std::size_t>(pi)].pos;
            double best = std::numeric_limits<double>::infinity();
            Vec2 best_v{1.0, 0.0};
            for (int qi : smd_pads) {
                if (qi == pi) continue;
                const Vec2 dv = board.pads[static_cast<std::size_t>(qi)].pos - pa;
                const double d = norm(dv);
                if (d > kEpsUm && d < best) {
                    best = d;
                    best_v = dv;
                }
            }
            if (std::isfinite(best)) {
                min_nn = std::min(min_nn, best);
                nn_vecs.push_back(best_v);
            }
        }
        if (!std::isfinite(min_nn) || min_nn <= kEpsUm) continue;

        int axis_aligned = 0, diag_aligned = 0;
        for (const Vec2& v : nn_vecs) {
            const double ax = std::abs(v.x), ay = std::abs(v.y);
            if (ax < 0.25 * ay || ay < 0.25 * ax) ++axis_aligned;
            else if (std::abs(ax - ay) <= 0.25 * std::max(ax, ay)) ++diag_aligned;
        }
        const bool rotated45 = (diag_aligned > axis_aligned);
        const double inv_s2 = 0.70710678118654752440;
        auto to_frame = [&](Vec2 p) -> Vec2 {
            if (!rotated45) return p;
            return {(p.x + p.y) * inv_s2, (-p.x + p.y) * inv_s2};
        };

        Box bb;
        Vec2 centroid{0.0, 0.0};
        for (int pi : smd_pads) {
            const Vec2 q = to_frame(board.pads[static_cast<std::size_t>(pi)].pos);
            bb.add(q);
            centroid = centroid + q;
        }
        centroid = centroid * (1.0 / static_cast<double>(smd_pads.size()));
        const double span_x = bb.x1 - bb.x0;
        const double span_y = bb.y1 - bb.y0;
        if (span_x < 1.5 * min_nn || span_y < 1.5 * min_nn) continue;

        // Verify array has genuine interior balls (not a hollow perimeter QFN/QFP).
        const double pitch = rotated45 ? (min_nn * 0.70710678118654752440 * 1.41421356237309504880) : min_nn;
        const double row_step = std::max(1.0, pitch);
        int interior_count = 0;
        struct RawBall {
            int pi = -1;
            int net_id = -1;
            int ring = 0;
            int side = 0;
            double along = 0.0;
        };
        std::vector<RawBall> balls;
        balls.reserve(smd_pads.size());
        for (int pi : smd_pads) {
            const Pad& pad = board.pads[static_cast<std::size_t>(pi)];
            const Vec2 q = to_frame(pad.pos);
            const double dx_lo = q.x - bb.x0;
            const double dx_hi = bb.x1 - q.x;
            const double dy_lo = q.y - bb.y0;
            const double dy_hi = bb.y1 - q.y;
            const double d_edge = std::min({dx_lo, dx_hi, dy_lo, dy_hi});
            const int ring = std::max(0, static_cast<int>(std::floor(d_edge / row_step + 0.35)));
            if (ring >= 1) ++interior_count;
            // Assign exit quadrant / side.
            const Vec2 rel = q - centroid;
            int side = 0;
            double along = 0.0;
            if (std::abs(rel.x) >= std::abs(rel.y)) {
                side = rel.x >= 0.0 ? 0 : 1;
                along = q.y;
            } else {
                side = rel.y >= 0.0 ? 2 : 3;
                along = q.x;
            }
            balls.push_back({pi, pad.net, ring, side, along});
        }
        if (interior_count == 0) continue;

        std::sort(balls.begin(), balls.end(), [](const RawBall& a, const RawBall& b) {
            return std::make_tuple(a.ring, a.side, round_nm(a.along), a.pi) <
                   std::make_tuple(b.ring, b.side, round_nm(b.along), b.pi);
        });
        for (const auto& b : balls) {
            out.push_back({ref, b.pi, b.net_id, b.ring, b.side, b.along});
        }
    }
    return out;
}

std::vector<QfnPackageSummary> analyze_qfn_packages(const Board& board, double track_width_um, double clearance_um) {
    std::vector<QfnPackageSummary> out;
    const double w = (track_width_um > 0.0) ? track_width_um : std::max(100.0, board.default_width);
    const double c = (clearance_um > 0.0) ? clearance_um : std::max(100.0, board.default_clearance);

    std::map<std::string, std::vector<int>> by_ref;
    for (std::size_t i = 0; i < board.pads.size(); ++i) {
        by_ref[board.pads[i].ref].push_back(static_cast<int>(i));
    }

    for (const auto& [ref, pads] : by_ref) {
        std::vector<int> smd;
        for (int pi : pads) {
            if (is_single_layer_smd(board.pads[static_cast<std::size_t>(pi)])) smd.push_back(pi);
        }
        if (smd.size() < 6) continue;

        Box bb;
        Vec2 mid{0.0, 0.0};
        for (int pi : smd) {
            const Vec2 p = board.pads[static_cast<std::size_t>(pi)].pos;
            bb.add(p);
            mid = mid + p;
        }
        mid = mid * (1.0 / static_cast<double>(smd.size()));
        const double pw = bb.x1 - bb.x0;
        const double ph = bb.y1 - bb.y0;
        if (pw <= kEpsUm || ph <= kEpsUm) continue;

        std::vector<int> perim, inter;
        double perim_area_sum = 0.0;
        for (int pi : smd) {
            const Pad& pad = board.pads[static_cast<std::size_t>(pi)];
            const double dx_edge = std::min(pad.pos.x - bb.x0, bb.x1 - pad.pos.x);
            const double dy_edge = std::min(pad.pos.y - bb.y0, bb.y1 - pad.pos.y);
            const bool is_int = (dx_edge > 0.15 * pw && dy_edge > 0.15 * ph);
            if (!is_int) {
                perim.push_back(pi);
                Box pb;
                for (const auto& cs : pad.copper) pb.add(cs.shape.bbox());
                perim_area_sum += std::max(0.0, pb.x1 - pb.x0) * std::max(0.0, pb.y1 - pb.y0);
            } else {
                inter.push_back(pi);
            }
        }
        if (perim.size() < 6) continue;
        const double avg_perim_area = perim_area_sum / static_cast<double>(perim.size());
        int thermal_idx = -1;
        double max_interior_area = 0.0;
        for (int pi : inter) {
            const Pad& pad = board.pads[static_cast<std::size_t>(pi)];
            Box pb;
            for (const auto& cs : pad.copper) pb.add(cs.shape.bbox());
            const double area = std::max(0.0, pb.x1 - pb.x0) * std::max(0.0, pb.y1 - pb.y0);
            const bool covers_center = !pad.copper.empty() && point_in_shape(mid, pad.copper.front().shape);
            if ((covers_center && area > 2.0 * avg_perim_area) || area > 0.08 * pw * ph) {
                if (area > max_interior_area) {
                    max_interior_area = area;
                    thermal_idx = pi;
                }
            }
        }
        // Exclude full dense square BGAs where interior count >= perimeter count (no central thermal pad).
        if (thermal_idx < 0 && inter.size() >= perim.size()) continue;

        double min_pitch = std::numeric_limits<double>::infinity();
        for (std::size_t i = 0; i < perim.size(); ++i) {
            const Vec2 pa = board.pads[static_cast<std::size_t>(perim[i])].pos;
            for (std::size_t j = i + 1; j < perim.size(); ++j) {
                const double d = norm(board.pads[static_cast<std::size_t>(perim[j])].pos - pa);
                if (d > kEpsUm && d < min_pitch) min_pitch = d;
            }
        }
        if (!std::isfinite(min_pitch)) min_pitch = 0.0;

        double thermal_gap = std::numeric_limits<double>::infinity();
        if (thermal_idx >= 0) {
            const Pad& tp = board.pads[static_cast<std::size_t>(thermal_idx)];
            for (int pi : perim) {
                const Pad& pp = board.pads[static_cast<std::size_t>(pi)];
                for (const auto& a : pp.copper) {
                    for (const auto& b : tp.copper) {
                        if (a.layer == b.layer || a.layer < 0 || b.layer < 0) {
                            thermal_gap = std::min(thermal_gap, dist_shape_shape(a.shape, b.shape));
                        }
                    }
                }
            }
        }
        if (!std::isfinite(thermal_gap)) thermal_gap = 0.0;

        QfnPackageSummary s;
        s.ref = ref;
        s.perimeter_pads = static_cast<int>(perim.size());
        s.interior_pads = static_cast<int>(inter.size()) - (thermal_idx >= 0 ? 1 : 0);
        s.has_thermal_pad = (thermal_idx >= 0);
        s.min_pad_pitch_um = min_pitch;
        s.thermal_gap_um = thermal_gap;
        s.underpad_channel_viable = (!s.has_thermal_pad) || (s.thermal_gap_um >= w + 2.0 * c - kEpsUm);
        out.push_back(std::move(s));
    }
    return out;
}

int count_routed_bus_same_layer_crossings(const Board& board, const RouteResult& result, const BusPlan& plan) {
    (void)board;
    int total = 0;
    struct Seg {
        int net = -1;
        int layer = 0;
        Vec2 a, b;
    };
    for (const auto& cl : plan.clusters) {
        std::vector<Seg> segs;
        for (const auto& mem : cl.members) {
            if (mem.net_id < 0 || static_cast<std::size_t>(mem.net_id) >= result.nets.size()) continue;
            const NetRoute& nr = result.nets[static_cast<std::size_t>(mem.net_id)];
            for (const auto& w : nr.wires) {
                for (std::size_t k = 0; k + 1 < w.pts.size(); ++k) {
                    if (norm(w.pts[k + 1] - w.pts[k]) > kEpsUm) {
                        segs.push_back({mem.net_id, w.layer, w.pts[k], w.pts[k + 1]});
                    }
                }
            }
        }
        std::set<std::pair<int, int>> crossed_pairs;
        for (std::size_t i = 0; i < segs.size(); ++i) {
            for (std::size_t j = i + 1; j < segs.size(); ++j) {
                if (segs[i].net == segs[j].net || segs[i].layer != segs[j].layer) continue;
                if (segments_intersect(segs[i].a, segs[i].b, segs[j].a, segs[j].b)) {
                    const int lo = std::min(segs[i].net, segs[j].net);
                    const int hi = std::max(segs[i].net, segs[j].net);
                    crossed_pairs.insert({lo, hi});
                }
            }
        }
        total += static_cast<int>(crossed_pairs.size());
    }
    return total;
}

std::vector<GuideAdherenceMetric> measure_guide_adherence(const Board& board, const RouteResult& result,
                                                          const std::vector<GuidePolyline>& guides,
                                                          const GuideCorridorOptions& opt,
                                                          double match_tol_um) {
    std::vector<GuideAdherenceMetric> out;
    for (const auto& gp : guides) {
        if (gp.pts_um.size() < 2) continue;
        const std::vector<int> nets = match_guide_to_board_nets(board, gp, match_tol_um);
        for (int nid : nets) {
            if (nid < 0 || static_cast<std::size_t>(nid) >= result.nets.size()) continue;
            GuideAdherenceMetric m;
            m.net_name = board.nets[static_cast<std::size_t>(nid)].name;
            m.guide_id = gp.guide_id;
            m.guide_layer = gp.layer;
            double sum_dev = 0.0;
            const NetRoute& nr = result.nets[static_cast<std::size_t>(nid)];
            for (const auto& w : nr.wires) {
                for (std::size_t k = 0; k < w.pts.size(); ++k) {
                    const auto sample_pt = [&](Vec2 pt) {
                        const GuideCorridorScore sc = evaluate_guide_corridor_cost(pt, gp, opt);
                        m.max_deviation_um = std::max(m.max_deviation_um, sc.dist_um);
                        sum_dev += sc.dist_um;
                        ++m.wire_vertices_checked;
                        if (opt.mode == GuideCorridorMode::Hard && !sc.allowed) m.within_hard_limit = false;
                    };
                    sample_pt(w.pts[k]);
                    if (k + 1 < w.pts.size()) {
                        sample_pt((w.pts[k] + w.pts[k + 1]) * 0.5);
                    }
                }
            }
            if (m.wire_vertices_checked > 0) {
                m.mean_deviation_um = sum_dev / static_cast<double>(m.wire_vertices_checked);
            }
            out.push_back(std::move(m));
        }
    }
    return out;
}

std::string write_routed_kicad_pcb(const Board& board, const RouteResult& result, const KiCadPcb& pcb, bool flip_y) {
    KiCadEditSet edits;
    const auto to_kicad = [flip_y](Vec2 p) -> Vec2 { return {p.x, flip_y ? -p.y : p.y}; };
    for (std::size_t ni = 0; ni < board.nets.size() && ni < result.nets.size(); ++ni) {
        const std::string& net_name = board.nets[ni].name;
        const KiCadNet* kn = pcb.find_net(net_name);
        const int kid = kn ? kn->id : -1;
        const NetRoute& nr = result.nets[ni];
        for (const auto& w : nr.wires) {
            if (w.pts.size() < 2) continue;
            const std::string lname = resolve_kicad_copper_layer_name(board, w.layer, pcb);
            for (std::size_t k = 0; k + 1 < w.pts.size(); ++k) {
                if (norm(w.pts[k + 1] - w.pts[k]) <= kEpsUm) continue;
                KiCadSegment seg;
                seg.start_um = to_kicad(w.pts[k]);
                seg.end_um = to_kicad(w.pts[k + 1]);
                seg.width_um = w.width;
                seg.layer = lname;
                seg.net_name = net_name;
                seg.net_id = kid;
                edits.add_segments.push_back(std::move(seg));
            }
        }
        for (const auto& v : nr.vias) {
            if (v.padstack < 0 || static_cast<std::size_t>(v.padstack) >= board.vias.size()) continue;
            KiCadVia kv = make_kicad_via(board, static_cast<int>(ni), v.padstack, v.pos, flip_y, &pcb);
            if (kid >= 0) kv.net_id = kid;
            edits.add_vias.push_back(std::move(kv));
        }
    }
    return pcb.write_with_edits(edits);
}

BusRouteResult route_with_bus_and_guides(const Board& board, const KiCadPcb* pcb, const BusRouteOptions& opt) {
    BusRouteResult out;
    out.routed_board = board;

    // 1. Optional pre-route allow-listed Hungarian pin swapping + ECO + lossless .kicad_pcb rewrite.
    std::optional<KiCadPcb> active_pcb;
    if (pcb != nullptr &&
        (!opt.swappable_pin_groups.empty() || !opt.pin_swap_options.requested_candidate_pads.empty())) {
        out.pin_swap_plan = optimize_pin_swaps(*pcb, opt.swappable_pin_groups, opt.pin_swap_options);
        out.eco_json = format_pin_swap_eco_json(out.pin_swap_plan);
        if (!out.pin_swap_plan.final_assignments.empty()) {
            const std::string rewritten = apply_pin_swaps_to_pcb_text(
                pcb->raw_text, out.pin_swap_plan, &out.warnings, opt.pin_swap_options.allow_routed_pads);
            if (opt.emit_updated_pcb_text) out.updated_pcb_text = rewritten;
            active_pcb = read_kicad_pcb(rewritten);
            apply_pin_swaps_to_board(out.routed_board, out.pin_swap_plan);
        } else if (opt.emit_updated_pcb_text) {
            out.updated_pcb_text = pcb->raw_text;
        }
    } else if (pcb != nullptr && opt.emit_updated_pcb_text) {
        out.updated_pcb_text = pcb->raw_text;
    }

    // 2. Parse, match, and transform User.* guide polylines (KiCad Y-down -> Board Y-up).
    const KiCadPcb* guide_pcb = active_pcb ? &(*active_pcb) : pcb;
    if (guide_pcb != nullptr && opt.parse_pcb_guides) {
        std::vector<GuidePolyline> parsed =
            parse_user_guide_polylines(guide_pcb->raw_text, opt.guide_parse_options, &out.warnings);
        match_guides_to_pcb(parsed, *guide_pcb, opt.guide_endpoint_match_tol_um);
        std::vector<GuidePolyline> board_guides = transform_guides_kicad_to_board(parsed, opt.flip_pcb_guides_y);
        out.applied_guides.insert(out.applied_guides.end(), std::make_move_iterator(board_guides.begin()),
                                  std::make_move_iterator(board_guides.end()));
    }
    for (const auto& g : opt.extra_guides_board) out.applied_guides.push_back(g);

    // 3. Bus corridor clustering + stub layer optimization + BGA/QFN escape analysis.
    if (opt.enable_bus_corridors) {
        out.bus_plan = cluster_buses(out.routed_board, opt.bus_options);
        std::vector<int> sig_layers;
        for (int l = 0; l < static_cast<int>(out.routed_board.layers.size()); ++l) {
            if (!out.routed_board.layers[static_cast<std::size_t>(l)].power) sig_layers.push_back(l);
        }
        if (sig_layers.empty()) {
            for (int l = 0; l < static_cast<int>(out.routed_board.layers.size()); ++l) sig_layers.push_back(l);
        }
        for (auto& cl : out.bus_plan.clusters) {
            out.bus_crossings_before += cl.same_layer_crossings_before;
            if (opt.optimize_stub_layers && sig_layers.size() >= 2) {
                optimize_bus_stub_layers(cl, sig_layers);
            }
        }
    }
    out.qfn_packages = analyze_qfn_packages(out.routed_board, out.routed_board.default_width,
                                            out.routed_board.default_clearance);
    out.bga_ring_order = compute_bga_multi_ring_order(out.routed_board);

    // 4. Configure RouterOptions and route.
    RouterOptions ro = opt.router_options;
    ro.bus_corridors = opt.enable_bus_corridors;
    ro.bus_optimize_stub_layers = opt.optimize_stub_layers;
    ro.bus_options = opt.bus_options;
    ro.bus_attraction = opt.bus_attraction;
    ro.guide_polylines = out.applied_guides;
    ro.guide_options = opt.guide_corridor_options;
    if (opt.enable_escape_lanes) ro.escape_lanes = true;
    if (opt.enable_qfn_underpad_escape) ro.qfn_underpad_escape = true;

    if (opt.enable_bga_ring_order && ro.bus_net_order_override.empty() && !out.bga_ring_order.empty()) {
        std::set<int> seen;
        for (const auto& entry : out.bga_ring_order) {
            if (entry.net_id >= 0 && seen.insert(entry.net_id).second) {
                ro.bus_net_order_override.push_back(entry.net_id);
            }
        }
    }

    out.route = route_board(out.routed_board, ro);

    // 5. Compute post-route quality metrics.
    out.vias_routed = count_result_vias(out.route);
    if (opt.enable_bus_corridors) {
        out.bus_crossings_after = count_routed_bus_same_layer_crossings(out.routed_board, out.route, out.bus_plan);
    }
    if (!out.applied_guides.empty()) {
        out.guide_metrics = measure_guide_adherence(out.routed_board, out.route, out.applied_guides,
                                                    opt.guide_corridor_options, opt.guide_endpoint_match_tol_um);
        double weighted_sum = 0.0;
        int total_verts = 0;
        for (const auto& gm : out.guide_metrics) {
            out.max_guide_deviation_um = std::max(out.max_guide_deviation_um, gm.max_deviation_um);
            weighted_sum += gm.mean_deviation_um * static_cast<double>(gm.wire_vertices_checked);
            total_verts += gm.wire_vertices_checked;
        }
        if (total_verts > 0) {
            out.mean_guide_deviation_um = weighted_sum / static_cast<double>(total_verts);
        }
    }

    if (opt.compute_baseline_comparison) {
        RouterOptions base_ro = opt.router_options;
        base_ro.bus_corridors = false;
        base_ro.guide_polylines.clear();
        base_ro.bus_net_order_override.clear();
        base_ro.qfn_underpad_escape = false;
        const RouteResult base_res = route_board(out.routed_board, base_ro);
        out.vias_saved_vs_baseline = count_result_vias(base_res) - out.vias_routed;
    }

    return out;
}

}  // namespace kr
