// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// The escape planner (--escape-planner).
// Part of GridRouter: see router_internal.hpp.
#include "router_internal.hpp"

namespace kr::grid_router {

bool GridRouter::escape_clear(const Escape& c) const {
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

void GridRouter::plan_escapes(RouteResult& res) {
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
        Box part_bb;
        for (int pi : pads) {
            mid = mid + b_.pads[pi].pos;
            part_bb.add(b_.pads[pi].pos);
        }
        mid = mid * (1.0 / static_cast<double>(pads.size()));
        // Only plan perimeter escapes on 4-sided hollow packages (e.g. QFPs): BGAs and
        // QFNs with a central thermal pad have interior copper blocking inward fan-out,
        // and 1- or 2-row strips already have open faces without pre-frozen vias.
        const double pw = part_bb.x1 - part_bb.x0, ph = part_bb.y1 - part_bb.y0;
        if (pw <= 1e-6 || ph <= 1e-6) continue;
        const Box core{mid.x - 0.25 * pw, mid.y - 0.25 * ph, mid.x + 0.25 * pw, mid.y + 0.25 * ph};
        bool hollow = true;
        int side_mid[4] = {0, 0, 0, 0};  // +x, -x, +y, -y pads in the middle 70% of each edge
        for (int pi : pads) {
            const Pad& pad = b_.pads[pi];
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
        if (!hollow || side_mid[0] < 3 || side_mid[1] < 3 || side_mid[2] < 3 || side_mid[3] < 3) continue;
        struct Pin { int pi, layer, ux, uy; double key; };
        std::vector<Pin> pins;
        for (int pi : pads) {
            const Pad& pad = b_.pads[pi];
            int layer = -2;  // single-layer (SMD) pads only
            for (const auto& c : pad.copper) layer = (layer == -2 || layer == c.layer) ? c.layer : -3;
            if (layer < 0 || pad.net < 0) continue;
            if (pad_place_[static_cast<std::size_t>(pi)] != PadPlace::OnBoard) continue;  // plan item 36
            const NetPlan& np = plans_[pad.net];
            if (!np.routable || np.fanout || np.via < 0) continue;
            double gap = 1e300;
            for (int qi : pads)
                if (qi != pi)
                    for (const auto& a : pad.copper)
                        for (const auto& c : b_.pads[qi].copper)
                            if (c.layer == -1 || c.layer == a.layer) gap = std::min(gap, dist_shape_shape(a.shape, c.shape));
            // Escape only when a track cannot pass between adjacent pads (gap < pass) and even
            // a bare default track width does not fit in the pad-to-pad gap (gap <= w_def_).
            if (gap >= pass || gap > w_def_ + 1e-6) continue;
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
        // Order along each row so alternating inward/outward stagger stays regular.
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
            // Alternating inward/outward escapes on dense 4-sided hollow QFP sides:
            // odd pins prefer inward (under body), even pins prefer outward, nearest first.
            Pending pend;
            pend.order = pending.size();
            const double clr = detail::net_clearance(b_, net, opt_);
            for (int jog = 0; jog <= kEscapeJog; ++jog)
                for (int side : {odd ? -1 : 1, odd ? 1 : -1}) {
                    const int dx = pin.ux * side, dy = pin.uy * side;
                    const double reach = dx > 0 ? bb.x1 - e.from.x : dx < 0 ? e.from.x - bb.x0 : dy > 0 ? bb.y1 - e.from.y : e.from.y - bb.y0;
                    const int steps0 = detail::ceil_to_cell((reach + vp.diameter / 2 + clr) / g_);
                    for (int extra = 0; extra <= kEscapeTries; ++extra)
                        for (int turn : {1, -1}) {
                            if (jog == 0 && turn == -1) break;
                            const int straight = steps0 + extra - jog;
                            if (straight < 1 || straight + jog >= (dx ? nx_ : ny_)) continue;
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
    // Most constrained pins choose first (deterministic tie-break via stable_sort).
    std::stable_sort(pending.begin(), pending.end(), [](const Pending& a, const Pending& b) {
        return a.options.size() < b.options.size();
    });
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
    // escapes only fence its other pins in.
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

void GridRouter::add_escape_terms(Ctx& cx, Escape& e, NetPlan& p, std::vector<int>& out) {
    const double w = p.neck_pad[static_cast<std::size_t>(e.k)] ? w_def_ : p.w;
    std::vector<int> add;
    const auto [vx, vy] = e.cells.back();
    for (int l = 0; l < nl_; ++l)
        if ((e.dia > 0 || l == e.layer) && exact_ok(cx, e.net, l, e.to, e.to, w))
            add.push_back(static_cast<int>(idx(l, vx, vy)));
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

void GridRouter::collect_used_escapes(RouteResult& res, int* via_escapes_out, int* used_vias_out, int* used_stubs_out,
                                      int* pad_stubs_out, std::vector<uint8_t>* used_flags) const {
    int used_vias = 0, used_stubs = 0, via_escapes = 0, pad_stubs = 0;
    if (used_flags) used_flags->assign(escapes_.size(), 0);
    auto trim_same_layer_stub = [&](const Escape& e, const std::vector<Vec2>& hits) -> std::vector<Vec2> {
        if (e.pts.size() < 2 || hits.empty()) return e.pts;
        std::size_t max_seg = 0;
        double max_t = -1.0;
        Vec2 q_max = e.pts.back();
        for (const Vec2& hp : hits) {
            bool matched = false;
            for (std::size_t s = 0; s + 1 < e.pts.size(); ++s) {
                const Vec2 a = e.pts[s], b = e.pts[s + 1];
                if (dist_point_shape(hp, Shape::capsule(a, b, e.width / 2)) > 1e-6) continue;
                const Vec2 ab = b - a;
                const double len2 = ab.x * ab.x + ab.y * ab.y;
                const double t = len2 > 1e-12 ? std::clamp(((hp.x - a.x) * ab.x + (hp.y - a.y) * ab.y) / len2, 0.0, 1.0) : 1.0;
                if (s > max_seg || (s == max_seg && t > max_t)) {
                    max_seg = s;
                    max_t = t;
                    q_max = {a.x + ab.x * t, a.y + ab.y * t};
                }
                matched = true;
                break;
            }
            if (!matched) return e.pts;
        }
        std::vector<Vec2> trimmed;
        trimmed.reserve(max_seg + 2);
        for (std::size_t s = 0; s <= max_seg; ++s) trimmed.push_back(e.pts[s]);
        if (norm(q_max - trimmed.back()) > 1e-6) trimmed.push_back(q_max);
        if (trimmed.size() < 2) return e.pts;
        for (const Vec2& hp : hits) {
            bool covered = false;
            for (std::size_t s = 0; s + 1 < trimmed.size(); ++s)
                if (dist_point_shape(hp, Shape::capsule(trimmed[s], trimmed[s + 1], e.width / 2)) <= 1e-6) {
                    covered = true;
                    break;
                }
            if (!covered) return e.pts;
        }
        return trimmed;
    };
    for (std::size_t ei = 0; ei < escapes_.size(); ++ei) {
        const auto& e = escapes_[ei];
        if (e.dia > 0) ++via_escapes;
        if (e.nodes.empty() || states_[e.net].routed == 0) continue;
        bool used_same = false, used_other = false;
        std::vector<Vec2> same_hits;
        auto mark_hit = [&](int n) {
            if (node_l(n) != e.layer) {
                used_other = true;
            } else {
                used_same = true;
                same_hits.push_back(center(node_x(n), node_y(n)));
            }
        };
        // Any node of a path, not only its ends: a path between two other pads that runs
        // through the escape's terminals is how the tree reached this pad.
        for (const auto& c : states_[e.net].conns) {
            for (int n : c.nodes)
                if (std::find(e.nodes.begin(), e.nodes.end(), n) != e.nodes.end()) mark_hit(n);
            if (used_other) break;
        }
        // A pad of the net whose terminals overlap the escape (say a bottom-layer pad
        // under its via) was joined to it without a path: the escape is that connection.
        const NetPlan& p = plans_[e.net];
        const auto& terms = p.terms;
        for (std::size_t j = 0; j < terms.size() && !used_other; ++j) {
            if (static_cast<int>(j) == e.k) continue;
            // A pad joined to this one by existing copper needs no escape between them, and a
            // group's first pad holds its mates' terminals, this pad's escape included.
            if (p.group.size() == terms.size() && p.group[j] >= 0 && p.rep[j] == p.rep[static_cast<std::size_t>(e.k)])
                continue;
            for (int n : terms[j])
                if (std::find(e.nodes.begin(), e.nodes.end(), n) != e.nodes.end()) mark_hit(n);
        }
        const bool used = used_same || used_other;
        if (used_flags) (*used_flags)[ei] = used ? 1 : 0;
        if (!used) continue;
        if (e.dia > 0 && used_other) {
            ++used_vias;
            res.nets[e.net].wires.push_back({e.layer, e.width, e.pts});
            res.nets[e.net].vias.push_back({plans_[e.net].via, e.to});
        } else if (e.dia > 0) {
            // Only the pad's own layer touched this escape: emit the (trimmed) copper stub
            // without a dead-end via.
            ++used_stubs;
            res.nets[e.net].wires.push_back({e.layer, e.width, trim_same_layer_stub(e, same_hits)});
        } else {
            ++pad_stubs;
            res.nets[e.net].wires.push_back({e.layer, e.width, e.pts});
        }
    }
    if (via_escapes_out) *via_escapes_out = via_escapes;
    if (used_vias_out) *used_vias_out = used_vias;
    if (used_stubs_out) *used_stubs_out = used_stubs;
    if (pad_stubs_out) *pad_stubs_out = pad_stubs;
}

void GridRouter::finish_escapes(RouteResult& res) {
    int via_escapes = 0, used_vias = 0, used_stubs = 0, pad_stubs = 0;
    std::vector<uint8_t> used_flags;
    collect_used_escapes(res, &via_escapes, &used_vias, &used_stubs, &pad_stubs, &used_flags);
    for (std::size_t i = 0; i < escapes_.size(); ++i) escapes_[i].used = used_flags[i] != 0;
    work_.fixed_wires.resize(base_wires_);
    work_.fixed_vias.resize(base_vias_);
    if (via_escapes) {
        std::string msg = "escape planner: " + std::to_string(used_vias + used_stubs) + " escapes used";
        if (used_stubs > 0)
            msg += " (" + std::to_string(used_vias) + " vias, " + std::to_string(used_stubs) + " same-layer stubs)";
        note(res, msg);
    }
    if (pad_stubs) note(res, "off-grid pad access stubs used: " + std::to_string(pad_stubs));
}

}  // namespace kr::grid_router
