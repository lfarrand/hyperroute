// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Existing copper for incremental routing: what it connects, and what is removed. See existing.hpp.
#include "existing.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <numeric>
#include <regex>
#include <utility>

namespace kr::detail {

namespace {

bool finite_pt(Vec2 p) { return std::isfinite(p.x) && std::isfinite(p.y); }

bool pad_on_layer(const LayerShape& c, int layer) { return c.layer == -1 || c.layer == layer; }

bool valid_via_padstack(const Board& b, const FixedVia& v) {
    return v.padstack >= 0 && static_cast<std::size_t>(v.padstack) < b.vias.size();
}

bool via_spans(const Board& b, const FixedVia& v, int layer) {
    if (!valid_via_padstack(b, v)) return false;
    const ViaPadstack& ps = b.vias[static_cast<std::size_t>(v.padstack)];
    return layer >= std::min(ps.top, ps.bot) && layer <= std::max(ps.top, ps.bot);
}

double via_r(const Board& b, const FixedVia& v) {
    return valid_via_padstack(b, v) ? b.vias[static_cast<std::size_t>(v.padstack)].diameter / 2 : 0.0;
}

bool touch_seg_seg(const ExistingSeg& s, const ExistingSeg& t) {
    return s.layer == t.layer && dist_segment_segment(s.a, s.b, t.a, t.b) <= (s.width + t.width) / 2 + kTouchTol;
}

bool touch_seg_pad(const ExistingSeg& s, const Pad& p) {
    for (const auto& c : p.copper)
        if (pad_on_layer(c, s.layer) && dist_segment_shape(s.a, s.b, c.shape) <= s.width / 2 + kTouchTol) return true;
    return false;
}

bool touch_seg_via(const Board& b, const ExistingSeg& s, const FixedVia& v) {
    return via_spans(b, v, s.layer) && dist_point_segment(v.pos, s.a, s.b) <= s.width / 2 + via_r(b, v) + kTouchTol;
}

bool touch_via_pad(const Board& b, const FixedVia& v, const Pad& p) {
    for (const auto& c : p.copper) {
        bool spans = c.layer == -1 || via_spans(b, v, c.layer);
        if (spans && dist_point_shape(v.pos, c.shape) <= via_r(b, v) + kTouchTol) return true;
    }
    return false;
}

bool touch_via_via(const Board& b, const FixedVia& v, const FixedVia& w) {
    if (!valid_via_padstack(b, v) || !valid_via_padstack(b, w)) return false;
    const ViaPadstack& p = b.vias[static_cast<std::size_t>(v.padstack)];
    const ViaPadstack& q = b.vias[static_cast<std::size_t>(w.padstack)];
    const bool share = std::max(std::min(p.top, p.bot), std::min(q.top, q.bot)) <=
                       std::min(std::max(p.top, p.bot), std::max(q.top, q.bot));
    return share && norm(v.pos - w.pos) <= via_r(b, v) + via_r(b, w) + kTouchTol;
}

bool touch_pad_pad(const Pad& p, const Pad& q) {
    for (const auto& c : p.copper)
        for (const auto& d : q.copper) {
            const bool share = c.layer == -1 || d.layer == -1 || c.layer == d.layer;
            if (share && dist_shape_shape(c.shape, d.shape) <= kTouchTol) return true;
        }
    return false;
}

// Inside a pour of the net on that layer (the outline less its windows).
bool in_plane(const Board& b, int net, int layer, Vec2 p) {
    for (const auto& pl : b.planes) {
        if (pl.net != net || pl.layer != layer || !point_in_polygon(p, pl.outline)) continue;
        bool hole = false;
        for (const auto& w : pl.windows) hole |= point_in_polygon(p, w);
        if (!hole) return true;
    }
    return false;
}

struct UnionFind {
    std::vector<int> parent;
    explicit UnionFind(std::size_t n) : parent(n) { std::iota(parent.begin(), parent.end(), 0); }
    int find(int a) {
        while (parent[a] != a) a = parent[a] = parent[parent[a]];
        return a;
    }
    void unite(int a, int b) {
        a = find(a);
        b = find(b);
        if (a != b) parent[std::max(a, b)] = std::min(a, b);
    }
};

constexpr std::size_t kMaxRegexLen = 256;

bool is_regex_pattern(const std::string& pat, std::string& body) {
    if (pat.size() >= 3 && pat.compare(0, 3, "re:") == 0) {
        body = pat.substr(3);
        return true;
    }
    if (pat.size() >= 6 && pat.compare(0, 6, "regex:") == 0) {
        body = pat.substr(6);
        return true;
    }
    return false;
}

// Static ReDoS guard: rejects nested quantifiers such as (a+)+, (a*)*, (.+){2,}.
bool has_nested_quantifiers(const std::string& expr) {
    std::vector<uint8_t> group_has_quant;
    bool in_class = false;
    bool escaped = false;
    auto is_quant = [](char c) { return c == '*' || c == '+' || c == '?' || c == '{'; };
    for (std::size_t i = 0; i < expr.size(); ++i) {
        const char ch = expr[i];
        if (escaped) {
            escaped = false;
            continue;
        }
        if (ch == '\\') {
            escaped = true;
            continue;
        }
        if (in_class) {
            if (ch == ']') in_class = false;
            continue;
        }
        if (ch == '[') {
            in_class = true;
            continue;
        }
        if (ch == '(') {
            group_has_quant.push_back(0);
            continue;
        }
        if (ch == ')') {
            if (group_has_quant.empty()) continue;
            const uint8_t inner = group_has_quant.back();
            group_has_quant.pop_back();
            const bool outer_quant = (i + 1 < expr.size()) && is_quant(expr[i + 1]);
            if (inner && outer_quant) return true;
            if ((inner || outer_quant) && !group_has_quant.empty()) group_has_quant.back() = 1;
            continue;
        }
        if (is_quant(ch) && !group_has_quant.empty() && !(ch == '?' && i > 0 && expr[i - 1] == '('))
            group_has_quant.back() = 1;
    }
    return false;
}

}  // namespace

ExistingNormalizeStats split_existing_t_joints(Board& b, double tol_um) {
    ExistingNormalizeStats stats;
    if (!(tol_um >= 0.0) || !std::isfinite(tol_um)) return stats;
    const double endpoint_eps = std::max(tol_um, 1e-3);

    struct CandPt {
        Vec2 p;
        int wire = -1;
        int pt_idx = -1;
    };
    std::map<std::pair<int, int>, std::vector<CandPt>> cands;
    for (std::size_t wi = 0; wi < b.fixed_wires.size(); ++wi) {
        const FixedWire& w = b.fixed_wires[wi];
        if (w.net < 0 || w.pts.size() < 2) continue;
        auto& list = cands[{w.net, w.layer}];
        for (std::size_t j = 0; j < w.pts.size(); ++j)
            if (finite_pt(w.pts[j])) list.push_back({w.pts[j], static_cast<int>(wi), static_cast<int>(j)});
    }
    for (const FixedVia& v : b.fixed_vias) {
        if (v.net < 0 || !valid_via_padstack(b, v) || !finite_pt(v.pos)) continue;
        const ViaPadstack& ps = b.vias[static_cast<std::size_t>(v.padstack)];
        const int lo = std::min(ps.top, ps.bot), hi = std::max(ps.top, ps.bot);
        for (int l = lo; l <= hi; ++l) cands[{v.net, l}].push_back({v.pos, -1, -1});
    }

    for (std::size_t wi = 0; wi < b.fixed_wires.size(); ++wi) {
        FixedWire& w = b.fixed_wires[wi];
        if (w.net < 0 || w.pts.size() < 2) continue;
        const auto it = cands.find({w.net, w.layer});
        if (it == cands.end() || it->second.empty()) continue;
        const auto& list = it->second;

        std::vector<Vec2> rebuilt;
        rebuilt.reserve(w.pts.size());
        rebuilt.push_back(w.pts[0]);
        bool changed = false;

        for (std::size_t k = 0; k + 1 < w.pts.size(); ++k) {
            const Vec2 a = w.pts[k];
            const Vec2 c = w.pts[k + 1];
            if (!finite_pt(a) || !finite_pt(c)) {
                rebuilt.push_back(c);
                continue;
            }
            const Vec2 ac = c - a;
            const double len = norm(ac);
            const double len2 = dot(ac, ac);
            if (!std::isfinite(len) || !std::isfinite(len2) || len <= 2.0 * endpoint_eps || len2 <= 0.0) {
                rebuilt.push_back(c);
                continue;
            }
            Box seg_box;
            seg_box.add(a);
            seg_box.add(c);
            seg_box = seg_box.inflated(tol_um);

            std::vector<double> ts;
            for (const CandPt& cp : list) {
                if (cp.wire == static_cast<int>(wi) &&
                    (cp.pt_idx == static_cast<int>(k) || cp.pt_idx == static_cast<int>(k + 1)))
                    continue;
                if (!seg_box.contains(cp.p)) continue;
                const double t = dot(cp.p - a, ac) / len2;
                if (t * len <= endpoint_eps || (1.0 - t) * len <= endpoint_eps) continue;
                const Vec2 proj = a + ac * t;
                if (norm(cp.p - proj) <= tol_um) ts.push_back(t);
            }
            if (!ts.empty()) {
                std::sort(ts.begin(), ts.end());
                double last_t = 0.0;
                for (double t : ts) {
                    if ((t - last_t) * len <= endpoint_eps || (1.0 - t) * len <= endpoint_eps) continue;
                    rebuilt.push_back(a + ac * t);
                    last_t = t;
                    changed = true;
                    ++stats.t_joints_split;
                    ++stats.segments_added;
                }
            }
            rebuilt.push_back(c);
        }
        if (changed) w.pts = std::move(rebuilt);
    }
    return stats;
}

ExistingNormalizeStats normalize_existing_copper(Board& b, const ExistingNormalizeOptions& opt) {
    ExistingNormalizeStats stats;
    const double snap_tol = opt.snap_tolerance_um;
    if (snap_tol > 0.0 && std::isfinite(snap_tol)) {
        std::map<int, std::vector<std::size_t>> pads_by_net;
        for (std::size_t i = 0; i < b.pads.size(); ++i)
            if (b.pads[i].net >= 0 && finite_pt(b.pads[i].pos)) pads_by_net[b.pads[i].net].push_back(i);

        std::map<int, std::vector<std::size_t>> vias_by_net;
        for (std::size_t i = 0; i < b.fixed_vias.size(); ++i)
            if (b.fixed_vias[i].net >= 0 && valid_via_padstack(b, b.fixed_vias[i]) && finite_pt(b.fixed_vias[i].pos))
                vias_by_net[b.fixed_vias[i].net].push_back(i);

        struct WireEnd {
            std::size_t wire = 0;
            std::size_t pt_idx = 0;
            int net = -1;
            int layer = 0;
            bool anchored = false;
        };
        std::vector<WireEnd> ends;
        ends.reserve(b.fixed_wires.size() * 2);
        for (std::size_t wi = 0; wi < b.fixed_wires.size(); ++wi) {
            const FixedWire& w = b.fixed_wires[wi];
            if (w.net < 0 || w.pts.size() < 2) continue;
            if (finite_pt(w.pts.front())) ends.push_back({wi, 0, w.net, w.layer, false});
            if (finite_pt(w.pts.back())) ends.push_back({wi, w.pts.size() - 1, w.net, w.layer, false});
        }

        // Pass 1 (order-independent): snap wire endpoints to fixed same-net pad or via centers.
        for (WireEnd& e : ends) {
            Vec2& p = b.fixed_wires[e.wire].pts[e.pt_idx];
            bool found_pad = false;
            double best_d = snap_tol;
            Vec2 target = p;
            if (const auto pit = pads_by_net.find(e.net); pit != pads_by_net.end()) {
                for (std::size_t pi : pit->second) {
                    const Pad& pad = b.pads[pi];
                    if (!pad.on_layer(e.layer)) continue;
                    const double d = norm(p - pad.pos);
                    if (d <= snap_tol && (!found_pad || d < best_d)) {
                        found_pad = true;
                        best_d = d;
                        target = pad.pos;
                    }
                }
            }
            if (found_pad) {
                if (best_d > 0.0) {
                    p = target;
                    ++stats.endpoints_snapped_to_pad;
                }
                e.anchored = true;
                continue;
            }
            bool found_via = false;
            best_d = snap_tol;
            if (const auto vit = vias_by_net.find(e.net); vit != vias_by_net.end()) {
                for (std::size_t vi : vit->second) {
                    const FixedVia& fv = b.fixed_vias[vi];
                    if (!via_spans(b, fv, e.layer)) continue;
                    const double d = norm(p - fv.pos);
                    if (d <= snap_tol && (!found_via || d < best_d)) {
                        found_via = true;
                        best_d = d;
                        target = fv.pos;
                    }
                }
            }
            if (found_via) {
                if (best_d > 0.0) {
                    p = target;
                    ++stats.endpoints_snapped_to_via;
                }
                e.anchored = true;
            }
        }

        // Pass 2: snap remaining unanchored wire endpoints to earlier wire endpoints on the same
        // (net, layer) in deterministic index order.
        std::map<std::pair<int, int>, std::vector<std::size_t>> ends_by_net_layer;
        for (std::size_t i = 0; i < ends.size(); ++i)
            ends_by_net_layer[{ends[i].net, ends[i].layer}].push_back(i);

        for (const auto& [key, group] : ends_by_net_layer) {
            for (std::size_t pos_u = 0; pos_u < group.size(); ++pos_u) {
                WireEnd& u = ends[group[pos_u]];
                if (u.anchored) continue;
                Vec2& pu = b.fixed_wires[u.wire].pts[u.pt_idx];
                bool found = false;
                double best_d = snap_tol;
                Vec2 target = pu;
                for (std::size_t pos_v = 0; pos_v < pos_u; ++pos_v) {
                    const WireEnd& v = ends[group[pos_v]];
                    if (v.wire == u.wire) continue;
                    const Vec2 pv = b.fixed_wires[v.wire].pts[v.pt_idx];
                    const double d = norm(pu - pv);
                    if (d <= snap_tol && (!found || d < best_d)) {
                        found = true;
                        best_d = d;
                        target = pv;
                    }
                }
                if (found && best_d > 0.0) {
                    pu = target;
                    ++stats.endpoints_snapped_to_wire;
                }
            }
        }
    }

    if (opt.split_t_joints) {
        const ExistingNormalizeStats split = split_existing_t_joints(b, opt.t_joint_tolerance_um);
        stats.t_joints_split = split.t_joints_split;
        stats.segments_added = split.segments_added;
    }
    return stats;
}

bool NetScopeFilter::pattern_matches(const std::string& pattern, const std::string& net_name, bool case_sensitive,
                                     std::string* error) {
    if (error) error->clear();
    std::string body;
    if (is_regex_pattern(pattern, body)) {
        if (body.size() > kMaxRegexLen) {
            if (error) *error = "regex pattern exceeds maximum safe length";
            return false;
        }
        if (has_nested_quantifiers(body)) {
            if (error) *error = "regex pattern rejected: nested quantifiers";
            return false;
        }
        try {
            auto flags = std::regex::ECMAScript;
            if (!case_sensitive) flags |= std::regex::icase;
            const std::regex rx(body, flags);
            return std::regex_match(net_name, rx);
        } catch (const std::regex_error& e) {
            if (error) *error = e.what();
            return false;
        }
    }
    return glob_match(pattern, net_name, case_sensitive);
}

std::vector<std::string> NetScopeFilter::validate() const {
    std::vector<std::string> errors;
    auto check_list = [&](const std::vector<std::string>& pats, bool strip_bang, const char* label) {
        for (const std::string& raw : pats) {
            const std::string pat = (strip_bang && !raw.empty() && raw[0] == '!') ? raw.substr(1) : raw;
            std::string err;
            pattern_matches(pat, "", case_sensitive, &err);
            if (!err.empty()) errors.push_back(std::string(label) + " '" + raw + "': " + err);
        }
    };
    check_list(include_patterns, true, "include pattern");
    check_list(exclude_patterns, true, "exclude pattern");
    check_list(protected_nets, false, "protected net pattern");
    return errors;
}

bool NetScopeFilter::net_included(const std::string& net_name) const {
    bool has_positive = false;
    bool matched_positive = false;
    bool inline_excluded = false;
    for (const std::string& raw : include_patterns) {
        if (!raw.empty() && raw[0] == '!') {
            if (pattern_matches(raw.substr(1), net_name, case_sensitive)) inline_excluded = true;
        } else {
            has_positive = true;
            if (pattern_matches(raw, net_name, case_sensitive)) matched_positive = true;
        }
    }
    if (has_positive && !matched_positive) return false;
    if (inline_excluded) return false;
    for (const std::string& raw : exclude_patterns) {
        const std::string pat = (!raw.empty() && raw[0] == '!') ? raw.substr(1) : raw;
        if (pattern_matches(pat, net_name, case_sensitive)) return false;
    }
    return true;
}

bool NetScopeFilter::net_protected(const std::string& net_name) const {
    for (const std::string& pat : protected_nets)
        if (pattern_matches(pat, net_name, case_sensitive)) return true;
    return false;
}

bool NetScopeFilter::net_routable(const std::string& net_name) const {
    return net_included(net_name) && !net_protected(net_name);
}

bool NetScopeFilter::copper_id_locked(const std::string& id) const {
    if (id.empty()) return false;
    return std::find(locked_copper_ids.begin(), locked_copper_ids.end(), id) != locked_copper_ids.end();
}

bool NetScopeFilter::wire_locked(std::size_t wire_index) const {
    return wire_index < fixed_wire_ids.size() && copper_id_locked(fixed_wire_ids[wire_index]);
}

bool NetScopeFilter::via_locked(std::size_t via_index) const {
    return via_index < fixed_via_ids.size() && copper_id_locked(fixed_via_ids[via_index]);
}

std::vector<uint8_t> NetScopeFilter::included_mask(const Board& b) const {
    std::vector<uint8_t> mask(b.nets.size(), 0);
    for (std::size_t i = 0; i < b.nets.size(); ++i) mask[i] = net_included(b.nets[i].name) ? 1 : 0;
    return mask;
}

std::vector<uint8_t> NetScopeFilter::protected_mask(const Board& b) const {
    std::vector<uint8_t> mask(b.nets.size(), 0);
    for (std::size_t i = 0; i < b.nets.size(); ++i) mask[i] = net_protected(b.nets[i].name) ? 1 : 0;
    return mask;
}

std::vector<uint8_t> NetScopeFilter::routable_mask(const Board& b) const {
    std::vector<uint8_t> mask(b.nets.size(), 0);
    for (std::size_t i = 0; i < b.nets.size(); ++i) mask[i] = net_routable(b.nets[i].name) ? 1 : 0;
    return mask;
}

ExistingCopper analyse_existing(const Board& b, const std::vector<uint8_t>& reroute, const std::vector<uint8_t>& prune) {
    static const NetScopeFilter kDefaultScope;
    return analyse_existing(b, reroute, prune, kDefaultScope);
}

ExistingCopper analyse_existing(const Board& b, const std::vector<uint8_t>& reroute, const std::vector<uint8_t>& prune,
                                const NetScopeFilter& scope) {
    ExistingCopper ec;
    // A wire of fewer than two points has no pieces: the session can't write it (write_ses
    // leaves it out), so it can't count as connecting anything.
    for (std::size_t i = 0; i < b.fixed_wires.size(); ++i) {
        const FixedWire& w = b.fixed_wires[i];
        for (std::size_t k = 0; k + 1 < w.pts.size(); ++k) {
            ExistingSeg s;
            s.wire = static_cast<int>(i);
            s.k = static_cast<int>(k);
            s.net = w.net;
            s.layer = w.layer;
            s.a = w.pts[k];
            s.b = w.pts[k + 1];
            s.width = w.width;
            ec.segs.push_back(s);
        }
    }
    const std::size_t P = b.pads.size(), S = ec.segs.size(), V = b.fixed_vias.size();
    ec.seg_removed.assign(S, Removal::Kept);
    ec.via_removed.assign(V, Removal::Kept);

    const std::vector<uint8_t> net_mutable = scope.routable_mask(b);
    std::vector<uint8_t> wire_is_locked(b.fixed_wires.size(), 0);
    for (std::size_t i = 0; i < b.fixed_wires.size(); ++i) wire_is_locked[i] = scope.wire_locked(i) ? 1 : 0;
    std::vector<uint8_t> via_is_locked(V, 0);
    for (std::size_t v = 0; v < V; ++v) via_is_locked[v] = scope.via_locked(v) ? 1 : 0;

    auto mutable_net = [&](int net) {
        return net >= 0 && static_cast<std::size_t>(net) < net_mutable.size() && net_mutable[static_cast<std::size_t>(net)];
    };
    auto flagged = [](const std::vector<uint8_t>& f, int net) {
        return net >= 0 && static_cast<std::size_t>(net) < f.size() && f[static_cast<std::size_t>(net)];
    };
    for (std::size_t s = 0; s < S; ++s) {
        const int net = ec.segs[s].net;
        if (flagged(reroute, net) && mutable_net(net) && !wire_is_locked[static_cast<std::size_t>(ec.segs[s].wire)])
            ec.seg_removed[s] = Removal::Rerouted;
    }
    for (std::size_t v = 0; v < V; ++v) {
        const int net = b.fixed_vias[v].net;
        if (flagged(reroute, net) && mutable_net(net) && !via_is_locked[v]) ec.via_removed[v] = Removal::Rerouted;
    }

    // Elements: pads [0, P), pieces [P, P + S), vias [P + S, P + S + V). Touches are only
    // between elements of the same net; bounding boxes (copper extent plus the tolerance)
    // filter the exact tests.
    const std::size_t E = P + S + V;
    std::vector<int> net_of(E, -1);
    std::vector<Box> box(E);
    for (std::size_t i = 0; i < P; ++i) {
        net_of[i] = b.pads[i].net;
        for (const auto& c : b.pads[i].copper) box[i].add(c.shape.bbox());
    }
    for (std::size_t s = 0; s < S; ++s) {
        const ExistingSeg& g = ec.segs[s];
        net_of[P + s] = g.net;
        box[P + s].add(g.a);
        box[P + s].add(g.b);
        box[P + s] = box[P + s].inflated(g.width / 2);
    }
    for (std::size_t v = 0; v < V; ++v) {
        const FixedVia& fv = b.fixed_vias[v];
        net_of[P + S + v] = fv.net;
        box[P + S + v].add(fv.pos);
        box[P + S + v] = box[P + S + v].inflated(via_r(b, fv));
    }
    auto touches = [&](std::size_t i, std::size_t j) {
        if (i > j) std::swap(i, j);
        const Box bi = box[i].inflated(kTouchTol);
        const Box& bj = box[j];
        if (bi.empty() || bj.empty() || bi.x1 < bj.x0 || bj.x1 < bi.x0 || bi.y1 < bj.y0 || bj.y1 < bi.y0) return false;
        if (j < P) return touch_pad_pad(b.pads[i], b.pads[j]);
        if (i < P && j < P + S) return touch_seg_pad(ec.segs[j - P], b.pads[i]);
        if (i < P) return touch_via_pad(b, b.fixed_vias[j - P - S], b.pads[i]);
        if (j < P + S) return touch_seg_seg(ec.segs[i - P], ec.segs[j - P]);
        if (i < P + S) return touch_seg_via(b, ec.segs[i - P], b.fixed_vias[j - P - S]);
        return touch_via_via(b, b.fixed_vias[i - P - S], b.fixed_vias[j - P - S]);
    };
    auto removed = [&](std::size_t e) {
        if (e < P) return false;
        if (e < P + S) return ec.seg_removed[e - P] != Removal::Kept;
        return ec.via_removed[e - P - S] != Removal::Kept;
    };
    auto locked_elem = [&](std::size_t e) {
        if (e < P) return true;
        if (e < P + S) return wire_is_locked[static_cast<std::size_t>(ec.segs[e - P].wire)] != 0;
        return via_is_locked[e - P - S] != 0;
    };
    auto remove = [&](std::size_t e, Removal why) {
        if (e < P + S) ec.seg_removed[e - P] = why;
        else ec.via_removed[e - P - S] = why;
    };

    // Same-net element lists, and every touching pair among the kept ones.
    std::map<int, std::vector<std::size_t>> by_net;
    for (std::size_t e = 0; e < E; ++e)
        if (net_of[e] >= 0 && !removed(e)) by_net[net_of[e]].push_back(e);
    std::vector<std::vector<std::size_t>> adj(E);
    for (const auto& [net, els] : by_net)
        for (std::size_t x = 0; x < els.size(); ++x)
            for (std::size_t y = x + 1; y < els.size(); ++y)
                if (touches(els[x], els[y])) {
                    adj[els[x]].push_back(els[y]);
                    adj[els[y]].push_back(els[x]);
                }
    // Pours the copper reaches: they connect it as a pad would (a via into a ground plane).
    std::vector<int> pours(E, 0);
    for (std::size_t s = 0; s < S; ++s) {
        const ExistingSeg& g = ec.segs[s];
        if (g.net < 0) continue;
        pours[P + s] = (in_plane(b, g.net, g.layer, g.a) || in_plane(b, g.net, g.layer, g.b)) ? 1 : 0;
    }
    for (std::size_t v = 0; v < V; ++v) {
        const FixedVia& fv = b.fixed_vias[v];
        if (fv.net < 0) continue;
        for (int l = 0; l < static_cast<int>(b.layers.size()); ++l)
            if (via_spans(b, fv, l) && in_plane(b, fv.net, l, fv.pos)) ++pours[P + S + v];
    }

    // Dangling copper. A loose end is an element touching at most one other kept element (a
    // pour counts as one), or a piece of wire with a free end whose every neighbour touches its
    // other end: a stub hanging off a junction. A piece whose middle joins others is kept.
    // Removing a loose end may make its neighbour one, so this walks back to the first junction.
    auto prunable = [&](std::size_t e) {
        return e >= P && !removed(e) && !locked_elem(e) && flagged(prune, net_of[e]) && mutable_net(net_of[e]);
    };
    // Does element o touch the end of piece s at point p?
    auto at_end = [&](const ExistingSeg& s, Vec2 p, std::size_t o) {
        const double r = s.width / 2 + kTouchTol;
        if (o < P) {
            for (const auto& c : b.pads[o].copper)
                if (pad_on_layer(c, s.layer) && dist_point_shape(p, c.shape) <= r) return true;
            return false;
        }
        if (o < P + S) {
            const ExistingSeg& t = ec.segs[o - P];
            return t.layer == s.layer && dist_point_segment(p, t.a, t.b) <= r + t.width / 2;
        }
        const FixedVia& v = b.fixed_vias[o - P - S];
        return via_spans(b, v, s.layer) && norm(p - v.pos) <= r + via_r(b, v);
    };
    auto loose = [&](std::size_t e) {
        std::vector<std::size_t> live;
        for (std::size_t o : adj[e])
            if (!removed(o)) live.push_back(o);
        if (live.size() + static_cast<std::size_t>(pours[e]) <= 1) return true;
        if (pours[e] > 0 || e >= P + S) return false;
        const ExistingSeg& s = ec.segs[e - P];
        bool stub = false;
        for (const auto& [end, other] : {std::pair{s.a, s.b}, std::pair{s.b, s.a}}) {
            bool free = true, all_other = true;
            for (std::size_t o : live) {
                free &= !at_end(s, end, o);
                all_other &= at_end(s, other, o);
            }
            stub |= free && all_other;
        }
        if (!stub) return false;
        // A stub off a junction goes only if the junction holds without it: its neighbours
        // must touch one another directly. Otherwise its end may be their only bridge (two
        // pads joined by a track's end cap), and it is kept.
        std::vector<int> part(live.size());
        for (std::size_t i = 0; i < live.size(); ++i) part[i] = static_cast<int>(i);
        auto root = [&](int i) {
            while (part[static_cast<std::size_t>(i)] != i) i = part[static_cast<std::size_t>(i)];
            return i;
        };
        for (std::size_t i = 0; i < live.size(); ++i)
            for (std::size_t j = i + 1; j < live.size(); ++j)
                if (std::find(adj[live[i]].begin(), adj[live[i]].end(), live[j]) != adj[live[i]].end())
                    part[static_cast<std::size_t>(root(static_cast<int>(j)))] = root(static_cast<int>(i));
        for (std::size_t i = 1; i < live.size(); ++i)
            if (root(static_cast<int>(i)) != root(0)) return false;
        return true;
    };
    auto peel_loose = [&]() {
        std::vector<std::size_t> todo;
        std::vector<uint8_t> queued(E, 0);
        for (std::size_t e = P; e < E; ++e)
            if (prunable(e) && loose(e)) {
                todo.push_back(e);
                queued[e] = 1;
            }
        while (!todo.empty()) {
            const std::size_t e = todo.back();
            todo.pop_back();
            queued[e] = 0;
            if (!prunable(e) || !loose(e)) continue;
            remove(e, Removal::Dangling);
            for (std::size_t o : adj[e])
                if (!queued[o] && prunable(o) && loose(o)) {
                    todo.push_back(o);
                    queued[o] = 1;
                }
        }
    };
    peel_loose();

    // Connected components of kept elements, and closed-ring / island pruning on pruned nets.
    auto build_components = [&]() {
        UnionFind uf(E);
        for (std::size_t e = 0; e < E; ++e)
            if (!removed(e))
                for (std::size_t o : adj[e])
                    if (!removed(o)) uf.unite(static_cast<int>(e), static_cast<int>(o));
        return uf;
    };
    UnionFind uf = build_components();

    // Islands and single-pad dead rings: kept copper of a pruned net whose component has no
    // pour anchor and at most one pad (cannot join two pads or reach a pour) is dangling
    // regardless of cyclic topology. Pour-anchored copper (e.g. a standalone stitching via
    // joining two same-net planes) is kept intact.
    std::vector<int> pad_count(E, 0);
    std::vector<int> pour_count(E, 0);
    for (std::size_t e = 0; e < E; ++e) {
        if (removed(e)) continue;
        const auto r = static_cast<std::size_t>(uf.find(static_cast<int>(e)));
        if (e < P) ++pad_count[r];
        else if (pours[e] > 0) ++pour_count[r];
    }
    bool removed_ring = false;
    for (std::size_t e = P; e < E; ++e) {
        if (!prunable(e)) continue;
        const auto r = static_cast<std::size_t>(uf.find(static_cast<int>(e)));
        if (pour_count[r] == 0 && pad_count[r] <= 1) {
            remove(e, Removal::Dangling);
            removed_ring = true;
        }
    }

    // Closed-ring walk guard for anchored components (e.g. a dead loop or figure-8 lobe
    // attached to an otherwise valid 2-pad or pour-anchored route): decompose each component's
    // junction-hub graph into biconnected components via iterative Tarjan DFS (O(V + E), zero
    // recursion) and peel dead leaf rings that contain no anchors strictly outside their cut-vertex.
    std::map<std::size_t, std::vector<std::size_t>> pruned_comps;
    for (std::size_t e = 0; e < E; ++e) {
        if (removed(e) || net_of[e] < 0) continue;
        if (!flagged(prune, net_of[e]) || !mutable_net(net_of[e])) continue;
        const auto r = static_cast<std::size_t>(uf.find(static_cast<int>(e)));
        if (pad_count[r] >= 2 || pour_count[r] > 0) pruned_comps[r].push_back(e);
    }

    std::vector<int> elem_stamp(E, 0);
    int cur_stamp = 0;
    for (const auto& [comp_root, comp_els] : pruned_comps) {
        (void)comp_root;
        std::size_t comp_copper = 0;
        for (std::size_t e : comp_els)
            if (e >= P) ++comp_copper;
        if (comp_copper < 2) continue;

        // Assign endpoint/via slots for kept copper in this component.
        std::vector<int> slot_a(comp_els.size(), -1), slot_b(comp_els.size(), -1);
        std::map<std::size_t, std::size_t> local_idx;
        int nslots = 0;
        for (std::size_t i = 0; i < comp_els.size(); ++i) {
            local_idx[comp_els[i]] = i;
            const std::size_t e = comp_els[i];
            if (e >= P && e < P + S) {
                slot_a[i] = nslots++;
                slot_b[i] = nslots++;
            } else if (e >= P + S) {
                slot_a[i] = nslots++;
            }
        }
        UnionFind slot_uf(static_cast<std::size_t>(nslots));
        for (std::size_t i = 0; i < comp_els.size(); ++i) {
            const std::size_t u = comp_els[i];
            if (u < P) continue;
            for (std::size_t v : adj[u]) {
                if (v <= u || v < P || removed(v)) continue;
                const auto it = local_idx.find(v);
                if (it == local_idx.end()) continue;
                const std::size_t j = it->second;
                if (u < P + S && v < P + S) {
                    const ExistingSeg& su = ec.segs[u - P];
                    const ExistingSeg& sv = ec.segs[v - P];
                    if (su.layer != sv.layer) continue;
                    const Vec2 pu[2] = {su.a, su.b};
                    const Vec2 pv[2] = {sv.a, sv.b};
                    const int su_s[2] = {slot_a[i], slot_b[i]};
                    const int sv_s[2] = {slot_a[j], slot_b[j]};
                    for (int a = 0; a < 2; ++a)
                        for (int c = 0; c < 2; ++c)
                            if (norm(pu[a] - pv[c]) <= kTouchTol) slot_uf.unite(su_s[a], sv_s[c]);
                } else if (u < P + S && v >= P + S) {
                    const ExistingSeg& su = ec.segs[u - P];
                    const FixedVia& fv = b.fixed_vias[v - P - S];
                    if (!via_spans(b, fv, su.layer)) continue;
                    if (norm(su.a - fv.pos) <= kTouchTol) slot_uf.unite(slot_a[i], slot_a[j]);
                    if (norm(su.b - fv.pos) <= kTouchTol) slot_uf.unite(slot_b[i], slot_a[j]);
                } else if (u >= P + S && v >= P + S) {
                    const FixedVia& fu = b.fixed_vias[u - P - S];
                    const FixedVia& fv = b.fixed_vias[v - P - S];
                    if (norm(fu.pos - fv.pos) <= kTouchTol) slot_uf.unite(slot_a[i], slot_a[j]);
                }
            }
        }

        // Compact vertices of the junction-hub graph H.
        std::vector<int> hub_id(static_cast<std::size_t>(nslots), -1);
        int nv = 0;
        for (int s = 0; s < nslots; ++s) {
            const int r = slot_uf.find(s);
            if (hub_id[static_cast<std::size_t>(r)] < 0) hub_id[static_cast<std::size_t>(r)] = nv++;
            hub_id[static_cast<std::size_t>(s)] = hub_id[static_cast<std::size_t>(r)];
        }
        std::vector<int> pad_vid(comp_els.size(), -1);
        for (std::size_t i = 0; i < comp_els.size(); ++i)
            if (comp_els[i] < P) pad_vid[i] = nv++;

        std::vector<uint8_t> v_anchor(static_cast<std::size_t>(nv), 0);
        for (std::size_t i = 0; i < comp_els.size(); ++i)
            if (pad_vid[i] >= 0) v_anchor[static_cast<std::size_t>(pad_vid[i])] = 1;

        struct HEdge {
            int u = -1, v = -1;
            std::size_t elem = std::numeric_limits<std::size_t>::max();
            bool locked = false;
        };
        std::vector<HEdge> hedges;
        auto add_hedge = [&](int u, int v, std::size_t elem, bool locked) {
            if (u < 0 || v < 0) return;
            if (u == v) {
                const int mid = nv++;
                v_anchor.push_back(0);
                hedges.push_back({u, mid, elem, locked});
                hedges.push_back({mid, v, elem, locked});
                return;
            }
            hedges.push_back({u, v, elem, locked});
        };

        std::vector<std::vector<std::size_t>> hub_vias(static_cast<std::size_t>(nv));
        for (std::size_t i = 0; i < comp_els.size(); ++i) {
            const std::size_t e = comp_els[i];
            if (e >= P && e < P + S) {
                const int ha = hub_id[static_cast<std::size_t>(slot_a[i])];
                const int hb = hub_id[static_cast<std::size_t>(slot_b[i])];
                if (pours[e] > 0) {
                    v_anchor[static_cast<std::size_t>(ha)] = 1;
                    v_anchor[static_cast<std::size_t>(hb)] = 1;
                }
                add_hedge(ha, hb, e, !prunable(e));
            } else if (e >= P + S) {
                const int hv = hub_id[static_cast<std::size_t>(slot_a[i])];
                if (pours[e] > 0 || !prunable(e)) v_anchor[static_cast<std::size_t>(hv)] = 1;
                hub_vias[static_cast<std::size_t>(hv)].push_back(e);
            }
        }
        // Connect pads and any non-endpoint (e.g. unsplit interior) copper touches structurally.
        for (std::size_t i = 0; i < comp_els.size(); ++i) {
            const std::size_t u = comp_els[i];
            if (u < P) {
                for (std::size_t v : adj[u]) {
                    if (v < P || removed(v)) continue;
                    const auto it = local_idx.find(v);
                    if (it == local_idx.end()) continue;
                    const std::size_t j = it->second;
                    if (v < P + S) {
                        const ExistingSeg& sv = ec.segs[v - P];
                        const bool ta = at_end(sv, sv.a, u);
                        const bool tb = at_end(sv, sv.b, u);
                        const int ha = hub_id[static_cast<std::size_t>(slot_a[j])];
                        const int hb = hub_id[static_cast<std::size_t>(slot_b[j])];
                        if (ta) add_hedge(pad_vid[i], ha, std::numeric_limits<std::size_t>::max(), false);
                        if (tb) add_hedge(pad_vid[i], hb, std::numeric_limits<std::size_t>::max(), false);
                        if (!ta && !tb) {
                            add_hedge(pad_vid[i], ha, std::numeric_limits<std::size_t>::max(), false);
                            add_hedge(pad_vid[i], hb, std::numeric_limits<std::size_t>::max(), false);
                        }
                    } else {
                        const int hv = hub_id[static_cast<std::size_t>(slot_a[j])];
                        add_hedge(pad_vid[i], hv, std::numeric_limits<std::size_t>::max(), false);
                    }
                }
            } else if (u < P + S) {
                const int hau = hub_id[static_cast<std::size_t>(slot_a[i])];
                const int hbu = hub_id[static_cast<std::size_t>(slot_b[i])];
                for (std::size_t v : adj[u]) {
                    if (v <= u || v < P || removed(v)) continue;
                    const auto it = local_idx.find(v);
                    if (it == local_idx.end()) continue;
                    const std::size_t j = it->second;
                    if (v < P + S) {
                        const int hav = hub_id[static_cast<std::size_t>(slot_a[j])];
                        const int hbv = hub_id[static_cast<std::size_t>(slot_b[j])];
                        if (hau != hav && hau != hbv && hbu != hav && hbu != hbv) {
                            add_hedge(hau, hav, std::numeric_limits<std::size_t>::max(), false);
                            add_hedge(hbu, hbv, std::numeric_limits<std::size_t>::max(), false);
                        }
                    } else {
                        const int hv = hub_id[static_cast<std::size_t>(slot_a[j])];
                        if (hau != hv && hbu != hv) {
                            add_hedge(hau, hv, std::numeric_limits<std::size_t>::max(), false);
                            add_hedge(hbu, hv, std::numeric_limits<std::size_t>::max(), false);
                        }
                    }
                }
            }
        }

        std::vector<std::vector<std::pair<int, int>>> hadj(static_cast<std::size_t>(nv));
        for (std::size_t ei = 0; ei < hedges.size(); ++ei) {
            hadj[static_cast<std::size_t>(hedges[ei].u)].push_back({hedges[ei].v, static_cast<int>(ei)});
            hadj[static_cast<std::size_t>(hedges[ei].v)].push_back({hedges[ei].u, static_cast<int>(ei)});
        }

        // Iterative Tarjan biconnected components on H (O(V + E), zero recursion).
        std::vector<int> disc(static_cast<std::size_t>(nv), -1);
        std::vector<int> low(static_cast<std::size_t>(nv), 0);
        std::vector<uint8_t> edge_pushed(hedges.size(), 0);
        std::vector<int> estack;
        std::vector<std::vector<int>> blocks;
        int timer = 0;

        struct Frame {
            int u = 0;
            int parent_edge = -1;
            std::size_t next_idx = 0;
        };
        std::vector<Frame> call_stack;
        for (int start = 0; start < nv; ++start) {
            if (disc[static_cast<std::size_t>(start)] >= 0) continue;
            disc[static_cast<std::size_t>(start)] = low[static_cast<std::size_t>(start)] = timer++;
            call_stack.push_back({start, -1, 0});
            while (!call_stack.empty()) {
                Frame& fr = call_stack.back();
                const int u = fr.u;
                const auto& nbrs = hadj[static_cast<std::size_t>(u)];
                if (fr.next_idx < nbrs.size()) {
                    const auto [v, ei] = nbrs[fr.next_idx++];
                    if (ei == fr.parent_edge) continue;
                    if (disc[static_cast<std::size_t>(v)] < 0) {
                        edge_pushed[static_cast<std::size_t>(ei)] = 1;
                        estack.push_back(ei);
                        disc[static_cast<std::size_t>(v)] = low[static_cast<std::size_t>(v)] = timer++;
                        call_stack.push_back({v, ei, 0});
                    } else if (disc[static_cast<std::size_t>(v)] < disc[static_cast<std::size_t>(u)]) {
                        if (!edge_pushed[static_cast<std::size_t>(ei)]) {
                            edge_pushed[static_cast<std::size_t>(ei)] = 1;
                            estack.push_back(ei);
                        }
                        low[static_cast<std::size_t>(u)] =
                            std::min(low[static_cast<std::size_t>(u)], disc[static_cast<std::size_t>(v)]);
                    }
                } else {
                    const int pe = fr.parent_edge;
                    const int child = fr.u;
                    call_stack.pop_back();
                    if (!call_stack.empty()) {
                        const int parent = call_stack.back().u;
                        low[static_cast<std::size_t>(parent)] =
                            std::min(low[static_cast<std::size_t>(parent)], low[static_cast<std::size_t>(child)]);
                        if (low[static_cast<std::size_t>(child)] >= disc[static_cast<std::size_t>(parent)]) {
                            std::vector<int> blk;
                            while (!estack.empty()) {
                                const int top_e = estack.back();
                                estack.pop_back();
                                blk.push_back(top_e);
                                if (top_e == pe) break;
                            }
                            if (!blk.empty()) blocks.push_back(std::move(blk));
                        }
                    }
                }
            }
            if (!estack.empty()) {
                blocks.push_back(std::move(estack));
                estack.clear();
            }
        }

        if (blocks.size() < 2) continue;

        // Build block-cut incidence and iteratively peel dead leaf cycles (O(V + E)).
        const std::size_t nb = blocks.size();
        std::vector<std::vector<int>> block_verts(nb);
        std::vector<std::vector<std::size_t>> vert_blocks(static_cast<std::size_t>(nv));
        std::vector<int> v_mark(static_cast<std::size_t>(nv), -1);
        for (std::size_t bi = 0; bi < nb; ++bi) {
            for (int ei : blocks[bi]) {
                for (int v : {hedges[static_cast<std::size_t>(ei)].u, hedges[static_cast<std::size_t>(ei)].v}) {
                    if (v_mark[static_cast<std::size_t>(v)] != static_cast<int>(bi)) {
                        v_mark[static_cast<std::size_t>(v)] = static_cast<int>(bi);
                        block_verts[bi].push_back(v);
                        vert_blocks[static_cast<std::size_t>(v)].push_back(bi);
                    }
                }
            }
        }
        std::vector<int> vert_live_deg(static_cast<std::size_t>(nv), 0);
        for (int v = 0; v < nv; ++v) vert_live_deg[static_cast<std::size_t>(v)] = static_cast<int>(vert_blocks[static_cast<std::size_t>(v)].size());

        std::vector<uint8_t> block_dead(nb, 0);
        std::vector<uint8_t> block_queued(nb, 0);
        std::vector<std::size_t> bqueue;
        for (std::size_t bi = 0; bi < nb; ++bi) {
            bqueue.push_back(bi);
            block_queued[bi] = 1;
        }

        while (!bqueue.empty()) {
            const std::size_t bi = bqueue.back();
            bqueue.pop_back();
            block_queued[bi] = 0;
            if (block_dead[bi]) continue;

            // Find cut-vertices still connecting this block to other live blocks.
            int cut_v = -1;
            int cut_count = 0;
            for (int v : block_verts[bi]) {
                if (vert_live_deg[static_cast<std::size_t>(v)] > 1) {
                    cut_v = v;
                    ++cut_count;
                    if (cut_count > 1) break;
                }
            }
            if (cut_count != 1) continue;

            // Must have no anchors strictly outside cut_v.
            bool has_interior_anchor = false;
            for (int v : block_verts[bi]) {
                if (v != cut_v && v_anchor[static_cast<std::size_t>(v)]) {
                    has_interior_anchor = true;
                    break;
                }
            }
            if (has_interior_anchor) continue;

            // Collect prunable copper elements strictly owned by this ring block.
            bool block_locked = false;
            std::vector<std::size_t> b_elems;
            const int b_stamp = ++cur_stamp;
            for (int ei : blocks[bi]) {
                const HEdge& he = hedges[static_cast<std::size_t>(ei)];
                if (he.locked) {
                    block_locked = true;
                    break;
                }
                if (he.elem != std::numeric_limits<std::size_t>::max()) {
                    if (!prunable(he.elem)) {
                        block_locked = true;
                        break;
                    }
                    if (elem_stamp[he.elem] != b_stamp) {
                        elem_stamp[he.elem] = b_stamp;
                        b_elems.push_back(he.elem);
                    }
                }
            }
            if (block_locked || b_elems.size() < 2) continue;

            for (int v : block_verts[bi]) {
                if (v == cut_v || static_cast<std::size_t>(v) >= hub_vias.size()) continue;
                for (std::size_t ve : hub_vias[static_cast<std::size_t>(v)]) {
                    if (!prunable(ve)) {
                        block_locked = true;
                        break;
                    }
                    if (elem_stamp[ve] != b_stamp) {
                        elem_stamp[ve] = b_stamp;
                        b_elems.push_back(ve);
                    }
                }
                if (block_locked) break;
            }
            if (block_locked) continue;

            // Safety bridge check on the exact element adjacency graph: removing b_elems must not
            // disconnect its outside neighbours from one another.
            const int nout_stamp = ++cur_stamp;
            std::vector<std::size_t> nout;
            for (std::size_t e : b_elems) {
                for (std::size_t o : adj[e]) {
                    if (removed(o) || elem_stamp[o] == b_stamp || elem_stamp[o] == nout_stamp) continue;
                    elem_stamp[o] = nout_stamp;
                    nout.push_back(o);
                }
            }
            bool bridge_safe = true;
            if (nout.size() >= 2) {
                const int seen_stamp = ++cur_stamp;
                std::vector<std::size_t> bfs{nout[0]};
                elem_stamp[nout[0]] = seen_stamp;
                for (std::size_t head = 0; head < bfs.size(); ++head) {
                    const std::size_t cur = bfs[head];
                    for (std::size_t o : adj[cur]) {
                        if (elem_stamp[o] == nout_stamp) {
                            elem_stamp[o] = seen_stamp;
                            bfs.push_back(o);
                        }
                    }
                }
                bridge_safe = (bfs.size() == nout.size());
            }
            if (!bridge_safe) continue;

            // Prune this dead leaf cycle.
            for (std::size_t e : b_elems) remove(e, Removal::Dangling);
            removed_ring = true;
            block_dead[bi] = 1;
            for (int v : block_verts[bi]) --vert_live_deg[static_cast<std::size_t>(v)];
            if (vert_live_deg[static_cast<std::size_t>(cut_v)] == 1) {
                for (std::size_t nb_i : vert_blocks[static_cast<std::size_t>(cut_v)]) {
                    if (!block_dead[nb_i] && !block_queued[nb_i]) {
                        bqueue.push_back(nb_i);
                        block_queued[nb_i] = 1;
                    }
                }
            }
        }
    }

    if (removed_ring) {
        peel_loose();
        uf = build_components();
    }

    std::vector<int> members(E, 0);
    for (std::size_t e = 0; e < E; ++e)
        if (!removed(e) && net_of[e] >= 0) ++members[static_cast<std::size_t>(uf.find(static_cast<int>(e)))];
    std::vector<int> id(E, -1);
    auto group_of = [&](std::size_t e) {
        if (removed(e) || net_of[e] < 0) return -1;
        const auto r = static_cast<std::size_t>(uf.find(static_cast<int>(e)));
        if (members[r] < 2) return -1;
        if (id[r] < 0) id[r] = ec.groups++;
        return id[r];
    };
    ec.pad_group.resize(P);
    ec.seg_group.resize(S);
    ec.via_group.resize(V);
    for (std::size_t i = 0; i < P; ++i) ec.pad_group[i] = group_of(i);
    for (std::size_t s = 0; s < S; ++s) ec.seg_group[s] = group_of(P + s);
    for (std::size_t v = 0; v < V; ++v) ec.via_group[v] = group_of(P + S + v);
    ec.group_pour.assign(static_cast<std::size_t>(ec.groups), 0);
    for (std::size_t e = P; e < E; ++e)
        if (!removed(e) && pours[e] > 0) {
            const int g = group_of(e);
            if (g >= 0) ec.group_pour[static_cast<std::size_t>(g)] = 1;
        }
    return ec;
}

Board board_as_written(const Board& b, const RouteResult& r) {
    if (r.fixed_wire_removed.empty() && r.fixed_via_removed.empty()) return b;
    Board out = b;
    out.fixed_wires.clear();
    for (std::size_t i = 0; i < b.fixed_wires.size(); ++i) {
        if (i >= r.fixed_wire_removed.size() || !r.fixed_wire_removed[i]) {
            out.fixed_wires.push_back(b.fixed_wires[i]);
            continue;
        }
        for (const auto& [src, part] : r.fixed_wire_kept_parts)
            if (src == static_cast<int>(i)) out.fixed_wires.push_back(part);
    }
    out.fixed_vias.clear();
    for (std::size_t i = 0; i < b.fixed_vias.size(); ++i)
        if (i >= r.fixed_via_removed.size() || !r.fixed_via_removed[i]) out.fixed_vias.push_back(b.fixed_vias[i]);
    return out;
}

void apply_removals(const Board& b, const ExistingCopper& ec, std::vector<FixedWire>& wires, std::vector<FixedVia>& vias,
                    RouteResult& res) {
    const bool any = std::any_of(ec.seg_removed.begin(), ec.seg_removed.end(), [](Removal r) { return r != Removal::Kept; }) ||
                     std::any_of(ec.via_removed.begin(), ec.via_removed.end(), [](Removal r) { return r != Removal::Kept; });
    wires = b.fixed_wires;
    vias = b.fixed_vias;
    res.fixed_wire_removed.clear();
    res.fixed_via_removed.clear();
    res.fixed_wire_kept_parts.clear();
    res.removed_copper.clear();
    if (!any) return;
    res.fixed_wire_removed.assign(b.fixed_wires.size(), 0);
    res.fixed_via_removed.assign(b.fixed_vias.size(), 0);
    std::map<std::pair<int, int>, RemovedCopper> tally;  // (net, reason)
    auto entry = [&](int net, Removal why) -> RemovedCopper& {
        RemovedCopper& r = tally[{net, static_cast<int>(why)}];
        r.net = net;
        r.why = why == Removal::Rerouted ? "rerouted" : "dangling";
        return r;
    };
    wires.clear();
    std::size_t s = 0;
    for (std::size_t i = 0; i < b.fixed_wires.size(); ++i) {
        const FixedWire& w = b.fixed_wires[i];
        std::size_t s0 = s;
        while (s < ec.segs.size() && ec.segs[s].wire == static_cast<int>(i)) ++s;
        bool some = false, all = s > s0;
        for (std::size_t t = s0; t < s; ++t) {
            const bool gone = ec.seg_removed[t] != Removal::Kept;
            some |= gone;
            all &= gone;
            if (gone) {
                RemovedCopper& r = entry(w.net, ec.seg_removed[t]);
                ++r.segments;
                r.length_um += norm(ec.segs[t].b - ec.segs[t].a);
            }
        }
        if (!some) {
            wires.push_back(w);
            continue;
        }
        res.fixed_wire_removed[i] = 1;
        if (all) continue;
        // The runs of consecutive kept pieces become wires of their own.
        FixedWire part{w.net, w.layer, w.width, {}};
        auto flush = [&]() {
            if (part.pts.size() >= 2) {
                wires.push_back(part);
                res.fixed_wire_kept_parts.push_back({static_cast<int>(i), part});
            }
            part.pts.clear();
        };
        for (std::size_t t = s0; t < s; ++t) {
            if (ec.seg_removed[t] != Removal::Kept) {
                flush();
                continue;
            }
            if (part.pts.empty()) part.pts.push_back(ec.segs[t].a);
            part.pts.push_back(ec.segs[t].b);
        }
        flush();
    }
    vias.clear();
    for (std::size_t v = 0; v < b.fixed_vias.size(); ++v) {
        if (ec.via_removed[v] == Removal::Kept) {
            vias.push_back(b.fixed_vias[v]);
            continue;
        }
        res.fixed_via_removed[v] = 1;
        ++entry(b.fixed_vias[v].net, ec.via_removed[v]).vias;
    }
    for (const auto& [key, r] : tally) res.removed_copper.push_back(r);
}

}  // namespace kr::detail
