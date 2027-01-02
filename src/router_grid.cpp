// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Grid choice, static stamping, via classes and terminals.
// Part of GridRouter: see router_internal.hpp.
#include "router_internal.hpp"
#include "exact_raster.hpp"
#include "kr/layout_checks.hpp"
#include "kr/router_session_daemon.hpp"

namespace kr::grid_router {

namespace {

bool segment_row_interval(int dy, int sdx, int sdy, int dx0, int dx1, double lim, int32_t& out0, int32_t& out1) {
    auto ok = [&](int dx) {
        return dist_point_segment({static_cast<double>(dx), static_cast<double>(dy)}, {0.0, 0.0},
                                  {static_cast<double>(sdx), static_cast<double>(sdy)}) <= lim;
    };
    const int peak = std::clamp((sdx != 0 && sdy != 0 && dy > 0) ? sdx : 0, dx0, dx1);
    if (!ok(peak)) return false;
    if (ok(dx0)) {
        out0 = dx0;
    } else {
        int lo = dx0, hi = peak;
        while (lo + 1 < hi) {
            const int mid = lo + static_cast<int>((static_cast<int64_t>(hi) - lo) / 2);
            if (ok(mid)) hi = mid;
            else lo = mid;
        }
        out0 = hi;
    }
    if (ok(dx1)) {
        out1 = dx1;
    } else {
        int lo = peak, hi = dx1;
        while (lo + 1 < hi) {
            const int mid = lo + static_cast<int>((static_cast<int64_t>(hi) - lo) / 2);
            if (ok(mid)) lo = mid;
            else hi = mid;
        }
        out1 = lo;
    }
    return true;
}

int disk_row_halfwidth(int dy, int rx, double lim) {
    if (!(len2(0.0, static_cast<double>(dy)) <= lim)) return -1;
    if (len2(static_cast<double>(rx), static_cast<double>(dy)) <= lim) return rx;
    int lo = 0, hi = rx;
    while (lo + 1 < hi) {
        const int mid = lo + (hi - lo) / 2;
        if (len2(static_cast<double>(mid), static_cast<double>(dy)) <= lim) lo = mid;
        else hi = mid;
    }
    return lo;
}

}  // namespace

DiskSpans make_disk_spans(double r, double g, int nx, int ny) {
    DiskSpans out;
    if (!(r > 0.0) || !(g > 0.0) || nx <= 0 || ny <= 0) {
        out.spans.push_back({0, 0, 0});
        out.reach = 0;
        out.single = true;
        return out;
    }
    const int rc = detail::ceil_to_cell(r / g);
    // Two grid cells can differ by at most the axis length minus one.
    const int rx = std::min(rc, nx - 1), ry = std::min(rc, ny - 1);
    const double lim = r + 1e-9;
    std::vector<int32_t> hw;
    hw.reserve(static_cast<std::size_t>(ry) + 1);
    for (int dy = 0; dy <= ry; ++dy) {
        const double yg = static_cast<double>(dy) * g;
        if (!(len2(0.0, yg) <= lim)) break;
        int best = 0;
        if (len2(static_cast<double>(rx) * g, yg) <= lim) {
            best = rx;
        } else {
            int lo = 0, hi = rx;
            while (lo + 1 < hi) {
                const int mid = lo + (hi - lo) / 2;
                if (len2(static_cast<double>(mid) * g, yg) <= lim) lo = mid;
                else hi = mid;
            }
            best = lo;
        }
        hw.push_back(static_cast<int32_t>(best));
    }
    const int ry_eff = static_cast<int>(hw.size()) - 1;
    out.spans.reserve(static_cast<std::size_t>(2 * ry_eff + 1));
    for (int dy = ry_eff; dy >= 1; --dy)
        out.spans.push_back({-dy, -hw[static_cast<std::size_t>(dy)], hw[static_cast<std::size_t>(dy)]});
    out.spans.push_back({0, -hw[0], hw[0]});
    for (int dy = 1; dy <= ry_eff; ++dy)
        out.spans.push_back({dy, -hw[static_cast<std::size_t>(dy)], hw[static_cast<std::size_t>(dy)]});
    out.reach = std::max(ry_eff, static_cast<int>(hw[0]));
    out.single = (ry_eff == 0 && hw[0] == 0);
    return out;
}

DiskSpans make_via_spacing_spans(double spacing, double g, int nx, int ny) {
    DiskSpans out;
    out.single = false;
    if (!(spacing > 1e-9) || !(g > 0.0) || nx <= 0 || ny <= 0) return out;
    const int rc = detail::ceil_to_cell(spacing / g);
    const int rx = std::min(rc, nx - 1), ry = std::min(rc, ny - 1);
    const double strict_lim = spacing - 1e-9;
    const double outer_lim = spacing + 1e-9;
    auto inside = [&](int dx, int dy) {
        return len2(dx, dy) * g < strict_lim &&
               len2(static_cast<double>(dx) * g, static_cast<double>(dy) * g) <= outer_lim;
    };
    std::vector<int32_t> hw;
    hw.reserve(static_cast<std::size_t>(ry) + 1);
    for (int dy = 0; dy <= ry; ++dy) {
        if (!inside(0, dy)) break;
        int best = 0;
        if (inside(rx, dy)) {
            best = rx;
        } else {
            int lo = 0, hi = rx;
            while (lo + 1 < hi) {
                const int mid = lo + (hi - lo) / 2;
                if (inside(mid, dy)) lo = mid;
                else hi = mid;
            }
            best = lo;
        }
        hw.push_back(static_cast<int32_t>(best));
    }
    if (hw.empty()) return out;
    const int ry_eff = static_cast<int>(hw.size()) - 1;
    out.spans.reserve(static_cast<std::size_t>(2 * ry_eff + 1));
    for (int dy = ry_eff; dy >= 1; --dy)
        out.spans.push_back({-dy, -hw[static_cast<std::size_t>(dy)], hw[static_cast<std::size_t>(dy)]});
    out.spans.push_back({0, -hw[0], hw[0]});
    for (int dy = 1; dy <= ry_eff; ++dy)
        out.spans.push_back({dy, -hw[static_cast<std::size_t>(dy)], hw[static_cast<std::size_t>(dy)]});
    out.reach = std::max(ry_eff, static_cast<int>(hw[0]));
    out.single = (ry_eff == 0 && hw[0] == 0);
    return out;
}

TrackStampClass make_track_stamp_class(double rs, double mc, double tx, int nx, int ny) {
    TrackStampClass tc;
    if (nx <= 0 || ny <= 0) return tc;
    const int64_t r64 = std::max<int64_t>(0, detail::ceil_to_cell(std::max(rs, rs + mc + tx)));
    const int64_t max_dx = nx - 1;
    const int64_t max_dy = ny - 1;
    const double lim_m = std::max(rs, rs + mc + tx) + 1e-9;
    const double lim_e = rs + 1e-9;
    static constexpr int kCanonDx[4] = {0, 1, 0, 1};
    static constexpr int kCanonDy[4] = {0, 0, 1, 1};
    for (int c = 0; c < 4; ++c) {
        const int sdx = kCanonDx[c], sdy = kCanonDy[c];
        const int dy0 = static_cast<int>(std::max(-max_dy, -r64));
        const int dy1 = static_cast<int>(std::min(max_dy, static_cast<int64_t>(sdy) + r64));
        const int dx0 = static_cast<int>(std::max(-max_dx, -r64));
        const int dx1 = static_cast<int>(std::min(max_dx, static_cast<int64_t>(sdx) + r64));
        auto& rows = tc.rows[static_cast<std::size_t>(c)];
        rows.reserve(static_cast<std::size_t>(dy1 - dy0 + 1));
        for (int dy = dy0; dy <= dy1; ++dy) {
            int32_t m0 = 0, m1 = -1;
            if (!segment_row_interval(dy, sdx, sdy, dx0, dx1, lim_m, m0, m1)) continue;
            int32_t e0 = 1, e1 = 0;
            if (!segment_row_interval(dy, sdx, sdy, m0, m1, lim_e, e0, e1)) {
                e0 = 1;
                e1 = 0;
            }
            rows.push_back({dy, m0, m1, e0, e1});
            tc.reach = std::max({tc.reach, std::abs(dy), std::abs(m0), std::abs(m1)});
        }
    }
    return tc;
}

ViaStampClass make_via_stamp_class(double vr, double mc, double vx, int nx, int ny) {
    ViaStampClass vc;
    if (nx <= 0 || ny <= 0) return vc;
    const int r = std::max(0, detail::ceil_to_cell(std::max(vr, vr + mc + vx)));
    const int rx = std::min(r, nx - 1);
    const int ry = std::min(r, ny - 1);
    const double lim_m = std::max(vr, vr + mc + vx) + 1e-9;
    const double lim_e = vr + 1e-9;
    std::vector<StampRow> half;
    half.reserve(static_cast<std::size_t>(ry) + 1);
    for (int dy = 0; dy <= ry; ++dy) {
        const int mhw = disk_row_halfwidth(dy, rx, lim_m);
        if (mhw < 0) break;
        const int ehw = disk_row_halfwidth(dy, mhw, lim_e);
        half.push_back({dy, -mhw, mhw, ehw >= 0 ? -ehw : 1, ehw >= 0 ? ehw : 0});
        vc.reach = std::max({vc.reach, dy, mhw});
    }
    if (half.empty()) return vc;
    vc.rows.reserve(half.size() * 2 - 1);
    for (std::size_t i = half.size(); i-- > 1;) {
        StampRow rneg = half[i];
        rneg.dy = -rneg.dy;
        vc.rows.push_back(rneg);
    }
    for (const auto& rpos : half) vc.rows.push_back(rpos);
    return vc;
}

std::vector<Offset> disk_offsets(double r, double g, int nx, int ny) {
    const DiskSpans ds = make_disk_spans(r, g, nx, ny);
    std::vector<Offset> out;
    for (const auto& sp : ds.spans)
        for (int dx = sp.dx0; dx <= sp.dx1; ++dx) out.push_back({dx, sp.dy});
    return out;
}

void GridRouter::apply_power_planes(RouteResult& res) {
    const std::size_t orig_planes = work_.planes.size();
    const std::size_t orig_keepouts = work_.keepouts.size();
    auto rollback_planes = [&]() {
        work_.planes.resize(orig_planes);
        work_.keepouts.resize(orig_keepouts);
        soft_plane_layer_.clear();
        plane_plan_ = {};
        res.power_planes = {};
    };
    planes_requested_ = true;
    preexisting_plane_count_ = work_.planes.size();
    if (deadline_expired()) {
        rollback_planes();
        return;
    }
    plane_plan_ = plan_power_planes(work_, raw_opt_);
    if (deadline_expired()) {
        rollback_planes();
        return;
    }
    for (const auto& msg : plane_plan_.notes) note(res, msg);
    if (plane_plan_.zones.empty()) return;

    const int nl = static_cast<int>(work_.layers.size());
    soft_plane_layer_.assign(static_cast<std::size_t>(std::max(0, nl)), 0);
    double max_via_dia = 600.0;
    for (const auto& v : work_.vias) max_via_dia = std::max(max_via_dia, v.diameter);

    // Check which layers hold foreign single-layer pads exclusively on that layer.
    std::vector<std::set<int>> exclusive_pad_nets(static_cast<std::size_t>(nl));
    for (const Pad& pad : work_.pads) {
        if (pad.net < 0 || pad.copper.empty()) continue;
        int sole_layer = -2;
        for (const auto& cs : pad.copper) {
            if (cs.layer < 0) {
                sole_layer = -1;
                break;
            }
            if (sole_layer == -2) sole_layer = cs.layer;
            else if (sole_layer != cs.layer) {
                sole_layer = -1;
                break;
            }
        }
        if (sole_layer >= 0 && sole_layer < nl) {
            exclusive_pad_nets[static_cast<std::size_t>(sole_layer)].insert(pad.net);
        }
    }

    std::set<int> shared_higher_prio_layers;
    for (const auto& pz : plane_plan_.zones) {
        if (pz.family_id.empty() || pz.priority <= 0) continue;
        if (!pz.layers.empty()) {
            for (int li : pz.layers) shared_higher_prio_layers.insert(li);
        } else {
            shared_higher_prio_layers.insert(pz.layer);
        }
    }

    for (const auto& pz : plane_plan_.zones) {
        if (deadline_expired()) {
            rollback_planes();
            return;
        }
        const std::vector<int> pz_layers =
            pz.layers.empty() ? std::vector<int>{pz.layer} : pz.layers;
        for (int pz_li : pz_layers) {
            if (pz_li < 0 || pz_li >= nl) continue;
            Plane pl;
            pl.net = pz.net;
            pl.layer = pz_li;
            pl.outline = pz.outline_dsn;
            if (!pz.family_id.empty()) {
                for (const auto& hz : plane_plan_.zones) {
                    if (hz.net == pz.net || hz.priority <= pz.priority || hz.outline_dsn.size() < 3) continue;
                    const bool hz_on_li = hz.layers.empty()
                                              ? (hz.layer == pz_li)
                                              : (std::find(hz.layers.begin(), hz.layers.end(), pz_li) != hz.layers.end());
                    if (hz_on_li) pl.windows.push_back(hz.outline_dsn);
                }
            }
            work_.planes.push_back(std::move(pl));

            const bool is_inner = (pz_li > 0 && pz_li < nl - 1);
            const bool is_soft_inner_split =
                is_inner && (pz.topology != PlaneTopology::Whole ||
                             (!pz.family_id.empty() && pz.priority == 0 && shared_higher_prio_layers.count(pz_li) > 0));
            bool has_foreign_sole_pad = false;
            if (is_inner) {
                for (int fnet : exclusive_pad_nets[static_cast<std::size_t>(pz_li)]) {
                    if (fnet != pz.net) {
                        has_foreign_sole_pad = true;
                        break;
                    }
                }
            }
            if (is_soft_inner_split) {
                soft_plane_layer_[static_cast<std::size_t>(pz_li)] = 1;
            } else if (is_inner && !has_foreign_sole_pad && pz.outline_dsn.size() >= 3) {
                Keepout ko;
                ko.kind = Keepout::Kind::Wire;
                ko.layer = pz_li;
                ko.shape = Shape::polygon(pz.outline_dsn);
                ko.name = "power_plane_" + work_.layers[static_cast<std::size_t>(pz_li)].name + "_" + pz.net_name;
                work_.keepouts.push_back(std::move(ko));
            }
        }

        const bool is_inner = (pz.layer > 0 && pz.layer < nl - 1);
        const bool is_soft_inner_split = is_inner && (pz.topology != PlaneTopology::Whole);
        // 3. Thermal-spoke reservation: when using thermal relief (not solid connect), keep at
        //    least two cardinal spoke avenues clear of foreign tracks (outer layers) or foreign
        //    vias (inner layers, only where clear of nearby foreign pads so SMD escapes stay open).
        if (pz.connect_pads_mode != "yes") {
            const Net& bn = work_.nets[static_cast<std::size_t>(pz.net)];
            static constexpr std::array<Vec2, 4> kSpokeDirs = {{{1, 0}, {-1, 0}, {0, 1}, {0, -1}}};
            auto is_th_pad = [](const Pad& p) {
                return !p.copper.empty() && std::any_of(p.copper.begin(), p.copper.end(), [&](const auto& cs) {
                    return cs.layer == -1 || cs.layer != p.copper.front().layer;
                });
            };
            for (int pi : bn.pads) {
                if (deadline_expired()) {
                    rollback_planes();
                    return;
                }
                const Pad& pad = work_.pads[static_cast<std::size_t>(pi)];
                if (pz.connect_pads_mode == "thru_hole_only" && !is_th_pad(pad)) continue;
                if (work_.pad_place(pad) != PadPlace::OnBoard) continue;
                if (!point_in_polygon(pad.pos, pz.outline_dsn)) continue;
                Box pad_bb;
                for (const auto& cs : pad.copper) {
                    if (cs.layer == -1 || cs.layer == pz.layer) pad_bb.add(cs.shape.bbox());
                }
                if (pad_bb.empty()) continue;
                const double hx = 0.5 * (pad_bb.x1 - pad_bb.x0);
                const double hy = 0.5 * (pad_bb.y1 - pad_bb.y0);
                const Vec2 pc{0.5 * (pad_bb.x0 + pad_bb.x1), 0.5 * (pad_bb.y0 + pad_bb.y1)};
                const double spoke_w = std::max(150.0, pz.thermal_bridge_width_um);
                const double spoke_gap = std::max(150.0, pz.thermal_gap_um);
                int reserved = 0;
                for (const Vec2& dir : kSpokeDirs) {
                    if (reserved >= 2) break;
                    const double edge_r = (dir.x != 0.0) ? hx : hy;
                    const Vec2 p0{pc.x + dir.x * (edge_r + 0.5 * spoke_gap),
                                  pc.y + dir.y * (edge_r + 0.5 * spoke_gap)};
                    const Vec2 p1{pc.x + dir.x * (edge_r + spoke_gap + 0.5 * spoke_w),
                                  pc.y + dir.y * (edge_r + spoke_gap + 0.5 * spoke_w)};
                    if (!point_in_polygon(p0, pz.outline_dsn) || !point_in_polygon(p1, pz.outline_dsn)) continue;
                    // Never encroach on any foreign pad's clearance or SMD escape window.
                    const double guard_r = is_inner ? (0.5 * max_via_dia + pz.clearance_um + 150.0)
                                                    : (0.5 * spoke_w + pz.clearance_um + 100.0);
                    const Shape probe = Shape::capsule(p0, p1, 0.5 * spoke_w);
                    bool hits_foreign_pad = false;
                    for (const Pad& op : work_.pads) {
                        if (op.net == pz.net) continue;
                        for (const auto& ocs : op.copper) {
                            if (!is_inner && ocs.layer >= 0 && ocs.layer != pz.layer) continue;
                            if (dist_shape_shape(probe, ocs.shape) < guard_r) {
                                hits_foreign_pad = true;
                                break;
                            }
                        }
                        if (hits_foreign_pad) break;
                    }
                    if (hits_foreign_pad) continue;
                    Keepout sk;
                    sk.kind = is_inner ? Keepout::Kind::Via : Keepout::Kind::Wire;
                    sk.layer = is_inner ? -1 : pz.layer;
                    sk.shape = is_inner ? Shape::circle(p0, 0.35 * spoke_w) : probe;
                    sk.name = "thermal_spoke_" + pz.net_name;
                    work_.keepouts.push_back(std::move(sk));
                    if (is_soft_inner_split) {
                        Keepout skw;
                        skw.kind = Keepout::Kind::Wire;
                        skw.layer = pz.layer;
                        skw.shape = probe;
                        skw.name = "thermal_spoke_wire_" + pz.net_name;
                        work_.keepouts.push_back(std::move(skw));
                    }
                    ++reserved;
                }
            }
        }
    }
    res.power_planes = plane_plan_;
}

void GridRouter::apply_obstacle_zones() {
    obstacle_zone_notes_.clear();
    if (!opt_.obstacle_zones || preexisting_plane_count_ == 0) return;
    detail::build_obstacle_zone_keepouts(work_, preexisting_plane_count_, work_.keepouts, &obstacle_zone_notes_);
}

void GridRouter::apply_current_sizing() {
    current_sizing_plan_.clear();
    current_sizing_notes_.clear();
    const KiCadStackup stackup = build_effective_stackup(work_, raw_opt_);

    // Inner layers wholly reserved by planned power-plane WireKeepout are not used for signal tracks.
    std::vector<uint8_t> plane_wire_barred(static_cast<std::size_t>(nl_), 0);
    for (const auto& pz : plane_plan_.zones) {
        if (pz.layer > 0 && pz.layer < nl_ - 1 && pz.topology == PlaneTopology::Whole) {
            plane_wire_barred[static_cast<std::size_t>(pz.layer)] = 1;
        }
    }

    auto size_demand = [&](int ni, const EffectiveThermalDemand& dem) {
        NetPlan& p = plans_[static_cast<std::size_t>(ni)];
        Net& wn = work_.nets[static_cast<std::size_t>(ni)];
        NetCurrentSizingEntry entry;
        entry.net = wn.name;
        entry.from_pin = dem.from_pin;
        entry.to_pin = dem.to_pin;
        entry.has_declared_current = true;
        entry.declared_current_a = dem.current_a;
        entry.temp_rise_c = dem.temp_rise_c;
        entry.ambient_temp_c = dem.ambient_temp_c;
        entry.routing_choice = p.planned_plane ? "plane" : "trace";

        // Candidate layers that may carry this net's copper.
        std::vector<int> cand_layers;
        if (p.planned_plane) {
            for (const auto& pz : plane_plan_.zones) {
                if (pz.net == ni && pz.layer >= 0 && pz.layer < nl_) cand_layers.push_back(pz.layer);
            }
        }
        if (cand_layers.empty()) {
            for (int l = 0; l < nl_; ++l) {
                if (!plane_wire_barred[static_cast<std::size_t>(l)]) cand_layers.push_back(l);
            }
        }
        if (cand_layers.empty()) {
            for (int l = 0; l < nl_; ++l) cand_layers.push_back(l);
        }

        CurrentSizingConfig cfg;
        cfg.use_current_planes(raw_opt_.current_planes);
        cfg.delta_t_c = entry.temp_rise_c;
        cfg.ambient_temp_c = entry.ambient_temp_c;

        bool all_resolved = !cand_layers.empty();
        bool any_resolved = false;
        double worst_elec_w = 0.0;
        std::string fail_reason;
        int gov_layer = cand_layers.empty() ? 0 : cand_layers.front();
        double gov_thick_um = 0.0;
        std::string gov_src = "default";

        for (int l : cand_layers) {
            const bool is_outer = (l == 0 || l == nl_ - 1);
            const std::string& lname = work_.layers[static_cast<std::size_t>(l)].name;
            const LayerCopperThickness lt = resolve_layer_copper_thickness_um(stackup, lname, is_outer);
            const TraceSizingResult tsr = required_width_for_layer_um(dem.current_a, stackup, lname, is_outer, cfg);
            if (!tsr.assumptions.plane_coupling_note.empty())
                current_sizing_notes_.push_back(wn.name + " (" + lname + "): " + tsr.assumptions.plane_coupling_note);
            if (!tsr.resolved) {
                all_resolved = false;
                if (fail_reason.empty()) fail_reason = "layer '" + lname + "': " + tsr.unresolved_reason;
                break;
            }
            if (!any_resolved || tsr.width_um > worst_elec_w) {
                any_resolved = true;
                worst_elec_w = tsr.width_um;
                gov_layer = l;
                gov_thick_um = lt.finished_thickness_um;
                gov_src = (lt.source == ThicknessSource::Stackup) ? "stackup" : "default";
            }
        }

        if (!all_resolved || !any_resolved) {
            entry.status = "unresolved";
            entry.unresolved_reason = fail_reason.empty() ? "unable to resolve IPC-2152 trace width" : fail_reason;
            current_sizing_notes_.push_back("current sizing (" + wn.name + "): " + entry.unresolved_reason);
            current_sizing_plan_.push_back(std::move(entry));
            return;
        }

        entry.governing_layer = work_.layers[static_cast<std::size_t>(gov_layer)].name;
        entry.copper_thickness_um = gov_thick_um;
        entry.thickness_source = gov_src;

        const double nominal_w = wn.width > 0.0 ? wn.width : work_.default_width;
        const double hard_floor_w = wn.min_width;
        const WidthFloorResult wf =
            apply_width_floors_and_ses_ceil(nominal_w, hard_floor_w, worst_elec_w, work_.units_per_um());
        if (!wf.resolved) {
            entry.status = "unresolved";
            entry.unresolved_reason = wf.unresolved_reason;
            current_sizing_plan_.push_back(std::move(entry));
            return;
        }
        entry.required_width_um = wf.encoded_um;

        if (!p.planned_plane) {
            if (wf.encoded_um > p.w) p.w = wf.encoded_um;
            wn.width = std::max(wn.width, wf.encoded_um);
            wn.min_width = std::max(wn.min_width, wf.encoded_um);
        }

        if (p.via >= 0 && static_cast<std::size_t>(p.via) < work_.vias.size()) {
            const ViaPadstack& vps = work_.vias[static_cast<std::size_t>(p.via)];
            const double drill = vps.drill > 0.0 ? vps.drill : std::max(150.0, vps.diameter * 0.5);
            const std::string& from_l = work_.layers.front().name;
            const std::string& to_l = (entry.governing_layer != from_l) ? entry.governing_layer : work_.layers.back().name;
            const ViaBarrelSpec vspec = make_via_barrel_spec(stackup, from_l, to_l, drill, kDefaultViaPlatingUm);
            const ViaCountResult vcr = required_via_count(dem.current_a, vspec, cfg, 0.85);
            if (vcr.resolved) entry.required_vias = vcr.required_vias;
        }

        if (p.on_board >= 2) {
            PlanePreferenceInput ppi;
            ppi.max_branch_current_a = dem.current_a;
            ppi.required_trace_width_um = wf.encoded_um;
            ppi.pad_count = p.on_board;
            ppi.board_default_width_um = work_.default_width > 0.0 ? work_.default_width : 250.0;
            const PlanePreferenceResult ppr = should_prefer_plane(ppi);
            if (ppr.resolved) {
                entry.prefer_plane = ppr.prefer_plane;
                entry.plane_recommendation = ppr.reason;
            }
        }

        // Leave pending until finalize_power_plane_report() verifies actual post-route copper and vias.
        entry.status = "pending";
        current_sizing_plan_.push_back(std::move(entry));
    };

    std::set<int> declared_nets;
    std::set<int> processed_nets;
    for (const NetCurrentSpec& spec : raw_opt_.net_currents) {
        const int ni = work_.net_index(spec.net);
        if (ni < 0) {
            NetCurrentSizingEntry entry;
            entry.net = spec.net;
            entry.from_pin = spec.from_pin;
            entry.to_pin = spec.to_pin;
            entry.has_declared_current = true;
            entry.declared_current_a = spec.current_a;
            entry.temp_rise_c = (spec.temp_rise_c > 0.0) ? spec.temp_rise_c : raw_opt_.temp_rise_c;
            entry.ambient_temp_c = spec.ambient_temp_c;
            entry.status = "unresolved";
            entry.unresolved_reason = "net '" + spec.net + "' not found on board";
            current_sizing_notes_.push_back("current sizing: " + entry.unresolved_reason);
            current_sizing_plan_.push_back(std::move(entry));
            continue;
        }
        declared_nets.insert(ni);
        if (!processed_nets.insert(ni).second) continue;

        const NetPlan& p = plans_[static_cast<std::size_t>(ni)];
        const ReconciledNetDemands rd = reconcile_net_current_demands(work_, ni, raw_opt_);

        // Emit explicit unresolved entries for any invalid/unmatched connection endpoints on this net.
        for (const NetCurrentSpec& ns : raw_opt_.net_currents) {
            if (ns.net != work_.nets[static_cast<std::size_t>(ni)].name) continue;
            const bool has_from = !ns.from_pin.empty();
            const bool has_to = !ns.to_pin.empty();
            if (!has_from && !has_to) continue;
            std::string bad_reason;
            if (!has_from || !has_to) {
                bad_reason = "connection demand is missing an endpoint (from_pin/to_pin)";
            } else {
                const int fpi = match_pad_on_net(work_, ni, ns.from_pin);
                const int tpi = match_pad_on_net(work_, ni, ns.to_pin);
                if (fpi < 0) bad_reason = "connection endpoint '" + ns.from_pin + "' not found on net '" + ns.net + "'";
                else if (tpi < 0) bad_reason = "connection endpoint '" + ns.to_pin + "' not found on net '" + ns.net + "'";
                else if (fpi == tpi) bad_reason = "connection endpoints refer to the same pad on net '" + ns.net + "'";
            }
            if (!bad_reason.empty()) {
                NetCurrentSizingEntry entry;
                entry.net = ns.net;
                entry.from_pin = ns.from_pin;
                entry.to_pin = ns.to_pin;
                entry.has_declared_current = true;
                entry.declared_current_a = ns.current_a;
                entry.temp_rise_c = (ns.temp_rise_c > 0.0) ? ns.temp_rise_c : raw_opt_.temp_rise_c;
                entry.ambient_temp_c = ns.ambient_temp_c;
                entry.routing_choice = p.planned_plane ? "plane" : "trace";
                entry.status = "unresolved";
                entry.unresolved_reason = bad_reason;
                current_sizing_notes_.push_back("current sizing (" + ns.net + "): " + bad_reason);
                current_sizing_plan_.push_back(std::move(entry));
            }
        }

        if (rd.has_disjoint_multi_conn) {
            const std::string reason =
                "multiple connection demands on net '" + work_.nets[static_cast<std::size_t>(ni)].name +
                "' lack a shared terminal or concurrency model; declare net-level aggregate current";
            current_sizing_notes_.push_back("current sizing: " + reason);
            for (const auto& dem : rd.demands) {
                if (dem.is_aggregate) continue;
                NetCurrentSizingEntry entry;
                entry.net = work_.nets[static_cast<std::size_t>(ni)].name;
                entry.from_pin = dem.from_pin;
                entry.to_pin = dem.to_pin;
                entry.has_declared_current = true;
                entry.declared_current_a = dem.current_a;
                entry.temp_rise_c = dem.temp_rise_c;
                entry.ambient_temp_c = dem.ambient_temp_c;
                entry.routing_choice = p.planned_plane ? "plane" : "trace";
                entry.status = "unresolved";
                entry.unresolved_reason = reason;
                current_sizing_plan_.push_back(std::move(entry));
            }
            continue;
        }

        for (const auto& dem : rd.demands) {
            size_demand(ni, dem);
        }
    }

    // Record unresolved entries for planned plane nets without a declared current.
    std::set<int> added_unres;
    for (const auto& pz : plane_plan_.zones) {
        if (pz.net < 0 || declared_nets.count(pz.net) || added_unres.count(pz.net)) continue;
        added_unres.insert(pz.net);
        NetCurrentSizingEntry entry;
        entry.net = pz.net_name;
        entry.status = "unresolved";
        entry.has_declared_current = false;
        entry.temp_rise_c = raw_opt_.temp_rise_c;
        entry.governing_layer = pz.layer_name;
        entry.copper_thickness_um = pz.copper_thickness_um;
        entry.thickness_source = pz.copper_thickness_source;
        entry.routing_choice = "plane";
        entry.prefer_plane = true;
        entry.unresolved_reason = "no declared current supplied";
        current_sizing_plan_.push_back(std::move(entry));
    }
}

void GridRouter::finalize_power_plane_report(RouteResult& res) {
    const KiCadStackup stackup = build_effective_stackup(work_, raw_opt_);
    PowerPlanePlanReport out = plane_plan_;
    out.enabled = planes_requested_;

    // Exact static + routed clearance verifier helper for adding parallel power vias,
    // plane stitching vias, and signal return vias without introducing any DRC violation.
    std::unique_ptr<detail::StaticChecker> statics;
    auto ensure_statics = [&]() -> const detail::StaticChecker& {
        if (!statics) statics = std::make_unique<detail::StaticChecker>(work_, opt_);
        return *statics;
    };

    auto via_pos_legal = [&](int net, int via_ps, Vec2 pos) -> bool {
        if (via_ps < 0 || static_cast<std::size_t>(via_ps) >= work_.vias.size()) return false;
        const ViaPadstack& ps = work_.vias[static_cast<std::size_t>(via_ps)];
        const double vr = 0.5 * ps.diameter;
        const double dr = ps.drill;
        const Shape vshape = Shape::circle(pos, vr);

        // 1. Static clearance (full margin via opt_ on work_).
        if (!ensure_statics().clear(net, -1, true, vshape, dr)) return false;

        // 2. Never drill a stitching/parallel via into any pad copper (even same-net SMD pad).
        for (const Pad& pad : work_.pads) {
            for (const auto& cs : pad.copper) {
                if (dist_shape_shape(vshape, cs.shape) <= 1.0) return false;
            }
        }

        // 3. Routed copper clearance against ALL nets in res.nets.
        const double ca = detail::net_clearance(work_, net, opt_);
        for (std::size_t oi = 0; oi < res.nets.size() && oi < work_.nets.size(); ++oi) {
            const NetRoute& onr = res.nets[oi];
            const bool same = (static_cast<int>(oi) == net);
            const double co = detail::net_clearance(work_, static_cast<int>(oi), opt_);
            const double need_cu = std::max(ca, co) + 1.0;

            for (const RoutedVia& ov : onr.vias) {
                const bool known = ov.padstack >= 0 && static_cast<std::size_t>(ov.padstack) < work_.vias.size();
                const double ov_r = known ? 0.5 * work_.vias[static_cast<std::size_t>(ov.padstack)].diameter : 0.0;
                const double ov_dr = known ? work_.vias[static_cast<std::size_t>(ov.padstack)].drill : 0.0;
                const double center_d = norm(pos - ov.pos);
                if (dr > 0.0 && ov_dr > 0.0 &&
                    center_d < 0.5 * (dr + ov_dr) + via_hole_gap(same, pos, ov.pos, vr, ov_r) + 1.0) return false;
                if (same) {
                    if (center_d < vr + ov_r + 1.0) return false;
                } else {
                    if (center_d < vr + ov_r + need_cu) return false;
                    if (dr > 0.0 && center_d - ov_r < 0.5 * dr + opt_.hole_clearance_um + 1.0) return false;
                    if (ov_dr > 0.0 && center_d - vr < 0.5 * ov_dr + opt_.hole_clearance_um + 1.0) return false;
                }
            }
            if (same) continue;
            for (const RoutedWire& ow : onr.wires) {
                for (std::size_t k = 0; k + 1 < ow.pts.size(); ++k) {
                    const Shape seg = Shape::capsule(ow.pts[k], ow.pts[k + 1], 0.5 * ow.width);
                    if (dist_shape_shape(vshape, seg) < need_cu) return false;
                    if (dr > 0.0 && dist_point_shape(pos, seg) < 0.5 * dr + opt_.hole_clearance_um + 1.0) return false;
                }
            }
        }
        return true;
    };

    auto stub_legal = [&](int net, int layer, Vec2 a, Vec2 b, double width) -> bool {
        if (layer < 0 || layer >= nl_) return false;
        const Shape seg = Shape::capsule(a, b, 0.5 * width);
        if (!ensure_statics().clear(net, layer, false, seg, 0.0)) return false;
        const double ca = detail::net_clearance(work_, net, opt_);
        for (std::size_t oi = 0; oi < res.nets.size() && oi < work_.nets.size(); ++oi) {
            if (static_cast<int>(oi) == net) continue;
            const NetRoute& onr = res.nets[oi];
            const double co = detail::net_clearance(work_, static_cast<int>(oi), opt_);
            const double need_cu = std::max(ca, co) + 1.0;
            for (const RoutedWire& ow : onr.wires) {
                if (ow.layer != layer) continue;
                for (std::size_t k = 0; k + 1 < ow.pts.size(); ++k) {
                    const Shape oseg = Shape::capsule(ow.pts[k], ow.pts[k + 1], 0.5 * ow.width);
                    if (dist_shape_shape(seg, oseg) < need_cu) return false;
                }
            }
            for (const RoutedVia& ov : onr.vias) {
                const bool known = ov.padstack >= 0 && static_cast<std::size_t>(ov.padstack) < work_.vias.size();
                const double ov_r = known ? 0.5 * work_.vias[static_cast<std::size_t>(ov.padstack)].diameter : 0.0;
                const double ov_dr = known ? work_.vias[static_cast<std::size_t>(ov.padstack)].drill : 0.0;
                if (dist_shape_shape(seg, Shape::circle(ov.pos, ov_r)) < need_cu) return false;
                if (ov_dr > 0.0 && dist_point_shape(ov.pos, seg) < 0.5 * ov_dr + opt_.hole_clearance_um + 1.0) return false;
            }
        }
        return true;
    };

    auto inside_inset_poly = [](Vec2 pt, const std::vector<Vec2>& poly, double inset) -> bool {
        if (poly.size() < 3 || !point_in_polygon(pt, poly)) return false;
        return dist_point_polyline_closed(pt, poly) >= inset;
    };

    // Helper: collect all surviving copper wires of net `ni` (routed + non-removed fixed + kept parts).
    auto collect_surviving_wires = [&](int ni) -> std::vector<RoutedWire> {
        std::vector<RoutedWire> wires;
        if (ni < 0 || static_cast<std::size_t>(ni) >= res.nets.size()) return wires;
        const NetRoute& nr = res.nets[static_cast<std::size_t>(ni)];
        wires.insert(wires.end(), nr.wires.begin(), nr.wires.end());
        for (std::size_t fi = 0; fi < work_.fixed_wires.size(); ++fi) {
            const FixedWire& fw = work_.fixed_wires[fi];
            if (fw.net != ni) continue;
            if (fi < res.fixed_wire_removed.size() && res.fixed_wire_removed[fi]) continue;
            wires.push_back({fw.layer, fw.width, fw.pts});
        }
        for (const auto& [fi, kw] : res.fixed_wire_kept_parts) {
            (void)fi;
            if (kw.net == ni) wires.push_back({kw.layer, kw.width, kw.pts});
        }
        return wires;
    };

    // Helper: collect surviving vias of net `ni` up to `routed_via_limit` (excluding stitching/return vias).
    auto collect_surviving_vias = [&](int ni, std::size_t routed_via_limit) -> std::vector<RoutedVia> {
        std::vector<RoutedVia> vias;
        if (ni < 0 || static_cast<std::size_t>(ni) >= res.nets.size()) return vias;
        const NetRoute& nr = res.nets[static_cast<std::size_t>(ni)];
        const std::size_t lim = std::min(routed_via_limit, nr.vias.size());
        for (std::size_t vi = 0; vi < lim; ++vi) vias.push_back(nr.vias[vi]);
        for (std::size_t fi = 0; fi < work_.fixed_vias.size(); ++fi) {
            const FixedVia& fv = work_.fixed_vias[fi];
            if (fv.net != ni) continue;
            if (fi < res.fixed_via_removed.size() && res.fixed_via_removed[fi]) continue;
            vias.push_back({fv.padstack, fv.pos});
        }
        return vias;
    };

    // Helper: group vias into electrically connected parallel groups using actual same-layer copper
    // (wires + pads). If `non_plane_only` is true, groups plane-tap vias connected on any non-plane
    // layer; otherwise groups trace vias sharing the exact same connected copper island on >= 2 layers.
    auto group_parallel_vias = [&](int ni, const std::vector<RoutedWire>& wires,
                                   const std::vector<RoutedVia>& vias,
                                   const std::set<int>& plane_layers,
                                   bool non_plane_only,
                                   std::vector<std::vector<std::size_t>>& out_groups,
                                   std::vector<std::vector<int>>& out_via_layers) {
        out_groups.clear();
        out_via_layers.assign(vias.size(), {});
        if (vias.empty()) return;

        // Per-layer connected component IDs for vias that touch copper on that layer.
        std::vector<std::vector<int>> via_comp(vias.size(), std::vector<int>(static_cast<std::size_t>(nl_), -1));

        for (int l = 0; l < nl_; ++l) {
            if (non_plane_only && plane_layers.count(l)) continue;
            struct CopperObj {
                Shape shape;
                int via_idx = -1;  // >= 0 for via shapes, -1 for wire/pad copper
            };
            std::vector<CopperObj> objs;
            const Net& bn = work_.nets[static_cast<std::size_t>(ni)];
            for (int pi : bn.pads) {
                const Pad& pad = work_.pads[static_cast<std::size_t>(pi)];
                for (const auto& cs : pad.copper) {
                    if (cs.layer == -1 || cs.layer == l) objs.push_back({cs.shape, -1});
                }
            }
            for (const RoutedWire& w : wires) {
                if (w.layer != l) continue;
                for (std::size_t k = 0; k + 1 < w.pts.size(); ++k) {
                    objs.push_back({Shape::capsule(w.pts[k], w.pts[k + 1], 0.5 * std::max(w.width, 1.0)), -1});
                }
            }
            const std::size_t non_via_count = objs.size();
            for (std::size_t vi = 0; vi < vias.size(); ++vi) {
                const RoutedVia& rv = vias[vi];
                if (rv.padstack < 0 || static_cast<std::size_t>(rv.padstack) >= work_.vias.size()) continue;
                const ViaPadstack& vps = work_.vias[static_cast<std::size_t>(rv.padstack)];
                if (!via_touches_layer(work_, vps, l)) continue;
                objs.push_back({Shape::circle(rv.pos, 0.5 * std::max(vps.diameter, 1.0)), static_cast<int>(vi)});
            }
            if (objs.empty() || non_via_count == 0) continue;

            std::vector<int> parent(objs.size());
            std::iota(parent.begin(), parent.end(), 0);
            auto uf_find = [&](int x) {
                while (parent[static_cast<std::size_t>(x)] != x) {
                    parent[static_cast<std::size_t>(x)] = parent[static_cast<std::size_t>(parent[static_cast<std::size_t>(x)])];
                    x = parent[static_cast<std::size_t>(x)];
                }
                return x;
            };
            auto uf_union = [&](int a, int b) {
                a = uf_find(a);
                b = uf_find(b);
                if (a != b) parent[static_cast<std::size_t>(b)] = a;
            };
            std::vector<Box> bbs(objs.size());
            for (std::size_t i = 0; i < objs.size(); ++i) bbs[i] = objs[i].shape.bbox();
            for (std::size_t i = 0; i < objs.size(); ++i) {
                for (std::size_t j = i + 1; j < objs.size(); ++j) {
                    if (bbs[i].x1 + 2.0 < bbs[j].x0 || bbs[j].x1 + 2.0 < bbs[i].x0 ||
                        bbs[i].y1 + 2.0 < bbs[j].y0 || bbs[j].y1 + 2.0 < bbs[i].y0) {
                        continue;
                    }
                    if (dist_shape_shape(objs[i].shape, objs[j].shape) <= 2.0) {
                        uf_union(static_cast<int>(i), static_cast<int>(j));
                    }
                }
            }
            // Mark which components contain non-via copper (a wire or pad) on layer l.
            std::set<int> copper_roots;
            for (std::size_t i = 0; i < non_via_count; ++i) copper_roots.insert(uf_find(static_cast<int>(i)));
            for (std::size_t i = non_via_count; i < objs.size(); ++i) {
                const int r = uf_find(static_cast<int>(i));
                if (copper_roots.count(r)) {
                    const std::size_t vi = static_cast<std::size_t>(objs[i].via_idx);
                    via_comp[vi][static_cast<std::size_t>(l)] = r;
                    out_via_layers[vi].push_back(l);
                }
            }
        }

        if (non_plane_only) {
            // Plane tap vias: unite any two vias that share a non-plane copper component.
            std::vector<int> vp(vias.size());
            std::iota(vp.begin(), vp.end(), 0);
            auto vfind = [&](int x) {
                while (vp[static_cast<std::size_t>(x)] != x) {
                    vp[static_cast<std::size_t>(x)] = vp[static_cast<std::size_t>(vp[static_cast<std::size_t>(x)])];
                    x = vp[static_cast<std::size_t>(x)];
                }
                return x;
            };
            for (int l = 0; l < nl_; ++l) {
                if (plane_layers.count(l)) continue;
                std::map<int, int> first_by_comp;
                for (std::size_t vi = 0; vi < vias.size(); ++vi) {
                    const int c = via_comp[vi][static_cast<std::size_t>(l)];
                    if (c < 0) continue;
                    auto it = first_by_comp.find(c);
                    if (it == first_by_comp.end()) {
                        first_by_comp[c] = static_cast<int>(vi);
                    } else {
                        const int ra = vfind(it->second);
                        const int rb = vfind(static_cast<int>(vi));
                        if (ra != rb) vp[static_cast<std::size_t>(rb)] = ra;
                    }
                }
            }
            std::map<int, std::vector<std::size_t>> by_root;
            for (std::size_t vi = 0; vi < vias.size(); ++vi) by_root[vfind(static_cast<int>(vi))].push_back(vi);
            for (auto& [r, grp] : by_root) {
                (void)r;
                out_groups.push_back(std::move(grp));
            }
        } else {
            // Trace vias: two vias are in parallel iff they touch >= 2 layers with copper and
            // share the exact same (layer, component) signature across all touched layers.
            std::map<std::vector<std::pair<int, int>>, std::vector<std::size_t>> by_sig;
            for (std::size_t vi = 0; vi < vias.size(); ++vi) {
                std::vector<std::pair<int, int>> sig;
                for (int l = 0; l < nl_; ++l) {
                    if (via_comp[vi][static_cast<std::size_t>(l)] >= 0) {
                        sig.emplace_back(l, via_comp[vi][static_cast<std::size_t>(l)]);
                    }
                }
                if (sig.size() >= 2) {
                    by_sig[sig].push_back(vi);
                } else {
                    out_groups.push_back({vi});
                }
            }
            for (auto& [sig, grp] : by_sig) {
                (void)sig;
                out_groups.push_back(std::move(grp));
            }
        }
    };

    // 1. Current-aware parallel power vias on planned plane zones needing > 1 via.
    int total_vias_added = 0;
    std::map<int, int> parallel_added_by_net;
    for (auto& pz : out.zones) {
        if (pz.net < 0 || static_cast<std::size_t>(pz.net) >= res.nets.size()) continue;
        if (pz.required_vias <= 1) continue;
        const NetPlan& p = plans_[static_cast<std::size_t>(pz.net)];
        if (p.via < 0 || static_cast<std::size_t>(p.via) >= work_.vias.size()) continue;
        NetRoute& nr = res.nets[static_cast<std::size_t>(pz.net)];
        if (nr.vias.empty()) continue;

        const ViaPadstack& ps = work_.vias[static_cast<std::size_t>(p.via)];
        const double vr = 0.5 * ps.diameter;
        const double dr = ps.drill;
        const double min_pitch = std::max(ps.diameter + 50.0, dr > 0.0 ? dr + opt_.hole_to_hole_um + 50.0 : ps.diameter + 50.0);
        const double zone_inset = vr + pz.clearance_um + opt_.clearance_margin_um + 10.0;
        const int target_per_tap = std::min(pz.required_vias, 8);

        // Identify electrically connected tap groups on non-plane layers BEFORE placing parallel vias
        // so two independent pads within 3 mm are never merged into one tap count (Thread #8).
        std::set<int> net_plane_layers;
        for (const auto& oz : out.zones) {
            if (oz.net == pz.net) net_plane_layers.insert(oz.layer);
        }
        const std::vector<RoutedWire> init_wires = collect_surviving_wires(pz.net);
        const std::vector<RoutedVia> base_vias = nr.vias;
        std::vector<std::vector<std::size_t>> tap_groups;
        std::vector<std::vector<int>> tap_via_layers;
        group_parallel_vias(pz.net, init_wires, base_vias, net_plane_layers, /*non_plane_only=*/true,
                            tap_groups, tap_via_layers);

        for (const auto& grp : tap_groups) {
            // Collect base vias in this electrically connected tap group that lie inside this zone.
            std::vector<std::size_t> in_zone;
            for (std::size_t vi : grp) {
                if (point_in_polygon(base_vias[vi].pos, pz.outline_dsn)) in_zone.push_back(vi);
            }
            if (in_zone.empty()) continue;
            int local_count = static_cast<int>(in_zone.size());
            if (local_count >= target_per_tap) continue;

            const std::size_t anchor_vi = in_zone.front();
            const RoutedVia& tv = base_vias[anchor_vi];
            int stub_layer = 0;
            if (!tap_via_layers[anchor_vi].empty()) {
                stub_layer = tap_via_layers[anchor_vi].front();
            } else {
                for (const RoutedWire& w : nr.wires) {
                    if (net_plane_layers.count(w.layer)) continue;
                    for (const Vec2& pt : w.pts) {
                        if (norm(pt - tv.pos) <= vr + 10.0) {
                            stub_layer = w.layer;
                            break;
                        }
                    }
                }
            }
            const double stub_w = std::max(p.w, std::min(ps.diameter * 0.75, 400.0));
            const int max_ring = 3;
            std::vector<std::pair<double, Vec2>> cands;
            for (int ry = -max_ring; ry <= max_ring; ++ry) {
                for (int rx = -max_ring; rx <= max_ring; ++rx) {
                    if (rx == 0 && ry == 0) continue;
                    const Vec2 cand{tv.pos.x + rx * min_pitch, tv.pos.y + ry * min_pitch};
                    const double d = norm(cand - tv.pos);
                    if (d > 2600.0) continue;
                    cands.push_back({d, cand});
                }
            }
            std::sort(cands.begin(), cands.end(), [](const auto& a, const auto& b) {
                const long long da = std::llround(a.first * 1e3), db = std::llround(b.first * 1e3);
                if (da != db) return da < db;
                if (std::llround(a.second.y * 1e3) != std::llround(b.second.y * 1e3)) return a.second.y < b.second.y;
                return a.second.x < b.second.x;
            });

            for (const auto& [dist, cand] : cands) {
                (void)dist;
                if (local_count >= target_per_tap) break;
                if (!inside_inset_poly(cand, pz.outline_dsn, zone_inset)) continue;
                if (!via_pos_legal(pz.net, p.via, cand)) continue;
                if (!stub_legal(pz.net, stub_layer, tv.pos, cand, stub_w)) continue;
                nr.vias.push_back({p.via, cand});
                nr.wires.push_back({stub_layer, stub_w, {tv.pos, cand}});
                ++local_count;
                ++pz.parallel_vias_added;
                ++parallel_added_by_net[pz.net];
                ++total_vias_added;
            }
        }
    }

    // Snapshot per-net tap via counts BEFORE step 2 appends stitching & ground return vias (Thread #14).
    std::vector<std::size_t> tap_via_limit(res.nets.size(), 0);
    for (std::size_t ni = 0; ni < res.nets.size(); ++ni) {
        tap_via_limit[ni] = res.nets[ni].vias.size();
    }

    // 2. Deterministic plane stitching vias (and ground return vias beside signal vias) when --stitch-spacing-mm > 0.
    int stitching_placed = 0;
    int return_placed = 0;
    const bool stitch_enabled =
        (raw_opt_.stitch_spacing_mm > 0.0 && std::isfinite(raw_opt_.stitch_spacing_mm)) ||
        raw_opt_.auto_stitch_pitch;
    if (stitch_enabled) {
        double eff_stitch_mm = raw_opt_.stitch_spacing_mm;
        if (!(eff_stitch_mm > 0.0) || !std::isfinite(eff_stitch_mm)) {
            const Box brd_bb = work_.outline_bbox();
            const double bw_mm = brd_bb.empty() ? 0.0 : (brd_bb.x1 - brd_bb.x0) / 1000.0;
            const double bh_mm = brd_bb.empty() ? 0.0 : (brd_bb.y1 - brd_bb.y0) / 1000.0;
            eff_stitch_mm = compute_auto_stitch_pitch_mm(bw_mm, bh_mm);
        }
        const double requested_pitch_um = eff_stitch_mm * 1000.0;
        // Group all board planes (pre-existing + planned) by net index.
        std::map<int, std::vector<const Plane*>> planes_by_net;
        for (const Plane& pl : work_.planes) {
            if (pl.net >= 0 && pl.layer >= 0 && pl.layer < nl_ && pl.outline.size() >= 3) {
                planes_by_net[pl.net].push_back(&pl);
            }
        }

        for (const auto& [ni, plist] : planes_by_net) {
            if (std::find(opt_.protected_nets.begin(), opt_.protected_nets.end(), work_.nets[ni].name) !=
                opt_.protected_nets.end()) continue;
            std::set<int> distinct_layers;
            for (const Plane* pl : plist) distinct_layers.insert(pl->layer);
            if (distinct_layers.size() < 2) continue;

            const NetPlan& p = plans_[static_cast<std::size_t>(ni)];
            const int via_ps = p.via >= 0 ? p.via : (work_.vias.empty() ? -1 : 0);
            if (via_ps < 0 || static_cast<std::size_t>(via_ps) >= work_.vias.size()) continue;
            const ViaPadstack& vps = work_.vias[static_cast<std::size_t>(via_ps)];
            const double vr = 0.5 * vps.diameter;
            const double clr = detail::net_clearance(work_, ni, opt_);
            const double zone_inset = vr + clr + 10.0;

            auto covers_two_layers = [&](Vec2 pt) -> bool {
                std::set<int> hit_layers;
                for (const Plane* pl : plist) {
                    if (!inside_inset_poly(pt, pl->outline, zone_inset)) continue;
                    bool in_hole = false;
                    for (const auto& w : pl->windows) {
                        if (point_in_polygon(pt, w) || dist_point_polyline_closed(pt, w) < zone_inset) {
                            in_hole = true;
                            break;
                        }
                    }
                    if (!in_hole) hit_layers.insert(pl->layer);
                }
                return hit_layers.size() >= 2;
            };

            // 2a. Ground return vias beside foreign signal layer-transition vias when this net is a Ground rail.
            if (classify_power_rail(work_, ni) == PowerRailKind::Ground) {
                const double ret_r = std::max(vps.diameter + clr + 200.0, 1000.0);
                static constexpr std::array<Vec2, 8> kRetDirs = {{
                    {1, 0}, {-1, 0}, {0, 1}, {0, -1},
                    {0.70710678, 0.70710678}, {-0.70710678, 0.70710678},
                    {0.70710678, -0.70710678}, {-0.70710678, -0.70710678},
                }};
                for (std::size_t si = 0; si < res.nets.size() && si < work_.nets.size(); ++si) {
                    if (static_cast<int>(si) == ni) continue;
                    if (classify_power_rail(work_, static_cast<int>(si)) != PowerRailKind::None) continue;
                    for (const RoutedVia& sv : res.nets[si].vias) {
                        bool has_near_gnd = false;
                        for (const RoutedVia& gv : res.nets[static_cast<std::size_t>(ni)].vias) {
                            if (norm(gv.pos - sv.pos) <= 2.0 * ret_r) {
                                has_near_gnd = true;
                                break;
                            }
                        }
                        if (has_near_gnd) continue;
                        for (const Vec2& d : kRetDirs) {
                            const Vec2 cand{sv.pos.x + d.x * ret_r, sv.pos.y + d.y * ret_r};
                            if (!covers_two_layers(cand)) continue;
                            if (point_inside_foreign_pour(work_, ni, cand, zone_inset, &out)) continue;
                            if (!via_pos_legal(ni, via_ps, cand)) continue;
                            res.nets[static_cast<std::size_t>(ni)].vias.push_back({via_ps, cand});
                            ++return_placed;
                            ++total_vias_added;
                            break;
                        }
                    }
                }
            }

            // 2b. Deterministic 2D stitching via lattice using checked integer indices and finite candidate cap (Thread #9).
            Box ubb;
            for (const Plane* pl : plist) {
                for (const Vec2& pt : pl->outline) ubb.add(pt);
            }
            if (ubb.empty()) continue;
            const double span_x = ubb.x1 - ubb.x0;
            const double span_y = ubb.y1 - ubb.y0;
            if (!(span_x > 0.0) || !(span_y > 0.0)) continue;

            const double min_legal_pitch =
                std::max({500.0, vps.diameter + 50.0,
                          vps.drill > 0.0 ? vps.drill + opt_.hole_to_hole_um + 50.0 : 0.0});
            double eff_pitch_um = std::max(requested_pitch_um, min_legal_pitch);
            if (!std::isfinite(eff_pitch_um) || eff_pitch_um <= 0.0) continue;

            static constexpr long long kMaxStitchCandidates = 20000;
            long long nx_st = std::max<long long>(1, static_cast<long long>(std::floor(span_x / eff_pitch_um)));
            long long ny_st = std::max<long long>(1, static_cast<long long>(std::floor(span_y / eff_pitch_um)));
            if (nx_st > kMaxStitchCandidates / std::max<long long>(1, ny_st)) {
                const double scale = std::sqrt(static_cast<double>(nx_st) * static_cast<double>(ny_st) /
                                               static_cast<double>(kMaxStitchCandidates));
                eff_pitch_um *= scale;
                nx_st = std::max<long long>(1, static_cast<long long>(std::floor(span_x / eff_pitch_um)));
                ny_st = std::max<long long>(1, static_cast<long long>(std::floor(span_y / eff_pitch_um)));
                out.notes.push_back("stitching: coarsened pitch for net '" +
                                    work_.nets[static_cast<std::size_t>(ni)].name +
                                    "' to stay within candidate budget");
            }

            for (long long iy = 0; iy < ny_st; ++iy) {
                const double y = ubb.y0 + (static_cast<double>(iy) + 0.5) * eff_pitch_um;
                if (y > ubb.y1 - 0.25 * eff_pitch_um) break;
                for (long long ix = 0; ix < nx_st; ++ix) {
                    const double x = ubb.x0 + (static_cast<double>(ix) + 0.5) * eff_pitch_um;
                    if (x > ubb.x1 - 0.25 * eff_pitch_um) break;
                    const Vec2 cand{x, y};
                    if (!covers_two_layers(cand)) continue;
                    if (point_inside_foreign_pour(work_, ni, cand, zone_inset, &out)) continue;
                    if (!via_pos_legal(ni, via_ps, cand)) continue;
                    res.nets[static_cast<std::size_t>(ni)].vias.push_back({via_ps, cand});
                    ++stitching_placed;
                    ++total_vias_added;
                }
            }
        }
    }

    // 2b2. Place deterministic power-stage parallel output transfer via clusters (Item 192).
    for (auto& cl : out.transfer_clusters) {
        if (cl.net < 0 || static_cast<std::size_t>(cl.net) >= res.nets.size()) continue;
        const NetPlan& np = plans_[static_cast<std::size_t>(cl.net)];
        int via_ps = np.via >= 0 ? np.via : (work_.vias.empty() ? -1 : 0);
        for (std::size_t vi = 0; vi < work_.vias.size(); ++vi) {
            if (work_.vias[vi].kind == ViaKind::Through &&
                std::abs(work_.vias[vi].diameter - cl.via_diameter_um) <= 50.0) {
                via_ps = static_cast<int>(vi);
                break;
            }
        }
        if (via_ps < 0 || static_cast<std::size_t>(via_ps) >= work_.vias.size()) continue;
        std::vector<Vec2> accepted;
        for (const Vec2& pos : cl.via_positions_dsn) {
            if (!via_pos_legal(cl.net, via_ps, pos)) continue;
            res.nets[static_cast<std::size_t>(cl.net)].vias.push_back({via_ps, pos});
            accepted.push_back(pos);
            ++total_vias_added;
        }
        cl.via_positions_dsn = std::move(accepted);
        cl.placed_vias = static_cast<int>(cl.via_positions_dsn.size());
    }

    // 2c. Post-route pour-island flood-fill verification, starved-thermal detection/upgrade (P1-4),
    //     automatic clearance-verified bridge stitching (P0-1), and 2-layer auto outer-pour check (P2-7).
    if (!out.zones.empty()) {
        PowerPlaneVerifyContext vctx;
        vctx.net_selected.resize(plans_.size(), 1);
        for (std::size_t i = 0; i < plans_.size(); ++i) {
            if (plans_[i].not_selected) vctx.net_selected[i] = 0;
        }
        vctx.should_stop = [this]() { return out_of_time(); };
        const PowerPlaneVerifyStats vstats =
            verify_and_stitch_power_planes(work_, opt_, raw_opt_, res, out, vctx);
        if (!ctx_.empty()) {
            ctx_[0].expansions += vstats.expansions;
            ctx_[0].searches += vstats.searches;
        }
        if (vstats.stopped_early) stopped_early_.store(true);
    }

    if (total_vias_added > 0 || out.bridge_vias_placed > 0 || out.bridge_wires_placed > 0) {
        res.audit = detail::audit_copper(work_, res, raw_opt_);
    }
    out.stitching_vias_placed = stitching_placed;
    out.return_vias_placed = return_placed;

    // 3. Finalize plane-zone tap/served accounting (using tap_via_limit to exclude stitching & return vias, Thread #14).
    std::vector<int> net_direct_pads(res.nets.size(), 0);
    for (const auto& pz : out.zones) {
        if (pz.net >= 0 && static_cast<std::size_t>(pz.net) < net_direct_pads.size()) {
            net_direct_pads[static_cast<std::size_t>(pz.net)] += pz.direct_pads;
        }
    }
    for (auto& pz : out.zones) {
        if (pz.net < 0 || static_cast<std::size_t>(pz.net) >= res.nets.size()) continue;
        const NetRoute& nr = res.nets[static_cast<std::size_t>(pz.net)];
        const NetPlan& p = plans_[static_cast<std::size_t>(pz.net)];
        const std::size_t lim = std::min(tap_via_limit[static_cast<std::size_t>(pz.net)], nr.vias.size());
        int taps = 0;
        for (std::size_t vi = 0; vi < lim; ++vi) {
            if (point_in_polygon(nr.vias[vi].pos, pz.outline_dsn)) ++taps;
        }
        int existing_taps = 0;
        for (uint8_t fe : p.fanout_existing) {
            if (fe) ++existing_taps;
        }
        const int new_fanout_routed = std::max(0, nr.connections_routed - existing_taps);
        pz.via_tap_count = taps;
        pz.shared_via_count = std::max(0, new_fanout_routed - std::max(0, taps - pz.parallel_vias_added));
        const int total_direct = net_direct_pads[static_cast<std::size_t>(pz.net)];
        pz.served_pads = std::min(pz.total_pads, total_direct + existing_taps + new_fanout_routed);
    }
    res.power_planes = std::move(out);

    // 4. Finalize deterministic CurrentSizingReport from actual routed + surviving fixed copper and tap vias.
    CurrentSizingReport cs;
    cs.enabled = !current_sizing_plan_.empty() || stitching_placed > 0 || return_placed > 0 || !raw_opt_.net_currents.empty();
    cs.default_temp_rise_c = raw_opt_.temp_rise_c;
    cs.stitching_vias_placed = stitching_placed;
    cs.return_vias_placed = return_placed;
    cs.notes = current_sizing_notes_;

    auto compute_group_via_ampacity = [&](const std::vector<RoutedVia>& vias,
                                          const std::vector<std::size_t>& grp,
                                          const std::vector<std::vector<int>>& via_layers,
                                          const std::string& fallback_to_layer,
                                          const CurrentSizingConfig& cfg,
                                          double& out_amp_a,
                                          std::string& out_reason) -> bool {
        if (grp.empty()) return false;
        double sum_single = 0.0;
        for (std::size_t vi : grp) {
            const RoutedVia& rv = vias[vi];
            if (rv.padstack < 0 || static_cast<std::size_t>(rv.padstack) >= work_.vias.size()) {
                out_reason = "via has no valid padstack";
                return false;
            }
            const ViaPadstack& vps = work_.vias[static_cast<std::size_t>(rv.padstack)];
            const double drill = vps.drill > 0.0 ? vps.drill : std::max(150.0, vps.diameter * 0.5);
            std::string from_l = work_.layers.front().name;
            std::string to_l = fallback_to_layer;
            if (via_layers[vi].size() >= 2) {
                from_l = work_.layers[static_cast<std::size_t>(via_layers[vi].front())].name;
                to_l = work_.layers[static_cast<std::size_t>(via_layers[vi].back())].name;
            } else if (via_layers[vi].size() == 1) {
                from_l = work_.layers[static_cast<std::size_t>(via_layers[vi].front())].name;
                if (to_l == from_l) {
                    to_l = (from_l != work_.layers.back().name) ? work_.layers.back().name : work_.layers.front().name;
                }
            }
            const ViaBarrelSpec vspec = make_via_barrel_spec(stackup, from_l, to_l, drill, kDefaultViaPlatingUm);
            const ViaBarrelAmpacityResult vba = via_barrel_ampacity_a(vspec, cfg);
            if (!vba.resolved) {
                out_reason = vba.unresolved_reason;
                return false;
            }
            sum_single += vba.ampacity_a;
        }
        const double share_f = (grp.size() > 1) ? 0.85 : 1.0;
        out_amp_a = sum_single * share_f;
        return true;
    };

    for (NetCurrentSizingEntry e : current_sizing_plan_) {
        const int ni = work_.net_index(e.net);
        if (ni >= 0 && static_cast<std::size_t>(ni) < res.nets.size()) {
            const NetRoute& nr = res.nets[static_cast<std::size_t>(ni)];
            const std::size_t net_tap_lim = tap_via_limit[static_cast<std::size_t>(ni)];
            e.placed_vias = static_cast<int>(net_tap_lim);
            if (auto it = parallel_added_by_net.find(ni); it != parallel_added_by_net.end()) {
                e.parallel_vias_added = it->second;
            }

            if (e.has_declared_current && e.status != "unresolved") {
                // Reset defensively to "unresolved" until post-route checks explicitly pass or fail (Thread #16).
                e.status = "unresolved";
                e.effective_width_um = 0.0;
                e.effective_ampacity_a = 0.0;
                e.ampacity_margin = 0.0;

                CurrentSizingConfig cfg;
                cfg.use_current_planes(raw_opt_.current_planes);
                cfg.delta_t_c = e.temp_rise_c;
                cfg.ambient_temp_c = e.ambient_temp_c;
                const std::vector<RoutedWire> surv_wires = collect_surviving_wires(ni);
                const std::vector<RoutedVia> surv_vias = collect_surviving_vias(ni, net_tap_lim);

                if (e.routing_choice == "trace") {
                    if (nr.connections > 0 && !nr.complete()) {
                        e.status = "fail";
                        e.unresolved_reason = "net incomplete after routing";
                    } else if (surv_wires.empty()) {
                        e.status = "unresolved";
                        e.unresolved_reason = "no routed or retained copper wires found to audit";
                    } else {
                        // Evaluate every surviving wire on its own layer (Thread #10).
                        double min_w = std::numeric_limits<double>::infinity();
                        double min_wire_amp = std::numeric_limits<double>::infinity();
                        bool wire_ok = true;
                        std::string wire_unres;
                        for (const RoutedWire& w : surv_wires) {
                            if (w.width <= 0.0 || w.layer < 0 || w.layer >= nl_) continue;
                            min_w = std::min(min_w, w.width);
                            const bool l_outer = (w.layer == 0 || w.layer == nl_ - 1);
                            const std::string& lname = work_.layers[static_cast<std::size_t>(w.layer)].name;
                            const TraceSizingResult amp = ampacity_for_layer_a(w.width, stackup, lname, l_outer, cfg);
                            if (!amp.resolved) {
                                wire_ok = false;
                                if (wire_unres.empty()) wire_unres = amp.unresolved_reason;
                            } else {
                                min_wire_amp = std::min(min_wire_amp, amp.current_a);
                            }
                        }

                        // Evaluate via barrel capacity per electrically connected transfer group (Thread #11).
                        bool via_ok = true;
                        std::string via_unres;
                        double min_via_amp = std::numeric_limits<double>::infinity();
                        int min_via_group_cnt = 0;
                        if (!surv_vias.empty()) {
                            e.placed_vias = static_cast<int>(surv_vias.size());
                            std::vector<std::vector<std::size_t>> vgroups;
                            std::vector<std::vector<int>> vlayers;
                            group_parallel_vias(ni, surv_wires, surv_vias, {}, /*non_plane_only=*/false, vgroups, vlayers);
                            min_via_group_cnt = std::numeric_limits<int>::max();
                            const std::string fallback_to =
                                (e.governing_layer != work_.layers.front().name) ? e.governing_layer : work_.layers.back().name;
                            for (const auto& grp : vgroups) {
                                double gamp = 0.0;
                                std::string greason;
                                if (!compute_group_via_ampacity(surv_vias, grp, vlayers, fallback_to, cfg, gamp, greason)) {
                                    via_ok = false;
                                    if (via_unres.empty()) via_unres = greason;
                                    break;
                                }
                                min_via_amp = std::min(min_via_amp, gamp);
                                min_via_group_cnt = std::min(min_via_group_cnt, static_cast<int>(grp.size()));
                            }
                        }

                        if (!std::isfinite(min_w)) {
                            e.status = "unresolved";
                            e.unresolved_reason = "no positive-width surviving wires found";
                        } else if (!wire_ok) {
                            e.effective_width_um = min_w;
                            e.status = "unresolved";
                            e.unresolved_reason = wire_unres;
                        } else if (!via_ok) {
                            e.effective_width_um = min_w;
                            e.status = "unresolved";
                            e.unresolved_reason = via_unres;
                        } else {
                            e.effective_width_um = min_w;
                            e.effective_ampacity_a =
                                surv_vias.empty() ? min_wire_amp : std::min(min_wire_amp, min_via_amp);
                            e.ampacity_margin = e.effective_ampacity_a / e.declared_current_a;
                            const bool via_short =
                                (!surv_vias.empty() && e.required_vias > 0 && min_via_group_cnt < e.required_vias);
                            if (e.effective_width_um + 1e-6 < e.required_width_um ||
                                e.ampacity_margin < 1.0 - 1e-6 || via_short) {
                                e.status = "fail";
                                if (via_short && min_via_amp < e.declared_current_a) {
                                    e.unresolved_reason = "via barrel transfer capacity below declared current";
                                }
                            } else {
                                e.status = "pass";
                            }
                        }
                    }
                } else {
                    // Plane-served net: verify completeness, per-tap parallel via capacity, and actual off-layer stubs
                    // (Threads #12, #13, #14, #15, #16).
                    if (nr.connections > 0 && !nr.complete()) {
                        e.status = "fail";
                        e.unresolved_reason = "plane fan-out incomplete after routing";
                    } else {
                        std::set<int> net_plane_layers;
                        int zone_vias = 0;
                        int zone_total_pads = 0;
                        int zone_direct_pads = 0;
                        for (const auto& pz : res.power_planes.zones) {
                            if (pz.net == ni) {
                                net_plane_layers.insert(pz.layer);
                                zone_vias = std::max(zone_vias, pz.via_tap_count);
                                zone_total_pads = std::max(zone_total_pads, pz.total_pads);
                                zone_direct_pads = std::max(zone_direct_pads, pz.direct_pads);
                            }
                        }

                        // Collect tap vias inside any planned zone of this net (excluding stitching & return vias).
                        std::vector<RoutedVia> zone_tap_vias;
                        for (const RoutedVia& rv : surv_vias) {
                            for (const auto& pz : res.power_planes.zones) {
                                if (pz.net == ni && point_in_polygon(rv.pos, pz.outline_dsn)) {
                                    zone_tap_vias.push_back(rv);
                                    break;
                                }
                            }
                        }
                        e.placed_vias = std::max(zone_vias, static_cast<int>(zone_tap_vias.size()));

                        // Collect surviving wires on non-plane layers (off-layer fan-out stubs).
                        std::vector<RoutedWire> off_plane_wires;
                        for (const RoutedWire& w : surv_wires) {
                            if (w.width > 0.0 && w.layer >= 0 && w.layer < nl_ && !net_plane_layers.count(w.layer)) {
                                off_plane_wires.push_back(w);
                            }
                        }

                        if (zone_total_pads > 0 && zone_direct_pads == zone_total_pads &&
                            zone_tap_vias.empty() && off_plane_wires.empty()) {
                            // All pads connect directly on plane; post-refill copper/spoke audit required (Threads #12, #16).
                            e.status = "unresolved";
                            e.unresolved_reason =
                                "all pads connect directly to plane; post-refill copper/spoke verification required";
                        } else if (zone_direct_pads < zone_total_pads && zone_tap_vias.empty()) {
                            // Off-layer pads exist with zero tap vias (Thread #16).
                            e.status = "fail";
                            e.unresolved_reason = "off-layer plane pads have no tap vias";
                        } else {
                            // Evaluate limiting electrically connected tap via group (Thread #15).
                            bool via_ok = true;
                            std::string via_unres;
                            double min_tap_amp = std::numeric_limits<double>::infinity();
                            int min_tap_vias = 0;
                            if (!zone_tap_vias.empty()) {
                                std::vector<std::vector<std::size_t>> tgroups;
                                std::vector<std::vector<int>> tlayers;
                                group_parallel_vias(ni, off_plane_wires, zone_tap_vias, net_plane_layers,
                                                    /*non_plane_only=*/true, tgroups, tlayers);
                                min_tap_vias = std::numeric_limits<int>::max();
                                const std::string to_plane = e.governing_layer;
                                for (const auto& grp : tgroups) {
                                    double gamp = 0.0;
                                    std::string greason;
                                    if (!compute_group_via_ampacity(zone_tap_vias, grp, tlayers, to_plane, cfg, gamp, greason)) {
                                        via_ok = false;
                                        if (via_unres.empty()) via_unres = greason;
                                        break;
                                    }
                                    min_tap_amp = std::min(min_tap_amp, gamp);
                                    min_tap_vias = std::min(min_tap_vias, static_cast<int>(grp.size()));
                                }
                            }

                            // Evaluate actual off-layer fan-out stub wires on their own layers (Thread #12).
                            bool stub_ok = true;
                            std::string stub_unres;
                            double min_stub_w = std::numeric_limits<double>::infinity();
                            double min_stub_amp = std::numeric_limits<double>::infinity();
                            for (const RoutedWire& w : off_plane_wires) {
                                min_stub_w = std::min(min_stub_w, w.width);
                                const bool l_outer = (w.layer == 0 || w.layer == nl_ - 1);
                                const std::string& lname = work_.layers[static_cast<std::size_t>(w.layer)].name;
                                const TraceSizingResult amp = ampacity_for_layer_a(w.width, stackup, lname, l_outer, cfg);
                                if (!amp.resolved) {
                                    stub_ok = false;
                                    if (stub_unres.empty()) stub_unres = amp.unresolved_reason;
                                } else {
                                    min_stub_amp = std::min(min_stub_amp, amp.current_a);
                                }
                            }
                            if (std::isfinite(min_stub_w)) e.effective_width_um = min_stub_w;

                            if (!via_ok) {
                                e.status = "unresolved";
                                e.unresolved_reason = via_unres;
                            } else if (!stub_ok) {
                                e.status = "unresolved";
                                e.unresolved_reason = stub_unres;
                            } else if (zone_tap_vias.empty() && off_plane_wires.empty()) {
                                e.status = "unresolved";
                                e.unresolved_reason = "no measurable plane tap vias or stubs to audit";
                            } else {
                                double eff_amp = std::numeric_limits<double>::infinity();
                                if (!zone_tap_vias.empty()) eff_amp = std::min(eff_amp, min_tap_amp);
                                if (!off_plane_wires.empty()) eff_amp = std::min(eff_amp, min_stub_amp);
                                e.effective_ampacity_a = eff_amp;
                                e.ampacity_margin = eff_amp / e.declared_current_a;
                                const bool tap_short =
                                    (!zone_tap_vias.empty() && e.required_vias > 0 && min_tap_vias < e.required_vias);
                                const bool stub_short =
                                    (!off_plane_wires.empty() && min_stub_amp < e.declared_current_a * (1.0 - 1e-6));
                                if (e.ampacity_margin < 1.0 - 1e-6 || tap_short || stub_short) {
                                    e.status = "fail";
                                    if (stub_short) {
                                        e.unresolved_reason = "off-layer plane fan-out stub below declared current";
                                        cs.notes.push_back("current sizing (" + e.net + "): off-layer stub width " +
                                                           std::to_string(e.effective_width_um) + " um carries " +
                                                           std::to_string(min_stub_amp) + " A vs " +
                                                           std::to_string(e.declared_current_a) + " A declared");
                                    } else if (tap_short) {
                                        e.unresolved_reason = "limiting plane tap group has fewer vias than required";
                                        cs.notes.push_back("current sizing (" + e.net + "): limiting tap has " +
                                                           std::to_string(min_tap_vias) + " plane vias vs " +
                                                           std::to_string(e.required_vias) + " required for " +
                                                           std::to_string(e.declared_current_a) + " A");
                                    }
                                } else {
                                    e.status = "pass";
                                }
                            }
                        }
                    }
                }
            }
        }
        cs.entries.push_back(std::move(e));
    }
    res.current_sizing = std::move(cs);
}

void GridRouter::plan_nets() {
    nl_ = static_cast<int>(b_.layers.size());
    if (!planes_requested_) preexisting_plane_count_ = work_.planes.size();
    if (opt_.obstacle_zones && preexisting_plane_count_ > 0) apply_obstacle_zones();
    policy_ = detail::PolicyContext::build(b_, raw_opt_, escalated_floors_.empty() ? nullptr : &escalated_floors_);
    plans_.assign(b_.nets.size(), {});
    states_.assign(b_.nets.size(), {});
    w_def_ = 1e300;
    c_def_ = 1e300;
    // only_nets / only_parts: the nets to route (reroute_nets always are).
    const bool select = !opt_.only_nets.empty() || !opt_.only_parts.empty();
    const std::set<std::string> parts(opt_.only_parts.begin(), opt_.only_parts.end());
    auto named = [](const std::vector<std::string>& v, const std::string& s) { return std::find(v.begin(), v.end(), s) != v.end(); };
    off_board_pads_.clear();
    pad_place_.assign(b_.pads.size(), PadPlace::OnBoard);
    for (std::size_t i = 0; i < b_.pads.size(); ++i) pad_place_[i] = b_.pad_place(b_.pads[i]);
    if (opt_.edge_pad_windows) {
        for (const auto& window : detail::edge_pad_outline_windows(b_, opt_.edge_clearance_um))
            if (pad_place_[window.pad] == PadPlace::AcrossEdge) pad_place_[window.pad] = PadPlace::OnBoard;
    }
    for (std::size_t i = 0; i < b_.nets.size(); ++i) {
        const Net& n = b_.nets[i];
        NetPlan& p = plans_[i];
        // Plan item 36: a pad off the board is not routed and not counted, so a net is its
        // pads on the board. The copper of an off-board pad stays an obstacle like any other.
        p.on_board = 0;
        for (std::size_t k = 0; k < n.pads.size(); ++k) {
            const PadPlace place = pad_place_[static_cast<std::size_t>(n.pads[k])];
            if (place == PadPlace::OnBoard) {
                ++p.on_board;
                continue;
            }
            if (p.off_board.empty()) p.off_board.assign(n.pads.size(), 0);
            p.off_board[k] = 1;
            off_board_pads_.push_back({n.pads[k], static_cast<int>(i), place});
        }
        p.routable = p.on_board >= 2;
        if (named(opt_.protected_nets, n.name) ||
            (select && !named(opt_.only_nets, n.name) && !named(opt_.reroute_nets, n.name) &&
             std::none_of(n.pads.begin(), n.pads.end(), [&](int pi) { return parts.count(b_.pads[pi].ref) > 0; }))) {
            p.not_selected = true;
            p.routable = false;
        }
        const bool has_planned_plane =
            plane_plan_.enabled &&
            std::any_of(plane_plan_.zones.begin(), plane_plan_.zones.end(),
                        [&](const PlannedPlaneZone& pz) { return pz.net == static_cast<int>(i); });
        if (!p.not_selected && (named(opt_.skip_nets, n.name) || has_planned_plane)) {
            if (has_planned_plane) p.planned_plane = true;
            if (p.routable && named(opt_.skip_nets, n.name)) ++skipped_;
            p.routable = false;
            // Fan-out doesn't need two pads: one pad off the pour layer still needs a via.
            if (!n.pads.empty()) plan_fanout(static_cast<int>(i), p);
        }
        p.w = n.width > 0 ? n.width : b_.default_width;
        // Routed-to-routed clearance; static obstacles add sx_ back (see routed_margin_um).
        p.c = detail::routed_clearance(b_, static_cast<int>(i), opt_);
        if (policy_.dru_active) {
            if (policy_.net_max_width[i] > 0.0) p.w = policy_.net_max_width[i];
            if (policy_.net_max_clearance[i] > 0.0) p.c = std::max(p.c, policy_.net_max_clearance[i] + rm_);
        }
        if (policy_.is_neckdown_forbidden(static_cast<int>(i))) {
            work_.nets[i].min_width = std::max(work_.nets[i].min_width, p.w);
        }
        p.via = n.via;
        // The order nets are routed in (shortest first) is by the box of every pad, those off
        // the board included, as before plan item 36: by the pads on the board alone
        // multichannel_mixer's routes change (6 more vias, measured 2026-11-22), and with this
        // its session is the one main writes.
        Box bb;
        for (int pi : n.pads) bb.add(b_.pads[pi].pos);
        p.hpwl = bb.empty() ? 0 : (bb.x1 - bb.x0) + (bb.y1 - bb.y0);
        // What the off-board pads take out of the count: the tree's connections to them, or
        // (plan_fanout, above) their fan-out stubs. Only for a net that is routed at all.
        if (!p.fanout && !p.not_selected && !named(opt_.skip_nets, n.name) && !p.planned_plane && n.pads.size() >= 2)
            p.off_board_conns = static_cast<int>(n.pads.size()) - 1 - std::max(0, p.on_board - 1);
        // Classify SMD vs multi-layer (PTH) pads on this net (plan item 1101).
        for (std::size_t k = 0; k < n.pads.size(); ++k) {
            if (p.off(k)) continue;
            const Pad& pad = b_.pads[static_cast<std::size_t>(n.pads[k])];
            int lcnt = 0;
            uint32_t lmask = 0;
            for (const auto& cs : pad.copper) {
                if (cs.layer < 0) {
                    lcnt = nl_;
                    break;
                }
                if (cs.layer < 32 && !(lmask & (1u << cs.layer))) {
                    lmask |= 1u << cs.layer;
                    ++lcnt;
                }
            }
            if (lcnt >= 2) p.has_tht_pad = true;
            else if (lcnt == 1) p.has_smd_pad = true;
        }
        p.is_mixed_smd_pth = (nl_ >= 2 && p.has_smd_pad && p.has_tht_pad);
        if (p.routable && !p.fanout && p.is_mixed_smd_pth && !board_has_hybrid_pad_cluster_) {
            // Detect whether this net contains a hybrid footprint pin (SMD pad physically
            // overlapping a multi-layer PTH pad or bridged to one by overlapping SMD copper).
            const std::size_t np = n.pads.size();
            for (std::size_t a = 0; a < np && !board_has_hybrid_pad_cluster_; ++a) {
                if (p.off(a)) continue;
                const Pad& pa = b_.pads[static_cast<std::size_t>(n.pads[a])];
                bool a_multi = false;
                for (const auto& cs : pa.copper)
                    if (cs.layer < 0) a_multi = true;
                if (!a_multi) {
                    uint32_t lm = 0;
                    for (const auto& cs : pa.copper)
                        if (cs.layer >= 0 && cs.layer < 32) lm |= 1u << cs.layer;
                    a_multi = std::popcount(lm) >= 2;
                }
                if (!a_multi) continue;
                Box bba;
                for (const auto& cs : pa.copper) bba.add(cs.shape.bbox());
                for (std::size_t b = 0; b < np; ++b) {
                    if (b == a || p.off(b)) continue;
                    const Pad& pb = b_.pads[static_cast<std::size_t>(n.pads[b])];
                    bool b_single = false;
                    {
                        uint32_t lm = 0;
                        bool any_all = false;
                        for (const auto& cs : pb.copper) {
                            if (cs.layer < 0) any_all = true;
                            else if (cs.layer < 32) lm |= 1u << cs.layer;
                        }
                        b_single = !any_all && std::popcount(lm) == 1;
                    }
                    if (!b_single) continue;
                    Box bbb;
                    for (const auto& cs : pb.copper) bbb.add(cs.shape.bbox());
                    if (bba.x1 + kZeroGap < bbb.x0 || bbb.x1 + kZeroGap < bba.x0 ||
                        bba.y1 + kZeroGap < bbb.y0 || bbb.y1 + kZeroGap < bba.y0)
                        continue;
                    for (const auto& ca : pa.copper)
                        for (const auto& cb : pb.copper)
                            if ((ca.layer < 0 || cb.layer < 0 || ca.layer == cb.layer) &&
                                shapes_connect(ca.shape, cb.shape)) {
                                board_has_hybrid_pad_cluster_ = true;
                                break;
                            }
                    if (board_has_hybrid_pad_cluster_) break;
                }
            }
        }
        if (p.routable) {
            w_def_ = std::min(w_def_, p.w);
            c_def_ = std::min(c_def_, p.c);
        }
    }
    board_2l_via_min_ = opt_.minimize_vias;
    const bool sizing_active = !raw_opt_.net_currents.empty() || planes_requested_ || raw_opt_.stitch_spacing_mm > 0.0 || raw_opt_.auto_stitch_pitch;
    if (sizing_active) {
        plane_plan_.enabled = true;
        apply_current_sizing();
        // Recompute w_def_ in case current sizing widened the only routable net(s).
        w_def_ = 1e300;
        for (const auto& p : plans_) {
            if (p.routable) w_def_ = std::min(w_def_, p.w);
        }
    }
    if (w_def_ > 1e299) w_def_ = b_.default_width;
    if (c_def_ > 1e299) c_def_ = std::max(b_.default_clearance, opt_.min_clearance_um);
}

void GridRouter::plan_fanout(int net, NetPlan& p) const {
    const Net& n = b_.nets[net];
    if (!p.planned_plane && opt_.plane_fanout_um <= 0) return;
    if (n.via < 0 && !(opt_.allow_partial_vias && net_has_partial_via_candidate(net))) return;
    std::vector<const Plane*> net_planes;
    for (const auto& pl : b_.planes)
        if (pl.net == net) net_planes.push_back(&pl);
    if (net_planes.empty()) return;
    p.fanout_pad.assign(n.pads.size(), 0);
    if (p.planned_plane) p.fanout_outside.assign(n.pads.size(), 0);
    for (std::size_t k = 0; k < n.pads.size(); ++k) {
        const Pad& pad = b_.pads[n.pads[k]];
        bool on_plane = false;
        bool inside_any_zone = false;
        if (p.planned_plane) {
            for (const Plane* pl : net_planes) {
                if (!point_in_polygon(pad.pos, pl->outline)) continue;
                bool in_hole = false;
                for (const auto& w : pl->windows)
                    if (point_in_polygon(pad.pos, w)) in_hole = true;
                if (in_hole) continue;
                inside_any_zone = true;
                for (const auto& cs : pad.copper)
                    if (cs.layer == -1 || cs.layer == pl->layer) on_plane = true;
            }
        } else {
            for (const auto& cs : pad.copper)
                for (const Plane* pl : net_planes)
                    if (cs.layer == -1 || cs.layer == pl->layer) on_plane = true;
        }
        if (!on_plane && !pad.copper.empty()) {
            if (p.off(k)) {  // plan item 36: no stub to a pad off the board
                ++p.off_board_conns;
                continue;
            }
            p.fanout_pad[k] = 1;
            if (p.planned_plane && !inside_any_zone) p.fanout_outside[k] = 1;
            ++p.fanout_count;
        }
    }
    if (p.fanout_count > 0) p.fanout = p.routable = true;
}

void GridRouter::choose_grid_dimensions(RouteResult& res) {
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
        g = (w_def_ + c_def_ + sx_) / 4.0;  // as with a uniform margin: same grid
        // Small pads need cell centres inside them for terminals.
        for (std::size_t i = 0; i < b_.nets.size(); ++i) {
            if (!plans_[i].routable) continue;
            for (std::size_t k = 0; k < b_.nets[i].pads.size(); ++k) {
                if (plans_[i].off(k)) continue;
                for (const auto& c : b_.pads[static_cast<std::size_t>(b_.nets[i].pads[k])].copper) {
                    Box bb = c.shape.bbox();
                    double minor = std::min(bb.x1 - bb.x0, bb.y1 - bb.y0);
                    if (minor > 0) g = std::min(g, minor / 2.0);
                }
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
    div_x_ = detail::FastDiv(static_cast<uint32_t>(nx_));
    div_y_ = detail::FastDiv(static_cast<uint32_t>(ny_));
    res.grid_um = g_;
    res.grid_nx = nx_;
    res.grid_ny = ny_;
}

void GridRouter::choose_grid(RouteResult& res) {
    choose_grid_dimensions(res);
    if (nl_ == 0 || nx_ == 0) return;
    partial_vias_active_ = opt_.allow_partial_vias && nl_ > 1 && !b_.vias.empty();
    double max_dv = 0;
    for (const auto& v : b_.vias) max_dv = std::max(max_dv, v.diameter);
    via_cost_ = opt_.via_cost > 0 ? opt_.via_cost : std::max(4.0, 2.0 * (max_dv + c_def_ + sx_) / g_);
    clearance_disks_.clear();
    clearance_disks_.push_back(make_disk_spans(0.0, g_, nx_, ny_));  // index 0: single-cell {(0, 0)}
    RouteMap<uint64_t, int> disk_by_r;
    auto intern_disk = [&](double r) -> int {
        if (r <= 0.0) return 0;
        const uint64_t key = detail::double_bits(r);
        if (auto it = disk_by_r.find(key); it != disk_by_r.end()) return it->second;
        DiskSpans ds = make_disk_spans(r, g_, nx_, ny_);
        for (std::size_t k = 0; k < clearance_disks_.size(); ++k)
            if (clearance_disks_[k] == ds) {
                disk_by_r.emplace(key, static_cast<int>(k));
                return static_cast<int>(k);
            }
        const int id = static_cast<int>(clearance_disks_.size());
        clearance_disks_.push_back(std::move(ds));
        disk_by_r.emplace(key, id);
        return id;
    };
    RouteMap<uint64_t, int> spacing_by_r;
    auto intern_spacing = [&](double spacing) -> int {
        if (spacing <= 1e-9) return -1;
        const uint64_t key = detail::double_bits(spacing);
        if (auto it = spacing_by_r.find(key); it != spacing_by_r.end()) return it->second;
        DiskSpans ds = make_via_spacing_spans(spacing, g_, nx_, ny_);
        if (ds.spans.empty()) {
            spacing_by_r.emplace(key, -1);
            return -1;
        }
        for (std::size_t k = 0; k < clearance_disks_.size(); ++k)
            if (clearance_disks_[k] == ds) {
                spacing_by_r.emplace(key, static_cast<int>(k));
                return static_cast<int>(k);
            }
        const int id = static_cast<int>(clearance_disks_.size());
        clearance_disks_.push_back(std::move(ds));
        spacing_by_r.emplace(key, id);
        return id;
    };
    for (auto& p : plans_) {
        if (!p.routable) continue;
        // Track stamps use the exact radius: the closest approach of two segments is
        // always from an endpoint of one to the other, and conflicts are checked both ways.
        p.stamp_r = p.w / 2 + p.c + w_def_ / 2;
        double e = (p.w - w_def_) / 2 + (p.c - c_def_);
        p.exact_edges = e <= 1e-9;
        p.track_disk = e > 1e-9 ? intern_disk(e + 2 * m_) : 0;
        double e_neck = p.c - c_def_;
        p.stamp_r_neck = w_def_ / 2 + p.c + w_def_ / 2;
        p.neck_exact_edges = e_neck <= 1e-9;
        p.neck_disk = e_neck > 1e-9 ? intern_disk(e_neck + 2 * m_) : 0;
        if (p.via >= 0) {
            double dv = b_.vias[p.via].diameter, dr = b_.vias[p.via].drill;
            p.via_dia = dv;
            p.via_drill = dr;
            // How far this via's copper/hole must stay from foreign copper centre-lines.
            double reach = std::max(dv / 2 + p.c, dr > 0 ? dr / 2 + opt_.hole_clearance_um : 0.0);
            p.via_stamp_r = reach + w_def_ / 2;
            double rho = reach - c_def_ - w_def_ / 2;
            p.via_disk = rho > 1e-9 ? intern_disk(rho + 2 * m_) : 0;
            p.via_padded = rho > 1e-9;
            p.via_spacing = std::max(dv, dr > 0 ? dr + std::max(opt_.hole_to_hole_um, policy_.custom_hole_bound) : 0.0);
            p.via_spacing_disk = intern_spacing(p.via_spacing);
        }
    }
}

void GridRouter::init_net_disks(NetPlan& p) {
    auto intern_disk = [&](double r) -> int {
        if (r <= 0.0) return 0;
        DiskSpans ds = make_disk_spans(r, g_, nx_, ny_);
        for (std::size_t k = 0; k < clearance_disks_.size(); ++k)
            if (clearance_disks_[k] == ds) return static_cast<int>(k);
        const int id = static_cast<int>(clearance_disks_.size());
        clearance_disks_.push_back(std::move(ds));
        return id;
    };
    auto intern_spacing = [&](double spacing) -> int {
        if (spacing <= 1e-9) return -1;
        DiskSpans ds = make_via_spacing_spans(spacing, g_, nx_, ny_);
        if (ds.spans.empty()) return -1;
        for (std::size_t k = 0; k < clearance_disks_.size(); ++k)
            if (clearance_disks_[k] == ds) return static_cast<int>(k);
        const int id = static_cast<int>(clearance_disks_.size());
        clearance_disks_.push_back(std::move(ds));
        return id;
    };
    p.stamp_r = p.w / 2 + p.c + w_def_ / 2;
    const double e = (p.w - w_def_) / 2 + (p.c - c_def_);
    p.exact_edges = e <= 1e-9;
    p.track_disk = e > 1e-9 ? intern_disk(e + 2 * m_) : 0;
    const double e_neck = p.c - c_def_;
    p.stamp_r_neck = w_def_ / 2 + p.c + w_def_ / 2;
    p.neck_exact_edges = e_neck <= 1e-9;
    p.neck_disk = e_neck > 1e-9 ? intern_disk(e_neck + 2 * m_) : 0;
    if (p.via >= 0) {
        const double dv = b_.vias[p.via].diameter, dr = b_.vias[p.via].drill;
        p.via_dia = dv;
        p.via_drill = dr;
        const double reach = std::max(dv / 2 + p.c, dr > 0 ? dr / 2 + opt_.hole_clearance_um : 0.0);
        p.via_stamp_r = reach + w_def_ / 2;
        const double rho = reach - c_def_ - w_def_ / 2;
        p.via_disk = rho > 1e-9 ? intern_disk(rho + 2 * m_) : 0;
        p.via_padded = rho > 1e-9;
        p.via_spacing = std::max(dv, dr > 0 ? dr + std::max(opt_.hole_to_hole_um, policy_.custom_hole_bound) : 0.0);
        p.via_spacing_disk = intern_spacing(p.via_spacing);
    }
}

Vec2 GridRouter::best_offset(double g, int* score) const {
    const int bins = 64;
    std::vector<int> hx(bins, 0), hy(bins, 0);
    for (std::size_t i = 0; i < b_.nets.size(); ++i) {
        if (!plans_[i].routable) continue;
        for (std::size_t k = 0; k < b_.nets[i].pads.size(); ++k) {
            if (plans_[i].off(k)) continue;
            Vec2 p = b_.pads[static_cast<std::size_t>(b_.nets[i].pads[k])].pos;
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

double GridRouter::choose_aligned_pitch(double target, Vec2& off) const {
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

void GridRouter::mark(std::size_t i, int net) {
    const uint32_t sc = static_cell_[i];
    const uint32_t cur = sc & kStaticOwnerMask;
    if (cur == kCellBlocked) return;
    if (net < 0 || static_cast<uint32_t>(net) >= kCellBlocked) {
        static_cell_[i] = (sc & ~kStaticOwnerMask) | kCellBlocked;
        return;
    }
    const uint32_t un = static_cast<uint32_t>(net);
    if (cur == kCellFree)
        static_cell_[i] = (sc & ~kStaticOwnerMask) | un;
    else if (cur != un)
        static_cell_[i] = (sc & ~kStaticOwnerMask) | kCellBlocked;
}

namespace {
// The owner, wide-band and gap updates stay in the original order. Only
// the strict copper test is replaced, over precisely the same clipped box.
struct CopperStamp {
    int x0, y0, width;
    raster::Mask cells;

    CopperStamp(raster::Audit* audit, int left, int top, int right, int bottom,
                Vec2 first, double pitch, const Shape& shape, double clearance)
        : x0(left), y0(top), width(right < left ? 0 : right - left + 1) {
        if (audit && width > 0 && bottom >= top && clearance > 0)
            cells = raster::mask(*audit, {width, bottom - top + 1, first, pitch},
                                 shape, raster::Test::Clearance, clearance);
    }
    bool blocked(int x, int y, bool reference) const {
        if (cells.empty()) return reference;
        return raster::checked(cells[static_cast<std::size_t>(y - y0) * width + (x - x0)] != 0, reference);
    }
};
}  // namespace

void GridRouter::stamp_static_shape(const Shape& s, int layer, double r, int net) {
    min_static_r_ = std::min(min_static_r_, r);
    const double band = wide_band(r);
    Box bb = s.bbox().inflated(band);
    int x0 = std::max(0, to_cx(bb.x0) - 1), x1 = std::min(nx_ - 1, to_cx(bb.x1) + 1);
    int y0 = std::max(0, to_cy(bb.y0) - 1), y1 = std::min(ny_ - 1, to_cy(bb.y1) + 1);
    const CopperStamp stamp(opt_.raster_audit, x0, y0, x1, y1, center(x0, y0), g_, s, r);
    for (int y = y0; y <= y1; ++y)
        for (int x = x0; x <= x1; ++x) {
            double d = dist_point_shape(center(x, y), s);
            const bool blocked = stamp.blocked(x, y, d < r);
            if (d >= band) continue;
            for (int l = (layer < 0 ? 0 : layer); l < (layer < 0 ? nl_ : layer + 1); ++l) {
                std::size_t i = idx(l, x, y);
                if (has_wide_) static_cell_[i] |= kStaticNearWide;
                if (!near_gap_.empty()) note_gap(i, d - r);
                if (d >= r + m_) continue;
                static_cell_[i] |= kStaticNear;
                if (blocked) mark(i, net);
            }
        }
}

void GridRouter::stamp_wire_block(const Shape& s, int layer, double r) {
    min_static_r_ = std::min(min_static_r_, r);
    const double band = wide_band(r);
    Box bb = s.bbox().inflated(band);
    int x0 = std::max(0, to_cx(bb.x0) - 1), x1 = std::min(nx_ - 1, to_cx(bb.x1) + 1);
    int y0 = std::max(0, to_cy(bb.y0) - 1), y1 = std::min(ny_ - 1, to_cy(bb.y1) + 1);
    const CopperStamp stamp(opt_.raster_audit, x0, y0, x1, y1, center(x0, y0), g_, s, r);
    for (int y = y0; y <= y1; ++y)
        for (int x = x0; x <= x1; ++x) {
            double d = dist_point_shape(center(x, y), s);
            const bool blocked = stamp.blocked(x, y, d < r);
            if (d >= band) continue;
            for (int l = (layer < 0 ? 0 : layer); l < (layer < 0 ? nl_ : layer + 1); ++l) {
                std::size_t i = idx(l, x, y);
                if (has_wide_) static_cell_[i] |= kStaticNearWide;
                if (!near_gap_.empty()) note_gap(i, d - r);
                if (d >= r + m_) continue;
                static_cell_[i] |= kStaticNear;
                if (blocked) static_cell_[i] |= kStaticWireBlock;
            }
        }
}

namespace {

struct AccessInterval {
    double lo = 0.0;
    double hi = 0.0;
};

// Subtract open interval (ex_lo, ex_hi) from a sorted list of closed intervals.
void subtract_open_interval(std::vector<AccessInterval>& ivs, double ex_lo, double ex_hi) {
    if (!(ex_lo < ex_hi) || ivs.empty()) return;
    std::vector<AccessInterval> out;
    out.reserve(ivs.size() + 1);
    for (const AccessInterval& iv : ivs) {
        if (ex_hi <= iv.lo || ex_lo >= iv.hi) {
            out.push_back(iv);
            continue;
        }
        if (iv.lo <= ex_lo) out.push_back({iv.lo, ex_lo});
        if (ex_hi <= iv.hi) out.push_back({ex_hi, iv.hi});
    }
    ivs.swap(out);
}

// Open parameter interval (out_lo, out_hi) of t in R where dist_point_segment(o + d*t, a, b) < r.
// A capsule is convex, so its intersection with the line o + d*t is a single interval equal to
// the union of the two endpoint disks and the open strip along [a, b].
bool edge_capsule_interval(Vec2 o, Vec2 d, Vec2 a, Vec2 b, double r, double& out_lo, double& out_hi) {
    const double dd = dot(d, d);
    if (!(r > 0.0) || !(dd > 0.0)) return false;
    bool any = false;
    double lo = 1e300, hi = -1e300;
    auto add = [&](double t0, double t1) {
        if (t0 < t1) {
            if (!any) {
                lo = t0;
                hi = t1;
                any = true;
            } else {
                lo = std::min(lo, t0);
                hi = std::max(hi, t1);
            }
        }
    };
    for (Vec2 c : {a, b}) {
        const Vec2 f = o - c;
        const double hb = dot(f, d);
        const double cc = dot(f, f) - r * r;
        const double disc = hb * hb - dd * cc;
        if (disc > 0.0) {
            const double sd = std::sqrt(disc);
            add((-hb - sd) / dd, (-hb + sd) / dd);
        }
    }
    const Vec2 ab = b - a;
    const double len = norm(ab);
    if (len > 0.0) {
        const Vec2 u{ab.x / len, ab.y / len};
        const Vec2 v{-u.y, u.x};
        const Vec2 f = o - a;
        const double p0 = dot(f, u), dp = dot(d, u);
        double u0 = -1e300, u1 = 1e300;
        bool ok = true;
        if (std::fabs(dp) <= 1e-12) {
            ok = p0 >= 0.0 && p0 <= len;
        } else {
            const double t0 = -p0 / dp, t1 = (len - p0) / dp;
            u0 = std::min(t0, t1);
            u1 = std::max(t0, t1);
        }
        if (ok) {
            const double q0 = dot(f, v), dq = dot(d, v);
            double v0 = -1e300, v1 = 1e300;
            if (std::fabs(dq) <= 1e-12) {
                ok = std::fabs(q0) < r;
            } else {
                const double t0 = (-r - q0) / dq, t1 = (r - q0) / dq;
                v0 = std::min(t0, t1);
                v1 = std::max(t0, t1);
            }
            if (ok) add(std::max(u0, v0), std::min(u1, v1));
        }
    }
    if (!any) return false;
    out_lo = lo;
    out_hi = hi;
    return true;
}

// Exact closed intervals of t in [0, t_max] where p = o + d*t lies inside polygon `pad_shape`
// and at least `inset` away from every polygon boundary edge.
std::vector<AccessInterval> pad_inset_intervals(Vec2 o, Vec2 d, double t_max, const Shape& pad_shape, double inset) {
    const std::size_t n = pad_shape.pts.size();
    const double dd = dot(d, d);
    if (pad_shape.kind != Shape::Kind::Polygon || n < 3 || !(t_max > 0.0) || !(dd > 0.0)) return {};

    std::vector<double> ts{0.0, t_max};
    for (std::size_t i = 0; i < n; ++i) {
        const Vec2 a = pad_shape.pts[i], b = pad_shape.pts[(i + 1) % n];
        const Vec2 e = b - a;
        const double denom = cross(d, e);
        const double scale = std::max({std::fabs(d.x), std::fabs(d.y), std::fabs(e.x), std::fabs(e.y), 1.0});
        if (std::fabs(denom) > 1e-12 * scale * scale) {
            const double t = cross(a - o, e) / denom;
            const double s = cross(a - o, d) / denom;
            if (t > 1e-12 && t < t_max - 1e-12 && s >= -1e-9 && s <= 1.0 + 1e-9) ts.push_back(t);
        } else {
            for (Vec2 pt : {a, b}) {
                const double t = dot(pt - o, d) / dd;
                if (t > 1e-12 && t < t_max - 1e-12) ts.push_back(t);
            }
        }
    }
    std::sort(ts.begin(), ts.end());
    std::vector<double> uniq;
    uniq.reserve(ts.size());
    for (double t : ts)
        if (uniq.empty() || t - uniq.back() > 1e-12) uniq.push_back(t);

    std::vector<AccessInterval> ivs;
    for (std::size_t j = 0; j + 1 < uniq.size(); ++j) {
        const double mid = 0.5 * (uniq[j] + uniq[j + 1]);
        if (!point_in_shape(o + d * mid, pad_shape)) continue;
        if (!ivs.empty() && uniq[j] - ivs.back().hi <= 1e-12) ivs.back().hi = uniq[j + 1];
        else ivs.push_back({uniq[j], uniq[j + 1]});
    }
    if (ivs.empty() || !(inset > 0.0)) return ivs;

    for (std::size_t i = 0; i < n && !ivs.empty(); ++i) {
        double ex_lo = 0.0, ex_hi = 0.0;
        if (edge_capsule_interval(o, d, pad_shape.pts[i], pad_shape.pts[(i + 1) % n], inset, ex_lo, ex_hi))
            subtract_open_interval(ivs, ex_lo, ex_hi);
    }
    return ivs;
}

}  // namespace

// A graphic can leave a legal part of an SMD pad between grid lines. Reserve one
// straight approach on that face before stamping obstacles. Other nets see the
// complete stub as fixed copper. Only a stub reached by a routed path is emitted.
bool GridRouter::plan_graphic_access() {
    if (std::none_of(b_.keepouts.begin(), b_.keepouts.end(), [](const Keepout& k) { return !k.name.empty(); }))
        return false;

    const std::size_t first = escapes_.size();
    detail::QueryScratch qs;
    std::unique_ptr<detail::StaticChecker> checker;
    for (std::size_t ni = 0; ni < b_.nets.size(); ++ni) {
        if (deadline_expired()) return escapes_.size() != first;
        const int net = static_cast<int>(ni);
        const NetPlan& p = plans_[ni];
        if (!p.routable) continue;
        const double narrow = opt_.neckdown_um > 0 && b_.nets[ni].min_width <= w_def_ ? w_def_ : p.w;
        const double copper_clearance = p.c + sx_;
        const double reach = narrow / 2 + std::max(copper_clearance, max_item_clearance_);
        for (std::size_t k = 0; k < b_.nets[ni].pads.size(); ++k) {
            if (deadline_expired()) return escapes_.size() != first;
            const Pad& pad = b_.pads[b_.nets[ni].pads[k]];
            if (p.off(k) || pad.copper.size() != 1) continue;
            const auto& cs = pad.copper.front();
            if (cs.layer < 0 || cs.shape.kind != Shape::Kind::Polygon) continue;
            const Box bb = cs.shape.bbox();
            bool near_graphic = false;
            // The graphic's clearance envelope can cover grid terminals even when its
            // copper or aperture stops short of the pad. Check the item's own rule
            // before searching for an off-grid landing.
            index_.query(bb.inflated(reach), qs, [&](int i) {
                const auto& it = items_[i];
                if ((it.layer >= 0 && it.layer != cs.layer) || it.name.empty() || it.net == net) return true;
                const bool mask = it.kind == StaticItem::Kind::MaskKeepout;
                if (!mask && it.kind != StaticItem::Kind::Keepout && it.kind != StaticItem::Kind::FixedCopper)
                    return true;
                const double clearance = mask ? it.clearance : std::max(copper_clearance, it.clearance);
                near_graphic = dist_shape_shape(cs.shape, it.shape) < narrow / 2 + clearance;
                return !near_graphic;
            });
            if (!near_graphic) continue;
            if (std::any_of(escapes_.begin(), escapes_.end(), [&](const Escape& e) {
                    return e.net == net && e.k == static_cast<int>(k);
                })) continue;
            int x0 = std::max(0, to_cx(bb.x0) - 1), x1 = std::min(nx_ - 1, to_cx(bb.x1) + 1);
            int y0 = std::max(0, to_cy(bb.y0) - 1), y1 = std::min(ny_ - 1, to_cy(bb.y1) + 1);
            bool has_terminal = false;
            for (int y = y0; y <= y1 && !has_terminal; ++y)
                for (int x = x0; x <= x1 && !has_terminal; ++x) {
                    Vec2 q = center(x, y);
                    has_terminal = point_in_shape(q, cs.shape) && exact_ok_ro(qs, net, cs.layer, q, q, narrow);
                }
            if (has_terminal) continue;

            struct GridCand {
                int x, y;
                Vec2 pos;
            };
            std::vector<GridCand> cands;
            Escape access;
            // Leave room for DSN/SES coordinate rounding at the landed end.
            const double inset = std::max(opt_.clearance_margin_um, 2.0 / b_.units_per_um());
            for (int y = y0; y <= y1 && access.pts.empty(); ++y)
                for (int x = x0; x <= x1 && access.pts.empty(); ++x) {
                    const Vec2 grid = center(x, y);
                    const double gap = dist_point_shape(grid, cs.shape);
                    if (gap <= 0 || gap > g_ * kSqrt2 || !exact_ok_ro(qs, net, cs.layer, grid, grid, p.w)) continue;
                    cands.push_back({x, y, grid});
                    for (int step = 1; step <= 8 && access.pts.empty(); ++step)
                        for (int dir = 0; dir < 8; ++dir) {
                            const double delta = g_ * step / 8;
                            const Vec2 tip{grid.x + kDx[dir] * delta, grid.y + kDy[dir] * delta};
                            if (!point_in_shape(tip, cs.shape) || dist_point_polyline_closed(tip, cs.shape.pts) < inset) continue;
                            const Shape wire = Shape::capsule(grid, tip, p.w / 2);
                            if (!checker) checker = std::make_unique<detail::StaticChecker>(b_, opt_, policy_.active ? &policy_ : nullptr);
                            if (!checker->clear(net, cs.layer, false, wire, 0)) continue;
                            access.net = net;
                            access.k = static_cast<int>(k);
                            access.layer = cs.layer;
                            access.width = p.w;
                            access.to = grid;
                            access.pts = {tip, grid};
                            access.cells = {{x, y}};
                            break;
                        }
                }
            if (access.pts.empty()) {
                // When the eight discrete sample distances miss a legal contact window between
                // samples, solve the exact pad-inset intervals along each approach ray and bisect
                // the monotone static-clearance predicate to find the maximal legal interval.
                double best_width = -1.0;
                double best_len = 1e300;
                for (const GridCand& cand : cands) {
                    for (int dir = 0; dir < 8; ++dir) {
                        const Vec2 d{static_cast<double>(kDx[dir]), static_cast<double>(kDy[dir])};
                        const std::vector<AccessInterval> ivs = pad_inset_intervals(cand.pos, d, g_, cs.shape, inset);
                        if (ivs.empty()) continue;
                        auto seg_clear = [&](double t) {
                            if (!checker) checker = std::make_unique<detail::StaticChecker>(b_, opt_);
                            const Vec2 tip{cand.pos.x + d.x * t, cand.pos.y + d.y * t};
                            return checker->clear(net, cs.layer, false, Shape::capsule(cand.pos, tip, p.w / 2), 0);
                        };
                        auto legal_tip = [&](double t, Vec2& tip) {
                            tip = {cand.pos.x + d.x * t, cand.pos.y + d.y * t};
                            if (!point_in_shape(tip, cs.shape) || dist_point_polyline_closed(tip, cs.shape.pts) < inset)
                                return false;
                            return seg_clear(t);
                        };
                        for (const AccessInterval& iv : ivs) {
                            const double a = std::max(0.0, iv.lo);
                            const double b = std::min(g_, iv.hi);
                            if (b <= 0.0 || a > b) continue;
                            // Clearance of capsule(grid, tip(t), w/2) is monotonically non-increasing
                            // in t: if a fails, no t >= a along this approach can clear static items.
                            if (!seg_clear(a)) break;
                            double t_hi = b;
                            const bool b_clear = seg_clear(b);
                            if (!b_clear) {
                                double lo = a, hi = b;
                                for (int it = 0; it < 32 && hi - lo > 1e-6; ++it) {
                                    const double mid = 0.5 * (lo + hi);
                                    if (seg_clear(mid)) lo = mid;
                                    else hi = mid;
                                }
                                t_hi = lo;
                            }
                            double t_pick = 0.5 * (a + t_hi);
                            Vec2 tip;
                            bool ok = legal_tip(t_pick, tip);
                            if (!ok && t_hi > t_pick) {
                                t_pick = t_hi;
                                ok = legal_tip(t_pick, tip);
                            }
                            if (ok) {
                                const double width = t_hi - a;
                                const double stub_len = t_pick * ((dir & 1) ? kSqrt2 : 1.0);
                                if (access.pts.empty() || width > best_width + 1e-5 ||
                                    (std::fabs(width - best_width) <= 1e-5 && stub_len < best_len - 1e-5)) {
                                    best_width = width;
                                    best_len = stub_len;
                                    access.net = net;
                                    access.k = static_cast<int>(k);
                                    access.layer = cs.layer;
                                    access.width = p.w;
                                    access.to = cand.pos;
                                    access.pts = {tip, cand.pos};
                                    access.cells = {{cand.x, cand.y}};
                                }
                            }
                            if (!b_clear) break;  // no later interval past b can be clear
                        }
                    }
                }
            }
            if (access.pts.empty()) continue;
            work_.fixed_wires.push_back({net, cs.layer, p.w, access.pts});
            escapes_.push_back(std::move(access));
            checker.reset();  // the next candidate must clear this new wire too
        }
    }
    return escapes_.size() != first;
}

double GridRouter::via_exact_reach(double diameter, double drill, double clearance) const {
    const double c_stat = clearance + sx_;
    const double copper_reach =
        diameter / 2 + std::max({c_stat, opt_.edge_clearance_um, max_item_clearance_, max_mask_via_clearance_});
    const double hole_reach =
        drill > 0 ? std::max({drill / 2 + std::max(opt_.hole_clearance_um, max_pad_floor_),
                              (drill + max_fixed_drill_) / 2 + opt_.hole_gap(false),
                              drill / 2 + opt_.hole_gap(false)})
                  : 0.0;
    return std::max(copper_reach, hole_reach) + 1.0;
}

bool GridRouter::local_layer_escapes(detail::QueryScratch& qs, int net, int layer, double w, bool allow_exact_via,
                                     int main_via_limit, double vreach, double margin_um,
                                     const std::vector<std::pair<int, int>>& seeds, int tx0, int ty0, int tx1, int ty1,
                                     std::size_t cap, std::vector<uint32_t>& seen, uint32_t& gen,
                                     std::vector<std::pair<int, int>>* pocket_out) const {
    const int margin = std::max(8, detail::ceil_to_cell(margin_um / g_));
    const int wx0 = std::max(0, tx0 - margin), wx1 = std::min(nx_ - 1, tx1 + margin);
    const int wy0 = std::max(0, ty0 - margin), wy1 = std::min(ny_ - 1, ty1 + margin);
    if (++gen == 0) {
        std::fill(seen.begin(), seen.end(), 0);
        gen = 1;
    }
    std::vector<std::pair<int, int>> q;
    q.reserve(std::min<std::size_t>(cap + 16, static_cast<std::size_t>(wx1 - wx0 + 1) * (wy1 - wy0 + 1)));
    for (const auto& [sx, sy] : seeds) {
        if (sx < wx0 || sx > wx1 || sy < wy0 || sy > wy1) continue;
        uint32_t& vis = seen[static_cast<std::size_t>(sy) * nx_ + sx];
        if (vis != gen) {
            vis = gen;
            q.push_back({sx, sy});
        }
    }
    const NetPlan& p = plans_[static_cast<std::size_t>(net)];
    int main_vias = 0;
    for (std::size_t head = 0; head < q.size(); ++head) {
        const auto [x, y] = q[head];
        if ((tx0 >= margin && x == tx0 - margin) || (tx1 + margin < nx_ && x == tx1 + margin) ||
            (ty0 >= margin && y == ty0 - margin) || (ty1 + margin < ny_ && y == ty1 + margin))
            return true;
        if (allow_exact_via) {
            const int32_t bl = exact_via_blocker_at(qs, center(x, y), p.via_dia, p.via_drill, p.c, vreach);
            if (bl == kFree || bl == net) return true;
        } else if (main_via_limit > 0) {
            const std::size_t c = static_cast<std::size_t>(y) * nx_ + x;
            bool disk_ok = !no_via_[c];
            for (int l = 0; disk_ok && l < nl_; ++l) disk_ok = static_ok(net, l, x, y, disk_of(p.via_disk));
            if (disk_ok) {
                const int32_t bl = exact_via_blocker_at(qs, center(x, y), p.via_dia, p.via_drill, p.c, vreach);
                if ((bl == kFree || bl == net) && ++main_vias >= main_via_limit) return true;
            }
        }
        const Vec2 c0 = center(x, y);
        for (int d = 0; d < 8; ++d) {
            const int nx = x + kDx[d], ny = y + kDy[d];
            if (nx < wx0 || nx > wx1 || ny < wy0 || ny > wy1) continue;
            uint32_t& vis = seen[static_cast<std::size_t>(ny) * nx_ + nx];
            if (vis == gen) continue;
            if (!exact_ok_ro(qs, net, layer, c0, center(nx, ny), w)) continue;
            vis = gen;
            q.push_back({nx, ny});
            if (q.size() > cap) return true;
        }
    }
    if (pocket_out) *pocket_out = std::move(q);
    return false;
}

bool GridRouter::find_boxed_pad_pocket(detail::QueryScratch& qs, int net, std::size_t k, bool allow_exact_via,
                                       int main_via_limit, double vreach, double margin_um, double area_um2,
                                       std::vector<uint32_t>& seen, uint32_t& gen,
                                       std::vector<std::pair<int, int>>& pocket, double& width) const {
    const std::size_t ni = static_cast<std::size_t>(net);
    const NetPlan& p = plans_[ni];
    if (p.off(k)) return false;
    const Pad& pad = b_.pads[b_.nets[ni].pads[k]];
    if (pad.copper.size() != 1) return false;
    const auto& cs = pad.copper.front();
    if (cs.layer < 0) return false;
    if (policy_.net_layers_active && !policy_.is_layer_allowed(net, cs.layer)) return false;
    if (std::any_of(escapes_.begin(), escapes_.end(),
                    [&](const Escape& e) { return e.net == net && e.k == static_cast<int>(k); }))
        return false;

    const Box bb = cs.shape.bbox();
    const double near_r = p.w / 2 + std::max({p.c + sx_, opt_.edge_clearance_um, max_item_clearance_}) + 2 * g_;
    bool near_foreign = false;
    index_.query(bb.inflated(near_r), qs, [&](int i) -> bool {
        const StaticItem& it = items_[i];
        if (it.layer >= 0 && it.layer != cs.layer) return true;
        if (it.kind == StaticItem::Kind::ViaKeepout) return true;
        if ((it.kind == StaticItem::Kind::Pad || it.kind == StaticItem::Kind::FixedCopper ||
             it.kind == StaticItem::Kind::MaskKeepout) &&
            it.net == net)
            return true;
        near_foreign = true;
        return false;
    });
    if (!near_foreign) return false;

    const int x0 = std::max(0, to_cx(bb.x0)), x1 = std::min(nx_ - 1, to_cx(bb.x1));
    const int y0 = std::max(0, to_cy(bb.y0)), y1 = std::min(ny_ - 1, to_cy(bb.y1));
    std::vector<std::pair<int, int>> terms;
    auto collect_terms = [&](double tw) {
        terms.clear();
        for (int y = y0; y <= y1; ++y)
            for (int x = x0; x <= x1; ++x) {
                const Vec2 c = center(x, y);
                if (point_in_shape(c, cs.shape) && exact_ok_ro(qs, net, cs.layer, c, c, tw)) terms.push_back({x, y});
            }
    };
    double w = net_layer_width(net, cs.layer, false);
    collect_terms(w);
    if (terms.empty() && !policy_.is_neckdown_forbidden(net) && opt_.neckdown_um > 0 && w > w_def_ + 1e-9 &&
        b_.nets[ni].min_width <= w_def_ + 1e-9) {
        w = w_def_;
        collect_terms(w);
    }
    if (terms.empty()) return false;

    int tx0 = terms.front().first, tx1 = tx0;
    int ty0 = terms.front().second, ty1 = ty0;
    for (const auto& [x, y] : terms) {
        tx0 = std::min(tx0, x);
        tx1 = std::max(tx1, x);
        ty0 = std::min(ty0, y);
        ty1 = std::max(ty1, y);
    }
    const std::size_t extra = std::max<std::size_t>(64, static_cast<std::size_t>(std::ceil(area_um2 / (g_ * g_))));
    if (local_layer_escapes(qs, net, cs.layer, w, allow_exact_via, main_via_limit, vreach, margin_um, terms, tx0, ty0,
                            tx1, ty1, terms.size() + extra, seen, gen, &pocket))
        return false;

    // If every on-board pad of this non-fanout net already sits in this pocket, no escape is needed.
    if (!p.fanout) {
        bool all_inside = true;
        for (std::size_t j = 0; j < b_.nets[ni].pads.size() && all_inside; ++j) {
            if (j == k || p.off(j)) continue;
            const Pad& op = b_.pads[b_.nets[ni].pads[j]];
            bool reached = false;
            for (const auto& [px, py] : pocket) {
                const Vec2 pc = center(px, py);
                for (const auto& ocs : op.copper)
                    if ((ocs.layer == -1 || ocs.layer == cs.layer) && point_in_shape(pc, ocs.shape)) {
                        reached = true;
                        break;
                    }
                if (reached) break;
            }
            if (!reached) all_inside = false;
        }
        if (all_inside) return false;
    }
    width = w;
    return true;
}

bool GridRouter::plan_boxed_pad_access() {
    static constexpr double kStubMarginUm = 1000.0;
    static constexpr double kStubAreaUm2 = 1.0e6;
    static constexpr int kMaxExtSteps = 10;
    static constexpr double kInvSqrt2 = 1.0 / kSqrt2;
    static constexpr std::array<Vec2, 8> kDirs = {{{1, 0}, {-1, 0}, {0, 1}, {0, -1},
                                                   {kInvSqrt2, kInvSqrt2}, {-kInvSqrt2, kInvSqrt2},
                                                   {kInvSqrt2, -kInvSqrt2}, {-kInvSqrt2, -kInvSqrt2}}};

    const std::size_t first = escapes_.size();
    const std::size_t extra = std::max<std::size_t>(64, static_cast<std::size_t>(std::ceil(kStubAreaUm2 / (g_ * g_))));
    std::vector<uint32_t> seen(layer_cells_, 0);
    uint32_t gen = 0;
    detail::QueryScratch qs;
    std::unique_ptr<detail::StaticChecker> checker;

    for (std::size_t ni = 0; ni < b_.nets.size(); ++ni) {
        if (deadline_expired()) return escapes_.size() != first;
        const int net = static_cast<int>(ni);
        const NetPlan& p = plans_[ni];
        if (!p.routable) continue;
        const bool can_via = nl_ > 1 && p.via >= 0;
        const double vreach = can_via ? via_exact_reach(p.via_dia, p.via_drill, p.c) : 0.0;

        for (std::size_t k = 0; k < b_.nets[ni].pads.size(); ++k) {
            if (deadline_expired()) return escapes_.size() != first;
            std::vector<std::pair<int, int>> pocket;
            double w = p.w;
            if (!find_boxed_pad_pocket(qs, net, k, can_via, /*main_via_limit=*/0, vreach, kStubMarginUm, kStubAreaUm2,
                                       seen, gen, pocket, w))
                continue;
            const Pad& pad = b_.pads[b_.nets[ni].pads[k]];
            const auto& cs = pad.copper.front();
            const Box bb = cs.shape.bbox();

            std::sort(pocket.begin(), pocket.end());
            auto in_pocket = [&](int x, int y) {
                return std::binary_search(pocket.begin(), pocket.end(), std::pair<int, int>{x, y});
            };

            const Vec2 tip = point_in_shape(pad.pos, cs.shape) ? pad.pos
                                                               : Vec2{(bb.x0 + bb.x1) * 0.5, (bb.y0 + bb.y1) * 0.5};
            if (!point_in_shape(tip, cs.shape)) continue;

            double best_len = 1e300;
            Escape best;
            for (const Vec2& u : kDirs) {
                const double ex = u.x > 0 ? (bb.x1 - tip.x) / u.x : (u.x < 0 ? (bb.x0 - tip.x) / u.x : 1e300);
                const double ey = u.y > 0 ? (bb.y1 - tip.y) / u.y : (u.y < 0 ? (bb.y0 - tip.y) / u.y : 1e300);
                const double edge_dist = std::max(0.0, std::min(ex, ey));
                bool found_dir = false;
                for (int step = 1; step <= kMaxExtSteps && !found_dir; ++step) {
                    const double straight = edge_dist + step * g_;
                    if (straight >= best_len) break;
                    const Vec2 elbow{tip.x + u.x * straight, tip.y + u.y * straight};
                    if (!b_.boundaries.empty() && !b_.inside_outline(elbow)) break;
                    if (!checker) checker = std::make_unique<detail::StaticChecker>(b_, opt_, policy_.active ? &policy_ : nullptr);
                    if (!checker->clear(net, cs.layer, false, Shape::capsule(tip, elbow, w / 2), 0)) break;

                    const int cx = to_cx(elbow.x), cy = to_cy(elbow.y);
                    struct Cand {
                        double d;
                        int x, y;
                    };
                    std::vector<Cand> cands;
                    cands.reserve(9);
                    for (int dy = -1; dy <= 1; ++dy)
                        for (int dx = -1; dx <= 1; ++dx) {
                            const int vx = cx + dx, vy = cy + dy;
                            if (vx < 0 || vx >= nx_ || vy < 0 || vy >= ny_ || in_pocket(vx, vy)) continue;
                            const Vec2 grid = center(vx, vy);
                            if (!exact_ok_ro(qs, net, cs.layer, grid, grid, w)) continue;
                            cands.push_back({norm(grid - elbow), vx, vy});
                        }
                    std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) {
                        if (std::abs(a.d - b.d) > 1e-9) return a.d < b.d;
                        return std::tie(a.x, a.y) < std::tie(b.x, b.y);
                    });
                    for (const auto& cd : cands) {
                        const double total_len = straight + cd.d;
                        if (total_len >= best_len - 1e-6) continue;
                        const Vec2 grid = center(cd.x, cd.y);
                        if (cd.d > 1e-3 && !checker->clear(net, cs.layer, false, Shape::capsule(elbow, grid, w / 2), 0))
                            continue;
                        if (!local_layer_escapes(qs, net, cs.layer, w, can_via, /*main_via_limit=*/0, vreach,
                                                 kStubMarginUm, {{cd.x, cd.y}}, cd.x, cd.y, cd.x, cd.y, extra, seen,
                                                 gen, nullptr))
                            continue;
                        best_len = total_len;
                        best = {};
                        best.net = net;
                        best.k = static_cast<int>(k);
                        best.layer = cs.layer;
                        best.width = w;
                        best.from = tip;
                        best.to = grid;
                        if (cd.d > 1e-3) best.pts = {tip, elbow, grid};
                        else best.pts = {tip, grid};
                        best.cells = {{cd.x, cd.y}};
                        found_dir = true;
                        break;
                    }
                }
            }
            if (best.pts.empty()) continue;
            work_.fixed_wires.push_back({net, cs.layer, best.width, best.pts});
            escapes_.push_back(std::move(best));
            checker.reset();  // the next candidate must clear this new wire too
        }
    }
    return escapes_.size() != first;
}

// Off-grid terminal access for pads that have zero legal grid terminals on their own copper
// (typically fine-pitch SMD pads whose legal strip sits between grid lines, or 0.4 mm pitch
// QFN/WSON/WLCSP pads where the pad body is narrower than track_width + 2 * clearance + 2 * margin
// while an outer/inner pad-end landing with solid semicircular-cap overlap clears all rules).
// Every emitted stub is verified with detail::StaticChecker::clear() (full static margin) and
// dropped by finish_escapes() unless reached by a routed path.
bool GridRouter::plan_no_terminal_pad_access() {
    static constexpr double kStubMarginUm = 1000.0;
    static constexpr double kStubAreaUm2 = 1.0e6;
    static constexpr int kMaxExtSteps = 10;
    static constexpr double kInvSqrt2 = 1.0 / kSqrt2;
    // Ordered around the compass (step +1 is 45 deg CCW, -1 is 45 deg CW) so cap-overlap
    // approaches can try straight outward and +/-45 deg fan-out.
    static constexpr std::array<Vec2, 8> kCompass = {{{1, 0}, {kInvSqrt2, kInvSqrt2}, {0, 1}, {-kInvSqrt2, kInvSqrt2},
                                                      {-1, 0}, {-kInvSqrt2, -kInvSqrt2}, {0, -1}, {kInvSqrt2, -kInvSqrt2}}};
    static constexpr std::array<int, 8> kCardFirst = {0, 4, 2, 6, 1, 3, 5, 7};

    struct PadCand {
        int net;
        std::size_t k;
        int first_layer;
        double x, y;
        int avail_sides = 0;
    };
    std::vector<PadCand> pending;
    detail::QueryScratch qs;

    for (std::size_t ni = 0; ni < b_.nets.size(); ++ni) {
        if (deadline_expired()) return false;
        const int net = static_cast<int>(ni);
        const NetPlan& p = plans_[ni];
        if (!p.routable) continue;
        const bool can_neck = !policy_.is_neckdown_forbidden(net) && opt_.neckdown_um > 0 && p.w > w_def_ + 1e-9 &&
                              b_.nets[ni].min_width <= w_def_ + 1e-9;
        for (std::size_t k = 0; k < b_.nets[ni].pads.size(); ++k) {
            if (deadline_expired()) return false;
            if (p.off(k)) continue;
            if (std::any_of(escapes_.begin(), escapes_.end(),
                            [&](const Escape& e) { return e.net == net && e.k == static_cast<int>(k); }))
                continue;
            const Pad& pad = b_.pads[b_.nets[ni].pads[k]];
            if (pad.copper.empty()) continue;

            auto has_grid_term = [&](double width) {
                for (int l = 0; l < nl_; ++l) {
                    if (policy_.net_layers_active && !policy_.is_layer_allowed(net, l)) continue;
                    const double lw = width > 0.0 ? width : net_layer_width(net, l, false);
                    Box bb;
                    for (const auto& cs : pad.copper)
                        if (cs.layer == -1 || cs.layer == l) bb.add(cs.shape.bbox());
                    if (bb.empty()) continue;
                    const int x0 = std::max(0, to_cx(bb.x0)), x1 = std::min(nx_ - 1, to_cx(bb.x1));
                    const int y0 = std::max(0, to_cy(bb.y0)), y1 = std::min(ny_ - 1, to_cy(bb.y1));
                    for (int y = y0; y <= y1; ++y)
                        for (int x = x0; x <= x1; ++x) {
                            const Vec2 q = center(x, y);
                            bool inside = false;
                            for (const auto& cs : pad.copper)
                                if ((cs.layer == -1 || cs.layer == l) && point_in_shape(q, cs.shape)) inside = true;
                            if (inside && exact_ok_ro(qs, net, l, q, q, lw)) return true;
                        }
                }
                return false;
            };
            if (has_grid_term(policy_.dru_active ? -1.0 : p.w) || (can_neck && has_grid_term(w_def_))) continue;
            const int fl = pad.copper.front().layer >= 0 ? pad.copper.front().layer : 0;
            pending.push_back({net, k, fl, pad.pos.x, pad.pos.y});
        }
    }
    if (pending.empty()) return false;

    // Spatial order along each footprint so adjacent fine-pitch pads (QFNs, resistor arrays)
    // alternate cleanly outward/inward instead of fragmenting rows by net-index order.
    std::sort(pending.begin(), pending.end(), [&](const PadCand& a, const PadCand& b) {
        const Pad& pa = b_.pads[b_.nets[static_cast<std::size_t>(a.net)].pads[a.k]];
        const Pad& pb = b_.pads[b_.nets[static_cast<std::size_t>(b.net)].pads[b.k]];
        if (pa.ref != pb.ref) return pa.ref < pb.ref;
        if (a.first_layer != b.first_layer) return a.first_layer < b.first_layer;
        const long long ax = std::llround(a.x * 1e3), bx = std::llround(b.x * 1e3);
        if (ax != bx) return ax < bx;
        const long long ay = std::llround(a.y * 1e3), by = std::llround(b.y * 1e3);
        if (ay != by) return ay < by;
        return std::tie(a.net, a.k) < std::tie(b.net, b.k);
    });

    const std::size_t first = escapes_.size();
    const bool has_named_keepouts =
        std::any_of(b_.keepouts.begin(), b_.keepouts.end(), [](const Keepout& ko) { return !ko.name.empty(); });
    const std::size_t extra = std::max<std::size_t>(64, static_cast<std::size_t>(std::ceil(kStubAreaUm2 / (g_ * g_))));
    std::vector<uint32_t> seen(layer_cells_, 0);
    uint32_t gen = 0;
    std::unique_ptr<detail::StaticChecker> checker;

    auto eval_pad_cand = [&](const PadCand& pcand, bool probe_sides, int& side_mask_out) -> Escape {
        const int net = pcand.net;
        const std::size_t ni = static_cast<std::size_t>(net);
        const std::size_t k = pcand.k;
        const NetPlan& p = plans_[ni];
        const Pad& pad = b_.pads[b_.nets[ni].pads[k]];
        const bool can_via = nl_ > 1 && p.via >= 0;
        const double vreach = can_via ? via_exact_reach(p.via_dia, p.via_drill, p.c) : 0.0;

        std::vector<double> widths{p.w};
        if (!policy_.is_neckdown_forbidden(net) && opt_.neckdown_um > 0 && p.w > w_def_ + 1e-9 &&
            b_.nets[ni].min_width <= w_def_ + 1e-9)
            widths.push_back(w_def_);

        Escape best;
        double best_len = 1e300;
        side_mask_out = 0;

        for (double w : widths) {
            const bool is_neck = w < p.w - 1e-9;
            // Solid semicircular-cap overlap into the pad when no interior landing fits.
            const double min_overlap = std::min(w * 0.4, std::max(20.0, 4.0 / b_.units_per_um()));
            const double c_stat = p.c + sx_;

            for (const auto& cs : pad.copper) {
                const Box bb = cs.shape.bbox();
                if (bb.empty()) continue;
                const Vec2 pad_mid{0.5 * (bb.x0 + bb.x1), 0.5 * (bb.y0 + bb.y1)};
                const Box neck_box = bb.inflated(opt_.neckdown_um);
                auto in_neck = [&](Vec2 q) {
                    if (!is_neck) return true;
                    return q.x >= neck_box.x0 && q.x <= neck_box.x1 && q.y >= neck_box.y0 && q.y <= neck_box.y1;
                };
                const int l0 = cs.layer >= 0 ? cs.layer : 0;
                const int l1 = cs.layer >= 0 ? cs.layer : nl_ - 1;

                for (int layer = l0; layer <= l1; ++layer) {
                    if (policy_.net_layers_active && !policy_.is_layer_allowed(net, layer)) continue;
                    // Named graphic/mask keepouts are owned by plan_graphic_access(), which
                    // enforces strict pad-inset contact intervals; do not override it here.
                    if (has_named_keepouts) {
                        bool near_graphic = false;
                        const double g_reach = w * 0.5 + std::max(c_stat, max_item_clearance_);
                        index_.query(bb.inflated(g_reach), qs, [&](int i) {
                            const StaticItem& it = items_[static_cast<std::size_t>(i)];
                            if ((it.layer >= 0 && it.layer != layer) || it.name.empty() || it.net == net) return true;
                            const bool mask = it.kind == StaticItem::Kind::MaskKeepout;
                            if (!mask && it.kind != StaticItem::Kind::Keepout &&
                                it.kind != StaticItem::Kind::FixedCopper)
                                return true;
                            const double clearance = mask ? it.clearance : std::max(c_stat, it.clearance);
                            near_graphic = dist_shape_shape(cs.shape, it.shape) < w * 0.5 + clearance;
                            return !near_graphic;
                        });
                        if (near_graphic) continue;
                    }

                    auto escapable_at = [&](int vx, int vy) -> bool {
                        std::vector<std::pair<int, int>> pocket;
                        if (local_layer_escapes(qs, net, layer, w, can_via, /*main_via_limit=*/0, vreach,
                                                kStubMarginUm, {{vx, vy}}, vx, vy, vx, vy, extra, seen, gen, &pocket))
                            return true;
                        if (p.fanout) return false;
                        // Still allow landing in a small pocket if another on-board pad of the same
                        // net sits inside that pocket (e.g. a short 2-pin hop).
                        for (std::size_t j = 0; j < b_.nets[ni].pads.size(); ++j) {
                            if (j == k || p.off(j)) continue;
                            const Pad& op = b_.pads[b_.nets[ni].pads[j]];
                            for (const auto& [px, py] : pocket) {
                                const Vec2 qc = center(px, py);
                                for (const auto& ocs : op.copper)
                                    if ((ocs.layer == -1 || ocs.layer == layer) && point_in_shape(qc, ocs.shape))
                                        return true;
                            }
                        }
                        return false;
                    };

                    auto side_bit = [&](Vec2 end_pt) -> int {
                        const Vec2 v = end_pt - pad_mid;
                        if (std::abs(v.x) >= std::abs(v.y)) return v.x >= 0.0 ? 1 : 2;
                        return v.y >= 0.0 ? 4 : 8;
                    };

                    auto consider_candidate = [&](Vec2 tip, Vec2 elbow, bool has_elbow, bool is_interior, int vx, int vy,
                                                  double total_len) {
                        if (!probe_sides && total_len >= best_len - 1e-6) return false;
                        const Vec2 grid = center(vx, vy);
                        const int sbit = side_bit(is_interior ? (has_elbow ? elbow : grid) : tip);
                        if (probe_sides && (side_mask_out & sbit)) return true;
                        if (!in_neck(grid)) return false;
                        if (!exact_ok_ro(qs, net, layer, grid, grid, w)) return false;
                        if (!checker) checker = std::make_unique<detail::StaticChecker>(b_, opt_, policy_.active ? &policy_ : nullptr);
                        if (has_elbow) {
                            if (!checker->clear(net, layer, false, Shape::capsule(elbow, grid, w * 0.5), 0))
                                return false;
                        } else {
                            if (!checker->clear(net, layer, false, Shape::capsule(tip, grid, w * 0.5), 0))
                                return false;
                        }
                        if (!escapable_at(vx, vy)) return false;
                        if (probe_sides) {
                            side_mask_out |= sbit;
                            return true;
                        }
                        best_len = total_len;
                        best = {};
                        best.net = net;
                        best.k = static_cast<int>(k);
                        best.layer = layer;
                        best.width = w;
                        best.from = tip;
                        best.to = grid;
                        if (has_elbow) best.pts = {tip, elbow, grid};
                        else best.pts = {tip, grid};
                        best.cells = {{vx, vy}};
                        return true;
                    };

                    auto search_from_tip = [&](Vec2 tip, const int* dirs, int ndirs, bool is_interior) {
                        if (!in_neck(tip)) return;
                        if (!b_.boundaries.empty() && !b_.inside_outline(tip)) return;
                        if (!checker) checker = std::make_unique<detail::StaticChecker>(b_, opt_, policy_.active ? &policy_ : nullptr);
                        if (!checker->clear(net, layer, false, Shape::circle(tip, w * 0.5), 0)) return;

                        // 1. Short direct 1-segment snap to nearby grid cells.
                        const int tx = to_cx(tip.x), ty = to_cy(tip.y);
                        struct Cand {
                            double d;
                            int x, y;
                        };
                        std::vector<Cand> direct;
                        direct.reserve(25);
                        for (int dy = -2; dy <= 2; ++dy)
                            for (int dx = -2; dx <= 2; ++dx) {
                                const int vx = tx + dx, vy = ty + dy;
                                if (vx < 0 || vx >= nx_ || vy < 0 || vy >= ny_) continue;
                                const double d = norm(center(vx, vy) - tip);
                                if (!probe_sides && d >= best_len - 1e-6) continue;
                                direct.push_back({d, vx, vy});
                            }
                        std::sort(direct.begin(), direct.end(), [](const Cand& a, const Cand& b) {
                            const long long ad = std::llround(a.d * 1e6), bd = std::llround(b.d * 1e6);
                            if (ad != bd) return ad < bd;
                            return std::tie(a.x, a.y) < std::tie(b.x, b.y);
                        });
                        for (const auto& cd : direct) {
                            if (!probe_sides && cd.d >= best_len - 1e-6) break;
                            if (consider_candidate(tip, tip, /*has_elbow=*/false, is_interior, cd.x, cd.y, cd.d) &&
                                !probe_sides)
                                break;
                        }

                        // 2. Straight-out-then-snap 2-segment stubs along candidate directions.
                        for (int di = 0; di < ndirs; ++di) {
                            const Vec2& u = kCompass[static_cast<std::size_t>(dirs[di])];
                            double edge_dist = 0.0;
                            if (is_interior) {
                                const double ex = u.x > 0 ? (bb.x1 - tip.x) / u.x : (u.x < 0 ? (bb.x0 - tip.x) / u.x : 1e300);
                                const double ey = u.y > 0 ? (bb.y1 - tip.y) / u.y : (u.y < 0 ? (bb.y0 - tip.y) / u.y : 1e300);
                                edge_dist = std::max(0.0, std::min(ex, ey));
                            }
                            bool found_dir = false;
                            for (int step = 1; step <= kMaxExtSteps && !found_dir; ++step) {
                                const double straight = edge_dist + step * g_;
                                if (!probe_sides && straight >= best_len - 1e-6) break;
                                const Vec2 elbow{tip.x + u.x * straight, tip.y + u.y * straight};
                                if (!in_neck(elbow)) break;
                                if (!b_.boundaries.empty() && !b_.inside_outline(elbow)) break;
                                if (!checker->clear(net, layer, false, Shape::capsule(tip, elbow, w * 0.5), 0)) break;

                                const int cx = to_cx(elbow.x), cy = to_cy(elbow.y);
                                std::vector<Cand> cands;
                                cands.reserve(9);
                                for (int dy = -1; dy <= 1; ++dy)
                                    for (int dx = -1; dx <= 1; ++dx) {
                                        const int vx = cx + dx, vy = cy + dy;
                                        if (vx < 0 || vx >= nx_ || vy < 0 || vy >= ny_) continue;
                                        cands.push_back({norm(center(vx, vy) - elbow), vx, vy});
                                    }
                                std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) {
                                    const long long ad = std::llround(a.d * 1e6), bd = std::llround(b.d * 1e6);
                                    if (ad != bd) return ad < bd;
                                    return std::tie(a.x, a.y) < std::tie(b.x, b.y);
                                });
                                for (const auto& cd : cands) {
                                    const double total_len = straight + cd.d;
                                    if (!probe_sides && total_len >= best_len - 1e-6) continue;
                                    const bool has_elbow = cd.d > 1e-3;
                                    if (consider_candidate(tip, elbow, has_elbow, is_interior, cd.x, cd.y, total_len)) {
                                        found_dir = true;
                                        break;
                                    }
                                }
                            }
                        }
                    };

                    // Regime A: find the highest-clearance interior point inside cs.shape (covers
                    // pads whose legal band lies between grid lines, e.g. asymmetric 0402 resistor
                    // arrays, 0.5 mm USB-C/LGA/QFN pads).
                    const double near_r =
                        w * 0.5 + std::max({c_stat, opt_.edge_clearance_um, max_item_clearance_}) + g_;
                    std::vector<int> near_items;
                    index_.query(bb.inflated(near_r), qs, [&](int i) {
                        const StaticItem& it = items_[static_cast<std::size_t>(i)];
                        if (it.layer >= 0 && it.layer != layer) return;
                        if (it.kind == StaticItem::Kind::ViaKeepout) return;
                        if ((it.kind == StaticItem::Kind::Pad || it.kind == StaticItem::Kind::FixedCopper ||
                             it.kind == StaticItem::Kind::MaskKeepout) &&
                            it.net == net)
                            return;
                        near_items.push_back(i);
                    });
                    auto interior_margin = [&](Vec2 q) {
                        double m = 1e300;
                        for (int i : near_items) {
                            const StaticItem& it = items_[static_cast<std::size_t>(i)];
                            double need = c_stat;
                            if (it.kind == StaticItem::Kind::Edge) need = opt_.edge_clearance_um;
                            else if (it.rule_area || it.kind == StaticItem::Kind::MaskKeepout) need = it.clearance;
                            else if (it.kind == StaticItem::Kind::Pad || it.kind == StaticItem::Kind::FixedCopper)
                                need = std::max(c_stat, it.clearance);
                            const double d = dist_point_shape(q, it.shape) - (w * 0.5 + need);
                            if (d < m) m = d;
                        }
                        return m;
                    };
                    const double bw = bb.x1 - bb.x0, bh = bb.y1 - bb.y0;
                    const double minor = std::min(bw, bh);
                    const double inset =
                        cs.shape.kind == Shape::Kind::Polygon
                            ? std::min(std::max(opt_.clearance_margin_um, 2.0 / b_.units_per_um()), minor * 0.25)
                            : 0.0;
                    auto inside_pad = [&](Vec2 q) {
                        if (!point_in_shape(q, cs.shape)) return false;
                        if (inset > 0.0 && dist_point_polyline_closed(q, cs.shape.pts) < inset) return false;
                        return true;
                    };

                    bool have_int = false;
                    double best_margin = -1e300;
                    Vec2 best_int{0, 0};
                    auto sample_pt = [&](Vec2 q) {
                        if (!inside_pad(q)) return;
                        const double m = interior_margin(q);
                        if (!have_int || m > best_margin + 1e-9) {
                            have_int = true;
                            best_margin = m;
                            best_int = q;
                        }
                    };
                    sample_pt(pad.pos);
                    sample_pt({0.5 * (bb.x0 + bb.x1), 0.5 * (bb.y0 + bb.y1)});
                    constexpr int kGridN = 12;
                    for (int iy = 1; iy < kGridN; ++iy)
                        for (int ix = 1; ix < kGridN; ++ix)
                            sample_pt({bb.x0 + bw * ix / kGridN, bb.y0 + bh * iy / kGridN});
                    if (have_int) {
                        double sx_step = bw / (2.0 * kGridN), sy_step = bh / (2.0 * kGridN);
                        for (int it = 0; it < 4; ++it) {
                            const Vec2 base = best_int;
                            for (int dy = -1; dy <= 1; ++dy)
                                for (int dx = -1; dx <= 1; ++dx)
                                    if (dx != 0 || dy != 0)
                                        sample_pt({base.x + dx * sx_step, base.y + dy * sy_step});
                            sx_step *= 0.5;
                            sy_step *= 0.5;
                        }
                        // The grid keeps full edge clearance. Check a short stub from the pad
                        // center with the exact window. A corner cannot contain the full track.
                        if (opt_.edge_pad_windows && best_margin < -1e-6 && inside_pad(pad.pos))
                            search_from_tip(pad.pos, kCardFirst.data(), 8, /*is_interior=*/true);
                        if (best_margin >= -1e-6) {
                            search_from_tip(best_int, kCardFirst.data(), 8, /*is_interior=*/true);
                            if (inside_pad(pad.pos) && norm(pad.pos - best_int) > 1e-3 &&
                                interior_margin(pad.pos) >= -1e-6)
                                search_from_tip(pad.pos, kCardFirst.data(), 8, /*is_interior=*/true);
                        }
                    }

                    // Regime B: pad-end semicircular-cap overlap (only when no interior landing
                    // succeeded, and only on track-width fine-pitch pads where a butt-joined end
                    // cap mates cleanly with the pad width). Covers 0.4 mm pitch QFN/WSON pads and
                    // perimeter WLCSP balls where the pad body is narrower than
                    // w + 2*(c + margin) while a track whose end cap overlaps the pad tip by
                    // >= min_overlap clears every rule.
                    if ((probe_sides ? (side_mask_out == 0) : best.pts.empty()) && minor <= w * 1.25 + 1e-6) {
                        const double s_max = w * 0.5 - min_overlap;
                        const Vec2 pc = point_in_shape(pad.pos, cs.shape)
                                            ? pad.pos
                                            : Vec2{0.5 * (bb.x0 + bb.x1), 0.5 * (bb.y0 + bb.y1)};
                        if (s_max > 1.0 && point_in_shape(pc, cs.shape)) {
                            const double diag = len2(bw, bh) + 1.0;
                            auto try_ray = [&](Vec2 u, int base_di) {
                                // Find ray exit from cs.shape along u.
                                double t_lo = 0.0, t_hi = diag;
                                for (int it = 0; it < 28; ++it) {
                                    const double mid = 0.5 * (t_lo + t_hi);
                                    if (point_in_shape(pc + u * mid, cs.shape)) t_lo = mid;
                                    else t_hi = mid;
                                }
                                const double t_edge = t_lo;
                                auto tip_ok = [&](double s) {
                                    const Vec2 q = pc + u * (t_edge + s);
                                    if (!in_neck(q)) return false;
                                    if (!b_.boundaries.empty() && !b_.inside_outline(q)) return false;
                                    if (dist_point_shape(q, cs.shape) > w * 0.5 - min_overlap + 1e-6) return false;
                                    if (!checker) checker = std::make_unique<detail::StaticChecker>(b_, opt_, policy_.active ? &policy_ : nullptr);
                                    return checker->clear(net, layer, false, Shape::circle(q, w * 0.5), 0);
                                };
                                // Probe along [0, s_max] to find a legal landing, then bisect downward
                                // to maximize copper overlap into the pad.
                                const std::array<double, 4> probes = {0.0, s_max * 0.35, s_max * 0.70, s_max};
                                double s_good = -1.0, s_prev = 0.0;
                                for (double sp : probes) {
                                    if (tip_ok(sp)) {
                                        s_good = sp;
                                        break;
                                    }
                                    s_prev = sp;
                                }
                                if (s_good < 0.0) return;
                                double lo = s_prev, hi = s_good;
                                if (s_good > 0.0) {
                                    for (int it = 0; it < 16 && hi - lo > 0.25; ++it) {
                                        const double mid = 0.5 * (lo + hi);
                                        if (tip_ok(mid)) hi = mid;
                                        else lo = mid;
                                    }
                                }
                                const double s_pick = std::min(s_good, hi + 1.0);
                                const Vec2 tip = pc + u * (t_edge + (tip_ok(s_pick) ? s_pick : hi));
                                const std::array<int, 3> fan = {base_di, (base_di + 1) & 7, (base_di + 7) & 7};
                                search_from_tip(tip, fan.data(), 3, /*is_interior=*/false);
                            };
                            for (int di : kCardFirst) try_ray(kCompass[static_cast<std::size_t>(di)], di);
                            // Fallback for paired 0.4 mm WLCSP/fine-pitch pads where two adjacent
                            // 1-sided pins share an edge (pitch < w + c + margin): a small angular
                            // splay off the cardinal exit separates the tip from a neighbor's stub
                            // while maintaining full copper overlap and static clearance.
                            if (probe_sides ? (side_mask_out == 0) : best.pts.empty()) {
                                static constexpr std::array<int, 4> kCards = {0, 4, 2, 6};
                                // Exact (cos, sin) literals for +/-5 deg and +/-10 deg (avoid
                                // platform-dependent libm std::cos/std::sin rounding).
                                static constexpr std::array<Vec2, 4> kSplayCS = {{
                                    {0.9961946980917455323, 0.0871557427476581736},   // +5 deg
                                    {0.9961946980917455323, -0.0871557427476581736},  // -5 deg
                                    {0.9848077530122080594, 0.1736481776669303489},   // +10 deg
                                    {0.9848077530122080594, -0.1736481776669303489},  // -10 deg
                                }};
                                for (const Vec2& cs_ang : kSplayCS) {
                                    for (int di : kCards) {
                                        const Vec2& bdir = kCompass[static_cast<std::size_t>(di)];
                                        try_ray({bdir.x * cs_ang.x - bdir.y * cs_ang.y,
                                                 bdir.x * cs_ang.y + bdir.y * cs_ang.x},
                                                di);
                                    }
                                }
                            }
                        }
                    }
                }
            }
            if (probe_sides ? (side_mask_out != 0) : !best.pts.empty()) break;
        }
        return best;
    };

    // Probe initial legal exit sides per pad so 1-sided pads (e.g. a 0.4 mm QFN pin whose
    // outward exit is blocked by a decoupling capacitor) claim their sole legal exit before
    // 2-sided neighbors can steal it, while unconstrained rows stay in spatial order.
    if (pending.size() > 1) {
        for (PadCand& pcand : pending) {
            if (deadline_expired()) return escapes_.size() != first;
            int mask = 0;
            (void)eval_pad_cand(pcand, /*probe_sides=*/true, mask);
            pcand.avail_sides = std::popcount(static_cast<unsigned>(mask));
        }
        std::sort(pending.begin(), pending.end(), [&](const PadCand& a, const PadCand& b) {
            const Pad& pa = b_.pads[b_.nets[static_cast<std::size_t>(a.net)].pads[a.k]];
            const Pad& pb = b_.pads[b_.nets[static_cast<std::size_t>(b.net)].pads[b.k]];
            if (pa.ref != pb.ref) return pa.ref < pb.ref;
            if (a.first_layer != b.first_layer) return a.first_layer < b.first_layer;
            const int ra = (a.avail_sides == 1) ? 0 : 1;
            const int rb = (b.avail_sides == 1) ? 0 : 1;
            if (ra != rb) return ra < rb;
            const long long ax = std::llround(a.x * 1e3), bx = std::llround(b.x * 1e3);
            if (ax != bx) return ax < bx;
            const long long ay = std::llround(a.y * 1e3), by = std::llround(b.y * 1e3);
            if (ay != by) return ay < by;
            return std::tie(a.net, a.k) < std::tie(b.net, b.k);
        });
    }

    for (const PadCand& pcand : pending) {
        if (deadline_expired()) return escapes_.size() != first;
        int unused_mask = 0;
        Escape best = eval_pad_cand(pcand, /*probe_sides=*/false, unused_mask);
        if (best.pts.empty()) continue;
        work_.fixed_wires.push_back({pcand.net, best.layer, best.width, best.pts});
        escapes_.push_back(std::move(best));
        checker.reset();  // the next candidate must clear this new wire too
    }
    return escapes_.size() != first;
}

void GridRouter::build_static() {
    std::size_t layer_cells = static_cast<std::size_t>(nx_) * ny_;
    layer_cells_ = layer_cells;
    static_cell_.assign(layer_cells * nl_, kCellFree);
    e_max_ = 0;
    for (const auto& p : plans_)
        if (p.routable) {
            e_max_ = std::max(e_max_, (p.w - w_def_) / 2 + (p.c - c_def_));
            if (p.has_neck) e_max_ = std::max(e_max_, p.c - c_def_);
        }
    has_wide_ = e_max_ > 1e-9;
    // A zone per class is worth its table only when some net's excess is under the largest.
    // Which nets neck down is not known yet (build_terminals), so a neck excess that could be
    // asked for counts.
    min_static_r_ = std::numeric_limits<double>::infinity();
    int gap_reach = -1;
    near_gap_ = detail::PageVec<float>(paged<float>("near_gap"));
    if (has_wide_) {
        bool narrower = false;
        int reach = 0;
        for (const auto& p : plans_) {
            if (!p.routable) continue;
            const double e = (p.w - w_def_) / 2 + (p.c - c_def_), e_neck = p.c - c_def_;
            for (double x : {e, e_neck})
                if (x > 1e-9 && x < e_max_ - 1e-9) narrower = true;
            reach = std::max({reach, disk_reach(p.track_disk), disk_reach(p.neck_disk)});
        }
        if (narrower) {
            gap_reach = reach;
            near_gap_.assign(layer_cells * nl_, std::numeric_limits<float>::infinity());
            // A disk that reaches past the grid fails its test whatever the obstacles: those
            // cells stay with the board-wide zone.
            for (int l = 0; l < nl_; ++l)
                for (int y = 0; y < ny_; ++y)
                    for (int x = 0; x < nx_; ++x)
                        if (x < reach || y < reach || x >= nx_ - reach || y >= ny_ - reach) near_gap_[idx(l, x, y)] = 0.0f;
        }
    }
    edge_slot_.assign(layer_cells * nl_, -1);
    edge_val_ = detail::PageVec<std::atomic<int32_t>>(paged<std::atomic<int32_t>>("edge_val"));
    no_via_.assign(layer_cells, 0);
    auto index_static = [&]() {
        items_ = detail::build_static_items(b_, opt_);
        max_item_clearance_ = c_def_ + sx_;
        max_pad_floor_ = 0;
        max_fixed_drill_ = 0;
        max_mask_via_clearance_ = 0;
        std::vector<Box> boxes;
        boxes.reserve(items_.size());
        for (const auto& it : items_) {
            max_item_clearance_ = std::max(max_item_clearance_, it.clearance);
            max_pad_floor_ = std::max(max_pad_floor_, it.pad_floor);
            max_fixed_drill_ = std::max(max_fixed_drill_, it.drill);
            max_mask_via_clearance_ = std::max(max_mask_via_clearance_, it.mask_via_clearance);
            boxes.push_back(it.shape.bbox());
        }
        index_.build(boxes, 2000);
    };
    index_static();
    if (deadline_expired()) return;
    if (plan_graphic_access()) index_static();
    if (deadline_expired()) return;
    if (plan_boxed_pad_access()) index_static();
    if (deadline_expired()) return;
    if (plan_no_terminal_pad_access()) index_static();
    if (deadline_expired()) return;

    // A selection can change both the pitch and the temporary access copper.
    // With no added copper the same stamps serve different selections.
    auto* cache = detail::session_grid_for(input_);
    if (cache) {
        if (cancelled()) throw std::runtime_error("cancelled");
        detail::SessionGrid::Key key{nx_, ny_, nl_, gap_reach, origin_.x, origin_.y, g_, w_def_, c_def_, e_max_, {}};
        if (b_.fixed_wires.size() != base_wires_ || b_.fixed_vias.size() != base_vias_)
            key.access_selection = opt_.only_nets;
        const auto& saved = cache->previous;
        if (!saved.cells.empty() && saved.key == key) {
            std::copy(saved.cells.begin(), saved.cells.end(), static_cell_.begin());
            std::copy(saved.no_via.begin(), saved.no_via.end(), no_via_.begin());
            std::copy(saved.gap.begin(), saved.gap.end(), near_gap_.begin());
            min_static_r_ = saved.min_radius;
            cache->hit = true;
            mark_boxed_via_sites();
            if (!deadline_expired()) mark_fine_pitch_via_sites();
            return;
        }
        cache->replacement.key = std::move(key);
    }

    // Board outline: cells outside are blocked (scanline, even-odd).
    if (!b_.boundaries.empty()) {
        std::vector<double> xs;
        for (int y = 0; y < ny_; ++y) {
            if (has_deadline_ && (y & 63) == 0 && deadline_expired()) return;
            if (cache && (y & 63) == 0 && cancelled()) throw std::runtime_error("cancelled");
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
                    for (int l = 0; l < nl_; ++l) static_cell_[idx(l, x, y)] = kCellBlocked;
            }
        }
    }
    double max_dv = 0;
    double max_drill = 0;
    for (const auto& v : b_.vias) {
        max_dv = std::max(max_dv, v.diameter);
        max_drill = std::max(max_drill, v.drill);
    }
    for (std::size_t idx_it = 0; idx_it < items_.size(); ++idx_it) {
        if (has_deadline_ && (idx_it & 63) == 0 && deadline_expired()) return;
        if (cache && (idx_it & 63) == 0 && cancelled()) throw std::runtime_error("cancelled");
        const auto& it = items_[idx_it];
        double r = 0;
        if (it.rule_area) {
            // Via sites use their own copper diameter in build_via_classes().
            if (it.kind != StaticItem::Kind::ViaKeepout)
                stamp_wire_block(it.shape, it.layer, it.clearance + w_def_ / 2);
            continue;
        }
        switch (it.kind) {
            case StaticItem::Kind::Edge:
                r = opt_.edge_clearance_um + w_def_ / 2;
                stamp_static_shape(it.shape, -1, r, -1);
                break;
            case StaticItem::Kind::ViaKeepout:
                stamp_no_via(it.shape, max_dv / 2 + c_def_ + sx_ + m_);
                break;
            case StaticItem::Kind::Keepout:
                r = c_def_ + sx_ + w_def_ / 2;
                stamp_static_shape(it.shape, it.layer, r, -1);
                stamp_no_via(it.shape, max_dv / 2 + c_def_ + sx_ + m_);
                break;
            case StaticItem::Kind::WireKeepout:
                stamp_wire_block(it.shape, it.layer, c_def_ + sx_ + w_def_ / 2);
                break;
            case StaticItem::Kind::MaskKeepout:
                r = it.clearance + w_def_ / 2;
                stamp_static_shape(it.shape, it.layer, r, it.net);
                break;
            case StaticItem::Kind::Pad:
            case StaticItem::Kind::FixedCopper:
                r = std::max(it.clearance, c_def_ + sx_) + w_def_ / 2;
                stamp_static_shape(it.shape, it.layer, r, it.net);
                // Never drill a via through a multi-layer pad, existing via, or forbidden SMD pad.
                if (it.pad_hole) {
                    stamp_no_via(it.shape, std::max(max_dv / 2, max_drill / 2 + opt_.hole_to_hole_um) + m_);
                } else if (it.multilayer || pad_forbids_via(it)) {
                    stamp_no_via(it.shape, max_dv / 2 + m_);
                }
                break;
        }
    }
    if (cache) {
        auto& saved = cache->replacement;
        saved.min_radius = min_static_r_;
        saved.no_via.assign(no_via_.begin(), no_via_.end());
        saved.gap.assign(near_gap_.begin(), near_gap_.end());
        saved.cells.assign(static_cell_.begin(), static_cell_.end());
    }
    mark_boxed_via_sites();
    if (deadline_expired()) return;
    mark_fine_pitch_via_sites();
}

void GridRouter::mark_boxed_via_sites() {
    boxed_via_cells_.clear();
    if (nl_ < 2) return;
    // Allow pockets up to 10 mm / 40 mm^2 so multi-ball same-net BGA power/GND clusters and
    // balls bordering a 1-ball empty depleted ring inside a BGA stay detected, while any pad
    // whose component already reaches >= 5 main-legal via sites exits immediately.
    static constexpr double kViaPocketMarginUm = 10000.0;
    static constexpr double kViaPocketAreaUm2 = 40.0e6;
    static constexpr int kMainViaEscapeLimit = 5;
    std::vector<uint32_t> seen(layer_cells_, 0);
    uint32_t gen = 0;
    detail::QueryScratch qs;

    for (std::size_t ni = 0; ni < b_.nets.size(); ++ni) {
        if (deadline_expired()) return;
        const int net = static_cast<int>(ni);
        const NetPlan& p = plans_[ni];
        if (!p.routable || p.via < 0) continue;
        const double vreach = via_exact_reach(p.via_dia, p.via_drill, p.c);
        std::vector<uint8_t> pad_done(b_.nets[ni].pads.size(), 0);

        for (std::size_t k = 0; k < b_.nets[ni].pads.size(); ++k) {
            if (deadline_expired()) return;
            if (pad_done[k]) continue;
            std::vector<std::pair<int, int>> pocket;
            double w = p.w;
            if (!find_boxed_pad_pocket(qs, net, k, /*allow_exact_via=*/false, kMainViaEscapeLimit, vreach,
                                       kViaPocketMarginUm, kViaPocketAreaUm2, seen, gen, pocket, w))
                continue;

            const int layer = b_.pads[b_.nets[ni].pads[k]].copper.front().layer;
            for (const auto& [px, py] : pocket) {
                const int32_t bl = exact_via_blocker_at(qs, center(px, py), p.via_dia, p.via_drill, p.c, vreach);
                if (bl != kFree && bl != net) continue;
                const std::size_t c = static_cast<std::size_t>(py) * nx_ + px;
                bool main_ok = !no_via_[c];
                for (int l = 0; main_ok && l < nl_; ++l) main_ok = static_ok(net, l, px, py, disk_of(p.via_disk));
                if (main_ok) continue;  // main's padded disk already permits this via site
                boxed_via_cells_.push_back(c);
            }
            // Mark any other same-net pad on this layer inside the same pocket so multi-ball
            // BGA clusters are only flooded once.
            for (std::size_t j = k + 1; j < b_.nets[ni].pads.size(); ++j) {
                if (pad_done[j] || p.off(j)) continue;
                const Pad& op = b_.pads[b_.nets[ni].pads[j]];
                if (op.copper.size() != 1 || op.copper.front().layer != layer) continue;
                const Box obb = op.copper.front().shape.bbox();
                const int ox0 = std::max(0, to_cx(obb.x0)), ox1 = std::min(nx_ - 1, to_cx(obb.x1));
                const int oy0 = std::max(0, to_cy(obb.y0)), oy1 = std::min(ny_ - 1, to_cy(obb.y1));
                for (int y = oy0; y <= oy1 && !pad_done[j]; ++y)
                    for (int x = ox0; x <= ox1; ++x)
                        if (seen[static_cast<std::size_t>(y) * nx_ + x] == gen &&
                            point_in_shape(center(x, y), op.copper.front().shape)) {
                            pad_done[j] = 1;
                            break;
                        }
            }
        }
    }
    std::sort(boxed_via_cells_.begin(), boxed_via_cells_.end());
    boxed_via_cells_.erase(std::unique(boxed_via_cells_.begin(), boxed_via_cells_.end()), boxed_via_cells_.end());
    for (std::size_t c : boxed_via_cells_) no_via_[c] = 0;
}

void GridRouter::mark_fine_pitch_via_sites() {
    fine_pitch_via_cells_.clear();
    // Only multi-layer boards (4+ layers) have inner routing layers for dense fine-pitch breakout
    // vias; 2-layer boards stay on main's padded via disk to avoid back-side congestion.
    if (nl_ < 4) return;

    static constexpr std::size_t kFinePitchMinPads = 8;
    // Compact fine-pitch SMD packages (<= 0.8 mm BGAs, WLCSPs, QFNs, TSOPs; pad length <= 1.3 mm);
    // excludes 1.27 mm SOICs/edge-connector fingers and long gull-wing PQFP leads (> 1.4 mm) that
    // already have open pad-tip escape space on F.Cu.
    static constexpr double kFinePitchMaxCenterUm = 850.0;
    static constexpr double kFinePitchMaxPadSpanUm = 1300.0;
    const double pass = w_def_ + 2.0 * (c_def_ + sx_);

    RouteMap<std::string, std::size_t> part_smd_count;
    for (std::size_t pi = 0; pi < b_.pads.size(); ++pi) {
        if (pad_place_[pi] != PadPlace::OnBoard) continue;
        const Pad& pad = b_.pads[pi];
        if (!pad.ref.empty() && pad.copper.size() == 1 && pad.copper.front().layer >= 0) ++part_smd_count[pad.ref];
    }
    // Footprints already given an ordered via fanout by the escape planner keep their dedicated
    // escape corridors rather than unlocking ad-hoc exact-static via sites around their pads.
    for (const Escape& e : escapes_) {
        if (e.dia <= 0.0 || e.net < 0 || e.k < 0) continue;
        const std::size_t ni = static_cast<std::size_t>(e.net);
        const std::size_t k = static_cast<std::size_t>(e.k);
        if (ni < b_.nets.size() && k < b_.nets[ni].pads.size())
            part_smd_count.erase(b_.pads[static_cast<std::size_t>(b_.nets[ni].pads[k])].ref);
    }

    struct ViaSpec {
        double dia = 0.0, drill = 0.0, clr = 0.0, vreach = 0.0;
        int via_disk = -1;
        std::vector<uint8_t> cand;
    };
    std::vector<ViaSpec> specs;
    auto spec_index_for = [&](const NetPlan& p) -> int {
        for (std::size_t i = 0; i < specs.size(); ++i)
            if (specs[i].dia == p.via_dia && specs[i].drill == p.via_drill && specs[i].clr == p.c &&
                specs[i].via_disk == p.via_disk)
                return static_cast<int>(i);
        specs.push_back({p.via_dia, p.via_drill, p.c, via_exact_reach(p.via_dia, p.via_drill, p.c), p.via_disk,
                         std::vector<uint8_t>(layer_cells_, 0)});
        return static_cast<int>(specs.size() - 1);
    };

    detail::QueryScratch qs;
    for (std::size_t ni = 0; ni < b_.nets.size(); ++ni) {
        if (deadline_expired()) return;
        const int net = static_cast<int>(ni);
        const NetPlan& p = plans_[ni];
        if (!p.routable || p.via < 0 || !p.via_padded) continue;
        const double halo = p.via_dia * 0.5 + p.c + sx_ + 2.0 * g_;
        int spec_idx = -1;

        for (std::size_t k = 0; k < b_.nets[ni].pads.size(); ++k) {
            if (p.off(k)) continue;
            const Pad& pad = b_.pads[static_cast<std::size_t>(b_.nets[ni].pads[k])];
            if (pad.copper.size() != 1) continue;
            const auto& cs = pad.copper.front();
            if (cs.layer < 0) continue;
            if (policy_.net_layers_active && !policy_.is_layer_allowed(net, cs.layer)) continue;
            auto it_cnt = part_smd_count.find(pad.ref);
            if (it_cnt == part_smd_count.end() || it_cnt->second < kFinePitchMinPads) continue;

            const Box bb = cs.shape.bbox();
            if (std::max(bb.x1 - bb.x0, bb.y1 - bb.y0) > kFinePitchMaxPadSpanUm) continue;
            const Vec2 pmid{0.5 * (bb.x0 + bb.x1), 0.5 * (bb.y0 + bb.y1)};
            bool is_fine = false;
            index_.query(bb.inflated(pass + 1.0), qs, [&](int i) -> bool {
                const StaticItem& it = items_[static_cast<std::size_t>(i)];
                if (it.kind != StaticItem::Kind::Pad || it.net == net) return true;
                if (it.layer >= 0 && it.layer != cs.layer) return true;
                const Box ibb = it.shape.bbox();
                const Vec2 imid{0.5 * (ibb.x0 + ibb.x1), 0.5 * (ibb.y0 + ibb.y1)};
                if (norm(pmid - imid) <= kFinePitchMaxCenterUm &&
                    dist_shape_shape(cs.shape, it.shape) < pass - 1e-6) {
                    is_fine = true;
                    return false;
                }
                return true;
            });
            if (!is_fine) continue;

            if (spec_idx < 0) spec_idx = spec_index_for(p);
            std::vector<uint8_t>& cand = specs[static_cast<std::size_t>(spec_idx)].cand;
            const Box hb = bb.inflated(halo);
            const int x0 = std::max(0, to_cx(hb.x0)), x1 = std::min(nx_ - 1, to_cx(hb.x1));
            const int y0 = std::max(0, to_cy(hb.y0)), y1 = std::min(ny_ - 1, to_cy(hb.y1));
            for (int y = y0; y <= y1; ++y) {
                const std::size_t row = static_cast<std::size_t>(y) * nx_;
                for (int x = x0; x <= x1; ++x) cand[row + static_cast<std::size_t>(x)] = 1;
            }
        }
    }

    for (const ViaSpec& sp : specs) {
        const DiskSpans& vdisk = disk_of(sp.via_disk);
        for (int y = 0; y < ny_; ++y) {
            if (has_deadline_ && (y & 63) == 0 && deadline_expired()) return;
            const std::size_t row = static_cast<std::size_t>(y) * nx_;
            for (int x = 0; x < nx_; ++x) {
                const std::size_t c = row + static_cast<std::size_t>(x);
                if (!sp.cand[c]) continue;
                const int32_t bl = exact_via_blocker_at(qs, center(x, y), sp.dia, sp.drill, sp.clr, sp.vreach);
                if (bl == kBlocked) continue;
                if (bl >= 0 && (!plans_[static_cast<std::size_t>(bl)].routable ||
                                plans_[static_cast<std::size_t>(bl)].via < 0))
                    continue;
                bool main_ok = !no_via_[c];
                for (int l = 0; main_ok && l < nl_; ++l) main_ok = static_ok(bl, l, x, y, vdisk);
                if (main_ok) continue;  // main's padded disk already permits this via site
                fine_pitch_via_cells_.push_back(c);
            }
        }
    }

    std::sort(fine_pitch_via_cells_.begin(), fine_pitch_via_cells_.end());
    fine_pitch_via_cells_.erase(std::unique(fine_pitch_via_cells_.begin(), fine_pitch_via_cells_.end()),
                                fine_pitch_via_cells_.end());
    if (!boxed_via_cells_.empty() && !fine_pitch_via_cells_.empty()) {
        std::vector<std::size_t> filtered;
        filtered.reserve(fine_pitch_via_cells_.size());
        std::set_difference(fine_pitch_via_cells_.begin(), fine_pitch_via_cells_.end(), boxed_via_cells_.begin(),
                            boxed_via_cells_.end(), std::back_inserter(filtered));
        fine_pitch_via_cells_.swap(filtered);
    }
    for (std::size_t c : fine_pitch_via_cells_) no_via_[c] = 0;
}

void GridRouter::compute_reach() {
    double stamp = 0;
    double max_c = 0, max_w = 0, max_dv = 0, max_dr = 0;
    int disk = 0;
    exact_max_qhw_ = 0;
    exact_max_qhw_c_ = 0;
    exact_max_qvd_ = 0;
    exact_max_qvd_c_ = 0;
    exact_max_qdr_ = 0;
    exact_has_qdr_ = false;
    for (const auto& p : plans_) {
        if (!p.routable) continue;
        stamp = std::max({stamp, p.stamp_r, p.via_stamp_r, p.stamp_r_neck});
        max_c = std::max(max_c, p.c);
        max_w = std::max(max_w, p.w);
        max_dv = std::max(max_dv, p.via_dia);
        max_dr = std::max(max_dr, p.via_drill);
        disk = std::max({disk, disk_reach(p.track_disk), disk_reach(p.via_disk), disk_reach(p.neck_disk)});
        const double qhw_max = std::max(p.w, w_def_) * 0.5;
        const double qvd = p.via_dia * 0.5;
        const double qdr = p.via_drill * 0.5;
        exact_max_qhw_ = std::max(exact_max_qhw_, qhw_max);
        exact_max_qhw_c_ = std::max(exact_max_qhw_c_, qhw_max + p.c);
        exact_max_qvd_ = std::max(exact_max_qvd_, qvd);
        exact_max_qvd_c_ = std::max(exact_max_qvd_c_, qvd + p.c);
        if (p.via_drill > 0.0) {
            exact_has_qdr_ = true;
            exact_max_qdr_ = std::max(exact_max_qdr_, qdr);
        }
        if (partial_vias_active_) {
            for (const auto& pv : p.partial_vias) {
                stamp = std::max(stamp, pv.stamp_r);
                max_dv = std::max(max_dv, pv.diameter);
                max_dr = std::max(max_dr, pv.drill);
                disk = std::max(disk, disk_reach(pv.via_disk));
                exact_max_qvd_ = std::max(exact_max_qvd_, pv.diameter * 0.5);
                exact_max_qvd_c_ = std::max(exact_max_qvd_c_, pv.diameter * 0.5 + p.c);
                if (pv.drill > 0.0) {
                    exact_has_qdr_ = true;
                    exact_max_qdr_ = std::max(exact_max_qdr_, pv.drill * 0.5);
                }
            }
        }
    }
    // Keep base exact_reach_cells_ tight (from single-net clearances only) so high-voltage
    // pairwise rules do not inflate every low-voltage or same-domain net's occupancy scan.
    base_max_pair_c_ = max_c;
    const double max_sep = std::max({
        max_w + max_c,
        max_dv + max_c,
        max_dr > 0 ? max_dr * 0.5 + std::max(max_w, max_dv) * 0.5 + opt_.hole_clearance_um : 0.0,
        max_dr > 0 ? max_dr + std::max(opt_.hole_gap(false), policy_.custom_hole_bound) : 0.0,
    });
    // The grid bounds the reach, and the bound keeps the sums below int's limit.
    const int grid_span = std::max(nx_, ny_);
    exact_reach_cells_ = std::min(detail::ceil_to_cell((max_sep + 2 * m_) / g_), grid_span) + 2;
    reach_cells_ = std::max(std::min(detail::ceil_to_cell((stamp + 3 * m_) / g_), grid_span) + disk + 2, exact_reach_cells_);

    // Build per-net wide-peer lists for any pair whose clearance exceeds base_max_pair_c_.
    const std::size_t n_nets = plans_.size();
    wide_peers_.assign(n_nets, {});
    has_wide_peer_.assign(n_nets, 0);
    net_has_wide_netless_.assign(n_nets, 0);
    static_net_box_.clear();
    static_items_by_net_.clear();
    wide_netless_static_items_.clear();
    if (policy_.keep_away_hard_active || policy_.dru_active) {
        const double pair_margin = std::max(rm_, opt_.clearance_margin_um);
        bool any_wide_pair = false;
        bool any_wide_netless = false;
        for (std::size_t ni = 0; ni < n_nets; ++ni) {
            const int a = static_cast<int>(ni);
            if (policy_.dru_active && policy_.dru && a < policy_.nn) {
                const int dna = policy_.board_to_dru_net[ni];
                if (policy_.dru->pair_clearance_upper_bound_um(dna, -1) + opt_.clearance_margin_um >
                    base_max_pair_c_ + 1e-6) {
                    net_has_wide_netless_[ni] = 1;
                    any_wide_netless = true;
                }
            }
            for (std::size_t oi = ni + 1; oi < n_nets; ++oi) {
                const int o = static_cast<int>(oi);
                if (policy_.pair_clearance_upper_bound(a, o) + pair_margin > base_max_pair_c_ + 1e-6) {
                    wide_peers_[ni].push_back(o);
                    wide_peers_[oi].push_back(a);
                    has_wide_peer_[ni] = 1;
                    has_wide_peer_[oi] = 1;
                    any_wide_pair = true;
                }
            }
        }
        if (any_wide_pair || any_wide_netless) {
            static_net_box_.assign(n_nets, Box{});
            static_items_by_net_.assign(n_nets, {});
            for (std::size_t i = 0; i < items_.size(); ++i) {
                const StaticItem& it = items_[i];
                if (it.kind != StaticItem::Kind::Pad && it.kind != StaticItem::Kind::FixedCopper) continue;
                if (it.net >= 0 && static_cast<std::size_t>(it.net) < n_nets) {
                    if (has_wide_peer_[static_cast<std::size_t>(it.net)]) {
                        static_items_by_net_[static_cast<std::size_t>(it.net)].push_back(static_cast<int>(i));
                        static_net_box_[static_cast<std::size_t>(it.net)].add(index_.box(static_cast<int>(i)));
                    }
                } else if (any_wide_netless) {
                    wide_netless_static_items_.push_back(static_cast<int>(i));
                }
            }
        }
    }
}

void GridRouter::allocate_edge_cache() {
    int32_t slots = 0;
    for (std::size_t i = 0; i < static_cell_.size(); ++i)
        if (static_cell_[i] & kStaticNear) edge_slot_[i] = slots++;
    edge_val_ = detail::PageVec<std::atomic<int32_t>>(static_cast<std::size_t>(slots) * 8, paged<std::atomic<int32_t>>("edge_val"));
    for (std::size_t k = 0; k < static_cast<std::size_t>(slots) * 8; ++k) edge_val_[k].store(kUnknown, std::memory_order_relaxed);
}

void GridRouter::ClassTable::init(std::size_t size, detail::PagePool& pool, const char* index, const char* values) {
    size_ = size;
    alloc_ = {&pool, values};
    slots_ = detail::PageVec<Slot>(size / kBlock + (size % kBlock != 0), detail::PageAllocator<Slot>{&pool, index});
}

auto GridRouter::ClassTable::publish(const Slot& slot, std::size_t start) const -> Block* {
    auto fresh = std::make_unique<Block>(std::min(kBlock, size_ - start), alloc_);
    for (auto& v : *fresh) v.store(kUnknown, std::memory_order_relaxed);
    Block* existing = nullptr;
    if (slot.block.compare_exchange_strong(existing, fresh.get(), std::memory_order_acq_rel, std::memory_order_acquire))
        return fresh.release();
    return existing;
}

// The phase profile multiplies capacity by sizeof(Value) after workers stop.
std::size_t GridRouter::ClassTable::capacity() const {
    std::size_t bytes = slots_.capacity() * sizeof(Slot);
    for (const auto& slot : slots_)
        if (const auto* block = slot.block.load(std::memory_order_relaxed))
            bytes += sizeof(Block) + block->capacity() * sizeof(Value);
    return bytes / sizeof(Value);
}

void GridRouter::build_class_tests() {
#ifdef KR_PERSISTENT_RT
    init_ray_tiles();
#endif
    // Plan item 10: the classes whose static tests are remembered. A net is in one when the
    // search takes it through the general loop: a padded disk, or a neck-down zone. Called
    // after build_terminals, which is what finds the nets that neck down.
    exact_classes_.clear();
    disk_classes_.clear();
    class_slot_ = detail::PageVec<ClassSlots>(paged<ClassSlots>("class_slot"));
    auto exact_class = [&](double w, double c) {
        for (std::size_t k = 0; k < exact_classes_.size(); ++k)
            if (exact_classes_[k].w == w && exact_classes_[k].c == c) return static_cast<int>(k);
        exact_classes_.emplace_back();
        exact_classes_.back().w = w;
        exact_classes_.back().c = c;
        return static_cast<int>(exact_classes_.size() - 1);
    };
    auto disk_class = [&](int disk_id) {
        for (std::size_t k = 0; k < disk_classes_.size(); ++k)
            if (disk_classes_[k].disk_id == disk_id) return static_cast<int>(k);
        disk_classes_.emplace_back();
        disk_classes_.back().disk_id = disk_id;
        return static_cast<int>(disk_classes_.size() - 1);
    };
    for (auto& p : plans_) {
        p.exact_class = p.neck_exact_class = p.disk_class = p.neck_disk_class = -1;
        p.near_thr = std::numeric_limits<double>::infinity();
        if (!p.routable) continue;
        const bool padded = !disk_single(p.track_disk);
        if (!padded && !p.has_neck) continue;
        p.exact_class = exact_class(p.w, p.c);
        if (padded) p.disk_class = disk_class(p.track_disk);
        if (p.has_neck) {
            p.neck_exact_class = exact_class(w_def_, p.c);
            if (!disk_single(p.neck_disk)) p.neck_disk_class = disk_class(p.neck_disk);
        }
        const double e = std::max({(p.w - w_def_) / 2 + (p.c - c_def_), p.has_neck ? p.c - c_def_ : 0.0, 0.0});
        p.near_thr = e + 2 * m_ + 1e-6;
    }
    // The last full row of either disk reaches at least e + m/2 from the edge.
    // The nearest center on that row can also be m away along the edge.
    // m^2 + (r - m/2)^2 < r^2 requires r > 5m/4. See the proof in docs/ARCHITECTURE.md.
    free_skip_ = min_static_r_ >= 1.25 * m_ + 1e-3;
    if (!exact_classes_.empty()) {
        class_slot_.resize(class_words(static_cell_.size()));
        int32_t n = 0;
        std::size_t start = 0;
        for (auto& word : class_slot_) {
            word.first = n;
            const auto count = std::min(kClassWordBits, static_cell_.size() - start);
            for (std::size_t bit = 0; bit < count; ++bit)
                if (static_cell_[start + bit] & (kStaticNear | kStaticNearWide)) word.near_mask |= uint32_t{1} << bit;
            n += std::popcount(word.near_mask);
            start += count;
        }
        for (auto& ec : exact_classes_)
            ec.val.init(static_cast<std::size_t>(n) * 8, pages_, "class_edge", "class_edge_values");
    }
    for (auto& dc : disk_classes_)
        dc.val.init(static_cell_.size(), pages_, "class_disk", "class_disk_values");
}

void GridRouter::stamp_no_via(const Shape& s, double r, ViaClass* mask_class, int owner) {
    Box bb = s.bbox().inflated(r);
    int x0 = std::max(0, to_cx(bb.x0) - 1), x1 = std::min(nx_ - 1, to_cx(bb.x1) + 1);
    int y0 = std::max(0, to_cy(bb.y0) - 1), y1 = std::min(ny_ - 1, to_cy(bb.y1) + 1);
    const CopperStamp stamp(opt_.raster_audit, x0, y0, x1, y1, center(x0, y0), g_, s, r);
    for (int y = y0; y <= y1; ++y)
        for (int x = x0; x <= x1; ++x) {
            const bool clear = dist_point_shape(center(x, y), s) >= r;
            if (!stamp.blocked(x, y, !clear)) continue;
            const std::size_t cell = static_cast<std::size_t>(y) * nx_ + x;
            if (!mask_class) {
                no_via_[cell] = 1;
            } else if (owner < 0) {
                mask_class->sites[cell] = ViaClass::Site::MaskBlocked;
            } else if (mask_class->sites[cell] != ViaClass::Site::MaskBlocked) {
                auto [it, inserted] = mask_class->mask_owners.emplace(cell, owner);
                if (!inserted && it->second != owner) mask_class->sites[cell] = ViaClass::Site::MaskBlocked;
            }
        }
}

void GridRouter::build_via_classes() {
    via_classes_.clear();
    std::size_t layer_cells = static_cast<std::size_t>(nx_) * ny_;
    std::vector<uint8_t> free2d(layer_cells, 1);
    for (int l = 0; l < nl_; ++l)
        for (std::size_t c = 0; c < layer_cells; ++c)
            if (cell_owner(static_cell_[l * layer_cells + c]) != kCellFree) free2d[c] = 0;
    std::vector<const StaticItem*> masks;
    std::vector<const StaticItem*> hole_items;
    const bool extra_h2h = extra_via_hole_check();
    for (const auto& it : items_) {
        if (it.kind == StaticItem::Kind::MaskKeepout || (it.rule_area && it.kind != StaticItem::Kind::WireKeepout))
            masks.push_back(&it);
        else if (extra_h2h && (it.kind == StaticItem::Kind::Pad || it.kind == StaticItem::Kind::FixedCopper) &&
                 (it.pad_hole || it.drill > 0.0))
            hole_items.push_back(&it);
    }
    const bool has_exact_vias = !boxed_via_cells_.empty() || !fine_pitch_via_cells_.empty();
    detail::QueryScratch qs;
    for (auto& p : plans_) {
        if (deadline_expired()) return;
        if (!p.routable || p.via < 0) continue;
        const double diameter = b_.vias[p.via].diameter;
        const double drill = b_.vias[p.via].drill;
        for (std::size_t k = 0; k < via_classes_.size(); ++k)
            if (via_classes_[k].disk_id == p.via_disk &&
                ((masks.empty() && !has_exact_vias) || via_classes_[k].diameter == diameter) &&
                ((hole_items.empty() && !has_exact_vias) || via_classes_[k].drill == drill) &&
                (!has_exact_vias || via_classes_[k].clearance == p.c))
                p.via_class = static_cast<int>(k);
        if (p.via_class >= 0) continue;
        ViaClass vc;
        vc.disk_id = p.via_disk;
        const DiskSpans& disk = disk_of(vc.disk_id);
        vc.r = disk.reach;
        vc.diameter = diameter;
        vc.drill = drill;
        vc.clearance = p.c;
        vc.exact_reach = via_exact_reach(diameter, drill, p.c);
        vc.sites.assign(layer_cells, ViaClass::Site::CheckStatic);
        // The emitted via is centred on this grid point. Measure its own radius
        // against each aperture, including the web required for an untented via.
        for (const StaticItem* mask : masks)
            stamp_no_via(mask->shape, diameter / 2 + std::max(mask->clearance, mask->mask_via_clearance), &vc, mask->net);
        if (drill > 0.0) {
            for (const StaticItem* hi : hole_items) {
                if (hi->drill > 0.0) {
                    const Shape center_pt = Shape::circle(hi->shape.a, 0.0);
                    stamp_no_via(center_pt, 0.5 * (drill + hi->drill) + opt_.hole_to_hole_um + 1e-6, &vc, -1);
                    stamp_no_via(center_pt, 0.5 * (drill + hi->drill) + opt_.hole_gap(false) + 1e-6, &vc, hi->net);
                }
                if (hi->pad_hole) {
                    stamp_no_via(hi->shape, 0.5 * drill + opt_.hole_gap(false) + 1e-6, &vc, hi->net);
                }
            }
        }
        for (int y = vc.r; y < ny_ - vc.r; ++y) {
            if (has_deadline_ && (y & 63) == 0 && deadline_expired()) return;
            for (int x = vc.r; x < nx_ - vc.r; ++x) {
                const std::size_t c = static_cast<std::size_t>(y) * nx_ + x;
                if (no_via_[c] || vc.sites[c] == ViaClass::Site::MaskBlocked || vc.mask_owners.count(c)) continue;
                bool ok = true;
                for (const auto& sp : disk.spans) {
                    const uint8_t* row = free2d.data() + static_cast<std::size_t>(y + sp.dy) * nx_;
                    for (int dx = sp.dx0; dx <= sp.dx1; ++dx)
                        if (!row[x + dx]) {
                            ok = false;
                            break;
                        }
                    if (!ok) break;
                }
                if (ok) vc.sites[c] = ViaClass::Site::Free;
            }
        }
        // Precompute exact static via legality at cells unlocked inside pockets of statically
        // boxed-in SMD pads and breakout halos of multi-layer fine-pitch SMD pads.
        auto populate_exact = [&](const std::vector<std::size_t>& cells) {
            for (std::size_t c : cells) {
                const int x = static_cast<int>(c % static_cast<std::size_t>(nx_));
                const int y = static_cast<int>(c / static_cast<std::size_t>(nx_));
                vc.sites[c] = ViaClass::Site::ExactStatic;
                vc.exact_owners[c] = exact_via_blocker_at(qs, center(x, y), vc.diameter, vc.drill, vc.clearance, vc.exact_reach);
            }
        };
        populate_exact(boxed_via_cells_);
        populate_exact(fine_pitch_via_cells_);
        p.via_class = static_cast<int>(via_classes_.size());
        via_classes_.push_back(std::move(vc));
    }
    if (partial_vias_active_) build_partial_via_tables();
}

void GridRouter::build_stamp_tables() {
    track_stamp_classes_.clear();
    via_stamp_classes_.clear();
    const double mc = m_ / g_;
    RouteMap<uint64_t, int> track_by_r;
    auto get_track = [&](double rs) {
        const uint64_t key = detail::double_bits(rs);
        if (auto it = track_by_r.find(key); it != track_by_r.end()) return it->second;
        TrackStampClass tc = make_track_stamp_class(rs, mc, 0.0, nx_, ny_);
        for (std::size_t k = 0; k < track_stamp_classes_.size(); ++k)
            if (track_stamp_classes_[k] == tc) {
                track_by_r.emplace(key, static_cast<int>(k));
                return static_cast<int>(k);
            }
        const int id = static_cast<int>(track_stamp_classes_.size());
        track_stamp_classes_.push_back(std::move(tc));
        track_by_r.emplace(key, id);
        return id;
    };
    RouteMap<uint64_t, int> via_by_r;
    auto get_via = [&](double vr) {
        const uint64_t key = detail::double_bits(vr);
        if (auto it = via_by_r.find(key); it != via_by_r.end()) return it->second;
        ViaStampClass vc = make_via_stamp_class(vr, mc, 0.0, nx_, ny_);
        for (std::size_t k = 0; k < via_stamp_classes_.size(); ++k)
            if (via_stamp_classes_[k] == vc) {
                via_by_r.emplace(key, static_cast<int>(k));
                return static_cast<int>(k);
            }
        const int id = static_cast<int>(via_stamp_classes_.size());
        via_stamp_classes_.push_back(std::move(vc));
        via_by_r.emplace(key, id);
        return id;
    };
    for (auto& p : plans_) {
        if (!p.routable) continue;
        // Plan item 40: forward and reverse conflict checks confirm padded-disk rim hits against
        // exact routed copper geometry, so count_m_ only needs the +m segment margin (no +2m bloat).
        p.track_stamp_class = get_track(p.stamp_r / g_);
        p.neck_stamp_class = get_track(p.stamp_r_neck / g_);
        if (p.via >= 0) p.via_stamp_class = get_via(p.via_stamp_r / g_);
    }
    if (partial_vias_active_) build_partial_via_stamps();
}

void GridRouter::build_terminals(RouteResult& res) {
    const bool named_obstacles = std::any_of(b_.keepouts.begin(), b_.keepouts.end(),
                                             [](const Keepout& ko) { return !ko.name.empty(); });
    Ctx& cx = ctx_[0];
    for (std::size_t ni = 0; ni < b_.nets.size(); ++ni) {
        if (deadline_expired()) return;
        NetPlan& p = plans_[ni];
        const Net& net = b_.nets[ni];
        // Plan item 36: said for every net the run would have routed, also one left with
        // fewer than two pads on the board.
        if (!p.not_selected && (p.routable || p.off_board_conns > 0))
            for (std::size_t k = 0; k < net.pads.size(); ++k) {
                if (!p.off(k)) continue;
                const Pad& pad = b_.pads[static_cast<std::size_t>(net.pads[k])];
                note(res, "pad " + pad.ref + "-" + pad.pin + " (net " + net.name + ") is " +
                              pad_place_text(pad_place_[static_cast<std::size_t>(net.pads[k])]) +
                              "; not routed, not counted");
            }
        if (!p.routable) continue;
        p.terms.assign(net.pads.size(), {});
        p.neck_pad.assign(net.pads.size(), 0);
        p.tht_bridges.clear();
        const bool want_tht_bridges =
            nl_ >= 2 && nl_ <= 32 && !partial_vias_active_ && !p.fanout &&
            (opt_.minimize_vias || (board_has_hybrid_pad_cluster_ && p.is_mixed_smd_pth));
        for (std::size_t k = 0; k < net.pads.size(); ++k) {
            if (p.off(k)) continue;  // no terminal: nothing is routed to it
            const Pad& pad = b_.pads[net.pads[k]];
            std::vector<int>& out = p.terms[k];
            RouteMap<std::size_t, uint32_t> pad_layer_cells;
            auto collect = [&](double width) {
                out.clear();
                pad_layer_cells.clear();
                for (int l = 0; l < nl_; ++l) {
                    if (policy_.net_layers_active && !policy_.is_layer_allowed(static_cast<int>(ni), l)) continue;
                    const double lw = width > 0.0 ? width : net_layer_width(static_cast<int>(ni), l, false);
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
                            bool strict_inside = false;
                            for (const auto& cs : pad.copper) {
                                if (cs.layer != -1 && cs.layer != l) continue;
                                // A cap can reach a notch wall even when its center misses
                                // copper. Tangency alone does not connect a KiCad track.
                                const double gap = dist_point_shape(c, cs.shape);
                                if (gap == 0.0) {
                                    inside = true;
                                    strict_inside = true;
                                    break;
                                }
                                if (gap < lw * 0.5 - kZeroGap && in_pad_notch(c, cs.shape)) {
                                    inside = true;
                                }
                            }
                            if (!inside) continue;
                            if (!exact_ok(cx, static_cast<int>(ni), l, c, c, lw)) continue;
                            out.push_back(static_cast<int>(idx(l, x, y)));
                            if (want_tht_bridges && strict_inside && l < 32) {
                                pad_layer_cells[static_cast<std::size_t>(y) * static_cast<std::size_t>(nx_) +
                                                static_cast<std::size_t>(x)] |= (1u << l);
                            }
                        }
                }
            };
            collect(policy_.dru_active ? -1.0 : p.w);
            // Never below the net's own rule floor (RuleFloor) or --no-neckdown-classes: neck-down is only a way in.
            if (out.empty() && !policy_.is_neckdown_forbidden(static_cast<int>(ni)) && opt_.neckdown_um > 0 &&
                p.w > w_def_ + 1e-9 && net.min_width <= w_def_ + 1e-9) {
                collect(w_def_);
                if (!out.empty()) {
                    p.neck_pad[k] = 1;
                    p.has_neck = true;
                }
            }
            if (want_tht_bridges) {
                for (const auto& [cell2d, lmask] : pad_layer_cells) {
                    if (std::popcount(lmask) >= 2) p.tht_bridges[cell2d] |= lmask;
                }
            }
            for (auto& e : escapes_)
                if (e.net == static_cast<int>(ni) && e.k == static_cast<int>(k)) {
                    if (out.empty() && !policy_.is_neckdown_forbidden(static_cast<int>(ni)) &&
                        e.width < p.w - 1e-9 && opt_.neckdown_um > 0 && net.min_width <= w_def_ + 1e-9) {
                        p.neck_pad[k] = 1;
                        p.has_neck = true;
                    }
                    add_escape_terms(cx, e, p, out);
                }
            if (out.empty()) {
                std::string blk;
                if (policy_.net_layers_active) {
                    if (policy_.allowed_layers(static_cast<int>(ni)) == 0) {
                        blk = "allowed-layer restrictions exclude all copper layers";
                    } else {
                        bool touches_allowed = false;
                        for (const auto& cs : pad.copper) {
                            if (cs.layer < 0 || policy_.is_layer_allowed(static_cast<int>(ni), cs.layer)) {
                                touches_allowed = true;
                                break;
                            }
                        }
                        if (!touches_allowed) blk = "layer restriction (pad has no copper on allowed layers)";
                    }
                }
                if (blk.empty() && named_obstacles)
                    blk = terminal_blocker(cx, static_cast<int>(ni), pad, p.neck_pad[k] ? w_def_ : p.w);
                if (!blk.empty()) {
                    if (p.term_blocker.empty()) p.term_blocker.resize(net.pads.size());
                    p.term_blocker[k] = blk;
                    note(res, "pad " + pad.ref + "-" + pad.pin + " (net " + net.name +
                                  ") has no legal grid terminal; obstructed by " + blk);
                } else {
                    note(res, "pad " + pad.ref + "-" + pad.pin + " (net " + net.name +
                                  ") has no legal grid terminal; try a finer --grid-um");
                }
            }
        }
        add_existing_terms(cx, static_cast<int>(ni));
        add_pad_overlap_groups(static_cast<int>(ni));
    }
}

void GridRouter::add_pad_overlap_groups(int net) {
    NetPlan& p = plans_[static_cast<std::size_t>(net)];
    if (!p.routable || p.fanout || policy_.is_kelvin_net(net) || policy_.is_sense_tap_net(net)) return;
    const Net& bn = b_.nets[static_cast<std::size_t>(net)];
    const std::size_t np = bn.pads.size();
    if (np < 2 || p.terms.size() != np) return;
    // Fast pre-check: unless --minimize-vias is active, only merge hybrid SMD+PTH pad clusters
    // (such as reversible dual SMD+THT footprints) so pure-SMD/pure-THT default routes stay identical.
    if (!opt_.minimize_vias && !p.is_mixed_smd_pth) return;

    std::vector<Box> pad_bb(np);
    std::vector<uint8_t> pad_multi(np, 0);
    std::vector<uint8_t> pad_single(np, 0);
    for (std::size_t k = 0; k < np; ++k) {
        if (p.off(k)) continue;
        const Pad& pad = b_.pads[static_cast<std::size_t>(bn.pads[k])];
        int lcnt = 0;
        uint32_t lmask = 0;
        for (const auto& cs : pad.copper) {
            pad_bb[k].add(cs.shape.bbox());
            if (cs.layer < 0) lcnt = nl_;
            else if (cs.layer < 32 && !(lmask & (1u << cs.layer))) {
                lmask |= 1u << cs.layer;
                ++lcnt;
            }
        }
        if (lcnt >= 2) pad_multi[k] = 1;
        else if (lcnt == 1) pad_single[k] = 1;
    }

    std::vector<int> parent(np);
    std::iota(parent.begin(), parent.end(), 0);
    auto find = [&](int a) {
        while (parent[static_cast<std::size_t>(a)] != a)
            a = parent[static_cast<std::size_t>(a)] = parent[static_cast<std::size_t>(parent[static_cast<std::size_t>(a)])];
        return a;
    };
    auto unite = [&](int a, int b) {
        a = find(a);
        b = find(b);
        if (a != b) parent[static_cast<std::size_t>(std::max(a, b))] = std::min(a, b);
    };
    const bool had_groups = p.group.size() == np;
    if (had_groups) {
        for (std::size_t k = 0; k < np; ++k)
            if (!p.off(k) && p.group[k] >= 0) unite(static_cast<int>(k), p.rep[k]);
    }

    bool any_pad_touch = false;
    for (std::size_t a = 0; a < np; ++a) {
        if (p.off(a) || pad_bb[a].empty()) continue;
        const Pad& pa = b_.pads[static_cast<std::size_t>(bn.pads[a])];
        for (std::size_t b = a + 1; b < np; ++b) {
            if (p.off(b) || pad_bb[b].empty()) continue;
            if (find(static_cast<int>(a)) == find(static_cast<int>(b))) continue;
            if (pad_bb[a].x1 + kZeroGap < pad_bb[b].x0 || pad_bb[b].x1 + kZeroGap < pad_bb[a].x0 ||
                pad_bb[a].y1 + kZeroGap < pad_bb[b].y0 || pad_bb[b].y1 + kZeroGap < pad_bb[a].y0)
                continue;
            const Pad& pb = b_.pads[static_cast<std::size_t>(bn.pads[b])];
            bool touches = false;
            for (const auto& ca : pa.copper) {
                for (const auto& cb : pb.copper) {
                    if (ca.layer >= 0 && cb.layer >= 0 && ca.layer != cb.layer) continue;
                    if (shapes_connect(ca.shape, cb.shape)) {
                        touches = true;
                        break;
                    }
                }
                if (touches) break;
            }
            if (touches) {
                unite(static_cast<int>(a), static_cast<int>(b));
                any_pad_touch = true;
            }
        }
    }
    if (!any_pad_touch) return;

    std::vector<std::vector<std::size_t>> comps(np);
    for (std::size_t k = 0; k < np; ++k) {
        if (!p.off(k)) comps[static_cast<std::size_t>(find(static_cast<int>(k)))].push_back(k);
    }

    bool any_merge = false;
    for (const auto& comp : comps) {
        if (comp.size() < 2) continue;
        bool has_m = false, has_s = false;
        bool already_one_group = had_groups && p.group[comp[0]] >= 0;
        for (std::size_t k : comp) {
            if (pad_multi[k]) has_m = true;
            if (pad_single[k]) has_s = true;
            if (!had_groups || p.group[k] != p.group[comp[0]]) already_one_group = false;
        }
        if (already_one_group) continue;
        if (!opt_.minimize_vias && !(has_m && has_s)) continue;
        any_merge = true;
    }
    if (!any_merge) return;

    if (!had_groups) {
        p.group.assign(np, -1);
        p.rep.resize(np);
        for (std::size_t k = 0; k < np; ++k) p.rep[k] = static_cast<int>(k);
    }
    int next_g = 0;
    for (int g : p.group) next_g = std::max(next_g, g + 1);

    for (const auto& comp : comps) {
        if (comp.size() < 2) continue;
        bool has_m = false, has_s = false;
        bool already_one_group = had_groups && p.group[comp[0]] >= 0;
        for (std::size_t k : comp) {
            if (pad_multi[k]) has_m = true;
            if (pad_single[k]) has_s = true;
            if (!had_groups || p.group[k] != p.group[comp[0]]) already_one_group = false;
        }
        if (already_one_group) continue;
        if (!opt_.minimize_vias && !(has_m && has_s)) continue;
        const int rep_k = static_cast<int>(comp.front());
        const int gid = next_g++;
        std::vector<int>& out = p.terms[static_cast<std::size_t>(rep_k)];
        std::set<int> have(out.begin(), out.end());
        for (std::size_t k : comp) {
            p.group[k] = gid;
            p.rep[k] = rep_k;
            if (static_cast<int>(k) == rep_k) continue;
            for (int nd : p.terms[k]) {
                if (have.insert(nd).second) out.push_back(nd);
            }
        }
    }
    states_[static_cast<std::size_t>(net)].routed = routed_count(net, {});
}

std::string GridRouter::terminal_blocker(Ctx& cx, int net, const Pad& pad, double width) const {
    const NetPlan& p = plans_[net];
    const double w = width > 0 ? width : p.w;
    const double reach = std::max({p.c + sx_, opt_.edge_clearance_um, c_def_ + sx_, max_item_clearance_}) + w / 2 + 2 * g_;
    std::set<std::string> names;
    auto check_point = [&](int layer, Vec2 pt) {
        Box qq{pt.x - reach, pt.y - reach, pt.x + reach, pt.y + reach};
        index_.query(qq, cx.qs, [&](int i) {
            const StaticItem& it = items_[i];
            if (it.name.empty()) return;
            if (it.layer >= 0 && it.layer != layer) return;
            if (it.kind == StaticItem::Kind::ViaKeepout) return;
            if (it.kind == StaticItem::Kind::MaskKeepout && it.net == net) return;
            if (it.kind != StaticItem::Kind::Keepout && it.kind != StaticItem::Kind::WireKeepout &&
                it.kind != StaticItem::Kind::MaskKeepout)
                return;
            const double need = (it.rule_area || it.kind == StaticItem::Kind::MaskKeepout) ? it.clearance + w / 2 : p.c + sx_ + w / 2;
            const Box& ib = index_.box(i);
            if (ib.x1 < pt.x - need || ib.x0 > pt.x + need || ib.y1 < pt.y - need || ib.y0 > pt.y + need) return;
            if (segment_closer_than(pt, pt, it.shape, need - 1e-6)) names.insert(it.name);
        });
    };
    for (int l = 0; l < nl_; ++l) {
        Box bb;
        for (const auto& cs : pad.copper)
            if (cs.layer == -1 || cs.layer == l) bb.add(cs.shape.bbox());
        if (bb.empty()) continue;
        int tested = 0;
        int x0 = std::max(0, to_cx(bb.x0)), x1 = std::min(nx_ - 1, to_cx(bb.x1));
        int y0 = std::max(0, to_cy(bb.y0)), y1 = std::min(ny_ - 1, to_cy(bb.y1));
        for (int y = y0; y <= y1; ++y)
            for (int x = x0; x <= x1; ++x) {
                Vec2 pt = center(x, y);
                bool inside = false;
                for (const auto& cs : pad.copper)
                    if ((cs.layer == -1 || cs.layer == l) && point_in_shape(pt, cs.shape)) inside = true;
                if (!inside) continue;
                ++tested;
                check_point(l, pt);
            }
        if (tested == 0) check_point(l, pad.pos);
    }
    std::string joined;
    for (const auto& nm : names) {
        if (!joined.empty()) joined += ", ";
        joined += nm;
    }
    return joined;
}

void GridRouter::build_dir_steps() {
    const float k = static_cast<float>(nl_ > 1 ? opt_.layer_direction_cost : 0.0);
    // Soft penalty for signal routing across inner split-plane layers (P0-3): signals strongly
    // prefer outer routing layers, using split-plane layers only for short congested escapes.
    constexpr float kSoftSplitPlanePenalty = 2.0f;
    dir_step_.assign(static_cast<std::size_t>(nl_), {});
    for (int l = 0; l < nl_; ++l) {
        const float split_pen =
            (static_cast<std::size_t>(l) < soft_plane_layer_.size() && soft_plane_layer_[static_cast<std::size_t>(l)])
                ? kSoftSplitPlanePenalty
                : 0.0f;
        const float lscale = policy_.layer_cost_active ? static_cast<float>(policy_.layer_cost_scale[static_cast<std::size_t>(l)])
                                                       : 1.0f;
        for (int d = 0; d < 8; ++d) {
            float len = (d & 1) ? static_cast<float>(kSqrt2) : 1.0f;
            bool horizontal = kDy[d] == 0, vertical = kDx[d] == 0;
            bool against = (l % 2 == 0) ? vertical : horizontal;
            float pen = (d & 1) ? k / 2 : (against ? k : 0.0f);
            dir_step_[static_cast<std::size_t>(l)][static_cast<std::size_t>(d)] = len * (1.0f + pen + split_pen) * lscale;
        }
    }
}

void GridRouter::build_coarse() {
    cf_ = 0;
    const std::size_t min_cells =
        (opt_.global_route && opt_.global_min_cells > 0) ? opt_.global_min_cells : kCorridorMinCells;
    if (static_cast<std::size_t>(nx_) * ny_ < min_cells) return;
    cf_ = std::max(3, static_cast<int>(std::lround(1000.0 / g_)));
    div_cf_ = detail::FastDiv(static_cast<uint32_t>(cf_));
    cnx_ = (nx_ + cf_ - 1) / cf_;
    cny_ = (ny_ + cf_ - 1) / cf_;
    cfree_.assign(static_cast<std::size_t>(nl_) * cnx_ * cny_, 0);
    for (int l = 0; l < nl_; ++l)
        for (int y = 0; y < ny_; ++y) {
            if (has_deadline_ && (y & 63) == 0 && deadline_expired()) return;
            for (int x = 0; x < nx_; ++x) {
                const uint32_t sc = static_cell_[idx(l, x, y)];
                if (cell_owner(sc) == kCellFree && !(sc & kStaticWireBlock))
                    ++cfree_[(static_cast<std::size_t>(l) * cny_ + y / cf_) * cnx_ + x / cf_];
            }
        }
}

void GridRouter::build_global_graph() {
    global_nodes_ = 0;
    global_expansions_ = 0;
    global_seconds_ = 0.0;
    global_on_ = false;
    global_graph_ = {};
    global_router_ = {};
    // A replica (plan item 13) runs units of the second chance and of repair only, which never
    // consult the global routes: it keeps the option (the coarse grid's size follows it) and
    // skips the graph.
    if (spec_master_) return;
    if (policy_.active && !opt_.bus_corridors && opt_.guide_polylines.empty()) return;
    if (!opt_.global_route || cf_ == 0 || cnx_ <= 0 || cny_ <= 0 || nl_ <= 0) return;

    const auto t0 = std::chrono::steady_clock::now();
    const double track_pitch = std::max(1.0, w_def_ + c_def_);
    double via_pitch = track_pitch;
    if (!b_.vias.empty()) {
        double best = 1e300;
        for (const auto& v : b_.vias) {
            const double vp = std::max(v.diameter + c_def_, v.drill > 0 ? v.drill + opt_.hole_gap(false) : 0.0);
            if (vp > 0 && vp < best) best = vp;
        }
        if (best < 1e299) via_pitch = best;
    }

    detail::GlobalGraph gg;
    gg.nl = nl_;
    gg.nx = cnx_;
    gg.ny = cny_;
    gg.cell_step_x = cf_;
    gg.cell_step_y = cf_;
    gg.child_nx = nx_;
    gg.child_ny = ny_;
    gg.cell_um = static_cast<double>(cf_) * g_;
    gg.via_cost = std::max(1.0f, static_cast<float>(via_cost_ / static_cast<double>(cf_)));
    gg.layer_h_cost.assign(static_cast<std::size_t>(nl_), 1.0f);
    gg.layer_v_cost.assign(static_cast<std::size_t>(nl_), 1.0f);
    if (nl_ > 1) {
        const float dir_pen = opt_.layer_direction_cost > 0.0 ? static_cast<float>(opt_.layer_direction_cost) : 0.05f;
        for (int l = 0; l < nl_; ++l) {
            const float split_pen =
                (static_cast<std::size_t>(l) < soft_plane_layer_.size() && soft_plane_layer_[static_cast<std::size_t>(l)])
                    ? 2.0f
                    : 0.0f;
            if ((l & 1) == 0) {
                gg.layer_h_cost[static_cast<std::size_t>(l)] = 1.0f + split_pen;
                gg.layer_v_cost[static_cast<std::size_t>(l)] = 1.0f + dir_pen + split_pen;
            } else {
                gg.layer_h_cost[static_cast<std::size_t>(l)] = 1.0f + dir_pen + split_pen;
                gg.layer_v_cost[static_cast<std::size_t>(l)] = 1.0f + split_pen;
            }
        }
    }

    const std::size_t n = gg.node_count();
    const std::size_t p = gg.plane_cells();
    gg.cap_x.assign(n, -1.0f);
    gg.cap_y.assign(n, -1.0f);
    gg.cap_v.assign(p, 0.0f);

    for (int l = 0; l < nl_; ++l) {
        const std::size_t lbase = static_cast<std::size_t>(l) * layer_cells_;
        for (int Y = 0; Y < cny_; ++Y) {
            const int y0 = Y * cf_;
            const int y1 = std::min(ny_ - 1, (Y + 1) * cf_ - 1);
            for (int X = 0; X + 1 < cnx_; ++X) {
                const int xl = (X + 1) * cf_ - 1;
                const int xr = xl + 1;
                if (xr >= nx_) continue;
                auto is_free = [&](int y) {
                    const std::size_t row = lbase + static_cast<std::size_t>(y) * nx_;
                    const uint32_t scl = static_cell_[row + xl], scr = static_cell_[row + xr];
                    return cell_owner(scl) == kCellFree && !(scl & kStaticWireBlock) &&
                           cell_owner(scr) == kCellFree && !(scr & kStaticWireBlock);
                };
                auto is_solid = [&](int y) {
                    const std::size_t row = lbase + static_cast<std::size_t>(y) * nx_;
                    const uint32_t scl = static_cell_[row + xl], scr = static_cell_[row + xr];
                    return cell_owner(scl) == kCellBlocked || (scl & kStaticWireBlock) ||
                           cell_owner(scr) == kCellBlocked || (scr & kStaticWireBlock);
                };
                bool any_free = false, all_solid = true;
                double cap = 0.0;
                int y = y0;
                while (y <= y1) {
                    if (!is_free(y)) {
                        if (!is_solid(y)) all_solid = false;
                        ++y;
                        continue;
                    }
                    any_free = true;
                    all_solid = false;
                    const int rs = y;
                    while (y <= y1 && is_free(y)) ++y;
                    const int re = y - 1;
                    const int run_len = re - rs + 1;
                    const bool lo_open = (rs == y0 && y0 > 0 && is_free(y0 - 1));
                    const bool hi_open = (re == y1 && y1 + 1 < ny_ && is_free(y1 + 1));
                    if (!lo_open && !hi_open)
                        cap += 1.0 + std::floor(std::max(0.0, static_cast<double>(run_len - 1) * g_) / track_pitch);
                    else
                        cap += static_cast<double>(run_len) * g_ / track_pitch;
                }
                gg.cap_x[gg.nidx(l, X, Y)] = any_free ? static_cast<float>(cap) : (all_solid ? -1.0f : 0.0f);
            }
        }
        for (int Y = 0; Y + 1 < cny_; ++Y) {
            const int yb = (Y + 1) * cf_ - 1;
            const int yt = yb + 1;
            if (yt >= ny_) continue;
            const std::size_t row_b = lbase + static_cast<std::size_t>(yb) * nx_;
            const std::size_t row_t = lbase + static_cast<std::size_t>(yt) * nx_;
            for (int X = 0; X < cnx_; ++X) {
                const int x0 = X * cf_;
                const int x1 = std::min(nx_ - 1, (X + 1) * cf_ - 1);
                auto is_free = [&](int x) {
                    const uint32_t scb = static_cell_[row_b + x], sct = static_cell_[row_t + x];
                    return cell_owner(scb) == kCellFree && !(scb & kStaticWireBlock) &&
                           cell_owner(sct) == kCellFree && !(sct & kStaticWireBlock);
                };
                auto is_solid = [&](int x) {
                    const uint32_t scb = static_cell_[row_b + x], sct = static_cell_[row_t + x];
                    return cell_owner(scb) == kCellBlocked || (scb & kStaticWireBlock) ||
                           cell_owner(sct) == kCellBlocked || (sct & kStaticWireBlock);
                };
                bool any_free = false, all_solid = true;
                double cap = 0.0;
                int x = x0;
                while (x <= x1) {
                    if (!is_free(x)) {
                        if (!is_solid(x)) all_solid = false;
                        ++x;
                        continue;
                    }
                    any_free = true;
                    all_solid = false;
                    const int rs = x;
                    while (x <= x1 && is_free(x)) ++x;
                    const int re = x - 1;
                    const int run_len = re - rs + 1;
                    const bool lo_open = (rs == x0 && x0 > 0 && is_free(x0 - 1));
                    const bool hi_open = (re == x1 && x1 + 1 < nx_ && is_free(x1 + 1));
                    if (!lo_open && !hi_open)
                        cap += 1.0 + std::floor(std::max(0.0, static_cast<double>(run_len - 1) * g_) / track_pitch);
                    else
                        cap += static_cast<double>(run_len) * g_ / track_pitch;
                }
                gg.cap_y[gg.nidx(l, X, Y)] = any_free ? static_cast<float>(cap) : (all_solid ? -1.0f : 0.0f);
            }
        }
    }

    int vc_def = -1;
    for (std::size_t k = 0; k < via_classes_.size(); ++k)
        if (vc_def < 0 || via_classes_[k].r < via_classes_[static_cast<std::size_t>(vc_def)].r)
            vc_def = static_cast<int>(k);
    const double area_per_via = std::max(1.0, (via_pitch / g_) * (via_pitch / g_));
    for (int Y = 0; Y < cny_; ++Y) {
        const int y0 = Y * cf_;
        const int y1 = std::min(ny_ - 1, (Y + 1) * cf_ - 1);
        for (int X = 0; X < cnx_; ++X) {
            const int x0 = X * cf_;
            const int x1 = std::min(nx_ - 1, (X + 1) * cf_ - 1);
            int free_via = 0;
            for (int y = y0; y <= y1; ++y) {
                const std::size_t row = static_cast<std::size_t>(y) * nx_;
                for (int x = x0; x <= x1; ++x) {
                    const std::size_t c = row + x;
                    if (no_via_[c]) continue;
                    if (vc_def >= 0) {
                        if (via_classes_[static_cast<std::size_t>(vc_def)].sites[c] == ViaClass::Site::Free) ++free_via;
                    } else {
                        bool ok = true;
                        for (int l = 0; l < nl_; ++l)
                            if (cell_owner(static_cell_[static_cast<std::size_t>(l) * layer_cells_ + c]) != kCellFree) {
                                ok = false;
                                break;
                            }
                        if (ok) ++free_via;
                    }
                }
            }
            gg.cap_v[gg.cidx(X, Y)] =
                free_via > 0 ? std::max(1.0f, static_cast<float>(static_cast<double>(free_via) / area_per_via)) : 0.0f;
        }
    }

    global_graph_ = std::move(gg);
    global_nodes_ = static_cast<long long>(global_graph_.node_count());
    global_router_.init(global_graph_);
    global_seconds_ += std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
}

void GridRouter::build_heuristic() {
    hsx_ = (nx_ + (1 << kHeurShift) - 1) >> kHeurShift;
    hsy_ = (ny_ + (1 << kHeurShift) - 1) >> kHeurShift;
    const std::size_t ns = static_cast<std::size_t>(nl_) * hsx_ * hsy_;
    const std::size_t ns2d = static_cast<std::size_t>(hsx_) * hsy_;
    h_stat_kind_.assign(ns, 0);
    h_stat_via_.assign(ns2d, 0);
    for (int l = 0; l < nl_; ++l) {
        const std::size_t lbase = static_cast<std::size_t>(l) * layer_cells_;
        const std::size_t sbase = static_cast<std::size_t>(l) * hsy_ * hsx_;
        for (int y = 0; y < ny_; ++y) {
            if (has_deadline_ && (y & 63) == 0 && deadline_expired()) return;
            const int Y = y >> kHeurShift;
            const std::size_t row = lbase + static_cast<std::size_t>(y) * nx_;
            const std::size_t srow = sbase + static_cast<std::size_t>(Y) * hsx_;
            for (int x = 0; x < nx_; ++x) {
                const uint32_t sc = static_cell_[row + x];
                if (sc & kStaticWireBlock) continue;
                const uint32_t own = cell_owner(sc);
                if (own == kCellBlocked) continue;
                uint8_t& dst = h_stat_kind_[srow + (x >> kHeurShift)];
                if (own == kCellFree) dst = 1;
                else if (dst == 0) dst = 2;
            }
        }
    }
    for (int y = 0; y < ny_; ++y) {
        const int Y = y >> kHeurShift;
        const std::size_t row = static_cast<std::size_t>(y) * nx_;
        const std::size_t srow = static_cast<std::size_t>(Y) * hsx_;
        for (int x = 0; x < nx_; ++x)
            if (!no_via_[row + x]) h_stat_via_[srow + (x >> kHeurShift)] = 1;
    }
}

ClearanceStorageStats GridRouter::clearance_storage_stats() const {
    ClearanceStorageStats s;
    s.disk_classes = clearance_disks_.size();
    for (const auto& d : clearance_disks_) s.disk_spans += d.spans.size();
    s.disk_bytes = s.disk_spans * sizeof(RowSpan);
    s.track_stamp_classes = track_stamp_classes_.size();
    for (const auto& tc : track_stamp_classes_)
        for (const auto& r : tc.rows) s.track_stamp_rows += r.size();
    s.track_stamp_bytes = s.track_stamp_rows * sizeof(StampRow);
    s.via_stamp_classes = via_stamp_classes_.size();
    for (const auto& vc : via_stamp_classes_) s.via_stamp_rows += vc.rows.size();
    s.via_stamp_bytes = s.via_stamp_rows * sizeof(StampRow);
    return s;
}

bool GridRouter::prepare_for_test(RouteResult& res) { return prepare(res); }

bool GridRouter::probe_spread_history(RouteResult& res, const std::vector<std::pair<int, std::vector<int>>>& found,
                                      float step, std::vector<float>& hist_out) {
    if (!prepare(res)) return false;
    spread_history(found, step);
    hist_out.assign(hist_.begin(), hist_.end());
    return true;
}

namespace {

bool partial_kind_span_ok(ViaKind kind, LayerSpan sp, int nl, int max_micro_step) {
    if (nl < 2 || !sp.valid(nl) || sp.from >= sp.to) return false;
    switch (kind) {
        case ViaKind::Through: return sp.is_full_through(nl);
        case ViaKind::Blind: return sp.touches_outer(nl) && !sp.is_full_through(nl);
        case ViaKind::Buried: return !sp.touches_outer(nl);
        case ViaKind::Micro: return sp.layer_step() <= std::max(1, max_micro_step);
    }
    return false;
}

bool partial_backdrill_ok(const ViaPadstack& vp, LayerSpan raw, int nl, bool allowed) {
    if (vp.backdrill_from < 0 && vp.backdrill_to < 0) return true;
    if (vp.backdrill_from < 0 || vp.backdrill_to < 0 || !allowed) return false;
    const LayerSpan bd = normalize_span(vp.backdrill_from, vp.backdrill_to);
    if (!bd.valid(nl) || !raw.valid(nl) || bd.from < raw.from || bd.to > raw.to) return false;
    if (bd.from != raw.from && bd.to != raw.to) return false;
    if (bd.from == raw.from && bd.to == raw.to) return false;
    return true;
}

void partial_micro_limits(const Board& b, int net, LayerSpan sa, LayerSpan sb,
                          bool& allow_stack, int& max_stack, double& min_stagger) {
    const int nl = static_cast<int>(b.layers.size());
    const std::string nc =
        (net >= 0 && static_cast<std::size_t>(net) < b.nets.size())
            ? b.nets[static_cast<std::size_t>(net)].class_name
            : std::string{};
    const DrillPairRule* ra = match_drill_pair(b.via_span_rules, ViaKind::Micro, sa, nc, nl);
    const DrillPairRule* rb = match_drill_pair(b.via_span_rules, ViaKind::Micro, sb, nc, nl);
    allow_stack = b.via_span_rules.allow_stacked_microvias;
    max_stack = b.via_span_rules.max_stacked_microvias;
    min_stagger = b.via_span_rules.min_stagger_um;
    for (const DrillPairRule* r : {ra, rb}) {
        if (!r) continue;
        allow_stack = allow_stack && r->allow_stacked;
        max_stack = std::min(max_stack, r->max_stacked_microvias);
        min_stagger = std::max(min_stagger, r->min_stagger_um);
    }
}

}  // namespace

void GridRouter::build_partial_via_tables() {
    partial_statics_.clear();
    const LayerSpan all_layers{0, std::max(0, nl_ - 1)};
    auto layer_to_span = [&](int layer) {
        return layer < 0 ? all_layers : LayerSpan{layer, layer};
    };

    // Build span-aware static obstacle index mirroring verify.cpp::build_span_static_items().
    for (std::size_t pi = 0; pi < b_.pads.size(); ++pi) {
        const Pad& pad = b_.pads[pi];
        std::vector<bool> on(static_cast<std::size_t>(std::max(0, nl_)), false);
        for (const auto& c : pad.copper) {
            if (c.layer == -1) std::fill(on.begin(), on.end(), true);
            else if (c.layer >= 0 && c.layer < nl_) on[static_cast<std::size_t>(c.layer)] = true;
        }
        int cnt = 0;
        for (bool v : on) cnt += v ? 1 : 0;
        for (const auto& c : pad.copper) {
            SpanStaticItem it;
            it.kind = StaticItem::Kind::Pad;
            it.span = layer_to_span(c.layer);
            it.net = pad.net;
            it.clearance = detail::net_clearance(b_, pad.net, opt_);
            it.multilayer = cnt > 1 || b_.forbid_via_in_pad;
            it.shape = c.shape;
            it.pad_index = static_cast<int>(pi);
            partial_statics_.push_back(std::move(it));
        }
    }
    for (const auto& pad : b_.pad_clearances) {
        SpanStaticItem it;
        it.kind = StaticItem::Kind::Pad;
        it.net = pad.net;
        it.pad_floor = pad.floor + opt_.clearance_margin_um;
        it.clearance = std::max(it.pad_floor, detail::net_clearance(b_, pad.net, opt_));
        for (const auto& copper : pad.copper) {
            it.span = layer_to_span(copper.layer);
            it.shape = copper.shape;
            partial_statics_.push_back(it);
        }
        it.span = all_layers;
        it.multilayer = it.pad_hole = true;
        it.clearance = std::max(it.clearance, detail::pad_hole_clearance(pad, opt_));
        for (const auto& hole : pad.holes) {
            it.shape = hole;
            partial_statics_.push_back(it);
        }
    }
    for (const auto& ko : b_.keepouts) {
        if (ko.kind == Keepout::Kind::Mask && ko.claimable) continue;
        SpanStaticItem it;
        detail::set_keepout(it, ko, b_, opt_);
        it.span = layer_to_span(ko.layer);
        partial_statics_.push_back(std::move(it));
    }
    for (const auto& w : b_.fixed_wires) {
        for (std::size_t i = 0; i < w.pts.size(); ++i) {
            if (i + 1 == w.pts.size() && w.pts.size() > 1) break;
            const Vec2 a = w.pts[i], c = w.pts.size() > 1 ? w.pts[i + 1] : w.pts[i];
            SpanStaticItem it;
            it.kind = StaticItem::Kind::FixedCopper;
            it.span = layer_to_span(w.layer);
            it.net = w.net;
            it.clearance = detail::net_clearance(b_, w.net, opt_);
            it.shape = Shape::capsule(a, c, w.width / 2.0);
            partial_statics_.push_back(std::move(it));
        }
    }
    for (const auto& v : b_.fixed_vias) {
        if (v.padstack < 0 || static_cast<std::size_t>(v.padstack) >= b_.vias.size()) continue;
        const ViaPadstack& vp = b_.vias[static_cast<std::size_t>(v.padstack)];
        const LayerSpan fspan = resolve_via_span(b_, v);
        const ViaKind fkind = resolve_via_kind(b_, v);
        SpanStaticItem it;
        it.kind = StaticItem::Kind::FixedCopper;
        it.span = fspan;
        it.net = v.net;
        it.clearance = detail::net_clearance(b_, v.net, opt_);
        it.multilayer = true;
        it.is_fixed_via = true;
        it.via_kind = fkind;
        it.fixed_via_drill = vp.drill;
        it.shape = Shape::circle(v.pos, vp.diameter / 2.0);
        partial_statics_.push_back(it);
        if (vp.drill > 0.0) {
            it.shape = Shape::circle(v.pos, vp.drill / 2.0);
            it.clearance = opt_.hole_clearance_um;
            it.drill = vp.drill;
            partial_statics_.push_back(it);
        }
    }
    for (const auto& poly : b_.boundaries)
        for (std::size_t i = 0; i < poly.size(); ++i) {
            SpanStaticItem it;
            it.kind = StaticItem::Kind::Edge;
            it.span = all_layers;
            it.net = -1;
            it.clearance = opt_.edge_clearance_um;
            it.shape = Shape::capsule(poly[i], poly[(i + 1) % poly.size()], 0.0);
            partial_statics_.push_back(std::move(it));
        }
    for (const auto& cutout : b_.cutouts) {
        SpanStaticItem it;
        it.kind = StaticItem::Kind::Edge;
        it.span = all_layers;
        it.net = -1;
        it.clearance = opt_.edge_clearance_um;
        it.shape = cutout;
        partial_statics_.push_back(std::move(it));
    }
    std::vector<Box> sboxes;
    sboxes.reserve(partial_statics_.size());
    for (const auto& s : partial_statics_) sboxes.push_back(s.shape.bbox());
    partial_sidx_.build(sboxes, 2000);

    // Helper to intern clearance disks cleanly for partial vias.
    auto intern_disk = [&](double r) -> int {
        if (r <= 0.0) return 0;
        DiskSpans ds = make_disk_spans(r, g_, nx_, ny_);
        for (std::size_t k = 0; k < clearance_disks_.size(); ++k)
            if (clearance_disks_[k] == ds) return static_cast<int>(k);
        const int id = static_cast<int>(clearance_disks_.size());
        clearance_disks_.push_back(std::move(ds));
        return id;
    };

    auto kind_cost_mult = [&](ViaKind k) -> float {
        switch (k) {
            case ViaKind::Micro: return static_cast<float>(std::max(0.1, opt_.microvia_cost_mult));
            case ViaKind::Blind: return static_cast<float>(std::max(0.1, opt_.blind_via_cost_mult));
            case ViaKind::Buried: return static_cast<float>(std::max(0.1, opt_.buried_via_cost_mult));
            case ViaKind::Through: return 1.0f;
        }
        return 1.0f;
    };

    const ViaSpanRules& rules = b_.via_span_rules;
    const double extra_stagger = [&]() {
        double ms = rules.min_stagger_um;
        for (const auto& dp : rules.drill_pairs) ms = std::max(ms, dp.min_stagger_um);
        return ms;
    }();

    for (std::size_t ni = 0; ni < b_.nets.size(); ++ni) {
        NetPlan& p = plans_[ni];
        p.partial_vias.clear();
        p.partial_transitions.clear();
        p.partial_pair_cands.clear();
        if (!p.routable) continue;
        const std::string& net_class = b_.nets[ni].class_name;
        double max_stamp_r = p.via_stamp_r;

        for (std::size_t ps = 0; ps < b_.vias.size(); ++ps) {
            const ViaPadstack& vp = b_.vias[ps];
            // Round-2 #4: require positive finite diameter AND explicit positive drill in partial-via
            // mode so router, verify_routes(), validate_via_span_rules(), and make_kicad_via() agree.
            if (vp.diameter <= 0.0 || !std::isfinite(vp.diameter) || vp.drill <= 0.0 || !std::isfinite(vp.drill))
                continue;
            const LayerSpan raw = resolve_via_span(vp, nl_);
            if (vp.kind == ViaKind::Through && !raw.is_full_through(nl_)) continue;
            // Restrict full-span through-vias (including backdrilled through-vias) to the net's own
            // assigned padstack (`p.via`) so a net cannot silently borrow another class's smaller via.
            const bool has_backdrill = vp.backdrill_from >= 0 || vp.backdrill_to >= 0;
            if (vp.kind == ViaKind::Through && raw.is_full_through(nl_) && static_cast<int>(ps) != p.via)
                continue;
            const DrillPairRule* matched = match_drill_pair(rules, vp.kind, raw, net_class, nl_);
            const int max_micro_step = matched ? std::max(1, matched->max_microvia_span) : 1;
            if (!partial_kind_span_ok(vp.kind, raw, nl_, max_micro_step)) continue;
            if (rules.enforce_drill_pairs && !matched) continue;
            if (matched) {
                if (matched->min_diameter_um > 0.0 && vp.diameter < matched->min_diameter_um - 1e-3) continue;
                if (matched->min_drill_um > 0.0 && vp.drill < matched->min_drill_um - 1e-3) continue;
            }
            const bool bd_allowed = rules.backdrill_allowed || (matched && matched->backdrill_allowed);
            if (!partial_backdrill_ok(vp, raw, nl_, bd_allowed)) continue;
            const LayerSpan eff = effective_via_span(vp, nl_);
            if (!eff.valid(nl_) || eff.from >= eff.to) continue;

            PartialViaInfo pv;
            pv.padstack = static_cast<int>(ps);
            pv.kind = vp.kind;
            pv.raw_span = raw;
            pv.eff_span = eff;
            if (has_backdrill) pv.backdrill_span = normalize_span(vp.backdrill_from, vp.backdrill_to);
            pv.diameter = vp.diameter;
            pv.drill = vp.drill;
            pv.plugged_or_capped = vp.plugged_or_capped;
            // Round-2 #6: keep track-occupancy `pv.stamp_r` strictly to track-relevant copper/hole
            // clearances (never inflated by `hole_to_hole_um`); via-vs-via drill-to-drill spacing is
            // checked in the via-specific spatial-block index.
            const double track_reach =
                std::max(vp.diameter * 0.5 + p.c, vp.drill * 0.5 + opt_.hole_clearance_um);
            pv.stamp_r = track_reach + w_def_ * 0.5;
            const double rho = track_reach - c_def_ - w_def_ * 0.5;
            pv.via_disk = rho > 1e-9 ? intern_disk(rho + 2.0 * m_) : 0;
            pv.padded = rho > 1e-9;
            pv.via_spacing = std::max(vp.diameter, vp.drill + opt_.hole_to_hole_um);
            pv.exact_reach = std::max(via_exact_reach(vp.diameter, vp.drill, p.c), extra_stagger + 1.0);
            pv.cost_mult = kind_cost_mult(vp.kind);
            max_stamp_r = std::max(max_stamp_r, pv.stamp_r);
            p.partial_vias.push_back(pv);
        }
        p.via_stamp_r = max_stamp_r;

        // Build atomic transitions: all single vias first, then all legal concentric stacked
        // micro-via chains up to `max_stacked_microvias` (Round-2 #9 & #10: eliminates intermediate
        // track checks and prevents cheaper non-stackable blind vias from dominating legal stacks).
        for (std::size_t idx = 0; idx < p.partial_vias.size(); ++idx) {
            const PartialViaInfo& pv = p.partial_vias[idx];
            PartialTransition tr;
            tr.hops.push_back(static_cast<int>(idx));
            tr.union_raw_span = pv.raw_span;
            tr.union_eff_span = pv.eff_span;
            tr.cost_mult = pv.cost_mult;
            tr.max_diameter = pv.diameter;
            tr.max_drill = pv.drill;
            p.partial_transitions.push_back(std::move(tr));
        }

        if (rules.allow_stacked_microvias && rules.max_stacked_microvias >= 2) {
            std::vector<int> micro_idxs;
            for (std::size_t idx = 0; idx < p.partial_vias.size(); ++idx) {
                const PartialViaInfo& pv = p.partial_vias[idx];
                if (pv.kind != ViaKind::Micro) continue;
                const DrillPairRule* r = match_drill_pair(rules, ViaKind::Micro, pv.raw_span, net_class, nl_);
                if (r && (!r->allow_stacked || r->max_stacked_microvias < 2)) continue;
                micro_idxs.push_back(static_cast<int>(idx));
            }
            // DFS to enumerate monotonic stacked micro-via chains of length 2..max_stacked_microvias.
            std::vector<int> chain;
            auto dfs = [&](auto&& self, int cur_top_layer, int max_depth, float sum_cost, double max_d,
                           double max_dr) -> void {
                if (chain.size() >= 2) {
                    PartialTransition tr;
                    tr.hops = chain;
                    const PartialViaInfo& first = p.partial_vias[static_cast<std::size_t>(chain.front())];
                    const PartialViaInfo& last = p.partial_vias[static_cast<std::size_t>(chain.back())];
                    tr.union_raw_span = {first.raw_span.from, last.raw_span.to};
                    tr.union_eff_span = {first.eff_span.from, last.eff_span.to};
                    tr.cost_mult = sum_cost;
                    tr.max_diameter = max_d;
                    tr.max_drill = max_dr;
                    p.partial_transitions.push_back(std::move(tr));
                }
                if (static_cast<int>(chain.size()) >= max_depth) return;
                for (int mi : micro_idxs) {
                    const PartialViaInfo& pv = p.partial_vias[static_cast<std::size_t>(mi)];
                    if (pv.raw_span.from != cur_top_layer) continue;
                    const DrillPairRule* r = match_drill_pair(rules, ViaKind::Micro, pv.raw_span, net_class, nl_);
                    const int next_max = r ? std::min(max_depth, r->max_stacked_microvias) : max_depth;
                    if (static_cast<int>(chain.size()) + 1 > next_max) continue;
                    chain.push_back(mi);
                    self(self, pv.raw_span.to, next_max, sum_cost + pv.cost_mult, std::max(max_d, pv.diameter),
                         std::max(max_dr, pv.drill));
                    chain.pop_back();
                }
            };
            for (int mi : micro_idxs) {
                const PartialViaInfo& pv = p.partial_vias[static_cast<std::size_t>(mi)];
                const DrillPairRule* r = match_drill_pair(rules, ViaKind::Micro, pv.raw_span, net_class, nl_);
                const int dlim =
                    r ? std::min(rules.max_stacked_microvias, r->max_stacked_microvias) : rules.max_stacked_microvias;
                if (dlim < 2) continue;
                chain.clear();
                chain.push_back(mi);
                dfs(dfs, pv.raw_span.to, dlim, pv.cost_mult, pv.diameter, pv.drill);
            }
        }

        p.partial_pair_cands.assign(static_cast<std::size_t>(nl_) * static_cast<std::size_t>(nl_), {});
        for (int l0 = 0; l0 < nl_; ++l0) {
            for (int l1 = l0 + 1; l1 < nl_; ++l1) {
                auto& cands = p.partial_pair_cands[partial_pair_index(l0, l1)];
                for (std::size_t ti = 0; ti < p.partial_transitions.size(); ++ti) {
                    const PartialTransition& tr = p.partial_transitions[ti];
                    if (tr.hops.size() == 1) {
                        const PartialViaInfo& pv = p.partial_vias[static_cast<std::size_t>(tr.hops[0])];
                        if (pv.eff_span.from > l0 || pv.eff_span.to < l1) continue;
                        const DrillPairRule* matched = match_drill_pair(rules, pv.kind, pv.raw_span, net_class, nl_);
                        const int max_stub_l = (matched && matched->max_stub_layers >= 0) ? matched->max_stub_layers
                                                                                          : rules.max_stub_layers;
                        const double max_stub_u =
                            (matched && matched->max_stub_um >= 0.0) ? matched->max_stub_um : rules.max_stub_um;
                        const int stub_layers = std::max(l0 - pv.eff_span.from, pv.eff_span.to - l1);
                        if (max_stub_l >= 0 && stub_layers > max_stub_l) continue;
                        if (max_stub_u >= 0.0 && rules.dielectric_thickness_um > 0.0 &&
                            stub_layers * rules.dielectric_thickness_um > max_stub_u + 1e-3)
                            continue;
                    } else {
                        // Atomic micro-via stack matches exact outer endpoints (l0, l1).
                        if (tr.union_eff_span.from != l0 || tr.union_eff_span.to != l1) continue;
                    }
                    cands.push_back(static_cast<int>(ti));
                }
                std::sort(cands.begin(), cands.end(), [&](int ia, int ib) {
                    const PartialTransition& a = p.partial_transitions[static_cast<std::size_t>(ia)];
                    const PartialTransition& b = p.partial_transitions[static_cast<std::size_t>(ib)];
                    if (a.union_eff_span.layer_step() != b.union_eff_span.layer_step())
                        return a.union_eff_span.layer_step() < b.union_eff_span.layer_step();
                    if (a.cost_mult != b.cost_mult) return a.cost_mult < b.cost_mult;
                    if (a.hops.size() != b.hops.size()) return a.hops.size() < b.hops.size();
                    if (a.max_diameter != b.max_diameter) return a.max_diameter < b.max_diameter;
                    if (a.max_drill != b.max_drill) return a.max_drill < b.max_drill;
                    return a.hops < b.hops;
                });
            }
        }
    }
}

bool GridRouter::net_has_partial_via_candidate(int net) const {
    if (!opt_.allow_partial_vias || nl_ < 2 || b_.vias.empty()) return false;
    const Net& bn = b_.nets[static_cast<std::size_t>(net)];
    const ViaSpanRules& rules = b_.via_span_rules;
    for (std::size_t ps = 0; ps < b_.vias.size(); ++ps) {
        const ViaPadstack& vp = b_.vias[ps];
        if (vp.diameter <= 0.0 || !std::isfinite(vp.diameter) || vp.drill <= 0.0 || !std::isfinite(vp.drill))
            continue;
        const LayerSpan raw = resolve_via_span(vp, nl_);
        if (vp.kind == ViaKind::Through && !raw.is_full_through(nl_)) continue;
        if (vp.kind == ViaKind::Through && raw.is_full_through(nl_) && static_cast<int>(ps) != bn.via)
            continue;
        const DrillPairRule* matched = match_drill_pair(rules, vp.kind, raw, bn.class_name, nl_);
        const int max_micro_step = matched ? std::max(1, matched->max_microvia_span) : 1;
        if (!partial_kind_span_ok(vp.kind, raw, nl_, max_micro_step)) continue;
        if (rules.enforce_drill_pairs && !matched) continue;
        if (matched) {
            if (matched->min_diameter_um > 0.0 && vp.diameter < matched->min_diameter_um - 1e-3) continue;
            if (matched->min_drill_um > 0.0 && vp.drill < matched->min_drill_um - 1e-3) continue;
        }
        const bool bd_allowed = rules.backdrill_allowed || (matched && matched->backdrill_allowed);
        if (!partial_backdrill_ok(vp, raw, nl_, bd_allowed)) continue;
        const LayerSpan eff = effective_via_span(vp, nl_);
        if (eff.valid(nl_) && eff.from < eff.to) return true;
    }
    return false;
}

void GridRouter::build_partial_via_stamps() {
    const double mc = m_ / g_;
    auto intern_stamp = [&](double vr) -> int {
        ViaStampClass vc = make_via_stamp_class(vr, mc, 0.0, nx_, ny_);
        for (std::size_t k = 0; k < via_stamp_classes_.size(); ++k)
            if (via_stamp_classes_[k] == vc) return static_cast<int>(k);
        const int id = static_cast<int>(via_stamp_classes_.size());
        via_stamp_classes_.push_back(std::move(vc));
        return id;
    };
    for (auto& p : plans_) {
        if (!p.routable) continue;
        for (auto& pv : p.partial_vias) pv.stamp_class = intern_stamp(pv.stamp_r / g_);
    }
}

bool GridRouter::partial_via_static_ok(detail::QueryScratch& qs, int net, const PartialViaInfo& pv, Vec2 pos) const {
    if (!b_.boundaries.empty() && !b_.inside_outline(pos)) return false;
    if ((policy_.dru_active || policy_.keep_away_hard_active) &&
        !via_policy_static_ok(qs, net, pos, pv.diameter, pv.drill, pv.raw_span.from, pv.raw_span.to, pv.kind))
        return false;
    const NetPlan& p = plans_[static_cast<std::size_t>(net)];
    const double r_via = pv.diameter * 0.5;
    const double drill = pv.drill;
    const double drill_r = drill > 0.0 ? drill * 0.5 : 0.0;
    const double c_stat = p.c + sx_;
    const double align_tol = std::max(1e-3, b_.via_span_rules.stack_alignment_tol_um);
    const Box qq{pos.x - pv.exact_reach, pos.y - pv.exact_reach, pos.x + pv.exact_reach, pos.y + pv.exact_reach};
    bool ok = true;
    std::vector<LayerSpan> aligned_fixed_micros;
    partial_sidx_.query(qq, qs, [&](int si) -> bool {
        const SpanStaticItem& s = partial_statics_[static_cast<std::size_t>(si)];
        // Finding #7: check physical obstacles over `raw_span` (matching verify_routes(), where a
        // backdrilled via still has a physical drill hole across its full raw span).
        if (!spans_overlap(pv.raw_span, s.span)) return true;
        if (s.rule_area) {
            if (s.kind != StaticItem::Kind::WireKeepout &&
                dist_point_shape(pos, s.shape) < r_via + s.clearance - 1e-6)
                ok = false;
            return ok;
        }
        switch (s.kind) {
            case StaticItem::Kind::WireKeepout:
                return true;
            case StaticItem::Kind::Edge: {
                const double need = r_via + std::max(opt_.edge_clearance_um, kZeroGap) + 1e-6;
                if (dist_point_shape(pos, s.shape) <= need) {
                    ok = false;
                    return false;
                }
                return true;
            }
            case StaticItem::Kind::ViaKeepout: {
                const double need = r_via + std::max(c_stat, kZeroGap) + 1e-6;
                if (dist_point_shape(pos, s.shape) <= need) {
                    ok = false;
                    return false;
                }
                return true;
            }
            case StaticItem::Kind::Keepout: {
                const double need =
                    std::max(r_via + std::max(c_stat, kZeroGap), drill > 0.0 ? drill_r + opt_.hole_clearance_um : 0.0) +
                    1e-6;
                if (dist_point_shape(pos, s.shape) <= need) {
                    ok = false;
                    return false;
                }
                return true;
            }
            case StaticItem::Kind::MaskKeepout: {
                if (s.net == net && s.net >= 0) return true;
                const double need = r_via + std::max({s.clearance, s.mask_via_clearance, kZeroGap}) + 1e-6;
                if (dist_point_shape(pos, s.shape) <= need) {
                    ok = false;
                    return false;
                }
                return true;
            }
            case StaticItem::Kind::Pad:
            case StaticItem::Kind::FixedCopper: {
                if (s.is_fixed_via && s.net == net && pv.kind == ViaKind::Micro && s.via_kind == ViaKind::Micro &&
                    spans_adjacent(pv.raw_span, s.span)) {
                    if (s.drill > 0.0) return true;
                    bool allow_stack = true;
                    int max_stack = 2;
                    double min_stagger = 0.0;
                    partial_micro_limits(b_, net, pv.raw_span, s.span, allow_stack, max_stack, min_stagger);
                    const double dist = norm(pos - s.shape.a);
                    if (dist <= align_tol) {
                        if (!allow_stack || max_stack < 2) {
                            ok = false;
                            return false;
                        }
                        aligned_fixed_micros.push_back(s.span);
                    } else {
                        const detail::HoleSpacingScope scope{{pos, r_via}, {s.shape.a, s.shape.r},
                            std::max(pv.raw_span.from, s.span.from), std::min(pv.raw_span.to, s.span.to)};
                        const double drill_req = drill > 0.0 && s.fixed_via_drill > 0.0
                            ? (drill + s.fixed_via_drill) * 0.5 +
                                  scope.minimum(policy_, true, opt_.hole_gap(true), opt_.clearance_margin_um)
                            : 0.0;
                        const double req = std::max({min_stagger, r_via + s.shape.r, drill_req});
                        if (dist < req - 1e-3 + 1e-6) {
                            ok = false;
                            return false;
                        }
                    }
                    return true;
                }
                if (drill > 0.0 && s.drill > 0.0 &&
                    norm(pos - s.shape.a) <= (drill + s.drill) * 0.5 + opt_.hole_gap(s.net == net) + 1e-6) {
                    ok = false;
                    return false;
                }
                if (s.pad_hole && drill > 0.0 &&
                    dist_point_shape(pos, s.shape) <= drill_r + opt_.hole_gap(s.net == net) + 1e-6) {
                    ok = false;
                    return false;
                }
                if (s.net == net && s.net >= 0) {
                    // Round-2 #8: reject contact with same-net fixed copper / pads on layers
                    // removed by backdrilling so span validation never sees `backdrill_cuts_copper`.
                    if (pv.backdrill_span.well_formed() && spans_overlap(pv.backdrill_span, s.span) &&
                        dist_point_shape(pos, s.shape) <= r_via + 1e-3 + 1e-6) {
                        ok = false;
                        return false;
                    }
                    if (s.kind == StaticItem::Kind::Pad && s.pad_index >= 0 && b_.via_span_rules.via_in_pad.active()) {
                        const double d = dist_point_shape(pos, s.shape);
                        const bool hits = d < drill_r + 1e-3 + 1e-6 || (s.multilayer && d < r_via + 1e-3 + 1e-6);
                        if (hits) {
                            const ViaInPadDecision dec = evaluate_via_in_pad(
                                b_, b_.pads[static_cast<std::size_t>(s.pad_index)], net, s.multilayer,
                                pv.plugged_or_capped, b_.via_span_rules.via_in_pad);
                            if (!dec.allowed) {
                                ok = false;
                                return false;
                            }
                        }
                        return true;
                    }
                    if (s.multilayer && !s.is_fixed_via && dist_point_shape(pos, s.shape) <= r_via + 1e-3 + 1e-6) {
                        ok = false;
                        return false;
                    }
                    if (s.is_fixed_via && s.drill == 0.0 && dist_point_shape(pos, s.shape) <= r_via + 1e-3 + 1e-6) {
                        ok = false;
                        return false;
                    }
                    return true;
                }
                const double need_cu = r_via + std::max({c_stat, s.clearance, kZeroGap}) + 1e-6;
                const double need_h =
                    drill > 0.0 ? drill_r + std::max(opt_.hole_clearance_um, s.pad_floor) + 1e-6 : 0.0;
                if (dist_point_shape(pos, s.shape) <= std::max(need_cu, need_h)) {
                    ok = false;
                    return false;
                }
                return true;
            }
        }
        return true;
    });
    if (!ok) return false;
    // Finding #10: enforce connected stack chain depth against aligned fixed micro-vias
    // (including non-adjacent fixed links, e.g. fixed 0-1 + 1-2 blocking a new 2-3 micro-via).
    if (pv.kind == ViaKind::Micro && !aligned_fixed_micros.empty()) {
        std::vector<LayerSpan> all_fixed;
        for (const FixedVia& fv : b_.fixed_vias) {
            if (fv.net != net || resolve_via_kind(b_, fv) != ViaKind::Micro) continue;
            if (norm(pos - fv.pos) <= align_tol) all_fixed.push_back(resolve_via_span(b_, fv));
        }
        std::vector<LayerSpan> chain{pv.raw_span};
        std::vector<uint8_t> used(all_fixed.size(), 0);
        bool progress = true;
        while (progress) {
            progress = false;
            for (std::size_t i = 0; i < all_fixed.size(); ++i) {
                if (used[i]) continue;
                for (const LayerSpan& c : chain) {
                    if (spans_adjacent(c, all_fixed[i])) {
                        used[i] = 1;
                        chain.push_back(all_fixed[i]);
                        progress = true;
                        break;
                    }
                }
            }
        }
        if (chain.size() >= 2) {
            const std::string& nc = b_.nets[static_cast<std::size_t>(net)].class_name;
            bool allow_stack = b_.via_span_rules.allow_stacked_microvias;
            int max_stack = b_.via_span_rules.max_stacked_microvias;
            for (const LayerSpan& s : chain) {
                if (const DrillPairRule* r = match_drill_pair(b_.via_span_rules, ViaKind::Micro, s, nc, nl_)) {
                    allow_stack = allow_stack && r->allow_stacked;
                    max_stack = std::min(max_stack, r->max_stacked_microvias);
                }
            }
            if (!allow_stack || static_cast<int>(chain.size()) > max_stack) return false;
        }
    }
    return true;
}

int GridRouter::resolve_conn_via_padstack(int net, const Conn& c, std::size_t k, int l0, int l1) const {
    const NetPlan& p = plans_[static_cast<std::size_t>(net)];
    if (!partial_vias_active_) return p.via;
    if (c.via_padstacks.size() == c.nodes.size() && k < c.via_padstacks.size() && c.via_padstacks[k] >= 0)
        return c.via_padstacks[k];
    const auto& cands = p.partial_pair_cands[partial_pair_index(l0, l1)];
    if (cands.empty()) return p.via;
    int first_single = -1;
    if (k < c.nodes.size()) {
        const Vec2 pos = center(node_x(c.nodes[k]), node_y(c.nodes[k]));
        detail::QueryScratch qs;
        for (int ti : cands) {
            const PartialTransition& tr = p.partial_transitions[static_cast<std::size_t>(ti)];
            if (tr.hops.size() != 1) continue;
            const PartialViaInfo& pv = p.partial_vias[static_cast<std::size_t>(tr.hops[0])];
            if (first_single < 0) first_single = pv.padstack;
            if (partial_via_static_ok(qs, net, pv, pos)) return pv.padstack;
        }
    }
    return first_single >= 0 ? first_single : p.via;
}

const ViaStampClass* GridRouter::partial_via_stamp_for_conn(int net, const Conn& c, std::size_t k, int l0, int l1,
                                                            int& lo, int& hi) const {
    const NetPlan& p = plans_[static_cast<std::size_t>(net)];
    const int ps = resolve_conn_via_padstack(net, c, k, l0, l1);
    const int pvi = p.partial_via_idx(ps);
    if (pvi >= 0) {
        const PartialViaInfo& pv = p.partial_vias[static_cast<std::size_t>(pvi)];
        lo = pv.raw_span.from;
        hi = pv.raw_span.to;
        return pv.stamp_class >= 0 ? &via_stamp_classes_[static_cast<std::size_t>(pv.stamp_class)] : nullptr;
    }
    lo = 0;
    hi = nl_ - 1;
    return p.via_stamp_class >= 0 ? &via_stamp_classes_[static_cast<std::size_t>(p.via_stamp_class)] : nullptr;
}

void GridRouter::partial_exact_via_reset() {
    if (partial_vias_active_) {
        partial_exact_vias_by_net_.assign(states_.size(), {});
        partial_exact_via_buckets_.assign(exact_layer_buckets_, {});
        partial_exact_via_bits_.assign(exact_layer_words_, 0);
        partial_exact_via_net_buckets_.assign(states_.size(), {});
    } else {
        partial_exact_vias_by_net_.clear();
        partial_exact_via_buckets_.clear();
        partial_exact_via_bits_.clear();
        partial_exact_via_net_buckets_.clear();
    }
}

GridRouter::PartialExactVia GridRouter::make_partial_exact_via(int net, const Conn& c, std::size_t j, int ux, int uy,
                                                               int ul, double qhw) const {
    const NetPlan& q = plans_[static_cast<std::size_t>(net)];
    const int ps = resolve_conn_via_padstack(net, c, j, ul, node_l(c.nodes[j + 1]));
    const int pvi = q.partial_via_idx(ps);
    PartialExactVia pev;
    pev.net = static_cast<int32_t>(net);
    pev.x = static_cast<int32_t>(ux);
    pev.y = static_cast<int32_t>(uy);
    pev.l_from = static_cast<int8_t>(ul);
    pev.padstack = ps;
    pev.qc = q.c;
    pev.qhw = qhw;
    if (pvi >= 0) {
        const PartialViaInfo& pv = q.partial_vias[static_cast<std::size_t>(pvi)];
        pev.span_lo = static_cast<int8_t>(pv.raw_span.from);
        pev.span_hi = static_cast<int8_t>(pv.raw_span.to);
        pev.vd_half = pv.diameter * 0.5;
        pev.drill = pv.drill;
    } else {
        pev.span_lo = 0;
        pev.span_hi = static_cast<int8_t>(std::max(0, nl_ - 1));
        pev.vd_half = q.via_dia * 0.5;
        pev.drill = q.via_drill;
    }
    return pev;
}

void GridRouter::partial_exact_via_add(int net, const Conn& c, std::size_t j, int ux, int uy, int ul, double qhw) {
    const PartialExactVia pev = make_partial_exact_via(net, c, j, ux, uy, ul, qhw);
    const std::size_t ni = static_cast<std::size_t>(net);
    partial_exact_vias_by_net_[ni].push_back(pev);
    const int bx = ux >> exact_shift_, by = uy >> exact_shift_;
    const uint32_t bidx = static_cast<uint32_t>(static_cast<std::size_t>(by) * exact_bx_ + static_cast<std::size_t>(bx));
    auto& buck = partial_exact_via_buckets_[bidx];
    if (buck.empty())
        partial_exact_via_bits_[static_cast<std::size_t>(by) * exact_bw_ + static_cast<std::size_t>(bx >> 6)] |=
            (uint64_t{1} << (bx & 63));
    buck.push_back(pev);
    auto& nb = partial_exact_via_net_buckets_[ni];
    if (std::find(nb.begin(), nb.end(), bidx) == nb.end()) nb.push_back(bidx);
}

void GridRouter::partial_exact_via_remove(int net) {
    const std::size_t ni = static_cast<std::size_t>(net);
    if (ni < partial_exact_vias_by_net_.size()) partial_exact_vias_by_net_[ni].clear();
    if (ni < partial_exact_via_net_buckets_.size()) {
        for (uint32_t bidx : partial_exact_via_net_buckets_[ni]) {
            auto& buck = partial_exact_via_buckets_[bidx];
            buck.erase(std::remove_if(buck.begin(), buck.end(),
                                      [&](const PartialExactVia& it) { return it.net == net; }),
                       buck.end());
            if (buck.empty()) {
                const int by = static_cast<int>(bidx / exact_bx_);
                const int bx = static_cast<int>(bidx % exact_bx_);
                partial_exact_via_bits_[static_cast<std::size_t>(by) * exact_bw_ + static_cast<std::size_t>(bx >> 6)] &=
                    ~(uint64_t{1} << (bx & 63));
            }
        }
        partial_exact_via_net_buckets_[ni].clear();
    }
}

bool GridRouter::partial_item_hits_vertex(const PartialExactVia& it, int l, int x, int y, double g, double pc,
                                          double hw, double vd_half, double vdrill, bool is_via, bool check_track,
                                          double extra_margin, double hole_c) const {
    const bool touches_track = check_track && l >= it.span_lo && l <= it.span_hi;
    if (!is_via && !touches_track) return false;
    const double d = std::hypot(static_cast<double>(it.x - x), static_cast<double>(it.y - y)) * g;
    const double eps = 1e-9 * g;
    const double need_c = std::max(pc, it.qc);
    auto too_near = [&](double radii, double need) {
        return d <= radii + need + extra_margin + eps || d - radii <= 1e-3;
    };
    if (touches_track) {
        if (too_near(hw + it.vd_half, need_c)) return true;
        if (it.drill > 0.0 && too_near(hw + it.drill * 0.5, hole_c)) return true;
        if (it.qhw > 0.0 && it.l_from == l && too_near(hw + it.qhw, need_c)) return true;
    }
    if (is_via) {
        if (too_near(vd_half + it.vd_half, need_c)) return true;
        if (vdrill > 0.0 && too_near(vdrill * 0.5 + it.vd_half, hole_c)) return true;
        if (it.drill > 0.0 && too_near(it.drill * 0.5 + vd_half, hole_c)) return true;
        if (vdrill > 0.0 && it.drill > 0.0 && too_near((vdrill + it.drill) * 0.5,
                via_hole_gap(false, center(x, y), center(it.x, it.y), vd_half, it.vd_half, it.span_lo, it.span_hi)))
            return true;
        if (it.qhw > 0.0) {
            if (too_near(vd_half + it.qhw, need_c)) return true;
            if (vdrill > 0.0 && too_near(vdrill * 0.5 + it.qhw, hole_c)) return true;
        }
    }
    return false;
}

bool GridRouter::partial_item_hits_seg(const PartialExactVia& it, int l, int x0, int y0, const Vec2& seg_b, double g,
                                       double pc, double hw, double hole_c) {
    if (l < it.span_lo || l > it.span_hi) return false;
    const Vec2 du{static_cast<double>(it.x - x0) * g, static_cast<double>(it.y - y0) * g};
    const double d = dist_point_segment(du, Vec2{0.0, 0.0}, seg_b);
    const double eps = 1e-9 * g;
    const double need_c = std::max(pc, it.qc);
    auto too_near = [&](double radii, double need) { return d <= radii + need + eps || d - radii <= 1e-3; };
    if (too_near(hw + it.vd_half, need_c)) return true;
    if (it.drill > 0.0 && too_near(hw + it.drill * 0.5, hole_c)) return true;
    if (it.qhw > 0.0 && it.l_from == l && too_near(hw + it.qhw, need_c)) return true;
    return false;
}

bool GridRouter::partial_exact_vias_vertex_conflict(int net, int l, int x, int y, double width, bool is_via,
                                                    bool check_track, double extra_margin, int only_other,
                                                    const RepairOverlay* ov) const {
    if (partial_exact_via_buckets_.empty()) return false;
    const NetPlan& p = plans_[static_cast<std::size_t>(net)];
    const double hw = check_track ? width * 0.5 : 0.0;
    const double vd_half = is_via ? p.via_dia * 0.5 : 0.0;
    const double vdrill = is_via ? p.via_drill : 0.0;
    const int r = exact_reach_cells_;
    if (only_other >= 0) {
        const std::size_t oi = static_cast<std::size_t>(only_other);
        if (only_other == net || oi >= partial_exact_vias_by_net_.size() || (ov && ov->has_net(only_other)))
            return false;
        const auto& list = partial_exact_vias_by_net_[oi];
        const int qbx[4] = {x - r, y - r, x + r, y + r};
        if (list.empty() || !boxes_overlap(net_box_[oi].data(), qbx)) return false;
        for (const PartialExactVia& it : list) {
            if (std::abs(it.x - x) > r || std::abs(it.y - y) > r) continue;
            if (partial_item_hits_vertex(it, l, x, y, g_, p.c, hw, vd_half, vdrill, is_via, check_track, extra_margin,
                                         opt_.hole_clearance_um))
                return true;
        }
        return false;
    }
    const int sh = exact_shift_;
    const int bx0 = std::max(0, x - r) >> sh, bx1 = std::min(nx_ - 1, x + r) >> sh;
    const int by0 = std::max(0, y - r) >> sh, by1 = std::min(ny_ - 1, y + r) >> sh;
    for (int by = by0; by <= by1; ++by) {
        const std::size_t brow = static_cast<std::size_t>(by) * exact_bx_;
        const std::size_t wrow = static_cast<std::size_t>(by) * exact_bw_;
        for (int bx = bx0; bx <= bx1; ++bx) {
            if (!(partial_exact_via_bits_[wrow + static_cast<std::size_t>(bx >> 6)] & (uint64_t{1} << (bx & 63))))
                continue;
            for (const PartialExactVia& it : partial_exact_via_buckets_[brow + static_cast<std::size_t>(bx)]) {
                if (it.net == net || (ov && ov->has_net(it.net))) continue;
                if (std::abs(it.x - x) > r || std::abs(it.y - y) > r) continue;
                if (partial_item_hits_vertex(it, l, x, y, g_, p.c, hw, vd_half, vdrill, is_via, check_track,
                                             extra_margin, opt_.hole_clearance_um))
                    return true;
            }
        }
    }
    return false;
}

bool GridRouter::partial_exact_vias_seg_conflict(int net, int l, int x0, int y0, int x1, int y1, double width,
                                                 int only_other, const RepairOverlay* ov) const {
    if (partial_exact_via_buckets_.empty()) return false;
    const NetPlan& p = plans_[static_cast<std::size_t>(net)];
    const double hw = width * 0.5;
    const int r = exact_reach_cells_;
    const int qbx[4] = {std::min(x0, x1) - r, std::min(y0, y1) - r, std::max(x0, x1) + r, std::max(y0, y1) + r};
    const Vec2 seg_b{static_cast<double>(x1 - x0) * g_, static_cast<double>(y1 - y0) * g_};
    if (only_other >= 0) {
        const std::size_t oi = static_cast<std::size_t>(only_other);
        if (only_other == net || oi >= partial_exact_vias_by_net_.size() || (ov && ov->has_net(only_other)))
            return false;
        const auto& list = partial_exact_vias_by_net_[oi];
        if (list.empty() || !boxes_overlap(net_box_[oi].data(), qbx)) return false;
        for (const PartialExactVia& it : list) {
            if (it.x < qbx[0] || it.x > qbx[2] || it.y < qbx[1] || it.y > qbx[3]) continue;
            if (partial_item_hits_seg(it, l, x0, y0, seg_b, g_, p.c, hw, opt_.hole_clearance_um)) return true;
        }
        return false;
    }
    const int sh = exact_shift_;
    const int bx0 = std::max(0, qbx[0]) >> sh, bx1 = std::min(nx_ - 1, qbx[2]) >> sh;
    const int by0 = std::max(0, qbx[1]) >> sh, by1 = std::min(ny_ - 1, qbx[3]) >> sh;
    for (int by = by0; by <= by1; ++by) {
        const std::size_t brow = static_cast<std::size_t>(by) * exact_bx_;
        const std::size_t wrow = static_cast<std::size_t>(by) * exact_bw_;
        for (int bx = bx0; bx <= bx1; ++bx) {
            if (!(partial_exact_via_bits_[wrow + static_cast<std::size_t>(bx >> 6)] & (uint64_t{1} << (bx & 63))))
                continue;
            for (const PartialExactVia& it : partial_exact_via_buckets_[brow + static_cast<std::size_t>(bx)]) {
                if (it.net == net || (ov && ov->has_net(it.net))) continue;
                if (it.x < qbx[0] || it.x > qbx[2] || it.y < qbx[1] || it.y > qbx[3]) continue;
                if (partial_item_hits_seg(it, l, x0, y0, seg_b, g_, p.c, hw, opt_.hole_clearance_um)) return true;
            }
        }
    }
    return false;
}

bool GridRouter::partial_ov_vias_vertex_conflict(int net, int l, int x, int y, double width, bool is_via,
                                                 bool check_track, double extra_margin, int other, const NetState& st,
                                                 const int box[4]) const {
    const int r = exact_reach_cells_;
    const int qbx[4] = {x - r, y - r, x + r, y + r};
    if (other == net || !boxes_overlap(box, qbx)) return false;
    const NetPlan& p = plans_[static_cast<std::size_t>(net)];
    const NetPlan& q = plans_[static_cast<std::size_t>(other)];
    const double hw = check_track ? width * 0.5 : 0.0;
    const double vd_half = is_via ? p.via_dia * 0.5 : 0.0;
    const double vdrill = is_via ? p.via_drill : 0.0;
    for (const auto& oc : st.conns) {
        for (std::size_t k = 0; k + 1 < oc.nodes.size(); ++k) {
            int ul, ux, uy;
            decode(oc.nodes[k], ul, ux, uy);
            if (node_l(oc.nodes[k + 1]) == ul || std::abs(ux - x) > r || std::abs(uy - y) > r) continue;
            const double oqhw = is_stack_mid(oc, k) ? 0.0 : (oc.narrow[k] ? w_def_ : q.w) * 0.5;
            const PartialExactVia it = make_partial_exact_via(other, oc, k, ux, uy, ul, oqhw);
            if (partial_item_hits_vertex(it, l, x, y, g_, p.c, hw, vd_half, vdrill, is_via, check_track, extra_margin,
                                         opt_.hole_clearance_um))
                return true;
        }
    }
    return false;
}

bool GridRouter::partial_ov_vias_seg_conflict(int net, int l, int x0, int y0, int x1, int y1, double width, int other,
                                              const NetState& st, const int box[4]) const {
    const int r = exact_reach_cells_;
    const int qbx[4] = {std::min(x0, x1) - r, std::min(y0, y1) - r, std::max(x0, x1) + r, std::max(y0, y1) + r};
    if (other == net || !boxes_overlap(box, qbx)) return false;
    const NetPlan& p = plans_[static_cast<std::size_t>(net)];
    const NetPlan& q = plans_[static_cast<std::size_t>(other)];
    const Vec2 seg_b{static_cast<double>(x1 - x0) * g_, static_cast<double>(y1 - y0) * g_};
    for (const auto& oc : st.conns) {
        for (std::size_t k = 0; k + 1 < oc.nodes.size(); ++k) {
            int ul, ux, uy;
            decode(oc.nodes[k], ul, ux, uy);
            if (node_l(oc.nodes[k + 1]) == ul || ux < qbx[0] || ux > qbx[2] || uy < qbx[1] || uy > qbx[3]) continue;
            const double oqhw = is_stack_mid(oc, k) ? 0.0 : (oc.narrow[k] ? w_def_ : q.w) * 0.5;
            const PartialExactVia it = make_partial_exact_via(other, oc, k, ux, uy, ul, oqhw);
            if (partial_item_hits_seg(it, l, x0, y0, seg_b, g_, p.c, width * 0.5, opt_.hole_clearance_um)) return true;
        }
    }
    return false;
}

bool GridRouter::partial_via_only_exact_conflict(int net, const PartialViaInfo& pv, int x, int y, double extra_margin,
                                                 const Ctx* cx) const {
    const NetPlan& p = plans_[static_cast<std::size_t>(net)];
    const double vd_half = pv.diameter * 0.5;
    const double vdrill = pv.drill;
    const double eps = 1e-9 * g_;
    const int r = exact_reach_cells_;
    const RepairOverlay* ov = (cx && cx->ov && !cx->ov->nets.empty()) ? cx->ov : nullptr;
    auto too_near = [&](double d, double radii, double need) {
        return d <= radii + need + extra_margin + eps || d - radii <= kZeroGap;
    };
    auto check_via_item = [&](const PartialExactVia& it) -> bool {
        if (std::abs(it.x - x) > r || std::abs(it.y - y) > r) return false;
        const LayerSpan ospan{it.span_lo, it.span_hi};
        if (!spans_overlap(pv.raw_span, ospan)) return false;
        const double d = len2(it.x - x, it.y - y) * g_;
        const double need_c = std::max(p.c, it.qc);
        if (too_near(d, vd_half + it.vd_half, need_c)) return true;
        if (vdrill > 0.0 && too_near(d, vdrill * 0.5 + it.vd_half, opt_.hole_clearance_um)) return true;
        if (it.drill > 0.0 && too_near(d, it.drill * 0.5 + vd_half, opt_.hole_clearance_um)) return true;
        if (vdrill > 0.0 && it.drill > 0.0 && too_near(d, (vdrill + it.drill) * 0.5,
                via_hole_gap(false, center(x, y), center(it.x, it.y), vd_half, it.vd_half,
                             std::max<int>(pv.raw_span.from, it.span_lo), std::min<int>(pv.raw_span.to, it.span_hi))))
            return true;
        if (it.qhw > 0.0 && pv.raw_span.contains(it.l_from)) {
            if (too_near(d, vd_half + it.qhw, need_c)) return true;
            if (vdrill > 0.0 && too_near(d, vdrill * 0.5 + it.qhw, opt_.hole_clearance_um)) return true;
        }
        return false;
    };

    if (!partial_exact_via_buckets_.empty()) {
        const int sh = exact_shift_;
        const int bx0 = std::max(0, x - r) >> sh, bx1 = std::min(nx_ - 1, x + r) >> sh;
        const int by0 = std::max(0, y - r) >> sh, by1 = std::min(ny_ - 1, y + r) >> sh;
        for (int by = by0; by <= by1; ++by) {
            const std::size_t brow = static_cast<std::size_t>(by) * exact_bx_;
            const std::size_t wrow = static_cast<std::size_t>(by) * exact_bw_;
            for (int bx = bx0; bx <= bx1; ++bx) {
                if (!(partial_exact_via_bits_[wrow + static_cast<std::size_t>(bx >> 6)] & (uint64_t{1} << (bx & 63))))
                    continue;
                for (const PartialExactVia& it : partial_exact_via_buckets_[brow + static_cast<std::size_t>(bx)]) {
                    if (it.net == net || (ov && ov->has_net(it.net))) continue;
                    if (check_via_item(it)) return true;
                }
            }
        }
    }
    if (ov) {
        const int qbx[4] = {x - r, y - r, x + r, y + r};
        for (const auto& entry : ov->nets) {
            const int other = entry.net;
            if (other == net || !entry.stamped || !boxes_overlap(entry.box.data(), qbx)) continue;
            const NetPlan& q = plans_[static_cast<std::size_t>(other)];
            for (const auto& oc : entry.st.conns) {
                const std::size_t sz = oc.nodes.size();
                for (std::size_t k = 0; k + 1 < sz; ++k) {
                    int ul, ux, uy;
                    decode(oc.nodes[k], ul, ux, uy);
                    if (node_l(oc.nodes[k + 1]) == ul) continue;
                    const double oqhw = is_stack_mid(oc, k) ? 0.0 : (oc.narrow[k] ? w_def_ : q.w) * 0.5;
                    const PartialExactVia it = make_partial_exact_via(other, oc, k, ux, uy, ul, oqhw);
                    if (check_via_item(it)) return true;
                }
            }
        }
    }
    return false;
}

bool GridRouter::partial_via_exact_conflict(int net, const PartialViaInfo& pv, int x, int y, double extra_margin,
                                            const Ctx* cx) const {
    if (partial_via_only_exact_conflict(net, pv, x, y, extra_margin, cx)) return true;
    const NetPlan& p = plans_[static_cast<std::size_t>(net)];
    const double vd_half = pv.diameter * 0.5;
    const double vdrill = pv.drill;
    const double eps = 1e-9 * g_;
    const int r = exact_reach_cells_;
    const int qbx[4] = {x - r, y - r, x + r, y + r};
    const RepairOverlay* ov = (cx && cx->ov && !cx->ov->nets.empty()) ? cx->ov : nullptr;
    auto too_near = [&](double d, double radii, double need) {
        return d <= radii + need + extra_margin + eps || d - radii <= kZeroGap;
    };

    // 2. Check stamped tracks strictly on layers pv.raw_span.from .. pv.raw_span.to.
    const int sh = exact_shift_;
    const int bx0 = std::max(0, x - r) >> sh, bx1 = std::min(nx_ - 1, x + r) >> sh;
    const int by0 = std::max(0, y - r) >> sh, by1 = std::min(ny_ - 1, y + r) >> sh;
    const double def_hw = w_def_ * 0.5;
    const double def_need = std::max(p.c, c_def_);
    auto match_net = [&](int32_t item_net) {
        return item_net != net && (!ov || !ov->has_net(item_net));
    };
    for (int ll = pv.raw_span.from; ll <= pv.raw_span.to; ++ll) {
        for (const ExactLongTrack& it : exact_long_tracks_[static_cast<std::size_t>(ll)]) {
            if (!match_net(it.net)) continue;
            const Vec2 du{static_cast<double>(it.x - x) * g_, static_cast<double>(it.y - y) * g_};
            const Vec2 dv{static_cast<double>(it.x2 - x) * g_, static_cast<double>(it.y2 - y) * g_};
            const double d = dist_point_segment(Vec2{0.0, 0.0}, du, dv);
            if (too_near(d, vd_half + it.qhw, std::max(p.c, it.qc))) return true;
            if (vdrill > 0.0 && too_near(d, vdrill * 0.5 + it.qhw, opt_.hole_clearance_um)) return true;
        }
        const std::size_t lbuck = static_cast<std::size_t>(ll) * exact_layer_buckets_;
        const uint64_t* dbits = exact_def_bits_.data() + static_cast<std::size_t>(ll) * exact_layer_words_;
        const uint64_t* wbits =
            exact_wide_count_ > 0 ? (exact_wide_bits_.data() + static_cast<std::size_t>(ll) * exact_layer_words_) : nullptr;
        for (int by = by0; by <= by1; ++by) {
            const std::size_t brow = static_cast<std::size_t>(by) * exact_bx_;
            const std::size_t wrow = static_cast<std::size_t>(by) * exact_bw_;
            for (int bx = bx0; bx <= bx1; ++bx) {
                const uint64_t mask = uint64_t{1} << (bx & 63);
                const std::size_t widx = wrow + static_cast<std::size_t>(bx >> 6);
                const std::size_t bi = lbuck + brow + static_cast<std::size_t>(bx);
                if (dbits[widx] & mask) {
                    const auto& buck = exact_def_buckets_[bi];
                    for (uint32_t i = 0; i < buck.size(); ++i) {
                        const auto it = buck.at(i);
                        if (!match_net(it.net)) continue;
                        double d;
                        if (it.flags & kExactSeg) {
                            const Vec2 du{static_cast<double>(it.x - x) * g_, static_cast<double>(it.y - y) * g_};
                            const Vec2 dv{static_cast<double>(it.x + it.dx - x) * g_,
                                          static_cast<double>(it.y + it.dy - y) * g_};
                            d = dist_point_segment(Vec2{0.0, 0.0}, du, dv);
                        } else {
                            d = len2(it.x - x, it.y - y) * g_;
                        }
                        if (too_near(d, vd_half + def_hw, def_need)) return true;
                        if (vdrill > 0.0 && too_near(d, vdrill * 0.5 + def_hw, opt_.hole_clearance_um)) return true;
                    }
                }
                if (wbits && (wbits[widx] & mask)) {
                    const auto& buck = exact_wide_buckets_[bi];
                    for (uint32_t i = 0; i < buck.size(); ++i) {
                        const auto it = buck.at(i);
                        if (!match_net(it.net)) continue;
                        double d;
                        if (it.flags & kExactSeg) {
                            const Vec2 du{static_cast<double>(it.x - x) * g_, static_cast<double>(it.y - y) * g_};
                            const Vec2 dv{static_cast<double>(it.x + it.dx - x) * g_,
                                          static_cast<double>(it.y + it.dy - y) * g_};
                            d = dist_point_segment(Vec2{0.0, 0.0}, du, dv);
                        } else {
                            d = len2(it.x - x, it.y - y) * g_;
                        }
                        if (too_near(d, vd_half + it.qhw, std::max(p.c, it.qc))) return true;
                        if (vdrill > 0.0 && too_near(d, vdrill * 0.5 + it.qhw, opt_.hole_clearance_um)) return true;
                    }
                }
            }
        }
    }

    // 3. Check overlay-modified nets (if inside parallel repair).
    if (ov) {
        for (const auto& entry : ov->nets) {
            const int other = entry.net;
            if (other == net || !entry.stamped || !boxes_overlap(entry.box.data(), qbx)) continue;
            const NetPlan& q = plans_[static_cast<std::size_t>(other)];
            const double need_c = std::max(p.c, q.c);
            for (const auto& oc : entry.st.conns) {
                const std::size_t sz = oc.nodes.size();
                for (std::size_t k = 0; k < sz; ++k) {
                    int ul, ux, uy;
                    decode(oc.nodes[k], ul, ux, uy);
                    const bool o_via = k + 1 < sz && node_l(oc.nodes[k + 1]) != ul;
                    const bool has_seg = !o_via && k + 1 < sz;
                    const bool nar = oc.narrow[k] != 0 || (has_seg && oc.narrow[k + 1] != 0);
                    const double qhw = (nar ? w_def_ : q.w) * 0.5;
                    if (o_via) {
                        if (is_stack_mid(oc, k)) continue;
                    }
                    if (!pv.raw_span.contains(ul)) continue;
                    double d = len2(ux - x, uy - y) * g_;
                    if (has_seg) {
                        int vl, x2, y2;
                        decode(oc.nodes[k + 1], vl, x2, y2);
                        d = dist_point_segment(Vec2{0.0, 0.0},
                                               Vec2{static_cast<double>(ux - x) * g_, static_cast<double>(uy - y) * g_},
                                               Vec2{static_cast<double>(x2 - x) * g_, static_cast<double>(y2 - y) * g_});
                    }
                    if (too_near(d, vd_half + qhw, need_c)) return true;
                    if (vdrill > 0.0 && too_near(d, vdrill * 0.5 + qhw, opt_.hole_clearance_um)) return true;
                }
            }
        }
    }
    return false;
}

bool GridRouter::partial_vertex_conflict(int net, const Conn& c, std::size_t k, const Ctx* cx) const {
    const NetPlan& p = plans_[static_cast<std::size_t>(net)];
    const int n = c.nodes[k];
    int l, x, y;
    decode(n, l, x, y);
    const bool narrow = c.narrow[k] != 0;
    const bool ov = cx && cx->ov;
    const bool mid = is_stack_mid(c, k);
    if (!mid) {
        const int n_occ = ov ? cell_occ_exact_ctx(*cx, static_cast<std::size_t>(n)) : static_cast<int>(count_[n]);
        if (n_occ > 1) return true;
        const bool track_padded = narrow ? !p.neck_exact_edges : !p.exact_edges;
        if (track_padded) {
            const DiskSpans& disk = disk_of(narrow ? p.neck_disk : p.track_disk);
            const int occ = ov ? occupancy_exact_ctx(*cx, l, x, y, disk) : occupancy_exact(l, x, y, disk);
            if (occ > 1 && vertex_exact_conflict(net, l, x, y, narrow ? w_def_ : p.w, /*is_via=*/false,
                                                 /*check_track=*/true, 0.0, cx))
                return true;
        }
    }
    const int l2 = node_l(c.nodes[k + 1]);
    const int ps = resolve_conn_via_padstack(net, c, k, l, l2);
    const int pvi = p.partial_via_idx(ps);
    if (pvi < 0) return false;
    const PartialViaInfo& pv = p.partial_vias[static_cast<std::size_t>(pvi)];
    const DiskSpans& disk = disk_of(pv.via_disk);
    const bool interior = x >= disk.reach && y >= disk.reach && x < nx_ - disk.reach && y < ny_ - disk.reach;
    bool span_hit = false;
    for (int ll = pv.raw_span.from; ll <= pv.raw_span.to && !span_hit; ++ll) {
        const std::size_t lbase = static_cast<std::size_t>(ll) * layer_cells_;
        for (const auto& sp : disk.spans) {
            const int yy = y + sp.dy;
            if (!interior && (yy < 0 || yy >= ny_)) continue;
            const int x0 = interior ? x + sp.dx0 : std::max(0, x + sp.dx0);
            const int x1 = interior ? x + sp.dx1 : std::min(nx_ - 1, x + sp.dx1);
            const std::size_t row = lbase + static_cast<std::size_t>(yy) * nx_;
            for (int xx = x0; xx <= x1; ++xx) {
                const std::size_t ii = row + static_cast<std::size_t>(xx);
                const int v = ov ? cell_occ_exact_ctx(*cx, ii, ll, xx, yy) : static_cast<int>(count_[ii]);
                if (v > 1) {
                    span_hit = true;
                    break;
                }
            }
            if (span_hit) break;
        }
    }
    if (span_hit) return partial_via_exact_conflict(net, pv, x, y, 0.0, cx);
    // Round-2 #6: check via-vs-via `hole_to_hole_um` via the O(local) spatial-block via index
    // even when track occupancy did not overlap.
    return partial_via_only_exact_conflict(net, pv, x, y, 0.0, cx);
}

int GridRouter::partial_via_exact_occ(int net, int padstack, int x, int y, const Ctx* cx) const {
    const NetPlan& p = plans_[static_cast<std::size_t>(net)];
    const int pvi = p.partial_via_idx(padstack);
    if (pvi < 0) return 0;
    const PartialViaInfo& pv = p.partial_vias[static_cast<std::size_t>(pvi)];
    const DiskSpans& disk = disk_of(pv.via_disk);
    const bool ctx_mod = cx && (cx->own_stamp_on || cx->ov);
    const bool interior = x >= disk.reach && y >= disk.reach && x < nx_ - disk.reach && y < ny_ - disk.reach;
    int m = 0;
    for (int ll = pv.raw_span.from; ll <= pv.raw_span.to; ++ll) {
        const std::size_t lbase = static_cast<std::size_t>(ll) * layer_cells_;
        for (const auto& sp : disk.spans) {
            const int yy = y + sp.dy;
            if (!interior && (yy < 0 || yy >= ny_)) continue;
            const int x0 = interior ? x + sp.dx0 : std::max(0, x + sp.dx0);
            const int x1 = interior ? x + sp.dx1 : std::min(nx_ - 1, x + sp.dx1);
            const std::size_t row = lbase + static_cast<std::size_t>(yy) * nx_;
            for (int xx = x0; xx <= x1; ++xx) {
                const std::size_t ii = row + static_cast<std::size_t>(xx);
                const int v = ctx_mod ? cell_occ_exact_ctx(*cx, ii, ll, xx, yy) : static_cast<int>(count_[ii]);
                if (v > m) m = v;
            }
        }
    }
    if (m == 0) return partial_via_only_exact_conflict(net, pv, x, y, 0.0, cx) ? 1 : 0;
    return partial_via_exact_conflict(net, pv, x, y, 0.0, cx) ? m : 0;
}

void GridRouter::tally_partial_vias(RouteResult& res) const {
    res.partial_vias_placed = 0;
    res.microvias_placed = 0;
    res.via_in_pad_placed = 0;
    for (std::size_t ni = 0; ni < res.nets.size() && ni < b_.nets.size(); ++ni) {
        const Net& bn = b_.nets[ni];
        for (const RoutedVia& rv : res.nets[ni].vias) {
            if (rv.padstack < 0 || static_cast<std::size_t>(rv.padstack) >= b_.vias.size()) continue;
            const ViaPadstack& vp = b_.vias[static_cast<std::size_t>(rv.padstack)];
            const LayerSpan eff = effective_via_span(vp, nl_);
            if (!eff.is_full_through(nl_) || vp.kind != ViaKind::Through) ++res.partial_vias_placed;
            if (vp.kind == ViaKind::Micro) ++res.microvias_placed;
            const double drill_r = vp.drill > 0.0 ? vp.drill * 0.5 : 0.0;
            bool in_pad = false;
            for (int pi : bn.pads) {
                const Pad& pad = b_.pads[static_cast<std::size_t>(pi)];
                for (const auto& cs : pad.copper) {
                    const LayerSpan pspan = cs.layer < 0 ? LayerSpan{0, std::max(0, nl_ - 1)}
                                                         : LayerSpan{cs.layer, cs.layer};
                    if (!spans_overlap(eff, pspan)) continue;
                    if (dist_point_shape(rv.pos, cs.shape) < drill_r + 1e-3) {
                        in_pad = true;
                        break;
                    }
                }
                if (in_pad) break;
            }
            if (in_pad) ++res.via_in_pad_placed;
        }
    }
}

}  // namespace kr::grid_router

namespace kr::detail {

// Use a disk about the exact query point. A routing mask can exclude a legal site
// between cells, so check the copper and the drill at each candidate.
std::vector<Vec2> query_via_sites(const StaticChecker& checker, int net, const ViaPadstack& via,
                                  Vec2 centre, double radius, double pitch) {
    std::vector<Vec2> sites;
    // Compare integer offsets in grid units. Allow for rounding of the two
    // decimal inputs and their quotient, e.g. 0.7 / 0.1 just below seven.
    const double span = radius / pitch;
    const int steps = static_cast<int>(std::ceil(span));
    const double limit = span * span * (1 + 8 * std::numeric_limits<double>::epsilon());
    for (int y = -steps; y <= steps; ++y) {
        for (int x = -steps; x <= steps; ++x) {
            if (x * x + y * y > limit) continue;
            const Vec2 p{centre.x + x * pitch, centre.y + y * pitch};
            if (checker.clear(net, -1, true, Shape::circle(p, via.diameter / 2), via.drill)) sites.push_back(p);
        }
    }
    return sites;
}

}  // namespace kr::detail
