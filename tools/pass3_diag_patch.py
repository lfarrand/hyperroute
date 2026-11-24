#!/usr/bin/env python3
"""Apply narrowly scoped, 100% read-only (const) Pass-3 Net-(D1-Pad4) diagnostic hooks
to a temporary checkout of pinned 3cc3823 source on the hosted runner.

Does NOT modify any production branch. All added methods are `const` on GridRouter
and never mutate any router state, caches, or counters.
"""

import sys
from pathlib import Path

HPP_ANCHOR = """    RoutedWire make_wire(const std::vector<int>& run, double width, const std::set<int>& keep) const;
};"""

HPP_REPLACEMENT = """    RoutedWire make_wire(const std::vector<int>& run, double width, const std::set<int>& keep) const;

    // Temporary read-only hosted diagnostic hooks (const: cannot mutate router state).
    void diag_dump_pass_net(int net, int batch_index) const;
    void diag_eval_ref_path(int net, const std::vector<int>& batch) const;
};"""

CPP_INCLUDE_ANCHOR = '#include "router_internal.hpp"'
CPP_INCLUDE_REPLACEMENT = """#include "router_internal.hpp"
#include <cstdlib>
#include <fstream>
#include <iomanip>"""

CPP_AT_ONCE_ANCHOR = """        if (opt_.profile_nets)
            for (std::size_t k = 0; k < n; ++k)
                if (started[i0 + k])"""

CPP_AT_ONCE_REPLACEMENT = """        for (std::size_t k = 0; k < n; ++k)
            if (started[i0 + k]) diag_dump_pass_net(b.nets[k], static_cast<int>(bi));
        if (opt_.profile_nets)
            for (std::size_t k = 0; k < n; ++k)
                if (started[i0 + k])"""

CPP_PASS_BEFORE_ANCHOR = """        for (int n : batch) stamp_net(n, -1);
        const long long e0 = batch.size() > 1 ? work_now().expansions : 0;"""

CPP_PASS_BEFORE_REPLACEMENT = """        for (int n : batch) stamp_net(n, -1);
        if (pass_index_ == 2)
            for (int n : batch) diag_eval_ref_path(n, batch);
        const long long e0 = batch.size() > 1 ? work_now().expansions : 0;"""

CPP_PASS_AFTER_ANCHOR = """        if (opt_.profile_nets)
            for (std::size_t k = 0; k < batch.size(); ++k)
                profile_batch_net(pb, k, batch_index,"""

CPP_PASS_AFTER_REPLACEMENT = """        for (std::size_t k = 0; k < batch.size(); ++k)
            diag_dump_pass_net(batch[k], batch_index);
        if (opt_.profile_nets)
            for (std::size_t k = 0; k < batch.size(); ++k)
                profile_batch_net(pb, k, batch_index,"""

CPP_END_ANCHOR = "}  // namespace kr::grid_router"

CPP_METHODS = r'''
namespace {

std::string diag_jstr(const std::string& s) {
    std::string out = "\"";
    for (char ch : s) {
        if (ch == '\\') out += "\\\\";
        else if (ch == '"') out += "\\\"";
        else if (ch == '\n') out += "\\n";
        else if (ch == '\r') out += "\\r";
        else if (ch == '\t') out += "\\t";
        else out += ch;
    }
    out += "\"";
    return out;
}

const char* diag_kind_name(StaticItem::Kind k) {
    switch (k) {
        case StaticItem::Kind::Pad: return "Pad";
        case StaticItem::Kind::Keepout: return "Keepout";
        case StaticItem::Kind::FixedCopper: return "FixedCopper";
        case StaticItem::Kind::Edge: return "Edge";
        case StaticItem::Kind::ViaKeepout: return "ViaKeepout";
        case StaticItem::Kind::WireKeepout: return "WireKeepout";
    }
    return "Unknown";
}

const char* diag_shape_name(Shape::Kind k) {
    switch (k) {
        case Shape::Kind::Circle: return "Circle";
        case Shape::Kind::Capsule: return "Capsule";
        case Shape::Kind::Polygon: return "Polygon";
    }
    return "Unknown";
}

}  // namespace

void GridRouter::diag_dump_pass_net(int net, int batch_index) const {
    const char* env_net = std::getenv("KR_DIAG_NET");
    const char* env_out = std::getenv("KR_DIAG_DUMP_PATH");
    if (!env_net || !*env_net || !env_out || !*env_out) return;
    if (pass_index_ >= 3) return;
    const std::size_t ni = static_cast<std::size_t>(net);
    if (b_.nets[ni].name != env_net) return;

    const NetPlan& p = plans_[ni];
    const NetState& st = states_[ni];
    std::ofstream ofs(env_out, std::ios::app);
    ofs << std::setprecision(12);
    ofs << "{\"event\":\"routed_pass\",\"pass\":" << (pass_index_ + 1)
        << ",\"batch_index\":" << batch_index
        << ",\"net\":" << net
        << ",\"net_name\":" << diag_jstr(b_.nets[ni].name)
        << ",\"grid\":{\"nl\":" << nl_ << ",\"nx\":" << nx_ << ",\"ny\":" << ny_
        << ",\"g\":" << g_ << ",\"m\":" << m_
        << ",\"origin_x\":" << origin_.x << ",\"origin_y\":" << origin_.y
        << ",\"w_def\":" << w_def_ << ",\"c_def\":" << c_def_ << ",\"sx\":" << sx_
        << ",\"hole_clearance_um\":" << opt_.hole_clearance_um
        << ",\"hole_to_hole_um\":" << opt_.hole_to_hole_um
        << ",\"edge_clearance_um\":" << opt_.edge_clearance_um
        << ",\"layers\":[";
    for (int l = 0; l < nl_; ++l) {
        if (l) ofs << ",";
        ofs << diag_jstr(b_.layers[static_cast<std::size_t>(l)].name);
    }
    const double dv = p.via >= 0 ? b_.vias[static_cast<std::size_t>(p.via)].diameter : 0.0;
    const double dr = p.via >= 0 ? b_.vias[static_cast<std::size_t>(p.via)].drill : 0.0;
    const std::string vname = p.via >= 0 ? b_.vias[static_cast<std::size_t>(p.via)].name : std::string();
    ofs << "]},\"plan\":{\"w\":" << p.w << ",\"c\":" << p.c
        << ",\"via_index\":" << p.via << ",\"via_name\":" << diag_jstr(vname)
        << ",\"via_diameter\":" << dv << ",\"via_drill\":" << dr
        << ",\"via_spacing\":" << p.via_spacing
        << ",\"via_padded\":" << (p.via_padded ? "true" : "false")
        << ",\"exact_edges\":" << (p.exact_edges ? "true" : "false")
        << ",\"has_neck\":" << (p.has_neck ? "true" : "false")
        << ",\"track_disk_size\":" << p.track_disk.size()
        << ",\"via_disk_size\":" << p.via_disk.size()
        << ",\"via_disk\":[";
    for (std::size_t i = 0; i < p.via_disk.size(); ++i) {
        if (i) ofs << ",";
        ofs << "[" << p.via_disk[i].dx << "," << p.via_disk[i].dy << "]";
    }
    ofs << "]},\"terminals\":[";
    for (std::size_t k = 0; k < p.terms.size(); ++k) {
        if (k) ofs << ",";
        ofs << "[";
        for (std::size_t j = 0; j < p.terms[k].size(); ++j) {
            if (j) ofs << ",";
            int tl = 0, tx = 0, ty = 0;
            decode(p.terms[k][j], tl, tx, ty);
            const Vec2 tc = center(tx, ty);
            ofs << "[" << tl << "," << tx << "," << ty << "," << tc.x << "," << tc.y << "]";
        }
        ofs << "]";
    }
    ofs << "],\"routed\":" << st.routed << ",\"connections\":" << st.connections
        << ",\"dropped\":" << (st.dropped ? "true" : "false")
        << ",\"conns\":[";
    for (std::size_t ci = 0; ci < st.conns.size(); ++ci) {
        if (ci) ofs << ",";
        ofs << "[";
        const auto& cn = st.conns[ci];
        for (std::size_t k = 0; k < cn.nodes.size(); ++k) {
            if (k) ofs << ",";
            const int n = cn.nodes[k];
            int l = 0, x = 0, y = 0;
            decode(n, l, x, y);
            const Vec2 c = center(x, y);
            const int nar = k < cn.narrow.size() ? static_cast<int>(cn.narrow[k]) : 0;
            ofs << "[" << n << "," << l << "," << x << "," << y << "," << c.x << "," << c.y << "," << nar << "]";
        }
        ofs << "]";
    }
    ofs << "]}\n";
}

void GridRouter::diag_eval_ref_path(int net, const std::vector<int>& batch) const {
    const char* env_net = std::getenv("KR_DIAG_NET");
    const char* env_in = std::getenv("KR_DIAG_EVAL_NODES");
    const char* env_out = std::getenv("KR_DIAG_EVAL_OUT");
    if (!env_net || !*env_net || !env_in || !*env_in || !env_out || !*env_out) return;
    const std::size_t ni = static_cast<std::size_t>(net);
    if (b_.nets[ni].name != env_net) return;

    struct RefNode { int l, x, y, nar; };
    std::vector<std::vector<RefNode>> conns;
    conns.emplace_back();
    {
        std::ifstream ifs(env_in);
        int l = 0, x = 0, y = 0, nar = 0;
        while (ifs >> l >> x >> y >> nar) {
            if (l < 0) {
                if (!conns.back().empty()) conns.emplace_back();
            } else {
                conns.back().push_back({l, x, y, nar});
            }
        }
        if (!conns.empty() && conns.back().empty()) conns.pop_back();
    }

    const NetPlan& p = plans_[ni];
    const uint32_t u_net = static_cast<uint32_t>(net);
    const double dv = p.via >= 0 ? b_.vias[static_cast<std::size_t>(p.via)].diameter : 0.0;
    const double dr = p.via >= 0 ? b_.vias[static_cast<std::size_t>(p.via)].drill : 0.0;
    const ViaClass* vc = (p.via_class >= 0) ? &via_classes_[static_cast<std::size_t>(p.via_class)] : nullptr;

    std::set<int> term_set;
    for (const auto& tv : p.terms)
        for (int tn : tv) term_set.insert(tn);

    int clip[4] = {0, 0, nx_ - 1, ny_ - 1};
    const bool clipped = batch.size() > 1;
    if (clipped) batch_clip(net, clip);

    detail::QueryScratch local_qs;
    detail::StaticChecker checker(b_, opt_);

    std::ofstream ofs(env_out);
    ofs << std::setprecision(12);
    ofs << "{\"pass\":" << (pass_index_ + 1)
        << ",\"pres\":" << pres_
        << ",\"hard\":" << (hard_ ? "true" : "false")
        << ",\"net\":" << net
        << ",\"net_name\":" << diag_jstr(b_.nets[ni].name)
        << ",\"batch_size\":" << batch.size()
        << ",\"batch_clipped\":" << (clipped ? "true" : "false")
        << ",\"batch_clip\":[" << clip[0] << "," << clip[1] << "," << clip[2] << "," << clip[3] << "]"
        << ",\"batch_nets\":[";
    for (std::size_t i = 0; i < batch.size(); ++i) {
        if (i) ofs << ",";
        ofs << diag_jstr(b_.nets[static_cast<std::size_t>(batch[i])].name);
    }
    ofs << "],\"pad_floor_items\":[";
    bool first_pf = true;
    for (std::size_t i = 0; i < items_.size(); ++i) {
        const StaticItem& it = items_[i];
        if (it.pad_floor <= 0.0) continue;
        if (!first_pf) ofs << ",";
        first_pf = false;
        const std::string lname = it.layer >= 0 ? b_.layers[static_cast<std::size_t>(it.layer)].name : std::string("ALL");
        ofs << "{\"item_idx\":" << i
            << ",\"kind\":" << diag_jstr(diag_kind_name(it.kind))
            << ",\"layer\":" << it.layer
            << ",\"layer_name\":" << diag_jstr(lname)
            << ",\"net\":" << it.net
            << ",\"clearance\":" << it.clearance
            << ",\"pad_floor\":" << it.pad_floor
            << ",\"pad_hole\":" << (it.pad_hole ? "true" : "false")
            << ",\"multilayer\":" << (it.multilayer ? "true" : "false")
            << ",\"shape_kind\":" << diag_jstr(diag_shape_name(it.shape.kind))
            << ",\"a\":[" << it.shape.a.x << "," << it.shape.a.y << "]"
            << ",\"r\":" << it.shape.r << "}";
    }
    ofs << "],\"conns\":[";
    for (std::size_t ci = 0; ci < conns.size(); ++ci) {
        if (ci) ofs << ",";
        const auto& cn = conns[ci];
        ofs << "{\"nodes\":[";
        for (std::size_t k = 0; k < cn.size(); ++k) {
            if (k) ofs << ",";
            const int l = cn[k].l, x = cn[k].x, y = cn[k].y, nar = cn[k].nar;
            const std::size_t n = idx(l, x, y);
            const std::size_t c = static_cast<std::size_t>(y) * static_cast<std::size_t>(nx_) + static_cast<std::size_t>(x);
            const Vec2 pos = center(x, y);
            const uint32_t sc = static_cell_[n];
            const uint32_t own = cell_owner(sc);
            ofs << "{\"k\":" << k << ",\"l\":" << l
                << ",\"layer_name\":" << diag_jstr(b_.layers[static_cast<std::size_t>(l)].name)
                << ",\"x\":" << x << ",\"y\":" << y
                << ",\"cx\":" << pos.x << ",\"cy\":" << pos.y
                << ",\"narrow\":" << nar
                << ",\"is_term\":" << (term_set.count(static_cast<int>(n)) ? "true" : "false")
                << ",\"sc_owner\":" << own
                << ",\"is_free\":" << (own == kCellFree ? "true" : "false")
                << ",\"is_blocked\":" << (own == kCellBlocked ? "true" : "false")
                << ",\"is_own_net\":" << (own == u_net ? "true" : "false")
                << ",\"wire_block\":" << ((sc & kStaticWireBlock) ? "true" : "false")
                << ",\"near\":" << ((sc & kStaticNear) ? "true" : "false")
                << ",\"near_wide\":" << ((sc & kStaticNearWide) ? "true" : "false")
                << ",\"cell_track_ok\":" << (cell_track_ok(sc, u_net) ? "true" : "false")
                << ",\"cell_static_ok\":" << (cell_static_ok(sc, u_net) ? "true" : "false")
                << ",\"count\":" << count_[n]
                << ",\"count_m\":" << count_m_[n]
                << ",\"hist\":" << hist_[n]
                << ",\"no_via\":" << static_cast<int>(no_via_[c])
                << ",\"vc_free\":" << (vc ? static_cast<int>(vc->free[c]) : -1)
                << ",\"site_occ\":" << site_occ_[c] << "}";
        }
        ofs << "],\"edges\":[";
        bool first_edge = true;
        for (std::size_t k = 0; k + 1 < cn.size(); ++k) {
            if (cn[k].l != cn[k + 1].l) continue;
            if (!first_edge) ofs << ",";
            first_edge = false;
            const int l = cn[k].l;
            const int x0 = cn[k].x, y0 = cn[k].y, x1 = cn[k + 1].x, y1 = cn[k + 1].y;
            const int dx = x1 - x0, dy = y1 - y0;
            int dir = -1;
            for (int d = 0; d < 8; ++d)
                if (kDx[d] == dx && kDy[d] == dy) { dir = d; break; }
            const std::size_t na = idx(l, x0, y0), nb = idx(l, x1, y1);
            const Vec2 pa = center(x0, y0), pb = center(x1, y1);
            const bool narrow_seg = (cn[k].nar != 0) || (cn[k + 1].nar != 0);
            const double w_used = narrow_seg ? w_def_ : p.w;
            const bool term_a = term_set.count(static_cast<int>(na)) != 0;
            const bool term_b = term_set.count(static_cast<int>(nb)) != 0;
            const uint32_t sc_a = static_cell_[na], sc_b = static_cell_[nb];
            const bool ctok_b = cell_track_ok(sc_b, u_net);
            const bool ex_ok = exact_ok_ro(local_qs, net, l, pa, pb, w_used);
            const bool router_edge_legal = (term_b || ctok_b) &&
                ((term_a || term_b) ? ex_ok : (((sc_a | sc_b) & kStaticNear) ? ex_ok : true));

            std::vector<Violation> viols;
            checker.check(net, l, false, Shape::capsule(pa, pb, w_used / 2.0), 0.0, viols);

            ofs << "{\"k\":" << k << ",\"l\":" << l
                << ",\"layer_name\":" << diag_jstr(b_.layers[static_cast<std::size_t>(l)].name)
                << ",\"x0\":" << x0 << ",\"y0\":" << y0 << ",\"x1\":" << x1 << ",\"y1\":" << y1
                << ",\"cx0\":" << pa.x << ",\"cy0\":" << pa.y << ",\"cx1\":" << pb.x << ",\"cy1\":" << pb.y
                << ",\"dir\":" << dir << ",\"narrow_seg\":" << (narrow_seg ? "true" : "false")
                << ",\"w_used\":" << w_used << ",\"c_used\":" << p.c
                << ",\"term_a\":" << (term_a ? "true" : "false")
                << ",\"term_b\":" << (term_b ? "true" : "false")
                << ",\"cell_track_ok_b\":" << (ctok_b ? "true" : "false")
                << ",\"sc_or_near\":" << (((sc_a | sc_b) & kStaticNear) ? "true" : "false")
                << ",\"exact_ok_ro\":" << (ex_ok ? "true" : "false")
                << ",\"router_edge_legal\":" << (router_edge_legal ? "true" : "false")
                << ",\"verifier_violations\":[";
            for (std::size_t vi = 0; vi < viols.size(); ++vi) {
                if (vi) ofs << ",";
                ofs << diag_jstr(viols[vi].what);
            }
            ofs << "],\"nearby_items\":[";
            bool first_it = true;
            for (std::size_t ii = 0; ii < items_.size(); ++ii) {
                const StaticItem& it = items_[ii];
                if (it.layer >= 0 && it.layer != l) continue;
                if (it.kind == StaticItem::Kind::ViaKeepout) continue;
                if ((it.kind == StaticItem::Kind::Pad || it.kind == StaticItem::Kind::FixedCopper) && it.net == net) continue;
                const double dist = dist_segment_shape(pa, pb, it.shape);
                const double gap = dist - w_used / 2.0;
                const double req = it.kind == StaticItem::Kind::Edge ? opt_.edge_clearance_um
                                   : (it.kind == StaticItem::Kind::Keepout || it.kind == StaticItem::Kind::WireKeepout)
                                         ? p.c + sx_
                                         : std::max(p.c + sx_, it.clearance);
                const double margin = gap - req;
                if (margin >= 150.0 && it.pad_floor <= 0.0) continue;
                if (it.pad_floor > 0.0 && dist > 3000.0) continue;
                if (!first_it) ofs << ",";
                first_it = false;
                ofs << "{\"item_idx\":" << ii
                    << ",\"kind\":" << diag_jstr(diag_kind_name(it.kind))
                    << ",\"layer\":" << it.layer
                    << ",\"net\":" << it.net
                    << ",\"clearance\":" << it.clearance
                    << ",\"pad_floor\":" << it.pad_floor
                    << ",\"dist_seg_shape\":" << dist
                    << ",\"copper_gap\":" << gap
                    << ",\"required_gap\":" << req
                    << ",\"margin\":" << margin << "}";
            }
            ofs << "]}";
        }
        ofs << "],\"vias\":[";
        bool first_via = true;
        for (std::size_t k = 0; k + 1 < cn.size(); ++k) {
            if (cn[k].l == cn[k + 1].l) continue;
            if (!first_via) ofs << ",";
            first_via = false;
            const int l0 = cn[k].l, l1 = cn[k + 1].l;
            const int x = cn[k].x, y = cn[k].y;
            const std::size_t c = static_cast<std::size_t>(y) * static_cast<std::size_t>(nx_) + static_cast<std::size_t>(x);
            const std::size_t n_to = idx(l1, x, y);
            const Vec2 pos = center(x, y);
            const bool nv = no_via_[c] != 0;
            const bool vcf = vc ? (vc->free[c] != 0) : false;
            bool all_layers_ok = true;
            for (int ll = 0; ll < nl_; ++ll)
                if (!static_ok(net, ll, x, y, p.via_disk)) all_layers_ok = false;
            const bool via_static_legal = !nv && (vcf || all_layers_ok);
            const bool dest_term = term_set.count(static_cast<int>(n_to)) != 0;
            const bool dest_ctok = cell_track_ok(static_cell_[n_to], u_net);

            int via_occ_ro = 0;
            if (vc) {
                for (const auto& sp : vc->spans) {
                    const int yy = y + sp.dy;
                    if (yy < 0 || yy >= ny_) continue;
                    const int xx0 = std::max(0, x + sp.dx0);
                    const int xx1 = std::min(nx_ - 1, x + sp.dx1);
                    const uint16_t* row = site_occ_.data() + static_cast<std::size_t>(yy) * static_cast<std::size_t>(nx_);
                    for (int xx = xx0; xx <= xx1; ++xx)
                        via_occ_ro = std::max(via_occ_ro, static_cast<int>(row[xx]));
                }
            }

            std::vector<Violation> viols;
            checker.check(net, -1, true, Shape::circle(pos, dv / 2.0), dr, viols);

            ofs << "{\"k\":" << k
                << ",\"l_from\":" << l0 << ",\"l_from_name\":" << diag_jstr(b_.layers[static_cast<std::size_t>(l0)].name)
                << ",\"l_to\":" << l1 << ",\"l_to_name\":" << diag_jstr(b_.layers[static_cast<std::size_t>(l1)].name)
                << ",\"x\":" << x << ",\"y\":" << y
                << ",\"cx\":" << pos.x << ",\"cy\":" << pos.y
                << ",\"dv\":" << dv << ",\"dr\":" << dr
                << ",\"no_via\":" << (nv ? "true" : "false")
                << ",\"vc_free\":" << (vcf ? "true" : "false")
                << ",\"all_layers_static_ok\":" << (all_layers_ok ? "true" : "false")
                << ",\"via_static_legal\":" << (via_static_legal ? "true" : "false")
                << ",\"dest_is_term\":" << (dest_term ? "true" : "false")
                << ",\"dest_cell_track_ok\":" << (dest_ctok ? "true" : "false")
                << ",\"site_occ\":" << site_occ_[c]
                << ",\"via_occ_ro\":" << via_occ_ro
                << ",\"verifier_violations\":[";
            for (std::size_t vi = 0; vi < viols.size(); ++vi) {
                if (vi) ofs << ",";
                ofs << diag_jstr(viols[vi].what);
            }
            ofs << "],\"per_layer\":[";
            for (int ll = 0; ll < nl_; ++ll) {
                if (ll) ofs << ",";
                const bool lok = static_ok(net, ll, x, y, p.via_disk);
                ofs << "{\"l\":" << ll
                    << ",\"layer_name\":" << diag_jstr(b_.layers[static_cast<std::size_t>(ll)].name)
                    << ",\"static_ok\":" << (lok ? "true" : "false")
                    << ",\"failing_offsets\":[";
                bool first_fail = true;
                for (const auto& o : p.via_disk) {
                    const int xx = x + o.dx, yy = y + o.dy;
                    const bool oob = (xx < 0 || yy < 0 || xx >= nx_ || yy >= ny_);
                    const uint32_t sc = oob ? kCellBlocked : static_cell_[idx(ll, xx, yy)];
                    if (!oob && cell_static_ok(sc, u_net)) continue;
                    if (!first_fail) ofs << ",";
                    first_fail = false;
                    const Vec2 oc = center(xx, yy);
                    ofs << "{\"dx\":" << o.dx << ",\"dy\":" << o.dy
                        << ",\"xx\":" << xx << ",\"yy\":" << yy
                        << ",\"cx\":" << oc.x << ",\"cy\":" << oc.y
                        << ",\"dist_from_via_um\":" << len2(o.dx * g_, o.dy * g_)
                        << ",\"oob\":" << (oob ? "true" : "false")
                        << ",\"sc_owner\":" << cell_owner(sc)
                        << ",\"is_blocked\":" << (cell_owner(sc) == kCellBlocked ? "true" : "false")
                        << ",\"near\":" << ((sc & kStaticNear) ? "true" : "false") << "}";
                }
                ofs << "]}";
            }
            ofs << "],\"nearby_items\":[";
            bool first_it = true;
            for (std::size_t ii = 0; ii < items_.size(); ++ii) {
                const StaticItem& it = items_[ii];
                if (it.kind == StaticItem::Kind::WireKeepout) continue;
                if ((it.kind == StaticItem::Kind::Pad || it.kind == StaticItem::Kind::FixedCopper) && it.net == net && !it.multilayer) continue;
                const double d_ctr = dist_point_shape(pos, it.shape);
                const double c_gap = d_ctr - dv / 2.0;
                const double h_gap = dr > 0.0 ? (d_ctr - dr / 2.0) : 1e9;
                const double req_c = it.kind == StaticItem::Kind::Edge ? opt_.edge_clearance_um
                                     : (it.kind == StaticItem::Kind::Keepout || it.kind == StaticItem::Kind::ViaKeepout)
                                           ? p.c + sx_
                                           : std::max(p.c + sx_, it.clearance);
                const double req_h = (it.pad_hole || it.drill > 0.0)
                                         ? opt_.hole_to_hole_um
                                         : std::max(opt_.hole_clearance_um, it.pad_floor);
                const double c_margin = c_gap - req_c;
                if (c_margin >= 300.0 && it.pad_floor <= 0.0) continue;
                if (it.pad_floor > 0.0 && d_ctr > 3000.0) continue;
                if (!first_it) ofs << ",";
                first_it = false;
                const std::string lname = it.layer >= 0 ? b_.layers[static_cast<std::size_t>(it.layer)].name : std::string("ALL");
                ofs << "{\"item_idx\":" << ii
                    << ",\"kind\":" << diag_jstr(diag_kind_name(it.kind))
                    << ",\"layer\":" << it.layer
                    << ",\"layer_name\":" << diag_jstr(lname)
                    << ",\"net\":" << it.net
                    << ",\"clearance\":" << it.clearance
                    << ",\"pad_floor\":" << it.pad_floor
                    << ",\"pad_hole\":" << (it.pad_hole ? "true" : "false")
                    << ",\"multilayer\":" << (it.multilayer ? "true" : "false")
                    << ",\"dist_center_shape\":" << d_ctr
                    << ",\"via_copper_gap\":" << c_gap
                    << ",\"req_copper_gap\":" << req_c
                    << ",\"copper_margin\":" << c_margin
                    << ",\"via_hole_gap\":" << h_gap
                    << ",\"req_hole_gap\":" << req_h
                    << ",\"hole_margin\":" << (h_gap - req_h)
                    << ",\"shape_a\":[" << it.shape.a.x << "," << it.shape.a.y << "]"
                    << ",\"shape_r\":" << it.shape.r << "}";
            }
            ofs << "]}";
        }
        ofs << "]}";
    }
    ofs << "]}\n";
}

}  // namespace kr::grid_router'''


def replace_once(path: Path, old: str, new: str):
    txt = path.read_text(encoding="utf-8")
    cnt = txt.count(old)
    if cnt != 1:
        raise RuntimeError(f"Expected 1 occurrence in {path}, found {cnt} for anchor:\n{old[:120]}")
    path.write_text(txt.replace(old, new, 1), encoding="utf-8")


def main():
    if len(sys.argv) != 2:
        print("usage: pass3_diag_patch.py <src_root>", file=sys.stderr)
        sys.exit(2)
    root = Path(sys.argv[1])
    hpp = root / "src" / "router_internal.hpp"
    cpp = root / "src" / "router_negotiate.cpp"
    replace_once(hpp, HPP_ANCHOR, HPP_REPLACEMENT)
    replace_once(cpp, CPP_INCLUDE_ANCHOR, CPP_INCLUDE_REPLACEMENT)
    replace_once(cpp, CPP_AT_ONCE_ANCHOR, CPP_AT_ONCE_REPLACEMENT)
    replace_once(cpp, CPP_PASS_BEFORE_ANCHOR, CPP_PASS_BEFORE_REPLACEMENT)
    replace_once(cpp, CPP_PASS_AFTER_ANCHOR, CPP_PASS_AFTER_REPLACEMENT)
    replace_once(cpp, CPP_END_ANCHOR, CPP_METHODS)
    print(f"Patched {hpp} and {cpp} cleanly.")


if __name__ == "__main__":
    main()
