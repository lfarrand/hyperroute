// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/bus_router.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <limits>
#include <map>
#include <set>
#include <sstream>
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

struct PolyProjection {
    Vec2 nearest;
    double dist_um = 0.0;
    double along_um = 0.0;
};

PolyProjection project_onto_guide(Vec2 p, const GuidePolyline& gp) {
    PolyProjection best;
    if (gp.pts_um.empty()) return best;
    if (gp.pts_um.size() == 1) {
        best.nearest = gp.pts_um.front();
        best.dist_um = norm(p - best.nearest);
        return best;
    }
    best.dist_um = std::numeric_limits<double>::infinity();
    const std::size_t seg_count = gp.closed ? gp.pts_um.size() : (gp.pts_um.size() - 1);
    double accum = 0.0;
    for (std::size_t i = 0; i < seg_count; ++i) {
        const Vec2 a = gp.pts_um[i];
        const Vec2 b = gp.pts_um[(i + 1) % gp.pts_um.size()];
        const Vec2 ab = b - a;
        const double len2 = ab.x * ab.x + ab.y * ab.y;
        const double len = std::sqrt(len2);
        double t = 0.0;
        if (len2 > 1e-12) {
            t = std::clamp(((p.x - a.x) * ab.x + (p.y - a.y) * ab.y) / len2, 0.0, 1.0);
        }
        const Vec2 q = a + ab * t;
        const double d = norm(p - q);
        if (d + 1e-9 < best.dist_um) {
            best.dist_um = d;
            best.nearest = q;
            best.along_um = accum + t * len;
        }
        accum += len;
    }
    return best;
}

Vec2 point_at_guide_along(const GuidePolyline& gp, double target_along_um) {
    if (gp.pts_um.empty()) return {0.0, 0.0};
    if (gp.pts_um.size() == 1) return gp.pts_um.front();
    const std::size_t seg_count = gp.closed ? gp.pts_um.size() : (gp.pts_um.size() - 1);
    double accum = 0.0;
    for (std::size_t i = 0; i < seg_count; ++i) {
        const Vec2 a = gp.pts_um[i];
        const Vec2 b = gp.pts_um[(i + 1) % gp.pts_um.size()];
        const double len = norm(b - a);
        if (target_along_um <= accum + len + 1e-6 || i + 1 == seg_count) {
            const double t = (len > 1e-9) ? std::clamp((target_along_um - accum) / len, 0.0, 1.0) : 0.0;
            return a + (b - a) * t;
        }
        accum += len;
    }
    return gp.pts_um.back();
}

std::string fmt_mm3(double um) {
    double mm = um / 1000.0;
    if (std::abs(mm) < 0.0005) mm = 0.0;
    std::ostringstream o;
    o << std::fixed << std::setprecision(3) << mm;
    return o.str();
}

std::string format_departure_detail(const GuideDepartureEvent& ev) {
    std::ostringstream o;
    o << "Route left corridor by " << fmt_mm3(ev.excess_um) << " mm (deviation "
      << fmt_mm3(ev.max_deviation_um) << " mm > half-width " << fmt_mm3(ev.corridor_half_width_um)
      << " mm) at (" << fmt_mm3(ev.peak_um.x) << ", " << fmt_mm3(ev.peak_um.y) << ") mm on "
      << ev.copper_layer << ": ";
    if (ev.cause == "board_edge") {
        o << "board edge or cutout clearance blocks the guide path.";
    } else if (ev.cause == "keepout") {
        o << "keepout blocks the guide path";
        if (!ev.blockers.empty()) o << " (" << ev.blockers.front() << ")";
        o << ".";
    } else if (ev.cause == "obstacle_clearance") {
        o << "obstacle clearance blocks the guide path";
        if (!ev.blockers.empty()) {
            o << " (";
            const std::size_t show = std::min<std::size_t>(ev.blockers.size(), 3);
            for (std::size_t i = 0; i < show; ++i) {
                if (i > 0) o << ", ";
                o << ev.blockers[i];
            }
            if (ev.blockers.size() > show) o << ", +" << (ev.blockers.size() - show) << " more";
            o << ")";
        }
        o << ".";
    } else if (ev.cause == "via_transition") {
        o << "layer change via required space outside the corridor.";
    } else {
        o << "route exceeded corridor half-width.";
    }
    return o.str();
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
    const auto assignments = checked_pin_assignments(plan);
    if (assignments.empty()) return;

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
    updates.reserve(assignments.size());

    // Atomic preflight: verify every target pad, expected old net, and replacement net.
    for (const auto& fa : assignments) {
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

std::vector<GuideCorridorReport> analyze_guide_corridors(const Board& board, const RouteResult& result,
                                                         const std::vector<GuidePolyline>& guides,
                                                         const GuideCorridorOptions& opt, double edge_clearance_um,
                                                         bool flip_y_to_kicad, double match_tol_um) {
    std::vector<GuideCorridorReport> out;
    const double hw = std::max(0.0, opt.half_width_um);
    const double hard_lim = std::max(hw, opt.hard_limit_um);
    const auto to_out_frame = [flip_y_to_kicad](Vec2 p) -> Vec2 {
        return {p.x, flip_y_to_kicad ? -p.y : p.y};
    };

    for (const auto& gp : guides) {
        if (gp.pts_um.size() < 2) continue;
        const std::vector<int> nets = match_guide_to_board_nets(board, gp, match_tol_um);
        for (int nid : nets) {
            if (nid < 0 || static_cast<std::size_t>(nid) >= result.nets.size() ||
                static_cast<std::size_t>(nid) >= board.nets.size()) {
                continue;
            }
            const Net& bn = board.nets[static_cast<std::size_t>(nid)];
            const NetRoute& nr = result.nets[static_cast<std::size_t>(nid)];
            const double net_w = (bn.width > 0.0) ? bn.width : board.default_width;
            const double net_clr = (bn.clearance > 0.0) ? bn.clearance : board.default_clearance;

            GuideCorridorReport rep;
            rep.net_name = bn.name;
            rep.guide_id = gp.guide_id;
            rep.guide_layer = gp.layer;
            rep.mode = (opt.mode == GuideCorridorMode::Hard) ? "hard" : "soft";
            rep.half_width_um = hw;
            rep.hard_limit_um = hard_lim;

            struct RawSpan {
                int layer_idx = 0;
                Vec2 start_b;
                Vec2 peak_b;
                Vec2 end_b;
                Vec2 guide_near_b;
                double along_lo = 0.0;
                double along_hi = 0.0;
                double max_dev_um = 0.0;
                bool has_via = false;
            };
            const double via_r = std::max(hw, 500.0);
            auto near_own_via = [&](Vec2 pt) {
                for (const auto& v : nr.vias) {
                    if (norm(v.pos - pt) <= via_r) return true;
                }
                return false;
            };
            std::vector<RawSpan> spans;
            double sum_dev = 0.0;

            for (const auto& w : nr.wires) {
                if (w.pts.size() < 2) continue;
                bool active = false;
                RawSpan cur;
                for (std::size_t k = 0; k + 1 < w.pts.size(); ++k) {
                    const Vec2 a = w.pts[k];
                    const Vec2 b = w.pts[k + 1];
                    const double seg_len = norm(b - a);
                    const int steps = std::max(1, static_cast<int>(std::ceil(seg_len / 200.0)));
                    const int s_start = (k == 0) ? 0 : 1;
                    for (int s = s_start; s <= steps; ++s) {
                        const double frac = static_cast<double>(s) / static_cast<double>(steps);
                        const Vec2 pt = (s == steps) ? b : (a + (b - a) * frac);
                        const PolyProjection pr = project_onto_guide(pt, gp);
                        rep.max_deviation_um = std::max(rep.max_deviation_um, pr.dist_um);
                        sum_dev += pr.dist_um;
                        ++rep.wire_samples_checked;
                        if (opt.mode == GuideCorridorMode::Hard && pr.dist_um > hard_lim + 1.0) {
                            rep.within_hard_limit = false;
                        }
                        if (pr.dist_um > hw + 1.0) {
                            if (!active) {
                                active = true;
                                cur = {};
                                cur.layer_idx = w.layer;
                                cur.start_b = pt;
                                cur.peak_b = pt;
                                cur.end_b = pt;
                                cur.guide_near_b = pr.nearest;
                                cur.along_lo = pr.along_um;
                                cur.along_hi = pr.along_um;
                                cur.max_dev_um = pr.dist_um;
                                cur.has_via = near_own_via(pt);
                            } else {
                                cur.end_b = pt;
                                cur.along_lo = std::min(cur.along_lo, pr.along_um);
                                cur.along_hi = std::max(cur.along_hi, pr.along_um);
                                if (!cur.has_via && near_own_via(pt)) cur.has_via = true;
                                if (pr.dist_um > cur.max_dev_um + 1e-6) {
                                    cur.max_dev_um = pr.dist_um;
                                    cur.peak_b = pt;
                                    cur.guide_near_b = pr.nearest;
                                }
                            }
                        } else if (active) {
                            spans.push_back(cur);
                            active = false;
                        }
                    }
                }
                if (active) spans.push_back(cur);
            }

            if (rep.wire_samples_checked > 0) {
                rep.mean_deviation_um = sum_dev / static_cast<double>(rep.wire_samples_checked);
            }

            // Merge adjacent departure spans on the same layer whose endpoints touch.
            std::vector<RawSpan> merged;
            for (const auto& sp : spans) {
                bool attached = false;
                for (auto& prev : merged) {
                    if (prev.layer_idx != sp.layer_idx) continue;
                    if (norm(prev.end_b - sp.start_b) <= 50.0 || norm(prev.start_b - sp.end_b) <= 50.0 ||
                        norm(prev.end_b - sp.end_b) <= 50.0 || norm(prev.start_b - sp.start_b) <= 50.0) {
                        prev.end_b = sp.end_b;
                        prev.along_lo = std::min(prev.along_lo, sp.along_lo);
                        prev.along_hi = std::max(prev.along_hi, sp.along_hi);
                        prev.has_via = prev.has_via || sp.has_via;
                        if (sp.max_dev_um > prev.max_dev_um + 1e-6) {
                            prev.max_dev_um = sp.max_dev_um;
                            prev.peak_b = sp.peak_b;
                            prev.guide_near_b = sp.guide_near_b;
                        }
                        attached = true;
                        break;
                    }
                }
                if (!attached) merged.push_back(sp);
            }

            // Classify each departure span deterministically.
            const double keepout_r = std::max(hw, 0.5 * net_w + net_clr + 100.0);
            const double obs_r = std::max(hw, 0.5 * net_w + net_clr + 150.0);
            const double edge_r = std::max(edge_clearance_um, 0.0) + 0.5 * net_w + 150.0;

            for (const auto& sp : merged) {
                GuideDepartureEvent ev;
                ev.net_name = bn.name;
                ev.guide_id = gp.guide_id;
                ev.guide_layer = gp.layer;
                ev.copper_layer =
                    (sp.layer_idx >= 0 && static_cast<std::size_t>(sp.layer_idx) < board.layers.size())
                        ? board.layers[static_cast<std::size_t>(sp.layer_idx)].name
                        : "F.Cu";
                ev.start_um = to_out_frame(sp.start_b);
                ev.peak_um = to_out_frame(sp.peak_b);
                ev.end_um = to_out_frame(sp.end_b);
                ev.guide_nearest_um = to_out_frame(sp.guide_near_b);
                ev.max_deviation_um = sp.max_dev_um;
                ev.corridor_half_width_um = hw;
                ev.excess_um = std::max(0.0, sp.max_dev_um - hw);

                // Build probe points along the bypassed guide corridor section.
                std::vector<Vec2> probes;
                probes.push_back(sp.guide_near_b);
                const int n_along = 5;
                for (int i = 0; i < n_along; ++i) {
                    const double t = (n_along > 1) ? static_cast<double>(i) / static_cast<double>(n_along - 1) : 0.5;
                    probes.push_back(point_at_guide_along(gp, sp.along_lo + t * (sp.along_hi - sp.along_lo)));
                }

                // 1. Check board edge / cutouts first (cutouts are also stored as all-layer keepouts).
                bool hit_edge = false;
                for (const Vec2& p : probes) {
                    if (!board.boundaries.empty() &&
                        (!board.inside_outline(p) || board.dist_to_outline(p) <= edge_r)) {
                        hit_edge = true;
                        break;
                    }
                    for (const auto& cut : board.cutouts) {
                        if (dist_point_shape(p, cut) <= edge_r) {
                            hit_edge = true;
                            break;
                        }
                    }
                    if (hit_edge) break;
                }

                // 2. Check keepouts / rule areas blocking tracks on this layer.
                std::set<std::string> keepout_hits;
                for (const auto& ko : board.keepouts) {
                    if (ko.layer >= 0 && ko.layer != sp.layer_idx) continue;
                    if (ko.kind == Keepout::Kind::Via || ko.kind == Keepout::Kind::Mask) continue;
                    if (ko.allowed_net == nid) continue;
                    for (const Vec2& p : probes) {
                        if (dist_point_shape(p, ko.shape) <= keepout_r + 1e-3) {
                            keepout_hits.insert(ko.name.empty() ? "keepout" : ("keepout:" + ko.name));
                            break;
                        }
                    }
                }

                // 3. Check other nets' pads, fixed tracks, routed tracks, and vias in the corridor.
                std::set<std::string> obs_hits;
                for (const auto& pad : board.pads) {
                    if (pad.net == nid) continue;
                    bool pad_hit = false;
                    for (const auto& cs : pad.copper) {
                        if (cs.layer >= 0 && cs.layer != sp.layer_idx) continue;
                        for (const Vec2& p : probes) {
                            if (dist_point_shape(p, cs.shape) <= obs_r) {
                                pad_hit = true;
                                break;
                            }
                        }
                        if (pad_hit) break;
                    }
                    if (pad_hit) {
                        std::string label = pad.ref + "-" + pad.pin;
                        if (pad.net >= 0 && static_cast<std::size_t>(pad.net) < board.nets.size() &&
                            !board.nets[static_cast<std::size_t>(pad.net)].name.empty()) {
                            label += " (" + board.nets[static_cast<std::size_t>(pad.net)].name + ")";
                        }
                        obs_hits.insert(std::move(label));
                    }
                }
                for (const auto& fw : board.fixed_wires) {
                    if (fw.net == nid || fw.layer != sp.layer_idx) continue;
                    const double lim = obs_r + 0.5 * fw.width;
                    bool fw_hit = false;
                    for (std::size_t k = 0; k + 1 < fw.pts.size() && !fw_hit; ++k) {
                        for (const Vec2& p : probes) {
                            if (dist_point_segment(p, fw.pts[k], fw.pts[k + 1]) <= lim) {
                                fw_hit = true;
                                break;
                            }
                        }
                    }
                    if (fw_hit) {
                        const std::string nm =
                            (fw.net >= 0 && static_cast<std::size_t>(fw.net) < board.nets.size())
                                ? ("net:" + board.nets[static_cast<std::size_t>(fw.net)].name)
                                : "fixed_track";
                        obs_hits.insert(nm);
                    }
                }
                for (std::size_t oj = 0; oj < result.nets.size() && oj < board.nets.size(); ++oj) {
                    if (static_cast<int>(oj) == nid) continue;
                    bool net_hit = false;
                    for (const auto& ow : result.nets[oj].wires) {
                        if (ow.layer != sp.layer_idx) continue;
                        const double lim = obs_r + 0.5 * ow.width;
                        for (std::size_t k = 0; k + 1 < ow.pts.size() && !net_hit; ++k) {
                            for (const Vec2& p : probes) {
                                if (dist_point_segment(p, ow.pts[k], ow.pts[k + 1]) <= lim) {
                                    net_hit = true;
                                    break;
                                }
                            }
                        }
                        if (net_hit) break;
                    }
                    if (!net_hit) {
                        for (const auto& ov : result.nets[oj].vias) {
                            const double vdia =
                                (ov.padstack >= 0 && static_cast<std::size_t>(ov.padstack) < board.vias.size())
                                    ? board.vias[static_cast<std::size_t>(ov.padstack)].diameter
                                    : 600.0;
                            for (const Vec2& p : probes) {
                                if (norm(p - ov.pos) <= obs_r + 0.5 * vdia) {
                                    net_hit = true;
                                    break;
                                }
                            }
                            if (net_hit) break;
                        }
                    }
                    if (net_hit) obs_hits.insert("net:" + board.nets[oj].name);
                }
                for (const auto& fv : board.fixed_vias) {
                    if (fv.net == nid) continue;
                    const double vdia =
                        (fv.padstack >= 0 && static_cast<std::size_t>(fv.padstack) < board.vias.size())
                            ? board.vias[static_cast<std::size_t>(fv.padstack)].diameter
                            : 600.0;
                    for (const Vec2& p : probes) {
                        if (norm(p - fv.pos) <= obs_r + 0.5 * vdia) {
                            const std::string nm =
                                (fv.net >= 0 && static_cast<std::size_t>(fv.net) < board.nets.size())
                                    ? ("via:" + board.nets[static_cast<std::size_t>(fv.net)].name)
                                    : "fixed_via";
                            obs_hits.insert(nm);
                            break;
                        }
                    }
                }

                // 4. Check this net's own via at the departure span.
                const bool hit_via = sp.has_via;

                if (hit_edge) {
                    ev.cause = "board_edge";
                    ev.blockers.push_back("board_edge");
                } else if (!keepout_hits.empty()) {
                    ev.cause = "keepout";
                    ev.blockers.assign(keepout_hits.begin(), keepout_hits.end());
                } else if (!obs_hits.empty()) {
                    ev.cause = "obstacle_clearance";
                    ev.blockers.assign(obs_hits.begin(), obs_hits.end());
                } else if (hit_via) {
                    ev.cause = "via_transition";
                    ev.blockers.push_back("via");
                } else {
                    ev.cause = "corridor_width_exceeded";
                }
                ev.detail = format_departure_detail(ev);
                rep.departures.push_back(std::move(ev));
            }

            std::sort(rep.departures.begin(), rep.departures.end(),
                      [](const GuideDepartureEvent& a, const GuideDepartureEvent& b) {
                          return std::make_tuple(a.copper_layer, round_nm(a.peak_um.x), round_nm(a.peak_um.y),
                                                 round_nm(a.max_deviation_um), a.cause) <
                                 std::make_tuple(b.copper_layer, round_nm(b.peak_um.x), round_nm(b.peak_um.y),
                                                 round_nm(b.max_deviation_um), b.cause);
                      });
            rep.stayed_in_corridor = rep.departures.empty();
            out.push_back(std::move(rep));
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
