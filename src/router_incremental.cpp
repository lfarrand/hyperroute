// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Incremental routing: existing copper as part of a net's tree, and what is removed.
// Part of GridRouter: see router_internal.hpp.
#include "router_internal.hpp"

namespace kr::grid_router {

void GridRouter::plan_existing(RouteResult& res) {
    for (const auto* names : {&opt_.only_nets, &opt_.reroute_nets})
        for (const auto& name : *names)
            if (b_.net_index(name) < 0)
                note(res, std::string(names == &opt_.only_nets ? "--only-nets" : "--reroute-nets") + ": no net named '" +
                              name + "'");
    for (const auto& ref : opt_.only_parts)
        if (std::none_of(b_.pads.begin(), b_.pads.end(), [&](const Pad& pd) { return pd.ref == ref; }))
            note(res, "--only-parts: no part '" + ref + "'");
    for (std::size_t i = 0; i < plans_.size(); ++i)
        if (plans_[i].not_selected && b_.nets[i].pads.size() >= 2) ++res.nets_not_selected;
    if (res.nets_not_selected > 0)
        note(res, std::to_string(res.nets_not_selected) + " nets not selected (--only-nets, --only-parts): left as they are");
    const bool wiring = !b_.fixed_wires.empty() || !b_.fixed_vias.empty();
    inc_ = wiring && opt_.incremental != 0;
    std::vector<uint8_t> reroute(b_.nets.size(), 0), prune(b_.nets.size(), 0);
    bool removing = false;
    for (const auto& name : opt_.reroute_nets) {
        const int n = b_.net_index(name);
        if (n < 0 || plans_[static_cast<std::size_t>(n)].not_selected) continue;
        reroute[static_cast<std::size_t>(n)] = 1;
        removing = true;
    }
    if (opt_.drop_dangling)
        for (std::size_t i = 0; i < plans_.size(); ++i)
            if (!plans_[i].not_selected) {
                prune[i] = 1;
                removing = true;
            }
    if (!wiring || (!inc_ && !removing)) return;
    existing_vias_ = b_.fixed_vias;
    existing_ = detail::analyse_existing(b_, reroute, prune, {}, opt_.reroute_box ? &*opt_.reroute_box : nullptr);
    std::vector<FixedWire> wires;
    std::vector<FixedVia> vias;
    detail::apply_removals(b_, existing_, wires, vias, res);
    work_.fixed_wires = std::move(wires);
    work_.fixed_vias = std::move(vias);
    for (const char* why : {"rerouted", "dangling"}) {
        int segs = 0, vs = 0, nets = 0;
        for (const auto& r : res.removed_copper)
            if (r.why == why) {
                segs += r.segments;
                vs += r.vias;
                ++nets;
            }
        if (nets > 0)
            note(res, std::string("removed existing copper (") + why + "): " + std::to_string(segs) + " wire pieces and " +
                          std::to_string(vs) + " vias on " + std::to_string(nets) + " nets");
    }
}

void GridRouter::report_existing(RouteResult& res) {
    if (!inc_) return;
    // The board's own rules, without the router's safety margin: what KiCad's DRC would judge.
    RouterOptions raw = raw_opt_;
    raw.clearance_margin_um = 0;
    const detail::StaticChecker chk(b_, raw);
    std::vector<Violation> v;
    for (const auto& w : b_.fixed_wires) {
        if (w.net < 0) continue;
        for (std::size_t k = 0; k == 0 || k + 1 < w.pts.size(); ++k) {
            if (w.pts.empty()) break;
            const Vec2 a = w.pts[k], c = w.pts.size() > 1 ? w.pts[k + 1] : w.pts[k];
            v.clear();
            chk.check(w.net, w.layer, false, Shape::capsule(a, c, w.width / 2), 0, v);
            if (!v.empty()) res.existing_violations.push_back(v.front());
        }
    }
    for (const auto& fv : b_.fixed_vias) {
        if (fv.net < 0) continue;
        v.clear();
        // Drill 0: the via's own hole and ring are items of the board too, so its hole rules
        // would only find itself. Same-net findings are the via itself, for the same reason.
        chk.check(fv.net, -1, true, Shape::circle(fv.pos, b_.vias[static_cast<std::size_t>(fv.padstack)].diameter / 2), 0, v);
        for (const auto& x : v)
            if (x.net_b != fv.net) {
                res.existing_violations.push_back(x);
                break;
            }
    }
    if (!res.existing_violations.empty())
        note(res, "existing copper: " + std::to_string(res.existing_violations.size()) +
                      " pieces break a clearance rule; they are kept (see existing_violations)");
}

void GridRouter::add_existing_terms(Ctx& cx, int net) {
    NetPlan& p = plans_[net];
    const Net& bn = b_.nets[net];
    const std::size_t np = bn.pads.size();
    p.group.clear();
    p.rep.clear();
    p.existing = 0;
    p.fanout_existing.clear();
    // A run stopped before reaching this net still reports what its existing copper keeps.
    NetState& st = states_[static_cast<std::size_t>(net)];
    st.routed = 0;
    if (!inc_ || p.terms.size() != np) return;
    if (p.fanout) {
        // A fan-out pad whose existing copper already reaches the pour needs no new via.
        p.fanout_existing.assign(np, 0);
        for (std::size_t k = 0; k < np && k < p.fanout_pad.size(); ++k) {
            const int g = existing_.pad_group[static_cast<std::size_t>(bn.pads[k])];
            if (p.fanout_pad[k] && g >= 0 && existing_.group_pour[static_cast<std::size_t>(g)]) {
                p.fanout_existing[k] = 1;
                ++p.existing;
            }
        }
        st.routed = p.existing;
        return;
    }
    p.group.assign(np, -1);
    p.rep.resize(np);
    for (std::size_t k = 0; k < np; ++k) {
        // Plan item 36: copper that runs to a pad off the board joins nothing to it.
        p.group[k] = p.off(k) ? -1 : existing_.pad_group[static_cast<std::size_t>(bn.pads[k])];
        p.rep[k] = static_cast<int>(k);
        for (std::size_t j = 0; j < k; ++j)
            if (p.group[k] >= 0 && p.group[j] == p.group[k]) {
                p.rep[k] = p.rep[j];
                break;
            }
    }
    for (std::size_t k = 0; k < np; ++k) {
        const int g = p.group[k];
        if (g < 0 || p.rep[k] != static_cast<int>(k)) continue;
        std::vector<int>& out = p.terms[k];
        std::set<int> have(out.begin(), out.end());
        auto add = [&](int n) {
            if (have.insert(n).second) out.push_back(n);
        };
        for (std::size_t j = k + 1; j < np; ++j)
            if (p.rep[j] == static_cast<int>(k))
                for (int n : p.terms[j]) add(n);
        // Grid cells whose centre is on the group's copper and where this net's track fits: a
        // path ending on one joins the copper.
        auto cells = [&](int l, const Box& bb, auto&& on_copper) {
            const int x0 = std::max(0, to_cx(bb.x0)), x1 = std::min(nx_ - 1, to_cx(bb.x1));
            const int y0 = std::max(0, to_cy(bb.y0)), y1 = std::min(ny_ - 1, to_cy(bb.y1));
            for (int y = y0; y <= y1; ++y)
                for (int x = x0; x <= x1; ++x) {
                    const Vec2 c = center(x, y);
                    if (on_copper(c) && exact_ok(cx, net, l, c, c, p.w)) add(static_cast<int>(idx(l, x, y)));
                }
        };
        for (std::size_t s = 0; s < existing_.segs.size(); ++s) {
            if (existing_.seg_group[s] != g) continue;
            const detail::ExistingSeg& e = existing_.segs[s];
            const double half_w = e.width * 0.5;
            const double limit = half_w > kZeroGap ? half_w - kZeroGap : half_w;
            Box bb;
            bb.add(e.a);
            bb.add(e.b);
            cells(e.layer, bb.inflated(half_w),
                  [&](Vec2 c) { return dist_point_segment(c, e.a, e.b) < limit; });
        }
        for (std::size_t v = 0; v < existing_vias_.size(); ++v) {
            if (existing_.via_group[v] != g) continue;
            const FixedVia& fv = existing_vias_[v];
            if (fv.padstack < 0 || static_cast<std::size_t>(fv.padstack) >= b_.vias.size()) continue;
            const ViaPadstack& ps = b_.vias[static_cast<std::size_t>(fv.padstack)];
            const bool has_explicit = ps.layer_from >= 0 || ps.layer_to >= 0 || ps.backdrill_from >= 0 ||
                                      ps.backdrill_to >= 0 || ps.kind != ViaKind::Through;
            const LayerSpan vspan =
                (fv.layer_from >= 0 || fv.layer_to >= 0)
                    ? resolve_via_span(b_, fv)
                    : ((!has_explicit && ps.top >= 0 && ps.bot > ps.top) ? normalize_span(ps.top, ps.bot)
                                                                         : effective_via_span(b_, ps));
            if (!vspan.valid(nl_)) continue;
            const double half_d = ps.diameter * 0.5;
            const double limit = half_d > kZeroGap ? half_d - kZeroGap : half_d;
            Box bb;
            bb.add(fv.pos);
            for (int l = vspan.from; l <= vspan.to; ++l)
                cells(l, bb.inflated(half_d), [&](Vec2 c) { return norm(c - fv.pos) < limit; });
        }
    }
    p.existing = routed_count(net, {});
    st.routed = p.existing;
}

int GridRouter::routed_count(int net, const std::vector<uint8_t>& connected) const {
    const NetPlan& p = plans_[net];
    // Fan-out pads are independent stubs, not a tree: what existing copper joins is the pads
    // it already takes to the pour.
    if (p.fanout) return p.existing;
    const std::size_t np = p.terms.size();
    std::vector<uint8_t> in(np, 0);
    for (std::size_t k = 0; k < np && k < connected.size(); ++k) in[k] = connected[k] ? 1 : 0;
    const bool groups = p.group.size() == np;
    if (groups) {
        std::vector<uint8_t> reached(np, 0);
        for (std::size_t k = 0; k < np; ++k)
            if (in[k] && p.group[k] >= 0) reached[static_cast<std::size_t>(p.rep[k])] = 1;
        for (std::size_t k = 0; k < np; ++k)
            if (p.group[k] >= 0 && reached[static_cast<std::size_t>(p.rep[k])]) in[k] = 1;
    }
    // Parts: the tree (if any pad is in it), each group of existing copper outside it, and
    // each lone pad outside it.
    // Pads off the board are no part of the net (plan item 36): they are in no group and are
    // never in the tree.
    std::size_t parts = 0, on = 0;
    bool tree = false;
    for (std::size_t k = 0; k < np; ++k) {
        if (p.off(k)) continue;
        ++on;
        if (in[k]) tree = true;
        else if (!groups || p.group[k] < 0 || p.rep[k] == static_cast<int>(k)) ++parts;
    }
    if (tree) ++parts;
    return static_cast<int>(on - parts);
}

}  // namespace kr::grid_router
